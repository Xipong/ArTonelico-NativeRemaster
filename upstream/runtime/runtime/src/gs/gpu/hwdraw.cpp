// Native PC scene rendering, ordered with canonical GPU graphics commands.
#include "hwdraw.hpp"
#ifdef AT1_NATIVE_MODEL_SHADOW
#include "model_picture_evidence.hpp"
#endif
#include "scene_bank_copy.hpp"
#include "scene_feedback_apron.hpp"
#include "at1_native_ui_bridge.hpp"
#include "at1_ui_layout_data.hpp"
#include "at1_window_ui.hpp"
#include "sprite_texture_bounds.hpp"

#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "../gs.hpp"
#include "at1_scene_geometry_cut.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_scene_visibility.hpp"
#ifdef AT1_SCENE_GEOMETRY_DIAG
#include "../scene_geometry_diag.hpp"
#endif

#include <webgpu/wgpu.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#if defined(__AVX2__)
#include <immintrin.h>
#endif
#include <set>
#include <vector>

extern const char kHwShader[];

#include <algorithm>
#include <array>
#include <bitset>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <string>

#include <unordered_map>
#if defined(__APPLE__)
#include <mach/mach.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace ps2::gs::gpu::hw {

std::uint64_t g_memlog_every = std::strtoull(os::env("PS2_GPU_MEMLOG").c_str(), nullptr, 10);
bool g_memlog = g_memlog_every > 0;
namespace memlog {

struct Tally {
    std::uint64_t made = 0, freed = 0, made_bytes = 0, freed_bytes = 0;
};
struct State {
    std::mutex m;  // pipelines are made on a worker thread
    Tally tex, buf, grp, rpipe, enc, rp, cp;
    std::atomic<std::uint64_t> submits{0}, done{0};  // queue submits, and how many of them the card has finished (an OnSubmittedWorkDone callback per submit)
    std::uint64_t upload_bytes = 0;                  // bytes the card path wrote with wgpuQueueWriteBuffer (vertices, setups, parameters) since the last line
    std::uint64_t max_inflight = 0;                  // the most submits waiting for the card at the end of any submit since the last line
    std::uint64_t sub_passes = 0, max_passes = 0;    // the card path's render and compute passes in this submit, and the most in any one submit since the last line
    std::uint64_t sub_upload = 0, max_upload = 0;    // the same for the bytes uploaded
    std::unordered_map<const void *, std::uint64_t> size;  // bytes of every live texture and buffer made through the wrappers
} S;

std::uint64_t texel_bytes(WGPUTextureFormat f) {
    switch (f) {
        case WGPUTextureFormat_R8Unorm: case WGPUTextureFormat_R8Uint: return 1;
        case WGPUTextureFormat_RG8Unorm: case WGPUTextureFormat_R16Uint: case WGPUTextureFormat_R16Float: case WGPUTextureFormat_Depth16Unorm: return 2;
        case WGPUTextureFormat_RGBA16Float: case WGPUTextureFormat_RG32Float: case WGPUTextureFormat_RG32Uint: return 8;
        case WGPUTextureFormat_RGBA32Float: case WGPUTextureFormat_RGBA32Uint: return 16;
        default: return 4;
    }
}

inline void note(Tally &t, const void *obj, std::uint64_t bytes) {
    std::lock_guard<std::mutex> lock(S.m);
    ++t.made, t.made_bytes += bytes;
    if (bytes) S.size[obj] = bytes;
}
inline void drop(Tally &t, const void *obj) {
    std::lock_guard<std::mutex> lock(S.m);
    ++t.freed;
    if (const auto it = S.size.find(obj); it != S.size.end()) t.freed_bytes += it->second, S.size.erase(it);
}

inline WGPUTexture new_texture(WGPUDevice d, const WGPUTextureDescriptor *td) {
    WGPUTexture t = wgpuDeviceCreateTexture(d, td);
    if (g_memlog && t) note(S.tex, t, static_cast<std::uint64_t>(td->size.width) * td->size.height * td->size.depthOrArrayLayers * td->mipLevelCount * texel_bytes(td->format));
    return t;
}
inline void del_texture(WGPUTexture t) {
    if (g_memlog && t) drop(S.tex, t);
    wgpuTextureRelease(t);
}
inline WGPUBuffer new_buffer(WGPUDevice d, const WGPUBufferDescriptor *bd) {
    WGPUBuffer b = wgpuDeviceCreateBuffer(d, bd);
    if (g_memlog && b) note(S.buf, b, bd->size);
    return b;
}
inline void del_buffer(WGPUBuffer b) {
    if (g_memlog && b) drop(S.buf, b);
    wgpuBufferRelease(b);
}
inline WGPUBindGroup new_group(WGPUDevice d, const WGPUBindGroupDescriptor *gd) {
    WGPUBindGroup g = wgpuDeviceCreateBindGroup(d, gd);
    if (g_memlog && g) note(S.grp, g, 0);
    return g;
}
inline void del_group(WGPUBindGroup g) {
    if (g_memlog && g) drop(S.grp, g);
    wgpuBindGroupRelease(g);
}
inline WGPURenderPipeline new_rpipe(WGPUDevice d, const WGPURenderPipelineDescriptor *pd) {
    WGPURenderPipeline p = wgpuDeviceCreateRenderPipeline(d, pd);
    if (g_memlog && p) note(S.rpipe, p, 0);
    return p;
}
inline void del_rpipe(WGPURenderPipeline p) {
    if (g_memlog && p) drop(S.rpipe, p);
    wgpuRenderPipelineRelease(p);
}
inline WGPUCommandEncoder new_encoder(WGPUDevice d, const WGPUCommandEncoderDescriptor *ed) {
    if (g_memlog) note(S.enc, nullptr, 0);
    return wgpuDeviceCreateCommandEncoder(d, ed);
}
inline WGPURenderPassEncoder begin_render(WGPUCommandEncoder e, const WGPURenderPassDescriptor *rd) {
    if (g_memlog) note(S.rp, nullptr, 0), ++S.sub_passes;
    return wgpuCommandEncoderBeginRenderPass(e, rd);
}
inline WGPUComputePassEncoder begin_compute(WGPUCommandEncoder e, const WGPUComputePassDescriptor *cd) {
    if (g_memlog) note(S.cp, nullptr, 0), ++S.sub_passes;
    return wgpuCommandEncoderBeginComputePass(e, cd);
}

// The process's resident memory in MB (the title bar's number, host/window.cpp resident_mb) and the memory it has committed (Windows: the private bytes, Linux: VmData).
#ifdef _WIN32
struct WinCounters {  // PROCESS_MEMORY_COUNTERS of psapi.h, through kernel32's K32GetProcessMemoryInfo so that nothing else has to be linked
    unsigned long cb, faults;
    std::size_t peak, working, qpp, qp, qnpp, qnp, pagefile, pagefile_peak;
};
bool win_counters(WinCounters &c) {
    using Fn = int(__stdcall *)(void *, void *, unsigned long);
    static const Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo")));
    c = WinCounters{};
    c.cb = sizeof c;
    return fn && fn(GetCurrentProcess(), &c, sizeof c);
}
#endif
double resident_mb() {
#if defined(_WIN32)
    WinCounters c;
    return win_counters(c) ? static_cast<double>(c.working) / (1024.0 * 1024.0) : 0.0;
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &n) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

// Linux only (zeros elsewhere): where the resident memory sits. anon = memory the process and the driver allocated, file = mapped files (the program, libraries), shmem = shared mappings.
struct Split {
    double anon = 0, file = 0, shmem = 0, commit = 0;
    long threads = 0;
};
Split split_mb() {
    Split r;
#if defined(__linux__)
    if (std::FILE *f = std::fopen("/proc/self/status", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            long kb = 0;
            if (std::sscanf(line, "RssAnon: %ld kB", &kb) == 1) r.anon = static_cast<double>(kb) / 1024.0;
            else if (std::sscanf(line, "RssFile: %ld kB", &kb) == 1) r.file = static_cast<double>(kb) / 1024.0;
            else if (std::sscanf(line, "RssShmem: %ld kB", &kb) == 1) r.shmem = static_cast<double>(kb) / 1024.0;
            else if (std::sscanf(line, "VmData: %ld kB", &kb) == 1) r.commit = static_cast<double>(kb) / 1024.0;
            else if (std::sscanf(line, "Threads: %ld", &kb) == 1) r.threads = kb;
        }
        std::fclose(f);
    }
#elif defined(_WIN32)
    if (WinCounters c; win_counters(c)) r.commit = static_cast<double>(c.pagefile) / (1024.0 * 1024.0);
#endif
    return r;
}

}  // namespace memlog

namespace {
constexpr std::uint32_t kPrimWords = 28, kSetupWords = 40, kHwSetup = 48;
// setup[41]: this is an owned RGBA image, not a direct CLUT read (128u).
constexpr std::uint32_t kOwnedImageLattice = 2048u;
bool g_dual = false;
constexpr float g_round = 0.496f;

float f(std::uint32_t u) {
    float v;
    std::memcpy(&v, &u, 4);
    return v;
}

void pages_of(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1, std::bitset<512> &out) {
    std::uint32_t pw = 64, ph = 32;
    switch (psm) {
    case 0x02: case 0x0A: case 0x32: case 0x3A: pw = 64, ph = 64; break;
    case 0x13: pw = 128, ph = 64; break;
    case 0x14: pw = 128, ph = 128; break;
    default: break;
    }
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    for (int py = std::max(y0, 0) / static_cast<int>(ph); py <= std::max(y1, 0) / static_cast<int>(ph); ++py)
        for (int px = std::max(x0, 0) / static_cast<int>(pw); px <= std::max(x1, 0) / static_cast<int>(pw); ++px)
            out.set(((static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(px) + static_cast<std::uint64_t>(py) * per_row) * 8192) >> 13) & 511u);
}

WGPUStringView sv(const char *s) { return WGPUStringView{s, WGPU_STRLEN}; }

struct Vtx {
    float x, y, z, r, g, b, a, s, t, q, fog;
    std::uint32_t si;
};
static_assert(sizeof(Vtx) == 48);

// How one setup (one state of the chip's registers) is drawn by the card.
enum Factor { kZero, kOne, kSrcA, kInvSrcA, kConst, kInvConst };
struct Look {
    bool ok = false, skip = false, two_pass = false, alpha_out = false, zwrite = false, alpha_two = false;
    const char *why = "";
    std::uint32_t src = kOne, dst = kZero, op = 0;  // blend: factors and operation (0 add, 1 subtract, 2 reverse subtract)
    bool blend = false;
    std::uint32_t premul = 0;  // 1 the shader outputs floor(Cs * C) itself and the card only adds it, 2 the same with the next integer up (the subtract form)
    bool fix = false;          // the chip's factor C is FIX (setup word 9) and not the shape's alpha
    std::uint32_t ztest = 0;  // 0 always, 1 greater or equal, 2 greater
    std::uint32_t mask = 15;  // colour write mask: 1 red, 2 green, 4 blue, 8 alpha
    float constant = 0;
    bool scene_rgba8 = false;
    bool gs_source_over = false;
    bool exact_material = false; // ordered destination read; independent of texture source
    bool storage_depth = false;
    bool sloped_depth = false;
    unsigned pabe_pass = 0; // 1: blended alpha-bit7, 2: unblended complement; exact scene only
    bool operator==(const Look &o) const {
        return ok == o.ok && skip == o.skip && two_pass == o.two_pass && alpha_out == o.alpha_out && alpha_two == o.alpha_two && zwrite == o.zwrite && src == o.src && dst == o.dst && op == o.op && blend == o.blend && premul == o.premul && fix == o.fix && ztest == o.ztest && mask == o.mask && constant == o.constant && scene_rgba8 == o.scene_rgba8 && pabe_pass == o.pabe_pass && gs_source_over == o.gs_source_over && exact_material == o.exact_material && storage_depth == o.storage_depth && sloped_depth == o.sloped_depth;
    }
};

// The chip's blend equation is ((A - B) * C >> 7) + D with A, B, D one of Cs (shape colour), Cd (colour already there), 0 and C one of As, Ad, FIX
// (0x80 counts as 1.0). The card's is src * srcFactor (op) dst * dstFactor. These are the cases that reduce to it directly (worked out on paper
// from the two equations): with C = c, (A,B,D) =
//   (Cs,0,Cd) = Cs*c + Cd              -> src c, dst 1, add
//   (Cs,Cd,Cd) = Cs*c + Cd*(1-c)       -> src c, dst 1-c, add
//   (Cd,Cs,Cs) = Cd*c + Cs*(1-c)       -> src 1-c, dst c, add
//   (0,Cs,Cd) = Cd - Cs*c              -> src c, dst 1, reverse subtract
//   (Cs,Cd,0) = Cs*c - Cd*c            -> src c, dst c, subtract
//   (Cs,0,0) = Cs*c                    -> src c, dst 0, add
// and the ones that do not change anything (A = B). Everything else, and C = Ad (the card's alpha factor would be a/255, the chip's a/128), is left out.
// The canonical GS read of CT24 masks off the high byte and supplies
// alpha 0x80. C=Ad therefore gives exactly (A-B)+D, not UNORM alpha.
bool scene_ct24_dest_alpha(std::uint32_t a, std::uint32_t b, std::uint32_t d, Look &l) {
    const auto coeff = [&](unsigned rgb) {
        return int(a == rgb) - int(b == rgb) + int(d == rgb);
    };
    const int src = coeff(0), dst = coeff(1);
    if (a >= 3 || b >= 3 || d >= 3 || src > 1 || dst > 1) {
        l.why = "CT24 destination-alpha blend equation";
        return false;
    }
    l.src = src ? kOne : kZero;
    l.dst = dst ? kOne : kZero;
    l.op = src < 0 ? 2 : dst < 0 ? 1 : 0;
    l.blend = src != 1 || dst != 0;
    return true;
}

bool blend_of(const std::uint32_t *s, Look &l) {
    const std::uint32_t modes = s[7], a = (modes >> 12) & 3u, b = (modes >> 14) & 3u, c = (modes >> 16) & 3u, d = (modes >> 18) & 3u;
    if (c == 1) {
        if (s[3] == 1) return scene_ct24_dest_alpha(a, b, d, l);
        l.why = "blend factor is destination alpha";
        return false;
    }
    if (c == 3 || a == 3 || b == 3 || d == 3) {
        l.why = "blend reserved value";
        return false;
    }
    std::uint32_t cf = kSrcA, ci = kInvSrcA;
    if (c == 2) {
        if (s[9] == 128) cf = kOne, ci = kZero;
        else cf = kConst, ci = kInvConst, l.constant = std::min(1.0f, static_cast<float>(s[9]) / 128.0f);
    }
    l.alpha_out = c == 0;
    l.fix = c == 2;
    l.blend = true;
    if (a == b) {  // (A - A) * c + D = D
        if (d == 0) l.blend = false;  // Cs: plain write
        else if (d == 1) l.src = kZero, l.dst = kOne;  // Cd: nothing changes
        else l.src = kZero, l.dst = kZero;
        return true;
    }
    // Rounding: the card's source and factor are 8-bit, its result is rounded to nearest, the chip's is cut down. The three forms in which the
    // source is multiplied alone (nothing of the target is multiplied) are done exactly: the shader computes the whole product as an integer and the card adds it.
    const bool exact = g_round > 0.0f;
    if (a == 0 && b == 2 && d == 1) exact ? (void)(l.src = kOne, l.dst = kOne, l.premul = 1) : (void)(l.src = cf, l.dst = kOne);
    else if (a == 0 && b == 1 && d == 1) l.src = cf, l.dst = ci;
    else if (a == 1 && b == 0 && d == 0) l.src = ci, l.dst = cf;
    else if (a == 2 && b == 0 && d == 1) exact ? (void)(l.src = kOne, l.dst = kOne, l.op = 2, l.premul = 2) : (void)(l.src = cf, l.dst = kOne, l.op = 2);
    else if (a == 0 && b == 1 && d == 2) l.src = cf, l.dst = cf, l.op = 1;
    else if (a == 0 && b == 2 && d == 2) exact ? (void)(l.src = kOne, l.dst = kZero, l.premul = 1) : (void)(l.src = cf, l.dst = kZero);
    else {
        l.why = "blend equation";
        return false;
    }
    if (l.src == kOne && l.dst == kZero && l.op == 0) l.blend = false;
    return true;
}

Look classify(const std::uint32_t *s, bool decodable) {
    Look l;
    const std::uint32_t flags = s[0], modes = s[7], fpsm = s[3];
    if (flags & 128u) {
        // DATE rejects both color and depth for CT24, irrespective of DATM.
        if (fpsm == 1) l.ok = l.skip = true;
        else l.why = "destination alpha test";
        return l;
    }
    if ((flags & (1024u | 8u)) == (1024u | 8u)) {
        // Exclusive gates preserve CT24/CT32 raw alpha. RGB-only failure
        // remains excluded until its separate alpha-write contract is proven.
        if (fpsm > 1 ||
            ((flags & 64u) && ((modes >> 4) & 3u) == 3u)) {
            l.why = "per-pixel alpha blend"; return l;
        }
        l.pabe_pass = 1;
    }
    if (fpsm != 0 && fpsm != 1 && fpsm != 2 && fpsm != 0x0A) { l.why = "frame format"; return l; }
    const bool zte = flags & 512u;
    if (zte && s[6] != 0x31 && !(s[6] == 0x32 || s[6] == 0x3A)) { l.why = "depth format"; return l; }
    if ((flags & 2u) && !decodable) { l.why = "texture window or size"; return l; }
    l.mask = 0;
    if (fpsm <= 1) {
        for (int i = 0; i < 4; ++i) {
            const std::uint32_t m = (s[4] >> (8 * i)) & 0xFFu;
            if (m == 0) l.mask |= 1u << i;
            else if (m != 0xFF) { l.why = "partial frame mask"; return l; }
        }
        if (fpsm == 1) l.mask &= 7u;
    } else {
        if (s[4] & 0xFFFFu) { l.why = "partial frame mask"; return l; }
        l.mask = 15;
    }
    bool zwrite = zte && !(flags & 32u);
    bool keep_alpha = false;  // a failed alpha test leaves the old alpha in place (failure mode 3: colour written, alpha and depth not)
    if (flags & 64u) {  // alpha test
        const std::uint32_t atst = modes & 7u, afail = (modes >> 4) & 3u;
        if (atst == 0) {  // always fails
            if (afail == 0) { l.ok = l.skip = true; return l; }
            if (afail == 1 || afail == 3) zwrite = false;
            if (afail == 3) l.mask &= 7u;
            if (afail == 2) l.mask = 0;
        } else if (atst != 1) {  // decided per pixel
            if (afail == 2) {
                // The exact scene executes split passes per shape. Colour is
                // discarded on failure, while depth is written on either
                // outcome, in the original shape order.
                if (zwrite) l.two_pass = true;
            }
            if ((afail == 1 || afail == 3) && zwrite) l.two_pass = true;  // colour always, depth only where it passed: two draws
            keep_alpha = afail == 3;
        }
    }
    if (zte) {
        const std::uint32_t ztst = (modes >> 8) & 3u;
        if (ztst == 0) { l.ok = l.skip = true; return l; }
        l.ztest = ztst == 1 ? 0 : ztst == 2 ? 1 : 2;
    }
    l.zwrite = zwrite;
    if (flags & 8u) {
        if (!(flags & 2048u) && l.mask != 0) {  // the card's blend saturates; with the clamp off the chip wraps around (the game adds to one channel that way)
            l.why = "colour wrap-around (clamp off) with blending";
            return l;
        }
        if (!blend_of(s, l)) return l;
        if (!l.blend) l.alpha_out = false;  // a plain write (A = B = Cs...) uses no factor: the stored alpha is the raw one
    }
    if (l.pabe_pass && (!l.fix || l.src != kOne || l.dst != kOne || s[9] > 128 ||
                        !((l.premul == 1 && l.op == 0) ||
                          (l.premul == 2 && l.op == 2)))) {
        l.ok = false; l.why = "PABE requires exact FIX additive or subtractive scene blend"; return l;
    }
    if (((l.alpha_out && l.blend) || keep_alpha) && (l.mask & 8u)) {  // the blend uses the shape alpha as its factor (a/128 here, the stored alpha is a/255), or a failed test keeps the old alpha: dual-source blending or a draw of its own writes the alpha channel
        l.alpha_two = true;
        l.mask &= 7u;
    }
    l.ok = true;
    return l;
}

// All CT32/CT24 color equations can run in the native attachment shader.
// This is the general material path, not a second geometry/raster owner.
// Keep the established fast pipelines for their already admitted materials;
// unrepresentable state is evaluated against an ordered destination snapshot.
Look classify_scene(const std::uint32_t *s, bool decodable) {
    auto fast = classify(s, decodable);
    if (fast.ok || s[3] > 1 || ((s[0] & 2u) && !decodable)) return fast;
    const auto flags = s[0], modes = s[7];
    const bool zte = (flags & 512u) != 0;
    if (zte && s[6] != 0x31 && s[6] != 0x32 && s[6] != 0x3a) return fast;
    Look l;
    l.ok = l.exact_material = true;
    const unsigned ztst = (modes >> 8) & 3u;
    if ((zte && !ztst) || ((flags & 128u) && s[3] == 1)) {
        l.skip = true; return l;
    }
    l.mask = 0;
    for (unsigned i=0; i<(s[3] ? 3u : 4u); ++i)
        if (((s[4] >> (8*i)) & 255u) != 255u) l.mask |= 1u << i;
    l.zwrite = zte && !(flags & 32u);
    l.ztest = !zte || ztst == 1 ? 0u : ztst == 2 ? 1u : 2u;
    if (flags & 64u) {
        const auto atst = modes & 7u, afail = (modes >> 4) & 3u;
        if (!atst) {
            if (!afail) { l.skip=true; return l; }
            if (afail == 1 || afail == 3) l.zwrite=false;
            if (afail == 2) l.mask=0;
            if (afail == 3) l.mask &= 7u;
        } else if (atst != 1 && afail && l.zwrite) {
            l.two_pass=true; // exact shader keeps failed alpha in RGB_ONLY
        }
    }
    l.skip = !l.mask && !l.zwrite;
    return l;
}

// AT1's field marker uses bilinear T8/CT16 with TEXA and MODULATE/RGBA.
// In this family TEXA provides a bound even without reading the palette.
// Only pay for a destination read when the shaded alpha can exceed 0x80;
// the UNORM blender cannot represent that extrapolation. Leave other stock
// materials, ordinary translucency, HD replacements and PABE on their routes.
bool scene_overbright_source_over(const std::uint32_t *s, const std::uint32_t *r, const Look &l) {
    constexpr auto flags = 2u | 8u | 16u | 8192u | 16384u; // TME/ABE/FST/TCC/bilinear
    if ((r[1] & 255u) != 1 || !l.blend || !l.mask || l.scene_rgba8 || l.pabe_pass ||
        s[3] != 1 || s[14] != 0x13 || s[16] != 2 || (s[0] & flags) != flags ||
        ((s[7] >> 12) & 0x3ffu) != 0x44u) return false; // (Cs-Cd)*As+Cd, MODULATE
    const auto max_alpha = std::max(s[20] & 255u, (s[20] >> 8) & 255u);
    return ((max_alpha * (r[13] >> 24)) >> 7) > 128;
}

struct Rect {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    bool empty() const { return x1 < x0 || y1 < y0; }
    void add(int ax0, int ay0, int ax1, int ay1) {
        x0 = std::min(x0, ax0), y0 = std::min(y0, ay0), x1 = std::max(x1, ax1), y1 = std::max(y1, ay1);
    }
};

std::bitset<512> pages_bytes(std::uint64_t lo, std::uint64_t hi) {
    std::bitset<512> p;
    for (std::uint64_t a = lo & ~8191ull; a < hi; a += 8192) p.set((a >> 13) & 511u);
    return p;
}

struct Run {
    std::uint32_t first_vertex = 0, vertices = 0, shapes = 0;
    Look look;
    bool native_effect = false;
    std::uint32_t scissor[4] = {};
    // Split fixed-shape draws use vertices / shapes. Only the general
    // recorder needs a list because it can mix triangles and quads.
    std::vector<std::uint8_t> counts;
};

bool split_draws(const Look &l) { return l.pabe_pass || l.two_pass || (l.alpha_two && !g_dual); }

void corner(std::vector<Vtx> &out, float x, float y, double z, std::uint32_t colour, float s, float t, float q, float fog, std::uint32_t si) {
    Vtx v;
    v.x = x, v.y = y;
    v.z = static_cast<float>(std::clamp(z, 0.0, 16777215.0) / 16777216.0);
    v.r = static_cast<float>(colour & 0xFFu), v.g = static_cast<float>((colour >> 8) & 0xFFu), v.b = static_cast<float>((colour >> 16) & 0xFFu), v.a = static_cast<float>(colour >> 24);
    v.s = s, v.t = t, v.q = q, v.fog = fog;
    v.si = si;
    out.push_back(v);
}

struct Gpu {
    Context *ctx = nullptr;
    WGPUBindGroupLayout render_layout = nullptr;
    WGPUPipelineLayout render_pl = nullptr;
    WGPUShaderModule render_module = nullptr;
    WGPUBindGroupLayout scene_canvas_layout = nullptr;
    WGPUComputePipeline scene_canvas = nullptr;
    WGPUComputePipeline owned_import = nullptr, owned_export = nullptr;
    std::map<std::uint32_t, WGPURenderPipeline> pipelines;
} g_gpu;

WGPUBuffer make_buffer(Context &c, std::uint64_t size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = std::max<std::uint64_t>(size, 16);
    d.usage = usage;
    return memlog::new_buffer(c.device, &d);
}

WGPUBlendFactor factor_of(std::uint32_t f) {
    switch (f) {
    case kZero: return WGPUBlendFactor_Zero;
    case kOne: return WGPUBlendFactor_One;
    case kSrcA: return WGPUBlendFactor_SrcAlpha;
    case kInvSrcA: return WGPUBlendFactor_OneMinusSrcAlpha;
    case kConst: return WGPUBlendFactor_Constant;
    default: return WGPUBlendFactor_OneMinusConstant;
    }
}

std::uint32_t pipe_key(const Look &l, bool depth_only, bool alpha_only) {
    const bool dual = g_dual && l.alpha_two && !depth_only && !alpha_only;
    return (l.blend ? 1u : 0u) | (l.src << 1) | (l.dst << 4) | (l.op << 7) | (l.ztest << 9) | ((l.zwrite ? 1u : 0u) << 11) | (l.mask << 12) | ((l.two_pass ? 1u : 0u) << 16) | ((depth_only ? 1u : 0u) << 17) | ((alpha_only ? 1u : 0u) << 18) | ((dual ? 1u : 0u) << 19) | (l.premul << 20) | ((l.fix ? 1u : 0u) << 22) | ((l.scene_rgba8 ? 1u : 0u) << 23) | (l.pabe_pass << 24) | ((l.gs_source_over ? 1u : 0u) << 26) | (std::uint32_t(l.storage_depth) << 27) | (std::uint32_t(l.sloped_depth) << 28) | (std::uint32_t(l.exact_material) << 29);
}

void use_gs_source_over(Look &l) {
    l.gs_source_over = true;
    l.blend = l.alpha_out = false;
}

struct PipelineSite {
    std::uint64_t frame;
    std::uint32_t command, primitive, setup, fbp;
};
enum class PipelineUse { Draw, Startup, StartupBatch };

// Cold native scene PSOs only, not the canonical startup shaders. Follow the
// launcher-supported hitch log unless the direct runtime override is set.
// Bound logging per process, and never sample the clock on a cache hit.
bool trace_pipeline_miss() {
    static const bool enabled = [] {
        const auto *value = std::getenv("PS2_HW_PIPELINE_LOG");
        return value ? std::strcmp(value, "1") == 0 : ps2::hitch::on();
    }();
    if (!enabled) return false;
    static std::atomic<unsigned> remaining{64};
    auto n = remaining.load(std::memory_order_relaxed);
    while (n && !remaining.compare_exchange_weak(n, n - 1, std::memory_order_relaxed)) {}
    if (!n) return false;
    if (n == 1) std::fputs("[hw-pipeline] budget exhausted after the next miss record\n", stderr);
    return true;
}

static bool pop_pipeline_error_scope(WGPUDevice device, unsigned *polls = nullptr,
    std::chrono::steady_clock::time_point *pop_end = nullptr, const char *reason = "a pipeline did not build") {
    struct Result { std::atomic<bool> done{false}; bool bad = true; const char *reason; } result{{false},true,reason};
    auto cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void *u1, void *) {
        auto &r = *static_cast<Result *>(u1);
        r.bad = status != WGPUPopErrorScopeStatus_Success || type != WGPUErrorType_NoError;
        if (r.bad && message.data)
            std::fprintf(stderr, "[hw] %s: %.*s\n", r.reason, static_cast<int>(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length), message.data);
        r.done.store(true, std::memory_order_release);
    };
    cb.userdata1 = &result;
    wgpuDevicePopErrorScope(device, cb);
    if (pop_end) *pop_end = std::chrono::steady_clock::now();
    while (!result.done.load(std::memory_order_acquire)) {
        if (polls) ++*polls;
        wgpuDevicePoll(device, true, nullptr);
    }
    return !result.bad;
}

// The native C ABI returns non-null error handles. Scope only cold optional
// allocations; the same device's submit worker must not write into our scopes.
struct SceneAllocationErrors {
    explicit SceneAllocationErrors(const Context &c) : device(c.device) {
        if (c.drain_pending_submit) c.drain_pending_submit();
        wgpuDevicePushErrorScope(device, WGPUErrorFilter_OutOfMemory);
        wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
    }
    ~SceneAllocationErrors() { if (device) finish(); }
    bool finish() {
        const auto d = std::exchange(device,nullptr);
        constexpr auto reason = "optional scene allocation refused";
        const bool validated = pop_pipeline_error_scope(d,nullptr,nullptr,reason);
        const bool allocated = pop_pipeline_error_scope(d,nullptr,nullptr,reason);
        return validated && allocated;
    }
private:
    WGPUDevice device;
};

