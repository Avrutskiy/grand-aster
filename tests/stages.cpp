// Offline diagnostic for the six native renderer stages, without host I/O.
// Pass an existing 44.1 kHz event timeline. An optional fresh path saves
// raw pre-gain stereo for byte comparison. No audio device is opened.
#include "instrument.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace poly;
using Clock = std::chrono::steady_clock;
int main(int argc, char **argv) {
    if (argc != 5 && argc != 6) {
        std::fprintf(stderr, "Usage: stages assets timeline seconds depth [raw.f64]\n");
        return 2;
    }
    const int seconds = std::stoi(argv[3]), depth = std::stoi(argv[4]);
    if (seconds <= 0 || seconds > 3600 || depth < 1 || depth > 32)
        throw std::invalid_argument("seconds or depth");
    constexpr int perSecond = 48000 / frames;
    const int blocks = seconds * perSecond;
    std::vector<std::vector<Cmd>> events(blocks);
    std::ifstream input(argv[2]);
    unsigned tick, status, key, value;
    while (input >> tick) {
        if (!(input >> status >> key >> value) || status > 255 || key > 127 || value > 127)
            throw std::invalid_argument("MIDI");
        const auto frame = (std::uint64_t(tick) * 48000 + 22050) / 44100;
        if (frame / frames >= events.size())
            continue;
        Cmd e{unsigned(frame % frames), key, 0.};
        switch (status & 0xf0) {
        case 0xb0:
            if (key == 64) {
                e.key = 0;
                e.value = value >= 64;
            } else if (key != 120 && key != 123)
                continue;
            break;
        case 0x80:
        case 0x90:
            if (key < 21 || key > 108)
                continue;
            if ((status & 0xf0) == 0x90 && value) {
                e.key += 128;
                e.value = value;
            }
            break;
        default:
            continue;
        }
        events[frame / frames].push_back(e);
    }
    if (!input.eof())
        throw std::invalid_argument("timeline");
    std::vector<std::array<double, 8>> summary(seconds);
    std::vector<double> raw;
    if (argc == 6) {
        if (std::filesystem::exists(argv[5]))
            throw std::invalid_argument("choose a fresh output");
        raw.resize(size_t(blocks) * 2 * frames);
    }
    Instrument engine(argv[1]);
    auto start = Clock::now();
    for (int i = 0; i < blocks; ++i) {
        while (engine.written() < std::min(i + depth, blocks)) {
            auto &ev = events[engine.written()];
            if (engine.submit(ev.data(), int(ev.size())) != 1)
                throw std::runtime_error("submit");
        }
        double stereo[2 * frames];
        Timing t{};
        int rc;
        while ((rc = engine.read(stereo, &t)) == 0) {
            if (Clock::now() - start > std::chrono::seconds(30))
                throw std::runtime_error("timeout");
            std::this_thread::sleep_for(std::chrono::microseconds(10));
        }
        if (rc < 0)
            throw std::runtime_error("read");
        auto &row = summary[i / perSecond];
        for (int s = 0; s < 6; ++s)
            row[s] += t.stage[s] / perSecond;
        for (auto sample : stereo) {
            if (!std::isfinite(sample))
                throw std::runtime_error("nonfinite audio");
            row[6] += sample * sample;
        }
        if (!raw.empty())
            std::copy_n(stereo, 2 * frames, raw.data() + size_t(i) * 2 * frames);
        if ((i + 1) % perSecond == 0) {
            const auto now = Clock::now();
            row[7] = std::chrono::duration<double, std::milli>(now - start).count() / perSecond;
            start = now;
        }
    }
    if (!raw.empty()) {
        std::ofstream out(argv[5], std::ios::binary);
        out.write(reinterpret_cast<const char *>(raw.data()), raw.size() * sizeof(double));
        out.close();
        if (!out)
            throw std::runtime_error("write error");
    }
    std::puts(
        "second,source_ms,control_ms,projection_ms,mechanics_ms,correction_ms,pickup_ms,sum_squared,wall_ms");
    for (int i = 0; i < seconds; ++i) {
        std::printf("%d", i);
        for (auto value : summary[i])
            std::printf(",%.10g", value);
        std::puts("");
    }
}
