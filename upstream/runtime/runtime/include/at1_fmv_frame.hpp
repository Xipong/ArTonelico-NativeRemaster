#pragma once

#include "ps2/cpu.hpp"
#include "at1_fmv_subtitles.hpp"

#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ps2::gs::at1_fmv {

inline constexpr unsigned avan_record = 93;
inline constexpr unsigned width = 640, height = 448, strip_width = 16;
inline constexpr unsigned strip_count = width / strip_width;
inline constexpr unsigned strip_bytes = strip_width * height * sizeof(std::uint32_t);
inline constexpr unsigned image_bytes = strip_count * strip_bytes;
inline constexpr std::uint32_t first_strip_pc = 0x0014d554;

// The authored rectangle stays 640×448. Only the decoded lattice and
// subtexel phase change in the corresponding retail 2× profiles.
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

enum class MovieFamily { opening, roll, ending };
struct RetailMovie {
    unsigned record;
    std::uint32_t path_addr;
    std::string_view path;
    Geometry geometry;
    MovieFamily family;
    bool loop = false;
    bool subtitle_only = false; // do not change unselected original playback paths
    bool alternate_audio = false; // record +5, not alternate image/alpha at +7
    bool card_outline = false;
};

// The ordinary CT32 producer can also serve explicitly bound loop records.
// Loop changes middleware start, not the decoder layout or material; do not
// infer it from geometry or admit the auxiliary/alternate-alpha variants.
inline constexpr RetailMovie retail_movies[] = {
    // City cards use the blocking 06d/06f -> 0x14c8e8 path with CT32 2x.
    // Their whole-frame composition is opt-in for a bound subtitle track.
    {20, 0x00990780, "movie/event/H_INIT.sfd", {2}, MovieFamily::opening, false, true, false, true},
    {21, 0x00990798, "movie/event/K_INIT.sfd", {2}, MovieFamily::opening, false, true, false, true},
    {22, 0x009907b0, "movie/event/N_INIT.sfd", {2}, MovieFamily::opening, false, true, false, true},
    {23, 0x009907c8, "movie/event/I_INIT.sfd", {2}, MovieFamily::opening, false, true, false, true},
    {24, 0x009907e0, "movie/event/P_INIT.sfd", {2}, MovieFamily::opening, false, true, false, true},
    {35, 0x00990910, "movie/AT_OP01.sfd", {1}, MovieFamily::opening},
    {41, 0x009909e8, "movie/AT_OP02.sfd", {1}, MovieFamily::opening},
    // Blocking campaign playback. Use the ordinary 1× telemetry bucket.
    // Each additional result card requires its exact selected subtitle track.
    {42, 0x00990a00, "movie/csl/MLV1.sfd", {1}, MovieFamily::opening},
    {43, 0x00990a38, "movie/csl/MLV2.sfd", {1}, MovieFamily::opening, false, true},
    {44, 0x00990a50, "movie/csl/MLV3.sfd", {1}, MovieFamily::opening, false, true},
    {45, 0x00990a68, "movie/csl/MLV4.sfd", {1}, MovieFamily::opening, false, true},
    {46, 0x00990a80, "movie/csl/MLV5.sfd", {1}, MovieFamily::opening, false, true},
    {47, 0x00990a98, "movie/csl/MLV6.sfd", {1}, MovieFamily::opening, false, true},
    {48, 0x00990ab0, "movie/csl/MLV7.sfd", {1}, MovieFamily::opening, false, true},
    {49, 0x00990ac8, "movie/csl/MLV8.sfd", {1}, MovieFamily::opening, false, true},
    {50, 0x00990ae0, "movie/csl/MLV9.sfd", {1}, MovieFamily::opening, false, true},
    {51, 0x00990af8, "movie/csl/MLVE.sfd", {1}, MovieFamily::opening, false, true},
    {52, 0x00990b10, "movie/csl/MLVM.sfd", {1}, MovieFamily::opening, false, true},
    {53, 0x00990b28, "movie/csl/OLV1.sfd", {1}, MovieFamily::opening, false, true},
    {54, 0x00990b60, "movie/csl/OLV2.sfd", {1}, MovieFamily::opening, false, true},
    {55, 0x00990b78, "movie/csl/OLV3.sfd", {1}, MovieFamily::opening, false, true},
    {56, 0x00990b90, "movie/csl/OLV4.sfd", {1}, MovieFamily::opening, false, true},
    {57, 0x00990ba8, "movie/csl/OLV5.sfd", {1}, MovieFamily::opening, false, true},
    {58, 0x00990bc0, "movie/csl/OLV6.sfd", {1}, MovieFamily::opening, false, true},
    {59, 0x00990bd8, "movie/csl/OLV7.sfd", {1}, MovieFamily::opening, false, true},
    {60, 0x00990bf0, "movie/csl/OLV8.sfd", {1}, MovieFamily::opening, false, true},
    {61, 0x00990c08, "movie/csl/OLV9.sfd", {1}, MovieFamily::opening, false, true},
    {62, 0x00990c20, "movie/csl/OLVE.sfd", {1}, MovieFamily::opening, false, true},
    {72, 0x00990d10, "movie/cs/OSV1.sfd", {1}, MovieFamily::opening},
    // EVD193/194 and EVD429 call the blocking 1x interphase route.
    {81, 0x00990de8, "movie/event/eye1.sfd", {1}, MovieFamily::opening, false, true, false, false},
    {82, 0x00990e18, "movie/event/eye2.sfd", {1}, MovieFamily::opening, false, true, false, false},
    {85, 0x00990e80, "movie/op/OP_roll1.sfd", {2}, MovieFamily::roll},
    {86, 0x00990e98, "movie/op/OP_roll2.sfd", {2}, MovieFamily::roll},
    {87, 0x00990eb0, "movie/op/OP_roll3.sfd", {2}, MovieFamily::roll},
    {88, 0x00990ec8, "movie/op/OP_roll4.sfd", {2}, MovieFamily::roll},
    {89, 0x00990ee0, "movie/op/OP_roll5.sfd", {2}, MovieFamily::roll},
    {90, 0x00990ef8, "movie/op/OP_roll6.sfd", {2}, MovieFamily::roll},
    {91, 0x00990f10, "movie/op/OP_roll7.sfd", {2}, MovieFamily::roll},
    {92, 0x00990f28, "movie/op/M000_010.sfd", {2}, MovieFamily::roll},
    {avan_record, 0x00990f40, "movie/op/avan_at.sfd", {1}, MovieFamily::opening, false, false, true},
    {94, 0x00990f58, "movie/ed/ending20.sfd", {1}, MovieFamily::ending},
    {95, 0x00990f88, "movie/ed/ending31.sfd", {1}, MovieFamily::ending},
    {96, 0x00990fc0, "movie/ed/ending34.sfd", {1}, MovieFamily::ending},
    {97, 0x00990fe8, "movie/event/syu_OP.sfd", {1}, MovieFamily::opening, true},
    {98, 0x00991010, "movie/event/syu_OP2.sfd", {1}, MovieFamily::opening, true},
    {101, 0x00991088, "movie/op0B.sfd", {1}, MovieFamily::opening},
    {102, 0x00991098, "movie/AT_OP0D.sfd", {1}, MovieFamily::opening, false, true, true},
};

