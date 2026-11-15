// Measures the production CPU HD shadow, not a hand-copied invalidation loop.
// Synthetic pack intake only; no game, GPU, or supplied pack is modified.
#include "at1_hd_textures.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    const auto root = std::filesystem::absolute(argv[1]);
    std::filesystem::create_directories(root);
    std::ofstream(root/"1-2-00000893.dds", std::ios::binary).put('\0');
    const auto iterations = std::strtoul(argv[2], nullptr, 10);
    if (!iterations || iterations > 100000) return 2;
    at1::hd::Consumer c([](auto, auto bp, auto bw, auto x, auto y) {
        return at1::hd::Location{(bp*64 + y*bw*64 + x) & (at1::hd::Consumer::memory_words-1), 0, 0xffffffffu};
    });
    std::vector<std::uint8_t> bytes(64*4, 0x7b);
    const std::uint32_t outside[11] = {12288, 1, 0, 0, 0, 64, 0, 64, 0, 0, 32};
    const std::uint32_t inside[11] = {256, 1, 0, 0, 0, 64, 0, 64, 0, 0, 32};
    for (unsigned scenario=0; scenario<4; ++scenario) {
        std::array<double, 3> samples{};
        for (auto &sample : samples) {
            c.configure(root.string());
            if (scenario == 1) c.upload(outside, bytes);
            const auto start = std::chrono::steady_clock::now();
            for (unsigned long i=0; i<iterations; ++i) {
                if (scenario == 2) c.upload(inside, bytes);
                if (scenario == 3) c.invalidate((1u<<22)-4096, (1u<<22)+4096);
                else c.invalidate(0, 2u<<20);
            }
            sample = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count();
        }
        std::sort(samples.begin(), samples.end());
        std::printf("{\"scenario\":\"%s\",\"iterations\":%lu,\"median_ms\":%.6f,\"samples_ms\":[%.6f,%.6f,%.6f]}\n",
                    std::array{"already_unknown_surface", "known_texture_outside_surface", "upload_then_surface_write", "wrapped_unknown_range"}[scenario],
                    iterations, samples[1], samples[0], samples[1], samples[2]);
    }
}
