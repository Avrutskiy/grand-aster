// From the repository root on Apple Silicon:
// clang++ -O3 -mcpu=apple-m1 -ffast-math -std=c++23 -Wno-deprecated-declarations tests/clearance.cpp -framework Accelerate -o build/check-clearance
// ./build/check-clearance
#include "../native/mechanics.hpp"
#include "../native/clearance.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>

Vec load(const char *path, int size) {
    std::ifstream f(path, std::ios::binary);
    Vec a(size);
    if (!f.read(reinterpret_cast<char *>(a.data()), size * sizeof(double)))
        throw std::runtime_error(path);
    return a;
}

void compare(const char *what, const double *x, const double *y, int n) {
    for (int i = 0; i < n; ++i) {
        if (std::memcmp(x + i, y + i, sizeof(double))) {
            std::fprintf(stderr, "%s[%d]: %a vs %a\n", what, i, x[i], y[i]);
            throw std::runtime_error("Mechanical state or output differed");
        }
    }
}

// Keep these externally visible so Clang treats mass as a runtime parameter
// just as it does when the pipeline reads the loaded model configuration.
[[gnu::noinline]] void original(Music *x, int count, double mass, const double *k, const double *P,
                                const double *W, const double *lift, double *acc) {
    music_block(x, count, mass, k, P, W, lift, acc);
}

[[gnu::noinline]] bool trial(Music *x, int count, double mass, const double *k, const double *P,
                             const double *W, const double *lift, double *acc, Clearance &temp) {
    return clearBlock(x, count, mass, k, P, W, lift, acc, temp);
}
int main() {
    constexpr int n = Clearance::modes;
    auto k = load("assets/k.bin", n), P = load("assets/patterns.bin", 2 * n);
    auto W = load("assets/weights.bin", 18), rest = load("assets/rest.bin", n * G);
    Clearance temp;
    Vec triangle(n / G * triangleSize);
    packLossTriangle(rest.data(), triangle.data(), n / G);
    Music a(1, n);
    if (a.refreshPacked(triangle.data(), 0, n))
        throw std::runtime_error("Loss inversion failed");
    std::mt19937 rng(995);
    auto r = [&] { return double(int32_t(rng())) / 2147483648.; };
    constexpr double mass = .002943;
    int hits = 0, misses = 0;
    for (auto scene : {"supported", "rising", "free", "low", "contact", "falling"}) {
        const std::string name(scene);
        for (int count : {7, 8, 19, 32, 63, 97, 128}) {
            for (int i = 0; i < n; i++) {
                a.q[i] = r() * 1.e-10;
                a.v[i] = r() * 1.e-6;
            }
            a.height[0] = name == "low" ? .0001 : .0015;
            a.speed[0] = r() * .001;
            // Force a failed displacement bound even though the head starts high.
            if (name == "contact")
                std::copy_n(P.data(), n, a.q.data());
            if (name == "falling")
                a.speed[0] = -.5;
            Music b = a;
            Vec lift(2 * count), acc(n * count);
            for (auto &z : acc)
                z = r() * .15;
            for (int i = 0; i < count; i++) {
                if (name == "supported")
                    lift[2 * i] = .0015 + std::sqrt(mass * gravity / lifter_stiffness);
                if (name == "rising")
                    lift[2 * i] = .00175 + .00001 * r();
                lift[2 * i + 1] = r() * .02;
            }
            Vec out = acc;
            const bool ok = trial(&b, count, mass, k.data(), P.data(), W.data(), lift.data(),
                                  out.data(), temp);
            const bool expected = Clearance::size && count >= 8 && name != "low" &&
                                  name != "contact" && !(name == "falling" && count >= 97);
            if (ok != expected) {
                std::fprintf(stderr, "Unexpected decision for %s at %d frames\n", scene, count);
                return 1;
            }
            // On failure every input byte must still match the untouched copy.
            if (ok) {
                original(&a, count, mass, k.data(), P.data(), W.data(), lift.data(), acc.data());
                ++hits;
            } else {
                ++misses;
            }
            compare("acc", acc.data(), out.data(), n * count);
            compare("q", a.q.data(), b.q.data(), n);
            compare("v", a.v.data(), b.v.data(), n);
            compare("height", a.height, b.height, 3);
            compare("speed", a.speed, b.speed, 3);
        }
    }
    std::printf("%d accepted, %d rejected, no differing bits\n", hits, misses);
}
