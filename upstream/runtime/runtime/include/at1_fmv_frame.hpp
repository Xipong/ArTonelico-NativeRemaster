#pragma once

#include "at1_fmv_subtitles.hpp"

#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

namespace ps2::renderer::at1_fmv {

inline constexpr unsigned avan_record = 93;
inline constexpr unsigned width = 640, height = 448;

// The authored rectangle stays 640×448. Only the decoded lattice and
// subtexel phase change in the corresponding retail 2× profiles.
struct Geometry {
    unsigned scale;
    constexpr unsigned decoded_width() const { return width/scale; }
    constexpr unsigned decoded_height() const { return height/scale; }
    constexpr unsigned scale_bits() const { return scale == 2 ? 0x40000000 : 0x3f800000; }
};

struct RetailMovie {
    unsigned record;
    std::uint32_t path_addr;
    std::string_view path;
    Geometry geometry;
    bool loop = false;
    bool alternate_audio = false; // record +5, not alternate image/alpha at +7
    bool card_outline = false;
};

// Subtitle metadata for the exact retail streams admitted by SubtitleSource.
// Native image publication applies to every decoded source, independently of
// this table. Loop and audio flags authenticate only the selected subtitle.
inline constexpr RetailMovie retail_movies[] = {
    // City cards use the blocking 06d/06f -> 0x14c8e8 path with CT32 2x.
    {20, 0x00990780, "movie/event/H_INIT.sfd", {2}, false, false, true},
    {21, 0x00990798, "movie/event/K_INIT.sfd", {2}, false, false, true},
    {22, 0x009907b0, "movie/event/N_INIT.sfd", {2}, false, false, true},
    {23, 0x009907c8, "movie/event/I_INIT.sfd", {2}, false, false, true},
    {24, 0x009907e0, "movie/event/P_INIT.sfd", {2}, false, false, true},
    {35, 0x00990910, "movie/AT_OP01.sfd", {1}},
    {41, 0x009909e8, "movie/AT_OP02.sfd", {1}},
    // Blocking campaign playback; subtitle admission verifies each stream.
    {42, 0x00990a00, "movie/csl/MLV1.sfd", {1}},
    {43, 0x00990a38, "movie/csl/MLV2.sfd", {1}},
    {44, 0x00990a50, "movie/csl/MLV3.sfd", {1}},
    {45, 0x00990a68, "movie/csl/MLV4.sfd", {1}},
    {46, 0x00990a80, "movie/csl/MLV5.sfd", {1}},
    {47, 0x00990a98, "movie/csl/MLV6.sfd", {1}},
    {48, 0x00990ab0, "movie/csl/MLV7.sfd", {1}},
    {49, 0x00990ac8, "movie/csl/MLV8.sfd", {1}},
    {50, 0x00990ae0, "movie/csl/MLV9.sfd", {1}},
    {51, 0x00990af8, "movie/csl/MLVE.sfd", {1}},
    {52, 0x00990b10, "movie/csl/MLVM.sfd", {1}},
    {53, 0x00990b28, "movie/csl/OLV1.sfd", {1}},
    {54, 0x00990b60, "movie/csl/OLV2.sfd", {1}},
    {55, 0x00990b78, "movie/csl/OLV3.sfd", {1}},
    {56, 0x00990b90, "movie/csl/OLV4.sfd", {1}},
    {57, 0x00990ba8, "movie/csl/OLV5.sfd", {1}},
    {58, 0x00990bc0, "movie/csl/OLV6.sfd", {1}},
    {59, 0x00990bd8, "movie/csl/OLV7.sfd", {1}},
    {60, 0x00990bf0, "movie/csl/OLV8.sfd", {1}},
    {61, 0x00990c08, "movie/csl/OLV9.sfd", {1}},
    {62, 0x00990c20, "movie/csl/OLVE.sfd", {1}},
    {72, 0x00990d10, "movie/cs/OSV1.sfd", {1}},
    // EVD193/194 and EVD429 call the blocking 1x interphase route.
    {81, 0x00990de8, "movie/event/eye1.sfd", {1}},
    {82, 0x00990e18, "movie/event/eye2.sfd", {1}},
    {85, 0x00990e80, "movie/op/OP_roll1.sfd", {2}},
    {86, 0x00990e98, "movie/op/OP_roll2.sfd", {2}},
    {87, 0x00990eb0, "movie/op/OP_roll3.sfd", {2}},
    {88, 0x00990ec8, "movie/op/OP_roll4.sfd", {2}},
    {89, 0x00990ee0, "movie/op/OP_roll5.sfd", {2}},
    {90, 0x00990ef8, "movie/op/OP_roll6.sfd", {2}},
    {91, 0x00990f10, "movie/op/OP_roll7.sfd", {2}},
    {92, 0x00990f28, "movie/op/M000_010.sfd", {2}},
    {avan_record, 0x00990f40, "movie/op/avan_at.sfd", {1}, false, true},
    {94, 0x00990f58, "movie/ed/ending20.sfd", {1}},
    {95, 0x00990f88, "movie/ed/ending31.sfd", {1}},
    {96, 0x00990fc0, "movie/ed/ending34.sfd", {1}},
    {97, 0x00990fe8, "movie/event/syu_OP.sfd", {1}, true},
    {98, 0x00991010, "movie/event/syu_OP2.sfd", {1}, true},
    {99, 0x00991038, "movie/event/syu_ED.sfd", {1}},
    {101, 0x00991088, "movie/op0B.sfd", {1}},
    {102, 0x00991098, "movie/AT_OP0D.sfd", {1}, false, true},
};

constexpr const RetailMovie *retail_movie(unsigned record) {
    for (const auto &movie : retail_movies) if (movie.record == record) return &movie;
    return nullptr;
}

struct Frame {
    std::vector<std::uint32_t> pixels; // immutable after handoff; GS CT32, including raw alpha
    std::uint32_t object, picture;    // source metadata, NOT a presentation/ACK token
    std::uint32_t record;
    unsigned source_picture = subtitles::no_picture, source_rate = 0;
    const subtitles::Movie *subtitle_track = nullptr; // immutable admitted subtitle storage
};

namespace source {
inline constexpr std::uint32_t poll_return = 0x0014d034;
inline constexpr std::uint32_t vm_poll_return = 0x00198828;
inline constexpr std::uint32_t vm_movie = 0x00d086d8, vm_object = vm_movie + 8;
inline constexpr unsigned vm_record = 92;
inline constexpr std::uint32_t current_record = 0x00592ac0, movie_table = 0x005922a0;

// Identify the source stream for subtitle selection. The decoder owns the
// actual dimensions; unknown records still publish native movie images.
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

} // namespace ps2::renderer::at1_fmv
