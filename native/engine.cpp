#include "instrument.hpp"
#include "mechanics.hpp"
#if defined(__APPLE__) && !defined(ASTER_PORTABLE)
#include "clearance.hpp"
#endif
#include "transfer.hpp"
#ifdef _WIN32
#include "win_workers.hpp"
#include "win_pickup.hpp"
#include "win_projection.hpp"
#elif defined(ASTER_PORTABLE)
#include <openssl/sha.h>
#else
#include "priority.hpp"
#include <CommonCrypto/CommonDigest.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#endif
#include "convolve.hpp"
#include <atomic>
#include <mutex>
#include <semaphore>
#include <chrono>
#include <thread>
#include <cstring>
#include <stdexcept>
#if defined(__APPLE__) && defined(PERIODIC) && !defined(ASTER_PORTABLE)
#define ASTER_MAC_PERIODIC_WORKERS
#include <optional>
#endif
namespace poly {
#ifdef ASTER_PORTABLE
class WorkSignal {
    // A dense slot can post twice to mechanics, plus a shutdown wake.
    std::counting_semaphore<128> pending{0};

  public:
    void post() { pending.release(); }
    void wait() { pending.acquire(); }
};
#else
class WorkSignal {
    dispatch_semaphore_t pending = dispatch_semaphore_create(0);

