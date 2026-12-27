// Time construction separately from playback. Compare fresh instruments
// before and after releasing the instance that first built the tables.
#include "instrument.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>

using Clock = std::chrono::steady_clock;
using Piano = poly::Instrument;

auto makePiano(const char *assets, const char *label) {
    auto t = Clock::now();
    auto p = std::make_unique<Piano>(assets, true);
    std::printf("%s %.3f ms\n", label, std::chrono::duration<double, std::milli>(Clock::now() - t).count());
    return p;
}

using Capture = std::array<double, 2 * poly::frames * 32>;
auto strike(Piano &p) {
    auto out = std::make_unique<Capture>();
    const poly::Cmd cmd{9, 128 + 64, 77};
    auto deadline = Clock::now() + std::chrono::seconds(10);
    for (size_t t = 0; t < out->size(); t += poly::frames * 2) {
        if (p.submit(&cmd, t == 0 ? 1 : 0) != 1)
            throw std::runtime_error("submit");
        int rc;
        while ((rc = p.read(out->data() + t)) == 0) {
            if (Clock::now() >= deadline)
                throw std::runtime_error("timeout");
            std::this_thread::sleep_for(std::chrono::microseconds(20));
        }
        if (rc < 0)
            throw std::runtime_error("read");
    }
    if (!std::all_of(out->begin(), out->end(), [](double x) { return std::isfinite(x); }) ||
        *std::max_element(out->begin(), out->end()) < 1e-4)
        throw std::runtime_error("invalid strike");
    return out;
}

int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    auto first = makePiano(argv[1], "first");
    auto reference = strike(*first);
    auto second = makePiano(argv[1], "additional");
    first.reset();
    auto check = [&](Piano &p) {
        auto result = strike(p);
        if (std::memcmp(reference->data(), result->data(), reference->size() * sizeof(double)))
            throw std::runtime_error("state leaked between instances");
    };
    check(*second);
    second.reset();
    auto third = makePiano(argv[1], "reopened");
    check(*third);
}
