#pragma once
#include "at1_source_ui.hpp"
#include "at1_source_ram_view.hpp"
#include "at1_source_menu_registry.hpp"
#include <cstdint>
#include <optional>
#include <span>
namespace at1::source_ui {
struct TitleFrameworkWitness {
    std::uint32_t object{},stack{};
    std::uint64_t scope{};
    std::uint32_t caller{},initial_stage{};
};
struct TitleSourceContext {
    std::uint32_t object{},entry{};
    bool ready{},child_pending{};
    unsigned menu_depth{},framework_depth{};
    TitleFrameworkWitness framework{};
};
struct TitleSourceObservation {
    std::uint32_t object{};
    std::uint64_t scope{};
    std::uint32_t phase{};
    bool operator==(const TitleSourceObservation&)const=default;
};
inline bool title_frame(SourceRamView ram, unsigned object, const TitleFrameworkWitness &f) {
    return f.object==object && f.stack==object && f.scope && f.caller==0x2d3e60 && !f.initial_stage &&
        ram.range(object,2464) && title_object(object,[&](unsigned at){ return ram.u32(at); }) &&
        ram.u32(object+2448)==0x14377c && ram.u32(object-16)==0x2d3e60;
}

struct TitleRows {
    bool load, extra;
    unsigned selected;
};
inline std::optional<TitleRows> title_rows(SourceRamView ram,unsigned object) {
    if (!ram.range(0xa7720c,1) || !ram.range(0xc3f917,1)) return {};
    const bool load=static_cast<std::int8_t>(ram[0xa7720c])>0, extra=(ram[0xc3f917]&1)!=0;
    const unsigned count=2+unsigned(load)+unsigned(extra);
    const auto selection=ps2::at1_source_ui::observe_selector(ram,object+1348,{count,1,0x700,0x300,true,true});
    if (ram.u32(object+2408)!=count || !selection) return {};
    const auto rows=object+2392;
    if (ram.u32(rows)!=0 || (load && ram.u32(rows+4)!=1) ||
        (extra && ram.u32(rows+4*(1+unsigned(load)))!=2) || ram.u32(rows+4*(count-1))!=3) return {};
    return TitleRows{load,extra,selection->row};
}

inline std::optional<TitleSourceObservation> observe_title_source(SourceRamView ram,const TitleSourceContext &context) {
    const auto o=context.object;
    if (!context.ready || context.child_pending || context.menu_depth || context.framework_depth!=1 ||
        std::uint64_t(o)+2464!=context.entry || !title_frame(ram,o,context.framework) ||
        ram.u32(o+2416)>=1800 || ram.u16(o+2)!=ram.u16(o)) return {};
    if (ram.u16(o)==1 && ram.u32(o+1048)==0x42d830)
        return TitleSourceObservation{o,context.framework.scope,1};
    if (ram.u16(o)!=3) return {};
    const auto rows=title_rows(ram,o);
    if (!rows) return {};
    return TitleSourceObservation{o,context.framework.scope,3u|(unsigned(rows->load)<<8)|(unsigned(rows->extra)<<9)};
}

inline std::uint64_t observe_title_extra_scope(SourceRamView ram,const TitleSourceContext &context,unsigned entry) {
    const auto o=context.object;
    if (!context.ready || !context.child_pending || context.menu_depth || !context.framework_depth ||
        std::uint64_t(entry)+80!=o || !ram.range(entry,80+2464) || std::uint64_t(o)+2464!=context.entry ||
        !title_frame(ram,o,context.framework) || ram.u32(entry+16)!=0x13cd18 ||
        ram.u16(o)!=3 || ram.u16(o+2)!=3) return 0;
    const auto rows=title_rows(ram,o);
    return rows && rows->extra && rows->selected==1+unsigned(rows->load) ? context.framework.scope : 0;
}
struct TitleLoadSourceContext {
    unsigned menu_depth{},framework_depth{};
    TitleFrameworkWitness framework{};
};
inline std::uint64_t observe_title_load_scope(SourceRamView ram,const TitleLoadSourceContext &context,unsigned entry) {
    const auto &f=context.framework;
    const auto o=f.object;
    if (context.menu_depth || context.framework_depth!=1 || std::uint64_t(entry)+80!=o ||
        !title_frame(ram,o,f) || ram.u32(entry+16)!=0x13cd18 || ram.u16(o)!=3 || ram.u32(o+2412)!=1) return 0;
    const auto selected=ram.u16(o+2378);
    return selected<4 && ram.u32(o+2392+selected*4)==1 ? f.scope : 0;
}
}
