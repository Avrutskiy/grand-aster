// Exercise the actual MIDI queue, audio ring, mute and sample-rate converter
// without timing assumptions about a CPU or requiring instrument assets.
#include "adapter.hpp"
#include <cassert>
#include <cstdio>
#include <deque>
#include <vector>

namespace poly {
static bool failOnce = false;
struct Instrument::Impl {
    using Block = std::array<double, 2 * frames>;
    std::deque<Block> queued;
    Block tail{};
    int64_t last = -1;
};

Instrument::Instrument(const std::filesystem::path &, bool) : impl(new Impl) {}
Instrument::~Instrument() = default;

int Instrument::submitAt(const Cmd *commands, int count, int64_t block) {
    auto &s = *impl;
#ifdef _WIN32
    constexpr unsigned slots = 16;
#else
    constexpr unsigned slots = 8;
#endif
    assert(s.queued.size() < slots && block > s.last);
    assert(count <= events_per_block);
    s.last = block;
    auto &samples = s.queued.emplace_back(s.tail);
    s.tail.fill(0);
    for (int i = 0; i < count; ++i) {
        const auto &e = commands[i];
        assert(e.frame < frames && (!i || commands[i - 1].frame <= e.frame));
        if (e.key == 120) {
            samples.fill(0);
            s.tail.fill(0);
        } else if (e.key >= 149) {
            // Model a unit impulse with the converter's 32-frame delay.
            unsigned t = e.frame + 32;
            auto &dst = t >= frames ? s.tail : samples;
            dst[2 * (t % frames)] += e.value;
            dst[2 * (t % frames) + 1] -= e.value;
        }
    }
    return 1;
}
#ifdef __APPLE__
int Instrument::submitAt(const Cmd *c, int n, int64_t b, bool) { return submitAt(c, n, b); }
#endif
int Instrument::readRaw(double *out) {
    assert(!impl->queued.empty());
    if (failOnce) {
        failOnce = false;
        return -1;
    }
    const auto &x = impl->queued.front();
    std::copy(x.begin(), x.end(), out);
    impl->queued.pop_front();
    return 1;
}
} // namespace poly

static std::vector<float> capture(unsigned rate, bool split) {
    // Allocate as in the actual plug-in so small host stacks work too.
    auto adapter = std::make_unique<aster::Adapter>(std::filesystem::path{}, rate);
    auto inbox = std::make_unique<aster::Inbox>();
    constexpr unsigned attack[] = {7, 127, 128, 511, 512, 2047, 61000};
    constexpr unsigned sizes[] = {1, 63, 512, 128, 511, 2048, 7, 257, 1024};
    constexpr unsigned length = 68000;
    std::vector<float> left(length), right(length);
    for (unsigned t = 0, j = 0; t < length; j++) {
        unsigned n = std::min(length - t, split ? sizes[j % std::size(sizes)] : 1u);
        for (auto k : attack) {
            if (t <= k && k < t + n)
                inbox->push(k - t, 128 + 60, 64);
            if (t <= k + 1 && k + 1 < t + n)
                inbox->push(k + 1 - t, 60, 0);
        }
        if (t <= 10003 && 10003 < t + n)
            inbox->push(10003 - t, 120, 0);
        bool ok = adapter->render(*inbox, left.data() + t, right.data() + t, n, 1.);
        assert(ok);
        t += n;
    }
    for (unsigned i = 0; i < length; ++i)
        assert(std::isfinite(left[i]) && left[i] == -right[i]);
    if (rate == 48000) {
        std::vector<float> expected(length);
        for (auto k : attack)
            expected[k + aster::lead + 32] = 64;
        assert(expected == left);
    }
    return left;
}

// Simulate failure after pre-submission, then a plug-in reset. The first
// new note must survive and none of the discarded buffer may leak through.
static void recovery() {
    auto adapter = std::make_unique<aster::Adapter>(std::filesystem::path{}, 48000.);
    auto inbox = std::make_unique<aster::Inbox>();
    float l[512]{}, r[512]{};
    for (unsigned i = 0; i < 4; ++i) {
        inbox->push(7, 128 + 60, 127);
        assert(adapter->render(*inbox, l, r, 512, 1.));
    }
    inbox->push(0, 128 + 60, 127);
    poly::failOnce = true;
    assert(!adapter->render(*inbox, l, r, 512, 1.));
    adapter->reset();
    inbox->push(3, 128 + 60, 52);
    for (int j = 0; j < 5; ++j) {
        assert(adapter->render(*inbox, l, r, 512, 1.));
        for (int i = 0; i < 512; ++i)
            assert(l[i] == (j * 512 + i == 3 + aster::lead + 32 ? 52 : 0));
    }
}

int main() {
    recovery();
    for (unsigned rate : {32000, 44100, 48000, 88200, 96000, 192000}) {
        auto single = capture(rate, false);
        auto irregular = capture(rate, true);
        assert(single == irregular);
        assert(std::any_of(single.begin(), single.end(), [](float x) { return x != 0; }));
    }
    std::printf("Verified timing and block splits at six rates, lead %d frames\n", aster::lead);
}