  public:
    WorkSignal() {
        if (!pending)
            throw std::bad_alloc();
    }
    WorkSignal(const WorkSignal &) = delete;
    WorkSignal &operator=(const WorkSignal &) = delete;
    ~WorkSignal() { dispatch_release(pending); }
    void post() { dispatch_semaphore_signal(pending); }
    void wait() { dispatch_semaphore_wait(pending, DISPATCH_TIME_FOREVER); }
};
#endif

using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
double ms(Time a, Time b) { return std::chrono::duration<double, std::milli>(b - a).count(); }

using Generate = int (*)(void *, const Cmd *, size_t, size_t, float *);
struct Config {
    int p, off, len, heads;
    double mass;
    const double *k, *drive, *rest, *loss, *patterns, *weights, *mic, *impulses;
    const float *fir1, *fir2;
    const double *fir3;
};
constexpr int ring = 32, stages = 6;
constexpr int shift = 32;
struct Slot {
#ifdef ASTER_PORTABLE
    bool splitDrive = false;
    std::atomic<int> projected{0};
    std::vector<float> micRows;
#endif
    std::atomic<int> finishedOutputs{0};
#ifdef ASTER_MAC_PERIODIC_WORKERS
    bool ordinaryWorkers = false;
#endif
    int64_t clock = 0;
    Cmd cmds[256];
    int ncmd = 0, change = -1, reset = -1;
    std::vector<float> raw, force;
    std::vector<unsigned> nonzero;
    Vec acc, lift;
    std::vector<float> delta = std::vector<float>(NM);
    double pickup[256]{}, corr[256]{}, cost[stages]{};
    Time start, finished[stages];
#if defined(_WIN32) || defined(ASTER_VST)
    std::binary_semaphore done{0};
#endif
    std::atomic<bool> ready{false};
    void init(Config c) {
#ifdef ASTER_PORTABLE
        micRows.resize(B * c.len * 2);
#endif
        raw.resize(c.p * B);
        nonzero.resize(c.p);
        force.resize(c.p * B);
        acc.resize(N * B);
        lift.resize(2 * B * c.heads);
    }
};
struct Controls {
    Config c;
    Music inverse;
#ifdef _WIN32
    BlockWorker worker;
#endif
    static constexpr int lossSize = N / H * triangleSize;
    Vec matrix, all;
    double l[66]{}, old[66]{};
    bool held[128]{}, pedal = false, headUp[3]{true, true, true};
    double ramp[3][512][2]{}, base[3]{};
    int key(int j) const { return c.heads == 1 ? 64 : (j == 0 ? 40 : j == 1 ? 64 : 76); }
    double upper;
    Controls(Config cfg, bool live)
        : c(cfg), inverse(c.heads, N)
#ifdef _WIN32
          , worker(live)
#endif
          , matrix(lossSize), all(lossSize)
    {
#ifndef _WIN32
        (void)live;
#endif
        upper = .0015 + std::sqrt(c.mass * gravity / lifter_stiffness);
        for (auto &x : base)
            x = upper;
        for (int j = 0; j < 66; ++j)
            for (int a = 0; a < lossSize; ++a)
                all[a] += c.loss[j * lossSize + a];
    }
    void refresh(Slot &dst, int pos, bool initial) {
        double val[66];
        for (int j = 0; j < 66; ++j) {
            double u = pedal || held[j + 21] ? 1. : 0.;
            l[j] = u + (l[j] - u) * std::exp(-(128 * .0075 / 343) / (u > l[j] ? .005 : .035));
            val[j] = 70 * (1 - l[j]) * std::sqrt(1 - l[j]) - 70;
        }
        for (int j = 0; j < c.heads; ++j)
            val[key(j) - 21] = -70;
        if (!initial && std::equal(val, val + 66, old))
            return;
        std::copy_n(val, 66, old);
        // Group common pedal coefficients exactly. Avoid streaming all 66 maps
        // when keys share a loss value. Rebuild from rest to avoid drift.
        double common = val[0];
        int votes = 0;
        for (double x : val) {
            if (!votes)
                common = x;
            votes += x == common ? 1 : -1;
        }
        auto factor = [&](int from, int to) {
            const int begin = from / H * triangleSize, end = to / H * triangleSize;
            for (int i = begin; i < end; ++i)
                matrix[i] = c.rest[i] + common * all[i];
            for (int j = 0; j < 66; ++j) {
                if (val[j] == common)
                    continue;
                auto z = c.loss + j * lossSize;
                const double a = val[j] - common;
                for (int i = begin; i < end; ++i)
                    matrix[i] += a * z[i];
            }
            if (inverse.refreshPacked(matrix.data(), from, to))
                throw std::runtime_error("loss");
        };
#ifdef _WIN32
        worker.run([&] { factor(N / 2, N); }, [&] { factor(0, N / 2); });
#else
        factor(0, N);
#endif
        dst.delta.swap(inverse.delta);
        dst.change = pos;
    }
    Cmd tail[256];
    int ntail = 0;
    void run(int64_t b, Slot &dst) {
        Cmd cmd[512];
        int total = ntail;
        std::copy_n(tail, ntail, cmd);
        ntail = 0;
        for (int j = 0; j < dst.ncmd; j++) {
            Cmd a = dst.cmds[j];
            a.frame += shift;
            if (a.frame < B)
                cmd[total++] = a;
            else {
                a.frame -= B;
                tail[ntail++] = a;
            }
        }
        int e = 0;
        dst.change = -1;
        for (int i = 0; i < B; ++i) {
            int64_t t = b * B + i - shift;
            if (t < 0)
                continue;
            bool tick = !t || t * 343 / 46080 != (t - 1) * 343 / 46080;
            bool after = t * 343 % 46080 > 180;
            if (tick && after)
                refresh(dst, i, !t);
            while (e < total && cmd[e].frame == uint32_t(i)) {
                auto event = cmd[e++];
                int note = event.key % 128;
                if (event.key == 123 || event.key == 120) {
                    std::fill_n(held, 128, false);
                    if (event.key == 120)
                        pedal = false;
                } else if (!note)
                    pedal = event.value > 0.;
                else
                    held[note] = event.value > 0.;
            }
            // Match nearest native sample when a command coincides with a tick.
            if (tick && !after)
                refresh(dst, i, !t);
            for (int j = 0; j < c.heads; ++j) {
                bool up = pedal || held[key(j)];
                if (up != headUp[j]) {
                    double z = (upper + .0014) * (up ? 1. : -1.);
                    base[j] += z;
                    headUp[j] = up;
                    for (int v = 0; v < 288; ++v) {
                        double u = v / 288.;
                        auto a = ramp[j][(t + v) % 512];
                        a[0] += z * (u * u * u * (10. + u * (-15. + 6. * u)) - 1.);
                        a[1] += z * 5000. * u * u * (1 - u) * (1 - u);
                    }
                }
                auto a = ramp[j][t % 512];
                dst.lift[2 * (i * c.heads + j)] = base[j] + a[0];
                dst.lift[2 * (i * c.heads + j) + 1] = a[1];
                a[0] = a[1] = 0.;
            }
        }
    }
};
struct Pipeline {
    Config c;
    void *source;
    Generate generate;
    bool live;
    // The live ring has spare capacity for the four-block Mac adapter.
    std::vector<Slot> slots;
    Controls control;
    Music mech;
#if defined(__APPLE__) && !defined(ASTER_PORTABLE)
    Clearance clearance;
#endif
    Filter filter;
    std::vector<float> window;
    Vec packed, drives;
    std::vector<int> active, cached;
    std::vector<float> compactForce, compactDrive;
    Vec overlap;
#ifdef _WIN32
    std::unique_ptr<Pickup> pickup;
    BlockWorker correctionWorker, projectionWorker;
    DriveProjection driveProjection{c.p, N, c.drive};
    std::vector<ForceRow> forceRows;
    std::vector<int> projectionPanels;
#elif (defined(__APPLE__) && defined(__aarch64__)) || defined(ASTER_PORTABLE)
    static constexpr int forceBandRows = 32;
    std::vector<std::array<int, 2>> forceBands;
#endif
    std::vector<float> drive32, mic32, project32, acc32;
#ifdef ASTER_PORTABLE
    static constexpr int tailRows = 48;
    std::vector<float> tail32 = std::vector<float>(tailRows * N);
#else
    std::vector<float> radiate32;
#endif
    // Ratios 343/360, 2, 180/343 give unit net rate. Every 45 blocks
    // all three phases repeat (5760 is divisible by 360). Impulse columns
    // include the initial zero extension in a separate block-zero matrix.
    // Summation rounding differs from the three sequential FIRs.
    static constexpr int span = B + 64;
    std::vector<float> folded;
    void prepare_fold() {
        std::vector<float> eye(384 * span), scratch(640 * span);
        Vec out(B * span);
        for (int j = 0; j < span; j++)
            eye[(B - 32 + j) * span + j] = 1;
        folded.reserve(46 * B * span);
        for (int i = 0; i <= 45; i++) {
            convert_block(i * B - shift, span, eye.data(), c.fir1, c.fir2, c.fir3, scratch.data(),
                          out.data());
            folded.insert(folded.end(), out.begin(), out.end());
        }
#if (defined(__APPLE__) && defined(__aarch64__)) || defined(ASTER_PORTABLE)
        if (c.p == 472) {
            static_assert(B % forceBandRows == 0);
            for (size_t start = 0; start < folded.size(); start += forceBandRows * span) {
                int first = span, end = 0;
                for (int r = 0; r < forceBandRows; ++r) {
                    const float *row = folded.data() + start + r * span;
                    int lo = 0, hi = span;
                    while (lo < hi && row[lo] == 0.f)
                        ++lo;
                    if (lo == hi)
                        continue;
                    while (row[hi - 1] == 0.f)
                        --hi;
                    first = std::min(first, lo);
                    end = std::max(end, hi);
                }
                forceBands.push_back({std::min(first, end), end});
            }
        }
#endif
    }
    // The portable Eigen pickup has a much higher cost than Accelerate.
    // Give it two of the voice workers, staying within seven DSP threads.
#ifdef ASTER_PORTABLE
    static constexpr int threads = 7;
#else
    static constexpr int threads = 5;
#endif
    std::thread workers[threads];
    WorkSignal work[threads], lossReady;
    std::atomic<int> stop{0};
    int64_t nextIn = 0, nextOut = 0;
    Pipeline(Config cfg, void *src, Generate gen, bool realtime)
        : c(cfg), source(src), generate(gen), live(realtime), slots(realtime ? 8 : ring), control(c, live),
          mech(c.heads, N), filter(c.p, c.impulses), window(384 * c.p), packed(B * c.p), drives(N * c.p), active(c.p),
          overlap((B + c.off + c.len) * 2)
#ifdef _WIN32
          , correctionWorker(live), projectionWorker(live)
#endif
    {
        cached.reserve(c.p);
        compactForce.resize(B * c.p);
        compactDrive.resize(N * c.p);
        drive32.assign(c.drive, c.drive + c.p * N);
        mic32.assign(c.mic, c.mic + c.len * 2 * N);
        project32.resize(N * B);
        acc32.resize(N * B);
#ifndef ASTER_PORTABLE
        radiate32.resize(B * c.len * 2);
#endif
#ifdef _WIN32
        pickup = std::make_unique<Pickup>(mic32.data(), c.len);
#endif
        prepare_fold();
#ifdef _WIN32
        projectionPanels.resize(c.p + 1);
        for (int depth = 40; depth <= c.p; ++depth)
            projectionPanels[depth] = sequentialProductPanel(B / 2, N, depth);
        if (sequentialProductPanel(B, c.p, span) == span) {
            forceRows.reserve(folded.size() / span);
            for (size_t row = 0; row < folded.size(); row += span) {
                int first = 0, end = span;
                while (first < end && folded[row + first] == 0.f)
                    ++first;
                while (end > first && folded[row + end - 1] == 0.f)
                    --end;
                forceRows.push_back({first, end});
            }
        }
#endif
        for (auto &x : slots)
            x.init(c);
        try {
            for (int j = 0; j < threads; ++j)
                workers[j] = std::thread([this, j] { loop(j); });
        } catch (...) {
            shutdown();
            throw;
        }
    }
    ~Pipeline() { shutdown(); }
    void shutdown() {
        stop = 1;
        for (auto &w : work)
            w.post();
        lossReady.post();
        for (auto &t : workers)
            if (t.joinable())
                t.join();
    }
    Slot &at(int64_t i) { return slots[i % slots.size()]; }
    void convert(int64_t i, Slot &x) {
        int p = c.p;
        std::memmove(window.data(), window.data() + B * p, (B + shift) * p * sizeof(float));
        std::copy_n(x.raw.data(), B * p, window.data() + (B + shift) * p);
        const int64_t phase = i ? 1 + (i - 1) % 45 : 0;
#ifdef _WIN32
        if (!forceRows.empty()) {
            for (int t = 0; t < B; ++t) {
                const auto row = phase * B + t;
                forceRows[row].convert(folded.data() + row * span,
                                       window.data() + (B - 32) * p, p, x.force.data() + t * p);
            }
        } else
#elif (defined(__APPLE__) && defined(__aarch64__)) || defined(ASTER_PORTABLE)
        if (!forceBands.empty()) {
            // Keep the original port layout and FIR sample order. Each band
            // omits only columns zero in all of its rows.
            for (int t = 0; t < B; t += forceBandRows) {
                const auto row = phase * B + t;
                const auto [first, end] = forceBands[row / forceBandRows];
                float *out = x.force.data() + t * p;
                if (first == end) {
                    std::fill_n(out, forceBandRows * p, 0.f);
                    continue;
                }
                cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, forceBandRows, p,
                            end - first, 1.f, folded.data() + row * span + first, span,
                            window.data() + (B - 32 + first) * p, p, 0.f, out, p);
            }
        } else
#endif
        {
            cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, B, p, span, 1.f,
                        folded.data() + phase * B * span, span, window.data() + (B - 32) * p, p,
                        0.f, x.force.data(), p);
        }
        if (!i && shift)
            std::fill_n(x.force.data(), shift * p, 0.f);
        // Keep the converter's float output. Scan it once in memory order
        // for the projection and all three convolution tiers.
        std::fill(x.nonzero.begin(), x.nonzero.end(), 0u);
        for (int t = 0; t < B; t++)
            for (int j = 0; j < p; j++)
                x.nonzero[j] |= unsigned(x.force[t * p + j] != 0.f);
        // Correction reads only force and nonzero. Its FFTs can run while
        // projection builds the modal drive in this same slot.
        work[4].post();
        int count = 0;
        for (int j = 0; j < p; j++)
            if (x.nonzero[j])
                active[count++] = j;
        if (!count) {
            std::fill(x.acc.begin(), x.acc.end(), 0.);
            return;
        }
#ifdef ASTER_PORTABLE
        if (count >= 40 && count >= p / 2) {
            // Dense projection reads only immutable drive rows and this
            // slot's forces. Give the mechanics worker a head start on the
            // last 48 frames. It has separate scratch for pipelined blocks.
            x.splitDrive = true;
            work[3].post();
            projectDense(x, 0, B - tailRows, project32.data());
            return;
        }
#endif
        if (count >= 40) {
            auto force = x.force.data(), drive = drive32.data();
            int width = p;
            // Exclude only exactly zero columns. Keep the port order and
            // reuse packed drive rows until the sounding port set changes.
#ifdef _WIN32
            const int depth = count < p / 2 ? count : p;
            const int kc = projectionPanels[depth];
            const bool compact = count < (kc ? p : p / 2);
            if (compact) {
#else
            if (count < p / 2) {
#endif
                width = count;
#ifdef _WIN32
                const bool packDrive = !kc;
#else
                constexpr bool packDrive = true;
#endif
                if (packDrive && (int(cached.size()) != count ||
                                  !std::equal(cached.begin(), cached.end(), active.begin()))) {
                    cached.resize(count);
                    for (int j = 0; j < count; j++) {
                        cached[j] = active[j];
                        std::copy_n(drive + active[j] * N, N, compactDrive.data() + j * N);
                    }
                }
                for (int t = 0; t < B; t++)
                    for (int j = 0; j < count; j++)
                        compactForce[t * count + j] = force[t * p + active[j]];
                force = compactForce.data();
                if (packDrive)
                    drive = compactDrive.data();
            }
#ifdef _WIN32
            auto projectRows = [&](int from) {
                if (kc)
                    driveProjection.grouped(force + from * width, active.data(), width, depth, kc,
                                            B / 2, project32.data() + from * N);
                else
                    cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, B / 2, N, width, 1.f,
                                force + from * width, width, drive, N, 0.f,
                                project32.data() + from * N, N);
            };
            projectionWorker.run([&] { projectRows(B / 2); }, [&] { projectRows(0); });
#else
            cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, B, N, width, 1., force, width,
                        drive, N, 0., project32.data(), N);
#endif
            std::copy_n(project32.data(), B * N, x.acc.data());
            return;
        }
        for (int j = 0; j < count; j++)
            std::copy_n(c.drive + active[j] * N, N, drives.data() + j * N);
        for (int t = 0; t < B; t++)
            for (int j = 0; j < count; j++)
                packed[t * count + j] = x.force[t * p + active[j]];
        cblas_dgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, B, N, count, 1., packed.data(),
                    count, drives.data(), N, 0., x.acc.data(), N);
    }
