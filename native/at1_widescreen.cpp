#include "at1_widescreen.hpp"
#include "at1_inventory_quantity.hpp"
#include "at1_encounter_hud.hpp"
#include "at1_encounter_hud_qa.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_battle_hud.hpp"
#include "at1_encounter_gauge.hpp"
#include "at1_hud_packets.hpp"
#include "at1_window_ui.hpp"
#include "ps2/memory.hpp"
#include "ps2/fpu.hpp"
#include "ps2/mmi.hpp"
#include "at1_model_visibility.hpp"
#include "at1_model_visibility_sources.hpp"
#include "at1_q38_source.hpp"
#include "at1_backdrop.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>

namespace ps2::at1_widescreen {
namespace {
// Independent SHA-256: no GDI/text adapter, platform crypto or SDK dependency.
using Hash = std::array<std::uint8_t, 32>;
Hash sha256(std::span<const std::uint8_t> bytes) {
    static constexpr std::uint32_t k[] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    std::uint32_t h[] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    const auto block = [&](const std::uint8_t *p) {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(p[4*i]) << 24) | (std::uint32_t(p[4*i+1]) << 16) |
                   (std::uint32_t(p[4*i+2]) << 8) | p[4*i+3];
        for (int i = 16; i < 64; ++i)
            w[i] = w[i-16] + (std::rotr(w[i-15],7) ^ std::rotr(w[i-15],18) ^ (w[i-15] >> 3)) +
                   w[i-7] + (std::rotr(w[i-2],17) ^ std::rotr(w[i-2],19) ^ (w[i-2] >> 10));
        auto a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],v=h[7];
        for (int i = 0; i < 64; ++i) {
            auto t = v + (std::rotr(e,6) ^ std::rotr(e,11) ^ std::rotr(e,25)) + ((e&f) ^ (~e&g)) + k[i] + w[i];
            auto u = (std::rotr(a,2) ^ std::rotr(a,13) ^ std::rotr(a,22)) + ((a&b) ^ (a&c) ^ (b&c));
            v=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=v;
    };
    std::size_t used = 0;
    while (bytes.size() - used >= 64) { block(bytes.data()+used); used += 64; }
    std::array<std::uint8_t,128> tail{};
    const auto rem = bytes.size() - used;
    std::copy(bytes.begin()+used, bytes.end(), tail.begin());
    tail[rem] = 0x80;
    const std::size_t padded = rem < 56 ? 64 : 128;
    const std::uint64_t bits = std::uint64_t(bytes.size()) * 8;
    for (int i = 0; i < 8; ++i) tail[padded-1-i] = std::uint8_t(bits >> (8*i));
    block(tail.data());
    if (padded == 128) block(tail.data()+64);
    Hash result{};
    for (int i = 0; i < 32; ++i) result[i] = std::uint8_t(h[i/4] >> (24-8*(i%4)));
    return result;
}
Hash expected_hash() {
    Hash out{};
    const auto nibble = [](char c) { return c <= '9' ? c-'0' : c-'a'+10; };
    for (int i = 0; i < 32; ++i) out[i] = std::uint8_t(nibble(kElfSha256[2*i])*16+nibble(kElfSha256[2*i+1]));
    return out;
}
struct Witness { std::uint32_t pc, word; };
// Original words from the EXACT JP retail ELF, not USA/prototype addresses.
constexpr Witness witnesses[] = {
    {0x3424b0,0x46007e86},{0x3424b4,0},{0x3424b8,0},{0x3424bc,0x4613ad43},
    {0x3424c0,0},{0x3424c4,0},{0x3424c8,0x4613a503},{0x3424d0,0x0c0d07da},
    {0x1a24e4,0xc62000e8},{0x1a24e8,0x3c0e00a8},{0x1a24ec,0x25ce8814},
    {0x1a24f0,0xc5c10000},{0x1a24f4,0x46010002},{0x1a24f8,0xe6800090},
    {0x1a24fc,0xc62000e8},{0x1a2500,0x46010002},
    {0xa77b70,0x3f800000},{0xa77b74,0x44800000},{0xa77b78,0xc3a00000},{0xa77b7c,0xc4800000},
    {0xa78814,0x44800000},{0xa78818,0xc4800000},
    {0x10f784,0xfdae0008},{0x10f7bc,0xfdae0008},
    {0x1149ac,0xfdae0030},{0x114a00,0xfdae0040},
    {0x115c58,0xfd6e0030},{0x115c8c,0xfd6e0040},
    {0x11a110,0xfe6e0048},{0x11a1b0,0xfe710058},
    {0x114e98,0xfd8e0030},{0x114f14,0xfd8e0040},
    {0x120c90,0xfdf10048},{0x120c98,0xfdf00058},
    {0x131e28,0xfd8e0048},{0x131ed8,0xfd8e0058},
    {0x1329b4,0x7dcf0010},{0x1329c8,0x7dcf0010},
    {0x14d548,0x0280202d},{0x14d54c,0x0c044611},{0x14d550,0x0200282d},
    {0x14d554,0x0c041a53},{0x14d558,0x0280202d}
};
constexpr Witness encounter_witnesses[] = {
    {0x199a74,0x0c072b49},{0x199a78,0x24a5dd10}, // field caller and delay slot
    {0x1cae50,0x0c046418},{0x1cae54,0x0240202d}, // authenticated list invocation
    {0x1149ac,0xfdae0030},{0x114a00,0xfdae0040}, // original type-0 XYZ stores
};
bool retail_elf(std::span<const std::uint8_t> elf) {
    return elf.size() == 9974324 && sha256(elf) == expected_hash();
}
bool original_witnesses(std::span<const std::uint8_t> elf, std::span<const Witness> sites) {
    // These sites are in the exact retail's file-backed PT_LOAD, not BSS.
    for (const auto &w : sites) {
        const std::size_t offset = w.pc - 0xff000;
        const auto source = std::uint32_t(elf[offset]) | (std::uint32_t(elf[offset+1])<<8) |
                            (std::uint32_t(elf[offset+2])<<16) | (std::uint32_t(elf[offset+3])<<24);
        if (source != w.word || ld32(w.pc) != w.word) return false;
    }
    return true;
}
} // namespace

bool Patch::bind_cold_boot(std::span<const std::uint8_t> elf, std::string &error) {
    error.clear();
    if (enabled_) { error = "widescreen already bound; cold process required"; return false; }
    if (!retail_elf(elf)) {
        error = "widescreen requires exact SLPS-25604 retail ELF SHA-256"; return false;
    }
    if (!original_witnesses(elf,witnesses)) {
        error = "widescreen original ELF/RAM witness mismatch; bind before guest execution"; return false;
    }
    encounter_native_bound_=original_witnesses(elf,encounter_witnesses);
    enabled_ = true;
    return true;
}

bool Patch::bind_encounter_cold_boot(std::span<const std::uint8_t> elf, std::string &error) {
    error.clear();
    if (encounter_native_bound_ || enabled_) {
        error = "encounter source already bound; cold process required"; return false;
    }
    if (!at1_encounter_hud::mounted_atlas()) {
        error = "installed AT_ENCOUNT atlas unavailable"; return false;
    }
    if (!retail_elf(elf) || !original_witnesses(elf,encounter_witnesses)) {
        error = "encounter requires exact SLPS-25604 retail ELF and original RAM witnesses"; return false;
    }
    encounter_native_bound_=true;
    return true;
}

void Patch::observe_projection_3d(const Cpu &) noexcept {
    if (!enabled_) return;
    ++hits_3d_;
    if (active_frame_) ++frame_scene_;
}

void Patch::observe_projection_2d(const Cpu &) noexcept {
    if (!enabled_) return;
    ++hits_2d_;
    if (active_frame_) ++frame_scene_;
}

template<class T> void SceneClipStage::read(std::uint32_t at, T &out) noexcept {
    if (at - base_ <= workspace_.size() - sizeof(T)) {
        std::memcpy(&out, workspace_.data() + (at - base_), sizeof(T));
    } else if (at - origin_ <= sizeof(planes_) - sizeof(T)) {
        std::memcpy(&out, reinterpret_cast<const std::uint8_t *>(planes_.data()) + (at - origin_), sizeof(T));
    } else {
        if constexpr (sizeof(T) == 4) {
            // Parallel-edge tolerance and endpoint clamp from the source clip.
            if (at == 0xa77bc4 || at == 0xa77bc8 || at == 0xa77bcc) {
                out = ps2::ld32(at);
                return;
            }
        }
        valid_ = false;
        out = {};
    }
}

template<class T> void SceneClipStage::write(std::uint32_t at, const T &value) noexcept {
    if (at - base_ <= workspace_.size() - sizeof(T))
        std::memcpy(workspace_.data() + (at - base_), &value, sizeof(T));
    else valid_ = false;
}

std::uint32_t SceneClipStage::ld32(std::uint32_t at) noexcept { std::uint32_t v; read(at, v); return v; }
std::uint64_t SceneClipStage::ld64(std::uint32_t at) noexcept { std::uint64_t v; read(at, v); return v; }
void SceneClipStage::ld128(std::uint32_t at, Reg128 &out) noexcept { read(at, out); }
void SceneClipStage::st32(std::uint32_t at, std::uint32_t v) noexcept { write(at, v); }
void SceneClipStage::st64(std::uint32_t at, std::uint64_t v) noexcept { write(at, v); }
void SceneClipStage::st128(std::uint32_t at, const Reg128 &v) noexcept { write(at, v); }

namespace {
float clip_float(const Reg128 &r, unsigned k) noexcept { return std::bit_cast<float>(r.w[k]); }

bool scene_position_finite(const Reg128 &p) noexcept {
    for (unsigned k = 0; k < 4; ++k)
        if (!std::isfinite(clip_float(p, k))) return false;
    return true;
}

// Check a vertex that will actually be projected, using the original
// transform at 157AB8 before its reciprocal/quantization.
bool scene_projection_ok(const Vu0Regs &vu0, const Reg128 &p, bool output) noexcept {
    if (!scene_position_finite(p)) return false;
    const auto projected = [&](unsigned lane) {
        auto v = fp::mul(vu0.vf[20].w[lane], p.w[0]);
        for (unsigned i = 1; i < 4; ++i)
            v = fp::add(v, fp::mul(vu0.vf[20+i].w[lane], p.w[i]));
        return std::bit_cast<float>(v);
    };
    const float w = projected(3);
    if (!std::isfinite(w) || w <= 1.f/64.f) return false;
    if (!output) return true;
    for (unsigned k = 0; k < 2; ++k) {
        const float xy = projected(k) / w;
        if (!std::isfinite(xy) || xy < 1.f || xy > 4094.f) return false;
    }
    return true;
}

enum class ScenePacketRoom { invalid, limited, ready };
ScenePacketRoom scene_packet_room(const Cpu &c, std::uint64_t owner, unsigned slot,
                                 unsigned context, unsigned vertices) noexcept {
    // 1068C0/1069D0 select the active 512-qword scratchpad bank. Both original
    // STQ writers charge 3 + 3*N before writing, separately from any prefix.
    constexpr unsigned display = 0xade9c0, bank_table = 0xa76bd8;
    if (owner != display || c.r[28].d[0] != bank_table + 32408u ||
        ld32(bank_table) != kScratchpadBase || ld32(bank_table+4) != kScratchpadBase+8192u ||
        (ld32(display+100) & 0x80000000u) || context > 1) return ScenePacketRoom::invalid;
    const unsigned index = ld32(display+64);
    if (index > 1) return ScenePacketRoom::invalid;
    const unsigned bank = kScratchpadBase + 8192u*index, cursor = ld32(display);
    if (ld32(display+4) != bank || cursor < bank || (cursor & 15u)) return ScenePacketRoom::invalid;

    constexpr unsigned textures = 0xadeae0;
    if (slot >= 0x8000 || slot > (kRamSize-textures-320u)/320u) return ScenePacketRoom::invalid;
    const unsigned texture = textures + 320u*slot;
    const unsigned kind = ld16(texture+16);
    const unsigned used = (cursor - bank) >> 4, prior = ld32(display+48);
    if (used > prior || prior >= 512u) return ScenePacketRoom::invalid;
    const unsigned page = ld32(texture);
    const unsigned slots = (ld16(texture+26) + 31u) >> 5;
    if (!kind || slots > 512u || (!(page & 0x80000000u) &&
        ((page & 0xffffu) >> 5) + slots > 512u)) return ScenePacketRoom::invalid;
    // Pending texture/CLUT work and a full scratch bank are ordinary source
    // writer continuations. They must not decide whether a visible side
    // layer exists. The original preparation/reservation still runs after
    // accepting the bounded native clip, using its actual vertex count.
    if ((page & 0x80000000u) || (ld32(texture+4) & 0x80000000u) ||
        ld16(texture+304) != ld16(texture+306)) return ScenePacketRoom::limited;
    // Keep the room proof live until all writes finish. The retained path
    // charges 17+28 per projected/emitted vertex and 7 per marked slot;
    // 256 bounds the fixed blocks, including the optional material prefix.

    const unsigned fan_qwc = 3u + 3u*vertices;
    const unsigned stored = fan_qwc + (kind >= 2 ? 2u : 0u);
    const unsigned charged = fan_qwc + (kind >= 2 ? 3u : 0u);
    if (c.budget < int(256u + 45u*vertices + 7u*slots) ||
        used > 512u - stored || prior >= 512u - charged) return ScenePacketRoom::limited;
    return ScenePacketRoom::ready;
}

ScenePacketRoom scene_packet_room(const Cpu &c, unsigned vertices) noexcept {
    const auto poly = c.r[22].w[0];
    return scene_packet_room(c, c.r[21].d[0], ld16(poly+340), ld8(poly+338), vertices);
}
// A low-budget caller continues through the original EE clipping path. This
// holds only alternative operands; material work, packet reservation and
// suspension remain owned by the original projection/emission continuation.
struct DeferredSceneClip {
    const Patch *owner{};
    const Cpu *cpu{};
    std::uint64_t frame{};
    unsigned sp{}, poly{}, origin{}, stock_n{}, wide_n{};
    std::array<Reg128,8> planes{};
    std::array<Reg128,8> matrices{};
    std::array<Reg128,4> source_pos{}, source_st{};
    std::array<Reg128,SceneClipStage::capacity> stock_pos{}, stock_st{}, wide_pos{}, wide_st{};
};
thread_local DeferredSceneClip deferred_clip;
} // namespace

