# Grand Aster

Grand Aster is a stereo piano instrument for Apple Silicon Macs. It generates each strike from MIDI velocity and keeps the strings and the shared resonances ringing between notes. Version 0.1 offers one grand piano voicing as an Audio Unit (AUv2).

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

The plugin uses the host’s parameter view, MIDI input and audio device. It reports 11.33 ms of processing delay at 48 kHz and 12 ms at 44.1 or 96 kHz. The keyboard, host and output device add their own delays. Allow a few seconds for initialization.

## How the piano works

Felt compression, a flexible hammer shank, coupled strings, bridge forces and changing damper contact all contribute to the sound. A reduced model of the resonating body feeds two virtual microphones. The [mechanism guide](HOW_IT_WORKS.md) follows a strike through each stage and explains the approximations used in this version.

## Build and install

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

## Checks and scope

The test host initializes the built component on a 256 KiB thread stack and checks MIDI, gain recall, panic, latency and rendering with changing buffer sizes at 44.1, 48 and 96 kHz. Run `./tests/run.sh --timing` for a silent, paced 64-key test. It reports callback overruns and missed deadlines, including late wakes of the test host.

Run `./tests/run.sh --sleep` to check offline rendering, wake-up after silence and a sustained chord at 44.1 and 48 kHz.

The instrument uses several worker threads per instance. Instances in the same host process share read-only model tables. When all keys and the sustain pedal are released and both channels stay below −160 dBFS before gain for half a second, the engine pauses and outputs silence. This can take several seconds after loading or after the last note. MIDI wakes the engine, and the host clock continues throughout the pause. Timing depends on the host, buffer size, other tracks and available CPU time. Half-pedaling and soft-pedal controls are outside the scope of v0.1.

## License and credits

The software is available under [GPL-3.0-or-later](LICENSE). See the [credits and physical references](CREDITS.md) and [dependency notices](THIRD_PARTY.txt).
