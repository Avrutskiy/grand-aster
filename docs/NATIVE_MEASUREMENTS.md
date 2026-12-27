# Grand Aster on native Windows and Linux

27 December 2026. Comparison of the [release optimization experiment](PERFORMANCE_EXPERIMENT.md) against Windows RC6 and Linux rc.6-linux.2. The plug-ins ran on their original qualification machines. Both hosts rendered stereo float32 at 48 kHz, reported 1,056 samples of latency and used the existing model, original gain and unrestricted MIDI. These are software-host results. A scheduled miss counts a buffer delivered past the deadline, including late entry. An overrun counts only a processing call longer than the buffer period.

**Which builds were tested?** The release column is Windows RC6 or Linux rc.6-linux.2. The candidate column is the optimization experiment. [RC7](RELEASE_RC7.md) keeps the Windows RC6 worker policy. Its Windows results are reported separately in the release notes.

**Main finding.** Activation improved by more than 11× on both accelerated systems. Only the Linux fallback reached roughly twice the sustained throughput in the tested passages. The full-score offline gain was 0.08% on Linux AVX2 and 1.3% on Windows. The higher Windows deadline miss count warrants a separate test of the worker scheduling change.

## Starting an instrument

Median of three activations in separate host processes per build. The timer includes processing setup, component activation and enabling processing. It excludes module loading and controller construction. For each backend, the order was release, candidate, candidate, release, release, candidate.

| Backend | Release | Candidate | Factor |
| --- | ---: | ---: | ---: |
| Windows x64 | 19.189 s | 1.646 s | 11.66× |
| Linux x86-64 AVX2 | 16.775 s | 1.457 s | 11.51× |
| Linux x86-64 portable | 17.140 s | 1.738 s | 9.86× |

The benefit comes from omitting a redundant acoustic renderer during initialization. Because each measurement starts a new process, these results do not depend on reusing an existing instance's tables.

## Four seconds with 64 held keys

The VST3 checker strikes MIDI keys 32–95 at velocity 64. Each value is the median of three runs excluding activation. Process CPU seconds sum the work on all threads.

| Backend | Release wall | Candidate wall | Release CPU | Candidate CPU |
| --- | ---: | ---: | ---: | ---: |
| Windows x64 | 3.048 s | 3.049 s | 21.031 s | 20.578 s |
| Linux AVX2 | 1.942 s | 1.895 s | 14.388 s | 14.128 s |
| Linux portable | 17.169 s | 8.377 s | 48.828 s | 46.045 s |

The portable renderer delivered 2.05× the throughput while using 5.7% less total CPU time. The difference between those two numbers reflects the redistribution of work over existing threads.

## Linux

The dual Xeon E5-2690 v4 system ran Ubuntu 24.04.4 with the schedutil governor. The Linux modules were cross-compiled for x86-64 and executed natively on the Xeons. The primary tests allowed all 56 logical CPUs. Six-core tests restricted only the benchmark process to CPUs 0–5, verified to be distinct physical cores on one socket. ARM64 hardware was unavailable.

### Accelerated path

The first pair rendered the 142-second fixture in 69.067 s for the release and 67.683 s for the candidate. In reverse order, the candidate took 69.900 s and the release took 68.628 s. The two-run means were 68.848 s and 68.792 s respectively for release and candidate, a 0.08% difference. The mean slowest 10.005-second window took 5.921 s on the release and 6.003 s on the candidate. There is no consistent offline throughput advantage.

Each paced test played the full fixture once per build. Both builds met every deadline in all three configurations, with zero processing overruns. The candidate and release each completed 53,251 callbacks across the three tests. CPU use changed by a few percent in either direction.

| Paced setting | Release cores | Candidate cores | Release max callback | Candidate max callback |
| --- | ---: | ---: | ---: | ---: |
| 512 frames, all CPUs | 3.679 | 3.596 | 0.144 ms | 0.081 ms |
| 512 frames, six physical cores | 3.575 | 3.531 | 1.002 ms | 0.130 ms |
| 256 frames, all CPUs | 3.544 | 3.631 | 0.065 ms | 0.099 ms |

At 256 frames, the full 6,816,000-frame output matched the corresponding portion of the padded 512-frame output. The host clock covers callback duration. DSP threads can work between callbacks.

### Portable path

The same x86-64 bundles ran with `ASTER_FORCE_PORTABLE=1`. This selects the portable C++ pipeline. Rust still selects string kernels according to the host CPU. These results cover the fallback on a Xeon and cannot establish ARM performance.

| Fixture | Release wall | Candidate wall | Speedup | Release CPU s/audio s | Candidate CPU s/audio s |
| --- | ---: | ---: | ---: | ---: | ---: |
| First 20 s of the score, 330 strikes | 70.145 s | 33.046 s | 2.12× | 10.099 | 8.762 |
| 12 s pedal and reset fixture | 35.298 s | 18.043 s | 1.96× | 7.049 | 6.183 |

The portable path still runs slower than real time here. The tested AVX2 path is preferable on supported machines.

## Windows

The Razer laptop ran Windows 10 Pro on an Intel Core i7-9750H with six physical cores and twelve logical processors, external power and the existing Razer Cortex power plan. The native build used Rust 1.100.1, MSVC 14.44 and the original RC6 SDK objects. The preparation script checked the release module, all 73 candidate source inputs and all 19 resource files by SHA-256. No installed plug-ins or system settings were changed.

Both builds used the original 142-second, 2,124-strike timeline. The recorded CPU counters exclude activation. Background processes were active on this laptop. The initial guard could not find a quiet interval for several minutes. Both full-score builds then used the same bounded wait while retaining checks for overlapping test hosts. Each run had a single renderer. During the paced trials, an unrelated process exceeded one core in 16 sampled intervals for the release and 20 for the candidate. A single paced pair under this load cannot establish that the worker change caused a difference.

| Windows x64 measurement | Release | Candidate |
| --- | ---: | ---: |
| Full offline pass, release first | 108.651 s | 107.285 s |
| Full offline pass, candidate first | 100.695 s | 99.301 s |
| Mean offline wall time | 104.673 s | 103.293 s |
| Average cores during paced playback | 3.705 | 3.890 |
| Scheduled misses out of 13,313 | 21 | 48 |
| Processing overruns | 6 | 19 |
| Callback 99.9th percentile | 9.067 ms | 12.214 ms |
| Maximum callback | 22.466 ms | 24.059 ms |

The offline gain was 1.3% in elapsed time, smaller than the variation between passes. The real-time candidate used 5.0% more CPU and missed more deadlines. Five release calls and two candidate calls were already late on entry. The 10.667 ms budget was exceeded during processing in 19 candidate calls, and subsequent callbacks can inherit the accumulated delay. Attributing the change to a specific worker needs another controlled experiment.

**Recommendation from the experiment.** Keep the Windows release scheduling for now. Qualify an initialization-only variant on a quiet machine, then compare that variant to the worker-parking change under the same load. For Linux, retain AVX2 dispatch on supported CPUs. The portable revision improves fallback throughput substantially but still misses the real-time throughput target on this machine.

## Sound and validation

Every tested candidate capture matched its corresponding original byte for byte within the same platform, backend, fixture and buffer size. Each 512-frame full-score run also matched the archived release digest for that platform. Both revised VST3s passed all 47 Steinberg validator tests. The Linux backend dispatch check retained the original frame of onset and the relative RMS difference between the two backends was 3.235 × 10⁻⁷ on the isolated E4. These checks cover the measured fixtures and software hosts. They do not measure device underruns in a DAW.
