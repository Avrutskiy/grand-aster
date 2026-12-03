#pragma once
#include <Eigen/Cholesky>
#include <unsupported/Eigen/FFT>
#include <complex>
#include <immintrin.h>
#include <numbers>
#include <vector>

// The Windows backend uses the same row-major tensors as Accelerate.
template <class T> using Rows = Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;
enum Layout { CblasRowMajor, CblasNoTrans, CblasTrans };

template <class T>
void multiply(Layout, Layout, Layout trans, int m, int n, int k, T alpha, const T *a, int,
              const T *b, int, T, T *out, int) {
    Eigen::Map<const Rows<T>> left(a, m, k);
    Eigen::Map<Rows<T>> result(out, m, n);
    if (trans == CblasTrans)
        result.noalias() = alpha * left * Eigen::Map<const Rows<T>>(b, n, k).transpose();
    else
        result.noalias() = alpha * left * Eigen::Map<const Rows<T>>(b, k, n);
}
constexpr auto cblas_sgemm = &multiply<float>;
constexpr auto cblas_dgemm = &multiply<double>;

struct SplitFFT {
    Eigen::FFT<float> fft;
    std::vector<std::complex<float>> in, out;
    explicit SplitFFT(int n) : in(n), out(n) {
        fft.SetFlag(Eigen::FFT<float>::Unscaled);
        fft.fwd(out.data(), in.data(), n);
        fft.inv(out.data(), in.data(), n);
    }
    void run(float *re, float *im, bool inverse) {
        int n = int(in.size());
        for (int i = 0; i < n; ++i)
            in[i] = {re[i], im[i]};
        if (inverse)
            fft.inv(out.data(), in.data(), n);
        else
            fft.fwd(out.data(), in.data(), n);
        for (int i = 0; i < n; ++i) {
            re[i] = out[i].real();
            im[i] = out[i].imag();
        }
    }
};

// The correction transform is real and half zero-padded. Pack even and
// odd input samples into one complex transform of half the length.
struct RealFFT {
    Eigen::FFT<float> fft;
    std::vector<std::complex<float>> bins;
    const int length;
    std::vector<float> re, im, cosine, sine;
    std::vector<int> reversed;

    explicit RealFFT(int n)
        : bins(n / 2 + 1), length(n / 2), re(length), im(length), cosine(n), sine(n),
          reversed(length / 2) {
        const auto angle = -std::numbers::pi / length;
        for (int j = 0; j < length; ++j) {
            cosine[length + j] = float(std::cos(angle * j));
            sine[length + j] = float(std::sin(angle * j));
        }
        for (int half = 1; half < length; half *= 2)
            for (int j = 0; j < half; ++j) {
                cosine[half + j] = cosine[length + j * (length / half)];
                sine[half + j] = sine[length + j * (length / half)];
            }
        for (int j = 1, bit = 0; j < length / 2; ++j) {
            int place = length / 2;
            while (bit & place) {
                bit ^= place;
                place >>= 1;
            }
            bit ^= place;
            reversed[j] = bit;
        }
        fft.SetFlag(Eigen::FFT<float>::Unscaled);
        fft.SetFlag(Eigen::FFT<float>::HalfSpectrum);
        std::vector<float> warm(n);
        fft.inv(warm.data(), bins.data(), n);
    }

    void forward(const float *time, float *spectrum) {
        // The first butterfly duplicates its nonzero input because the
        // second half of the packed input is zero.
        for (int t = 0; t < length / 2; ++t) {
            const int j = reversed[t];
            re[j] = re[j + 1] = time[2 * t];
            im[j] = im[j + 1] = time[2 * t + 1];
        }
        for (int half : {2, 4})
            for (int start = 0; start < length; start += 2 * half)
                for (int j = 0; j < half; ++j) {
                    const int a = start + j, b = a + half;
                    const float wr = cosine[half + j], wi = sine[half + j];
                    const float r = re[b] * wr - im[b] * wi;
                    const float i = im[b] * wr + re[b] * wi;
                    re[b] = re[a] - r;
                    im[b] = im[a] - i;
                    re[a] += r;
                    im[a] += i;
                }
        for (int half = 8; half < length; half *= 2)
            for (int start = 0; start < length; start += 2 * half)
                for (int j = 0; j < half; j += 8) {
                    const int a = start + j, b = a + half;
                    const auto ar = _mm256_loadu_ps(re.data() + a), ai = _mm256_loadu_ps(im.data() + a);
                    const auto br = _mm256_loadu_ps(re.data() + b), bi = _mm256_loadu_ps(im.data() + b);
                    const auto wr = _mm256_loadu_ps(cosine.data() + half + j);
                    const auto wi = _mm256_loadu_ps(sine.data() + half + j);
                    const auto r = _mm256_fmsub_ps(br, wr, _mm256_mul_ps(bi, wi));
                    const auto i = _mm256_fmadd_ps(bi, wr, _mm256_mul_ps(br, wi));
                    _mm256_storeu_ps(re.data() + a, _mm256_add_ps(ar, r));
                    _mm256_storeu_ps(re.data() + b, _mm256_sub_ps(ar, r));
                    _mm256_storeu_ps(im.data() + a, _mm256_add_ps(ai, i));
                    _mm256_storeu_ps(im.data() + b, _mm256_sub_ps(ai, i));
                }
        auto *imag = spectrum + length + 1;
        spectrum[0] = re[0] + im[0];
        spectrum[length] = re[0] - im[0];
        imag[0] = imag[length] = 0.f;
        for (int j = 1; j < length; ++j) {
            const int k = length - j;
            const float dr = re[j] - re[k], di = im[j] + im[k];
            const float wr = cosine[length + j], wi = sine[length + j];
            spectrum[j] = .5f * (re[j] + re[k] + dr * wi + di * wr);
            imag[j] = .5f * (im[j] - im[k] - dr * wr + di * wi);
        }
    }

    void inverse(const float *spectrum, float *time) {
        const auto count = bins.size();
        for (size_t i = 0; i < count; ++i)
            bins[i] = {spectrum[i], spectrum[i + count]};
        fft.inv(time, bins.data(), 2 * length);
    }
};
