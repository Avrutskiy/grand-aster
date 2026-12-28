#pragma once
#include "instrument.hpp"
#include "latency.hpp"
#ifdef ASTER_LINUX_DISPATCH
#include "dispatch.hpp"
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cmath>
#if defined(_WIN32) || defined(ASTER_PORTABLE)
#include <chrono>
#else
#include <mach/mach_time.h>
#endif

namespace aster {
using poly::Cmd;
// MIDI offsets are relative to the next render. Sort by offset, then arrival.
struct Event {
    uint64_t time, serial;
    Cmd cmd;
    bool operator<(const Event &b) const {
        return time != b.time ? time > b.time : serial > b.serial;
    }
};
class Inbox {
  public:
    static constexpr size_t cap = 2048;

  private:
    std::array<Event, cap> fifo{}, heap{};
    std::atomic<uint64_t> write{0}, read{0};
    std::atomic_flag producer = ATOMIC_FLAG_INIT;
    std::atomic<bool> overflow{false};
    size_t used = 0;

  public:
    void push(unsigned offset, unsigned key, double value) {
        if (producer.test_and_set(std::memory_order_acquire)) {
            overflow = true;
            return;
        }
        auto w = write.load(std::memory_order_relaxed);
        if (w - read.load(std::memory_order_acquire) == cap)
            overflow = true;
        else {
            fifo[w % cap] = {offset, w, {0, key, value}};
            write.store(w + 1, std::memory_order_release);
        }
        producer.clear(std::memory_order_release);
    }
    void clear() {
        used = 0;
        overflow = false;
        read.store(write.load(std::memory_order_acquire), std::memory_order_release);
    }
    void collect(uint64_t start) {
        auto r = read.load(std::memory_order_relaxed);
        auto w = write.load(std::memory_order_acquire);
        if (overflow.exchange(false) || w - r > cap - used) {
            heap[0] = {start, 0, {0, 120, 0}};
            used = 1;
        } else
            for (; r < w; ++r) {
                auto event = fifo[r % cap];
                event.time += start;
                heap[used++] = event;
                std::push_heap(heap.begin(), heap.begin() + used);
            }
        read.store(w, std::memory_order_release);
    }
    bool pop(uint64_t now, Cmd &event) {
        if (!used || heap[0].time > now)
            return false;
        event = heap[0].cmd;
        std::pop_heap(heap.begin(), heap.begin() + used--);
        return true;
    }
};

// Causal windowed-sinc converter. The integer phase accumulator keeps MIDI
// and stereo on one clock regardless of the host's buffer boundaries.
class Adapter {
    static constexpr int phases = 1024, taps = 2 * radius + 1;
#ifdef ASTER_LINUX_DISPATCH
    LinuxInstrument piano;
#else
    poly::Instrument piano;
#endif
    const double rate;
    const uint64_t scale, ticks;
    double coeff[phases][taps]{};
    double history[128][2]{}, block[256]{};
    uint64_t host = 0, native = 0, next = 0, audible = UINT64_MAX;
    uint64_t phase = 0;
    Cmd batch[256]{};
    int count = 0;
    bool resetPending = false;
    unsigned queued = 0;
    bool recovering = false;
#if !defined(_WIN32) && !defined(ASTER_PORTABLE)
    uint64_t poll, timeout;
#endif
    double level = -1;

    // Keep the pipeline delay and converter phase even when no work is
    // submitted. Each bit belongs to one block in the scheduling window.
    bool scheduled[lead / 128]{};
    std::bitset<128> held;
    bool pedal = false;
    static constexpr unsigned quietLimit = 188; // just over half a second
    unsigned quiet = 0;

    void command(Cmd e) {
        if (count == 256) {
            count = 0;
            command({0, 120, 0});
        }
        quiet = 0;
        if (e.key == 120 || e.key == 123)
            held.reset();
        else if (e.key == 0)
            pedal = e.value > 0;
        else
            held[e.key % 128] = e.value > 0;
        if (e.key == 120) {
            pedal = false;
            count = 0;
            audible = UINT64_MAX;
            for (auto &x : history)
                x[0] = x[1] = 0;
        } else if (e.key >= 149 && audible == UINT64_MAX) {
            audible = native + lead;
        }
        e.frame = native % 128;
        batch[count++] = e;
    }

