#pragma once

// Include after mechanics.hpp. The arithmetic was checked on Apple Silicon.
// Scratch belongs to the mechanics worker and is allocated once, at load.
struct Clearance {
    static constexpr int modes = 1408, frames = 128;
#if defined(__APPLE__) && defined(__aarch64__) && defined(__clang__) && defined(__FAST_MATH__) && !defined(ASTER_PORTABLE)
    static constexpr int size = modes;
#else
    static constexpr int size = 0;
#endif
    Vec q = Vec(size), v = Vec(size), out = Vec(size * frames);
};

namespace {
// Walk one loss matrix through the entire interval while its 16 KiB stay hot.
// Keep the binary32 row reduction and the binary64 state update from music_block.
inline void clearGroup(int count, const double *__restrict k, const float *__restrict loss,
                       double *__restrict q, double *__restrict v, const double *__restrict drive,
                       double *__restrict out, double *__restrict peak) {
    for (int t = 0; t < count; ++t) {
        const auto f = drive + t * Clearance::modes;
        auto a = out + t * Clearance::modes;
        double rhs[G];
        float reduced[G], term[G];
        for (int j = 0; j < G; ++j) {
            peak[j] = std::max(peak[j], std::abs(q[j]));
            rhs[j] = v[j] + .5 * h * (f[j] - k[j] * q[j]);
            reduced[j] = float(rhs[j]);
        }
        for (int j = 0; j < G; ++j) {
            const auto row = loss + j * G;
            float sum = 0.f;
#ifdef __clang__
#pragma clang loop vectorize(enable)
#endif
            for (int l = 0; l < G; ++l)
                sum += row[l] * reduced[l];
            term[j] = sum;
        }
        for (int j = 0; j < G; ++j) {
            const double mid = rhs[j] + term[j];
            const double dv = 2 * (mid - v[j]);
            a[j] = dv / h;
            v[j] += dv;
            q[j] += h * v[j];
        }
    }
}

bool clearBlock(Music *x, int count, double mass, const double *k, const double *P,
                const double *W, const double *lift, double *acc, Clearance &temp) {
    constexpr int n = Clearance::modes;
    if (!Clearance::size || x->heads != 1 || x->n != n || count < 8 || count > Clearance::frames)
        return false;
    // Predict head motion without felt contact. The height screen only decides
    // whether the trial is worthwhile. The test below proves no patch touches.
    double y = x->height[0], s = x->speed[0], minimum = y;
    for (int t = 0; t < count; ++t) {
        if (y < .0005)
            return false;
        minimum = std::min(minimum, y);
        const double support = contact(lift[2 * t] - y, lift[2 * t + 1] - s,
                                       lifter_stiffness, lifter_viscosity).force.value;
        // Keep the release's support-minus-weight step before applying drag.
        // With total force zero, fast-math otherwise reassociates the sum.
        double net;
        {
#ifdef __clang__
#pragma clang fp reassociate(off)
#endif
            net = support - mass * gravity - pivot_drag * s;
        }
        s += (h / mass) * net;
        y += h * s;
    }
    // Bound each patch by the sum of absolute contributions from every mode
    // at its largest pre-update displacement. Abort as soon as the partial
    // bound fails. The original state and input are still available to replay.
    double upper = 0.;
    for (int b = 0; b < n; b += G) {
        double peak[G]{};
        auto q = temp.q.data() + b, v = temp.v.data() + b;
        std::copy_n(x->q.data() + b, G, q);
        std::copy_n(x->v.data() + b, G, v);
        clearGroup(count, k + b, x->delta.data() + b * G, q, v, acc + b,
                   temp.out.data() + b, peak);
        for (int j = 0; j < G; ++j) {
            const int i = b + j;
            double weight = 0.;
            for (int m = 0; m < 9; ++m)
                weight = std::max(weight, std::abs(W[m] * P[i]) + std::abs(W[9 + m] * P[n + i]));
            upper += weight * peak[j];
        }
        if (!(minimum > 1e-12 + (1. + 1e-9) * upper))
            return false;
    }
    x->q.swap(temp.q);
    x->v.swap(temp.v);
    x->height[0] = y;
    x->speed[0] = s;
    std::copy_n(temp.out.data(), n * count, acc);
    return true;
}
} // namespace