bool Patch::try_scene_side_clip(Cpu &c, bool (*replay)(Cpu &, SceneClipStage &) noexcept) noexcept {
    deferred_clip.owner = nullptr;
    if (!compose_ui() || g_watch_on || c.r[31].d[0] != 0x15b7d4u) return false;
    const unsigned sp = c.r[29].w[0], camera = c.r[4].w[0], poly = c.r[22].w[0];
    if (sp < 0x100000u+176u || sp > kRamSize-928u || (sp & 15u) ||
        camera < 0x100000u || camera > kRamSize-1156u || (camera & 15u) ||
        poly < 0x100000u || poly > kRamSize-352u || (poly & 15u) ||
        ld32(sp+832) != camera+1024 || c.r[30].d[0] != camera+1088 ||
        ld32(sp+836) != 4 || ld8(poly+336) != 4) return false;
    const auto entry_room = scene_packet_room(c, 3);
    if (entry_room == ScenePacketRoom::invalid) return false;

    SceneClipStage stage;
    stage.base_ = sp - 176;
    stage.origin_ = camera + 1024;
    if ((stage.origin_ < sp+848 && stage.origin_+128 > stage.base_) ||
        std::memcmp(PS2_RAM+stage.origin_, PS2_RAM+stage.origin_+16, 16)) return false;
    std::memcpy(stage.planes_.data(), PS2_RAM+stage.origin_, sizeof(stage.planes_));
    const auto left = stage.planes_[4], right = stage.planes_[5];
    const auto depth = stage.planes_[6], bottom = stage.planes_[7];
    const auto xyz = [](const Reg128 &v) {
        return std::array<double, 3>{clip_float(v,0), clip_float(v,1), clip_float(v,2)};
    };
    const auto dot = [](const Reg128 &a, const Reg128 &b) {
        return double(clip_float(a,0))*clip_float(b,0) + double(clip_float(a,1))*clip_float(b,1) +
               double(clip_float(a,2))*clip_float(b,2);
    };
    const auto unit = [&](const Reg128 &v) { const double length_sq = dot(v,v); return length_sq > .99 && length_sq < 1.01; };
    // 154E90 constructs the opposed side normals and a single bottom
    // normal sharing their origin. Plane 6 has a displaced near origin.
    const double lr = dot(left,right);
    if (!unit(left) || !unit(right) || !(lr > -.84 && lr < -.80)) return false;
    const bool widen_bottom = !std::memcmp(&stage.planes_[0], &stage.planes_[3], sizeof(Reg128)) &&
        unit(depth) && unit(bottom) &&
        std::abs(dot(left,depth) - 320./std::hypot(1024.,320.)) < .005 &&
        std::abs(dot(right,depth) - 320./std::hypot(1024.,320.)) < .005 &&
        std::abs(dot(bottom,depth) - 224./std::hypot(1024.,224.)) < .005 &&
        std::abs(dot(bottom,left) - dot(bottom,right)) < .005;
    const auto outside = [&](const Reg128 &p, const Reg128 &n) {
        double distance = 0;
        for (unsigned k = 0; k < 3; ++k)
            distance += double(clip_float(n,k)) * (double(clip_float(stage.planes_[0],k))-clip_float(p,k));
        return distance < -.01;
    };
    bool reaches_apron = false;
    for (unsigned i = 0; i < 4; ++i) {
        Reg128 p;
        ld128(sp+32+16*i, p);
        // 157A30 clips in world space, including the unchanged near plane.
        // A corner behind the camera is not projected if that plane removes it.
        if (!scene_position_finite(p)) return false;
        reaches_apron |= outside(p,left) || outside(p,right) || (widen_bottom && outside(p,bottom));
    }
    if (!reaches_apron) return false;
    // The private clip replay changes only the horizontal and authenticated
    // bottom half-spaces. The original projector and near plane stay fixed.
    const auto widen = [&] {
        const auto write_normal = [&](unsigned index, const std::array<double, 3> &normal) {
            for (unsigned k = 0; k < 3; ++k)
                stage.planes_[index].w[k] = std::bit_cast<std::uint32_t>(float(normal[k]));
        };
        write_normal(4, scene_cull::widened_normal(xyz(left), xyz(right)));
        write_normal(5, scene_cull::widened_normal(xyz(right), xyz(left)));
        if (widen_bottom) write_normal(7, scene_cull::widened_bottom_normal(xyz(bottom), xyz(depth)));
    };
    const auto reset_stage = [&](bool wide) {
        std::memcpy(stage.planes_.data(), PS2_RAM+stage.origin_, sizeof(stage.planes_));
        std::memcpy(stage.workspace_.data(), PS2_RAM+stage.base_, stage.workspace_.size());
        stage.valid_ = true;
        stage.culled_ = false;
        if (wide) widen();
    };
    const auto count = [&](const Cpu &result) {
        const unsigned n = result.r[20].w[0];
        return n >= 3 && n <= SceneClipStage::capacity && result.r[2].d[0] == n &&
               result.r[19].d[0] == sp+32 && result.r[23].d[0] == sp+352 ? n : 0u;
    };
    const auto adopt = [&](Cpu &candidate,unsigned n) {
        for (unsigned i = 0; i < n; ++i) {
            Reg128 p;
            stage.ld128(sp+32+16*i, p);
            if (!scene_projection_ok(c.vu0, p, true)) return false;
        }
        // The original projector reads only the final position/ST pair.
        std::memcpy(PS2_RAM+sp+32, stage.workspace_.data()+176+32, 16u*n);
        std::memcpy(PS2_RAM+sp+352, stage.workspace_.data()+176+352, 16u*n);
        c = candidate;
        ++frame_scene_;
        return true;
    };
    if (entry_room == ScenePacketRoom::ready) {
        reset_stage(true);
        Cpu candidate = c;
        const bool replayed = replay(candidate, stage);
        if (!stage.valid_) return false;
        if (candidate.budget >= 0) {
            const unsigned n = count(candidate);
            if (!replayed || stage.culled_ || !n) return false;
            const auto room = scene_packet_room(candidate, n);
            if (room == ScenePacketRoom::invalid) return false;
            if (room == ScenePacketRoom::ready) return adopt(candidate,n);
        }
    }
    // Bounds for the fast path are not a reason to change the stock clip,
    // scheduler or bank rollover. Keep alternate operands for its projection
    // continuation. The extra counter bounds private work only.
    bool stock_culled=false;
    const auto read_stage = [&](bool wide, auto &pos, auto &st) {
        reset_stage(wide);
        Cpu local = c;
        local.budget = scene_cull::clip_replay_cycle_limit;
        if (!replay(local, stage) || !stage.valid_ || local.budget < 0) return 0u;
        if(stage.culled_) {
            if(!wide)stock_culled=true;
            return 0u;
        }
        const unsigned n = count(local);
        for (unsigned i = 0; i < n; ++i) {
            stage.ld128(sp+32+16*i, pos[i]);
            stage.ld128(sp+352+16*i, st[i]);
            if (wide && !scene_projection_ok(c.vu0, pos[i], true)) return 0u;
        }
        return n;
    };
    auto &d = deferred_clip;
    d.stock_n = read_stage(false, d.stock_pos, d.stock_st);
    // A wholly classic-culled fan never reaches the ordinary projection
    // continuation used by finish_scene_side_clip. Material residency and
    // space in the current bank must not determine its visibility.
    // Complete the bounded, memory-isolated wide clip as one native step.
    // A temporary budget guards the replay; it is never a scheduler refill.
    // Debit exactly the replay's original EE charge, including negative debt.
    // The generated hook services preempt at the authenticated original
    // projection entry BEFORE any projected vertex/material/GIF store.
    // Thus a budget boundary cannot selectively erase a wholly classic-
    // culled layer, and the ordinary writer still owns all real I/O/waits.
    if(stock_culled) {
        reset_stage(true);
        Cpu candidate=c;
        candidate.budget=scene_cull::clip_replay_cycle_limit;
        if(!replay(candidate,stage) || !stage.valid_ || stage.culled_ ||
           !scene_cull::charged_clip_budget(c.budget,candidate.budget,candidate.budget))return false;
        const unsigned n=count(candidate);
        if(!n || scene_packet_room(candidate,n)==ScenePacketRoom::invalid)return false;
        return adopt(candidate,n);
    }
    d.wide_n = d.stock_n ? read_stage(true, d.wide_pos, d.wide_st) : 0;
    if (d.wide_n) {
        d.cpu = &c; d.frame = active_frame_; d.sp = sp; d.poly = poly; d.origin = stage.origin_;
        std::memcpy(d.planes.data(), PS2_RAM+d.origin, sizeof(d.planes));
        std::memcpy(d.matrices.data(), c.vu0.vf+16, sizeof(d.matrices));
        std::memcpy(d.source_pos.data(), PS2_RAM+poly+176, sizeof(d.source_pos));
        std::memcpy(d.source_st.data(), PS2_RAM+poly+16, sizeof(d.source_st));
        d.owner = this;
    }
    return false;
}

void Patch::finish_scene_side_clip(Cpu &c) noexcept {
    auto &d = deferred_clip;
    if (d.owner != this || d.cpu != &c || c.r[29].d[0] != d.sp || c.r[22].d[0] != d.poly) return;
    d.owner = nullptr;
    if (!compose_ui() || active_frame_ != d.frame || g_watch_on ||
        c.r[31].d[0] != 0x157a70u || ld64(d.sp+920) != 0x15b7d4u ||
        c.r[2].d[0] != d.stock_n || c.r[20].d[0] != d.stock_n ||
        c.r[19].d[0] != d.sp+32 || c.r[23].d[0] != d.sp+352 ||
        ld32(d.sp+832) != d.origin || c.r[30].d[0] != d.origin+64 || ld32(d.sp+836) != 4 ||
        std::memcmp(d.planes.data(), PS2_RAM+d.origin, sizeof(d.planes)) ||
        std::memcmp(d.matrices.data(), c.vu0.vf+16, sizeof(d.matrices)) ||
        std::memcmp(d.source_pos.data(), PS2_RAM+d.poly+176, sizeof(d.source_pos)) ||
        std::memcmp(d.source_st.data(), PS2_RAM+d.poly+16, sizeof(d.source_st)) ||
        std::memcmp(d.stock_pos.data(), PS2_RAM+d.sp+32, 16u*d.stock_n) ||
        std::memcmp(d.stock_st.data(), PS2_RAM+d.sp+352, 16u*d.stock_n)) return;
    const auto room = scene_packet_room(c, d.wide_n);
    // The retained writer computes its packet charge from this count, then
    // resolves the material and rotates the scratch bank when required. A
    // larger fan is therefore just as resumable as an equal-size fan; asking
    // for immediate room here made clipping depend on unrelated prior draws.
    if (room == ScenePacketRoom::invalid) return;
    // The actual original clip has completed and any normal budget refill /
    // dispatch has already happened. Only the live projection operands change.
    std::memcpy(PS2_RAM+d.sp+32, d.wide_pos.data(), 16u*d.wide_n);
    std::memcpy(PS2_RAM+d.sp+352, d.wide_st.data(), 16u*d.wide_n);
    c.r[2].d[0] = c.r[20].d[0] = d.wide_n;
    ++frame_scene_;
}

bool Patch::native_decor_quad_visible(const Cpu &c) noexcept {
    // Only the completed original projector supplies authoritative XY.
    // Native chooses the early aperture on either outcome; the source
    // projection, delay slot and ordered writer are untouched.
    const bool source_visible=c.r[2].d[0]==0;
    if (!compose_ui() || g_watch_on || c.pc != 0x1573e8u || c.r[31].d[0] != 0x1573e8u ||
        (!source_visible && c.r[2].sd[0] != -1) || c.r[6].d[0] != 4 || c.r[12].d[0] != 4)
        return source_visible;

    // Stack ownership (writer 224, list item 400, iterator 32); authenticate
    // the specific stage-caller path, never a texture, stage ID or list address.
    const auto sp = c.r[29].w[0], poly = c.r[18].w[0], camera = c.r[17].w[0];
    if (sp < 0x100000u || sp > kRamSize-656u || (sp & 15u) ||
        poly < 0x100000u || poly > kRamSize-352u || (poly & 15u) ||
        camera < 0x100000u || camera > kRamSize-4u || (camera & 15u) ||
        c.r[4].d[0] != sp+32u || c.r[5].d[0] != poly+176u ||
        ld64(sp+216) != 0x15ab60u || ld64(sp+224+384) != 0x15aad4u ||
        ld64(sp+224+400+16) != 0x1ddaacu || ld32(camera) != c.r[16].d[0] ||
        ld8(poly+336) != 4u) return source_visible;

    constexpr int x_origin = scene_cull::source_origin_x16;
    constexpr int y_origin = scene_cull::source_origin_y16;
    int xmin = 65535, xmax = 0, ymin = 65535, ymax = 0;
    for (unsigned i = 0; i < 4; ++i) {
        Reg128 p;
        ld128(poly+176+16*i, p);
        if (!scene_projection_ok(c.vu0, p, false)) return source_visible;
        const unsigned out = sp+32+16*i;
        const auto x = ld32(out), y = ld32(out+4);
        if (x > 65535u || y > 65535u || (ld32(out+12) & 0x80000000u)) return source_visible;
        xmin = std::min(xmin, int(x)); xmax = std::max(xmax, int(x));
        ymin = std::min(ymin, int(y)); ymax = std::max(ymax, int(y));
    }
    const bool reaches_left = xmax >= x_origin, reaches_right = xmin < x_origin + scene_cull::logical_width*16;
    const bool reaches_top = ymax >= y_origin, reaches_bottom = ymin < y_origin + scene_cull::logical_height*16;
    if (c.r[7].d[0] != reaches_top || c.r[8].d[0] != reaches_right ||
        c.r[9].d[0] != reaches_bottom || c.r[10].d[0] != reaches_left ||
        xmin >= xmax || ymin >= ymax) return source_visible;
    const at1_scene_visibility::Bounds bounds{xmin,xmax,ymin,ymax};
    const bool visible=!at1_scene_visibility::reject(bounds.early_decision(),!source_visible);
    // Expensive writer checks are required only if the decision changes.
    // In particular a stock-accepted state-bearing/unknown packet is not
    // suppressed by a failed safety witness.
    if (visible==source_visible) return visible;
    if (scene_packet_room(c, c.r[16].d[0], ld16(poly+340), ld8(poly+338), 4) ==
        ScenePacketRoom::invalid) return source_visible;
    if (visible) ++frame_scene_;
    return visible;
}

Reg128 Patch::native_backdrop_tag(const Cpu &c, Reg128 tag) noexcept {
    if (!compose_ui() || g_watch_on || tag.d[0] != at1_backdrop::fan_tag ||
        tag.d[1] != at1_backdrop::fan_regs) return tag;
    // The stage loader starts the +0x1c panorama at group zero's first item.
    // At tag storage the direct writer has already projected and reserved its
    // ordinary four-vertex fan; no new guest draw or bank reservation is needed.
    const auto sp = c.r[29].w[0];
    if (sp < 0x100000u || sp > kRamSize - 656u || (sp & 15u) ||
        ld64(sp+216) != 0x15ab60u || ld64(sp+608) != 0x15aad4u ||
        ld64(sp+224+400) != 0 ||
        ld64(sp+224+400+16) != 0x1ddaacu) return tag;
    const auto stage = ld64(sp+224+400+8);
    if (stage < 0x100000u || stage > kRamSize - (160u+368u) ||
        c.r[18].d[0] != stage+176u || ld16(stage+164u) != 1u) return tag;
    tag.d[0] |= at1_backdrop::extend_left;
    return tag;
}

namespace {
namespace q38 = ps2::q38_source;
constexpr bool q38_ram(unsigned p,unsigned size) noexcept { return p>=0x100000u && p<=kRamSize-size; }
struct Q38Attempt {
    unsigned sp{}, display{}, bank{}, at{}, charge{};
    bool cut{};
    std::uint64_t tex0{};
    std::array<q38::Vertex,2> xyuv{};
    std::array<std::uint32_t,4> pack_rgba{};
    q38::Revisions before{};
};
thread_local struct {
    const Cpu *cpu{};
    std::uint64_t invocation{}, epoch{};
    unsigned sp{}, slot{}, ordinal{}, w_count{}, lower_ordinal{};
    bool sealed{}, gate_seen{};
    Q38Attempt attempt{}, lower{};
} q38_loop;
thread_local std::uint64_t q38_sequence{};

std::uint64_t q38_tex0(unsigned flat) noexcept {
    if (!q38_ram(flat,48) || ld8(flat+35) || ld32(flat+36) || ld8(flat+40)!=255 ||
        ld32(0x58eba8u) || ld8(0xd10de0u+19) || ld8(0xd10de0u+32+19)) return 0;
    const auto handle=ld16(flat+32);
    if (handle>=0x8000) return 0;
    const unsigned mat=0xadeae0u+320u*handle;
    const auto page=ld32(mat), clut=ld32(mat+4);
    const auto tex0=ld64(mat+32);
    if (ld16(mat+16)!=1 || ((page|clut)&0x80000000u) || ld16(mat+304)!=ld16(mat+306) ||
        ((page&0xffffu)>>5)+(ld16(mat+26)+31u)/32u>512u || ((tex0>>20)&63u)!=0x24 ||
        ((tex0>>34)&7u)!=1u || (tex0>>51)!=(1u<<10)) return 0;
    return tex0;
}

bool q38_vertex(const q38::Vertex &v,const std::uint8_t *uv) noexcept {
    const auto *xyz=uv+16;
    return q38::word<std::uint32_t>(uv)==v.u && q38::word<std::uint32_t>(uv+4)==v.v &&
        q38::word<std::uint32_t>(xyz)==v.x && q38::word<std::uint32_t>(xyz+4)==v.y &&
        q38::word<std::uint32_t>(xyz+8)==(v.z<<4) && !(q38::word<std::uint64_t>(xyz+8)&(1ull<<47));
}
}