WGPURenderPipeline build_pipeline(const Look &l, bool depth_only, bool alpha_only,
                                  std::uint32_t key, const PipelineSite *site, PipelineUse use) {
    const bool dual = g_dual && l.alpha_two && !depth_only && !alpha_only;
    Context &c = *g_gpu.ctx;
    WGPUVertexAttribute attrs[6] = {};
    const WGPUVertexFormat formats[6] = {WGPUVertexFormat_Float32x2, WGPUVertexFormat_Float32, WGPUVertexFormat_Float32x4, WGPUVertexFormat_Float32x3, WGPUVertexFormat_Float32, WGPUVertexFormat_Uint32};
    const std::uint64_t offsets[6] = {0, 8, 12, 28, 40, 44};
    for (int i = 0; i < 6; ++i) {
        attrs[i] = WGPU_VERTEX_ATTRIBUTE_INIT;
        attrs[i].format = formats[i];
        attrs[i].offset = offsets[i];
        attrs[i].shaderLocation = static_cast<std::uint32_t>(i);
    }
    WGPUVertexBufferLayout vbl = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    vbl.stepMode = WGPUVertexStepMode_Vertex;
    vbl.arrayStride = sizeof(Vtx);
    vbl.attributeCount = 6;
    vbl.attributes = attrs;
    WGPUBlendState bs = WGPU_BLEND_STATE_INIT;
    bs.color.operation = l.op == 0 ? WGPUBlendOperation_Add : l.op == 1 ? WGPUBlendOperation_Subtract : WGPUBlendOperation_ReverseSubtract;
    bs.color.srcFactor = factor_of(l.src);
    bs.color.dstFactor = factor_of(l.dst);
    bs.alpha.operation = WGPUBlendOperation_Add;
    bs.alpha.srcFactor = WGPUBlendFactor_One;
    bs.alpha.dstFactor = WGPUBlendFactor_Zero;
    if (dual) {  // output 1: the colour factor (shape alpha, 0x80 = 1.0) in rgb, "write the alpha channel" in alpha (hwdraw.wgsl, fs_dual)
        if (!l.blend) bs.color.operation = WGPUBlendOperation_Add, bs.color.srcFactor = WGPUBlendFactor_One, bs.color.dstFactor = WGPUBlendFactor_Zero;
        if (l.src == kSrcA) bs.color.srcFactor = WGPUBlendFactor_Src1;
        else if (l.src == kInvSrcA) bs.color.srcFactor = WGPUBlendFactor_OneMinusSrc1;
        if (l.dst == kSrcA) bs.color.dstFactor = WGPUBlendFactor_Src1;
        else if (l.dst == kInvSrcA) bs.color.dstFactor = WGPUBlendFactor_OneMinusSrc1;
        bs.alpha.srcFactor = WGPUBlendFactor_Src1Alpha;
        bs.alpha.dstFactor = WGPUBlendFactor_OneMinusSrc1Alpha;
    }
    WGPUColorTargetState ct = WGPU_COLOR_TARGET_STATE_INIT;
    ct.format = WGPUTextureFormat_RGBA8Unorm;
    ct.blend = ((l.blend || dual) && !depth_only && !alpha_only) ? &bs : nullptr;
    ct.writeMask = depth_only ? 0 : alpha_only ? 8 : dual ? (l.mask | 8u) : l.mask;
    WGPUDepthStencilState ds = WGPU_DEPTH_STENCIL_STATE_INIT;
    ds.format = WGPUTextureFormat_Depth32Float;
    ds.depthWriteEnabled = (depth_only ? true : alpha_only ? false : (l.zwrite && !l.two_pass)) ? WGPUOptionalBool_True : WGPUOptionalBool_False;
    ds.depthCompare = l.ztest == 0 ? WGPUCompareFunction_Always : l.ztest == 1 ? WGPUCompareFunction_GreaterEqual : WGPUCompareFunction_Greater;
    WGPUConstantEntry k[9];
    for (auto &e : k) e = WGPU_CONSTANT_ENTRY_INIT;
    k[0].key = sv("DEPTH_ONLY");
    k[0].value = depth_only ? 1.0 : 0.0;
    k[1].key = sv("ALPHA_ONLY");
    k[1].value = alpha_only ? 1.0 : 0.0;
    // BMODE 2 / 3 = the shader computes the product floor / ceil(Cs * C) itself; BMODE 1 = the colour is moved down by whole levels so that the
    // card's rounding to nearest comes out as the chip's cutting down. BMODE 4 computes the full GS source-over
    // against a snapshot; the color attachment blend is disabled for that draw.
    const bool colour_draw = !depth_only && !alpha_only && g_round > 0.0f;
    const bool shifted = colour_draw && l.blend && !l.premul && l.src >= kSrcA;
    k[2].key = sv("BMODE");
    k[2].value = l.exact_material ? 5.0 : !colour_draw ? 0.0 : l.gs_source_over ? 4.0 : l.premul == 1 ? 2.0 : l.premul == 2 ? 3.0 : shifted ? 1.0 : 0.0;
    k[3].key = sv("BFAC");
    k[3].value = l.fix ? 1.0 : 0.0;
    k[4].key = sv("BINV");
    k[4].value = (l.src == kInvSrcA || l.src == kInvConst) ? 1.0 : 0.0;
    WGPUConstantEntry rk = WGPU_CONSTANT_ENTRY_INIT;
    rk.key = sv("RND");
    rk.value = static_cast<double>(g_round);
    k[5] = rk;
    k[6].key = sv("PC_SCENE_RGBA8");
    k[6].value = l.scene_rgba8 ? 1.0 : 0.0;
    k[7].key = sv("PABE_PASS");
    k[7].value = l.pabe_pass;
    k[8].key = sv("STORAGE_DEPTH");
    k[8].value = l.storage_depth;
    WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
    fs.module = g_gpu.render_module;
    const char *fragment = dual ? (l.sloped_depth ? "fs_dual_depth" : "fs_dual") :
                                  (l.sloped_depth ? "fs_depth" : "fs");
    fs.entryPoint = sv(fragment);
    fs.constantCount = std::size(k);
    fs.constants = k;
    fs.targetCount = 1;
    fs.targets = &ct;
    WGPURenderPipelineDescriptor d = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    d.layout = g_gpu.render_pl;
    d.vertex.module = g_gpu.render_module;
    d.vertex.entryPoint = sv(l.sloped_depth ? "vs_depth" : "vs");
    d.vertex.bufferCount = 1;
    d.vertex.buffers = &vbl;
    d.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    d.primitive.cullMode = WGPUCullMode_None;
    d.primitive.frontFace = WGPUFrontFace_CCW;
    d.depthStencil = l.storage_depth ? nullptr : &ds;
    d.multisample.count = 1;
    d.multisample.mask = 0xFFFFFFFFu;
    d.fragment = &fs;
    const bool trace = trace_pipeline_miss();
    using Clock = std::chrono::steady_clock;
    const auto mark = [trace] { return trace ? Clock::now() : Clock::time_point{}; };
    if (use != PipelineUse::StartupBatch) wgpuDevicePushErrorScope(c.device, WGPUErrorFilter_Validation);
    const auto start = mark();
    WGPURenderPipeline p = memlog::new_rpipe(c.device, &d);
    const auto created = mark();
    // StartupBatch has a single device scope owned by the joining thread.
    // Draws and serial preparation retain their own per-key refusal policy.
    unsigned polls = 0;
    auto popped = created;
    const bool valid = use == PipelineUse::StartupBatch || pop_pipeline_error_scope(c.device, &polls, trace ? &popped : nullptr);
    const auto validated = mark();
    if (!valid) {
        if (p) memlog::del_rpipe(p);
        p = nullptr;
    }
    if (trace) {
        const auto ms = [](auto duration) { return std::chrono::duration<double, std::milli>(duration).count(); };
        const PipelineSite s = site ? *site : PipelineSite{};
        const char *phase = use != PipelineUse::Draw ? "startup" : site ? "admit" : "encode";
        std::fprintf(stderr, "[hw-pipeline] site=%s frame=%llu command=%u primitive=%u setup=%u fbp=%u key=0x%08x "
                     "entry=%s depth=%u alpha=%u bmode=%.0f rgba8=%u pabe=%u "
                     "create_ms=%.3f pop_ms=%.3f poll_ms=%.3f polls=%u result=%s\n",
                     phase, static_cast<unsigned long long>(s.frame), s.command, s.primitive, s.setup, s.fbp, key,
                     fragment, unsigned(depth_only), unsigned(alpha_only), k[2].value,
                     unsigned(l.scene_rgba8), l.pabe_pass, ms(created - start), ms(popped - created), ms(validated - popped),
                     polls, p ? (use == PipelineUse::StartupBatch ? "pending_batch_validation" : "ok") : "failed");
    }
    return p;
}

WGPURenderPipeline pipeline_for(const Look &l, bool depth_only, bool alpha_only, const PipelineSite *site = nullptr,
                                PipelineUse use = PipelineUse::Draw) {
    const auto key = pipe_key(l, depth_only, alpha_only);
    if (const auto it = g_gpu.pipelines.find(key); it != g_gpu.pipelines.end()) return it->second;
    const auto pipeline = build_pipeline(l, depth_only, alpha_only, key, site, use);
    // An optional startup failure must not foreclose the normal draw attempt.
    if (pipeline || use == PipelineUse::Draw) g_gpu.pipelines.emplace(key, pipeline);
    return pipeline;
}

WGPUBindGroupLayout make_layout(Context &c, std::initializer_list<WGPUBindGroupLayoutEntry> entries) {
    std::vector<WGPUBindGroupLayoutEntry> e(entries);
    WGPUBindGroupLayoutDescriptor d = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    d.entryCount = e.size();
    d.entries = e.data();
    return wgpuDeviceCreateBindGroupLayout(c.device, &d);
}

bool build_layouts(Context &c) {
    Gpu &G = g_gpu;
    // layouts and pipelines
    WGPUBindGroupLayoutEntry rl[8];
    for (int i = 0; i < 8; ++i) {
        rl[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        rl[i].binding = static_cast<std::uint32_t>(i);
    }
    rl[0].visibility = rl[1].visibility = WGPUShaderStage_Fragment;
    rl[0].buffer.type = rl[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    rl[2].visibility = static_cast<WGPUShaderStage>(WGPUShaderStage_Vertex | WGPUShaderStage_Fragment);  // the fragment stage reads view.z (the depth load)
    rl[2].buffer.type = WGPUBufferBindingType_Uniform;
    for (int i = 3; i < 6; ++i) {  // graphics memory, swizzle tables and palettes, for the shader that reads textures itself
        rl[i].visibility = WGPUShaderStage_Fragment;
        rl[i].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    }
    rl[6].visibility = WGPUShaderStage_Fragment;  // the picture of another target, sampled directly
    rl[6].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    rl[6].texture.viewDimension = WGPUTextureViewDimension_2D;
    rl[7] = rl[6]; rl[7].binding = 7; // independent ordered destination snapshot
    G.render_layout = make_layout(c, {rl[0], rl[1], rl[2], rl[3], rl[4], rl[5], rl[6], rl[7]});
    const auto pipeline_layout = [&](std::initializer_list<WGPUBindGroupLayout> ls) {
        std::vector<WGPUBindGroupLayout> v(ls);
        WGPUPipelineLayoutDescriptor d = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        d.bindGroupLayoutCount = v.size();
        d.bindGroupLayouts = v.data();
        return wgpuDeviceCreatePipelineLayout(c.device, &d);
    };
    G.render_pl = pipeline_layout({G.render_layout});

    WGPUShaderSourceWGSL rs = WGPU_SHADER_SOURCE_WGSL_INIT;
    std::string hw_source = kHwShader;  // the dual-source entry point needs the device feature: without it that block is cut out
    if (g_dual) hw_source = "enable dual_source_blending;\n" + hw_source;
    else if (const auto b = hw_source.find("//DUAL_BEGIN"), e = hw_source.find("//DUAL_END"); b != std::string::npos && e != std::string::npos) hw_source.erase(b, e - b);
    rs.code = WGPUStringView{hw_source.data(), hw_source.size()};
    WGPUShaderModuleDescriptor rmd = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    rmd.nextInChain = &rs.chain;
    G.render_module = wgpuDeviceCreateShaderModule(c.device, &rmd);
    return G.render_module != nullptr;
}

} // namespace

namespace live {
using Pg = std::bitset<512>;
bool inter(const Rect &a, const Rect &b) { return !a.empty() && !b.empty() && a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1; }

bool covers(const Rect &a, const Rect &b) { return !a.empty() && !b.empty() && a.x0 <= b.x0 && a.y0 <= b.y0 && a.x1 >= b.x1 && a.y1 >= b.y1; }

Rect unite(Rect a, const Rect &b) {
    if (!b.empty()) a.add(b.x0, b.y0, b.x1, b.y1);
    return a;
}

std::uint64_t g_scene_shadow_bytes = 0;

struct SceneDepth {
    WGPUTexture texture{};
    WGPUTextureView view{};
    ~SceneDepth() {
        if (view) wgpuTextureViewRelease(view);
        if (texture) memlog::del_texture(texture);
    }
};

struct Gen {
#ifdef AT1_NATIVE_MODEL_SHADOW
    SceneAuthoredHistory authors;
#endif
    int w = 0, h = 0;
    std::uint32_t logical_w = 0, logical_h = 0, scale = 0;
    std::uint64_t scene_shadow_bytes = 0;
    std::uint64_t id = 0;  // never reused, so a cached bind group can name the picture it samples
    WGPUTexture color = nullptr, depth = nullptr;
    WGPUTextureView color_view = nullptr, depth_view = nullptr;
    std::weak_ptr<const void> sealed_color;
    std::shared_ptr<SceneDepth> depth_owner;
    WGPUTexture shadow = nullptr;  // a copy of a box of the colour picture, for batches that sample the picture they draw on (made on first use)
    WGPUTextureView shadow_view = nullptr;
    WGPUBuffer view_buf = nullptr;
    WGPUBindGroup render_group = nullptr;
    std::uint64_t render_gen = 0;
    struct SrcGroup {
        std::uint64_t src = 0, gen = 0;  // the id of the sampled picture (this one's own id: the shadow copy), and LV.render_gen when it was made
        WGPUBindGroup group = nullptr;
    };
    SrcGroup src_groups[4];  // render bind groups whose texture is another picture or the shadow copy, most recent first
    ~Gen() {
        g_scene_shadow_bytes -= scene_shadow_bytes;
        for (SrcGroup &s : src_groups)
            if (s.group) memlog::del_group(s.group);
        if (shadow_view) wgpuTextureViewRelease(shadow_view);
        if (shadow) memlog::del_texture(shadow);
        if (render_group) memlog::del_group(render_group);
        if (view_buf) memlog::del_buffer(view_buf);
        if (color_view) wgpuTextureViewRelease(color_view);
        if (color) memlog::del_texture(color);
    }
};

struct LOp {
    enum Kind { Draw, Copy, SceneSeal, SceneFork, SceneCanvas, OwnedImport, OwnedExport, Authored, Absorbed } kind = Draw;
    std::uint32_t after = 0;
    Gen *g = nullptr, *src = nullptr;
#ifdef AT1_NATIVE_MODEL_SHADOW
    std::uint64_t picture{}, picture_layout{}; // only SceneSeal, before scene_extent
#endif
    NativeEffect native_effect{}; // independent of feedback/retained-bank source
    std::uint64_t native_effect_frame = 0;
    std::uint32_t param = 0, x = 0, run_first = 0, run_count = 0;
    std::uint32_t rect[4] = {};
    bool clear = false;
    bool storage_depth = false, strip_mirror = false, native_effect_only = false, texture_seal = false;
    bool destination_snapshot = false;
    // Nonzero pitch certifies a full CT16 texture disjoint from this op's
    // associated canonical raster writes. Zero after any prior relocation.
    std::array<std::uint32_t,3> strip_source{}; // TBP, TBW, TW/TH
    WGPUBuffer pixels = nullptr;
    WGPUBindGroup canvas_group = nullptr;
    WGPUTexture canvas_scratch = nullptr;
};

// Each CT24 mirror adds a bind group, compute pass and copy. Apply this budget
// to the final exact dirty rectangles, not to the tiles of a single upload.
constexpr unsigned kSceneCt24MirrorLimit = 32;
struct SceneWork {
    Context ctx{};
    std::vector<std::unique_ptr<Gen>> retired;
    std::array<std::unique_ptr<Gen>,4> recycled;
    std::vector<Vtx> vertices;
    std::vector<std::uint32_t> setups;
    std::vector<Run> runs;
    std::vector<LOp> ops;
    std::vector<LOp> strip_ops;
    struct AuthoredWork {
        std::shared_ptr<const void> owned;
        RecordSceneWork record;
#ifdef AT1_NATIVE_MODEL_SHADOW
        SceneAuthoredHistory::Batch recipe;
        std::uint64_t recipe_layout{};
#endif
    };
    std::vector<AuthoredWork> authored;
#ifdef AT1_NATIVE_MODEL_SHADOW
    SceneAuthoredHistory::SealedSuffix sealed_authors{};
    std::uint64_t author_submit=1;
#endif
    std::vector<std::shared_ptr<const void>> sealed_colors;
    std::size_t cursor = 0;
    std::uint32_t at = 0;
    std::uint64_t fringe_lifetime = 1;
    bool fringe_prepared = false;
    unsigned ct24_mirrors = 0;
    unsigned owned_lists = 0;
    std::uint64_t strip_samples = 0;
    std::uint64_t render_gen = 1;
    WGPUBuffer vbuf = nullptr, sbuf = nullptr, dummy_buf = nullptr;
    WGPUBuffer scene_arena = nullptr;
    std::uint64_t vcap = 0, scap = 0;
    WGPUTexture dummy_tex = nullptr;
    WGPUTextureView dummy_view = nullptr;
    std::uint64_t cap_bytes = 768ull << 20;
} LV;

// One lattice-sized scratch attachment per device, not per sprite, list or
// unfinished command buffer. Every use is ordered import -> draw -> export.
struct OwnedTarget {
    std::unique_ptr<Gen> gen;
    WGPUBindGroup import_group{}, export_group{};
    ~OwnedTarget() {
        if (import_group) memlog::del_group(import_group);
        if (export_group) memlog::del_group(export_group);
    }
} OT;

struct Scene {
    bool on = false, valid = false, depth = false, widescreen = false;
    std::uint32_t width = 0, height = 0, logical_w = 0, logical_h = 0;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0, triangles = 0, rgba8_draws = 0;
    std::uint32_t sprites = 0, canvases = 0, ct16_effects = 0;
    bool non_movie_source = false;
    Pg color_pages, depth_pages;
    std::unique_ptr<Gen> gen;
    scene_feedback_apron::Pending feedback_apron;
    std::vector<scene_feedback_apron::Pending> completed_aprons;
    const char *reason = "no full clear";
    std::uint32_t culprit[6] = {};
    std::uint64_t boundary = 0;
    std::uint64_t last_wide_source = 0;
    std::uint64_t last_classic_title = 0;
    std::uint64_t last_classic_gameplay = 0;
    bool title_open = false, classic_title = false, title_fresh = false, title_unshown = false;
    bool classic_overwrite = false, classic_raster_source = false, wide_clear = false;
    bool classic_scanout = false;
    bool scanning_current = false;
    bool wide_scanout = false;
    bool prepared_back_bank = false;
    Gen *selection = nullptr;
    WGPUTexture canvas_scratch = nullptr;
    WGPUTextureView canvas_view = nullptr;
    std::uint32_t canvas_w = 0, canvas_h = 0;
    bool prepared_color() const {
        // Valid work starts with a complete overwrite. With a confirmed wide
        // source scanning the other bank, even a clear-only bank has valid RGB.
        return valid && widescreen && prepared_back_bank && non_movie_source &&
            !(triangles || sprites || canvases);
    }
    bool classic_bank(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm) const {
        return !widescreen && logical_w == 640 && logical_h == 448 && bw == 10 && psm == 1 && (bp == 0 || bp == 0x1180);
    }
} SC;

struct DeferredScene {
    std::unique_ptr<Gen> gen;
    Pg color_pages, depth_pages;
    bool depth = false; // current contents of this exact Z plane, independent of RGB
    std::uint64_t boundary = 0;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0, triangles = 0, rgba8_draws = 0;
    std::uint32_t sprites = 0, canvases = 0, ct16_effects = 0;
    bool non_movie_source = false;
    bool awaiting_source = false; // ordered bank switch preceded the next source token
    bool classic_title = false, title_fresh = false, title_unshown = false;
    bool classic_gameplay = false, classic_overwrite = false;
    bool prepared_color = false, wide_clear = false;
    bool owned() const { return boundary || awaiting_source; }
    void invalidate() {
        boundary = 0;
        depth = false;
        awaiting_source = classic_title = title_fresh = title_unshown = classic_gameplay = classic_overwrite = prepared_color = wide_clear = false;
    }
} SD, SD2;
auto retained_scenes() { return std::array{&SD, &SD2}; }

template<class Owner>
bool same_depth_layout(const Owner &owner,std::uint32_t bw,std::uint32_t zbp,std::uint32_t zpsm) {
    return owner.fbw==bw && owner.zbp==zbp && owner.zpsm==zpsm;
}

void invalidate_retained_depth(const Pg &writes) {
    for (auto *bank:retained_scenes())
        if (bank->owned() && (writes & bank->depth_pages).any()) bank->depth=false;
}

// A committed batch on a shared physical Z owner updates all its color
// banks, including those not currently selected for draws. This restores
// only the exact same texture lease and layout, never a coincidental address.
void publish_shared_depth() {
    if (!SC.valid || !SC.depth || !SC.gen || !SC.gen->depth_owner) return;
    for (auto *bank:retained_scenes())
        if (bank->owned() && bank->gen && bank->gen->depth_owner==SC.gen->depth_owner &&
            same_depth_layout(*bank,SC.fbw,SC.zbp,SC.zpsm) && bank->depth_pages==SC.depth_pages)
            bank->depth=true;
}

// Handles index the still-mutable scene recording; the original values stay
// in LV. Each handle describes only the compatible shifted alternative.
constexpr std::size_t kNoPortraitField = std::size_t(-1);
struct PortraitPiece {
    std::size_t vertex = 0, run = 0, draw = 0;
    std::size_t phase = kNoPortraitField, copy = kNoPortraitField;
    std::array<float,6> x{};
    std::array<std::uint32_t,4> copy_rect{};
};
using PortraitTarget = std::array<std::uint32_t,5>;
PortraitTarget portrait_target() { return {SC.fbp, SC.fbw, SC.fpsm, SC.zbp, SC.zpsm}; }
struct PortraitGroup {
    at1::hud_packets::Vertex source{};
    std::uint64_t recording = 0, gen = 0;
    PortraitTarget target{};
    unsigned count = 0;
    std::size_t seal = kNoPortraitField;
    bool retained = false;
    std::array<PortraitPiece,kScenePortraitLimit> pieces;
};
struct {
    std::array<PortraitGroup, 8> groups;
    std::uint64_t recording = 1, newest = 0, epoch = 0;
    bool closed = false;
} scene_portraits;

namespace party_coords = at1::ui_coordinates::source;
constexpr unsigned kScenePartyParts = 160; // four full cards, gauges and ink
constexpr std::size_t no_party_field = std::size_t(-1);
struct PartyPiece {
    party_coords::Rect bounds{}; // GS 12.4, before native projection
    std::size_t op{}, run{}, vertex{};
    std::size_t phase = no_party_field, copy = no_party_field;
    bool canvas{}, card{};
};
struct PartyRecording {
    ScenePartyTicket ticket{};
    std::uint64_t gen{};
    PortraitTarget target{};
    std::size_t seal=no_party_field;
    unsigned width{}, height{};
    unsigned count{};
    bool sealed{}, retained{};
    std::array<PartyPiece, kScenePartyParts> parts{};
    void discard() { count=0; sealed=retained=false; seal=no_party_field; }
};
struct PartyRecordings {
    // Current color/depth, up to two handoff banks, and one queued seal.
    std::array<PartyRecording,4> groups;
    std::uint64_t epoch{}, newest{};
    bool closed{};
    void discard() { for (auto &g:groups) g.discard(); }
    void discard_unsealed_picture(bool include_retained=false) {
        for (auto &g:groups) if(g.seal==no_party_field && (include_retained || !g.retained)) g.discard();
    }
} scene_party;

void scene_party_record(const ScenePartyPart &part, const PartyPiece *piece) {
    auto &owner = scene_party;
    const auto &t = part.ticket;
    if (!t.invocation || !t.frame || !t.epoch || t.epoch < owner.epoch) return;
    if (t.epoch > owner.epoch) { owner.discard(); owner.epoch=t.epoch; owner.newest=0; }
    const bool current = !owner.closed && piece && SC.on && SC.valid && SC.gen && SC.widescreen &&
        SC.logical_w==party_coords::width && SC.logical_h==party_coords::height;
    for(auto &g:owner.groups) if(g.count && g.ticket.invocation==t.invocation) {
        if (!current || g.retained || g.sealed || t!=g.ticket || g.gen!=SC.gen->id ||
            g.target!=portrait_target() || part.ordinal!=g.count || g.count==g.parts.size()) g.discard();
        else { g.parts[g.count]=*piece; g.parts[g.count++].card=part.card; }
        return;
    }
    // Missing Begin or an early submit spends the serial; a suffix cannot
    // reopen it. A newer bank never steals another bank's pending handles.
    if(t.invocation<=owner.newest) return;
    owner.newest=t.invocation;
    if(!current || part.ordinal) return;
    for (auto &g:owner.groups) if(!g.count) {
        g.ticket=t; g.gen=SC.gen->id; g.target=portrait_target(); g.width=SC.width; g.height=SC.height;
        g.parts[0]=*piece; g.parts[0].card=part.card; g.count=1;
        return;
    }
}

struct PartyIntake {
    std::span<const ScenePartySprite> parts;
    bool ordinals_valid, accepted=false;
    std::size_t next{};
    const ScenePartyPart *at(unsigned i) {
        if (!ordinals_valid) return nullptr;
        while (next<parts.size() && parts[next].primitive<i)
            scene_party_record(parts[next++].part,nullptr);
        return next<parts.size() && parts[next].primitive==i ? &parts[next].part : nullptr;
    }
    void admit(const PartyPiece &piece) { scene_party_record(parts[next++].part,&piece); }
    ~PartyIntake() {
        if (!accepted) next=0;
        while (next<parts.size()) scene_party_record(parts[next++].part,nullptr);
    }
};

enum class PortraitDiscard { Current, Unsealed, All };
void scene_portrait_discard(PortraitDiscard which) {
    for (auto &g : scene_portraits.groups)
        if (which == PortraitDiscard::All || (g.seal == kNoPortraitField &&
            (which == PortraitDiscard::Unsealed || !g.retained))) g.count = 0;
}

bool scene_portrait_retained(const PortraitGroup &g) {
    if (!g.retained) return false;
    for (const auto *s : retained_scenes())
        if (s->owned() && (s->awaiting_source || s->non_movie_source) && s->gen && s->gen->id == g.gen &&
            g.target == PortraitTarget{s->fbp, s->fbw, s->fpsm, s->zbp, s->zpsm}) return true;
    return false;
}

void scene_portrait_forget_retained(const DeferredScene &s) {
    if (!s.gen) return;
    for (auto &g : scene_portraits.groups)
        if (g.count && g.retained && g.gen == s.gen->id) g.count = 0;
}

void scene_portrait_record(const ScenePortrait &ticket, const PortraitPiece *piece) {
    using namespace at1;
    auto &p = scene_portraits;
    const auto &source = ticket.source;
    const auto &id = source.portrait;
    if (!id.invocation || !source.epoch || source.epoch < p.epoch) return;
    if (source.epoch > p.epoch) {
        scene_portrait_discard(PortraitDiscard::All);
        p.epoch = source.epoch;
        p.newest = 0;
    }
    const unsigned total = source.reserved / 2;
    const bool valid = piece && !p.closed && SC.on && SC.valid && SC.gen && SC.widescreen && SC.logical_w == 640 &&
        hud_packets::portrait_dx(source.family) && hud_packets::valid(source, hud_packets::bank_bytes) &&
        id.portrait_count && id.portrait_count < total && id.ordinal < total;
    for (auto &g : p.groups) {
        if (!g.count || g.source.portrait.invocation != id.invocation) continue;
        if (!valid || g.seal != kNoPortraitField || g.retained || g.recording != p.recording || g.gen != SC.gen->id ||
            g.target != portrait_target() || !hud_packets::same_owner(g.source, source) ||
            g.source.reserved != source.reserved || g.source.portrait.portrait_count != id.portrait_count || id.ordinal != g.count) {
            g.count = 0; // never restart this invocation from a repeated Begin
            return;
        }
        g.pieces[g.count++] = *piece;
        return;
    }
    // The source serial is monotonic within an epoch. Remember even a missed
    // Begin or budget refusal so replay cannot reopen it after an upload.
    if (id.invocation <= p.newest) return;
    p.newest = id.invocation;
    if (!valid || id.ordinal) return;
    for (auto &g : p.groups) if (!g.count) {
        g.source = source;
        g.recording = p.recording;
        g.gen = SC.gen->id;
        g.target = portrait_target();
        g.count = 1;
        g.seal = kNoPortraitField;
        g.retained = false;
        g.pieces[0] = *piece;
        return;
    }
}

// Refusals and skipped primitives still spend their source intent. On a
// whole-batch rollback, withdraw any handles previously recorded by the loop.
struct PortraitIntake {
    std::span<const ScenePortrait> tickets;
    std::size_t next = 0;
    bool ordinals_valid, accepted = false;
    const ScenePortrait *at(std::uint32_t i) {
        if (!ordinals_valid) return nullptr;
        while (next < tickets.size() && tickets[next].primitive < i)
            scene_portrait_record(tickets[next++], nullptr);
        return next < tickets.size() && tickets[next].primitive == i ? &tickets[next] : nullptr;
    }
    void admit(const PortraitPiece &piece) { scene_portrait_record(tickets[next++], &piece); }
    ~PortraitIntake() {
        if (!accepted) next = 0;
        while (next < tickets.size()) scene_portrait_record(tickets[next++], nullptr);
    }
};

void scene_portrait_close(bool prepare) {
    using namespace at1;
    auto &p = scene_portraits;
    if (p.closed) return;
    p.closed = true;
    if (prepare && std::any_of(p.groups.begin(),p.groups.end(),[](const auto &g){return g.count;})) {
        // Linearize the bounded CPU choice with reset/disable and the exact
        // display revision. No device operation or wait holds these locks.
        std::scoped_lock lock(hud_packets::mutex, window_ui::display_mutex);
        for (const auto &g : p.groups) {
            const auto &source = g.source;
            if (!g.count || g.count != source.reserved / 2 || g.recording != p.recording ||
                !hud_packets::enabled.load(std::memory_order_relaxed) || source.epoch != hud_packets::epoch.load(std::memory_order_relaxed) ||
                !window_ui::same_display(source.display,window_ui::current_display) || !SC.on) continue;
            // An exact queued copy owns its original wide Gen and projection;
            // SC may already describe the next source at a different extent.
            if (g.seal == kNoPortraitField) {
                if (!SC.widescreen || SC.logical_w != 640) continue;
                if (g.retained ? !scene_portrait_retained(g) :
                    (!SC.valid || !SC.gen || SC.gen->id != g.gen || portrait_target() != g.target)) continue;
            }
            std::size_t last_vertex = 0, last_draw = LV.cursor;
            bool valid = true;
            for (unsigned i = 0; i < g.count && valid; ++i) {
                const auto &h = g.pieces[i];
                valid = h.vertex >= last_vertex && h.vertex + h.x.size() <= LV.vertices.size() &&
                    h.run < LV.runs.size() && h.draw >= last_draw && h.draw < LV.ops.size();
                if (!valid) break;
                const auto owns = [&g](const LOp &op, LOp::Kind kind) { return op.kind == kind && op.g && op.g->id == g.gen; };
                const auto &draw = LV.ops[h.draw];
                const auto &run = LV.runs[h.run];
                valid = owns(draw, LOp::Draw) && (!draw.src || draw.src == draw.g) &&
                    h.run >= draw.run_first && h.run - draw.run_first < draw.run_count && h.vertex >= run.first_vertex &&
                    h.vertex + h.x.size() <= std::size_t(run.first_vertex) + run.vertices;
                if (g.seal != kNoPortraitField)
                    valid &= g.seal > h.draw && g.seal < LV.ops.size() && owns(LV.ops[g.seal], LOp::SceneSeal);
                if (h.phase != kNoPortraitField) {
                    valid &= h.phase < LV.setups.size() && LV.setups[h.phase] == 1u;
                    for (unsigned k = 0; k < h.x.size(); ++k)
                        valid &= std::size_t(LV.vertices[h.vertex+k].si)*kHwSetup + 47 == h.phase;
                }
                if (h.copy != kNoPortraitField)
                    valid &= h.copy >= last_draw && h.copy + 1 == h.draw && owns(LV.ops[h.copy], LOp::Copy) && draw.src == draw.g;
                last_vertex = h.vertex + h.x.size();
                last_draw = h.draw;
            }
            if (!valid) continue;
            const auto phase = std::uint32_t(2 * hud_packets::portrait_dx(source.family)) | 1u;
            for (unsigned i = 0; i < g.count; ++i) {
                const auto &h = g.pieces[i];
                for (unsigned k = 0; k < h.x.size(); ++k) LV.vertices[h.vertex+k].x = h.x[k];
                if (h.phase != kNoPortraitField) LV.setups[h.phase] = phase;
                if (h.copy != kNoPortraitField) std::copy(h.copy_rect.begin(), h.copy_rect.end(), LV.ops[h.copy].rect);
            }
        }
    }
    scene_portrait_discard(PortraitDiscard::All);
}

struct SceneMirrorBatch {
    struct Target {
        Gen *g = nullptr;
        std::uint32_t bp = 0, bw = 0;
        SceneUploadParams params = nullptr;
        std::vector<Rect> regions;
    } targets[3]; // draw target and two independently owned display banks
    bool active = false;
    // Bound CPU intake too; a larger or fragmented group keeps the canonical
    // image. Ordinary 640x448 / 16x16 uploads require only 1120 entries.
    static constexpr std::size_t capacity = 8192;
    bool add(Gen &g, const Rect &r, std::uint32_t bp, std::uint32_t bw, SceneUploadParams params) {
        for (auto &t : targets) {
            if (t.g && t.g != &g) continue;
            if (t.g && (t.bp != bp || t.bw != bw || t.params != params)) return false;
            if (t.regions.size() == capacity) return false;
            t.g = &g; t.bp = bp; t.bw = bw; t.params = params;
            t.regions.push_back(r);
            return true;
        }
        return false;
    }
    void clear() {
        active = false;
        for (auto &t : targets) { t.g = nullptr; t.regions.clear(); }
    }
} scene_mirrors;

// Horizontal runs, then matching vertical runs. Each merge is an exact
// rectangle union; an L shape or a hole must retain the untouched native RGB.
// Sorting also makes row-major and column-major tile producers equivalent.
std::size_t scene_merge_regions(std::span<Rect> regions) {
    auto count = regions.size();
    const auto merge = [&](bool vertical) {
        const auto start = [=](const Rect &r) { return vertical ? r.y0 : r.x0; };
        const auto end = [=](const Rect &r) { return vertical ? r.y1 : r.x1; };
        const auto low = [=](const Rect &r) { return vertical ? r.x0 : r.y0; };
        const auto high = [=](const Rect &r) { return vertical ? r.x1 : r.y1; };
        std::sort(regions.begin(), regions.begin()+count, [&](const Rect &a, const Rect &b) {
            if (low(a) != low(b)) return low(a) < low(b);
            if (high(a) != high(b)) return high(a) < high(b);
            return start(a) < start(b);
        });
        std::size_t out = 0;
        for (const auto r : regions.first(count)) {
            if (out && low(regions[out-1]) == low(r) && high(regions[out-1]) == high(r) &&
                start(r) <= end(regions[out-1]) + 1) regions[out-1] = unite(regions[out-1], r);
            else regions[out++] = r;
        }
        count = out;
    };
    merge(false);
    merge(true);
    return count;
}

void scene_merge_upload_regions(std::vector<Rect> &regions) {
    regions.resize(scene_merge_regions(regions));
}

LOp &push_op(LOp::Kind kind, Gen *g) {
    LV.ops.emplace_back();
    LOp &o = LV.ops.back();
    o.kind = kind;
    o.after = LV.at;
    o.g = g;
    return o;
}

void make_depth(Gen &g) {
    if (g.depth) return;
    auto owner = std::make_shared<SceneDepth>();
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {static_cast<unsigned>(g.w),static_cast<unsigned>(g.h),1};
    td.mipLevelCount = td.sampleCount = 1;
    td.format = WGPUTextureFormat_Depth32Float;
    td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    owner->texture = memlog::new_texture(g_gpu.ctx->device,&td);
    if (owner->texture) owner->view = wgpuTextureCreateView(owner->texture,nullptr);
    g.depth = owner->texture;
    g.depth_view = owner->view;
    g.depth_owner = std::move(owner);
}

std::unique_ptr<Gen> make_gen(int w, int h, std::uint32_t logical_w = 0, std::uint32_t logical_h = 0,
                              bool depth = true, bool optional_color = false) {
    Context &c = *g_gpu.ctx;
    auto g = std::make_unique<Gen>();
    static std::uint64_t ids = 0;
    g->w = w, g->h = h, g->id = ++ids;
    g->logical_w = logical_w; g->logical_h = logical_h; g->scale = c.scale;
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_StorageBinding | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc;
    if (logical_w) td.usage |= WGPUTextureUsage_CopyDst;
    const auto create = [&] {
        g->color = memlog::new_texture(c.device, &td);
        if (g->color) g->color_view = wgpuTextureCreateView(g->color, nullptr);
        if (!g->color_view) return false;
        if (depth) make_depth(*g);
        if (depth && (!g->depth || !g->depth_view)) return false;
        g->view_buf = make_buffer(c, 16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        return g->view_buf != nullptr;
    };
    if (optional_color) {
        SceneAllocationErrors errors(c);
        const bool ready = create();
        if (!errors.finish() || !ready) return {};
    } else if (!create()) return {};
    const float wh[4] = {static_cast<float>(logical_w ? logical_w : w), static_cast<float>(logical_h ? logical_h : h),
                         logical_w ? static_cast<float>(h) : 0.0f, logical_w ? static_cast<float>(c.scale * c.scale) : 0.0f};
    wgpuQueueWriteBuffer(c.queue, g->view_buf, 0, wh, sizeof wh);
    return g;
}

// A present owns color, not the working depth plane. Preserve color only when
// a later writer needs its previous contents; a complete opening clear needs
// no copy. Recorded operations retain the old Gen and their original views.
Gen *writable_scene(Gen *old, bool discard_color = false) try {
    if (!old || old->sealed_color.expired()) return old;
    std::unique_ptr<Gen> *owner = SC.gen.get() == old ? &SC.gen : nullptr;
    for (auto *bank : retained_scenes())
        if (bank->gen.get() == old) owner = &bank->gen;
    if (!owner) return nullptr;
    LV.retired.reserve(LV.retired.size()+1);
    if (!discard_color) LV.ops.reserve(LV.ops.size()+1);
    std::unique_ptr<Gen> next;
    for (auto &spare : LV.recycled) {
        if (spare && spare->sealed_color.expired() && spare->w==old->w && spare->h==old->h &&
            spare->logical_w==old->logical_w && spare->logical_h==old->logical_h && spare->scale==old->scale) {
            next = std::move(spare);
            break;
        }
    }
    if (!next) next = make_gen(old->w,old->h,old->logical_w,old->logical_h,false,true);
    if (!next || !next->color || !next->color_view || !next->view_buf) return nullptr;
    // Source presentation never samples depth. Sharing this still-working
    // plane preserves partial writes without another full-frame transfer.
    next->depth = old->depth;
    next->depth_view = old->depth_view;
    next->depth_owner = old->depth_owner;
    auto *result = next.get();
    if (!discard_color) push_op(LOp::SceneFork,result).src = old;
    LV.retired.push_back(std::move(*owner));
    *owner = std::move(next);
    return result;
} catch (const std::bad_alloc &) { return nullptr; }

void make_shadow(Gen &g) {
    if (g.shadow) return;
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {static_cast<std::uint32_t>(g.w), static_cast<std::uint32_t>(g.h), 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    g.shadow = memlog::new_texture(g_gpu.ctx->device, &td);
    if (g.shadow) g.shadow_view = wgpuTextureCreateView(g.shadow, nullptr);
    if (g.shadow) {
        const auto bytes = static_cast<std::uint64_t>(g.w) * g.h * 4;
        g_scene_shadow_bytes += g.scene_shadow_bytes = bytes;
    }
}

Look pabe_unblended(Look l) {
    l.pabe_pass = 2;
    l.blend = l.alpha_out = l.alpha_two = l.fix = false;
    l.src = kOne; l.dst = kZero; l.op = l.premul = 0;
    return l;
}

bool decodable_of(const std::uint32_t *s) {
    if (!(s[0] & 2u)) return true;
    const std::uint32_t tw = s[15] & 0xFFu, th = s[15] >> 8, mu = (s[7] >> 24) & 3u, mv = (s[7] >> 26) & 3u;
    const auto inside = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) { return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size)); };
    return inside(mu, s[18], tw) && inside(mv, s[19], th);
}

Rect meet(const Rect &a, const Rect &b) {
    Rect r;
    if (inter(a, b)) r.add(std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1));
    return r;
}

