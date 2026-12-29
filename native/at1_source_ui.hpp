#pragma once
#include "at1_source_ram_view.hpp"
#include <cstdint>
#include <optional>
#include <span>

namespace ps2::at1_source_ui {
// Read-only descriptions of the shared retail selector/popup structures.
// Observations are data, not input permission: callers retain source/lifetime/ACK gates.
struct PopupSpec {
    std::uint32_t resource{}, records{};
    std::span<const std::uint32_t> labels{};
    std::optional<std::uint32_t> mode{};
    bool enabled_cells{};
};
namespace detail {
inline bool range(::at1::source_ui::SourceRamView ram, std::uint32_t p, std::uint64_t n) {
    return std::uint64_t(p)+n<=ram.size() && std::uint64_t(p)+n<=(std::uint64_t(1)<<32);
}
inline std::uint16_t u16(::at1::source_ui::SourceRamView ram,std::uint32_t p) {
    return std::uint16_t(ram[p])|(std::uint16_t(ram[p+1])<<8);
}
inline std::uint32_t u32(::at1::source_ui::SourceRamView ram,std::uint32_t p) {
    return std::uint32_t(u16(ram,p))|(std::uint32_t(u16(ram,p+2))<<16);
}
}
inline std::optional<unsigned> observe_selector(::at1::source_ui::SourceRamView ram,
        std::uint32_t widget, unsigned rows, unsigned required_flags, bool enabled_cells) {
    // Title and Extra use a single column with one byte per row before the metadata.
    if(!rows || rows>1024 || !detail::range(ram,widget,1040))return {};
    if(detail::u16(ram,widget+1024)!=rows || detail::u16(ram,widget+1026)!=1)return {};
    const auto row=detail::u16(ram,widget+1030);
    const auto column=detail::u16(ram,widget+1028);
    const auto flags=detail::u16(ram,widget+1036);
    if(row>=rows || column!=0 || (flags&0x700u)!=required_flags)return {};
    if(enabled_cells)for(unsigned i=0;i<rows;++i)if((ram[widget+i]&3)!=3)return {};
    return row;
}
inline std::optional<unsigned> observe_popup(::at1::source_ui::SourceRamView ram,
                                            std::uint32_t popup,const PopupSpec &spec) {
    if(spec.labels.empty() || spec.labels.size()>1024 || !detail::range(ram,popup,1080))return {};
    const auto rows=static_cast<unsigned>(spec.labels.size());
    if(detail::u32(ram,popup)!=spec.resource||detail::u32(ram,popup+12)!=rows||
       detail::u32(ram,popup+16)!=1||detail::u32(ram,popup+24)!=spec.records||
       (spec.mode&&detail::u32(ram,popup+20)!=*spec.mode))return {};
    const auto row=observe_selector(ram,popup+28,rows,0x700,spec.enabled_cells);
    if(!row || !detail::range(ram,spec.records,rows*8))return {};
    for(unsigned i=0;i<rows;++i) {
        const auto record=spec.records+i*8;
        if(detail::u16(ram,record)!=3||detail::u16(ram,record+2)!=3||detail::u32(ram,record+4)!=spec.labels[i])return {};
    }
    return row;
}
} // namespace ps2::at1_source_ui