    bool submit(const Cmd *events, int n, int64_t index, [[maybe_unused]] bool ordinary) {
#ifdef __APPLE__
        int rc = piano.submitAt(events, n, index, ordinary);
#else
        int rc = piano.submitAt(events, n, index);
#endif
        if (rc != 1)
            return false;
        ++queued;
        return true;
    }

    // The Windows engine has 16 slots. Mac and portable engines have eight.
    // Leave space for every previously submitted block awaiting output.
#ifdef _WIN32
    static constexpr unsigned lookaheadBlocks = 8;
#else
    static constexpr unsigned lookaheadBlocks = ASTER_LOW_LATENCY ? 8 - leadBlocks : 0;
#endif
    struct PendingEvent {
        uint64_t time;
        Cmd command;
    };
    std::array<PendingEvent, lookaheadBlocks ? Inbox::cap : 0> pendingEvents{};
    unsigned pendingUsed = 0;

    // Replay the input clock on a copy of the pending block. The ordinary
    // render still applies mute, reset and idle accounting at their exact
    // output times. Only complete blocks from this host buffer may run early.
    bool submitAhead(Inbox &input, unsigned frames, bool ordinary) {
        Cmd pending[256];
        std::copy_n(batch, count, pending);
        int used = count;
        auto at = native, p = phase;
        pendingUsed = 0;
        auto append = [&](Cmd event) {
            const auto frame = uint32_t(at % 128);
            if (used == 256) {
                used = 0;
                pending[used++] = {frame, 120, 0};
            }
            if (event.key == 120)
                used = 0;
            event.frame = frame;
            pending[used++] = event;
        };
        if (resetPending)
            append({0, 120, 0});
        for (auto time = host; time < host + frames; ++time) {
            Cmd event;
            while (input.pop(time, event)) {
                pendingEvents[pendingUsed++] = {time, event};
                append(event);
            }
            const auto advanced = p + 48000 * scale;
            const auto nextAt = at + advanced / ticks;
            if (nextAt / 128 != at / 128) {
                if (!submit(pending, used, at / 128, ordinary))
                    return false;
                used = 0;
            }
            at = nextAt;
            p = advanced % ticks;
        }
        return true;
    }

    // Consume each output exactly once. Hosts can pull several blocks per
    // callback and can render faster than real time on export.
    bool readOutput(bool offline) {
#if defined(_WIN32) || defined(ASTER_PORTABLE)
        using Clock = std::chrono::steady_clock;
        auto deadline = Clock::now() + std::chrono::milliseconds(offline ? 5000 : 50);
        do {
            int rc = piano.readRaw(block);
            if (rc != 0)
                return rc == 1;
        } while (Clock::now() < deadline);
        return false;
#else
        auto deadline = mach_absolute_time() + (offline ? 100 * timeout : timeout);
        for (;;) {
            int rc = piano.readRaw(block);
            if (rc != 0)
                return rc == 1;
            auto now = mach_absolute_time();
            if (now >= deadline)
                return false;
            mach_wait_until(now + poll);
        }
#endif
    }

  public:
    Adapter(const std::filesystem::path &dir, double hz)
        : piano(dir, true), rate(hz), scale(hz == std::floor(hz) ? 1 : 1000000),
          ticks(std::llround(hz * scale)) {
#if !defined(_WIN32) && !defined(ASTER_PORTABLE)
        mach_timebase_info_data_t tb;
        mach_timebase_info(&tb);
        poll = 12000ull * tb.denom / tb.numer;
        timeout = 50000000ull * tb.denom / tb.numer;
#endif
        if (rate == 48000)
            return;
        double cutoff = .94 * std::min(1., rate / 48000.);
        constexpr double pi = 3.14159265358979323846;
        for (int p = 0; p < phases; p++) {
            double sum = 0;
            for (int k = 0; k < taps; k++) {
                double x = k - radius + double(p) / phases;
                double window = std::abs(x) >= radius ? 0
                                                      : .42 + .5 * std::cos(pi * x / radius) +
                                                            .08 * std::cos(2 * pi * x / radius);
                sum += coeff[p][k] =
                    window * (x == 0 ? cutoff : std::sin(pi * cutoff * x) / (pi * x));
            }
            for (double &w : coeff[p])
                w /= sum;
        }
    }
    void reset() {
        resetPending = true;
        level = -1;
    }
    bool render(Inbox &input, float *left, float *right, unsigned frames, double gain,
                bool offline = false, bool paced = true) {
        if (recovering) {
            // An earlier callback can fail with work already in flight.
            // Reclaim its slots before accepting more work, without a new
            // wait loop on the audio thread. Ordinary resets never drain.
            while (queued) {
                if (piano.readRaw(block) != 1) {
                    input.clear();
                    return false;
                }
                --queued;
            }
            recovering = false;
        }
        input.collect(host);
        if (process(input, left, right, frames, gain, offline, offline || !paced))
            return true;

        // The host discards this callback. Start the next one past every
        // possibly submitted block, with an empty schedule and a panic.
        recovering = true;
        input.clear();
        native = next = (native / 128 + lookaheadBlocks + 1) * 128;
        phase = 0;
        count = 0;
        audible = UINT64_MAX;
        std::fill_n(scheduled, leadBlocks, false);
        reset();
        return false;
    }

