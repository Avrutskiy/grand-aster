// Streaming equivalents of the archived 3-stage force converter and stereo FIRs.
#include <Accelerate/Accelerate.h>
#include <algorithm>
#include <vector>
#include <cstdint>
using Index = int64_t;
constexpr int B = 128, F = 2 * B, NF = B + 1;

// Output phase is tied to absolute sample time. Each sum runs from oldest
// input to newest, including the float32 intermediate rounding in the archive.
template <int U, int D, class T, class X>
void sample(Index t, int ports, Index lo, const X *x, T *y, const T *taps) {
    constexpr int half = 10 * std::max(U, D);
    std::fill_n(y, ports, 0);
    if (t < 0)
        return;
    Index pos = t * D + half;
    for (Index j = std::max<Index>(0, (pos - 2 * half + U - 1) / U); j <= pos / U; ++j) {
        T a = taps[pos - j * U];
        for (int p = 0; p < ports; ++p)
            y[p] += a * T(x[(j - lo) * ports + p]);
    }
}
// Raw window starts 128 frames before start. First window has a zero prefix.
// Negative-time intermediate samples are zero, matching finite resample_poly.
static void convert_block(Index start, int ports, const float *raw, const float *h1,
                          const float *h2, const double *h3, float *tmp, double *y) {
    Index b0 = std::max<Index>(0, (start * 343 - 3430) / 180);
    Index b1 = ((start + B - 1) * 343 + 3430) / 180;
    Index a0 = std::max<Index>(0, (b0 - 20) / 2), a1 = (b1 + 20) / 2;
    float *a = tmp;
    float *b = tmp + 256 * ports;
    for (Index t = a0; t <= a1; ++t)
        sample<343, 360>(t, ports, start - B, raw, a + (t - a0) * ports, h1);
    for (Index t = b0; t <= b1; ++t)
        sample<2, 1>(t, ports, a0, a, b + (t - b0) * ports, h2);
    for (Index t = start; t < start + B; ++t)
        sample<180, 343>(t, ports, b0, b, y + (t - start) * ports, h3);
}