#ifdef ASTER_PORTABLE
    void projectDense(Slot &x, int start, int count, float *scratch) {
        cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, count, N, c.p, 1.f,
                    x.force.data() + start * c.p, c.p, drive32.data(), N, 0.f, scratch, N);
        std::copy_n(scratch, count * N, x.acc.data() + start * N);
    }
#endif
    void advance(int64_t i, Slot &x) {
        auto run = [&](int from, int count) {
            if (!count)
                return;
            const auto lifter = x.lift.data() + 2 * c.heads * from;
            auto drive = x.acc.data() + N * from;
#if defined(__APPLE__) && !defined(ASTER_PORTABLE)
            if (clearBlock(&mech, count, c.mass, c.k, c.patterns, c.weights, lifter, drive, clearance))
                return;
#endif
            music_block(&mech, count, c.mass, c.k, c.patterns, c.weights, lifter, drive);
        };
        int t = 0;
        if (x.change >= 0) {
            t = x.change;
            if (i)
                run(0, t);
            mech.delta.swap(x.delta);
        }
        run(t, B - t);
    }
    // Split only time rows, keeping the complete 1408-mode sum per row.
    // Each worker owns a fixed row range of acc32 across all blocks.
    bool radiate(Slot &x, int worker) {
        int begin = 0, end = B;
#ifdef ASTER_PORTABLE
        // Worker 1 also handles controls. Workers 5 and 6 have no other jobs.
        begin = worker == 1 ? 0 : worker == 5 ? 32 : 80;
        end = worker == 1 ? 32 : worker == 5 ? 80 : B;
        auto &rows = x.micRows;
#else
        (void)worker;
        auto &rows = radiate32;
#endif
        std::copy_n(x.acc.data() + begin * N, (end - begin) * N, acc32.data() + begin * N);
#ifdef _WIN32
        if (x.reset >= 0)
            std::fill(overlap.begin(), overlap.end(), 0);
        pickup->process(acc32.data(), overlap.data()+2*c.off);
#else
        int width = 2 * c.len;
        cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasTrans, end - begin, width, N, .08f,
                    acc32.data() + begin * N, N, mic32.data(), N, 0.f, rows.data() + begin * width, width);
