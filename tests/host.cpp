#include "../plugin/latency.hpp"
#include <AudioToolbox/AudioToolbox.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <vector>
#include <fstream>
#include <string>
#include <mach/mach_time.h>
#include <pthread.h>

void check(OSStatus code, const char *name) {
    if (code) {
        std::fprintf(stderr, "%s: %d\n", name, int(code));
        std::exit(1);
    }
}
void require(bool ok, const char *name) { check(ok ? 0 : -1, name); }
struct Event {
    unsigned t, status, key, value;
};
using Signal = std::vector<std::array<float, 2>>;
AudioUnit openUnit(AudioComponent component, unsigned rate) {
    AudioUnit unit;
    check(AudioComponentInstanceNew(component, &unit), "create");
    AudioStreamBasicDescription fmt{double(rate),
                                    kAudioFormatLinearPCM,
                                    UInt32(kAudioFormatFlagsNativeFloatPacked) |
                                        kAudioFormatFlagIsNonInterleaved,
                                    4,
                                    1,
                                    4,
                                    2,
                                    32,
                                    0};
    check(AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0,
                               &fmt, sizeof fmt),
          "format");
    UInt32 limit = 1024;
    check(AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, 0, 0, &limit,
                               sizeof limit),
          "size");
    // GarageBand initializes its remote AU on a small dispatch stack.
    // Exercise initialization on an even smaller stack in the test host.
    struct Setup {
        AudioUnit unit;
        OSStatus result;
    } setup{unit, kAudioUnitErr_FailedInitialization};
    pthread_attr_t attr;
    check(pthread_attr_init(&attr), "init attributes");
    check(pthread_attr_setstacksize(&attr, 256 * 1024), "loader stack size");
    pthread_t loader;
    check(pthread_create(
              &loader, &attr,
              [](void *arg) -> void * {
                  auto &setup = *static_cast<Setup *>(arg);
                  setup.result = AudioUnitInitialize(setup.unit);
                  return nullptr;
              },
              &setup),
          "start loader");
    pthread_attr_destroy(&attr);
    check(pthread_join(loader, nullptr), "join loader");
    check(setup.result, "initialize");
    double delay = 0;
    UInt32 size = sizeof delay;
    check(AudioUnitGetProperty(unit, kAudioUnitProperty_Latency, 0, 0, &delay, &size), "latency");
    require(std::abs(delay - (aster::lead + (rate == 48000 ? 32. : 64.)) / 48000.) < 1e-9, "latency value");
    return unit;
}

void closeUnit(AudioUnit unit) {
    check(AudioUnitReset(unit, 0, 0), "reset");
    check(AudioUnitUninitialize(unit), "uninitialize");
    check(AudioComponentInstanceDispose(unit), "dispose");
}

void render(AudioUnit unit, unsigned start, unsigned n, std::array<float, 2> *out) {
    float left[1024], right[1024];
    struct {
        UInt32 count;
        AudioBuffer buffers[2];
    } list{2, {{1, n * 4, left}, {1, n * 4, right}}};
    AudioTimeStamp ts{};
    ts.mFlags = kAudioTimeStampSampleTimeValid;
    ts.mSampleTime = start;
    AudioUnitRenderActionFlags flags = 0;
    check(AudioUnitRender(unit, &flags, &ts, 0, n, reinterpret_cast<AudioBufferList *>(&list)),
          "render");
    for (unsigned i = 0; i < n; i++)
        out[i] = {left[i], right[i]};
}