constexpr const RetailMovie *retail_movie(unsigned record) {
    for (const auto &movie : retail_movies) if (movie.record == record) return &movie;
    return nullptr;
}

constexpr Geometry geometry(unsigned record) {
    const auto *movie = retail_movie(record);
    return movie ? movie->geometry : Geometry{0};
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
    unsigned source_picture = subtitles::no_picture, source_rate = 0;
    const subtitles::Movie *subtitle_track = nullptr; // immutable, lives through synchronous GS handoff
};

namespace source {
inline constexpr std::uint32_t ready_return = 0x0014cec0, draw_return = 0x0014d5f8;
inline constexpr std::uint32_t poll_return = 0x0014d034;
inline constexpr std::uint32_t vm_poll_return = 0x00198828;
inline constexpr std::uint32_t vm_movie = 0x00d086d8, vm_object = vm_movie + 8;
inline constexpr unsigned vm_record = 92;
inline constexpr std::uint32_t current_record = 0x00592ac0, movie_table = 0x005922a0;
inline constexpr std::uint32_t one = 0x3f800000;

// Only explicitly bound retail records. The
// original decoder still decides the actual dimensions and ready picture.
inline const RetailMovie *supported_movie(std::span<const std::uint8_t> ram,
                                           std::uint32_t loop, std::uint32_t object, std::uint32_t poll) {
    const auto word = [&](std::uint32_t addr) {
        std::uint32_t v{};
        if (addr <= ram.size() && 4 <= ram.size()-addr) std::memcpy(&v,ram.data()+addr,4);
        return v;
    };
    unsigned id;
    if (poll == poll_return && object == loop + 208) {
        id = word(current_record);
    } else if (poll == vm_poll_return && object == vm_object) {
        // 19876C initializes the fixed decoder and publishes its record in
        // this owner, not in the blocking player's global selector. 1987E0
        // polls exactly that object; on completion it clears the active byte.
        id = word(vm_movie+4)&0xffffu;
        if ((word(vm_movie)&0xffu) != 1u || id != vm_record) return nullptr;
    } else return nullptr;
    const auto *movie = retail_movie(id);
    if (!movie) return nullptr;
    const auto record=movie_table+20*id;
    const auto scale_bits=movie->geometry.scale_bits();
    const auto name_addr=movie->path_addr;
    const auto name=movie->path;
    const auto options=(unsigned(movie->loop)<<16)|(unsigned(movie->alternate_audio)<<8);
    if (word(record)!=name_addr || word(record+4)!=options ||
        word(record+8)!=scale_bits || word(record+12)!=scale_bits ||
        name_addr >= ram.size() || name.size() >= ram.size()-name_addr ||
        std::memcmp(ram.data()+name_addr,name.data(),name.size()) || ram[name_addr+name.size()]) return nullptr;
    return movie;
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
    const auto loop = physical(site.loop), obj = physical(site.object), d = physical(site.descriptor);
    if (!loop || !d || ((loop | obj | d) & 15u) || bytes(loop,208).empty() || bytes(obj,420).empty() ||
        bytes(d,96).empty() || physical(word(loop+40)) != d ||
        word(loop+152) != draw_return || word(loop+160) != ready_return) return {};
    const auto *movie = supported_movie(ram,loop,obj,word(loop+192));
    if (!movie) return {};
    const auto g = movie->geometry;
    const auto w = g.decoded_width(), h = g.decoded_height();
    if (d != loop - 96 * g.strips() ||
        word(obj+204) != std::uint32_t(movie->loop) || word(obj+208) != 0 ||
        word(obj+212) > unsigned(movie->alternate_audio) ||
        word(obj+412) != g.scale_bits() || word(obj+416) != g.scale_bits()) return {};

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

    Frame out{{},obj,word(obj+200),word(loop+20)&0xffffu,x,y,rgba,movie->record};
    // Authenticated CRI mwPlyGetCurFrm output (0014CEB4 passes obj+56).
    // 00363408 exports the rate and 0036341C exports the local picture time.
    out.source_rate = word(obj+88);
    out.source_picture = subtitles::source_picture(word(obj+112),out.source_rate);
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
