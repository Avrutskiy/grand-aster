# Grand Aster

Grand Aster is a physically modeled stereo grand piano. Each MIDI strike sets the strings and resonating body in motion. Version 0.1 includes one voicing, with a single output gain control.

[Beta downloads and recordings](https://github.com/Avrutskiy/grand-aster/releases) · [How the piano works](HOW_IT_WORKS.md) · [RC7 release notes](docs/RELEASE_RC7.md) · [Demo credits](DEMOS.md)

## Install the beta

| Download | Formats | Requirements |
| --- | --- | --- |
| [Mac disk image](https://github.com/Avrutskiy/grand-aster/releases/download/v0.1.0-rc.7/Grand-Aster-0.1.0-rc.7-macOS26-arm64-AU-VST3.dmg) | AUv2 and VST3 | Apple Silicon, macOS 26 or later |
| [Windows preview](https://github.com/Avrutskiy/grand-aster/releases/download/v0.1.0-rc.7/Grand-Aster-0.1.0-rc.7-Windows-x64-VST3-preview.tar.gz) | VST3 | Windows 10 or 11 x64, AVX2 and FMA |
| [Linux x86-64 preview](https://github.com/Avrutskiy/grand-aster/releases/download/v0.1.0-rc.7/Grand-Aster-0.1.0-rc.7-Linux-x86_64-VST3-preview.tar.gz) | VST3 | AVX2 and FMA for acceleration, portable fallback |
| [Linux ARM64 preview](https://github.com/Avrutskiy/grand-aster/releases/download/v0.1.0-rc.7/Grand-Aster-0.1.0-rc.7-Linux-aarch64-VST3-preview.tar.gz) | VST3 | ARM64, portable renderer |

RC7 loads faster and keeps the RC6 piano model and plug-in IDs. See the [release notes](docs/RELEASE_RC7.md) for measurements and limitations. The [checksums](https://github.com/Avrutskiy/grand-aster/releases/download/v0.1.0-rc.7/Grand-Aster-0.1.0-rc.7-SHA256SUMS.txt) cover all four downloads. Move the previous copy out of the host's search path before installing.

Quit your audio applications before installing. On Mac, open the disk image and copy `GrandAster.component` to `~/Library/Audio/Plug-Ins/Components/` or `GrandAster.vst3` to `~/Library/Audio/Plug-Ins/VST3/`. Use Finder’s **Go → Go to Folder** to reach these folders. The Mac builds are ad hoc signed and have not been notarized. macOS may block downloaded copies. You can build the source locally.

On Windows, open PowerShell in an empty folder and extract the download.

```powershell
tar -xf "$HOME\Downloads\Grand-Aster-0.1.0-rc.7-Windows-x64-VST3-preview.tar.gz"
```

Copy the entire `GrandAster.vst3` folder to `%LOCALAPPDATA%\Programs\Common\VST3`. Create the folder if needed. The Windows preview is unsigned. On an Intel i7-9750H, RC7 rendered a 142-second score in 100.3 seconds offline. Paced playback can still miss deadlines. Use offline export if playback breaks up. The instrument uses the CPU and needs no GPU.

On Linux, choose the VST3 for your host’s architecture. The build targets x86-64 and ARM64, including x86-64 processors without AVX2. Copy the complete `GrandAster.vst3` directory to `~/.vst3/` or to a VST3 search path in your DAW. If you have a preview archive, extract it there with `tar -xzf`. The supplied previews require glibc 2.35 or later, a C++ runtime providing `GLIBCXX_3.4.29`, and OpenSSL 3. The x86-64 preview selects the accelerated renderer when the CPU supports AVX2 and FMA. Other x86-64 CPUs and ARM64 use the portable renderer. See the [native benchmarks](docs/NATIVE_MEASUREMENTS.md) for software-host measurements on Linux x86-64. The portable renderer can be too slow for real-time playback. Hardware audio playback in a Linux DAW still needs verification.

Reopen the host and rescan plugins if needed. In REAPER, insert **VST3i Grand Aster** or **AUi Grand Aster** on a track. Drop in a MIDI file, or arm the track, enable input monitoring and select your keyboard.

## Play

In GarageBand, create a software instrument track. Open Smart Controls, expand Plug-ins and choose **AU Instruments → Avrutskiy → Grand Aster → Stereo** in the instrument slot. Play a MIDI keyboard, use Musical Typing or add a MIDI region.

| Control | Behavior |
| --- | --- |
| Notes | A0–C8, MIDI 21–108. All channels share one piano. |
| Velocity | Changes hammer speed and the character of the attack. |
| Sustain (CC64) | Values 64–127 lift the dampers. Values 0–63 let them return on released keys. |
| All Notes Off (CC123) | Releases held keys and respects sustain. |
| All Sound Off (CC120) | Silences the piano and clears sustain. |
| Output gain | Adjusts both channels from −60 to +12 dB. The default is −8 dB. The host saves this setting with the project. |

The plugin uses the host’s parameter view, MIDI input and audio device. The standard Mac build reports 11.33 ms of processing delay at 48 kHz and 12 ms at 44.1 or 96 kHz. Windows and Linux report 22 ms at 48 kHz and about 22.7 ms at 44.1 or 96 kHz. The keyboard, host and output device add their own delays. Allow a few seconds for initialization.

## Lower latency for live playing

This branch offers a shorter queue as a build option. RC7 downloads keep the original delay. The new build uses the same plug-in IDs. Keep one copy of each format in the host's scan path at a time. Quit the host before replacing a bundle, then reopen it and rescan.

| At 48 kHz | Standard | Low latency |
| --- | ---: | ---: |
| Apple Silicon AU and VST3 | 544 samples · 11.33 ms | 416 samples · 8.67 ms |
| Windows and Linux VST3 | 1,056 samples · 22 ms | 544 samples · 11.33 ms |

These numbers cover the plug-in alone. The interface and host buffers add delay. Shortening the queue leaves less time to handle late callbacks. Start with a 256-frame buffer and check for dropouts on your own system. See the [timing tests and limitations](docs/LIVE_LATENCY.md).

After installing the build prerequisites below, choose the command for your platform.

```sh
ASTER_LOW_LATENCY=1 ./build.sh        # Mac AU
ASTER_LOW_LATENCY=1 ./vst3/build.sh   # Mac AU and VST3, or Linux VST3
```

```powershell
./vst3/build.ps1 -LowLatency
```

Run the standard build command without the option to restore the usual queue. This setting stays fixed for the lifetime of the plug-in so the host can compensate for the reported delay.

## How the piano works

Felt compression, a flexible hammer shank, coupled strings, bridge forces and changing damper contact all contribute to the sound. A reduced model of the resonating body feeds two virtual microphones. The [mechanism guide](HOW_IT_WORKS.md) follows a strike through each stage and explains the approximations used in this version.

## Build the Audio Unit from source

Use an Apple Silicon Mac with macOS 15 or later, Apple command-line tools with C++23 support, and Rust with Cargo. The release candidate was built with Apple Clang 17 and Rust 1.99. The build targets the installed macOS major version by default.

```sh
./build.sh
./tests/run.sh
```

The first build downloads the Rust dependencies listed in the lockfile. The build verifies the model checksums and produces a self-contained, locally signed component.

Quit the host, then copy `build/GrandAster.component` to `~/Library/Audio/Plug-Ins/Components/`. Replace any older copy of Grand Aster. Reopen the host after macOS registers the component. To verify the installed version, run the following command.

```sh
auval -v aumu GAst Avrt -oop
```

## Build VST3 from source

Install Git, CMake 3.25 or later, and Rust with Cargo. On Apple Silicon use the tools listed above and run `./vst3/build.sh`. On Windows use Visual Studio 2022 with the Desktop development with C++ workload and the x64 MSVC Rust toolchain. Run `./vst3/build.ps1` in PowerShell.

On Linux, install a C++20 toolchain (GCC 11 or newer), Eigen 3.4 and the OpenSSL 3 development headers. On Debian/Ubuntu the additional packages are `build-essential libeigen3-dev libssl-dev`. Use CMake 3.25 or newer. Then run the build from the repository root.

```sh
./vst3/build.sh                # Build and test the VST3 bundle
./vst3/build.sh --package      # Also create a .tar.gz for this architecture
```

The build scripts check the model hashes, fetch the pinned Steinberg SDK, build the instrument and run both a note test and Steinberg’s validator. The Linux bundle is at `build/vst-linux/VST3/Release/GrandAster.vst3` and the archive is in `build/`. Mac and Windows put their bundles in `build/vst/VST3/Release/`. The Mac script builds the Audio Unit too.

## Checks and scope

The Audio Unit test host initializes the built component on a 256 KiB thread stack and checks MIDI, gain recall, panic, latency and rendering with changing buffer sizes at 44.1, 48 and 96 kHz. Run `./tests/run.sh --timing` for a silent, paced 64-key test. It reports callback overruns and missed deadlines, including late wakes of the test host.

Run `./tests/run.sh --sleep` to check offline rendering, wake-up after silence and a sustained chord at 44.1 and 48 kHz.

The instrument uses several worker threads per instance. Instances in the same host process share read-only model tables. When all keys and the sustain pedal are released and both channels stay below −160 dBFS before gain for half a second, the engine pauses and outputs silence. This can take several seconds after loading or after the last note. MIDI wakes the engine, and the host clock continues throughout the pause. Timing depends on the host, buffer size, other tracks and available CPU time. Half-pedaling and soft-pedal controls are outside the scope of v0.1.

## License and credits

The software is available under [GPL-3.0-or-later](LICENSE). See the [credits and physical references](CREDITS.md) and [dependency notices](THIRD_PARTY.txt).
