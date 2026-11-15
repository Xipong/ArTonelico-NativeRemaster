// Production image producer -> emit_pre -> submit -> CPU-interpreted WebGPU.
// The runner adds only an increment at uploads_overlap's entry; no GPU opens.
#define main upload_fixture_main
#include "gpu_upload_batch_cpu.cpp"
#undef main
#include <chrono>

namespace pipeline_test {
using namespace fake;

// Independent pre-existing dispatch-admission contract, not the broad-phase.
bool overlap(const PreOp &a, const PreOp &b) {
    if (!a.rect_unaliased || !b.rect_unaliased) return true;
    if (a.image && a.image == b.image) return false;
    if (!(a.range.lo < b.range.hi && b.range.lo < a.range.hi)) return false;
    if (a.rec[0] != b.rec[0] || a.rec[1] != b.rec[1] || a.rec[2] != b.rec[2]) return true;
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}
std::vector<std::size_t> partition(const std::vector<PreOp> &ops) {
    std::vector<std::size_t> result;
    for (std::size_t i = 0; i < ops.size();) {
        std::size_t j = i + 1;
        for (; j < ops.size() && ops[j].clut == ops[i].clut; ++j) {
            bool conflict = false;
            if (!ops[i].clut)
                for (std::size_t k = i; k < j && !conflict; ++k) conflict = overlap(ops[k], ops[j]);
            if (conflict) break;
        }
        result.push_back(j - i);
        i = j;
    }
    return result;
}
void verify_emit() {
    check(g_batch.prims.empty() && g_commands.empty(), "fixture leaked an open draw/command");
    const auto expected = partition(g_pre);
    const auto original = g_pre;
    emit_pre();
    check(g_pre.empty() && g_commands.size() == expected.size(), "upload dispatch partition changed");
    std::size_t consumed = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto &cmd = g_commands[i];
        const auto &prm = g_param_records[cmd.param];
        check(cmd.pipeline == (original[consumed].clut ? kLoadClut : kUpload) && prm[1] == expected[i],
              "CLUT/upload order or upload dispatch membership changed");
        std::uint32_t total = 0;
        for (std::size_t k = 0; k < expected[i]; ++k) {
            const auto &op = original[consumed + k];
            const auto *record = g_arena.data() + prm[0] + k * 12;
            check(std::memcmp(record, op.rec, 11 * sizeof(std::uint32_t)) == 0,
                  "upload/CLUT packed record changed");
            check(record[11] == (op.clut ? op.rec[11] : total), "upload prefix offset changed");
            if (!op.clut) total += op.rec[7];
        }
        consumed += expected[i];
    }
    submit(); post::drain();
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
    verify_emit();
    check(snapshot() == expected, "production grouped upload bytes differ from ordered GS software oracle");
    // Empty/repeated flush and a new group must not retain occupancy state.
    verify_emit();
    feed(state(PSMCT32, 0, 1, 0, 0, 1, 1), bytes(4, seed));
    verify_emit();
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
        verify_emit();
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
    verify_emit();
    check(snapshot() == wanted, "homogeneous-run proof crossed a base/format/pitch alias");
}
void chunks_and_clut() {
    auto s = state(PSMCT24, 128, 1, 0, 0, 17, 3);
    const auto data = bytes(17 * 3 * 3, 95);
    reference(s, data); const auto expected = snapshot();
    std::memset(ps2::gs::memory(), 0, kMemorySize);
    image_begin(s);
    image_data(data.data(), 4); flush_image();
    image_data(data.data() + 4, 9); flush_image();
    image_data(data.data() + 13, data.size() - 13); flush_image();
    check(!g_pre.empty(), "partial IMAGE produced no upload");
    verify_emit();
    check(snapshot() == expected, "same-IMAGE chunks/24-bit carry changed");
    // Existing real CLUT historical-slot/local-copy/readback and alias consumers.
    ordering(); hazards();
}
void witness(bool baseline) {
    constexpr unsigned n = 1120;
    for (unsigned i = 0; i < n; ++i)
        feed(state(PSMCT32, 0, 10, (i % 40) * 16, (i / 40) * 16, 16, 16), bytes(1024, i + 1));
    check(g_pre.size() == n, "witness did not reach the actual 1120-record production planner");
    // Setup/allocation outside the measured loop. The real planner still packs
    // its records/params; no private helper or model replaces it.
    const auto ops = g_pre;
    emit_pre(); // warm allocation
    g_commands.clear(); g_param_records.clear(); g_arena.clear();
    gpu_pipeline_overlap_checks = gpu_pipeline_coverage_words = gpu_pipeline_coverage_clears = 0;
    constexpr unsigned reps = 24;
    const auto started = std::chrono::steady_clock::now();
    for (unsigned r = 0; r < reps; ++r) {
        g_pre = ops;
        emit_pre();
        check(g_commands.size() == 1 && g_param_records[g_commands[0].param][1] == n,
              "witness changed dispatch membership");
        g_commands.clear(); g_param_records.clear(); g_arena.clear();
    }
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count();
    const auto comparisons = gpu_pipeline_overlap_checks;
    const auto old_checks = std::uint64_t(n) * (n - 1) / 2 * reps;
    std::printf("{\"records\":%u,\"repeats\":%u,\"overlap_checks\":%llu,\"coverage_words\":%llu,\"coverage_clear_words\":%llu,\"cpu_planner_wall_ns\":%lld,\"baseline\":%s}\n",
                n, reps, static_cast<unsigned long long>(comparisons),
                static_cast<unsigned long long>(gpu_pipeline_coverage_words),
                static_cast<unsigned long long>(gpu_pipeline_coverage_clears * 256),
                static_cast<long long>(ns), baseline ? "true" : "false");
    check(baseline ? comparisons == old_checks : comparisons < std::uint64_t(n) * 16 * reps,
          "quadratic upload overlap work remains or baseline control is invalid");
    check(baseline ? gpu_pipeline_coverage_words == 0 : gpu_pipeline_coverage_words <= std::uint64_t(n) * 2 * reps,
          "the broad-phase merely moved quadratic work into cell scans");
}
}

int main(int argc, char **argv) {
    try {
        fake::check(argc == 2, "expected case"); fake::init();
        const std::string which(argv[1]);
        if (which == "producer") {
            for (unsigned seed : {1u, 0x12345678u, 0xFACEu}) pipeline_test::producer(seed);
            pipeline_test::grid_edges();
            pipeline_test::identity_rejection();
        }
        else if (which == "ordering") pipeline_test::chunks_and_clut();
        else if (which == "witness") pipeline_test::witness(std::getenv("AT1_PIPELINE_BASELINE") != nullptr);
        else fake::forbidden();
        fake::post::drain();
        std::printf("GPU pipeline coverage CPU: PASS (%s; mode=%d; checks=%d)\n", argv[1], fake::post::mode(), fake::checks);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "GPU pipeline coverage CPU: FAIL: %s\n", e.what());
        return 1;
    }
}
