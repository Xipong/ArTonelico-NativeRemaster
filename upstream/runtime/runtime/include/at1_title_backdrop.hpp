#pragma once

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <optional>

namespace ps2::gs::at1_title_backdrop {
inline constexpr unsigned width = 640, height = 448, rgb_bytes = width * height * 3;
inline constexpr unsigned strip_height = 32, strips = height / strip_height;
// 134DE8/134FC4: 40x28 tiles in row-major TILE order. Each REF advances
// exactly 768 bytes; each 16x16 rectangle itself is row-major RGB24.
inline constexpr unsigned rgb_offset(unsigned x, unsigned y) {
    return (((y / 16) * (width / 16) + x / 16) * 256 + (y % 16) * 16 + x % 16) * 3;
}
struct Layer {
    std::span<const std::uint8_t> rgb;
    std::uint32_t rgba;
};
struct Plan {
    std::array<Layer, 2> layers{};
    unsigned count{};
    std::uint32_t x{}, y{}; // GS XY in 12.4, including original position offset
    std::uint64_t tex0{};
    bool direct{};
    unsigned frame_page{};
    bool draw_only{}; // complete single-layer 1345E8 strip branch; keep all transfers
    std::array<std::array<std::uint32_t,2>,strips> depth{};
};
enum class SourceCheck { unrelated, bounds, alpha, image, geometry, material, nonneutral, ready };
struct Sampling {
    std::uint64_t prmodecont{}, clamp{}, tex1{};
};
struct PacketMismatch {
    const char *stage = "plan";
    unsigned qwc{};
    std::uint64_t expected_low{}, expected_high{}, actual_low{}, actual_high{};
};

// Exact PATH3 stream for the first authored iteration (or the complete
// neutral transfer). The stream has no DMA tags; CNT/REF split boundaries
// are immaterial to validation and retained separately for retail replay.
inline constexpr unsigned max_capture_qwc = 3 + 40 * 28 * (4 + 48) + 64;
inline constexpr unsigned strip_tail_qwc = 9;
inline constexpr unsigned strip_qwc = 3 + (width / 16) * (strip_height / 16) * (4 + 48) + strip_tail_qwc;
inline constexpr unsigned strip_stream_qwc = strips * strip_qwc;
inline constexpr std::uint64_t strip_tex0 = 0x2000000568128000ull; // CT24, CLD=1, CBP=0, CSM1, CPSM32, CSA=0
inline bool qualifies_sampling(Sampling sampling) {
    return (sampling.prmodecont & 1) && !(sampling.clamp & 0xa) && !((sampling.tex1 >> 2) & 7u);
}

template<class RequireWord>
bool qualify_sprite_words(const Plan &plan,unsigned layer,unsigned strip,const char *&stage,
                          const RequireWord &require_word) {
    const auto rgba = plan.layers[layer].rgba;
    stage = "sprite-style";
    if (!require_word((rgba & 255u) | (std::uint64_t(rgba >> 8 & 255u) << 32),
                      (rgba >> 16 & 255u) | (std::uint64_t(rgba >> 24) << 32)) || !require_word(plan.tex0, 0) ||
        !require_word(8ull | (8ull << 32), 0)) return false;
    stage = "sprite-geometry";
    if (!require_word(plan.x | (std::uint64_t(plan.y)<<32),plan.depth[strip][0]) ||
        !require_word(std::uint64_t(width*16+8) | (520ull<<32),0) ||
        !require_word((plan.x+width*16) | (std::uint64_t(plan.y+strip_height*16)<<32),plan.depth[strip][1]))
        return false;
    return true;
}

inline bool qualify(std::span<const Reg128> gif, const Plan &plan, Sampling sampling, Sampling &first,
                    PacketMismatch *failure = nullptr, unsigned strip = 0,
                    std::span<unsigned> draw_offsets = {}) {
    if (strip >= strips || (strip && (!plan.draw_only || plan.direct)) ||
        (!draw_offsets.empty() && draw_offsets.size() != plan.count) || !plan.count || plan.count > 2 || (plan.direct && (plan.count != 1 ||
        (plan.frame_page != 0 && plan.frame_page != 140))) || gif.size() > max_capture_qwc) return false;
    const auto size = gif.size();
    const char *stage = "upload-header";
    const auto refused = [&](std::uint64_t low = 0, std::uint64_t high = 0, bool tag = true) {
        if (failure) *failure = {stage, unsigned(size - gif.size()), low, high,
                                 tag && !gif.empty() ? gif.front().d[0] : 0,
                                 tag && !gif.empty() ? gif.front().d[1] : 0};
        return false;
    };
    const auto match = [&](std::uint64_t low, std::uint64_t high) {
        if (gif.empty() || gif.front().d[0] != low || gif.front().d[1] != high) return false;
        gif = gif.subspan(1);
        return true;
    };
    for (unsigned i = 0; i < plan.count; ++i) {
        stage = "upload-header";
        const auto &layer = plan.layers[i];
        const unsigned tile_rows = plan.direct ? height / 16 : 2;
        const auto bp = plan.direct ? 0 : plan.tex0 & 0x3fffu;
        if (layer.rgb.size() != rgb_bytes) return refused(0,0,false);
        const auto require_word = [&](std::uint64_t lo, std::uint64_t hi) {
            return match(lo, hi) || refused(lo, hi);
        };
        if (!require_word(0x1000000000000002, 0xe) || !require_word((1ull << 56) | (10ull << 48) | (bp << 32), 0x50) ||
            !require_word(16ull | (16ull << 32), 0x52)) return false;
        for (unsigned y = 0; y < tile_rows; ++y) for (unsigned x = 0; x < width / 16; ++x) {
            const auto dst_y = y * 16u + (plan.direct && plan.frame_page ? height : 0u);
            const bool last = y + 1 == tile_rows && x + 1 == width / 16;
            stage = "tile-header";
            if (!require_word(0x1000000000000002, 0xe) || !require_word((std::uint64_t(dst_y) << 48) | (std::uint64_t(x * 16u) << 32), 0x51) ||
                !require_word(0, 0x53) || !require_word(0x0800000000000030 | (last ? 0x8000 : 0), 0)) return false;
            stage = "tile-content";
            const auto tile = ((strip * tile_rows + y) * (width / 16) + x);
            if (gif.size() < 48 || std::memcmp(gif.data(), layer.rgb.data() + tile * 768, 768)) return refused(0,0,false);
            gif = gif.subspan(48);
        }
        if (plan.direct) break; // no authored sprite on the neutral path

        // The authored bank emits one-loop PACKED A+D tags with one register
        // or a pair (observed in the real title PATH3). Whitelist every write,
        // not just the tag. No vertex, image, lookup or SIGNAL is admissible.
        stage = "draw-environment";
        const auto setup_write = [&](const Reg128 &reg) {
            const auto value = reg.d[0];
            switch (reg.d[1]) {
            case 0x08: sampling.clamp = value; break;
            case 0x14: sampling.tex1 = value; break;
            case 0x1a: sampling.prmodecont = value; break;
            case 0x09: case 0x15: case 0x18: case 0x19: case 0x1b: case 0x22:
            case 0x3b: case 0x3f: case 0x40: case 0x41: case 0x42: case 0x43:
            case 0x44: case 0x45: case 0x46: case 0x47: case 0x48: case 0x49:
            case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f:
                break;
            default: return false;
            }
            return true;
        };
        if (plan.draw_only) {
            // No draw-state changes between strips. In particular a late
            // CLUT change, a FINISH or a different sampler cannot be moved.
            if (!require_word(0x1000000000008001, 0xe) || !require_word(0, 0x3f)) return false;
        }
        for (unsigned n = 0; !plan.draw_only && n < 32; ) {
            const unsigned count = match(0x1000000000008001, 0xe) ? 1 :
                                   match(0x2000000000008001, 0xee) ? 2 : 0;
            if (!count) break;
            if (count > 32 - n || gif.size() < count) return refused();
            for (unsigned j = 0; j < count; ++j) {
                if (!setup_write(gif.front())) return refused();
                gif = gif.subspan(1);
            }
            n += count;
        }
        stage = "sampling";
        if (!qualifies_sampling(sampling)) return refused();
        stage = "sprite-header";
        if (!draw_offsets.empty()) draw_offsets[i] = unsigned(size - gif.size());
        if (!require_word(0x60ab400000008001, 0xffffffffff535361) || gif.size() < 6) return false;
        if (!i) first = sampling;
        if (!qualify_sprite_words(plan,i,strip,stage,require_word)) return false;
    }
    stage = "trailing-packet";
    return gif.empty() || refused();
}

// The carrier has separately authenticated all upload tags and texture bytes.
// Exactly the same packed sprite and TEXFLUSH must still arrive in GIF order.
inline bool qualify_strip_tail(std::span<const Reg128> gif, Plan plan, Sampling sampling,unsigned strip) {
    if (strip>=strips || !plan.draw_only || plan.direct || plan.count!=1 ||
        gif.size()!=strip_tail_qwc || !qualifies_sampling(sampling)) return false;
    plan.y+=strip*strip_height*16;
    const auto match=[&](std::uint64_t low,std::uint64_t high) {
        const auto &q=gif.front();
        gif=gif.subspan(1);
        return q.d[0]==low && q.d[1]==high;
    };
    const char *stage=nullptr;
    return match(0x1000000000008001,0xe) && match(0,0x3f) &&
           match(0x60ab400000008001,0xffffffffff535361) &&
           qualify_sprite_words(plan,0,strip,stage,match) && gif.empty();
}

inline bool qualify_strips(std::span<const Reg128> gif, Plan p, Sampling sampling) {
    if (!p.draw_only || p.direct || p.count != 1 || gif.size() != strip_stream_qwc) return false;
    Sampling first{};
    for (unsigned i = 0; i < strips; ++i, p.y += strip_height * 16)
        if (!qualify(gif.subspan(i * strip_qwc, strip_qwc), p, sampling, first, nullptr, i)) return false;
    return true;
}

// Reached only from the audited loop/transfer heads in the retail AOT. The
// original chain banks select which picture is visible; animation buffers can
// be reused for a different picture. Never infer the source from a RAM offset.
inline Plan from_source(std::span<const std::uint8_t> ram, std::uint32_t sp,
                        std::uint32_t packet, bool transition, bool direct = false,
                        SourceCheck *check = nullptr, bool draw_only = false) {
    const auto mark = [check](SourceCheck result) { if (check) *check = result; };
    mark(SourceCheck::unrelated);
    const auto bytes = [&](std::uint32_t addr, unsigned n) -> std::span<const std::uint8_t> {
        // Retail pointers here are ordinary EE RAM or its 0x20000000 alias.
        if ((addr >> 28) == 2) addr &= 0x0fffffff;
        return addr <= ram.size() && n <= ram.size() - addr ? ram.subspan(addr, n) : std::span<const std::uint8_t>{};
    };
    const auto read = [&](std::uint32_t addr) {
        std::uint32_t v{};
        const auto b = bytes(addr, 4);
        if (!b.empty()) std::memcpy(&v, b.data(), 4);
        return v;
    };
    const auto word = [&](std::uint32_t addr) {
        std::uint64_t v{};
        const auto b = bytes(addr, 8);
        if (!b.empty()) std::memcpy(&v, b.data(), 8);
        return v;
    };
    if (sp >= ram.size() || ram.size() - sp < 176) return {};
    if (direct) {
        if (read(sp + 8) != 0x134804) return {};
        sp += 16;
    }
    // 1345E8 <- 134C34. The title's special skip/direct policy additionally
    // owns 2D3464 <- 2D3504. It keeps its existing fallback even when its
    // own admission fails. The complete strip policy is producer-bound,
    // not caller-event-, image-, or script-bound.
    const bool title = read(sp + 96) == 0x2d34f0 && read(sp + 128) == 0x2d3520;
    if (read(sp + 72) != 0x134ca0 || title == draw_only || (draw_only && (direct || transition))) return {};
    constexpr std::uint32_t globals = 0xc3ee20, descriptors = 0xc3ee40, material = 0xadec20;
    mark(SourceCheck::bounds);
    if (bytes(packet, 104).empty()) return {};
    mark(SourceCheck::alpha);
    const auto alpha = read(globals + 8);
    if (alpha > 128 || transition != (alpha < 128)) return {};
    mark(SourceCheck::image);
    auto base = read(0x58e058);
    if ((base >> 28) == 2) base &= 0x0fffffff;
    if (!base || (base & 15) || bytes(base, 0x6ae00).empty()) return {};
    mark(SourceCheck::geometry);
    const auto x = read(descriptors + 32), y = read(descriptors + 36);
    if (x > 65535u - width * 16 || y > 65535u - height * 16) return {};
    for (unsigned i = 0; i < 14; ++i) {
        const auto d = descriptors + i * 96;
        if (read(d + 16) != 8 || read(d + 20) != 8 || read(d + 48) != width * 16 + 8 || read(d + 52) != 520 ||
            read(d + 32) != x || read(d + 36) != y + i * 512 || read(d + 64) != x + width * 16 ||
            read(d + 68) != y + (i + 1) * 512 || read(d + 44) || read(d + 76) || read(d + 80) != 1) return {};
    }
    mark(SourceCheck::material);
    const std::uint64_t tex0 = read(material + 32) | (std::uint64_t(read(material + 36)) << 32);
    if (((tex0 >> 14) & 63) != 10 || ((tex0 >> 20) & 63) != 1 ||
        ((tex0 >> 26) & 255) != 0x5a || (tex0 & 0x3fff) != read(0x58e05c)) return {};
    if (draw_only && (tex0 & ~0x3fffull) != strip_tex0) return {};
    Plan p;
    p.tex0 = tex0;
    p.x = x; p.y = y;
    for (unsigned i=0; i<strips; ++i) {
        const auto d = descriptors + i*96;
        p.depth[i] = {read(d+40), read(d+72)};
    }
    p.count = transition ? 2 : 1;
    p.draw_only = draw_only;
    const auto color = (read(globals + 16) & 0xffffffu) | (alpha << 24);
    if (direct) {
        mark(SourceCheck::nonneutral);
        if (transition || color != 0x80808080 || read(globals + 20) || read(globals + 24)) return {};
        p.direct = true;
        // The original direct packets use DBP 0 and whole-page rows at
        // DSTY 0/448, equivalent to FRAME pages 0/140 at logical Y=0.
        p.frame_page = (read(packet + 32) & 1u) * 140u;
    }
    // 134DE8 emits CNT(3), then CNT(4)/REF(48) per tile, then END(0).
    // Validate the skipped chains as well: the submitted first strip is not
    // evidence that subsequent REF addresses and destinations are contiguous.
    const auto chain_rgb = [&](unsigned bank) -> std::span<const std::uint8_t> {
        constexpr unsigned columns = width / 16, tile_bytes = 16 * 16 * 3;
        const unsigned rows = direct ? height / 16 : 2, strips = height / (rows * 16);
        const auto bp = direct ? 0 : tex0 & 0x3fffu;
        const auto eq = [&](unsigned addr, std::uint64_t low, std::uint64_t high) {
            return word(addr) == low && word(addr + 8) == high;
        };
        unsigned image = 0;
        for (unsigned strip = 0; strip < strips; ++strip) {
            unsigned addr = bank + strip * 7936;
            if (word(addr) != 0x10000003 || !eq(addr+16, 0x1000000000000002, 0xe) ||
                !eq(addr+32, (1ull << 56) | (10ull << 48) | (bp << 32), 0x50) ||
                !eq(addr+48, 16ull | (16ull << 32), 0x52)) return {};
            addr += 4 * 16;
            for (unsigned tile = 0; tile < rows * columns; ++tile, addr += 6 * 16) {
                const auto dest_x = tile % columns * 16;
                const auto dest_y = tile / columns * 16 + (direct && p.frame_page ? height : 0);
                const bool last = tile + 1 == rows * columns;
                const auto ref = word(addr+5*16);
                if (word(addr) != 0x10000004 || !eq(addr+16, 0x1000000000000002, 0xe) ||
                    !eq(addr+32, (std::uint64_t(dest_y) << 48) | (std::uint64_t(dest_x) << 32), 0x51) ||
                    !eq(addr+48, 0, 0x53) || !eq(addr+64, 0x0800000000000030 | (last ? 0x8000 : 0), 0) ||
                    std::uint32_t(ref) != 0x30000030 || ref >> 60) return {};
                const auto src = std::uint32_t(ref >> 32);
                const auto offset = (strip * rows * columns + tile) * tile_bytes;
                if (!offset) {
                    image = src;
                    if (!image || (image & 15) || bytes(image, rgb_bytes).empty()) return {};
                }
                if (src != image + offset) return {};
            }
            if (word(addr) != 0x70000000) return {};
        }
        return bytes(image, rgb_bytes);
    };
    mark(SourceCheck::image);
    if (direct) p.layers[0] = {chain_rgb(base + (p.frame_page ? 0x1a500 : 0)), color};
    else if (!transition) p.layers[0] = {chain_rgb(base + 0x4fc00), color};
    else {
        p.layers[0] = {chain_rgb(base + 0x34a00), 0x80808080u};
        p.layers[1] = {chain_rgb(base + 0x4fc00), color};
    }
    for (unsigned i = 0; i < p.count; ++i) if (p.layers[i].rgb.empty()) return {};
    mark(SourceCheck::ready);
    return p;
}

// Verified source operands for one bounded channel-2 upload. The stream
// bytes are tile-major so the owner can replay exact PATH3 on refusal.
struct alignas(16) CompactBandDma {
    static constexpr unsigned tile=16, tiles=80, tile_bytes=tile*tile*3;
    static constexpr unsigned byte_count=tiles*tile_bytes;
    static constexpr unsigned payload_messages=1+2*tiles;
    static constexpr std::uint64_t packed_pair=0x1000000000000002ull;
    static constexpr std::uint64_t tile_size=16ull|(16ull<<32);
    struct Source {
        std::uint64_t owner{};
        std::uint32_t block{}, end_tag{}, strip{};
    };
    std::array<std::uint8_t,byte_count> tiled;
    Source source;

