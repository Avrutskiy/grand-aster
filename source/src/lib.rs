// In-process bridge for the Grand Aster stereo renderer. One owner per source.
use piano_core::{Event, TimedEvent, WireSource};
use std::{
    panic::{AssertUnwindSafe, catch_unwind},
    slice,
};

#[repr(C)]
pub struct Command {
    frame: u32,
    key: u32,
    // Positive physical strike speed, zero key-up. Key 0 controls CC64.
    value: f64,
}

pub struct Session {
    source: WireSource,
    events: Vec<TimedEvent>,
    ports: Vec<(u8, usize, bool)>,
    packed: Option<Vec<(u8, usize, usize)>>,
}

// Only specialize complete runs of front/bridge pairs. Other port lists
// retain the original scatter, including duplicates and nonstandard orders.
fn packed_ports(ports: &[(u8, usize, bool)]) -> Option<Vec<(u8, usize, usize)>> {
    let mut groups = Vec::new();
    let mut j = 0;
    while j < ports.len() {
        let key = ports[j].0;
        let start = j;
        while j < ports.len() && ports[j].0 == key {
            let slot = (j - start) / 2;
            if slot >= 3 || ports[j] != (key, slot, false) || ports.get(j + 1) != Some(&(key, slot, true)) {
                return None;
            }
            j += 2;
        }
        groups.push((key, start, (j - start) / 2));
    }
    Some(groups)
}

#[inline(always)]
fn pack<const N: usize>(values: &mut [f32], width: usize, column: usize, front: &[[f32; 3]], bridge: &[[f32; 3]]) {
    for ((row, front), bridge) in values.chunks_exact_mut(width).zip(front).zip(bridge) {
        let entries = &mut row[column..column + 2 * N];
        for k in 0..N {
            entries[2 * k] = front[k];
            entries[2 * k + 1] = bridge[k];
        }
    }
}

/// All pointer arguments must span their declared sizes. Ports are packed
/// integers key*8 + slot*2 + bridge. No allocations for port/event routing
/// after creation. Caller serializes process/drop on a given session.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wire_create(
    ids: *const u32,
    n: usize,
    workers: usize,
    live: bool,
) -> *mut Session {
    unsafe { wire_create_with_init(ids, n, workers, live, None) }
}

// The loader is a private thread. Linux workers inherit its capacity hint,
// so the host thread never has to change its own scheduling attributes.
#[cfg_attr(all(target_os = "linux", target_arch = "x86_64"), unsafe(no_mangle))]
unsafe extern "C" fn wire_create_with_init(
    ids: *const u32,
    n: usize,
    workers: usize,
    live: bool,
    prepare: Option<extern "C" fn()>,
) -> *mut Session {
    catch_unwind(|| {
        let fail = std::ptr::null_mut();
        if ids.is_null() || n == 0 || n > 528 || !(1..=8).contains(&workers) {
            return fail;
        }
        let mut ports = Vec::new();
        for &id in unsafe { slice::from_raw_parts(ids, n) } {
            if !(21..=108).contains(&(id / 8)) || id % 8 >= 6 {
                return fail;
            }
            ports.push(((id / 8) as u8, (id % 8 / 2) as usize, id % 2 == 1));
        }
        // Sandboxed AU hosts can initialize on a 512 KiB dispatch stack.
        // Construct and box the large modal state on a temporary thread so
        // only the owning pointer crosses back to the host.
        let loader = std::thread::Builder::new()
            .name("Grand Aster loader".into())
            .stack_size(8 * 1024 * 1024)
            .spawn(move || {
                let model = toml::from_str(include_str!("../model/276a.toml")).ok()?;
                if let Some(init) = prepare {
                    init();
                }
                let source = WireSource::with_workers(model, 128, workers, live).ok()?;
                Some(Box::new(Session {
                    source,
                    events: Vec::with_capacity(256),
                    packed: packed_ports(&ports),
                    ports,
                }))
            });
        match loader.ok().and_then(|thread| thread.join().ok()).flatten() {
            Some(session) => Box::into_raw(session),
            None => fail,
        }
    })
    .unwrap_or(std::ptr::null_mut())
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn wire_block(
    p: *mut Session,
    commands: *const Command,
    n: usize,
    frames: usize,
    out: *mut f32,
) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if p.is_null()
            || out.is_null()
            || frames == 0
            || frames > 128
            || n > 256
            || (n > 0 && commands.is_null())
        {
            return -1;
        }
        let ctx = unsafe { &mut *p };
        ctx.events.clear();
        let mut prev = 0;
        for i in 0..n {
            let c = unsafe { &*commands.add(i) };
            if c.frame < prev || c.frame as usize >= frames || !c.value.is_finite() || c.value < 0.
            {
                return -2;
            }
            prev = c.frame;
            let note = c.key as u8;
            let event = match c.key {
                120 => Event::Control { cc: 120, value: 0 },
                123 => Event::AllNotesOff,
                0 => Event::Control {
                    cc: 64,
                    value: if c.value > 0. { 127 } else { 0 },
                },
                149..=236 if (1.0..=127.0).contains(&c.value) && c.value.fract() == 0. => {
                    Event::NoteOn {
                        note: note - 128,
                        velocity: c.value as u8,
                    }
                }
                21..=108 if c.value > 0. => Event::Strike {
                    note,
                    speed_mps: c.value,
                },
                21..=108 => Event::NoteOff { note, velocity: 0 },
                _ => return -3,
            };
            ctx.events.push(TimedEvent {
                frame: c.frame,
                event,
            });
        }
        ctx.source.process(&ctx.events, frames);
        let count = ctx.ports.len();
        let output = unsafe { slice::from_raw_parts_mut(out, frames * count) };
        output.fill(0.0);
        if let Some(groups) = &ctx.packed {
            for &(key, j, slots) in groups {
                if !ctx.source.rendered(key) {
                    continue;
                }
                let a = ctx.source.front(key);
                let b = ctx.source.bridge(key);
                match slots {
                    1 => pack::<1>(output, count, j, a, b),
                    2 => pack::<2>(output, count, j, a, b),
                    3 => pack::<3>(output, count, j, a, b),
                    _ => unreachable!(),
                }
            }
            return 0;
        }
        for (j, &(key, slot, bridge)) in ctx.ports.iter().enumerate() {
            if !ctx.source.rendered(key) {
                continue;
            }
            let forces = if bridge {
                ctx.source.bridge(key)
            } else {
                ctx.source.front(key)
            };
            for i in 0..frames {
                output[i * count + j] = forces[i][slot]
            }
        }
        0
    }))
    .unwrap_or(-4)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn wire_drop(p: *mut Session) {
    if !p.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| unsafe { drop(Box::from_raw(p)) }));
    }
}
