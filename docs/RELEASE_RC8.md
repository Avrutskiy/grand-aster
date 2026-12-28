# Grand Aster 0.1 beta · RC8

[Downloads and recordings](https://github.com/Avrutskiy/grand-aster/releases/tag/v0.1.0-rc.8) · [Installation](../README.md#install-the-beta) · [Demo credits](../DEMOS.md)

> [!IMPORTANT]
> **Latency notice** — RC8 shortens the audio queue by default. At 48 kHz, the plug-in delay falls by **2.67 ms on Mac** and **10.67 ms on Windows and Linux**. The shorter queue gives the renderer less time to catch up under load. If you hear clicks or dropouts, try a larger buffer or [return to RC7](https://github.com/Avrutskiy/grand-aster/releases/tag/v0.1.0-rc.7).

| Plug-in at 48 kHz | RC7 | RC8 |
| --- | ---: | ---: |
| Apple Silicon AU and VST3 | 544 frames · 11.33 ms | **416 frames · 8.67 ms** |
| Windows and Linux VST3 | 1,056 frames · 22.00 ms | **544 frames · 11.33 ms** |

At 44.1 or 96 kHz, output filtering adds about 0.67 ms to each value. MIDI, host buffers and the audio interface add their own delay.

## Upgrading from RC7

Quit your host and move the old bundle outside its scan path before installing RC8. Both versions use the same plug-in IDs. Keep one copy of each format in the scan path. Reopen the host, rescan, and check any manual track offsets. The host can compensate for the reported delay during playback. You still feel the processing and device delay when playing a keyboard live.

RC8 uses three queued blocks on Apple Silicon and four on Windows and Linux. Each block contains 128 frames at 48 kHz. The adapter can start work on complete blocks from the current host callback before waiting for earlier results. The piano model, filters and controls are unchanged. The [timing notes](LIVE_LATENCY.md) explain the queue and the build options for [restoring the longer delay](../README.md#restoring-rc7-latency).

## Playback checks

We compared each build with its own RC7 output on a 142-second sequence of 2,124 strikes at 48 kHz. After skipping the extra 128 frames on Mac or 512 frames on Windows and Linux in the RC7 capture, the overlapping stereo samples matched byte for byte. Mac AU and VST3 also produced identical offline renders. The full-score Linux test used the x86-64 AVX2 renderer.

The table shows individual paced runs in software hosts. An overrun means the processing call took longer than one buffer period. A missed deadline also counts a callback that finished late because the host woke up late. Device underruns and key-to-speaker latency require separate hardware tests.

| Platform | Duration | Buffer | Processing overruns | Missed deadlines |
| --- | ---: | ---: | ---: | ---: |
| Apple Silicon AU | 142 s | 256 frames | 2 | 13 of 26,625 |
| Windows x64, i7-9750H under load | 142 s | 512 frames | 580 | 1,498 of 13,313 |
| Windows x64, i7-9750H | 30 s | 256 frames | 0 | 0 of 5,625 |
| Linux x86-64, dual Xeon E5-2690 v4 | 142 s | 512 frames | 0 | 0 of 13,313 |
| Linux x86-64, dual Xeon E5-2690 v4 | 20 s | 256 frames | 0 | 0 of 3,750 |

Other applications were using substantial CPU time during the long Windows test. The shorter runs cover different passages. These results cannot isolate the effect of queue depth or buffer size. The Linux x86-64 portable fallback took 8.50 seconds to render a four-second, 64-key chord. Use offline export if the system cannot keep up.

The Mac, Windows and Linux x86-64 VST3 builds passed all 47 Steinberg validator tests. The Audio Unit passed variable buffer, live/offline transition, sleep, sustain and wake tests. The [release workflow](../.github/workflows/checks.yml) downloads the published Linux x86-64 and ARM64 bundles on native runners to check the model, executable, latency and validator results.

## Verify the downloads

The release includes SHA-256 checksums, a playback report and matching source. The Mac bundles use build 262 and ad hoc signatures without notarization. Windows is unsigned. The recordings and credits are unchanged from RC7.

Run the appropriate command in the extracted RC8 source directory, substituting the path to your downloaded bundle.

```sh
python3 tests/verify_release.py mac-au /path/to/GrandAster.component
python3 tests/verify_release.py mac-vst /path/to/GrandAster.vst3
python3 tests/verify_release.py linux-x86_64 /path/to/GrandAster.vst3
python3 tests/verify_release.py linux-aarch64 /path/to/GrandAster.vst3
```

```powershell
py tests/verify_release.py windows-vst .\GrandAster.vst3
```

Add `--rc7` when checking an RC7 bundle. Locally compiled binaries can differ from release binaries. The [Mac manifest](../tests/mac-source.sha256) covers 64 inputs and the [Windows manifest](../vst3/windows/source.sha256) covers 74. The Windows build reuses RC7’s verified engine object, Rust library and SDK libraries.
