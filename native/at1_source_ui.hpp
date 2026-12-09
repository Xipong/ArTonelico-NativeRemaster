#pragma once
#include "at1_source_ram_view.hpp"
#include <cstdint>
#include <optional>
#include <span>

namespace ps2::at1_source_ui {
// Read-only descriptions of the shared retail selector/popup structures.
// Observations are data, not input permission: callers retain source/lifetime/ACK gates.
struct SelectorSpec {
    std::uint32_t rows{}, columns{};
    std::uint16_t flags_mask{0x700}, flags_value{0x700};
    bool first_column{true}, enabled_cells{};
};
struct Selection {
    std::uint16_t row{}, column{}, flags{};
    std::uint32_t cell{};
    bool operator==(const Selection &) const = default;
};
struct PopupSpec {
    std::uint32_t resource{}, records{};
    SelectorSpec selector{};
    std::optional<std::uint32_t> mode{};
    std::span<const std::uint32_t> labels{};
};
struct Popup {
    Selection selection{};
    std::uint32_t selected_label{};
    bool operator==(const Popup &) const = default;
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
inline std::optional<Selection> observe_selector(::at1::source_ui::SourceRamView ram,
                                                std::uint32_t widget, const SelectorSpec &spec) {
    // The selector reserves exactly 1024 bytes for per-cell state before its metadata.
    const auto cells=std::uint64_t(spec.rows)*spec.columns;
    if(!spec.rows||!spec.columns||spec.rows>65535||spec.columns>65535||cells>1024||
       !detail::range(ram,widget,1040))return {};
    if(detail::u16(ram,widget+1024)!=spec.rows||detail::u16(ram,widget+1026)!=spec.columns)return {};
    Selection value{detail::u16(ram,widget+1030),detail::u16(ram,widget+1028),detail::u16(ram,widget+1036),0};
    if(value.row>=spec.rows||value.column>=spec.columns||(spec.first_column&&value.column!=0)||
       (value.flags&spec.flags_mask)!=spec.flags_value)return {};
    if(spec.enabled_cells)for(std::uint32_t i=0;i<cells;++i)if((ram[widget+i]&3)!=3)return {};
    value.cell=value.row*spec.columns+value.column;
    return value;
}
inline std::optional<Popup> observe_popup(::at1::source_ui::SourceRamView ram,
                                         std::uint32_t popup,const PopupSpec &spec) {
    if(!detail::range(ram,popup,1080))return {};
    if(detail::u32(ram,popup)!=spec.resource||detail::u32(ram,popup+12)!=spec.selector.rows||
       detail::u32(ram,popup+16)!=spec.selector.columns||detail::u32(ram,popup+24)!=spec.records||
       (spec.mode&&detail::u32(ram,popup+20)!=*spec.mode))return {};
    const auto selection=observe_selector(ram,popup+28,spec.selector);
    if(!selection)return {};
    const auto cells=std::uint64_t(spec.selector.rows)*spec.selector.columns;
    if(!spec.labels.empty()) {
        if(spec.labels.size()!=cells||!detail::range(ram,spec.records,cells*8))return {};
        for(std::uint32_t i=0;i<cells;++i) {
            const auto record=spec.records+i*8;
            if(detail::u16(ram,record)!=3||detail::u16(ram,record+2)!=3||detail::u32(ram,record+4)!=spec.labels[i])return {};
        }
    }
    return Popup{*selection,spec.labels.empty()?0u:spec.labels[selection->cell]};
}
} // namespace ps2::at1_source_ui
