#pragma once
#include <Eigen/Cholesky>
#include <unsupported/Eigen/FFT>
#include <algorithm>
#include <complex>
#include <vector>

enum Layout { CblasRowMajor, CblasNoTrans, CblasTrans };

// The renderer stores every product operand in row-major order. Its GEMM
// calls overwrite the output and only the right operand may be transposed.
template <class T>
void multiply(Layout, Layout, Layout trans, int m, int n, int k, T alpha, const T *a, int lda,
              const T *b, int ldb, T, T *out, int ldc) {
    using Rows = Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;
    using Stride = Eigen::OuterStride<>;
    Eigen::Map<const Rows, 0, Stride> left(a, m, k, Stride(lda));
    Eigen::Map<Rows, 0, Stride> result(out, m, n, Stride(ldc));
    if (trans == CblasTrans) {
        Eigen::Map<const Rows, 0, Stride> right(b, n, k, Stride(ldb));
        result.noalias() = alpha * left * right.transpose();
    } else {
        Eigen::Map<const Rows, 0, Stride> right(b, k, n, Stride(ldb));
        result.noalias() = alpha * left * right;
    }
}
constexpr auto cblas_sgemm = &multiply<float>;
constexpr auto cblas_dgemm = &multiply<double>;

class RealFFT {
    Eigen::FFT<float> fft;
    std::vector<float> padded;
    std::vector<std::complex<float>> bins;

  public:
    explicit RealFFT(int n) : padded(n), bins(n / 2 + 1) {
        fft.SetFlag(Eigen::FFT<float>::HalfSpectrum);
        fft.SetFlag(Eigen::FFT<float>::Unscaled);
        // Build both transforms before the audio pipeline starts.
        fft.fwd(bins.data(), padded.data(), n);
        fft.inv(padded.data(), bins.data(), n);
    }

    void forward(const float *time, float *spectrum) {
        std::copy_n(time, padded.size() / 2, padded.data());
        fft.fwd(bins.data(), padded.data(), padded.size());
        for (size_t j = 0; j < bins.size(); ++j) {
            spectrum[j] = bins[j].real();
            spectrum[j + bins.size()] = bins[j].imag();
        }
    }

    void inverse(const float *spectrum, float *time) {
        for (size_t j = 0; j < bins.size(); ++j)
            bins[j] = {spectrum[j], spectrum[j + bins.size()]};
        fft.inv(time, bins.data(), padded.size());
    }
};
