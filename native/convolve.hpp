// Fixed-size, staggered stereo convolution. All storage is allocated at load.
#include <bit>
#include <array>
#include <vector>
#include <algorithm>
#include <memory>
#ifdef _WIN32
#include <immintrin.h>
#endif
#include <cstdint>
#include <span>
namespace poly {
using Vec = std::vector<double>;
constexpr int B = 128, N = 1408, H = 64, NM = N * H;
using Real = float;
#if defined(_WIN32) || defined(ASTER_PORTABLE)
using FFT = std::unique_ptr<RealFFT>;
#else
using FFT = FFTSetup;
using Split = DSPSplitComplex;
// vDSP's short FFT uses different arithmetic for different scratch
// alignments. Keep each released Mac format's observed address residues
// for coefficient setup, forward transforms and inverse transforms.
#ifdef ASTER_VST
constexpr unsigned shortFftRealOffset = 0, shortFftImagOffset = 176;
#else
constexpr unsigned shortFftRealOffset = 144, shortFftImagOffset = 144;
#endif
#endif
using Wave = std::vector<Real>;
constexpr int correctionHistoryFrames = 16 * B;
#ifdef _WIN32
constexpr int correctionPortStride = 2 * correctionHistoryFrames;
#else
constexpr int correctionPortStride = correctionHistoryFrames;
#endif
struct Tier {
    int length, parts, delay, ports, step, log, nf;
    FFT fft;
    Wave coeff, history;
#ifdef _WIN32
    Wave re, im;
#elif defined(ASTER_PORTABLE)
    Wave re;
#else
    std::unique_ptr<Real[]> fftScratch;
    std::span<Real> re, im;
#endif
    Wave acc;
    std::vector<bool> active;
#ifdef _WIN32
    Wave response;
    int responseOffset = -1;
#endif
    Tier(int l, int k, int d, int p, const double *taps)
        : length(l), parts(k), delay(d), ports(p), step(l / B), log(std::countr_zero(unsigned(2 * l))),
          nf(l + 1), coeff(4 * nf * k * p), history(2 * nf * k * p),
#ifdef _WIN32
          re(2 * l), im(2 * l),
#elif defined(ASTER_PORTABLE)
          re(2 * l),
#else
          fftScratch(std::make_unique<Real[]>(4 * l + 3 * 256 / sizeof(Real))),
#endif
          acc(4 * nf), active(k * p)
#ifdef _WIN32
          , response(4 * l)
#endif
    {
#if defined(_WIN32) || defined(ASTER_PORTABLE)
        fft = std::make_unique<RealFFT>(2 * l);
#else
        const auto address = reinterpret_cast<std::uintptr_t>(fftScratch.get());
        const auto skip = ((-address) & 255u) / sizeof(Real);
        const auto n = static_cast<std::size_t>(2 * l);
        const auto imOffset = l == 128 ? shortFftImagOffset / sizeof(Real) : 0;
        Real *start = fftScratch.get() + skip;
        const auto reOffset = l == 128 ? shortFftRealOffset / sizeof(Real) : 0;
        re = {start + reOffset, n};
        im = {start + n + 256 / sizeof(Real) + imOffset, n};
        fft = vDSP_create_fftsetup(log, kFFTRadix2);
#endif
        if (!fft)
            throw std::bad_alloc();
        for (int j = 0; j < p; ++j)
            for (int part = 0; part < k; ++part)
                for (int c = 0; c < 2; ++c) {
                    for (int t = 0; t < l; ++t)
                        re[t] = taps[(j * 6144 + d + part * l + t) * 2 + c];
                    forward(coeff.data() + ((j * k + part) * 2 + c) * 2 * nf);
                }
    }
#if !defined(_WIN32) && !defined(ASTER_PORTABLE)
    ~Tier() { vDSP_destroy_fftsetup(fft); }
#endif
    void forward(Real *out) {
#if defined(_WIN32) || defined(ASTER_PORTABLE)
        fft->forward(re.data(), out);
#else
        std::fill(re.begin() + length, re.end(), 0.);
        std::fill(im.begin(), im.end(), 0.);
        Split z{re.data(), im.data()};
        vDSP_fft_zip(fft, &z, 1, log, FFT_FORWARD);
        std::copy_n(re.data(), nf, out);
        std::copy_n(im.data(), nf, out + nf);
#endif
    }
    // Each wire retains the most recent 2048 force frames.
    void process(int64_t block, const Wave &in, const std::vector<unsigned> &recent
#ifndef _WIN32
                 , Vec &sum
#endif
    ) {
        int phase = block % step, slot = (block / step) % parts;
        int lo = ports * phase / step, hi = ports * (phase + 1) / step;
        std::fill(acc.begin(), acc.end(), 0.);
        bool nonzero = false;
        for (int j = lo; j < hi; j++) {
            int id = j * parts + slot;
            active[id] = (recent[j] & ((1u << step) - 1)) != 0;
            if (active[id]) {
                const int start = int(block % 16 + 1) * B - length;
                const Real *wire = in.data() + correctionPortStride * j;
#ifdef _WIN32
                std::copy_n(wire + correctionHistoryFrames + start, length, re.data());
#else
                // Assemble precisely the original FFT input in its existing
                // scratch array. Only a window crossing the ring end splits.
                if (start >= 0) {
                    std::copy_n(wire + start, length, re.data());
                } else {
                    std::copy_n(wire + correctionHistoryFrames + start, -start, re.data());
                    std::copy_n(wire, length + start, re.data() - start);
                }
#endif
                forward(history.data() + id * 2 * nf);
            }
            for (int i = 0; i < parts; i++) {
                int idx = j * parts + (slot - i + parts) % parts;
                if (!active[idx])
                    continue;
                nonzero = true;
                auto f = history.data() + idx * 2 * nf;
                for (int c = 0; c < 2; c++) {
                    auto h = coeff.data() + ((j * parts + i) * 2 + c) * 2 * nf;
                    auto y = acc.data() + c * 2 * nf;
                    int b = 0;
#ifdef _WIN32
                    for (; b + 8 <= nf; b += 8) {
                        const auto fr = _mm256_loadu_ps(f + b);
                        const auto fi = _mm256_loadu_ps(f + b + nf);
                        const auto hr = _mm256_loadu_ps(h + b);
                        const auto hi = _mm256_loadu_ps(h + b + nf);
                        const auto real = _mm256_sub_ps(_mm256_mul_ps(fr, hr), _mm256_mul_ps(fi, hi));
                        const auto imag = _mm256_add_ps(_mm256_mul_ps(fr, hi), _mm256_mul_ps(fi, hr));
                        _mm256_storeu_ps(y + b, _mm256_add_ps(_mm256_loadu_ps(y + b), real));
                        _mm256_storeu_ps(y + b + nf, _mm256_add_ps(_mm256_loadu_ps(y + b + nf), imag));
                    }
#endif
                    for (; b < nf; b++) {
                        y[b] += f[b] * h[b] - f[b + nf] * h[b + nf];
                        y[b + nf] += f[b] * h[b + nf] + f[b + nf] * h[b];
                    }
                }
            }
        }
        if (!nonzero) {
#ifdef _WIN32
            responseOffset = -1;
#endif
            return;
        }
        // Future contribution begins at or after the current block.
        int offset = (block * B + B - length + delay) % 8192;
#ifdef _WIN32
        responseOffset = offset;
#endif
        for (int c = 0; c < 2; c++) {
            auto y = acc.data() + 2 * c * nf;
#ifdef _WIN32
            fft->inverse(y, re.data());
            for (int b = 0; b < 2 * length; b++)
                response[2 * b + c] = re[b] / (2 * length);
#else
#ifdef ASTER_PORTABLE
            fft->inverse(y, re.data());
#else
            std::copy_n(y, nf, re.data());
            std::copy_n(y + nf, nf, im.data());
            for (int b = 1; b < length; b++) {
                re[2 * length - b] = re[b];
                im[2 * length - b] = -im[b];
            }
            Split z{re.data(), im.data()};
            vDSP_fft_zip(fft, &z, 1, log, FFT_INVERSE);
#endif
            for (int b = 0; b < 2 * length; b++)
                sum[2 * ((offset + b) % 8192) + c] += re[b] / (2 * length);
#endif
        }
    }
#ifdef _WIN32
    void overlapAdd(Vec &sum) const {
        if (responseOffset < 0)
            return;
        const int offset = 2 * responseOffset;
        const int end = std::min(int(response.size()), int(sum.size()) - offset);
        for (int j = 0; j < end; j++)
            sum[offset + j] += response[j];
        for (int j = end; j < int(response.size()); j++)
            sum[j - end] += response[j];
    }
#endif
};
struct Filter {
    int p;
    Wave in;
    std::vector<unsigned> recent;
    Vec sum;
    Tier first, middle, last;
    Filter(int ports, const double *taps)
        : p(ports), in(ports * correctionPortStride), recent(ports), sum(8192 * 2), first(128, 4, 0, p, taps),
          middle(512, 3, 512, p, taps), last(2048, 2, 2048, p, taps) {}
    void clear() {
        std::fill(recent.begin(), recent.end(), 0u);
        std::fill(in.begin(), in.end(), 0);
        std::fill(sum.begin(), sum.end(), 0);
        for (auto tier : {&first, &middle, &last}) {
            std::fill(tier->active.begin(), tier->active.end(), false);
            std::fill(tier->acc.begin(), tier->acc.end(), 0);
        }
    }
    void step(int64_t i, const float *force, const unsigned *nonzero, double *out
#ifdef _WIN32
              , BlockWorker &worker
#endif
    ) {
        for (int j = 0; j < p; j++) {
            auto x = in.data() + correctionPortStride * j + i % 16 * B;
            // Bit 15 describes the old contents of this circular slot.
            bool dirty = (recent[j] & (1u << 15)) != 0;
            recent[j] = (recent[j] << 1) | nonzero[j];
            if (nonzero[j]) {
                for (int t = 0; t < B; t++)
                    x[t] = force[p * t + j];
            } else if (dirty) {
                std::fill_n(x, B, 0.f);
            } else {
                continue;
            }
#ifdef _WIN32
            std::copy_n(x, B, x + correctionHistoryFrames);
#endif
        }
#ifdef _WIN32
        worker.run([&] {
            middle.process(i, in, recent);
            last.process(i, in, recent);
        }, [&] { first.process(i, in, recent); });
        for (auto tier : {&first, &middle, &last})
            tier->overlapAdd(sum);
#else
        first.process(i, in, recent, sum);
        middle.process(i, in, recent, sum);
        last.process(i, in, recent, sum);
#endif
        auto y = sum.data() + 2 * (i % 64) * B;
        std::copy_n(y, 2 * B, out);
        std::fill_n(y, 2 * B, 0.);
    }
};
} // namespace poly
