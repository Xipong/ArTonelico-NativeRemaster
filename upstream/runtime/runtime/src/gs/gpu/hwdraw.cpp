// Native PC scene rendering, ordered with canonical GPU graphics commands.
#include "hwdraw.hpp"
#include "at1/effect_trig.hpp"
#include "at1/wgpu_rgb24_compositor.hpp"
#include "scene_bank_copy.hpp"
#include "scene_feedback_apron.hpp"
#include "scene_snapshot_batch.hpp"
#include "native_memory_bridge.hpp"
#include "native_parameter_arena.hpp"
#include "native_texture_cache.hpp"
#include "native_surface_resample.hpp"
#include "at1_camera_projection.hpp"
#include "at1_native_ui_bridge.hpp"
#include "at1_ui_layout_data.hpp"
#include "at1_window_ui.hpp"
#include "sprite_texture_bounds.hpp"
#include "at1_hd_textures.hpp"

#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/fpu.hpp"
#include "../gs.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_scene_camera.hpp"
#include "at1_scene_visibility.hpp"
#include "../../../../host/presentation.hpp"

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

namespace ps2::gs { void swizzle_tables(std::vector<std::uint32_t> &); }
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
constexpr std::uint32_t kPrimWords = 28, kSetupWords = 40, kHwSetup = 60;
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
    const unsigned stride=std::max(1u,bw*64/pw);
    const unsigned left=std::max(x0,0)/pw, right=std::max(x1,0)/pw;
    const unsigned top=std::max(y0,0)/ph, bottom=std::max(y1,0)/ph;
    if(left>right || top>bottom) return;
    texture_import::add_page_rows(out,bp,stride,left,right,top,bottom);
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
    bool storage_depth = false;
    bool sloped_depth = false;
    bool fused_afail = false; // pipeline variant selected only while encoding a proven snapshot pair
    bool hardware_z = false; // exact Z32 compare via the certified Depth32Float view
    unsigned pabe_pass = 0; // 1: blended alpha-bit7, 2: unblended complement; exact scene only
    bool operator==(const Look &o) const {
        return ok == o.ok && skip == o.skip && two_pass == o.two_pass && alpha_out == o.alpha_out && alpha_two == o.alpha_two && zwrite == o.zwrite && src == o.src && dst == o.dst && op == o.op && blend == o.blend && premul == o.premul && fix == o.fix && ztest == o.ztest && mask == o.mask && constant == o.constant && scene_rgba8 == o.scene_rgba8 && pabe_pass == o.pabe_pass && gs_source_over == o.gs_source_over && native_compose == o.native_compose && storage_depth == o.storage_depth && sloped_depth == o.sloped_depth;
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
unsigned native_attachment_blend(const std::uint32_t *s,Look &l) {
    constexpr unsigned excluded=4u|64u|128u|1024u|65536u; // fog/ATE/DATE/PABE/DIMX
    if (!l.native_compose || !l.blend || !l.mask || l.storage_depth || s[3]>1 ||
        !(s[0]&2048u) || (s[0]&excluded)) return 0;
    unsigned channels=0;
    for (unsigned i=0;i<(s[3] ? 3u : 4u);++i) {
        const auto mask=(s[4]>>(8*i))&255u;
        if (mask!=0 && mask!=255) return 0;
        if (!mask) channels|=1u<<i;
    }
    Look unit;
    if (exact_unit_blend(s,unit)) {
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

std::bitset<512> pages_bytes(std::uint64_t lo, std::uint64_t hi) {
    std::bitset<512> p;
    for (std::uint64_t a = lo & ~8191ull; a < hi; a += 8192) p.set((a >> 13) & 511u);
    return p;
}

struct Run {
    std::uint32_t first_vertex = 0, vertices = 0, shapes = 0;
    Look look;
    unsigned snapshot_afail = 0; // one shape and both previous planes copied at its raster frontier
    unsigned flat_z_compare_mask = 0; // exact Z32, or Z16S with separately certified raw destination range
    bool native_effect = false;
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

bool force_split_afail() {
    static const bool force = [] {
        const char *v=std::getenv("AT1_NATIVE_SPLIT_AFAIL_QA");
        return v && std::string_view(v)=="1";
    }();
    return force;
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

struct Gpu {
    Context *ctx = nullptr;
    At1HalBindGroupLayout render_layout = nullptr;
    At1HalPipelineLayout render_pl = nullptr;
    At1HalBindGroupLayout world_layout = nullptr;
    At1HalBindGroupLayout world_camera_layout = nullptr;
    At1HalPipelineLayout world_pl = nullptr;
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
    At1HalBindGroupLayout world_field_layout{};
    At1HalPipelineLayout world_field_pl{};
    At1HalRenderPipeline world_field_gather{};
    At1HalComputePipeline world_field_clear{};
    At1HalBindGroup world_field_clear_group{};
    bool field_pipeline_attempted{},field_dynamic_meta{};
    std::uint32_t field_storage_alignment{};
    At1HalBindGroupLayout field_read_layout{};
    At1HalPipelineLayout field_write_pl{};
    At1HalComputePipeline field_resolve{};
    std::array<At1HalRenderPipeline,2> field_write{};
    At1HalBuffer field_results{};
    At1HalBindGroup field_write_group{};
    bool field_direct_attempted{};
    std::map<std::uint32_t,At1HalRenderPipeline> pipelines;
    std::array<std::map<std::uint32_t,At1HalRenderPipeline>,4> world_pipelines;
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

std::uint32_t pipe_key(const Look &l, bool depth_only, bool alpha_only) {
    return (l.blend ? 1u : 0u) | (l.src << 1) | (l.dst << 4) | (l.op << 7) | (l.ztest << 9) | ((l.zwrite ? 1u : 0u) << 11) | (l.mask << 12) | ((l.two_pass ? 1u : 0u) << 16) | ((depth_only ? 1u : 0u) << 17) | ((alpha_only ? 1u : 0u) << 18) | (l.premul << 20) | ((l.fix ? 1u : 0u) << 22) | ((l.scene_rgba8 ? 1u : 0u) << 23) | (l.pabe_pass << 24) | ((l.gs_source_over ? 1u : 0u) << 26) | (std::uint32_t(l.storage_depth) << 27) | (std::uint32_t(l.sloped_depth) << 28) | (std::uint32_t(l.native_compose)<<29) | (std::uint32_t(l.fused_afail)<<30) | (std::uint32_t(l.hardware_z)<<31);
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

// Values 0..3 mirror WORLD_PATH in hwdraw.wgsl. Keep the ordinary GS
// vertex layout separate from every native world pipeline.
enum class WorldPath : unsigned { field, model, particle, particle_model, none };
constexpr std::array pipeline_path_names{"field", "model", "particle", "particle_model", "gs"};

auto &pipeline_cache(WorldPath path) {
    return path==WorldPath::none ? g_gpu.pipelines : g_gpu.world_pipelines[static_cast<unsigned>(path)];
}

enum class FieldPipeline { none, gather, color, depth, commit_color, commit_depth, world_gather };
At1HalRenderPipeline build_pipeline(const Look &l, bool depth_only, bool alpha_only,
                                  std::uint32_t key, const PipelineSite *site, PipelineUse use,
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
    k[2].value = l.native_compose ? 5.0 : !colour_draw ? 0.0 : l.gs_source_over ? 4.0 : l.premul == 1 ? 2.0 : l.premul == 2 ? 3.0 : shifted ? 1.0 : 0.0;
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
    const char *fragment = l.sloped_depth || l.hardware_z ? "fs_depth" : "fs";
    fs.entryPoint = sv(fragment);
    fs.constantCount = std::size(k);
    fs.constants = k;
    fs.targetCount = std::size(targets);
    fs.targets = targets;
    At1HalRenderPipelineDescriptor d = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    d.layout = world ? g_gpu.world_pl : g_gpu.render_pl;
    d.vertex.module = g_gpu.render_module;
    d.vertex.entryPoint = sv(l.sloped_depth ? "vs_depth" : "vs");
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
        const bool world_gather=field==FieldPipeline::world_gather;
        const bool gather=world_gather || field==FieldPipeline::gather;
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
        d.layout=world_gather ? g_gpu.world_field_pl : commit ? g_gpu.field_write_pl : g_gpu.field_pl;
        d.vertex.entryPoint=sv(world_gather ? "vs_world_field" : gather ? "vs_field" :
            commit ? "vs_field_write" : "vs_field_resolve");
        if (!gather) { d.vertex.bufferCount=0; d.vertex.buffers=nullptr; }
        ds.depthWriteEnabled=depth ? At1HalOptionalBool_True : At1HalOptionalBool_False;
        ds.depthCompare=At1HalCompareFunction_Always;
        d.depthStencil=gather ? nullptr : &ds;
        return memlog::new_rpipe(c.device,&d);
    }
    const bool trace = trace_pipeline_miss();
    const auto frame = site && site->frame ? site->frame : tail_trace::source_frame;
    const bool count_miss = use == PipelineUse::Draw && tail_trace::includes(frame);
    using Clock = std::chrono::steady_clock;
    const auto mark = [trace, count_miss] { return (trace || count_miss) ? Clock::now() : Clock::time_point{}; };
    const auto start = mark();
    const auto pipeline = memlog::new_rpipe(c.device, &d);
    const auto created = mark();
    if (count_miss) {
        tail_trace::event("scene-pipeline-miss", frame, key, pipeline != nullptr, start, created);
        if (world) tail_trace::event("scene-pipeline-world-path", frame, key, static_cast<unsigned>(path), start, created);
    }
    if (trace) {
        const auto ms = [](auto duration) { return std::chrono::duration<double, std::milli>(duration).count(); };
        const PipelineSite s = site ? *site : PipelineSite{};
        const char *phase = use != PipelineUse::Draw ? "startup" : site ? "admit" : "encode";
        std::fprintf(stderr, "[hw-pipeline] site=%s frame=%llu command=%u primitive=%u setup=%u fbp=%u key=0x%08x "
                     "entry=%s depth=%u alpha=%u bmode=%.0f rgba8=%u pabe=%u world_path=%s "
                     "create_ms=%.3f result=%s\n",
                     phase, static_cast<unsigned long long>(s.frame), s.command, s.primitive, s.setup, s.fbp, key,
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
    const auto pipeline = build_pipeline(l, depth_only, alpha_only, key, site, use, FieldPipeline::none, path);
    // An optional startup failure must not foreclose the normal draw attempt.
    if (pipeline || use == PipelineUse::Draw) pipelines.emplace(key, pipeline);
    return pipeline;
}

At1HalBindGroupLayout make_layout(Context &c, std::initializer_list<At1HalBindGroupLayoutEntry> entries) {
    std::vector<At1HalBindGroupLayoutEntry> e(entries);
    At1HalBindGroupLayoutDescriptor d = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    d.entryCount = e.size();
    d.entries = e.data();
    return at1HalDeviceCreateBindGroupLayout(c.device, &d);
}

constexpr unsigned field_batch_max=16;
constexpr unsigned world_field_wide_max=32;
constexpr std::uint64_t field_sample_bytes=32u<<20;
constexpr unsigned world_field_clear_group_bytes=128*16; // 128 vec4u stores
static_assert(field_sample_bytes%world_field_clear_group_bytes==0);
constexpr unsigned world_field_clear_workgroups=field_sample_bytes/world_field_clear_group_bytes;
using FieldMetadata=std::array<std::uint32_t,8+8*field_batch_max>;
NativeParameterArena<std::tuple_size_v<FieldMetadata>,At1HalBufferUsage_Storage> field_params;
using WideWorldFieldMetadata=std::array<std::uint32_t,8+8*world_field_wide_max>;
NativeParameterArena<std::tuple_size_v<WideWorldFieldMetadata>,At1HalBufferUsage_Storage> world_field_params;

struct FieldMetadataBinding {
    At1HalBindGroup group{};
    std::uint32_t offset{};
    bool pinned{};
    NativeBufferSlice slice{};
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
    At1HalBuffer page_{};
    At1HalBindGroup page_group_{};
public:
    FieldMetadataGroups()=default;
    FieldMetadataGroups(const FieldMetadataGroups &)=delete;
    ~FieldMetadataGroups() {if (page_group_) memlog::del_group(page_group_);}

    FieldMetadataBinding bind(const FieldMetadata &words) {
        auto &c=*g_gpu.ctx;
        return bind(field_params.upload(c.device,c.queue,words));
    }

    FieldMetadataBinding bind(const WideWorldFieldMetadata &words) {
        auto &c=*g_gpu.ctx;
        return bind(world_field_params.upload(c.device,c.queue,words));
    }

    FieldMetadataBinding bind(NativeBufferSlice meta) {
        if (!meta.buffer) return {};
        auto &c=*g_gpu.ctx;
        const bool use_page=g_gpu.field_dynamic_meta && meta.offset<=UINT32_MAX;
        if (use_page && page_group_ && page_==meta.buffer) {
            at1HalBindGroupAddRef(page_group_);
            return {page_group_,static_cast<std::uint32_t>(meta.offset),true,meta};
        }
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        meta.bind(entries[0]);
        if (use_page) entries[0].offset=0; // actual slice selected at bind time
        entries[1].binding=1; entries[1].buffer=g_gpu.field_samples; entries[1].size=field_sample_bytes;
        auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        gd.label=sv("native field metadata");
        gd.layout=g_gpu.field_layout; gd.entryCount=std::size(entries); gd.entries=entries;
        const auto group=memlog::new_group(c.device,&gd);
        if (!group || !use_page) return {group,0,false,meta};
        // Cache holds the page's exact buffer reference. An older group is
        // still pinned by an admitted or encoded batch across rollover.
        if (page_group_) memlog::del_group(page_group_);
        page_=meta.buffer; page_group_=group;
        at1HalBindGroupAddRef(group);
        return {group,static_cast<std::uint32_t>(meta.offset),true,meta};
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

bool prepare_world_field_gather() {
    auto &g=g_gpu;
    if (g.world_field_gather) return true;
    auto &c=*g.ctx;
    auto meta=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT,samples=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    meta.visibility=At1HalShaderStage_Fragment;
    meta.buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
    meta.buffer.hasDynamicOffset=g.field_dynamic_meta;
    samples.binding=1; samples.visibility=At1HalShaderStage_Fragment;
    samples.buffer.type=At1HalBufferBindingType_Storage;
    auto camera=meta;
    camera.binding=2; camera.visibility=At1HalShaderStage_Vertex;
    camera.buffer.type=At1HalBufferBindingType_Uniform; camera.buffer.hasDynamicOffset=true;
    g.world_field_layout=make_layout(c,{meta,samples,camera});
    const At1HalBindGroupLayout groups[]{g.world_layout,g.world_field_layout};
    auto d=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    d.bindGroupLayoutCount=std::size(groups); d.bindGroupLayouts=groups;
    if (g.world_field_layout) g.world_field_pl=at1HalDeviceCreatePipelineLayout(c.device,&d);
    if (g.world_field_pl)
        g.world_field_gather=build_pipeline({},false,false,0,nullptr,PipelineUse::Draw,FieldPipeline::world_gather,WorldPath::field);
    if (g.world_field_gather) return true;
    if (g.world_field_gather) memlog::del_rpipe(std::exchange(g.world_field_gather,nullptr));
    if (g.world_field_pl) at1HalPipelineLayoutRelease(std::exchange(g.world_field_pl,nullptr));
    if (g.world_field_layout) at1HalBindGroupLayoutRelease(std::exchange(g.world_field_layout,nullptr));
    return false;
}

bool prepare_world_field_clear() {
    auto &g=g_gpu;
    if (g.world_field_clear) return true;
    auto &c=*g.ctx;
    auto limits=AT1_HAL_LIMITS_INIT;
    if (at1HalDeviceGetLimits(c.device,&limits)!=At1HalStatus_Success ||
        limits.maxComputeWorkgroupSizeX<128 || limits.maxComputeInvocationsPerWorkgroup<128 ||
        limits.maxComputeWorkgroupsPerDimension<world_field_clear_workgroups) return false;
    auto storage=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    storage.binding=12;
    storage.visibility=At1HalShaderStage_Compute;
    storage.buffer.type=At1HalBufferBindingType_Storage;
    storage.buffer.minBindingSize=field_sample_bytes;
    const auto layout=make_layout(c,{storage});
    if (!layout) return false;
    auto d=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    d.bindGroupLayoutCount=1;
    d.bindGroupLayouts=&layout;
    const auto pipeline_layout=at1HalDeviceCreatePipelineLayout(c.device,&d);
    if (pipeline_layout) {
        auto cp=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cp.layout=pipeline_layout;
        cp.compute.module=g.render_module;
        cp.compute.entryPoint=sv("cs_world_field_clear");
        g.world_field_clear=at1HalDeviceCreateComputePipeline(c.device,&cp);
        at1HalPipelineLayoutRelease(pipeline_layout);
    }
    if (g.world_field_clear) {
        auto buffer=AT1_HAL_BIND_GROUP_ENTRY_INIT;
        buffer.binding=storage.binding;
        buffer.buffer=g.field_samples;
        buffer.size=field_sample_bytes;
        auto bind=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        bind.layout=layout;
        bind.entryCount=1;
        bind.entries=&buffer;
        g.world_field_clear_group=memlog::new_group(c.device,&bind);
    }
    at1HalBindGroupLayoutRelease(layout);
    if (g.world_field_clear_group) return true;
    if (g.world_field_clear_group) memlog::del_group(std::exchange(g.world_field_clear_group,nullptr));
    if (g.world_field_clear) at1HalComputePipelineRelease(std::exchange(g.world_field_clear,nullptr));
    return false;
}

bool record_world_field_clear(At1HalEncoder encoder) {
    if (!g_gpu.world_field_clear) return false;
    auto desc=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;
    desc.label=sv("native world field clear");
    const auto pass=memlog::begin_compute(encoder,&desc);
    if (!pass) return false;
    at1HalComputePassSetPipeline(pass,g_gpu.world_field_clear);
    at1HalComputePassSetBindGroup(pass,0,g_gpu.world_field_clear_group,0,nullptr);
    at1HalComputePassDispatchWorkgroups(pass,world_field_clear_workgroups,1,1);
    at1HalComputePassEnd(pass);
    at1HalComputePassRelease(pass);
    return true;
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
    // Source draws use their texture arena in the fragment stage. Replay
    // has no such materials, and uses the same binding for cell descriptors.
    rl[1].visibility = At1HalShaderStage_Vertex|At1HalShaderStage_Fragment;
    rl[0].buffer.type = rl[1].buffer.type = At1HalBufferBindingType_ReadOnlyStorage;
    rl[2].visibility = static_cast<At1HalShaderStage>(At1HalShaderStage_Vertex | At1HalShaderStage_Fragment);  // the fragment stage reads view.z (the depth load)
    rl[2].buffer.type = At1HalBufferBindingType_Uniform;
    for (int i = 3; i < 5; ++i) {  // decoded RGBA pixels and native mip descriptors
        rl[i].visibility = At1HalShaderStage_Fragment;
        rl[i].buffer.type = At1HalBufferBindingType_ReadOnlyStorage;
    }
    rl[6].visibility = At1HalShaderStage_Fragment;  // the picture of another target, sampled directly
    rl[6].texture.sampleType = At1HalTextureSampleType_UnfilterableFloat;
    rl[6].texture.viewDimension = At1HalTextureViewDimension_2D;
    rl[7]=rl[6];rl[7].binding=7;
    rl[8]=rl[6];rl[8].binding=8;rl[8].texture.sampleType=At1HalTextureSampleType_Uint;
    G.render_layout = make_layout(c, {rl[0], rl[1], rl[2], rl[3], rl[4], rl[6], rl[7], rl[8]});
    const auto pipeline_layout = [&](std::initializer_list<At1HalBindGroupLayout> ls) {
        std::vector<At1HalBindGroupLayout> v(ls);
        At1HalPipelineLayoutDescriptor d = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        d.bindGroupLayoutCount = v.size();
        d.bindGroupLayouts = v.data();
        return at1HalDeviceCreatePipelineLayout(c.device, &d);
    };
    G.render_pl = pipeline_layout({G.render_layout});
    rl[0].visibility=At1HalShaderStage_Vertex|At1HalShaderStage_Fragment;
    rl[2].buffer.hasDynamicOffset=true;
    auto model=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    model.binding=9;model.visibility=At1HalShaderStage_Vertex;
    model.buffer.type=At1HalBufferBindingType_Uniform;model.buffer.hasDynamicOffset=true;
    auto uv_left=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    uv_left.binding=10;uv_left.visibility=At1HalShaderStage_Vertex;
    uv_left.buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
    auto uv_right=uv_left;uv_right.binding=11;
    G.world_layout=make_layout(c,{rl[0],rl[1],rl[2],rl[3],rl[4],rl[6],rl[7],rl[8],model,uv_left,uv_right});
    auto camera=model;camera.binding=2;
    G.world_camera_layout=make_layout(c,{camera});
    G.world_pl=pipeline_layout({G.world_layout,G.world_camera_layout});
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
    if (!g_gpu.ctx || (g_gpu.ctx->motion_allocation_idle && !g_gpu.ctx->motion_allocation_idle())) return false;
    return allocate();
}

namespace live {
using Pg = std::bitset<512>;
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
using MotionDepthTexture=std::shared_ptr<std::remove_pointer_t<At1HalTexture>>;
struct MotionDepthClaim {
    std::uint64_t epoch{},revision{};
    MotionDepthTexture frozen;
    unsigned slot{};
};
struct SceneDepth {
    std::uint64_t resource{};
    // The same physical Z plane can be shared by several color banks.
    std::uint64_t motion_revision{};
    // The active and deferred color banks may all share this physical Z.
    // A claim lives with its recipe, not the Gen's mutable attachment view.
    std::array<std::weak_ptr<MotionDepthClaim>,8> motion_claims;
    unsigned motion_live_claims{}; // slots at the live revision, expired entries are harmless
    MotionPrefixStamp motion_clean_z; // proved overwrite, before any marked writer
    SeedDepthPrefix seed_depth_prefix;
    struct MotionImport {
        std::weak_ptr<const native_memory::Coverage> coverage;
        std::array<std::uint32_t,13> chart{};
        std::uint64_t epoch{},prior{},after{};
    } motion_import;
    // Set only by a complete paired import/clear. Reconciliation from an
    // authored float or fixed-pipeline raster depth does not prove this map.
    bool exact_float_view = false;
    bool z16_range = false; // no raw depth bits above bit 15, independent of the float view
    At1HalTexture texture{};
    At1HalTextureView view{};
    At1HalTexture integer{}, snapshot{};
    At1HalTextureView integer_view{}, snapshot_view{};
    ~SceneDepth() {
        if (snapshot_view) at1HalTextureViewRelease(snapshot_view);
        if (snapshot) memlog::del_texture(snapshot);
        if (integer_view) at1HalTextureViewRelease(integer_view);
        if (integer) memlog::del_texture(integer);
        if (view) at1HalTextureViewRelease(view);
        if (texture) memlog::del_texture(texture);
    }
};

struct Gen;
class SceneBindings;
class WorldFieldBinding;

struct NativeImportPlan {
    native_memory::ImportRect color,depth,extent;
    bool copy_color{},copy_depth{};

    static constexpr std::uint64_t area(native_memory::ImportRect r) { return std::uint64_t(r.width)*r.height; }
    unsigned snapshot_count() const { return unsigned(copy_color)+unsigned(copy_depth); }
    std::uint64_t snapshot_bytes() const {
        return 4*((copy_color ? area(color) : 0)+(copy_depth ? area(depth) : 0));
    }
};

using SceneBuffer=std::shared_ptr<std::remove_pointer_t<At1HalBuffer>>;

struct WorldMesh {
    std::shared_ptr<const scene_source::WorldGeometry> source;
    SceneBuffer vertices, local, clipped_vertices;
    std::uint32_t count{},clipped_count{};
    bool unit_w=true;
    std::uint32_t arity{3};
    std::uint32_t metadata_words{};
    bool normal_prefix{};
    bool byte_fog=true;
    bool cartesian_strip{};
    std::array<scene_source::Vector,2> bounds{};
    mutable std::shared_ptr<SceneBindings> uv_bindings;
};
struct WorldImage {
    std::shared_ptr<const ::at1::hd::Image> image;
    std::array<std::uint32_t,4> rect{};
    std::uint64_t generation{};
    SceneBuffer storage;
};
struct WorldMaterial {
    std::array<std::uint32_t,kHwSetup> setup{};
    Look look;
    SceneBuffer buffer;
    std::shared_ptr<DecodedTexture> texture;
    native_image::TextureLease native_image;
    std::optional<Pg> reads;
    std::uint64_t texture_epoch{},packed_revision{};
    texture_import::PaletteIdentity palette{};
    std::vector<std::uint64_t> overlay_revisions;
    std::shared_ptr<SceneBindings> bindings;
    std::shared_ptr<WorldFieldBinding> field_binding, sample_field_binding;
    std::shared_ptr<const WorldImage> replacement;
};
// Material descriptors are immutable GPU resources. Instances still own
// their decoded texture, palette revision and binding caches independently.
// A weak index cannot keep an old scene/device alive.
using WorldMaterialWords=std::array<std::uint32_t,kHwSetup>;
std::map<WorldMaterialWords,std::weak_ptr<std::remove_pointer_t<At1HalBuffer>>> world_material_buffers;
WorldMaterialWords world_material_cursor{};
At1HalDevice world_material_device{};
struct WorldUniform {
    std::array<float,4> rect{};
    scene_source::Matrix model{},billboard{};
    std::array<float,4> xy_kind{},tint{},uv_transform{};
    std::array<float,3> parameters{};
    std::uint32_t metadata_words{};
    std::array<std::uint32_t,4> floor_info{}; // active planes, original polygon corners
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> floor_planes{};
    bool operator==(const WorldUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldUniform)==kWorldUniformBytes);
NativeParameterArena<sizeof(WorldUniform)/sizeof(std::uint32_t),At1HalBufferUsage_Uniform,true>
    world_parameters{"world pose parameters"};
struct WorldCameraUniform {
    scene_source::Matrix view{},projection{};
    bool operator==(const WorldCameraUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldCameraUniform)==128);
struct WorldDrawParameters : WorldUniform {
    WorldCameraUniform particle_camera;
    bool operator==(const WorldDrawParameters &) const = default;
};
NativeParameterArena<sizeof(WorldCameraUniform)/sizeof(std::uint32_t),At1HalBufferUsage_Uniform,true>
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
NativeParameterArena<sizeof(WorldModelUniform)/sizeof(std::uint32_t),At1HalBufferUsage_Uniform,true>
    world_models{"world model parameters"};
void flush_world_parameters() {
    world_parameters.flush();world_models.flush();world_cameras.flush();
}
std::array<NativeParameterArena<4,At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc>,2> world_uv_values;
NativeParameterArena<4,At1HalBufferUsage_Uniform> world_uv_operations;
struct WorldParameters {
    NativeBufferSlice slice;
    SceneBuffer owner;
    explicit operator bool() const {return bool(owner);}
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
std::shared_ptr<const WorldUvResident> resolve_world_uv_value(At1HalEncoder,
    const std::shared_ptr<scene_source::WorldUvValue> &);
std::shared_ptr<const WorldUvResident> sample_world_uv_value(At1HalEncoder,
    const std::shared_ptr<scene_source::WorldUvValue> &,
    const std::shared_ptr<scene_source::WorldUvValue> &,double);
WorldParameters field_model_parameters;
struct WorldInstance {
    SceneWorldDraw source;
    std::shared_ptr<const WorldMesh> mesh;
    std::shared_ptr<WorldMaterial> material;
    std::shared_ptr<DecodedTexture> texture;
    std::array<std::uint32_t,4> scissor{};
    WorldDrawParameters state;
    WorldParameters uniform;
    mutable WorldDrawParameters sampled_state{};
    mutable WorldParameters sampled_uniform;
    mutable WorldModelUniform program_state;
    mutable WorldParameters program_uniform;
    mutable WorldModelUniform sampled_program_state;
    mutable WorldParameters sampled_program_uniform;
};

struct HeldFieldWave {
    using Box=scene_snapshot_batch::Rect;
    struct Binding {
        std::size_t offset{}, size{};
        mutable std::shared_ptr<std::remove_pointer_t<At1HalBindGroup>> group;
    };
    struct Batch { std::size_t action, vertex, first, count; Box bounds; Binding binding; };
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
        std::array<std::uint32_t,kHwSetup> setup{};
        std::vector<Vtx> vertices;
        std::shared_ptr<DecodedTexture> texture;
        bool self_source{}, destination{};
    };
    enum class Copy { source, color, depth, both };
    struct Authored {
        std::shared_ptr<const ::at1::effect_author::Group> group;
        bool depth{};
        std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording> resident;
    };
    using Buffer=std::shared_ptr<std::remove_pointer_t<At1HalBuffer>>;
    // Compatibility/UI raster is held at its source pose. Persistent world
    // meshes and authored effect states never enter this vertex allocation.
    struct Geometry {
        Buffer vertices,setups,view,metadata;
        std::vector<std::uint32_t> starts;
        std::vector<scene_snapshot_batch::Rect> bounds;
        std::vector<HeldFieldWave> fields;
        std::shared_ptr<SceneBindings> bindings;
        std::size_t vertex_count{};
    };
    mutable std::shared_ptr<const Geometry> geometry;
    mutable std::weak_ptr<const unsigned> prepared_successor;
    static constexpr unsigned camera_pair_limit=4;
    struct CameraPair { scene_source::Camera left,right; };
    struct WorldEndpoints {
        const WorldInstance *right{};
        bool model_changes{}, tint_changes{};
        unsigned camera_pair=camera_pair_limit;
    };
    mutable std::array<CameraPair,camera_pair_limit> camera_pairs{};
    // Indexed by the World actions in source order. The sampled successor
    // holds its own instances and must match prepared_successor.
    mutable std::vector<WorldEndpoints> world_endpoints;
    mutable std::size_t prepared_action_count{};
    // These resources are initialized only by the required source encoder.
    // MotionPresenter waits for both source receipts before using a pair.
    bool prepare_source(At1HalEncoder) const noexcept;
    bool prepare_pair(const OrderedSceneFrame &,At1HalEncoder) const noexcept;
    // State comparison never extends the successor frame's lifetime.
    std::shared_ptr<const unsigned> identity=std::make_shared<const unsigned>(0);
    mutable std::weak_ptr<const unsigned> evaluated_successor;
    mutable bool evaluated_motion{};
    struct Import {
        native_memory::Layout layout;
        NativeImportPlan plan;
        std::shared_ptr<const native_memory::Coverage> coverage;
        Buffer packed;
    };
    struct Canvas {
        std::shared_ptr<const HeldCanvasInk> ink;
        scene_snapshot_batch::Rect bounds;
    };
    using World=std::shared_ptr<const WorldInstance>;
    using Action=std::variant<Draw,Copy,Authored,Import,Canvas,World>;
    At1HalDevice device{}; // render owner's device; reset retires this tape first
    std::uint64_t continuity{}, picture{};
    bool trace{};
    mutable bool world_census_traced{};
    std::uint32_t width{},height{},logical_w{},logical_h{},scale{};
    float projection{};
    std::array<std::uint8_t,4> clear{};
    struct Seed {
        At1HalTexture color{},depth{},exact{};
        bool exact_z16{};
        std::optional<SeedDepthValue> known_depth;
        ~Seed() {
            for (auto t:{color,depth,exact}) if(t) at1HalTextureRelease(t);
        }
        // The caller owns a fresh or uniquely reusable slot. Stage allocations
        // before changing its kind so a refused capture leaves it reusable.
        bool prepare(At1HalDevice device,At1HalExtent3D extent,std::optional<SeedDepthValue> known) {
            using Texture=std::unique_ptr<std::remove_pointer_t<At1HalTexture>,decltype(&at1HalTextureRelease)>;
            auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
            desc.size=extent;
            desc.usage=At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst;
            const auto allocate=[&](bool missing,At1HalTextureFormat format) {
                desc.format=format;
                return Texture{missing ? at1HalDeviceCreateTexture(device,&desc) : nullptr,at1HalTextureRelease};
            };
            const bool copy_exact=!known,copy_depth=!known || !known->float_known;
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
            known_depth=known;
            return true;
        }
    };
    std::shared_ptr<Seed> seed;
    std::vector<Action> actions;
    using WorldKey=std::pair<std::uint64_t,std::uint64_t>;
    std::map<WorldKey,World> world_nodes; // persistent identities, independent of draw ordinal
    using Effect=std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording>;
    std::map<WorldKey,Effect> authored_nodes;
    std::unordered_set<const DecodedTexture *> texture_keys;
    std::size_t bytes{}, texture_bytes{},import_bytes{};
    std::uint64_t canvas_bytes{};
    bool has_source_copy{};
    bool has_parts() const noexcept {return !world_nodes.empty() || !authored_nodes.empty();}
    std::size_t work_units() const noexcept override { return actions.size(); }
    bool moves_to(const MotionScene &) const noexcept override;
    bool record_to(const MotionScene &,::at1::scene_motion::Sample,At1HalEncoder,
        const ::at1::wgpu_scene::HeldSceneTarget &) const override;
    // Closed-interval evaluation also verifies the exact retained sources.
    // Presentation continues to call record_to with strict interior samples.
    unsigned record_ordered(const MotionScene &,::at1::scene_motion::Sample,
        std::span<const At1HalEncoder>,const ::at1::wgpu_scene::HeldSceneTarget &) const override;
    struct ChunkProof {
        std::span<const At1HalEncoder> following;
        unsigned used{};
    };
    bool record_sample(const MotionScene &,::at1::scene_motion::Sample,At1HalEncoder,
        const ::at1::wgpu_scene::HeldSceneTarget &,ChunkProof *chunks=nullptr) const;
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
        std::shared_ptr<MotionDepthClaim> depth_claim;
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
        unsigned command{}, fbp{}, fpsm{}, zbp{}, zpsm{}, flags{};
        unsigned color_reset{}, depth_reset{}, host_import{}, other_import{};
        unsigned full_solid{}, solid_alpha{}, solid_flags{}, solid_modes{};
    } motion_prefix_audit;
    int w = 0, h = 0;
    std::uint32_t logical_w = 0, logical_h = 0, scale = 0;
    bool widescreen = false;
    bool obsolete_extent = false;
    float x_scale = ::at1::camera::classic_x_scale;
    native_memory::Layout memory_layout{};
    std::uint64_t source_snapshot_bytes = 0;
    std::uint64_t id = 0;  // never reused, so a cached bind group can name the picture it samples
    At1HalTexture color = nullptr, depth = nullptr;
    At1HalTextureView color_view = nullptr, depth_view = nullptr;
    std::weak_ptr<const void> sealed_color;
    std::shared_ptr<SceneDepth> depth_owner;
    At1HalTexture source_snapshot = nullptr;
    At1HalTextureView source_snapshot_view = nullptr;
    At1HalBuffer view_buf = nullptr;
    void release_source_snapshot() {
        if (source_snapshot_view) at1HalTextureViewRelease(std::exchange(source_snapshot_view,nullptr));
        if (source_snapshot) memlog::del_texture(std::exchange(source_snapshot,nullptr));
        g_scene_shadow_bytes-=std::exchange(source_snapshot_bytes,0);
    }
    ~Gen() {
        release_source_snapshot();
        if (view_buf) memlog::del_buffer(view_buf);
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

struct LOp {
    enum Kind { Draw, World, WorldUv, Copy, SourceCopy, TextureFreeze, SourceWrite, SceneSeal, SceneFork, SurfaceResize, SurfaceRestore, SceneCanvas, Authored, Absorbed, MemoryImport, TitleWhole } kind = Draw;
    std::uint32_t after = 0;
    Gen *g = nullptr, *src = nullptr;
    native_memory::Layout memory_layout{};
    std::uint64_t picture{}, picture_layout{}; // only SceneSeal, before scene_extent
    std::uint64_t motion_epoch{};
    std::optional<std::array<std::uint8_t,4>> motion_clear; // full RGBA + Z=0 overwrite
    std::uint32_t title_coat{UINT32_MAX};
    TitleLayer title_layer{};
    NativeEffect native_effect{}; // independent of feedback/retained-bank source
    std::uint64_t native_effect_frame = 0;
    std::uint32_t param = 0, x = 0, run_first = 0, run_count = 0;
    bool motion_marked = false, motion_owner_written = false;
    bool motion_seed = false;
    bool motion_reset_color = false, motion_reset_z = false; // complete original solid coverage
    bool motion_full_solid = false; // bounded audit of ABE/coverage, not overwrite authority
    bool resident_copy = false; // transfer already recorded into this exact writable attachment
    bool motion_host_import = false; // source DMA, not local feedback or address-only coverage
    bool ui_canvas = false; // authored color-only ink, independent of packed source memory
    std::uint32_t rect[4] = {};
    bool clear = false;
    bool src_frozen = false;
    bool destination_snapshot = false;
    bool copy_color = true, copy_exact_depth = false; // Copy only; independent destination planes
    bool snapshot_triangle = false; // Copy for one ordinary, unrelocated composition triangle
    bool backdrop = false, clear_color = false, clear_depth = false;
    bool storage_depth = false, strip_mirror = false, native_effect_only = false, texture_seal = false;
    // Nonzero pitch certifies a full CT16 texture disjoint from this op's
    // associated canonical raster writes. Zero after any prior relocation.
    std::array<std::uint32_t,3> strip_source{}; // TBP, TBW, TW/TH
    At1HalBuffer pixels = nullptr;
    At1HalBindGroup canvas_group = nullptr;
    At1HalTexture canvas_scratch = nullptr;
    std::shared_ptr<const native_memory::Coverage> memory_coverage;
    std::shared_ptr<WorldInstance> world;
    std::shared_ptr<scene_source::WorldUvValue> world_uv;
    std::shared_ptr<const SceneSurfaceValue> surface;
};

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
    std::vector<native_image::TextureLease> native_images;
    std::vector<Run> runs;
    std::vector<LOp> ops;
    struct WorldResource {
        std::shared_ptr<const WorldMesh> mesh;
    };
    struct WorldResourceKey {
        std::uint64_t lifetime{},resource{},variant{};
        auto operator<=>(const WorldResourceKey &) const = default;
    };
    std::map<WorldResourceKey,WorldResource> world_resources;
    struct WorldState {
        std::uint64_t resource{};
        WorldDrawParameters state;WorldParameters uniform;
        WorldModelUniform program_state;WorldParameters program_uniform;
        std::shared_ptr<WorldMaterial> material;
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
        std::array<std::uint32_t,4> rect{};
        std::uint64_t generation{};
        auto operator<=>(const WorldImageKey &) const = default;
    };
    std::map<WorldImageKey,std::weak_ptr<const WorldImage>> world_images;
    WorldImageKey world_image_cursor{};
    SceneBuffer world_sample_pose_page;
    struct AuthoredWork {
        std::shared_ptr<const void> owned;
        RecordSceneWork record;
        std::shared_ptr<const ::at1::effect_author::Group> motion;
        std::uint64_t motion_layout{};
        std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording> resident;
    };
    std::vector<AuthoredWork> authored;
    using TitleCompositor=::at1::wgpu_scene::RGB24Compositor;
    std::vector<::at1::wgpu_scene::RGB24WholeLayer> title_coats;
    std::vector<std::unique_ptr<TitleCompositor::SceneRecording>> title_recordings;
    TitleCompositor title_compositor;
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
        At1HalQueue queue{};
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
            std::uint64_t bytes() const noexcept { return storage ? std::uint64_t(width)*height*12 : 0; }
        };
        std::array<Slot,3> slots;
        At1HalDevice device{};
    } motion_seeds;
    struct MotionDepthPool {
        struct Slot {
            MotionDepthTexture storage;
            bool handed_off{};
            std::uint32_t width{},height{};
            bool reusable() const noexcept { return handed_off && storage.use_count()==1; }
            std::uint64_t bytes() const noexcept { return storage ? std::uint64_t(width)*height*4 : 0; }
        };
        std::array<Slot,6> slots;
        At1HalDevice device{};
    } motion_depths;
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
    std::uint64_t fringe_lifetime = 1;
    bool fringe_prepared = false;
    std::uint64_t render_gen = 1;
    At1HalBuffer vbuf = nullptr, sbuf = nullptr, dummy_buf = nullptr;
    At1HalBuffer scene_arena = nullptr;
    std::uint64_t vcap = 0, scap = 0;
    At1HalTexture dummy_tex = nullptr, dummy_depth = nullptr;
    At1HalTextureView dummy_view = nullptr, dummy_depth_view = nullptr;
    std::uint64_t cap_bytes = 768ull << 20;
} LV;

native_memory::Bridge native_memory_bridge;
SurfaceResampler surface_resampler;
TextureDecoder native_texture_decoder;


struct Scene {
    bool on = false, valid = false, depth = false, widescreen = false;
    std::uint32_t width = 0, height = 0, logical_w = 0, logical_h = 0;
    float x_scale = ::at1::camera::classic_x_scale;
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
std::map<std::array<std::uint64_t,4>,DeferredScene> native_targets;
std::array<std::uint64_t,4> target_key(std::uint64_t resource,unsigned bp,unsigned bw,unsigned psm) {
    // Address placement is only a key for an unmigrated author. Native
    // surfaces retain one value across source layout and bank changes.
    return resource ? std::array<std::uint64_t,4>{resource,0,0,0} :
        std::array<std::uint64_t,4>{0,bp,bw,psm};
}
std::array<SceneSurfaceBinding,2> source_surfaces;
// A drawable extent is host presentation state. Changing it cannot retire
// an authored surface before the next writer publishes its replacement.
std::unordered_map<std::uint64_t,SceneColorRead> source_color_reads;
std::unordered_map<std::uint64_t,Gen*> resizing_surfaces;
// Borrow the retained owners in the original order. Callers may update a
// bank, but do not insert or erase targets during the traversal.
struct RetainedScenes {
    struct Sentinel {};
    struct Iterator {
        decltype(native_targets)::iterator target;
        unsigned primary{};
        DeferredScene *operator*() const {
            return primary == 0 ? &SD : primary == 1 ? &SD2 : &target->second;
        }
        Iterator &operator++() {
            if (primary < 2) ++primary;
            else ++target;
            return *this;
        }
        bool operator!=(Sentinel) const { return primary < 2 || target != native_targets.end(); }
    };
    Iterator begin() const { return {native_targets.begin()}; }
    Sentinel end() const { return {}; }
};
RetainedScenes retained_scenes() { return {}; }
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
            (SC.gen->depth_owner->resource ||
             (same_depth_layout(*bank,SC.fbw,SC.zbp,SC.zpsm) && bank->depth_pages==SC.depth_pages)))
            bank->depth=true;
}

// Native resources have independent color/depth identities. Only a remaining
// address consumer can observe physical aliasing with another attachment.
void invalidate_alias_targets(bool color,bool depth) {
    const auto &writer=*SC.gen;
    const auto depth_resource=writer.depth_owner ? writer.depth_owner->resource : 0;
    const auto written=(color ? SC.color_pages : Pg{})|(depth ? SC.depth_pages : Pg{});
    for(auto *bank:retained_scenes()) if(bank->owned() && bank->gen.get()!=&writer) {
        const auto &other=*bank->gen;
        if(writer.color_resource && depth_resource && other.color_resource &&
           other.depth_owner && other.depth_owner->resource) {
            if(color && other.color_resource==writer.color_resource) bank->invalidate();
            else if(depth && other.depth_owner->resource==depth_resource &&
                    other.depth_owner!=writer.depth_owner) bank->depth=false;
        } else if((bank->color_pages&written).any()) bank->invalidate();
        else if((bank->depth_pages&written).any() && other.depth_owner!=writer.depth_owner) bank->depth=false;
    }
}

// Handles index the still-mutable scene recording; the original values stay
// in LV. Each handle describes only the compatible shifted alternative.
constexpr std::size_t kNoPortraitField = std::size_t(-1);
constexpr float portrait_shift(at1::hud_packets::Family side,unsigned width,float scale) {
    const auto inset=static_cast<float>(::at1::camera::project_x(0,width,scale));
    if (side==at1::hud_packets::Family::portrait_left) return -inset;
    if (side==at1::hud_packets::Family::portrait_right) return inset;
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
        SC.x_scale<::at1::camera::classic_x_scale &&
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
        SC.x_scale<::at1::camera::classic_x_scale &&
        hud_packets::portrait_family(source.family) && hud_packets::valid(source, hud_packets::bank_bytes) &&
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

// The source-ownership and display locks are held by both callers.
bool scene_portrait_commit(const PortraitGroup &g) {
    using namespace at1;
    const auto &source = g.source;
    if (!g.count || g.count != source.reserved / 2 || g.recording != scene_portraits.recording ||
        !hud_packets::enabled.load(std::memory_order_relaxed) || source.epoch != hud_packets::epoch.load(std::memory_order_relaxed) ||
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
            h.run >= draw.run_first && h.run - draw.run_first < draw.run_count && h.vertex >= run.first_vertex &&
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
    const auto side=source.family==hud_packets::Family::portrait_left ? 1u : 2u;
    auto &generation=*LV.ops[g.pieces[0].draw].g;
    generation.portrait_paint[side-1]={{source.portrait.invocation,source.frame,source.epoch,side},source.display};
    for (unsigned i = 0; i < g.count; ++i) {
        const auto &h = g.pieces[i];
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
        std::scoped_lock lock(hud_packets::mutex,window_ui::display_mutex);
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
    std::scoped_lock lock(hud_packets::mutex,window_ui::display_mutex);
    if (!hud_packets::enabled.load(std::memory_order_relaxed) ||
        hud_packets::epoch.load(std::memory_order_relaxed)!=link.epoch)return false;
    const auto &paint=SC.gen->portrait_paint[link.side-1];
    if (paint.link==link && window_ui::same_display(paint.display,window_ui::current_display))return true;
    const auto family=link.side==1 ? hud_packets::Family::portrait_left : hud_packets::Family::portrait_right;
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

struct SceneTransferBatch {
    std::shared_ptr<native_memory::Coverage> coverage;
    bool active = false,host_bytes=true;
    void clear() {active=false;host_bytes=true;coverage.reset();}
} scene_transfers;

LOp &push_op(LOp::Kind kind, Gen *g) {
    LV.ops.emplace_back();
    LOp &o = LV.ops.back();
    o.kind = kind;
    o.after = LV.at;
    o.g = g;
    if (LV.motion_capture) o.motion_epoch = LV.motion_epoch;
    if (g) o.memory_layout = g->memory_layout;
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
    if (depth && revision<UINT64_MAX) { ++revision; owner.motion_import={}; owner.motion_live_claims=0; }
    if (revision==UINT64_MAX) {
        g.motion_refusal="motion-depth-revision-exhausted";
        g.motion.reset();
        return false;
    }
    if (g.motion) {
        g.motion->depth_revision=revision;
        if (auto &claim=g.motion->depth_claim) {
            if (claim->revision!=revision) {
                claim->revision=revision;
                claim->frozen.reset();
            }
            owner.motion_live_claims|=1u<<claim->slot;
        }
    }
    return true;
}

bool motion_has_parts(const Gen::MotionHistory &h) noexcept {
    return !h.parts.empty() || (h.native && h.native->has_parts());
}

void motion_track_depth(Gen &g) noexcept try {
    if (!g.depth_owner || !g.motion || g.motion->depth_claim || !motion_has_parts(*g.motion)) return;
    auto &h=*g.motion;
    auto &z=*g.depth_owner;
    if (h.epoch!=LV.motion_epoch || h.depth_revision!=z.motion_revision) return;
    for (unsigned i=0;i<z.motion_claims.size();++i) if (z.motion_claims[i].expired()) {
        h.depth_claim=std::make_shared<MotionDepthClaim>(MotionDepthClaim{h.epoch,h.depth_revision,{},i});
        z.motion_claims[i]=h.depth_claim;
        z.motion_live_claims|=1u<<i;
        return;
    }
} catch (const std::bad_alloc &) {} // a later seal must still have the live revision

MotionDepthTexture motion_copy_depth(At1HalEncoder encoder,const Gen &g) {
    constexpr std::uint64_t depth_budget=32u<<20;
    if (!g.depth || g.w<=0 || g.h<=0 || std::uint64_t(g.w)*g.h>depth_budget/4) return {};
    auto td=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.format=At1HalTextureFormat_Depth32Float;
    td.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopyDst|At1HalTextureUsage_TextureBinding;
    td.size={static_cast<std::uint32_t>(g.w),static_cast<std::uint32_t>(g.h),1};
    auto &pool=LV.motion_depths;
    if (pool.device!=LV.ctx.device) { pool={}; pool.device=LV.ctx.device; }
    SceneWork::MotionDepthPool::Slot *slot=nullptr;
    for (auto &candidate:pool.slots) {
        if (candidate.reusable() && candidate.width==td.size.width && candidate.height==td.size.height) {
            slot=&candidate; break;
        }
    }
    if (!slot) {
        std::uint64_t live_bytes=0;
        for (auto &candidate:pool.slots) {
            if (candidate.reusable()) candidate={};
            live_bytes+=candidate.bytes();
            if (!slot && !candidate.storage) slot=&candidate;
        }
        constexpr std::uint64_t pool_limit=128ull<<20;
        if (!slot || live_bytes+std::uint64_t(td.size.width)*td.size.height*4>pool_limit) return {};
        MotionDepthTexture fresh;
        if (!try_motion_allocation([&] {
            const auto texture=at1HalDeviceCreateTexture(LV.ctx.device,&td);
            if (texture) fresh=MotionDepthTexture(texture,at1HalTextureRelease);
            return bool(fresh);
        })) return {};
        *slot={std::move(fresh),false,td.size.width,td.size.height};
    }
    slot->handed_off=false;
    const auto result=slot->storage;
    auto source=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT, destination=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    source.texture=g.depth; destination.texture=result.get();
    source.aspect=destination.aspect=At1HalTextureAspect_DepthOnly;
    at1HalEncoderCopyTextureToTexture(encoder,&source,&destination,&td.size);
    return result;
}

// Encode before the first foreign physical write, never from the resulting
// depth at delayed scanout. Each endpoint owns a private float depth lease
// (MotionPresenter requires disjoint endpoints even at the same revision).
// Replay reconstructs exact integer Z from its seed and ordered writes.
template<class BeforeCopy=decltype([] {})>
void motion_before_z_write(At1HalEncoder enc,const LOp &op,bool spare,BeforeCopy before_copy={}) noexcept try {
    if (!spare || !LV.motion_capture || op.motion_epoch!=LV.motion_epoch || !op.g || !op.g->depth_owner) return;
    auto &g=*op.g;
    auto &z=*g.depth_owner;
    const auto *writing=g.motion ? g.motion->depth_claim.get() : nullptr;
    const auto foreign=z.motion_live_claims&~(writing ? 1u<<writing->slot : 0u);
    for (auto bits=foreign;bits;bits&=bits-1) {
        const auto claim=z.motion_claims[std::countr_zero(bits)].lock();
        if (!claim || claim->epoch!=op.motion_epoch ||
            claim->revision!=z.motion_revision || claim->frozen) continue;
        before_copy();
        claim->frozen=motion_copy_depth(enc,g);
        if (!claim->frozen) return;
    }
} catch (const std::bad_alloc &) {} // the old revision will then refuse at seal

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
    constexpr std::uint64_t seed_limit=96ull<<20;
    const auto pixels=std::uint64_t(replay.width)*replay.height;
    if (!pixels || pixels>seed_limit/12) return false;
    auto &pool=LV.motion_seeds;
    if (pool.device!=replay.device) { pool={}; pool.device=replay.device; }
    constexpr auto pool_limit=224ull<<20;
    SceneWork::MotionSeeds::Slot *slot=nullptr;
    for (auto &candidate:pool.slots) {
        if (candidate.reusable() && candidate.width==replay.width && candidate.height==replay.height) {
            slot=&candidate; break;
        }
    }
    if (!slot) {
        std::uint64_t live_bytes=0;
        for (auto &candidate:pool.slots) {
            if (candidate.reusable()) candidate={};
            live_bytes+=candidate.bytes();
            if (!slot && !candidate.storage) slot=&candidate;
        }
        if (!slot || live_bytes+pixels*12>pool_limit) return false;
    }
    auto seed=slot->storage ? slot->storage : std::make_shared<OrderedSceneFrame::Seed>();
    const auto &z=*g.depth_owner;
    const auto known=z.seed_depth_prefix.at({g.motion->epoch,g.motion->layout},z.motion_revision);
    const At1HalExtent3D extent{replay.width,replay.height,1};
    if(!seed->prepare(replay.device,extent,known)) return false;
    *slot={seed,false,replay.width,replay.height};
    copy_seed_plane(enc,g.color,seed->color,extent);
    if(seed->exact) copy_seed_plane(enc,z.integer,seed->exact,extent);
    if(seed->depth) copy_seed_plane(enc,g.depth,seed->depth,extent,At1HalTextureAspect_DepthOnly);
    seed->exact_z16=z.exact_float_view && z.z16_range;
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
    if (op.memory_layout.color) {
        g.motion_clean_color={};
        g.motion_alpha_from_mover |= op.memory_layout.fpsm!=1;
    }
    if (op.memory_layout.depth && g.depth_owner) g.depth_owner->motion_clean_z={};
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
        const auto &l=op.memory_layout;
        audit.fbp=l.fbp; audit.fpsm=l.fpsm; audit.zbp=l.zbp; audit.zpsm=l.zpsm;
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

void seal_motion(At1HalEncoder encoder,const LOp &op,bool spare_copy) noexcept try {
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
    const auto *claim=history ? history->depth_claim.get() : nullptr;
    const bool frozen=claim && claim->frozen && claim->epoch==op.motion_epoch && claim->revision==history->depth_revision;
    const bool current=history && g.depth_owner && history->depth_revision==g.depth_owner->motion_revision;
    const auto audit=[&](const char *result) {
        if (op.picture && LV.motion_audit==op.picture) {
            std::fprintf(stderr,"[motion-seal] frame=%llu result=%s world_nodes=%zu effects=%zu actions=%zu overwritten=%u seed=%u skipped_without_tape=%u depth_frozen=%u\n",
                static_cast<unsigned long long>(op.picture),result,
                history && history->native ? history->native->world_nodes.size() : 0,
                history && history->native ? history->native->authored_nodes.size() : 0,
                history && history->native ? history->native->actions.size() : 0,reseeded,
                unsigned(history && history->native && bool(history->native->seed)),no_history,unsigned(frozen));
            if (prefix.frontier || prefix.full_solid || prefix.host_import || prefix.other_import)
                std::fprintf(stderr,"[motion-prefix] frame=%llu first=%u fb=%x/%x z=%x/%x clean_color=%u clean_z=%u prior_alpha_from_mover=%u prior_tape=%u spare=%u reset_color=%u reset_z=%u import_h2l=%u import_other=%u full_solid=%u solid_alpha=%02x solid_flags=%x solid_modes=%x frontier=%s prior=%s seal=%s\n",
                    static_cast<unsigned long long>(op.picture),prefix.command,prefix.fbp,prefix.fpsm,prefix.zbp,prefix.zpsm,
                    prefix.flags&1u,(prefix.flags>>1)&1u,(prefix.flags>>2)&1u,(prefix.flags>>3)&1u,(prefix.flags>>4)&1u,
                    prefix.color_reset,prefix.depth_reset,prefix.host_import,prefix.other_import,prefix.full_solid,
                    prefix.solid_alpha,prefix.solid_flags,prefix.solid_modes,prefix.frontier ? prefix.frontier : "no-marked-draw",
                    prefix.previous_refusal ? prefix.previous_refusal : "none",result);
        }
    };
    const auto color=g.sealed_color.lock();
    const bool same_chart=op.motion_epoch==LV.motion_epoch && op.picture_layout==LV.motion_layout;
    if (op.texture_seal && previous_native && previous_color && previous_color==color && same_chart &&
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
    if (!op.texture_seal || !op.picture || !op.picture_layout || (!spare_copy && !frozen) ||
        !g.depth_owner || !g.depth || !history || !motion_has_parts(*history) ||
        op.motion_epoch!=LV.motion_epoch || history->epoch!=LV.motion_epoch || history->layout!=op.picture_layout ||
        (!current && !frozen)) {
        audit(!op.texture_seal ? "not-texture-seal" : !spare_copy && !frozen ? "queue-budget" : !op.motion_epoch ? "depth-or-non-gameplay" :
            !history ? g.motion_refusal : !g.depth_owner ? "unowned-motion-depth" :
            history->epoch!=LV.motion_epoch || op.motion_epoch!=LV.motion_epoch || history->layout!=op.picture_layout ? "stale-motion-layout" :
            !current && !frozen ? "shared-depth-before-seal" :
            g.motion_refusal);
        return;
    }
    if (!color) { audit("unowned-motion-color"); return; }
    // If the depth revision is still live, freeze it now as before. A moved
    // revision can only use the exact lease recorded at its own frontier.
    const auto depth=frozen ? claim->frozen : motion_copy_depth(encoder,g);
    if (!depth) { audit("depth-copy-budget"); return; }
    const auto target=scene::HeldSceneTarget::retain({op.picture_layout,std::uint32_t(g.w),std::uint32_t(g.h)},
        g.id,g.color,depth.get(),0xffffffu,g.x_scale);
    if (!target) { audit("target-retention"); return; }
    // Make the public target lease own the existing color COW token too.
    // Either canonical presentation or motion can outlive the other.
    struct Owner {
        std::shared_ptr<const void> color;
        MotionDepthTexture depth; // keep the pool slot leased as long as the view
        scene::HeldSceneTarget::Lease target;
    };
    auto owned=std::make_shared<const Owner>(Owner{color,depth,target});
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
    if (!motion_write(op,op.memory_layout.depth)) return;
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
        native.actions.emplace_back(OrderedSceneFrame::Authored{in,op.memory_layout.depth,work.resident});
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
        if (clear->target || !op.memory_layout.depth) return fail();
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

void make_depth(Gen &g,bool working_float=true) {
    if (g.depth_owner) return;
    auto owner = std::make_shared<SceneDepth>();
    At1HalTextureDescriptor td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<unsigned>(g.w),static_cast<unsigned>(g.h),1};
    td.mipLevelCount = td.sampleCount = 1;
    td.format = At1HalTextureFormat_Depth32Float;
    td.usage = At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopySrc;
    if (working_float) {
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
    exact.integer = memlog::new_texture(g_gpu.ctx->device,&td);
    if (exact.integer) exact.integer_view = at1HalTextureCreateView(exact.integer,nullptr);
    td.usage = At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopyDst;
    exact.snapshot = memlog::new_texture(g_gpu.ctx->device,&td);
    if (exact.snapshot) exact.snapshot_view = at1HalTextureCreateView(exact.snapshot,nullptr);
}

std::unique_ptr<Gen> make_gen(int w, int h, std::uint32_t logical_w = 0, std::uint32_t logical_h = 0,
                              bool depth = true, bool optional_color = false) {
    Context &c = *g_gpu.ctx;
    auto g = std::make_unique<Gen>();
    static std::uint64_t ids = 0;
    g->w = w, g->h = h, g->id = ++ids;
    g->logical_w = logical_w; g->logical_h = logical_h; g->scale = c.scale;
    // The pool contains only generations whose commands were encoded and
    // handed off. Even then, a detached plane may still supply source imports
    // or texture aliases through the bridge (including after a readback).
    // Transfer only unleased backing storage; all picture IDs, cached groups,
    // attachment layout and author history belong to the old generation.
    std::optional<std::vector<native_memory::NativePlane>> sources;
    for (auto &entry : LV.recycled) {
        if (!entry || !entry->sealed_color.expired() || entry->w != w || entry->h != h ||
            entry->logical_w != logical_w || entry->logical_h != logical_h || entry->scale != c.scale) continue;
        if (!sources) sources = native_memory_bridge.sources();
        if (std::any_of(sources->begin(), sources->end(), [&](const auto &source) {
            return source.color_view == entry->color_view;
        })) continue;
        auto spare = std::move(entry);
        g->color = std::exchange(spare->color, nullptr);
        g->color_view = std::exchange(spare->color_view, nullptr);
        g->view_buf = std::exchange(spare->view_buf, nullptr);
        if (depth && spare->depth_owner && spare->depth_owner.use_count() == 1 &&
            std::none_of(sources->begin(), sources->end(), [&](const auto &source) {
                return source.depth_view == spare->depth_owner->integer_view;
            })) {
            g->depth_owner = std::move(spare->depth_owner);
            g->depth = g->depth_owner->texture;
            g->depth_view = g->depth_owner->view;
        }
        break;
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
            g->color = memlog::new_texture(c.device, &td);
            if (g->color) g->color_view = at1HalTextureCreateView(g->color, nullptr);
        }
        if (!g->color_view) return false;
        if (depth && !g->depth_owner) make_depth(*g);
        if (depth && (!g->depth || !g->depth_view)) return false;
        if (!g->view_buf) {
            g->view_buf = make_buffer(c, 16, At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst);
            if (g->view_buf) {
                const float wh[4] = {static_cast<float>(logical_w ? logical_w : w), static_cast<float>(logical_h ? logical_h : h),
                                     logical_w ? static_cast<float>(h) : 0.0f, logical_w ? static_cast<float>(c.scale * c.scale) : 0.0f};
                at1HalQueueWriteBuffer(c.queue, g->view_buf, 0, wh, sizeof wh);
            }
        }
        return g->view_buf != nullptr;
    };
    if (optional_color) {
        const bool ready = create();
        if (!ready) return {};
    } else if (!create()) return {};
    return g;
}

// A present owns color, not the working depth plane. Preserve color only when
// a later writer needs its previous contents; a complete opening clear needs
// no copy. Recorded operations retain the old Gen and their original views.
Gen *writable_scene(Gen *old, bool discard_color = false) try {
    if (!old || old->sealed_color.expired()) {
        if (old && discard_color) {old->dialogue_paint={};pointer_color_revoke(*old);}
        return old;
    }
    std::unique_ptr<Gen> *owner = SC.gen.get() == old ? &SC.gen : nullptr;
    if (!owner) for (auto *bank : retained_scenes())
        if (bank->gen.get() == old) { owner = &bank->gen; break; }
    if (!owner) return nullptr;
    LV.retired.reserve(LV.retired.size()+1);
    if (!discard_color) LV.ops.reserve(LV.ops.size()+1);
    auto next = make_gen(old->w,old->h,old->logical_w,old->logical_h,false,true);
    if (!next || !next->color || !next->color_view || !next->view_buf) return nullptr;
    // Source presentation never samples depth. Sharing this still-working
    // plane preserves partial writes without another full-frame transfer.
    next->depth = old->depth;
    next->depth_view = old->depth_view;
    next->depth_owner = old->depth_owner;
    next->widescreen = old->widescreen;
    next->x_scale = old->x_scale;
    next->memory_layout = old->memory_layout;
    next->color_resource = old->color_resource;
    auto *result = next.get();
    if (!discard_color) {
        next->encounter_field=old->encounter_field;
        next->pointer_roster=old->pointer_roster;
        next->pointer_write_frame=old->pointer_write_frame;
        // A preserving fork can serve only a depth writer. Its copied color
        // keeps the immutable input payload even after the source ring moves on.
        if (old->pointer_geometry) try {
            auto geometry=std::make_shared<desktop_input::PresentedGeometry>(*old->pointer_geometry);
            geometry->image=next->id;
            next->pointer_geometry=std::move(geometry);
        } catch (const std::bad_alloc &) {} // optional input cannot refuse a canonical draw
        push_op(LOp::SceneFork,result).src = old;
    }
    LV.retired.push_back(std::move(*owner));
    *owner = std::move(next);
    return result;
} catch (const std::bad_alloc &) { return nullptr; }

bool create_shadow(SceneShadow &shadow,int width,int height) {
    At1HalTextureDescriptor td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.format = At1HalTextureFormat_RGBA8Unorm;
    td.usage = At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopyDst;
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

NativeImportPlan plan_native_import(const native_memory::Layout &layout,const native_memory::Coverage *coverage) {
    using native_memory::ImportRect;
    const ImportRect full{0,0,layout.width,layout.height};
    auto color_layout=layout,z_layout=layout;
    color_layout.depth=false; z_layout.color=false;
    const auto color=layout.color ? (coverage ? coverage->import_rect(color_layout) : full) : ImportRect{};
    const auto depth=layout.depth ? (coverage ? coverage->import_rect(z_layout) : full) : ImportRect{};
    const auto area=NativeImportPlan::area;
    auto extent=area(color) ? color : depth;
    if(area(color) && area(depth)) {
        const auto right=std::max(color.x+color.width,depth.x+depth.width);
        const auto bottom=std::max(color.y+color.height,depth.y+depth.height);
        extent.x=std::min(color.x,depth.x); extent.y=std::min(color.y,depth.y);
        extent.width=right-extent.x; extent.height=bottom-extent.y;
    }
    // Full packed words supply every color lane. Sub-word Z formats
    // still preserve the upper bits of the exact native depth plane.
    return {color,depth,extent,coverage && area(color) && coverage->partial_words(),
        coverage && area(depth) && (coverage->partial_words() || layout.zpsm!=0x30u)};
}

// One ordered hardware encoding of a sparse native import. Only the caller
// owns the surrounding pass, publication, and the packed-memory generation:
// a real source supplies current VRAM, a replay its exact retained snapshot.
bool record_native_import(At1HalEncoder enc,Gen &g,At1HalTexture color,At1HalTextureView color_view,
                          At1HalTextureView depth_view,At1HalBuffer packed,const native_memory::Layout &layout,
                          const native_memory::Coverage *coverage,const NativeImportPlan &plan,
                          const SceneShadow *shadow=nullptr) {
    using native_memory::ImportRect;
    auto &z=*g.depth_owner;
    if(plan.copy_color && !shadow && !(shadow=scene_shadow(g))) return false;
    const auto copy=[&](At1HalTexture src,At1HalTexture dst,ImportRect box) {
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture=src;to.texture=dst;from.origin=to.origin={box.x,box.y,0};
        const At1HalExtent3D size{box.width,box.height,1};
        at1HalEncoderCopyTextureToTexture(enc,&from,&to,&size);
    };
    if(plan.copy_color)copy(color,shadow->texture,plan.color);
    if(plan.copy_depth)copy(z.integer,z.snapshot,plan.depth);
    native_memory_bridge.import_surface(enc,LV.ctx.queue,packed,LV.ctx.tables,layout,color_view,z.integer_view,
        plan.copy_color ? shadow->view : LV.dummy_view,z.snapshot_view,coverage,plan.extent);
    if(NativeImportPlan::area(plan.depth)) {
        auto depth_layout=layout;
        depth_layout.color=false;
        native_memory_bridge.import_float_depth(enc,LV.ctx.queue,LV.ctx.tables,
            depth_layout,z.integer_view,depth_view,coverage,plan.depth);
    }
    return true;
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
    make_depth(*planes,false); // the float plane belongs to the exclusive output
    auto shadow=std::make_unique<SceneShadow>();
    if (!create_shadow(*shadow,width,height)) return nullptr;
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
    if (SC.gen) SC.gen->dialogue_paint={};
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
    return p;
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

unsigned scene_static_sprite_scale(const std::uint32_t *s, const std::uint32_t *r, bool replacement,
                                   const Pg &writes, std::array<std::uint32_t,2> &bounds) {
    if (replacement || !(r[1]&hw::kSceneStaticSprite)) return 0;
    const unsigned scale=native_sprite_sampling::unit_texel_centers(s,r,bounds) ? 1u :
        native_sprite_sampling::doubled_point_texel_centers(s,r,bounds) ? 2u : 0u;
    if (!scale) return 0;
    Rect footprint;
    footprint.add(bounds[0]&65535u,bounds[1]&65535u,bounds[0]>>16,bounds[1]>>16);
    return (scene_pages(s[12],s[13],s[14],footprint)&writes).any() ? 0u : scale;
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

bool scene_replacement_payload(std::span<const std::uint32_t> h, std::uint32_t end) {
    if (h.size() != 8) return false;
    if (h[7] == kOwnedRgba || h[7] == kOwnedFmvRgba) {
        const bool full=h[1]==640 && h[2]==448;
        const bool half=h[7]==kOwnedFmvRgba && h[1]==320 && h[2]==224;
        return (full || half) && !h[3] && !h[4] && h[5]==h[1] && h[6]==h[2] &&
               h[0]<=end && h[1]*h[2]<=end-h[0];
    }
    const auto format = h[7] & ~256u;
    if (format < 1 || format > 5 || !h[1] || !h[2] ||
        h[1]>8192 || h[2]>8192 || !h[5] || !h[6] ||
        h[1]%h[5] || h[2]%h[6] || h[3]>2047 || h[4]>2047 || h[0]>end) return false;
    const std::uint64_t words = format >= 4 ? std::uint64_t(h[1])*h[2] :
        std::uint64_t((h[1]+3)/4)*((h[2]+3)/4)*(format == 1 ? 2 : 4);
    return words <= end-h[0];
}

// A compatible source view samples its native image directly. Other aliases
// use the typed decoder at the same ordered source boundary.
Gen *scene_native_source(const std::uint32_t *s, bool replacement,std::uint64_t resource=0) {
    if(replacement || !(s[0]&2u) || (s[14]!=0 && s[14]!=1 && s[14]!=2 && s[14]!=0x0au &&
       s[14]!=0x30u && s[14]!=0x31u && s[14]!=0x32u && s[14]!=0x3au)) return nullptr;
    const auto matches=[&](std::uint32_t bp,std::uint32_t bw,std::uint32_t psm,Gen *g) {
        const bool format=psm==s[14] || ((psm&~1u)==(s[14]&~1u) && (psm&15u)<=1u);
        return g && g->color_view && format &&
            (resource ? g->color_resource==resource : bp==s[12] && bw==s[13]);
    };
    if(SC.valid && matches(SC.fbp,SC.fbw,SC.fpsm,SC.gen.get())) return SC.gen.get();
    for(const auto *bank:retained_scenes())
        if(bank->owned() && matches(bank->fbp,bank->fbw,bank->fpsm,bank->gen.get())) return bank->gen.get();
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

std::int32_t scene_feedback_shift(std::int32_t delta16, std::uint32_t physical, std::uint32_t logical,
                                  float x_scale = 1.0f) {
    const double num = double(delta16)*physical*x_scale;
    return static_cast<std::int32_t>(std::floor(num/(double(logical)*16) + 0.5));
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
    offset[0]=scene_feedback_shift(static_cast<std::int32_t>(dx),SC.width,SC.logical_w,SC.x_scale);
    offset[1]=scene_feedback_shift(static_cast<std::int32_t>(dy),SC.height,SC.logical_h);
    return true;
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
    return scene_feedback_phase(dx,SC.width,SC.logical_w,offset[0],phase[0],SC.x_scale) &&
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
    g_gpu.scene_canvas_layout = make_layout(ctx, {src, dst});
    if (!g_gpu.scene_canvas_layout) return;

    const At1HalBindGroupLayout groups[] = {ctx.layout, g_gpu.scene_canvas_layout};
    auto layout_desc = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.bindGroupLayoutCount = std::size(groups);
    layout_desc.bindGroupLayouts = groups;
    const auto layout = at1HalDeviceCreatePipelineLayout(ctx.device, &layout_desc);
    auto mod_desc = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    mod_desc.code = sv(ctx.source_memory_shader);
    const auto module = ctx.startup_source_module ? ctx.startup_source_module :
        at1HalCompileShader(ctx.device, &mod_desc);
    if (layout && module) {
        auto desc = AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        desc.layout = layout;
        desc.compute.module = module;
        desc.compute.entryPoint = sv("pc_scene_canvas");
        auto scale = AT1_HAL_CONSTANT_ENTRY_INIT;
        scale.key = sv("SCALE");
        scale.value = ctx.scale;
        desc.compute.constantCount = 1;
        desc.compute.constants = &scale;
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
    if (!ctx.startup_source_module) at1HalShaderModuleRelease(module);
}

// Optional cold-key replay uses the material key and vertex path recorded
// in the frame trace. Bare keys retain the ordinary GS path.
static bool warm_pipeline_key(std::uint32_t key, Look &l, bool &depth_only, bool &alpha_only) {
    l.ok=true;
    l.blend=(key&1u)!=0;
    l.src=(key>>1)&7u; l.dst=(key>>4)&7u; l.op=(key>>7)&3u;
    l.ztest=(key>>9)&3u; l.zwrite=(key&(1u<<11))!=0;
    l.mask=(key>>12)&15u; l.two_pass=(key&(1u<<16))!=0;
    depth_only=(key&(1u<<17))!=0; alpha_only=(key&(1u<<18))!=0;
    l.premul=(key>>20)&3u; l.fix=(key&(1u<<22))!=0;
    l.scene_rgba8=(key&(1u<<23))!=0; l.pabe_pass=(key>>24)&3u;
    l.gs_source_over=(key&(1u<<26))!=0; l.storage_depth=(key&(1u<<27))!=0;
    l.sloped_depth=(key&(1u<<28))!=0; l.native_compose=(key&(1u<<29))!=0;
    l.fused_afail=(key&(1u<<30))!=0;
    l.hardware_z=(key&(1u<<31))!=0;
    return l.src<=kInvConst && l.dst<=kInvConst && l.op<=2 && l.ztest<=2 && l.premul<=2 &&
        (!l.hardware_z || (l.native_compose && (l.sloped_depth || !l.zwrite) && l.ztest && !l.storage_depth &&
                          !l.pabe_pass && !l.gs_source_over && !alpha_only)) &&
        (!l.fused_afail || (l.native_compose && l.zwrite && l.ztest && !l.two_pass && !l.storage_depth &&
                           !l.pabe_pass && !l.gs_source_over && !depth_only && !alpha_only)) &&
        l.pabe_pass<=2 && !(depth_only && alpha_only) && pipe_key(l,depth_only,alpha_only)==key;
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
    enum class DepthPlane { Flat, Sloped };
    struct Material {
        Blend blend; Source source; Depth depth;
        WriteZ write = WriteZ::Masked;
        DepthPlane plane = DepthPlane::Flat;
        WorldPath path = WorldPath::none;
        bool attachment_blend = false;
    };
    static constexpr Material profile[] = {
        {Blend::SourceOver, Source::Stock, Depth::Always},
        {Blend::SourceOver, Source::Rgba8, Depth::Always},
        {Blend::SourceOver, Source::SnapshotRgba8, Depth::Always},
        {Blend::AddSource, Source::Stock, Depth::Always},
        {.blend=Blend::AddSource, .source=Source::Stock, .depth=Depth::Always, .attachment_blend=true}, // boot logo
        {Blend::AddFix, Source::Stock, Depth::GreaterEqual},      // EE 30529
        {Blend::ReverseSource, Source::Stock, Depth::GreaterEqual}, // DX12 admit 24502
        {Blend::Opaque, Source::Stock, Depth::Always, WriteZ::Always},
        {Blend::Opaque, Source::Rgba8, Depth::Always, WriteZ::Always}, // stock AVAN
        {Blend::SourceOver, Source::Stock, Depth::Always, WriteZ::Always}, // new-game exit
        {Blend::SourceOver, Source::Rgba8, Depth::Always, WriteZ::Always}, // native canvas on CT24 before OP01
        {Blend::SourceOver, Source::Stock, Depth::GreaterEqual, WriteZ::AlphaFailDepthOnly},
        {Blend::ReverseFix, Source::Stock, Depth::GreaterEqual}, // FIX subtractive material; live DX12 cold miss
        {Blend::AddSource, Source::LocalizedTitleRgba8, Depth::Always}, // first localized title sprite
        // First sloped CT24 draws at the campaign transitions (DX12).
        {Blend::SourceOver, Source::Stock, Depth::Always, WriteZ::Masked, DepthPlane::Sloped},
        {Blend::SourceOver, Source::Stock, Depth::GreaterEqual, WriteZ::AlphaFailDepthOnly, DepthPlane::Sloped},
        // Viola's first World draw needs both the color and depth passes.
        {Blend::SourceOver, Source::Stock, Depth::GreaterEqual, WriteZ::AlphaFailDepthOnly, DepthPlane::Sloped, WorldPath::field},
    };
    struct Job { Look look; bool depth_only, alpha_only; WorldPath path; std::uint32_t key; };
    constexpr std::size_t profile_capacity=std::size(profile)*3+32;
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
        std::fprintf(stderr, "[hw-world-pipeline-startup] world_path=%s key=0x%08x result=%s\n",
                     pipeline_path_names[static_cast<unsigned>(job.path)], job.key, ready ? "ready" : "failed");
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
        look.sloped_depth = m.plane == DepthPlane::Sloped;
        if (m.attachment_blend) {
            if (native_attachment_blend(setup, look)) add(look, m.path, false);
            continue;
        }
        if (m.source == Source::SnapshotRgba8) use_gs_source_over(look);
        add(look, m.path, false);
        if (look.two_pass) add(look, m.path, true);
        if (m.blend == Blend::AddSource && m.source == Source::Stock) {
            look.storage_depth = true;
            add(look, m.path, false);
        }
    }
    if (const auto *extra=std::getenv("AT1_RENDER_WARM_KEYS")) {
        std::string_view keys(extra);
        unsigned remaining=32;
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
            std::uint32_t key{};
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
    LV.last_shadow=nullptr;
    LV.shadows.clear();
    release_idle_source_snapshots();
    LV.replay_scratch={};
    LV.world_sample_pose_page.reset();
    LV.world_images.clear();LV.world_image_cursor={};
    LV.ctx = ctx;
    // The production startup owner keeps the borrowed module alive through
    // this call; never leave its handle or address-table span in live state.
    LV.ctx.startup_source_module=nullptr;
    LV.ctx.startup_swizzle={};
    g_gpu.ctx = &LV.ctx;
    // Integer Z is a second native color attachment on every material draw.
    if (!build_layouts(ctx)) return false;
    if (!native_memory_bridge.initialize(ctx.device)) return false;
    const auto build_depth_sync=[&](bool direct) {
        const bool prepared=native_memory_bridge.build_depth_sync(direct);
        if (prepared) return true;
        native_memory_bridge.discard_depth_sync(direct);
        return false;
    };
    const auto *force_snapshot=std::getenv("AT1_AUTHORED_DEPTH_SNAPSHOT_QA");
    const bool allow_direct=!(force_snapshot && std::string_view(force_snapshot)=="1");
    if (!(allow_direct && build_depth_sync(true)) && !build_depth_sync(false)) return false;
    std::vector<std::uint32_t> local_tables;
    auto import_tables=ctx.startup_swizzle;
    if (import_tables.empty()) {
        ps2::gs::swizzle_tables(local_tables);
        import_tables=local_tables;
    }
    if (!native_texture_decoder.init(ctx.device,ctx.vram,ctx.tables,ctx.clut,ctx.scale,import_tables,ctx.discrete_adapter)) return false;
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

bool scene_init(Context &ctx) {
    if (!init_scene(ctx)) return false;
    // A DXC compiler belongs to its creation thread. Same-device batch
    // creation is only opted into by the Vulkan startup owner.
    const bool parallel = ctx.parallel_material_startup && std::thread::hardware_concurrency() >= 4 &&
        os::env("AT1_SERIAL_MATERIAL_STARTUP") != "1";
    prepare_scene_pipelines(parallel);
    if (field_capture_enabled()) {
        // Source 7414 first uses this ordinary field route. Prepare its
        // fixed capture and direct-resolve variants on the device owner;
        // there is no draw, upload, submission or presentation to warm.
        const auto start=std::chrono::steady_clock::now();
        const bool capture=field_pipelines_ok();
        const bool direct=capture && field_direct_ok();
        const bool world=direct && prepare_world_field_gather();
        const bool world_clear=world && prepare_world_field_clear();
        // Optional preparation must not swallow the normal live attempt.
        if (!capture) g_gpu.field_pipeline_attempted=false;
        if (!direct) g_gpu.field_direct_attempted=false;
        std::fprintf(stderr,"[hw-field-startup] capture=%u direct=%u world=%u world_clear=%u ms=%.3f\n",
            unsigned(capture),unsigned(direct),unsigned(world),unsigned(world_clear),
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }
    return true;
}


static void scene_reset_work() {
    using namespace live;
    scene_refuse("no full clear");
    SC.triangles = SC.rgba8_draws = SC.sprites = SC.canvases = SC.ct16_effects = 0;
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

void scene_reset(bool source_replaced) {
    scene_dialogue_retire();
    authored_scene::invalidate_layout();
    live::reset_motion_proof();
    if(source_replaced) {
        live::source_color_reads.clear();
        live::native_memory_bridge.forget_sources();
        live::LV.world_resources.clear();live::LV.world_states.clear();
        live::LV.world_images.clear();live::LV.world_image_cursor={};
        live::world_material_buffers.clear();live::world_material_cursor={};live::world_material_device=nullptr;
        live::LV.world_sample_pose_page.reset();
        world_field_params.reset();
        live::world_parameters.reset();
        live::world_camera_leases={};live::next_world_camera=0;live::world_cameras.reset();
        live::world_models.reset();live::field_model_parameters={};
        for(auto &arena:live::world_uv_values)arena.reset();
        live::world_uv_operations.reset();
        live::world_uv_literals.clear();live::world_uv_literal_cursor={};
    }
    live::scene_party.discard();
    live::scene_portrait_discard(live::PortraitDiscard::All);
    live::scene_transfers.clear();
    live::SC.completed_aprons.clear();
    for (auto *scene : live::retained_scenes()) scene->invalidate();
    live::SC.last_wide_source = 0;
    live::SC.last_classic_title = 0;
    live::SC.last_classic_gameplay = 0;
    live::SC.classic_raster_source = false;
    scene_reset_work();
}


static void scene_retain_work(bool reusable, bool awaiting_source = false, bool classic_gameplay = false,
                              live::DeferredScene *preferred = nullptr) {
    using namespace live;
    (void)preferred;
    auto *slot = &native_targets[target_key(SC.gen ? SC.gen->color_resource : 0,SC.fbp,SC.fbw,SC.fpsm)];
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
    slot->awaiting_source = awaiting_source || (reusable && !SC.boundary);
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
                                                  bool needs_depth,bool require_current_wide_chart=true,
                                                  std::uint64_t resource=0,std::uint64_t depth_resource=0) {
    using namespace live;
    // Target-bound authored effects only name GS buffers. A different chart
    // must not switch the working attachment before the effect is admitted.
    // Ordinary batches qualify the requested chart, not the current one.
    if ((require_current_wide_chart && !SC.widescreen) || SC.selection || LV.fringe_prepared || LV.cursor) return nullptr;
    DeferredScene *target=nullptr;
    for (auto *bank:retained_scenes()) {
        if (!bank->owned() || !bank->gen ||
            (resource ? bank->gen->color_resource!=resource :
             color!=SceneColorTarget{bank->fbp,bank->fbw,bank->fpsm}) ||
            bank->gen->scale!=LV.ctx.scale) continue;
        if (require_current_wide_chart &&
            (bank->gen->w!=int(SC.width) || bank->gen->h!=int(SC.height) ||
             bank->gen->logical_w!=SC.logical_w || bank->gen->logical_h!=SC.logical_h ||
             !bank->gen->widescreen || bank->gen->x_scale!=SC.x_scale)) continue;
        // Distinct native objects cannot alias through an obsolete placement.
        // Unidentified address consumers still need the physical alias proof.
        const bool native=resource && bank->gen->color_resource &&
            (!SC.valid || (SC.gen && SC.gen->color_resource));
        if (!native && SC.valid && (SC.color_pages & bank->color_pages).any()) continue;
        if (needs_depth && (!bank->depth || !bank->gen->depth_owner || !bank->gen->depth_view ||
            (depth_resource ? bank->gen->depth_owner->resource!=depth_resource :
             !same_depth_layout(*bank,color.bw,zbp,zpsm)))) continue;
        if (needs_depth && !native && ((bank->color_pages & bank->depth_pages).any() ||
            (SC.valid && (SC.color_pages & bank->depth_pages).any()))) continue;
        if (!target || target->boundary<bank->boundary) target=bank;
    }
    return target;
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
        scene_retain_work(true,true,false,target);
        scene_portrait_discard(PortraitDiscard::Current);
        scene_party.discard_unsealed_picture();
    }
    if (SC.gen) LV.retired.push_back(std::move(SC.gen));
    SC.gen=std::move(next.gen);
    SC.gen->dialogue_paint={}; // this retained color is entering a new write lifetime
    SC.gen->portrait_paint={};
    SC.width=SC.gen->w;SC.height=SC.gen->h;
    SC.logical_w=SC.gen->logical_w;SC.logical_h=SC.gen->logical_h;
    SC.widescreen=SC.gen->widescreen;
    SC.x_scale=SC.gen->x_scale;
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

void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen, float x_scale) {
    using namespace live;
    const SceneOutput next{width,height,logical_w,logical_h,widescreen,x_scale};
    SC.selection=nullptr;
    if(scene_output==next) return;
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
    scene_party.discard_unsealed_picture(true);
    if(SC.gen) LV.retired.push_back(std::move(SC.gen));
    for(auto *bank:retained_scenes()) {
        if(bank->gen) LV.retired.push_back(std::move(bank->gen));
        bank->invalidate();
    }
    native_targets.clear();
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
    SC.last_wide_source=SC.last_classic_title=SC.last_classic_gameplay=0;
    SC.classic_raster_source=false;
    scene_reset_work();
    scene_restore_surfaces();
}

void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen) {
    scene_extent(width,height,logical_w,logical_h,widescreen,
                 widescreen ? ::at1::camera::wide_x_scale : ::at1::camera::classic_x_scale);
}

namespace live {
void scene_import_transfer(const std::shared_ptr<const native_memory::Coverage> &coverage,bool host_bytes) {
    if(!coverage || coverage->empty()) return;
    push_op(LOp::SourceWrite,nullptr).memory_coverage=coverage;
    const Pg &writes=coverage->pages();
    const auto import=[&](Gen *original,const Pg &color,const Pg &depth) {
        const bool color_write=(writes&color).any(),depth_write=(writes&depth).any();
        if(!original || (!color_write && !depth_write)) return;
        // A depth-only import cannot modify the published color. Keep the
        // motion-capture generation boundary until its held-pose contract
        // is independently certified for depth-only updates.
        auto *g=(color_write || LV.motion_capture) ? writable_scene(original) : original;
        if(!g) throw std::bad_alloc();
        auto &op=push_op(LOp::MemoryImport,g);
        op.memory_layout.color=color_write;op.memory_layout.depth=depth_write;
        op.memory_layout.partial=true;op.memory_coverage=coverage;
        op.motion_host_import=host_bytes;
        if (color_write) pointer_color_revoke(*g);
    };
    if(SC.valid) import(SC.gen.get(),SC.color_pages,SC.depth_pages);
    for(auto *bank:retained_scenes()) if(bank->owned()) import(bank->gen.get(),bank->color_pages,bank->depth_pages);
}
} // namespace live

void scene_writer(std::uint64_t lo, std::uint64_t hi, std::uint32_t psm, const std::uint32_t *upload,
                  SceneUploadParams params,SceneUploadOrigin origin) {
    using namespace live;
    (void)params;
    if(hi<=lo) return;
    SC.feedback_apron={};
    if(!SC.valid && !any_retained_scene() && LV.ops.empty() && native_memory_bridge.empty()) return;
    auto coverage=scene_transfers.active ? scene_transfers.coverage : nullptr;
    if(!coverage) coverage=std::make_shared<native_memory::Coverage>();
    if(upload) {
        static const auto tables=[] {std::vector<std::uint32_t> values;ps2::gs::swizzle_tables(values);return values;}();
        coverage->upload(upload,tables);
    } else coverage->range(lo,hi,psm);
    const bool host=upload && origin==SceneUploadOrigin::host_bytes;
    if(scene_transfers.active) {
        scene_transfers.coverage=std::move(coverage);
        scene_transfers.host_bytes &= host;
    } else scene_import_transfer(coverage,host);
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
    // Ingress sees source geometry, not an attachment lease. The current
    // working target may be a narrow offscreen pass while this draw belongs
    // to the wide display chart. Resolve attachment ownership in scene_batch.
    const auto &output = scene_output;
    if (!SC.on || !output.widescreen || output.x_scale >= ::at1::camera::classic_x_scale ||
        !output.width || !output.height ||
        !output.logical_w || !output.logical_h) return reject("no wide extent");
    if (s[2]*64u != output.logical_w || s[3] > 1) return reject("target layout");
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

static bool append_fringe(const FringeCandidate &c, Look look) {
    using namespace live;
    const auto si = static_cast<std::uint32_t>(LV.setups.size() / kHwSetup);
    if (si >= 0x3fffffffu || LV.vertices.size() > UINT32_MAX-6 || LV.runs.size() >= UINT32_MAX) return false;
    look.sloped_depth=(c.setup[0]&512u) && (c.setup[6]==0x30u || c.primitive[24]>c.setup[23]);
    if (!pipelines_ok(look,{0,LV.at,0,0,SC.fbp})) return false;
    const std::uint32_t sc[]{0,0,SC.width,SC.height};
    std::uint32_t destination[4];
    const bool snapshot=look.native_compose || look.gs_source_over;
    if (snapshot && !scene_primitive_destination(c.primitive.data(),false,sc,destination)) return false;
    if (snapshot && !scene_shadow(*SC.gen)) return false;
    Run run;
    try {
        LV.setups.reserve(LV.setups.size()+kHwSetup);
        LV.vertices.reserve(LV.vertices.size()+6);
        LV.runs.reserve(LV.runs.size()+1);
        LV.ops.reserve(LV.ops.size()+2);
        if (split_draws(look)) run.counts.push_back(6);
    } catch (const std::bad_alloc &) { return false; } // not part of ordinary batch admission
    // The recovered border owns its decoded image and composition snapshot
    // exactly like the neighbouring sprite; no resource binding is inherited.
    LV.setups.resize(LV.setups.size() + kHwSetup, 0);
    LV.native_images.resize(si+1);LV.native_images[si].reset();
    auto *w = LV.setups.data() + std::size_t(si) * kHwSetup;
    std::copy(c.setup.begin(), c.setup.end(), w);
    w[22] = 0; // the fragment shader must not borrow a canonical CLUT slot
    w[40] = look.alpha_out ? 1u : 0u;
    w[41] = 128u; // read-only CSM1 CT32 source; only set in native setup
    w[44] = static_cast<std::uint32_t>((c.current.tex0 >> 37) & 0x3fffu);
    w[48] = c.primitive[24];
    w[49] = look.sloped_depth;
    w[50] = scene_x_projection(SC.x_scale);
    const auto first = static_cast<std::uint32_t>(LV.vertices.size());
    scene_shape_vertices(c.primitive.data(), si, look.sloped_depth);
    for (auto i = first; i < LV.vertices.size(); ++i) LV.vertices[i].x = scene_project_x(LV.vertices[i].x);
    run.look = look;
    run.scissor[2] = SC.width;
    run.scissor[3] = SC.height;
    run.first_vertex = first;
    run.vertices = 6;
    run.shapes = 1;
    const auto run_index=static_cast<std::uint32_t>(LV.runs.size());
    LV.runs.push_back(std::move(run));
    if (snapshot) {
        auto &copy=push_op(LOp::Copy,SC.gen.get());
        copy.copy_exact_depth=scene_copy_exact_depth(look);
        std::copy_n(destination,4,copy.rect);
    }
    auto &draw=push_op(LOp::Draw,SC.gen.get());
    draw.destination_snapshot=look.native_compose;
    draw.run_first=run_index;
    draw.run_count=1;
    return true;
}

namespace {
}
namespace live {
LOp *scene_canvas_op(Gen &original,std::uint32_t x0,std::uint32_t y0,std::uint32_t width,
                      std::uint32_t height,std::uint32_t reserve_width=0) {
    auto *target = writable_scene(&original);
    if (!target) return nullptr;
    auto &g = *target;
    auto &ctx = LV.ctx;
    const auto required_width=std::max(width,reserve_width);
    if (required_width > SC.canvas_w || height > SC.canvas_h) {
        auto td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        td.size = {std::max(required_width, SC.canvas_w), std::max(height, SC.canvas_h), 1};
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
    // A pending op owns the previous scratch if a later edit grows it.
    At1HalBindGroupEntry entries[] = {AT1_HAL_BIND_GROUP_ENTRY_INIT, AT1_HAL_BIND_GROUP_ENTRY_INIT};
    entries[0].binding = 0;
    entries[0].textureView = g.color_view;
    entries[1].binding = 1;
    entries[1].textureView = SC.canvas_view;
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
    pointer_color_write(g,ps2::gs::input_source_frame());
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

void scene_begin_uploads() {
    live::scene_transfers.clear();
    live::scene_transfers.active = true;
}

void scene_end_uploads() {
    using namespace live;
    scene_transfers.active = false;
    scene_import_transfer(scene_transfers.coverage,scene_transfers.host_bytes);
    scene_transfers.clear();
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
    if (!g_gpu.scene_canvas) return {};
    const SceneColorTarget color{target.bp,target.bw,target.psm};
    const bool current=SC.valid && SC.gen && color==SceneColorTarget{SC.fbp,SC.fbw,SC.fpsm};
    // The canvas has no Z dependency. An intervening offscreen draw can
    // leave its exact color bank resident without making that bank current.
    // Party geometry still binds to the current ordered group.
    auto *retained=!current && !party ? scene_retained_target(color,0,0,false,false) : nullptr;
    auto *gen=current ? SC.gen.get() : retained ? retained->gen.get() : nullptr;
    if (!gen) return {};
    const auto logical_w=gen->logical_w,logical_h=gen->logical_h;
    const auto physical_w=std::uint32_t(gen->w),physical_h=std::uint32_t(gen->h);
    const bool wide=current ? SC.widescreen : gen->widescreen;
    const float scale=current ? SC.x_scale : gen->x_scale;
    // Pages below the owned color extent can alias depth or another target.
    if (std::uint32_t(canvas.y)+canvas.height>logical_h) return {};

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
    // Relocation affects only this independent wide scene, never its source
    // framebuffer coordinates or a later primitive inferred from UVs.
    if (canvas.wide_origin && wide && logical_w==640 && logical_h==448 &&
        target.left==0 && target.right>=639 && (*canvas.wide_origin)[1]>=int(target.top) &&
        (*canvas.wide_origin)[1]+int(canvas.height)<=int(target.bottom)+1) {
        x=std::uint32_t((*canvas.wide_origin)[0]);
        y=std::uint32_t((*canvas.wide_origin)[1]);
    }
    const auto source_width = canvas.width;
    const auto xbounds = [&] {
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
        // The accepted canvas also writes canonical GS pages. Only other
        // color views and aliased Z planes lose their native ownership.
        if (!SC.depth && !any_retained_scene()) return;
        Pg writes;
        native_ui_bridge::for_each_write_page_run(target,native_ui_bridge::write_rect(target,canvas),
            [&](auto lo,auto hi) { writes |= pages_bytes(lo,hi); });
        if ((writes & SC.depth_pages).any()) SC.depth=false;
        for (auto *bank:retained_scenes()) {
            if (!bank->owned()) continue;
            if (bank!=retained && (writes & bank->color_pages).any()) bank->invalidate();
            else if ((writes & bank->depth_pages).any()) bank->depth=false;
        }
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
    auto *op=scene_canvas_op(*gen,x0,y0,width,height,reserve);
    if (!op) return {};
    op->param=param_offset;
    invalidate_aliases();
    if (party && canvas.textured_state && !canvas.glyph_mode && !canvas.sprite_state &&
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

static bool scene_full_ct32_backdrop(const live::Gen &g, const std::uint32_t *r, const std::uint32_t *s) {
    using namespace live;
    // Only the first ordinary solid sprite: every RGBA lane is written, no
    // alpha discard/scan mask, and Z32 ALWAYS reads neither destination plane.
    if (r[1]!=1u || s[0]!=(512u|2048u) || (s[7]&((3u<<28)|(3u<<8)))!=(1u<<8) ||
        s[1]!=SC.fbp || s[2]!=SC.fbw || s[3]!=0u || SC.fpsm!=0u || s[4] ||
        s[5]!=SC.zbp || s[6]!=0x30u || SC.zpsm!=0x30u || !SC.depth || !g.depth_owner ||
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
        g.logical_w==SC.logical_w && g.logical_h==SC.logical_h && g.color && g.color_view &&
        g.depth && g.depth_view && g.depth==g.depth_owner->texture && g.depth_view==g.depth_owner->view &&
        g.depth_owner->integer && g.depth_owner->integer_view;
}

static bool scene_color_fork_compatible(const live::Gen *g, SceneColorTarget source,
                                       SceneColorTarget target, std::uint32_t logical_w,
                                       std::uint32_t logical_h, bool wide, float x_scale,
                                       std::uint32_t width, std::uint32_t height,std::uint64_t resource) {
    const bool format=source.psm==target.psm ||
        ((source.psm&~1u)==(target.psm&~1u) && (source.psm&15u)<=1u);
    // Identified surfaces own their color independently of transfer placement.
    // Projection and physical extent still determine whether a direct copy fits.
    return g && (resource ? g->color_resource==resource :
        source.bp==target.bp && source.bw==target.bw && format) &&
        g->logical_w==logical_w && g->logical_h==logical_h &&
        g->widescreen==wide && g->x_scale==x_scale &&
        g->w==int(width) && g->h==int(height);
}

std::array<std::uint32_t,2> scene_target_extent(const SceneBatch &b) {
    using namespace live;
    if(b.color_resource)for(const auto &surface:source_surfaces)
        if(surface.color==b.color_resource && surface.width && surface.height)
            return {surface.width,surface.height};
    const std::uint32_t logical_w=std::min(2048u,b.fbw*64u);
    std::uint32_t logical_h=std::min(2048u,std::uint32_t(std::max(1,b.maxy+1)));
    const bool display_chart=logical_w==scene_output.logical_w && b.fpsm<=1 &&
        logical_h<=scene_output.logical_h;
    if(display_chart) {
        // Setup bottoms cannot extend beyond the display chart's height.
        logical_h=scene_output.logical_h;
    } else {
        for(std::uint32_t i=0;i<b.setup_count;++i) {
            const auto *s=b.setups+i*kSetupWords;
            const auto bottom=std::min(2048u,(s[11]>>16)+1u);
            logical_h=std::max(logical_h,std::min(bottom,scene_output.logical_h ? scene_output.logical_h : bottom));
        }
    }
    return {logical_w,logical_h};
}

void scene_surface_bindings(const std::array<SceneSurfaceBinding,2> &bindings) {
    live::source_surfaces=bindings;
    std::erase_if(live::source_color_reads,[&](const auto &entry) {
        return std::none_of(bindings.begin(),bindings.end(),[&](const auto &binding){return binding.color==entry.first;});
    });
}
std::array<SceneSurfaceBinding,2> scene_surface_bindings() {return live::source_surfaces;}

static std::pair<std::uint64_t,std::uint64_t> scene_surface_identity(const SceneBatch &b) {
    if(b.color_resource)return {b.color_resource,b.depth_resource};
    for(const auto &surface:live::source_surfaces)
        if(surface.color && surface.bp==b.fbp && surface.bw==b.fbw && surface.psm==b.fpsm &&
           surface.zbp==b.zbp && surface.zpsm==b.zpsm)return {surface.color,surface.depth};
    return {};
}

static void scene_bind_target(const SceneBatch &b) {
    using namespace live;
    const auto refuse=[](const char *reason) { throw std::runtime_error(std::string("Native target: ")+reason); };
    const auto [logical_w,logical_h]=scene_target_extent(b);
    const auto [color_resource,depth_resource]=scene_surface_identity(b);
    const bool display_chart=logical_w==scene_output.logical_w && b.fpsm<=1 && logical_h<=scene_output.logical_h;
    const bool wide=display_chart && scene_output.widescreen;
    const float x_scale=display_chart ? scene_output.x_scale : ::at1::camera::classic_x_scale;
    bool same=SC.valid && SC.gen && SC.gen->color_resource==color_resource &&
        (!depth_resource || SC.gen->depth_owner->resource==depth_resource) &&
        (color_resource || (b.fbp==SC.fbp && b.fbw==SC.fbw && b.fpsm==SC.fpsm &&
         b.zbp==SC.zbp && b.zpsm==SC.zpsm)) && SC.logical_w==logical_w && SC.logical_h>=logical_h &&
        SC.widescreen==wide && SC.x_scale==x_scale;
    if(!same) {
        const SceneColorTarget target{b.fbp,b.fbw,b.fpsm};
        if(auto *retained=scene_retained_target(target,b.zbp,b.zpsm,true,false,color_resource,depth_resource);
           retained && retained->gen->logical_w==logical_w && retained->gen->logical_h>=logical_h &&
           retained->gen->widescreen==wide && retained->gen->x_scale==x_scale)
            same=scene_resume_retained(retained);
    }
    if(!same) {
        const auto density=scene_output.logical_h ? double(scene_output.height)/scene_output.logical_h : double(LV.ctx.scale);
        const auto width=display_chart ? scene_output.width : std::max(1u,std::uint32_t(std::ceil(logical_w*density)));
        const auto height=display_chart ? scene_output.height : std::max(1u,std::uint32_t(std::ceil(logical_h*density)));
        Gen *color_source=nullptr;
        const auto matching_color=[&](const Gen *g,SceneColorTarget source) {
            return g && g->color_resource==color_resource && scene_color_fork_compatible(g,source,{b.fbp,b.fbw,b.fpsm},
                logical_w,logical_h,wide,x_scale,width,height,color_resource);
        };
        if(SC.valid && matching_color(SC.gen.get(),{SC.fbp,SC.fbw,SC.fpsm})) color_source=SC.gen.get();
        for(const auto *bank:retained_scenes())
            if(bank->owned() && matching_color(bank->gen.get(),{bank->fbp,bank->fbw,bank->fpsm})) color_source=bank->gen.get();
        if(SC.valid && SC.gen) scene_retain_work(true,true,false);
        if(SC.gen) LV.retired.push_back(std::move(SC.gen));
        SC.fbp=b.fbp;SC.fbw=b.fbw;SC.fpsm=b.fpsm;SC.zbp=b.zbp;SC.zpsm=b.zpsm;
        SC.logical_w=logical_w;SC.logical_h=logical_h;SC.widescreen=wide;
        SC.x_scale=x_scale;
        SC.width=width;SC.height=height;
        // Resolve depth authority before allocating the color bank. A bank
        // sharing physical Z needs none of the three new depth textures.
        std::shared_ptr<SceneDepth> shared_depth;
        for(const auto *bank:retained_scenes()) {
            if(!bank->owned() || !bank->depth || !bank->gen || !bank->gen->depth_owner ||
               (depth_resource ? bank->gen->depth_owner->resource!=depth_resource : !same_depth_layout(*bank,b.fbw,b.zbp,b.zpsm)) ||
               bank->gen->w!=int(SC.width) || bank->gen->h!=int(SC.height) ||
               bank->gen->logical_w!=SC.logical_w || bank->gen->logical_h!=SC.logical_h ||
               bank->gen->widescreen!=wide || bank->gen->x_scale!=x_scale) continue;
            shared_depth=bank->gen->depth_owner;
            break;
        }
        SC.valid=SC.depth=false;
        SC.gen=make_gen(SC.width,SC.height,SC.logical_w,SC.logical_h,!shared_depth);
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
        SC.gen->memory_layout={b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,SC.logical_w,SC.logical_h,
            SC.width,SC.height,LV.ctx.scale,scene_x_projection(x_scale),true,true};
        // Partial first writes read the actual source-memory version at this
        // ordered boundary. A clear is an ordinary native draw, never a gate
        // deciding whether the native renderer is allowed to own the target.
        const auto resize=resizing_surfaces.find(color_resource);
        const auto *prior=resize==resizing_surfaces.end() ? nullptr : resize->second;
        const bool resized=prior && prior->logical_w==logical_w && prior->logical_h==logical_h &&
            prior->depth_owner && prior->depth_owner->resource==depth_resource;
        if(resized)push_op(LOp::SurfaceResize,SC.gen.get()).src=resize->second;
        else if(color_source)push_op(LOp::SceneFork,SC.gen.get()).src=color_source;
        if(!resized && (!color_source || !shared_depth)) {
            if(b.initialize_surfaces && color_resource && depth_resource) {
                auto &initialize=push_op(LOp::Draw,SC.gen.get());
                initialize.clear_color=initialize.motion_reset_color=!color_source;
                initialize.clear_depth=initialize.motion_reset_z=!shared_depth;
                initialize.memory_layout.color=!color_source;
                initialize.memory_layout.depth=!shared_depth;
                initialize.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
            } else {
                auto &import=push_op(LOp::MemoryImport,SC.gen.get());
                import.memory_layout.color=!color_source;
                import.memory_layout.depth=!shared_depth;
            }
        }
        SC.valid=SC.depth=true;SC.boundary=0;SC.prepared_back_bank=true;
        SC.triangles=SC.rgba8_draws=SC.sprites=SC.canvases=SC.ct16_effects=0;
        SC.title_open=SC.classic_title=SC.title_fresh=SC.title_unshown=false;
        SC.classic_overwrite=SC.wide_clear=false;SC.feedback_apron={};
        // An existing bank already owns the masks for its actual GS extent.
        // Resuming a retained bank restores its masks with its layout.
        Rect view;
        view.add(0,0,SC.logical_w-1,SC.logical_h-1);
        SC.color_pages=scene_pages(b.fbp,b.fbw,b.fpsm,view);
        SC.depth_pages=scene_pages(b.zbp,b.fbw,b.zpsm,view);
    }
}

void scene_display_target(const SceneBatch &target) {scene_bind_target(target);}

void scene_restore_surfaces() {
    using namespace live;
    for(const auto &surface:source_surfaces) {
        if(!surface.color)continue;
        std::array<std::uint32_t,kSetupWords> setup{};
        setup[10]=639u<<16;setup[11]=447u<<16;
        SceneBatch target{};
        target.setups=setup.data();target.setup_count=1;
        target.fbp=surface.bp;target.fbw=surface.bw;target.fpsm=surface.psm;
        target.zbp=surface.zbp;target.zpsm=surface.zpsm;target.maxx=639;target.maxy=447;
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

live::SceneBuffer resident_world_material(const live::WorldMaterialWords &words) {
    using namespace live;
    if(world_material_device!=LV.ctx.device) {
        world_material_buffers.clear();world_material_cursor={};
        world_material_device=LV.ctx.device;
    }
    if(const auto found=world_material_buffers.find(words);found!=world_material_buffers.end())
        if(auto buffer=found->second.lock())return buffer;
    auto buffer=resident_buffer(std::span<const std::uint32_t>(words),At1HalBufferUsage_Storage);
    // New/revised material activation amortizes retirement. Unchanged
    // instance draws do not hash, allocate, or probe this index at all.
    for(unsigned i=0;i<8 && !world_material_buffers.empty();++i) {
        auto old=world_material_buffers.upper_bound(world_material_cursor);
        if(old==world_material_buffers.end())old=world_material_buffers.begin();
        world_material_cursor=old->first;
        if(old->second.expired())world_material_buffers.erase(old);
    }
    constexpr std::size_t key_limit=1024;
    if(world_material_buffers.size()>=key_limit) {
        auto victim=world_material_buffers.upper_bound(world_material_cursor);
        if(victim==world_material_buffers.end())victim=world_material_buffers.begin();
        world_material_cursor=victim->first;
        world_material_buffers.erase(victim); // instances/bindings retain their independent resource owners
    }
    world_material_buffers[words]=buffer;
    return buffer;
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
    const bool extend=object.extend_left && target.widescreen && target.x_scale<1.f &&
        target.logical_w==640 && draw.setup[2]==10 && draw.setup[10]==(639u<<16) &&
        object.geometry->topology==scene_source::WorldTopology::fan && object.geometry->count==4;
    state.parameters={object.fog/255.f,float(target.w),float(extend)};
    state.metadata_words=mesh.metadata_words;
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
    const auto slice=live::world_parameters.upload(g_gpu.ctx->device,g_gpu.ctx->queue,std::bit_cast<Words>(state));
    at1HalBufferAddRef(slice.buffer);
    return {slice,live::SceneBuffer(slice.buffer,[](At1HalBuffer buffer){at1HalBufferRelease(buffer);})};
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
const live::WorldCameraLease *world_camera_parameters(const scene_source::Camera &camera) {
    using namespace live;
    const WorldCameraUniform state{camera.view,camera.projection};
    for (const auto &lease:world_camera_leases)
        if(lease.group && lease.state==state)return &lease;
    using Words=std::array<std::uint32_t,sizeof(state)/sizeof(std::uint32_t)>;
    const auto slice=world_cameras.upload(g_gpu.ctx->device,g_gpu.ctx->queue,std::bit_cast<Words>(state));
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
    const auto slice=live::world_models.upload(g_gpu.ctx->device,g_gpu.ctx->queue,std::bit_cast<Words>(state));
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
    if(!draw.replacement)return {};
    const SceneWork::WorldImageKey key{reinterpret_cast<std::uintptr_t>(draw.replacement.get()),
        draw.replacement_rect,draw.replacement_generation};
    if(auto it=LV.world_images.find(key);it!=LV.world_images.end()) {
        if(auto image=it->second.lock())return image;
        LV.world_images.erase(it);
    }
    // Sweep expired receipts incrementally on cold admission only. Never
    // evict a live entry: retained frames may still own the same replacement.
    for(unsigned i=0;i<8 && !LV.world_images.empty();++i) {
        auto old=LV.world_images.upper_bound(LV.world_image_cursor);
        if(old==LV.world_images.end())old=LV.world_images.begin();
        LV.world_image_cursor=old->first;
        if(old->second.expired())LV.world_images.erase(old);
    }
    const auto &source=*draw.replacement;
    const auto &rect=draw.replacement_rect;
    std::vector<std::uint32_t> words{8u,source.width,source.height,rect[0],rect[1],rect[2],rect[3],
        ::at1::hd::art_descriptor_format(source.art_profile,source.format)};
    words.insert(words.end(),source.blocks.begin(),source.blocks.end());
    if(!scene_replacement_payload(std::span(words).first(8),static_cast<unsigned>(words.size())))
        throw std::runtime_error("Invalid resident world replacement image");
    auto image=std::make_shared<WorldImage>();
    image->image=draw.replacement;image->rect=rect;image->generation=draw.replacement_generation;
    image->storage=resident_buffer(std::span<const std::uint32_t>(words),At1HalBufferUsage_Storage,"world texture replacement");
    LV.world_images.emplace(key,image);
    return image;
}

std::shared_ptr<const live::WorldMesh> resident_mesh(const scene_source::WorldDraw &object) {
    using namespace live;
    const auto &geometry=*object.geometry;
    const auto source_frame=tail_trace::source_frame+1;
    const tail_trace::Scope prepare("world-mesh-prepare",source_frame,geometry.count);
    auto mesh=std::make_shared<WorldMesh>();
    mesh->source=object.geometry;
    mesh->normal_prefix=std::ranges::any_of(std::span(geometry.vertices).first(geometry.count),[](const auto &v) {
        return v.normal_residual!=1.f || v.normal_prefix!=scene_source::Vector{};
    });
    if(geometry.topology==scene_source::WorldTopology::strip && geometry.count==4) {
        const auto &a=geometry.vertices[0].local,&b=geometry.vertices[1].local;
        const auto &c=geometry.vertices[2].local,&d=geometry.vertices[3].local;
        // The native Qmap/fixed-field author stores this exact source
        // order and unit W. The compact atlas can change each Z lane.
        mesh->cartesian_strip=a[0]==c[0] && b[0]==d[0] && a[1]==b[1] && c[1]==d[1] &&
            a[0]<b[0] && a[1]<c[1] &&
            a[3]==1.f && b[3]==1.f && c[3]==1.f && d[3]==1.f;
    }
    mesh->unit_w=std::ranges::all_of(std::span(geometry.vertices).first(geometry.count),[](const auto &v){return v.local[3]==1.f;});
    mesh->bounds.fill(geometry.vertices[0].local);
    for (unsigned i=1;i<geometry.count;++i) for (unsigned axis=0;axis<3;++axis) {
        mesh->bounds[0][axis]=std::min(mesh->bounds[0][axis],geometry.vertices[i].local[axis]);
        mesh->bounds[1][axis]=std::max(mesh->bounds[1][axis],geometry.vertices[i].local[axis]);
    }
    std::vector<std::uint32_t> vertices;
    vertices.reserve(std::size_t(geometry.count)*3);
    const auto local_count=std::max(3u,geometry.count+geometry.guard_count);
    std::vector<scene_source::Vector> local(local_count*4);
    for(unsigned i=0;i<geometry.count;++i) {
        const auto fog=geometry.vertices[i].fog;
        mesh->byte_fog &= fog>=0.f && fog<=255.f;
        local[i]=geometry.vertices[i].local;
        local[local_count+i]=geometry.vertices[i].normal;
        local[2*local_count+i]=geometry.vertices[i].extra;
        const auto &vertex=geometry.vertices[i];
        local[3*local_count+i]={vertex.uv[0],vertex.uv[1],vertex.q,vertex.uv_w};
    }
    for(unsigned i=0;i<geometry.guard_count;++i)local[geometry.count+i]=geometry.guard_previous[i];
    mesh->metadata_words=local_count*(mesh->normal_prefix ? 23u : 18u);
    std::vector<std::uint32_t> words(mesh->metadata_words);
    std::memcpy(words.data(),local.data(),local.size()*sizeof(scene_source::Vector));
    for(unsigned i=0;i<geometry.count;++i) {
        words[local_count*16+i]=geometry.vertices[i].rgba;
        words[local_count*17+i]=std::bit_cast<std::uint32_t>(geometry.vertices[i].fog);
        if(mesh->normal_prefix) {
            words[local_count*18+i]=std::bit_cast<std::uint32_t>(geometry.vertices[i].normal_residual);
            const auto prefix=std::bit_cast<std::array<std::uint32_t,4>>(geometry.vertices[i].normal_prefix);
            std::ranges::copy(prefix,words.begin()+local_count*19+i*4);
        }
    }
    unsigned ordinal=0;
    const auto primitive=[&](unsigned a,unsigned b,unsigned c,unsigned arity) {
        const auto previous=[&](unsigned distance) {
            if(c>=distance)return c-distance;
            const auto index=distance-c-1;
            return index<geometry.guard_count ? geometry.count+index : c;
        };
        const auto parity=geometry.topology==scene_source::WorldTopology::strip && (ordinal&1u) ? 256u : 0u;
        words.insert(words.end(),{a,b,c,previous(1),previous(2),unsigned(geometry.topology)|parity});
        ++ordinal;
        if(arity==6)for(unsigned i:std::array{0u,1u,2u,1u,3u,2u})vertices.push_back(i);
        else {vertices.push_back(a);vertices.push_back(b);vertices.push_back(c);}
    };
    if (geometry.topology==scene_source::WorldTopology::rectangle) {
        mesh->arity=6;
        for(unsigned first=0;first<geometry.count;first+=2)primitive(first,first+1,first+1,6);
    } else if(geometry.topology==scene_source::WorldTopology::points) {
        mesh->arity=6;
        for(unsigned i=0;i<geometry.count;++i)primitive(i,i,i,6);
    } else if(geometry.topology==scene_source::WorldTopology::lines ||
              geometry.topology==scene_source::WorldTopology::line_strip) {
        mesh->arity=6;
        const auto step=geometry.topology==scene_source::WorldTopology::lines ? 2u : 1u;
        for(unsigned i=0;i+1<geometry.count;i+=step)primitive(i,i+1,i+1,6);
    } else if(geometry.topology==scene_source::WorldTopology::triangles) {
        for(unsigned i=0;i<geometry.count;i+=3)primitive(i,i+1,i+2,3);
    } else for(unsigned i=2;i<geometry.count;++i) {
        primitive(geometry.topology==scene_source::WorldTopology::fan ? 0u : i-2,i-1,i,3);
    }
    {
        const tail_trace::Scope upload("world-mesh-vertices",source_frame,geometry.count,vertices.size()*sizeof(vertices.front()));
        mesh->vertices=resident_buffer(std::span<const std::uint32_t>(vertices),At1HalBufferUsage_Vertex,"world mesh vertices");
    }
    {
        const tail_trace::Scope upload("world-mesh-local",source_frame,geometry.count,words.size()*sizeof(words.front()));
        mesh->local=resident_buffer(std::span<const std::uint32_t>(words),At1HalBufferUsage_Storage,"world mesh local");
    }
    mesh->count=static_cast<std::uint32_t>(vertices.size());
    if (geometry.topology==scene_source::WorldTopology::fan && geometry.count<=scene_source::floor_corner_capacity) {
        // A convex polygon gains at most one corner per clipping plane.
        // This static index stream is prepared once, not rebuilt on camera moves.
        mesh->clipped_count=(geometry.count+scene_source::floor_clip_capacity-2)*3;
        std::array<std::uint32_t,(scene_source::floor_corner_capacity+scene_source::floor_clip_capacity-2)*3> indices{};
        for (unsigned i=0;i<mesh->clipped_count;++i) indices[i]=i;
        mesh->clipped_vertices=resident_buffer(std::span<const std::uint32_t>(indices).first(mesh->clipped_count),At1HalBufferUsage_Vertex,"floor clip fan indices");
    }
    return mesh;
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
    if(!source.resource || !source.lifetime || !source.geometry || !scene_source::valid_lease(*source.geometry))
        throw std::runtime_error("Invalid resident world resource preparation");
    auto &resource=LV.world_resources[{source.lifetime,source.resource,source.geometry->variant}];
    if(resource.mesh && resource.mesh->source==source.geometry)return;
    const auto existing=std::ranges::find_if(LV.world_resources,[&](const auto &entry) {
        return entry.second.mesh && entry.second.mesh->source==source.geometry;
    });
    if(existing!=LV.world_resources.end()) {resource.mesh=existing->second.mesh;return;}
    scene_source::WorldDraw object;object.geometry=source.geometry;
    resource.mesh=resident_mesh(object);
}

void scene_world_retire(std::uint64_t lifetime) {
    std::erase_if(live::LV.world_resources,[=](const auto &entry) { return entry.first.lifetime==lifetime; });
    std::erase_if(live::LV.world_states,[=](const auto &entry) { return entry.first.first==lifetime; });
}

void scene_world_retire_range(std::uint32_t begin,std::uint32_t bytes) {
    const auto end=std::uint64_t(begin)+bytes;
    std::erase_if(live::LV.world_resources,[=](const auto &entry) {
        const auto address=std::uint32_t(entry.first.resource);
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
    if (!SC.on) throw std::runtime_error("Resident world renderer is not initialized");
    // draw_world_geometry validates the complete immutable source before
    // adapting its material. Admission must not rescan every matrix here.
    assert(scene_source::valid(object));
    const auto *setup=draw.setup.data();
    auto look=classify(setup,decodable_of(setup));
    if (!look.ok) throw std::runtime_error(std::string("World material: ")+look.why);
    if (look.skip) return;
    const auto access=scene_attachment_writes(setup);
    if (!access.any()) return;
    SceneBatch target{};
    target.setups=setup; target.setup_count=1;
    target.fbp=setup[1]; target.fbw=setup[2]; target.fpsm=setup[3];
    target.zbp=setup[5]; target.zpsm=setup[6];
    target.maxy=int(setup[11]>>16); target.frame=object.frame;
    target.color_resource=draw.color_resource;target.depth_resource=draw.depth_resource;
    scene_bind_target(target);
    if ((access.color || LV.motion_capture) && !writable_scene(SC.gen.get()))
        throw std::runtime_error("World target lease allocation failed");
    SC.gen->memory_layout.color=access.color; SC.gen->memory_layout.depth=access.depth;
    invalidate_alias_targets(access.color,access.depth);
    const auto written=(access.color ? SC.color_pages : Pg{})|(access.depth ? SC.depth_pages : Pg{});
    auto &resource=LV.world_resources[{object.lifetime,object.resource,object.geometry->variant}];
    auto &parameters=LV.world_states[{object.lifetime,object.instance}];
    parameters.resource=object.resource;
    if (!resource.mesh || resource.mesh->source!=object.geometry) {
        // Several actor allocations own the same immutable unit mesh. Their
        // lifetime keys retire independently while the GPU allocation is shared.
        const auto existing=std::ranges::find_if(LV.world_resources,[&](const auto &entry) {
            return entry.second.mesh && entry.second.mesh->source==object.geometry;
        });
        resource.mesh=existing==LV.world_resources.end() ? resident_mesh(object) : existing->second.mesh;
    }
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
    if (look.native_compose && setup[3]==1u && !(setup[0]&128u) && source_rgb) {
        bool whole_bytes=true; unsigned mask=0;
        for (unsigned channel=0;channel<3;++channel) {
            const auto byte=(setup[4]>>(channel*8))&255u;
            whole_bytes &= byte==0 || byte==255;
            if (!byte) mask|=1u<<channel;
        }
        if (whole_bytes) { look.mask &= mask; words[51]=1; }
    }
    constexpr auto dependencies=8u|64u|128u|1024u|4096u|65536u;
    if (look.native_compose && setup[3]==0 && !setup[4] && !(setup[0]&dependencies)) words[51]=1;
    // With no writable color channels and DATE disabled, old RGBA cannot
    // affect coverage or Z. Retain the exact-Z dependency independently.
    if (look.native_compose && !look.mask && !(setup[0]&128u)) words[51]=1;
    words[50]=scene_x_projection(SC.x_scale);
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
    if(draw.replacement) {look.scene_rgba8=true;words[41]|=524288u;words[42]=0;}
    if(object.geometry->topology==scene_source::WorldTopology::triangles ||
       object.geometry->topology==scene_source::WorldTopology::strip ||
       object.geometry->topology==scene_source::WorldTopology::fan) {
        std::array<std::uint32_t,kPrimWords> primitive{};
        if(draw.static_texture)primitive[1]=kSceneStaticTexture;
        std::array<std::uint32_t,8> image{};
        if(draw.replacement)image[7]=::at1::hd::art_descriptor_format(draw.replacement->art_profile,draw.replacement->format);
        if(scene_material_af(words.data(),primitive.data(),draw.replacement ? std::span<const std::uint32_t>(image) :
            std::span<const std::uint32_t>{},written))words[41]|=1048576u;
    }
    const auto same_image=[&] {
        if(!parameters.material)return false;
        const auto &image=parameters.material->replacement;
        return draw.replacement ? image && image->image==draw.replacement && image->rect==draw.replacement_rect &&
            image->generation==draw.replacement_generation : !image;
    };
    if (!parameters.material || parameters.material->setup!=words || !same_image() ||
        parameters.material->native_image!=draw.native_image) {
        auto material=std::make_shared<WorldMaterial>();
        material->setup=words; material->look=look;
        material->native_image=draw.native_image;
        material->buffer=resident_world_material(words);
        material->replacement=same_image() ? parameters.material->replacement : resident_world_image(draw);
        parameters.material=std::move(material);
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
    instance->source=draw; instance->mesh=resource.mesh; instance->material=parameters.material;
    // Decoding belongs to this draw's ordered source-memory boundary. A
    // reused untextured/replacement pose must not retain its previous texels.
    instance->texture.reset();
    instance->sampled_uniform={};
    instance->sampled_program_uniform={};
    instance->state=world_uniform(draw,*SC.gen,*resource.mesh);
    if (!parameters.uniform || parameters.state!=instance->state) {
        parameters.resource=object.resource;parameters.state=instance->state;
        parameters.uniform=upload_world_parameters(parameters.state);
    }
    instance->uniform=parameters.uniform;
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
    scene_physical_scissor(setup,instance->scissor.data());
    if (!instance->scissor[2] || !instance->scissor[3]) return;
    auto &op=push_op(LOp::World,SC.gen.get());
    op.world=instance;
    op.memory_layout.color=access.color; op.memory_layout.depth=access.depth;
    if (access.color) pointer_color_write(*op.g,object.frame);
    op.motion_marked=op.motion_owner_written=true;
    op.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
    op.g->last_motion_op=LV.ops.size();
    if (access.color && (object.resource&0xff00000000000000ull)==scene_source::field_qmap_resource &&
        object.source.version==scene_source::qmap_version)
        op.g->encounter_field=object.source.camera.generation;
    SC.triangles+=resource.mesh->count/3;
    SC.feedback_apron={};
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
void scene_batch(const SceneBatch &b, bool mipmapped, std::uint32_t hd_table,
                 std::span<const std::uint32_t> arena) {
    using namespace live;
    PortraitIntake portraits{b.portraits,0,b.portrait_ordinals_valid};
    PartyIntake party{b.party,b.party_ordinals_valid};
    if(!b.prim_count) return;
    if(!SC.on || !b.prims || !b.setups || !b.fbw ||
       (b.fpsm!=0 && b.fpsm!=1 && b.fpsm!=2 && b.fpsm!=0x0au &&
        b.fpsm!=0x30u && b.fpsm!=0x31u && b.fpsm!=0x32u && b.fpsm!=0x3au))
        throw std::runtime_error("Native draw has an invalid target or unavailable renderer");
    const auto source_access=scene_batch_writes(b);
    if(!source_access.valid) throw std::runtime_error("Native draw has an invalid primitive setup");
    const bool ordinary=!b.fringe && b.portraits.empty() && b.party.empty() && b.title_layer==TitleLayer::none;
    const auto effects=ordinary ? source_access : SceneWrites{true,b.zwrite,source_access.needs_depth};
    if(!effects.any()) return;
    const auto setup=[&](const std::uint32_t *r) {return b.setups+r[0]*kSetupWords;};
    const auto refuse=[&](const char *reason) {
        if(b.wide_only && b.audit_wide) scene_audit_wide_refusal(WideRefusal::scene,reason,b.frame,LV.at,{b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm});
        scene_refuse(reason);
        throw std::runtime_error(std::string("Native draw could not be recorded: ")+reason);
    };
    constexpr std::size_t hd_words=8;
    const bool table_fits=hd_table==~0u || (hd_table<=arena.size() && b.setup_count<=(arena.size()-hd_table)/hd_words);
    if(!table_fits) {refuse("replacement table bounds");return;}
    scene_bind_target(b);
    Rect view,bounds;
    view.add(0,0,SC.logical_w-1,SC.logical_h-1);
    bounds.add(b.minx,b.miny,b.maxx,b.maxy);
    const bool backdrop=ordinary && !b.frozen_snapshot && !b.wide_only && !b.surface_strips &&
        !mipmapped && hd_table==~0u && (SC.color_pages&SC.depth_pages).none() &&
        scene_full_ct32_backdrop(*SC.gen,b.prims,setup(b.prims));

    // Stage an ordinary preserving fork first: intake can still roll back
    // the entire batch, including the solid draw, on any subsequent refusal.
    const auto fork_at=LV.ops.size();
    const bool color_fork=effects.color || LV.motion_capture || b.wide_only || b.surface_strips ||
        b.frozen_snapshot || !b.pointer_parts.empty() || b.native_effect.view;
    if(color_fork && !writable_scene(SC.gen.get())) {refuse("sealed color allocation");return;}
    if (effects.color) pointer_color_write(*SC.gen,b.input_source);
    const bool detach_backdrop=backdrop && LV.ops.size()!=fork_at;
    SC.gen->memory_layout.color=effects.color;
    SC.gen->memory_layout.depth=effects.depth;
    const auto material_writes=(effects.color ? SC.color_pages : Pg{}) | (effects.depth ? SC.depth_pages : Pg{});
    invalidate_alias_targets(effects.color,effects.depth);
    const auto title_direct=[&](const std::uint32_t *r,const std::uint32_t *s) {
        if(hd_table==~0u || s[14]!=1 || (s[0]&(2u|4u|8u|16u|64u|8192u))!=(2u|16u) ||
           ((s[7]>>20)&3u)!=1u) return false;
        const auto h=arena.subspan(hd_table+r[0]*hd_words,hd_words);
        return h[7]==kOwnedRgba && scene_replacement_payload(h,hd_table);
    };
    const auto full_clear=[&](const std::uint32_t *r,const std::uint32_t *s,const Look &l) {
        const auto color_mask=b.fpsm==1 ? 7u : 15u;
        return !l.native_compose && (r[1]&3u)==1 && (!(s[0]&(2u|4u|8u|64u)) || title_direct(r,s)) && l.ztest==0 &&
            !(s[7]&(2u<<28)) && l.mask==color_mask && !(s[10]&65535u) && !(s[11]&65535u) &&
            (s[10]>>16)>=SC.logical_w-1 && (s[11]>>16)>=SC.logical_h-1 &&
            f(r[4])<=0 && f(r[5])<=0 && f(r[4])+f(r[6])>=SC.logical_w && f(r[5])+f(r[7])>=SC.logical_h;
    };
    const bool apron_batch=SC.widescreen && SC.x_scale<::at1::camera::classic_x_scale && LV.ctx.scale==1 &&
        !mipmapped && !b.surface_strips && !b.fringe && b.portraits.empty() && b.title_layer==TitleLayer::none;
    bool opened=false;
    const std::uint32_t first=0;
    Look fringe_look;
    const auto *fringe=b.fringe;
    const bool fringe_waiting=false;
    bool fringe_ready=fringe && !mipmapped && hd_table==~0u && !b.frozen_snapshot &&
        fringe->neighbour<b.prim_count && fringe->candidate.position==scene_fringe_position(fringe->candidate.current) &&
        preflight_fringe(b,bounds,fringe_look);
    std::array<std::uint32_t,3> strip_source{};
    const auto v0 = LV.vertices.size(), s0 = LV.setups.size(), r0 = LV.runs.size(), o0 = LV.ops.size();
    const auto apron0 = SC.completed_aprons.size();
    const auto fail = [&](const char *why) {
        LV.vertices.resize(v0); LV.setups.resize(s0); LV.native_images.resize(s0/kHwSetup);
        LV.runs.resize(r0); LV.ops.resize(o0);
        SC.completed_aprons.resize(apron0);
        refuse(why);
    };
    std::size_t pending = r0;
    bool pending_native_effect = false;
    bool pending_backdrop = false;
    std::size_t backdrop_at=~std::size_t(0);
    std::size_t title_draw_at=~std::size_t(0);
    const auto emit = [&](bool snapshot, Gen *bank = nullptr) {
        if (pending == LV.runs.size()) return;
        LOp &o = push_op(LOp::Draw, SC.gen.get());
        o.destination_snapshot=std::any_of(LV.runs.begin()+pending,LV.runs.end(),
            [](const Run &run) {
                const auto si=LV.vertices[run.first_vertex].si&0x3fffffffu;
                return run.look.native_compose &&
                    (scene_copy_exact_depth(run.look) || !LV.setups[std::size_t(si)*kHwSetup+51]);
            });
        o.strip_mirror = b.surface_strips && !snapshot && !o.destination_snapshot;
        if (o.strip_mirror && !opened) o.strip_source = strip_source;
        o.clear = opened;
        o.backdrop = pending_backdrop;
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
        if (pending_native_effect && !snapshot) {
            o.native_effect = b.native_effect;
            o.native_effect_frame = b.frame;
            // Merely binding a native view does not prove all of this op's
            // runs use it. Another run can still sample VRAM or a CLUT slot.
            o.native_effect_only = !opened && !o.strip_mirror && !o.destination_snapshot &&
                std::all_of(LV.runs.begin()+pending, LV.runs.end(),
                    [](const Run &r) { return r.native_effect; });
        }
        o.run_first = static_cast<std::uint32_t>(pending);
        o.run_count = static_cast<std::uint32_t>(LV.runs.size() - pending);
        if (b.title_coat && b.prim_count==1 && (b.title_layer==TitleLayer::begin || b.title_layer==TitleLayer::end) &&
            !snapshot && !bank && o.destination_snapshot && !o.clear && !o.strip_mirror && !o.native_effect.view &&
            o.run_count==1 && LV.runs[pending].vertices==6 && LV.runs[pending].look.scene_rgba8 &&
            LV.runs[pending].look.native_compose && LV.runs[pending].look.blend &&
            !LV.runs[pending].look.zwrite && !LV.runs[pending].look.ztest)
            title_draw_at=LV.ops.size()-1;
        pending = LV.runs.size(); opened = false; pending_native_effect = false; pending_backdrop = false;
    };
    std::uint32_t rgba8_draws = 0, ct16_effects = 0;
    bool color_initialized = !opened;
    bool frozen_source_copied=false;
    std::size_t frozen_source_at=~std::size_t(0);
    std::bitset<at1::presented_geometry::parts_capacity> pointer_recorded;
    if(b.frozen_snapshot) {
        push_op(LOp::TextureFreeze,SC.gen.get());
        for(unsigned i=0;i<b.setup_count;++i) {
            if(i<b.native_images.size() && b.native_images[i])continue;
            const auto resource=i<b.surface_sources.size() ? b.surface_sources[i] : 0;
            if(scene_native_source(b.setups+i*kSetupWords,false,resource)!=SC.gen.get()) continue;
            // Keep the original batch-start boundary, but a declared setup
            // may be clipped, masked or replaced by HD artwork. Allocate and
            // turn this slot into a real copy only on admitted feedback.
            frozen_source_at=LV.ops.size();
            push_op(LOp::Absorbed,SC.gen.get());
            break;
        }
    }
    const std::uint32_t *last_classified_setup = nullptr;
    Look classified;
    for (std::uint32_t i = first; i < b.prim_count; ++i) {
        const auto *portrait = portraits.at(i);
        const auto *part = party.at(i);
        const auto *r = b.prims + i * kPrimWords;
        const auto *s = setup(r);
        const auto owned_image=r[0]<b.native_images.size() ? b.native_images[r[0]] : native_image::TextureLease{};
        const auto surface_source=!owned_image && r[0]<b.surface_sources.size() ? b.surface_sources[r[0]] : 0;
        const bool backdrop_draw = i==0 && backdrop;
        // A draw with no physical samples cannot read or write the native
        // attachments. Refuse only a material that could affect the picture.
        // Canonical GS/CLUT work is still submitted by the separate owner.
        std::uint32_t sc[4];
        scene_physical_scissor(s,sc);
        if (!sc[2] || !sc[3]) { SC.feedback_apron = {}; continue; }
        SC.culprit[0] = r[1]; SC.culprit[1] = s[0]; SC.culprit[2] = s[7];
        SC.culprit[3] = s[12]; SC.culprit[4] = s[14]; SC.culprit[5] = b.prim_count;
        // A proven non-writer needs no texture, depth attachment, pipeline or
        // replacement table even when its effective material is supported.
        if (ordinary && scene_no_attachment_write(s)) { SC.feedback_apron = {}; continue; }
        if (s != last_classified_setup) {
            classified = classify(s, decodable_of(s));
            last_classified_setup = s;
        }
        // Reuse the source setup result and keep per-shape changes local.
        Look l = classified;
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
        if (!scene_discrete_shape_ok(s,r)) return fail("invalid discrete primitive");
        const bool triangle = (r[1] & 3u) == 0;
        const auto primitive_kind=r[1]&255u;
        l.sloped_depth=(s[0]&512u) && (s[6]==0x30u || r[24]>s[23] ||
            (triangle && (f(r[25])!=0 || f(r[26])!=0)) || (primitive_kind==2 && f(r[25])!=0));
        if ((l.ztest || l.zwrite) && (!SC.depth || (b.depth_resource ?
            !SC.gen->depth_owner || SC.gen->depth_owner->resource!=b.depth_resource :
            SC.zbp != b.zbp || SC.zpsm != b.zpsm))) return fail("unowned depth");
        std::int32_t feedback_offset[2]{};
        std::uint32_t feedback_phase[2]{};
        Gen *native_source=owned_image ? nullptr : scene_native_source(s,!rgba8.empty(),surface_source);
        if(surface_source && rgba8.empty() && !native_source)return fail("native surface source unavailable");
        const bool charted_source=native_source!=nullptr;
        const bool feedback = !owned_image && (charted_source ? native_source==SC.gen.get() :
            scene_translated_feedback(s,r,!rgba8.empty(),feedback_offset) ||
            scene_bilinear_feedback(s,r,!rgba8.empty(),feedback_offset,feedback_phase));
        SceneEffect effect;
        const char *effect_refusal = nullptr;
        Gen *bank_copy = charted_source && !feedback ? native_source : nullptr;
        bool physical_bank_copy=false;
        // A full CT24 identity copy preserves every physical texel, including
        // the wide side bands. General UV sampling maps into the source chart.
        if (!owned_image && !feedback && (r[1]&~hw::kSceneRenderedTexture)==1 && (s[0] & (2u|16u)) == (2u|16u) &&
            s[14] == 1 && (surface_source ? surface_source!=SC.gen->color_resource : s[12] != b.fbp)) {
            const scene_bank_copy::Chart chart{SC.logical_w, SC.logical_h, SC.width, SC.height, SC.widescreen,SC.x_scale};
            DeferredScene *best = nullptr;
            for (auto *retained : retained_scenes()) {
                if (!retained->owned() || !retained->non_movie_source || !retained->gen ||
                    (native_source && native_source!=retained->gen.get()) ||
                    retained->gen.get() == SC.gen.get() ||
                    (!surface_source && (retained->fbp != s[12] || retained->fbw != s[13])) || retained->fpsm != s[14] ||
                    retained->gen->w != int(SC.width) || retained->gen->h != int(SC.height) ||
                    (!surface_source && retained->color_pages != scene_pages(s[12],s[13],s[14],view))) continue;
                const auto &g=*retained->gen;
                const scene_bank_copy::Chart source_chart{g.logical_w,g.logical_h,unsigned(g.w),unsigned(g.h),g.widescreen,g.x_scale};
                const scene_bank_copy::Source owned{retained->fbp, retained->fbw, retained->fpsm, source_chart, true,
                    surface_source ? surface_source!=SC.gen->color_resource &&
                        (!effects.depth || !SC.gen->depth_owner || surface_source!=SC.gen->depth_owner->resource) :
                        !(retained->color_pages & material_writes).any(),surface_source};
                if (!scene_bank_copy::plan(r,s,chart,owned,color_initialized,mipmapped,!rgba8.empty(),LV.ctx.scale,
                    hw::kSceneRenderedTexture,l.native_compose || (s[0]&8u),SC.gen->color_resource).admit) continue;
                if (!best || retained->boundary > best->boundary) best = retained;
            }
            // This exact source is read at LV.at, before any later reuse of
            // its texture; same-submit rendering is already GPU-ordered.
            if (best) {bank_copy=best->gen.get();physical_bank_copy=true;}
        }
        const bool disjoint_effect = !owned_image && !feedback && !bank_copy && scene_disjoint_effect(s,r,!rgba8.empty(),b.frozen_snapshot,material_writes,effect,&effect_refusal);
        std::array<std::uint32_t,2> surface_cells{};
        const bool surface_cell_centers=surface_source && charted_source && !physical_bank_copy &&
            !mipmapped && !(s[0]&16384u) && native_sprite_sampling::unit_texel_centers(s,r,surface_cells);
        std::array<std::uint32_t,2> sprite_bounds{};
        const unsigned static_sprite_scale = feedback || disjoint_effect ? 0u :
            scene_static_sprite_scale(s,r,l.scene_rgba8,owned_image ? Pg{} : material_writes,sprite_bounds);
        // Canonical non-identity reads snapshot at the batch boundary. Small
        // cached self-reads may deliberately share that snapshot, so a fresh
        // per-primitive copy is only equivalent for a single-primitive batch.
        // Native source snapshots preserve the batch boundary; destination
        // snapshots remain primitive-local for exact blending and depth.
        // The resource importer resolves arbitrary physical aliases into an
        // immutable decoded image before this draw. Texture provenance no
        // longer decides whether valid geometry is allowed to be rendered.
        const bool title_blend = !rgba8.empty() && rgba8[7] == kOwnedRgba && l.blend && l.mask &&
                                 s[3] == 1 && !l.pabe_pass && ((s[7] >> 12) & 0x3ffu) == 0x44u;
        if (title_blend || scene_overbright_source_over(s, r, l)) use_gs_source_over(l);
        // Integer Z and integer color are independent dependencies. A
        // material which writes source color and has only whole-byte masks
        // can keep masked lanes in the actual native color attachment.
        // No destination image is needed merely because Z is exact.
        const bool plain_material=ordinary && !b.wide_only && !b.frozen_snapshot && !b.surface_strips &&
            !feedback && !bank_copy && !disjoint_effect && !l.scene_rgba8;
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
        const bool source_rgb=!(s[0]&8u) || (a<3u && b_op<3u && c<3u && d==0u &&
            (a==b_op || (c==2u && (s[9]&255u)==0u)));
        // CT24 never writes physical alpha, even for RGB_ONLY. CT32
        // alpha may need the old byte on an AFAIL branch; keep alpha-tested
        // CT32 and the existing DIMX reference control on their ordered path.
        const bool ct32=s[3]==0u && !(s[0]&(64u|65536u));
        const bool ct24=s[3]==1u && !force_snapshot_z();
        if (plain_material && l.native_compose && (ct32 || ct24) && !(s[0]&128u) && source_rgb) {
            unsigned channels=0;
            bool whole_bytes=true;
            for (unsigned i=0;i<(ct32 ? 4u : 3u);++i) {
                const auto lane=(s[4]>>(i*8))&255u;
                whole_bytes &= lane==0u || lane==255u;
                if (!lane) channels|=1u<<i;
            }
            if (whole_bytes) { l.mask &= channels; depth_snapshot_only=true; }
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

        // Binding 6 is the feedback/overbright destination snapshot when
        // that path needs it. Only a proven, disjoint CT16 read can use it
        // as a packed native source; all other materials keep their sampler.
        const bool native_effect = disjoint_effect && !feedback && scene_native_effect_matches(b.native_effect,s);
        if (!pipelines_ok(l, {b.frame, LV.at, i, r[0], b.fbp})) return fail("pipeline unavailable");
        if (disjoint_effect) {
            const std::uint32_t logical[]{SC.logical_w,SC.logical_h}, physical[]{SC.width,SC.height};
            for (unsigned i=0; i<2; ++i) {
                const auto edge = [&](int cell) { return i==0 && SC.x_scale!=::at1::camera::classic_x_scale ? scene_x_edge(float(cell)) : scene_edge(std::clamp(cell,0,int(logical[i])),physical[i],logical[i]); };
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
                    if (!axis && SC.x_scale==::at1::camera::wide_x_scale) x = (x-0.125*logical)/0.75;
                    else if (!axis && SC.x_scale!=::at1::camera::classic_x_scale)
                        x = ::at1::camera::unproject_x(x,logical,SC.x_scale);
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
        // The authenticated portrait/stone packets set PRIM.ABE. Their
        // color-only CT24 source-over also owns an ordered destination copy.
        const bool portrait_source_over=(s[0]&(2u|8u|16u|128u|1024u))==(2u|8u|16u) &&
            s[3]==1u && !(s[4]&0xffffffu) && ((s[7]>>12)&0xffu)==0x44u && !l.zwrite && !l.storage_depth;
        const bool portrait_material=portrait_source_over || (!l.native_compose && !(s[0]&8u));
        auto dx = portrait && portrait_material && SC.widescreen && SC.x_scale<::at1::camera::classic_x_scale &&
            SC.logical_w==640 && !feedback && !bank_copy && !disjoint_effect && !full_surface &&
            scene_full_x_scissor(s[10]) && (r[1]&255u)==1
            ? portrait_shift(portrait->source.family,SC.gen->logical_w,SC.gen->x_scale) : 0.f;
        PortraitPiece shifted;
        bool fringe_added=false;
        if (fringe_ready && i==fringe->neighbour && fringe_neighbour_sprite(r[1],s[14]) &&
            !disjoint_effect && !full_surface) {
            emit(false);
            fringe_added=append_fringe(fringe->candidate,fringe_look);
            pending=LV.runs.size();
        }
        const auto destination_snapshot_failure = [&]() -> const char * {
            const char *failure=nullptr;
            scene_shadow(*SC.gen,true,&failure);
            return failure;
        };
        if (snapshot) {
            std::uint32_t destination[4];
            if (!l.native_compose && !scene_primitive_destination(r,full_surface,sc,destination)) {
                SC.feedback_apron = {};
                continue;
            }
            if (dx && !l.native_compose) {
                std::uint32_t moved[4];
                if (f(r[6]) <= 0 || f(r[7]) <= 0 || !scene_sprite_destination(r,false,sc,moved,dx)) dx = 0;
                else std::copy_n(moved, 4, shifted.copy_rect.begin());
            }
            if (copy_destination && !l.native_compose)
                if (const auto why = destination_snapshot_failure()) return fail(why);
            emit(false); // all earlier draws must execute before the snapshot
            if(feedback && (!b.frozen_snapshot || !frozen_source_copied)) {
                make_source_snapshot(*SC.gen);
                if(!SC.gen->source_snapshot_view) return fail("native source snapshot allocation");
                auto &source_copy=frozen_source_at!=~std::size_t(0)
                    ? LV.ops[frozen_source_at] : push_op(LOp::SourceCopy,SC.gen.get());
                source_copy.kind=LOp::SourceCopy;
                source_copy.rect[0]=source_copy.rect[1]=0;
                source_copy.rect[2]=SC.width;source_copy.rect[3]=SC.height;
                frozen_source_copied=true;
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
        // share that contract. Leave the original GS sampling path untouched.
        const auto tw = s[15]&255u, th = s[15]>>8;
        const bool replacement_bounds = indexed_sprite && !rgba8.empty() &&
            !rgba8[3] && !rgba8[4] && tw <= 11 && th <= 11 &&
            rgba8[5] == (1u<<tw) && rgba8[6] == (1u<<th);
        std::array<std::int32_t,2> cell_offset{};
        bool cell_mirror_u = false;
        const bool indexed_cells = atlas_bounds && !full_surface &&
            native_sprite_sampling::indexed_point_cells(s,r,sprite_bounds,cell_offset,cell_mirror_u);
        // Integer depth origins and sampling charts are primitive-local.
        const auto si=static_cast<std::uint32_t>(LV.setups.size()/kHwSetup);
        LV.setups.resize(LV.setups.size()+kHwSetup,0);
        LV.native_images.resize(si+1);
        LV.native_images[si]=r[0]<b.native_images.size() ? b.native_images[r[0]] : nullptr;
        auto *w = LV.setups.data() + std::size_t(si) * kHwSetup;
        std::memcpy(w, s, kSetupWords * 4);
        w[40] = l.alpha_out ? 1u : 0u;
        w[48]=r[24];
        w[49]=l.sloped_depth;
        w[50]=scene_x_projection(SC.x_scale);
        w[51]=attachment_color ? attachment_color : unsigned(backdrop_draw || depth_snapshot_only);
        if(b.mipmaps.size()>=std::size_t(b.setup_count)*8)
            std::copy_n(b.mipmaps.data()+std::size_t(r[0])*8,8,w+52);
        if (charted_source && !physical_bank_copy) {
            w[41]=4096u;
            if(surface_source && scene_surface_only_source(s,r,*native_source,mipmapped,
                surface_cell_centers ? &surface_cells : nullptr))w[41]|=kSurfaceOnlySource;
            w[44]=native_source->logical_w;
            w[45]=native_source->logical_h;
            w[46]=scene_x_projection(native_source->x_scale);
            w[47]=native_source->memory_layout.fpsm;
        } else if (feedback || bank_copy) {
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
            using namespace native_sprite_sampling;
            Footprint footprint;
            if(indexed_cells) {
                footprint={sprite_bounds,Chart::source_cells,cell_offset,unsigned(cell_mirror_u)};
            } else {
                footprint.bounds={point_span(f(r[4]),f(r[6]),f(r[15]),f(r[18])),
                                  point_span(f(r[5]),f(r[7]),f(r[16]),f(r[19]))};
            }
            footprint.apply(w,0,SC.width);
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
            footprint.apply(w,0,SC.width);
        } else if (replacement_bounds) {
            using namespace native_sprite_sampling;
            const Footprint footprint{{point_span(f(r[4]),f(r[6]),f(r[15]),f(r[18])),
                                       point_span(f(r[5]),f(r[7]),f(r[16]),f(r[19]))},Chart::replacement_samples};
            footprint.apply(w,record);
        } else {
            w[42] = record; // PC_SCENE_RGBA8 reads the descriptor from the submit arena
        }
        if (fringe_added || LV.runs.size() == pending || !(LV.runs.back().look == l) ||
            (LV.vertices[LV.runs.back().first_vertex].si&0x3fffffffu)!=si ||
            LV.runs.back().native_effect != native_effect || std::memcmp(LV.runs.back().scissor, sc, sizeof sc)) {
            Run &run = LV.runs.emplace_back();
            run.first_vertex = static_cast<std::uint32_t>(LV.vertices.size());
            run.look = l;
            run.native_effect = native_effect;
            std::memcpy(run.scissor, sc, sizeof sc);
        }
        const auto vertex_begin = LV.vertices.size();
        if ((r[1] & 255u) >= 2) {
            scene_discrete_shape_vertices(r, si, l.sloped_depth);
        }
        else if (disjoint_effect) scene_shape_vertices(effect.prim.data(),si,l.sloped_depth);
        else {
            const auto comparison = s[7] & 7u;
            const bool varying_test_alpha = triangle && (s[0] & 64u) && comparison > 1 &&
                (((r[12] ^ r[13]) | (r[12] ^ r[14])) & 0xff000000u);
            constexpr auto kTruncateTestAlpha = 0x40000000u; // hwdraw.wgsl vertex flag
            constexpr auto kMaterialAf = 0x80000000u;
            scene_shape_vertices(r, si | (varying_test_alpha ? kTruncateTestAlpha : 0u) |
                (!feedback && scene_material_af(s,r,rgba8,material_writes) ? kMaterialAf : 0u),l.sloped_depth);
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
            LV.native_images.resize(si);
            SC.feedback_apron={};
            continue;
        }
        if (SC.x_scale!=::at1::camera::classic_x_scale && !full_surface && !projected_strip) {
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
            if (empty) {
                LV.vertices.resize(vertex_begin);
                LV.runs.pop_back();
                LV.setups.resize(std::size_t(si)*kHwSetup);
                LV.native_images.resize(si);
                SC.feedback_apron={};
                continue;
            }
            // Publication follows the preceding ordered draws and optional
            // frozen source, but precedes this draw. Each required plane uses
            // the same physical rectangle at the unchanged destination origin.
            if (copy_destination) {
                if (!depth_snapshot_only)
                    if (const auto why = destination_snapshot_failure()) return fail(why);
                if (dx) {
                    const auto [start,end,clipped_x]=covered_axis(lo[0]+dx,hi[0]+dx,0);
                    if (!finite || end<=start) dx=0;
                    else {
                        shifted.copy=LV.ops.size();
                        shifted.copy_rect={std::uint32_t(start),rect[1],std::uint32_t(end-start),rect[3]};
                    }
                }
                auto &copy = push_op(LOp::Copy, SC.gen.get());
                copy.copy_exact_depth = scene_copy_exact_depth(l);
                copy.copy_color = !depth_snapshot_only;
                LV.runs.back().flat_z_compare_mask=finite ? flat_z32 ? ~0u : flat_z16s ? 0xffffu : 0u : 0u;
                // Re-emitting a previous plane from this copy is legal only
                // with one physical sample owner per shape, not discrete cells
                // or effect geometry expanded into an arbitrary triangle list.
                if (l.two_pass && finite && !disjoint_effect && !l.storage_depth && !l.pabe_pass && !l.alpha_two &&
                    copy.copy_color && copy.copy_exact_depth &&
                    ((triangle && LV.vertices.size()-vertex_begin==3) ||
                     (primitive_kind==1 && LV.vertices.size()-vertex_begin==6)))
                    LV.runs.back().snapshot_afail=(s[7]>>4)&3u;
                copy.snapshot_triangle = ordinary && triangle && !b.wide_only && !b.surface_strips &&
                    !b.frozen_snapshot && !feedback && !bank_copy && !disjoint_effect;
                std::copy_n(rect,4,copy.rect);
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
            !feedback && !bank_copy && !native_effect && !disjoint_effect) {
            scene_dialogue.actor_tip_first=vertex_begin;
            ++scene_dialogue.actor_tips;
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
            SC.gen->pointer_roster={};pointer_recorded.reset();
            SC.gen->dialogue_paint={};
            color_initialized = true;
            SC.gen->encounter_field=0;
            SC.gen->portrait_paint={};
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
                if (w[41]&64u) {
                    shifted.phase=std::size_t(si)*kHwSetup+47;
                    shifted.sampling_phase=portrait_sampling_phase(dx,SC.gen->x_scale);
                }
                for (unsigned k = 0; k < shifted.x.size(); ++k) shifted.x[k] = LV.vertices[vertex_begin+k].x + dx;
                portraits.admit(shifted);
            }
        }
        if (part && !l.native_compose && !(s[0]&8u) && !portrait && !fringe_added && !feedback && !bank_copy && !disjoint_effect && !full_surface &&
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
        pending_backdrop |= backdrop_draw;
        const bool motion_seed=LV.motion_capture && !backdrop_draw && full_surface && primitive_kind==1 &&
            !feedback && !disjoint_effect && !bank_copy && !native_effect && !l.storage_depth &&
            (s[3]==0u || s[3]==1u) && !s[4] && s[6]==SC.zpsm && s[5]==SC.zbp && SC.depth &&
            s[0]==(512u|2048u) && (s[7]&((3u<<28)|(3u<<8)))==(1u<<8) && l.zwrite && !l.ztest &&
            (SC.color_pages&SC.depth_pages).none();
        // A solid rect has one constant GS RGBA, irrespective of IIP. ABE
        // does not gate depth. It replaces RGB iff its actual equation is
        // (Cs-Cd)*As/128+Cd and this sprite has As==128 (TME/fog/tests off).
        const bool motion_solid=LV.motion_capture && ordinary && full_surface && primitive_kind==1 &&
            !feedback && !bank_copy && !disjoint_effect && !l.storage_depth && !l.ztest &&
            (s[3]==0u || s[3]==1u) && !(s[0]&(2u|4u|64u|128u|1024u|4096u|65536u)) &&
            !(s[7]&(3u<<28)) && (SC.color_pages&SC.depth_pages).none();
        const unsigned color_mask=s[3]==1u ? 7u : 15u, bits=s[3]==1u ? 0xffffffu : ~0u;
        const bool replaces_rgb=!(s[0]&8u) ||
            (((s[7]>>12)&255u)==0x44u && (r[13]>>24)==128u && (s[0]&2048u));
        const bool motion_reset_color=motion_solid && replaces_rgb && (l.mask&color_mask)==color_mask && !(s[4]&bits);
        const bool motion_reset_z=motion_solid && l.zwrite && SC.depth && s[5]==SC.zbp && s[6]==SC.zpsm &&
            (s[7]&(3u<<8))==(1u<<8);
        if (snapshot) emit(feedback,bank_copy); // source and destination bindings have independent ownership
        else if (bank_copy) emit(false,bank_copy);
        else emit(false); // each immutable texture descriptor owns its draw binding
        if ((motion_solid || motion_seed || backdrop_draw) && !LV.ops.empty() &&
            LV.ops.back().kind==LOp::Draw && LV.ops.back().run_count==1) {
            auto &seed=LV.ops.back();
            seed.motion_seed=motion_seed;
            seed.motion_full_solid=motion_solid;
            seed.motion_reset_color=motion_reset_color || motion_seed || bool(seed.motion_clear);
            seed.motion_reset_z=motion_reset_z || motion_seed || bool(seed.motion_clear);
            seed.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
        }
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
    if (!b.pointer_parts.empty()) {
        auto &roster=SC.gen->pointer_roster;
        if (!effects.color || !b.pointer_ordinals_valid || b.pointer_parts.size()!=pointer_recorded.count()) roster.refused=true;
        else for (const auto &part:b.pointer_parts) {
            const auto &p=part.source;
            if (part.primitive>=b.prim_count || p.family!=at1::hud_packets::Family::pointer_group ||
                p.frame!=b.input_source || p.epoch!=at1::hud_packets::epoch.load(std::memory_order_acquire)) {
                roster.refused=true;break;
            }
            roster.accept(p.frame,p.scene_invocation,p.epoch,p.reserved);
        }
    }
    // Only committed title material passes can qualify a classic sprite
    // scene. A partial title cannot outlive a clear, refusal or target switch.
    if (b.title_layer != TitleLayer::none && !SC.widescreen && b.prim_count == 1 &&
        SC.logical_w == 640 && SC.logical_h == 448 && b.fpsm == 1 && (b.fbp == 0 || b.fbp == 0x1180)) {
        const bool drawn = LV.runs.size() != r0;
        SC.classic_title = SC.title_fresh = SC.title_unshown = drawn &&
            (b.title_layer == TitleLayer::whole || (b.title_layer == TitleLayer::end && SC.title_open));
        SC.title_open = drawn && b.title_layer == TitleLayer::begin;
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
    if (title_draw_at<LV.ops.size() && LV.title_coats.size()<32) try {
        const auto index=static_cast<std::uint32_t>(LV.title_coats.size());
        LV.title_coats.push_back(*b.title_coat);
        auto &draw=LV.ops[title_draw_at];
        draw.title_coat=index;
        draw.title_layer=b.title_layer;
        draw.native_effect_frame=b.frame;
    } catch (const std::bad_alloc &) {} // leave the original two native draws
}

ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source, bool audit) {
    using namespace live;
    SC.feedback_apron={};
    const auto compatible=[&](std::uint32_t bp,std::uint32_t bw,std::uint32_t psm,const Gen *g) {
        return g && g->color_view && (d.color_resource ? g->color_resource==d.color_resource :
            bp==d.fbp && bw==d.fbw && (psm==d.psm || (psm<=1 && d.psm<=1))) &&
            !d.dbx && !d.dby && !d.halved && !d.overlay &&
            d.width==g->logical_w && d.height==g->logical_h;
    };
    DeferredScene *bank=nullptr;
    const bool current=SC.valid && compatible(SC.fbp,SC.fbw,SC.fpsm,SC.gen.get());
    if(!current) for(auto *candidate:retained_scenes()) {
        if(candidate->owned() && compatible(candidate->fbp,candidate->fbw,candidate->fpsm,candidate->gen.get())) {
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
        picture.reason=SC.selection ? current ? "native target" : "native retained target" : "source image import";
        picture.audit_bank=SC.selection ? SC.selection->id : 0;
        if(!SC.selection) std::copy_n(SC.culprit,6,picture.detail);
        picture.ct16_effects=current ? SC.ct16_effects : bank ? bank->ct16_effects : 0;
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

static bool source_needs_decode(const std::uint32_t *setup,bool replacement);

at1::dialogue_scene::Receipt scene_dialogue_end(const at1::dialogue_scene::Ticket &ticket,
        std::span<ScenePartyParam> params, SceneDialogueNativeCommands commands) {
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
    const bool actor_tip=ticket.actor_tip && captured.actor_tips==1 &&
        captured.actor_tip_first>=captured.first_vertex && captured.actor_tip_first+6<=LV.vertices.size();
    const auto shifted=actor_tip ? ticket.shift() : ticket.placement.shift(ticket.x_scale);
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
            op.strip_mirror || op.src || op.native_effect.view || op.title_layer!=TitleLayer::none) return {};
        if (op.kind==LOp::TextureFreeze) {
            // Keep the original freeze at its command. A late freeze must
            // additionally prove the earlier relocated writes cannot feed it.
            if (op.g->id!=captured.bank || op.memory_coverage || op.resident_copy)
                return {};
            const auto layout_matches=[&](const native_memory::Layout &l) {
                return l.key()==std::array{SC.fbp,SC.fbw,SC.fpsm,SC.zbp,SC.zpsm} &&
                    l.logical_w==SC.logical_w && l.logical_h==SC.logical_h &&
                    l.width==SC.width && l.height==SC.height && l.scale==SC.gen->scale &&
                    l.x_projection==scene_x_projection(ticket.x_scale) &&
                    l.color && !l.depth && !l.partial && !l.first_byte && !l.last_byte;
            };
            const auto at_freeze=[&](const LOp &next) {
                return next.g==op.g && next.after==op.after && layout_matches(next.memory_layout);
            };
            auto draw=i+1;
            if (!layout_matches(op.memory_layout) || draw>=LV.ops.size() || !at_freeze(LV.ops[draw]))
                return {};
            if (LV.ops[draw].kind==LOp::Copy) ++draw;
            if (draw>=LV.ops.size() || LV.ops[draw].kind!=LOp::Draw || !at_freeze(LV.ops[draw]))
                return {};
            if (i!=captured.first) {
                // CT24 relocation changes only RGB. Its high-lane indexed
                // texels and already latched CLUT are independent of those
                // writes. Require one native sprite on this reader frontier.
                // An actor tip also needs its exact source tag because it
                // moves differently from the rest of that balloon.
                const auto &consumer=LV.ops[draw];
                const bool coupled_portrait=ticket.portrait && !ticket.actor_tip;
                if ((!actor_tip && !coupled_portrait) || SC.fpsm!=1 ||
                    commands.first>LV.ops[captured.first].after || op.after>=commands.end ||
                    consumer.run_count!=1 || consumer.run_first>=LV.runs.size() ||
                    (draw+1<LV.ops.size() && LV.ops[draw+1].after<=op.after)) return {};
                const auto &run=LV.runs[consumer.run_first];
                if (run.vertices!=6 || run.shapes!=1 || run.first_vertex<captured.first_vertex ||
                    run.first_vertex>LV.vertices.size() || run.vertices>LV.vertices.size()-run.first_vertex ||
                    (actor_tip && run.first_vertex!=captured.actor_tip_first) ||
                    !std::all_of(LV.ops.begin()+captured.first,LV.ops.begin()+i,[&](const LOp &previous) {
                        return (previous.kind!=LOp::Draw && previous.kind!=LOp::SceneCanvas) ||
                               layout_matches(previous.memory_layout);
                    })) return {};
                const auto si=std::size_t(LV.vertices[run.first_vertex].si&0x3fffffffu)*kHwSetup;
                if (si+kHwSetup>LV.setups.size())return {};
                const auto *setup=LV.setups.data()+si;
                if ((coupled_portrait && (setup[0]&(2u|16u))!=(2u|16u)) ||
                    !source_needs_decode(setup,run.look.scene_rgba8) ||
                    !native_memory::Bridge::high_lane_only(setup[14],(setup[41]&128u)!=0)) return {};
            }
            continue;
        }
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
                    run.native_effect || run.snapshot_afail ||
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
            if (p[0]!=SC.fbp || p[1]!=SC.fbw || p[11]!=SC.fpsm ||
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
    if (!has_draw || !count || snapshot!=LV.ops.size() ||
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

void scene_seal(At1HalBuffer pixels, std::uint32_t pitch_bytes) {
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
    op.picture=SC.boundary;
    op.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
    if (op.motion_epoch) {
        bool depth_owned=SC.scanning_current && SC.depth;
        if (!SC.scanning_current) for (const auto *bank:retained_scenes())
            if (bank->owned() && bank->gen.get()==SC.selection) { depth_owned=bank->depth; break; }
        if (!SC.non_movie_source || !depth_owned) op.motion_epoch=0;
    }
    op.pixels = pixels;
    op.x = pitch_bytes;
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

void scene_restore_surface_values(std::vector<SceneSurfaceValue> values) {
    using namespace live;
    const auto output=scene_output;
    scene_reset(true);
    if(SC.gen)LV.retired.push_back(std::move(SC.gen));
    for(auto *bank:retained_scenes())if(bank->gen)LV.retired.push_back(std::move(bank->gen));
    native_targets.clear();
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
        g.memory_layout={binding->bp,binding->bw,binding->psm,binding->zbp,binding->zpsm,
            value.logical_w,value.logical_h,value.width,value.height,value.scale,
            scene_x_projection(value.x_scale),true,true};
        resize |= output.width && output.height && (value.width!=output.width || value.height!=output.height ||
            value.x_scale!=output.x_scale || bool(value.widescreen)!=output.widescreen || value.scale!=LV.ctx.scale);
        auto &op=push_op(LOp::SurfaceRestore,&g);
        op.surface=std::make_shared<const SceneSurfaceValue>(std::move(value));
        auto &bank=native_targets[target_key(g.color_resource,binding->bp,binding->bw,binding->psm)];
        bank.gen=std::move(generation);bank.depth=bank.awaiting_source=bank.prepared_color=true;
        bank.fbp=binding->bp;bank.fbw=binding->bw;bank.fpsm=binding->psm;
        bank.zbp=binding->zbp;bank.zpsm=binding->zpsm;
        Rect bounds;bounds.add(0,0,g.logical_w-1,g.logical_h-1);
        bank.color_pages=scene_pages(bank.fbp,bank.fbw,bank.fpsm,bounds);
        bank.depth_pages=scene_pages(bank.zbp,bank.fbw,bank.zpsm,bounds);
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
    scene_seal(nullptr,0);
    auto &seal=LV.ops.back();
    seal.texture_seal = true;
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
            source->dialogue_slot==side.slot && source->ticket.packet_epoch==at1::hud_packets::epoch.load(std::memory_order_acquire);
        if (source && (balloon || selected->pointer_roster.complete(*source)))
            selected->pointer_geometry=at1::presented_geometry::project(source,selected->id,selected->x_scale,balloon?side.dx:0);
    }
    return {selected->color_view,std::move(owner),selected->id,
        static_cast<std::uint32_t>(selected->w),static_cast<std::uint32_t>(selected->h),selected->color,candidate,
        selected->encounter_field,scene_dialogue_selected(),SC.non_movie_source?selected->pointer_geometry:desktop_input::GeometryReceipt{}};
} catch (const std::bad_alloc &) { return {}; }

std::uint64_t scene_encounter_field(SceneColorTarget target) {
    using namespace live;
    if (SC.valid && SC.gen && target==SceneColorTarget{SC.fbp,SC.fbw,SC.fpsm})
        return SC.gen->encounter_field;
    for (const auto *bank:retained_scenes())
        if (bank->owned() && target==SceneColorTarget{bank->fbp,bank->fbw,bank->fpsm})
            return bank->gen->encounter_field;
    return 0;
}

void scene_position(std::uint32_t commands) { live::LV.at = commands; }

SceneAttachment scene_attachment() {
    using namespace live;
    if (!SC.on || !SC.valid || !SC.gen || !SC.depth || SC.selection ||
        !SC.gen->color_view || !SC.gen->depth_view || LV.fringe_prepared || LV.cursor) return {};
    if (!writable_scene(SC.gen.get())) return {};
    return {SC.gen->color_view, SC.gen->depth_view, SC.gen->id,
            SC.width, SC.height, SC.logical_w, SC.logical_h, SC.x_scale};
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
    if (!scene_resume_retained(scene_retained_target(target,zbp,zpsm,true))) return {};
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

void scene_title_device_reset() noexcept { live::LV.title_compositor.reset(); }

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
    if (!owned || !record || !generation || scene_attachment().generation!=generation ||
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
        op.memory_layout.depth=depth==SceneDepthAccess::may_write;
        pointer_color_write(*op.g,ps2::gs::input_source_frame());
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
    const auto x_scale=seal.g->x_scale;
    const auto project = [=](double x) {return ::at1::camera::project_x(x,source::width,x_scale);};
    const auto apron = static_cast<int>(std::min(-::at1::camera::unproject_x(0,source::width,x_scale)*u,
                                               double(INT32_MAX/4)));
    const source::Rect aperture{-apron,0,source::width*u+apron,source::height*u};
    if (bounds.left<aperture.left || bounds.right>aperture.right) return;
    constexpr auto policy=at1::ui_layout::battle_party;
    if (policy.anchor==at1::ui_layout::SceneAnchor::authored) return;
    const auto offset=source::dock_group(bounds,aperture,
        source::AxisDock{at1::ui_coordinates::Edge::end,source::width*u-card_right+policy.extra_inset16});
    if (!offset || offset->dx16<=0) return;
    // Preserve the authored even-source-pixel docking grid. Sampling carries
    // the exact resulting phase, including half-projected-pixel displacement.
    const unsigned dx=unsigned(offset->dx16)/(2*u)*2;
    if (!dx) return;
    const source::HorizontalPlacement placement{g.width,x_scale,int(dx)};
    const float projected=placement.projected_delta();
    std::array<SceneCanvasX,kScenePartyParts> edits{};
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
            if (p[0]!=g.target[0] || p[1]!=g.target[1] || p[11]!=g.target[2] || (p[13]!=0 && p[13]!=8) ||
                p[17]!=source::width || p[18]!=source::height || p[23]!=scene_x_projection(x_scale) || p[24]!=0 || p[27]!=1 ||
                p[19]!=op.rect[0] || p[20]!=op.rect[1] || p[21]!=op.rect[2] || p[22]!=op.rect[3] ||
                p[25]!=unsigned(r.left/u) || p[26]!=unsigned(r.top/u) ||
                p[4]!=unsigned((r.right-r.left)/u) || p[5]!=unsigned((r.bottom-r.top)/u)) return;
            const auto moved=scene_canvas_x(r.left/u+int(dx),unsigned((r.right-r.left)/u),g.width,x_scale);
            if(!moved || moved->width>at1HalTextureGetWidth(op.canvas_scratch))return;
            edits[i]=*moved;
        } else {
            if (!owns(op,LOp::Draw) || op.destination_snapshot || (op.src && op.src!=op.g) ||
                member.run<op.run_first || member.run-op.run_first>=op.run_count || member.run>=LV.runs.size() ||
                member.vertex<last_vertex || member.vertex+6>LV.vertices.size()) return;
            const auto &run=LV.runs[member.run];
            if (member.vertex<run.first_vertex || member.vertex+6>std::size_t(run.first_vertex)+run.vertices ||
                run.scissor[0] || run.scissor[2]!=g.width) return;
            if (member.phase!=no_party_field) {
                if (member.phase>=LV.setups.size() || LV.setups.size()-member.phase<=3 ||
                    LV.setups[member.phase]!=1 || LV.setups[member.phase+3]!=scene_x_projection(x_scale)) return;
                for (unsigned k=0;k<6;++k) if (std::size_t(LV.vertices[member.vertex+k].si)*kHwSetup+47!=member.phase) return;
            }
            if (member.copy!=no_party_field) {
                if (member.copy<LV.cursor || member.copy+1!=member.op ||
                    !owns(LV.ops[member.copy],LOp::Copy) || op.src!=op.g) return;
                const auto moved=placement.snapshot(project(std::floor(r.left/double(u))),
                    project(std::ceil(r.left/double(u))+(r.right-r.left)/double(u)));
                if(!moved)return;
                edits[i]={moved->left,moved->width,0};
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
            scene_canvas_apply_x(op,p,e);
        } else {
            for (unsigned k=0;k<6;++k) LV.vertices[member.vertex+k].x+=projected;
            if (member.phase!=no_party_field) {
                const auto phase=placement.phase();
                LV.setups[member.phase]=phase.offset;
                LV.setups[member.phase+3]=phase.projection;
            }
            if (member.copy!=no_party_field) {
                auto &copy=LV.ops[member.copy]; copy.rect[0]=e.left; copy.rect[2]=e.width;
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
        LV.native_images.resize(std::size_t(tail)/kHwSetup+1);
        LV.native_images.back().reset();
        auto *w = LV.setups.data()+pair.setup;
        w[41] |= scene_feedback_apron::flag;
        w[42] = tail;
        w[43] = pair.rgba;
        const auto project = [&](scene_feedback_apron::Point v) {
            return scene_feedback_apron::Point{scene_project_x(v.x,copy.g->logical_w,copy.g->x_scale),v.y};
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
        LV.setups[tail+13] = scene_x_projection(copy.g->x_scale);
    }
    SC.feedback_apron = {};
    SC.completed_aprons.clear();
}

static void scene_commit_title_pairs() {
    using namespace live;
    const auto command_at=detail::scene_command_at;
    if (LV.title_coats.empty() || !command_at) return;
    auto &comp=LV.title_compositor;
    const auto is_copy=[](const LOp &copy,const LOp &draw) {
        return copy.kind==LOp::Copy && copy.g==draw.g && copy.after==draw.after && copy.copy_color &&
            !copy.copy_exact_depth && !copy.rect[0] && !copy.rect[1] &&
            copy.rect[2]==std::uint32_t(draw.g->w) && copy.rect[3]==std::uint32_t(draw.g->h);
    };
    for (auto i=LV.cursor;i+2<LV.ops.size();++i) {
        auto &old=LV.ops[i];
        if (old.kind!=LOp::Draw || old.title_layer!=TitleLayer::begin || old.title_coat>=LV.title_coats.size() ||
            old.after>=UINT32_MAX-1 || !old.g || !old.native_effect_frame) continue;
        auto &following_copy=LV.ops[i+1];
        auto &next=LV.ops[i+2];
        if (next.kind!=LOp::Draw || next.title_layer!=TitleLayer::end || next.title_coat>=LV.title_coats.size() ||
            old.g!=next.g || old.after+1!=next.after || old.native_effect_frame!=next.native_effect_frame ||
            command_at(old.after)!=SceneCommand::raster || command_at(next.after)!=SceneCommand::raster ||
            !is_copy(following_copy,next) || i==LV.cursor || !is_copy(LV.ops[i-1],old)) continue;
        auto &g=*old.g;
        const auto full=[&](const LOp &draw) {
            const auto &run=LV.runs[draw.run_first];
            return draw.memory_layout.fpsm==1 && !draw.memory_layout.depth && !draw.memory_layout.partial &&
                run.look.mask==7 && !run.scissor[0] && !run.scissor[1] &&
                run.scissor[2]==std::uint32_t(g.w) && run.scissor[3]==std::uint32_t(g.h);
        };
        if (g.x_scale!=1.f || g.logical_w!=640 || g.logical_h!=448 || !full(old) || !full(next)) continue;
        const auto &a=LV.title_coats[old.title_coat],&b=LV.title_coats[next.title_coat];
        // The fused shader is exact for point taps only; bilinear keeps the two ordered draws.
        if (a.linear || b.linear) continue;
        try {
            // Nothing has been discarded yet. Source/pipeline failure leaves
            // both original copies and draws precisely where they were.
            if (!comp.init(LV.ctx.device) || !comp.init_whole_fade_pipeline()) continue;
            const auto images=comp.whole_source({a.pixels,b.pixels});
            const auto layout=authored_scene::layout.load(std::memory_order_acquire);
            auto recording=comp.prepare_whole_endpoint({images,{a.coat,b.coat},old.native_effect_frame,g.id,layout,
                std::uint32_t(g.w),std::uint32_t(g.h),a.linear},g.color_view);
            if (!recording) continue;
            const auto index=static_cast<std::uint32_t>(LV.title_recordings.size());
            LV.title_recordings.push_back(std::move(recording));
            LV.ops[i-1].kind=old.kind=following_copy.kind=LOp::Absorbed;
            next.kind=LOp::TitleWhole;
            next.param=index;
            next.memory_layout.color=true;
        } catch (const std::bad_alloc &) {}
    }
}

void scene_prepare(At1HalBuffer scene_arena) {
    using namespace live;
    scene_dialogue_cancel();
    scene_commit_title_pairs();
    scene_commit_feedback_aprons();
    if (LV.fringe_lifetime != UINT64_MAX) ++LV.fringe_lifetime;
    LV.fringe_prepared = true;
    Context &c = *g_gpu.ctx;
    const auto grow = [&](At1HalBuffer &buf, std::uint64_t &cap, std::uint64_t need, At1HalBufferUsage usage) {
        if (need <= cap && buf) return false;
        if (buf) memlog::del_buffer(buf);
        cap = std::max<std::uint64_t>(std::max<std::uint64_t>(cap * 2, 1u << 16), need);
        buf = make_buffer(c, cap, usage);
        return true;
    };
    bool changed = scene_arena != LV.scene_arena;
    LV.scene_arena = scene_arena;
    changed |= grow(LV.vbuf, LV.vcap, LV.vertices.size() * sizeof(Vtx), At1HalBufferUsage_Vertex | At1HalBufferUsage_CopyDst);
    changed |= grow(LV.sbuf, LV.scap, LV.setups.size() * 4, At1HalBufferUsage_Storage | At1HalBufferUsage_CopyDst);
    if (changed) ++LV.render_gen;
    const std::uint64_t vb = LV.vertices.size() * sizeof(Vtx), sb = LV.setups.size() * 4;
    if (vb || sb || scene_pending()) scene_portrait_close(true);
    if (vb || sb || scene_pending()) scene_commit_party(true);
    if (g_memlog) memlog::S.upload_bytes += vb + sb, memlog::S.sub_upload += vb + sb;
    if (vb) at1HalQueueWriteBuffer(c.queue, LV.vbuf, 0, LV.vertices.data(), vb);
    if (sb) at1HalQueueWriteBuffer(c.queue, LV.sbuf, 0, LV.setups.data(), sb);
}

namespace {
bool field_capture_material(const Look &look,const std::uint32_t *s,unsigned source_chart=0) {
    // Shading flags (texture, coordinates, filtering, texture alpha, fog)
    // are evaluated by the ordinary shader during gather. The fold is an
    // explicit CT24 source-over equation with GEQUAL Z16S and GEQUAL/FB_ONLY
    // alpha; the per-shape reference is recorded in the gather sample.
    constexpr unsigned required=0x0a48u, source_flags=0xe016u;
    return look.native_compose && look.sloped_depth && look.two_pass &&
        !look.scene_rgba8 && (s[0]&~source_flags)==required &&
        s[3]==1u && s[4]==0u && s[6]==0x3au && (s[7]&0xf0ffffffu)==0x44215u &&
        s[8]<=255u && s[23]==0xffffu && s[41]==source_chart;
}

bool field_capture_material(const Run &run,const std::uint32_t *s) {
    return run.snapshot_afail==1 && field_capture_material(run.look,s);
}

bool field_capture_enabled() {
    static const bool enabled=[] {
        const auto *v=std::getenv("AT1_FIELD_SNAPSHOT_SERIAL_QA");
        return !v || std::string_view(v)!="1";
    }();
    return enabled;
}

struct FieldBatch {
    scene_snapshot_batch::Rect bounds{},extra_bounds{};
    std::uint64_t sample_count{};
    FieldMetadataGroups groups;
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
        metadata.reset(); first=nullptr; direct=false; extra_bounds={};
    }
    ~FieldBatch() { reset(); if (live_inputs) memlog::del_group(live_inputs); }
};


// One command-state owner per native render pass, shared by source and
// retained scene execution. A new pass starts with no inherited state.
class NativePassCommands {
    struct Binding { At1HalBindGroup group{}; std::array<std::uint32_t,2> offsets{}; unsigned count{}; };
    struct Stream { At1HalBuffer buffer{}; std::uint64_t offset{}, size{}; };
    At1HalRenderPass pass_{};
    At1HalRenderPipeline pipeline_{};
    std::array<Binding,2> bindings_{};
    std::array<Stream,2> streams_{};
    std::array<std::uint32_t,4> scissor_{};
    double constant_{};
    bool clip_set_{}, constant_set_{};
public:
    explicit NativePassCommands(At1HalRenderPass pass=nullptr) : pass_(pass) {}
    NativePassCommands(const NativePassCommands &)=delete;
    void reset(At1HalRenderPass pass=nullptr) {
        // The encoder retains the applied bindings through its GPU fence.
        pass_=pass;pipeline_=nullptr;bindings_={};streams_={};clip_set_=constant_set_=false;
    }
    void pipeline(At1HalRenderPipeline value) {
        if (pipeline_==value) return;
        at1HalRenderPassSetPipeline(pass_,pipeline_=value);
    }
    void binding(unsigned slot,At1HalBindGroup group,const std::uint32_t *dynamic=nullptr,unsigned count=1) {
        auto &previous=bindings_[slot];
        std::array<std::uint32_t,2> offsets{};
        count=dynamic ? std::min(2u,count) : 0u;
        if(count)std::copy_n(dynamic,count,offsets.begin());
        if (previous.group==group && previous.count==count && previous.offsets==offsets) return;
        previous={group,offsets,count};
        at1HalRenderPassSetBindGroup(pass_,slot,group,count,dynamic);
    }
    void vertices(unsigned slot,At1HalBuffer buffer,std::uint64_t offset=0,std::uint64_t size=AT1_HAL_WHOLE_SIZE) {
        auto &previous=streams_[slot];
        if (previous.buffer==buffer && previous.offset==offset && previous.size==size) return;
        previous={buffer,offset,size};
        at1HalRenderPassSetVertexBuffer(pass_,slot,buffer,offset,size);
    }
    void scissor(std::uint32_t x,std::uint32_t y,std::uint32_t w,std::uint32_t h) {
        const std::array value{x,y,w,h};
        if (clip_set_ && scissor_==value) return;
        scissor_=value;clip_set_=true;
        at1HalRenderPassSetScissorRect(pass_,x,y,w,h);
    }
    void scissor(const std::uint32_t *s) { scissor(s[0],s[1],s[2],s[3]); }
    void blend(double value) {
        if (constant_set_ && constant_==value) return;
        constant_=value;constant_set_=true;
        const At1HalColor color{value,value,value,value};
        at1HalRenderPassSetBlendConstant(pass_,&color);
    }
    void draw(std::uint32_t count,std::uint32_t first,std::uint32_t instance=0) {
        at1HalRenderPassDraw(pass_,count,1,first,instance);
    }
};

struct OrderedFieldDraw {
    const std::uint32_t *scissor{};
    std::uint32_t vertices{}, first{};
    At1HalBindGroup material{};
    At1HalBuffer input{};
    At1HalRenderPipeline pipeline{};
    At1HalBindGroup camera_samples{};
    std::array<std::uint32_t,2> material_offsets{},camera_sample_offsets{};
    unsigned camera_sample_count{};
};

// One executor for source frames and sampled poses: gather per-primitive
// fragments, resolve in tape order, and commit both native planes. The caller
// proves admission and owns/initializes the attachments and sample arena.
template<class At>
void record_ordered_field(At1HalEncoder enc,At1HalRenderPassDescriptor rd,const FieldBatch &field,
                          At1HalBuffer vertices,At1HalBuffer endpoints,At1HalRenderPipeline gather_pipeline,
                          unsigned count,At at) {
    const unsigned offsets=g_gpu.field_dynamic_meta ? 1u : 0u;
    const auto *offset=offsets ? &field.metadata.offset : nullptr;
    auto gather=rd;
    gather.label=sv("native field gather");
    gather.colorAttachmentCount=1;
    gather.depthStencilAttachment=nullptr;
    auto pass=memlog::begin_render(enc,&gather);
    NativePassCommands commands(pass);
    commands.vertices(0,vertices);
    if (endpoints) commands.vertices(1,endpoints);
    for (unsigned i=0;i<count;++i) {
        const auto item=at(i);
        if (item.input) commands.vertices(0,item.input);
        commands.pipeline(item.pipeline ? item.pipeline : gather_pipeline);
        if (item.camera_samples) {
            commands.binding(0,item.material,item.material_offsets.data(),item.material_offsets.size());
            commands.binding(1,item.camera_samples,item.camera_sample_offsets.data(),item.camera_sample_count);
        } else {
            commands.binding(0,item.material);
            commands.binding(1,field.metadata.group,offset);
        }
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
        const auto extra=field.extra_bounds;
        at1HalComputePassDispatchWorkgroups(resolver,(std::max(box.w,extra.w)+7)/8,
            (std::max(box.h,extra.h)+7)/8,1u+unsigned(extra.area()!=0));
        at1HalComputePassEnd(resolver);
        at1HalComputePassRelease(resolver);
    }

    rd.label=sv("native ordered field resolve");
    pass=memlog::begin_render(enc,&rd);
    commands.reset(pass);
    commands.binding(0,field.direct ? g_gpu.field_write_group : at(0).material);
    commands.binding(1,field.metadata.group,offset);
    const std::array regions{box,field.extra_bounds};
    for (unsigned zone=0;zone<regions.size() && regions[zone].area();++zone) {
        const auto region=regions[zone];
        commands.scissor(region.x,region.y,region.w,region.h);
        for (unsigned i=0;i<g_gpu.field_write.size();++i) {
            commands.pipeline(field.direct ? g_gpu.field_write[i] : g_gpu.field_pipelines[i+1]);
            commands.draw(3,0,zone);
        }
    }
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);
}

} // namespace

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

// Reuse complete descriptors within one encoding invocation. No pointer key
// outlives the bind group holding its buffers/views, or the current layout.
struct SceneBindingKey {
    At1HalBuffer setup{}, arena{}, view{}, pixels{}, levels{};
    At1HalTextureView source{}, destination{}, depth{};
    bool world{};
    At1HalBuffer program{};
    At1HalBuffer uv_left{},uv_right{};
    bool operator==(const SceneBindingKey &) const = default;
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

class WorldFieldBinding {
    SceneBindingKey key_{};
    At1HalBindGroup group_{};
public:
    WorldFieldBinding() = default;
    WorldFieldBinding(const WorldFieldBinding &)=delete;
    ~WorldFieldBinding() { if (group_) memlog::del_group(group_); }

    template<class Create>
    At1HalBindGroup get(const SceneBindingKey &key,Create create,bool &hit) {
        hit=group_ && key_==key;
        if (!hit) {
            if (group_) memlog::del_group(std::exchange(group_,nullptr));
            group_=create();
            key_=key;
        }
        return group_;
    }
};

At1HalBindGroup create_scene_material_group(const SceneBindingKey &key) {
    At1HalBindGroupEntry entries[11]{};
    constexpr std::uint32_t ids[]{0,1,2,3,4,6,7,8,9,10,11};
    for (unsigned i=0;i<11;++i) {
        entries[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;
        entries[i].binding=ids[i]; entries[i].size=AT1_HAL_WHOLE_SIZE;
    }
    entries[0].buffer=key.setup; entries[1].buffer=key.arena; entries[2].buffer=key.view;
    if(key.world) entries[2].size=sizeof(WorldUniform);
    entries[3].buffer=key.pixels; entries[4].buffer=key.levels;
    entries[5].textureView=key.source; entries[6].textureView=key.destination; entries[7].textureView=key.depth;
    entries[8].buffer=key.program;entries[8].size=sizeof(WorldModelUniform);
    entries[9].buffer=key.uv_left ? key.uv_left : LV.dummy_buf;
    entries[10].buffer=key.uv_right ? key.uv_right : LV.dummy_buf;
    auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout=key.world ? g_gpu.world_layout : g_gpu.render_layout;
    desc.entryCount=key.world ? 11u : 8u; desc.entries=entries;
    return memlog::new_group(g_gpu.ctx->device,&desc);
}

WorldParameters own_world_uv_slice(NativeBufferSlice slice) {
    at1HalBufferAddRef(slice.buffer);
    return {slice,SceneBuffer(slice.buffer,[](At1HalBuffer buffer){at1HalBufferRelease(buffer);})};
}

std::shared_ptr<WorldUvResident> materialize_world_uv(At1HalEncoder encoder,
        const scene_source::WorldUvExpression &expression,WorldModelUniform program,
        const scene_source::Matrix &model,const std::shared_ptr<const WorldUvResident> &dependency,
        bool source_value=false) {
    auto result=std::make_shared<WorldUvResident>();result->device=LV.ctx.device;
    if(expression.kind==scene_source::WorldUvExpression::Kind::constant) {
        auto &entry=world_uv_literals[expression.literal];
        result->number=entry.lock();
        if(!result->number) {
            auto number=std::make_shared<WorldUvNumber>();
            number->value=own_world_uv_slice(world_uv_values[0].upload(LV.ctx.device,LV.ctx.queue,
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
    auto &resource=LV.world_resources[key];
    if(!resource.mesh || resource.mesh->source!=object.geometry) {
        const auto existing=std::ranges::find_if(LV.world_resources,[&](const auto &entry) {
            return entry.second.mesh && entry.second.mesh->source==object.geometry;
        });
        resource.mesh=existing==LV.world_resources.end() ? resident_mesh(object) : existing->second.mesh;
    }
    const auto &mesh=*resource.mesh;
    WorldUniform state{};state.model=model;state.metadata_words=mesh.metadata_words;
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
    const auto pose=upload_world_parameters(state);
    const auto parameters=upload_world_model(program);
    // Alternating arenas keep input and output storage bindings disjoint,
    // including several dependencies encoded before a queue submission.
    result->arena=dependency ? 1u-dependency->arena : 0u;
    result->value=own_world_uv_slice(world_uv_values[result->arena].reserve(LV.ctx.device));
    const auto operation=world_uv_operations.upload(LV.ctx.device,LV.ctx.queue,
        {expression.vertex,unsigned(expression.kind),unsigned(result->value.slice.offset/16),0});
    if(!g_gpu.world_uv_pipeline) {
        auto descriptor=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        descriptor.label=sv("native source UV value");descriptor.layout=g_gpu.world_uv_pl;
        descriptor.compute.module=g_gpu.render_module;descriptor.compute.entryPoint=sv("resolve_world_uv");
        g_gpu.world_uv_pipeline=at1HalDeviceCreateComputePipeline(LV.ctx.device,&descriptor);
        if(!g_gpu.world_uv_pipeline)throw std::runtime_error("Cannot create native UV value pipeline");
    }
    if(!mesh.uv_bindings)mesh.uv_bindings=std::make_shared<SceneBindings>();
    SceneBindingKey input{};input.arena=mesh.local.get();input.view=pose.slice.buffer;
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
    auto descriptor=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;descriptor.label=sv("native UV dependency");
    const auto pass=memlog::begin_compute(encoder,&descriptor);
    const std::array offsets{unsigned(pose.slice.offset),unsigned(parameters.slice.offset)};
    const auto operation_offset=unsigned(operation.offset);
    at1HalComputePassSetPipeline(pass,g_gpu.world_uv_pipeline);
    at1HalComputePassSetBindGroup(pass,0,inputs,offsets.size(),offsets.data());
    at1HalComputePassSetBindGroup(pass,1,outputs,1,&operation_offset);
    at1HalComputePassDispatchWorkgroups(pass,1,1,1);
    at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
    auto number=std::make_shared<WorldUvNumber>();number->value=result->value;number->arena=result->arena;
    result->number=number;
    if(calculation) {
        calculation->geometry=expression.geometry;calculation->state=state;calculation->program=program;
        calculation->dependency=dependency ? dependency->value : WorldParameters{};calculation->result=number;
    }
    return result;
}

std::shared_ptr<const WorldUvResident> resolve_world_uv_value(At1HalEncoder encoder,
        const std::shared_ptr<scene_source::WorldUvValue> &value) {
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
    const auto dependency=expression->program ? resolve_world_uv_value(encoder,expression->program->uv) : nullptr;
    scene_source::WorldDraw object;object.program=expression->program;
    auto result=materialize_world_uv(encoder,*expression,world_model_uniform(object),expression->model,dependency,true);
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
        const std::shared_ptr<scene_source::WorldUvValue> &right,double alpha) {
    const auto a=retained_world_uv_value(left);
    if(!a || alpha<=0 || !right)return a;
    const auto b=retained_world_uv_value(right);
    if(alpha>=1)return b;
    if(a==b)return a;
    if(a->sampled_result && a->sampled_right.lock()==b && a->sampled_alpha==alpha)return a->sampled_result;
    const auto &x=a->sampled_source,&y=b->sampled_source;
    if(!x || !y || x->kind!=y->kind || x->lifetime!=y->lifetime || x->instance!=y->instance ||
       x->geometry!=y->geometry || x->vertex!=y->vertex)return a;
    std::shared_ptr<WorldUvResident> result;
    if(x->kind==scene_source::WorldUvExpression::Kind::constant) {
        if(!x->interpolate_literal || !y->interpolate_literal || x->resource!=y->resource)return a;
        auto value=*x;
        const auto number=[](std::uint32_t word) {
            const auto magnitude=std::min(word&0x7fffffffu,0x7f7fffffu);
            return std::bit_cast<float>((word&0x80000000u)|(magnitude>=0x00800000u ? magnitude : 0u));
        };
        for(unsigned i=0;i<2;++i)value.literal[i]=std::bit_cast<std::uint32_t>(std::lerp(number(x->literal[i]),number(y->literal[i]),float(alpha)));
        result=materialize_world_uv(encoder,value,{},value.model,{});
    } else {
        if(!x->program || !y->program || x->program->program!=y->program->program ||
           x->camera.identity!=y->camera.identity || x->camera.generation!=y->camera.generation)return a;
        scene_source::WorldDraw first,last;
        first.source.camera=x->camera;first.model=x->model;first.program=x->program;
        last.source.camera=y->camera;last.model=y->model;last.program=y->program;
        const auto model=scene_camera::evaluate_transform(x->model,y->model,alpha);
        if(!model)return a;
        const auto dependency=sample_world_uv_value(encoder,x->program->uv,y->program->uv,alpha);
        result=materialize_world_uv(encoder,*x,sample_world_model(first,last,alpha),*model,dependency);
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
        if(a.space!=b.space || a.source.camera.identity!=b.source.camera.identity ||
           a.source.camera.generation!=b.source.camera.generation)continue;
        ++matched;
        changed+=a.source.camera.view!=b.source.camera.view || a.source.camera.projection!=b.source.camera.projection ||
            a.source.anchor!=b.source.anchor || a.source.billboard!=b.source.billboard ||
            a.model!=b.model || a.tint!=b.tint || a.fog!=b.fog || a.particle!=b.particle ||
            a.floor_plane_count!=b.floor_plane_count || a.floor_planes!=b.floor_planes ||
            !same_world_program(a,b);
    }
    for(const auto &[key,node]:authored_nodes) {
        const auto found=right->authored_nodes.find(key);
        if(found!=right->authored_nodes.end()) {
            ++matched;changed+=scene_motion_renderer().moves_to(*node,*found->second);
        }
    }
    return result(changed ? "moving" : matched ? "stationary" : "no-matching-part",changed!=0);
} catch(const std::bad_alloc &) {return false;}

// One raster contract for ordinary sources and sampled poses. Variants
// resolve once per run; alpha/PABE/Z finish in authored order per shape.
template<class Draw>
void record_split_shapes(const Run &run,const Look &look,std::uint32_t at,Draw &&draw,WorldPath path=WorldPath::none) {
    if (!run.shapes) return;
    const bool fixed=run.counts.empty();
    const auto stride=fixed ? run.vertices/run.shapes : 0;
    const auto pipeline=[&](const Look &state,bool z,bool a) {
        return pipeline_for(state,z,a,nullptr,PipelineUse::Draw,path);
    };
    const auto alpha=look.alpha_two ? pipeline(look,false,true) : nullptr;
    const auto color=pipeline(look,false,false);
    const auto plain=look.pabe_pass==1 ? pabe_unblended(look) : Look{};
    const auto unblended=look.pabe_pass==1 ? pipeline(plain,false,false) : nullptr;
    const auto depth=look.two_pass ? pipeline(look,true,false) : nullptr;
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

// Only the immutable resource's bounding box is projected on the CPU to
// limit ordered destination snapshots. Actual vertices are transformed,
// clipped and rasterized by vs_world for both source and visual samples.
scene_snapshot_batch::Rect world_sample_bounds(const WorldInstance &node,const WorldUniform &state,
                                                const scene_source::Camera &camera) {
    const auto &clip=node.scissor;
    auto box=scene_snapshot_batch::Rect{clip[0],clip[1],clip[2],clip[3]};
    const auto multiply=[](const scene_source::Matrix &matrix,const scene_source::Vector &v) {
        scene_source::Vector result{};
        for (unsigned row=0;row<4;++row) for (unsigned col=0;col<4;++col) result[row]+=matrix[col][row]*v[col];
        return result;
    };
    auto basis=state.billboard;
    basis[3]=multiply(camera.view,basis[3]);
    std::array<float,2> lo{INFINITY,INFINITY},hi{-INFINITY,-INFINITY};
    for (unsigned corner=0;corner<8;++corner) {
        scene_source::Vector local{};
        for (unsigned axis=0;axis<3;++axis) local[axis]=node.mesh->bounds[(corner>>axis)&1u][axis];
        local[3]=1;
        const auto view=(unsigned(state.xy_kind[2])&1u)==0 ? multiply(basis,multiply(state.model,local)) :
            multiply(camera.view,multiply(state.model,local));
        const auto p=multiply(camera.projection,view);
        if (!scene_source::finite(p) || p[3]<=0.f) return box; // near crossing: GPU owns clipping
        for (unsigned axis=0;axis<2;++axis) {
            float value=(p[axis]/p[3]*16.f-state.xy_kind[axis])/16.f;
            if (!axis) value=scene_project_x(value,unsigned(state.rect[0]),state.rect[3]);
            lo[axis]=std::min(lo[axis],value); hi[axis]=std::max(hi[axis],value);
        }
    }
    return clamp_world_sample_bounds(box,state,lo,hi);
}

enum class WorldStripProof { shape, chart, raster, accepted };

WorldStripProof certify_world_strip(const WorldMesh &mesh,const WorldUniform &state,
        const scene_source::Camera &camera) {
    if (!mesh.cartesian_strip) return WorldStripProof::shape;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const auto &p=camera.projection,&v=camera.view,&b=state.billboard;
    if (state.xy_kind[2]!=0.f || state.parameters[2]!=0.f || state.model!=identity ||
        p[0][3]!=0.f || p[1][3]!=0.f || p[2][3]!=0.f || p[3][3]!=1024.f ||
        v[0][3]!=0.f || v[1][3]!=0.f || v[2][3]!=0.f || v[3][3]!=1.f ||
        b[0][0]<=0.f || b[0][1]!=0.f || b[0][2]!=0.f || b[0][3]!=0.f ||
        b[1][0]!=0.f || b[1][1]<=0.f || b[1][2]!=0.f || b[1][3]!=0.f ||
        b[2][3]!=0.f || b[3][3]!=1.f || p[0][1]!=0.f || p[1][0]!=0.f ||
        p[0][0]<=0.f || p[1][1]<=0.f || !(state.rect[3]>0.f && state.rect[3]<=1.f))
        return WorldStripProof::chart;
    const auto in_range=[](const scene_source::Matrix &value) {
        return std::ranges::all_of(value,[](const auto &column) {
            return std::ranges::all_of(column,[](float x){return std::abs(x)<=0x1p24f;});
        });
    };
    if (!in_range(p) || !in_range(v) || !in_range(b) || !scene_source::finite(mesh.bounds) ||
        !(state.rect[0]>=1.f && state.rect[0]<=8192.f && state.rect[1]>=1.f && state.rect[1]<=8192.f &&
          state.rect[2]>=1.f && state.rect[2]<=8192.f && state.parameters[1]>=1.f && state.parameters[1]<=8192.f))
        return WorldStripProof::chart;
    constexpr double ulp=0x1p-23,subnormal_headroom=0x1p-44;
    std::array<double,4> origin{},magnitude{};
    // Independent X/Y scale and positive constant W make the four shader
    // positions Cartesian even after rounding. Bound the two axis endpoints
    // instead of projecting each corner and relying on an empirical pad.
    const double z=mesh.bounds[0][2],max_z=mesh.bounds[1][2];
    if (std::max(std::abs(z),std::abs(max_z))>0x1p24) return WorldStripProof::chart;
    // A varying source Z is safe when no term can contribute to clip XY.
    // Verify structural zeroes, avoiding a rounded dot-product cancellation.
    // The affine W check above already makes clipping independent of Z.
    if (z!=max_z && (b[2][0]!=0.f || b[2][1]!=0.f ||
        (b[2][2]!=0.f && (p[2][0]!=0.f || p[2][1]!=0.f))))
        return WorldStripProof::chart;
    for (unsigned row=0;row<4;++row) {
        origin[row]=double(b[2][row])*z;
        magnitude[row]=std::abs(origin[row]);
        for (unsigned col=0;col<4;++col) {
            const double term=double(v[col][row])*b[3][col];
            origin[row]+=term;
            magnitude[row]+=std::abs(term);
        }
    }
    for (unsigned axis=0;axis<2;++axis) {
        double base=0,base_abs=0;
        for (unsigned row=0;row<4;++row) {
            base+=double(p[row][axis])*origin[row];
            base_abs+=std::abs(double(p[row][axis]))*magnitude[row];
        }
        const auto slope=double(p[axis][axis])*b[axis][axis];
        const double logical=state.rect[axis], physical=axis ? state.rect[2] : state.parameters[1];
        const auto aperture=axis ? 1. : double(state.rect[3]);
        const auto center=logical*.5;
        std::array<std::array<double,2>,2> range;
        for (unsigned i=0;i<2;++i) {
            const double local=mesh.bounds[i][axis];
            if (std::abs(local)>0x1p24 || std::abs(double(state.xy_kind[axis]))>65535) return WorldStripProof::chart;
            const auto term=slope*local;
            // Up/down f32 rounding (including re-associated sums or fused
            // dot products) is bounded from the absolute expanded terms.
            // 128 ulps covers the transform, reciprocal's 2.5 ulps, and
            // the following product. The clamp above bounds FTZ error.
            const auto delta=(base_abs+std::abs(term))*128*ulp+subnormal_headroom;
            const auto lo=std::trunc((base+term-delta)/64),hi=std::trunc((base+term+delta)/64);
            if (std::max(std::abs(lo),std::abs(hi))>0x1p22) return WorldStripProof::raster;
            const auto project=[&](double fixed) {
                return ((fixed-state.xy_kind[axis])/16-center)*aperture+center;
            };
            const auto first=project(lo),last=project(hi);
            // Account for viewport normalization, both viewport operations,
            // and the coarsest supported 1/16 pixel raster snap.
            const auto pad=64*ulp*(logical+std::abs(first)+std::abs(last));
            const auto density=physical/logical;
            range[i]={density*(first-pad)-1./16,density*(last+pad)+1./16};
        }
        if (!(range[0][0]>0 && range[0][1]<range[1][0] && range[1][1]<physical))
            return WorldStripProof::raster;
    }
    return WorldStripProof::accepted;
}

// The sprite vertex shader produces two triangles from one projected
// corner pair. A fully interior rectangle has identical endpoints on its
// shared diagonal, so the rasterizer writes each gather lane at most once.
std::optional<scene_snapshot_batch::Rect> world_sprite_field_bounds(const WorldMesh &mesh,const WorldUniform &state,
        const scene_source::Camera &camera,const std::array<std::uint32_t,4> &scissor) {
    const auto affine=[](const scene_source::Matrix &m) {
        return m[0][3]==0.f && m[1][3]==0.f && m[2][3]==0.f && m[3][3]==1.f;
    };
    const auto in_range=[](const auto &value) {
        return std::ranges::all_of(value,[](float lane){return std::abs(lane)<=0x1p24f;});
    };
    const auto finite_matrix=[&](const scene_source::Matrix &m){return std::ranges::all_of(m,in_range);};
    const auto &p=camera.projection,&v=camera.view,&b=state.billboard,&model=state.model;
    const bool billboard=(unsigned(state.xy_kind[2])&1u)==0u;
    const double w=p[3][3];
    if (mesh.source->count!=2 || p[0][3]!=0.f || p[1][3]!=0.f || p[2][3]!=0.f ||
        !(w>=1. && w<=0x1p24) || !affine(v) || !affine(model) || (billboard && !affine(b)) ||
        !finite_matrix(p) || !finite_matrix(v) || !finite_matrix(model) || (billboard && !finite_matrix(b)) ||
        std::abs(state.xy_kind[0])>65535.f || std::abs(state.xy_kind[1])>65535.f ||
        !(state.rect[3]>0.f && state.rect[3]<=1.f)) return std::nullopt;
    struct Point { std::array<double,4> value{},magnitude{}; };
    const auto point=[](const scene_source::Vector &v) {
        Point out;
        for (unsigned row=0;row<4;++row) {
            out.value[row]=v[row];
            out.magnitude[row]=std::abs(double(v[row]));
        }
        return out;
    };
    const auto transform=[](const std::array<Point,4> &m,Point in) {
        Point out;
        for (unsigned row=0;row<4;++row) for (unsigned col=0;col<4;++col) {
            out.value[row]+=m[col].value[row]*in.value[col];
            out.magnitude[row]+=m[col].magnitude[row]*in.magnitude[col];
        }
        return out;
    };
    const auto columns=[&](const scene_source::Matrix &m) {
        return std::array{point(m[0]),point(m[1]),point(m[2]),point(m[3])};
    };
    const auto view=columns(v),projection=columns(p),local_model=columns(model);
    auto basis=columns(b);
    if (billboard) basis[3]=transform(view,basis[3]);
    constexpr double ulp=0x1p-23;
    std::array<double,2> low{INFINITY,INFINITY},high{-INFINITY,-INFINITY};
    for (const auto &corner:std::span(mesh.source->vertices).first(2)) {
        if (corner.local[3]!=1.f || !in_range(corner.local)) return std::nullopt;
        const auto in_view=transform(billboard ? basis : view,transform(local_model,point(corner.local)));
        const auto clip=transform(projection,in_view);
        for (unsigned axis=0;axis<2;++axis) {
            const double logical=state.rect[axis],physical=axis ? state.rect[2] : state.parameters[1];
            if (!(logical>=1. && logical<=8192. && physical>=1. && physical<=8192.)) return std::nullopt;
            // Bound expanded matrix terms for either shader association and
            // reciprocal rounding before projecting the GS fixed point.
            const auto error=clip.magnitude[axis]*128*ulp+0x1p-44;
            const auto aperture=axis ? 1. : double(state.rect[3]);
            const auto project=[&](double clip_axis){
                const auto fixed=std::trunc(clip_axis/w*16.);
                return ((fixed-state.xy_kind[axis])/16.-logical*.5)*aperture+logical*.5;
            };
            const auto first=project(clip.value[axis]-error),last=project(clip.value[axis]+error);
            const auto pad=64*ulp*(logical+std::abs(first)+std::abs(last));
            const auto a=(first-pad)*physical/logical-1./16,b=(last+pad)*physical/logical+1./16;
            if (!(a>0 && b<physical)) return std::nullopt;
            low[axis]=std::min(low[axis],a);high[axis]=std::max(high[axis],b);
        }
    }
    auto box=scissor;
    for (unsigned axis=0;axis<2;++axis) {
        const auto first=std::max(box[axis],static_cast<unsigned>(std::floor(low[axis])));
        const auto last=std::min(box[axis]+box[axis+2],static_cast<unsigned>(std::ceil(high[axis])));
        if (last<=first) return std::nullopt;
        box[axis]=first;box[axis+2]=last-first;
    }
    return scene_snapshot_batch::Rect{box[0],box[1],box[2],box[3]};
}

struct WorldAttachments {
    At1HalTexture color{},exact{},shadow{},depth_snapshot{};
    At1HalTextureView color_view{},exact_view{},depth_view{},shadow_view{},depth_snapshot_view{};
    bool operator==(const WorldAttachments &) const = default;
    At1HalRenderPassDescriptor pass(std::array<At1HalRenderPassColorAttachment,2> &colors,
            At1HalRenderPassDepthStencilAttachment &z) const {
        colors[0].view=color_view;
        colors[1].view=exact_view;
        for (auto &a:colors) { a.loadOp=At1HalLoadOp_Load; a.storeOp=At1HalStoreOp_Store; }
        z.view=depth_view; z.depthLoadOp=At1HalLoadOp_Load; z.depthStoreOp=At1HalStoreOp_Store;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.label=sv("native resident world");
        desc.colorAttachmentCount=colors.size(); desc.colorAttachments=colors.data();
        desc.depthStencilAttachment=depth_view ? &z : nullptr;
        return desc;
    }
};

struct WorldBindingTelemetry {
    struct Cache {
        unsigned hits{},creates{};
        void record(bool hit) { ++(hit ? hits : creates); }
    } field_material, field_ephemeral, serial_material, field_inputs;

    void trace(const char *route,std::uint64_t frame) const {
        std::fprintf(stderr,"[world-bindings] route=%s frame=%llu field=%u/%u temporary=%u/%u serial=%u/%u field_inputs=%u/%u\n",
            route,static_cast<unsigned long long>(frame),field_material.hits,field_material.creates,
            field_ephemeral.hits,field_ephemeral.creates,serial_material.hits,serial_material.creates,
            field_inputs.hits,field_inputs.creates);
    }
};

struct WorldPaint {
    At1HalBuffer vertices{};
    At1HalBindGroup material{},camera{};
    SceneBindingKey serial_key{};
    SceneBindings *serial_bindings{};
    NativeBufferSlice camera_slice{};
    std::array<std::uint32_t,2> material_offsets{};
    std::uint32_t camera_offset{};
    std::array<std::uint32_t,4> scissor{};
    std::array<At1HalRenderPipeline,4> pipelines{};
    unsigned count{},first{},instance{};
    double blend_constant{};
    bool blend{};
    bool copy_color{},copy_depth{},field{},strip_pair{};
    unsigned writes{};
    scene_snapshot_batch::Rect bounds{};

    unsigned snapshot_reads() const {
        return unsigned(copy_color)*scene_snapshot_batch::color |
            unsigned(copy_depth)*scene_snapshot_batch::depth;
    }
    bool snapshot_after(const WorldPaint &prior) const {
        return scene_snapshot_batch::snapshot_conflict(prior.bounds,prior.writes,bounds,snapshot_reads());
    }

    bool paint(NativePassCommands &commands,WorldBindingTelemetry &audit) const {
        auto group=material;
        if (serial_bindings) {
            bool hit=false;
            group=serial_bindings->get(serial_key,[&]{return create_scene_material_group(serial_key);},hit);
            audit.serial_material.record(hit);
            if (!group) return false;
        }
        commands.vertices(0,vertices);
        commands.binding(0,group,material_offsets.data(),material_offsets.size());
        commands.binding(1,camera,&camera_offset);
        commands.scissor(scissor.data());
        if (blend) commands.blend(blend_constant);
        for (const auto pipeline:pipelines) {
            if (!pipeline) break;
            commands.pipeline(pipeline);
            commands.draw(count,first,instance);
        }
        return true;
    }
    // A later lookup can replace the texture/material or camera cache entry.
    // The retained bind groups own the exact views and parameter buffers.
    void retain() const {
        at1HalBufferAddRef(vertices);
        at1HalBindGroupAddRef(material);
        at1HalBindGroupAddRef(camera);
        for (auto pipeline:pipelines) if (pipeline) at1HalRenderPipelineAddRef(pipeline);
    }
    void release() const {
        at1HalBufferRelease(vertices);
        at1HalBindGroupRelease(material);
        at1HalBindGroupRelease(camera);
        for (auto pipeline:pipelines) if (pipeline) at1HalRenderPipelineRelease(pipeline);
    }
};

struct WorldMaterialCensus {
    struct Key {
        unsigned flags{},modes{},color_format{},depth_format{},arity{},topology{};
        bool operator==(const Key &) const = default;
    };
    struct Row { Key key; unsigned runs{},field_candidates{}; };
    std::array<Row,12> rows{};
    unsigned used{},overflow{};
    void add(const WorldInstance &node,unsigned runs,bool eligible_field) {
        const auto &setup=node.material->setup;
        const Key key{setup[0],setup[7],setup[3],setup[6],node.mesh->arity,unsigned(node.mesh->source->topology)};
        const auto end=rows.begin()+used;
        auto entry=std::find_if(rows.begin(),end,[&](const Row &row){return row.key==key;});
        if (entry==end) {
            if (used==rows.size()) { overflow+=runs; return; }
            entry->key=key;
            ++used;
        }
        entry->runs+=runs;
        if (eligible_field) entry->field_candidates+=runs;
    }
    void print(std::uint64_t picture) const {
        for (const auto &row:std::span(rows).first(used)) {
            const auto &k=row.key;
            std::fprintf(stderr,"[motion-world-material] left=%llu flags=%08x modes=%08x fpsm=%02x zpsm=%02x arity=%u topology=%u runs=%u field_candidates=%u\n",
                static_cast<unsigned long long>(picture),k.flags,k.modes,k.color_format,k.depth_format,
                k.arity,k.topology,row.runs,row.field_candidates);
        }
        if (overflow) std::fprintf(stderr,"[motion-world-material] left=%llu overflow_runs=%u\n",
            static_cast<unsigned long long>(picture),overflow);
    }
};

// One selected canonical frame, with the same field eligibility as the
// renderer. Keep a raw representative for each distinct descriptor shape.
struct WorldStripCensus {
    static WorldStripCensus *for_frame(std::uint64_t frame) {
        static const auto selected=[] {
            const auto *env=std::getenv("AT1_WORLD_SHAPE_CENSUS");
            if (!env) return std::uint64_t{};
            const std::string_view text(env);
            std::uint64_t value{};
            const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
            return error==std::errc{} && end==text.data()+text.size() ? value : std::uint64_t{};
        }();
        if (!selected || frame!=selected) return nullptr;
        static thread_local WorldStripCensus census;
        return &census;
    }

    void add(const scene_source::WorldDraw &object) {
        const auto &mesh=*object.geometry;
        if (mesh.topology!=scene_source::WorldTopology::strip || mesh.count!=4) return;
        const auto &a=mesh.vertices[0].local,&b=mesh.vertices[1].local;
        const auto &c=mesh.vertices[2].local,&d=mesh.vertices[3].local;
        // Match bits: regular X/Y pairings, positive X/Y extents, constant
        // Z, unit W, transposed X/Y pairings, negative X/Y extents.
        const unsigned shape=unsigned(a[0]==c[0] && b[0]==d[0]) |
            (unsigned(a[1]==b[1] && c[1]==d[1])<<1) |
            (unsigned(a[0]<b[0])<<2) | (unsigned(a[1]<c[1])<<3) |
            (unsigned(a[2]==b[2] && a[2]==c[2] && a[2]==d[2])<<4) |
            (unsigned(a[3]==1.f && b[3]==1.f && c[3]==1.f && d[3]==1.f)<<5) |
            (unsigned(a[0]==b[0] && c[0]==d[0])<<6) |
            (unsigned(a[1]==c[1] && b[1]==d[1])<<7) |
            (unsigned(a[0]>b[0])<<8) | (unsigned(a[1]>c[1])<<9);
        const auto family=unsigned(object.resource>>56);
        const auto kind=family==0x51 ? unsigned(object.resource>>48)&255u : 0u;
        const auto key=(family<<24)|(kind<<16)|shape;
        const auto end=keys.begin()+used;
        if (std::find(keys.begin(),end,key)!=end) return;
        if (used==keys.size()) {
            if (!overflow) std::fputs("[world-strip-shape] limit reached\n",stderr);
            overflow=true;
            return;
        }
        keys[used++]=key;
        const auto bits=[](float lane) { return std::bit_cast<std::uint32_t>(lane); };
        std::fprintf(stderr,"[world-strip-shape] frame=%llu family=%02x kind=%u mask=%03x resource=%016llx "
            "xyzw=%08x,%08x,%08x,%08x/%08x,%08x,%08x,%08x/%08x,%08x,%08x,%08x/%08x,%08x,%08x,%08x\n",
            static_cast<unsigned long long>(tail_trace::source_frame),family,kind,shape,
            static_cast<unsigned long long>(object.resource),
            bits(a[0]),bits(a[1]),bits(a[2]),bits(a[3]),bits(b[0]),bits(b[1]),bits(b[2]),bits(b[3]),
            bits(c[0]),bits(c[1]),bits(c[2]),bits(c[3]),bits(d[0]),bits(d[1]),bits(d[2]),bits(d[3]));
    }

private:
    std::array<unsigned,24> keys{};
    std::size_t used{};
    bool overflow{};
};

bool batch_world_snapshots() {
    const auto *v=std::getenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    return !v || std::string_view(v)!="1";
}

// A replay owns copies in its command stream. WGPU retains the resources
// from encoding through submission, and a dropped command has no queued
// upload to flush with the next exact source.
class ReplayParameterSlab {
    At1HalDevice device_;
    At1HalEncoder encoder_;
    At1HalBufferUsage usage_;
    std::uint64_t budget_;
    const char *label_;
    SceneBuffer staging_,destination_;
    std::byte *mapped_{};
    std::uint64_t alignment_{},size_{},next_{},payload_{};
    unsigned slices_{};
    bool started_{};

    std::uint64_t align(std::uint64_t bytes) const {
        return (bytes+alignment_-1)/alignment_*alignment_;
    }
public:
    ReplayParameterSlab(At1HalDevice device,At1HalEncoder encoder,At1HalBufferUsage usage,
                       std::uint64_t budget,const char *label)
        : device_(device),encoder_(encoder),usage_(usage),budget_(budget),label_(label) {}
    ReplayParameterSlab(const ReplayParameterSlab &)=delete;
    ~ReplayParameterSlab() {
        // Copy recording may reference the mapped source; by Finish and
        // submission the buffer is unmapped, even on early refusal.
        if (mapped_) at1HalBufferUnmap(staging_.get());
    }

    bool started() const { return started_; }
    void select_encoder(At1HalEncoder encoder) { encoder_=encoder; }
    bool start(std::size_t slots,std::initializer_list<std::size_t> widths,SceneBuffer *reusable=nullptr) {
        if (started_) return bool(destination_);
        started_=true;
        auto limits=AT1_HAL_LIMITS_INIT;
        if (!slots || at1HalDeviceGetLimits(device_,&limits)!=At1HalStatus_Success) return false;
        const auto alignment=usage_==At1HalBufferUsage_Uniform ?
            limits.minUniformBufferOffsetAlignment : limits.minStorageBufferOffsetAlignment;
        if (!alignment || alignment==AT1_HAL_LIMIT_U32_UNDEFINED) return false;
        alignment_=std::max(4u,alignment);
        std::uint64_t stride=0;
        for (const auto width:widths) stride+=align(width);
        const auto capacity=std::min(limits.maxBufferSize,budget_);
        size_=std::min<std::uint64_t>(slots,capacity/stride)*stride;
        if (!size_) return false;

        auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        desc.label=sv("replay parameter staging");
        desc.size=size_;
        desc.usage=At1HalBufferUsage_MapWrite|At1HalBufferUsage_CopySrc;
        desc.mappedAtCreation=true;
        staging_={memlog::new_buffer(device_,&desc),memlog::del_buffer};
        if (!staging_) return false;
        mapped_=static_cast<std::byte *>(at1HalBufferGetMappedRange(staging_.get(),0,size_));
        if (!mapped_) return false;
        desc.label=sv(label_);
        desc.usage=usage_|At1HalBufferUsage_CopyDst;
        desc.mappedAtCreation=false;
        if (reusable && *reusable) destination_=*reusable;
        else {
            if (reusable) desc.size=capacity;
            destination_={memlog::new_buffer(device_,&desc),memlog::del_buffer};
            if (!destination_) return false;
            if (reusable) *reusable=destination_;
        }
        // The padded extent is fixed. Populate only the dirty slices in it
        // as pose evaluation and ordered field grouping make them available.
        at1HalEncoderCopyBufferToBuffer(encoder_,staging_.get(),0,destination_.get(),0,size_);
        return true;
    }

    template<class T>
    NativeBufferSlice append(const T &value) {
        const auto stride=align(sizeof(value));
        if (stride>size_-next_) return {};
        const auto offset=next_;
        next_+=stride;
        std::memcpy(mapped_+offset,&value,sizeof(value));
        payload_+=sizeof(value);
        ++slices_;
        return {destination_.get(),offset,sizeof(value)};
    }
    unsigned slices() const { return slices_; }
    std::uint64_t payload_bytes() const { return payload_; }
    std::uint64_t copy_bytes() const { return destination_ ? size_ : 0; }
};

struct ReplayWorldUploads {
    ReplayParameterSlab poses,fields;
    SceneBindings materials;
    std::size_t world_actions{},field_groups{};
    bool reuse_pose_page=os::env("AT1_WORLD_POSE_REUSE_QA")=="1";

    ReplayWorldUploads(At1HalDevice device,At1HalEncoder encoder,std::span<const OrderedSceneFrame::Action> actions)
        : poses(device,encoder,At1HalBufferUsage_Uniform,2ull<<20,"replay world uniform"),
          fields(device,encoder,At1HalBufferUsage_Storage,512ull<<10,"replay world field metadata") {
        std::size_t triangles=0;
        for (const auto &action:actions) if (const auto *world=std::get_if<OrderedSceneFrame::World>(&action)) {
            ++world_actions;
            if ((*world)->mesh->arity==3) triangles+=(*world)->mesh->count/3;
            else if ((*world)->mesh->source->topology==scene_source::WorldTopology::rectangle)
                triangles+=(*world)->mesh->count/6;
        }
        field_groups=triangles/4; // the ordered resolver admits at least four runs per group
    }

    bool start_poses() {
        // Each ordered optional command span writes the reusable page
        // before its own reads, like the replay scratch planes.
        return poses.start(world_actions,{sizeof(WorldUniform),sizeof(WorldModelUniform)},
                           reuse_pose_page ? &LV.world_sample_pose_page : nullptr);
    }

    template<std::size_t Words>
    NativeBufferSlice field(const std::array<std::uint32_t,Words> &metadata) {
        if (!fields.start(field_groups,{sizeof(metadata)})) return {};
        return fields.append(metadata);
    }
};

// A single ordered frontier shared by source and sampled world draws. A
// snapshot moves earlier only across draws that cannot touch its samples.
class WorldRenderPass {
    static constexpr unsigned draw_limit=32;
    static constexpr unsigned wide_field_limit=world_field_wide_max;
    static_assert(wide_field_limit<=draw_limit);
    At1HalRenderPass pass_{};
    At1HalEncoder pass_encoder_{};
    NativePassCommands commands_;
    std::array<At1HalTextureView,3> views_{};
    At1HalEncoder encoder_{};
    WorldAttachments attachments_{};
    std::array<WorldPaint,draw_limit> pending_;
    unsigned pending_count_{};
    bool batch_=batch_world_snapshots();
    bool copy_union_=os::env("AT1_WORLD_COPY_SEPARATE_QA")!="1";
    bool persist_field_bindings_=os::env("AT1_WORLD_FIELD_UNCACHED_QA")!="1";
    bool pair_strips_=os::env("AT1_WORLD_FIELD_STRIP_PAIR_QA")!="0";
    bool tagged_fields_=os::env("AT1_WORLD_FIELD_CLEAR_QA")!="1";
    bool copy_full_field_clear_=os::env("AT1_WORLD_FIELD_COPY_CLEAR_QA")=="1";
    const bool wide_fields_;
    const bool fused_waves_=!wide_fields_ && os::env("AT1_WORLD_FIELD_FUSED_WAVES_QA")!="0";
    const bool residual_waves_=fused_waves_ && os::env("AT1_WORLD_FIELD_RESIDUAL_QA")!="0";
    unsigned field_limit() const { return wide_fields_ || fused_waves_ ? wide_field_limit : field_batch_max; }
    static constexpr unsigned first_world_tag=2;
    unsigned next_field_tag_=first_world_tag;
    FieldBatch field_;
    SceneBindings field_inputs_;
    scene_snapshot_batch::AttachmentSnapshot<At1HalEncoder,At1HalTexture> color_snapshot_,exact_snapshot_;
    ReplayWorldUploads *replay_{};

    void end_pass() {
        if (!pass_) return;
        at1HalRenderPassEnd(pass_);
        at1HalRenderPassRelease(std::exchange(pass_,nullptr));
        commands_.reset();
        pass_encoder_=nullptr;
    }
    void release_prefix(unsigned count) {
        if (!count) return;
        const auto pending=std::span(pending_).first(pending_count_);
        for (const auto &run:pending.first(count)) run.release();
        pending_count_-=count;
        if (pending_count_) {
            // Transfer the retained handles to the front without releasing
            // either the suffix or its attachment lease.
            std::move(pending.begin()+count,pending.end(),pending.begin());
            return;
        }
        for (auto texture:{attachments_.color,attachments_.exact,attachments_.shadow,attachments_.depth_snapshot})
            if (texture) at1HalTextureRelease(texture);
        for (auto view:{attachments_.color_view,attachments_.exact_view,attachments_.depth_view,
                        attachments_.shadow_view,attachments_.depth_snapshot_view})
            if (view) at1HalTextureViewRelease(view);
    }
    void copies(At1HalEncoder enc,const WorldAttachments &target,std::span<const WorldPaint> runs) {
        // Each hoisted read is disjoint from earlier writes to that plane.
        // Both exact snapshot planes have four bytes per pixel.
        constexpr std::uint64_t padding_pixels=(16u<<10)/4;
        std::array<scene_snapshot_batch::Rect,draw_limit> regions;
        for (bool raw_depth:{false,true}) {
            auto &snapshot=raw_depth ? exact_snapshot_ : color_snapshot_;
            const auto source=raw_depth ? target.exact : target.color;
            const auto destination=raw_depth ? target.depth_snapshot : target.shadow;
            unsigned count=0;
            for (const auto &run:runs) {
                if (!(raw_depth ? run.copy_depth : run.copy_color)) continue;
                if (snapshot.covers(enc,source,destination,run.bounds)) {
                    if (raw_depth) ++depth_snapshot_reuses;
                    continue;
                }
                regions[count++]=run.bounds;
            }
            bool copied=false;
            scene_snapshot_batch::emit_copy_regions(std::span(regions).first(count),[&](auto box) {
                auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
                from.texture=source;
                to.texture=destination;
                from.origin=to.origin={box.x,box.y,0};
                const At1HalExtent3D extent{box.w,box.h,1};
                at1HalEncoderCopyTextureToTexture(enc,&from,&to,&extent);
                copied=true;
                ++(raw_depth ? depth_copies : color_copies);
                snapshot.record(enc,source,destination,box);
            },copy_union_ ? padding_pixels : 0);
            if (copied) at1HalEncoderPrepareSampledView(enc,raw_depth ? target.depth_snapshot_view : target.shadow_view);
        }
    }
    bool begin(At1HalEncoder encoder,const WorldAttachments &target) {
        const std::array views{target.color_view,target.exact_view,target.depth_view};
        // Lookahead is bounded by draw_limit, but a dependency-free pass is
        // not. Only an attachment/encoder change or a real read/write frontier
        // ends it; an arbitrary draw count discards all cached GPU state.
        if (pass_encoder_!=encoder || views_!=views) end_pass();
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
            ++pass_count;
        }
        ++draw_count;
        return true;
    }
    unsigned disjoint_prefix(std::span<const WorldPaint> runs) {
        for (unsigned i=1;i<runs.size();++i) {
            ++tested_frontiers;
            if (std::ranges::any_of(runs.first(i),[&](const WorldPaint &prior) {
                return runs[i].snapshot_after(prior);
            })) { ++overlap_frontiers; return i; }
        }
        return static_cast<unsigned>(runs.size());
    }
    bool paint(const WorldPaint &run) {
        // Scissor is the hardware write bound, including every alpha/Z
        // subpass. A write elsewhere cannot stale this copied rectangle.
        const auto &sc=run.scissor;
        const scene_snapshot_batch::Rect writes{sc[0],sc[1],sc[2],sc[3]};
        if (run.writes & scene_snapshot_batch::color) color_snapshot_.written(writes);
        if (run.writes & scene_snapshot_batch::depth) exact_snapshot_.written(writes);
        return run.paint(commands_,binding_audit);
    }
    bool snapshot(std::span<const WorldPaint> runs) {
        copies(encoder_,attachments_,runs);
        if (!begin(encoder_,attachments_)) return false;
        for (const auto &run:runs) if (!paint(run)) return false;
        draw_count+=static_cast<unsigned>(runs.size())-1;
        if (runs.size()>1) { ++snapshot_groups; snapshot_grouped_runs+=static_cast<unsigned>(runs.size()); }
        end_pass();
        return true;
    }
    template<unsigned Capacity>
    unsigned resolve_field(std::span<const WorldPaint> runs) try {
        constexpr auto sampled=At1HalTextureUsage_TextureBinding;
        if (!(at1HalTextureGetUsage(attachments_.color)&sampled) ||
            !(at1HalTextureGetUsage(attachments_.exact)&sampled)) return 0;
        struct Wave {
            scene_snapshot_batch::Rect bounds{};
            std::uint64_t samples{};
            unsigned count{},fitting{};
        };
        constexpr auto area_limit=field_sample_bytes/8;
        std::array<std::uint32_t,8+8*Capacity> metadata{};
        const auto plan=[&](std::span<const WorldPaint> inputs,unsigned first_slot,std::uint64_t base,
                            unsigned minimum=4) {
            Wave wave;
            scene_snapshot_batch::Rect bounds{};
            std::uint64_t samples=0;
            for (const auto &run:inputs) {
                const auto area=run.bounds.area();
                if (area>area_limit-samples) break;
                const auto box=run.bounds;
                auto *entry=metadata.data()+8+8*(first_slot+wave.fitting);
                entry[0]=box.x; entry[1]=box.y; entry[2]=box.w; entry[3]=box.h;
                entry[4]=static_cast<std::uint32_t>(base+samples);
                samples+=area;
                bounds=scene_snapshot_batch::unite(bounds,box);
                ++wave.fitting;
                if (wave.fitting>=minimum && bounds.area()<=samples && bounds.area()*wave.fitting<=samples*8u) {
                    wave.bounds=bounds;
                    wave.samples=samples;
                    wave.count=wave.fitting;
                }
            }
            return wave;
        };
        const auto first_runs=fused_waves_ ? runs.first(std::min<std::size_t>(runs.size(),field_batch_max)) : runs;
        const auto first=plan(first_runs,0,0);
        field_area_stops+=first.fitting<first_runs.size();
        field_density_stops+=first.count<first.fitting;
        if (!first.count || !field_.bind_live(attachments_.color_view,attachments_.exact_view)) return 0;
        Wave second;
        const unsigned second_minimum=residual_waves_ ? 1u : 4u;
        if (fused_waves_ && runs.size()>=first.count+second_minimum) {
            const auto suffix=runs.subspan(first.count);
            // The longest ordinary wave still wins. A shorter prefix here
            // would have copied both live planes at the next frontier.
            const auto candidate=plan(suffix.first(std::min<std::size_t>(suffix.size(),field_batch_max)),
                                      first.count,first.samples,second_minimum);
            const auto total=first.samples+candidate.samples;
            const auto dispatch_area=2ull*((std::max(first.bounds.w,candidate.bounds.w)+7)&~7u)*
                ((std::max(first.bounds.h,candidate.bounds.h)+7)&~7u);
            if (candidate.count && total<=area_limit && first.bounds.area()+candidate.bounds.area()<=area_limit &&
                dispatch_area<=total*8) second=candidate;
        }
        const auto admitted=first.bounds;
        auto extra=second.bounds;
        const bool residual=second.count && second.count<4;
        if (residual && extra.x>=admitted.x && extra.y>=admitted.y &&
            extra.x+extra.w<=admitted.x+admitted.w && extra.y+extra.h<=admitted.y+admitted.h)
            extra={}; // the first rectangle can fold both ordered ranges
        const auto count=first.count+second.count;
        const auto admitted_pixels=first.samples+second.samples;
        metadata[0]=count;
        const auto tag=tagged_fields_ ? (next_field_tag_>255u ? first_world_tag : next_field_tag_) : 1u;
        metadata[1]=tag;
        // Both waves have distinct compact sample addresses. The second
        // result rectangle owns only pixels outside the first rectangle.
        metadata[2]=extra.h;
        metadata[3]=extra.area() ? first.count : 0;
        metadata[4]=admitted.x; metadata[5]=admitted.y; metadata[6]=admitted.w; metadata[7]=admitted.h;
        metadata[13]=extra.x; metadata[14]=extra.y; metadata[15]=extra.w;
        // Pending field work is recorded outside the live render pass.
        // Copy replay metadata before the gather can read the first slice.
        field_.metadata=replay_ ? field_.groups.bind(replay_->field(metadata)) : field_.groups.bind(metadata);
        if (!field_.metadata) return 0;
        const auto release=[](FieldBatch *field) { field->reset(); };
        const std::unique_ptr<FieldBatch,decltype(release)> leased(&field_,release);
        const bool dynamic=g_gpu.field_dynamic_meta;
        const auto meta=field_.metadata.slice;
        struct GatherBindings {
            std::array<At1HalBindGroup,Capacity> groups{};
            std::array<bool,Capacity> allocated{};
            ~GatherBindings() {
                for (unsigned i=0;i<groups.size();++i) if (groups[i]) {
                    if (allocated[i]) memlog::del_group(groups[i]);
                    else at1HalBindGroupRelease(groups[i]);
                }
            }
        } bindings;
        for (unsigned i=0;i<count;++i) {
            const auto camera=runs[i].camera_slice;
            const auto create=[&] {
                At1HalBindGroupEntry e[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
                meta.bind(e[0]);
                if (dynamic) e[0].offset=0;
                e[1].binding=1; e[1].buffer=g_gpu.field_samples; e[1].size=field_sample_bytes;
                e[2].binding=2; camera.bind(e[2]); e[2].offset=0;
                auto d=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
                d.layout=g_gpu.world_field_layout; d.entryCount=std::size(e); d.entries=e;
                return memlog::new_group(LV.ctx.device,&d);
            };
            if (dynamic) {
                SceneBindingKey key{};
                key.arena=meta.buffer; key.view=camera.buffer;
                bool hit=false;
                bindings.groups[i]=field_inputs_.get(key,create,hit);
                binding_audit.field_inputs.record(hit);
                if (bindings.groups[i]) at1HalBindGroupAddRef(bindings.groups[i]);
            } else {
                // Static metadata requests a new per-batch group. The
                // shared camera page can still serve multiple draws.
                for (unsigned j=0;j<i;++j)
                    if (runs[j].camera_slice.buffer==camera.buffer) {
                        bindings.groups[i]=bindings.groups[j];
                        at1HalBindGroupAddRef(bindings.groups[i]);
                        break;
                    }
                const bool hit=bindings.groups[i];
                if (!hit) {
                    bindings.groups[i]=create();
                    bindings.allocated[i]=true;
                }
                binding_audit.field_inputs.record(hit);
            }
            if (!bindings.groups[i]) return 0;
        }
        field_.bounds=admitted;
        field_.extra_bounds=extra;
        field_.sample_count=admitted_pixels;
        field_.direct=true;
        std::array<At1HalRenderPassColorAttachment,2> colors{
            AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        const auto meta_offset=field_.metadata.offset;
        if (!tagged_fields_ || tag==first_world_tag) {
            // All addresses must be cleared on encoder entry or tag wrap:
            // a later batch may expose lanes beyond the previous high water.
            const auto bytes=tagged_fields_ ? field_sample_bytes : admitted_pixels*8;
            const bool compute=tagged_fields_ && !copy_full_field_clear_ && record_world_field_clear(encoder_);
            if (!compute) at1HalEncoderClearBuffer(encoder_,g_gpu.field_samples,0,bytes);
            ++field_clear_calls;
            field_compute_clears+=compute;
            field_clear_bytes+=bytes;
        }
        if (tagged_fields_) next_field_tag_=tag+1;
        record_ordered_field(encoder_,attachments_.pass(colors,depth),field_,
            runs.front().vertices,nullptr,g_gpu.world_field_gather,count,[&](unsigned i) {
                const auto &r=runs[i];
                OrderedFieldDraw draw{r.scissor.data(),r.count,r.first,r.material,r.vertices};
                draw.camera_samples=bindings.groups[i]; draw.material_offsets=r.material_offsets;
                draw.camera_sample_offsets=dynamic ? std::array{meta_offset,r.camera_offset} : std::array{r.camera_offset,0u};
                draw.camera_sample_count=dynamic ? 2u : 1u;
                return draw;
            });
        // Resolve only touches its one or two bounded rectangles. Preserve
        // copies outside them; an overlapping read still gets a fresh copy.
        for (const auto box:{admitted,extra}) {
            color_snapshot_.written(box);
            exact_snapshot_.written(box);
        }
        pass_count+=2;
        draw_count+=count;
        ++field_groups;
        field_full_groups+=first.count==(fused_waves_ ? field_batch_max : Capacity);
        field_wide_groups+=count>field_batch_max;
        field_fused_waves+=second.count>=4;
        if (residual) { ++field_residual_waves; field_residual_runs+=second.count; }
        field_runs+=count;
        for(const auto &run:runs.first(count)) if(run.strip_pair) {
            ++field_strip_gathered;
            field_strip_saved_pixels+=run.bounds.area();
        }
        field_sample_pixels+=admitted_pixels;
        return count;
    } catch (const std::bad_alloc &) { return 0; } catch (const std::runtime_error &) { return 0; }

    unsigned submit_prefix(std::span<const WorldPaint> runs) {
        const bool field=runs.front().field;
        if (field && runs.size()>=4) {
            // Keep one metadata width for the entire sampled pose. Its
            // existing dynamic binding caches use a fixed range per page.
            const auto count=field_limit()==wide_field_limit ? resolve_field<wide_field_limit>(runs) : resolve_field<field_batch_max>(runs);
            if (count) return count;
        }
        if (field && fused_waves_) runs=runs.first(std::min<std::size_t>(runs.size(),field_batch_max));
        const unsigned count=field ? disjoint_prefix(runs) : static_cast<unsigned>(runs.size());
        return snapshot(runs.first(count)) ? count : 0;
    }
    bool flush() {
        end_pass();
        auto runs=std::span<const WorldPaint>(pending_).first(pending_count_);
        while (!runs.empty()) {
            const auto count=submit_prefix(runs);
            if (!count) { release_prefix(pending_count_); return false; }
            runs=runs.subspan(count);
        }
        release_prefix(pending_count_);
        return true;
    }
public:
    unsigned pass_count{},draw_count{},color_copies{},depth_copies{},storage_runs{},hardware_z_runs{};
    unsigned depth_snapshot_reuses{};
    unsigned tested_frontiers{},overlap_frontiers{},snapshot_groups{},snapshot_grouped_runs{},field_groups{},field_runs{};
    unsigned field_clear_calls{},field_compute_clears{},field_full_groups{},field_area_stops{},field_density_stops{};
    unsigned field_strip_candidates{},field_strip_gathered{},field_wide_groups{},field_fused_waves{};
    unsigned field_residual_waves{},field_residual_runs{};
    std::array<unsigned,4> field_strip_proofs{};
    std::uint64_t field_sample_pixels{},field_clear_bytes{},field_strip_saved_pixels{};
    WorldMaterialCensus *census{};
    WorldStripCensus *strip_census{};
    WorldBindingTelemetry binding_audit;
    bool can_resolve_field() const {return batch_ && g_gpu.world_field_gather;}
    bool persist_field_bindings() const {return persist_field_bindings_;}
    bool pair_field_strip(const WorldMesh &mesh,const WorldUniform &state,const scene_source::Camera &camera) {
        if (mesh.source->topology!=scene_source::WorldTopology::strip || mesh.count!=6) return false;
        ++field_strip_candidates;
        if (!pair_strips_) return false;
        const auto result=certify_world_strip(mesh,state,camera);
        ++field_strip_proofs[static_cast<unsigned>(result)];
        return result==WorldStripProof::accepted;
    }
    void trace_field_strips(const char *route,std::uint64_t frame) const {
        if (!field_strip_candidates && !field_groups) return;
        std::fprintf(stderr,"[world-field-strips] route=%s frame=%llu enabled=%u candidates=%u shape_refused=%u chart_refused=%u raster_refused=%u certified=%u gathered=%u saved_pixels=%llu full_groups=%u area_stops=%u density_stops=%u cap=%u wide_groups=%u fused_waves=%u residual_waves=%u residual_runs=%u clear_calls=%u clear_compute=%u clear_bytes=%llu\n",
            route,static_cast<unsigned long long>(frame),unsigned(pair_strips_),field_strip_candidates,
            field_strip_proofs[0],field_strip_proofs[1],field_strip_proofs[2],field_strip_proofs[3],
            field_strip_gathered,static_cast<unsigned long long>(field_strip_saved_pixels),
            field_full_groups,field_area_stops,field_density_stops,field_limit(),field_wide_groups,field_fused_waves,
            field_residual_waves,field_residual_runs,field_clear_calls,field_compute_clears,static_cast<unsigned long long>(field_clear_bytes));
    }
    // The source owner transfers this state only within its logical submit.
    // Any prefix split still starts a fresh domain with a complete clear.
    void reset_field_domain(unsigned next=first_world_tag) {
        next_field_tag_=std::max(next,first_world_tag);
    }
    unsigned field_domain() const { return next_field_tag_; }
    explicit WorldRenderPass(WorldMaterialCensus *audit=nullptr,ReplayWorldUploads *replay=nullptr)
        : wide_fields_(os::env(replay ? "AT1_WORLD_FIELD_WIDE_QA" : "AT1_WORLD_SOURCE_FIELD_WIDE_QA")=="1"),
          replay_(replay),census(audit) {}
    WorldRenderPass(const WorldRenderPass &) = delete;
    ~WorldRenderPass() { end_pass(); release_prefix(pending_count_); }
    bool close() {
        const auto ok=flush();
        // Import, non-World draw, encoder split, or any other external
        // user of the attachments is outside this recorder's proof.
        color_snapshot_.invalidate();
        exact_snapshot_.invalidate();
        return ok;
    }
    bool record(At1HalEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        // Unsnapped draws can trail a snapshot frontier in order, but must
        // never slip into the field gather (which has no such draw mode).
        if (!run.snapshot_reads() && (!pending_count_ || pending_[0].field)) {
            if (pending_count_ && !flush()) return false;
            if (!begin(encoder,target)) return false;
            return paint(run);
        }
        if (!batch_) {
            if (!flush()) return false;
            copies(encoder,target,std::span(&run,1));
            if (!begin(encoder,target)) return false;
            const bool ok=paint(run);
            end_pass();
            return ok;
        }
        if (pending_count_ && (encoder_!=encoder || attachments_!=target ||
            pending_[0].field!=run.field || (!run.field && pending_count_==draw_limit)) && !flush()) return false;
        if (run.field && pending_count_==field_limit()) {
            // Only the full lookahead is a limit here. Keep any unsubmitted
            // suffix for the next compatible draw on this exact target.
            const auto count=submit_prefix(std::span(pending_).first(pending_count_));
            if (!count) { release_prefix(pending_count_); return false; }
            release_prefix(count);
        }
        if (pending_count_ && !run.field && run.snapshot_reads()) {
            ++tested_frontiers;
            if (std::ranges::any_of(std::span(pending_).first(pending_count_),[&](const WorldPaint &prior) {
                return run.snapshot_after(prior);
            })) {
                ++overlap_frontiers;
                if (!flush()) return false;
            }
        }
        // A target/limit cut may have emptied the frontier while admitting
        // an unsnapped draw. Start the ordinary live pass in that case.
        if (!pending_count_ && !run.snapshot_reads()) {
            if (!begin(encoder,target)) return false;
            return paint(run);
        }
        if (!pending_count_) {
            end_pass();
            encoder_=encoder;
            attachments_=target;
            for (auto texture:{target.color,target.exact,target.shadow,target.depth_snapshot})
                if (texture) at1HalTextureAddRef(texture);
            for (auto view:{target.color_view,target.exact_view,target.depth_view,target.shadow_view,target.depth_snapshot_view})
                if (view) at1HalTextureViewAddRef(view);
        }
        run.retain();
        pending_[pending_count_++]=run;
        return true;
    }
};

struct WorldPhaseCamera {
    bool sampled{},valid{};
    scene_source::Camera camera;
    WorldCameraLease binding;
};

bool record_world_instance(At1HalEncoder encoder,WorldRenderPass &world_pass,SceneBindings &transient_bindings,
        const WorldInstance &node,
        const SceneWorldDraw &sample,Gen &target,At1HalTexture color,At1HalTextureView color_view,
        At1HalTextureView depth_view,bool exact_attachment_compare,const WorldModelUniform *sampled_program=nullptr,
        const std::shared_ptr<const WorldUvResident> &sampled_uv={},ReplayWorldUploads *replay=nullptr,
        WorldPhaseCamera *phase_camera=nullptr) {
    std::optional<WorldDrawParameters> evaluated;
    // The original source draw already prepared this exact target's pose at
    // admission. Re-evaluating it repeats particle transforms and floor-plane
    // certification. Interpolated/replayed poses still evaluate their sample.
    const bool original=&sample==&node.source && !replay;
    const auto &state=phase_camera || original ? node.state : evaluated.emplace(world_uniform(sample,target,*node.mesh));
    const auto &sample_camera=phase_camera ? phase_camera->camera : sample.object.source.camera;
    auto program=sampled_program ? *sampled_program : node.program_state;
    if (!sampled_uv && sample.object.program && sample.object.program->uv && !world_pass.close()) return false;
    const auto uv=sampled_uv ? sampled_uv : sample.object.program ?
        (replay ? retained_world_uv_value(sample.object.program->uv) :
                  resolve_world_uv_value(encoder,sample.object.program->uv)) : nullptr;
    if(uv) {
        program.info[2]=unsigned(uv->value.slice.offset/16);
        program.info[3]=0x80000000u|program.info[2];program.eye[3]=0;
    }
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
    auto look=node.material->look;
    if (look.native_compose && look.ztest && !look.storage_depth && exact_attachment_compare && !force_snapshot_z())
        look.hardware_z=true;
    const bool destination=(look.native_compose && !node.material->setup[51]) || look.gs_source_over;
    const bool exact=scene_copy_exact_depth(look) && !look.hardware_z;
    const auto &sc=node.scissor;
    const bool particle=(unsigned(state.xy_kind[2])&4u)!=0;
    std::optional<WorldUniform> packed_particle;
    const auto pose=[&]() -> const WorldUniform & {
        if (!particle) return state;
        if (!packed_particle) packed_particle=pack_world_particle_parameters(state);
        return *packed_particle;
    };
    scene_snapshot_batch::Rect bounds{sc[0],sc[1],sc[2],sc[3]};
    if ((destination || exact) && !state.parameters[2] && !program.info[1] && state.xy_kind[3]<2.f)
        bounds=particle ? particle_sample_bounds(bounds,pose()) : world_sample_bounds(node,state,sample_camera);
    if (!bounds.area()) return true;
    auto uniform=node.uniform.slice;
    auto program_uniform=node.program_uniform.slice;
    const bool dirty_state=state!=node.state,dirty_program=program!=node.program_state;
    const bool replay_dirty=replay && (dirty_state || dirty_program);
    if (replay_dirty) {
        if (!replay->poses.started() && !world_pass.close()) return false;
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
        camera=world_camera_parameters(sample_camera);
        if (!camera) return false;
        if (phase_camera) phase_camera->binding=*camera;
    }
    if (phase_camera) camera=&phase_camera->binding;
    if(!camera)return false;
    const auto camera_offset=static_cast<std::uint32_t>(camera->slice.offset);
    const auto *shadow=replay ? LV.replay_scratch.shadow.get() : scene_shadow(target,destination);
    if (destination && !shadow) return false;
    SceneBindingKey key{node.material->buffer.get(),node.mesh->local.get(),uniform.buffer,
        node.material->replacement ? node.material->replacement->storage.get() : node.texture ? node.texture->pixels : LV.dummy_buf,
        node.texture ? node.texture->levels : LV.dummy_buf,LV.dummy_view,
        destination ? shadow->view : LV.dummy_view,
        exact ? target.depth_owner->snapshot_view : LV.dummy_depth_view,true,program_uniform.buffer,
        uv ? uv->value.slice.buffer : LV.dummy_buf,uv ? uv->value.slice.buffer : LV.dummy_buf};
    const auto &z=*target.depth_owner;
    const WorldAttachments attachments{color,z.integer,shadow ? shadow->texture : nullptr,z.snapshot,color_view,z.integer_view,
        look.storage_depth ? nullptr : depth_view,shadow ? shadow->view : nullptr,z.snapshot_view};
    WorldPaint paint;
    const bool clipped=state.floor_info[0]!=0;
    if (clipped && !node.mesh->clipped_vertices) return false;
    const auto draw_count=clipped ? (state.floor_info[1]+state.floor_info[0]-2u)*3u : node.mesh->count;
    if (clipped && draw_count>node.mesh->clipped_count) return false;
    paint.vertices=clipped ? node.mesh->clipped_vertices.get() : node.mesh->vertices.get();
    paint.material_offsets={static_cast<std::uint32_t>(uniform.offset),static_cast<std::uint32_t>(program_uniform.offset)};
    paint.camera=camera->group.get();
    paint.camera_slice=camera->slice;
    paint.camera_offset=camera_offset;
    paint.scissor=sc; paint.bounds=bounds;
    paint.copy_color=destination; paint.copy_depth=exact;
    paint.blend=look.blend && (look.src==kConst || look.src==kInvConst || look.dst==kConst || look.dst==kInvConst);
    paint.blend_constant=look.constant;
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
        if (writes_depth(mode,depth_only,alpha_only)) paint.writes|=scene_snapshot_batch::depth;
    };
    Run run{};run.look=look;run.vertices=step;run.shapes=1;
    const auto path=particle ? (program.info[1] ? WorldPath::particle_model : WorldPath::particle)
                             : (program.info[1] ? WorldPath::model : WorldPath::field);
    if (split_draws(look)) record_split_shapes(run,look,0,prepare,path);
    else prepare(pipeline_for(look,false,false,nullptr,PipelineUse::Draw,path),look,false,false,0,step);
    if (!valid) return false;
    const auto instances=1u+unsigned(state.parameters[2]!=0.f);
    const auto run_count=instances*(draw_count/step);
    world_pass.storage_runs+=look.storage_depth ? run_count : 0;
    world_pass.hardware_z_runs+=look.hardware_z ? run_count : 0;
    const auto *setup=node.material->setup.data();
    // Resident MODULATE/RGBA clamps channels before the two-word field
    // sample packs them. A fogged source must also stay in the byte domain.
    // These texture reads are from an immutable decoded buffer; the live
    // executor flushes before encoding a decoder write.
    constexpr unsigned modulated_rgba=2u|8192u;
    const bool byte_fog=!(setup[0]&4u) ||
        (node.mesh->byte_fog && sample.object.fog>=0.f && sample.object.fog<=255.f);
    constexpr unsigned sprite_chart=4u|262144u;
    const bool sprite=node.mesh->source->topology==scene_source::WorldTopology::rectangle;
    const bool field_material=!clipped && destination && exact && !look.storage_depth && instances==1 &&
        !program.info[1] && !(unsigned(state.xy_kind[2])&4u) &&
        !node.material->replacement && node.texture && (setup[0]&modulated_rgba)==modulated_rgba && byte_fog &&
        field_capture_material(look,setup,sprite ? sprite_chart : 0u);
    const auto sprite_box=field_material && sprite ?
        world_sprite_field_bounds(*node.mesh,state,sample_camera,sc) : std::nullopt;
    const bool eligible_field=field_material && (node.mesh->arity==3 || sprite_box.has_value()) &&
        (sprite_box ? sprite_box->area() : bounds.area())<=field_sample_bytes/8;
    paint.field=eligible_field && world_pass.can_resolve_field();
    if (paint.field && sprite_box) paint.bounds=*sprite_box;
    if (world_pass.strip_census && paint.field) world_pass.strip_census->add(sample.object);
    paint.strip_pair=paint.field && world_pass.pair_field_strip(*node.mesh,state,sample_camera);
    // Keep both original triangle indices and their per-triangle shader
    // attributes. Exact top-left ownership lets them share one sample lane.
    if (paint.strip_pair) paint.count=6;
    bool hit=false;
    auto &recording_bindings=replay_dirty ? replay->materials : transient_bindings;
    if (paint.field) {
        paint.serial_key=key;
        paint.serial_bindings=&recording_bindings;
        key.destination=LV.dummy_view;
        key.depth=LV.dummy_depth_view;
        // Do not keep a transient pose page or a previous texture revision
        // in this one-slot material cache. The exact binding retains every
        // resource until it is replaced or the resident material retires.
        const bool stable=world_pass.persist_field_bindings() && uniform.buffer==node.uniform.slice.buffer &&
            program_uniform.buffer==node.program_uniform.slice.buffer &&
            node.texture==node.material->texture;
        const auto create=[&]{return create_scene_material_group(key);};
        const bool stable_sample=world_pass.persist_field_bindings() && replay_dirty && replay->reuse_pose_page &&
            dirty_state && !dirty_program && !sample.object.program && node.texture==node.material->texture;
        if (stable || stable_sample) {
            auto &binding=stable_sample ? node.material->sample_field_binding : node.material->field_binding;
            if (!binding) binding=std::make_shared<WorldFieldBinding>();
            paint.material=binding->get(key,create,hit);
            world_pass.binding_audit.field_material.record(hit);
        } else {
            paint.material=recording_bindings.get(key,create,hit);
            world_pass.binding_audit.field_ephemeral.record(hit);
        }
    } else {
        auto *bindings=&recording_bindings;
        if (!replay_dirty && !destination && !exact && node.texture==node.material->texture) {
            if (!node.material->bindings) node.material->bindings=std::make_shared<SceneBindings>();
            bindings=node.material->bindings.get();
        }
        paint.material=bindings->get(key,[&]{return create_scene_material_group(key);},hit);
        world_pass.binding_audit.serial_material.record(hit);
    }
    if (!paint.material) return false;
    // Closing a pending field group can create serial bindings in this same
    // cache. Keep the incoming material alive until each primitive is encoded
    // or retained by the frontier, including a close between its primitives.
    at1HalBindGroupAddRef(paint.material);
    const std::unique_ptr<std::remove_pointer_t<At1HalBindGroup>,decltype(&at1HalBindGroupRelease)>
        material_lease(paint.material,at1HalBindGroupRelease);
    if (world_pass.census) world_pass.census->add(node,run_count,eligible_field);
    for (paint.instance=0;paint.instance<instances;++paint.instance)
    for (paint.first=0;paint.first<draw_count;paint.first+=paint.count)
        if (!world_pass.record(encoder,attachments,paint)) return false;
    return true;
}

namespace {
bool held_field_material(const OrderedSceneFrame::Draw &draw,std::span<const Vtx> vertices,
        const OrderedSceneFrame &tape,scene_snapshot_batch::Rect box) {
    if (!draw.destination || draw.self_source || ((draw.setup[0]&2u) && !draw.texture) || draw.run.shapes!=1 ||
        draw.run.look.storage_depth || draw.setup[51] || !std::ranges::all_of(vertices,[](const Vtx &v) {
            return std::isfinite(v.x) && std::isfinite(v.y);
        })) return false;
    // Held compatibility actions sample the exact source material. Only
    // plain materials enter the shared field gather; special charts keep
    // their ordinary ordered painter path.
    const auto &words=draw.setup;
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
// Resident World may use the same gather arena, so it ends the retained wave
// even when its actual draw uses native attachment snapshots.
std::vector<HeldFieldWave> plan_held_fields(const OrderedSceneFrame &tape,
        std::span<const OrderedSceneFrame::Action> actions,
        std::span<const Vtx> vertices,std::span<const std::uint32_t> starts,
        std::span<const HeldFieldWave::Box> sampled,std::span<const std::uint8_t> admitted={}) {
    constexpr unsigned max_stack=128; // bound per-fragment resolve work
    constexpr auto max_samples=field_sample_bytes/8;
    std::vector<HeldFieldWave> waves;
    std::vector<HeldFieldWave::Box> run;
    bool world_boundary=false;
    for (std::size_t i=0,n=0;i<actions.size();) {
        const auto *draw=std::get_if<OrderedSceneFrame::Draw>(&actions[i]);
        if (!draw) {
            world_boundary |= std::holds_alternative<OrderedSceneFrame::World>(actions[i]);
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
            if (!box.area() || box.area()>max_samples-pixels ||
                !(admitted.empty() ? held_field_material(*next,vertices.subspan(starts[n+j],next->run.vertices),tape,box) :
                  bool(admitted[n+j]))) break;
            run.push_back(box);
            pixels+=box.area(); bounds=scene_snapshot_batch::unite(bounds,box);
            // Do not make a large resolve pass for a sparse union or scan
            // substantially more shape entries than the gather rasterizes.
            if (j>=3 && bounds.area()<=pixels && bounds.area()*(j+1)<=pixels*8) {
                members=j+1; accepted_pixels=pixels; accepted=bounds;
            }
        }
        if (!members) { ++i; ++n; continue; }
        auto &dest=waves.empty() || world_boundary || accepted_pixels>max_samples-waves.back().pixels
            ? waves.emplace_back() : waves.back();
        world_boundary=false;
        dest.batches.push_back({i,n,dest.shapes.size(),members,accepted,{}});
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
    if(geometry)return true;
    auto candidate=std::make_shared<Geometry>();
    candidate->bindings=std::make_shared<SceneBindings>();
    std::vector<Vtx> vertices;
    std::vector<std::uint32_t> setups;
    std::vector<std::uint8_t> field;
    for(const auto &action:actions)if(const auto *draw=std::get_if<Draw>(&action)) {
        candidate->starts.push_back(static_cast<std::uint32_t>(vertices.size()));
        const auto si=static_cast<std::uint32_t>(setups.size()/kHwSetup);
        setups.insert(setups.end(),draw->setup.begin(),draw->setup.end());
        for(auto v:draw->vertices) {v.si=(v.si&0xc0000000u)|si;vertices.push_back(v);}
        const auto *sc=draw->run.scissor;
        std::array box{sc[0],sc[1],sc[2],sc[3]};
        if(draw->vertices.empty())return false;
        if(draw->destination || scene_copy_exact_depth(draw->run.look)) {
            const double ratio[]{double(width)/logical_w,double(height)/logical_h};
            for(unsigned axis=0;axis<2;++axis) {
                const auto at=[&](const Vtx &v){return double(axis ? v.y : v.x);};
                auto lo=at(draw->vertices.front()),hi=lo;
                for(const auto &v:draw->vertices) {lo=std::min(lo,at(v));hi=std::max(hi,at(v));}
                if(!std::isfinite(lo) || !std::isfinite(hi))continue;
                const auto first=std::max(double(box[axis]),std::floor(lo*ratio[axis])-1);
                const auto end=std::min(double(box[axis])+box[axis+2],std::ceil(hi*ratio[axis])+1);
                if(end<=first) {box[axis+2]=0;break;}
                box[axis]=static_cast<std::uint32_t>(first);box[axis+2]=static_cast<std::uint32_t>(end-first);
            }
        }
        candidate->bounds.push_back({box[0],box[1],box[2],box[3]});
        field.push_back(held_field_material(*draw,draw->vertices,*this,candidate->bounds.back()));
        bool ready=true;
        const auto pipeline=[&](At1HalRenderPipeline p,const Look &,bool,bool,std::uint32_t,std::uint32_t){ready &= p!=nullptr;};
        if(split_draws(draw->run.look))record_split_shapes(draw->run,draw->run.look,0,pipeline);
        else ready=pipeline_for(draw->run.look,false,false)!=nullptr;
        if(!ready)return false;
    }
    constexpr std::size_t budget=16ull<<20;
    if(vertices.size()*sizeof(Vtx)+setups.size()*4>budget)return false;
    if(!vertices.empty()) {
        candidate->vertex_count=vertices.size();
        candidate->vertices=upload_scene_range(device,encoder,std::as_bytes(std::span(vertices)),At1HalBufferUsage_Vertex);
        candidate->setups=upload_scene_range(device,encoder,std::as_bytes(std::span(setups)),At1HalBufferUsage_Storage);
        const std::array<float,4> view{float(logical_w),float(logical_h),float(height),0};
        candidate->view=upload_scene_range(device,encoder,std::as_bytes(std::span(view)),At1HalBufferUsage_Uniform);
        if(!candidate->vertices || !candidate->setups || !candidate->view)return false;
        if(field_capture_enabled() && field_pipelines_ok() && g_gpu.field_storage_alignment) {
            candidate->fields=plan_held_fields(*this,actions,vertices,candidate->starts,candidate->bounds,field);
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

static bool shared_world_camera_only(const WorldInstance &node,const WorldInstance &right,
        unsigned width,unsigned height,unsigned logical_w,unsigned logical_h,float projection) {
    const auto &a=node.source.object,&b=right.source.object;
    const auto &x=a.source,&y=b.source;
    // All interpolated non-camera inputs are held. Geometry, texture, UV
    // transform, setup and scissor already come from the left source.
    const auto same_bits=[](const auto &left,const auto &right) {
        return std::memcmp(&left,&right,sizeof left)==0;
    };
    return !a.program && !b.program && !a.floor_plane_count && !b.floor_plane_count && a.space!=scene_source::WorldSpace::particle && !a.extend_left &&
        x.version && x.version==y.version && x.kind==y.kind && x.anchor[3]==1.f && y.anchor[3]==1.f &&
        same_bits(x.anchor,y.anchor) && same_bits(x.billboard,y.billboard) && same_bits(a.model,b.model) &&
        a.tint==b.tint && same_bits(a.fog,b.fog) && scene_source::valid(x) && scene_source::valid(y) &&
        node.state.rect==std::array{float(logical_w),float(logical_h),float(height),projection} &&
        node.state.parameters[1]==float(width) && node.state.parameters[2]==0.f;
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
    for (const auto &action:actions) if (const auto *world=std::get_if<World>(&action)) {
        WorldEndpoints match;
        const auto &a=(*world)->source.object;
        const auto next=right.world_nodes.find({a.lifetime,a.instance});
        if (next!=right.world_nodes.end()) {
            const auto &b=next->second->source.object;
            if (a.space==b.space && a.source.camera.identity==b.source.camera.identity &&
                a.source.camera.generation==b.source.camera.generation)
                match={next->second.get(),a.model!=b.model,a.tint!=b.tint};
        }
        if (match.right && shared_world_camera_only(**world,*match.right,width,height,logical_w,logical_h,projection)) {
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
        }
        endpoints.push_back(match);
    }
    camera_pairs=std::move(pairs);
    world_endpoints=std::move(endpoints);
    prepared_action_count=actions.size();
    prepared_successor=right.identity;
    return true;
} catch (const std::bad_alloc &) { return false; }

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
        const ::at1::wgpu_scene::HeldSceneTarget &output,const SceneDepth &scratch) {
    const auto layout=output.layout();
    const At1HalExtent3D extent{layout.width,layout.height,1};
    copy_seed_plane(encoder,seed.color,output.color(),extent);
    if(seed.exact) copy_seed_plane(encoder,seed.exact,scratch.integer,extent);
    if(seed.depth) copy_seed_plane(encoder,seed.depth,output.depth(),extent,At1HalTextureAspect_DepthOnly);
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
    return record_sample(other,sample,encoders.front(),output,encoders.size()>1 ? &chunks : nullptr) ?
        chunks.used+1 : 0;
}

bool OrderedSceneFrame::record_sample(const MotionScene &other,::at1::scene_motion::Sample sample,
        At1HalEncoder encoder,const ::at1::wgpu_scene::HeldSceneTarget &output,ChunkProof *chunks) const try {
    const auto *right=dynamic_cast<const OrderedSceneFrame *>(&other);
    if (!right || !encoder || !(sample.span_ns>0 && sample.offset_ns>=0 && sample.offset_ns<=sample.span_ns) || device!=LV.ctx.device ||
        output.layout().width!=width || output.layout().height!=height || output.views().x_scale!=projection) return false;
    if (right->device!=device || right->continuity!=continuity ||
        right->width!=width || right->height!=height || right->logical_w!=logical_w ||
        right->logical_h!=logical_h || right->projection!=projection || right->scale!=scale) return false;
    if(!geometry || prepared_action_count!=actions.size() || prepared_successor.lock()!=right->identity)return false;
    using Box=scene_snapshot_batch::Rect;
    const auto begin=tail_trace::Clock::now();
    const auto actions=std::span(this->actions);
    const auto work=[](const Action &action) -> std::uint64_t {
        if (const auto *world=std::get_if<World>(&action))
            return std::max(1u,(*world)->mesh->count/std::max(1u,(*world)->mesh->arity));
        if (const auto *draw=std::get_if<Draw>(&action)) return std::max(1u,draw->run.shapes);
        return 1;
    };
    std::uint64_t total_work=0, prefix_work=0;
    std::size_t counted=0;
    if (chunks) {
        chunks->used=0;
        if (chunks->following.size()>=MotionScene::max_encoder_count) return false;
        for (unsigned j=0;j<chunks->following.size();++j) {
            const auto next=chunks->following[j];
            const auto prior=chunks->following.first(j);
            if (!next || next==encoder || std::ranges::find(prior,next)!=prior.end()) return false;
        }
        for (const auto &action:actions) total_work+=work(action);
    }
    ReplayWorldUploads uploads(device,encoder,actions);
    const auto starts=std::span(geometry->starts);
    const auto sampled=std::span(geometry->bounds);
    const auto &waves=geometry->fields;
    const auto &initial=seed;
    const auto scratch=native_replay_scratch(width,height);
    if(!scratch)return false;
    auto &target=*scratch;
    const auto *shadow=LV.replay_scratch.shadow.get();
    target.logical_w=logical_w;target.logical_h=logical_h;target.x_scale=projection;target.widescreen=projection<1.f;
    unsigned binding_creates=0,field_groups=0,field_members=0,gather_passes=0,snapshot_groups=0,joined=0;
    const float alpha=static_cast<float>(sample.alpha());
    scene_camera::SampleCache cameras;
    std::array<WorldPhaseCamera,camera_pair_limit> phase_cameras;
    unsigned phase_camera_worlds=0,phase_camera_pairs=0;
    std::size_t world_index=0;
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
            draw.texture ? draw.texture->pixels : LV.dummy_buf,draw.texture ? draw.texture->levels : LV.dummy_buf,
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
    WorldMaterialCensus world_census;
    const bool census=(trace || right->trace) && !world_census_traced;
    WorldRenderPass world_pass(census ? &world_census : nullptr,&uploads);
    const auto start_vertices=[&](At1HalRenderPass p) {
        commands.reset(p);
        commands.vertices(0,vb);
    };
    if (initial) {
        if(!record_motion_seed(encoder,*initial,output,*target.depth_owner)) return false;
    } else {
        rp=pass(true,false);
        if (!rp) return false;
        end_pass(rp);
    }
    // The replay scratch is reused with a different exclusive float plane
    // on each recording. Certify this pair from its own seed or the paired
    // zero clear above. Every Z16 value maps exactly to z / 2^24 in f32.
    const bool seed_z16=!initial || initial->exact_z16;
    bool exact_z16=seed_z16;
    const auto after_draw_depth=[&](const Look &look,const std::uint32_t *setup) {
        if (look.zwrite || look.two_pass || look.storage_depth)
            exact_z16 &= look.sloped_depth && !look.storage_depth && setup[23]<=0xffffu;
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
            while (counted<i) prefix_work+=work(actions[counted++]);
            const auto target_work=total_work*(chunks->used+1)/(chunks->following.size()+1);
            const bool within_world=i && std::holds_alternative<World>(actions[i-1]) && std::holds_alternative<World>(action);
            // Keep existing held-wave/snapshot dependencies intact. A nearby
            // World boundary is preferred to forcing a short field suffix.
            if (i && !batch_index && copied_until<=i && prefix_work>=target_work &&
                (!within_world || prefix_work>=target_work+8)) {
                finish_pass();
                if (!world_pass.close()) return false;
                encoder=chunks->following[chunks->used++];
                uploads.poses.select_encoder(encoder);
                uploads.fields.select_encoder(encoder);
            }
        }
        if (!std::holds_alternative<World>(action) && !world_pass.close()) return false;
        if (const auto i=std::get_if<Import>(&action)) {
            cached_depth={};
            finish_pass();
            if(!record_native_import(encoder,target,output.color(),actual.color,actual.depth,
                    i->packed.get(),i->layout,i->coverage.get(),i->plan,shadow)) return false;
            if (NativeImportPlan::area(i->plan.depth)) {
                const auto &z=i->plan.depth;
                const bool complete=!i->coverage && !i->layout.partial &&
                    z.x==0 && z.y==0 && z.width==width && z.height==height;
                const auto psm=i->layout.zpsm;
                exact_z16=(psm==0x32u || psm==0x3au) && (exact_z16 || complete);
            }
            continue;
        }
        if (const auto *canvas=std::get_if<Canvas>(&action)) {
            finish_pass();
            ++binding_creates;
            if (!replay_held_canvas(encoder,output.color(),actual.color,*canvas)) return false;
            continue;
        }
        if (const auto c=std::get_if<Copy>(&action)) {
            finish_pass();
            if (*c==Copy::source) {
                // Authored/native import work receives the live target, not
                // frozen feedback. Only a retained self-source draw can read
                // this lease, and the next copy unconditionally replaces it.
                bool read=false;
                for (auto at=i+1;!read && at<actions.size();++at) {
                    if (const auto next=std::get_if<Copy>(&actions[at]); next && *next==Copy::source) break;
                    if (const auto next=std::get_if<Draw>(&actions[at]); next && next->self_source) read=true;
                }
                if (!read) continue;
                make_source_snapshot(target);
                if (!target.source_snapshot_view) return false;
                copy(output.color(),target.source_snapshot);
            }
            continue;
        }
        if (const auto a=std::get_if<Authored>(&action)) {
            finish_pass();
            if (a->depth) { cached_depth={}; exact_z16=false; }
            const bool snapshot=a->depth && !native_memory_bridge.direct_depth_sync();
            if (snapshot) copy(target.depth_owner->integer,target.depth_owner->snapshot);
            auto &renderer=scene_motion_renderer();
            if(a->resident) {
                const auto found=right->authored_nodes.find({a->resident->source_lifetime(),a->resident->source_owner()});
                if(!renderer.record_sample(encoder,*a->resident,
                    found==right->authored_nodes.end() ? nullptr : found->second.get(),alpha,actual))return false;
            } else {
                const auto work=renderer.prepare(*a->group,actual,{0,255,255},::at1::effect_trig::source);
                if (!work || !renderer.record(encoder,*work)) return false;
            }
            if (a->depth) native_memory_bridge.sync_authored_depth(encoder,actual.depth,
                snapshot ? target.depth_owner->snapshot_view : nullptr,target.depth_owner->integer_view,width,height);
            continue;
        }
        if (const auto world=std::get_if<World>(&action)) {
            finish_pass(); cached_depth={};
            const auto &node=**world;
            if (world_index==world_endpoints.size()) return false;
            const auto &match=world_endpoints[world_index++];
            const auto *setup=node.material->setup.data();
            const bool attachment_compare=exact_z16 && setup[23]==0xffffu;
            if (match.camera_pair<phase_cameras.size()) {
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
                        before.camera=pair.left;after.camera=pair.right;after.local=before.local;
                        if (const auto sampled=scene_camera::evaluate_instance(before,after,alpha,&cameras)) {
                            phase.camera=sampled->camera;
                            phase.valid=true;
                            ++phase_camera_pairs;
                        }
                    }
                    if (phase.valid) {
                        if (!record_world_instance(encoder,world_pass,*geometry->bindings,node,node.source,target,
                                output.color(),actual.color,actual.depth,attachment_compare,&node.program_state,{},&uploads,&phase))
                            return false;
                        after_draw_depth(node.material->look,setup);
                        ++phase_camera_worlds;
                        continue;
                    }
                }
            }
            auto pose=node.source;
            auto program=node.program_state;
            std::shared_ptr<const WorldUvResident> sampled_uv;
            if (match.right) {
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
                    if (end.program && (node.source.object.program->uv || end.program->uv)) {
                        if (!world_pass.close()) return false;
                        sampled_uv=sample_world_uv_value(encoder,node.source.object.program->uv,end.program->uv,alpha);
                    }
                }
            }
            if (!record_world_instance(encoder,world_pass,*geometry->bindings,node,pose,target,
                    output.color(),actual.color,actual.depth,attachment_compare,&program,sampled_uv,&uploads))
                return false;
            after_draw_depth(node.material->look,setup);
            continue;
        }
        const auto &draw=std::get<Draw>(action);
        const auto &run=draw.run;
        const auto &look=run.look;
        const bool snapshots=draw.destination || scene_copy_exact_depth(look);
        if (!sampled[n].area()) { ++n; continue; }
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
                    commands.draw(d.run.vertices,starts[b.vertex+j],b.first+j);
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
        auto at=starts[n++];
        after_draw_depth(look,draw.setup.data());
        if (split_draws(look)) {
            record_split_shapes(run,look,at,paint);
        } else {
            auto count=run.vertices;
            if (!snapshots && !draw.self_source) for (;i+1<actions.size();++i,++n,++joined) {
                const auto *next=std::get_if<Draw>(&actions[i+1]);
                if (!next || next->destination || next->self_source || next->texture!=draw.texture ||
                    !(next->run.look==look) || starts[n]!=at+count ||
                    std::memcmp(run.scissor,next->run.scissor,sizeof run.scissor)) break;
                after_draw_depth(look,next->setup.data());
                count+=next->run.vertices;
            }
            paint(pipeline_for(look,false,false),look,false,false,at,count);
        }
        if (!valid) return false;
        if (look.zwrite || look.two_pass) cached_depth={};
    }
    finish_pass();
    if (!world_pass.close()) return false;
    if (census) {
        world_census.print(picture);
        world_census_traced=true;
    }
    if (trace || right->trace) {
        const auto ms=std::chrono::duration<double,std::milli>(tail_trace::Clock::now()-begin).count();
        std::fprintf(stderr,"[motion-replay] left=%llu right=%llu actions=%zu bindings=%u field_groups=%u field_shapes=%u gathers=%u disjoint_groups=%u joined=%u world_passes=%u world_runs=%u record_ms=%.3f world_color_copies=%u world_depth_copies=%u world_storage_runs=%u world_hardware_z_runs=%u seed_z16=%u world_frontiers_tested=%u world_frontiers_overlap=%u world_snapshot_groups=%u world_grouped_runs=%u world_fields=%u world_field_runs=%u world_field_pixels=%llu world_field_clears=%u world_field_compute_clears=%u world_field_clear_bytes=%llu\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(right->picture),actions.size(),
            binding_creates,field_groups,field_members,gather_passes,snapshot_groups,joined,world_pass.pass_count,world_pass.draw_count,ms,
            world_pass.color_copies,world_pass.depth_copies,world_pass.storage_runs,world_pass.hardware_z_runs,unsigned(seed_z16),
            world_pass.tested_frontiers,world_pass.overlap_frontiers,world_pass.snapshot_groups,world_pass.snapshot_grouped_runs,
            world_pass.field_groups,world_pass.field_runs,static_cast<unsigned long long>(world_pass.field_sample_pixels),
            world_pass.field_clear_calls,world_pass.field_compute_clears,static_cast<unsigned long long>(world_pass.field_clear_bytes));
        std::fprintf(stderr,"[motion-uploads] left=%llu right=%llu pose_slices=%u pose_payload=%llu pose_copy=%llu field_slices=%u field_payload=%llu field_copy=%llu\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(right->picture),
            uploads.poses.slices(),static_cast<unsigned long long>(uploads.poses.payload_bytes()),
            static_cast<unsigned long long>(uploads.poses.copy_bytes()),uploads.fields.slices(),
            static_cast<unsigned long long>(uploads.fields.payload_bytes()),static_cast<unsigned long long>(uploads.fields.copy_bytes()));
        if (phase_camera_worlds) std::fprintf(stderr,
            "[motion-camera-phase] left=%llu right=%llu shared_worlds=%u shared_camera_pairs=%u\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(right->picture),
            phase_camera_worlds,phase_camera_pairs);
        world_pass.binding_audit.trace("sample",picture);
        world_pass.trace_field_strips("sample",picture);
    }
    flush_world_parameters();
    return true;
} catch (const std::exception &error) {
    std::fprintf(stderr,"[motion-replay] refused: %s\n",error.what());
    return false;
}

} // namespace live

bool has_dirty_surfaces() { return live::native_memory_bridge.has_dirty_planes(); }
bool copy_resident_attachment(At1HalEncoder encoder,At1HalComputePass &pass,unsigned frontier,bool spare,
                         At1HalBuffer scratch,std::uint64_t scratch_bytes,const unsigned *read,const unsigned *write,unsigned scale,
                         const std::bitset<512> &reads,const std::bitset<512> &writes) {
    using namespace live;
    // The packed writer scheduled this exact pair of publications. An extra
    // destination, intervening operation, or COW needs the regular import.
    const auto cursor=LV.cursor;
    if(LV.ops.size()-cursor<2) return false;
    auto &publish=LV.ops[cursor];
    auto &import=LV.ops[cursor+1];
    if(publish.kind!=LOp::SourceWrite || import.kind!=LOp::MemoryImport ||
       publish.after!=frontier || import.after!=frontier ||
       !publish.memory_coverage || publish.memory_coverage!=import.memory_coverage ||
       !import.g || import.motion_host_import || import.memory_layout.color==import.memory_layout.depth ||
       !import.memory_layout.partial || (publish.memory_coverage->pages()&~writes).any()) return false;
    for(auto next=cursor+2;next<LV.ops.size() && LV.ops[next].after==frontier;++next)
        if(LV.ops[next].memory_coverage==publish.memory_coverage) return false;
    if(import.memory_layout.depth) {
        auto &g=*import.g;
        if(!g.depth_owner) return false;
        auto &z=*g.depth_owner;
        if(!native_memory_bridge.copy_resident_depth(encoder,pass,z.integer,z.integer_view,g.depth_view,import.memory_layout,
                                                  LV.ctx.queue,LV.ctx.tables,scratch,scratch_bytes,read,write,scale,reads,writes,
                                                  [&] { motion_before_z_write(encoder,import,spare); })) return false;
    } else if(!native_memory_bridge.copy_resident_color(encoder,pass,import.g->color,import.memory_layout,
                                                        LV.ctx.queue,scratch,scratch_bytes,read,write,scale,reads,writes)) return false;
    publish.kind=LOp::Absorbed;
    import.resident_copy=true;
    import.rect[0]=write[3]*scale; import.rect[1]=write[4]*scale;
    import.rect[2]=write[5]*scale; import.rect[3]=write[6]*scale;
    return true;
}
bool copy_native_attachment(At1HalEncoder encoder,At1HalComputePass &pass,At1HalBuffer scratch,
                       const unsigned *read,unsigned scale,const std::bitset<512> &pages) {
    return live::native_memory_bridge.copy_plane_to_scratch(encoder,pass,live::LV.ctx.queue,scratch,live::LV.ctx.tables,read,scale,pages);
}
At1HalBuffer gather_native_palette(At1HalEncoder encoder,At1HalComputePass &pass,
                                 At1HalBuffer records,unsigned first,unsigned count,unsigned scale,
                                 const std::bitset<512> &pages) {
    using namespace live;
    std::vector<native_memory::NativePlane> planes;
    if(!native_memory_bridge.collect_dirty_palette_sources(planes,pages,scale)) return nullptr;
    return native_texture_decoder.gather_latched(encoder,pass,records,first,count,planes);
}
bool dirty_surfaces_touch(const std::bitset<512> &pages) { return live::native_memory_bridge.dirty_planes_touch(pages); }

void export_dirty_surfaces(At1HalEncoder enc, const std::bitset<512> *required_pages) {
    using namespace live;
    if(!LV.ctx.device || !enc) return;
    Pg writes;
    if(native_memory_bridge.export_dirty(enc,LV.ctx.queue,LV.ctx.vram,LV.ctx.tables,required_pages,&writes))
        source_memory_written(writes);
}

void source_memory_written() { texture_import::invalidate(); }
void source_memory_written(const std::bitset<512> &pages) { texture_import::versions.write(pages); }
void source_palette_written(const std::uint32_t *record) { texture_import::versions.latch(record); }

static bool source_needs_decode(const std::uint32_t *setup,bool replacement) {
    if(!(setup[0]&2u) || replacement) return false;
    const auto mode=setup[41];
    if((mode&(4096u|live::kSurfaceOnlySource))==(4096u|live::kSurfaceOnlySource))return false;
    if((mode&(8u|256u)) && !setup[52]) return false;
    if((mode&4096u) && !((setup[52]>>1)&7u)) {
        const auto extent=source_texture_extent(setup);
        return extent.first>setup[44] || extent.second>setup[45];
    }
    return true;
}

static std::optional<live::Pg> native_texture_pages(const std::uint32_t *s) {
    using namespace live;
    if(!s || !(s[0]&2u)) return Pg{};
    Pg reads;
    const auto add=[&](unsigned bp,unsigned bw,unsigned psm,unsigned w,unsigned h) {
        Rect r;r.add(0,0,w-1,h-1);reads|=scene_pages(bp,bw,psm,r);
    };
    const auto tw=s[15]&255u,th=s[15]>>8;
    if(tw>11 || th>11) return std::nullopt;
    const auto [width,height]=source_texture_extent(s);
    add(s[12],s[13],s[14],width,height);
    const auto mip_count=std::min(6u,(s[52]>>1)&7u);
    for(unsigned level=1;level<=mip_count;++level) {
        const auto descriptor=s[52+level];
        const auto divisor=1u<<level;
        add(descriptor&0x3fffu,(descriptor>>14)&63u,s[14],
            std::max(1u,(width+divisor-1u)>>level),std::max(1u,(height+divisor-1u)>>level));
    }
    if(s[41]&128u) add(s[44],1,0,16,16); // direct, unlatched palette source
    return reads;
}

static live::Pg native_attachment_pages(const native_memory::Layout &l) {
    using namespace live;
    Rect r; r.add(0,0,l.logical_w-1,l.logical_h-1);
    const auto color=l.color ? scene_pages(l.fbp,l.fbw,l.fpsm,r) : Pg{};
    const auto depth=l.depth ? scene_pages(l.zbp,l.fbw,l.zpsm,r) : Pg{};
    return color|depth;
}

bool scene_palette_batch_disjoint(std::uint32_t through,const std::bitset<512> &reads) {
    using namespace live;
    std::array<std::uint32_t,9> previous{};
    for (auto i=LV.cursor;i<LV.ops.size() && LV.ops[i].after<=through;++i) {
        const auto &op=LV.ops[i];
        switch (op.kind) {
        case LOp::Absorbed: case LOp::WorldUv: case LOp::Copy:
        case LOp::SourceCopy: case LOp::SceneFork: case LOp::SceneSeal:
            continue; // no packed write or new source-memory owner
        case LOp::Draw: case LOp::World: case LOp::SceneCanvas:
            break;
        default:
            return false; // imports, frozen/resident transfers and authored callbacks
        }
        auto layout=op.memory_layout;
        if (op.kind==LOp::SceneCanvas) { layout.color=true; layout.depth=false; }
        if (!layout.valid() || (layout.depth && layout.zpsm!=0x30u && layout.zpsm!=0x31u &&
                                layout.zpsm!=0x32u && layout.zpsm!=0x3au)) return false;
        const std::array key{layout.fbp,layout.fbw,layout.fpsm,layout.zbp,layout.zpsm,
                             layout.logical_w,layout.logical_h,unsigned(layout.color),unsigned(layout.depth)};
        if (key==previous) continue;
        if ((native_attachment_pages(layout)&reads).any()) return false;
        previous=key;
    }
    return true;
}

static bool account_motion_import(const live::LOp &op,native_memory::ImportRect depth) noexcept {
    using namespace live;
    const bool writes_z=depth.width && depth.height;
    auto &g=*op.g;
    // A mirrored host import can write without advancing motion_revision.
    if(writes_z && g.depth_owner) g.depth_owner->seed_depth_prefix.value.reset();
    if (!writes_z || !g.depth_owner || !op.motion_host_import || !op.memory_coverage ||
        op.motion_epoch!=LV.motion_epoch) return motion_write(op,writes_z);
    auto &owner=*g.depth_owner;
    auto &previous=owner.motion_import;
    const auto &l=op.memory_layout;
    const std::array chart{l.zbp,l.fbw,l.zpsm,l.logical_w,l.logical_h,l.width,l.height,l.scale,l.x_projection,
                           depth.x,depth.y,depth.width,depth.height};
    if (previous.epoch==op.motion_epoch && previous.after==owner.motion_revision && previous.chart==chart &&
        previous.coverage.lock()==op.memory_coverage) {
        // The same host-owned bit assignment was mirrored into the shared Z
        // attachment for another color bank. Re-applying it is idempotent;
        // the second bank still retains its own ordered import action.
        if (g.motion && g.motion->epoch==previous.epoch && g.motion->depth_revision==previous.prior)
            g.motion->depth_revision=previous.after;
        return motion_write(op,false);
    }
    const auto before=owner.motion_revision;
    if (!motion_write(op,true)) return false;
    previous={op.memory_coverage,chart,op.motion_epoch,before,owner.motion_revision};
    return true;
}

static void retain_motion_import(At1HalEncoder encoder,const live::LOp &op,
        bool spare,const live::NativeImportPlan &plan) noexcept try {
    using namespace live;
    if (!LV.motion_capture || !account_motion_import(op,plan.depth)) return;
    auto &g=*op.g;
    const bool host=op.motion_host_import && bool(op.memory_coverage);
    if (LV.motion_audit) ++(host ? g.motion_prefix_audit.host_import : g.motion_prefix_audit.other_import);
    if (!host) {
        if (NativeImportPlan::area(plan.color)) g.motion_clean_color={};
        if (NativeImportPlan::area(plan.depth) && g.depth_owner) g.depth_owner->motion_clean_z={};
    }
    if (!g.motion) return;
    // An existing-target load or local feedback can contain pixels from an
    // earlier mover. Only bytes owned by the actual H2L producer may replace
    // destination bits on the optional tape without replaying its source.
    if (!op.motion_host_import || !op.memory_coverage || !g.motion->native || op.memory_layout.scale!=1) {
        g.motion_refusal="memory-import-source-unproved";
        g.motion.reset();
        return;
    }
    auto &replay=*g.motion->native;
    const auto count=kMemorySize+op.memory_coverage->bytes();
    constexpr std::uint64_t budget=64ull<<20;
    if (!spare || replay.actions.size()>=2048 || count>budget-replay.import_bytes ||
        at1HalBufferGetSize(LV.ctx.vram)!=kMemorySize) {
        g.motion_refusal="memory-import-budget";
        g.motion.reset();
        return;
    }
    auto d=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    d.usage=At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst;
    d.size=kMemorySize;
    const auto buffer=at1HalDeviceCreateBuffer(LV.ctx.device,&d);
    if (!buffer) { g.motion_refusal="memory-import-allocation"; g.motion.reset(); return; }
    OrderedSceneFrame::Buffer packed(buffer,at1HalBufferRelease);
    // Keep the physical addresses for the existing swizzle and sparse bit
    // masks. Only words in this covered target can contribute to its import.
    const auto pages=op.memory_coverage->pages()&native_attachment_pages(op.memory_layout);
    for (unsigned p=0;p<pages.size();) {
        if (!pages[p]) { ++p; continue; }
        const unsigned first=p++;
        while (p<pages.size() && pages[p]) ++p;
        at1HalEncoderCopyBufferToBuffer(encoder,LV.ctx.vram,first*8192ull,buffer,first*8192ull,(p-first)*8192ull);
    }
    g.motion->parts.clear(); // the typed-only group cannot reproduce a transfer
    replay.import_bytes+=count;
    replay.actions.emplace_back(OrderedSceneFrame::Import{op.memory_layout,plan,
        op.memory_coverage,std::move(packed)});
} catch (const std::bad_alloc &) {
    op.g->motion_refusal="memory-import-allocation";
    op.g->motion.reset();
}

namespace {
bool latched_high_plane(const std::uint32_t *s) {
    return !(s[41]&128u) && (s[14]==0x1bu || s[14]==0x24u || s[14]==0x2cu);
}

// Diagnostic only. Aggregate effective scene setups, not individual pixels,
// packet payloads, UVs or vertex coordinates. Rect bytes are attributable
// before unioning disjoint copy boxes; at1-tail retains physical copy totals.
struct SnapshotCensus {
    struct Key {
        unsigned fbp, fbw, fpsm, zbp, zpsm, zmask, fbmask, flags, modes, aref, fix;
        unsigned tbp, tbw, tpsm, texture, source, state, flat, span_x, span_y, planes;
        auto operator<=>(const Key &) const = default;
    };
    struct Row {
        unsigned count{}, z_min=~0u, z_max{}, width{}, height{};
        std::uint64_t rgb{}, depth{};
    };
    static constexpr std::size_t max_rows=512;
    std::map<Key,Row> rows;
    std::uint64_t frame{}, dropped{}, unpaired{}, rgb{}, depth{};

    static bool enabled() {
        static const bool on=[] {
            const auto *v=std::getenv("AT1_RENDER_SNAPSHOT_CENSUS");
            const auto &r=tail_trace::range();
            return v && std::string_view(v)=="1" && r.first && r.last-r.first<8;
        }();
        return on;
    }
    static SnapshotCensus *for_frame(std::uint64_t frame) {
        if (!tail_trace::includes(frame) || !enabled()) return nullptr;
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
        const unsigned source=(draw.src ? (draw.src_frozen ? 2u : 1u) : draw.native_effect.view ? 3u : 0u) |
            (unsigned(run.look.scene_rgba8)<<2);
        const unsigned state=run.look.mask | (unsigned(run.look.zwrite)<<4) | (unsigned(run.look.two_pass)<<5) |
            (unsigned(run.look.sloped_depth)<<6) | (unsigned(run.look.native_compose)<<7) |
            (run.snapshot_afail<<8) | (compare<<10) | (unsigned(draw.g->depth_owner->exact_float_view)<<12) |
            (unsigned(draw.g->depth_owner->z16_range)<<13);
        const Key key{s[1],s[2],s[3],s[5],s[6],s[23],s[4],s[0],s[7],s[8]&255u,s[9]&255u,
            s[12],s[13],s[14],s[41],source,state,flat,unsigned(std::bit_width(w)),unsigned(std::bit_width(h)),planes};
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
            "[at1-snapshot-census] frame=%llu target=%x/%u/%02x z=%x/%02x zmask=%08x fbmask=%08x "
            "flags=%08x modes=%08x aref=%u fix=%u tex=%x/%u/%02x texmode=%x source=%x state=%x flat=%u "
            "zorigin=%08x:%08x spanclass=%ux%u span=%ux%u planes=%u draws=%u rgb_rect_bytes=%llu z_rect_bytes=%llu\n",
            u64(frame),k.fbp,k.fbw,k.fpsm,k.zbp,k.zpsm,k.zmask,k.fbmask,k.flags,k.modes,k.aref,k.fix,
            k.tbp,k.tbw,k.tpsm,k.texture,k.source,k.state,k.flat,r.z_min,r.z_max,k.span_x,k.span_y,r.width,r.height,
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
                                       At1HalBindGroup scene_data, unsigned *world_field_tag,
                                       std::span<const ScenePaletteLatch> palette_latches) {
    using namespace live;
    At1HalComputePass cp = pass;
    WorldRenderPass world_pass;
    static const bool fresh_field_domain_qa=os::env("AT1_WORLD_FIELD_FRESH_DOMAIN_QA")=="1";
    if (world_field_tag && !fresh_field_domain_qa) world_pass.reset_field_domain(*world_field_tag);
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
    std::unordered_map<std::uint32_t,std::shared_ptr<DecodedTexture>> frozen_batch;
    std::uint32_t frozen_boundary=~0u;
    const auto trace_frame = tail_trace::source_frame;
    const bool trace_copies = tail_trace::includes(trace_frame);
    std::optional<SceneEncodeTime> timings;
    auto *const scene_time=trace_copies ? &timings.emplace() : nullptr;
    world_pass.strip_census=WorldStripCensus::for_frame(trace_frame);
    auto *snapshot_census=trace_copies ? SnapshotCensus::for_frame(trace_frame) : nullptr;
    const auto import_usage_before=trace_copies ? native_texture_decoder.cache_usage() : TextureDecoder::CacheUsage{};
    const auto trace_start = trace_copies ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    std::uint64_t copy_count[6]{}, copy_bytes[6]{};
    std::uint64_t binding_creates=0, binding_hits=0, render_passes=0, batched_ops=0, draw_calls=0, joined_runs=0;
    std::uint64_t import_hits=0, import_misses=0, partial_z_passes=0, partial_z_pixels=0;
    std::uint64_t backdrop_copies=0, backdrop_bytes=0;
    std::uint64_t depth_only_copies=0, skipped_color_bytes=0;
    std::uint64_t snapshot_groups=0, snapshot_triangles=0;
    std::uint64_t field_groups=0,field_shapes=0,field_elided_bytes=0;
    std::uint64_t field_direct_groups=0,field_direct_bytes=0;
    SceneBindings bindings;
    FieldBatch field;
    // Texture lookup happens per run even on cache hits. Reuse the ordered
    // overlay list's storage for this encoding, never its prior contents.
    std::vector<native_memory::NativePlane> planes;
    const auto decode_source=[&](const std::uint32_t *setup,const Pg *known=nullptr) {
        const auto address=reinterpret_cast<std::uintptr_t>(setup);
        const auto begin=reinterpret_cast<std::uintptr_t>(LV.setups.data());
        if(address>=begin && address<begin+LV.setups.size()*4) {
            const auto index=(address-begin)/(kHwSetup*4);
            if(index<LV.native_images.size() && LV.native_images[index])
                return native_texture_decoder.acquire(*LV.native_images[index]);
        }
        const auto proof_begin=SceneEncodeTime::now(scene_time);
        // Reuse the same full import footprint used to select native
        // overlays; a UV/sprite bound would miss decoded mip or palette data.
        Pg measured;
        if (!known) {
            if (const auto footprint=native_texture_pages(setup)) measured=*footprint;
            else measured.set(); // unknown contract: depend on all packed pages
        }
        const auto &reads=known ? *known : measured;
        const auto psm=setup[14];
        native_memory_bridge.collect_sources(planes,&reads,
            native_memory::Bridge::high_lane_only(psm,(setup[41]&128u)!=0));
        const bool latched=!(setup[41]&128u) &&
            (psm==0x13u || psm==0x14u || psm==0x1bu || psm==0x24u || psm==0x2cu);
        const auto revision=texture_import::versions.revision(reads);
        const auto palette=latched ? texture_import::versions.palette(setup[22],
            (psm==0x13u || psm==0x1bu) && setup[16]==0) : texture_import::PaletteIdentity{};
        const auto cache_begin=SceneEncodeTime::now(scene_time);
        tail_trace::Clock::time_point import_begin{};
        bool miss = false;
        auto texture=native_texture_decoder.decode(enc,setup,texture_import::epoch,planes,[&] {
            import_begin=SceneEncodeTime::now(scene_time);
            miss = true;
        },revision,palette,trace_copies);
        if (trace_copies) {
            const auto end=tail_trace::Clock::now();
            scene_time->add(SceneEncodeTime::texture_proof,proof_begin,cache_begin);
            scene_time->add(SceneEncodeTime::texture_cache,cache_begin,miss ? import_begin : end);
            if (miss) scene_time->add(SceneEncodeTime::texture_import,import_begin,end);
            import_hits+=!miss; import_misses+=miss;
        }
        return texture;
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
        return x.key()==y.key() && x.logical_w==y.logical_w && x.logical_h==y.logical_h &&
            x.width==y.width && x.height==y.height && x.scale==y.scale && x.x_projection==y.x_projection &&
            x.color==y.color && x.depth==y.depth && !x.partial && !y.partial;
    };
    constexpr unsigned max_group_ops=32;
    std::size_t snapshot_group_end=0;
    enum class ZCompare { snapshot, attachment, attachment_fused };
    const LOp *compare_group=nullptr;
    std::array<ZCompare,max_group_ops> z_compare{};
    const auto latch_before=[&](std::uint32_t next) {
        while (!palette_latches.empty() && palette_latches.front().command<next) {
            source_palette_written(palette_latches.front().record);
            palette_latches=palette_latches.subspan(1);
            // Frozen draw sources belong to their original command frontier.
            // World runs own immutable bindings; their ordinary GPU hazards
            // still close the pass exactly where a real resource needs it.
            frozen_sources.clear();
            frozen_batch.clear();
            frozen_boundary=~0u;
        }
    };
    std::uint32_t source_frontier=~0u;
    while (LV.cursor < LV.ops.size() && LV.ops[LV.cursor].after <= upto) {
        const LOp &op = LV.ops[LV.cursor++];
        if (op.after!=source_frontier) {
            // Frozen decodes belong to the original primitive batch even
            // when neighboring scene markers share a command encoder.
            frozen_sources.clear();frozen_batch.clear();frozen_boundary=~0u;
            source_frontier=op.after;
        }
        latch_before(op.after);
        if (op.kind!=LOp::World) { close_world(); check_world(); }
        if (LV.motion_capture && op.g) switch (op.kind) {
        case LOp::TitleWhole:
            if (op.g->motion) op.g->motion_refusal="unretained-title";
            op.g->motion.reset();
            op.g->motion_clean_color={};
            if (op.g->depth_owner) op.g->depth_owner->motion_clean_z={};
            break;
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
        bool authored_depth=op.memory_layout.depth;
        switch (op.kind) {
        case LOp::Absorbed: break;
        case LOp::WorldUv:
            close();resolve_world_uv_value(enc,op.world_uv);
            break;
        case LOp::TitleWhole:
            close();
            motion_before_z_write(enc,op,true);
            if (!SceneWork::TitleCompositor::record_committed_scene(enc,*LV.title_recordings[op.param]))
                throw std::runtime_error("Native title endpoint recording failed");
            if (op.g->depth_owner) op.g->depth_owner->exact_float_view=false;
            if (LV.motion_capture) motion_write(op,true);
            break;
        case LOp::SourceWrite:
            if(op.memory_coverage) native_memory_bridge.source_write(*op.memory_coverage);
            break;
        case LOp::TextureFreeze: {
            close();
            frozen_batch.clear();frozen_boundary=op.after;
            for(auto at=LV.cursor;at<LV.ops.size() && LV.ops[at].after==op.after;++at) {
                const auto &next=LV.ops[at];
                if(next.kind!=LOp::Draw) continue;
                for(unsigned ri=0;ri<next.run_count;++ri) {
                    const auto &run=LV.runs[next.run_first+ri];
                    const auto si=LV.vertices.at(run.first_vertex).si&0x3fffffffu;
                    if(std::size_t(si)*kHwSetup+kHwSetup>LV.setups.size())
                        throw std::runtime_error("Frozen native texture descriptor is out of range");
                    const auto *setup=LV.setups.data()+std::size_t(si)*kHwSetup;
                    if(source_needs_decode(setup,run.look.scene_rgba8) && !frozen_batch.contains(si))
                        frozen_batch.emplace(si,decode_source(setup));
                }
            }
            break;
        }
        case LOp::MemoryImport: {
            const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::memory_import);
            close();
            const auto &layout=op.memory_layout;
            const auto *coverage=op.memory_coverage.get();
            using native_memory::ImportRect;
            const ImportRect full{0,0,layout.width,layout.height};
            // The import reads only this layout's physical addresses.
            // Keep unrelated native producers resident, including when a
            // different framebuffer or depth owner is first opened.
            const auto publish_import_sources=[&] {
                static const bool eager=[] {
                    const auto *v=std::getenv("AT1_PACKED_EXPORT_EAGER_QA");
                    return v && std::string_view(v)=="1";
                }();
                if(eager || !layout.valid()) export_dirty_surfaces(enc);
                else {
                    const auto pages=native_attachment_pages(layout);
                    export_dirty_surfaces(enc,&pages);
                }
            };
            if(!coverage && !layout.partial && layout.valid() && layout.color && layout.depth) {
                publish_import_sources();
                motion_before_z_write(enc,op,true);
                auto &z=*op.g->depth_owner;
                native_memory_bridge.import_complete(enc,LV.ctx.queue,LV.ctx.vram,LV.ctx.tables,
                    layout,op.g->color_view,z.integer_view,z.view);
                z.exact_float_view=true;
                z.z16_range=layout.zpsm==0x32u || layout.zpsm==0x3au;
                native_memory_bridge.record(layout,op.g->color,op.g->color_view,z.integer,z.integer_view,false);
                retain_motion_import(enc,op,false,{full,full,full});
                break;
            }
            if(op.resident_copy) {
                auto &g=*op.g;
                auto &z=*g.depth_owner;
                auto published=layout;
                published.partial=false;
                native_memory_bridge.record(published,g.color,g.color_view,z.integer,z.integer_view);
                const ImportRect copied{op.rect[0],op.rect[1],op.rect[2],op.rect[3]};
                if(layout.depth) {
                    // Outside the scissor the previous float-depth proof
                    // still applies (or remains unproved).
                    z.z16_range=z.z16_range && (layout.zpsm==0x32u || layout.zpsm==0x3au);
                    retain_motion_import(enc,op,true,{{},copied,copied});
                } else {
                    retain_motion_import(enc,op,true,{copied,{},copied});
                }
                break;
            }
            const auto plan=plan_native_import(layout,coverage);
            if(!NativeImportPlan::area(plan.extent)) break;
            const auto depth_pixels=NativeImportPlan::area(plan.depth);
            publish_import_sources();
            if (depth_pixels) motion_before_z_write(enc,op,true);
            auto &g=*op.g;
            auto &z=*g.depth_owner;
            if(!record_native_import(enc,g,g.color,g.color_view,g.depth_view,LV.ctx.vram,layout,coverage,plan))
                throw std::runtime_error("Native DMA color snapshot unavailable");
            if(trace_copies) {
                copy_count[3]+=plan.snapshot_count();
                copy_bytes[3]+=plan.snapshot_bytes();
            }
            if(depth_pixels) {
                const bool full_import=!coverage && !layout.partial;
                if (full_import) z.exact_float_view=true;
                z.z16_range=(full_import || z.z16_range) && (layout.zpsm==0x32u || layout.zpsm==0x3au);
                if (trace_copies && coverage) {
                    ++partial_z_passes;
                    partial_z_pixels+=depth_pixels;
                }
            }
            native_memory_bridge.record(op.memory_layout,op.g->color,op.g->color_view,z.integer,z.integer_view,false);
            retain_motion_import(enc,op,true,plan);
            break;
        }
        case LOp::Authored: {
            close();
            const auto &work=LV.authored[op.param];
            const auto record=work.record;
            std::array<const void *,kSceneAuthoredLimit> ordered;
            ordered[0]=work.owned.get();
            std::size_t count=1;
            while (count<ordered.size() && LV.cursor<LV.ops.size()) {
                const auto &next=LV.ops[LV.cursor];
                if (next.kind!=LOp::Authored || next.after!=op.after || next.g!=op.g) break;
                if(LV.motion_capture && next.motion_marked && !op.motion_marked)break;
                const auto &next_work=LV.authored[next.param];
                if (next_work.record!=record) break;
                authored_depth|=next.memory_layout.depth;
                ordered[count++]=next_work.owned.get();
                ++LV.cursor;
            }
            // Only passes that can change the scene depth need the exact-Z
            // round trip. Auxiliary targets have independent depth owners.
            const bool snapshot=authored_depth && !native_memory_bridge.direct_depth_sync();
            if(authored_depth) {
                motion_before_z_write(enc,op,true);
            }
            if(LV.motion_capture && op.motion_marked)
                motion_prefix_before_draw(enc,op,true);
            if (snapshot) {
                auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
                from.texture=op.g->depth_owner->integer;to.texture=op.g->depth_owner->snapshot;
                const At1HalExtent3D size{std::uint32_t(op.g->w),std::uint32_t(op.g->h),1};
                at1HalEncoderCopyTextureToTexture(enc,&from,&to,&size);
                if(trace_copies) {
                    ++copy_count[4];copy_bytes[4]+=std::uint64_t(size.width)*size.height*4;
                }
            }
            record(enc,std::span(ordered).first(count));
            if(authored_depth) {
                // Rounding authored float Z back to integer cannot certify
                // that the authored float was already on the exact grid.
                native_memory_bridge.sync_authored_depth(enc,op.g->depth_view,
                    snapshot ? op.g->depth_owner->snapshot_view : nullptr,
                    op.g->depth_owner->integer_view,op.g->w,op.g->h);
                op.g->depth_owner->exact_float_view=false;
            }
            if (LV.motion_capture) for (auto i=LV.cursor-count;i<LV.cursor;++i) {
                const auto &active=LV.ops[i];
                record_motion_authored(active,LV.authored[active.param]);
            }
            if (LV.motion_capture) motion_track_depth(*op.g);
            break;
        }
        case LOp::SourceCopy:
        case LOp::Copy: {  // source and destination reads own independent ordered snapshots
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
            // Only adjacent (Copy, Draw) pairs at the same source-memory
            // frontier. The shader's destination taps are all at frag coord.
            // Disjoint fragment sets let us take each pair's snapshot before
            // any member draws, with their original draw and alpha/Z order.
            const auto begin=LV.cursor-1;
            unsigned count=1;
            field.reset();
            if (op.kind==LOp::Copy && LV.ops.size()-begin>=4) {
                const auto &g=*op.g;
                const auto shape=[&](std::size_t at,bool disjoint_only=true) -> const Run* {
                    const auto &copy=LV.ops[at], &draw=LV.ops[at+1];
                    if (copy.kind!=LOp::Copy || (disjoint_only && !copy.snapshot_triangle) || copy.g!=op.g || copy.after!=op.after ||
                        draw.kind!=LOp::Draw || draw.g!=op.g || draw.after!=op.after || draw.run_count!=1 ||
                        !draw.destination_snapshot || draw.clear || draw.clear_color || draw.clear_depth || draw.storage_depth || draw.strip_mirror ||
                        draw.motion_seed || draw.motion_reset_color || draw.motion_reset_z || draw.src || draw.native_effect.view ||
                        !same_planes(draw.memory_layout,op.memory_layout)) return nullptr;
                    if (LV.motion_capture && at!=begin && draw.motion_marked && !LV.ops[begin+1].motion_marked &&
                        (!g.motion || !g.motion->native || g.motion->depth_revision!=g.depth_owner->motion_revision)) return nullptr;
                    const auto &run=LV.runs[draw.run_first];
                    return run.look.native_compose && !run.look.gs_source_over && run.shapes==1 && run.vertices==3 ? &run : nullptr;
                };
                const auto footprint=[&](const LOp &copy,const Run &run) {
                    batch::Footprint f{rect(copy),{},g.w<=16384 && g.h<=16384};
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
                if (const auto *first=shape(begin); first && op.memory_layout.valid()) {
                    std::array<batch::Footprint,max_group_ops> footprints{};
                    footprints[0]=footprint(op,*first);
                    std::optional<Pg> written;
                    for (auto at=begin+2; count<max_group_ops && at+1<LV.ops.size(); at+=2) {
                        const auto *run=shape(at);
                        if (!run) break;
                        const auto f=footprint(LV.ops[at],*run);
                        if (!std::all_of(footprints.begin(),footprints.begin()+count,
                            [&](const auto &other) { return batch::disjoint(other,f); })) break;
                        const auto [si,setup]=texture_setup(*run);
                        if (source_needs_decode(setup,run->look.scene_rgba8) &&
                            !(frozen_boundary==op.after && frozen_batch.contains(si))) {
                            if (!written) written=native_attachment_pages(op.memory_layout);
                            const auto reads=native_texture_pages(setup);
                            if (!reads || (*reads & *written).any()) break;
                        }
                        footprints[count++]=f;
                    }
                }
                // Overlapping triangles cannot share the old frontiers.
                // Capture their native source fragments without touching the
                // attachments, then resolve them in exact primitive order.
                if (count<field_batch_max-1 && op.memory_layout.valid() && field_capture_enabled()) {
                    FieldMetadata meta{};
                    batch::Rect bounds{};
                    unsigned members=0,admitted=0;
                    std::uint64_t pixels=0,admitted_pixels=0;
                    batch::Rect admitted_bounds{};
                    auto rgb_layout=op.memory_layout, z_layout=op.memory_layout;
                    rgb_layout.depth=false; z_layout.color=false;
                    std::optional<Pg> rgb_writes,z_writes;
                    for (auto at=begin; members<field_batch_max && at+1<LV.ops.size();at+=2) {
                        const auto *run=shape(at,false);
                        if (!run) break;
                        const auto &copy=LV.ops[at];
                        const auto *s=texture_setup(*run).second;
                        if (!copy.copy_color || !copy.copy_exact_depth || !field_capture_material(*run,s)) break;
                        const auto r=rect(copy);
                        if (!r.area() || r.area()>field_sample_bytes/8-pixels) break;
                        if (!rgb_writes) {
                            rgb_writes=native_attachment_pages(rgb_layout);
                            z_writes=native_attachment_pages(z_layout);
                        }
                        const auto reads=native_texture_pages(s);
                        const bool high=latched_high_plane(s);
                        // Latched T8H/T4HL/T4HH sample only high bytes. CT24
                        // and Z24 cannot change them; Z16S can, at independent
                        // addresses. Direct palette and ordinary indices use
                        // the full conservative read footprint.
                        if (!reads || ((!high || (rgb_layout.fpsm&15u)!=1u) && (*reads & *rgb_writes).any()) ||
                            ((!high || z_layout.zpsm!=0x31u) && (*reads & *z_writes).any())) break;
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
                        const bool direct=field.bind_live(g.color_view,g.depth_owner->integer_view);
                        auto group=field.groups.bind(meta);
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
            if (!field.metadata && op.kind==LOp::Copy && op.copy_exact_depth && op.g->depth_owner->exact_float_view &&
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
                        Look candidate=run.look;
                        candidate.hardware_z=true;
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
                    if (z16_range && run.look.zwrite && texture_setup(run).second[23]>0xffffu) z16_range=false;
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
            } else if (count>1) {
                if (trace_copies) { ++snapshot_groups; snapshot_triangles+=count; }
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
                        if(frozen_boundary==op.after && frozen_batch.contains(si)) frozen.emplace(si,frozen_batch.at(si));
                        else frozen.emplace(si,decode_source(setup));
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
            op.g->depth_owner->exact_float_view=op.src->depth_owner->exact_float_view;
            break;
        }
        case LOp::SurfaceRestore: {
            close();
            const auto &value=*op.surface;
            surface_resampler.restore(LV.ctx.device,LV.ctx.queue,enc,
                {op.g->color_view,op.g->depth_owner->integer_view,op.g->depth_view},
                value.width,value.height,value.color,value.integer,value.depth);
            op.g->depth_owner->exact_float_view=value.exact_float!=0;
            break;
        }
        case LOp::SceneFork: {
            close();
            auto from = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            auto to = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.src->color;
            to.texture = op.g->color;
            const At1HalExtent3D size = {static_cast<std::uint32_t>(op.g->w),static_cast<std::uint32_t>(op.g->h),1};
            at1HalEncoderCopyTextureToTexture(enc,&from,&to,&size);
            if (trace_copies) {
                ++copy_count[5];
                copy_bytes[5] += std::uint64_t(size.width) * size.height * 4;
            }
            break;
        }
        case LOp::SceneSeal: {
            close();
            if (!op.g) break;
            if (LV.motion_capture) seal_motion(enc,op,true);
            if (op.texture_seal) break;
            At1HalTexelCopyTextureInfo from = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.g->color;
            At1HalTexelCopyBufferInfo to = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
            to.buffer = op.pixels;
            to.layout.bytesPerRow = op.x;
            to.layout.rowsPerImage = static_cast<std::uint32_t>(op.g->h);
            const At1HalExtent3D size = {static_cast<std::uint32_t>(op.g->w), static_cast<std::uint32_t>(op.g->h), 1};
            at1HalEncoderCopyTextureToBuffer(enc, &from, &to, &size);
            break;
        }
        case LOp::World: {
            close();
            auto &g=*op.g;
            auto &node=*op.world;
            auto &material=*node.material;
            if(material.native_image && !material.replacement) {
                if(!material.texture)material.texture=native_texture_decoder.acquire(*material.native_image);
                node.texture=material.texture;
            } else if (!material.replacement && source_needs_decode(material.setup.data(),false)) {
                auto setup=material.setup;
                setup[22]=node.source.setup[22]; // import latch position is not a resident material identity
                if (!material.reads) {
                    material.reads=native_texture_pages(setup.data());
                    if (!material.reads) { material.reads.emplace(); material.reads->set(); }
                }
                const auto psm=setup[14];
                native_memory_bridge.collect_sources(planes,&*material.reads,
                    native_memory::Bridge::high_lane_only(psm,(setup[41]&128u)!=0));
                const bool latched=!(setup[41]&128u) &&
                    (psm==0x13u || psm==0x14u || psm==0x1bu || psm==0x24u || psm==0x2cu);
                const auto revision=texture_import::versions.revision(*material.reads);
                const auto palette=latched ? texture_import::versions.palette(setup[22],
                    (psm==0x13u || psm==0x1bu) && setup[16]==0) : texture_import::PaletteIdentity{};
                const bool overlay_same=planes.size()==material.overlay_revisions.size() &&
                    std::equal(planes.begin(),planes.end(),material.overlay_revisions.begin(),
                        [](const auto &plane,std::uint64_t revision){return plane.revision==revision;});
                if (!material.texture || material.texture_epoch!=texture_import::epoch ||
                    material.packed_revision!=revision || material.palette!=palette || !overlay_same) {
                    bool miss=false;
                    auto texture=native_texture_decoder.decode(enc,setup.data(),texture_import::epoch,planes,
                        [&] {
                            // A cache hit supplies an immutable texture without recording commands.
                            miss=true;
                            close_world();
                            check_world();
                        },revision,palette,trace_copies);
                    if (trace_copies) { import_hits+=!miss; import_misses+=miss; }
                    if (material.texture!=texture) {
                        material.bindings.reset();
                        material.field_binding.reset();
                        material.sample_field_binding.reset();
                    }
                    material.texture=std::move(texture);
                    material.texture_epoch=texture_import::epoch;material.packed_revision=revision;material.palette=palette;
                    material.overlay_revisions.clear();
                    for(const auto &plane:planes) material.overlay_revisions.push_back(plane.revision);
                }
                node.texture=material.texture;
                if (!node.texture) throw std::runtime_error("World material texture unavailable");
            }
            if (LV.motion_capture) {
                if (op.memory_layout.depth) motion_before_z_write(enc,op,true,close_world);
                motion_prefix_before_draw(enc,op,true,close_world);
                check_world();
            }
            auto &z=*g.depth_owner;
            const auto mask=material.setup[23];
            // A Z32 import may contain distinct raw values above the
            // common Float32 ceiling. A masked Z16 compare also needs the
            // raw range proof before it can use the float attachment.
            const bool attachment_compare=z.exact_float_view &&
                (mask==0xffffffu || (mask==0xffffu && z.z16_range));
            if (!record_world_instance(enc,world_pass,bindings,node,node.source,g,g.color,g.color_view,g.depth_view,attachment_compare))
                throw std::runtime_error("Resident world draw failed");
            if (material.look.zwrite || material.look.two_pass || material.look.storage_depth) {
                z.exact_float_view &= material.look.sloped_depth && !material.look.storage_depth;
                z.z16_range &= material.setup[23]<=0xffffu;
            }
            if (LV.motion_capture && motion_write(op,op.memory_layout.depth)) {
                motion_mark_written(op);
                if (g.motion && g.motion->native) {
                    auto &frame=*g.motion->native;
                    frame.actions.emplace_back(std::shared_ptr<const WorldInstance>(op.world));
                    frame.world_nodes[{node.source.object.lifetime,node.source.object.instance}]=op.world;
                    g.motion->parts.clear();
                }
                motion_track_depth(g);
            }
            break;
        }
        case LOp::Draw: {
            close();
            Gen &g = *op.g;
            // Plan a bounded group of adjacent draws before beginning the
            // render pass. Copies/imports/clears/source boundaries always
            // stop the group. A following decode may not observe any plane
            // written by an earlier member (including packed color/Z aliases).
            std::array<const LOp*,max_group_ops> ordered{&op};
            std::array<std::optional<Pg>,max_group_ops> known_sources{};
            unsigned op_count=1,run_count=op.run_count;
            const auto ordinary=[](const LOp &o) {
                return !o.src && !o.native_effect.view && !o.destination_snapshot;
            };
            if (LV.cursor<snapshot_group_end) {
                // The Copy case already hoisted these proven snapshots.
                for (;LV.cursor<snapshot_group_end;LV.cursor+=2)
                    ordered[op_count++]=&LV.ops[LV.cursor+1];
                run_count=op_count; // one run per admitted pair
            } else if (!op.motion_seed && !op.motion_reset_color && !op.motion_reset_z && ordinary(op) &&
                       op.memory_layout.valid() && !op.memory_layout.partial) {
                // Compute target pages lazily; untextured/replacement runs do
                // not need a page walk at all.
                std::optional<Pg> written;
                while (op_count<ordered.size() && LV.cursor<LV.ops.size()) {
                    const auto &next=LV.ops[LV.cursor];
                    if (next.kind!=LOp::Draw || next.after!=op.after || next.g!=op.g ||
                        next.clear || next.clear_color || next.clear_depth || next.motion_seed || next.motion_reset_color || next.motion_reset_z ||
                        !ordinary(next) || next.storage_depth!=op.storage_depth ||
                        !same_planes(next.memory_layout,op.memory_layout) || run_count>=max_group_ops || next.run_count>max_group_ops-run_count)
                        break;
                    if (LV.motion_capture && next.motion_marked && !op.motion_marked &&
                        (!g.motion || !g.motion->native || g.motion->depth_revision!=g.depth_owner->motion_revision)) break;
                    bool independent=true;
                    for (unsigned n=0;n<next.run_count && independent;++n) {
                        const auto &r=LV.runs[next.run_first+n];
                        if (r.look.gs_source_over) { independent=false; break; }
                        const auto [si,setup]=texture_setup(r);
                        if (!source_needs_decode(setup,r.look.scene_rgba8) ||
                            (frozen_boundary==next.after && frozen_batch.contains(si))) continue;
                        if (!written) written=native_attachment_pages(op.memory_layout);
                        auto &reads=known_sources[run_count+n];
                        reads=native_texture_pages(setup);
                        independent=reads && !(*reads & *written).any();
                    }
                    if (!independent) break;
                    ordered[op_count++]=&next;
                    run_count+=next.run_count;
                    ++LV.cursor;
                }
            }
            struct DrawItem {
                const LOp *op{};
                const Run *run{};
                At1HalBindGroup group{};
                ZCompare compare=ZCompare::snapshot;
                bool z16_write{},seed_z_write{},seed_fragment_z{};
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
                auto h=addr(key.pixels)^std::rotl(addr(key.source),11)^std::rotl(addr(key.destination),21);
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
                    std::shared_ptr<DecodedTexture> texture;
                    if (source_needs_decode(setup,run.look.scene_rgba8)) {
                        if (frozen_boundary==draw.after && frozen_batch.contains(si)) texture=frozen_batch.at(si);
                        else if (draw.src && draw.src_frozen) {
                            const auto source=frozen_sources.find(draw.src->id);
                            if (source==frozen_sources.end() || !source->second.contains(si))
                                throw std::runtime_error("Native feedback has no frozen decoded source");
                            texture=source->second.at(si);
                        } else {
                            const auto cached=prepared<known_sources.size() && known_sources[prepared]
                                ? &*known_sources[prepared] : nullptr;
                            texture=decode_source(setup,cached);
                        }
                    }
                    const auto source=draw.src ? (draw.src_frozen ? draw.src->source_snapshot_view : draw.src->color_view)
                                               : draw.native_effect.view;
                    const bool destination_read=(run.look.native_compose && !setup[51]) || run.look.gs_source_over;
                    const auto *shadow=destination_read ? scene_shadow(g) : nullptr;
                    if (destination_read && !shadow) throw std::runtime_error("Native destination snapshot unavailable");
                    auto &binding=items[prepared++];
                    binding.op=&draw;
                    binding.run=&run;
                    if (compare_group==&op) binding.compare=z_compare[oi];
                    binding.z16_write=setup[23]<=0xffffu;
                    if (LV.motion_capture) binding.motion_texture=texture;
                    bool hit=false;
                    const SceneBindingKey key{LV.sbuf,LV.scene_arena ? LV.scene_arena : LV.dummy_buf,g.view_buf,
                        texture ? texture->pixels : LV.dummy_buf,texture ? texture->levels : LV.dummy_buf,
                        source ? source : LV.dummy_view,shadow ? shadow->view : LV.dummy_view,
                        g.depth_owner->snapshot_view};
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
                        binding.group=create();
                        binding.owned=true;
                    } else {
                        binding.group=bindings.get(key,create,hit);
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
            const bool direct_field=field.first==&op && field.direct;
            if (LV.motion_capture && std::any_of(ordered.begin(),ordered.begin()+op_count,[](const LOp *write) {
                return write->memory_layout.depth || write->clear;
            })) motion_before_z_write(enc,op,true);
            if (op.motion_marked) motion_prefix_before_draw(enc,op,true);
            At1HalRenderPassColorAttachment colors[2] = {
                AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            colors[0].view = g.color_view;
            colors[1].view = g.depth_owner->integer_view;
            for (auto &attachment:colors) {
                attachment.loadOp = op.clear ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
                attachment.storeOp = At1HalStoreOp_Store;
            }
            if (op.clear_color) colors[0].loadOp=At1HalLoadOp_Clear; // exact Z still loads normally
            if (op.clear_depth) colors[1].loadOp=At1HalLoadOp_Clear;
            At1HalRenderPassDepthStencilAttachment depth = AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view = g.depth_view;
            depth.depthLoadOp = op.clear || op.clear_depth ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
            depth.depthClearValue = 0.0f;
            depth.depthStoreOp = At1HalStoreOp_Store;
            At1HalRenderPassDescriptor rd = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
            rd.colorAttachmentCount = 2;
            rd.colorAttachments = colors;
            rd.depthStencilAttachment = op.storage_depth ? nullptr : &depth;
            if ((op.clear || op.clear_depth) && !op.storage_depth) g.depth_owner->exact_float_view=g.depth_owner->z16_range=true;
            if (field.first==&op) {
                const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::raster);
                record_ordered_field(enc,rd,field,LV.vbuf,nullptr,g_gpu.field_pipelines[0],run_count,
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
            const LOp *audited_effect = nullptr;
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
                        if (r.native_effect && item.op->native_effect.view && audited_effect!=item.op) {
                            audit_native_effect(*item.op);
                            audited_effect=item.op;
                        }
                        if (writes_depth(look,depth_only,alpha_only)) {
                            if(LV.motion_capture && item.op->motion_reset_z && item.op->motion_full_solid) {
                                item.seed_z_write=true;
                                item.seed_fragment_z=look.sloped_depth || look.hardware_z;
                            }
                            if (!look.sloped_depth) g.depth_owner->exact_float_view=false;
                            if (!item.z16_write) g.depth_owner->z16_range=false;
                        }
                        return true;
                    }
                    return false;
                };
                Look look=r.look;
                look.hardware_z=item.compare!=ZCompare::snapshot;
                if (item.compare==ZCompare::attachment_fused ||
                    (!look.hardware_z && r.snapshot_afail && r.shapes==1 && !item.op->clear && !item.op->clear_color && !item.op->clear_depth &&
                     !force_split_afail() && (r.snapshot_afail==2u || (look.sloped_depth && g.depth_owner->exact_float_view)))) {
                    Look fused=look;
                    fused.fused_afail=true;
                    fused.two_pass=false;
                    if (draw(pipeline_for(fused,false,false),fused,false,false,r.first_vertex,r.vertices)) continue;
                }
                if (split_draws(look)) {
                    record_split_shapes(r,look,r.first_vertex,draw);
                    continue;
                }
                // A unique, flat setup index belongs to each triangle, not
                // to the draw call. Consecutive triangles with identical GPU
                // state keep their raster order in one draw. Legal render-pass
                // groups already protect texture reads against earlier writes.
                auto vertices=r.vertices;
                const bool join_ordinary=ordinary(*item.op) && !r.look.gs_source_over && !r.look.native_compose;
                while (group && (join_ordinary || item.op->strip_mirror) && i+1<run_count) {
                    const auto &next=items[i+1];
                    const auto &s=*next.run;
                    if ((item.op!=next.op && (!join_ordinary || !ordinary(*next.op))) || next.group!=group ||
                        !(s.look==r.look) || s.native_effect!=r.native_effect ||
                        s.first_vertex!=r.first_vertex+vertices || std::memcmp(s.scissor,r.scissor,sizeof r.scissor)) break;
                    vertices+=s.vertices;
                    ++i;
                    if (trace_copies) ++joined_runs;
                }
                draw(pipeline_for(look,false,false),look, false, false, r.first_vertex, vertices);
            }
            at1HalRenderPassEnd(rp);
            at1HalRenderPassRelease(rp);
            }
            if (LV.motion_capture) {
                unsigned slot=0;
                for (unsigned i=0;i<op_count;++i) {
                    const auto &draw=*ordered[i];
                    const auto start=std::exchange(slot,slot+draw.run_count);
                    if (!motion_write(draw,draw.memory_layout.depth || draw.clear)) continue;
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
                        if (draw.memory_layout.fpsm==0) g.motion_alpha_from_mover=false;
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
                        if (draw.memory_layout.color) g.motion_clean_color={};
                        if (draw.memory_layout.depth) g.depth_owner->motion_clean_z={};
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
                            (draw.src && (draw.src!=draw.g || !draw.src_frozen)) || draw.native_effect.view) {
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
                            const auto extra=vertices.size_bytes()+sizeof(OrderedSceneFrame::Draw)+run.counts.size();
                            const auto *texture=item.motion_texture.get();
                            const auto tex_extra=texture && !t.texture_keys.contains(texture) ? texture->bytes : 0;
                            const bool over_budget=extra>max_bytes-t.bytes || tex_extra>max_texture_bytes-t.texture_bytes;
                            if (!item.group || run.look.scene_rgba8 || t.actions.size()>=2048 || over_budget ||
                                (draw.src && item.motion_texture) ||
                                !std::ranges::all_of(vertices,[si](const Vtx &v) { return (v.si&0x3fffffffu)==si; })) {
                                g.motion_refusal=run.look.scene_rgba8 ? "unretained-replacement" : over_budget ? "replay-budget" : "unretained-run-binding";
                                g.motion.reset(); break;
                            }
                            OrderedSceneFrame::Draw replay{run,{},std::vector<Vtx>(vertices.begin(),vertices.end()),item.motion_texture};
                            std::copy_n(setup,kHwSetup,replay.setup.begin());
                            replay.self_source=draw.src!=nullptr;
                            replay.destination=(run.look.native_compose && !setup[51]) || run.look.gs_source_over;
                            t.bytes+=extra;
                            if (texture) t.texture_keys.insert(texture);
                            t.texture_bytes+=tex_extra;
                            t.actions.emplace_back(std::move(replay));
                        }
                    } catch (const std::bad_alloc &) { g.motion.reset(); }
                }
                motion_track_depth(g);
            }
            break;
        }
        }
        if(op.g && op.g->depth_owner && (op.kind==LOp::Draw || op.kind==LOp::World || op.kind==LOp::Authored || op.kind==LOp::SceneCanvas || op.kind==LOp::TitleWhole || op.kind==LOp::SurfaceResize || op.kind==LOp::SurfaceRestore)) {
            const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::publish);
            auto layout=op.memory_layout;
            // Every published attachment began with an ordered source import;
            // publishing a complete plane preserves unmodified native cells.
            if(op.kind==LOp::Authored) {layout.color=true;layout.depth=authored_depth;}
            if(op.kind==LOp::SceneCanvas) {layout.color=true;layout.depth=false;}
            native_memory_bridge.record(layout,op.g->color,op.g->color_view,
                op.g->depth_owner->integer,op.g->depth_owner->integer_view);
        }
    }
    close_world();
    check_world();
    for (const auto &latch:palette_latches) source_palette_written(latch.record);
    if (trace_copies && world_pass.draw_count) {
        std::fprintf(stderr,"[world-frontier] route=source frame=%llu color_copies=%u "
            "tested=%u overlaps=%u groups=%u grouped_runs=%u\n",
            static_cast<unsigned long long>(trace_frame),world_pass.color_copies,world_pass.tested_frontiers,
            world_pass.overlap_frontiers,world_pass.snapshot_groups,world_pass.snapshot_grouped_runs);
        world_pass.binding_audit.trace("source",trace_frame);
        world_pass.trace_field_strips("source",trace_frame);
    }
    if (upto==~0u && LV.cursor==LV.ops.size()) {
        constexpr std::uint64_t alias_limit=192ull<<20;
        const auto retained_bytes=native_memory_bridge.retained_bytes();
        if (retained_bytes>alias_limit) {
            const auto dirty_planes=native_memory_bridge.dirty_plane_count();
            const tail_trace::Scope reclaim("scene-alias-reclaim",trace_frame,retained_bytes,dirty_planes);
            // Clean aliases do not encode an export. Do not split an
            // encoder or consume a queue credit for a CPU-only eviction.
            if (dirty_planes) {
                close();
                export_dirty_surfaces(enc);
            }
            // Aliased reads use the first source-grid sample, matching this
            // export. Fold dirty planes in order before dropping the overlay
            // epoch: an older retained alias could otherwise override newer
            // packed bits. Live dense attachments and presentation leases
            // are independent and keep their exact pixels, including Hor+.
            // A dropped alias changes the source list in the decode key;
            // exported pages already carry their packed-memory revision.
            native_memory_bridge.forget_sources();
        }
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
        if (render_passes)
            tail_trace::event("scene-render-passes",trace_frame,render_passes,batched_ops,trace_start,end);
        if (world_pass.pass_count) {
            tail_trace::event("scene-world-render-passes",trace_frame,world_pass.pass_count,world_pass.draw_count,trace_start,end);
            tail_trace::event("scene-world-depth-paths",trace_frame,world_pass.storage_runs,world_pass.hardware_z_runs,trace_start,end);
            tail_trace::event("scene-world-depth-snapshot",trace_frame,world_pass.depth_copies,world_pass.depth_snapshot_reuses,trace_start,end);
        }
        if (draw_calls)
            tail_trace::event("scene-draw-calls",trace_frame,draw_calls,joined_runs,trace_start,end);
        if (backdrop_copies)
            tail_trace::event("scene-backdrop-copies-skipped",trace_frame,backdrop_copies,backdrop_bytes,trace_start,end);
        if (depth_only_copies)
            tail_trace::event("scene-destination-rgb-skipped",trace_frame,depth_only_copies,skipped_color_bytes,trace_start,end);
        if (snapshot_groups)
            tail_trace::event("scene-snapshot-groups",trace_frame,snapshot_groups,snapshot_triangles,trace_start,end);
        if (field_groups) {
            tail_trace::event("scene-ordered-field-groups",trace_frame,field_groups,field_shapes,trace_start,end);
            tail_trace::event("scene-ordered-field-snapshot-bytes-elided",trace_frame,field_groups,field_elided_bytes,trace_start,end);
        }
        if (field_direct_groups)
            tail_trace::event("scene-direct-field-groups",trace_frame,field_direct_groups,field_direct_bytes,trace_start,end);
        if (binding_creates || binding_hits)
            tail_trace::event("scene-bind-groups",trace_frame,binding_creates,binding_hits,trace_start,end);
        if (import_misses || import_hits) {
            const auto usage=native_texture_decoder.cache_usage();
            tail_trace::event("scene-texture-import",trace_frame,import_misses,import_hits,trace_start,end);
            tail_trace::event("scene-texture-residency",trace_frame,usage.bytes,
                usage.budget_evictions-import_usage_before.budget_evictions,trace_start,end);
            if (usage.revision_replacements!=import_usage_before.revision_replacements) {
                tail_trace::event("scene-texture-revised",trace_frame,
                    usage.revision_replacements-import_usage_before.revision_replacements,0,trace_start,end);
                tail_trace::event("scene-texture-revised-packed-palette",trace_frame,
                    usage.packed_replacements-import_usage_before.packed_replacements,
                    usage.palette_replacements-import_usage_before.palette_replacements,trace_start,end);
                tail_trace::event("scene-texture-revised-overlay",trace_frame,
                    usage.overlay_replacements-import_usage_before.overlay_replacements,0,trace_start,end);
            }
        }
        if (partial_z_passes)
            tail_trace::event("scene-masked-import-z",trace_frame,partial_z_passes,partial_z_pixels,trace_start,end);
    }
    if (snapshot_census && upto==~0u) snapshot_census->finish();
    if (world_field_tag) *world_field_tag=world_pass.field_domain();
    flush_world_parameters();
    return cp;
}

void scene_submitted() {
    using namespace live;
    scene_dialogue_cancel();
    // The async source owner drains this handoff before encoding the next
    // source. Motion replay itself submits or discards its encoder while its
    // tape is still leased. Once the pool is sole owner, a later overwrite
    // is therefore ordered after all earlier GPU uses, without a GPU wait.
    for (auto &slot:LV.motion_seeds.slots) if (slot.storage) slot.handed_off=true;
    for (auto &slot:LV.motion_depths.slots) if (slot.storage) slot.handed_off=true;
    for (auto &slot:LV.motion_canvases.slots) if (slot.ink) slot.handed_off=true;
    SC.feedback_apron = {};
    SC.completed_aprons.clear();
    if (LV.fringe_lifetime != UINT64_MAX) ++LV.fringe_lifetime;
    LV.fringe_prepared = false;
    scene_portrait_discard(PortraitDiscard::All);
    ++scene_portraits.recording;
    scene_portraits.closed = false;
    scene_party.discard();
    scene_party.closed=false;
    scene_transfers.clear();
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
    LV.title_coats.clear();
    LV.title_recordings.clear();
    LV.sealed_colors.clear();
    LV.cursor = 0;
    LV.vertices.clear();
    LV.setups.clear();
    LV.native_images.clear();
    LV.runs.clear();
    // Keep repeated extents warm across idle frames. A resize or budget
    // pressure reclaims idle slots, and encoded commands retain those views.
    ++LV.shadow_recording;
    // Invalid targets have no remaining draw or scanout proof. Encoded work
    // and the alias bridge retain their own references.
    for (auto it=native_targets.begin();it!=native_targets.end();) {
        const auto &bank=it->second;
        if (bank.owned() || (bank.gen && bank.gen.get()==SC.selection)) { ++it; continue; }
        it=native_targets.erase(it);
    }
    // Reuse detached attachments only after all commands referring to their
    // Gen have been recorded and every presentation lease has expired. Queue
    // ordering protects already-submitted draws; no host GPU wait is needed.
    // Bound the pool independently of resolution and slow presentation.
    constexpr std::uint64_t pool_limit = 128ull<<20;
    const auto bytes = [](const Gen &g) {
        return std::uint64_t(g.w)*g.h*(4u+(g.depth_owner?12u:0u))+g.source_snapshot_bytes;
    };
    for (auto &retired : LV.retired) {
        if (!retired || retired->obsolete_extent || bytes(*retired)>pool_limit) continue;
        auto *slot = &LV.recycled.front();
        for (auto &spare : LV.recycled)
            if (!spare) { slot=&spare; break; }
            else if (spare->sealed_color.expired()) slot=&spare;
        std::uint64_t total=bytes(*retired);
        for (const auto &spare : LV.recycled) if (&spare!=slot && spare) total+=bytes(*spare);
        if (total<=pool_limit) {
            // Only color, view parameters and eligible depth are reused.
            // Sealed motion frames and encoded commands own their resources.
            retired->motion.reset();
            *slot=std::move(retired);
        }
    }
    LV.retired.clear();
}

void memlog_report(void *device, void *queue, std::uint64_t frame) {
    using namespace live;
    if (queue) {  // one callback per submit: submits minus callbacks is how far the card is behind
        At1HalQueueWorkDoneCallbackInfo cb = AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
        cb.callback = [](At1HalQueueWorkDoneStatus, At1HalStringView, void *) { memlog::S.done.fetch_add(1); };
        at1HalQueueOnSubmittedWorkDone(static_cast<At1HalQueue>(queue), cb);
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

} // namespace ps2::gs::gpu::hw
