#pragma once

#include "ps2/memory.hpp"
#include "at1_ui_coordinates.hpp"
#include <array>
#include <cstdint>

namespace ps2::at1_battle_hud {
// Screen coordinates are 12.4 GS XYZ, still in the original 640-wide raster.
// Undo the 4/3 present stretch about its right edge, not the panel's edge.
constexpr std::uint64_t right_xyz(std::uint64_t xyz) noexcept {
    return ::at1::ui_coordinates::source::wide_gs_xyz(xyz, ::at1::ui_coordinates::source::Anchor::right);
}

namespace detail {
inline constexpr std::uint32_t hp_list = 0x4a2d78, hp_mp_list = 0x4a2f28;
inline constexpr std::uint32_t frame_atlas = 0x49d7c8;
constexpr bool stack(std::uint32_t sp, unsigned bytes) noexcept {
    return sp && !(sp & 15) && sp <= kRamSize - bytes;
}
struct Row { std::uint32_t source; std::uint16_t type; };
inline constexpr std::array rows{
    Row{frame_atlas,11}, Row{0x49d970,0}, Row{0x49da10,0}, Row{0x49da60,20},
    Row{0x49db28,0}, Row{0x49da60,20}, Row{0x49d87c,0}, Row{0xc265b0,42},
    Row{0x49da24,0}, Row{0x49da60,20}, Row{0x49db28,0}, Row{0x49da60,20},
    Row{0x49d87c,0}, Row{0xc265b0,42},
};

// From the 116588 descriptor frame: list loop -> list wrapper -> status card
// -> four-card party HUD -> battle draw. No cursor, action, target or text-atlas
// admission. Both lists have the same HP prefix; the second adds the MP row.
inline bool owns(std::uint32_t sp, std::uint32_t descriptor, unsigned type) noexcept {
    if (descriptor < hp_list || descriptor >= hp_mp_list + rows.size()*48 ||
        !stack(sp, 2376) || ld64(sp+2216)!=0x1163f4 || ld64(sp+2256)!=0x11907c ||
        ld64(sp+2272)!=0x2b8d70 || ld64(sp+2296)!=0x2b9264 || ld64(sp+2368)!=0x1cf4a0)
        return false;
    const auto base = descriptor >= hp_mp_list ? hp_mp_list : hp_list;
    const auto count = base == hp_mp_list ? rows.size() : 8;
    const auto offset = descriptor - base;
    if (offset%48 || offset/48 >= count || rows[offset/48].type != type ||
        ld32(base+16)!=124 || ld32(base+20)!=(base==hp_mp_list ? 76u : 52u) || ld32(base+count*48))
        return false;
    // Verify the whole list shape. HP/MP values, live atlas entry indices,
    // tint, shared texture handles, and bar animation fields can change.
    for (unsigned i=0; i<count; ++i) {
        const auto row = base+i*48;
        if (ld32(row)!=rows[i].source || ld16(row+12)!=rows[i].type) return false;
    }
    return true;
}

// 1fdd0 (type 11) retains its original descriptor in saved s5 and its
// generated frame arguments in the exact parent-local object at +272.
inline bool frame(std::uint32_t sp) noexcept {
    return stack(sp, 224+2376) && ld64(sp+216)==0x11715c &&
           ld32(sp+36)==sp+224+272 && ld32(sp+224+272)==frame_atlas &&
           owns(sp+224,ld32(sp+184),11);
}

inline bool stretched_frame(std::uint32_t sp, std::uint32_t sprite) noexcept {
    // 11fbf0 sets frame argument byte +35 to 1: 11fdd0 then selects
    // 120cec, which stretches the five non-corner quads through
    // 1158f0 (32-byte frame) -> 114ccc (80-byte frame).
    if (sprite<frame_atlas+20 || sprite>frame_atlas+140 ||
        !stack(sp,112+224+2376) || ld64(sp+64)!=0x115928) return false;
    unsigned piece;
    switch (ld64(sp+96)) {
    case 0x120d88: piece=4; break; // center
    case 0x120db8: piece=1; break; // top
    case 0x120de8: piece=7; break; // bottom
    case 0x120e18: piece=3; break; // left
    case 0x120e48: piece=5; break; // right
    default: return false;
    }
    return sprite==frame_atlas+20*piece && frame(sp+112) && ld8(sp+112+224+272+35)==1;
}
} // namespace detail

inline bool panel(std::uint32_t sp, std::uint32_t sprite) noexcept {
    using namespace detail;
    if (sprite==frame_atlas && frame(sp)) return true; // inline middle/side XYZ
    if (stretched_frame(sp,sprite)) return true;
    if (!stack(sp,96) || ld64(sp+48)!=0x114a70) return false;
    const auto consumer = ld64(sp+80);
    if (consumer==0x118b90) {
        const auto descriptor = ld32(sp+40);
        if (!owns(sp+96,descriptor,0)) return false;
        const auto index = static_cast<std::int16_t>(ld16(descriptor+8));
        // Only the character-name row has a live atlas selector; 10 is the
        // original special name. Indices 8/9 belong to the HP/MP labels.
        const bool valid_index = ld32(descriptor)==0x49d970
            ? ((index>=0 && index<8) || index==10) : index==0;
        return valid_index && sprite==ld32(descriptor)+20u*index;
    }
    // Both frame routes issue corners through the shared 114a28 -> 1147e8.
    unsigned corner;
    switch (consumer) {
    case 0x120e94: corner=0; break;
    case 0x120eb4: corner=2; break;
    case 0x120ed4: corner=6; break;
    case 0x120ef4: corner=8; break;
    default: return false;
    }
    return sprite==frame_atlas+20*corner && frame(sp+96);
}

inline bool number_frame(std::uint32_t sp) noexcept {
    // 119a94(4224) -> 119a54(16) -> 11a870(64) -> 11b958(48).
    return detail::stack(sp,4352+2376) && ld64(sp+4216)==0x119a88 && ld64(sp+4224)==0x11a8f4 &&
           ld64(sp+4296)==0x11ba08 && ld64(sp+4336)==0x118248;
}
inline bool number(std::uint32_t sp) noexcept {
    return number_frame(sp) && detail::owns(sp+4352,ld32(sp+4280),20);
}
inline bool burst_number(std::uint32_t sp) noexcept {
    constexpr unsigned base=0x4a2c28;
    if (!number_frame(sp) || ld32(sp+4280)!=base+5*48) return false;
    const auto parent=sp+4352;
    if (ld64(parent+2216)!=0x1163f4 || ld64(parent+2256)!=0x11907c ||
        ld64(parent+2272)!=0x2f5034 || ld64(parent+2304)!=0x2f58b8 || ld32(base+6*48)) return false;
    constexpr std::array burst_rows{
        detail::Row{0x49d698,5}, detail::Row{0x49d6ac,5}, detail::Row{0x49d670,0},
        detail::Row{0x49d684,0}, detail::Row{0x49d7a0,0}, detail::Row{0x49d6d8,20},
    };
    for (unsigned i=0; i<burst_rows.size(); ++i)
        if (ld32(base+i*48)!=burst_rows[i].source || ld16(base+i*48+12)!=burst_rows[i].type) return false;
    return true;
}

inline bool bar(std::uint32_t sp) noexcept {
    // Type 42 -> 124430(32) -> 124484(176) -> 10f6a4(48). Both
    // live and damage/empty edges use these two packet endpoint stores.
    using namespace detail;
    return stack(sp,256+2376) && (ld64(sp+32)==0x1246d8 || ld64(sp+32)==0x12487c) &&
           ld64(sp+200)==0x124458 && ld64(sp+240)==0x118f84 &&
           owns(sp+256,ld32(sp+168),42);
}
} // namespace ps2::at1_battle_hud
