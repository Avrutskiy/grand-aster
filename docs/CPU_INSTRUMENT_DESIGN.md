# CPU design for a real-time instrument

RC6 builds the tuned Windows sources under `build/windows-source/`. The [Windows source differences](../vst3/windows/qualified-source.patch) include the worker placement, host lookahead, tiled mechanics, damper inverse and force conversion used for the Windows timings below. The Mac build uses the source paths linked in the text.

Grand Aster’s receiver advances 1,408 modes every sample. When the E4 damper is clear of the strings, 22 groups of 64 modes can each advance through a sequence of samples while their loss coefficients remain in cache. When the felt touches, all groups contribute to the force on one moving head. The head changes the very next state. This distinction determines which work can move across time while preserving the sound.

## Follow one sound-producing block

| Stage | Reads | Produces or retains |
| --- | --- | --- |
| Strike and strings | Sample-offset MIDI, previous hammer and string states | Bridge and front-support forces for 236 strings, 472 ports in fixed order. Restrikes use the existing string motion. |
| Force conversion and projection | Current and previous port samples, fixed filter and drive tables | Time-aligned port forces and a modal drive for each of the 128 native samples. The correction filter can start once the port forces are ready. |
| Damper controls | Held keys, CC64, previous lift and the absolute sample clock | A lifter trajectory and a new modal loss operator when one or more of 66 modelled key losses changes. Preserve the sample at which the new coefficients take effect. |
| Receiver mechanics | Modal drive, current loss operator, previous modal and head states | New modal displacement, velocity, head state and acceleration. An intervening control change splits the block. |
| Stereo output | Acceleration on one branch, converted port forces on the other | Two virtual microphone responses plus the stereo correction, with their existing channel gains, delays and tails. A block can be published after both branches finish. |

The source uses helpers when a render span has at least 24 active voices. Distinct positive strikes with separate voice slots can be prepared together. A simultaneous pedal change, a release or two events on the same key preserve caller order. This keeps small jobs on the source thread and limits parallelism to independent state.

The native clock is 48 kHz. A 128-sample block spans 2.667 ms. The host can request different block sizes or rates. Its adapter keeps integer sample phase and stable arrival order for simultaneous MIDI. It submits a completed block as soon as the last possible input for it is known. Initialization builds the model tables, scratch buffers and worker threads. [Rust force source](../source/engine/crates/piano-core/src/engine/wire_source.rs) · [Native pipeline](../native/engine.cpp) · [Host adapter](../plugin/adapter.hpp)

At full port activity the force projection is a `128 × 472` by `472 × 1408` product, about 85.1 million multiply-adds per native block. The dense loss application takes `128 × 22 × 64²`, about 11.5 million. The Mac baseline’s modal microphone projection takes `128 × 1408 × (2 × 259)`, about 93.4 million. These operation counts describe different memory access patterns and precision. A large regular matrix product can run faster than a smaller multiply interleaved with serial contact updates. Measure elapsed stage time on the target CPU.

## Decide whether an operation can be omitted

| Proposed change | Condition that makes it eligible | State or arithmetic to preserve |
| --- | --- | --- |
| Skip an inactive port in drive projection | Every **converted** sample of the port in this block is zero. Keep the port ordering of the retained operands. | A raw block of zeros can still have converted output from filter history. Even a completely silent drive leaves the receiver and its stereo tails free to ring. |
| Reuse control coefficients | Every element of the effective 66-key weight vector equals the previous value. Initial state requires its own calculation. | Advance lifter and control time normally. A held key or moving head can change the response independently. A small coefficient change can cross a binary32 rounding boundary. |
| Skip a correction FFT | Its complete input partition has zero signal. Older nonzero partitions contribute until their scheduled output has drained. | Maintain partition phase, circular history and overlap sums. The current correction bank spans 6,144 samples per port and channel. |
| Advance mode groups independently over time | No felt patch can compress on **any** sample of the proposed segment. Use a bound on the provisional trajectory, described below. | Keep the contact-capable sample loop, unmodified input and uncommitted state available for a failed bound. |
| Suspend an entire idle instance | All keys and pedal are up, and both pre-gain channels have remained below the existing `1e-8` threshold for 188 consecutive native blocks. | This is an explicit voicing/runtime policy. Retain the host clock, MIDI wake-up, gain and pipeline delay. Lowering the threshold or shortening the wait changes that policy. |

