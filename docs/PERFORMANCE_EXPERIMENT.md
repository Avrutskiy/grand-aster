# Grand Aster release performance experiment

The experiment started at [f87dcf6](https://github.com/avrutskiy/grand-aster/commit/f87dcf6206e61954ff6a061037d3a4eba258abc4), the source for rc.6-linux.2, with the separate RC6 Mac and Windows paths. The target is at least twice the sustained throughput with the same model, latency, polyphony and sound. Loading time, process CPU time and real-time deadline reliability are separate measurements.

**Follow-up.** [Native Windows and Linux measurements](NATIVE_MEASUREMENTS.md) confirmed much faster activation and roughly twice the throughput on the Linux fallback. The accelerated paths fell short of the 2× playback target. The experimental Windows build missed more real-time deadlines.

**What shipped.** The original Mac and Windows builds here are RC6, and the original Linux build is rc.6-linux.2. The candidate is the optimization experiment. [RC7](RELEASE_RC7.md) includes the Mac and Linux changes. On Windows it takes the faster initialization and keeps RC6 worker scheduling. The Windows candidate timing below refers to the experiment.

## Mac measurements

Apple Silicon, macOS 26.4.1, one instance. Both local builds used the same compiler, build flags, single-threaded Accelerate on each worker, seven DSP execution roles and one host thread. The 48 kHz AU host submitted 512 frames per callback with 544 samples of reported latency. Its 142-second release fixture has 6,863 events and 2,124 strikes. The offline clock excludes initialization.

| Measurement | Rebuilt original | Candidate | Change |
| --- | ---: | ---: | ---: |
| Full offline render | 73.770 s | 56.772 s | 1.30× throughput |
| Process CPU during that render | 302.740 s | 259.960 s | 14.1% less |
| Slowest rolling 938 callbacks, 10.005 s of audio | 5.854 s | 4.334 s | 1.35× throughput |
| Spare time in that window | 41.5% | 56.7% | +15.2 percentage points |

These are single runs made consecutively, candidate first. An earlier pair measured 75.283 and 56.490 seconds. Load, temperature and compiler versions can change the ratio. The original, candidate offline and candidate paced renders all matched the archived AU capture byte for byte, including padding. The SHA-256 of all 13,632,512 interleaved binary32 values was `471dcc70b1d1b04d87bbfbf37e766933ce8836cb3eac5baf27dee11b897cd022`.

In a full paced software-host run the candidate used 247.312 process CPU seconds, averaging 1.742 cores. All 13,313 callbacks met their deadlines with zero processing overruns. The maximum was 6.444 ms and the 99.9th percentile was 3.418 ms against a 10.667 ms period. This measures a software host. Device underruns and performance with multiple plug-ins in a DAW remain untested.

### Short buffers

The separate 64-second AU stress test cycles 64 keys with sustain, repeated strikes and releases. At 48 kHz and 128 frames each run contains 24,000 callbacks with a 2.667 ms budget. A scheduled miss includes late entry. An overrun measures the duration of the callback itself.

| Build in test order | Scheduled misses | Overruns | p99.9 ms | Maximum ms |
| --- | ---: | ---: | ---: | ---: |
| Candidate, first run | 10 | 1 | 0.519 | 2.960 |
| Rebuilt original | 135 | 8 | 1.467 | 10.478 |
| Candidate, repeat | 22 | 6 | 0.804 | 5.706 |

The last two runs used the same host back to back with the second sample rate omitted. System scheduling varies between runs. Uninterrupted 128-frame playback remains unproven. At 44.1 kHz and 512 frames the candidate's separate 5,513-callback run had zero scheduled misses and zero overruns.

## Implementation

- **Initialization on every platform.** [The source](../source/engine/crates/piano-core/src/engine/wire_source.rs) needs string forces. [Table preparation](../source/engine/crates/piano-core/src/instrument.rs) still couples each note to the physical soundboard and frame admittance. It skips preparing a second acoustic renderer and its return paths, which the plug-in discards. Identical concurrent instances share the immutable table via a weak reference. Each owns its voices, modal state and scratch. The last close releases the table. The cache lock is taken only during construction.
- **Mac and portable pipeline.** [The native engine](../native/engine.cpp) schedules correction and microphone pickup independently. The control worker accepts pickup jobs in order while maintaining a short lead on control updates. Both branches must finish before the host can read a slot. The pickup writer owns the reset of its overlap history.
- **Apple Silicon.** [The mechanical shortcut](../native/clearance.hpp) computes a trial trajectory in groups of 64 modes, bounds the maximum displacement at all nine felt patches and commits only if the damper remains clear. On failure it reruns the original coupled calculation from untouched state. [ARM wire projection](../source/engine/crates/piano-core/src/modal.rs) folds four frames together in NEON while preserving the original sum order.
- **Worker idle time.** The candidate parks Rust helpers on an unchanged generation. Windows RC7 retains the earlier 200 µs spin interval. Linux x86-64 already used a zero spin interval. A wake token covers the interval between checking the ticket and parking.
- **Portable renderer for Linux ARM64 and the x86 fallback.** Two former voice helpers now process microphone rows. The three pickup lanes own fixed ranges of 32, 48 and 48 frames. The last arrival adds the rows in the original order. Dense force projection uses 80 frames on its original worker and 48 on the mechanics worker before it consumes that block. One thread renders strings. This redistribution leaves seven DSP workers and can make strings the bottleneck on other workloads.

## Initialization and portable measurements

The [native construction test](../tests/initialization.cpp) measures an instrument from constructor entry through warmup. These are elapsed times on the Mac. The additional instance opens while the first one exists. Reopening happens after both earlier instances have closed.

| Construction | Original | Candidate | Speedup |
| --- | ---: | ---: | ---: |
| First instance | 3,370 ms | 619 ms | 5.45× |
| Additional instance | 3,414 ms | 114 ms | 29.96× |
| Reopened | 3,108 ms | 516 ms | 6.02× |

For the portable renderer, the original and revised native engines ran on Apple Silicon using the same single-threaded Eigen backend, OpenSSL and compiler flags (`-O3 -march=armv8-a -ffast-math`). This is a local comparison of the C++ path used on Linux ARM and the Linux fallback. It does **not** measure the Linux scheduler, a native Linux VST3 or the AVX2 backend. The diagnostic used 48 kHz, eight queued blocks, 128 frames per block and excluded construction. Each block represents 2.667 ms of audio.

| Portable workload | Original wall ms/block | Candidate wall ms/block | Throughput |
| --- | ---: | ---: | ---: |
| First 20 seconds of the release fixture | 4.311 | 1.687 | 2.56× |
| 64 keys held for four seconds | 5.146 | 2.267 | 2.27× |

Both pre-gain, binary64 stereo captures matched their originals byte for byte. Dividing pickup alone left the 64-key test at 3.337 ms/block. The split between force projection and mechanics brought it below the block duration. Average throughput cannot establish the fraction of callbacks that will finish on time.

## Regression checks

- The [raw wire test](../tests/wire_forces.cpp) struck every key in two orders, varied velocity and in-block offset, and exercised pedal, releases and panic. The original three-worker library and both the one- and three-worker candidates generated identical bytes over 280 blocks of 472 force ports.
- The [damper test](../tests/clearance.cpp) accepted 22 trials and rejected 20. Both the accepted trajectories and untouched fallback inputs matched bit for bit. Fresh instances produced the same strike after the first instance closed.
- The Mac AU matched between fixed and variable buffers at 44.1, 48 and 96 kHz and through live/offline transitions. Sleep, sustain and wake passed at 44.1 and 48 kHz. The Mac VST3 passed all 47 validator checks. All 12 Rust modal and parallel-worker tests passed. The six-strike reset fixtures matched the archived hashes at 48 kHz / 512 frames and 44.1 kHz / 511 frames, with 544 and 529 samples of latency respectively.
- With the new four-second 64-key test, the archived Mac trial 20 VST3 took 1.968 s of wall time and 7.976 CPU seconds. The candidate took 1.345 s and 7.174 CPU seconds, a 1.46× throughput gain. Activation went from 3.549 s to 0.561 s. The two captures matched exactly.
- The portable stress test alternated 64 keys, sustain, all-notes-off, all-sound-off and four new strikes. The original at queue depth eight and the candidate at depths one and 32 produced identical pre-gain captures.

## Platform coverage during the experiment

| Target | Local verification | Follow-up |
| --- | --- | --- |
| Mac AU and VST3 | Built and ad hoc signed locally, AU full render and pacing, VST3 validator and reset checks | Additional hardware and DAW tests, especially small buffers |
| Windows x64 | Native Rust and MSVC build, validator, reference audio, CPU and real-time checks | Resolve the increased deadline misses on the qualification laptop |
| Linux x86-64 | Both backends tested on the original dual Xeon, including forced portable, validator and AVX2 pacing | Broader hardware and DAW tests |
| Linux ARM64 | Cross-built VST3 and host, tested the portable arithmetic locally on Apple Silicon | Native Linux ARM tests and timing |

The experiment preserved the staged Windows C++ and vector kernels. It changed three Rust inputs for construction and worker parking. RC7 retains only the two construction changes and updates the VST3 version. The [CI definition](../.github/workflows/checks.yml) runs the dense test on all platforms.

## The 2× question on the accelerated paths

Windows RC6 and Linux AVX2/FMA already separate correction and pickup and use tiled mechanics. The [Windows trial](CPU_INSTRUMENT_DESIGN.md) identified long stretches where the next sample depends on the moving felt. The archived Windows coda trace averaged 2.14 ms of mechanics per 128 frames. The corresponding Mac diagnostic saw contact on all 240,000 samples in the last five seconds. A faster clear-damper case cannot fix that interval.

The [Linux x86-64 release measurement](LINUX_PERFORMANCE.md) averaged 3.632 cores over 142 seconds. Grouping the archived thread counters by worker creation order gives this approximate breakdown.

| Work | CPU seconds | Share |
| --- | ---: | ---: |
| Strings and voice helpers | 167.3 | 32% |
| Force conversion and projection | 97.5 | 19% |
| Correction | 96.1 | 19% |
| Mechanical integration | 60.5 | 12% |
| Pickup | 47.7 | 9% |
| Loss control | 45.3 | 9% |
| Host | 1.0 | <1% |

Even eliminating the entire string cost would cut total CPU time by only 32%, equivalent to a 1.48× improvement in CPU efficiency. Halving total CPU usage requires saving about 258 CPU seconds across several stages. Faster parallel execution can improve throughput while leaving total CPU usage high.

For exact output, prioritize the contact path and repeated string projection together. Profile a replacement 64×64 loss kernel with the same reduction tree on actual x86 hardware, and time the full dense section with correction and force projection active. Repacking the pickup alone had a small isolated gain on translated x86 and changed bits with fast floating-point compilation. It is excluded.

For a separate sound design experiment, factor the force-to-mode and mode-to-microphone matrices, then measure the complete stereo residual across strikes, releases, sustains and dense passages. A rank-`r` factorization of an `m × n` matrix costs `r(m+n)` products instead of `mn`. The [rank screen](../tests/rank_cost.py) measures the best unweighted matrix fit at each product budget. It ignores packing, cache and signal distribution. Those residuals cannot predict an audible difference or a whole-engine speedup. This branch keeps the full matrices.

| Products per matrix | Drive rank and residual | Microphone rank and residual |
| --- | ---: | ---: |
| Half | 176, −94.1 dB | 189, −73.4 dB |
| One third | 117, −63.6 dB | 126, −49.9 dB |

Even a cost-free implementation of both projections would leave roughly 72% of the measured Linux CPU load. A separate lower-cost model would also need to address string propagation, correction and contact, and would require sound approval.

## Reproducing the checks

Use the [normal build instructions](../README.md) in separate clean checkouts. Run the new VST3 host on each bundle on the **same machine**. The four-second test holds MIDI 32 through 95 at velocity 64 and records CPU and wall time separately from activation. A fresh optional file captures the interleaved stereo after removing whole lead buffers. Compare only captures from the same platform and backend. Keep the existing single-note and `--timing` tests as well.

```sh
# macOS
build/vst/aster-check "$PWD/build/vst/VST3/Release/GrandAster.vst3" --dense build/dense.f32

# Linux
bundle="$PWD/build/vst-linux/VST3/Release/GrandAster.vst3"
build/vst-linux/aster-check "$bundle" --dense build/default.f32
ASTER_FORCE_PORTABLE=1 build/vst-linux/aster-check "$bundle" --dense build/portable.f32
```

```powershell
# Windows
./build/vst/Release/aster-check.exe "$PWD/build/vst/VST3/Release/GrandAster.vst3" --dense build/dense.f32
```

The AU test uses the existing local `4.timeline` fixture identified in [the CPU design notes](CPU_INSTRUMENT_DESIGN.md). No performance data or audio is embedded in the plug-in. On Apple Silicon after building, use fresh output names for each run.

```sh
./tests/run.sh --score "$TIMELINE" 48000 512 142 offline build/candidate
./tests/run.sh --score "$TIMELINE" 48000 512 142 paced build/live
cmp build/candidate.f32 build/live.f32

lib=source/target/release/libaster_live_source.a
clang++ -O3 -std=c++20 -Inative tests/wire_forces.cpp "$lib" -framework CoreFoundation -o build/forces
build/forces 3 build/parallel.forces
build/forces 1 build/serial.forces
cmp build/parallel.forces build/serial.forces

clang++ -O3 -std=c++23 -Inative tests/stages.cpp build/engine.o "$lib" -framework CoreFoundation -framework Accelerate -o build/stages
build/stages assets "$TIMELINE" 20 8 build/native.f64
```

The [stage diagnostic](../tests/stages.cpp) reports mean milliseconds per 128 frames. On the portable path, pickup time covers only the last lane to arrive and mechanics includes any shared projection work and wait. Use wall time to compare throughput. The sum of overlapping stage clocks is unsuitable for process CPU comparisons.

To repeat the portable comparison on Apple Silicon, use the same Eigen and OpenSSL installations for both source trees, and build the Rust library in each tree first. Set `EIGEN` to the directory containing `Eigen/Core`, `OPENSSL` to the installation prefix and `DIAG` to the candidate's tests directory. Run these commands from each checkout separately.

```sh
clang++ -O3 -std=c++20 -march=armv8-a -ffast-math -DNDEBUG -DASTER_PORTABLE -DASTER_VST \
  -DEIGEN_MPL2_ONLY -DEIGEN_DONT_PARALLELIZE -I"$EIGEN" -I"$OPENSSL/include" \
  -c native/engine.cpp -o build/portable.o
clang++ -O3 -std=c++20 -Inative "$DIAG/stages.cpp" build/portable.o \
  source/target/release/libaster_live_source.a -L"$OPENSSL/lib" -lcrypto \
  -framework CoreFoundation -o build/portable-stages
build/portable-stages assets "$TIMELINE" 20 8 build/portable.f64
awk 'BEGIN { for (i=32; i<96; ++i) print 0,144,i,64 }' >build/held.timeline
build/portable-stages assets build/held.timeline 4 8 build/held.f64
```

Compare the two `portable.f64` files and the two `held.f64` files with `cmp`. Each CSV row covers the same number of blocks, so average its `wall_ms` column over the measured interval. Repeat with a full fixture on target hardware before making a release decision.