Signal run(AudioComponent component, unsigned rate, bool varying, bool switchMode = false) {
    AudioUnit unit = openUnit(component, rate);
    check(AudioUnitSetParameter(unit, 0, 0, 0, -3, 0), "gain");
    CFPropertyListRef state = nullptr;
    UInt32 size = sizeof state;
    check(AudioUnitGetProperty(unit, kAudioUnitProperty_ClassInfo, 0, 0, &state, &size), "save");
    check(AudioUnitSetParameter(unit, 0, 0, 0, -12, 0), "change gain");
    check(AudioUnitSetProperty(unit, kAudioUnitProperty_ClassInfo, 0, 0, &state, sizeof state),
          "restore");
    CFRelease(state);
    float db = 0;
    check(AudioUnitGetParameter(unit, 0, 0, 0, &db), "gain read");
    require(db == -3, "gain recall");
    Event events[] = {{137, 0xb0, 123, 0}, {137, 0x90, 64, 64},  {3000, 0xb0, 64, 127},
                      {3100, 0x80, 64, 0}, {4401, 0x90, 64, 52}, {5000, 0x90, 64, 0},
                      {6000, 0xb0, 64, 0}, {8703, 0xb0, 120, 0}, {10313, 0x90, 76, 64},
                      {13700, 0x80, 76, 0}};
    Signal audio(16000);
    unsigned start = 0, index = 0, callback = 0;
    const unsigned chunks[] = {7, 257, 64, 511, 1, 128, 1024};
    while (start < audio.size()) {
        if (switchMode && callback % 5 == 0) {
            UInt32 offline = callback % 10 == 0;
            check(AudioUnitSetProperty(unit, kAudioUnitProperty_OfflineRender, 0, 0,
                                       &offline, sizeof offline), "change render mode");
        }
        ++callback;
        unsigned n = std::min(unsigned(audio.size()) - start, varying ? chunks[index++ % 7] : 512u);
        for (auto e : events)
            if (e.t >= start && e.t < start + n)
                check(MusicDeviceMIDIEvent(unit, e.status, e.key, e.value, e.t - start), "MIDI");
        render(unit, start, n, audio.data() + start);
        start += n;
    }
    closeUnit(unit);
    double peak = 0, after = 0;
    for (unsigned i = 0; i < audio.size(); i++)
        for (float sample : audio[i]) {
            require(std::isfinite(sample), "finite audio");
            if (i < 137 || (i >= 8703 && i < 10313))
                require(sample == 0, "idle / panic");
            if (i < 3000)
                peak = std::max(peak, std::abs(double(sample)));
            if (i > 10313)
                after = std::max(after, std::abs(double(sample)));
        }
    require(peak > .001 && after > .001, "missing strike");
    return audio;
}
// Compare the native-rate AU to an external interleaved double precision
// source render. That render already includes the 32-frame force converter.
void reference(AudioComponent component, const char *file) {
    constexpr unsigned frames = 51200, lead = aster::lead, strike = 12800, release = 38400;
    std::vector<std::array<double, 2>> expected(frames);
    std::ifstream ref(file, std::ios::binary);
    require(bool(ref.read(reinterpret_cast<char *>(expected.data()), frames * 2 * sizeof(double))),
            "read reference");
    AudioUnit unit = openUnit(component, 48000);
    check(AudioUnitSetParameter(unit, 0, 0, 0, 0, 0), "unity gain");
    Signal audio(frames + lead);
    for (unsigned t = 0; t < audio.size(); t += 128) {
        if (t == strike)
            check(MusicDeviceMIDIEvent(unit, 0x90, 64, 64, 0), "strike");
        if (t == release)
            check(MusicDeviceMIDIEvent(unit, 0x80, 64, 0, 0), "release");
        render(unit, t, 128, audio.data() + t);
    }
    closeUnit(unit);
    double residual = 0, energy = 0, peak = 0;
    for (unsigned i = 0; i < frames + lead; i++)
        for (int c = 0; c < 2; c++) {
            double target = i < strike + lead ? 0. : expected[i - lead][c];
            double diff = audio[i][c] - target;
            peak = std::max(peak, std::abs(diff));
            residual += diff * diff;
            energy += target * target;
        }
    double relative = std::sqrt(residual / energy);
    std::printf("E4 unity gain, peak %.9g, relative RMS %.9g\n", peak, relative);
    require(peak < 1e-5 && relative < 1e-5, "reference mismatch");
}

// Simulate a DAW pulling 64 seconds of MIDI. Track both callback duration
// and finish time against the scheduled deadline, including late host wakes.
void timing(AudioComponent component, unsigned rate, unsigned slice) {
    AudioUnit unit = openUnit(component, rate);
    std::vector<Event> events;
    for (unsigned cycle = 0; cycle < 8; cycle++) {
        unsigned start = cycle * rate * 8;
        events.push_back({start, 0xb0, 64, 127});
        for (unsigned k = 0; k < 64; k++) {
            events.push_back({start + k * rate / 100, 0x90, 21 + k, 64});
            events.push_back({start + 2 * rate, 0x80, 21 + k, 0});
            events.push_back({start + 3 * rate + (k / 8) * rate / 20, 0x90, 21 + k, 80});
            events.push_back({start + 6 * rate, 0x80, 21 + k, 0});
        }
        events.push_back({start + 5 * rate, 0xb0, 64, 0});
    }
    std::stable_sort(events.begin(), events.end(), [](Event a, Event b) { return a.t < b.t; });
    std::array<float, 2> audio[1024];
    std::vector<double> durations((64 * rate + slice - 1) / slice);
    unsigned long late = 0, over = 0, index = 0;
    double peak = 0;
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    double ticksPerSecond = 1e9 * tb.denom / tb.numer;
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    auto origin = mach_absolute_time();
    for (unsigned j = 0; j < durations.size(); j++) {
        unsigned t = j * slice;
        mach_wait_until(origin + uint64_t(t * ticksPerSecond / rate));
        auto begin = mach_absolute_time();
        while (index < events.size() && events[index].t < t + slice) {
            auto e = events[index++];
            check(MusicDeviceMIDIEvent(unit, e.status, e.key, e.value, e.t - t), "MIDI");
        }
        render(unit, t, slice, audio);
        auto end = mach_absolute_time();
        durations[j] = 1000 * (end - begin) / ticksPerSecond;
        late += end > origin + uint64_t((t + slice) * ticksPerSecond / rate);
        over += durations[j] > 1000. * slice / rate;
        for (unsigned i = 0; i < slice; i++)
            for (float x : audio[i]) {
                require(std::isfinite(x), "non-finite output");
                peak = std::max(peak, std::abs(double(x)));
            }
    }
    closeUnit(unit);
    std::sort(durations.begin(), durations.end());
    require(index == events.size() && peak > .001, "incomplete passage");
    std::printf("%u Hz / %u frames, %zu callbacks, %lu scheduled misses, %lu overruns, "
                "median %.3f ms, p99.9 %.3f ms, max %.3f ms, peak %.4f\n",
                rate, slice, durations.size(), late, over, durations[durations.size() / 2],
                durations[size_t(.999 * (durations.size() - 1))], durations.back(), peak);
    std::fflush(stdout);
}
// Exercise both kinds of wake: a strike from settled rest, and a pedal
// followed by a strike after the previous note has decayed.
Signal wakePassage(AudioComponent component, unsigned rate) {
    AudioUnit unit = openUnit(component, rate);
    UInt32 offline = 1;
    check(AudioUnitSetProperty(unit, kAudioUnitProperty_OfflineRender, 0, 0, &offline,
                               sizeof offline), "offline render");
    Event events[] = {{13 * rate + 17, 0x90, 64, 64},
                      {14 * rate, 0x80, 64, 0},
                      {37 * rate + 19, 0xb0, 64, 127},
                      {37 * rate + 503, 0x90, 40, 64},
                      {37 * rate + 550, 0x90, 76, 64},
                      {38 * rate, 0xb0, 123, 0},
                      {39 * rate, 0xb0, 64, 0}};
    Signal audio(40 * rate);
    for (unsigned t = 0; t < audio.size(); t += 511) {
        unsigned n = std::min(511u, unsigned(audio.size()) - t);
        for (auto e : events)
            if (e.t >= t && e.t < t + n)
                check(MusicDeviceMIDIEvent(unit, e.status, e.key, e.value, e.t - t), "MIDI");
        render(unit, t, n, audio.data() + t);
    }
    closeUnit(unit);
    return audio;
}

