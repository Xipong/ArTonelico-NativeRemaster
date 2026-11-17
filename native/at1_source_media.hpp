#pragma once
#include "at1_source_ram_view.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace at1::source_ui {
// Native descriptions of the retail Extra media lists. These observations do
// not grant input ownership: the coordinator still authenticates the source
// lifetime, framework stack and presentation before accepting an action.
template<class Entry, std::size_t Capacity>
struct MediaRows {
    std::uint32_t count{};
    std::array<Entry,Capacity> entries{};
    bool operator==(const MediaRows &) const = default;
};
struct MusicRow {
    std::uint16_t ordinal{};
    std::uint32_t label{},track{};
    bool operator==(const MusicRow &) const = default;
};
using MusicRows = MediaRows<MusicRow,99>;
struct MovieRow {
    std::uint16_t ordinal{};
    std::uint32_t label{},track{},music{},sound{};
    bool operator==(const MovieRow &) const = default;
};
using MovieRows = MediaRows<MovieRow,23>;
struct GalleryRow {
    std::uint16_t ordinal{};
    std::uint32_t label{},resource{};
    std::uint16_t type{};
    std::uint32_t tail{};
    bool operator==(const GalleryRow &) const = default;
};
using GalleryRows = MediaRows<GalleryRow,60>;

inline std::optional<MusicRows> observe_music_rows(std::span<const std::uint8_t> ram,
                                                  std::uint32_t object) {
    const SourceRamView memory(ram);
    if(!memory.range(object,4768)||!memory.range(0xc3f8a8,99)||!memory.range(0x8963d0,99*16))return {};
    const auto count=memory.u32(object+4740);
    if(!count||count>99)return {};
    MusicRows result;result.count=count;
    unsigned row=0;
    for(unsigned i=0;i<99;++i)if(ram[0xc3f8a8+i]) {
        if(row>=count||memory.u16(object+4540+2*row)!=i||memory.u16(object+3328+8*row)!=0||
           memory.u16(object+3330+8*row)!=3)return {};
        const auto label=memory.u32(0x8963d0+16*i),track=memory.u32(0x8963d4+16*i);
        if(!memory.range(label,1)||memory.u32(object+3332+8*row)!=label)return {};
        result.entries[row++]={static_cast<std::uint16_t>(i),label,track};
    }
    if(row!=count)return {};
    return result;
}

inline std::optional<MovieRows> observe_movie_rows(std::span<const std::uint8_t> ram,
                                                  std::uint32_t object) {
    const SourceRamView memory(ram);
    if(!memory.range(object,4000)||!memory.range(0xc3f887,23)||!memory.range(0x896a00,23*16))return {};
    const auto count=memory.u32(object+3976);
    if(!count||count>23)return {};
    MovieRows result;result.count=count;
    unsigned row=0;
    for(unsigned i=0;i<23;++i)if(i==0||ram[0xc3f887+i]) {
        if(row>=count||memory.u16(object+3928+2*row)!=i||memory.u16(object+3328+8*row)!=0||
           memory.u16(object+3330+8*row)!=3)return {};
        const auto label=memory.u32(0x896a00+16*i);
        if(!memory.range(label,1)||memory.u32(object+3332+8*row)!=label)return {};
        result.entries[row++]={static_cast<std::uint16_t>(i),label,memory.u32(0x896a04+16*i),
            memory.u32(0x896a08+16*i),memory.u32(0x896a0c+16*i)};
    }
    if(row!=count)return {};
    return result;
}

inline std::optional<GalleryRows> observe_gallery_rows(std::span<const std::uint8_t> ram,
                                                      std::uint32_t object) {
    const SourceRamView memory(ram);
    if(!memory.range(object,4160)||!memory.range(0xc3f823,60)||!memory.range(0x896b70,60*12))return {};
    const auto count=memory.u32(object+4140);
    if(!count||count>60)return {};
    GalleryRows result;result.count=count;
    unsigned row=0;
    for(unsigned i=0;i<60;++i)if(memory.u16(0x896b76+12*i)==1||ram[0xc3f823+i]) {
        if(row>=count||memory.u16(object+4020+2*row)!=i||memory.u16(object+3328+8*row)!=0||
           memory.u16(object+3330+8*row)!=3)return {};
        const auto label=memory.u32(0x896b70+12*i),resource=memory.u16(0x896b74+12*i);
        if(!memory.range(label,1)||resource>32767||memory.u32(object+3332+8*row)!=label)return {};
        result.entries[row++]={static_cast<std::uint16_t>(i),label,resource,
            static_cast<std::uint16_t>(memory.u16(0x896b76+12*i)),memory.u32(0x896b78+12*i)};
    }
    if(row!=count)return {};
    return result;
}
}