    static constexpr std::uint64_t transfer(std::uint32_t block) {
        return (1ull<<56)|(10ull<<48)|(std::uint64_t(block)<<32);
    }
    static constexpr std::uint64_t position(unsigned ordinal) {
        return (std::uint64_t(ordinal/40*16)<<48)|(std::uint64_t(ordinal%40*16)<<32);
    }
    static constexpr std::uint64_t image_tag(unsigned ordinal) {
        return 0x0800000000000030ull|((ordinal+1==tiles) ? 0x8000u : 0u);
    }
    static std::optional<CompactBandDma> inspect(std::span<const std::uint8_t> ram,std::uint32_t tadr,
            std::uint32_t expected_ref,std::uint32_t expected_block,std::span<const std::uint8_t> expected_bytes) {
        constexpr unsigned chain_size=(5+6*tiles)*16; // setup, tile CQ/RQ pairs and END
        if (!expected_block || (expected_block&31u) || expected_block>16384u-320u ||
            (tadr&15u) || (expected_ref&15u) || expected_bytes.size()!=byte_count ||
            tadr>ram.size() || chain_size>ram.size()-tadr ||
            expected_ref>ram.size() || byte_count>ram.size()-expected_ref) return {};
        const auto u64=[&](unsigned address) {
            std::uint64_t out;
            std::memcpy(&out,ram.data()+address,8);
            return out;
        };
        const auto word=[&](unsigned address,std::uint64_t low,std::uint64_t high) {
            return u64(address)==low && u64(address+8)==high;
        };
        if (u64(tadr)!=0x10000003u || !word(tadr+16,packed_pair,0xe) ||
            !word(tadr+32,transfer(expected_block),0x50) || !word(tadr+48,tile_size,0x52)) return {};
        unsigned at=tadr+64;
        for (unsigned i=0;i<tiles;++i,at+=96) {
            const auto ref=(std::uint64_t(expected_ref+i*tile_bytes)<<32)|0x30000030u;
            if (u64(at)!=0x10000004u || !word(at+16,packed_pair,0xe) ||
                !word(at+32,position(i),0x51) || !word(at+48,0,0x53) ||
                !word(at+64,image_tag(i),0) || u64(at+80)!=ref) return {};
        }
        const auto *source=ram.data()+expected_ref;
        if (u64(at)!=0x70000000u || (source!=expected_bytes.data() &&
            std::memcmp(source,expected_bytes.data(),byte_count))) return {};
        CompactBandDma band;
        band.source.block=expected_block;
        band.source.end_tag=at;
        std::memcpy(band.tiled.data(),ram.data()+expected_ref,byte_count);
        return band;
    }