The control matrix has a different lifetime from the vector it multiplies. In a reconstruction of 844 coda updates checked against the Windows update addresses, all 76,144,640 evaluated binary32 coefficients, including the initial state, were nonzero. After the last update, the matrix stayed constant while the modal velocity vector changed every sample. Prepacking that matrix once is valid. Reusing the preceding matrix-vector result would change the sound. [Damper model](../native/mechanics.hpp) · [Partitioned correction](../native/convolve.hpp)

When many keys share the same loss weight `c`, precompute the sum of the maps `D_j` over all 66 keys once. Assemble `D = rest + c * sum_j D_j + sum_j (w_j - c) * D_j`. Only keys for which `w_j != c` appear in the final sum. This reduces map reads during pedal changes and preserves the existing accumulation sequence if the choice of `c`, key order and floating-point operations stay fixed. Rebuild from the rest map on each accepted change to avoid cumulative drift.

### Contact needs a bound over the whole segment

The Windows trial 19 single-head path proposes a trajectory with the head driven by gravity, drag and lifter support. Let `peak[i]` be the largest absolute displacement of mode `i` before a sample update on the corresponding provisional string trajectory. Each patch `m` reads a linear combination of two projections `P0` and `P1`, weighted by `r[m]` and `u[m]`. An upper bound for every patch displacement throughout that segment is

```
weight[i] = max over m of (abs(r[m]) * abs(P0[i]) + abs(u[m]) * abs(P1[i]))
upper     = sum over i of peak[i] * weight[i]
```

The implementation commits the provisional state only if the minimum head height exceeds `1e-12 + (1 + 1e-9) * upper`, in metres. Its 0.5 mm height screen merely determines when the attempt is worthwhile. A failed bound replays the segment in sample order. In a complete native Mac physical replay of the Chopin score, positive total felt force occurred on **all 240,000 samples from 137 to 142 s**. Lowering the height screen cannot accelerate that interval. A Windows stage trace independently measured 2.141 ms per mechanics block there. The force count and the stage times came from different runs and different machines.

## Keep the arithmetic that defines the reference sound

Modal displacement, velocity, contact and the damper solve use binary64. For step `h = 1/48000`, the loss coefficient applied inside the loop is `float32(inv(I + h*D/2) - I)`, where `D` is the group loss matrix. The right-hand side is accumulated in binary64, narrowed for the dense 64×64 binary32 multiply, then combined with the original binary64 right-hand side. Record both cast locations, any fused multiply-add, and the final reduction tree before changing the layout. Algebraically equivalent sums can round differently. Distinguish exactness against each platform’s existing build from cross-platform numerical agreement.

| Change tested | What the comparison established |
| --- | --- |
| Windows AVX2 four-row loss multiply | Independent output rows can share loaded inputs while preserving each row’s two eight-lane FMA chains, lane folds and final addition. Transposing eight outputs into the SIMD lanes also matched 1,081,344 tested float outputs. Its fastest variant took 21.4% longer on a 22-group workload under Rosetta, before packing costs. |
| Windows guarded damper inverse | A binary64 block Cholesky solve works on one symmetric triangle. Near a binary32 midpoint, the candidate recalculates the affected columns with the reference Eigen factorization. The MSVC kernel check measured 22.243 vs 69.254 µs/group and matched all 352,518,144 coefficients from 3,912 actual control records. The midpoint guard needs revalidation for another bank, compiler or reference solver. |
| Shorter microphone FFT | A 256-point partitioned Windows candidate retained all impulse-response taps. Its full-piece peak difference from trial 18 was `7.08e-8` at original gain, RMS `7.41e-9`. It failed the bitwise audio criterion even though throughput improved. The selected Windows binary kept its original microphone arithmetic. |

Force projection is also part of the numeric contract. In the baseline, 1–39 active ports use a binary64 matrix product and 40 or more use binary32. The folded force converter includes a distinct startup matrix and a 45-block repeating phase. It already has its own rounding relative to the original three-pass resampling calculation. A replacement should compare with the accepted converter and retain startup, reset, every phase, port accumulation order and the precision transition. [Force converter](../native/transfer.hpp) · [Model bank](../native/bank.inc)

## Apple Silicon implementation and component checks

The Mac working build keeps its Accelerate loss solver, per-sample moving-head mechanics and dense microphone projection. Its native data-layout changes are listed below. The clearance tile and guarded Eigen repair described above belong to Windows trial 19. Each row gives the comparison with the previous native Mac calculation. These tests isolate the changed component. Full-score timing is a separate measurement.

