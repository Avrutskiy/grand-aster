# Linux VST3 performance

These measurements cover RC6 through rc.6-linux.2. [RC7](RELEASE_RC7.md) retains AVX2 dispatch, accelerates activation and splits the portable renderer’s pickup work across three workers. See the [follow-up benchmarks](NATIVE_MEASUREMENTS.md).

The original Linux preview used the portable renderer on every processor. Its last worker ran the stereo correction and microphone projection in sequence. That worker occupied a full logical CPU throughout the dense test. More available cores could not help that serial path.

The x86-64 build now checks for AVX2 and FMA when constructing an instrument. The accelerated path uses the hash-verified x86 kernels for force conversion, projection, damper updates, tiled mechanics, convolution and microphone pickup. Correction and pickup run independently and the block becomes readable when both finish. Linux uses C++ semaphores, OpenSSL for model verification and normal OS scheduling. The Linux host adapter and Rust source remain shared. Only the specialized translation unit uses AVX2 compiler flags.

The [Linux preparation step](../vst3/linux/prepare.cmake) creates a separate copy of the [verified x86 sources](../vst3/windows/prepare.cmake) in the CMake build directory and applies the Linux bindings there. Windows retains its own source hashes and scheduling policy. ARM64 and x86-64 without both features use the portable renderer. Set `ASTER_FORCE_PORTABLE=1` before starting the host to select that renderer on an accelerated x86-64 machine.

## Real-time CPU tuning in rc.6-linux.2

The Linux x86-64 string renderer now detects AVX2 at runtime and works in 32-frame tiles. It preserves the order of the oscillator updates and the sums. The projection loop keeps its four rows of partial sums in registers. The renderer aligns the wire scratch space, projection weights and damping matrices for vector access. Idle voice helpers park immediately between jobs.

On the accelerated path, the plugin requests full CPU capacity while its private workers are runnable. Short bursts of periodic work can otherwise leave the processor running at low frequency. This Linux utilization hint can increase power draw. It leaves the host thread, scheduling policy, priority, CPU affinity and system governor alone. The request is best effort and skips workers with a non-default utilization range. Set `ASTER_NO_CPU_HINT=1` before launching the host to disable the request. The string renderer checks AVX2 independently of the native backend selected by `ASTER_FORCE_PORTABLE`.

The comparison used a software VST3 host on Ubuntu 24.04 with two Xeon E5-2690 v4 processors. Each run played the same 142-second timeline at 48 kHz with 512-frame buffers. Average cores are measured as process CPU seconds divided by audio seconds, excluding initialization. A missed deadline means the callback finished after its scheduled buffer ended. Workers can run between callbacks.

| CPU allocation | Build | Average cores | Longest callback | Processing overruns | Missed deadlines |
| --- | --- | ---: | ---: | ---: | ---: |
| Unrestricted | rc.6-linux.1 | 6.377 | 0.470 ms | 0 | 0 / 13,313 |
| Unrestricted | Tuned | 3.632 | 0.089 ms | 0 | 0 / 13,313 |
| Six physical cores | rc.6-linux.1 | 4.758 | 19.123 ms | 480 | 846 / 13,313 |
| Six physical cores | Tuned | 3.527 | 1.442 ms | 0 | 0 / 13,313 |

The six-core test restricted only the benchmark process with `taskset -c 0-5`. The plugin does not pin threads. Each row represents one run. The unrestricted CPU reduction was 43.0%. The result depends on the processor, its frequency policy and other work on the machine. CPU time does not measure energy use.

All four captures matched byte for byte, as did the separate six-strike pedal and reset test against rc.6-linux.1. With 256-frame buffers on the unrestricted machine, the tuned build averaged 3.589 cores and met all 26,625 deadlines. Every sample in the common 142 seconds matched the 512-frame run. Latency remained 1,056 samples at 48 kHz. These software-host results do not establish device underrun rates in a DAW.

## Original preview and rc.6-linux.1 measurements

Ubuntu 24.04, two Xeon E5-2690 v4 processors, 48 kHz, stereo float32, 512 frames per callback. The VST3 software host used the [same 142-second timeline](CPU_INSTRUMENT_DESIGN.md) with 2,124 strikes, 6,863 events and a final padded buffer. Each column describes one run per test. Other test jobs overlapped parts of these measurements. The final runs used the default scheduler without affinity changes. Wall time excludes initialization.

| Measurement | Original Linux preview | Accelerated Linux build |
| --- | ---: | ---: |
| Full offline render | 618.521 s | 87.697 s |
| Process CPU seconds per second of audio, offline | 14.416 | 5.154 |
| Slowest 938 consecutive callbacks, 10.005 s of audio | 49.529 s | 7.042 s |
| Scheduled misses in the eight-second timing test | 748 / 750 | 0 / 750 |
| Scheduled misses in the full paced test | Unmeasured | 0 / 13,313 |
| Reported latency | 1,056 samples | 1,056 samples |

The final paced run had zero processing overruns. Its longest callback took 1.993 ms, and the 99.9th percentile was 0.124 ms. Workers also run between callbacks. These measurements cover a software host on one machine. They do not establish device underrun rates, DAW performance, or throughput on the portable paths.

Steinberg’s validator passed all 47 tests. It reported an informational conversion issue for the sustain parameter when parsing the displayed value “Off”. The plugin processes 32-bit float audio. The accelerated translation unit compiled with GCC 13 on the Linux host. The full tested module was cross-compiled with Clang and reproduced byte for byte with a clean build.

## Output checks

At original gain, the accelerated live and offline outputs matched byte for byte. Both renderers produced 6,816,256 finite stereo frames and the first nonzero frame was 47,124 in both. The accelerated path uses a different floating-point evaluation order. Against the portable preview, the stereo RMS difference was 0.00006628 (−48.90 dB relative to the reference RMS), with peak absolute difference 0.002538. The RMS level changed by −0.00013 dB. The largest differences were concentrated around 54–56 seconds. These are numerical results. Audibility has not been evaluated.

The separate six-strike pedal and panic regression at 48 kHz had a relative RMS difference of −130.02 dB. Both paths were exactly silent from frame 432,017 through 481,054 inclusive, with the next strike starting at 481,055. The forced portable path reproduced the original reset capture byte for byte. The accelerated path also completed the 44.1 kHz, 256-frame reset test and reported 1,000 samples of latency.

After building on Linux x86-64, run the isolated E4 comparison and the short paced test from the repository root.

```sh
bundle="$PWD/build/vst-linux/VST3/Release/GrandAster.vst3"
python3 tests/linux_dispatch.py build/vst-linux/aster-check "$bundle"
build/vst-linux/aster-check "$bundle" --timing
```
