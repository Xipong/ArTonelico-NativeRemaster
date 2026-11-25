// Authoring-only witness: original TIM2 indices/CLUT -> production native key.
// Includes the existing CPU CAPI harness; never linked into the game.
#define main upload_fixture_main
#include "gpu_upload_batch_cpu.cpp"
#undef main
#include "at1_hd_textures.hpp"
#include <fstream>
#include <iostream>
int main(int argc, char **argv) {
    using namespace fake;
    using namespace ps2::gs::gpu;
    try {
        check(argc == 4 || (argc == 5 && std::string(argv[4]) == "--locale"),
              "TIM2, target PSM (hex), texture directory [--locale] required");
        const bool locale = argc == 5;
        std::ifstream f(argv[1], std::ios::binary);
        std::vector<std::uint8_t> b((std::istreambuf_iterator<char>(f)), {});
        auto u16 = [&](unsigned o) { check(o+2 <= b.size(), "source bounds"); return unsigned(b[o]) | (unsigned(b[o+1]) << 8); };
        auto u32 = [&](unsigned o) { check(o+4 <= b.size(), "source bounds"); return unsigned(b[o]) | (unsigned(b[o+1]) << 8) | (unsigned(b[o+2]) << 16) | (unsigned(b[o+3]) << 24); };
        check(b.size() >= 64 && u32(0) == 0x324d4954 && b[5] == 0 && u16(6) == 1, "single TIM2 required");
        const unsigned hs=u16(28), cs=u32(20), ims=u32(24), w=u16(36), h=u16(38);
        const bool eight=b[35] == 5;
        const unsigned original_psm=eight ? PSMT8 : PSMT4, colors=eight ? 256u : 16u;
        check(b[33] == 1 && b[34] == 3 && (b[35] == 4 || eight) && cs == colors*4 && u16(30) == colors,
              "one explicit compound RGBA32 CLUT / PSMT4 or PSMT8 required");
        check(hs >= 48 && 16u+hs+ims+cs == b.size() && ims == w*h/(eight ? 1u : 2u), "exact TIM2 extents");
        std::uint64_t tex0=std::uint64_t(u32(40)) | (std::uint64_t(u32(44)) << 32);
        check(((tex0 >> 20) & 63) == original_psm && ((tex0 >> 26) & 15) <= 10 && ((tex0 >> 30) & 15) <= 10 &&
              (1u << ((tex0 >> 26) & 15)) == w && (1u << ((tex0 >> 30) & 15)) == h, "original TEX0 dimensions/PSM");
        check(((tex0 >> 51) & 63) == 0 && ((tex0 >> 56) & 31) == 0, "source CPSM/CSM/CSA must be zero");
        std::size_t end=0;
        const unsigned psm=std::stoul(argv[2], &end, 16);
        check(end == std::string(argv[2]).size() && (eight ? (psm == PSMT8 || psm == PSMT8H) :
              (psm == PSMT4 || psm == PSMT4HL || psm == PSMT4HH)), "target must preserve source indexed family");
        // Only AFTER validating the original header, change the storage format.
        // Feed identical packed source indices to the native writer, not a hash
        // alias or a renamed key suffix. A zero header TBW leaves placement
        // to the loader, just like TBP/CBP. Give our private full-level upload
        // a pitch that covers all columns; use it on both write and read.
        const unsigned bp=256, cbp=4096;
        const unsigned header_bw=(tex0 >> 14) & 63;
        const unsigned bw=header_bw ? header_bw : (w+63)/64;
        tex0=(tex0 & ~((1ull << 26)-1) & ~(16383ull << 37)) | bp |
             (std::uint64_t(bw) << 14) | (std::uint64_t(psm) << 20) | (std::uint64_t(cbp) << 37);
        fake::init();
        g_hd.configure("", argv[3]);
        std::vector<std::uint8_t> raw(b.begin()+16+hs, b.begin()+16+hs+ims);
        std::vector<std::uint8_t> pal(b.begin()+16+hs+ims, b.end());
        feed(state(psm, bp, bw, 0, 0, w, h), raw, true);
        feed(state(PSMCT32, cbp, 1, 0, 0, eight ? 16 : 8, eight ? 16 : 2), pal, true);
        load_clut(tex0, 0); finish();
        at1::hd::Request req; req.tex0=tex0; req.texa=0x8000000080ull; req.clamp=0; req.slot=g_clut_slot;
        std::string key; auto im=g_hd.lookup(req, &key);
        check(!key.empty(), "actual native source key is empty");
        std::cout << "SOURCE_UPLOAD_KEY " << key << " indexed_match=" << bool(im) << " source=" << w << 'x' << h << '\n';
        if (locale) {
            check(bool(im) && im->width == w*4 && im->height == h*4, "locale DDS missing or dimensions wrong");
            unsigned amin=255, amax=0;
            for (unsigned y=0; y<im->height; ++y) for (unsigned x=0; x<im->width; ++x) {
                const auto a=at1::hd::decode_texel(*im, x, y) >> 24;
                amin=std::min(amin, a); amax=std::max(amax, a);
            }
            check(amax <= 128, "DDS exceeds raw GS opacity");
            std::cout << "LOCALE_NO_HD_READBACK PASS alpha=" << amin << ',' << amax << '\n';
        }
        std::cout << "draw_state=NOT_OBSERVED clamp=full-level fixture-only real_gpu=NOT_RUN\n";
        return 0;
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
