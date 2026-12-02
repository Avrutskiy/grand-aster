// Fixed-size, staggered stereo convolution. All storage is allocated at load.
#include <bit>
#include <array>
#include <vector>
#include <algorithm>
#include <memory>
namespace poly {
using Vec = std::vector<double>;
constexpr int B = 128, N = 1408, H = 64, NM = N * H;
using Real = float;
#ifdef _WIN32
using FFT = std::unique_ptr<SplitFFT>;
#else
using FFT = FFTSetup;
using Split = DSPSplitComplex;
#endif
using Wave = std::vector<Real>;
struct Tier {
    int length, parts, delay, ports, step, log, nf;
    FFT fft;
    Wave coeff, history, re, im, acc;
    std::vector<bool> active;
    Tier(int l, int k, int d, int p, const double *taps)
        : length(l), parts(k), delay(d), ports(p), step(l / B), log(std::countr_zero(unsigned(2 * l))),
          nf(l + 1), coeff(4 * nf * k * p), history(2 * nf * k * p), re(2 * l), im(2 * l),
          acc(4 * nf), active(k * p) {
#ifdef _WIN32
        fft = std::make_unique<SplitFFT>(2*l);
#else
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
#ifndef _WIN32
    ~Tier() { vDSP_destroy_fftsetup(fft); }
#endif
    void forward(Real *out) {
        std::fill(re.begin() + length, re.end(), 0.);
        std::fill(im.begin(), im.end(), 0.);
#ifdef _WIN32
        fft->run(re.data(),im.data(),false);
#else
        Split z{re.data(), im.data()};
        vDSP_fft_zip(fft, &z, 1, log, FFT_FORWARD);
#endif
        std::copy_n(re.data(), nf, out);
        std::copy_n(im.data(), nf, out + nf);
    }
    // Input is a duplicated 2048-frame circular history, contiguous per wire.
    void process(int64_t block, const Wave &in, const std::vector<unsigned> &recent, Vec &sum) {
        int phase = block % step, slot = (block / step) % parts;
        int lo = ports * phase / step, hi = ports * (phase + 1) / step;
        std::fill(acc.begin(), acc.end(), 0.);
        bool nonzero = false;
        for (int j = lo; j < hi; j++) {
            const Real *x = in.data() + 4096 * j + 2048 + (block % 16 + 1) * B - length;
            int id = j * parts + slot;
            active[id] = (recent[j] & ((1u << step) - 1)) != 0;
            if (active[id]) {
                std::copy_n(x, length, re.data());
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
                    for (int b = 0; b < nf; b++) {
                        y[b] += f[b] * h[b] - f[b + nf] * h[b + nf];
                        y[b + nf] += f[b] * h[b + nf] + f[b + nf] * h[b];
                    }
                }
            }
        }
        if (!nonzero)
            return;
        // Future contribution begins at or after the current block.
        int offset = (block * B + B - length + delay) % 8192;
        for (int c = 0; c < 2; c++) {
            auto y = acc.data() + 2 * c * nf;
            std::copy_n(y, nf, re.data());
            std::copy_n(y + nf, nf, im.data());
            for (int b = 1; b < length; b++) {
                re[2 * length - b] = re[b];
                im[2 * length - b] = -im[b];
            }
#ifdef _WIN32
            fft->run(re.data(),im.data(),true);
#else
            Split z{re.data(), im.data()};
            vDSP_fft_zip(fft, &z, 1, log, FFT_INVERSE);
#endif
            for (int b = 0; b < 2 * length; b++)
                sum[2 * ((offset + b) % 8192) + c] += re[b] / (2 * length);
        }
    }
};
struct Filter {
    int p;
    Wave in;
    std::vector<unsigned> recent;
    Vec sum;
    Tier first, middle, last;
    Filter(int ports, const double *taps)
        : p(ports), in(ports * 4096), recent(ports), sum(8192 * 2), first(128, 4, 0, p, taps),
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
    void step(int64_t i, const float *force, const unsigned *nonzero, double *out) {
        for (int j = 0; j < p; j++) {
            auto x = in.data() + 4096 * j + i % 16 * B;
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
            std::copy_n(x, B, x + 2048);
        }
        first.process(i, in, recent, sum);
        middle.process(i, in, recent, sum);
        last.process(i, in, recent, sum);
        auto y = sum.data() + 2 * (i % 64) * B;
        std::copy_n(y, 2 * B, out);
        std::fill_n(y, 2 * B, 0.);
    }
};
} // namespace poly
