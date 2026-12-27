// Compare the 472 forces before any receiver processing. Use the same
// executable source with the old and new Rust static libraries.
#include "instrument.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace poly;
extern "C" {
void *wire_create(const uint32_t *, size_t, size_t, bool);
int wire_block(void *, const Cmd *, size_t, size_t, float *);
void wire_drop(void *);
}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "Usage: wire-forces workers fresh-output.f32\n");
        return 2;
    }
    std::array<uint32_t, 472> ids{};
    if (!std::ifstream("assets/ids.bin", std::ios::binary)
             .read(reinterpret_cast<char *>(ids.data()), sizeof ids))
        throw std::runtime_error("port IDs");
    std::unique_ptr<void, decltype(&wire_drop)> session(
        wire_create(ids.data(), ids.size(), std::stoi(argv[1]), false), wire_drop);
    if (!session)
        throw std::runtime_error("wire_create");
    std::unique_ptr<FILE, decltype(&std::fclose)> output(std::fopen(argv[2], "wbx"), std::fclose);
    if (!output)
        throw std::runtime_error("choose a fresh output");
    std::vector<float> v(frames * ids.size());
    std::vector<Cmd> cmd;
    for (unsigned b = 0; b < 280; b++) {
        cmd.clear();
        // Sweep every key in two orders, with varying velocities and offsets.
        // Include releases under sustain, pedal lift and a mid-block panic.
        if (b == 0 || b == 120)
            cmd.push_back({0, 0, 1.});
        if (b == 96 || b == 226)
            cmd.push_back({2, 0, 0.});
        if (b == 114 || b == 235)
            cmd.push_back({5, 120, 0.});
        if (b < 88)
            cmd.push_back({(b * 29) % frames, 128 + 21 + (37 * b) % 88, double(1 + ((b * 79) % 127))});
        if (b >= 88 && b < 96)
            for (unsigned i = 0; i < 11; ++i)
                cmd.push_back({11 * i, 21 + (b - 88) * 11 + i, 0.});
        if (b >= 121 && b < 209)
            cmd.push_back({(b * 23) % frames, 128 + 21 + b - 121, double(127 - ((b * 3) % 126))});
        if (b == 223)
            cmd.push_back({11, 123, 0.});
        if (wire_block(session.get(), cmd.data(), cmd.size(), frames, v.data()))
            throw std::runtime_error("wire_block");
        for (float x : v)
            if (!std::isfinite(x))
                throw std::runtime_error("nonfinite force");
        if (std::fwrite(v.data(), sizeof(float), v.size(), output.get()) != v.size())
            throw std::runtime_error("write error");
    }
    if (std::fclose(output.release()))
        throw std::runtime_error("close error");
}