#ifdef ASTER_PORTABLE
        // All lanes visit slots in sequence. The last arrival acquires the
        // other rows and is the sole writer to the ordered overlap history.
        if (x.projected.fetch_add(1, std::memory_order_acq_rel) != 2)
            return false;
#endif
        if (x.reset >= 0)
            std::fill(overlap.begin(), overlap.end(), 0);
        for (int t = 0; t < B; t++) {
            auto dst = overlap.data() + 2 * (t + c.off);
            for (int j = 0; j < width; j++)
                dst[j] += rows[t * width + j];
        }
#endif
        std::copy_n(overlap.data(), 2 * B, x.pickup);
        std::memmove(overlap.data(), overlap.data() + 2 * B, 2 * (c.off + c.len) * sizeof(double));
        std::fill_n(overlap.data() + 2 * (c.off + c.len), 2 * B, 0.);
        return true;
    }
    // Stage 0 (strike and wire forces) feeds stage 2 (drive forces).
    // Stage 3 (mechanics) waits for stages 1 (loss control) and 2.
    // Stage 4 can convolve while stage 5 processes a different block.
    // Share a worker between loss updates and pickup. Each stream has its
    // own monotonically increasing sequence, even across a MIDI panic.
    // work[1] counts both kinds of job. The counters publish the slot
    // contents even if the worker handles the jobs in a different order.
    std::atomic<int64_t> submitted{0}, advanced{0};
    void loop(int worker) {
#if defined(__APPLE__) && !defined(ASTER_PORTABLE)
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
        BLASSetThreading(BLAS_THREADING_SINGLE_THREADED);
#endif
#ifdef ASTER_MAC_PERIODIC_WORKERS
        std::optional<AudioPolicy> prio;
#ifndef ASTER_VST
        if (live)
            prio.emplace();
#endif
#elif !defined(ASTER_PORTABLE)
        AudioPolicy prio(live);
#endif
#ifdef _WIN32
        if (live && worker == 3)
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
        int64_t next = 0, pickupIndex = 0;
        for (;;) {
            work[worker].wait();
            if (worker == 3)
                lossReady.wait();
            if (stop)
                return;
            int stage = std::min(worker, 5);
            if (worker == 1) {
                // Both producers wake this worker. Keep controls ahead of
                // mechanics but don't starve the oldest playable output.
                const bool canPlay = pickupIndex < advanced.load(std::memory_order_acquire);
                const auto available = submitted.load(std::memory_order_acquire);
                if (canPlay && (next >= pickupIndex + 3 || next == available))
                    stage = 5;
            }
            const auto i = stage == 5 ? pickupIndex++ : next++;
            auto &x = at(i);
#ifdef ASTER_MAC_PERIODIC_WORKERS
            // Queued blocks retain the scheduling policy of their submission.
            const bool periodic = live && !x.ordinaryWorkers;
            if (periodic != prio.has_value()) {
                if (periodic)
                    prio.emplace();
                else
                    prio.reset();
            }
#endif
            auto start = Clock::now();
            try {
                switch (stage) {
                case 0:
                    if (generate(source, x.cmds, x.ncmd, B, x.raw.data()))
                        throw std::runtime_error("source");
                    break;
                case 1:
                    if (x.reset >= 0) {
                        control.ntail = 0;
                        control.pedal = false;
                        std::fill_n(control.held, 128, false);
                        std::fill_n(control.headUp, 3, true);
                        std::fill_n(control.base, 3, control.upper);
                        std::fill_n(control.l, 66, 0.);
                        std::memset(control.ramp, 0, sizeof(control.ramp));
                    }
                    control.run(x.clock, x);
                    break;
                case 2:
                    if (x.reset >= 0)
                        std::fill(window.begin(), window.end(), 0);
                    convert(x.clock, x);
                    break;
                case 3:
#ifdef ASTER_PORTABLE
                    if (x.splitDrive) {
                        projectDense(x, B - tailRows, tailRows, tail32.data());
                        // Consume stage 2's completion signal before using
                        // the first 80 frames or publishing stage timings.
                        work[3].wait();
                        if (stop)
                            return;
                    }
#endif
                    if (x.reset >= 0) {
                        std::fill(mech.q.begin(), mech.q.end(), 0);
                        std::fill(mech.v.begin(), mech.v.end(), 0);
                        std::fill_n(mech.speed, 3, 0);
                        std::fill_n(mech.height, 3, lifted_clearance);
                    }
                    advance(i, x);
                    break;
                case 4:
                    if (x.reset >= 0)
                        filter.clear();
                    filter.step(i, x.force.data(), x.nonzero.data(), x.corr
#ifdef _WIN32
                                , correctionWorker
#endif
                    );
                    break;
                case 5:
                    if (!radiate(x, worker))
                        continue;
                    break;
                }
            } catch (...) {
                stop = -1;
                return;
            }
            x.finished[stage] = Clock::now();
            x.cost[stage] = ms(start, x.finished[stage]);
            switch (stage) {
            case 0:
                work[2].post();
                break;
            case 1:
                lossReady.post();
                break;
            case 2:
                work[3].post();
                break;
            case 3:
#ifdef ASTER_PORTABLE
                work[5].post();
                work[6].post();
#endif
                advanced.store(i + 1, std::memory_order_release);
                work[1].post();
                break;
            // Both output stages are independent. The last worker
            // publishes the slot after observing the other's writes.
            case 5:
            case 4: {
                if (x.finishedOutputs.fetch_add(1) == 0)
                    break;
                x.ready.store(true, std::memory_order_release);
#if defined(_WIN32) || defined(ASTER_VST)
                x.done.release();
#endif
                break;
            }
            }
        }
    }