void Patch::observe_q38(const Cpu &c,Q38Step step) noexcept {
    auto &loop=q38_loop;
    const auto sp=c.r[29].w[0];
    if (step==Q38Step::Begin) {
        loop={};
        if (compose_ui() && !g_watch_on && c.r[31].d[0]==0x1b8940u && sp>=96 && q38_ram(sp-96,96) &&
            !(sp&15u) && q38_sequence!=UINT64_MAX)
            loop={&c,++q38_sequence,q38::epoch.load(std::memory_order_acquire),sp-96};
        return;
    }
    if (loop.cpu!=&c || !loop.invocation || loop.sealed || loop.epoch!=q38::epoch.load(std::memory_order_acquire) ||
        !compose_ui()) return;
    if (step==Q38Step::End) { if(sp==loop.sp)loop={}; return; }
    if (step==Q38Step::Item) {
        const auto slot=c.r[16].w[0];
        if (sp!=loop.sp || ld64(sp+88)!=0x1b8940u || !q38_ram(slot,48) || (slot&15u) ||
            loop.ordinal==UINT32_MAX || (loop.ordinal && slot!=loop.slot+48)) {loop={};return;}
        loop.slot=slot;
        ++loop.ordinal;
        loop.w_count=0;
        loop.gate_seen=false;
        loop.attempt={};
        if (loop.ordinal!=loop.lower_ordinal+1) loop.lower_ordinal=0;
        return;
    }
    if (!loop.ordinal || !q38_ram(sp,224) || sp+224!=loop.sp || ld64(sp+160)!=loop.slot ||
        ld64(sp+184)!=0x15f79cu || ld64(sp+208)!=0x161080u || ld8(loop.slot+32)!=0) return;
    if (step==Q38Step::W) {
        const auto w=std::bit_cast<float>(c.vu0.vf[5].w[3]); // actual pre-divide result, not recomputed
        if (c.r[12].d[0]!=loop.w_count || loop.w_count>=2 || !std::isfinite(w) || w<=0) loop.w_count=3;
        else ++loop.w_count;
        return;
    }
    if (step==Q38Step::Gate) {
        loop.attempt={};
        if (std::exchange(loop.gate_seen,true)) { loop={}; return; }
        if (loop.w_count!=2 || c.r[10].d[0]!=1 || c.r[9].d[0]!=1 || c.r[8].d[0]!=1 || c.r[11].d[0]>1 ||
            c.r[31].d[0]!=0x15f79cu || c.r[16].w[0]!=ld32(loop.slot+36)) return;
        const bool cut=c.r[11].d[0]==0;
        if (!cut && (!loop.lower_ordinal || loop.lower_ordinal+1!=loop.ordinal)) return;
        Q38Attempt a{};
        a.sp=sp; a.display=c.r[18].w[0]; a.cut=cut;
        if (!q38_ram(a.display,52)) return;
        const auto base=ld32(a.display+4), cursor=ld32(a.display);
        a.charge=ld32(a.display+48);
        if ((base!=kScratchpadBase && base!=kScratchpadBase+q38::bank_size) || cursor<base || (cursor&15u) ||
            cursor-base>q38::bank_size-q38::size || (cursor-base)/16>a.charge || a.charge>=512-q38::qwords) return;
        a.bank=base-kScratchpadBase; a.at=cursor-kScratchpadBase;
        a.tex0=q38_tex0(c.r[16].w[0]);
        if (!a.tex0) return;
        for (unsigned i=0;i<4;++i) {
            a.pack_rgba[i]=ld32(sp+128+4*i);
            if (a.pack_rgba[i]>255u) return;
        }
        // The pinned kind0 original projector's current classic layout.
        if (c.f[4]!=std::bit_cast<std::uint32_t>(640.f) || c.f[2]!=std::bit_cast<std::uint32_t>(448.f)) return;
        for (unsigned i=0;i<2;++i) {
            auto &v=a.xyuv[i];
            v={ld32(sp+96+i*16),ld32(sp+100+i*16),ld32(sp+104+i*16),ld32(sp+64+i*16),ld32(sp+68+i*16)};
            if (v.x>65535 || v.y>65535 || v.z>0xffffff || v.u>0x3fff || v.v>0x3fff) return;
        }
        const auto &l=a.xyuv[0],&r=a.xyuv[1];
        if (l.x>=r.x || l.y>=r.y) return;
        if (cut ? (r.x>27648 || 6*(27648-r.x)>=640*16 || l.y<29184 || r.y>36352)
                : (r.x<=27648 || l.x>=37888 || r.y<=29184 || l.y>=36352)) return;
        if (!a.before.capture(a.at)) return;
        loop.attempt=a;
        return;
    }
    if (step!=Q38Step::Exit) return;
    const auto a=std::exchange(loop.attempt,{});
    if (a.sp!=sp || ld32(a.display+4)!=kScratchpadBase+a.bank) return;
    const auto cursor=ld32(a.display), charge=ld32(a.display+48);
    if (a.cut) {
        if (cursor==kScratchpadBase+a.at && charge==a.charge && a.before.current()) {
            loop.lower=a; loop.lower_ordinal=loop.ordinal;
        }
        return;
    }
    const auto &lower=loop.lower;
    if (!loop.lower_ordinal || loop.lower_ordinal+1!=loop.ordinal || lower.at!=a.at || lower.bank!=a.bank ||
        lower.display!=a.display || lower.charge!=a.charge || cursor!=kScratchpadBase+a.at+q38::size ||
        charge!=a.charge+q38::qwords) return;
    q38::Pending completed{};
    if (!completed.revisions.capture(a.at) || !completed.revisions.written_since(a.before)) return;
    // Reject any write in the lower-to-upper gap, including one later
    // overwritten by the upper writer with byte-identical data.
    for (unsigned i=0;i<a.before.lanes.size();++i)
        if (a.before.lanes[i].epoch!=lower.before.lanes[i].epoch || a.before.lanes[i].revision!=lower.before.lanes[i].revision) return;
    auto &r=completed.receipt;
    std::memcpy(r.packet.data(),PS2_SPR+a.at,q38::size);
    if (!q38::packed(r.packet) || q38::word<std::uint64_t>(r.packet.data()+32)!=a.tex0 ||
        !q38_vertex(a.xyuv[0],r.packet.data()+48) || !q38_vertex(a.xyuv[1],r.packet.data()+80)) return;
    r.invocation=loop.invocation; r.epoch=loop.epoch; r.ordinal=loop.ordinal;
    r.bank=a.bank; r.at=a.at; r.tex0=lower.tex0; r.lower=lower.xyuv;
    r.pack_rgba=lower.pack_rgba;
    loop.sealed=true;
    q38::pending=q38::current(q38::pending.receipt)?q38::Pending{}:completed;
}

bool Patch::native_sprite_visible(const Cpu &c, std::uint32_t continuation) noexcept {
    // The original 128f2c projector returns early on negative W or a coordinate
    // outside the 16-bit GS range. Only its completed loop reaches r12=count.
    // Native owns horizontal visibility for authenticated completed projections
    // on either branch; other source decisions, including W/Y, remain intact.
    const bool source_visible=c.r[2].d[0]==0;
    const unsigned count = continuation == 0x127e40 ? 2u :
        (continuation == 0x128144 || continuation == 0x1284f8 ? 4u : 0u);
    if (!enabled_ || !active_frame_ || frame_movies_ || !count ||
        c.pc != continuation || c.r[31].w[0] != continuation ||
        (!source_visible && c.r[2].sd[0] != -1) ||
        c.r[6].d[0] != count || c.r[12].d[0] != count ||
        c.r[7].d[0] != 1 || c.r[9].d[0] != 1 ||
        c.r[8].d[0] > 1 || c.r[10].d[0] > 1) return source_visible;
    constexpr unsigned context = 0xd01850, table = 0xd11e20;
    const auto sp = c.r[29].w[0], sprite = c.r[20].w[0];
    if (sp < 0x100000 || (sp & 15) || sp > kRamSize - 352 ||
        c.r[4].w[0] != sp + 128 || c.r[5].w[0] != sp + 64 ||
        c.r[30].w[0] != context || sprite < 0x100040 ||
        ((sprite - 64) & 15) || sprite - 64 > kRamSize - 432 ||
        ld32(sp + 296) != 0x1b5294) return source_visible;
    unsigned owners = 0;
    for (unsigned slot = 1; slot < 30; ++slot)
        owners += ld32(table + slot * 4) == sprite - 64;
    if (owners != 1 || std::memcmp(PS2_RAM + context + 208, &c.vu0.vf[20], 64))
        return source_visible;
    for (unsigned column = 20; column != 24; ++column)
        for (unsigned lane = 0; lane != 4; ++lane)
            if ((c.vu0.vf[column].w[lane] & 0x7f800000u) == 0x7f800000u)
                return source_visible;
    // Full source bodies, not a guessed global VU clip override. Build-time
    // SHA-256 binds the same original spans; this bounded live check refuses
    // drift after cold boot. No guest memory is modified by this predicate.
    constexpr unsigned spans[][3] = {
        {0x127a88, 0x34, 0x129902c6}, {0x127abc, 0xd1c, 0x24e95b9d},
        {0x128f2c, 0x110, 0x45e4394c}, {0x1af380, 0x6c, 0x63fc564b},
        {0x1b5034, 0x28c, 0x24710ec4},
    };
    for (const auto &span : spans) {
        unsigned hash = 2166136261u;
        for (unsigned i = 0; i < span[1]; ++i)
            hash = (hash ^ PS2_RAM[span[0] + i]) * 16777619u;
        if (hash != span[2]) return source_visible;
    }
    std::int32_t xmin=65535,xmax=0;
    for (unsigned i = 0; i < count; ++i) {
        const auto vertex = sp + 128 + i * 16;
        const auto x = ld32(vertex), y = ld32(vertex + 4);
        if (x > 65535 || y > 65535 || (ld32(vertex + 12) & 0x80000000u))
            return source_visible;
        xmin=std::min(xmin,static_cast<std::int32_t>(x));
        xmax=std::max(xmax,static_cast<std::int32_t>(x));
    }
    const bool visible=at1_scene_visibility::horizontal(xmin,xmax,true);
    if(visible && !source_visible)++frame_scene_;
    return visible;
}

namespace {
bool match_model_source(unsigned address, unsigned size, unsigned expected) noexcept {
    unsigned hash = 2166136261u;
    for (unsigned i = 0; i < size; ++i) hash = (hash ^ PS2_RAM[address + i]) * 16777619u;
    return hash == expected;
}

bool model_ready(unsigned object, unsigned type) noexcept {
    if (object < 0x100000 || (object & 15) || object > kRamSize - 608 ||
        ld32(object + 88) != type ||
        ld32(object + 596) != 1 || !ld32(object + 512) || ld32(object + 96) ||
        ld32(object + 288) || ld32(object + 304) || ld32(object + 568) ||
        !(ld32(object + 520) & 0x80000000u) || ld32(object + 592)) return false;
    const auto material = ld32(object + 44);
    return material <= 10 && material != 7 && material != 8 && material != 10;
}

bool finite_model_float(std::uint32_t value) noexcept {
    return (value & 0x7f800000u) != 0x7f800000u;
}

bool completed_model_projection(const Cpu &c, unsigned continuation) noexcept {
    return c.pc == continuation && c.r[31].w[0] == continuation &&
        c.r[2].d[0] <= 1 && c.r[13].d[0] == 2 && c.r[11].d[0] <= 2;
}

bool completed_model_reject(const Cpu &c, unsigned continuation) noexcept {
    return completed_model_projection(c,continuation) && c.r[2].d[0] == 1 && c.r[11].d[0] < 2;
}

at1_scene_visibility::Decision model_aperture(const Cpu &c, unsigned object, unsigned continuation) noexcept {
    using at1_scene_visibility::Decision;
    const auto sp = c.r[29].w[0];
    if (sp < 0x100000 + 208 || (sp & 15) || sp > kRamSize - 16) return Decision::unavailable;
    const auto local = sp - 208;
    if (ld32(local + 192) != continuation || ld32(local + 160) != c.r[16].w[0] ||
        c.r[7].w[0] != local + 128 || c.r[9].w[0] != 0x592da0 || c.r[10].w[0] != 0x592da0)
        return Decision::unavailable;
    // A completed axis loop is distinct from the all-far/all-behind exits.
    // Custom clip records and billboard matrices retain their original path.
    constexpr std::uint32_t viewport[8] = {27648,29184,1,0,37888,36352,65000,0};
    if (std::memcmp(PS2_RAM + 0x592da0, viewport, sizeof viewport) ||
        !match_model_source(0x14f4bc,0x308,0x4443d8d3) ||
        !match_model_source(0x151898,0x1a4,0xb868a1b5)) return Decision::unavailable;
    for (const auto address : {0xc26930u, object + 320})
        for (unsigned i = 0; i < 16; ++i)
            if (!finite_model_float(ld32(address + 4 * i))) return Decision::unavailable;
    for (unsigned i = 0; i < 32; ++i)
        if (!finite_model_float(ld32(object + 144 + 4 * i))) return Decision::unavailable;
    const auto far = ld32(0xc26870 + 456);
    if (!finite_model_float(far) || (far & 0x80000000u) || !(far & 0x7fffffff)) return Decision::unavailable;
    std::array<std::int32_t,4> minimum{}, maximum{};
    bool before_far = false;
    for (unsigned i = 0; i < 8; ++i) {
        const auto vertex = local + 16 * i;
        const auto x = ld32(vertex), y = ld32(vertex + 4), w = ld32(vertex + 12);
        if (x > 65535 || y > 65535 || !w || (w & 0x80000000u)) return Decision::unavailable;
        before_far |= fp::key(fp::cvt_s_w(w)) <= fp::key(far);
        for (unsigned lane = 0; lane < 4; ++lane) {
            const auto value = std::bit_cast<std::int32_t>(ld32(vertex + 4 * lane));
            if (!i) minimum[lane] = maximum[lane] = value;
            else { minimum[lane] = std::min(minimum[lane], value); maximum[lane] = std::max(maximum[lane], value); }
        }
    }
    if (!before_far || std::memcmp(PS2_RAM + local + 128, minimum.data(), 16) ||
        std::memcmp(PS2_RAM + local + 144, maximum.data(), 16)) return Decision::unavailable;
    const auto intersects = [](std::int64_t lo, std::int64_t hi, std::int64_t first, std::int64_t last) {
        if (lo < first) return first < hi;
        if (last < hi) return lo < last;
        return true;
    };
    const unsigned axes = unsigned(intersects(minimum[0],maximum[0],viewport[0],viewport[4])) +
                          unsigned(intersects(minimum[1],maximum[1],viewport[1],viewport[5]));
    if (axes != c.r[11].d[0]) return Decision::unavailable;
    return at1_scene_visibility::Bounds{minimum[0],maximum[0],minimum[1],maximum[1]}.early_decision();
}

bool model_packet_capacity(unsigned object, unsigned list, unsigned count, unsigned sp,
                           unsigned sorted_entries = 0) noexcept {
    for (const auto &span : ::at1::model_visibility::detail::source_spans)
        if (!match_model_source(span.begin, span.size, span.fnv)) return false;
    return ::at1::model_visibility::render_graph({PS2_RAM,kRamSize},object,list,count,sp,sorted_entries);
}
constexpr unsigned sorted_stack_size = 32896;
constexpr unsigned sorted_parent_return = 0x150084;
} // namespace