    template<class Emit>
    static void replay(unsigned block,std::span<const std::uint8_t> tiled,Emit emit) {
        const auto q=[](std::uint64_t low,std::uint64_t high) {Reg128 r{};r.d[0]=low;r.d[1]=high;return r;};
        const std::array setup{q(packed_pair,0xe),q(transfer(block),0x50),q(tile_size,0x52)};
        emit(reinterpret_cast<const std::uint8_t *>(setup.data()),3u);
        for (unsigned i=0;i<tiles;++i) {
            const std::array regs{q(packed_pair,0xe),q(position(i),0x51),q(0,0x53),q(image_tag(i),0)};
            emit(reinterpret_cast<const std::uint8_t *>(regs.data()),4u);
            emit(tiled.data()+i*tile_bytes,tile_bytes/16u);
        }
    }
    template<class Emit> void replay(Emit emit) const { replay(source.block,tiled,emit); }
};

// Calls from source-authenticated AOT, not a public guest register range.
// No suppression at arm: the ordered renderer stages the actual GIF bytes.
// Only finish can acknowledge replacement; otherwise the caller falls through.
bool arm(Cpu &, std::uint32_t packet, bool transition, bool direct = false);
bool finish(const Cpu &);
void end(const Cpu &);
void arm_strips(Cpu &, std::uint32_t packet);
void end_strips(const Cpu &, bool complete);

// The original SDK call owns waits, CPU continuation and MMIO. This scope
// only authorizes its nested channel-2 STR; a resumed SDK leaf is ordinary.
class StripDmaScope {
    bool armed_{};
public:
    StripDmaScope(const Cpu &,unsigned chain,unsigned strip);
    ~StripDmaScope();
    StripDmaScope(const StripDmaScope &)=delete;
};
bool offer_strip_dma(unsigned chain,unsigned &end);
}