#if defined(__APPLE__)
    int submit(const Cmd *cmds, int count, int64_t clock = -1, [[maybe_unused]] bool ordinaryWorkers = false) {
#else
    int submit(const Cmd *cmds, int count, int64_t clock = -1) {
#endif
        if (stop || count < 0 || count > 256 || (count && !cmds))
            return -1;
        int reset = -1;
        for (int j = 0; j < count; j++) {
            const auto a = cmds[j];
            // Bit test is valid even when compiling with fast math.
            uint64_t bits;
            std::memcpy(&bits, &a.value, sizeof(bits));
            if ((bits >> 52 & 2047) == 2047 || a.value < 0 || a.frame >= B ||
                (j && cmds[j - 1].frame > a.frame))
                return -1;
            if (a.key == 120)
                reset = j;
            else if (a.key != 123 && a.key != 0 &&
                     !(a.key >= 21 && a.key <= 108 && a.value <= 20) &&
                     !(a.key >= 149 && a.key <= 236 && a.value >= 1 && a.value <= 127 &&
                       int(a.value) == a.value))
                return -1;
        }
        if (nextIn - nextOut == int64_t(slots.size()))
            return 0;
        auto &x = at(nextIn++);
#ifdef ASTER_PORTABLE
        x.splitDrive = false;
        x.projected.store(0, std::memory_order_relaxed);
#endif
        x.finishedOutputs.store(0);
#ifdef ASTER_MAC_PERIODIC_WORKERS
        x.ordinaryWorkers = ordinaryWorkers;
#endif
        x.clock = clock < 0 ? nextIn - 1 : clock;
        x.ready.store(false);
        // Discard all pre-panic forces from this block. The live host
        // delivers earlier audio up to the exact panic frame.
        x.reset = reset < 0 ? -1 : int(cmds[reset].frame);
        if (reset >= 0) {
            cmds += reset;
            count -= reset;
        }
        x.ncmd = count;
        if (count)
            std::copy_n(cmds, count, x.cmds);
        if (reset >= 0)
            x.cmds[0].frame = 0;
        x.start = Clock::now();
        submitted.store(nextIn, std::memory_order_release);
        work[0].post();
        work[1].post();
        return 1;
    }
    bool muted = false;
    int read(double *stereo, Timing *stats, bool raw = false) {
        if (stop)
            return -1;
        if (nextOut == nextIn)
            return 0;
        auto &x = at(nextOut);
#if defined(_WIN32) || defined(ASTER_VST)
        if (!x.done.try_acquire_for(std::chrono::milliseconds(2)))
            return 0;
#endif
        if (!x.ready.load(std::memory_order_acquire))
            return 0;
        for (int i = 0; i < 256; i++)
            stereo[i] = x.pickup[i] + x.corr[i];
        if (x.reset >= 0)
            muted = true;
        if (muted) {
            int silence = B;
            for (int j = 0; j < x.ncmd; j++)
                if (x.cmds[j].key && x.cmds[j].value > 0) {
                    silence = x.cmds[j].frame;
                    muted = false;
                    break;
                }
            if (!raw)
                std::fill_n(stereo, 2 * silence, 0.);
        }
        if (stats) {
            std::copy_n(x.cost, stages, stats->stage);
            stats->ready = ms(x.start, std::max(x.finished[4], x.finished[5]));
        }
        nextOut++;
        return 1;
    }
};
static Pipeline *poly_create(Config *c, void *src, Generate gen, bool realtime) {
    if (!c || !src || !gen || c->p <= 0 || c->p > 472 || (c->heads != 1 && c->heads != 3))
        return nullptr;
    // Initialize Accelerate kernels before starting the device, on a
    // throwaway receiver. The actual strike source and state stay at rest.
    {
        auto warm = std::make_unique<Pipeline>(
            *c, c,
            [](void *ctx, const Cmd *, size_t, size_t n, float *dst) {
                std::fill_n(dst, n * static_cast<Config *>(ctx)->p, 1.e-9f);
                return 0;
            },
            realtime);
        for (int j = 0; j < 8; ++j)
#if defined(__APPLE__) && defined(ASTER_VST)
            warm->submit(nullptr, 0, -1, true);
#else
            warm->submit(nullptr, 0);
#endif
        double out[256];
        auto deadline = Clock::now() + std::chrono::seconds(10);
        while (warm->nextOut < 8) {
            if (Clock::now() > deadline)
                return nullptr;
            int rc = warm->read(out, nullptr);
            if (rc < 0)
                return nullptr;
            if (!rc)
                std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    }
    return new Pipeline(*c, src, gen, realtime);
}
} // namespace poly