bool Patch::native_model_visible(const Cpu &c, std::uint32_t continuation) noexcept {
    const bool source_visible=c.r[2].d[0]==0;
    if (!compose_ui() || continuation != 0x14fcec || !completed_model_projection(c,continuation))
        return source_visible;
    const auto sp = c.r[29].w[0], object = c.r[16].w[0];
    if (sp < 0x100000 + 208 || (sp & 15) || sp > kRamSize - 16) return source_visible;
    const auto list = c.r[17].w[0], count = c.r[18].w[0];
    const auto index = ld32(sp), parent = ld32(sp + 8);
    if (!count || count > 4096 || index >= count || list < 0x100000 ||
        (list & 3) || list > kRamSize - 4 * count || ld32(list + 4 * index) != object ||
        (parent != 0x14ff18 && parent != 0x150018)) return source_visible;
    if (!model_ready(object, parent == 0x14ff18 ? 5u : 0u) ||
        !match_model_source(0x14fccc,0x60,0x826fe48a) ||
        !match_model_source(0x14fe1c,0x29c,0x1d83ab9c)) return source_visible;
    const auto aperture=model_aperture(c,object,continuation);
    const bool visible=!at1_scene_visibility::reject(aperture,!source_visible);
    if (visible==source_visible) return visible;
    // The full bounded render graph is necessary only to alter the original
    // decision; unknown callbacks and unsafe allocators retain that decision.
    if (!model_packet_capacity(object,list,count,sp)) return source_visible;
    if (visible) ++frame_scene_;
    return visible;
}

void Patch::begin_sorted_models(const Cpu &c) noexcept {
    sorted_models_ = {};
    if (!compose_ui() || c.pc != 0x150118 || c.r[31].w[0] != 0x150118) return;
    const auto sp = c.r[29].w[0], list = c.r[18].w[0], count = c.r[19].w[0], entries = c.r[23].w[0];
    if (!count || count > sorted_candidates_.size() || c.r[19].d[0] != count ||
        sp < 0x100000 + 208 || (sp & 15) || sp > kRamSize - sorted_stack_size ||
        ld32(sp + sorted_stack_size - 8) != sorted_parent_return ||
        list < 0x100000 || (list & 3) || list > kRamSize - 4 * count ||
        entries < 0x100000 || (entries & 15) || entries > kRamSize - 8 * count ||
        !match_model_source(0x1500b8,0x530,0x211e688c) ||
        !match_model_source(0x12ec28,0x74,0xc1c955f5) ||
        !match_model_source(0x14fe1c,0x29c,0x1d83ab9c)) return;
    std::fill_n(sorted_candidates_.begin(), count, SortedModel{});
    sorted_models_ = {&c, sp, list, count, entries, false};
}

bool Patch::owns_sorted_models(const Cpu &c) const noexcept {
    return compose_ui() && sorted_models_.cpu == &c &&
        c.r[29].w[0] == sorted_models_.stack && c.r[18].w[0] == sorted_models_.list &&
        c.r[23].w[0] == sorted_models_.entries;
}

void Patch::observe_sorted_model(const Cpu &c) noexcept {
    if (!completed_model_reject(c,0x150194) || !owns_sorted_models(c)) return;
    const auto index = c.r[17].w[0];
    if (index >= sorted_models_.count) return;
    const auto slot = sorted_models_.list + 4 * index;
    const auto object = ld32(slot);
    if (c.r[16].w[0] != slot || !model_ready(object,3) ||
        model_aperture(c,object,0x150194)!=at1_scene_visibility::Decision::visible) return;

    // Evaluate the W lane of the original sort transform with the same
    // PS2 arithmetic as the VU helpers, preserving registers and object data.
    auto depth = fp::mul(c.vu0.vf[16].w[3], ld32(object + 144));
    for (unsigned axis = 1; axis < 4; ++axis)
        depth = fp::add(depth, fp::mul(c.vu0.vf[16 + axis].w[3], ld32(object + 144 + 4 * axis)));
    if (depth && !(depth & 0x80000000u) && finite_model_float(depth))
        sorted_candidates_[index] = {object, depth};
}

void Patch::seal_sorted_models(const Cpu &c) noexcept {
    if (owns_sorted_models(c)) sorted_models_.source_depths = c.r[21].d[0] == 1;
}

std::uint32_t Patch::sorted_model_depth(const Cpu &c) const noexcept {
    if (!owns_sorted_models(c) || !sorted_models_.source_depths) return 0;
    const auto index = c.r[17].w[0];
    if (index >= sorted_models_.count) return 0;
    const auto &candidate = sorted_candidates_[index];
    const auto object = c.r[14].w[0];
    return candidate.object == object && c.r[15].d[0] == 1 &&
        ld32(sorted_models_.list + 4 * index) == object ? candidate.depth : 0;
}

bool Patch::draw_sorted_model(const Cpu &c) noexcept {
    if (!owns_sorted_models(c) || c.r[21].d[0] != 1) return false;
    const auto ordinal = c.r[15].w[0] & ~sorted_model_tag;
    if (!ordinal || ordinal > sorted_models_.count ||
        c.r[16].w[0] != sorted_models_.entries + 8 * (ordinal - 1)) return false;
    const auto &candidate = sorted_candidates_[ordinal - 1];
    const auto object = ld32(sorted_models_.list + 4 * (ordinal - 1));
    // Join only an already-open type 2/3 batch with the current source
    // material. An extra draw must not change the manager's material cache.
    if (!candidate.depth || object != candidate.object || !model_ready(object,3) ||
        ld32(object + 108) != 1 || c.r[20].d[0] != ld32(object + 308) ||
        c.r[20].d[0] != ld32(object + 44) ||
        !match_model_source(0x1500b8,0x530,0x211e688c) ||
        !model_packet_capacity(object,sorted_models_.list,sorted_models_.count,
                               sorted_models_.stack,sorted_models_.entries)) return false;
    ++frame_scene_;
    return true;
}

bool Patch::begin_frame(std::uint64_t id) noexcept {
    if (deferred_clip.owner == this) deferred_clip.owner = nullptr;
    active_frame_ = frame_ui_ = frame_movies_ = frame_scene_ = 0;
    sorted_models_ = {};
    begin_party_capture(0);
    begin_shop_capture(0);
    begin_list_capture();
    begin_category_capture();
    if (!enabled_ || !id || id <= last_frame_) return false;
    last_frame_ = active_frame_ = id;
    return true;
}

FramePresentation Patch::finish_frame(std::uint64_t id) noexcept {
    if (deferred_clip.owner == this) deferred_clip.owner = nullptr;
    sorted_models_ = {};
    if (!active_frame_ || id != active_frame_) {
        active_frame_ = 0; // an invalid seal cannot leak an old movie tag
        return {};
    }
    const auto aspect = frame_movies_ ? (frame_ui_ ? DisplayAspect::unsupported_mixed : DisplayAspect::native_4_3)
                                     : DisplayAspect::hor_plus_16_9;
    FramePresentation result{id, aspect, frame_ui_, frame_movies_, frame_scene_};
    active_frame_ = 0;
    return result;
}

namespace {
// GS X = (native_x + 1728)*16. Native centre 320 therefore maps to 32768.
// floor((3*X+32768)/4) == bias + (80 + .75*native_x)*16.
// Both endpoints are transformed, including their subpixel residue. All upper
// 48 bits (Y/Z) and all separately emitted UV/colour/PRIM words stay identical.
std::uint64_t centered_xyz(std::uint64_t xyz) noexcept {
    return ::at1::ui_coordinates::source::wide_gs_xyz(xyz);
}
}

std::uint64_t Patch::panel_xyz(std::uint32_t sprite, std::uint64_t xyz) noexcept {
    // Exact style-0 template 4177b0: body/fill, three-piece name frame,
    // pre-rendered name images (165 records, terminator at 410c64), and tails.
    // 119060 -> 1163b0 -> 116588 selects these resources BEFORE the existing
    // final-XYZ seams. Type 25's 123bd8 uses both unscaled caps and scaled fill;
    // admit the actual records, not just each descriptor's first sprite.
    // Main-menu template 417c30 also uses type 25: three cap/fill/cap
    // groups must follow its type-15 text (13233c -> 131c2c). Restrict to
    // these nine records; adjacent atlas entries are intentionally excluded.
    // This is NOT a texture-ID, screen-position or global GS-sprite heuristic.
    const auto records = [sprite](std::uint32_t first, std::uint32_t last) {
        return sprite >= first && sprite <= last && (sprite-first)%20 == 0;
    };
    const bool selected = records(0x410dd0, 0x410e84) || // nine-patch + fill
                          records(0x410d80, 0x410da8) || // name-frame caps/fill
                          records(0x40ff80, 0x410c50) || // native name images
                          records(0x410d2c, 0x410d54) || // ordinary tails
                          records(0x412220, 0x412248) || // menu third layer
                          records(0x412270, 0x412298) || // menu normal caps/fill
                          records(0x4122c0, 0x4122e8);   // menu selected caps/fill
    if (!selected || !compose_ui()) return xyz;
    ++frame_ui_;
    return centered_xyz(xyz);
}

namespace {
// Descriptor records, not texture IDs: shared atlases also serve other UI.
bool list_descriptor(std::uint32_t record, unsigned type) noexcept {
    if (type==20)
        return (::at1::inventory_quantity::primary_descriptor(record) ||
                (record>=0x41f220u && (record-0x41f220u)%(5*48)==0 &&
                 (record-0x41f220u)/(5*48)<10)) && ld16(record+12)==type;
    for (unsigned mode : {3u,4u}) {
        const auto base=mode==3?0x4207b0u:0x41f070u;
        const auto stride=mode==3?4u:5u;
        for (unsigned row=0;row<10;++row) {
            const auto first=base+(type==0?8u:7u)*48+row*stride*48;
            if (record!=first) continue;
            return ld16(record+12)==type;
        }
    }
    return false;
}
bool stack_fits(std::uint32_t sp, unsigned bytes) noexcept {
    return sp && !(sp&15) && sp<=kRamSize-bytes;
}

bool dialogue_advance_sprite(std::uint32_t sp, std::uint32_t sprite) noexcept {
    constexpr std::uint32_t descriptor=0x417990, atlas=0x410f90;
    constexpr unsigned frames=6, stride=20;
    if (sprite<atlas || sprite>=atlas+frames*stride || (sprite-atlas)%stride) return false;
    // Dialogue's 13e938 -> 1430e0 -> 119060 -> 1163b0 -> 116588 -> 118250
    // (type 30) -> 114a28 -> 1147e8. 1430e0 also has non-dialogue callers.
    // Match its dialogue return and the original descriptor, not TEX0 or X/Y.
    return stack_fits(sp,2388) && ld32(sp+48)==0x114a70 && ld32(sp+80)==0x118290 &&
        ld32(sp+40)==descriptor && ld32(sp+2312)==0x1163f4 &&
        ld32(sp+2352)==0x11907c && ld32(sp+2368)==0x143110 && ld32(sp+2384)==0x13e940 &&
        ld32(descriptor)==atlas && ld16(descriptor+8)==0 && ld16(descriptor+12)==30 &&
        ld32(descriptor+32)==(sprite-atlas)/stride;
}

std::uint64_t right_anchored_xyz(std::uint64_t xyz) noexcept {
    // Scale width AND distance from the right viewport edge by 3/4 before
    // the wide blit. Anchor at guest X=640, not centre 320 or the quad edge.
    return (xyz & ~std::uint64_t(0xffff)) | at1_encounter_gauge::wide_x(std::uint32_t(xyz&0xffff));
}

bool encounter_gauge_sprite(std::uint32_t sp, std::uint32_t descriptor,
                            std::uint32_t sprite) noexcept {
    using namespace at1_encounter_gauge;
    // AT_ENCOUNT: black backing, live fill, overlaid frame. The retail draw
    // changes the fill's U/width/X in place, so do not pin those fields.
    if (!((descriptor==kList && sprite==0x415c4c) ||
          (descriptor==kFillDescriptor && sprite==kFillSprite) ||
          (descriptor==kList+96 && sprite==0x415c38))) return false;
    // Beyond the immediate type-0 frames: 116588 (2224), 1163b0 (48),
    // 119060 (16); only the call at 1cae50 in the retail encounter draw.
    return stack_fits(sp,2384) && ld32(sp+2312)==0x1163f4 &&
        ld32(sp+2352)==0x11907c && ld32(sp+2368)==kDrawReturn &&
        ld32(descriptor)==sprite && ld16(descriptor+8)==0 && ld16(descriptor+12)==0;
}

bool title_sprite(std::uint32_t sp, std::uint32_t record, std::uint32_t sprite) noexcept {
    // Only the retail title's type-0 sprites. The shared builder also draws
    // in-game UI; a texture bank, sprite address or screen position alone is
    // not sufficient. The two immediate caller RAs are checked by the caller.
    if (sprite<0x415c88 || sprite>0x415e40 || !stack_fits(sp,2376) ||
        ld32(sp+2312)!=0x1163f4 || ld32(sp+2352)!=0x11907c) return false;
    const auto in_list=[record](std::uint32_t start, unsigned count) {
        return record>=start && record-start<count*48 && (record-start)%48==0;
    };

    // 119060 -> 1163b0 -> 116588 -> 118b58 -> 114a28 -> 1147e8.
    // The first two routes are the complementary five-tile title layers,
    // submitted directly by the root draw and by its child-background draw.
    std::uint32_t atlas=0;
    unsigned count=1;
    switch (ld32(sp+2368)) {
    case 0x2d3540: case 0x2d3730:
        if (in_list(0x42d710,5)) atlas=0x415df0+(record-0x42d710)/48*20;
        break;
    case 0x2d3560: case 0x2d3750:
        if (in_list(0x42d5f0,5)) atlas=0x415d78+(record-0x42d5f0)/48*20;
        break;
    case 0x11e4e8: // Widget draw -> same list and final sprite builder.
        if (!stack_fits(sp,2440) || ld32(sp+2400)!=0x11e430) return false;
        switch (ld32(sp+2432)) {
        case 0x2d3574: case 0x2d3764: // Single title decoration
            if (record==0x42db60) atlas=0x415c9c;
            break;
        case 0x2d3580: case 0x2d3770: // Press Start
            if (in_list(0x42d830,3)) atlas=record==0x42d830?0x415cb0:0x415c88;
            break;
        case 0x2d358c: case 0x2d377c: // Dynamic menu label + selection marks
            if (in_list(0x42d8f0,12)) {
                const bool label=(record-0x42d8f0)%144==0;
                atlas=label?0x415cc4:0x415c88;
                count=label?8:1;
            }
            break;
        }
        break;
    }
    if (!atlas || ld16(record+12)!=0 || ld32(record)!=atlas) return false;
    const unsigned index=ld16(record+8);
    return index<count && sprite==atlas+index*20;
}
}

