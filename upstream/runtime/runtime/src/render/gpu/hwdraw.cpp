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
#include "rigid-projection.hpp"
#include "at1_world_uv_endpoint.hpp"
#include "graphics_release_queue.hpp"
#include "native_texture_cache.hpp"
#include "native_surface_resample.hpp"
#include "at1_camera_projection.hpp"
#include "at1_native_ui.hpp"
#include "at1_ui_layout_data.hpp"
#include "at1_window_ui.hpp"
#include "sprite_texture_bounds.hpp"
#include "at1_hd_textures.hpp"
#define XXH_INLINE_ALL
#include "at1_hd_xxhash.h"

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
#include "at1_visual_state.hpp"
#include "at1/visual_content.hpp"
#include "at1_scene_visibility.hpp"
#include "at1_room_visibility.hpp"
#include "../../../../host/presentation.hpp"
#include "../../../../host/input_response_qpc.hpp"

#include <at1/vulkan.h>

#include <atomic>
#include <cassert>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cfenv>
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

#include <algorithm>
#include <ranges>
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
    Tally tex, buf, grp, rpipe, enc, rp;
    std::uint64_t upload_bytes = 0;                  // bytes the card path wrote with at1VkUploadBuffer (vertices, setups, parameters) since the last line
    std::uint64_t max_inflight = 0;                  // the most submits waiting for the card at the end of any submit since the last line
    std::uint64_t sub_passes = 0, max_passes = 0;    // the card path's render passes in this submit, and the most in any one submit since the last line
    std::uint64_t sub_upload = 0, max_upload = 0;    // the same for the bytes uploaded
    std::unordered_map<const void *, std::uint64_t> size;  // bytes of every live texture and buffer made through the wrappers
} S;

std::uint64_t texel_bytes(At1VkTextureFormat f) {
    switch (f) {
        case At1VkTextureFormat_R8Unorm: case At1VkTextureFormat_R8Uint: return 1;
        case At1VkTextureFormat_RG8Unorm: case At1VkTextureFormat_R16Uint: case At1VkTextureFormat_R16Float: case At1VkTextureFormat_Depth16Unorm: return 2;
        case At1VkTextureFormat_RGBA16Float: case At1VkTextureFormat_RG32Float: case At1VkTextureFormat_RG32Uint: return 8;
        case At1VkTextureFormat_RGBA32Float: case At1VkTextureFormat_RGBA32Uint: return 16;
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

inline At1VkTexture new_texture(At1VkDevice d, const At1VkTextureDescriptor *td) {
    At1VkTexture t = at1VkDeviceCreateTexture(d, td);
    if (g_memlog && t) note(S.tex, t, static_cast<std::uint64_t>(td->size.width) * td->size.height * td->size.depthOrArrayLayers * td->mipLevelCount * texel_bytes(td->format));
    return t;
}
inline void del_texture(At1VkTexture t) {
    if (g_memlog && t) drop(S.tex, t);
    at1VkTextureRelease(t);
}
inline At1VkBuffer new_buffer(At1VkDevice d, const At1VkBufferDescriptor *bd) {
    At1VkBuffer b = at1VkDeviceCreateBuffer(d, bd);
    if (g_memlog && b) note(S.buf, b, bd->size);
    return b;
}
inline void del_buffer(At1VkBuffer b) {
    if (g_memlog && b) drop(S.buf, b);
    at1VkBufferRelease(b);
}
inline At1VkDescriptorSet new_group(At1VkDevice d, const At1VkDescriptorSetDescriptor *gd) {
    At1VkDescriptorSet g = at1VkDeviceCreateDescriptorSet(d, gd);
    if (g_memlog && g) note(S.grp, g, 0);
    return g;
}
inline void del_group(At1VkDescriptorSet g) {
    if (g_memlog && g) drop(S.grp, g);
    at1VkDescriptorSetRelease(g);
}
inline At1VkRenderPipeline new_rpipe(At1VkDevice d, const At1VkRenderPipelineDescriptor *pd) {
    At1VkRenderPipeline p = at1VkDeviceCreateRenderPipeline(d, pd);
    if (g_memlog && p) note(S.rpipe, p, 0);
    return p;
}
inline void del_rpipe(At1VkRenderPipeline p) {
    if (g_memlog && p) drop(S.rpipe, p);
    at1VkRenderPipelineRelease(p);
}
inline At1VkEncoder new_encoder(At1VkDevice d) {
    if (g_memlog) note(S.enc, nullptr, 0);
    return at1VkBeginEncoding(d);
}
inline At1VkRenderPass begin_render(At1VkEncoder e, const At1VkRenderPassDescriptor *rd) {
    if (g_memlog) note(S.rp, nullptr, 0), ++S.sub_passes;
    return at1VkEncoderBeginRenderPass(e, rd);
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



At1VkStringView sv(const char *s) { return At1VkStringView{s, AT1_VK_STRLEN}; }

struct Vtx {
    float x, y, z, r, g, b, a, s, t, q, fog;
    std::uint32_t si;
};
static_assert(sizeof(Vtx) == 48);

// How one setup (one state of the chip's registers) is drawn by the card.
enum Factor { kZero, kOne, kSrcA, kInvSrcA, kConst, kInvConst };
bool g_native_color_state=true;
enum class SurfaceSampling { none, level_zero, fixed_point };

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
    bool stock_level_zero = false; // Screen samples only its ordinary decoded level-zero image
    SurfaceSampling surface_sampling = SurfaceSampling::none;
    bool gs_source_over = false;
    bool native_compose = false;
    bool direct_color = false; // byte attachment writes without destination preparation
    bool sloped_depth = false;
    bool fused_afail = false; // pipeline variant selected only while encoding a proven snapshot pair
    bool hardware_z = false; // exact Z32 compare via the certified Depth32Float view
    bool live_exact_depth = false; // integer Z sampled without an integer render attachment
    bool captured_band = false; // fixed UVs into a sealed display band
    bool surface_rgb = false;
    bool solid_screen = false; // constant RGBA and raw Z, with no fragment-side operations
    bool ct24_pair = false; // render-time fusion of a covering source and its same-chart blend
    bool ct24_sprite = false; // textured Screen color with no depth or coverage side effects
    bool ct24_depth_sprite = false; // writes sampled RGB and both flat depth representations
    bool reads_fork_alpha = false; // first CT24 draw reads alpha from the preceding generation
    unsigned pabe_pass = 0; // 1: blended alpha-bit7, 2: unblended complement; exact scene only
    bool operator==(const Look &o) const {
        return ok == o.ok && skip == o.skip && two_pass == o.two_pass && alpha_out == o.alpha_out && alpha_two == o.alpha_two && zwrite == o.zwrite && src == o.src && dst == o.dst && op == o.op && blend == o.blend && premul == o.premul && fix == o.fix && ztest == o.ztest && mask == o.mask && constant == o.constant && scene_rgba8 == o.scene_rgba8 && pabe_pass == o.pabe_pass && gs_source_over == o.gs_source_over && native_compose == o.native_compose && direct_color == o.direct_color && sloped_depth == o.sloped_depth && solid_screen == o.solid_screen && ct24_sprite == o.ct24_sprite && ct24_depth_sprite == o.ct24_depth_sprite && surface_rgb == o.surface_rgb && stock_level_zero == o.stock_level_zero && captured_band == o.captured_band && ct24_pair == o.ct24_pair && surface_sampling == o.surface_sampling;
    }
};

// One pipeline for the proven opaque, flat, untextured Screen replacement.
Look fork_alpha_look() {
    Look look;
    look.ok=true;
    look.zwrite=true;
    look.reads_fork_alpha=true;
    look.mask=At1VkColorWriteMask_All;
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
    if (!g_native_color_state || !l.native_compose || !l.blend || !l.mask || s[3]>1 ||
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
    const bool compose=!g_native_color_state || !result.ok || result.alpha_two || s[3]>=48 || blend_needs_copy || (flags&(128u|1024u)) ||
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

// The untextured Screen shader compares the interpolated vertex alpha before
// FBA. A sprite has one color, and a triangle with equal vertex alphas has
// the same byte at every covered sample. Select the existing ALWAYS/NEVER
// material so color and depth writes use the ordinary single-pass masks.
bool resolve_screen_alpha(const std::uint32_t *r,const SceneRasterState &source,
                         std::array<std::uint32_t,kSetupWords> &resolved) {
    const auto *s=source.data();
    const auto primitive=r[1]&255u, comparison=s[7]&7u;
    if ((s[0]&(64u|2u))!=64u || comparison<=1 || primitive>1) return false;
    const auto alpha=r[13]>>24;
    if (primitive==0 && ((r[12]>>24)!=alpha || (r[14]>>24)!=alpha)) return false;
    const bool pass=pc_material::passes_alpha(pc_material::AlphaCompare(comparison),alpha,s[8]&255u);
    resolved=source.words;
    resolved[7]=(s[7]&~7u)|unsigned(pass);
    return true;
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
    unsigned flat_z_compare_mask = 0; // maximum certified raw destination for the D32 comparison
    bool flat_zero_depth = false; // ordinary flat zero with GEQUAL
    std::uint32_t scissor[4] = {};
    // Split fixed-shape draws use vertices / shapes. Only the general
    // recorder needs a list because it can mix triangles and quads.
    std::vector<std::uint8_t> counts;
};

// Fixed-function Z uses the depth attachment, not the R32Uint shadow.
bool scene_copy_exact_depth(const Look &look) {
    return look.native_compose && look.ztest != 0;
}

bool flat_attachment_compare(const Run &run,bool exact_float,std::uint32_t destination_bound) {
    return exact_float && run.shapes==1 && run.flat_z_compare_mask>=destination_bound;
}

bool split_draws(const Look &l) { return l.pabe_pass || l.two_pass || l.alpha_two; }

bool snapshot_census_enabled() {
    static const bool on=[] {
        const auto *v=std::getenv("AT1_RENDER_SNAPSHOT_CENSUS");
        const auto &r=tail_trace::range();
        return v && std::string_view(v)=="1" && r.first && r.last-r.first<8;
    }();
    return on;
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
// depend on an untrusted source count. Matches the native WorldIndirectBlock layout.
constexpr unsigned world_indirect_limit=128;
// Three original object-space corners retain the device arithmetic at ambiguous
// quantization boundaries. Certified coordinates use the same stream layout.
struct PairedWorldVertex {
    std::array<std::array<float,4>,3> corners;
    std::array<std::uint32_t,4> color;
    std::array<float,4> stq;
    std::array<std::uint32_t,4> data;
};
static_assert(sizeof(PairedWorldVertex)==96);
struct WorldVisibilityInput {
    std::array<float,4> low{},high{};
    std::array<std::uint32_t,4> scissor{},geometry{};
};
struct WorldIndirectBlock {
    std::array<std::uint32_t,4> header{};
    // One raster record per instance, followed by optional visibility inputs and bucket ranges.
    std::array<std::array<std::uint32_t,4>,6*world_indirect_limit> records{};
};
static_assert(sizeof(WorldVisibilityInput)==64);
static_assert(sizeof(WorldIndirectBlock)==16+world_indirect_limit*96);
constexpr std::uint64_t world_indirect_roster_offset=world_indirect_limit*32;
constexpr std::uint64_t world_indirect_roster_bytes=world_indirect_limit*sizeof(std::uint32_t);
constexpr std::uint64_t world_indirect_bytes=world_indirect_roster_offset+world_indirect_roster_bytes;
// Independent command windows let visibility for a whole ordered World
// section finish before rasterization consumes any of its chunks.
constexpr unsigned world_indirect_block_limit=64;
constexpr std::uint64_t world_indirect_storage_bytes=world_indirect_bytes*world_indirect_block_limit;

// The first four values mirror the shader World paths. Unlit models share
// the ordinary model parameters and use their own prepared vertex program.
enum class WorldPath : unsigned { field, model, particle, particle_model, unlit_model, none };
constexpr auto world_path_count=static_cast<unsigned>(WorldPath::none);
constexpr unsigned shader_world_path(WorldPath path) {
    if (path==WorldPath::unlit_model) return unsigned(WorldPath::model);
    return path==WorldPath::none ? 4u : unsigned(path);
}

struct Gpu {
    Context *ctx = nullptr;
    At1VkDescriptorSetLayout render_layout = nullptr;
    At1VkPipelineLayout render_pl = nullptr;
    At1VkDescriptorSetLayout local_color_layout{};
    At1VkPipelineLayout local_color_pl{},covered_field_pl{};
    At1VkShaderModule covered_field_module{};
    At1VkShaderModule local_color_module{},local_screen_module{};
    At1VkShaderModule map_local_module{};
    At1VkDescriptorSetLayout fork_alpha_layout = nullptr;
    At1VkPipelineLayout fork_alpha_pl = nullptr;
    At1VkDescriptorSetLayout world_layout = nullptr;
    At1VkDescriptorSetLayout world_camera_layout = nullptr;
    At1VkPipelineLayout world_pl = nullptr;
    At1VkDescriptorSetLayout map_ordered_target_layout{},paired_roster_inputs{};
    At1VkRenderPipeline map_ordered_pipeline{},map_ordered_stock{},unlit_ordered_pipeline{},unlit_ordered_stock{};
    At1VkRenderPipeline unlit_ordered_repeat_over{},field_ordered_read_only{};
    bool map_ordered_local{};
    At1VkDescriptorSetLayout world_indirect_input{},world_indirect_output{};
    At1VkPipelineLayout world_indirect_pl{},world_indirect_compute_pl{},paired_roster_layout{},paired_vertex_layout{};
    At1VkComputePipeline world_indirect_compute{},world_indirect_compact{};
    At1VkBuffer world_indirect_commands{};
    At1VkDescriptorSet world_indirect_output_group{};
    bool world_indirect{},world_indirect_count{};
    At1VkDescriptorSetLayout world_uv_inputs{},world_uv_outputs{};
    At1VkPipelineLayout world_uv_pl{};
    At1VkComputePipeline world_uv_pipeline{};
    At1VkShaderModule render_module = nullptr;
    At1VkShaderModule raster_utility_module{};
    At1VkDescriptorSetLayout scene_canvas_layout = nullptr;
    At1VkComputePipeline scene_canvas = nullptr;
    At1VkDescriptorSetLayout canvas_capture_layout{},canvas_replay_layout{};
    At1VkComputePipeline canvas_capture{},canvas_replay{};
    At1VkDescriptorSetLayout field_layout{};
    At1VkPipelineLayout field_pl{},world_feedback_pl{};
    At1VkBuffer field_samples{};
    At1VkRenderPipeline field_gather{},field_gather_d32{},field_ordered{},world_feedback_gather{};
    bool field_dynamic_meta{};
    std::uint32_t field_storage_alignment{};
    std::uint32_t raster_view_alignment{};
    At1VkDescriptorSetLayout field_inputs_layout{};
    At1VkPipelineLayout field_fold_pl{};
    At1VkRenderPipeline field_fold{},field_fold_d32{};
    std::unordered_map<std::uint64_t,At1VkRenderPipeline> pipelines;
    std::array<std::unordered_map<std::uint64_t,At1VkRenderPipeline>,world_path_count> world_pipelines;
    const char *pc_color_entry{};
    const char *pc_depth_entry{};
    std::unordered_map<std::uint64_t,At1VkRenderPipeline> pc_pipelines;
    bool pc_dual_source{};
} g_gpu;

At1VkBuffer make_buffer(Context &c, std::uint64_t size, At1VkBufferUsage usage) {
    At1VkBufferDescriptor d = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    d.size = std::max<std::uint64_t>(size, 16);
    d.usage = usage;
    return memlog::new_buffer(c.device, &d);
}

At1VkBlendFactor factor_of(std::uint32_t f) {
    switch (f) {
    case kZero: return At1VkBlendFactor_Zero;
    case kOne: return At1VkBlendFactor_One;
    case kSrcA: return At1VkBlendFactor_SrcAlpha;
    case kInvSrcA: return At1VkBlendFactor_OneMinusSrcAlpha;
    case kConst: return At1VkBlendFactor_Constant;
    default: return At1VkBlendFactor_OneMinusConstant;
    }
}

std::uint64_t pipe_key(const Look &l, bool depth_only, bool alpha_only,bool local_color=false) {
    return (l.blend ? 1u : 0u) | (l.src << 1) | (l.dst << 4) | (l.op << 7) | (l.ztest << 9) | ((l.zwrite ? 1u : 0u) << 11) | (l.mask << 12) | ((l.two_pass ? 1u : 0u) << 16) | ((depth_only ? 1u : 0u) << 17) | ((alpha_only ? 1u : 0u) << 18) | (std::uint32_t(l.direct_color)<<19) | (l.premul << 20) | ((l.fix ? 1u : 0u) << 22) | ((l.scene_rgba8 ? 1u : 0u) << 23) | (l.pabe_pass << 24) | ((l.gs_source_over ? 1u : 0u) << 26) | (std::uint32_t(l.sloped_depth) << 28) | (std::uint32_t(l.native_compose)<<29) | (std::uint32_t(l.fused_afail)<<30) | (std::uint32_t(l.hardware_z)<<31) | (std::uint64_t(l.live_exact_depth)<<32) |
        (std::uint64_t(l.reads_fork_alpha)<<33) | (std::uint64_t(l.solid_screen)<<34) | (std::uint64_t(l.ct24_sprite)<<35) | (std::uint64_t(local_color)<<36) | (std::uint64_t(l.ct24_depth_sprite)<<37) | (std::uint64_t(l.surface_rgb)<<38) | (std::uint64_t(l.stock_level_zero)<<39) | (std::uint64_t(l.captured_band)<<40) | (std::uint64_t(l.ct24_pair)<<41) | (std::uint64_t(l.surface_sampling)<<42);
}

bool writes_depth(const Look &l, bool depth_only, bool alpha_only) {
    return depth_only || (!alpha_only && l.zwrite && !l.two_pass);
}

void use_gs_source_over(Look &l) {
    if (l.native_compose) return;
    l.gs_source_over = true;
    l.blend = l.alpha_out = false;
}

enum class PipelineUse { Draw, Collect, Program };

auto &pipeline_cache(WorldPath path) {
    return path==WorldPath::none ? g_gpu.pipelines : g_gpu.world_pipelines[static_cast<unsigned>(path)];
}

struct RasterProgramKey {
    At1VkPipelineLayout layout{};
    At1VkShaderModule vertex{},fragment{};
    std::string_view vertex_entry,fragment_entry;
    std::array<At1VkTextureFormat,2> formats{};
    std::array<std::uint32_t,2> masks{};
    At1VkTextureFormat depth{};
    std::uint32_t colors{},streams{};
    bool operator==(const RasterProgramKey &) const = default;
};
// Vulkan consumes descriptors synchronously. A startup request owns every
// pointed-to value until its compiler lane joins; shader/layout owners remain
// retained by the scene initialization scope.
struct RasterProgramSource {
    At1VkRenderPipelineDescriptor descriptor;
    At1VkFragmentState fragment;
    At1VkDepthStencilState depth{};
    std::array<At1VkColorTargetState,2> colors{};
    std::array<At1VkBlendState,2> blends{};
    std::array<At1VkVertexBufferLayout,2> streams{};
    std::array<std::array<At1VkVertexAttribute,6>,2> attributes{};
    explicit RasterProgramSource(const At1VkRenderPipelineDescriptor &source)
        : descriptor(source),fragment(*source.fragment) {
        assert(fragment.targetCount<=colors.size() && source.vertex.bufferCount<=streams.size());
        descriptor.fragment=&fragment;fragment.targets=colors.data();
        for(unsigned i=0;i<fragment.targetCount;++i) {
            colors[i]=source.fragment->targets[i];
            if(colors[i].blend) {blends[i]=*colors[i].blend;colors[i].blend=&blends[i];}
        }
        if(source.depthStencil) {depth=*source.depthStencil;descriptor.depthStencil=&depth;}
        descriptor.vertex.buffers=streams.data();
        for(unsigned i=0;i<source.vertex.bufferCount;++i) {
            streams[i]=source.vertex.buffers[i];
            assert(streams[i].attributeCount<=attributes[i].size());
            std::copy_n(streams[i].attributes,streams[i].attributeCount,attributes[i].begin());
            streams[i].attributes=attributes[i].data();
        }
    }
};
struct RasterProgram {
    RasterProgramKey key;
    At1VkRenderPipeline pipeline{};
    std::unique_ptr<RasterProgramSource> source;
};
std::vector<RasterProgram> raster_programs;
using RasterParameters=std::array<std::uint32_t,AT1_VK_RASTER_PARAMETER_WORDS>;
const char *stock_fragment(std::string_view entry) {
    if(entry=="fs") return "fs_stock";
    if(entry=="fs_color") return "fs_color_stock";
    if(entry=="fs_color_depth") return "fs_color_depth_stock";
    if(entry=="fs_depth") return "fs_depth_stock";
    if(entry=="fs_pc_material") return "fs_pc_material_stock";
    if(entry=="fs_pc_color_only") return "fs_pc_color_only_stock";
    if(entry=="fs_pc_dual") return "fs_pc_dual_stock";
    if(entry=="fs_pc_dual_color_only") return "fs_pc_dual_color_only_stock";
    if(entry=="fs_screen_local") return "fs_screen_local_stock";
    if(entry=="fs_covered_field") return "fs_covered_field_stock";
    throw std::logic_error("unregistered stock raster fragment");
}

// A source material is a small immutable value. Only initialization creates
// Vulkan programs; recording selects a precompiled signature and copies values.
At1VkRenderPipeline raster_material(At1VkRenderPipelineDescriptor &desc,
        const RasterParameters &parameters,PipelineUse use) {
    desc.nativeRaster=true;
    RasterProgramKey key{.layout=desc.layout,.vertex=desc.vertex.module,
        .fragment=desc.fragment->module,.vertex_entry=desc.vertex.entryPoint.data,
        .fragment_entry=desc.fragment->entryPoint.data,
        .depth=desc.depthStencil ? desc.depthStencil->format : At1VkTextureFormat_Undefined,
        .colors=std::uint32_t(desc.fragment->targetCount),.streams=std::uint32_t(desc.vertex.bufferCount)};
    for(unsigned i=0;i<key.colors;++i) {
        key.formats[i]=desc.fragment->targets[i].format;
        key.masks[i]=g_native_color_state ? 0u : desc.fragment->targets[i].writeMask;
    }
    auto found=std::ranges::find(raster_programs,key,&RasterProgram::key);
    if(found==raster_programs.end()) {
        if(use==PipelineUse::Collect) {
            raster_programs.push_back({key,nullptr,std::make_unique<RasterProgramSource>(desc)});
            return nullptr;
        }
        if(use!=PipelineUse::Program)
            throw std::logic_error("native material has an unprepared program signature");
        const auto program=memlog::new_rpipe(g_gpu.ctx->device,&desc);
        if(!program)throw std::runtime_error("Cannot create required native raster program");
        raster_programs.push_back({key,program,{}});found=std::prev(raster_programs.end());
    }
    if(use==PipelineUse::Collect)return nullptr;
    if(!found->pipeline)throw std::logic_error("native material program was not completed before publication");
    At1VkRasterMaterialState state{};
    std::ranges::copy(parameters,state.parameters);
    if(desc.depthStencil) {
        state.depthTestEnabled=desc.depthStencil->depthCompare!=At1VkCompareFunction_Undefined;
        state.depthWriteEnabled=desc.depthStencil->depthWriteEnabled!=0;
        state.depthCompare=desc.depthStencil->depthCompare;
    } else state.depthCompare=At1VkCompareFunction_Always;
    state.colorCount=desc.fragment->targetCount;state.colors=desc.fragment->targets;
    const auto material=at1VkCreateRasterMaterial(found->pipeline,&state);
    if(!material)throw std::runtime_error("Cannot create required native raster material");
    if(g_memlog)memlog::note(memlog::S.rpipe,material,0);
    return material;
}

// This executor exists only during initialization. Four independent compiler
// lanes bound startup memory; a scene is published only after every job joins.
void compile_raster_programs() {
    std::vector<RasterProgram *> jobs;
    for(auto &program:raster_programs)if(program.source)jobs.push_back(&program);
    if(jobs.empty())return;
    const auto start=std::chrono::steady_clock::now();
    std::atomic_size_t next{};
    const auto compile=[&] {
        for(auto index=next.fetch_add(1,std::memory_order_relaxed);index<jobs.size();
            index=next.fetch_add(1,std::memory_order_relaxed)) {
            auto &job=*jobs[index];
            job.pipeline=at1VkDeviceCreateRenderPipeline(g_gpu.ctx->device,&job.source->descriptor);
        }
    };
    const auto lanes=std::min(jobs.size(),std::size_t(std::clamp(std::thread::hardware_concurrency(),1u,4u)));
    {
        std::vector<std::jthread> workers;
        for(std::size_t i=1;i<lanes;++i)workers.emplace_back(compile);
        compile();
    }
    for(auto *job:jobs) {
        if(!job->pipeline)throw std::runtime_error("Cannot create required native raster program");
        if(g_memlog)memlog::note(memlog::S.rpipe,job->pipeline,0);
        job->source.reset();
    }
    std::fprintf(stderr,"[native-programs] programs=%zu lanes=%zu ms=%.2f\n",jobs.size(),lanes,
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
}

enum class FieldPipeline { none, gather, gather_d32, gather_world, fold, fold_d32, ordered };
At1VkRenderPipeline build_pipeline(const Look &l, bool depth_only, bool alpha_only,
                                  PipelineUse use,
                                  FieldPipeline field = FieldPipeline::none,WorldPath path=WorldPath::none,bool local_color=false,
                                  At1VkShaderModule field_shader=nullptr) {
    const bool world=path!=WorldPath::none;
    At1VkVertexAttribute attrs[6] = {};
    const At1VkTextureFormat formats[6] = {At1VkTextureFormat_RG32Float, At1VkTextureFormat_R32Float, At1VkTextureFormat_RGBA32Float, At1VkTextureFormat_RGB32Float, At1VkTextureFormat_R32Float, At1VkTextureFormat_R32Uint};
    const std::uint64_t offsets[6] = {0, 8, 12, 28, 40, 44};
    for (int i = 0; i < 6; ++i) {
        attrs[i] = AT1_VK_VERTEX_ATTRIBUTE_INIT;
        attrs[i].format = formats[i];
        attrs[i].offset = offsets[i];
        attrs[i].shaderLocation = static_cast<std::uint32_t>(i);
    }
    At1VkVertexBufferLayout vbl = AT1_VK_VERTEX_BUFFER_LAYOUT_INIT;
    vbl.stepMode = At1VkVertexStepMode_Vertex;
    vbl.arrayStride = sizeof(Vtx);
    vbl.attributeCount = 6;
    vbl.attributes = attrs;
    auto world_index=AT1_VK_VERTEX_ATTRIBUTE_INIT;
    world_index.format=At1VkTextureFormat_R32Uint;world_index.shaderLocation=0;
    if(world) {vbl.arrayStride=sizeof(std::uint32_t);vbl.attributeCount=1;vbl.attributes=&world_index;}
    At1VkBlendState bs = AT1_VK_BLEND_STATE_INIT;
    bs.color.operation = l.op == 0 ? At1VkBlendOperation_Add : l.op == 1 ? At1VkBlendOperation_Subtract : At1VkBlendOperation_ReverseSubtract;
    bs.color.srcFactor = factor_of(l.src);
    bs.color.dstFactor = factor_of(l.dst);
    bs.alpha.operation = At1VkBlendOperation_Add;
    bs.alpha.srcFactor = At1VkBlendFactor_One;
    bs.alpha.dstFactor = At1VkBlendFactor_Zero;
    At1VkColorTargetState ct = AT1_VK_COLOR_TARGET_STATE_INIT;
    ct.format = At1VkTextureFormat_RGBA8Unorm;
    // Native integer-Z shaders can emit an exact source contribution and
    // use the ordinary attachment blend. Software composition retains its
    // default (One,Zero,Add) factors and never enables a second blend.
    const bool attachment_blend=!l.native_compose || l.src!=kOne || l.dst!=kZero || l.op!=0;
    ct.blend = (l.blend && attachment_blend && !depth_only && !alpha_only) ? &bs : nullptr;
    ct.writeMask = depth_only ? 0 : alpha_only ? 8 : l.mask;
    At1VkColorTargetState integer_depth = AT1_VK_COLOR_TARGET_STATE_INIT;
    integer_depth.format = At1VkTextureFormat_R32Uint;
    const bool write_depth=writes_depth(l,depth_only,alpha_only);
    integer_depth.writeMask=write_depth ? At1VkColorWriteMask_Red : At1VkColorWriteMask_None;
    const At1VkColorTargetState targets[]{ct,integer_depth};
    At1VkDepthStencilState ds = AT1_VK_DEPTH_STENCIL_STATE_INIT;
    ds.format = At1VkTextureFormat_Depth32Float;
    ds.depthWriteEnabled = write_depth ? AT1_VK_TRUE : AT1_VK_FALSE;
    ds.depthCompare = (l.native_compose && !l.hardware_z) || l.ztest == 0 ? At1VkCompareFunction_Always : l.ztest == 1 ? At1VkCompareFunction_GreaterEqual : At1VkCompareFunction_Greater;
    RasterParameters parameters{};
    parameters[0]=alpha_only;parameters[1]=l.pabe_pass;parameters[2]=l.scene_rgba8;
    const bool colour_draw=!depth_only && !alpha_only && g_round>0.0f;
    const bool shifted=colour_draw && l.blend && !l.premul && l.src>=kSrcA;
    parameters[3]=l.direct_color ? 6u : l.native_compose ? 5u : !colour_draw ? 0u :
        l.gs_source_over ? 4u : l.premul==1 ? 2u : l.premul==2 ? 3u : shifted ? 1u : 0u;
    parameters[4]=l.fix;parameters[5]=l.src==kInvSrcA || l.src==kInvConst;
    parameters[6]=std::bit_cast<std::uint32_t>(g_round);
    parameters[7]=depth_only;
    parameters[8]=l.fused_afail;parameters[9]=l.hardware_z;
    parameters[15]=shader_world_path(path);
    At1VkFragmentState fs = AT1_VK_FRAGMENT_STATE_INIT;
    fs.module = g_gpu.render_module;
    // Color-only passes must not export an integer-depth value. In particular,
    // the color half of split alpha testing preserves authored exact Z even
    // when the material compares a narrower source depth range.
    const bool fragment_depth=l.sloped_depth || l.hardware_z;
    const bool write_integer_depth=write_depth && !l.live_exact_depth;
    const char *raw_fragment = write_integer_depth ? (fragment_depth ? "fs_depth" : "fs") :
        (fragment_depth ? "fs_color_depth" : "fs_color");
    const char *fragment=raw_fragment;
    const bool solid_screen=l.solid_screen && (l.hardware_z || !l.ztest);
    if (solid_screen) fragment=write_integer_depth ? "fs_solid_screen" : "fs_solid_screen_color";
    if (l.ct24_sprite) fragment=l.ct24_pair ? "fs_ct24_pair" : "fs_ct24_sprite";
    if (l.ct24_depth_sprite) fragment="fs_ct24_depth_sprite";
    if (l.surface_rgb) fragment="fs_surface_rgb";
    if (local_color) {
        const bool sprite=l.ct24_sprite || l.ct24_depth_sprite;
        fs.module=sprite ? g_gpu.local_color_module : g_gpu.local_screen_module;
        fragment=sprite ? "fs_ct24_local" : "fs_screen_local";
    }
    if (l.reads_fork_alpha) fragment="fs_ct24_fork";
    fs.entryPoint = sv(fragment);
    if (std::string_view(fragment)=="fs_solid_screen" || std::string_view(fragment)=="fs_solid_screen_color" ||
        std::string_view(fragment)=="fs_ct24_fork" || std::string_view(fragment)=="fs_ct24_pair" ||
        std::string_view(fragment)=="fs_ct24_sprite" || std::string_view(fragment)=="fs_ct24_depth_sprite" ||
        std::string_view(fragment)=="fs_surface_rgb") fs.module=g_gpu.raster_utility_module;

    fs.targetCount = l.live_exact_depth ? 1u : std::size(targets);
    fs.targets = targets;
    At1VkRenderPipelineDescriptor d = AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    d.layout = local_color ? g_gpu.local_color_pl : world ? g_gpu.world_pl :
        l.reads_fork_alpha ? g_gpu.fork_alpha_pl : g_gpu.render_pl;
    // Both fragment-depth programs write the complete D32 value. Screen
    // vertices still carry v.z as the depth delta, and the fixed in-range
    // clip Z preserves the same coverage for flat attachment comparisons.
    d.vertex.entryPoint = sv(l.reads_fork_alpha ? "vs_ct24_fork" : fragment_depth ? "vs_depth" : "vs");
    d.vertex.bufferCount = 1;
    d.vertex.buffers = &vbl;
    if (solid_screen) d.vertex.entryPoint=sv("vs_solid_screen");
    if (l.ct24_sprite || l.ct24_depth_sprite || l.surface_rgb)
        d.vertex.entryPoint=sv("vs_ct24_sprite");
    if (world) {
        d.vertex.entryPoint=sv("vs_world");
        d.vertex.bufferCount=1;
        d.vertex.buffers=&vbl;
    }
    d.vertex.module=g_gpu.raster_utility_module;
    d.primitive.topology=At1VkPrimitiveTopology_TriangleList;
    d.primitive.cullMode = At1VkCullMode_None;
    d.primitive.frontFace = At1VkFrontFace_CCW;
    d.depthStencil = &ds;
    d.fragment = &fs;
    if (field != FieldPipeline::none) {
        const bool gather_world=field==FieldPipeline::gather_world;
        const bool gather=field==FieldPipeline::gather || field==FieldPipeline::gather_d32 || gather_world;
        fs.targets=nullptr;
        fs.targetCount=0;
        const bool ordered=field==FieldPipeline::ordered;
        fs.entryPoint=sv(gather_world ? "fs_world_feedback_capture" : ordered ? "fs_field_ordered" :
            gather ? "fs_field_capture" : "fs_field_fold");
        fs.module=ordered ? field_shader : g_gpu.raster_utility_module;
        d.layout=gather_world ? g_gpu.world_feedback_pl : gather || ordered ? g_gpu.field_pl : g_gpu.field_fold_pl;
        d.vertex.entryPoint=sv(gather_world ? "vs_world_feedback_capture" : ordered ? "vs_depth" :
            gather ? "vs_field" : "vs_field_write");
        d.vertex.module=g_gpu.raster_utility_module;
        if (!gather && !ordered) { d.vertex.bufferCount=0; d.vertex.buffers=nullptr; }
        ds.depthWriteEnabled=gather ? AT1_VK_FALSE : AT1_VK_TRUE;
        ds.depthCompare=At1VkCompareFunction_Always;
        d.depthStencil=gather ? nullptr : &ds;
        parameters={};parameters[15]=gather_world ? unsigned(WorldPath::model) : 4;
        parameters[9]=field==FieldPipeline::gather_d32 || field==FieldPipeline::fold_d32;
        return raster_material(d,parameters,PipelineUse::Program);
    }
    const bool stock=!world && l.stock_level_zero && (fragment==raw_fragment ||
        (local_color && !l.ct24_sprite && !l.ct24_depth_sprite));
    if (stock) fs.entryPoint=sv(stock_fragment(fragment));
    if (!world && fragment==raw_fragment) {
        if (l.surface_sampling==SurfaceSampling::fixed_point) {
            fs.entryPoint=sv(write_integer_depth ? (fragment_depth ? "fs_depth_surface_point" : "fs_surface_point") :
                (fragment_depth ? "fs_color_depth_surface_point" : "fs_color_surface_point"));
        } else if (l.surface_sampling==SurfaceSampling::level_zero) {
            fs.entryPoint=sv(write_integer_depth ? (fragment_depth ? "fs_depth_surface" : "fs_surface") :
                (fragment_depth ? "fs_color_depth_surface" : "fs_color_surface"));
        }
    }
    if (l.captured_band && !world && std::string_view(fragment)=="fs_color") {
        fs.entryPoint=sv("fs_color_band");
    }
    return raster_material(d,parameters,use);
}

At1VkRenderPipeline pipeline_for(const Look &l, bool depth_only, bool alpha_only,
                                WorldPath path=WorldPath::none,bool local_color=false) {
    const auto key=pipe_key(l,depth_only,alpha_only,local_color);
    auto &pipelines = pipeline_cache(path);
    if (const auto it = pipelines.find(key); it != pipelines.end()) return it->second;
    const auto pipeline = build_pipeline(l, depth_only, alpha_only, PipelineUse::Draw, FieldPipeline::none, path,local_color);
    if (pipeline) pipelines.emplace(key, pipeline);
    return pipeline;
}

At1VkBlendFactor pc_factor(pc_material::Factor factor,bool dual) {
    using F=pc_material::Factor;
    switch(factor) {
    case F::zero:return At1VkBlendFactor_Zero;
    case F::one:return At1VkBlendFactor_One;
    case F::source_alpha:return dual ? At1VkBlendFactor_Src1Alpha : At1VkBlendFactor_SrcAlpha;
    case F::inverse_source_alpha:return dual ? At1VkBlendFactor_OneMinusSrc1Alpha : At1VkBlendFactor_OneMinusSrcAlpha;
    case F::constant:return At1VkBlendFactor_Constant;
    case F::inverse_constant:return At1VkBlendFactor_OneMinusConstant;
    }
    return At1VkBlendFactor_Zero;
}

// Every key describes a PC pipeline, independently of the source register
// encoding. References and fixed fade values remain material parameters.
std::uint64_t pc_pipeline_key(const pc_material::Material &material,
        const pc_material::CoveragePass &pass,WorldPath path,bool replacement) {
    // The alpha-only pass has no attachment blend and returns raw opacity.
    // Its RGB factors and premultiplication are not pipeline inputs. Retaining
    // them here would allocate identical materials whenever an actor changes
    // blend mode without changing the opacity contract.
    const auto source=pass.alpha_only ? pc_material::Factor::one : material.source;
    const auto destination=pass.alpha_only ? pc_material::Factor::zero : material.destination;
    const auto operation=pass.alpha_only ? pc_material::Operation::add : material.operation;
    const auto premultiply=pass.alpha_only ? pc_material::Premultiply::none : material.premultiply;
    const bool factor_alpha=material.uses_alpha_factor() && !pass.alpha_only && !pass.dual_source;
    return std::uint64_t(source) | (std::uint64_t(destination)<<3) |
        (std::uint64_t(operation)<<6) | (std::uint64_t(material.depth)<<8) |
        (std::uint64_t(pass.gate)<<10) | (std::uint64_t(pass.color_mask)<<13) |
        (std::uint64_t(pass.depth_write)<<17) | (std::uint64_t(pass.alpha_only)<<18) |
        (std::uint64_t(pass.dual_source)<<19) |
        (std::uint64_t(factor_alpha)<<22) | (std::uint64_t(replacement)<<23) |
        (std::uint64_t(path)<<24) | (std::uint64_t(material.exact_texel_filter)<<28) |
        (std::uint64_t(premultiply)<<30);
}

enum class PairedMaterial : unsigned { none, ordinary, coverage, signed_over };

At1VkRenderPipeline pc_pipeline_for(const pc_material::Material &material,
        const pc_material::CoveragePass &pass,WorldPath path,bool replacement,PipelineUse use,
        bool indirect=false,bool covered_field=false,bool stock_level_zero=false,bool floating_input=false,bool repeat_modulate=false,
        bool covered_repeat=false,PairedMaterial paired=PairedMaterial::none,bool literal=false) {
    const bool paired_depth=paired!=PairedMaterial::none;
    const auto key=pc_pipeline_key(material,pass,path,replacement)|(std::uint64_t(indirect)<<27)|
        (std::uint64_t(covered_field)<<33)|(std::uint64_t(stock_level_zero)<<34)|(std::uint64_t(floating_input)<<35)|
        (std::uint64_t(repeat_modulate)<<36)|(std::uint64_t(covered_repeat)<<37)|(std::uint64_t(paired)<<38)|(std::uint64_t(literal)<<40);
    if(const auto found=g_gpu.pc_pipelines.find(key);found!=g_gpu.pc_pipelines.end())return found->second;

    // An unused secondary blend source leaves the first output untouched.
    // Keep a single fragment interface per device; the actual blend factors
    // and choice of stored/factor alpha still belong to each material.
    if(!g_gpu.render_module)throw std::logic_error("native material shader interface was not initialized");
    auto blend=AT1_VK_BLEND_STATE_INIT;
    using Op=pc_material::Operation;
    blend.color.operation=material.operation==Op::subtract ? At1VkBlendOperation_Subtract :
        material.operation==Op::reverse_subtract ? At1VkBlendOperation_ReverseSubtract : At1VkBlendOperation_Add;
    blend.color.srcFactor=pc_factor(material.source,pass.dual_source);
    blend.color.dstFactor=pc_factor(material.destination,pass.dual_source);
    blend.alpha.srcFactor=At1VkBlendFactor_One;
    blend.alpha.dstFactor=At1VkBlendFactor_Zero;
    auto color=AT1_VK_COLOR_TARGET_STATE_INIT;
    color.format=At1VkTextureFormat_RGBA8Unorm;
    color.writeMask=pass.color_mask;
    // Opaque replacements and signed composition already supply the final
    // RGB value. Only source-over asks the attachment to mix the old color.
    const bool ordered_paired=paired_depth && paired!=PairedMaterial::ordinary;
    color.blend=paired!=PairedMaterial::signed_over && material.blended() &&
        !pass.alpha_only && (pass.color_mask&7u) ? &blend : nullptr;
    // Depth independence is a material-pass property, not a geometric
    // specialization. Keep the same batch key for every compatible object.
    const bool color_only=!paired_depth && !pass.depth_write && material.depth==pc_material::DepthCompare::always;
    auto depth=AT1_VK_DEPTH_STENCIL_STATE_INIT;
    depth.format=At1VkTextureFormat_Depth32Float;
    depth.depthWriteEnabled=pass.depth_write ? AT1_VK_TRUE : AT1_VK_FALSE;
    depth.depthCompare=color_only ? At1VkCompareFunction_Undefined :
        material.depth==pc_material::DepthCompare::greater ? At1VkCompareFunction_Greater :
        material.depth==pc_material::DepthCompare::greater_equal ? At1VkCompareFunction_GreaterEqual : At1VkCompareFunction_Always;
    RasterParameters parameters{};
    parameters[2]=replacement;parameters[9]=floating_input;
    parameters[10]=repeat_modulate ? 3u : !covered_field && !color_only ? 2u : 1u;
    parameters[11]=unsigned(pass.gate);
    parameters[12]=material.exact_texel_filter;
    parameters[13]=pass.alpha_only ? 0u : unsigned(material.premultiply);
    parameters[14]=material.uses_alpha_factor() && !pass.alpha_only && !pass.dual_source;
    if(ordered_paired) {
        parameters[1]=static_cast<unsigned>(paired)-1; // coverage or signed source-over
        // Both attachments hold the same exact Z16. Read-only fragments emit
        // min(source, previous), allowing D32 to reject a source behind it.
        depth.depthWriteEnabled=AT1_VK_TRUE;
        depth.depthCompare=At1VkCompareFunction_GreaterEqual;
    }
    parameters[15]=shader_world_path(path);
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module=g_gpu.render_module;
    fragment.entryPoint=sv(color_only ? g_gpu.pc_color_entry : g_gpu.pc_depth_entry);
    fragment.targetCount=1;fragment.targets=&color;
    std::array<At1VkColorTargetState,2> covered_targets{AT1_VK_COLOR_TARGET_STATE_INIT,color};
    if (paired_depth) {
        covered_targets[0]=color;
        covered_targets[1]=AT1_VK_COLOR_TARGET_STATE_INIT;
        covered_targets[1].format=At1VkTextureFormat_R32Uint;
        // The ordinary shader compares against D32 without sampling R32.
        // Only a writer may replace either depth plane.
        covered_targets[1].writeMask=ordered_paired || pass.depth_write ? 1u : 0u;
        fragment.targets=covered_targets.data();fragment.targetCount=2;
    }
    if (covered_field) {
        covered_targets[0].format=At1VkTextureFormat_R32Uint;
        covered_targets[0].writeMask=1;
        fragment.module=g_gpu.covered_field_module;
        fragment.entryPoint=sv("fs_covered_field");
        fragment.targets=covered_targets.data();fragment.targetCount=covered_targets.size();
        // A failed alpha test re-emits the current Z. It passes equality
        // here, while the shader still applies the material's exact Z test.
        depth.depthCompare=At1VkCompareFunction_GreaterEqual;
        depth.depthWriteEnabled=AT1_VK_TRUE;
    }

    if (stock_level_zero) {
        const char *entry=stock_fragment(fragment.entryPoint.data);
        if (path==WorldPath::unlit_model) {
            if (covered_field) entry=covered_repeat ? "fs_covered_unlit_repeat" : "fs_covered_unlit_stock";
            else if (repeat_modulate) {
                if (ordered_paired) fragment.module=g_gpu.map_local_module;
                entry=ordered_paired ? "fs_pc_repeat_paired" :
                    paired_depth ? "fs_pc_repeat_attachment" : "fs_pc_repeat_modulate";
            }
            else if (!color_only && g_gpu.pc_dual_source) entry="fs_pc_unlit_dual_stock";
        }
        fragment.entryPoint=sv(entry);
    }

    auto index=AT1_VK_VERTEX_ATTRIBUTE_INIT;
    index.format=At1VkTextureFormat_R32Uint;index.shaderLocation=0;
    auto candidate=index;
    candidate.shaderLocation=1;
    std::array<At1VkVertexBufferLayout,2> vertices{
        AT1_VK_VERTEX_BUFFER_LAYOUT_INIT,AT1_VK_VERTEX_BUFFER_LAYOUT_INIT};
    vertices[0].arrayStride=sizeof(std::uint32_t);vertices[0].attributeCount=1;vertices[0].attributes=&index;
    vertices[1]=vertices[0];vertices[1].stepMode=At1VkVertexStepMode_Instance;vertices[1].attributes=&candidate;
    auto desc=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.label=sv(indirect ? "native indirect world material" : "native world material");
    desc.layout=literal ? g_gpu.paired_vertex_layout : paired_depth ? g_gpu.paired_roster_layout : covered_field ? g_gpu.covered_field_pl : indirect ? g_gpu.world_indirect_pl : g_gpu.world_pl;
    desc.vertex.module=g_gpu.raster_utility_module;
    // The material owns the geometry path. Select a finite prepared vertex
    // profile instead of processing shader overrides at runtime.
    constexpr std::array direct_paths{"vs_world_field","vs_world_model","vs_world_particle","vs_world","vs_world_unlit_model","vs_world"};
    constexpr std::array indirect_paths{"vs_world_indirect_field","vs_world_indirect_model","vs_world_indirect_particle",
        "vs_world_indirect","vs_world_indirect_unlit_model","vs_world_indirect"};
    desc.vertex.entryPoint=sv(covered_field && path==WorldPath::field ? "vs_covered_field" :
        (indirect ? indirect_paths : direct_paths)[static_cast<unsigned>(path)]);
    desc.vertex.bufferCount=indirect ? 2 : 1;desc.vertex.buffers=vertices.data();
    std::array<At1VkVertexAttribute,6> literal_attributes;
    if (literal) {
        for (unsigned i=0;i<literal_attributes.size();++i) {
            literal_attributes[i]=AT1_VK_VERTEX_ATTRIBUTE_INIT;
            literal_attributes[i].format=At1VkTextureFormat_RGBA32Uint;
            literal_attributes[i].offset=16u*i;literal_attributes[i].shaderLocation=i;
        }
        vertices[0].arrayStride=sizeof(PairedWorldVertex);
        vertices[0].attributeCount=literal_attributes.size();vertices[0].attributes=literal_attributes.data();
        desc.vertex.bufferCount=1;desc.vertex.entryPoint=sv("vs_paired_world");
    }
    desc.primitive.topology=At1VkPrimitiveTopology_TriangleList;
    desc.primitive.cullMode=At1VkCullMode_None;desc.primitive.frontFace=At1VkFrontFace_CCW;
    desc.depthStencil=&depth;desc.fragment=&fragment;
    const auto result=raster_material(desc,parameters,use);
    if(result && use!=PipelineUse::Program && use!=PipelineUse::Collect)g_gpu.pc_pipelines.emplace(key,result);

    return result;
}

At1VkDescriptorSetLayout make_layout(Context &c, std::initializer_list<At1VkDescriptorSetLayoutEntry> entries) {
    std::vector<At1VkDescriptorSetLayoutEntry> e(entries);
    At1VkDescriptorSetLayoutDescriptor d = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    d.entryCount = e.size();
    d.entries = e.data();
    return at1VkDeviceCreateDescriptorSetLayout(c.device, &d);
}

constexpr unsigned field_batch_max=16;
constexpr std::uint64_t field_sample_bytes=32u<<20;
using FieldMetadata=std::array<std::uint32_t,8+8*field_batch_max>;
// The surviving Screen field resolver reads immutable CPU metadata.
NativeParameterArena<std::tuple_size_v<FieldMetadata>,At1VkBufferUsage_Storage> field_params;
NativeParameterArena<8,At1VkBufferUsage_Uniform> canvas_replay_params{"canvas replay rectangle"};

struct FieldMetadataBinding {
    At1VkDescriptorSet group{};
    std::uint32_t offset{};
    bool pinned{};
    explicit operator bool() const {return group!=nullptr;}
    void reset() {
        if (group) {
            if (pinned) at1VkDescriptorSetRelease(group);
            else memlog::del_group(group);
        }
        *this={};
    }
};

class FieldMetadataGroups {
    At1VkBuffer page_{},samples_{};
    At1VkDescriptorSetLayout layout_{};
    std::uint64_t page_range_{};
    At1VkDescriptorSet page_group_{};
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
            at1VkDescriptorSetAddRef(page_group_);
            return {page_group_,static_cast<std::uint32_t>(meta.offset),true};
        }
        At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        meta.bind(entries[0]);
        if (use_page) entries[0].offset=0; // actual slice selected at bind time
        entries[1].binding=1; entries[1].buffer=g_gpu.field_samples; entries[1].size=field_sample_bytes;
        auto gd=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        gd.label=sv("native field metadata");
        gd.layout=g_gpu.field_layout; gd.entryCount=std::size(entries); gd.entries=entries;
        const auto group=memlog::new_group(c.device,&gd);
        if (!group || !use_page) return {group,0,false};
        // Cache holds the page's exact buffer reference. An older group is
        // still pinned by an admitted or encoded batch across rollover.
        if (page_group_) memlog::del_group(page_group_);
        page_=meta.buffer; page_range_=meta.size; page_group_=group;
        samples_=g_gpu.field_samples;layout_=g_gpu.field_layout;
        at1VkDescriptorSetAddRef(group);
        return {group,static_cast<std::uint32_t>(meta.offset),true};
    }
};

bool prepare_field_pipelines() {
    auto &g=g_gpu;
    auto &c=*g.ctx;
    auto l=AT1_VK_LIMITS_INIT;
    if (at1VkDeviceGetLimits(c.device,&l)!=At1VkStatus_Success ||
        l.maxStorageBufferBindingSize<field_sample_bytes || l.maxBufferSize<field_sample_bytes ||
        l.maxStorageBuffersPerShaderStage<3) return false;
    g.field_storage_alignment=l.minStorageBufferOffsetAlignment;
    auto meta=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT, samples=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    samples.visibility=At1VkShaderStage_Fragment;
    meta.visibility=samples.visibility|At1VkShaderStage_Vertex;
    g.field_dynamic_meta=l.maxDynamicStorageBuffersPerPipelineLayout>=1;
    meta.type=g.field_dynamic_meta ? At1VkDescriptor_DynamicStorageBuffer : At1VkDescriptor_StorageBuffer;
    samples.binding=1; samples.type=At1VkDescriptor_StorageBuffer;
    g.field_layout=make_layout(c,{meta,samples});
    auto color=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT, raw=color, raster=color;
    color.visibility=raw.visibility=raster.visibility=At1VkShaderStage_Fragment;
    color.binding=9; raw.binding=10; raster.binding=11;
    color.type=raw.type=At1VkDescriptor_StorageImage;
    raster.type=At1VkDescriptor_SampledImage;
    g.field_inputs_layout=make_layout(c,{color,raw,raster});
    if (!g.field_layout || !g.field_inputs_layout)return false;
    const auto layout=[&](std::initializer_list<At1VkDescriptorSetLayout> groups) {
        auto pd=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pd.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t);
        pd.descriptorSetLayoutCount=groups.size();pd.descriptorSetLayouts=groups.begin();
        return at1VkDeviceCreatePipelineLayout(c.device,&pd);
    };
    g.field_pl=layout({g.render_layout,g.field_layout,g.field_inputs_layout});
    if (!g.field_pl)return false;
    if (at1VkDeviceHasOrderedFragmentInterlock(c.device)) {
        const auto shader=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterMapOrdered);
        if (!shader)return false;
        g.field_ordered=build_pipeline({},false,false,PipelineUse::Draw,FieldPipeline::ordered,WorldPath::none,false,shader);
        at1VkShaderModuleRelease(shader);
        return g.field_ordered!=nullptr;
    }
    g.field_fold_pl=layout({g.field_inputs_layout,g.field_layout});
    if (!g.field_fold_pl)return false;
    g.field_gather=build_pipeline({},false,false,PipelineUse::Draw,FieldPipeline::gather);
    g.field_gather_d32=build_pipeline({},false,false,PipelineUse::Draw,FieldPipeline::gather_d32);
    g.field_fold=build_pipeline({},false,false,PipelineUse::Draw,FieldPipeline::fold);
    g.field_fold_d32=build_pipeline({},false,false,PipelineUse::Draw,FieldPipeline::fold_d32);
    g.world_feedback_pl=layout({g.world_layout,g.world_camera_layout,g.field_layout});
    if (g.world_feedback_pl) g.world_feedback_gather=build_pipeline({},false,false,PipelineUse::Program,
        FieldPipeline::gather_world,WorldPath::model);
    if (!g.field_gather || !g.field_gather_d32 || !g.field_fold || !g.field_fold_d32 || !g.world_feedback_gather)return false;
    g.field_samples=make_buffer(c,field_sample_bytes,At1VkBufferUsage_Storage|At1VkBufferUsage_CopyDst);
    return g.field_samples!=nullptr;
}

At1VkDescriptorSet create_field_inputs(At1VkTexture color,At1VkTexture raw,At1VkTexture raster) {
    At1VkDescriptorSetEntry e[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    e[0].binding=9;e[0].textureView=color;
    e[1].binding=10;e[1].textureView=raw;
    e[2].binding=11;e[2].textureView=raster;
    auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    desc.layout=g_gpu.field_inputs_layout;desc.entryCount=std::size(e);desc.entries=e;
    return memlog::new_group(g_gpu.ctx->device,&desc);
}

bool build_layouts(Context &c) {
    Gpu &G = g_gpu;
    // layouts and pipelines
    At1VkDescriptorSetLayoutEntry rl[9];
    for (int i = 0; i < 9; ++i) {
        rl[i] = AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        rl[i].binding = static_cast<std::uint32_t>(i);
    }
    rl[0].visibility = At1VkShaderStage_Vertex|At1VkShaderStage_Fragment;
    rl[1].visibility = At1VkShaderStage_Vertex; // resident World geometry
    rl[0].type = rl[1].type = At1VkDescriptor_StorageBuffer;
    rl[2].visibility = static_cast<At1VkShaderStage>(At1VkShaderStage_Vertex | At1VkShaderStage_Fragment);  // the fragment stage reads view.z (the depth load)
    rl[2].type = At1VkDescriptor_UniformBuffer;
    rl[4].visibility=rl[5].visibility=At1VkShaderStage_Fragment;
    rl[4].type=At1VkDescriptor_SampledImage;
    rl[5].type=At1VkDescriptor_Sampler;
    rl[6].visibility = At1VkShaderStage_Fragment;  // the picture of another target, sampled directly
    rl[6].type = At1VkDescriptor_SampledImage;
    rl[7]=rl[6];rl[7].binding=7;
    rl[8]=rl[6];rl[8].binding=8;
    G.render_layout = make_layout(c, {rl[0], rl[1], rl[2], rl[4], rl[5], rl[6], rl[7], rl[8]});
    const auto pipeline_layout = [&](std::initializer_list<At1VkDescriptorSetLayout> ls) {
        std::vector<At1VkDescriptorSetLayout> v(ls);
        At1VkPipelineLayoutDescriptor d = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        d.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t);
        d.descriptorSetLayoutCount = v.size();
        d.descriptorSetLayouts = v.data();
        return at1VkDeviceCreatePipelineLayout(c.device, &d);
    };
    G.render_pl = pipeline_layout({G.render_layout});
    if (g_native_color_state && at1VkDeviceHasFeature(c.device,At1VkFeatureName_OrderedColorAttachmentRead)) {
        auto input=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        input.binding=6;input.visibility=At1VkShaderStage_Fragment;input.type=At1VkDescriptor_InputAttachment;
        G.local_color_layout=make_layout(c,{input});
        if (!G.local_color_layout) return false;
        G.local_color_pl=pipeline_layout({G.render_layout,G.local_color_layout});
        if (!G.local_color_pl) return false;
    }
    // The full CT24 raster needs only its flat setup, view and retained
    // alpha. Do not expand the general Screen layout or bind unused images,
    // a sampler, geometry arena or destination-depth snapshot.
    auto fork_setup=rl[0],fork_view=rl[2];
    fork_setup.visibility=fork_view.visibility=At1VkShaderStage_Vertex;
    G.fork_alpha_layout=make_layout(c,{fork_setup,fork_view,rl[7]});
    if (!G.fork_alpha_layout) return false;
    G.fork_alpha_pl=pipeline_layout({G.fork_alpha_layout});
    if (!G.fork_alpha_pl) {
        at1VkDescriptorSetLayoutRelease(std::exchange(G.fork_alpha_layout,nullptr));
        return false;
    }
    rl[2].type=At1VkDescriptor_DynamicUniformBuffer;
    auto model=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    model.binding=9;model.visibility=At1VkShaderStage_Vertex;
    model.type=At1VkDescriptor_DynamicUniformBuffer;
    auto uv_left=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    uv_left.binding=10;uv_left.visibility=At1VkShaderStage_Vertex;
    uv_left.type=At1VkDescriptor_StorageBuffer;
    auto uv_right=uv_left;uv_right.binding=11;
    G.world_layout=make_layout(c,{rl[0],rl[1],rl[2],rl[4],rl[5],rl[6],rl[7],rl[8],model,uv_left,uv_right});
    auto camera=model;camera.binding=2;
    G.world_camera_layout=make_layout(c,{camera});
    G.world_pl=pipeline_layout({G.world_layout,G.world_camera_layout});
    if (G.local_color_layout && at1VkDeviceHasFeature(c.device,At1VkFeatureName_IndependentBlend)) {
        G.covered_field_pl=pipeline_layout({G.world_layout,G.world_camera_layout,G.local_color_layout});
        if (!G.covered_field_pl)return false;
    }
    if (G.world_indirect) {
        auto candidates=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        candidates.binding=3; candidates.visibility=At1VkShaderStage_Vertex|At1VkShaderStage_Compute;
        candidates.type=At1VkDescriptor_DynamicStorageBuffer;
        auto poses=candidates;poses.binding=4;poses.type=At1VkDescriptor_StorageBuffer;
        auto cameras=poses;cameras.binding=5;
        G.world_indirect_input=make_layout(c,{candidates,poses,cameras});
        auto commands=poses;commands.binding=12;commands.visibility=At1VkShaderStage_Compute;
        G.world_indirect_output=make_layout(c,{commands});
        G.world_indirect_pl=pipeline_layout({G.world_layout,G.world_indirect_input});
        if(G.covered_field_pl) {
            auto first=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
            first.visibility=At1VkShaderStage_Fragment; first.type=At1VkDescriptor_InputAttachment;
            auto second=first;second.binding=1;
            G.paired_roster_inputs=make_layout(c,{first,second});
            if(G.paired_roster_inputs) {
                G.paired_roster_layout=pipeline_layout({G.world_layout,G.world_indirect_input,G.paired_roster_inputs});
                G.paired_vertex_layout=pipeline_layout({G.world_layout,G.world_camera_layout,G.paired_roster_inputs});
            }
        }
        G.world_indirect_compute_pl=pipeline_layout({G.world_indirect_output,G.world_indirect_input});
        if (!G.world_indirect_input || !G.world_indirect_output || !G.world_indirect_pl || !G.world_indirect_compute_pl)
            return false;
    }
    auto local=rl[1],pose=rl[2];
    local.visibility=pose.visibility=model.visibility=uv_left.visibility=uv_right.visibility=At1VkShaderStage_Compute;
    G.world_uv_inputs=make_layout(c,{local,pose,model,uv_left,uv_right});
    auto output=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    output.binding=0;output.visibility=At1VkShaderStage_Compute;output.type=At1VkDescriptor_StorageBuffer;
    auto operation=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    operation.binding=1;operation.visibility=At1VkShaderStage_Compute;operation.type=At1VkDescriptor_DynamicUniformBuffer;
    G.world_uv_outputs=make_layout(c,{output,operation});
    G.world_uv_pl=pipeline_layout({G.world_uv_inputs,G.world_uv_outputs});

    G.pc_color_entry = G.pc_dual_source ? "fs_pc_dual_color_only" : "fs_pc_color_only";
    G.pc_depth_entry = G.pc_dual_source ? "fs_pc_dual" : "fs_pc_material";
    G.render_module = at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterMaterial);
    if (!G.render_module) return false;
    G.raster_utility_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterUtility);
    if(!G.raster_utility_module) return false;
    if (G.local_color_pl) {
        G.local_color_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_Ct24Local);
        G.local_screen_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterScreenLocal);
        if (!G.local_color_module || !G.local_screen_module) return false;
    }
    if (G.covered_field_pl) {
        G.covered_field_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterCoveredField);
        G.map_local_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterMapLocal);
        if (!G.covered_field_module || !G.map_local_module) return false;
    }
    return true;
}

} // namespace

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

struct ResourcePrefixStamp {
    std::uint64_t epoch{},layout{};
    bool operator==(const ResourcePrefixStamp &) const = default;
};
struct SeedDepthValue {
    std::uint16_t raw{};
    bool float_known{};
};
struct SeedDepthPrefix {
    ResourcePrefixStamp stamp;
    std::uint64_t revision{};
    std::optional<SeedDepthValue> value;
    std::optional<SeedDepthValue> at(ResourcePrefixStamp current,std::uint64_t version) const noexcept {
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
// A frozen read owns an independent sampled image. Allocate it only when an
// ordered copy will populate it, using the extent of its source attachment.
At1VkTexture feedback_image(At1VkDevice device,unsigned width,unsigned height,At1VkTextureFormat format,bool snapshot=true) {
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.format=format;
    desc.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
    desc.sceneSnapshot=snapshot;
    const auto image=memlog::new_texture(device,&desc);
    if (!image)throw std::runtime_error("Cannot allocate sampled feedback image");
    return image;
}

struct Gen;
enum class DepthAuthority { paired, paired_from_raster, raster, raster_and_raw_ceiling };

constexpr bool raw_depth_pending(DepthAuthority value) noexcept {
    return value==DepthAuthority::raster || value==DepthAuthority::raster_and_raw_ceiling;
}
struct SceneDepth {
    // Deferred banks that own a shared-Z dependency, in source order.
    // A color-only continuation can remain dirty independently of this list.
    std::vector<Gen *> pending_banks;
    std::shared_ptr<const SceneSurfaceValue> saved;
    std::array<SceneCheckpointPlane,2> checkpoint_z;
    bool backdrop_depth_clear{};
    std::uint64_t resource{},last_writer_color{};
    // The same physical Z plane can be shared by several color banks.
    std::uint64_t motion_revision{};
    ResourcePrefixStamp motion_clean_z; // proved overwrite, before any marked writer
    SeedDepthPrefix seed_depth_prefix;
    // Set only by a complete paired import/clear. Reconciliation from an
    // authored float or fixed-pipeline raster depth does not prove this map.
    bool exact_float_view = false;
    bool z16_range = false; // compatible native/raw depth domain, independent of exact float quantization
    bool z24_range = false;
    // D32 is authoritative after a native material/effect write. The integer
    // plane is an export for materials that actually consume integer depth,
    // not a second output of every native draw.
    DepthAuthority authority = DepthAuthority::paired;
    bool sampled_integer_ = false;
    // Empty while pending means the source may have changed anywhere.
    scene_snapshot_batch::Rect dirty_integer_{};
    // With independent raw inputs, the untouched gap between two writers is
    // still owned by R32. Its samples cannot be exported from a bounding box.
    std::vector<scene_snapshot_batch::Rect> independent_writes;
    // A regional export can divide the pending raster-derived area. Keep
    // its disjoint remainder so another reader can use the exported pixels.
    std::vector<scene_snapshot_batch::Rect> raster_export_regions;
    // These samples are all reconstructible from D32. A conservative
    // envelope bounds the recorder's work if tiny reads fragment it.
    static constexpr std::size_t raster_export_region_limit=64;
    bool integer_pending() const noexcept { return raw_depth_pending(authority); }
    bool integer_pending_in(scene_snapshot_batch::Rect region) const noexcept {
        if (!integer_pending()) return false;
        if (!region.area() || !dirty_integer_.area()) return true;
        if (!scene_snapshot_batch::intersection(dirty_integer_,region).area()) return false;
        const auto &regions=authority==DepthAuthority::raster ? raster_export_regions : independent_writes;
        return regions.empty() || std::ranges::any_of(regions,[&](auto pending) {
            return scene_snapshot_batch::intersection(pending,region).area()!=0;
        });
    }
    void reset_dirty_integer(scene_snapshot_batch::Rect bounds={}) {
        dirty_integer_=bounds;
        independent_writes.clear();
        raster_export_regions.clear();
    }
    bool raster_supplies_integer() const noexcept {
        return authority==DepthAuthority::raster || authority==DepthAuthority::paired_from_raster ||
            (authority==DepthAuthority::paired && exact_float_view && z24_range);
    }
    void adopt_copied_depth(const SceneDepth &source) {
        checkpoint_z={};
        backdrop_depth_clear=source.backdrop_depth_clear;
        authority=source.authority;
        dirty_integer_=source.dirty_integer_;
        independent_writes=source.independent_writes;
        raster_export_regions=source.raster_export_regions;
        exact_float_view=source.exact_float_view;
        z16_range=source.z16_range;
        z24_range=source.z24_range;
    }
    std::uint32_t raw_upper_bound() const noexcept {
        return z16_range ? 0xffffu : z24_range ? 0xffffffu : ~0u;
    }
    bool raw_fits_mask(std::uint32_t mask) const noexcept {
        return mask==~0u || (mask==0xffffu && z16_range) || (mask==0xffffffu && z24_range);
    }
    bool supports_native_compare(std::uint32_t mask) const noexcept {
        // Ordinary materials order the canonical D32 values directly. A
        // fractional authored depth need not have an equivalent integer.
        return z16_range || (mask==0xffffffu && z24_range);
    }
    bool needs_depth_bounds(scene_snapshot_batch::Rect scissor) const noexcept {
        // A later raw read must keep independent values outside a bounded writer
        // even if this depth owner has not yet served its first integer read.
        if ((authority==DepthAuthority::paired && !raster_supplies_integer()) || !independent_writes.empty())return true;
        if (!sampled_integer_ || !integer_pending()) return sampled_integer_ && exact_float_view;
        const auto dirty=dirty_integer_;
        if (!dirty.area()) return false;
        return scissor.x<dirty.x || scissor.y<dirty.y ||
            scissor.x+scissor.w>dirty.x+dirty.w || scissor.y+scissor.h>dirty.y+dirty.h;
    }
    void mark_native_depth_write(std::uint32_t mask=0xffffffu,bool quantized=false,
                                 scene_snapshot_batch::Rect bounds={}) {
        checkpoint_z={};
        backdrop_depth_clear=false;
        if (!integer_pending()) {
            const bool derive=raster_supplies_integer() || (!bounds.area() && z24_range);
            authority=derive ? DepthAuthority::raster : DepthAuthority::raster_and_raw_ceiling;
            reset_dirty_integer(bounds);
            if (!derive && bounds.area()) independent_writes.push_back(bounds);
        } else if (dirty_integer_.area()) {
            if (!raster_export_regions.empty()) {
                using scene_snapshot_batch::intersection;
                if (!bounds.area() || intersection(dirty_integer_,bounds)==dirty_integer_)
                    raster_export_regions.clear();
                else if (std::ranges::none_of(raster_export_regions,[&](auto region) {
                    return intersection(region,bounds)==bounds;
                })) {
                    auto prior=std::move(raster_export_regions);
                    raster_export_regions={bounds};
                    for (const auto region:prior)
                        scene_snapshot_batch::outside(region,bounds,[&](auto rest){raster_export_regions.push_back(rest);});
                    if (raster_export_regions.size()>raster_export_region_limit) raster_export_regions.clear();
                }
            }
            dirty_integer_=bounds.area() ? scene_snapshot_batch::unite(dirty_integer_,bounds) : scene_snapshot_batch::Rect{};
            if (!bounds.area()) independent_writes.clear();
            else if (!independent_writes.empty()) {
                auto &last=independent_writes.back();
                const auto both=scene_snapshot_batch::unite(last,bounds);
                const auto overlap=scene_snapshot_batch::intersection(last,bounds);
                if (both.area()==last.area()+bounds.area()-overlap.area()) last=both;
                else independent_writes.push_back(bounds);
            }
        }
        exact_float_view &= quantized;
        z16_range &= mask<=0xffffu;
        z24_range &= mask<=0xffffffu;
    }
    // The caller must close attachment passes first. Replay supplies its
    // private D32 output; the reusable scratch owner has no float texture.
    void ensure_integer(At1VkEncoder,unsigned width,unsigned height,At1VkTexture floating=nullptr,
                        scene_snapshot_batch::Rect requested={});
    // Field writes quantized 16-bit depth to both planes. A deferred 24-bit
    // export therefore remains valid across the complete ordered fold.
    bool field_reads_raster(At1VkEncoder encoder,unsigned width,unsigned height,At1VkTexture floating,
                           scene_snapshot_batch::Rect bounds,bool gather_now) {
        if (gather_now && authority==DepthAuthority::raster &&
            (at1VkTextureGetUsage(floating)&At1VkTextureUsage_TextureBinding))return true;
        ensure_integer(encoder,width,height,floating,bounds);
        return false;
    }
    bool world_attachment_compare(std::uint32_t mask) const noexcept {
        // Z32 can saturate but still orders above a certified Z16 destination.
        return exact_float_view && supports_native_compare(mask);
    }
    void native_write(bool paired,std::uint32_t upper_bound) noexcept {
        checkpoint_z={};
        backdrop_depth_clear=false;
        if (authority==DepthAuthority::paired_from_raster && (!paired || upper_bound>0xffffffu))
            authority=DepthAuthority::paired;
        exact_float_view &= paired;
        z16_range &= upper_bound<=0xffffu;
        z24_range &= upper_bound<=0xffffffu;
    }
    void native_clear() noexcept {
        checkpoint_z={};
        exact_float_view=z16_range=z24_range=true;
        reset_dirty_integer();
        authority=DepthAuthority::paired;
    }
    At1VkTexture texture{};
    At1VkTexture integer{}, snapshot{};
    At1VkTexture snapshot_destination() {
        if (!snapshot) snapshot=feedback_image(g_gpu.ctx->device,at1VkTextureGetWidth(integer),
            at1VkTextureGetHeight(integer),At1VkTextureFormat_R32Uint);
        return snapshot;
    }
    At1VkDescriptorSet local_input{};
    NativeDepthSync::CachedGroup export_binding;
    ~SceneDepth() {
        if (local_input)memlog::del_group(local_input);
        export_binding.reset();
        if (snapshot) memlog::del_texture(snapshot);
        if (integer) memlog::del_texture(integer);
        if (texture) memlog::del_texture(texture);
    }
};

bool screen_writes_zero_depth(const Run &run,const std::uint32_t *setup) noexcept {
    // One flat source origin supplies both the raw export and the fixed
    // raster Z at every corner. Positive zero is exact through viewport
    // mapping. A merged run may address more than one primitive setup.
    return run.shapes==1 && !setup[48] && !setup[49];
}

std::uint32_t screen_depth_upper_bound(const std::uint32_t *setup) noexcept {
    // A flat Screen primitive writes its clamped integer origin. A wide
    // Z format alone does not invalidate a previously certified Z16 plane.
    return setup[49] ? setup[23] : std::min(setup[48],setup[23]);
}

class SceneBindings;
struct WorldFloorClip;

using SceneBuffer=std::shared_ptr<std::remove_pointer_t<At1VkBuffer>>;

// Published ranges are immutable. A page may acquire a new suffix while old
// recordings retain its prefix; rollover releases only the writer's owner.
// Local words and vertex indices share the same page so a material binding
// can consume many distinct meshes without rebinding either geometry stream.
class WorldGeometryPages {
    At1VkDevice device_{};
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
        device_=nullptr;
    }
    void flush() {
        if(published_==used_)return;
        at1VkUploadBuffer(device_,page_.get(),published_*sizeof(std::uint32_t),
            words_.get()+published_,(used_-published_)*sizeof(std::uint32_t));
        published_=used_;
    }
    static std::uint64_t word_limit(At1VkDevice device) {
        auto limits=AT1_VK_LIMITS_INIT;
        if(at1VkDeviceGetLimits(device,&limits)!=At1VkStatus_Success)
            throw std::runtime_error("Cannot query resident world geometry limits");
        return std::min(limits.maxBufferSize,limits.maxStorageBufferBindingSize)/sizeof(std::uint32_t);
    }
    void make_room(At1VkDevice device,std::size_t count) {
        constexpr auto preferred=1u<<18;
        if(device_!=device) {reset();device_=device;}
        if(!page_ || count>capacity_-used_) {
            flush();
            const auto maximum=word_limit(device);
            if(count>maximum)throw std::runtime_error("Resident world geometry exceeds storage binding limit");
            const auto capacity=std::max<std::uint64_t>(count,std::min<std::uint64_t>(maximum,preferred));
            auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
            desc.label=sv("world geometry page");desc.size=capacity*sizeof(std::uint32_t);
            desc.usage=At1VkBufferUsage_Storage|At1VkBufferUsage_CopyDst;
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
struct WorldIndexStream {
    SceneBuffer buffer;
    unsigned capacity{};
};
std::array<WorldIndexStream,4> world_index_streams;

// CPU line rejection owns the exact local positions admitted with the GPU
// mesh. It does not borrow a vertex array at a later sampled presentation.
struct WorldLineClip {
    bool strip{};
    std::vector<scene_source::Vector> endpoints;

    WorldLineClip()=default;
    explicit WorldLineClip(const scene_source::WorldGeometry &geometry) {
        using Topology=scene_source::WorldTopology;
        strip=geometry.topology==Topology::line_strip;
        if(!strip && geometry.topology!=Topology::lines)return;
        if(!scene_source::valid_lease(geometry))return;
        endpoints.reserve(geometry.count);
        for(unsigned i=0;i<geometry.count;++i)
            endpoints.push_back(geometry.vertex(i).local);
    }

    std::span<const scene_source::Vector> verified(unsigned raster_count) const noexcept {
        const auto count=endpoints.size();
        if(count<2 || (!strip && count%2) || raster_count%6 ||
           raster_count/6!=(strip ? count-1 : count/2))return {};
        return std::span(endpoints);
    }
};
struct WorldSkinPrefix {
    std::weak_ptr<const scene_source::WorldNormalPrefixPlan> plan;
    std::size_t group{};
    unsigned count{};
    SceneBuffer storage;
    std::uint32_t first_vec4{};
};
struct WorldMesh : WorldMeshTraits {
    std::shared_ptr<const scene_source::WorldGeometry> source;
    WorldLineClip line_clip;
    std::vector<std::uint32_t> rigid_ordinals;
    SceneBuffer storage,indices;
    std::uint32_t count{},local_words{};
    mutable std::unique_ptr<WorldFloorClip> floor_clip;
    mutable std::shared_ptr<SceneBindings> uv_bindings;
    mutable std::shared_ptr<const WorldSkinPrefix> skin;

    unsigned rigid_ordinal(unsigned index) const noexcept {
        assert(index<rigid_triangles);
        return remapped_triangles ? rigid_ordinals[index] : index;
    }

    std::shared_ptr<const WorldSkinPrefix> skin_at(At1VkDevice device,
            const scene_source::WorldGeometry &geometry) const {
        if(!geometry.normal_plan)return {};
        if(skin && skin->plan.lock()==geometry.normal_plan && skin->group==geometry.normal_group &&
            skin->count==geometry.count)return skin;
        auto prefix=std::make_shared<WorldSkinPrefix>();
        prefix->plan=geometry.normal_plan;prefix->group=geometry.normal_group;prefix->count=geometry.count;
        WorldSkinPrefixPack packed(geometry,source_count);
        if(packed.size()) {
            world_geometry_pages.make_room(device,packed.size());
            auto reservation=world_geometry_pages.reserve(packed.size());
            packed.pack(reservation.words);
            prefix->storage=std::move(reservation.storage);
            prefix->first_vec4=reservation.first_word/4u;
        }
        return skin=std::move(prefix);
    }
};
struct WorldImage {
    SceneReplacement source;
    bool exact_alpha{};
    std::shared_ptr<DecodedTexture> texture;
};
struct WorldMaterialPlan {
    pc_material::Material material;
    std::optional<pc_material::Proof> proof;
    mutable std::array<std::array<At1VkRenderPipeline,4>,world_path_count> pipelines{};
    mutable std::array<At1VkRenderPipeline,4> paired_repeat{};
};
struct WorldMaterial {
    std::array<std::uint32_t,kHwSetup> setup{};
    Look look;
    pc_material::AuthoredRaster authored;
    std::optional<std::array<unsigned,4>> atlas_taps;
    pc_material::AlphaRange atlas_alpha;
    std::optional<qmap_alpha_support::Chart> qmap_chart;
    std::shared_ptr<const scene_source::WorldGeometry> qmap_geometry;
    std::unique_ptr<const qmap_alpha_support::LocalCoverage> qmap_support;
    SceneBuffer buffer;
    std::uint32_t setup_words{};
    // Source-pixel constants are only bound for this exact decoded lease.
    SceneBuffer uniform_texel_buffer;
    std::uint32_t uniform_texel_words{};
    std::shared_ptr<DecodedTexture> texture;
    native_image::TextureLease native_image;
    std::shared_ptr<const WorldImage> replacement;
    // Keep the source and sampled pass layouts resident when a fade crosses
    // a threshold. A changed proof within the same layout keeps its PSOs.
    struct Plans {
        std::array<WorldMaterialPlan,2> variants;
        unsigned current{};
    };
    Plans visual_plans;
    std::unique_ptr<Plans> physical_plans;
    Plans &plans(bool physical) {
        if (!physical)return visual_plans;
        if (!physical_plans) {
            physical_plans=std::make_unique<Plans>();
            if (!authored.pose_dependent())
                physical_plans->variants[0].material=pc_material::compile(authored);
        }
        return *physical_plans;
    }
};
// Immutable descriptors share an append-only storage page. An indirect
// candidate selects its own descriptor; equivalent raster state does not
// require a new bucket just because source sampling/coverage data differ.
// Instances retain the page independently of this bounded weak index.
using WorldMaterialWords=std::array<std::uint32_t,kHwSetup>;
struct WorldMaterialSlot {
    std::weak_ptr<std::remove_pointer_t<At1VkBuffer>> buffer;
    std::uint32_t words{};
};
std::map<WorldMaterialWords,WorldMaterialSlot> world_material_buffers;
NativeParameterArena<kHwSetup,At1VkBufferUsage_Storage,At1VkMemory_Upload,1024> world_materials{"world material descriptors"};
WorldMaterialWords world_material_cursor{};
At1VkDevice world_material_device{};
struct WorldUniform {
    std::array<float,4> rect{};
    scene_source::Matrix model{},billboard{};
    std::array<float,4> xy_kind{},tint{},uv_transform{};
    std::array<float,3> parameters{};
    std::uint32_t source_count{};
    // Active planes, source corners, auxiliary vec4 offset (clipped polygon
    // or skin prefix), and the immutable geometry's local word offset.
    // Unmodeled billboards can use the third word for constant RGBA.
    std::array<std::uint32_t,4> floor_info{};
    bool operator==(const WorldUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldUniform)==kWorldUniformBytes);
NativeParameterArena<sizeof(WorldUniform)/sizeof(std::uint32_t),At1VkBufferUsage_Uniform|At1VkBufferUsage_Storage>
    world_parameters{"world pose parameters"};
struct WorldCameraUniform {
    scene_source::Matrix view{},projection{};
    bool operator==(const WorldCameraUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldCameraUniform)==128);
struct WorldDrawParameters : WorldUniform {
    WorldCameraUniform particle_camera;
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> floor_planes{};
    bool operator==(const WorldDrawParameters &other) const {
        return WorldUniform::operator==(other) && particle_camera==other.particle_camera &&
            !std::memcmp(floor_planes.data(),other.floor_planes.data(),floor_info[0]*sizeof(floor_planes[0]));
    }
};
NativeParameterArena<sizeof(WorldCameraUniform)/sizeof(std::uint32_t),At1VkBufferUsage_Uniform|At1VkBufferUsage_Storage>
    world_cameras{"world camera parameters"};
struct WorldCameraLease {
    WorldCameraUniform state;
    NativeBufferSlice slice;
    std::shared_ptr<std::remove_pointer_t<At1VkDescriptorSet>> group;
};
std::array<WorldCameraLease,8> world_camera_leases;
unsigned next_world_camera{},last_world_camera{};
struct WorldModelUniform {
    std::array<std::uint32_t,4> info{};
    scene_source::Matrix camera{},normal{};
    scene_source::Vector eye{},fog{},clip{},color{};
    std::array<scene_source::Vector,4> coefficients{};
    scene_source::Basis lights{};
    std::array<scene_source::Vector,4> light_color{};
    std::array<scene_source::Matrix,4> blend{};
    bool reads_uv_buffer() const { return (info[3]&0x80000000u)!=0; }
    bool operator==(const WorldModelUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldModelUniform)==640);
// Several World instances can sample one camera at the same game time. Only
// its numeric chart feeds P*V; identity, generation and time stay in receipts.
struct SampledModelCamera {
    scene_source::Matrix view{},projection{},product{};
    bool valid{};
    const scene_source::Matrix &get(const scene_source::Camera &camera) {
        if(!valid || std::memcmp(&camera.view,&view,sizeof(view)) ||
           std::memcmp(&camera.projection,&projection,sizeof(projection))) {
            view=camera.view;projection=camera.projection;
            product=scene_camera::multiply(projection,view);
            valid=true;
        }
        return product;
    }
};

NativeParameterArena<sizeof(WorldModelUniform)/sizeof(std::uint32_t),At1VkBufferUsage_Uniform>
    world_models{"world model parameters"};
constexpr unsigned floor_polygon_capacity=scene_source::floor_corner_capacity+scene_source::floor_clip_capacity;
struct FloorCorner {
    scene_source::Vector position,stq;
};
using FloorPolygon=std::array<FloorCorner,floor_polygon_capacity>;
static_assert(sizeof(FloorCorner)==32);
constexpr auto floor_polygon_words=sizeof(FloorPolygon)/sizeof(std::uint32_t);
using FloorPolygonWords=std::array<std::uint32_t,floor_polygon_words>;
NativeParameterArena<floor_polygon_words,At1VkBufferUsage_Storage> world_floor_polygons{"world clipped floor corners"};
SceneBuffer world_floor_indices;
SceneBuffer world_identity_roster,world_single_pose_roster;
// Only the operation words are immutable CPU data. UV values can be
// produced by compute and must not be overwritten by a deferred upload.
NativeParameterArena<4,At1VkBufferUsage_Uniform> world_uv_operations;
NativeParameterArena<4,At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc> world_uv_constants;
void flush_world_parameters() {
    world_materials.flush();
    world_parameters.flush();world_models.flush();world_cameras.flush();world_floor_polygons.flush();
    world_uv_operations.flush();world_uv_constants.flush();world_geometry_pages.flush();
}
std::array<NativeParameterArena<4,At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc,At1VkMemory_Device>,2> world_uv_values;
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
// Only source-visible resident UV leases need deferred destruction.
// A transient sampled encoder value stays entirely on graphics.
GraphicsReleaseQueue world_uv_releases;
struct WorldUvNumber {
    unsigned arena{};
    WorldParameters value;
};
struct WorldUvResident final : scene_source::WorldUvLease {
    At1VkDevice device{};
    unsigned arena{};
    WorldParameters value;
    std::shared_ptr<const WorldUvNumber> number;
    std::shared_ptr<const scene_source::WorldUvExpression> sampled_source;
};
std::map<std::array<std::uint32_t,2>,std::weak_ptr<const WorldUvNumber>> world_uv_literals;
std::array<std::uint32_t,2> world_uv_literal_cursor{};
WorldParameters field_model_parameters;
struct WorldPreparedNative;
struct WorldPanoramaSample {
    scene_source::Matrix view,projection;
    std::optional<WorldUniform> panel;
};
struct WorldDrawPreparation {
    WorldDrawParameters state;
    WorldParameters uniform;
    std::optional<scene_source::Matrix> uploaded_chart;
    std::unique_ptr<WorldPanoramaSample> panorama;
    float uploaded_edge{};
    std::optional<pc_material::Proof> source_pc_proof;
    std::shared_ptr<WorldPreparedNative> prepared_native;
    std::optional<bool> held_local;
    bool pending_source_pose{true};
    void republish();
};
struct WorldDrawPreparations {
    WorldDrawPreparation visual;
    std::unique_ptr<WorldDrawPreparation> physical;
    // An authored copy may replace its texture, chart or scissor.
    WorldDrawPreparations()=default;
    WorldDrawPreparations(const WorldDrawPreparations &) {}
    WorldDrawPreparations &operator=(const WorldDrawPreparations &) {
        visual={};physical.reset();return *this;
    }
};
struct WorldInstance {
    SceneWorldDraw source;
#ifdef _WIN32
    std::uint64_t player_qa_source{};
#endif
    std::shared_ptr<const WorldMesh> mesh;
    std::shared_ptr<const WorldSkinPrefix> skin_prefix;
    std::shared_ptr<WorldMaterial> material;
    // The paint owns exact sampled color; the cached material owns only its chart.
    SceneColorRead sampled_surface;
    std::shared_ptr<DecodedTexture> texture;
    const std::shared_ptr<DecodedTexture> &sampled_texture() const {
        return texture ? texture : material->texture;
    }
    std::array<std::uint32_t,4> scissor{};
    WorldModelUniform program_state;
    WorldParameters program_uniform;
    mutable WorldDrawPreparations preparations;
    WorldDrawPreparation &preparation(bool physical) const {
        if (!physical)return preparations.visual;
        if (!preparations.physical)preparations.physical=std::make_unique<WorldDrawPreparation>();
        return *preparations.physical;
    }
};
void reset_world_preparation(WorldInstance &);

struct HeldFieldWave {
    using Box=scene_snapshot_batch::Rect;
    struct Binding {
        std::size_t offset{}, size{};
        unsigned index{};
    };
    struct Batch { std::size_t action, first, count; Box bounds; Binding binding; };
    std::vector<Batch> batches;
    std::vector<std::array<std::uint32_t,8>> shapes;
    std::uint64_t pixels{};
    Binding binding;
};

// Source text owners can resubmit the very same immutable outline while a
// dialogue remains visible. The projected ink also depends on placement,
// clipping, alpha policy and drawable size, including edits at scene_prepare.
struct OutlineCapture {
    std::weak_ptr<const at1::native_ui::InkGeometry> geometry;
    std::uint32_t tint{},width{},height{};
    ScenePartyParam params{};
    std::shared_ptr<std::atomic_bool> submitted;
    bool matches(const OutlineCapture &other) const {
        return submitted && submitted->load(std::memory_order_acquire) &&
            !geometry.owner_before(other.geometry) && !other.geometry.owner_before(geometry) &&
            geometry.lock()==other.geometry.lock() && tint==other.tint &&
            width==other.width && height==other.height && params==other.params;
    }
};

struct HeldCanvasInk {
    std::unique_ptr<OutlineCapture> outline;
    At1VkTexture texture{};
    bool preserve_alpha{};
    At1VkDescriptorSet capture{};
    std::uint32_t width{},height{};
    std::uint64_t content_key{};
    std::uint64_t bytes() const noexcept { return std::uint64_t(width)*height*4; }
    ~HeldCanvasInk() {
        if (capture) memlog::del_group(capture);
        if (texture) memlog::del_texture(texture);
    }
};

struct OwnedScene final : ::at1::vulkan_scene::VisualScene {
    struct Draw {
        Run run;
        std::uint32_t setup_index{};
        std::shared_ptr<DecodedTexture> texture;
        bool self_source{}, destination{}, blends_previous_sprite{};
    };
    struct Copy {
        scene_snapshot_batch::Rect source;
        bool operator==(const Copy &) const = default;
    };
    struct Authored {
        std::shared_ptr<const ::at1::effect_author::Group> group;
        std::shared_ptr<const ::at1::vulkan_scene::EffectRenderer::Recording> resident;
    };
    using Buffer=std::shared_ptr<std::remove_pointer_t<At1VkBuffer>>;
    // UI raster is held at its source pose. Persistent world
    // meshes and authored effect states never enter this vertex allocation.
    struct Geometry {
        Buffer vertices,setups,view,metadata;
        // These immutable upload operands have their own identity, independent
        // of the World/Canvas action roster and the indices of its consumers.
        std::array<float,4> view_words{};
        std::shared_ptr<const std::vector<std::uint32_t>> metadata_words;
        std::uint64_t raster_content{};
        std::vector<std::size_t> sampled_source_copies,canvas_actions;
        std::vector<std::uint32_t> topology;
        std::vector<Vtx> source_vertices;
        std::vector<std::array<std::uint32_t,kHwSetup>> source_setups;
        std::size_t zero_depth_sprite_end{};
        scene_snapshot_batch::Rect screen_writes{};
        std::optional<std::array<std::uint8_t,3>> opening_rgb;
        std::size_t black_clear_prefix{};
        struct SpriteSpan { std::size_t first,end;scene_snapshot_batch::Rect area; };
        std::vector<SpriteSpan> local_sprite_spans;
        bool bounded_writers{true},pixel_local_screen{},raster_only{};
        std::vector<scene_snapshot_batch::Rect> bounds;
        std::vector<HeldFieldWave> fields;
        std::size_t field_prefix{},prefix_waves{},prefix_draws{};
        scene_snapshot_batch::Rect prefix_patch{};
        // Share identity only after comparing the frozen operands of a complete
        // Screen prefix. The token owns no mesh, descriptor or image.
        std::shared_ptr<const char> prefix_identity;
        std::size_t prefix_words{},prefix_vertices{},prefix_setups{};
        bool same_field_prefix(const Geometry &other) const {
            if (!prefix_words || prefix_words!=other.prefix_words || prefix_draws!=other.prefix_draws ||
                prefix_vertices!=other.prefix_vertices || prefix_setups!=other.prefix_setups ||
                field_prefix!=other.field_prefix || prefix_waves!=other.prefix_waves ||
                prefix_patch!=other.prefix_patch) return false;
            if (!std::equal(topology.begin(),topology.begin()+prefix_words,other.topology.begin()) ||
                !std::equal(bounds.begin(),bounds.begin()+prefix_draws,other.bounds.begin()) ||
                !std::equal(source_setups.begin(),source_setups.begin()+prefix_setups,other.source_setups.begin()) ||
                std::memcmp(source_vertices.data(),other.source_vertices.data(),prefix_vertices*sizeof(Vtx)))
                return false;
            for (std::size_t i=0;i<prefix_waves;++i) {
                const auto &a=fields[i], &b=other.fields[i];
                if (a.shapes!=b.shapes || !std::ranges::equal(a.batches,b.batches,[](const auto &x,const auto &y) {
                    return x.action==y.action && x.first==y.first && x.count==y.count && x.bounds==y.bounds;
                })) return false;
            }
            return true;
        }
        // A bounded CPU description lets the replay recognize returning terrain
        // after its GPU geometry has retired. Every variable-length range has
        // its length in the stream. Compare the complete bytes on a cold hit.
        using PrefixBytes=std::vector<std::byte>;
        mutable std::shared_ptr<const PrefixBytes> saved_prefix;
        std::shared_ptr<const PrefixBytes> describe_prefix() const {
            if (saved_prefix || !prefix_words) return saved_prefix;
            constexpr std::size_t limit=256*1024;
            auto bytes=std::make_shared<PrefixBytes>();
            const auto append=[&](const auto &range) {
                const auto data=std::as_bytes(std::span(range));
                const std::uint64_t size=data.size();
                if (sizeof(size)>limit-bytes->size() || size>limit-bytes->size()-sizeof(size)) return false;
                const auto length=std::as_bytes(std::span(&size,1));
                bytes->insert(bytes->end(),length.begin(),length.end());
                bytes->insert(bytes->end(),data.begin(),data.end());
                return true;
            };
            if (!append(std::array{field_prefix,prefix_waves}) || !append(std::array{prefix_patch}) ||
                !append(std::span(topology).first(prefix_words)) || !append(std::span(bounds).first(prefix_draws)) ||
                !append(std::span(source_setups).first(prefix_setups)) ||
                !append(std::span(source_vertices).first(prefix_vertices))) return {};
            for (const auto &wave:std::span(fields).first(prefix_waves)) {
                if (!append(wave.shapes) || !append(std::array{wave.batches.size()})) return {};
                for (const auto &batch:wave.batches)
                    if (!append(std::array{batch.action,batch.first,batch.count}) ||
                        !append(std::array{batch.bounds})) return {};
            }
            saved_prefix=bytes;
            return bytes;
        }
    };
    mutable std::shared_ptr<const Geometry> geometry;
    mutable bool geometry_current{};
    mutable std::size_t world_actions{}; // actual roster, not the frozen Screen plan
    mutable std::vector<std::uint32_t> topology;
    mutable std::uint64_t static_content_key{};
    // Geometry/material resources are prepared at publication. Visual time
    // only changes the parameters supplied by the owning object channels.
    void prepare_source() const;
    struct CanvasEvent {
        std::int64_t activation_ns{};
        std::shared_ptr<const HeldCanvasInk> ink; // empty is an authored visibility event
        scene_snapshot_batch::Rect bounds;
    };
    using CanvasEvents=std::vector<CanvasEvent>;
    static std::shared_ptr<const CanvasEvents> canvas_event(
        const std::shared_ptr<const CanvasEvents> &,std::shared_ptr<const HeldCanvasInk>,
        scene_snapshot_batch::Rect,std::int64_t);
    struct Canvas {
        std::shared_ptr<const HeldCanvasInk> ink;
        scene_snapshot_batch::Rect bounds;
        at1::native_ui::VisualOwner owner{};
        std::shared_ptr<const CanvasEvents> events;
        bool authored=true;
        struct Sample {
            std::shared_ptr<const HeldCanvasInk> ink;
            scene_snapshot_batch::Rect bounds{};
            explicit operator bool() const noexcept { return bool(ink); }
        };
        Sample sample(std::int64_t time_ns,bool authored_only=false) const noexcept {
            // Ordered source reads and discrete scanout can record the tape
            // before the independent visual clock publishes its event roster.
            // There is no event history to query yet; use the captured ink.
            if(authored_only)return authored ? Sample{ink,bounds} : Sample{};
            if(!events)return {ink,bounds};
            const auto next=std::upper_bound(events->begin(),events->end(),time_ns,
                [](auto time,const auto &event){return time<event.activation_ns;});
            if(next==events->begin())return {};
            const auto &event=*std::prev(next);
            return {event.ink,event.bounds};
        }
    };
    struct WorldResourceEvent {
        std::shared_ptr<const WorldInstance> value;
        std::int64_t activation_ns{};
        std::shared_ptr<const WorldResourceEvent> previous;
    };
    using WorldLifetime=visual_state::WorldLifetime;
    struct World {
        std::shared_ptr<const WorldInstance> object;
        std::shared_ptr<const WorldResourceEvent> resources;
        // Membership is an independently published owner channel. Every
        // composition holding this instance observes its exact death event.
        std::shared_ptr<WorldLifetime> lifetime;
        struct Membership {
            std::shared_ptr<WorldLifetime> life;
            std::shared_ptr<const WorldResourceEvent> resources;
            std::shared_ptr<const WorldInstance> object;
        };
        std::shared_ptr<const std::vector<Membership>> prior_memberships;
        bool authored=true;
        World(std::shared_ptr<const WorldInstance> value) :object(std::move(value)) {}
        const WorldInstance *operator->() const {return object.get();}
        const WorldInstance &operator*() const {return *object;}
        const Membership *prior_at(std::int64_t time) const {
            if(prior_memberships)for(const auto &entry:*prior_memberships)
                if(visual_state::world_visible(entry.life,time))return &entry;
            return nullptr;
        }
        bool visible(std::int64_t time_ns,bool authored_only=false) const {
            if(authored_only)return authored;
            return !lifetime || visual_state::world_visible(lifetime,time_ns) || prior_at(time_ns);
        }
        void initialize_lifetime(bool fixed=false) {
            if(lifetime && (fixed || !lifetime->fixed_source))return;
            const auto &source=object->source.object;
            const auto birth=source.birth_time;
            const auto time=source.placement_visual ? source.placement_visual->time :
                source.visual ? source.visual->time : source.source.camera.time;
            lifetime=std::make_shared<WorldLifetime>(birth.epoch ? birth.epoch : time.epoch,
                birth.time_ns>=0 ? birth.time_ns : 0,lifetime ? lifetime->retirement() : INT64_MAX,
                fixed,lifetime && lifetime->explicit_retirement);
        }
        const WorldInstance &resource_at(std::int64_t time_ns,bool authored_only=false) const {
            if(authored_only)return *object;
            auto event=resources.get();
            const auto *value=object.get();
            if(lifetime && !visual_state::world_visible(lifetime,time_ns))
                if(const auto *prior=prior_at(time_ns)) {
                    event=prior->resources.get();value=prior->object.get();
                }
            while(event && time_ns<event->activation_ns && event->previous)event=event->previous.get();
            return event ? *event->value : *value;
        }
    };
    using Action=std::variant<Draw,Copy,Authored,Canvas,World>;
    At1VkDevice device{}; // render owner's device; reset retires this tape first
    std::uint64_t continuity{}, layout_generation{}, picture{};
    std::int64_t source_time_ns{};
    std::vector<visual_state::CameraBinding> camera_sources;
    std::uint64_t roster_revision{};
    bool events_published{},fixed_lifetimes{};
    bool authored_only() const noexcept {return fixed_lifetimes && !events_published;}
    // A fixed source can later enter the live roster. Preserve the fixed
    // recording's action order and membership while the source is promoted.
    std::shared_ptr<const OwnedScene> fixed_publication;
    void publish_events(std::int64_t);
    bool trace{};
    std::uint32_t width{},height{},logical_w{},logical_h{},scale{};
    float projection{};
    struct Chart {
        ResourcePrefixStamp owner;
        std::uint32_t width,height,logical_w,logical_h,scale;
        float projection;
        bool operator==(const Chart &) const = default;
    };
    Chart chart() const noexcept {
        return {{continuity,layout_generation},width,height,logical_w,logical_h,scale,projection};
    }
    std::array<std::uint8_t,4> clear{};
    struct Seed {
        At1VkTexture color{},depth{},exact{};
        std::uint64_t content_key{},revision{};
        bool exact_float_view{},z16_range{},z24_range{};
        DepthAuthority authority=DepthAuthority::paired;
        std::optional<SeedDepthValue> known_depth;
        ~Seed() {
            for (auto t:{color,depth,exact}) if(t) at1VkTextureRelease(t);
        }
        struct PlanePlan {
            std::optional<SeedDepthValue> known;
            bool derive{};
            bool exact() const { return !known && !derive; }
            bool depth() const { return !known || !known->float_known; }
            unsigned pixel_bytes() const { return 4*(1u+exact()+depth()); }
        };
        unsigned pixel_bytes() const { return 4*(bool(color)+bool(exact)+bool(depth)); }
        // A feedback consumer owns a fresh or uniquely reusable slot. Allocate
        // all required planes before replacing the previous resource backing.
        bool prepare(At1VkDevice device,At1VkExtent3D extent,PlanePlan plan) {
            using Texture=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
            auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
            desc.size=extent;
            desc.usage=At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst;
            const auto allocate=[&](bool missing,At1VkTextureFormat format) {
                desc.format=format;
                return Texture{missing ? at1VkDeviceCreateTexture(device,&desc) : nullptr,at1VkTextureRelease};
            };
            const bool copy_exact=plan.exact(),copy_depth=plan.depth();
            Texture next_color(nullptr,at1VkTextureRelease),next_exact(nullptr,at1VkTextureRelease),next_depth(nullptr,at1VkTextureRelease);
            next_color=allocate(!color,At1VkTextureFormat_RGBA8Unorm);
            next_exact=allocate(copy_exact && !exact,At1VkTextureFormat_R32Uint);
            next_depth=allocate(copy_depth && !depth,At1VkTextureFormat_Depth32Float);
            if(!(color || next_color) || (copy_exact && !(exact || next_exact)) ||
               (copy_depth && !(depth || next_depth)))
                return false;
            if(next_color) color=next_color.release();
            if(next_exact) exact=next_exact.release();
            if(next_depth) depth=next_depth.release();
            if(!copy_exact && exact) at1VkTextureRelease(std::exchange(exact,nullptr));
            if(!copy_depth && depth) at1VkTextureRelease(std::exchange(depth,nullptr));
            known_depth=plan.known;
            // Rewriting a pooled allocation starts a new content version
            // before any transfer is recorded, even if the encoder is dropped.
            ++revision;
            return true;
        }
    };
    std::shared_ptr<Seed> seed;
    // The seed or clear reconstructs the original Z for independent visual
    // output. Source Z can already be stored when that prefix is captured
    // from a physical bank or written by a complete paired clear.
    bool source_depth_initialized{};
    bool authored_depth_actions{};
    bool uses_shared_source_depth() const noexcept {
        return !source_depth_initialized || authored_depth_actions;
    }
    struct FieldPrefix {
        // An observation must not keep an obsolete atlas, feedback seed or
        // geometry alive. Compare both address and ownership to exclude
        // aliased subobjects and allocator address reuse.
        struct Operand {
            std::weak_ptr<const void> owner;
            const void *address{};
            Operand()=default;
            template<class T> Operand(const std::shared_ptr<T> &value):owner(value),address(value.get()) {}
            bool matches(const auto &value) const {
                return value.get()==address && !owner.owner_before(value) && !value.owner_before(owner);
            }
        };
        const ::at1::vulkan_scene::VisualTarget *recorder{};
        Operand prefix,initial;
        std::shared_ptr<const Geometry::PrefixBytes> description;
        std::array<std::uint8_t,4> clear;
        std::vector<Operand> textures;
        // Output receipts borrow this exact capture weakly, so a cache
        // eviction still releases its storage budget immediately.
        std::shared_ptr<Seed> planes;
        std::uint64_t pixels{},seed_revision{};
        bool speculative{};
        bool matches(const OwnedScene &scene) {
            if(clear!=scene.clear || !initial.matches(scene.seed) ||
                (scene.seed && seed_revision!=scene.seed->revision))return false;
            const bool same_owner=prefix.matches(scene.geometry->prefix_identity);
            if(!same_owner) {
                if(!prefix.owner.expired() || !description) return false;
                const auto returning=scene.geometry->describe_prefix();
                if(!returning || *returning!=*description) return false;
            }
            std::size_t texture=0;
            for(const auto &action:std::span(scene.actions).first(scene.geometry->field_prefix))
                if(const auto *draw=std::get_if<Draw>(&action); draw && !textures[texture++].matches(draw->texture))return false;
            if(!same_owner)prefix=scene.geometry->prefix_identity;
            return true;
        }
    };
    void recording_submitted(const ::at1::vulkan_scene::VisualTarget &) const override;
    std::vector<Action> actions;
    using RasterSetup=std::array<std::uint32_t,kHwSetup>;
    std::vector<RasterSetup> held_setups;
    std::vector<Vtx> held_vertices;
    const auto &raster_vertices() const { return geometry_current ? geometry->source_vertices : held_vertices; }
    const auto &raster_setups() const { return geometry_current ? geometry->source_setups : held_setups; }
    const RasterSetup &setup_for(const Draw &draw) const { return raster_setups()[draw.setup_index]; }
    void capture_fixed(const OwnedScene &source);
    void actions_changed() {
        paint_owner.lifetime.reset();paint_owner.submitted_output.reset();
        geometry_current=false;
        fixed_publication.reset();
        fixed_lifetimes=false;
    }
    static bool same_setup(const RasterSetup &stored,const std::uint32_t *words,unsigned source_mode) {
        return stored[51]==source_mode && std::equal(stored.begin(),stored.begin()+51,words) &&
            std::equal(stored.begin()+52,stored.end(),words+52);
    }
    // The previous sprite wrote its exact source RGB at every covered sample.
    // Reapplying the same sample with (Cs-Cd)*As/128+Cd leaves every byte
    // unchanged, including when As is greater than one. No Z or alpha is writable.
    bool repeats_opaque_sprite(const Draw &draw,const std::uint32_t *setup,std::span<const Vtx> vertices) const {
        const auto *last=actions.empty() ? nullptr : std::get_if<Draw>(&actions.back());
        if (!last || !last->run.look.ct24_sprite || !last->run.look.direct_color ||
            last->texture!=draw.texture || last->run.vertices!=vertices.size() ||
            !std::ranges::equal(last->run.scissor,draw.run.scissor)) return false;
        const auto &prior=setup_for(*last);
        if (!same_setup(prior,setup,2)) return false;
        const auto painted=std::span(held_vertices).subspan(last->run.first_vertex,vertices.size());
        return std::ranges::equal(painted,vertices,[](Vtx before,Vtx after) {
            before.a=after.a;
            before.si &= 0xc0000000u;after.si &= 0xc0000000u;
            return !std::memcmp(&before,&after,sizeof(Vtx));
        });
    }
    // Flat CT24 source-over touches RGB at the covered sample and writes both
    // depth planes even when the source is transparent.
    static bool ct24_depth_draw(const Draw &draw,const std::uint32_t *s,std::span<const Vtx> vertices) {
        const auto &look=draw.run.look;
        if (!look.zwrite || look.ztest || look.sloped_depth || !look.native_compose || look.scene_rgba8 ||
            !draw.destination || draw.self_source || !draw.texture || draw.run.shapes!=1 || vertices.size()!=6 ||
            !g_native_color_state || look.mask!=7 || s[3]!=PSMCT24 || s[4] || s[40] || s[49] || s[51] || s[52]) return false;
        constexpr unsigned fixed_uv_over=2u|8u|16u|512u|2048u|8192u;
        constexpr unsigned charts=4u|32u|64u|1024u|8192u|16384u;
        return (s[0]&~(16384u|32768u))==fixed_uv_over && (s[7]&0xf0ffffffu)==0x44100u && !(s[41]&~charts);
    }
    bool blends_previous_sprite(const Draw &over,const std::uint32_t *setup,std::span<const Vtx> vertices) const {
        const auto *under=actions.empty() ? nullptr : std::get_if<Draw>(&actions.back());
        if (!under || !under->run.look.ct24_sprite || !under->run.look.direct_color ||
            under->self_source || !under->texture || under->run.shapes!=1 || under->run.vertices!=6 ||
            vertices.size()!=6 || (setup[0]&16384u) || !same_setup(setup_for(*under),setup,2) ||
            !std::ranges::equal(under->run.scissor,over.run.scissor))return false;
        const auto first=std::span(held_vertices).subspan(under->run.first_vertex,6);
        return std::ranges::equal(first,vertices,[](Vtx a,Vtx b) {
            a.a=b.a;a.si&=0xc0000000u;b.si&=0xc0000000u;
            return !std::memcmp(&a,&b,sizeof(Vtx));
        });
    }
    void hold_draw(Draw draw,const std::uint32_t *setup,std::span<const Vtx> vertices) {
        unsigned source_mode=0;
        auto &look=draw.run.look;
        if (look.ct24_sprite && (setup[0]&2u) && !setup[51] && draw.texture && !draw.self_source &&
            draw.run.shapes==1 && !vertices.empty()) {
            if (repeats_opaque_sprite(draw,setup,vertices)) return;
            const auto vertex=vertices.front().a;
            if (vertex>=0 && vertex<=255 && std::trunc(vertex)==vertex &&
                std::ranges::all_of(vertices,[&](const Vtx &v){return v.a==vertex;})) {
                const auto opacity=pc_material::shaded_alpha(pc_material::decode(setup),draw.texture->alpha,
                    pc_material::AlphaRange::constant(static_cast<unsigned>(vertex)),128);
                if (opacity==pc_material::AlphaRange::constant(0)) return;
                if (opacity==pc_material::AlphaRange::constant(128)) source_mode=2;
                else if (!(setup[0]&16384u) && vertex==128.f && draw.texture->binary_level_zero)
                    source_mode=5; // a point sample either preserves the destination or replaces RGB
                if (source_mode) {
                    draw.destination=false;
                    look.direct_color=true;
                    look.blend=false;look.src=kOne;look.dst=kZero;look.op=0;
                }
            }
        }
        if (look.ct24_sprite && !source_mode && draw.destination && !draw.self_source &&
            draw.texture && draw.run.shapes==1 && !setup[51])
            draw.blends_previous_sprite=blends_previous_sprite(draw,setup,vertices);
        if (ct24_depth_draw(draw,setup,vertices)) {
            look.ct24_depth_sprite=true;
            if (draw.texture->alpha==pc_material::AlphaRange::constant(128) &&
                std::ranges::all_of(vertices,[](const Vtx &v){return v.a==128.f;})) {
                source_mode=2;
                draw.destination=false;
                look.direct_color=true;
                look.blend=false;look.src=kOne;look.dst=kZero;look.op=0;
            }
        }
        const unsigned effective_mode=source_mode ? source_mode : setup[51];
        if (held_setups.empty() || !same_setup(held_setups.back(),setup,effective_mode)) {
            auto &row=held_setups.emplace_back();
            std::copy_n(setup,kHwSetup,row.begin());
            row[51]=effective_mode;
        }
        draw.setup_index=static_cast<std::uint32_t>(held_setups.size()-1);
        draw.run.first_vertex=static_cast<std::uint32_t>(held_vertices.size());
        const auto first=held_vertices.insert(held_vertices.end(),vertices.begin(),vertices.end());
        for (auto v=first;v!=held_vertices.end();++v)
            v->si=(v->si&0xc0000000u)|draw.setup_index;
        authored_depth_actions |= look.ztest || look.zwrite || look.two_pass ||
            look.sloped_depth || look.live_exact_depth || look.ct24_depth_sprite;
        actions.emplace_back(std::move(draw));actions_changed();
    }

    bool has_source_copy{};
    bool has_parts() const noexcept {return !actions.empty();}
    // Exact inputs actually painted, not a hash of the old source or a
    // resample of it. Live coefficient channels can write at the same time.
    struct LocalInputs {
        scene_source::Matrix model;
        scene_source::Vector anchor,uv;
        scene_source::Basis billboard;
        scene_source::WorldParticleState particle;
        std::array<scene_source::Vector,scene_source::floor_clip_capacity> planes;
        std::uint64_t resource,lifetime,instance;
        std::uint32_t tint,floor_count;
        float fog;
        std::uint32_t programmed;
        explicit LocalInputs(const scene_source::WorldDraw &o):model(o.model),anchor(o.source.anchor),
            uv(o.uv_transform),billboard(o.source.billboard),particle(o.particle),planes(o.floor_planes),
            resource(o.resource),lifetime(o.lifetime),instance(o.instance),tint(o.tint),
            floor_count(o.floor_plane_count),fog(o.fog),programmed(bool(o.program)) {}
    };
    struct CameraInputs {
        scene_source::Matrix view,projection;
        scene_source::Vector eye,bias_zoom;
        scene_source::Basis axes;
        std::uint64_t identity,generation,available;
        explicit CameraInputs(const scene_source::Camera &c):view(c.view),projection(c.projection),
            eye(c.eye),bias_zoom(c.bias_zoom),axes(c.axes),identity(c.identity),generation(c.generation),available(bool(c.sample)) {}
    };
    static_assert(sizeof(LocalInputs)==64+32+48+96+scene_source::floor_clip_capacity*16+24+16);
    static_assert(sizeof(CameraInputs)==128+32+48+24);
    // Retain the numerical inputs observed at this output. An unchanged
    // local/program already lives in the immutable node. Adjacent meshes
    // often share a sampled camera and a single set of HiP coefficients.
    struct WorldSamples {
        static constexpr std::size_t source=std::numeric_limits<std::size_t>::max();
        struct Entry {
            const WorldInstance *node{};
            std::size_t camera{},local{source},program{source};
        };
        std::vector<Entry> entries;
        std::vector<CameraInputs> cameras;
        std::vector<LocalInputs> locals;
        std::vector<WorldModelUniform> programs;
        void clear() {
            entries.clear();cameras.clear();locals.clear();programs.clear();
        }
        void append(const WorldInstance &,const scene_source::WorldDraw &,const scene_source::Camera &,
                    const WorldModelUniform &,bool source_program);
        bool matches(const Entry &,const scene_source::WorldDraw &,const scene_source::Camera &) const;
    };
    struct RoomPaint {
        std::weak_ptr<const Seed> background;
        scene_snapshot_batch::Rect suffix;
        std::uint64_t depth_revision{};
    };
    struct RecordingBindings {
        using Group=std::shared_ptr<std::remove_pointer_t<At1VkDescriptorSet>>;
        std::weak_ptr<const Geometry> geometry;
        std::shared_ptr<SceneBindings> materials;
        std::vector<Group> field_ranges;
        Group field_inputs;
        At1VkTexture color{},depth{},field_raster{};
        void use(const std::shared_ptr<const Geometry> &next);
    };
    struct TargetPaint final : ::at1::vulkan_scene::VisualTarget::Recording {
        RecordingBindings bindings;
        std::weak_ptr<const void> lifetime;
        std::int64_t time{};
        ::at1::vulkan_scene::VisualReuse sample;
        std::vector<Canvas::Sample> canvases;
        WorldSamples worlds;
        std::shared_ptr<const Seed> seed;
        std::shared_ptr<std::atomic_bool> model_capture;
        std::optional<std::array<std::uint32_t,4>> bounds;
        scene_snapshot_batch::Rect damage;
        std::uint64_t depth_revision{},screen_depth_revision{};
        RoomPaint room;
        bool reusable{},submitted{};
    };
    // A copied or recycled composition owns new source geometry. Even an
    // identical scene address cannot claim a previous composition's paint.
    struct PaintOwner {
        mutable std::shared_ptr<const void> lifetime;
        mutable std::weak_ptr<const ::at1::vulkan_scene::VisualTarget> submitted_output;
        PaintOwner()=default;
        PaintOwner(const PaintOwner &) noexcept {}
        PaintOwner &operator=(const PaintOwner &) noexcept { lifetime.reset(); submitted_output.reset(); return *this; }
    } paint_owner;
    TargetPaint *paint_for(const ::at1::vulkan_scene::VisualTarget &target) const noexcept {
        auto *paint=dynamic_cast<TargetPaint *>(target.recording.get());
        return paint && paint_owner.lifetime && paint->lifetime.lock()==paint_owner.lifetime ? paint : nullptr;
    }
    struct SourcePaint {
        RecordingBindings bindings;
        std::weak_ptr<const OwnedScene> scene;
        ::at1::vulkan_scene::VisualTarget::Lease recording;
        std::uint64_t content{};
        bool raster_current{};
    };
    std::optional<std::array<std::uint32_t,4>> black_content_bounds(
            const ::at1::vulkan_scene::VisualTarget &target) const noexcept override {
        if (const auto *paint=paint_for(target)) return paint->bounds;
        return {};
    }
    struct WorldPose {
        SampledModelCamera model_camera;
        SceneWorldDraw sampled;
        scene_source::Camera camera;
        const scene_source::Camera *view{};
    };
    static const SceneWorldDraw &sample_world(WorldPose &,const World &,const WorldInstance &,std::int64_t,bool physical=false);
    bool reusable_recording(const ::at1::vulkan_scene::VisualTarget &target) const noexcept override {
        const auto *paint=paint_for(target);
        return paint && paint->submitted && paint->reusable;
    }
    ::at1::vulkan_scene::VisualReuse recorded_sample(const ::at1::vulkan_scene::VisualTarget &target,
            std::int64_t time) const noexcept override {
        const auto *paint=paint_for(target);
        return paint && paint->time==time ? paint->sample : ::at1::vulkan_scene::VisualReuse{};
    }
    std::optional<::at1::vulkan_scene::VisualReuse> reuse_recording(const ::at1::vulkan_scene::VisualScene &,
        const ::at1::vulkan_scene::VisualTarget &,std::int64_t) const override;
    std::optional<::at1::vulkan_scene::VisualReuse> match_paint(const OwnedScene &,
        const ::at1::vulkan_scene::VisualTarget &,std::int64_t,bool physical) const;
    bool restore_source(At1VkEncoder,Gen &,const ::at1::vulkan_scene::VisualTarget &) const;
    bool record_at(std::int64_t time,At1VkEncoder encoder,
        const ::at1::vulkan_scene::VisualTarget &output) const override {
        return record(time,encoder,output,nullptr);
    }
    std::optional<std::array<std::uint32_t,4>> changed_bounds(const ::at1::vulkan_scene::VisualTarget &target) const noexcept override {
        const auto *paint=paint_for(target);
        if (!paint || !paint->reusable || !paint->damage.area())return {};
        return std::array{paint->damage.x,paint->damage.y,paint->damage.w,paint->damage.h};
    }
    bool record_over(const ::at1::vulkan_scene::VisualScene &prior,std::int64_t time,At1VkEncoder encoder,
            const ::at1::vulkan_scene::VisualTarget &output) const override {
        return record(time,encoder,output,nullptr,{},dynamic_cast<const OwnedScene *>(&prior));
    }
    scene_snapshot_batch::DisjointRects screen_damage(const OwnedScene &prior,std::int64_t prior_time,std::int64_t time) const;
    bool record(std::int64_t,At1VkEncoder,const ::at1::vulkan_scene::VisualTarget &,Gen *physical,
        std::optional<std::size_t> applied={},const OwnedScene *prior=nullptr,SourcePaint *source_paint=nullptr) const;

};

struct SceneShadow {
    At1VkTexture texture{};
    std::uint64_t bytes{};
    std::uint64_t recording{};
    SceneShadow() = default;
    SceneShadow(const SceneShadow &) = delete;
    void reset() {
        if (texture) memlog::del_texture(std::exchange(texture,nullptr));
        g_scene_shadow_bytes-=std::exchange(bytes,0);
    }
    ~SceneShadow() { reset(); }
};

using SceneColorStorage=std::shared_ptr<std::remove_pointer_t<At1VkTexture>>;
struct Gen {
    std::uint64_t color_resource{};
    std::shared_ptr<const SceneSurfaceValue> saved_color;
    SceneCheckpointPlane checkpoint_color;
    std::optional<std::uint8_t> uniform_alpha;
    // Canvas can paint a physical color bank while keeping its alpha uniform.
    bool masked_canvas_ink{};
    struct MotionHistory {
        std::shared_ptr<OwnedScene> native;
        std::uint64_t epoch{},layout{},depth_revision{};
        std::size_t bytes{};
    };
    std::optional<MotionHistory> motion;
    OwnedScene::SourcePaint source_paint;
    std::shared_ptr<const OwnedScene> published_scene;
    std::shared_ptr<const OwnedScene> pending_visual;
    bool visual_dirty{},color_retired{};
    void discard_deferred() {
        if (visual_dirty && depth_owner) std::erase(depth_owner->pending_banks,this);
        visual_dirty=false;
    }
    void defer_visual(std::shared_ptr<const OwnedScene> scene) {
        if (!scene) throw std::runtime_error("Native deferred surface has no scene owner");
        auto &banks=depth_owner->pending_banks;
        const bool uses_depth=scene->uses_shared_source_depth();
        if (!uses_depth && visual_dirty && pending_visual->uses_shared_source_depth())
            discard_deferred();
        if (uses_depth && (banks.empty() || banks.back()!=this)) {
            discard_deferred();
            if (!banks.empty() && banks.back()->color_retired)
                banks.back()->discard_deferred();
            banks.push_back(this);
        }
        source_paint={};
        pending_visual=std::move(scene);
        visual_dirty=true;
    }
    // Index of the latest queued read, invalidated by a new operation on this
    // generation. Indices must be revalidated against the current tape.
    std::size_t visual_read_op = std::size_t(-1);
    bool requires_visual_scene{};
    std::uint64_t encounter_field{}; // verified Qmap field view of the current color
    at1::dialogue_scene::Receipt dialogue_paint;
    at1::presented_geometry::Roster pointer_roster;
    std::shared_ptr<const at1::presented_geometry::Source> pointer_author;
    desktop_input::GeometryReceipt pointer_geometry;
    std::uint64_t pointer_write_frame{};
    struct PortraitPaint {
        at1::dialogue_scene::PortraitLink link;
        at1::ui_coordinates::DisplayMetrics display;
    };
    std::array<PortraitPaint,2> portrait_paint;
    std::size_t last_motion_op{}; // one-based index of the latest typed draw on the live tape
    ResourcePrefixStamp motion_clean_color; // follows the actual native color bank, including COW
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
    // The render owner changes the layout epoch at a cut. Untouched banks
    // keep their last writer, including its immutable visual operands.
    std::uint64_t admitted_layout=authored_scene::layout.load(std::memory_order_relaxed);
    bool chart_pending = false;
    float x_scale = ::at1::camera::classic_x_scale;
    SurfaceLayout surface_layout{};
    std::uint64_t source_snapshot_bytes = 0;
    std::uint64_t id = 0;  // never reused, so a cached bind group can name the picture it samples
    // A chart/depth generation may change without replacing its color
    // allocation. Earlier ordered operations keep their original Gen and Z.
    SceneColorStorage color_storage;
    At1VkTexture color = nullptr, depth = nullptr;
    // A physical RGB result survives a logical clear that nobody observed.
    // Keep the proof with its backing allocation as display banks rotate.
    struct BackdropPixels {
        std::weak_ptr<const void> words;
        float x_scale{};
        bool surround{};
        std::array<std::uint8_t,4> clear{};
    } backdrop_pixels;
    std::weak_ptr<const void> sealed_color;
    std::uint64_t sealed_color_serial{};
    std::shared_ptr<SceneDepth> depth_owner;
    At1VkTexture source_snapshot = nullptr;
    std::array<float,4> raster_view{};
    std::uint64_t raster_view_offset{}; // byte offset in the current prepared scene upload
    At1VkDescriptorSet ordered_feedback{};
    std::array<At1VkTexture,2> ordered_feedback_views{};
    At1VkDescriptorSet field_color_input{};
    At1VkTexture field_input_view{};
    At1VkDescriptorSet bind_field_color(At1VkTexture output) {
        if (field_color_input && output==field_input_view) return field_color_input;
        if (!(at1VkTextureGetUsage(output)&At1VkTextureUsage_InputAttachment)) return nullptr;
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.binding=6;entry.textureView=output;
        auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        desc.layout=g_gpu.local_color_layout;desc.entryCount=1;desc.entries=&entry;
        auto next=memlog::new_group(g_gpu.ctx->device,&desc);
        if (!next) return nullptr;
        if (field_color_input) memlog::del_group(field_color_input);
        field_input_view=output;field_color_input=next;
        return next;
    }
    At1VkDescriptorSet bind_ordered_feedback(At1VkTexture output) {
        const auto &z=*depth_owner;
        const std::array views{output,z.integer};
        if (ordered_feedback && ordered_feedback_views==views) return ordered_feedback;
        if (ordered_feedback) memlog::del_group(std::exchange(ordered_feedback,nullptr));
        const auto usage=g_gpu.map_ordered_local ? At1VkTextureUsage_InputAttachment : At1VkTextureUsage_StorageBinding;
        if (at1VkTextureGetFormat(output)!=At1VkTextureFormat_RGBA8Unorm ||
            at1VkTextureGetFormat(z.integer)!=At1VkTextureFormat_R32Uint ||
            !(at1VkTextureGetUsage(output)&usage) || !(at1VkTextureGetUsage(z.integer)&usage)) return nullptr;
        At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].textureView=views[0];
        entries[1].binding=1; entries[1].textureView=views[1];
        auto group=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        group.layout=g_gpu.map_ordered_target_layout;
        group.entryCount=std::size(entries); group.entries=entries;
        ordered_feedback=memlog::new_group(g_gpu.ctx->device,&group);
        ordered_feedback_views=views;
        return ordered_feedback;
    }
    void release_source_snapshot() {
        if (source_snapshot) memlog::del_texture(std::exchange(source_snapshot,nullptr));
        g_scene_shadow_bytes-=std::exchange(source_snapshot_bytes,0);
    }
    ~Gen() {
        discard_deferred();
        if (field_color_input) memlog::del_group(field_color_input);
        if (ordered_feedback) memlog::del_group(ordered_feedback);
        release_source_snapshot();
    }
};

void materialize_visual_surface(At1VkEncoder,Gen &,bool observed=false);
void materialize_shared_depth(At1VkEncoder,SceneDepth &);

void pointer_color_write(Gen &g,std::uint64_t source) {
    g.checkpoint_color={};
    g.published_scene.reset();
    g.pointer_geometry.reset();
    if (!source || g.pointer_write_frame!=source) {
        g.pointer_author.reset();g.pointer_roster={};g.pointer_write_frame=source;
        if (g.dialogue_paint.source!=source) g.dialogue_paint={};
    }
}
void pointer_color_revoke(Gen &g) {
    g.checkpoint_color={};
    g.pointer_author.reset();g.pointer_geometry.reset();g.pointer_roster={};g.pointer_write_frame=0;g.dialogue_paint={};
}

enum class SceneForkReason : std::uint8_t { target_rebind, world_color, world_motion_depth,
    raster_color, raster_auxiliary, raster_motion_depth, canvas, rgb24, authored, count };

struct LOp {
    enum Kind { Draw, World, WorldUv, Copy, SourceCopy, SceneSeal, SceneFork, LayoutCut, SurfaceResize, SurfaceRestore, SceneCanvas, Authored, Absorbed, SurfaceRgb24, VisualResolve } kind = Draw;
    std::uint32_t after = 0;
    Gen *g = nullptr, *src = nullptr;
    Gen *resize_depth = nullptr; // authoritative source, null when the target already owns current Z
    SurfaceLayout surface_layout{};
    SceneForkReason fork_reason{};
    bool full_color_overwrite = false, full_rgb_overwrite = false;
    bool overwrite_canvas_bank{};
    bool reads_fork_alpha = false;
    bool initialize_replaced_color = false;
    bool source_live_bank{}; // SceneSeal owns current or awaiting source work
    std::uint64_t picture{}, picture_layout{}; // only SceneSeal, before scene_extent
    std::uint64_t motion_epoch{};
    std::optional<std::array<std::uint8_t,4>> motion_clear; // full RGBA + Z=0 overwrite
    std::uint32_t param = 0, run_first = 0, run_count = 0;
    bool read_shared_depth = false; // VisualResolve orders a read of both resource identities
    bool motion_marked = false, motion_owner_written = false;
    bool motion_seed = false;
    bool motion_reset_color = false, motion_reset_z = false; // complete original solid coverage
    bool full_exact_depth_write = false; // paired native raster replaces the entire plane unconditionally
    bool motion_full_solid = false; // bounded audit of ABE/coverage, not overwrite authority
    std::uint64_t canvas_content_key{};
    bool canvas_preserve_alpha{};
    at1::native_ui::VisualOwner canvas_owner{};
    bool ui_canvas = false; // authored color-only ink, independent of packed source memory
    std::uint32_t rect[4] = {};
    bool clear = false;
    bool src_frozen = false;
    bool destination_snapshot = false;
    std::uint8_t snapshot_consumer_distance{}; // Copy/SourceCopy to its owning Draw
    bool copy_color = true, copy_exact_depth = false; // Copy only; independent destination planes
    bool snapshot_shape = false; // Copy for one ordinary, unrelocated composition shape
    bool backdrop = false, clear_color = false, clear_depth = false;
    std::uint32_t clear_rgba{}; // RGBA bytes as stored by the color attachment
    std::uint16_t snapshot_probe = 0;
    At1VkDescriptorSet canvas_group = nullptr;
    At1VkBuffer canvas_atlas{};
    std::shared_ptr<WorldInstance> world;
    std::shared_ptr<scene_source::WorldUvValue> world_uv;
    std::shared_ptr<const SceneSurfaceValue> surface;
    std::shared_ptr<const std::vector<std::uint32_t>> rgb24;
    ::at1::display_resources::RasterBand sampled_color;
    ::at1::display_resources::RasterLease rgb24_raster;
    bool rgb24_surround=false;
    ::at1::display_resources::RasterGrid rgb24_grid{};
};

bool retains_raster_draw(const LOp &op) {
    return op.kind==LOp::Draw && op.g->motion && op.g->motion->native &&
        op.g->motion->depth_revision==op.g->depth_owner->motion_revision && !op.motion_clear &&
        !op.clear && !op.clear_color && !op.clear_depth && !op.motion_seed &&
        !op.sampled_color && (!op.src || (op.src==op.g && op.src_frozen));
}

bool owns_motion_prefix(const LOp &op) noexcept {
    const auto &g=*op.g;
    return g.motion && g.motion->native && g.depth_owner && g.motion->epoch==op.motion_epoch &&
        g.motion->depth_revision==g.depth_owner->motion_revision && g.motion->layout==op.picture_layout;
}

// Conditions are checked at the ordered cursor, after the operations that
// establish or revoke the retained owner. An adjacent retained feedback
// pair appends its copy recipe and consumer as one logical step.
bool logical_source_step(std::span<const LOp> suffix,std::uint32_t upto) noexcept {
    const auto &op=suffix.front();
    if (op.snapshot_consumer_distance==1 && suffix.size()>1 && suffix[1].after<=upto &&
        retains_raster_draw(suffix[1])) return true;
    if (op.src && op.src!=op.g) return false;
    switch (op.kind) {
    case LOp::SceneSeal:
    case LOp::LayoutCut:
    case LOp::Absorbed:
    case LOp::WorldUv: // Authored endpoint in host-visible storage.
        return true;
    case LOp::World:
        return owns_motion_prefix(op);
    case LOp::Draw:
        return op.motion_clear ? !op.overwrite_canvas_bank : retains_raster_draw(op);
    case LOp::VisualResolve:
        return !op.g->visual_dirty && (!op.read_shared_depth || !op.g->depth_owner ||
            op.g->depth_owner->pending_banks.empty());
    default:
        return false;
    }
}

void retain_source_copy(OwnedScene &scene,const LOp &op) {
    scene.actions.emplace_back(OwnedScene::Copy{{op.rect[0],op.rect[1],op.rect[2],op.rect[3]}});
    scene.actions_changed();
    scene.has_source_copy=true;
}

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
        // A read of an independent image cannot observe the forked color or
        // change its shared depth. It must not force a preserving color copy.
        if (op.kind==LOp::VisualResolve && op.g!=&destination &&
            op.g->depth_owner!=destination.depth_owner) continue;
        if (op.kind!=LOp::Draw || op.g!=&destination || op.src || op.destination_snapshot)
            return {nullptr,&op};
        if (op.clear || op.clear_color || op.motion_clear ||
            (op.full_color_overwrite && (!op.motion_marked || op.motion_seed)))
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

struct ResizeReplacement {
    bool color{},depth{};
    const LOp *writer{};
};

// Prove replacement independently for each plane. A full color overwrite
// does not need the old RGB/A just because it still tests the preserved Z.
// Conversely an unconditional depth clear does not consume historical Z.
// Stop at any operation that could observe either destination plane.
ResizeReplacement resize_replacement(std::span<LOp> suffix,std::uint32_t upto,const LOp &resize) {
    for(auto &writer:suffix) {
        if(writer.after>upto)break;
        if(writer.kind==LOp::Absorbed || writer.kind==LOp::WorldUv)continue;
        if(writer.kind==LOp::VisualResolve && writer.g && writer.g!=resize.g &&
           writer.g->color!=resize.g->color &&
           writer.g->depth_owner!=resize.g->depth_owner)continue;
        if(writer.g!=resize.g)break;
        if(writer.kind==LOp::SurfaceRestore)
            return {writer.surface_layout.color,writer.surface_layout.depth,&writer};
        if(writer.kind!=LOp::Draw || writer.src || writer.sampled_color ||
           writer.destination_snapshot || writer.motion_marked)break;
        if(writer.motion_clear) {
            // Deferred clears are not proof of physical initialization.
            // This exception is the already certified masked canvas clear.
            return {writer.overwrite_canvas_bank,writer.overwrite_canvas_bank,&writer};
        }
        const bool full_color=writer.full_color_overwrite && !writer.motion_seed && writer.run_count==1;
        const bool color=writer.clear || writer.clear_color || full_color;
        // For a depth-only proof, accept an attachment clear without draws.
        // Combined color replacement retains the original paired-clear proof.
        const bool depth=writer.clear || (writer.clear_depth && (color || !writer.run_count));
        if(resize.src && resize.src->color!=resize.g->color &&
           full_color && !writer.clear && !writer.clear_color)
            writer.initialize_replaced_color=true;
        return {color,depth,&writer};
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
    std::size_t planned_clears{}, device_work_end{};
    std::uint32_t frozen_frontier=~0u;
    std::unordered_map<std::uint64_t,std::unordered_map<std::uint32_t,std::shared_ptr<DecodedTexture>>> frozen_sources;
    struct WorldResourceKey {
        std::uint64_t lifetime{},resource{},variant{};
        auto operator<=>(const WorldResourceKey &) const = default;
    };
    WorldMeshCache<WorldResourceKey,scene_source::WorldGeometry,WorldMesh> world_resources;
    struct WorldState {
        std::uint64_t resource{};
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
    std::array<SceneBuffer,3> world_sample_pose_pages,world_indirect_input_pages,world_vertex_pages;
    struct AuthoredWork {
        std::shared_ptr<const void> owned;
        RecordSceneWork record;
        std::shared_ptr<const ::at1::effect_author::Group> motion;
        std::uint64_t motion_layout{};
        std::shared_ptr<const ::at1::vulkan_scene::EffectRenderer::Recording> resident;
    };
    std::vector<AuthoredWork> authored;
    // Composition admission and geometry storage outlive submit-local commands.
    // Epoch changes retire a replaced world or device, never an output frame.
    std::vector<std::shared_ptr<OwnedScene>> visual_compositions;
    std::vector<std::weak_ptr<const OwnedScene::Geometry>> visual_geometry;
    struct VisualRosterEntry {
        OwnedScene::World world;
        std::size_t ordinal{};
        std::uint64_t seen{};
    };
    std::map<std::pair<std::uint64_t,std::uint64_t>,VisualRosterEntry> visual_roster;
    struct CanvasRosterEntry {
        OwnedScene::Canvas canvas;
        std::size_t ordinal{};
        std::uint64_t seen{};
    };
    // An authored widget may emit several ordered pieces with the same logical owner.
    // Each occurrence needs its own visibility/content history, even when it overlaps.
    std::map<std::pair<at1::native_ui::VisualOwner,std::size_t>,CanvasRosterEntry> canvas_roster;
    std::uint64_t visual_roster_revision{},closed_roster_revision{};
    OwnedScene::Chart visual_roster_chart{};
    std::optional<std::int64_t> visual_roster_end;
    std::uint64_t motion_epoch{1}, motion_audit{};
    std::optional<VisualPublication> sealed_motion;
    std::weak_ptr<const OwnedScene> last_live_visual;
    // Every recording that borrows the shared integer depth plane invalidates
    // the preceding proof, including offscreen reads and abandoned encoders.
    std::uint64_t replay_depth_revision{};
    struct ReplayFeedback {
        std::uint32_t width{},height{};
        SceneShadow color,depth,frozen,qmap_raster;
        At1VkDescriptorSet qmap_input{};
        ~ReplayFeedback() {if(qmap_input)memlog::del_group(qmap_input);}
        At1VkTexture raster_input() {
            if (!qmap_raster.texture) {
                auto d=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
                d.size={width,height,1};d.format=At1VkTextureFormat_R32Uint;
                d.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_InputAttachment|At1VkTextureUsage_StorageBinding;
                qmap_raster.texture=memlog::new_texture(g_gpu.ctx->device,&d);
            }
            return qmap_raster.texture;
        }
        At1VkTexture image(SceneShadow &plane,At1VkTextureFormat format,bool snapshot=true) {
            if (!plane.texture) plane.texture=feedback_image(g_gpu.ctx->device,width,height,format,snapshot);
            return plane.texture;
        }
    };
    struct ReplayScratch {
        At1VkDevice device{};
        std::uint32_t width{},height{};
        std::unique_ptr<Gen> planes;
        std::unique_ptr<ReplayFeedback> feedback;
        struct PrefixCache {
            using Entry=OwnedScene::FieldPrefix;
            // Most recently sampled first. Both a first observation and a
            // completed capture occupy one slot; a novel clear cannot grow
            // the cache or evict an image merely to allocate backing.
            std::array<std::unique_ptr<Entry>,4> entries;
            std::unique_ptr<Entry> pending;
            const ::at1::vulkan_scene::VisualTarget *restored_by{};
            bool first_capture_available{true};
            Entry *find(const OwnedScene &scene) {
                // Expired image and seed operands cannot recur. A geometry
                // can be republished with exactly the retained CPU operands.
                const auto expired=[](const Entry::Operand &operand) {
                    return operand.address && operand.owner.expired();
                };
                for(auto &entry:entries)
                    if(entry && ((expired(entry->prefix) && !entry->description) || expired(entry->initial) ||
                       std::ranges::any_of(entry->textures,expired)))entry.reset();
                const auto at=std::find_if(entries.begin(),entries.end(),[&](const auto &entry) {
                    return entry && entry->matches(scene);
                });
                if(at==entries.end())return nullptr;
                std::rotate(entries.begin(),at,std::next(at));
                return entries.front().get();
            }
            auto spare_slot() {
                const auto empty=std::find(entries.begin(),entries.end(),nullptr);
                if(empty!=entries.end())return empty;
                const auto retired=std::find_if(entries.rbegin(),entries.rend(),[](const auto &entry){return entry->prefix.owner.expired();});
                if(retired!=entries.rend())return std::prev(retired.base());
                const auto observed=std::find_if(entries.rbegin(),entries.rend(),[](const auto &entry){return !entry->planes;});
                return observed==entries.rend() ? entries.end() : std::prev(observed.base());
            }
            bool can_capture_first(std::uint64_t pixels,std::uint64_t limit) {
                if(!first_capture_available || !pixels || pixels>limit/entries.size() || spare_slot()==entries.end())return false;
                // A first visit may reclaim retired descriptions' planes;
                // never evict a live terrain to speculate about its replacement.
                for(const auto &entry:entries)if(entry)limit-=entry->pixels;
                for(auto &entry:entries|std::views::reverse) {
                    if(pixels<=limit)break;
                    if(entry && entry->prefix.owner.expired()) {limit+=entry->pixels;entry.reset();}
                }
                return pixels<=limit;
            }
            void reserve(std::uint64_t pixels,std::uint64_t limit) {
                // Every capture owns exactly three 4-byte planes. Charge
                // the pending allocation before creating any of its images.
                auto remaining=limit-pixels;
                for(auto &entry:entries)if(entry) {
                    if(entry->pixels>remaining)entry.reset();
                    else remaining-=entry->pixels;
                }
            }
            void submit(const OwnedScene &scene,const ::at1::vulkan_scene::VisualTarget &target) {
                if(restored_by==&target) {
                    restored_by=nullptr;
                    if(auto *entry=find(scene); entry && entry->speculative) {
                        entry->speculative=false;
                        first_capture_available=true;
                    }
                }
                if(!pending || pending->recorder!=&target)return;
                if(pending->planes) {
                    // A repeated operand set proves that capture is useful.
                    // A first-visit capture needs its own submitted restore
                    // before another first visit may allocate. Older warm
                    // entries cannot grant this permission repeatedly.
                    first_capture_available=!pending->speculative;
                    for(auto &entry:entries)if(entry)entry->speculative=false;
                }
                if(!find(scene)) {
                    auto slot=spare_slot();
                    if(slot==entries.end())slot=std::prev(entries.end());
                    std::rotate(entries.begin(),slot,std::next(slot));
                }
                entries.front()=std::move(pending);
            }
        } prefixes;
    } replay_scratch;
    std::unique_ptr<ReplayFeedback> source_replay;
    // Consecutive Screen reads in one source encoder can extend the three
    // actual output planes. Any intervening physical write ends the proof.
    struct AppliedRaster {
        At1VkEncoder encoder{};
        Gen *surface{};
        const OwnedScene *scene{}; // null for a fresh three-plane zero clear
        std::size_t draws{};
        std::array<At1VkTexture,3> planes{};

        AppliedRaster()=default;
        AppliedRaster(At1VkEncoder enc,Gen &g,const OwnedScene *recorded,std::size_t count)
            : encoder(enc),surface(&g),scene(recorded),draws(count),planes{g.color,g.depth_owner->integer,g.depth} {}
        bool matches(At1VkEncoder enc,Gen &g) const {
            return encoder==enc && surface==&g && planes==std::array{g.color,g.depth_owner->integer,g.depth};
        }
    } applied_raster;
    struct FeedbackResources {
        struct Slot {
            std::shared_ptr<OwnedScene::Seed> storage;
            bool handed_off{};
            std::uint32_t width{},height{};
            bool reusable() const noexcept { return handed_off && storage.use_count()==1; }
            std::uint64_t bytes() const noexcept { return storage ? std::uint64_t(width)*height*storage->pixel_bytes() : 0; }
        };
        // A real earlier-pixel dependency owns its storage until its readers
        // retire. Output cadence does not reserve slots or deny that ownership.
        std::vector<Slot> slots;
        At1VkDevice device{};
    } feedback_resources;
    struct CanvasStorage {
        struct Slot {
            std::shared_ptr<HeldCanvasInk> ink;
            bool handed_off{};
            bool reusable() const { return handed_off && ink.use_count()==1; }
        };
        std::vector<Slot> slots;
        struct Source { std::shared_ptr<const at1::native_ui::InkGeometry> geometry; std::uint32_t tint; };
        std::vector<Source> outlines;
        std::uint64_t epoch{};
    } canvas_storage;
    std::shared_ptr<std::atomic_bool> capture_receipt;
    auto &pending_capture() {
        if (!capture_receipt) capture_receipt=std::make_shared<std::atomic_bool>(false);
        return capture_receipt;
    }
    std::vector<std::shared_ptr<const void>> sealed_colors;
    std::size_t cursor = 0;
    std::uint32_t at = 0;
    bool prepared = false;
    bool encoded_work = false;
    bool source_raster_uploaded = false;
    std::uint64_t render_gen = 1;
    At1VkBuffer vbuf = nullptr, sbuf = nullptr, dummy_buf = nullptr;
    std::uint64_t vcap = 0, scap = 0;
    At1VkTexture dummy_tex = nullptr, dummy_depth = nullptr;
    std::uint64_t cap_bytes = 768ull << 20;
} LV;

NativeDepthSync native_depth_sync;

void SceneDepth::ensure_integer(At1VkEncoder encoder,unsigned width,unsigned height,At1VkTexture floating,
                               scene_snapshot_batch::Rect requested) {
    if (!integer_pending()) return;
    const auto frame=tail_trace::source_frame;
    const bool trace=tail_trace::includes(frame);
    const auto begin=trace ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    if (!floating) floating=texture;
    if (!encoder || !floating || !integer || !width || !height)
        throw std::runtime_error("Native integer depth export has no source");
    // One descriptor belongs to this exact-depth owner. Repeated samples of
    // the same private D32 output reuse it; a different view replaces it.
    sampled_integer_=true;
    if (!integer_pending_in(requested)) return;
    const auto dirty=dirty_integer_.area() ? dirty_integer_ : scene_snapshot_batch::Rect{0,0,width,height};
    const auto box=requested.area() ? scene_snapshot_batch::intersection(dirty,requested) : dirty;
    if (!box.area())return;
    if (authority==DepthAuthority::raster && (box!=dirty || !raster_export_regions.empty())) {
        const auto prior=raster_export_regions.empty() ? std::span(&dirty,1) :
            std::span<const scene_snapshot_batch::Rect>(raster_export_regions);
        std::vector<scene_snapshot_batch::Rect> exported,remaining;
        for (const auto region:prior) {
            const auto part=scene_snapshot_batch::intersection(region,box);
            if (part.area()) exported.push_back(part);
            scene_snapshot_batch::outside(region,part,[&](auto rest){remaining.push_back(rest);});
        }
        std::uint64_t pixels=0;
        scene_snapshot_batch::emit_copy_regions(exported,[&](auto part) {
            native_depth_sync.sync_authored_depth(encoder,floating,integer,part,true,export_binding);
            pixels+=part.area();
        });
        raster_export_regions=std::move(remaining);
        dirty_integer_={};
        for (const auto rest:raster_export_regions) dirty_integer_=scene_snapshot_batch::unite(dirty_integer_,rest);
        if (!dirty_integer_.area()) authority=DepthAuthority::paired_from_raster;
        if (raster_export_regions.size()>raster_export_region_limit) raster_export_regions.clear();
        if (trace && pixels) tail_trace::event("scene-depth-export",frame,true,pixels,begin,tail_trace::Clock::now());
        return;
    }
    if (!independent_writes.empty()) {
        std::vector<scene_snapshot_batch::Rect> remaining;
        std::uint64_t exported=0;
        for (const auto write:independent_writes) {
            const auto part=scene_snapshot_batch::intersection(write,box);
            if (!part.area()) { remaining.push_back(write);continue; }
            exported+=part.area();
            native_depth_sync.sync_authored_depth(encoder,floating,integer,part,false,export_binding);
            scene_snapshot_batch::outside(write,part,[&](auto rest){remaining.push_back(rest);});
        }
        independent_writes=std::move(remaining);
        dirty_integer_={};
        for (const auto rest:independent_writes) dirty_integer_=scene_snapshot_batch::unite(dirty_integer_,rest);
        if (independent_writes.empty()) authority=DepthAuthority::paired;
        if (trace && exported) tail_trace::event("scene-depth-export",frame,false,exported,begin,tail_trace::Clock::now());
        return;
    }
    native_depth_sync.sync_authored_depth(encoder,floating,integer,box,authority==DepthAuthority::raster,export_binding);
    if(trace)tail_trace::event("scene-depth-export",frame,authority==DepthAuthority::raster,box.area(),
        begin,tail_trace::Clock::now());
    if (box==dirty) {
        if (authority==DepthAuthority::raster) authority=DepthAuthority::paired_from_raster;
        else authority=DepthAuthority::paired;
        dirty_integer_={};
    } else {
        dirty_integer_={};
        scene_snapshot_batch::outside(dirty,box,[&](auto remaining) {
            dirty_integer_=scene_snapshot_batch::unite(dirty_integer_,remaining);
        });
    }
}

// Authored effects write the scene's canonical D32 attachment. Export is
// deferred until an explicit integer reader, never eagerly after an effect.
struct SceneAuthoredDepth {
    SceneDepth &target;
    At1VkTexture floating;
    unsigned width,height;
    enum class Write { none, deferred };
    Write write;

    SceneAuthoredDepth(SceneDepth &target,At1VkTexture floating,unsigned width,unsigned height,
                       bool writes)
        : target(target),floating(floating),width(width),height(height),
          write(writes ? Write::deferred : Write::none) {}

    At1VkTexture exact_attachment() const noexcept {
        return nullptr;
    }
    void before(At1VkEncoder encoder) const {
        // A saturated 32-bit integer can carry information absent from D32.
        // Publish an intervening change before another authored group could
        // return that texel to the same float value. Ordinary <=24-bit scene
        // depth has no such history dependency.
        if (write!=Write::none && !target.z24_range)
            target.ensure_integer(encoder,width,height,floating);
    }
    void after(At1VkEncoder encoder) const {
        (void)encoder;
        if (write==Write::none) return;
        target.mark_native_depth_write();
    }
};

SurfaceResampler surface_resampler;
void release_retired_texture_bindings(const std::shared_ptr<DecodedTexture> &);
TextureDecoder native_texture_decoder{release_retired_texture_bindings};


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
    bool selection_allows_motion = false;
    bool selection_allows_pointer = false;
    bool scanning_current = false;
    bool selecting_waiting_bank = false;
    bool wide_scanout = false;
    bool prepared_back_bank = false;
    Gen *selection = nullptr;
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
// Bulk replacement can withdraw a registration while earlier work still owns
// its bank. Only those withdrawn identities need a later handoff check.
std::vector<std::uint64_t> withdrawn_targets;
std::vector<SceneSurfaceBinding> source_surfaces;
::at1::display_resources::Lease registered_display;
std::map<std::uint64_t,std::shared_ptr<const SceneSurfaceValue>> saved_colors,saved_depths;
std::map<std::uint64_t,std::weak_ptr<const void>> surface_owners;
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
    if(depth) {
        writer.depth_owner->checkpoint_z={};
        writer.depth_owner->last_writer_color=writer.color_resource;
    }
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

// Geometry edits belong exclusively to the renderer. Validate against the
// display observed at this admission, then edit only the matching target.
bool scene_portrait_commit(const PortraitGroup &g,const at1::ui_coordinates::DisplayMetrics &display) {
    using namespace at1;
    const auto &source = g.source;
    if (!g.count || g.count != source.reserved / 2 || g.recording != scene_portraits.recording ||
        !hud_source::enabled.load(std::memory_order_relaxed) || source.epoch != hud_source::epoch.load(std::memory_order_acquire) ||
        !window_ui::same_display(source.display,display) || !SC.on) return false;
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
        const auto display=window_ui::display();
        for (const auto &g:p.groups) scene_portrait_commit(g,display);
    }
    scene_portrait_discard(PortraitDiscard::All);
}

// Both authenticated story loops emit the portrait before its dialogue.
// Commit the earlier exact group, or accept its commit on this same color
// generation if an unrelated upload already prepared it.
bool scene_portrait_for_dialogue(at1::dialogue_scene::PortraitLink link,std::size_t before) {
    using namespace at1;
    if (!link || !SC.gen)return false;
    const auto display=window_ui::display();
    if (!hud_source::enabled.load(std::memory_order_relaxed) ||
        hud_source::epoch.load(std::memory_order_relaxed)!=link.epoch)return false;
    const auto &paint=SC.gen->portrait_paint[link.side-1];
    if (paint.link==link && window_ui::same_display(paint.display,display))return true;
    const auto family=link.side==1 ? hud_source::Family::portrait_left : hud_source::Family::portrait_right;
    if (scene_portraits.closed)return false;
    for (auto &g:scene_portraits.groups) {
        if (g.count && g.gen==SC.gen->id && g.source.family==family && g.source.frame==link.source &&
            g.source.epoch==link.epoch && g.source.portrait.invocation==link.invocation &&
            g.pieces[g.count-1].draw<before && scene_portrait_commit(g,display)) {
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
    o.motion_epoch = LV.motion_epoch;
    if (g) {
        o.surface_layout = g->surface_layout;
        if (kind!=LOp::VisualResolve) g->visual_read_op=std::size_t(-1);
        // All physical color writers enter here. Do not retain bytes from
        // an earlier color version even when the allocation itself survives.
        switch(kind) {
        case LOp::Draw: case LOp::World: case LOp::Authored:
        case LOp::SceneCanvas: case LOp::SurfaceRgb24:
        case LOp::SurfaceRestore: case LOp::SurfaceResize: case LOp::SceneFork:
            g->checkpoint_color={};
            break;
        default: break;
        }
    }
    return o;
}

void reset_physical_prefix() noexcept;

void reset_motion_proof() noexcept {
    reset_physical_prefix();
    LV.applied_raster={};
    LV.sealed_motion.reset();
    LV.last_live_visual.reset();
    // Keep leased slots across cuts; a new epoch cannot allocate over the budget.
    if (LV.motion_epoch!=UINT64_MAX) ++LV.motion_epoch;
    const auto reset=[](Gen &g) {
        g.uniform_alpha.reset();g.masked_canvas_ink=false;g.motion.reset();g.published_scene.reset();g.pending_visual.reset();g.discard_deferred();
        g.checkpoint_color={};g.source_paint={};
        if(g.depth_owner)g.depth_owner->checkpoint_z={};
    };
    if (SC.gen) reset(*SC.gen);
    for (auto *bank:retained_scenes()) if (bank->gen) reset(*bank->gen);
    for (auto &old:LV.retired) reset(*old);
    LV.visual_geometry.clear();LV.visual_compositions.clear();
    LV.visual_roster.clear();LV.canvas_roster.clear();LV.visual_roster_revision=0;LV.visual_roster_chart={};
    LV.closed_roster_revision=0;
    LV.visual_roster_end.reset();
}

// Advance the actual shared physical Z plane. A later draw or seal cannot
// inherit proof for a different color target whose depth was overwritten.
bool motion_write(const LOp &op,bool depth) noexcept {
    auto &g=*op.g;
    if (op.motion_epoch!=LV.motion_epoch || !g.depth_owner) {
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


void motion_begin(Gen &g,std::uint64_t layout) {
    g.motion=Gen::MotionHistory{};
    auto &h=*g.motion;
    h.epoch=LV.motion_epoch;
    h.layout=layout;
    h.depth_revision=g.depth_owner->motion_revision;
}

std::shared_ptr<OwnedScene> acquire_composition() {
    for (const auto &slot:LV.visual_compositions)
        if (slot.use_count()==1)return slot;
    return LV.visual_compositions.emplace_back(std::make_shared<OwnedScene>());
}

void motion_begin_native(Gen &g,const LOp &draw) {
    // A new tape invalidates its predecessor's draws. A fresh, untouched
    // physical clear belongs to the output planes, independently of the tape.
    if (LV.applied_raster.scene || LV.applied_raster.surface!=&g) LV.applied_raster={};
    if (g.motion && g.motion->native && g.motion->native->has_parts())
        ++g.motion_reseeded;
    const auto rgba=draw.motion_clear.value_or(std::array<std::uint8_t,4>{});
    motion_begin(g,draw.picture_layout);
    auto &native=g.motion->native;
    native=acquire_composition();
    // Only the admission writer owns this slot. Reuse its capacity after all
    // output/readback leases expire; world mesh/material storage stays resident.
    native->actions.clear();native->held_vertices.clear();native->held_setups.clear();
    native->camera_sources.clear();native->fixed_publication.reset();
    native->topology.clear();native->geometry_current=false;native->seed.reset();
    native->source_depth_initialized=false;native->authored_depth_actions=false;
    native->has_source_copy=false;native->source_time_ns=0;native->events_published=false;native->fixed_lifetimes=false;
    native->roster_revision=0;
    native->continuity=LV.motion_epoch;native->picture=0;
    native->paint_owner.lifetime.reset();
    native->layout_generation=draw.picture_layout;
    native->device=LV.ctx.device;
    native->width=g.w; native->height=g.h;
    native->logical_w=g.logical_w; native->logical_h=g.logical_h;
    native->scale=g.scale; native->projection=g.x_scale;
    native->clear=rgba;
    g.motion_refusal=g.motion_reseeded ? "prefix-overwrote-marked-draws" : "no-trackable-draw";
}

void copy_seed_plane(At1VkEncoder enc,At1VkTexture src,At1VkTexture dst,At1VkExtent3D extent,
                     At1VkTextureAspect aspect=At1VkTextureAspect_All,At1VkOrigin3D source={},At1VkOrigin3D destination={}) {
    auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=src;to.texture=dst;from.aspect=to.aspect=aspect;
    from.origin=source;to.origin=destination;
    LV.encoded_work=true;
    at1VkEncoderCopyTextureToTexture(enc,&from,&to,&extent);
}

// A snapshot is one dependency on the attachment tuple. Optional planes
// are selected by the seed's storage contract, never by the driver.
struct SeedCopyPlane { At1VkTexture from{},to{}; };
void copy_seed_attachments(At1VkEncoder encoder,At1VkExtent3D extent,
        std::array<SeedCopyPlane,3> planes,At1VkOrigin3D source={},At1VkOrigin3D destination={}) {
    At1VkTexelCopyTextureInfo from[3]{AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,
        AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT};
    At1VkTexelCopyTextureInfo to[3]{AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,
        AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT};
    unsigned count=0;
    for (unsigned plane=0;plane<planes.size();++plane) {
        const auto [src,dst]=planes[plane];
        if (!src && !dst && plane) continue;
        if (!src || !dst)throw std::logic_error("Incomplete scene attachment copy");
        from[count].texture=src;to[count].texture=dst;
        from[count].origin=source;to[count].origin=destination;
        from[count].aspect=to[count].aspect=plane==2 ? At1VkTextureAspect_DepthOnly : At1VkTextureAspect_All;
        ++count;
    }
    LV.encoded_work=true;
    if (count==3)at1VkEncoderCopyTextureTriple(encoder,from,to,&extent);
    else if (count==2)at1VkEncoderCopyTexturePair(encoder,from,to,&extent);
    else at1VkEncoderCopyTextureToTexture(encoder,from,to,&extent);
}

// The scene owner has proved this rectangular read at the current draw.
// Both independent planes can acquire transfer access at the same boundary.
void copy_snapshot_box(At1VkEncoder encoder,scene_snapshot_batch::Rect box,
                       At1VkTexture first,At1VkTexture first_snapshot,
                       At1VkTexture second=nullptr,At1VkTexture second_snapshot=nullptr) {
    At1VkTexelCopyTextureInfo from[2]{AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT};
    At1VkTexelCopyTextureInfo to[2]{AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT};
    from[0].texture=first;to[0].texture=first_snapshot;
    from[0].origin=to[0].origin={box.x,box.y,0};
    const At1VkExtent3D extent{box.w,box.h,1};
    if (second) {
        from[1].texture=second;to[1].texture=second_snapshot;
        from[1].origin=to[1].origin=from[0].origin;
        at1VkEncoderCopyTexturePair(encoder,from,to,&extent);
    } else {
        at1VkEncoderCopyTextureToTexture(encoder,from,to,&extent);
    }
}

enum class SeedRole { attachment_tuple, color_continuation };

bool motion_snapshot_seed(At1VkEncoder enc,Gen &g,SeedRole role=SeedRole::attachment_tuple) {
    materialize_visual_surface(enc,g);
    materialize_shared_depth(enc,*g.depth_owner);
    auto &replay=*g.motion->native;
    auto &z=*g.depth_owner;
    if (!z.independent_writes.empty()) z.ensure_integer(enc,g.w,g.h,g.depth);
    const auto known=z.integer_pending() ? std::optional<SeedDepthValue>{} :
        z.seed_depth_prefix.at({g.motion->epoch,g.motion->layout},z.motion_revision);
    const bool derive=!known && z.raster_supplies_integer();
    const OwnedScene::Seed::PlanePlan plan{known,derive};
    if(!replay.width || !replay.height)throw std::runtime_error("Empty native feedback resource extent");
    auto &pool=LV.feedback_resources;
    if(pool.device!=replay.device) {pool={};pool.device=replay.device;}
    SceneWork::FeedbackResources::Slot *slot=nullptr,*retirable=nullptr;
    for(auto &candidate:pool.slots) {
        if(!candidate.reusable())continue;
        if(candidate.width==replay.width && candidate.height==replay.height) {slot=&candidate;break;}
        if(!retirable)retirable=&candidate;
    }
    if(!slot && retirable) {slot=retirable;*slot={};}
    if(!slot)slot=&pool.slots.emplace_back();
    auto seed=slot->storage ? slot->storage : std::make_shared<OwnedScene::Seed>();
    const At1VkExtent3D extent{replay.width,replay.height,1};
    if(!seed->prepare(replay.device,extent,plan))throw std::runtime_error("Cannot own native feedback resource planes");
    *slot={seed,false,replay.width,replay.height};
    // A native <=24-bit scene needs only its canonical D32 seed. Keep raw
    // history only when it carries high bits that cannot be derived from D32.
    copy_seed_attachments(enc,extent,{{{g.color,seed->color},
        {seed->exact ? z.integer : nullptr,seed->exact},
        {seed->depth ? g.depth : nullptr,seed->depth}}});
    seed->exact_float_view=z.exact_float_view || (known && known->float_known);
    seed->z16_range=z.z16_range || bool(known);
    seed->z24_range=z.z24_range || bool(known);
    seed->authority=derive ? DepthAuthority::raster : z.authority;
    const auto owner=g.pending_visual ? g.pending_visual : g.published_scene;
    seed->content_key=owner && owner==g.source_paint.scene.lock() ? g.source_paint.content : 0;
    replay.source_depth_initialized=role==SeedRole::color_continuation;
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
void motion_prefix_before_draw(At1VkEncoder enc,const LOp &op,bool spare,BeforeCopy before_copy={}) {
    auto &g=*op.g;
    const ResourcePrefixStamp prefix{op.motion_epoch,op.picture_layout};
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
    if (op.motion_epoch!=LV.motion_epoch || !g.depth_owner ||
        op.clear || op.clear_color || op.clear_depth || op.motion_seed || op.motion_clear) return note("unowned-or-clear-draw");
    if (owns_motion_prefix(op)) return note("existing-tape");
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
    if (!motion_snapshot_seed(enc,g)) throw std::runtime_error("Cannot retain native feedback resource prefix");
    note(g.motion ? "copied-before-first-owner" : g.motion_refusal);
}

bool motion_draw_identity(const auto &draw) noexcept {
    return draw.motion_part && draw.motion_lifetime;
}

void publish_visual_scene(const LOp &op) {
    namespace scene=::at1::vulkan_scene;
    LV.sealed_motion.reset();
    auto last_live=std::exchange(LV.last_live_visual,{});
    if (!op.g || !op.picture || !op.picture_layout) return;
    auto &surface=*op.g;
    // A deferred bank must retain its exact authored pixels even when the
    // motion history was revoked by a shared-depth write or a scene cut.
    if (surface.visual_dirty && (!surface.pending_visual || !surface.depth_owner || !surface.depth))
        throw std::runtime_error("Native deferred surface has no scene owner");
    std::shared_ptr<const OwnedScene> publication;
    if ((op.motion_epoch || surface.visual_dirty) && surface.depth_owner && surface.depth) {
        publication=op.motion_epoch ? surface.published_scene : surface.pending_visual;
        if (auto update=std::exchange(surface.motion,std::nullopt); update && update->native) {
            if (update->epoch!=LV.motion_epoch || update->layout!=op.picture_layout)
                throw std::runtime_error("Stale visual scene publication");
            auto &current=*update->native;
            current.continuity=LV.motion_epoch;current.picture=op.picture;
            current.trace=LV.motion_audit==op.picture;
            publication=std::move(update->native);
            surface.published_scene=publication;
        }
    }
    // The ordered tape retains its seed and complete draw inputs. A change
    // to shared physical Z can revoke further writes to the tape without
    // revoking independent replay in the same visual chart. A physical reader
    // can materialize it before or after this seal without changing its mode.
    const auto previous=publication;
    if (surface.visual_dirty || (op.motion_epoch && surface.pending_visual &&
            surface.source_paint.scene.lock()==surface.pending_visual)) {
        publication=surface.pending_visual;
    }
    // Reselecting a dormant bank may be an authored step even within one
    // layout. Only a current/awaiting source or a repeat of the same live
    // recipe may promote a deferred tape without an ordinary live seal.
    const bool active_bank=publication==previous || op.source_live_bank || last_live.lock()==publication;
    const bool fixed_sample=!op.motion_epoch || (publication &&
        (!active_bank || publication->continuity!=op.motion_epoch || publication->layout_generation!=op.picture_layout ||
            (publication->events_published && publication->roster_revision<=LV.closed_roster_revision)));
    if (!fixed_sample) LV.last_live_visual=publication;
    // A physical Screen writer may have already materialized the previous
    // composition and revoked its recipe. The selected color is then the
    // native owner, not a missing scene or a previous-frame substitute.
    if (!publication && !surface.requires_visual_scene) return;
    auto color_owner=surface.sealed_color.lock();
    if (!publication && !color_owner)
        throw std::runtime_error("Native physical surface has no sealed color owner");
    // A selector may return to an older authored bank after a layout cut.
    // Its envelope identifies this new source frame, but the scene and its
    // attachments must still belong to the chart that produced those pixels.
    const auto chart=publication ? publication->layout_generation : op.picture_layout;
    const auto target=scene::VisualTarget::retain_source(
        {chart,std::uint32_t(surface.w),std::uint32_t(surface.h)},surface.id,
        surface.color,0xffffffu,surface.x_scale);
    struct Owner { std::shared_ptr<const void> color;scene::VisualTarget::Lease target; };
    auto owner=std::make_shared<const Owner>(Owner{std::move(color_owner),target});
    if (!publication) {
        // No additional rasterization, copies or motion sampling: the seal
        // certifies this exact color generation at the ordered frontier.
        LV.sealed_motion.emplace(VisualPublication{op.picture,op.picture_layout,LV.motion_epoch,
            scene::VisualTarget::Lease(std::move(owner),target.get()),{},true,std::nullopt});
        return;
    }
    // The real source reader already painted every ordered Screen operation.
    // Bind the receipt to these color pixels, never to a reused bank address.
    const bool physical_paint=!surface.visual_dirty && publication->geometry_current &&
        surface.source_paint.scene.lock()==publication;
    const bool physical_raster=physical_paint && surface.source_paint.raster_current;
    const auto sample_time=fixed_sample ? std::optional{publication->source_time_ns} : std::nullopt;
    LV.sealed_motion.emplace(VisualPublication{op.picture,op.picture_layout,LV.motion_epoch,
        scene::VisualTarget::Lease(std::move(owner),target.get()),std::move(publication),physical_raster,sample_time,
        physical_paint ? surface.source_paint.content : 0,physical_paint ? surface.source_paint.recording : nullptr});
}

void record_motion_authored(const LOp &op,const SceneWork::AuthoredWork &work) {
    if (!motion_write(op,op.surface_layout.depth)) return;
    auto &g=*op.g;
    const auto &group=work.motion;
    if (!group || !work.motion_layout || group->surfaces.empty() || group->passes.empty()) return;
    motion_mark_written(op);
    if (const auto *clear=std::get_if<::at1::effect_author::Clear>(&group->passes.front());
        clear && !clear->target && op.surface_layout.depth) {
        auto begin=op;begin.motion_clear=clear->rgba;
        motion_begin_native(g,begin);
    }
    if (!g.motion || !g.motion->native || g.motion->layout!=work.motion_layout) return;
    auto &scene=*g.motion->native;
    scene.authored_depth_actions=true;
    scene.actions.emplace_back(OwnedScene::Authored{group,work.resident});scene.actions_changed();

}

void make_depth(Gen &g,bool working_float=true,std::uint64_t trace_source=0) {
    if (g.depth_owner) return;
    auto owner = std::make_shared<SceneDepth>();
    At1VkTextureDescriptor td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<unsigned>(g.w),static_cast<unsigned>(g.h),1};
    td.mipLevelCount = 1;
    td.format = At1VkTextureFormat_Depth32Float;
    // Retained native seeds can restore this canonical D32 plane directly.
    td.usage = At1VkTextureUsage_DepthStencilAttachment | At1VkTextureUsage_TextureBinding |
        At1VkTextureUsage_CopySrc | At1VkTextureUsage_CopyDst;
    if (working_float) {
        const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-float-depth" : nullptr,
                                           "graphics",trace_source,g.w,g.h,std::chrono::microseconds(250));
        owner->texture = memlog::new_texture(g_gpu.ctx->device,&td);
    }
    g.depth = owner->texture;
    g.depth_owner = std::move(owner);
    td.format = At1VkTextureFormat_R32Uint;
    td.usage = At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_TextureBinding |
        At1VkTextureUsage_StorageBinding | At1VkTextureUsage_CopySrc | At1VkTextureUsage_CopyDst;
    if (g_gpu.covered_field_pl) td.usage|=At1VkTextureUsage_InputAttachment;
    auto &exact = *g.depth_owner;
    {
        const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-integer-depth" : nullptr,
                                           "graphics",trace_source,g.w,g.h,std::chrono::microseconds(250));
        exact.integer = memlog::new_texture(g_gpu.ctx->device,&td);
    }

}

std::unique_ptr<Gen> make_gen(int w, int h, std::uint32_t logical_w = 0, std::uint32_t logical_h = 0,
                              bool depth = true, bool optional_color = false,std::uint64_t trace_source=0,
                              SceneColorStorage retained_color={}) {
    const hitch_history::Scope generation(trace_source ? "display-bank-make-gen" : nullptr,"graphics",trace_source,
                                         w,h,std::chrono::microseconds(250));
    Context &c = *g_gpu.ctx;
    auto g = std::make_unique<Gen>();
    static std::uint64_t ids = 0;
    g->w = w, g->h = h, g->id = ++ids;
    g->logical_w = logical_w; g->logical_h = logical_h; g->scale = c.scale;
    g->color_storage=std::move(retained_color);
    g->color=g->color_storage.get();
    g->raster_view={static_cast<float>(logical_w ? logical_w : w), static_cast<float>(logical_h ? logical_h : h),
                    logical_w ? static_cast<float>(h) : 0.0f, logical_w ? static_cast<float>(c.scale * c.scale) : 0.0f};
    // The pool contains only generations whose commands were encoded and
    // handed off. Even then, a detached plane may still supply source imports
    // or texture aliases through the bridge (including after a readback).
    // Transfer only unleased backing storage; all picture IDs, cached groups,
    // attachment layout and author history belong to the old generation.
    for (auto &entry : LV.recycled) {
        if(g->color)break;
        if (!entry || !entry->sealed_color.expired() ||
            (entry->color_storage && entry->color_storage.use_count()!=1) ||
            entry->w != w || entry->h != h ||
            entry->logical_w != logical_w || entry->logical_h != logical_h || entry->scale != c.scale) continue;
        auto spare = std::move(entry);
        g->color_storage=std::move(spare->color_storage);
        g->color = std::exchange(spare->color, nullptr);
        g->backdrop_pixels=std::move(spare->backdrop_pixels);
        if (depth && spare->depth_owner && spare->depth_owner.use_count() == 1) {
            g->depth_owner = std::move(spare->depth_owner);
            g->depth_owner->checkpoint_z={};
            g->depth = g->depth_owner->texture;
        }
        break;
    }
    if(trace_source) {
        const unsigned recycled=unsigned(bool(g->color)) | (unsigned(bool(g->depth_owner))<<1);
        hitch_history::mark("display-bank-recycle-mask","graphics",trace_source,g->id,recycled);
    }
    At1VkTextureDescriptor td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1};
    td.mipLevelCount = 1;
    td.format = At1VkTextureFormat_RGBA8Unorm;
    td.trackDisplayPaint=logical_w!=0;
    td.usage = At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_StorageBinding | At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopySrc;
    if (g_gpu.local_color_pl) td.usage |= At1VkTextureUsage_InputAttachment;
    if (logical_w) td.usage |= At1VkTextureUsage_CopyDst;
    const auto create = [&] {
        if (!g->color) {
            const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-color" : nullptr,
                                               "graphics",trace_source,w,h,std::chrono::microseconds(250));
            if(auto texture=memlog::new_texture(c.device,&td)) {
                g->color_storage=SceneColorStorage(texture,memlog::del_texture);
                g->color=g->color_storage.get();
            }
        }
        if (!g->color) return false;
        if (depth && !g->depth_owner) make_depth(*g,true,trace_source);
        if (depth && !g->depth) return false;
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
    if (!old) return nullptr;
    if (old->sealed_color.expired()) {
        // No reader requires a fork. This writer can change the existing
        // texture, so its next seal must identify a new paint.
        old->sealed_color_serial=0;
        return old;
    }
    const hitch_history::Scope fork_trace(trace_source ? "display-bank-fork-sealed-color" : nullptr,"graphics",
                                         trace_source,old->color_resource,old->id,std::chrono::microseconds(250));
    std::unique_ptr<Gen> *owner = SC.gen.get() == old ? &SC.gen : nullptr;
    if (!owner) for (auto *bank : retained_scenes())
        if (bank->gen.get() == old) { owner = &bank->gen; break; }
    if (!owner) return nullptr;
    LV.retired.reserve(LV.retired.size()+1);
    LV.ops.reserve(LV.ops.size()+1);
    auto next = make_gen(old->w,old->h,old->logical_w,old->logical_h,false,true,trace_source);
    if (!next || !next->color) return nullptr;
    // Source presentation never samples depth. Sharing this still-working
    // plane preserves partial writes without another full-frame transfer.
    next->depth = old->depth;
    next->depth_owner = old->depth_owner;
    next->widescreen = old->widescreen;
    next->x_scale = old->x_scale;
    next->surface_layout = old->surface_layout;
    next->color_resource = old->color_resource;
    next->requires_visual_scene=old->requires_visual_scene;
    auto *result = next.get();
    next->encounter_field=old->encounter_field;
    next->pointer_roster=old->pointer_roster;
    next->pointer_author=old->pointer_author;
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

bool create_shadow(SceneShadow &shadow,int width,int height) {
    At1VkTextureDescriptor td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1};
    td.mipLevelCount = 1;
    td.format = At1VkTextureFormat_RGBA8Unorm;
    td.usage = At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopyDst;
    td.sceneSnapshot = 1;
    shadow.texture = memlog::new_texture(g_gpu.ctx->device, &td);
    return shadow.texture != nullptr;
}

void release_idle_source_snapshots() {
    for (auto &slot:LV.free_sources) slot.storage.reset();
}

// Called only after the entire source tape has been handed off. Vulkan retains
// encoded views, and the next source is ordered behind that handoff. No
// published color, decoded texture or motion recipe owns the scratch pixels.
void recycle_source_snapshot(Gen *g) {
    if (!g || !g->source_snapshot_bytes) return;
    if (!g->obsolete_extent && g->source_snapshot && g_scene_shadow_bytes<=LV.cap_bytes) {
        for (auto &slot:LV.free_sources) if (!slot.storage.texture) {
            slot.w=g->w;slot.h=g->h;
            slot.storage.texture=std::exchange(g->source_snapshot,nullptr);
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

void make_source_snapshot(Gen &g) {
    if(g.source_snapshot) return;
    for (auto &slot:LV.free_sources) {
        if (!slot.storage.texture || slot.w!=g.w || slot.h!=g.h) continue;
        g.source_snapshot=std::exchange(slot.storage.texture,nullptr);
        g.source_snapshot_bytes=std::exchange(slot.storage.bytes,0);
        return;
    }
    auto td=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size={static_cast<std::uint32_t>(g.w),static_cast<std::uint32_t>(g.h),1};
    td.mipLevelCount=1;td.format=At1VkTextureFormat_RGBA8Unorm;
    td.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
    g.source_snapshot=memlog::new_texture(g_gpu.ctx->device,&td);
    if(g.source_snapshot) {
        const auto bytes=std::uint64_t(g.w)*g.h*4;
        g_scene_shadow_bytes+=bytes;g.source_snapshot_bytes+=bytes;
    }
}

SceneWork::ReplayFeedback &replay_feedback(bool physical,unsigned width,unsigned height) {
    auto &pool=physical ? LV.source_replay : LV.replay_scratch.feedback;
    if (!pool || pool->width!=width || pool->height!=height) {
        pool=std::make_unique<SceneWork::ReplayFeedback>();
        pool->width=width;pool->height=height;
    }
    return *pool;
}

Gen *native_replay_scratch(std::uint32_t width,std::uint32_t height) {
    auto &pool=LV.replay_scratch;
    const auto &ctx=LV.ctx;
    if (pool.device==ctx.device && pool.width==width && pool.height==height)
        return pool.planes.get();
    // One exact-extent slot. The render owner submits or drops the previous
    // optional encoder before recording another, on this same queue. A
    // submitted command retains its resources and queue order precedes the
    // next overwrite. None of these planes is in an output/source lease.
    if (!width || !height) throw std::logic_error("Cannot allocate empty replay attachments");
    pool={};
    auto planes=std::make_unique<Gen>();
    planes->w=width; planes->h=height;
    make_depth(*planes,false); // the float plane belongs to the exclusive output
    if (!planes->depth_owner->integer)
        throw std::runtime_error("Cannot allocate replay integer depth");
    pool={ctx.device,width,height,std::move(planes),{},{}};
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

bool pipelines_ok(const Look &l) {
    return pipeline_for(l, false, false) &&
        (l.pabe_pass != 1 || pipeline_for(pabe_unblended(l), false, false)) &&
        (!l.two_pass || pipeline_for(l, true, false)) &&
        (!l.alpha_two || pipeline_for(l, false, true));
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

Gen *demand_chart(Gen &bank);
void admit_saved_color(std::uint64_t resource);

// A textured surface material names its current native owner directly.
Gen *scene_native_source(const std::uint32_t *s, bool replacement,std::uint64_t resource=0) {
    if(!resource || replacement || !(s[0]&2u) || (s[14]!=0 && s[14]!=1 && s[14]!=2 && s[14]!=0x0au &&
       s[14]!=0x30u && s[14]!=0x31u && s[14]!=0x32u && s[14]!=0x3au)) return nullptr;
    if(!saved_colors.empty())admit_saved_color(resource);
    const auto matches=[&](std::uint32_t psm,Gen *g) {
        const auto texture_psm=s[SceneRasterState::texture_psm];
        // CT16/CT16S differ in guest storage layout. A named native
        // attachment already contains decoded RGBA5551 samples.
        const bool rgba5551=(psm==PSMCT16 || psm==PSMCT16S) &&
            (texture_psm==PSMCT16 || texture_psm==PSMCT16S);
        const bool format=psm==texture_psm || rgba5551 ||
            ((psm&~1u)==(texture_psm&~1u) && (psm&15u)<=1u);
        return g && g->color && format &&
            g->color_resource==resource;
    };
    if(SC.valid && matches(SC.color_format,SC.gen.get())) return demand_chart(*SC.gen);
    for(const auto *bank:retained_scenes())
        if(bank->owned() && matches(bank->color_format,bank->gen.get())) return demand_chart(*bank->gen);
    return nullptr;
}

inline constexpr unsigned kSurfaceOnlySource=2097152u;
bool scene_surface_only_source(const std::uint32_t *s,const std::uint32_t *r,
                               const Gen &source,bool mip_selection,
                               const std::array<std::uint32_t,2> *cells,std::uint32_t *copy_rect) {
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
        const double a=f(r[15+axis])/16.,b=f(r[18+axis])/16.;
        const auto margin=linear ? std::max(.5,2.*logical[axis]/pixels[axis]) : .5;
        if(cells) {
            if(double((*cells)[axis]>>16)>=limit)return false;
        } else if(!std::isfinite(a) || !std::isfinite(b) ||
                  std::min(a,b)<margin || std::max(a,b)>limit-margin)return false;
    }
    if(copy_rect) for(unsigned axis=0;axis<2;++axis) {
        // The source view keeps absolute physical coordinates. Enclose both
        // corrected UV edges and the neighbouring physical bilinear taps.
        const auto extent=axis ? source.h : source.w;
        const auto origin=.5*(extent-pixels[axis]);
        const auto scale=pixels[axis]/logical[axis];
        const double a=f(r[15+axis])/16.,b=f(r[18+axis])/16.;
        const auto low=std::min(a,b)-1.,high=std::max(a,b)+1.;
        const auto limit=std::min(logical[axis],double(1u<<((s[15]>>(8*axis))&255u)));
        // A repeat at either edge can reference the other end of this axis.
        if(low*scale<2. || (limit-high)*scale<2.)continue;
        const auto first=std::clamp(int(std::floor(origin+low*scale))-2,0,extent-1);
        const auto end=std::clamp(int(std::ceil(origin+high*scale))+2,first+1,extent);
        copy_rect[axis]=first;
        copy_rect[axis+2]=end-first;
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

// Texture charts occupy words 42..47 according to the material's source.
// Native level-zero triangles have neither a framebuffer nor a sprite chart.
// Compile WMS/WMT once alongside the resident setup shared by all its poses.
void stock_triangle_address(std::array<std::uint32_t,kHwSetup> &words) {
    unsigned eligible=1,regions=0,bits=0;
    for (unsigned axis=0;axis<2;++axis) {
        const auto mode=(words[7]>>(24+2*axis))&3u;
        const auto size=1u<<((words[15]>>(8*axis))&15u); // GS TEX0.TW / TH
        const auto limits=words[18+axis],lo=limits&65535u,hi=limits>>16;
        const auto mask=mode==0 ? size-1 : mode==3 ? lo : 0xffffffffu;
        const auto bounds=mode==1 ? (size-1)<<16 : mode==2 ? limits : 0xffff0000u;
        words[42+axis]=mask;
        words[44+axis]=bounds;
        if (mode==3) bits|=hi<<(16*axis);
        if (mode==2) regions|=2u<<axis;
        if (mode==3 || (mode==2 && (lo>hi || hi>=size))) eligible=0;
    }
    words[46]=bits;
    words[47]=eligible|regions;
}


constexpr unsigned surface_sampling_charts=4194304u|4096u|8u|16u;
bool screen_uses_decoded_level_zero(const std::uint32_t *words,bool replacement,bool anisotropic) {
    // Point/linear addressing, atlas bounds, modulation, fog and exact alpha
    // filtering are shared by both programs. Only their texture owners differ.
    return !(words[0]&2u) || (!replacement && !anisotropic && !words[52] && !(words[41]&surface_sampling_charts));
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
bool scene_feedback_target_edges(std::size_t begin, const std::uint32_t *r, bool full_surface) {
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
    if (x0==x1 || y0==y1) return false;
    const float xy[6][2]={{x0,y0},{x1,y0},{x0,y1},{x1,y0},{x1,y1},{x0,y1}};
    for (unsigned i=0; i<6; ++i) {
        auto &v=LV.vertices[begin+i];v.x=xy[i][0];v.y=xy[i][1];
    }
    return true;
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
    auto color=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    color.visibility=At1VkShaderStage_Compute;
    color.type=At1VkDescriptor_StorageImage;
    auto atlas=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    atlas.binding=2;atlas.visibility=At1VkShaderStage_Compute;
    atlas.type=At1VkDescriptor_StorageBuffer;
    g_gpu.scene_canvas_layout=make_layout(ctx,{color,atlas});
    if (!g_gpu.scene_canvas_layout) return;

    const At1VkDescriptorSetLayout groups[] = {ctx.layout, g_gpu.scene_canvas_layout};
    auto layout_desc = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;layout_desc.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t);
    layout_desc.descriptorSetLayoutCount = std::size(groups);
    layout_desc.descriptorSetLayouts = groups;
    const auto layout = at1VkDeviceCreatePipelineLayout(ctx.device, &layout_desc);
    const auto module = at1VkLoadShaderProgram(ctx.device, At1VkShaderProgram_Canvas);
    if (layout && module) {
        auto desc = AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        desc.layout = layout;
        desc.compute.module = module;
        desc.compute.entryPoint = sv("pc_scene_canvas");
        g_gpu.scene_canvas = at1VkDeviceCreateComputePipeline(ctx.device, &desc);
    }
    if (layout) at1VkPipelineLayoutRelease(layout);
    if (!module) return;

    // Keep source canvas admission independent of optional motion pipelines.
    if (g_gpu.scene_canvas) {
        auto ink_out=color;
        ink_out.binding=0;
        auto capture=make_layout(ctx,{ink_out});
        color.binding=7;
        auto ink=color;
        ink.type=At1VkDescriptor_SampledImage;ink.binding=8;
        auto header=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        header.visibility=At1VkShaderStage_Compute;
        header.binding=10;
        header.type=At1VkDescriptor_UniformBuffer;
        auto replay=make_layout(ctx,{color,ink,header});
        const auto make=[&](std::span<const At1VkDescriptorSetLayout> groups,const char *entry) {
            auto pd=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pd.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t);
            pd.descriptorSetLayoutCount=groups.size();pd.descriptorSetLayouts=groups.data();
            const auto pl=at1VkDeviceCreatePipelineLayout(ctx.device,&pd);
            if (!pl) return At1VkComputePipeline{};
            auto cd=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            cd.layout=pl;cd.compute.module=module;cd.compute.entryPoint=sv(entry);
            const auto pipeline=at1VkDeviceCreateComputePipeline(ctx.device,&cd);
            at1VkPipelineLayoutRelease(pl);
            return pipeline;
        };
        auto capture_pipeline=capture ? make(std::array{ctx.layout,g_gpu.scene_canvas_layout,capture},
                                              "pc_scene_canvas_capture") : nullptr;
        auto replay_pipeline=replay ? make(std::array{replay},"pc_scene_canvas_replay") : nullptr;
        if (capture_pipeline && replay_pipeline) {
            g_gpu.canvas_capture_layout=capture;g_gpu.canvas_replay_layout=replay;
            g_gpu.canvas_capture=capture_pipeline;g_gpu.canvas_replay=replay_pipeline;
        } else {
            if (capture_pipeline) at1VkComputePipelineRelease(capture_pipeline);
            if (replay_pipeline) at1VkComputePipelineRelease(replay_pipeline);
            if (capture) at1VkDescriptorSetLayoutRelease(capture);
            if (replay) at1VkDescriptorSetLayoutRelease(replay);
        }
    }
    at1VkShaderModuleRelease(module);
}

// Finite shader/attachment signatures, derived from the renderer's semantic
// states. Material numbers, fades, gates and texture replacements are values.
static void prepare_scene_pipelines() {
    raster_programs.reserve(40);
    for(const auto path:{WorldPath::none,WorldPath::field})
    for(const bool sloped:{false,true})for(const bool hardware:{false,true})
    for(const bool exact:{false,true})for(const bool write:{false,true})
    for(const bool depth:{false,true})for(const bool alpha:{false,true})
    for(const unsigned mask:{0u,7u,15u}) {
        // World always produces projected fragment depth. Read-only exact
        // tests sample R32 directly while a single color target is attached.
        if(path!=WorldPath::none && (!sloped || (exact && (write || depth || alpha))))continue;
        if(exact && hardware)continue;
        if((depth && alpha) || (alpha && !g_native_color_state))continue;
        Look look;look.ok=true;look.native_compose=true;
        look.sloped_depth=sloped;look.hardware_z=hardware;
        look.live_exact_depth=exact;look.zwrite=write;look.mask=mask;
        build_pipeline(look,depth,alpha,PipelineUse::Collect,FieldPipeline::none,path);
        if (path==WorldPath::none) {
            look.stock_level_zero=true;
            build_pipeline(look,depth,alpha,PipelineUse::Collect);
            look.stock_level_zero=false;
            for(const auto sampling:{SurfaceSampling::level_zero,SurfaceSampling::fixed_point}) {
                look.surface_sampling=sampling;
                build_pipeline(look,depth,alpha,PipelineUse::Collect);
            }
        }
    }
    if (g_native_color_state) for (const bool write:{false,true}) {
        Look solid;
        solid.solid_screen=true;
        solid.zwrite=write;
        build_pipeline(solid,false,false,PipelineUse::Collect);
    }
    if (g_native_color_state) {
        Look band;
        band.native_compose=band.captured_band=true;
        build_pipeline(band,false,false,PipelineUse::Collect);
        Look depth_sprite;
        depth_sprite.zwrite=depth_sprite.ct24_depth_sprite=depth_sprite.direct_color=true;
        build_pipeline(depth_sprite,false,false,PipelineUse::Collect);
        Look sprite;
        Look rgb;rgb.surface_rgb=true;rgb.mask=7;
        build_pipeline(rgb,false,false,PipelineUse::Collect);
        sprite.ct24_sprite=true;
        build_pipeline(sprite,false,false,PipelineUse::Collect);
        auto pair=sprite;pair.ct24_pair=true;
        build_pipeline(pair,false,false,PipelineUse::Collect);
        if (g_gpu.local_color_pl) {
            build_pipeline(sprite,false,false,PipelineUse::Collect,FieldPipeline::none,WorldPath::none,true);
            Look screen;screen.native_compose=true;
            build_pipeline(screen,false,false,PipelineUse::Collect,FieldPipeline::none,WorldPath::none,true);
            screen.stock_level_zero=true;
            build_pipeline(screen,false,false,PipelineUse::Collect,FieldPipeline::none,WorldPath::none,true);
        }
        sprite.zwrite=true;
        build_pipeline(sprite,false,false,PipelineUse::Collect);
    }
    build_pipeline(fork_alpha_look(),false,false,PipelineUse::Collect);
}
static void prepare_native_scene_pipelines() {
    if(!g_native_color_state)return;
    // Particle models use the generic World stages with the PC fragment layout.
    for(const auto path:{WorldPath::field,WorldPath::model,WorldPath::particle,WorldPath::particle_model,WorldPath::unlit_model})
    for(const bool indirect:{false,true}) {
        if(indirect && !g_gpu.world_indirect)continue;
        for(const bool stock:{false,true}) {
            pc_material::Material material;
            pc_material::CoveragePass pass;pass.color_mask=15;
            // A depth-independent pass needs neither a depth test nor an export.
            // Depth-dependent passes share the ordinary exact fragment-depth path.
            pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,indirect,false,stock);
            pass.depth_write=true;
            pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,indirect,false,stock);
            if (path==WorldPath::unlit_model && indirect && stock && g_gpu.pc_dual_source) {
                pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,true);
                if (g_gpu.paired_roster_layout) {
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,
                        true,false,PairedMaterial::ordinary);
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,
                        true,false,PairedMaterial::coverage);
                }
                if (g_gpu.paired_vertex_layout) {
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,
                        true,false,PairedMaterial::ordinary,true);
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,
                        true,false,PairedMaterial::coverage,true);
                }
            }
            if ((path==WorldPath::field || path==WorldPath::model || path==WorldPath::unlit_model) && !indirect && g_gpu.covered_field_module) {
                pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,false,true,stock);
                if (stock && path==WorldPath::unlit_model)
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,false,true,true,false,false,true);
            }
        }
    }
}

static bool init_scene(Context &ctx) {
    using namespace live;
    if (SC.on) return LV.ctx.device == ctx.device;
    auto limits=AT1_VK_LIMITS_INIT;
    if (at1VkDeviceGetLimits(ctx.device,&limits)!=At1VkStatus_Success ||
        !limits.minUniformBufferOffsetAlignment)
        return false;
    g_gpu.raster_view_alignment=std::max(4u,limits.minUniformBufferOffsetAlignment);
    LV.last_shadow=nullptr;
    LV.shadows.clear();
    release_idle_source_snapshots();
    LV.replay_scratch={}; LV.source_replay.reset();
    LV.world_sample_pose_pages={};LV.world_indirect_input_pages={};LV.world_vertex_pages={};
    LV.world_images.clear();LV.world_image_cursor={};
    LV.ctx = ctx;
    g_gpu.ctx = &LV.ctx;
    g_native_color_state=at1VkDeviceHasFeature(ctx.device,At1VkFeatureName_DynamicColorState);
    g_gpu.pc_dual_source=g_native_color_state && at1VkDeviceHasFeature(ctx.device,At1VkFeatureName_DualSourceBlending);
    // The indirect layout adds candidates, poses and cameras to the four
    // vertex storage buffers used by direct World draws. Keep the direct
    // route when those optional descriptors or their dynamic offset do not fit.
    g_gpu.world_indirect=limits.maxStorageBuffersPerShaderStage>=7 &&
        limits.maxDynamicStorageBuffersPerPipelineLayout>=1 &&
        at1VkDeviceHasFeature(ctx.device,At1VkFeatureName_IndirectFirstInstance);
    g_gpu.world_indirect_count=g_gpu.world_indirect &&
        at1VkDeviceHasFeature(ctx.device,At1VkFeatureName_MultiDrawIndirectCount);
    // Integer materials retain their own attachment layout; native materials use D32.
    if (!build_layouts(ctx)) return false;
    if (g_gpu.world_indirect) {
        auto compute=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        compute.label=sv("native world GPU visibility");
        compute.layout=g_gpu.world_indirect_compute_pl;
        compute.compute.module=g_gpu.raster_utility_module;
        compute.compute.entryPoint=sv("generate_world_indirect");
        g_gpu.world_indirect_compute=at1VkDeviceCreateComputePipeline(ctx.device,&compute);
        compute.label=sv("native world GPU command compaction");
        compute.compute.entryPoint=sv("compact_world_indirect");
        g_gpu.world_indirect_compact=at1VkDeviceCreateComputePipeline(ctx.device,&compute);
        g_gpu.world_indirect_commands=make_buffer(ctx,world_indirect_storage_bytes,
            At1VkBufferUsage_Storage|At1VkBufferUsage_Indirect|At1VkBufferUsage_Vertex|
            At1VkBufferUsage_CopySrc);
        if (!g_gpu.world_indirect_compute || !g_gpu.world_indirect_compact || !g_gpu.world_indirect_commands) return false;
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entry.binding=12;entry.buffer=g_gpu.world_indirect_commands;entry.size=world_indirect_storage_bytes;
        auto group=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        group.layout=g_gpu.world_indirect_output;group.entryCount=1;group.entries=&entry;
        g_gpu.world_indirect_output_group=memlog::new_group(ctx.device,&group);
        if (!g_gpu.world_indirect_output_group) return false;
    }
    {
        auto descriptor=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        descriptor.label=sv("native source UV value");descriptor.layout=g_gpu.world_uv_pl;
        descriptor.compute.module=g_gpu.raster_utility_module;descriptor.compute.entryPoint=sv("resolve_world_uv");
        g_gpu.world_uv_pipeline=at1VkDeviceCreateComputePipeline(ctx.device,&descriptor);
        if(!g_gpu.world_uv_pipeline)throw std::runtime_error("Cannot create native UV value pipeline");
    }
    if (!native_depth_sync.initialize(ctx.device)) return false;
    if (!native_texture_decoder.init(ctx.device,ctx.discrete_adapter)) return false;
    make_scene_canvas_pipeline(ctx);
    if (!g_gpu.scene_canvas_layout || !g_gpu.scene_canvas) return false;
    LV.dummy_buf = make_buffer(ctx, 256, At1VkBufferUsage_Storage);
    At1VkTextureDescriptor td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size = {1, 1, 1};
    td.mipLevelCount = 1;
    td.format = At1VkTextureFormat_RGBA8Unorm;
    td.usage = At1VkTextureUsage_TextureBinding | At1VkTextureUsage_StorageBinding;
    LV.dummy_tex = memlog::new_texture(ctx.device, &td);
    td.format = At1VkTextureFormat_R32Uint;
    td.usage = At1VkTextureUsage_TextureBinding;
    LV.dummy_depth = memlog::new_texture(ctx.device, &td);
    if (!(LV.dummy_buf && LV.dummy_tex && LV.dummy_depth)) return SC.on = false;

    return SC.on = true;
}


static void prepare_map_ordered_pipeline(Context &ctx) {
    const bool local=!at1VkDeviceHasOrderedFragmentInterlock(ctx.device);
    if (local && !g_gpu.covered_field_pl) return;
    auto color=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    color.visibility=At1VkShaderStage_Fragment;
    color.type=local ? At1VkDescriptor_InputAttachment : At1VkDescriptor_StorageImage;
    auto depth=color;
    depth.binding=1;
    // Ordered and roster pipelines bind the very same live color/raw descriptor.
    // Transfer this handle from roster initialization when local reads are active.
    const auto target=local && g_gpu.paired_roster_inputs ?
        std::exchange(g_gpu.paired_roster_inputs,nullptr) : make_layout(ctx,{color,depth});
    if (!target) return;

    const At1VkDescriptorSetLayout groups[]{g_gpu.world_layout,g_gpu.world_camera_layout,target};
    auto layout_desc=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;layout_desc.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t);
    layout_desc.descriptorSetLayoutCount=std::size(groups);
    layout_desc.descriptorSetLayouts=groups;
    const auto layout=at1VkDeviceCreatePipelineLayout(ctx.device,&layout_desc);
    const auto label=sv("native HiP ordered feedback");
    const auto entry=sv(local ? "fs_map_local" : "fs_map_ordered");
    const auto module=layout ? (local ? g_gpu.map_local_module :
        at1VkLoadShaderProgram(ctx.device,At1VkShaderProgram_RasterMapOrdered)) : nullptr;
    if (module) {
        auto attribute=AT1_VK_VERTEX_ATTRIBUTE_INIT;
        attribute.format=At1VkTextureFormat_R32Uint;
        auto vertex=AT1_VK_VERTEX_BUFFER_LAYOUT_INIT;
        vertex.arrayStride=sizeof(std::uint32_t);
        vertex.stepMode=At1VkVertexStepMode_Vertex;
        vertex.attributeCount=1;
        vertex.attributes=&attribute;
        auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
        fragment.module=module;
        fragment.entryPoint=entry;
        std::array colors{AT1_VK_COLOR_TARGET_STATE_INIT,AT1_VK_COLOR_TARGET_STATE_INIT};
        if (local) {
            colors[0].format=At1VkTextureFormat_RGBA8Unorm;
            colors[0].writeMask=15;
            colors[1].format=At1VkTextureFormat_R32Uint;
            colors[1].writeMask=1;
            fragment.targetCount=colors.size();fragment.targets=colors.data();
        }
        auto z=AT1_VK_DEPTH_STENCIL_STATE_INIT;
        z.format=At1VkTextureFormat_Depth32Float;
        z.depthWriteEnabled=AT1_VK_TRUE;
        z.depthCompare=At1VkCompareFunction_Always;
        auto desc=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.label=label;
        desc.layout=layout;
        desc.vertex.module=g_gpu.raster_utility_module;
        desc.vertex.bufferCount=1;
        desc.vertex.buffers=&vertex;
        desc.primitive.topology=At1VkPrimitiveTopology_TriangleList;
        desc.primitive.cullMode=At1VkCullMode_None;
        desc.primitive.frontFace=At1VkFrontFace_CCW;
        desc.depthStencil=&z;
        desc.fragment=&fragment;
        RasterParameters parameters{};parameters[3]=5;parameters[15]=unsigned(WorldPath::model);
        for (unsigned unlit=0;unlit<2;++unlit) {
            // Ordered map admission requires an ordinary three-vertex mesh
            // and one instance. Both entries retain the source HiP program.
            desc.vertex.entryPoint=sv(unlit ? "vs_world_unlit_model" : "vs_world_map_model");
            fragment.entryPoint=entry;
            auto &pipeline=unlit ? g_gpu.unlit_ordered_pipeline : g_gpu.map_ordered_pipeline;
            pipeline=raster_material(desc,parameters,PipelineUse::Program);
            if (local) {
                fragment.entryPoint=sv("fs_map_local_stock");
                auto &stock=unlit ? g_gpu.unlit_ordered_stock : g_gpu.map_ordered_stock;
                stock=raster_material(desc,parameters,PipelineUse::Program);
                if (unlit) {
                    fragment.entryPoint=sv("fs_map_local_repeat_over");
                    g_gpu.unlit_ordered_repeat_over=raster_material(desc,parameters,PipelineUse::Program);
                }
            }
        }
        const auto field_module=g_gpu.covered_field_pl ? at1VkLoadShaderProgram(ctx.device,At1VkShaderProgram_FieldSignedColor) : nullptr;
        if (field_module) {
            // The color input belongs to set 2; Field keeps its resident camera in set 1.
            colors[0].format=At1VkTextureFormat_RGBA8Unorm;colors[0].writeMask=7;
            fragment.targetCount=1;fragment.targets=colors.data();
            fragment.module=field_module;fragment.entryPoint=sv("fs_field_signed_color");
            z.depthWriteEnabled=AT1_VK_FALSE;z.depthCompare=At1VkCompareFunction_GreaterEqual;
            parameters[6]=std::bit_cast<std::uint32_t>(g_round);parameters[9]=1;
            parameters[15]=unsigned(WorldPath::field);
            desc.layout=g_gpu.covered_field_pl;desc.vertex.entryPoint=sv("vs_world");
            g_gpu.field_ordered_read_only=raster_material(desc,parameters,PipelineUse::Program);
            at1VkShaderModuleRelease(field_module);
        }
        if (!local) at1VkShaderModuleRelease(module);
    }
    if (layout) at1VkPipelineLayoutRelease(layout);
    if (!g_gpu.map_ordered_pipeline) {
        at1VkDescriptorSetLayoutRelease(target);
        return;
    }
    g_gpu.map_ordered_target_layout=target;
    g_gpu.map_ordered_local=local;
}

bool scene_init(Context &ctx) {
    live::world_uv_releases.reopen();
    if (!init_scene(ctx)) return false;
    live::surface_resampler.prepare(ctx.device);
    // Every shader/attachment program exists before source publication.
    prepare_scene_pipelines();
    prepare_native_scene_pipelines();
    compile_raster_programs();
    prepare_map_ordered_pipeline(ctx);
    {
        // Screen effects retain their ordered destination fold. Prepare
        // its fixed variants on the device owner without recording work.
        const auto start=std::chrono::steady_clock::now();
        if(!prepare_field_pipelines())return false;
        std::fprintf(stderr,"[hw-field-startup] ms=%.3f\n",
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
    live::saved_colors.clear();live::saved_depths.clear();
    if (source_replaced) live::reset_scene_binding_caches();
    scene_dialogue_retire();
    authored_scene::invalidate_layout();
    live::reset_motion_proof();
    if(source_replaced) {
        live::LV.world_resources.clear();live::LV.world_states.clear();
        live::world_geometry_pages.reset();live::world_index_streams={};
        live::LV.world_images.clear();live::LV.world_image_cursor={};
        live::world_material_buffers.clear();live::world_material_cursor={};live::world_material_device=nullptr;
        live::world_materials.reset();
        live::LV.world_sample_pose_pages={};live::LV.world_indirect_input_pages={};live::LV.world_vertex_pages={};
        live::world_parameters.reset();
        live::world_floor_polygons.reset();live::world_floor_indices.reset();live::world_identity_roster.reset();live::world_single_pose_roster.reset();
        live::world_camera_leases={};live::next_world_camera=live::last_world_camera=0;live::world_cameras.reset();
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
    if(!saved_colors.empty())admit_saved_color(resource);
    const auto it=native_targets.find(resource);
    if(it==native_targets.end())return nullptr;
    auto &bank=it->second;
    if(!bank.owned() || !bank.gen || (bank.gen->admitted_layout==authored_scene::layout.load(std::memory_order_relaxed) &&
       !bank.gen->chart_pending && bank.gen->scale!=LV.ctx.scale))return nullptr;
    if(needs_depth && (!depth_resource || !bank.depth || !bank.gen->depth_owner ||
       !bank.gen->depth || bank.gen->depth_owner->resource!=depth_resource))return nullptr;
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
    scene_dialogue_cancel();
    authored_scene::invalidate_layout();
    scene_portrait_discard(PortraitDiscard::Unsealed);
    scene_party.discard_unfinished_picture(true);
    scene_output=next;
    if(!SC.valid) {
        SC.width=width;SC.height=height;SC.logical_w=logical_w;SC.logical_h=logical_h;
        SC.widescreen=widescreen;SC.x_scale=x_scale;
    }
    SC.last_wide_source=0;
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
                      std::uint32_t height,At1VkBuffer ink_atlas) {
    auto *target = writable_scene(&original,SceneForkReason::canvas);
    if (!target) return nullptr;
    auto &g = *target;
    auto &ctx = LV.ctx;
    At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    entries[0].textureView=g.color;
    entries[1].binding=2;
    entries[1].buffer=ink_atlas ? ink_atlas : LV.dummy_buf;
    entries[1].size=AT1_VK_WHOLE_SIZE;
    auto desc = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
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
    op.canvas_atlas = entries[1].buffer;
    pointer_color_write(g,ps2::renderer::input_source_frame());
    return &op;
}

// Source recording and its later samples share these short-lived texture
// leases. A recycled tile's preceding encoders have all been handed off to
// the same queue before the new capture can overwrite its contents.
std::shared_ptr<HeldCanvasInk> canvas_ink(unsigned width,unsigned height,std::uint64_t epoch,const OutlineCapture *outline,bool &reuse) {
    auto &pool=LV.canvas_storage;
    if (pool.epoch!=epoch) {
        pool.slots.clear();
        pool.epoch=epoch;
    }
    SceneWork::CanvasStorage::Slot *available=nullptr,*best=nullptr;
    for (auto &slot:pool.slots) {
        if (outline && slot.ink && slot.ink->outline && slot.ink->outline->matches(*outline)) {
            reuse=true;
            return slot.ink;
        }
        if (!slot.ink || slot.reusable()) {
            if (!available || (!available->ink && slot.ink) ||
                (slot.ink && slot.ink->bytes()>available->ink->bytes())) available=&slot;
        }
        if (slot.reusable() && width<=slot.ink->width && height<=slot.ink->height &&
            (!best || slot.ink->bytes()<best->ink->bytes())) best=&slot;
    }
    if (best) {
        best->handed_off=false;
        best->ink->outline.reset();
        return best->ink;
    }
    if (!available) available=&pool.slots.emplace_back();
    const auto capacity=[](unsigned size) {
        const auto quantum=std::max(64u,std::bit_floor(size)/4u);
        return (size+quantum-1u)&~(quantum-1u);
    };
    const auto w=capacity(width),h=capacity(height);
    if (!w || !h) throw std::runtime_error("invalid native canvas extent");
    // A live scene owns every admitted canvas. Grow only when all suitable
    // resources are leased; completed storage is reused on the same queue.
    auto next=std::make_shared<HeldCanvasInk>();
    next->width=w;next->height=h;
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.label=sv("held canvas ink");
    desc.size={w,h,1};
    desc.mipLevelCount=1;
    desc.format=At1VkTextureFormat_RGBA8Unorm;
    desc.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_StorageBinding;
    auto &ctx=LV.ctx;
    next->texture=memlog::new_texture(ctx.device,&desc);
    if (next->texture) {
        At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].textureView=next->texture;
        auto binding=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        binding.layout=g_gpu.canvas_capture_layout;binding.entryCount=std::size(entries);binding.entries=entries;
        next->capture=memlog::new_group(ctx.device,&binding);
    }
    if (!next->capture) throw std::runtime_error("cannot allocate native canvas storage");
    *available={next,false};
    return next;
}

const HeldCanvasInk *retain_scene_canvas(const LOp &op,const SceneCanvasData &data,bool &reuse) {
    auto &gen=*op.g;
    if (!gen.motion) return nullptr;
    auto *tape=gen.motion->native.get();
    if (!op.ui_canvas || !tape || op.motion_epoch!=LV.motion_epoch || gen.motion->epoch!=op.motion_epoch ||
        !g_gpu.canvas_capture || !g_gpu.canvas_replay || !op.rect[2] || !op.rect[3])
        throw std::runtime_error("native canvas has no valid scene owner");
    const auto row=op.param/sizeof(ScenePartyParam);
    std::optional<OutlineCapture> outline;
    if (row<LV.canvas_storage.outlines.size() && row<data.rows.size() && data.rows[row][13]==9) {
        const auto &source=LV.canvas_storage.outlines[row];
        if (source.geometry) {
            outline.emplace(OutlineCapture{source.geometry,source.tint,unsigned(gen.w),unsigned(gen.h),data.rows[row],{}});
            // This lane addresses the submission arena. The immutable glyph
            // owner proves its contents independently of upload placement.
            outline->params[6]=0;
        }
    }
    auto ink=canvas_ink(op.rect[2],op.rect[3],op.motion_epoch,outline ? &*outline : nullptr,reuse);
    if (!reuse) {
        ink->content_key=op.canvas_content_key;
        ink->preserve_alpha=op.canvas_preserve_alpha;
        if (outline) {
            outline->submitted=LV.pending_capture();
            ink->outline=std::make_unique<OutlineCapture>(std::move(*outline));
        }
    }
    const auto capture=ink.get();
    if(!op.canvas_owner)throw std::runtime_error("native visual canvas has no author identity");
    tape->actions.emplace_back(OwnedScene::Canvas{std::move(ink),{op.rect[0],op.rect[1],op.rect[2],op.rect[3]},op.canvas_owner,{}});
    tape->actions_changed();
    return capture;
}

} // namespace live

SceneCanvas scene_canvas(const at1::native_ui::CanvasTarget &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset,At1VkBuffer ink_atlas) {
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

SceneCanvas scene_canvas(const at1::native_ui::CanvasTarget &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset, const ScenePartyPart *party,At1VkBuffer ink_atlas) {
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
    gen=demand_chart(*gen);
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
        return {0,0,0,0,logical_w,logical_h,wide,x,y,scale,physical_w,physical_h};
    }
    const auto width=x1-x0, height=y1-y0;
    auto *op=scene_canvas_op(*gen,x0,y0,width,height,ink_atlas);
    if (!op) return {};
    op->param=param_offset;
    ::at1::VisualContent content;
    content.add(canvas.width);content.add(canvas.height);content.add(canvas.raster_scale);
    content.add(canvas.glyph_mode);content.add(canvas.glyph_opacity);
    content.bytes(std::as_bytes(std::span(canvas.pixels())));
    if(canvas.tint!=at1::native_ui::neutral_tint)content.add(canvas.tint);
    content.bytes(std::as_bytes(std::span(canvas.glyphs)));
    content.bytes(std::as_bytes(std::span(canvas.chrome)));
    content.add(canvas.ink_opacity);content.add(canvas.ink_rgb);
    if(canvas.ink)for(const auto &glyph:canvas.ink->glyphs) {
        content.add(reinterpret_cast<std::uintptr_t>(glyph.tile.get()));
        content.add(glyph.x);content.add(glyph.y);content.add(glyph.cell_x);content.add(glyph.cell_y);
        content.add(glyph.x0);content.add(glyph.y0);content.add(glyph.x1);content.add(glyph.y1);content.add(glyph.rgba);
    }
    for(const auto &layer:canvas.ink_layers) {
        content.add(reinterpret_cast<std::uintptr_t>(layer.ink.get()));
        content.add(layer.x);content.add(layer.y);content.add(layer.rgba);
    }
    op->canvas_preserve_alpha=target.preserve_alpha;
    content.add(target.preserve_alpha);
    op->canvas_content_key=content.key();
    if (canvas.ink) {
        auto &outlines=LV.canvas_storage.outlines;
        const auto row=param_offset/sizeof(ScenePartyParam);
        if(row>=outlines.size())outlines.resize(row+1);
        outlines[row]={canvas.ink,canvas.ink_rgb | (canvas.ink_opacity<<24)};
    }
    op->canvas_owner=canvas.visual_owner;
    op->picture_layout=authored_scene::layout.load(std::memory_order_acquire);
    if(party) {
        // The native party author supplies the slot; this is not an index
        // inferred from a finished renderer composition.
        if(!op->canvas_owner)op->canvas_owner={at1::native_ui::VisualProducer::party,unsigned(party->card),0};
        op->canvas_owner.part=party->ordinal;
    }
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
    return {x0,y0,width,height,logical_w,logical_h,wide,x,y,scale,physical_w,physical_h};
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
        g.logical_w==SC.logical_w && g.logical_h==SC.logical_h && g.color;
}

static bool scene_full_ct32_backdrop(const live::Gen &g,const std::uint32_t *r,const std::uint32_t *s) {
    using namespace live;
    // Z32 ALWAYS can also omit the destination snapshot and seed exact Z.
    return s[0]==(512u|2048u) && s[6]==0x30u && SC.depth_format==0x30u && SC.depth &&
        g.depth_owner && g.depth && g.depth==g.depth_owner->texture &&
        g.depth_owner->integer &&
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
    if(!SC.on || !SC.valid || !SC.gen || !SC.gen->depth_owner || SC.selection ||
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
    auto &withdrawn=live::withdrawn_targets;
    withdrawn.clear();
    for(const auto &[color,bank]:live::native_targets)
        if(std::ranges::find(bindings,color,&SceneSurfaceBinding::color)==bindings.end())
            withdrawn.push_back(color);
    live::registered_display.reset();
    live::source_surfaces.assign(bindings.begin(),bindings.end());
    live::surface_owners.clear();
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
    std::erase(live::withdrawn_targets,binding.color);
}
void scene_surface_owner(std::uint64_t resource,std::weak_ptr<const void> owner) {
    if(owner.expired() || !live::native_targets.contains(resource))
        throw std::runtime_error("native surface lifetime is not available");
    live::surface_owners[resource]=std::move(owner);
}
void scene_display_bindings(const ::at1::display_resources::Lease &owner,
                            const std::array<SceneSurfaceBinding,2> &bindings) {
    // The immutable lease identifies both banks independently of the current
    // draw/scanout selection. Registry replacement invalidates this receipt.
    auto &registered=live::registered_display;
    if(registered==owner)return;
    for(const auto &binding:bindings) {
        scene_surface_binding(binding);
        scene_surface_owner(binding.color,owner);
    }
    registered=owner;
}
std::vector<SceneSurfaceBinding> scene_surface_bindings() {return live::source_surfaces;}

static std::pair<std::uint64_t,std::uint64_t> scene_surface_identity(const SceneBatch &b) {
    if(!b.color_resource || !b.depth_resource)
        throw std::runtime_error("Native target has no source-owned identity");
    return {b.color_resource,b.depth_resource};
}

namespace live {
static SceneOutput target_chart(const SceneSurfaceBinding &binding,unsigned color_format) {
    const auto &out=scene_output;
    const bool display=binding.display_chart && binding.width==out.logical_w &&
        color_format<=1 && binding.height<=out.logical_h;
    if(display)return {out.width,out.height,binding.width,binding.height,out.widescreen,out.x_scale};
    const auto density=out.logical_h ? double(out.height)/out.logical_h : double(LV.ctx.scale);
    return {std::max(1u,std::uint32_t(std::ceil(binding.width*density))),
            std::max(1u,std::uint32_t(std::ceil(binding.height*density))),
            binding.width,binding.height,false,::at1::camera::classic_x_scale};
}

static bool matches_chart(const Gen &g,const SceneOutput &chart) {
    return g.w==int(chart.width) && g.h==int(chart.height) && g.scale==LV.ctx.scale &&
        g.x_scale==chart.x_scale && g.widescreen==chart.widescreen;
}

static Gen *depth_producer(std::uint64_t resource,const SceneOutput &chart) {
    Gen *source=nullptr;
    const auto consider=[&](Gen *g,bool valid) {
        if(!valid || !g || !g->depth_owner || g->depth_owner->resource!=resource ||
           g->logical_w!=chart.logical_w || g->logical_h!=chart.logical_h)return;
        if(!source || (matches_chart(*g,chart) && !matches_chart(*source,chart)) ||
           (g->depth_owner==source->depth_owner && g->color_resource==g->depth_owner->last_writer_color))
            source=g;
    };
    if(SC.valid)consider(SC.gen.get(),SC.depth);
    for(auto *bank:retained_scenes())if(bank->owned())consider(bank->gen.get(),bank->depth);
    return source;
}

// A checkpoint has one saved value per color and per shared Z. Only a real
// consumer creates storage. A new color can acquire its saved Z even when
// none of the colors serialized alongside it have been requested.
static Gen *saved_depth_source(std::uint64_t resource) {
    const auto it=saved_depths.find(resource);
    if(it==saved_depths.end())return nullptr;
    const auto &v=*it->second;
    auto g=std::make_unique<Gen>();
    g->w=v.width;g->h=v.height;g->logical_w=v.logical_w;g->logical_h=v.logical_h;
    g->widescreen=v.widescreen;g->x_scale=v.x_scale;g->scale=v.scale;
    make_depth(*g);
    if(!g->depth || !g->depth_owner->integer)
        throw std::runtime_error("Cannot restore native depth resource");
    g->obsolete_extent=true; // only its shared depth allocation can survive
    g->depth_owner->resource=resource;g->depth_owner->exact_float_view=v.exact_float!=0;
    g->depth_owner->saved=it->second;
    LV.retired.reserve(LV.retired.size()+1);
    auto &op=push_op(LOp::SurfaceRestore,g.get());
    op.surface=it->second;op.surface_layout.depth=true;op.surface_layout.color=false;
    auto *result=g.get();
    LV.retired.push_back(std::move(g));
    saved_depths.erase(it);
    return result;
}

void admit_saved_color(std::uint64_t resource) {
    const auto it=saved_colors.find(resource);
    if(it==saved_colors.end())return;
    const auto &v=*it->second;
    const auto binding=std::ranges::find(source_surfaces,resource,&SceneSurfaceBinding::color);
    if(binding==source_surfaces.end())return;
    const SceneOutput saved{v.width,v.height,v.logical_w,v.logical_h,bool(v.widescreen),v.x_scale};
    auto g=make_gen(v.width,v.height,v.logical_w,v.logical_h,false);
    if(!g || !g->color)throw std::runtime_error("Cannot restore native color resource");
    LV.ops.reserve(LV.ops.size()+2);
    auto *source=depth_producer(v.depth_resource,saved);
    if(!source)source=saved_depth_source(v.depth_resource);
    if(!source)throw std::runtime_error("Native checkpoint depth has no owner");
    const bool same_z=source->w==int(v.width) && source->h==int(v.height) &&
        source->widescreen==bool(v.widescreen) && source->x_scale==v.x_scale;
    g->depth_owner=source->depth_owner;
    // A sibling may already own a newer chart. Its Z is never attached
    // to the historical-size color: demand_chart will join the live pair.
    g->depth=same_z ? source->depth : nullptr;
    g->color_resource=resource;g->widescreen=v.widescreen;g->x_scale=v.x_scale;g->scale=v.scale;
    g->surface_layout={resource,v.depth_resource,binding->color_format,binding->depth_format,
        v.logical_w,v.logical_h,v.width,v.height,v.scale,scene_x_projection(v.x_scale),true,false};
    g->chart_pending=true;
    g->saved_color=it->second;
    auto &op=push_op(LOp::SurfaceRestore,g.get());
    op.surface=it->second;
    auto &bank=native_targets.at(resource);
    bank.gen=std::move(g);bank.depth=same_z;bank.awaiting_source=bank.prepared_color=true;
    bank.color_format=binding->color_format;bank.depth_format=binding->depth_format;
    saved_colors.erase(it);
}

static void publish_chart_depth(const Gen &owner) {
    const auto mark_old=[&](Gen *g,bool &valid) {
        if(valid && g && g->depth_owner->resource==owner.depth_owner->resource && g->depth_owner!=owner.depth_owner) {
            valid=false;g->chart_pending=true;
        }
    };
    if(SC.valid)mark_old(SC.gen.get(),SC.depth);
    for(auto *bank:retained_scenes())if(bank->owned())mark_old(bank->gen.get(),bank->depth);
}

Gen *demand_chart(Gen &old) {
    const auto layout=authored_scene::layout.load(std::memory_order_relaxed);
    if(old.admitted_layout!=layout) {
        // All prior accesses are already on the tape. Cut this generation
        // immediately before its first access in the new composition.
        push_op(LOp::LayoutCut,&old);
        old.admitted_layout=layout;
        old.chart_pending=true;
    }
    if(!old.chart_pending)return &old;
    const auto binding=std::ranges::find(source_surfaces,old.color_resource,&SceneSurfaceBinding::color);
    if(binding==source_surfaces.end())return &old;
    const auto chart=target_chart(*binding,binding->color_format);
    if(!chart.width || !chart.height)return &old; // no drawable; the old bank still owns its pixels
    const bool current=SC.gen.get()==&old;
    auto &slot=native_targets.at(old.color_resource);
    auto &owner=current ? SC.gen : slot.gen;
    auto &depth_valid=current ? SC.depth : slot.depth;
    if(matches_chart(old,chart) && depth_valid) {
        old.chart_pending=false;
        return &old;
    }
    // A different display bank may already have migrated or written this
    // shared Z identity. A late color consumer cannot overwrite its result.
    auto *depth_source=depth_producer(binding->depth,chart);
    if(!depth_source)throw std::runtime_error("Native chart change has no current depth owner");
    const bool share=matches_chart(*depth_source,chart);
    const bool retain_color=matches_chart(old,chart);
    auto next=make_gen(chart.width,chart.height,old.logical_w,old.logical_h,!share,false,0,
                       retain_color ? old.color_storage : SceneColorStorage{});
    if(!next || !next->color)throw std::runtime_error("Cannot allocate native chart color");
    if(share) {next->depth_owner=depth_source->depth_owner;next->depth=next->depth_owner->texture;}
    if(!next->depth || !next->depth_owner->integer)
        throw std::runtime_error("Cannot allocate native chart depth");
    next->color_resource=old.color_resource;
    next->depth_owner->resource=binding->depth;
    if(!share)next->depth_owner->last_writer_color=next->color_resource;
    next->widescreen=chart.widescreen;next->x_scale=chart.x_scale;
    next->surface_layout={old.color_resource,binding->depth,binding->color_format,binding->depth_format,
        old.logical_w,old.logical_h,chart.width,chart.height,LV.ctx.scale,scene_x_projection(chart.x_scale),true,!share};
    LV.retired.reserve(LV.retired.size()+1);
    auto &op=push_op(LOp::SurfaceResize,next.get());
    op.src=&old;
    op.resize_depth=share ? nullptr : depth_source;
    if(retain_color) {
        // Preserve the immutable reader identity and its COW boundary.
        // Old tape entries can still name their original depth generation.
        op.surface_layout.color=false;
        next->sealed_color=old.sealed_color;
        next->sealed_color_serial=old.sealed_color_serial;
        next->checkpoint_color=old.checkpoint_color;
    }
    old.obsolete_extent=true;
    LV.retired.push_back(std::move(owner));
    owner=std::move(next);
    depth_valid=true;
    // Only the new physical plane represents this chart from here on.
    // An idle sibling keeps its color and picks up current Z on demand.
    publish_chart_depth(*owner);
    if(current) {
        SC.width=chart.width;SC.height=chart.height;SC.widescreen=chart.widescreen;SC.x_scale=chart.x_scale;
    }
    return owner.get();
}
}

static void scene_bind_target(const SceneBatch &b,live::LOp **color_init=nullptr) {
    using namespace live;
    const auto refuse=[](const char *reason) { throw std::runtime_error(std::string("Native target: ")+reason); };
    const auto [logical_w,logical_h]=scene_target_extent(b);
    const auto [color_resource,depth_resource]=scene_surface_identity(b);
    const auto binding=std::find_if(source_surfaces.begin(),source_surfaces.end(),
        [&](const auto &surface){return surface.color==color_resource;});
    if(!saved_colors.empty())admit_saved_color(color_resource);
    const auto chart=target_chart(*binding,b.color_format);
    const auto wide=chart.widescreen;
    const auto x_scale=chart.x_scale;
    if(SC.valid && SC.gen && SC.gen->color_resource==color_resource)demand_chart(*SC.gen);
    else if(auto &bank=native_targets.at(color_resource);bank.owned() && bank.gen)demand_chart(*bank.gen);
    bool same=SC.valid && SC.gen && SC.gen->color_resource==color_resource &&
        SC.gen->depth_owner->resource==depth_resource && SC.logical_w==logical_w && SC.logical_h>=logical_h &&
        SC.widescreen==wide && SC.x_scale==x_scale;
    if(same && b.trace_display_bank)
        hitch_history::mark("display-bank-current-target","graphics",b.input_source,color_resource,SC.gen->id);
    if(!same) {
        if(auto *retained=scene_retained_target(color_resource,depth_resource,true);
           retained && retained->gen->logical_w==logical_w && retained->gen->logical_h>=logical_h &&
           retained->gen->widescreen==wide && retained->gen->x_scale==x_scale) {
            if(b.trace_display_bank)
                hitch_history::mark("display-bank-retained-target","graphics",b.input_source,color_resource,retained->gen->id);
            const hitch_history::Scope resume(b.trace_display_bank ? "display-bank-resume-retained" : nullptr,
                                             "graphics",b.input_source,color_resource,retained->gen->id,
                                             std::chrono::microseconds(250));
            same=scene_resume_retained(retained);
        }
    }
    if(!same) {
        const hitch_history::Scope rebind(b.trace_display_bank ? "display-bank-rebind" : nullptr,"graphics",
                                         b.input_source,color_resource,depth_resource,std::chrono::microseconds(250));
        const auto width=chart.width,height=chart.height;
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
        auto *depth_source=depth_producer(depth_resource,chart);
        if(!depth_source && !saved_depths.empty())depth_source=saved_depth_source(depth_resource);
        const auto shared_depth=depth_source && matches_chart(*depth_source,chart) ? depth_source->depth_owner : nullptr;
        SC.valid=SC.depth=false;
        SC.gen=make_gen(SC.width,SC.height,SC.logical_w,SC.logical_h,!shared_depth,false,
                        b.trace_display_bank ? b.input_source : 0);
        if(SC.gen && shared_depth) {
            SC.gen->depth_owner=shared_depth;
            SC.gen->depth=shared_depth->texture;
        }
        if(!SC.gen || !SC.gen->color || !SC.gen->depth || !SC.gen->depth_owner ||
           !SC.gen->depth_owner->integer) {refuse("native target allocation");return;}
        SC.gen->widescreen=wide;
        SC.gen->color_resource=color_resource;
        SC.gen->depth_owner->resource=depth_resource;
        SC.gen->x_scale=x_scale;
        SC.gen->surface_layout={color_resource,depth_resource,b.color_format,b.depth_format,SC.logical_w,SC.logical_h,
            SC.width,SC.height,LV.ctx.scale,scene_x_projection(x_scale),true,true};
        // The resource owner initializes new planes. Existing color/depth
        // survive a target switch or presentation resize at this boundary.
        if(color_source) {
            auto &fork=push_op(LOp::SceneFork,SC.gen.get());
            fork.src=color_source;
            fork.fork_reason=SceneForkReason::target_rebind;
        }
        if(depth_source && !shared_depth) {
            auto &resize=push_op(LOp::SurfaceResize,SC.gen.get());
            resize.surface_layout.color=false;
            resize.resize_depth=depth_source;
            SC.gen->depth_owner->last_writer_color=color_resource;
            publish_chart_depth(*SC.gen);
        }
        if(!color_source || !depth_source) {
            if(b.initialize_surfaces) {
                auto &initialize=push_op(LOp::Draw,SC.gen.get());
                initialize.clear_color=initialize.motion_reset_color=!color_source;
                initialize.clear_depth=initialize.motion_reset_z=!depth_source;
                if(!depth_source)SC.gen->depth_owner->last_writer_color=color_resource;
                initialize.surface_layout.color=!color_source;
                initialize.surface_layout.depth=!depth_source;
                initialize.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
                if(color_init && initialize.clear_color)*color_init=&initialize;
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

void scene_clear_offscreen_rgba5551(const SceneBatch &target,std::uint32_t rgba) {
    using namespace live;
    if(!SC.on)throw std::runtime_error("Offscreen clear requires the native renderer");
    LOp *initialize=nullptr;
    scene_bind_target(target,&initialize);
    if(!initialize && !writable_scene(SC.gen.get(),SceneForkReason::raster_color))
        throw std::runtime_error("Cannot clear sealed offscreen color");
    auto &g=*SC.gen;
    pointer_color_write(g,target.input_source);
    g.surface_layout.color=true;
    g.surface_layout.depth=false;
    auto &clear=initialize ? *initialize : push_op(LOp::Draw,&g);
    // CT16 stores the high five RGB bits and the GS alpha bit in RGBA8.
    // The full offscreen viewport covers the native attachment at any density.
    clear.clear_rgba=rgba&0x80f8f8f8u;
    clear.clear_color=true;
    invalidate_surface_versions(true,false);
}

namespace {
// These Upload allocations are immutable after publication. Queue order cannot change a
// retained frame's geometry, even when the same resource ID is revised later.
template<class T>
live::SceneBuffer resident_buffer(std::span<const T> bytes,At1VkBufferUsage usage,const char *label="world material") {
    auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.label=sv(label);
    desc.size=std::max<std::size_t>(16,bytes.size_bytes());
    desc.usage=usage; desc.memory=At1VkMemory_Upload;
    auto buffer=live::SceneBuffer(memlog::new_buffer(live::LV.ctx.device,&desc),memlog::del_buffer);
    if (!buffer) throw std::runtime_error("Cannot allocate resident world resource");
    auto *mapped=at1VkBufferHostPointer(buffer.get());
    if (!mapped) throw std::runtime_error("Cannot initialize resident world resource");
    std::memset(mapped,0,desc.size);
    std::memcpy(mapped,bytes.data(),bytes.size_bytes());
    if(!at1VkBufferFlush(buffer.get(),0,desc.size))throw std::runtime_error("Cannot publish resident world resource");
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
    at1VkBufferAddRef(slice.buffer);
    auto buffer=SceneBuffer(slice.buffer,at1VkBufferRelease);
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

live::WorldDrawParameters world_uniform(const SceneWorldDraw &draw,const live::Gen &target,const live::WorldMesh &mesh,
        const live::WorldSkinPrefix *prefix=nullptr) {
    const auto &object=draw.object;
    const bool uses_prefix=prefix && prefix->storage;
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
        float((mesh.remapped_triangles ? 256u : 0u) |
              (unsigned(object.geometry->topology)<<5) | (uses_prefix ? 2u : 0u) |
              (object.space==scene_source::WorldSpace::particle ? 4u :
               object.space==scene_source::WorldSpace::world ? 1u : 0u)),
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
    state.source_count=mesh.source_count;
    if(uses_prefix)state.floor_info[2]=prefix->first_vec4;
    state.floor_info[3]=mesh.local_words;
    if (object.source.version==scene_source::qmap_version && object.space==scene_source::WorldSpace::billboard &&
        !object.program && !object.floor_plane_count) {
        constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
        if (mesh.unit_w && mesh.finite_depth_positions && std::memcmp(&state.model,&identity,sizeof identity)==0)
            state.xy_kind[2]+=8.f;
        if (mesh.uniform_rgba) {
            state.xy_kind[2]+=16.f;
            state.floor_info[2]=object.geometry->vertex(0).rgba;
        }
    }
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
    at1VkBufferAddRef(slice.buffer);
    return {slice,live::SceneBuffer(slice.buffer,[](At1VkBuffer buffer){at1VkBufferRelease(buffer);})};
}

// The source polygon is convex and gains at most one corner per plane.
live::WorldFloorClip &world_floor_clip(const live::WorldMesh &mesh,const live::WorldDrawParameters &state) {
    using namespace live;
    auto &own=mesh.floor_clip;
    if(own && own->matches(state)) return *own;

    const tail_trace::Scope measure("world-visual-floor-clip",
        tail_trace::source_frame,state.floor_info[1],state.floor_info[0]);
    FloorPolygon polygon{},next{};
    unsigned count=state.floor_info[1];
    for(unsigned i=0;i<count;++i) {
        const auto &vertex=mesh.source->vertex(i);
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
        at1VkBufferAddRef(slice.buffer);
        corners={slice,SceneBuffer(slice.buffer,at1VkBufferRelease)};
    }
    if(!own) own=std::make_unique<WorldFloorClip>();
    own->model=state.model;
    own->planes=state.floor_planes;
    own->plane_count=plane_count;
    own->count=count;
    own->polygon=std::move(corners);
    return *own;
}

// A planar panorama has one sampled rectangle for both sides of the aperture.
// Quantize its four corners once, including the authored cell boundary. A
// nearest texel can change when a projected edge rounds up by 1/16 pixel.
std::optional<live::WorldUniform> project_panorama(const live::WorldDrawParameters &state,
        const scene_source::WorldDraw &draw,const scene_source::Camera &camera,const live::WorldMesh &mesh) {
    if(!state.parameters[2] || state.floor_info[0] || !mesh.uniform_rgba || draw.program ||
       draw.space!=scene_source::WorldSpace::billboard)return {};
    auto basis=state.billboard;
    basis[3]=world_matrix_vector(camera.view,basis[3]);
    const auto chart=world_matrix_product(camera.projection,basis);
    live::WorldUniform packed=state;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const bool transformed=state.model!=identity;
    for(unsigned i=0;i<4;++i) {
        auto local=draw.geometry->vertex(i).local;
        if(transformed)local=world_matrix_vector(state.model,local);
        const auto clip=std::bit_cast<std::array<unsigned,4>>(world_matrix_vector(chart,local));
        const auto w=std::bit_cast<float>(clip[3]);
        if(!(w>=1.f && w<2147483648.f))return {};
        const auto inverse=fp::div(fp::kOne,clip[3]).value;
        auto &corner=packed.billboard[i];
        for(unsigned axis=0;axis<2;++axis) {
            const auto code=fp::to_fixed(fp::mul(clip[axis],inverse),4);
            if(code>65535u)return {};
            corner[axis]=(float(code)-state.xy_kind[axis])/16.f;
        }
        const auto depth=std::bit_cast<int>(fp::to_fixed(fp::mul(clip[2],inverse),0));
        if(depth<0 || depth>0xffffff)return {};
        corner[2]=float(depth);
        corner[3]=1.f/std::trunc(w);
    }
    const auto &[a,b,c,d]=packed.billboard;
    if(!(a[0]<b[0] && a[1]<d[1] && a[0]==d[0] && b[0]==c[0] && a[1]==b[1] && c[1]==d[1]) ||
       a[2]!=b[2] || a[2]!=c[2] || a[2]!=d[2])return {};
    const float width=state.rect[0],apron=width*.5f*(1.f/state.rect[3]-1.f);
    const bool right=state.parameters[2]==float(scene_source::PanoramaEdge::right);
    const bool extend=right ? b[0]>=width && b[0]<width+apron : a[0]<=0.f && a[0]>-apron;
    // Negative selectors carry projected native panels. -3 has no extension.
    packed.parameters[2]=extend ? -state.parameters[2] : -3.f;
    return packed;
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
    if (const auto &recent=world_camera_leases[last_world_camera]; recent.group && recent.state==state)
        return &recent;
    for (unsigned i=0;i<world_camera_leases.size();++i) {
        const auto &lease=world_camera_leases[i];
        if(lease.group && lease.state==state) { last_world_camera=i; return &lease; }
    }
    using Words=std::array<std::uint32_t,sizeof(state)/sizeof(std::uint32_t)>;
    const auto slice=world_cameras.upload(g_gpu.ctx->device,std::bit_cast<Words>(state));
    auto page=std::ranges::find_if(world_camera_leases,[&](const auto &lease) {
        return lease.group && lease.slice.buffer==slice.buffer;
    });
    auto group=page==world_camera_leases.end() ? nullptr : page->group;
    if(!group) {
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entry.binding=2;entry.buffer=slice.buffer;entry.size=sizeof(state);
        auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        desc.layout=g_gpu.world_camera_layout;desc.entryCount=1;desc.entries=&entry;
        const auto binding=memlog::new_group(g_gpu.ctx->device,&desc);
        if(!binding)return nullptr;
        group={binding,memlog::del_group};
    }
    const auto slot=next_world_camera;
    auto &lease=world_camera_leases[slot];
    lease={state,slice,std::move(group)};
    last_world_camera=slot;
    next_world_camera=(slot+1)%world_camera_leases.size();
    return &lease;
}

live::WorldModelUniform world_model_uniform(const scene_source::WorldDraw &source,
        std::optional<std::int64_t> raster_time={},live::SampledModelCamera *camera=nullptr) {
    if(!source.program)return {};
    const auto &p=*source.program;
    live::WorldModelUniform result{{p.program,1,0,0},p.camera,source.visual_normal ? *source.visual_normal : p.normal_matrix(),
        p.eye,p.fog,p.clip,p.color,p.coefficients,p.lights,p.light_color,source.visual_blend ? *source.visual_blend : p.blend()};
    if(source.visual || source.visual_updates || source.placement_visual || source.placement_updates) {
        result.camera=camera ? camera->get(source.source.camera) :
            scene_camera::multiply(source.source.camera.projection,source.source.camera.view);
        // Only the gloss programs read the camera position here. The UV
        // programs use the same authored field for their texture offset.
        if (p.program==3 || p.program==4) result.eye=source.source.camera.eye;
    }
    if(p.uv) {
        const auto value=std::dynamic_pointer_cast<const live::WorldUvResident>(p.uv->resident());
        const auto endpoint=p.uv->endpoint();
        // A captured number or an authored literal already supplies the two
        // exact vertex operands. Put them in the sampled model uniform once.
        // Vertex-produced values can depend on this sample's camera or skin.
        if (raster_time && value && value->device==live::LV.ctx.device && endpoint &&
            (!value->sampled_source || value->sampled_source->kind==scene_source::WorldUvExpression::Kind::constant)) {
            const auto &expression=value->sampled_source;
            const auto words=expression && expression->literal_animation ?
                visual_state::sample_uv_literal(expression->literal_animation,*raster_time) : *endpoint;
            result.eye[0]=scene_source::uv_endpoint::number(words[0]);
            result.eye[1]=scene_source::uv_endpoint::number(words[1]);
            result.eye[3]=0;
        } else if(value || raster_time) {
            // An unresolved expression is bound by the consuming encoder.
            result.info[2]=value ? unsigned(value->value.slice.offset/16) : 0;
            result.info[3]=0x80000000u|result.info[2];result.eye[3]=0;
        }
    }
    return result;
}

live::WorldParameters upload_world_model(const live::WorldModelUniform &state) {
    using Words=std::array<std::uint32_t,sizeof(state)/sizeof(std::uint32_t)>;
    const auto slice=live::world_models.upload(g_gpu.ctx->device,std::bit_cast<Words>(state));
    at1VkBufferAddRef(slice.buffer);
    return {slice,live::SceneBuffer(slice.buffer,[](At1VkBuffer buffer){at1VkBufferRelease(buffer);})};
}

std::shared_ptr<const live::WorldImage> resident_world_image(const SceneWorldDraw &draw) {
    using namespace live;
    const auto &source=draw.replacement;
    if(!source)return {};
    const SceneWork::WorldImageKey key{reinterpret_cast<std::uintptr_t>(source.image.get()),source.descriptor,
        source.image->format==3 && replacement_requires_exact_alpha(draw.setup.data())};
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
        const std::shared_ptr<const scene_source::WorldGeometry> &source,WorldMeshPack &&packed,
        const live::SceneBuffer &storage,std::uint32_t first_word) {
    using namespace live;
    auto mesh=std::make_shared<WorldMesh>();
    static_cast<WorldMeshTraits &>(*mesh)=packed.traits;
    mesh->source=source;
    mesh->line_clip=WorldLineClip(*source);
    mesh->storage=storage;
    mesh->local_words=first_word;
    mesh->count=packed.vertex_count();
    mesh->rigid_ordinals=std::move(packed).take_rigid_ordinals();
    const auto pattern=world_index_pattern(source->topology);
    auto &stream=world_index_streams[static_cast<unsigned>(pattern)];
    if (mesh->count>stream.capacity) {
        const auto capacity=std::bit_ceil(mesh->count);
        std::vector<std::uint32_t> indices(capacity);
        for (unsigned i=0;i<capacity;++i) indices[i]=world_source_index(pattern,i);
        stream.buffer=resident_buffer(std::span<const std::uint32_t>(indices),At1VkBufferUsage_Vertex,"world topology indices");
        stream.capacity=capacity;
    }
    mesh->indices=stream.buffer;
    return mesh;
}

std::shared_ptr<const live::WorldMesh> resident_mesh(
        const std::shared_ptr<const scene_source::WorldGeometry> &geometry) {
    using namespace live;
    if(!geometry || !scene_source::valid_lease(*geometry))
        throw std::runtime_error("Invalid resident World geometry lease");
    const tail_trace::Scope prepare("world-mesh-prepare",tail_trace::source_frame+1,geometry->count);
    WorldMeshPack packed(*geometry);
    world_geometry_pages.make_room(LV.ctx.device,packed.size());
    const auto reservation=world_geometry_pages.reserve(packed.size());
    packed.pack(reservation.words);
    return retain_world_mesh(geometry,std::move(packed),reservation.storage,reservation.first_word);
}
}

void scene_world_uv_prepare(std::shared_ptr<scene_source::WorldUvValue> value) {
    if(!value)throw std::runtime_error("Missing native UV value");
    live::push_op(live::LOp::WorldUv,nullptr).world_uv=std::move(value);
}

void scene_world_retire_range(std::uint32_t begin,std::uint32_t bytes,scene_source::VisualTime retired) {
    const auto end=std::uint64_t(begin)+bytes;
    if(retired.epoch && retired.time_ns>=0) {
        const auto retire=[&](live::OwnedScene::World &world) {
            const auto &source=world.object->source.object;
            const auto resource=std::uint32_t(source.resource),instance=std::uint32_t(source.instance);
            if(!((resource>=begin && std::uint64_t(resource)<end) ||
                 (instance>=begin && std::uint64_t(instance)<end)))return;
            if(!world.lifetime)world.initialize_lifetime();
            auto &life=*world.lifetime;
            if(life.epoch && life.epoch!=retired.epoch)return;
            life.retire(retired.time_ns,true);
        };
        for(auto &[key,entry]:live::LV.visual_roster)retire(entry.world);
        // A birth and death can both reach the renderer before the next
        // selected surface publication. Stamp that admission slot as well.
        for(const auto &scene:live::LV.visual_compositions)
            for(auto &action:scene->actions)
                if(auto *world=std::get_if<live::OwnedScene::World>(&action))retire(*world);
    }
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

void scene_world_draw(SceneWorldDraw draw) {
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
    // Acquire the ordered source before binding or writing the target. A draw
    // sampling its own surface must keep the previous color generation.
    auto surface=scene_read_color(draw.texture_surface);
    if (draw.texture_surface && !surface) throw std::runtime_error("World source surface is unavailable");
    SceneBatch target{};
    target.width=draw.width;target.height=draw.height;
    target.color_format=setup[3];target.depth_format=setup[6];
    target.maxy=int(setup[11]>>16); target.frame=object.frame;
    target.color_resource=draw.color_resource;target.depth_resource=draw.depth_resource;
    scene_bind_target(target);
    const auto projection=scene_x_projection(SC.x_scale);
    const std::array<std::uint32_t,4> chart{SC.width,SC.height,SC.logical_w,SC.logical_h};
    std::array<std::uint32_t,4> scissor{};
    if (known_setup && previous->second.scissor_chart==chart &&
        previous->second.material_projection==projection) {
        scissor=previous->second.scissor;
    } else scene_physical_scissor(setup,scissor.data());
    // An empty draw must not detach or invalidate the attachment it never writes.
    if (!scissor[2] || !scissor[3]) {skipped("empty_scissor");return;}
    // A depth-only motion recipe can become a new source endpoint.
    // Explicit native surface readers retain the color through their last use.
    const auto fork_reason=access.color ? SceneForkReason::world_color : SceneForkReason::world_motion_depth;
    if ((access.color || (surface && surface.color==SC.gen->color)) && !writable_scene(SC.gen.get(),fork_reason))
        throw std::runtime_error("World target lease allocation failed");
    SC.gen->requires_visual_scene=true;
    SC.gen->surface_layout.color=access.color; SC.gen->surface_layout.depth=access.depth;
    const auto mesh=LV.world_resources.get({object.lifetime,object.resource,object.geometry->variant},object.geometry,
        [&] { return resident_mesh(object.geometry); },
        [](const auto &prior,const auto &next){return prior.equivalent_ordered_vertices(next);});
    auto &parameters=previous==LV.world_states.end() ? LV.world_states.try_emplace(instance_key).first->second : previous->second;
    parameters.resource=object.resource;
    const bool same_image=[&] {
        if(!parameters.material)return false;
        const auto &image=parameters.material->replacement;
        return draw.replacement ? image && image->source==draw.replacement &&
            image->exact_alpha==(draw.replacement.image->format==3 && replacement_requires_exact_alpha(setup)) : !image;
    }();
    const auto surface_projection=surface ? scene_x_projection(surface.x_scale) : 0u;
    const auto same_surface_chart=[&] {
        if (!parameters.material) return false;
        const auto &words=parameters.material->setup;
        return bool(words[41]&4096u)==bool(surface) &&
            (!surface || (words[44]==surface.logical_w && words[45]==surface.logical_h &&
                          words[46]==surface_projection && words[47]==surface.color_format));
    }();
    const bool same_material=known_setup && same_image && same_surface_chart && parameters.material->native_image==draw.native_image &&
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
        if (g_native_color_state && !words[51] && look.native_compose && setup[3]<=1 && !(setup[0]&128u)) {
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
        if (!draw.replacement && !words[52]) words[53]=words[54]=0;
        if(surface) {
            words[41]|=4096u;
            words[44]=surface.logical_w;words[45]=surface.logical_h;
            words[46]=surface_projection;words[47]=surface.color_format;
            words[52]=0; // Rendered surfaces own level zero.
        } else if(object.atlas_cell && !draw.mipmaps[0]) {
            const auto &cell=*object.atlas_cell;
            std::uint32_t bounds{};
            // Only the author-certified U cell is bounded; V keeps its sampler.
            if(native_sprite_sampling::atlas_u_bounds(words.data(),{cell[0],cell[1],cell[2],cell[3]},bounds))
                native_sprite_sampling::apply_atlas_u(words.data(),bounds);
        }
        if (!surface && object.geometry->topology==scene_source::WorldTopology::rectangle && (setup[0]&(2u|16u))==(2u|16u)) {
            const auto &a=object.geometry->vertex(0).uv,&b=object.geometry->vertex(1).uv;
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
            if (draw.native_image && !surface && !draw.replacement && !words[52] && (words[0]&2u))
                stock_triangle_address(words);
        }
        std::optional<std::array<unsigned,4>> atlas_taps;
        const bool qmap=(object.resource&0xff00000000000000ull)==scene_source::field_qmap_resource &&
            object.source.version==scene_source::qmap_version &&
            (object.source.kind==scene_source::qmap_rectangle || object.source.kind==scene_source::qmap_quad);
        if (draw.native_image && draw.native_image->palette && !draw.replacement &&
            (qmap || object.atlas_cell) && object.geometry->count<=4 && !object.program &&
            !object.floor_plane_count) {
            const auto &first=object.geometry->vertex(0).uv;
            std::array<float,4> uv{first[0],first[1],first[0],first[1]};
            for (unsigned i=0;i<object.geometry->count;++i) {
                const auto vertex=object.geometry->vertex(i);
                for (unsigned axis=0;axis<2;++axis) {
                    uv[axis]=std::min(uv[axis],vertex.uv[axis]);
                    uv[axis+2]=std::max(uv[axis+2],vertex.uv[axis]);
                }
            }
            std::array<unsigned,4> taps{};
            if (native_sprite_sampling::atlas_opacity_taps(words.data(),uv,taps)) atlas_taps=taps;
        }
        const auto raster=pc_material::decode(words.data());
        std::optional<qmap_alpha_support::Chart> qmap_chart;
        const auto &mesh_shape=*object.geometry;
        const bool billboard_chart=(mesh_shape.topology==scene_source::WorldTopology::rectangle && mesh_shape.count==2) ||
            (mesh_shape.topology==scene_source::WorldTopology::strip && mesh_shape.count==4);
        if(qmap && billboard_chart && draw.native_image &&
           draw.native_image->levels==1 && draw.native_image->palette && !draw.replacement &&
           !object.program && !object.floor_plane_count &&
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
                material->visual_plans.variants[0].material=pc_material::compile(material->authored);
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
    instance->mesh=mesh; instance->material=parameters.material;
    instance->skin_prefix=object.program && object.program->program==5 ?
        mesh->skin_at(LV.ctx.device,*object.geometry) : nullptr;
    instance->sampled_surface=std::move(surface);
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
    if(object.program) {
        instance->program_state=world_model_uniform(object);
        // A queued native UV dependency resolves before this node is encoded.
        // Its final numeric lease participates in the original uniform key;
        // do not upload an intermediate unbound model state first.
        if(!object.program->uv && (!parameters.program_uniform || parameters.program_state!=instance->program_state)) {
            parameters.program_state=instance->program_state;
            parameters.program_uniform=upload_world_model(parameters.program_state);
        }
        instance->program_uniform=object.program->uv ? WorldParameters{} : parameters.program_uniform;
    } else {
        if(instance->source.object.program)instance->program_state={};
        if(!field_model_parameters)field_model_parameters=upload_world_model({});
        instance->program_uniform=field_model_parameters;
    }
    parameters.scissor_chart=chart;
    parameters.scissor=scissor;
    instance->scissor=scissor;
    auto &op=push_op(LOp::World,SC.gen.get());
    op.world=instance;
    op.surface_layout.color=access.color; op.surface_layout.depth=access.depth;
    invalidate_surface_versions(access.color,access.depth);
    if (access.color) pointer_color_write(*op.g,object.frame);
    op.motion_marked=op.motion_owner_written=true;
    op.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
    op.g->last_motion_op=LV.ops.size();
    if (access.color && (object.resource&0xff00000000000000ull)==scene_source::field_qmap_resource &&
        object.source.version==scene_source::qmap_version)
        op.g->encounter_field=object.source.camera.generation;
    instance->source=std::move(draw);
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
    const bool color_fork=effects.color || auxiliary_fork;
    const auto fork_reason=effects.color ? SceneForkReason::raster_color :
        auxiliary_fork ? SceneForkReason::raster_auxiliary : SceneForkReason::raster_motion_depth;
    if(color_fork && !writable_scene(SC.gen.get(),fork_reason,b.trace_display_bank ? b.input_source : 0)) {
        refuse("sealed color allocation");return;
    }
    if (effects.color) pointer_color_write(*SC.gen,b.input_source);
    const bool detach_backdrop=backdrop && LV.ops.size()!=fork_at;
    SC.gen->surface_layout.color=effects.color;
    SC.gen->surface_layout.depth=effects.depth;
    const auto full_clear=[&](const std::uint32_t *r,const std::uint32_t *s,const Look &l) {
        const auto color_mask=b.color_format==1 ? 7u : 15u;
        return !l.native_compose && (r[1]&3u)==1 && !(s[0]&(2u|4u|8u|64u)) && l.ztest==0 &&
            !(s[7]&(2u<<28)) && l.mask==color_mask && !(s[10]&65535u) && !(s[11]&65535u) &&
            (s[10]>>16)>=SC.logical_w-1 && (s[11]>>16)>=SC.logical_h-1 &&
            f(r[4])<=0 && f(r[5])<=0 && f(r[4])+f(r[6])>=SC.logical_w && f(r[5])+f(r[7])>=SC.logical_h;
    };
    bool opened=false,pending_depth=false,wrote_depth=false;
    const std::uint32_t first=0;
    const auto v0 = LV.vertices.size(), s0 = LV.setups.size(), r0 = LV.runs.size(), o0 = LV.ops.size();
    const auto fail = [&](const char *why) {
        LV.vertices.resize(v0); LV.setups.resize(s0); LV.material_sources.resize(s0/kHwSetup);
        LV.runs.resize(r0); LV.ops.resize(o0);
        refuse(why);
    };
    std::size_t pending = r0, extendible_bank_end=0;
    bool pending_backdrop = false, pending_color_overwrite=false, pending_rgb_overwrite=false;
    std::size_t backdrop_at=~std::size_t(0);
    const auto emit = [&](bool snapshot, Gen *bank = nullptr,
                          const ::at1::display_resources::RasterBand &capture={}) {
        if (pending == LV.runs.size()) return;
        LOp &o = push_op(LOp::Draw, SC.gen.get());
        o.destination_snapshot=std::any_of(LV.runs.begin()+pending,LV.runs.end(),
            [](const Run &run) {
                const auto si=LV.vertices[run.first_vertex].si&0x3fffffffu;
                return run.look.native_compose &&
                    (scene_copy_exact_depth(run.look) || !LV.setups[std::size_t(si)*kHwSetup+51]);
            });
        o.clear = opened;
        o.surface_layout.depth=pending_depth || opened;
        wrote_depth|=o.surface_layout.depth;
        pending_depth=false;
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
        // The logical band is decoded to its own attachment before this
        // draw. A physical-grid draw samples the capture texture directly.
        if(band && (!band.valid() || !*band.raster ||
           (band.grid==::at1::display_resources::RasterGrid::physical && band.raster->color==SC.gen->color) ||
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
        std::array<std::uint32_t,kSetupWords> resolved;
        const bool resolved_alpha=resolve_screen_alpha(r,material.raster,resolved);
        if (resolved_alpha) s=resolved.data();
        if (resolved_alpha || s != last_classified_setup) {
            const auto &replacement=material.replacement;
            if(replacement && ((s[0]&2u)==0 || !scene_replacement_payload(replacement)))
                return fail("replacement image bounds or format");
            classified = classify(s, decodable_of(s));
            last_classified_setup = resolved_alpha ? nullptr : s;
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
        // A named surface supplies the source texel separately, including
        // the frozen source of a self-read. The color equation and write mask
        // decide independently whether the old destination color is needed.
        const bool ordinary_color=plain_material ||
            (ordinary && !b.wide_only && charted_source && !l.scene_rgba8);
        const bool flat_source_z=(triangle && f(r[25])==0.f && f(r[26])==0.f) || primitive_kind==1;
        const bool compare_candidate=plain_material && l.native_compose && l.ztest && flat_source_z;
        const bool flat_z32=compare_candidate && s[6]==PSMZ32 && s[23]==~0u && r[24]<0xffffffu;
        // A depth writer must already output sample_depth explicitly. A
        // read-only compare may use it without altering any stored Z.
        const bool narrow_format=((s[6]==PSMZ16 || s[6]==PSMZ16S) && s[23]==0xffffu) ||
            (s[6]==PSMZ24 && s[23]==0xffffffu);
        const bool flat_narrow=compare_candidate && narrow_format && (l.sloped_depth || !l.zwrite);
        // No color output can affect Z; DATE is the only destination
        // color test that remains when every channel is masked.
        bool depth_snapshot_only=ordinary_color && l.native_compose && !l.mask && !(s[0]&128u);
        const auto modes=s[7];
        const auto a=(modes>>12)&3u,b_op=(modes>>14)&3u,c=(modes>>16)&3u,d=(modes>>18)&3u;
        // Every vertex of an untextured rectangle uses the second endpoint's
        // alpha. The ordinary source-over equation reduces to Cs at 0x80.
        const bool unit_source_over=primitive_kind==1 && !(s[0]&2u) && (r[13]>>24)==128u &&
            ((modes>>12)&0x3ffu)==0x44u;
        const bool source_rgb=!(s[0]&8u) || unit_source_over ||
            (a<3u && b_op<3u && c<3u && d==0u && (a==b_op || (c==2u && (s[9]&255u)==0u)));
        if (g_native_color_state && ordinary_color && l.native_compose && !(s[0]&128u) && source_rgb) {
            // FB_ONLY writes RGBA on either outcome. KEEP and ZB_ONLY discard
            // failed color. Only conditional RGB_ONLY needs the previous alpha.
            const auto test=(s[0]&64u) ? modes&7u : 1u;
            const bool rgb_only=test!=1 && ((modes>>4)&3u)==3;
            const bool ct32=s[3]==0u && !(s[0]&65536u) &&
                (!rgb_only || test==0 || (s[4]>>24)==255u);
            if (ct32 && rgb_only && test==0) l.mask&=7u;
            const bool ct24=s[3]==1u;
            if (ct32 || ct24) {
                unsigned channels=0;
                bool whole_bytes=true;
                for (unsigned i=0;i<(ct32 ? 4u : 3u);++i) {
                    const auto lane=(s[4]>>(i*8))&255u;
                    whole_bytes &= lane==0u || lane==255u;
                    if (!lane) channels|=1u<<i;
                }
                if (whole_bytes) { l.mask &= channels; depth_snapshot_only=true; }
            } else if (s[3]==2u || s[3]==10u) {
                // Both packed color formats retain only these mask bits.
                // RGB_ONLY may preserve the packed alpha bit, and DIMX
                // currently uses the snapshot extent as its physical chart.
                const bool keep_alpha=(s[0]&64u) && (modes&7u)!=1u && (modes&0x30u)==0x30u;
                if (!(s[4]&0x80f8f8f8u) && !keep_alpha && !(s[0]&65536u))
                    depth_snapshot_only=true;
            }
        }
        const unsigned attachment_color=ordinary_color && (triangle || primitive_kind==1)
            ? native_attachment_blend(s,l) : 0;
        // Flat byte fills carry their finished color and exact depth on the
        // primitive. Channel masks, write enables and eligible depth tests
        // remain native attachment state. A comparison requiring old R32
        // still runs the general fragment shader.
        l.solid_screen=g_native_color_state && plain_material && depth_snapshot_only && s[3]<=1 &&
            !(s[0]&(2u|4u|8u|128u|1024u)) && ((modes>>28)&3u)<2 &&
            (!(s[0]&64u) || (modes&7u)<=1) && !split_draws(l) && l.sloped_depth && flat_source_z &&
            (primitive_kind==1 || (triangle && r[12]==r[13] && r[12]==r[14]));
        depth_snapshot_only |= attachment_color!=0;
        // Integer color composition is not itself a read dependency. The
        // attachment mask above can eliminate old RGBA while ZTST=ALWAYS needs
        // no exact-depth snapshot. Do not split their render pass with an
        // empty Copy operation; their ordered writes stay in the attachment.
        const bool copy_destination = l.gs_source_over || (l.native_compose && !backdrop_draw &&
            (!depth_snapshot_only || scene_copy_exact_depth(l)));
        const bool snapshot = feedback || copy_destination;
        if (bank_copy) emit(false); // unlike self feedback, no copy needed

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
            s[3]==1u && !(s[4]&0xffffffu) && ((s[7]>>12)&0xffu)==0x44u && !l.zwrite;
        const bool portrait_material=portrait_source_over || (!l.native_compose && !(s[0]&8u));
        const auto dx = portrait && portrait_material && SC.widescreen && SC.x_scale<::at1::camera::classic_x_scale &&
            SC.logical_w==640 && !feedback && !bank_copy && !full_surface &&
            scene_full_x_scissor(s[10]) && (r[1]&255u)==1 && f(r[6])>0 && f(r[7])>0 &&
            std::isfinite(f(r[4])+f(r[6])) && std::isfinite(f(r[5])+f(r[7]))
            ? portrait_shift(portrait->source.family,SC.gen->logical_w,SC.gen->x_scale) : 0.f;
        PortraitPiece shifted;

        std::size_t first_snapshot{};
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
            emit(false); // all earlier draws must execute before the snapshot
            first_snapshot=LV.ops.size();
            if (feedback) {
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
        auto si=static_cast<std::uint32_t>(LV.setups.size()/kHwSetup);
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
        if (band && band.grid==::at1::display_resources::RasterGrid::physical) {
            w[41]=4194304u;
            w[44]=band.top;
            w[45]=band.padding;
            w[46]=scene_x_projection(band.raster->x_scale);
            w[47]=band.raster->scale;
        } else if (charted_source && !physical_bank_copy) {
            w[41]=4096u;
            if(surface_source && scene_surface_only_source(s,r,*native_source,mipmapped,
                surface_cell_centers ? &surface_cells : nullptr, feedback ? LV.ops[first_snapshot].rect : nullptr))w[41]|=kSurfaceOnlySource;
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
        // An unmodulated RGB copy between CT24 surfaces observes neither
        // alpha nor depth. The source chart has already excluded wrapping,
        // alternate mip levels and texture replacement.
        constexpr unsigned surface_sprite_flags=1u|2u|16u|32u|512u|2048u|8192u|16384u|32768u;
        l.surface_rgb=g_native_color_state && charted_source && primitive_kind==1 && s[3]==PSMCT24 && s[14]==PSMCT24 &&
            (s[0]&(2u|16u))==(2u|16u) && !(s[0]&~surface_sprite_flags) &&
            !l.zwrite && !l.ztest && !l.native_compose && !l.blend && l.mask==7u &&
            !((modes>>20)&3u) && (modes>>28)<2 && (r[13]&0xffffffu)==0x808080u &&
            !w[52] && (physical_bank_copy || ((s[0]&16384u) && (w[41]&kSurfaceOnlySource)));
        // CT24 fades and decoded HUD sprites share the same exact color
        // equation and flat Z. Only a textured sprite needs fixed UVs.
        constexpr unsigned blend_flags=8u|512u|2048u|8192u;
        const unsigned texture_flags=(s[0]&2u) ? (2u|16u) : 0u;
        constexpr unsigned sprite_charts=4u|32u|64u|1024u|8192u|16384u;
        const auto sprite_modes=modes&0xf0ffffffu; // wrap modes stay material inputs
        const bool ct24_over_sprite=g_native_color_state && ordinary && primitive_kind==1 && plain_material &&
            l.native_compose && !l.sloped_depth && !l.ztest && l.mask==7 &&
            s[3]==PSMCT24 && !s[4] && !w[40] && !(w[41]&~sprite_charts) && !w[52] &&
            (s[0]&~(32u|16384u|32768u))==(blend_flags|texture_flags) &&
            ((sprite_modes==0x44100u && !w[51]) || (sprite_modes==0x48100u && w[51]==3u));
        l.ct24_sprite=ct24_over_sprite && !l.zwrite;
        // A flat untextured fade still writes Z at zero opacity. Keep its
        // ordered destination read and export both depth representations.
        l.ct24_depth_sprite=ct24_over_sprite && l.zwrite && !texture_flags && !w[51];
        const bool material_af=!feedback && scene_material_af(s,r,rgba8);
        l.captured_band=g_native_color_state && bool(band) && w[41]==4194304u && !w[52];
        l.stock_level_zero=screen_uses_decoded_level_zero(w,l.scene_rgba8,material_af);
        // These charts already select a native framebuffer sample, including
        // the GS addressing for taps outside its physical aperture.
        if (!l.scene_rgba8 && !w[52] && (w[41]==8u || (w[41]&~kSurfaceOnlySource)==4096u)) {
            // Fixed UV point samples cannot use either projective coordinates
            // or neighboring taps in the selected native-surface program.
            l.surface_sampling=(w[0]&(16u|16384u))==16u ?
                SurfaceSampling::fixed_point : SurfaceSampling::level_zero;
        }
        if (!pipelines_ok(l)) return fail("pipeline unavailable");
        // A run can own consecutive triangles that sample the same external
        // capture and use exactly one compiled setup. Extend the published
        // operation in place: a resolve, restore, or other intervening command
        // changes its ordinal and must never be reordered across these reads.
        const bool external_triangles=bank_copy && ordinary && !b.wide_only && triangle &&
            !snapshot && !band && !split_draws(l) && !l.native_compose &&
            bank_copy->color && bank_copy->color!=SC.gen->color &&
            bank_copy->color_resource!=SC.gen->color_resource;
        const bool extend=external_triangles && extendible_bank_end && extendible_bank_end==LV.ops.size() &&
            LV.ops.back().after==LV.at && LV.ops.back().src==bank_copy && LV.runs.back().look==l &&
            std::memcmp(LV.runs.back().scissor,sc,sizeof sc)==0 &&
            std::memcmp(w,w-kHwSetup,kHwSetup*sizeof(*w))==0;
        if (extend) {
            --si;
            w-=kHwSetup;
            LV.setups.resize(LV.setups.size()-kHwSetup);
            LV.material_sources.pop_back();
        } else if (LV.runs.size() == pending || !(LV.runs.back().look == l) ||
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
                (material_af ? kMaterialAf : 0u),l.sloped_depth);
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
        const auto discard_primitive=[&] {
            // Only snapshots emitted for this primitive follow first_snapshot.
            // A culled self-read must not materialize the preceding scene.
            if (snapshot) LV.ops.resize(first_snapshot);
            LV.vertices.resize(vertex_begin);
            if (!extend) {
                LV.runs.pop_back();
                LV.setups.resize(std::size_t(si)*kHwSetup);
                LV.material_sources.resize(si);
            }
        };
        if (LV.vertices.size()==vertex_begin) {
            discard_primitive();
            continue;
        }
        if (SC.x_scale!=::at1::camera::classic_x_scale && !full_surface) {
            for (auto at=vertex_begin; at<LV.vertices.size(); ++at) LV.vertices[at].x=scene_project_x(LV.vertices[at].x);
        }
        if ((feedback || bank_copy) && primitive_kind==1 && !scene_feedback_target_edges(vertex_begin,r,full_surface)) {
            discard_primitive();
            continue;
        }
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
                discard_primitive();
                continue;
            }
            // Publication follows the preceding ordered draws and optional
            // frozen source, but precedes this draw. Each required plane uses
            // the same physical rectangle at the unchanged destination origin.
            if (copy_destination) {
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
                LV.runs.back().flat_z_compare_mask=finite ? flat_z32 ? ~0u : flat_narrow ? s[23] : 0u : 0u;
                LV.runs.back().flat_zero_depth=finite && compare_candidate && l.ztest==1 && r[24]==0;
                // Re-emitting a previous plane from this copy is legal only
                // with one physical sample owner per shape, not discrete cells
                // or effect geometry expanded into an arbitrary triangle list.
                if (l.two_pass && finite && !l.pabe_pass && !l.alpha_two &&
                    copy.copy_color && copy.copy_exact_depth &&
                    ((triangle && LV.vertices.size()-vertex_begin==3) ||
                     (primitive_kind==1 && LV.vertices.size()-vertex_begin==6)))
                    LV.runs.back().snapshot_afail=(s[7]>>4)&3u;
                copy.snapshot_shape = fixed_placement && (triangle || primitive_kind==1);
                if (capture_snapshot_gate) {
                    // Batch portraits, batch party, wide-only, feedback, bank,
                    // replacement, this portrait, this party.
                    const unsigned gate=unsigned(!b.portraits.empty()) | (unsigned(!b.party.empty())<<1) |
                        (unsigned(b.wide_only)<<2) | (unsigned(feedback)<<3) | (unsigned(bank_copy!=nullptr)<<4) |
                        (unsigned(l.scene_rgba8)<<5) | (unsigned(portrait!=nullptr)<<6) |
                        (unsigned(part!=nullptr)<<7);
                    copy.snapshot_probe=static_cast<std::uint16_t>(primitive_kind | (gate<<2));
                }
                if (!empty) std::copy_n(rect,4,copy.rect);
            }
        }
        Run &run = LV.runs.back();
        if (!extend) pending_depth|=LV.vertices.size()>vertex_begin && run.look.zwrite;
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
            SC.gen->pointer_author.reset();SC.gen->pointer_roster={};pointer_recorded.reset();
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
            (r[1]&255u)==1 && !b.wide_only && !l.zwrite &&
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
                full_surface && !l.ztest && !split_draws(l) &&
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
        const bool motion_seed=!backdrop_draw && full_surface && primitive_kind==1 &&
            !feedback && !bank_copy &&
            (s[3]==0u || s[3]==1u) && !s[4] && s[6]==SC.depth_format && SC.depth &&
            s[0]==(512u|2048u) && (s[7]&((3u<<28)|(3u<<8)))==(1u<<8) && l.zwrite && !l.ztest;
        // A solid rect has one constant GS RGBA, irrespective of IIP. ABE
        // does not gate depth. It replaces RGB iff its actual equation is
        // (Cs-Cd)*As/128+Cd and this sprite has As==128 (TME/fog/tests off).
        const bool solid=ordinary && full_surface && primitive_kind==1 &&
            !feedback && !bank_copy && !l.ztest &&
            (s[3]==0u || s[3]==1u) && !(s[0]&(2u|4u|64u|128u|1024u|4096u|65536u)) &&
            !(s[7]&(3u<<28));
        const unsigned color_mask=s[3]==1u ? 7u : 15u, bits=s[3]==1u ? 0xffffffu : ~0u;
        const bool replaces_rgb=!(s[0]&8u) ||
            (((s[7]>>12)&255u)==0x44u && (r[13]>>24)==128u && (s[0]&2048u));
        const bool motion_solid=solid;
        const bool motion_reset_color=motion_solid && replaces_rgb && (l.mask&color_mask)==color_mask && !(s[4]&bits);
        const bool solid_depth=solid && l.zwrite && SC.depth && s[6]==SC.depth_format && (s[7]&(3u<<8))==(1u<<8);
        const bool motion_reset_z=solid_depth;
        // A logical full rectangle extends over the entire physical plane
        // only on this chart. The emitted run must also cover the matching
        // physical scissor and execute the ordinary unconditional Z write.
        const bool full_exact_depth_write=solid_depth && SC.x_scale==1.f && LV.vertices.size()==vertex_begin+6 &&
            !sc[0] && !sc[1] && sc[2]==SC.width && sc[3]==SC.height;
        emit(feedback,bank_copy,band); // source and destination bindings have independent ownership
        extendible_bank_end=external_triangles ? LV.ops.size() : 0;
        if (feedback && (w[41]&kSurfaceOnlySource) && !copy_destination && primitive_kind==1)
            scene_sprite_destination(r,full_surface,sc,LV.ops.back().rect,0);
        if (snapshot) {
            // Admission emits at most the frozen source and destination copy
            // for this draw. Other readers have their own ordered operations.
            const auto draw=LV.ops.size()-1;
            for (auto i=first_snapshot;i<draw;++i)
                LV.ops[i].snapshot_consumer_distance=static_cast<std::uint8_t>(draw-i);
        }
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
    if (LV.runs.size()!=r0)invalidate_surface_versions(effects.color,wrote_depth);
    if (wrote_depth)publish_shared_depth();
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
    const Gen *color_owner=nullptr;
    const auto compatible=[&](const Gen *g) {
        if (!g || !d.color_resource || g->color_resource!=d.color_resource) return false;
        color_owner=g;
        return g->color && d.width==g->logical_w && d.height==g->logical_h;
    };
    if(!saved_colors.empty())admit_saved_color(d.color_resource);
    DeferredScene *bank=nullptr;
    const bool current=SC.valid && compatible(SC.gen.get());
    if(!current) for(auto *candidate:retained_scenes()) {
        if(candidate->owned() && compatible(candidate->gen.get())) {
            bank=candidate;break;
        }
    }
    SC.selection=current ? demand_chart(*SC.gen) : bank ? demand_chart(*bank->gen) : nullptr;
    SC.scanning_current=current;
    SC.selecting_waiting_bank=bank && bank->awaiting_source;
    SC.non_movie_source=non_movie_source;
    SC.selection_allows_motion=non_movie_source || d.classic_projected_scene;
    SC.boundary=d.source_frame;
    SC.wide_scanout=SC.selection && SC.selection->widescreen;
    SC.classic_scanout=SC.selection && !SC.selection->widescreen;
    SC.selection_allows_pointer=non_movie_source || (SC.classic_scanout && d.classic_ui_source);
    if(bank) {bank->boundary=d.source_frame;bank->awaiting_source=false;bank->non_movie_source=non_movie_source;}
    ScenePicture picture{};
    if(SC.selection) {
        picture={static_cast<std::uint32_t>(SC.selection->w),static_cast<std::uint32_t>(SC.selection->h),
            current ? SC.triangles : bank->triangles,current ? SC.rgba8_draws : bank->rgba8_draws,
            current ? SC.sprites : bank->sprites,current ? SC.canvases : bank->canvases};
    }
    const auto *owner=SC.selection ? SC.selection : color_owner;
    if(owner) {
        picture.generation=owner->id;
        picture.owner_width=owner->logical_w;picture.owner_height=owner->logical_h;
    }
    using Selection=ScenePicture::Selection;
    if(SC.selection) picture.selection=current ? Selection::current : Selection::retained;
    else if(owner) {
        if(!owner->color) picture.selection=Selection::no_image;
        else if(owner->logical_w!=d.width || owner->logical_h!=d.height) picture.selection=Selection::logical_extent;
        else picture.selection=Selection::no_chart;
    }
    if(audit && !SC.selection) std::copy_n(SC.culprit,6,picture.detail);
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
    if (!ticket.source || !ticket.serial || !ticket.slot || !SC.on || !SC.valid || !SC.gen)return false;
    demand_chart(*SC.gen);
    if (!SC.widescreen || SC.x_scale!=ticket.x_scale || SC.logical_w!=at1::ui_coordinates::source::width ||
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
        if (!same_bank(op) || op.clear || op.clear_color || op.clear_depth || op.backdrop ||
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
            if (has_snapshot || count==canvases.size() || op.param%sizeof(ScenePartyParam) ||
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
            if (!edit)return {};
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

void scene_finish_hud(const at1::hud_source::FrameRoster &hud,bool wide) {
    using namespace live;
    const auto epoch=at1::hud_source::epoch.load(std::memory_order_acquire);
    const auto &t=hud.party.ticket;
    if (wide && hud.party.count && t.epoch==epoch && t.frame==hud.frame)
        scene_party_finish({t.invocation,t.frame,t.epoch,t.display},hud.party.count);
    if (!hud.pointer || hud.pointer->ticket.packet_epoch!=epoch ||
        hud.pointer->ticket.identity.source!=hud.frame) return;

    // The draw bank can be selected for the first time several sources later.
    // Pin its action proof with the original paint, independently of EE progress.
    const auto bind=[&](Gen *gen) {
        if (gen && (gen->pointer_roster.source==hud.frame || gen->dialogue_paint.source==hud.frame))
            gen->pointer_author=hud.pointer;
    };
    bind(SC.gen.get());
    for (auto *bank:retained_scenes()) bind(bank->gen.get());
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
    op.source_live_bank=SC.scanning_current || SC.selecting_waiting_bank;
    if (op.motion_epoch) {
        bool depth_owned=SC.scanning_current && SC.depth;
        if (!SC.scanning_current) for (const auto *bank:retained_scenes())
            if (bank->owned() && bank->gen.get()==SC.selection) { depth_owned=bank->depth; break; }
        if (!SC.selection_allows_motion || !depth_owned) op.motion_epoch=0;
    }
}

namespace {
live::Gen *surface_generation(std::uint64_t resource,bool consume=true) {
    using namespace live;
    if(!resource)return nullptr;
    if(consume && !saved_colors.empty())admit_saved_color(resource);
    if(SC.valid && SC.gen && SC.gen->color_resource==resource)return SC.gen.get();
    for(const auto *bank:retained_scenes())
        if(bank->owned() && bank->gen && bank->gen->color_resource==resource)return bank->gen.get();
    return nullptr;
}
std::shared_ptr<const void> color_lease(live::Gen &generation) {
    auto owner=generation.sealed_color.lock();
    if (!owner) {
        owner=std::shared_ptr<At1VkTextureImpl>(at1VkTextureAddRef(generation.color),at1VkTextureRelease);
        generation.sealed_color=owner;
    }
    // An untouched back bank can outlive every reader. Its pixel identity
    // survives that gap even though the next reader needs a fresh lease.
    static std::uint64_t serial{};
    if (!generation.sealed_color_serial) generation.sealed_color_serial=++serial;
    return owner;
}
}

void scene_surface_rgb24(std::uint64_t resource,unsigned width,unsigned height,
                         std::shared_ptr<const std::vector<std::uint32_t>> pixels,bool surround,
                         ::at1::display_resources::RasterLease raster,::at1::display_resources::RasterGrid grid) {
    using namespace live;
    auto *generation=surface_generation(resource);
    if(!generation || width!=generation->logical_w || height!=generation->logical_h ||
       (raster ? (pixels || !*raster || raster->logical_w!=width || raster->logical_h!=height) :
        (!pixels || pixels->size()!=std::uint64_t(width)*height)))
        throw std::invalid_argument("Native RGB upload requires the complete owned surface");
    generation=demand_chart(*generation);
    LV.ops.reserve(LV.ops.size()+2);
    generation=writable_scene(generation,SceneForkReason::rgb24);
    if(!generation)throw std::runtime_error("Cannot preserve native RGB surface lease");
    auto &op=push_op(LOp::SurfaceRgb24,generation);
    op.rgb24=std::move(pixels);
    op.surface_layout.logical_w=width;op.surface_layout.logical_h=height;
    op.rgb24_raster=std::move(raster);
    op.rgb24_surround=surround;
    op.rgb24_grid=grid;
    op.surface_layout.color=true;op.surface_layout.depth=false;
    generation->motion.reset();generation->motion_refusal="native-rgb24-write";
    generation->published_scene.reset();generation->requires_visual_scene=false;
    generation->last_motion_op=0;generation->motion_clean_color={};
    generation->encounter_field=0;generation->portrait_paint={};
    pointer_color_revoke(*generation);
    if(SC.gen.get()==generation) {
        SC.prepared_back_bank=false;
        invalidate_surface_versions(true,false);
    } else for(auto *bank:retained_scenes())
        if(bank->gen.get()==generation) {bank->prepared_color=false;break;}
}

static void queue_visual_read(live::Gen &g,bool depth=false) {
    using namespace live;
    // Admission takes an immutable color lease. Once every preceding op has
    // been encoded, a clean image already contains the requested version.
    if(LV.cursor==LV.ops.size() && !g.visual_dirty && (!depth || !g.depth_owner || g.depth_owner->pending_banks.empty()))return;
    // All reads of this generation before its next operation see the same
    // ordered image. Only the first needs to put a materialization on tape.
    const auto at=g.visual_read_op;
    if (at<LV.cursor || at>=LV.ops.size() || LV.ops[at].kind!=LOp::VisualResolve || LV.ops[at].g!=&g ||
        (depth && at+1!=LV.ops.size())) {
        push_op(LOp::VisualResolve,&g);
        g.visual_read_op=LV.ops.size()-1;
    }
    LV.ops[g.visual_read_op].read_shared_depth|=depth;
}

static SceneColorRead ordered_color_read(live::Gen &bank,bool depth) {
    queue_visual_read(bank,depth);
    return {bank.color,color_lease(bank),bank.color_resource,bank.id,
        std::uint32_t(bank.w),std::uint32_t(bank.h),bank.logical_w,bank.logical_h,
        bank.scale,bank.x_scale,bank.surface_layout.color_format,bank.sealed_color_serial};
}

SceneColorRead scene_read_color(std::uint64_t resource) {
    auto *bank=surface_generation(resource);
    if (!bank || !bank->color) return {};
    return ordered_color_read(*live::demand_chart(*bank),false);
}

SceneSurfaceRead scene_read_surface(std::uint64_t resource) {
    auto *bank=surface_generation(resource);
    if (!bank || !bank->color || !bank->depth_owner || !bank->depth_owner->resource) return {};
    bank=live::demand_chart(*bank);
    const auto &depth=bank->depth_owner;
    return {ordered_color_read(*bank,true),depth->integer,depth->texture,depth,depth->resource,
        depth->exact_float_view,bank->widescreen};
}

SceneCheckpointPlanes scene_checkpoint_planes(const SceneSurfaceRead &surface) {
    SceneCheckpointPlanes result;
    auto *g=surface_generation(surface.color.resource,false);
    if(!g || g->id!=surface.color.generation || g->color!=surface.color.color ||
       g->depth_owner!=surface.depth_owner)return result;
    if(!g->visual_dirty)result.planes[0]=g->checkpoint_color;
    const auto &z=*surface.depth_owner;
    result.raster_depth=z.pending_banks.empty() && z.raster_supplies_integer();
    if(z.pending_banks.empty() && (!z.integer_pending() || result.raster_depth)) {
        result.planes[1]=z.checkpoint_z[0];
        result.planes[2]=z.checkpoint_z[1];
    }
    result.exact_float=z.exact_float_view;
    return result;
}

void scene_publish_checkpoint_planes(const SceneSurfaceRead &surface,const SceneCheckpointPlanes &value) {
    auto *g=surface_generation(surface.color.resource,false);
    if(!g || g->id!=surface.color.generation || g->color!=surface.color.color ||
       g->depth_owner!=surface.depth_owner || g->visual_dirty)return;
    const auto pixels=std::size_t(surface.color.width)*surface.color.height;
    if(value.planes[0] && value.planes[0].pixels.size()==pixels)
        g->checkpoint_color=value.planes[0];
    auto &z=*surface.depth_owner;
    if(z.pending_banks.empty() && value.exact_float==z.exact_float_view &&
       ((value.raster_depth && z.raster_supplies_integer()) ||
        (!z.integer_pending() && value.planes[1] && value.planes[1].pixels.size()==pixels)) &&
       value.planes[2] && value.planes[2].pixels.size()==pixels) {
        z.checkpoint_z={value.planes[1],value.planes[2]};
    }
}

bool SceneSurfaceRead::export_depth(At1VkEncoder encoder) const {
    depth_owner->ensure_integer(encoder,color.width,color.height,depth);
    return depth_owner->exact_float_view;
}

namespace live {
void restore_saved_planes(At1VkEncoder encoder,Gen &g,bool color,bool depth) {
    if(color && g.saved_color) {
        const auto &v=*g.saved_color;
        surface_resampler.restore(LV.ctx.device,encoder,{g.color,nullptr,nullptr},
            v.width,v.height,v.color,{},{});
        g.saved_color.reset();
        LV.encoded_work=true;
    }
    if(depth && g.depth_owner->saved) {
        auto &z=*g.depth_owner;
        const auto &v=*z.saved;
        const bool raster=v.integer.empty();
        surface_resampler.restore(LV.ctx.device,encoder,{nullptr,raster ? nullptr : z.integer,z.texture},
            v.width,v.height,{},v.integer,v.depth);
        z.exact_float_view=v.exact_float!=0;
        z.authority=raster ? DepthAuthority::raster : DepthAuthority::paired;
        z.reset_dirty_integer();
        const auto bound=raster ? 0xffffffu : std::ranges::max(v.integer);
        z.z16_range=bound<=0xffffu;z.z24_range=bound<=0xffffffu;
        z.saved.reset();
        LV.encoded_work=true;
    }
}
}
void scene_export_depth(At1VkEncoder encoder,std::uint64_t resource) {
    auto *selected=surface_generation(resource);
    if (!selected || !selected->depth_owner || !selected->depth_owner->resource)
        throw std::runtime_error("Native surface depth export has no published owner");
    live::restore_saved_planes(encoder,*selected,true,true);
    live::materialize_visual_surface(encoder,*selected,true);
    live::materialize_shared_depth(encoder,*selected->depth_owner);
    selected->depth_owner->ensure_integer(encoder,unsigned(selected->w),unsigned(selected->h));
}

SceneSavedSurface scene_saved_surface(std::uint64_t resource) {
    using namespace live;
    const auto color=saved_colors.find(resource);
    if(color==saved_colors.end())return {};
    const auto depth=saved_depths.find(color->second->depth_resource);
    // Admission of any sibling consumes the saved depth owner. Never use
    // a historical checkpoint Z when a live writer may have replaced it.
    if(depth==saved_depths.end())return {};
    const auto &c=*color->second;
    const auto &z=*depth->second;
    if(c.width!=z.width || c.height!=z.height)return {};
    return {color->second,depth->second};
}

// Older checkpoints and direct imports may describe independently supplied
// planes. Grant the exact-grid proof only for the samples being restored.
static bool checkpoint_has_exact_float(const SceneSurfaceValue &value) {
    if (!value.exact_float || value.depth.empty()) return false;
    if (!value.integer.empty()) {
        return std::ranges::equal(value.integer,value.depth,[](std::uint32_t raw,std::uint32_t bits) {
            return float(std::min(raw,0xffffffu))/16777216.f==std::bit_cast<float>(bits);
        });
    }
    return std::ranges::all_of(value.depth,[](std::uint32_t bits) {
        const float scaled=std::bit_cast<float>(bits)*16777216.f;
        return scaled>=0.f && scaled<=16777215.f && scaled==std::trunc(scaled);
    });
}

void scene_restore_surface_values(std::vector<SceneSurfaceValue> values) {
    using namespace live;
    scene_reset(true);
    if(SC.gen)LV.retired.push_back(std::move(SC.gen));
    for(auto *bank:retained_scenes())if(bank->gen)LV.retired.push_back(std::move(bank->gen));
    native_targets.clear();withdrawn_targets.clear();
    for(const auto &binding:source_surfaces)if(binding.color)native_targets.try_emplace(binding.color);
    for(auto &value:values) {
        const auto binding=std::ranges::find(source_surfaces,value.color_resource,&SceneSurfaceBinding::color);
        if(binding==source_surfaces.end() || binding->depth!=value.depth_resource)
            throw std::runtime_error("native surface snapshot has no published owner");
        // Older checkpoints repeated shared Z for each bank. Drop that legacy
        // payload once the first owner has retained its validated planes.
        auto saved=std::make_shared<SceneSurfaceValue>(std::move(value));
        if(saved_depths.try_emplace(saved->depth_resource,saved).second) {
            saved->exact_float=checkpoint_has_exact_float(*saved);
        } else {
            std::vector<std::uint32_t>{}.swap(saved->integer);
            std::vector<std::uint32_t>{}.swap(saved->depth);
        }
        saved_colors.emplace(saved->color_resource,std::move(saved));
    }
}

SceneTexture scene_seal_texture(SceneTextureDestination destination, void *context) {
    using namespace live;
    auto *selected = SC.selection;
    const auto fail=[&](const char *reason) {
        char detail[288];
        std::snprintf(detail,sizeof detail,"Native scanout seal: %s (frame=%llu target=%llu color=%llu extent=%dx%d)",
            reason,static_cast<unsigned long long>(SC.boundary),static_cast<unsigned long long>(selected?selected->id:0),
            static_cast<unsigned long long>(selected?selected->color_resource:0),selected?selected->w:0,selected?selected->h:0);
        throw std::logic_error(detail);
    };
    if (!selected) fail("no selected target");
    if (!selected->id) fail("missing target generation");
    if (!selected->color) fail("selected target has no color image");
    auto owner=color_lease(*selected);
    if (!owner) fail("cannot retain selected color image");
    // No partially published party/portrait seal if the tape cannot grow.
    LV.ops.reserve(LV.ops.size()+1);
    LV.sealed_colors.reserve(LV.sealed_colors.size()+1);
    if (destination && !destination(selected->color, context)) return {};
    const auto side=scene_dialogue_selected();
    // The selected bank owns input geometry. Complete its potentially
    // allocating projection before appending the seal to the ordered tape.
    // A retained, unwritten color keeps this exact immutable source payload.
    if (!selected->pointer_geometry && SC.selection_allows_pointer) {
        const auto frame=side ? side.source : selected->pointer_roster.source;
        const auto &source=selected->pointer_author;
        const bool balloon=source && side && source->dialogue_serial==side.serial && source->dialogue_slot==side.slot;
        if (source && source->ticket.identity.source==frame &&
            source->ticket.packet_epoch==at1::hud_source::epoch.load(std::memory_order_acquire) &&
            (balloon || selected->pointer_roster.complete(*source)))
            selected->pointer_geometry=at1::presented_geometry::project(source,selected->id,selected->x_scale,balloon?side.dx:0);
    }
    scene_seal_selection();
    LV.sealed_colors.push_back(owner);
    selected->sealed_color=owner;
    return {selected->color,std::move(owner),selected->id,
        static_cast<std::uint32_t>(selected->w),static_cast<std::uint32_t>(selected->h),
        SC.non_movie_source && selected->requires_visual_scene,
        selected->encounter_field,side,SC.selection_allows_pointer?selected->pointer_geometry:desktop_input::GeometryReceipt{},
        selected->sealed_color_serial};
}

std::uint64_t scene_encounter_field(std::uint64_t resource) {
    if(const auto *g=surface_generation(resource,false))return g->encounter_field;
    return 0;
}

void scene_position(std::uint32_t commands) { live::LV.at = commands; }

SceneAttachment scene_attachment(std::uint32_t logical_w,std::uint32_t logical_h,std::uint64_t color,std::uint64_t depth) {
    using namespace live;
    if (!SC.on || !SC.valid || !SC.gen || SC.selection || LV.prepared || LV.cursor)return {};
    // The logical chart does not change during native chart demand. Reject
    // an incompatible writer without touching the old color/depth owners.
    if ((color || depth) && (SC.gen->color_resource!=color || !SC.gen->depth_owner || SC.gen->depth_owner->resource!=depth))return {};
    if ((logical_w || logical_h) && (logical_w!=SC.logical_w || logical_h!=SC.logical_h))return {};
    demand_chart(*SC.gen);
    if (!SC.depth || !SC.gen->color || !SC.gen->depth)return {};
    if (!writable_scene(SC.gen.get(),SceneForkReason::authored)) return {};
    return {SC.gen->color, SC.gen->depth, SC.gen->id,
            SC.width, SC.height, SC.logical_w, SC.logical_h, SC.x_scale};
}

SceneAttachment scene_attachment_for_color(std::uint64_t resource) {
    if(!resource || !live::SC.gen || live::SC.gen->color_resource!=resource)return {};
    return scene_attachment();
}


void scene_visual_reset() noexcept { live::reset_motion_proof(); }

void scene_visual_audit(std::uint64_t picture) noexcept { live::LV.motion_audit=picture; }

void scene_close_visual_roster(std::int64_t game_ns) {
    using namespace live;
    if (!LV.visual_roster_revision || LV.visual_roster_end) return;
    // A complete physical-only source replaces the independent composition
    // at its authored time. Keep both histories for earlier sample requests.
    LV.visual_roster_end=game_ns;
    LV.closed_roster_revision=LV.visual_roster_revision;
    for (auto &[key,entry]:LV.visual_roster)
        entry.world.lifetime->retire(game_ns,false);
    for (auto &[key,entry]:LV.canvas_roster)
        entry.canvas.events=OwnedScene::canvas_event(entry.canvas.events,{},{},game_ns);
}

std::optional<VisualPublication> take_visual_scene(std::uint64_t picture,std::uint64_t layout,std::int64_t game_ns) {
    if(game_ns<0)throw std::invalid_argument("Visual publication requires authored game time");
    auto &sealed=live::LV.sealed_motion;
    if (!sealed || !picture || !layout || sealed->picture!=picture || sealed->layout!=layout) return {};
    // A physical receipt has no deferred events or scene to mutate.
    if (!sealed->scene) return std::exchange(sealed,std::nullopt);
    // Admission has sole mutation authority until this first publication.
    // Repeated selection of an already published owner never rewrites it.
    auto &scene=const_cast<live::OwnedScene &>(static_cast<const live::OwnedScene &>(*sealed->scene));
    if (!scene.picture) scene.picture=picture;
    if(!scene.events_published) {
        if(!sealed->fixed_sample_ns)scene.publish_events(game_ns);
        else if(!scene.fixed_lifetimes) {
            // Bind even unregistered physical actions before a reader gets the
            // tape. A later range retirement updates only their atomic boundary.
            for(auto &action:scene.actions)
                if(auto *world=std::get_if<live::OwnedScene::World>(&action))world->initialize_lifetime(true);
            scene.fixed_lifetimes=true;
        }
    }
    // Retirements may insert time-dependent owners in a newly sealed Screen.
    sealed->source_pixels_current &= scene.geometry_current;
    if (!scene.geometry_current) sealed->source_recording.reset();
    // Geometry, pipelines and immutable uploads belong to this source seal.
    // A physical reader and a visual sample may now inspect it simultaneously.
    scene.prepare_source();
    // Frozen Screen operations can prove equivalence across sample times
    // only when the complete tape starts at its own clear. A materialized
    // seed can contain pixels from an independently authored scene time.
    sealed->source_pixels_sample_invariant=scene.geometry->raster_only && !scene.seed;
    if (sealed->fixed_sample_ns) {
        if (!scene.fixed_publication) {
            auto snapshot=live::acquire_composition();
            snapshot->capture_fixed(scene);
            scene.fixed_publication=std::move(snapshot);
        }
        sealed->scene=scene.fixed_publication;
    }
    return std::exchange(sealed,std::nullopt);
}


bool scene_accepts_authored(std::uint64_t generation) noexcept {
    using namespace live;
    // The writer must already hold an attachment from scene_attachment().
    // Checking a stale generation or an invalid frontier must not acquire a
    // different chart, fork its color, or invalidate another writer's seal.
    return generation && SC.on && SC.valid && SC.gen && !SC.selection &&
        !LV.prepared && !LV.cursor && SC.depth && SC.gen->color && SC.gen->depth &&
        SC.gen->id==generation && SC.gen->sealed_color.expired() &&
        SC.gen->admitted_layout==authored_scene::layout.load(std::memory_order_relaxed) &&
        (LV.ops.empty() || LV.ops.back().after<=LV.at);
}

bool scene_append(std::uint64_t generation, std::shared_ptr<const void> owned, RecordSceneWork record,
                  SceneDepthAccess depth,const ::at1::effect_author::Group *recipe,
                  std::shared_ptr<const ::at1::vulkan_scene::EffectRenderer::Recording> resident) {
    using namespace live;
    const bool typed=bool(resident) && !owned && !record;
    const bool callback=!resident && bool(owned) && record;
    if ((!typed && !callback) || !scene_accepts_authored(generation)) return false;
    // Let the tape grow geometrically; reserving just one extra slot on
    // every append can repeatedly copy the full tape. Commit both entries
    // or undo the owned entry if tape insertion fails.
    const auto index=LV.authored.size();
    SceneWork::AuthoredWork entry{std::move(owned),record,{},0,{}};
    entry.resident=std::move(resident);
    // Typed effects retain the group consumed by their visual owner. There
    // is no optional capture that may disappear under allocation pressure.
    bool motion_draw=false;
    if(typed && (!recipe || recipe->surfaces.empty() || recipe->passes.empty()))
        throw std::invalid_argument("Authored visual work has no owner group");
    if (recipe && !recipe->surfaces.empty() && !recipe->passes.empty()) {
        namespace author=::at1::effect_author;
        const auto clear=std::holds_alternative<author::Clear>(recipe->passes.front());
        const auto draws=std::span(recipe->passes).subspan(clear ? 1 : 0);
        motion_draw=!draws.empty() && std::ranges::all_of(draws,[](const auto &p) {
            if (const auto *mesh=std::get_if<author::MeshDraw>(&p)) return motion_draw_identity(*mesh);
            if (const auto *quad=std::get_if<author::ImageQuad>(&p)) return motion_draw_identity(*quad);
            return false;
        });
        motion_draw |= entry.resident && entry.resident->source_owner() && entry.resident->source_lifetime();
        entry.motion=entry.resident ? entry.resident->authored_group() : nullptr;
        if(!entry.motion)entry.motion=std::make_shared<const author::Group>(*recipe);
        entry.motion_layout=authored_scene::layout.load(std::memory_order_acquire);
    }
    try {
        LV.authored.push_back(std::move(entry));
        auto &op=push_op(LOp::Authored,SC.gen.get());
        // A temporary read between acquire and append may issue a new seal
        // serial even after its lease is released. Only the committed write
        // invalidates that exact version.
        op.g->sealed_color_serial=0;
        op.g->requires_visual_scene |= typed;
        op.param=static_cast<std::uint32_t>(index);
        op.surface_layout.depth=depth==SceneDepthAccess::may_write;
        invalidate_surface_versions(true,op.surface_layout.depth);
        pointer_color_write(*op.g,ps2::renderer::input_source_frame());
        op.motion_marked=motion_draw && bool(LV.authored.back().motion);
        op.motion_owner_written=op.motion_marked || (recipe && std::ranges::any_of(recipe->passes,[](const auto &pass) {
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
        throw;
    }
    return true;
}

bool scene_pending() { return live::SC.on && live::LV.cursor < live::LV.ops.size(); }
bool scene_needs_encoder() noexcept { return live::LV.cursor<live::LV.device_work_end; }
bool scene_has_logical_prefix(std::uint32_t upto) noexcept {
    using namespace live;
    return scene_before(upto) && logical_source_step(std::span(LV.ops).subspan(LV.cursor),upto);
}
bool scene_encoded_work() noexcept { return live::LV.encoded_work; }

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
    if (!at1::hud_source::enabled.load(std::memory_order_relaxed) ||
        g.ticket.epoch!=at1::hud_source::epoch.load(std::memory_order_acquire) ||
        !at1::window_ui::same_display(g.ticket.display,at1::window_ui::display())) return;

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
            if (!owns(op,LOp::SceneCanvas) || op.param%sizeof(ScenePartyParam) ||
                op.param/sizeof(ScenePartyParam)>=params.size()) return;
            const auto &p=params[op.param/sizeof(ScenePartyParam)];
            if (p[11]!=g.target.color_format || (p[13]!=0 && p[13]!=8) ||
                p[17]!=source::width || p[18]!=source::height || p[23]!=scene_x_projection(x_scale) || p[24]!=0 || p[27]!=1 ||
                p[19]!=op.rect[0] || p[20]!=op.rect[1] || p[21]!=op.rect[2] || p[22]!=op.rect[3] ||
                p[25]!=unsigned(r.left/u) || p[26]!=unsigned(r.top/u) ||
                p[4]!=unsigned((r.right-r.left)/u) || p[5]!=unsigned((r.bottom-r.top)/u)) return;
            const auto x=scene_canvas_x(r.left/u+dx,unsigned((r.right-r.left)/u),g.width,x_scale);
            if (!x) return;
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
    if(!LV.prepared) {LV.encoded_work=false;LV.source_raster_uploaded=false;}
    LV.prepared=true;
    if(!LV.vertices.empty() || !LV.setups.empty() || scene_pending()) {
        scene_portrait_close(true);
        scene_commit_party(true,params);
    }
}

// Only explicit native-resource draws consume the source raster buffers.
// A visual publication keeps its own persistent geometry and never uploads
// an unused second copy of every source vertex or material row.
static void ensure_source_raster_upload() {
    using namespace live;
    if(LV.source_raster_uploaded)return;
    LV.source_raster_uploaded=true;
    Context &c = *g_gpu.ctx;
    const auto grow = [&](At1VkBuffer &buf, std::uint64_t &cap, std::uint64_t need, At1VkBufferUsage usage) {
        if (need <= cap && buf) return false;
        if (buf) memlog::del_buffer(buf);
        cap = std::max<std::uint64_t>(std::max<std::uint64_t>(cap * 2, 1u << 16), need);
        buf = make_buffer(c, cap, usage);
        return true;
    };
    const auto setup_words=LV.setups.size();
    const std::uint64_t vb=LV.vertices.size()*sizeof(Vtx);
    grow(LV.vbuf,LV.vcap,vb,At1VkBufferUsage_Vertex | At1VkBufferUsage_CopyDst);
    LV.raster_setup_bytes=setup_words*sizeof(std::uint32_t);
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
    const bool changed=grow(LV.sbuf,LV.scap,sb,At1VkBufferUsage_Storage | At1VkBufferUsage_Uniform | At1VkBufferUsage_CopyDst);
    if (changed) ++LV.render_gen;
    if (g_memlog) memlog::S.upload_bytes += vb + sb, memlog::S.sub_upload += vb + sb;
    if (vb) at1VkUploadBuffer(c.device,LV.vbuf,0,LV.vertices.data(),vb);
    if (sb) at1VkUploadBuffer(c.device,LV.sbuf,0,LV.setups.data(),sb);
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

struct FieldBatch {
    scene_snapshot_batch::Rect bounds{};
    std::uint64_t sample_count{};
    FieldMetadataBinding metadata;
    const live::LOp *first{};
    At1VkDescriptorSet live_inputs{};
    At1VkTexture input_color{},input_depth{},input_raster{};
    bool bind_live(At1VkTexture color,At1VkTexture depth,At1VkTexture raster) {
        if (live_inputs && color==input_color && depth==input_depth && raster==input_raster) return true;
        if (live_inputs) memlog::del_group(std::exchange(live_inputs,nullptr));
        live_inputs=create_field_inputs(color,depth,raster);
        input_color=color; input_depth=depth;input_raster=raster;
        return live_inputs!=nullptr;
    }
    void reset() {
        metadata.reset(); first=nullptr; bounds={}; sample_count=0;
    }
    ~FieldBatch() { reset(); if (live_inputs) memlog::del_group(live_inputs); }
};


// One command-state owner per native render pass, shared by source and
// retained scene execution. A new pass starts with no inherited state.
class NativePassCommands {
    At1VkRenderPass pass_{};
    At1VkRenderDrawState state_{};
    bool clip_set_{}, constant_set_{};
public:
    explicit NativePassCommands(At1VkRenderPass pass=nullptr) : pass_(pass) {}
    NativePassCommands(const NativePassCommands &)=delete;
    void reset(At1VkRenderPass pass=nullptr) {
        // The encoder retains applied handles through its submission fence.
        pass_=pass;state_={};clip_set_=constant_set_=false;
    }
    void pipeline(At1VkRenderPipeline value) {
        if (state_.pipeline==value) return;
        state_.pipeline=value;
        state_.setPipeline=true;
    }
    void binding(unsigned slot,At1VkDescriptorSet group,const std::uint32_t *dynamic=nullptr,unsigned count=1) {
        auto &previous=state_.sets[slot];
        count=dynamic ? std::min(2u,count) : 0u;
        if (previous.set==group && previous.offsetCount==count &&
            (!count || std::equal(dynamic,dynamic+count,previous.offsets))) return;
        previous.set=group;
        previous.offsetCount=count;
        if (count) std::copy_n(dynamic,count,previous.offsets);
        state_.setMask|=1u<<slot;
    }
    void vertices(unsigned slot,At1VkBuffer buffer,std::uint64_t offset=0,std::uint64_t size=AT1_VK_WHOLE_SIZE) {
        auto &previous=state_.streams[slot];
        if (previous.buffer==buffer && previous.offset==offset && previous.size==size) return;
        previous={buffer,offset,size};
        state_.vertexMask|=1u<<slot;
    }
    void scissor(std::uint32_t x,std::uint32_t y,std::uint32_t w,std::uint32_t h) {
        const std::array value{x,y,w,h};
        if (clip_set_ && std::equal(value.begin(),value.end(),state_.scissor)) return;
        std::ranges::copy(value,state_.scissor);
        clip_set_=true;state_.setScissor=true;
    }
    void scissor(const std::uint32_t *s) { scissor(s[0],s[1],s[2],s[3]); }
    void blend(double value) {
        if (constant_set_ && state_.blend.r==value) return;
        state_.blend={value,value,value,value};
        constant_set_=true;state_.setBlend=true;
    }
    void draw(std::uint32_t count,std::uint32_t first,std::uint32_t instance=0,std::uint32_t instances=1) {
        draw_trace::direct_draw();
        at1VkRenderPassDrawWithState(pass_,&state_,count,instances,first,instance);
        state_.setPipeline=state_.setBlend=state_.setScissor=false;
        state_.setMask=state_.vertexMask=0;
    }
    void draw_indirect(At1VkBuffer arguments,std::uint64_t offset,unsigned draw_capacity,std::uint64_t count_offset,
                       unsigned candidates) {
        draw_trace::indirect_call(candidates,draw_capacity,g_gpu.world_indirect_count);
        if (g_gpu.world_indirect_count)
            at1VkRenderPassDrawIndirectCountWithState(pass_,&state_,arguments,offset,arguments,count_offset,draw_capacity);
        else
            at1VkRenderPassDrawIndirectWithState(pass_,&state_,arguments,offset,draw_capacity);
        state_.setPipeline=state_.setBlend=state_.setScissor=false;
        state_.setMask=state_.vertexMask=0;
    }
};

struct OrderedFieldDraw {
    const std::uint32_t *scissor{};
    std::uint32_t vertices{}, first{};
    At1VkDescriptorSet material{};
};

// Gathering reads material textures and writes disjoint fragment records.
// A batch with authoritative D32 also rejects fragments below its initial Z16.
template<class At>
void record_field_gather(At1VkEncoder enc,unsigned width,unsigned height,At1VkDescriptorSet metadata,
                         std::uint32_t metadata_offset,At1VkDescriptorSet inputs,bool raster_depth,
                         At1VkBuffer vertices,unsigned count,At at) {
    const auto *offset=g_gpu.field_dynamic_meta ? &metadata_offset : nullptr;
    auto rd=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    rd.label=sv("native field gather");
    rd.fieldSamples=g_gpu.field_samples;
    rd.renderArea[2]=width;
    rd.renderArea[3]=height;
    const auto pass=memlog::begin_render(enc,&rd);
    NativePassCommands commands(pass);
    commands.vertices(0,vertices);
    commands.pipeline(raster_depth ? g_gpu.field_gather_d32 : g_gpu.field_gather);
    at1VkRenderPassSetDescriptorSet(pass,2,inputs,0,nullptr);
    commands.binding(1,metadata,offset);
    for (unsigned i=0;i<count;++i) {
        const auto item=at(i);
        commands.binding(0,item.material);
        commands.scissor(item.scissor);
        commands.draw(item.vertices,item.first,i);
    }
    at1VkRenderPassEnd(pass);
}

void record_world_feedback_gather(At1VkEncoder enc,unsigned width,unsigned height,
        const FieldMetadataBinding &metadata,const auto &paint,unsigned first,unsigned vertices) {
    const auto *offset=g_gpu.field_dynamic_meta ? &metadata.offset : nullptr;
    auto rd=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    rd.label=sv("native World feedback gather");
    rd.fieldSamples=g_gpu.field_samples;
    rd.renderArea[2]=width;rd.renderArea[3]=height;
    const auto pass=memlog::begin_render(enc,&rd);
    if (!pass) throw std::runtime_error("Cannot begin World feedback gather");
    NativePassCommands commands(pass);
    commands.pipeline(g_gpu.world_feedback_gather);
    commands.binding(0,paint.material,paint.material_offsets.data(),paint.material_offsets.size());
    commands.binding(1,paint.camera,&paint.camera_offset);
    at1VkRenderPassSetDescriptorSet(pass,2,metadata.group,offset ? 1u : 0u,offset);
    commands.vertices(0,paint.vertices);
    commands.scissor(paint.scissor.data());
    commands.draw(vertices,first);
    at1VkRenderPassEnd(pass);
}

template<class At>
void record_field_ordered(At1VkEncoder enc,At1VkRenderPassDescriptor rd,At1VkDescriptorSet inputs,
                          At1VkTexture color,At1VkTexture raw,At1VkBuffer vertices,unsigned count,At at) {
    rd.label=sv("native ordered field");
    rd.colorAttachmentCount=0;
    rd.orderedColor=color;
    rd.orderedDepth=raw;
    const auto pass=memlog::begin_render(enc,&rd);
    NativePassCommands commands(pass);
    commands.vertices(0,vertices);
    commands.pipeline(g_gpu.field_ordered);
    at1VkRenderPassSetDescriptorSet(pass,2,inputs,0,nullptr);
    for (unsigned i=0;i<count;++i) {
        const auto item=at(i);
        commands.binding(0,item.material);
        commands.scissor(item.scissor);
        commands.draw(item.vertices,item.first);
    }
    at1VkRenderPassEnd(pass);
}

void record_field_resolve(At1VkEncoder enc,At1VkRenderPassDescriptor rd,At1VkDescriptorSet metadata,
                          std::uint32_t metadata_offset,At1VkDescriptorSet inputs,bool raster_depth,
                          At1VkTexture color,At1VkTexture raw,scene_snapshot_batch::Rect box) {
    const auto *offset=g_gpu.field_dynamic_meta ? &metadata_offset : nullptr;
    rd.label=sv("native ordered field fold");
    rd.colorAttachmentCount=0;
    rd.orderedColor=color;
    rd.orderedDepth=raw;
    rd.fieldSamples=g_gpu.field_samples;
    const auto pass=memlog::begin_render(enc,&rd);
    NativePassCommands commands(pass);
    commands.binding(0,inputs);
    commands.binding(1,metadata,offset);
    commands.scissor(box.x,box.y,box.w,box.h);
    commands.pipeline(raster_depth ? g_gpu.field_fold_d32 : g_gpu.field_fold);
    commands.draw(3,0);
    at1VkRenderPassEnd(pass);
}

} // namespace

namespace live {
// Separate from scene admission/selection: this observer runs only after an
// actual native sampler draw is encoded. Multiple compatible strips can share
// one source binding and yield one line. No output outside the scene QA range.


// Reuse complete descriptors within one encoding invocation. No pointer key
// outlives the bind group holding its buffers/views, or the current layout.
struct SceneBindingKey {
    At1VkBuffer setup{}, arena{}, view{};
    At1VkTexture image{};
    At1VkSampler sampler{};
    At1VkTexture source{}, destination{}, depth{};
    bool world{};
    At1VkBuffer program{};
    At1VkBuffer uv_left{},uv_right{};
    std::uint64_t setup_offset{},setup_size{AT1_VK_WHOLE_SIZE};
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
        std::uint64_t z = static_cast<std::uint64_t>(h);
        z ^= z >> 30;
        z *= 0xbf58476d1ce4e5b9ull;
        z ^= z >> 27;
        z *= 0x94d049bb133111ebull;
        z ^= z >> 31;
        return static_cast<std::size_t>(z);
    }
};

class SceneBindings {
    struct Entry { SceneBindingKey key{}; At1VkDescriptorSet group{}; std::uint64_t used{}; };
    std::array<Entry,8> entries_{};
    std::uint64_t serial_{};
    unsigned recent_{};
public:
    SceneBindings() = default;
    SceneBindings(const SceneBindings &) = delete;
    ~SceneBindings() { for (auto &entry:entries_) if (entry.group) memlog::del_group(entry.group); }

    template<class Create>
    At1VkDescriptorSet get(const SceneBindingKey &key, Create create, bool &hit) {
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
        const auto group=create();
        if (!group) return nullptr;
        auto &entry=entries_[victim];
        if (entry.group) memlog::del_group(std::exchange(entry.group,nullptr));
        entry={key,group,0};
        return use(victim);
    }
};

// Output descriptors retain their storage pages and Vulkan device. Their
// cache shares the scene lifetime, including explicit renderer restarts.
std::unique_ptr<SceneBindings> world_uv_output_bindings;

void OwnedScene::RecordingBindings::use(const std::shared_ptr<const Geometry> &next) {
    if(materials && geometry.lock()==next)return;
    materials=std::make_shared<SceneBindings>();
    geometry=next;
    field_ranges.clear();
    field_inputs.reset();
    color=depth=field_raster=nullptr;
}

// Raster bindings shared by compatible resources. Decoded images stay visible
// to TextureDecoder::cache_usage. A source descriptor that samples a real
// depth plane is released at handoff so it cannot pin a retired attachment.
// Fixed four-way sets avoid heap churn and a full-cache scan on every miss.
class SourceSceneBindings {
    struct Entry {
        SceneBindingKey key{};
        std::shared_ptr<DecodedTexture> texture;
        At1VkDescriptorSet group{};
        std::uint64_t used{};
    };
    static constexpr unsigned ways=4, sets=8;
    std::array<Entry,ways*sets> entries_{};
    std::uint64_t serial_{},render_gen_{};
    Entry *recent_{};
    bool has_surface_inputs_{};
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
        recent_=nullptr;serial_=0;has_surface_inputs_=false;
    }
    void release_surface_inputs(At1VkTexture unused_depth) {
        if(!std::exchange(has_surface_inputs_,false))return;
        for(auto &entry:entries_) if(entry.group && entry.key.depth!=unused_depth) {
            memlog::del_group(entry.group);
            entry={};
        }
    }
    long pins(const DecodedTexture *texture) const {
        return std::ranges::count_if(entries_,[&](const Entry &entry) {return entry.texture.get()==texture;});
    }
    void release_texture(const DecodedTexture *texture) {
        for(auto &entry:entries_) if(entry.texture.get()==texture) {
            memlog::del_group(entry.group);
            entry={};
        }
    }
    void begin_source(std::uint64_t render_gen) {
        if(render_gen_!=render_gen) {clear();render_gen_=render_gen;}
    }
    template<class Create>
    At1VkDescriptorSet get(const SceneBindingKey &key,const std::shared_ptr<DecodedTexture> &texture,
                         Create create,bool &hit,bool surface_input=false) {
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
        has_surface_inputs_|=surface_input;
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
// A cached descriptor is a lookup aid. Once the source retires and no
// recorded scene owns this decoded value, drop just its cached descriptors.
// Encoded and in-flight Vulkan work still retains its own sets and image.
void release_retired_texture_bindings(const std::shared_ptr<DecodedTexture> &texture) {
    auto &screen=source_scene_bindings();
    auto &world=world_scene_bindings();
    if(texture.use_count()!=1+screen.pins(texture.get())+world.pins(texture.get()))return;
    screen.release_texture(texture.get());
    world.release_texture(texture.get());
}
static SourceSceneBindings &world_candidate_bindings() {
    // A roster offset changes each dispatch. The three buffers and their
    // descriptor layout persist across recordings on the same device.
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
    world_uv_output_bindings.reset();
    source_scene_bindings().clear();
    world_scene_bindings().clear();
    world_candidate_bindings().clear();
    source_field_metadata_groups().reset();
}

// An ordered draw has one pose and one setup. Both resident poses and
// replay slices obey storage binding alignment. Bind the pose at that exact
// slice so a zero candidate selects it through the ordinary rigid shader.
At1VkDescriptorSet ordered_rigid_pose(const NativeBufferSlice &pose,SceneBindings &bindings) {
    if (!world_single_pose_roster) {
        constexpr std::array<std::uint32_t,8> zero{}; // header and candidate zero
        world_single_pose_roster=resident_buffer(std::span<const std::uint32_t>(zero),
            At1VkBufferUsage_Storage|At1VkBufferUsage_Vertex,"ordered world pose");
    }
    if (!world_single_pose_roster) return nullptr;
    SceneBindingKey key{};
    key.arena=world_single_pose_roster.get();key.view=pose.buffer;key.view_offset=pose.offset;
    bool hit=false;
    return bindings.get(key,[&] {
        std::array<At1VkDescriptorSetEntry,3> entries{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,
            AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=3;entries[0].buffer=key.arena;entries[0].size=32;
        entries[1].binding=4;entries[1].buffer=key.view;entries[1].offset=key.view_offset;
        entries[1].size=sizeof(WorldUniform);
        entries[2].binding=5;entries[2].buffer=LV.dummy_buf;entries[2].size=16;
        auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        desc.layout=g_gpu.world_indirect_input;desc.entryCount=entries.size();desc.entries=entries.data();
        return memlog::new_group(LV.ctx.device,&desc);
    },hit);
}

At1VkDescriptorSet create_scene_material_group(const SceneBindingKey &key) {
    At1VkDescriptorSetEntry entries[11]{};
    constexpr unsigned bindings[]{0,1,2,4,5,6,7,8,9,10,11};
    for (unsigned i=0;i<std::size(entries);++i) {
        entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entries[i].binding=bindings[i];entries[i].size=AT1_VK_WHOLE_SIZE;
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
    auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    desc.layout=key.world ? g_gpu.world_layout : g_gpu.render_layout;
    desc.entryCount=key.world ? 11u : 8u; desc.entries=entries;
    return memlog::new_group(g_gpu.ctx->device,&desc);
}

At1VkDescriptorSet create_fork_alpha_group(std::uint64_t view_offset,At1VkTexture retained) {
    auto setup=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
    setup.binding=0;setup.buffer=LV.sbuf;setup.size=LV.raster_setup_bytes;
    auto viewport=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
    viewport.binding=2;viewport.buffer=LV.sbuf;viewport.offset=view_offset;viewport.size=4*sizeof(float);
    auto alpha=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
    alpha.binding=7;alpha.textureView=retained;
    const At1VkDescriptorSetEntry entries[]{setup,viewport,alpha};
    auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    desc.layout=g_gpu.fork_alpha_layout;
    desc.entryCount=std::size(entries);desc.entries=entries;
    return memlog::new_group(g_gpu.ctx->device,&desc);
}

WorldParameters own_world_uv_slice(NativeBufferSlice slice) {
    at1VkBufferAddRef(slice.buffer);
    return {slice,SceneBuffer(slice.buffer,[](At1VkBuffer buffer){at1VkBufferRelease(buffer);})};
}

std::shared_ptr<WorldUvResident> resident_world_uv_words(std::array<std::uint32_t,2> words,bool source_visible=false) {
    auto result=source_visible ? world_uv_releases.make<WorldUvResident>() : std::make_shared<WorldUvResident>();
    result->device=LV.ctx.device;
    auto &entry=world_uv_literals[words];
    result->number=entry.lock();
    if(!result->number) {
        auto number=std::make_shared<WorldUvNumber>();
        number->value=own_world_uv_slice(world_uv_constants.upload(LV.ctx.device,
            {words[0],words[1],0,0}));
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

std::shared_ptr<WorldUvResident> materialize_world_uv(At1VkEncoder encoder,
        const scene_source::WorldUvExpression &expression,WorldModelUniform program,
        const scene_source::Matrix &model,const std::shared_ptr<const WorldUvResident> &dependency,
        const std::function<void()> &before_compute) {
    auto result=std::make_shared<WorldUvResident>();
    result->device=LV.ctx.device;
    if(!expression.geometry || !expression.program || !expression.geometry->count ||
       expression.vertex>=expression.geometry->count || expression.geometry->count>expression.geometry->vertex_extent())
        throw std::runtime_error("Native UV value has an invalid authored vertex");
    scene_source::WorldDraw object;
    object.geometry=expression.geometry;object.program=expression.program;
    // A full source list may contain a non-raster tail. It owns a separate
    // lease while sharing the same real allocation address for retirement.
    const auto key=SceneWork::WorldResourceKey{expression.lifetime,
        expression.resource^0x0080000000000000ull,expression.geometry->variant};
    const auto resident=LV.world_resources.get(key,object.geometry,[&] { return resident_mesh(object.geometry); },
        [](const auto &prior,const auto &next){return prior.equivalent_ordered_vertices(next);});
    const auto &mesh=*resident;
    const auto prefix=program.info[0]==5 ? mesh.skin_at(LV.ctx.device,*object.geometry) : nullptr;
    const bool uses_prefix=prefix && prefix->storage;
    WorldUniform state{};state.model=model;state.source_count=mesh.source_count;
    if(uses_prefix)state.floor_info[2]=prefix->first_vec4;
    state.floor_info[3]=mesh.local_words;
    state.xy_kind[2]=float(1u|(uses_prefix ? 2u : 0u));
    program.info[2]=program.info[3]=0;
    if(dependency) {
        program.info[2]=unsigned(dependency->value.slice.offset/16);
        program.info[3]=0x80000000u|program.info[2];program.eye[3]=0;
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

    if(!mesh.uv_bindings)mesh.uv_bindings=std::make_shared<SceneBindings>();
    SceneBindingKey input{};input.arena=mesh.storage.get();input.view=pose.slice.buffer;
    input.program=parameters.slice.buffer;
    input.uv_left=dependency ? dependency->value.slice.buffer : LV.dummy_buf;
    input.uv_right=uses_prefix ? prefix->storage.get() : LV.dummy_buf;
    bool hit=false;
    const auto inputs=mesh.uv_bindings->get(input,[&] {
        std::array<At1VkDescriptorSetEntry,5> entries{};
        constexpr std::array ids{1u,2u,9u,10u,11u};
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entries[i].binding=ids[i];entries[i].size=AT1_VK_WHOLE_SIZE;}
        entries[0].buffer=input.arena;entries[1].buffer=input.view;entries[1].size=sizeof(WorldUniform);
        entries[2].buffer=input.program;entries[2].size=sizeof(WorldModelUniform);
        entries[3].buffer=input.uv_left;entries[4].buffer=input.uv_right;
        auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;descriptor.layout=g_gpu.world_uv_inputs;
        descriptor.entryCount=entries.size();descriptor.entries=entries.data();
        return memlog::new_group(LV.ctx.device,&descriptor);
    },hit);
    if(!world_uv_output_bindings)world_uv_output_bindings=std::make_unique<SceneBindings>();
    SceneBindingKey output{};output.arena=result->value.slice.buffer;output.view=operation.buffer;
    const auto outputs=world_uv_output_bindings->get(output,[&] {
        At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=0;entries[0].buffer=output.arena;entries[0].size=AT1_VK_WHOLE_SIZE;
        entries[1].binding=1;entries[1].buffer=output.view;entries[1].size=16;
        auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;descriptor.layout=g_gpu.world_uv_outputs;
        descriptor.entryCount=2;descriptor.entries=entries;
        return memlog::new_group(LV.ctx.device,&descriptor);
    },hit);
    At1VkComputeDispatch dispatch{};
    dispatch.pipeline=g_gpu.world_uv_pipeline;
    const std::array offsets{unsigned(pose.slice.offset),unsigned(parameters.slice.offset)};
    const auto operation_offset=unsigned(operation.offset);
    dispatch.sets[0]={inputs,offsets.size(),offsets.data()};
    dispatch.sets[1]={outputs,1,&operation_offset};
    dispatch.workgroups[0]=1;
    dispatch.workgroups[1]=1;
    dispatch.workgroups[2]=1;
    const At1VkComputeUse uses[]{
        {.buffer=input.arena}, {.buffer=input.view}, {.buffer=input.program},
        {.buffer=input.uv_left}, {.buffer=input.uv_right}, {.buffer=output.view},
        {.buffer=output.arena,.writable=true}};
    at1VkEncoderDispatch(encoder,&dispatch,1,uses,std::size(uses));
    auto number=std::make_shared<WorldUvNumber>();number->value=result->value;number->arena=result->arena;
    result->number=number;
    return result;
}

std::shared_ptr<const WorldUvResident> resolve_world_uv_value(const std::shared_ptr<scene_source::WorldUvValue> &value) {
    if(!value)return {};
    const auto existing=[](const scene_source::WorldUvValue &source) {
        auto resident=std::dynamic_pointer_cast<const WorldUvResident>(source.resident());
        if(resident && resident->device!=LV.ctx.device)throw std::runtime_error("Native UV value belongs to a retired device");
        return resident;
    };
    if(auto resident=existing(*value))return resident;
    const auto require_source=[](const scene_source::WorldUvValue &source) {
        auto expression=source.source_snapshot();
        if(!expression)throw std::runtime_error("Native UV value has no source or resident lease");
        return expression;
    };
    const auto dependency=[](const scene_source::WorldUvExpression &expression) {
        return expression.program ? expression.program->uv : nullptr;
    };
    const auto publish=[](const std::shared_ptr<scene_source::WorldUvValue> &source,
                          const std::shared_ptr<const scene_source::WorldUvExpression> &expression) {
        auto result=resident_world_uv_words(scene_source::world_uv_words(source).value(),true);
        // Same-frame producers can move with the sample's camera. An older
        // producer supplies its exact authored endpoint.
        if(expression->frame==source->frame &&
           (expression->kind!=scene_source::WorldUvExpression::Kind::constant || expression->literal_animation))
            result->sampled_source=expression;
        source->publish_resident(result);
        return result;
    };

    const auto expression=require_source(*value);
    // Pin outstanding operands before retiring source leases. Publishing
    // oldest first keeps each render binding available to later samples.
    struct Pending {
        std::shared_ptr<scene_source::WorldUvValue> value;
        std::shared_ptr<const scene_source::WorldUvExpression> expression;
    };
    std::vector<Pending> pending;
    for(auto at=dependency(*expression);at && !existing(*at);) {
        auto source=require_source(*at);
        auto next=dependency(*source);
        pending.push_back({std::move(at),std::move(source)});
        at=std::move(next);
    }
    while(!pending.empty()) {
        const auto &entry=pending.back();
        publish(entry.value,entry.expression);
        pending.pop_back();
    }
    return publish(value,expression);
}

std::shared_ptr<const WorldUvResident> retained_world_uv_value(
        const std::shared_ptr<scene_source::WorldUvValue> &value) {
    if(!value)return {};
    const auto resident=std::dynamic_pointer_cast<const WorldUvResident>(value->resident());
    if(!resident || resident->device!=LV.ctx.device)
        throw std::runtime_error("Authored UV value has no resident resource lease");
    return resident;
}

// A sampled UV expression may write a new value on this encoder. Only the
// other draws in this recording can consume that value before submission.
using WorldUvSamples=std::unordered_map<std::shared_ptr<const WorldUvResident>,std::shared_ptr<const WorldUvResident>>;
std::shared_ptr<const WorldUvResident> sample_world_uv_value(At1VkEncoder encoder,
        const std::shared_ptr<scene_source::WorldUvValue> &value,std::int64_t time_ns,
        WorldUvSamples &samples,const std::function<void()> &before_compute) {
    auto current=resolve_world_uv_value(value);
    struct Pending {
        std::shared_ptr<const WorldUvResident> source,dependency;
        scene_source::Matrix model;
        WorldModelUniform program;
    };
    std::vector<Pending> pending;
    std::shared_ptr<const WorldUvResident> sampled;
    for(;;) {
        if(!current || !current->sampled_source) {sampled=current;break;}
        if(auto prior=samples.find(current);prior!=samples.end()) {sampled=prior->second;break;}
        const auto &expression=*current->sampled_source;
        if(expression.kind==scene_source::WorldUvExpression::Kind::constant) {
            sampled=current;
            if(expression.literal_animation) {
                const auto literal=visual_state::sample_uv_literal(expression.literal_animation,time_ns);
                if(literal!=expression.literal)sampled=resident_world_uv_words(literal);
            }
            samples.emplace(current,sampled);
            break;
        }
        // Preserve the original top-down pose sampling order, then emit
        // compute from the oldest dependency to the newest consumer.
        scene_source::WorldDraw object;
        object.model=expression.model_matrix();object.source.camera=expression.camera;object.program=expression.program;
        object.visual=expression.visual;object.animation=expression.animation;object.animation_joint=expression.animation_joint;
        visual_state::evaluate_into(object,{0,time_ns});
        auto program=world_model_uniform(object);
        auto dependency=expression.program ? retained_world_uv_value(expression.program->uv) : nullptr;
        pending.push_back({std::move(current),dependency,object.model,std::move(program)});
        current=std::move(dependency);
    }
    while(!pending.empty()) {
        const auto &next=pending.back();
        const auto &expression=*next.source->sampled_source;
        scene_source::WorldDraw original;
        original.program=expression.program;original.source.camera=expression.camera;original.visual=expression.visual;
        auto result=next.source;
        if(next.model!=expression.model_matrix() || next.program!=world_model_uniform(original) || sampled!=next.dependency)
            result=materialize_world_uv(encoder,expression,next.program,next.model,sampled,before_compute);
        samples.emplace(next.source,result);
        sampled=std::move(result);
        pending.pop_back();
    }
    return sampled;
}

// One raster contract for ordinary sources and sampled poses. Variants
// resolve once per run; alpha/PABE/Z finish in authored order per shape.
struct RasterPipelines {
    At1VkRenderPipeline color{},depth{},alpha{},unblended{};
    bool complete(const Look &look) const {
        return color && (!look.two_pass || depth) && (!look.alpha_two || alpha) &&
            (look.pabe_pass!=1 || unblended);
    }
};

RasterPipelines prepare_raster_pipelines(const Look &look,WorldPath path=WorldPath::none) {
    return {
        pipeline_for(look,false,false,path),
        look.two_pass ? pipeline_for(look,true,false,path) : nullptr,
        look.alpha_two ? pipeline_for(look,false,true,path) : nullptr,
        look.pabe_pass==1 ? pipeline_for(pabe_unblended(look),false,false,path) : nullptr,
    };
}

template<class Draw>
void record_split_shapes(const Run &run,const Look &look,std::uint32_t at,Draw &&draw,
                         WorldPath path=WorldPath::none,const RasterPipelines *prepared=nullptr) {
    if (!run.shapes) return;
    const bool fixed=run.counts.empty();
    const auto stride=fixed ? run.vertices/run.shapes : 0;
    const auto [color,depth,alpha,unblended]=prepared ? *prepared : prepare_raster_pipelines(look,path);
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
enum class WorldBoundsUse { snapshot, visibility_test, restore };
template<WorldBoundsUse use=WorldBoundsUse::snapshot>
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
    if constexpr (use!=WorldBoundsUse::snapshot) magnitude_basis[3]=multiply(camera.view,magnitude_basis[3],true);
    std::array<float,2> lo{INFINITY,INFINITY},hi{-INFINITY,-INFINITY};
    // Flat field quads have only four distinct AABB corners.
    const auto corners=node.mesh->bounds[0][2]==node.mesh->bounds[1][2] ? 4u : 8u;
    for (unsigned corner=0;corner<corners;++corner) {
        scene_source::Vector local{};
        for (unsigned axis=0;axis<3;++axis) local[axis]=node.mesh->bounds[(corner>>axis)&1u][axis];
        local[3]=1;
        const auto view=multiply(billboard ? basis : camera.view,multiply(state.model,local));
        const auto p=multiply(camera.projection,view);
        if (!scene_source::finite(p) || p[3]<=0.f) return box; // near crossing: GPU owns clipping
        scene_source::Vector error{};
        if constexpr (use!=WorldBoundsUse::snapshot) {
            // An emptiness query can stop at any covered corner. Repair and
            // depth export need the full conservative projected interval.
            if (use==WorldBoundsUse::visibility_test && !corner) {
                const float x=scene_project_x(p[0]/p[3]-state.xy_kind[0]/16.f,
                                              unsigned(state.rect[0]),state.rect[3]);
                const float y=p[1]/p[3]-state.xy_kind[1]/16.f;
                const auto px=double(x)*state.parameters[1]/state.rect[0];
                const auto py=double(y)*state.rect[2]/state.rect[1];
                if (px>=box.x && px<double(box.x)+box.w && py>=box.y && py<double(box.y)+box.h)
                    return box;
            }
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
            if constexpr (use!=WorldBoundsUse::snapshot) {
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

// The ordinary model vertex program composes its camera and object transform.
// Its fixed-point XY chart depends only on those uniforms and the geometry.
// Snapshot sampling is pixel-local, so a conservative raster box covers
// both previous attachments without changing their ordered update.
class WorldSnapshotProjection {
    struct Interval {
        double center{},error{};
        double low() const {return center-error;}
        double high() const {return center+error;}
    };
    using Corner=std::array<Interval,3>; // GS X/Y and positive homogeneous W
    std::array<std::array<double,4>,3> chart_{},magnitude_{};
    std::array<float,4> clip_{};
    bool check_clip_{},check_winding_{};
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

    template<bool envelope>
    std::optional<Corner> project_gs_interval(const scene_source::Vector &position,
            const scene_source::Vector &upper) const {
        std::array<double,4> point{position[0],position[1],position[2],1},radius{};
        for (unsigned col=0;col<3;++col) {
            if (!(std::abs(point[col])<=0x1p24))return {};
            if constexpr(envelope) {
                if (!(std::abs(upper[col])<=0x1p24 && position[col]<=upper[col]))return {};
                radius[col]=(double(upper[col])-point[col])*.5;
                point[col]+=radius[col];
            }
        }
        Corner result;
        for (unsigned row=0;row<3;++row) {
            double value=0,magnitude=0,spread=0;
            for (unsigned col=0;col<4;++col) {
                value+=chart_[row][col]*point[col];
                magnitude+=magnitude_[row][col]*(std::abs(point[col])+radius[col]);
                if constexpr(envelope)spread+=std::abs(chart_[row][col])*radius[col];
            }
            result[row]={value,spread+margin(magnitude)};
        }
        const auto w=result[2];
        if (w.low()<=0x1p-20) return {};
        for (unsigned axis=0;axis<2;++axis) {
            const auto v=result[axis];
            const auto center=v.center/w.center;
            const auto error=(v.error+std::abs(center)*w.error)/w.low();
            result[axis]={center,error+margin(std::abs(center)+error)};
        }
        return result;
    }

    std::optional<Corner> project_gs(const scene_source::Vector &position) const {
        return project_gs_interval<false>(position,position);
    }

    static bool unwrapped(const Corner &corner) {
        return corner[0].low()>=0 && corner[0].high()<4096 &&
               corner[1].low()>=0 && corner[1].high()<4096;
    }

    template<bool envelope>
    std::optional<Corner> project(const scene_source::Vector &position,
            const scene_source::Vector &upper) const {
        auto result=project_gs_interval<envelope>(position,upper);
        // Raster coordinates wrap at the edge of the GS 12.4 chart.
        if (result && !unwrapped(*result)) return {};
        return result;
    }

    std::optional<Corner> project(const scene_source::Vector &position) const {
        return project<false>(position,position);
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

    template<bool line=false>
    static scene_snapshot_batch::Rect raster_box(scene_snapshot_batch::Rect full,
            const WorldUniform &state,const auto &...corner) {
        std::array<float,2> lo,hi;
        for (unsigned axis=0;axis<2;++axis) {
            // Fixed-point GS positions can truncate down by one subpixel.
            const auto bias=double(state.xy_kind[axis])/16;
            const double low=std::min({corner[axis].low()...})-bias-1.0/16;
            const double high=std::max({corner[axis].high()...})-bias;
            // world_discrete_vertex expands the snapped endpoints in logical
            // coordinates before applying the widescreen aperture.
            lo[axis]=float(line ? std::floor(low)-1 : low);
            hi[axis]=float(line ? std::ceil(high)+2 : high);
        }
        const auto center=state.rect[0]*0.5f;
        lo[0]=std::fma(lo[0]-center,state.rect[3],center);
        hi[0]=std::fma(hi[0]-center,state.rect[3],center);
        return clamp_world_sample_bounds(full,state,lo,hi);
    }

public:
    struct Primitive {
        scene_snapshot_batch::Footprint footprint{};
        std::array<unsigned,3> indices{};
    };

    static bool bounded_viewport(const WorldUniform &state) {
        return bounded(state.xy_kind) && state.rect[3]>0 && state.rect[3]<=2 &&
            std::ranges::all_of(std::array{state.rect[0],state.rect[1],state.rect[2],state.parameters[1]},
                [](float extent) {return extent>=1 && extent<=16384;});
    }
    static bool supports(const WorldUniform &state) {
        return state.xy_kind[3]==0 && !state.parameters[2] && !state.floor_info[0] && bounded_viewport(state);
    }
    static bool supports(const WorldUniform &state,const WorldModelUniform &model) {
        const auto program=model.info[0];
        // Program 5 deforms position. Program 4 clips against a preceding shape.
        return program<=11 && program!=4 && program!=5 && bounded(model.clip) &&
            std::ranges::all_of(model.camera,bounded) && std::ranges::all_of(state.model,bounded);
    }
    // HiP rejects a whole primitive if any corner fails |clip.z - W| <= |clip.w|.
    // Bound W over the resident mesh's local XYZ box before preparing the draw.
    // This uses neither screen coordinates nor a reciprocal, so negative W
    // and the GS fixed-point wrap need no special cases.
    static bool outside_bounded_model_clip(const WorldMesh &mesh,const WorldUniform &state,
            const WorldModelUniform &model,const std::array<unsigned,4> &scissor) {
        if (!mesh.finite_depth_positions || !bounded(mesh.bounds[0]) || !bounded(mesh.bounds[1])) return false;
        double low=0,high=0,magnitude=0;
        for (unsigned col=0;col<4;++col) {
            double coefficient=0,absolute=0;
            for (unsigned i=0;i<4;++i) {
                const auto term=double(model.camera[i][3])*state.model[col][i];
                coefficient+=term;absolute+=std::abs(term);
            }
            // world_unskinned_clip always uses 1 for the local W coordinate.
            const double a=col==3 ? 1.0 : mesh.bounds[0][col],b=col==3 ? 1.0 : mesh.bounds[1][col];
            low+=std::min(coefficient*a,coefficient*b);
            high+=std::max(coefficient*a,coefficient*b);
            magnitude+=absolute*std::max(std::abs(a),std::abs(b));
        }
        const double origin=model.clip[2],limit=std::abs(model.clip[3]);
        // Cover both f32 dot products and the shader's rounded subtraction.
        const auto error=margin(magnitude+std::abs(origin));
        if (origin-high>limit+error || origin-low < -limit-error) return true;

        // HiP tests the projected endpoints before converting XY to wrapped
        // 12.4 raster coordinates. One rejected endpoint suppresses the entire
        // expanded line. A strip shares its preceding endpoint at each step.
        if (mesh.arity!=6)return false;
        const auto endpoints=mesh.line_clip.verified(mesh.count);
        if (endpoints.empty())return false; // no proof: ordinary GPU rasterization owns visibility
        const bool strip=mesh.line_clip.strip;
        const WorldSnapshotProjection projection(state,model);
        const scene_snapshot_batch::Rect full{scissor[0],scissor[1],scissor[2],scissor[3]};
        const bool viewport=bounded_viewport(state);
        const auto rejected=[&](const auto &corner) { return corner && projection.inside(*corner)<0; };
        std::optional<Corner> first;
        for (std::size_t i=0;i+1<endpoints.size();i+=strip ? 1u : 2u) {
            if (!strip || !i) first=projection.project_gs(endpoints[i]);
            auto second=projection.project_gs(endpoints[i+1]);
            if (!rejected(first) && !rejected(second)) {
                if (!viewport || !first || !second || !unwrapped(*first) || !unwrapped(*second) ||
                    raster_box<true>(full,state,*first,*second).area()) return false;
            }
            first=second;
        }
        return true;
    }
    // A rigid HiP triangle is visible only if all three corners pass the
    // original clip test. When that test implies positive W and unwrapped
    // GS coordinates, each scissor edge is a plane in local space. This
    // also works for a mesh whose *box* crosses W=0.
    static bool outside_clipped_scissor(const scene_source::Matrix &chart,const scene_source::Vector &clip,
            scene_snapshot_batch::Rect scissor,const WorldUniform &state,const WorldMeshTraits &mesh) {
        const double limit=std::abs(clip[3]);
        if (!bounded(clip) || !(clip[2]-limit>margin(std::abs(clip[2])+limit)) ||
            !mesh.finite_depth_positions || !bounded(mesh.bounds[0]) || !bounded(mesh.bounds[1]) ||
            state.rect[3]<0.0625f || std::abs(state.xy_kind[0])>65535 || std::abs(state.xy_kind[1])>65535)
            return false;
        const std::array<double,2> begin{double(scissor.x),double(scissor.y)};
        const std::array<double,2> end{begin[0]+scissor.w,begin[1]+scissor.h};
        for (unsigned axis=0;axis<2;++axis) {
            // The accepted raw quotient is strictly inside [0,4096), even
            // allowing for f32 rounding in (quotient - 2048) * clip[axis].
            const double scale=std::abs(clip[axis]);
            if (!(scale>=0x1p-16 && scale*2047.75>limit))continue;
            const double logical=state.rect[axis],physical=axis ? state.rect[2] : state.parameters[1];
            const double aperture=axis ? 1.0 : state.rect[3],center=axis ? 0.0 : logical*0.5;
            for (const int side : {1,-1}) {
                // Expand before undoing the viewport, aperture and GS 12.4
                // conversion. Keep the same raster margin as raster_box.
                const double pixel=side==1 ? begin[axis]-4 : end[axis]+4;
                const double edge=(pixel*logical/physical-center)/aperture+center+
                    double(state.xy_kind[axis])/16-side*0.25;
                double upper=0,magnitude=0;
                for (unsigned col=0;col<4;++col) {
                    const double a=col==3 ? 1.0 : mesh.bounds[0][col],b=col==3 ? 1.0 : mesh.bounds[1][col];
                    const double weighted_w=edge*chart[col][3];
                    const double coefficient=side*(chart[col][axis]-weighted_w);
                    upper+=std::max(coefficient*a,coefficient*b);
                    magnitude+=(std::abs(chart[col][axis])+std::abs(weighted_w))*std::max(std::abs(a),std::abs(b));
                }
                // Cover the shader's separate rounded dot products and
                // multiplication by reciprocal W, including cancellation.
                if (upper < -margin(magnitude))return true;
            }
        }
        return false;
    }
    static bool supports_field(const WorldUniform &state,const scene_source::Camera &camera) {
        // Bound the longer projection / view (or billboard basis) / model chain
        // so f32 intermediate products cannot overflow before cancellation.
        const auto bounded_matrix=[](const auto &matrix) {
            return std::ranges::all_of(matrix,[](const auto &column) {
                return std::ranges::all_of(column,[](float n) {return std::abs(n)<=0x1p16f;});
            });
        };
        return bounded_matrix(state.model) && bounded_matrix(camera.view) && bounded_matrix(camera.projection) &&
            ((unsigned(state.xy_kind[2])&1u) || bounded_matrix(state.billboard));
    }
    explicit WorldSnapshotProjection(const scene_source::Matrix &sampled_chart) {
        // The shader receives these precise coefficients from the pose buffer.
        constexpr std::array rows{0u,1u,3u};
        for(unsigned row=0;row<3;++row)for(unsigned col=0;col<4;++col) {
            chart_[row][col]=sampled_chart[col][rows[row]];
            magnitude_[row][col]=std::abs(chart_[row][col]);
        }
    }
    WorldSnapshotProjection(const WorldUniform &state,const WorldModelUniform &model)
        :clip_(model.clip),check_clip_(model.info[0]!=0),
         check_winding_(model.info[0]==1 || model.info[0]==2 || model.info[0]==3 || model.info[0]==6 || model.info[0]==9) {
        constexpr std::array rows{0u,1u,3u};
        for (unsigned row=0;row<3;++row) for (unsigned col=0;col<4;++col)
            for (unsigned i=0;i<4;++i) {
                const auto term=double(model.camera[i][rows[row]])*state.model[col][i];
                chart_[row][col]+=term;
                magnitude_[row][col]+=std::abs(term);
            }
    }
    WorldSnapshotProjection(const WorldUniform &state,const scene_source::Camera &camera) {
        constexpr std::array rows{0u,1u,3u};
        const bool billboard=(unsigned(state.xy_kind[2])&1u)==0;
        std::array<std::array<double,4>,3> view{},magnitude{};
        for (unsigned row=0;row<3;++row) for (unsigned col=0;col<4;++col) {
            for (unsigned i=0;i<4;++i) {
                double coefficient=billboard ? state.billboard[col][i] : camera.view[col][i];
                double bound=std::abs(coefficient);
                if (billboard && col==3) {
                    // The shader transforms only the anchor by the camera view.
                    coefficient=bound=0;
                    for (unsigned k=0;k<4;++k) {
                        const auto term=double(camera.view[k][i])*state.billboard[3][k];
                        coefficient+=term;bound+=std::abs(term);
                    }
                }
                const double projection=camera.projection[i][rows[row]];
                view[row][col]+=projection*coefficient;
                magnitude[row][col]+=std::abs(projection)*bound;
            }
        }
        for (unsigned row=0;row<3;++row) for (unsigned col=0;col<4;++col)
            for (unsigned i=0;i<4;++i) {
                chart_[row][col]+=view[row][i]*state.model[col][i];
                magnitude_[row][col]+=magnitude[row][i]*std::abs(double(state.model[col][i]));
            }
    }
    // Raster writes from an undeformed rigid mesh fit its immutable local
    // envelope under the sampled pose. A pole, wrap or uncertain primitive
    // rejection (which can emit a sentinel vertex) still owns the scissor.
    scene_snapshot_batch::Rect rigid_bounds(scene_snapshot_batch::Rect full,
            const WorldUniform &state,const WorldMeshTraits &mesh) const {
        if (!mesh.finite_depth_positions || check_winding_)return full;
        const auto box=project<true>(mesh.bounds[0],mesh.bounds[1]);
        if (!box || (check_clip_ && inside(*box)!=1))return full;
        return raster_box(full,state,*box);
    }
    template<bool bounds_only=false>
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
            corners_[0]=project(mesh.vertex(first).local);
            corners_[1]=project(mesh.vertex(local+1).local);
        }
        corners_[2]=project(mesh.vertex(local+2).local);
        next_triangle_=triangle+1;
        const auto &[a,b,c]=corners_;
        if (!a || !b || !c) return result;
        if (check_clip_) {
            const std::array clips{inside(*a),inside(*b),inside(*c)};
            if (std::ranges::find(clips,-1)!=clips.end()) return {};
            if (std::ranges::find(clips,0)!=clips.end()) return result;
        }
        if (check_winding_) {
            const auto left=product(difference((*b)[0],(*a)[0]),difference((*c)[1],(*a)[1]));
            const auto right=product(difference((*b)[1],(*a)[1]),difference((*c)[0],(*a)[0]));
            const auto area=difference(left,right);
            const bool reversed=mesh.topology==Topology::strip && (triangle&1u);
            if (reversed ? area.low()>0 : area.high()<0) return {};
            if (area.low()<=0 && area.high()>=0) return result;
        }
        result.footprint.bounds=raster_box(full,state,*a,*b,*c);
        if constexpr (bounds_only)return result;

        // Include GS truncation, the aperture/viewport f32 operations and
        // reserve a quarter pixel for raster rounding. Only unclipped
        // vertices may participate in a shared-edge proof.
        const auto center=state.rect[0]*0.5f;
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
                const auto margin=error+0.25;
                result.footprint.error=std::max(result.footprint.error,margin);
                result.footprint.inside &= pixel[axis]>margin && pixel[axis]<extent[axis]-margin;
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
            const auto &p=mesh.vertex(a.indices[i]).local;
            const auto &q=mesh.vertex(b.indices[j]).local;
            for (unsigned axis=0;axis<3;++axis)
                if (std::bit_cast<std::uint32_t>(p[axis])!=std::bit_cast<std::uint32_t>(q[axis])) return false;
        }
        return scene_snapshot_batch::disjoint(a.footprint,b.footprint);
    }
};

struct WorldAttachments {
    At1VkTexture color{},exact{},depth{},shadow{},depth_snapshot{};
    At1VkDescriptorSet local_inputs{};
    At1VkRenderPassDescriptor pass(std::array<At1VkRenderPassColorAttachment,2> &colors,
            At1VkRenderPassDepthStencilAttachment &z) const {
        colors[0].view=color;
        colors[1].view=exact;
        for (auto &a:colors) { a.loadOp=At1VkLoadOp_Load; a.storeOp=At1VkStoreOp_Store; }
        z.view=depth; z.depthLoadOp=At1VkLoadOp_Load; z.depthStoreOp=At1VkStoreOp_Store;
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        desc.label=sv("native resident world");
        desc.colorAttachmentCount=exact ? colors.size() : 1; desc.colorAttachments=colors.data();
        desc.depthStencilAttachment=depth ? &z : nullptr;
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
    NativeBufferSlice literal{};
    At1VkBuffer vertices{};
    At1VkDescriptorSet material{},camera{};
    std::array<std::uint32_t,2> material_offsets{};
    std::uint32_t camera_offset{};
    std::array<std::uint32_t,4> scissor{};
    std::array<At1VkRenderPipeline,4> pipelines{};
    unsigned count{},first{},instance{};
    double blend_constant{};
    bool blend{},native{};
    bool copy_color{},copy_depth{};
    unsigned writes{};
    scene_snapshot_batch::Rect bounds{};
    bool indirect{},cull{},paired_coverage{};
    At1VkBuffer pose_page{},camera_page{};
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
    void paint_bucket(NativePassCommands &commands,At1VkDescriptorSet input,std::uint32_t offset,
                        unsigned first_candidate,unsigned candidates,unsigned draw_capacity,unsigned bucket,
                        std::uint64_t command_base,At1VkBuffer identity,NativeBufferSlice authored,
                        unsigned first_command) const {
        commands.vertices(0,vertices);
        commands.vertices(1,identity ? identity : g_gpu.world_indirect_commands,identity ? 0 : command_base+world_indirect_roster_offset,
                          world_indirect_roster_bytes);
        commands.binding(0,material,material_offsets.data(),material_offsets.size());
        commands.binding(1,input,&offset);
        commands.scissor(scissor.data());
        if (blend) commands.blend(blend_constant);
        commands.pipeline(pipelines[0]);
        if (identity) {
            if (authored.buffer)
                commands.draw_indirect(authored.buffer,authored.offset+16ull*first_command,draw_capacity,
                    authored.offset+authored.size+16ull*bucket,candidates);
            else commands.draw(count,first,first_candidate,candidates);
            return;
        }
        commands.draw_indirect(g_gpu.world_indirect_commands,command_base+16ull*first_candidate,draw_capacity,
                               command_base+16ull*(world_indirect_limit+bucket),candidates);
    }

    unsigned paint(NativePassCommands &commands) const {
        commands.vertices(0,vertices);
        commands.binding(0,material,material_offsets.data(),material_offsets.size());
        commands.binding(1,camera,&camera_offset);
        if (copy_color || copy_depth) commands.scissor(bounds.x,bounds.y,bounds.w,bounds.h);
        else commands.scissor(scissor.data());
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
                unsigned flush=0,unsigned block=0,unsigned bucket=0,bool instanced=false) {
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
                    previous_ordinal_,unsigned(start),reasons,instanced ? "instanced" : run.indirect ? "indirect" : "direct",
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
            draw_trace::number(object.resource),draw_trace::number(object.geometry->revision),
            draw_trace::number(setup),draw_trace::number(image),decision,draw_trace::number(depth.resource),
            depth_mask,domain,unsigned(material.depth),unsigned(material.effect),gates,unsigned(material.alpha),unsigned(material.reference),
            unsigned(node.material->authored.alpha_fail),node.material->setup[14],unsigned(node.material->atlas_alpha.known),
            node.material->atlas_alpha.minimum,node.material->atlas_alpha.maximum,
            unsigned(material.exact_texel_filter),unsigned(paint && paint->native),unsigned(paint && paint->indirect),unsigned(paint && paint->cull),
            unsigned(paint && paint->copy_color),unsigned(paint && paint->copy_depth),vertices,instances,
            paint ? paint->count : 0,scissor[0],scissor[1],scissor[2],scissor[3]);
    }
};

// Buffer reservations belong to the Vulkan encoder through cancellation or
// queue retirement. The retained pages limit idle memory, never the number of
// live source readers or the maximum size of a composition.
class ReplayParameterSlab {
    At1VkDevice device_;
    At1VkEncoder encoder_;
    At1VkBufferUsage usage_;
    std::span<SceneBuffer> cache_;
    const char *label_;
    At1VkBuffer destination_{};
    std::byte *mapped_{};
    std::uint64_t alignment_{},capacity_{},next_{},used_{},payload_{},published_{};
    bool cached_{};
    unsigned slices_{};

    std::uint64_t align(std::uint64_t bytes) const {
        return (bytes+alignment_-1)/alignment_*alignment_;
    }
    void query_limits() {
        if (capacity_) return;
        auto limits=AT1_VK_LIMITS_INIT;
        if (at1VkDeviceGetLimits(device_,&limits)!=At1VkStatus_Success)
            throw std::runtime_error("Cannot query Vulkan replay upload limits");
        const auto uniform=(usage_&At1VkBufferUsage_Uniform) ? limits.minUniformBufferOffsetAlignment : 1u;
        const auto storage=(usage_&At1VkBufferUsage_Storage) ? limits.minStorageBufferOffsetAlignment : 1u;
        // A vertex-only page is flushed as one upload. Contiguous mesh
        // records need no per-slice descriptor or flush alignment.
        alignment_=usage_==At1VkBufferUsage_Vertex ? 4u :
            std::max<std::uint64_t>({4,uniform,storage,limits.nonCoherentAtomSize});
        // The indirect reader can expose the whole parameter page as
        // storage even when the draw binds an individual uniform slice.
        capacity_=std::min<std::uint64_t>({limits.maxBufferSize,limits.maxStorageBufferBindingSize,2ull<<20});
    }
    void acquire(std::size_t binding_range) {
        query_limits();
        if (binding_range>capacity_)
            throw std::runtime_error("Replay parameter binding exceeds the upload page capacity");
        const auto reserve=[&](At1VkBuffer buffer) {
            mapped_=static_cast<std::byte *>(at1VkEncoderReserveUpload(encoder_,buffer,capacity_));
            if (mapped_) destination_=buffer;
            return mapped_!=nullptr;
        };
        cached_=true;
        for (auto &page:cache_)
            if (page && reserve(page.get())) return;

        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.label=sv(label_);desc.size=capacity_;desc.usage=usage_;desc.memory=At1VkMemory_Upload;
        SceneBuffer page(memlog::new_buffer(device_,&desc),memlog::del_buffer);
        if (!page || !reserve(page.get()))
            throw std::runtime_error("Cannot reserve a new Vulkan replay upload page");
        // The native reservation already owns this buffer. Retain only the
        // ordinary working set on the CPU after its last queued consumer.
        const auto empty=std::ranges::find(cache_,nullptr);
        cached_=empty!=cache_.end();
        if (cached_) *empty=std::move(page);
    }
public:
    ReplayParameterSlab(At1VkDevice device,At1VkEncoder encoder,At1VkBufferUsage usage,
                        std::span<SceneBuffer> cache,const char *label)
        :device_(device),encoder_(encoder),usage_(usage),cache_(cache),label_(label) {}
    ReplayParameterSlab(const ReplayParameterSlab &)=delete;

    bool fits_page(std::uint64_t bytes) {
        query_limits();
        return bytes<=capacity_;
    }

    template<class Write>
    NativeBufferSlice append(std::size_t bytes,std::size_t binding_range,Write write) {
        // Dynamic offsets must expose the full descriptor range, including
        // the unused tail of an indirect block.
        if (!bytes || bytes>binding_range)
            throw std::logic_error("Replay parameter payload exceeds its binding range or is empty");
        if (destination_ && binding_range>capacity_-next_ && !finish())
            throw std::runtime_error("Cannot seal a filled Vulkan replay upload page");
        if (!destination_) acquire(binding_range);
        const auto offset=next_;
        next_=std::min(capacity_,next_+align(bytes));
        std::memset(mapped_+used_,0,offset-used_);
        write(mapped_+offset);
        used_=offset+bytes;payload_+=bytes;++slices_;
        return {destination_,offset,bytes};
    }
    template<class T>
    NativeBufferSlice append(const T &value) {
        static_assert(sizeof(T)%4==0);
        return append(sizeof(T),sizeof(T),[&](auto out){std::memcpy(out,&value,sizeof(T));});
    }
    bool finish() {
        if (destination_ && !at1VkEncoderSealUpload(encoder_,destination_,used_)) return false;
        published_+=used_;destination_=nullptr;mapped_=nullptr;next_=used_=0;
        return true;
    }
    bool cached() const { return cached_; }
    unsigned slices() const { return slices_; }
    std::uint64_t payload_bytes() const { return payload_; }
    std::uint64_t copy_bytes() const { return published_+used_; }
};

// A rigid triangle reads the same camera × local chart at every corner.
class RigidTriangleChart {
    using Matrix=scene_source::Matrix;
    Matrix camera_{},local_{},chart_{};
    bool initialized_{},admitted_{};
    static bool ordinary(const Matrix &matrix,bool identity_product=false) {
        for(const auto &column:matrix)for(const auto value:column) {
            const auto magnitude=std::bit_cast<std::uint32_t>(value)&0x7fffffffu;
            if(!magnitude)continue;
            if(identity_product) {
                if(magnitude<0x00800000u || magnitude>=0x7f800000u)return false;
            } else if(magnitude<0x30800000u || magnitude>0x4e800000u)return false;
        }
        return true;
    }
public:
    const Matrix *sample(const Matrix &camera,const Matrix &local) {
        if(!initialized_ || std::memcmp(&camera,&camera_,sizeof(camera)) ||
           std::memcmp(&local,&local_,sizeof(local))) {
            initialized_=true;camera_=camera;local_=local;
            // With nonzero operands between 2^-30 and 2^30, every product
            // and intermediate sum is normal or zero. The smallest quantum
            // of the rounded products is 2^-83. Device denorm modes agree.
            constexpr Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
            // The retail map mostly uses identity locals. Its products retain
            // all normal camera exponents, including very small rotations.
            const bool identity_product=local==identity;
            admitted_=std::fegetround()==FE_TONEAREST && ordinary(camera,identity_product) &&
                (identity_product || ordinary(local));
            if(admitted_)for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row) {
                volatile float first=camera[0][row]*local[col][0];
                float sum=first;
                for(unsigned axis=1;axis<4;++axis) {
                    // GLSL model_product marks every multiply and add precise.
                    volatile float term=camera[axis][row]*local[col][axis];
                    sum=sum+term;
                }
                chart_[col][row]=sum;
            }
        }
        return admitted_ ? &chart_ : nullptr;
    }
};
// Different meshes can refer to the same local position in the same chart.
// Cache only quantities determined by these two inputs. A collision replaces
// its entry and leaves coordinate, material and submission order unchanged.
struct PackedCorner {
    rigid_math::ProjectedCorner bounds{};
    std::array<std::uint32_t,3> codes{};
    bool valid{},certified{};
};
class ProjectionCache {
    struct Slot {
        std::array<std::uint32_t,3> xyz{};
        std::uint32_t generation{};
        PackedCorner projection;
    };
    static constexpr unsigned slot_count=2048;
    std::vector<Slot> slots_;
    scene_source::Matrix chart_{};
    std::uint32_t generation_{};
public:
    void begin(const scene_source::Matrix &chart) {
        if (!generation_ || std::memcmp(&chart,&chart_,sizeof(chart))) {
            chart_=chart;
            if (++generation_==0) {
                slots_.clear();
                ++generation_;
            }
            if (slots_.empty()) slots_.resize(slot_count);
        }
    }
    const PackedCorner &project(const scene_source::Vector &v) {
        std::array<std::uint32_t,3> xyz;
        std::memcpy(xyz.data(),v.data(),sizeof(xyz));
        auto &slot=slots_[XXH32(xyz.data(),sizeof(xyz),0)%slot_count];
        if (slot.generation!=generation_ || slot.xyz!=xyz) {
            slot.xyz=xyz;
            slot.generation=generation_;
            auto &p=slot.projection;
            p.valid=rigid_math::projected_corner(chart_,v,p.bounds);
            p.certified=p.valid && rigid_math::packed_position(p.bounds,p.codes);
        }
        return slot.projection;
    }
};

struct VisualWorldUploads {
    const bool can_project=rigid_math::projection_environment();
    ProjectionCache projections;
    ReplayParameterSlab poses,vertices;
    struct SourceCorner : PackedCorner {
        std::uint32_t rgba{};
        bool colored{};
    };
    std::vector<SourceCorner> projected;
    struct SourceTriangle {
        std::array<unsigned,3> corners;
        unsigned control;
    };
    std::vector<SourceTriangle> visible_triangles;
    // Only these sampled values and image bindings reach the paired stages.
    // Keep their floating-point bit patterns, including signed zeros and NaNs.
    struct PreparedUniforms {
        scene_source::Matrix chart;
        scene_source::Vector rect,tint,uv_transform,clip,gain,eye;
        std::array<float,2> xy;
        std::array<std::uint32_t,4> info;
        bool operator==(const PreparedUniforms &other) const {return !std::memcmp(this,&other,sizeof(*this));}
    };
    PreparedUniforms last_vertex_uniforms{};
    SceneBindingKey last_vertex_resources{};
    SceneBindings vertex_bindings;
    At1VkDescriptorSet last_vertex_group{};
    std::array<std::uint32_t,2> last_vertex_offsets{};

    void bind_vertices(WorldPaint &paint,const SceneBindingKey &key,const WorldUniform &view,
            const scene_source::Matrix &chart,const WorldModelUniform &model) {
        const PreparedUniforms uniforms{chart,view.rect,view.tint,view.uv_transform,model.clip,model.color,model.eye,
            {view.xy_kind[0],view.xy_kind[1]},model.info};
        SceneBindingKey resources{};
        resources.setup=key.setup;resources.image=key.image;resources.sampler=key.sampler;
        resources.uv_left=key.uv_left;
        if (!last_vertex_group || !(last_vertex_uniforms==uniforms) || !(resources==last_vertex_resources)) {
            auto full=key;
            full.setup_offset=0;full.setup_size=AT1_VK_WHOLE_SIZE;
            // The literal attributes supply geometry and the fragment stage
            // addresses its own setup in the shared immutable page.
            full.arena=LV.dummy_buf;
            bool hit=false;
            last_vertex_group=vertex_bindings.get(full,[&]{return create_scene_material_group(full);},hit);
            if (!last_vertex_group)throw std::runtime_error("Cannot bind prepared World vertices");
            last_vertex_uniforms=uniforms;last_vertex_resources=resources;last_vertex_offsets=paint.material_offsets;
        }
        paint.material=last_vertex_group;paint.material_offsets=last_vertex_offsets;
    }

    SceneBindings materials;
    unsigned prepared_worlds{};
    std::int64_t time_ns{};
    WorldUvSamples uv_samples;
    RigidTriangleChart triangle_chart;

    // Equal sampled programs share the same dynamic offset in consecutive draw buckets.
    // The upload page stays reserved until this encoder retires.
    WorldModelUniform last_program{};
    NativeBufferSlice last_program_slice;

    NativeBufferSlice sampled_program(const WorldModelUniform &program) {
        if (!last_program_slice.buffer || program!=last_program) {
            last_program_slice=poses.append(program);
            std::memcpy(&last_program,&program,sizeof(program));
        }
        return last_program_slice;
    }

    VisualWorldUploads(At1VkDevice device,At1VkEncoder encoder,
                       std::int64_t game_time_ns)
        : poses(device,encoder,At1VkBufferUsage_Uniform|At1VkBufferUsage_Storage,LV.world_sample_pose_pages,"replay world uniform"),
          vertices(device,encoder,At1VkBufferUsage_Vertex,LV.world_vertex_pages,"prepared World vertices"),
          time_ns(game_time_ns) {}

    NativeBufferSlice prepare_vertices(const WorldInstance &node,const scene_source::Matrix &chart,
            const WorldModelUniform &model,std::uint32_t setup_words,const std::uint32_t *setup,bool uniform_texel) {
        const auto &geometry=*node.mesh->source;
        const auto emitted=std::uint64_t(node.mesh->rigid_triangles)*3u;
        if (!can_project || !emitted || !vertices.fits_page(emitted*sizeof(PairedWorldVertex)) ||
            !vertices.fits_page(std::uint64_t(geometry.count)*sizeof(SourceCorner))) return {};
        projections.begin(chart);
        projected.resize(geometry.count);
        for (unsigned i=0;i<geometry.count;++i) {
            auto &entry=projected[i];auto local=geometry.vertex(i).local;local[3]=1.f;
            entry.colored=false;
            static_cast<PackedCorner &>(entry)=projections.project(local);
        }
        const auto topology=world_index_pattern(geometry.topology);
        const auto program=model.info[0];
        const bool smooth=setup[0]&1u;
        const std::uint32_t si=0x20000000u|setup_words|((setup[41]&1048576u) ? 0x80000000u : 0u);
        const auto flags=unsigned(program==6 || program==9)*4u |
            unsigned((setup[0]&(64u|1u))==(64u|1u) && (setup[7]&7u)>1u)*16u |
            unsigned(program==7 || program==10)*256u |
            unsigned((setup[0]&2u)!=0)*512u;
        const auto color_vertex=[&](unsigned index) {
            auto &entry=projected[index];
            if(entry.colored) return true;
            const auto source=geometry.vertex(index).extra;
            std::uint32_t rgba=0;
            for (unsigned channel=0;channel<4;++channel) {
                const float value=source[channel];
                auto code=rigid_math::model_fixed<0>(value);
                if ((program==9 || program==10) && model.color[channel]!=1.f) {
                    const auto product=rigid_math::mul(rigid_math::point(value),rigid_math::point(model.color[channel]));
                    if (!rigid_math::finite(product)) return false;
                    code=rigid_math::model_fixed<0>(product.low);
                    if (code!=rigid_math::model_fixed<0>(product.high)) return false;
                } else if ((program==9 || program==10) && !std::isfinite(value)) return false;
                rgba|=(code&255u)<<(8u*channel);
            }
            entry.rgba=rgba;entry.colored=true;
            return true;
        };
        std::uint32_t size=setup[15]&65535u,texel=setup[54];
        bool solid=setup[53]==3u;
        if (uniform_texel) {
            const auto &image=*node.material->texture;
            solid=image.alpha.known && image.alpha.minimum==image.alpha.maximum;
            texel=*image.uniform_rgb_texel;
        }
        if (solid) size|=65536u;
        visible_triangles.clear();
        // The resident mesh already discarded coincident XYZ. Its surviving
        // source ordinals retain strip winding and original vertex attributes.
        for (unsigned triangle=0;triangle<node.mesh->rigid_triangles;++triangle) {
            const auto ordinal=node.mesh->rigid_ordinal(triangle);
            const auto first=ordinal*3u;
            std::array<unsigned,3> idx;
            for (unsigned i=0;i<3;++i) idx[i]=world_source_index(topology,first+i);
            const bool odd=topology==WorldIndexPattern::strip && (ordinal&1u);
            auto control=flags|unsigned(odd)*8u;
            const auto &pa=projected[idx[0]],&pb=projected[idx[1]],&pc=projected[idx[2]];
            if (!pa.valid || !pb.valid || !pc.valid) return {};
            {
                const auto visibility=rigid_math::triangle_visibility(unsigned(geometry.topology)|unsigned(odd)*256u,
                    program,model.clip,{pa.bounds,pb.bounds,pc.bounds});
                if(visibility==rigid_math::Visibility::outside) continue;
                if(visibility==rigid_math::Visibility::inside && pa.certified && pb.certified && pc.certified) {
                    control|=32u;
                } else {
                    // The device performs the authored conversions itself on this triangle.
                    // All admissible inputs to signed float-to-int must fit the conversion.
                    for (const auto *point : {&pa,&pb,&pc})
                        for (const auto &range : point->bounds.gs)
                            if (range.low<=-0x1p27f || range.high>=0x1p27f) return {};
                }
            }
            if (!color_vertex(idx[0]) || !color_vertex(idx[1]) || !color_vertex(idx[2]))
                return {};
            visible_triangles.push_back({idx,control});
        }
        // A run may still own depth or an attachment transition. Preserve
        // its empty raster semantics with a single rejected triangle.
        if (visible_triangles.empty()) visible_triangles.push_back({{0,0,0},64u});
        const auto bytes=visible_triangles.size()*3u*sizeof(PairedWorldVertex);
        return vertices.append(bytes,bytes,[&](std::byte *out) {
            auto *next=reinterpret_cast<PairedWorldVertex *>(out);
            for (const auto &[idx,control]:visible_triangles) {
                const auto &pa=projected[idx[0]];
                PairedWorldVertex v{};
                for(unsigned i=0;i<3;++i) {
                    const auto src=geometry.vertex(idx[i]);
                    v.corners[i]={src.local[0],src.local[1],src.local[2],0.f};
                }
                v.color={0u,(projected[idx[0]].rgba>>24u)|((projected[idx[1]].rgba>>24u)<<8u)|
                    ((projected[idx[2]].rgba>>24u)<<16u),size,texel};
                for(unsigned i=0;i<3;++i) {
                    const auto src=geometry.vertex(idx[i]);
                    v.color[0]=projected[idx[smooth ? i : 2u]].rgba;
                    v.stq={src.uv[0],src.uv[1],src.q,0.f};
                    v.data={si,control|i,0u,0u};
                    if(control&32u) {
                        const auto &code=projected[idx[i]].codes;
                        v.data[2]=code[0]|(code[1]<<16u);v.data[3]=code[2];
                        v.stq[3]=float(pa.codes[2]);
                    }
                    *next++=v;
                }
            }
            assert(reinterpret_cast<std::byte *>(next)==out+bytes);
        });
    }
    bool finish() { return poses.finish() && vertices.finish(); }
};

// Source and sampled World share one live attachment pass. Only effects
// that read destination data end it to capture an ordered snapshot.
class SceneRenderPass {
    At1VkRenderPass pass_{};
    At1VkEncoder pass_encoder_{};
    At1VkDescriptorSet ordered_targets_{};
    NativePassCommands commands_;
    std::array<At1VkTexture,3> views_{};
    scene_snapshot_batch::Rect render_area_{};
    bool contains_world_{},contains_effects_{},traced_visible_on_cpu_{};
    scene_snapshot_batch::AttachmentSnapshot<At1VkEncoder,At1VkTexture> color_snapshot_,exact_snapshot_;
    // Keep both native direct draws and visibility candidates in authored
    // order until an attachment dependency. A coverage gate is not a GPU
    // dependency and must not split visibility preparation into tiny passes.
    struct PendingPaint {
        WorldPaint paint;
        unsigned block{},candidate{},bucket{},capacity{},draw_capacity{},next{},first_command{};
    };
    struct PendingBlock {
        At1VkBuffer pose{},camera{};
        unsigned first{},last{},candidates{},buckets{},range_count{};
        bool needs_culling{};
        bool accepts(const WorldPaint &paint) const {
            return candidates<world_indirect_limit && pose==paint.pose_page && camera==paint.camera_page;
        }
    };
    std::vector<PendingPaint> pending_;
    std::array<PendingBlock,world_indirect_block_limit> pending_blocks_;
    WorldAttachments pending_target_{};
    At1VkEncoder pending_encoder_{};
    unsigned pending_block_count_{},pending_bucket_start_{};
    bool fixed_roster_{true};
    std::optional<ReplayParameterSlab> indirect_upload_;
    At1VkEncoder indirect_encoder_{};
    std::optional<WorldDrawBucketAudit> draw_audit_;

    void discard_pending() {
        for (const auto &item:pending_) {
            const auto &run=item.paint;
            if (run.indirect && !item.capacity) continue;
            at1VkDescriptorSetRelease(run.material);
            at1VkBufferRelease(run.vertices);
            if (run.camera) at1VkDescriptorSetRelease(run.camera);
            if (run.pose_page) at1VkBufferRelease(run.pose_page);
            if (run.camera_page) at1VkBufferRelease(run.camera_page);
        }
        pending_.clear();pending_encoder_=nullptr;
        pending_block_count_=0;
        fixed_roster_=true;
    }
    bool seal_indirect_input() {
        const bool ok=!indirect_upload_ || indirect_upload_->finish();
        indirect_upload_.reset();indirect_encoder_=nullptr;
        return ok;
    }
    template<class Write>
    NativeBufferSlice upload_indirect(At1VkEncoder encoder,std::size_t bytes,Write write) {
        if (indirect_encoder_!=encoder && !seal_indirect_input()) return {};
        if (!indirect_upload_) indirect_upload_.emplace(LV.ctx.device,encoder,At1VkBufferUsage_Storage|At1VkBufferUsage_Indirect|At1VkBufferUsage_CopySrc,
            LV.world_indirect_input_pages,"world candidate roster");
        indirect_encoder_=encoder;
        return indirect_upload_->append(bytes,sizeof(WorldIndirectBlock),write);
    }

    void end_pass(unsigned reasons=world_split_order) {
        if (!pass_) return;
        if (draw_audit_) draw_audit_->frontier(reasons);
        at1VkRenderPassEnd(std::exchange(pass_,nullptr));
        commands_.reset();
        pass_encoder_=nullptr;
        ordered_targets_=nullptr;
        contains_world_=contains_effects_=false;
    }
    void copies(At1VkEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        const auto box=run.bounds;
        const bool color=run.copy_color && !color_snapshot_.covers(encoder,target.color,target.shadow,box);
        const bool depth=run.copy_depth && !exact_snapshot_.covers(encoder,target.exact,target.depth_snapshot,box);
        depth_snapshot_reuses+=run.copy_depth && !depth;
        if (!color && !depth) return;
        end_pass(world_split_order | (depth ? world_split_depth : 0u));
        if (color) {
            copy_snapshot_box(encoder,box,target.color,target.shadow,
                              depth ? target.exact : nullptr,target.depth_snapshot);
            color_snapshot_.record(encoder,target.color,target.shadow,box);
            ++color_copies;
        } else {
            copy_snapshot_box(encoder,box,target.exact,target.depth_snapshot);
        }
        if (depth) {
            exact_snapshot_.record(encoder,target.exact,target.depth_snapshot,box);
            ++depth_copies;
        }
        copied_bytes+=box.area()*4*(unsigned(color)+unsigned(depth));
    }
    bool begin(At1VkEncoder encoder,const WorldAttachments &target,scene_snapshot_batch::Rect area={}) {
        const std::array views{target.color,target.exact,target.depth};
        // Each feedback draw can load/store only its certified pixel region.
        // An ordinary user requires the full target and its original viewport.
        const bool outside=render_area_.area() && (!area.area() || area.x<render_area_.x || area.y<render_area_.y ||
            area.x+area.w>render_area_.x+render_area_.w || area.y+area.h>render_area_.y+render_area_.h);
        if (ordered_targets_!=target.local_inputs || pass_encoder_!=encoder || views_!=views || outside)
            end_pass(world_split_order | (views_[1]!=views[1] || views_[2]!=views[2] ? world_split_depth : 0u));
        if (!pass_) {
            std::array<At1VkRenderPassColorAttachment,2> colors{
                AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            auto desc=target.pass(colors,z);
            desc.snapshotFeedback=area.area()!=0;
            desc.renderArea[0]=area.x;desc.renderArea[1]=area.y;
            desc.renderArea[2]=area.w;desc.renderArea[3]=area.h;
            render_area_=area;
            pass_=target.local_inputs ? at1VkEncoderBeginColorInputsPass(encoder,&desc,desc.colorAttachmentCount) :
                memlog::begin_render(encoder,&desc);
            if (!pass_) return false;
            pass_encoder_=encoder;
            views_=views;
            ordered_targets_=target.local_inputs;
            commands_.reset(pass_);
            if (ordered_targets_) at1VkRenderPassSetDescriptorSet(pass_,2,ordered_targets_,0,nullptr);
        }
        return true;
    }

    struct PreparedIndirect {
        unsigned candidates{},buckets{};
        At1VkDescriptorSet input{};
        std::uint32_t offset{};
        NativeBufferSlice authored_commands;
        bool owns_spill{},needs_culling{};
        ~PreparedIndirect() {
            if (owns_spill) memlog::del_group(input);
            else if (input) at1VkDescriptorSetRelease(input);
        }
    };

    bool prepare_indirect(At1VkEncoder encoder,unsigned index,PreparedIndirect &prepared,bool identity) {
        const auto &input_page=pending_blocks_[index];
        using Words=std::array<std::uint32_t,4>;
        const auto count=input_page.candidates;
        // An always-admitted block has no bounds or scissor inputs to upload.
        const unsigned candidate_words=identity ? 1u : input_page.needs_culling ? 5u : 2u;
        const unsigned ranges_begin=candidate_words*count;
        const Words header{input_page.buckets,index,ranges_begin,count};
        // An uncullable roster already established every run of equal mesh
        // ranges while enqueuing. Publish those Vulkan commands next to its
        // pose indices. No shader needs to rediscover these boundaries.
        const bool pack=identity && input_page.range_count!=input_page.buckets;
        const auto command_offset=sizeof(header)+ranges_begin*sizeof(Words);
        const auto command_bytes=pack ? (input_page.range_count+input_page.buckets)*sizeof(Words) : 0;
        const auto bytes=command_offset+(identity ? command_bytes : input_page.buckets*sizeof(Words));
        const auto slice=upload_indirect(encoder,bytes,[&](std::byte *out) {
            std::memcpy(out,&header,sizeof(header));
            auto *instances=out+sizeof(header);
            auto *visibility=instances+count*sizeof(Words);
            auto *ranges=instances+ranges_begin*sizeof(Words);
            auto at=input_page.first;
            unsigned emitted=0;
            Words draw{};
            for (unsigned i=0;i<count;++i) {
                auto &item=pending_[at];
                const auto &paint=item.paint;
                const Words instance{paint.material_offsets[0]/4,paint.camera_offset/4,paint.setup_words,paint.instance};
                std::memcpy(instances+i*sizeof(instance),&instance,sizeof(instance));
                if (pack) {
                    const bool start=item.capacity || draw[0]!=paint.count || draw[2]!=paint.first;
                    if (start) {
                        if (i) std::memcpy(ranges+emitted++*sizeof(Words),&draw,sizeof(draw));
                        draw={paint.count,0,paint.first,i};
                        if (item.capacity) {
                            item.first_command=emitted;
                            const Words counts{item.draw_capacity,item.capacity,i,0};
                            std::memcpy(ranges+(input_page.range_count+item.bucket)*sizeof(Words),&counts,sizeof(counts));
                        }
                    }
                    ++draw[1];
                } else if (!identity) {
                    const Words geometry{paint.count,paint.first,0,unsigned(paint.cull)};
                    if (input_page.needs_culling) {
                        const WorldVisibilityInput input{paint.mesh_bounds[0],paint.mesh_bounds[1],paint.scissor,geometry};
                        std::memcpy(visibility+i*sizeof(input),&input,sizeof(input));
                    } else std::memcpy(visibility+i*sizeof(geometry),&geometry,sizeof(geometry));
                    if (item.capacity) {
                        const Words range{i,item.capacity,item.draw_capacity,0};
                        std::memcpy(ranges+item.bucket*sizeof(range),&range,sizeof(range));
                    }
                }
                at=item.next;
            }
            if (pack) std::memcpy(ranges+emitted*sizeof(Words),&draw,sizeof(draw));
        });
        if (!slice.buffer) return false;
        if (pack) prepared.authored_commands={slice.buffer,slice.offset+command_offset,input_page.range_count*sizeof(Words)};
        SceneBindingKey key{};
        key.arena=slice.buffer;key.view=input_page.pose;key.program=input_page.camera;
        bool hit=false;
        const auto create=[&] {
            std::array<At1VkDescriptorSetEntry,3> entries{
                AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
            entries[0].binding=3;entries[0].buffer=key.arena;entries[0].size=sizeof(WorldIndirectBlock);
            entries[1].binding=4;entries[1].buffer=key.view;entries[1].size=AT1_VK_WHOLE_SIZE;
            entries[2].binding=5;entries[2].buffer=key.program;entries[2].size=AT1_VK_WHOLE_SIZE;
            auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            desc.layout=g_gpu.world_indirect_input;desc.entryCount=entries.size();desc.entries=entries.data();
            return memlog::new_group(LV.ctx.device,&desc);
        };
        // A spill page belongs only to this recording. Keep persistent entries
        // for reusable roster pages and pin each selected set until submission.
        const bool reusable=indirect_upload_->cached();
        const auto input=reusable ? world_candidate_bindings().get(key,{},create,hit) : create();
        if (!input) return false;
        if (reusable) at1VkDescriptorSetAddRef(input);
        else prepared.owns_spill=true;
        prepared.candidates=input_page.candidates;prepared.buckets=input_page.buckets;
        prepared.needs_culling=input_page.needs_culling;
        prepared.input=input;prepared.offset=static_cast<std::uint32_t>(slice.offset);
        return true;
    }

    bool flush_pending() {
        if (pending_.empty()) return true;
        const auto encoder=pending_encoder_;
        std::array<PreparedIndirect,world_indirect_block_limit> prepared;
        const auto blocks=pending_block_count_;
        [[maybe_unused]] const auto draw_flush=draw_trace::current ? ++draw_trace::current->indirect_flushes : 0;
        // Visibility cannot change the instance roster when every candidate
        // is unconditionally present. The same resident identity stream then
        // serves direct instancing and prepacked multi-draw commands.
        At1VkBuffer identity{};
        if (blocks && fixed_roster_) {
            if (!world_identity_roster) {
                constexpr auto indices=[] {
                    std::array<std::uint32_t,world_indirect_limit> result{};
                    for (unsigned i=0;i<result.size();++i) result[i]=i;
                    return result;
                }();
                world_identity_roster=resident_buffer(std::span<const std::uint32_t>(indices),
                    At1VkBufferUsage_Vertex,"world identity roster");
            }
            identity=world_identity_roster.get();
        }
        if (blocks && !identity) end_pass(world_split_block);
        // Upload and prepare all immutable inputs before opening either GPU
        // pass. Each dispatch owns a separate output window, so none can
        // overwrite commands that an earlier raster bucket still needs.
        for (unsigned i=0;i<blocks;++i)
            if (!prepare_indirect(encoder,i,prepared[i],identity!=nullptr)) return false;
        if (blocks && !identity) {
            // Every block owns a disjoint output window. The encoder records
            // their shared input/output dependency once before this batch.
            std::array<At1VkComputeDispatch,world_indirect_block_limit> dispatches{};
            // Roster, pose and camera are sealed host-upload pages retained by
            // the input set. Queue submission publishes their host writes.
            const At1VkComputeUse output{.buffer=g_gpu.world_indirect_commands,.writable=true};
            for (unsigned i=0;i<blocks;++i) {
                const auto &batch=prepared[i];
                auto &dispatch=dispatches[i];
                dispatch.pipeline=batch.needs_culling ? g_gpu.world_indirect_compute : g_gpu.world_indirect_compact;
                dispatch.sets[0]={g_gpu.world_indirect_output_group,0,nullptr};
                dispatch.sets[1]={batch.input,1,&batch.offset};
                dispatch.workgroups[0]=(batch.buckets+63)/64;
                dispatch.workgroups[1]=dispatch.workgroups[2]=1;
                indirect_candidates+=batch.candidates;
                indirect_buckets+=batch.buckets;++indirect_dispatches;
            }
            at1VkEncoderDispatch(encoder,dispatches.data(),blocks,&output,1);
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
            if (run.literal.buffer) {
                auto next=at+1;
                auto bytes=run.literal.size;
                while (next<pending_.size()) {
                    const auto &other=pending_[next].paint;
                    if (other.literal.buffer!=run.literal.buffer || other.literal.offset!=run.literal.offset+bytes ||
                        other.pipelines[0]!=run.pipelines[0] || other.scissor!=run.scissor ||
                        other.material!=run.material || other.material_offsets!=run.material_offsets)
                        break;
                    bytes+=other.literal.size;
                    ++next;
                }
                commands_.pipeline(run.pipelines[0]);
                commands_.binding(0,run.material,run.material_offsets.data(),run.material_offsets.size());
                commands_.binding(1,run.camera,&run.camera_offset);
                commands_.vertices(0,run.literal.buffer,run.literal.offset,bytes);
                commands_.scissor(run.scissor.data());
                commands_.draw(static_cast<unsigned>(bytes/sizeof(PairedWorldVertex)),0);
                ++native_draws;
                if (draw_audit_) draw_audit_->direct(run,first_ordinal+static_cast<unsigned>(at),1,draw_flush);
                at=next;
                continue;
            }
            if (!run.indirect) {
                const auto calls=run.paint(commands_);
                native_draws+=calls;
                if (draw_audit_) draw_audit_->direct(run,first_ordinal+static_cast<unsigned>(at),calls,draw_flush);
                ++at;
                continue;
            }
            const auto &batch=prepared[item.block];
            run.paint_bucket(commands_,batch.input,batch.offset,item.candidate,item.capacity,item.draw_capacity,
                item.bucket,item.block*world_indirect_bytes,identity,batch.authored_commands,item.first_command);
            const bool direct_instances=identity && !batch.authored_commands.buffer;
            if (identity && !direct_instances && draw_trace::current) {
                draw_trace::current->indirect_draws+=item.draw_capacity;
                draw_trace::current->indirect_visible+=item.capacity;
            }
            if (direct_instances) {
                ++native_draws;
                if (auto *frame=draw_trace::current) frame->uncullable_candidates-=item.capacity;
            }
            if (draw_audit_) draw_audit_->bucket(run,first_ordinal+static_cast<unsigned>(at),item.capacity,
                draw_flush,item.block,item.bucket,direct_instances);
            at+=item.capacity;
        }
        discard_pending();
        return true;
    }
    bool enqueue_native(At1VkEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        const auto views=std::array{target.color,target.exact,target.depth};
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
             pending_target_.local_inputs!=target.local_inputs ||
             std::array{pending_target_.color,pending_target_.exact,pending_target_.depth}!=views ||
             pending_.size()==2048 || (run.indirect && block==world_indirect_block_limit))) {
            const bool new_encoder=pending_encoder_!=encoder;
            if (!flush_pending()) return false;
            if (draw_audit_) {
                const bool new_depth=pending_target_.exact!=target.exact ||
                    pending_target_.depth!=target.depth;
                const bool new_output=new_encoder || pending_target_.color!=target.color;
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
            if (run.cull) {
                input_page.needs_culling=true;
                fixed_roster_=false;
            }
            item.candidate=input_page.candidates++;
            if (at && pending_.back().paint.indirect &&
                pending_.back().block==block && pending_.back().paint.same_bucket(run)) {
                auto &bucket=pending_[pending_bucket_start_];
                ++bucket.capacity;
                // Removing culled candidates cannot create more contiguous
                // vertex-range runs than the complete authored sequence.
                const auto &previous=pending_.back().paint;
                if (previous.first!=run.first || previous.count!=run.count) {
                    ++bucket.draw_capacity;
                    ++input_page.range_count;
                }
            } else {
                pending_bucket_start_=at;
                item.bucket=input_page.buckets++;
                ++input_page.range_count;
                item.capacity=item.draw_capacity=1;
            }
        }
        pending_.push_back(item);
        // For an indirect follower only its scalar culling data and offsets
        // enter the roster. The bucket leader owns every bound resource.
        if (run.indirect && !item.capacity) return true;
        // Bindings and arena pages can be evicted during subsequent source
        // admission. Keep exact resource identities until the encoder owns them.
        at1VkDescriptorSetAddRef(run.material);
        at1VkBufferAddRef(run.vertices);
        if (run.camera) at1VkDescriptorSetAddRef(run.camera);
        if (run.pose_page) at1VkBufferAddRef(run.pose_page);
        if (run.camera_page) at1VkBufferAddRef(run.camera_page);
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
    void interrupt_for_independent_input() {
        // UV compute and first-use parameter reservation do not touch the
        // attachments. End the native scope without invalidating snapshots
        // or draining the pending visibility/raster section.
        end_pass();
    }
    bool close(unsigned reasons=world_split_order) {
        const bool ok=flush_pending();
        end_pass(reasons);
        // External attachment users are outside this recorder's write proof.
        color_snapshot_.invalidate();
        exact_snapshot_.invalidate();
        return ok;
    }
    bool finish() {return close() && seal_indirect_input();}
    bool has_pass(At1VkEncoder encoder,At1VkTexture color,At1VkTexture exact,At1VkTexture depth) const {
        const auto views=std::array{color,exact,depth};
        if (!pending_.empty())
            return pending_encoder_==encoder &&
                std::array{pending_target_.color,pending_target_.exact,pending_target_.depth}==views;
        return pass_ && !ordered_targets_ && pass_encoder_==encoder && views_==views;
    }
    At1VkRenderPass open_effects(At1VkEncoder encoder,At1VkTexture color,At1VkTexture exact,
                                 At1VkTexture depth,bool writes_exact) {
        if (!flush_pending() || !begin(encoder,{.color=color,.exact=exact,.depth=depth})) return nullptr;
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
    bool continues_covered_field(At1VkEncoder encoder,const WorldAttachments &target,At1VkDescriptorSet input) const {
        return ordered_targets_==input && pass_encoder_==encoder && pending_.empty() &&
            views_==std::array{target.exact,target.color,target.depth};
    }
    bool begin_covered_field(At1VkEncoder encoder,const WorldAttachments &target,At1VkDescriptorSet input,
                             const At1VkColor *clear=nullptr) {
        const std::array views{target.exact,target.color,target.depth};
        if (!clear && continues_covered_field(encoder,target,input))return true;
        if (!close(world_split_order | world_split_depth))return false;
        std::array<At1VkRenderPassColorAttachment,2> colors{
            AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        auto desc=target.pass(colors,z);
        if (clear) {
            colors[0].clearValue=*clear;
            colors[0].loadOp=colors[1].loadOp=z.depthLoadOp=At1VkLoadOp_Clear;
            z.depthClearValue=0.f;
        }
        std::swap(colors[0],colors[1]);
        desc.label=sv("World framebuffer-only coverage");
        pass_=at1VkEncoderBeginColorInputPass(encoder,&desc);
        if (!pass_)return false;
        pass_encoder_=encoder;views_=views;ordered_targets_=input;commands_.reset(pass_);
        at1VkRenderPassSetDescriptorSet(pass_,2,input,0,nullptr);
        ++pass_count;
        return true;
    }
    bool record_covered_field(At1VkEncoder encoder,const WorldAttachments &target,At1VkDescriptorSet input,
                              At1VkRenderPipeline pipeline,const WorldPaint &paint,unsigned vertices) {
        if (!begin_covered_field(encoder,target,input))return false;
        commands_.pipeline(pipeline);
        commands_.binding(0,paint.material,paint.material_offsets.data(),paint.material_offsets.size());
        commands_.binding(1,paint.camera,&paint.camera_offset);
        commands_.vertices(0,paint.vertices);commands_.scissor(paint.scissor.data());
        if (paint.blend)commands_.blend(paint.blend_constant);
        commands_.draw(vertices,paint.first,paint.instance);
        ++draw_count;++native_draws;
        if (auto *frame=draw_trace::current) ++frame->visible_on_cpu;
        if (draw_audit_)draw_audit_->direct(paint,draw_count-1,1);
        return true;
    }
    bool record_map_ordered(At1VkEncoder encoder,At1VkTexture depth_view,At1VkTexture color,At1VkTexture exact,
                            At1VkDescriptorSet targets,
                            const WorldPaint &run,bool roster=false) {
        if (roster && run.literal.buffer) {
            auto prepared=run;
            prepared.indirect=false;prepared.native=true;prepared.vertices=run.literal.buffer;
            prepared.count=static_cast<unsigned>(run.literal.size/sizeof(PairedWorldVertex));
            return record(encoder,{color,exact,depth_view,nullptr,nullptr,targets},prepared);
        }
        if (roster && run.indirect) {
            return record(encoder,{color,exact,depth_view,nullptr,nullptr,targets},run);
        }
        if (g_gpu.map_ordered_local) {
            if (!flush_pending() || !begin(encoder,{color,exact,depth_view,nullptr,nullptr,targets})) return false;
            if (!contains_world_) { contains_world_=true; ++pass_count; }
        } else if (ordered_targets_!=targets || pass_encoder_!=encoder || views_[2]!=depth_view ||
                   !pending_.empty()) {
            // Adjacent feedback draws share both live images. Close before
            // an ordinary attachment user or a different owner so the
            // Vulkan recorder can publish the required access transitions.
            if (!close(world_split_order | world_split_depth)) return false;
            auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view=depth_view;
            depth.depthLoadOp=At1VkLoadOp_Load;
            depth.depthStoreOp=At1VkStoreOp_Store;
            auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
            desc.label=sv("native HiP ordered feedback");
            desc.orderedColor=color;
            desc.orderedDepth=exact;
            desc.depthStencilAttachment=&depth;
            pass_=memlog::begin_render(encoder,&desc);
            if (!pass_) return false;
            pass_encoder_=encoder;
            views_={nullptr,nullptr,depth_view};
            ordered_targets_=targets;
            commands_.reset(pass_);
            at1VkRenderPassSetDescriptorSet(pass_,2,targets,0,nullptr);
            ++pass_count;
        }
        commands_.pipeline(run.pipelines[0]);
        commands_.binding(0,run.material,run.material_offsets.data(),run.material_offsets.size());
        commands_.binding(1,run.camera,&run.camera_offset);
        commands_.vertices(0,run.vertices);
        if (roster) commands_.vertices(1,world_single_pose_roster.get());
        commands_.scissor(run.scissor.data());
        commands_.draw(run.count,run.first);
        ++draw_count;
        if (run.native) ++native_draws;
        else ++effect_draws;
        if (auto *frame=draw_trace::current) ++frame->visible_on_cpu;
        if (draw_audit_) draw_audit_->direct(run,draw_count-1,1);
        return true;
    }
    bool record(At1VkEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        if (run.native) {
            if (!enqueue_native(encoder,target,run)) return false;
        } else {
            if (!flush_pending()) return false;
            copies(encoder,target,run);
            if (!begin(encoder,target,run.copy_color || run.copy_depth ? run.bounds : scene_snapshot_batch::Rect{})) return false;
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
        const auto writes=run.copy_color || run.copy_depth ? run.bounds : scene_snapshot_batch::Rect{sc[0],sc[1],sc[2],sc[3]};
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

// Freeze the source's native raster contract once. Interpolated cameras and
// affine translations change only two parameter slices; they do not change
// material proofs, pipeline selection or immutable geometry/texture bindings.
// Keep this slot when a WorldInstance is recycled, so steady-state source
// publication does not allocate another preparation object for every draw.
struct WorldPreparedNative {
    WorldPaint paint;
    pc_material::Material material;
    SceneBindingKey key;
    At1VkDescriptorSet source_group{},sample_group{};
    At1VkBuffer sample_pose_page{};
    unsigned vertices{},instances{};
    bool ready{};

    WorldPreparedNative()=default;
    WorldPreparedNative(const WorldPreparedNative &)=delete;
    ~WorldPreparedNative() { reset(); }
    void reset() {
        if (source_group) at1VkDescriptorSetRelease(std::exchange(source_group,nullptr));
        if (sample_group) at1VkDescriptorSetRelease(std::exchange(sample_group,nullptr));
        for (auto &pipeline:paint.pipelines)
            if (pipeline) at1VkRenderPipelineRelease(std::exchange(pipeline,nullptr));
        sample_pose_page=nullptr;ready=false;
    }
    void prepare(const WorldPaint &source,const pc_material::Material &contract,
                 const SceneBindingKey &binding,unsigned vertex_count,unsigned instance_count) {
        reset();
        paint=source;material=contract;key=binding;
        vertices=vertex_count;instances=instance_count;
        source_group=source.material;
        at1VkDescriptorSetAddRef(source_group);
        for (const auto pipeline:paint.pipelines) if(pipeline) at1VkRenderPipelineAddRef(pipeline);
        ready=true;
    }
};

void WorldDrawPreparation::republish() {
    held_local.reset();source_pc_proof.reset();panorama.reset();pending_source_pose=true;
    if(prepared_native)prepared_native->reset();
    // Preserve the immutable slice until the new chart has been evaluated.
}
void reset_world_preparation(WorldInstance &node) {
    node.preparations.visual.republish();
    if(node.preparations.physical)node.preparations.physical->republish();
}

pc_material::Proof world_pc_proof(const WorldInstance &node,
        const SceneWorldDraw &sample,const WorldDrawParameters &state,const WorldModelUniform &program,
        WorldDrawPreparation &preparation) {
    // A held pose owns immutable opacity inputs, including the decoded view.
    const bool source=&sample==&node.source && &state==&preparation.state && &program==&node.program_state;
    if (source && preparation.source_pc_proof) return *preparation.source_pc_proof;
    const auto &material=*node.material;
    const auto &raster=material.authored;
    pc_material::Inputs inputs{.dual_source=g_gpu.pc_dual_source};
    pc_material::AlphaRange atlas_alpha;
    bool only_zero_can_fail=false;
    pc_material::AlphaRange point_ink;
    if (raster.needs_opacity()) {
        auto vertices=pc_material::AlphaRange{node.mesh->alpha_min,node.mesh->alpha_max,true};
        if (state.floor_info[0]) vertices=pc_material::AlphaRange::constant(128);
        else if (program.info[1]) {
            if (program.info[0]==3 || program.info[0]==4)
                vertices=pc_material::model_alpha(program.coefficients[0][3],program.coefficients[0][3]);
            else vertices=pc_material::model_alpha(node.mesh->model_alpha_min,node.mesh->model_alpha_max,
                program.info[0]==9 || program.info[0]==10 ? program.color[3] : 1.f);
        }
        const auto texture=material.replacement ? material.replacement->texture : node.sampled_texture();
        const auto tint=sample.object.tint>>24;
        inputs.source_alpha=pc_material::shaded_alpha(raster,
            texture ? texture->alpha : pc_material::AlphaRange{},vertices,tint);
        // With unfiltered level-zero stock texels the sampled opacity is
        // exactly 0 or 128. A failed FB_ONLY/RGB_ONLY sample can disappear
        // when its source weight is zero. Check the nonzero texel against
        // the sampled pose's full vertex/tint range before dropping a gate.
        constexpr unsigned point_bounds=4u|32u|262144u; // clamp UV or texel address, preserve the fetched value
        if (raster.tests_opacity() && texture && texture->binary_level_zero && !material.replacement && !node.sampled_surface &&
            !(material.setup[41]&~point_bounds) && !material.setup[52] && !(raster.flags&16384u) &&
            (raster.texture_opacity==pc_material::TextureOpacity::modulate ||
             raster.texture_opacity==pc_material::TextureOpacity::replace)) {
            const auto opaque=pc_material::shaded_alpha(raster,pc_material::AlphaRange::constant(128),vertices,tint);
            only_zero_can_fail=(raster.alpha_fail==1 || raster.alpha_fail==3) &&
                !pc_material::passes_alpha(raster.alpha,0,raster.reference) &&
                pc_material::coverage(raster.alpha,raster.reference,opaque)==1;
            if(sample.native_image && !material.setup[41])point_ink=opaque;
        }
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
    proof.zero_only_failure=only_zero_can_fail;
    if (proof.coverage_outcome==-1 && point_ink.known) {
        const int transparent=pc_material::passes_alpha(raster.alpha,0,raster.reference);
        const int ink=pc_material::coverage(raster.alpha,raster.reference,point_ink);
        if (ink==transparent) proof.coverage_outcome=ink;
        else if (!transparent && ink==1) {
            proof.zero_only_failure=true;
            proof.unit_only_pass=point_ink==pc_material::AlphaRange::constant(128);
        }
    }
    if (proof.coverage_outcome==-1 && atlas_alpha.known) {
        proof.atlas_coverage=pc_material::coverage(raster.alpha,raster.reference,atlas_alpha);
        // A palette may have overbright entries elsewhere. This original
        // cell's entire filter footprint, including its neighbours, is zero.
        if (proof.atlas_coverage==0 && !atlas_alpha.maximum && raster.color_mask==7 &&
            raster.blend_a==0 && raster.blend_b==1 && raster.blend_c==0 && raster.blend_d==1 &&
            node.sampled_texture()==material.texture && sample.native_image==material.native_image && !sample.replacement) {
            proof.zero_source_weight=true;
            proof.bounded_source_weight=true;
        }
    }
    if (source) preparation.source_pc_proof=proof;
    return proof;
}

const WorldMaterialPlan &world_pc_material(const WorldInstance &node,
        const SceneWorldDraw &sample,const WorldDrawParameters &state,const WorldModelUniform &program,bool physical=false) {
    auto &owner=*node.material;
    auto &plans=owner.plans(physical);
    if (!owner.authored.pose_dependent()) return plans.variants[0];
    const auto proof=world_pc_proof(node,sample,state,program,node.preparation(physical));
    auto &current=plans.variants[plans.current];
    if (current.proof==proof) return current;
    const auto alternate=1u-plans.current;
    auto &other=plans.variants[alternate];
    if (other.proof!=proof) {
        const auto compiled=pc_material::compile_proven(owner.authored,proof);
        if (current.material==compiled) {
            current.proof=proof;
            return current;
        }
        if (other.material!=compiled) other=WorldMaterialPlan{compiled,{}};
        other.proof=proof;
    }
    plans.current=alternate;
    return other;
}

bool world_uses_pc_material(const pc_material::Material &material,const SceneDepth &depth,
        std::uint32_t mask) {
    // An empty pass layout cannot observe the incoming depth. It stays empty
    // even after a writer changed the target's raw depth comparison domain.
    return g_native_color_state && material.hardware() && (!material.pass_count || !material.uses_depth() ||
        (mask<=0xffffffu && depth.supports_native_compare(mask)));
}

bool field_rectangle_chart(const WorldDrawParameters &state,const scene_source::Camera &camera);

bool apply_world_coverage(WorldPaint &paint,const WorldInstance &node,const pc_material::Material &material,
        const SceneWorldDraw &draw,const WorldDrawParameters &state,
        const scene_source::Camera &camera,qmap_alpha_support::RasterCoverage &coverage) noexcept {
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    constexpr scene_source::Basis billboard{identity[0],identity[1],identity[2]};
    // The scissor trims raster work on the two native opacity outcomes. It
    // leaves their order, original mesh, sample interpolants and depth tests
    // intact. A sampled projection outside this affine billboard chart uses
    // its full asset bounds.
    const auto &sample=draw.object;
    // The two triangles of a certified rectangle own disjoint samples. Each
    // gate can draw the complete mesh without interleaving per triangle.
    // Recheck the camera on every sampled pose, including a prepared mesh.
    if (paint.paired_coverage && node.mesh->rectangle_pair && !sample.program &&
        sample.space!=scene_source::WorldSpace::particle && !state.parameters[2] &&
        !state.floor_info[0] && !state.floor_info[1] && field_rectangle_chart(state,camera))
        paint.paired_coverage=false;
    const auto &owner=*node.material;
    if(!owner.qmap_support || draw.native_image!=owner.native_image || draw.replacement ||
       material.intent!=pc_material::Intent::source_over || material.pass_count!=2 ||
       sample.geometry!=owner.qmap_geometry || sample.uv_transform!=std::array{1.f,1.f,0.f,0.f} ||
       sample.space!=scene_source::WorldSpace::billboard || sample.model!=identity ||
       sample.source.billboard!=billboard || sample.program || sample.floor_plane_count || state.parameters[2]!=0.f)return true;
    const auto &asset=*owner.qmap_support;
    if(!asset.count)return false;
    const auto crop=[&](const auto &bounds) {
        return qmap_alpha_support::project({bounds,asset.outer.original},state.billboard[3],camera,state.rect,
                                           state.parameters[1],state.xy_kind,paint.scissor);
    };
    paint.scissor=crop(asset.outer.support);
    if(asset.count==2) {
        coverage=qmap_alpha_support::raster_coverage(crop(asset.regions[0]),crop(asset.regions[1]),paint.scissor);
        if(!coverage.count)return false;
        if(coverage.count==1)paint.scissor=coverage.strips[0];
    }
    return paint.scissor[2] && paint.scissor[3];
}

bool record_model_coverage(At1VkEncoder encoder,SceneRenderPass &pass,const WorldAttachments &target,
        WorldPaint paint,const WorldUniform &state,const WorldModelUniform &model,
        const scene_source::WorldGeometry &mesh) {
    constexpr unsigned batch_limit=8;
    constexpr unsigned triangle=3;
    const auto vertices=paint.count;
    const auto &sc=paint.scissor;
    const scene_snapshot_batch::Rect full{sc[0],sc[1],sc[2],sc[3]};
    WorldSnapshotProjection projection(state,model);
    std::array<WorldSnapshotProjection::Primitive,batch_limit> primitives;
    unsigned first=0, size=0, ordered=0;
    const auto record=[&](unsigned begin,unsigned end,bool paired) {
        paint.paired_coverage=paired;
        paint.first=begin*triangle;paint.count=(end-begin)*triangle;
        return pass.record(encoder,target,paint);
    };
    const auto flush=[&] {
        // Two whole-gate draws beat alternating gates only when a span of
        // several triangles is independent. Coalesce uncertain spans into
        // the original paired range rather than introducing a new split.
        if (size<3)return true;
        if (ordered<first && !record(ordered,first,true))return false;
        ordered=first+size;
        return record(first,ordered,false);
    };
    for (unsigned at=0;at<vertices/triangle;++at) {
        auto primitive=projection.primitive(full,state,mesh,at);
        if (size && (size==batch_limit || !std::ranges::all_of(std::span(primitives).first(size),
                [&](const auto &prior) { return WorldSnapshotProjection::disjoint(prior,primitive,mesh); }))) {
            if (!flush())return false;
            size=0;
        }
        if (!size)first=at;
        primitives[size++]=std::move(primitive);
    }
    return flush() && (ordered==vertices/triangle || record(ordered,vertices/triangle,true));
}

void mark_world_depth(SceneDepth &depth,const WorldInstance &node,const WorldPaint &paint,
                      const auto &write_bounds) {
    const auto &sc=paint.scissor;
    scene_snapshot_batch::Rect bounds{sc[0],sc[1],sc[2],sc[3]};
    if (!bounds.area()) return;
    // Only spend CPU projection work on a depth owner with real integer
    // demand. Reduced authored scissors already bound the hardware writes.
    // Visibility may stop at the first covered corner and return the entire
    // scissor. Export needs the conservative write footprint, including
    // every projected corner and the same rounding proof as slot repair.
    if (sc==node.scissor && depth.needs_depth_bounds(bounds)) {
        bounds=write_bounds();
        if (!bounds.area()) return;
    }
    depth.mark_native_depth_write(node.material->setup[23],true,bounds);
}

bool can_use_stock_level_zero(const WorldMaterial &material) {
    const auto &words=material.setup;
    if (!(words[0]&2u)) return true; // untextured color never enters the sampler
    if (!material.native_image || material.replacement || words[52] || (words[41]&surface_sampling_charts)) return false;
    // The native anisotropic footprint is only enabled for direct color.
    // Indexed atlases retain their authored bilinear taps at every scale.
    const auto format=words[14];
    const bool direct=format==PSMCT32 || format==PSMCT24 || format==PSMCT16 || format==PSMCT16S;
    return !direct || words[41]!=1048576u || !(words[0]&16384u);
}

At1VkDescriptorSet covered_depth_input(At1VkTexture texture,At1VkDescriptorSet &input) {
    if (!input && texture) {
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entry.binding=6;entry.textureView=texture;
        auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        desc.layout=g_gpu.local_color_layout;desc.entryCount=1;desc.entries=&entry;
        input=memlog::new_group(LV.ctx.device,&desc);
    }
    return input;
}

// Both the attachment blend and the signed ordered blend can address this
// complete decoded view by repeating normalized ST/Q across the two axes.
bool decoded_repeat_modulate_texture(const WorldMaterial &owner) {
    const auto &w=owner.setup;
    const unsigned flags=16u|8192u|16384u; // ST/Q, TCC, linear
    if (!owner.native_image || owner.native_image->levels!=1 || (w[0]&flags)!=(8192u|16384u) ||
        (w[7]&0x0f300000u) || (w[41]&~1048576u)) return false;
    return owner.native_image->width==(1u<<(w[15]&15u)) &&
           owner.native_image->height==(1u<<((w[15]>>8)&15u));
}

bool can_share_paired_roster(const SceneDepth &depth) {
    return g_gpu.world_indirect && g_gpu.pc_dual_source && g_gpu.covered_field_module &&
        g_gpu.paired_roster_layout && g_gpu.map_ordered_local &&
        depth.integer && depth.exact_float_view && depth.z16_range && !depth.integer_pending();
}

bool prepare_local_roster(WorldPaint &paint,const WorldInstance &node,const NativeBufferSlice &pose,
        SceneBindings &bindings,const pc_material::Material &material,const pc_material::CoveragePass &coverage,
        PairedMaterial mode) {
    if (!paint.literal.buffer && paint.pose_page && paint.camera_page) {
        // The instance roster supplies this draw's real pose and setup offsets.
        // Its material descriptor covers their full immutable setup page.
        auto &key=paint.indirect_key;
        key.setup_offset=0;key.setup_size=AT1_VK_WHOLE_SIZE;
        bool hit=false;
        paint.material=bindings.get(key,[&]{return create_scene_material_group(key);},hit);
        if(!paint.material)return false;
        paint.indirect=true;paint.native=true;paint.cull=false;
        paint.copy_color=paint.copy_depth=false;
    } else if (!paint.literal.buffer) {
        paint.camera=ordered_rigid_pose(pose,bindings);
        paint.camera_offset=0;
    }
    paint.count=3u*node.mesh->rigid_triangles;
    paint.pipelines[0]=pc_pipeline_for(material,coverage,WorldPath::unlit_model,false,PipelineUse::Draw,
        true,false,true,false,true,false,mode,paint.literal.buffer!=nullptr);
    return paint.camera && paint.pipelines[0];
}

// Evaluate both opacity outcomes in primitive order. A failed gate preserves
// the previous D32, including fractional values imported by a render surface.
std::optional<bool> record_ordered_coverage(WorldPath path,At1VkEncoder encoder,SceneRenderPass &pass,Gen &target,
        const WorldInstance &node,const WorldDrawParameters &state,const pc_material::Material &material,WorldPaint &paint,
        At1VkTexture color,At1VkTexture floating,unsigned vertices,unsigned instances,
        bool physical,const auto &write_bounds,const NativeBufferSlice &pose,SceneBindings &bindings,
        const qmap_alpha_support::RasterCoverage &coverage,const auto &prepare_vertices) {
    using Gate=pc_material::Gate;
    auto &depth=*target.depth_owner;
    const auto &a=material.passes[0],&b=material.passes[1];
    const auto &object=node.source.object;
    const bool billboard=path==WorldPath::field && object.source.version==scene_source::qmap_version &&
        !object.program && object.space==scene_source::WorldSpace::billboard && node.mesh->unit_w &&
        state.xy_kind[3]<2.f && vertices==6;
    const bool triangles=(path==WorldPath::model || path==WorldPath::unlit_model) &&
        paint.paired_coverage && node.mesh->arity==3 && state.xy_kind[3]==0.f;
    if (!g_gpu.covered_field_module || (!billboard && !triangles) || instances!=1 ||
        node.material->replacement || node.sampled_surface ||
        !depth.z16_range ||
        !(at1VkTextureGetUsage(depth.integer)&At1VkTextureUsage_InputAttachment) ||
        node.material->setup[23]!=0xffffu || material.pass_count!=2 || paint.indirect ||
        material.depth==pc_material::DepthCompare::always || a.gate!=Gate::passed || b.gate!=Gate::failed ||
        a.color_mask!=7 || b.color_mask!=a.color_mask || !a.depth_write || b.depth_write ||
        a.alpha_only || b.alpha_only || a.dual_source || b.dual_source) return {};
    if (!depth.exact_float_view && !(at1VkTextureGetUsage(floating)&At1VkTextureUsage_TextureBinding))return {};
    // A fractional import may still own independent raw samples. Its local
    // raster reads must not repurpose that canonical raw attachment.
    auto *scratch=!depth.exact_float_view && !depth.raster_supplies_integer() ?
        &replay_feedback(physical,target.w,target.h) : nullptr;
    const auto local_depth=scratch ? scratch->raster_input() : depth.integer;
    const auto input=covered_depth_input(local_depth,scratch ? scratch->qmap_input : depth.local_input);
    const WorldAttachments target_views{color,local_depth,floating};
    if (!input)return false;
    if (!depth.exact_float_view) {
        if (!pass.continues_covered_field(encoder,target_views,input)) {
            if (!pass.close(world_split_depth))return false;
            NativeDepthSync::CachedGroup transient;
            native_depth_sync.sync_authored_depth(encoder,floating,local_depth,{0,0,unsigned(target.w),unsigned(target.h)},
                true,scratch ? transient : depth.export_binding,true);
            if (!scratch)depth.mark_native_depth_write(0xffffu,true);
        }
    } else if (depth.integer_pending()) {
        if (!depth.raster_supplies_integer())return {};
        if (!pass.close(world_split_depth))return false;
        depth.ensure_integer(encoder,target.w,target.h,floating);
    }
    const auto &owner=*node.material;
    const bool stock=can_use_stock_level_zero(owner);
    using namespace pc_material;
    const auto &raster=owner.authored;
    const bool repeat=stock && path==WorldPath::unlit_model && node.sampled_texture()==owner.texture &&
        (raster.flags&(2u|4u))==2u &&
        raster.alpha==AlphaCompare::greater_equal && !raster.blend_c &&
        material.depth==DepthCompare::greater_equal && material.premultiply==Premultiply::weight &&
        material.source==pc_material::Factor::one && material.destination==pc_material::Factor::inverse_source_alpha &&
        decoded_repeat_modulate_texture(owner);
    if (repeat && material.operation==Operation::add && can_share_paired_roster(depth)) {
        if (const auto targets=target.bind_ordered_feedback(color)) {
            prepare_vertices();
            if (!prepare_local_roster(paint,node,pose,bindings,material,a,PairedMaterial::coverage)) return false;
            pass.audit_object(node,depth,material,&paint,paint.count,instances,"ordered_coverage_paired");
            if (!pass.record_map_ordered(encoder,floating,color,depth.integer,targets,paint,true)) return false;
            depth.native_write(true,0xffffu);
            return true;
        }
    }
    const auto pipeline=pc_pipeline_for(material,a,path,false,PipelineUse::Draw,false,true,
        stock,!depth.exact_float_view,false,repeat);
    if (!pipeline)return false;
    pass.audit_object(node,depth,material,&paint,vertices,instances,"ordered_coverage");
    if(coverage.count>1) {
        const auto outer=paint.scissor;
        for(const auto &strip:std::span(coverage.strips).first(coverage.count)) {
            paint.scissor=strip;
            if(!pass.record_covered_field(encoder,target_views,input,pipeline,paint,vertices))return false;
        }
        paint.scissor=outer;
    } else if(!pass.record_covered_field(encoder,target_views,input,pipeline,paint,vertices))return false;
    if (scratch)mark_world_depth(depth,node,paint,write_bounds);
    return true;
}

bool record_prepared_world(At1VkEncoder encoder,SceneRenderPass &world_pass,
        SceneBindings &transient_bindings,const WorldInstance &node,const WorldDrawPreparation &preparation,WorldPreparedNative &prepared,Gen &target,
        At1VkTexture color,At1VkTexture depth_view,
        const scene_source::Camera &sample_camera,bool room_visible,bool physical,const auto &write_bounds,const auto &own_raster) {
    auto paint=prepared.paint;
    if (room_visible && prepared.vertices<=6) paint.cull=false;
    qmap_alpha_support::RasterCoverage coverage;
    if(!apply_world_coverage(paint,node,prepared.material,node.source,preparation.state,sample_camera,coverage)) {
        world_pass.audit_object(node,*target.depth_owner,prepared.material,nullptr,0,0,"empty_bounds");
        return true;
    }
    const auto &uniform=preparation.uniform.slice;
    paint.material_offsets[0]=static_cast<std::uint32_t>(uniform.offset);
    if(paint.indirect) paint.pose_page=uniform.buffer;
    if(paint.indirect || world_pass.audits_draws()) {
        paint.indirect_key.view=uniform.buffer;
    }
    bool hit=true;
    if(uniform.buffer!=prepared.key.view) {
        if(!prepared.sample_group || prepared.sample_pose_page!=uniform.buffer) {
            auto key=prepared.key;key.view=uniform.buffer;
            const auto &texture=node.material->replacement ? node.material->replacement->texture : node.sampled_texture();
            const auto create=[&]{return create_scene_material_group(key);};
            const auto group=node.sampled_surface || node.sampled_texture()!=node.material->texture ?
                transient_bindings.get(key,create,hit) : world_scene_bindings().get(key,texture,create,hit);
            if(!group)return false;
            at1VkDescriptorSetAddRef(group);
            if(prepared.sample_group)at1VkDescriptorSetRelease(prepared.sample_group);
            prepared.sample_group=group;prepared.sample_pose_page=uniform.buffer;
        }
        paint.material=prepared.sample_group;
    }
    world_pass.binding_audit.record(hit);
    const auto *camera=world_camera_parameters(sample_camera);
    if(!camera)return false;
    paint.camera=camera->group.get();
    paint.camera_offset=static_cast<std::uint32_t>(camera->slice.offset);
    if(paint.indirect)paint.camera_page=camera->slice.buffer;
    if (const auto folded=record_ordered_coverage(WorldPath::field,encoder,world_pass,target,node,preparation.state,prepared.material,paint,
            color,depth_view,prepared.vertices,prepared.instances,physical,write_bounds,uniform,transient_bindings,coverage,[]{})) {
        if(*folded)own_raster(paint);
        return *folded;
    }
    world_pass.audit_object(node,*target.depth_owner,prepared.material,&paint,prepared.vertices,prepared.instances,"prepared");
    const WorldAttachments attachments{color,nullptr,depth_view,nullptr,nullptr};
    const auto first=paint.first;
    for(paint.instance=0;paint.instance<prepared.instances;++paint.instance)
        for(paint.first=first;paint.first<first+prepared.vertices;paint.first+=paint.count)
            if(!world_pass.record(encoder,attachments,paint))return false;
    own_raster(paint);
    if(paint.writes&scene_snapshot_batch::depth)
        mark_world_depth(*target.depth_owner,node,paint,write_bounds);
    return true;
}

// The ordinary stock sampler uses native filtered RGBA exactly when the
// decoded view matches TEX0, no discrete alpha decision remains and the
// material uses the two repeat axes. Keep other passes on their full ABI.
bool repeat_modulate_material(const WorldMaterial &owner,const pc_material::Material &material) {
    const auto &w=owner.setup;
    using namespace pc_material;
    if (material.pass_count!=1 || material.passes[0].gate!=Gate::all || material.passes[0].alpha_only ||
        !material.uses_depth() || material.exact_texel_filter ||
        (material.premultiply!=Premultiply::none && material.premultiply!=Premultiply::weight) ||
        (w[0]&(4u|4096u)) || ((w[7]>>16)&3u)!=0) return false;
    if (!(w[0]&2u)) return true;
    return decoded_repeat_modulate_texture(owner);
}

bool world_pc_pipelines(const WorldInstance &node,const WorldMaterialPlan &plan,
        WorldPath path,std::array<At1VkRenderPipeline,4> &out,bool paired_depth=false) {
    const auto &material=plan.material;
    auto &resident=paired_depth ? plan.paired_repeat : plan.pipelines[static_cast<unsigned>(path)];
    if (!resident[0] && material.pass_count) {
        std::array<At1VkRenderPipeline,4> pipelines{};
        const bool indirect=g_gpu.world_indirect && material.pass_count==1;
        const bool stock=can_use_stock_level_zero(*node.material);
        const bool repeat_modulate=indirect && stock && g_gpu.pc_dual_source && path==WorldPath::unlit_model &&
            repeat_modulate_material(*node.material,material);
        for(unsigned i=0;i<material.pass_count;++i) {
            pipelines[i]=pc_pipeline_for(material,material.passes[i],path,bool(node.material->replacement),PipelineUse::Draw,
                indirect,false,stock,false,repeat_modulate,false,
                paired_depth ? PairedMaterial::ordinary : PairedMaterial::none);
            if(!pipelines[i])return false;
        }
        resident=pipelines;
    }
    out=resident;
    return true;
}

// A separable affine chart maps the four local corners to two raster X
// and two raster Y values, even after native subpixel quantization. Hardware
// rasterization owns the common diagonal once, including at viewport edges.
bool field_rectangle_chart(const WorldDrawParameters &state,const scene_source::Camera &camera) {
    // These bounds keep every shader product/sum and its 12.4 scaling finite.
    const auto bounded=[](const scene_source::Matrix &m) {
        for (const auto &col:m) for (float value:col)
            if (!(value>=-65536.f && value<=65536.f)) return false;
        return true;
    };
    const auto affine=[&](const scene_source::Matrix &m) {
        return bounded(m) && m[0][1]==0 && m[0][2]==0 && m[0][3]==0 &&
               m[1][0]==0 && m[1][2]==0 && m[1][3]==0 && m[2][3]==0 && m[3][3]==1;
    };
    if (!affine(state.model) || !affine(camera.projection)) return false;
    if ((unsigned(state.xy_kind[2])&1u)!=0) return affine(camera.view);
    // Billboard X and Y come from the independent authored axes. The view
    // transforms only the constant anchor in this shader path.
    return affine(state.billboard) && bounded(camera.view) && camera.view[0][3]==0 && camera.view[1][3]==0 &&
           camera.view[2][3]==0 && camera.view[3][3]==1;
}

// Bound rigid HiP meshes without walking all of their triangles. Small batches
// use per-triangle bounds; deformed or expanded positions need their scissor.
// Every admitted primitive uses the same mesh source and evaluated uniforms
// as the draw below, including a change of resource at the sampled time.
std::optional<scene_snapshot_batch::Rect> projected_triangle_writes(const WorldInstance &node,
        const SceneWorldDraw &sample,const scene_source::Camera &camera,const WorldDrawParameters &state,
        const WorldModelUniform &model) {
    using Box=scene_snapshot_batch::Rect;
    using Topology=scene_source::WorldTopology;
    const auto &mesh=*node.mesh->source;
    if(sample.object.space==scene_source::WorldSpace::particle || (node.mesh->count>24 && !model.info[1]) ||
       !WorldSnapshotProjection::supports(state) ||
       (mesh.topology!=Topology::triangles && mesh.topology!=Topology::strip && mesh.topology!=Topology::fan))return {};
    std::optional<WorldSnapshotProjection> projection;
    if (model.info[1]) {
        if (!WorldSnapshotProjection::supports(state,model))return {};
        projection.emplace(state,model);
    } else {
        if (sample.object.space!=scene_source::WorldSpace::world || !node.mesh->unit_w ||
            !WorldSnapshotProjection::supports_field(state,camera))return {};
        projection.emplace(state,camera);
    }
    const auto &s=node.scissor;
    const Box scissor{s[0],s[1],s[2],s[3]};
    if (node.mesh->count>24)return projection->rigid_bounds(scissor,state,*node.mesh);
    Box area{};
    for(unsigned i=0;i<node.mesh->count/3;++i) {
        const auto part=projection->primitive<true>(scissor,state,mesh,i).footprint.bounds;
        if(part.area()) area=scene_snapshot_batch::unite(area,part);
    }
    return area;
}

// Only the non-particle, immutable local sampler returns the original draw.
// Panorama extension also depends on the output's widescreen mode.
const WorldDrawParameters &sampled_world_uniform(std::optional<WorldDrawParameters> &evaluated,
        const WorldInstance &node,const SceneWorldDraw &sample,const Gen &target,bool physical=false) {
    auto &preparation=node.preparation(physical);
    // A source can be overwritten or retired without ever being sampled.
    // Bind its reference pose to the first actual viewport. Later viewports
    // and interpolated poses take the normal evaluation and comparison below.
    if(preparation.pending_source_pose) {
        const auto state=world_uniform(node.source,target,*node.mesh,node.skin_prefix.get());
        // Only the last owner can recycle this instance. Its uniform slice
        // can survive the next publication if the complete pose still agrees.
        if(preparation.uniform && preparation.state!=state)preparation.uniform={};
        preparation.state=state;
        preparation.pending_source_pose=false;
        if(&sample==&node.source)return preparation.state;
    }
    const std::array rect{float(target.logical_w),float(target.logical_h),float(target.h),target.x_scale};
    if(&sample!=&node.source || !preparation.held_local.value_or(false) || preparation.state.rect!=rect ||
       preparation.state.parameters[1]!=float(target.w) || sample.object.panorama_edge!=scene_source::PanoramaEdge::none)
        evaluated=world_uniform(sample,target,*node.mesh,node.skin_prefix.get());
    return evaluated && !(*evaluated==preparation.state) ? *evaluated : preparation.state;
}

void resolve_world_texture(const WorldInstance &node) {
    auto &material=*node.material;
    if(node.texture || !material.native_image || material.replacement)return;
    if (!material.texture) {
        material.texture=native_texture_decoder.acquire(*material.native_image);
        if (material.texture->uniform_rgb_texel && (material.setup[0]&2u) &&
            can_use_stock_level_zero(material) && decoded_repeat_modulate_texture(material)) {
            auto words=material.setup;
            const auto alpha=material.texture->alpha;
            words[53]=alpha.known && alpha.minimum==alpha.maximum ? 3u : 1u;
            words[54]=*material.texture->uniform_rgb_texel;
            std::tie(material.uniform_texel_buffer,material.uniform_texel_words)=resident_world_material(words);
        }
        if (material.atlas_taps) {
            const auto [left,top,right,bottom]=*material.atlas_taps;
            material.atlas_alpha=material.texture->atlas_opacity.range(left,top,right,bottom);
        }
        if(material.qmap_chart) {
            if(const auto support=material.texture->atlas_opacity.support(*material.qmap_chart)) {
                const auto &geometry=*material.qmap_geometry;
                if(auto shape=qmap_alpha_support::local_coverage(geometry,qmap_alpha_support::source_uv(geometry),*support))
                    material.qmap_support=std::make_unique<const qmap_alpha_support::LocalCoverage>(*shape);
            }
        }
    }
}

const WorldParameters &world_source_parameters(WorldDrawPreparation &preparation,
        const scene_source::Matrix *chart=nullptr,const WorldUniform *panel=nullptr) {
    if(panel)chart=&panel->billboard;
    if(chart) {
        const auto edge=panel ? panel->parameters[2] : 0.f;
        if(!preparation.uniform || !preparation.uploaded_chart || preparation.uploaded_edge!=edge ||
           std::memcmp(&*preparation.uploaded_chart,chart,sizeof(*chart))) {
            WorldUniform packed=preparation.state;
            packed.billboard=*chart;
            packed.parameters[2]=edge;
            preparation.uniform=upload_world_parameters(packed);
            preparation.uploaded_chart=*chart;
            preparation.uploaded_edge=edge;
        }
    } else if(!preparation.uniform || preparation.uploaded_chart) {
        preparation.uniform=upload_world_parameters(preparation.state);
        preparation.uploaded_chart.reset();
    }
    return preparation.uniform;
}

bool record_world_instance(At1VkEncoder encoder,SceneRenderPass &world_pass,SceneBindings &transient_bindings,
        const WorldInstance &node,
        const SceneWorldDraw &sample,const scene_source::Camera &sample_camera,Gen &target,At1VkTexture color,
        At1VkTexture depth_view,bool exact_attachment_compare,const WorldModelUniform &sampled_program,
        VisualWorldUploads &uploads,
        std::optional<scene_snapshot_batch::Rect> *content_bounds=nullptr,bool room_visible=false,
        scene_snapshot_batch::Rect *suffix=nullptr,bool physical=false,std::uint64_t field_samples_in_use=0) {
    auto &preparation=node.preparation(physical);
    if (draw_trace::current) [[unlikely]] {
        ++draw_trace::current->source_objects;
        world_pass.begin_object();
    }
    std::optional<WorldDrawParameters> evaluated;
    const auto &state=sampled_world_uniform(evaluated,node,sample,target,physical);
    const bool held=&state==&preparation.state;
    auto &depth=*target.depth_owner;
    const auto id=sampled_program.info[0];
    const bool rigid_unlit=sampled_program.info[1] && (id==6 || id==7 || id==9 || id==10);
    const bool particle=(unsigned(state.xy_kind[2])&4u)!=0;
    using Box=scene_snapshot_batch::Rect;
    const auto &clip=node.scissor;
    const Box full{clip[0],clip[1],clip[2],clip[3]};
    const scene_source::Matrix *triangle_chart=nullptr;
    if (rigid_unlit && !particle && !state.parameters[2] && !state.floor_info[0] &&
        (state.xy_kind[3]==0.f || state.xy_kind[3]==2.f)) {
        // Both raster routes apply HiP clipping before material or sampled
        // UV evaluation. Keep draw diagnostics available for rejected owners.
        const char *reason=nullptr;
        // A GPU may flush subnormal positions to zero. With an unbounded
        // matrix that can move a corner across the scissor, even when an
        // identity local pose permits the same chart on the vertex shader.
        const bool bounded_model=WorldSnapshotProjection::supports(state,sampled_program);
        if (node.mesh->arity==3 && !node.mesh->rigid_triangles && state.xy_kind[3]==0.f) {
            reason="degenerate_rigid_mesh";
        } else if (bounded_model && WorldSnapshotProjection::outside_bounded_model_clip(*node.mesh,state,sampled_program,clip)) {
            reason="outside_model_clip";
        } else if (node.mesh->arity==3 && state.xy_kind[3]==0.f) {
            triangle_chart=uploads.triangle_chart.sample(sampled_program.camera,state.model);
            if (bounded_model && triangle_chart && WorldSnapshotProjection::supports(state)) {
                const auto bounds=WorldSnapshotProjection(*triangle_chart).rigid_bounds(full,state,*node.mesh);
                if (!bounds.area() || WorldSnapshotProjection::outside_clipped_scissor(
                        *triangle_chart,sampled_program.clip,full,state,*node.mesh)) reason="outside_triangle_scissor";
            }
        }
        if (reason) {
            if (world_pass.audits_draws()) {
                resolve_world_texture(node);
                const auto &plan=world_pc_material(node,sample,state,sampled_program,physical);
                world_pass.audit_object(node,depth,plan.material,nullptr,0,0,reason);
            }
            return true;
        }
    }
    const bool unlit_model=triangle_chart!=nullptr;
    resolve_world_texture(node);
    const auto depth_mask=node.material->setup[23];
    const bool prepared=held && !sample.object.program && !state.floor_info[0] &&
        preparation.prepared_native && preparation.prepared_native->ready &&
        world_uses_pc_material(preparation.prepared_native->material,depth,depth_mask);
    const auto *plan=prepared ? nullptr : &world_pc_material(node,sample,state,sampled_program,physical);
    // Raw-domain effects can still need original integer depth; a hardware
    // material with a zero-pass plan observes neither the target nor its depth.
    const bool native=prepared || world_uses_pc_material(plan->material,depth,depth_mask);
    // A material with no raster passes cannot disturb the retained background
    // or expand the rectangle composited to the drawable.
    if(!prepared && native && !plan->material.pass_count) {
        world_pass.audit_object(node,depth,plan->material,nullptr,0,0,"empty_output");
        return true;
    }
    // Only the route that admits real raster writes owns a footprint.
    // In particular, a clipped floor or empty prepared coverage must not
    // evict a reusable Field background before the next sampled output.
    std::optional<WorldUniform> packed_particle;
    const auto pose=[&]() -> const WorldUniform & {
        if (!particle) return state;
        if (!packed_particle) packed_particle=pack_world_particle_parameters(state);
        return *packed_particle;
    };
    std::optional<Box> write_footprint;
    const auto write_bounds=[&] {
        if (!write_footprint) {
            if (sampled_program.info[1]) {
                write_footprint=projected_triangle_writes(node,sample,sample_camera,state,sampled_program).value_or(full);
            } else if (!state.floor_info[0] && !state.parameters[2] && state.xy_kind[3]<2.f && particle) {
                write_footprint=particle_sample_bounds(full,pose());
            } else if (!state.floor_info[0] && !state.parameters[2] && state.xy_kind[3]<2.f && node.mesh->unit_w) {
                write_footprint=world_sample_bounds<WorldBoundsUse::restore>(node,state,sample_camera);
            } else write_footprint=full;
        }
        return *write_footprint;
    };
    const auto own_raster=[&](const WorldPaint &paint) {
        if(!paint.writes || ((!content_bounds || !*content_bounds) && !suffix))return;
        const auto &s=paint.scissor;
        const Box scissor{s[0],s[1],s[2],s[3]};
        const bool content=content_bounds && *content_bounds;
        if(content && (paint.writes&scene_snapshot_batch::color)) {
            const auto footprint=particle ? std::optional{write_bounds()} :
                projected_triangle_writes(node,sample,sample_camera,state,sampled_program);
            if(footprint)write_footprint=*footprint;
            if (!footprint)content_bounds->reset();
            else if (const auto bounds=scene_snapshot_batch::intersection(*footprint,scissor); bounds.area()) {
                auto &area=**content_bounds;
                area=scene_snapshot_batch::unite(area,bounds);
                const auto pixels=std::uint64_t(target.w)*target.h;
                if(area.area()>=pixels-pixels/4)content_bounds->reset();
            }
        }
        if(suffix) {
            const auto bounds=scene_snapshot_batch::intersection(write_bounds(),scissor);
            if(bounds.area())*suffix=scene_snapshot_batch::unite(*suffix,bounds);
        }
    };
#ifdef _WIN32
    const auto observe_player=[&](bool writes_rgb) {
        // The ordinary field player has entered RGB recording for this color.
        const auto &object=sample.object;
        if (writes_rgb && node.player_qa_source) {
            const auto &pos=object.source.anchor;
            at1_input_response::add(at1_input_response::world,{node.player_qa_source,object.instance,object.lifetime,
                std::bit_cast<std::uint32_t>(pos[0]),std::bit_cast<std::uint32_t>(pos[2]),target.id,object.frame});
        }
    };
#endif
    std::optional<WorldUniform> moving_panel;
    const WorldUniform *panel=nullptr;
    if(state.parameters[2]) {
        if(held) {
            auto &cache=preparation.panorama;
            if(!cache || cache->view!=sample_camera.view || cache->projection!=sample_camera.projection) {
                if(!cache)cache=std::make_unique<WorldPanoramaSample>();
                cache->panel=project_panorama(state,sample.object,sample_camera,*node.mesh);
                cache->view=sample_camera.view;
                cache->projection=sample_camera.projection;
            }
            if(cache->panel)panel=&*cache->panel;
        } else {
            moving_panel=project_panorama(state,sample.object,sample_camera,*node.mesh);
            if(moving_panel)panel=&*moving_panel;
        }
    }
    const auto instances=1u+unsigned(state.parameters[2]!=0.f && (!panel || panel->parameters[2]!=-3.f));
    if(prepared) {
        if(state.parameters[2]) {
            world_source_parameters(preparation,triangle_chart,panel);
            preparation.prepared_native->instances=instances;
        }
        ++uploads.prepared_worlds;
        const auto recorded=record_prepared_world(encoder,world_pass,transient_bindings,node,preparation,*preparation.prepared_native,target,
            color,depth_view,sample_camera,room_visible,physical,write_bounds,own_raster);
#ifdef _WIN32
        if(recorded)observe_player(preparation.prepared_native->paint.writes&scene_snapshot_batch::color);
#endif
        return recorded;
    }
    auto look=node.material->look;
    const auto &pc_plan=*plan;
    const auto &pc=pc_plan.material;
    // UV evaluation can record compute and split a World pass. A fully
    // faded HiP part has no color or depth consumer for that sampled value.
    std::optional<WorldModelUniform> bound_program;
    const auto uv=sampled_program.reads_uv_buffer() ?
        sample_world_uv_value(encoder,sample.object.program->uv,uploads.time_ns,uploads.uv_samples,
            [&] {world_pass.interrupt_for_independent_input();}) : nullptr;
    if(uv) {
        auto &bound=bound_program.emplace(sampled_program);
        bound.info[2]=unsigned(uv->value.slice.offset/16);
        bound.info[3]=0x80000000u|bound.info[2];bound.eye[3]=0;
    }
    const auto &program=bound_program ? *bound_program : sampled_program;
    const auto path=particle ? (program.info[1] ? WorldPath::particle_model : WorldPath::particle) :
                   (program.info[1] ? WorldPath::model : WorldPath::field);
    // The depth owner certifies when D32 gives the same comparison as exact
    // integer Z. Source and sampled frames use that same material contract.
    if (!native && look.native_compose && look.ztest && exact_attachment_compare)
        look.hardware_z=true;
    const bool destination=!native && ((look.native_compose && !node.material->setup[51]) || look.gs_source_over);
    const bool exact=!native && scene_copy_exact_depth(look) && !look.hardware_z;
    look.live_exact_depth=exact && !look.zwrite && !split_draws(look);
    const auto *setup=node.material->setup.data();
    const auto &raster=node.material->authored;
    const bool map_feedback_material=
        path==WorldPath::model && !state.parameters[2] && !state.floor_info[0] &&
        node.mesh->arity==3 && pc.effect==pc_material::Effect::extrapolated_blend &&
        destination && look.native_compose && look.sloped_depth &&
        look.two_pass && !look.alpha_two && !look.pabe_pass && !look.scene_rgba8 &&
        (raster.color_format==0 ? look.mask==15 : raster.color_format==1 && look.mask==7) &&
        raster.depth_test==2 && (raster.flags&512u) && !(raster.flags&(32u|128u)) && !raster.scanline_mask &&
        raster.alpha==pc_material::AlphaCompare::greater_equal && raster.alpha_fail==1 &&
        depth_mask==0xffffu && (raster.depth_format==PSMZ16 || raster.depth_format==PSMZ16S) &&
        (setup[41]&~1048576u)==0 && !setup[51] &&
        color && depth.integer && depth_view;
    // Both ordered implementations compare the live raw Z. Interlock leaves D32
    // untouched on FB_ONLY alpha failure; local read must re-emit that same D32
    // from R32. Neither depends on whether the snapshot path needs a Z copy.
    const bool ordered_depth=!g_gpu.map_ordered_local || (depth.exact_float_view && depth.z16_range);
    const bool field_color_feedback=g_gpu.field_ordered_read_only && path==WorldPath::field &&
        pc.effect==pc_material::Effect::extrapolated_blend && destination && look.native_compose &&
        !state.parameters[2] && !state.floor_info[0] && node.mesh->arity==3 && !look.two_pass &&
        !look.zwrite && !look.alpha_two && !look.pabe_pass && !look.scene_rgba8 && look.mask==7 &&
        raster.color_format==1 && !raster.partial_mask && !raster.scanline_mask && raster.depth_test==2 &&
        (raster.flags&(512u|32u|128u))==(512u|32u) && raster.alpha==pc_material::AlphaCompare::always &&
        (raster.depth_format==PSMZ16 || raster.depth_format==PSMZ16S) && depth_mask==0xffffu &&
        (setup[41]&~1048576u)==0 && !setup[51] && look.hardware_z &&
        color && depth_view && can_use_stock_level_zero(*node.material);
    const auto ordered_targets=g_gpu.map_ordered_pipeline && ordered_depth && map_feedback_material ? target.bind_ordered_feedback(color) : nullptr;
    const auto field_input=field_color_feedback ? target.bind_field_color(color) : nullptr;
    const bool snapshot_color=destination && !ordered_targets && !field_input;
    const bool snapshot_depth=exact && !ordered_targets && !look.live_exact_depth;
    const auto &sc=node.scissor;
    scene_snapshot_batch::Rect bounds{sc[0],sc[1],sc[2],sc[3]};
    const bool clipped=state.floor_info[0]!=0;
    // Camera projection treats each point as (x,y,z,1). Homogeneous
    // meshes need the full scissor; particles use their packed billboard bounds.
    if ((snapshot_color || snapshot_depth) && !state.parameters[2] && !program.info[1] && state.xy_kind[3]<2.f &&
        (particle || node.mesh->unit_w))
        bounds=particle ? particle_sample_bounds(bounds,pose()) : world_sample_bounds(node,state,sample_camera);
    // Mixed native coverage is recorded directly, outside the single-pass
    // indirect culler. Reject the entire source draw only when its affine
    // projection cannot reach the scissor in either coverage pass.
    if (native && pc.pass_count>1 && path==WorldPath::field && !clipped &&
        node.mesh->unit_w && !state.parameters[2] && state.xy_kind[3]<2.f &&
        !world_sample_bounds<WorldBoundsUse::visibility_test>(node,state,sample_camera).area()) {
        world_pass.audit_object(node,depth,pc,nullptr,0,0,"outside_scissor");
        return true;
    }
    if (!bounds.area()) {
        world_pass.audit_object(node,depth,pc,nullptr,0,0,"empty_bounds");
        return true;
    }
    const NativeBufferSlice *floor_corners=nullptr;
    auto uniform=!clipped && held ? world_source_parameters(preparation,triangle_chart,panel).slice : NativeBufferSlice{};
    const bool indirect=native && g_gpu.world_indirect && pc.pass_count==1;
    // Multi-pass recorders address original primitive ranges. The single-pass
    // rigid shader restores those ordinals from the packed mesh before shading.
    auto draw_count=indirect && unlit_model ? 3u*node.mesh->rigid_triangles : node.mesh->count;
    if (clipped) {
        auto &floor=world_floor_clip(*node.mesh,state);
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
            world_floor_indices=resident_buffer(std::span<const std::uint32_t>(vertices),At1VkBufferUsage_Vertex,"world floor fan");
        }
    }
    auto program_uniform=node.program_uniform.slice;
    const bool dirty_state=!clipped && !held;
    const bool dirty_program=!program_uniform.buffer || (&program!=&node.program_state && program!=node.program_state);
    const bool dynamic_parameters=dirty_state || dirty_program;
    if(dynamic_parameters) {
        if(dirty_state && triangle_chart) {
            WorldUniform packed=state;
            packed.billboard=*triangle_chart;
            uniform=uploads.poses.append(packed);
        } else if(dirty_state)uniform=uploads.poses.append(panel ? *panel : pose());
        if(dirty_program)program_uniform=uploads.sampled_program(program);
        if(!uniform.buffer || !program_uniform.buffer) throw std::runtime_error("World instance has no pose or program uniform");
    }
    const auto *camera=world_camera_parameters(sample_camera);
    if(!camera) throw std::runtime_error("Cannot acquire sampled World camera parameters");
    const auto camera_offset=static_cast<std::uint32_t>(camera->slice.offset);
    const bool uniform_texel=node.material->uniform_texel_buffer && !node.sampled_surface &&
        node.sampled_texture()==node.material->texture;
    const auto setup_words=uniform_texel ? node.material->uniform_texel_words : node.material->setup_words;
    SceneBindingKey key{(uniform_texel ? node.material->uniform_texel_buffer : node.material->buffer).get(),
        node.mesh->storage.get(),uniform.buffer,
        node.material->replacement ? node.material->replacement->texture->texture :
            node.sampled_texture() ? node.sampled_texture()->texture : LV.dummy_tex,
        native_texture_decoder.sampler((node.material->replacement || node.sampled_texture()) ? node.material->setup.data() : nullptr),
        node.sampled_surface ? node.sampled_surface.color : LV.dummy_tex,
        LV.dummy_tex,look.live_exact_depth ? depth.integer : LV.dummy_depth,true,program_uniform.buffer,
        uv ? uv->value.slice.buffer : LV.dummy_buf,
        // A clipped floor exits through its fan before the skin stage.
        floor_corners ? floor_corners->buffer : node.skin_prefix && node.skin_prefix->storage ?
            node.skin_prefix->storage.get() : LV.dummy_buf};
    if (!indirect) {
        key.setup_offset=std::uint64_t(setup_words)*sizeof(std::uint32_t);
        key.setup_size=sizeof(node.material->setup);
    }
    const auto &z=depth;
    WorldAttachments attachments{color,native || look.live_exact_depth ? nullptr : z.integer,depth_view};
    WorldPaint paint;
    paint.vertices=clipped ? world_floor_indices.get() : node.mesh->indices.get();
    paint.material_offsets={static_cast<std::uint32_t>(uniform.offset),static_cast<std::uint32_t>(program_uniform.offset)};
    paint.camera=camera->group.get();
    paint.camera_offset=camera_offset;
    paint.scissor=sc; paint.bounds=bounds;paint.native=native;
    paint.copy_color=snapshot_color; paint.copy_depth=snapshot_depth;
    paint.blend=look.blend && (look.src==kConst || look.src==kInvConst || look.dst==kConst || look.dst==kInvConst);
    paint.blend_constant=look.constant;
    if (world_pass.audits_draws()) paint.indirect_key=key;
    if (unlit_model && g_gpu.map_ordered_local && g_gpu.paired_roster_layout && !indirect) {
        paint.indirect_key=key;
        paint.pose_page=uniform.buffer;
        paint.camera_page=camera->slice.buffer;
        paint.setup_words=setup_words;
    }
    const auto prepare_vertices=[&] {
        if (!g_gpu.paired_vertex_layout) return;
        paint.literal=uploads.prepare_vertices(node,*triangle_chart,program,setup_words,setup,uniform_texel);
        if (paint.literal.buffer) uploads.bind_vertices(paint,key,state,*triangle_chart,program);
    };
#ifdef _WIN32
    bool observe_rgb=false;
#endif
    if(native) {
        const bool paired_depth=indirect && unlit_model && can_share_paired_roster(z) && depth_mask==0xffffu && !pc.passes[0].dual_source &&
            !pc.passes[0].alpha_only && pc.passes[0].color_mask==7u && pc.depth==pc_material::DepthCompare::greater_equal &&
            (pc.blended() ? pc.source==pc_material::Factor::one && pc.destination==pc_material::Factor::inverse_source_alpha &&
                pc.premultiply==pc_material::Premultiply::weight && pc.operation==pc_material::Operation::add
                : pc.premultiply==pc_material::Premultiply::none) &&
            can_use_stock_level_zero(*node.material) && repeat_modulate_material(*node.material,pc) &&
            (attachments.local_inputs=target.bind_ordered_feedback(color));
        if (paired_depth) attachments.exact=z.integer;
        if(!world_pc_pipelines(node,pc_plan,unlit_model ? WorldPath::unlit_model : path,paint.pipelines,paired_depth)) throw std::runtime_error("Cannot prepare World material pipelines");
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
            paint.setup_words=setup_words;
            paint.pose_page=uniform.buffer;paint.camera_page=camera->slice.buffer;
            paint.indirect_key=key;paint.mesh_bounds=node.mesh->bounds;
            // Standalone Qmap quads supply two triangles and a scissor.
            // Keep their fixed instance ranges and let the rasterizer clip
            // them. Registered room quads keep the hierarchy's GPU fallback.
            const auto &object=sample.object;
            const bool raster_clips_quad=!sample.room_visibility && object.space==scene_source::WorldSpace::billboard &&
                object.source.version==scene_source::qmap_version && object.source.kind==scene_source::qmap_quad &&
                node.mesh->arity==3 && draw_count==6;
            // Rejecting a whole projected AABB is proven only for the
            // ordinary affine field chart. All other candidates remain
            // GPU-generated but conservatively visible.
            paint.cull=!raster_clips_quad && node.mesh->unit_w && !clipped && !state.parameters[2] &&
                state.xy_kind[3]<2.f && path==WorldPath::field;
        }
        bool hit=false;
        auto &recording_bindings=dynamic_parameters ? uploads.materials : transient_bindings;
        if(!node.sampled_surface && node.sampled_texture()==node.material->texture) {
            const auto &texture=node.material->replacement ? node.material->replacement->texture : node.sampled_texture();
            paint.material=world_scene_bindings().get(key,texture,[&]{return create_scene_material_group(key);},hit);
        } else paint.material=recording_bindings.get(key,[&]{return create_scene_material_group(key);},hit);
        world_pass.binding_audit.record(hit);
        if(!paint.material) throw std::runtime_error("Cannot bind World material");
        at1VkDescriptorSetAddRef(paint.material);
        const std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&at1VkDescriptorSetRelease)>
            material_lease(paint.material,at1VkDescriptorSetRelease);
        if(held && !sample.object.program && !clipped) {
            if(!preparation.prepared_native)preparation.prepared_native=std::make_shared<WorldPreparedNative>();
            preparation.prepared_native->prepare(paint,pc,key,draw_count,instances);
        }
        // The room hierarchy already tested this member at the sampled
        // camera. Its one or two surviving triangles can use the hardware
        // scissor without constructing a second GPU visibility roster.
        if (room_visible && draw_count<=6) paint.cull=false;
        qmap_alpha_support::RasterCoverage coverage;
        if(!apply_world_coverage(paint,node,pc,sample,state,sample_camera,coverage)) {
            world_pass.audit_object(node,depth,pc,nullptr,0,0,"empty_bounds");
            return true;
        }
        if (paired_depth) prepare_vertices();
        if (paired_depth && paint.literal.buffer) {
            paint.pipelines[0]=pc_pipeline_for(pc,pc.passes[0],WorldPath::unlit_model,false,PipelineUse::Draw,
                true,false,true,false,true,false,PairedMaterial::ordinary,true);
            if(!paint.pipelines[0] || !world_pass.record_map_ordered(encoder,depth_view,color,depth.integer,
                    attachments.local_inputs,paint,true))throw std::runtime_error("Cannot draw prepared World vertices");
            own_raster(paint);
            if(paint.writes&scene_snapshot_batch::depth) depth.native_write(true,depth_mask);
#ifdef _WIN32
            observe_player(observe_rgb);
#endif
            return true;
        }
        if ((path==WorldPath::field || path==WorldPath::model) && !clipped) {
            const auto coverage_path=unlit_model ? WorldPath::unlit_model : path;
            if (const auto folded=record_ordered_coverage(coverage_path,encoder,world_pass,target,node,state,pc,paint,
                    color,depth_view,draw_count,instances,physical,write_bounds,uniform,uploads.materials,coverage,prepare_vertices)) {
                if(*folded)own_raster(paint);
#ifdef _WIN32
                if (*folded)observe_player(observe_rgb);
#endif
                return *folded;
            }
        }
        world_pass.audit_object(node,depth,pc,&paint,draw_count,instances,
            indirect ? "indirect" : "native_direct");
        const auto &mesh=*node.mesh->source;
        if (path==WorldPath::model && paint.paired_coverage && draw_count>=9 && instances==1 &&
            (mesh.topology==scene_source::WorldTopology::triangles || mesh.topology==scene_source::WorldTopology::strip ||
             mesh.topology==scene_source::WorldTopology::fan) &&
            WorldSnapshotProjection::supports(state) && WorldSnapshotProjection::supports(state,program)) {
            if (!record_model_coverage(encoder,world_pass,attachments,paint,state,program,mesh))
                throw std::runtime_error("Cannot record model coverage");
        } else {
            for(paint.instance=0;paint.instance<instances;++paint.instance)
                for(paint.first=0;paint.first<draw_count;paint.first+=paint.count)
                    if(!world_pass.record(encoder,attachments,paint)) throw std::runtime_error("Cannot record World attachment or indirect batch");
        }
        own_raster(paint);
        if(paint.writes&scene_snapshot_batch::depth) {
            if (paired_depth) depth.native_write(true,depth_mask);
            else mark_world_depth(depth,node,paint,write_bounds);
        }
#ifdef _WIN32
        observe_player(observe_rgb);
#endif
        return true;
    }
    // A material can require raw depth yet have no surviving primitives.
    // Materialize the previous D32 writes at the first actual consumer,
    // not when selecting pipelines or clipping the source geometry.
    const auto acquire_raw_depth=[&] {
        // The live integer shader fetches only the current fragment's pixel.
        // A read-only pass cannot alter the exact plane outside that raster area.
        const auto region=look.live_exact_depth && depth.authority==DepthAuthority::raster ?
            bounds : scene_snapshot_batch::Rect{};
        if(depth.integer_pending_in(region) && (exact || look.zwrite || look.two_pass)) {
            if(!world_pass.close(world_split_depth)) throw std::runtime_error("Cannot close World pass before native depth export");
            depth.ensure_integer(encoder,target.w,target.h,depth_view,region);
        }
    };
    if (ordered_targets || field_input) {
        bool hit=false;
        paint.material=transient_bindings.get(key,[&]{return create_scene_material_group(key);},hit);
        world_pass.binding_audit.record(hit);
        if (!paint.material) throw std::runtime_error("Cannot bind World material");
        paint.count=draw_count;
        if (field_input) {
            paint.pipelines[0]=g_gpu.field_ordered_read_only;
            paint.writes=scene_snapshot_batch::color;
            world_pass.audit_object(node,depth,pc,&paint,paint.count,1,"ordered_field_color");
            if (!world_pass.record(encoder,{color,nullptr,depth_view,nullptr,nullptr,field_input},paint))
                throw std::runtime_error("Cannot record ordered field color");
            own_raster(paint);
            return true;
        }
        const bool stock=g_gpu.map_ordered_stock && can_use_stock_level_zero(*node.material);
        const bool repeat_over=stock && unlit_model && !node.sampled_surface && node.sampled_texture()==node.material->texture &&
            raster.color_format==1 && !setup[4] &&
            (raster.flags&(2u|4u))==2u && raster.blend_a==0 && raster.blend_b==1 &&
            raster.blend_c==0 && raster.blend_d==1 && decoded_repeat_modulate_texture(*node.material);
        acquire_raw_depth();
        const bool roster=repeat_over && look.mask==7 && can_share_paired_roster(depth);
        if (roster) {
            prepare_vertices();
            pc_material::Material copy;
            copy.depth=pc_material::DepthCompare::greater_equal;
            const pc_material::CoveragePass signed_pass{pc_material::Gate::all,7,true};
            if (!prepare_local_roster(paint,node,uniform,uploads.materials,copy,signed_pass,PairedMaterial::signed_over))
                throw std::runtime_error("Cannot bind paired World composition");
        } else {
            paint.pipelines[0]=repeat_over ? g_gpu.unlit_ordered_repeat_over : stock ?
                (unlit_model ? g_gpu.unlit_ordered_stock : g_gpu.map_ordered_stock) :
                (unlit_model ? g_gpu.unlit_ordered_pipeline : g_gpu.map_ordered_pipeline);
        }
        paint.writes=scene_snapshot_batch::color | scene_snapshot_batch::depth;
        world_pass.audit_object(node,depth,pc,&paint,paint.count,1,
            roster ? "map_ordered_paired" : repeat_over ? "map_ordered_local_repeat_over" : stock ?
                "map_ordered_local_stock" : g_gpu.map_ordered_local ? "map_ordered_local" : "map_ordered_interlock");
        if (!world_pass.record_map_ordered(encoder,depth_view,color,depth.integer,ordered_targets,paint,roster)) throw std::runtime_error("Cannot record World ordered map attachment pass");
        own_raster(paint);
        depth.native_write(true,depth_mask);
        return true;
    }
    // A source rectangle has one depth/sample owner across both triangles.
    // General strips/fans retain original triangle order for composition.
    const bool split=snapshot_color || snapshot_depth || split_draws(look);
    const bool disjoint=split && path==WorldPath::field && !clipped && !state.floor_info[1] &&
        !state.parameters[2] && node.mesh->rectangle_pair && field_rectangle_chart(state,sample_camera);
    const auto step=split && !disjoint ? node.mesh->arity : draw_count;
    paint.count=step;
    unsigned pipeline_count=0;
    bool valid=true;
    const auto prepare=[&](At1VkRenderPipeline pipeline,const Look &mode,bool depth_only,bool alpha_only,unsigned,unsigned) {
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
    // A destination effect can preserve its incoming Z on FB_ONLY failure
    // in the same pass when the shared float attachment is certified.
    if (destination && exact && node.mesh->arity==3 &&
        z.exact_float_view && field_capture_material(look,setup)) {
        auto mode=look;
        mode.fused_afail=true;
        mode.two_pass=false;
        prepare(pipeline_for(mode,false,false,path),mode,false,false,0,step);
    } else {
        if (split_draws(look)) record_split_shapes(run,look,0,prepare,path);
        else prepare(pipeline_for(look,false,false,path),look,false,false,0,step);
    }
    if (!valid) throw std::runtime_error("Cannot resolve World raster pipeline");
    auto &recording_bindings=dynamic_parameters ? uploads.materials : transient_bindings;
    using MaterialLease=std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&at1VkDescriptorSetRelease)>;
    MaterialLease material_lease(nullptr,at1VkDescriptorSetRelease),gather_material(nullptr,at1VkDescriptorSetRelease);
    const auto bind_material=[&](const SceneBindingKey &binding) {
        bool hit=false;
        At1VkDescriptorSet material{};
        if (!node.sampled_surface && !destination && !exact && node.sampled_texture()==node.material->texture) {
            const auto &texture=node.material->replacement ? node.material->replacement->texture : node.sampled_texture();
            material=world_scene_bindings().get(binding,texture,[&]{return create_scene_material_group(binding);},hit);
        } else material=recording_bindings.get(binding,[&]{return create_scene_material_group(binding);},hit);
        world_pass.binding_audit.record(hit);
        if (!material) throw std::runtime_error("Cannot bind World material");
        // Keep the exact resource views alive through subsequent cache lookups.
        at1VkDescriptorSetAddRef(material);
        return material;
    };
    const auto bind_snapshots=[&] {
        if (material_lease) return;
        auto binding=key;
        if (snapshot_color || snapshot_depth) {
            auto &pool=replay_feedback(physical,target.w,target.h);
            if (snapshot_color) binding.destination=attachments.shadow=pool.image(pool.color,At1VkTextureFormat_RGBA8Unorm);
            if (snapshot_depth) binding.depth=attachments.depth_snapshot=pool.image(pool.depth,At1VkTextureFormat_R32Uint);
        }
        material_lease.reset(bind_material(binding));
        paint.material=material_lease.get();
        if (world_pass.audits_draws()) paint.indirect_key=binding;
        world_pass.audit_object(node,depth,pc,&paint,draw_count,instances,pc.hardware() ? "depth_domain" : "material_effect");
    };
    const auto &geometry=*node.mesh->source;
    const auto topology=geometry.topology;
    using Topology=scene_source::WorldTopology;
    std::optional<WorldSnapshotProjection> projected;
    if ((snapshot_color || snapshot_depth) && paint.count==3 && instances==1 &&
        (topology==Topology::triangles || topology==Topology::strip || topology==Topology::fan) &&
        WorldSnapshotProjection::supports(state)) {
        if (path==WorldPath::model && WorldSnapshotProjection::supports(state,program))
            projected.emplace(state,program);
        else if (path==WorldPath::field && node.mesh->unit_w && draw_count>3 &&
                 WorldSnapshotProjection::supports_field(state,sample_camera))
            projected.emplace(state,sample_camera);
    }
    if (projected) {
        // One immutable frontier suffices for adjacent pixel-disjoint
        // primitives. The expanded triangle list can then be issued as a
        // contiguous draw per pipeline, including split FB_ONLY passes.
        // Bound both admission work and copy area; never bridge overlaps
        // or increase logical copy traffic to save a render pass.
        std::array<WorldSnapshotProjection::Primitive,8> batch;
        unsigned count=0,start=0;
        scene_snapshot_batch::Rect combined{};
        std::uint64_t pixels=0;
        bool recorded=false;
        const auto flush=[&] {
            if (!count) return true;
            bind_snapshots();
            paint.first=start;paint.count=count*3;paint.bounds=combined;
            count=0;combined={};pixels=0;
            if(!recorded)acquire_raw_depth();
            recorded=true;
            return world_pass.record(encoder,attachments,paint);
        };
        const auto append=[&](unsigned at,WorldSnapshotProjection::Primitive primitive) {
            const auto box=primitive.footprint.bounds;
            if (!box.area()) return flush();
            if (count && (count==batch.size() ||
                scene_snapshot_batch::unite(combined,box).area()>pixels+box.area() ||
                !std::ranges::all_of(std::span(batch).first(count),[&](const auto &prior) {
                    return WorldSnapshotProjection::disjoint(prior,primitive,geometry);
                }))) {
                if (!flush()) return false;
            }
            if (!count) start=at;
            batch[count++]=std::move(primitive);
            combined=scene_snapshot_batch::unite(combined,box);
            pixels+=box.area();
            return true;
        };
        // The ordered fold uses the same integer blend and alpha/depth
        // outcomes as the interlock path. The model's byte color and fog
        // inputs must remain in range through the extra source modulation.
        const bool foldable=g_gpu.world_feedback_gather && map_feedback_material && !node.sampled_surface &&
            (setup[7]&0xf00fffffu)==0x00044215u && !setup[4] && !setup[40] && (setup[0]&2048u) && !(setup[0]&4096u) &&
            (at1VkTextureGetUsage(color)&At1VkTextureUsage_StorageBinding) &&
            state.parameters[0]>=0.f && state.parameters[0]<=1.f &&
            std::ranges::all_of(state.tint,[](float tint){return tint>=0.f && tint<=1.f;});
        paint.instance=0;
        if (foldable) {
            FieldBatch fold;
            // An interleaved Screen wave can still have readers for the
            // beginning of the shared scratch allocation.
            const auto available=field_sample_bytes/8-field_samples_in_use;
            for (unsigned first=0;first<draw_count/3;) {
                std::array<WorldSnapshotProjection::Primitive,field_batch_max> shapes;
                const auto size=std::min<unsigned>(shapes.size(),draw_count/3-first);
                scene_snapshot_batch::Rect area{};
                std::uint64_t total=0;
                unsigned frontiers=0;
                for (unsigned i=0;i<size;++i) {
                    auto &shape=shapes[i]=projected->primitive(bounds,state,geometry,first+i);
                    const auto box=shape.footprint.bounds;
                    if (i && box.area() && !WorldSnapshotProjection::disjoint(shapes[i-1],shape,geometry)) ++frontiers;
                    total+=box.area();area=scene_snapshot_batch::unite(area,box);
                }
                // At high raster scales even a single projected bound can
                // exceed the scratch page. Partition destination pixels: each
                // tile still sees the complete authored triangle sequence.
                // Bound recorder work when an interleaved Screen wave owns
                // most of the page. The regular path visits each frontier.
                const auto tile_pixels=available/size;
                const auto tile_width=std::min<std::uint64_t>(area.w,tile_pixels);
                const auto tile_height=tile_width ? std::min<std::uint64_t>(area.h,tile_pixels/tile_width) : 0;
                const auto tile_count=total<=available ? 1u : !tile_height ? UINT64_MAX :
                    ((area.w+tile_width-1)/tile_width)*((area.h+tile_height-1)/tile_height);
                if (frontiers>=2 && tile_count<=2*frontiers && area.area()*size<=total*8) {
                    if (!flush() || !world_pass.close()) throw std::runtime_error("Cannot close World feedback frontier");
                    if (!recorded) acquire_raw_depth();
                    recorded=true;
                    if (!gather_material) {
                        gather_material.reset(bind_material(key));
                        auto gather=paint;gather.material=gather_material.get();
                        world_pass.audit_object(node,depth,pc,&gather,draw_count,instances,"map_gather_fold");
                    }
                    const auto record_tile=[&](scene_snapshot_batch::Rect tile) {
                        FieldMetadata metadata{};
                        metadata[0]=size;metadata[1]=first;metadata[2]=raster.color_format==PSMCT32;
                        scene_snapshot_batch::Rect covered{};
                        std::uint64_t samples=0;
                        for (unsigned i=0;i<size;++i) {
                            const auto box=scene_snapshot_batch::horizontal_slice(shapes[i].footprint,tile);
                            covered=scene_snapshot_batch::unite(covered,box);
                            auto *row=metadata.data()+8+8*i;
                            row[0]=box.x;row[1]=box.y;row[2]=box.w;row[3]=box.h;
                            row[4]=static_cast<std::uint32_t>(field_samples_in_use+samples);
                            samples+=box.area();
                        }
                        if (!samples) return;
                        tile=covered;
                        metadata[4]=tile.x;metadata[5]=tile.y;metadata[6]=tile.w;metadata[7]=tile.h;
                        fold.metadata=source_field_metadata_groups().bind(metadata);
                        if (!fold.metadata || !fold.bind_live(color,depth.integer,LV.dummy_tex))
                            throw std::runtime_error("Cannot bind World feedback fold");
                        auto gather=paint;gather.material=gather_material.get();
                        gather.scissor={tile.x,tile.y,tile.w,tile.h};
                        at1VkEncoderClearBuffer(encoder,g_gpu.field_samples,field_samples_in_use*sizeof(std::uint32_t),samples*sizeof(std::uint32_t));
                        record_world_feedback_gather(encoder,target.w,target.h,fold.metadata,gather,first*3,size*3);
                        std::array<At1VkRenderPassColorAttachment,2> colors{
                            AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
                        auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                        auto desc=attachments.pass(colors,z);
                        desc.renderArea[0]=tile.x;desc.renderArea[1]=tile.y;desc.renderArea[2]=tile.w;desc.renderArea[3]=tile.h;
                        record_field_resolve(encoder,desc,fold.metadata.group,fold.metadata.offset,fold.live_inputs,false,
                            color,depth.integer,tile);
                        world_pass.pass_count+=2;world_pass.effect_draws+=2;++world_pass.draw_count;
                        fold.reset();
                    };
                    if (total<=available) record_tile(area);
                    else {
                        const auto w=static_cast<unsigned>(tile_width),h=static_cast<unsigned>(tile_height);
                        for (unsigned y=0;y<area.h;y+=h) for (unsigned x=0;x<area.w;x+=w)
                            record_tile({area.x+x,area.y+y,std::min(w,area.w-x),std::min(h,area.h-y)});
                    }
                } else for (unsigned i=0;i<size;++i)
                    if (!append((first+i)*3,std::move(shapes[i]))) throw std::runtime_error("Cannot close World snapshot batch");
                first+=size;
            }
        } else for (unsigned at=0;at<draw_count;at+=3) {
            if (!append(at,projected->primitive(bounds,state,geometry,at/3)))
                throw std::runtime_error("Cannot close World snapshot batch");
        }
        if (!flush()) throw std::runtime_error("Cannot close World snapshot batch");
        if(!recorded)return true;
    } else {
        bind_snapshots();
        acquire_raw_depth();
        for (paint.instance=0;paint.instance<instances;++paint.instance)
        for (paint.first=0;paint.first<draw_count;paint.first+=paint.count)
            if (!world_pass.record(encoder,attachments,paint)) throw std::runtime_error("Cannot record World attachment or indirect batch");
    }
    own_raster(paint);
    if(paint.writes&scene_snapshot_batch::depth)
        depth.native_write(look.sloped_depth,depth_mask);
#ifdef _WIN32
    observe_player(observe_rgb);
#endif
    return true;
}

namespace {
bool held_field_material(const OwnedScene::Draw &draw,std::span<const Vtx> vertices,
        const OwnedScene &tape,scene_snapshot_batch::Rect box) {
    const auto &words=tape.setup_for(draw);
    if (!draw.destination || draw.self_source || ((words[0]&2u) && !draw.texture) || draw.run.shapes!=1 ||
        words[51] || !std::ranges::all_of(vertices,[](const Vtx &v) {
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
std::vector<HeldFieldWave> plan_held_fields(std::span<const OwnedScene::Action> actions,
        std::span<const HeldFieldWave::Box> sampled,std::span<const std::uint8_t> admitted) {
    constexpr unsigned max_stack=128; // bound per-fragment resolve work
    constexpr auto max_samples=field_sample_bytes/8;
    std::vector<HeldFieldWave> waves;
    std::vector<HeldFieldWave::Box> run;
    for (std::size_t i=0,n=0;i<actions.size();) {
        const auto *draw=std::get_if<OwnedScene::Draw>(&actions[i]);
        if (!draw) {
            ++i;
            continue;
        }
        run.clear();
        HeldFieldWave::Box bounds{}, accepted{};
        std::uint64_t pixels=0, accepted_pixels=0;
        unsigned members=0;
        for (unsigned j=0;j<max_stack && i+j<actions.size();++j) {
            const auto *next=std::get_if<OwnedScene::Draw>(&actions[i+j]);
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
OwnedScene::Buffer upload_scene_range(At1VkDevice device,std::span<const std::byte> data,At1VkBufferUsage usage) {
    auto d=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    d.usage=usage|At1VkBufferUsage_CopyDst;
    d.size=data.size_bytes();
    const auto buffer=OwnedScene::Buffer(at1VkDeviceCreateBuffer(device,&d),at1VkBufferRelease);
    // Published geometry can be drawn by a different encoder even if its
    // first recorder is abandoned. The queued upload owns its immutable bytes.
    if (!buffer || !at1VkUploadBuffer(device,buffer.get(),0,data.data(),data.size_bytes()))return {};
    return buffer;
}

// Retired owners keep their old insertion ordinal in the new composition.
// Equal ordinals insert before earlier entries at the same position. Merge
// in source order so replacing a room never shifts the live tape per owner.
void insert_retired_actions(std::vector<OwnedScene::Action> &actions,
        std::vector<std::pair<std::size_t,OwnedScene::Action>> &retired) {
    if(retired.empty())return;
    if(retired.size()==1) {
        auto &[ordinal,action]=retired.front();
        actions.insert(actions.begin()+std::min(ordinal,actions.size()),std::move(action));
        return;
    }
    std::ranges::stable_sort(retired,{},[](const auto &entry){return entry.first;});
    using Action=OwnedScene::Action;
    std::vector<Action> merged;
    const auto total=actions.size()+retired.size();
    merged.reserve(total);
    auto live=actions.begin();
    std::vector<Action *> pending;
    const auto emit_until=[&](std::size_t ordinal) {
        while(!pending.empty() && merged.size()<ordinal) {
            merged.push_back(std::move(*pending.back()));
            pending.pop_back();
        }
        const auto count=std::min(std::size_t(actions.end()-live),ordinal-merged.size());
        merged.insert(merged.end(),std::make_move_iterator(live),std::make_move_iterator(live+count));
        live+=count;
    };
    for(auto &[ordinal,action]:retired) {
        emit_until(ordinal);
        pending.push_back(&action);
    }
    emit_until(total);
    actions=std::move(merged);
}

constexpr std::int64_t visual_history_ns=2*visual_state::tick_ns;

std::shared_ptr<const OwnedScene::CanvasEvents> OwnedScene::canvas_event(
        const std::shared_ptr<const CanvasEvents> &prior,std::shared_ptr<const HeldCanvasInk> ink,
        scene_snapshot_batch::Rect bounds,std::int64_t game_ns) {
    const auto same=[](const CanvasEvent &a,const CanvasEvent &b) {
        if(bool(a.ink)!=bool(b.ink))return false;
        return !a.ink || (a.ink->content_key==b.ink->content_key &&
            a.bounds.x==b.bounds.x && a.bounds.y==b.bounds.y && a.bounds.w==b.bounds.w && a.bounds.h==b.bounds.h);
    };
    const CanvasEvent next{game_ns,std::move(ink),bounds};
    std::size_t first=0;
    if(prior)while(first+1<prior->size() && (*prior)[first+1].activation_ns<=game_ns-visual_history_ns)++first;
    const bool changed=!prior || prior->empty() || !same(prior->back(),next);
    if(!changed && !first)return prior;
    auto events=std::make_shared<CanvasEvents>();
    if(prior)events->assign(prior->begin()+first,prior->end());
    if(changed) {
        if(!events->empty() && events->back().activation_ns==game_ns)events->back()=next;
        else events->push_back(next);
    }
    return std::shared_ptr<const CanvasEvents>(std::move(events));
}

void OwnedScene::publish_events(std::int64_t game_ns) {
    if(game_ns<0)throw std::runtime_error("Visual owner publication has no game time");
    // The marker schedules the visual roster. The ordered source tape
    // retains its own authored time for fixed output and later readbacks.
    events_published=true;
    // Chart changes retire the roster. Resource changes within a chart are
    // exact-time owner events and retain the resources needed by the clock.
    const auto next_chart=chart();
    const bool resumes=bool(std::exchange(LV.visual_roster_end,std::nullopt));
    const bool continuing=LV.visual_roster_chart==next_chart && LV.visual_roster_revision;
    if (LV.visual_roster_chart!=next_chart) {
        LV.visual_roster.clear();LV.canvas_roster.clear();LV.visual_roster_chart=next_chart;
    }
    const auto revision=roster_revision=++LV.visual_roster_revision;
    const auto same_resource=[](const WorldInstance &a,const WorldInstance &b) {
        const auto &x=a.source.object;const auto &y=b.source.object;
        return a.mesh==b.mesh && a.material==b.material &&
            x.actor_local_revision==y.actor_local_revision &&
            a.sampled_surface.resource==b.sampled_surface.resource &&
            a.sampled_surface.generation==b.sampled_surface.generation && x.prim==y.prim && x.space==y.space &&
            ((!x.program && !y.program) || (x.program && y.program && x.program->program==y.program->program));
    };
    for(std::size_t i=0;i<actions.size();++i) if(auto *world=std::get_if<World>(&actions[i])) {
        const auto &object=world->object->source.object;
        const std::pair key{object.lifetime,object.instance};
        const auto prior=LV.visual_roster.find(key);
        const bool new_birth=prior!=LV.visual_roster.end() && object.birth_time.epoch &&
            object.birth_time.time_ns>=0 &&
            (object.birth_time.epoch!=prior->second.world.lifetime->epoch ||
             object.birth_time.time_ns>prior->second.world.lifetime->born_ns);
        const bool same_lifetime=!resumes && prior!=LV.visual_roster.end() && !new_birth &&
            (prior->second.world.lifetime->retirement()>game_ns ||
             prior->second.world.lifetime->explicit_retirement);
        if(!same_lifetime) {
            world->initialize_lifetime();
            // A local part or a freshly resumed roster joins at this
            // publication, even when its guest registration predates it.
            if((resumes || (object.actor_local_revision && continuing)) && world->lifetime->born_ns<game_ns) {
                const auto &life=*world->lifetime;
                world->lifetime=std::make_shared<WorldLifetime>(life.epoch,game_ns,
                    life.retirement(),false,life.explicit_retirement);
            }
            world->resources=std::make_shared<const WorldResourceEvent>(WorldResourceEvent{world->object,game_ns,{}});
            // An owner can return within the clock's history.
            // Retain its earlier non-overlapping interval and chart, rather
            // than rewriting the previous birth/death into the new one.
            if((resumes || object.actor_local_revision) && prior!=LV.visual_roster.end()) {
                const auto &previous=prior->second.world;
                const auto &life=*previous.lifetime;
                if(!life.explicit_retirement && life.epoch==world->lifetime->epoch &&
                   life.retirement()<=world->lifetime->born_ns && life.retirement()>=game_ns-visual_history_ns) {
                    auto history=std::make_shared<std::vector<World::Membership>>();
                    if(previous.prior_memberships)for(const auto &entry:*previous.prior_memberships)
                        if(entry.life->retirement()>=game_ns-visual_history_ns)history->push_back(entry);
                    history->push_back({previous.lifetime,previous.resources,previous.object});
                    world->prior_memberships=std::move(history);
                }
            }
        } else {
            const auto &previous=prior->second.world;
            world->lifetime=previous.lifetime;
            world->resources=previous.resources;
            world->prior_memberships=previous.prior_memberships;
            if(!world->resources || !same_resource(*world->object,*world->resources->value)) {
                // Copy only the short resource event chain. Each event owns
                // immutable mesh/material allocations, not an earlier scene.
                std::vector<const WorldResourceEvent *> retained;
                for(auto event=world->resources.get();event;event=event->previous.get()) {
                    retained.push_back(event);
                    if(event->activation_ns<=game_ns-visual_history_ns)break;
                }
                std::shared_ptr<const WorldResourceEvent> history;
                for(auto it=retained.rbegin();it!=retained.rend();++it)
                    history=std::make_shared<const WorldResourceEvent>(WorldResourceEvent{(*it)->value,(*it)->activation_ns,std::move(history)});
                world->resources=std::make_shared<const WorldResourceEvent>(WorldResourceEvent{world->object,game_ns,std::move(history)});
            }
        }
        LV.visual_roster.insert_or_assign(key,SceneWork::VisualRosterEntry{*world,i,revision});
    }
    for(std::size_t i=0;i<actions.size();++i) if(auto *canvas=std::get_if<Canvas>(&actions[i])) {
        if(!canvas->owner)throw std::runtime_error("native visual canvas has no author identity");
        // Preserve the producer's draw order rather than collapsing repeated
        // parts or treating a legitimate repeated paint as a fatal invariant.
        auto key=std::pair{canvas->owner,std::size_t{0}};
        auto prior=LV.canvas_roster.find(key);
        while(prior!=LV.canvas_roster.end() && prior->second.seen==revision) {
            ++key.second;
            prior=LV.canvas_roster.find(key);
        }
        canvas->events=canvas_event(prior==LV.canvas_roster.end() ? nullptr : prior->second.canvas.events,
            canvas->ink,canvas->bounds,game_ns);
        LV.canvas_roster.insert_or_assign(key,SceneWork::CanvasRosterEntry{*canvas,i,revision});
    }
    std::vector<std::pair<std::size_t,Action>> retiring;
    for(auto at=LV.visual_roster.begin();at!=LV.visual_roster.end();) {
        auto &entry=at->second;
        if(entry.seen!=revision) {
            auto &life=*entry.world.lifetime;
            life.retire(game_ns,false);
            if(life.retirement()<game_ns-visual_history_ns) {at=LV.visual_roster.erase(at);continue;}
            // A retired draw can still be visible at a delayed display time.
            // Its camera owner may no longer be present in the EE seal.
            const auto &object=entry.world.object->source.object;
            for(const auto &state:{object.visual,object.placement_visual})
                if(state)visual_state::remember_camera(camera_sources,*state);
            retiring.emplace_back(entry.ordinal,entry.world);
            std::get<World>(retiring.back().second).authored=false;
        }
        ++at;
    }
    for(auto at=LV.canvas_roster.begin();at!=LV.canvas_roster.end();) {
        auto &entry=at->second;
        if(entry.seen!=revision) {
            entry.canvas.events=canvas_event(entry.canvas.events,{},{},game_ns);
            if(entry.canvas.events->back().activation_ns<game_ns-visual_history_ns) {
                at=LV.canvas_roster.erase(at);continue;
            }
            retiring.emplace_back(entry.ordinal,entry.canvas);
            std::get<Canvas>(retiring.back().second).authored=false;
        }
        ++at;
    }
    // Updating lifetime/camera channels leaves the prepared geometry intact.
    // Only inserting retired actions changes the topology of this tape.
    if (!retiring.empty()) actions_changed();
    insert_retired_actions(actions,retiring);
}

// CT24 Screen sprites read and write only the RGB at their covered sample.
// An opaque layer hides every earlier sprite inside both its unrounded quad
// and its physical scissor. Keep the comparisons in those same two spaces:
// conservative pixel bounds have a guard band and cannot certify coverage.
struct ScreenSpriteRect {
    float left,top,right,bottom;
    const std::uint32_t *scissor;

    bool covers(const ScreenSpriteRect &other) const {
        if (left>other.left || top>other.top || right<other.right || bottom<other.bottom) return false;
        for (unsigned axis=0;axis<2;++axis) {
            if (scissor[axis]>other.scissor[axis] ||
                scissor[axis]+scissor[axis+2]<other.scissor[axis]+other.scissor[axis+2]) return false;
        }
        return true;
    }
};

std::optional<ScreenSpriteRect> screen_sprite_rect(const OwnedScene &scene,const OwnedScene::Draw &draw) {
    const auto &run=draw.run;
    if (!(run.look.ct24_sprite || run.look.ct24_depth_sprite) || run.shapes!=1 || run.vertices!=6 || draw.self_source) return {};
    const auto *v=scene.raster_vertices().data()+run.first_vertex;
    const auto x0=v[0].x,y0=v[0].y,x1=v[4].x,y1=v[4].y;
    if (!(x0<x1 && y0<y1) || v[1].x!=x1 || v[1].y!=y0 || v[2].x!=x0 || v[2].y!=y1 ||
        v[3].x!=x1 || v[3].y!=y0 || v[5].x!=x0 || v[5].y!=y1) return {};
    return ScreenSpriteRect{x0,y0,x1,y1,run.scissor};
}

// Conservative copy boxes include a one-pixel apron. Two CT24 strips that
// share an unclipped invariant edge have exclusive raster sample ownership,
// even when that edge falls directly on a sample center.
bool adjacent_screen_strips(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b) {
    if (a.run.look.ct24_depth_sprite!=b.run.look.ct24_depth_sprite) return false;
    const auto x=screen_sprite_rect(scene,a),y=screen_sprite_rect(scene,b);
    if (!x || !y) return false;
    const bool vertical=x->top==y->top && x->bottom==y->bottom && (x->right==y->left || y->right==x->left);
    const bool horizontal=x->left==y->left && x->right==y->right && (x->bottom==y->top || y->bottom==x->top);
    if (!vertical && !horizontal) return false;
    const auto unclipped=[&](const OwnedScene::Draw &draw,const ScreenSpriteRect &rect) {
        return rect.left>=0 && rect.top>=0 && rect.right<=scene.logical_w && rect.bottom<=scene.logical_h &&
            std::ranges::all_of(std::span(scene.raster_vertices()).subspan(draw.run.first_vertex,draw.run.vertices),
                [](const Vtx &v){return v.z>=0 && v.z<=1;});
    };
    return unclipped(a,*x) && unclipped(b,*y);
}

// Raw Screen triangles use the same xy expression and clip w=1 in vs and
// vs_depth. Complementary halves of an unclipped axis-aligned rectangle
// therefore share one invariant edge, including samples exactly on it.
// Axis alignment keeps the halves disjoint after subpixel rounding as well.
bool adjacent_screen_triangles(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b) {
    const auto raw=[&](const OwnedScene::Draw &draw) {
        const auto &r=draw.run;const auto &l=r.look;
        return r.vertices==3 && r.shapes==1 && l.native_compose && !draw.self_source && !l.reads_fork_alpha &&
            !l.solid_screen && !l.ct24_sprite && !l.ct24_depth_sprite && !l.surface_rgb && !l.scene_rgba8 &&
            scene.setup_for(draw)[3]==PSMCT24;
    };
    if (!raw(a) || !raw(b))return false;
    const auto *v=scene.raster_vertices().data()+a.run.first_vertex;
    const float left=std::min({v[0].x,v[1].x,v[2].x}),right=std::max({v[0].x,v[1].x,v[2].x});
    const float top=std::min({v[0].y,v[1].y,v[2].y}),bottom=std::max({v[0].y,v[1].y,v[2].y});
    if (!(0<=left && left<right && right<=scene.logical_w && 0<=top && top<bottom && bottom<=scene.logical_h))return false;
    const auto corners=[&](const OwnedScene::Draw &draw) {
        unsigned mask=0;
        for(const auto &p:std::span(scene.raster_vertices()).subspan(draw.run.first_vertex,3)) {
            if ((p.x!=left && p.x!=right) || (p.y!=top && p.y!=bottom) || !(p.z>=0 && p.z<=1))return 0u;
            mask|=1u<<(unsigned(p.x==right)+2u*unsigned(p.y==bottom));
        }
        return mask;
    };
    const auto first=corners(a),second=corners(b),edge=first&second;
    return (first|second)==15 && (edge==0b1001 || edge==0b0110);
}

// Between observations, later full-color writes at greater Z cover all the
// samples admitted by an earlier write with the same geometry. Keep the
// last depth writer as well when the last color writer has Z masked.
void cull_covered_screen_draws(const OwnedScene &scene,std::span<scene_snapshot_batch::Rect> bounds) {
    const OwnedScene::Draw *next=nullptr;
    bool later_writes_depth=false;
    std::optional<ScreenSpriteRect> opaque;
    auto n=bounds.size();
    for (auto at=scene.actions.rbegin();at!=scene.actions.rend();++at) {
        const auto &action=*at;
        const auto *draw=std::get_if<OwnedScene::Draw>(&action);
        if (!draw) { next=nullptr; opaque.reset(); continue; }
        auto &area=bounds[--n];
        const auto &run=draw->run;
        const auto &look=run.look;
        const auto &setup=scene.setup_for(*draw);
        if (look.ct24_sprite && !draw->self_source) {
            if (const auto rect=screen_sprite_rect(scene,*draw)) {
                if (opaque && opaque->covers(*rect)) area={};
                else if (look.direct_color && setup[51]==2) opaque=rect;
            }
            next=nullptr;
            continue;
        }
        opaque.reset();
        // solid_screen proves fixed coverage without a per-pixel alpha or
        // scanline test. The flat Z32 proof excludes slopes and saturation.
        if (!look.solid_screen || look.mask!=15 || run.flat_z_compare_mask!=~0u ||
            run.shapes!=1 || draw->self_source || draw->destination || !area.area()) {
            next=nullptr;
            continue;
        }
        const auto same_coverage=[&] {
            if (!next || run.vertices!=next->run.vertices) return false;
            const auto next_z=scene.setup_for(*next)[48];
            if (setup[48]>next_z || (setup[48]==next_z && next->run.look.ztest!=1)) return false;
            for (unsigned axis=0;axis<2;++axis) {
                const auto *later=next->run.scissor;
                if (later[axis]>run.scissor[axis] ||
                    later[axis]+later[axis+2]<run.scissor[axis]+run.scissor[axis+2]) return false;
            }
            const auto vertices=std::span(scene.raster_vertices());
            return std::ranges::equal(vertices.subspan(run.first_vertex,run.vertices),
                vertices.subspan(next->run.first_vertex,run.vertices),
                [](const Vtx &a,const Vtx &b){return a.x==b.x && a.y==b.y;});
        }();
        if (!same_coverage) later_writes_depth=false;
        else if (!look.zwrite || later_writes_depth) area={};
        later_writes_depth |= look.zwrite;
        next=draw;
    }
}

// Both retail opening materials write RGB black and positive zero Z. The
// source-over form has unit weight. CT24 preserves destination alpha even
// when it varies per sample. On a fresh black clear coverage is immaterial.
bool preserves_black_clear(const OwnedScene::Draw &draw,std::span<const Vtx> vertices,
                           const OwnedScene::RasterSetup &setup) {
    const auto &look=draw.run.look;
    const bool opaque=setup[0]==0x0a00u && setup[7]==0x100u;
    const bool over=setup[0]==0xaa08u && setup[7]==0x44100u;
    if ((!opaque && !over) || !look.zwrite || look.ztest || split_draws(look) || look.mask!=7 ||
        look.reads_fork_alpha || draw.texture || draw.self_source || setup[3]!=PSMCT24 || setup[4] ||
        setup[6]!=PSMZ16S || setup[23]!=0xffffu || setup[51]>1 ||
        vertices.size()!=6 || !screen_writes_zero_depth(draw.run,setup.data())) return false;
    return std::ranges::all_of(vertices,[](const Vtx &v) {
        return v.z==0.f && v.r==0.f && v.g==0.f && v.b==0.f && v.a==128.f;
    });
}

// Check the emitted CT24 rectangle: its projection must cover the actual
// drawable, and its RGB must be independent of the preserved alpha and Z.
std::optional<std::array<std::uint8_t,3>> opening_screen_rgb(const OwnedScene::Draw &draw,
        std::span<const Vtx> vertices,const OwnedScene::RasterSetup &setup,
        unsigned width,unsigned height,unsigned logical_w,unsigned logical_h) {
    const auto &run=draw.run;
    const auto &look=run.look;
    if (!look.native_compose || look.mask!=7 || look.ztest || look.zwrite || split_draws(look) ||
        draw.texture || draw.self_source || draw.destination || run.shapes!=1 || vertices.size()!=6 ||
        setup[3]!=PSMCT24 || setup[4] || setup[51]!=1 || setup[7]!=0x44100u ||
        (setup[0]&(2u|4u|64u|128u|1024u|65536u)) || !(setup[0]&2048u) ||
        look.src!=kOne || look.dst!=kZero || look.op || look.reads_fork_alpha || look.solid_screen || look.ct24_sprite ||
        run.scissor[0] || run.scissor[1] || run.scissor[2]!=width || run.scissor[3]!=height) return {};
    const auto &a=vertices[0],&d=vertices[4];
    if (!(a.x<=0.f && a.y<=0.f && d.x>=float(logical_w) && d.y>=float(logical_h))) return {};
    const std::array<float,6> x{a.x,d.x,a.x,d.x,d.x,a.x},y{a.y,a.y,d.y,a.y,d.y,d.y};
    for (unsigned i=0;i<6;++i) {
        const auto &v=vertices[i];
        if (v.x!=x[i] || v.y!=y[i] || !std::isfinite(v.x) || !std::isfinite(v.y) || !(v.z>=0.f && v.z<=1.f) ||
            v.r!=a.r || v.g!=a.g || v.b!=a.b || v.a!=a.a || v.si!=a.si) return {};
    }
    for (float value:{a.r,a.g,a.b,a.a})
        if (!(value>=0.f && value<=255.f) || std::trunc(value)!=value) return {};
    // Mode 1 supplies zero destination to native_shaded. In its source-over
    // equation only the source scaled by its byte alpha survives.
    const auto factor=(setup[0]&8u) && !look.direct_color ? unsigned(a.a) : 128u;
    const auto channel=[&](float v) { return std::uint8_t(std::min(255u,unsigned(v)*factor/128u)); };
    return std::array{channel(a.r),channel(a.g),channel(a.b)};
}

void OwnedScene::prepare_source() const {
    if (device!=LV.ctx.device) throw std::logic_error("Preparing scene geometry on a different device");
    if(geometry_current)return;
    topology.clear();
    topology.insert(topology.end(),{width,height,logical_w,logical_h,scale,std::bit_cast<std::uint32_t>(projection)});
    ::at1::VisualContent content;
    content.add(width);content.add(height);content.add(logical_w);content.add(logical_h);content.add(projection);content.add(clear);
    std::size_t leading_actions=0,leading_topology_words=0;
    // Screen/Field plans name the actual action ordinals of their consumers.
    // A World action is a separator, not a Screen geometry operand. Beyond
    // the last non-World action there are no further ordinals to preserve;
    // one separator represents the entire nonempty terminal World range.
    const auto suffix=std::find_if_not(actions.rbegin(),actions.rend(),
        [](const Action &action){return std::holds_alternative<World>(action);}).base();
    const auto suffix_index=std::size_t(suffix-actions.begin());
    world_actions=0;
    for(std::size_t i=0;i<actions.size();++i) {
        const auto &action=actions[i];
        if(std::holds_alternative<World>(action)) {
            ++world_actions;
            if(i>suffix_index)continue;
        }
        topology.push_back(static_cast<std::uint32_t>(action.index()));
        // Time-dependent owners contribute only their selected state below.
        if(std::holds_alternative<Draw>(action) || std::holds_alternative<Copy>(action))content.add(action.index());
        if(const auto *draw=std::get_if<Draw>(&action)) {
            const auto &r=draw->run;const auto &l=r.look;
            topology.insert(topology.end(),{draw->setup_index,r.first_vertex,r.vertices,r.shapes,r.snapshot_afail,r.flat_z_compare_mask,
                std::uint32_t(r.flat_zero_depth),std::uint32_t(draw->self_source),std::uint32_t(draw->destination),
                std::uint32_t(bool(draw->texture)),
                std::uint32_t(l.ok)|(std::uint32_t(l.skip)<<1)|(std::uint32_t(l.two_pass)<<2)|(std::uint32_t(l.alpha_out)<<3)|
                (std::uint32_t(l.zwrite)<<4)|(std::uint32_t(l.alpha_two)<<5)|(std::uint32_t(l.blend)<<6)|
                (std::uint32_t(l.fix)<<7)|(std::uint32_t(l.scene_rgba8)<<8)|(std::uint32_t(l.gs_source_over)<<9)|
                (std::uint32_t(l.native_compose)<<10)|(std::uint32_t(l.direct_color)<<11)|
                (std::uint32_t(l.sloped_depth)<<13)|(std::uint32_t(l.fused_afail)<<14)|(std::uint32_t(l.hardware_z)<<15)|
                (std::uint32_t(l.live_exact_depth)<<16)|(std::uint32_t(l.reads_fork_alpha)<<17)|(std::uint32_t(l.solid_screen)<<18)|(std::uint32_t(l.ct24_sprite)<<19)|(std::uint32_t(l.ct24_depth_sprite)<<20)|(std::uint32_t(l.surface_rgb)<<21)|(std::uint32_t(l.stock_level_zero)<<22)|(std::uint32_t(l.captured_band)<<23)|(std::uint32_t(l.surface_sampling)<<24),
                l.src,l.dst,l.op,l.premul,l.ztest,l.mask,std::bit_cast<std::uint32_t>(l.constant),l.pabe_pass,
                r.scissor[0],r.scissor[1],r.scissor[2],r.scissor[3],static_cast<std::uint32_t>(r.counts.size())});
            for(const auto count:r.counts)topology.push_back(count);
            content.add(draw->texture ? draw->texture->content_id : 0);
            content.add(draw->self_source);content.add(draw->destination);
        } else if(const auto *copy=std::get_if<Copy>(&action)) {
            const auto &r=copy->source;
            topology.insert(topology.end(),{r.x,r.y,r.w,r.h});content.add(r);
        }
        if (&action==actions.data()+leading_actions &&
            (std::holds_alternative<Draw>(action) || std::holds_alternative<Copy>(action))) {
            ++leading_actions;
            leading_topology_words=topology.size();
        }
    }
    const auto publish=[&](std::shared_ptr<const Geometry> prepared) {
        if (prepared->raster_content) content.add(prepared->raster_content);
        static_content_key=content.key();
        geometry=std::move(prepared);
        geometry_current=true;
    };
    const auto matches=[&](const Geometry &cached) {
        return cached.topology==topology && cached.source_setups==held_setups &&
            cached.source_vertices.size()==held_vertices.size() &&
            (held_vertices.empty() || !std::memcmp(cached.source_vertices.data(),held_vertices.data(),held_vertices.size()*sizeof(Vtx)));
    };
    if(geometry && matches(*geometry)) {publish(geometry);return;}
    for(auto at=LV.visual_geometry.begin();at!=LV.visual_geometry.end();) {
        const auto cached=at->lock();
        if(!cached) {at=LV.visual_geometry.erase(at);continue;}
        ++at;
        if(cached!=geometry && matches(*cached)) {publish(cached);return;}
    }
    auto candidate=std::make_shared<Geometry>();
    candidate->topology=topology;candidate->source_vertices=held_vertices;candidate->source_setups=held_setups;
    candidate->raster_only=leading_actions==actions.size();
    if (!held_vertices.empty() || !held_setups.empty()) {
        // These immutable bytes have already been compared on a cache hit.
        // Only new raster geometry needs a fresh content fingerprint.
        ::at1::VisualContent raster;
        raster.bytes(std::as_bytes(std::span(held_vertices)));
        raster.bytes(std::as_bytes(std::span(held_setups)));
        candidate->raster_content=raster.key();
    }
    std::vector<std::uint8_t> field;
    const auto draw_capacity=std::min(actions.size(),held_vertices.size());
    field.reserve(draw_capacity);
    candidate->bounds.reserve(draw_capacity);
    // Only the most recent source snapshot can supply a self-sampling draw.
    std::size_t source_copy=actions.size();
    for (std::size_t i=0;i<actions.size();++i) {
        const auto &action=actions[i];
        if (std::holds_alternative<World>(action)) continue;
        const auto *draw=std::get_if<Draw>(&action);
        if (!draw) {
            const auto *copy=std::get_if<Copy>(&action);
            if (copy)source_copy=i;
            else if (std::holds_alternative<Canvas>(action))candidate->canvas_actions.push_back(i);
            else candidate->bounded_writers=false;
            continue;
        }
        if (draw->self_source && source_copy<actions.size()) {
            candidate->sampled_source_copies.push_back(source_copy);
            source_copy=actions.size();
        }
        const bool snapshots=draw->destination || scene_copy_exact_depth(draw->run.look);
        const auto vertices=std::span(held_vertices).subspan(draw->run.first_vertex,draw->run.vertices);
        const auto *sc=draw->run.scissor;
        std::array box{sc[0],sc[1],sc[2],sc[3]};
        if (vertices.empty()) throw std::logic_error("Screen draw has no retained vertices");
        if (!i)candidate->opening_rgb=opening_screen_rgb(*draw,vertices,setup_for(*draw),width,height,logical_w,logical_h);
        if (i==candidate->black_clear_prefix && preserves_black_clear(*draw,vertices,setup_for(*draw)))
            ++candidate->black_clear_prefix;
        const auto &look=draw->run.look;
        const bool sampled_bounds=snapshots || look.ct24_sprite || look.ct24_depth_sprite;
        const bool pixel_local=!sampled_bounds && setup_for(*draw)[3]==PSMCT24 &&
            !draw->self_source && !look.reads_fork_alpha &&
            std::ranges::all_of(vertices,[](const Vtx &v) { return v.z>=0.f && v.z<=1.f; });
        if (sampled_bounds || pixel_local) {
            const auto scissor=box;
            const double logical[]{double(logical_w),double(logical_h)};
            const double ratio[]{double(width)/logical[0],double(height)/logical[1]};
            for(unsigned axis=0;axis<2;++axis) {
                const auto at=[&](const Vtx &v){return double(axis ? v.y : v.x);};
                auto lo=at(vertices.front()),hi=lo;
                for(const auto &v:vertices) {
                    const auto value=at(v);
                    if(!std::isfinite(value))candidate->bounded_writers=false;
                    lo=std::min(lo,value);hi=std::max(hi,value);
                }
                // Ordinary CT24 writes have the same unit-W Screen projection.
                // Use raster coverage rather than the hardware scissor as their
                // retained damage bound. Uncertain clip edges keep the scissor.
                if (!sampled_bounds && (!candidate->bounded_writers || !logical[axis] || lo<0 || hi>logical[axis])) {
                    box=scissor;
                    break;
                }
                if(!std::isfinite(lo) || !std::isfinite(hi))continue;
                const auto pad=scene_snapshot_batch::raster_pad;
                const auto first=std::max(double(box[axis]),std::floor(lo*ratio[axis])-pad);
                const auto end=std::min(double(box[axis])+box[axis+2],std::ceil(hi*ratio[axis])+pad);
                if(end<=first) {box[axis+2]=0;break;}
                box[axis]=static_cast<std::uint32_t>(first);box[axis+2]=static_cast<std::uint32_t>(end-first);
            }
        }
        candidate->bounds.push_back({box[0],box[1],box[2],box[3]});
        if(candidate->bounds.back().area())candidate->screen_writes=scene_snapshot_batch::unite(
            candidate->screen_writes,candidate->bounds.back());
        field.push_back(held_field_material(*draw,vertices,*this,candidate->bounds.back()));
        bool ready=true;
        const auto pipeline=[&](At1VkRenderPipeline p,const Look &,bool,bool,std::uint32_t,std::uint32_t){ready &= p!=nullptr;};
        if(split_draws(draw->run.look))record_split_shapes(draw->run,draw->run.look,0,pipeline);
        else ready=pipeline_for(draw->run.look,false,false)!=nullptr;
        if (!ready) throw std::runtime_error("Cannot prepare retained Screen raster pipeline");
    }
    if(!held_vertices.empty()) {
        cull_covered_screen_draws(*this,candidate->bounds);
        candidate->view_words={float(logical_w),float(logical_h),float(height),0};
        // A roster edit invalidates the action plan, not the immutable GPU
        // inputs. Retain the previous owner's exact ranges where possible;
        // consult only the same recent live geometry window as Field.
        const auto adopt_screen=[&](const Geometry &prior) {
            if (!candidate->vertices && prior.vertices &&
                prior.source_vertices.size()==held_vertices.size() &&
                !std::memcmp(prior.source_vertices.data(),held_vertices.data(),held_vertices.size()*sizeof(Vtx)))
                candidate->vertices=prior.vertices;
            if (!candidate->setups && prior.setups && prior.source_setups==held_setups)
                candidate->setups=prior.setups;
            if (!candidate->view && prior.view && prior.view_words==candidate->view_words)
                candidate->view=prior.view;
        };
        if (geometry) adopt_screen(*geometry);
        for (const auto &weak:LV.visual_geometry | std::views::reverse | std::views::take(4)) {
            if (candidate->vertices && candidate->setups && candidate->view) break;
            if (auto prior=weak.lock(); prior && prior!=geometry) adopt_screen(*prior);
        }
        if (!candidate->vertices)
            candidate->vertices=upload_scene_range(device,std::as_bytes(std::span(held_vertices)),At1VkBufferUsage_Vertex);
        if (!candidate->setups)
            candidate->setups=upload_scene_range(device,std::as_bytes(std::span(held_setups)),At1VkBufferUsage_Storage);
        if (!candidate->view)
            candidate->view=upload_scene_range(device,std::as_bytes(std::span(candidate->view_words)),At1VkBufferUsage_Uniform);
        if (!candidate->vertices || !candidate->setups || !candidate->view)
            throw std::runtime_error("Cannot upload retained Screen vertices, setups or view");
        candidate->fields=plan_held_fields(actions,candidate->bounds,field);
        const auto first_other=std::ranges::find_if_not(actions,[&](const Action &action) {
            const auto *draw=std::get_if<Draw>(&action);
            if (!draw || draw->self_source || !draw->texture) return false;
            const auto &run=draw->run;
            if (run.look.ct24_sprite) return true;
            // These writers leave both cleared depth planes at exactly +0,
            // including seams and clipped samples. A seed or a continued
            // physical recording still needs their authored depth writes.
            if (!run.look.ct24_depth_sprite || setup_for(*draw)[48]!=0) return false;
            return std::ranges::all_of(std::span(held_vertices).subspan(run.first_vertex,run.vertices),
                [](const Vtx &v){return std::bit_cast<std::uint32_t>(v.z)==0;});
        });
        candidate->zero_depth_sprite_end=std::size_t(first_other-actions.begin());
        // A mixed scene can have a complete HUD sprite stack after World.
        // Opaque and cutout sprites in the span use the same input-attachment
        // program as its fractional readers and preserve their ordering.
        for (std::size_t i=0,n=0;i<actions.size();) {
            const auto first=i;
            scene_snapshot_batch::Rect area{};
            bool reads=false;
            for (;i<actions.size();++i,++n) {
                const auto *draw=std::get_if<Draw>(&actions[i]);
                if (!draw || !(draw->run.look.ct24_sprite || draw->run.look.ct24_depth_sprite) || draw->self_source || !draw->texture ||
                    (draw->destination && (draw->run.vertices!=6 || setup_for(*draw)[51]))) break;
                if (const auto box=candidate->bounds[n];box.area()) {
                    area=scene_snapshot_batch::unite(area,box);
                    reads|=draw->destination;
                }
            }
            if (reads)candidate->local_sprite_spans.push_back({first,i,area});
            if (i<actions.size()) { n+=std::holds_alternative<Draw>(actions[i]);++i; }
        }
        if(!candidate->fields.empty()) {
            // Only a frozen Screen prefix can precede a later pose. A field
            // wave spanning that frontier still needs its gathered fragments
            // for subsequent resolves, so it cannot be skipped as a unit.
            std::size_t prefix=0,draws=0,vertices=0,setups=0;
            for(;prefix<actions.size();++prefix) {
                if(const auto *draw=std::get_if<Draw>(&actions[prefix])) {
                    if(draw->self_source)break;
                    ++draws;
                    vertices=std::max(vertices,std::size_t(draw->run.first_vertex)+draw->run.vertices);
                    setups=std::max(setups,std::size_t(draw->setup_index)+1);
                } else if(std::holds_alternative<Copy>(actions[prefix])) {
                    // Unobserved copies have no output. A sampled source
                    // snapshot must still exist for its later consumer.
                    if(std::ranges::binary_search(candidate->sampled_source_copies,prefix))break;
                } else break;
            }
            std::uint64_t pixels=0;
            std::size_t waves=0;
            for(const auto &wave:candidate->fields) {
                if(wave.batches.front().action>=prefix)break;
                if(wave.batches.back().action>=prefix) {pixels=0;break;}
                pixels+=wave.pixels;++waves;
            }
            // Restoring three full planes is worthwhile only for a dense
            // prefix. A complete still image has its own presentation lease.
            if(prefix<actions.size() && pixels>=std::uint64_t(width)*height) {
                candidate->field_prefix=prefix;
                candidate->prefix_waves=waves;candidate->prefix_draws=draws;
                scene_snapshot_batch::Rect covered{};
                for(const auto &box:std::span(candidate->bounds).first(draws))
                    if(box.area())covered=scene_snapshot_batch::unite(covered,box);
                // A full clear writes each sample once. A transfer reads
                // and writes it. Clear plus patch moves fewer bytes when
                // the certified footprint covers less than half the target.
                if(covered.area()<std::uint64_t(width)*height/2)candidate->prefix_patch=covered;
                if (prefix==leading_actions) {
                    candidate->prefix_words=leading_topology_words;
                    candidate->prefix_vertices=vertices;
                    candidate->prefix_setups=setups;
                    // Four geometries cover the cache's maximum number of
                    // resident prefixes without scanning older publications.
                    for (const auto &weak:LV.visual_geometry | std::views::reverse | std::views::take(4)) {
                        auto prior=weak.lock();
                        if (prior && candidate->same_field_prefix(*prior)) {
                            candidate->prefix_identity=prior->prefix_identity;
                            break;
                        }
                    }
                }
                if (!candidate->prefix_identity) candidate->prefix_identity=std::make_shared<const char>(0);
            }
        }
        if (!candidate->fields.empty() && !g_gpu.field_ordered) {
            std::vector<std::uint32_t> words;
            const auto alignment=std::max<std::size_t>(4,g_gpu.field_storage_alignment);
            unsigned binding_index=0;
            const auto append=[&](std::span<const std::array<std::uint32_t,8>> shapes,scene_snapshot_batch::Rect bounds={}) {
                const auto offset=(words.size()*4+alignment-1)/alignment*alignment;
                words.resize(offset/4);
                words.insert(words.end(),{static_cast<std::uint32_t>(shapes.size()),0,0,0,bounds.x,bounds.y,bounds.w,bounds.h});
                for(const auto &shape:shapes)words.insert(words.end(),shape.begin(),shape.end());
                return HeldFieldWave::Binding{offset,words.size()*4-offset,binding_index++};
            };
            for(auto &wave:candidate->fields) {
                wave.binding=append(wave.shapes);
                for(auto &batch:wave.batches)
                    batch.binding=append(std::span(wave.shapes).subspan(batch.first,batch.count),batch.bounds);
            }
            // Batch offsets and the action plan above are still calculated
            // for this roster. The serialized storage range can be shared
            // only if every word, including its padding and bounds, matches.
            const auto adopt_metadata=[&](const Geometry &prior) {
                if (prior.metadata && prior.metadata_words && *prior.metadata_words==words) {
                    candidate->metadata=prior.metadata;
                    candidate->metadata_words=prior.metadata_words;
                }
            };
            if (geometry) adopt_metadata(*geometry);
            for (const auto &weak:LV.visual_geometry | std::views::reverse | std::views::take(4)) {
                if (candidate->metadata) break;
                if (auto prior=weak.lock(); prior && prior!=geometry) adopt_metadata(*prior);
            }
            if (!candidate->metadata) {
                candidate->metadata=upload_scene_range(device,std::as_bytes(std::span(words)),At1VkBufferUsage_Storage);
                if (!candidate->metadata) throw std::runtime_error("Cannot upload retained Field metadata");
                candidate->metadata_words=std::make_shared<const std::vector<std::uint32_t>>(std::move(words));
            }
        }
    }
    // Both a held canvas and CT24 Screen feedback read only the destination
    // at the pixel they write. Other action types can observe a wider region.
    candidate->pixel_local_screen=candidate->bounded_writers && candidate->fields.empty() &&
        std::ranges::all_of(actions,[&](const Action &action) {
            if (std::holds_alternative<Canvas>(action))return true;
            const auto *draw=std::get_if<Draw>(&action);
            return draw && !draw->self_source && !draw->run.look.reads_fork_alpha && setup_for(*draw)[3]==PSMCT24;
        });
    LV.visual_geometry.push_back(candidate);
    publish(std::move(candidate));
}

// A fixed selection owns its action roster and paint receipt. Its published
// Geometry already contains the exact raster vertices, setup words and
// topology. The admission writer alone needs another mutable copy of them.
void OwnedScene::capture_fixed(const OwnedScene &source) {
    device=source.device;
    continuity=source.continuity; layout_generation=source.layout_generation; picture=source.picture;
    source_time_ns=source.source_time_ns; camera_sources=source.camera_sources;
    width=source.width; height=source.height; logical_w=source.logical_w; logical_h=source.logical_h;
    scale=source.scale; projection=source.projection; clear=source.clear; trace=source.trace;
    seed=source.seed; has_source_copy=source.has_source_copy;
    source_depth_initialized=source.source_depth_initialized;
    authored_depth_actions=source.authored_depth_actions;
    actions=source.actions;
    geometry=source.geometry; geometry_current=true; static_content_key=source.static_content_key;
    world_actions=source.world_actions;
    held_vertices.clear(); held_setups.clear(); topology.clear();
    roster_revision=0;
    events_published=false; fixed_lifetimes=true; fixed_publication.reset();
    paint_owner.lifetime=source.paint_owner.lifetime;
    paint_owner.submitted_output.reset();
}

static bool replay_held_canvas(At1VkEncoder encoder,At1VkTexture color,const HeldCanvasInk &ink,
                               scene_snapshot_batch::Rect bounds,std::span<const scene_snapshot_batch::Rect> regions) {
    if (!g_gpu.canvas_replay) return false;
    At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,
                                     AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    entries[0].binding=7;entries[0].textureView=color;
    entries[1].binding=8;entries[1].textureView=ink.texture;
    entries[2].binding=10;
    auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    desc.layout=g_gpu.canvas_replay_layout;desc.entryCount=std::size(entries);desc.entries=entries;
    const auto release=[](At1VkDescriptorSet group) { memlog::del_group(group); };
    using Group=std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(release)>;
    constexpr auto capacity=scene_snapshot_batch::DisjointRects::capacity;
    std::array<Group,capacity> groups{};
    std::array<At1VkComputeDispatch,capacity> dispatches;
    std::size_t count=0;
    for (const auto region:regions) {
        canvas_replay_params.upload(LV.ctx.device,{region.x,region.y,region.w,region.h,
            region.x-bounds.x,region.y-bounds.y,ink.preserve_alpha,0}).bind(entries[2]);
        auto &group=groups[count];
        group.reset(memlog::new_group(LV.ctx.device,&desc));
        if (!group) return false;
        auto &dispatch=dispatches[count++];
        dispatch={};
        dispatch.pipeline=g_gpu.canvas_replay;
        dispatch.sets[0]={group.get(),0,nullptr};
        dispatch.workgroups[0]=(region.w+7)/8;
        dispatch.workgroups[1]=(region.h+7)/8;
        dispatch.workgroups[2]=1;
    }
    const At1VkComputeUse uses[]{
        {.image=color,.writable=true}, {.image=ink.texture}};
    // Regions of this layer write disjoint pixels. The one resource frontier
    // still orders it against the preceding and following Canvas layers.
    at1VkEncoderDispatch(encoder,dispatches.data(),count,uses,std::size(uses));
    return true;
}

bool record_motion_seed(At1VkEncoder encoder,const OwnedScene::Seed &seed,
        const ::at1::vulkan_scene::VisualTarget &output,SceneDepth &scratch,scene_snapshot_batch::Rect area={},
        std::optional<scene_snapshot_batch::Rect> previous_suffix={},bool same_depth_revision=false) {
    const bool retain_exact=same_depth_revision && seed.exact_float_view && seed.z24_range;
    // A clipped Field seed is stored at image origin. A previously painted
    // target needs only the intersection of its disturbed area and that
    // seed; its remaining dirty pixels are restored by the authored clear.
    const auto patch=area;
    if(previous_suffix) {
        area=*previous_suffix;
        if(patch.area())area=scene_snapshot_batch::intersection(area,patch);
    } else if(!area.area())area={0,0,output.layout().width,output.layout().height};
    const At1VkExtent3D extent{area.w,area.h,1};
    const At1VkOrigin3D destination{area.x,area.y,0};
    if (area.area()) {
        // Screen patch seeds store their rectangle at the origin. A World
        // background instead owns full-size planes in target coordinates.
        const auto source=previous_suffix ? At1VkOrigin3D{
            destination.x-(patch.area() ? patch.x : 0u),
            destination.y-(patch.area() ? patch.y : 0u),0} : At1VkOrigin3D{};
        const bool copy_exact=seed.exact && (!previous_suffix || retain_exact);
        copy_seed_attachments(encoder,extent,{{{seed.color,output.color()},
            {copy_exact ? seed.exact : nullptr,copy_exact ? scratch.integer : nullptr},
            {seed.depth,seed.depth ? output.depth() : nullptr}}},source,destination);
    }
    // R32 is shared by display slots; a saturated/noncanonical history can
    // also require a full export after a bounded native depth writer.
    if (seed.exact && previous_suffix && !retain_exact) {
        if(patch.area())throw std::logic_error("A clipped prefix repair requires the same exact depth owner");
        copy_seed_plane(encoder,seed.exact,scratch.integer,{output.layout().width,output.layout().height,1});
    }
    scratch.exact_float_view=seed.exact_float_view;
    scratch.z16_range=seed.z16_range;
    scratch.z24_range=seed.z24_range;
    // A full-size D32-only seed defines raw depth by conversion. With
    // the same shared R32 owner, pixels outside both the old pending range
    // and the restored suffix still contain exactly that conversion.
    const bool partial_export=previous_suffix && same_depth_revision && !patch.area() &&
        !seed.exact && !seed.known_depth && seed.authority==DepthAuthority::raster &&
        (!scratch.integer_pending() || scratch.dirty_integer_.area());
    const auto export_area=partial_export && scratch.integer_pending() ?
        scene_snapshot_batch::unite(area,scratch.dirty_integer_) : area;
    scratch.reset_dirty_integer(partial_export ? export_area : scene_snapshot_batch::Rect{});
    scratch.authority=partial_export && !export_area.area() ? DepthAuthority::paired_from_raster : seed.authority;
    if(!seed.known_depth) return true;

    // Keep the copied RGBA out of this pass. The Z-only targets are the
    // existing exclusive output and raw replay scratch, never the sources.
    if (previous_suffix && retain_exact && !area.area()) return true;
    const auto known=*seed.known_depth;
    auto exact=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    exact.view=scratch.integer;exact.loadOp=At1VkLoadOp_Clear;exact.storeOp=At1VkStoreOp_Store;
    exact.clearValue.r=double(known.raw);
    auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view=output.views().depth;depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
    depth.depthClearValue=float(known.raw)/16777216.f;
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount=1;desc.colorAttachments=&exact;
    if(known.float_known) desc.depthStencilAttachment=&depth;
    if(previous_suffix && retain_exact) {
        desc.renderArea[0]=area.x;desc.renderArea[1]=area.y;
        desc.renderArea[2]=area.w;desc.renderArea[3]=area.h;
    }
    const auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);
    if(!pass) return false;
    at1VkRenderPassEnd(pass);
    return true;
}

namespace {
template<class T>
bool equal_raster_bytes(const T &a,const T &b) noexcept {
    static_assert(std::is_trivially_copyable_v<T>);
    return std::memcmp(&a,&b,sizeof(T))==0;
}
struct SampledCamera {
    std::optional<::at1::vulkan_scene::VisualCamera> camera;
    scene_source::Matrix view{},projection_matrix{};
    bool consistent=true;
    void observe(const scene_source::Camera &c,float projection) {
        if(!consistent)return;
        if(!scene_source::valid(c)) { consistent=false; return; }
        if(camera) {
            if(camera->identity!=c.identity || camera->generation!=c.generation) {
                consistent=false;return;
            }
            if(view==c.view && projection_matrix==c.projection)return;
        }
        const auto matrix=scene_camera::multiply(c.projection,c.view);
        const auto words=std::bit_cast<std::array<float,16>>(matrix);
        if(!camera)camera=::at1::vulkan_scene::VisualCamera{c.identity,c.generation,c.sample,words,projection};
        else consistent=camera->world_to_screen==words;
        view=c.view;projection_matrix=c.projection;
    }
    std::optional<::at1::vulkan_scene::VisualCamera> result() const {
        return consistent ? camera : std::nullopt;
    }
};
}

const SceneWorldDraw &OwnedScene::sample_world(WorldPose &sample,const World &world,const WorldInstance &node,
        std::int64_t time,bool physical) {
    auto &preparation=node.preparation(physical);
    const auto &source=node.source.object;
    if (world.object.get()==&node && !preparation.held_local.has_value() && source.program &&
        !source.animation && !source.visual && !source.placement_visual && !source.visual_updates &&
        !source.placement_updates && source.space!=scene_source::WorldSpace::particle &&
        (!source.program->skin || !source.program->skin->animated()))
        preparation.held_local=true;
    if(world.object.get()==&node && preparation.held_local.value_or(false)) {
        // The authored mesh-local state was checked against its only held
        // coefficient value. Camera leases can still advance independently.
        const auto &o=node.source.object;
        sample.view=&o.source.camera;
        for(const auto *state:{o.visual.get(),o.placement_visual.get()})
            if(state && visual_state::evaluate_camera(sample.camera,*state,time)) {
                sample.view=&sample.camera;break;
            }
        return node.source;
    }
    auto &pose=sample.sampled;
    pose=node.source;
    if(&world.object->source!=&node.source) {
        const auto &current=world.object->source.object;
        if(node.source.object.actor_local_revision &&
           node.source.object.actor_local_revision!=current.actor_local_revision) {
            // The selected HSE event owns its model chart, UV, opacity and
            // texture together. Only the actor parent and camera may advance
            // independently of this discrete cel.
            pose.object.placement_visual=current.placement_visual;
            pose.object.placement_updates=current.placement_updates;
            pose.object.source.camera=current.source.camera;
        } else pose.object=current;
    }
    visual_state::evaluate_into(pose.object,{0,time});
    // Numeric channels use the selected compatible trajectory while the
    // mesh, atlas and material obey their own activation event.
    pose.object.geometry=node.source.object.geometry;
    pose.object.prim=node.source.object.prim;pose.object.space=node.source.object.space;
    pose.object.source.local=node.source.object.source.local;
    if(bool(pose.object.program)!=bool(node.source.object.program) ||
       (pose.object.program && pose.object.program->program!=node.source.object.program->program))
        pose.object.program=node.source.object.program;
    sample.view=&pose.object.source.camera;
    if(world.object.get()==&node && !preparation.held_local.has_value()) {
        const auto &a=node.source.object,&b=pose.object;
        const auto held=[](const auto &state) {
            return !state || ((!state->object || state->object->held()) && (!state->actor || state->actor->held()));
        };
        // A skin, particle camera, live object channel or a retained segment
        // with two different times must keep using the full sampler.
        preparation.held_local=!a.animation && !a.program && a.space!=scene_source::WorldSpace::particle &&
            !a.visual_updates && !a.placement_updates && held(a.visual) && held(a.placement_visual) &&
            equal_raster_bytes(LocalInputs(a),LocalInputs(b));
    }
    return pose;
}

void OwnedScene::WorldSamples::append(const WorldInstance &node,const scene_source::WorldDraw &object,
        const scene_source::Camera &view,const WorldModelUniform &program,bool source_program) {
    const CameraInputs camera(view);
    if(cameras.empty() || !equal_raster_bytes(cameras.back(),camera))cameras.push_back(camera);
    Entry entry{&node,cameras.size()-1};
    if(&object!=&node.source.object) {
        const LocalInputs local(object);
        if (!equal_raster_bytes(local,LocalInputs(node.source.object))) {
            entry.local=locals.size();
            locals.push_back(local);
        }
    }
    if(object.program && !source_program) {
        if(programs.empty() || programs.back()!=program)programs.push_back(program);
        entry.program=programs.size()-1;
    }
    entries.push_back(entry);
}

bool OwnedScene::WorldSamples::matches(const Entry &entry,const scene_source::WorldDraw &o,
        const scene_source::Camera &view) const {
    if(!equal_raster_bytes(cameras[entry.camera],CameraInputs(view)))return false;
    if(entry.local!=source)return equal_raster_bytes(locals[entry.local],LocalInputs(o));
    return &o==&entry.node->source.object || equal_raster_bytes(LocalInputs(entry.node->source.object),LocalInputs(o));
}

// A new EE publication may acquire a fresh instance for the same rigid draw
// while its preceding image is in flight. Compare the retained raster inputs
// separately from the local pose and camera sampled at presentation time.
bool same_rigid_world_draw(const WorldInstance &a,const WorldInstance &b) {
    const auto &s=a.source, &t=b.source;
    const auto &x=s.object, &y=t.object;
    // Source leases and any explicit decoded view describe the sampled
    // texture even before the material has allocated its GPU representation.
    return !x.program && !y.program && !x.animation && !y.animation &&
        !a.sampled_surface && !b.sampled_surface &&
        x.space!=scene_source::WorldSpace::particle && x.space==y.space &&
        x.panorama_edge==scene_source::PanoramaEdge::none && x.panorama_edge==y.panorama_edge &&
        a.mesh==b.mesh && a.material==b.material && a.texture==b.texture &&
        s.native_image==t.native_image && x.geometry==y.geometry && x.atlas_cell==y.atlas_cell &&
        x.prim==y.prim && x.source.kind==y.source.kind && x.source.version==y.source.version &&
        x.source.local==y.source.local && x.source.anchor==y.source.anchor &&
        s.room_visibility==t.room_visibility && s.room_member==t.room_member &&
        s.width==t.width && s.height==t.height && s.xy_offset==t.xy_offset && a.scissor==b.scissor &&
        !x.floor_plane_count && !y.floor_plane_count && s.replacement==t.replacement &&
        s.setup==t.setup && s.mipmaps==t.mipmaps;
}

bool same_raster_state(const OwnedScene::Draw &left,const OwnedScene::Draw &right) {
    const auto &a=left.run, &b=right.run;
    const auto &l=a.look, &r=b.look;
    return left.texture==right.texture &&
        left.self_source==right.self_source && left.destination==right.destination &&
        a.vertices==b.vertices && a.shapes==b.shapes &&
        a.snapshot_afail==b.snapshot_afail && a.flat_z_compare_mask==b.flat_z_compare_mask &&
        a.flat_zero_depth==b.flat_zero_depth && a.counts==b.counts && equal_raster_bytes(a.scissor,b.scissor) &&
        l==r && equal_raster_bytes(l.constant,r.constant) && l.fused_afail==r.fused_afail &&
        l.hardware_z==r.hardware_z && l.live_exact_depth==r.live_exact_depth &&
        l.reads_fork_alpha==r.reads_fork_alpha;
}

bool same_raster_draw(const OwnedScene::Draw &left,const OwnedScene::Draw &right) {
    return left.setup_index==right.setup_index && left.run.first_vertex==right.run.first_vertex &&
        same_raster_state(left,right);
}

#include "physical_world_operand.inc"

std::optional<::at1::vulkan_scene::VisualReuse> OwnedScene::reuse_recording(
        const ::at1::vulkan_scene::VisualScene &recording,
        const ::at1::vulkan_scene::VisualTarget &target,std::int64_t time) const {
    const auto *old=dynamic_cast<const OwnedScene *>(&recording);
    return old ? match_paint(*old,target,time,false) : std::nullopt;
}

std::optional<::at1::vulkan_scene::VisualReuse> OwnedScene::match_paint(const OwnedScene &previous,
        const ::at1::vulkan_scene::VisualTarget &target,std::int64_t time,bool physical) const {
    const bool authored_samples=physical || authored_only();
    const auto scene_history=authored_samples ? visual_state::SceneHistory::authored : visual_state::SceneHistory::visual;
    ps2::visual_state::SceneSampleScope sample_scope(nullptr,!physical,{},camera_sources,time,scene_history);
    const auto *old=&previous;
    const auto *paint=old->paint_for(target);
    if(!paint || !paint->submitted || !paint->reusable || time<0 || trace || seed!=paint->seed || device!=old->device ||
       chart()!=old->chart() || clear!=old->clear ||
       actions.size()!=old->actions.size())return {};
#ifdef _WIN32
    if(at1_input_response::enabled())return {};
#endif
    // Compare the ordered action stream. For raw draws the previous scene
    // lease keeps the vertex/setup bytes and decoded texture generation live.
    const bool shared_geometry=geometry_current && old->geometry_current && geometry && geometry==old->geometry;
    if (shared_geometry && geometry->raster_only) {
        // Geometry admission already compared every raster operand and copy
        // rectangle. Texture generations belong to each publication separately.
        if (this!=old) {
            for (std::size_t i=0;i<actions.size();++i) {
                const auto *draw=std::get_if<Draw>(&actions[i]);
                if (draw && draw->texture!=std::get<Draw>(old->actions[i]).texture) return {};
            }
        }
        if(scene_trace::observing())
            scene_trace::graphics(scene_trace::Stage::reuse,
                {scene_trace::ns(time),scene_trace::ns(paint->time),picture,old->picture,target.generation(),paint->sample.content});
        return ::at1::vulkan_scene::VisualReuse{paint->sample.content,paint->sample.camera};
    }
    if(this!=old && !shared_geometry) {
        const auto &vertices=raster_vertices(), &previous=old->raster_vertices();
        if (raster_setups()!=old->raster_setups() || vertices.size()!=previous.size() ||
            (!vertices.empty() && std::memcmp(vertices.data(),previous.data(),vertices.size()*sizeof(Vtx))))return {};
    }
    SampledCamera camera;
    std::size_t canvas_index=0,world_index=0;
    WorldPose pose;
    for(std::size_t i=0;i<actions.size();++i) {
        const auto &action=actions[i], &prior=old->actions[i];
        if(action.index()!=prior.index())return {};
        if(const auto *world=std::get_if<World>(&action)) {
            const auto &painted=paint->worlds.entries[world_index++];
            if(!world->visible(time,authored_samples)) { if(painted.node)return {}; continue; }
            const auto &node=world->resource_at(time,authored_samples);
            if(!painted.node || (&node!=painted.node && !same_rigid_world_draw(node,*painted.node)))return {};
            const auto &object=sample_world(pose,*world,node,time,physical).object;
            if(!paint->worlds.matches(painted,object,*pose.view))return {};
            if(object.program) {
                const auto &before=painted.program==WorldSamples::source
                    ? painted.node->program_state : paint->worlds.programs[painted.program];
                if(&object==&node.source.object && !object.program->uv) {
                    if(&before!=&node.program_state && before!=node.program_state)return {};
                } else {
                    const auto program=world_model_uniform(object,time,&pose.model_camera);
                    if(program.reads_uv_buffer() || program!=before)return {};
                }
            }
            camera.observe(*pose.view,projection);
        } else if(const auto *canvas=std::get_if<Canvas>(&action)) {
            const auto now=canvas->sample(time,authored_samples);
            const auto &before=paint->canvases[canvas_index++];
            if(bool(now)!=bool(before) || (now && (now.ink!=before.ink ||
                canvas->owner!=std::get<Canvas>(prior).owner ||
                !equal_raster_bytes(now.bounds,before.bounds))))return {};
        } else if(const auto *draw=std::get_if<Draw>(&action)) {
            if(this==old)continue;
            if (!same_raster_draw(*draw,std::get<Draw>(prior)))return {};
        } else if(const auto *copy=std::get_if<Copy>(&action)) {
            if(*copy!=std::get<Copy>(prior))return {};
        } else if(const auto *authored=std::get_if<Authored>(&action)) {
            const auto &previous=std::get<Authored>(prior);
            if(!authored->resident || !previous.resident ||
               !authored->resident->same_scene_sample(time,*previous.resident,paint->time))return {};
        }
    }
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::reuse,
            {scene_trace::ns(time),scene_trace::ns(paint->time),picture,old->picture,target.generation(),paint->sample.content});
    return ::at1::vulkan_scene::VisualReuse{paint->sample.content,camera.result()};
}

// The display content key describes numeric inputs only. Feed one packed
// record to the existing bulk digest; source pointers, optional storage and
// padding from the C++ WorldDraw never enter the identity.
std::uint64_t world_visual_key(const WorldInstance &node,const scene_source::WorldDraw &o,
        const scene_source::Camera &camera,const WorldModelUniform *program) noexcept {
    struct Inputs {
        std::array<std::uint64_t,7> resources;
        scene_source::Matrix local,model,view,projection;
        scene_source::Vector anchor,uv;
        scene_source::Basis billboard;
        scene_source::WorldParticleState particle;
        std::array<scene_source::Vector,scene_source::floor_clip_capacity> planes;
        std::uint32_t tint,floor_count;
        float fog;
        std::uint32_t sampled_surface;
    };
    static_assert(sizeof(Inputs)==7*8+4*64+2*16+48+96+scene_source::floor_clip_capacity*16+4*4);
    const Inputs inputs{
        {o.resource,o.lifetime,o.instance,o.geometry->revision,o.geometry->variant,
         node.sampled_surface ? node.sampled_surface.generation : 0,program ? XXH3_64bits(program,sizeof(*program)) : 0},
        o.source.local,o.model,camera.view,camera.projection,o.source.anchor,
        o.uv_transform,o.source.billboard,o.particle,o.floor_planes,o.tint,o.floor_plane_count,
        o.fog,std::uint32_t(bool(node.sampled_surface))};
    return XXH3_64bits(&inputs,sizeof(inputs));
}

void OwnedScene::recording_submitted(const ::at1::vulkan_scene::VisualTarget &target) const {
    if(auto *paint=paint_for(target); paint && !paint->submitted) {
        LV.replay_scratch.prefixes.submit(*this,target);
        paint->submitted=true;
        if (paint->reusable) paint_owner.submitted_output=target.weak_from_this();
        if(paint->model_capture)paint->model_capture->store(true,std::memory_order_release);
    }
}

#include "physical_world_prefix.inc"

// All these draws read immutable texels and at most the destination at their
// own pixel. Replaying the full ordered stack inside the union of changed
// footprints therefore reconstructs its color without touching any other pixel.
scene_snapshot_batch::DisjointRects OwnedScene::screen_damage(const OwnedScene &prior,std::int64_t prior_time,std::int64_t time) const {
    using scene_snapshot_batch::Rect;
    scene_snapshot_batch::DisjointRects damage;
    const auto matches=[&](const Draw &a,const Draw &b) {
        if (!same_raster_state(a,b) || setup_for(a)!=prior.setup_for(b)) return false;
        const auto left=std::span(raster_vertices()).subspan(a.run.first_vertex,a.run.vertices);
        const auto right=std::span(prior.raster_vertices()).subspan(b.run.first_vertex,b.run.vertices);
        return std::ranges::equal(left,right,[](const Vtx &x,const Vtx &y) {
            return !std::memcmp(&x,&y,offsetof(Vtx,si)) && !((x.si^y.si)&0xc0000000u);
        });
    };
    auto end=geometry->bounds.size(),old_end=prior.geometry->bounds.size();
    // If neither frame interleaves a canvas, a proven identical tail did not
    // change just because a glyph shifted its position in the draw list.
    if (actions.size()==end && prior.actions.size()==old_end && end!=old_end)
        while (end && old_end && matches(std::get<Draw>(actions[end-1]),std::get<Draw>(prior.actions[old_end-1]))) {
            --end;--old_end;
        }
    const auto next_draw=[](std::span<const Action> &remaining) -> const Draw * {
        while (!remaining.empty()) {
            const auto *draw=std::get_if<Draw>(&remaining.front());
            remaining=remaining.subspan(1);
            if (draw)return draw;
        }
        return nullptr;
    };
    auto now=std::span<const Action>(actions),old=std::span<const Action>(prior.actions);
    const auto shared=std::min(end,old_end);
    for(std::size_t n=0;n<shared;++n) {
        const auto &a=*next_draw(now), &b=*next_draw(old);
        if (matches(a,b))continue;
        damage.include(geometry->bounds[n]);damage.include(prior.geometry->bounds[n]);
    }
    for (const auto box:std::span(geometry->bounds).subspan(shared,end-shared))damage.include(box);
    for (const auto box:std::span(prior.geometry->bounds).subspan(shared,old_end-shared))damage.include(box);
    const auto &canvases=geometry->canvas_actions, &old_canvases=prior.geometry->canvas_actions;
    if (canvases.empty() && old_canvases.empty())return damage;
    const auto event_at=[](const OwnedScene &scene,std::size_t i,std::int64_t t) {
        return std::get<Canvas>(scene.actions[i]).sample(t,scene.authored_only());
    };
    // An insertion or removal can move identical ink across a Draw. If its
    // ordering changed, restore every old and new visible canvas footprint.
    if (canvases==old_canvases) {
        for (auto i:canvases) {
            const auto a=event_at(*this,i,time),b=event_at(prior,i,prior_time);
            if (a && b && a.ink==b.ink && a.bounds==b.bounds)continue;
            if (a)damage.include(a.bounds);
            if (b)damage.include(b.bounds);
        }
    } else {
        for (auto i:old_canvases)if (auto event=event_at(prior,i,prior_time))damage.include(event.bounds);
        for (auto i:canvases)if (auto event=event_at(*this,i,time))damage.include(event.bounds);
    }
    return damage;
}

bool OwnedScene::record(std::int64_t game_time_ns,At1VkEncoder encoder,
        const ::at1::vulkan_scene::VisualTarget &output,Gen *physical,std::optional<std::size_t> applied,
        const OwnedScene *prior,SourcePaint *source_paint) const try {
    const bool authored_samples=physical || authored_only();
    const bool preserve_source_depth=physical && !uses_shared_source_depth();
    const auto scene_history=authored_samples ?
        visual_state::SceneHistory::authored : visual_state::SceneHistory::visual;
    ps2::visual_state::SceneSampleScope sample_scope(nullptr,!physical,{},camera_sources,game_time_ns,scene_history);
    const auto *prior_paint=!physical && prior ? prior->paint_for(output) : nullptr;
    const auto prior_room=prior_paint && prior_paint->submitted && prior_paint->reusable ? prior_paint->room : RoomPaint{};
    const auto old_depth_revision=physical ? 0 : LV.replay_depth_revision;
    if (!physical) {
        LV.replay_scratch.prefixes.pending.reset();
        LV.replay_scratch.prefixes.restored_by=nullptr;
    }
    auto first=applied.value_or(0);
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::record,{scene_trace::ns(game_time_ns),picture,layout_generation,
            continuity,output.generation(),bool(physical),first,seed ? seed->content_key : 0});
    if (!encoder) throw std::logic_error("Missing recording encoder");
    if (game_time_ns<0) throw std::logic_error("Negative visual sample time");
    if (device!=LV.ctx.device) throw std::logic_error("Scene belongs to a different Vulkan device");
    if (layout_generation && output.layout().generation!=layout_generation)
        throw std::logic_error("Output layout generation differs from the retained scene generation "+
            std::to_string(layout_generation));
    if (output.layout().width!=width || output.layout().height!=height || output.views().x_scale!=projection)
        throw std::logic_error("Output chart differs from the scene chart");
    prepare_source();
    // A physical bank can be read before its retained scene gets a picture ID.
    // Charge its raster work to the source consuming it, independently of the
    // admission counters in the enclosing scope.
    const auto source_tick=draw_trace::current ? draw_trace::current->id().source : 0;
    const auto draw_frame=draw_trace::open(physical ? "physical" : "visual",physical ? source_tick : picture,0,game_time_ns,0);
    const bool trace_visual=draw_frame && !physical;
    const draw_trace::Current draw_scope(draw_frame);
    draw_trace::watch(encoder);
    using Box=scene_snapshot_batch::Rect;
    const auto begin=tail_trace::Clock::now();
    const auto actions=std::span(this->actions);
    std::optional<Box> content_bounds;
    const auto pixels=std::uint64_t(width)*height;
    if (!physical && !applied && !seed && !clear[0] && !clear[1] && !clear[2] &&
        geometry->bounded_writers && geometry->canvas_actions.empty() && world_actions<=64 &&
        geometry->screen_writes.area()<pixels-pixels/4)
        content_bounds=geometry->screen_writes;
    ::at1::VisualContent content;content.add(static_content_key);
    scene_snapshot_batch::DisjointRects damage_regions;
    if (prior_paint && prior_paint->submitted && prior_paint->reusable && !trace && !trace_visual && !seed && !prior->seed &&
        prior_paint->screen_depth_revision && prior_paint->screen_depth_revision==LV.replay_depth_revision &&
        device==prior->device && chart()==prior->chart() && clear==prior->clear &&
        geometry->pixel_local_screen && prior->geometry && prior->geometry->pixel_local_screen) {
        damage_regions=screen_damage(*prior,prior_paint->time,game_time_ns);
        if (damage_regions.area()>=pixels/2)damage_regions={};
    }
    const auto damage=damage_regions.bounds();
    const auto for_replay=[&](Box bounds,auto emit) {
        if (damage.area()) damage_regions.clip(bounds,emit);
        else if (bounds.area()) emit(bounds);
    };
    bool content_known=!seed || seed->content_key;
    if(seed)content.add(seed->content_key);
    SampledCamera camera;
    TargetPaint *paint=nullptr;
    if (!physical || source_paint) {
        paint=dynamic_cast<TargetPaint *>(output.recording.get());
        if (!paint) {
            auto fresh=std::make_unique<TargetPaint>();
            paint=fresh.get();
            output.recording=std::move(fresh);
        }
        // Publish the owner only after the complete recording succeeds.
        paint->lifetime.reset();
        paint->room={};paint->bounds.reset();paint->model_capture.reset();
        paint->submitted=false;paint->reusable=false;paint->seed.reset();
        paint->canvases.clear();paint->worlds.clear();
    }
    bool can_reuse=!trace && !trace_visual;
#ifdef _WIN32
    can_reuse &= !at1_input_response::enabled();
#endif
    // Each segment's hierarchy is evaluated once per sampled camera and
    // logical target origin. Both material contexts can share a mask when
    // their aperture is identical; otherwise they get distinct masks.
    struct RoomSample {
        scene_source::Camera camera;
        scene_source::Basis billboard;
        std::array<std::uint32_t,2> origin;
        std::vector<std::uint8_t> visible;
    };
    std::unordered_map<const scene_source::RoomVisibility *,std::vector<RoomSample>> room_samples;
    const scene_source::RoomVisibility *last_room{};
    const RoomSample *last_sample{};
    enum class RoomMember { untested, visible, outside };
    const auto room_member=[&](const SceneWorldDraw &source,const scene_source::WorldDraw &object,const scene_source::Camera &c) {
        constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
        if(!source.room_visibility || source.width!=logical_w || source.height!=logical_h ||
           object.space!=scene_source::WorldSpace::billboard || object.model!=identity ||
           object.program || object.animation || object.floor_plane_count ||
           object.panorama_edge!=scene_source::PanoramaEdge::none ||
           object.source.anchor!=source.object.source.anchor ||
           object.geometry!=source.object.geometry)return RoomMember::untested;
        const auto matches=[&](const RoomSample &entry) {
            return entry.camera==c && entry.billboard==object.source.billboard && entry.origin==source.xy_offset;
        };
        const auto membership=[&](const RoomSample &entry) {
            if (source.room_member>=entry.visible.size()) return RoomMember::untested;
            return entry.visible[source.room_member] ? RoomMember::visible : RoomMember::outside;
        };
        if(last_room==source.room_visibility.get() && last_sample && matches(*last_sample))
            return membership(*last_sample);
        auto &samples=room_samples[source.room_visibility.get()];
        auto sample=std::find_if(samples.begin(),samples.end(),matches);
        if(sample==samples.end()) {
            const auto aperture=scene_source::RoomAperture::make(c,object.source.billboard,
                {logical_w,logical_h,projection},source.xy_offset);
            samples.push_back({c,object.source.billboard,source.xy_offset,
                aperture ? source.room_visibility->visible_mask(*aperture) : std::vector<std::uint8_t>{}});
            sample=std::prev(samples.end());
        }
        last_room=source.room_visibility.get();last_sample=&*sample;
        return membership(*sample);
    };
    WorldPose pose;
    const WorldModelUniform empty_program{};
    auto source_copies=std::span(geometry->sampled_source_copies);
    VisualWorldUploads uploads(device,encoder,game_time_ns);
    auto sampled=std::span(geometry->bounds);
    std::vector<Box> clipped;
    if (damage.area()) {
        clipped.reserve(sampled.size());
        for (const auto box:sampled) {
            Box bounds{};
            for_replay(box,[&](Box part) { bounds=scene_snapshot_batch::unite(bounds,part); });
            clipped.push_back(bounds);
        }
        sampled=clipped;
    }
    const auto &waves=geometry->fields;
    const Seed *initial=seed.get();
    // A physical source owns every output attachment. Defer the replay pool
    // until a Screen snapshot or World draw uses it. Display targets borrow R32.
    Gen *scratch=nullptr;
    At1VkTexture color_snapshot{},depth_snapshot{};
    if (!physical) {
        ++LV.replay_depth_revision;
        scratch=native_replay_scratch(width,height);
    }
    At1VkTexture frozen_source{}; // populated only by the ordered Copy below
    const auto feedback_planes=[&](bool color,bool depth) {
        auto &pool=replay_feedback(physical!=nullptr,width,height);
        if (color && !color_snapshot) color_snapshot=pool.image(pool.color,At1VkTextureFormat_RGBA8Unorm);
        if (depth && !depth_snapshot) depth_snapshot=pool.image(pool.depth,At1VkTextureFormat_R32Uint);
    };
    // Source banks share their ordered depth owner. Display recordings
    // publish a reusable prefix only after queue submission.
    const bool cache_prefix=!physical && !applied && !trace_visual && geometry->field_prefix &&
        (at1VkTextureGetUsage(output.depth())&At1VkTextureUsage_CopySrc) &&
        (at1VkTextureGetUsage(output.color())&At1VkTextureUsage_CopySrc);
    auto &prefixes=LV.replay_scratch.prefixes;
    const auto *cached_prefix=cache_prefix ? prefixes.find(*this) : nullptr;
    const bool use_prefix=cached_prefix && cached_prefix->planes;
    if(use_prefix) {
        first=geometry->field_prefix;
        initial=cached_prefix->planes.get();
    }
    auto &target=physical ? *physical : *scratch;
    if (!physical) {
        target.logical_w=logical_w;target.logical_h=logical_h;target.x_scale=projection;target.widescreen=projection<1.f;
    }
    auto &world_cache=physical ? physical_prefix : visual_model_prefix;
    const auto room_outside=[&](const SceneWorldDraw &source,const scene_source::WorldDraw &object,const scene_source::Camera &camera) {
        return room_member(source,object,camera)==RoomMember::outside;
    };
    const auto world_prefix=!preserve_source_depth && !cache_prefix && !applied && !trace && !trace_visual && waves.empty() &&
        (at1VkTextureGetUsage(output.color()) & At1VkTextureUsage_CopySrc) &&
        (at1VkTextureGetUsage(output.depth()) & At1VkTextureUsage_CopySrc) ?
        world_cache.select(*this,target,game_time_ns,room_outside,!physical,physical ? visual_model_prefix : physical_prefix) : PhysicalPrefixCache::Selection{};
    if (world_prefix.restore) {
        // Screen receipts are structural. World still samples its ordinary
        // visibility, camera and content below, skipping only the raster work.
        first=world_prefix.key->screen.size();
        initial=world_prefix.restore.get();
        // Restored pixels extend beyond the bounds of remaining writers.
        content_bounds.reset();
    }
    // A source feedback seed is also an immutable background. It occupies the
    // whole chart, and its foreground begins at the first action.
    // Once this background has been painted into a completed visual slot,
    // only its suffix can have disturbed it. Reconstruct those samples
    // before the current suffix executes, including framebuffer consumers.
    const Box field_patch=use_prefix && !seed ? geometry->prefix_patch : Box{};
    const bool source_background=!physical && !cache_prefix && !world_prefix.key && !applied && seed &&
        waves.empty() && geometry->bounded_writers && geometry->screen_writes.area()<pixels/2;
    std::shared_ptr<const Seed> room_background=use_prefix ? cached_prefix->planes :
        source_background ? seed : world_prefix.restore;
    std::optional<Box> previous_suffix,suffix;
    const auto suffix_begin=cache_prefix ? geometry->field_prefix : world_prefix.key ? world_prefix.key->end() : 0;
    // A clipped Field prefix can preserve R32 outside the repair only
    // while the matching replay depth revision is live.
    if (room_background && prior_room.background.lock()==room_background &&
        (!field_patch.area() || (prior_room.depth_revision==old_depth_revision &&
            initial->exact_float_view && initial->z24_range && !raw_depth_pending(initial->authority))))
        previous_suffix=prior_room.suffix;
    if (source_background) {
        // Screen bounds already include every raster draw. The World and
        // Canvas recorders add their sampled footprints as they execute.
        suffix=geometry->screen_writes;
    } else if (!physical && (cache_prefix || world_prefix.key)) {
        suffix=Box{};
        auto n=cache_prefix ? geometry->prefix_draws : world_prefix.key->screen.size();
        for (const auto &action:actions.subspan(suffix_begin)) {
            if (std::holds_alternative<Authored>(action)) { suffix.reset();break; }
            if (std::holds_alternative<Draw>(action)) {
                const auto &box=geometry->bounds[n++];
                if (box.area()) *suffix=scene_snapshot_batch::unite(*suffix,box);
            }
        }
    }
    unsigned binding_creates=0,field_groups=0,field_members=0,gather_passes=0,snapshot_groups=0,joined=0;
    unsigned authored_depth_deferred=0;
    const auto vb=geometry->vertices ? geometry->vertices.get() : LV.dummy_buf;
    const auto sb=geometry->setups ? geometry->setups.get() : LV.dummy_buf;
    const auto view=geometry->view ? geometry->view.get() : LV.dummy_buf;
    const auto metadata=geometry->metadata ? geometry->metadata.get() : LV.dummy_buf;

    // Initialize all three private planes from the exact ordered prefix or
    // the authored clear; never use a finished endpoint as the background.
    const auto actual=output.views();
    At1VkRenderPassColorAttachment colors[2]{AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view=actual.color;colors[1].view=target.depth_owner->integer;
    const std::array clear_rgb{clear[0],clear[1],clear[2]};
    std::size_t folded_draws=0;
    if (!first && !initial && !applied && waves.empty()) {
        if (geometry->opening_rgb)folded_draws=1;
        else if (clear_rgb==std::array<std::uint8_t,3>{})folded_draws=geometry->black_clear_prefix;
    }
    const auto rgb=folded_draws ? geometry->opening_rgb.value_or(clear_rgb) : clear_rgb;
    colors[0].clearValue={rgb[0]/255.,rgb[1]/255.,rgb[2]/255.,clear[3]/255.};
    for(auto &color:colors)color.storeOp=At1VkStoreOp_Store;
    auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view=actual.depth;z.depthStoreOp=At1VkStoreOp_Store;z.depthClearValue=0;
    const auto pass_descriptor=[&](bool clear_pass,bool snapshot_feedback=false,Box area={}) {
        colors[0].loadOp=clear_pass ? At1VkLoadOp_Clear : At1VkLoadOp_Load;
        colors[1].loadOp=z.depthLoadOp=clear_pass && !preserve_source_depth ? At1VkLoadOp_Clear : At1VkLoadOp_Load;
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachmentCount=2;desc.colorAttachments=colors;desc.depthStencilAttachment=&z;
        desc.snapshotFeedback=snapshot_feedback;
        desc.renderArea[0]=area.x;desc.renderArea[1]=area.y;
        desc.renderArea[2]=area.w;desc.renderArea[3]=area.h;
        return desc;
    };
    const auto pass=[&](bool clear_pass,bool snapshot_feedback=false,Box area={},bool local=false) {
        const auto desc=pass_descriptor(clear_pass,snapshot_feedback,area);
        return local ? at1VkEncoderBeginColorInputPass(encoder,&desc) : at1VkEncoderBeginRenderPass(encoder,&desc);
    };
    const auto end_pass=[](At1VkRenderPass &rp) {
        if (rp) { at1VkRenderPassEnd(rp); rp=nullptr; }
    };

    const auto copy_box=[&](At1VkTexture src,At1VkTexture dst,Box box,At1VkTextureAspect aspect) {
        auto a=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,b=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        a.texture=src;b.texture=dst;
        a.aspect=b.aspect=aspect;
        a.origin=b.origin={box.x,box.y,0};
        const At1VkExtent3D extent{box.w,box.h,1};
        at1VkEncoderCopyTextureToTexture(encoder,&a,&b,&extent);
    };
    RecordingBindings transient;
    auto &bindings=source_paint ? source_paint->bindings : paint ? paint->bindings : transient;
    bindings.use(geometry);
    const auto bind_for=[&](const Draw &draw,bool destination,bool exact_depth,At1VkTexture under=nullptr) -> At1VkDescriptorSet {
        const SceneBindingKey key{sb,LV.dummy_buf,view,
            draw.texture ? native_texture_decoder.image(draw.texture) : LV.dummy_tex,
            native_texture_decoder.sampler(draw.texture ? setup_for(draw).data() : nullptr),
            draw.self_source ? frozen_source : LV.dummy_tex,
            under ? under : destination ? color_snapshot : LV.dummy_tex,
            exact_depth ? depth_snapshot : LV.dummy_depth};
        if(!key.source || !key.destination)return nullptr;
        bool hit=false;
        return bindings.materials->get(key,[&]{++binding_creates;return create_scene_material_group(key);},hit);
    };
    At1VkDescriptorSet field_binding{};
    const auto bind_field=[&](const HeldFieldWave::Binding &range) {
        if(range.index>=bindings.field_ranges.size())bindings.field_ranges.resize(std::size_t(range.index)+1);
        auto &group=bindings.field_ranges[range.index];
        if(!group) {
            At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
            entries[0].buffer=metadata;entries[0].offset=range.offset;entries[0].size=range.size;
            entries[1].binding=1;entries[1].buffer=g_gpu.field_samples;entries[1].size=field_sample_bytes;
            auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            desc.layout=g_gpu.field_layout;desc.entryCount=std::size(entries);desc.entries=entries;
            ++binding_creates;
            group={memlog::new_group(device,&desc),memlog::del_group};
        }
        field_binding=group.get();
        return field_binding!=nullptr;
    };
    struct PassGuard {
        decltype(end_pass) &close;
        At1VkRenderPass pass{};
        ~PassGuard() { close(pass); }
    } render{end_pass};
    auto &rp=render.pass;
    NativePassCommands commands(nullptr);
    bool local_scope=false;
    const auto finish_pass=[&] { end_pass(rp); commands.reset();local_scope=false; };
    const bool color_readable=g_gpu.local_color_pl && (at1VkTextureGetUsage(actual.color)&At1VkTextureUsage_InputAttachment);
    std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&memlog::del_group)>
        local_binding(nullptr,&memlog::del_group);
    const auto bind_local=[&]{
        if (!local_binding) {
            auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
            entry.binding=6;entry.textureView=actual.color;
            auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            desc.layout=g_gpu.local_color_layout;desc.entryCount=1;desc.entries=&entry;
            local_binding.reset(memlog::new_group(device,&desc));
        }
        return local_binding.get();
    };
    SceneRenderPass world_pass;
    const auto start_vertices=[&](At1VkRenderPass p) {
        commands.reset(p);
        commands.vertices(0,vb);
    };
    auto &replay_depth=*target.depth_owner;
    auto sprite_spans=std::span(geometry->local_sprite_spans);
    if (!color_readable)sprite_spans={};
    const auto zero_sprite_end=!initial && !applied ? geometry->zero_depth_sprite_end : 0;
    const bool starts_local=!sprite_spans.empty() && !sprite_spans.front().first;
    const Box patch=field_patch;
    if (!applied) {
        if (!initial) {
            const auto start=folded_draws;
            const auto *opening=!damage.area() && start<actions.size() ?
                std::get_if<World>(&actions[start]) : nullptr;
            const auto *object=opening && opening->object && opening->visible(game_time_ns,authored_samples) ?
                &opening->resource_at(game_time_ns,authored_samples).source.object : nullptr;
            const bool qmap=object && g_gpu.covered_field_module &&
                (at1VkTextureGetUsage(replay_depth.integer)&At1VkTextureUsage_InputAttachment) &&
                object->space==scene_source::WorldSpace::billboard && !object->program &&
                object->source.version==scene_source::qmap_version &&
                (object->source.kind==scene_source::qmap_rectangle || object->source.kind==scene_source::qmap_quad);
            if (const auto input=qmap ? covered_depth_input(replay_depth.integer,replay_depth.local_input) : nullptr) {
                // The Vulkan recorder starts rendering lazily. A compatible
                // World consumes this clear in its own pass. Switching owners
                // or finishing an empty scene ends it and executes the clear.
                if (!world_pass.begin_covered_field(encoder,{actual.color,replay_depth.integer,actual.depth},
                        input,&colors[0].clearValue)) throw std::runtime_error("Cannot begin covered Field clear");
            } else if (damage_regions.parts().size()>1) {
                std::array<At1VkRect2D,scene_snapshot_batch::DisjointRects::capacity> rectangles;
                std::size_t count=0;
                for (auto part:damage_regions.parts())
                    rectangles[count++]={part.x,part.y,part.w,part.h};
                const auto desc=pass_descriptor(false,false,damage);
                if (!at1VkEncoderClearRenderRectangles(encoder,&desc,count,rectangles.data()))
                    throw std::runtime_error("Cannot clear retained Screen damage");
            } else {
                rp=pass(true,false,damage,starts_local);
                local_scope=starts_local;
                if (!rp) throw std::runtime_error("Cannot begin retained Screen pass");
                start_vertices(rp);
            }
            if (!preserve_source_depth) replay_depth.native_clear();
        }
        if (patch.area()) {
            // The clipped Field seed supplies every plane inside its rectangle.
            // Only the remainder of the disturbed background needs the authored clear.
            const Box dirty=previous_suffix.value_or(Box{0,0,width,height});
            std::array<At1VkRect2D,4> rectangles;
            std::size_t count=0;
            scene_snapshot_batch::outside(dirty,patch,[&](Box area) {
                rectangles[count++]={area.x,area.y,area.w,area.h};
            });
            if (count==1) {
                const auto &r=rectangles.front();
                auto clear_pass=pass(true,false,{r.x,r.y,r.width,r.height});
                if(!clear_pass)throw std::runtime_error("Cannot clear uncovered Field background");
                end_pass(clear_pass);
            } else if (count) {
                const auto desc=pass_descriptor(false,false,dirty);
                // Every pixel in this area is either cleared or supplied by
                // the following seed transfer. Preserve any unowned plane.
                colors[0].loadOp=At1VkLoadOp_Undefined;
                if (initial->exact) colors[1].loadOp=At1VkLoadOp_Undefined;
                if (initial->depth) z.depthLoadOp=At1VkLoadOp_Undefined;
                if(!at1VkEncoderClearRenderRectangles(encoder,&desc,count,rectangles.data()))
                    throw std::runtime_error("Cannot clear uncovered Field background");
            }
            if (dirty.area())replay_depth.native_clear();
        }
        if (preserve_source_depth && initial) {
            // This continuation starts with captured color. Its Screen and
            // Canvas suffix has no Z consumers. Keep the current shared Z,
            // which can already belong to a newer bank.
            copy_seed_plane(encoder,initial->color,output.color(),{width,height,1});
        } else if (initial) {
            const bool same_depth_revision=prior_room.depth_revision==old_depth_revision;
            if (!record_motion_seed(encoder,*initial,output,replay_depth,patch,previous_suffix,same_depth_revision)) throw std::runtime_error("Cannot restore retained motion seed");
        }
    }
    // The replay scratch is reused with a different exclusive float plane
    // on each recording. Its range and integer-equivalence certificates
    // come independently from that seed or the paired zero clear above.
    const bool seed_z16=replay_depth.exact_float_view && replay_depth.z16_range;
    const auto after_draw_depth=[&](const Look &look,const Draw &draw) {
        const auto *setup=setup_for(draw).data();
        if (look.zwrite || look.two_pass)
            replay_depth.native_write(look.sloped_depth || screen_writes_zero_depth(draw.run,setup),screen_depth_upper_bound(setup));
    };
    const bool field_storage=waves.empty() || (at1VkTextureGetUsage(actual.color)&At1VkTextureUsage_StorageBinding);
    std::size_t n=use_prefix ? geometry->prefix_draws : first, copied_until=first, batch_index=0;
    std::size_t wave_index=use_prefix ? geometry->prefix_waves : 0;
    if(!field_storage) wave_index=waves.size();
    const auto field_batch=[&](std::size_t w,std::size_t b,std::size_t i) -> const HeldFieldWave::Batch* {
        if (w==waves.size()) return nullptr;
        const auto &batch=waves[w].batches[b];
        return batch.action==i ? &batch : nullptr;
    };
    const auto advance_field=[&](std::size_t &w,std::size_t &b) {
        if (++b==waves[w].batches.size()) { ++w; b=0; }
    };
    // Exact Z copies remain valid across color-only and disjoint writers.
    // Keep a small window of real copy rectangles, never a speculative union.
    namespace snapshot=scene_snapshot_batch;
    std::array<Box,8> cached_depth{};
    unsigned next_depth=0;
    const auto covered_depth=[&](Box box) {
        return std::ranges::any_of(cached_depth,[&](Box old) {
            return old.area() && box.x>=old.x && box.y>=old.y &&
                box.x+box.w<=old.x+old.w && box.y+box.h<=old.y+old.h;
        });
    };
    const auto raw_depth_write=[&](const Run &run,Box bounds) {
        if (!run.look.zwrite && !run.look.two_pass) return;
        for (auto &old:cached_depth)
            if (snapshot::snapshot_conflict(old,snapshot::depth,bounds,snapshot::depth)) old={};
    };
    Box frontier_area{},suffix_area=damage;
    if (applied) {
        // A continued physical Screen prefix loads the prior image. All
        // draws in this suffix have conservative bounds and no other owner.
        for (const auto &box:sampled.subspan(first))
            if (box.area()) suffix_area=snapshot::unite(suffix_area,box);
    }
    std::size_t bounded_pass_end=0;
    // A single Screen triangle or six-vertex cell touches each sample at most once.
    // Its destination is the current pixel in primitive order. No frozen plane
    // is needed for the integer blend, channel mask or destination alpha test.
    const auto local_screen=[&](const Draw &draw,const Look &look) {
        const auto &run=draw.run;
        const auto &setup=setup_for(draw);
        return g_native_color_state && color_readable && draw.destination && !draw.self_source && run.shapes==1 &&
            (run.vertices==3 || run.vertices==6) && look.native_compose && !look.ztest &&
            !look.zwrite && !look.sloped_depth && !look.hardware_z && !split_draws(look) &&
            !look.reads_fork_alpha && !look.solid_screen &&
            !look.surface_rgb && !look.ct24_depth_sprite && !look.ct24_sprite &&
            (!(setup[0]&65536u) || (setup[3]!=PSMCT16 && setup[3]!=PSMCT16S));
    };
    const auto snapshot_frontier=[&](std::size_t i,const Draw &first) {
        // Merge adjacent reads when earlier draws cannot alter their plane
        // within the guarded sample rectangles. Keep every consumer ordered.
        // Feedback, imports, draw-mode changes and scratch reuse split this
        // frontier even when their eventual scene footprint looks disjoint.
        std::array<Box,128> boxes;
        std::array<std::uint8_t,128> planes,writes;
        unsigned count=0;
        auto d=n;
        bool paired_depth=replay_depth.exact_float_view;
        auto destination_bound=replay_depth.raw_upper_bound();
        for (auto j=i; j<actions.size() && count<boxes.size();) {
            const auto *draw=std::get_if<Draw>(&actions[j]);
            if (!draw) break;
            if (field_batch(wave_index,batch_index,j)) break;
            if (count && (first.self_source || draw->self_source || local_screen(*draw,draw->run.look))) break;
            const bool color=draw->destination;
            const bool depth=scene_copy_exact_depth(draw->run.look) &&
                !flat_attachment_compare(draw->run,paired_depth,destination_bound);
            const auto box=sampled[d];
            const unsigned reads=unsigned(color)|unsigned(depth)<<1;
            if (!reads || !box.area()) break;
            bool ordered=true;
            for (unsigned k=0;k<count;++k) {
                // Older writes cannot change a later snapshot hoisted into
                // this frontier. Color/depth dependencies stay independent.
                if (!snapshot::snapshot_conflict(boxes[k],writes[k],box,reads)) continue;
                const auto &previous=std::get<Draw>(actions[i+k]);
                if (!adjacent_screen_strips(*this,previous,*draw) &&
                    !(k+1==count && adjacent_screen_triangles(*this,previous,*draw))) {
                    ordered=false;break;
                }
            }
            if (!ordered) break;
            boxes[count]=box;
            writes[count]=snapshot::color |
                (draw->run.look.zwrite || draw->run.look.two_pass ? snapshot::depth : 0u);
            planes[count++]=unsigned(color)|unsigned(depth && !covered_depth(box))<<1;
            if (writes[count-1]&snapshot::depth) {
                paired_depth &= draw->run.look.sloped_depth || screen_writes_zero_depth(draw->run,setup_for(*draw).data());
                destination_bound=std::max(destination_bound,screen_depth_upper_bound(setup_for(*draw).data()));
            }
            ++d;++j;copied_until=j;
        }
        // Only narrow a pass when the next operation already closes it.
        // A subsequent color consumer always takes a real copy before drawing.
        // Ordinary followers retain the full pass and can still batch.
        const auto next=i+count;
        const auto *following=next<actions.size() ? std::get_if<Draw>(&actions[next]) : nullptr;
        const bool ends=next==actions.size() || (following && following->destination && sampled[d].area()) ||
            (!source_copies.empty() && source_copies.front()==next);
        frontier_area={};
        if (ends) for (auto box:std::span(boxes).first(count))
            frontier_area=snapshot::unite(frontier_area,box);
        if (count==1 && planes[0]==(snapshot::color|snapshot::depth)) {
            feedback_planes(true,true);
            finish_pass();
            for_replay(boxes[0],[&](Box region) {
                replay_depth.ensure_integer(encoder,width,height,actual.depth,region);
                copy_snapshot_box(encoder,region,output.color(),color_snapshot,
                                  target.depth_owner->integer,depth_snapshot);
                cached_depth[next_depth++ % cached_depth.size()]=region;
            });
            return true;
        }
        std::array<Box,128> regions;
        for (unsigned plane=0;plane<2;++plane) {
            unsigned used=0;
            for (unsigned slot=0;slot<count;++slot)
                if (planes[slot]&(1u<<plane)) regions[used++]=boxes[slot];
            if (!used) continue;
            feedback_planes(!plane,plane);
            finish_pass();
            scene_snapshot_batch::emit_copy_regions(std::span(regions).first(used),[&](Box bounds) {
                for_replay(bounds,[&](Box region) {
                    if (plane) replay_depth.ensure_integer(encoder,width,height,actual.depth,region);
                    copy_box(plane ? target.depth_owner->integer : output.color(),
                             plane ? depth_snapshot : color_snapshot,region,At1VkTextureAspect_All);
                    if (plane) cached_depth[next_depth++ % cached_depth.size()]=region;
                });
            });
        }
        snapshot_groups+=count>1;
        return count!=0;
    };
    std::unique_ptr<FieldPrefix> capture;
    const auto capture_world_prefix=[&]() {
        finish_pass();
        if (!world_pass.close()) throw std::runtime_error("Cannot close World pass for prefix capture");
        const auto captured=world_cache.capture(world_prefix.key,device,encoder,output,replay_depth,physical!=nullptr);
        if (!physical && paint && captured) {
            paint->model_capture=captured->submitted;
            room_background=captured->planes;
        }
    };
    first+=folded_draws;n+=folded_draws;
    for (std::size_t i=first;i<actions.size();++i) try {
        while (!sprite_spans.empty() && sprite_spans.front().end<=i) sprite_spans=sprite_spans.subspan(1);
        const auto *sprites=!sprite_spans.empty() && sprite_spans.front().first<=i ? &sprite_spans.front() : nullptr;
        if (rp && bounded_pass_end && i>=bounded_pass_end) { finish_pass();bounded_pass_end=0; }
        if (world_prefix.capture && i==world_prefix.key->end()) capture_world_prefix();
        if(cache_prefix && !use_prefix && i==geometry->field_prefix) {
            // No time-varying owner or source-copy operand precedes this
            // frontier. Copy the actual planes, including off-grid D32 and
            // authoritative high integer bits, before the first moving draw.
            finish_pass();
            capture=std::make_unique<FieldPrefix>();
            capture->recorder=&output;
            capture->prefix=geometry->prefix_identity;
            capture->initial=seed;
            capture->seed_revision=seed ? seed->revision : 0;
            capture->clear=clear;
            capture->textures.reserve(geometry->prefix_draws);
            for(const auto &a:actions.first(i))
                if(const auto *draw=std::get_if<Draw>(&a))capture->textures.push_back(draw->texture);
            // Only an authored clear certifies the pixels outside a patch.
            const Box patch=!seed ? geometry->prefix_patch : Box{};
            const auto frame_pixels=std::uint64_t(width)*height;
            if(cached_prefix || prefixes.can_capture_first(patch.area(),frame_pixels)) {
                capture->planes=std::make_shared<Seed>();
                auto &planes=*capture->planes;
                const Box area=patch.area() ? patch : Box{0,0,width,height};
                const At1VkExtent3D extent{area.w,area.h,1};
                const At1VkOrigin3D origin{area.x,area.y,0};
                if(cached_prefix)prefixes.reserve(area.area(),frame_pixels);
                if(planes.prepare(device,extent,{{},false})) {
                    if (!replay_depth.independent_writes.empty())
                        replay_depth.ensure_integer(encoder,width,height,actual.depth);
                    capture->description=geometry->describe_prefix();
                    capture->speculative=!cached_prefix;
                    capture->pixels=area.area();
                    copy_seed_attachments(encoder,extent,{{{output.color(),planes.color},
                        {replay_depth.integer,planes.exact},{actual.depth,planes.depth}}},origin);
                    planes.exact_float_view=replay_depth.exact_float_view;
                    planes.z16_range=replay_depth.z16_range;planes.z24_range=replay_depth.z24_range;
                    planes.authority=replay_depth.authority;
                    room_background=capture->planes;
                } else capture->planes.reset();
            }
        }
        const auto &action=actions[i];
        if (std::holds_alternative<Copy>(action) &&
            (source_copies.empty() || source_copies.front()!=i)) continue;
        if (!std::holds_alternative<World>(action) && !std::holds_alternative<Authored>(action) &&
            !world_pass.close()) throw std::runtime_error("Cannot close the current World pass");

        if (const auto *canvas=std::get_if<Canvas>(&action)) {
            const auto event=canvas->sample(game_time_ns,authored_samples);
            if (paint && can_reuse) paint->canvases.push_back(event);
            if(!event)continue;
            content.add(action.index());content.add(canvas->owner.producer);content.add(canvas->owner.object);content.add(canvas->owner.part);
            content.add(event.ink->content_key);content.add(event.bounds);
            if (suffix && event.bounds.area()) *suffix=scene_snapshot_batch::unite(*suffix,event.bounds);
            std::array<Box,scene_snapshot_batch::DisjointRects::capacity> regions;
            std::size_t count=0;
            for_replay(event.bounds,[&](Box region) { regions[count++]=region; });
            if (!count)continue;
            finish_pass();
            binding_creates+=count;
            if (!replay_held_canvas(encoder,output.color(),*event.ink,event.bounds,std::span(regions).first(count)))
                throw std::runtime_error("Cannot bind or dispatch retained Canvas ink");
            continue;
        }
        if (const auto c=std::get_if<Copy>(&action)) {
            finish_pass();
            source_copies=source_copies.subspan(1);
            auto &pool=replay_feedback(physical!=nullptr,width,height);
            frozen_source=pool.image(pool.frozen,At1VkTextureFormat_RGBA8Unorm,false);
            copy_box(output.color(),frozen_source,c->source,At1VkTextureAspect_All);
            continue;
        }
        if (const auto a=std::get_if<Authored>(&action)) {
            finish_pass();
            auto &renderer=visual_effect_renderer();
            using Recording=::at1::vulkan_scene::EffectRenderer::Recording;
            std::unique_ptr<Recording> prepared;
            const Recording *current=a->resident.get();
            if (!current) {
                prepared=renderer.prepare(*a->group,actual,{0,255,255},::at1::effect_trig::source);
                if (!prepared) throw std::runtime_error("Cannot prepare authored effect resources");
                current=prepared.get();
            }
            const auto &selected=*current;
            if(can_reuse && (!a->resident || !selected.scene_local_at(game_time_ns)))can_reuse=false;
            const bool writes=selected.writes_scene_depth();
            if (writes) cached_depth={};
            const SceneAuthoredDepth depth(replay_depth,actual.depth,width,height,writes);
            const auto exact_view=replay_depth.integer;
            const bool share=selected.shares_scene_pass() && (depth.exact_attachment() ||
                (depth.write==SceneAuthoredDepth::Write::none && world_pass.has_pass(encoder,actual.color,exact_view,actual.depth)));
            if (!share && !world_pass.close()) throw std::runtime_error("Cannot close the current World pass");
            depth.before(encoder);
            const auto shared=share ? world_pass.open_effects(encoder,actual.color,exact_view,actual.depth,writes) : nullptr;
            if (share && !shared) throw std::runtime_error("Cannot open shared effect pass");
            const auto exact=share ? exact_view : depth.exact_attachment();
            const char *invariant{};
            if (!renderer.record_at(encoder,selected,game_time_ns,actual,exact,shared,&invariant))
                throw std::runtime_error(invariant);
            if(const auto key=selected.content_key()) {content.add(action.index());content.add(key);}
            depth.after(encoder);
            authored_depth_deferred+=depth.write==SceneAuthoredDepth::Write::deferred;
            continue;
        }
        if (const auto world=std::get_if<World>(&action)) {
            if(!world->visible(game_time_ns,authored_samples)) {
                if(paint && can_reuse)paint->worlds.entries.emplace_back();
                continue;
            }
            const auto &node=world->resource_at(game_time_ns,authored_samples);
            const auto index=world_prefix.key ? i-world_prefix.key->screen.size() : 0;
            const auto *saved=world_prefix.key && i<world_prefix.key->end() && index<world_prefix.samples.size()
                ? &world_prefix.samples[index] : nullptr;
            if (saved) pose.view=&saved->camera;
            const auto &sample=saved ? saved->draw() : sample_world(pose,*world,node,game_time_ns,bool(physical));
            std::optional<WorldModelUniform> computed_program;
            const bool source_program=sample.object.program && !sample.object.program->uv && &sample==&node.source;
            if(sample.object.program && !source_program)computed_program=world_model_uniform(sample.object,game_time_ns,&pose.model_camera);
            const auto &program=source_program ? node.program_state : computed_program ? *computed_program : empty_program;
            const auto &object=sample.object;
            if(program.reads_uv_buffer())can_reuse=false;
            if(paint && can_reuse) {
                paint->worlds.append(node,object,*pose.view,program,source_program);
            }
            if(content_known) {
                content.add(action.index());
                content.add(world_visual_key(node,object,*pose.view,object.program ? &program : nullptr));
            }
            camera.observe(*pose.view,projection);
            if (world_prefix.restore && i<world_prefix.key->end()) {
                scene_trace::world(*pose.view,object,game_time_ns,i,0,scene_trace::WorldRoute::prefix);
                continue;
            }
            // Do not open/close passes or prepare GPU draws for a room member
            // proven outside the actual sampled aperture. The camera receipt
            // and content observation above still include the authored world.
            const auto membership=room_member(node.source,object,*pose.view);
            scene_trace::world(*pose.view,object,game_time_ns,i,unsigned(membership),
                physical ? scene_trace::WorldRoute::physical : scene_trace::WorldRoute::output);
            if(membership==RoomMember::outside)continue;
            finish_pass(); cached_depth={};
            const auto *setup=node.material->setup.data();
            const bool attachment_compare=replay_depth.world_attachment_compare(setup[23]);
            const auto field_samples_in_use=batch_index ? waves[wave_index].pixels : 0;
            if (!record_world_instance(encoder,world_pass,*bindings.materials,node,sample,*pose.view,target,
                    output.color(),actual.depth,attachment_compare,program,uploads,&content_bounds,
                    membership==RoomMember::visible,suffix && i>=suffix_begin ? &*suffix : nullptr,physical!=nullptr,
                    field_samples_in_use)) throw std::runtime_error("Cannot record World instance");
            continue;
        }
        // When one opaque sprite supplies every destination sample of the next
        // layer, both colors can be read directly from their immutable images.
        // Limit fusion to complete matching patches without any intervening capture.
        At1VkTexture under{};
        if (geometry->raster_only && waves.empty() && !cache_prefix && !world_prefix.key &&
            i+1<actions.size() && n+1<sampled.size() && sampled[n].area()) {
            const auto *over=std::get_if<Draw>(&actions[i+1]);
            const auto &a=sampled[n],&b=sampled[n+1];
            if (over && over->blends_previous_sprite && a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h) {
                under=native_texture_decoder.image(std::get<Draw>(action).texture);
                ++i;++n;
            }
        }
        const auto &draw=std::get<Draw>(actions[i]);
        const auto &run=draw.run;
        auto look=run.look;
        look.ct24_pair=bool(under);
        const bool omit_depth=i<zero_sprite_end && look.ct24_depth_sprite;
        if (omit_depth) {
            look.zwrite=look.ct24_depth_sprite=false;
            look.ct24_sprite=true;
        }
        look.hardware_z=flat_attachment_compare(run,replay_depth.exact_float_view,replay_depth.raw_upper_bound());
        if (look.hardware_z && run.snapshot_afail==2) {
            look.fused_afail=true;
            look.two_pass=false;
        }
        const bool exact_depth=scene_copy_exact_depth(look) && !look.hardware_z;
        const bool local=!under && (sprites || local_screen(draw,look) || (color_readable && draw.destination && !draw.self_source && run.vertices==6 &&
            (look.ct24_sprite || look.ct24_depth_sprite) && !exact_depth && !setup_for(draw)[51]));
        const bool snapshots=(draw.destination && !local && !under) || exact_depth;
        const auto draw_bounds=sampled[n];
        if (!draw_bounds.area()) {
            // Outside the patch the three planes retain the previous result.
            // Include these writers in the range/equivalence proof used by
            // subsequent Z tests, just as in a full recording.
            if (damage.area()) after_draw_depth(look,draw);
            ++n;
            continue;
        }
        if (const auto *batch=field_batch(wave_index,batch_index,i)) {
            finish_pass();
            const auto &wave=waves[wave_index];
            // Hoisted gathers cross intervening scene writers. Only an immediate
            // gather may test its fragments against this batch's incoming D32.
            const bool raster_depth=replay_depth.field_reads_raster(encoder,width,height,actual.depth,batch->bounds,!g_gpu.field_ordered && wave.batches.size()==1);
            const auto raster_input=raster_depth ? actual.depth : LV.dummy_tex;
            auto &inputs=bindings.field_inputs;
            if(!inputs || bindings.color!=actual.color || bindings.depth!=replay_depth.integer || bindings.field_raster!=raster_input) {
                inputs={create_field_inputs(actual.color,replay_depth.integer,raster_input),memlog::del_group};
                bindings.color=actual.color;
                bindings.depth=replay_depth.integer;
                bindings.field_raster=raster_input;
                ++binding_creates;
            }
            if(!inputs) throw std::runtime_error("Cannot bind Field scene inputs");
            const auto draw_at=[&](std::size_t action) {
                const auto &item=std::get<Draw>(actions[action]);
                const auto material=bind_for(item,false,false);
                if(!material)throw std::runtime_error("Cannot bind retained field source");
                return OrderedFieldDraw{item.run.scissor,item.run.vertices,item.run.first_vertex,material};
            };
            const auto rd=pass_descriptor(false,true,batch->bounds);
            if (g_gpu.field_ordered) {
                record_field_ordered(encoder,rd,inputs.get(),actual.color,replay_depth.integer,vb,batch->count,
                    [&](unsigned index) {return draw_at(batch->action+index);});
            } else {
                if (!batch_index) {
                    if (!bind_field(wave.binding))throw std::runtime_error("Cannot bind Field gather metadata");
                    at1VkEncoderClearBuffer(encoder,g_gpu.field_samples,0,wave.pixels*sizeof(std::uint32_t));
                    std::size_t next_batch=0;
                    record_field_gather(encoder,width,height,field_binding,0,inputs.get(),raster_depth,vb,wave.shapes.size(),
                        [&](unsigned index) {
                            while(index>=wave.batches[next_batch].first+wave.batches[next_batch].count)++next_batch;
                            const auto &b=wave.batches[next_batch];
                            return draw_at(b.action+index-b.first);
                        });
                    ++gather_passes;
                }
                if (!bind_field(batch->binding))throw std::runtime_error("Cannot bind Field resolve metadata");
                record_field_resolve(encoder,rd,field_binding,0,inputs.get(),raster_depth,
                                     actual.color,replay_depth.integer,batch->bounds);
            }
            cached_depth={};
            ++field_groups;field_members+=batch->count;
            i+=batch->count-1;n+=batch->count;
            advance_field(wave_index,batch_index);
            continue;
        }
        // A raw writer may preserve cells and use a raster depth that is
        // intentionally off the integer grid. Export before that writer,
        // not afterward when conversion would lose its authoritative bits.
        if (replay_depth.integer_pending() &&
            (run.look.zwrite || run.look.two_pass)) {
            finish_pass();
            replay_depth.ensure_integer(encoder,width,height,actual.depth);
        }
        if (snapshots && i>=copied_until) {
            if (!snapshot_frontier(i,draw)) throw std::logic_error("No snapshot covers the current Screen reader");
        }
        if (rp && local_scope!=local) finish_pass();
        const auto bind=bind_for(draw,draw.destination && !local,exact_depth,under);
        if (!bind) throw std::runtime_error("Cannot create Screen material descriptor");
        if (!rp) {
            const auto area=snapshots && frontier_area.area() ? frontier_area :
                suffix_area.area() ? suffix_area : sprites ? sprites->area : Box{};
            rp=pass(false,snapshots,area,local);
            local_scope=local;
            if (!rp) throw std::runtime_error("Cannot begin retained Screen pass");
            bounded_pass_end=snapshots && frontier_area.area() ? copied_until : sprites ? sprites->end : 0;
            start_vertices(rp);
        }
        commands.binding(0,bind);
        if (local) {
            const auto group=bind_local();
            if (!group) throw std::runtime_error("Cannot create local Screen input attachment descriptor");
            commands.binding(1,group);
        }
        if (!damage.area() && !snapshots) commands.scissor(run.scissor);
        if (look.blend && (look.src==kConst || look.src==kInvConst || look.dst==kConst || look.dst==kInvConst)) {
            commands.blend(look.constant);
        }
        bool valid=true;
        const auto paint=[&](At1VkRenderPipeline pipeline,const Look &,bool,bool,std::uint32_t first,std::uint32_t count) {
            if (pipeline) {
                commands.pipeline(pipeline);
                if (damage.area() || snapshots) for_replay(draw_bounds,[&](Box part) {
                    commands.scissor(part.x,part.y,part.w,part.h);
                    commands.draw(count,first);
                });
                else commands.draw(count,first);
            } else valid=false;
        };
        const auto at=run.first_vertex;
        ++n;
        after_draw_depth(look,draw);
        if (split_draws(look)) {
            record_split_shapes(run,look,at,paint);
        } else {
            auto count=run.vertices;
            if (!under && !damage.area() && !snapshots && !draw.self_source && !look.hardware_z && (!local || look.ct24_sprite)) for (;i+1<actions.size();++i,++n,++joined) {
                const auto *next=std::get_if<Draw>(&actions[i+1]);
                if (!next || (omit_depth && i+1>=zero_sprite_end) || !sampled[n].area() || next->destination!=draw.destination ||
                    (sprites ? i+1>=sprites->end : local && (next->run.vertices!=6 || setup_for(*next)[51])) || next->self_source || next->texture!=draw.texture ||
                    !(next->run.look==(omit_depth ? run.look : look)) || next->run.first_vertex!=at+count ||
                    std::memcmp(run.scissor,next->run.scissor,sizeof run.scissor)) break;
                after_draw_depth(look,*next);
                raw_depth_write(next->run,sampled[n]);
                count+=next->run.vertices;
            }
            // Screen vertices already carry the interpolated source color. An
            // untextured CT24 source-over draw therefore has the same shader
            // inputs and signed arithmetic as the CT24 HUD program. Choose
            // the program here, after the shape and snapshot decisions.
            Look shader=look;
            if (local && !look.ct24_sprite && !look.ct24_depth_sprite && !look.direct_color &&
                !look.zwrite && !look.ztest && !look.hardware_z && !look.sloped_depth && look.native_compose &&
                look.mask==7 && (!look.blend || (look.src==kOne && look.dst==kZero && look.op==0))) {
                const auto &w=setup_for(draw);
                // IIP chooses vertex colors upstream. FST, TEX1 filtering and
                // TEXA have no effect with the texture unit disabled.
                constexpr unsigned irrelevant=1u|16u|32u|8192u|16384u|32768u;
                shader.ct24_sprite=w[3]==PSMCT24 && !w[4] && !w[40] && !w[51] &&
                    (w[0]&~irrelevant)==(8u|512u|2048u) && (w[7]&0xf0ffffffu)==0x44100u;
            }
            paint(pipeline_for(shader,false,false,WorldPath::none,local),shader,false,false,at,count);
        }
        if (!valid) throw std::runtime_error("Cannot create sampled Screen pipeline");
        raw_depth_write(run,draw_bounds);
        if (i+1==bounded_pass_end) finish_pass();
    } catch (const std::exception &error) {
        constexpr std::array names{"Screen", "copy", "effect", "Canvas", "World"};
        static_assert(names.size()==std::variant_size_v<Action>);
        throw std::runtime_error(std::string(names[actions[i].index()])+" action "+std::to_string(i)+": "+error.what());
    }
    if (world_prefix.capture && actions.size()==world_prefix.key->end()) capture_world_prefix();
    finish_pass();
    if (!world_pass.finish()) throw std::runtime_error("Cannot finish World pass or publish indirect inputs");
    if (!uploads.finish()) throw std::runtime_error("Cannot seal World pose upload");
    if (draw_frame) draw_frame->sealed=true;
    const auto content_key=content_known ? content.key() : 0;
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::raster,
            {scene_trace::ns(game_time_ns),output.generation(),content_key,bool(world_prefix.restore),
             use_prefix,damage_regions.area(),bool(physical),can_reuse});
    if (physical) {
        if (source_paint) {
            source_paint->content=content_key;
            source_paint->raster_current=can_reuse && geometry->raster_only;
        }
    } else {
        if (suffix && suffix->area()<pixels/2 && room_background) {
            paint->room.background=room_background;
            paint->room.depth_revision=LV.replay_depth_revision;
            paint->room.suffix=*suffix;
        }
        paint->damage=damage;
        if (previous_suffix && suffix) {
            const auto changed=suffix->area() ? scene_snapshot_batch::unite(*previous_suffix,*suffix) : *previous_suffix;
            if (changed.area()<pixels/2) paint->damage=changed;
        }
        paint->depth_revision=LV.replay_depth_revision;
        paint->screen_depth_revision=!seed && geometry->pixel_local_screen ? LV.replay_depth_revision : 0;
        if(content_bounds) {
            const auto &box=*content_bounds;
            paint->bounds=std::array{box.x,box.y,box.w,box.h};
        }
        prefixes.pending=std::move(capture);
        if(use_prefix && cached_prefix->speculative)prefixes.restored_by=&output;
    }
    if (paint) {
        paint->sample={content_key,camera.result()};paint->time=game_time_ns;
        paint->reusable=can_reuse;
        // FIFO paints enter queue order before their sealed color can be published.
        paint->submitted=physical!=nullptr;
        if (can_reuse) paint->seed=seed;
        else { paint->canvases.clear();paint->worlds.clear(); }
        if (!paint_owner.lifetime)paint_owner.lifetime=std::make_shared<const unsigned char>(0);
        paint->lifetime=paint_owner.lifetime;
    }
    if (trace) {
        const auto ms=std::chrono::duration<double,std::milli>(tail_trace::Clock::now()-begin).count();
        std::fprintf(stderr,"[visual-render] source=%llu game_ns=%llu actions=%zu bindings=%u field_groups=%u field_shapes=%u gathers=%u disjoint_groups=%u joined=%u world_passes=%u world_runs=%u record_ms=%.3f world_native_direct_draws=%u world_effect_draws=%u world_color_copies=%u world_depth_copies=%u world_copy_bytes=%llu seed_z16=%u\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(game_time_ns),actions.size(),
            binding_creates,field_groups,field_members,gather_passes,snapshot_groups,joined,world_pass.pass_count,world_pass.draw_count,ms,
            world_pass.native_draws,world_pass.effect_draws,world_pass.color_copies,world_pass.depth_copies,
            static_cast<unsigned long long>(world_pass.copied_bytes),unsigned(seed_z16));
        std::fprintf(stderr,"[visual-uploads] source=%llu game_ns=%llu pose_slices=%u pose_payload=%llu pose_copy=%llu prepared_worlds=%u\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(game_time_ns),
            uploads.poses.slices(),static_cast<unsigned long long>(uploads.poses.payload_bytes()),
            static_cast<unsigned long long>(uploads.poses.copy_bytes()),uploads.prepared_worlds);
        if (authored_depth_deferred || world_pass.mixed_passes)
            std::fprintf(stderr,"[visual-authored-depth] source=%llu game_ns=%llu deferred=%u shared_passes=%u\n",
                static_cast<unsigned long long>(picture),static_cast<unsigned long long>(game_time_ns),
                authored_depth_deferred,world_pass.mixed_passes);
        std::fprintf(stderr,"[world-indirect] route=visual frame=%llu candidates=%u buckets=%u dispatches=%u count=%u\n",
            static_cast<unsigned long long>(picture),world_pass.indirect_candidates,world_pass.indirect_buckets,
            world_pass.indirect_dispatches,unsigned(g_gpu.world_indirect_count));
        world_pass.binding_audit.trace("visual",picture);
    }
    canvas_replay_params.flush();
    field_params.flush();
    flush_world_parameters();
    return true;
} catch (const std::exception &error) {
    char detail[768];
    std::snprintf(detail,sizeof detail,
        "Visual scene recording failed: %s (source=%llu epoch=%llu layout=%llu target=%llu "
        "scene=%ux%u x%g output=%ux%u x%g sample_ns=%lld actions=%zu physical=%u)",
        error.what(),static_cast<unsigned long long>(picture),static_cast<unsigned long long>(continuity),
        static_cast<unsigned long long>(output.layout().generation),static_cast<unsigned long long>(output.generation()),
        width,height,double(projection),output.layout().width,output.layout().height,double(output.views().x_scale),
        static_cast<long long>(game_time_ns),actions.size(),unsigned(physical!=nullptr));
    throw std::runtime_error(detail);
}

bool has_clear_only(const Gen &surface) {
    const auto &scene=surface.pending_visual;
    return surface.depth_owner && surface.visual_dirty && scene && !scene->seed && scene->actions.empty();
}

// The submitted slot owns color and D32. When the source also needs depth,
// its R32 must still belong to that same replay recording.
bool OwnedScene::restore_source(At1VkEncoder encoder,Gen &surface,
        const ::at1::vulkan_scene::VisualTarget &output) const {
    const auto *previous=this;
    auto submitted=paint_owner.submitted_output.lock();
    if (!submitted && fixed_publication) {
        previous=fixed_publication.get();
        submitted=previous->paint_owner.submitted_output.lock();
    }
    const bool uses_depth=uses_shared_source_depth();
    if (!submitted || tail_trace::includes(picture) ||
        output.layout()!=submitted->layout() || output.views().x_scale!=submitted->views().x_scale ||
        submitted->color()==output.color() ||
        !(at1VkTextureGetUsage(submitted->color())&At1VkTextureUsage_CopySrc) ||
        (uses_depth && (!LV.replay_scratch.planes || submitted->depth()==output.depth() ||
            !(at1VkTextureGetUsage(submitted->depth())&At1VkTextureUsage_CopySrc)))) return false;
    const auto *paint=previous->paint_for(*submitted);
    if (!paint || (uses_depth && paint->depth_revision!=LV.replay_depth_revision)) return false;
    const auto sample=match_paint(*previous,*submitted,source_time_ns,true);
    if (!sample) return false;

    if (uses_depth) {
        const auto &depth=*LV.replay_scratch.planes->depth_owner;
        copy_seed_attachments(encoder,{width,height,1},{{{submitted->color(),output.color()},
            {depth.integer,surface.depth_owner->integer},{submitted->depth(),output.depth()}}});
        surface.depth_owner->adopt_copied_depth(depth);
    } else copy_seed_plane(encoder,submitted->color(),output.color(),{width,height,1});
    // The slot can now be overwritten. Keep just the evidence that describes
    // the copied pixels, independent of its bindings and damage history.
    auto copy=std::make_unique<TargetPaint>();
    copy->sample=*sample;copy->time=paint->time;copy->seed=paint->seed;
    copy->canvases=paint->canvases;copy->worlds=paint->worlds;
    if (!paint_owner.lifetime) paint_owner.lifetime=std::make_shared<const unsigned char>(0);
    copy->lifetime=paint_owner.lifetime;copy->submitted=copy->reusable=true;
    output.recording=std::move(copy);
    surface.source_paint.content=sample->content;
    surface.source_paint.raster_current=geometry->raster_only;
    return true;
}

static void paint_source_bank(At1VkEncoder encoder,Gen &surface,bool observed) {
    const auto scene=surface.pending_visual;
    if (!scene)throw std::runtime_error("Missing visual surface owner");
    surface.checkpoint_color={};
    LV.encoded_work=true;
    scene->prepare_source();
    const auto output=::at1::vulkan_scene::VisualTarget::retain(
        {scene->layout_generation,std::uint32_t(surface.w),std::uint32_t(surface.h)},
        surface.id,surface.color,surface.depth,0xffffffu,surface.x_scale);
    // A stream consisting entirely of static Screen draws has one bounds
    // entry per action. A World, source snapshot or timed event must replay
    // from its authored seed, as must a gather wave spanning the boundary.
    const bool raster=scene->geometry->bounds.size()==scene->actions.size() && scene->geometry->fields.empty();
    const auto prior=std::exchange(LV.applied_raster,{});
    std::optional<std::size_t> applied;
    if (raster && prior.matches(encoder,surface)) {
        if (prior.scene==scene.get()) applied=prior.draws;
        else if (!prior.scene && !scene->seed && scene->clear==std::array<std::uint8_t,4>{}) applied=0;
    }
    const bool owns_depth=scene->uses_shared_source_depth();
    if (!scene->restore_source(encoder,surface,*output) &&
        !scene->record(scene->source_time_ns,encoder,*output,&surface,applied,nullptr,&surface.source_paint))
        throw std::runtime_error("Native visual surface materialization failed");
    surface.source_paint.scene=scene;
    if (scene->reusable_recording(*output)) surface.source_paint.recording=output;
    // A source reader can also follow the display seal in the same command
    // buffer. Its color lease keeps these exact pixels through presentation.
    if (auto &sealed=LV.sealed_motion; sealed && sealed->scene==scene &&
        sealed->target->color()==surface.color && sealed->target->generation()==surface.id) {
        sealed->source_pixels_current=surface.source_paint.raster_current;
        sealed->source_content=surface.source_paint.content;
        sealed->source_recording=surface.source_paint.recording;
    }
    surface.backdrop_pixels={};
    if (owns_depth) surface.depth_owner->backdrop_depth_clear=has_clear_only(surface);
    if (observed && raster) LV.applied_raster={encoder,surface,scene.get(),scene->actions.size()};
    surface.discard_deferred();
}

// A Z-dependent color reader finishes preceding owners through its bank.
// Independent color recipes leave both shared depth planes untouched.
void materialize_visual_surface(At1VkEncoder encoder,Gen &surface,bool observed) {
    if (!surface.visual_dirty) return;
    if (!surface.pending_visual) throw std::runtime_error("Missing visual surface owner");
    if (!surface.pending_visual->uses_shared_source_depth()) {
        paint_source_bank(encoder,surface,observed);
        return;
    }
    auto &banks=surface.depth_owner->pending_banks;
    for (;;) {
        if (banks.empty()) throw std::logic_error("Deferred source has no ordered depth owner");
        auto *next=banks.front();
        paint_source_bank(encoder,*next,observed && next==&surface);
        if (next==&surface) return;
    }
}

void materialize_shared_depth(At1VkEncoder encoder,SceneDepth &depth) {
    if (!depth.pending_banks.empty())
        materialize_visual_surface(encoder,*depth.pending_banks.back());
}

} // namespace live



static std::shared_ptr<DecodedTexture> guest_band_texture(At1VkEncoder encoder,
        const ::at1::display_resources::RasterBand &band,const std::uint32_t *setup) {
    const auto &raster=*band.raster;
    const auto [width,height]=source_texture_extent(setup);
    if(height!=::at1::backdrop::band_height || width<::at1::backdrop::width || width>2048)
        throw std::runtime_error("Invalid logical capture band extent");
    const auto texa=(setup[20]&255u)|((setup[0]&32768u) ? 256u : 0u);
    auto &entry=raster.bands.at(band.top/height);
    if(entry.width==width && entry.padding==band.padding && entry.texa==texa && entry.image &&
       (entry.receipt==live::LV.capture_receipt || entry.receipt->load(std::memory_order_acquire)))return entry.image;
    auto texture=std::make_shared<DecodedTexture>();
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.label=sv("logical RGB24 capture band");
    desc.format=At1VkTextureFormat_RGBA8Unorm;desc.size={width,height,1};
    desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TextureBinding;
    texture->texture=at1VkDeviceCreateTexture(live::LV.ctx.device,&desc);
    if(!texture->texture)throw std::runtime_error("Cannot allocate logical capture band");
    texture->bytes=std::uint64_t(width)*height*4;
    live::surface_resampler.band(live::LV.ctx.device,encoder,texture->texture,
        {raster.logical_w,raster.logical_h,nullptr,raster.color,raster.rgb_binding},
        {raster.width,raster.height,raster.scale,raster.x_scale},width,band.top,band.padding,texa);
    entry={width,band.padding,texa,live::LV.pending_capture(),texture};
    return texture;
}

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

// A CT24 clear replaces RGB and Z while preserving the actual alpha byte
// from its color bank. If that whole byte plane has one known value, the
// complete result is an authored clear and needs no physical snapshot.
// Follow the ordered tape before batching, including reads and COW forks.
static void resolve_uniform_clears(std::span<live::LOp> ops,std::uint32_t upto,
                                   std::span<const ScenePartyParam> params) {
    using namespace live;
    for(auto &op:ops) {
        if(op.after>upto)break;
        if(!op.g)continue;
        auto &alpha=op.g->uniform_alpha;
        auto &ink=op.g->masked_canvas_ink;
        switch(op.kind) {
        case LOp::SceneFork:
        case LOp::SurfaceResize: // nearest projection clamps to an existing source pixel
            if(!op.src)break;
            alpha=op.src->uniform_alpha;
            ink=op.src->masked_canvas_ink;
            break;
        case LOp::SurfaceRestore: {
            if(!op.surface_layout.color)break;
            const auto &color=op.surface->color;
            ink=false;alpha.reset();
            if (!color.empty()) {
                const auto first=color.front()>>24;
                if (std::ranges::all_of(color,[first](auto pixel) {return (pixel>>24)==first;}))
                    alpha=std::uint8_t(first);
            }
            break;
        }
        case LOp::World: {
            // Both the native CT24 pass masks and its exact fallback must
            // preserve stored alpha. The separate alpha-only pass writes it.
            const auto &material=*op.world->material;
            if (material.setup[3]!=1 || (material.look.mask&8u) || material.look.alpha_two)
                alpha.reset();
            break;
        }
        case LOp::Draw: {
            if(op.motion_clear) { alpha=(*op.motion_clear)[3];ink=false;break; }
            if(op.clear || op.clear_color) { alpha=std::uint8_t(op.clear_rgba>>24);ink=false; }
            if(op.motion_seed && op.full_rgb_overwrite && op.motion_epoch==LV.motion_epoch &&
               op.picture_layout && op.run_count==1 && alpha) {
                const auto &run=LV.runs[op.run_first];
                const auto &v=LV.vertices[run.first_vertex];
                const auto *setup=LV.setups.data()+std::size_t(v.si&0x3fffffffu)*kHwSetup;
                if(!setup[48]) {
                    op.motion_clear={{std::uint8_t(v.r),std::uint8_t(v.g),std::uint8_t(v.b),*alpha}};
                    op.overwrite_canvas_bank=ink;
                    break;
                }
            }
            if (alpha) {
                const auto runs=std::span(LV.runs).subspan(op.run_first,op.run_count);
                if(std::ranges::any_of(runs,[](const Run &r) { return (r.look.mask&8u) || r.look.alpha_two; }))
                    alpha.reset();
            }
            break;
        }
        case LOp::SceneCanvas: {
            // Direct and retained ink share the same source-over shader and
            // preserve the destination alpha byte when its uniform is set.
            const auto row=op.param/sizeof(ScenePartyParam);
            if (row>=params.size() || !params[row][11]) alpha.reset();
            else ink=alpha.has_value();
            break;
        }
        case LOp::SurfaceRgb24: // Both RGB24 import programs mask attachment alpha.
        case LOp::Copy:
        case LOp::SourceCopy:
        case LOp::VisualResolve:
        case LOp::LayoutCut:
        case LOp::SceneSeal:
        case LOp::WorldUv:
        case LOp::Absorbed:
            break;
        default:
            alpha.reset();
        }
    }
}

bool scene_plan_until(std::uint32_t upto,std::span<const ScenePartyParam> params,
                      std::chrono::steady_clock::time_point deadline) {
    using namespace live;
    using Clock=std::chrono::steady_clock;
    const bool bounded=deadline!=Clock::time_point::max();
    // Lookahead during recording uses the ordered alpha/clear facts. Run
    // this pass once per operation, including when the source spans turns.
    while(LV.planned_clears<LV.ops.size() && LV.ops[LV.planned_clears].after<=upto) {
        const auto start=LV.planned_clears;
        const auto limit=std::min(LV.ops.size(),start+64);
        do {
            const auto &op=LV.ops[LV.planned_clears++];
            // Seals, layout cuts and authored UV endpoints only publish or release host-owned values.
            // An absorbed draw can still name a source requiring an ordered resolve.
            if (op.src || (op.kind!=LOp::SceneSeal && op.kind!=LOp::LayoutCut &&
                           op.kind!=LOp::WorldUv && op.kind!=LOp::Absorbed))
                LV.device_work_end=LV.planned_clears;
        } while(LV.planned_clears<limit && LV.ops[LV.planned_clears].after<=upto);
        resolve_uniform_clears(std::span(LV.ops).subspan(start,LV.planned_clears-start),upto,params);
        if(bounded && Clock::now()>=deadline)return false;
    }
    return true;
}

bool scene_encode(At1VkEncoder enc,std::uint32_t upto,const SceneCanvasData &scene_data,
                  std::chrono::steady_clock::time_point deadline) {
    using namespace live;
    using Clock=std::chrono::steady_clock;
    const bool bounded=deadline!=Clock::time_point::max();
    LV.encoded_work=false;
    SceneRenderPass world_pass;
    bool world_ok=true;
    const auto close_world=[&] { world_ok=world_pass.close() && world_ok; };
    const auto check_world=[&] {
        if (!world_ok) throw std::runtime_error("Resident world snapshot frontier failed");
    };
    if (scene_before(upto)) scene_portrait_close(false); // direct encode cannot admit an unprepared edit
    if (scene_before(upto)) scene_commit_party(false);
    if (!scene_plan_until(upto,scene_data.rows,deadline))return false;
    // Immutable native-density/decoded operands live through all writers
    // of the source primitive batch, including command-buffer boundaries.
    auto &frozen_sources=LV.frozen_sources;
    if (enc) draw_trace::watch(enc);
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
    SceneBindings bindings;
    // The proven writer is the next color operation within this encode.
    // Hold its group until then, even if an intervening operation aborts.
    std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&memlog::del_group)>
        fork_alpha_group(nullptr,&memlog::del_group);
    auto &source_bindings=source_scene_bindings();
    source_bindings.begin_source(LV.render_gen);
    const auto prepare_raster=[&] {
        ensure_source_raster_upload();source_bindings.begin_source(LV.render_gen);
    };
    FieldBatch field;
    const auto image_source=[&](const std::uint32_t *setup) -> const native_image::Texture & {
        const auto address=reinterpret_cast<std::uintptr_t>(setup);
        const auto begin=reinterpret_cast<std::uintptr_t>(LV.setups.data());
        if(address>=begin && address<begin+LV.setups.size()*4) {
            const auto index=(address-begin)/(kHwSetup*4);
            if(index<LV.material_sources.size())
                if(const auto *image=std::get_if<native_image::TextureLease>(&LV.material_sources[index]))
                    return **image;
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
    const auto first=LV.cursor;
    std::size_t required_end{};
    while (LV.cursor < LV.ops.size() && LV.ops[LV.cursor].after <= upto) {
        const auto *next=&LV.ops[LV.cursor];
        // A copy and its prepared consumer share transient depth/field
        // operands. A COW replacement may still own the preceding alpha.
        // Submit these groups intact before an independent output can draw.
        if(bounded && LV.cursor!=first && LV.cursor>=required_end && LV.cursor>=snapshot_group_end &&
           (!compare_group || compare_group<next) && (!field.first || field.first<next) &&
           !fork_alpha_group && Clock::now()>=deadline)break;
        if (!enc && !scene_has_logical_prefix(upto)) break;
        const LOp &op = LV.ops[LV.cursor++];
        if (op.after!=LV.frozen_frontier) {
            // Frozen decodes belong to the original primitive batch even
            // when neighboring scene markers share a command encoder.
            frozen_sources.clear();
            LV.frozen_frontier=op.after;
        }
        if (op.kind!=LOp::World && op.kind!=LOp::Authored && op.kind!=LOp::WorldUv && op.kind!=LOp::LayoutCut && op.kind!=LOp::Absorbed &&
            op.kind!=LOp::VisualResolve) {
            close_world(); check_world();
        }
        if (op.g) switch (op.kind) {
        case LOp::SceneFork:
            // Color COW transfers the recipe only if its physical depth
            // owner is unchanged. Equal revision numbers alone prove nothing.
            if (op.g->depth_owner!=op.src->depth_owner) break;
            op.g->motion=std::move(op.src->motion);
            op.g->pending_visual=op.src->pending_visual;
            op.g->published_scene=op.src->published_scene;
            if ((op.g->visual_dirty=std::exchange(op.src->visual_dirty,false))) {
                // Ordered source reads of the old generation precede its fork.
                // Subsequent reads name this new color at the same Z frontier.
                auto &banks=op.g->depth_owner->pending_banks;
                std::replace(banks.begin(),banks.end(),op.src,op.g);
            }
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
        if (op.g && op.g->motion && op.g->depth_owner &&
            op.g->motion->depth_revision!=op.g->depth_owner->motion_revision &&
            (op.kind==LOp::World || op.kind==LOp::Authored || op.kind==LOp::Draw || op.kind==LOp::SceneCanvas)) {
            op.g->motion_refusal="shared-depth-intervening-write";
            op.g->motion.reset();
        }
        if (op.snapshot_consumer_distance) {
            required_end=std::max(required_end,LV.cursor+op.snapshot_consumer_distance);
            const auto &consumer=LV.ops[LV.cursor-1+op.snapshot_consumer_distance];
            if (retains_raster_draw(consumer)) {
                // The retained draw takes its destination snapshot against
                // the target it actually paints. Materializing the growing
                // prefix here would replay it once per feedback primitive.
                if (op.kind==LOp::SourceCopy) retain_source_copy(*op.g->motion->native,op);
                continue;
            }
        }
        if (op.g && (op.kind==LOp::World ||
            op.kind==LOp::Authored || op.kind==LOp::SurfaceResize ||
            op.kind==LOp::SurfaceRestore)) {
            op.g->backdrop_pixels={};
            if(op.g->depth_owner && (op.kind!=LOp::SurfaceResize || op.resize_depth) &&
               (op.kind!=LOp::SurfaceRestore || op.surface_layout.depth))
                op.g->depth_owner->backdrop_depth_clear=false;
        }
        if (LV.applied_raster.surface && op.kind!=LOp::VisualResolve && op.kind!=LOp::Absorbed) {
            const bool logical_clear=op.kind==LOp::Draw && op.motion_clear && !LV.applied_raster.scene;
            if (op.g!=LV.applied_raster.surface || (!logical_clear && !retains_raster_draw(op)))
                LV.applied_raster={};
        }
        const auto resolve=[&](Gen *surface) {
            if(surface && surface->visual_dirty) {
                close_world();check_world();materialize_visual_surface(enc,*surface,op.kind==LOp::VisualResolve);
            }
        };
        const auto resolve_depth=[&](Gen *surface) {
            if (surface && surface->depth_owner && !surface->depth_owner->pending_banks.empty()) {
                close_world();check_world();materialize_shared_depth(enc,*surface->depth_owner);
            }
        };
        if(op.src && op.src!=op.g && op.kind!=LOp::SceneFork && op.kind!=LOp::SurfaceResize)resolve(op.src);
        if(op.g && (op.kind==LOp::Copy || op.kind==LOp::SourceCopy || op.kind==LOp::VisualResolve))resolve(op.g);
        bool authored_depth=op.surface_layout.depth;
        switch (op.kind) {
        case LOp::LayoutCut:
            op.g->motion.reset();
            op.g->published_scene.reset();
            op.g->motion_clean_color={};
            break;
        case LOp::VisualResolve:
            if (op.read_shared_depth) resolve_depth(op.g);
            break;
        case LOp::Absorbed: break;
        case LOp::WorldUv:
            resolve_world_uv_value(op.world_uv);
            break;
        case LOp::Authored: {
            const auto &work=LV.authored[op.param];
            if (work.resident && work.motion) {
                auto &surface=*op.g;
                surface.requires_visual_scene=true;
                if (!surface.motion) {
                    close_world();check_world();
                    motion_begin_native(surface,op);
                    if (!motion_snapshot_seed(enc,surface)) throw std::runtime_error("Cannot retain authored surface dependency");
                }
                record_motion_authored(op,work);
                if (!surface.motion || !surface.motion->native) throw std::runtime_error("Authored visual owner unavailable");
                auto &scene=*surface.motion->native;
                scene.source_time_ns=std::max(scene.source_time_ns,work.motion->time_ns);
                surface.defer_visual(surface.motion->native);
                break;
            }
            resolve(op.g);
            resolve_depth(op.g);
            const auto record=work.record;
            using Recording=::at1::vulkan_scene::EffectRenderer::Recording;
            static_assert(kSceneAuthoredLimit<=::at1::vulkan_scene::EffectRenderer::max_recordings);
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
                if(next.motion_marked && !op.motion_marked)break;
                const auto &next_work=LV.authored[next.param];
                if (next_work.record!=record) break;
                authored_depth|=next.surface_layout.depth;
                collect(next_work,count++);
                ++LV.cursor;
            }
            auto &owner=*op.g->depth_owner;
            const SceneAuthoredDepth depth(owner,op.g->depth,unsigned(op.g->w),unsigned(op.g->h),authored_depth);
            const bool share=shares_scene_pass && (depth.exact_attachment() ||
                (depth.write==SceneAuthoredDepth::Write::none &&
                 world_pass.has_pass(enc,op.g->color,owner.integer,op.g->depth)));
            if (!share) close_world();
            if (op.motion_marked) motion_prefix_before_draw(enc,op,true,close_world);
            check_world();
            LV.encoded_work=true;
            depth.before(enc);
            const auto shared=share ? world_pass.open_effects(enc,op.g->color,owner.integer,op.g->depth,authored_depth) : nullptr;
            if (share && !shared) throw std::runtime_error("Cannot open shared native scene pass");
            const auto exact=share ? owner.integer : depth.exact_attachment();
            if (record) record(enc,std::span(callbacks).first(count));
            else if (!visual_effect_renderer().record_batch(enc,std::span(recordings).first(count),exact,shared))
                throw std::runtime_error("Resident authored draw failed");
            depth.after(enc);
            if (trace_copies && depth.write==SceneAuthoredDepth::Write::deferred) {
                ++depth_calls[0];
                depth_pixels[0]+=std::uint64_t(depth.width)*depth.height;
            }
            for (auto i=LV.cursor-count;i<LV.cursor;++i) {
                const auto &active=LV.ops[i];
                record_motion_authored(active,LV.authored[active.param]);
            }
            break;
        }
        case LOp::SourceCopy:
        case LOp::Copy: {  // source and destination reads own independent ordered snapshots
            if (!op.rect[2] || !op.rect[3]) break;
            if (op.copy_exact_depth) resolve_depth(op.g);
            LV.encoded_work=true;

            if (op.kind==LOp::SourceCopy && op.g->motion && op.g->motion->native) {
                retain_source_copy(*op.g->motion->native,op);
            }
            namespace batch = scene_snapshot_batch;
            const auto rect=[](const LOp &copy) {
                return batch::Rect{copy.rect[0],copy.rect[1],copy.rect[2],copy.rect[3]};
            };
            const auto emit_copy=[&](batch::Rect r, unsigned plane,bool with_depth=false) {
                const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::snapshot);
                const auto &depth=op.g->depth_owner;
                if (with_depth || plane==2) {
                    // A later member of a grouped color copy can also request Z.
                    resolve_depth(op.g);
                    depth->ensure_integer(enc,unsigned(op.g->w),unsigned(op.g->h),op.g->depth,r);
                }
                const auto from=plane==2 ? depth->integer : op.g->color;
                At1VkTexture to;
                if (plane==1) {
                    const char *failure=nullptr;
                    const auto *shadow=scene_shadow(*op.g,true,&failure);
                    if (!shadow) throw std::runtime_error(failure);
                    to=shadow->texture;
                } else if (plane==2) {
                    to=depth->snapshot_destination();
                } else {
                    // Retained Screen draws capture against their eventual
                    // output. Only a physical source read needs this image.
                    make_source_snapshot(*op.g);
                    to=op.g->source_snapshot;
                    if (!to) throw std::runtime_error("Native source snapshot allocation failed");
                }
                copy_snapshot_box(enc,r,from,to,with_depth ? depth->integer : nullptr,with_depth ? depth->snapshot_destination() : nullptr);
                if (trace_copies) {
                    ++copy_count[plane]; copy_bytes[plane]+=r.area()*4;
                    if (with_depth) { ++copy_count[2]; copy_bytes[2]+=r.area()*4; }
                }
            };
            // Only adjacent (Copy, Draw) pairs at the same native command
            // frontier. Destination taps use frag coord. A later snapshot
            // may precede earlier draws if they cannot change its sampled
            // pixels on that plane. Draw order stays the same.
            const auto begin=LV.cursor-1;
            unsigned count=1;
            field.reset();
            const auto &g=*op.g;
            const auto shape=[&](std::size_t at,bool composed_only=true,const Gen *source=nullptr) -> const Run* {
                const auto &copy=LV.ops[at], &draw=LV.ops[at+1];
                if (draw.src!=source) return nullptr;
                // Within a run of read-only Z tests only the destination color changes.
                // A different physical bank can supply the same source for every draw.
                if (source && (source->visual_dirty || !source->color || source->color==g.color ||
                    source->color_resource==g.color_resource || draw.src_frozen ||
                    draw.initialize_replaced_color || draw.reads_fork_alpha)) return nullptr;
                if (copy.kind!=LOp::Copy || (composed_only && !source && !copy.snapshot_shape) || copy.g!=op.g || copy.after!=op.after ||
                    draw.kind!=LOp::Draw || draw.g!=op.g || draw.after!=op.after || draw.run_count!=1 ||
                    !draw.destination_snapshot || draw.clear || draw.clear_color || draw.clear_depth ||
                    draw.motion_seed || draw.motion_reset_color || draw.motion_reset_z || draw.sampled_color ||
                    !same_planes(draw.surface_layout,op.surface_layout)) return nullptr;
                if (at!=begin && draw.motion_marked && !LV.ops[begin+1].motion_marked &&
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
                const auto *run=shape(at,true,LV.ops[begin+1].src);
                const auto &copy=LV.ops[at];
                return run && !run->look.zwrite && !split_draws(run->look) &&
                    copy.copy_exact_depth && !copy.copy_color;
            };
            if (op.kind==LOp::Copy && LV.ops.size()-begin>=4 &&
                op.surface_layout.valid() && reads_live_depth(begin)) {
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
                if (count<field_batch_max-1 && op.surface_layout.valid()) {
                    FieldMetadata meta{};
                    batch::Rect bounds{};
                    unsigned members=0,admitted=0;
                    std::uint64_t pixels=0,admitted_pixels=0;
                    batch::Rect admitted_bounds{};
                    for (auto at=begin; members<field_batch_max && at+1<LV.ops.size();at+=2) {
                        const auto *run=shape(at,false);
                        if (!run || LV.ops[at+1].initialize_replaced_color) break;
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
                    if (admitted) {
                        meta[0]=admitted;
                        meta[4]=admitted_bounds.x; meta[5]=admitted_bounds.y;
                        meta[6]=admitted_bounds.w; meta[7]=admitted_bounds.h;
                        if (!g_gpu.field_ordered) {
                            field.metadata=source_field_metadata_groups().bind(meta);
                            if (!field.metadata)throw std::runtime_error("Cannot bind native field metadata");
                        }
                        field.first=&LV.ops[begin+1];
                        field.bounds=admitted_bounds; field.sample_count=admitted_pixels;
                        count=admitted;
                    }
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
                scene_snapshot_batch::Rect region{};
                for (unsigned i=0;i<count;++i) {
                    const auto &run=LV.runs[LV.ops[begin+2*i+1].run_first];
                    region=scene_snapshot_batch::unite(region,rect(LV.ops[begin+2*i]));
                    if (previous && previous->look==run.look) {
                        live_depth_pipelines[i]=live_depth_pipelines[i-1];
                        z_compare[i]=ZCompare::live_integer;
                    } else {
                        prepare_live_depth(i,run);
                    }
                    previous=&run;
                }
                auto &owner=*g.depth_owner;
                owner.ensure_integer(enc,unsigned(g.w),unsigned(g.h),g.depth,
                    owner.authority==DepthAuthority::raster ? region : scene_snapshot_batch::Rect{});
                compare_group=&LV.ops[begin+1];
            } else if (!field.first && op.kind==LOp::Copy && op.copy_exact_depth && op.g->depth_owner->exact_float_view) {
                auto destination_bound=op.g->depth_owner->raw_upper_bound();
                for (unsigned i=0;i<count && begin+2*i+1<LV.ops.size();++i) {
                    const auto &copy=LV.ops[begin+2*i], &draw=LV.ops[begin+2*i+1];
                    if (draw.kind!=LOp::Draw || draw.g!=op.g || draw.after!=op.after ||
                        !draw.destination_snapshot || draw.clear || draw.clear_color || draw.clear_depth ||
                        draw.run_count!=1) break;
                    const auto &run=LV.runs[draw.run_first];
                    if (copy.copy_exact_depth && flat_attachment_compare(run,true,destination_bound)) {
                        // The canonical D32 value orders every integer up to
                        // 0xffffff exactly. Narrow targets fit their mask;
                        // wide targets need a candidate below the ceiling.
                        auto candidate=comparison_look(run.look,ZCompare::attachment);
                        if (run.snapshot_afail==2) {
                            candidate.fused_afail=true;
                            candidate.two_pass=false;
                            pipeline_for(candidate,false,false);
                            z_compare[i]=ZCompare::attachment_fused;
                        } else {
                            pipeline_for(candidate,false,false);
                            if (candidate.two_pass) pipeline_for(candidate,true,false);
                            z_compare[i]=ZCompare::attachment;
                        }
                        compare_group=&LV.ops[begin+1];
                    }
                    // A preceding grouped member may revoke the proof. Do
                    // not elide later copies in that group in that case.
                    if (run.look.zwrite && !run.look.sloped_depth) break;
                    if (run.look.zwrite || run.look.two_pass)
                        destination_bound=std::max(destination_bound,screen_depth_upper_bound(texture_setup(run).second));
                }
            }
            if (count==1 && !field.first && op.kind==LOp::Copy && op.copy_exact_depth &&
                z_compare[0]==ZCompare::snapshot && begin+1<LV.ops.size()) {
                const auto &draw=LV.ops[begin+1];
                if (draw.kind==LOp::Draw && draw.g==op.g && draw.after==op.after && draw.run_count==1 &&
                    draw.destination_snapshot && !draw.clear && !draw.clear_color && !draw.clear_depth) {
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
                        owner.ensure_integer(enc,unsigned(draw.g->w),unsigned(draw.g->h),draw.g->depth,
                            read_only && owner.authority==DepthAuthority::raster ? rect(op) : scene_snapshot_batch::Rect{});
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
            // A frozen Screen chart samples its own earlier color plane.
            // Hoist reads only while no preceding draw could have written
            // the requested texels. The draws retain their original order.
            if(op.kind==LOp::SourceCopy && !op.g->motion && LV.ops.size()-begin>=4) {
                std::array<batch::Rect,max_group_ops> reads,writes;
                unsigned members=0;
                for(auto at=begin;members<max_group_ops && at+1<LV.ops.size();at+=2) {
                    const auto &copy=LV.ops[at], &draw=LV.ops[at+1];
                    if(copy.kind!=LOp::SourceCopy || copy.snapshot_consumer_distance!=1 ||
                       copy.g!=op.g || copy.after!=op.after || draw.kind!=LOp::Draw || draw.after!=op.after ||
                       draw.g!=op.g || draw.src!=op.g || !draw.src_frozen || draw.run_count!=1 ||
                       draw.clear || draw.clear_color || draw.clear_depth || draw.motion_marked ||
                       draw.motion_clear || draw.motion_seed || draw.motion_reset_color || draw.motion_reset_z ||
                       draw.destination_snapshot || draw.initialize_replaced_color || !rect(draw).area() ||
                       !same_planes(draw.surface_layout,op.surface_layout))break;
                    const auto read=rect(copy);
                    if(std::ranges::any_of(std::span(writes).first(members),[&](batch::Rect write) {
                        return batch::snapshot_conflict(write,batch::color,read,batch::color);
                    }))break;
                    reads[members]=read;
                    writes[members++]=rect(draw);
                }
                // An additional consumer without its own source event can
                // require a decoded continuation of the last frozen image.
                for(auto at=begin+2*members;members>1 && at<LV.ops.size() && LV.ops[at].after==op.after;++at) {
                    const auto &next=LV.ops[at];
                    if(next.kind==LOp::SourceCopy && next.g==op.g)break;
                    if(next.kind==LOp::Draw && next.src==op.g && next.src_frozen)members=0;
                }
                if(members>1) {
                    snapshot_group_end=begin+2*members;
                    batch::emit_copy_regions(std::span(reads).first(members),[&](batch::Rect read){emit_copy(read,0);});
                    if(trace_copies){++snapshot_groups;snapshot_shapes+=members;}
                    // Every admitted chart samples the frozen surface directly.
                    frozen_sources.erase(op.g->id);
                    break;
                }
            }
            if (field.first) {
                snapshot_group_end=begin+2*count;
                if (!g_gpu.field_ordered)
                    at1VkEncoderClearBuffer(enc,g_gpu.field_samples,0,field.sample_count*sizeof(std::uint32_t));
                if (trace_copies) {
                    ++field_groups; field_shapes+=count;
                    field_elided_bytes+=field.sample_count*8;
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
                if (color) emit_copy(rect(op),op.kind==LOp::SourceCopy ? 0u : 1u,exact);
                else if (exact) emit_copy(rect(op),2u);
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
                        frozen.emplace(si,native_texture_decoder.acquire(image_source(setup)));
                    }
                }
            }
            break;
        }
        case LOp::SceneCanvas: {

            auto &surface=*op.g;
            // A native label can precede every world draw. Its visibility
            // event still belongs to the persistent display composition.
            // Color-only offscreen producers keep their direct resource write.
            if(op.canvas_owner && surface.depth_owner && surface.depth) {
                surface.requires_visual_scene=true;
                if(!surface.motion) {
                    motion_begin_native(surface,op);
                    if(!motion_snapshot_seed(enc,surface,SeedRole::color_continuation))
                        throw std::runtime_error("cannot retain native canvas surface dependency");
                }
            }
            bool reuse=false;
            const auto capture=retain_scene_canvas(op,scene_data,reuse);
            if (capture) {
                surface.defer_visual(surface.motion->native);
                if (reuse)break;
            } else {
                // Only direct ink writes this physical color bank. Capturing
                // or appending retained ink leaves the backdrop and shared Z
                // intact until an actual reader materializes the composition.
                resolve(&surface);
                surface.backdrop_pixels={};
            }

            At1VkComputeDispatch dispatch{};
            dispatch.pipeline=capture ? g_gpu.canvas_capture : g_gpu.scene_canvas;
            dispatch.sets[0]={scene_data.descriptors,1,&op.param};
            dispatch.sets[1]={op.canvas_group,0,nullptr};
            if(capture) dispatch.sets[2]={capture->capture,0,nullptr};
            dispatch.workgroups[0]=(op.rect[2]+7)/8;
            dispatch.workgroups[1]=(op.rect[3]+7)/8;
            dispatch.workgroups[2]=1;
            LV.encoded_work=true;
            const At1VkComputeUse uses[]{
                {.buffer=scene_data.params}, {.buffer=scene_data.data}, {.buffer=scene_data.cache},
                {.buffer=op.canvas_atlas}, {.image=capture ? nullptr : surface.color,.writable=true},
                {.image=capture ? capture->texture : nullptr,.writable=true}};
            at1VkEncoderDispatch(enc,&dispatch,1,uses,std::size(uses));
            break;
        }
        case LOp::SurfaceResize: {
            const auto replaced=resize_replacement(std::span(LV.ops).subspan(LV.cursor),upto,op);
            if (replaced.writer && ((replaced.color && op.src) || (replaced.depth && op.resize_depth)))
                required_end=std::max(required_end,std::size_t(replaced.writer-LV.ops.data())+1);
            const bool retained=op.src && op.src->color==op.g->color;
            auto *color=replaced.color || retained ? nullptr : op.src;
            auto *source=replaced.depth ? nullptr : op.resize_depth;
            // Keep a deferred producer if either remaining transfer needs it
            // or an independent immutable color/shared-depth reader owns it.
            const auto consume=[&](Gen *old,bool required) {
                if(old && (required || !old->sealed_color.expired() || old->depth_owner.use_count()>1))
                    resolve(old);
            };
            consume(op.src,color || (retained && !replaced.color) || (source && source==op.src));
            if(op.resize_depth!=op.src)consume(op.resize_depth,source!=nullptr);
            resolve_depth(source);
            if(!color && !source)break;
            LV.encoded_work=true;
            const auto chart=[](const Gen &g) {
                return SurfaceResampler::Chart{std::uint32_t(g.w),std::uint32_t(g.h),g.x_scale};
            };
            if (source && !source->depth_owner->independent_writes.empty())
                source->depth_owner->ensure_integer(enc,source->w,source->h,source->depth);
            surface_resampler.draw(LV.ctx.device,enc,
                {color ? color->color : nullptr,source ? source->depth_owner->integer : nullptr,source ? source->depth : nullptr},
                chart(color ? *color : *source),
                {color ? op.g->color : nullptr,source ? op.g->depth_owner->integer : nullptr,source ? op.g->depth : nullptr},
                chart(*op.g),source ? chart(*source) : chart(*color));
            if(source) {
                auto &z=*op.g->depth_owner;
                const auto &from=*source->depth_owner;
                z.adopt_copied_depth(from);
                z.reset_dirty_integer(); // The resampled extent has different coordinates.
            }
            break;
        }
        case LOp::SurfaceRgb24: {
            auto &g=*op.g;
            auto &prior=g.backdrop_pixels;
            const auto &words=op.rgb24;
            const auto clear=has_clear_only(g) ? std::optional{g.pending_visual->clear} : std::nullopt;
            const bool depth_ready=clear && g.depth_owner->backdrop_depth_clear &&
                g.depth_owner->pending_banks.size()==unsigned(g.pending_visual->uses_shared_source_depth());
            // The import replaces the ordered color owner, not just its pixels.
            // Earlier queued commands can have created a new tape after the
            // admission-time reset in scene_surface_rgb24(). A later Canvas
            // must seed from the imported image, never append to that stale tape.
            const auto replace_owner=[&] {
                g.motion.reset();
                g.pending_visual.reset();
                g.published_scene.reset();
                g.discard_deferred();
                g.requires_visual_scene=false;
                g.motion_clean_color={};
                g.motion_refusal="native-rgb24-write";
            };
            if (words && depth_ready && prior.words.lock()==words && prior.x_scale==g.x_scale &&
                prior.surround==op.rgb24_surround && prior.clear==*clear) {
                replace_owner();
                break;
            }
            // A raw RGB image can discard fragments outside its chart and both
            // import programs mask alpha. The attachment clear supplies those
            // lanes directly when the shared depth already contains its clear.
            if (depth_ready) g.discard_deferred();
            else resolve(&g);
            prior={};
            if(words && clear)prior={words,g.x_scale,op.rgb24_surround,*clear};
            const auto color_clear=depth_ready ? clear : std::nullopt;
            LV.encoded_work=true;
            const SurfaceResampler::Chart target{std::uint32_t(op.g->w),std::uint32_t(op.g->h),op.g->x_scale};
            if(const auto &raster=op.rgb24_raster) {
                if(raster->color==op.g->color)throw std::logic_error("Captured color aliases the menu target");
                if(op.rgb24_grid==::at1::display_resources::RasterGrid::guest) {
                    const ::at1::backdrop::CaptureChart chart{raster->width,raster->height,raster->scale,raster->x_scale};
                    surface_resampler.rgb24(LV.ctx.device,enc,op.g->color,target,
                        {raster->logical_w,raster->logical_h,nullptr,raster->color,raster->rgb_binding},
                        op.rgb24_surround,color_clear,chart);
                } else {
                    surface_resampler.copy_rgb(LV.ctx.device,enc,raster->color,
                        raster->x_scale,raster->rgb_binding,op.g->color,target,color_clear);
                }
            } else {
                const auto width=op.surface_layout.logical_w,height=op.surface_layout.logical_h;
                const auto source=native_texture_decoder.acquire_rgb_surface(width,height,::at1::hd::BlockPayload(words));
                surface_resampler.rgb24(LV.ctx.device,enc,op.g->color,target,
                    {width,height,source->rgb_words,source->texture,source->rgb_binding},op.rgb24_surround,color_clear);
            }
            replace_owner();
            break;
        }
        case LOp::SurfaceRestore:
            restore_saved_planes(enc,*op.g,op.surface_layout.color,op.surface_layout.depth);
            break;
        case LOp::SceneFork: {

            // A deferred image is an owned composition, so its color COW
            // transfers that owner without painting or copying source pixels.
            if(op.g->visual_dirty && op.g->pending_visual)break;
            auto [initialize,barrier,inherit_alpha]=fork_replacement(std::span(LV.ops).subspan(LV.cursor),upto,*op.g);
            if(!initialize || inherit_alpha)resolve(op.src);
            if (inherit_alpha) {
                prepare_raster();
                const auto look=fork_alpha_look();
                if (op.src->color!=op.g->color && pipeline_for(look,false,false)) {
                    const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::material_bind);
                    fork_alpha_group.reset(create_fork_alpha_group(op.g->raster_view_offset,op.src->color));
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
                required_end=std::max(required_end,std::size_t(initialize-LV.ops.data())+1);
                initialize->initialize_replaced_color=true;
                break;
            }
            op.g->backdrop_pixels={};
            auto from = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
            auto to = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.src->color;
            to.texture = op.g->color;
            const At1VkExtent3D size = {static_cast<std::uint32_t>(op.g->w),static_cast<std::uint32_t>(op.g->h),1};
            LV.encoded_work=true;
            at1VkEncoderCopyTextureToTexture(enc,&from,&to,&size);
            op.g->discard_deferred();
            if (trace_copies) {
                ++copy_count[5];
                copy_bytes[5] += pixels*4;
            }
            break;
        }
        case LOp::SceneSeal: {

            publish_visual_scene(op);
            break;
        }
        case LOp::World: {
            auto &g=*op.g;
            g.requires_visual_scene=true;
            auto &node=*op.world;
            auto &material=*node.material;
            if(!material.native_image && !material.replacement && source_needs_decode(material.setup.data(),false)) {
                throw std::runtime_error("World material has no owned image");
            }
            {
                motion_prefix_before_draw(enc,op,true,close_world);
                check_world();
            }
            if (!g.motion) {
                close_world();check_world();
                motion_begin_native(g,op);
                if (!motion_snapshot_seed(enc,g)) throw std::runtime_error("Cannot retain native surface resource");
            }
            if (!g.motion || !g.motion->native) {
                throw std::runtime_error("World visual owner unavailable");
            }
            if (!motion_write(op,op.surface_layout.depth) || !g.motion || !g.motion->native)
                throw std::runtime_error("World owner lost its ordered resource dependency");
            motion_mark_written(op);
            auto &frame=*g.motion->native;
            frame.authored_depth_actions=true;
            frame.actions.emplace_back(std::shared_ptr<const WorldInstance>(op.world));frame.actions_changed();
            for (const auto &state:{node.source.object.visual,node.source.object.placement_visual}) {
                if(!state)continue;
                frame.source_time_ns=std::max(frame.source_time_ns,state->time.time_ns);
                visual_state::remember_camera(frame.camera_sources,*state);
            }
            frame.source_time_ns=std::max(frame.source_time_ns,node.source.object.source.camera.time.time_ns);
            g.defer_visual(g.motion->native);
            break;
        }
        case LOp::Draw: {
            Gen &g = *op.g;
            if (op.motion_clear) {
                g.discard_deferred();g.pending_visual.reset();
                if(!motion_write(op,op.surface_layout.depth))throw std::runtime_error("Stale visual clear");
                motion_mark_written(op);
                motion_begin_native(g,op);
                if (op.overwrite_canvas_bank) {
                    resolve_depth(&g);
                    // The CT24 writer covers the physical bank and both depth planes.
                    // A discrete scanout can retain that bank after the tape is replaced.
                    const auto &rgba=*op.motion_clear;
                    std::array<At1VkRenderPassColorAttachment,2> colors{
                        AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
                    auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                    const WorldAttachments target{g.color,g.depth_owner->integer,g.depth};
                    auto desc=target.pass(colors,z);
                    desc.label=sv("masked source clear");
                    colors[0].clearValue={rgba[0]/255.,rgba[1]/255.,rgba[2]/255.,rgba[3]/255.};
                    colors[0].loadOp=colors[1].loadOp=z.depthLoadOp=At1VkLoadOp_Clear;
                    z.depthClearValue=0;
                    const auto pass=at1VkEncoderBeginRenderPass(enc,&desc);
                    if (!pass) throw std::runtime_error("Cannot store uniform masked source clear");
                    at1VkRenderPassEnd(pass);
                    g.depth_owner->native_clear();
                    g.motion->native->source_depth_initialized=true;
                    g.backdrop_pixels={};
                    g.depth_owner->backdrop_depth_clear=true;
                    LV.encoded_work=true;
                    LV.applied_raster={enc,g,g.motion->native.get(),0};
                }
                g.defer_visual(g.motion->native);
                const ResourcePrefixStamp prefix{op.motion_epoch,op.picture_layout};
                g.motion_clean_color=prefix;g.depth_owner->motion_clean_z=prefix;g.motion_alpha_from_mover=false;
                break;
            } else if (retains_raster_draw(op)) {
                auto &scene=*g.motion->native;
                if (op.src && !scene.has_source_copy) throw std::runtime_error("Missing scene feedback dependency");
                if (!motion_write(op,op.surface_layout.depth)) throw std::runtime_error("Stale visual surface write");
                motion_mark_written(op);
                for (unsigned index=0;index<op.run_count;++index) {
                    const auto &run=LV.runs[op.run_first+index];
                    const auto [si,setup]=texture_setup(run);
                    // This op publishes a recipe. Only a physical or visual
                    // recorder that samples it needs the Vulkan image.
                    std::shared_ptr<DecodedTexture> texture;
                    if (run.look.scene_rgba8) {
                        const auto &image=std::get<std::shared_ptr<const ::at1::hd::Image>>(LV.material_sources[si]);
                        texture=native_texture_decoder.prepare_replacement(image,replacement_requires_exact_alpha(setup));
                    } else if (source_needs_decode(setup,false)) texture=native_texture_decoder.prepare(image_source(setup));
                    const auto vertices=std::span(LV.vertices).subspan(run.first_vertex,run.vertices);
                    const bool destination=(run.look.native_compose && !setup[51]) || run.look.gs_source_over;
                    scene.hold_draw({run,0,std::move(texture),op.src!=nullptr,destination},setup,vertices);
                }
                g.defer_visual(g.motion->native);
                break;
            } else resolve(&g);
            g.backdrop_pixels={};
            // A physical resource writer replaces the previous publication.
            // Only a newly owned composition may be selected after this write.
            g.published_scene.reset();g.pending_visual.reset();g.discard_deferred();
            LV.encoded_work=true;
            prepare_raster();
            // Plan a bounded group of adjacent draws before beginning the
            // render pass. Copies, restores, clears and resource boundaries
            // stop the group. A following reader observes each earlier write
            // to its explicit color or depth resource.
            std::array<const LOp*,max_group_ops> ordered{&op};
            unsigned op_count=1,run_count=op.run_count;
            const auto shares_source=[&](const LOp &draw) {
                if (draw.destination_snapshot || draw.src!=op.src) return false;
                // The first draw resolved this external color before opening the
                // pass. Consecutive readers leave it untouched while writing g.
                return !draw.src || (!draw.src_frozen && !draw.reads_fork_alpha && !draw.initialize_replaced_color &&
                    !draw.sampled_color && !draw.src->visual_dirty && draw.src->color &&
                    draw.src->color!=g.color && draw.src->color_resource!=g.color_resource);
            };
            if (LV.cursor<snapshot_group_end) {
                // The Copy case already hoisted these proven snapshots.
                for (;LV.cursor<snapshot_group_end;LV.cursor+=2)
                    ordered[op_count++]=&LV.ops[LV.cursor+1];
                run_count=op_count; // one run per admitted pair
            } else if (!op.motion_seed && !op.motion_reset_color && !op.motion_reset_z && shares_source(op) &&
                       op.surface_layout.valid()) {
                // Compute target pages lazily; untextured/replacement runs do
                // not need a page walk at all.
                while (op_count<ordered.size() && LV.cursor<LV.ops.size()) {
                    const auto &next=LV.ops[LV.cursor];
                    if (next.kind!=LOp::Draw || next.after!=op.after || next.g!=op.g ||
                        next.clear || next.clear_color || next.clear_depth || next.initialize_replaced_color ||
                        next.motion_seed || next.motion_reset_color || next.motion_reset_z ||
                        !shares_source(next) ||
                        !same_planes(next.surface_layout,op.surface_layout) || run_count>=max_group_ops || next.run_count>max_group_ops-run_count)
                        break;
                    if (next.motion_marked && !op.motion_marked &&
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
            // A drawless color clear has no depth consumer. Binding either
            // depth plane would add a load/store and synchronize unrelated Z.
            const bool color_only_clear=!run_count && op.clear_color && !op.clear && !op.clear_depth;
            if (g.depth_owner && !color_only_clear)g.depth_owner->backdrop_depth_clear=false;
            if (g.depth_owner && !g.depth_owner->pending_banks.empty()) {
                const auto uses_depth=[&](const LOp *draw) {
                    if (draw->clear || draw->clear_depth || draw->surface_layout.depth) return true;
                    const auto runs=std::span(LV.runs).subspan(draw->run_first,draw->run_count);
                    return std::ranges::any_of(runs,[&](const Run &run) {
                        return scene_attachment_writes(texture_setup(run).second).needs_depth;
                    });
                };
                if (std::ranges::any_of(std::span(ordered).first(op_count),uses_depth))
                    resolve_depth(&g);
            }
            const bool live_exact_depth=compare_group==&op && z_compare[0]==ZCompare::live_integer;
            struct DrawItem {
                const LOp *op{};
                const Run *run{};
                At1VkDescriptorSet group{};
                ZCompare compare=ZCompare::snapshot;
                unsigned depth_write_bound{};
                bool zero_depth{},seed_z_write{},seed_fragment_z{};
                std::shared_ptr<DecodedTexture> motion_texture;
                bool owned{},retained{};
                ~DrawItem() {
                    if (owned) memlog::del_group(group);
                    else if (retained) at1VkDescriptorSetRelease(group);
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
            // Every prepared item already owns or borrows a pin to its Vulkan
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
                    binding.zero_depth=screen_writes_zero_depth(run,setup);
                    if (draw.reads_fork_alpha) {
                        binding.group=fork_alpha_group.release();
                        binding.owned=true;
                        previous.reset();
                        if (trace_copies) ++binding_creates;
                        continue;
                    }
                    if (compare_group==&op) binding.compare=z_compare[oi];
                    std::shared_ptr<DecodedTexture> texture;
                    const bool guest_band=draw.sampled_color && draw.sampled_color.grid==::at1::display_resources::RasterGrid::guest;
                    if(guest_band)texture=guest_band_texture(enc,draw.sampled_color,setup);
                    else if (run.look.scene_rgba8) {
                        const auto &replacement=std::get<std::shared_ptr<const ::at1::hd::Image>>(LV.material_sources[si]);
                        texture=native_texture_decoder.acquire_replacement(replacement,replacement_requires_exact_alpha(setup));
                    } else if (source_needs_decode(setup,run.look.scene_rgba8)) {
                        if (draw.src && draw.src_frozen) {
                            const auto source=frozen_sources.find(draw.src->id);
                            if (source==frozen_sources.end() || !source->second.contains(si))
                                throw std::runtime_error("Native feedback has no frozen decoded source");
                            texture=source->second.at(si);
                        } else {
                            texture=native_texture_decoder.acquire(image_source(setup));
                        }
                    }
                    const auto source=draw.sampled_color && !guest_band ? draw.sampled_color.raster->color :
                        draw.src ? (draw.src_frozen ? draw.src->source_snapshot : draw.src->color) : nullptr;
                    const bool destination_read=(run.look.native_compose && !setup[51]) || run.look.gs_source_over;
                    const auto *shadow=destination_read ? scene_shadow(g) : nullptr;
                    if (destination_read && !shadow) throw std::runtime_error("Native destination snapshot unavailable");
                    binding.motion_texture=texture;
                    bool hit=false;
                    // Fixed-function comparisons and depth-independent materials
                    // consume no snapshot. Their bindings survive a bank switch.
                    const auto look=comparison_look(run.look,binding.compare);
                    const auto depth_input=live_exact_depth ? g.depth_owner->integer :
                        scene_copy_exact_depth(look) && !look.hardware_z ? g.depth_owner->snapshot : LV.dummy_depth;
                    SceneBindingKey key{LV.sbuf,LV.dummy_buf,LV.sbuf,
                        texture ? texture->texture : LV.dummy_tex,
                        native_texture_decoder.sampler(texture ? setup : nullptr),source ? source : LV.dummy_tex,shadow ? shadow->texture : LV.dummy_tex,
                        depth_input};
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
                    } else if (guest_band || (texture && texture->bytes>(1ull<<20))) {
                        // Capture generations and oversized textures remain caller-owned.
                        binding.group=create();
                        binding.owned=true;
                    } else {
                        binding.group=(!source && !shadow)
                            ? source_bindings.get(key,texture,create,hit,depth_input!=LV.dummy_depth)
                            : bindings.get(key,create,hit);
                        // A later material may evict this cache entry before
                        // encoding this draw. Pin the exact bound handles.
                        if (binding.group) {
                            at1VkDescriptorSetAddRef(binding.group);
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
            if (field.first!=&op && !(op.clear || op.clear_depth) && g.depth_owner->integer_pending() &&
                std::any_of(items,items+run_count,[](const DrawItem &item) {
                    const auto &look=item.run->look;
                    return look.zwrite || look.two_pass;
                }))
                g.depth_owner->ensure_integer(enc,unsigned(g.w),unsigned(g.h));
            At1VkRenderPassColorAttachment colors[2] = {
                AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            colors[0].view = g.color;
            colors[1].view = g.depth_owner->integer;
            for (auto &attachment:colors) {
                attachment.loadOp = op.clear ? At1VkLoadOp_Clear : At1VkLoadOp_Load;
                attachment.storeOp = At1VkStoreOp_Store;
            }
            if (op.clear_color || op.initialize_replaced_color) colors[0].loadOp=At1VkLoadOp_Clear;
            if (const auto rgba=op.clear_rgba) {
                colors[0].clearValue={double(rgba&255u)/255.,double((rgba>>8)&255u)/255.,
                    double((rgba>>16)&255u)/255.,double(rgba>>24)/255.};
            }
            if (op.clear_depth) colors[1].loadOp=At1VkLoadOp_Clear;
            At1VkRenderPassDepthStencilAttachment depth = AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view = g.depth;
            depth.depthLoadOp = op.clear || op.clear_depth ? At1VkLoadOp_Clear : At1VkLoadOp_Load;
            depth.depthClearValue = 0.0f;
            depth.depthStoreOp = At1VkStoreOp_Store;
            At1VkRenderPassDescriptor rd = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
            rd.colorAttachmentCount = live_exact_depth || color_only_clear ? 1u : 2u;
            rd.colorAttachments = colors;
            rd.depthStencilAttachment = color_only_clear ? nullptr : &depth;
            // Self-sampling Screen sprites with a certified footprint read the
            // frozen image. Only their destination rectangles need attachment
            // loads/stores, even when several independent sources were hoisted.
            const bool frozen_sprites=op.src_frozen && op.rect[2] && op.rect[3] &&
                !op.clear && !op.clear_color && !op.clear_depth && !op.initialize_replaced_color;
            if (frozen_sprites) {
                scene_snapshot_batch::Rect area{op.rect[0],op.rect[1],op.rect[2],op.rect[3]};
                for (auto member:std::span(ordered).subspan(1,op_count-1))
                    area=scene_snapshot_batch::unite(area,{member->rect[0],member->rect[1],member->rect[2],member->rect[3]});
                rd.renderArea[0]=area.x;rd.renderArea[1]=area.y;rd.renderArea[2]=area.w;rd.renderArea[3]=area.h;
            }
            if (op.clear || op.clear_depth) g.depth_owner->native_clear();
            if (field.first==&op) {
                const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::raster);
                const bool direct=g_gpu.field_ordered!=nullptr;
                const bool raster_depth=g.depth_owner->field_reads_raster(enc,unsigned(g.w),unsigned(g.h),g.depth,field.bounds,!direct);
                if (!field.bind_live(g.color,g.depth_owner->integer,raster_depth ? g.depth : LV.dummy_tex))
                    throw std::runtime_error("Cannot bind native field inputs");
                const auto draw_at=[&](unsigned i) {
                    const auto &item=items[i];
                    const auto &run=*item.run;
                    return OrderedFieldDraw{run.scissor,run.vertices,run.first_vertex,item.group};
                };
                if (direct) {
                    record_field_ordered(enc,rd,field.live_inputs,g.color,g.depth_owner->integer,LV.vbuf,run_count,draw_at);
                } else {
                    record_field_gather(enc,g.w,g.h,field.metadata.group,field.metadata.offset,field.live_inputs,
                                        raster_depth,LV.vbuf,run_count,draw_at);
                    record_field_resolve(enc,rd,field.metadata.group,field.metadata.offset,field.live_inputs,
                                         raster_depth,field.input_color,field.input_depth,field.bounds);
                }
                field.reset();
                if (trace_copies) { render_passes+=direct ? 1 : 2; batched_ops+=op_count; draw_calls+=run_count+!direct; }
            } else {
            const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::raster);
            At1VkRenderPass rp = memlog::begin_render(enc, &rd);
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
                const auto draw = [&](At1VkRenderPipeline p,const Look &look, bool depth_only, bool alpha_only,
                                      std::uint32_t first, std::uint32_t vertices) -> bool {
                    if (p) {
                        commands.pipeline(p);
                        commands.draw(vertices,first);
                        if (trace_copies) ++draw_calls;

                        if (writes_depth(look,depth_only,alpha_only)) {
                            if(item.op->motion_reset_z && item.op->motion_full_solid) {
                                item.seed_z_write=true;
                                item.seed_fragment_z=look.sloped_depth || look.hardware_z;
                            }
                            g.depth_owner->native_write(look.sloped_depth || item.zero_depth,item.depth_write_bound);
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
                     (r.snapshot_afail==2u || (look.sloped_depth && g.depth_owner->exact_float_view)))) {
                    Look fused=look;
                    fused.fused_afail=true;
                    fused.two_pass=false;
                    draw(pipeline_for(fused,false,false),fused,false,false,r.first_vertex,r.vertices);
                    continue;
                }
                const auto *prepared=live_exact_depth ? &live_depth_pipelines[i] : nullptr;
                if (split_draws(look)) {
                    record_split_shapes(r,look,r.first_vertex,draw,WorldPath::none,prepared);
                    continue;
                }
                // A unique, flat setup index belongs to each triangle, not
                // to the draw call. Consecutive triangles with identical GPU
                // state keep their raster order in one draw. Legal render-pass
                // groups already protect texture reads against earlier writes.
                auto vertices=r.vertices;
                const bool join_draws=live_exact_depth || frozen_sprites ||
                    (shares_source(*item.op) && !r.look.gs_source_over && !r.look.native_compose);
                while (group && join_draws && i+1<run_count) {
                    const auto &next=items[i+1];
                    const auto &s=*next.run;
                    if ((!live_exact_depth && !frozen_sprites && item.op!=next.op && !shares_source(*next.op)) || next.group!=group ||
                        !(s.look==r.look) ||
                        s.first_vertex!=r.first_vertex+vertices || std::memcmp(s.scissor,r.scissor,sizeof r.scissor)) break;
                    item.depth_write_bound=std::max(item.depth_write_bound,next.depth_write_bound);
                    item.zero_depth &= next.zero_depth;
                    vertices+=s.vertices;
                    ++i;
                    if (trace_copies) ++joined_runs;
                }
                const auto pipeline=prepared ? prepared->color : pipeline_for(look,false,false);
                draw(pipeline,look,false,false,r.first_vertex,vertices);
            }
            at1VkRenderPassEnd(rp);
            if (op_count==1 && !run_count && op.clear_color && op.clear_depth && !live_exact_depth)
                LV.applied_raster={enc,g,nullptr,0};
            }
            {
                unsigned slot=0;
                for (unsigned i=0;i<op_count;++i) {
                    const auto &draw=*ordered[i];
                    const auto start=std::exchange(slot,slot+draw.run_count);
                    if (!motion_write(draw,draw.surface_layout.depth || draw.clear)) continue;
                    const ResourcePrefixStamp prefix{draw.motion_epoch,draw.picture_layout};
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
                        g.motion_clean_color=g.motion_alpha_from_mover ? ResourcePrefixStamp{} : prefix;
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
                    {
                        if (draw.motion_clear) { motion_begin_native(g,draw); continue; }
                        if (draw.motion_seed && op_count==1) {
                            motion_begin_native(g,draw);
                            if(!motion_snapshot_seed(enc,g))throw std::runtime_error("Cannot own a raster feedback prefix");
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
                        for (auto j=start;j<slot;++j) {
                            const auto &item=items[j];
                            const auto &run=*item.run;
                            const auto [si,setup]=texture_setup(run);
                            auto vertices=std::span(LV.vertices).subspan(run.first_vertex,run.vertices);
                            if (!item.group ||
                                (draw.src && item.motion_texture) ||
                                !std::ranges::all_of(vertices,[si](const Vtx &v) { return (v.si&0x3fffffffu)==si; })) {
                                throw std::runtime_error("Native raster resource has no complete scene binding");
                            }
                            const bool destination=(run.look.native_compose && !setup[51]) || run.look.gs_source_over;
                            t.hold_draw({run,0,item.motion_texture,draw.src!=nullptr,destination},setup,vertices);
                        }
                    }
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
        if (binding_creates || binding_hits)
            tail_trace::event("scene-bind-groups",trace_frame,binding_creates,binding_hits,trace_start,end);

    }
    const bool finished=!scene_before(upto);
    if (snapshot_census && upto==~0u && finished) snapshot_census->finish();
    canvas_replay_params.flush();
    field_params.flush();
    flush_world_parameters();
    // The optimization applies only within one command buffer. A later
    // allocator can return the same encoder address for unrelated work.
    if(!finished)LV.applied_raster={};
    return finished;
}

std::shared_ptr<std::atomic_bool> take_scene_prefix_receipt() {
    return std::exchange(live::LV.capture_receipt,{});
}

void scene_submitted() {
    live::LV.capture_receipt.reset();
    live::LV.canvas_storage.outlines.clear();
    using namespace live;
    LV.applied_raster={};
    // The tape and its bank-specific inputs can retire together. The exact
    // setup range, sampler and immutable texture still identify a reusable set.
    source_scene_bindings().release_surface_inputs(LV.dummy_depth);
    scene_dialogue_cancel();
    // The async source owner drains this handoff before encoding the next
    // source. Visual evaluation submits or discards its encoder while its
    // scene is still leased. Once the pool is sole owner, a later overwrite
    // is therefore ordered after all earlier GPU uses, without a GPU wait.
    for (auto &slot:LV.feedback_resources.slots) if (slot.storage) slot.handed_off=true;
    for (auto &slot:LV.canvas_storage.slots) if (slot.ink) slot.handed_off=true;
    LV.prepared = false;
    scene_portrait_discard(PortraitDiscard::All);
    ++scene_portraits.recording;
    scene_portraits.closed = false;
    scene_party.discard();
    scene_party.closed=false;
    for (const auto &op : LV.ops) {
        if (op.kind != LOp::SceneCanvas) continue;
        memlog::del_group(op.canvas_group);
    }
    // All recorded SourceCopy/Draw pairs are complete. Scratch is not part
    // of a sealed color lease; keep its allocation even if that Gen retires.
    recycle_source_snapshot(SC.gen.get());
    for (auto *bank:retained_scenes()) recycle_source_snapshot(bank->gen.get());
    for (auto &old:LV.retired) recycle_source_snapshot(old.get());
    LV.ops.clear();
    LV.planned_clears=LV.device_work_end=0;LV.frozen_sources.clear();LV.frozen_frontier=~0u;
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
    const auto registered=surface_owners.size();
    decltype(saved_depths) orphaned_depths;
    for(auto it=surface_owners.begin();it!=surface_owners.end();) {
        if(!it->second.expired() || (SC.gen && SC.gen->color_resource==it->first) ||
           (SC.selection && SC.selection->color_resource==it->first)) {++it;continue;}
        const auto color=it->first;
        if(auto bank=native_targets.find(color);bank!=native_targets.end()) {
            if(bank->second.gen)LV.retired.push_back(std::move(bank->second.gen));
            native_targets.erase(bank);
        }
        if(auto saved=saved_colors.find(color);saved!=saved_colors.end()) {
            orphaned_depths.insert(saved_depths.extract(saved->second->depth_resource));
            saved_colors.erase(saved);
        }
        it=surface_owners.erase(it);
    }
    if(surface_owners.size()!=registered) {
        // Compact the published order once for the whole retirement. An
        // untouched sibling still owns its checkpoint Z, even if another
        // color just expired. Move its existing map node back without copying
        // or reallocating the plane; only unclaimed nodes are destroyed.
        std::erase_if(source_surfaces,[&](const auto &surface) {
            if(surface.color && !native_targets.contains(surface.color))return true;
            if(!orphaned_depths.empty())saved_depths.insert(orphaned_depths.extract(surface.depth));
            return false;
        });
    }
    std::erase_if(withdrawn_targets,[](std::uint64_t color) {
        const auto it=native_targets.find(color);
        if(it==native_targets.end())return true;
        auto &bank=it->second;
        if(bank.owned() || (bank.gen && bank.gen.get()==SC.selection))return false;
        if(bank.gen)LV.retired.push_back(std::move(bank.gen));
        native_targets.erase(it);
        return true;
    });
    // After handoff, retired generations can supply spare backing. Earlier
    // commands own their views and run before any use by the next source.
    // make_gen still requires the separate presentation/alias lease to expire.
    constexpr std::uint64_t pool_limit = 128ull<<20;
    const auto bytes = [](const Gen &g) {
        return std::uint64_t(g.w)*g.h*(4u+(g.depth_owner?12u:0u))+g.source_snapshot_bytes;
    };
    std::uint64_t pooled_bytes=0;
    for (const auto &spare:LV.recycled) if (spare) pooled_bytes+=bytes(*spare);
    std::vector<std::unique_ptr<Gen>> depth_writers;
    for (auto &retired:LV.retired) {
        if (!retired) continue;
        // The last writer can outlive its color registration while another
        // bank still owns this Z. Its recipe alone can reconstruct that Z.
        if (retired->visual_dirty && retired->pending_visual->uses_shared_source_depth() &&
            retired->depth_owner.use_count()>1 &&
            retired->depth_owner->pending_banks.back()==retired.get()) {
            retired->color_retired=true;
            depth_writers.push_back(std::move(retired));
            continue;
        }
        if (retired->obsolete_extent) continue;
        // A spare allocation is not the former checkpoint owner.
        retired->discard_deferred();
        retired->checkpoint_color={};
        if(retired->depth_owner && retired->depth_owner.use_count()==1)
            retired->depth_owner->checkpoint_z={};
        // Ordered feedback groups pin both images. Commands retain their own
        // references after handoff; spare backing must not retain old groups.
        if (retired->ordered_feedback) memlog::del_group(std::exchange(retired->ordered_feedback,nullptr));
        retired->ordered_feedback_views={};
        if (retired->field_color_input) memlog::del_group(std::exchange(retired->field_color_input,nullptr));
        retired->field_input_view=nullptr;
        // A color fork shares the working Z plane. Keep only the detached
        // color backing so each retired color does not consume another Z
        // plane's worth of the spare budget.
        if (retired->depth_owner.use_count()>1) {
            retired->depth_owner.reset();
            retired->depth=nullptr;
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
    if (depth_writers.empty()) LV.retired.clear();
    else LV.retired=std::move(depth_writers);
}

void retire_world_uv_releases() noexcept {live::world_uv_releases.drain();}

void scene_shutdown(bool descriptor_caches_alive) noexcept {
    using namespace live;
    // Function-local descriptor caches are constructed after Vulkan startup;
    // their exit destructors run first. Do not enter those caches here. Only
    // namespace-owned scenes and allocations need this earlier retirement.
    // The host's explicit shutdown still owns the live descriptor caches.
    if (descriptor_caches_alive) reset_scene_binding_caches();
    else world_uv_output_bindings.reset();
    const auto release=[](auto &handle,auto destroy) {
        if (handle) destroy(std::exchange(handle,nullptr));
    };
    for (auto &op:LV.ops) if (op.kind==LOp::SceneCanvas) {
        release(op.canvas_group,memlog::del_group);
    }
    LV.ops.clear(); LV.authored.clear(); LV.sealed_colors.clear();
    LV.planned_clears=LV.device_work_end=0;LV.frozen_sources.clear();LV.frozen_frontier=~0u;
    LV.sealed_motion.reset();
    LV.world_states.clear(); LV.world_resources.clear(); LV.world_images.clear();
    LV.world_sample_pose_pages={}; LV.world_indirect_input_pages={};LV.world_vertex_pages={};
    reset_physical_prefix();
    LV.capture_receipt.reset();
    LV.feedback_resources={}; LV.canvas_storage={}; LV.replay_scratch={}; LV.source_replay.reset();
    LV.retired.clear(); LV.recycled={}; LV.material_sources.clear();
    LV.shadows.clear();
    for (auto &slot:LV.free_sources) slot.storage.reset();
    LV.last_shadow=nullptr;
    native_targets.clear();withdrawn_targets.clear();
    registered_display.reset();source_surfaces.clear(); surface_owners.clear(); saved_colors.clear(); saved_depths.clear();
    SC.gen.reset(); SC.selection=nullptr; SC.on=SC.valid=false;
    for (auto *buffer:{&LV.vbuf,&LV.sbuf,&LV.dummy_buf}) release(*buffer,memlog::del_buffer);
    for (auto *texture:{&LV.dummy_tex,&LV.dummy_depth}) release(*texture,memlog::del_texture);
    native_texture_decoder.reset(); native_depth_sync.reset(); surface_resampler.reset();
    world_geometry_pages.reset(); world_index_streams={}; world_material_buffers.clear(); world_materials.reset();
    world_parameters.reset(); world_models.reset(); field_model_parameters={};
    world_camera_leases={}; next_world_camera=last_world_camera=0; world_cameras.reset();
    world_floor_polygons.reset(); world_floor_indices.reset(); world_identity_roster.reset(); world_single_pose_roster.reset();
    for (auto &arena:world_uv_values) arena.reset();
    world_uv_operations.reset(); world_uv_constants.reset(); world_uv_literals.clear(); field_params.reset(); canvas_replay_params.reset();
    world_uv_releases.close();

    const auto pipelines=[&](auto &cache) {
        for (auto &[key,pipeline]:cache) release(pipeline,memlog::del_rpipe);
        cache.clear();
    };
    pipelines(g_gpu.pipelines); pipelines(g_gpu.pc_pipelines);
    for(auto &program:raster_programs)release(program.pipeline,memlog::del_rpipe);
    raster_programs.clear();
    for (auto &cache:g_gpu.world_pipelines) pipelines(cache);
    release(g_gpu.field_gather,memlog::del_rpipe);
    release(g_gpu.world_feedback_gather,memlog::del_rpipe);
    release(g_gpu.field_gather_d32,memlog::del_rpipe);
    release(g_gpu.field_fold_d32,memlog::del_rpipe);
    release(g_gpu.field_fold,memlog::del_rpipe);
    release(g_gpu.field_ordered,memlog::del_rpipe);
    release(g_gpu.map_ordered_pipeline,memlog::del_rpipe);
    release(g_gpu.unlit_ordered_pipeline,memlog::del_rpipe);
    release(g_gpu.map_ordered_stock,memlog::del_rpipe);
    release(g_gpu.field_ordered_read_only,memlog::del_rpipe);
    release(g_gpu.unlit_ordered_repeat_over,memlog::del_rpipe);
    release(g_gpu.unlit_ordered_stock,memlog::del_rpipe);
    for (auto *pipeline:{&g_gpu.world_indirect_compute,&g_gpu.world_indirect_compact,&g_gpu.world_uv_pipeline,
                        &g_gpu.scene_canvas,&g_gpu.canvas_capture,&g_gpu.canvas_replay})
        release(*pipeline,at1VkComputePipelineRelease);
    release(g_gpu.world_indirect_output_group,memlog::del_group);
    for (auto *buffer:{&g_gpu.world_indirect_commands,&g_gpu.field_samples})
        release(*buffer,memlog::del_buffer);
    for (auto *layout:{&g_gpu.render_pl,&g_gpu.fork_alpha_pl,&g_gpu.world_pl,&g_gpu.paired_roster_layout,&g_gpu.paired_vertex_layout,&g_gpu.world_indirect_pl,
                      &g_gpu.world_indirect_compute_pl,&g_gpu.world_uv_pl,&g_gpu.field_pl,&g_gpu.world_feedback_pl,&g_gpu.field_fold_pl})
        release(*layout,at1VkPipelineLayoutRelease);
    for (auto *layout:{&g_gpu.render_layout,&g_gpu.fork_alpha_layout,&g_gpu.world_layout,&g_gpu.world_camera_layout,
                      &g_gpu.map_ordered_target_layout,&g_gpu.paired_roster_inputs,&g_gpu.world_indirect_input,&g_gpu.world_indirect_output,
                      &g_gpu.world_uv_inputs,&g_gpu.world_uv_outputs,&g_gpu.scene_canvas_layout,
                      &g_gpu.canvas_capture_layout,&g_gpu.canvas_replay_layout,&g_gpu.field_layout,&g_gpu.field_inputs_layout})
        release(*layout,at1VkDescriptorSetLayoutRelease);
    release(g_gpu.covered_field_module,at1VkShaderModuleRelease);
    release(g_gpu.map_local_module,at1VkShaderModuleRelease);
    release(g_gpu.covered_field_pl,at1VkPipelineLayoutRelease);
    release(g_gpu.local_color_pl,at1VkPipelineLayoutRelease);
    release(g_gpu.local_color_layout,at1VkDescriptorSetLayoutRelease);
    release(g_gpu.local_color_module,at1VkShaderModuleRelease);
    release(g_gpu.local_screen_module,at1VkShaderModuleRelease);
    release(g_gpu.raster_utility_module,at1VkShaderModuleRelease);
    release(g_gpu.render_module,at1VkShaderModuleRelease);
    g_gpu.ctx=nullptr;
    LV.ctx={};
}

void memlog_report(At1VkDevice device, At1VkSubmissionIndex submitted, std::uint64_t frame) {
    using namespace live;
    const auto completed=at1VkDeviceGetCompletedSubmissionIndex(device);
    const auto inflight=submitted-std::min(submitted,completed);
    if (submitted) {
        memlog::S.max_inflight=std::max(memlog::S.max_inflight,inflight);
        memlog::S.max_passes = std::max(memlog::S.max_passes, memlog::S.sub_passes);
        memlog::S.max_upload = std::max(memlog::S.max_upload, memlog::S.sub_upload);
        memlog::S.sub_passes = memlog::S.sub_upload = 0;
    }
    static std::uint64_t next = 0;
    static const auto t0 = std::chrono::steady_clock::now();
    static memlog::Tally p_tex, p_buf, p_grp, p_rpipe, p_enc, p_rp;
    if (frame < next) return;
    next = frame + g_memlog_every;
    const auto ull = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    const auto mb = [](std::uint64_t v) { return static_cast<double>(v) / 1048576.0; };
    memlog::Tally tex, buf, grp, rpipe, enc, rp;
    std::uint64_t tex_live = 0, buf_live = 0;
    {
        std::lock_guard<std::mutex> lock(memlog::S.m);
        tex = memlog::S.tex, buf = memlog::S.buf, grp = memlog::S.grp, rpipe = memlog::S.rpipe, enc = memlog::S.enc, rp = memlog::S.rp;
    }
    tex_live = tex.made_bytes - tex.freed_bytes, buf_live = buf.made_bytes - buf.freed_bytes;
    const memlog::Split sp = memlog::split_mb();
    At1VkResourceCounts counts{};
    if (device) at1VkGetResourceCounts(static_cast<At1VkDevice>(device), &counts);
    std::fprintf(stderr,
                 "[memlog] frame=%llu t=%.1f rss=%.1f card_tex=%llu card_tex_mb=%.1f card_buf=%llu card_buf_mb=%.1f card_bg=%llu card_rpipe=%llu"
                 " made_tex=%llu made_buf=%llu made_bg=%llu made_rpipe=%llu made_enc=%llu made_rp=%llu"
                 " rss_anon=%.1f rss_file=%.1f rss_shmem=%.1f commit=%.1f upload_mb=%.1f threads=%ld submits=%llu inflight=%llu max_inflight=%llu w_buf=%llu w_tex=%llu w_view=%llu w_bg=%llu w_rpipe=%llu w_cpipe=%llu w_enc=%llu w_shader=%llu w_layout=%llu w_playout=%llu",
                 ull(frame), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), memlog::resident_mb(), ull(tex.made - tex.freed), mb(tex_live), ull(buf.made - buf.freed), mb(buf_live),
                 ull(grp.made - grp.freed), ull(rpipe.made - rpipe.freed), ull(tex.made - p_tex.made), ull(buf.made - p_buf.made), ull(grp.made - p_grp.made), ull(rpipe.made - p_rpipe.made),
                 ull(enc.made - p_enc.made), ull(rp.made - p_rp.made), sp.anon, sp.file, sp.shmem, sp.commit, mb(memlog::S.upload_bytes), sp.threads, ull(submitted), ull(inflight), ull(memlog::S.max_inflight), ull(counts.buffers), ull(counts.textures),
                 ull(counts.textureViews), ull(counts.descriptorSets), ull(counts.renderPipelines), ull(counts.computePipelines),
                 ull(counts.encoders), ull(counts.shaderModules), ull(counts.descriptorSetLayouts), ull(counts.pipelineLayouts));
    std::fprintf(stderr, " scene_retired=%zu scene_pipes=%zu scene_shadow_mb=%.1f max_passes=%llu max_upload_mb=%.1f\n",
                 LV.retired.size(), g_gpu.pipelines.size(), mb(g_scene_shadow_bytes), ull(memlog::S.max_passes), mb(memlog::S.max_upload));
    p_tex = tex, p_buf = buf, p_grp = grp, p_rpipe = rpipe, p_enc = enc, p_rp = rp;
    memlog::S.max_passes = memlog::S.max_upload = 0;
    memlog::S.max_inflight = 0;
    memlog::S.upload_bytes = 0;
}

} // namespace ps2::renderer::gpu::hw