#include <fstream>
#include <string>
namespace poly {
extern "C" {
void *wire_create(const uint32_t *, size_t, size_t, bool);
int wire_block(void *, const Cmd *, size_t, size_t, float *);
void wire_drop(void *);
}
struct Bank {
    std::filesystem::path dir;
    std::vector<std::shared_ptr<void>> storage;
    template <class T> const T *load(const char *name, size_t count, const char *expected) {
        auto path = dir / name;
        const size_t bytes = count * sizeof(T);
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file || file.tellg() != std::streamoff(bytes))
            throw std::runtime_error("Missing or wrong-sized model file: " + path.string());
        file.seekg(0);
        auto data = std::make_shared<std::vector<T>>(count);
        if (!file.read(reinterpret_cast<char *>(data->data()), bytes))
            throw std::runtime_error("Cannot read model file: " + path.string());
        unsigned char hash[32];
#ifdef _WIN32
        hashTable(data->data(), bytes, hash);
#elif defined(ASTER_PORTABLE)
        if (!SHA256(reinterpret_cast<const unsigned char *>(data->data()), bytes, hash))
            throw std::runtime_error("Cannot hash model file: " + path.string());
#else
        CC_SHA256(data->data(), bytes, hash);
#endif
        char hex[65];
        for (int j = 0; j < 32; j++)
            snprintf(hex + j * 2, 3, "%02x", hash[j]);
        if (std::strcmp(hex, expected))
            throw std::runtime_error("Model checksum mismatch: " + path.string());
        storage.push_back(data);
        return data->data();
    }
    // Keep a single shared copy of the consumed triangle after verifying the asset.
    const double *loadLoss(const char *name, size_t count, const char *expected) {
        const auto *values = load<double>(name, count, expected);
        const int groups = int(count / (H * H));
        auto packed = std::make_shared<Vec>(size_t(groups) * triangleSize);
        packLossTriangle(values, packed->data(), groups);
        storage.back() = packed;
        return packed->data();
    }
#include "bank.inc"
    explicit Bank(const std::filesystem::path &path) : dir(path) {}
};