std::uint64_t Patch::panel_xyz(const Cpu &c, std::uint32_t sprite, std::uint64_t xyz) noexcept {
    // 118b58 (type 0) -> 114a28 (32-byte wrapper) -> 1147e8 (64).
    // The wrapper leaves s5/r21 intact; its saved value is the descriptor.
    const auto records=[sprite](std::uint32_t a,std::uint32_t b) {
        return sprite>=a && sprite<=b && (sprite-a)%20==0;
    };
    // Only the new source-bound packet wrappers admit these families. Old
    // generated units keep their former behavior rather than a half-upgrade.
    const bool decoration=records(0x411020,0x4110d4) ||
        records(0x411480,0x4114a8) || records(0x4114d0,0x4114f8) ||
        records(0x411520,0x411548) || records(0x411890,0x4118b8) ||
        records(0x4118e0,0x411908) || sprite==0x41207c;
    if (decoration) {
        const auto result=text_xyz(xyz);
        if (compose_ui()) {
            for (unsigned style=0;style<3;++style) {
                const auto base=0x411480u+style*80;
                if (sprite<base || sprite>base+40 || (sprite-base)%20) continue;
                auto &pair=list_endpoints_[style*3+(sprite-base)/20];
                pair.first=pair.second;pair.second=std::uint32_t(result);
                pair.count=std::min(pair.count+1,2u);
            }
        }
        return result;
    }
    const auto sp=c.r[29].w[0];
    if (compose_ui() && dialogue_advance_sprite(sp,sprite)) {
        ++frame_ui_;
        return right_anchored_xyz(xyz);
    }
    if (compose_ui() && stack_fits(sp,96) && ld32(sp+48)==0x114a70 &&
        ld32(sp+80)==0x118b90) {
        const auto descriptor=ld32(sp+40);
        if (encounter_gauge_sprite(sp,descriptor,sprite)) {
            ++frame_ui_;
            return right_anchored_xyz(xyz);
        }
        // Preserve the authored 4:3 title inside the wide viewport without
        // changing the whole frame's DAR, guest layout, or click mapping.
        if (title_sprite(sp,descriptor,sprite)) return text_xyz(xyz);
        if (list_descriptor(descriptor,0)) {
            const auto index=static_cast<std::int16_t>(ld16(descriptor+8));
            const auto expected=std::int64_t(ld32(descriptor))+std::int64_t(index)*20;
            if (expected>0 && expected<=kRamSize-20 && sprite==expected) return text_xyz(xyz);
        }
    }
    return panel_xyz(sprite,xyz); // unchanged source-bound decoration families
}

namespace {
bool category_descriptor(std::uint32_t descriptor, unsigned type) noexcept {
    if (descriptor<0x421260 || descriptor>=0x421260+35*48 ||
        (descriptor-0x421260)%48 || ld16(descriptor+12)!=type) return false;
    const auto i=(descriptor-0x421260)/48;
    if (type==0) return i<20 ? i%5==2 || i%5==4 :
        i<32 ? (i-20)%3<2 : i<34;
    if (type==11) return i<20 && i%5<2;
    if (type==25) return i<20 ? i%5==3 : i<32 && (i-20)%3==2;
    return type==3 && i==34;
}
bool category_arrow_call(const Cpu &c) noexcept {
    const auto sp=c.r[29].w[0];
    // 1167e4 -> 114788(32) -> 114764(16) -> 113e98(128).
    return stack_fits(sp,176) && ld32(sp+88)==0x11477c &&
        ld32(sp+128)==0x1147c8 && ld32(sp+160)==0x1167ec &&
        ld32(sp+56)==0x4218c0 && category_descriptor(0x4218c0,3) &&
        ld32(0x4218c0)==0x412454 && ld16(0x4218c8)==0;
}
}

std::uint64_t Patch::category_panel_xyz(const Cpu &c, std::uint32_t sprite,
                                      std::uint64_t xyz) noexcept {
    const auto sp=c.r[29].w[0];
    if (compose_ui()) {
        if (stack_fits(sp,96) && ld32(sp+48)==0x114a70 && ld32(sp+80)==0x118b90) {
            const auto d=ld32(sp+40);
            if (category_descriptor(d,0)) {
                const auto expected=std::int64_t(ld32(d))+std::int64_t(static_cast<std::int16_t>(ld16(d+8)))*20;
                if (expected>0 && expected<=kRamSize-20 && sprite==expected) return text_xyz(xyz);
            }
        }
        // Type25's saved descriptor survives the strip's 80-byte frame and
        // 64-byte cap or 80-byte fill leaf. Type11 adds a 32-byte wrapper;
        // its nine-patch frame is 224 bytes;
        // tiled packets are written directly in that frame (no leaf).
        const auto family=[&](unsigned bytes,unsigned desc,unsigned ra,unsigned caller,unsigned type,unsigned count) {
            if (!stack_fits(sp,bytes) || ld32(sp+ra)!=caller) return false;
            const auto d=ld32(sp+desc);
            if (!category_descriptor(d,type)) return false;
            const auto base=ld32(d);
            return sprite>=base && sprite-base<count*20 && (sprite-base)%20==0;
        };
        if (family(144,104,136,0x117e68,25,3) ||
            family(160,120,152,0x117e68,25,3)) {
            const auto result=text_xyz(xyz);
            if (sprite>=0x413318 && sprite<=0x413340 && (sprite-0x413318)%20==0) {
                auto &pair=category_endpoints_[(sprite-0x413318)/20];
                pair.first=pair.second;pair.second=std::uint32_t(result);
                pair.count=std::min(pair.count+1,3u);
            }
            return result;
        }
        if (family(320,280,312,0x11715c,11,10) ||
            family(336,296,328,0x11715c,11,10) ||
            family(224,184,216,0x11715c,11,10)) return text_xyz(xyz);
    }
    return panel_xyz(c,sprite,xyz);
}

std::uint64_t Patch::category_arrow_xyz(const Cpu &c,std::uint64_t xyz) noexcept {
    return compose_ui() && category_arrow_call(c) ? text_xyz(xyz) : xyz;
}
void Patch::category_arrow_quad(const Cpu &c) noexcept {
    const auto packet=c.r[18].w[0];
    if (!compose_ui() || !category_arrow_call(c) || !packet ||
        (packet&15) || packet>kRamSize-176) return;
    // The native renderer projects the original quad. Retain only source
    // activity/layout evidence here; never write into the completed packet.
    for (unsigned offset:{64u,96u,128u,160u})
        (void)text_xyz(ld32(packet+offset));
}

void Patch::begin_category_capture() noexcept { category_endpoints_={}; }

bool Patch::consume_category_row(std::uint32_t x,std::uint32_t y,
                                 std::uint32_t width) noexcept {
    const auto captured=category_endpoints_;
    begin_category_capture();
    constexpr std::uint32_t atlas=0x413318,height=46*16;
    if (!compose_ui() || (width!=42*16 && width!=14*16) ||
        x>65535-width || y>65535-height) return false;
    const auto left=std::uint32_t(ld16(atlas+10))*16;
    const auto right=std::uint32_t(ld16(atlas+50))*16;
    if (!left || !right || left+right>=width ||
        std::uint32_t(ld16(atlas+12))*16!=height ||
        std::uint32_t(ld16(atlas+32))*16!=height ||
        std::uint32_t(ld16(atlas+52))*16!=height) return false;
    const std::uint32_t starts[]{x,x+left,x+width-right};
    const std::uint32_t ends[]{x+left,x+width-right,x+width};
    for (unsigned part=0;part<3;++part) {
        const auto &pair=captured[part];
        if (pair.count!=2 || pair.first!=std::uint32_t(centered_xyz((std::uint64_t(y)<<16)|starts[part])) ||
            pair.second!=std::uint32_t(centered_xyz((std::uint64_t(y+height)<<16)|ends[part]))) return false;
    }
    return true;
}

namespace {
// Mode5 Shop preview UI only. The separate type1 object renderer is unchanged;
// its per-draw projection and clipping require their own source proof.
bool shop_preview_descriptor(std::uint32_t sp,std::uint32_t d,unsigned type) noexcept {
    constexpr unsigned base=0x41d8d0;
    if(!stack_fits(sp,2336)||d<base||d>=base+19*48||(d-base)%48 ||
       ld32(sp+2216)!=0x1163f4 || ld32(sp+2256)!=0x31dce0)return false;
    const auto preview=ld32(sp+2232),owner=ld32(sp+2272);
    if(!stack_fits(owner,73584)||preview!=owner+70768 || ld32(owner+8)!=owner ||
       ld32(owner+24)!=0x2dbba8 || (ld16(owner)!=3 && ld16(owner)!=10) ||
       ld16(owner+2)!=ld16(owner) || ld32(sp+2296)!=(ld16(owner)==3?0x2dbc28u:0x2dbc4cu) ||
       ld16(preview+106)!=5 || ld32(preview+2576)!=base || !ld8(preview+40))return false;
    constexpr unsigned types[]={14,5,5,5,5,0,20,20,0,15,5,5,15,0,0,0,0,0,0};
    constexpr unsigned resources[]={0x411020,0x41207c,0x41207c,0x41207c,0x41207c,
        0x411e70,0x40ce90,0x40ce90,0x411e48,0xc265b0,0x41207c,0x41207c,
        0xc265b0,0x4138e4,0x4138f8,0x41390c,0x413920,0x413934,0x413808};
    for(unsigned i=0;i<19;++i)
        if(ld32(base+i*48+12)!=types[i] || ld32(base+i*48)!=resources[i])return false;
    return !ld32(base+19*48) && ld32(base+16)==196 && ld32(base+20)==174 && ld32(d+12)==type;
}
// Shop footer is a full-width strip: its background stays full width, while
// its text and numeric contents use the same centred UI coordinate space.
bool shop_footer_descriptor(std::uint32_t sp,std::uint32_t d) noexcept {
    constexpr unsigned base=0x418500;
    if(!stack_fits(sp,2496)||d<base+3*48||d>=base+7*48||(d-base)%48 ||
       ld32(sp+2216)!=0x1163f4 || ld32(sp+2256)!=0x11907c)return false;
    // Original119060 frame16; optional13d02c animation frame64.
    unsigned render=sp+2288;
    const auto caller=ld32(sp+2272);
    if(caller==0x13d0d0) {
        if(ld32(render+48)!=0x11e4c4)return false;
        render+=64;
    } else if(caller!=0x11e4e8)return false;
    if(ld32(render+16)!=0x11e430 || ld32(render+48)!=0x2c5678 ||
       ld32(render+80)!=0x2dbc6c)return false;
    const auto footer=ld32(render+32), owner=ld32(render+64);
    if(!stack_fits(owner,73584)||footer!=owner+73448 || ld32(owner+8)!=owner ||
       ld32(owner+24)!=0x2dbba8 || (ld16(owner)!=3 && ld16(owner)!=10) ||
       ld16(owner+2)!=ld16(owner) || ld32(footer)!=base ||
       ld32(footer+96)!=(caller==0x13d0d0?0u:1u) ||
       (ld32(footer+100)!=1 && !ld32(footer+104)))return false;
    constexpr unsigned types[]={5,15,15,20,20,20,20};
    for(unsigned i=0;i<7;++i)if(ld32(base+i*48+12)!=types[i])return false;
    return !ld32(base+7*48) && ld32(base)==0x4120a4 &&
           ld32(base+16)==640 && ld32(base+20)==44 &&
           ld32(d)==((d-base)/48==4?0x40cf94u:0x40ce90u);
}
// The complete Shop mode-5 list, not an atlas-wide exception. Source
// 142338 draws its prefix/rows through116420, but highlight tail through1163b0.
bool shop_descriptor(std::uint32_t sp,std::uint32_t d,unsigned type) noexcept {
    constexpr unsigned base=0x429510;
    if(!stack_fits(sp,2432)||d<base||d>=base+77*48||(d-base)%48)return false;
    const bool tail=ld32(sp+2216)==0x1163f4;
    const auto list_return=ld32(sp+(tail?2256:2280));
    const auto frame=sp+2224+(tail?48:64);
    if((tail && list_return!=0x1425fc) ||
       (!tail && (ld32(sp+2216)!=0x116480 ||
                  (list_return!=0x1425c8 && list_return!=0x142658 && list_return!=0x1426b8))) ||
       ld32(frame+64)!=0x14278c || ld32(frame+96)!=0x2e62e4)return false;
    const auto index=(d-base)/48;
    if((tail && index<71) || (!tail && ((list_return==0x1425c8 && index>=6) ||
       (list_return!=0x1425c8 && (index<6 || index>=71)))))return false;
    const auto g=ld32(sp+2232);
    if(g<0x100000+2224 || (g&15) || g>kRamSize-(73584-2224))return false;
    const auto owner=g-2224; const auto phase=ld16(owner);
    if((phase!=3 && phase!=10) || ld16(owner+2)!=phase || ld32(owner+8)!=owner ||
       ld32(owner+24)!=0x2dbba8 || ld32(frame+112)!=(phase==3?0x2dbc14u:0x2dbc58u) ||
       ld32(g)!=base || ld32(g+12)!=5 || ld32(g+16)!=6 || ld32(g+20)!=13 ||
       ld32(g+28)!=13 || ld32(g+32)!=5 || ld32(g+40)!=4 || ld32(g+44)!=72)return false;
    constexpr unsigned prefix[]{14,5,0,0,26,5};
    constexpr unsigned row[]{5,0,0,0,15,15,20,15,20,20,15,0,5};
    for(unsigned i=0;i<77;++i){
        const auto expected=i<6?prefix[i]:i<71?row[(i-6)%13]:i==71?5u:11u;
        if(ld16(base+i*48+12)!=expected)return false;
    }
    if(ld32(base+77*48)!=0 || ld32(base)!=0x411020 ||
       ld32(base+16)!=289 || ld32(base+20)!=310 || ld16(d+12)!=type)return false;
    return true;
}
// The card is copied into a live grid; static atlas IDs cannot identify its
// owner. Recover it from the original list wrapper, then authenticate the
// entire bounded Items-target call chain. Mode 5 has an extra animated overlay
// and deliberately does not qualify for this complete mode-0 composition.
bool target_card_descriptor(std::uint32_t sp,std::uint32_t d,unsigned type) noexcept {
    if (!stack_fits(sp,2560) || ld32(sp+2216)!=0x1163f4 ||
        ld32(sp+2256)!=0x2c09b8 || ld32(sp+2464)!=0x2c18f4 ||
        ld32(sp+2520)!=0x2c22d4 || ld32(sp+2544)!=0x327d34) return false;
    const auto card=ld32(sp+2232);
    if (!card || (card&15) || card>kRamSize-5360 || !ld8(card+13) ||
        ld16(card+104)!=0 || static_cast<std::int16_t>(ld16(card+112))<0 ||
        d<card+212 || d>=card+212+14*48 || (d-card-212)%48) return false;
    static constexpr unsigned types[]{14,0,15,0,21,0,0,42,20,0,20,0,20,0};
    // Refuse the whole new composition if the copied list no longer has the
    // complete reviewed set, rather than upgrade only whichever rows still fit.
    for (unsigned i=0;i<14;++i)
        if (ld16(card+212+i*48+12)!=types[i]) return false;
    if (ld32(card+212+14*48)!=0) return false;
    const auto index=(d-card-212)/48;
    return types[index]==type && ld16(d+12)==type &&
        ld32(card+212)==0x411020 && ld16(card+224)==14 &&
        ld32(card+228)==192 && ld32(card+232)==94;
}
}