void sleepTest(AudioComponent component, unsigned rate) {
    auto audio = wakePassage(component, rate);
    double peak[40]{};
    for (unsigned t = 0; t < audio.size(); t++)
        for (float x : audio[t]) {
            require(std::isfinite(x), "invalid wake audio");
            peak[t / rate] = std::max(peak[t / rate], std::abs(double(x)));
        }
    require(peak[12] == 0 && peak[36] == 0, "expected silence");
    require(peak[13] > .001 && peak[37] > .001 && peak[38] > .0001,
            "missing strike or sustained sound after sleep");
    std::printf("%u Hz: sleep, wake and sustain passed\n", rate);
}

#include "score.hpp"

int main(int argc, char **argv) {
    require(argc >= 2, "pass path to bundle executable");
    auto lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        std::fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(lib, "GrandAsterFactory"));
    require(factory, "factory");
    // Temporary registration in this test process. No installation or device required.
    AudioComponentDescription desc{'aumu', 'GAtS', 'Avrt', 0, 0};
    auto component = AudioComponentRegister(&desc, CFSTR("Avrutskiy: Grand Aster"), 262, factory);
    require(component, "register");
    if (argc == 9 && std::string(argv[2]) == "--score") {
        const std::string mode(argv[7]);
        require(mode == "offline" || mode == "paced", "choose offline or paced");
        scoreTest(component, argv[3], unsigned(std::stoul(argv[4])), unsigned(std::stoul(argv[5])),
                  unsigned(std::stoul(argv[6])), mode == "paced", argv[8]);
        return 0;
    }
    if (argc == 4 && std::string(argv[2]) == "--reference") {
        reference(component, argv[3]);
        return 0;
    }
    if (argc == 3 && std::string(argv[2]) == "--timing") {
        timing(component, 48000, 128);
        timing(component, 44100, 512);
        return 0;
    }
    if (argc == 3 && std::string(argv[2]) == "--sleep") {
        sleepTest(component, 44100);
        sleepTest(component, 48000);
        return 0;
    }
    require(argc == 2, "expected --reference FILE, --sleep, --timing or --score TIMELINE RATE BUFFER SECONDS offline|paced PREFIX");
    for (unsigned rate : {48000, 44100, 96000}) {
        auto fixed = run(component, rate, false);
        auto varied = run(component, rate, true);
        double peak = 0;
        for (size_t i = 0; i < fixed.size(); i++)
            for (int c = 0; c < 2; c++)
                peak = std::max(peak, std::abs(double(fixed[i][c]) - varied[i][c]));
        std::printf("%u Hz, max difference across buffer sizes %.9g\n", rate, peak);
        require(peak < 1e-5, "buffer dependence");
        if (rate == 48000) {
            auto switched = run(component, rate, true, true);
            require(switched.size() == varied.size() &&
                    std::memcmp(switched.data(), varied.data(), varied.size() * sizeof(varied[0])) == 0,
                    "audio changed across offline/live transitions");
            std::puts("Offline/live transitions matched the continuous live render");
        }
    }
}