// Only initialization takes the lock. The last instance releases the bank.
static std::shared_ptr<const Bank> sharedBank(const std::filesystem::path &path) {
    static std::mutex mutex;
    static std::weak_ptr<const Bank> cache;
    std::lock_guard lock(mutex);
    if (auto bank = cache.lock(); bank && bank->dir == path)
        return bank;
    auto bank = std::make_shared<Bank>(path);
    cache = bank;
    return bank;
}
struct Instrument::Impl {
    bool live;
    std::shared_ptr<const Bank> bank;
    Config config = bank->config;
    std::unique_ptr<void, decltype(&wire_drop)> source{
        wire_create(bank->ids, config.p, 8 - Pipeline::threads, live), wire_drop};
    std::unique_ptr<Pipeline> pipeline;
    explicit Impl(const std::filesystem::path &path, bool realtime)
        : live(realtime), bank(sharedBank(path)) {
        if (!source)
            throw std::runtime_error("Could not initialize the embedded piano source");
        pipeline.reset(poly_create(&config, source.get(), wire_block, live));
        if (!pipeline)
            throw std::runtime_error("Could not initialize the stereo renderer");
    }
};
Instrument::Instrument(const std::filesystem::path &path, bool live)
    : impl(std::make_unique<Impl>(path, live)) {}
Instrument::~Instrument() = default;
int Instrument::submit(const Cmd *e, int n) { return impl->pipeline->submit(e, n); }
int Instrument::read(double *out, Timing *t) { return out ? impl->pipeline->read(out, t) : -1; }
int Instrument::submitAt(const Cmd *e, int n, int64_t block) {
    return impl->pipeline->submit(e, n, block);
}
#if defined(__APPLE__)
int Instrument::submitAt(const Cmd *e, int n, int64_t block, bool ordinaryWorkers) {
    return impl->pipeline->submit(e, n, block, ordinaryWorkers);
}
#endif
int Instrument::readRaw(double *out) { return out ? impl->pipeline->read(out, nullptr, true) : -1; }
int64_t Instrument::written() const { return impl->pipeline->nextIn; }
int64_t Instrument::consumed() const { return impl->pipeline->nextOut; }
} // namespace poly