std::uint64_t area(const Rect &r) { return r.empty() ? 0 : static_cast<std::uint64_t>(r.x1 - r.x0 + 1) * static_cast<std::uint64_t>(r.y1 - r.y0 + 1); }

bool pipelines_ok(const Look &l, const PipelineSite &site) {
    return pipeline_for(l, false, false, &site) &&
        (l.pabe_pass != 1 || pipeline_for(pabe_unblended(l), false, false, &site)) &&
        (!l.two_pass || pipeline_for(l, true, false, &site)) &&
        (!l.alpha_two || g_dual || pipeline_for(l, false, true, &site));
}

struct UsedTex {
    double u0 = 1e30, u1 = -1e30, v0 = 1e30, v1 = -1e30;
    bool bad = false, any = false;
};

bool used_rect(const std::uint32_t *s, const UsedTex &u, Rect &out) {
    if (u.bad || !u.any || u.u0 > u.u1) return false;
    const auto axis = [](double lo, double hi, std::uint32_t lg, std::uint32_t mode, std::uint32_t region, int &a, int &b) {
        if (mode == 3) return false;
        const int size = 1 << lg;
        a = static_cast<int>(std::floor(lo)) - 1;
        b = static_cast<int>(std::floor(hi)) + 1;
        if (mode == 0) {
            if (a < 0 || b >= size) a = 0, b = size - 1;  // wraps: the whole texture
        } else {
            const int mn = mode == 2 ? static_cast<int>(region & 0xFFFFu) : 0, mx = mode == 2 ? static_cast<int>(region >> 16) : size - 1;
            a = std::clamp(a, mn, mx), b = std::clamp(b, mn, mx);  // clamping is monotone
        }
        return true;
    };
    int ax, bx, ay, by;
    if (!axis(u.u0, u.u1, s[15] & 0xFFu, (s[7] >> 24) & 3u, s[18], ax, bx) || !axis(u.v0, u.v1, s[15] >> 8, (s[7] >> 26) & 3u, s[19], ay, by)) return false;
    out = Rect();
    out.add(ax, ay, bx, by);
    return true;
}

void scene_refuse(const char *reason) {
    scene_party.discard_unsealed_picture();
    SC.feedback_apron = {};
    if (LV.fringe_lifetime != UINT64_MAX) ++LV.fringe_lifetime;
    scene_portrait_discard(PortraitDiscard::Current); // separately owned pictures survive a current-target refusal
    SC.valid = false;
    SC.title_open = SC.classic_title = SC.title_fresh = SC.title_unshown = false;
    SC.classic_overwrite = SC.wide_clear = false;
    SC.reason = reason;
}

Pg scene_pages(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, const Rect &r) {
    Pg p;
    pages_of(bp, bw, psm, r.x0, r.y0, r.x1, r.y1, p);
    if (bp & 31u) p |= (p << 1) | (p >> 511); // a non-page-aligned base straddles pages
    return p;
}

bool scene_indexed_point_sprite(const std::uint32_t *s, const std::uint32_t *r, bool rgba8) {
    constexpr unsigned texture = 2, fixed_uv = 16, bilinear = 16384;
    if (rgba8 || (r[1] & 3u) != 1 || (s[0] & (texture | fixed_uv | bilinear)) != (texture | fixed_uv)) return false;
    switch (s[14]) {
    case 0x13: case 0x14: case 0x1B: case 0x24: case 0x2C: return true;
    default: return false;
    }
}

bool scene_static_sprite_bounds(const std::uint32_t *s, const std::uint32_t *r, bool replacement,
                                const Pg &writes, std::array<std::uint32_t,2> &bounds) {
    if (replacement || !(r[1]&hw::kSceneStaticSprite) ||
        !native_sprite_sampling::unit_texel_centers(s,r,bounds)) return false;
    Rect footprint;
    footprint.add(bounds[0]&65535u,bounds[1]&65535u,bounds[0]>>16,bounds[1]>>16);
    return !(scene_pages(s[12],s[13],s[14],footprint)&writes).any();
}

std::uint32_t scene_point_span(float origin, float size, float uv0, float uv1) {
    const auto texel = [](float uv) { return static_cast<std::uint32_t>(std::floor(uv / 16.0f)); };
    const float begin = std::ceil(std::min(origin, origin + size));
    const float end = std::ceil(std::max(origin, origin + size)) - 1.0f;
    const auto sample = [&](float pixel) { return texel(uv0 + (uv1 - uv0) * ((pixel - origin) / size)); };
    const auto first = sample(begin), last = sample(end);
    return std::min(first, last) | (std::max(first, last) << 16);
}

// Quantize BEFORE hardware interpolation: hwdraw.wgsl adds .001 to its
// interpolants, while canonical gs.wgsl truncates without that bias.
// Refuse non-dyadic varying channels rather than guess division/FMA rounding.
// For power-of-two step
// counts <=8192, byte channels and their dyadic interpolation are exact f32.
bool scene_line_channel(unsigned a, unsigned b, unsigned k, unsigned steps, unsigned &value) {
    const float t=steps ? float(k)/float(steps) : 0.0f;
    const float delta=float(b)-float(a);
    const auto split=[&](float u) { volatile float product=delta*u; return float(a)+product; };
    value=static_cast<unsigned>(split(t));
    if (!k || a==b || !steps || (steps & (steps-1))==0) return true;
    // Non-dyadic t with a varying byte channel can straddle integer truncation
    // under division/FMA choices. Keep canonical coverage rather than assume a
    // vendor-specific error bound. Flat channels remain exact for any count.
    return false;
}

// GS points/lines cover discrete logical cells, never hardware line-list
// diamonds. Textured variants require canonical coverage until their sampling
// contract is established. Near rounding ties CPU and WGSL disagree, so refuse.
bool scene_discrete_shape_ok(const std::uint32_t *s, const std::uint32_t *r) {
    const auto kind = r[1] & 255u;
    if (kind < 2) return true;
    if (kind > 3 || (s[0] & 2u)) return false;
    // The graphics vertex transport stores 24-bit normalized Z. Do not
    // silently clamp a 32-bit line/point into a different depth ordering.
    if ((s[0] & 512u) && (r[24] > s[23] || r[24] > 0xffffffu ||
        (kind == 2 && (double(r[24])+double(f(r[25])) > std::min(s[23],0xffffffu))))) return false;
    if (kind == 3) return true;
    const float x0=f(r[4]), y0=f(r[5]), dx=f(r[6])-x0, dy=f(r[7])-y0;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(dx) || !std::isfinite(dy) ||
        std::abs(x0)>8192 || std::abs(y0)>8192 || std::abs(dx)>8192 || std::abs(dy)>8192 ||
        r[8] != static_cast<unsigned>(std::max(std::abs(dx), std::abs(dy))) || r[8]>8192 ||
        !std::isfinite(f(r[25]))) return false;
    for (unsigned k=0; k<std::max(r[8],1u); ++k) {
        unsigned quantized;
        for (unsigned shift=0;shift<32;shift+=8)
            if (!scene_line_channel((r[12]>>shift)&255u,(r[13]>>shift)&255u,k,r[8],quantized)) return false;
        if ((s[0]&4u) && !scene_line_channel(r[11]&255u,(r[11]>>8)&255u,k,r[8],quantized)) return false;
        const float t=r[8] ? float(k)/float(r[8]) : 0.0f;
        const float x=x0+dx*t, y=y0+dy*t;
        if (std::abs(x-std::floor(x)-0.5f)<0.01f || std::abs(y-std::floor(y)-0.5f)<0.01f) return false;
    }
    return true;
}

void scene_discrete_shape_vertices(const std::uint32_t *r, std::uint32_t si) {
    const auto kind = r[1] & 255u;
    if (kind == 2 || kind == 3) {
        const auto count = kind == 2 ? std::max(r[8],1u) : 1u;
        for (unsigned k=0; k<count; ++k) {
            const float t=kind == 2 && r[8] ? float(k)/float(r[8]) : 0.0f;
            const float x=kind == 2 ? std::round(f(r[4])+(f(r[6])-f(r[4]))*t) : float(static_cast<std::int32_t>(r[4]));
            const float y=kind == 2 ? std::round(f(r[5])+(f(r[7])-f(r[5]))*t) : float(static_cast<std::int32_t>(r[5]));
            const double dz=kind == 2 ? std::floor(f(r[25])*t) : 0.0;
            const double z=std::clamp(double(r[24])+dz,0.0,double(UINT32_MAX));
            const auto v=[&](float vx,float vy) {
                corner(LV.vertices,vx,vy,z,r[12],f(r[15]),f(r[16]),f(r[17]),float(r[11]&255u),si);
                if (kind == 2) {
                    auto &out=LV.vertices.back();
                    unsigned packed=0,channel;
                    for (unsigned shift=0;shift<32;shift+=8) {
                        scene_line_channel((r[12]>>shift)&255u,(r[13]>>shift)&255u,k,r[8],channel);
                        packed |= channel<<shift;
                    }
                    out.r=float(packed&255u);out.g=float((packed>>8)&255u);
                    out.b=float((packed>>16)&255u);out.a=float(packed>>24);
                    out.s=f(r[15])*(1-t)+f(r[18])*t;
                    out.t=f(r[16])*(1-t)+f(r[19])*t;
                    out.q=f(r[17])*(1-t)+f(r[20])*t;
                    scene_line_channel(r[11]&255u,(r[11]>>8)&255u,k,r[8],channel);
                    out.fog=float(channel);
                }
            };
            v(x,y);v(x+1,y);v(x,y+1);v(x+1,y);v(x+1,y+1);v(x,y+1);
        }
        return;
    }
}

void scene_shape_vertices(const std::uint32_t *r, std::uint32_t si) {
    if ((r[1] & 3u) == 0) {
        for (int k = 0; k < 3; ++k) {
            const double dz = k == 0 ? 0.0 : f(r[24 + k]);
            corner(LV.vertices, f(r[4 + 2*k]), f(r[5 + 2*k]), r[24] + dz, r[12+k], f(r[15 + 3*k]), f(r[16 + 3*k]), f(r[17 + 3*k]), float((r[11] >> (8*k)) & 255u), si);
        }
    } else {
        const float x0 = f(r[4]), y0 = f(r[5]), x1 = x0 + f(r[6]), y1 = y0 + f(r[7]);
        const float s0 = f(r[15]), t0 = f(r[16]), s1 = f(r[18]), t1 = f(r[19]), q = f(r[20]), fog = float((r[11] >> 8) & 255u);
        const auto v = [&](float x, float y, float s, float t) { corner(LV.vertices, x, y, r[24], r[13], s, t, q, fog, si); };
        v(x0,y0,s0,t0); v(x1,y0,s1,t0); v(x0,y1,s0,t1);
        v(x1,y0,s1,t0); v(x1,y1,s1,t1); v(x0,y1,s0,t1);
    }
}

bool scene_replacement_payload(std::span<const std::uint32_t> h, std::uint32_t end) {
    if (h.size() != 8) return false;
    if (h[7] == 0x204u)
        return h[1] == 640 && h[2] == 448 && !h[3] && !h[4] && h[5] == 640 && h[6] == 448 &&
               h[0] <= end && 640u*448 <= end-h[0];
    const auto format = h[7] & ~256u;
    if (format < 1 || format > 4 || !h[1] || !h[2] ||
        h[1]>8192 || h[2]>8192 || !h[5] || !h[6] ||
        h[1]%h[5] || h[2]%h[6] || h[3]>2047 || h[4]>2047 || h[0]>end) return false;
    const std::uint64_t words = format == 4 ? std::uint64_t(h[1])*h[2] :
        std::uint64_t((h[1]+3)/4)*((h[2]+3)/4)*(format == 1 ? 2 : 4);
    return words <= end-h[0];
}

// Only an identity point sprite can read the exact owned scene here. No
// downconverted GS shadow, transformed UVs, unknown alias, or cross-target
// ownership is inferred. Each admitted draw snapshots the current PC pixels.
bool scene_identity_feedback(const std::uint32_t *s, const std::uint32_t *r, bool replacement) {
    if (replacement || !SC.valid || !SC.gen || SC.fpsm > 1 ||
        (r[1] & 255u) != 1 || (r[1] & 0x200u) ||
        (s[0] & (2u | 16u | 16384u)) != (2u | 16u) ||
        s[12] != SC.fbp || s[13] != SC.fbw || s[14] != SC.fpsm)
        return false;
    const unsigned tw = s[15] & 255u, th = s[15] >> 8;
    if (tw > 11 || th > 11 || ((s[7] >> 24) & 3u) > 1 || ((s[7] >> 26) & 3u) > 1)
        return false;
    const float x = f(r[4]), y = f(r[5]), w = f(r[6]), h = f(r[7]);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h) ||
        x < 0 || y < 0 || w <= 0 || h <= 0 || x+w > SC.logical_w || y+h > SC.logical_h ||
        x+w > (1u << tw) || y+h > (1u << th)) return false;
    return f(r[15]) == x*16 && f(r[16]) == y*16 &&
           f(r[18]) == (x+w)*16 && f(r[19]) == (y+h)*16;
}

std::int32_t scene_feedback_shift(std::int32_t delta16, std::uint32_t physical, std::uint32_t logical) {
    const std::int64_t den = std::int64_t(logical)*16;
    const std::int64_t num = std::int64_t(delta16)*physical + den/2;
    return static_cast<std::int32_t>(num >= 0 ? num/den : -((-num+den-1)/den));
}

bool scene_translated_feedback(const std::uint32_t *s, const std::uint32_t *r, bool replacement,
                               std::int32_t (&offset)[2]) {
    offset[0] = offset[1] = 0;
    // Ordinary geometry and non-self textures must not copy a primitive.
    if (replacement || (r[1] & 255u) != 1 || (s[0] & (2u|16u|16384u)) != (2u|16u) ||
        s[12] != SC.fbp || s[13] != SC.fbw || s[14] != SC.fpsm) return false;
    if (scene_identity_feedback(s,r,replacement)) return true;
    // Keep the established owner/format/point-sprite gates. Only replace UVs
    // for that predicate; validate the original translated footprint below.
    std::array<std::uint32_t,kPrimWords> identity;
    std::copy_n(r,kPrimWords,identity.begin());
    const float x=f(r[4]),y=f(r[5]),w=f(r[6]),h=f(r[7]);
    const auto bits=[](float v){std::uint32_t u;std::memcpy(&u,&v,4);return u;};
    identity[15]=bits(x*16);identity[16]=bits(y*16);
    identity[18]=bits((x+w)*16);identity[19]=bits((y+h)*16);
    if (!scene_identity_feedback(s,identity.data(),replacement) || SC.width<SC.logical_w || SC.height<SC.logical_h)
        return false;
    const double u=f(r[15]),v=f(r[16]),u1=f(r[18]),v1=f(r[19]);
    const double dx=u-double(x)*16,dy=v-double(y)*16;
    if (!std::isfinite(dx) || !std::isfinite(dy) || std::abs(dx)>32768 || std::abs(dy)>32768 ||
        std::floor(dx)!=dx || std::floor(dy)!=dy || u1-u!=double(w)*16 || v1-v!=double(h)*16)
        return false; // only exact 1/16-texel translation, never scale/rotation
    const unsigned tw=s[15]&255u,th=s[15]>>8;
    // One logical pixel of margin on each translated axis also covers the
    // hardware vertex subpixel grid. Edge clamping/wrapping is not inferred.
    const double mx=dx!=0?16:0,my=dy!=0?16:0;
    if (u<mx || v<my || u1>std::min(SC.logical_w,1u<<tw)*16.0-mx ||
        v1>std::min(SC.logical_h,1u<<th)*16.0-my) return false;
    offset[0]=scene_feedback_shift(static_cast<std::int32_t>(dx),SC.width*(SC.widescreen?3u:1u),SC.logical_w*(SC.widescreen?4u:1u));
    offset[1]=scene_feedback_shift(static_cast<std::int32_t>(dy),SC.height,SC.logical_h);
    return true;
}

// Native bilinear phase is floor(delta * target/logical), not the point
// lane's nearest sample. Admit only exactly representable 8-bit dyadic phases;
// then both ordered lerps fit float's 24-bit mantissa and FMA cannot alter a byte.
bool scene_feedback_phase(std::int32_t delta16, std::uint32_t physical, std::uint32_t logical,
                          std::int32_t &whole, std::uint32_t &phase8) {
    const std::int64_t den=std::int64_t(logical)*16,num=std::int64_t(delta16)*physical;
    const auto q=num>=0?num/den:-((-num+den-1)/den);
    const auto remainder=num-q*den;
    if ((remainder*256)%den) return false;
    whole=static_cast<std::int32_t>(q);phase8=static_cast<std::uint32_t>(remainder*256/den);
    return true;
}

bool scene_bilinear_feedback(const std::uint32_t *s,const std::uint32_t *r,bool replacement,
                             std::int32_t (&offset)[2],std::uint32_t (&phase)[2]) {
    if (replacement || !SC.valid || !SC.gen || (r[1]&255u)!=1 || !(r[1]&0x100u) ||
        (s[0]&(2u|16u|16384u))!=(2u|16u|16384u) ||
        s[12]!=SC.fbp || s[13]!=SC.fbw || s[14]!=SC.fpsm ||
        SC.width<SC.logical_w || SC.height<SC.logical_h) return false;
    // Canonical upscaled sprites cover integer logical cells. Fractional
    // edges would acquire different continuous PC coverage, so keep fallback.
    for (unsigned at:{4u,5u,6u,7u})
        if (!std::isfinite(f(r[at])) || std::floor(f(r[at]))!=f(r[at])) return false;
    // 0x100 is producer proof that SCALE>1 and the source footprint was
    // rendered/pending: canonical sample_upscaled, not whole-GS-texel glow.
    std::array<std::uint32_t,kSetupWords> point;
    std::copy_n(s,kSetupWords,point.begin());point[0]&=~16384u;
    // Canonical shade_at uses centre=.5/S-.5; sample_upscaled then
    // subtracts .5 physical. Together they shift UV-XY by -.5 logical.
    // Validate this actual source footprint, not the point lane's phase.
    std::array<std::uint32_t,kPrimWords> taps;
    std::copy_n(r,kPrimWords,taps.begin());
    const auto bits=[](float v){std::uint32_t u;std::memcpy(&u,&v,4);return u;};
    for(unsigned at:{15u,16u,18u,19u}) taps[at]=bits(f(r[at])-8.0f);
    if (!scene_translated_feedback(point.data(),taps.data(),false,offset)) return false;
    const auto dx=static_cast<std::int32_t>(double(f(taps[15]))-double(f(r[4]))*16);
    const auto dy=static_cast<std::int32_t>(double(f(taps[16]))-double(f(r[5]))*16);
    return scene_feedback_phase(dx,SC.width*(SC.widescreen?3u:1u),SC.logical_w*(SC.widescreen?4u:1u),offset[0],phase[0]) &&
           scene_feedback_phase(dy,SC.height,SC.logical_h,offset[1],phase[1]);
}

// A shadow keeps original physical coordinates. Copy the shifted source
// footprint, not the destination box; unused outside-scene scissor is clipped.
bool scene_feedback_copy(const std::uint32_t (&sc)[4], const std::int32_t (&offset)[2],
                         std::uint32_t (&copy)[4],const std::uint32_t *phase=nullptr) {
    for (unsigned axis=0;axis<2;++axis) {
        const std::int64_t extent=axis?SC.height:SC.width;
        const auto lo=std::clamp<std::int64_t>(std::int64_t(sc[axis])+offset[axis],0,extent);
        const auto hi=std::clamp<std::int64_t>(std::int64_t(sc[axis])+sc[axis+2]+offset[axis]+(phase&&phase[axis]?1:0),0,extent);
        if (hi<=lo) return false;
        copy[axis]=static_cast<std::uint32_t>(lo);copy[axis+2]=static_cast<std::uint32_t>(hi-lo);
    }
    return true;
}

// Bound a sprite's snapshot to its rasterized geometry and scissor. Keep
// one logical-cell envelope and one physical pixel of slack for GS cell
// coverage (feedback only) and hardware subpixel rounding.
bool scene_sprite_destination(const std::uint32_t *r, bool full_surface,
                              const std::uint32_t (&sc)[4], std::uint32_t (&dst)[4], int portrait_dx) {
    for (unsigned axis = 0; axis < 2; ++axis) {
        double lo = std::floor(double(f(r[4 + axis])));
        double hi = std::ceil(double(f(r[4 + axis])) + double(f(r[6 + axis])));
        if (!axis && SC.widescreen && !full_surface) {
            lo = 0.75 * lo + 0.125 * SC.logical_w + portrait_dx;
            hi = 0.75 * hi + 0.125 * SC.logical_w + portrait_dx;
        }
        const auto logical = axis ? SC.logical_h : SC.logical_w;
        const auto physical = axis ? SC.height : SC.width;
        lo = std::max(double(sc[axis]), std::floor(lo * physical / logical) - 1.0);
        hi = std::min(double(sc[axis]) + sc[axis + 2], std::ceil(hi * physical / logical) + 1.0);
        if (hi <= lo) return false; // fully clipped: no snapshot or feedback draw
        dst[axis] = static_cast<std::uint32_t>(lo);
        dst[axis + 2] = static_cast<std::uint32_t>(hi - lo);
    }
    return true;
}

// Real scene feedback is not sampled from a downconverted PC picture. The
// canonical CT24 target does not write the high lane read by AT1's T8H/T4H.
bool scene_texture_ok(const std::uint32_t *s, const std::uint32_t *r, std::span<const std::uint32_t> rgba8,
                      std::span<const std::uint32_t> sprite_bounds) {
    if (!(s[0] & 2u)) return true;
    const bool upper = s[14] == 0x1Bu || s[14] == 0x24u || s[14] == 0x2Cu;
    if (r[1] & 0x200u) return false;
    if (sprite_bounds.size()==2) {
        Rect footprint;
        footprint.add(sprite_bounds[0]&65535u,sprite_bounds[1]&65535u,sprite_bounds[0]>>16,sprite_bounds[1]>>16);
        return !(scene_pages(s[12],s[13],s[14],footprint)&(SC.color_pages|SC.depth_pages)).any();
    }
    if ((r[1] & 0x100u) && !upper) return false;
    UsedTex u;
    const auto vertex = [&](int k, float q) {
        const double x = f(r[15 + 3*k]), y = f(r[16 + 3*k]);
        const double tx = (s[0] & 16u) ? x / 16.0 : x * (1u << (s[15] & 255u)) / q;
        const double ty = (s[0] & 16u) ? y / 16.0 : y * (1u << (s[15] >> 8)) / q;
        if (!std::isfinite(tx) || !std::isfinite(ty) || std::abs(tx) > 1048576 || std::abs(ty) > 1048576) { u.bad = true; return; }
        u.any = true;
        u.u0 = std::min(u.u0, tx); u.u1 = std::max(u.u1, tx);
        u.v0 = std::min(u.v0, ty); u.v1 = std::max(u.v1, ty);
    };
    const bool sprite = (r[1] & 3u) == 1;
    if (!(s[0] & 16u) && !sprite && (f(r[17]) <= 0 || f(r[20]) <= 0 || f(r[23]) <= 0)) u.bad = true;
    const float q = f(r[20]) == 0 ? 1.0f : f(r[20]);
    vertex(0, sprite ? q : f(r[17])); vertex(1, q);
    if (!sprite) vertex(2, f(r[23]));
    if (!rgba8.empty()) {
        // STQ extrema of a triangle with positive Q are bounded by its
        // vertices. Refuse an unknown range and leave headroom for the
        // exact signed origin/scale and wrapping arithmetic in the shader.
        const double sx = double(rgba8[1])/rgba8[5], sy = double(rgba8[2])/rgba8[6];
        const double max_u = std::max(std::abs(u.u0), std::abs(u.u1))*sx;
        const double max_v = std::max(std::abs(u.v0), std::abs(u.v1))*sy;
        if (u.bad || !u.any || max_u > (1 << 28) || max_v > (1 << 28)) return false;
        if (rgba8[7] == 0x204u) return s[14] == 1 && sprite && (s[0] & 16u);
    }
    Rect footprint;
    if (!used_rect(s, u, footprint)) footprint.add(0, 0, (1u << (s[15] & 255u)) - 1, (1u << (s[15] >> 8)) - 1);
    const Pg pages = scene_pages(s[12], s[13], s[14], footprint);
    return !(pages & SC.depth_pages).any() && ((upper && SC.fpsm == 1) || !(pages & SC.color_pages).any());
}

bool scene_material_af(const std::uint32_t *s, const std::uint32_t *r,
                       std::span<const std::uint32_t> replacement, const Pg &batch_writes) {
    // This bit belongs to a shape's vertices, not to its shared setup. UI,
    // feedback and alpha-gated effects keep their authored sampler.
    if ((r[1]&0x7ffu)!=0 || (s[0]&(2u|8u|64u|512u|16384u))!=(2u|512u|16384u) ||
        !((s[7]>>8)&2u)) return false;
    if (!replacement.empty()) return !(replacement[7]&256u); // bounded immutable, not painted2d
    if (!(r[1]&hw::kSceneStaticTexture) || !(s[14]<=2 || s[14]==0x0au)) return false;
    Rect source;
    source.add(0,0,(1u<<(s[15]&255u))-1,(1u<<(s[15]>>8))-1);
    return !(scene_pages(s[12],s[13],s[14],source) & batch_writes).any();
}

// Disjoint direct-color effect targets have been written by the GS commands
// preceding this batch. The PC pass reads their actual subpixels, not a
// sample-zero approximation, before the current GS batch writes anything.
struct SceneEffect {
    std::array<std::uint32_t,kPrimWords> prim;
    float shift[2];
    int lo[2], hi[2]; // GS cell coverage, half-open
};

constexpr auto kNativeCt16Sample = 256u; // setup[41], 64 is indexed sprite cell ownership

bool scene_native_effect_matches(const NativeEffect &source, const std::uint32_t *s) {
    const auto tw = s[15]&255u, th = s[15]>>8;
    return source.view && source.generation && (s[14]==2 || s[14]==0x0au) &&
           source.psm==s[14] && tw<=10 && th<=10 &&
           source.tbp==s[12] && source.tbw && source.tbw==s[13] &&
           source.width==(1u<<tw) && source.height==(1u<<th);
}

bool scene_disjoint_effect(const std::uint32_t *s, const std::uint32_t *r, bool replacement,
                          bool frozen, const Pg &batch_writes, SceneEffect &effect, const char **reason = nullptr) {
    if ((r[1] != 0x101u && r[1] != (1u | hw::kSceneRenderedTexture)) ||
        s[3] > 1u || (s[14] > 2u && s[14] != 0x0au) ||
        (s[0]&(2u|16u|16384u))!=(2u|16u|16384u)) return false;
    const auto refuse = [reason](const char *why) {
        if (reason) *reason = why;
        return false;
    };
    if (replacement) return refuse("disjoint effect has an HD replacement");
    if (frozen) return refuse("disjoint effect in a frozen-snapshot batch");
    if ((s[12]&31u) || s[24]!=~0u) return refuse("disjoint effect source alignment or decode");
    std::copy_n(r,kPrimWords,effect.prim.begin());
    UsedTex u;
    bool near_unit[2]{}, exact[2]{};
    for (unsigned i=0; i<2; ++i) {
        const unsigned lg = i ? s[15]>>8 : s[15]&255u;
        const unsigned mode = (s[7]>>(24u+2u*i))&3u;
        const auto region = s[18+i];
        if (lg>10 || mode==3 || (mode==2 && ((region&65535u)>(region>>16) || (region>>16)>=(1u<<lg))))
            return refuse("disjoint effect wrap or texture window");
        const float origin=f(r[4+i]), extent=f(r[6+i]), end=origin+extent;
        const float first=f(r[15+i])/16.0f, last=f(r[18+i])/16.0f;
        const auto fixed = [](float value, float limit) {
            return std::abs(value)<=limit && std::floor(value*16.0f)==value*16.0f;
        };
        if (!fixed(origin,4096) || !fixed(end,4096) || !fixed(extent,8192) || extent==0 ||
            !fixed(first,2048) || !fixed(last,2048)) return refuse("disjoint effect invalid fixed-point geometry or UVs");
        const auto delta=last-first;
        const double gradient=double(delta)/extent;
        if (std::abs(gradient)>16) return refuse("disjoint effect UV slope");
        near_unit[i]=std::abs(std::abs(delta)-std::abs(extent))<=std::abs(extent)*0.05f;
        exact[i]=std::abs(delta)>=std::abs(extent)*0.999f;

        // GS tests logical cells, not subpixel positions, against fractional
        // edges. Scissor to the corresponding PC samples. Extend the geometry
        // beyond that scissor so raster rounding cannot drop boundary samples,
        // and preserve the original affine UV map at the extended vertices.
        const auto lo=static_cast<int>(std::ceil(std::min(origin,end)));
        const auto hi=static_cast<int>(std::ceil(std::max(origin,end)));
        if (lo>=hi) return refuse("disjoint effect empty logical coverage");
        effect.lo[i]=lo; effect.hi[i]=hi;
        const auto uv = [&](double pos) { return first+(pos-origin)*gradient; };
        const auto store = [&](unsigned word, float value) { std::memcpy(&effect.prim[word],&value,sizeof value); };
        store(4+i,float(lo-1)); store(6+i,float(hi-lo+2));
        store(15+i,float(uv(lo-1)*16)); store(18+i,float(uv(hi+1)*16));
        effect.shift[i]=float(gradient*0.5); // logical PC center minus half a GS pixel
        const auto a=uv(lo-0.5), b=uv(hi-0.5);
        (i ? u.v0 : u.u0)=std::min(a,b);
        (i ? u.v1 : u.u1)=std::max(a,b);
    }
    // Near but not exact copies use a wider tent in the GS, not bilinear
    // filtering between adjacent subpixels. Preserve that path.
    if (near_unit[0] && near_unit[1] && !(exact[0] && exact[1])) return refuse("disjoint effect uses near-copy tent filtering");
    u.any=true;
    Rect footprint;
    if (!used_rect(s,u,footprint)) return refuse("disjoint effect unknown source footprint");
    if ((scene_pages(s[12],s[13],s[14],footprint)&batch_writes).any())
        return refuse("disjoint effect source may alias color or depth writes");
    return true;
}

// Native projection is applied only to owned PC vertices. Original GS
// coordinates, packet bytes, raster scissors and framebuffer pitch stay intact.
float scene_project_x(float x) {
    return SC.widescreen ? at1_scene_visibility::project_x(x,float(SC.logical_w)) : x;
}
std::uint32_t scene_projected_edge(float edge, std::uint32_t size, std::uint32_t logical) {
    const double sample = std::ceil(double(edge)*size/logical - 0.5);
    return static_cast<std::uint32_t>(std::clamp(sample, 0.0, double(size)));
}
std::uint32_t scene_x_edge(float edge) {
    return scene_projected_edge(scene_project_x(edge), SC.width, SC.logical_w);
}
// A whole source viewport is the native world viewport. A smaller explicit
// scissor remains a source-space UI/scene clip and follows the same projection.
bool scene_full_x_scissor(std::uint32_t word) {
    return !(word & 65535u) && (word >> 16) >= SC.logical_w - 1;
}