std::uint64_t Patch::party_panel_xyz(const Cpu &c,std::uint32_t sprite,
                                   std::uint64_t xyz) noexcept {
    const auto sp=c.r[29].w[0];
    if (compose_ui() && at1_battle_hud::panel(sp,sprite)) { ++frame_ui_; return at1_battle_hud::right_xyz(xyz); }
    if(compose_ui()) {
        if(stack_fits(sp,2528) && ld32(sp+48)==0x114a70 && ld32(sp+80)==0x118b90) {
            const auto d=ld32(sp+40);
            if(shop_descriptor(sp+96,d,0) || shop_preview_descriptor(sp+96,d,0)) {
                const auto expected=std::int64_t(ld32(d))+
                    std::int64_t(static_cast<std::int16_t>(ld16(d+8)))*20;
                if(expected>0&&expected<=kRamSize-20&&sprite==expected)return text_xyz(xyz);
            }
        }
        unsigned shop_d=0,shop_owner=0;
        const auto highlight=[&](unsigned bytes,unsigned desc,unsigned ra) {
            if(!stack_fits(sp,bytes+2432)||ld32(sp+ra)!=0x11715c)return false;
            const auto d=ld32(sp+desc);
            if(!shop_descriptor(sp+bytes,d,11)||ld32(d)!=0x411570 ||
                sprite<0x411570||sprite>=0x411570+10*20||(sprite-0x411570)%20)return false;
            shop_d=d;shop_owner=ld32(sp+bytes+2232)-2224;return true;
        };
        if(highlight(320,280,312)||highlight(336,296,328)||highlight(224,184,216)) {
            const auto result=text_xyz(xyz);
            if(shop_owner_ && sprite<0x411570+9*20){
                if(shop_epoch_!=active_frame_ || shop_owner!=shop_owner_ ||
                   (shop_recording_&&shop_recording_!=shop_d))shop_failed_=true;
                shop_recording_=shop_d;
                auto &pair=shop_endpoints_[(sprite-0x411570)/20];
                pair.first=pair.second;pair.second=std::uint32_t(result);
                pair.count=std::min(pair.count+1,3u);
            }
            return result;
        }
    }
    // Type14 nine-patch caps/fills and the preceding shadow use distinct
    // original frames. All endpoints retain the dynamic card descriptor.
    unsigned descriptor=0,frame_sp=0;
    const auto family=[&](unsigned bytes,unsigned desc,unsigned ra,unsigned caller){
        if(!stack_fits(sp,bytes)||ld32(sp+ra)!=caller)return false;
        const auto d=ld32(sp+desc);
        if(!target_card_descriptor(sp+bytes,d,14))return false;
        descriptor=d;frame_sp=sp+bytes;return true;
    };
    if(compose_ui() && (family(320,280,312,0x11715c)||
        family(336,296,328,0x11715c)||family(224,184,216,0x11715c)||
        (stack_fits(sp,112)&&ld32(sp+64)==0x115928&&
         family(112,40,96,0x117140)))) {
        const auto card=ld32(frame_sp+2232);
        const auto result=category_panel_xyz(c,sprite,xyz);
        if(sprite>=0x411020&&sprite<=0x411020+9*20&&(sprite-0x411020)%20==0&&
           descriptor==card+212&&party_grid_&&card>=party_grid_+16&&
           (card-party_grid_-16)%5360==0&&(card-party_grid_-16)/5360<8){
            if(party_recording_&&party_recording_!=card)party_failed_=true;
            party_recording_=card;
            auto &pair=party_endpoints_[(sprite-0x411020)/20];
            pair.first=pair.second;pair.second=std::uint32_t(result);
            pair.count=std::min(pair.count+1,3u);
        }
        return result;
    }
    // Type 0 -> 114a28(32) -> 1147e8(64). Preserve all older families and
    // avoid double transforming the original frame/name decoration atlases.
    if (compose_ui() && stack_fits(sp,2656) && ld32(sp+48)==0x114a70 &&
        ld32(sp+80)==0x118b90) {
        const auto d=ld32(sp+40);
        if (target_card_descriptor(sp+96,d,0)) {
            const auto expected=std::int64_t(ld32(d))+
                std::int64_t(static_cast<std::int16_t>(ld16(d+8)))*20;
            if (expected>0 && expected<=kRamSize-20 && sprite==expected)
                return text_xyz(xyz);
        }
    }
    return category_panel_xyz(c,sprite,xyz);
}

std::uint64_t Patch::party_number_xyz(const Cpu &c,std::uint64_t xyz) noexcept {
    const auto sp=c.r[29].w[0];
    const bool wide=compose_ui();
    if (wide && at1_battle_hud::number(sp)) {
        ++frame_ui_;
        return at1_battle_hud::right_xyz(xyz);
    }
    if(compose_ui() && stack_fits(sp,4352+2432) && ld32(sp+4216)==0x119a88 &&
       ld32(sp+4224)==0x11a8f4 && ld32(sp+4296)==0x11ba08 &&
       ld32(sp+4336)==0x118248 && (shop_descriptor(sp+4352,ld32(sp+4280),20) ||
        shop_footer_descriptor(sp+4352,ld32(sp+4280)) ||
        shop_preview_descriptor(sp+4352,ld32(sp+4280),20)))return text_xyz(xyz);
    // Both right-aligned type20 and centred type21 retain the descriptor in
    // their 64-byte alignment wrapper's saved r21, not the string-valued r21
    // in the 4224-byte leaf. This does not admit other users of the font atlas.
    if (compose_ui() && stack_fits(sp,6912) && ld32(sp+4216)==0x119a88 &&
        ld32(sp+4336)==0x118248) {
        const auto d=ld32(sp+4280);
        const bool right=ld32(sp+4224)==0x11a8f4 && ld32(sp+4296)==0x11ba08;
        const bool center=ld32(sp+4224)==0x11a848 && ld32(sp+4296)==0x11ba30;
        if ((right && target_card_descriptor(sp+4352,d,20)) ||
            (center && target_card_descriptor(sp+4352,d,21))) return text_xyz(xyz);
    }
    return list_number_xyz(c,xyz);
}

std::uint64_t Patch::party_bar_xyz(const Cpu &c,std::uint64_t xyz) noexcept {
    const auto sp=c.r[29].w[0];
    if (compose_ui() && at1_battle_hud::bar(sp)) { ++frame_ui_; return at1_battle_hud::right_xyz(xyz); }
    // Full original mode-0 type42 ->124430(32)->124484(176)->10f6a4(48).
    // Both foreground and background strips are covered; only final X changes.
    if (!compose_ui() || !stack_fits(sp,2816) ||
        (ld32(sp+32)!=0x1246d8 && ld32(sp+32)!=0x12487c) ||
        ld32(sp+200)!=0x124458 || ld32(sp+240)!=0x118f84 ||
        !target_card_descriptor(sp+256,ld32(sp+168),42)) return xyz;
    return text_xyz(xyz);
}

namespace {
void hud_store(const Cpu &c,std::uint32_t address,std::uint64_t original,
               ::at1::hud_packets::Family family) noexcept {
    namespace hud=::at1::hud_packets;
    if(!hud::enabled.load(std::memory_order_acquire) ||
       address<kScratchpadBase || address>kScratchpadBase+kScratchpadSize-8 || (address&7))return;
    const auto frame=hud::source_frame();
    if(!frame)return;
    const auto actual=ld64(address);
    // The current producer stores the original source packet unchanged.
    // A legacy transformed endpoint cannot certify this native HUD source.
    if(actual!=original)return;
    hud::Vertex v;
    v.offset=address-kScratchpadBase;v.owner=c.r[29].w[0];v.family=family;
    v.original=original;v.actual=actual;v.frame=frame;
    v.display=::at1::window_ui::display();
    hud::stage(v);
}
}
namespace {
bool portrait_source_data(std::uint32_t at,unsigned size) noexcept {
    return !(at&3) && at>=0x410000 && at<=0x56e2a0-size;
}

unsigned portrait_list_count(std::uint32_t at) noexcept {
    // The original 1163B0 consumer advances by 48 bytes to a null sprite.
    for (unsigned i=0;i<64 && portrait_source_data(at,48);++i,at+=48) {
        const auto sprite=ld32(at);
        if (!sprite) return i;
        const auto kind=ld16(at+12);
        if (!portrait_source_data(sprite,20) || ld32(at+8) || (kind!=0 && kind!=3)) return 0;
    }
    return 0;
}

std::uint32_t portrait_slot_list(std::uint32_t slot,unsigned side) noexcept {
    const auto id=ld32(slot);
    if (id>=491 || !ld8(slot+4) || ld8(slot+5) || !ld32(slot+16) || ld16(slot+170)!=0xffff) return 0;
    return ld32(0x56e2a0u+16u*(3u*id+side));
}
}

void Patch::begin_portrait(const Cpu &c) noexcept {
    namespace hud=::at1::hud_packets;
    portrait_input_={};
    if (!compose_ui() || g_watch_on || !hud::enabled.load(std::memory_order_acquire)) return;
    const auto sp=c.r[29].w[0]; // before 1251C0's 96-byte frame allocation
    const auto side=c.r[5].d[0];
    if (c.r[31].d[0]!=0x125604 || c.r[6].d[0] || (side!=1 && side!=2) ||
        sp<96 || !stack_fits(sp-96,136)) return;
    const auto caller=ld64(sp);
    if (caller==0x125568) { // 1CF5F0 -> 125544 -> 1255F4; loop index r16
        if (ld64(sp+32)!=0x1cf5f8 || side!=c.r[16].d[0] ||
            ld32(0x1cf5f0)!=0x0c049551 || ld32(0x1cf5f4)!=0x02c0202d ||
            ld32(0x125560)!=0x0c04957d || ld32(0x125564)!=0x0200282d) return;
    } else if (caller==0x18bb64) { // 18BB5C -> 1255F4; loop index r17
        if (side!=c.r[17].d[0] || !match_model_source(0x18bb2c,0x54,0xf4108ad7u)) return;
    } else return;
    if (ld32(0x1251c0)!=0x27bdffa0 || ld32(0x1251c8)!=0xffb10018 ||
        ld32(0x1255fc)!=0x0c049470 || ld32(0x125600)!=0x0000302d ||
        ld32(0x125458)!=0x0c049595 || ld32(0x12550c)!=0x0c049595 ||
        ld32(0x125974)!=0x0c046418 || ld32(0x119074)!=0x0c0458ec ||
        ld32(0x1163ec)!=0x0c045962 || ld32(0x968110)!=0x118b58 || ld32(0x96811c)!=0x116710) return;
    const auto slot=0x573ee0u+unsigned(side)*256u;
    const auto portrait=portrait_slot_list(slot,unsigned(side));
    const auto stone=side==1?0x417420u:0x417510u;
    const auto portraits=portrait_list_count(portrait), stones=portrait_list_count(stone);
    if (!portraits || !stones || 2*(portraits+stones)>hud::capacity) return;
    const auto frame=hud::source_frame();
    const auto display=::at1::window_ui::display();
    if (!frame || !::at1::ui_coordinates::valid(display)) return;
    // Process lifetime; neither a recycled guest frame nor a transport reset
    // resets the EE-owned counter. Never mint an ID from a writer continuation.
    static std::uint64_t sequence=0;
    if (sequence==UINT64_MAX) return;
    portrait_input_={&c,++sequence,frame,hud::epoch.load(std::memory_order_acquire),display,
                    sp-96,std::uint32_t(caller),slot,portrait,stone,unsigned(side),portraits,stones};
}

void Patch::portrait_packet_store(const Cpu &c,unsigned kind) noexcept {
    const auto sp=c.r[29].w[0];
    const unsigned delta=kind==3?80:0;
    if (!portrait_input_.invocation || portrait_input_.cpu!=&c || (kind!=0 && kind!=3) ||
        !stack_fits(sp,2664+delta) || sp+delta+2528!=portrait_input_.owner) return;
    // Once a continuation of this invocation fails, no later writer can
    // restart or backfill it. In particular, ordinal zero is not a begin.
    if (!observe_portrait_part(c,kind,sp+delta)) portrait_input_={};
}

bool Patch::observe_portrait_part(const Cpu &c,unsigned kind,unsigned base) noexcept {
    namespace hud=::at1::hud_packets;
    auto &p=portrait_input_;
    const auto sp=c.r[29].w[0];
    const auto total=p.portraits+p.stones;
    if (g_watch_on || !hud::enabled.load(std::memory_order_acquire) ||
        p.epoch!=hud::epoch.load(std::memory_order_acquire) || p.next>=total) return false;
    if (kind==0 ? ld64(sp+48)!=0x114a70 || ld64(sp+80)!=0x118b90 ||
                   ld32(0x1149ac)!=0xfdae0030 || ld32(0x114a00)!=0xfdae0040 :
                  ld64(sp+88)!=0x11477c || ld64(sp+128)!=0x1147c8 || ld64(sp+160)!=0x1167ec ||
                   ld32(0x1146ec)!=0xfdaf0030 || ld32(0x11471c)!=0xfdaf0040) return false;
    const auto portrait_arm=p.next<p.portraits;
    if (ld64(base+2504)!=(portrait_arm?0x125460:0x125514) || ld64(base+2312)!=0x1163f4 ||
        ld64(base+2352)!=0x11907c || ld64(base+2368)!=0x12597c || ld64(base+2480)!=0 ||
        ld64(base+2616)!=0x125604 || ld64(base+2624)!=p.caller || ld64(base+2440)!=p.side ||
        (p.caller==0x125568 ? ld64(base+2656)!=0x1cf5f8 || ld64(base+2544)!=p.side :
                             ld64(base+2552)!=p.side) || portrait_slot_list(p.slot,p.side)!=p.portrait) return false;
    const auto list=portrait_arm?p.portrait:p.stone;
    const auto ordinal=portrait_arm?p.next:p.next-p.portraits;
    const auto desc=ld32(base+2240);
    if (ld64(base+2336)!=list || desc!=list+48*ordinal || ld32(desc+8) || ld16(desc+12)!=kind) return false;
    const auto sprite=kind==0?c.r[17].w[0]:ld32(sp+16);
    if (!portrait_source_data(sprite,20) || sprite!=ld32(desc) || ld32(sp+(kind==0?40:56))!=desc) return false;
    const auto packet=c.r[13].w[0];
    if (packet<kScratchpadBase || packet>kScratchpadBase+kScratchpadSize-80 ||
        (packet&15) || (packet&8191)>8192-80 ||
        ld64(packet)!=0x8400000000008001ull || ld64(packet+8)!=0xf5353160ull || ld64(packet+16)!=0x156) return false;
    const auto xy=[](std::uint32_t x,std::uint32_t y) {return (x&0xffffu)|(y<<16);};
    const auto first=ld64(packet+48), second=ld64(packet+64);
    const auto x=c.r[20].w[0],y=c.r[21].w[0];
    const auto add=[](std::uint16_t size) {return std::uint32_t(int(std::int16_t(size))*16);};
    if (kind==0 ? std::uint32_t(first)!=xy(x,y) || std::uint32_t(second)!=xy(x+add(ld16(sprite+10)),y+add(ld16(sprite+12))) || second!=c.r[14].d[0] :
                  std::uint32_t(first)!=xy(y<<4,c.r[22].w[0]<<4) || std::uint32_t(second)!=xy(ld32(sp)<<4,ld32(sp+4)<<4) || second!=c.r[15].d[0]) return false;
    // The two stores are in one authenticated basic block with no yield or
    // calls. Claim the whole packet's write revision only after the second.
    const auto stamp=scratch_revision::snapshot80(packet-kScratchpadBase);
    const auto position=p.next++;
    if (p.next!=total) return stage_portrait(p,position,stamp,first,second);
    // Withhold the last ticket until the original wrapper returns. Earlier
    // members may already have gone through DMA; no complete roster escapes
    // if an extra/malformed continuation is observed before return.
    p.last_packet=stamp;p.last_first=first;p.last_second=second;
    return true;
}

void Patch::finish_portrait(const Cpu &c) noexcept {
    namespace hud=::at1::hud_packets;
    const auto &p=portrait_input_;
    if (!p.invocation || p.cpu!=&c || c.r[29].w[0]!=p.owner+96) return;
    if (!g_watch_on && p.next==p.portraits+p.stones && c.r[31].d[0]==0x125604 &&
        ld32(0x125604)==0xdfbf0000 && ld64(p.owner+96)==p.caller &&
        p.epoch==hud::epoch.load(std::memory_order_acquire) &&
        !ld32(p.portrait+48*p.portraits) && !ld32(p.stone+48*p.stones))
        stage_portrait(p,p.next-1,p.last_packet,p.last_first,p.last_second);
    portrait_input_={};
}

