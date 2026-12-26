#pragma once
#include "instrument.hpp"
#include <cstdlib>

// Same block interface and command layout as the portable renderer. Keep
// all AVX2 code, including construction and destruction, in its own TU.
namespace aster_x86::poly {
using ::poly::Cmd;
using ::poly::Timing;
class Instrument {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    Instrument(const std::filesystem::path &, bool);
    ~Instrument();
    int submit(const Cmd *, int);
    int read(double *, Timing *);
    int submitAt(const Cmd *, int, int64_t);
    int readRaw(double *);
    int64_t written() const;
    int64_t consumed() const;
};
} // namespace aster_x86::poly

namespace aster {
class LinuxInstrument {
    std::unique_ptr<poly::Instrument> portable;
    std::unique_ptr<aster_x86::poly::Instrument> fast;

  public:
    LinuxInstrument(const std::filesystem::path &path, bool live) {
        if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") &&
            !std::getenv("ASTER_FORCE_PORTABLE"))
            fast = std::make_unique<aster_x86::poly::Instrument>(path, live);
        else
            portable = std::make_unique<poly::Instrument>(path, live);
    }
    int submitAt(const poly::Cmd *events, int count, int64_t block) {
        return fast ? fast->submitAt(events, count, block) : portable->submitAt(events, count, block);
    }
    int readRaw(double *output) {
        return fast ? fast->readRaw(output) : portable->readRaw(output);
    }
};
} // namespace aster
