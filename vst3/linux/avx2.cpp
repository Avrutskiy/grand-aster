#include "dispatch.hpp"
#include "worker.hpp"
#include <immintrin.h>
#include <openssl/sha.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstring>
#include <exception>
#include <fstream>
#include <mutex>
#include <numbers>
#include <semaphore>
#include <stdexcept>
#include <thread>
#include <vector>

// The portable TU instantiates Eigen with a different vector width and
// alignment. Prevent the linker from merging their inline implementations.
#define Eigen AsterEigenAVX2
#include <Eigen/Cholesky>
#include <unsupported/Eigen/FFT>

// Keep all private types (including the FFT and mechanics) local to this
// backend. Load the standard headers above, outside the backend namespace.
namespace aster_x86 {
using AlignedFloats = std::vector<float, Eigen::aligned_allocator<float>>;
#include "x86/native/engine.cpp"
}