| Implemented change | What was verified on Mac |
| --- | --- |
| **Pack damper matrices at load.** Verify the original bank bytes, retain the 2,080 entries of each 64×64 symmetric triangle, assemble that triangle, then use the existing Accelerate LAPACK factorization and inversion. | The rest state and 32 distinct weight vectors sampled from the archived Windows control trace exercised all 22 groups on Mac, or 726 matrices. All 1,510,080 assembled binary64 inputs, 2,973,696 binary64 inverse entries and 2,973,696 stored binary32 corrections matched the baseline bit for bit. |
| **Restrict each force conversion to its active columns.** For the 472-port bank, four 32-row bands cover the native block. Each band omits only leading and trailing columns whose filter coefficients are exactly zero in all of its rows. The products still use Accelerate SGEMM. | The isolated conversion took 12.2 µs versus 23.8 µs with the full columns, with zero differences in 2,779,136 binary32 outputs. This test covers startup and all 45 repeating block phases. |
| **Store each correction input once.** Keep one 2,048-frame circular history per port and copy a wrapped FFT window into existing scratch. The same FFT plan reads the same time-ordered samples and uses its original coefficients and output schedule. | Input-history storage fell from 7,733,248 to 3,866,624 bytes per instance. Across 472 ports, 224 blocks and four resets, all 57,344 stereo binary64 output values matched bitwise. |

A second Mac audit compared the rest state and **all 3,912 archived control records** in sequence. Across 86,086 matrices, all 179,058,880 packed binary64 inputs, 352,608,256 binary64 inverse entries and 352,608,256 stored binary32 corrections matched bitwise. This includes repeated control vectors. The 33-state audit supplied the independent equation check. For `A = I + hD/2`, the worst estimated infinity-norm condition number was 1.086014. The worst binary64 residual `‖AX − I‖∞` was `1.99858e-15` with ordered accumulation and `1.50614e-15` with compensated accumulation. The largest error in narrowing an inverse-minus-identity entry to binary32 was `3.72239e-9`. With the stored correction, the worst residual was `4.04106e-9` and the worst normalized residual was `1.93722e-9`. The residual checks evaluate inversion and storage. A full stereo comparison must also cover per-sample products and propagation through the performance. [Mac control assembly and force bands](../native/engine.cpp) · [Packed solve](../native/mechanics.hpp) · [Correction history](../native/convolve.hpp)

A Mac VST3 diagnostic exposed an additional numeric dependency inside Accelerate. All 176 traced 256-point forward correction FFTs received identical input samples and returned different output bits in two builds. An isolated control kept the real buffer and input fixed and moved only the imaginary scratch buffer. At an address congruent to 0 modulo 256, 412 of 512 output scalars differed from the archived layout at offset 176. The larger forward transforms matched in the diagnostic capture. Record the FFT size, library version, compiler mode and scratch alignment when qualifying a replacement on a specific machine. The selected implementation allocates scratch once and enforces the format’s original real/imaginary addresses modulo 256 bytes. For the short tier these offsets are `0/176` for VST3 and `144/144` for AU. Both longer tiers use `0/0`. Coefficient generation, forward transforms and inverse transforms all use these buffers. The Mac evidence files `fft-localization.txt` and `fft-alignment.txt` record the trace and the controlled offset sweep.

Beyond the C++ receiver, the Rust source reuses a bridge projection for front-support forces only when the immutable per-mode weights have the required bitwise sign symmetry. The generic projection handles other layouts. It precomputes the two fixed damper landing impulses for its immutable wire model and packs complete front/bridge pairs together. The original scatter handles other port orders. These optimizations preserve the independent wire signals required by the receiver. [Wire projections](../source/engine/crates/piano-core/src/modal.rs) · [Damper impulses](../source/engine/crates/piano-core/src/engine/wire_source.rs) · [Port packing](../source/src/lib.rs)

### Mac VST3 full-score check

On the M1 Pro, both the archived RC4 VST3 and the rebuilt VST3 rendered all 6,863 events and 2,124 strikes at 48 kHz, with 512-frame host callbacks and 544 samples of reported latency. All 13,632,512 interleaved binary32 samples matched, including the final padding. Peak and RMS error were both zero. The full stereo SHA-256 was `471dcc70b1d1b04d87bbfbf37e766933ce8836cb3eac5baf27dee11b897cd022`. The separate 48 kHz reset fixture matched all 1,152,000 float samples. At 44.1 kHz with 511-frame host blocks, the reset fixture matched all 1,057,770 float samples and reported 529 samples of latency.

