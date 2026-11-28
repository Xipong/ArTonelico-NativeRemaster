// Independent byte-level oracle around production cache functions.
// No third-party source copied; see docs/rendering/scene/vram-coherence.md for design provenance.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <vector>
#include "at1_hd_textures.hpp"
constexpr std::uint32_t kMemorySize = 4u << 20, kClutSlots = 2048;
std::uint8_t g_memory[kMemorySize];
std::vector<std::uint32_t> g_swizzle;
// The producer's source-identity gate is always on in PLAYER; allow the
// original disabled-identity control when exercising the extracted predicate.
bool g_source_identity = true;
// Fake only the external owners; keep the production certificate and its checks.
struct PaletteOwner {
    bool on = false;
    at1::hd::Consumer::PaletteObservation stamp{};
    bool enabled() const { return on; }
    auto palette_observation() const { return stamp; }
} g_hd, g_battle_probe;
std::uint32_t g_clut_slot = 0;
struct Batch {
    std::vector<int> prims;
    std::uint32_t fbp = 0, fbw = 1, fpsm = 0, zbp = 0, zpsm = 0;
    int minx = 0, miny = 0, maxx = 0, maxy = 0;
    bool zte = false, zwrite = false;
} g_batch;
bool clut_batch_reference() { return false; }
#include "vram_coherence.inc"
std::uint64_t checks = 0, changed_blocks = 0, uploads = 0, clut_cases = 0;
void require(bool value, const char* what) {
    ++checks;
    if (!value) throw std::runtime_error(what);
}
std::uint32_t random_word() {
    static std::uint32_t x = 0x1729babe;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x;
}
void reset() {
    g_id = {}; g_id.slot.resize(kClutSlots);
    everything_fresh(); g_current_clut = {}; g_batch = {};
    g_clut_slot = 0;
}
using Upload = std::array<std::uint32_t, 11>;
void apply_upload(const Upload& r, std::uint32_t seed) {
    for (std::uint32_t k = 0; k < r[7]; ++k) {
        const auto n = r[6] + k;
        // Match the host-to-local transfer cursor; wrapping occurs per pixel.
        write_pixel(r[2], r[0], r[1], (r[3] + n % r[5]) & 2047,
                    (r[4] + n / r[5]) & 2047, seed + k * 0x1020305u);
    }
    id_upload(r.data(), seed); ++uploads;
}
void upload_oracle() {
    std::vector<std::uint8_t> before(kMemorySize);
    std::array<std::uint64_t, 16384> ids;
    for (auto psm : {PSMCT32, PSMCT24, PSMCT16, PSMCT16S, PSMZ32, PSMZ24,
                     PSMZ16, PSMZ16S, PSMT8, PSMT4, PSMT8H, PSMT4HL, PSMT4HH}) {
        for (unsigned iteration = 0; iteration < 24; ++iteration) {
            // Unaligned base and last physical block expose 4-MiB/page wrap.
            const unsigned bp = iteration % 3 == 0 ? 16383 : iteration % 3 == 1 ? 31 : 0;
            const unsigned rrw = 1 + random_word() % 128, done = random_word() % (rrw * 2);
            Upload r{bp, 2, psm, iteration == 23 ? 2047u : random_word() % 80,
                     iteration == 22 ? 2047u : random_word() % 80, rrw, done, 1 + random_word() % 1024, 0, 0, bits_per_pixel(psm)};
            std::memcpy(before.data(), g_memory, kMemorySize);
            for (unsigned b = 0; b < ids.size(); ++b) { bool drawn = false; ids[b] = block_id(b, drawn); }
            apply_upload(r, random_word());
            for (unsigned b = 0; b < ids.size(); ++b) {
                bool drawn = false;
                const bool changed = std::memcmp(before.data() + b * 256, g_memory + b * 256, 256) != 0;
                require(!changed || block_id(b, drawn) != ids[b], "changed VRAM bytes retained stale block identity");
                if (changed) { ++changed_blocks; require(g_id.touched[b >> 5] != 0, "changed page not stamped"); }
            }
        }
    }
    // Full overwrite is content-identical; partial word writes retain history.
    for (auto psm : {PSMCT32, PSMCT24, PSMT8H, PSMT4HL, PSMT4HH}) {
        reset();
        Upload r{0, 1, psm, 0, 0, 8, 0, 64, 0, 0, bits_per_pixel(psm)};
        apply_upload(r, 97); bool drawn = false; const auto original = block_id(0, drawn);
        stamp_pages({0, 8192}, true); std::memset(g_memory, 0xa5, 8192);
        apply_upload(r, 97); const auto after = block_id(0, drawn);
        require((after == original) == (psm == PSMCT32), "partial write forgot preserved bits or full upload failed reuse");
    }
}
void clut_oracle() {
    for (auto psm : {PSMCT32, PSMCT16, PSMCT16S})
    for (unsigned csm : {0u, 1u}) for (unsigned eight : {0u, 1u})
    for (unsigned bp : {0u, 31u, 16383u}) for (unsigned csa : {0u, 15u, 31u}) {
        reset();
        std::array<std::uint32_t, 10> r{0, 1, bp, psm, csm, csa, eight, 2, 63, 1023};
        g_clut_slot = 1;
        // Every real source pixel, not only the CBP's nominal page.
        for (unsigned k = 0; k < (eight ? 256u : 16u); ++k) {
            unsigned x = k & 7u, y = k >> 3;
            if (csm) { x = r[8] * 16 + k; y = r[9]; }
            else if (eight) { const auto j = (k & ~24u) | ((k & 8) << 1) | ((k & 16) >> 1); x = j & 15; y = j >> 4; }
            remember_current_clut(r.data(), false);
            require(current_clut_reusable(r.data()), "identical CLUT rejected without writes");
            Upload u{bp, csm ? r[7] : 1, psm, x, y, 1, 0, 1, 0, 0, bits_per_pixel(psm)};
            const auto old = read_pixel(psm, bp, u[1], x, y);
            apply_upload(u, old ^ 0x5555);
            require(read_pixel(psm, bp, u[1], x, y) != old, "oracle source pixel did not change");
            require(!current_clut_reusable(r.data()), "stale palette accepted after source upload");
        }
        // Stamps, wrap and pending (not-yet-stamped) frame/depth writes.
        remember_current_clut(r.data(), false);
        for (unsigned i = 0; i < g_current_clut.count; ++i) {
            const auto page = g_current_clut.pages[i];
            remember_current_clut(r.data(), false);
            const auto previous_stamp = g_id.touched[page];
            stamp_pages({std::uint64_t(page) * 8192 + kMemorySize, std::uint64_t(page) * 8192 + kMemorySize + 1}, true);
            require(g_id.touched[page] > previous_stamp, "changed page not stamped");
            require(!current_clut_reusable(r.data()), "wrapped draw/copy invalidation ignored");
            remember_current_clut(r.data(), false);
            g_batch = {}; g_batch.prims.push_back(1); g_batch.fbp = page * 32;
            require(!current_clut_reusable(r.data()), "open framebuffer batch ignored");
            g_batch.fbp = ((page + 256) & 511) * 32; g_batch.zbp = page * 32; g_batch.zte = true;
            require(current_clut_reusable(r.data()), "read-only depth rejected a valid palette");
            g_batch.zwrite = true;
            require(!current_clut_reusable(r.data()), "open depth batch ignored");
            g_batch = {};
        }
        remember_current_clut(r.data(), false);
        bool unrelated = false;
        for (unsigned p = 0; p < 512 && !unrelated; ++p) {
            if (std::find(g_current_clut.pages.begin(), g_current_clut.pages.begin()+g_current_clut.count, p) != g_current_clut.pages.begin()+g_current_clut.count) continue;
            stamp_pages({p*8192ull, p*8192ull+1}, false);
            require(current_clut_reusable(r.data()), "unrelated page needlessly invalidated palette"); unrelated = true;
        }
        g_hd.on = true; require(!current_clut_reusable(r.data()), "unsupported VRAM owner accepted"); g_hd.on = false;
        g_source_identity = false; require(!current_clut_reusable(r.data()), "disabled source identities accepted certificate"); g_source_identity = true;
        everything_fresh(); require(!current_clut_reusable(r.data()), "savestate invalidation ignored");
        ++clut_cases;
    }
}
void clut_observation_oracle() {
    reset();
    g_hd.on = true;
    std::array<std::uint32_t, 10> r{0, 1, 128, PSMCT32, 1, 5, 1, 2, 2, 4};
    const auto load = [&](bool observe) {
        remember_current_clut(r.data(), observe);
        g_clut_slot = r[0] = r[1];
        r[1] = (g_clut_slot + 1) % kClutSlots;
    };
    load(false);
    require(!current_clut_source_unchanged(r.data()), "HD load without observation certified its source");

    // A CT24 upload to the last CSM2/T8 entry aliases the CT32 CLUT source
    // outside CBP's nominal page. The first entry and the old alpha stay intact.
    constexpr unsigned first = 32, last = first + 255, y = 4;
    write_pixel(PSMCT32, r[2], r[7], first, y, 0x80112233);
    write_pixel(PSMCT32, r[2], r[7], last, y, 0x80765432);
    g_hd.stamp = {1, 2, 3, true, false};
    g_battle_probe.stamp = {4, 5, 6, true, true};
    load(true);
    require(current_clut_source_unchanged(r.data()), "unchanged HD source rejected by observer");
    require(g_current_clut.hd == g_hd.stamp && g_current_clut.battle == g_battle_probe.stamp,
            "observer did not capture both mirror stamps");
    require(!current_clut_reusable(r.data()), "observation skipped a real HD palette load");
    g_hd.on = false;
    require(!current_clut_reusable(r.data()), "observation certificate promoted to legacy reuse");
    g_hd.on = true;

    apply_upload({r[2], r[7], PSMCT24, last, y, 1, 0, 1, 0, 0, 24}, 0x00e04020);
    require(read_pixel(PSMCT32, r[2], r[7], first, y) == 0x80112233 &&
            read_pixel(PSMCT32, r[2], r[7], last, y) == 0x80e04020,
            "CT24 alias did not change only the late palette pixel's RGB");
    require(!current_clut_source_unchanged(r.data()), "observer accepted stale palette after CT24 alias upload");
    g_hd = {}; g_battle_probe = {};
}
void palette_inheritance() {
    for (unsigned csm : {0u, 1u}) for (unsigned eight : {0u, 1u}) for (unsigned csa = 0; csa < 32; ++csa) {
        reset();
        for (unsigned g = 0; g < 32; ++g) g_id.slot[0][g] = 100 + g;
        const auto before = g_id.slot[0];
        std::uint32_t r[]{0, 1, 0, PSMCT32, csm, csa, eight, 1, 0, 0};
        id_clut(r);
        for (unsigned g = 0; g < 32; ++g) {
            const bool changed = csm ? ((g + 32 - csa) % 32 < (eight ? 16u : 1u)) : eight ? g < 16 : g == (csa & 15);
            require((g_id.slot[1][g] != before[g]) == changed, "CLUT inheritance or wrap mismatch");
        }
        require(g_id.slot[0] == before, "palette load mutated historical slot");
    }
}
int main() {
    try {
        build_tables(); swizzle_tables(g_swizzle); reset();
        upload_oracle(); clut_oracle(); palette_inheritance(); clut_observation_oracle();
        std::printf("{\"checks\":%llu,\"changed_blocks\":%llu,\"uploads\":%llu,\"clut_cases\":%llu}\n",
            (unsigned long long)checks, (unsigned long long)changed_blocks, (unsigned long long)uploads, (unsigned long long)clut_cases);
    } catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
}
