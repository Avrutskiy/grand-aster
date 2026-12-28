# Shorter queue for live playing

The [optional build](../README.md#lower-latency-for-live-playing) reports a fixed, shorter delay. Use it to try playing through a MIDI keyboard. The default build retains RC7's queue depth. Both use the same plug-in IDs and model. Keep the two versions in separate folders and let the host scan only one at a time.

## Delay budget

| 48 kHz | RC7 | Preview | Reduction |
| --- | ---: | ---: | ---: |
| Mac AU and VST3 | 544 frames, 11.33 ms | 416 frames, 8.67 ms | 128 frames, 2.67 ms |
| Windows VST3 | 1,056 frames, 22 ms | 544 frames, 11.33 ms | 512 frames, 10.67 ms |
| Linux VST3 | 1,056 frames, 22 ms | 544 frames, 11.33 ms | 512 frames, 10.67 ms |

The [adapter](../plugin/adapter.hpp) works in blocks of 128 frames at 48 kHz. A shorter queue moves the first audible frame forward. The 32-frame force-conversion delay stays the same. At other sample rates the output filter adds another 32 internal frames. The AU reports seconds and the VST3 rounds to the nearest host sample. MIDI, host and device delays are additional.

The adapter can submit complete input blocks from the current host callback before waiting for their predecessors. It can only use events the host has already provided. The render loop still applies gain, panic, reset and the decision to sleep at the original host times. Near sleep, the adapter reverts to submitting one block at a time. If a render fails after early submission, the next call discards outstanding results before restarting with a reset. Normal transport resets retain their existing behavior.

The preview uses three queued blocks on Mac and four on Windows and Linux. A two-block Mac trial missed 160 of 7,500 scheduled deadlines at 128 frames in a short test. On Windows, reducing the queue from four to three blocks made the 99.9th percentile callback take 5.42 ms instead of 0.17 ms in a 30-second test at 512 frames. With three queued blocks, part of a 512-frame buffer depends on work submitted in that same callback.

## Measured performance

These software-host tests compare the local preview with [RC7](RELEASE_RC7.md) on the same hardware. The 142-second fixture has 2,124 strikes. The 30-second and 20-second excerpts have 489 and 330 strikes respectively. Average cores are process CPU seconds per second of rendered audio. A miss includes any callback that finishes late, including late host wakeups. An overrun is a processing call longer than the buffer period.

| 48 kHz paced playback | RC7 cores | Preview cores | RC7 misses | Preview misses | Callbacks per run |
| --- | ---: | ---: | ---: | ---: | ---: |
| Windows i7-9750H, 512 frames, 142 s | 3.127 | 3.124 | 0 | 0 | 13,313 |
| Windows i7-9750H, 256 frames, 30 s | 2.000 | 2.066 | 0 | 0 | 5,625 |
| Apple Silicon AU, 256 frames, 142 s | 1.664 | 1.666 | 324 | 94 | 26,625 |
| Linux x86-64 AVX2, 512 frames, 142 s | 3.703 | 3.677 | 0 | 0 | 13,313 |
| Linux x86-64 AVX2, 256 frames, 20 s | 2.535 | 2.503 | 0 | 0 | 3,750 |

On Windows the final 512-frame preview's maximum callback was 6.52 ms against a budget of 10.67 ms. Both preview runs had zero processing overruns. The earlier RC7 release test experienced deadline misses under background load. A quiet run cannot guarantee uninterrupted playback on another system.

On Mac, 317 RC7 callbacks and 79 preview callbacks were already late when they started. There were 17 and 12 processing overruns respectively. The 99.9th percentile processing times were 3.87 ms and 3.79 ms against a 5.33 ms budget. Host scheduling varied considerably between runs. The difference in missed deadlines cannot be attributed to the shorter queue alone.

In two Mac offline renders per version at 512 frames, RC7 took 56.70 and 58.09 seconds. The final preview took 64.96 and 55.47 seconds. The preview averaged 4.9% longer in wall time. Mean process CPU time differed by less than 0.1%. An earlier Mac prototype took 58.55 seconds. Its 256-frame paced run had 119 misses and its 512-frame run had 37. These prototype numbers precede the added recovery handling.

On Windows the final preview took 2.063 seconds for the four-second, 64-key chord compared with 2.019 seconds for RC7, using the median of three runs. An earlier four-block prototype took 79.66 seconds versus 77.87 seconds for the full offline render. The full-score offline measurement covers that prototype only.

Full-score stereo output at 48 kHz matched the corresponding RC7 samples byte for byte after accounting for the changed delay. The comparison covers the overlapping frames only. The Mac, Windows and Linux x86-64 previews passed all 47 Steinberg validator tests. Mac AU variable-buffer, live/offline transition, sleep, sustain and wake tests passed. These checks do not measure key-to-speaker latency or device underruns in a DAW.

The Linux builds were cross-compiled. On the dual Xeon E5-2690 v4, the x86-64 AVX2 preview's longest callback at 512 frames was 3.113 ms compared with RC7's 0.103 ms. The shorter queue leaves less room for load spikes. At 256 frames the maxima were 0.070 and 0.075 ms, respectively. Both renderers matched their own RC7 dense chord after alignment. In a single run the portable renderer took 8.36 seconds to render four seconds of audio, versus 8.45 seconds for RC7. It remains too slow for real-time playback on this test. ARM64 latency is calculated from the queue settings. The ARM64 preview has no native test result.

## Regression tests

[The adapter test](../tests/adapter_timing.cpp) substitutes a deterministic impulse for the engine and checks the actual MIDI queue, audio timing and sample-rate converter. It compares single-frame pulls with irregular buffers up to 2,048 frames at six sample rates. A separate case fails a read after pre-submission, resets the adapter and checks the next five buffers.

Run both modes from the repository root on Apple Silicon. On Linux, add `-DASTER_PORTABLE` to the compiler command.

```sh
mkdir -p build
for low in 0 1; do
    c++ -std=c++20 -O2 -DASTER_LOW_LATENCY=$low -Inative -Iplugin \
        tests/adapter_timing.cpp -o build/adapter-test
    build/adapter-test
done
```

The VST3 test host checks reported delay and trims the exact number of scheduling frames from each capture. Compare the `--dense` captures from both builds byte for byte. The 32-frame force filter remains in each capture. For MIDI containing All Sound Off, compare the mute at the actual event time separately. Globally shifting that event would misrepresent the intended panic behavior.
