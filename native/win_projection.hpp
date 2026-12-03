#pragma once
#include <immintrin.h>
#include <vector>

namespace poly {
// Eigen evaluates a row-major product using the transposed column-major
// problem. The AVX2 two- and three-packet kernels use one running sum.
// Fall back when a panel uses the single-packet, alternating-sum kernel.
inline int sequentialProductPanel(int rows, int columns, int depth) {
#ifndef EIGEN_VECTORIZE_FMA
    return 0;
#else
    using Traits = Eigen::internal::gebp_traits<float, float>;
    Eigen::Index kc = depth, mc = columns, nc = rows;
    Eigen::internal::computeProductBlockingSizes<float, float>(kc, mc, nc);
    const auto tail = columns % mc;
    if (Traits::mr != 24 || Traits::nr != 4 || nc % 4 || rows % 4 ||
        mc % 8 || mc % 24 == 8 || tail % 8 || tail % 24 == 8)
        return 0;
    return int(kc);
#endif
}

struct ForceRow {
    int first, end;

    void convert(const float *taps, const float *input, int ports, float *out) const {
        int port = 0;
        for (; port + 32 <= ports; port += 32) {
            auto a = _mm256_setzero_ps(), b = a, c = a, d = a;
            for (int t = first; t < end; ++t) {
                const auto w = _mm256_broadcast_ss(taps + t);
                const auto *x = input + t * ports + port;
                a = _mm256_fmadd_ps(w, _mm256_loadu_ps(x), a);
                b = _mm256_fmadd_ps(w, _mm256_loadu_ps(x + 8), b);
                c = _mm256_fmadd_ps(w, _mm256_loadu_ps(x + 16), c);
                d = _mm256_fmadd_ps(w, _mm256_loadu_ps(x + 24), d);
            }
            _mm256_storeu_ps(out + port, a);
            _mm256_storeu_ps(out + port + 8, b);
            _mm256_storeu_ps(out + port + 16, c);
            _mm256_storeu_ps(out + port + 24, d);
        }
        for (; port + 8 <= ports; port += 8) {
            auto value = _mm256_setzero_ps();
            for (int t = first; t < end; ++t)
                value = _mm256_fmadd_ps(_mm256_broadcast_ss(taps + t),
                                        _mm256_loadu_ps(input + t * ports + port), value);
            _mm256_storeu_ps(out + port, value);
        }
        for (; port < ports; ++port) {
            float value = 0.;
            for (int t = first; t < end; ++t)
                value += taps[t] * input[t * ports + port];
            out[port] = value;
        }
    }
};

// Store 16 adjacent output modes for each port together. Each tile stays in
// cache while it is reused over all time rows. Columns that are exactly
// silent are excluded before this step, in the original port order.
class DriveProjection {
    static constexpr int tile = 16;
    const int ports, modes;
    std::vector<float> coeff;

  public:
    DriveProjection(int p, int n, const double *drive) : ports(p), modes(n), coeff(p * n) {
        for (int j = 0; j < modes; j += tile)
            for (int k = 0; k < ports; ++k)
                for (int m = 0; m < tile; ++m)
                    coeff[j * ports + k * tile + m] = float(drive[k * modes + j + m]);
    }

  private:
    void panel(const float *force, const int *active, int width, int begin, int end,
               int rows, float *out, bool add) const {
        for (int mode = 0; mode < modes; mode += tile) {
            const auto *tileCoeff = coeff.data() + mode * ports;
            for (int row = 0; row < rows; row += 4) {
                const auto *x = force + row * width;
                auto a0 = _mm256_setzero_ps(), b0 = a0, c0 = a0, d0 = a0;
                auto a1 = a0, b1 = a0, c1 = a0, d1 = a0;
                for (int k = begin; k < end; ++k) {
                    const auto *w = tileCoeff + active[k] * tile;
                    const auto lo = _mm256_loadu_ps(w), hi = _mm256_loadu_ps(w + 8);
                    const auto a = _mm256_broadcast_ss(x + k);
                    const auto b = _mm256_broadcast_ss(x + k + width);
                    const auto c = _mm256_broadcast_ss(x + k + 2 * width);
                    const auto d = _mm256_broadcast_ss(x + k + 3 * width);
                    a0 = _mm256_fmadd_ps(a, lo, a0);
                    a1 = _mm256_fmadd_ps(a, hi, a1);
                    b0 = _mm256_fmadd_ps(b, lo, b0);
                    b1 = _mm256_fmadd_ps(b, hi, b1);
                    c0 = _mm256_fmadd_ps(c, lo, c0);
                    c1 = _mm256_fmadd_ps(c, hi, c1);
                    d0 = _mm256_fmadd_ps(d, lo, d0);
                    d1 = _mm256_fmadd_ps(d, hi, d1);
                }
                auto *y = out + row * modes + mode;
                if (add) {
                    a0 = _mm256_add_ps(_mm256_loadu_ps(y), a0);
                    a1 = _mm256_add_ps(_mm256_loadu_ps(y + 8), a1);
                    b0 = _mm256_add_ps(_mm256_loadu_ps(y + modes), b0);
                    b1 = _mm256_add_ps(_mm256_loadu_ps(y + modes + 8), b1);
                    c0 = _mm256_add_ps(_mm256_loadu_ps(y + 2 * modes), c0);
                    c1 = _mm256_add_ps(_mm256_loadu_ps(y + 2 * modes + 8), c1);
                    d0 = _mm256_add_ps(_mm256_loadu_ps(y + 3 * modes), d0);
                    d1 = _mm256_add_ps(_mm256_loadu_ps(y + 3 * modes + 8), d1);
                }
                _mm256_storeu_ps(y, a0);
                _mm256_storeu_ps(y + 8, a1);
                _mm256_storeu_ps(y + modes, b0);
                _mm256_storeu_ps(y + modes + 8, b1);
                _mm256_storeu_ps(y + 2 * modes, c0);
                _mm256_storeu_ps(y + 2 * modes + 8, c1);
                _mm256_storeu_ps(y + 3 * modes, d0);
                _mm256_storeu_ps(y + 3 * modes + 8, d1);
            }
        }
    }

  public:
    // Preserve each original reduction panel before skipping silent ports.
    // The original depth is either the packed width or all wire ports.
    void grouped(const float *force, const int *active, int count, int depth, int kc,
                 int rows, float *out) const {
        int begin = 0;
        for (int end = kc; begin < count; end += kc) {
            int stop = begin;
            if (depth == count)
                stop = std::min(end, count);
            else
                while (stop < count && active[stop] < end)
                    ++stop;
            if (stop != begin)
                panel(force, active, count, begin, stop, rows, out, begin != 0);
            begin = stop;
        }
    }
};
} // namespace poly
