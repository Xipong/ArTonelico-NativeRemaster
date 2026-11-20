#pragma once

#include "ps2/cpu.hpp"

#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ps2::gs::at1_fmv {

inline constexpr unsigned width = 640, height = 448, strip_width = 16;
inline constexpr unsigned strip_count = width / strip_width;
inline constexpr unsigned strip_bytes = strip_width * height * sizeof(std::uint32_t);
inline constexpr unsigned image_bytes = strip_count * strip_bytes;
inline constexpr std::uint32_t first_strip_pc = 0x0014d554;

// The authored rectangle stays 640×448. Only the decoded lattice and
// subtexel phase change in the exact retail 2× record.
struct Geometry {
    unsigned scale;
    constexpr unsigned decoded_width() const { return width/scale; }
    constexpr unsigned decoded_height() const { return height/scale; }
    constexpr unsigned strips() const { return strip_count/scale; }
    constexpr unsigned strip_size() const { return strip_bytes/scale; }
    constexpr unsigned phase() const { return 8/scale; }
    constexpr unsigned strip_dx() const { return strip_width*16*scale; }
    constexpr unsigned scale_bits() const { return scale == 2 ? 0x40000000 : 0x3f800000; }
};

constexpr Geometry geometry(unsigned record) {
    return {record==85 ? 2u : record==35 || record==94 ? 1u : 0u};
}

// The source-bound unit_0013 hook at 0014D554 supplies these registers
// (s8, s3, s0, s1) AFTER the first original descriptor has been built and
// before the GIF submission. No speculative frame publication on poll/EOF.
struct StripSite {
    std::uint32_t loop, object, descriptor, index;
};

struct Frame {
    std::vector<std::uint32_t> pixels; // immutable after handoff; GS CT32, including raw alpha
    std::uint32_t object, picture;    // source metadata, NOT a presentation/ACK token
    std::uint32_t tbp, x, y, rgba;    // first descriptor / allocation identity
    std::uint32_t record;
};

namespace source {
inline constexpr std::uint32_t ready_return = 0x0014cec0, draw_return = 0x0014d5f8;
inline constexpr std::uint32_t poll_return = 0x0014d034;
inline constexpr std::uint32_t current_record = 0x00592ac0, movie_table = 0x005922a0;
inline constexpr std::uint32_t one = 0x3f800000;

// Only explicitly bound retail records. The
// original decoder still decides the actual dimensions and ready picture.
inline unsigned supported_record(std::span<const std::uint8_t> ram) {
    const auto word = [&](std::uint32_t addr) {
        std::uint32_t v{};
        if (addr <= ram.size() && 4 <= ram.size()-addr) std::memcpy(&v,ram.data()+addr,4);
        return v;
    };
    const auto id = word(current_record);
    std::uint32_t name_addr;
    std::string_view name;
    switch (id) {
    case 35: name_addr=0x00990910; name={"movie/AT_OP01.sfd",18}; break;
    case 85: name_addr=0x00990e80; name={"movie/op/OP_roll1.sfd",22}; break;
    case 94: name_addr=0x00990f58; name={"movie/ed/ending20.sfd",22}; break;
    default: return 0;
    }
    const auto record=movie_table+20*id;
    const auto scale_bits=geometry(id).scale_bits();
    if (word(record)!=name_addr || word(record+4)!=0 || word(record+8)!=scale_bits || word(record+12)!=scale_bits ||
        name_addr > ram.size() || name.size() > ram.size()-name_addr ||
        std::memcmp(ram.data()+name_addr,name.data(),name.size())) return 0;
    return id;
}

constexpr std::uint32_t physical(std::uint32_t addr) noexcept {
    // The supported retail decoder can use an uncached EE RAM alias.
    return (addr >> 28) == 2 ? addr & 0x0fffffffu : addr;
}
}

// EE-side synchronous capture. The caller must be the exact source-bound AOT
// site; the return chain and the live table, object and descriptor checks
// prevent sharing this route with other callers of the generic movie loop.
// The original GIF submissions and decoder/skip bookkeeping are not changed.
inline std::optional<Frame> capture(std::span<const std::uint8_t> ram, StripSite site) try {
    using namespace source;
    const auto bytes = [&](std::uint32_t addr, unsigned n) {
        addr = physical(addr);
        return addr <= ram.size() && n <= ram.size() - addr ? ram.subspan(addr,n) : std::span<const std::uint8_t>{};
    };
    const auto word = [&](std::uint32_t addr) {
        std::uint32_t v{};
        const auto b = bytes(addr,4);
        if (!b.empty()) std::memcpy(&v,b.data(),4);
        return v;
    };
    if (site.index != 0) return {};
    const auto record = supported_record(ram);
    if (!record) return {};
    const auto g = geometry(record);
    const auto w = g.decoded_width(), h = g.decoded_height();
    const auto loop = physical(site.loop), obj = physical(site.object), d = physical(site.descriptor);
    if (!loop || !d || ((loop | obj | d) & 15u) || bytes(loop,208).empty() || bytes(obj,420).empty() ||
        bytes(d,96).empty() || obj != loop + 208 || d != loop - 96 * g.strips() ||
        physical(word(loop+40)) != d || word(loop+152) != draw_return ||
        word(loop+160) != ready_return || word(loop+192) != poll_return ||
        word(obj+208) != 0 || word(obj+412) != g.scale_bits() || word(obj+416) != g.scale_bits()) return {};

    // 0014CEB4 passes &object[56], not object[56]. 0014D5D8 loads
    // decoded address / width / height directly from that inline output.
    const auto ready = obj+56;
    const auto decoded = physical(word(loop+32));
    if (!decoded || (decoded&15u) || physical(word(ready)) != decoded ||
        word(ready+12) != w || word(ready+16) != h) return {};
    const auto strips = bytes(decoded,g.strips()*g.strip_size());
    if (strips.empty()) return {};

    const auto x = word(d+32), y = word(d+36);
    if (x > 65535u-width*16 || y > 65535u-height*16 || word(d+64) != x+g.strip_dx() ||
        word(d+68) != y+height*16 || word(d+16) != g.phase() || word(d+20) != g.phase() ||
        word(d+48) != strip_width*16+g.phase() || word(d+52) != h*16+g.phase() || word(d+80) != 6) return {};
    std::uint32_t rgba = 0;
    for (unsigned lane=0;lane<4;++lane) {
        const auto v = word(d+lane*4);
        if (v > 255) return {};
        rgba |= v << (lane*8);
    }

    Frame out{{},obj,word(obj+200),word(loop+20)&0xffffu,x,y,rgba,record};
    if (out.tbp > 0x3fffu) return {};
    out.pixels.resize(w*h);
    for (unsigned y=0;y<h;++y) for (unsigned i=0;i<g.strips();++i) {
        constexpr auto row_bytes = strip_width * sizeof(std::uint32_t);
        std::memcpy(out.pixels.data()+y*w+i*strip_width,
                    strips.data()+i*g.strip_size()+y*row_bytes,row_bytes);
    }
    return out;
} catch (const std::bad_alloc &) {
    return {}; // Optional acceleration cannot affect the original submission.
}

inline std::optional<Frame> capture_before_submit(std::span<const std::uint8_t> ram, const Cpu &cpu) {
    // unit_0013.cpp::L_0014D554 (before original 0010694C submission).
    return capture(ram, {cpu.r[30].w[0],cpu.r[19].w[0],cpu.r[16].w[0],cpu.r[17].w[0]});
}

}