  private:
    bool process(Inbox &input, float *left, float *right, unsigned frames, double gain,
                 bool offline, bool ordinary) {
        if constexpr (!lookaheadBlocks)
            return renderSlice(input, left, right, frames, gain, offline, ordinary, false);
        // Even with nonzero phase, this slice crosses at most lookaheadBlocks
        // native boundaries. At 48 kHz four slots fit one 512-frame callback.
        const auto limit = unsigned(lookaheadBlocks * 128 * ticks / (48000 * scale));
        while (frames) {
            const unsigned take = std::min(frames, limit);
            // Quiet can advance at most once per crossed output block.
            // Near suspension, let the original loop decide which to run.
            const auto end = native + (phase + uint64_t(take) * 48000 * scale) / ticks;
            const auto blocks = end / 128 - native / 128;
            const bool ahead = blocks && quiet + blocks + 1 < quietLimit;
            if ((ahead && !submitAhead(input, take, ordinary)) ||
                !renderSlice(input, left, right, take, gain, offline, ordinary, ahead))
                return false;
            left += take;
            right += take;
            frames -= take;
        }
        return true;
    }

    bool renderSlice(Inbox &input, float *left, float *right, unsigned frames, double gain,
                     bool offline, bool ordinary, bool ahead) {
        unsigned eventIndex = 0;
        if (level < 0)
            level = gain;
        const double smoothing = 1 - std::exp(-1. / (.005 * rate));
        for (unsigned i = 0; i < frames; i++, host++) {
            while (next <= native) {
                if (next >= lead && next % 128 == 0) {
                    if (scheduled[(next % lead) / 128]) {
                        if (!readOutput(offline))
                            return false;
                        --queued;
                        // Measure both channels before host gain and mute.
                        // Hidden initial damper motion must settle too.
                        bool still = !pedal && held.none();
                        for (double x : block)
                            still &= std::abs(x) < 1.e-8;
                        quiet = still ? std::min(quiet + 1, quietLimit) : 0;
                    } else {
                        std::fill_n(block, 256, 0.);
                    }
                }
                for (int c = 0; c < 2; c++)
                    history[next % 128][c] = next >= audible ? block[2 * (next % 128) + c] : 0.;
                ++next;
            }
            if (resetPending) {
                command({0, 120, 0});
                resetPending = false;
            }
            if (ahead) {
                while (eventIndex < pendingUsed && pendingEvents[eventIndex].time == host)
                    command(pendingEvents[eventIndex++].command);
            } else {
                Cmd e;
                while (input.pop(host, e))
                    command(e);
            }
            double l = 0, r = 0;
            if (rate == 48000) {
                l = history[native % 128][0];
                r = history[native % 128][1];
            } else if (native >= audible) {
                auto w = coeff[phase * phases / ticks];
                for (int k = 0; k < taps; k++) {
                    auto x = history[(native - k) % 128];
                    l += w[k] * x[0];
                    r += w[k] * x[1];
                }
            }
            level += smoothing * (gain - level);
            left[i] = float(level * l);
            right[i] = float(level * r);
            if (!std::isfinite(left[i]) || !std::isfinite(right[i]))
                return false;
            const uint64_t advanced = phase + 48000 * scale;
            const auto nextNative = native + advanced / ticks;
            // Submit as soon as no further host event can land in this
            // block, even at the end of a render slice. This gives workers
            // the time between callbacks without increasing output delay.
            if (nextNative / 128 != native / 128) {
                bool run = count || quiet < quietLimit;
                if (run && !ahead && !submit(batch, count, native / 128, ordinary))
                    return false;
                scheduled[(native % lead) / 128] = run;
                count = 0;
            }
            native = nextNative;
            phase = advanced % ticks;
        }
        return true;
    }
};
} // namespace aster
