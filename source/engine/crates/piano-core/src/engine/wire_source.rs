//! Fixed-mode, force-only source for the approved Aster capture ports.

use super::{
    DenormalGuard, Engine, EngineConfig, Event, Ptr, SUB_BLOCK, TimedEvent,
};
use crate::instrument::Instrument;
use crate::modal::WireScratch;
use crate::params::PianoModel;
use std::sync::{Arc, Mutex, Weak};

// For small active sets the pool wake-up and synchronization cost more
// than rendering the wires on the source thread. Keep helpers for dense runs.
const PARALLEL_MIN_VOICES: usize = 24;

// Full-speed key releases and the 0.2 pedal release are the two fixed impulses.
pub(super) type DamperKicks = [Vec<crate::complex::C64>; 2];

pub struct WireSource {
    engine: Engine,
    bridge: Vec<Vec<[f32; 3]>>,
    front: Vec<Vec<[f32; 3]>>,
    scratch: Vec<WireScratch>,
    frames: usize,
    parallel_launch: bool,
    rendered: [bool; 88],
    damper_impulses: Vec<DamperKicks>,
}

impl WireSource {
    /// Prepare at 48 kHz with the adaptive contact clock. All port
    /// storage, native voice state and readout scratch are allocated here.
    pub fn new(model: PianoModel, max_block: usize) -> Result<Self, &'static str> {
        Self::with_workers(model, max_block, 1, false)
    }

    /// Use native parallel voice jobs. The worker count includes the caller.
    /// Each output row is owned by its only active voice. The caller waits
    /// for workers before each event or damper update starts.
    pub fn with_workers(
        mut model: PianoModel,
        max_block: usize,
        workers: usize,
        live: bool,
    ) -> Result<Self, &'static str> {
        if max_block == 0 || max_block > u32::MAX as usize {
            return Err("invalid maximum source block length");
        }
        if !(1..=8).contains(&workers) {
            return Err("source worker count must be between 1 and 8");
        }
        if !model.sympathetic.enabled || !model.sympathetic.listen_damped {
            return Err("wire source requires the approved always-listening voicing");
        }
        for note in 21..=108 {
            let mut row = model.key_voicing.at(note);
            row.level_db = [0.0; 3];
            row.strike_partials_db = [0.0; 8];
            row.upper_strike_cut_db = [0.0; 3];
            model
                .key_voicing
                .set(note, row)
                .map_err(|_| "invalid key voicing")?;
        }

        let cfg = EngineConfig {
            model,
            sample_rate: 48_000.0,
            max_block,
            polyphony: 88,
            threads: workers,
            #[cfg(target_os = "macos")]
            worker_init: if live {
                Some(crate::par::prioritize_audio_helper)
            } else {
                None
            },
            ..Default::default()
        };
        // Initialization only. Engines own all state and scratch separately.
        // Releasing the last instance also releases its coupled note tables.
        static TABLES: Mutex<Weak<Instrument>> = Mutex::new(Weak::new());
        let tables = {
            let mut slot = TABLES.lock().unwrap_or_else(|err| err.into_inner());
            slot.upgrade()
                .filter(|i| i.source == model && i.sample_rate == cfg.sample_rate)
                .unwrap_or_else(|| {
                    let inst = Arc::new(Instrument::for_wire_source(model, cfg.sample_rate));
                    *slot = Arc::downgrade(&inst);
                    inst
                })
        };
        let mut engine = Engine::with_instrument(cfg, tables);
        for voice in &mut engine.voices {
            voice.active = false;
            voice.release_acoustic_buffers();
        }

        // The private engine holds this model for the source lifetime. Keep
        // the complete f64 impulse response for both speeds, including every
        // original multiply and divide before modal-state rounding.
        let damper_impulses = {
            let _denormals = DenormalGuard::new();
            let noise = engine.live.noise;
            let law = engine.live.damper;
            engine.inst.table.notes().iter().map(|nm| {
                [1.0, 0.2].map(|speed| {
                    let impulse = noise.damper_mass * noise.damper_speed * speed;
                    let mut deltas = Vec::new();
                    if nm.has_damper && impulse != 0.0 {
                        crate::voice::Voice::damper_deltas(
                            nm, impulse, law.position, law.width, noise.damper_landing, nm.modes.len(),
                            |_, values| deltas.extend_from_slice(values),
                        );
                    }
                    deltas
                })
            }).collect()
        };

        Ok(Self {
            damper_impulses,
            scratch: (0..if workers == 1 { 1 } else { engine.voices.len() })
                .map(|_| WireScratch::new(max_block.min(SUB_BLOCK)))
                .collect(),
            engine,
            bridge: vec![vec![[0.0; 3]; max_block]; 88],
            front: vec![vec![[0.0; 3]; max_block]; 88],
            frames: 0,
            parallel_launch: workers > 1,
            rendered: [false; 88],
        })
    }

    /// Advance one block; events must be sorted, offsets must be within
    /// the block, and equal-frame events are applied in caller order.
    pub fn process(&mut self, events: &[TimedEvent], frames: usize) {
        assert!(frames <= self.engine.cfg.max_block);
        assert!(events.windows(2).all(|pair| pair[0].frame <= pair[1].frame));
        assert!(events.iter().all(|event| (event.frame as usize) < frames
            && matches!(
                event.event,
                Event::Strike { .. }
                    | Event::NoteOn { .. }
                    | Event::NoteOff { .. }
                    | Event::Control { cc: 64 | 120, .. }
                    | Event::AllNotesOff
            )));
        let _denormals = DenormalGuard::new();
        // Only previously rendered rows can contain force. Clear their full
        // old length, including the tail when this call is shorter.
        for (i, rendered) in self.rendered.iter_mut().enumerate() {
            if *rendered {
                self.bridge[i][..self.frames].fill([0.0; 3]);
                self.front[i][..self.frames].fill([0.0; 3]);
                *rendered = false;
            }
        }
        self.frames = frames;
        let mut event_index = 0;
        for start in (0..frames).step_by(SUB_BLOCK) {
            let end = (start + SUB_BLOCK).min(frames);
            self.engine.update_dampers_with(end - start, Some(&self.damper_impulses));
            let mut position = start;
            while let Some(event) = events.get(event_index).filter(|e| (e.frame as usize) < end) {
                let frame = event.frame as usize;
                self.render(position, frame);
                self.engine.now = self.engine.clock + (frame - start) as u64;
                // Preserve event order for ties that involve a release, pedal
                // or duplicate key. Only defer distinct positive strikes with
                // dedicated voice slots until the next nonempty render span.
                let mut stop = event_index + 1;
                while stop < events.len() && events[stop].frame as usize == frame {
                    stop += 1;
                }
                let group = &events[event_index..stop];
                let mut seen = 0u128;
                self.engine.defer_wires = self.parallel_launch
                    && group.len() >= 4
                    && group.iter().all(|ev| {
                        let note = match ev.event {
                            Event::Strike { note, .. } => note,
                            Event::NoteOn { note, velocity } if velocity > 0 => note,
                            _ => return false,
                        };
                        if !(21..=108).contains(&note) || seen & (1u128 << note) != 0 {
                            return false;
                        }
                        seen |= 1u128 << note;
                        true
                    });
                for ev in group {
                    self.engine.handle(ev.event);
                    if matches!(ev.event, Event::Control { cc: 120, .. }) {
                        self.engine.handle(Event::Control { cc: 64, value: 0 });
                        for voice in &mut self.engine.voices {
                            voice.active = false;
                        }
                    }
                }
                self.engine.defer_wires = false;
                position = frame;
                event_index = stop;
            }
            self.render(position, end);
            self.engine.clock += (end - start) as u64;
        }
    }

    fn render(&mut self, from: usize, to: usize) {
        if from == to {
            return;
        }
        if self.engine.pool.is_some() {
            self.engine.busy.clear();
            self.engine.busy.extend(
                self.engine
                    .voices
                    .iter()
                    .enumerate()
                    .filter(|(_, voice)| voice.active)
                    .map(|(index, _)| index),
            );
            if let Some(pool) = self
                .engine
                .pool
                .as_mut()
                .filter(|_| self.engine.busy.len() >= PARALLEL_MIN_VOICES)
            {
                for &i in &self.engine.busy {
                    self.rendered[(self.engine.voices[i].note - 21) as usize] = true;
                }
                let table = &self.engine.inst.table;
                let busy = &self.engine.busy;
                let jobs = &self.engine.wire_jobs;
                let voices = Ptr(self.engine.voices.as_mut_ptr());
                let scratch = Ptr(self.scratch.as_mut_ptr());
                let bridge = Ptr(self.bridge.as_mut_ptr());
                let front = Ptr(self.front.as_mut_ptr());
                pool.run(busy.len(), &|job| {
                    let _ = (&voices, &scratch, &bridge, &front);
                    let index = busy[job];
                    // Each job has a distinct active voice and scratch area.
                    // The 88-voice source has at most one voice per MIDI key,
                    // so the output rows are disjoint as well.
                    unsafe {
                        let voice = &mut *voices.0.add(index);
                        let key = (voice.note - 21) as usize;
                        let spring = table.get(voice.note);
                        let scratch = &mut *scratch.0.add(index);
                        let bridge = &mut *bridge.0.add(key);
                        let front = &mut *front.0.add(key);
                        if let Some((vh, os, shift, soft, mute, core)) = jobs[index] {
                            voice.strike_with_core(spring, vh, os, shift, soft, mute, core);
                        }
                        voice.compute_wires(
                            spring,
                            scratch,
                            &mut bridge[from..to],
                            &mut front[from..to],
                        );
                    }
                });
                self.engine.wire_jobs.fill(None);
                return;
            }
        }
        for (idx, voice) in self
            .engine
            .voices
            .iter_mut()
            .enumerate()
            .filter(|(_, voice)| voice.active)
        {
            let index = (voice.note - 21) as usize;
            self.rendered[index] = true;
            let model = self.engine.inst.table.get(voice.note);
            if let Some((vh, os, shift, soft, mute, core)) = self.engine.wire_jobs[idx].take() {
                voice.strike_with_core(model, vh, os, shift, soft, mute, core);
            }
            voice.compute_wires(
                model,
                &mut self.scratch[0],
                &mut self.bridge[index][from..to],
                &mut self.front[index][from..to],
            );
        }
    }

    /// True if any sub-block rendered this note, including a final release.
    pub fn rendered(&self, key: u8) -> bool {
        self.rendered[(key - 21) as usize]
    }

    /// Bridge force in newtons, indexed [frame][wire slot], for MIDI key
    /// 21 through 108. Unpopulated slots read zero.
    pub fn bridge(&self, key: u8) -> &[[f32; 3]] {
        &self.bridge[(key - 21) as usize][..self.frames]
    }

    /// Front force in newtons on the same clock and slot order as the bridge.
    pub fn front(&self, key: u8) -> &[[f32; 3]] {
        &self.front[(key - 21) as usize][..self.frames]
    }

    /// Source's current active mode count for every key.
    pub fn primary_mode_counts(&self, counts: &mut [u16; 88]) {
        self.engine.primary_mode_counts(counts);
    }

    /// Copies the current primary modal state for an offline comparison.
    pub fn primary_mode_state(&self, key: u8, states: &mut [(f32, f32)]) -> usize {
        self.engine.primary_mode_state(key, states)
    }
}
