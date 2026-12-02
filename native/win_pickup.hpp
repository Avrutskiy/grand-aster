#pragma once
#include "win_math.hpp"
#include <immintrin.h>
#include <array>
#include <cmath>

// Overlap-add FIR. A 128-frame input and 259-tap response fit in 512
// samples. Transform eight independent body modes at once. Packing even
// and odd time samples halves the transform length for real input.
class Pickup {
    using V = __m256;
    struct C {
        V r, i;
    };
    static constexpr int N = 1408, bins = 257;
    std::array<int, 256> reverse{};
    std::array<C, 256> roots, z;
    std::vector<C> taps;
    std::array<C, 2 * bins> sum;
    SplitFFT inverse{512};
    float re[512], im[512];
    static C mul(C a, C b) {
        return {_mm256_fmsub_ps(a.r, b.r, _mm256_mul_ps(a.i, b.i)),
                _mm256_fmadd_ps(a.i, b.r, _mm256_mul_ps(a.r, b.i))};
    }
    static C add(C a, C b) { return {_mm256_add_ps(a.r, b.r), _mm256_add_ps(a.i, b.i)}; }
    static C sub(C a, C b) { return {_mm256_sub_ps(a.r, b.r), _mm256_sub_ps(a.i, b.i)}; }
    static V neg(V a) { return _mm256_sub_ps(_mm256_setzero_ps(), a); }
    static float reduce(V a) {
        auto b = _mm_add_ps(_mm256_castps256_ps128(a), _mm256_extractf128_ps(a, 1));
        b = _mm_hadd_ps(b, b);
        return _mm_cvtss_f32(_mm_hadd_ps(b, b));
    }

  public:
    Pickup(const float *mic, int len) : taps(N / 8 * 2 * bins) {
        if (len != 259)
            throw std::runtime_error("Unexpected microphone dimensions");
        for (int i = 0; i < 256; i++) {
            for (int j = 0; j < 8; j++)
                reverse[i] |= ((i >> j) & 1) << (7 - j);
            double a = -3.14159265358979323846 * i / 256;
            roots[i] = {_mm256_set1_ps(float(std::cos(a))), _mm256_set1_ps(float(std::sin(a)))};
        }
        for (int m = 0; m < N; m++)
            for (int c = 0; c < 2; c++) {
                std::fill_n(re, 512, 0.f);
                std::fill_n(im, 512, 0.f);
                for (int t = 0; t < len; t++)
                    re[t] = mic[(2 * t + c) * N + m];
                inverse.run(re, im, false);
                for (int k = 0; k < bins; k++) {
                    auto &h = taps[(m / 8 * 2 + c) * bins + k];
                    h.r.m256_f32[m % 8] = re[k];
                    h.i.m256_f32[m % 8] = im[k];
                }
            }
    }
    void process(const float *acc, double *out) {
        sum.fill({});
        for (int m = 0; m < N; m += 8) {
            // The first two radix-2 stages duplicate the input because
            // the final three quarters of the time series are zero.
            for (int t = 0; t < 64; t++) {
                C v{_mm256_loadu_ps(acc + 2 * t * N + m),
                    _mm256_loadu_ps(acc + (2 * t + 1) * N + m)};
                for (int n = 0; n < 4; n++)
                    z[reverse[t] + n] = v;
            }
            for (int half = 4; half < 256; half *= 2)
                for (int start = 0; start < 256; start += 2 * half)
                    for (int t = 0; t < half; t++) {
                        C a = z[start + t], b = mul(z[start + t + half], roots[t * (256 / half)]);
                        z[start + t] = add(a, b);
                        z[start + t + half] = sub(a, b);
                    }
            // Reconstruct twice the positive-frequency spectrum.
            auto h = taps.data() + (m / 8) * 2 * bins;
            for (int k = 0; k < bins; k++) {
                C a = z[k & 255], b = z[(256 - k) & 255];
                b.i = neg(b.i);
                C w = k == 256 ? C{_mm256_set1_ps(-1.f), _mm256_setzero_ps()} : roots[k];
                C d = mul(sub(a, b), w);
                C x = add(add(a, b), {d.i, neg(d.r)});
                for (int c = 0; c < 2; c++) {
                    int j = c * bins + k;
                    sum[j] = add(sum[j], mul(x, h[j]));
                }
            }
        }
        for (int c = 0; c < 2; c++) {
            for (int k = 0; k < bins; k++) {
                re[k] = reduce(sum[c * bins + k].r);
                im[k] = reduce(sum[c * bins + k].i);
                if (k && k < 256) {
                    re[512 - k] = re[k];
                    im[512 - k] = -im[k];
                }
            }
            inverse.run(re, im, true);
            for (int t = 0; t < 386; t++)
                out[2 * t + c] += re[t] * (.08 / 1024.);
        }
    }
};
