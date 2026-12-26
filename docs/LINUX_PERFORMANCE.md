# Linux VST3 performance

The original Linux preview used the portable renderer on every processor. Its last worker ran the stereo correction and microphone projection in sequence. That worker occupied a full logical CPU throughout the dense test. More available cores could not help that serial path.

The x86-64 build now checks for AVX2 and FMA when constructing an instrument. The accelerated path uses the hash-verified x86 kernels for force conversion, projection, damper updates, tiled mechanics, convolution and microphone pickup. Correction and pickup run independently and the block becomes readable when both finish. Linux uses C++ semaphores, OpenSSL for model verification and normal OS scheduling. The Linux host adapter and Rust source remain shared. Only the specialized translation unit uses AVX2 compiler flags.

The [Linux preparation step](../vst3/linux/prepare.cmake) creates a separate copy of the [verified x86 sources](../vst3/windows/prepare.cmake) in the CMake build directory and applies the Linux bindings there. Windows retains its own source hashes and scheduling policy. ARM64 and x86-64 without both features keep the original portable renderer. Set `ASTER_FORCE_PORTABLE=1` before starting the host to compare with the original Linux path.

## Measurements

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