| Full-score offline VST3 take | Wall seconds | Process CPU seconds per second of audio | Worst sliding 10-second headroom |
| --- | ---: | ---: | ---: |
| Archived Mac RC4 | 69.805 | 2.066 | 40.0739% |
| Before live worker scheduling changes | 66.501 | 1.895 | 49.4759% |
| Periodic workers for every VST3 real-time call, intermediate build | 64.282 | 1.865 | 48.4984% |
| Selected Mac VST3 with callback pacing detection | 68.535 | 1.909 | 35.0532% |

These unpaced runs on the same laptop were taken on battery with background CPU activity. In its measured take the selected VST3 matched the full-score PCM, used 7.6% less process CPU per audio second than RC4 and cleared the 25% headroom target. Its slowest ten seconds had 35.05% headroom, below RC4’s 40.07%. Repeated measurements would be needed to characterize the difference under variable load. The Windows and Mac captures each use their own platform reference.

The same paced timer host exercised 13,313 callbacks per take. The table counts a processing overrun when the call itself exceeds the period. A scheduled miss counts any completion after its deadline. Each take produced the exact full-score PCM.

| Paced Mac VST3 take | Processing overruns | Scheduled misses | Already past deadline at entry | Processing p99.9 | Maximum processing |
| --- | ---: | ---: | ---: | ---: | ---: |
| Earlier build with ordinary worker scheduling | 34 | 110 | — | — | — |
| Private trial of periodic workers | 0 | 0 | 0 | 1.028 ms | 1.524 ms |
| Intermediate repo build, periodic on every real-time call | 8 | 32 | 9 | 9.0525 ms | 17.4535 ms |
| **Distributed VST3 with callback pacing detection** | **11** | **47** | **37** | **10.0944 ms** | **63.7768 ms** |

The intermediate version failed two SDK accelerated-host cases. The distributed binary observes the VST3 callback cadence before enabling periodic workers and passes all 47 SDK validator checks. With ordinary background use, its full-piece paced take missed the zero-miss target even though its separate unpaced run cleared the 25% headroom target. For 37 of the 47 missed deadlines, the current process call started too late to finish on time. Earlier instrument work and system activity could both affect entry time. These clocks alone cannot assign a cause to those late starts.

### Mac Audio Unit full-score check

The archived RC4 AU’s paced capture and the rebuilt AU’s offline capture also matched every full-score float sample and the Mac VST3 SHA-256 above. Both AU builds reported 544 samples of latency. The delivered AU rendered the full score offline in 66.636 s and left 47.7069% headroom in its worst sliding 10 seconds. An earlier build with the same AU processing and scheduling took 69.516 s and left 45.3063%. The archived paced AU had 3 processing overruns and 9 scheduled misses. Under the same paced AU host, the selected AU had zero overruns and zero scheduled misses on the first take, then 2 overruns and 7 scheduled misses on repeat. Their 99.9th-percentile processing times were 1.614 and 1.986 ms respectively, and both takes matched the full-score PCM. This distinction matters when a repeated zero-miss result is required. The Mac evidence package is `Grand_Aster_Mac_CPU_20261203_20`.

## Worker scheduling and delay

The Mac baseline uses Accelerate for dense force projection, LAPACK for the damper inverse and vDSP for the partitioned correction. Its microphone calculation projects accelerations to 259 stereo taps and overlap-adds the result. The baseline has five native pipeline workers, including the source worker, and two additional Rust voice helpers. Together with the host callback this gives eight instrument/host execution roles. Single-threaded BLAS on the pipeline workers avoids adding a library worker team inside each scheduled job. The Windows trial 19 candidate used AVX2/FMA, a separate microphone stage, and six instrument workers assigned to separate physical cores only on its eligible six-core, twelve-logical-processor topology. Each assigned worker could use either SMT sibling. The host’s audio thread retained its own placement. These Windows measurements identify the separately built trial 19 binary, SHA-256 `42a278f245c26f1c8b5c401bf720b06c91e5be7150a5b06c89424053b657f5ac`. [Mac worker policy](../native/priority.hpp) · [Windows helpers](../native/win_workers.hpp)