bool Patch::stage_portrait(const PortraitInput &p,unsigned ordinal,scratch_revision::Snapshot stamp,
                           std::uint64_t first,std::uint64_t second) noexcept {
    namespace hud=::at1::hud_packets;
    hud::Vertex v{};
    v.offset=stamp.offset+48;
    v.owner=p.owner;
    v.family=p.side==1?hud::Family::portrait_left:hud::Family::portrait_right;
    v.reserved=2*(p.portraits+p.stones);
    v.frame=p.frame;v.epoch=p.epoch;v.display=p.display;
    v.portrait={p.invocation,std::uint16_t(ordinal),std::uint16_t(p.portraits)};
    v.original=v.actual=first;
    if (!hud::stage(v,stamp)) return false;
    v.offset+=16;
    v.original=v.actual=second;
    return hud::stage(v,stamp);
}
namespace {
constexpr unsigned encounter_texture=0xae08e0u;
constexpr std::uint64_t encounter_regs=0xf5353160ull;
constexpr std::uint64_t encounter_no_raster_regs=0xfd353160ull;
}

void Patch::bind_prepared_encounter(const Cpu &c,
    const at1_encounter_gauge::PreparedDraw *draw,bool synchronous) noexcept {
    namespace hud=::at1::hud_packets;
    encounter_input_={};
    encounter_window_={};
    const auto frame=hud::source_frame();
    const auto sp=c.r[29].w[0];
    namespace qa=::at1::encounter_hud_qa;
    const auto refuse=[&](const char *reason) {qa::refused(frame,sp,"bind",reason);};
    if(!encounter_native_bound_)return refuse("encounter_source_unbound");
    if(encounter_movie())return refuse("movie");
    if(!hud::enabled.load(std::memory_order_acquire))return refuse("hud_transport_disabled");
    if(!draw || (draw->count!=2 && draw->count!=3))return refuse("prepared_draw");
    if(!frame || !stack_fits(sp,16) || sp<2384 || c.r[5].w[0]!=at1_encounter_gauge::kList)
        return refuse("source_ticket_or_stack");
    encounter_input_={*draw,sp,frame,hud::epoch.load(std::memory_order_acquire)};

    // In the sole retail field wrapper, keep 119060 and all its material
    // bookkeeping. Admit only its resident non-allocating texture branch:
    // 1147e8 may otherwise upload/flush between individual tail stores.
    namespace win=::at1::window_ui;
    if(!synchronous)return refuse("call_depth");
    if(!win::available())return refuse("window_unavailable");
    if(c.budget<4096)return refuse("call_budget");
    if(!stack_fits(sp,48) || ld64(sp+40)!=0x199a7c ||
       ld32(0x199a74)!=0x0c072b49u || ld32(0x199a78)!=0x24a5dd10u ||
       ld32(at1_encounter_gauge::kList+3*48))return refuse("retail_wrapper_or_list_end");
    if(std::bit_cast<std::int32_t>(ld32(encounter_texture))<0 || ld16(encounter_texture+16)>1 ||
       ld16(encounter_texture+26)>512 || (ld16(encounter_texture+16) &&
       ld16(encounter_texture+304)!=ld16(encounter_texture+306)))return refuse("texture_not_resident");
    const auto ctx=c.r[18].w[0]; // original a0 after the retained JAL delay slot
    if(c.r[18].d[0]!=ctx || ctx<0x100000 || (ctx&15u) || ctx>kRamSize-104 ||
       ld32(ctx+80)!=1)return refuse("field_ui_context"); // ordinary field UI setup (11399C)
    const auto first=ld32(ctx), bank=ld32(ctx+4), used=ld32(ctx+48);
    const unsigned size=draw->count*80;
    if((bank!=kScratchpadBase && bank!=kScratchpadBase+8192) || first<bank || (first&15u) ||
       first>bank+8192-size || used>=512-size/16 || first-bank!=used*16)return refuse("scratch_reservation");
    const auto atlas=at1_encounter_hud::mounted_atlas();
    if(!atlas)return refuse("installed_atlas_missing");
    if(!at1_encounter_hud::prepare(*draw,*atlas,win::space(),frame,encounter_input_.epoch,
                                  encounter_window_.canvas))return refuse("authored_canvas");
    encounter_window_.canvas.authored_hud_base=true;
    encounter_window_.cpu=&c;encounter_window_.context=ctx;encounter_window_.first=first;
    encounter_window_.used=used;encounter_window_.count=0;
}

void Patch::finish_prepared_encounter(const Cpu &c) noexcept {
    namespace hud=::at1::hud_packets;
    namespace win=::at1::window_ui;
    auto pending=std::exchange(encounter_window_,{});
    const auto &input=encounter_input_;
    namespace qa=::at1::encounter_hud_qa;
    const auto refuse=[&](const char *reason,unsigned observed=0,unsigned expected=0) {
        qa::refused(input.frame,input.caller_stack,"finish",reason,observed,expected);
    };
    if(!pending.cpu)return; // bind/packet refusal was already recorded
    if(pending.cpu!=&c || c.pc!=at1_encounter_gauge::kDrawReturn ||
       c.r[29].w[0]!=input.caller_stack || c.r[31].d[0]!=at1_encounter_gauge::kDrawReturn)
        return refuse("return_owner");
    if(pending.count!=input.draw.count)return refuse("packet_count",pending.count,input.draw.count);
    if(input.frame!=hud::source_frame() || input.epoch!=hud::epoch.load(std::memory_order_acquire) ||
       !hud::enabled.load(std::memory_order_acquire) || g_watch_on || encounter_movie())return refuse("source_changed");
    if(ld32(pending.context)!=pending.first+80*pending.count ||
       ld32(pending.context+48)!=pending.used+5*pending.count)return refuse("scratch_cursor");
    if(pending.canvas.space.display!=win::display())return refuse("display_changed");
    for(unsigned i=0;i<pending.count;++i) {
        const auto &packet=pending.packets[i];
        if(!scratch_revision::matches(packet) ||
           ld64(kScratchpadBase+packet.offset+8)!=encounter_regs)return refuse("packet_changed",i+1);
    }
    try { if(!win::submit(pending.canvas))return refuse("window_submit"); }
    catch(const std::bad_alloc &) {return refuse("window_allocation");}

    // All state writes, TEX0/CLUT load, cursor and reservation remain at
    // their original positions. Change only the terminal XYZ2 to normal
    // GS XYZ3 (queue the same second vertex without rasterizing it).
    for(unsigned i=0;i<pending.count;++i)
        st64(kScratchpadBase+pending.packets[i].offset+8,encounter_no_raster_regs);
    if(qa::armed(input.frame)) {
        unsigned marked=0;
        for(unsigned i=0;i<pending.count;++i) {
            const auto stamp=scratch_revision::snapshot80(pending.packets[i].offset);
            hud::Vertex v{};
            v.owner=input.caller_stack;v.family=hud::Family::encounter_retired;v.reserved=i+1;
            v.frame=input.frame;v.epoch=input.epoch;v.display=pending.canvas.space.display;
            v.offset=stamp.offset+48;v.original=v.actual=ld64(kScratchpadBase+v.offset);
            const bool first=hud::stage(v,stamp);
            v.offset+=16;v.original=v.actual=ld64(kScratchpadBase+v.offset);
            if(hud::stage(v,stamp) && first)++marked;
        }
        qa::admitted(input.frame,input.epoch,input.caller_stack,pending.count,marked);
    }
}

bool Patch::prepared_encounter_xyz(std::uint32_t stack,std::uint32_t sprite,
                                  std::uint64_t &xyz) const noexcept {
    namespace hud=::at1::hud_packets;
    using namespace at1_encounter_gauge;
    const auto &input=encounter_input_;
    if(!input.frame || input.frame!=hud::source_frame() ||
       input.epoch!=hud::epoch.load(std::memory_order_acquire) ||
       input.caller_stack!=stack+2384u)return false;
    const auto desc=ld32(stack+40);
    if(desc==kFillDescriptor && input.draw.count!=3)return false;
    const unsigned index=desc==kList?0u:desc==kFillDescriptor?1u:input.draw.count-1;
    const auto &record=input.draw.sprites[index];
    if(std::memcmp(record.descriptor.data(),g_ram+desc,record.descriptor.size()) ||
       std::memcmp(record.sprite.data(),g_ram+sprite,record.sprite.size()))return false;

    // These authored backing/frame extents are checked by the private field
    // differential. Width of the live fill comes from the prepared sprite.
    const unsigned fill_width=unsigned(record.sprite[10])|(unsigned(record.sprite[11])<<8);
    const int x0=desc==kList?457:desc==kFillDescriptor?587-int(fill_width):436;
    const int x1=desc==kList+96?640:587;
    const int y0=desc==kList+96?334:399;
    const int y1=desc==kList+96?448:413;
    const auto point=[&](int x,int y)->std::optional<std::uint32_t> {
        const auto gx=(std::int64_t(input.draw.x)+kGsOriginX+x)*16;
        const auto gy=(std::int64_t(input.draw.y)+kGsOriginY+y)*16;
        if(gx<0 || gx>65535 || gy<0 || gy>65535)return {};
        return std::uint32_t(gx)|(std::uint32_t(gy)<<16);
    };
    const auto first=point(x0,y0), second=point(x1,y1);
    const auto actual=std::uint32_t(xyz);
    if(!first || !second || (actual!=*first && actual!=*second))return false;
    // Preserve retail Z. Source-derived XY is used only after exact validation
    // against today's packet while the original material/list call still runs.
    xyz=(xyz&0xffffffff00000000ull)|(actual==*first?*first:*second);
    return true;
}

const at1_encounter_gauge::PreparedSprite *Patch::encounter_type0_source(const Cpu &c) const noexcept {
    namespace hud=::at1::hud_packets;
    using namespace at1_encounter_gauge;
    const auto &input=encounter_input_;
    const auto sp=c.r[29].w[0], desc=c.r[21].w[0];
    if(!encounter_native_bound_ || encounter_movie() || g_watch_on || !input.frame || input.frame!=hud::source_frame() ||
       input.epoch!=hud::epoch.load(std::memory_order_acquire) || !stack_fits(sp,2288) ||
       (input.draw.count!=2 && input.draw.count!=3) ||
       input.caller_stack!=sp+2288 || ld64(sp+2216)!=0x1163f4 ||
       ld64(sp+2256)!=0x11907c || ld64(sp+2272)!=kDrawReturn ||
       (desc!=kList && desc!=kFillDescriptor && desc!=kList+96) ||
       (desc==kFillDescriptor && input.draw.count!=3))return nullptr;
    const unsigned index=desc==kList?0u:desc==kFillDescriptor?1u:input.draw.count-1;
    const auto &source=input.draw.sprites[index].descriptor;
    const auto half=[&](unsigned i){return unsigned(source[i])|(unsigned(source[i+1])<<8);};
    constexpr std::array sprites{0x415c4cu,kFillSprite,0x415c38u};
    const auto sprite=half(0)|(half(2)<<16);
    const auto expected=desc==kList?sprites[0]:desc==kFillDescriptor?sprites[1]:sprites[2];
    if(sprite!=expected || half(8) || half(12) ||
       std::memcmp(source.data(),g_ram+desc,source.size()) ||
       std::memcmp(input.draw.sprites[index].sprite.data(),g_ram+sprite,20))return nullptr;
    return &input.draw.sprites[index];
}

bool Patch::prepare_encounter_tint(Cpu &c) noexcept {
    const auto *sprite=encounter_type0_source(c);
    if(!sprite || !match_model_source(0x11660c,0x5c,0x5e744ab7u))return false;
    const auto &source=sprite->descriptor;
    const auto rgba=std::uint32_t(source[28]) | (std::uint32_t(source[29])<<8) |
                    (std::uint32_t(source[30])<<16) | (std::uint32_t(source[31])<<24);
    if(c.r[15].sd[0]!=std::int32_t(rgba))return false;
    // An all-zero descriptor tint leaves global RGBAQ and HI/LO unchanged.
    // Replicate the original low signed word of the signed alpha multiply
    // before division; upper GPR lanes remain untouched, including HI1/LO1.
    if(rgba) {
        mmi::mult(c,0,source[31],ld32(0xc265dc));
        const auto alpha=c.lo.sw[0];
        const auto tint=(std::uint64_t(std::int64_t(alpha/128))<<24) | (rgba&0xffffffu);
        c.r[12].d[0]=tint;
        c.r[13].d[0]=alpha<0;
        c.r[15].d[0]=0xa80000;
        st64(0xa7a778,tint);
        c.budget-=21;
    }
    c.r[14].d[0]=0; // Ordinal-zero AT_ENCOUNT list admits descriptor kind 0 only.
    c.budget-=2;
    ++native_encounter_tints_;
    return true;
}

bool Patch::prepare_encounter_type0(Cpu &c) noexcept {
    using namespace at1_encounter_gauge;
    const auto *prepared=encounter_type0_source(c);
    if(!prepared || !match_model_source(0x118b58,0x30,0xda0ee52du))return false;
    const auto &source=prepared->descriptor;
    const auto half=[&](unsigned i){return unsigned(source[i])|(unsigned(source[i+1])<<8);};
    const auto sprite=half(0)|(half(2)<<16);
    const auto &input=encounter_input_;
    const auto gx=(std::int64_t(input.draw.x)+kGsOriginX)*16;
    const auto gy=(std::int64_t(input.draw.y)+kGsOriginY)*16;
    const auto x=gx+std::int16_t(half(4))*16;
    const auto y=gy+std::int16_t(half(6))*16;
    if(gx<0 || gx>65535 || gy<0 || gy>65535 || x<0 || x>65535 || y<0 || y>65535 ||
       c.r[22].d[0]!=std::uint64_t(gx) || c.r[30].d[0]!=std::uint64_t(gy))return false;

    // This owner always draws sprite ordinal zero. Preserve the exact
    // registers and mul HI/LO live-outs, including untouched upper halves.
    c.r[5].sd[0]=sprite;c.r[15].sd[0]=sprite;
    c.r[6].sd[0]=std::int16_t(half(10));c.r[7].sd[0]=x;c.r[8].sd[0]=y;
    c.lo.sd[0]=0;c.hi.sd[0]=0;
    // The retained 5-instruction budget group charges the final 3 layout
    // instructions and 2 for the original call/delay slot in either path.
    c.budget-=9;
    ++native_encounter_type0_layouts_;
    return true;
}

