#ifdef _WIN32
#include "win_math.hpp"
#elif defined(ASTER_PORTABLE)
#include "portable_math.hpp"
#else
#include <Accelerate/Accelerate.h>
#endif
#include <vector>
// Moving E4 damper. Upward displacement is positive throughout.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace {
constexpr double gravity = 9.80665;
constexpr double lifted_clearance = 0.0015;
constexpr double felt_stiffness = 2.0e6, lifter_stiffness = 2.0e6;
constexpr double felt_viscosity = 0.75, lifter_viscosity = 0.35, speed_scale = 0.10;
constexpr double pivot_drag = 0.008;

// The tangent is a derivative with respect to a selected event time in seconds.
struct Dual {
    double value, tangent;
    Dual(double value_ = 0., double tangent_ = 0.) : value(value_), tangent(tangent_) {}
};
Dual operator+(Dual a, Dual b) { return {a.value + b.value, a.tangent + b.tangent}; }

Dual operator*(Dual a, Dual b) {
    return {a.value * b.value, a.tangent * b.value + a.value * b.tangent};
}
Dual square(Dual a) { return a * a; }

struct Contact {
    Dual force, dissipated_power;
    double potential;
};
Contact contact(Dual compression, Dual relative_speed, double stiffness, double viscosity,
                double slip_speed = speed_scale) {
    if (compression.value <= 0.)
        return {};
    const double s = std::tanh(relative_speed.value / slip_speed);
    const Dual slip{s, (1. - s * s) * relative_speed.tangent / slip_speed};
    const Dual elastic = stiffness * square(compression);
    const Dual viscous = elastic * viscosity * slip;
    return {elastic + viscous, viscous * relative_speed, elastic.value * compression.value / 3.};
}

constexpr int G = 64;
constexpr int triangleSize = G * (G + 1) / 2;

void packLossTriangle(const double *matrix, double *triangle, int groups) {
    for (int b = 0; b < groups; ++b, matrix += G * G)
        for (int row = 0; row < G; ++row) {
            std::copy_n(matrix + row * G + row, G - row, triangle);
            triangle += G - row;
        }
}
constexpr double h = 1. / 48000;
using Vec = std::vector<double>;

#ifdef _WIN32
// Match the MSVC AVX2 row dot: two 8-lane FMA accumulators,
// followed by horizontal additions within each 128-bit half.
void applyLoss(const float *matrix, const float *rhs, float *term) {
    for (int j = 0; j < G; j += 4) {
        const auto *row = matrix + j * G;
        auto a0 = _mm256_setzero_ps(), b0 = a0, c0 = a0, d0 = a0;
        auto a1 = a0, b1 = a0, c1 = a0, d1 = a0;
        for (int k = 0; k < G; k += 16) {
            const auto v0 = _mm256_loadu_ps(rhs + k);
            const auto v1 = _mm256_loadu_ps(rhs + k + 8);
            a0 = _mm256_fmadd_ps(v0, _mm256_loadu_ps(row + k), a0);
            b0 = _mm256_fmadd_ps(v0, _mm256_loadu_ps(row + G + k), b0);
            c0 = _mm256_fmadd_ps(v0, _mm256_loadu_ps(row + 2 * G + k), c0);
            d0 = _mm256_fmadd_ps(v0, _mm256_loadu_ps(row + 3 * G + k), d0);
            a1 = _mm256_fmadd_ps(v1, _mm256_loadu_ps(row + k + 8), a1);
            b1 = _mm256_fmadd_ps(v1, _mm256_loadu_ps(row + G + k + 8), b1);
            c1 = _mm256_fmadd_ps(v1, _mm256_loadu_ps(row + 2 * G + k + 8), c1);
            d1 = _mm256_fmadd_ps(v1, _mm256_loadu_ps(row + 3 * G + k + 8), d1);
        }
        const auto ab = _mm256_hadd_ps(_mm256_add_ps(a0, a1), _mm256_add_ps(b0, b1));
        const auto cd = _mm256_hadd_ps(_mm256_add_ps(c0, c1), _mm256_add_ps(d0, d1));
        const auto sums = _mm256_hadd_ps(ab, cd);
        _mm_storeu_ps(term + j, _mm_add_ps(_mm256_castps256_ps128(sums),
                                          _mm256_extractf128_ps(sums, 1)));
    }
}
#endif

double dot(const double *x, const double *y, int n) {
    double val = 0;
#ifdef __clang__
#pragma clang loop vectorize(enable)
#endif
    for (int i = 0; i < n; ++i)
        val += x[i] * y[i];
    return val;
}
} // namespace

