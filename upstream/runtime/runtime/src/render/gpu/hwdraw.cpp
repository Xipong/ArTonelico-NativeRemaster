// Native PC scene rendering, ordered with canonical GPU graphics commands.
#include "hwdraw.hpp"
#include "native_pc_material.hpp"
#include "at1/effect_trig.hpp"
#include "scene_bank_copy.hpp"
#include "scene_snapshot_batch.hpp"
#include "native_depth_sync.hpp"
#include "native_parameter_arena.hpp"
#include "world_mesh_cache.hpp"
#include "world_mesh_packing.hpp"
#include "native_texture_cache.hpp"
#include "native_surface_resample.hpp"
#include "at1_camera_projection.hpp"
#include "at1_native_ui_bridge.hpp"
#include "at1_ui_layout_data.hpp"
#include "at1_window_ui.hpp"
#include "sprite_texture_bounds.hpp"
#include "at1_hd_textures.hpp"

#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/fpu.hpp"
#include "../renderer.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_scene_camera.hpp"
#include "at1_scene_visibility.hpp"
#include "../../../../host/presentation.hpp"
#include "../../../../host/input_response_qpc.hpp"

#include <at1/hal.h>

#include <atomic>
#include <cassert>
#include <charconv>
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
#include <bit>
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
#include <unordered_set>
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

namespace ps2::renderer::gpu::hw {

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
    std::uint64_t upload_bytes = 0;                  // bytes the card path wrote with at1HalQueueWriteBuffer (vertices, setups, parameters) since the last line
    std::uint64_t max_inflight = 0;                  // the most submits waiting for the card at the end of any submit since the last line
    std::uint64_t sub_passes = 0, max_passes = 0;    // the card path's render and compute passes in this submit, and the most in any one submit since the last line
    std::uint64_t sub_upload = 0, max_upload = 0;    // the same for the bytes uploaded
    std::unordered_map<const void *, std::uint64_t> size;  // bytes of every live texture and buffer made through the wrappers
} S;

std::uint64_t texel_bytes(At1HalTextureFormat f) {
    switch (f) {
        case At1HalTextureFormat_R8Unorm: case At1HalTextureFormat_R8Uint: return 1;
        case At1HalTextureFormat_RG8Unorm: case At1HalTextureFormat_R16Uint: case At1HalTextureFormat_R16Float: case At1HalTextureFormat_Depth16Unorm: return 2;
        case At1HalTextureFormat_RGBA16Float: case At1HalTextureFormat_RG32Float: case At1HalTextureFormat_RG32Uint: return 8;
        case At1HalTextureFormat_RGBA32Float: case At1HalTextureFormat_RGBA32Uint: return 16;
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

inline At1HalTexture new_texture(At1HalDevice d, const At1HalTextureDescriptor *td) {
    At1HalTexture t = at1HalDeviceCreateTexture(d, td);
    if (g_memlog && t) note(S.tex, t, static_cast<std::uint64_t>(td->size.width) * td->size.height * td->size.depthOrArrayLayers * td->mipLevelCount * texel_bytes(td->format));
    return t;
}
inline void del_texture(At1HalTexture t) {
    if (g_memlog && t) drop(S.tex, t);
    at1HalTextureRelease(t);
}
inline At1HalBuffer new_buffer(At1HalDevice d, const At1HalBufferDescriptor *bd) {
    At1HalBuffer b = at1HalDeviceCreateBuffer(d, bd);
    if (g_memlog && b) note(S.buf, b, bd->size);
    return b;
}
inline void del_buffer(At1HalBuffer b) {
    if (g_memlog && b) drop(S.buf, b);
    at1HalBufferRelease(b);
}
inline At1HalBindGroup new_group(At1HalDevice d, const At1HalBindGroupDescriptor *gd) {
    At1HalBindGroup g = at1HalDeviceCreateBindGroup(d, gd);
    if (g_memlog && g) note(S.grp, g, 0);
    return g;
}
inline void del_group(At1HalBindGroup g) {
    if (g_memlog && g) drop(S.grp, g);
    at1HalBindGroupRelease(g);
}
inline At1HalRenderPipeline new_rpipe(At1HalDevice d, const At1HalRenderPipelineDescriptor *pd) {
    At1HalRenderPipeline p = at1HalDeviceCreateRenderPipeline(d, pd);
    if (g_memlog && p) note(S.rpipe, p, 0);
    return p;
}
inline void del_rpipe(At1HalRenderPipeline p) {
    if (g_memlog && p) drop(S.rpipe, p);
    at1HalRenderPipelineRelease(p);
}
inline At1HalEncoder new_encoder(At1HalDevice d, const At1HalCommandEncoderDescriptor *ed) {
    if (g_memlog) note(S.enc, nullptr, 0);
    return at1HalBeginEncoding(d, ed);
}
inline At1HalRenderPass begin_render(At1HalEncoder e, const At1HalRenderPassDescriptor *rd) {
    if (g_memlog) note(S.rp, nullptr, 0), ++S.sub_passes;
    return at1HalEncoderBeginRenderPass(e, rd);
}
inline At1HalComputePass begin_compute(At1HalEncoder e, const At1HalComputePassDescriptor *cd) {
    if (g_memlog) note(S.cp, nullptr, 0), ++S.sub_passes;
    return at1HalEncoderBeginComputePass(e, cd);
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
constexpr std::uint32_t kPrimWords = 28, kSetupWords = kSceneRasterWords, kHwSetup = 60;
constexpr std::uint32_t kHwReplacement = 53;
constexpr float g_round = 0.496f;

float f(std::uint32_t u) {
    float v;
    std::memcpy(&v, &u, 4);
    return v;
}



At1HalStringView sv(const char *s) { return At1HalStringView{s, AT1_HAL_STRLEN}; }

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
    bool native_compose = false;
    bool direct_color = false; // byte attachment writes without destination preparation
    bool storage_depth = false;
    bool sloped_depth = false;
    bool fused_afail = false; // pipeline variant selected only while encoding a proven snapshot pair
    bool hardware_z = false; // exact Z32 compare via the certified Depth32Float view
    bool live_exact_depth = false; // integer Z sampled without an integer render attachment
    bool reads_fork_alpha = false; // first CT24 draw reads alpha from the preceding generation
    unsigned pabe_pass = 0; // 1: blended alpha-bit7, 2: unblended complement; exact scene only
    bool operator==(const Look &o) const {
        return ok == o.ok && skip == o.skip && two_pass == o.two_pass && alpha_out == o.alpha_out && alpha_two == o.alpha_two && zwrite == o.zwrite && src == o.src && dst == o.dst && op == o.op && blend == o.blend && premul == o.premul && fix == o.fix && ztest == o.ztest && mask == o.mask && constant == o.constant && scene_rgba8 == o.scene_rgba8 && pabe_pass == o.pabe_pass && gs_source_over == o.gs_source_over && native_compose == o.native_compose && direct_color == o.direct_color && storage_depth == o.storage_depth && sloped_depth == o.sloped_depth;
    }
};

// One pipeline for the proven opaque, flat, untextured Screen replacement.
Look fork_alpha_look() {
    Look look;
    look.ok=true;
    look.zwrite=true;
    look.reads_fork_alpha=true;
    look.mask=At1HalColorWriteMask_All;
    return look;
}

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

bool exact_unit_blend(const std::uint32_t *s, Look &l);

bool blend_of(const std::uint32_t *s, Look &l) {
    if (exact_unit_blend(s,l)) return true;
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
        if ((s[9]&255u) == 128) cf = kOne, ci = kZero;
        else cf = kConst, ci = kInvConst, l.constant = std::min(1.0f, static_cast<float>(s[9]&255u) / 128.0f);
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

Look classify_fixed_function(const std::uint32_t *s, bool decodable) {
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
    if (l.pabe_pass && (!l.fix || l.src != kOne || l.dst != kOne || (s[9]&255u) > 128 ||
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

// On byte color targets, only integer coefficients in {-1,0,1}
// can go through UNORM blending without approximating GS division or
// clamping an intermediate. Destination alpha on CT24 is exactly 0x80.
// A=B and FIX=0 cancel even when the source alpha exceeds 0x80.
bool exact_unit_blend(const std::uint32_t *s, Look &l) {
    const auto modes=s[7], a=(modes>>12)&3u, b=(modes>>14)&3u;
    const auto c=(modes>>16)&3u, d=(modes>>18)&3u, fix=s[9]&255u;
    if (!(s[0]&2048u) || (s[0]&(128u|1024u)) || s[3]>1 || a==3 || b==3 || c==3 || d==3)
        return false;
    const bool zero=a==b || (c==2 && fix==0);
    if (!zero && !(c==1 && s[3]==1) && !(c==2 && fix==128)) return false;
    const auto coeff=[&](unsigned x) {
        return int(d==x)+(zero ? 0 : int(a==x)-int(b==x));
    };
    const int src=coeff(0),dst=coeff(1);
    if (src>1 || dst>1 || (src<0 && dst<0)) return false;
    l.src=src ? kOne : kZero;
    l.dst=dst ? kOne : kZero;
    l.op=src<0 ? 2 : dst<0 ? 1 : 0;
    l.blend=src!=1 || dst!=0;
    return true;
}

// The ordinary byte source has RGB/alpha in [0,255]. For unit coefficients,
// or a source-only product followed by +/- destination, native UNORM blend
// can exactly do the final ordered operation. Preclamping a nonnegative
// product at 255 is equivalent to clamping Cs*C+Cd or Cd-Cs*C at the end.
// Other GS equations (including fractional destination factors) still need
// their exact integer destination read.
enum class BlendSource { screen, world, world_byte_fog };
unsigned native_attachment_blend(const std::uint32_t *s,Look &l,BlendSource source=BlendSource::screen) {
    constexpr unsigned excluded=128u|1024u|65536u; // DATE/PABE/DIMX
    if (!l.native_compose || !l.blend || !l.mask || l.storage_depth || s[3]>1 ||
        !(s[0]&2048u) || (s[0]&excluded) || ((s[0]&4u) && source!=BlendSource::world_byte_fog))
        return 0;
    const bool world=source!=BlendSource::screen;
    const auto alpha_test=(s[0]&64u) ? s[7]&7u : 1u;
    const auto alpha_fail=(s[7]>>4)&3u;
    // Screen shading already evaluates the alpha test before blending.
    // With masked Z and CT24 there is neither a conditional depth output
    // nor a writable alpha byte that a failed test could need to preserve.
    const bool screen_alpha_test=s[3]==PSMCT24 && !l.zwrite && !l.two_pass;
    const bool preserve_alpha=alpha_test!=1u && alpha_fail==3u && !s[3] && (l.mask&8u);
    if ((s[0]&64u) && ((!world && !screen_alpha_test) || preserve_alpha))
        return 0;
    unsigned channels=0;
    for (unsigned i=0;i<(s[3] ? 3u : 4u);++i) {
        const auto mask=(s[4]>>(8*i))&255u;
        if (mask!=0 && mask!=255) return 0;
        if (!mask) channels|=1u<<i;
    }
    Look unit;
    if (exact_unit_blend(s,unit)) {
        // World tint can lift an untextured vertex channel above 255.
        // Clamping before positive-minus-destination then differs from
        // clamping the final answer. Textured TFX already produces bytes.
        if (world && !(s[0]&2u) && unit.op==1u && unit.src==kOne && unit.dst==kOne) return 0;
        l.src=unit.src;l.dst=unit.dst;l.op=unit.op;l.blend=unit.blend;
        l.mask&=channels;
        return 2; // shader emits unblended source
    }
    const auto a=(s[7]>>12)&3u,b=(s[7]>>14)&3u,c=(s[7]>>16)&3u,d=(s[7]>>18)&3u;
    if (d!=1 || (c!=0 && c!=2) || !((a==0 && b==2) || (a==2 && b==0))) return 0;
    const bool reverse=a==2;
    l.src=l.dst=kOne;l.op=reverse ? 2u : 0u;l.premul=reverse ? 2u : 1u;
    l.mask&=channels;
    return reverse ? 4u : 3u; // floor(+product) / ceil(-product magnitude)
}

// All valid material states have one native owner. The fixed-function path
// remains a specialization; states requiring destination bits use the same
// geometry and native attachments with an ordered integer composition pass.
Look classify(const std::uint32_t *s, bool decodable) {
    const auto flags=s[0], modes=s[7], format=s[3]&15u;
    Look result=classify_fixed_function(s,decodable);
    const bool frame_valid=s[3]==0 || s[3]==1 || s[3]==2 || s[3]==10 ||
        s[3]==48 || s[3]==49 || s[3]==50 || s[3]==58;
    const bool depth_valid=s[6]==0x30 || s[6]==0x31 || s[6]==0x32 || s[6]==0x3a;
    if (!frame_valid || ((flags&512u) && !depth_valid)) {
        result.ok=false;result.why="invalid native attachment format";return result;
    }
    if ((flags&128u) && format==1) { result.ok=result.skip=true;return result; }
    if ((flags&512u) && ((modes>>8)&3u)==0) { result.ok=result.skip=true;return result; }
    // A fractional/overbright blend still needs the integer shader. Use
    // the attachment unit blend only with ordinary byte masks, no split
    // depth compare/alpha work, and the exact equation proven above.
    Look unused;
    const bool blend_needs_copy=(flags&8u) &&
        (result.ztest || result.zwrite || result.two_pass || !exact_unit_blend(s,unused));
    const bool compose=!result.ok || result.alpha_two || s[3]>=48 || blend_needs_copy || (flags&(128u|1024u)) ||
        format==2 || format==10 || ((flags&512u) && s[6]==0x30);
    if (!compose) return result;
    result=Look{};
    result.ok=true;result.native_compose=true;
    result.blend=(flags&8u)!=0;
    result.mask=format==1 ? 7u : 15u;
    // A fully protected byte-color attachment is a real zero write mask,
    // not a shader read/merge/rewrite of its existing pixels.
    if (s[3]<=1 && (s[4]&(s[3] ? 0xffffffu : ~0u))==(s[3] ? 0xffffffu : ~0u))
        result.mask=0;
    result.zwrite=(flags&(512u|32u))==512u;
    if (flags&512u) {
        const auto test=(modes>>8)&3u;
        result.ztest=test==1 ? 0 : test==2 ? 1 : 2;
    }
    if (flags&64u) {
        const auto test=modes&7u, fail=(modes>>4)&3u;
        if (test==0) {
            if (fail==0) result.skip=true;
            if (fail==1 || fail==3) result.zwrite=false;
            if (fail==2) result.mask=0;
        } else if (test!=1 && result.zwrite && fail!=0) {
            result.two_pass=true;
        }
    }
    return result;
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



struct Run {
    std::uint32_t first_vertex = 0, vertices = 0, shapes = 0;
    Look look;
    unsigned snapshot_afail = 0; // one shape and both previous planes copied at its raster frontier
    unsigned flat_z_compare_mask = 0; // exact Z32, or Z16S with separately certified raw destination range
    bool flat_zero_depth = false; // ordinary flat zero with GEQUAL
    std::uint32_t scissor[4] = {};
    // Split fixed-shape draws use vertices / shapes. Only the general
    // recorder needs a list because it can mix triangles and quads.
    std::vector<std::uint8_t> counts;
};

// Fixed-function Z uses the depth attachment, not the R32Uint shadow.
bool scene_copy_exact_depth(const Look &look) {
    return look.storage_depth || (look.native_compose && look.ztest != 0);
}

bool split_draws(const Look &l) { return l.pabe_pass || l.two_pass || l.alpha_two; }

bool force_snapshot_z() {
    static const bool force = [] {
        const char *v=std::getenv("AT1_NATIVE_SNAPSHOT_COMPARE_QA");
        return v && std::string_view(v)=="1";
    }();
    return force;
}

bool snapshot_census_enabled() {
    static const bool on=[] {
        const auto *v=std::getenv("AT1_RENDER_SNAPSHOT_CENSUS");
        const auto &r=tail_trace::range();
        return v && std::string_view(v)=="1" && r.first && r.last-r.first<8;
    }();
    return on;
}

bool force_split_afail() {
    static const bool force = [] {
        const char *v=std::getenv("AT1_NATIVE_SPLIT_AFAIL_QA");
        return v && std::string_view(v)=="1";
    }();
    return force;
}

bool qmap_raster_depth_qa() {
    static const bool enabled=[] {
        const auto *v=std::getenv("AT1_QMAP_RASTER_DEPTH_QA");
        return v && std::string_view(v)=="1";
    }();
    return enabled;
}

void corner(std::vector<Vtx> &out, float x, float y, double z, std::uint32_t colour, float s, float t, float q, float fog, std::uint32_t si) {
    Vtx v;
    v.x = x, v.y = y;
    v.z = static_cast<float>(std::clamp(z, 0.0, 16777215.0) / 16777216.0);
    v.r = static_cast<float>(colour & 0xFFu), v.g = static_cast<float>((colour >> 8) & 0xFFu), v.b = static_cast<float>((colour >> 16) & 0xFFu), v.a = static_cast<float>(colour >> 24);
    v.s = s, v.t = t, v.q = q, v.fog = fog;
    v.si = si;
    out.push_back(v);
}

// GPU command buckets are bounded so their storage and dispatch sizes never
// depend on an untrusted source count. Matches WorldIndirectBlock in WGSL.
constexpr unsigned world_indirect_limit=128;
struct WorldIndirectCandidate {
    std::array<float,4> low{},high{};
    std::array<std::uint32_t,4> scissor{},geometry{},offsets{};
};
struct WorldIndirectBlock {
    std::array<std::uint32_t,4> header{};
    std::array<std::array<std::uint32_t,4>,world_indirect_limit> buckets{};
    std::array<WorldIndirectCandidate,world_indirect_limit> candidates{};
};
static_assert(sizeof(WorldIndirectCandidate)==80);
static_assert(sizeof(WorldIndirectBlock)==16+world_indirect_limit*96);
constexpr std::uint64_t world_indirect_roster_offset=world_indirect_limit*32;
constexpr std::uint64_t world_indirect_roster_bytes=world_indirect_limit*sizeof(std::uint32_t);
constexpr std::uint64_t world_indirect_bytes=world_indirect_roster_offset+world_indirect_roster_bytes;
// Independent command windows let visibility for a whole ordered World
// section finish before rasterization consumes any of its chunks.
constexpr unsigned world_indirect_block_limit=64;
constexpr std::uint64_t world_indirect_storage_bytes=world_indirect_bytes*world_indirect_block_limit;

// The four World paths mirror WORLD_PATH in hwdraw.wgsl.
enum class WorldPath : unsigned { field, model, particle, particle_model, none };
constexpr auto world_path_count=static_cast<unsigned>(WorldPath::none);
constexpr std::array pipeline_path_names{"field", "model", "particle", "particle_model", "screen"};

struct Gpu {
    Context *ctx = nullptr;
    At1HalBindGroupLayout render_layout = nullptr;
    At1HalPipelineLayout render_pl = nullptr;
    At1HalBindGroupLayout fork_alpha_layout = nullptr;
    At1HalPipelineLayout fork_alpha_pl = nullptr;
    At1HalBindGroupLayout world_layout = nullptr;
    At1HalBindGroupLayout world_camera_layout = nullptr;
    At1HalPipelineLayout world_pl = nullptr;
    At1HalBindGroupLayout map_ordered_target_layout{};
    At1HalRenderPipeline map_ordered_pipeline{};
    At1HalBindGroupLayout world_indirect_input{},world_indirect_output{};
    At1HalPipelineLayout world_indirect_pl{},world_indirect_compute_pl{};
    At1HalComputePipeline world_indirect_compute{};
    At1HalBuffer world_indirect_commands{};
    At1HalBindGroup world_indirect_output_group{};
    bool world_indirect{},world_indirect_count{};
    At1HalBindGroupLayout world_uv_inputs{},world_uv_outputs{};
    At1HalPipelineLayout world_uv_pl{};
    At1HalComputePipeline world_uv_pipeline{};
    At1HalShaderModule render_module = nullptr;
    At1HalBindGroupLayout scene_canvas_layout = nullptr;
    At1HalComputePipeline scene_canvas = nullptr;
    At1HalBindGroupLayout canvas_capture_layout{},canvas_replay_layout{};
    At1HalComputePipeline canvas_capture{},canvas_replay{};
    At1HalBindGroupLayout field_layout{};
    At1HalPipelineLayout field_pl{};
    At1HalBuffer field_samples{};
    std::array<At1HalRenderPipeline,3> field_pipelines{};
    bool field_pipeline_attempted{},field_dynamic_meta{};
    std::uint32_t field_storage_alignment{};
    std::uint32_t raster_view_alignment{};
    At1HalBindGroupLayout field_read_layout{};
    At1HalPipelineLayout field_write_pl{};
    At1HalComputePipeline field_resolve{};
    std::array<At1HalRenderPipeline,2> field_write{};
    At1HalBuffer field_results{};
    At1HalBindGroup field_write_group{};
    bool field_direct_attempted{};
    std::unordered_map<std::uint64_t,At1HalRenderPipeline> pipelines;
    std::array<std::unordered_map<std::uint64_t,At1HalRenderPipeline>,world_path_count> world_pipelines;
    At1HalShaderModule pc_dual_module{};
    std::unordered_map<std::uint64_t,At1HalRenderPipeline> pc_pipelines;
    bool pc_dual_source{};
} g_gpu;

At1HalBuffer make_buffer(Context &c, std::uint64_t size, At1HalBufferUsage usage) {
    At1HalBufferDescriptor d = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    d.size = std::max<std::uint64_t>(size, 16);
    d.usage = usage;
    return memlog::new_buffer(c.device, &d);
}

At1HalBlendFactor factor_of(std::uint32_t f) {
    switch (f) {
    case kZero: return At1HalBlendFactor_Zero;
    case kOne: return At1HalBlendFactor_One;
    case kSrcA: return At1HalBlendFactor_SrcAlpha;
    case kInvSrcA: return At1HalBlendFactor_OneMinusSrcAlpha;
    case kConst: return At1HalBlendFactor_Constant;
    default: return At1HalBlendFactor_OneMinusConstant;
    }
}

std::uint64_t pipe_key(const Look &l, bool depth_only, bool alpha_only) {
    return (l.blend ? 1u : 0u) | (l.src << 1) | (l.dst << 4) | (l.op << 7) | (l.ztest << 9) | ((l.zwrite ? 1u : 0u) << 11) | (l.mask << 12) | ((l.two_pass ? 1u : 0u) << 16) | ((depth_only ? 1u : 0u) << 17) | ((alpha_only ? 1u : 0u) << 18) | (std::uint32_t(l.direct_color)<<19) | (l.premul << 20) | ((l.fix ? 1u : 0u) << 22) | ((l.scene_rgba8 ? 1u : 0u) << 23) | (l.pabe_pass << 24) | ((l.gs_source_over ? 1u : 0u) << 26) | (std::uint32_t(l.storage_depth) << 27) | (std::uint32_t(l.sloped_depth) << 28) | (std::uint32_t(l.native_compose)<<29) | (std::uint32_t(l.fused_afail)<<30) | (std::uint32_t(l.hardware_z)<<31) | (std::uint64_t(l.live_exact_depth)<<32) |
        (std::uint64_t(l.reads_fork_alpha)<<33);
}

bool writes_depth(const Look &l, bool depth_only, bool alpha_only) {
    return depth_only || (!alpha_only && l.zwrite && !l.two_pass);
}

void use_gs_source_over(Look &l) {
    if (l.native_compose) return;
    l.gs_source_over = true;
    l.blend = l.alpha_out = false;
}

struct PipelineSite {
    std::uint64_t frame;
    std::uint32_t command, primitive, setup;
    std::uint64_t color_resource;
};
enum class PipelineUse { Draw, Startup, StartupBatch, Cached };

// Cold native scene PSOs only, not the canonical startup shaders. Follow the
// launcher-supported hitch log unless the direct runtime override is set.
// Inventory runs record every unique creation; hitch diagnostics stay bounded.
bool trace_pipeline_miss(bool startup=false) {
    enum class Mode { off,bounded,inventory };
    static const auto mode = [] {
        const auto *value = std::getenv("PS2_HW_PIPELINE_LOG");
        if (value && std::strcmp(value,"inventory")==0) return Mode::inventory;
        return (value ? std::strcmp(value,"1")==0 : ps2::hitch::on()) ? Mode::bounded : Mode::off;
    }();
    if (mode!=Mode::bounded) return mode==Mode::inventory;
    // Cold boot work must not spend the transition's diagnostic budget.
    static std::atomic<unsigned> startup_remaining{64},draw_remaining{64};
    auto &remaining=startup ? startup_remaining : draw_remaining;
    auto n = remaining.load(std::memory_order_relaxed);
    while (n && !remaining.compare_exchange_weak(n, n - 1, std::memory_order_relaxed)) {}
    if (!n) return false;
    if (n == 1) std::fprintf(stderr,"[hw-pipeline] %s budget exhausted after the next miss record\n",
        startup ? "startup" : "draw");
    return true;
}

auto &pipeline_cache(WorldPath path) {
    return path==WorldPath::none ? g_gpu.pipelines : g_gpu.world_pipelines[static_cast<unsigned>(path)];
}

enum class FieldPipeline { none, gather, color, depth, commit_color, commit_depth };
At1HalRenderPipeline build_pipeline(const Look &l, bool depth_only, bool alpha_only,
                                  std::uint64_t key, const PipelineSite *site, PipelineUse use,
                                  FieldPipeline field = FieldPipeline::none,WorldPath path=WorldPath::none) {
    Context &c = *g_gpu.ctx;
    const bool world=path!=WorldPath::none;
    At1HalVertexAttribute attrs[6] = {};
    const At1HalVertexFormat formats[6] = {At1HalVertexFormat_Float32x2, At1HalVertexFormat_Float32, At1HalVertexFormat_Float32x4, At1HalVertexFormat_Float32x3, At1HalVertexFormat_Float32, At1HalVertexFormat_Uint32};
    const std::uint64_t offsets[6] = {0, 8, 12, 28, 40, 44};
    for (int i = 0; i < 6; ++i) {
        attrs[i] = AT1_HAL_VERTEX_ATTRIBUTE_INIT;
        attrs[i].format = formats[i];
        attrs[i].offset = offsets[i];
        attrs[i].shaderLocation = static_cast<std::uint32_t>(i);
    }
    At1HalVertexBufferLayout vbl = AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT;
    vbl.stepMode = At1HalVertexStepMode_Vertex;
    vbl.arrayStride = sizeof(Vtx);
    vbl.attributeCount = 6;
    vbl.attributes = attrs;
    auto world_index=AT1_HAL_VERTEX_ATTRIBUTE_INIT;
    world_index.format=At1HalVertexFormat_Uint32;world_index.shaderLocation=0;
    if(world) {vbl.arrayStride=sizeof(std::uint32_t);vbl.attributeCount=1;vbl.attributes=&world_index;}
    At1HalBlendState bs = AT1_HAL_BLEND_STATE_INIT;
    bs.color.operation = l.op == 0 ? At1HalBlendOperation_Add : l.op == 1 ? At1HalBlendOperation_Subtract : At1HalBlendOperation_ReverseSubtract;
    bs.color.srcFactor = factor_of(l.src);
    bs.color.dstFactor = factor_of(l.dst);
    bs.alpha.operation = At1HalBlendOperation_Add;
    bs.alpha.srcFactor = At1HalBlendFactor_One;
    bs.alpha.dstFactor = At1HalBlendFactor_Zero;
    At1HalColorTargetState ct = AT1_HAL_COLOR_TARGET_STATE_INIT;
    ct.format = At1HalTextureFormat_RGBA8Unorm;
    // Native integer-Z shaders can emit an exact source contribution and
    // use the ordinary attachment blend. Software composition retains its
    // default (One,Zero,Add) factors and never enables a second blend.
    const bool attachment_blend=!l.native_compose || l.src!=kOne || l.dst!=kZero || l.op!=0;
    ct.blend = (l.blend && attachment_blend && !depth_only && !alpha_only) ? &bs : nullptr;
    ct.writeMask = depth_only ? 0 : alpha_only ? 8 : l.mask;
    At1HalColorTargetState integer_depth = AT1_HAL_COLOR_TARGET_STATE_INIT;
    integer_depth.format = At1HalTextureFormat_R32Uint;
    const bool write_depth=writes_depth(l,depth_only,alpha_only);
    integer_depth.writeMask=write_depth ? At1HalColorWriteMask_Red : At1HalColorWriteMask_None;
    const At1HalColorTargetState targets[]{ct,integer_depth};
    At1HalDepthStencilState ds = AT1_HAL_DEPTH_STENCIL_STATE_INIT;
    ds.format = At1HalTextureFormat_Depth32Float;
    ds.depthWriteEnabled = write_depth ? At1HalOptionalBool_True : At1HalOptionalBool_False;
    ds.depthCompare = (l.native_compose && !l.hardware_z) || l.ztest == 0 ? At1HalCompareFunction_Always : l.ztest == 1 ? At1HalCompareFunction_GreaterEqual : At1HalCompareFunction_Greater;
    At1HalConstantEntry k[11];
    for (auto &e : k) e = AT1_HAL_CONSTANT_ENTRY_INIT;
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
    k[2].value = l.direct_color ? 6.0 : l.native_compose ? 5.0 : !colour_draw ? 0.0 : l.gs_source_over ? 4.0 : l.premul == 1 ? 2.0 : l.premul == 2 ? 3.0 : shifted ? 1.0 : 0.0;
    k[3].key = sv("BFAC");
    k[3].value = l.fix ? 1.0 : 0.0;
    k[4].key = sv("BINV");
    k[4].value = (l.src == kInvSrcA || l.src == kInvConst) ? 1.0 : 0.0;
    At1HalConstantEntry rk = AT1_HAL_CONSTANT_ENTRY_INIT;
    rk.key = sv("RND");
    rk.value = static_cast<double>(g_round);
    k[5] = rk;
    k[6].key = sv("PC_SCENE_RGBA8");
    k[6].value = l.scene_rgba8 ? 1.0 : 0.0;
    k[7].key = sv("PABE_PASS");
    k[7].value = l.pabe_pass;
    k[8].key = sv("STORAGE_DEPTH");
    k[8].value = l.storage_depth;
    k[9].key = sv("FUSED_AFAIL");
    k[9].value = l.fused_afail;
    k[10].key = sv("HARDWARE_Z");
    k[10].value = l.hardware_z;
    At1HalFragmentState fs = AT1_HAL_FRAGMENT_STATE_INIT;
    fs.module = g_gpu.render_module;
    // Color-only passes must not export an integer-depth value. In particular,
    // the color half of split alpha testing preserves authored exact Z even
    // when the material compares a narrower source depth range.
    const bool fragment_depth=l.sloped_depth || l.hardware_z;
    const bool write_integer_depth=write_depth && !l.live_exact_depth;
    const char *fragment = write_integer_depth ? (fragment_depth ? "fs_depth" : "fs") :
        (fragment_depth ? "fs_color_depth" : "fs_color");
    if (l.reads_fork_alpha) fragment="fs_ct24_fork";
    fs.entryPoint = sv(fragment);
    fs.constantCount = l.reads_fork_alpha ? 0u : std::size(k);
    fs.constants = l.reads_fork_alpha ? nullptr : k;
    fs.targetCount = l.live_exact_depth ? 1u : std::size(targets);
    fs.targets = targets;
    At1HalRenderPipelineDescriptor d = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    d.layout = world ? g_gpu.world_pl : l.reads_fork_alpha ? g_gpu.fork_alpha_pl : g_gpu.render_pl;
    d.vertex.module = g_gpu.render_module;
    d.vertex.entryPoint = sv(l.reads_fork_alpha ? "vs_ct24_fork" : l.sloped_depth ? "vs_depth" : "vs");
    d.vertex.bufferCount = 1;
    d.vertex.buffers = &vbl;
    At1HalConstantEntry world_path=AT1_HAL_CONSTANT_ENTRY_INIT;
    if (world) {
        world_path.key=sv("WORLD_PATH");
        world_path.value=static_cast<unsigned>(path);
        d.vertex.constantCount=1;
        d.vertex.constants=&world_path;
        d.vertex.entryPoint=sv("vs_world");
        d.vertex.bufferCount=1;
        d.vertex.buffers=&vbl;
    }
    d.primitive.topology=At1HalPrimitiveTopology_TriangleList;
    d.primitive.cullMode = At1HalCullMode_None;
    d.primitive.frontFace = At1HalFrontFace_CCW;
    d.depthStencil = l.storage_depth ? nullptr : &ds;
    d.multisample.count = 1;
    d.multisample.mask = 0xFFFFFFFFu;
    d.fragment = &fs;
    if (field != FieldPipeline::none) {
        const bool gather=field==FieldPipeline::gather;
        const bool color=field==FieldPipeline::color || field==FieldPipeline::commit_color;
        const bool depth=field==FieldPipeline::depth || field==FieldPipeline::commit_depth;
        const bool commit=field==FieldPipeline::commit_color || field==FieldPipeline::commit_depth;
        auto field_targets=std::array{ct,integer_depth};
        field_targets[0].blend=nullptr;
        field_targets[0].writeMask=color ? 7u : 0u;
        field_targets[1].writeMask=depth ? At1HalColorWriteMask_Red : At1HalColorWriteMask_None;
        fs.targets=field_targets.data();
        fs.targetCount=gather ? 1 : 2;
        fs.entryPoint=sv(gather ? "fs_field_capture" :
            commit ? (color ? "fs_field_write_color" : "fs_field_write_depth") :
            (color ? "fs_field_color" : "fs_field_depth"));
        fs.constantCount=0; fs.constants=nullptr;
        d.layout=commit ? g_gpu.field_write_pl : g_gpu.field_pl;
        d.vertex.entryPoint=sv(gather ? "vs_field" :
            commit ? "vs_field_write" : "vs_field_resolve");
        if (!gather) { d.vertex.bufferCount=0; d.vertex.buffers=nullptr; }
        ds.depthWriteEnabled=depth ? At1HalOptionalBool_True : At1HalOptionalBool_False;
        ds.depthCompare=At1HalCompareFunction_Always;
        d.depthStencil=gather ? nullptr : &ds;
        return memlog::new_rpipe(c.device,&d);
    }
    const bool trace = trace_pipeline_miss(use!=PipelineUse::Draw && !site);
    const auto frame = site && site->frame ? site->frame : tail_trace::source_frame;
    const bool count_miss = use == PipelineUse::Draw && tail_trace::includes(frame);
    using Clock = std::chrono::steady_clock;
    const auto mark = [trace, count_miss] { return (trace || count_miss) ? Clock::now() : Clock::time_point{}; };
    const auto start = mark();
    const auto pipeline = [&] {
        const hitch_history::Scope compile("render-pipeline-miss", "window", frame, key, static_cast<unsigned>(path));
        return memlog::new_rpipe(c.device, &d);
    }();
    const auto created = mark();
    if (count_miss) {
        tail_trace::event("scene-pipeline-miss", frame, key, pipeline != nullptr, start, created);
        if (world) tail_trace::event("scene-pipeline-world-path", frame, key, static_cast<unsigned>(path), start, created);
    }
    if (trace) {
        const auto ms = [](auto duration) { return std::chrono::duration<double, std::milli>(duration).count(); };
        const PipelineSite s = site ? *site : PipelineSite{};
        const char *phase = use != PipelineUse::Draw ? "startup" : site ? "admit" : "encode";
        std::fprintf(stderr, "[hw-pipeline] site=%s frame=%llu command=%u primitive=%u setup=%u color=%llu key=0x%08llx "
                     "entry=%s depth=%u alpha=%u bmode=%.0f rgba8=%u pabe=%u world_path=%s "
                     "create_ms=%.3f result=%s\n",
                     phase, static_cast<unsigned long long>(s.frame), s.command, s.primitive, s.setup, static_cast<unsigned long long>(s.color_resource), static_cast<unsigned long long>(key),
                     fragment, unsigned(depth_only), unsigned(alpha_only), k[2].value,
                     unsigned(l.scene_rgba8), l.pabe_pass, pipeline_path_names[static_cast<unsigned>(path)],
                     ms(created - start), pipeline ? "ok" : "failed");
    }
    return pipeline;
}

At1HalRenderPipeline pipeline_for(const Look &l, bool depth_only, bool alpha_only, const PipelineSite *site = nullptr,
                                PipelineUse use=PipelineUse::Draw,WorldPath path=WorldPath::none) {
    const auto key = pipe_key(l, depth_only, alpha_only);
    auto &pipelines = pipeline_cache(path);
    if (const auto it = pipelines.find(key); it != pipelines.end()) return it->second;
    if (use==PipelineUse::Cached) return nullptr;
    const auto pipeline = build_pipeline(l, depth_only, alpha_only, key, site, use, FieldPipeline::none, path);
    // An optional startup failure must not foreclose the normal draw attempt.
    if (pipeline || use == PipelineUse::Draw) pipelines.emplace(key, pipeline);
    return pipeline;
}

At1HalBlendFactor pc_factor(pc_material::Factor factor,bool dual) {
    using F=pc_material::Factor;
    switch(factor) {
    case F::zero:return At1HalBlendFactor_Zero;
    case F::one:return At1HalBlendFactor_One;
    case F::source_alpha:return dual ? At1HalBlendFactor_Src1Alpha : At1HalBlendFactor_SrcAlpha;
    case F::inverse_source_alpha:return dual ? At1HalBlendFactor_OneMinusSrc1Alpha : At1HalBlendFactor_OneMinusSrcAlpha;
    case F::constant:return At1HalBlendFactor_Constant;
    case F::inverse_constant:return At1HalBlendFactor_OneMinusConstant;
    }
    return At1HalBlendFactor_Zero;
}

// Every key describes a PC pipeline, independently of the source register
// encoding. References and fixed fade values remain material parameters.
std::uint64_t pc_pipeline_key(const pc_material::Material &material,
        const pc_material::CoveragePass &pass,WorldPath path,bool replacement,bool raster_depth=false) {
    // The alpha-only pass has no attachment blend and returns raw opacity.
    // Its RGB factors and premultiplication are not pipeline inputs. Retaining
    // them here recompiles an identical PSO whenever an actor changes blend
    // mode (or the next effect first uses that mode).
    const auto source=pass.alpha_only ? pc_material::Factor::one : material.source;
    const auto destination=pass.alpha_only ? pc_material::Factor::zero : material.destination;
    const auto operation=pass.alpha_only ? pc_material::Operation::add : material.operation;
    const auto premultiply=pass.alpha_only ? pc_material::Premultiply::none : material.premultiply;
    const bool factor_alpha=material.uses_alpha_factor() && !pass.alpha_only && !pass.dual_source;
    return std::uint64_t(source) | (std::uint64_t(destination)<<3) |
        (std::uint64_t(operation)<<6) | (std::uint64_t(material.depth)<<8) |
        (std::uint64_t(pass.gate)<<10) | (std::uint64_t(pass.color_mask)<<13) |
        (std::uint64_t(pass.depth_write)<<17) | (std::uint64_t(pass.alpha_only)<<18) |
        (std::uint64_t(pass.dual_source)<<19) | (std::uint64_t(premultiply)<<20) |
        (std::uint64_t(factor_alpha)<<22) | (std::uint64_t(replacement)<<23) |
        (std::uint64_t(path)<<24) | (std::uint64_t(material.exact_texel_filter)<<28) |
        (std::uint64_t(raster_depth)<<29);
}

At1HalShaderModule pc_dual_module() {
    if(g_gpu.pc_dual_module)return g_gpu.pc_dual_module;
    std::string source="enable dual_source_blending;\n";
    source+=kHwShader;
    source+=R"WGSL(
struct PcDualOutput {
    @location(0) @blend_src(0) color: vec4f,
    @location(0) @blend_src(1) weight: vec4f,
    @builtin(frag_depth) depth: f32,
}
@fragment fn fs_pc_dual(raw: VOut) -> PcDualOutput {
    let in=discrete_fragment(raw);
    let source=pc_material_source(in);
    return PcDualOutput(source.color,vec4f(source.weight),sample_depth(source_depth(in)));
}
struct PcDualColor {
    @location(0) @blend_src(0) color: vec4f,
    @location(0) @blend_src(1) weight: vec4f,
}
@fragment fn fs_pc_dual_raster_depth(raw: VOut) -> PcDualColor {
    let source=pc_material_source(discrete_fragment(raw));
    return PcDualColor(source.color,vec4f(source.weight));
}
)WGSL";
    auto desc=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    desc.label=sv("native material color and coverage");
    desc.code={source.data(),source.size()};
    return g_gpu.pc_dual_module=at1HalCompileShader(g_gpu.ctx->device,&desc);
}

At1HalRenderPipeline pc_pipeline_for(const pc_material::Material &material,
        const pc_material::CoveragePass &pass,WorldPath path,bool replacement,PipelineUse use,
        bool indirect=false,bool raster_depth=false) {
    const auto key=pc_pipeline_key(material,pass,path,replacement,raster_depth)|(std::uint64_t(indirect)<<27);
    if(const auto found=g_gpu.pc_pipelines.find(key);found!=g_gpu.pc_pipelines.end())return found->second;
    if(use==PipelineUse::Cached)return nullptr;
    const auto frame=tail_trace::source_frame;
    const hitch_history::Scope compile("world-pipeline-miss", "window", frame, key, static_cast<unsigned>(path));
    const bool log=trace_pipeline_miss(use!=PipelineUse::Draw),trace=tail_trace::includes(frame);
    const auto begin=log || trace ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    const auto module=pass.dual_source ? pc_dual_module() : g_gpu.render_module;
    if(!module)return nullptr;
    auto blend=AT1_HAL_BLEND_STATE_INIT;
    using Op=pc_material::Operation;
    blend.color.operation=material.operation==Op::subtract ? At1HalBlendOperation_Subtract :
        material.operation==Op::reverse_subtract ? At1HalBlendOperation_ReverseSubtract : At1HalBlendOperation_Add;
    blend.color.srcFactor=pc_factor(material.source,pass.dual_source);
    blend.color.dstFactor=pc_factor(material.destination,pass.dual_source);
    blend.alpha.srcFactor=At1HalBlendFactor_One;
    blend.alpha.dstFactor=At1HalBlendFactor_Zero;
    auto color=AT1_HAL_COLOR_TARGET_STATE_INIT;
    color.format=At1HalTextureFormat_RGBA8Unorm;
    color.writeMask=pass.color_mask;
    color.blend=material.blended() && !pass.alpha_only && (pass.color_mask&7u) ? &blend : nullptr;
    auto depth=AT1_HAL_DEPTH_STENCIL_STATE_INIT;
    depth.format=At1HalTextureFormat_Depth32Float;
    depth.depthWriteEnabled=pass.depth_write ? At1HalOptionalBool_True : At1HalOptionalBool_False;
    depth.depthCompare=material.depth==pc_material::DepthCompare::greater ? At1HalCompareFunction_Greater :
        material.depth==pc_material::DepthCompare::greater_equal ? At1HalCompareFunction_GreaterEqual : At1HalCompareFunction_Always;
    const At1HalConstantEntry constants[]{
        {sv("PC_MATERIAL"),1.0},
        {sv("PC_COVERAGE"),double(pass.gate)},
        {sv("PC_EXACT_TEXEL_FILTER"),double(material.exact_texel_filter)},
        {sv("PC_PREMULTIPLY"),pass.alpha_only ? 0.0 : double(material.premultiply)},
        {sv("PC_FACTOR_ALPHA"),double(material.uses_alpha_factor() && !pass.alpha_only && !pass.dual_source)},
        {sv("PC_SCENE_RGBA8"),double(replacement)},
    };
    auto fragment=AT1_HAL_FRAGMENT_STATE_INIT;
    fragment.module=module;
    fragment.entryPoint=sv(raster_depth ?
        (pass.dual_source ? "fs_pc_dual_raster_depth" : "fs_pc_raster_depth") :
        (pass.dual_source ? "fs_pc_dual" : "fs_pc_material"));
    fragment.targetCount=1;fragment.targets=&color;
    fragment.constantCount=std::size(constants);fragment.constants=constants;
    auto index=AT1_HAL_VERTEX_ATTRIBUTE_INIT;
    index.format=At1HalVertexFormat_Uint32;index.shaderLocation=0;
    auto candidate=index;
    candidate.shaderLocation=1;
    std::array<At1HalVertexBufferLayout,2> vertices{
        AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT,AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT};
    vertices[0].arrayStride=sizeof(std::uint32_t);vertices[0].attributeCount=1;vertices[0].attributes=&index;
    vertices[1]=vertices[0];vertices[1].stepMode=At1HalVertexStepMode_Instance;vertices[1].attributes=&candidate;
    auto desc=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.label=sv(raster_depth ? "native Qmap raster depth material" :
        indirect ? "native indirect world material" : "native world material");
    desc.layout=indirect ? g_gpu.world_indirect_pl : g_gpu.world_pl;
    desc.vertex.module=module;
    desc.vertex.entryPoint=sv(raster_depth ? "vs_world_raster_depth" : indirect ? "vs_world_indirect" : "vs_world");
    desc.vertex.bufferCount=indirect ? 2 : 1;desc.vertex.buffers=vertices.data();
    const At1HalConstantEntry vertex_constants[]{
        {sv("WORLD_PATH"),double(path)},
    };
    desc.vertex.constantCount=std::size(vertex_constants);
    desc.vertex.constants=vertex_constants;
    desc.primitive.topology=At1HalPrimitiveTopology_TriangleList;
    desc.primitive.cullMode=At1HalCullMode_None;desc.primitive.frontFace=At1HalFrontFace_CCW;
    desc.depthStencil=&depth;desc.fragment=&fragment;
    const auto result=memlog::new_rpipe(g_gpu.ctx->device,&desc);
    if(result)g_gpu.pc_pipelines.emplace(key,result);
    if(log || trace) {
        const auto end=tail_trace::Clock::now();
        if(trace)tail_trace::event("scene-native-pipeline-miss",frame,key,result!=nullptr,begin,end);
        if(log)std::fprintf(stderr,"[hw-native-pipeline] frame=%llu key=0x%llx path=%s coverage=%u dual=%u create_ms=%.3f result=%s site=%s\n",
            static_cast<unsigned long long>(frame),static_cast<unsigned long long>(key),
            pipeline_path_names[static_cast<unsigned>(path)],unsigned(pass.gate),unsigned(pass.dual_source),
            std::chrono::duration<double,std::milli>(end-begin).count(),result ? "ok" : "failed",
            use==PipelineUse::Draw ? "draw" : "startup");
    }
    return result;
}

At1HalBindGroupLayout make_layout(Context &c, std::initializer_list<At1HalBindGroupLayoutEntry> entries) {
    std::vector<At1HalBindGroupLayoutEntry> e(entries);
    At1HalBindGroupLayoutDescriptor d = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    d.entryCount = e.size();
    d.entries = e.data();
    return at1HalDeviceCreateBindGroupLayout(c.device, &d);
}

constexpr unsigned field_batch_max=16;
constexpr std::uint64_t field_sample_bytes=32u<<20;
using FieldMetadata=std::array<std::uint32_t,8+8*field_batch_max>;
// The surviving Screen field resolver reads immutable CPU metadata.
NativeParameterArena<std::tuple_size_v<FieldMetadata>,At1HalBufferUsage_Storage> field_params;

struct FieldMetadataBinding {
    At1HalBindGroup group{};
    std::uint32_t offset{};
    bool pinned{};
    explicit operator bool() const {return group!=nullptr;}
    void reset() {
        if (group) {
            if (pinned) at1HalBindGroupRelease(group);
            else memlog::del_group(group);
        }
        *this={};
    }
};

class FieldMetadataGroups {
    At1HalBuffer page_{},samples_{};
    At1HalBindGroupLayout layout_{};
    std::uint64_t page_range_{};
    At1HalBindGroup page_group_{};
public:
    FieldMetadataGroups()=default;
    FieldMetadataGroups(const FieldMetadataGroups &)=delete;
    ~FieldMetadataGroups() { reset(); }
    void reset() {
        if (page_group_) memlog::del_group(std::exchange(page_group_,nullptr));
        page_=samples_=nullptr;
        layout_=nullptr;
        page_range_=0;
    }

    FieldMetadataBinding bind(const FieldMetadata &words) {
        auto &c=*g_gpu.ctx;
        return bind(field_params.upload(c.device,words));
    }

    FieldMetadataBinding bind(NativeBufferSlice meta) {
        if (!meta.buffer) return {};
        auto &c=*g_gpu.ctx;
        const bool use_page=g_gpu.field_dynamic_meta && meta.offset<=UINT32_MAX;
        if (use_page && page_group_ && page_==meta.buffer && page_range_==meta.size &&
            samples_==g_gpu.field_samples && layout_==g_gpu.field_layout) {
            at1HalBindGroupAddRef(page_group_);
            return {page_group_,static_cast<std::uint32_t>(meta.offset),true};
        }
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        meta.bind(entries[0]);
        if (use_page) entries[0].offset=0; // actual slice selected at bind time
        entries[1].binding=1; entries[1].buffer=g_gpu.field_samples; entries[1].size=field_sample_bytes;
        auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        gd.label=sv("native field metadata");
        gd.layout=g_gpu.field_layout; gd.entryCount=std::size(entries); gd.entries=entries;
        const auto group=memlog::new_group(c.device,&gd);
        if (!group || !use_page) return {group,0,false};
        // Cache holds the page's exact buffer reference. An older group is
        // still pinned by an admitted or encoded batch across rollover.
        if (page_group_) memlog::del_group(page_group_);
        page_=meta.buffer; page_range_=meta.size; page_group_=group;
        samples_=g_gpu.field_samples;layout_=g_gpu.field_layout;
        at1HalBindGroupAddRef(group);
        return {group,static_cast<std::uint32_t>(meta.offset),true};
    }
};

bool field_pipelines_ok() {
    auto &g=g_gpu;
    if (g.field_pipeline_attempted) return g.field_samples!=nullptr;
    g.field_pipeline_attempted=true;
    auto &c=*g.ctx;
    auto l=AT1_HAL_LIMITS_INIT;
    if (at1HalDeviceGetLimits(c.device,&l)!=At1HalStatus_Success ||
        l.maxStorageBufferBindingSize<field_sample_bytes || l.maxBufferSize<field_sample_bytes ||
        l.maxStorageBuffersPerShaderStage<6) return false;
    if (l.minStorageBufferOffsetAlignment!=AT1_HAL_LIMIT_U32_UNDEFINED)
        g.field_storage_alignment=l.minStorageBufferOffsetAlignment;
    auto meta=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT, samples=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    samples.visibility=At1HalShaderStage_Fragment|At1HalShaderStage_Compute;
    meta.visibility=samples.visibility|At1HalShaderStage_Vertex;
    static const bool static_meta=[] {
        const auto *v=std::getenv("AT1_FIELD_STATIC_BINDINGS_QA");
        return v && std::string_view(v)=="1";
    }();
    g.field_dynamic_meta=!static_meta && l.maxDynamicStorageBuffersPerPipelineLayout!=AT1_HAL_LIMIT_U32_UNDEFINED &&
        l.maxDynamicStorageBuffersPerPipelineLayout>=1;
    meta.buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
    meta.buffer.hasDynamicOffset=g.field_dynamic_meta;
    samples.binding=1; samples.buffer.type=At1HalBufferBindingType_Storage;
    g.field_layout=make_layout(c,{meta,samples});
    const At1HalBindGroupLayout groups[]{g.render_layout,g.field_layout};
    auto pd=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pd.bindGroupLayoutCount=std::size(groups); pd.bindGroupLayouts=groups;
    if (g.field_layout) g.field_pl=at1HalDeviceCreatePipelineLayout(c.device,&pd);
    if (g.field_pl) for (unsigned i=0;i<g.field_pipelines.size();++i)
        g.field_pipelines[i]=build_pipeline({},false,false,0,nullptr,PipelineUse::Draw,static_cast<FieldPipeline>(i+1));
    if (std::ranges::all_of(g.field_pipelines,[](auto p) { return p!=nullptr; })) {
        g.field_samples=make_buffer(c,field_sample_bytes,At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst);
    }
    if (g.field_samples) return true;
    for (auto &p:g.field_pipelines) if (p) { memlog::del_rpipe(p); p=nullptr; }
    if (g.field_pl) { at1HalPipelineLayoutRelease(g.field_pl); g.field_pl=nullptr; }
    if (g.field_layout) { at1HalBindGroupLayoutRelease(g.field_layout); g.field_layout=nullptr; }
    return false;
}

bool field_direct_ok() {
    static const bool snapshot=[] {
        const auto *v=std::getenv("AT1_FIELD_SNAPSHOT_RESOLVE_QA");
        return v && std::string_view(v)=="1";
    }();
    auto &g=g_gpu;
    if (snapshot || !g.field_samples) return false;
    if (g.field_direct_attempted) return g.field_write_group!=nullptr;
    g.field_direct_attempted=true;
    auto &c=*g.ctx;
    auto color=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT, depth=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    color.binding=9; depth.binding=10;
    color.visibility=depth.visibility=At1HalShaderStage_Compute;
    color.texture.viewDimension=depth.texture.viewDimension=At1HalTextureViewDimension_2D;
    color.texture.sampleType=At1HalTextureSampleType_UnfilterableFloat;
    depth.texture.sampleType=At1HalTextureSampleType_Uint;
    auto result=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    result.binding=11; result.visibility=At1HalShaderStage_Compute;
    result.buffer.type=At1HalBufferBindingType_Storage;
    g.field_read_layout=make_layout(c,{color,depth,result});
    result.visibility=At1HalShaderStage_Fragment;
    const auto write=make_layout(c,{result});
    const auto layout=[&](At1HalBindGroupLayout first) {
        const At1HalBindGroupLayout layouts[]{first,g.field_layout};
        auto d=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        d.bindGroupLayoutCount=std::size(layouts); d.bindGroupLayouts=layouts;
        return first ? at1HalDeviceCreatePipelineLayout(c.device,&d) : nullptr;
    };
    const auto compute=layout(g.field_read_layout);
    g.field_write_pl=layout(write);
    if (compute) {
        auto cp=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cp.layout=compute; cp.compute.module=g.render_module; cp.compute.entryPoint=sv("cs_field_resolve");
        g.field_resolve=at1HalDeviceCreateComputePipeline(c.device,&cp);
        at1HalPipelineLayoutRelease(compute);
    }
    if (g.field_write_pl) {
        g.field_write[0]=build_pipeline({},false,false,0,nullptr,PipelineUse::Draw,FieldPipeline::commit_color);
        g.field_write[1]=build_pipeline({},false,false,0,nullptr,PipelineUse::Draw,FieldPipeline::commit_depth);
    }
    if (write && g.field_resolve && g.field_write[0] && g.field_write[1]) {
        g.field_results=make_buffer(c,field_sample_bytes,At1HalBufferUsage_Storage);
        if (g.field_results) {
            auto e=AT1_HAL_BIND_GROUP_ENTRY_INIT;
            e.binding=11; e.buffer=g.field_results; e.size=field_sample_bytes;
            auto bg=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
            bg.layout=write; bg.entryCount=1; bg.entries=&e;
            g.field_write_group=memlog::new_group(c.device,&bg);
        }
    }
    if (write) at1HalBindGroupLayoutRelease(write);
    if (g.field_write_group) return true;
    if (g.field_write_group) memlog::del_group(std::exchange(g.field_write_group,nullptr));
    if (g.field_results) memlog::del_buffer(std::exchange(g.field_results,nullptr));
    for (auto &p:g.field_write) if (p) memlog::del_rpipe(std::exchange(p,nullptr));
    if (g.field_write_pl) at1HalPipelineLayoutRelease(std::exchange(g.field_write_pl,nullptr));
    if (g.field_resolve) at1HalComputePipelineRelease(std::exchange(g.field_resolve,nullptr));
    if (g.field_read_layout) at1HalBindGroupLayoutRelease(std::exchange(g.field_read_layout,nullptr));
    return false;
}

bool build_layouts(Context &c) {
    Gpu &G = g_gpu;
    // layouts and pipelines
    At1HalBindGroupLayoutEntry rl[9];
    for (int i = 0; i < 9; ++i) {
        rl[i] = AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
        rl[i].binding = static_cast<std::uint32_t>(i);
    }
    rl[0].visibility = At1HalShaderStage_Fragment;
    rl[1].visibility = At1HalShaderStage_Vertex; // resident World geometry
    rl[0].buffer.type = rl[1].buffer.type = At1HalBufferBindingType_ReadOnlyStorage;
    rl[2].visibility = static_cast<At1HalShaderStage>(At1HalShaderStage_Vertex | At1HalShaderStage_Fragment);  // the fragment stage reads view.z (the depth load)
    rl[2].buffer.type = At1HalBufferBindingType_Uniform;
    rl[4].visibility=rl[5].visibility=At1HalShaderStage_Fragment;
    rl[4].texture.sampleType=At1HalTextureSampleType_Float;
    rl[4].texture.viewDimension=At1HalTextureViewDimension_2D;
    rl[5].sampler.type=At1HalSamplerBindingType_Filtering;
    rl[6].visibility = At1HalShaderStage_Fragment;  // the picture of another target, sampled directly
    rl[6].texture.sampleType = At1HalTextureSampleType_UnfilterableFloat;
    rl[6].texture.viewDimension = At1HalTextureViewDimension_2D;
    rl[7]=rl[6];rl[7].binding=7;
    rl[8]=rl[6];rl[8].binding=8;rl[8].texture.sampleType=At1HalTextureSampleType_Uint;
    G.render_layout = make_layout(c, {rl[0], rl[1], rl[2], rl[4], rl[5], rl[6], rl[7], rl[8]});
    const auto pipeline_layout = [&](std::initializer_list<At1HalBindGroupLayout> ls) {
        std::vector<At1HalBindGroupLayout> v(ls);
        At1HalPipelineLayoutDescriptor d = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        d.bindGroupLayoutCount = v.size();
        d.bindGroupLayouts = v.data();
        return at1HalDeviceCreatePipelineLayout(c.device, &d);
    };
    G.render_pl = pipeline_layout({G.render_layout});
    // The full CT24 raster needs only its flat setup, view and retained
    // alpha. Do not expand the general Screen layout or bind unused images,
    // a sampler, geometry arena or destination-depth snapshot.
    auto fork_setup=rl[0],fork_view=rl[2];
    fork_setup.visibility=fork_view.visibility=At1HalShaderStage_Vertex;
    G.fork_alpha_layout=make_layout(c,{fork_setup,fork_view,rl[7]});
    if (!G.fork_alpha_layout) return false;
    G.fork_alpha_pl=pipeline_layout({G.fork_alpha_layout});
    if (!G.fork_alpha_pl) {
        at1HalBindGroupLayoutRelease(std::exchange(G.fork_alpha_layout,nullptr));
        return false;
    }
    rl[0].visibility=At1HalShaderStage_Vertex|At1HalShaderStage_Fragment;
    rl[2].buffer.hasDynamicOffset=true;
    auto model=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    model.binding=9;model.visibility=At1HalShaderStage_Vertex;
    model.buffer.type=At1HalBufferBindingType_Uniform;model.buffer.hasDynamicOffset=true;
    auto uv_left=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    uv_left.binding=10;uv_left.visibility=At1HalShaderStage_Vertex;
    uv_left.buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
    auto uv_right=uv_left;uv_right.binding=11;
    G.world_layout=make_layout(c,{rl[0],rl[1],rl[2],rl[4],rl[5],rl[6],rl[7],rl[8],model,uv_left,uv_right});
    auto camera=model;camera.binding=2;
    G.world_camera_layout=make_layout(c,{camera});
    G.world_pl=pipeline_layout({G.world_layout,G.world_camera_layout});
    if (G.world_indirect) {
        auto candidates=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
        candidates.binding=3; candidates.visibility=At1HalShaderStage_Vertex|At1HalShaderStage_Compute;
        candidates.buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
        candidates.buffer.hasDynamicOffset=true;
        auto poses=candidates;poses.binding=4;poses.buffer.hasDynamicOffset=false;
        auto cameras=poses;cameras.binding=5;
        G.world_indirect_input=make_layout(c,{candidates,poses,cameras});
        auto commands=poses;commands.binding=12;commands.visibility=At1HalShaderStage_Compute;
        commands.buffer.type=At1HalBufferBindingType_Storage;
        G.world_indirect_output=make_layout(c,{commands});
        G.world_indirect_pl=pipeline_layout({G.world_layout,G.world_indirect_input});
        G.world_indirect_compute_pl=pipeline_layout({G.world_indirect_output,G.world_indirect_input});
        if (!G.world_indirect_input || !G.world_indirect_output || !G.world_indirect_pl || !G.world_indirect_compute_pl)
            return false;
    }
    auto local=rl[1],pose=rl[2];
    local.visibility=pose.visibility=model.visibility=uv_left.visibility=uv_right.visibility=At1HalShaderStage_Compute;
    G.world_uv_inputs=make_layout(c,{local,pose,model,uv_left,uv_right});
    auto output=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    output.binding=0;output.visibility=At1HalShaderStage_Compute;output.buffer.type=At1HalBufferBindingType_Storage;
    auto operation=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    operation.binding=1;operation.visibility=At1HalShaderStage_Compute;operation.buffer.type=At1HalBufferBindingType_Uniform;
    operation.buffer.hasDynamicOffset=true;
    G.world_uv_outputs=make_layout(c,{output,operation});
    G.world_uv_pl=pipeline_layout({G.world_uv_inputs,G.world_uv_outputs});

    At1HalShaderModuleDescriptor rmd = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    rmd.code = sv(kHwShader);
    G.render_module = at1HalCompileShader(c.device, &rmd);
    return G.render_module != nullptr;
}

} // namespace

bool try_motion_allocation(const std::function<bool()> &allocate) {
    if (!g_gpu.ctx) return false;
    return allocate();
}

namespace live {
struct SurfaceLayout {
    std::uint64_t color_resource{},depth_resource{};
    std::uint32_t color_format{},depth_format{};
    std::uint32_t logical_w{},logical_h{},width{},height{},scale{1},x_projection{};
    bool color{},depth{};
    bool valid() const noexcept {return color_resource && depth_resource && logical_w && logical_h && width && height;}
    auto key() const noexcept {return std::pair{color_resource,depth_resource};}
};
std::uint64_t g_scene_shadow_bytes = 0;

struct MotionPrefixStamp {
    std::uint64_t epoch{},layout{};
    bool operator==(const MotionPrefixStamp &) const = default;
};
struct SeedDepthValue {
    std::uint16_t raw{};
    bool float_known{};
};
struct SeedDepthPrefix {
    MotionPrefixStamp stamp;
    std::uint64_t revision{};
    std::optional<SeedDepthValue> value;
    std::optional<SeedDepthValue> at(MotionPrefixStamp current,std::uint64_t version) const noexcept {
        if(stamp==current && revision==version) return value;
        return {};
    }
};
std::optional<SeedDepthValue> full_z16s_seed(std::span<const Vtx> vertices,
        std::span<const std::uint32_t,4> scissor,unsigned w,unsigned h,unsigned lw,unsigned lh,
        unsigned zpsm,unsigned mask,unsigned origin,bool sloped,bool fragment_z) noexcept {
    if(zpsm!=0x3au || mask!=0xffffu || vertices.size()!=6 || !w || !h || !lw || !lh ||
       scissor[0] || scissor[1] || scissor[2]!=w || scissor[3]!=h || (!fragment_z && origin>mask)) return {};
    const auto &a=vertices[0],&d=vertices[4];
    if(a.x>0 || a.y>0 || d.x<float(lw) || d.y<float(lh)) return {};
    const std::array<float,6> x{a.x,d.x,a.x,d.x,d.x,a.x},y{a.y,a.y,d.y,a.y,d.y,d.y};
    const auto vertex_z=sloped ? 0.f : static_cast<float>(std::min(origin,0xffffffu))/16777216.f;
    for(unsigned i=0;i<6;++i) {
        const auto &v=vertices[i];
        if(!std::isfinite(v.x) || !std::isfinite(v.y) || v.x!=x[i] || v.y!=y[i] || v.z!=vertex_z) return {};
    }
    const auto raw=static_cast<std::uint16_t>(std::min(origin,mask));
    // A nonzero fixed-function raster depth is still copied. The native
    // fragment entry writes min(origin, mask) / 2^24 explicitly.
    return SeedDepthValue{raw,fragment_z || !origin};
}
struct SceneDepth {
    std::uint64_t resource{};
    // The same physical Z plane can be shared by several color banks.
    std::uint64_t motion_revision{};
    MotionPrefixStamp motion_clean_z; // proved overwrite, before any marked writer
    SeedDepthPrefix seed_depth_prefix;
    // Set only by a complete paired import/clear. Reconciliation from an
    // authored float or fixed-pipeline raster depth does not prove this map.
    bool exact_float_view = false;
    bool z16_range = false; // compatible native/raw depth domain, independent of exact float quantization
    bool z24_range = false;
    // D32 is authoritative after a native material/effect write. The integer
    // plane is an export for materials that actually consume integer depth,
    // not a second output of every native draw.
    bool integer_pending_ = false;
    bool integer_derivable_ = false;
    bool integer_pending() const noexcept { return integer_pending_; }
    bool raw_fits_mask(std::uint32_t mask) const noexcept {
        return mask==~0u || (mask==0xffffu && z16_range) || (mask==0xffffffu && z24_range);
    }
    bool supports_native_compare(std::uint32_t mask) const noexcept {
        // Ordinary materials order the canonical D32 values directly. A
        // fractional authored depth need not have an equivalent integer.
        return z16_range || (mask==0xffffffu && z24_range);
    }
    void mark_native_depth_write(std::uint32_t mask=0xffffffu,bool quantized=false) noexcept {
        if (!integer_pending_) integer_derivable_=z24_range;
        integer_pending_=true;
        exact_float_view &= quantized;
        z16_range &= mask<=0xffffu;
        z24_range &= mask<=0xffffffu;
    }
    // The caller must close attachment passes first. Replay supplies its
    // private D32 output; the reusable scratch owner has no float texture.
    void ensure_integer(At1HalEncoder,unsigned width,unsigned height,At1HalTextureView floating=nullptr);
    bool world_attachment_compare(std::uint32_t mask) const noexcept {
        // Z32 can saturate but still orders above a certified Z16 destination.
        return exact_float_view && supports_native_compare(mask);
    }
    void native_write(bool paired,std::uint32_t upper_bound,bool floating=true) noexcept {
        exact_float_view &= paired && floating;
        // A raw-only effect has no current D32 attachment. Keep that case
        // distinct from a current but fractional fixed-function depth.
        z16_range &= floating && upper_bound<=0xffffu;
        z24_range &= floating && upper_bound<=0xffffffu;
    }
    void native_clear() noexcept {
        exact_float_view=z16_range=z24_range=true;
        integer_pending_=integer_derivable_=false;
    }
    At1HalTexture texture{};
    At1HalTextureView view{};
    At1HalTexture integer{}, snapshot{};
    At1HalTextureView integer_view{}, snapshot_view{};
    NativeDepthSync::CachedGroup export_binding;
    ~SceneDepth() {
        export_binding.reset();
        if (snapshot_view) at1HalTextureViewRelease(snapshot_view);
        if (snapshot) memlog::del_texture(snapshot);
        if (integer_view) at1HalTextureViewRelease(integer_view);
        if (integer) memlog::del_texture(integer);
        if (view) at1HalTextureViewRelease(view);
        if (texture) memlog::del_texture(texture);
    }
};

std::uint32_t screen_depth_upper_bound(const std::uint32_t *setup) noexcept {
    // A flat Screen primitive writes its clamped integer origin. A wide
    // Z format alone does not invalidate a previously certified Z16 plane.
    return setup[49] ? setup[23] : std::min(setup[48],setup[23]);
}

struct Gen;
class SceneBindings;
struct WorldFloorClip;

using SceneBuffer=std::shared_ptr<std::remove_pointer_t<At1HalBuffer>>;

// Published ranges are immutable. A page may acquire a new suffix while old
// recordings retain its prefix; rollover releases only the writer's owner.
// Local words and vertex indices share the same page so a material binding
// can consume many distinct meshes without rebinding either geometry stream.
class WorldGeometryPages {
    At1HalDevice device_{};
    At1HalDevice queue_{};
    SceneBuffer page_;
    std::unique_ptr<std::uint32_t[]> words_;
    std::size_t used_{},published_{},capacity_{},cpu_capacity_{};
public:
    struct Reservation {
        SceneBuffer storage;
        std::uint32_t first_word{};
        std::span<std::uint32_t> words;
    };
    void reset() {
        page_.reset();words_.reset();used_=published_=capacity_=cpu_capacity_=0;
        device_=nullptr;queue_=nullptr;
    }
    void flush() {
        if(published_==used_)return;
        at1HalQueueWriteBuffer(queue_,page_.get(),published_*sizeof(std::uint32_t),
            words_.get()+published_,(used_-published_)*sizeof(std::uint32_t));
        published_=used_;
    }
    static std::uint64_t word_limit(At1HalDevice device) {
        auto limits=AT1_HAL_LIMITS_INIT;
        if(at1HalDeviceGetLimits(device,&limits)!=At1HalStatus_Success)
            throw std::runtime_error("Cannot query resident world geometry limits");
        return std::min(limits.maxBufferSize,limits.maxStorageBufferBindingSize)/sizeof(std::uint32_t);
    }
    void make_room(At1HalDevice device,At1HalDevice queue,std::size_t count,
                   std::size_t preferred=1u<<18) {
        if(device_!=device || queue_!=queue) {reset();device_=device;queue_=queue;}
        if(!page_ || count>capacity_-used_) {
            flush();
            const auto maximum=word_limit(device);
            if(count>maximum)throw std::runtime_error("Resident world geometry exceeds storage binding limit");
            const auto capacity=std::max<std::uint64_t>(count,std::min<std::uint64_t>(maximum,preferred));
            auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
            desc.label=sv("world geometry page");desc.size=capacity*sizeof(std::uint32_t);
            desc.usage=At1HalBufferUsage_Storage|At1HalBufferUsage_Vertex|At1HalBufferUsage_CopyDst;
            SceneBuffer page(memlog::new_buffer(device,&desc),memlog::del_buffer);
            if(!page)throw std::runtime_error("Cannot allocate resident world geometry page");
            if(cpu_capacity_<capacity) {
                words_=std::make_unique_for_overwrite<std::uint32_t[]>(capacity);
                cpu_capacity_=static_cast<std::size_t>(capacity);
            }
            page_=std::move(page);capacity_=static_cast<std::size_t>(capacity);
            used_=published_=0;
        }
    }
    // The render owner packs this reservation completely before another
    // reservation, rollover or upload can observe it.
    Reservation reserve(std::size_t count) {
        assert(count<=capacity_-used_);
        const auto first=used_;
        used_+=count;
        return {page_,static_cast<std::uint32_t>(first),{words_.get()+first,count}};
    }
};
WorldGeometryPages world_geometry_pages;

struct WorldMesh : WorldMeshTraits {
    std::shared_ptr<const scene_source::WorldGeometry> source;
    SceneBuffer storage;
    std::uint32_t count{},first_vertex{},local_words{};
    mutable std::array<std::unique_ptr<WorldFloorClip>,2> floor_clips;
    mutable std::shared_ptr<SceneBindings> uv_bindings;
};
struct WorldImage {
    SceneReplacement source;
    bool exact_alpha{};
    std::shared_ptr<DecodedTexture> texture;
};
struct WorldMaterialPlan {
    pc_material::Material material;
    std::optional<pc_material::Proof> proof;
    mutable std::array<std::array<At1HalRenderPipeline,4>,world_path_count> pipelines{};
};
struct WorldMaterial {
    std::array<std::uint32_t,kHwSetup> setup{};
    Look look;
    pc_material::AuthoredRaster authored;
    std::optional<std::array<unsigned,4>> atlas_taps;
    pc_material::AlphaRange atlas_alpha;
    std::optional<qmap_alpha_support::Chart> qmap_chart;
    std::shared_ptr<const scene_source::WorldGeometry> qmap_geometry;
    std::optional<qmap_alpha_support::LocalFootprint> qmap_support;
    SceneBuffer buffer;
    std::uint32_t setup_words{};
    std::shared_ptr<DecodedTexture> texture;
    native_image::TextureLease native_image;
    std::shared_ptr<const WorldImage> replacement;
    // Keep the source and sampled pass layouts resident when a fade crosses
    // a threshold. A changed proof within the same layout keeps its PSOs.
    std::array<WorldMaterialPlan,2> pc_plans;
    unsigned pc_current{};
};
// Immutable descriptors share an append-only storage page. An indirect
// candidate selects its own descriptor; equivalent raster state does not
// require a new bucket just because source sampling/coverage data differ.
// Instances retain the page independently of this bounded weak index.
using WorldMaterialWords=std::array<std::uint32_t,kHwSetup>;
struct WorldMaterialSlot {
    std::weak_ptr<std::remove_pointer_t<At1HalBuffer>> buffer;
    std::uint32_t words{};
};
std::map<WorldMaterialWords,WorldMaterialSlot> world_material_buffers;
NativeParameterArena<kHwSetup,At1HalBufferUsage_Storage,At1HalMemory_Upload,1024> world_materials{"world material descriptors"};
WorldMaterialWords world_material_cursor{};
At1HalDevice world_material_device{};
struct WorldUniform {
    std::array<float,4> rect{};
    scene_source::Matrix model{},billboard{};
    std::array<float,4> xy_kind{},tint{},uv_transform{};
    std::array<float,3> parameters{};
    std::uint32_t metadata_words{};
    // Active planes, source corners, clipped vec4 offset or first vertex,
    // and the immutable geometry's local word offset in its shared page.
    std::array<std::uint32_t,4> floor_info{};
    scene_source::Vector translation_end{}; // w is 1 for an affine endpoint and 0 for a source pose
    bool operator==(const WorldUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldUniform)==kWorldUniformBytes);
NativeParameterArena<sizeof(WorldUniform)/sizeof(std::uint32_t),At1HalBufferUsage_Uniform|At1HalBufferUsage_Storage>
    world_parameters{"world pose parameters"};
struct WorldCameraUniform {
    scene_source::Matrix view{},projection{};
    scene_source::Vector phase{}; // x: interpolation fraction for GPU-sampled world poses
    bool operator==(const WorldCameraUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldCameraUniform)==144);
struct WorldDrawParameters : WorldUniform {
    WorldCameraUniform particle_camera;
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> floor_planes{};
    bool operator==(const WorldDrawParameters &other) const {
        return WorldUniform::operator==(other) && particle_camera==other.particle_camera &&
            !std::memcmp(floor_planes.data(),other.floor_planes.data(),floor_info[0]*sizeof(floor_planes[0]));
    }
};
NativeParameterArena<sizeof(WorldCameraUniform)/sizeof(std::uint32_t),At1HalBufferUsage_Uniform|At1HalBufferUsage_Storage>
    world_cameras{"world camera parameters"};
struct WorldCameraLease {
    WorldCameraUniform state;
    NativeBufferSlice slice;
    std::shared_ptr<std::remove_pointer_t<At1HalBindGroup>> group;
};
std::array<WorldCameraLease,8> world_camera_leases;
unsigned next_world_camera{};
struct WorldModelUniform {
    std::array<std::uint32_t,4> info{};
    scene_source::Matrix camera{},normal{};
    scene_source::Vector eye{},fog{},clip{},color{};
    std::array<scene_source::Vector,4> coefficients{};
    scene_source::Basis lights{};
    std::array<scene_source::Vector,4> light_color{};
    std::array<scene_source::Matrix,4> blend{};
    bool operator==(const WorldModelUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldModelUniform)==640);
NativeParameterArena<sizeof(WorldModelUniform)/sizeof(std::uint32_t),At1HalBufferUsage_Uniform>
    world_models{"world model parameters"};
constexpr unsigned floor_polygon_capacity=scene_source::floor_corner_capacity+scene_source::floor_clip_capacity;
struct FloorCorner {
    scene_source::Vector position,stq;
};
using FloorPolygon=std::array<FloorCorner,floor_polygon_capacity>;
static_assert(sizeof(FloorCorner)==32);
constexpr auto floor_polygon_words=sizeof(FloorPolygon)/sizeof(std::uint32_t);
using FloorPolygonWords=std::array<std::uint32_t,floor_polygon_words>;
NativeParameterArena<floor_polygon_words,At1HalBufferUsage_Storage> world_floor_polygons{"world clipped floor corners"};
SceneBuffer world_floor_indices;
// Only the operation words are immutable CPU data. UV values can be
// produced by compute and must not be overwritten by a deferred upload.
NativeParameterArena<4,At1HalBufferUsage_Uniform> world_uv_operations;
NativeParameterArena<4,At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc> world_uv_constants;
void flush_world_parameters() {
    world_materials.flush();
    world_parameters.flush();world_models.flush();world_cameras.flush();world_floor_polygons.flush();
    world_uv_operations.flush();world_uv_constants.flush();world_geometry_pages.flush();
}
std::array<NativeParameterArena<4,At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc,At1HalMemory_Device>,2> world_uv_values;
struct WorldParameters {
    NativeBufferSlice slice;
    SceneBuffer owner;
    explicit operator bool() const {return bool(owner);}
};
struct WorldFloorClip {
    scene_source::Matrix model;
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> planes;
    unsigned plane_count{},count{};
    WorldParameters polygon;
    WorldUniform raster_state{};
    WorldParameters raster_uniform;

    bool matches(const WorldDrawParameters &state) const {
        return plane_count==state.floor_info[0] &&
            !std::memcmp(&model,&state.model,sizeof(model)) &&
            !std::memcmp(planes.data(),state.floor_planes.data(),plane_count*sizeof(planes[0]));
    }
};
struct WorldUvNumber {
    unsigned arena{};
    WorldParameters value;
};
struct WorldUvResident final : scene_source::WorldUvLease {
    At1HalDevice device{};
    unsigned arena{};
    WorldParameters value;
    std::shared_ptr<const WorldUvNumber> number;
    std::shared_ptr<const scene_source::WorldUvExpression> sampled_source;
    mutable std::weak_ptr<const WorldUvResident> sampled_right;
    mutable double sampled_alpha{};
    mutable std::shared_ptr<const WorldUvResident> sampled_result;
};
struct WorldUvCalculation {
    std::shared_ptr<const scene_source::WorldGeometry> geometry;
    WorldUniform state{};
    WorldModelUniform program{};
    WorldParameters dependency;
    std::shared_ptr<const WorldUvNumber> result;
};
std::map<std::array<std::uint32_t,2>,std::weak_ptr<const WorldUvNumber>> world_uv_literals;
std::array<std::uint32_t,2> world_uv_literal_cursor{};
// UV producers only access immutable geometry/poses and fresh storage
// slices. Keep their ordered dispatches together; HAL tracks dependencies
// between dispatches, including a previous UV value used by the next one.
class WorldUvComputeBatch {
    At1HalEncoder encoder_{};
    At1HalComputePass pass_{};
public:
    WorldUvComputeBatch()=default;
    WorldUvComputeBatch(const WorldUvComputeBatch &)=delete;
    ~WorldUvComputeBatch() { close(); }
    void close() {
        if (!pass_) return;
        at1HalComputePassEnd(pass_);
        at1HalComputePassRelease(std::exchange(pass_,nullptr));
        encoder_=nullptr;
    }
    At1HalComputePass begin(At1HalEncoder encoder) {
        if (encoder_!=encoder) close();
        if (!pass_) {
            auto desc=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;
            desc.label=sv("native UV dependency");
            pass_=memlog::begin_compute(encoder,&desc);
            if (!pass_) throw std::runtime_error("Cannot begin native UV dependency pass");
            encoder_=encoder;
            at1HalComputePassSetPipeline(pass_,g_gpu.world_uv_pipeline);
        }
        return pass_;
    }
};
std::shared_ptr<const WorldUvResident> resolve_world_uv_value(At1HalEncoder,
    const std::shared_ptr<scene_source::WorldUvValue> &,const std::function<void()> &before_compute={},
    WorldUvComputeBatch *batch=nullptr);
std::shared_ptr<const WorldUvResident> sample_world_uv_value(At1HalEncoder,
    const std::shared_ptr<scene_source::WorldUvValue> &,
    const std::shared_ptr<scene_source::WorldUvValue> &,double,const std::function<void()> &before_compute,
    WorldUvComputeBatch *batch=nullptr);
WorldParameters field_model_parameters;
struct WorldPreparedNative;
struct WorldInstance {
    SceneWorldDraw source;
#ifdef _WIN32
    std::uint64_t player_qa_source{};
#endif
    std::shared_ptr<const WorldMesh> mesh;
    std::shared_ptr<WorldMaterial> material;
    std::shared_ptr<DecodedTexture> texture;
    mutable std::optional<pc_material::Proof> source_pc_proof;
    std::array<std::uint32_t,4> scissor{};
    WorldDrawParameters state;
    WorldParameters uniform;
    mutable WorldDrawParameters sampled_state{};
    mutable WorldParameters sampled_uniform;
    mutable WorldModelUniform program_state;
    mutable WorldParameters program_uniform;
    mutable WorldModelUniform sampled_program_state;
    mutable WorldParameters sampled_program_uniform;
    mutable std::shared_ptr<WorldPreparedNative> prepared_native;
};
void reset_world_preparation(WorldInstance &);

struct HeldFieldWave {
    using Box=scene_snapshot_batch::Rect;
    struct Binding {
        std::size_t offset{}, size{};
        mutable std::shared_ptr<std::remove_pointer_t<At1HalBindGroup>> group;
    };
    struct Batch { std::size_t action, first, count; Box bounds; Binding binding; };
    std::vector<Batch> batches;
    std::vector<std::array<std::uint32_t,8>> shapes;
    std::uint64_t pixels{};
    Binding binding;
};

struct HeldCanvasInk {
    At1HalTexture texture{};
    At1HalTextureView view{};
    At1HalBuffer header{};
    At1HalBindGroup capture{};
    std::uint32_t width{},height{};
    std::uint64_t bytes() const noexcept { return std::uint64_t(width)*height*4; }
    ~HeldCanvasInk() {
        if (capture) memlog::del_group(capture);
        if (header) memlog::del_buffer(header);
        if (view) at1HalTextureViewRelease(view);
        if (texture) memlog::del_texture(texture);
    }
};

struct OrderedSceneFrame final : ::at1::wgpu_scene::MotionScene {
    struct Draw {
        Run run;
        std::uint32_t setup_index{};
        std::shared_ptr<DecodedTexture> texture;
        bool self_source{}, destination{};
    };
    enum class Copy { source, color, depth, both };
    struct Authored {
        std::shared_ptr<const ::at1::effect_author::Group> group;
        std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording> resident;
    };
    using Buffer=std::shared_ptr<std::remove_pointer_t<At1HalBuffer>>;
    // UI raster is held at its source pose. Persistent world
    // meshes and authored effect states never enter this vertex allocation.
    struct Geometry {
        struct ActionPlan {
            std::uint64_t prefix_work{};
            bool source_copy_read{};
        };
        Buffer vertices,setups,view,metadata;
        std::vector<ActionPlan> plan;
        std::uint64_t total_work{};
        std::size_t world_actions{};
        std::vector<scene_snapshot_batch::Rect> bounds;
        std::vector<HeldFieldWave> fields;
        std::shared_ptr<SceneBindings> bindings;
    };
    mutable std::shared_ptr<const Geometry> geometry;
    mutable std::weak_ptr<const unsigned> prepared_successor;
    static constexpr unsigned camera_pair_limit=4;
    struct CameraPair { scene_source::Camera left,right; };
    struct WorldEndpoints {
        const WorldInstance *right{};
        bool model_changes{}, tint_changes{};
        unsigned camera_pair=camera_pair_limit;
        WorldParameters linear_pose;
    };
    mutable std::array<CameraPair,camera_pair_limit> camera_pairs{};
    // Indexed by the World actions in source order. The sampled successor
    // holds its own instances and must match prepared_successor.
    mutable std::vector<WorldEndpoints> world_endpoints;
    using EffectTransition=::at1::wgpu_scene::EffectRenderer::Transition;
    mutable std::vector<EffectTransition> authored_endpoints;
    mutable std::size_t prepared_action_count{};
    // These resources are initialized only by the required source encoder.
    // MotionPresenter waits for both source receipts before using a pair.
    bool prepare_source(At1HalEncoder) const noexcept;
    bool prepare_pair(const OrderedSceneFrame &,At1HalEncoder) const noexcept;
    // State comparison never extends the successor frame's lifetime.
    std::shared_ptr<const unsigned> identity=std::make_shared<const unsigned>(0);
    mutable std::weak_ptr<const unsigned> evaluated_successor;
    mutable bool evaluated_motion{};
    struct Canvas {
        std::shared_ptr<const HeldCanvasInk> ink;
        scene_snapshot_batch::Rect bounds;
    };
    using World=std::shared_ptr<const WorldInstance>;
    using Action=std::variant<Draw,Copy,Authored,Canvas,World>;
    At1HalDevice device{}; // render owner's device; reset retires this tape first
    std::uint64_t continuity{}, picture{};
    bool trace{};
    std::uint32_t width{},height{},logical_w{},logical_h{},scale{};
    float projection{};
    std::array<std::uint8_t,4> clear{};
    struct Seed {
        At1HalTexture color{},depth{},exact{};
        bool exact_float_view{},z16_range{},z24_range{};
        bool integer_pending{};
        bool integer_derivable{};
        std::optional<SeedDepthValue> known_depth;
        ~Seed() {
            for (auto t:{color,depth,exact}) if(t) at1HalTextureRelease(t);
        }
        struct PlanePlan {
            std::optional<SeedDepthValue> known;
            bool derive{};
            bool exact() const { return !known && !derive; }
            bool depth() const { return !known || !known->float_known; }
            unsigned pixel_bytes() const { return 4*(1u+exact()+depth()); }
        };
        unsigned pixel_bytes() const { return 4*(bool(color)+bool(exact)+bool(depth)); }
        // The caller owns a fresh or uniquely reusable slot. Stage allocations
        // before changing its kind so a refused capture leaves it reusable.
        bool prepare(At1HalDevice device,At1HalExtent3D extent,PlanePlan plan) {
            using Texture=std::unique_ptr<std::remove_pointer_t<At1HalTexture>,decltype(&at1HalTextureRelease)>;
            auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
            desc.size=extent;
            desc.usage=At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst;
            const auto allocate=[&](bool missing,At1HalTextureFormat format) {
                desc.format=format;
                return Texture{missing ? at1HalDeviceCreateTexture(device,&desc) : nullptr,at1HalTextureRelease};
            };
            const bool copy_exact=plan.exact(),copy_depth=plan.depth();
            Texture next_color(nullptr,at1HalTextureRelease),next_exact(nullptr,at1HalTextureRelease),next_depth(nullptr,at1HalTextureRelease);
            if ((!color || (copy_exact && !exact) || (copy_depth && !depth)) &&
                !try_motion_allocation([&] {
                    next_color=allocate(!color,At1HalTextureFormat_RGBA8Unorm);
                    next_exact=allocate(copy_exact && !exact,At1HalTextureFormat_R32Uint);
                    next_depth=allocate(copy_depth && !depth,At1HalTextureFormat_Depth32Float);
                    return (color || next_color) && (!copy_exact || exact || next_exact) &&
                        (!copy_depth || depth || next_depth);
                })) return false;
            if(next_color) color=next_color.release();
            if(next_exact) exact=next_exact.release();
            if(next_depth) depth=next_depth.release();
            if(!copy_exact && exact) at1HalTextureRelease(std::exchange(exact,nullptr));
            if(!copy_depth && depth) at1HalTextureRelease(std::exchange(depth,nullptr));
            known_depth=plan.known;
            return true;
        }
    };
    std::shared_ptr<Seed> seed;
    std::vector<Action> actions;
    using RasterSetup=std::array<std::uint32_t,kHwSetup>;
    std::vector<RasterSetup> held_setups;
    std::vector<Vtx> held_vertices;
    const RasterSetup &setup_for(const Draw &draw) const { return held_setups[draw.setup_index]; }
    void hold_draw(Draw draw,const std::uint32_t *setup,std::span<const Vtx> vertices) {
        draw.setup_index=static_cast<std::uint32_t>(held_setups.size());
        draw.run.first_vertex=static_cast<std::uint32_t>(held_vertices.size());
        std::copy_n(setup,kHwSetup,held_setups.emplace_back().begin());
        const auto first=held_vertices.insert(held_vertices.end(),vertices.begin(),vertices.end());
        for (auto v=first;v!=held_vertices.end();++v)
            v->si=(v->si&0xc0000000u)|draw.setup_index;
        actions.emplace_back(std::move(draw));
    }
    using WorldKey=std::pair<std::uint64_t,std::uint64_t>;
    std::map<WorldKey,World> world_nodes; // persistent identities, independent of draw ordinal
    using Effect=std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording>;
    std::map<WorldKey,Effect> authored_nodes;
    std::unordered_set<const DecodedTexture *> texture_keys;
    std::size_t bytes{}, texture_bytes{};
    std::uint64_t canvas_bytes{};
    bool has_source_copy{};
    bool has_parts() const noexcept {return !world_nodes.empty() || !authored_nodes.empty();}
    std::size_t work_units() const noexcept override { return actions.size(); }
    bool moves_to(const MotionScene &) const noexcept override;
    bool record_to(const MotionScene &,::at1::scene_motion::Sample,At1HalEncoder,
        const ::at1::wgpu_scene::HeldSceneTarget &) const override;
    // Closed-interval evaluation also verifies the exact retained sources.
    // Window presentation records only strict interior samples in record_ordered.
    unsigned record_ordered(const MotionScene &,::at1::scene_motion::Sample,
        std::span<const At1HalEncoder>,const ::at1::wgpu_scene::HeldSceneTarget &) const override;
    struct ChunkProof {
        std::span<const At1HalEncoder> following;
        unsigned used{};
    };
    bool record_sample(const MotionScene &,::at1::scene_motion::Sample,At1HalEncoder,
        const ::at1::wgpu_scene::HeldSceneTarget &,ChunkProof *chunks=nullptr,
        PipelineUse world_pipeline_use=PipelineUse::Draw) const;
};

struct SceneShadow {
    At1HalTexture texture{};
    At1HalTextureView view{};
    std::uint64_t bytes{};
    std::uint64_t recording{};
    SceneShadow() = default;
    SceneShadow(const SceneShadow &) = delete;
    void reset() {
        if (view) at1HalTextureViewRelease(std::exchange(view,nullptr));
        if (texture) memlog::del_texture(std::exchange(texture,nullptr));
        g_scene_shadow_bytes-=std::exchange(bytes,0);
    }
    ~SceneShadow() { reset(); }
};

struct Gen {
    std::uint64_t color_resource{};
    struct MotionHistory {
        ::at1::effect_author::Group group;
        std::vector<::at1::wgpu_scene::AuthoredPart> parts;
        std::unique_ptr<OrderedSceneFrame> native;
        std::uint64_t epoch{},layout{},depth_revision{};
        std::size_t bytes{};
    };
    std::optional<MotionHistory> motion;
    std::uint64_t encounter_field{}; // verified Qmap field view of the current color
    at1::dialogue_scene::Receipt dialogue_paint;
    at1::presented_geometry::Roster pointer_roster;
    desktop_input::GeometryReceipt pointer_geometry;
    std::uint64_t pointer_write_frame{};
    struct PortraitPaint {
        at1::dialogue_scene::PortraitLink link;
        at1::ui_coordinates::DisplayMetrics display;
    };
    std::array<PortraitPaint,2> portrait_paint;
    std::size_t last_motion_op{}; // one-based index of the latest typed draw on the live tape
    MotionPrefixStamp motion_clean_color; // follows the actual native color bank, including COW
    bool motion_alpha_from_mover{};
    const char *motion_refusal="no-complete-clear";
    unsigned motion_reseeded{}, motion_no_history{};
    struct PrefixAudit {
        const char *frontier{}, *previous_refusal{};
        std::uint64_t color_resource{},depth_resource{};
        unsigned command{},color_format{},depth_format{},flags{};
        unsigned color_reset{}, depth_reset{}, host_import{}, other_import{};
        unsigned full_solid{}, solid_alpha{}, solid_flags{}, solid_modes{};
    } motion_prefix_audit;
    int w = 0, h = 0;
    std::uint32_t logical_w = 0, logical_h = 0, scale = 0;
    bool widescreen = false;
    bool obsolete_extent = false;
    float x_scale = ::at1::camera::classic_x_scale;
    SurfaceLayout surface_layout{};
    std::uint64_t source_snapshot_bytes = 0;
    std::uint64_t id = 0;  // never reused, so a cached bind group can name the picture it samples
    At1HalTexture color = nullptr, depth = nullptr;
    At1HalTextureView color_view = nullptr, depth_view = nullptr;
    std::weak_ptr<const void> sealed_color;
    std::shared_ptr<SceneDepth> depth_owner;
    At1HalTexture source_snapshot = nullptr;
    At1HalTextureView source_snapshot_view = nullptr;
    std::array<float,4> raster_view{};
    std::uint64_t raster_view_offset{}; // byte offset in the current prepared scene upload
    At1HalBindGroup ordered_feedback{};
    std::array<At1HalTextureView,2> ordered_feedback_views{};
    At1HalBindGroup bind_ordered_feedback() {
        const auto &z=*depth_owner;
        const std::array views{color_view,z.integer_view};
        if (ordered_feedback && ordered_feedback_views==views) return ordered_feedback;
        if (ordered_feedback) memlog::del_group(std::exchange(ordered_feedback,nullptr));
        if (at1HalTextureGetFormat(color)!=At1HalTextureFormat_RGBA8Unorm ||
            at1HalTextureGetFormat(z.integer)!=At1HalTextureFormat_R32Uint ||
            at1HalTextureGetFormat(z.texture)!=At1HalTextureFormat_Depth32Float ||
            !(at1HalTextureGetUsage(color)&At1HalTextureUsage_StorageBinding) ||
            !(at1HalTextureGetUsage(z.integer)&At1HalTextureUsage_StorageBinding)) return nullptr;
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        entries[0].textureView=views[0];
        entries[1].binding=1; entries[1].textureView=views[1];
        auto group=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        group.layout=g_gpu.map_ordered_target_layout;
        group.entryCount=std::size(entries); group.entries=entries;
        ordered_feedback=memlog::new_group(g_gpu.ctx->device,&group);
        ordered_feedback_views=views;
        return ordered_feedback;
    }
    void release_source_snapshot() {
        if (source_snapshot_view) at1HalTextureViewRelease(std::exchange(source_snapshot_view,nullptr));
        if (source_snapshot) memlog::del_texture(std::exchange(source_snapshot,nullptr));
        g_scene_shadow_bytes-=std::exchange(source_snapshot_bytes,0);
    }
    ~Gen() {
        if (ordered_feedback) memlog::del_group(ordered_feedback);
        release_source_snapshot();
        if (color_view) at1HalTextureViewRelease(color_view);
        if (color) memlog::del_texture(color);
    }
};

void pointer_color_write(Gen &g,std::uint64_t source) {
    g.pointer_geometry.reset();
    if (!source || g.pointer_write_frame!=source) {
        g.pointer_roster={};g.pointer_write_frame=source;
        if (g.dialogue_paint.source!=source) g.dialogue_paint={};
    }
}
void pointer_color_revoke(Gen &g) {
    g.pointer_geometry.reset();g.pointer_roster={};g.pointer_write_frame=0;g.dialogue_paint={};
}

enum class SceneForkReason : std::uint8_t { target_rebind, world_color, world_motion_depth,
    raster_color, raster_auxiliary, raster_motion_depth, canvas, rgb24, authored, count };

struct LOp {
    enum Kind { Draw, World, WorldUv, Copy, SourceCopy, SceneSeal, SceneFork, SurfaceResize, SurfaceRestore, SceneCanvas, Authored, Absorbed, SurfaceRgb24 } kind = Draw;
    std::uint32_t after = 0;
    Gen *g = nullptr, *src = nullptr;
    SurfaceLayout surface_layout{};
    SceneForkReason fork_reason{};
    bool full_color_overwrite = false, full_rgb_overwrite = false;
    bool reads_fork_alpha = false;
    bool initialize_replaced_color = false;
    std::uint64_t picture{}, picture_layout{}; // only SceneSeal, before scene_extent
    std::uint64_t motion_epoch{};
    std::optional<std::array<std::uint8_t,4>> motion_clear; // full RGBA + Z=0 overwrite
    std::uint32_t param = 0, run_first = 0, run_count = 0;
    bool motion_marked = false, motion_owner_written = false;
    bool motion_seed = false;
    bool motion_reset_color = false, motion_reset_z = false; // complete original solid coverage
    bool full_exact_depth_write = false; // paired native raster replaces the entire plane unconditionally
    bool motion_full_solid = false; // bounded audit of ABE/coverage, not overwrite authority
    bool ui_canvas = false; // authored color-only ink, independent of packed source memory
    std::uint32_t rect[4] = {};
    bool clear = false;
    bool src_frozen = false;
    bool destination_snapshot = false;
    bool copy_color = true, copy_exact_depth = false; // Copy only; independent destination planes
    bool snapshot_shape = false; // Copy for one ordinary, unrelocated composition shape
    bool backdrop = false, clear_color = false, clear_depth = false;
    bool storage_depth = false;
    std::uint16_t snapshot_probe = 0;
    At1HalBindGroup canvas_group = nullptr;
    At1HalTexture canvas_scratch = nullptr;
    std::shared_ptr<WorldInstance> world;
    std::shared_ptr<scene_source::WorldUvValue> world_uv;
    std::shared_ptr<const SceneSurfaceValue> surface;
    std::shared_ptr<const ::at1::hd::Image> rgb24;
    ::at1::display_resources::RasterLease sampled_color;
    std::shared_ptr<const SceneColorRead> rgb24_raster;
    bool rgb24_surround=false;
};

struct SceneForkReplacement {
    LOp *initialize{};
    const LOp *barrier{};
    bool inherit_alpha{};
};

// Inspect only operations this encode call can execute. A seal, new source
// copy, sampled draw, or unrecognized operation keeps the preserving copy.
// An empty depth clear may lead the replacement; initialize its color Load
// without changing either the depth clear or the source motion recipe.
SceneForkReplacement fork_replacement(std::span<LOp> suffix,std::uint32_t upto,const Gen &destination) {
    LOp *first_draw=nullptr;
    // Every later fork is a barrier, so these walks cover disjoint suffixes.
    for (auto &op:suffix) {
        if (op.after>upto) return {nullptr,&op};
        if (op.kind==LOp::Absorbed || op.kind==LOp::WorldUv) continue;
        if (op.kind!=LOp::Draw || op.g!=&destination || op.src || op.destination_snapshot || op.storage_depth)
            return {nullptr,&op};
        if (op.clear || op.clear_color ||
            (op.full_color_overwrite && (!op.motion_marked || op.motion_seed || op.motion_clear)))
            return {first_draw ? first_draw : &op,nullptr};
        // An RGB replacement must directly initialize the new attachment.
        // Keep any earlier operation or motion reader in its original order.
        if (!first_draw && op.full_rgb_overwrite && op.run_count==1 && !op.motion_marked)
            return {&op,&op,true};
        if (!op.clear_depth || op.run_count || op.surface_layout.color || op.motion_marked)
            return {nullptr,&op};
        if (!first_draw) first_draw=&op;
    }
    return {};
}

enum class SceneForkBarrier : unsigned { encode_end, encode_boundary, color_reader, snapshot, raster_rgb24,
    raster, world, other, count };

SceneForkBarrier scene_fork_barrier(const LOp *op,std::uint32_t upto,const Gen &destination) {
    using Barrier=SceneForkBarrier;
    if (!op) return Barrier::encode_end;
    if (op->after>upto) return Barrier::encode_boundary;
    if (op->kind==LOp::SceneSeal || op->kind==LOp::SourceCopy || op->src==&destination)
        return Barrier::color_reader;
    if (op->destination_snapshot || op->kind==LOp::Copy) return Barrier::snapshot;
    if (op->kind==LOp::Draw && op->g==&destination)
        return op->surface_layout.color_format==1 ? Barrier::raster_rgb24 : Barrier::raster;
    if (op->kind==LOp::World && op->g==&destination) return Barrier::world;
    return Barrier::other;
}

struct SceneWork {
    Context ctx{};
    using ShadowExtent = std::pair<std::uint32_t,std::uint32_t>;
    std::map<ShadowExtent,SceneShadow> shadows;
    ShadowExtent last_shadow_extent{};
    SceneShadow *last_shadow{};
    std::uint64_t shadow_recording{1};
    // Free frozen-source storage, independent of presentation/Gen ownership.
    // Different banks can still hold distinct snapshots on the same tape.
    struct FrozenSourceSlot {
        int w{},h{};
        SceneShadow storage;
    };
    std::array<FrozenSourceSlot,4> free_sources;
    std::vector<std::unique_ptr<Gen>> retired;
    std::array<std::unique_ptr<Gen>,4> recycled;
    std::vector<Vtx> vertices;
    std::vector<std::uint32_t> setups;
    std::uint64_t raster_setup_bytes{};
    struct RasterView { std::array<float,4> values;std::uint64_t offset; };
    std::vector<RasterView> raster_views;
    using MaterialSource=std::variant<std::monostate,native_image::TextureLease,std::shared_ptr<const ::at1::hd::Image>>;
    std::vector<MaterialSource> material_sources;
    std::vector<Run> runs;
    std::vector<LOp> ops;
    struct WorldResourceKey {
        std::uint64_t lifetime{},resource{},variant{};
        auto operator<=>(const WorldResourceKey &) const = default;
    };
    WorldMeshCache<WorldResourceKey,scene_source::WorldGeometry,WorldMesh> world_resources;
    struct WorldState {
        std::uint64_t resource{};
        WorldDrawParameters state;WorldParameters uniform;
        WorldModelUniform program_state;WorldParameters program_uniform;
        std::shared_ptr<WorldMaterial> material;
        std::array<std::uint32_t,kSetupWords> material_setup{};
        std::array<std::uint32_t,8> material_mips{};
        std::optional<std::array<std::int32_t,4>> material_atlas_cell;
        std::shared_ptr<const scene_source::WorldGeometry> material_geometry;
        Look admission_look;
        std::uint32_t material_projection{};
        bool static_texture{};
        std::array<std::uint32_t,4> scissor_chart{},scissor{};
        // Keep overlapping immutable publications until their tape/history
        // leases expire. Admission reuses one expired pose and drops any
        // others, so capture reaches steady reuse as old endpoints retire.
        // At admission, size follows live publications plus at most one idle
        // writer; pointer capacity keeps that high-water mark until retirement.
        std::vector<std::shared_ptr<WorldInstance>> instances;
        std::map<std::uint64_t,WorldUvCalculation> uv_values;
    };
    std::map<std::pair<std::uint64_t,std::uint64_t>,WorldState> world_states;
    // Index immutable replacements independently of mutable world instances.
    // Only actual material/history leases keep their GPU allocations alive.
    struct WorldImageKey {
        std::uintptr_t image{};
        std::array<std::uint32_t,7> descriptor{};
        bool exact_alpha{};
        auto operator<=>(const WorldImageKey &) const = default;
    };
    std::map<WorldImageKey,std::weak_ptr<const WorldImage>> world_images;
    WorldImageKey world_image_cursor{};
    std::array<SceneBuffer,3> world_sample_pose_pages,world_indirect_input_pages;
    struct AuthoredWork {
        std::shared_ptr<const void> owned;
        RecordSceneWork record;
        std::shared_ptr<const ::at1::effect_author::Group> motion;
        std::uint64_t motion_layout{};
        std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording> resident;
    };
    std::vector<AuthoredWork> authored;
    // This ledger is independent of submit-local LB/tape storage. Off by
    // default; an epoch rejects stale work across enable/disable and reset.
    bool motion_capture{};
    std::uint64_t motion_epoch{1}, motion_continuity{1}, motion_picture{}, motion_layout{}, motion_audit{};
    std::optional<SceneMotionFrame> sealed_motion;
    std::weak_ptr<const OrderedSceneFrame> previous_native_motion;
    std::weak_ptr<const void> previous_motion_color;
    std::uint64_t motion_held_source{};
    struct ReplayScratch {
        At1HalDevice device{};
        At1HalDevice queue{};
        std::uint32_t width{},height{};
        std::unique_ptr<Gen> planes;
        std::unique_ptr<SceneShadow> shadow;
    } replay_scratch;
    struct MotionSeeds {
        struct Slot {
            std::shared_ptr<OrderedSceneFrame::Seed> storage;
            bool handed_off{};
            std::uint32_t width{},height{};
            bool reusable() const noexcept { return handed_off && storage.use_count()==1; }
            std::uint64_t bytes() const noexcept { return storage ? std::uint64_t(width)*height*storage->pixel_bytes() : 0; }
        };
        // Queued originals and the current pair can all lease their prefix.
        // Peak storage stays bounded by the actual resident planes below.
        std::array<Slot,host_presentation::retained_source_capacity+2> slots;
        At1HalDevice device{};
    } motion_seeds;
    struct MotionCanvases {
        struct Slot {
            std::shared_ptr<HeldCanvasInk> ink;
            bool handed_off{};
            bool reusable() const { return handed_off && ink.use_count()==1; }
        };
        std::array<Slot,24> slots;
        std::uint64_t epoch{};
    } motion_canvases;
    std::vector<std::shared_ptr<const void>> sealed_colors;
    std::size_t cursor = 0;
    std::uint32_t at = 0;
    bool prepared = false;
    std::uint64_t render_gen = 1;
    At1HalBuffer vbuf = nullptr, sbuf = nullptr, dummy_buf = nullptr;
    std::uint64_t vcap = 0, scap = 0;
    At1HalTexture dummy_tex = nullptr, dummy_depth = nullptr;
    At1HalTextureView dummy_view = nullptr, dummy_depth_view = nullptr;
    std::uint64_t cap_bytes = 768ull << 20;
} LV;

NativeDepthSync native_depth_sync;

void SceneDepth::ensure_integer(At1HalEncoder encoder,unsigned width,unsigned height,At1HalTextureView floating) {
    if (!integer_pending_) return;
    const auto frame=tail_trace::source_frame;
    const bool trace=tail_trace::includes(frame);
    const auto begin=trace ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    if (!floating) floating=view;
    if (!encoder || !floating || !integer_view || !width || !height)
        throw std::runtime_error("Native integer depth export has no source");
    At1HalTextureView before=nullptr;
    if (!integer_derivable_ && !native_depth_sync.direct_depth_sync()) {
        if (!snapshot_view) throw std::runtime_error("Native integer depth export has no snapshot");
        auto source=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,destination=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        source.texture=integer;destination.texture=snapshot;
        const At1HalExtent3D extent{width,height,1};
        at1HalEncoderCopyTextureToTexture(encoder,&source,&destination,&extent);
        before=snapshot_view;
    }
    // Cache only the depth owner's stable attachment tuple, never private replay D32 views.
    native_depth_sync.sync_authored_depth(encoder,floating,before,integer_view,width,height,integer_derivable_,
        floating==view ? &export_binding : nullptr);
    if(trace)tail_trace::event("scene-depth-export",frame,integer_derivable_,std::uint64_t(width)*height,
        begin,tail_trace::Clock::now());
    integer_pending_=integer_derivable_=false;
}

// Authored effects write the scene's canonical D32 attachment. Export is
// deferred until an explicit integer reader, never eagerly after an effect.
struct SceneAuthoredDepth {
    SceneDepth &target;
    At1HalTextureView floating;
    unsigned width,height;
    enum class Write { none, deferred };
    Write write;

    SceneAuthoredDepth(SceneDepth &target,At1HalTextureView floating,unsigned width,unsigned height,
                       bool writes)
        : target(target),floating(floating),width(width),height(height),
          write(writes ? Write::deferred : Write::none) {}

    At1HalTextureView exact_attachment() const noexcept {
        return nullptr;
    }
    void before(At1HalEncoder encoder) const {
        // A saturated 32-bit integer can carry information absent from D32.
        // Publish an intervening change before another authored group could
        // return that texel to the same float value. Ordinary <=24-bit scene
        // depth has no such history dependency.
        if (write!=Write::none && !target.z24_range)
            target.ensure_integer(encoder,width,height,floating);
    }
    void after(At1HalEncoder encoder) const {
        (void)encoder;
        if (write==Write::none) return;
        target.mark_native_depth_write();
    }
};

SurfaceResampler surface_resampler;
TextureDecoder native_texture_decoder;


struct Scene {
    bool on = false, valid = false, depth = false, widescreen = false;
    std::uint32_t width = 0, height = 0, logical_w = 0, logical_h = 0;
    float x_scale = ::at1::camera::classic_x_scale;
    std::uint32_t color_format{},depth_format{},triangles{},rgba8_draws{};
    std::uint32_t sprites = 0, canvases = 0;
    bool non_movie_source = false;
    std::unique_ptr<Gen> gen;
    const char *reason = "no full clear";
    std::uint32_t culprit[6] = {};
    std::uint64_t boundary = 0;
    std::uint64_t last_wide_source = 0;
    bool wide_clear = false;
    bool classic_scanout = false;
    bool scanning_current = false;
    bool selecting_waiting_bank = false;
    bool wide_scanout = false;
    bool prepared_back_bank = false;
    Gen *selection = nullptr;
    At1HalTexture canvas_scratch = nullptr;
    At1HalTextureView canvas_view = nullptr;
    std::uint32_t canvas_w = 0, canvas_h = 0;
    bool prepared_color() const {
        // Valid work starts with a complete overwrite. With a confirmed wide
        // source scanning the other bank, even a clear-only bank has valid RGB.
        return valid && widescreen && prepared_back_bank && non_movie_source &&
            !(triangles || sprites || canvases);
    }

} SC;

struct DeferredScene {
    std::unique_ptr<Gen> gen;
    bool depth = false; // current contents of this exact Z plane, independent of RGB
    std::uint64_t boundary = 0;
    std::uint32_t color_format{},depth_format{},triangles{},rgba8_draws{};
    std::uint32_t sprites = 0, canvases = 0;
    bool non_movie_source = false;
    bool awaiting_source = false; // ordered bank switch preceded the next source token
    bool prepared_color = false, wide_clear = false;
    bool owned() const { return boundary || awaiting_source; }
    void invalidate() {
        boundary = 0;
        depth = false;
        awaiting_source = prepared_color = wide_clear = false;
    }
};
std::map<std::uint64_t,DeferredScene> native_targets;
std::vector<SceneSurfaceBinding> source_surfaces;
std::map<std::uint64_t,std::weak_ptr<const void>> surface_owners;
// A drawable extent is host presentation state. Changing it cannot retire
// an authored surface before the next writer publishes its replacement.
std::unordered_map<std::uint64_t,SceneColorRead> source_color_reads;
std::unordered_map<std::uint64_t,Gen*> resizing_surfaces;
// Borrow the retained owners in the original order. Callers may update a
// bank, but do not insert or erase targets during the traversal.
struct RetainedScenes {
    struct Iterator {
        decltype(native_targets)::iterator value;
        DeferredScene *operator*() const {return &value->second;}
        Iterator &operator++() {++value;return *this;}
        bool operator!=(const Iterator &other) const {return value!=other.value;}
    };
    Iterator begin() const {return {native_targets.begin()};}
    Iterator end() const {return {native_targets.end()};}
};
RetainedScenes retained_scenes() {return {};}
bool any_retained_scene() {
    for(const auto *bank:retained_scenes()) if(bank->owned()) return true;
    return false;
}
struct SceneOutput {
    std::uint32_t width{},height{},logical_w{},logical_h{};
    bool widescreen{};
    float x_scale = ::at1::camera::classic_x_scale;
    bool operator==(const SceneOutput &) const = default;
} scene_output;





// A committed batch on a shared physical Z owner updates all its color
// banks, including those not currently selected for draws. This restores
// only the exact same texture lease and layout, never a coincidental address.
void publish_shared_depth() {
    if (!SC.valid || !SC.depth || !SC.gen || !SC.gen->depth_owner) return;
    for (auto *bank:retained_scenes())
        if (bank->owned() && bank->gen && bank->gen->depth_owner==SC.gen->depth_owner)
            bank->depth=true;
}

// Retire stale versions of these exact color/depth identities after a write.
void invalidate_surface_versions(bool color,bool depth) {
    const auto &writer=*SC.gen;
    const auto depth_resource=writer.depth_owner->resource;
    for(auto *bank:retained_scenes()) if(bank->owned() && bank->gen.get()!=&writer) {
        const auto &other=*bank->gen;
        if(color && other.color_resource==writer.color_resource) bank->invalidate();
        else if(depth && other.depth_owner->resource==depth_resource &&
                other.depth_owner!=writer.depth_owner) bank->depth=false;
    }
}

// Handles index the still-mutable scene recording; the original values stay
// in LV. Each handle describes only the compatible shifted alternative.
constexpr std::size_t kNoPortraitField = std::size_t(-1);
constexpr float portrait_shift(at1::hud_source::Family side,unsigned width,float scale) {
    const auto inset=static_cast<float>(::at1::camera::project_x(0,width,scale));
    if (side==at1::hud_source::Family::portrait_left) return -inset;
    if (side==at1::hud_source::Family::portrait_right) return inset;
    return 0;
}

constexpr std::uint32_t portrait_sampling_phase(float shift,float scale) {
    return at1::ui_coordinates::source::sampling_phase(shift,scale).offset;
}
struct PortraitPiece {
    std::size_t vertex = 0, run = 0, draw = 0;
    std::size_t phase = kNoPortraitField, copy = kNoPortraitField;
    std::uint32_t sampling_phase{};
    std::array<float,6> x{};
    std::array<std::uint32_t,4> copy_rect{};
};
using PortraitTarget = SceneSurfaceBinding;
PortraitTarget portrait_target(const Gen *g) {
    if(!g || !g->depth_owner)return {};
    return {g->color_resource,g->depth_owner->resource,g->surface_layout.color_format,
        g->surface_layout.depth_format,g->logical_w,g->logical_h};
}
PortraitTarget portrait_target() {return portrait_target(SC.gen.get());}
struct PortraitGroup {
    at1::hud_source::Vertex source{};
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
    Gen *attachment{};
    std::size_t end=no_party_field;
    unsigned width{}, height{};
    unsigned count{};
    bool retained{};
    std::array<PartyPiece, kScenePartyParts> parts{};
    void discard() { count=0; retained=false; attachment=nullptr; end=no_party_field; }
};
struct PartyRecordings {
    // Current color/depth, up to two handoff banks, and one completed batch.
    std::array<PartyRecording,4> groups;
    std::uint64_t epoch{}, newest{};
    bool closed{};
    void discard() { for (auto &g:groups) g.discard(); }
    void discard_unfinished_picture(bool include_retained=false) {
        for (auto &g:groups) if(!g.attachment && (include_retained || !g.retained)) g.discard();
    }
} scene_party;

void scene_party_record(const ScenePartyPart &part, const PartyPiece *piece) {
    auto &owner = scene_party;
    const auto &t = part.ticket;
    if (!t.invocation || !t.frame || !t.epoch || t.epoch < owner.epoch) return;
    if (t.epoch > owner.epoch) { owner.discard(); owner.epoch=t.epoch; owner.newest=0; }
    const bool current = !owner.closed && piece && SC.on && SC.valid && SC.gen && SC.widescreen &&
        SC.x_scale<::at1::camera::classic_x_scale &&
        SC.logical_w==party_coords::width && SC.logical_h==party_coords::height;
    for(auto &g:owner.groups) if(g.count && g.ticket.invocation==t.invocation) {
        if (!current || g.retained || g.attachment || t!=g.ticket || g.gen!=SC.gen->id ||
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
            g.target == portrait_target(s->gen.get())) return true;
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
        SC.x_scale<::at1::camera::classic_x_scale &&
        hud_source::portrait_family(source.family) && hud_source::valid(source) &&
        id.portrait_count && id.portrait_count < total && id.ordinal < total;
    for (auto &g : p.groups) {
        if (!g.count || g.source.portrait.invocation != id.invocation) continue;
        if (!valid || g.seal != kNoPortraitField || g.retained || g.recording != p.recording || g.gen != SC.gen->id ||
            g.target != portrait_target() || !hud_source::same_owner(g.source, source) ||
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

// The source-ownership and display locks are held by both callers.
bool scene_portrait_commit(const PortraitGroup &g) {
    using namespace at1;
    const auto &source = g.source;
    if (!g.count || g.count != source.reserved / 2 || g.recording != scene_portraits.recording ||
        !hud_source::enabled.load(std::memory_order_relaxed) || source.epoch != hud_source::epoch.load(std::memory_order_relaxed) ||
        !window_ui::same_display(source.display,window_ui::current_display) || !SC.on) return false;
    // An exact queued copy owns its original wide Gen and projection;
    // SC may already describe the next source at a different extent.
    if (g.seal == kNoPortraitField) {
        if (!SC.widescreen || SC.logical_w != 640) return false;
        if (g.retained ? !scene_portrait_retained(g) :
            (!SC.valid || !SC.gen || SC.gen->id != g.gen || portrait_target() != g.target)) return false;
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
            h.run == draw.run_first && draw.run_count == 1 && h.vertex >= run.first_vertex &&
            h.vertex + h.x.size() <= std::size_t(run.first_vertex) + run.vertices;
        if (g.seal != kNoPortraitField)
            valid &= g.seal > h.draw && g.seal < LV.ops.size() && owns(LV.ops[g.seal], LOp::SceneSeal);
        if (h.phase != kNoPortraitField) {
            valid &= h.phase < LV.setups.size() && LV.setups[h.phase] == 1u;
            for (unsigned k = 0; k < h.x.size(); ++k)
                valid &= std::size_t(LV.vertices[h.vertex+k].si&0x3fffffffu)*kHwSetup + 47 == h.phase;
        }
        if (h.copy != kNoPortraitField) {
            if (h.copy < last_draw || h.copy + 1 != h.draw) { valid=false; break; }
            const auto &copy=LV.ops[h.copy];
            const bool ordered_destination=!draw.src && copy.after==draw.after &&
                (draw.destination_snapshot || run.look.gs_source_over) &&
                (copy.copy_color || copy.copy_exact_depth);
            valid &= owns(copy,LOp::Copy) && (draw.src==draw.g || ordered_destination);
        }
        last_vertex = h.vertex + h.x.size();
        last_draw = h.draw;
    }
    if (!valid) return false;
    const auto side=source.family==hud_source::Family::portrait_left ? 1u : 2u;
    auto &generation=*LV.ops[g.pieces[0].draw].g;
    generation.portrait_paint[side-1]={{source.portrait.invocation,source.frame,source.epoch,side},source.display};
    for (unsigned i = 0; i < g.count; ++i) {
        const auto &h = g.pieces[i];
        if (h.copy != kNoPortraitField && !h.copy_rect[2]) {
            LV.ops[h.copy].kind=LOp::Absorbed;
            LV.ops[h.draw].kind=LOp::Absorbed;
            continue;
        }
        for (unsigned k = 0; k < h.x.size(); ++k) LV.vertices[h.vertex+k].x = h.x[k];
        if (h.phase != kNoPortraitField) LV.setups[h.phase]=h.sampling_phase;
        if (h.copy != kNoPortraitField) std::copy(h.copy_rect.begin(), h.copy_rect.end(), LV.ops[h.copy].rect);
    }
    return true;
}

void scene_portrait_close(bool prepare) {
    using namespace at1;
    auto &p=scene_portraits;
    if (p.closed)return;
    p.closed=true;
    if (prepare && std::any_of(p.groups.begin(),p.groups.end(),[](const auto &g){return g.count;})) {
        std::scoped_lock lock(hud_source::mutex,window_ui::display_mutex);
        for (const auto &g:p.groups) scene_portrait_commit(g);
    }
    scene_portrait_discard(PortraitDiscard::All);
}

// Both authenticated story loops emit the portrait before its dialogue.
// Commit the earlier exact group, or accept its commit on this same color
// generation if an unrelated upload already prepared it.
bool scene_portrait_for_dialogue(at1::dialogue_scene::PortraitLink link,std::size_t before) {
    using namespace at1;
    if (!link || !SC.gen)return false;
    std::scoped_lock lock(hud_source::mutex,window_ui::display_mutex);
    if (!hud_source::enabled.load(std::memory_order_relaxed) ||
        hud_source::epoch.load(std::memory_order_relaxed)!=link.epoch)return false;
    const auto &paint=SC.gen->portrait_paint[link.side-1];
    if (paint.link==link && window_ui::same_display(paint.display,window_ui::current_display))return true;
    const auto family=link.side==1 ? hud_source::Family::portrait_left : hud_source::Family::portrait_right;
    if (scene_portraits.closed)return false;
    for (auto &g:scene_portraits.groups) {
        if (g.count && g.gen==SC.gen->id && g.source.family==family && g.source.frame==link.source &&
            g.source.epoch==link.epoch && g.source.portrait.invocation==link.invocation &&
            g.pieces[g.count-1].draw<before && scene_portrait_commit(g)) {
            g.count=0;
            return true;
        }
    }
    return false;
}

LOp &push_op(LOp::Kind kind, Gen *g) {
    LV.ops.emplace_back();
    LOp &o = LV.ops.back();
    o.kind = kind;
    o.after = LV.at;
    o.g = g;
    if (LV.motion_capture) o.motion_epoch = LV.motion_epoch;
    if (g) o.surface_layout = g->surface_layout;
    return o;
}

void reset_motion_proof() noexcept {
    LV.sealed_motion.reset();
    LV.previous_native_motion.reset();
    LV.previous_motion_color.reset();
    LV.motion_held_source=0;
    // Keep leased slots across cuts; a new epoch cannot allocate over the budget.
    LV.motion_picture=0;
    if (LV.motion_epoch!=UINT64_MAX) ++LV.motion_epoch;
    if (SC.gen) SC.gen->motion.reset();
    for (auto *bank:retained_scenes()) if (bank->gen) bank->gen->motion.reset();
    for (auto &old:LV.retired) old->motion.reset();
}

// Advance the actual shared physical Z plane. A later draw or seal cannot
// inherit proof for a different color target whose depth was overwritten.
bool motion_write(const LOp &op,bool depth) noexcept {
    auto &g=*op.g;
    if (!LV.motion_capture || op.motion_epoch!=LV.motion_epoch || !g.depth_owner) {
        if (g.motion) g.motion_refusal=!g.depth_owner ? "unowned-motion-depth" : "motion-epoch-changed";
        g.motion.reset();
        return false;
    }
    auto &owner=*g.depth_owner;
    auto &revision=owner.motion_revision;
    if (g.motion && (g.motion->epoch!=op.motion_epoch || g.motion->depth_revision!=revision)) {
        g.motion_refusal=g.motion->epoch!=op.motion_epoch ? "motion-epoch-changed" : "shared-depth-intervening-write";
        g.motion.reset();
    }
    if (depth && revision<UINT64_MAX) ++revision;
    if (revision==UINT64_MAX) {
        g.motion_refusal="motion-depth-revision-exhausted";
        g.motion.reset();
        return false;
    }
    if (g.motion) g.motion->depth_revision=revision;
    return true;
}

bool motion_has_parts(const Gen::MotionHistory &h) noexcept {
    return !h.parts.empty() || (h.native && h.native->has_parts());
}

void motion_begin(Gen &g,const ::at1::effect_author::ClipTransform &clip,
        const ::at1::effect_author::Clear &clear,std::uint64_t layout) {
    g.motion=Gen::MotionHistory{};
    auto &h=*g.motion;
    h.epoch=LV.motion_epoch;
    h.layout=layout;
    h.depth_revision=g.depth_owner->motion_revision;
    h.group.surfaces.push_back({clip});
    h.group.passes.emplace_back(clear);
}

void motion_begin_native(Gen &g,const LOp &draw) {
    if (g.motion && g.motion->native && g.motion->native->has_parts())
        g.motion_reseeded+=static_cast<unsigned>((g.motion->native->world_nodes.size()+g.motion->native->authored_nodes.size()));
    const auto rgba=draw.motion_clear.value_or(std::array<std::uint8_t,4>{});
    motion_begin(g,{0,0,static_cast<std::uint16_t>(g.logical_w),static_cast<std::uint16_t>(g.logical_h)},
        ::at1::effect_author::Clear{0,rgba,true},draw.picture_layout);
    auto &native=g.motion->native=std::make_unique<OrderedSceneFrame>();
    native->device=LV.ctx.device;
    native->width=g.w; native->height=g.h;
    native->logical_w=g.logical_w; native->logical_h=g.logical_h;
    native->scale=g.scale; native->projection=g.x_scale;
    native->clear=rgba;
    g.motion_refusal=g.motion_reseeded ? "prefix-overwrote-marked-draws" : "no-trackable-draw";
}

void copy_seed_plane(At1HalEncoder enc,At1HalTexture src,At1HalTexture dst,At1HalExtent3D extent,
                     At1HalTextureAspect aspect=At1HalTextureAspect_All) {
    auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=src;to.texture=dst;from.aspect=to.aspect=aspect;
    at1HalEncoderCopyTextureToTexture(enc,&from,&to,&extent);
}

bool motion_snapshot_seed(At1HalEncoder enc,Gen &g) {
    auto &replay=*g.motion->native;
    const auto &z=*g.depth_owner;
    const auto known=z.integer_pending() ? std::optional<SeedDepthValue>{} :
        z.seed_depth_prefix.at({g.motion->epoch,g.motion->layout},z.motion_revision);
    const bool derive=z.integer_pending() && z.integer_derivable_;
    const OrderedSceneFrame::Seed::PlanePlan plan{known,derive};
    constexpr std::uint64_t seed_limit=96ull<<20,pool_limit=224ull<<20;
    const auto pixels=std::uint64_t(replay.width)*replay.height;
    if (!pixels || pixels>seed_limit/plan.pixel_bytes()) return false;
    const auto bytes=pixels*plan.pixel_bytes();

    auto &pool=LV.motion_seeds;
    if (pool.device!=replay.device) { pool={}; pool.device=replay.device; }
    SceneWork::MotionSeeds::Slot *slot=nullptr,*empty=nullptr,*retirable=nullptr;
    std::uint64_t live_bytes=0;
    for (auto &candidate:pool.slots) {
        live_bytes+=candidate.bytes();
        if (!candidate.storage && !empty) empty=&candidate;
        if (!candidate.reusable()) continue;
        if (candidate.width==replay.width && candidate.height==replay.height) {
            if (!slot) slot=&candidate;
        } else if (!retirable) retirable=&candidate;
    }
    if (!slot) slot=empty ? empty : retirable;
    if (!slot) return false;
    const auto fits=[&] { return live_bytes-slot->bytes()+bytes<=pool_limit; };
    for (auto &candidate:pool.slots) {
        if (fits()) break;
        if (&candidate==slot || !candidate.reusable()) continue;
        live_bytes-=candidate.bytes();
        candidate={};
    }
    if (!fits()) return false;
    if (slot==retirable) *slot={};
    auto seed=slot->storage ? slot->storage : std::make_shared<OrderedSceneFrame::Seed>();
    const At1HalExtent3D extent{replay.width,replay.height,1};
    if (!seed->prepare(replay.device,extent,plan)) return false;
    *slot={seed,false,replay.width,replay.height};
    copy_seed_plane(enc,g.color,seed->color,extent);
    // A native <=24-bit scene needs only its canonical D32 seed. Keep raw
    // history only when it carries high bits that cannot be derived from D32.
    if(seed->exact) copy_seed_plane(enc,z.integer,seed->exact,extent);
    if(seed->depth) copy_seed_plane(enc,g.depth,seed->depth,extent,At1HalTextureAspect_DepthOnly);
    seed->exact_float_view=z.exact_float_view || (known && known->float_known);
    seed->z16_range=z.z16_range || bool(known);
    seed->z24_range=z.z24_range || bool(known);
    seed->integer_pending=z.integer_pending();
    seed->integer_derivable=derive;
    replay.seed=std::move(seed);
    return true;
}

// This is an optimization of a source-owned prefix, not a fall back to
// blending endpoints. Only a complete native overwrite can authorize a
// plane, and a written mover permanently consumes that authorization until
// the particular plane is overwritten again. Z authority follows shared Z.
void motion_mark_written(const LOp &op) noexcept {
    if (!op.motion_owner_written || op.motion_epoch!=LV.motion_epoch) return;
    auto &g=*op.g;
    if (op.surface_layout.color) {
        g.motion_clean_color={};
        g.motion_alpha_from_mover |= op.surface_layout.color_format!=1;
    }
    if (op.surface_layout.depth && g.depth_owner) g.depth_owner->motion_clean_z={};
}

template<class BeforeCopy=decltype([] {})>
void motion_prefix_before_draw(At1HalEncoder enc,const LOp &op,bool spare,BeforeCopy before_copy={}) noexcept try {
    auto &g=*op.g;
    const MotionPrefixStamp prefix{op.motion_epoch,op.picture_layout};
    const bool clean_color=g.motion_clean_color==prefix;
    const bool clean_z=g.depth_owner && g.depth_owner->motion_clean_z==prefix;
    auto &audit=g.motion_prefix_audit;
    const bool trace=LV.motion_audit && !audit.frontier;
    const auto note=[&](const char *why) { if (trace) audit.frontier=why; };
    if (trace) {
        audit.previous_refusal=g.motion_refusal;
        audit.command=op.after;
        const auto &l=op.surface_layout;
        audit.color_resource=l.color_resource;audit.depth_resource=l.depth_resource;
        audit.color_format=l.color_format;audit.depth_format=l.depth_format;
        audit.flags=unsigned(clean_color)|(unsigned(clean_z)<<1)|(unsigned(g.motion_alpha_from_mover)<<2)|
            (unsigned(bool(g.motion))<<3)|(unsigned(spare)<<4);
    }
    if (!LV.motion_capture || op.motion_epoch!=LV.motion_epoch || !g.depth_owner ||
        op.clear || op.clear_color || op.clear_depth || op.motion_seed || op.motion_clear) return note("unowned-or-clear-draw");
    if (g.motion && g.motion->native && g.motion->epoch==op.motion_epoch &&
        g.motion->depth_revision==g.depth_owner->motion_revision && g.motion->layout==op.picture_layout) return note("existing-tape");
    // An unsupported suffix must stay a refusal; never hide it or an
    // already-drawn mover in a newly seeded raster prefix.
    if (!clean_color || !clean_z) {
        const char *reason=!clean_color ? "missing-clean-color-prefix" : "missing-clean-depth-prefix";
        if (g.motion_refusal==std::string_view("no-trackable-draw") ||
            g.motion_refusal==std::string_view("no-complete-clear")) g.motion_refusal=reason;
        return note(reason);
    }
    if (!spare || !op.picture_layout || !g.color || !g.depth || !g.depth_owner->integer ||
        g.depth_owner->motion_revision==UINT64_MAX) {
        g.motion_refusal="ordered-prefix-unavailable";
        return note(g.motion_refusal);
    }
    motion_begin_native(g,op);
    before_copy();
    if (!motion_snapshot_seed(enc,g)) { g.motion.reset(); g.motion_refusal="ordered-prefix-resource-budget"; }
    note(g.motion ? "copied-before-first-owner" : g.motion_refusal);
} catch (const std::bad_alloc &) {
    op.g->motion.reset();
    op.g->motion_refusal="ordered-prefix-allocation";
    if (LV.motion_audit && !op.g->motion_prefix_audit.frontier)
        op.g->motion_prefix_audit.frontier=op.g->motion_refusal;
}

bool motion_draw_identity(const auto &draw) noexcept {
    return draw.motion_part && draw.motion_lifetime;
}

bool maybe_motion_draw(const Gen &gen,const LOp &seal) noexcept {
    if (!seal.picture || !seal.picture_layout || !seal.motion_epoch) return false;
    if (gen.motion && gen.motion->epoch==seal.motion_epoch && motion_has_parts(*gen.motion)) return true;
    // A generation can outlive its tape. Recheck the exact owner and payload
    // at the saved ordinal, so a reused slot cannot carry a stale maybe bit.
    const auto at=gen.last_motion_op;
    if (at<=LV.cursor || at>LV.ops.size()) return false;
    const auto &op=LV.ops[at-1];
    if (op.g!=&gen || op.motion_epoch!=seal.motion_epoch) return false;
    return (op.kind==LOp::Draw || op.kind==LOp::Authored || op.kind==LOp::World) && op.motion_marked;
}

void seal_motion(At1HalEncoder encoder,const LOp &op) noexcept try {
    namespace scene=::at1::wgpu_scene;
    LV.sealed_motion.reset();
    const auto previous_native=std::exchange(LV.previous_native_motion,{}).lock();
    const auto previous_color=std::exchange(LV.previous_motion_color,{}).lock();
    const auto held=std::exchange(LV.motion_held_source,0);
    const auto previous=std::exchange(LV.motion_picture,0);
    if (!LV.motion_capture || !op.g) return;
    auto &g=*op.g;
    // Selection is one-shot even on refusal. A source token that shows the
    // same bank again must not acquire an earlier frame's recipe.
    auto history=std::exchange(g.motion,std::nullopt);
    const auto reseeded=std::exchange(g.motion_reseeded,0u);
    const auto no_history=std::exchange(g.motion_no_history,0u);
    const auto prefix=std::exchange(g.motion_prefix_audit,{});
    const auto audit=[&](const char *result) {
        if (op.picture && LV.motion_audit==op.picture) {
            std::fprintf(stderr,"[motion-seal] frame=%llu result=%s world_nodes=%zu effects=%zu actions=%zu overwritten=%u seed=%u skipped_without_tape=%u\n",
                static_cast<unsigned long long>(op.picture),result,
                history && history->native ? history->native->world_nodes.size() : 0,
                history && history->native ? history->native->authored_nodes.size() : 0,
                history && history->native ? history->native->actions.size() : 0,reseeded,
                unsigned(history && history->native && bool(history->native->seed)),no_history);
            if (prefix.frontier || prefix.full_solid || prefix.host_import || prefix.other_import)
                std::fprintf(stderr,"[motion-prefix] frame=%llu first=%u color=%llu/%x depth=%llu/%x clean_color=%u clean_z=%u prior_alpha_from_mover=%u prior_tape=%u spare=%u reset_color=%u reset_z=%u import_h2l=%u import_other=%u full_solid=%u solid_alpha=%02x solid_flags=%x solid_modes=%x frontier=%s prior=%s seal=%s\n",
                    static_cast<unsigned long long>(op.picture),prefix.command,static_cast<unsigned long long>(prefix.color_resource),prefix.color_format,
                    static_cast<unsigned long long>(prefix.depth_resource),prefix.depth_format,
                    prefix.flags&1u,(prefix.flags>>1)&1u,(prefix.flags>>2)&1u,(prefix.flags>>3)&1u,(prefix.flags>>4)&1u,
                    prefix.color_reset,prefix.depth_reset,prefix.host_import,prefix.other_import,prefix.full_solid,
                    prefix.solid_alpha,prefix.solid_flags,prefix.solid_modes,prefix.frontier ? prefix.frontier : "no-marked-draw",
                    prefix.previous_refusal ? prefix.previous_refusal : "none",result);
        }
    };
    const auto color=g.sealed_color.lock();
    const bool same_chart=op.motion_epoch==LV.motion_epoch && op.picture_layout==LV.motion_layout;
    if (previous_native && previous_color && previous_color==color && same_chart &&
        !history && previous && op.picture>previous &&
        op.picture-previous<=::at1::scene_motion::max_held_sources &&
        op.picture-(held ? held : previous)==1) {
        // The current texture is the very same immutable color lease. The
        // source tick can have its own window layers, but has no new 3D pose.
        LV.previous_native_motion=previous_native;
        LV.previous_motion_color=color;
        LV.motion_picture=previous;
        LV.motion_held_source=op.picture;
        audit("held-world");
        return;
    }
    if (!op.picture || !op.picture_layout || !g.depth_owner || !g.depth || !history || !motion_has_parts(*history) ||
        op.motion_epoch!=LV.motion_epoch || history->epoch!=LV.motion_epoch || history->layout!=op.picture_layout) {
        audit(!op.motion_epoch ? "depth-or-non-gameplay" :
            !history ? g.motion_refusal : !g.depth_owner ? "unowned-motion-depth" :
            history->epoch!=LV.motion_epoch || op.motion_epoch!=LV.motion_epoch || history->layout!=op.picture_layout ? "stale-motion-layout" :
            g.motion_refusal);
        return;
    }
    if (!color) { audit("unowned-motion-color"); return; }
    // A foreign write may replace canonical depth before this bank is
    // selected. The tape owns its starting Z and every write of its own.
    // motion_write already rejects reuse after a foreign depth dependency.
    const auto target=scene::HeldSceneTarget::retain_source(
        {op.picture_layout,std::uint32_t(g.w),std::uint32_t(g.h)},g.id,g.color,0xffffffu,g.x_scale);
    if (!target) { audit("target-retention"); return; }
    struct Owner {
        std::shared_ptr<const void> color;
        scene::HeldSceneTarget::Lease target;
    };
    auto owned=std::make_shared<const Owner>(Owner{color,target});
    const bool continuous=previous && op.picture>previous && same_chart &&
        (held ? op.picture-previous<=::at1::scene_motion::max_held_sources+1 && held==op.picture-1 &&
                bool(previous_native) && bool(history->native)
              : op.picture-previous==1);
    if (!continuous) {
        if (LV.motion_continuity==UINT64_MAX) return;
        ++LV.motion_continuity;
    }

    LV.motion_picture=op.picture;
    LV.motion_layout=op.picture_layout;
    if (history->native) {
        history->native->continuity=LV.motion_continuity;
        history->native->picture=op.picture;
        history->native->trace=LV.motion_audit==op.picture;
        // The canonical source is already recorded. Upload the previous
        // tape's geometry only when this seal proves a moving successor.
        if (continuous && previous_native && history->native->has_parts()) {
            const auto deadline=host_presentation::source_edge.motion_deadline(op.picture);
            // Geometry uploads for A/B are optional work. At an already
            // missed source edge only seal B; B/C can still prepare later.
            // The bench and offscreen source owners may have no host clock.
            if (deadline==host_presentation::Clock::time_point{} || host_presentation::Clock::now()<deadline)
                previous_native->prepare_pair(*history->native,encoder);
        }
    }
    audit("complete");
    std::shared_ptr<const OrderedSceneFrame> replay;
    if (history->native && history->native->has_parts()) {
        replay=std::move(history->native);
        LV.previous_native_motion=replay;
        LV.previous_motion_color=color;
    }
    LV.sealed_motion.emplace(SceneMotionFrame{op.picture,op.picture_layout,LV.motion_continuity,
        scene::HeldSceneTarget::Lease(std::move(owned),target.get()),std::move(history->group),std::move(history->parts),
        std::move(replay),continuous ? held : 0});
} catch (const std::bad_alloc &) {}

void record_motion_authored(const LOp &op,const SceneWork::AuthoredWork &work) noexcept try {
    namespace author=::at1::effect_author;
    if (!motion_write(op,op.surface_layout.depth)) return;
    auto &g=*op.g;
    const auto fail=[&](const char *reason="unretained-authored-recipe") {
        if (g.motion) g.motion_refusal=reason;
        g.motion.reset();
    };
    const auto &in=work.motion;
    motion_mark_written(op);
    if (!in || !work.motion_layout || in->surfaces.empty() || in->passes.empty()) return fail("unretained-authored-writer");
    const auto &clip=in->surfaces.front().clip;
    if (clip.width!=g.logical_w || clip.height!=g.logical_h) return fail();
    const auto *clear=std::get_if<author::Clear>(&in->passes.front());
    if (g.motion && g.motion->native && g.motion->layout==work.motion_layout) {
        auto &native=*g.motion->native;
        if (native.actions.size()>=2048) return fail();
        const auto only_authored=!native.seed && std::ranges::all_of(native.actions,[](const auto &op) {
            return std::holds_alternative<OrderedSceneFrame::Authored>(op);
        });
        native.actions.emplace_back(OrderedSceneFrame::Authored{in,work.resident});
        if(work.resident && work.resident->source_owner() && work.resident->source_lifetime()) {
            native.authored_nodes[{work.resident->source_lifetime(),work.resident->source_owner()}]=work.resident;
            g.motion->parts.clear();
            return;
        }
        if (!only_authored || clear || !std::ranges::all_of(in->passes,[](const auto &p) {
                if (const auto *m=std::get_if<author::MeshDraw>(&p)) return motion_draw_identity(*m);
                if (const auto *q=std::get_if<author::ImageQuad>(&p)) return motion_draw_identity(*q);
                return false;
            }) || g.motion->parts.size()+1!=native.actions.size()) {
            g.motion->parts.clear();
            return;
        }
    }
    if (in->surfaces.size()!=1) return fail();
    if (clear) {
        if (clear->target || !op.surface_layout.depth) return fail();
        motion_begin(g,clip,*clear,work.motion_layout);
    }
    if (!g.motion || g.motion->layout!=work.motion_layout) return fail();
    auto &h=*g.motion;
    // A group-local ordinal may be reused by another native producer. Keep
    // the actual immutable image/sampling identity and remap each local draw.
    const auto image_index=[&](std::uint16_t ordinal) -> std::optional<std::uint16_t> {
        const auto i=std::ranges::find(in->images,ordinal,&author::Image::ordinal);
        if (i==in->images.end() || !i->generation || !std::visit([](auto &p) {return bool(p);},i->pixels)) return {};
        if (std::ranges::find(std::span(in->images).subspan(i-in->images.begin()+1),ordinal,&author::Image::ordinal)!=
            std::span(in->images).end()) return {};
        for (const auto &a:h.group.images)
            if (a.generation==i->generation && a.pixels==i->pixels && a.linear==i->linear && a.sampling==i->sampling)
                return a.ordinal;
        if (h.group.images.size()==64) return {};
        const auto bytes=std::visit([](const auto &image) -> std::uint64_t {
            return std::uint64_t(image->width)*image->height*4;
        },i->pixels);
        constexpr std::size_t bytes_limit=8u<<20;
        if (bytes>bytes_limit-h.bytes) return {};
        h.bytes+=bytes;
        auto image=*i;
        image.ordinal=static_cast<std::uint16_t>(h.group.images.size());
        h.group.images.push_back(std::move(image));
        return h.group.images.back().ordinal;
    };
    const auto &out_clip=h.group.surfaces.front().clip;
    for (const auto &pass:std::span(in->passes).subspan(clear ? 1 : 0)) {
        if (h.parts.size()==127) return fail();
        const auto append=[&](auto draw) {
            using Draw=decltype(draw);
            if (draw.target || !motion_draw_identity(draw) || draw.material.uses_surface_coverage() ||
                std::ranges::any_of(h.parts,[&](const auto &p) {
                    return p.part==draw.motion_part && p.lifetime==draw.motion_lifetime;
                })) return false;
            const auto image=image_index(draw.image);
            if (!image) return false;
            draw.image=*image;
            if constexpr(std::is_same_v<Draw,author::ImageQuad>) {
                // Transform only the local origin. Projected X, UVs, depth,
                // material and inclusive target scissors are unchanged.
                for (auto &v:draw.vertices) {
                    const auto x=std::int64_t(v.x16)-clip.x16+out_clip.x16;
                    const auto y=std::int64_t(v.y16)-clip.y16+out_clip.y16;
                    if (x<INT32_MIN || x>INT32_MAX || y<INT32_MIN || y>INT32_MAX) return false;
                    v.x16=static_cast<std::int32_t>(x);
                    v.y16=static_cast<std::int32_t>(y);
                }
            } else {
                constexpr std::size_t bytes_limit=8u<<20;
                if (!draw.geometry || draw.geometry->vertices.size()>(bytes_limit-h.bytes)/sizeof(author::MeshVertex)) return false;
                h.bytes+=draw.geometry->vertices.size()*sizeof(author::MeshVertex);
                if (draw.geometry->indices.size()>(bytes_limit-h.bytes)/sizeof(std::uint32_t)) return false;
                h.bytes+=draw.geometry->indices.size()*sizeof(std::uint32_t);
            }
            h.parts.push_back({draw.motion_part,draw.motion_lifetime});
            h.group.passes.emplace_back(std::move(draw));
            return true;
        };
        if (const auto *draw=std::get_if<author::MeshDraw>(&pass)) {
            if (!append(*draw)) return fail();
        } else if (const auto *draw=std::get_if<author::ImageQuad>(&pass)) {
            if (!append(*draw)) return fail();
        } else return fail();
    }
} catch (const std::bad_alloc &) { op.g->motion.reset(); }

void make_depth(Gen &g,bool working_float=true,std::uint64_t trace_source=0) {
    if (g.depth_owner) return;
    auto owner = std::make_shared<SceneDepth>();
    At1HalTextureDescriptor td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<unsigned>(g.w),static_cast<unsigned>(g.h),1};
    td.mipLevelCount = td.sampleCount = 1;
    td.format = At1HalTextureFormat_Depth32Float;
    // Retained native seeds can restore this canonical D32 plane directly.
    td.usage = At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_TextureBinding |
        At1HalTextureUsage_CopySrc | At1HalTextureUsage_CopyDst;
    if (working_float) {
        const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-float-depth" : nullptr,
                                           "window",trace_source,g.w,g.h,std::chrono::microseconds(250));
        owner->texture = memlog::new_texture(g_gpu.ctx->device,&td);
        if (owner->texture) owner->view = at1HalTextureCreateView(owner->texture,nullptr);
    }
    g.depth = owner->texture;
    g.depth_view = owner->view;
    g.depth_owner = std::move(owner);
    td.format = At1HalTextureFormat_R32Uint;
    td.usage = At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_TextureBinding |
        At1HalTextureUsage_StorageBinding | At1HalTextureUsage_CopySrc | At1HalTextureUsage_CopyDst;
    auto &exact = *g.depth_owner;
    {
        const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-integer-depth" : nullptr,
                                           "window",trace_source,g.w,g.h,std::chrono::microseconds(250));
        exact.integer = memlog::new_texture(g_gpu.ctx->device,&td);
        if (exact.integer) exact.integer_view = at1HalTextureCreateView(exact.integer,nullptr);
    }
    td.usage = At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopyDst;
    if (!working_float) td.usage |= At1HalTextureUsage_RenderAttachment;
    const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-depth-snapshot" : nullptr,
                                       "window",trace_source,g.w,g.h,std::chrono::microseconds(250));
    exact.snapshot = memlog::new_texture(g_gpu.ctx->device,&td);
    if (exact.snapshot) exact.snapshot_view = at1HalTextureCreateView(exact.snapshot,nullptr);
}

std::unique_ptr<Gen> make_gen(int w, int h, std::uint32_t logical_w = 0, std::uint32_t logical_h = 0,
                              bool depth = true, bool optional_color = false,std::uint64_t trace_source=0) {
    const hitch_history::Scope generation(trace_source ? "display-bank-make-gen" : nullptr,"window",trace_source,
                                         w,h,std::chrono::microseconds(250));
    Context &c = *g_gpu.ctx;
    auto g = std::make_unique<Gen>();
    static std::uint64_t ids = 0;
    g->w = w, g->h = h, g->id = ++ids;
    g->logical_w = logical_w; g->logical_h = logical_h; g->scale = c.scale;
    g->raster_view={static_cast<float>(logical_w ? logical_w : w), static_cast<float>(logical_h ? logical_h : h),
                    logical_w ? static_cast<float>(h) : 0.0f, logical_w ? static_cast<float>(c.scale * c.scale) : 0.0f};
    // The pool contains only generations whose commands were encoded and
    // handed off. Even then, a detached plane may still supply source imports
    // or texture aliases through the bridge (including after a readback).
    // Transfer only unleased backing storage; all picture IDs, cached groups,
    // attachment layout and author history belong to the old generation.
    for (auto &entry : LV.recycled) {
        if (!entry || !entry->sealed_color.expired() || entry->w != w || entry->h != h ||
            entry->logical_w != logical_w || entry->logical_h != logical_h || entry->scale != c.scale) continue;
        auto spare = std::move(entry);
        g->color = std::exchange(spare->color, nullptr);
        g->color_view = std::exchange(spare->color_view, nullptr);
        if (depth && spare->depth_owner && spare->depth_owner.use_count() == 1) {
            g->depth_owner = std::move(spare->depth_owner);
            g->depth = g->depth_owner->texture;
            g->depth_view = g->depth_owner->view;
        }
        break;
    }
    if(trace_source) {
        const unsigned recycled=unsigned(bool(g->color)) | (unsigned(bool(g->depth_owner))<<1);
        hitch_history::mark("display-bank-recycle-mask","window",trace_source,g->id,recycled);
    }
    At1HalTextureDescriptor td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.format = At1HalTextureFormat_RGBA8Unorm;
    td.usage = At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_StorageBinding | At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopySrc;
    if (logical_w) td.usage |= At1HalTextureUsage_CopyDst;
    const auto create = [&] {
        if (!g->color) {
            const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-color" : nullptr,
                                               "window",trace_source,w,h,std::chrono::microseconds(250));
            g->color = memlog::new_texture(c.device, &td);
            if (g->color) g->color_view = at1HalTextureCreateView(g->color, nullptr);
        }
        if (!g->color_view) return false;
        if (depth && !g->depth_owner) make_depth(*g,true,trace_source);
        if (depth && (!g->depth || !g->depth_view)) return false;
        return true;
    };
    if (optional_color) {
        const bool ready = create();
        if (!ready) return {};
    } else if (!create()) return {};
    return g;
}

// A leased present owns color. Recorded operations retain the old Gen and
// its exact views, while the new generation shares the working depth plane.
Gen *writable_scene(Gen *old, SceneForkReason reason,std::uint64_t trace_source=0) try {
    if (!old || old->sealed_color.expired()) return old;
    const hitch_history::Scope fork_trace(trace_source ? "display-bank-fork-sealed-color" : nullptr,"window",
                                         trace_source,old->color_resource,old->id,std::chrono::microseconds(250));
    std::unique_ptr<Gen> *owner = SC.gen.get() == old ? &SC.gen : nullptr;
    if (!owner) for (auto *bank : retained_scenes())
        if (bank->gen.get() == old) { owner = &bank->gen; break; }
    if (!owner) return nullptr;
    LV.retired.reserve(LV.retired.size()+1);
    LV.ops.reserve(LV.ops.size()+1);
    auto next = make_gen(old->w,old->h,old->logical_w,old->logical_h,false,true,trace_source);
    if (!next || !next->color || !next->color_view) return nullptr;
    // Source presentation never samples depth. Sharing this still-working
    // plane preserves partial writes without another full-frame transfer.
    next->depth = old->depth;
    next->depth_view = old->depth_view;
    next->depth_owner = old->depth_owner;
    next->widescreen = old->widescreen;
    next->x_scale = old->x_scale;
    next->surface_layout = old->surface_layout;
    next->color_resource = old->color_resource;
    auto *result = next.get();
    next->encounter_field=old->encounter_field;
    next->pointer_roster=old->pointer_roster;
    next->pointer_write_frame=old->pointer_write_frame;
    if (old->pointer_geometry) try {
        auto geometry=std::make_shared<desktop_input::PresentedGeometry>(*old->pointer_geometry);
        geometry->image=next->id;
        next->pointer_geometry=std::move(geometry);
    } catch (const std::bad_alloc &) {} // optional input cannot refuse a canonical draw
    auto &fork=push_op(LOp::SceneFork,result);
    fork.src=old;
    fork.fork_reason=reason;
    LV.retired.push_back(std::move(*owner));
    *owner = std::move(next);
    return result;
} catch (const std::bad_alloc &) { return nullptr; }

bool create_shadow(SceneShadow &shadow,int width,int height,At1HalTextureUsage extra_usage=0) {
    At1HalTextureDescriptor td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.format = At1HalTextureFormat_RGBA8Unorm;
    td.usage = At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopyDst | extra_usage;
    shadow.texture = memlog::new_texture(g_gpu.ctx->device, &td);
    if (shadow.texture) shadow.view = at1HalTextureCreateView(shadow.texture, nullptr);
    return shadow.view != nullptr;
}

void release_idle_source_snapshots() {
    for (auto &slot:LV.free_sources) slot.storage.reset();
}

// Called only after the entire source tape has been handed off. HAL retains
// encoded views, and the next source is ordered behind that handoff. No
// published color, decoded texture or motion recipe owns the scratch pixels.
void recycle_source_snapshot(Gen *g) {
    if (!g || !g->source_snapshot_bytes) return;
    if (!g->obsolete_extent && g->source_snapshot_view && g_scene_shadow_bytes<=LV.cap_bytes) {
        for (auto &slot:LV.free_sources) if (!slot.storage.texture) {
            slot.w=g->w;slot.h=g->h;
            slot.storage.texture=std::exchange(g->source_snapshot,nullptr);
            slot.storage.view=std::exchange(g->source_snapshot_view,nullptr);
            slot.storage.bytes=std::exchange(g->source_snapshot_bytes,0);
            return;
        }
    }
    g->release_source_snapshot();
}

void retire_idle_shadows(SceneWork::ShadowExtent drawable) {
    for (auto it=LV.shadows.begin();it!=LV.shadows.end();) {
        if (it->first==drawable || it->second.recording==LV.shadow_recording) { ++it; continue; }
        if (LV.last_shadow==&it->second) LV.last_shadow=nullptr;
        it=LV.shadows.erase(it);
    }
}

// The source recorder queues each copy before its readers and drains the
// previous handoff before recording the next. Published colors and frozen
// source snapshots have separate storage. Use the exact extent for dither.
const SceneShadow *scene_shadow(const Gen &g,bool acquire=true,const char **failure=nullptr) try {
    const SceneWork::ShadowExtent extent{std::uint32_t(g.w),std::uint32_t(g.h)};
    auto *shadow=extent==LV.last_shadow_extent ? LV.last_shadow : nullptr;
    if (!shadow) {
        const auto existing=LV.shadows.find(extent);
        if (existing!=LV.shadows.end()) shadow=&existing->second;
        else if (!acquire) return nullptr;
        else {
            const auto bytes=std::uint64_t(g.w)*g.h*4;
            const auto over_budget=[&] {
                return g_scene_shadow_bytes>LV.cap_bytes || bytes>LV.cap_bytes-g_scene_shadow_bytes;
            };
            if (over_budget()) {
                release_idle_source_snapshots();
                retire_idle_shadows({scene_output.width,scene_output.height});
                if (over_budget()) {
                    if (failure) *failure="scene snapshot memory budget";
                    return nullptr;
                }
            }
            const auto slot=LV.shadows.try_emplace(extent).first;
            shadow=&slot->second;
            bool created;
            try { created=create_shadow(*shadow,g.w,g.h); }
            catch (...) { LV.shadows.erase(slot); throw; }
            if (!created) {
                LV.shadows.erase(slot);
                if (failure) *failure="scene snapshot allocation";
                return nullptr;
            }
            shadow->bytes=bytes;
            g_scene_shadow_bytes+=bytes;
        }
        LV.last_shadow_extent=extent;
        LV.last_shadow=shadow;
    }
    if (acquire) shadow->recording=LV.shadow_recording;
    return shadow;
} catch (const std::bad_alloc &) {
    if (failure) *failure="scene snapshot allocation";
    return nullptr;
}

void make_source_snapshot(Gen &g,bool canonical_budget=true) {
    if(g.source_snapshot) return;
    if (canonical_budget) for (auto &slot:LV.free_sources) {
        if (!slot.storage.texture || slot.w!=g.w || slot.h!=g.h) continue;
        g.source_snapshot=std::exchange(slot.storage.texture,nullptr);
        g.source_snapshot_view=std::exchange(slot.storage.view,nullptr);
        g.source_snapshot_bytes=std::exchange(slot.storage.bytes,0);
        return;
    }
    auto td=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size={static_cast<std::uint32_t>(g.w),static_cast<std::uint32_t>(g.h),1};
    td.mipLevelCount=td.sampleCount=1;td.format=At1HalTextureFormat_RGBA8Unorm;
    td.usage=At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst;
    g.source_snapshot=memlog::new_texture(g_gpu.ctx->device,&td);
    if(g.source_snapshot) g.source_snapshot_view=at1HalTextureCreateView(g.source_snapshot,nullptr);
    if(canonical_budget && g.source_snapshot) {
        const auto bytes=std::uint64_t(g.w)*g.h*4;
        g_scene_shadow_bytes+=bytes;g.source_snapshot_bytes+=bytes;
    }
}

Gen *native_replay_scratch(std::uint32_t width,std::uint32_t height) {
    auto &pool=LV.replay_scratch;
    const auto &ctx=LV.ctx;
    if (pool.device==ctx.device && pool.queue==ctx.queue && pool.width==width && pool.height==height)
        return pool.planes.get();
    // One exact-extent slot. The render owner submits or drops the previous
    // optional encoder before recording another, on this same queue. A
    // submitted command retains its resources and queue order precedes the
    // next overwrite. None of these planes is in an output/source lease.
    pool={ctx.device,ctx.queue,width,height,{},{}};
    constexpr std::uint64_t limit=96ull<<20;
    const auto pixels=std::uint64_t(width)*height;
    if (!pixels || pixels>limit/16) return nullptr;
    auto planes=std::make_unique<Gen>();
    planes->w=width; planes->h=height;
    // Initialize untouched pixels at the first partial replay snapshot copy
    // with a native attachment clear. This avoids a full-size zero upload.
    make_depth(*planes,false); // the float plane belongs to the exclusive output
    auto shadow=std::make_unique<SceneShadow>();
    if (!create_shadow(*shadow,width,height,At1HalTextureUsage_RenderAttachment)) return nullptr;
    make_source_snapshot(*planes,false);
    if (!planes->depth_owner->integer_view || !planes->depth_owner->snapshot_view ||
        !planes->source_snapshot_view) return nullptr;
    pool.shadow=std::move(shadow);
    pool.planes=std::move(planes);
    return pool.planes.get();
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

bool pipelines_ok(const Look &l, const PipelineSite &site) {
    return pipeline_for(l, false, false, &site) &&
        (l.pabe_pass != 1 || pipeline_for(pabe_unblended(l), false, false, &site)) &&
        (!l.two_pass || pipeline_for(l, true, false, &site)) &&
        (!l.alpha_two || pipeline_for(l, false, true, &site));
}

void scene_refuse(const char *reason) {
    if (SC.gen) SC.gen->dialogue_paint={};
    scene_party.discard_unfinished_picture();
    scene_portrait_discard(PortraitDiscard::Current); // separately owned pictures survive a current-target refusal
    SC.valid = false;
    SC.wide_clear = false;
    SC.reason = reason;
}



constexpr bool scene_indexed_psm(std::uint32_t psm) noexcept {
    switch (psm) {
    case 0x13: case 0x14: case 0x1B: case 0x24: case 0x2C: return true;
    default: return false;
    }
}

bool scene_indexed_point_sprite(const std::uint32_t *s, const std::uint32_t *r, bool rgba8) {
    constexpr unsigned texture = 2, fixed_uv = 16, bilinear = 16384;
    return !rgba8 && (r[1]&3u)==1 && (s[0]&(texture|fixed_uv|bilinear))==(texture|fixed_uv) && scene_indexed_psm(s[14]);
}

unsigned scene_static_sprite_scale(const std::uint32_t *s,const std::uint32_t *r,bool replacement,
                                   std::array<std::uint32_t,2> &bounds) {
    if(replacement || !(r[1]&hw::kSceneStaticSprite))return 0;
    return native_sprite_sampling::unit_texel_centers(s,r,bounds) ? 1u :
        native_sprite_sampling::doubled_point_texel_centers(s,r,bounds) ? 2u : 0u;
}


// Discrete native lines own their step interpolation. Quantize each byte once
// before expanding its logical cell to two native triangles.
bool scene_line_channel(unsigned a, unsigned b, unsigned k, unsigned steps, unsigned &value) {
    const float t=steps ? float(k)/float(steps) : 0.0f;
    const float delta=float(b)-float(a);
    const auto split=[&](float u) { volatile float product=delta*u; return float(a)+product; };
    value=static_cast<unsigned>(split(t));
    return true;
}

// Points and lines cover discrete logical cells. Their texture coordinates,
// fog and integer depth are carried by those cells into the normal painter.
bool scene_discrete_shape_ok(const std::uint32_t *s, const std::uint32_t *r) {
    (void)s;
    const auto kind = r[1] & 255u;
    if (kind < 2) return true;
    if (kind > 3) return false;
    if (kind == 3) return true;
    const float x0=f(r[4]), y0=f(r[5]), dx=f(r[6])-x0, dy=f(r[7])-y0;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(dx) || !std::isfinite(dy) ||
        std::abs(x0)>8192 || std::abs(y0)>8192 || std::abs(dx)>8192 || std::abs(dy)>8192 ||
        r[8] != static_cast<unsigned>(std::max(std::abs(dx), std::abs(dy))) || r[8]>8192 ||
        !std::isfinite(f(r[25]))) return false;
    for (unsigned at=15;at<=20;++at) if (!std::isfinite(f(r[at]))) return false;
    return true;
}

void scene_discrete_shape_vertices(const std::uint32_t *r, std::uint32_t si, bool raw_depth=false) {
    const auto kind = r[1] & 255u;
    if (kind == 2 || kind == 3) {
        const auto *setup=LV.setups.data()+std::size_t(si&0x3fffffffu)*kHwSetup;
        const auto clip_x=setup[10],clip_y=setup[11];
        const auto count = kind == 2 ? std::max(r[8],1u) : 1u;
        float previous_x=INFINITY,previous_y=INFINITY;
        for (unsigned k=0; k<count; ++k) {
            const float t=kind == 2 && r[8] ? float(k)/float(r[8]) : 0.0f;
            const float x=kind == 2 ? std::round(f(r[4])+(f(r[6])-f(r[4]))*t) : float(static_cast<std::int32_t>(r[4]));
            const float y=kind == 2 ? std::round(f(r[5])+(f(r[7])-f(r[5]))*t) : float(static_cast<std::int32_t>(r[5]));
            // A discrete source cell is clipped before projection. Expanding
            // the native field of view must not resurrect clipped line steps.
            if (x<float(clip_x&65535u) || x>float(clip_x>>16) ||
                y<float(clip_y&65535u) || y>float(clip_y>>16)) continue;
            if (x==previous_x && y==previous_y) continue;
            previous_x=x;previous_y=y;
            const double dz=kind == 2 ? std::floor(f(r[25])*t) : 0.0;
            const double z=std::clamp(double(r[24])+dz,0.0,double(UINT32_MAX));
            const auto v=[&](float vx,float vy) {
                corner(LV.vertices,vx,vy,z,r[12],f(r[15]),f(r[16]),f(r[17]),float(r[11]&255u),si);
                if (raw_depth) LV.vertices.back().z=static_cast<float>(dz);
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

void scene_shape_vertices(const std::uint32_t *r, std::uint32_t si, bool raw_depth=false) {
    if ((r[1] & 3u) == 0) {
        for (int k = 0; k < 3; ++k) {
            const double dz = k == 0 ? 0.0 : f(r[24 + k]);
            corner(LV.vertices, f(r[4 + 2*k]), f(r[5 + 2*k]), r[24] + dz, r[12+k], f(r[15 + 3*k]), f(r[16 + 3*k]), f(r[17 + 3*k]), float((r[11] >> (8*k)) & 255u), si);
            if (raw_depth) LV.vertices.back().z=static_cast<float>(dz);
        }
    } else {
        const float x0 = f(r[4]), y0 = f(r[5]), x1 = x0 + f(r[6]), y1 = y0 + f(r[7]);
        const float s0 = f(r[15]), t0 = f(r[16]), s1 = f(r[18]), t1 = f(r[19]), q = f(r[20]), fog = float((r[11] >> 8) & 255u);
        const auto v = [&](float x, float y, float s, float t) {
            corner(LV.vertices,x,y,r[24],r[13],s,t,q,fog,si);
            if (raw_depth) LV.vertices.back().z=0;
        };
        v(x0,y0,s0,t0); v(x1,y0,s1,t0); v(x0,y1,s0,t1);
        v(x1,y0,s1,t0); v(x1,y1,s1,t1); v(x0,y1,s0,t1);
    }
}

bool scene_replacement_payload(const SceneReplacement &replacement) {
    const auto &h=replacement.descriptor;
    const auto &image=*replacement.image;
    const auto format=h[6]&~256u;
    if(h[0]!=image.width || h[1]!=image.height ||
       h[6]!=::at1::hd::art_descriptor_format(image.art_profile,image.format))return false;
    if(format<1 || format>5 || !h[0] || !h[1] ||
       h[0]>8192 || h[1]>8192 || !h[4] || !h[5] ||
       h[0]%h[4] || h[1]%h[5] || h[2]>2047 || h[3]>2047)return false;
    const std::uint64_t words=format>=4 ? std::uint64_t(h[0])*h[1] :
        std::uint64_t((h[0]+3)/4)*((h[1]+3)/4)*(format==1 ? 2 : 4);
    return words==image.blocks.size();
}

// A textured surface material names its current native owner directly.
Gen *scene_native_source(const std::uint32_t *s, bool replacement,std::uint64_t resource=0) {
    if(!resource || replacement || !(s[0]&2u) || (s[14]!=0 && s[14]!=1 && s[14]!=2 && s[14]!=0x0au &&
       s[14]!=0x30u && s[14]!=0x31u && s[14]!=0x32u && s[14]!=0x3au)) return nullptr;
    const auto matches=[&](std::uint32_t psm,Gen *g) {
        const auto texture_psm=s[SceneRasterState::texture_psm];
        // CT16/CT16S differ in guest storage layout. A named native
        // attachment already contains decoded RGBA5551 samples.
        const bool rgba5551=(psm==PSMCT16 || psm==PSMCT16S) &&
            (texture_psm==PSMCT16 || texture_psm==PSMCT16S);
        const bool format=psm==texture_psm || rgba5551 ||
            ((psm&~1u)==(texture_psm&~1u) && (psm&15u)<=1u);
        return g && g->color_view && format &&
            g->color_resource==resource;
    };
    if(SC.valid && matches(SC.color_format,SC.gen.get())) return SC.gen.get();
    for(const auto *bank:retained_scenes())
        if(bank->owned() && matches(bank->color_format,bank->gen.get())) return bank->gen.get();
    return nullptr;
}

inline constexpr unsigned kSurfaceOnlySource=2097152u;
bool scene_surface_only_source(const std::uint32_t *s,const std::uint32_t *r,
                               const Gen &source,bool mip_selection,
                               const std::array<std::uint32_t,2> *cells) {
    // Convex FST sprite coordinates stay inside this resource at every
    // covered sample. Leave views that can wrap/LOD into another object with
    // their still-addressed author. No page footprint is needed for this proof.
    if(mip_selection || (r[1]&255u)!=1 || (s[0]&(2u|16u))!=(2u|16u))return false;
    const auto linear=(s[0]&16384u)!=0;
    const double logical[]{double(source.logical_w),double(source.logical_h)};
    const double pixels[]{double(source.w)*source.x_scale,double(source.h)};
    for(unsigned axis=0;axis<2;++axis) {
        const auto power=(s[15]>>(8*axis))&255u,mode=(s[7]>>(24+2*axis))&3u;
        if(power>11 || mode>1 || pixels[axis]<=0)return false;
        const auto limit=std::min(logical[axis],double(1u<<power));
        if(cells) {
            if(double((*cells)[axis]>>16)>=limit)return false;
            continue;
        }
        const auto margin=linear ? std::max(.5,2.*logical[axis]/pixels[axis]) : .5;
        const double a=f(r[15+axis])/16.,b=f(r[18+axis])/16.;
        if(!std::isfinite(a) || !std::isfinite(b) ||
           std::min(a,b)<margin || std::max(a,b)>limit-margin)return false;
    }
    return true;
}

std::int32_t scene_feedback_shift(std::int32_t delta16, std::uint32_t physical, std::uint32_t logical,
                                  float x_scale = 1.0f) {
    const double num = double(delta16)*physical*x_scale;
    return static_cast<std::int32_t>(std::floor(num/(double(logical)*16) + 0.5));
}



// Native bilinear phase is floor(delta * target/logical), not the point
// lane's nearest sample. Admit only exactly representable 8-bit dyadic phases;
// then both ordered lerps fit float's 24-bit mantissa and FMA cannot alter a byte.
bool scene_feedback_phase(std::int32_t delta16, std::uint32_t physical, std::uint32_t logical,
                          std::int32_t &whole, std::uint32_t &phase8,float x_scale = 1.0f) {
    // Exact for the bounded delta, physical texture dimensions and binary32
    // scale. Rounding physical*scale first can admit a nonexistent phase.
    const double den=double(logical)*16,num=double(delta16)*physical*x_scale*256;
    if (std::fmod(num,den)!=0) return false;
    const double q=num/den;
    whole=static_cast<std::int32_t>(std::floor(q/256));
    phase8=static_cast<std::uint32_t>(q-whole*256.0);
    return true;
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
                              const std::uint32_t (&sc)[4], std::uint32_t (&dst)[4], float portrait_dx) {
    for (unsigned axis = 0; axis < 2; ++axis) {
        const double first=f(r[4+axis]),last=first+double(f(r[6+axis]));
        if(!std::isfinite(first)||!std::isfinite(last)) return false;
        double lo = std::floor(std::min(first,last));
        double hi = std::ceil(std::max(first,last));
        if (!axis && !full_surface) {
            lo = ::at1::camera::project_x(lo,SC.logical_w,SC.x_scale) + portrait_dx;
            hi = ::at1::camera::project_x(hi,SC.logical_w,SC.x_scale) + portrait_dx;
        }
        const auto logical = axis ? SC.logical_h : SC.logical_w;
        const auto physical = axis ? SC.height : SC.width;
        const auto span=at1::ui_coordinates::source::projected_span(lo,hi,logical,physical,
            sc[axis],sc[axis]+sc[axis+2],1);
        if(!span)return false; // fully clipped: no snapshot or feedback draw
        dst[axis]=span->left;
        dst[axis+2]=span->width;
    }
    return true;
}

bool scene_primitive_destination(const std::uint32_t *r,bool full_surface,
                                 const std::uint32_t (&sc)[4],std::uint32_t (&dst)[4]) {
    const auto kind=r[1]&255u;
    if (kind==1) return scene_sprite_destination(r,full_surface,sc,dst,0);
    for(unsigned axis=0;axis<2;++axis) {
        double lo=0,hi=0;
        if(kind==0) {
            lo=std::min({double(f(r[4+axis])),double(f(r[6+axis])),double(f(r[8+axis]))});
            hi=std::max({double(f(r[4+axis])),double(f(r[6+axis])),double(f(r[8+axis]))});
        } else if(kind==2) {
            lo=std::floor(std::min(double(f(r[4+axis])),double(f(r[6+axis])))-0.5);
            hi=std::ceil(std::max(double(f(r[4+axis])),double(f(r[6+axis])))+1.5);
        } else { lo=static_cast<std::int32_t>(r[4+axis]);hi=lo+1; }
        if(!std::isfinite(lo)||!std::isfinite(hi)) return false;
        if(!axis && !full_surface) {
            lo=::at1::camera::project_x(lo,SC.logical_w,SC.x_scale);
            hi=::at1::camera::project_x(hi,SC.logical_w,SC.x_scale);
        }
        const auto logical=axis?SC.logical_h:SC.logical_w;
        const auto physical=axis?SC.height:SC.width;
        lo=std::max(double(sc[axis]),std::floor(lo*physical/logical)-1);
        hi=std::min(double(sc[axis])+sc[axis+2],std::ceil(hi*physical/logical)+1);
        if(hi<=lo) return false;
        dst[axis]=static_cast<std::uint32_t>(lo);dst[axis+2]=static_cast<std::uint32_t>(hi-lo);
    }
    return true;
}


bool scene_material_af(const std::uint32_t *s, const std::uint32_t *r,
                       std::span<const std::uint32_t> replacement) {
    // This bit belongs to a shape's vertices, not to its shared setup. UI,
    // feedback and alpha-gated effects keep their authored sampler.
    if ((r[1]&0x7ffu)!=0 || (s[0]&(2u|8u|64u|512u|16384u))!=(2u|512u|16384u) ||
        !((s[7]>>8)&2u)) return false;
    if (!replacement.empty()) return !(replacement[6]&256u); // bounded immutable, not painted2d
    if (!(r[1]&hw::kSceneStaticTexture) || !(s[14]<=2 || s[14]==0x0au)) return false;

    return true;
}

// Native projection is applied only to owned PC vertices. Original GS
// coordinates, packet bytes, raster scissors and framebuffer pitch stay intact.
float scene_project_x(float x, std::uint32_t logical_w = SC.logical_w, float x_scale = SC.x_scale) {
    if (x_scale == ::at1::camera::classic_x_scale) return x;
    if (x_scale == ::at1::camera::wide_x_scale) return at1_scene_visibility::project_x(x,float(logical_w));
    return float(::at1::camera::project_x(x,logical_w,x_scale));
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
bool scene_full_x_scissor(std::uint32_t word, std::uint32_t logical_w = SC.logical_w) {
    return !(word & 65535u) && (word >> 16) >= logical_w - 1;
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
        return edge(!full_surface ? scene_project_x(cell) : cell,SC.width,SC.logical_w);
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
    At1HalBindGroupLayoutEntry src = AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    src.binding = 0;
    src.visibility = At1HalShaderStage_Compute;
    src.texture.sampleType = At1HalTextureSampleType_UnfilterableFloat;
    src.texture.viewDimension = At1HalTextureViewDimension_2D;
    At1HalBindGroupLayoutEntry dst = AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    dst.binding = 1;
    dst.visibility = At1HalShaderStage_Compute;
    dst.storageTexture.access = At1HalStorageTextureAccess_WriteOnly;
    dst.storageTexture.format = At1HalTextureFormat_RGBA8Unorm;
    dst.storageTexture.viewDimension = At1HalTextureViewDimension_2D;
    At1HalBindGroupLayoutEntry ink=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    ink.binding=2;ink.visibility=At1HalShaderStage_Compute;
    ink.buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
    g_gpu.scene_canvas_layout = make_layout(ctx, {src, dst, ink});
    if (!g_gpu.scene_canvas_layout) return;

    const At1HalBindGroupLayout groups[] = {ctx.layout, g_gpu.scene_canvas_layout};
    auto layout_desc = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.bindGroupLayoutCount = std::size(groups);
    layout_desc.bindGroupLayouts = groups;
    const auto layout = at1HalDeviceCreatePipelineLayout(ctx.device, &layout_desc);
    auto mod_desc = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    mod_desc.code = sv(ctx.canvas_shader);
    const auto module = ctx.startup_canvas_module ? ctx.startup_canvas_module :
        at1HalCompileShader(ctx.device, &mod_desc);
    if (layout && module) {
        auto desc = AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        desc.layout = layout;
        desc.compute.module = module;
        desc.compute.entryPoint = sv("pc_scene_canvas");
        g_gpu.scene_canvas = at1HalDeviceCreateComputePipeline(ctx.device, &desc);
    }
    if (layout) at1HalPipelineLayoutRelease(layout);
    if (!module) return;

    // Keep source canvas admission independent of optional motion pipelines.
    if (g_gpu.scene_canvas) {
        auto ink_out=dst;
        ink_out.binding=0;
        auto header=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
        header.binding=1;
        header.visibility=At1HalShaderStage_Compute;
        header.buffer.type=At1HalBufferBindingType_Storage;
        header.buffer.minBindingSize=32;
        auto capture=make_layout(ctx,{ink_out,header});
        src.binding=7;
        auto ink=src;
        ink.binding=8;
        dst.binding=9;
        header.binding=10;
        header.buffer.type=At1HalBufferBindingType_Uniform;
        auto replay=make_layout(ctx,{src,ink,dst,header});
        const auto make=[&](std::span<const At1HalBindGroupLayout> groups,const char *entry) {
            auto pd=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
            pd.bindGroupLayoutCount=groups.size();pd.bindGroupLayouts=groups.data();
            const auto pl=at1HalDeviceCreatePipelineLayout(ctx.device,&pd);
            if (!pl) return At1HalComputePipeline{};
            auto cd=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            cd.layout=pl;cd.compute.module=module;cd.compute.entryPoint=sv(entry);
            const auto pipeline=at1HalDeviceCreateComputePipeline(ctx.device,&cd);
            at1HalPipelineLayoutRelease(pl);
            return pipeline;
        };
        auto capture_pipeline=capture ? make(std::array{ctx.layout,g_gpu.scene_canvas_layout,capture},
                                              "pc_scene_canvas_capture") : nullptr;
        auto replay_pipeline=replay ? make(std::array{replay},"pc_scene_canvas_replay") : nullptr;
        if (capture_pipeline && replay_pipeline) {
            g_gpu.canvas_capture_layout=capture;g_gpu.canvas_replay_layout=replay;
            g_gpu.canvas_capture=capture_pipeline;g_gpu.canvas_replay=replay_pipeline;
        } else {
            if (capture_pipeline) at1HalComputePipelineRelease(capture_pipeline);
            if (replay_pipeline) at1HalComputePipelineRelease(replay_pipeline);
            if (capture) at1HalBindGroupLayoutRelease(capture);
            if (replay) at1HalBindGroupLayoutRelease(replay);
        }
    }
    if (!ctx.startup_canvas_module) at1HalShaderModuleRelease(module);
}

// Optional cold-key replay uses the material key and vertex path recorded
// in the frame trace. Bare keys retain the ordinary GS path.
static bool warm_pipeline_key(std::uint64_t key, Look &l, bool &depth_only, bool &alpha_only) {
    l.ok=true;
    l.blend=(key&1u)!=0;
    l.src=(key>>1)&7u; l.dst=(key>>4)&7u; l.op=(key>>7)&3u;
    l.ztest=(key>>9)&3u; l.zwrite=(key&(1u<<11))!=0;
    l.mask=(key>>12)&15u; l.two_pass=(key&(1u<<16))!=0;
    depth_only=(key&(1u<<17))!=0; alpha_only=(key&(1u<<18))!=0;
    l.direct_color=(key&(1u<<19))!=0;
    l.premul=(key>>20)&3u; l.fix=(key&(1u<<22))!=0;
    l.scene_rgba8=(key&(1u<<23))!=0; l.pabe_pass=(key>>24)&3u;
    l.gs_source_over=(key&(1u<<26))!=0; l.storage_depth=(key&(1u<<27))!=0;
    l.sloped_depth=(key&(1u<<28))!=0; l.native_compose=(key&(1u<<29))!=0;
    l.fused_afail=(key&(1u<<30))!=0;
    l.hardware_z=(key&(1u<<31))!=0;
    l.live_exact_depth=(key&(1ull<<32))!=0;
    l.reads_fork_alpha=(key&(1ull<<33))!=0;
    return l.src<=kInvConst && l.dst<=kInvConst && l.op<=2 && l.ztest<=2 && l.premul<=2 &&
        (!l.hardware_z || (l.native_compose && (l.sloped_depth || !l.zwrite) && l.ztest && !l.storage_depth &&
                          !l.pabe_pass && !l.gs_source_over && !alpha_only)) &&
        (!l.direct_color || l.native_compose) &&
        (!l.live_exact_depth || (l.native_compose && l.ztest && !l.hardware_z && !l.storage_depth && !l.fused_afail)) &&
        (!l.fused_afail || (l.native_compose && !l.direct_color && l.zwrite && l.ztest && !l.two_pass && !l.storage_depth &&
                           !l.pabe_pass && !l.gs_source_over && !depth_only && !alpha_only)) &&
        (!l.reads_fork_alpha || (!depth_only && !alpha_only &&
          key==pipe_key(fork_alpha_look(),false,false))) &&
        l.pabe_pass<=2 && !(depth_only && alpha_only) && pipe_key(l,depth_only,alpha_only)==key;
}

#include "scene_pipeline_inventory.inc"

// The native material key contains every immutable PSO input. Numeric
// opacity/alpha-test references remain parameters of the normal draw.
static bool warm_pc_pipeline(std::uint64_t key) {
    pc_material::Material material;
    material.source=pc_material::Factor(key&7u);
    material.destination=pc_material::Factor((key>>3)&7u);
    material.operation=pc_material::Operation((key>>6)&3u);
    material.depth=pc_material::DepthCompare((key>>8)&3u);
    material.premultiply=pc_material::Premultiply((key>>20)&3u);
    material.exact_texel_filter=key&(1u<<28);
    const pc_material::CoveragePass pass{pc_material::Gate((key>>10)&7u),static_cast<std::uint8_t>((key>>13)&15u),
        bool(key&(1u<<17)),bool(key&(1u<<18)),bool(key&(1u<<19))};
    const auto path=WorldPath((key>>24)&7u);
    const bool replacement=key&(1u<<23),indirect=key&(1u<<27),raster_depth=key&(1u<<29);
    if (path>=WorldPath::none || material.source>pc_material::Factor::inverse_constant ||
        material.destination>pc_material::Factor::inverse_constant || material.operation>pc_material::Operation::reverse_subtract ||
        material.depth>pc_material::DepthCompare::greater || material.premultiply>pc_material::Premultiply::inverse_weight ||
        pass.gate>pc_material::Gate::all_filtered || (pass.dual_source && !g_gpu.pc_dual_source) ||
        (indirect && !g_gpu.world_indirect) ||
        (raster_depth && (indirect || path!=WorldPath::field || !qmap_raster_depth_qa())) ||
        (pc_pipeline_key(material,pass,path,replacement,raster_depth)|(std::uint64_t(indirect)<<27))!=key)
        return false;
    return pc_pipeline_for(material,pass,path,replacement,PipelineUse::Startup,indirect,raster_depth)!=nullptr;
}

static void prepare_native_scene_pipelines() {
    const auto start=std::chrono::steady_clock::now();
    // A material program is shared by field geometry, actors and particles.
    // The recorded inventory used to warm only the vertex paths reached by
    // its sample scene, leaving the same material cold on the first battle
    // actor. Prepare each real vertex program before source publication starts.
    // Direct draws are required even when the device supports indirect: an
    // ordered multi-pass material cannot be submitted as a single indirect run.
    std::vector<std::uint64_t> keys;
    keys.reserve(observed_pc_pipelines.size()*world_path_count*2);
    for (const auto observed:observed_pc_pipelines) {
        if (observed&(1ull<<29)) { keys.push_back(observed);continue; } // field-only raster depth
        for (unsigned path=0;path<world_path_count;++path) {
            const auto key=(observed&~(7ull<<24))|(std::uint64_t(path)<<24);
            keys.push_back(key&~(1ull<<27));
            if (g_gpu.world_indirect && (key&(1ull<<27))) keys.push_back(key);
        }
    }
    std::sort(keys.begin(),keys.end());
    keys.erase(std::unique(keys.begin(),keys.end()),keys.end());
    std::size_t ready=0;
    for (const auto key:keys) ready+=warm_pc_pipeline(key);
    std::fprintf(stderr,"[hw-native-pipeline-startup] requested=%zu ready=%zu ms=%.2f\n",
        keys.size(),ready,
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
}

static void prepare_scene_pipelines(bool parallel) {
    struct Job { Look look; bool depth_only, alpha_only; WorldPath path; std::uint64_t key; };
    constexpr std::size_t requested_keys=32;
    constexpr std::size_t profile_capacity=observed_scene_pipelines.size()+requested_keys;
    std::array<Job,profile_capacity> jobs{};
    std::size_t count = 0;
    const auto add = [&](const Look &look, WorldPath path, bool depth_only, bool alpha_only=false) {
        if (count==jobs.size()) return;
        const auto key = pipe_key(look, depth_only, alpha_only);
        if (pipeline_cache(path).contains(key) || std::any_of(jobs.begin(), jobs.begin() + count,
                [path, key](const Job &j) { return j.path == path && j.key == key; })) return;
        jobs[count++] = {look, depth_only, alpha_only, path, key};
    };
    const auto report_world_job = [](const Job &job, bool ready) {
        if (job.path==WorldPath::none) return;
        std::fprintf(stderr, "[hw-world-pipeline-startup] world_path=%s key=0x%08llx result=%s\n",
                     pipeline_path_names[static_cast<unsigned>(job.path)],
                     static_cast<unsigned long long>(job.key), ready ? "ready" : "failed");
    };
    for (const auto &[path,key]:observed_scene_pipelines) {
        Look look;
        bool depth_only=false,alpha_only=false;
        if (warm_pipeline_key(key,look,depth_only,alpha_only)) add(look,path,depth_only,alpha_only);
    }
    if (const auto *extra=std::getenv("AT1_RENDER_WARM_KEYS")) {
        std::string_view keys(extra);
        auto remaining=requested_keys;
        while (!keys.empty() && remaining-- && count<jobs.size()) {
            const auto comma=keys.find(',');
            auto token=keys.substr(0,comma);
            std::optional<WorldPath> path = WorldPath::none;
            if (const auto colon=token.find(':'); colon!=token.npos) {
                const auto name=token.substr(0,colon);
                const auto it=std::ranges::find(pipeline_path_names,name);
                if (it!=pipeline_path_names.end()) path=static_cast<WorldPath>(it-pipeline_path_names.begin());
                else path.reset();
                token.remove_prefix(colon+1);
            }
            int base=10;
            if (token.starts_with("0x")) { token.remove_prefix(2);base=16; }
            std::uint64_t key{};
            const auto [end,error]=std::from_chars(token.data(),token.data()+token.size(),key,base);
            Look look;
            bool depth_only=false,alpha_only=false;
            if (path && error==std::errc{} && end==token.data()+token.size() &&
                warm_pipeline_key(key,look,depth_only,alpha_only))
                add(look,*path,depth_only,alpha_only);
            if (comma==keys.npos) break;
            keys.remove_prefix(comma+1);
        }
    }
    if (parallel && count > 1) {
        struct Results {
            std::array<At1HalRenderPipeline, profile_capacity> handles{};
            ~Results() { for (auto p : handles) if (p) memlog::del_rpipe(p); }
        } results;
        std::atomic<std::size_t> next{0};
        const auto compile = [&] {
            for (auto i = next.fetch_add(1, std::memory_order_relaxed); i < count;
                 i = next.fetch_add(1, std::memory_order_relaxed)) {
                const auto &j = jobs[i];
                results.handles[i] = build_pipeline(j.look, j.depth_only, j.alpha_only, j.key, nullptr,
                                                    PipelineUse::StartupBatch, FieldPipeline::none, j.path);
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
        std::size_t prepared{};
        for (std::size_t i = 0; i < count; ++i) {
            const auto &job = jobs[i];
            auto &pipeline = results.handles[i];
            if (pipeline && pipeline_cache(job.path).emplace(job.key, pipeline).second) {
                pipeline = nullptr;
                ++prepared;
            }
            report_world_job(job, pipeline_cache(job.path).contains(job.key));
        }
        std::fprintf(stderr, "[hw-pipeline-startup] batch=%zu workers=%u ms=%.2f prepared=%zu\n",
            count, threads, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
            prepared);
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto &job = jobs[i];
        const auto handle = pipeline_for(job.look, job.depth_only, job.alpha_only, nullptr, PipelineUse::Startup, job.path);
        report_world_job(job, handle!=nullptr);
    }
}

static bool init_scene(Context &ctx) {
    using namespace live;
    if (SC.on) return LV.ctx.device == ctx.device;
    auto limits=AT1_HAL_LIMITS_INIT;
    if (at1HalDeviceGetLimits(ctx.device,&limits)!=At1HalStatus_Success ||
        !limits.minUniformBufferOffsetAlignment || limits.minUniformBufferOffsetAlignment==AT1_HAL_LIMIT_U32_UNDEFINED)
        return false;
    g_gpu.raster_view_alignment=std::max(4u,limits.minUniformBufferOffsetAlignment);
    LV.last_shadow=nullptr;
    LV.shadows.clear();
    release_idle_source_snapshots();
    LV.replay_scratch={};
    LV.world_sample_pose_pages={};LV.world_indirect_input_pages={};
    LV.world_images.clear();LV.world_image_cursor={};
    LV.ctx = ctx;
    // The production startup owner keeps the borrowed module alive through
    // this call; never leave its handle or address-table span in live state.
    LV.ctx.startup_canvas_module=nullptr;
    g_gpu.ctx = &LV.ctx;
    g_gpu.pc_dual_source=at1HalDeviceHasFeature(ctx.device,At1HalFeatureName_DualSourceBlending);
    // The indirect layout adds candidates, poses and cameras to the four
    // vertex storage buffers used by direct World draws. Keep the direct
    // route when those optional descriptors or their dynamic offset do not fit.
    g_gpu.world_indirect=limits.maxStorageBuffersPerShaderStage!=AT1_HAL_LIMIT_U32_UNDEFINED &&
        limits.maxStorageBuffersPerShaderStage>=7 &&
        limits.maxDynamicStorageBuffersPerPipelineLayout!=AT1_HAL_LIMIT_U32_UNDEFINED &&
        limits.maxDynamicStorageBuffersPerPipelineLayout>=1 &&
        at1HalDeviceHasFeature(ctx.device,At1HalFeatureName_IndirectFirstInstance);
    g_gpu.world_indirect_count=g_gpu.world_indirect &&
        at1HalDeviceHasFeature(ctx.device,At1HalFeatureName_MultiDrawIndirectCount);
    // Integer materials retain their own attachment layout; native materials use D32.
    if (!build_layouts(ctx)) return false;
    if (g_gpu.world_indirect) {
        auto compute=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        compute.label=sv("native world GPU visibility");
        compute.layout=g_gpu.world_indirect_compute_pl;
        compute.compute.module=g_gpu.render_module;
        compute.compute.entryPoint=sv("generate_world_indirect");
        g_gpu.world_indirect_compute=at1HalDeviceCreateComputePipeline(ctx.device,&compute);
        g_gpu.world_indirect_commands=make_buffer(ctx,world_indirect_storage_bytes,
            At1HalBufferUsage_Storage|At1HalBufferUsage_Indirect|At1HalBufferUsage_Vertex|
            At1HalBufferUsage_CopySrc);
        if (!g_gpu.world_indirect_compute || !g_gpu.world_indirect_commands) return false;
        auto entry=AT1_HAL_BIND_GROUP_ENTRY_INIT;
        entry.binding=12;entry.buffer=g_gpu.world_indirect_commands;entry.size=world_indirect_storage_bytes;
        auto group=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        group.layout=g_gpu.world_indirect_output;group.entryCount=1;group.entries=&entry;
        g_gpu.world_indirect_output_group=memlog::new_group(ctx.device,&group);
        if (!g_gpu.world_indirect_output_group) return false;
    }
    if (!native_depth_sync.initialize(ctx.device)) return false;
    const auto *force_snapshot=std::getenv("AT1_AUTHORED_DEPTH_SNAPSHOT_QA");
    const bool direct_depth=!(force_snapshot && std::string_view(force_snapshot)=="1");
    if (!native_depth_sync.build_depth_sync(direct_depth)) {
        native_depth_sync.discard_depth_sync(direct_depth);
        return false;
    }
    if (!native_depth_sync.build_depth_sync(true,true)) return false;
    if (!native_texture_decoder.init(ctx.device,ctx.queue,ctx.discrete_adapter)) return false;
    make_scene_canvas_pipeline(ctx);
    if (!g_gpu.scene_canvas_layout || !g_gpu.scene_canvas) return false;
    LV.dummy_buf = make_buffer(ctx, 256, At1HalBufferUsage_Storage);
    At1HalTextureDescriptor td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size = {1, 1, 1};
    td.mipLevelCount = td.sampleCount = 1;
    td.format = At1HalTextureFormat_RGBA8Unorm;
    td.usage = At1HalTextureUsage_TextureBinding | At1HalTextureUsage_StorageBinding;
    LV.dummy_tex = memlog::new_texture(ctx.device, &td);
    if (LV.dummy_tex) LV.dummy_view = at1HalTextureCreateView(LV.dummy_tex, nullptr);
    td.format = At1HalTextureFormat_R32Uint;
    td.usage = At1HalTextureUsage_TextureBinding;
    LV.dummy_depth = memlog::new_texture(ctx.device, &td);
    if (LV.dummy_depth) LV.dummy_depth_view = at1HalTextureCreateView(LV.dummy_depth, nullptr);
    if (!(LV.dummy_buf && LV.dummy_view && LV.dummy_depth_view)) return SC.on = false;

    return SC.on = true;
}

namespace { bool field_capture_enabled(); }

static void prepare_map_ordered_pipeline(Context &ctx) {
    if (!at1HalDeviceHasOrderedFragmentInterlock(ctx.device)) return;
    auto color=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    color.visibility=At1HalShaderStage_Fragment;
    color.storageTexture.access=At1HalStorageTextureAccess_ReadWrite;
    color.storageTexture.format=At1HalTextureFormat_RGBA8Unorm;
    color.storageTexture.viewDimension=At1HalTextureViewDimension_2D;
    auto depth=color;
    depth.binding=1;
    depth.storageTexture.format=At1HalTextureFormat_R32Uint;
    const auto target=make_layout(ctx,{color,depth});
    if (!target) return;

    const At1HalBindGroupLayout groups[]{g_gpu.world_layout,g_gpu.world_camera_layout,target};
    auto layout_desc=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.bindGroupLayoutCount=std::size(groups);
    layout_desc.bindGroupLayouts=groups;
    const auto layout=at1HalDeviceCreatePipelineLayout(ctx.device,&layout_desc);
    auto shader=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    shader.label=sv("native HiP ordered feedback");
    std::string source=kHwShader;
    source+=R"WGSL(
@group(2) @binding(0) var map_live_color: texture_storage_2d<rgba8unorm,read_write>;
@group(2) @binding(1) var map_live_depth: texture_storage_2d<r32uint,read_write>;

// Only the ordered Vulkan module lowers these markers to interlock operations.
fn ordered_fragment_begin() {}
fn ordered_fragment_end() {}

@fragment
fn fs_map_ordered(raw: VOut) -> @builtin(frag_depth) f32 {
    let in=discrete_fragment(raw);
    let dsx=dpdxFine(in.st);
    let dsy=dpdyFine(in.st);
    let b=setup_base(in.si);
    let at=vec2i(in.pos.xy);
    let rgba=shade_source(in,b,dsx,dsy);
    let z=source_depth(in);
    var write_depth=false;
    ordered_fragment_begin();
    if (z>=(textureLoad(map_live_depth,at).r&65535u)) {
        let previous=vec4u(round(clamp(textureLoad(map_live_color,at),vec4f(0.0),vec4f(1.0))*255.0));
        let value=color(in,native_shaded(in,b,rgba,previous,false,false));
        let ct24=(setups[b+3u]&15u)==1u;
        textureStore(map_live_color,at,vec4f(value.rgb,select(value.a,f32(previous.a)/255.0,ct24)));
        // FB_ONLY commits the framebuffer on both alpha outcomes. Its
        // failed-alpha fragment can leave storage writes and discard D32.
        if (u32(rgba.a)>=(setups[b+8u]&255u)) {
            textureStore(map_live_depth,at,vec4u(z,0u,0u,0u));
            write_depth=true;
        }
    }
    ordered_fragment_end();
    if (!write_depth) { discard; }
    return sample_depth(z);
}

)WGSL";
    shader.code=sv(source.c_str());
    const auto entry=sv("fs_map_ordered");
    const auto module=layout ? at1HalCompileOrderedFragmentShader(ctx.device,&shader,entry) : nullptr;
    if (module) {
        const At1HalConstantEntry world_path{sv("WORLD_PATH"),double(WorldPath::model)};
        const At1HalConstantEntry compose{sv("BMODE"),5.0};
        auto attribute=AT1_HAL_VERTEX_ATTRIBUTE_INIT;
        attribute.format=At1HalVertexFormat_Uint32;
        auto vertex=AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT;
        vertex.arrayStride=sizeof(std::uint32_t);
        vertex.stepMode=At1HalVertexStepMode_Vertex;
        vertex.attributeCount=1;
        vertex.attributes=&attribute;
        auto fragment=AT1_HAL_FRAGMENT_STATE_INIT;
        fragment.module=module;
        fragment.entryPoint=entry;
        fragment.constantCount=1;
        fragment.constants=&compose;
        auto z=AT1_HAL_DEPTH_STENCIL_STATE_INIT;
        z.format=At1HalTextureFormat_Depth32Float;
        z.depthWriteEnabled=At1HalOptionalBool_True;
        z.depthCompare=At1HalCompareFunction_Always;
        auto desc=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.label=shader.label;
        desc.layout=layout;
        desc.vertex.module=g_gpu.render_module;
        desc.vertex.entryPoint=sv("vs_world");
        desc.vertex.bufferCount=1;
        desc.vertex.buffers=&vertex;
        desc.vertex.constantCount=1;
        desc.vertex.constants=&world_path;
        desc.primitive.topology=At1HalPrimitiveTopology_TriangleList;
        desc.primitive.cullMode=At1HalCullMode_None;
        desc.primitive.frontFace=At1HalFrontFace_CCW;
        desc.depthStencil=&z;
        desc.multisample.count=1;
        desc.multisample.mask=0xffffffffu;
        desc.fragment=&fragment;
        g_gpu.map_ordered_pipeline=memlog::new_rpipe(ctx.device,&desc);
        at1HalShaderModuleRelease(module);
    }
    if (layout) at1HalPipelineLayoutRelease(layout);
    if (!g_gpu.map_ordered_pipeline) {
        at1HalBindGroupLayoutRelease(target);
        return;
    }
    g_gpu.map_ordered_target_layout=target;
}

bool scene_init(Context &ctx) {
    if (!init_scene(ctx)) return false;
    live::surface_resampler.prepare_capture(ctx.device);
    // The Vulkan startup owner opts into parallel creation after checking
    // device capabilities; frame recording does not compile optional work.
    const bool parallel = ctx.parallel_material_startup && std::thread::hardware_concurrency() >= 4 &&
        os::env("AT1_SERIAL_MATERIAL_STARTUP") != "1";
    prepare_scene_pipelines(parallel);
    prepare_native_scene_pipelines();
    prepare_map_ordered_pipeline(ctx);
    if (field_capture_enabled()) {
        // Screen effects retain their ordered destination fold. Prepare
        // its fixed variants on the device owner without recording work.
        const auto start=std::chrono::steady_clock::now();
        const bool capture=field_pipelines_ok();
        const bool direct=capture && field_direct_ok();
        // Optional preparation must not swallow the normal live attempt.
        if (!capture) g_gpu.field_pipeline_attempted=false;
        if (!direct) g_gpu.field_direct_attempted=false;
        std::fprintf(stderr,"[hw-field-startup] capture=%u direct=%u ms=%.3f\n",
            unsigned(capture),unsigned(direct),
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }
    return true;
}


static void scene_reset_work() {
    using namespace live;
    scene_refuse("no full clear");
    SC.triangles = SC.rgba8_draws = SC.sprites = SC.canvases = 0;
    SC.non_movie_source = false;
    std::fill_n(SC.culprit, 6, 0u);
    SC.boundary = 0;
    SC.scanning_current = false;
    SC.selecting_waiting_bank = false;
    SC.wide_scanout = false;
    SC.classic_scanout = false;
    SC.prepared_back_bank = false;
    SC.selection = nullptr;
}

namespace live { void reset_scene_binding_caches(); }

void scene_reset(bool source_replaced) {
    live::reset_scene_binding_caches();
    scene_dialogue_retire();
    authored_scene::invalidate_layout();
    live::reset_motion_proof();
    if(source_replaced) {
        live::source_color_reads.clear();
        live::LV.world_resources.clear();live::LV.world_states.clear();
        live::world_geometry_pages.reset();
        live::LV.world_images.clear();live::LV.world_image_cursor={};
        live::world_material_buffers.clear();live::world_material_cursor={};live::world_material_device=nullptr;
        live::world_materials.reset();
        live::LV.world_sample_pose_pages={};live::LV.world_indirect_input_pages={};
        live::world_parameters.reset();
        live::world_floor_polygons.reset();live::world_floor_indices.reset();
        live::world_camera_leases={};live::next_world_camera=0;live::world_cameras.reset();
        live::world_models.reset();live::field_model_parameters={};
        for(auto &arena:live::world_uv_values)arena.reset();
        live::world_uv_operations.reset();live::world_uv_constants.reset();
        live::world_uv_literals.clear();live::world_uv_literal_cursor={};
    }
    live::scene_party.discard();
    live::scene_portrait_discard(live::PortraitDiscard::All);
    for (auto *scene : live::retained_scenes()) scene->invalidate();
    live::SC.last_wide_source = 0;
    scene_reset_work();
}


static void scene_retain_work(bool reusable, bool awaiting_source = false) {
    using namespace live;
    auto *slot = &native_targets.at(SC.gen->color_resource);
    // The evicted slot's texture may immediately become SC.gen again. Its
    // old retained proof cannot follow it into that new use of the storage.
    scene_portrait_forget_retained(*slot);
    for(auto &g:scene_party.groups) if(g.count && !g.attachment) {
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
    slot->depth = SC.depth;
    slot->boundary = SC.boundary;
    slot->awaiting_source = awaiting_source || (reusable && !SC.boundary);
    slot->color_format=SC.color_format;slot->depth_format=SC.depth_format;
    slot->triangles = SC.triangles; slot->rgba8_draws = SC.rgba8_draws;
    slot->sprites = SC.sprites; slot->canvases = SC.canvases;
    slot->non_movie_source = SC.non_movie_source;
    slot->prepared_color = SC.prepared_color();
    slot->wide_clear = SC.wide_clear;
}

// Reactivate the actual still-owned color bank at the writer's ordered
// frontier. No screen copy, temporal hold or extra draw. Depth-dependent
// work may resume only with a current exact depth lease. Old seal commands
// retain their Gen; writable_scene will fork RGB if a present leases it.
static live::DeferredScene *scene_retained_target(std::uint64_t resource,std::uint64_t depth_resource,
                                                   bool needs_depth) {
    using namespace live;
    if(!resource || SC.selection || LV.prepared || LV.cursor)return nullptr;
    const auto it=native_targets.find(resource);
    if(it==native_targets.end())return nullptr;
    auto &bank=it->second;
    if(!bank.owned() || !bank.gen || bank.gen->scale!=LV.ctx.scale)return nullptr;
    if(needs_depth && (!depth_resource || !bank.depth || !bank.gen->depth_owner ||
       !bank.gen->depth_view || bank.gen->depth_owner->resource!=depth_resource))return nullptr;
    return &bank;
}
static bool scene_resume_retained(live::DeferredScene *target) {
    using namespace live;
    if (!target) return false;
    // Both the invalid current Gen and the Gen evicted by a bank swap can
    // still be named by a pending SceneFork or draw. Keep them on the tape
    // until scene_submitted, rather than destroying them on assignment.
    if (SC.gen) LV.retired.reserve(LV.retired.size()+1);
    auto next=std::move(*target);
    target->invalidate();
    if (SC.valid && SC.gen) {
        scene_retain_work(true,true);
        scene_portrait_discard(PortraitDiscard::Current);
        scene_party.discard_unfinished_picture();
    }
    if (SC.gen) LV.retired.push_back(std::move(SC.gen));
    SC.gen=std::move(next.gen);
    SC.gen->dialogue_paint={}; // this retained color is entering a new write lifetime
    SC.gen->portrait_paint={};
    SC.width=SC.gen->w;SC.height=SC.gen->h;
    SC.logical_w=SC.gen->logical_w;SC.logical_h=SC.gen->logical_h;
    SC.widescreen=SC.gen->widescreen;
    SC.x_scale=SC.gen->x_scale;
    SC.color_format=next.color_format;SC.depth_format=next.depth_format;
    SC.depth=next.depth; SC.valid=true;
    SC.triangles=next.triangles; SC.sprites=next.sprites; SC.canvases=next.canvases;
    SC.rgba8_draws=next.rgba8_draws;
    SC.non_movie_source=next.non_movie_source; SC.boundary=next.boundary;
    SC.wide_clear=next.wide_clear; SC.prepared_back_bank=true;
    for (auto &group:scene_portraits.groups)
        if (group.count && group.retained && group.gen==SC.gen->id &&
            group.target==portrait_target()) group.retained=false;
    for (auto &group:scene_party.groups)
        if (group.count && group.retained && group.gen==SC.gen->id &&
            group.target==portrait_target()) group.retained=false;
    return true;
}

void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen, float x_scale) {
    using namespace live;
    const SceneOutput next{width,height,logical_w,logical_h,widescreen,x_scale};
    SC.selection=nullptr;
    if(scene_output==next) return;
    live::reset_scene_binding_caches();
    for(const auto &surface:source_surfaces)
        if(surface.color)if(auto color=scene_read_color(surface.color))source_color_reads[surface.color]=std::move(color);
    struct ResizeScope {~ResizeScope(){resizing_surfaces.clear();}} resize_scope;
    if(SC.valid && SC.gen && SC.gen->color_resource)resizing_surfaces[SC.gen->color_resource]=SC.gen.get();
    for(const auto *bank:retained_scenes())
        if(bank->owned() && bank->gen && bank->gen->color_resource)
            resizing_surfaces[bank->gen->color_resource]=bank->gen.get();
    scene_dialogue_cancel();
    // The optional pools retain outstanding leases even across extent changes.
    if (LV.replay_scratch.width!=width || LV.replay_scratch.height!=height) LV.replay_scratch={};
    authored_scene::invalidate_layout();
    scene_portrait_discard(PortraitDiscard::Unsealed);
    scene_party.discard_unfinished_picture(true);
    if(SC.gen) LV.retired.push_back(std::move(SC.gen));
    for(auto *bank:retained_scenes()) {
        if(bank->gen) LV.retired.push_back(std::move(bank->gen));
        bank->invalidate();
    }
    native_targets.clear();
    for(const auto &surface:source_surfaces)
        if(surface.color)native_targets.try_emplace(surface.color);
    if (scene_output.width!=width || scene_output.height!=height) {
        retire_idle_shadows({width,height});
        release_idle_source_snapshots();
        // Pending work still names these attachments until scene_submitted.
        // A past drawable extent cannot warm the new bank, and a held
        // picture or alias has its own WGPU references for later readers.
        for (auto &old:LV.retired) old->obsolete_extent=true;
        for (auto &old:LV.recycled) old.reset();
        if (SC.canvas_view) at1HalTextureViewRelease(std::exchange(SC.canvas_view,nullptr));
        if (SC.canvas_scratch) memlog::del_texture(std::exchange(SC.canvas_scratch,nullptr));
        SC.canvas_w=SC.canvas_h=0;
    }
    scene_output=next;
    SC.width=width;SC.height=height;SC.logical_w=logical_w;SC.logical_h=logical_h;SC.widescreen=widescreen;
    SC.x_scale=x_scale;
    SC.last_wide_source=0;
    scene_reset_work();
    scene_restore_surfaces();
}

void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen) {
    scene_extent(width,height,logical_w,logical_h,widescreen,
                 widescreen ? ::at1::camera::wide_x_scale : ::at1::camera::classic_x_scale);
}

void scene_audit_wide_refusal(WideRefusal stage, const char *reason, std::uint64_t ingress_frame,
                              std::uint32_t command, const SceneSurfaceBinding &requested) {
    using namespace live;
    // At most the first refusal at each stage per audited ingress frame.
    // A projected draw can be processed before the display source is sealed.
    // Neither the ingress frame nor this queue cursor identifies a present.
    static std::array<std::uint64_t,3> last{};
    const auto i = static_cast<std::size_t>(stage);
    if (last[i] == ingress_frame) return;
    last[i] = ingress_frame;
    constexpr const char *stages[] = {"visibility", "owner", "scene"};
    const auto working=portrait_target();
    const auto u64=[](auto value){return static_cast<unsigned long long>(value);};
    std::fprintf(stderr,"[at1-wide-refusal] ingress=%llu command=%u stage=%s reason=%s requested=%llu/%llu,%ux%u,%02x/%02x working=%llu/%llu,%ux%u,%02x/%02x valid=%u wide=%u depth=%u gen=%llu boundary=%llu\n",
        u64(ingress_frame),command,stages[i],reason,
        u64(requested.color),u64(requested.depth),requested.width,requested.height,requested.color_format,requested.depth_format,
        u64(working.color),u64(working.depth),working.width,working.height,working.color_format,working.depth_format,
        unsigned(SC.valid),unsigned(SC.widescreen),unsigned(SC.depth),u64(SC.gen ? SC.gen->id : 0),u64(SC.boundary));
}

bool scene_unclipped_visible(const std::uint32_t *s, const std::uint32_t *r, int portrait_dx,
                             const char **refusal) {
    using namespace live;
    const auto reject = [&](const char *reason) {
        if (refusal) *refusal = reason;
        return false;
    };
    // Ingress sees source geometry, not an attachment lease. The current
    // working target may be a narrow offscreen pass while this draw belongs
    // to the wide display chart. Resolve attachment ownership in scene_batch.
    const auto &output = scene_output;
    if (!SC.on || !output.widescreen || output.x_scale >= ::at1::camera::classic_x_scale ||
        !output.width || !output.height ||
        !output.logical_w || !output.logical_h) return reject("no wide extent");
    if (s[2] != output.logical_w || s[3] > 1) return reject("target layout");
    if (!scene_full_x_scissor(s[10],output.logical_w)) return reject("non-full horizontal scissor");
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
    const auto project = [&](float x) {
        return scene_project_x(x,output.logical_w,output.x_scale)+portrait_dx;
    };
    if (!(project(right) > 0 && project(left) < output.logical_w &&
          bottom > std::max(0.0f,clip_top) && top < std::min(float(output.logical_h),clip_bottom)))
        return reject("outside native aperture");
    return true;
}









namespace {
}
namespace live {
LOp *scene_canvas_op(Gen &original,std::uint32_t x0,std::uint32_t y0,std::uint32_t width,
                      std::uint32_t height,std::uint32_t reserve_width,std::uint32_t reserve_height,At1HalBuffer ink_atlas) {
    auto *target = writable_scene(&original,SceneForkReason::canvas);
    if (!target) return nullptr;
    auto &g = *target;
    auto &ctx = LV.ctx;
    const auto required_width=std::max(width,reserve_width),required_height=std::max(height,reserve_height);
    if (required_width > SC.canvas_w || required_height > SC.canvas_h) {
        auto td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        td.size = {std::max(required_width, SC.canvas_w), std::max(required_height, SC.canvas_h), 1};
        td.mipLevelCount = td.sampleCount = 1;
        td.format = At1HalTextureFormat_RGBA8Unorm;
        // pc_scene_canvas, capture and replay write every invocation within
        // the op's bounds, including transparent/CT24 cases. Each dispatch
        // precedes a copy of exactly that origin-zero rectangle; capacity
        // reserved for future larger canvases is never read.
        td.usage = At1HalTextureUsage_StorageBinding | At1HalTextureUsage_CopySrc |
                   At1HalTextureUsage_ScratchWriteBeforeRead;
        const auto scratch = memlog::new_texture(ctx.device, &td);
        const auto view = scratch ? at1HalTextureCreateView(scratch, nullptr) : nullptr;
        if (!view) {
            if (view) at1HalTextureViewRelease(view);
            if (scratch) memlog::del_texture(scratch);
            return nullptr;
        }
        if (SC.canvas_view) at1HalTextureViewRelease(SC.canvas_view);
        if (SC.canvas_scratch) memlog::del_texture(SC.canvas_scratch);
        SC.canvas_scratch = scratch;
        SC.canvas_view = view;
        SC.canvas_w = td.size.width;
        SC.canvas_h = td.size.height;
    }
    // A pending op owns the previous scratch and its exact ink atlas page.
    At1HalBindGroupEntry entries[] = {AT1_HAL_BIND_GROUP_ENTRY_INIT, AT1_HAL_BIND_GROUP_ENTRY_INIT,
                                     AT1_HAL_BIND_GROUP_ENTRY_INIT};
    entries[0].binding = 0;
    entries[0].textureView = g.color_view;
    entries[1].binding = 1;
    entries[1].textureView = SC.canvas_view;
    entries[2].binding = 2;
    entries[2].buffer = ink_atlas ? ink_atlas : LV.dummy_buf;
    entries[2].size = AT1_HAL_WHOLE_SIZE;
    auto desc = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout = g_gpu.scene_canvas_layout;
    desc.entryCount = std::size(entries);
    desc.entries = entries;
    const auto group = memlog::new_group(ctx.device, &desc);
    if (!group) return nullptr;

    auto &op = push_op(LOp::SceneCanvas, &g);
    op.ui_canvas = true;
    op.rect[0] = x0;
    op.rect[1] = y0;
    op.rect[2] = width;
    op.rect[3] = height;
    op.canvas_group = group;
    at1HalTextureAddRef(SC.canvas_scratch);
    op.canvas_scratch = SC.canvas_scratch;
    pointer_color_write(g,ps2::renderer::input_source_frame());
    return &op;
}

// Source recording and its later samples share these short-lived texture
// leases. A recycled tile's preceding encoders have all been handed off to
// the same queue before the new capture can overwrite its contents.
std::shared_ptr<HeldCanvasInk> canvas_ink(unsigned width,unsigned height,std::uint64_t epoch) {
    constexpr std::uint64_t pool_budget=48ull<<20;
    auto &pool=LV.motion_canvases;
    if (pool.epoch!=epoch) {
        pool={};
        pool.epoch=epoch;
    }
    SceneWork::MotionCanvases::Slot *available=nullptr,*best=nullptr;
    std::uint64_t allocated=0;
    for (auto &slot:pool.slots) {
        if (slot.ink) allocated+=slot.ink->bytes();
        if (!slot.ink || slot.reusable()) {
            if (!available || (!available->ink && slot.ink) ||
                (slot.ink && slot.ink->bytes()>available->ink->bytes())) available=&slot;
        }
        if (slot.reusable() && width<=slot.ink->width && height<=slot.ink->height &&
            (!best || slot.ink->bytes()<best->ink->bytes())) best=&slot;
    }
    if (best) {
        best->handed_off=false;
        return best->ink;
    }
    if (!available) return {};
    const auto capacity=[](unsigned size) {
        const auto quantum=std::max(64u,std::bit_floor(size)/4u);
        return (size+quantum-1u)&~(quantum-1u);
    };
    const auto w=capacity(width),h=capacity(height);
    const auto bytes=std::uint64_t(w)*h*4;
    if (!w || !h || bytes>pool_budget) return {};
    if (available->ink) allocated-=available->ink->bytes();
    if (bytes>pool_budget-allocated) {
        for (auto &slot:pool.slots) {
            if (&slot==available || !slot.reusable()) continue;
            allocated-=slot.ink->bytes();
            slot={};
            if (bytes<=pool_budget-allocated) break;
        }
        if (bytes>pool_budget-allocated) return {};
    }
    // Cold growth is optional, including WGPU error handles during allocation.
    // Steady-state source frames reuse handed-off textures and bind groups.
    auto next=std::make_shared<HeldCanvasInk>();
    next->width=w;next->height=h;
    auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    desc.label=sv("held canvas ink");
    desc.size={w,h,1};
    desc.mipLevelCount=desc.sampleCount=1;
    desc.format=At1HalTextureFormat_RGBA8Unorm;
    desc.usage=At1HalTextureUsage_TextureBinding|At1HalTextureUsage_StorageBinding;
    auto &ctx=LV.ctx;
    next->texture=memlog::new_texture(ctx.device,&desc);
    if (next->texture) next->view=at1HalTextureCreateView(next->texture,nullptr);
    next->header=make_buffer(ctx,32,At1HalBufferUsage_Storage|At1HalBufferUsage_Uniform);
    if (next->view && next->header) {
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        entries[0].textureView=next->view;
        entries[1].binding=1;entries[1].buffer=next->header;entries[1].size=32;
        auto binding=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        binding.layout=g_gpu.canvas_capture_layout;binding.entryCount=std::size(entries);binding.entries=entries;
        next->capture=memlog::new_group(ctx.device,&binding);
    }
    if (!next->capture) return {};
    *available={next,false};
    return next;
}

At1HalBindGroup retain_motion_canvas(const LOp &op,bool spare) noexcept try {
    auto &gen=*op.g;
    if (!LV.motion_capture || !gen.motion) return nullptr;
    const auto fail=[&](const char *reason) {
        gen.motion_refusal=reason;
        gen.motion.reset();
        return nullptr;
    };
    auto *tape=gen.motion->native.get();
    if (!op.ui_canvas || !tape || op.motion_epoch!=LV.motion_epoch || gen.motion->epoch!=op.motion_epoch ||
        !g_gpu.canvas_capture || !g_gpu.canvas_replay || !op.rect[2] || !op.rect[3])
        return fail("unretained-canvas");
    constexpr std::uint64_t frame_budget=12ull<<20;
    const auto bytes=std::uint64_t(op.rect[2])*op.rect[3]*4;
    if (!spare || tape->actions.size()>=2048 || bytes>frame_budget-tape->canvas_bytes)
        return fail("canvas-motion-budget");
    auto ink=canvas_ink(op.rect[2],op.rect[3],op.motion_epoch);
    if (!ink) return fail("canvas-motion-storage");
    const auto group=ink->capture;
    tape->actions.emplace_back(OrderedSceneFrame::Canvas{std::move(ink),{op.rect[0],op.rect[1],op.rect[2],op.rect[3]}});
    tape->canvas_bytes+=bytes;
    gen.motion->parts.clear(); // the typed-only projection cannot replay this ink
    return group;
} catch (const std::bad_alloc &) {
    op.g->motion_refusal="canvas-motion-storage";
    op.g->motion.reset();
    return nullptr;
}

} // namespace live

SceneCanvas scene_canvas(const native_ui_bridge::Target &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset,At1HalBuffer ink_atlas) {
    namespace hud=at1::hud_source;
    if (const auto *p=hud::active_party_canvas) {
        const auto &t=p->ticket;
        const ScenePartyPart part{{t.invocation,t.frame,t.epoch,t.display},p->ordinal,p->card};
        return scene_canvas(target,canvas,param_offset,&part,ink_atlas);
    }
    // A translated label can replace its source rectangle with a canvas.
    // It still occupies the original ordered slot in the battle party.
    if (const auto *p=hud::active_scene_party; p && canvas.source_paint && hud::current(*p)) {
        const auto &paint=*canvas.source_paint;
        const auto matches=[&](std::uint64_t xyz,int x,int y) {
            return int(xyz&65535u)==x+live::party_coords::gs_origin_x*live::party_coords::gs_units &&
                int((xyz>>16)&65535u)==y+live::party_coords::gs_origin_y*live::party_coords::gs_units &&
                xyz>>32==paint.depth;
        };
        if (matches(p->first.actual,paint.x0,paint.y0) && matches(p->second.actual,paint.x1,paint.y1)) {
            const auto &v=p->first;
            const ScenePartyPart part{{v.scene_invocation,v.frame,v.epoch,v.display},v.reserved,
                hud::scene_party_card(v.family)};
            return scene_canvas(target,canvas,param_offset,&part,ink_atlas);
        }
    }
    return scene_canvas(target,canvas,param_offset,nullptr,ink_atlas);
}

SceneCanvas scene_canvas(const native_ui_bridge::Target &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset, const ScenePartyPart *party,At1HalBuffer ink_atlas) {
    using namespace live;
    struct Observe {
        const ScenePartyPart *part;
        std::optional<PartyPiece> piece;
        ~Observe() { if (part) scene_party_record(*part,piece ? &*piece : nullptr); }
    } observe{party,{}};
    if (!g_gpu.scene_canvas) return {};
    const bool current=SC.valid && SC.gen && target.color_resource==SC.gen->color_resource;
    // The canvas has no Z dependency. An intervening offscreen draw can
    // leave its exact color bank resident without making that bank current.
    // Party geometry still binds to the current ordered group.
    auto *retained=!current && !party ? scene_retained_target(target.color_resource,0,false) : nullptr;
    auto *gen=current ? SC.gen.get() : retained ? retained->gen.get() : nullptr;
    if (!gen) return {};
    const auto logical_w=gen->logical_w,logical_h=gen->logical_h;
    const auto physical_w=std::uint32_t(gen->w),physical_h=std::uint32_t(gen->h);
    const bool wide=current ? SC.widescreen : gen->widescreen;
    const float scale=current ? SC.x_scale : gen->x_scale;
    const bool clip=canvas.source_paint && canvas.source_paint->clip_to_surface;
    if (!clip && std::uint32_t(canvas.y)+canvas.height>logical_h) return {};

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
    // The full wide scissor includes both side regions. A signed authored
    // origin is only a displacement of this scene's ink, never a bank write.
    std::optional<at1::ui_coordinates::source::CanvasSpan> placement;
    if (canvas.wide_origin && wide && logical_w==640 && logical_h==448 &&
        target.left==0 && target.right>=639 && (*canvas.wide_origin)[1]>=int(target.top) &&
        (*canvas.wide_origin)[1]+int(canvas.height)<=int(target.bottom)+1) {
        const auto origin=*canvas.wide_origin;
        placement=at1::ui_coordinates::source::HorizontalPlacement{
            physical_w,scale,origin[0]-canvas.x}.canvas(canvas.x,canvas.width);
        if(placement) {
            x=placement->logical_x;
            y=std::uint32_t(origin[1]);
        }
    }
    const auto source_width = canvas.width;
    const auto xbounds = [&] {
        if(placement)return std::pair{placement->left,placement->left+placement->width};
        if (scale == ::at1::camera::classic_x_scale) return axis(x,x+source_width,target.left,target.right,logical_w,physical_w);
        const auto left = std::max(x,target.left), right = std::min(x+source_width,target.right+1);
        if (left>=right) return std::pair{0u,0u};
        const auto project = [&](std::uint32_t at) { return scene_project_x(float(at),logical_w,scale); };
        const auto edge = [&](std::uint32_t at) { return scene_projected_edge(project(at),physical_w,logical_w); };
        const auto floor_sample = std::uint32_t(std::max(0.0,std::floor(double(project(x))*physical_w/logical_w)));
        const auto ceil_sample = std::uint32_t(std::min(double(physical_w),std::ceil(double(project(x+source_width))*physical_w/logical_w)));
        return std::pair{std::max(floor_sample,edge(target.left)),std::min(ceil_sample,edge(target.right+1))};
    }();
    const auto [x0,x1] = xbounds;
    const auto [y0,y1] = axis(y,y+canvas.height,target.top,target.bottom,logical_h,physical_h);
    const auto invalidate_aliases = [&] {
        for(auto *bank:retained_scenes())
            if(bank!=retained && bank->owned() && bank->gen->color_resource==target.color_resource)
                bank->invalidate();
    };
    if (x1<=x0 || y1<=y0) {
        invalidate_aliases();
        return {0,0,0,0,logical_w,logical_h,wide,x,y,scale};
    }
    const auto width=x1-x0, height=y1-y0;
    // A translated canvas can straddle one more integer sample. Preserve
    // the actual original draw rectangle while reserving the moved extent.
    const auto reserve=logical_w==at1::ui_coordinates::source::width
        ? at1::ui_coordinates::source::HorizontalPlacement{physical_w,scale,0}.canvas_capacity(source_width) : 0;
    const auto reserve_height=party ? unsigned(std::min<std::uint64_t>(physical_h,
        (std::uint64_t(canvas.height)*physical_h+logical_h-1)/logical_h+1)) : 0u;
    auto *op=scene_canvas_op(*gen,x0,y0,width,height,reserve,reserve_height,ink_atlas);
    if (!op) return {};
    op->param=param_offset;
    invalidate_aliases();
    if (party && canvas.source_paint && !canvas.glyph_mode &&
        target.left==0 && target.right>=logical_w-1 && y>=target.top && y+canvas.height<=target.bottom+1 &&
        x+source_width<=logical_w) {
        // The baseline row may already have its own above-party placement.
        // Use that same origin, never the canonical GS write coordinates.
        constexpr auto u=party_coords::gs_units;
        observe.piece=PartyPiece{{int(x)*u,int(y)*u,int(x+source_width)*u,int(y+canvas.height)*u},LV.ops.size()-1};
        observe.piece->canvas=true;
    }
    if (retained) {
        ++retained->canvases;
        retained->prepared_color=false;
    } else ++SC.canvases;
    return {x0,y0,width,height,logical_w,logical_h,wide,x,y,scale};
}

// Tests that reject every fragment, or mask both attachments, do not
// require a texture; their original place in source order is unchanged.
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
    if (!b.prims || b.materials.empty()) return {true,true,true,false};
    std::uint32_t last=~0u;
    for (std::uint32_t i=0;i<b.prim_count;++i) {
        const auto *r=b.prims+i*kPrimWords;
        // Never allow an invalid setup index through to material intake,
        // even after both attachment writes have already been established.
        if (r[0]>=b.materials.size()) return {true,true,true,false};
        if ((result.color && result.depth) || r[0]==last) continue;
        last=r[0];
        const auto access=scene_attachment_writes(b.materials[r[0]].raster.data());
        result.color|=access.color;
        result.depth|=access.depth;
        result.needs_depth|=access.needs_depth;
    }
    return result;
}

static bool scene_full_opaque_rect(const live::Gen &g, const std::uint32_t *r,
                                   const std::uint32_t *s, unsigned color_format) {
    using namespace live;
    constexpr unsigned allowed=32u|512u|2048u; // depth mask/test, color clamp
    const auto test=s[7];
    if (r[1]!=1u || (s[0]&~allowed) || (test&(3u<<28)) ||
        ((s[0]&512u) && ((test>>8)&3u)!=1u) ||
        s[2]!=SC.logical_w || s[3]!=color_format || SC.color_format!=color_format || s[4] ||
        !SC.width || !SC.height || !SC.logical_w || !SC.logical_h || !scene_full_x_scissor(s[10]) ||
        (s[11]&65535u) || (s[11]>>16)<SC.logical_h-1) return false;
    // Same f32 endpoints as scene_shape_vertices. This exact full-surface
    // case bypasses Hor+ X projection; viewport clipping leaves one covered
    // sample centre per pixel, including the wide aperture and diagonal.
    const auto spans=[](float from, float distance, float logical) {
        const float end=from+distance;
        return from>=-logical && from<=0.f && end>=logical && end<=2.f*logical;
    };
    if (!spans(f(r[4]),f(r[6]),float(SC.logical_w)) || !spans(f(r[5]),f(r[7]),float(SC.logical_h))) return false;
    // Gen owns only the one-layer, one-mip, single-sample 2D attachments
    // created by make_gen/make_depth. Recycling matches physical/logical
    // dimensions and scale; shared Z is moved from a matching generation.
    return g.scale==1 && g.w==int(SC.width) && g.h==int(SC.height) &&
        g.logical_w==SC.logical_w && g.logical_h==SC.logical_h && g.color && g.color_view;
}

static bool scene_full_ct32_backdrop(const live::Gen &g,const std::uint32_t *r,const std::uint32_t *s) {
    using namespace live;
    // Z32 ALWAYS can also omit the destination snapshot and seed exact Z.
    return s[0]==(512u|2048u) && s[6]==0x30u && SC.depth_format==0x30u && SC.depth &&
        g.depth_owner && g.depth && g.depth_view && g.depth==g.depth_owner->texture &&
        g.depth_view==g.depth_owner->view && g.depth_owner->integer && g.depth_owner->integer_view &&
        scene_full_opaque_rect(g,r,s,0u);
}

static bool scene_color_fork_compatible(const live::Gen *g,std::uint32_t logical_w,
                                       std::uint32_t logical_h,bool wide,float x_scale,
                                       std::uint32_t width,std::uint32_t height,std::uint64_t resource) {
    return g && resource && g->color_resource==resource &&
        g->logical_w==logical_w && g->logical_h==logical_h &&
        g->widescreen==wide && g->x_scale==x_scale &&
        g->w==int(width) && g->h==int(height);
}

std::array<std::uint32_t,2> scene_target_extent(const SceneBatch &b) {
    for(const auto &surface:live::source_surfaces)
        if(surface.color && surface.color==b.color_resource && surface.depth==b.depth_resource &&
           surface.width && surface.height && surface.width==b.width && surface.height==b.height)
            return {surface.width,surface.height};
    throw std::runtime_error("Native target has no source-owned surface");
}

std::optional<scene_source::RoomViewport> scene_room_viewport(std::uint64_t color,std::uint64_t depth,
                                                              unsigned width,unsigned height) noexcept {
    using namespace live;
    // A room must still establish a target change. Only reject room geometry
    // when the declared destination is already the live display chart.
    if(!SC.on || !SC.valid || !SC.gen || !SC.gen->depth_owner || SC.selection || LV.motion_capture ||
       SC.gen->color_resource!=color || SC.gen->depth_owner->resource!=depth ||
       SC.logical_w!=width || SC.logical_h!=height || width!=scene_output.logical_w || height!=scene_output.logical_h ||
       SC.x_scale!=scene_output.x_scale || SC.widescreen!=scene_output.widescreen)return {};
    return scene_source::RoomViewport{width,height,SC.x_scale};
}

void scene_surface_bindings(const std::array<SceneSurfaceBinding,2> &bindings) {
    for(const auto &binding:bindings) {
        if(!binding.color)continue;
        if(!binding.depth || !binding.width || !binding.height)
            throw std::runtime_error("Invalid native surface publication");
        live::native_targets.try_emplace(binding.color);
    }
    live::source_surfaces.assign(bindings.begin(),bindings.end());
    live::surface_owners.clear();
    std::erase_if(live::source_color_reads,[&](const auto &entry) {
        return std::none_of(bindings.begin(),bindings.end(),[&](const auto &binding){return binding.color==entry.first;});
    });
}
void scene_surface_binding(const SceneSurfaceBinding &binding) {
    if(!binding.color || !binding.depth || !binding.width || !binding.height ||
       binding.width>4096 || binding.height>4096)
        throw std::runtime_error("invalid native offscreen surface publication");
    auto found=std::find_if(live::source_surfaces.begin(),live::source_surfaces.end(),
        [&](const auto &known){return known.color==binding.color;});
    if(found!=live::source_surfaces.end()) {
        if(*found!=binding)throw std::runtime_error("native surface identity changed its extent or policy");
        return;
    }
    live::source_surfaces.push_back(binding);
    live::native_targets.try_emplace(binding.color);
}
void scene_surface_owner(std::uint64_t resource,std::weak_ptr<const void> owner) {
    if(owner.expired() || !live::native_targets.contains(resource))
        throw std::runtime_error("native surface lifetime is not available");
    live::surface_owners[resource]=std::move(owner);
}
std::vector<SceneSurfaceBinding> scene_surface_bindings() {return live::source_surfaces;}

static std::pair<std::uint64_t,std::uint64_t> scene_surface_identity(const SceneBatch &b) {
    if(!b.color_resource || !b.depth_resource)
        throw std::runtime_error("Native target has no source-owned identity");
    return {b.color_resource,b.depth_resource};
}

static void scene_bind_target(const SceneBatch &b) {
    using namespace live;
    const auto refuse=[](const char *reason) { throw std::runtime_error(std::string("Native target: ")+reason); };
    const auto [logical_w,logical_h]=scene_target_extent(b);
    const auto [color_resource,depth_resource]=scene_surface_identity(b);
    const auto binding=std::find_if(source_surfaces.begin(),source_surfaces.end(),
        [&](const auto &surface){return surface.color==color_resource;});
    const bool display_chart=binding->display_chart && logical_w==scene_output.logical_w &&
        b.color_format<=1 && logical_h<=scene_output.logical_h;
    const bool wide=display_chart && scene_output.widescreen;
    const float x_scale=display_chart ? scene_output.x_scale : ::at1::camera::classic_x_scale;
    bool same=SC.valid && SC.gen && SC.gen->color_resource==color_resource &&
        SC.gen->depth_owner->resource==depth_resource && SC.logical_w==logical_w && SC.logical_h>=logical_h &&
        SC.widescreen==wide && SC.x_scale==x_scale;
    if(same && b.trace_display_bank)
        hitch_history::mark("display-bank-current-target","window",b.input_source,color_resource,SC.gen->id);
    if(!same) {
        if(auto *retained=scene_retained_target(color_resource,depth_resource,true);
           retained && retained->gen->logical_w==logical_w && retained->gen->logical_h>=logical_h &&
           retained->gen->widescreen==wide && retained->gen->x_scale==x_scale) {
            if(b.trace_display_bank)
                hitch_history::mark("display-bank-retained-target","window",b.input_source,color_resource,retained->gen->id);
            const hitch_history::Scope resume(b.trace_display_bank ? "display-bank-resume-retained" : nullptr,
                                             "window",b.input_source,color_resource,retained->gen->id,
                                             std::chrono::microseconds(250));
            same=scene_resume_retained(retained);
        }
    }
    if(!same) {
        const hitch_history::Scope rebind(b.trace_display_bank ? "display-bank-rebind" : nullptr,"window",
                                         b.input_source,color_resource,depth_resource,std::chrono::microseconds(250));
        const auto density=scene_output.logical_h ? double(scene_output.height)/scene_output.logical_h : double(LV.ctx.scale);
        const auto width=display_chart ? scene_output.width : std::max(1u,std::uint32_t(std::ceil(logical_w*density)));
        const auto height=display_chart ? scene_output.height : std::max(1u,std::uint32_t(std::ceil(logical_h*density)));
        Gen *color_source=nullptr;
        const auto matching_color=[&](const Gen *g) {
            return g && g->color_resource==color_resource && scene_color_fork_compatible(g,logical_w,logical_h,wide,x_scale,width,height,color_resource);
        };
        if(SC.valid && matching_color(SC.gen.get())) color_source=SC.gen.get();
        for(const auto *bank:retained_scenes())
            if(bank->owned() && matching_color(bank->gen.get())) color_source=bank->gen.get();
        if(SC.valid && SC.gen) scene_retain_work(true,true);
        if(SC.gen) LV.retired.push_back(std::move(SC.gen));
        SC.color_format=b.color_format;SC.depth_format=b.depth_format;
        SC.logical_w=logical_w;SC.logical_h=logical_h;SC.widescreen=wide;
        SC.x_scale=x_scale;
        SC.width=width;SC.height=height;
        // Resolve depth authority before allocating the color bank. A bank
        // sharing physical Z needs none of the three new depth textures.
        std::shared_ptr<SceneDepth> shared_depth;
        for(const auto *bank:retained_scenes()) {
            if(!bank->owned() || !bank->depth || !bank->gen || !bank->gen->depth_owner ||
               bank->gen->depth_owner->resource!=depth_resource ||
               bank->gen->w!=int(SC.width) || bank->gen->h!=int(SC.height) ||
               bank->gen->logical_w!=SC.logical_w || bank->gen->logical_h!=SC.logical_h ||
               bank->gen->widescreen!=wide || bank->gen->x_scale!=x_scale) continue;
            shared_depth=bank->gen->depth_owner;
            break;
        }
        SC.valid=SC.depth=false;
        SC.gen=make_gen(SC.width,SC.height,SC.logical_w,SC.logical_h,!shared_depth,false,
                        b.trace_display_bank ? b.input_source : 0);
        if(SC.gen && shared_depth) {
            SC.gen->depth_owner=shared_depth;
            SC.gen->depth=shared_depth->texture;
            SC.gen->depth_view=shared_depth->view;
        }
        if(!SC.gen || !SC.gen->color_view || !SC.gen->depth_view || !SC.gen->depth_owner ||
           !SC.gen->depth_owner->integer_view || !SC.gen->depth_owner->snapshot_view) {refuse("native target allocation");return;}
        SC.gen->widescreen=wide;
        SC.gen->color_resource=color_resource;
        source_color_reads.erase(color_resource);
        SC.gen->depth_owner->resource=depth_resource;
        SC.gen->x_scale=x_scale;
        SC.gen->surface_layout={color_resource,depth_resource,b.color_format,b.depth_format,SC.logical_w,SC.logical_h,
            SC.width,SC.height,LV.ctx.scale,scene_x_projection(x_scale),true,true};
        // The resource owner initializes new planes. Existing color/depth
        // survive a target switch or presentation resize at this boundary.
        const auto resize=resizing_surfaces.find(color_resource);
        const auto *prior=resize==resizing_surfaces.end() ? nullptr : resize->second;
        const bool resized=prior && prior->logical_w==logical_w && prior->logical_h==logical_h &&
            prior->depth_owner && prior->depth_owner->resource==depth_resource;
        if(resized)push_op(LOp::SurfaceResize,SC.gen.get()).src=resize->second;
        else if(color_source) {
            auto &fork=push_op(LOp::SceneFork,SC.gen.get());
            fork.src=color_source;
            fork.fork_reason=SceneForkReason::target_rebind;
        }
        if(!resized && (!color_source || !shared_depth)) {
            if(b.initialize_surfaces) {
                auto &initialize=push_op(LOp::Draw,SC.gen.get());
                initialize.clear_color=initialize.motion_reset_color=!color_source;
                initialize.clear_depth=initialize.motion_reset_z=!shared_depth;
                initialize.surface_layout.color=!color_source;
                initialize.surface_layout.depth=!shared_depth;
                initialize.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
            } else {
                throw std::runtime_error("Native target: surface was not initialized by its owner (color=" +
                    std::to_string(color_resource) + ", depth=" + std::to_string(depth_resource) +
                    ", source=" + std::to_string(b.input_source) + ", prior color=" +
                    std::to_string(bool(color_source)) + ", shared depth=" +
                    std::to_string(bool(shared_depth)) + ")");
            }
        }
        SC.valid=SC.depth=true;SC.boundary=0;SC.prepared_back_bank=true;
        SC.triangles=SC.rgba8_draws=SC.sprites=SC.canvases=0;
        SC.wide_clear=false;
    }
}

void scene_display_target(const SceneBatch &target) {scene_bind_target(target);}

void scene_restore_surfaces() {
    using namespace live;
    for(const auto &surface:source_surfaces) {
        // Publication can list a bank before its first authored clear. An
        // output resize migrates existing pixels, never initializes a bank.
        if(!resizing_surfaces.contains(surface.color))continue;
        SceneBatch target{};
        target.width=surface.width;target.height=surface.height;
        target.color_format=surface.color_format;target.depth_format=surface.depth_format;
        target.maxx=int(surface.width)-1;target.maxy=int(surface.height)-1;
        target.color_resource=surface.color;target.depth_resource=surface.depth;
        scene_bind_target(target);
    }
}

namespace {
// These allocations are immutable after Unmap. Queue order cannot change a
// retained frame's geometry, even when the same resource ID is revised later.
template<class T>
live::SceneBuffer resident_buffer(std::span<const T> bytes,At1HalBufferUsage usage,const char *label="world material") {
    auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    desc.label=sv(label);
    desc.size=std::max<std::size_t>(16,bytes.size_bytes());
    desc.usage=usage; desc.mappedAtCreation=true;
    auto buffer=live::SceneBuffer(memlog::new_buffer(live::LV.ctx.device,&desc),memlog::del_buffer);
    if (!buffer) throw std::runtime_error("Cannot allocate resident world resource");
    auto *mapped=at1HalBufferGetMappedRange(buffer.get(),0,desc.size);
    if (!mapped) throw std::runtime_error("Cannot initialize resident world resource");
    std::memset(mapped,0,desc.size);
    std::memcpy(mapped,bytes.data(),bytes.size_bytes());
    at1HalBufferUnmap(buffer.get());
    return buffer;
}

std::pair<live::SceneBuffer,std::uint32_t> resident_world_material(const live::WorldMaterialWords &words) {
    using namespace live;
    if(world_material_device!=LV.ctx.device) {
        world_material_buffers.clear();world_material_cursor={};
        world_materials.reset();
        world_material_device=LV.ctx.device;
    }
    if(const auto found=world_material_buffers.find(words);found!=world_material_buffers.end())
        if(auto buffer=found->second.buffer.lock())return {std::move(buffer),found->second.words};
    const auto slice=world_materials.upload(LV.ctx.device,words);
    at1HalBufferAddRef(slice.buffer);
    auto buffer=SceneBuffer(slice.buffer,at1HalBufferRelease);
    const auto offset=static_cast<std::uint32_t>(slice.offset/sizeof(std::uint32_t));
    // New/revised material activation amortizes retirement. Unchanged
    // instance draws do not hash, allocate, or probe this index at all.
    for(unsigned i=0;i<8 && !world_material_buffers.empty();++i) {
        auto old=world_material_buffers.upper_bound(world_material_cursor);
        if(old==world_material_buffers.end())old=world_material_buffers.begin();
        world_material_cursor=old->first;
        if(old->second.buffer.expired())world_material_buffers.erase(old);
    }
    constexpr std::size_t key_limit=1024;
    if(world_material_buffers.size()>=key_limit) {
        auto victim=world_material_buffers.upper_bound(world_material_cursor);
        if(victim==world_material_buffers.end())victim=world_material_buffers.begin();
        world_material_cursor=victim->first;
        world_material_buffers.erase(victim); // instances/bindings retain their independent resource owners
    }
    world_material_buffers[words]={buffer,offset};
    return {std::move(buffer),offset};
}

scene_source::Vector world_matrix_vector(const scene_source::Matrix &matrix,const scene_source::Vector &v) {
    scene_source::Vector result;
    for(unsigned row=0;row<4;++row) {
        auto value=fp::mul(std::bit_cast<unsigned>(matrix[0][row]),std::bit_cast<unsigned>(v[0]));
        for(unsigned axis=1;axis<4;++axis)
            value=fp::add(value,fp::mul(std::bit_cast<unsigned>(matrix[axis][row]),std::bit_cast<unsigned>(v[axis])));
        result[row]=std::bit_cast<float>(value);
    }
    return result;
}

scene_source::Matrix world_matrix_product(const scene_source::Matrix &a,const scene_source::Matrix &b) {
    return {world_matrix_vector(a,b[0]),world_matrix_vector(a,b[1]),world_matrix_vector(a,b[2]),world_matrix_vector(a,b[3])};
}

live::WorldDrawParameters world_uniform(const SceneWorldDraw &draw,const live::Gen &target,const live::WorldMesh &mesh) {
    const auto &object=draw.object;
    live::WorldDrawParameters state;
    state.rect={float(target.logical_w),float(target.logical_h),float(target.h),target.x_scale};
    state.model=object.model;
    for (unsigned i=0;i<3;++i) state.billboard[i]=object.source.billboard[i];
    state.billboard[3]=object.source.anchor;
    if(object.space==scene_source::WorldSpace::particle) {
        state.billboard[0]=object.particle.extent_rotation;
        state.billboard[1]=object.particle.translation;
        constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
        const auto &camera=object.source.camera;
        state.particle_camera={object.particle.camera_transform==identity ? camera.view :
            world_matrix_product(camera.view,object.particle.camera_transform),camera.projection};
    }
    state.xy_kind={float(draw.xy_offset[0]),float(draw.xy_offset[1]),
        float(object.space==scene_source::WorldSpace::particle ? 4u :
              object.space==scene_source::WorldSpace::world ? 1u : 0u)+float(mesh.normal_prefix)*2.f,
        object.geometry->topology==scene_source::WorldTopology::rectangle ? 1.f :
        object.geometry->topology==scene_source::WorldTopology::lines ||
        object.geometry->topology==scene_source::WorldTopology::line_strip ? 2.f :
        object.geometry->topology==scene_source::WorldTopology::points ? 3.f : 0.f};
    for (unsigned i=0;i<4;++i) state.tint[i]=float((object.tint>>(8*i))&255u)/128.f;
    state.uv_transform=object.uv_transform;
    const bool extend=object.panorama_edge!=scene_source::PanoramaEdge::none && target.widescreen && target.x_scale<1.f &&
        target.logical_w==640 && draw.setup[2]==640 && draw.setup[10]==(639u<<16) &&
        object.geometry->topology==scene_source::WorldTopology::fan && object.geometry->count==4;
    state.parameters={object.fog/255.f,float(target.w),extend ? float(object.panorama_edge) : 0.f};
    state.metadata_words=mesh.metadata_words;
    state.floor_info[2]=mesh.first_vertex;state.floor_info[3]=mesh.local_words;
    if (object.floor_plane_count) {
        state.floor_info[1]=object.geometry->count;
        for (unsigned i=0;i<object.floor_plane_count;++i) {
            const auto &p=object.floor_planes[i];
            // Prove the entire immutable AABB is inside, with a conservative
            // error margin for the model transform. Only intersecting or
            // unproven planes need the GPU polygon clipping path.
            double low=p[3],magnitude=std::abs(double(p[3]));
            for (unsigned col=0;col<4;++col) {
                double coefficient=0,absolute=0;
                for (unsigned row=0;row<3;++row) {
                    const double term=double(p[row])*state.model[col][row];
                    coefficient+=term;absolute+=std::abs(term);
                }
                const double a=col==3 ? 1. : mesh.bounds[0][col],b=col==3 ? 1. : mesh.bounds[1][col];
                low+=std::min(coefficient*a,coefficient*b);
                magnitude+=absolute*std::max(std::abs(a),std::abs(b));
            }
            if (!mesh.unit_w || !(low>magnitude*0x1p-16+0x1p-20))
                state.floor_planes[state.floor_info[0]++]=p;
        }
    }
    return state;
}

live::WorldParameters upload_world_parameters(const live::WorldUniform &state) {
    using Words=std::array<std::uint32_t,sizeof(state)/sizeof(std::uint32_t)>;
    const auto slice=live::world_parameters.upload(g_gpu.ctx->device,std::bit_cast<Words>(state));
    at1HalBufferAddRef(slice.buffer);
    return {slice,live::SceneBuffer(slice.buffer,[](At1HalBuffer buffer){at1HalBufferRelease(buffer);})};
}

// The source polygon is convex and gains at most one corner per plane.
live::WorldFloorClip &world_floor_clip(const live::WorldMesh &mesh,const live::WorldDrawParameters &state,bool replay) {
    using namespace live;
    auto &cache=mesh.floor_clips;
    auto &own=cache[replay];
    auto &other=cache[!replay];
    if(own && own->matches(state)) return *own;
    if(other && other->matches(state)) return *other;

    const tail_trace::Scope measure(replay ? "world-replay-floor-clip" : "world-source-floor-clip",
        tail_trace::source_frame,state.floor_info[1],state.floor_info[0]);
    FloorPolygon polygon{},next{};
    unsigned count=state.floor_info[1];
    for(unsigned i=0;i<count;++i) {
        const auto &vertex=mesh.source->vertices[i];
        auto &corner=polygon[i];
        // Match the source shader's column multiply and ordered additions.
        for(unsigned row=0;row<4;++row) {
            float sum=state.model[0][row]*vertex.local[0];
            for(unsigned axis=1;axis<4;++axis) sum+=state.model[axis][row]*vertex.local[axis];
            corner.position[row]=sum;
        }
        corner.stq={vertex.uv[0],vertex.uv[1],vertex.q,vertex.uv_w};
    }
    const auto plane_count=state.floor_info[0];
    for(unsigned i=0;i<plane_count && count>=3;++i) {
        const auto &plane=state.floor_planes[i];
        const auto distance=[&](const FloorCorner &corner) {
            const auto &p=corner.position;
            return ((plane[0]*p[0]+plane[1]*p[1])+plane[2]*p[2])+plane[3];
        };
        unsigned used=0;
        auto a=polygon[count-1];
        auto da=distance(a);
        for(unsigned j=0;j<count;++j) {
            const auto &b=polygon[j];
            const auto db=distance(b);
            if((da<0.f)!=(db<0.f) && used<next.size()) {
                const auto t=std::clamp(da/(da-db),0.f,1.f);
                auto &out=next[used++];
                for(unsigned channel=0;channel<4;++channel) {
                    out.position[channel]=a.position[channel]+(b.position[channel]-a.position[channel])*t;
                    out.stq[channel]=a.stq[channel]+(b.stq[channel]-a.stq[channel])*t;
                }
            }
            if(db>=0.f && used<next.size()) next[used++]=b;
            a=b;da=db;
        }
        std::copy_n(next.begin(),used,polygon.begin());
        if(used<count) std::fill(polygon.begin()+used,polygon.begin()+count,FloorCorner{});
        count=used;
    }

    WorldParameters corners;
    if(count>=3) {
        const auto slice=world_floor_polygons.upload(LV.ctx.device,std::bit_cast<FloorPolygonWords>(polygon));
        at1HalBufferAddRef(slice.buffer);
        corners={slice,SceneBuffer(slice.buffer,at1HalBufferRelease)};
    }
    if(!own) own=std::make_unique<WorldFloorClip>();
    own->model=state.model;
    own->planes=state.floor_planes;
    own->plane_count=plane_count;
    own->count=count;
    own->polygon=std::move(corners);
    return *own;
}

live::WorldUniform pack_world_particle_parameters(const live::WorldDrawParameters &state) {
    // Preserve the authored particle chart and rounding on dirty poses.
    live::WorldUniform packed=state;
    const auto &camera=state.particle_camera;
    const scene_source::Matrix translation{{{1,0,0,0},{0,1,0,0},{0,0,1,0},state.billboard[1]}};
    packed.model=world_matrix_product(world_matrix_product(world_matrix_product(camera.projection,camera.view),
                                       translation),state.model);
    // A particle has one projected anchor and four signed corners for the
    // entire draw. Pack them into its existing billboard uniform once per pose.
    const auto clip=std::bit_cast<std::array<unsigned,4>>(world_matrix_vector(packed.model,state.billboard[3]));
    const auto ex=fp::exponent(clip[3]);
    // Retain the particle divider's exact power-of-two and zero encodings.
    const auto inverse=ex && fp::mantissa(clip[3])==0x800000u ?
        ((clip[3]&fp::kSign)|((254u-ex)<<23u)) : fp::div(fp::kOne,clip[3]).value;
    const auto x=fp::mul(clip[0],inverse),y=fp::mul(clip[1],inverse),z=fp::mul(clip[2],inverse);
    const auto size=std::bit_cast<std::array<unsigned,4>>(state.billboard[0]);
    const auto hx=fp::mul(size[0],inverse),hy=fp::mul(size[1],inverse);
    unsigned cx=hx,cy=hy,sx=0,sy=0,status=0;
    const bool rotated=state.xy_kind[3]!=1.f;
    if(rotated) {
        cx=fp::ee::mul(status,size[2],hx); cy=fp::ee::mul(status,size[2],hy);
        sx=fp::ee::mul(status,size[3],hx); sy=fp::ee::mul(status,size[3],hy);
    }
    for(unsigned corner=0;corner<4;++corner) {
        auto dx=cx^((corner&1u) ? 0u : fp::kSign);
        auto dy=cy^((corner&2u) ? 0u : fp::kSign);
        if(rotated) {
            dx=fp::add(dx,sy^((corner&2u) ? fp::kSign : 0u));
            dy=fp::add(sx^((corner&1u) ? 0u : fp::kSign),dy);
        }
        packed.billboard[corner]=std::bit_cast<scene_source::Vector>(
            std::array{fp::add(x,dx),fp::add(y,dy),z,fp::kOne});
    }
    return packed;
}

live::WorldParameters upload_world_parameters(const live::WorldDrawParameters &state) {
    if ((unsigned(state.xy_kind[2])&4u)==0u)return upload_world_parameters(static_cast<const live::WorldUniform &>(state));
    return upload_world_parameters(pack_world_particle_parameters(state));
}

// Both encoders hold immutable slices. The bounded render-owner cache also
// reuses small sets of interleaved cameras across successive submissions.
const live::WorldCameraLease *world_camera_parameters(const scene_source::Camera &camera,float phase=0.f) {
    using namespace live;
    const WorldCameraUniform state{camera.view,camera.projection,{phase,0,0,0}};
    for (const auto &lease:world_camera_leases)
        if(lease.group && lease.state==state)return &lease;
    using Words=std::array<std::uint32_t,sizeof(state)/sizeof(std::uint32_t)>;
    const auto slice=world_cameras.upload(g_gpu.ctx->device,std::bit_cast<Words>(state));
    auto page=std::ranges::find_if(world_camera_leases,[&](const auto &lease) {
        return lease.group && lease.slice.buffer==slice.buffer;
    });
    auto group=page==world_camera_leases.end() ? nullptr : page->group;
    if(!group) {
        auto entry=AT1_HAL_BIND_GROUP_ENTRY_INIT;
        entry.binding=2;entry.buffer=slice.buffer;entry.size=sizeof(state);
        auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        desc.layout=g_gpu.world_camera_layout;desc.entryCount=1;desc.entries=&entry;
        const auto binding=memlog::new_group(g_gpu.ctx->device,&desc);
        if(!binding)return nullptr;
        group={binding,memlog::del_group};
    }
    auto &lease=world_camera_leases[next_world_camera];
    lease={state,slice,std::move(group)};
    next_world_camera=(next_world_camera+1)%world_camera_leases.size();
    return &lease;
}

live::WorldModelUniform world_model_uniform(const scene_source::WorldDraw &source) {
    if(!source.program)return {};
    const auto &p=*source.program;
    live::WorldModelUniform result{{p.program,1,0,0},p.camera,p.normal,p.eye,p.fog,p.clip,p.color,p.coefficients,p.lights,p.light_color,p.blend};
    if(p.uv) {
        std::lock_guard lock(p.uv->mutex);
        if(const auto value=std::dynamic_pointer_cast<const live::WorldUvResident>(p.uv->resident)) {
            result.info[2]=unsigned(value->value.slice.offset/16);
            result.info[3]=0x80000000u|result.info[2];result.eye[3]=0;
        }
    }
    return result;
}

bool same_world_program(const scene_source::WorldDraw &a,const scene_source::WorldDraw &b) {
    if(a.program==b.program)return true;
    if(!a.program || !b.program)return false;
    const auto first=world_model_uniform(a),last=world_model_uniform(b);
    if(std::memcmp(&first,&last,sizeof(first)))return false;
    const auto &left=a.program->uv,&right=b.program->uv;
    if(left==right)return true;
    if(!left || !right)return false;
    std::scoped_lock lock(left->mutex,right->mutex);
    const auto x=std::dynamic_pointer_cast<const live::WorldUvResident>(left->resident);
    const auto y=std::dynamic_pointer_cast<const live::WorldUvResident>(right->resident);
    return x && y && x->number==y->number;
}

live::WorldParameters upload_world_model(const live::WorldModelUniform &state) {
    using Words=std::array<std::uint32_t,sizeof(state)/sizeof(std::uint32_t)>;
    const auto slice=live::world_models.upload(g_gpu.ctx->device,std::bit_cast<Words>(state));
    at1HalBufferAddRef(slice.buffer);
    return {slice,live::SceneBuffer(slice.buffer,[](At1HalBuffer buffer){at1HalBufferRelease(buffer);})};
}

live::WorldModelUniform sample_world_model(const scene_source::WorldDraw &left,const scene_source::WorldDraw &right,
                                          double alpha,scene_camera::SampleCache *cameras=nullptr) {
    auto result=world_model_uniform(left);
    if(!left.program || !right.program || left.program->program!=right.program->program || alpha<=0)return result;
    if(alpha>=1)return world_model_uniform(right);
    const auto &a=*left.program,&b=*right.program;
    const auto vector=[&](const scene_source::Vector &a,const scene_source::Vector &b) {
        scene_source::Vector value;
        for(unsigned i=0;i<4;++i)value[i]=std::lerp(a[i],b[i],float(alpha));
        return value;
    };
    const auto matrix=[&](scene_source::Matrix a,scene_source::Matrix b,bool normal=false) {
        const auto w=a[3][3];
        if(normal && a[3][3]==0 && b[3][3]==0)a[3][3]=b[3][3]=1;
        auto value=scene_camera::evaluate_transform(a,b,alpha).value_or(a);
        if(normal)value[3][3]=w;
        return value;
    };
    if(a.camera!=b.camera && left.source.camera.identity==right.source.camera.identity &&
       left.source.camera.generation==right.source.camera.generation) {
        std::optional<scene_camera::Evaluation> uncached;
        const auto &first=left.source.camera,&last=right.source.camera;
        const auto t=static_cast<float>(alpha);
        const auto &camera=cameras ? cameras->get(first,last,t) : (uncached=scene_camera::evaluate(first,last,t));
        if(camera)result.camera=camera->world_to_screen;
    }
    result.normal=matrix(a.normal,b.normal,true);
    result.eye=vector(a.eye,b.eye);result.fog=vector(a.fog,b.fog);
    result.clip=vector(a.clip,b.clip);result.color=vector(a.color,b.color);
    for(unsigned i=0;i<4;++i) {
        result.coefficients[i]=vector(a.coefficients[i],b.coefficients[i]);
        result.light_color[i]=vector(a.light_color[i],b.light_color[i]);
        result.blend[i]=matrix(a.blend[i],b.blend[i]);
    }
    for(unsigned i=0;i<3;++i)result.lights[i]=vector(a.lights[i],b.lights[i]);
    return result;
}

std::shared_ptr<const live::WorldImage> resident_world_image(const SceneWorldDraw &draw) {
    using namespace live;
    const auto &source=draw.replacement;
    if(!source)return {};
    const SceneWork::WorldImageKey key{reinterpret_cast<std::uintptr_t>(source.image.get()),source.descriptor,
        source.image->format==3 && source_texture_has_alpha_test(draw.setup.data())};
    if(auto it=LV.world_images.find(key);it!=LV.world_images.end()) {
        if(auto image=it->second.lock())return image;
        LV.world_images.erase(it);
    }
    // Sweep expired entries incrementally on cold admission only. A retained
    // material can still sample an older replacement at its own coordinates.
    for(unsigned i=0;i<8 && !LV.world_images.empty();++i) {
        auto old=LV.world_images.upper_bound(LV.world_image_cursor);
        if(old==LV.world_images.end())old=LV.world_images.begin();
        LV.world_image_cursor=old->first;
        if(old->second.expired())LV.world_images.erase(old);
    }
    if(!scene_replacement_payload(source))
        throw std::runtime_error("Invalid resident world replacement image");
    auto image=std::make_shared<WorldImage>();
    image->source=source;
    image->exact_alpha=key.exact_alpha;
    image->texture=native_texture_decoder.acquire_replacement(source.image,key.exact_alpha);
    LV.world_images.emplace(key,image);
    return image;
}

std::shared_ptr<const live::WorldMesh> retain_world_mesh(
        const std::shared_ptr<const scene_source::WorldGeometry> &source,const WorldMeshPack &packed,
        const live::SceneBuffer &storage,std::uint32_t first_word) {
    using namespace live;
    auto mesh=std::make_shared<WorldMesh>();
    static_cast<WorldMeshTraits &>(*mesh)=packed.traits;
    mesh->source=source;
    mesh->storage=storage;
    mesh->local_words=first_word;
    mesh->first_vertex=first_word+static_cast<std::uint32_t>(packed.words().size());
    mesh->count=static_cast<std::uint32_t>(packed.vertices().size());
    return mesh;
}

std::shared_ptr<const live::WorldMesh> resident_mesh(
        const std::shared_ptr<const scene_source::WorldGeometry> &geometry) {
    using namespace live;
    const tail_trace::Scope prepare("world-mesh-prepare",tail_trace::source_frame+1,geometry->count);
    WorldMeshPack packed(*geometry);
    world_geometry_pages.make_room(LV.ctx.device,LV.ctx.queue,packed.size());
    const auto reservation=world_geometry_pages.reserve(packed.size());
    packed.assign(reservation.words);
    packed.pack();
    return retain_world_mesh(geometry,packed,reservation.storage,reservation.first_word);
}
}

void scene_world_uv_prepare(std::shared_ptr<scene_source::WorldUvValue> value) {
    if(!value)throw std::runtime_error("Missing native UV value");
    live::push_op(live::LOp::WorldUv,nullptr).world_uv=std::move(value);
}

bool scene_world_uv_resolve(std::span<const std::shared_ptr<scene_source::WorldUvValue>> values,
        std::span<std::array<std::uint32_t,2>> output) try {
    using namespace live;
    if(values.size()!=output.size() || values.size()>1024 || !LV.ctx.device)return false;
    if(values.empty())return true;
    if(LV.ctx.drain_pending_submit)LV.ctx.drain_pending_submit();
    auto descriptor=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    descriptor.label=sv("native UV save state");descriptor.size=output.size_bytes();
    descriptor.usage=At1HalBufferUsage_CopyDst|At1HalBufferUsage_MapRead;
    const SceneBuffer readback(memlog::new_buffer(LV.ctx.device,&descriptor),memlog::del_buffer);
    if(!readback)return false;
    auto encoder_descriptor=AT1_HAL_COMMAND_ENCODER_DESCRIPTOR_INIT;
    const auto encoder=memlog::new_encoder(LV.ctx.device,&encoder_descriptor);
    if(!encoder)return false;
    for(std::size_t i=0;i<values.size();++i) {
        const auto value=resolve_world_uv_value(encoder,values[i]);
        if(!value) {at1HalEncoderRelease(encoder);return false;}
        at1HalEncoderCopyBufferToBuffer(encoder,value->value.slice.buffer,value->value.slice.offset,
            readback.get(),i*8,8);
    }
    flush_world_parameters();
    auto command_descriptor=AT1_HAL_COMMAND_BUFFER_DESCRIPTOR_INIT;
    const auto command=at1HalEncoderFinish(encoder,&command_descriptor);
    at1HalEncoderRelease(encoder);
    if(!command)return false;
    at1HalSubmit(LV.ctx.queue,1,&command);at1HalCommandBufferRelease(command);
    struct Mapped {std::atomic<bool> done{};bool success{};} mapped;
    auto callback=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.userdata1=&mapped;
    callback.callback=[](At1HalMapAsyncStatus status,At1HalStringView,void *user) {
        auto &state=*static_cast<Mapped *>(user);state.success=status==At1HalMapAsyncStatus_Success;
        state.done.store(true,std::memory_order_release);
    };
    at1HalBufferMapAsync(readback.get(),At1HalMapMode_Read,0,output.size_bytes(),callback);
    while(!mapped.done.load(std::memory_order_acquire))at1HalDevicePoll(LV.ctx.device,true,nullptr);
    if(!mapped.success)return false;
    const auto *data=at1HalBufferGetConstMappedRange(readback.get(),0,output.size_bytes());
    if(data)std::memcpy(output.data(),data,output.size_bytes());
    at1HalBufferUnmap(readback.get());
    return data!=nullptr;
} catch(const std::exception &error) {
    std::fprintf(stderr,"[native UV] save failed: %s\n",error.what());return false;
}

void scene_world_prepare(const scene_source::WorldMeshResource &source) {
    using namespace live;
    if(!scene_source::valid(source))
        throw std::runtime_error("Invalid resident world resource preparation");
    LV.world_resources.get({source.lifetime,source.resource,source.geometry->variant},source.geometry,
        [&] { return resident_mesh(source.geometry); });
}

void scene_world_prepare_batch(std::span<const scene_source::WorldMeshResource> sources) {
    using namespace live;
    std::uint64_t total_vertices=0;
    for (const auto &source:sources) {
        if (!scene_source::valid(source))
            throw std::runtime_error("Invalid resident world resource preparation");
        total_vertices+=source.geometry->count;
    }
    if(total_vertices<WorldMeshPacking::minimum_vertices || total_vertices>WorldMeshPacking::maximum_vertices) {
        for(const auto &source:sources)scene_world_prepare(source);
        return;
    }

    constexpr auto existing=std::numeric_limits<std::size_t>::max();
    std::vector<std::size_t> indices,owners;
    std::vector<WorldMeshPack> packed;
    std::unordered_map<const scene_source::WorldGeometry *,std::size_t> seen;
    std::size_t word_count=0,vertices_to_pack=0;
    indices.reserve(sources.size());
    owners.reserve(sources.size());
    packed.reserve(sources.size());
    seen.reserve(sources.size());
    for(std::size_t i=0;i<sources.size();++i) {
        const auto &source=sources[i];
        if (LV.world_resources.contains_geometry(*source.geometry)) {
            indices.push_back(existing);
            continue;
        }
        const auto [it,inserted]=seen.try_emplace(source.geometry.get(),packed.size());
        if (inserted) {
            packed.emplace_back(*source.geometry);
            owners.push_back(i);
            word_count+=packed.back().size();
            vertices_to_pack+=source.geometry->count;
        }
        indices.push_back(it->second);
    }

    if(vertices_to_pack<WorldMeshPacking::minimum_vertices || word_count>WorldGeometryPages::word_limit(LV.ctx.device)) {
        for(const auto &source:sources)scene_world_prepare(source);
        return;
    }

    // Keep a large model's independent new meshes in one contiguous page.
    // The small-mesh page remains available for other ordered resources.
    WorldGeometryPages page;
    page.make_room(LV.ctx.device,LV.ctx.queue,word_count,word_count);
    const auto reservation=page.reserve(word_count);
    {
        const tail_trace::Scope pack("world-mesh-pack-batch",tail_trace::source_frame+1,
            packed.size(),word_count*sizeof(std::uint32_t));
        static WorldMeshPacking packing;
        packing.prepare(packed,reservation.words);
    }
    page.flush();
    std::vector<std::shared_ptr<const WorldMesh>> prepared;
    prepared.reserve(packed.size());
    auto word=reservation.first_word;
    for(std::size_t i=0;i<packed.size();++i) {
        prepared.push_back(retain_world_mesh(sources[owners[i]].geometry,packed[i],reservation.storage,word));
        word+=static_cast<std::uint32_t>(packed[i].size());
    }
    for(std::size_t i=0;i<sources.size();++i) {
        const auto &source=sources[i];
        const auto slot=indices[i];
        LV.world_resources.get({source.lifetime,source.resource,source.geometry->variant},source.geometry,[&] {
            // An earlier entry may have replaced the last key for an alias.
            if(slot==existing)return resident_mesh(source.geometry);
            return prepared[slot];
        });
    }
}

void scene_world_retire_range(std::uint32_t begin,std::uint32_t bytes) {
    const auto end=std::uint64_t(begin)+bytes;
    live::LV.world_resources.erase_if([=](const auto &key) {
        const auto address=std::uint32_t(key.resource);
        return address>=begin && std::uint64_t(address)<end;
    });
    std::erase_if(live::LV.world_states,[=](const auto &entry) {
        const auto address=std::uint32_t(entry.second.resource);
        const auto instance=std::uint32_t(entry.first.second);
        return (address>=begin && std::uint64_t(address)<end) ||
            (instance>=begin && std::uint64_t(instance)<end);
    });
    // The current instance may already name a replacement resource while a
    // captured older publication still owns the retired one. Release only
    // this cache's lease; its retained readers keep the old pose intact.
    for(auto &[key,state]:live::LV.world_states)
        std::erase_if(state.instances,[=](const auto &instance) {
            const auto address=std::uint32_t(instance->source.object.resource);
            return address>=begin && std::uint64_t(address)<end;
        });
}

static void scene_physical_scissor(const std::uint32_t *s,std::uint32_t *sc) {
    using namespace live;
        const auto axis=[&](std::uint32_t a,std::uint32_t n,std::uint32_t pixels,std::uint32_t *xy,std::uint32_t *wh) {
            *xy=scene_edge(std::min(a&65535u,n),pixels,n);
            const auto end=scene_edge(std::min((a>>16)+1u,n),pixels,n);*wh=end>*xy ? end-*xy : 0;
        };
        if(SC.x_scale==::at1::camera::classic_x_scale) axis(s[10],SC.logical_w,SC.width,sc,sc+2);
        else if(scene_full_x_scissor(s[10])) {sc[0]=0;sc[2]=SC.width;}
        else {sc[0]=scene_x_edge(float(s[10]&65535u));const auto end=scene_x_edge(float((s[10]>>16)+1u));sc[2]=end>sc[0] ? end-sc[0] : 0;}
        axis(s[11],SC.logical_h,SC.height,sc+1,sc+3);
}

void scene_world_draw(const SceneWorldDraw &draw) {
    using namespace live;
    const auto &object=draw.object;
    if (draw_trace::current) [[unlikely]] ++draw_trace::current->source_objects;
    if (!SC.on) throw std::runtime_error("Resident world renderer is not initialized");
    // draw_world_geometry validates the complete immutable source before
    // adapting its material. Admission must not rescan every matrix here.
    assert(scene_source::valid(object));
    const auto *setup=draw.setup.data();
    const auto instance_key=std::pair{object.lifetime,object.instance};
    const auto previous=LV.world_states.find(instance_key);
    const bool known_setup=previous!=LV.world_states.end() && previous->second.material &&
        previous->second.material_setup==draw.setup;
    const auto admission=known_setup ? previous->second.admission_look : classify(setup,decodable_of(setup));
    if (!admission.ok) throw std::runtime_error(std::string("World material: ")+admission.why);
    const auto skipped=[&](const char *why) {
        if (!draw_trace::current || !draw_trace::bucket_details()) return;
        const auto id=draw_trace::current->id();
        std::fprintf(stderr,
            "[world-object-admission] route=%s source=%llu next=%llu serial=%llu lifetime=%llu instance=%llu resource=%llu decision=%s\n",
            id.route,draw_trace::number(id.source),draw_trace::number(id.next),draw_trace::number(id.serial),
            draw_trace::number(object.lifetime),draw_trace::number(object.instance),draw_trace::number(object.resource),why);
    };
    if (admission.skip) {skipped("material_skip");return;}
    const auto access=scene_attachment_writes(setup);
    if (!access.any()) {skipped("no_attachment_write");return;}
    SceneBatch target{};
    target.width=draw.width;target.height=draw.height;
    target.color_format=setup[3];target.depth_format=setup[6];
    target.maxy=int(setup[11]>>16); target.frame=object.frame;
    target.color_resource=draw.color_resource;target.depth_resource=draw.depth_resource;
    scene_bind_target(target);
    // A depth-only motion recipe can become a new source endpoint.
    // MotionPresenter requires that endpoint to own a disjoint color too.
    const auto fork_reason=access.color ? SceneForkReason::world_color : SceneForkReason::world_motion_depth;
    if ((access.color || LV.motion_capture) && !writable_scene(SC.gen.get(),fork_reason))
        throw std::runtime_error("World target lease allocation failed");
    SC.gen->surface_layout.color=access.color; SC.gen->surface_layout.depth=access.depth;
    invalidate_surface_versions(access.color,access.depth);
    const auto mesh=LV.world_resources.get({object.lifetime,object.resource,object.geometry->variant},object.geometry,
        [&] { return resident_mesh(object.geometry); });
    auto &parameters=previous==LV.world_states.end() ? LV.world_states.try_emplace(instance_key).first->second : previous->second;
    parameters.resource=object.resource;
    const bool same_image=[&] {
        if(!parameters.material)return false;
        const auto &image=parameters.material->replacement;
        return draw.replacement ? image && image->source==draw.replacement &&
            image->exact_alpha==(draw.replacement.image->format==3 && source_texture_has_alpha_test(setup)) : !image;
    }();
    const auto projection=scene_x_projection(SC.x_scale);
    const bool same_material=known_setup && same_image && parameters.material->native_image==draw.native_image &&
        parameters.material_projection==projection && parameters.material_mips==draw.mipmaps &&
        parameters.material_geometry==object.geometry && parameters.material_atlas_cell==object.atlas_cell &&
        parameters.static_texture==draw.static_texture;
    if (!same_material) {
        auto look=admission;
        look.sloped_depth=true; // source integer Z is evaluated after GPU projection
        std::array<std::uint32_t,kHwSetup> words{};
        std::ranges::copy(draw.setup,words.begin());
        words[1]=words[5]=words[22]=words[30]=words[35]=0; // attachment addresses do not belong to a material
        words[40]=look.alpha_out;
        words[49]=1;
        const auto modes=setup[7];
        const auto a=(modes>>12)&3u,b=(modes>>14)&3u,c=(modes>>16)&3u,d=(modes>>18)&3u;
        const bool source_rgb=!(setup[0]&8u) || (a<3u && b<3u && c<3u && d==0u &&
            (a==b || (c==2u && (setup[9]&255u)==0u)));
        const auto blend_source=mesh->byte_fog ? BlendSource::world_byte_fog : BlendSource::world;
        words[51]=native_attachment_blend(setup,look,blend_source);
        if (!words[51] && look.native_compose && setup[3]<=1 && !(setup[0]&128u)) {
            // Source-only color and whole-byte FBMSK can use the native
            // attachment mask independently of the depth path. CT24 never
            // writes physical alpha. CT32 RGB_ONLY conditionally preserves it.
            bool whole_bytes=true; unsigned channels=0;
            for (unsigned channel=0;channel<(setup[3] ? 3u : 4u);++channel) {
                const auto byte=(setup[4]>>(channel*8))&255u;
                whole_bytes &= byte==0 || byte==255;
                if (!byte) channels|=1u<<channel;
            }
            const unsigned alpha_test=(setup[0]&64u) ? modes&7u : 1u;
            const unsigned alpha_fail=(modes>>4)&3u;
            if (alpha_test==0u && alpha_fail==3u) channels&=7u;
            const bool conditional_alpha=alpha_test>1u && alpha_fail==3u && (channels&8u);
            if (!look.mask || (source_rgb && whole_bytes && !conditional_alpha)) {
                look.mask&=channels;
                words[51]=1;
            }
        }
        // ZB_ONLY writes depth on both alpha outcomes. With RGB as the only
        // writable color, failed samples can contribute zero through the
        // attachment blender while still emitting their exact integer depth.
        const bool replace_rgb=(source_rgb && (!look.native_compose || words[51]==1u)) ||
            (words[51]==2u && !look.blend);
        const bool preserve_rgb=words[51]>=2u && look.blend && look.dst==kOne && look.op!=1u;
        if (look.mask && !(look.mask&8u) && look.two_pass && ((modes>>4)&3u)==2u &&
            (replace_rgb || preserve_rgb)) {
            if (replace_rgb) {
                look.blend=true;look.src=kOne;look.dst=kInvSrcA;look.op=0;
                words[51]=1;
            }
            look.two_pass=false;
            words[51]|=8u; // shader emits a neutral RGB contribution on AFAIL
        }
        look.direct_color=look.native_compose && words[51]!=0;
        words[50]=projection;
        std::ranges::copy(draw.mipmaps,words.begin()+52);
        if(object.atlas_cell && !draw.mipmaps[0]) {
            const auto &cell=*object.atlas_cell;
            std::uint32_t bounds{};
            // Only the author-certified U cell is bounded; V keeps its sampler.
            if(native_sprite_sampling::atlas_u_bounds(words.data(),{cell[0],cell[1],cell[2],cell[3]},bounds))
                native_sprite_sampling::apply_atlas_u(words.data(),bounds);
        }
        if (object.geometry->topology==scene_source::WorldTopology::rectangle && (setup[0]&(2u|16u))==(2u|16u)) {
            const auto &a=object.geometry->vertices[0].uv,&b=object.geometry->vertices[1].uv;
            const native_sprite_sampling::Footprint footprint{
                {native_sprite_sampling::continuous_span(a[0],b[0]),native_sprite_sampling::continuous_span(a[1],b[1])},
                native_sprite_sampling::Chart::continuous_uv};
            footprint.apply(words.data());
        }
        if(draw.replacement) {
            std::ranges::copy(draw.replacement.descriptor,words.begin()+kHwReplacement);
            look.scene_rgba8=true;
        }
        if(object.geometry->topology==scene_source::WorldTopology::triangles ||
           object.geometry->topology==scene_source::WorldTopology::strip ||
           object.geometry->topology==scene_source::WorldTopology::fan) {
            std::array<std::uint32_t,kPrimWords> primitive{};
            if(draw.static_texture)primitive[1]=kSceneStaticTexture;
            const auto image=draw.replacement ? std::span<const std::uint32_t>(draw.replacement.descriptor) :
                std::span<const std::uint32_t>{};
            if(scene_material_af(words.data(),primitive.data(),image))words[41]|=1048576u;
        }
        std::optional<std::array<unsigned,4>> atlas_taps;
        const bool qmap=(object.resource&0xff00000000000000ull)==scene_source::field_qmap_resource &&
            object.source.version==scene_source::qmap_version &&
            (object.source.kind==scene_source::qmap_rectangle || object.source.kind==scene_source::qmap_quad);
        if (draw.native_image && draw.native_image->palette && !draw.replacement &&
            (qmap || object.atlas_cell) && object.geometry->count<=4 && !object.program &&
            !object.floor_plane_count) {
            const auto &first=object.geometry->vertices.front().uv;
            std::array<float,4> uv{first[0],first[1],first[0],first[1]};
            for (const auto &vertex:object.geometry->vertices) for (unsigned axis=0;axis<2;++axis) {
                uv[axis]=std::min(uv[axis],vertex.uv[axis]);
                uv[axis+2]=std::max(uv[axis+2],vertex.uv[axis]);
            }
            std::array<unsigned,4> taps{};
            if (native_sprite_sampling::atlas_opacity_taps(words.data(),uv,taps)) atlas_taps=taps;
        }
        const auto raster=pc_material::decode(words.data());
        std::optional<qmap_alpha_support::Chart> qmap_chart;
        if(qmap && object.source.kind==scene_source::qmap_quad && draw.native_image &&
           draw.native_image->levels==1 && draw.native_image->palette && !draw.replacement &&
           !object.program && !object.floor_plane_count &&
           object.geometry->topology==scene_source::WorldTopology::strip && object.geometry->count==4 &&
           qmap_alpha_support::zero_opacity_is_inert(raster)) {
            qmap_chart=qmap_alpha_support::authored_chart(words.data(),qmap_alpha_support::source_uv(*object.geometry));
        }
        // The UV chart belongs to the decoded image revision. The mapped XY
        // footprint also depends on this particular source geometry lease.
        const auto qmap_geometry=qmap_chart ? object.geometry : nullptr;
        if (!parameters.material || parameters.material->setup!=words || !same_image ||
            parameters.material->native_image!=draw.native_image || parameters.material->atlas_taps!=atlas_taps ||
            parameters.material->qmap_geometry!=qmap_geometry) {
            auto material=std::make_shared<WorldMaterial>();
            material->setup=words; material->look=look;
            material->authored=raster;
            material->atlas_taps=atlas_taps;
            material->qmap_chart=qmap_chart;
            material->qmap_geometry=qmap_geometry;
            if (!material->authored.pose_dependent())
                material->pc_plans[0].material=pc_material::compile(material->authored);
            material->native_image=draw.native_image;
            std::tie(material->buffer,material->setup_words)=resident_world_material(words);
            material->replacement=same_image ? parameters.material->replacement : resident_world_image(draw);
            parameters.material=std::move(material);
        }
        parameters.admission_look=admission;
        parameters.material_setup=draw.setup;
        parameters.material_mips=draw.mipmaps;
        parameters.material_geometry=object.geometry;
        parameters.material_atlas_cell=object.atlas_cell;
        parameters.material_projection=projection;
        parameters.static_texture=draw.static_texture;
    }
    std::shared_ptr<WorldInstance> instance;
    for(const auto &candidate:parameters.instances) if(candidate.use_count()==1) {
        instance=candidate;
        break;
    }
    // Copy the selected lease before compacting: it then has two owners and
    // survives while every other expired publication releases its resources.
    std::erase_if(parameters.instances,[](const auto &candidate) { return candidate.use_count()==1; });
    if(!instance) {
        instance=std::make_shared<WorldInstance>();
        parameters.instances.push_back(instance);
    }
    reset_world_preparation(*instance);
    instance->source=draw; instance->mesh=mesh; instance->material=parameters.material;
#ifdef _WIN32
    // The resolved player pose carries the render owner's immutable source token
    // through delayed encoding. Reset it on reuse of pooled instances.
    const auto actor_class=object.resource>>32;
    const auto source=(actor_class==0x41435452 || actor_class==0x41435453) &&
        std::uint32_t(object.resource)==0xd0ad50 ? ps2::renderer::input_source_frame() : 0;
    instance->player_qa_source=source && at1_input_response::includes(source) ? source : 0;
#endif
    // Decoding belongs to this draw's immutable image lease. A
    // reused untextured/replacement pose must not retain its previous texels.
    instance->texture.reset();
    instance->source_pc_proof.reset();
    instance->sampled_uniform={};
    instance->sampled_program_uniform={};
    instance->state=world_uniform(draw,*SC.gen,*mesh);
    if (instance->state.floor_info[0]) {
        instance->uniform={}; // clipped corners and their draw offsets are prepared together
    } else {
        if (!parameters.uniform || parameters.state!=instance->state) {
            parameters.resource=object.resource;parameters.state=instance->state;
            parameters.uniform=upload_world_parameters(parameters.state);
        }
        instance->uniform=parameters.uniform;
    }
    instance->program_state=world_model_uniform(object);
    if(object.program) {
        // A queued native UV dependency resolves before this node is encoded.
        // Its final numeric lease participates in the original uniform key;
        // do not upload an intermediate unbound model state first.
        if(!object.program->uv && (!parameters.program_uniform || parameters.program_state!=instance->program_state)) {
            parameters.program_state=instance->program_state;
            parameters.program_uniform=upload_world_model(parameters.program_state);
        }
        instance->program_uniform=parameters.program_uniform;
    } else {
        if(!field_model_parameters)field_model_parameters=upload_world_model({});
        instance->program_uniform=field_model_parameters;
    }
    const std::array<std::uint32_t,4> chart{SC.width,SC.height,SC.logical_w,SC.logical_h};
    if (!same_material || parameters.scissor_chart!=chart) {
        scene_physical_scissor(setup,parameters.scissor.data());
        parameters.scissor_chart=chart;
    }
    instance->scissor=parameters.scissor;
    if (!instance->scissor[2] || !instance->scissor[3]) {skipped("empty_scissor");return;}
    auto &op=push_op(LOp::World,SC.gen.get());
    op.world=instance;
    op.surface_layout.color=access.color; op.surface_layout.depth=access.depth;
    if (access.color) pointer_color_write(*op.g,object.frame);
    op.motion_marked=op.motion_owner_written=true;
    op.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
    op.g->last_motion_op=LV.ops.size();
    if (access.color && (object.resource&0xff00000000000000ull)==scene_source::field_qmap_resource &&
        object.source.version==scene_source::qmap_version)
        op.g->encounter_field=object.source.camera.generation;
    SC.triangles+=mesh->count/3;
}

namespace {
struct DialogueCapture {
    at1::dialogue_scene::Ticket ticket;
    std::uint64_t bank{};
    std::size_t first{}, first_run{}, first_vertex{};
    std::size_t actor_tip_first{};
    unsigned actor_tips{};
} scene_dialogue;
}
void scene_batch(const SceneBatch &b, bool mipmapped) {
    using namespace live;
    PortraitIntake portraits{b.portraits,0,b.portrait_ordinals_valid};
    PartyIntake party{b.party,b.party_ordinals_valid};
    if(!b.prim_count) return;
    if(!SC.on || !b.prims || b.materials.empty() || !b.width || !b.height ||
       (b.color_format!=0 && b.color_format!=1 && b.color_format!=2 && b.color_format!=0x0au &&
        b.color_format!=0x30u && b.color_format!=0x31u && b.color_format!=0x32u && b.color_format!=0x3au))
        throw std::runtime_error("Native draw has an invalid target or unavailable renderer");
    const auto source_access=scene_batch_writes(b);
    if(!source_access.valid) throw std::runtime_error("Native draw has an invalid primitive setup");
    const bool ordinary=b.portraits.empty() && b.party.empty();
    const bool capture_snapshot_gate=snapshot_census_enabled();
    const auto effects=ordinary ? source_access : SceneWrites{true,b.zwrite,source_access.needs_depth};
    if(!effects.any()) return;
    const auto refuse=[&](const char *reason) {
        if(b.wide_only && b.audit_wide) scene_audit_wide_refusal(WideRefusal::scene,reason,b.frame,LV.at,
            {b.color_resource,b.depth_resource,b.color_format,b.depth_format,b.width,b.height});
        scene_refuse(reason);
        throw std::runtime_error(std::string("Native draw could not be recorded: ")+reason);
    };
    scene_bind_target(b);
    const bool backdrop=ordinary && !b.wide_only &&
        !mipmapped && std::ranges::none_of(b.materials, [](const auto &material) { return bool(material.replacement); }) &&
        scene_full_ct32_backdrop(*SC.gen,b.prims,b.materials[b.prims[0]].raster.data());

    // Stage an ordinary preserving fork first: intake can still roll back
    // the entire batch, including the solid draw, on any subsequent refusal.
    const auto fork_at=LV.ops.size();
    const bool auxiliary_fork=b.wide_only || !b.pointer_parts.empty();
    const bool color_fork=effects.color || LV.motion_capture || auxiliary_fork;
    const auto fork_reason=effects.color ? SceneForkReason::raster_color :
        auxiliary_fork ? SceneForkReason::raster_auxiliary : SceneForkReason::raster_motion_depth;
    if(color_fork && !writable_scene(SC.gen.get(),fork_reason,b.trace_display_bank ? b.input_source : 0)) {
        refuse("sealed color allocation");return;
    }
    if (effects.color) pointer_color_write(*SC.gen,b.input_source);
    const bool detach_backdrop=backdrop && LV.ops.size()!=fork_at;
    SC.gen->surface_layout.color=effects.color;
    SC.gen->surface_layout.depth=effects.depth;
    invalidate_surface_versions(effects.color,effects.depth);
    const auto full_clear=[&](const std::uint32_t *r,const std::uint32_t *s,const Look &l) {
        const auto color_mask=b.color_format==1 ? 7u : 15u;
        return !l.native_compose && (r[1]&3u)==1 && !(s[0]&(2u|4u|8u|64u)) && l.ztest==0 &&
            !(s[7]&(2u<<28)) && l.mask==color_mask && !(s[10]&65535u) && !(s[11]&65535u) &&
            (s[10]>>16)>=SC.logical_w-1 && (s[11]>>16)>=SC.logical_h-1 &&
            f(r[4])<=0 && f(r[5])<=0 && f(r[4])+f(r[6])>=SC.logical_w && f(r[5])+f(r[7])>=SC.logical_h;
    };
    bool opened=false;
    const std::uint32_t first=0;
    const auto v0 = LV.vertices.size(), s0 = LV.setups.size(), r0 = LV.runs.size(), o0 = LV.ops.size();
    const auto fail = [&](const char *why) {
        LV.vertices.resize(v0); LV.setups.resize(s0); LV.material_sources.resize(s0/kHwSetup);
        LV.runs.resize(r0); LV.ops.resize(o0);
        refuse(why);
    };
    std::size_t pending = r0;
    bool pending_backdrop = false, pending_color_overwrite=false, pending_rgb_overwrite=false;
    std::size_t backdrop_at=~std::size_t(0);
    const auto emit = [&](bool snapshot, Gen *bank = nullptr,
                          const ::at1::display_resources::RasterLease &capture={}) {
        if (pending == LV.runs.size()) return;
        LOp &o = push_op(LOp::Draw, SC.gen.get());
        o.destination_snapshot=std::any_of(LV.runs.begin()+pending,LV.runs.end(),
            [](const Run &run) {
                const auto si=LV.vertices[run.first_vertex].si&0x3fffffffu;
                return run.look.native_compose &&
                    (scene_copy_exact_depth(run.look) || !LV.setups[std::size_t(si)*kHwSetup+51]);
            });
        o.clear = opened;
        o.backdrop = pending_backdrop;
        o.full_color_overwrite=pending_color_overwrite;
        o.full_rgb_overwrite=pending_rgb_overwrite;
        // Only the one actual constant-color draw with proven full RGBA
        // coverage and Z=0 can stand for a native attachment clear. Never
        // reinterpret positions, materials or arbitrary GIF/GS primitives.
        // The backdrop specialization may use the native composition shader
        // without a destination read (`w[51]`), so its pipeline tag is not a
        // reason to reject this independently certified overwrite.
        if (o.motion_epoch && pending_backdrop && !snapshot && !bank &&
            LV.runs.size()==pending+1 && LV.runs[pending].shapes==1 && !b.prims[24]) {
            const auto color=b.prims[13];
            o.motion_clear={{std::uint8_t(color),std::uint8_t(color>>8),std::uint8_t(color>>16),std::uint8_t(color>>24)}};
            o.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
        }
        if (pending_backdrop) backdrop_at=LV.ops.size()-1;
        o.src = snapshot ? SC.gen.get() : bank;
        o.src_frozen = snapshot;
        o.sampled_color = capture;

        o.run_first = static_cast<std::uint32_t>(pending);
        o.run_count = static_cast<std::uint32_t>(LV.runs.size() - pending);
        pending = LV.runs.size(); opened = false;
        pending_backdrop = pending_color_overwrite = pending_rgb_overwrite = false;
    };
    std::uint32_t rgba8_draws = 0;
    bool color_initialized = !opened;
    std::bitset<at1::presented_geometry::parts_capacity> pointer_recorded;
    const std::uint32_t *last_classified_setup = nullptr;
    Look classified;
    for (std::uint32_t i = first; i < b.prim_count; ++i) {
        const auto *portrait = portraits.at(i);
        const auto *part = party.at(i);
        const auto *r = b.prims + i * kPrimWords;
        const auto &material = b.materials[r[0]];
        const auto *s = material.raster.data();
        const auto &owned_image = material.image;
        const auto surface_source = !owned_image ? material.surface : 0;
        const auto &band=material.raster_band;
        if(band && (!band.valid() || !*band.raster || band.raster->color==SC.gen->color ||
           band.raster->logical_w!=::at1::backdrop::width || band.raster->logical_h!=::at1::backdrop::height ||
           owned_image || surface_source || material.replacement ||
           s[SceneRasterState::texture_psm]!=1 || (s[0]&(2u|16u))!=(2u|16u) || (r[1]&255u)!=1))
            return fail("invalid captured backdrop band");
        const bool backdrop_draw = i==0 && backdrop;
        // A draw with no physical samples cannot read or write the native
        // attachments. Refuse only a material that could affect the picture.
        std::uint32_t sc[4];
        scene_physical_scissor(s,sc);
        if (!sc[2] || !sc[3]) continue;
        SC.culprit[0] = r[1]; SC.culprit[1] = s[0]; SC.culprit[2] = s[7];
        SC.culprit[3] = s[15]; SC.culprit[4] = s[14]; SC.culprit[5] = b.prim_count;
        // A proven non-writer needs no texture, depth attachment, pipeline or
        // replacement even when its effective material is supported.
        if (ordinary && scene_no_attachment_write(s)) continue;
        if (s != last_classified_setup) {
            const auto &replacement=material.replacement;
            if(replacement && ((s[0]&2u)==0 || !scene_replacement_payload(replacement)))
                return fail("replacement image bounds or format");
            classified = classify(s, decodable_of(s));
            last_classified_setup = s;
        }
        // Reuse the source setup result and keep per-shape changes local.
        Look l = classified;
        if (!l.ok) return fail(l.why);
        if (l.skip) continue;
        const auto &replacement=material.replacement;
        const auto rgba8=replacement ? std::span<const std::uint32_t>(replacement.descriptor) :
            std::span<const std::uint32_t>{};
        l.scene_rgba8=bool(replacement);
        if (!scene_discrete_shape_ok(s,r)) return fail("invalid discrete primitive");
        const bool triangle = (r[1] & 3u) == 0;
        const auto primitive_kind=r[1]&255u;
        l.sloped_depth=(s[0]&512u) && (s[6]==0x30u || r[24]>s[23] ||
            (triangle && (f(r[25])!=0 || f(r[26])!=0)) || (primitive_kind==2 && f(r[25])!=0));
        if ((l.ztest || l.zwrite) && (!SC.depth || !SC.gen->depth_owner ||
            SC.gen->depth_owner->resource!=b.depth_resource)) return fail("unowned depth");
        std::int32_t feedback_offset[2]{};
        std::uint32_t feedback_phase[2]{};
        Gen *native_source=owned_image ? nullptr : scene_native_source(s,!rgba8.empty(),surface_source);
        if(surface_source && rgba8.empty() && !native_source) {
            const auto reason="native surface source unavailable (texture surface="+std::to_string(surface_source)+
                ", sampler format="+std::to_string(s[SceneRasterState::texture_psm])+
                ", target surface="+std::to_string(b.color_resource)+
                ", source frame="+std::to_string(b.input_source)+")";
            return fail(reason.c_str());
        }
        const bool charted_source=native_source!=nullptr;
        const bool feedback = charted_source && native_source==SC.gen.get();
        Gen *bank_copy = charted_source && !feedback ? native_source : nullptr;
        bool physical_bank_copy=false;
        // A full CT24 identity copy preserves every physical texel, including
        // the wide side bands. General UV sampling maps into the source chart.
        if (!owned_image && !feedback && (r[1]&~hw::kSceneRenderedTexture)==1 && (s[0] & (2u|16u)) == (2u|16u) &&
            s[14] == 1 && surface_source && surface_source!=SC.gen->color_resource) {
            const scene_bank_copy::Chart chart{SC.logical_w, SC.logical_h, SC.width, SC.height, SC.widescreen,SC.x_scale};
            DeferredScene *best = nullptr;
            for (auto *retained : retained_scenes()) {
                if (!retained->owned() || !retained->non_movie_source || !retained->gen ||
                    (native_source && native_source!=retained->gen.get()) ||
                    retained->gen.get() == SC.gen.get() ||
                    retained->color_format != s[14] || retained->gen->w != int(SC.width) || retained->gen->h != int(SC.height)) continue;
                const auto &g=*retained->gen;
                const scene_bank_copy::Chart source_chart{g.logical_w,g.logical_h,unsigned(g.w),unsigned(g.h),g.widescreen,g.x_scale};
                const scene_bank_copy::Source owned{retained->color_format, source_chart, true,
                    surface_source!=SC.gen->color_resource,surface_source};
                if (!scene_bank_copy::plan(r,s,chart,owned,color_initialized,mipmapped,!rgba8.empty(),
                    hw::kSceneRenderedTexture,l.native_compose || (s[0]&8u),SC.gen->color_resource).admit) continue;
                if (!best || retained->boundary > best->boundary) best = retained;
            }
            // This exact source is read at LV.at, before any later reuse of
            // its texture; same-submit rendering is already GPU-ordered.
            if (best) {bank_copy=best->gen.get();physical_bank_copy=true;}
        }
        std::array<std::uint32_t,2> surface_cells{};
        const bool surface_cell_centers=surface_source && charted_source && !physical_bank_copy &&
            !mipmapped && !(s[0]&16384u) && native_sprite_sampling::unit_texel_centers(s,r,surface_cells);
        std::array<std::uint32_t,2> sprite_bounds{};
        const unsigned static_sprite_scale = feedback ? 0u :
            scene_static_sprite_scale(s,r,l.scene_rgba8,sprite_bounds);
        // Self-feedback observes the preceding ordered write to the source.
        if (scene_overbright_source_over(s, r, l)) use_gs_source_over(l);
        // Integer Z and integer color are independent dependencies. A
        // material which writes source color and has only whole-byte masks
        // can keep masked lanes in the actual native color attachment.
        // No destination image is needed merely because Z is exact.
        // Placement belongs to the individual record, even when its batch also carries HUD members.
        const bool fixed_placement=!portrait && !part && !b.wide_only && !feedback && !bank_copy;
        const bool plain_material=fixed_placement && !l.scene_rgba8;
        const bool flat_source_z=(triangle && f(r[25])==0.f && f(r[26])==0.f) || primitive_kind==1;
        const bool compare_candidate=plain_material && l.native_compose && l.ztest && flat_source_z;
        const bool flat_z32=compare_candidate && s[6]==0x30u && s[23]==~0u && r[24]<0xffffffu;
        // A depth writer must already output sample_depth explicitly. A
        // read-only compare may use it without altering any stored Z.
        const bool flat_z16s=compare_candidate && s[6]==0x3au && s[23]==0xffffu && (l.sloped_depth || !l.zwrite);
        // No color output can affect Z; DATE is the only destination
        // color test that remains when every channel is masked.
        bool depth_snapshot_only=plain_material && l.native_compose && !l.mask && !(s[0]&128u);
        const auto modes=s[7];
        const auto a=(modes>>12)&3u,b_op=(modes>>14)&3u,c=(modes>>16)&3u,d=(modes>>18)&3u;
        // Every vertex of an untextured rectangle uses the second endpoint's
        // alpha. The ordinary source-over equation reduces to Cs at 0x80.
        const bool unit_source_over=primitive_kind==1 && !(s[0]&2u) && (r[13]>>24)==128u &&
            ((modes>>12)&0x3ffu)==0x44u;
        const bool source_rgb=!(s[0]&8u) || unit_source_over ||
            (a<3u && b_op<3u && c<3u && d==0u && (a==b_op || (c==2u && (s[9]&255u)==0u)));
        if (plain_material && l.native_compose && !(s[0]&128u) && source_rgb) {
            // CT24 preserves physical alpha with its attachment write mask.
            // Alpha-tested CT32 can still preserve alpha within the shader.
            const bool ct32=s[3]==0u && !(s[0]&(64u|65536u));
            const bool ct24=s[3]==1u && !force_snapshot_z();
            if (ct32 || ct24) {
                unsigned channels=0;
                bool whole_bytes=true;
                for (unsigned i=0;i<(ct32 ? 4u : 3u);++i) {
                    const auto lane=(s[4]>>(i*8))&255u;
                    whole_bytes &= lane==0u || lane==255u;
                    if (!lane) channels|=1u<<i;
                }
                if (whole_bytes) { l.mask &= channels; depth_snapshot_only=true; }
            } else if ((s[3]==2u || s[3]==10u) && !force_snapshot_z()) {
                // Both packed color formats retain only these mask bits.
                // RGB_ONLY may preserve the packed alpha bit, and DIMX
                // currently uses the snapshot extent as its physical chart.
                const bool keep_alpha=(s[0]&64u) && (modes&7u)!=1u && (modes&0x30u)==0x30u;
                if (!(s[4]&0x80f8f8f8u) && !keep_alpha && !(s[0]&65536u))
                    depth_snapshot_only=true;
            }
        }
        const unsigned attachment_color=plain_material && (triangle || primitive_kind==1) && !force_snapshot_z()
            ? native_attachment_blend(s,l) : 0;
        depth_snapshot_only |= attachment_color!=0;
        // Integer color composition is not itself a read dependency. The
        // attachment mask above can eliminate old RGBA while ZTST=ALWAYS needs
        // no exact-depth snapshot. Do not split their render pass with an
        // empty Copy operation; their ordered writes stay in the attachment.
        const bool copy_destination = l.gs_source_over || (l.native_compose && !backdrop_draw &&
            (!depth_snapshot_only || scene_copy_exact_depth(l)));
        const bool snapshot = feedback || copy_destination;
        if (bank_copy) emit(false); // unlike self feedback, no copy needed

        if (!pipelines_ok(l, {b.frame, LV.at, i, r[0], b.color_resource})) return fail("pipeline unavailable");

        if (!sc[2] || !sc[3]) continue;
        const bool full_surface = (r[1]&3u)==1 && scene_full_x_scissor(s[10]) &&
            !(s[11]&65535u) && (s[11]>>16)>=SC.logical_h-1 &&
            f(r[4])<=0 && f(r[5])<=0 && f(r[4])+f(r[6])>=SC.logical_w && f(r[5])+f(r[7])>=SC.logical_h &&
            (feedback || bank_copy || !(s[0]&(2u|4u)));
        const bool overwrite = full_clear(r, s, l);
        if (overwrite) { scene_portrait_discard(PortraitDiscard::Current); scene_party.discard_unfinished_picture(); }
        // The authenticated portrait/stone packets set PRIM.ABE. Their
        // color-only CT24 source-over also owns an ordered destination copy.
        const bool portrait_source_over=(s[0]&(2u|8u|16u|128u|1024u))==(2u|8u|16u) &&
            s[3]==1u && !(s[4]&0xffffffu) && ((s[7]>>12)&0xffu)==0x44u && !l.zwrite && !l.storage_depth;
        const bool portrait_material=portrait_source_over || (!l.native_compose && !(s[0]&8u));
        const auto dx = portrait && portrait_material && SC.widescreen && SC.x_scale<::at1::camera::classic_x_scale &&
            SC.logical_w==640 && !feedback && !bank_copy && !full_surface &&
            scene_full_x_scissor(s[10]) && (r[1]&255u)==1 && f(r[6])>0 && f(r[7])>0 &&
            std::isfinite(f(r[4])+f(r[6])) && std::isfinite(f(r[5])+f(r[7]))
            ? portrait_shift(portrait->source.family,SC.gen->logical_w,SC.gen->x_scale) : 0.f;
        PortraitPiece shifted;

        const auto destination_snapshot_failure = [&]() -> const char * {
            const char *failure=nullptr;
            scene_shadow(*SC.gen,true,&failure);
            return failure;
        };
        if (snapshot) {
            std::uint32_t destination[4]{};
            if (!l.native_compose && !scene_primitive_destination(r,full_surface,sc,destination)) {
                if (!dx) continue;
                std::fill_n(destination,4,0u);
            }
            if (dx && !l.native_compose) {
                std::uint32_t moved[4];
                if (scene_sprite_destination(r,false,sc,moved,dx))
                    std::copy_n(moved,4,shifted.copy_rect.begin());
            }
            if (copy_destination && !l.native_compose)
                if (const auto why = destination_snapshot_failure()) return fail(why);
            emit(false); // all earlier draws must execute before the snapshot
            if (feedback) {
                make_source_snapshot(*SC.gen);
                if(!SC.gen->source_snapshot_view) return fail("native source snapshot allocation");
                auto &source_copy=push_op(LOp::SourceCopy,SC.gen.get());
                source_copy.rect[0]=source_copy.rect[1]=0;
                source_copy.rect[2]=SC.width;source_copy.rect[3]=SC.height;
            }
            if (copy_destination && !l.native_compose) {
                shifted.copy = LV.ops.size();
                LOp &copy = push_op(LOp::Copy, SC.gen.get());
                copy.copy_exact_depth = scene_copy_exact_depth(l);
                std::memcpy(copy.rect,destination,sizeof destination);
            }
            // Pure feedback binds the frozen source and reads live hardware Z;
            // it does not need either of the separate destination planes.
        }
        const bool indexed_sprite = scene_indexed_point_sprite(s, r, false);
        const bool atlas_bounds = indexed_sprite && !l.scene_rgba8;
        // A full-page replacement preserves each guest texel's identity (but
        // has more samples per texel). Cropped/transformed replacements do not
        // share that contract and use the declared source sampling policy.
        const auto tw = s[15]&255u, th = s[15]>>8;
        const bool replacement_bounds = indexed_sprite && !rgba8.empty() &&
            !rgba8[2] && !rgba8[3] && tw <= 11 && th <= 11 &&
            rgba8[4] == (1u<<tw) && rgba8[5] == (1u<<th);
        std::array<std::int32_t,2> cell_offset{};
        unsigned cell_mirror_axes=0;
        const bool point_cells=!l.scene_rgba8 && !full_surface &&
            native_sprite_sampling::point_cells(s,r,sprite_bounds,cell_offset,cell_mirror_axes);
        // Integer depth origins and sampling charts are primitive-local.
        const auto si=static_cast<std::uint32_t>(LV.setups.size()/kHwSetup);
        LV.setups.resize(LV.setups.size()+kHwSetup,0);
        LV.material_sources.emplace_back();
        if(replacement)LV.material_sources.back()=replacement.image;
        else if(owned_image)LV.material_sources.back()=owned_image;
        auto *w = LV.setups.data() + std::size_t(si) * kHwSetup;
        std::memcpy(w, s, kSetupWords * 4);
        w[40] = l.alpha_out ? 1u : 0u;
        w[48]=r[24];
        w[49]=l.sloped_depth;
        w[50]=scene_x_projection(SC.x_scale);
        w[51]=attachment_color ? attachment_color : unsigned(backdrop_draw || depth_snapshot_only);
        w[52] = material.mip_policy;
        if(replacement)std::ranges::copy(replacement.descriptor,w+kHwReplacement);
        if (band) {
            w[41]=4194304u;
            w[44]=band.top;
            w[45]=band.padding;
            w[46]=scene_x_projection(band.raster->x_scale);
            w[47]=band.raster->scale;
        } else if (charted_source && !physical_bank_copy) {
            w[41]=4096u;
            if(surface_source && scene_surface_only_source(s,r,*native_source,mipmapped,
                surface_cell_centers ? &surface_cells : nullptr))w[41]|=kSurfaceOnlySource;
            w[44]=native_source->logical_w;
            w[45]=native_source->logical_h;
            w[46]=scene_x_projection(native_source->x_scale);
            w[47]=native_source->surface_layout.color_format;
        } else if (feedback || bank_copy) {
            w[41] = 8u; // exact physical sample from an ordered native color view
            w[44] = static_cast<std::uint32_t>(feedback_offset[0]);
            w[45] = static_cast<std::uint32_t>(feedback_offset[1]);
            w[46] = feedback_phase[0]; // exact bilinear X phase / 256
            w[47] = feedback_phase[1]; // exact bilinear Y phase / 256
        } else if (material.sample_u) {
            using namespace native_sprite_sampling;
            const auto upper_center=(material.sample_u>>16)-1u;
            const auto centers=(material.sample_u&65535u)|(upper_center<<16);
            // The producer only supplies this chart for V at or above its
            // first possible texel center. Keep the existing V sampling.
            Footprint{{centers,0xffff0000u},Chart::linear_centers}.apply(w);
        } else if (point_cells || atlas_bounds) {
            using namespace native_sprite_sampling;
            Footprint footprint;
            if(point_cells) {
                footprint={sprite_bounds,Chart::source_cells,cell_offset,cell_mirror_axes};
            } else {
                footprint.bounds={point_span(f(r[4]),f(r[6]),f(r[15]),f(r[18])),
                                  point_span(f(r[5]),f(r[7]),f(r[16]),f(r[19]))};
            }
            footprint.apply(w,SC.width);
        } else if (static_sprite_scale && (static_sprite_scale==1 || !mipmapped)) {
            using namespace native_sprite_sampling;
            Footprint footprint{sprite_bounds,Chart::linear_centers};
            if (!(s[0]&16384u) && !mipmapped) {
                footprint.chart=Chart::source_cells;footprint.scale=static_sprite_scale;
                for(unsigned axis=0;axis<2;++axis) {
                    const auto start=f(r[4+axis]),end=start+f(r[6+axis]);
                    const bool reverse=(f(r[18+axis])<f(r[15+axis]))!=(end<start);
                    if(reverse)footprint.mirror_axes|=1u<<axis;
                    const auto origin=static_cast<std::int32_t>(std::min(start,end));
                    const auto bound=static_cast<std::int32_t>((reverse ? sprite_bounds[axis]>>16 : sprite_bounds[axis]&65535u)*static_sprite_scale);
                    footprint.offset[axis]=reverse ? bound+origin : bound-origin;
                }
            }
            footprint.apply(w,SC.width);
        } else if (replacement_bounds) {
            using namespace native_sprite_sampling;
            const Footprint footprint{{point_span(f(r[4]),f(r[6]),f(r[15]),f(r[18])),
                                       point_span(f(r[5]),f(r[7]),f(r[16]),f(r[19]))},Chart::replacement_samples};
            footprint.apply(w);
        }
        if (LV.runs.size() == pending || !(LV.runs.back().look == l) ||
            (LV.vertices[LV.runs.back().first_vertex].si&0x3fffffffu)!=si ||
            std::memcmp(LV.runs.back().scissor, sc, sizeof sc)) {
            Run &run = LV.runs.emplace_back();
            run.first_vertex = static_cast<std::uint32_t>(LV.vertices.size());
            run.look = l;
            std::memcpy(run.scissor, sc, sizeof sc);
        }
        const auto vertex_begin = LV.vertices.size();
        if ((r[1] & 255u) >= 2) {
            scene_discrete_shape_vertices(r, si, l.sloped_depth);
        }
        else {
            const auto comparison = s[7] & 7u;
            const bool varying_test_alpha = triangle && (s[0] & 64u) && comparison > 1 &&
                (((r[12] ^ r[13]) | (r[12] ^ r[14])) & 0xff000000u);
            constexpr auto kTruncateTestAlpha = 0x40000000u; // hwdraw.wgsl vertex flag
            constexpr auto kMaterialAf = 0x80000000u;
            scene_shape_vertices(r, si | (varying_test_alpha ? kTruncateTestAlpha : 0u) |
                (!feedback && scene_material_af(s,r,rgba8) ? kMaterialAf : 0u),l.sloped_depth);
        }
        if(surface_cell_centers) {
            // These authored UVs name the original integer sample centers.
            // Move their edge field by half a logical cell before modern
            // center sampling. Keep the native image's physical detail instead
            // of quantizing the source back to one texel per guest cell.
            const float du=.5f*(f(r[18])-f(r[15]))/f(r[6]);
            const float dv=.5f*(f(r[19])-f(r[16]))/f(r[7]);
            for(auto at=vertex_begin;at<LV.vertices.size();++at) {
                LV.vertices[at].s-=du;LV.vertices[at].t-=dv;
            }
        }
        if (LV.vertices.size()==vertex_begin) {
            LV.runs.pop_back();
            LV.setups.resize(std::size_t(si)*kHwSetup);
            LV.material_sources.resize(si);
            continue;
        }
        if (SC.x_scale!=::at1::camera::classic_x_scale && !full_surface) {
            for (auto at=vertex_begin; at<LV.vertices.size(); ++at) LV.vertices[at].x=scene_project_x(LV.vertices[at].x);
        }
        if ((feedback || bank_copy) && primitive_kind==1) scene_feedback_target_edges(vertex_begin,r,full_surface);
        if ((r[1]&255u)>=2) scene_discrete_target_edges(vertex_begin,SC.width,SC.height,SC.logical_w,SC.logical_h);
        if (l.native_compose && !backdrop_draw) {
            // These are the vertices the shader actually consumes: display
            // projection and GS-cell edge adjustments have already run.
            // Compute both axes in one walk, scaling just the extrema.
            float lo[]{LV.vertices[vertex_begin].x, LV.vertices[vertex_begin].y};
            float hi[]{lo[0], lo[1]};
            bool finite = true;
            for (auto v = vertex_begin; v < LV.vertices.size(); ++v) {
                const auto &p = LV.vertices[v];
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) { finite = false; break; }
                lo[0] = std::min(lo[0], p.x); hi[0] = std::max(hi[0], p.x);
                lo[1] = std::min(lo[1], p.y); hi[1] = std::max(hi[1], p.y);
            }
            std::uint32_t rect[4]{sc[0], sc[1], sc[2], sc[3]};
            bool empty = false, clipped = false;
            const double scale[]{double(SC.width)/SC.logical_w, double(SC.height)/SC.logical_h};
            const auto covered_axis=[&](float min,float max,unsigned axis) {
                // Keep one physical pixel for GPU transform and raster rounding.
                const auto lo_px=std::floor(min*scale[axis])-1.0;
                const auto hi_px=std::ceil(max*scale[axis])+1.0;
                const auto start=std::max(double(sc[axis]),lo_px);
                const auto end=std::min(double(sc[axis])+sc[axis+2],hi_px);
                return std::tuple{start,end,start!=lo_px || end!=hi_px};
            };
            if (finite) {
                for (unsigned axis = 0; axis < 2; ++axis) {
                    const auto [start,end,axis_clipped]=covered_axis(lo[axis],hi[axis],axis);
                    clipped |= axis_clipped;
                    if (end <= start) { empty = true; break; }
                    rect[axis] = std::uint32_t(start);
                    rect[axis+2] = std::uint32_t(end-start);
                }
            }
            // The boxes can overlap even when a triangle misses a scissor
            // corner. Test SAT's triangle-edge axes only for clipped
            // triangles: the rectangle axes were checked above.
            if (clipped && !empty && finite && LV.vertices.size()-vertex_begin == 3) {
                const auto *v = LV.vertices.data()+vertex_begin;
                const auto cross = [](const Vtx &a, const Vtx &b, double x, double y) {
                    return (double(b.x)-a.x)*(y-a.y) - (double(b.y)-a.y)*(x-a.x);
                };
                const auto winding = cross(v[0],v[1],v[2].x,v[2].y);
                if (winding != 0) {
                    // Expand the scissor rather than shrink the triangle;
                    // preserve the same physical raster rounding allowance.
                    const double left = (double(sc[0])-1.0)/scale[0], right = (double(sc[0])+sc[2]+1.0)/scale[0];
                    const double top = (double(sc[1])-1.0)/scale[1], bottom = (double(sc[1])+sc[3]+1.0)/scale[1];
                    for (unsigned i = 0; i < 3; ++i) {
                        const auto &a = v[i], &z = v[(i+1)%3];
                        const double x = ((z.y > a.y) == (winding > 0)) ? left : right;
                        const double y = ((z.x > a.x) == (winding > 0)) ? bottom : top;
                        const auto farthest = cross(a,z,x,y);
                        if (winding > 0 ? farthest < 0 : farthest > 0) { empty = true; break; }
                    }
                }
            }
            if (empty && !dx) {
                LV.vertices.resize(vertex_begin);
                LV.runs.pop_back();
                LV.setups.resize(std::size_t(si)*kHwSetup);
                LV.material_sources.resize(si);
                continue;
            }
            // Publication follows the preceding ordered draws and optional
            // frozen source, but precedes this draw. Each required plane uses
            // the same physical rectangle at the unchanged destination origin.
            if (copy_destination) {
                if (!depth_snapshot_only)
                    if (const auto why = destination_snapshot_failure()) return fail(why);
                if (dx) {
                    shifted.copy=LV.ops.size();
                    const auto [left,right,clipped_x]=covered_axis(lo[0]+dx,hi[0]+dx,0);
                    const auto [top,bottom,clipped_y]=covered_axis(lo[1],hi[1],1);
                    if (left<right && top<bottom)
                        shifted.copy_rect={std::uint32_t(left),std::uint32_t(top),
                            std::uint32_t(right-left),std::uint32_t(bottom-top)};
                }
                auto &copy = push_op(LOp::Copy, SC.gen.get());
                copy.copy_exact_depth = scene_copy_exact_depth(l);
                copy.copy_color = !depth_snapshot_only;
                LV.runs.back().flat_z_compare_mask=finite ? flat_z32 ? ~0u : flat_z16s ? 0xffffu : 0u : 0u;
                LV.runs.back().flat_zero_depth=finite && compare_candidate && l.ztest==1 && r[24]==0;
                // Re-emitting a previous plane from this copy is legal only
                // with one physical sample owner per shape, not discrete cells
                // or effect geometry expanded into an arbitrary triangle list.
                if (l.two_pass && finite && !l.storage_depth && !l.pabe_pass && !l.alpha_two &&
                    copy.copy_color && copy.copy_exact_depth &&
                    ((triangle && LV.vertices.size()-vertex_begin==3) ||
                     (primitive_kind==1 && LV.vertices.size()-vertex_begin==6)))
                    LV.runs.back().snapshot_afail=(s[7]>>4)&3u;
                copy.snapshot_shape = fixed_placement && (triangle || primitive_kind==1);
                if (capture_snapshot_gate) {
                    // Batch portraits, batch party, wide-only, feedback, bank,
                    // replacement, this portrait, this party, forced snapshot.
                    const unsigned gate=unsigned(!b.portraits.empty()) | (unsigned(!b.party.empty())<<1) |
                        (unsigned(b.wide_only)<<2) | (unsigned(feedback)<<3) | (unsigned(bank_copy!=nullptr)<<4) |
                        (unsigned(l.scene_rgba8)<<5) | (unsigned(portrait!=nullptr)<<6) |
                        (unsigned(part!=nullptr)<<7) | (unsigned(force_snapshot_z())<<8);
                    copy.snapshot_probe=static_cast<std::uint16_t>(primitive_kind | (gate<<2));
                }
                if (!empty) std::copy_n(rect,4,copy.rect);
            }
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
        if (i==b.actor_tip_ordinal && scene_dialogue.ticket.actor_tip && SC.on &&
            b.actor_tip_source==scene_dialogue.ticket.source && b.actor_tip_serial==scene_dialogue.ticket.serial &&
            b.actor_tip_slot==scene_dialogue.ticket.slot && LV.vertices.size()==vertex_begin+6 && primitive_kind==1 &&
            !feedback && !bank_copy) {
            scene_dialogue.actor_tip_first=vertex_begin;
            ++scene_dialogue.actor_tips;
        }
        // The ordinary full-clear search selected `first`, but only here do
        // we know that shape made it through admission and recorded a draw.
        // Bind only this batch's opening, never an already reopened target
        // or a clear at/after the original neighbour's ordinal.

        // Every full overwrite retires prior detail evidence. The opening
        // clear itself is a sprite, but only an exact solid overwrite can
        // independently qualify a classified wide scene with no other draws.
        if (overwrite) {
            SC.gen->pointer_roster={};pointer_recorded.reset();
            SC.gen->dialogue_paint={};
            color_initialized = true;
            SC.gen->encounter_field=0;
            SC.gen->portrait_paint={};
            // Certify actual recorded solid color, not a background texture,
            // a planned clear that got refused, or merely the 16:9 setting.
            SC.wide_clear = SC.widescreen && full_surface && !(s[0] & 2u);
            SC.triangles = SC.sprites = SC.canvases = SC.rgba8_draws = 0;
            rgba8_draws = 0;
        } else if (!ordinary || scene_attachment_writes(s).color) {
            SC.triangles += triangle;
            SC.sprites += !triangle;
        }
        if (!ordinary || scene_attachment_writes(s).color) {
            rgba8_draws += l.scene_rgba8;
        }
        // Match the passive, exact XYZ pair to the admitted source chart.
        // Culled/rewritten/shifted pieces do not authorize source hit bounds.
        if (!dx && primitive_kind==1 && LV.vertices.size()==vertex_begin+6 &&
            scene_attachment_writes(s).color && SC.logical_w==640 && SC.logical_h==448 &&
            !(s[10]&65535u) && (s[10]>>16)>=639 && !(s[11]&65535u) && (s[11]>>16)>=447) {
            for(unsigned n=0;n<b.pointer_parts.size() && n<pointer_recorded.size();++n) {
                const auto &p=b.pointer_parts[n];
                if (p.primitive==i && f(r[4])==float(int(p.source.actual&65535u)-1728*16)/16.f &&
                    f(r[5])==float(int((p.source.actual>>16)&65535u)-1824*16)/16.f)
                    pointer_recorded.set(n);
            }
        }
        if (dx && LV.vertices.size() - vertex_begin == shifted.x.size()) {
            // An authored slide can cross the drawable edge piece by piece.
            // Keep each piece in the roster even if its chosen placement is clipped.
            shifted.vertex = vertex_begin;
            shifted.run = LV.runs.size() - 1;
            shifted.draw = LV.ops.size(); // emit() appends this Draw, after the optional Copy
            if (w[41]&64u) {
                shifted.phase=std::size_t(si)*kHwSetup+47;
                shifted.sampling_phase=portrait_sampling_phase(dx,SC.gen->x_scale);
            }
            for (unsigned k = 0; k < shifted.x.size(); ++k) shifted.x[k] = LV.vertices[vertex_begin+k].x + dx;
            portraits.admit(shifted);
        }
        if (part && !portrait && !feedback && !bank_copy && !full_surface &&
            (r[1]&255u)==1 && !b.wide_only && !l.zwrite && !l.storage_depth &&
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
                if (point_cells) piece.phase=std::size_t(si)*kHwSetup+47;
                if (copy_destination) piece.copy=LV.ops.size()-1;
                party.admit(piece);
            }
        }
        pending_backdrop |= backdrop_draw;
        if (LV.runs.size()==pending+1 && run.shapes==1) {
            // The first raster must cover the entire physical target without
            // reading old RGB. CT24 still owns only the three color channels.
            const bool fills_target=ordinary && !b.wide_only && !snapshot && !bank_copy &&
                full_surface && !l.storage_depth && !l.ztest && !split_draws(l) &&
                !sc[0] && !sc[1] && sc[2]==SC.width && sc[3]==SC.height && LV.vertices.size()==vertex_begin+6;
            if (fills_target && l.mask==15u)
                pending_color_overwrite=scene_full_opaque_rect(*SC.gen,r,s,0u);
            // The specialized vertex/fragment pair consumes only constant
            // byte RGB, flat Z and the previous alpha. Reject every material
            // variant that could require shading, coverage or composition.
            if (fills_target && l.mask==7u && l.zwrite && !l.blend && !l.native_compose &&
                !l.sloped_depth && !l.scene_rgba8 && !l.gs_source_over && !l.direct_color &&
                !l.premul && !l.fix && !l.pabe_pass && !l.fused_afail && !l.hardware_z && !l.live_exact_depth)
                pending_rgb_overwrite=scene_full_opaque_rect(*SC.gen,r,s,1u);
        }
        const bool motion_seed=LV.motion_capture && !backdrop_draw && full_surface && primitive_kind==1 &&
            !feedback && !bank_copy && !l.storage_depth &&
            (s[3]==0u || s[3]==1u) && !s[4] && s[6]==SC.depth_format && SC.depth &&
            s[0]==(512u|2048u) && (s[7]&((3u<<28)|(3u<<8)))==(1u<<8) && l.zwrite && !l.ztest;
        // A solid rect has one constant GS RGBA, irrespective of IIP. ABE
        // does not gate depth. It replaces RGB iff its actual equation is
        // (Cs-Cd)*As/128+Cd and this sprite has As==128 (TME/fog/tests off).
        const bool solid=ordinary && full_surface && primitive_kind==1 &&
            !feedback && !bank_copy && !l.storage_depth && !l.ztest &&
            (s[3]==0u || s[3]==1u) && !(s[0]&(2u|4u|64u|128u|1024u|4096u|65536u)) &&
            !(s[7]&(3u<<28));
        const unsigned color_mask=s[3]==1u ? 7u : 15u, bits=s[3]==1u ? 0xffffffu : ~0u;
        const bool replaces_rgb=!(s[0]&8u) ||
            (((s[7]>>12)&255u)==0x44u && (r[13]>>24)==128u && (s[0]&2048u));
        const bool motion_solid=LV.motion_capture && solid;
        const bool motion_reset_color=motion_solid && replaces_rgb && (l.mask&color_mask)==color_mask && !(s[4]&bits);
        const bool solid_depth=solid && l.zwrite && SC.depth && s[6]==SC.depth_format && (s[7]&(3u<<8))==(1u<<8);
        const bool motion_reset_z=LV.motion_capture && solid_depth;
        // A logical full rectangle extends over the entire physical plane
        // only on this chart. The emitted run must also cover the matching
        // physical scissor and execute the ordinary unconditional Z write.
        const bool full_exact_depth_write=solid_depth && SC.x_scale==1.f && LV.vertices.size()==vertex_begin+6 &&
            !sc[0] && !sc[1] && sc[2]==SC.width && sc[3]==SC.height;
        emit(feedback,bank_copy,band.raster); // source and destination bindings have independent ownership
        if ((motion_solid || motion_seed || backdrop_draw || full_exact_depth_write) && !LV.ops.empty() &&
            LV.ops.back().kind==LOp::Draw && LV.ops.back().run_count==1) {
            auto &seed=LV.ops.back();
            seed.motion_seed=motion_seed;
            seed.full_exact_depth_write=full_exact_depth_write;
            seed.motion_full_solid=motion_solid;
            seed.motion_reset_color=motion_reset_color || motion_seed || bool(seed.motion_clear);
            seed.motion_reset_z=motion_reset_z || motion_seed || bool(seed.motion_clear);
            seed.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
        }
    }
    if (LV.runs.size() != r0) {
        SC.rgba8_draws += rgba8_draws;
        emit(false);
    }
    // Publish shared depth only after recording the actual native writer.
    if (LV.runs.size()!=r0) publish_shared_depth();
    portraits.accepted = true;
    party.accepted = true;
    if (!b.pointer_parts.empty()) {
        auto &roster=SC.gen->pointer_roster;
        if (!effects.color || !b.pointer_ordinals_valid || b.pointer_parts.size()!=pointer_recorded.count()) roster.refused=true;
        else for (const auto &part:b.pointer_parts) {
            const auto &p=part.source;
            if (part.primitive>=b.prim_count || p.family!=at1::hud_source::Family::pointer_group ||
                p.frame!=b.input_source || p.epoch!=at1::hud_source::epoch.load(std::memory_order_acquire)) {
                roster.refused=true;break;
            }
            roster.accept(p.frame,p.scene_invocation,p.epoch,p.reserved);
        }
    }
    // Commit only after every batch member has been admitted. The original
    // SceneFork stays on the tape on refusal, or if any operation was
    // inserted between the fork and the proven full-color draw.
    if (detach_backdrop && backdrop_at==fork_at+1) {
        auto &fork=LV.ops[fork_at];
        auto &draw=LV.ops[backdrop_at];
        if (fork.kind==LOp::SceneFork && draw.kind==LOp::Draw && fork.g==draw.g && fork.after==draw.after) {
            fork.kind=LOp::Absorbed;
            draw.clear_color=true; // do not clear the shared working depth
        }
    }

}

ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source, bool audit) {
    using namespace live;
    const auto compatible=[&](const Gen *g) {
        return g && g->color_view && d.color_resource && g->color_resource==d.color_resource &&
            d.width==g->logical_w && d.height==g->logical_h;
    };
    DeferredScene *bank=nullptr;
    const bool current=SC.valid && compatible(SC.gen.get());
    if(!current) for(auto *candidate:retained_scenes()) {
        if(candidate->owned() && compatible(candidate->gen.get())) {
            bank=candidate;break;
        }
    }
    SC.selection=current ? SC.gen.get() : bank ? bank->gen.get() : nullptr;
    SC.scanning_current=current;
    SC.selecting_waiting_bank=bank && bank->awaiting_source;
    SC.non_movie_source=non_movie_source;
    SC.boundary=d.source_frame;
    SC.wide_scanout=SC.selection && SC.selection->widescreen;
    SC.classic_scanout=SC.selection && !SC.selection->widescreen;
    if(bank) {bank->boundary=d.source_frame;bank->awaiting_source=false;bank->non_movie_source=non_movie_source;}
    ScenePicture picture{};
    if(SC.selection) {
        picture={static_cast<std::uint32_t>(SC.selection->w),static_cast<std::uint32_t>(SC.selection->h),
            current ? SC.triangles : bank->triangles,current ? SC.rgba8_draws : bank->rgba8_draws,
            current ? SC.sprites : bank->sprites,current ? SC.canvases : bank->canvases};
    }
    if(audit) {
        picture.reason=SC.selection ? current ? "native target" : "native retained target" : "native surface unavailable";
        picture.audit_bank=SC.selection ? SC.selection->id : 0;
        if(!SC.selection) std::copy_n(SC.culprit,6,picture.detail);
    }
    return picture;
}

namespace {
using SceneCanvasX=at1::ui_coordinates::source::CanvasSpan;
std::optional<SceneCanvasX> scene_canvas_x(int x,unsigned source_w,
                                         unsigned physical_w,float x_scale) {
    return at1::ui_coordinates::source::HorizontalPlacement{physical_w,x_scale,0}.canvas(x,source_w);
}
void scene_canvas_apply_x(live::LOp &op,ScenePartyParam &p,SceneCanvasX x) {
    p[19]=op.rect[0]=x.left;
    p[21]=op.rect[2]=x.width;
    p[25]=x.logical_x;
}
struct DialogueHorizontalEdit {
    std::size_t op{};
    SceneCanvasX x;
};
}
bool scene_dialogue_begin(const at1::dialogue_scene::Ticket &ticket) {
    using namespace live;
    if (scene_dialogue.bank) {scene_dialogue={};return false;}
    if (!ticket.source || !ticket.serial || !ticket.slot || !SC.on || !SC.valid || !SC.gen ||
        !SC.widescreen || SC.x_scale!=ticket.x_scale || SC.logical_w!=at1::ui_coordinates::source::width ||
        SC.logical_h!=at1::ui_coordinates::source::height || !ticket.shift().value_or(0))
        return false;
    scene_dialogue={ticket,SC.gen->id,LV.ops.size(),LV.runs.size(),LV.vertices.size()};
    SC.gen->dialogue_paint={};
    return true;
}
void scene_dialogue_cancel() {scene_dialogue={};}
void scene_dialogue_retire() {
    using namespace live;
    scene_dialogue_cancel();
    if (SC.gen) SC.gen->dialogue_paint={};
    for (auto *bank:retained_scenes())
        if (bank->gen) bank->gen->dialogue_paint={};
}
at1::dialogue_scene::Receipt scene_dialogue_selected() {
    using namespace live;
    if (!SC.selection || !SC.wide_scanout || !SC.non_movie_source) return {};
    auto paint=SC.selection->dialogue_paint;
    if (!paint || paint.generation!=SC.selection->id || paint.x_scale!=SC.selection->x_scale ||
        paint.source>SC.boundary) return {};
    paint.scanout=SC.boundary;
    return paint;
}



at1::dialogue_scene::Receipt scene_dialogue_end(const at1::dialogue_scene::Ticket &ticket,
        std::span<ScenePartyParam> params, bool empty_body) {
    using namespace live;
    constexpr auto width=at1::ui_coordinates::source::width;
    constexpr auto height=at1::ui_coordinates::source::height;
    const auto captured=std::exchange(scene_dialogue,{});
    if (!captured.bank || captured.ticket!=ticket || !SC.on || !SC.valid || !SC.gen ||
        SC.x_scale!=ticket.x_scale || !SC.widescreen || LV.cursor>captured.first ||
        captured.first>=LV.ops.size() || captured.first_run>LV.runs.size() ||
        captured.first_vertex>LV.vertices.size()) return {};
    auto first=captured.first;
    if (SC.gen->id!=captured.bank) {
        // A previous source may still own the immutable color. Its one
        // leading full-color detach is outside the balloon's operations.
        const auto &fork=LV.ops[first++];
        if (fork.kind!=LOp::SceneFork || fork.g!=SC.gen.get() || !fork.src ||
            fork.src->id!=captured.bank || fork.src->x_scale!=ticket.x_scale ||
            fork.src->w!=fork.g->w || fork.src->h!=fork.g->h) return {};
    }
    const bool actor_tip=ticket.actor_tip;
    // The actor plan can move the tip independently. Its exact source draw
    // must be present before any vertex, copy or Canvas is relocated.
    if (actor_tip && (captured.actor_tips!=1 || captured.actor_tip_first<captured.first_vertex ||
        captured.actor_tip_first+6>LV.vertices.size())) return {};
    const auto shifted=ticket.shift();
    if (!shifted || !*shifted)return {};
    const int dx=*shifted;
    const at1::ui_coordinates::source::HorizontalPlacement placement{SC.width,ticket.x_scale,dx};
    const float projected=placement.projected_delta();
    const auto same_bank=[&](const LOp &op) {return op.g==SC.gen.get();};
    auto &bounds=ticket.placement.baseline;
    auto next_run=captured.first_run,next_vertex=captured.first_vertex;
    constexpr unsigned max_chrome_runs=64, max_vertices=4096;
    if (LV.vertices.size()-captured.first_vertex>max_vertices || LV.runs.size()-captured.first_run>max_chrome_runs)
        return {};
    std::array<DialogueHorizontalEdit,max_chrome_runs> canvases{};
    std::array<DialogueHorizontalEdit,max_chrome_runs> copies{};
    std::array<std::pair<std::size_t,int>,max_chrome_runs> phases{};
    unsigned count=0, copy_count=0, phase_count=0;
    std::size_t snapshot=LV.ops.size();
    bool has_draw=false;
    for (auto i=first;i<LV.ops.size();++i) {
        const auto &op=LV.ops[i];
        if (!same_bank(op) || op.clear || op.clear_color || op.clear_depth || op.backdrop || op.storage_depth ||
            op.src) return {};
        if (op.kind==LOp::Copy) {
            if (snapshot!=LV.ops.size() || copy_count==copies.size() || !op.copy_color || op.copy_exact_depth)
                return {};
            snapshot=i;
            continue;
        }
        const bool has_snapshot=snapshot!=LV.ops.size();
        if (op.kind==LOp::Draw) {
            if (!op.run_count || op.run_first!=next_run || op.run_count>LV.runs.size()-next_run ||
                (has_snapshot && (snapshot+1!=i || op.run_count!=1)) ||
                (op.destination_snapshot && !has_snapshot)) return {};
            for (auto r=next_run;r<next_run+op.run_count;++r) {
                const auto &run=LV.runs[r];
                if (run.first_vertex!=next_vertex || !run.vertices || run.vertices>LV.vertices.size()-next_vertex ||
                    run.look.zwrite || run.look.ztest || run.scissor[0] || run.scissor[2]!=SC.width ||
                    run.snapshot_afail ||
                    (run.look.gs_source_over && !has_snapshot))return {};
                const auto si=LV.vertices[next_vertex].si&0x3fffffffu;
                const bool has_tip=actor_tip && captured.actor_tip_first>=next_vertex &&
                    captured.actor_tip_first<next_vertex+run.vertices;
                if (has_tip && (run.vertices!=6 || captured.actor_tip_first!=next_vertex || run.shapes!=1))return {};
                const int shift=has_tip ? ticket.tip_dx : dx;
                if (std::size_t(si)*kHwSetup+kHwSetup>LV.setups.size())return {};
                const auto *setup=LV.setups.data()+std::size_t(si)*kHwSetup;
                const bool phase=(setup[41]&64u)!=0;
                if (phase) {
                    const auto field=std::size_t(si)*kHwSetup+47;
                    if (setup[47]!=1u || setup[46]!=SC.width ||
                        setup[50]!=scene_x_projection(ticket.x_scale) ||
                        (phase_count && phases[phase_count-1].first>=field))return {};
                    phases[phase_count++]={field,shift};
                }
                float xlo=std::numeric_limits<float>::infinity(), xhi=-xlo;
                for (auto v=next_vertex;v<next_vertex+run.vertices;++v) {
                    const auto &point=LV.vertices[v];
                    // The scene vertices are already projected. A conservative
                    // one-source-pixel raster pad covers sprite grid rounding.
                    if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
                        point.x<scene_project_x(float(bounds.left-1)) ||
                        point.x>scene_project_x(float(bounds.right+1)) ||
                        point.y<float(bounds.top-1) || point.y>float(bounds.bottom+1) ||
                        (point.si&0x3fffffffu)!=si) return {};
                    xlo=std::min(xlo,point.x);
                    xhi=std::max(xhi,point.x);
                }
                if (has_snapshot) {
                    const auto &copy=LV.ops[snapshot];
                    const auto original=at1::ui_coordinates::source::HorizontalPlacement{SC.width,ticket.x_scale,0}.snapshot(xlo,xhi);
                    const auto moved=at1::ui_coordinates::source::HorizontalPlacement{SC.width,ticket.x_scale,shift}.snapshot(xlo,xhi);
                    if (run.shapes!=1 || !original || !moved || copy.rect[0]!=original->left || copy.rect[2]!=original->width)
                        return {};
                    copies[copy_count++]={snapshot,{moved->left,moved->width,0}};
                    snapshot=LV.ops.size();
                }
                next_vertex+=run.vertices;
            }
            next_run+=op.run_count;
            has_draw=true;
        } else if (op.kind==LOp::SceneCanvas) {
            if (has_snapshot || count==canvases.size() || !op.canvas_scratch || op.param%sizeof(ScenePartyParam) ||
                op.param/sizeof(ScenePartyParam)>=params.size()) return {};
            const auto &p=params[op.param/sizeof(ScenePartyParam)];
            if (p[11]!=SC.color_format ||
                (p[13]!=0 && p[13]!=2 && p[13]!=4 && p[13]!=6 && p[13]!=8 && p[13]!=9) || p[7]!=0 ||
                p[8]<width-1 || p[17]!=width || p[18]!=height ||
                p[23]!=scene_x_projection(ticket.x_scale) || p[24]!=0 || p[27]!=1 ||
                p[19]!=op.rect[0] || p[20]!=op.rect[1] || p[21]!=op.rect[2] || p[22]!=op.rect[3] ||
                p[25]<unsigned(bounds.left) || p[25]+p[4]>unsigned(bounds.right) ||
                p[26]<unsigned(bounds.top) || p[26]+p[5]>unsigned(bounds.bottom) ||
                p[26]<p[9] || p[26]+p[5]>p[10]+1) return {};
            const auto edit=placement.canvas(int(p[25]),p[4]);
            if (!edit || edit->width>at1HalTextureGetWidth(op.canvas_scratch))return {};
            canvases[count++]={i,*edit};
        } else return {}; // feedback, DMA, copies or another owner interrupt the group
    }
    // The source glyph journal can complete without emitting body ink.
    // Any name Canvas still belongs to the validated chrome scope above.
    if (!has_draw || (!empty_body && !count) || snapshot!=LV.ops.size() ||
        next_run!=LV.runs.size() || next_vertex!=LV.vertices.size())return {};

    if (ticket.portrait && (ticket.portrait.source!=ticket.source ||
        !scene_portrait_for_dialogue(ticket.portrait,captured.first)))return {};

    // Only native draw space changes. Canonical raster vertices and
    // parameters [0..16] remain at the original source coordinate and clip.
    for (auto i=captured.first_vertex;i<next_vertex;++i) {
        const bool tip=actor_tip && i>=captured.actor_tip_first && i<captured.actor_tip_first+6;
        LV.vertices[i].x+=tip ? ticket.x_scale*ticket.tip_dx : projected;
    }
    for (unsigned i=0;i<copy_count;++i) {
        const auto &edit=copies[i];
        auto &rect=LV.ops[edit.op].rect;
        rect[0]=edit.x.left; rect[2]=edit.x.width;
    }
    for (unsigned i=0;i<phase_count;++i) {
        const auto [field,shift]=phases[i];
        const auto phase=at1::ui_coordinates::source::HorizontalPlacement{SC.width,ticket.x_scale,shift}.phase();
        LV.setups[field]=phase.offset;
        LV.setups[field+3]=phase.projection;
    }
    for (unsigned i=0;i<count;++i) {
        const auto &edit=canvases[i];
        auto &op=LV.ops[edit.op];
        auto &p=params[op.param/sizeof(ScenePartyParam)];
        scene_canvas_apply_x(op,p,edit.x);
    }
    SC.gen->dialogue_paint={ticket.source,ticket.serial,ticket.slot,dx,ticket.x_scale,SC.gen->id};
    return SC.gen->dialogue_paint;
}

void scene_party_finish(const ScenePartyTicket &ticket, unsigned count) {
    using namespace live;
    for (auto &g:scene_party.groups) if (g.count && ticket==g.ticket) {
        const auto admissible=[&](const Gen *gen) {
            return gen && gen->id==g.gen && gen->widescreen && gen->x_scale<::at1::camera::classic_x_scale &&
                unsigned(gen->w)==g.width && unsigned(gen->h)==g.height && portrait_target(gen)==g.target;
        };
        Gen *attachment=nullptr;
        if (!g.retained && SC.valid && admissible(SC.gen.get())) attachment=SC.gen.get();
        if (g.retained) {
            const auto bank=native_targets.find(g.target.color);
            if (bank!=native_targets.end() && bank->second.owned() && admissible(bank->second.gen.get()))
                attachment=bank->second.gen.get();
        }
        // The source closes the authored write batch. Scanout can select
        // the other display bank while these exact writes are still mutable.
        if (g.attachment || count!=g.count || !attachment) g.discard();
        else { g.attachment=attachment; g.end=LV.ops.size(); }
        return;
    }
}

void scene_party_finish_source(std::uint64_t frame, bool wide) {
    const auto r=at1::hud_source::take_party(frame);
    const auto &t=r.ticket;
    if (wide && r.count) scene_party_finish({t.invocation,t.frame,t.epoch,t.display},r.count);
}

static void scene_seal_selection() {
    using namespace live;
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
    op.picture=SC.boundary;
    op.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
    if (op.motion_epoch) {
        bool depth_owned=SC.scanning_current && SC.depth;
        if (!SC.scanning_current) for (const auto *bank:retained_scenes())
            if (bank->owned() && bank->gen.get()==SC.selection) { depth_owned=bank->depth; break; }
        if (!SC.non_movie_source || !depth_owned) op.motion_epoch=0;
    }
}

namespace {
live::Gen *surface_generation(std::uint64_t resource) {
    using namespace live;
    if(!resource)return nullptr;
    if(SC.valid && SC.gen && SC.gen->color_resource==resource)return SC.gen.get();
    for(const auto *bank:retained_scenes())
        if(bank->owned() && bank->gen && bank->gen->color_resource==resource)return bank->gen.get();
    return nullptr;
}
std::shared_ptr<const void> color_lease(live::Gen &generation) {
    struct ColorLease {
        At1HalTexture texture;
        At1HalTextureView view;
        ColorLease(At1HalTexture t,At1HalTextureView v) : texture(t),view(v) {
            at1HalTextureAddRef(texture); at1HalTextureViewAddRef(view);
        }
        ~ColorLease() { at1HalTextureViewRelease(view); at1HalTextureRelease(texture); }
    };
    auto owner=generation.sealed_color.lock();
    if(!owner)owner=std::make_shared<ColorLease>(generation.color,generation.color_view);
    generation.sealed_color=owner;
    return owner;
}
}

void scene_surface_rgb24(std::uint64_t resource,unsigned width,unsigned height,
                         std::shared_ptr<const ::at1::hd::Image> image,bool surround,
                         std::shared_ptr<const SceneColorRead> raster) {
    using namespace live;
    auto *generation=surface_generation(resource);
    if(!generation || width!=generation->logical_w || height!=generation->logical_h ||
       (raster ? (image || !*raster || raster->logical_w!=width || raster->logical_h!=height) :
        (!image || image->format!=4 || image->width!=width || image->height!=height ||
         image->blocks.size()!=std::uint64_t(width)*height)))
        throw std::invalid_argument("Native RGB upload requires the complete owned surface");
    LV.ops.reserve(LV.ops.size()+2);
    generation=writable_scene(generation,SceneForkReason::rgb24);
    if(!generation)throw std::runtime_error("Cannot preserve native RGB surface lease");
    auto &op=push_op(LOp::SurfaceRgb24,generation);
    op.rgb24=std::move(image);
    op.rgb24_raster=std::move(raster);
    op.rgb24_surround=surround;
    op.surface_layout.color=true;op.surface_layout.depth=false;
    generation->motion.reset();generation->motion_refusal="native-rgb24-write";
    generation->last_motion_op=0;generation->motion_clean_color={};
    generation->encounter_field=0;generation->portrait_paint={};
    pointer_color_revoke(*generation);
    if(SC.gen.get()==generation) {
        SC.prepared_back_bank=false;
        invalidate_surface_versions(true,false);
    } else for(auto *bank:retained_scenes())
        if(bank->gen.get()==generation) {bank->prepared_color=false;break;}
}

SceneColorRead scene_read_color(std::uint64_t resource) {
    using namespace live;
    if(!resource)return {};
    auto *selected=surface_generation(resource);
    if(!selected) {
        const auto found=source_color_reads.find(resource);
        return found==source_color_reads.end() ? SceneColorRead{} : found->second;
    }
    if(!selected->color || !selected->color_view)return {};
    return {selected->color,selected->color_view,color_lease(*selected),resource,selected->id,
        std::uint32_t(selected->w),std::uint32_t(selected->h),selected->logical_w,selected->logical_h,
        selected->scale,selected->x_scale};
}

SceneSurfaceRead scene_read_surface(std::uint64_t resource) {
    auto *selected=surface_generation(resource);
    if(!selected || !selected->depth_owner || !selected->depth_owner->resource)return {};
    const auto &depth=selected->depth_owner;
    return {scene_read_color(resource),depth->integer,depth->texture,depth,depth->resource,
        depth->exact_float_view,selected->widescreen};
}

void scene_export_depth(At1HalEncoder encoder,std::uint64_t resource) {
    auto *selected=surface_generation(resource);
    if (!selected || !selected->depth_owner || !selected->depth_owner->resource)
        throw std::runtime_error("Native surface depth export has no published owner");
    selected->depth_owner->ensure_integer(encoder,unsigned(selected->w),unsigned(selected->h));
}

void scene_restore_surface_values(std::vector<SceneSurfaceValue> values) {
    using namespace live;
    const auto output=scene_output;
    scene_reset(true);
    if(SC.gen)LV.retired.push_back(std::move(SC.gen));
    for(auto *bank:retained_scenes())if(bank->gen)LV.retired.push_back(std::move(bank->gen));
    native_targets.clear();
    for(const auto &surface:source_surfaces)
        if(surface.color)native_targets.try_emplace(surface.color);
    std::map<std::uint64_t,std::shared_ptr<SceneDepth>> depths;
    bool resize=false;
    for(auto &value:values) {
        const auto binding=std::find_if(source_surfaces.begin(),source_surfaces.end(),[&](const auto &surface) {
            return surface.color==value.color_resource && surface.depth==value.depth_resource;
        });
        if(binding==source_surfaces.end())throw std::runtime_error("native surface snapshot has no published owner");
        const auto known=depths.find(value.depth_resource);
        auto generation=make_gen(value.width,value.height,value.logical_w,value.logical_h,known==depths.end());
        if(!generation || !generation->color || !generation->color_view)
            throw std::runtime_error("Cannot restore native color resource");
        auto &g=*generation;
        if(known!=depths.end()) {
            g.depth_owner=known->second;g.depth=g.depth_owner->texture;g.depth_view=g.depth_owner->view;
        }
        if(!g.depth_owner || !g.depth || !g.depth_owner->integer)
            throw std::runtime_error("Cannot restore native depth resource");
        g.color_resource=value.color_resource;g.depth_owner->resource=value.depth_resource;
        g.depth_owner->exact_float_view=value.exact_float!=0;
        depths[value.depth_resource]=g.depth_owner;
        g.widescreen=value.widescreen!=0;g.x_scale=value.x_scale;g.scale=value.scale;
        g.surface_layout={g.color_resource,g.depth_owner->resource,binding->color_format,binding->depth_format,
            value.logical_w,value.logical_h,value.width,value.height,value.scale,
            scene_x_projection(value.x_scale),true,true};
        resize |= output.width && output.height && (value.width!=output.width || value.height!=output.height ||
            value.x_scale!=output.x_scale || bool(value.widescreen)!=output.widescreen || value.scale!=LV.ctx.scale);
        auto &op=push_op(LOp::SurfaceRestore,&g);
        op.surface=std::make_shared<const SceneSurfaceValue>(std::move(value));
        auto &bank=native_targets.at(g.color_resource);
        bank.gen=std::move(generation);bank.depth=bank.awaiting_source=bank.prepared_color=true;
        bank.color_format=binding->color_format;bank.depth_format=binding->depth_format;
    }
    if(resize) {
        scene_output={};
        scene_extent(output.width,output.height,output.logical_w,output.logical_h,output.widescreen,output.x_scale);
    }
}

SceneTexture scene_seal_texture(SceneTextureDestination destination, void *context) try {
    using namespace live;
    auto *selected = SC.selection;
    if (!selected || !selected->color_view || !selected->color) return {};
    auto owner=color_lease(*selected);
    // No partially published party/portrait seal if the tape cannot grow.
    LV.ops.reserve(LV.ops.size()+1);
    LV.sealed_colors.reserve(LV.sealed_colors.size()+1);
    if (destination && !destination(selected->color_view, context)) return {};
    scene_seal_selection();
    auto &seal=LV.ops.back();
    const auto candidate=maybe_motion_draw(*selected,seal) ? seal.picture : 0;
    LV.sealed_colors.push_back(owner);
    selected->sealed_color = owner;
    // The selected bank, not the newest EE snapshot, owns input geometry.
    // A retained, unwritten color keeps this exact immutable source payload.
    if (!selected->pointer_geometry && SC.non_movie_source) {
        const auto side=scene_dialogue_selected();
        const auto frame=side ? side.source : selected->pointer_roster.source;
        const auto source=at1::presented_geometry::find(frame);
        const bool balloon=source && side && source->dialogue_serial==side.serial &&
            source->dialogue_slot==side.slot && source->ticket.packet_epoch==at1::hud_source::epoch.load(std::memory_order_acquire);
        if (source && (balloon || selected->pointer_roster.complete(*source)))
            selected->pointer_geometry=at1::presented_geometry::project(source,selected->id,selected->x_scale,balloon?side.dx:0);
    }
    return {selected->color_view,std::move(owner),selected->id,
        static_cast<std::uint32_t>(selected->w),static_cast<std::uint32_t>(selected->h),selected->color,candidate,
        selected->encounter_field,scene_dialogue_selected(),SC.non_movie_source?selected->pointer_geometry:desktop_input::GeometryReceipt{}};
} catch (const std::bad_alloc &) { return {}; }

std::uint64_t scene_encounter_field(std::uint64_t resource) {
    if(const auto *g=surface_generation(resource))return g->encounter_field;
    return 0;
}

void scene_position(std::uint32_t commands) { live::LV.at = commands; }

SceneAttachment scene_attachment() {
    using namespace live;
    if (!SC.on || !SC.valid || !SC.gen || !SC.depth || SC.selection ||
        !SC.gen->color_view || !SC.gen->depth_view || LV.prepared || LV.cursor) return {};
    if (!writable_scene(SC.gen.get(),SceneForkReason::authored)) return {};
    return {SC.gen->color_view, SC.gen->depth_view, SC.gen->id,
            SC.width, SC.height, SC.logical_w, SC.logical_h, SC.x_scale};
}

SceneAttachment scene_attachment_for_color(std::uint64_t resource) {
    if(!resource || !live::SC.gen || live::SC.gen->color_resource!=resource)return {};
    return scene_attachment();
}

bool scene_authored_room() {
    static const std::size_t capacity = [] {
        const char *expand = std::getenv("AT1_AUTHORED_SCENE_EXPAND_QA");
        return expand && std::strcmp(expand,"1")==0 ? 192u : 32u;
    }();
    return live::LV.authored.size()<capacity;
}

void scene_motion_capture(bool enabled) noexcept {
    using namespace live;
    if (LV.motion_capture==enabled) return;
    LV.motion_capture=enabled && LV.motion_epoch!=UINT64_MAX;
    reset_motion_proof();
}


bool scene_motion_capturing() noexcept { return live::LV.motion_capture; }
void scene_motion_audit(std::uint64_t picture) noexcept { live::LV.motion_audit=picture; }

std::optional<SceneMotionFrame> take_scene_motion(std::uint64_t picture,std::uint64_t layout) noexcept {
    auto &sealed=live::LV.sealed_motion;
    if (!sealed || !picture || !layout || sealed->picture!=picture || sealed->layout!=layout) return {};
    return std::exchange(sealed,std::nullopt);
}


bool scene_append(std::uint64_t generation, std::shared_ptr<const void> owned, RecordSceneWork record,
                  SceneDepthAccess depth,const ::at1::effect_author::Group *recipe,
                  std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording> resident) {
    using namespace live;
    const bool typed=bool(resident) && !owned && !record;
    const bool callback=!resident && bool(owned) && record;
    if ((!typed && !callback) || !generation || scene_attachment().generation!=generation ||
        !scene_authored_room() || (!LV.ops.empty() && LV.ops.back().after>LV.at)) return false;
    // Let the tape grow geometrically; reserving just one extra slot on
    // every append can repeatedly copy the full tape. Commit both entries
    // or undo the owned entry if tape insertion fails.
    const auto index=LV.authored.size();
    SceneWork::AuthoredWork entry{std::move(owned),record,{},0,{}};
    entry.resident=std::move(resident);
    // Retain only real source groups that the already prepared canonical
    // recording consumes. Allocation failure cannot refuse canonical work.
    bool motion_draw=false;
    if (LV.motion_capture && recipe && !recipe->surfaces.empty() && recipe->images.size()<=64 &&
        !recipe->passes.empty() && recipe->passes.size()<=128) try {
        namespace author=::at1::effect_author;
        const auto clear=std::holds_alternative<author::Clear>(recipe->passes.front());
        const auto draws=std::span(recipe->passes).subspan(clear ? 1 : 0);
        motion_draw=!draws.empty() && std::ranges::all_of(draws,[](const auto &p) {
            if (const auto *mesh=std::get_if<author::MeshDraw>(&p)) return motion_draw_identity(*mesh);
            if (const auto *quad=std::get_if<author::ImageQuad>(&p)) return motion_draw_identity(*quad);
            return false;
        });
        motion_draw |= entry.resident && entry.resident->source_owner() && entry.resident->source_lifetime();
        entry.motion=std::make_shared<const author::Group>(*recipe);
        entry.motion_layout=authored_scene::layout.load(std::memory_order_acquire);
    } catch (const std::bad_alloc &) {}
    try {
        LV.authored.push_back(std::move(entry));
        auto &op=push_op(LOp::Authored,SC.gen.get());
        op.param=static_cast<std::uint32_t>(index);
        op.surface_layout.depth=depth==SceneDepthAccess::may_write;
        pointer_color_write(*op.g,ps2::renderer::input_source_frame());
        op.motion_marked=motion_draw && bool(LV.authored.back().motion);
        op.motion_owner_written=op.motion_marked || (LV.motion_capture && recipe && std::ranges::any_of(recipe->passes,[](const auto &pass) {
            if (const auto *m=std::get_if<::at1::effect_author::MeshDraw>(&pass)) return motion_draw_identity(*m);
            if (const auto *q=std::get_if<::at1::effect_author::ImageQuad>(&pass)) return motion_draw_identity(*q);
            return false;
        }));
        if (op.motion_marked) {
            op.g->last_motion_op=LV.ops.size();
            op.picture_layout=LV.authored.back().motion_layout;
        }
    } catch (const std::bad_alloc &) {
        if (LV.authored.size()!=index) LV.authored.pop_back();
        return false;
    }
    return true;
}

bool scene_pending() { return live::SC.on && live::LV.cursor < live::LV.ops.size(); }

std::size_t pending_world_draws() {
    if (!scene_pending()) return 0;
    const auto ops=std::span(live::LV.ops).subspan(live::LV.cursor);
    return std::ranges::count_if(ops,[](const auto &op) { return op.kind==live::LOp::World; });
}

bool scene_before(std::uint32_t command) { return live::LV.cursor < live::LV.ops.size() && live::LV.ops[live::LV.cursor].after <= command; }

static void scene_commit_party_group(live::PartyRecording &g,bool prepare,std::span<ScenePartyParam> params) {
    using namespace live;
    struct Clear { PartyRecording &g; ~Clear() { g.discard(); } } clear{g};
    if (!prepare || !g.attachment || g.end<=LV.cursor || g.end>LV.ops.size()) return;
    const auto &target=*g.attachment;
    if (target.id!=g.gen || unsigned(target.w)!=g.width || unsigned(target.h)!=g.height ||
        portrait_target(&target)!=g.target) return;
    namespace source=at1::ui_coordinates::source;
    std::scoped_lock lock(at1::hud_source::mutex,at1::window_ui::display_mutex);
    if (!at1::hud_source::enabled.load(std::memory_order_relaxed) ||
        g.ticket.epoch!=at1::hud_source::epoch.load(std::memory_order_relaxed) ||
        !at1::window_ui::same_display(g.ticket.display,at1::window_ui::current_display)) return;

    constexpr int u=source::gs_units;
    int left=std::numeric_limits<int>::max(), right=std::numeric_limits<int>::min();
    constexpr unsigned rail_parts=4;
    // The authenticated source publishes track, fill, and the two frame
    // sprites before the percentage canvas, followed by the cards.
    const bool has_rail=g.count>rail_parts && g.parts[rail_parts].canvas && !g.parts[rail_parts].card &&
        std::ranges::none_of(std::span(g.parts).first(rail_parts),[](const PartyPiece &p) {return p.card || p.canvas;});
    const auto fill=has_rail ? g.parts[1].bounds : source::Rect{};
    int card_right=-65535, rail_right=-65535;
    bool fill_under_card=false;
    const auto visible_y=[](const source::Rect &r) { return r.bottom>0 && r.top<source::height*u; };
    for (unsigned i=0;i<g.count;++i) {
        const auto &p=g.parts[i];
        const auto &r=p.bounds;
        if (!visible_y(r)) continue;
        left=std::min(left,r.left);
        right=std::max(right,r.right);
        if (has_rail && i<rail_parts) rail_right=std::max(rail_right,r.right);
        if (p.card) {
            card_right=std::max(card_right,r.right);
            fill_under_card |= has_rail && !p.canvas && r.left<=fill.left && fill.right<=r.right &&
                r.top<=fill.top && fill.bottom<=r.bottom;
        }
    }
    if (card_right<=0 || card_right>source::width*u) return;
    // Preserve the party card's authored right inset, but include the Burst
    // extent so a gauge extending further right can limit the entire move.
    const auto x_scale=target.x_scale;
    const auto project = [=](double x) {return ::at1::camera::project_x(x,source::width,x_scale);};
    const auto apron = static_cast<int>(std::min(-::at1::camera::unproject_x(0,source::width,x_scale)*u,
                                               double(INT32_MAX/4)));
    const source::Rect aperture{-apron,0,source::width*u+apron,source::height*u};
    if (left<aperture.left || right>aperture.right) return;
    // A wide battle camera can project the entire fill behind a card. Keep an
    // already exposed fill at its authored origin, or clear the card edge
    // with the whole four-piece rail and include that extent in the dock.
    int rail_dx=0;
    if (fill_under_card && fill.right<=card_right) {
        const auto move=(card_right-fill.left+u-1)/u;
        if (rail_right+move*u<=aperture.right) {
            rail_dx=move;
            right=std::max(right,rail_right+move*u);
        }
    }
    constexpr auto policy=at1::ui_layout::battle_party;
    if (policy.anchor==at1::ui_layout::SceneAnchor::authored) return;
    // Widen the original right margin. Keep the vertical positions the
    // battle UI supplies when the party expands, collapses, or changes focus.
    const int inset=source::width*u-card_right+policy.extra_inset16;
    const int dx=std::max(0,aperture.right-right-inset)/(2*u)*2;
    if (!dx && !rail_dx) return;
    const auto placement_for=[=](unsigned i) {
        return source::HorizontalPlacement{g.width,x_scale,dx+(i<rail_parts ? rail_dx : 0)};
    };
    std::array<SceneCanvasX,kScenePartyParts> edits{};
    std::size_t last_op=LV.cursor,last_vertex=0;
    const auto owns=[&](const LOp &o,LOp::Kind kind) {return o.kind==kind && o.g==&target;};
    for (unsigned i=0;i<g.count;++i) {
        const auto &member=g.parts[i];
        if (member.op<last_op || member.op>=g.end) return;
        const auto &op=LV.ops[member.op];
        const auto &r=member.bounds;
        last_op=member.op;
        if (!visible_y(r)) continue;
        if (member.canvas) {
            if (!owns(op,LOp::SceneCanvas) || !op.canvas_scratch || op.param%sizeof(ScenePartyParam) ||
                op.param/sizeof(ScenePartyParam)>=params.size()) return;
            const auto &p=params[op.param/sizeof(ScenePartyParam)];
            if (p[11]!=g.target.color_format || (p[13]!=0 && p[13]!=8) ||
                p[17]!=source::width || p[18]!=source::height || p[23]!=scene_x_projection(x_scale) || p[24]!=0 || p[27]!=1 ||
                p[19]!=op.rect[0] || p[20]!=op.rect[1] || p[21]!=op.rect[2] || p[22]!=op.rect[3] ||
                p[25]!=unsigned(r.left/u) || p[26]!=unsigned(r.top/u) ||
                p[4]!=unsigned((r.right-r.left)/u) || p[5]!=unsigned((r.bottom-r.top)/u)) return;
            const auto x=scene_canvas_x(r.left/u+dx,unsigned((r.right-r.left)/u),g.width,x_scale);
            if (!x || x->width>at1HalTextureGetWidth(op.canvas_scratch)) return;
            edits[i]=*x;
        } else {
            if (!owns(op,LOp::Draw) || op.src ||
                (op.destination_snapshot && member.copy==no_party_field) ||
                member.run<op.run_first || member.run-op.run_first>=op.run_count || member.run>=LV.runs.size() ||
                member.vertex<last_vertex || member.vertex+6>LV.vertices.size()) return;
            const auto &run=LV.runs[member.run];
            if (member.vertex<run.first_vertex || member.vertex+6>std::size_t(run.first_vertex)+run.vertices ||
                run.scissor[0] || run.scissor[2]!=g.width) return;
            if (member.phase!=no_party_field) {
                if (member.phase<6 || member.phase>=LV.setups.size() || LV.setups.size()-member.phase<=3 ||
                    LV.setups[member.phase]!=1 || LV.setups[member.phase+3]!=scene_x_projection(x_scale)) return;
                for (unsigned k=0;k<6;++k) if (std::size_t(LV.vertices[member.vertex+k].si)*kHwSetup+47!=member.phase) return;
            }
            if (member.copy!=no_party_field) {
                // Destination-dependent labels and bars read only their
                // immediately preceding same-surface snapshot. Move the
                // snapshot with the sprite so the blend sees its new pixels.
                if (member.copy<LV.cursor || member.copy+1!=member.op || op.run_count!=1 ||
                    !owns(LV.ops[member.copy],LOp::Copy) ||
                    LV.ops[member.copy].after!=op.after) return;
                const auto x=placement_for(i).snapshot(project(std::floor(r.left/double(u))),
                    project(std::ceil(r.left/double(u))+(r.right-r.left)/double(u)));
                if (!x) return;
                edits[i]={x->left,x->width,0};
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
            auto &p=params[op.param/sizeof(ScenePartyParam)];
            scene_canvas_apply_x(op,p,e);
        } else {
            const auto placement=placement_for(i);
            const auto projected=placement.projected_delta();
            for (unsigned k=0;k<6;++k) LV.vertices[member.vertex+k].x+=projected;
            if (member.phase!=no_party_field) {
                const auto phase=placement.phase();
                LV.setups[member.phase]=phase.offset;
                LV.setups[member.phase+3]=phase.projection;
            }
            if (member.copy!=no_party_field) {
                auto &copy=LV.ops[member.copy];
                copy.rect[0]=e.left;
                copy.rect[2]=e.width;
            }
        }
    }
}

static void scene_commit_party(bool prepare,std::span<ScenePartyParam> params={}) {
    auto &owner=live::scene_party;
    if(owner.closed) return;
    owner.closed=true;
    for(auto &g:owner.groups) if(g.count) scene_commit_party_group(g,prepare,params);
}

void scene_prepare(std::span<ScenePartyParam> params) {
    using namespace live;
    scene_dialogue_cancel();
    LV.prepared = true;
    Context &c = *g_gpu.ctx;
    const auto grow = [&](At1HalBuffer &buf, std::uint64_t &cap, std::uint64_t need, At1HalBufferUsage usage) {
        if (need <= cap && buf) return false;
        if (buf) memlog::del_buffer(buf);
        cap = std::max<std::uint64_t>(std::max<std::uint64_t>(cap * 2, 1u << 16), need);
        buf = make_buffer(c, cap, usage);
        return true;
    };
    const auto setup_words=LV.setups.size();
    const std::uint64_t vb=LV.vertices.size()*sizeof(Vtx);
    bool changed=grow(LV.vbuf,LV.vcap,vb,At1HalBufferUsage_Vertex | At1HalBufferUsage_CopyDst);
    LV.raster_setup_bytes=setup_words*sizeof(std::uint32_t);
    if (vb || setup_words || scene_pending()) {
        scene_portrait_close(true);
        scene_commit_party(true,params);
    }
    // Setup rows and the exact immutable viewport share one upload. A bank
    // made for clears/copies without raster runs owns no viewport buffer.
    struct RestoreSetupRows {
        std::size_t count;
        ~RestoreSetupRows() { LV.setups.resize(count); }
    } restore{setup_words};
    LV.raster_views.clear();
    const auto alignment=g_gpu.raster_view_alignment;
    for (const auto &op:LV.ops) {
        if (op.kind!=LOp::Draw || !op.run_count) continue;
        auto &gen=*op.g;
        const auto existing=std::ranges::find(LV.raster_views,gen.raster_view,&SceneWork::RasterView::values);
        if (existing!=LV.raster_views.end()) {
            gen.raster_view_offset=existing->offset;
            continue;
        }
        const auto bytes=LV.setups.size()*sizeof(std::uint32_t);
        const auto offset=(bytes+alignment-1)/alignment*alignment;
        const auto words=std::bit_cast<std::array<std::uint32_t,4>>(gen.raster_view);
        LV.setups.resize(offset/sizeof(std::uint32_t));
        LV.setups.insert(LV.setups.end(),words.begin(),words.end());
        LV.raster_views.push_back({gen.raster_view,offset});
        gen.raster_view_offset=offset;
    }
    const std::uint64_t sb=LV.setups.size()*sizeof(std::uint32_t);
    changed|=grow(LV.sbuf,LV.scap,sb,At1HalBufferUsage_Storage | At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst);
    if (changed) ++LV.render_gen;
    if (g_memlog) memlog::S.upload_bytes += vb + sb, memlog::S.sub_upload += vb + sb;
    if (vb) at1HalQueueWriteBuffer(c.queue,LV.vbuf,0,LV.vertices.data(),vb);
    if (sb) at1HalQueueWriteBuffer(c.queue,LV.sbuf,0,LV.setups.data(),sb);
}

namespace {
bool field_capture_family(const std::uint32_t *s) {
    // Surface ownership resolves the different GS layouts before either
    // format reaches these native R32Uint and Depth32Float attachments.
    return s[3]==PSMCT24 && (s[6]==PSMZ16 || s[6]==PSMZ16S) && (s[7]&0xf0ffffffu)==0x44215u;
}

bool field_capture_material(const Look &look,const std::uint32_t *s) {
    // Shading flags (texture, coordinates, filtering, texture alpha, fog)
    // are evaluated by the ordinary shader during gather. The fold is an
    // explicit CT24 source-over equation with GEQUAL 16-bit Z and
    // GEQUAL/FB_ONLY alpha. The gather stores the per-shape alpha reference.
    constexpr unsigned required=0x0a48u, source_flags=0xe016u;
    return look.native_compose && look.sloped_depth && look.two_pass &&
        !look.scene_rgba8 && (s[0]&~source_flags)==required &&
        s[4]==0u && field_capture_family(s) &&
        s[8]<=255u && s[23]==0xffffu;
}

bool field_capture_material(const Run &run,const std::uint32_t *s) {
    return run.snapshot_afail==1 && s[41]==0u && s[6]==PSMZ16S && field_capture_material(run.look,s);
}

bool field_capture_enabled() {
    static const bool enabled=[] {
        const auto *v=std::getenv("AT1_FIELD_SNAPSHOT_SERIAL_QA");
        return !v || std::string_view(v)!="1";
    }();
    return enabled;
}

struct FieldBatch {
    scene_snapshot_batch::Rect bounds{};
    std::uint64_t sample_count{};
    FieldMetadataBinding metadata;
    const live::LOp *first{};
    At1HalBindGroup live_inputs{};
    At1HalTextureView input_color{},input_depth{};
    bool direct{};
    bool bind_live(At1HalTextureView color,At1HalTextureView depth) {
        if (!field_direct_ok()) return false;
        if (live_inputs && color==input_color && depth==input_depth) return true;
        if (live_inputs) memlog::del_group(std::exchange(live_inputs,nullptr));
        At1HalBindGroupEntry e[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        e[0].binding=9; e[0].textureView=color;
        e[1].binding=10; e[1].textureView=depth;
        e[2].binding=11; e[2].buffer=g_gpu.field_results; e[2].size=field_sample_bytes;
        auto bg=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        bg.layout=g_gpu.field_read_layout; bg.entryCount=std::size(e); bg.entries=e;
        live_inputs=memlog::new_group(g_gpu.ctx->device,&bg);
        input_color=color; input_depth=depth;
        return live_inputs!=nullptr;
    }
    void reset() {
        metadata.reset(); first=nullptr; direct=false; bounds={}; sample_count=0;
    }
    ~FieldBatch() { reset(); if (live_inputs) memlog::del_group(live_inputs); }
};


// One command-state owner per native render pass, shared by source and
// retained scene execution. A new pass starts with no inherited state.
class NativePassCommands {
    At1HalRenderPass pass_{};
    At1HalRenderDrawState state_{};
    bool clip_set_{}, constant_set_{};
public:
    explicit NativePassCommands(At1HalRenderPass pass=nullptr) : pass_(pass) {}
    NativePassCommands(const NativePassCommands &)=delete;
    void reset(At1HalRenderPass pass=nullptr) {
        // The encoder retains applied handles through its submission fence.
        pass_=pass;state_={};clip_set_=constant_set_=false;
    }
    void pipeline(At1HalRenderPipeline value) {
        if (state_.pipeline==value) return;
        state_.pipeline=value;
        state_.setPipeline=true;
    }
    void binding(unsigned slot,At1HalBindGroup group,const std::uint32_t *dynamic=nullptr,unsigned count=1) {
        auto &previous=state_.groups[slot];
        count=dynamic ? std::min(2u,count) : 0u;
        if (previous.group==group && previous.offsetCount==count &&
            (!count || std::equal(dynamic,dynamic+count,previous.offsets))) return;
        previous.group=group;
        previous.offsetCount=count;
        if (count) std::copy_n(dynamic,count,previous.offsets);
        state_.groupMask|=1u<<slot;
    }
    void vertices(unsigned slot,At1HalBuffer buffer,std::uint64_t offset=0,std::uint64_t size=AT1_HAL_WHOLE_SIZE) {
        auto &previous=state_.streams[slot];
        if (previous.buffer==buffer && previous.offset==offset && previous.size==size) return;
        previous={buffer,offset,size};
        state_.vertexMask|=1u<<slot;
    }
    void scissor(std::uint32_t x,std::uint32_t y,std::uint32_t w,std::uint32_t h) {
        const std::array value{x,y,w,h};
        if (clip_set_ && std::equal(value.begin(),value.end(),state_.scissor)) return;
        std::ranges::copy(value,state_.scissor);
        clip_set_=state_.setScissor=true;
    }
    void scissor(const std::uint32_t *s) { scissor(s[0],s[1],s[2],s[3]); }
    void blend(double value) {
        if (constant_set_ && state_.blend.r==value) return;
        state_.blend={value,value,value,value};
        constant_set_=state_.setBlend=true;
    }
    void draw(std::uint32_t count,std::uint32_t first,std::uint32_t instance=0) {
        draw_trace::direct_draw();
        at1HalRenderPassDrawWithState(pass_,&state_,count,1,first,instance);
        state_.setPipeline=state_.setBlend=state_.setScissor=false;
        state_.groupMask=state_.vertexMask=0;
    }
    void draw_indirect(At1HalBuffer arguments,std::uint64_t offset,unsigned draw_capacity,std::uint64_t count_offset,
                       unsigned candidates) {
        draw_trace::indirect_call(candidates,draw_capacity,g_gpu.world_indirect_count);
        if (g_gpu.world_indirect_count)
            at1HalRenderPassDrawIndirectCountWithState(pass_,&state_,arguments,offset,arguments,count_offset,draw_capacity);
        else
            at1HalRenderPassDrawIndirectWithState(pass_,&state_,arguments,offset,draw_capacity);
        state_.setPipeline=state_.setBlend=state_.setScissor=false;
        state_.groupMask=state_.vertexMask=0;
    }
};

struct OrderedFieldDraw {
    const std::uint32_t *scissor{};
    std::uint32_t vertices{}, first{};
    At1HalBindGroup material{};
};

// One executor for source frames and sampled poses: gather per-primitive
// fragments, resolve in tape order, and commit both native planes. The caller
// proves admission and owns/initializes the attachments and sample arena.
template<class At>
void record_ordered_field(At1HalEncoder enc,At1HalRenderPassDescriptor rd,const FieldBatch &field,
                          At1HalBuffer vertices,unsigned count,At at) {
    const unsigned offsets=g_gpu.field_dynamic_meta ? 1u : 0u;
    const auto *offset=offsets ? &field.metadata.offset : nullptr;
    auto gather=rd;
    gather.label=sv("native field gather");
    gather.colorAttachmentCount=1;
    gather.depthStencilAttachment=nullptr;
    auto pass=memlog::begin_render(enc,&gather);
    NativePassCommands commands(pass);
    commands.vertices(0,vertices);
    for (unsigned i=0;i<count;++i) {
        const auto item=at(i);
        commands.pipeline(g_gpu.field_pipelines[0]);
        commands.binding(0,item.material);
        commands.binding(1,field.metadata.group,offset);
        commands.scissor(item.scissor);
        commands.draw(item.vertices,item.first,i);
    }
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);

    const auto box=field.bounds;
    if (field.direct) {
        auto compute=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;
        compute.label=sv("native field direct resolve");
        auto resolver=memlog::begin_compute(enc,&compute);
        at1HalComputePassSetPipeline(resolver,g_gpu.field_resolve);
        at1HalComputePassSetBindGroup(resolver,0,field.live_inputs,0,nullptr);
        at1HalComputePassSetBindGroup(resolver,1,field.metadata.group,offsets,offset);
        at1HalComputePassDispatchWorkgroups(resolver,(box.w+7)/8,(box.h+7)/8,1);
        at1HalComputePassEnd(resolver);
        at1HalComputePassRelease(resolver);
    }

    rd.label=sv("native ordered field resolve");
    pass=memlog::begin_render(enc,&rd);
    commands.reset(pass);
    commands.binding(0,field.direct ? g_gpu.field_write_group : at(0).material);
    commands.binding(1,field.metadata.group,offset);
    commands.scissor(box.x,box.y,box.w,box.h);
    for (unsigned i=0;i<g_gpu.field_write.size();++i) {
        commands.pipeline(field.direct ? g_gpu.field_write[i] : g_gpu.field_pipelines[i+1]);
        commands.draw(3,0);
    }
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);
}

} // namespace

namespace live {
// Separate from scene admission/selection: this observer runs only after an
// actual native sampler draw is encoded. Multiple compatible strips can share
// one source binding and yield one line. No output outside the scene QA range.


// Reuse complete descriptors within one encoding invocation. No pointer key
// outlives the bind group holding its buffers/views, or the current layout.
struct SceneBindingKey {
    At1HalBuffer setup{}, arena{}, view{};
    At1HalTextureView image{};
    At1HalSampler sampler{};
    At1HalTextureView source{}, destination{}, depth{};
    bool world{};
    At1HalBuffer program{};
    At1HalBuffer uv_left{},uv_right{};
    std::uint64_t setup_offset{},setup_size{AT1_HAL_WHOLE_SIZE};
    std::uint64_t view_offset{};
    bool operator==(const SceneBindingKey &) const = default;
};

struct SceneBindingKeyHash {
    std::size_t operator()(const SceneBindingKey &k) const noexcept {
        auto mix = [](std::size_t h, std::uintptr_t v) noexcept {
            h ^= static_cast<std::size_t>(v) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
            return h;
        };
        std::size_t h = static_cast<std::size_t>(k.world);
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.setup));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.arena));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.view));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.image));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.sampler));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.source));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.destination));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.depth));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.program));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.uv_left));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.uv_right));
        h = mix(h,k.setup_offset);
        h = mix(h,k.setup_size);
        h = mix(h,k.view_offset);
        return h;
    }
};

class SceneBindings {
    struct Entry { SceneBindingKey key{}; At1HalBindGroup group{}; std::uint64_t used{}; };
    std::array<Entry,8> entries_{};
    std::uint64_t serial_{};
    unsigned recent_{};
public:
    SceneBindings() = default;
    SceneBindings(const SceneBindings &) = delete;
    ~SceneBindings() { for (auto &entry:entries_) if (entry.group) memlog::del_group(entry.group); }

    template<class Create>
    At1HalBindGroup get(const SceneBindingKey &key, Create create, bool &hit) {
        hit=true;
        const auto use=[&](unsigned i) {
            recent_=i; entries_[i].used=++serial_; return entries_[i].group;
        };
        if (const auto &last=entries_[recent_]; last.group && last.key==key) return use(recent_);
        unsigned victim=0;
        for (unsigned i=0;i<entries_.size();++i) {
            const auto &entry=entries_[i];
            if (entry.group && entry.key==key) return use(i);
            if (!entry.group || (entries_[victim].group && entry.used<entries_[victim].used)) victim=i;
        }
        hit=false;
        auto &entry=entries_[victim];
        if (entry.group) memlog::del_group(std::exchange(entry.group,nullptr));
        entry={key,create(),0};
        return use(victim);
    }
};

// Raster bindings shared by compatible immutable inputs. The texture owner
// is kept visible to TextureDecoder::cache_usage;
// external feedback/destination snapshots never enter this cache. Clear it
// before retiring native surface/texture owners, not several frames later.
// Fixed four-way sets avoid heap churn and a full-cache scan on every miss.
class SourceSceneBindings {
    struct Entry {
        SceneBindingKey key{};
        std::shared_ptr<DecodedTexture> texture;
        At1HalBindGroup group{};
        std::uint64_t used{};
    };
    static constexpr unsigned ways=4, sets=8;
    std::array<Entry,ways*sets> entries_{};
    std::uint64_t serial_{},render_gen_{};
    Entry *recent_{};
public:
    SourceSceneBindings()=default;
    SourceSceneBindings(const SourceSceneBindings &)=delete;
    ~SourceSceneBindings(){clear();}
    void clear() {
        if(!recent_)return;
        for(auto &entry:entries_) {
            if(entry.group)memlog::del_group(entry.group);
            entry={};
        }
        recent_=nullptr;serial_=0;
    }
    void begin_source(std::uint64_t render_gen) {
        if(render_gen_!=render_gen) {clear();render_gen_=render_gen;}
    }
    template<class Create>
    At1HalBindGroup get(const SceneBindingKey &key,const std::shared_ptr<DecodedTexture> &texture,
                         Create create,bool &hit) {
        hit=true;
        const auto use=[&](Entry &entry) {
            recent_=&entry;entry.used=++serial_;return entry.group;
        };
        if(recent_ && recent_->group && recent_->key==key)return use(*recent_);
        auto *set=entries_.data()+(SceneBindingKeyHash{}(key)&(sets-1))*ways;
        auto *victim=set;
        for(unsigned i=0;i<ways;++i) {
            auto &entry=set[i];
            if(entry.group && entry.key==key)return use(entry);
            if(!entry.group || (victim->group && entry.used<victim->used))victim=&entry;
        }
        hit=false;
        // A failed admission must neither corrupt the old cache entry nor
        // release its group twice on a later clear.
        const auto group=create();
        if(!group)return nullptr;
        if(victim->group)memlog::del_group(victim->group);
        *victim={key,texture,group,0};
        return use(*victim);
    }
};
static SourceSceneBindings &source_scene_bindings() {
    static SourceSceneBindings instance;
    return instance;
}
static SourceSceneBindings &world_scene_bindings() {
    // Material/geometry pages make these descriptors independent of the
    // individual World material owner. Keep one bounded index across source
    // and interpolated frames, with actual resources retained by the group.
    static SourceSceneBindings instance;
    return instance;
}
static FieldMetadataGroups &source_field_metadata_groups() {
    // Only the arena page descriptor is persistent; FieldBatch itself
    // contains raw pointers into the current tape and must stay local.
    static FieldMetadataGroups instance;
    return instance;
}
void reset_scene_binding_caches() {
    source_scene_bindings().clear();
    world_scene_bindings().clear();
    source_field_metadata_groups().reset();
}

At1HalBindGroup create_scene_material_group(const SceneBindingKey &key) {
    At1HalBindGroupEntry entries[11]{};
    constexpr unsigned bindings[]{0,1,2,4,5,6,7,8,9,10,11};
    for (unsigned i=0;i<std::size(entries);++i) {
        entries[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;
        entries[i].binding=bindings[i];entries[i].size=AT1_HAL_WHOLE_SIZE;
    }
    entries[0].buffer=key.setup; entries[1].buffer=key.arena; entries[2].buffer=key.view;
    entries[0].offset=key.setup_offset;entries[0].size=key.setup_size;
    entries[2].offset=key.view_offset;
    entries[2].size=key.world ? sizeof(WorldUniform) : 4*sizeof(float);
    entries[3].textureView=key.image; entries[4].sampler=key.sampler;
    entries[5].textureView=key.source; entries[6].textureView=key.destination; entries[7].textureView=key.depth;
    entries[8].buffer=key.program;entries[8].size=sizeof(WorldModelUniform);
    entries[9].buffer=key.uv_left ? key.uv_left : LV.dummy_buf;
    entries[10].buffer=key.uv_right ? key.uv_right : LV.dummy_buf;
    auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout=key.world ? g_gpu.world_layout : g_gpu.render_layout;
    desc.entryCount=key.world ? 11u : 8u; desc.entries=entries;
    return memlog::new_group(g_gpu.ctx->device,&desc);
}

At1HalBindGroup create_fork_alpha_group(std::uint64_t view_offset,At1HalTextureView retained) {
    auto setup=AT1_HAL_BIND_GROUP_ENTRY_INIT;
    setup.binding=0;setup.buffer=LV.sbuf;setup.size=LV.raster_setup_bytes;
    auto viewport=AT1_HAL_BIND_GROUP_ENTRY_INIT;
    viewport.binding=2;viewport.buffer=LV.sbuf;viewport.offset=view_offset;viewport.size=4*sizeof(float);
    auto alpha=AT1_HAL_BIND_GROUP_ENTRY_INIT;
    alpha.binding=7;alpha.textureView=retained;
    const At1HalBindGroupEntry entries[]{setup,viewport,alpha};
    auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout=g_gpu.fork_alpha_layout;
    desc.entryCount=std::size(entries);desc.entries=entries;
    return memlog::new_group(g_gpu.ctx->device,&desc);
}

WorldParameters own_world_uv_slice(NativeBufferSlice slice) {
    at1HalBufferAddRef(slice.buffer);
    return {slice,SceneBuffer(slice.buffer,[](At1HalBuffer buffer){at1HalBufferRelease(buffer);})};
}

std::shared_ptr<WorldUvResident> materialize_world_uv(At1HalEncoder encoder,
        const scene_source::WorldUvExpression &expression,WorldModelUniform program,
        const scene_source::Matrix &model,const std::shared_ptr<const WorldUvResident> &dependency,
        const std::function<void()> &before_compute,WorldUvComputeBatch &batch,bool source_value=false) {
    auto result=std::make_shared<WorldUvResident>();result->device=LV.ctx.device;
    if(expression.kind==scene_source::WorldUvExpression::Kind::constant) {
        auto &entry=world_uv_literals[expression.literal];
        result->number=entry.lock();
        if(!result->number) {
            auto number=std::make_shared<WorldUvNumber>();
            number->value=own_world_uv_slice(world_uv_constants.upload(LV.ctx.device,
                {expression.literal[0],expression.literal[1],0,0}));
            result->number=number;entry=number;
            // Only live numeric leases are interned. Retire a few dead keys
            // per new value without scanning a changing scene every frame.
            for(unsigned i=0;i<8 && !world_uv_literals.empty();++i) {
                auto old=world_uv_literals.upper_bound(world_uv_literal_cursor);
                if(old==world_uv_literals.end())old=world_uv_literals.begin();
                world_uv_literal_cursor=old->first;
                if(old->second.expired())world_uv_literals.erase(old);
            }
        }
        result->value=result->number->value;result->arena=result->number->arena;
        return result;
    }
    if(!expression.geometry || !expression.program || !expression.geometry->count ||
       expression.vertex>=expression.geometry->count || expression.geometry->count>expression.geometry->vertices.size())
        throw std::runtime_error("Native UV value has an invalid authored vertex");
    scene_source::WorldDraw object;
    object.geometry=expression.geometry;object.program=expression.program;
    // A full source list may contain a non-raster tail. It owns a separate
    // lease while sharing the same real allocation address for retirement.
    const auto key=SceneWork::WorldResourceKey{expression.lifetime,
        expression.resource^0x0080000000000000ull,expression.geometry->variant};
    const auto resident=LV.world_resources.get(key,object.geometry,[&] { return resident_mesh(object.geometry); });
    const auto &mesh=*resident;
    WorldUniform state{};state.model=model;state.metadata_words=mesh.metadata_words;
    state.floor_info[2]=mesh.first_vertex;state.floor_info[3]=mesh.local_words;
    state.xy_kind[2]=float(1u|(mesh.normal_prefix ? 2u : 0u));
    program.info[2]=program.info[3]=0;
    if(dependency) {
        program.info[2]=unsigned(dependency->value.slice.offset/16);
        program.info[3]=0x80000000u|program.info[2];program.eye[3]=0;
    }
    WorldUvCalculation *calculation=nullptr;
    if(source_value) {
        auto &owner=LV.world_states[{expression.lifetime,expression.instance}];
        owner.resource=expression.resource;
        calculation=&owner.uv_values[(std::uint64_t(expression.vertex)<<3)|unsigned(expression.kind)];
        const auto same_dependency=dependency ? calculation->dependency.slice.buffer==dependency->value.slice.buffer &&
            calculation->dependency.slice.offset==dependency->value.slice.offset : !calculation->dependency;
        if(calculation->result && calculation->geometry==expression.geometry && same_dependency &&
           !std::memcmp(&calculation->state,&state,sizeof(state)) &&
           !std::memcmp(&calculation->program,&program,sizeof(program))) {
            result->number=calculation->result;result->value=result->number->value;result->arena=result->number->arena;
            return result;
        }
    }
    if (before_compute) before_compute();
    const auto pose=upload_world_parameters(state);
    const auto parameters=upload_world_model(program);
    // Alternating arenas keep input and output storage bindings disjoint,
    // including several dependencies encoded before a queue submission.
    result->arena=dependency ? 1u-dependency->arena : 0u;
    result->value=own_world_uv_slice(world_uv_values[result->arena].reserve(LV.ctx.device));
    const auto operation=world_uv_operations.upload(LV.ctx.device,
        {expression.vertex,unsigned(expression.kind),unsigned(result->value.slice.offset/16),0});
    if(!g_gpu.world_uv_pipeline) {
        auto descriptor=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        descriptor.label=sv("native source UV value");descriptor.layout=g_gpu.world_uv_pl;
        descriptor.compute.module=g_gpu.render_module;descriptor.compute.entryPoint=sv("resolve_world_uv");
        g_gpu.world_uv_pipeline=at1HalDeviceCreateComputePipeline(LV.ctx.device,&descriptor);
        if(!g_gpu.world_uv_pipeline)throw std::runtime_error("Cannot create native UV value pipeline");
    }
    if(!mesh.uv_bindings)mesh.uv_bindings=std::make_shared<SceneBindings>();
    SceneBindingKey input{};input.arena=mesh.storage.get();input.view=pose.slice.buffer;
    input.program=parameters.slice.buffer;
    input.uv_left=input.uv_right=dependency ? dependency->value.slice.buffer : LV.dummy_buf;
    bool hit=false;
    const auto inputs=mesh.uv_bindings->get(input,[&] {
        std::array<At1HalBindGroupEntry,5> entries{};
        constexpr std::array ids{1u,2u,9u,10u,11u};
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;entries[i].binding=ids[i];entries[i].size=AT1_HAL_WHOLE_SIZE;}
        entries[0].buffer=input.arena;entries[1].buffer=input.view;entries[1].size=sizeof(WorldUniform);
        entries[2].buffer=input.program;entries[2].size=sizeof(WorldModelUniform);
        entries[3].buffer=input.uv_left;entries[4].buffer=input.uv_right;
        auto descriptor=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;descriptor.layout=g_gpu.world_uv_inputs;
        descriptor.entryCount=entries.size();descriptor.entries=entries.data();
        return memlog::new_group(LV.ctx.device,&descriptor);
    },hit);
    static SceneBindings output_bindings;
    SceneBindingKey output{};output.arena=result->value.slice.buffer;output.view=operation.buffer;
    const auto outputs=output_bindings.get(output,[&] {
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        entries[0].binding=0;entries[0].buffer=output.arena;entries[0].size=AT1_HAL_WHOLE_SIZE;
        entries[1].binding=1;entries[1].buffer=output.view;entries[1].size=16;
        auto descriptor=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;descriptor.layout=g_gpu.world_uv_outputs;
        descriptor.entryCount=2;descriptor.entries=entries;
        return memlog::new_group(LV.ctx.device,&descriptor);
    },hit);
    const auto pass=batch.begin(encoder);
    const std::array offsets{unsigned(pose.slice.offset),unsigned(parameters.slice.offset)};
    const auto operation_offset=unsigned(operation.offset);
    at1HalComputePassSetBindGroup(pass,0,inputs,offsets.size(),offsets.data());
    at1HalComputePassSetBindGroup(pass,1,outputs,1,&operation_offset);
    at1HalComputePassDispatchWorkgroups(pass,1,1,1);
    auto number=std::make_shared<WorldUvNumber>();number->value=result->value;number->arena=result->arena;
    result->number=number;
    if(calculation) {
        calculation->geometry=expression.geometry;calculation->state=state;calculation->program=program;
        calculation->dependency=dependency ? dependency->value : WorldParameters{};calculation->result=number;
    }
    return result;
}

std::shared_ptr<const WorldUvResident> resolve_world_uv_value(At1HalEncoder encoder,
        const std::shared_ptr<scene_source::WorldUvValue> &value,const std::function<void()> &before_compute,
        WorldUvComputeBatch *batch) {
    if(!value)return {};
    std::shared_ptr<const scene_source::WorldUvExpression> expression;
    {
        std::lock_guard lock(value->mutex);
        if(const auto resident=std::dynamic_pointer_cast<const WorldUvResident>(value->resident)) {
            if(resident->device!=LV.ctx.device)throw std::runtime_error("Native UV value belongs to a retired device");
            return resident;
        }
        expression=value->source;
    }
    if(!expression)throw std::runtime_error("Native UV value has no source or resident lease");
    WorldUvComputeBatch local;
    if (!batch) batch=&local;
    const auto dependency=expression->program ? resolve_world_uv_value(encoder,expression->program->uv,before_compute,batch) : nullptr;
    scene_source::WorldDraw object;object.program=expression->program;
    auto result=materialize_world_uv(encoder,*expression,world_model_uniform(object),expression->model,
        dependency,before_compute,*batch,true);
    // Only a producer within this source frame can move with its camera.
    // Older untouched history is a captured numeric value, not another scene.
    if(expression->frame==value->frame)result->sampled_source=expression;
    {
        std::lock_guard lock(value->mutex);
        value->resident=result;value->source.reset();
    }
    return result;
}

std::shared_ptr<const WorldUvResident> retained_world_uv_value(
        const std::shared_ptr<scene_source::WorldUvValue> &value) {
    if(!value)return {};
    std::lock_guard lock(value->mutex);
    const auto resident=std::dynamic_pointer_cast<const WorldUvResident>(value->resident);
    if(!resident || resident->device!=LV.ctx.device)
        throw std::runtime_error("Optional motion UV endpoint not resident");
    return resident;
}

std::shared_ptr<const WorldUvResident> sample_world_uv_value(At1HalEncoder encoder,
        const std::shared_ptr<scene_source::WorldUvValue> &left,
        const std::shared_ptr<scene_source::WorldUvValue> &right,double alpha,
        const std::function<void()> &before_compute,WorldUvComputeBatch *batch) {
    const auto a=retained_world_uv_value(left);
    if(!a || alpha<=0 || !right)return a;
    const auto b=retained_world_uv_value(right);
    if(alpha>=1)return b;
    if(a==b)return a;
    if(a->sampled_result && a->sampled_right.lock()==b && a->sampled_alpha==alpha)return a->sampled_result;
    const auto &x=a->sampled_source,&y=b->sampled_source;
    if(!x || !y || x->kind!=y->kind || x->lifetime!=y->lifetime || x->instance!=y->instance ||
       x->geometry!=y->geometry || x->vertex!=y->vertex)return a;
    WorldUvComputeBatch local;
    if (!batch) batch=&local;
    std::shared_ptr<WorldUvResident> result;
    if(x->kind==scene_source::WorldUvExpression::Kind::constant) {
        if(!x->interpolate_literal || !y->interpolate_literal || x->resource!=y->resource)return a;
        auto value=*x;
        const auto number=[](std::uint32_t word) {
            const auto magnitude=std::min(word&0x7fffffffu,0x7f7fffffu);
            return std::bit_cast<float>((word&0x80000000u)|(magnitude>=0x00800000u ? magnitude : 0u));
        };
        for(unsigned i=0;i<2;++i)value.literal[i]=std::bit_cast<std::uint32_t>(std::lerp(number(x->literal[i]),number(y->literal[i]),float(alpha)));
        result=materialize_world_uv(encoder,value,{},value.model,{},before_compute,*batch);
    } else {
        if(!x->program || !y->program || x->program->program!=y->program->program ||
           x->camera.identity!=y->camera.identity || x->camera.generation!=y->camera.generation)return a;
        scene_source::WorldDraw first,last;
        first.source.camera=x->camera;first.model=x->model;first.program=x->program;
        last.source.camera=y->camera;last.model=y->model;last.program=y->program;
        const auto model=scene_camera::evaluate_transform(x->model,y->model,alpha);
        if(!model)return a;
        const auto dependency=sample_world_uv_value(encoder,x->program->uv,y->program->uv,alpha,before_compute,batch);
        result=materialize_world_uv(encoder,*x,sample_world_model(first,last,alpha),*model,dependency,before_compute,*batch);
    }
    // A compute result belongs to this optional encoder until submission.
    // Publishing it on the endpoint would let a cancelled recording poison
    // future samples. Only CPU literals (written directly to the queue) can
    // be safely interned across optional encoders.
    if(x->kind==scene_source::WorldUvExpression::Kind::constant) {
        a->sampled_right=b;a->sampled_alpha=alpha;a->sampled_result=result;
    }
    return result;
}

static bool same_world_motion_chart(const scene_source::WorldDraw &a,const scene_source::WorldDraw &b) {
    return a.space==b.space && a.source.camera.identity==b.source.camera.identity &&
        a.source.camera.generation==b.source.camera.generation;
}

bool OrderedSceneFrame::moves_to(const MotionScene &other) const noexcept try {
    const auto *right=dynamic_cast<const OrderedSceneFrame *>(&other);
    if(right && evaluated_successor.lock()==right->identity)return evaluated_motion;
    const bool traced=trace || (right && right->trace);
    unsigned changed=0,matched=0;
    const auto result=[&](const char *reason,bool accepted=false) {
        if(right) {evaluated_successor=right->identity;evaluated_motion=accepted;}
        if(traced) std::fprintf(stderr,"[motion-pair] left=%llu right=%llu result=%s matched=%u changed=%u effects=%zu world_nodes=%zu\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(right ? right->picture : 0),reason,
            matched,changed,authored_nodes.size(),world_nodes.size());
        return accepted;
    };
    if(!right || right->device!=device || continuity!=right->continuity || width!=right->width || height!=right->height ||
       logical_w!=right->logical_w || logical_h!=right->logical_h || projection!=right->projection || scale!=right->scale)
        return result("continuity-or-chart");
    for(const auto &[key,node]:world_nodes) {
        const auto found=right->world_nodes.find(key);
        if(found==right->world_nodes.end())continue;
        const auto &a=node->source.object,&b=found->second->source.object;
        if (!same_world_motion_chart(a,b)) continue;
        ++matched;
        if (a.source.camera.view!=b.source.camera.view || a.source.camera.projection!=b.source.camera.projection ||
            a.source.anchor!=b.source.anchor || a.source.billboard!=b.source.billboard ||
            a.model!=b.model || a.tint!=b.tint || a.fog!=b.fog || a.particle!=b.particle ||
            a.floor_plane_count!=b.floor_plane_count || a.floor_planes!=b.floor_planes ||
            !same_world_program(a,b)) {
            ++changed;
            if (!traced) return result("moving",true);
        }
    }
    for(const auto &[key,node]:authored_nodes) {
        const auto found=right->authored_nodes.find(key);
        if(found!=right->authored_nodes.end()) {
            ++matched;
            if (scene_motion_renderer().moves_to(*node,*found->second)) {
                ++changed;
                if (!traced) return result("moving",true);
            }
        }
    }
    return result(changed ? "moving" : matched ? "stationary" : "no-matching-part",changed!=0);
} catch(const std::bad_alloc &) {return false;}

// One raster contract for ordinary sources and sampled poses. Variants
// resolve once per run; alpha/PABE/Z finish in authored order per shape.
struct RasterPipelines {
    At1HalRenderPipeline color{},depth{},alpha{},unblended{};
    bool complete(const Look &look) const {
        return color && (!look.two_pass || depth) && (!look.alpha_two || alpha) &&
            (look.pabe_pass!=1 || unblended);
    }
};

RasterPipelines prepare_raster_pipelines(const Look &look,WorldPath path=WorldPath::none,PipelineUse use=PipelineUse::Draw) {
    return {
        pipeline_for(look,false,false,nullptr,use,path),
        look.two_pass ? pipeline_for(look,true,false,nullptr,use,path) : nullptr,
        look.alpha_two ? pipeline_for(look,false,true,nullptr,use,path) : nullptr,
        look.pabe_pass==1 ? pipeline_for(pabe_unblended(look),false,false,nullptr,use,path) : nullptr,
    };
}

template<class Draw>
void record_split_shapes(const Run &run,const Look &look,std::uint32_t at,Draw &&draw,
                         WorldPath path=WorldPath::none,PipelineUse use=PipelineUse::Draw,
                         const RasterPipelines *prepared=nullptr) {
    if (!run.shapes) return;
    const bool fixed=run.counts.empty();
    const auto stride=fixed ? run.vertices/run.shapes : 0;
    const auto [color,depth,alpha,unblended]=prepared ? *prepared : prepare_raster_pipelines(look,path,use);
    const auto plain=look.pabe_pass==1 ? pabe_unblended(look) : Look{};
    for (unsigned i=0;i<run.shapes;++i) {
        const auto count=fixed ? stride : run.counts[i];
        if (look.alpha_two) draw(alpha,look,false,true,at,count);
        draw(color,look,false,false,at,count);
        if (look.pabe_pass==1) draw(unblended,plain,false,false,at,count);
        if (look.two_pass) draw(depth,look,true,false,at,count);
        at+=count;
    }
}

scene_snapshot_batch::Rect clamp_world_sample_bounds(scene_snapshot_batch::Rect box,const WorldUniform &state,
        const std::array<float,2> &lo,const std::array<float,2> &hi) {
    auto values=std::array{box.x,box.y,box.w,box.h};
    for (unsigned axis=0;axis<2;++axis) {
        const auto density=axis ? double(state.rect[2])/state.rect[1] : double(state.parameters[1])/state.rect[0];
        const auto first=std::max(double(values[axis]),std::floor(double(lo[axis])*density)-3);
        const auto last=std::min(double(values[axis])+values[axis+2],std::ceil(double(hi[axis])*density)+3);
        if (last<=first) return {};
        values[axis]=static_cast<std::uint32_t>(first);
        values[axis+2]=static_cast<std::uint32_t>(last-first);
    }
    return {values[0],values[1],values[2],values[3]};
}

scene_snapshot_batch::Rect particle_sample_bounds(scene_snapshot_batch::Rect box,const WorldUniform &packed) {
    std::array<float,2> lo{INFINITY,INFINITY},hi{-INFINITY,-INFINITY};
    for(const auto &corner:packed.billboard) {
        if(!scene_source::finite(corner)) return box;
        for(unsigned axis=0;axis<2;++axis) {
            const auto fixed=fp::to_fixed(std::bit_cast<std::uint32_t>(corner[axis]),4)&65535u;
            float value=(float(fixed)-packed.xy_kind[axis])/16.f;
            if(axis==0 && packed.rect[3]!=1.f) {
                const float center=packed.rect[0]*0.5f;
                value=std::fma(value-center,packed.rect[3],center);
            }
            lo[axis]=std::min(lo[axis],value);hi[axis]=std::max(hi[axis],value);
        }
    }
    return clamp_world_sample_bounds(box,packed,lo,hi);
}

// Project the immutable resource's bounds to limit ordered snapshots.
// Both source and sampled draws project and rasterize the fan's surviving
// corners on the GPU.
template<bool prove_empty=false>
scene_snapshot_batch::Rect world_sample_bounds(const WorldInstance &node,const WorldUniform &state,
                                                const scene_source::Camera &camera) {
    const auto &clip=node.scissor;
    auto box=scene_snapshot_batch::Rect{clip[0],clip[1],clip[2],clip[3]};
    const auto multiply=[](const scene_source::Matrix &matrix,const scene_source::Vector &v,bool magnitude=false) {
        scene_source::Vector result{};
        for (unsigned row=0;row<4;++row) for (unsigned col=0;col<4;++col)
            result[row]+=magnitude ? std::abs(matrix[col][row])*std::abs(v[col]) : matrix[col][row]*v[col];
        return result;
    };
    const bool billboard=(unsigned(state.xy_kind[2])&1u)==0;
    auto basis=state.billboard;
    basis[3]=multiply(camera.view,basis[3]);
    auto magnitude_basis=state.billboard;
    if constexpr (prove_empty) magnitude_basis[3]=multiply(camera.view,magnitude_basis[3],true);
    std::array<float,2> lo{INFINITY,INFINITY},hi{-INFINITY,-INFINITY};
    for (unsigned corner=0;corner<8;++corner) {
        scene_source::Vector local{};
        for (unsigned axis=0;axis<3;++axis) local[axis]=node.mesh->bounds[(corner>>axis)&1u][axis];
        local[3]=1;
        const auto view=multiply(billboard ? basis : camera.view,multiply(state.model,local));
        const auto p=multiply(camera.projection,view);
        if (!scene_source::finite(p) || p[3]<=0.f) return box; // near crossing: GPU owns clipping
        scene_source::Vector error{};
        if constexpr (prove_empty) {
            // Bound either matrix grouping used by the CPU and shader, as in
            // indirect_visible. A cancellation or a near-plane crossing keeps the draw.
            const auto view_bound=multiply(billboard ? magnitude_basis : camera.view,
                                           multiply(state.model,local,true),true);
            const auto clip_bound=multiply(camera.projection,view_bound,true);
            for (unsigned axis=0;axis<4;++axis) error[axis]=clip_bound[axis]*0x1p-12f+1.e-6f;
            if (!scene_source::finite(error) || !(p[3]>2.f*error[3])) return box;
        }
        for (unsigned axis=0;axis<2;++axis) {
            const float projected=p[axis]/p[3];
            float value=(projected*16.f-state.xy_kind[axis])/16.f;
            if (!axis) value=scene_project_x(value,unsigned(state.rect[0]),state.rect[3]);
            float padding=0.f;
            if constexpr (prove_empty) {
                const float quotient=(error[axis]+std::abs(projected)*error[3])/(p[3]-error[3]);
                const float aperture=axis ? 1.f : state.rect[3];
                // The shader snaps to 1/16 logical pixel before applying the aperture.
                padding=(quotient+1.f/16.f)*aperture+0x1p-16f*(std::abs(value)+state.rect[axis]);
                if (!std::isfinite(value) || !std::isfinite(padding)) return box;
            }
            lo[axis]=std::min(lo[axis],value-padding); hi[axis]=std::max(hi[axis],value+padding);
        }
    }
    return clamp_world_sample_bounds(box,state,lo,hi);
}

// Input charts of the ordinary HiP model programs are model_compose(camera,
// model) followed by model_product and the 16-bit GS coordinate conversion.
// Snapshot sampling is pixel-local, so a conservative raster box covers
// both previous attachments without changing their ordered update.
class HipSnapshotProjection {
    struct Interval {
        double center{},error{};
        double low() const {return center-error;}
        double high() const {return center+error;}
    };
    using Corner=std::array<Interval,3>; // GS X/Y and positive homogeneous W
    std::array<std::array<double,4>,3> chart_{},magnitude_{};
    std::array<float,4> clip_;
    bool check_winding_;
    // Strip and fan primitives reuse two source corners. Retain even failed
    // projections, so a pole/clip boundary does not cause repeated work.
    std::array<std::optional<Corner>,3> corners_{};
    unsigned next_triangle_{};

    // Covers f32 dot-product composition, division and contraction over the
    // bounded chart, including hardware which flushes subnormal intermediates.
    static double margin(double magnitude) {return magnitude*0x1p-16+0x1p-20;}
    static bool bounded(const scene_source::Vector &v) {
        return std::ranges::all_of(v,[](float n) {return std::abs(n)<=0x1p24f;});
    }
    static Interval difference(Interval a,Interval b) {
        const auto error=a.error+b.error;
        return {a.center-b.center,error+margin(std::abs(a.center)+std::abs(b.center)+error)};
    }
    static Interval product(Interval a,Interval b) {
        const auto error=std::abs(a.center)*b.error+std::abs(b.center)*a.error+a.error*b.error;
        return {a.center*b.center,error+margin(std::abs(a.center*b.center)+error)};
    }

    std::optional<Corner> project(const scene_source::Vector &position) const {
        const scene_source::Vector point{position[0],position[1],position[2],1};
        if (!bounded(point)) return {};
        Corner result;
        for (unsigned row=0;row<3;++row) {
            double value=0,magnitude=0;
            for (unsigned col=0;col<4;++col) {
                value+=chart_[row][col]*point[col];
                magnitude+=magnitude_[row][col]*std::abs(double(point[col]));
            }
            result[row]={value,margin(magnitude)};
        }
        const auto w=result[2];
        if (w.low()<=0x1p-20) return {};
        for (unsigned axis=0;axis<2;++axis) {
            const auto v=result[axis];
            const auto center=v.center/w.center;
            const auto error=(v.error+std::abs(center)*w.error)/w.low();
            result[axis]={center,error+margin(std::abs(center)+error)};
            // Crossing the mask boundary can wrap part of a triangle to
            // the opposite side of the raw GS screen chart.
            if (result[axis].low()<0 || result[axis].high()>=4096) return {};
        }
        return result;
    }

    // Some programs reject the entire triangle when a corner fails their
    // clip test. If CPU intervals straddle a threshold at any corner, the
    // ordinary full-bounds path covers even a mixed rejected vertex.
    int inside(const Corner &corner) const {
        const std::array tests{product(difference(corner[0],{2048,0}),{clip_[0],0}),
            product(difference(corner[1],{2048,0}),{clip_[1],0}),difference({clip_[2],0},corner[2])};
        const auto limit=std::abs(clip_[3]);
        bool uncertain=false;
        for (const auto &test:tests) {
            if (test.low()>limit || test.high()<-limit) return -1;
            uncertain|=test.high()>=limit || test.low()<=-limit;
        }
        return uncertain ? 0 : 1;
    }

public:
    struct Primitive {
        scene_snapshot_batch::Footprint footprint{};
        std::array<unsigned,3> indices{};
    };

    static bool supports(const WorldUniform &state,const WorldModelUniform &model) {
        const auto program=model.info[0];
        return (program==6 || program==7 || program==9 || program==10) &&
            std::ranges::all_of(model.camera,bounded) && std::ranges::all_of(state.model,bounded) &&
            bounded(model.clip) && bounded(state.xy_kind) &&
            state.xy_kind[3]==0 && state.parameters[2]==0 && !state.floor_info[0] &&
            state.rect[3]>0 && state.rect[3]<=2 &&
            std::ranges::all_of(std::array{state.rect[0],state.rect[1],state.rect[2],state.parameters[1]},
                [](float extent) {return extent>=1 && extent<=16384;});
    }
    HipSnapshotProjection(const WorldUniform &state,const WorldModelUniform &model)
        :clip_(model.clip),check_winding_(model.info[0]==6 || model.info[0]==9) {
        constexpr std::array rows{0u,1u,3u};
        for (unsigned row=0;row<3;++row) for (unsigned col=0;col<4;++col)
            for (unsigned i=0;i<4;++i) {
                const auto term=double(model.camera[i][rows[row]])*state.model[col][i];
                chart_[row][col]+=term;
                magnitude_[row][col]+=std::abs(term);
            }
    }
    Primitive primitive(scene_snapshot_batch::Rect full,const WorldUniform &state,
            const scene_source::WorldGeometry &mesh,unsigned triangle) {
        using Topology=scene_source::WorldTopology;
        const auto local=mesh.topology==Topology::triangles ? triangle*3 : triangle;
        const unsigned first=mesh.topology==Topology::fan ? 0 : local;
        Primitive result{{full,{},false},{first,local+1,local+2}};
        if (triangle && triangle==next_triangle_ && mesh.topology!=Topology::triangles) {
            if (mesh.topology==Topology::strip) corners_[0]=corners_[1];
            corners_[1]=corners_[2];
        } else {
            corners_[0]=project(mesh.vertices[first].local);
            corners_[1]=project(mesh.vertices[local+1].local);
        }
        corners_[2]=project(mesh.vertices[local+2].local);
        next_triangle_=triangle+1;
        const auto &[a,b,c]=corners_;
        if (!a || !b || !c) return result;
        const std::array clips{inside(*a),inside(*b),inside(*c)};
        if (std::ranges::find(clips,-1)!=clips.end()) return {};
        if (std::ranges::find(clips,0)!=clips.end()) return result;
        if (check_winding_) {
            const auto left=product(difference((*b)[0],(*a)[0]),difference((*c)[1],(*a)[1]));
            const auto right=product(difference((*b)[1],(*a)[1]),difference((*c)[0],(*a)[0]));
            const auto area=difference(left,right);
            if (area.low()<=0 && area.high()>=0) return result;
        }
        std::array<float,2> lo,hi;
        for (unsigned axis=0;axis<2;++axis) {
            // Fixed-point GS positions can truncate down by one subpixel.
            const auto bias=double(state.xy_kind[axis])/16;
            lo[axis]=float(std::min({(*a)[axis].low(),(*b)[axis].low(),(*c)[axis].low()})-bias-1.0/16);
            hi[axis]=float(std::max({(*a)[axis].high(),(*b)[axis].high(),(*c)[axis].high()})-bias);
        }
        const auto center=state.rect[0]*0.5f;
        lo[0]=std::fma(lo[0]-center,state.rect[3],center);
        hi[0]=std::fma(hi[0]-center,state.rect[3],center);
        result.footprint.bounds=clamp_world_sample_bounds(full,state,lo,hi);

        // The shared raster helper assumes <=1 pixel of position error.
        // Include GS truncation, the aperture/viewport f32 operations and
        // reserve a quarter pixel for raster rounding. Only unclipped
        // vertices may participate in a shared-edge proof.
        const std::array<double,2> extent{state.parameters[1],state.rect[2]};
        const std::array density{extent[0]/state.rect[0],extent[1]/state.rect[1]};
        result.footprint.inside=true;
        for (unsigned i=0;i<3;++i) {
            const auto &corner=*corners_[i];
            std::array<double,2> pixel{};
            for (unsigned axis=0;axis<2;++axis) {
                const auto bias=double(state.xy_kind[axis])/16;
                const auto aperture=axis ? 1.0 : double(state.rect[3]);
                const auto origin=axis ? 0.0 : double(center);
                const auto v=(corner[axis].center-bias-origin)*aperture+origin;
                pixel[axis]=v*density[axis];
                const auto error=(corner[axis].error+1.0/16)*aperture*density[axis]+
                    (std::abs(corner[axis].center)+std::abs(bias)+2*origin+
                     double(state.rect[axis]))*aperture*density[axis]*0x1p-20;
                result.footprint.inside &= error<=0.75 &&
                    pixel[axis]>scene_snapshot_batch::raster_pad &&
                    pixel[axis]<extent[axis]-scene_snapshot_batch::raster_pad;
            }
            result.footprint.xy[i]={pixel[0],pixel[1]};
        }
        return result;
    }

    static bool disjoint(const Primitive &a,const Primitive &b,const scene_source::WorldGeometry &mesh) {
        using namespace scene_snapshot_batch;
        if (!snapshot_conflict(a.footprint.bounds,color,b.footprint.bounds,color)) return true;
        if (!a.footprint.inside || !b.footprint.inside) return false;
        // Equal CPU projections alone do not prove an invariant GPU edge:
        // distinct source points could round to the same chart position.
        // The ordinary model shader's position depends only on local XYZ
        // and the shared uniforms, and its clip-space output is invariant.
        for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j) {
            if (a.footprint.xy[i]!=b.footprint.xy[j] || a.indices[i]==b.indices[j]) continue;
            const auto &p=mesh.vertices[a.indices[i]].local;
            const auto &q=mesh.vertices[b.indices[j]].local;
            for (unsigned axis=0;axis<3;++axis)
                if (std::bit_cast<std::uint32_t>(p[axis])!=std::bit_cast<std::uint32_t>(q[axis])) return false;
        }
        return scene_snapshot_batch::disjoint(a.footprint,b.footprint);
    }
};

struct WorldAttachments {
    At1HalTexture color{},exact{},shadow{},depth_snapshot{};
    At1HalTextureView color_view{},exact_view{},depth_view{},shadow_view{},depth_snapshot_view{};
    At1HalRenderPassDescriptor pass(std::array<At1HalRenderPassColorAttachment,2> &colors,
            At1HalRenderPassDepthStencilAttachment &z) const {
        colors[0].view=color_view;
        colors[1].view=exact_view;
        for (auto &a:colors) { a.loadOp=At1HalLoadOp_Load; a.storeOp=At1HalStoreOp_Store; }
        z.view=depth_view; z.depthLoadOp=At1HalLoadOp_Load; z.depthStoreOp=At1HalStoreOp_Store;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.label=sv("native resident world");
        desc.colorAttachmentCount=exact_view ? colors.size() : 1; desc.colorAttachments=colors.data();
        desc.depthStencilAttachment=depth_view ? &z : nullptr;
        return desc;
    }
};

struct WorldBindingTelemetry {
    unsigned hits{},creates{};
    void record(bool hit) { ++(hit ? hits : creates); }
    void trace(const char *route,std::uint64_t frame) const {
        std::fprintf(stderr,"[world-bindings] route=%s frame=%llu hits=%u creates=%u\n",
            route,static_cast<unsigned long long>(frame),hits,creates);
    }
};

enum WorldBucketSplit : unsigned {
    world_split_material=1u<<0, world_split_coverage=1u<<1, world_split_depth=1u<<2,
    world_split_scissor=1u<<3, world_split_texture=1u<<4, world_split_resource=1u<<5,
    world_split_order=1u<<6, world_split_block=1u<<7
};

struct WorldPaint {
    At1HalBuffer vertices{};
    At1HalBindGroup material{},camera{};
    std::array<std::uint32_t,2> material_offsets{};
    std::uint32_t camera_offset{};
    std::array<std::uint32_t,4> scissor{};
    std::array<At1HalRenderPipeline,4> pipelines{};
    unsigned count{},first{},instance{};
    double blend_constant{};
    bool blend{},native{};
    bool copy_color{},copy_depth{};
    unsigned writes{};
    scene_snapshot_batch::Rect bounds{};
    bool indirect{},cull{},paired_coverage{};
    At1HalBuffer pose_page{},camera_page{};
    std::array<scene_source::Vector,2> mesh_bounds{};
    SceneBindingKey indirect_key{};
    std::uint32_t setup_words{};

    unsigned audit_coverage{},audit_depth{};

    // Vertex and instance ranges live in the GPU roster. The bound program
    // and fragment material stay fixed. Report every conflicting requirement
    // in the trace and stop at the first one when admitting an indirect draw.
    template<bool Diagnose=false>
    unsigned bucket_splits(const WorldPaint &other) const {
        const auto &a=indirect_key,&b=other.indirect_key;
        const bool pipeline=pipelines[0]!=other.pipelines[0];
        const bool material=pipeline || a.world!=b.world || blend!=other.blend ||
            (blend && blend_constant!=other.blend_constant);
        if (!Diagnose && material) return world_split_material;
        const bool resources=vertices!=other.vertices || a.setup!=b.setup || a.arena!=b.arena ||
            a.view!=b.view || a.program!=b.program || a.uv_left!=b.uv_left || a.uv_right!=b.uv_right ||
            a.setup_offset!=b.setup_offset || a.setup_size!=b.setup_size ||
            material_offsets[1]!=other.material_offsets[1];
        if (!Diagnose && resources) return world_split_resource;
        const bool texture=a.image!=b.image || a.sampler!=b.sampler;
        if (!Diagnose && texture) return world_split_texture;
        const bool order=a.source!=b.source || a.destination!=b.destination;
        if (!Diagnose && order) return world_split_order;
        const bool depth=a.depth!=b.depth;
        const bool scissor_split=scissor!=other.scissor;
        if constexpr (!Diagnose)
            return depth ? world_split_depth : scissor_split ? world_split_scissor : 0u;
        const bool extra_direct_pipeline=!indirect && !other.indirect && pipelines!=other.pipelines;
        const bool coverage=(pipeline || extra_direct_pipeline) && native==other.native &&
            audit_coverage!=other.audit_coverage;
        const bool depth_pipeline=(pipeline || extra_direct_pipeline) && audit_depth!=other.audit_depth;
        return unsigned(material || extra_direct_pipeline)*world_split_material |
            unsigned(resources)*world_split_resource | unsigned(texture)*world_split_texture |
            unsigned(order || native!=other.native || indirect!=other.indirect)*world_split_order |
            unsigned(depth || depth_pipeline)*world_split_depth | unsigned(scissor_split)*world_split_scissor |
            unsigned(coverage)*world_split_coverage;
    }
    bool same_bucket(const WorldPaint &other) const { return !bucket_splits(other); }
    WorldIndirectCandidate candidate() const {
        return {mesh_bounds[0],mesh_bounds[1],scissor,{count,first,instance,unsigned(cull)},
            {material_offsets[0]/4,camera_offset/4,setup_words,0}};
    }
    void paint_indirect(NativePassCommands &commands,At1HalBindGroup input,std::uint32_t offset,
                        unsigned first_candidate,unsigned candidates,unsigned draw_capacity,unsigned bucket,
                        std::uint64_t command_base) const {
        commands.vertices(0,vertices);
        commands.vertices(1,g_gpu.world_indirect_commands,command_base+world_indirect_roster_offset,
                          world_indirect_roster_bytes);
        commands.binding(0,material,material_offsets.data(),material_offsets.size());
        commands.binding(1,input,&offset);
        commands.scissor(scissor.data());
        if (blend) commands.blend(blend_constant);
        commands.pipeline(pipelines[0]);
        commands.draw_indirect(g_gpu.world_indirect_commands,command_base+16ull*first_candidate,draw_capacity,
                               command_base+16ull*(world_indirect_limit+bucket),candidates);
    }

    unsigned paint(NativePassCommands &commands) const {
        commands.vertices(0,vertices);
        commands.binding(0,material,material_offsets.data(),material_offsets.size());
        commands.binding(1,camera,&camera_offset);
        commands.scissor(scissor.data());
        if (blend) commands.blend(blend_constant);
        if (paired_coverage) {
            // The passed and failed gates cannot write the same sample of
            // one triangle. Alternate their local order so adjacent equal
            // gates share a vertex span without changing triangle order.
            constexpr unsigned triangle=3;
            unsigned gate=0;
            const auto draw_gate=[&](unsigned size,unsigned start) {
                commands.pipeline(pipelines[gate]);
                commands.draw(size,start,instance);
                gate^=1;
            };
            const auto last=first+count-triangle;
            draw_gate(triangle,first);
            for (unsigned start=first;start<last;start+=triangle)
                draw_gate(2*triangle,start);
            draw_gate(triangle,last);
            const auto passes=count/triangle+1;
            if (draw_trace::current) [[unlikely]] draw_trace::current->coverage_passes+=passes;
            return passes;
        }
        unsigned draws=0;
        for (const auto pipeline:pipelines) {
            if (!pipeline) break;
            commands.pipeline(pipeline);
            commands.draw(count,first,instance);
            ++draws;
        }
        if (draws>1 && draw_trace::current) [[unlikely]] draw_trace::current->coverage_passes+=draws;
        return draws;
    }
};

// Raster buckets are contiguous physical bindings. An indirect API call is
// one bucket. Adjacent direct paint records with equivalent bindings share
// one material bucket while emitting their own direct and coverage work.
class WorldDrawBucketAudit {
    std::optional<WorldPaint> previous_;
    unsigned frontier_{},previous_flush_{},previous_block_{},previous_ordinal_{};
    bool seen_{};
    const bool verbose_;
    const std::uint64_t stream_;
    static std::uint64_t stream(bool enabled) {
        static std::atomic_uint64_t serial{};
        return enabled ? ++serial : 0;
    }
    static unsigned coverage(const pc_material::Material &material) {
        unsigned key=material.pass_count;
        for (unsigned i=0;i<material.pass_count;++i) {
            const auto &pass=material.passes[i];
            key |= (unsigned(pass.gate) | (unsigned(pass.alpha_only)<<4))<<(3+5*i);
        }
        return key;
    }
public:
    WorldDrawBucketAudit() : verbose_(draw_trace::bucket_details()),stream_(stream(verbose_)) {}
    void frontier(unsigned reasons) {
        if (seen_) frontier_|=reasons;
        previous_.reset();
    }
    void bucket(const WorldPaint &run,unsigned ordinal,unsigned capacity,
                unsigned flush=0,unsigned block=0,unsigned bucket=0) {
        unsigned reasons=frontier_;
        if (previous_) {
            reasons|=previous_->bucket_splits<true>(run);
            if (previous_->camera_page!=run.camera_page || previous_->pose_page!=run.pose_page ||
                (!run.indirect && !previous_->indirect && previous_->camera!=run.camera))
                reasons|=world_split_resource;
            if (previous_->indirect && run.indirect && previous_flush_==flush && previous_block_!=block)
                reasons|=world_split_block;
        }
        const bool start=!seen_;
        if (start || reasons || run.indirect) {
            ++draw_trace::current->material_buckets;
            if (verbose_) {
                const auto id=draw_trace::current->id();
                std::fprintf(stderr,
                    "[world-bucket-boundary] route=%s source=%llu next=%llu serial=%llu stream=%llu ordinal=%u prior=%u "
                    "start=%u reasons=%u kind=%s flush=%u block=%u bucket=%u records=%u\n",
                    id.route,draw_trace::number(id.source),draw_trace::number(id.next),
                    draw_trace::number(id.serial),draw_trace::number(stream_),ordinal,
                    previous_ordinal_,unsigned(start),reasons,run.indirect ? "indirect" : "direct",
                    flush,block,bucket,capacity);
            }
        }
        seen_=true;
        frontier_=0;
        previous_=run;previous_ordinal_=ordinal+capacity-1;
        previous_flush_=flush;previous_block_=block;
    }
    void direct(const WorldPaint &run,unsigned ordinal,unsigned calls,unsigned flush=0) {
        if (!calls) return;
        bucket(run,ordinal,1,flush);
        if (!verbose_) return;
        const auto id=draw_trace::current->id();
        std::fprintf(stderr,
            "[world-direct-record] route=%s source=%llu next=%llu serial=%llu stream=%llu ordinal=%u calls=%u\n",
            id.route,draw_trace::number(id.source),draw_trace::number(id.next),draw_trace::number(id.serial),
            draw_trace::number(stream_),ordinal,calls);
    }
    void object(unsigned ordinal,const WorldInstance &node,const SceneDepth &depth,const pc_material::Material &material,
                WorldPaint *paint,unsigned vertices,unsigned instances,const char *decision) const {
        const auto depth_mask=node.material->setup[23];
        const unsigned gates=coverage(material);
        const unsigned domain=unsigned(depth.z16_range) | (unsigned(depth.z24_range)<<1) |
            (unsigned(depth.exact_float_view)<<2) | (unsigned(depth.integer_pending())<<3);
        if (paint) {
            paint->audit_coverage=paint->native ? gates :
                (unsigned(paint->pipelines[1]!=nullptr) | (unsigned(node.material->look.alpha_two)<<1) |
                 (unsigned(node.material->look.pabe_pass)<<2) | (unsigned(node.material->look.two_pass)<<6));
            paint->audit_depth=unsigned(material.depth) | (unsigned(material.uses_depth())<<2) |
                (unsigned(paint->copy_depth)<<3);
        }
        if (!verbose_) return;
        const auto id=draw_trace::current->id();
        const auto &object=node.source.object;
        std::uint64_t setup=14695981039346656037ull;
        for (const auto word:node.material->setup) setup=(setup^word)*1099511628211ull;
        std::uint64_t image=0;
        if (const auto &replacement=node.material->replacement) {
            for (const unsigned char value:replacement->source.image->key) image=(image^value)*1099511628211ull;
        } else if (const auto &texture=node.material->native_image) {
            for (const auto word:texture->key()) image=(image^word)*1099511628211ull;
        }
        const auto &scissor=node.scissor;
        std::fprintf(stderr,
            "[world-object-path] route=%s source=%llu next=%llu serial=%llu stream=%llu ordinal=%u "
            "lifetime=%llu instance=%llu resource=%llu mesh=%llu setup=%016llx image=%016llx decision=%s "
            "depth_owner=%llu depth_mask=%08x depth_domain=%u depth_compare=%u effect=%u "
            "coverage=%u alpha_compare=%u alpha_ref=%u afail=%u texture_format=%x atlas=%u atlas_min=%u atlas_max=%u atlas_fold=%u "
            "native=%u indirect=%u gpu_cull=%u color_snapshot=%u depth_snapshot=%u "
            "vertices=%u instances=%u step=%u scissor=%u,%u,%u,%u\n",
            id.route,draw_trace::number(id.source),draw_trace::number(id.next),
            draw_trace::number(id.serial),draw_trace::number(stream_),ordinal,
            draw_trace::number(object.lifetime),draw_trace::number(object.instance),
            draw_trace::number(object.resource),draw_trace::number(node.mesh->source->revision),
            draw_trace::number(setup),draw_trace::number(image),decision,draw_trace::number(depth.resource),
            depth_mask,domain,unsigned(material.depth),unsigned(material.effect),gates,unsigned(material.alpha),unsigned(material.reference),
            unsigned(node.material->authored.alpha_fail),node.material->setup[14],unsigned(node.material->atlas_alpha.known),
            node.material->atlas_alpha.minimum,node.material->atlas_alpha.maximum,
            unsigned(material.exact_texel_filter),unsigned(paint && paint->native),unsigned(paint && paint->indirect),unsigned(paint && paint->cull),
            unsigned(paint && paint->copy_color),unsigned(paint && paint->copy_depth),vertices,instances,
            paint ? paint->count : 0,scissor[0],scissor[1],scissor[2],scissor[3]);
    }
};

// Each slot is the GPU's persistently mapped parameter buffer. Its reservation
// follows the recording through cancellation or exact timeline retirement;
// no staging allocation or transfer command is needed.
class ReplayParameterSlab {
    At1HalDevice device_;
    At1HalEncoder encoder_;
    At1HalBufferUsage usage_;
    std::uint64_t budget_;
    const char *label_;
    At1HalBuffer destination_{};
    std::byte *mapped_{};
    std::uint64_t alignment_{},size_{},next_{},used_{},payload_{};
    unsigned slices_{},slot_{};
    bool started_{};

    std::uint64_t align(std::uint64_t bytes) const {
        return (bytes+alignment_-1)/alignment_*alignment_;
    }
public:
    ReplayParameterSlab(At1HalDevice device,At1HalEncoder encoder,At1HalBufferUsage usage,
                       std::uint64_t budget,const char *label)
        : device_(device),encoder_(encoder),usage_(usage),budget_(budget),label_(label) {}
    ReplayParameterSlab(const ReplayParameterSlab &)=delete;

    void select_encoder(At1HalEncoder encoder) { if (!started_) encoder_=encoder; }
    bool start(std::size_t slots,std::initializer_list<std::size_t> widths,
               std::span<SceneBuffer> pages) {
        if (started_) return destination_!=nullptr;
        started_=true;
        auto limits=AT1_HAL_LIMITS_INIT;
        if (!slots || at1HalDeviceGetLimits(device_,&limits)!=At1HalStatus_Success) return false;
        const auto alignment=(usage_&At1HalBufferUsage_Uniform) ?
            limits.minUniformBufferOffsetAlignment : limits.minStorageBufferOffsetAlignment;
        if (!alignment || alignment==AT1_HAL_LIMIT_U32_UNDEFINED) return false;
        alignment_=std::max<std::uint64_t>(std::max(4u,alignment),limits.nonCoherentAtomSize);
        std::uint64_t stride=0;
        for (const auto width:widths) stride+=align(width);
        const auto capacity=std::min(limits.maxBufferSize,budget_);
        size_=std::min<std::uint64_t>(slots,capacity/stride)*stride;
        if (!size_) return false;

        for (bool refresh:{false,true}) {
            // A standalone recorder may fill the pool between device polls.
            // Observe completed readers once before refusing this optional pose.
            if (refresh) at1HalDevicePoll(device_,false,nullptr);
            for (unsigned slot=0;slot<pages.size();++slot) {
                auto &page=pages[slot];
                if (!page) {
                    auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
                    desc.label=sv(label_);
                    desc.size=capacity;
                    desc.usage=usage_;desc.memory=At1HalMemory_Upload;
                    page={memlog::new_buffer(device_,&desc),memlog::del_buffer};
                    if (!page) return false;
                }
                mapped_=static_cast<std::byte *>(at1HalEncoderReserveUpload(encoder_,page.get(),size_));
                if (mapped_) { destination_=page.get(); slot_=slot; return true; }
            }
        }
        return false;
    }

    template<class T>
    NativeBufferSlice append(const T &value) {
        static_assert(sizeof(T)%4==0);
        const auto stride=align(sizeof(value));
        if (stride>size_-next_) return {};
        const auto offset=next_;
        next_+=stride;
        std::memset(mapped_+used_,0,offset-used_);
        std::memcpy(mapped_+offset,&value,sizeof(value));
        used_=offset+sizeof(value);
        payload_+=sizeof(value);
        ++slices_;
        return {destination_,offset,sizeof(value)};
    }
    bool finish() {
        return !destination_ || at1HalEncoderSealUpload(encoder_,destination_,used_);
    }
    unsigned slices() const { return slices_; }
    unsigned slot() const { return slot_; }
    std::uint64_t payload_bytes() const { return payload_; }
    std::uint64_t copy_bytes() const { return used_; }
};

struct ReplayWorldUploads {
    ReplayParameterSlab poses;
    SceneBindings materials;
    const OrderedSceneFrame::Geometry &geometry;
    PipelineUse pipeline_use;
    unsigned prepared_worlds{};

    ReplayWorldUploads(At1HalDevice device,At1HalEncoder encoder,const OrderedSceneFrame::Geometry &plan,
                       PipelineUse use)
        : poses(device,encoder,At1HalBufferUsage_Uniform|At1HalBufferUsage_Storage,2ull<<20,"replay world uniform"),
          geometry(plan),pipeline_use(use) {}

    bool start_poses() {
        return poses.start(geometry.world_actions,{sizeof(WorldUniform),sizeof(WorldModelUniform)},LV.world_sample_pose_pages);
    }

    bool finish() { return poses.finish(); }
};

// Source and sampled World share one live attachment pass. Only effects
// that read destination data end it to capture an ordered snapshot.
class SceneRenderPass {
    At1HalRenderPass pass_{};
    At1HalEncoder pass_encoder_{};
    At1HalBindGroup ordered_targets_{};
    NativePassCommands commands_;
    WorldUvComputeBatch uv_dependencies_;
    std::array<At1HalTextureView,3> views_{};
    bool contains_world_{},contains_effects_{},traced_visible_on_cpu_{};
    scene_snapshot_batch::AttachmentSnapshot<At1HalEncoder,At1HalTexture> color_snapshot_,exact_snapshot_;
    // Keep both native direct draws and visibility candidates in authored
    // order until an attachment dependency. A coverage gate is not a GPU
    // dependency and must not split visibility preparation into tiny passes.
    struct PendingPaint {
        WorldPaint paint;
        unsigned block{},candidate{},bucket{},capacity{},draw_capacity{},next{};
    };
    struct PendingBlock {
        At1HalBuffer pose{},camera{};
        unsigned first{},last{},candidates{},buckets{};
        bool accepts(const WorldPaint &paint) const {
            return candidates<world_indirect_limit && pose==paint.pose_page && camera==paint.camera_page;
        }
    };
    std::vector<PendingPaint> pending_;
    std::array<PendingBlock,world_indirect_block_limit> pending_blocks_;
    WorldAttachments pending_target_{};
    At1HalEncoder pending_encoder_{};
    unsigned pending_block_count_{},pending_bucket_start_{};
    std::optional<ReplayParameterSlab> indirect_upload_;
    At1HalEncoder indirect_encoder_{};
    std::array<SceneBuffer,1> spill_page_{};
    SceneBindings indirect_bindings_;
    std::optional<WorldDrawBucketAudit> draw_audit_;

    void discard_pending() {
        for (const auto &item:pending_) {
            const auto &run=item.paint;
            at1HalBindGroupRelease(run.material);
            at1HalBufferRelease(run.vertices);
            if (run.camera) at1HalBindGroupRelease(run.camera);
            if (run.pose_page) at1HalBufferRelease(run.pose_page);
            if (run.camera_page) at1HalBufferRelease(run.camera_page);
        }
        pending_.clear();pending_encoder_=nullptr;
        pending_block_count_=0;
    }
    bool seal_indirect_input() {
        const bool ok=!indirect_upload_ || indirect_upload_->finish();
        indirect_upload_.reset();indirect_encoder_=nullptr;spill_page_={};
        return ok;
    }
    NativeBufferSlice upload_indirect(At1HalEncoder encoder,const WorldIndirectBlock &block) {
        if (indirect_encoder_!=encoder && !seal_indirect_input()) return {};
        if (indirect_upload_) {
            if (const auto slice=indirect_upload_->append(block);slice.buffer) return slice;
            if (!seal_indirect_input()) return {};
        }
        const auto start=[&](auto &pages,unsigned slots) {
            indirect_upload_.emplace(LV.ctx.device,encoder,At1HalBufferUsage_Storage,2ull<<20,"world candidate roster");
            return indirect_upload_->start(slots,{sizeof(WorldIndirectBlock)},pages);
        };
        // Prefix reservations are retired by the HAL's actual fence. A
        // busy pool spills to an encoder-owned page, never waits for GPU.
        if (!start(LV.world_indirect_input_pages,world_indirect_limit)) {
            indirect_upload_.reset();
            if (!start(spill_page_,1)) {indirect_upload_.reset();return {};}
        }
        indirect_encoder_=encoder;
        return indirect_upload_->append(block);
    }

    void end_pass(unsigned reasons=world_split_order) {
        if (!pass_) return;
        if (draw_audit_) draw_audit_->frontier(reasons);
        at1HalRenderPassEnd(pass_);
        at1HalRenderPassRelease(std::exchange(pass_,nullptr));
        commands_.reset();
        pass_encoder_=nullptr;
        ordered_targets_=nullptr;
        contains_world_=contains_effects_=false;
    }
    void copies(At1HalEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        for (bool raw_depth:{false,true}) {
            if (!(raw_depth ? run.copy_depth : run.copy_color)) continue;
            auto &snapshot=raw_depth ? exact_snapshot_ : color_snapshot_;
            const auto source=raw_depth ? target.exact : target.color;
            const auto destination=raw_depth ? target.depth_snapshot : target.shadow;
            if (snapshot.covers(encoder,source,destination,run.bounds)) {
                if (raw_depth) ++depth_snapshot_reuses;
                continue;
            }
            // Every destination-dependent primitive observes all prior
            // writes. The snapshot is never hoisted across another draw.
            end_pass(world_split_order | (raw_depth ? world_split_depth : 0u));
            auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture=source;to.texture=destination;
            const auto box=run.bounds;
            from.origin=to.origin={box.x,box.y,0};
            const At1HalExtent3D extent{box.w,box.h,1};
            at1HalEncoderCopyTextureToTexture(encoder,&from,&to,&extent);
            ++(raw_depth ? depth_copies : color_copies);
            copied_bytes+=box.area()*4;
            snapshot.record(encoder,source,destination,box);
            at1HalEncoderPrepareSampledView(encoder,raw_depth ? target.depth_snapshot_view : target.shadow_view);
        }
    }
    bool begin(At1HalEncoder encoder,const WorldAttachments &target) {
        uv_dependencies_.close();
        const std::array views{target.color_view,target.exact_view,target.depth_view};
        if (ordered_targets_ || pass_encoder_!=encoder || views_!=views)
            end_pass(world_split_order | (views_[1]!=views[1] || views_[2]!=views[2] ? world_split_depth : 0u));
        if (!pass_) {
            std::array<At1HalRenderPassColorAttachment,2> colors{
                AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            auto z=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            const auto desc=target.pass(colors,z);
            pass_=memlog::begin_render(encoder,&desc);
            if (!pass_) return false;
            pass_encoder_=encoder;
            views_=views;
            commands_.reset(pass_);
        }
        return true;
    }

    struct PreparedIndirect {
        unsigned candidates{},buckets{};
        At1HalBindGroup input{};
        std::uint32_t offset{};
        ~PreparedIndirect() { if (input) at1HalBindGroupRelease(input); }
    };

    bool prepare_indirect(At1HalEncoder encoder,unsigned index,PreparedIndirect &prepared) {
        WorldIndirectBlock block{};
        const auto &input_page=pending_blocks_[index];
        auto at=input_page.first;
        for (unsigned candidate=0;candidate<input_page.candidates;++candidate) {
            const auto &item=pending_[at];
            block.candidates[candidate]=item.paint.candidate();
            if (item.capacity) block.buckets[item.bucket]={candidate,item.capacity,item.draw_capacity,0};
            at=item.next;
        }
        block.header[0]=input_page.buckets;
        block.header[1]=index;
        const auto slice=upload_indirect(encoder,block);
        if (!slice.buffer) return false;
        SceneBindingKey key{};
        key.arena=slice.buffer;key.view=input_page.pose;key.program=input_page.camera;
        bool hit=false;
        const auto input=indirect_bindings_.get(key,[&] {
            std::array<At1HalBindGroupEntry,3> entries{
                AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
            entries[0].binding=3;entries[0].buffer=key.arena;entries[0].size=sizeof(WorldIndirectBlock);
            entries[1].binding=4;entries[1].buffer=key.view;entries[1].size=AT1_HAL_WHOLE_SIZE;
            entries[2].binding=5;entries[2].buffer=key.program;entries[2].size=AT1_HAL_WHOLE_SIZE;
            auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
            desc.layout=g_gpu.world_indirect_input;desc.entryCount=entries.size();desc.entries=entries.data();
            return memlog::new_group(LV.ctx.device,&desc);
        },hit);
        if (!input) return false;
        // More than eight pages can be prepared before recording. Pin each
        // exact descriptor across the small bind-group cache's evictions.
        at1HalBindGroupAddRef(input);
        prepared.candidates=input_page.candidates;prepared.buckets=input_page.buckets;
        prepared.input=input;prepared.offset=static_cast<std::uint32_t>(slice.offset);
        return true;
    }

    bool flush_pending() {
        if (pending_.empty()) return true;
        const auto encoder=pending_encoder_;
        std::array<PreparedIndirect,world_indirect_block_limit> prepared;
        const auto blocks=pending_block_count_;
        [[maybe_unused]] const auto draw_flush=draw_trace::current ? ++draw_trace::current->indirect_flushes : 0;
        // Upload and prepare all immutable inputs before opening either GPU
        // pass. Each dispatch owns a separate output window, so none can
        // overwrite commands that an earlier raster bucket still needs.
        for (unsigned i=0;i<blocks;++i)
            if (!prepare_indirect(encoder,i,prepared[i])) return false;
        if (blocks) {
            end_pass(world_split_block);
            uv_dependencies_.close();
            auto desc=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;
            desc.label=sv("native world indirect generation");
            const auto compute=memlog::begin_compute(encoder,&desc);
            if (!compute) return false;
            at1HalComputePassSetPipeline(compute,g_gpu.world_indirect_compute);
            at1HalComputePassSetBindGroup(compute,0,g_gpu.world_indirect_output_group,0,nullptr);
            for (unsigned i=0;i<blocks;++i) {
                const auto &batch=prepared[i];
                at1HalComputePassSetBindGroup(compute,1,batch.input,1,&batch.offset);
                at1HalComputePassDispatchWorkgroups(compute,(batch.buckets+63)/64,1,1);
                indirect_candidates+=batch.candidates;
                indirect_buckets+=batch.buckets;++indirect_dispatches;
            }
            at1HalComputePassEnd(compute);at1HalComputePassRelease(compute);
            if (draw_trace::current) [[unlikely]] {
                std::array<draw_trace::Readback::BucketRange,world_indirect_block_limit> ranges;
                for (unsigned i=0;i<blocks;++i)
                    ranges[i]={prepared[i].buckets,prepared[i].candidates,
                        i*world_indirect_bytes+16ull*world_indirect_limit,
                        i*world_indirect_bytes+world_indirect_roster_offset};
                draw_trace::pending().capture(LV.ctx.device,encoder,g_gpu.world_indirect_commands,
                    std::span(ranges).first(blocks),draw_flush);
            }
        }
        if (!begin(encoder,pending_target_)) return false;
        if (!contains_world_) {
            contains_world_=true;++pass_count;
            mixed_passes+=contains_effects_;
        }
        const auto first_ordinal=draw_count-static_cast<unsigned>(pending_.size());
        for (std::size_t at=0;at<pending_.size();) {
            const auto &item=pending_[at];
            const auto &run=item.paint;
            if (!run.indirect) {
                const auto calls=run.paint(commands_);
                native_draws+=calls;
                if (draw_audit_) draw_audit_->direct(run,first_ordinal+static_cast<unsigned>(at),calls,draw_flush);
                ++at;
                continue;
            }
            const auto &batch=prepared[item.block];
            run.paint_indirect(commands_,batch.input,batch.offset,item.candidate,item.capacity,item.draw_capacity,
                item.bucket,item.block*world_indirect_bytes);
            if (draw_audit_) draw_audit_->bucket(run,first_ordinal+static_cast<unsigned>(at),item.capacity,
                draw_flush,item.block,item.bucket);
            at+=item.capacity;
        }
        discard_pending();
        return true;
    }
    bool enqueue_native(At1HalEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        const auto views=std::array{target.color_view,target.exact_view,target.depth_view};
        const auto block_for=[&] {
            if (!run.indirect) return pending_block_count_;
            if (!pending_.empty() && pending_.back().paint.indirect) {
                const auto block=pending_.back().block;
                if (pending_blocks_[block].accepts(run)) return block;
            }
            // Blocks prepare commands, so they may collect matching pages
            // across intervening draws. Raster buckets stay in source order.
            for (auto block=pending_block_count_;block>0;--block)
                if (pending_blocks_[block-1].accepts(run)) return block-1;
            return pending_block_count_;
        };
        auto block=block_for();
        if (!pending_.empty() &&
            (pending_encoder_!=encoder ||
             std::array{pending_target_.color_view,pending_target_.exact_view,pending_target_.depth_view}!=views ||
             pending_.size()==2048 || (run.indirect && block==world_indirect_block_limit))) {
            const bool new_encoder=pending_encoder_!=encoder;
            if (!flush_pending()) return false;
            if (draw_audit_) {
                const bool new_depth=pending_target_.exact_view!=target.exact_view ||
                    pending_target_.depth_view!=target.depth_view;
                const bool new_output=new_encoder || pending_target_.color_view!=target.color_view;
                const unsigned reasons=(new_depth ? world_split_depth : 0u) |
                    (new_output ? world_split_order : 0u);
                draw_audit_->frontier(reasons ? reasons : world_split_block);
            }
            block=0;
        }
        if (pending_.empty()) {pending_target_=target;pending_encoder_=encoder;}
        if (!pending_.capacity()) pending_.reserve(world_indirect_limit);
        PendingPaint item{run};
        if (run.indirect) {
            if (block==pending_block_count_) {
                pending_blocks_[block]={run.pose_page,run.camera_page};
                ++pending_block_count_;
            }
            const auto at=static_cast<unsigned>(pending_.size());
            auto &input_page=pending_blocks_[block];
            if (input_page.candidates) pending_[input_page.last].next=at;
            else input_page.first=at;
            input_page.last=at;
            item.block=block;
            item.candidate=input_page.candidates++;
            if (at && pending_.back().paint.indirect &&
                pending_.back().block==block && pending_.back().paint.same_bucket(run)) {
                auto &bucket=pending_[pending_bucket_start_];
                ++bucket.capacity;
                // Removing culled candidates cannot create more contiguous
                // vertex-range runs than the complete authored sequence.
                const auto &previous=pending_.back().paint;
                bucket.draw_capacity+=previous.first!=run.first || previous.count!=run.count;
            } else {
                pending_bucket_start_=at;
                item.bucket=input_page.buckets++;
                item.capacity=item.draw_capacity=1;
            }
        }
        pending_.push_back(item);
        // Bindings and arena pages can be evicted during subsequent source
        // admission. Keep exact resource identities until the encoder owns them.
        at1HalBindGroupAddRef(run.material);
        at1HalBufferAddRef(run.vertices);
        if (run.camera) at1HalBindGroupAddRef(run.camera);
        if (run.pose_page) at1HalBufferAddRef(run.pose_page);
        if (run.camera_page) at1HalBufferAddRef(run.camera_page);
        return true;
    }
public:
    unsigned pass_count{},draw_count{},native_draws{},effect_draws{},color_copies{},depth_copies{},mixed_passes{};
    unsigned indirect_candidates{},indirect_buckets{},indirect_dispatches{};
    unsigned depth_snapshot_reuses{};
    std::uint64_t copied_bytes{};
    WorldBindingTelemetry binding_audit;

    SceneRenderPass() {
        if (draw_trace::current) draw_audit_.emplace();
    }
    void audit_object(const WorldInstance &node,const SceneDepth &depth,const pc_material::Material &material,
                      WorldPaint *paint,unsigned vertices,unsigned instances,const char *decision) const {
        if (draw_audit_) draw_audit_->object(draw_count,node,depth,material,paint,vertices,instances,decision);
    }
    bool audits_draws() const { return draw_audit_.has_value(); }
    SceneRenderPass(const SceneRenderPass &) = delete;
    ~SceneRenderPass() { discard_pending();end_pass(); }
    void begin_object() { traced_visible_on_cpu_=false; }
    WorldUvComputeBatch *uv_dependencies() { return &uv_dependencies_; }
    void interrupt_for_uv_compute() {
        // The UV dependency can only write its own storage buffer. Any
        // attachment snapshots already taken are still valid after it, and
        // queued native draws own immutable input slices. Resolve the new
        // dependency before their shared visibility/raster section instead
        // of draining that section for every authored UV value.
        end_pass();
    }
    bool close(unsigned reasons=world_split_order) {
        const bool ok=flush_pending();
        uv_dependencies_.close();
        end_pass(reasons);
        // External attachment users are outside this recorder's write proof.
        color_snapshot_.invalidate();
        exact_snapshot_.invalidate();
        return ok;
    }
    bool finish() {return close() && seal_indirect_input();}
    bool has_pass(At1HalEncoder encoder,At1HalTextureView color,At1HalTextureView exact,At1HalTextureView depth) const {
        const auto views=std::array{color,exact,depth};
        if (!pending_.empty())
            return pending_encoder_==encoder &&
                std::array{pending_target_.color_view,pending_target_.exact_view,pending_target_.depth_view}==views;
        return pass_ && !ordered_targets_ && pass_encoder_==encoder && views_==views;
    }
    At1HalRenderPass open_effects(At1HalEncoder encoder,At1HalTextureView color,At1HalTextureView exact,
                                 At1HalTextureView depth,bool writes_exact) {
        if (!flush_pending() || !begin(encoder,{.color_view=color,.exact_view=exact,.depth_view=depth})) return nullptr;
        if (draw_audit_) draw_audit_->frontier(world_split_order);
        if (!contains_effects_) {
            contains_effects_=true;
            mixed_passes+=contains_world_;
        }
        color_snapshot_.invalidate();
        if (writes_exact) exact_snapshot_.invalidate();
        // Painter supplies its own command state. Reassert World bindings
        // and dynamic state at the next resident draw.
        commands_.reset(pass_);
        return pass_;
    }
    bool record_map_ordered(At1HalEncoder encoder,At1HalTextureView depth_view,At1HalBindGroup targets,
                            const WorldPaint &run) {
        static const bool coalesce=os::env("AT1_VULKAN_MAP_PASS_COALESCE_QA")=="1";
        if (!coalesce || ordered_targets_!=targets || pass_encoder_!=encoder || views_[2]!=depth_view ||
            !pending_.empty()) {
            // The adjacent ordered draws share the same two storage images.
            // Close before a native attachment user or a different owner;
            // the HAL then supplies the required storage/attachment barriers.
            if (!close(world_split_order | world_split_depth)) return false;
            auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view=depth_view;
            depth.depthLoadOp=At1HalLoadOp_Load;
            depth.depthStoreOp=At1HalStoreOp_Store;
            auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
            desc.label=sv("native HiP ordered feedback");
            desc.depthStencilAttachment=&depth;
            pass_=memlog::begin_render(encoder,&desc);
            if (!pass_) return false;
            pass_encoder_=encoder;
            views_={nullptr,nullptr,depth_view};
            ordered_targets_=targets;
            commands_.reset(pass_);
            at1HalRenderPassSetBindGroup(pass_,2,targets,0,nullptr);
            ++pass_count;
        }
        commands_.pipeline(g_gpu.map_ordered_pipeline);
        commands_.binding(0,run.material,run.material_offsets.data(),run.material_offsets.size());
        commands_.binding(1,run.camera,&run.camera_offset);
        commands_.vertices(0,run.vertices);
        commands_.scissor(run.scissor.data());
        commands_.draw(run.count,run.first);
        if (!coalesce) end_pass();
        ++draw_count;
        ++effect_draws;
        if (auto *frame=draw_trace::current) ++frame->visible_on_cpu;
        if (draw_audit_) draw_audit_->direct(run,draw_count-1,1);
        return true;
    }
    bool record(At1HalEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        if (run.native) {
            if (!enqueue_native(encoder,target,run)) return false;
        } else {
            if (!flush_pending()) return false;
            uv_dependencies_.close();
            copies(encoder,target,run);
            if (!begin(encoder,target)) return false;
            if (!contains_world_) {
                contains_world_=true;
                ++pass_count;
                mixed_passes+=contains_effects_;
            }
        }
        ++draw_count;
        if (auto *frame=draw_trace::current) [[unlikely]] {
            if (run.indirect && !run.cull) ++frame->uncullable_candidates;
            if ((!run.indirect || !run.cull) && !traced_visible_on_cpu_) {
                ++frame->visible_on_cpu;
                traced_visible_on_cpu_=true;
            }
        }
        const auto &sc=run.scissor;
        const scene_snapshot_batch::Rect writes{sc[0],sc[1],sc[2],sc[3]};
        if (run.writes&scene_snapshot_batch::color) color_snapshot_.written(writes);
        if (run.writes&scene_snapshot_batch::depth) exact_snapshot_.written(writes);
        if (!run.native) {
            const auto calls=run.paint(commands_);
            effect_draws+=calls;
            if (draw_audit_) draw_audit_->direct(run,draw_count-1,calls);
        }
        return true;
    }
};

struct WorldPhaseCamera {
    bool sampled{},valid{};
    float alpha{};
    scene_source::Camera camera;
    WorldCameraLease binding;
};

// Freeze the source's native raster contract once. Interpolated cameras and
// affine translations change only two parameter slices; they do not change
// material proofs, pipeline selection or immutable geometry/texture bindings.
// Keep this slot when a WorldInstance is recycled, so steady-state source
// publication does not allocate another preparation object for every draw.
struct WorldPreparedNative {
    WorldPaint paint;
    pc_material::Material material;
    SceneBindingKey key;
    WorldCameraLease camera;
    At1HalBindGroup source_group{},sample_group{};
    At1HalBuffer sample_pose_page{};
    unsigned vertices{},instances{};
    bool ready{};

    WorldPreparedNative()=default;
    WorldPreparedNative(const WorldPreparedNative &)=delete;
    ~WorldPreparedNative() { reset(); }
    void reset() {
        if (source_group) at1HalBindGroupRelease(std::exchange(source_group,nullptr));
        if (sample_group) at1HalBindGroupRelease(std::exchange(sample_group,nullptr));
        for (auto &pipeline:paint.pipelines)
            if (pipeline) at1HalRenderPipelineRelease(std::exchange(pipeline,nullptr));
        camera={};sample_pose_page=nullptr;ready=false;
    }
    void prepare(const WorldPaint &source,const pc_material::Material &contract,
                 const SceneBindingKey &binding,const WorldCameraLease &view,
                 unsigned vertex_count,unsigned instance_count) {
        reset();
        paint=source;material=contract;key=binding;camera=view;
        vertices=vertex_count;instances=instance_count;
        source_group=source.material;
        at1HalBindGroupAddRef(source_group);
        for (const auto pipeline:paint.pipelines) if(pipeline) at1HalRenderPipelineAddRef(pipeline);
        ready=true;
    }
};

void reset_world_preparation(WorldInstance &node) {
    if(node.prepared_native)node.prepared_native->reset();
}

bool world_pipelines_ready(const Look &look,WorldPath path) {
    const auto cached=[&](const Look &state,bool depth=false,bool alpha=false) {
        return pipeline_for(state,depth,alpha,nullptr,PipelineUse::Cached,path)!=nullptr;
    };
    return cached(look) && (!look.two_pass || cached(look,true)) &&
        (!look.alpha_two || cached(look,false,true)) &&
        (look.pabe_pass!=1 || cached(pabe_unblended(look)));
}

pc_material::Proof world_pc_proof(const WorldInstance &node,
        const SceneWorldDraw &sample,const WorldDrawParameters &state,const WorldModelUniform &program) {
    // A held pose owns immutable opacity inputs, including the decoded view.
    const bool source=&sample==&node.source && &state==&node.state && &program==&node.program_state;
    if (source && node.source_pc_proof) return *node.source_pc_proof;
    const auto &material=*node.material;
    const auto &raster=material.authored;
    pc_material::Inputs inputs{.dual_source=g_gpu.pc_dual_source};
    pc_material::AlphaRange atlas_alpha;
    if (raster.needs_opacity()) {
        auto vertices=pc_material::AlphaRange{node.mesh->alpha_min,node.mesh->alpha_max,true};
        if (state.floor_info[0]) vertices=pc_material::AlphaRange::constant(128);
        else if (program.info[1]) {
            if (program.info[0]==3 || program.info[0]==4)
                vertices=pc_material::model_alpha(program.coefficients[0][3],program.coefficients[0][3]);
            else vertices=pc_material::model_alpha(node.mesh->model_alpha_min,node.mesh->model_alpha_max,
                program.info[0]==9 || program.info[0]==10 ? program.color[3] : 1.f);
        }
        const auto texture=material.replacement ? material.replacement->texture : node.texture;
        const auto tint=sample.object.tint>>24;
        inputs.source_alpha=pc_material::shaded_alpha(raster,
            texture ? texture->alpha : pc_material::AlphaRange{},vertices,tint);
        if (material.atlas_alpha.known && raster.alpha_fail==1 &&
            !sample.object.program && !state.floor_info[0] &&
            sample.object.geometry==node.source.object.geometry &&
            sample.object.uv_transform==std::array{1.f,1.f,0.f,0.f})
            atlas_alpha=pc_material::shaded_alpha(raster,material.atlas_alpha,vertices,tint);
    }
    if (raster.needs_rgb()) {
        const bool bounded_fog=(state.floor_info[0] || sample.object.program || node.mesh->byte_fog) &&
            sample.object.fog>=0.f && sample.object.fog<=255.f;
        inputs.source_rgb=pc_material::shaded_rgb(raster,state.floor_info[0] ? 128u : 255u,
            sample.object.tint,bounded_fog);
    }
    auto proof=pc_material::prove(raster,inputs);
    if (proof.coverage_outcome==-1 && atlas_alpha.known)
        proof.atlas_coverage=pc_material::coverage(raster.alpha,raster.reference,atlas_alpha);
    if (source) node.source_pc_proof=proof;
    return proof;
}

const WorldMaterialPlan &world_pc_material(const WorldInstance &node,
        const SceneWorldDraw &sample,const WorldDrawParameters &state,const WorldModelUniform &program) {
    auto &owner=*node.material;
    if (!owner.authored.pose_dependent()) return owner.pc_plans[0];
    const auto proof=world_pc_proof(node,sample,state,program);
    auto &current=owner.pc_plans[owner.pc_current];
    if (current.proof==proof) return current;
    const auto alternate=1u-owner.pc_current;
    auto &other=owner.pc_plans[alternate];
    if (other.proof!=proof) {
        const auto compiled=pc_material::compile_proven(owner.authored,proof);
        if (current.material==compiled) {
            current.proof=proof;
            return current;
        }
        if (other.material!=compiled) other=WorldMaterialPlan{compiled};
        other.proof=proof;
    }
    owner.pc_current=alternate;
    return other;
}

bool world_uses_pc_material(const pc_material::Material &material,const SceneDepth &depth,
        std::uint32_t mask) {
    // An empty pass layout cannot observe the incoming depth. It stays empty
    // even after a writer changed the target's raw depth comparison domain.
    return material.hardware() && (!material.pass_count || !material.uses_depth() ||
        (mask<=0xffffffu && depth.supports_native_compare(mask)));
}

void apply_qmap_support(WorldPaint &paint,const WorldMaterial &owner,const pc_material::Material &material,
        const SceneWorldDraw &draw,const WorldUniform &state,
        const scene_source::Camera &camera) noexcept {
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    constexpr scene_source::Basis billboard{identity[0],identity[1],identity[2]};
    // The scissor trims raster work on the two native opacity outcomes. It
    // leaves their order, original mesh, sample interpolants and depth tests
    // intact. A sampled projection outside this affine billboard chart uses
    // its full asset bounds.
    const auto &sample=draw.object;
    if(!owner.qmap_support || draw.native_image!=owner.native_image || draw.replacement ||
       material.intent!=pc_material::Intent::source_over || material.pass_count!=2 ||
       sample.geometry!=owner.qmap_geometry || sample.uv_transform!=std::array{1.f,1.f,0.f,0.f} ||
       sample.space!=scene_source::WorldSpace::billboard || sample.model!=identity ||
       sample.source.billboard!=billboard || sample.program || sample.floor_plane_count || state.parameters[2]!=0.f)return;
    paint.scissor=qmap_alpha_support::project(*owner.qmap_support,state.billboard[3],camera,state.rect,
                                             state.parameters[1],state.xy_kind,paint.scissor);
}

bool record_prepared_world(At1HalEncoder encoder,SceneRenderPass &world_pass,
        const WorldInstance &node,WorldPreparedNative &prepared,Gen &target,
        At1HalTexture color,At1HalTextureView color_view,At1HalTextureView depth_view,
        WorldPhaseCamera *phase_camera,const WorldParameters *linear_pose) {
    auto paint=prepared.paint;
    const auto &uniform=linear_pose ? linear_pose->slice : node.uniform.slice;
    paint.material_offsets[0]=static_cast<std::uint32_t>(uniform.offset);
    if(paint.indirect) paint.pose_page=uniform.buffer;
    if(paint.indirect || world_pass.audits_draws()) {
        paint.indirect_key.view=uniform.buffer;
    }
    bool hit=true;
    if(uniform.buffer!=prepared.key.view) {
        if(!prepared.sample_group || prepared.sample_pose_page!=uniform.buffer) {
            auto key=prepared.key;key.view=uniform.buffer;
            const auto &texture=node.material->replacement ? node.material->replacement->texture : node.texture;
            const auto group=world_scene_bindings().get(key,texture,[&]{return create_scene_material_group(key);},hit);
            if(!group)return false;
            at1HalBindGroupAddRef(group);
            if(prepared.sample_group)at1HalBindGroupRelease(prepared.sample_group);
            prepared.sample_group=group;prepared.sample_pose_page=uniform.buffer;
        }
        paint.material=prepared.sample_group;
    }
    world_pass.binding_audit.record(hit);
    const auto *camera=&prepared.camera;
    if(phase_camera) {
        if(!phase_camera->binding.group) {
            const auto sampled=world_camera_parameters(phase_camera->camera,phase_camera->alpha);
            if(!sampled)return false;
            phase_camera->binding=*sampled;
        }
        camera=&phase_camera->binding;
    }
    paint.camera=camera->group.get();
    paint.camera_offset=static_cast<std::uint32_t>(camera->slice.offset);
    if(paint.indirect)paint.camera_page=camera->slice.buffer;
    if(!linear_pose)
        apply_qmap_support(paint,*node.material,prepared.material,node.source,node.state,
                           phase_camera ? phase_camera->camera : node.source.object.source.camera);
    world_pass.audit_object(node,*target.depth_owner,prepared.material,&paint,prepared.vertices,prepared.instances,"prepared");
    const WorldAttachments attachments{color,nullptr,nullptr,nullptr,color_view,nullptr,depth_view,nullptr,nullptr};
    const auto first=paint.first;
    for(paint.instance=0;paint.instance<prepared.instances;++paint.instance)
        for(paint.first=first;paint.first<first+prepared.vertices;paint.first+=paint.count)
            if(!world_pass.record(encoder,attachments,paint))return false;
    if(paint.writes&scene_snapshot_batch::depth)
        target.depth_owner->mark_native_depth_write(node.material->setup[23],true);
    return true;
}

// This proof covers the authored two-corner Qmap chart with identity model
// and its source camera. With positive W at both corners, the six emitted
// vertices use W=1. Near-plane intersections keep the export path.
bool qmap_rectangle_in_front(const scene_source::WorldDraw &object) {
    using namespace scene_source;
    constexpr Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const auto &geometry=*object.geometry;
    const auto kind=(object.resource>>48)&255u;
    if ((object.resource>>56)!=(field_qmap_resource>>56) || (kind!=0 && kind!=2 && kind!=4) ||
        object.source.version!=qmap_version || object.source.kind!=qmap_rectangle ||
        geometry.topology!=WorldTopology::rectangle || geometry.count!=2 || object.space!=WorldSpace::billboard ||
        object.model!=identity)
        return false;

    const auto bounded=[](const Vector &v) {
        return std::ranges::all_of(v,[](float n) {return std::abs(n)<=0x1p24f;});
    };
    const auto &source=object.source;
    const auto &camera=source.camera;
    if (!bounded(source.anchor) || !std::ranges::all_of(source.billboard,bounded) ||
        !std::ranges::all_of(camera.view,bounded) || !std::ranges::all_of(camera.projection,bounded))
        return false;

    // Evaluate the shader's W row and absolute term magnitudes in double.
    // The margin covers single-precision products, additions, contraction
    // and denorm flushing over the bounded input domain.
    std::array<double,4> w{}, error_scale{};
    for (unsigned col=0;col<4;++col) {
        for (unsigned row=0;row<4;++row) {
            double value=0, magnitude=0;
            if (col<3) {
                value=source.billboard[col][row];
                magnitude=std::abs(value);
            } else {
                for (unsigned term=0;term<4;++term) {
                    const auto product=double(camera.view[term][row])*source.anchor[term];
                    value+=product;
                    magnitude+=std::abs(product);
                }
            }
            w[col]+=double(camera.projection[row][3])*value;
            error_scale[col]+=std::abs(double(camera.projection[row][3]))*magnitude;
        }
    }
    for (const auto &vertex:std::span(geometry.vertices).first(2)) {
        const auto &local=vertex.local;
        if (local[3]!=1.f || !bounded(local)) return false;
        double clip_w=0,magnitude=0;
        for (unsigned col=0;col<4;++col) {
            clip_w+=w[col]*local[col];
            magnitude+=error_scale[col]*std::abs(double(local[col]));
        }
        if (!(clip_w>magnitude*0x1p-16+0x1p-20)) return false;
    }
    return true;
}

bool world_pc_pipelines(const WorldInstance &node,const WorldMaterialPlan &plan,
        WorldPath path,PipelineUse use,std::array<At1HalRenderPipeline,4> &out,bool raster_depth=false) {
    const auto &material=plan.material;
    auto &resident=raster_depth ? out : plan.pipelines[static_cast<unsigned>(path)];
    if (!resident[0] && material.pass_count) {
        std::array<At1HalRenderPipeline,4> pipelines{};
        for(unsigned i=0;i<material.pass_count;++i) {
            pipelines[i]=pc_pipeline_for(material,material.passes[i],path,bool(node.material->replacement),use,
                g_gpu.world_indirect && material.pass_count==1,raster_depth);
            if(!pipelines[i])return false;
        }
        resident=pipelines;
    }
    out=resident;
    return true;
}

// A sampled opacity can cross a coverage threshold even when both source
// endpoints use only one gate. Prepare the material's possible pass layouts
// on the source turn; recording an optional image must remain cache-only.
bool prepare_world_coverage(const WorldInstance &node,const WorldInstance &right) {
    const auto &owner=*node.material;
    const auto &raster=owner.authored;
    if (!raster.tests_opacity()) return true;
    const auto &a=node.source.object,&b=right.source.object;
    const bool tint_changes=a.tint!=b.tint;
    const bool program_changes=a.program && b.program && a.program!=b.program;
    if (!tint_changes && !program_changes) return true;

    const auto texture=owner.replacement ? owner.replacement->texture : node.texture;
    auto vertex=a.program ? pc_material::AlphaRange::bytes() :
        pc_material::AlphaRange{node.mesh->alpha_min,node.mesh->alpha_max,true};
    if (a.floor_plane_count) vertex=pc_material::unite(vertex,pc_material::AlphaRange::constant(128));
    const auto shade=[&](unsigned tint) {
        return pc_material::shaded_alpha(raster,texture ? texture->alpha : pc_material::AlphaRange{},vertex,tint);
    };
    // Texture functions are monotone in nonnegative vertex opacity. Model
    // conversion can wrap a byte, so its immutable interval stays [0,255].
    auto interval=pc_material::unite(shade(a.tint>>24),shade(b.tint>>24));
    if (!interval.known) interval={0,std::numeric_limits<std::uint32_t>::max(),true};
    const auto material=[&](pc_material::AlphaRange alpha) {
        // This is pipeline preparation, not admission. Byte RGB is the
        // capability domain shared by ordinary material layouts; the sampled
        // draw still proves its actual RGB/opacity before using any pipeline.
        return pc_material::compile(raster,{alpha,g_gpu.pc_dual_source,pc_material::RgbRange::bytes});
    };
    auto mixed=material(interval);
    if (mixed.effect==pc_material::Effect::extrapolated_blend) {
        if (interval.minimum>128) return true;
        interval.maximum=std::min(interval.maximum,128u);
        mixed=material(interval);
    }
    if (!mixed.hardware()) return true;
    const bool particle=(unsigned(node.state.xy_kind[2])&4u)!=0;
    const auto path=particle ? (node.program_state.info[1] ? WorldPath::particle_model : WorldPath::particle) :
        (node.program_state.info[1] ? WorldPath::model : WorldPath::field);
    const auto prepare=[&](const pc_material::Material &plan) {
        if (!plan.hardware()) return true;
        for (unsigned i=0;i<plan.pass_count;++i)
            if (!pc_pipeline_for(plan,plan.passes[i],path,bool(owner.replacement),PipelineUse::Draw,
                    g_gpu.world_indirect && plan.pass_count==1)) return false;
        return true;
    };
    if (!prepare(mixed) || !prepare(material(pc_material::AlphaRange::constant(interval.minimum))) ||
        !prepare(material(pc_material::AlphaRange::constant(interval.maximum)))) return false;
    if (owner.atlas_alpha.known && raster.alpha_fail==1 && mixed.pass_count>1) {
        auto proof=pc_material::prove(raster,{interval,g_gpu.pc_dual_source,pc_material::RgbRange::bytes});
        for (const int outcome:{0,1}) {
            proof.atlas_coverage=outcome;
            if (!prepare(pc_material::compile_proven(raster,proof))) return false;
        }
    }
    // EQUAL/NOT_EQUAL can have the same outcome at both interval ends and
    // the opposite one at the reference. Include that interior outcome too.
    const auto reference=raster.reference;
    return reference<=interval.minimum || reference>=interval.maximum ||
        prepare(material(pc_material::AlphaRange::constant(reference)));
}

bool record_world_instance(At1HalEncoder encoder,SceneRenderPass &world_pass,SceneBindings &transient_bindings,
        const WorldInstance &node,
        const SceneWorldDraw &sample,Gen &target,At1HalTexture color,At1HalTextureView color_view,
        At1HalTextureView depth_view,bool exact_attachment_compare,const WorldModelUniform *sampled_program=nullptr,
        const std::shared_ptr<const WorldUvResident> &sampled_uv={},ReplayWorldUploads *replay=nullptr,
        WorldPhaseCamera *phase_camera=nullptr,const WorldParameters *linear_pose=nullptr) {
    if (draw_trace::current) [[unlikely]] {
        if (replay) ++draw_trace::current->source_objects;
        world_pass.begin_object();
    }
    std::optional<WorldDrawParameters> evaluated;
    // Source and held actions already own the pose for this target chart.
    const bool held=&sample==&node.source && (!replay ||
        (node.state.rect==std::array{float(target.logical_w),float(target.logical_h),float(target.h),target.x_scale} &&
         node.state.parameters[1]==float(target.w)));
    if(replay && held && !sampled_program && !sampled_uv && node.prepared_native && node.prepared_native->ready &&
       world_uses_pc_material(node.prepared_native->material,*target.depth_owner,node.material->setup[23])) {
        ++replay->prepared_worlds;
        return record_prepared_world(encoder,world_pass,node,*node.prepared_native,target,color,color_view,depth_view,
            phase_camera,linear_pose);
    }
    const auto &state=phase_camera || held ? node.state : evaluated.emplace(world_uniform(sample,target,*node.mesh));
    const auto &sample_camera=phase_camera ? phase_camera->camera : sample.object.source.camera;
#ifdef _WIN32
    const auto observe_player=[&](bool writes_rgb) {
        // The ordinary field player has entered RGB recording for this color.
        const auto &object=sample.object;
        if (!replay && writes_rgb && node.player_qa_source) {
            const auto &pos=object.source.anchor;
            at1_input_response::add(at1_input_response::world,{node.player_qa_source,object.instance,object.lifetime,
                std::bit_cast<std::uint32_t>(pos[0]),std::bit_cast<std::uint32_t>(pos[2]),target.id,object.frame});
        }
    };
#endif
    const auto &base_program=sampled_program ? *sampled_program : node.program_state;
    std::optional<WorldModelUniform> bound_program;
    const auto uv=[&] {
        if (sampled_uv || !sample.object.program || !sample.object.program->uv) return sampled_uv;
        const auto &value=sample.object.program->uv;
        if (replay) return retained_world_uv_value(value);
        return resolve_world_uv_value(encoder,value,[&] { world_pass.interrupt_for_uv_compute(); },
            world_pass.uv_dependencies());
    }();
    if(uv) {
        auto &bound=bound_program.emplace(base_program);
        bound.info[2]=unsigned(uv->value.slice.offset/16);
        bound.info[3]=0x80000000u|bound.info[2];bound.eye[3]=0;
    }
    const auto &program=bound_program ? *bound_program : base_program;
    if(!replay && !sampled_program && uv) {
        const auto found=LV.world_states.find({node.source.object.lifetime,node.source.object.instance});
        if(found!=LV.world_states.end() && found->second.resource==node.source.object.resource) {
            auto &original=found->second;
            if(!original.program_uniform || original.program_state!=program) {
                original.program_state=program;original.program_uniform=upload_world_model(program);
            }
            node.program_state=program;node.program_uniform=original.program_uniform;
        } else if(!node.program_uniform || node.program_state!=program) {
            node.program_state=program;node.program_uniform=upload_world_model(program);
        }
    }
    const bool particle=(unsigned(state.xy_kind[2])&4u)!=0;
    const auto path=particle ? (program.info[1] ? WorldPath::particle_model : WorldPath::particle) :
                   (program.info[1] ? WorldPath::model : WorldPath::field);
    const auto use=replay ? replay->pipeline_use : PipelineUse::Draw;
    auto look=node.material->look;
    auto &depth=*target.depth_owner;
    const auto &pc_plan=world_pc_material(node,sample,state,program);
    const auto &pc=pc_plan.material;
    // Narrow raw-domain effects can reinterpret the old depth bits. Their
    // explicit dependency is distinct from ordinary PC occlusion. A native
    // material always writes the one D32 attachment used by authored effects.
    const auto depth_mask=node.material->setup[23];
    const bool native=world_uses_pc_material(pc,depth,depth_mask);
    if(native && !pc.pass_count) {
        world_pass.audit_object(node,depth,pc,nullptr,0,0,"empty_output");
        return true;
    }
    if(!native && depth.integer_pending() &&
       (scene_copy_exact_depth(look) || look.zwrite || look.two_pass || look.storage_depth)) {
        if(!world_pass.close(world_split_depth))return false;
        depth.ensure_integer(encoder,target.w,target.h,depth_view);
    }
    if (!native && look.native_compose && look.ztest && !look.storage_depth && exact_attachment_compare && !force_snapshot_z()) {
        auto attachment=look;
        attachment.hardware_z=true;
        // A certified attachment comparison and the immutable integer
        // snapshot make the same depth decision. Keep the resident split
        // passes when a speculative sample would need a cold specialization.
        if (use!=PipelineUse::Cached || world_pipelines_ready(attachment,path)) look=attachment;
    }
    const bool destination=!native && ((look.native_compose && !node.material->setup[51]) || look.gs_source_over);
    const bool exact=!native && scene_copy_exact_depth(look) && !look.hardware_z;
    const auto *setup=node.material->setup.data();
    const auto &raster=node.material->authored;
    const bool ordered_material=g_gpu.map_ordered_pipeline && !replay && !LV.motion_capture &&
        path==WorldPath::model && !state.parameters[2] && !state.floor_info[0] &&
        node.mesh->arity==3 && pc.effect==pc_material::Effect::extrapolated_blend &&
        destination && exact && look.native_compose && look.sloped_depth && !look.storage_depth &&
        look.two_pass && !look.alpha_two && !look.pabe_pass && !look.scene_rgba8 &&
        (raster.color_format==0 ? look.mask==15 : raster.color_format==1 && look.mask==7) &&
        raster.depth_test==2 && (raster.flags&512u) && !(raster.flags&(32u|128u)) && !raster.scanline_mask &&
        raster.alpha==pc_material::AlphaCompare::greater_equal && raster.reference==64 && raster.alpha_fail==1 &&
        depth_mask==0xffffu && (raster.depth_format==PSMZ16 || raster.depth_format==PSMZ16S) &&
        (setup[41]&~1048576u)==0 && !setup[51] &&
        color && color==target.color && color_view && color_view==target.color_view &&
        depth.integer && depth.integer_view && depth.texture && depth_view && depth_view==depth.view;
    const auto ordered_targets=ordered_material ? target.bind_ordered_feedback() : nullptr;
    const bool snapshot_color=destination && !ordered_targets;
    const bool snapshot_depth=exact && !ordered_targets;
    const auto &sc=node.scissor;
    std::optional<WorldUniform> packed_particle;
    const auto pose=[&]() -> const WorldUniform & {
        if (!particle) return state;
        if (!packed_particle) packed_particle=pack_world_particle_parameters(state);
        return *packed_particle;
    };
    scene_snapshot_batch::Rect bounds{sc[0],sc[1],sc[2],sc[3]};
    const bool clipped=state.floor_info[0]!=0;
    // Camera projection treats each point as (x,y,z,1). Homogeneous
    // meshes need the full scissor; particles use their packed billboard bounds.
    if ((destination || exact) && !state.parameters[2] && !program.info[1] && state.xy_kind[3]<2.f &&
        (particle || node.mesh->unit_w))
        bounds=particle ? particle_sample_bounds(bounds,pose()) : world_sample_bounds(node,state,sample_camera);
    // Mixed native coverage is recorded directly, outside the single-pass
    // indirect culler. Reject the entire source draw only when its affine
    // projection cannot reach the scissor in either coverage pass.
    if (!replay && native && pc.pass_count>1 && path==WorldPath::field && !clipped &&
        node.mesh->unit_w && !state.parameters[2] && state.xy_kind[3]<2.f &&
        !world_sample_bounds<true>(node,state,sample_camera).area()) {
        world_pass.audit_object(node,depth,pc,nullptr,0,0,"outside_scissor");
        return true;
    }
    if (!bounds.area()) {
        world_pass.audit_object(node,depth,pc,nullptr,0,0,"empty_bounds");
        return true;
    }
    const NativeBufferSlice *floor_corners=nullptr;
    auto uniform=linear_pose ? linear_pose->slice : node.uniform.slice;
    auto draw_count=node.mesh->count;
    if (clipped) {
        auto &floor=world_floor_clip(*node.mesh,state,replay!=nullptr);
        if(floor.count<3) {
            world_pass.audit_object(node,depth,pc,nullptr,0,0,"floor_clip");
            return true;
        }
        draw_count=(floor.count-2)*3;
        floor_corners=&floor.polygon.slice;
        WorldUniform packed=state;
        packed.floor_info[2]=static_cast<std::uint32_t>(floor_corners->offset/16);
        if(!floor.raster_uniform || floor.raster_state!=packed) {
            floor.raster_uniform=upload_world_parameters(packed);
            floor.raster_state=packed;
        }
        uniform=floor.raster_uniform.slice;
        if(!world_floor_indices) {
            // The common world vertex entry consumes only vertex_index here.
            constexpr std::array<std::uint32_t,(floor_polygon_capacity-2)*3> vertices{};
            world_floor_indices=resident_buffer(std::span<const std::uint32_t>(vertices),At1HalBufferUsage_Vertex,"world floor fan");
        }
    }
    auto program_uniform=node.program_uniform.slice;
    const bool dirty_state=!clipped && (!uniform.buffer || (&state!=&node.state && state!=node.state));
    const bool dirty_program=&program!=&node.program_state && program!=node.program_state;
    const bool replay_dirty=replay && (dirty_state || dirty_program);
    if (replay_dirty) {
        if (!replay->start_poses()) return false;
        if (dirty_state) uniform=replay->poses.append(pose());
        if (dirty_program) program_uniform=replay->poses.append(program);
        if (!uniform.buffer || !program_uniform.buffer) return false;
    } else {
        if (dirty_state) {
            if (!node.sampled_uniform || node.sampled_state!=state) {
                node.sampled_state=state;
                node.sampled_uniform=upload_world_parameters(pose());
            }
            uniform=node.sampled_uniform.slice;
        }
        if (dirty_program) {
            if (!node.sampled_program_uniform || node.sampled_program_state!=program) {
                node.sampled_program_state=program;
                node.sampled_program_uniform=upload_world_model(program);
            }
            program_uniform=node.sampled_program_uniform.slice;
        }
    }
    const WorldCameraLease *camera=nullptr;
    if (!phase_camera || !phase_camera->binding.group) {
        camera=world_camera_parameters(sample_camera,phase_camera ? phase_camera->alpha : 0.f);
        if (!camera) return false;
        if (phase_camera) phase_camera->binding=*camera;
    }
    if (phase_camera) camera=&phase_camera->binding;
    if(!camera)return false;
    const auto camera_offset=static_cast<std::uint32_t>(camera->slice.offset);
    const auto *shadow=replay ? LV.replay_scratch.shadow.get() : scene_shadow(target,snapshot_color);
    if (snapshot_color && !shadow) return false;
    SceneBindingKey key{node.material->buffer.get(),node.mesh->storage.get(),uniform.buffer,
        node.material->replacement ? node.material->replacement->texture->view :
            node.texture ? node.texture->view : LV.dummy_view,
        native_texture_decoder.sampler((node.material->replacement || node.texture) ? node.material->setup.data() : nullptr),LV.dummy_view,
        snapshot_color ? shadow->view : LV.dummy_view,
        snapshot_depth ? target.depth_owner->snapshot_view : LV.dummy_depth_view,true,program_uniform.buffer,
        uv ? uv->value.slice.buffer : LV.dummy_buf,
        // A clipped floor takes the fan path before any model UV reads.
        floor_corners ? floor_corners->buffer : uv ? uv->value.slice.buffer : LV.dummy_buf};
    const bool indirect=native && g_gpu.world_indirect && pc.pass_count==1;
    if (!indirect) {
        key.setup_offset=std::uint64_t(node.material->setup_words)*sizeof(std::uint32_t);
        key.setup_size=sizeof(node.material->setup);
    }
    const auto &z=depth;
    const WorldAttachments attachments{color,native ? nullptr : z.integer,shadow ? shadow->texture : nullptr,z.snapshot,
        color_view,native ? nullptr : z.integer_view,
        native || !look.storage_depth ? depth_view : nullptr,shadow ? shadow->view : nullptr,z.snapshot_view};
    WorldPaint paint;
    paint.vertices=clipped ? world_floor_indices.get() : node.mesh->storage.get();
    const auto first_vertex=clipped ? 0u : node.mesh->first_vertex;
    paint.first=first_vertex;
    paint.material_offsets={static_cast<std::uint32_t>(uniform.offset),static_cast<std::uint32_t>(program_uniform.offset)};
    paint.camera=camera->group.get();
    paint.camera_offset=camera_offset;
    paint.scissor=sc; paint.bounds=bounds;paint.native=native;
    paint.copy_color=snapshot_color; paint.copy_depth=snapshot_depth;
    paint.blend=look.blend && (look.src==kConst || look.src==kInvConst || look.dst==kConst || look.dst==kInvConst);
    paint.blend_constant=look.constant;
    if (world_pass.audits_draws()) paint.indirect_key=key;
#ifdef _WIN32
    bool observe_rgb=false;
#endif
    if(native) {
        const bool raster_depth=qmap_raster_depth_qa() && !replay && !LV.motion_capture &&
            path==WorldPath::field && !clipped && state.parameters[2]==0.f && pc.pass_count==2 &&
            qmap_rectangle_in_front(sample.object);
        if(!world_pc_pipelines(node,pc_plan,path,use,paint.pipelines,raster_depth))return false;
        using Factor=pc_material::Factor;
        paint.blend=pc.source==Factor::constant || pc.source==Factor::inverse_constant ||
            pc.destination==Factor::constant || pc.destination==Factor::inverse_constant;
        paint.blend_constant=double(pc.fixed)/128.0;
        for(unsigned i=0;i<pc.pass_count;++i) {
            if(pc.passes[i].color_mask)paint.writes|=scene_snapshot_batch::color;
#ifdef _WIN32
            observe_rgb |= node.player_qa_source && (pc.passes[i].color_mask&7u)!=0;
#endif
            if(pc.passes[i].depth_write)paint.writes|=scene_snapshot_batch::depth;
        }
        using Gate=pc_material::Gate;
        paint.paired_coverage=node.mesh->arity==3 && draw_count>3 && pc.pass_count==2 &&
            pc.passes[0].gate==Gate::passed && pc.passes[1].gate==Gate::failed &&
            !pc.passes[0].alpha_only && !pc.passes[1].alpha_only &&
            pc.passes[0].dual_source==pc.passes[1].dual_source;
        // The native blend reads only the written color components. With
        // read-only depth, independent color masks keep triangle order on
        // each component even when each pass consumes the whole mesh.
        const bool independent_coverage=pc.pass_count==2 && !pc.passes[0].depth_write &&
            !pc.passes[1].depth_write && !(pc.passes[0].color_mask&pc.passes[1].color_mask);
        paint.count=pc.pass_count==1 || paint.paired_coverage || independent_coverage ? draw_count : node.mesh->arity;
        paint.indirect=indirect;
        if (paint.indirect) {
            paint.setup_words=node.material->setup_words;
            paint.pose_page=uniform.buffer;paint.camera_page=camera->slice.buffer;
            paint.indirect_key=key;paint.mesh_bounds=node.mesh->bounds;
            // Rejecting a whole projected AABB is proven only for the
            // ordinary affine field chart. All other candidates remain
            // GPU-generated but conservatively visible.
            paint.cull=node.mesh->unit_w && !clipped && !state.parameters[2] &&
                state.xy_kind[3]<2.f && path==WorldPath::field;
        }
        bool hit=false;
        auto &recording_bindings=replay_dirty ? replay->materials : transient_bindings;
        if(!replay_dirty && node.texture==node.material->texture) {
            const auto &texture=node.material->replacement ? node.material->replacement->texture : node.texture;
            paint.material=world_scene_bindings().get(key,texture,[&]{return create_scene_material_group(key);},hit);
        } else paint.material=recording_bindings.get(key,[&]{return create_scene_material_group(key);},hit);
        world_pass.binding_audit.record(hit);
        if(!paint.material)return false;
        at1HalBindGroupAddRef(paint.material);
        const std::unique_ptr<std::remove_pointer_t<At1HalBindGroup>,decltype(&at1HalBindGroupRelease)>
            material_lease(paint.material,at1HalBindGroupRelease);
        const auto instances=1u+unsigned(state.parameters[2]!=0.f);
        if(!replay && LV.motion_capture && held && !sample.object.program && !clipped) {
            if(!node.prepared_native)node.prepared_native=std::make_shared<WorldPreparedNative>();
            node.prepared_native->prepare(paint,pc,key,*camera,draw_count,instances);
        }
        if(!linear_pose)apply_qmap_support(paint,*node.material,pc,sample,state,sample_camera);
        world_pass.audit_object(node,depth,pc,&paint,draw_count,instances,
            raster_depth ? "native_direct_raster_depth" : indirect ? "indirect" : "native_direct");
        for(paint.instance=0;paint.instance<instances;++paint.instance)
            for(paint.first=first_vertex;paint.first-first_vertex<draw_count;paint.first+=paint.count)
                if(!world_pass.record(encoder,attachments,paint))return false;
        if(paint.writes&scene_snapshot_batch::depth)depth.mark_native_depth_write(depth_mask,true);
#ifdef _WIN32
        observe_player(observe_rgb);
#endif
        return true;
    }
    if (ordered_targets) {
        bool hit=false;
        paint.material=transient_bindings.get(key,[&]{return create_scene_material_group(key);},hit);
        world_pass.binding_audit.record(hit);
        if (!paint.material) return false;
        paint.count=draw_count;
        paint.pipelines[0]=g_gpu.map_ordered_pipeline;
        paint.writes=scene_snapshot_batch::color | scene_snapshot_batch::depth;
        world_pass.audit_object(node,depth,pc,&paint,draw_count,1,"map_ordered_interlock");
        if (!world_pass.record_map_ordered(encoder,depth_view,ordered_targets,paint)) return false;
        depth.native_write(true,depth_mask);
        return true;
    }
    // A source rectangle has one depth/sample owner across both triangles.
    // General strips/fans retain original triangle order for composition.
    const auto step=(destination || exact || split_draws(look)) ? node.mesh->arity : draw_count;
    paint.count=step;
    unsigned pipeline_count=0;
    bool valid=true;
    const auto prepare=[&](At1HalRenderPipeline pipeline,const Look &mode,bool depth_only,bool alpha_only,unsigned,unsigned) {
        if (!pipeline) valid=false;
        else paint.pipelines[pipeline_count++]=pipeline;
        // Use the same attachment write masks as pipeline creation. Include
        // every split alpha/Z pass, even if coverage may discard its pixels.
        if (!depth_only && (alpha_only || mode.mask)) paint.writes|=scene_snapshot_batch::color;
#ifdef _WIN32
        observe_rgb |= node.player_qa_source && !depth_only && !alpha_only && (mode.mask&7u)!=0;
#endif
        if (writes_depth(mode,depth_only,alpha_only)) paint.writes|=scene_snapshot_batch::depth;
    };
    Run run{};run.look=look;run.vertices=step;run.shapes=1;
    const auto instances=1u+unsigned(state.parameters[2]!=0.f);
    // A destination effect can preserve its incoming Z on FB_ONLY failure
    // in the same pass when the shared float attachment is certified.
    bool fused=false;
    if (!replay && destination && exact && node.mesh->arity==3 &&
        z.exact_float_view && field_capture_material(look,setup) && !force_split_afail()) {
        auto mode=look;
        mode.fused_afail=true;
        mode.two_pass=false;
        if (const auto pipeline=pipeline_for(mode,false,false,nullptr,PipelineUse::Draw,path)) {
            prepare(pipeline,mode,false,false,0,step);
            fused=true;
        }
    }
    if (!fused) {
        if (split_draws(look)) record_split_shapes(run,look,0,prepare,path,use);
        else prepare(pipeline_for(look,false,false,nullptr,use,path),look,false,false,0,step);
    }
    if (!valid) return false;
    bool hit=false;
    auto &recording_bindings=replay_dirty ? replay->materials : transient_bindings;
    if (!replay_dirty && !destination && !exact && node.texture==node.material->texture) {
        const auto &texture=node.material->replacement ? node.material->replacement->texture : node.texture;
        paint.material=world_scene_bindings().get(key,texture,[&]{return create_scene_material_group(key);},hit);
    } else paint.material=recording_bindings.get(key,[&]{return create_scene_material_group(key);},hit);
    world_pass.binding_audit.record(hit);
    if (!paint.material) return false;
    // Keep the exact resource views alive while recording every primitive.
    at1HalBindGroupAddRef(paint.material);
    const std::unique_ptr<std::remove_pointer_t<At1HalBindGroup>,decltype(&at1HalBindGroupRelease)>
        material_lease(paint.material,at1HalBindGroupRelease);
    world_pass.audit_object(node,depth,pc,&paint,draw_count,instances,pc.hardware() ? "depth_domain" : "material_effect");
    const auto &geometry=*node.mesh->source;
    const auto topology=geometry.topology;
    using Topology=scene_source::WorldTopology;
    std::optional<HipSnapshotProjection> hip_bounds;
    if (!replay && path==WorldPath::model && sample.object.space==scene_source::WorldSpace::world &&
        (sample.object.resource>>63)!=0 && pc.effect==pc_material::Effect::extrapolated_blend &&
        destination && exact && paint.count==3 && instances==1 &&
        (topology==Topology::triangles || topology==Topology::strip || topology==Topology::fan) &&
        HipSnapshotProjection::supports(state,program))
        hip_bounds.emplace(state,program);
    if (hip_bounds) {
        // One immutable frontier suffices for adjacent pixel-disjoint
        // primitives. The expanded triangle list can then be issued as a
        // contiguous draw per pipeline, including split FB_ONLY passes.
        // Bound both admission work and copy area; never bridge overlaps
        // or increase logical copy traffic to save a render pass.
        std::array<HipSnapshotProjection::Primitive,8> batch;
        unsigned count=0,start=0;
        scene_snapshot_batch::Rect combined{};
        std::uint64_t pixels=0;
        const auto flush=[&] {
            if (!count) return true;
            paint.first=first_vertex+start;paint.count=count*3;paint.bounds=combined;
            count=0;combined={};pixels=0;
            return world_pass.record(encoder,attachments,paint);
        };
        paint.instance=0;
        for (unsigned at=0;at<draw_count;at+=3) {
            auto primitive=hip_bounds->primitive(bounds,state,geometry,at/3);
            const auto box=primitive.footprint.bounds;
            if (!box.area()) {
                if (!flush()) return false;
                continue;
            }
            if (count && (count==batch.size() ||
                scene_snapshot_batch::unite(combined,box).area()>pixels+box.area() ||
                !std::ranges::all_of(std::span(batch).first(count),[&](const auto &prior) {
                    return HipSnapshotProjection::disjoint(prior,primitive,geometry);
                }))) {
                if (!flush()) return false;
            }
            if (!count) start=at;
            batch[count++]=std::move(primitive);
            combined=scene_snapshot_batch::unite(combined,box);
            pixels+=box.area();
        }
        if (!flush()) return false;
    } else {
        for (paint.instance=0;paint.instance<instances;++paint.instance)
        for (paint.first=first_vertex;paint.first-first_vertex<draw_count;paint.first+=paint.count)
            if (!world_pass.record(encoder,attachments,paint)) return false;
    }
    if(paint.writes&scene_snapshot_batch::depth)
        depth.native_write(look.sloped_depth,depth_mask,!look.storage_depth);
#ifdef _WIN32
    observe_player(observe_rgb);
#endif
    return true;
}

namespace {
bool held_field_material(const OrderedSceneFrame::Draw &draw,std::span<const Vtx> vertices,
        const OrderedSceneFrame &tape,scene_snapshot_batch::Rect box) {
    const auto &words=tape.setup_for(draw);
    if (!draw.destination || draw.self_source || ((words[0]&2u) && !draw.texture) || draw.run.shapes!=1 ||
        draw.run.look.storage_depth || words[51] || !std::ranges::all_of(vertices,[](const Vtx &v) {
            return std::isfinite(v.x) && std::isfinite(v.y);
        })) return false;
    // Held source actions sample the exact material. Only
    // plain materials enter the shared field gather; special charts keep
    // their ordinary ordered painter path.
    if(words[41])return false;
    if (!field_capture_material(draw.run,words.data())) return false;
    if (vertices.size()==3) return true;
    if (vertices.size()!=6) return false;
    // One scratch lane per shape: two triangles may share a lane only on
    // a proven rectangle with a common, exclusively owned raster edge.
    const auto same=[](const Vtx &a,const Vtx &b) { return a.x==b.x && a.y==b.y; };
    const auto &a=vertices[0], &b=vertices[1], &c=vertices[2], &d=vertices[4];
    if (!(a.x<b.x && a.y<c.y && a.y==b.y && a.x==c.x && d.x==b.x && d.y==c.y &&
        same(b,vertices[3]) && same(c,vertices[5]))) return false;
    const auto physical=[&](const Vtx &v) {
        return scene_snapshot_batch::Point{double(v.x)*tape.width/tape.logical_w,double(v.y)*tape.height/tape.logical_h};
    };
    const auto tl=physical(a), tr=physical(b), bl=physical(c), br=physical(d);
    const bool inside=tl.x>1 && tl.y>1 && br.x<double(tape.width)-1 && br.y<double(tape.height)-1;
    return scene_snapshot_batch::disjoint({box,{tl,tr,bl},inside},{box,{tr,br,bl},inside});
}

// Capture uses only frozen material/geometry. Give every shape a separate
// scratch range so one pass can gather across intervening destination writers.
// Only screen effects write this retained sample arena. Resident World
// actions do not shorten its lifetime or force a new wave.
std::vector<HeldFieldWave> plan_held_fields(std::span<const OrderedSceneFrame::Action> actions,
        std::span<const HeldFieldWave::Box> sampled,std::span<const std::uint8_t> admitted) {
    constexpr unsigned max_stack=128; // bound per-fragment resolve work
    constexpr auto max_samples=field_sample_bytes/8;
    std::vector<HeldFieldWave> waves;
    std::vector<HeldFieldWave::Box> run;
    for (std::size_t i=0,n=0;i<actions.size();) {
        const auto *draw=std::get_if<OrderedSceneFrame::Draw>(&actions[i]);
        if (!draw) {
            ++i;
            continue;
        }
        run.clear();
        HeldFieldWave::Box bounds{}, accepted{};
        std::uint64_t pixels=0, accepted_pixels=0;
        unsigned members=0;
        for (unsigned j=0;j<max_stack && i+j<actions.size();++j) {
            const auto *next=std::get_if<OrderedSceneFrame::Draw>(&actions[i+j]);
            if (!next) break;
            const auto box=sampled[n+j];
            if (!box.area() || box.area()>max_samples-pixels || !admitted[n+j]) break;
            run.push_back(box);
            pixels+=box.area(); bounds=scene_snapshot_batch::unite(bounds,box);
            // Do not make a large resolve pass for a sparse union or scan
            // substantially more shape entries than the gather rasterizes.
            if (j>=3 && bounds.area()<=pixels && bounds.area()*(j+1)<=pixels*8) {
                members=j+1; accepted_pixels=pixels; accepted=bounds;
            }
        }
        if (!members) { ++i; ++n; continue; }
        auto &dest=waves.empty() || accepted_pixels>max_samples-waves.back().pixels
            ? waves.emplace_back() : waves.back();
        dest.batches.push_back({i,dest.shapes.size(),members,accepted,{}});
        for (auto box:std::span(run).first(members)) {
            dest.shapes.push_back({box.x,box.y,box.w,box.h,static_cast<std::uint32_t>(dest.pixels)});
            dest.pixels+=box.area();
        }
        i+=members; n+=members;
    }
    return waves;
}
}

// Initializing a retained destination is always work in the caller's
// encoder, never an implicit queue write from mapped GPU memory.
OrderedSceneFrame::Buffer upload_scene_range(At1HalDevice device,At1HalEncoder encoder,
        std::span<const std::byte> data,At1HalBufferUsage usage) {
    auto d=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    d.usage=At1HalBufferUsage_MapWrite|At1HalBufferUsage_CopySrc;
    d.size=data.size_bytes(); d.mappedAtCreation=true;
    const auto staging=OrderedSceneFrame::Buffer(at1HalDeviceCreateBuffer(device,&d),at1HalBufferRelease);
    if (!staging) return {};
    const auto dst=at1HalBufferGetMappedRange(staging.get(),0,d.size);
    if (!dst) return {};
    std::memcpy(dst,data.data(),d.size); at1HalBufferUnmap(staging.get());
    d.usage=usage|At1HalBufferUsage_CopyDst; d.mappedAtCreation=false;
    const auto buffer=OrderedSceneFrame::Buffer(at1HalDeviceCreateBuffer(device,&d),at1HalBufferRelease);
    if (buffer) at1HalEncoderCopyBufferToBuffer(encoder,staging.get(),0,buffer.get(),0,d.size);
    return buffer;
}

bool OrderedSceneFrame::prepare_source(At1HalEncoder encoder) const noexcept try {
    if(!encoder || device!=LV.ctx.device)return false;
    if(geometry && geometry->plan.size()==actions.size())return true;
    constexpr std::size_t budget=16ull<<20;
    if(held_vertices.size()*sizeof(Vtx)+held_setups.size()*sizeof(RasterSetup)>budget)return false;
    auto candidate=std::make_shared<Geometry>();
    candidate->bindings=std::make_shared<SceneBindings>();
    std::vector<std::uint8_t> field;
    field.reserve(held_setups.size());
    candidate->bounds.reserve(held_setups.size());
    candidate->plan.resize(actions.size());
    std::size_t source_copy=actions.size();
    // Read each immutable action once. A self-source draw only consumes
    // the most recent source copy; the last exact-Z reader is sufficient
    // for the conservative "any reader after this action" test.
    for (std::size_t i=0;i<actions.size();++i) {
        candidate->plan[i].prefix_work=candidate->total_work;
        const auto &action=actions[i];
        if (const auto *world=std::get_if<World>(&action)) {
            const auto &mesh=*(*world)->mesh;
            const auto runs=mesh.count/std::max(1u,mesh.arity);
            candidate->total_work+=std::max(1u,runs);
            ++candidate->world_actions;
            continue;
        }
        const auto *draw=std::get_if<Draw>(&action);
        if (!draw) {
            if (const auto *copy=std::get_if<Copy>(&action); copy && *copy==Copy::source) source_copy=i;
            ++candidate->total_work;
            continue;
        }
        candidate->total_work+=std::max(1u,draw->run.shapes);
        if (draw->self_source && source_copy<actions.size()) candidate->plan[source_copy].source_copy_read=true;
        const bool snapshots=draw->destination || scene_copy_exact_depth(draw->run.look);
        const auto vertices=std::span(held_vertices).subspan(draw->run.first_vertex,draw->run.vertices);
        const auto *sc=draw->run.scissor;
        std::array box{sc[0],sc[1],sc[2],sc[3]};
        if(vertices.empty())return false;
        if(snapshots) {
            const double ratio[]{double(width)/logical_w,double(height)/logical_h};
            for(unsigned axis=0;axis<2;++axis) {
                const auto at=[&](const Vtx &v){return double(axis ? v.y : v.x);};
                auto lo=at(vertices.front()),hi=lo;
                for(const auto &v:vertices) {lo=std::min(lo,at(v));hi=std::max(hi,at(v));}
                if(!std::isfinite(lo) || !std::isfinite(hi))continue;
                const auto first=std::max(double(box[axis]),std::floor(lo*ratio[axis])-1);
                const auto end=std::min(double(box[axis])+box[axis+2],std::ceil(hi*ratio[axis])+1);
                if(end<=first) {box[axis+2]=0;break;}
                box[axis]=static_cast<std::uint32_t>(first);box[axis+2]=static_cast<std::uint32_t>(end-first);
            }
        }
        candidate->bounds.push_back({box[0],box[1],box[2],box[3]});
        field.push_back(held_field_material(*draw,vertices,*this,candidate->bounds.back()));
        bool ready=true;
        const auto pipeline=[&](At1HalRenderPipeline p,const Look &,bool,bool,std::uint32_t,std::uint32_t){ready &= p!=nullptr;};
        if(split_draws(draw->run.look))record_split_shapes(draw->run,draw->run.look,0,pipeline);
        else ready=pipeline_for(draw->run.look,false,false)!=nullptr;
        if(!ready)return false;
    }
    if(!held_vertices.empty()) {
        candidate->vertices=upload_scene_range(device,encoder,std::as_bytes(std::span(held_vertices)),At1HalBufferUsage_Vertex);
        candidate->setups=upload_scene_range(device,encoder,std::as_bytes(std::span(held_setups)),At1HalBufferUsage_Storage);
        const std::array<float,4> view{float(logical_w),float(logical_h),float(height),0};
        candidate->view=upload_scene_range(device,encoder,std::as_bytes(std::span(view)),At1HalBufferUsage_Uniform);
        if(!candidate->vertices || !candidate->setups || !candidate->view)return false;
        if(field_capture_enabled() && field_pipelines_ok() && g_gpu.field_storage_alignment) {
            candidate->fields=plan_held_fields(actions,candidate->bounds,field);
            if(!candidate->fields.empty()) {
                std::vector<std::uint32_t> words;
                const auto alignment=std::max<std::size_t>(4,g_gpu.field_storage_alignment);
                const auto append=[&](std::span<const std::array<std::uint32_t,8>> shapes,scene_snapshot_batch::Rect bounds={}) {
                    const auto offset=(words.size()*4+alignment-1)/alignment*alignment;
                    words.resize(offset/4);
                    words.insert(words.end(),{static_cast<std::uint32_t>(shapes.size()),0,0,0,bounds.x,bounds.y,bounds.w,bounds.h});
                    for(const auto &shape:shapes)words.insert(words.end(),shape.begin(),shape.end());
                    return HeldFieldWave::Binding{offset,words.size()*4-offset,{}};
                };
                for(auto &wave:candidate->fields) {
                    wave.binding=append(wave.shapes);
                    for(auto &batch:wave.batches)
                        batch.binding=append(std::span(wave.shapes).subspan(batch.first,batch.count),batch.bounds);
                }
                candidate->metadata=upload_scene_range(device,encoder,std::as_bytes(std::span(words)),At1HalBufferUsage_Storage);
                if(!candidate->metadata)return false;
            }
        }
    } else if(!has_parts())return false;
    geometry=std::move(candidate);
    return true;
} catch(const std::bad_alloc &) {return false;}

static bool shared_world_pose(const WorldInstance &node,const WorldInstance &right,
        unsigned width,unsigned height,unsigned logical_w,unsigned logical_h,float projection,
        std::optional<scene_source::Vector> &translation_end) {
    const auto &a=node.source.object,&b=right.source.object;
    const auto &x=a.source,&y=b.source;
    const auto same_bits=[](const auto &left,const auto &right) {
        return std::memcmp(&left,&right,sizeof left)==0;
    };
    if (a.program || b.program || a.floor_plane_count || b.floor_plane_count ||
        a.space==scene_source::WorldSpace::particle || a.panorama_edge!=scene_source::PanoramaEdge::none ||
        b.panorama_edge!=scene_source::PanoramaEdge::none || !x.version ||
        x.version!=y.version || x.kind!=y.kind || x.anchor[3]!=1.f || y.anchor[3]!=1.f ||
        !same_bits(x.billboard,y.billboard) || a.tint!=b.tint || !same_bits(a.fog,b.fog) ||
        !scene_source::valid(x) || !scene_source::valid(y) ||
        node.state.rect!=std::array{float(logical_w),float(logical_h),float(height),projection} ||
        node.state.parameters[1]!=float(width) || node.state.parameters[2]!=0.f) return false;
    const bool held_anchor=same_bits(x.anchor,y.anchor),held_model=same_bits(a.model,b.model);
    if (held_anchor && held_model) return true;
    // Resolve this retained node's actual opacity/color proof. A later
    // source publication may have reused and changed its material cache.
    // Native materials can translate on the GPU; destination effects still
    // need sampled CPU bounds for their ordered attachment snapshots.
    const auto &material=world_pc_material(node,node.source,node.state,node.program_state).material;
    if (!material.hardware() || (material.uses_depth() && node.material->setup[23]>0xffffffu)) return false;
    const auto usable_translation=[](const auto &from,const auto &to) {
        if (from==to) return false;
        for (const auto &position:{from,to})
            for (float v:position)
                if (v==0.f ? std::signbit(v) : (!std::isnormal(v) || std::abs(v)>0x1p20f)) return false;
        return true;
    };
    if (a.space==scene_source::WorldSpace::billboard && held_model && usable_translation(x.anchor,y.anchor)) {
        translation_end=y.anchor;
        return true;
    }
    if (a.space==scene_source::WorldSpace::world && held_anchor &&
        a.model[3][3]==1.f && b.model[3][3]==1.f && usable_translation(a.model[3],b.model[3])) {
        for (unsigned column=0;column<3;++column)
            if (a.model[column][3]!=0.f || !same_bits(a.model[column],b.model[column])) return false;
        translation_end=b.model[3];
        return true;
    }
    return false;
}

bool OrderedSceneFrame::prepare_pair(const OrderedSceneFrame &right,At1HalEncoder encoder) const noexcept try {
    if(!encoder || device!=LV.ctx.device || right.device!=device || right.continuity!=continuity ||
       right.width!=width || right.height!=height || right.logical_w!=logical_w || right.logical_h!=logical_h ||
       right.projection!=projection || right.scale!=scale || (this!=&right && !moves_to(right)))return false;
    if (geometry && prepared_action_count==actions.size() && prepared_successor.lock()==right.identity) return true;
    if (!prepare_source(encoder)) return false;
    std::vector<WorldEndpoints> endpoints;
    endpoints.reserve(world_nodes.size());
    std::array<CameraPair,camera_pair_limit> pairs{};
    unsigned camera_count=0;
    std::vector<EffectTransition> effects;
    effects.reserve(authored_nodes.size());
    for (const auto &action:actions) {
        if (const auto *effect=std::get_if<Authored>(&action); effect && effect->resident) {
            const auto &recording=*effect->resident;
            const auto found=right.authored_nodes.find({recording.source_lifetime(),recording.source_owner()});
            effects.push_back(scene_motion_renderer().match(recording,
                found==right.authored_nodes.end() ? nullptr : found->second.get()));
        }
        const auto *world=std::get_if<World>(&action);
        if (!world) continue;
        WorldEndpoints match;
        const auto &a=(*world)->source.object;
        const auto next=right.world_nodes.find({a.lifetime,a.instance});
        if (next!=right.world_nodes.end()) {
            const auto &b=next->second->source.object;
            if (same_world_motion_chart(a,b))
                match={next->second.get(),a.model!=b.model,a.tint!=b.tint};
        }
        if (match.right && !prepare_world_coverage(**world,*match.right)) return false;
        std::optional<scene_source::Vector> translation_end;
        if (match.right && shared_world_pose(**world,*match.right,width,height,logical_w,logical_h,projection,translation_end)) {
            const auto &before=a.source.camera,&after=match.right->source.object.source.camera;
            const auto use=std::span(pairs).first(camera_count);
            const auto same=std::ranges::find_if(use,[&](const auto &pair) {
                return !std::memcmp(&pair.left,&before,sizeof before) && !std::memcmp(&pair.right,&after,sizeof after);
            });
            if (same!=use.end()) match.camera_pair=unsigned(same-use.begin());
            else if (camera_count<pairs.size()) {
                match.camera_pair=camera_count;
                pairs[camera_count++]={before,after};
            }
            if (match.camera_pair<camera_pair_limit && translation_end) {
                WorldUniform endpoints=(*world)->state;
                endpoints.translation_end=*translation_end;
                match.linear_pose=upload_world_parameters(endpoints);
                if (!match.linear_pose) match.camera_pair=camera_pair_limit;
            }
        }
        endpoints.push_back(std::move(match));
    }
    camera_pairs=std::move(pairs);
    world_endpoints=std::move(endpoints);
    authored_endpoints=std::move(effects);
    prepared_action_count=actions.size();
    prepared_successor=right.identity;
    return true;
} catch (const std::exception &) { return false; }

static bool replay_held_canvas(At1HalEncoder encoder,At1HalTexture color,At1HalTextureView color_view,
                               const OrderedSceneFrame::Canvas &canvas) {
    const auto &ink=*canvas.ink;
    const auto &r=canvas.bounds;
    if (!g_gpu.canvas_replay || !SC.canvas_view || r.w>SC.canvas_w || r.h>SC.canvas_h) return false;
    At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT,
                                AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
    entries[0].binding=7;entries[0].textureView=color_view;
    entries[1].binding=8;entries[1].textureView=ink.view;
    entries[2].binding=9;entries[2].textureView=SC.canvas_view;
    entries[3].binding=10;entries[3].buffer=ink.header;entries[3].size=32;
    auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout=g_gpu.canvas_replay_layout;desc.entryCount=std::size(entries);desc.entries=entries;
    const auto group=memlog::new_group(LV.ctx.device,&desc);
    if (!group) return false;
    const auto pass=memlog::begin_compute(encoder,nullptr);
    at1HalComputePassSetPipeline(pass,g_gpu.canvas_replay);
    at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
    at1HalComputePassDispatchWorkgroups(pass,(r.w+7)/8,(r.h+7)/8,1);
    at1HalComputePassEnd(pass);
    at1HalComputePassRelease(pass);
    memlog::del_group(group);
    auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=SC.canvas_scratch;to.texture=color;to.origin={r.x,r.y,0};
    const At1HalExtent3D extent{r.w,r.h,1};
    at1HalEncoderCopyTextureToTexture(encoder,&from,&to,&extent);
    return true;
}

bool record_motion_seed(At1HalEncoder encoder,const OrderedSceneFrame::Seed &seed,
        const ::at1::wgpu_scene::HeldSceneTarget &output,SceneDepth &scratch) {
    const auto layout=output.layout();
    const At1HalExtent3D extent{layout.width,layout.height,1};
    copy_seed_plane(encoder,seed.color,output.color(),extent);
    if(seed.exact) copy_seed_plane(encoder,seed.exact,scratch.integer,extent);
    if(seed.depth) copy_seed_plane(encoder,seed.depth,output.depth(),extent,At1HalTextureAspect_DepthOnly);
    scratch.exact_float_view=seed.exact_float_view;
    scratch.z16_range=seed.z16_range;
    scratch.z24_range=seed.z24_range;
    scratch.integer_pending_=seed.integer_pending;
    scratch.integer_derivable_=seed.integer_derivable;
    if(!seed.known_depth) return true;

    // Keep the copied RGBA out of this pass. The Z-only targets are the
    // existing exclusive output and raw replay scratch, never the sources.
    const auto known=*seed.known_depth;
    auto exact=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    exact.view=scratch.integer_view;exact.loadOp=At1HalLoadOp_Clear;exact.storeOp=At1HalStoreOp_Store;
    exact.clearValue.r=double(known.raw);
    auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view=output.views().depth;depth.depthLoadOp=At1HalLoadOp_Clear;depth.depthStoreOp=At1HalStoreOp_Store;
    depth.depthClearValue=float(known.raw)/16777216.f;
    auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount=1;desc.colorAttachments=&exact;
    if(known.float_known) desc.depthStencilAttachment=&depth;
    const auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);
    if(!pass) return false;
    at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    return true;
}

bool OrderedSceneFrame::record_to(const MotionScene &other,::at1::scene_motion::Sample sample,
        At1HalEncoder encoder,const ::at1::wgpu_scene::HeldSceneTarget &output) const {
    return sample.offset_ns>0 && sample.offset_ns<sample.span_ns && record_sample(other,sample,encoder,output);
}

unsigned OrderedSceneFrame::record_ordered(const MotionScene &other,::at1::scene_motion::Sample sample,
        std::span<const At1HalEncoder> encoders,const ::at1::wgpu_scene::HeldSceneTarget &output) const {
    if (sample.offset_ns<=0 || sample.offset_ns>=sample.span_ns || encoders.empty()) return 0;
    ChunkProof chunks{encoders.subspan(1)};
    // The window's optional sample may only use resident World PSOs. A
    // synchronous driver compile here would spend the source's turn too.
    return record_sample(other,sample,encoders.front(),output,encoders.size()>1 ? &chunks : nullptr,PipelineUse::Cached) ?
        chunks.used+1 : 0;
}

bool OrderedSceneFrame::record_sample(const MotionScene &other,::at1::scene_motion::Sample sample,
        At1HalEncoder encoder,const ::at1::wgpu_scene::HeldSceneTarget &output,ChunkProof *chunks,
        PipelineUse world_pipeline_use) const try {
    const auto *right=dynamic_cast<const OrderedSceneFrame *>(&other);
    if (!right || !encoder || !(sample.span_ns>0 && sample.offset_ns>=0 && sample.offset_ns<=sample.span_ns) || device!=LV.ctx.device ||
        output.layout().width!=width || output.layout().height!=height || output.views().x_scale!=projection) return false;
    if (right->device!=device || right->continuity!=continuity ||
        right->width!=width || right->height!=height || right->logical_w!=logical_w ||
        right->logical_h!=logical_h || right->projection!=projection || right->scale!=scale) return false;
    if(!geometry || prepared_action_count!=actions.size() || prepared_successor.lock()!=right->identity)return false;
    const auto draw_frame=draw_trace::open("sample",picture,right->picture,sample.offset_ns,sample.span_ns);
    const draw_trace::Current draw_scope(draw_frame);
    draw_trace::watch(encoder);
    using Box=scene_snapshot_batch::Rect;
    const auto begin=tail_trace::Clock::now();
    const auto actions=std::span(this->actions);
    if (chunks) {
        chunks->used=0;
        if (chunks->following.size()>=MotionScene::max_encoder_count) return false;
        for (unsigned j=0;j<chunks->following.size();++j) {
            const auto next=chunks->following[j];
            const auto prior=chunks->following.first(j);
            if (!next || next==encoder || std::ranges::find(prior,next)!=prior.end()) return false;
        }
    }
    const auto &plan=geometry->plan;
    const auto total_work=geometry->total_work;
    ReplayWorldUploads uploads(device,encoder,*geometry,world_pipeline_use);
    const auto sampled=std::span(geometry->bounds);
    const auto &waves=geometry->fields;
    const auto &initial=seed;
    const auto scratch=native_replay_scratch(width,height);
    if(!scratch)return false;
    auto &target=*scratch;
    const auto *shadow=LV.replay_scratch.shadow.get();
    target.logical_w=logical_w;target.logical_h=logical_h;target.x_scale=projection;target.widescreen=projection<1.f;
    unsigned binding_creates=0,field_groups=0,field_members=0,gather_passes=0,snapshot_groups=0,joined=0;
    unsigned authored_depth_deferred=0;
    const float alpha=static_cast<float>(sample.alpha());
    scene_camera::SampleCache cameras;
    std::array<WorldPhaseCamera,camera_pair_limit> phase_cameras;
    unsigned phase_camera_worlds=0,phase_camera_pairs=0,gpu_pose_worlds=0;
    std::size_t world_index=0,authored_index=0;
    const auto vb=geometry->vertices ? geometry->vertices.get() : LV.dummy_buf;
    const auto sb=geometry->setups ? geometry->setups.get() : LV.dummy_buf;
    const auto view=geometry->view ? geometry->view.get() : LV.dummy_buf;
    const auto metadata=geometry->metadata ? geometry->metadata.get() : LV.dummy_buf;

    // Initialize all three private planes from the exact ordered prefix or
    // the authored clear; never use a finished endpoint as the background.
    const auto actual=output.views();
    const auto pass=[&](bool clear_pass,bool storage,bool gather=false) {
        At1HalRenderPassColorAttachment colors[2]{AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        colors[0].view=actual.color;
        colors[1].view=target.depth_owner->integer_view;
        colors[0].clearValue={clear[0]/255.,clear[1]/255.,clear[2]/255.,clear[3]/255.};
        for (auto &a:colors) {
            a.loadOp=clear_pass ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
            a.storeOp=At1HalStoreOp_Store;
        }
        auto z=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        z.view=actual.depth;
        z.depthLoadOp=clear_pass ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
        z.depthStoreOp=At1HalStoreOp_Store;
        z.depthClearValue=0;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachmentCount=gather ? 1 : 2;desc.colorAttachments=colors;
        desc.depthStencilAttachment=(storage || gather) ? nullptr : &z;
        return at1HalEncoderBeginRenderPass(encoder,&desc);
    };
    const auto end_pass=[](At1HalRenderPass &rp) {
        if (rp) { at1HalRenderPassEnd(rp); at1HalRenderPassRelease(rp); rp=nullptr; }
    };

    const auto copy_box=[&](At1HalTexture src,At1HalTexture dst,Box box,At1HalTextureAspect aspect) {
        auto a=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,b=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        a.texture=src;b.texture=dst;
        a.aspect=b.aspect=aspect;
        a.origin=b.origin={box.x,box.y,0};
        const At1HalExtent3D extent{box.w,box.h,1};
        at1HalEncoderCopyTextureToTexture(encoder,&a,&b,&extent);
    };
    const auto copy=[&](At1HalTexture src,At1HalTexture dst,At1HalTextureAspect aspect=At1HalTextureAspect_All) {
        copy_box(src,dst,{0,0,width,height},aspect);
    };
    const auto bind_for=[&](const Draw &draw,bool destination) -> At1HalBindGroup {
        const SceneBindingKey key{sb,LV.dummy_buf,view,
            draw.texture ? draw.texture->view : LV.dummy_view,
            native_texture_decoder.sampler(draw.texture ? setup_for(draw).data() : nullptr),
            draw.self_source ? target.source_snapshot_view : LV.dummy_view,
            destination ? shadow->view : LV.dummy_view,target.depth_owner->snapshot_view};
        if(!key.source || !key.destination)return nullptr;
        bool hit=false;
        return geometry->bindings->get(key,[&]{++binding_creates;return create_scene_material_group(key);},hit);
    };
    At1HalBindGroup field_binding{};
    constexpr std::uint32_t zero_offset=0;
    const unsigned field_offsets=g_gpu.field_dynamic_meta?1u:0u;
    const auto *field_offset=field_offsets?&zero_offset:nullptr;
    const auto bind_field=[&](const HeldFieldWave::Binding &range) {
        if(!range.group) {
            At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
            entries[0].buffer=metadata;entries[0].offset=range.offset;entries[0].size=range.size;
            entries[1].binding=1;entries[1].buffer=g_gpu.field_samples;entries[1].size=field_sample_bytes;
            auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
            desc.layout=g_gpu.field_layout;desc.entryCount=std::size(entries);desc.entries=entries;
            ++binding_creates;
            range.group={memlog::new_group(device,&desc),memlog::del_group};
        }
        field_binding=range.group.get();
        return field_binding!=nullptr;
    };
    struct PassGuard {
        decltype(end_pass) &close;
        At1HalRenderPass pass{};
        ~PassGuard() { close(pass); }
    } render{end_pass};
    auto &rp=render.pass;
    NativePassCommands commands(nullptr);
    const auto finish_pass=[&] { end_pass(rp); commands.reset(); };
    SceneRenderPass world_pass;
    const auto start_vertices=[&](At1HalRenderPass p) {
        commands.reset(p);
        commands.vertices(0,vb);
    };
    auto &replay_depth=*target.depth_owner;
    if (initial) {
        if(!record_motion_seed(encoder,*initial,output,replay_depth)) return false;
    } else {
        rp=pass(true,false);
        if (!rp) return false;
        end_pass(rp);
        replay_depth.native_clear();
    }
    // The replay scratch is reused with a different exclusive float plane
    // on each recording. Its range and integer-equivalence certificates
    // come independently from that seed or the paired zero clear above.
    const bool seed_z16=replay_depth.exact_float_view && replay_depth.z16_range;
    const auto after_draw_depth=[&](const Look &look,const std::uint32_t *setup) {
        if (look.zwrite || look.two_pass)
            replay_depth.native_write(look.sloped_depth,screen_depth_upper_bound(setup),!look.storage_depth);
    };
    bool storage=false;
    std::size_t n=0, copied_until=0, wave_index=0, batch_index=0;
    const auto field_batch=[&](std::size_t w,std::size_t b,std::size_t i) -> const HeldFieldWave::Batch* {
        if (w==waves.size()) return nullptr;
        const auto &batch=waves[w].batches[b];
        return batch.action==i ? &batch : nullptr;
    };
    const auto advance_field=[&](std::size_t &w,std::size_t &b) {
        if (++b==waves[w].batches.size()) { ++w; b=0; }
    };
    // Only claim coverage of the last actual copy. Color-only draws and
    // changes of pass do not invalidate exact Z; any authoritative write
    // or scratch-using import does.
    Box cached_depth{};
    const auto covered_depth=[&](Box box) {
        return cached_depth.area() && box.x>=cached_depth.x && box.y>=cached_depth.y &&
            box.x+box.w<=cached_depth.x+cached_depth.w && box.y+box.h<=cached_depth.y+cached_depth.h;
    };
    const auto snapshot_frontier=[&](std::size_t i,const Draw &first) {
        finish_pass();
        // Coalesce adjacent destination-dependent operations into one pass
        // only when their actual guarded sample rectangles don't intersect.
        // Each snapshot is still taken before its original ordered consumer.
        // Feedback, imports, draw-mode changes and scratch reuse split this
        // frontier even when their eventual scene footprint looks disjoint.
        std::array<Box,128> boxes;
        std::array<std::uint8_t,128> planes;
        unsigned count=0;
        auto w=wave_index,b=batch_index,d=n;
        for (auto j=i; j<actions.size() && count<boxes.size();) {
            const auto *draw=std::get_if<Draw>(&actions[j]);
            if (!draw || draw->run.look.storage_depth!=first.run.look.storage_depth) break;
            const auto *field=field_batch(w,b,j);
            if (count && (first.self_source || draw->self_source || (field && !b))) break;
            const bool color=field || draw->destination;
            const bool depth=field || scene_copy_exact_depth(draw->run.look);
            const auto box=field ? field->bounds : sampled[d];
            if (!(color || depth) || !box.area() || !std::all_of(boxes.begin(),boxes.begin()+count,[box](Box other) {
                return scene_snapshot_batch::disjoint({other,{},false},{box,{},false});
            })) break;
            boxes[count]=box;
            planes[count++]=unsigned(color)|unsigned(depth && !covered_depth(box))<<1;
            const auto actions_covered=field ? field->count : 1;
            d+=actions_covered; j+=actions_covered; copied_until=j;
            if (field) advance_field(w,b);
        }
        std::array<Box,128> regions;
        for (unsigned plane=0;plane<2;++plane) {
            unsigned used=0;
            for (unsigned slot=0;slot<count;++slot)
                if (planes[slot]&(1u<<plane)) regions[used++]=boxes[slot];
            if (!used) continue;
            if (plane) replay_depth.ensure_integer(encoder,width,height,actual.depth);
            scene_snapshot_batch::emit_copy_regions(std::span(regions).first(used),[&](Box region) {
                copy_box(plane ? target.depth_owner->integer : output.color(),
                         plane ? target.depth_owner->snapshot : shadow->texture,region,At1HalTextureAspect_All);
                if (plane) cached_depth=region;
            });
        }
        snapshot_groups+=count>1;
        return count!=0;
    };
    for (std::size_t i=0;i<actions.size();++i) {
        const auto &action=actions[i];
        if (chunks && chunks->used<chunks->following.size()) {
            const auto prefix_work=plan[i].prefix_work;
            const auto target_work=total_work*(chunks->used+1)/(chunks->following.size()+1);
            const bool within_world=i && std::holds_alternative<World>(actions[i-1]) && std::holds_alternative<World>(action);
            // Keep existing held-wave/snapshot dependencies intact. A nearby
            // World boundary is preferred to forcing a short field suffix.
            if (i && !batch_index && copied_until<=i && prefix_work>=target_work &&
                (!within_world || prefix_work>=target_work+8)) {
                finish_pass();
                if (!world_pass.close()) return false;
                encoder=chunks->following[chunks->used++];
                draw_trace::watch(encoder);
                uploads.poses.select_encoder(encoder);
            }
        }
        if (!std::holds_alternative<World>(action) && !std::holds_alternative<Authored>(action) &&
            !world_pass.close()) return false;

        if (const auto *canvas=std::get_if<Canvas>(&action)) {
            finish_pass();
            ++binding_creates;
            if (!replay_held_canvas(encoder,output.color(),actual.color,*canvas)) return false;
            continue;
        }
        if (const auto c=std::get_if<Copy>(&action)) {
            finish_pass();
            if (*c==Copy::source) {
                if (!plan[i].source_copy_read) continue;
                make_source_snapshot(target);
                if (!target.source_snapshot_view) return false;
                copy(output.color(),target.source_snapshot);
            }
            continue;
        }
        if (const auto a=std::get_if<Authored>(&action)) {
            finish_pass();
            auto &renderer=scene_motion_renderer();
            using Recording=::at1::wgpu_scene::EffectRenderer::Recording;
            std::unique_ptr<Recording> prepared;
            const Recording *left=a->resident.get();
            const EffectTransition *transition=nullptr;
            if (left) {
                if (authored_index==authored_endpoints.size()) return false;
                transition=&authored_endpoints[authored_index++];
            } else {
                prepared=renderer.prepare(*a->group,actual,{0,255,255},::at1::effect_trig::source);
                if (!prepared) return false;
                left=prepared.get();
            }
            const auto *endpoint=transition ? transition->successor() : nullptr;
            const auto &selected=alpha==1 && endpoint ? *endpoint : *left;
            const bool writes=selected.writes_scene_depth();
            if (writes) cached_depth={};
            const SceneAuthoredDepth depth(replay_depth,actual.depth,width,height,writes);
            const auto exact_view=replay_depth.integer_view;
            const bool share=selected.shares_scene_pass() && (depth.exact_attachment() ||
                (depth.write==SceneAuthoredDepth::Write::none && world_pass.has_pass(encoder,actual.color,exact_view,actual.depth)));
            if (!share && !world_pass.close()) return false;
            depth.before(encoder);
            const auto shared=share ? world_pass.open_effects(encoder,actual.color,exact_view,actual.depth,writes) : nullptr;
            if (share && !shared) return false;
            const auto exact=share ? exact_view : depth.exact_attachment();
            if (!(prepared ? renderer.record(encoder,*left,exact,shared) :
                renderer.record_sample(encoder,*left,*transition,alpha,actual,exact,shared))) return false;
            depth.after(encoder);
            authored_depth_deferred+=depth.write==SceneAuthoredDepth::Write::deferred;
            continue;
        }
        if (const auto world=std::get_if<World>(&action)) {
            finish_pass(); cached_depth={};
            const auto &node=**world;
            if (world_index==world_endpoints.size()) return false;
            const auto &match=world_endpoints[world_index++];
            const auto *setup=node.material->setup.data();
            const bool attachment_compare=replay_depth.world_attachment_compare(setup[23]);
            const bool translation_ready=[&] {
                if (!match.linear_pose) return true;
                // An earlier replay effect can change the depth domain after
                // pair preparation. Such a draw needs the sampled CPU pose
                // and its current snapshot bounds, never a stale source box.
                if (node.prepared_native && node.prepared_native->ready)
                    return world_uses_pc_material(node.prepared_native->material,replay_depth,setup[23]);
                const auto &plan=world_pc_material(node,node.source,node.state,node.program_state);
                if (!world_uses_pc_material(plan.material,replay_depth,setup[23])) return false;
                std::array<At1HalRenderPipeline,4> pipelines{};
                return world_pc_pipelines(node,plan,WorldPath::field,world_pipeline_use,pipelines);
            }();
            if (match.camera_pair<phase_cameras.size() && translation_ready) {
                auto &phase=phase_cameras[match.camera_pair];
                const auto &a=node.source.object,&b=match.right->source.object;
                const auto fog=std::lerp(a.fog,b.fog,float(alpha));
                // Keep the old object interpolation if an equal value still
                // changes representation, e.g. a library's signed-zero lerp.
                if (std::bit_cast<std::uint32_t>(fog)==std::bit_cast<std::uint32_t>(a.fog)) {
                    if (!phase.sampled) {
                        phase.sampled=true;
                        auto before=a.source,after=b.source;
                        const auto &pair=camera_pairs[match.camera_pair];
                        before.camera=pair.left;after.camera=pair.right;
                        after.local=before.local;after.anchor=before.anchor;
                        if (const auto sampled=scene_camera::evaluate_instance(before,after,alpha,&cameras)) {
                            phase.camera=sampled->camera;
                            phase.alpha=alpha;
                            phase.valid=true;
                            ++phase_camera_pairs;
                        }
                    }
                    if (phase.valid) {
                        if (!record_world_instance(encoder,world_pass,*geometry->bindings,node,node.source,target,
                                output.color(),actual.color,actual.depth,attachment_compare,nullptr,{},&uploads,
                                &phase,match.linear_pose ? &match.linear_pose : nullptr))
                            return false;
                        ++phase_camera_worlds;
                        gpu_pose_worlds+=bool(match.linear_pose);
                        continue;
                    }
                }
            }
            if (!match.right) {
                if (!record_world_instance(encoder,world_pass,*geometry->bindings,node,node.source,target,
                        output.color(),actual.color,actual.depth,attachment_compare,nullptr,{},&uploads))
                    return false;
                continue;
            }
            auto pose=node.source;
            std::optional<WorldModelUniform> program;
            std::shared_ptr<const WorldUvResident> sampled_uv;
            const auto &end=match.right->source.object;
            auto transform=end.source;
            // Geometry revisions/cels change discretely at a source tick;
            // camera and instance state still sample the persistent node.
            transform.local=pose.object.source.local;
            if (const auto sampled=scene_camera::evaluate_instance(pose.object.source,transform,alpha,&cameras))
                pose.object.source=*sampled;
            if (match.model_changes) {
                if (const auto model=scene_camera::evaluate_transform(pose.object.model,end.model,alpha))
                    pose.object.model=*model;
            }
            if (match.tint_changes) {
                std::uint32_t tint=0;
                for (unsigned c=0;c<4;++c) {
                    const auto a=(pose.object.tint>>(c*8))&255u,b=(end.tint>>(c*8))&255u;
                    tint|=std::uint32_t(std::lround(std::lerp(float(a),float(b),alpha)))<<(c*8);
                }
                pose.object.tint=tint;
            }
            pose.object.fog=std::lerp(pose.object.fog,end.fog,float(alpha));
            if (pose.object.floor_plane_count==end.floor_plane_count)
                for (unsigned i=0;i<pose.object.floor_plane_count;++i)
                    for (unsigned j=0;j<4;++j)
                        pose.object.floor_planes[i][j]=std::lerp(pose.object.floor_planes[i][j],end.floor_planes[i][j],alpha);
            if(pose.object.space==scene_source::WorldSpace::particle) {
                auto &p=pose.object.particle;
                const auto &q=end.particle;
                if(const auto attached=scene_camera::evaluate_transform(p.camera_transform,q.camera_transform,alpha))
                    p.camera_transform=*attached;
                for(unsigned axis=0;axis<4;++axis)
                    p.translation[axis]=std::lerp(p.translation[axis],q.translation[axis],float(alpha));
                for(unsigned axis=0;axis<2;++axis)
                    p.extent_rotation[axis]=std::lerp(p.extent_rotation[axis],q.extent_rotation[axis],float(alpha));
                if(alpha>=1) p.extent_rotation=q.extent_rotation;
                else if(alpha>0 && (p.extent_rotation[2]!=q.extent_rotation[2] || p.extent_rotation[3]!=q.extent_rotation[3])) {
                    const auto left=std::atan2(double(p.extent_rotation[3]),double(p.extent_rotation[2]));
                    const auto right=std::atan2(double(q.extent_rotation[3]),double(q.extent_rotation[2]));
                    const auto angle=left+std::remainder(right-left,2.0*std::acos(-1.0))*alpha;
                    p.extent_rotation[2]=float(std::cos(angle));p.extent_rotation[3]=float(std::sin(angle));
                }
            }
            if(pose.object.program) {
                program=sample_world_model(node.source.object,end,alpha,&cameras);
                if (end.program && (node.source.object.program->uv || end.program->uv))
                    sampled_uv=sample_world_uv_value(encoder,node.source.object.program->uv,end.program->uv,alpha,
                        [&] { world_pass.interrupt_for_uv_compute(); },world_pass.uv_dependencies());
            }
            if (!record_world_instance(encoder,world_pass,*geometry->bindings,node,pose,target,
                    output.color(),actual.color,actual.depth,attachment_compare,program ? &*program : nullptr,sampled_uv,&uploads))
                return false;
            continue;
        }
        const auto &draw=std::get<Draw>(action);
        const auto &run=draw.run;
        const auto &look=run.look;
        const bool snapshots=draw.destination || scene_copy_exact_depth(look);
        if (!sampled[n].area()) { ++n; continue; }
        // A raw writer may preserve cells and use a raster depth that is
        // intentionally off the integer grid. Export before that writer,
        // not afterward when conversion would lose its authoritative bits.
        if (replay_depth.integer_pending() &&
            (look.zwrite || look.two_pass || look.storage_depth)) {
            finish_pass();
            replay_depth.ensure_integer(encoder,width,height,actual.depth);
        }
        if (const auto *batch=field_batch(wave_index,batch_index,i)) {
            const auto &wave=waves[wave_index];
            if (!batch_index) {
                finish_pass();
                if (!bind_field(wave.binding)) return false;
                at1HalEncoderClearBuffer(encoder,g_gpu.field_samples,0,wave.pixels*8);
                rp=pass(false,false,true);
                if (!rp) return false;
                start_vertices(rp);
                commands.pipeline(g_gpu.field_pipelines[0]);
                commands.binding(1,field_binding,field_offset);
                for (const auto &b:wave.batches) for (std::size_t j=0;j<b.count;++j) {
                    const auto &d=std::get<Draw>(actions[b.action+j]);
                    const auto source=bind_for(d,false);
                    if (!source) return false;
                    commands.binding(0,source);
                    commands.scissor(d.run.scissor);
                    commands.draw(d.run.vertices,d.run.first_vertex,b.first+j);
                }
                finish_pass();
                ++gather_passes;
            }
            // Unlike gather, compose reads preceding color and Z. Snapshot
            // only the admitted rectangle at its exact position; shaders
            // reproduce GS byte math and separately gate both Z planes.
            if (i>=copied_until && !snapshot_frontier(i,draw)) return false;
            const auto material=bind_for(draw,true);
            if (!material || !bind_field(batch->binding)) return false;
            if (!rp) {
                storage=false;
                rp=pass(false,false);
                if (!rp) return false;
                start_vertices(rp);
            }
            const auto b=batch->bounds;
            commands.scissor(b.x,b.y,b.w,b.h);
            commands.binding(0,material);
            commands.binding(1,field_binding,field_offset);
            for (unsigned phase=1;phase<=2;++phase) {
                commands.pipeline(g_gpu.field_pipelines[phase]);
                commands.draw(3,0);
            }
            cached_depth={};
            // Field admission fixes the writer to Z16S, and resolve writes
            // both planes from the same exact sample, or leaves both intact.
            ++field_groups; field_members+=batch->count;
            i+=batch->count-1; n+=batch->count;
            advance_field(wave_index,batch_index);
            continue;
        }
        if (snapshots && i>=copied_until && !snapshot_frontier(i,draw)) return false;
        if (storage!=look.storage_depth) finish_pass();
        const auto bind=bind_for(draw,draw.destination);
        if (!bind) return false;
        if (!rp) {
            storage=look.storage_depth;
            rp=pass(false,storage);
            if (!rp) return false;
            start_vertices(rp);
        }
        commands.binding(0,bind);
        commands.scissor(run.scissor);
        if (look.blend && (look.src==kConst || look.src==kInvConst || look.dst==kConst || look.dst==kInvConst)) {
            commands.blend(look.constant);
        }
        bool valid=true;
        const auto paint=[&](At1HalRenderPipeline pipeline,const Look &,bool,bool,std::uint32_t first,std::uint32_t count) {
            if (pipeline) {
                commands.pipeline(pipeline);
                commands.draw(count,first);
            } else valid=false;
        };
        const auto at=run.first_vertex;
        ++n;
        after_draw_depth(look,setup_for(draw).data());
        if (split_draws(look)) {
            record_split_shapes(run,look,at,paint);
        } else {
            auto count=run.vertices;
            if (!snapshots && !draw.self_source) for (;i+1<actions.size();++i,++n,++joined) {
                const auto *next=std::get_if<Draw>(&actions[i+1]);
                if (!next || next->destination || next->self_source || next->texture!=draw.texture ||
                    !(next->run.look==look) || next->run.first_vertex!=at+count ||
                    std::memcmp(run.scissor,next->run.scissor,sizeof run.scissor)) break;
                after_draw_depth(look,setup_for(*next).data());
                count+=next->run.vertices;
            }
            paint(pipeline_for(look,false,false),look,false,false,at,count);
        }
        if (!valid) return false;
        if (look.zwrite || look.two_pass) cached_depth={};
    }
    finish_pass();
    if (!world_pass.finish() || !uploads.finish()) return false;
    if (draw_frame) draw_frame->sealed=true;
    if (trace || right->trace) {
        const auto ms=std::chrono::duration<double,std::milli>(tail_trace::Clock::now()-begin).count();
        std::fprintf(stderr,"[motion-replay] left=%llu right=%llu actions=%zu bindings=%u field_groups=%u field_shapes=%u gathers=%u disjoint_groups=%u joined=%u world_passes=%u world_runs=%u record_ms=%.3f world_native_direct_draws=%u world_effect_draws=%u world_color_copies=%u world_depth_copies=%u world_copy_bytes=%llu seed_z16=%u\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(right->picture),actions.size(),
            binding_creates,field_groups,field_members,gather_passes,snapshot_groups,joined,world_pass.pass_count,world_pass.draw_count,ms,
            world_pass.native_draws,world_pass.effect_draws,world_pass.color_copies,world_pass.depth_copies,
            static_cast<unsigned long long>(world_pass.copied_bytes),unsigned(seed_z16));
        std::fprintf(stderr,"[motion-uploads] left=%llu right=%llu pose_slices=%u pose_payload=%llu pose_copy=%llu prepared_worlds=%u\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(right->picture),
            uploads.poses.slices(),static_cast<unsigned long long>(uploads.poses.payload_bytes()),
            static_cast<unsigned long long>(uploads.poses.copy_bytes()),uploads.prepared_worlds);
        if (phase_camera_worlds) std::fprintf(stderr,
            "[motion-camera-phase] left=%llu right=%llu shared_worlds=%u shared_camera_pairs=%u gpu_poses=%u\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(right->picture),
            phase_camera_worlds,phase_camera_pairs,gpu_pose_worlds);
        if (authored_depth_deferred || world_pass.mixed_passes)
            std::fprintf(stderr,"[motion-authored-depth] left=%llu right=%llu deferred=%u shared_passes=%u\n",
                static_cast<unsigned long long>(picture),static_cast<unsigned long long>(right->picture),
                authored_depth_deferred,world_pass.mixed_passes);
        std::fprintf(stderr,"[world-indirect] route=sample frame=%llu candidates=%u buckets=%u dispatches=%u count=%u\n",
            static_cast<unsigned long long>(picture),world_pass.indirect_candidates,world_pass.indirect_buckets,
            world_pass.indirect_dispatches,unsigned(g_gpu.world_indirect_count));
        world_pass.binding_audit.trace("sample",picture);
    }
    field_params.flush();
    flush_world_parameters();
    return true;
} catch (const std::exception &error) {
    std::fprintf(stderr,"[motion-replay] refused: %s\n",error.what());
    return false;
}

} // namespace live



static bool source_needs_decode(const std::uint32_t *setup,bool replacement) {
    if(!(setup[0]&2u) || replacement) return false;
    return !(setup[41]&(8u|4096u|4194304u));
}

namespace {


// Diagnostic only. Aggregate effective scene setups, not individual pixels,
// packet payloads, UVs or vertex coordinates. Rect bytes are attributable
// before unioning disjoint copy boxes; at1-tail retains physical copy totals.
struct SnapshotCensus {
    struct Key {
        std::uint64_t color_resource,depth_resource;
        unsigned width,height,color_format,depth_format,zmask,fbmask,flags,modes,aref,fix;
        unsigned texture_format,texture_extent,texture,source,state,flat,shape,gate,color_mode,span_x,span_y,planes;
        auto operator<=>(const Key &) const = default;
    };
    struct Row {
        unsigned count{}, z_min=~0u, z_max{}, width{}, height{};
        std::uint64_t rgb{}, depth{};
    };
    static constexpr std::size_t max_rows=512;
    std::map<Key,Row> rows;
    std::uint64_t frame{}, dropped{}, unpaired{}, rgb{}, depth{};

    static SnapshotCensus *for_frame(std::uint64_t frame) {
        if (!tail_trace::includes(frame) || !snapshot_census_enabled()) return nullptr;
        static thread_local SnapshotCensus census;
        if (census.frame!=frame) { census.finish(); census.frame=frame; }
        return &census;
    }
    void add(const live::LOp &copy,const live::LOp &draw,const Run &run,const unsigned *s,
             bool flat,unsigned planes,unsigned compare) {
        const auto w=copy.rect[2],h=copy.rect[3];
        const auto bytes=std::uint64_t(w)*h*4;
        const auto color_bytes=planes&1u ? bytes : 0u, z_bytes=planes&2u ? bytes : 0u;
        rgb+=color_bytes; depth+=z_bytes;
        const unsigned source=(draw.src ? (draw.src_frozen ? 2u : 1u) : 0u) |
            (unsigned(run.look.scene_rgba8)<<2);
        const unsigned state=run.look.mask | (unsigned(run.look.zwrite)<<4) | (unsigned(run.look.two_pass)<<5) |
            (unsigned(run.look.sloped_depth)<<6) | (unsigned(run.look.native_compose)<<7) |
            (run.snapshot_afail<<8) | (compare<<10) | (unsigned(draw.g->depth_owner->exact_float_view)<<12) |
            (unsigned(draw.g->depth_owner->z16_range)<<13);
        const Key key{draw.surface_layout.color_resource,draw.surface_layout.depth_resource,
            draw.surface_layout.logical_w,draw.surface_layout.logical_h,s[3],s[6],s[23],s[4],s[0],s[7],s[8]&255u,s[9]&255u,
            s[14],s[15],s[41],source,state,flat,copy.snapshot_probe&3u,unsigned(copy.snapshot_probe>>2),s[51],
            unsigned(std::bit_width(w)),unsigned(std::bit_width(h)),planes};
        auto at=rows.lower_bound(key);
        if (at==rows.end() || at->first!=key) {
            if (rows.size()>=max_rows) { ++dropped; return; }
            // The observer may be refused under pressure without refusing a draw.
            try { at=rows.emplace_hint(at,key,Row{}); } catch (const std::bad_alloc &) { ++dropped; return; }
        }
        auto &row=at->second;
        ++row.count;
        row.z_min=std::min(row.z_min,s[48]); row.z_max=std::max(row.z_max,s[48]);
        row.width=std::max(row.width,w); row.height=std::max(row.height,h);
        row.rgb+=color_bytes; row.depth+=z_bytes;
    }
    void finish() {
        if (rows.empty() && !dropped && !unpaired) return;
        const auto u64=[](auto v) { return static_cast<unsigned long long>(v); };
        for (const auto &[k,r]:rows) std::fprintf(stderr,
            "[at1-snapshot-census] frame=%llu color=%llu depth=%llu size=%ux%u format=%02x/%02x zmask=%08x fbmask=%08x "
            "flags=%08x modes=%08x aref=%u fix=%u texture_format=%02x texture_extent=%x texmode=%x source=%x state=%x flat=%u "
            "shape=%u gate=%03x color_mode=%u zorigin=%08x:%08x spanclass=%ux%u span=%ux%u planes=%u draws=%u rgb_rect_bytes=%llu z_rect_bytes=%llu\n",
            u64(frame),u64(k.color_resource),u64(k.depth_resource),k.width,k.height,k.color_format,k.depth_format,k.zmask,k.fbmask,k.flags,k.modes,k.aref,k.fix,
            k.texture_format,k.texture_extent,k.texture,k.source,k.state,k.flat,k.shape,k.gate,k.color_mode,
            r.z_min,r.z_max,k.span_x,k.span_y,r.width,r.height,
            k.planes,r.count,u64(r.rgb),u64(r.depth));
        std::fprintf(stderr,"[at1-snapshot-census-summary] frame=%llu rows=%zu dropped=%llu unpaired=%llu "
            "rgb_rect_bytes=%llu z_rect_bytes=%llu\n",u64(frame),rows.size(),u64(dropped),u64(unpaired),u64(rgb),u64(depth));
        rows.clear(); dropped=unpaired=rgb=depth=0;
    }
};

// Scene counters all span the enclosing encode. Attribute actual CPU work
// separately without writing from the active draw loop. Each event's span
// is its longest call, and b is the sum of all calls in this encode.
class SceneEncodeTime {
    using Clock=tail_trace::Clock;
public:
    enum Phase { texture_proof, texture_cache, texture_import, material_bind, raster,
                 memory_import, snapshot, publish, phase_count };
private:
    struct Measure {
        Clock::duration total{}, longest{};
        Clock::time_point begin{}, end{};
        unsigned calls{};
    };
    std::array<Measure,phase_count> phases_{};
public:
    static Clock::time_point now(const SceneEncodeTime *owner) { return owner ? Clock::now() : Clock::time_point{}; }
    void add(Phase phase,Clock::time_point begin,Clock::time_point end) {
        auto &m=phases_[phase];
        const auto elapsed=end-begin;
        ++m.calls;
        m.total+=elapsed;
        if (m.calls==1 || elapsed>m.longest) {
            m.longest=elapsed;
            m.begin=begin;
            m.end=end;
        }
    }
    class Scope {
        SceneEncodeTime *const owner_;
        const Phase phase_;
        const Clock::time_point begin_;
    public:
        Scope(SceneEncodeTime *owner,Phase phase) : owner_(owner),phase_(phase),begin_(now(owner)) {}
        ~Scope() {
            if (owner_) owner_->add(phase_,begin_,Clock::now());
        }
        Scope(const Scope &)=delete;
    };
    void report(std::uint64_t frame) const {
        constexpr const char *names[]{"scene-host-texture-proof","scene-host-texture-cache","scene-host-texture-import",
            "scene-host-material-bind","scene-host-raster","scene-host-memory-import","scene-host-snapshot","scene-host-publish"};
        static_assert(std::size(names)==phase_count);
        for (unsigned i=0;i<phase_count;++i) {
            const auto &m=phases_[i];
            if (m.calls) tail_trace::event(names[i],frame,m.calls,
                std::chrono::duration_cast<std::chrono::nanoseconds>(m.total).count(),m.begin,m.end);
        }
    }
};
} // namespace

At1HalComputePass scene_encode(At1HalEncoder enc, std::uint32_t upto, At1HalComputePass pass,
                                       At1HalBindGroup scene_data) {
    using namespace live;
    At1HalComputePass cp = pass;
    SceneRenderPass world_pass;
    bool world_ok=true;
    const auto close_world=[&] { world_ok=world_pass.close() && world_ok; };
    const auto check_world=[&] {
        if (!world_ok) throw std::runtime_error("Resident world snapshot frontier failed");
    };
    const auto open = [&] {
        if (!cp) cp = memlog::begin_compute(enc, nullptr);
    };
    const auto close = [&] {
        if (cp) {
            at1HalComputePassEnd(cp);
            at1HalComputePassRelease(cp);
            cp = nullptr;
        }
    };
    if (scene_before(upto)) scene_portrait_close(false); // direct encode cannot admit an unprepared edit
    if (scene_before(upto)) scene_commit_party(false);
    // The native-density snapshot and its decoded alias/mip continuation
    // belong to one source version. Destination refreshes cannot replace it.
    std::unordered_map<std::uint64_t,std::unordered_map<std::uint32_t,std::shared_ptr<DecodedTexture>>> frozen_sources;
    draw_trace::watch(enc);
    const auto trace_frame = tail_trace::source_frame;
    const bool trace_copies = tail_trace::includes(trace_frame);
    std::optional<SceneEncodeTime> timings;
    auto *const scene_time=trace_copies ? &timings.emplace() : nullptr;
    auto *snapshot_census=trace_copies ? SnapshotCensus::for_frame(trace_frame) : nullptr;
    const auto trace_start = trace_copies ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    std::uint64_t copy_count[6]{}, copy_bytes[6]{};
    constexpr const char *fork_event_names[]{"scene-fork-target-rebind","scene-fork-world-color","scene-fork-world-motion-depth",
        "scene-fork-raster-color","scene-fork-raster-auxiliary","scene-fork-raster-motion-depth","scene-fork-canvas",
        "scene-fork-rgb24","scene-fork-authored","scene-fork-dead-color","scene-fork-ct24-elided"};
    constexpr auto dead_color_event=static_cast<unsigned>(SceneForkReason::count);
    constexpr auto ct24_elided_event=dead_color_event+1;
    static_assert(std::size(fork_event_names)==ct24_elided_event+1);
    std::array<std::uint64_t,std::size(fork_event_names)> fork_calls{},fork_bytes{};
    constexpr const char *fork_barrier_names[]{"scene-fork-before-encode-end","scene-fork-before-encode-boundary",
        "scene-fork-before-reader","scene-fork-before-snapshot","scene-fork-before-raster-rgb24",
        "scene-fork-before-raster","scene-fork-before-world","scene-fork-before-other"};
    static_assert(std::size(fork_barrier_names)==static_cast<unsigned>(SceneForkBarrier::count));
    std::array<std::uint64_t,std::size(fork_barrier_names)> fork_barriers{},fork_barrier_bytes{};
    constexpr const char *depth_event_names[]{"scene-authored-depth-deferred"};
    std::array<std::uint64_t,std::size(depth_event_names)> depth_calls{},depth_pixels{};
    std::uint64_t binding_creates=0, binding_hits=0, render_passes=0, batched_ops=0, draw_calls=0, joined_runs=0;
    std::uint64_t backdrop_copies=0, backdrop_bytes=0;
    std::uint64_t depth_only_copies=0, skipped_color_bytes=0;
    std::uint64_t snapshot_groups=0, snapshot_shapes=0;
    std::uint64_t field_groups=0,field_shapes=0,field_elided_bytes=0;
    std::uint64_t field_direct_groups=0,field_direct_bytes=0;
    SceneBindings bindings;
    // The proven writer is the next color operation within this encode.
    // Hold its group until then, even if an intervening operation aborts.
    std::unique_ptr<std::remove_pointer_t<At1HalBindGroup>,decltype(&memlog::del_group)>
        fork_alpha_group(nullptr,&memlog::del_group);
    auto &source_bindings=source_scene_bindings();
    source_bindings.begin_source(LV.render_gen);
    FieldBatch field;
    const auto decode_source=[&](const std::uint32_t *setup) -> std::shared_ptr<DecodedTexture> {
        const auto address=reinterpret_cast<std::uintptr_t>(setup);
        const auto begin=reinterpret_cast<std::uintptr_t>(LV.setups.data());
        if(address>=begin && address<begin+LV.setups.size()*4) {
            const auto index=(address-begin)/(kHwSetup*4);
            if(index<LV.material_sources.size())
                if(const auto *image=std::get_if<native_image::TextureLease>(&LV.material_sources[index]))
                    return native_texture_decoder.acquire(**image);
        }
        throw std::runtime_error("Textured native draw has no owned image or surface");
    };
    const auto texture_setup=[](const Run &run) {
        if (run.first_vertex>=LV.vertices.size())
            throw std::runtime_error("Native draw has no resource source");
        const auto si=LV.vertices[run.first_vertex].si&0x3fffffffu;
        if (std::size_t(si)*kHwSetup+kHwSetup>LV.setups.size())
            throw std::runtime_error("Native material descriptor is out of range");
        return std::pair{si,LV.setups.data()+std::size_t(si)*kHwSetup};
    };
    const auto same_planes=[](const auto &x,const auto &y) {
        return x.key()==y.key() && x.color_format==y.color_format && x.depth_format==y.depth_format && x.logical_w==y.logical_w && x.logical_h==y.logical_h &&
            x.width==y.width && x.height==y.height && x.scale==y.scale && x.x_projection==y.x_projection &&
            x.color==y.color && x.depth==y.depth;
    };
    constexpr unsigned max_group_ops=32;
    std::size_t snapshot_group_end=0;
    enum class ZCompare { snapshot, attachment, attachment_fused, live_integer };
    const auto comparison_look=[](Look look,ZCompare compare) {
        look.live_exact_depth=compare==ZCompare::live_integer;
        look.hardware_z=compare==ZCompare::attachment || compare==ZCompare::attachment_fused;
        return look;
    };
    const LOp *compare_group=nullptr;
    std::array<ZCompare,max_group_ops> z_compare{};
    // Only entries in the selected live comparison group are read.
    std::array<RasterPipelines,max_group_ops> live_depth_pipelines{};
    std::uint32_t source_frontier=~0u;
    while (LV.cursor < LV.ops.size() && LV.ops[LV.cursor].after <= upto) {
        const LOp &op = LV.ops[LV.cursor++];
        if (op.after!=source_frontier) {
            // Frozen decodes belong to the original primitive batch even
            // when neighboring scene markers share a command encoder.
            frozen_sources.clear();
            source_frontier=op.after;
        }
        if (op.kind!=LOp::World && op.kind!=LOp::Authored && op.kind!=LOp::WorldUv && op.kind!=LOp::Absorbed) {
            close_world(); check_world();
        }
        if (LV.motion_capture && op.g) switch (op.kind) {
        case LOp::SceneFork:
            // Color COW transfers the recipe only if its physical depth
            // owner is unchanged. Equal revision numbers alone prove nothing.
            if (op.g->depth_owner!=op.src->depth_owner) break;
            op.g->motion=std::move(op.src->motion);
            op.g->motion_clean_color=op.src->motion_clean_color;
            op.g->motion_alpha_from_mover=op.src->motion_alpha_from_mover;
            op.g->motion_refusal=op.src->motion_refusal;
            op.g->motion_reseeded=std::exchange(op.src->motion_reseeded,0u);
            op.g->motion_no_history=std::exchange(op.src->motion_no_history,0u);
            op.g->motion_prefix_audit=std::exchange(op.src->motion_prefix_audit,{});
            op.src->motion.reset();
            break;
        default: break;
        }
        bool authored_depth=op.surface_layout.depth;
        switch (op.kind) {
        case LOp::Absorbed: break;
        case LOp::WorldUv:
            resolve_world_uv_value(enc,op.world_uv,[&] { close(); world_pass.interrupt_for_uv_compute(); },
                world_pass.uv_dependencies());
            break;
        case LOp::Authored: {
            close();
            const auto &work=LV.authored[op.param];
            const auto record=work.record;
            using Recording=::at1::wgpu_scene::EffectRenderer::Recording;
            static_assert(kSceneAuthoredLimit<=::at1::wgpu_scene::EffectRenderer::max_recordings);
            std::array<const void *,kSceneAuthoredLimit> callbacks;
            std::array<const Recording *,kSceneAuthoredLimit> recordings;
            bool shares_scene_pass=bool(work.resident);
            const auto collect=[&](const SceneWork::AuthoredWork &entry,std::size_t i) {
                if (record) callbacks[i]=entry.owned.get();
                else {
                    recordings[i]=entry.resident.get();
                    shares_scene_pass &= entry.resident->shares_scene_pass();
                }
            };
            collect(work,0);
            std::size_t count=1;
            while (count<kSceneAuthoredLimit && LV.cursor<LV.ops.size()) {
                const auto &next=LV.ops[LV.cursor];
                if (next.kind!=LOp::Authored || next.after!=op.after || next.g!=op.g) break;
                if(LV.motion_capture && next.motion_marked && !op.motion_marked)break;
                const auto &next_work=LV.authored[next.param];
                if (next_work.record!=record) break;
                authored_depth|=next.surface_layout.depth;
                collect(next_work,count++);
                ++LV.cursor;
            }
            auto &owner=*op.g->depth_owner;
            const SceneAuthoredDepth depth(owner,op.g->depth_view,unsigned(op.g->w),unsigned(op.g->h),authored_depth);
            const bool share=shares_scene_pass && (depth.exact_attachment() ||
                (depth.write==SceneAuthoredDepth::Write::none &&
                 world_pass.has_pass(enc,op.g->color_view,owner.integer_view,op.g->depth_view)));
            if (!share) close_world();
            if (LV.motion_capture && op.motion_marked) motion_prefix_before_draw(enc,op,true,close_world);
            check_world();
            depth.before(enc);
            const auto shared=share ? world_pass.open_effects(enc,op.g->color_view,owner.integer_view,op.g->depth_view,authored_depth) : nullptr;
            if (share && !shared) throw std::runtime_error("Cannot open shared native scene pass");
            const auto exact=share ? owner.integer_view : depth.exact_attachment();
            if (record) record(enc,std::span(callbacks).first(count));
            else if (!scene_motion_renderer().record_batch(enc,std::span(recordings).first(count),exact,shared))
                throw std::runtime_error("Resident authored draw failed");
            depth.after(enc);
            if (trace_copies && depth.write==SceneAuthoredDepth::Write::deferred) {
                ++depth_calls[0];
                depth_pixels[0]+=std::uint64_t(depth.width)*depth.height;
            }
            if (LV.motion_capture) for (auto i=LV.cursor-count;i<LV.cursor;++i) {
                const auto &active=LV.ops[i];
                record_motion_authored(active,LV.authored[active.param]);
            }
            break;
        }
        case LOp::SourceCopy:
        case LOp::Copy: {  // source and destination reads own independent ordered snapshots
            if (!op.rect[2] || !op.rect[3]) break;
            close();
            if (LV.motion_capture && op.kind==LOp::SourceCopy && op.g->motion && op.g->motion->native) try {
                auto &t=*op.g->motion->native;
                if (t.actions.size()>=2048) op.g->motion.reset();
                else {
                    t.actions.emplace_back(OrderedSceneFrame::Copy::source);
                    t.has_source_copy=true;
                }
            } catch (const std::bad_alloc &) { op.g->motion.reset(); }
            namespace batch = scene_snapshot_batch;
            const auto rect=[](const LOp &copy) {
                return batch::Rect{copy.rect[0],copy.rect[1],copy.rect[2],copy.rect[3]};
            };
            const auto emit_copy=[&](batch::Rect r, unsigned plane) {
                const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::snapshot);
                if (plane==2) op.g->depth_owner->ensure_integer(enc,unsigned(op.g->w),unsigned(op.g->h));
                auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT, to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
                from.texture=plane==2 ? op.g->depth_owner->integer : op.g->color;
                if (plane==1) {
                    const auto *shadow=scene_shadow(*op.g);
                    if (!shadow) throw std::runtime_error("Native destination snapshot unavailable");
                    to.texture=shadow->texture;
                } else to.texture=plane==2 ? op.g->depth_owner->snapshot : op.g->source_snapshot;
                to.origin=from.origin={r.x,r.y,0};
                const At1HalExtent3D size{r.w,r.h,1};
                at1HalEncoderCopyTextureToTexture(enc, &from, &to, &size);
                if (trace_copies) { ++copy_count[plane]; copy_bytes[plane]+=r.area()*4; }
            };
            // Only adjacent (Copy, Draw) pairs at the same native command
            // frontier. Destination taps use frag coord. A later snapshot
            // may precede earlier draws if they cannot change its sampled
            // pixels on that plane. Draw order stays the same.
            const auto begin=LV.cursor-1;
            unsigned count=1;
            field.reset();
            const auto &g=*op.g;
            const auto shape=[&](std::size_t at,bool composed_only=true) -> const Run* {
                const auto &copy=LV.ops[at], &draw=LV.ops[at+1];
                if (copy.kind!=LOp::Copy || (composed_only && !copy.snapshot_shape) || copy.g!=op.g || copy.after!=op.after ||
                    draw.kind!=LOp::Draw || draw.g!=op.g || draw.after!=op.after || draw.run_count!=1 ||
                    !draw.destination_snapshot || draw.clear || draw.clear_color || draw.clear_depth || draw.storage_depth ||
                    draw.motion_seed || draw.motion_reset_color || draw.motion_reset_z || draw.src || draw.sampled_color ||
                    !same_planes(draw.surface_layout,op.surface_layout)) return nullptr;
                if (LV.motion_capture && at!=begin && draw.motion_marked && !LV.ops[begin+1].motion_marked &&
                    (!g.motion || !g.motion->native || g.motion->depth_revision!=g.depth_owner->motion_revision)) return nullptr;
                const auto &run=LV.runs[draw.run_first];
                const bool one_shape=run.shapes==1 && (run.vertices==3 || (composed_only && run.vertices==6));
                return run.look.native_compose && !run.look.gs_source_over && one_shape ? &run : nullptr;
            };
            // A read-only integer depth owner can serve multiple ordered
            // draws directly, including overlapping attachment blends.
            // With no destination texture taps, overlap cannot require a
            // copy or a render-pass break.
            const auto reads_live_depth=[&](std::size_t at) {
                const auto *run=shape(at);
                const auto &copy=LV.ops[at];
                return run && !run->look.zwrite && !split_draws(run->look) &&
                    copy.copy_exact_depth && !copy.copy_color;
            };
            if (op.kind==LOp::Copy && LV.ops.size()-begin>=4 &&
                op.surface_layout.valid() && !force_snapshot_z() && reads_live_depth(begin)) {
                for (auto at=begin+2; count<max_group_ops && at+1<LV.ops.size() && reads_live_depth(at); at+=2)
                    ++count;
            }
            const bool shared_live_depth=count>1;
            if (!shared_live_depth && op.kind==LOp::Copy && LV.ops.size()-begin>=4) {
                const auto footprint=[&](const LOp &copy,const Run &run) {
                    batch::Footprint f{rect(copy),{},run.vertices==3 && g.w<=16384 && g.h<=16384};
                    if (!f.inside) return f; // Rectangles use their conservative copy rectangle.
                    for (unsigned i=0;i<3;++i) {
                        const auto &v=LV.vertices[run.first_vertex+i];
                        const double x=double(v.x)*g.w/g.logical_w, y=double(v.y)*g.h/g.logical_h;
                        f.xy[i]={x,y};
                        f.inside &= x>batch::raster_pad && x<g.w-batch::raster_pad &&
                            y>batch::raster_pad && y<g.h-batch::raster_pad &&
                            (run.look.sloped_depth || (v.z>=0.0f && v.z<=1.0f));
                    }
                    return f;
                };
                if (const auto *first=shape(begin); first && op.surface_layout.valid()) {
                    struct Writer {
                        batch::Footprint footprint;
                        unsigned planes;
                    };
                    const auto writer=[&](const LOp &copy,const Run &run) {
                        const auto &look=run.look;
                        return Writer{footprint(copy,run),
                            ((look.mask || look.alpha_two) ? batch::color : 0u) |
                            (look.zwrite ? batch::depth : 0u)};
                    };
                    std::array<Writer,max_group_ops> writers{};
                    writers[0]=writer(op,*first);
                    for (auto at=begin+2; count<max_group_ops && at+1<LV.ops.size(); at+=2) {
                        const auto *run=shape(at);
                        if (!run) break;
                        const auto &copy=LV.ops[at];
                        const auto next=writer(copy,*run);
                        const unsigned reads=(copy.copy_color ? batch::color : 0u) |
                            (copy.copy_exact_depth ? batch::depth : 0u);
                        if (!std::all_of(writers.begin(),writers.begin()+count,[&](const auto &prior) {
                            return !(prior.planes & reads) || batch::disjoint(prior.footprint,next.footprint);
                        })) break;
                        (void)texture_setup(*run);
                        writers[count++]=next;
                    }
                }
                // Dependent triangles still need the old frontiers. Capture
                // their source fragments first, then resolve them in order.
                if (count<field_batch_max-1 && op.surface_layout.valid() && field_capture_enabled()) {
                    FieldMetadata meta{};
                    batch::Rect bounds{};
                    unsigned members=0,admitted=0;
                    std::uint64_t pixels=0,admitted_pixels=0;
                    batch::Rect admitted_bounds{};
                    for (auto at=begin; members<field_batch_max && at+1<LV.ops.size();at+=2) {
                        const auto *run=shape(at,false);
                        if (!run) break;
                        const auto &copy=LV.ops[at];
                        const auto *s=texture_setup(*run).second;
                        if (!copy.copy_color || !copy.copy_exact_depth || !field_capture_material(*run,s)) break;
                        const auto r=rect(copy);
                        if (!r.area() || r.area()>field_sample_bytes/8-pixels) break;
                        auto *words=meta.data()+8+8*members;
                        words[0]=r.x; words[1]=r.y; words[2]=r.w; words[3]=r.h;
                        words[4]=static_cast<std::uint32_t>(pixels);
                        ++members;
                        pixels+=r.area(); bounds=batch::unite(bounds,r);
                        // Bound resolve scan work and never inflate traffic.
                        if (members>=std::max(4u,count+2u) && bounds.area()<=pixels && bounds.area()*members<=pixels*8u) {
                            admitted=members; admitted_pixels=pixels; admitted_bounds=bounds;
                        }
                    }
                    if (admitted && field_pipelines_ok()) try {
                        meta[0]=admitted;
                        meta[4]=admitted_bounds.x; meta[5]=admitted_bounds.y;
                        meta[6]=admitted_bounds.w; meta[7]=admitted_bounds.h;
                        g.depth_owner->ensure_integer(enc,unsigned(g.w),unsigned(g.h));
                        const bool direct=field.bind_live(g.color_view,g.depth_owner->integer_view);
                        auto group=source_field_metadata_groups().bind(meta);
                        if (group) {
                            field.metadata=group; field.first=&LV.ops[begin+1];
                            field.bounds=admitted_bounds; field.sample_count=admitted_pixels;
                            field.direct=direct;
                            count=admitted;
                        }
                    } catch (const std::bad_alloc &) {} catch (const std::runtime_error &) {}
                }
            }
            compare_group=nullptr;
            z_compare.fill(ZCompare::snapshot);
            // Prepare the pipeline before omitting the Z copy. The draw must
            // use this same pipeline with the one-color attachment layout.
            const auto prepare_live_depth=[&](unsigned index,const Run &run) {
                const auto look=comparison_look(run.look,ZCompare::live_integer);
                const auto pipelines=prepare_raster_pipelines(look);
                if (!pipelines.complete(look)) throw std::runtime_error("Native live integer depth pipeline unavailable (frame="+
                    std::to_string(tail_trace::source_frame)+", command="+std::to_string(op.after)+
                    ", color="+std::to_string(op.surface_layout.color_resource)+")");
                live_depth_pipelines[index]=pipelines;
                z_compare[index]=ZCompare::live_integer;
            };
            if (shared_live_depth) {
                const Run *previous=nullptr;
                for (unsigned i=0;i<count;++i) {
                    const auto &run=LV.runs[LV.ops[begin+2*i+1].run_first];
                    if (previous && previous->look==run.look) {
                        live_depth_pipelines[i]=live_depth_pipelines[i-1];
                        z_compare[i]=ZCompare::live_integer;
                    } else {
                        prepare_live_depth(i,run);
                    }
                    previous=&run;
                }
                g.depth_owner->ensure_integer(enc,unsigned(g.w),unsigned(g.h));
                compare_group=&LV.ops[begin+1];
            } else if (!field.metadata && op.kind==LOp::Copy && op.copy_exact_depth && op.g->depth_owner->exact_float_view &&
                !force_snapshot_z()) {
                bool z16_range=op.g->depth_owner->z16_range;
                for (unsigned i=0;i<count && begin+2*i+1<LV.ops.size();++i) {
                    const auto &copy=LV.ops[begin+2*i], &draw=LV.ops[begin+2*i+1];
                    if (draw.kind!=LOp::Draw || draw.g!=op.g || draw.after!=op.after ||
                        !draw.destination_snapshot || draw.clear || draw.clear_color || draw.clear_depth || draw.storage_depth ||
                        draw.run_count!=1) break;
                    const auto &run=LV.runs[draw.run_first];
                    if (copy.copy_exact_depth && run.shapes==1 &&
                        (run.flat_z_compare_mask==~0u || (run.flat_z_compare_mask==0xffffu && z16_range))) {
                        // f32(min(Z,0xffffff))/2^24 is exact and strictly
                        // increasing below its ceiling. Every saturated old
                        // value is still greater than this flat candidate.
                        auto candidate=comparison_look(run.look,ZCompare::attachment);
                        if (run.snapshot_afail==2 && !force_split_afail()) {
                            candidate.fused_afail=true;
                            candidate.two_pass=false;
                            if (pipeline_for(candidate,false,false)) z_compare[i]=ZCompare::attachment_fused;
                            candidate.fused_afail=false;
                            candidate.two_pass=true;
                        }
                        if (z_compare[i]==ZCompare::snapshot && pipeline_for(candidate,false,false) &&
                            (!candidate.two_pass || pipeline_for(candidate,true,false)))
                            z_compare[i]=ZCompare::attachment;
                        if (z_compare[i]!=ZCompare::snapshot) compare_group=&LV.ops[begin+1];
                    }
                    // A preceding grouped member may revoke the proof. Do
                    // not elide later copies in that group in that case.
                    if (run.look.zwrite && !run.look.sloped_depth) break;
                    if (z16_range && (run.look.zwrite || run.look.two_pass) &&
                        screen_depth_upper_bound(texture_setup(run).second)>0xffffu) z16_range=false;
                }
            }
            if (count==1 && !field.metadata && op.kind==LOp::Copy && op.copy_exact_depth &&
                z_compare[0]==ZCompare::snapshot && !force_snapshot_z() && begin+1<LV.ops.size()) {
                const auto &draw=LV.ops[begin+1];
                if (draw.kind==LOp::Draw && draw.g==op.g && draw.after==op.after && draw.run_count==1 &&
                    draw.destination_snapshot && !draw.clear && !draw.clear_color && !draw.clear_depth && !draw.storage_depth) {
                    const auto &run=LV.runs[draw.run_first];
                    auto &owner=*draw.g->depth_owner;
                    // The RGB snapshot remains ordered independently of the read-only Z comparison.
                    const bool read_only=!run.look.zwrite && !split_draws(run.look);
                    // GEQUAL with a zero candidate accepts only raw zero if
                    // the owner certifies the compared range. An identical
                    // integer write may still have to reset fractional D32.
                    if (run.shapes==1 && (read_only ||
                        (!op.copy_color && run.flat_zero_depth && owner.raw_fits_mask(texture_setup(run).second[23])))) {
                        prepare_live_depth(0,run);
                        owner.ensure_integer(enc,unsigned(draw.g->w),unsigned(draw.g->h));
                        compare_group=&draw;
                    }
                }
            }
            const auto needed=[&](std::size_t at,unsigned plane) {
                const auto &copy=LV.ops[at];
                return plane==1 ? copy.copy_color : copy.copy_exact_depth && z_compare[(at-begin)/2]==ZCompare::snapshot;
            };
            if (snapshot_census && op.kind==LOp::Copy) for (unsigned i=0;i<count;++i) {
                const auto at=begin+2*i;
                const auto &copy=LV.ops[at];
                const unsigned planes=unsigned(needed(at,1)) | (unsigned(needed(at,2))<<1);
                if (at+1==LV.ops.size()) { ++snapshot_census->unpaired; continue; }
                const auto &draw=LV.ops[at+1];
                if (draw.kind!=LOp::Draw || draw.g!=copy.g || draw.after!=copy.after || draw.run_count!=1) {
                    ++snapshot_census->unpaired; continue;
                }
                const auto &run=LV.runs[draw.run_first];
                const auto *s=texture_setup(run).second;
                const auto vertices=std::span(LV.vertices).subspan(run.first_vertex,run.vertices);
                const bool flat=!vertices.empty() && std::ranges::all_of(vertices,
                    [&](const auto &v) { return v.z==vertices.front().z; });
                snapshot_census->add(copy,draw,run,s,flat,planes,unsigned(z_compare[i]));
            }
            if (field.metadata) {
                snapshot_group_end=begin+2*count;
                if (!field.direct) {
                    emit_copy(field.bounds,1);
                    emit_copy(field.bounds,2);
                }
                at1HalEncoderClearBuffer(enc,g_gpu.field_samples,0,field.sample_count*8);
                if (trace_copies) {
                    ++field_groups; field_shapes+=count;
                    field_elided_bytes+=(field.sample_count-(field.direct ? 0u : field.bounds.area()))*8;
                    if (field.direct) { ++field_direct_groups; field_direct_bytes+=field.bounds.area()*8; }
                }
            } else if (shared_live_depth) {
                snapshot_group_end=begin+2*count;
            } else if (count>1) {
                if (trace_copies) { ++snapshot_groups; snapshot_shapes+=count; }
                snapshot_group_end=begin+2*count;
                for (unsigned plane=1;plane<=2;++plane) {
                    std::array<batch::Rect,max_group_ops> regions;
                    unsigned region_count=0;
                    for (auto at=begin;at<snapshot_group_end;at+=2)
                        if (needed(at,plane)) regions[region_count++]=rect(LV.ops[at]);
                    batch::emit_copy_regions(std::span(regions).first(region_count),[&](batch::Rect box) {
                        emit_copy(box,plane);
                    });
                }
            } else {
                const bool color=op.kind==LOp::SourceCopy || op.copy_color;
                const bool exact=needed(begin,2);
                if (color) emit_copy(rect(op),op.kind==LOp::SourceCopy ? 0u : 1u);
                if (exact) emit_copy(rect(op),2u);
            }
            if (trace_copies) for (unsigned i=0;i<count;++i) {
                const auto &copy=LV.ops[begin+2*i];
                if (copy.kind==LOp::Copy && !copy.copy_color) {
                    ++depth_only_copies;
                    skipped_color_bytes+=rect(copy).area()*4;
                }
            }
            if (op.kind==LOp::SourceCopy) {
                auto &frozen=frozen_sources[op.g->id];
                frozen.clear();
                for(auto at=LV.cursor;at<LV.ops.size() && LV.ops[at].after==op.after;++at) {
                    const auto &next=LV.ops[at];
                    if(next.kind==LOp::SourceCopy && next.g==op.g) break;
                    if(next.kind!=LOp::Draw || next.src!=op.g || !next.src_frozen) continue;
                    for(unsigned ri=0;ri<next.run_count;++ri) {
                        const auto &run=LV.runs[next.run_first+ri];
                        const auto si=LV.vertices.at(run.first_vertex).si&0x3fffffffu;
                        if(std::size_t(si)*kHwSetup+kHwSetup>LV.setups.size())
                            throw std::runtime_error("Frozen native source descriptor is out of range");
                        const auto *setup=LV.setups.data()+std::size_t(si)*kHwSetup;
                        if(!source_needs_decode(setup,run.look.scene_rgba8) || frozen.contains(si)) continue;
                        frozen.emplace(si,decode_source(setup));
                    }
                }
            }
            break;
        }
        case LOp::SceneCanvas: {
            close();
            const auto capture=retain_motion_canvas(op,true);
            open();
            at1HalComputePassSetPipeline(cp, capture ? g_gpu.canvas_capture : g_gpu.scene_canvas);
            at1HalComputePassSetBindGroup(cp, 0, scene_data, 1, &op.param);
            at1HalComputePassSetBindGroup(cp, 1, op.canvas_group, 0, nullptr);
            if (capture) at1HalComputePassSetBindGroup(cp, 2, capture, 0, nullptr);
            at1HalComputePassDispatchWorkgroups(cp, (op.rect[2] + 7) / 8, (op.rect[3] + 7) / 8, 1);
            close();
            auto from = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            auto to = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.canvas_scratch;
            to.texture = op.g->color;
            to.origin = {op.rect[0], op.rect[1], 0};
            const At1HalExtent3D size = {op.rect[2], op.rect[3], 1};
            at1HalEncoderCopyTextureToTexture(enc, &from, &to, &size);
            break;
        }
        case LOp::SurfaceResize: {
            close();
            surface_resampler.draw(LV.ctx.device,LV.ctx.queue,enc,
                {op.src->color_view,op.src->depth_owner->integer_view,op.src->depth_view},
                {std::uint32_t(op.src->w),std::uint32_t(op.src->h),op.src->x_scale},
                {op.g->color_view,op.g->depth_owner->integer_view,op.g->depth_view},
                {std::uint32_t(op.g->w),std::uint32_t(op.g->h),op.g->x_scale});
            op.g->depth_owner->integer_pending_=op.src->depth_owner->integer_pending();
            op.g->depth_owner->integer_derivable_=op.src->depth_owner->integer_derivable_;
            op.g->depth_owner->exact_float_view=op.src->depth_owner->exact_float_view;
            op.g->depth_owner->z16_range=op.src->depth_owner->z16_range;
            op.g->depth_owner->z24_range=op.src->depth_owner->z24_range;
            break;
        }
        case LOp::SurfaceRgb24: {
            close();
            const SurfaceResampler::Chart target{std::uint32_t(op.g->w),std::uint32_t(op.g->h),op.g->x_scale};
            if(const auto &raster=op.rgb24_raster) {
                if(raster->color==op.g->color)throw std::logic_error("Captured color aliases the menu target");
                surface_resampler.copy_rgb(LV.ctx.device,LV.ctx.queue,enc,raster->view,
                    raster->x_scale,op.g->color_view,target);
            } else {
                surface_resampler.rgb24(LV.ctx.device,enc,op.g->color_view,target,
                    op.rgb24->width,op.rgb24->height,std::span(op.rgb24->blocks.data(),op.rgb24->blocks.size()),
                    op.rgb24_surround);
            }
            break;
        }
        case LOp::SurfaceRestore: {
            close();
            const auto &value=*op.surface;
            surface_resampler.restore(LV.ctx.device,LV.ctx.queue,enc,
                {op.g->color_view,op.g->depth_owner->integer_view,op.g->depth_view},
                value.width,value.height,value.color,value.integer,value.depth);
            auto &z=*op.g->depth_owner;
            z.exact_float_view=value.exact_float!=0;
            z.integer_pending_=z.integer_derivable_=false;
            const auto upper_bound=std::ranges::max(value.integer);
            z.z16_range=upper_bound<=0xffffu;
            z.z24_range=upper_bound<=0xffffffu;
            break;
        }
        case LOp::SceneFork: {
            close();
            auto [initialize,barrier,inherit_alpha]=fork_replacement(std::span(LV.ops).subspan(LV.cursor),upto,*op.g);
            if (inherit_alpha) {
                const auto look=fork_alpha_look();
                if (op.src->color!=op.g->color && pipeline_for(look,false,false)) {
                    const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::material_bind);
                    fork_alpha_group.reset(create_fork_alpha_group(op.g->raster_view_offset,op.src->color_view));
                }
                if (fork_alpha_group) initialize->reads_fork_alpha=true;
                else initialize=nullptr;
            }
            const auto pixels=std::uint64_t(op.g->w)*op.g->h;
            if (trace_copies) {
                const auto reason=initialize ? (inherit_alpha ? ct24_elided_event : dead_color_event) :
                    static_cast<unsigned>(op.fork_reason);
                ++fork_calls[reason];fork_bytes[reason]+=pixels*4;
                if (!initialize) {
                    const auto stop=static_cast<unsigned>(scene_fork_barrier(barrier,upto,*op.g));
                    ++fork_barriers[stop];fork_barrier_bytes[stop]+=pixels*4;
                }
            }
            if (initialize) {
                initialize->initialize_replaced_color=true;
                break;
            }
            auto from = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            auto to = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.src->color;
            to.texture = op.g->color;
            const At1HalExtent3D size = {static_cast<std::uint32_t>(op.g->w),static_cast<std::uint32_t>(op.g->h),1};
            at1HalEncoderCopyTextureToTexture(enc,&from,&to,&size);
            if (trace_copies) {
                ++copy_count[5];
                copy_bytes[5] += pixels*4;
            }
            break;
        }
        case LOp::SceneSeal: {
            close();
            if (LV.motion_capture) seal_motion(enc,op);
            break;
        }
        case LOp::World: {
            close();
            auto &g=*op.g;
            auto &node=*op.world;
            auto &material=*node.material;
            if(material.native_image && !material.replacement) {
                if (!material.texture) {
                    material.texture=native_texture_decoder.acquire(*material.native_image);
                    if (material.atlas_taps) {
                        const auto [left,top,right,bottom]=*material.atlas_taps;
                        material.atlas_alpha=material.texture->atlas_opacity.range(left,top,right,bottom);
                    }
                    if(material.qmap_chart) {
                        if(const auto support=material.texture->atlas_opacity.support(*material.qmap_chart)) {
                            const auto &geometry=*material.qmap_geometry;
                            material.qmap_support=qmap_alpha_support::local_bounds(geometry,
                                qmap_alpha_support::source_uv(geometry),*support);
                        }
                    }
                }
                node.texture=material.texture;
            } else if (!material.replacement && source_needs_decode(material.setup.data(),false)) {
                throw std::runtime_error("World material has no owned image");
            }
            if (LV.motion_capture) {
                motion_prefix_before_draw(enc,op,true,close_world);
                check_world();
            }
            auto &z=*g.depth_owner;
            const auto mask=material.setup[23];
            const bool attachment_compare=z.world_attachment_compare(mask);
            if (!record_world_instance(enc,world_pass,bindings,node,node.source,g,g.color,g.color_view,g.depth_view,attachment_compare))
                throw std::runtime_error("Resident world draw failed");
            if (LV.motion_capture && motion_write(op,op.surface_layout.depth)) {
                motion_mark_written(op);
                if (g.motion && g.motion->native) {
                    auto &frame=*g.motion->native;
                    frame.actions.emplace_back(std::shared_ptr<const WorldInstance>(op.world));
                    frame.world_nodes[{node.source.object.lifetime,node.source.object.instance}]=op.world;
                    g.motion->parts.clear();
                }
            }
            break;
        }
        case LOp::Draw: {
            close();
            Gen &g = *op.g;
            // Plan a bounded group of adjacent draws before beginning the
            // render pass. Copies, restores, clears and resource boundaries
            // stop the group. A following reader observes each earlier write
            // to its explicit color or depth resource.
            std::array<const LOp*,max_group_ops> ordered{&op};
            unsigned op_count=1,run_count=op.run_count;
            const auto ordinary=[](const LOp &o) {
                return !o.src && !o.destination_snapshot;
            };
            if (LV.cursor<snapshot_group_end) {
                // The Copy case already hoisted these proven snapshots.
                for (;LV.cursor<snapshot_group_end;LV.cursor+=2)
                    ordered[op_count++]=&LV.ops[LV.cursor+1];
                run_count=op_count; // one run per admitted pair
            } else if (!op.motion_seed && !op.motion_reset_color && !op.motion_reset_z && ordinary(op) &&
                       op.surface_layout.valid()) {
                // Compute target pages lazily; untextured/replacement runs do
                // not need a page walk at all.
                while (op_count<ordered.size() && LV.cursor<LV.ops.size()) {
                    const auto &next=LV.ops[LV.cursor];
                    if (next.kind!=LOp::Draw || next.after!=op.after || next.g!=op.g ||
                        next.clear || next.clear_color || next.clear_depth || next.initialize_replaced_color ||
                        next.motion_seed || next.motion_reset_color || next.motion_reset_z ||
                        !ordinary(next) || next.storage_depth!=op.storage_depth ||
                        !same_planes(next.surface_layout,op.surface_layout) || run_count>=max_group_ops || next.run_count>max_group_ops-run_count)
                        break;
                    if (LV.motion_capture && next.motion_marked && !op.motion_marked &&
                        (!g.motion || !g.motion->native || g.motion->depth_revision!=g.depth_owner->motion_revision)) break;
                    bool independent=true;
                    for (unsigned n=0;n<next.run_count && independent;++n) {
                        const auto &r=LV.runs[next.run_first+n];
                        if (r.look.gs_source_over) { independent=false; break; }
                        (void)texture_setup(r);
                    }
                    if (!independent) break;
                    ordered[op_count++]=&next;
                    run_count+=next.run_count;
                    ++LV.cursor;
                }
            }
            const bool live_exact_depth=compare_group==&op && z_compare[0]==ZCompare::live_integer;
            struct DrawItem {
                const LOp *op{};
                const Run *run{};
                At1HalBindGroup group{};
                ZCompare compare=ZCompare::snapshot;
                unsigned depth_write_bound{};
                bool seed_z_write{},seed_fragment_z{};
                std::shared_ptr<DecodedTexture> motion_texture;
                bool owned{},retained{};
                ~DrawItem() {
                    if (owned) memlog::del_group(group);
                    else if (retained) at1HalBindGroupRelease(group);
                }
            };
            std::array<DrawItem,max_group_ops> inline_items{};
            std::vector<DrawItem> extra_items;
            auto *items=inline_items.data();
            if (run_count>inline_items.size()) {
                extra_items=std::vector<DrawItem>(run_count);
                items=extra_items.data();
            }
            unsigned prepared=0;
            std::optional<SceneBindingKey> previous;
            // Every prepared item already owns or borrows a pin to its WGPU
            // group through this pass. Use those exact descriptors again when
            // the list cycles through more than the inter-pass LRU can hold.
            // The fixed index never extends the group's lifetime.
            static_assert(max_group_ops<UINT8_MAX && std::has_single_bit(max_group_ops));
            std::array<SceneBindingKey,max_group_ops> batch_keys;
            std::array<std::uint8_t,2*max_group_ops> batch_slots{};
            const auto batch_slot=[&](const SceneBindingKey &key) -> std::uint8_t * {
                if (run_count<=1 || run_count>batch_keys.size()) return nullptr;
                const auto addr=[](auto p) {return reinterpret_cast<std::uintptr_t>(p)>>4;};
                auto h=addr(key.image)^std::rotl(addr(key.source),11)^std::rotl(addr(key.destination),21);
                h^=h>>7; h^=h>>15;
                for (;;) {
                    auto &slot=batch_slots[h&(batch_slots.size()-1)];
                    if (!slot || batch_keys[slot-1]==key) return &slot;
                    ++h;
                }
            };
            for (unsigned oi=0;oi<op_count;++oi) {
                const auto &draw=*ordered[oi];
                for (unsigned n=0;n<draw.run_count;++n) {
                    const auto &run=LV.runs[draw.run_first+n];
                    const auto [si,setup]=texture_setup(run);
                    auto &binding=items[prepared++];
                    binding.op=&draw;
                    binding.run=&run;
                    binding.depth_write_bound=screen_depth_upper_bound(setup);
                    if (draw.reads_fork_alpha) {
                        binding.group=fork_alpha_group.release();
                        binding.owned=true;
                        previous.reset();
                        if (trace_copies) ++binding_creates;
                        continue;
                    }
                    if (compare_group==&op) binding.compare=z_compare[oi];
                    std::shared_ptr<DecodedTexture> texture;
                    if (run.look.scene_rgba8) {
                        const auto &replacement=std::get<std::shared_ptr<const ::at1::hd::Image>>(LV.material_sources[si]);
                        texture=native_texture_decoder.acquire_replacement(replacement,source_texture_has_alpha_test(setup));
                    } else if (source_needs_decode(setup,run.look.scene_rgba8)) {
                        if (draw.src && draw.src_frozen) {
                            const auto source=frozen_sources.find(draw.src->id);
                            if (source==frozen_sources.end() || !source->second.contains(si))
                                throw std::runtime_error("Native feedback has no frozen decoded source");
                            texture=source->second.at(si);
                        } else {
                            texture=decode_source(setup);
                        }
                    }
                    const auto source=draw.sampled_color ? draw.sampled_color->view :
                        draw.src ? (draw.src_frozen ? draw.src->source_snapshot_view : draw.src->color_view) : nullptr;
                    const bool destination_read=(run.look.native_compose && !setup[51]) || run.look.gs_source_over;
                    const auto *shadow=destination_read ? scene_shadow(g) : nullptr;
                    if (destination_read && !shadow) throw std::runtime_error("Native destination snapshot unavailable");
                    if (LV.motion_capture) binding.motion_texture=texture;
                    bool hit=false;
                    SceneBindingKey key{LV.sbuf,LV.dummy_buf,LV.sbuf,
                        texture ? texture->view : LV.dummy_view,
                        native_texture_decoder.sampler(texture ? setup : nullptr),source ? source : LV.dummy_view,shadow ? shadow->view : LV.dummy_view,
                        live_exact_depth ? g.depth_owner->integer_view : g.depth_owner->snapshot_view};
                    key.setup_size=LV.raster_setup_bytes;
                    key.view_offset=g.raster_view_offset;
                    const auto create=[&] {
                        const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::material_bind);
                        return create_scene_material_group(key);
                    };
                    auto *slot=previous && *previous==key ? nullptr : batch_slot(key);
                    if (previous && *previous==key && items[prepared-2].group) {
                        // The preceding item chain pins this group until the
                        // whole pass has been recorded, even for large images.
                        binding.group=items[prepared-2].group;
                        hit=true;
                    } else if (slot && *slot) {
                        binding.group=items[*slot-1].group;
                        hit=true;
                    } else if (texture && texture->bytes>(1ull<<20)) {
                        // Oversized textures remain caller-owned.
                        binding.group=create();
                        binding.owned=true;
                    } else {
                        binding.group=(!source && !shadow) ? source_bindings.get(key,texture,create,hit)
                                                            : bindings.get(key,create,hit);
                        // A later material may evict this cache entry before
                        // encoding this draw. Pin the exact bound handles.
                        if (binding.group) {
                            at1HalBindGroupAddRef(binding.group);
                            binding.retained=true;
                        }
                    }
                    if (slot && !*slot && binding.group) {
                        batch_keys[prepared-1]=key;
                        *slot=static_cast<std::uint8_t>(prepared);
                    }
                    previous=key;
                    if (trace_copies) { binding_hits+=hit; binding_creates+=!hit; }
                }
            }
            if (op.motion_marked) motion_prefix_before_draw(enc,op,true);
            if (!(op.clear || op.clear_depth) && g.depth_owner->integer_pending() &&
                std::any_of(items,items+run_count,[](const DrawItem &item) {
                    const auto &look=item.run->look;
                    return look.zwrite || look.two_pass || look.storage_depth;
                }))
                g.depth_owner->ensure_integer(enc,unsigned(g.w),unsigned(g.h));
            At1HalRenderPassColorAttachment colors[2] = {
                AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            colors[0].view = g.color_view;
            colors[1].view = g.depth_owner->integer_view;
            for (auto &attachment:colors) {
                attachment.loadOp = op.clear ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
                attachment.storeOp = At1HalStoreOp_Store;
            }
            if (op.clear_color || op.initialize_replaced_color) colors[0].loadOp=At1HalLoadOp_Clear;
            if (op.clear_depth) colors[1].loadOp=At1HalLoadOp_Clear;
            At1HalRenderPassDepthStencilAttachment depth = AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view = g.depth_view;
            depth.depthLoadOp = op.clear || op.clear_depth ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
            depth.depthClearValue = 0.0f;
            depth.depthStoreOp = At1HalStoreOp_Store;
            At1HalRenderPassDescriptor rd = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
            rd.colorAttachmentCount = live_exact_depth ? 1u : 2u;
            rd.colorAttachments = colors;
            rd.depthStencilAttachment = op.storage_depth ? nullptr : &depth;
            if ((op.clear || op.clear_depth) && !op.storage_depth) g.depth_owner->native_clear();
            if (field.first==&op) {
                const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::raster);
                record_ordered_field(enc,rd,field,LV.vbuf,run_count,
                    [&](unsigned i) {
                        const auto &item=items[i];
                        const auto &run=*item.run;
                        return OrderedFieldDraw{run.scissor,run.vertices,run.first_vertex,item.group};
                    });
                field.reset();
                if (trace_copies) { render_passes+=2; batched_ops+=op_count; draw_calls+=run_count+2; }
            } else {
            const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::raster);
            At1HalRenderPass rp = memlog::begin_render(enc, &rd);
            NativePassCommands commands(rp);
            commands.vertices(0,LV.vbuf);
            if (trace_copies) { ++render_passes; batched_ops+=op_count; }
            if (trace_copies && op.backdrop) {
                const auto saved=1u+unsigned(op.clear_color); // destination snapshot, and optional lease fork
                backdrop_copies+=saved;
                backdrop_bytes+=std::uint64_t(g.w)*g.h*4*saved;
            }
            for (unsigned i=0;i<run_count;++i) {
                auto &item=items[i];
                const auto &r=*item.run;
                const auto group=item.group;
                commands.binding(0,group);
                commands.scissor(r.scissor);
                if (r.look.blend && (r.look.src == kConst || r.look.src == kInvConst || r.look.dst == kConst || r.look.dst == kInvConst))
                    commands.blend(r.look.constant);
                const auto draw = [&](At1HalRenderPipeline p,const Look &look, bool depth_only, bool alpha_only,
                                      std::uint32_t first, std::uint32_t vertices) -> bool {
                    if (p) {
                        commands.pipeline(p);
                        commands.draw(vertices,first);
                        if (trace_copies) ++draw_calls;

                        if (writes_depth(look,depth_only,alpha_only)) {
                            if(LV.motion_capture && !look.storage_depth && item.op->motion_reset_z && item.op->motion_full_solid) {
                                item.seed_z_write=true;
                                item.seed_fragment_z=look.sloped_depth || look.hardware_z;
                            }
                            g.depth_owner->native_write(look.sloped_depth,item.depth_write_bound,!look.storage_depth);
                        }
                        return true;
                    }
                    return false;
                };
                if (item.op->reads_fork_alpha) {
                    const auto look=fork_alpha_look();
                    draw(pipeline_for(look,false,false),look,false,false,r.first_vertex,r.vertices);
                    continue;
                }
                const auto look=comparison_look(r.look,item.compare);
                if (item.compare==ZCompare::attachment_fused ||
                    (!live_exact_depth && !look.hardware_z && r.snapshot_afail && r.shapes==1 && !item.op->clear && !item.op->clear_color && !item.op->clear_depth &&
                     !force_split_afail() && (r.snapshot_afail==2u || (look.sloped_depth && g.depth_owner->exact_float_view)))) {
                    Look fused=look;
                    fused.fused_afail=true;
                    fused.two_pass=false;
                    if (draw(pipeline_for(fused,false,false),fused,false,false,r.first_vertex,r.vertices)) continue;
                }
                const auto *prepared=live_exact_depth ? &live_depth_pipelines[i] : nullptr;
                if (split_draws(look)) {
                    record_split_shapes(r,look,r.first_vertex,draw,WorldPath::none,PipelineUse::Draw,prepared);
                    continue;
                }
                // A unique, flat setup index belongs to each triangle, not
                // to the draw call. Consecutive triangles with identical GPU
                // state keep their raster order in one draw. Legal render-pass
                // groups already protect texture reads against earlier writes.
                auto vertices=r.vertices;
                const bool join_draws=live_exact_depth ||
                    (ordinary(*item.op) && !r.look.gs_source_over && !r.look.native_compose);
                while (group && join_draws && i+1<run_count) {
                    const auto &next=items[i+1];
                    const auto &s=*next.run;
                    if ((!live_exact_depth && item.op!=next.op && !ordinary(*next.op)) || next.group!=group ||
                        !(s.look==r.look) ||
                        s.first_vertex!=r.first_vertex+vertices || std::memcmp(s.scissor,r.scissor,sizeof r.scissor)) break;
                    item.depth_write_bound=std::max(item.depth_write_bound,next.depth_write_bound);
                    vertices+=s.vertices;
                    ++i;
                    if (trace_copies) ++joined_runs;
                }
                const auto pipeline=prepared ? prepared->color : pipeline_for(look,false,false);
                draw(pipeline,look,false,false,r.first_vertex,vertices);
            }
            at1HalRenderPassEnd(rp);
            at1HalRenderPassRelease(rp);
            }
            if (LV.motion_capture) {
                unsigned slot=0;
                for (unsigned i=0;i<op_count;++i) {
                    const auto &draw=*ordered[i];
                    const auto start=std::exchange(slot,slot+draw.run_count);
                    if (!motion_write(draw,draw.surface_layout.depth || draw.clear)) continue;
                    const MotionPrefixStamp prefix{draw.motion_epoch,draw.picture_layout};
                    if (LV.motion_audit) {
                        auto &a=g.motion_prefix_audit;
                        a.color_reset+=unsigned(draw.motion_reset_color);
                        a.depth_reset+=unsigned(draw.motion_reset_z);
                        if (draw.motion_full_solid && !a.frontier && draw.run_count) {
                            ++a.full_solid;
                            const auto *s=texture_setup(*items[start].run).second;
                            a.solid_flags=s[0]; a.solid_modes=s[7];
                            a.solid_alpha=unsigned(LV.vertices[items[start].run->first_vertex].a);
                        }
                    }
                    if (draw.motion_reset_color) {
                        if (draw.surface_layout.color_format==0) g.motion_alpha_from_mover=false;
                        g.motion_clean_color=g.motion_alpha_from_mover ? MotionPrefixStamp{} : prefix;
                    }
                    if (draw.motion_reset_z) g.depth_owner->motion_clean_z=prefix;
                    if(draw.motion_reset_z && draw.motion_full_solid && draw.run_count==1) {
                        const auto &item=items[start];
                        const auto &run=*item.run;
                        if(item.seed_z_write && run.shapes==1) {
                            const auto *s=texture_setup(run).second;
                            g.depth_owner->seed_depth_prefix={prefix,g.depth_owner->motion_revision,
                                full_z16s_seed(std::span(LV.vertices).subspan(run.first_vertex,run.vertices),
                                    run.scissor,g.w,g.h,g.logical_w,g.logical_h,s[6],s[23],s[48],
                                    s[49]!=0,item.seed_fragment_z)};
                        }
                    }
                    if (draw.src && draw.src!=&g && draw.src->motion_clean_color.epoch!=draw.motion_epoch) {
                        // A foreign frozen bank may still contain an earlier
                        // pose. Its pixels cannot certify the next prefix.
                        if (draw.surface_layout.color) g.motion_clean_color={};
                        if (draw.surface_layout.depth) g.depth_owner->motion_clean_z={};
                    }
                    motion_mark_written(draw);
                    try {
                        if (draw.motion_clear) { motion_begin_native(g,draw); continue; }
                        if (draw.motion_seed && op_count==1) {
                            motion_begin_native(g,draw);
                            if (!motion_snapshot_seed(enc,g)) { g.motion.reset(); g.motion_refusal="seed-resource-budget"; }
                            continue;
                        }
                        if (!g.motion || !g.motion->native || draw.clear || draw.clear_color || draw.clear_depth ||
                            draw.sampled_color || (draw.src && (draw.src!=draw.g || !draw.src_frozen))) {
                            if (draw.motion_marked && !g.motion && g.motion_no_history!=UINT32_MAX) ++g.motion_no_history;
                            if (g.motion) g.motion_refusal="unretained-draw-source-or-load";
                            g.motion.reset(); continue;
                        }
                        auto &t=*g.motion->native;
                        if (draw.src && !t.has_source_copy) {
                            g.motion.reset(); g.motion_refusal="feedback-before-ordered-prefix"; continue;
                        }
                        g.motion->parts.clear(); // the typed-only recipe no longer covers this source
                        for (auto j=start;j<slot;++j) {
                            const auto &item=items[j];
                            const auto &run=*item.run;
                            const auto [si,setup]=texture_setup(run);
                            auto vertices=std::span(LV.vertices).subspan(run.first_vertex,run.vertices);
                            constexpr std::size_t max_bytes=16ull<<20, max_texture_bytes=96ull<<20;
                            const auto extra=vertices.size_bytes()+sizeof(OrderedSceneFrame::Draw)+
                                sizeof(OrderedSceneFrame::RasterSetup)+run.counts.size();
                            const auto *texture=item.motion_texture.get();
                            const auto tex_extra=texture && !t.texture_keys.contains(texture) ? texture->bytes : 0;
                            const bool over_budget=extra>max_bytes-t.bytes || tex_extra>max_texture_bytes-t.texture_bytes;
                            if (!item.group || run.look.scene_rgba8 || t.actions.size()>=2048 || over_budget ||
                                (draw.src && item.motion_texture) ||
                                !std::ranges::all_of(vertices,[si](const Vtx &v) { return (v.si&0x3fffffffu)==si; })) {
                                g.motion_refusal=run.look.scene_rgba8 ? "unretained-replacement" : over_budget ? "replay-budget" : "unretained-run-binding";
                                g.motion.reset(); break;
                            }
                            const bool destination=(run.look.native_compose && !setup[51]) || run.look.gs_source_over;
                            t.hold_draw({run,0,item.motion_texture,draw.src!=nullptr,destination},setup,vertices);
                            t.bytes+=extra;
                            if (texture) t.texture_keys.insert(texture);
                            t.texture_bytes+=tex_extra;
                        }
                    } catch (const std::bad_alloc &) { g.motion.reset(); }
                }
            }
            break;
        }
        }

    }
    world_ok=world_pass.finish() && world_ok;
    check_world();
    if (trace_copies && world_pass.draw_count) {
        std::fprintf(stderr,"[world-materials] route=source frame=%llu native_direct_draws=%u effect_direct_draws=%u color_copies=%u depth_copies=%u copy_bytes=%llu\n",
            static_cast<unsigned long long>(trace_frame),world_pass.native_draws,world_pass.effect_draws,
            world_pass.color_copies,world_pass.depth_copies,static_cast<unsigned long long>(world_pass.copied_bytes));
        std::fprintf(stderr,"[world-indirect] route=source frame=%llu candidates=%u buckets=%u dispatches=%u count=%u\n",
            static_cast<unsigned long long>(trace_frame),world_pass.indirect_candidates,world_pass.indirect_buckets,
            world_pass.indirect_dispatches,unsigned(g_gpu.world_indirect_count));
        world_pass.binding_audit.trace("source",trace_frame);
    }

    // The caller resets its GS pipeline/bindings before dispatching again,
    // and ends any pass still open at the end of the source command stream.
    if (trace_copies) {
        const auto end=tail_trace::Clock::now();
        scene_time->report(trace_frame);
        constexpr const char *names[]{"scene-source-copy","scene-destination-copy","scene-exact-z-copy",
                                      "scene-masked-import-copy","scene-authored-z-copy","scene-fork-copy"};
        for (unsigned i=0;i<std::size(names);++i)
            if (copy_count[i]) tail_trace::event(names[i],trace_frame,copy_count[i],copy_bytes[i],trace_start,end);
        for (unsigned i=0;i<fork_calls.size();++i)
            if (fork_calls[i]) tail_trace::event(fork_event_names[i],trace_frame,fork_calls[i],fork_bytes[i],trace_start,end);
        for (unsigned i=0;i<fork_barriers.size();++i)
            if (fork_barriers[i]) tail_trace::event(fork_barrier_names[i],trace_frame,fork_barriers[i],fork_barrier_bytes[i],trace_start,end);
        for (unsigned i=0;i<depth_calls.size();++i)
            if (depth_calls[i]) tail_trace::event(depth_event_names[i],trace_frame,depth_calls[i],depth_pixels[i],trace_start,end);
        if (render_passes)
            tail_trace::event("scene-render-passes",trace_frame,render_passes,batched_ops,trace_start,end);
        if (world_pass.pass_count) {
            tail_trace::event("scene-world-render-passes",trace_frame,world_pass.pass_count,world_pass.draw_count,trace_start,end);
            if (world_pass.mixed_passes)
                tail_trace::event("scene-world-effect-pass-share",trace_frame,world_pass.mixed_passes,0,trace_start,end);
            tail_trace::event("scene-world-material-direct-draws",trace_frame,world_pass.native_draws,world_pass.effect_draws,trace_start,end);
            tail_trace::event("scene-world-effect-copy",trace_frame,world_pass.color_copies+world_pass.depth_copies,world_pass.copied_bytes,trace_start,end);
            tail_trace::event("scene-world-depth-snapshot",trace_frame,world_pass.depth_copies,world_pass.depth_snapshot_reuses,trace_start,end);
        }
        if (draw_calls)
            tail_trace::event("scene-draw-calls",trace_frame,draw_calls,joined_runs,trace_start,end);
        if (backdrop_copies)
            tail_trace::event("scene-backdrop-copies-skipped",trace_frame,backdrop_copies,backdrop_bytes,trace_start,end);
        if (depth_only_copies)
            tail_trace::event("scene-destination-rgb-skipped",trace_frame,depth_only_copies,skipped_color_bytes,trace_start,end);
        if (snapshot_groups)
            tail_trace::event("scene-snapshot-groups",trace_frame,snapshot_groups,snapshot_shapes,trace_start,end);
        if (field_groups) {
            tail_trace::event("scene-ordered-field-groups",trace_frame,field_groups,field_shapes,trace_start,end);
            tail_trace::event("scene-ordered-field-snapshot-bytes-elided",trace_frame,field_groups,field_elided_bytes,trace_start,end);
        }
        if (field_direct_groups)
            tail_trace::event("scene-direct-field-groups",trace_frame,field_direct_groups,field_direct_bytes,trace_start,end);
        if (binding_creates || binding_hits)
            tail_trace::event("scene-bind-groups",trace_frame,binding_creates,binding_hits,trace_start,end);

    }
    if (snapshot_census && upto==~0u) snapshot_census->finish();
    field_params.flush();
    flush_world_parameters();
    return cp;
}

void scene_submitted() {
    using namespace live;
    // HAL command lists retain their own pins. Retire cache entries before native owners.
    source_scene_bindings().clear();
    scene_dialogue_cancel();
    // The async source owner drains this handoff before encoding the next
    // source. Motion replay itself submits or discards its encoder while its
    // tape is still leased. Once the pool is sole owner, a later overwrite
    // is therefore ordered after all earlier GPU uses, without a GPU wait.
    for (auto &slot:LV.motion_seeds.slots) if (slot.storage) slot.handed_off=true;
    for (auto &slot:LV.motion_canvases.slots) if (slot.ink) slot.handed_off=true;
    LV.prepared = false;
    scene_portrait_discard(PortraitDiscard::All);
    ++scene_portraits.recording;
    scene_portraits.closed = false;
    scene_party.discard();
    scene_party.closed=false;
    for (const auto &op : LV.ops) {
        if (op.kind != LOp::SceneCanvas) continue;
        memlog::del_group(op.canvas_group);
        at1HalTextureRelease(op.canvas_scratch);
    }
    // All recorded SourceCopy/Draw pairs are complete. Scratch is not part
    // of a sealed color lease; keep its allocation even if that Gen retires.
    recycle_source_snapshot(SC.gen.get());
    for (auto *bank:retained_scenes()) recycle_source_snapshot(bank->gen.get());
    for (auto &old:LV.retired) recycle_source_snapshot(old.get());
    LV.ops.clear();
    LV.authored.clear();
    LV.sealed_colors.clear();
    LV.cursor = 0;
    LV.vertices.clear();
    LV.setups.clear();
    LV.material_sources.clear();
    LV.runs.clear();
    // Keep repeated extents warm across idle frames. A resize or budget
    // pressure reclaims idle slots, and encoded commands retain those views.
    ++LV.shadow_recording;
    // Invalid targets have no remaining draw or scanout proof. Encoded work
    // and the alias bridge retain their own references.
    for(auto it=surface_owners.begin();it!=surface_owners.end();) {
        if(!it->second.expired() || (SC.gen && SC.gen->color_resource==it->first) ||
           (SC.selection && SC.selection->color_resource==it->first)) {++it;continue;}
        const auto color=it->first;
        if(auto bank=native_targets.find(color);bank!=native_targets.end()) {
            if(bank->second.gen)LV.retired.push_back(std::move(bank->second.gen));
            native_targets.erase(bank);
        }
        source_color_reads.erase(color);
        std::erase_if(source_surfaces,[&](const auto &surface){return surface.color==color;});
        it=surface_owners.erase(it);
    }
    for (auto it=native_targets.begin();it!=native_targets.end();) {
        const auto &bank=it->second;
        const bool published=std::any_of(source_surfaces.begin(),source_surfaces.end(),
            [&](const auto &surface){return surface.color==it->first;});
        if (published || bank.owned() || (bank.gen && bank.gen.get()==SC.selection)) { ++it; continue; }
        it=native_targets.erase(it);
    }
    // After handoff, retired generations can supply spare backing. Earlier
    // commands own their views and run before any use by the next source.
    // make_gen still requires the separate presentation/alias lease to expire.
    constexpr std::uint64_t pool_limit = 128ull<<20;
    const auto bytes = [](const Gen &g) {
        return std::uint64_t(g.w)*g.h*(4u+(g.depth_owner?12u:0u))+g.source_snapshot_bytes;
    };
    std::uint64_t pooled_bytes=0;
    for (const auto &spare:LV.recycled) if (spare) pooled_bytes+=bytes(*spare);
    for (auto &retired:LV.retired) {
        if (!retired || retired->obsolete_extent) continue;
        // Ordered feedback groups pin both images. Commands retain their own
        // references after handoff; spare backing must not retain old groups.
        if (retired->ordered_feedback) memlog::del_group(std::exchange(retired->ordered_feedback,nullptr));
        retired->ordered_feedback_views={};
        // A color fork shares the working Z plane. Keep only the detached
        // color backing so each retired color does not consume another Z
        // plane's worth of the spare budget.
        if (retired->depth_owner.use_count()>1) {
            retired->depth_owner.reset();
            retired->depth=nullptr;
            retired->depth_view=nullptr;
        }
        const auto retired_bytes=bytes(*retired);
        if (retired_bytes>pool_limit) continue;
        auto slot=std::ranges::find_if(LV.recycled,[](const auto &spare){ return !spare; });
        // Replace older spares under pressure even when a slot is empty.
        // Leases own their own references if their spare is evicted.
        while (slot==LV.recycled.end() || pooled_bytes+retired_bytes>pool_limit) {
            slot=std::ranges::min_element(LV.recycled,[](const auto &a,const auto &b){
                return a && (!b || a->id<b->id);
            });
            pooled_bytes-=bytes(**slot);
            slot->reset();
        }
        retired->motion.reset();
        *slot=std::move(retired);
        pooled_bytes+=retired_bytes;
    }
    LV.retired.clear();
}

void scene_shutdown(bool descriptor_caches_alive) noexcept {
    using namespace live;
    // Function-local descriptor caches are constructed after Vulkan startup;
    // their exit destructors run first. Do not enter those caches here. Only
    // namespace-owned scenes and allocations need this earlier retirement.
    // The host's explicit shutdown still owns the live descriptor caches.
    if (descriptor_caches_alive) reset_scene_binding_caches();
    const auto release=[](auto &handle,auto destroy) {
        if (handle) destroy(std::exchange(handle,nullptr));
    };
    for (auto &op:LV.ops) if (op.kind==LOp::SceneCanvas) {
        release(op.canvas_group,memlog::del_group);
        release(op.canvas_scratch,at1HalTextureRelease);
    }
    LV.ops.clear(); LV.authored.clear(); LV.sealed_colors.clear();
    LV.sealed_motion.reset(); LV.previous_native_motion.reset(); LV.previous_motion_color.reset();
    LV.world_states.clear(); LV.world_resources.clear(); LV.world_images.clear();
    LV.world_sample_pose_pages={}; LV.world_indirect_input_pages={};
    LV.motion_seeds={}; LV.motion_canvases={}; LV.replay_scratch={};
    LV.retired.clear(); LV.recycled={}; LV.material_sources.clear();
    LV.shadows.clear();
    for (auto &slot:LV.free_sources) slot.storage.reset();
    LV.last_shadow=nullptr;
    source_color_reads.clear(); native_targets.clear(); resizing_surfaces.clear();
    source_surfaces.clear(); surface_owners.clear();
    SC.gen.reset(); SC.selection=nullptr; SC.on=SC.valid=false;
    release(SC.canvas_view,at1HalTextureViewRelease);
    release(SC.canvas_scratch,memlog::del_texture);
    for (auto *buffer:{&LV.vbuf,&LV.sbuf,&LV.dummy_buf}) release(*buffer,memlog::del_buffer);
    for (auto *view:{&LV.dummy_view,&LV.dummy_depth_view}) release(*view,at1HalTextureViewRelease);
    for (auto *texture:{&LV.dummy_tex,&LV.dummy_depth}) release(*texture,memlog::del_texture);
    native_texture_decoder.reset(); native_depth_sync.reset(); surface_resampler.reset();
    world_geometry_pages.reset(); world_material_buffers.clear(); world_materials.reset();
    world_parameters.reset(); world_models.reset(); field_model_parameters={};
    world_camera_leases={}; world_cameras.reset();
    world_floor_polygons.reset(); world_floor_indices.reset();
    for (auto &arena:world_uv_values) arena.reset();
    world_uv_operations.reset(); world_uv_constants.reset(); world_uv_literals.clear(); field_params.reset();

    const auto pipelines=[&](auto &cache) {
        for (auto &[key,pipeline]:cache) release(pipeline,memlog::del_rpipe);
        cache.clear();
    };
    pipelines(g_gpu.pipelines); pipelines(g_gpu.pc_pipelines);
    for (auto &cache:g_gpu.world_pipelines) pipelines(cache);
    for (auto &pipeline:g_gpu.field_pipelines) release(pipeline,memlog::del_rpipe);
    for (auto &pipeline:g_gpu.field_write) release(pipeline,memlog::del_rpipe);
    release(g_gpu.map_ordered_pipeline,memlog::del_rpipe);
    for (auto *pipeline:{&g_gpu.world_indirect_compute,&g_gpu.world_uv_pipeline,
                        &g_gpu.scene_canvas,&g_gpu.canvas_capture,&g_gpu.canvas_replay,&g_gpu.field_resolve})
        release(*pipeline,at1HalComputePipelineRelease);
    for (auto *group:{&g_gpu.world_indirect_output_group,&g_gpu.field_write_group})
        release(*group,memlog::del_group);
    for (auto *buffer:{&g_gpu.world_indirect_commands,&g_gpu.field_samples,&g_gpu.field_results})
        release(*buffer,memlog::del_buffer);
    for (auto *layout:{&g_gpu.render_pl,&g_gpu.fork_alpha_pl,&g_gpu.world_pl,&g_gpu.world_indirect_pl,
                      &g_gpu.world_indirect_compute_pl,&g_gpu.world_uv_pl,&g_gpu.field_pl,&g_gpu.field_write_pl})
        release(*layout,at1HalPipelineLayoutRelease);
    for (auto *layout:{&g_gpu.render_layout,&g_gpu.fork_alpha_layout,&g_gpu.world_layout,&g_gpu.world_camera_layout,
                      &g_gpu.map_ordered_target_layout,&g_gpu.world_indirect_input,&g_gpu.world_indirect_output,
                      &g_gpu.world_uv_inputs,&g_gpu.world_uv_outputs,&g_gpu.scene_canvas_layout,
                      &g_gpu.canvas_capture_layout,&g_gpu.canvas_replay_layout,&g_gpu.field_layout,&g_gpu.field_read_layout})
        release(*layout,at1HalBindGroupLayoutRelease);
    release(g_gpu.render_module,at1HalShaderModuleRelease);
    release(g_gpu.pc_dual_module,at1HalShaderModuleRelease);
    g_gpu.ctx=nullptr;
    LV.ctx={};
}

void memlog_report(void *device, void *queue, std::uint64_t frame) {
    using namespace live;
    if (queue) {  // one callback per submit: submits minus callbacks is how far the card is behind
        At1HalQueueWorkDoneCallbackInfo cb = AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
        cb.callback = [](At1HalQueueWorkDoneStatus, At1HalStringView, void *) { memlog::S.done.fetch_add(1); };
        at1HalQueueOnSubmittedWorkDone(static_cast<At1HalDevice>(queue), cb);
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
    At1HalResourceCounts counts{};
    if (device) at1HalGetResourceCounts(static_cast<At1HalDevice>(device), &counts);
    std::fprintf(stderr,
                 "[memlog] frame=%llu t=%.1f rss=%.1f card_tex=%llu card_tex_mb=%.1f card_buf=%llu card_buf_mb=%.1f card_bg=%llu card_rpipe=%llu"
                 " made_tex=%llu made_buf=%llu made_bg=%llu made_rpipe=%llu made_enc=%llu made_rp=%llu made_cp=%llu"
                 " rss_anon=%.1f rss_file=%.1f rss_shmem=%.1f commit=%.1f upload_mb=%.1f threads=%ld submits=%llu inflight=%llu max_inflight=%llu w_buf=%llu w_tex=%llu w_view=%llu w_bg=%llu w_rpipe=%llu w_cpipe=%llu w_enc=%llu w_shader=%llu w_layout=%llu w_playout=%llu w_query=%llu",
                 ull(frame), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), memlog::resident_mb(), ull(tex.made - tex.freed), mb(tex_live), ull(buf.made - buf.freed), mb(buf_live),
                 ull(grp.made - grp.freed), ull(rpipe.made - rpipe.freed), ull(tex.made - p_tex.made), ull(buf.made - p_buf.made), ull(grp.made - p_grp.made), ull(rpipe.made - p_rpipe.made),
                 ull(enc.made - p_enc.made), ull(rp.made - p_rp.made), ull(cp.made - p_cp.made), sp.anon, sp.file, sp.shmem, sp.commit, mb(memlog::S.upload_bytes), sp.threads, ull(memlog::S.submits.load()), ull(memlog::S.submits.load() - memlog::S.done.load()), ull(memlog::S.max_inflight), ull(counts.buffers), ull(counts.textures),
                 ull(counts.textureViews), ull(counts.bindGroups), ull(counts.renderPipelines), ull(counts.computePipelines),
                 ull(counts.encoders), ull(counts.shaderModules), ull(counts.bindGroupLayouts), ull(counts.pipelineLayouts), ull(counts.querySets));
    std::fprintf(stderr, " scene_retired=%zu scene_pipes=%zu scene_shadow_mb=%.1f max_passes=%llu max_upload_mb=%.1f\n",
                 LV.retired.size(), g_gpu.pipelines.size(), mb(g_scene_shadow_bytes), ull(memlog::S.max_passes), mb(memlog::S.max_upload));
    p_tex = tex, p_buf = buf, p_grp = grp, p_rpipe = rpipe, p_enc = enc, p_rp = rp, p_cp = cp;
    memlog::S.max_passes = memlog::S.max_upload = 0;
    memlog::S.max_inflight = 0;
    memlog::S.upload_bytes = 0;
}

} // namespace ps2::renderer::gpu::hw
