#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>

namespace poly {
constexpr int frames = 128;
constexpr int events_per_block = 256;
// 0 = sustain, 21..108 = speed (m/s) or release (0), 128+note = MIDI
// velocity, 120 = hard reset, 123 = release all held keys.
struct Cmd {
    uint32_t frame, key;
    double value;
};
struct Timing {
    double stage[6], ready;
};
class Instrument {
  public:
    explicit Instrument(const std::filesystem::path &assets, bool live = false);
    ~Instrument();
    // One host thread. 1 = success, 0 = backpressure / pending, -1 = error.
    int submit(const Cmd *, int);
    int read(double *, Timing * = nullptr);
    // Live adapter supplies the absolute block clock across silent gaps
    // and applies its own sample-accurate output mute.
    int submitAt(const Cmd *, int, int64_t block);
#if defined(__APPLE__)
    int submitAt(const Cmd *, int, int64_t block, bool ordinaryWorkers);
#endif
    int readRaw(double *);
    int64_t written() const;
    int64_t consumed() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace poly
