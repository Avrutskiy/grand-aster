# Grand Aster 0.1 beta · RC6

RC6 corrects the Windows performance regression in RC5. It restores the i7-9750H tuning for damper updates, contact-free motion, wire forces, block submission and worker placement. The Apple Silicon AU and VST3 retain their independently qualified implementations. The two platforms share the same instrument model.

## Downloads and playback

The Mac disk image contains AU and VST3 for Apple Silicon on macOS 26 or later. The Windows preview contains an x64 VST3 for Windows 10 or 11 with AVX2 and FMA. See the [installation instructions](../README.md#install-the-beta). The Mac plug-ins are ad hoc signed. The Windows preview is unsigned. Sustain uses on/off CC64.

In the 142-second Chopin test at 48 kHz and 512 host frames, RC5 took 156.9 seconds on the i7-9750H. RC6 took 108.0 and 101.7 seconds in its first two offline runs. Creative Cloud was active during the first. The two paced runs recorded zero and three scheduled deadline misses. Each run matched all 13,632,512 Windows reference samples and reported 1,056 samples of latency. These are software-host measurements. The [RC6 source tag](https://github.com/Avrutskiy/grand-aster/tree/v0.1.0-rc.6) remains available. [RC7](RELEASE_RC7.md) supersedes these downloads.

## Reproducing the two builds

The normal build commands are in the [README](../README.md). On Windows, the build prepares the qualified source under `build/windows-source/` and verifies [73 input hashes](../vst3/windows/source.sha256) before compiling. The [source patch](../vst3/windows/qualified-source.patch) preserves the Windows implementations where they differ from the Mac source. From a source checkout, `cmake -P vst3/windows/prepare.cmake` performs this step on either system. The release module was linked on the qualification laptop with MSVC 14.44, the original SDK objects and the archived trial 19 Rust static library (SHA-256 `26f80f946abb88b8c04c8fd2c3f83d6ba9637d64e84990e95aaf59d2450c1426`). The normal build compiles that library from its verified source.

The Mac build has a separate [62-file source manifest at the release tag](https://github.com/Avrutskiy/grand-aster/blob/v0.1.0-rc.6/tests/mac-rc6-source.sha256). Compared with the archived Mac tuning, the VST3 version and CMake paths changed. All 17 Mach-O sections in the released AU matched the tuned AU. Of the 18 VST3 sections, the only difference was its RC version string. The Windows module’s executable instructions matched the tuned trial 19 module.

With the RC7 checkout, run `python3 tests/verify_release.py --rc6 PLATFORM BUNDLE` against each extracted download. The platform argument is `mac-au`, `mac-vst` or `windows-vst`. The check verifies the RC6 identifier, packaged model data, embedded model bytes and the executable instruction hash for that platform. Compiler changes may require fresh performance qualification. Full-score playback and timing are measured separately.