struct Music {
    int heads, n;
    Vec R, q, v;
    std::vector<float> delta = std::vector<float>(n * G);
    double height[3], speed[3]{};
    Music(int heads_, int n_) : heads(heads_), n(n_), R(n * G), q(n), v(n) {
        std::fill_n(height, 3, lifted_clearance);
    }
    int refreshPacked(const double *triangle, int begin, int end) {
        for (int b = begin; b < end; b += G) {
            auto a = R.data() + b * G;
            // Both lower-triangle solvers view this storage in column-major order.
            const double *values = triangle + b / G * triangleSize;
            for (int row = 0; row < G; ++row) {
                for (int col = row; col < G; ++col)
                    a[row * G + col] = .5 * h * *values++;
                a[row * G + row] += 1.;
            }
#if defined(_WIN32) || defined(ASTER_PORTABLE)
            using Block = Eigen::Matrix<double, G, G>;
            Eigen::Map<Block> matrix(a);
            Eigen::LLT<Block> factor(matrix);
            if (factor.info() != Eigen::Success)
                return 1;
            matrix = factor.solve(Block::Identity());
#else
            char tri = 'L';
            int size = G, info;
            dpotrf_(&tri, &size, a, &size, &info);
            if (info)
                return info;
            dpotri_(&tri, &size, a, &size, &info);
            if (info)
                return info;
#endif
            for (int i = 0; i < G; ++i)
                for (int j = 0; j < i; ++j)
                    a[i * G + j] = a[j * G + i];
        }
        for (int i = begin; i < end; ++i)
            for (int j = 0; j < G; ++j)
                delta[i * G + j] = float(R[i * G + j] - (i % G == j));
        return 0;
    }
};
static int music_block(Music *x, int count, double mass, const double *k, const double *P,
                       const double *W, const double *lift, double *acc) {
    int n = x->n;
    auto q = x->q.data(), v = x->v.data();
    for (int t = 0; t < count; ++t) {
        auto f = acc + t * n;
        for (int j = 0; j < x->heads; ++j) {
            const auto z = lift + (t * x->heads + j) * 2;
            auto &y = x->height[j], &s = x->speed[j];
            double support =
                contact(z[0] - y, z[1] - s, lifter_stiffness, lifter_viscosity).force.value;
            auto a = P + 2 * j * n, b = a + n;
            double y0 = dot(a, q, n), y1 = dot(b, q, n), v0 = dot(a, v, n), v1 = dot(b, v, n);
            auto w = W + 18 * j;
            double F0 = 0., F1 = 0., total = 0.;
            int patches = (x->heads == 3 && j == 0) ? 6 : 9;
            for (int m = 0; m < patches; ++m) {
                double r = w[m], u = w[9 + m];
                double force = contact(r * y0 + u * y1 - y, r * v0 + u * v1 - s,
                                       felt_stiffness / patches, felt_viscosity)
                                   .force.value;
                total += force;
                F0 += force * r;
                F1 += force * u;
            }
            if (total != 0.)
                for (int i = 0; i < n; ++i)
                    f[i] -= F0 * a[i] + F1 * b[i];
            s += (h / mass) * (support + total - mass * gravity - pivot_drag * s);
            y += h * s;
        }
        for (int b = 0; b < n; b += G) {
            double rhs[G], mid[G];
            for (int j = 0; j < G; ++j) {
                int i = b + j;
                rhs[j] = v[i] + .5 * h * (f[i] - k[i] * q[i]);
            }
            float reduced[G], term[G];
            for (int j = 0; j < G; ++j)
                reduced[j] = rhs[j];
#ifdef _WIN32
            applyLoss(x->delta.data() + b * G, reduced, term);
#else
            for (int j = 0; j < G; ++j) {
                auto row = x->delta.data() + (b + j) * G;
                float sum = 0.f;
#ifdef __clang__
#pragma clang loop vectorize(enable)
#endif
                for (int l = 0; l < G; ++l)
                    sum += row[l] * reduced[l];
                term[j] = sum;
            }
#endif
            for (int j = 0; j < G; ++j)
                mid[j] = rhs[j] + term[j];
            for (int j = 0; j < G; ++j) {
                int i = b + j;
                double dv = 2 * (mid[j] - v[i]);
                f[i] = dv / h;
                v[i] += dv;
                q[i] += h * v[i];
            }
        }
    }
    return 0;
}
