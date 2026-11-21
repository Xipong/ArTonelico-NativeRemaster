// Full production palette intake, command queue and WGSL on an offscreen GPU.
// The palette oracle uses logical upload pixels, independent of slot allocation.
#include "gs/gpu/gpu.cpp"
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
using U = std::uint32_t;
void check(bool value, const char *why) { if (!value) throw std::runtime_error(why); }

struct Case { const char *name; U psm, cpsm, csm, csa; };
constexpr Case cases[] = {
    {"direct-CT16", PSMCT16, PSMCT32, 0, 3},
    {"T8H", PSMT8H, PSMCT32, 0, 0},
    {"T4HL-CT16", PSMT4HL, PSMCT16, 0, 5},
    {"T4HH-CT16S", PSMT4HH, PSMCT16S, 0, 7},
    {"CSM2-wrap-T8H", PSMT8H, PSMCT16S, 1, 31},
    {"CSM2-wrap-T4HH", PSMT4HH, PSMCT32, 1, 31},
};
constexpr U cbp = 0x3000, cou = 2, cov = 4, requests = 1025;
constexpr std::uint64_t texclut = 1u | (cou << 6) | (cov << 12);

bool eight(const Case &c) { return c.psm == PSMT8 || c.psm == PSMT8H; }
U source_pixel(const Case &c, U index, U revision) {
    return c.cpsm == PSMCT32 ? 0x80000000u | ((index * 193u + revision * 257u) & 0xffffffu)
                            : 0x8000u | ((index * 19u + revision * 37u) & 0x7fffu);
}
void upload_source(const Case &c, U revision) {
    const U entries = eight(c) ? 256 : 16;
    const U width = c.csm ? entries : eight(c) ? 16 : 8, height = entries / width;
    const U bytes = c.cpsm == PSMCT32 ? 4 : 2;
    std::vector<std::uint8_t> pixels(entries * bytes);
    for (U i = 0; i < entries; ++i) {
        const auto value = source_pixel(c, i, revision);
        for (U b = 0; b < bytes; ++b) pixels[i * bytes + b] = std::uint8_t(value >> (8 * b));
    }
    State s{};
    s.bitbltbuf = std::uint64_t(cbp) << 32 | 1ull << 48 | std::uint64_t(c.cpsm) << 56;
    s.trxpos = c.csm ? std::uint64_t(cou * 16) << 32 | std::uint64_t(cov) << 48 : 0;
    s.trxreg = width | std::uint64_t(height) << 32;
    image_begin(s); image_data(pixels.data(), pixels.size());
}
void apply_oracle(const Case &c, U revision, std::vector<U> &palette) {
    const U count = eight(c) ? 256 : 16;
    const U start = c.csm ? (c.csa * 16) & 511 : eight(c) ? 0 : (c.csa & 15) * 16;
    for (U k = 0; k < count; ++k) {
        const U source = !c.csm && eight(c) ? (k & ~24u) | ((k & 8u) << 1) | ((k & 16u) >> 1) : k;
        palette[(start + k) & 511] = source_pixel(c, source, revision);
    }
}
std::uint64_t tex0(const Case &c) {
    return std::uint64_t(c.psm) << 20 | std::uint64_t(cbp) << 37 | std::uint64_t(c.cpsm) << 51 |
           std::uint64_t(c.csm) << 55 | std::uint64_t(c.csa) << 56;
}
void finish() { flush_all(); submit(); post::drain(); wgpuDevicePoll(g_device, true, nullptr); }
void verify(const Case &c, const std::vector<U> &expected, unsigned checkpoint) {
    std::vector<U> vram, palette; U scale{};
    read_state(vram, scale, palette);
    check(scale == 1 && palette.size() == 512, "unexpected offscreen palette extent");
    for (U i = 0; i < 512; ++i) if (palette[i] != expected[i]) {
        std::cerr << c.name << " checkpoint=" << checkpoint << " entry=" << i
                  << " expected=" << expected[i] << " actual=" << palette[i] << '\n';
        throw std::runtime_error("raw palette or inherited tail changed");
    }
}

int run() {
    build_tables();
    check(init(Mode::primary), "offscreen production renderer initialization");
    check(g_hd.locale_only_palette_tracking(), "fixture requires a locale-only texture directory");
    const bool control = observe_locale_clut();
    g_battle_probe.enable_original_tracking(true);
    auto info = WGPU_ADAPTER_INFO_INIT;
    wgpuAdapterGetInfo(g_adapter, &info);
    check(info.backendType == WGPUBackendType_Vulkan, "Vulkan is required for this check");
    std::cout << "adapter=" << std::string(info.device.data, info.device.length) << '\n';
    wgpuAdapterInfoFreeMembers(info);
    // Exercise real driver work before the timed cases in BOTH processes.
    // Alternating CSA prevents reuse without a benchmark-only runtime knob.
    std::vector<U> warm_memory(kMemorySize / 4), warm_palette(512);
    write_state(warm_memory, 1, warm_palette);
    upload_source(cases[0], 1); finish();
    for (U i = 0; i < 32; ++i) {
        auto warm = cases[0]; warm.csa = i & 1;
        load_clut(tex0(warm), texclut); flush_all();
    }
    finish();
    for (const auto &c : cases) {
        std::vector<U> memory(kMemorySize / 4), expected(512);
        for (U i = 0; i < 512; ++i) expected[i] = 0x90f00000u + i;
        write_state(memory, 1, expected);
        upload_source(c, 1); finish();
        const auto before = g_clut_requests, reused = g_clut_reused, submits = g_submits;
        const auto started = std::chrono::steady_clock::now();
        for (U i = 0; i < requests; ++i) {
            texflush(); // texture cache invalidation does not modify raw CLUT entries
            load_clut(tex0(c), texclut);
            flush_all(); // exercise the observed singleton-command shape
        }
        finish();
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        const auto hits = g_clut_reused - reused;
        const auto submitted = g_submits - submits;
        check(g_clut_requests - before == requests, "lost a logical palette request");
        check(hits == (control ? 0u : requests - 1), "unexpected repeated-palette admission");
        check(submitted == (control ? 3u : 1u), "unexpected physical submission count");
        apply_oracle(c, 1, expected); verify(c, expected, 1);

        // Real IMAGE writes invalidate the certificate. Same descriptor must
        // load new bytes, then the next request can keep that exact palette.
        upload_source(c, 2);
        const auto changed_hits = g_clut_reused;
        load_clut(tex0(c), texclut);
        check(g_clut_reused == changed_hits, "changed palette source was reused");
        texflush(); load_clut(tex0(c), texclut); finish();
        apply_oracle(c, 2, expected); verify(c, expected, 2);
        std::cout << "RESULT {\"case\":\"" << c.name << "\",\"control\":" << (control ? "true" : "false")
                  << ",\"requests\":" << requests << ",\"physical_loads\":" << requests - hits
                  << ",\"submits\":" << submitted << ",\"load_submit_wait_ms\":" << elapsed
                  << ",\"checked_entries\":1024}\n";
    }
    std::cout << "PASS production CLUT reuse: six formats, TEXFLUSH, IMAGE edits and all inherited entries\n";
    return 0;
}
} // namespace
} // namespace ps2::gs::gpu

int main() try { return ps2::gs::gpu::run(); }
catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
