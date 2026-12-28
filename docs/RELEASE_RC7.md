# Grand Aster 0.1 beta · RC7

[Downloads and recordings](https://github.com/Avrutskiy/grand-aster/releases/tag/v0.1.0-rc.7) · [Installation](../README.md#install-the-beta) · [Demo credits](../DEMOS.md)

RC7 brings macOS, Windows and both Linux architectures into one release. Replace the previous bundle with the new one. The plug-in IDs, model bank, host controls and reported latency are unchanged. Mac build 261 includes the AU and VST3 for Apple Silicon. Windows and Linux remain VST3 previews.

## What changed

- All platforms skip preparing a second acoustic renderer that the plug-in never uses. Instances with the same model can share the immutable string tables while keeping independent voice and pedal state.
- Apple Silicon runs the microphone and correction work in parallel, uses NEON for string projection and skips the coupled damper calculation when the felt stays clear. A paired Mac AU test measured 1.30× offline throughput. Short buffers can still miss deadlines.
- Windows keeps the RC6 audio workers and their scheduling. In three fresh processes on an i7-9750H, median activation fell from 19.189 s for RC6 to 1.530 s for RC7. This measures activation after loading the module. Playback throughput changed little.
- Linux x86-64 still selects AVX2 and FMA when available. That path had much faster activation and essentially unchanged sustained throughput. Linux ARM64 and the x86-64 fallback split microphone work among three workers. The fallback processed a 20-second excerpt 2.12× faster on the test Xeon but still needed 33 seconds. ARM64 throughput has not been measured.

The [optimization experiment](PERFORMANCE_EXPERIMENT.md) and [native comparisons](NATIVE_MEASUREMENTS.md) describe the paired tests. The experimental Windows build parked idle workers immediately. RC7 retains the earlier 200 µs spin interval because the experiment missed more deadlines.

## Release checks

The same 142-second sequence of 6,863 MIDI events ran at 48 kHz with 512-frame buffers. These single offline runs exclude initialization. Each stereo float32 result matched its own earlier release byte for byte, including the final buffer padding.

| Plug-in | Machine | Offline time | Latency in samples | Reference |
| --- | --- | ---: | ---: | --- |
| Mac AU | Apple Silicon | 62.62 s | 544 | RC6 |
| Mac VST3 | Apple Silicon | 65.74 s | 544 | RC6 |
| Windows VST3 | Core i7-9750H | 100.305 s | 1,056 | RC6 |
| Linux x86-64 VST3, AVX2 | Dual Xeon E5-2690 v4 | 68.25 s | 1,056 | rc.6-linux.2 |

The Windows paced test under background load missed 36 of 13,313 scheduled deadlines. Thirteen processing calls exceeded the 10.67 ms period. Consider a larger buffer or offline export if audio breaks up. All timings come from software hosts. DAW and device performance will vary.

Mac, Windows and Linux x86-64 passed all 47 Steinberg validator tests. The AU passed variable-buffer, live/offline, sleep and wake checks. The Linux ARM64 package was cross-built and checked for the target architecture, version, code hash and model data. The [release workflow](../.github/workflows/checks.yml) also runs a dense chord and the validator on the published Linux downloads.

The Mac plug-ins are ad hoc signed and have not been notarized. Windows is unsigned. The recordings and their credits are unchanged from RC6. The release includes the matching source, SHA-256 checksums and a playback verification report.

## Check an extracted bundle

Use the [build instructions](../README.md#build-vst3-from-source) for local builds. The [Mac source manifest](https://github.com/Avrutskiy/grand-aster/blob/v0.1.0-rc.7/tests/mac-rc7-source.sha256) covers 63 inputs. Windows prepares and checks [73 inputs](https://github.com/Avrutskiy/grand-aster/blob/v0.1.0-rc.7/vst3/windows/source.sha256) before it compiles. The Windows preview was built with MSVC and the RC7 Rust library, using the existing SDK libraries. Linux previews use GNU/Linux sysroots with glibc 2.35.

From the tagged source tree, run one of these commands with the path to the appropriate extracted bundle.

```sh
python3 tests/verify_release.py mac-au /path/to/GrandAster.component
python3 tests/verify_release.py mac-vst /path/to/GrandAster.vst3
python3 tests/verify_release.py windows-vst /path/to/GrandAster.vst3
python3 tests/verify_release.py linux-x86_64 /path/to/GrandAster.vst3
python3 tests/verify_release.py linux-aarch64 /path/to/GrandAster.vst3
```

The check compares the executable instruction section on Mac and Windows, the complete stripped module on Linux, and the version and model data on each platform. Compiler and SDK differences can change the bytes in an independent build.