// Feedback is a copy of the already rendered picture, not new continuous
// artwork. The source sprite covers ceil(X0)..ceil(X1)-1 GS cells even when
// its last vertex stops a fraction before the next cell. Keeping that inset
// as a physical raster edge leaves a line between successive copy strips.
// Only change destination coverage: the feedback shader still reads the
// original native sample (and the admitted translation/filter phase).
void scene_feedback_target_edges(std::size_t begin, const std::uint32_t *r, bool full_surface) {
    const auto edge = [](float at, unsigned pixels, unsigned logical) {
        return float(double(scene_projected_edge(at,pixels,logical))*logical/pixels);
    };
    const auto x_edge = [&](float at) {
        const float cell=std::ceil(at);
        return edge(SC.widescreen && !full_surface ? scene_project_x(cell) : cell,SC.width,SC.logical_w);
    };
    const auto y_edge = [&](float at) {
        return edge(std::ceil(at),SC.height,SC.logical_h);
    };
    const float x0=x_edge(f(r[4])), x1=x_edge(f(r[4])+f(r[6]));
    const float y0=y_edge(f(r[5])), y1=y_edge(f(r[5])+f(r[7]));
    const float xy[6][2]={{x0,y0},{x1,y0},{x0,y1},{x1,y0},{x1,y1},{x0,y1}};
    for (unsigned i=0; i<6; ++i) {
        auto &v=LV.vertices[begin+i];v.x=xy[i][0];v.y=xy[i][1];
    }
}

// First PC sample whose center is on or after a logical scissor edge.
std::uint32_t scene_edge(std::uint32_t edge, std::uint32_t size, std::uint32_t logical) {
    return static_cast<std::uint32_t>((2ull * edge * size + logical - 1) / (2ull * logical));
}

// A discrete GS cell owns a known set of PC sample centers. Put its raster
// edges on integer PC boundaries, not vendor subpixel bins near those centers.
// This is only for discrete cells, never continuous sprites/triangles.
void scene_discrete_target_edges(std::size_t begin, unsigned width, unsigned height,
                                 unsigned logical_w, unsigned logical_h) {
    const auto edge=[](float at,unsigned pixels,unsigned logical) {
        const auto clipped=static_cast<unsigned>(std::clamp(at,0.0f,float(logical)));
        return float(double(scene_edge(clipped,pixels,logical))*logical/pixels);
    };
    for (auto i=begin;i<LV.vertices.size();++i) {
        auto &v=LV.vertices[i];v.x=edge(v.x,width,logical_w);v.y=edge(v.y,height,logical_h);
    }
}

} // namespace live

static void make_scene_canvas_pipeline(Context &ctx) {
    WGPUBindGroupLayoutEntry src = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    src.binding = 0;
    src.visibility = WGPUShaderStage_Compute;
    src.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    src.texture.viewDimension = WGPUTextureViewDimension_2D;
    WGPUBindGroupLayoutEntry dst = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    dst.binding = 1;
    dst.visibility = WGPUShaderStage_Compute;
    dst.storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
    dst.storageTexture.format = WGPUTextureFormat_RGBA8Unorm;
    dst.storageTexture.viewDimension = WGPUTextureViewDimension_2D;
    g_gpu.scene_canvas_layout = make_layout(ctx, {src, dst});
    if (!g_gpu.scene_canvas_layout) return;

    const WGPUBindGroupLayout groups[] = {ctx.layout, g_gpu.scene_canvas_layout};
    auto layout_desc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.bindGroupLayoutCount = std::size(groups);
    layout_desc.bindGroupLayouts = groups;
    const auto layout = wgpuDeviceCreatePipelineLayout(ctx.device, &layout_desc);
    auto source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = sv(ctx.gs_shader);
    auto mod_desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    mod_desc.nextInChain = &source.chain;
    const auto module = wgpuDeviceCreateShaderModule(ctx.device, &mod_desc);
    if (layout && module) {
        auto desc = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        desc.layout = layout;
        desc.compute.module = module;
        desc.compute.entryPoint = sv("pc_scene_canvas");
        auto scale = WGPU_CONSTANT_ENTRY_INIT;
        scale.key = sv("SCALE");
        scale.value = ctx.scale;
        desc.compute.constantCount = 1;
        desc.compute.constants = &scale;
        g_gpu.scene_canvas = wgpuDeviceCreateComputePipeline(ctx.device, &desc);
        desc.compute.entryPoint = sv("pc_owned_sprite_import");
        g_gpu.owned_import = wgpuDeviceCreateComputePipeline(ctx.device, &desc);
        desc.compute.entryPoint = sv("pc_owned_sprite_export");
        g_gpu.owned_export = wgpuDeviceCreateComputePipeline(ctx.device, &desc);
    }
    if (module) wgpuShaderModuleRelease(module);
    if (layout) wgpuPipelineLayoutRelease(layout);
}

// Only GS material states with measured cold misses. Classify them just as admission
// does; neither a parallel PSO builder nor numeric cache keys belong in the profile.
static void prepare_scene_pipelines(bool parallel) {
    enum class Blend : std::uint32_t {
        Opaque, SourceOver = 0x44, AddSource = 0x48, AddFix = 0x68, ReverseSource = 0x42, ReverseFix = 0x62,
    };
    enum class Source { Stock, Rgba8, SnapshotRgba8, LocalizedTitleRgba8 };
    enum class Depth : std::uint32_t { Always = 1, GreaterEqual = 2 };
    enum class WriteZ { Masked, Always, AlphaFailDepthOnly };
    struct Material { Blend blend; Source source; Depth depth; WriteZ write = WriteZ::Masked; };
    static constexpr Material profile[] = {
        {Blend::SourceOver, Source::Stock, Depth::Always},
        {Blend::SourceOver, Source::Rgba8, Depth::Always},
        {Blend::SourceOver, Source::SnapshotRgba8, Depth::Always},
        {Blend::AddSource, Source::Stock, Depth::Always},
        {Blend::AddFix, Source::Stock, Depth::GreaterEqual},      // EE 30529
        {Blend::ReverseSource, Source::Stock, Depth::GreaterEqual}, // DX12 admit 24502
        {Blend::Opaque, Source::Stock, Depth::Always, WriteZ::Always},
        {Blend::SourceOver, Source::Stock, Depth::GreaterEqual, WriteZ::AlphaFailDepthOnly},
        {Blend::ReverseFix, Source::Stock, Depth::GreaterEqual}, // FIX subtractive material; live DX12 cold miss
        {Blend::AddSource, Source::LocalizedTitleRgba8, Depth::Always}, // first localized title sprite
    };
    struct Job { Look look; bool depth_only; std::uint32_t key; };
    std::array<Job, std::size(profile) * 3> jobs{};
    std::size_t count = 0;
    const auto add = [&](const Look &look, bool depth_only) {
        const auto key = pipe_key(look, depth_only, false);
        if (g_gpu.pipelines.contains(key) || std::any_of(jobs.begin(), jobs.begin() + count,
                [key](const Job &j) { return j.key == key; })) return;
        jobs[count++] = {look, depth_only, key};
    };
    for (const auto &m : profile) {
        if (m.source == Source::LocalizedTitleRgba8 && !g_gpu.ctx->localized_title_rgba8) continue;
        std::uint32_t setup[40]{};
        setup[0] = 512u | 2048u; // ZTE, COLCLAMP
        if (m.blend != Blend::Opaque) setup[0] |= 8u; // ABE
        if (m.write == WriteZ::Masked) setup[0] |= 32u; // ZMSK
        setup[3] = 1; setup[6] = 0x31;       // CT24 / Z24
        setup[7] = (static_cast<std::uint32_t>(m.blend) << 12) | (static_cast<std::uint32_t>(m.depth) << 8);
        if (m.write == WriteZ::AlphaFailDepthOnly) {
            setup[0] |= 64u; // ATE
            setup[7] |= (2u << 4) | 5u; // AFAIL=ZB_ONLY, representative GEQUAL alpha test
        }
        setup[9] = 64; // representative FIX; the real value is a per-draw input
        auto look = classify(setup, true);
        if (!look.ok || look.skip) continue;
        look.scene_rgba8 = m.source != Source::Stock;
        if (m.source == Source::SnapshotRgba8) use_gs_source_over(look);
        add(look, false);
        if (look.two_pass) add(look, true);
        if (m.blend == Blend::AddSource && m.source == Source::Stock) {
            look.storage_depth = true;
            add(look, false);
        }
    }
    if (parallel && count > 1) {
        struct Results {
            std::array<WGPURenderPipeline, std::size(profile) * 3> handles{};
            ~Results() { for (auto p : handles) if (p) memlog::del_rpipe(p); }
        } results;
        const auto device = g_gpu.ctx->device;
        // wgpu-native's C scopes are a per-device stack, not per thread.
        // Exactly one owner pushes/pops, outside the entire compile batch.
        // No submit/render consumers exist yet. Reject all results if one
        // descriptor fails validation: these handles may represent errors.
        wgpuDevicePushErrorScope(device, WGPUErrorFilter_OutOfMemory);
        wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
        std::atomic<std::size_t> next{0};
        const auto compile = [&] {
            for (auto i = next.fetch_add(1, std::memory_order_relaxed); i < count;
                 i = next.fetch_add(1, std::memory_order_relaxed)) {
                const auto &j = jobs[i];
                results.handles[i] = build_pipeline(j.look, j.depth_only, false, j.key, nullptr, PipelineUse::StartupBatch);
            }
        };
        const auto start = std::chrono::steady_clock::now();
        unsigned threads = 1;
        std::array<std::thread, 3> workers;
        for (auto &t : workers) {
            try { t = std::thread(compile); ++threads; }
            catch (const std::system_error &) { break; }
        }
        compile();
        for (auto &t : workers) if (t.joinable()) t.join();
        const bool valid = pop_pipeline_error_scope(device);
        const bool memory_ok = pop_pipeline_error_scope(device);
        const bool ready = valid && memory_ok && std::all_of(results.handles.begin(), results.handles.begin() + count,
            [](auto p) { return p != nullptr; });
        std::fprintf(stderr, "[hw-pipeline-startup] batch=%zu workers=%u ms=%.2f result=%s\n",
            count, threads, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
            ready ? "ready" : "retry_serial");
        if (ready) {
            for (std::size_t i = 0; i < count; ++i) {
                if (g_gpu.pipelines.emplace(jobs[i].key, results.handles[i]).second) results.handles[i] = nullptr;
            }
            return;
        }
    }
    for (std::size_t i = 0; i < count; ++i)
        pipeline_for(jobs[i].look, jobs[i].depth_only, false, nullptr, PipelineUse::Startup);
}

static bool init_scene(Context &ctx) {
    using namespace live;
    if (SC.on) return LV.ctx.device == ctx.device;
    LV.ctx = ctx;
    g_gpu.ctx = &LV.ctx;
    g_dual = wgpuDeviceHasFeature(ctx.device, WGPUFeatureName_DualSourceBlending);
    if (!build_layouts(ctx)) return false;
    make_scene_canvas_pipeline(ctx);
    if (!g_gpu.scene_canvas_layout || !g_gpu.scene_canvas) return false;
    LV.dummy_buf = make_buffer(ctx, 256, WGPUBufferUsage_Storage);
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {1, 1, 1};
    td.mipLevelCount = td.sampleCount = 1;
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_StorageBinding;
    LV.dummy_tex = memlog::new_texture(ctx.device, &td);
    LV.dummy_view = wgpuTextureCreateView(LV.dummy_tex, nullptr);
    if (!(LV.dummy_buf && LV.dummy_tex && LV.dummy_view)) return SC.on = false;

    return SC.on = true;
}

bool scene_init(Context &ctx) {
    if (!init_scene(ctx)) return false;
    // A DXC compiler belongs to its creation thread. Same-device batch
    // creation is only opted into by the Vulkan startup owner.
    const bool parallel = ctx.parallel_material_startup && std::thread::hardware_concurrency() >= 4 &&
        os::env("AT1_SERIAL_MATERIAL_STARTUP") != "1";
    prepare_scene_pipelines(parallel);
    return true;
}

bool owned_sprites_init(Context &ctx) {
    return init_scene(ctx) && g_gpu.owned_import && g_gpu.owned_export;
}

bool owned_sprites_ready() {
    using namespace live;
    return SC.on && g_gpu.owned_import && g_gpu.owned_export && LV.owned_lists < 4 &&
        LV.ctx.scale && LV.ctx.scale <= 4;
}

static bool ensure_owned_target(bool depth) {
    using namespace live;
    if (!OT.gen) {
        const auto n = LV.ctx.scale;
        auto gen = make_gen(kOwnedSpriteWidth*n, kOwnedSpriteHeight*n, kOwnedSpriteWidth, kOwnedSpriteHeight,depth);
        if (!gen || !gen->color_view || !gen->view_buf) return false;
        const auto group = [&](WGPUTextureView src, WGPUTextureView dst) {
            WGPUBindGroupEntry bindings[]{WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT};
            bindings[0].textureView = src;
            bindings[1].binding = 1;
            bindings[1].textureView = dst;
            auto desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
            desc.layout = g_gpu.scene_canvas_layout;
            desc.entryCount = std::size(bindings);
            desc.entries = bindings;
            return memlog::new_group(LV.ctx.device,&desc);
        };
        auto in = group(LV.dummy_view,gen->color_view), out = group(gen->color_view,LV.dummy_view);
        if (!in || !out) {
            if (in) memlog::del_group(in);
            if (out) memlog::del_group(out);
            return false;
        }
        OT.gen = std::move(gen);
        OT.import_group = in;
        OT.export_group = out;
    }
    if (depth) make_depth(*OT.gen);
    return !depth || OT.gen->depth_view;
}

bool owned_sprites(const SceneBatch &b, std::uint32_t image, std::uint32_t param,
                   std::array<std::uint32_t,4> rect, bool load_color) {
    using namespace live;
    if (!owned_sprites_ready() || !b.prim_count || b.prim_count > kOwnedSpriteLimit || b.setup_count != 1)
        return false;
    const auto *s = b.setups;
    auto look = classify(s, true);
    look.scene_rgba8 = image != ~0u;
    // Unconditional depth writes (if any) are published with the rectangle.
    look.zwrite = false;
    if (!look.ok || look.skip || look.ztest || look.two_pass || look.pabe_pass ||
        !pipelines_ok(look, {b.frame,LV.at,0,0,b.fbp}) || !ensure_owned_target(true)) return false;
    // Reserve the entire recording before appending any command. One run,
    // one setup, at most one import and one export for all ordered sprites.
    try {
        LV.vertices.reserve(LV.vertices.size()+6u*b.prim_count);
        LV.setups.reserve(LV.setups.size()+kHwSetup);
        LV.runs.reserve(LV.runs.size()+1);
        LV.ops.reserve(LV.ops.size()+3);
    } catch (const std::bad_alloc &) { return false; }
    const auto si = static_cast<std::uint32_t>(LV.setups.size()/kHwSetup);
    LV.setups.resize(LV.setups.size()+kHwSetup,0);
    auto *w = LV.setups.data()+std::size_t(si)*kHwSetup;
    std::copy_n(s,kSetupWords,w);
    w[40] = look.alpha_out;
    w[41] = look.scene_rgba8 ? kOwnedImageLattice : 0u;
    w[42] = image;
    const auto transfer = [&](LOp::Kind kind) {
        auto &op = push_op(kind,OT.gen.get());
        std::copy(rect.begin(),rect.end(),op.rect);
        op.param = param;
    };
    if (load_color) transfer(LOp::OwnedImport);
    auto &draw = push_op(LOp::Draw,OT.gen.get());
    draw.run_first = static_cast<std::uint32_t>(LV.runs.size());
    draw.run_count = 1;
    draw.clear = !load_color;
    auto &run = LV.runs.emplace_back();
    run.first_vertex = static_cast<std::uint32_t>(LV.vertices.size());
    run.look = look;
    const auto n = LV.ctx.scale;
    for (unsigned i=0;i<4;++i) run.scissor[i] = rect[i]*n;
    for (std::uint32_t i=0;i<b.prim_count;++i) scene_shape_vertices(b.prims+i*kPrimWords,si);
    run.vertices = b.prim_count*6u;
    run.shapes = b.prim_count;
    transfer(LOp::OwnedExport);
    ++LV.owned_lists;
    return true;
}

bool owned_surface_strips(std::span<const SurfaceStrip> strips, std::uint32_t first, std::uint32_t after,
                          std::uint32_t param, std::array<std::uint32_t,4> rect) {
    using namespace live;
    const auto n = LV.ctx.scale;
    // Only RGBA8; depth is already resident and is not copied.
    // This does not change the smaller FMV admission budget.
    constexpr auto bytes = 32ull << 20;
    constexpr auto samples_per_submit = 12ull << 20;
    const auto samples = std::uint64_t(rect[2])*rect[3]*n*n;
    if (!SC.on || !n || !g_gpu.owned_import || !g_gpu.owned_export ||
        std::uint64_t(kOwnedSpriteWidth)*kOwnedSpriteHeight*n*n*4 > bytes ||
        strips.empty() || strips.size() > kSurfaceStripLimit ||
        samples > samples_per_submit - LV.strip_samples ||
        rect[0]+rect[2] > kOwnedSpriteWidth || rect[1]+rect[3] > kOwnedSpriteHeight) return false;
    auto look = classify(strips.front().setup,true);
    if (!look.ok || look.skip || look.ztest != 1 || look.zwrite || split_draws(look) || look.mask != 7) return false;
    // GEQUAL is performed against the real ordered Z samples in the shared
    // shader. Import/export only the dirty color rectangle of the list.
    look.ztest = 0;
    look.storage_depth = true;
    if (!pipelines_ok(look,{0,after,0,0,strips.front().setup[1]}) || !ensure_owned_target(false)) return false;
    try {
        LV.vertices.reserve(LV.vertices.size()+6*strips.size());
        LV.setups.reserve(LV.setups.size()+kHwSetup*strips.size());
        LV.runs.reserve(LV.runs.size()+1);
        LV.strip_ops.reserve(LV.strip_ops.size()+3);
        LV.ops.reserve(LV.ops.size()+LV.strip_ops.size()+3);
    } catch (const std::bad_alloc &) { return false; }
    const auto emit = [&](LOp::Kind kind) -> LOp & {
        auto &op = LV.strip_ops.emplace_back();
        op.kind = kind; op.after = after; op.g = OT.gen.get(); op.param = param;
        std::copy(rect.begin(),rect.end(),op.rect);
        return op;
    };
    emit(LOp::OwnedImport).x = first;
    auto &draw = emit(LOp::Draw);
    draw.storage_depth = true;
    draw.run_first = static_cast<std::uint32_t>(LV.runs.size()); draw.run_count = 1;
    auto &run = LV.runs.emplace_back();
    run.first_vertex = static_cast<std::uint32_t>(LV.vertices.size());
    run.look = look;
    for (unsigned i=0;i<4;++i) run.scissor[i] = rect[i]*n;
    for (const auto &[raw,s] : strips) {
        const auto si = static_cast<std::uint32_t>(LV.setups.size()/kHwSetup);
        const auto at = LV.setups.size();
        LV.setups.resize(at+kHwSetup,0);
        auto *w = LV.setups.data()+at;
        std::copy_n(s,kSetupWords,w);
        w[40] = look.alpha_out;
        w[41] = 16u; // disjoint subsample source
        w[42] = raw[24];
        std::array<std::uint32_t,kPrimWords> r;
        std::copy_n(raw,kPrimWords,r.begin());
        for (unsigned i=0;i<2;++i) {
            // Coverage uses the GS cell box; UVs follow the authored
            // fractional stripe. Offset the sample centre, not the edges.
            const auto lo = float((raw[2]>>(16*i))&65535u);
            const auto hi = float(((raw[3]>>(16*i))&65535u)+1u);
            const auto origin = f(raw[4+i]), uv = f(raw[15+i]);
            const auto slope = (f(raw[18+i])-uv)/f(raw[6+i]);
            const auto word = [](float v) { return std::bit_cast<std::uint32_t>(v); };
            r[4+i]=word(lo); r[6+i]=word(hi-lo);
            r[15+i]=word(uv+(lo-origin-0.5f)*slope);
            r[18+i]=word(uv+(hi-origin-0.5f)*slope);
        }
        scene_shape_vertices(r.data(),si);
    }
    run.vertices = static_cast<std::uint32_t>(strips.size()*6);
    run.shapes = static_cast<std::uint32_t>(strips.size());
    emit(LOp::OwnedExport);
    LV.strip_samples += samples;
    return true;
}

bool surface_strip_barrier(std::uint32_t command) {
    using namespace live;
    const auto begin = std::lower_bound(LV.ops.begin(),LV.ops.end(),command,
        [](const LOp &op, unsigned at) { return op.after < at; });
    for (auto i=begin; i!=LV.ops.end() && i->after==command; ++i)
        if (!i->strip_mirror) return true;
    return false;
}

static void scene_reset_work() {
    using namespace live;
    scene_refuse("no full clear");
    SC.triangles = SC.rgba8_draws = SC.sprites = SC.canvases = SC.ct16_effects = 0;
    SC.non_movie_source = false;
    std::fill_n(SC.culprit, 6, 0u);
    SC.boundary = 0;
    SC.scanning_current = false;
    SC.wide_scanout = false;
    SC.classic_scanout = false;
    SC.prepared_back_bank = false;
    SC.selection = nullptr;
}

void scene_reset() {
    authored_scene::invalidate_layout();
#ifdef AT1_NATIVE_MODEL_SHADOW
    live::LV.sealed_authors={};
    if (live::SC.gen) live::SC.gen->authors.barrier();
    for (auto *scene : live::retained_scenes())
        if (scene->gen) scene->gen->authors.barrier();
#endif
    live::scene_party.discard();
    live::scene_portrait_discard(live::PortraitDiscard::All);
    live::scene_mirrors.clear();
    live::SC.completed_aprons.clear();
    for (auto *scene : live::retained_scenes()) scene->invalidate();
    live::SC.last_wide_source = 0;
    live::SC.last_classic_title = 0;
    live::SC.last_classic_gameplay = 0;
    live::SC.classic_raster_source = false;
    scene_reset_work();
}

static bool scene_has_content() {
    using namespace live;
    return SC.triangles || SC.prepared_color() || (SC.classic_raster_source && SC.classic_overwrite) ||
        ((SC.non_movie_source || SC.classic_title) && (SC.sprites || SC.canvases));
}

static void scene_retain_work(bool reusable, bool awaiting_source = false, bool classic_gameplay = false,
                              live::DeferredScene *preferred = nullptr) {
    using namespace live;
    auto *slot = preferred ? preferred : &SD;
    if (reusable && !preferred) {
        // Keep work recorded awaiting this source ahead of older saved color.
        const auto rank = [](const DeferredScene &s) { return std::pair{s.awaiting_source, s.boundary}; };
        slot = rank(SD) <= rank(SD2) ? &SD : &SD2;
        for (auto *scene : retained_scenes())
            if (scene->owned() && scene->fbp == SC.fbp && scene->fbw == SC.fbw) slot = scene;
    }
    // The evicted slot's texture may immediately become SC.gen again. Its
    // old retained proof cannot follow it into that new use of the storage.
    scene_portrait_forget_retained(*slot);
    for(auto &g:scene_party.groups) if(g.count && g.seal==no_party_field) {
        if(g.retained && slot->gen && g.gen==slot->gen->id) g.discard();
        else if(!g.retained && reusable && awaiting_source && SC.widescreen && SC.gen &&
                g.gen==SC.gen->id && g.target==portrait_target()) g.retained=true;
    }
    if (reusable && SC.widescreen && SC.logical_w == 640 && SC.gen &&
        (awaiting_source || (SC.non_movie_source && SC.boundary))) {
        for (auto &g : scene_portraits.groups)
            if (g.count && g.count == g.source.reserved / 2 && !g.retained &&
                g.seal == kNoPortraitField && g.gen == SC.gen->id && g.target == portrait_target())
                g.retained = true;
    }
    // Earlier SceneSeal ops retain the same texture address. Future
    // clears/writes are encoded after those copies, in command order.
    SC.gen.swap(slot->gen);
    slot->color_pages = SC.color_pages;
    slot->depth = SC.depth;
    slot->depth_pages = SC.depth_pages;
    slot->boundary = SC.boundary;
    slot->awaiting_source = awaiting_source;
    slot->fbp = SC.fbp; slot->fbw = SC.fbw; slot->fpsm = SC.fpsm;
    slot->zbp = SC.zbp; slot->zpsm = SC.zpsm;
    slot->triangles = SC.triangles; slot->rgba8_draws = SC.rgba8_draws;
    slot->sprites = SC.sprites; slot->canvases = SC.canvases;
    slot->ct16_effects = SC.ct16_effects;
    slot->non_movie_source = SC.non_movie_source;
    slot->classic_title = SC.classic_title;
    slot->title_fresh = SC.title_fresh;
    slot->title_unshown = SC.title_unshown;
    slot->classic_gameplay = classic_gameplay;
    slot->classic_overwrite = SC.classic_raster_source && SC.classic_overwrite;
    slot->prepared_color = SC.prepared_color();
    slot->wide_clear = SC.wide_clear;
}

// Reactivate the actual still-owned color bank at the writer's ordered
// frontier. No screen copy, temporal hold or extra draw. Depth-dependent
// work may resume only with a current exact depth lease. Old seal commands
// retain their Gen; writable_scene will fork RGB if a present leases it.
static live::DeferredScene *scene_retained_target(SceneColorTarget color,std::uint32_t zbp,std::uint32_t zpsm,
                                                  bool needs_depth) {
    using namespace live;
    if (!SC.widescreen || SC.selection || LV.fringe_prepared || LV.cursor) return nullptr;
    DeferredScene *target=nullptr;
    for (auto *bank:retained_scenes()) {
        if (!bank->owned() || !bank->gen ||
            color!=SceneColorTarget{bank->fbp,bank->fbw,bank->fpsm} ||
            bank->gen->w!=int(SC.width) || bank->gen->h!=int(SC.height) ||
            bank->gen->logical_w!=SC.logical_w || bank->gen->logical_h!=SC.logical_h ||
            bank->gen->scale!=LV.ctx.scale) continue;
        // A live pair is always disjoint; arbitrary overlaps are not a
        // bank flip. The ordinary compatibility alias handling remains.
        if (SC.valid && (SC.color_pages & bank->color_pages).any()) continue;
        if (needs_depth && (!bank->depth || !same_depth_layout(*bank,color.bw,zbp,zpsm) ||
                            !bank->gen->depth_owner || !bank->gen->depth_view ||
                            (bank->color_pages & bank->depth_pages).any() ||
                            (SC.valid && (SC.color_pages & bank->depth_pages).any()))) continue;
        if (!target || target->boundary<bank->boundary) target=bank;
    }
    return target;
}
static bool scene_resume_retained(SceneColorTarget color,std::uint32_t zbp,std::uint32_t zpsm,bool needs_depth) {
    using namespace live;
    auto *target=scene_retained_target(color,zbp,zpsm,needs_depth);
    if (!target) return false;
    // Allocate before moving any owners in the invalid-current case.
    if (!SC.valid && SC.gen) LV.retired.reserve(LV.retired.size()+1);
    auto next=std::move(*target);
    target->invalidate();
    if (SC.valid && SC.gen) {
        scene_retain_work(true,true,false,target);
        scene_portrait_discard(PortraitDiscard::Current);
        scene_party.discard_unsealed_picture();
    } else if (SC.gen) {
        LV.retired.push_back(std::move(SC.gen));
    }
    SC.gen=std::move(next.gen);
    SC.fbp=next.fbp; SC.fbw=next.fbw; SC.fpsm=next.fpsm;
    SC.zbp=next.zbp; SC.zpsm=next.zpsm;
    SC.color_pages=next.color_pages; SC.depth_pages=next.depth_pages;
    SC.depth=next.depth; SC.valid=true;
    SC.triangles=next.triangles; SC.sprites=next.sprites; SC.canvases=next.canvases;
    SC.rgba8_draws=next.rgba8_draws; SC.ct16_effects=next.ct16_effects;
    SC.non_movie_source=next.non_movie_source; SC.boundary=next.boundary;
    SC.wide_clear=next.wide_clear; SC.prepared_back_bank=true;
    SC.title_open=SC.classic_title=SC.title_fresh=SC.title_unshown=SC.classic_overwrite=false;
    SC.feedback_apron={};
    if (LV.fringe_lifetime!=UINT64_MAX) ++LV.fringe_lifetime;
    for (auto &group:scene_portraits.groups)
        if (group.count && group.retained && group.gen==SC.gen->id &&
            group.target==portrait_target()) group.retained=false;
    for (auto &group:scene_party.groups)
        if (group.count && group.retained && group.gen==SC.gen->id &&
            group.target==portrait_target()) group.retained=false;
    return true;
}

void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h, bool widescreen) {
    using namespace live;
    if (SC.width != width || SC.height != height || SC.logical_w != logical_w || SC.logical_h != logical_h || SC.widescreen != widescreen) {
        authored_scene::invalidate_layout();
        // Only a queued copy can outlive this extent: its old Gen stays in
        // LV.retired through encoding and is never used for the next source.
        scene_portrait_discard(PortraitDiscard::Unsealed);
        scene_party.discard_unsealed_picture(true);
        if (SC.gen) LV.retired.push_back(std::move(SC.gen));
        for (auto *scene : retained_scenes()) {
            if (scene->gen) LV.retired.push_back(std::move(scene->gen));
            scene->invalidate();
        }
        SC.width = width; SC.height = height; SC.logical_w = logical_w; SC.logical_h = logical_h; SC.widescreen = widescreen;
        SC.last_wide_source = 0;
        SC.last_classic_title = 0;
        SC.last_classic_gameplay = 0;
        SC.classic_raster_source = false;
    } else {
        // A source can scan one bank while the other is still being built.
        // Keep proven color banks and the active bank's working depth.
        const bool gameplay = SC.last_classic_gameplay && SC.last_classic_gameplay == SC.boundary;
        const bool working_classic_bank = gameplay && SC.classic_bank(SC.fbp, SC.fbw, SC.fpsm);
        const bool working_wide_depth = SC.wide_scanout && SC.depth;
        const bool reusable = SC.wide_scanout || SC.classic_scanout || gameplay;
        if (!reusable) for (auto *scene : retained_scenes()) scene->invalidate();
        if (SC.gen && SC.valid && SC.boundary && (reusable || !SC.scanning_current)) {
            if (reusable && !SC.scanning_current && SC.selection && SC.selection != SC.gen.get() &&
                (SC.prepared_back_bank || working_wide_depth || !scene_has_content() || working_classic_bank) &&
                (!gameplay || working_classic_bank)) {
                // The other bank still owns scanout. Keep the initialized
                // color AND depth for ordered work on this prepared bank,
                // even if it opened after the previous seal, with no switch
                // from active work. A first batch is not the end of the bank:
                // a color-only snapshot here would lose later draws and Z tests.
                SC.prepared_back_bank = true;
                SC.selection = nullptr;
                return;
            }
            // A solid clear can be presented or retained as known color, but
            // is not detail evidence that the *other*, still-working bank is
            // finished. Leave it out of the handoff decision above.
            if (scene_has_content() || (SC.wide_scanout && SC.wide_clear))
                scene_retain_work(reusable, false, working_classic_bank && SC.triangles);
        }
    }
    scene_reset_work();
}

namespace live {
// CT24's 64x32 page swizzle repeats each page. Only mirror complete-row
// chunks with an unwrapped, page-aligned base and the full packed RGB source.
Rect scene_ct24_upload(const std::uint32_t *u) {
    constexpr std::uint32_t max_pages = 512;
    if ((u[0] & 31u) || !u[1] || u[1] > 63 || u[2] != 1 ||
        u[3] >= u[1]*64u || u[4] >= 2048 || !u[5] || u[5] > 64 ||
        !u[7] || u[6] % u[5] || u[7] % u[5] || u[7] / u[5] > 64 ||
        (u[10] & 0x7fffffffu) != 24) return {};
    const auto x1 = u[3] + u[5] - 1;
    const std::uint64_t y0 = std::uint64_t(u[4]) + u[6] / u[5];
    const auto y1 = y0 + u[7] / u[5] - 1;
    if (x1 >= std::min(u[1]*64u, 2048u) || y1 >= 2048 ||
        u[0] / 32 + x1 / 64 + (y1 / 32) * u[1] >= max_pages) return {};
    Rect r;
    r.add(int(u[3]), int(y0), int(x1), int(y1));
    return r;
}

bool scene_mirror_upload(Gen &g, const Rect &rect, const std::uint32_t *u,
                         std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, SceneUploadParams params);
} // namespace live