The selected Mac AU and VST3 carry a scheduling flag on each submitted slot, so a change of host mode cannot reclassify work already in flight. The five native workers request Mach time-constraint scheduling for eligible slots and restore their previous policy for the others. The AU selects directly by live/offline mode. The VST3 also checks the time between calls and the idle gap after the preceding return, since a scanner can request `kRealtime` while calling as fast as possible. Its bounded score increases with regular calls and decreases with irregular ones. A score of three enables periodic scheduling and zero disables it. Warm-up, offline and prefetch use ordinary scheduling. The existing worker count, queues and pipeline lead are unchanged. [VST3 pacing detector](../vst3/plugin.cpp) · [Worker implementation](../native/engine.cpp) · [Per-slot submission](../plugin/adapter.hpp)

| Delay at 48 kHz | Mac AU/VST3 | Windows VST3 |
| --- | ---: | ---: |
| Existing scheduling lead | 4 × 128 samples | 8 × 128 samples |
| Force converter delay | 32 samples | 32 samples |
| Plugin-reported delay | 544 samples, 11.333 ms | 1,056 samples, 22.000 ms |

At other supported host rates the adapter adds the 32-native-sample radius of its causal output converter. Measure onset and query the plugin latency with the same host rate before and after a change. Device buffers and host scheduling add separate delays. A worker can consume slack already available in the pipeline. Holding an additional audio block would change the latency contract. [Adapter latency calculation](../plugin/adapter.hpp)

## Qualify throughput, deadlines and sound separately

The Windows trial used the complete 142 s Chopin performance, 2,124 strikes, at 48 kHz and 512 host frames. The frozen `4.timeline` has SHA-256 `d0ca5e62ee657b413bacc5794514fdce71815e99a33bb3c046d50d733b1e99d6`. The original-gain interleaved stereo hash for its 13,313 callbacks, including the final padding, was `2b35d0421a5fc5e9ea5a4d8f8269268456ed96af2f99313a0b896175fa31a537` against the trial 18 reference. A separate six-strike reset fixture checked pedal, panic, silence and the first subsequent strike. The selected build preserved both streams on the measured tests.

| Measurement | Definition | Windows trial 19 on the i7-9750H |
| --- | --- | --- |
| Whole-run real-time factor | Wall seconds divided by audio seconds for an unpaced run. State the convention when quoting a reciprocal speed. | Average throughput can hide a slow passage. Accumulated process CPU seconds can exceed wall seconds when workers execute in parallel. |
| Worst sliding 10 s | Reconstruct elapsed completion time for every window of 938 host callbacks, divide by the number of 128-frame periods, then compute `100 * (1 - measured_ms / 2.666667)`. A 25% margin requires ≤2.0000 ms/128. | Two quiet unpaced runs measured 1.98751 and 1.97493 ms/128, giving 25.47% and 25.94% headroom. |
| Paced callback timing | Count processing time over 10.6667 ms and finishes after their scheduled deadline separately. A short callback can finish late after a late entry. | Two quiet runs had 2 and 9 processing overruns, and 3 and 25 scheduled misses. None fell in the four original stall windows. |
| Hardware-driven service | Use the actual negotiated engine period. Keep application work, wake-to-submit time, padding, device clock and driver telemetry as distinct measurements. | Realtek shared mode negotiated 480 frames, 10 ms. Of 14,198 steady callbacks, two VST calls and two submissions exceeded one period. The device clock never passed submitted audio. A driver underrun count was unavailable. |

In the original Windows run, 413 of the 480 late callbacks entered after their completion deadline had already passed. Trace the **first** delayed call and its prerequisites. At 73 and 121 s, subsequent traced runs spent about 97 ms of the preceding 100 ms waiting along consecutive mechanics blocks. Replaying the exact recorded loss updates cleared both bursts, supporting contention between control work and the serial mechanics path. At 54 s the archived buildup supports a throughput problem, but the individual trigger remains unresolved. The original 66 s jump from 0.052 to 23.716 ms did not reproduce on the traced runs. Its cause remains unknown.

The two score hosts store different callback clocks. The Mac AU score host records duration and elapsed time since the start of the take. For callback `j` starting at index zero, subtract `(j+1) * frames/rate` from its elapsed finish time to obtain lateness, using consistent units. The Windows timer host already records that signed difference in milliseconds. Use each schema when reconstructing rolling times. Save the original MIDI timeline, host executable, model hashes, raw stereo and both clocks so the calculation can be repeated. [Mac score host](../tests/score.hpp)

