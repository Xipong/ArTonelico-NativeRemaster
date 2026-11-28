// Production IMAGE -> upload commands -> CPU-interpreted WebGPU.
// Compare final VRAM with ordered source writes, not an expected batch shape.
#define main upload_fixture_main
#include "../../gpu_upload_batch_cpu.cpp"
#undef main

namespace pipeline_test {
using namespace fake;

void flush_uploads() {
    emit_pre();
    submit();
    post::drain();
}
void producer(unsigned seed) {
    std::vector<State> states;
    std::vector<std::vector<std::uint8_t>> payloads;
    auto add = [&](State s, std::uint32_t n) {
        states.push_back(s); payloads.push_back(bytes(n, ++seed));
    };
    // Same-cell near misses must retain the exact fallback, true overlaps split.
    for (unsigned y = 0; y < 2; ++y) for (unsigned x = 0; x < 32; ++x)
        add(state(PSMCT32, 0, 1, x, y * 2, 1, 1), 4);
    add(state(PSMCT32, 0, 1, 31, 0, 1, 1), 4);
    // Both 64-bit mask halves, grid edge 2047, tall/wide and >64 cells.
    add(state(PSMCT32, 0, 32, 1008, 8, 32, 3), 32 * 3 * 4);
    add(state(PSMCT32, 0, 32, 2047, 4, 1, 1), 4);
    add(state(PSMCT32, 0, 32, 0, 48, 2048, 1), 2048 * 4);
    add(state(PSMT4, 0, 32, 2047, 2047, 1, 1), 1);
    // Heterogeneous layouts must not use coordinate disjointness as physical proof.
    add(state(PSMCT32, 0, 1, 0, 32, 8, 8), 256);
    add(state(PSMCT24, 32, 1, 0, 0, 8, 8), 192);
    add(state(PSMZ16S, 0, 1, 16, 16, 4, 4), 32);
    // Wrapped/pitch-aliased IMAGE cases exercise their real eager emit boundary
    // separately in chunks_and_clut -> hazards, not this one-group observer.
    for (unsigned i = 0; i < 180; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const auto psm = std::array{PSMCT32, PSMCT24, PSMCT16, PSMCT16S, PSMT8, PSMT4, PSMT8H, PSMT4HL, PSMT4HH, PSMZ32}[seed % 10];
        const unsigned x = (seed >> 8) % 120, y = (seed >> 16) % 72;
        const unsigned w = 1 + (seed >> 24) % 8, h = 1 + (seed >> 28) % 4;
        add(state(psm, (i % 3) * 32, 4, x, y, w, h), (w * h * ps2::gs::gpu::bits_per_pixel(psm) + 7) / 8);
    }
    std::memset(ps2::gs::memory(), 0, kMemorySize);
    for (std::size_t i = 0; i < states.size(); ++i) reference(states[i], payloads[i]);
    const auto expected = snapshot();
    std::memset(ps2::gs::memory(), 0, kMemorySize);
    for (std::size_t i = 0; i < states.size(); ++i) feed(states[i], payloads[i]);
    flush_uploads();
    check(snapshot() == expected, "production grouped upload bytes differ from ordered GS software oracle");
    // Empty/repeated flush and a new group must not retain occupancy state.
    flush_uploads();
    const auto single = state(PSMCT32, 0, 1, 0, 0, 1, 1);
    const auto payload = bytes(4, seed);
    reference(single, payload);
    const auto next = snapshot();
    std::memcpy(ps2::gs::memory(), expected.data(), expected.size() * sizeof(expected[0]));
    feed(single, payload);
    flush_uploads();
    check(snapshot() == next, "the new upload group inherited stale occupancy or data");
}
void grid_edges() {
    for (auto psm : {PSMCT32, PSMT4}) {
        std::vector<State> states;
        std::vector<std::vector<std::uint8_t>> data;
        auto add = [&](unsigned x, unsigned y, unsigned w, unsigned h) {
            states.push_back(state(psm, 0, 32, x, y, w, h));
            data.push_back(bytes((w * h * ps2::gs::gpu::bits_per_pixel(psm) + 7) / 8, unsigned(data.size()) + 19));
        };
        for (unsigned i = 0; i < 40; ++i) add(i * 16, 0, 16, 1);
        add(1008, 8, 32, 3); // cross cells 63/64, BOTH mask words must be marked
        add(1024, 9, 1, 1); // real overlap in the right half: must split
        for (unsigned i = 0; i < 40; ++i) add(i * 16, 32, 16, 1);
        add(2047, 48, 1, 1); add(0, 64, 2048, 1); // bit 63 and full-width masks
        add(0, 64, 1, 1); // overlap of full-width record, first mask word
        for (unsigned i = 0; i < 40; ++i) add(i * 16, 96, 16, 1);
        if (psm == PSMT4) { add(2047, 2047, 1, 1); add(2047, 2047, 1, 1); }
        std::memset(ps2::gs::memory(), 0, kMemorySize);
        for (std::size_t i = 0; i < states.size(); ++i) reference(states[i], data[i]);
        const auto wanted = snapshot();
        std::memset(ps2::gs::memory(), 0, kMemorySize);
        for (std::size_t i = 0; i < states.size(); ++i) feed(states[i], data[i]);
        flush_uploads();
        check(snapshot() == wanted, "coverage grid boundary changed ordered GS words");
    }
}
void identity_rejection() {
    // Activate broad-phase first, then use far-apart coordinates whose different
    // base pointers alias physical VRAM. Coordinate occupancy is not ownership.
    std::vector<State> states;
    std::vector<std::vector<std::uint8_t>> data;
    for (unsigned i = 0; i < 40; ++i) {
        states.push_back(state(PSMCT32, 4096, 32, i * 16, 0, 16, 1));
        data.push_back(bytes(64, i + 7));
    }
    states.push_back(state(PSMCT24, 0, 32, 0, 128, 16, 1)); data.push_back(bytes(48, 97));
    states.push_back(state(PSMCT32, 0, 16, 0, 256, 16, 1)); data.push_back(bytes(64, 98));
    std::memset(ps2::gs::memory(), 0, kMemorySize);
    for (std::size_t i = 0; i < states.size(); ++i) reference(states[i], data[i]);
    const auto wanted = snapshot();
    std::memset(ps2::gs::memory(), 0, kMemorySize);
    for (std::size_t i = 0; i < states.size(); ++i) feed(states[i], data[i]);
    flush_uploads();
    check(snapshot() == wanted, "homogeneous-run proof crossed a base/format/pitch alias");
}
}

int main(int argc, char **argv) {
    try {
        fake::check(argc == 2, "expected upload order");
        fake::reverse_upload_records = std::string_view(argv[1]) == "reverse";
        fake::init();
        for (unsigned seed : {1u, 0x12345678u, 0xFACEu}) pipeline_test::producer(seed);
        pipeline_test::grid_edges();
        pipeline_test::identity_rejection();
        fake::post::drain();
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "GPU pipeline coverage CPU: FAIL: %s\n", e.what());
        return 1;
    }
}
