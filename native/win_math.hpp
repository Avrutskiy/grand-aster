#pragma once
#include <Eigen/Cholesky>
#include <unsupported/Eigen/FFT>
#include <complex>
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