void scene_writer(std::uint64_t lo, std::uint64_t hi, std::uint32_t psm, const std::uint32_t *upload,
                  SceneUploadParams params) {
    using namespace live;
    if (hi > lo) SC.feedback_apron = {};
    if (hi <= lo || (!SC.valid && !SD.owned() && !SD2.owned())) return;
    const Rect rect = upload && params && psm == 1 ? scene_ct24_upload(upload) : Rect{};
    const Pg writes = rect.empty() ? pages_bytes(lo, hi) : scene_pages(upload[0], upload[1], psm, rect);
    // gs.wgsl::locate + store only change bits 24..31 in these three
    // indexed formats, independently of pitch/swizzle/wrapping. CT24 owns
    // bits 0..23; later indexed sampling still reads the actual GS VRAM in
    // command order. CT32 and any live depth remain conservative.
    const bool upper = psm == 0x1bu || psm == 0x24u || psm == 0x2cu;
    const auto colour_conflict = [&](std::uint32_t colour_psm, const Pg &colour) {
        return !(upper && colour_psm == 1) && (writes & colour).any();
    };
    invalidate_retained_depth(writes);
    bool mirror_exhausted = false;
    const auto mirror = [&](Gen *g, std::uint32_t bp, std::uint32_t bw, std::uint32_t fmt) {
        if (rect.empty() || !g || fmt != 1) return false;
        if (!scene_mirrors.active && LV.ct24_mirrors >= kSceneCt24MirrorLimit) {
            mirror_exhausted = true;
            return false; // invalidate the shadow, not the original GS upload
        }
        if (!scene_mirror_upload(*g, rect, upload, bp, bw, fmt, params)) return false;
        if (!scene_mirrors.active) ++LV.ct24_mirrors;
        return true;
    };
    for (auto *scene : retained_scenes()) if (scene->owned() && colour_conflict(scene->fpsm, scene->color_pages)) {
        scene_portrait_forget_retained(*scene);
        if (!mirror(scene->gen.get(), scene->fbp, scene->fbw, scene->fpsm)) scene->invalidate();
    }
    if (SC.valid && (writes & SC.depth_pages).any()) {
        SC.depth=false;
        if (LV.fringe_lifetime!=UINT64_MAX) ++LV.fringe_lifetime;
    }
    if (SC.valid && colour_conflict(SC.fpsm,SC.color_pages) &&
        !mirror(SC.gen.get(), SC.fbp, SC.fbw, SC.fpsm)) {
        SC.culprit[0] = static_cast<std::uint32_t>(lo);
        SC.culprit[1] = static_cast<std::uint32_t>(hi);
        SC.culprit[2] = psm;
        SC.culprit[3] = SC.fbp;
        SC.culprit[4] = SC.fpsm;
        SC.culprit[5] = SC.depth ? SC.zpsm : ~0u;
        if (upload) {
            // Each pair fits in 16 bits except the first index / pixel count,
            // which may span an entire 4095 x 4095 transfer. Do not truncate.
            SC.culprit[0] = upload[0] | (upload[1] << 16);
            SC.culprit[2] = upload[2] | (upload[5] << 16);
            SC.culprit[1] = upload[3] | (upload[4] << 16);
            SC.culprit[3] = upload[6];
            SC.culprit[4] = upload[7];
            SC.culprit[5] = SC.fbp | (SC.fbw << 16) | (SC.fpsm << 24);
        }
        scene_refuse(mirror_exhausted ? "CT24 mirror budget" : upload ? "local-memory upload" : "local-memory write");
    }
}

void scene_audit_wide_refusal(WideRefusal stage, const char *reason, std::uint64_t ingress_frame,
                              std::uint32_t command, const std::array<std::uint32_t,5> &requested) {
    using namespace live;
    // At most the first refusal at each stage per audited ingress frame.
    // A projected draw can be processed before the display source is sealed.
    // Neither the ingress frame nor this queue cursor identifies a present.
    static std::array<std::uint64_t,3> last{};
    const auto i = static_cast<std::size_t>(stage);
    if (last[i] == ingress_frame) return;
    last[i] = ingress_frame;
    constexpr const char *stages[] = {"visibility", "owner", "scene"};
    std::fprintf(stderr,"[at1-wide-refusal] ingress=%llu command=%u stage=%s reason=%s requested=%x/%u/%02x,%x/%02x working=%x/%u/%02x,%x/%02x valid=%u wide=%u depth=%u gen=%llu boundary=%llu\n",
        static_cast<unsigned long long>(ingress_frame),command,stages[i],reason,
        requested[0],requested[1],requested[2],requested[3],requested[4],
        SC.fbp,SC.fbw,SC.fpsm,SC.zbp,SC.zpsm,unsigned(SC.valid),unsigned(SC.widescreen),unsigned(SC.depth),
        static_cast<unsigned long long>(SC.gen ? SC.gen->id : 0),static_cast<unsigned long long>(SC.boundary));
}

bool scene_unclipped_visible(const std::uint32_t *s, const std::uint32_t *r, int portrait_dx,
                             const char **refusal) {
    using namespace live;
    const auto reject = [&](const char *reason) {
        if (refusal) *refusal = reason;
        return false;
    };
    if (!SC.on || !SC.widescreen || !SC.width || !SC.height || !SC.logical_w || !SC.logical_h)
        return reject("no wide extent");
    if (s[2]*64u != SC.logical_w || s[3] > 1) return reject("target layout");
    if (!scene_full_x_scissor(s[10])) return reject("non-full horizontal scissor");
    const auto kind = r[1] & 3u;
    float left, right, top, bottom;
    if (kind == 0) {
        left = std::min({f(r[4]),f(r[6]),f(r[8])}); right = std::max({f(r[4]),f(r[6]),f(r[8])});
        top = std::min({f(r[5]),f(r[7]),f(r[9])}); bottom = std::max({f(r[5]),f(r[7]),f(r[9])});
    } else if (kind == 1) {
        left = std::min(f(r[4]),f(r[4])+f(r[6])); right = std::max(f(r[4]),f(r[4])+f(r[6]));
        top = std::min(f(r[5]),f(r[5])+f(r[7])); bottom = std::max(f(r[5]),f(r[5])+f(r[7]));
    } else return reject("unsupported primitive"); // discrete cells need no world-frustum extension
    const float clip_top = float(s[11] & 65535u), clip_bottom = float((s[11] >> 16) + 1u);
    if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(top) || !std::isfinite(bottom) ||
        !(left < right && top < bottom)) return reject("invalid projected bounds");
    if (!(scene_project_x(right)+portrait_dx > 0 && scene_project_x(left)+portrait_dx < SC.logical_w &&
          bottom > std::max(0.0f,clip_top) && top < std::min(float(SC.logical_h),clip_bottom)))
        return reject("outside native aperture");
    return true;
}

static std::array<std::uint32_t,5> fringe_target_of(const std::uint32_t *s) {
    return {s[1],s[2],s[3],s[5],s[6]};
}

FringePosition scene_fringe_position(const FringeMaterial &material, const std::uint32_t *prefix_setup) {
    using namespace live;
    if (!material.ready || !material.owner || !material.revision || !SC.on || !SC.gen || !SC.widescreen ||
        (SC.valid && !SC.depth) || (!SC.valid && !prefix_setup) || !SC.gen->color || !SC.gen->depth || !SC.gen->color_view || !SC.gen->depth_view ||
        LV.fringe_lifetime == UINT64_MAX || LV.fringe_prepared || LV.cursor || SC.selection ||
        (!LV.ops.empty() && LV.ops.back().after > LV.at)) return {};
    if (!writable_scene(SC.gen.get(),!SC.valid)) return {};
    // Invalid SC owns no picture: only name the kept storage and the exact
    // planes seen in the original batch, not SC's stale framebuffer fields.
    return {material,LV.fringe_lifetime,SC.gen->id,LV.render_gen,
        SC.valid ? std::array{SC.fbp,SC.fbw,SC.fpsm,SC.zbp,SC.zpsm} : fringe_target_of(prefix_setup),
        {SC.width,SC.height,SC.logical_w,SC.logical_h},SC.gen->color,SC.gen->depth,SC.gen->color_view,SC.gen->depth_view,
        SC.valid ? 0 : LV.ops.size(),!SC.valid};
}

static bool preflight_fringe(const SceneBatch &batch, const Rect &bounds, Look &look) {
    using namespace live;
    const auto &c = batch.fringe->candidate;
    const auto &current = c.current;
    const auto *s = c.setup.data(), *r = c.primitive.data();
    const auto tex0 = current.tex0;
    const auto cbp = static_cast<std::uint32_t>((tex0 >> 37) & 0x3fffu);
    const auto tw = static_cast<unsigned>((tex0 >> 26) & 15u), th = static_cast<unsigned>((tex0 >> 30) & 15u);
    // Plain FST MODULATE, base level, 4HL/CSM1/CT32/CSA0, ordinary COLCLAMP
    // and ABE. A larger alpha must use a separately supported GS blend path.
    constexpr unsigned required = 2u | 8u | 16u | 2048u | 8192u | 16384u;
    if (SC.fpsm != 1 || SC.logical_w != 640 || SC.logical_h != 448 || r[0] || r[1] != 1 ||
        !SC.depth || s[1] != SC.fbp || s[2] != SC.fbw || s[3] != SC.fpsm || s[5] != SC.zbp || s[6] != SC.zpsm ||
        (s[0] & required) != required || (s[0] & (1024u | 4096u)) || (s[7] & 0xfff00000u) != (5u << 24) ||
        ((s[7] >> 12) & 255u) != 0x44u || s[10] != (639u << 16) || s[11] != (447u << 16) ||
        ((current.tex1 >> 2) & 7u) || ((current.tex1 >> 5) & 15u) != 3u ||
        current.alpha_max > 128 || (r[13] >> 24) > 128 || r[24] > s[23] ||
        r[17] || r[20] != std::bit_cast<std::uint32_t>(1.0f) ||
        (tex0 >> 51) != (1u << 10) || ((tex0 >> 20) & 63u) != 0x24 || ((tex0 >> 34) & 7u) != 1u ||
        s[12] != (tex0 & 0x3fffu) || !s[13] || s[13] != ((tex0 >> 14) & 63u) || s[14] != 0x24 ||
        tw > 10 || th > 10 || s[15] != (tw | th << 8) || s[16] || s[17]) return false;
    // Check the actual Fmt the shader will use, not just its TEX0 projection.
    if ((1u << tw) > s[13]*64u || s[25] != s[12]*256u || s[26] != s[13] || s[27] ||
        s[28] != (6u | 5u << 4 | 24u << 11) || s[29] != 15u) return false;
    if (!(f(r[6]) > 0) || !(f(r[7]) > 0) || f(r[4]) + f(r[6]) > 0 || f(r[5]) < 0 ||
        f(r[5]) + f(r[7]) > SC.logical_h || !scene_unclipped_visible(s, r)) return false;
    for (const auto i : {15u,16u,18u,19u}) if (!std::isfinite(f(r[i])) || f(r[i]) < 0 || f(r[i]) > 16383) return false;

    // Conservative: the complete base-level view and the 16 actual CSM1
    // words must not alias either plane of the owned native target. The
    // command owner additionally certifies any queued writes outside it.
    Rect source, palette;
    source.add(0,0,(1u << tw)-1,(1u << th)-1);
    palette.add(0,0,7,1);
    const Pg reads = scene_pages(s[12],s[13],s[14],source) | scene_pages(cbp,1,0,palette);
    Pg writes = SC.color_pages | SC.depth_pages | scene_pages(batch.fbp,batch.fbw,batch.fpsm,bounds);
    if (batch.zwrite) writes |= scene_pages(batch.zbp,batch.fbw,batch.zpsm,bounds);
    if ((reads & writes).any()) return false;
    look = classify(s, decodable_of(s));
    return look.ok && !look.skip && look.blend && !look.gs_source_over;
}

static bool fringe_pipelines_ready(const Look &look) {
    // A miss is optional. Do not build/poll a pipeline or cache a failure
    // on the ordinary draw path; a preceding shape or the neighbour can
    // have already supplied these pipeline keys through normal admission.
    const auto ready = [](const Look &l, bool depth, bool alpha) {
        const auto it = g_gpu.pipelines.find(pipe_key(l,depth,alpha));
        return it != g_gpu.pipelines.end() && it->second;
    };
    return ready(look,false,false) && (look.pabe_pass != 1 || ready(live::pabe_unblended(look),false,false)) &&
        (!look.two_pass || ready(look,true,false)) && (!look.alpha_two || g_dual || ready(look,false,true));
}

static bool append_fringe(const FringeCandidate &c, const Look &look) {
    using namespace live;
    const auto si = static_cast<std::uint32_t>(LV.setups.size() / kHwSetup);
    if (si >= 0x7fffffffu || LV.vertices.size() > UINT32_MAX-6 || LV.runs.size() >= UINT32_MAX ||
        !fringe_pipelines_ready(look)) return false;
    Run run;
    try {
        LV.setups.reserve(LV.setups.size()+kHwSetup);
        LV.vertices.reserve(LV.vertices.size()+6);
        LV.runs.reserve(LV.runs.size()+1);
    } catch (const std::bad_alloc &) { return false; } // not part of ordinary batch admission
    // A distinct run keeps the original order even if the next shape has
    // the same pipeline. The enclosing Draw and canonical raster are not split.
    LV.setups.resize(LV.setups.size() + kHwSetup, 0);
    auto *w = LV.setups.data() + std::size_t(si) * kHwSetup;
    std::copy(c.setup.begin(), c.setup.end(), w);
    w[22] = 0; // the fragment shader must not borrow a canonical CLUT slot
    w[40] = look.alpha_out ? 1u : 0u;
    w[41] = 128u; // read-only CSM1 CT32 source; only set in native setup
    w[44] = static_cast<std::uint32_t>((c.current.tex0 >> 37) & 0x3fffu);
    const auto first = static_cast<std::uint32_t>(LV.vertices.size());
    scene_shape_vertices(c.primitive.data(), si);
    for (auto i = first; i < LV.vertices.size(); ++i) LV.vertices[i].x = scene_project_x(LV.vertices[i].x);
    run.look = look;
    run.scissor[2] = SC.width;
    run.scissor[3] = SC.height;
    run.first_vertex = first;
    run.vertices = 6;
    run.shapes = 1;
    LV.runs.push_back(std::move(run));
    return true;
}

namespace live {
LOp *scene_canvas_op(Gen &original, std::uint32_t x0, std::uint32_t y0, std::uint32_t width, std::uint32_t height) {
    auto *target = writable_scene(&original);
    if (!target) return nullptr;
    auto &g = *target;
    auto &ctx = LV.ctx;
    if (width > SC.canvas_w || height > SC.canvas_h) {
        auto td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {std::max(width, SC.canvas_w), std::max(height, SC.canvas_h), 1};
        td.mipLevelCount = td.sampleCount = 1;
        td.format = WGPUTextureFormat_RGBA8Unorm;
        td.usage = WGPUTextureUsage_StorageBinding | WGPUTextureUsage_CopySrc;
        SceneAllocationErrors errors(ctx);
        const auto scratch = memlog::new_texture(ctx.device, &td);
        const auto view = scratch ? wgpuTextureCreateView(scratch, nullptr) : nullptr;
        if (!errors.finish() || !view) {
            if (view) wgpuTextureViewRelease(view);
            if (scratch) memlog::del_texture(scratch);
            return nullptr;
        }
        if (SC.canvas_view) wgpuTextureViewRelease(SC.canvas_view);
        if (SC.canvas_scratch) memlog::del_texture(SC.canvas_scratch);
        SC.canvas_scratch = scratch;
        SC.canvas_view = view;
        SC.canvas_w = td.size.width;
        SC.canvas_h = td.size.height;
    }
    // A pending op owns the previous scratch if a later edit grows it.
    WGPUBindGroupEntry entries[] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].binding = 0;
    entries[0].textureView = g.color_view;
    entries[1].binding = 1;
    entries[1].textureView = SC.canvas_view;
    auto desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout = g_gpu.scene_canvas_layout;
    desc.entryCount = std::size(entries);
    desc.entries = entries;
    const auto group = memlog::new_group(ctx.device, &desc);
    if (!group) return nullptr;

    auto &op = push_op(LOp::SceneCanvas, &g);
    op.rect[0] = x0;
    op.rect[1] = y0;
    op.rect[2] = width;
    op.rect[3] = height;
    op.canvas_group = group;
    wgpuTextureAddRef(SC.canvas_scratch);
    op.canvas_scratch = SC.canvas_scratch;
    return &op;
}

// Rebase whole rows of pages without changing their swizzled byte addresses:
// e.g. (BP=0,Y=448) aliases (BP=0x1180,Y=0) at pitch 640.
Rect scene_upload_rebase(Rect r, const std::uint32_t *u, std::uint32_t bp, std::uint32_t bw,
                         std::uint32_t psm, std::uint32_t logical_w, std::uint32_t logical_h) {
    if (psm != 1 || bw != u[1] || (bp & 31u) || bw*64u != logical_w) return {};
    const int delta_pages = int(bp / 32) - int(u[0] / 32);
    if (delta_pages % int(bw)) return {};
    const int delta_y = delta_pages / int(bw) * 32;
    r.y0 -= delta_y;
    r.y1 -= delta_y;
    return r.y0 >= 0 && r.y1 < int(logical_h) ? r : Rect{};
}

bool scene_mirror_upload(Gen &g, const Rect &rect, const std::uint32_t *u,
                         std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, SceneUploadParams params) {
    const Rect r = scene_upload_rebase(rect,u,bp,bw,psm,SC.logical_w,SC.logical_h);
    if (r.empty() || !g_gpu.scene_canvas) return false;
    if (scene_mirrors.active) return scene_mirrors.add(g, r, bp, bw, params);
    const auto x0 = scene_x_edge(float(r.x0)), x1 = scene_x_edge(float(r.x1 + 1));
    const auto y0 = scene_edge(r.y0, SC.height, SC.logical_h), y1 = scene_edge(r.y1 + 1, SC.height, SC.logical_h);
    if (x1 <= x0 || y1 <= y0) return true; // no native sample is inside the upload
    auto *op = scene_canvas_op(g, x0, y0, x1 - x0, y1 - y0);
    if (!op) return false;
    op->param = params({bp, bw, std::uint32_t(r.x0), std::uint32_t(r.y0), u[5], u[7]/u[5],
        u[8], u[9], u[10], 0, 0, 1, 0, 0, 0, 0, 0,
        SC.logical_w, SC.logical_h, x0, y0, x1 - x0, y1 - y0, std::uint32_t(SC.widescreen), 1});
    return true;
}
} // namespace live

void scene_begin_uploads() {
    live::scene_mirrors.clear();
    live::scene_mirrors.active = true;
}

void scene_end_uploads() {
    using namespace live;
    scene_mirrors.active = false;
    for (auto &t : scene_mirrors.targets) {
        if (!t.g) continue;
        const bool current = SC.valid && SC.gen.get() == t.g;
        DeferredScene *bank = nullptr;
        for (auto *scene : retained_scenes())
            if (scene->owned() && scene->gen.get() == t.g) bank = scene;
        if (!current && !bank) continue;
        // A mirror can detach the pinned color and then fail to allocate
        // its scratch/binding. Revoke the bank's proof, not the old Gen.
        const auto refuse = [&](const char *reason) {
            if (current) scene_refuse(reason);
            if (bank) bank->invalidate();
        };
        scene_merge_upload_regions(t.regions);
        // Eliminate subpixel patches before budgeting GPU operations.
        std::erase_if(t.regions, [](const Rect &r) {
            return scene_x_edge(float(r.x1 + 1)) <= scene_x_edge(float(r.x0)) ||
                scene_edge(r.y1 + 1, SC.height, SC.logical_h) <= scene_edge(r.y0, SC.height, SC.logical_h);
        });
        if (t.regions.size() > kSceneCt24MirrorLimit - LV.ct24_mirrors) {
            refuse("CT24 mirror budget");
            continue;
        }
        for (const auto &r : t.regions) {
            const auto x0 = scene_x_edge(float(r.x0)), x1 = scene_x_edge(float(r.x1 + 1));
            const auto y0 = scene_edge(r.y0, SC.height, SC.logical_h), y1 = scene_edge(r.y1 + 1, SC.height, SC.logical_h);
            auto *op = scene_canvas_op(*t.g, x0, y0, x1 - x0, y1 - y0);
            if (!op) { refuse("CT24 mirror allocation"); break; }
            t.g = op->g;
            // The canonical upload has already written every sample. Read its
            // RGB at this boundary, keeping the native attachment's alpha.
            op->param = t.params({t.bp, t.bw, std::uint32_t(r.x0), std::uint32_t(r.y0),
                std::uint32_t(r.x1-r.x0+1), std::uint32_t(r.y1-r.y0+1),
                0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0,
                SC.logical_w, SC.logical_h, x0, y0, x1 - x0, y1 - y0, std::uint32_t(SC.widescreen), 2});
            ++LV.ct24_mirrors;
        }
    }
    scene_mirrors.clear();
}

SceneCanvas scene_canvas(const native_ui_bridge::Target &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset) {
    const auto *p=at1::hud_packets::active_party_canvas;
    if (!p) return scene_canvas(target,canvas,param_offset,nullptr);
    const auto &t=p->ticket;
    const ScenePartyPart part{{t.invocation,t.frame,t.epoch,t.display},p->ordinal,p->card};
    return scene_canvas(target,canvas,param_offset,&part);
}

SceneCanvas scene_canvas(const native_ui_bridge::Target &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset, const ScenePartyPart *party) {
    using namespace live;
    struct Observe {
        const ScenePartyPart *part;
        std::optional<PartyPiece> piece;
        ~Observe() { if (part) scene_party_record(*part,piece ? &*piece : nullptr); }
    } observe{party,{}};
    // The canonical writer can reach a retained bank through a physical
    // alias, but only where its scissored write actually reaches GS pages.
    if (SD.owned() || SD2.owned()) {
        Pg writes;
        native_ui_bridge::for_each_write_page_run(target,native_ui_bridge::write_rect(target,canvas),
            [&](auto lo,auto hi) { writes |= pages_bytes(lo,hi); });
        for (auto *scene : retained_scenes())
            if (scene->owned() && (writes & scene->color_pages).any()) scene->invalidate();
    }
    // Pages below the owned color extent can alias depth or another target.
    if (!SC.valid || !SC.gen || !g_gpu.scene_canvas || SC.width < SC.logical_w || SC.height < SC.logical_h ||
        std::uint32_t(canvas.y) + canvas.height > SC.logical_h ||
        target.bp != SC.fbp || target.bw != SC.fbw || target.psm != SC.fpsm) return {};

    // Include partially covered edge samples, and apply the original scissor
    // using the same center test as the surrounding scene draws.
    const auto axis = [](std::uint32_t start, std::uint32_t end, std::uint32_t left, std::uint32_t right,
                         std::uint32_t logical, std::uint32_t physical) {
        const auto floor_sample = std::uint32_t(std::uint64_t(start) * physical / logical);
        const auto ceil_sample = std::uint32_t((std::uint64_t(end) * physical + logical - 1) / logical);
        return std::pair{std::max(floor_sample, scene_edge(std::min(left, logical), physical, logical)),
                         std::min(ceil_sample, scene_edge(std::min(right + 1, logical), physical, logical))};
    };
    auto x = std::uint32_t(canvas.x);
    auto y = std::uint32_t(canvas.y);
    // The native producer owns the whole row before formatter/GS dispatch.
    // Relocation affects only this independent wide scene, never its source
    // framebuffer coordinates or a later primitive inferred from UVs.
    if (canvas.wide_origin && SC.widescreen && SC.logical_w==640 && SC.logical_h==448 &&
        target.left==0 && target.right>=639 && (*canvas.wide_origin)[1]>=int(target.top) &&
        (*canvas.wide_origin)[1]+int(canvas.height)<=int(target.bottom)+1) {
        x=std::uint32_t((*canvas.wide_origin)[0]);
        y=std::uint32_t((*canvas.wide_origin)[1]);
    }
    const auto source_width = canvas.width;
    const auto xbounds = [&] {
        if (!SC.widescreen) return axis(x,x+source_width,target.left,target.right,SC.logical_w,SC.width);
        const auto left = std::max(x,target.left), right = std::min(x+source_width,target.right+1);
        if (left>=right) return std::pair{0u,0u};
        const auto floor_sample = std::uint32_t(std::max(0.0,std::floor(double(scene_project_x(float(x)))*SC.width/SC.logical_w)));
        const auto ceil_sample = std::uint32_t(std::min(double(SC.width),std::ceil(double(scene_project_x(float(x+source_width)))*SC.width/SC.logical_w)));
        return std::pair{std::max(floor_sample,scene_x_edge(float(target.left))),
                         std::min(ceil_sample,scene_x_edge(float(target.right+1)))};
    }();
    const auto [x0,x1] = xbounds;
    const auto [y0, y1] = axis(y, y + canvas.height, target.top, target.bottom, SC.logical_h, SC.height);
    if (x1 <= x0 || y1 <= y0) return {0, 0, 0, 0, SC.logical_w, SC.logical_h, SC.widescreen,x,y};
    const auto width = x1 - x0, height = y1 - y0;
    auto *op = scene_canvas_op(*SC.gen, x0, y0, width, height);
    if (!op) return {};
    op->param = param_offset;
    if (party && canvas.textured_state && !canvas.glyph_mode && !canvas.sprite_state &&
        target.left==0 && target.right>=SC.logical_w-1 && y>=target.top && y+canvas.height<=target.bottom+1 &&
        x+source_width<=SC.logical_w) {
        // The baseline row may already have its own above-party placement.
        // Use that same origin, never the canonical GS write coordinates.
        constexpr auto u=party_coords::gs_units;
        observe.piece=PartyPiece{{int(x)*u,int(y)*u,int(x+source_width)*u,int(y+canvas.height)*u},LV.ops.size()-1};
        observe.piece->canvas=true;
    }
    ++SC.canvases; // only a successfully owned, nonempty native draw qualifies
    return {x0, y0, width, height, SC.logical_w, SC.logical_h, SC.widescreen,x,y};
}

// Tests that reject every fragment, or mask both attachments, do not
// require a native material. The canonical owner still processes registers,
// texture residency, CLUT and command order as usual.
struct SceneWrites {
    bool color{},depth{},needs_depth{},valid=true;
    bool any() const noexcept { return color||depth; }
};
static SceneWrites scene_attachment_writes(const std::uint32_t *s) noexcept {
    const auto flags=s[0], modes=s[7];
    const bool depth_test=(flags&512u) && ((modes>>8)&3u)>1u;
    if (s[3] > 1) {
        const bool depth_write=(flags&(512u|32u))==512u;
        return {true,depth_write,depth_write||depth_test}; // unproved color format
    }
    if ((flags & 128u) && s[3] == 1) return {}; // CT24 DATE
    if ((flags & 512u) && !(modes & (3u << 8))) return {}; // ZTST NEVER
    bool color=true;
    bool depth=(flags & (512u | 32u)) == 512u;
    std::uint32_t mask=s[3] ? 0xffffffu : ~0u;
    if ((flags & 64u) && !(modes & 7u)) { // ATST NEVER
        switch ((modes >> 4) & 3u) {
        case 0: return {}; // KEEP
        case 1: depth=false; break; // FB_ONLY
        case 2: color=false; break; // ZB_ONLY
        case 3: depth=false; mask=0xffffffu; break; // RGB_ONLY, alpha preserved
        }
    }
    const bool color_write=color&&(s[4]&mask)!=mask;
    return {color_write,depth,depth || (color_write && depth_test)};
}
static bool scene_no_attachment_write(const std::uint32_t *s) noexcept {
    return !scene_attachment_writes(s).any();
}

// Classify the actual source roster, not the broad physical address range
// of a target that might be masked. Special typed owners use their separate
// proof and are not elided by this ordinary-raster rule.
static SceneWrites scene_batch_writes(const SceneBatch &b) noexcept {
    SceneWrites result;
    if (!b.prims || !b.setups) return {true,true,true,false};
    std::uint32_t last=~0u;
    for (std::uint32_t i=0;i<b.prim_count;++i) {
        const auto *r=b.prims+i*kPrimWords;
        // Never allow an invalid setup index through to material intake,
        // even after both attachment writes have already been established.
        if (r[0]>=b.setup_count) return {true,true,true,false};
        if ((result.color && result.depth) || r[0]==last) continue;
        last=r[0];
        const auto access=scene_attachment_writes(b.setups+r[0]*kSetupWords);
        result.color|=access.color;
        result.depth|=access.depth;
        result.needs_depth|=access.needs_depth;
    }
    return result;
}

static bool scene_full_depth_seed(const std::uint32_t *r,const std::uint32_t *s,
                                  unsigned width,unsigned height) noexcept {
    // Every native sample must be overwritten independent of prior Z,
    // texture contents, alpha tests, destination alpha or color blending.
    if (!width || !height || s[3]>1 || (r[1]&255u)!=1 ||
        (s[6]!=0x31 && s[6]!=0x32 && s[6]!=0x3a) ||
        (s[0]&(2u|4u|8u|32u|64u|128u|512u|1024u))!=512u ||
        ((s[7]>>8)&3u)!=1u || (s[7]&(2u<<28)) ||
        (s[10]&65535u) || (s[11]&65535u) ||
        (s[10]>>16)<width-1 || (s[11]>>16)<height-1 || r[24]>s[23]) return false;
    const auto x=std::bit_cast<float>(r[4]),y=std::bit_cast<float>(r[5]);
    const auto w=std::bit_cast<float>(r[6]),h=std::bit_cast<float>(r[7]);
    return std::isfinite(x)&&std::isfinite(y)&&std::isfinite(w)&&std::isfinite(h) &&
        x<=0 && y<=0 && x+w>=width && y+h>=height;
}

