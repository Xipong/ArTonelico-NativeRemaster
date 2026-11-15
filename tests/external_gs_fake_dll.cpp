// Fake v4 DLL for exercising the production Windows loader/transport, not PCSX2 graphics.
#include "pcsx2gs_api.h"
#include <cassert>
#include <cstdint>
#include <cstring>
static unsigned gifs = 0, reads = 0, fields = 0, softs = 0, resets = 0, loads = 0, resizes = 0;
static int Open(const Pcsx2GsOpenParams *p) {
    assert(p->hwnd && p->width == 1920 && p->height == 1080 && p->scale == 4);
    assert(p->stretch == 0 && p->vsync == 0 && p->resources && p->cache);
    assert(std::strstr(p->options, "particle_edges_profile=off"));
    assert(std::strstr(p->options, "texture_precache=0") && std::strstr(p->options, "texture_prefetch=0"));
    assert(std::strstr(p->options, "texture_dir="));
    assert(std::strstr(p->options, "widescreen=0") || std::strstr(p->options, "widescreen=1"));
    return 1;
}
static void Close() { assert(gifs == 3 && reads == 2 && fields == 1 && softs == 2 && resets == 2 && loads == 1 && resizes == 1); }
static void Vsync(const Pcsx2GsPrivRegs *p) { assert(p->regset1[14] == 0x1234 && p->siglblid == 0x9876); ++fields; }
static void Reset() { ++resets; }
static void Fifo(std::uint8_t *p, std::uint32_t n) {
    assert(!(reinterpret_cast<std::uintptr_t>(p) & 15));
    ++reads; for (unsigned i = 0; i < n * 16; ++i) p[i] = std::uint8_t(reads + i);
}
static void Resize(std::uint32_t w, std::uint32_t h) { assert(w == 3840 && h == 2160); ++resizes; }
static void Scale(float) { assert(false); } // a window resize must not change internal scale
static void Load(const std::uint8_t *p, std::uint32_t n) {
    assert(n == 4u << 20); for (unsigned i = 0; i < n; ++i) assert(p[i] == 0); ++loads;
}
extern "C" __declspec(dllexport) void pcsx2gs_gif_path(std::uint32_t path, const std::uint8_t *p, std::uint32_t n) {
    assert(path == (gifs == 1 ? 1 : 2) && n == 1);
    assert(!(reinterpret_cast<std::uintptr_t>(p) & 15));
    assert(p[0] == 0xAB && p[15] == 0xAB); ++gifs;
}
#ifndef OMIT_SOFT_RESET
extern "C" __declspec(dllexport) void pcsx2gs_gif_soft_reset(std::uint32_t mask) { assert(mask == 1 || mask == 7); ++softs; }
#endif
extern "C" __declspec(dllexport) const Pcsx2GsApi *pcsx2gs_get_api(std::uint32_t version) {
    static Pcsx2GsApi a{};
    a.version = 4; a.open = Open; a.close = Close; a.vsync = Vsync; a.reset = Reset;
    a.read_fifo = Fifo; a.resize = Resize; a.set_scale = Scale; a.load_vram = Load;
#ifdef BAD_VERSION
    a.version = 3;
#endif
    return version == 4 ? &a : nullptr;
}