The Windows results come from the separate `Grand_Aster_Windows_CPU_20261203_19` evidence package. Its `cert19offA/B`, `cert19liveA/B`, `cert19hw` and `cert19reset` captures, trial 19 checklist and `evidence/Coda_contact` and `evidence/Coda_damper` directories identify the individual measurements. The separate `aster_cpu19/contact9/bench.log` records the x86 transpose screen with synthetic finite data on a Mac under Rosetta. It measures the kernel alone.

To repeat the Windows comparison, run `Repeat19.ps1` in the packaged Tools folder. Its standard suite keeps two paced takes, two unpaced takes and a reset capture in a fresh directory. On Mac, the AU score harness accepts the same timeline on its original 44.1 kHz event clock. From this checkout, supply the path to the fixed timeline and a fresh output prefix for each test.

```sh
./tests/run.sh --score /path/to/4.timeline 48000 512 142 offline chopin-off-A
./tests/run.sh --score /path/to/4.timeline 48000 512 142 paced chopin-live-A
```

## Reuse the design for another instrument or several instances

1. Draw the feedback paths. A linear body driven one way by an exciter can process different modes or speakers in parallel. A fixed impulse response is an option for a time-invariant branch with known initial state. A changing loss operator or moving contact still needs its live state. A bow, reed or felt that receives displacement back from the resonator introduces a sample-to-sample dependency. Write down what would prove the interaction inactive before skipping it.
2. Separate fixed tables from per-instance history. Grand Aster’s loader caches the most recently loaded bank by path through a weak pointer. Active instances that share it keep it alive. A family of instruments that alternates among many banks can use one weak entry per bank identity at initialization. Each instance owns its MIDI clock, string and head state, controls, filter history, output queue and scratch. A new bank needs new eligibility checks for dimensions, loss-matrix conditioning, support patterns and contact bounds.
3. Budget physical cores for the whole host. A placement that helps one instrument can concentrate the same roles from a second instance on the same cores. Measure one, two and several independent instances playing together, including staggered attacks, overlapping pedal returns and long tails. Check every instance’s deadlines and the host’s device period.
4. Exercise boundaries with live inputs. Include a strike from rest, a restrike during decay, same-frame pedal and note events, non-block-aligned panic, the first strike after reset, and a silent-to-active transition at each supported host rate. Compare sample counts, gain, latency, nonfinite values, original stereo and any final padded block. Keep one full-piece paced test and one unpaced sustained-load test alongside the targeted fixtures. [AU integration tests](../tests/host.cpp) · [VST3 build and checks](../vst3/)

## Execution checklist

- [ ] **Freeze the baseline.** Save the source revision, compiler flags, plugin and bank hashes, CPU, OS, host, rate, callback size, reported latency, MIDI hash and gain. Retain the full original stereo and callback clocks from a quiet run. Record wall time and process CPU time separately.
- [ ] **Choose one measured cost.** Find the first late callback or slowest rolling window. Follow the dependency that delivered the last required output. Write down the proposed change, its eligible inputs and its fallback. Use shared code for a structural property of the model. Put an instruction-set reduction, BLAS layout or scheduler preference in the matching backend.
- [ ] **Check the changed calculation.** Compare stage output and persistent state against the same-platform baseline over clear, contact, control, reset and fallback cases. For a damper change, compare the assembled triangle, binary64 inverse and stored binary32 correction. Independently form `A = I + hD/2` and test `AX = I` with both the computed inverse and `X = I + delta32`. Report `‖AX − I‖∞`, its normalized value `‖AX − I‖∞ / (‖A‖∞ ‖X‖∞ + 1)` and the largest group error. The infinity norm is the maximum absolute row sum.
- [ ] **Check the sound and delay.** Render the complete piece and reset fixture at original gain. Count frames and nonfinite samples. Record both SHA-256 values, the number of differing float bit patterns, first differing frame/channel, peak absolute error and RMS error across both channels. Check reported latency and observed onset. For an exactness requirement, one differing bit is a failed comparison.
- [ ] **Keep or revert the change.** Retest the full instrument with one variable changed per comparison. Restore the reference path if sound, state, latency or the eligibility fallback fails. Keep a faster microkernel as an experiment if the full workload regresses or repeated runs leave the gain unresolved.
- [ ] **Sign off each gate.** For the 48 kHz / 512-frame Windows target, require two quiet full-piece paced runs with zero overruns, zero scheduled misses and p99.9 ≤8 ms, plus two unpaced runs with every sliding 10-second interval ≤2.0000 ms/128. Require exact reset audio and silence. Report actual device-period observations separately. Publish failures, raw evidence, the selected build hash and the scope of each pass.