void scene_batch(const SceneBatch &b, bool mipmapped, std::uint32_t hd_table,
                 std::span<const std::uint32_t> arena) {
    using namespace live;
    PortraitIntake portraits{b.portraits, 0, b.portrait_ordinals_valid};
    PartyIntake party{b.party,b.party_ordinals_valid};
    if (!SC.width || !SC.height || !SC.logical_w || !SC.logical_h || !b.prim_count) return;
    const bool ordinary = !b.fringe && b.portraits.empty() && b.party.empty() &&
        b.title_layer == TitleLayer::none;
    const auto source_access=scene_batch_writes(b);
    if (!source_access.valid) {
        scene_refuse("invalid primitive setup");
        return;
    }
    const auto effects=ordinary ? source_access : SceneWrites{true,b.zwrite,source_access.needs_depth};
    if (!effects.any()) {
        SC.feedback_apron = {}; // conservative boundary for optional neighbor pairing
        return;
    }
    bool same = SC.valid && b.fbp == SC.fbp && b.fbw == SC.fbw && b.fpsm == SC.fpsm;
    // The native-only primitive can resume an owned bank, but it never
    // manufactures a missing attachment or seeds a new picture.
    const auto audit_wide = [&](WideRefusal stage, const char *reason) {
        if (b.wide_only && b.audit_wide)
            scene_audit_wide_refusal(stage,reason,b.frame,LV.at,{b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm});
    };
    Rect view, bounds;
    view.add(0, 0, SC.logical_w - 1, SC.logical_h - 1);
    bounds.add(b.minx, b.miny, b.maxx, b.maxy);
    const auto refuse = [&](const char *reason) {
        audit_wide(WideRefusal::scene,reason);
        // Missing Z cannot change already completed RGB. Never publish a
        // new depth proof after this refusal; the next reader must reseed.
        if (same && SC.valid && !effects.color &&
            !(scene_pages(b.zbp,b.fbw,b.zpsm,view)&SC.color_pages).any()) {
            SC.depth=false;
            SC.feedback_apron={};
            if (LV.fringe_lifetime!=UINT64_MAX) ++LV.fringe_lifetime;
        } else scene_refuse(reason);
    };
    const auto setup = [&](const std::uint32_t *r) { return b.setups + r[0] * kSetupWords; };
    const auto physical_scissor = [&](const std::uint32_t *s,std::uint32_t (&sc)[4]) {
        const auto axis = [&](std::uint32_t a, std::uint32_t n, std::uint32_t target, std::uint32_t *xy, std::uint32_t *wh) {
            *xy = scene_edge(std::min(a & 65535u, n), target, n);
            const auto end = scene_edge(std::min((a >> 16) + 1, n), target, n);
            *wh = end > *xy ? end - *xy : 0;
        };
        if (!SC.widescreen) axis(s[10],SC.logical_w,SC.width,sc,sc+2);
        else if (scene_full_x_scissor(s[10])) { sc[0]=0; sc[2]=SC.width; }
        else {
            sc[0]=scene_x_edge(float(s[10]&65535u));
            const auto end=scene_x_edge(float((s[10]>>16)+1));
            sc[2]=end>sc[0] ? end-sc[0] : 0;
        }
        axis(s[11], SC.logical_h, SC.height, sc + 1, sc + 3);
    };
    const bool visible = b.fbw * 64u == SC.logical_w && b.fpsm <= 1 && inter(bounds, view);
    const bool apron_batch = SC.widescreen && LV.ctx.scale == 1 && visible &&
        !mipmapped && !b.surface_strips && !b.fringe && b.portraits.empty() &&
        b.title_layer == TitleLayer::none;
    if (!same || !apron_batch) SC.feedback_apron = {};
    constexpr std::size_t hd_words = 8;
    const bool table_fits = hd_table == ~0u ||
        (hd_table <= arena.size() && b.setup_count <= (arena.size()-hd_table)/hd_words);
    const auto title_direct = [&](const std::uint32_t *r, const std::uint32_t *s) {
        if (hd_table == ~0u || s[14] != 1 || (s[0] & (2u|4u|8u|16u|64u|8192u)) != (2u|16u) ||
            ((s[7] >> 20) & 3u) != 1u) return false; // RGB DECAL, no blend/test/fog
        const auto h = arena.subspan(hd_table + r[0]*hd_words, hd_words);
        return h[7] == 0x204u && scene_replacement_payload(h, hd_table);
    };
    const auto full_clear = [&](const std::uint32_t *r, const std::uint32_t *s, const Look &l) {
        return !l.exact_material && (r[1] & 3u) == 1 && (!(s[0] & (2u | 4u | 8u | 64u)) || title_direct(r,s)) && l.ztest == 0 &&
               !(s[7] & (2u << 28)) && l.mask == (b.fpsm ? 7u : 15u) && !(s[10] & 65535u) && !(s[11] & 65535u) &&
               (s[10] >> 16) >= SC.logical_w - 1 && (s[11] >> 16) >= SC.logical_h - 1 &&
               f(r[4]) <= 0 && f(r[5]) <= 0 && f(r[4]) + f(r[6]) >= SC.logical_w && f(r[5]) + f(r[7]) >= SC.logical_h;
    };
    bool opened = false, switched_bank = false;
    std::uint32_t first = 0;
    if (!same && (b.wide_only || !visible || !table_fits || mipmapped)) first=b.prim_count;
    if (visible && table_fits && !mipmapped && !same && !b.wide_only) {
        for (; first < b.prim_count; ++first) {
            const auto *r = b.prims + first * kPrimWords;
            const auto *s = setup(r);
            const Look l = classify(s, true);
            if (l.ok && !l.skip && full_clear(r, s, l)) break;
        }
    }
    const auto retained_banks=retained_scenes();
    const bool depth_seed=ordinary && !b.wide_only && visible && table_fits && !mipmapped &&
        b.prims[0]<b.setup_count && scene_full_depth_seed(b.prims,setup(b.prims),SC.logical_w,SC.logical_h);
    // Prefer a complete new seed when one is present. Otherwise continue
    // the exact bank that already owns the source, including wide-only work.
    if (!same && visible && table_fits && !mipmapped && first==b.prim_count) {
        const SceneColorTarget color{b.fbp,b.fbw,b.fpsm};
        bool needs_depth=effects.needs_depth;
        if (needs_depth && depth_seed) {
            const auto *bank=scene_retained_target(color,b.zbp,b.zpsm,false);
            if (bank && same_depth_layout(*bank,b.fbw,b.zbp,b.zpsm)) needs_depth=false;
        }
        if (scene_resume_retained(color,b.zbp,b.zpsm,needs_depth)) {
            same=true; first=0;
        }
    }
    // A real wide-only writer which cannot resume its exact destination
    // must not leave that destination eligible as a complete picture.
    if (b.wide_only && SC.widescreen && visible && !same) {
        for (auto *bank:retained_banks)
            if (bank->owned() && SceneColorTarget{bank->fbp,bank->fbw,bank->fpsm}==SceneColorTarget{b.fbp,b.fbw,b.fpsm}) {
                if (effects.color) {
                    scene_portrait_forget_retained(*bank);
                    bank->invalidate();
                } else bank->depth=false;
            }
        if (effects.depth) invalidate_retained_depth(scene_pages(b.zbp,b.fbw,b.zpsm,view));
    }
    if (b.wide_only && (!SC.widescreen || !same || !SC.gen)) {
        audit_wide(WideRefusal::owner,!SC.widescreen ? "not widescreen" : !SC.valid || !SC.gen ? "target not open" : "color target mismatch");
        return;
    }
    Look fringe_look;
    const auto *fringe = b.fringe;
    const bool fringe_position_ok = fringe && !mipmapped && hd_table == ~0u && !b.frozen_snapshot &&
        fringe->neighbour < b.prim_count && fringe->candidate.position.lifetime &&
        fringe->candidate.position.target == std::array{b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm} &&
        fringe->candidate.position == scene_fringe_position(fringe->candidate.current,setup(b.prims));
    const bool fringe_waiting = fringe_position_ok && fringe->candidate.position.awaiting_clear;
    bool fringe_ready = fringe_position_ok && !fringe_waiting && preflight_fringe(b,bounds,fringe_look);

    std::shared_ptr<SceneDepth> opening_depth;
    if (!same && visible && table_fits && !mipmapped && first<b.prim_count && SC.widescreen) {
        const auto *s=setup(b.prims+first*kPrimWords);
        if ((s[0]&(512u|32u))==512u) {
            if (SC.valid && SC.depth && SC.gen && same_depth_layout(SC,b.fbw,b.zbp,b.zpsm))
                opening_depth=SC.gen->depth_owner;
            else for (const auto *bank:retained_banks)
                if (bank->owned() && bank->depth && bank->gen && same_depth_layout(*bank,b.fbw,b.zbp,b.zpsm)) {
                    opening_depth=bank->gen->depth_owner; break;
                }
        }
    }
    Pg writes;
    if (!b.wide_only && ((SC.valid && !same) || SD.owned() || SD2.owned())) {
        if (effects.color) writes=scene_pages(b.fbp,b.fbw,b.fpsm,bounds);
        if (effects.depth) writes |= scene_pages(b.zbp,b.fbw,b.zpsm,bounds);
        for (auto *scene : retained_banks)
            if (scene->owned() && (writes & scene->color_pages).any()) scene->invalidate();
        if (SC.valid && !same) {
            // Two complete draw sequences can precede one scanout. When a
            // disjoint bank opens with a full clear, keep the tracked color
            // rather than recycling it with the shared depth. A prior hold
            // or prior scanout of this bank is not required. The exact queued
            // source must still confirm the color and any intervening
            // writes into it must be mirrored or revoke it in command order.
            const bool title_flip = SC.classic_title && b.fpsm == 1 && (b.fbp == 0 || b.fbp == 0x1180);
            const bool classic_flip = (SC.last_classic_gameplay || SC.classic_raster_source) &&
                SC.classic_bank(SC.fbp,SC.fbw,SC.fpsm) && SC.classic_bank(b.fbp,b.fbw,b.fpsm);
            const bool gameplay_flip = classic_flip && SC.last_classic_gameplay && SC.triangles;
            const bool raster_flip = classic_flip && SC.classic_raster_source && SC.classic_overwrite;
            if ((SC.widescreen || title_flip || gameplay_flip || raster_flip) && SC.gen &&
                (SC.triangles || SC.sprites || SC.canvases || raster_flip || SC.prepared_color() || SC.wide_clear) &&
                visible && table_fits && first < b.prim_count &&
                !(SC.color_pages & (writes | scene_pages(b.fbp,b.fbw,b.fpsm,view))).any()) {
                scene_retain_work(true, true, gameplay_flip);
                scene_portrait_discard(PortraitDiscard::Current);
                SC.valid = false;
                switched_bank = true;
            } else if ((writes & SC.color_pages).any()) {
                scene_refuse("aliased draw target");
            } else if ((writes & SC.depth_pages).any()) {
                // A disjoint canonical writer changed only working Z.
                // Keep the color generation, but spend the old depth proof.
                SC.depth=false;
                if (LV.fringe_lifetime!=UINT64_MAX) ++LV.fringe_lifetime;
            }
        }
    }
    // A bank just retained by the switch also observes these physical
    // writes. Invalidate depth before admission; only a committed native
    // writer on the same lease can publish it again.
    if (b.wide_only && effects.depth) writes|=scene_pages(b.zbp,b.fbw,b.zpsm,view);
    invalidate_retained_depth(writes);
    if (!visible) return;
    // An empty *native* scissor is not a proof against canonical aliases.
    // Keep cross-bank writer invalidation above this existing same-bank check.
    if (same && (!table_fits || mipmapped)) {
        bool any_samples=false;
        for (std::uint32_t i=0;i<b.prim_count && !any_samples;++i) {
            std::uint32_t sc[4];
            const auto *s=setup(b.prims+i*kPrimWords);
            if (ordinary && scene_no_attachment_write(s)) continue;
            physical_scissor(s,sc);
            any_samples=sc[2] && sc[3];
        }
        if (!any_samples) { SC.feedback_apron = {}; return; }
    }
    // A foreign target which did not open or resume its own native bank
    // has already been checked for actual physical aliases above. Do not
    // refuse the unrelated working RGB because its material is unsupported.
    if (!same && first==b.prim_count) return;
    if (!table_fits) { refuse("replacement table bounds"); return; }
    if (!same) {
        const auto *s = setup(b.prims + first * kPrimWords);
        SC.fbp = b.fbp; SC.fbw = b.fbw; SC.fpsm = b.fpsm;
        SC.zbp = b.zbp; SC.zpsm = b.zpsm;
        SC.depth = (s[0] & 512u) && !(s[0] & 32u);
        SC.color_pages = scene_pages(b.fbp,b.fbw,b.fpsm,view);
        SC.depth_pages = SC.depth ? scene_pages(b.zbp,b.fbw,b.zpsm,view) : Pg{};
        SC.triangles = SC.rgba8_draws = SC.sprites = SC.canvases = SC.ct16_effects = 0;
        SC.non_movie_source = false;
        SC.title_open = SC.classic_title = SC.title_fresh = SC.title_unshown = false;
        SC.classic_overwrite = SC.wide_clear = false;
        SC.boundary = 0;
        // The new bank may still be in flight when scanout claims the other
        // color. Its working depth must survive that boundary if it does.
        SC.prepared_back_bank = switched_bank;
        SC.valid = opened = true;
    }
    if (mipmapped) { refuse("mipmaps"); return; }
    // A real complete Z overwrite can re-establish the existing physical
    // plane while preserving RGB. Never pretend a partial Z write is a seed.
    if (same && !SC.depth && depth_seed && SC.gen && SC.gen->depth_owner &&
        same_depth_layout(SC,b.fbw,b.zbp,b.zpsm)) {
        const auto zpages=scene_pages(b.zbp,b.fbw,b.zpsm,view);
        if (!(zpages&SC.color_pages).any()) {
            SC.depth_pages=zpages;
            SC.depth=true;
        }
    }
    if ((SC.color_pages & SC.depth_pages).any()) { refuse("color/depth alias"); return; }
    if (opened && SC.widescreen) {
        // Use the authoritative same-layout Z texture when opening another
        // color bank with a complete depth clear. A Gen already on the tape
        // cannot be rebound: detach it instead of changing its depth view.
        const bool shared_elsewhere=SC.gen && std::any_of(retained_banks.begin(),retained_banks.end(),
            [&](const auto *bank) {
                return bank->owned() && bank->gen && bank->gen->depth_owner==SC.gen->depth_owner;
            });
        if (SC.gen && ((opening_depth && SC.gen->depth_owner!=opening_depth) ||
                       (!opening_depth && shared_elsewhere))) {
            LV.retired.push_back(std::move(SC.gen));
        }
    }
    if (!SC.gen) {
        SC.gen=make_gen(SC.width,SC.height,SC.logical_w,SC.logical_h,!opening_depth,bool(opening_depth));
        if (SC.gen && opening_depth) {
            SC.gen->depth_owner=std::move(opening_depth);
            SC.gen->depth=SC.gen->depth_owner->texture;
            SC.gen->depth_view=SC.gen->depth_owner->view;
        }
    }
    if (!SC.gen || !SC.gen->color_view || !SC.gen->depth_view ||
        !writable_scene(SC.gen.get(),opened)) { refuse("sealed color allocation"); return; }
    auto material_writes = SC.color_pages | SC.depth_pages | scene_pages(b.fbp,b.fbw,b.fpsm,bounds);
    if (b.zwrite) material_writes |= scene_pages(b.zbp,b.fbw,b.zpsm,bounds);

    std::array<std::uint32_t,3> strip_source{};
    if (b.surface_strips && !b.frozen_snapshot && !b.zwrite && !b.fringe && b.portraits.empty() && hd_table==~0u) {
        const auto *s = setup(b.prims);
        const auto tw = s[15]&255u, th = s[15]>>8;
        if (s[14]==2 && s[13] && tw<=9 && th<=9 && !(s[7]&0x0f000000u)) {
            Rect whole;
            whole.add(0,0,(1u<<tw)-1,(1u<<th)-1);
            if (!(scene_pages(s[12],s[13],s[14],whole)&material_writes).any())
                strip_source = {s[12],s[13],s[15]};
        }
    }
    const auto v0 = LV.vertices.size(), s0 = LV.setups.size(), r0 = LV.runs.size(), o0 = LV.ops.size();
    const auto apron0 = SC.completed_aprons.size();
    const auto fail = [&](const char *why) {
        LV.vertices.resize(v0); LV.setups.resize(s0); LV.runs.resize(r0); LV.ops.resize(o0);
        SC.completed_aprons.resize(apron0);
        refuse(why);
    };
    std::size_t pending = r0;
    bool pending_native_effect = false;
    const auto emit = [&](bool source_snapshot, Gen *bank = nullptr, bool destination_snapshot = false) {
        if (pending == LV.runs.size()) return;
        LOp &o = push_op(LOp::Draw, SC.gen.get());
        o.destination_snapshot = destination_snapshot;
        o.strip_mirror = b.surface_strips && !source_snapshot && !destination_snapshot;
        if (o.strip_mirror && !opened) o.strip_source = strip_source;
        o.clear = opened;
        o.src = source_snapshot ? SC.gen.get() : bank;
        if (pending_native_effect && !source_snapshot) {
            o.native_effect = b.native_effect;
            o.native_effect_frame = b.frame;
            // Merely binding a native view does not prove all of this op's
            // runs use it. Another run can still sample VRAM or a CLUT slot.
            o.native_effect_only = !opened && !o.strip_mirror && !destination_snapshot &&
                std::all_of(LV.runs.begin()+pending, LV.runs.end(),
                    [](const Run &r) { return r.native_effect; });
        }
        o.run_first = static_cast<std::uint32_t>(pending);
        o.run_count = static_cast<std::uint32_t>(LV.runs.size() - pending);
        pending = LV.runs.size(); opened = false; pending_native_effect = false;
    };
    const std::uint32_t base = s0 / kHwSetup;
    std::uint32_t rgba8_draws = 0, ct16_effects = 0;
    bool color_initialized = !opened;
    LV.setups.resize(s0 + static_cast<std::size_t>(b.setup_count) * kHwSetup, 0);
    for (std::uint32_t i = first; i < b.prim_count; ++i) {
        const auto *portrait = portraits.at(i);
        const auto *part = party.at(i);
        const auto *r = b.prims + i * kPrimWords;
        const auto *s = setup(r);
        // A draw with no physical samples cannot read or write the native
        // attachments. Refuse only a material that could affect the picture.
        // Canonical GS/CLUT work is still submitted by the separate owner.
        std::uint32_t sc[4];
        physical_scissor(s,sc);
        if (!sc[2] || !sc[3]) { SC.feedback_apron = {}; continue; }
        SC.culprit[0] = r[1]; SC.culprit[1] = s[0]; SC.culprit[2] = s[7];
        SC.culprit[3] = s[12]; SC.culprit[4] = s[14]; SC.culprit[5] = b.prim_count;
        // A proven non-writer needs no texture, depth attachment, pipeline or
        // replacement table even when its effective material is supported.
        if (ordinary && scene_no_attachment_write(s)) { SC.feedback_apron = {}; continue; }
        Look l = classify_scene(s, decodable_of(s));
        if (!l.ok) return fail(l.why);
        if (l.skip) { SC.feedback_apron = {}; continue; }
        std::span<const std::uint32_t> rgba8;
        std::uint32_t record = ~0u;
        if (hd_table != ~0u) {
            record = hd_table + r[0]*hd_words;
            const auto h = arena.subspan(record, hd_words);
            if (h[0] != ~0u) {
                if ((s[0] & 2u) == 0 || !scene_replacement_payload(h, hd_table))
                    return fail("replacement image bounds or format");
                rgba8 = h;
                l.scene_rgba8 = true;
            }
        }
        if (!scene_discrete_shape_ok(s,r)) return fail("unsupported discrete line/point sampling");
        const bool triangle = (r[1] & 3u) == 0;
        l.sloped_depth = triangle && (l.ztest || l.zwrite) && (f(r[25]) != 0 || f(r[26]) != 0);
        if ((l.ztest || l.zwrite) && (!SC.depth || SC.zbp != b.zbp || SC.zpsm != b.zpsm)) return fail("unowned depth");
        if ((l.ztest || l.zwrite) && (r[24] > s[23] || (triangle && (r[24] + double(f(r[25])) > s[23] || r[24] + double(f(r[26])) > s[23])))) return fail("clamped depth");
        std::int32_t feedback_offset[2]{};
        std::uint32_t feedback_phase[2]{};
        const bool feedback = scene_translated_feedback(s, r, !rgba8.empty(), feedback_offset) ||
                              scene_bilinear_feedback(s,r,!rgba8.empty(),feedback_offset,feedback_phase);
        SceneEffect effect;
        const char *effect_refusal = nullptr;
        Gen *bank_copy = nullptr;
        if (!feedback && (s[0] & (2u|16u)) == (2u|16u) && s[14] == 1 && s[12] != b.fbp) {
            const scene_bank_copy::Chart chart{SC.logical_w, SC.logical_h, SC.width, SC.height, SC.widescreen};
            DeferredScene *best = nullptr;
            for (auto *retained : retained_scenes()) {
                if (!retained->owned() || !retained->non_movie_source || !retained->gen ||
                    retained->gen.get() == SC.gen.get() || retained->fbp != s[12] || retained->fbw != s[13] || retained->fpsm != s[14] ||
                    retained->gen->w != int(SC.width) || retained->gen->h != int(SC.height) ||
                    retained->color_pages != scene_pages(s[12],s[13],s[14],view)) continue;
                const scene_bank_copy::Source owned{retained->fbp, retained->fbw, retained->fpsm, chart, true,
                    !(retained->color_pages & material_writes).any()};
                if (!scene_bank_copy::plan(r,s,chart,owned,color_initialized,mipmapped,!rgba8.empty(),LV.ctx.scale,hw::kSceneRenderedTexture,l.exact_material).admit) continue;
                if (!best || retained->boundary > best->boundary) best = retained;
            }
            // This exact source is read at LV.at, before any later reuse of
            // its texture; same-submit rendering is already GPU-ordered.
            if (best) bank_copy=best->gen.get();
        }
        const bool disjoint_effect = !feedback && !bank_copy && scene_disjoint_effect(s,r,!rgba8.empty(),b.frozen_snapshot,material_writes,effect,&effect_refusal);
        std::array<std::uint32_t,2> sprite_bounds{};
        const bool unit_sprite = !feedback && !disjoint_effect &&
            scene_static_sprite_bounds(s,r,l.scene_rgba8,material_writes,sprite_bounds);
        // Canonical non-identity reads snapshot at the batch boundary. Small
        // cached self-reads may deliberately share that snapshot, so a fresh
        // per-primitive copy is only equivalent for a single-primitive batch.
        if (feedback && b.prim_count != 1 && (b.frozen_snapshot || !scene_identity_feedback(s,r,!rgba8.empty())))
            return fail("feedback needs single-primitive frozen snapshot");
        if ((s[0] & 2u) && !feedback && !bank_copy && !disjoint_effect &&
            !scene_texture_ok(s,r,rgba8,unit_sprite ? std::span<const std::uint32_t>(sprite_bounds) : std::span<const std::uint32_t>{}))
            return fail(effect_refusal ? effect_refusal : "render-target feedback or unknown texture bounds");
        const bool title_blend = !rgba8.empty() && rgba8[7] == 0x204u && l.blend && l.mask &&
                                 s[3] == 1 && !l.pabe_pass && ((s[7] >> 12) & 0x3ffu) == 0x44u;
        if (!l.exact_material && (title_blend || scene_overbright_source_over(s, r, l))) use_gs_source_over(l);
        const bool source_snapshot = feedback || l.gs_source_over;
        const bool snapshot = source_snapshot || l.exact_material;
        if (bank_copy) emit(false); // unlike self feedback, no copy needed

        // Binding 6 is the feedback/overbright destination snapshot when
        // that path needs it. Only a proven, disjoint CT16 read can use it
        // as a packed native source; all other materials keep their sampler.
        const bool native_effect = disjoint_effect && !source_snapshot && scene_native_effect_matches(b.native_effect,s);
        if (!pipelines_ok(l, {b.frame, LV.at, i, r[0], b.fbp})) return fail("pipeline unavailable");
        if (disjoint_effect) {
            const std::uint32_t logical[]{SC.logical_w,SC.logical_h}, physical[]{SC.width,SC.height};
            for (unsigned i=0; i<2; ++i) {
                const auto edge = [&](int cell) { return i==0 && SC.widescreen ? scene_x_edge(float(cell)) : scene_edge(std::clamp(cell,0,int(logical[i])),physical[i],logical[i]); };
                const auto lo=std::max(sc[i],edge(effect.lo[i]));
                const auto hi=std::min(sc[i]+sc[i+2],edge(effect.hi[i]));
                sc[i]=lo; sc[i+2]=hi>lo ? hi-lo : 0;
            }
        }
        if (!sc[2] || !sc[3]) { SC.feedback_apron = {}; continue; }
        const bool projected_strip = b.surface_strips && disjoint_effect;
        // Mixed strips may have left the GS scissor before receiving the
        // upscaled-source flag. Both native sampling paths stay in the same
        // full texture; neither may depend on a decode, CLUT, or snapshot.
        if (strip_source[1] && (snapshot || l.zwrite || l.scene_rgba8 || !(s[0]&2u) || s[14]!=2 ||
            s[24]!=~0u || (s[7]&0x0f000000u) ||
            strip_source!=std::array{s[12],s[13],s[15]})) strip_source = {};
        if (projected_strip) {
            // The previous effect route expanded each strip then scissored
            // it separately. Pre-clip to the same integer sample edges so
            // an entire ordered strip list can use one draw and scissor.
            for (unsigned axis=0;axis<2;++axis) {
                const double logical = axis ? SC.logical_h : SC.logical_w;
                const double physical = axis ? SC.height : SC.width;
                const double lo=double(sc[axis])*logical/physical;
                const double hi=double(sc[axis]+sc[axis+2])*logical/physical;
                const auto uv = [&](double x) {
                    if (!axis && SC.widescreen) x = (x-0.125*logical)/0.75;
                    return f(r[15+axis])+(f(r[18+axis])-f(r[15+axis]))*(x-f(r[4+axis]))/f(r[6+axis]);
                };
                effect.prim[4+axis]=std::bit_cast<std::uint32_t>(float(lo));
                effect.prim[6+axis]=std::bit_cast<std::uint32_t>(float(hi-lo));
                effect.prim[15+axis]=std::bit_cast<std::uint32_t>(float(uv(lo)));
                effect.prim[18+axis]=std::bit_cast<std::uint32_t>(float(uv(hi)));
            }
            sc[0]=sc[1]=0; sc[2]=SC.width; sc[3]=SC.height;
        }
        const bool full_surface = (r[1]&3u)==1 && scene_full_x_scissor(s[10]) &&
            !(s[11]&65535u) && (s[11]>>16)>=SC.logical_h-1 &&
            f(r[4])<=0 && f(r[5])<=0 && f(r[4])+f(r[6])>=SC.logical_w && f(r[5])+f(r[7])>=SC.logical_h &&
            (feedback || bank_copy || !(s[0]&(2u|4u)) || title_direct(r,s));
        const bool overwrite = full_clear(r, s, l);
        if (overwrite) { scene_portrait_discard(PortraitDiscard::Current); scene_party.discard_unsealed_picture(); }
        auto dx = !l.exact_material && portrait && SC.widescreen && SC.logical_w==640 && !feedback && !disjoint_effect && !full_surface &&
            scene_full_x_scissor(s[10]) && (r[1]&255u)==1 ? at1::hud_packets::portrait_dx(portrait->source.family) : 0;
        PortraitPiece shifted;
        const bool fringe_added = fringe_ready && i == fringe->neighbour && fringe_neighbour_sprite(r[1],s[14]) &&
            !snapshot && !disjoint_effect && !full_surface && append_fringe(fringe->candidate,fringe_look);
        std::size_t exact_copy = std::size_t(-1);
        if (snapshot) {
            std::uint32_t destination[4], source_copy[4];
            // Start with a conservative complete scissor. The exact material
            // copy is narrowed using the actual final native vertices below.
            if (l.exact_material && !feedback) std::copy_n(sc,4,destination);
            else if (!scene_sprite_destination(r,full_surface,sc,destination,0)) { SC.feedback_apron = {}; continue; }
            if (dx) {
                std::uint32_t moved[4];
                if (f(r[6]) <= 0 || f(r[7]) <= 0 || !scene_sprite_destination(r,false,sc,moved,dx)) dx = 0;
                else std::copy_n(moved, 4, shifted.copy_rect.begin());
            }
            if (feedback && !scene_feedback_copy(destination,feedback_offset,source_copy,feedback_phase))
                return fail("scene feedback source footprint");
            if (!SC.gen->shadow) {
                const auto bytes = std::uint64_t(SC.width) * SC.height * 4;
                if (g_scene_shadow_bytes > LV.cap_bytes ||
                    bytes > LV.cap_bytes - g_scene_shadow_bytes)
                    return fail("scene snapshot memory budget");
                make_shadow(*SC.gen);
            }
            if (!SC.gen->shadow || !SC.gen->shadow_view) return fail("scene snapshot allocation");
            emit(false); // all earlier draws must execute before the snapshot
            shifted.copy = LV.ops.size();
            LOp &copy = push_op(LOp::Copy, SC.gen.get());
            // Feedback reads the shifted source including bilinear taps;
            // source-over reads the original destination sample itself.
            std::memcpy(copy.rect, feedback ? source_copy : destination, sizeof destination);
            if (l.exact_material) {
                exact_copy = LV.ops.size()-1;
                if (feedback) {
                    // Both texture reads and destination reads use the same
                    // pre-primitive image for self feedback. Include both.
                    for (unsigned axis=0;axis<2;++axis) {
                        const auto lo=std::min(copy.rect[axis],destination[axis]);
                        const auto hi=std::max(copy.rect[axis]+copy.rect[axis+2],destination[axis]+destination[axis+2]);
                        copy.rect[axis]=lo; copy.rect[axis+2]=hi-lo;
                    }
                }
            }
        }
        const bool indexed_sprite = scene_indexed_point_sprite(s, r, false);
        const bool atlas_bounds = indexed_sprite && !l.scene_rgba8;
        // A full-page replacement preserves each guest texel's identity (but
        // has more samples per texel). Cropped/transformed replacements do not
        // share that contract. Leave the original GS sampling path untouched.
        const auto tw = s[15]&255u, th = s[15]>>8;
        const bool replacement_bounds = indexed_sprite && !rgba8.empty() &&
            !rgba8[3] && !rgba8[4] && tw <= 11 && th <= 11 &&
            rgba8[5] == (1u<<tw) && rgba8[6] == (1u<<th);
        std::array<std::int32_t,2> cell_offset{};
        bool cell_mirror_u = false;
        const bool indexed_cells = atlas_bounds && !full_surface &&
            native_sprite_sampling::indexed_composite_cells(s,r,sprite_bounds,cell_offset,cell_mirror_u);
        std::uint32_t si = base + r[0];
        if (l.sloped_depth || atlas_bounds || replacement_bounds || snapshot || bank_copy || disjoint_effect || unit_sprite) {
            // Shape-local texture phase, bounds and source-over output alpha
            // do not belong to the shared GS setup.
            si = static_cast<std::uint32_t>(LV.setups.size() / kHwSetup);
            LV.setups.resize(LV.setups.size() + kHwSetup, 0);
        }
        auto *w = LV.setups.data() + std::size_t(si) * kHwSetup;
        std::memcpy(w, s, kSetupWords * 4);
        w[40] = l.alpha_out ? 1u : 0u;
        if (feedback || bank_copy) {
            w[41] = 8u; // exact physical sample from an ordered native color view
            w[44] = static_cast<std::uint32_t>(feedback_offset[0]);
            w[45] = static_cast<std::uint32_t>(feedback_offset[1]);
            w[46] = feedback_phase[0]; // exact bilinear X phase / 256
            w[47] = feedback_phase[1]; // exact bilinear Y phase / 256
        } else if (disjoint_effect) {
            w[41] = 16u | (native_effect ? kNativeCt16Sample : 0u);
            std::memcpy(w+44,effect.shift,sizeof effect.shift);
            pending_native_effect |= native_effect;
        } else if (atlas_bounds) {
            w[41] = 4u; // original indexed sprite footprint in words 42 and 43
            if (indexed_cells) {
                w[41] |= 64u; // sample the owning GS cell, not the adjacent half-texel
                if (cell_mirror_u) w[41] |= native_sprite_sampling::kSceneIndexedMirrorU;
                w[42] = sprite_bounds[0]; w[43] = sprite_bounds[1];
                w[44] = std::bit_cast<std::uint32_t>(cell_offset[0]);
                w[45] = std::bit_cast<std::uint32_t>(cell_offset[1]);
                w[46] = SC.width; w[47] = std::uint32_t(SC.widescreen);
            } else {
                w[42] = scene_point_span(f(r[4]), f(r[6]), f(r[15]), f(r[18]));
                w[43] = scene_point_span(f(r[5]), f(r[7]), f(r[16]), f(r[19]));
            }
        } else if (unit_sprite) {
            w[41] = 32u; // authored direct-color texel centers, before original wrapping/filtering
            w[42] = sprite_bounds[0];
            w[43] = sprite_bounds[1];
        } else if (replacement_bounds) {
            w[41] = 4u;
            w[42] = record;
            w[43] = scene_point_span(f(r[4]), f(r[6]), f(r[15]), f(r[18]));
            w[44] = scene_point_span(f(r[5]), f(r[7]), f(r[16]), f(r[19]));
        } else {
            w[42] = record; // PC_SCENE_RGBA8 reads the descriptor from the submit arena
        }
        if (fringe_added || LV.runs.size() == pending || !(LV.runs.back().look == l) ||
            LV.runs.back().native_effect != native_effect || std::memcmp(LV.runs.back().scissor, sc, sizeof sc)) {
            Run &run = LV.runs.emplace_back();
            run.first_vertex = static_cast<std::uint32_t>(LV.vertices.size());
            run.look = l;
            run.native_effect = native_effect;
            std::memcpy(run.scissor, sc, sizeof sc);
        }
        const auto vertex_begin = LV.vertices.size();
        if ((r[1] & 255u) >= 2) {
            scene_discrete_shape_vertices(r, si);
        }
        else if (disjoint_effect) scene_shape_vertices(effect.prim.data(),si);
        else {
            const auto comparison = s[7] & 7u;
            const bool varying_test_alpha = triangle && (s[0] & 64u) && comparison > 1 &&
                (((r[12] ^ r[13]) | (r[12] ^ r[14])) & 0xff000000u);
            constexpr auto kTruncateTestAlpha = 0x40000000u; // hwdraw.wgsl vertex flag
            constexpr auto kMaterialAf = 0x80000000u;
            scene_shape_vertices(r, si | (varying_test_alpha ? kTruncateTestAlpha : 0u) |
                (!feedback && scene_material_af(s,r,rgba8,material_writes) ? kMaterialAf : 0u));
        }
        if (l.sloped_depth) {
            // Triangles carry signed GS Z deltas from vertex zero. Keep their
            // integer origin separate until the sample has been quantized.
            w[47] = r[24];
            LV.vertices[vertex_begin].z = 0;
            LV.vertices[vertex_begin+1].z = f(r[25]);
            LV.vertices[vertex_begin+2].z = f(r[26]);
        }
        if (SC.widescreen && !full_surface && !projected_strip) {
            for (auto at=vertex_begin; at<LV.vertices.size(); ++at) LV.vertices[at].x=scene_project_x(LV.vertices[at].x);
        }
        if (feedback || bank_copy) scene_feedback_target_edges(vertex_begin,r,full_surface);
        if ((r[1]&255u)>=2) scene_discrete_target_edges(vertex_begin,SC.width,SC.height,SC.logical_w,SC.logical_h);
        if (exact_copy != std::size_t(-1) && !feedback && vertex_begin < LV.vertices.size()) {
            // Derive the destination copy footprint from the exact vertices
            // that will be submitted, after all projection/cell transforms.
            // One pixel of slack covers the hardware subpixel grid.
            std::uint32_t rect[4];
            bool bounded=true;
            for (unsigned axis=0;axis<2;++axis) {
                double lo=1e30,hi=-1e30;
                const double scale=axis ? double(SC.height)/SC.logical_h : double(SC.width)/SC.logical_w;
                for (auto v=vertex_begin;v<LV.vertices.size();++v) {
                    const double p=(axis ? LV.vertices[v].y : LV.vertices[v].x)*scale;
                    if (!std::isfinite(p)) { bounded=false; break; }
                    lo=std::min(lo,p); hi=std::max(hi,p);
                }
                lo=std::max(double(sc[axis]),std::floor(lo)-1.0);
                hi=std::min(double(sc[axis])+sc[axis+2],std::ceil(hi)+1.0);
                if (!bounded || hi<=lo) { bounded=false; break; }
                rect[axis]=std::uint32_t(lo); rect[axis+2]=std::uint32_t(hi-lo);
            }
            if (bounded) std::copy_n(rect,4,LV.ops[exact_copy].rect);
        }
        Run &run = LV.runs.back();
        const auto count = triangle ? 3u : 6u;
        const bool split = split_draws(run.look);
        // Split discrete cells into ordered six-vertex shapes. The uint8
        // count format and per-shape two-pass blending must not wrap or batch
        // a whole long line into one replay unit.
        for (auto at=vertex_begin; at<LV.vertices.size(); at+=count) {
            if (split) run.counts.push_back(static_cast<std::uint8_t>(count));
            run.vertices += count;
            ++run.shapes;
        }
        // The ordinary full-clear search selected `first`, but only here do
        // we know that shape made it through admission and recorded a draw.
        // Bind only this batch's opening, never an already reopened target
        // or a clear at/after the original neighbour's ordinal.
        if (fringe_waiting && opened && i == first && i < fringe->neighbour && overwrite &&
            full_surface && !snapshot && !disjoint_effect && LV.vertices.size() > vertex_begin) {
            auto bound = fringe->candidate.position;
            bound.awaiting_clear = false;
            bound.prior_ops = 0;
            fringe_ready = bound.target == fringe_target_of(s) &&
                bound.target == fringe_target_of(setup(b.prims + fringe->neighbour*kPrimWords)) &&
                bound == scene_fringe_position(fringe->candidate.current) && preflight_fringe(b,bounds,fringe_look);
        }
        // Every full overwrite retires prior detail evidence. The opening
        // clear itself is a sprite, but only an exact solid overwrite can
        // independently qualify a classified wide scene with no other draws.
        if (overwrite && b.title_layer == TitleLayer::none)
            SC.title_open = SC.classic_title = SC.title_fresh = SC.title_unshown = false;
        if (overwrite) {
            color_initialized = true;
            // The untextured full overwrite is the bank's seed, not its
            // sprite count, asset address or a tag guessed from 4:3 DAR.
            SC.classic_overwrite = !(s[0] & 2u) && SC.classic_bank(SC.fbp,SC.fbw,SC.fpsm);
            // Certify actual recorded solid color, not a background texture,
            // a planned clear that got refused, or merely the 16:9 setting.
            SC.wide_clear = SC.widescreen && full_surface && !(s[0] & 2u) &&
                b.title_layer == TitleLayer::none;
            SC.triangles = SC.sprites = SC.canvases = SC.rgba8_draws = SC.ct16_effects = 0;
            rgba8_draws = ct16_effects = 0;
            SC.sprites += title_direct(r,s);
        } else if (!ordinary || scene_attachment_writes(s).color) {
            SC.triangles += triangle;
            SC.sprites += !triangle;
        }
        if (!ordinary || scene_attachment_writes(s).color) {
            rgba8_draws += l.scene_rgba8;
            ct16_effects += disjoint_effect && s[14] == 2u;
        }
        if (dx && LV.vertices.size() - vertex_begin == shifted.x.size()) {
            // Require an interior sample in both variants. Moving into or
            // out of total culling is not a reversible edit of this roster.
            const auto visible = [&](double lo, double hi, unsigned axis) {
                const double scale = axis ? double(SC.height)/SC.logical_h : double(SC.width)/SC.logical_w;
                lo = std::max(double(sc[axis]), lo * scale);
                hi = std::min(double(sc[axis]) + sc[axis+2], hi * scale);
                return std::floor(lo + 0.5) + 0.5 < hi;
            };
            const auto &a = LV.vertices[vertex_begin], &z = LV.vertices[vertex_begin+4];
            const auto [xl, xr] = std::minmax(a.x,z.x);
            const auto [yt, yb] = std::minmax(a.y,z.y);
            if (visible(xl,xr,0) && visible(xl+dx,xr+dx,0) && visible(yt,yb,1)) {
                shifted.vertex = vertex_begin;
                shifted.run = LV.runs.size() - 1;
                shifted.draw = LV.ops.size(); // emit() appends this Draw, after the optional Copy
                if (indexed_cells) shifted.phase = std::size_t(si) * kHwSetup + 47;
                for (unsigned k = 0; k < shifted.x.size(); ++k) shifted.x[k] = LV.vertices[vertex_begin+k].x + dx;
                portraits.admit(shifted);
            }
        }
        if (part && !l.exact_material && !portrait && !fringe_added && !feedback && !bank_copy && !disjoint_effect && !full_surface &&
            (r[1]&255u)==1 && !b.wide_only && !b.surface_strips && !l.zwrite &&
            scene_full_x_scissor(s[10]) && LV.vertices.size()-vertex_begin==6) {
            const auto fixed = [](float a) -> std::optional<int> {
                const auto q=a*party_coords::gs_units;
                if (!std::isfinite(q) || q<-65534 || q>65534 || int(q)!=q) return {};
                return int(q);
            };
            const auto x=f(r[4]), y=f(r[5]), w=f(r[6]), h=f(r[7]);
            const auto l=fixed(x), t=fixed(y), end_x=fixed(x+w), end_y=fixed(y+h);
            if (l && t && end_x && end_y && *l<*end_x && *t<*end_y) {
                PartyPiece piece{{*l,*t,*end_x,*end_y},LV.ops.size(),LV.runs.size()-1,vertex_begin};
                if (indexed_cells) piece.phase=std::size_t(si)*kHwSetup+47;
                if (snapshot) piece.copy=LV.ops.size()-1;
                party.admit(piece);
            }
        }
        if (snapshot) emit(source_snapshot,bank_copy,l.exact_material); // next read needs the newly written color
        else if (bank_copy) emit(false,bank_copy);
        if (apron_batch) {
            namespace apron = scene_feedback_apron;
            auto &pair = SC.feedback_apron;
            const apron::Target target{b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm};
            if (bank_copy && !snapshot && !pair.generation && full_surface && !fringe_added && rgba8.empty() &&
                apron::copy(s,r,target,SC.logical_w,SC.logical_h)) {
                pair.generation = SC.gen->id;
                pair.target = target;
                pair.setup = std::size_t(si)*kHwSetup;
                pair.copy_op = LV.ops.size()-1;
                pair.at[0] = LV.at;
                pair.frozen_copy = b.frozen_snapshot;
            } else if (pair.generation) {
                // The only possible native op between consecutive primitives
                // is emission of the first matched triangle at a batch cut.
                const bool ordered = LV.ops.size() == pair.next_op ||
                    (pair.matched == 1 && LV.ops.size() == pair.next_op+1 &&
                     LV.ops.back().kind == LOp::Draw && LV.ops.back().g == SC.gen.get() &&
                     !LV.ops.back().clear && !LV.ops.back().src && !LV.ops.back().destination_snapshot);
                Rect texture;
                texture.add(0,0,511,255);
                if (pair.generation != SC.gen->id || target != pair.target || pair.next_vertex != vertex_begin ||
                    !ordered || overwrite || !triangle || snapshot || bank_copy || disjoint_effect ||
                    (b.frozen_snapshot && (!pair.frozen_copy || LV.at != pair.at[0])) ||
                    fringe_added || !rgba8.empty() ||
                    !apron::accept(pair,s,r,SC.logical_w,SC.logical_h,LV.at) ||
                    (scene_pages(s[12],s[13],s[14],texture) & material_writes).any()) {
                    pair = {};
                } else if (pair.matched == 2) {
                    if (SC.completed_aprons.size() < apron::limit) SC.completed_aprons.push_back(pair);
                    pair = {};
                }
            }
            if (pair.generation) {
                pair.next_vertex = LV.vertices.size();
                pair.next_op = LV.ops.size();
            }
        }
    }
    if (LV.runs.size() != r0) {
        SC.rgba8_draws += rgba8_draws;
        SC.ct16_effects += ct16_effects;
        emit(false);
    }
    // A successful recording, not an empty or refused submission, can
    // restore depth authority revoked by the corresponding packed writes.
    if (LV.runs.size()!=r0) publish_shared_depth();
    portraits.accepted = true;
    party.accepted = true;
    // Only committed title material passes can qualify a classic sprite
    // scene. A partial title cannot outlive a clear, refusal or target switch.
    if (b.title_layer != TitleLayer::none && !SC.widescreen && b.prim_count == 1 &&
        SC.logical_w == 640 && SC.logical_h == 448 && b.fpsm == 1 && (b.fbp == 0 || b.fbp == 0x1180)) {
        const bool drawn = LV.runs.size() != r0;
        SC.classic_title = SC.title_fresh = SC.title_unshown = drawn &&
            (b.title_layer == TitleLayer::whole || (b.title_layer == TitleLayer::end && SC.title_open));
        SC.title_open = drawn && b.title_layer == TitleLayer::begin;
    }
}

ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source, bool audit) {
    using namespace live;
    SC.feedback_apron = {};
    const bool layout = !d.overlay && !d.halved && !d.dbx && !d.dby && d.width == SC.logical_w && d.height == SC.logical_h &&
                        d.psm <= 1; // CT24/32 scanout shares RGB; alpha is not displayed
    const bool matches = layout && d.fbp == SC.fbp && d.fbw == SC.fbw;
    non_movie_source = non_movie_source && d.source_frame != 0;
    const bool reusable = SC.widescreen && non_movie_source && layout;
    const bool can_show_wide_clear = reusable && !d.movie_observed;
    const bool title_activity = (SC.valid && SC.title_fresh) || (SD.owned() && SD.title_fresh) || (SD2.owned() && SD2.title_fresh);
    const bool classic_layout = !SC.widescreen && !d.movie_observed && layout && d.fbw == 10 && d.psm == 1 &&
        (d.fbp == 0 || d.fbp == 0x1180) && d.source_frame > SC.last_classic_title;
    // Allow the next queued source to flip to an already drawn bank without
    // another producer invocation. Timer repeats use the actual prior seal.
    const bool classic = classic_layout && (title_activity ||
        (SC.last_classic_title && d.source_frame - SC.last_classic_title == 1));
    const bool gameplay = !classic && d.classic_gameplay && !d.movie_observed && layout &&
        SC.classic_bank(d.fbp,d.fbw,d.psm) && d.source_frame &&
        (!SC.last_classic_gameplay || (d.source_frame > SC.last_classic_gameplay && d.source_frame - SC.last_classic_gameplay == 1));
    if (!gameplay && SC.last_classic_gameplay) {
        for (auto *scene : retained_scenes()) if (scene->classic_gameplay) scene->invalidate();
        if (SC.prepared_back_bank) scene_refuse("prepared bank lost source continuity");
    }
    const bool raster = gameplay && d.classic_raster;
    if (!raster && SC.classic_raster_source) {
        for (auto *scene : retained_scenes()) if (scene->classic_overwrite) scene->invalidate();
        if (SC.prepared_back_bank) scene_refuse("prepared bank lost source continuity");
        SC.classic_overwrite = false;
    }
    SC.classic_raster_source = raster;
    SC.last_classic_gameplay = gameplay ? d.source_frame : 0;
    if (classic && title_activity) SC.last_classic_title = d.source_frame;
    SC.title_open = SC.title_fresh = false;
    if (!classic) {
        if (d.movie_observed && !SC.widescreen && (SC.classic_title || SC.prepared_back_bank))
            scene_refuse("classic title crossed movie source");
        SC.classic_title = SC.title_unshown = false;
    }
    if (SC.widescreen && (!reusable || d.source_frame < SC.last_wide_source)) {
        scene_portrait_discard(PortraitDiscard::All);
        scene_party.discard_unsealed_picture(true);
        for (auto *scene : retained_scenes()) scene->invalidate();
        if (SC.prepared_back_bank) scene_refuse("prepared bank lost source continuity");
    }
    SC.last_wide_source = reusable ? d.source_frame : 0;
    DeferredScene *deferred = nullptr;
    for (auto *scene : retained_scenes()) {
        if (scene->classic_title && !classic) scene->invalidate();
        scene->title_fresh = false;
        const bool title = classic && scene->classic_title && (title_activity || scene->title_unshown);
        const bool triangle_bank = gameplay && scene->classic_gameplay;
        const bool raster_bank = raster && scene->classic_overwrite;
        const bool prepared_color = reusable && scene->prepared_color;
        if (scene->awaiting_source) {
            if ((!reusable && !title && !triangle_bank && !raster_bank) || d.source_frame <= scene->boundary ||
                d.fbp != scene->fbp || d.fbw != scene->fbw) continue;
            scene->boundary = d.source_frame;
            scene->awaiting_source = false;
            scene->non_movie_source = reusable;
        }
        if ((!SC.widescreen || non_movie_source) && layout && scene->gen && scene->boundary && d.source_frame >= scene->boundary &&
            (title || triangle_bank || raster_bank || (reusable && scene->non_movie_source) || d.source_frame - scene->boundary == 1) &&
            d.fbp == scene->fbp && d.fbw == scene->fbw &&
            (scene->triangles || raster_bank || prepared_color || (can_show_wide_clear && scene->wide_clear) || ((title || (non_movie_source && scene->non_movie_source)) && (scene->sprites || scene->canvases))) &&
            (!deferred || deferred->boundary < scene->boundary)) deferred = scene;
    }
    // Without an explicit source classification the sprite-only default
    // stays closed. Both 4:3 admissions require the actual selected bank.
    const bool current_prepared_color = reusable && SC.prepared_color();
    const bool current = (!SC.widescreen || non_movie_source) && SC.valid &&
        (SC.triangles || (raster && SC.classic_overwrite) || current_prepared_color || (can_show_wide_clear && SC.wide_clear) ||
                         ((non_movie_source || (classic && SC.classic_title && (title_activity || SC.title_unshown))) &&
                         (SC.sprites || SC.canvases))) && matches;
    if (current) SC.title_unshown = false;
    else if (deferred) deferred->title_unshown = false;
    SC.non_movie_source = non_movie_source;
    SC.boundary = d.source_frame;
    SC.scanning_current = matches;
    SC.wide_scanout = reusable;
    SC.classic_scanout = classic;
    SC.selection = current ? SC.gen.get() : deferred ? deferred->gen.get() : nullptr;
    static const bool log = os::env("PS2_GPU_SCENE_LOG") == "1";
    static const auto window = [] {
        std::array<unsigned long long, 2> w{};
        if (const auto text = os::env("PS2_GPU_SCENE_LOG_FRAMES"); !text.empty())
            std::sscanf(text.c_str(), "%llu,%llu", &w[0], &w[1]);
        return w;
    }();
    static unsigned budget = 8, window_budget = 96;
    const bool ready = SC.selection != nullptr;
    const auto why = [&] {
        if (can_show_wide_clear && (current ? SC.wide_clear && !(SC.triangles || SC.sprites || SC.canvases) :
            deferred && deferred->wide_clear && !(deferred->triangles || deferred->sprites || deferred->canvases)))
            return current ? "native wide clear" : "native wide clear bank handoff";
        if (current ? current_prepared_color : deferred && deferred->prepared_color)
            return current ? "prepared color current" : "prepared color bank handoff";
        if (classic && (current ? SC.classic_title : deferred && deferred->classic_title))
            return current ? "classic title current" : "classic title bank handoff";
        if (raster && (current ? SC.classic_overwrite && !SC.triangles :
                                deferred && deferred->classic_overwrite && !deferred->triangles))
            return current ? "classic raster current" : "classic raster bank handoff";
        return current ? "current" : deferred ? (d.source_frame == deferred->boundary ? "bank handoff" :
               d.source_frame - deferred->boundary == 1 ? "deferred" : "retained bank") : !SC.valid ? SC.reason :
               !layout ? "unsupported scanout layout" : !matches ? "scanout mismatch" : "no eligible scene content";
    };
    const bool in_window = window[0] && d.source_frame >= window[0] && d.source_frame <= window[1];
    const bool legacy_trace = log && ((in_window && window_budget) || (!in_window && budget));
    // The public per-source audit already enforces its own bounded interval.
    // Keep bank ownership on refusals in that same log; a private PS2_* env
    // override is stripped by the embedded launcher, even in isolated QA.
    if ((audit && !ready) || legacy_trace) {
        if (legacy_trace) --(in_window ? window_budget : budget);
        std::fprintf(stderr, "[pc-scene] frame %llu %s: scan=%x/%u/%02x %ux%u+%u,%u field=%u overlay=%u candidate=%x/%u/%02x valid=%u triangles=%u deferred=%x@%llu/%u,%x@%llu/%u logical=%ux%u pc=%ux%u rgba8=%u sprites=%u canvases=%u detail=%x,%x,%x,%x,%x,%x\n",
                     static_cast<unsigned long long>(d.source_frame), why(),
                     d.fbp,d.fbw,d.psm,d.width,d.height,d.dbx,d.dby,d.halved,d.overlay,
                     SC.fbp,SC.fbw,SC.fpsm,SC.valid,SC.triangles,
                     SD.fbp,static_cast<unsigned long long>(SD.boundary),SD.awaiting_source,
                     SD2.fbp,static_cast<unsigned long long>(SD2.boundary),SD2.awaiting_source,SC.logical_w,SC.logical_h,SC.width,SC.height,
                     current ? SC.rgba8_draws : deferred ? deferred->rgba8_draws : 0u,
                     current ? SC.sprites : deferred ? deferred->sprites : 0u,
                     current ? SC.canvases : deferred ? deferred->canvases : 0u,
                     SC.culprit[0],SC.culprit[1],SC.culprit[2],SC.culprit[3],SC.culprit[4],SC.culprit[5]);
    }
    ScenePicture picture = ready ? ScenePicture{SC.width, SC.height, current ? SC.triangles : deferred->triangles,
                                current ? SC.rgba8_draws : deferred->rgba8_draws,
                                current ? SC.sprites : deferred->sprites, current ? SC.canvases : deferred->canvases} : ScenePicture{};
#ifdef AT1_NATIVE_MODEL_SHADOW
    if (current && SC.depth && SC.selection && SC.selection==SC.gen.get()) picture.current_bank=SC.selection->id;
#endif
    if (audit) {
        picture.reason = why();
        picture.audit_bank = ready ? SC.selection->id : 0;
        if (!ready) std::copy_n(SC.culprit, 6, picture.detail);
        picture.ct16_effects = current ? SC.ct16_effects : deferred ? deferred->ct16_effects : 0u;
    }
    return picture;
}

