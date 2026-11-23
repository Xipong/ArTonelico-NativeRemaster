// Offscreen producer -> original flush -> decoded memory -> raster witness.
#include "gs/gpu/gpu.cpp"
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
using U = std::uint32_t;
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }

void verify_decode_batch(std::string_view variant) {
    build_tables();
    // Use the production replay resource flags for CopySrc on g_decoded;
    // no replay or substitute draw/compute pipeline is run.
    g_replay_verify = true;
    require(init(Mode::primary) && g_scale == 1, "offscreen Vulkan init");
    // Exercise the granted-size guard without requiring a different adapter.
    // The first texture fills this grid, the later requests can still batch.
    if (variant == "--limited") g_video_limits.maxComputeWorkgroupsPerDimension = 2048;
    constexpr U fbp = 0, fbw = 10, big = 0x2000, palette0 = 0x3800, palette1 = 0x3900;
    struct Texture { U bp, bw, psm, tw, th, rgb, cbp = 0; };
    std::vector<Texture> textures = {{big, 8, PSMCT32, 9, 8, 0}, {0x3000, 1, PSMCT24, 3, 3, 0x243856},
        {0x3100, 1, PSMT8H, 0, 0, 0x506070, palette0}, {0x3100, 1, PSMT8H, 4, 3, 0xabcd12, palette1}};
    for (U i = 4; i < 18; ++i) textures.push_back({0x3200 + i, 1, PSMCT32, 0, 0, 0x903550 + i});
    const auto texel = [&](U j, U x, U y) {
        return j == 0 ? 0x80a40000u | (y << 8u) | (x & 255u) :
               j == 1 ? (x || y ? 0x40000000u | textures[j].rgb : 0u) : 0x80000000u | textures[j].rgb;
    };
    std::vector<U> input(kMemorySize / 4, 0x40102030u), seed(512, 0x456789abu);
    for (U j = 0; j < textures.size(); ++j) {
        const auto &t = textures[j];
        for (U y = 0; y < (1u << t.th); ++y) for (U x = 0; x < (1u << t.tw); ++x) {
            const U value = t.cbp ? 0x22000000u : j == 1 ? (texel(j, x, y) & 0xffffffu) | 0x95000000u : texel(j, x, y);
            input[address32(t.bp, t.bw, x, y) / 4] = value;
        }
        if (t.cbp) {
            // A uniform palette makes the value independent of CSM1's index permutation.
            for (U y = 0; y < 16; ++y) for (U x = 0; x < 16; ++x)
                input[address32(t.cbp, 1, x, y) / 4] = texel(j, 0, 0);
        }
    }
    write_state(input, 1, seed);
    auto expected = input;
    State s{};
    s.prmodecont = s.colclamp = 1;
    s.prim = 0x116;
    s.texa = 0x40 | (1u << 15); // TA0 = 64, transparent black with AEM
    auto &c = s.ctx[0];
    c.frame = (fbp / 32u) | (std::uint64_t(fbw) << 16);
    c.scissor = (639ull << 16) | (447ull << 48);
    c.zbuf = 1ull << 32;
    const auto draw_texture = [&](U j, U repeats) {
        const auto &t = textures[j];
        c.tex0 = t.bp | (std::uint64_t(t.bw) << 14) | (std::uint64_t(t.psm) << 20) |
            (std::uint64_t(t.tw) << 26) | (std::uint64_t(t.th) << 30) | (1ull << 34) | (1ull << 35) |
            (std::uint64_t(t.cbp) << 37);
        if (t.cbp) load_clut(c.tex0, 0);
        const U x = j ? 4 * j : 0, y = j ? 100u : 0u, w = j ? 2u : 128u, h = j ? 2u : 64u;
        const U u = (1u << t.tw) - 1, v = (1u << t.th) - 1;
        Vertex verts[2]{};
        verts[0].x = x * 16; verts[0].y = y * 16;
        verts[1].x = (x + w) * 16; verts[1].y = (y + h) * 16;
        for (auto &p : verts) { p.u = u * 16; p.v = v * 16; p.r = p.g = p.b = p.a = 128; }
        ++g_setup_generation;
        for (U i = 0; i < repeats; ++i) draw(s, verts, 2);
        for (U iy = y; iy < y + h; ++iy) for (U ix = x; ix < x + w; ++ix)
            expected[address32(fbp, fbw, ix, iy) / 4] = texel(j, u, v);
    };
    const auto decodes = g_dispatches[kDecode], rasters = g_dispatches[kRaster];
    for (U j = 0; j < 17; ++j) draw_texture(j, 4);
    require(g_batch.prims.size() == 68 * kPrimWords, "CLUT/texture requests did not stay in the same original flush");
    flush_all();
    require(g_decodes.size() == 17, "not all mixed requests planned");
    std::vector<Decode> outputs = g_decodes;
    draw_texture(17, 66);
    flush_all();
    require(g_decodes.size() == 1, "second flush did not plan singleton");
    outputs.push_back(g_decodes.front());
    U launched = 0, required = 0;
    for (const auto &cmd : g_commands)
        if (cmd.pipeline == kDecode) launched += cmd.x * cmd.y;
    for (const auto &d : outputs) required += (d.words + 63) / 64;
    require(launched == required, "extra or missing decode workgroups");
    submit();
    post::drain();
    auto physical = g_dispatches[kDecode] - decodes;
    require(physical == (variant == "--scalar" ? 18u : variant == "--limited" ? 4u : 3u), "actual decode dispatch count");
    require(g_dispatches[kRaster] - rasters == 2, "original raster boundaries changed");
    for (U j = 0; j < textures.size(); ++j) {
        const auto &t = textures[j];
        const auto &d = outputs[j];
        std::vector<U> out(d.words);
        require(d.words == (1u << (t.tw + t.th)), "decode extent changed");
        require(read_back(g_decoded, 4ull * d.words, out.data(), 4ull * d.offset), "decoded data readback");
        for (U i = 0; i < d.words; ++i)
            require(out[i] == texel(j, i & ((1u << t.tw) - 1), i >> t.tw), "decoded word differs from source / CLUT oracle");
    }
    std::vector<U> frame, palette;
    U scale{};
    read_state(frame, scale, palette);
    require(scale == 1 && frame == expected, "full canonical raster result differs from independent pixel oracle");
    require(palette[0] == texel(3, 0, 0) && palette.back() == seed.back(), "latest or inherited CLUT changed");
    std::cout << "PASS decode requests=18 physical=" << physical << " groups=" << launched
              << " rasters=2 " << variant << " decoded words, full VRAM, CLUT pixels\n";
}
}
}

int main(int argc, char **argv) {
    try { ps2::gs::gpu::verify_decode_batch(argc > 1 ? argv[1] : "default"); }
    catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
