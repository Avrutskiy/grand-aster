# Grand Aster 0.1 beta · RC5 (superseded)

Grand Aster is a physically modeled stereo grand piano. MIDI velocity sets the hammer speed, the pedal lifts the dampers, and two virtual microphones pick up the strings and resonating body. This beta focuses on the CPU cost of playing the existing instrument. The model data travels with the plug-in.

## Choose a download

| System | Proposed download | Installation |
| --- | --- | --- |
| Apple Silicon, macOS 26 or later | `Grand-Aster-0.1.0-rc.5-macOS26-arm64-AU-VST3.dmg` | Quit your host and open the disk image. For GarageBand or Logic, copy `GrandAster.component` to `~/Library/Audio/Plug-Ins/Components/`. For a VST3 host, copy `GrandAster.vst3` to `~/Library/Audio/Plug-Ins/VST3/`. |
| Windows 10 or 11 x64, AVX2 and FMA | `Grand-Aster-0.1.0-rc.5-Windows-x64-VST3-preview.tar.gz` | Extract the archive and copy the entire `GrandAster.vst3` folder to `%LOCALAPPDATA%\Programs\Common\VST3`. Reopen your host and rescan plug-ins. |

The tested Mac builds are ad hoc signed and lack notarization. macOS may block a downloaded copy. The Windows preview is unsigned. Offline export is the recommended Windows use on the tested i7-9750H. If you try live playback, please report the host, CPU, sample rate, buffer size and audio driver.

## Listen

The Grand Aster 0.1 demos feature Chopin’s “Aeolian Harp” and “Revolutionary” études and an excerpt from Rachmaninoff’s Second Piano Sonata. These recordings use the existing 0.1 voicing. Vsevolod rendered performances from the International Piano-e-Competition, distributed through MAESTRO v3.0.0. The demo recordings are licensed under CC BY-NC-SA 4.0. The software is GPL-3.0-or-later. The [demo credits](../DEMOS.md) identify the source of each performance.

## What changed

The engine now does less work when updating damper contact, converting string forces and projecting them onto the resonating body. It stores the symmetric damper data more compactly. On Mac this saves 22.67 MiB of shared model memory and a further 3.69 MiB of working memory per instance. The RC5 Windows download omitted trial 19’s worker placement, guarded damper inverse, no-contact mechanics and parts of its block processing. The [RC6 release](RELEASE_RC6.md) restores the qualified implementation.

## What the playback checks showed

The development builds were measured with one instance playing a 142-second Chopin performance containing 2,124 strikes at 48 kHz with 512-frame host buffers.

- **Apple M1 Pro.** AU and VST3 each reproduced all 13,632,512 RC4 float samples exactly in both offline and paced playback. Both reported 544 samples of latency (11.33 ms). Timings varied between runs. The selected VST3 used 1.909 process CPU seconds per second of audio, down from 2.066 in RC4. Its slowest ten-second window had 35.05% spare capacity, compared with 40.07% for RC4. The selected VST3 missed 47 scheduled deadlines in its paced software-host run.
- **Intel Core i7-9750H, earlier trial 19 development binary.** The measured trial binary matched the preceding Windows tuning build sample for sample and reported 1,056 samples of latency (22 ms). In two unpaced runs, the slowest ten-second window had 25.47% and 25.94% spare capacity. At playback speed the host recorded 3 and 25 scheduled deadline misses. Live playback of this build in Windows REAPER still needs confirmation.

Both development VST3 builds passed all 47 Steinberg validator cases. The paced figures count software-host deadlines. Driver underruns require a separate measurement.

The [CPU design guide](CPU_INSTRUMENT_DESIGN.md) gives the measurement conditions and implementation details for both platforms.

The RC5 Windows download took 156.9 seconds to render the 142-second score on the i7-9750H. Its peak absolute difference from trial 19 was 1.86 × 10⁻⁸.
