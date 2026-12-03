// Included by the AU host to reuse its normal initialization and render path.
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <sys/resource.h>

double processTime() {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "process CPU clock");
    return usage.ru_utime.tv_sec + usage.ru_stime.tv_sec +
           1e-6 * (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec);
}

void scoreTest(AudioComponent component, const char *timeline, unsigned rate, unsigned slice,
               unsigned seconds, bool paced, const std::string &prefix) {
    require(rate >= 32000 && rate <= 192000 && slice > 0 && slice <= 1024 &&
            seconds > 0 && seconds <= 3600, "score format");
    for (const char *suffix : {".times", ".f32"})
        require(!std::filesystem::exists(prefix + suffix), "choose a fresh output prefix");
    std::ifstream input(timeline);
    std::vector<Event> events;
    unsigned tick, status, key, value;
    // The score clock is 44.1 kHz. Each event supplies four decimal
    // integers: absolute tick, MIDI status, key/controller and value.
    while (input >> tick) {
        require(bool(input >> status >> key >> value), "incomplete timeline event");
        const auto frame = (std::uint64_t(tick) * rate + 22050) / 44100;
        require(status <= 255 && key <= 127 && value <= 127 && frame < UINT32_MAX &&
                (events.empty() || frame >= events.back().t), "invalid timeline event");
        events.push_back({unsigned(frame), status, key, value});
    }
    require(input.eof() && !events.empty(), "read 44100 Hz timeline");
    auto unit = openUnit(component, rate);
    UInt32 offline = !paced;
    check(AudioUnitSetProperty(unit, kAudioUnitProperty_OfflineRender, 0, 0, &offline,
                               sizeof offline), "select render mode");
    const unsigned blocks = (seconds * rate + slice - 1) / slice;
    Signal audio(size_t(blocks) * slice);
    std::vector<std::array<double, 2>> clocks(blocks);
    mach_timebase_info_data_t tb{};
    mach_timebase_info(&tb);
    const double hz = 1e9 * tb.denom / tb.numer;
    double latency = 0;
    UInt32 size = sizeof latency;
    check(AudioUnitGetProperty(unit, kAudioUnitProperty_Latency, 0, 0, &latency, &size), "latency");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    size_t index = 0;
    unsigned strikes = 0;
    const auto cpu = processTime();
    const auto origin = mach_absolute_time();
    for (unsigned j = 0; j < blocks; ++j) {
        const auto frame = j * slice;
        if (paced)
            mach_wait_until(origin + uint64_t(frame * hz / rate));
        const auto start = mach_absolute_time();
        while (index < events.size() && events[index].t < frame + slice) {
            const auto &event = events[index++];
            check(MusicDeviceMIDIEvent(unit, event.status, event.key, event.value, event.t - frame),
                  "score event");
            strikes += (event.status & 0xf0) == 0x90 && event.value > 0;
        }
        render(unit, frame, slice, audio.data() + frame);
        const auto end = mach_absolute_time();
        clocks[j] = {1000. * (end - start) / hz, 1000. * (end - origin) / hz};
    }
    const double used = processTime() - cpu;
    closeUnit(unit);
    for (const auto &frame : audio)
        require(std::isfinite(frame[0]) && std::isfinite(frame[1]), "finite score output");
    std::ofstream timing(prefix + ".times");
    timing << std::setprecision(13);
    for (auto r : clocks)
        timing << r[0] << ' ' << r[1] << '\n';
    timing.close();
    static_assert(sizeof(audio[0]) == 2 * sizeof(float));
    std::ofstream pcm(prefix + ".f32", std::ios::binary);
    pcm.write(reinterpret_cast<const char *>(audio.data()), audio.size() * sizeof(audio[0]));
    pcm.close();
    require(timing.good() && pcm.good(), "write score evidence");
    std::printf("%u Hz, %u frames/callback, %u callbacks, %zu events, %u strikes, "
                "%.3f latency samples, %.6f wall seconds, %.6f CPU seconds\n",
                rate, slice, blocks, index, strikes, latency * rate, clocks.back()[1]/1000., used);
}