void scene_party_finish(const ScenePartyTicket &ticket, unsigned count) {
    for(auto &g:live::scene_party.groups) if(g.count && ticket==g.ticket) {
        if (g.sealed || count != g.count) g.discard();
        else g.sealed=true;
        return;
    }
}

void scene_party_finish_source(std::uint64_t frame, bool wide) {
    const auto r=at1::hud_packets::take_party(frame);
    const auto &t=r.ticket;
    if (wide && r.count) scene_party_finish({t.invocation,t.frame,t.epoch,t.display},r.count);
}

void scene_seal(WGPUBuffer pixels, std::uint32_t pitch_bytes) {
    using namespace live;
    // Bind only the exact queued native copy. A following extent belongs to
    // the next picture and need not share the same projection.
    for(auto &g:scene_party.groups) {
        if(!g.sealed || g.seal!=no_party_field || !SC.selection || !SC.widescreen ||
           SC.selection->id!=g.gen || SC.boundary!=g.ticket.frame || SC.width!=g.width || SC.height!=g.height) continue;
        bool selected=SC.valid && !g.retained && SC.selection==SC.gen.get() && g.target==portrait_target();
        if(g.retained) for(const auto *bank:retained_scenes())
            if(bank->owned() && !bank->awaiting_source && bank->non_movie_source && bank->gen.get()==SC.selection &&
               bank->boundary==g.ticket.frame && g.target==PortraitTarget{bank->fbp,bank->fbw,bank->fpsm,bank->zbp,bank->zpsm})
                selected=true;
        if(selected) g.seal=LV.ops.size();
    }
    if (SC.selection && SC.widescreen && SC.logical_w == 640) {
        // A queued read of this exact wide picture survives rollover, but
        // never grants permission to edit a different picture or 4:3 frame.
        for (auto &g : scene_portraits.groups) {
            if (!g.count || g.gen != SC.selection->id || g.seal != kNoPortraitField) continue;
            const bool exact = g.retained ? scene_portrait_retained(g) :
                SC.valid && SC.selection == SC.gen.get() && g.target == portrait_target();
            if (!exact) continue;
            if (g.count == g.source.reserved / 2) {
                g.seal = LV.ops.size();
                g.retained = false;
            } else g.count = 0;
        }
    }
    LOp &op = push_op(LOp::SceneSeal, SC.selection);
#ifdef AT1_NATIVE_MODEL_SHADOW
    op.picture=SC.boundary;
    op.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
#endif
    op.pixels = pixels;
    op.x = pitch_bytes;
}

SceneTexture scene_seal_texture(SceneTextureDestination destination, void *context) try {
    using namespace live;
    auto *selected = SC.selection;
    if (!selected || !selected->color_view || !selected->color) return {};
    struct ColorLease {
        WGPUTexture texture;
        WGPUTextureView view;
        ColorLease(WGPUTexture t,WGPUTextureView v) : texture(t),view(v) {
            wgpuTextureAddRef(texture); wgpuTextureViewAddRef(view);
        }
        ~ColorLease() { wgpuTextureViewRelease(view); wgpuTextureRelease(texture); }
    };
    auto owner = selected->sealed_color.lock();
    if (!owner) owner = std::make_shared<ColorLease>(selected->color,selected->color_view);
    // No partially published party/portrait seal if the tape cannot grow.
    LV.ops.reserve(LV.ops.size()+1);
    LV.sealed_colors.reserve(LV.sealed_colors.size()+1);
    if (destination && !destination(selected->color_view, context)) return {};
    scene_seal(nullptr,0);
    LV.ops.back().texture_seal = true;
    LV.sealed_colors.push_back(owner);
    selected->sealed_color = owner;
    return {selected->color_view,std::move(owner),selected->id,
        static_cast<std::uint32_t>(selected->w),static_cast<std::uint32_t>(selected->h),selected->color};
} catch (const std::bad_alloc &) { return {}; }

void scene_position(std::uint32_t commands) { live::LV.at = commands; }

SceneAttachment scene_attachment() {
    using namespace live;
    if (!SC.on || !SC.valid || !SC.gen || !SC.depth || SC.selection ||
        !SC.gen->color_view || !SC.gen->depth_view || LV.fringe_prepared || LV.cursor) return {};
    if (!writable_scene(SC.gen.get())) return {};
    return {SC.gen->color_view, SC.gen->depth_view, SC.gen->id,
            SC.width, SC.height, SC.logical_w, SC.logical_h, SC.widescreen ? .75f : 1.f};
}

SceneAttachment scene_attachment_for_color(SceneColorTarget target) {
    using namespace live;
    if (target != SceneColorTarget{SC.fbp,SC.fbw,SC.fpsm}) return {};
    return scene_attachment();
}

SceneAttachment scene_attachment_for_buffers(SceneColorTarget target, std::uint32_t zbp, std::uint32_t zpsm) {
    using namespace live;
    if (zbp!=SC.zbp || zpsm!=SC.zpsm) return {};
    return scene_attachment_for_color(target);
}

bool scene_has_attachment_for_buffers(SceneColorTarget target,std::uint32_t zbp,std::uint32_t zpsm) {
    using namespace live;
    if (SC.valid && SC.depth && SC.gen && target==SceneColorTarget{SC.fbp,SC.fbw,SC.fpsm} &&
        same_depth_layout(SC,target.bw,zbp,zpsm)) return true;
    return scene_retained_target(target,zbp,zpsm,true)!=nullptr;
}
SceneAttachment scene_resume_attachment_for_buffers(SceneColorTarget target,std::uint32_t zbp,std::uint32_t zpsm) {
    if (auto current=scene_attachment_for_buffers(target,zbp,zpsm);current.generation) return current;
    if (!scene_resume_retained(target,zbp,zpsm,true)) return {};
    return scene_attachment_for_buffers(target,zbp,zpsm);
}

bool scene_color_write_isolated(SceneColorTarget target, std::uint64_t lo, std::uint64_t hi) {
    using namespace live;
    if (lo>=hi || hi>kMemorySize || !scene_attachment_for_color(target).generation) return false;
    const auto pages=pages_bytes(lo,hi);
    if ((pages&SC.depth_pages).any() || (pages&~SC.color_pages).any()) return false;
    for (const auto *retained : retained_scenes())
        if (retained->owned() && (pages&retained->color_pages).any()) return false;
    return true;
}

bool scene_scratch_write_isolated(std::uint64_t lo, std::uint64_t hi) {
    using namespace live;
    if (lo >= hi || hi > kMemorySize) return false;
    const auto pages = pages_bytes(lo, hi);
    if (SC.valid && (pages & (SC.color_pages | SC.depth_pages)).any()) return false;
    for (const auto *retained : retained_scenes())
        if (retained->owned() && (pages & retained->color_pages).any()) return false;
    return true;
}

at1_scene_geometry::scene_fan::Pair scene_clipped_fan_pair() noexcept {
    const auto target=scene_attachment();
    return {target.color,target.depth,target.generation,authored_scene::layout.load(std::memory_order_acquire),
        live::LV.fringe_lifetime,target.width,target.height,target.logical_w,target.logical_h,0xffffffu,target.x_scale};
}

bool replace_scene_clipped_fan(const at1_scene_geometry::Work &work,
                               const at1_scene_geometry::Position &expected,
                               const at1_scene_geometry::Position &current,
                               std::span<const std::uint8_t> bytes,
                               const at1_scene_geometry::scene_fan::Closure &proof,
                               void *context,at1_scene_geometry::DeliverFan deliver) {
    using namespace live;
    if (!deliver) return false;
    const auto pair=scene_clipped_fan_pair();
    const SceneAttachment target{pair.color,pair.depth,pair.generation,pair.width,pair.height,pair.logical_w,pair.logical_h,pair.x_scale};
    return at1_scene_geometry::replace_closed_fan(work,expected,current,bytes,pair,LV.at,proof,
        [&](const auto &group) {
            const auto count=std::get<::at1::effect_author::MeshDraw>(group.passes.front()).count/3;
            if (count>UINT32_MAX-SC.triangles || !append_authored_scene(target,group)) return false;
            SC.triangles+=count;
            return true;
        },[&](auto data,auto regs) { deliver(context,data,regs); });
}

#ifdef AT1_SCENE_GEOMETRY_DIAG
const char *draw_geometry_diagnostic(const ::at1::effect_author::Group &source,
        std::uint64_t frame, std::uint64_t layout, std::uint64_t &generation) noexcept {
    const auto target=scene_attachment();
    generation=target.generation;
    if (!generation || !target.color || !target.depth || source.surfaces.size()!=1 ||
        target.logical_w!=source.surfaces.front().clip.width || target.logical_h!=source.surfaces.front().clip.height)
        return "target-not-open";
    try {
        // Use the open generation's aperture without painting over its raw
        // mirror or depth. Only this diagnostic recording is offscreen.
        auto group=source;
        for (auto &entry:group.passes) {
            auto *draw=std::get_if<::at1::effect_author::MeshDraw>(&entry);
            if (!draw || !draw->geometry) return "draw-shape";
            auto geometry=std::make_shared<::at1::effect_author::MeshGeometry>(*draw->geometry);
            for (auto &v:geometry->vertices) v.clip[0]*=target.x_scale;
            draw->geometry=std::move(geometry);
        }
        return draw_authored_shadow(group,frame,layout) ? "recorded-diagnostic" : "painter-refused";
    } catch (const std::bad_alloc &) { return "allocation"; }
}
#endif

bool scene_authored_room() {
    static const std::size_t capacity = [] {
        const char *expand = std::getenv("AT1_AUTHORED_SCENE_EXPAND_QA");
        return expand && std::strcmp(expand,"1")==0 ? 192u : 32u;
    }();
    return live::LV.authored.size()<capacity;
}

#ifdef AT1_NATIVE_MODEL_SHADOW
SceneAuthoredHistory::SealedSuffix take_scene_authored_suffix(std::uint64_t picture,std::uint64_t layout) noexcept {
    auto &sealed=live::LV.sealed_authors;
    if (!picture || sealed.picture!=picture || !layout || sealed.layout!=layout) return {};
    return std::exchange(sealed,{});
}
#endif

bool scene_append(std::uint64_t generation, std::shared_ptr<const void> owned, RecordSceneWork record
#ifdef AT1_NATIVE_MODEL_SHADOW
                  , const ::at1::effect_author::Group *recipe
#endif
) {
    using namespace live;
    if (!owned || !record || !generation || scene_attachment().generation!=generation ||
        !scene_authored_room() || (!LV.ops.empty() && LV.ops.back().after>LV.at)) return false;
    // Let the tape grow geometrically; reserving just one extra slot on
    // every append can repeatedly copy the full tape. Commit both entries
    // or undo the owned entry if tape insertion fails.
    const auto index=LV.authored.size();
    SceneWork::AuthoredWork entry{std::move(owned),record
#ifdef AT1_NATIVE_MODEL_SHADOW
        ,{}
#endif
    };
#ifdef AT1_NATIVE_MODEL_SHADOW
    // Optional evidence must not change canonical admission under pressure.
    if (recipe && model_motion_enabled()) try {
        entry.recipe=SceneAuthoredHistory::retain(*recipe);
        entry.recipe_layout=authored_scene::layout.load(std::memory_order_acquire);
    } catch (const std::bad_alloc &) {}
#endif
    try {
        LV.authored.push_back(std::move(entry));
        push_op(LOp::Authored,SC.gen.get()).param=static_cast<std::uint32_t>(index);
    } catch (const std::bad_alloc &) {
        if (LV.authored.size()!=index) LV.authored.pop_back();
        return false;
    }
    return true;
}

bool scene_replace_rgb24_pair(SceneColorTarget target,std::span<const SceneRGB24Kick> kicks,
        void *context,PrepareSceneWork prepare,RecordSceneWork record) try {
    using namespace live;
    if ((kicks.size()!=28 && kicks.size()!=26) || !prepare || !record || !SC.valid || !SC.gen || !SC.depth || LV.cursor || LV.fringe_prepared ||
        !LV.strip_ops.empty() || !scene_authored_room() || (SC.selection && SC.selection!=SC.gen.get()) ||
        target!=SceneColorTarget{SC.fbp,SC.fbw,SC.fpsm} || SC.logical_w!=640 || SC.logical_h!=448) return false;
    if ((SC.color_pages&SC.depth_pages).any()) return false;
    for (const auto *scene:retained_scenes())
        if (scene->owned() && (scene->color_pages&SC.color_pages).any()) return false;

    const auto first=std::lower_bound(LV.ops.begin(),LV.ops.end(),kicks.front().command,
        [](const LOp &op,unsigned at) { return op.after<at; });
    if (std::size_t(LV.ops.end()-first)<kicks.size()) return false;
    const auto end=first+kicks.size();
    if (end!=LV.ops.end() && end->after<=kicks.back().command) return false;
    for (unsigned i=0;i<kicks.size();++i) {
        const auto &kick=kicks[i];
        const auto &op=first[i];
        if (op.after!=kick.command || op.kind!=LOp::Draw || op.g!=SC.gen.get() || op.src || op.clear ||
            op.strip_mirror || op.storage_depth || op.destination_snapshot || op.native_effect.view || op.run_count!=1) return false;
        const auto &run=LV.runs[op.run_first];
        const auto expected=classify(kick.setup,true);
        if (!expected.ok || run.vertices!=6 || run.shapes!=1 || run.native_effect || !(run.look==expected) ||
            run.scissor[0] || run.scissor[1] || run.scissor[2]!=SC.width || run.scissor[3]!=SC.height) return false;
        const auto *vertices=LV.vertices.data()+run.first_vertex;
        for (unsigned j=0;j<6;++j) {
            const auto &v=vertices[j];
            if (v.si!=vertices[0].si || v.si>=LV.setups.size()/kHwSetup) return false;
            const bool right=j==1 || j==3 || j==4, bottom=j==2 || j==4 || j==5;
            if (v.x!=scene_project_x(right ? 640.f : 0.f) || v.y!=float(32*(i/2+unsigned(bottom))) ||
                v.s!=(right ? 10248.f : 8.f) || v.t!=(bottom ? 520.f : 8.f) ||
                v.r!=float(kick.rgba&255u) || v.g!=float(kick.rgba>>8&255u) ||
                v.b!=float(kick.rgba>>16&255u) || v.a!=float(kick.rgba>>24)) return false;
        }
        const auto *setup=LV.setups.data()+vertices[0].si*kHwSetup;
        if (!std::equal(setup,setup+kSetupWords,kick.setup) || setup[40]!=1 || setup[41]!=32 ||
            setup[42]!=(639u<<16) || setup[43]!=(31u<<16)) return false;
    }
    const auto attachment=SceneAttachment{SC.gen->color_view,SC.gen->depth_view,SC.gen->id,
        SC.width,SC.height,SC.logical_w,SC.logical_h,SC.widescreen ? .75f : 1.f};
    auto work=prepare(context,attachment);
    if (!work) return false;
    const auto index=static_cast<unsigned>(LV.authored.size());
    LV.authored.push_back({std::move(work),record
#ifdef AT1_NATIVE_MODEL_SHADOW
        ,{}
#endif
    }); // last potentially fallible step
    const auto terminal=kicks.back().command+1;
    // Preserve indices already retained by unrelated scene receipts; an
    // absorbed entry opens no pass. Move only through the verified mirrors.
    for (auto at=first;at!=end;++at) {
        at->after=terminal;
        at->kind=LOp::Absorbed;
    }
    auto &last=*(end-1);
    last.kind=LOp::Authored;
    last.param=index;
    return true;
} catch (const std::bad_alloc &) { return false; }

bool scene_pending() { return live::SC.on && (live::LV.cursor < live::LV.ops.size() || !live::LV.strip_ops.empty()); }

bool scene_before(std::uint32_t command) { return live::LV.cursor < live::LV.ops.size() && live::LV.ops[live::LV.cursor].after <= command; }

static void scene_commit_party_group(live::PartyRecording &g,bool prepare) {
    using namespace live;
    struct Clear { PartyRecording &g; ~Clear() { g.discard(); } } clear{g};
    if (!prepare || !g.sealed || !SC.on || g.seal<LV.cursor || g.seal>=LV.ops.size()) return;
    const auto &seal=LV.ops[g.seal];
    if (seal.kind!=LOp::SceneSeal || !seal.g || seal.g->id!=g.gen || (!seal.pixels && !seal.texture_seal) ||
        unsigned(seal.g->w)!=g.width || unsigned(seal.g->h)!=g.height) return;
    namespace source=at1::ui_coordinates::source;
    std::scoped_lock lock(at1::hud_packets::mutex,at1::window_ui::display_mutex);
    if (!at1::hud_packets::enabled.load(std::memory_order_relaxed) ||
        g.ticket.epoch!=at1::hud_packets::epoch.load(std::memory_order_relaxed) ||
        !at1::window_ui::same_display(g.ticket.display,at1::window_ui::current_display)) return;

    constexpr int u=source::gs_units;
    source::Rect bounds{65535,65535,-65535,-65535};
    int card_right=-65535;
    const auto visible_y=[](const source::Rect &r) { return r.bottom>0 && r.top<source::height*u; };
    for (unsigned i=0;i<g.count;++i) {
        const auto &p=g.parts[i];
        const auto &r=p.bounds;
        if (!visible_y(r)) continue; // an X-only move cannot reveal a vertically clipped card
        bounds={std::min(bounds.left,r.left),std::min(bounds.top,r.top),
                std::max(bounds.right,r.right),std::max(bounds.bottom,r.bottom)};
        if (p.card) card_right=std::max(card_right,r.right);
    }
    if (card_right<=0 || card_right>source::width*u) return;
    // Preserve the party card's authored right inset, but include the Burst
    // extent so a gauge extending further right can limit the entire move.
    constexpr source::Rect aperture{-source::width*u/6,0,source::width*u*7/6,source::height*u};
    if (bounds.left<aperture.left || bounds.right>aperture.right) return;
    constexpr auto policy=at1::ui_layout::battle_party;
    if (policy.anchor==at1::ui_layout::SceneAnchor::authored) return;
    const auto offset=source::dock_group(bounds,aperture,
        source::AxisDock{at1::ui_coordinates::Edge::end,source::width*u-card_right+policy.extra_inset16});
    if (!offset || offset->dx16<=0) return;
    // One even-source-pixel rounding preserves integer Canvas origins and
    // the indexed cell sampler's half-projected-pixel phase.
    const unsigned dx=unsigned(offset->dx16)/(2*u)*2;
    if (!dx) return;
    const float projected=0.75f*dx;
    struct Edit { std::uint32_t x{}, width{}; };
    std::array<Edit,kScenePartyParts> edits{};
    std::size_t last_op=LV.cursor,last_vertex=0;
    const auto owns=[&](const LOp &o,LOp::Kind kind) {return o.kind==kind && o.g==seal.g;};
    for (unsigned i=0;i<g.count;++i) {
        const auto &member=g.parts[i];
        if (member.op<last_op || member.op>=g.seal) return;
        const auto &op=LV.ops[member.op];
        const auto &r=member.bounds;
        last_op=member.op;
        if (member.canvas) {
            if (!owns(op,LOp::SceneCanvas) || !op.canvas_scratch || op.param%sizeof(ScenePartyParam) ||
                op.param/sizeof(ScenePartyParam)>=detail::scene_params.size()) return;
            const auto &p=detail::scene_params[op.param/sizeof(ScenePartyParam)];
            if (p[0]!=g.target[0] || p[1]!=g.target[1] || p[11]!=g.target[2] || p[13]!=0 ||
                p[17]!=source::width || p[18]!=source::height || p[23]!=1 || p[24]!=0 || p[27]!=1 ||
                p[19]!=op.rect[0] || p[20]!=op.rect[1] || p[21]!=op.rect[2] || p[22]!=op.rect[3] ||
                p[25]!=unsigned(r.left/u) || p[26]!=unsigned(r.top/u) ||
                p[4]!=unsigned((r.right-r.left)/u) || p[5]!=unsigned((r.bottom-r.top)/u)) return;
            const auto left=source::wide_x(r.left/double(u)+dx)*g.width/source::width;
            const auto right=source::wide_x(r.right/double(u)+dx)*g.width/source::width;
            if (!(right>left) || left<0 || right>g.width) return;
            auto &e=edits[i];
            e.x=std::uint32_t(std::floor(left));
            e.width=std::uint32_t(std::ceil(right))-e.x;
            if (e.width>wgpuTextureGetWidth(op.canvas_scratch)) return;
        } else {
            if (!owns(op,LOp::Draw) || op.destination_snapshot || (op.src && op.src!=op.g) ||
                member.run<op.run_first || member.run-op.run_first>=op.run_count || member.run>=LV.runs.size() ||
                member.vertex<last_vertex || member.vertex+6>LV.vertices.size()) return;
            const auto &run=LV.runs[member.run];
            if (member.vertex<run.first_vertex || member.vertex+6>std::size_t(run.first_vertex)+run.vertices ||
                run.scissor[0] || run.scissor[2]!=g.width) return;
            if (member.phase!=no_party_field) {
                if (member.phase>=LV.setups.size() || LV.setups[member.phase]!=1) return;
                for (unsigned k=0;k<6;++k) if (std::size_t(LV.vertices[member.vertex+k].si)*kHwSetup+47!=member.phase) return;
            }
            if (member.copy!=no_party_field) {
                if (member.copy<LV.cursor || member.copy+1!=member.op ||
                    !owns(LV.ops[member.copy],LOp::Copy) || op.src!=op.g) return;
                const auto x0=std::floor(source::wide_x(std::floor(r.left/double(u))+dx)*g.width/source::width)-1;
                const auto x1=std::ceil(source::wide_x(std::ceil(r.left/double(u))+(r.right-r.left)/double(u)+dx)*g.width/source::width)+1;
                auto &e=edits[i];
                e.x=std::uint32_t(std::max(0.0,x0));
                const auto right=std::uint32_t(std::clamp(x1,0.0,double(g.width)));
                if (right<=e.x) return;
                e.width=right-e.x;
            }
            last_vertex=member.vertex+6;
        }
    }
    // Validate every handle before changing one: all operations retain their
    // original command position, and shared uniforms keep the canonical lanes.
    for (unsigned i=0;i<g.count;++i) {
        const auto &member=g.parts[i];
        if (!visible_y(member.bounds)) continue;
        const auto &e=edits[i];
        if (member.canvas) {
            auto &op=LV.ops[member.op];
            auto &p=detail::scene_params[op.param/sizeof(ScenePartyParam)];
            p[19]=op.rect[0]=e.x; p[21]=op.rect[2]=e.width; p[25]+=dx;
        } else {
            for (unsigned k=0;k<6;++k) LV.vertices[member.vertex+k].x+=projected;
            if (member.phase!=no_party_field) LV.setups[member.phase]=3*dx+1;
            if (member.copy!=no_party_field) {
                auto &copy=LV.ops[member.copy]; copy.rect[0]=e.x; copy.rect[2]=e.width;
            }
        }
    }
}