bool Patch::emit_encounter_packet_tail(Cpu &c) noexcept {
    constexpr unsigned entry=0x114914, bytes=0xf0, retail_fnv=0x14b12068;
    constexpr unsigned bucket=24, bucket_stride=320, texture_table=0xae0000-5408;
    constexpr unsigned rgbaq_addr=0xa7a778, depth_addr=0xa7a798;
    const auto sp=c.r[29].w[0],sprite=c.r[17].w[0],ctx=c.r[16].w[0],packet=c.r[13].w[0];
    const bool main_output=packet>=0x100000 && packet<=kRamSize-80;
    const bool scratch_output=packet>=kScratchpadBase && packet<=kScratchpadBase+kScratchpadSize-80;
    if(!encounter_native_bound_ || encounter_movie() || g_watch_on || (!main_output && !scratch_output) || (packet&15u) ||
       ctx<0x100000 || ctx>kRamSize-64 || (ctx&3u) || ld32(ctx)!=packet ||
       !stack_fits(sp,96) || ld64(sp+48)!=0x114a70 || ld64(sp+80)!=0x118b90 ||
       !encounter_gauge_sprite(sp,ld32(sp+40),sprite) ||
       c.r[18].d[0]!=bucket || ld16(sprite)!=bucket ||
       !match_model_source(entry,bytes,retail_fnv))return false;
    // Keep both the retail write order and its observed source lane stamps.
    // Decline on aliasing outside the audited renderer/packet boundaries.
    const auto overlap=[&](unsigned start,unsigned size) {
        return packet<start+size && start<packet+80;
    };
    if(overlap(ctx,64) || overlap(sp,2384) || overlap(sprite,20) ||
       overlap(at1_encounter_gauge::kList,4*48) ||
       overlap(texture_table+bucket*bucket_stride, bucket_stride) ||
       overlap(rgbaq_addr,8) || overlap(depth_addr,4))return false;
    const unsigned x0=c.r[20].w[0], y0=c.r[21].w[0];
    const auto w=unsigned(ld16(sprite+10)),h=unsigned(ld16(sprite+12));
    if(c.r[20].d[0]>65535 || c.r[21].d[0]>65535 || !w || !h ||
       x0+w*16>65535 || y0+h*16>65535)return false;
    const auto u0=unsigned(ld16(sprite+2)), v0=unsigned(ld16(sprite+4));
    const auto u1=unsigned(ld16(sprite+6)), v1=unsigned(ld16(sprite+8));
    if(u0>1023 || v0>1023 || u1>1022 || v1>1022)return false;
    const auto xy0=std::uint64_t(x0)|(std::uint64_t(y0)<<16);
    const auto xy1=std::uint64_t(x0+w*16)|(std::uint64_t(y0+h*16)<<16);
    auto first=xy0, second=xy1;
    if(!prepared_encounter_xyz(sp,sprite,first) || !prepared_encounter_xyz(sp,sprite,second) ||
       first!=xy0 || second!=xy1)return false;

    const auto tex0=ld64(texture_table+bucket*bucket_stride+32);
    const auto color=ld64(rgbaq_addr);
    const auto z=std::uint64_t(ld32(depth_addr))<<32;
    constexpr std::uint64_t reglist_tag=0x8400000000008001ull;
    constexpr std::uint64_t fields=encounter_regs;
    const auto uv0=(u0*16+8)|(std::uint64_t(v0*16+8)<<16);
    const auto uv1=(u1*16+24)|(std::uint64_t(v1*16+24)<<16);

    st32(ctx,packet+80);
    st64(packet,reglist_tag);st64(packet+8,fields);
    st64(packet+16,342);st64(packet+24,tex0);st64(packet+32,color);
    st64(packet+40,uv0);st64(packet+48,first|z);
    (void)party_panel_xyz(c,sprite,first|z);
    hud_panel_store(c,sprite,packet+48,first|z);
    st64(packet+56,uv1);st64(packet+64,second|z);
    (void)party_panel_xyz(c,sprite,second|z);
    hud_panel_store(c,sprite,packet+64,second|z);
    auto &retire=encounter_window_;
    if(retire.cpu==&c) {
        constexpr std::array descriptors{at1_encounter_gauge::kList,at1_encounter_gauge::kFillDescriptor,
                                         at1_encounter_gauge::kList+96};
        const auto index=retire.count;
        const auto count=encounter_input_.draw.count;
        if(ctx!=retire.context || index>=count || !scratch_output || z ||
           ((tex0>>20)&0x1ffffu)!=0x5e13u || packet!=retire.first+80*index ||
           ld32(sp+40)!=descriptors[index+unsigned(count==2 && index==1)]) {
            ::at1::encounter_hud_qa::refused(encounter_input_.frame,encounter_input_.caller_stack,
                "packet","unexpected_tail",index+1,count);
            retire.cpu=nullptr;
        } else {
            retire.packets[index]=scratch_revision::snapshot80(packet-kScratchpadBase);
            ++retire.count;
        }
    }

    // Live-out and instruction budget match the original non-yielding tail.
    // Preserve the unchanged upper register halves and untouched GIF padding.
    c.lo.sd[0]=bucket*bucket_stride;c.hi.sd[0]=0;
    c.r[12].sd[0]=0xa80000;c.r[14].d[0]=second|z;c.r[15].d[0]=z;
    c.budget-=60;
    ++native_encounter_packet_tails_;
    return true;
}

void Patch::hud_panel_store(const Cpu &c,std::uint32_t sprite,std::uint32_t address,
                            std::uint64_t original) noexcept {
    const auto sp=c.r[29].w[0];
    if(at1_battle_hud::panel(sp,sprite)) {
        hud_store(c,address,original,::at1::hud_packets::Family::party);return;
    }
    if(dialogue_advance_sprite(sp,sprite)) {
        hud_store(c,address,original,::at1::hud_packets::Family::dialogue_advance);return;
    }
    if(stack_fits(sp,96) && ld64(sp+48)==0x114a70 && ld64(sp+80)==0x118b90 &&
       encounter_gauge_sprite(sp,ld32(sp+40),sprite)) {
        // Keep endpoint provenance for draws not retired by the authored path.
        hud_store(c,address,original,::at1::hud_packets::Family::encounter);
    }
}
void Patch::hud_number_store(const Cpu &c,std::uint32_t address,std::uint64_t original) noexcept {
    if(at1_battle_hud::number(c.r[29].w[0]))hud_store(c,address,original,::at1::hud_packets::Family::party);
}
void Patch::hud_bar_store(const Cpu &c,std::uint32_t address,std::uint64_t original) noexcept {
    if(at1_battle_hud::bar(c.r[29].w[0]))hud_store(c,address,original,::at1::hud_packets::Family::party);
}

void Patch::begin_shop_capture(std::uint32_t owner) noexcept {
    shop_endpoints_={};shop_owner_=owner;shop_epoch_=active_frame_;
    shop_recording_=shop_rows_=0;shop_failed_=false;
    if(!compose_ui()||!owner||!stack_fits(owner,73584)){shop_owner_=0;shop_failed_=true;}
}
bool Patch::consume_shop_row(std::uint32_t descriptor,std::uint32_t x,std::uint32_t y,
                             std::uint32_t width,std::uint32_t height) noexcept {
    const auto pairs=shop_endpoints_;shop_endpoints_={};
    const auto recording=shop_recording_;shop_recording_=0;
    auto fail=[&]{shop_failed_=true;return false;};
    constexpr unsigned first=0x429510+72*48,atlas=0x411570;
    if(!compose_ui()||shop_failed_||!shop_owner_||shop_epoch_!=active_frame_ ||
       recording!=descriptor||descriptor<first||descriptor>=first+5*48||(descriptor-first)%48 ||
       width!=271*16||height!=44*16||x>65535-width||y>65535-height)return fail();
    const auto bit=1u<<((descriptor-first)/48);if(shop_rows_&bit)return fail();
    const unsigned left=ld16(atlas+10)*16,right=ld16(atlas+50)*16;
    const unsigned top=ld16(atlas+12)*16,bottom=ld16(atlas+132)*16;
    if(!left||!right||!top||!bottom||left+right>=width||top+bottom>=height)return fail();
    const unsigned xs[]{x,x+left,x+width-right,x+width},ys[]{y,y+top,y+height-bottom,y+height};
    for(unsigned part=0;part<9;++part){
        const auto a=(std::uint64_t(ys[part/3])<<16)|xs[part%3];
        const auto b=(std::uint64_t(ys[part/3+1])<<16)|xs[part%3+1];
        if(pairs[part].count!=2||pairs[part].first!=std::uint32_t(centered_xyz(a))||
           pairs[part].second!=std::uint32_t(centered_xyz(b)))return fail();
    }
    shop_rows_|=bit;return true;
}
bool Patch::consume_shop_draw(std::uint32_t owner,unsigned selected_row) noexcept {
    const bool complete=compose_ui()&&!shop_failed_&&shop_owner_==owner&&shop_owner_&&
        shop_epoch_==active_frame_&&selected_row<5&&shop_rows_==(1u<<selected_row)&&!shop_recording_;
    begin_shop_capture(0);return complete;
}

void Patch::begin_party_capture(std::uint32_t grid) noexcept {
    party_endpoints_={};party_grid_=grid;party_recording_=party_frames_=party_sealed_=0;party_failed_=false;
    if(!grid||(grid&15)||grid>kRamSize-53056){party_grid_=0;party_failed_=true;}
}
bool Patch::consume_party_frame(std::uint32_t card,std::uint32_t x,std::uint32_t y,
                                std::uint32_t width,std::uint32_t height) noexcept {
    const auto pairs=party_endpoints_;party_endpoints_={};
    const auto recording=party_recording_;party_recording_=0;
    auto fail=[&]{party_failed_=true;return false;};
    if(!compose_ui()||party_failed_||!party_grid_||recording!=card||card<party_grid_+16||
       (card-party_grid_-16)%5360||(card-party_grid_-16)/5360>=8||
       width!=192*16||height!=94*16||x>65535-width||y>65535-height)return fail();
    const unsigned index=(card-party_grid_-16)/5360,bit=1u<<index;
    if(party_frames_&bit)return fail();
    constexpr unsigned atlas=0x411020;
    const unsigned left=ld16(atlas+10)*16,right=ld16(atlas+50)*16;
    const unsigned top=ld16(atlas+12)*16,bottom=ld16(atlas+132)*16;
    const int shadowx=static_cast<std::int16_t>(ld16(atlas+196))*16,shadowy=static_cast<std::int16_t>(ld16(atlas+198))*16;
    if(!left||!right||!top||!bottom||left+right>=width||top+bottom>=height||
       std::int64_t(x)-shadowx<0||std::int64_t(y)-shadowy<0||
       std::int64_t(x)+width+shadowx>65535||std::int64_t(y)+height+shadowy>65535||
       std::int64_t(width)+2*shadowx<=0||std::int64_t(height)+2*shadowy<=0)return fail();
    const unsigned xs[]{x,x+left,x+width-right,x+width},ys[]{y,y+top,y+height-bottom,y+height};
    for(unsigned part=0;part<10;++part){
        if(part==4){if(pairs[part].count)return fail();continue;} // original type14 suppresses centre
        unsigned x0,y0,x1,y1;
        if(part==9){x0=std::int64_t(x)-shadowx;y0=std::int64_t(y)-shadowy;x1=std::int64_t(x)+width+shadowx;y1=std::int64_t(y)+height+shadowy;}
        else {x0=xs[part%3];x1=xs[part%3+1];y0=ys[part/3];y1=ys[part/3+1];}
        if(pairs[part].count!=2||pairs[part].first!=std::uint32_t(centered_xyz((std::uint64_t(y0)<<16)|x0))||
           pairs[part].second!=std::uint32_t(centered_xyz((std::uint64_t(y1)<<16)|x1)))return fail();
    }
    party_frames_|=bit;return true;
}
bool Patch::seal_party_card(const Cpu&c) noexcept {
    const auto sp=c.r[29].w[0],card=c.r[17].w[0];
    auto fail=[&]{party_failed_=true;return false;};
    if(!compose_ui()||party_failed_||!party_grid_||!stack_fits(sp,280)||
       ld32(sp+192)!=0x2c18f4||ld32(sp+248)!=0x2c22d4||ld32(sp+272)!=0x327d34||
       card<party_grid_+16||(card-party_grid_-16)%5360||(card-party_grid_-16)/5360>=8)return fail();
    static constexpr unsigned types[]{14,0,15,0,21,0,0,42,20,0,20,0,20,0};
    if(!ld8(card+13)||ld16(card+104)||static_cast<std::int16_t>(ld16(card+112))<0||
       ld32(card+212)!=0x411020||ld32(card+228)!=192||ld32(card+232)!=94||ld32(card+212+14*48))return fail();
    for(unsigned i=0;i<14;++i)if(ld16(card+212+i*48+12)!=types[i])return fail();
    const auto bit=1u<<((card-party_grid_-16)/5360);
    if(!(party_frames_&bit)||(party_sealed_&bit)||party_recording_)return fail();
    party_sealed_|=bit;return true;
}
bool Patch::consume_party_grid(std::uint32_t grid,std::uint32_t visible_mask) noexcept {
    const bool result=compose_ui()&&!party_failed_&&grid==party_grid_&&visible_mask&&
        !(visible_mask&~255u)&&party_frames_==visible_mask&&party_sealed_==visible_mask&&!party_recording_;
    begin_party_capture(0);return result;
}

void Patch::begin_list_capture() noexcept { list_endpoints_={}; }

bool Patch::consume_list_row(std::uint32_t atlas, std::uint32_t x,
                            std::uint32_t y, std::uint32_t width, std::uint32_t height) noexcept {
    const auto captured=list_endpoints_;
    begin_list_capture(); // a duplicate/partial draw cannot reuse stale endpoints
    if (!compose_ui() || atlas<0x411480 || atlas>0x411520 ||
        (atlas-0x411480)%80 || x>65535 || y>65535 ||
        !width || !height || width>65535-x || height>65535-y) return false;
    const auto left=std::uint32_t(ld16(atlas+10))*16;
    const auto right=std::uint32_t(ld16(atlas+50))*16;
    if (!left || !right || left+right>=width ||
        std::uint32_t(ld16(atlas+12))*16!=height ||
        std::uint32_t(ld16(atlas+32))*16!=height ||
        std::uint32_t(ld16(atlas+52))*16!=height) return false;
    const std::uint32_t starts[]{x,x+left,x+width-right};
    const std::uint32_t ends[]{x+left,x+width-right,x+width};
    const auto style=(atlas-0x411480)/80;
    for (unsigned part=0;part<3;++part) {
        const auto &pair=captured[style*3+part];
        const auto first=std::uint32_t(centered_xyz((std::uint64_t(y)<<16)|starts[part]));
        const auto second=std::uint32_t(centered_xyz((std::uint64_t(y+height)<<16)|ends[part]));
        if (pair.count!=2 || pair.first!=first || pair.second!=second) return false;
    }
    return true;
}

std::uint64_t Patch::list_number_xyz(const Cpu &c, std::uint64_t xyz) noexcept {
    // Type 20 sets alignment=1: 118240 -> 11b958 -> 11a870 (right
    // alignment, saves and replaces r21) -> 119a54 -> 119a94. Recover the
    // descriptor from 11a870's saved r21, not the leaf's string-valued r21.
    const auto sp=c.r[29].w[0];
    if (!compose_ui() || !stack_fits(sp,4352) || ld32(sp+4216)!=0x119a88 ||
        ld32(sp+4224)!=0x11a8f4 || ld32(sp+4296)!=0x11ba08 ||
        ld32(sp+4336)!=0x118248 || !list_descriptor(ld32(sp+4280),20)) return xyz;
    return text_xyz(xyz);
}

std::uint64_t Patch::text_xyz(std::uint64_t xyz) noexcept {
    if (!compose_ui()) return xyz;
    ++frame_ui_;
    return centered_xyz(xyz);
}

void Patch::observe_text_cache_miss(const Cpu &c) noexcept {
    const auto stack = std::uint64_t(c.r[29].w[0]);
    // Saved caller at +48 belongs to 13288c's exact 64-byte frame. Only the
    // font-cache-miss call (not arbitrary coloured-rectangle users) is covered.
    if (!compose_ui() || stack > kRamSize-64 || (stack & 15) ||
        ld32(std::uint32_t(stack+48)) != 0x1320ac ||
        c.r[18].w[0] != 0x58ded0 || c.r[19].w[0] != 0x58dee0) return;
    ++frame_ui_;
}

void Patch::movie_packet() noexcept {
    movie_observed_ = true; // source observation is independent of the geometry patch
    if (enabled_ && active_frame_) ++frame_movies_;
}

Patch &session() noexcept { static Patch instance; return instance; }
} // namespace ps2::at1_widescreen