static void scene_commit_party(bool prepare) {
    auto &owner=live::scene_party;
    if(owner.closed) return;
    owner.closed=true;
    for(auto &g:owner.groups) if(g.count) scene_commit_party_group(g,prepare);
}

static void scene_commit_feedback_aprons() {
    using namespace live;
    // At the last mutable boundary, prove there is no foreign canonical
    // writer between the original identity copy and its ordered quad. Palette
    // loads can split these direct-color batches without changing any RGB/Z.
    if (const auto command_at=detail::scene_command_at) for (const auto &pair : SC.completed_aprons) {
        if (pair.copy_op < LV.cursor || pair.copy_op >= LV.ops.size() ||
            pair.setup+kHwSetup > LV.setups.size() || LV.setups[pair.setup+41] != 8u) continue;
        const auto &copy = LV.ops[pair.copy_op];
        if (copy.kind != LOp::Draw || !copy.g || copy.g->id != pair.generation || !copy.src ||
            copy.src == copy.g || copy.after != pair.at[0]) continue;
        bool ordered = true;
        for (auto i=pair.at[0]; ; ++i) {
            const bool draw = i==pair.at[0] || i==pair.at[1] || i==pair.at[2];
            const auto expected = i==pair.at[0] && pair.frozen_copy ? SceneCommand::frozen_raster :
                draw ? SceneCommand::raster : SceneCommand::palette;
            if (command_at(i) != expected) { ordered=false; break; }
            if (i==pair.at[2]) break;
        }
        if (!ordered) continue;
        // The identity copy uses zero translation/phase here. A full aligned
        // record carries a private apron descriptor, not a new GS setup.
        const auto tail = static_cast<std::uint32_t>(LV.setups.size());
        LV.setups.resize(std::size_t(tail)+kHwSetup,0);
        auto *w = LV.setups.data()+pair.setup;
        w[41] |= scene_feedback_apron::flag;
        w[42] = tail;
        w[43] = pair.rgba;
        const auto project = [&](scene_feedback_apron::Point v) {
            return scene_feedback_apron::Point{0.75f*v.x + 8.0f*pair.target[1],v.y};
        };
        for (unsigned i=0; i<4; ++i) {
            const auto a=project(pair.quad[i]), b=project(pair.quad[(i+1)&3u]);
            const float inv=1.0f/std::hypot(b.x-a.x,b.y-a.y);
            const float nx=(b.y-a.y)*inv, ny=(a.x-b.x)*inv;
            LV.setups[tail+3*i]   = std::bit_cast<std::uint32_t>(nx);
            LV.setups[tail+3*i+1] = std::bit_cast<std::uint32_t>(ny);
            LV.setups[tail+3*i+2] = std::bit_cast<std::uint32_t>(-nx*a.x-ny*a.y);
        }
        LV.setups[tail+12] = static_cast<std::uint32_t>(copy.g->w);
    }
    SC.feedback_apron = {};
    SC.completed_aprons.clear();
}

void scene_prepare(WGPUBuffer scene_arena) {
    using namespace live;
    scene_commit_feedback_aprons();
    if (LV.fringe_lifetime != UINT64_MAX) ++LV.fringe_lifetime;
    LV.fringe_prepared = true;
    Context &c = *g_gpu.ctx;
    const auto grow = [&](WGPUBuffer &buf, std::uint64_t &cap, std::uint64_t need, WGPUBufferUsage usage) {
        if (need <= cap && buf) return false;
        if (buf) memlog::del_buffer(buf);
        cap = std::max<std::uint64_t>(std::max<std::uint64_t>(cap * 2, 1u << 16), need);
        buf = make_buffer(c, cap, usage);
        return true;
    };
    bool changed = scene_arena != LV.scene_arena;
    LV.scene_arena = scene_arena;
    changed |= grow(LV.vbuf, LV.vcap, LV.vertices.size() * sizeof(Vtx), WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst);
    changed |= grow(LV.sbuf, LV.scap, LV.setups.size() * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    if (changed) ++LV.render_gen;
    const std::uint64_t vb = LV.vertices.size() * sizeof(Vtx), sb = LV.setups.size() * 4;
    if (vb || sb || scene_pending()) scene_portrait_close(true);
    if (vb || sb || scene_pending()) scene_commit_party(true);
    // Portrait edits consumed original indices. Now publish each complete
    // group before the first following reader at the same command boundary.
    for (auto i=LV.strip_ops.size(); i; i-=3) {
        const auto end = LV.strip_ops.begin()+i;
        const auto begin = end-3;
        const auto pos = std::lower_bound(LV.ops.begin(),LV.ops.end(),begin->after,
            [](const LOp &op, unsigned at) { return op.after < at; });
        auto mirror = pos;
        // Only certified mirrors can lie inside the group: every other
        // native op was a barrier. They read the same disjoint version and
        // can share the scene pass without changing the authoritative order.
        while (mirror != LV.ops.begin() && (mirror-1)->strip_mirror && (mirror-1)->after>=begin->x) {
            --mirror;
            mirror->after = begin->after;
            mirror->strip_source = {};
        }
        LV.ops.insert(mirror,begin,end);
    }
    LV.strip_ops.clear();
    if (const auto command_at=detail::scene_command_at; command_at && LV.ops.size()>1) {
        // Only move adjacent scene mirrors past their own ordinary GS
        // raster and intervening palette loads. A legacy strip reads a
        // common disjoint VRAM footprint; a native CT16-only op reads the
        // exact same renderer-owned texture version instead. Neither GS
        // command can observe the native color/depth writes. Mixed-material
        // draws, snapshots, producers and transfers stay ordered barriers.
        // This only changes pass placement, never GS order or native draws.
        auto at = LV.ops.front().after, first = at;
        for (std::size_t i=1; i<LV.ops.size(); ++i) {
            const auto &prev = LV.ops[i-1];
            auto &next = LV.ops[i];
            const auto end = next.after;
            const bool strips = prev.strip_source[1] && prev.strip_source==next.strip_source;
            const bool native = prev.native_effect_only && next.native_effect_only;
            bool joined = at<end && (strips || native) &&
                          prev.native_effect==next.native_effect && prev.native_effect_frame==next.native_effect_frame &&
                          prev.g==next.g && prev.storage_depth==next.storage_depth &&
                          command_at(at)==SceneCommand::raster;
            for (auto j=at+1; joined && j<end; ++j) joined = command_at(j)==SceneCommand::palette;
            if (joined) next.after = first;
            else first = end;
            at = end;
        }
    }
    if (g_memlog) memlog::S.upload_bytes += vb + sb, memlog::S.sub_upload += vb + sb;
    if (vb) wgpuQueueWriteBuffer(c.queue, LV.vbuf, 0, LV.vertices.data(), vb);
    if (sb) wgpuQueueWriteBuffer(c.queue, LV.sbuf, 0, LV.setups.data(), sb);
}

namespace live {
// Separate from scene admission/selection: this observer runs only after an
// actual native sampler draw is encoded. Multiple compatible strips can share
// one source binding and yield one line. No output outside the scene QA range.
void audit_native_effect(const LOp &op) {
    static const auto range = [] {
        const auto env = os::env("PS2_GPU_SCENE_AUDIT");
        const auto sep = env.find(',');
        std::array<std::uint64_t,2> frames{};
        if (sep == std::string::npos) return frames;
        const auto *mid = env.data()+sep, *end = env.data()+env.size();
        const auto first = std::from_chars(env.data(),mid,frames[0]);
        const auto last = std::from_chars(mid+1,end,frames[1]);
        if (first.ec != std::errc{} || last.ec != std::errc{} || first.ptr != mid || last.ptr != end ||
            !frames[0] || frames[1]<frames[0] || frames[1]-frames[0]>=4096) frames = {};
        return frames;
    }();
    static unsigned budget = 4096;
    if (!range[0] || op.native_effect_frame<range[0] || op.native_effect_frame>range[1] || !budget) return;
    --budget;
    const auto &s = op.native_effect;
    std::fprintf(stderr,"[at1-native-ct16-consume] frame=%llu scene_gen=%llu command=%u generation=%llu src=%x/%u/%x logical=%ux%u\n",
        static_cast<unsigned long long>(op.native_effect_frame), static_cast<unsigned long long>(op.g->id),
        op.after, static_cast<unsigned long long>(s.generation), s.tbp, s.tbw, s.psm, s.width, s.height);
}

WGPUBindGroup render_group_of(Gen &g, WGPUBuffer view_buf, WGPUTextureView source = nullptr,
                              WGPUTextureView destination = nullptr) {
    Context &c = *g_gpu.ctx;
    const bool transient = view_buf || source || destination;
    if (!transient && g.render_group && g.render_gen == LV.render_gen) return g.render_group;
    WGPUBindGroupEntry re[8] = {};
    for (int i = 0; i < 8; ++i) re[i] = WGPU_BIND_GROUP_ENTRY_INIT, re[i].binding = static_cast<std::uint32_t>(i), re[i].size = WGPU_WHOLE_SIZE;
    re[0].buffer = LV.sbuf;
    re[1].buffer = LV.scene_arena ? LV.scene_arena : LV.dummy_buf;
    re[2].buffer = view_buf ? view_buf : g.view_buf;
    re[3].buffer = c.vram;
    re[4].buffer = c.tables;
    re[5].buffer = c.clut;
    re[6].textureView = source ? source : LV.dummy_view;
    re[7].textureView = destination ? destination : LV.dummy_view;
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g_gpu.render_layout;
    d.entryCount = 8;
    d.entries = re;
    WGPUBindGroup grp = memlog::new_group(c.device, &d);
    if (transient) return grp; // caller owns a group that borrows its extra source/view
    if (g.render_group) memlog::del_group(g.render_group);
    g.render_group = grp;
    g.render_gen = LV.render_gen;
    return grp;
}

WGPUBindGroup src_group_of(Gen &g, Gen &src) {
    Gen::SrcGroup *slots = g.src_groups;
    for (int i = 0; i < 4; ++i) {
        if (slots[i].group && slots[i].src == src.id && slots[i].gen == LV.render_gen) {
            const Gen::SrcGroup hit = slots[i];
            for (int k = i; k > 0; --k) slots[k] = slots[k - 1];
            slots[0] = hit;
            return hit.group;
        }
    }
    Context &c = *g_gpu.ctx;
    WGPUBindGroupEntry re[8] = {};
    for (int i = 0; i < 8; ++i) re[i] = WGPU_BIND_GROUP_ENTRY_INIT, re[i].binding = static_cast<std::uint32_t>(i), re[i].size = WGPU_WHOLE_SIZE;
    re[0].buffer = LV.sbuf;
    // Exact source-over can read both its destination snapshot and an
    // immutable source material (the whole retail title layer).
    re[1].buffer = LV.scene_arena ? LV.scene_arena : LV.dummy_buf;
    re[2].buffer = g.view_buf;
    re[3].buffer = c.vram;
    re[4].buffer = c.tables;
    re[5].buffer = c.clut;
    re[6].textureView = &src == &g ? g.shadow_view : src.color_view;
    re[7].textureView = LV.dummy_view;
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g_gpu.render_layout;
    d.entryCount = 8;
    d.entries = re;
    WGPUBindGroup grp = memlog::new_group(c.device, &d);
    if (slots[3].group) memlog::del_group(slots[3].group);
    for (int k = 3; k > 0; --k) slots[k] = slots[k - 1];
    slots[0] = {src.id, LV.render_gen, grp};
    return grp;
}

} // namespace live

WGPUComputePassEncoder scene_encode(WGPUCommandEncoder enc, std::uint32_t upto, WGPUComputePassEncoder pass,
                                       WGPUBindGroup scene_data) {
    using namespace live;
    WGPUComputePassEncoder cp = pass;
    const auto open = [&] {
        if (!cp) cp = memlog::begin_compute(enc, nullptr);
    };
    const auto close = [&] {
        if (cp) {
            wgpuComputePassEncoderEnd(cp);
            wgpuComputePassEncoderRelease(cp);
            cp = nullptr;
        }
    };
    if (scene_before(upto)) scene_portrait_close(false); // direct encode cannot admit an unprepared edit
    if (scene_before(upto)) scene_commit_party(false);
#ifdef AT1_NATIVE_MODEL_SHADOW
    const bool keep_authored_suffix=model_motion_enabled();
#endif
    while (LV.cursor < LV.ops.size() && LV.ops[LV.cursor].after <= upto) {
        const LOp &op = LV.ops[LV.cursor++];
#ifdef AT1_NATIVE_MODEL_SHADOW
        if (keep_authored_suffix && op.g && op.kind!=LOp::Authored && op.kind!=LOp::SceneSeal && op.kind!=LOp::Absorbed)
            op.g->authors.barrier(); // native/legacy writes not in our typed suffix
#endif
        switch (op.kind) {
        case LOp::Absorbed: break;
        case LOp::Authored: {
            close();
            const auto &work=LV.authored[op.param];
            const auto record=work.record;
            std::array<const void *,kSceneAuthoredLimit> ordered;
            ordered[0]=work.owned.get();
#ifdef AT1_NATIVE_MODEL_SHADOW
            if (keep_authored_suffix) op.g->authors.append(work.recipe,LV.author_submit,work.recipe_layout);
#endif
            std::size_t count=1;
            while (count<ordered.size() && LV.cursor<LV.ops.size()) {
                const auto &next=LV.ops[LV.cursor];
                if (next.kind!=LOp::Authored || next.after!=op.after || next.g!=op.g) break;
                const auto &next_work=LV.authored[next.param];
                if (next_work.record!=record) break;
#ifdef AT1_NATIVE_MODEL_SHADOW
                if (keep_authored_suffix) op.g->authors.append(next_work.recipe,LV.author_submit,next_work.recipe_layout);
#endif
                ordered[count++]=next_work.owned.get();
                ++LV.cursor;
            }
            record(enc,std::span(ordered).first(count));
            break;
        }
        case LOp::OwnedImport:
        case LOp::OwnedExport: {
            // Keep the transfers at the same command indices, but use the
            // adjacent GS compute pass. WebGPU synchronizes storage access
            // per dispatch; draws and copies still end the pass below.
            open();
            const bool importing = op.kind == LOp::OwnedImport;
            wgpuComputePassEncoderSetPipeline(cp, importing ? g_gpu.owned_import : g_gpu.owned_export);
            wgpuComputePassEncoderSetBindGroup(cp,0,scene_data,1,&op.param);
            wgpuComputePassEncoderSetBindGroup(cp,1,importing ? OT.import_group : OT.export_group,0,nullptr);
            const auto n = LV.ctx.scale;
            wgpuComputePassEncoderDispatchWorkgroups(cp,(op.rect[2]*n+7)/8,(op.rect[3]*n+7)/8,1);
            break;
        }
        case LOp::Copy: {  // the box a batch reads of the picture it draws on, into the picture's shadow copy
            close();
            WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT, to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.g->color;
            from.origin = {op.rect[0], op.rect[1], 0};
            to.texture = op.g->shadow;
            to.origin = from.origin;
            const WGPUExtent3D size = {op.rect[2], op.rect[3], 1};
            wgpuCommandEncoderCopyTextureToTexture(enc, &from, &to, &size);
            break;
        }
        case LOp::SceneCanvas: {
            close();
            open();
            wgpuComputePassEncoderSetPipeline(cp, g_gpu.scene_canvas);
            wgpuComputePassEncoderSetBindGroup(cp, 0, scene_data, 1, &op.param);
            wgpuComputePassEncoderSetBindGroup(cp, 1, op.canvas_group, 0, nullptr);
            wgpuComputePassEncoderDispatchWorkgroups(cp, (op.rect[2] + 7) / 8, (op.rect[3] + 7) / 8, 1);
            close();
            auto from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            auto to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.canvas_scratch;
            to.texture = op.g->color;
            to.origin = {op.rect[0], op.rect[1], 0};
            const WGPUExtent3D size = {op.rect[2], op.rect[3], 1};
            wgpuCommandEncoderCopyTextureToTexture(enc, &from, &to, &size);
            break;
        }
        case LOp::SceneFork: {
            close();
            auto from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            auto to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.src->color;
            to.texture = op.g->color;
            const WGPUExtent3D size = {static_cast<std::uint32_t>(op.g->w),static_cast<std::uint32_t>(op.g->h),1};
            wgpuCommandEncoderCopyTextureToTexture(enc,&from,&to,&size);
            break;
        }
        case LOp::SceneSeal: {
            close();
#ifdef AT1_NATIVE_MODEL_SHADOW
            if (keep_authored_suffix)
                LV.sealed_authors=op.g->authors.take(op.picture,op.g->id,op.picture_layout);
#endif
            if (op.texture_seal) break;
            WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.g->color;
            WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
            to.buffer = op.pixels;
            to.layout.bytesPerRow = op.x;
            to.layout.rowsPerImage = static_cast<std::uint32_t>(op.g->h);
            const WGPUExtent3D size = {static_cast<std::uint32_t>(op.g->w), static_cast<std::uint32_t>(op.g->h), 1};
            wgpuCommandEncoderCopyTextureToBuffer(enc, &from, &to, &size);
            break;
        }
        case LOp::Draw: {
            close();
            Gen &g = *op.g;
            WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.view = g.color_view;
            color.loadOp = op.clear ? WGPULoadOp_Clear : WGPULoadOp_Load;
            color.storeOp = WGPUStoreOp_Store;
            WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view = g.depth_view;
            depth.depthLoadOp = op.clear ? WGPULoadOp_Clear : WGPULoadOp_Load;
            depth.depthClearValue = 0.0f;
            depth.depthStoreOp = WGPUStoreOp_Store;
            WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            rd.colorAttachmentCount = 1;
            rd.colorAttachments = &color;
            rd.depthStencilAttachment = op.storage_depth ? nullptr : &depth;
            WGPURenderPassEncoder rp = memlog::begin_render(enc, &rd);
            wgpuRenderPassEncoderSetVertexBuffer(rp, 0, LV.vbuf, 0, WGPU_WHOLE_SIZE);
            const auto source = op.src ? (op.src==&g ? g.shadow_view : op.src->color_view) : op.native_effect.view;
            const auto group = op.destination_snapshot ? render_group_of(g,nullptr,source,g.shadow_view) :
                op.src ? src_group_of(g, *op.src) : render_group_of(g, nullptr, op.native_effect.view);
            wgpuRenderPassEncoderSetBindGroup(rp, 0, group, 0, nullptr);
            const auto shares_pass = [&](const LOp &next, const LOp &previous) {
                return next.kind == LOp::Draw && !next.clear && next.g == op.g && next.src == op.src &&
                    next.after == previous.after && next.storage_depth == op.storage_depth &&
                    next.destination_snapshot == op.destination_snapshot &&
                    next.native_effect == op.native_effect && next.native_effect_frame == op.native_effect_frame;
            };
            // card batches that follow one another on one picture (nothing between them that writes back or loads) are drawn in one render pass
            const LOp *cur_op = &op;
            // the pass's state: a pipeline, scissor or blend constant is set only when it changes (every command costs wgpu time when the encoder is finished)
            WGPURenderPipeline cur_pipe = nullptr;
            std::uint32_t cur_sc[4] = {~0u, ~0u, ~0u, ~0u};
            double cur_bc = -1.0;
            bool report_native_effect = bool(op.native_effect.view);
            for (;;) {
            for (std::uint32_t ri = cur_op->run_first; ri < cur_op->run_first + cur_op->run_count; ++ri) {
                Run &r = LV.runs[ri];
                if (std::memcmp(cur_sc, r.scissor, sizeof cur_sc) != 0) {
                    wgpuRenderPassEncoderSetScissorRect(rp, r.scissor[0], r.scissor[1], r.scissor[2], r.scissor[3]);
                    std::memcpy(cur_sc, r.scissor, sizeof cur_sc);
                }
                if (r.look.blend && (r.look.src == kConst || r.look.src == kInvConst || r.look.dst == kConst || r.look.dst == kInvConst) && cur_bc != r.look.constant) {
                    const WGPUColor bc = {r.look.constant, r.look.constant, r.look.constant, r.look.constant};
                    wgpuRenderPassEncoderSetBlendConstant(rp, &bc);
                    cur_bc = r.look.constant;
                }
                const auto draw = [&](bool depth_only, bool alpha_only, std::uint32_t first, std::uint32_t vertices) {
                    if (WGPURenderPipeline p = pipeline_for(r.look, depth_only, alpha_only)) {
                        if (p != cur_pipe) wgpuRenderPassEncoderSetPipeline(rp, p), cur_pipe = p;
                        wgpuRenderPassEncoderDraw(rp, vertices, 1, first, 0);
                        if (report_native_effect && r.native_effect) {
                            audit_native_effect(op);
                            report_native_effect = false;
                        }
                    }
                };
                const auto piece = [&](std::uint32_t first, std::uint32_t vertices) {
                    if (r.look.alpha_two && !g_dual) draw(false, true, first, vertices);  // the alpha channel first (it only tests depth), then colour (which writes it)
                    draw(false, false, first, vertices);
                    if (r.look.pabe_pass == 1) {
                        // Complete both mutually exclusive alpha gates for this
                        // shape before the next shape can observe its color/Z.
                        const auto plain = pabe_unblended(r.look);
                        if (auto p = pipeline_for(plain, false, false)) {
                            if (p != cur_pipe) wgpuRenderPassEncoderSetPipeline(rp, p), cur_pipe = p;
                            wgpuRenderPassEncoderDraw(rp, vertices, 1, first, 0);
                        }
                    }
                    if (r.look.two_pass) draw(true, false, first, vertices);
                };
                if (split_draws(r.look)) {
                    if (!r.shapes) continue;
                    const bool fixed = r.counts.empty();
                    const auto stride = fixed ? r.vertices / r.shapes : 0;
                    std::uint32_t at = r.first_vertex;
                    for (std::uint32_t sh = 0; sh < r.shapes; ++sh) {
                        const auto vertices = fixed ? stride : r.counts[sh];
                        piece(at, vertices);
                        at += vertices;
                    }
                } else {
                    auto vertices = r.vertices;
                    if (cur_op->strip_mirror) {
                        const auto compatible = [&](const Run &next) {
                            return next.look == r.look && next.native_effect == r.native_effect &&
                                next.first_vertex == r.first_vertex+vertices &&
                                !std::memcmp(next.scissor,r.scissor,sizeof r.scissor);
                        };
                        while (ri+1 < cur_op->run_first+cur_op->run_count && compatible(LV.runs[ri+1]))
                            vertices += LV.runs[++ri].vertices;
                        if (ri+1 == cur_op->run_first+cur_op->run_count) {
                            while (LV.cursor < LV.ops.size()) {
                                const auto &next = LV.ops[LV.cursor];
                                if (!next.strip_mirror || !shares_pass(next,*cur_op) ||
                                    next.run_count!=1 || !compatible(LV.runs[next.run_first])) break;
                                vertices += LV.runs[next.run_first].vertices;
                                cur_op = &LV.ops[LV.cursor++];
                                ri = cur_op->run_first;
                            }
                        }
                    }
                    piece(r.first_vertex, vertices);
                }
            }
            if (LV.cursor < LV.ops.size() && shares_pass(LV.ops[LV.cursor],*cur_op)) {
                cur_op = &LV.ops[LV.cursor++];
                continue;
            }
            break;
            }
            wgpuRenderPassEncoderEnd(rp);
            wgpuRenderPassEncoderRelease(rp);
            if (op.native_effect.view || op.destination_snapshot) memlog::del_group(group);
            break;
        }
        }
    }
    // The caller resets its GS pipeline/bindings before dispatching again,
    // and ends any pass still open at the end of the source command stream.
    return cp;
}

void scene_submitted() {
    using namespace live;
    SC.feedback_apron = {};
    SC.completed_aprons.clear();
    if (LV.fringe_lifetime != UINT64_MAX) ++LV.fringe_lifetime;
    LV.fringe_prepared = false;
    scene_portrait_discard(PortraitDiscard::All);
    ++scene_portraits.recording;
    scene_portraits.closed = false;
    scene_party.discard();
    scene_party.closed=false;
    scene_mirrors.clear();
    for (const auto &op : LV.ops) {
        if (op.kind != LOp::SceneCanvas) continue;
        memlog::del_group(op.canvas_group);
        wgpuTextureRelease(op.canvas_scratch);
    }
    LV.ops.clear();
    LV.authored.clear();
#ifdef AT1_NATIVE_MODEL_SHADOW
    if (LV.author_submit)
        LV.author_submit=LV.author_submit==UINT64_MAX ? 0 : LV.author_submit+1;
#endif
    LV.sealed_colors.clear();
    LV.cursor = 0;
    LV.ct24_mirrors = 0;
    LV.owned_lists = 0;
    LV.strip_samples = 0;
    LV.vertices.clear();
    LV.setups.clear();
    LV.runs.clear();
    // Reuse detached attachments only after all commands referring to their
    // Gen have been recorded and every presentation lease has expired. Queue
    // ordering protects already-submitted draws; no host GPU wait is needed.
    // Bound the pool independently of resolution and slow presentation.
    constexpr std::uint64_t pool_limit = 128ull<<20;
    const auto bytes = [](const Gen &g) { return std::uint64_t(g.w)*g.h*(4u+(g.depth?4u:0u)+(g.shadow?4u:0u)); };
    for (auto &retired : LV.retired) {
        if (!retired || bytes(*retired)>pool_limit) continue;
        auto *slot = &LV.recycled.front();
        for (auto &spare : LV.recycled)
            if (!spare) { slot=&spare; break; }
            else if (spare->sealed_color.expired()) slot=&spare;
        std::uint64_t total=bytes(*retired);
        for (const auto &spare : LV.recycled) if (&spare!=slot && spare) total+=bytes(*spare);
        if (total<=pool_limit) {
            // Cached groups can retain other generations' sampled views.
            // Release those hidden owners before charging only our planes.
            if (retired->render_group) memlog::del_group(retired->render_group);
            retired->render_group=nullptr; retired->render_gen=0;
            for (auto &source:retired->src_groups) {
                if (source.group) memlog::del_group(source.group);
                source={};
            }
            *slot=std::move(retired);
        }
    }
    LV.retired.clear();
}

void memlog_report(void *instance, void *queue, std::uint64_t frame) {
    using namespace live;
    if (queue) {  // one callback per submit: submits minus callbacks is how far the card is behind
        WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *, void *) { memlog::S.done.fetch_add(1); };
        wgpuQueueOnSubmittedWorkDone(static_cast<WGPUQueue>(queue), cb);
        const std::uint64_t sub = memlog::S.submits.fetch_add(1) + 1, done = memlog::S.done.load();
        if (sub > done) memlog::S.max_inflight = std::max(memlog::S.max_inflight, sub - done);
        memlog::S.max_passes = std::max(memlog::S.max_passes, memlog::S.sub_passes);
        memlog::S.max_upload = std::max(memlog::S.max_upload, memlog::S.sub_upload);
        memlog::S.sub_passes = memlog::S.sub_upload = 0;
    }
    static std::uint64_t next = 0;
    static const auto t0 = std::chrono::steady_clock::now();
    static memlog::Tally p_tex, p_buf, p_grp, p_rpipe, p_enc, p_rp, p_cp;
    if (frame < next) return;
    next = frame + g_memlog_every;
    const auto ull = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    const auto mb = [](std::uint64_t v) { return static_cast<double>(v) / 1048576.0; };
    memlog::Tally tex, buf, grp, rpipe, enc, rp, cp;
    std::uint64_t tex_live = 0, buf_live = 0;
    {
        std::lock_guard<std::mutex> lock(memlog::S.m);
        tex = memlog::S.tex, buf = memlog::S.buf, grp = memlog::S.grp, rpipe = memlog::S.rpipe, enc = memlog::S.enc, rp = memlog::S.rp, cp = memlog::S.cp;
    }
    tex_live = tex.made_bytes - tex.freed_bytes, buf_live = buf.made_bytes - buf.freed_bytes;
    const memlog::Split sp = memlog::split_mb();
    WGPUGlobalReport r{};
    if (instance) wgpuGenerateReport(static_cast<WGPUInstance>(instance), &r);
    const WGPUHubReport &h = r.hub;
    std::fprintf(stderr,
                 "[memlog] frame=%llu t=%.1f rss=%.1f card_tex=%llu card_tex_mb=%.1f card_buf=%llu card_buf_mb=%.1f card_bg=%llu card_rpipe=%llu"
                 " made_tex=%llu made_buf=%llu made_bg=%llu made_rpipe=%llu made_enc=%llu made_rp=%llu made_cp=%llu"
                 " rss_anon=%.1f rss_file=%.1f rss_shmem=%.1f commit=%.1f upload_mb=%.1f threads=%ld submits=%llu inflight=%llu max_inflight=%llu w_buf=%llu/%llu w_tex=%llu/%llu w_view=%llu w_bg=%llu/%llu w_rpipe=%llu w_cpipe=%llu w_cmdbuf=%llu w_shader=%llu w_layout=%llu w_playout=%llu w_query=%llu",
                 ull(frame), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), memlog::resident_mb(), ull(tex.made - tex.freed), mb(tex_live), ull(buf.made - buf.freed), mb(buf_live),
                 ull(grp.made - grp.freed), ull(rpipe.made - rpipe.freed), ull(tex.made - p_tex.made), ull(buf.made - p_buf.made), ull(grp.made - p_grp.made), ull(rpipe.made - p_rpipe.made),
                 ull(enc.made - p_enc.made), ull(rp.made - p_rp.made), ull(cp.made - p_cp.made), sp.anon, sp.file, sp.shmem, sp.commit, mb(memlog::S.upload_bytes), sp.threads, ull(memlog::S.submits.load()), ull(memlog::S.submits.load() - memlog::S.done.load()), ull(memlog::S.max_inflight), ull(h.buffers.numAllocated), ull(h.buffers.numKeptFromUser), ull(h.textures.numAllocated),
                 ull(h.textures.numKeptFromUser), ull(h.textureViews.numAllocated), ull(h.bindGroups.numAllocated), ull(h.bindGroups.numKeptFromUser), ull(h.renderPipelines.numAllocated),
                 ull(h.computePipelines.numAllocated), ull(h.commandBuffers.numAllocated), ull(h.shaderModules.numAllocated), ull(h.bindGroupLayouts.numAllocated), ull(h.pipelineLayouts.numAllocated),
                 ull(h.querySets.numAllocated));
    std::fprintf(stderr, " scene_retired=%zu scene_pipes=%zu scene_shadow_mb=%.1f max_passes=%llu max_upload_mb=%.1f\n",
                 LV.retired.size(), g_gpu.pipelines.size(), mb(g_scene_shadow_bytes), ull(memlog::S.max_passes), mb(memlog::S.max_upload));
    p_tex = tex, p_buf = buf, p_grp = grp, p_rpipe = rpipe, p_enc = enc, p_rp = rp, p_cp = cp;
    memlog::S.max_passes = memlog::S.max_upload = 0;
    memlog::S.max_inflight = 0;
    memlog::S.upload_bytes = 0;
}

} // namespace ps2::gs::gpu::hw
