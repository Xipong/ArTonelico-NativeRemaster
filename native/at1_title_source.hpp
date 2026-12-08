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
namespace title_detail {
inline bool range(std::span<const std::uint8_t> r,std::uint64_t a,unsigned n){return SourceRamView(r).range(a,n);}
inline std::uint32_t u32(std::span<const std::uint8_t> r,std::uint32_t a){return SourceRamView(r).u32(a);}
inline unsigned u16(std::span<const std::uint8_t> r,std::uint32_t a){return SourceRamView(r).u16(a);}
}
// Read-only source observation, not an input lease. No Coordinator/CPU/render dependency.
inline std::optional<TitleSourceObservation> observe_title_source(std::span<const std::uint8_t> ram,const TitleSourceContext&context){
    using title_detail::range;using title_detail::u32;using title_detail::u16;
    namespace at1_source_ui=ps2::at1_source_ui;

    const auto o=context.object;
    if(!context.ready || context.child_pending || !o || context.menu_depth || context.framework_depth!=1 ||
       !range(ram,o,2464) || std::uint64_t(o)+2464!=context.entry)return std::nullopt;
    const auto &f=context.framework;
    if(f.object!=o || f.stack!=o || !f.scope || f.caller!=0x2d3e60 || f.initial_stage!=0 ||
       u32(ram,o+2448)!=0x14377c || u32(ram,o-16)!=0x2d3e60 ||
       (u16(ram,o)!=1 && u16(ram,o)!=3) || u16(ram,o+2)!=u16(ram,o) || u32(ram,o+2416)>=1800 || u32(ram,o+8)!=o || u32(ram,o+28)!=4 || u32(ram,o+1032)!=1)return std::nullopt;
    constexpr std::uint32_t callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},{0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    for(unsigned i=0;i<4;++i)
        if(u32(ram,o+12+i*4)!=callbacks[i] || u32(ram,o+32+i*4)!=stages[i].initialize || u32(ram,o+432+i*4)!=stages[i].update)return std::nullopt;
    // Stage 1 shows the single Press Start widget before the row selector exists.
    if(u16(ram,o)==1) {
        if(u32(ram,o+1048)!=0x42d830)return std::nullopt;
        return TitleSourceObservation{o,f.scope,1u};
    }
    if(!range(ram,0xa7720c,1)||!range(ram,0xc3f917,1))return std::nullopt;
    const bool load=static_cast<std::int8_t>(ram[0xa7720c])>0, extra=(ram[0xc3f917]&1)!=0;
    const unsigned count=2+unsigned(load)+unsigned(extra),w=o+1348;
    const auto selection=at1_source_ui::observe_selector(ram,w,{count,1,0x700,0x300,true,true});
    if(u32(ram,o+2408)!=count || !selection)return std::nullopt;
    unsigned row=0;
    if(u32(ram,o+2392+4*row++)!=0)return std::nullopt;
    if(load && u32(ram,o+2392+4*row++)!=1)return std::nullopt;
    if(extra && u32(ram,o+2392+4*row++)!=2)return std::nullopt;
    if(u32(ram,o+2392+4*row)!=3)return std::nullopt;
    // Dynamic availability is immutable for an acknowledged presentation.
    return TitleSourceObservation{o,f.scope,3u|(unsigned(load)<<8)|(unsigned(extra)<<9)};

}
// Source-qualified Title->Extra parent identity, not an input lease.
inline std::uint64_t observe_title_extra_scope(std::span<const std::uint8_t> ram,const TitleSourceContext&context,std::uint32_t entry){
    using title_detail::range;using title_detail::u32;using title_detail::u16;
    namespace at1_source_ui=ps2::at1_source_ui;

    const auto o=context.object;
    if(!context.ready || !context.child_pending || !o || context.menu_depth || !context.framework_depth ||
       std::uint64_t(entry)+80!=o || !range(ram,entry,80+2464) || std::uint64_t(o)+2464!=context.entry)return 0;
    const auto &f=context.framework;
    if(f.object!=o || f.stack!=o || !f.scope || f.caller!=0x2d3e60 || f.initial_stage!=0 ||
       u32(ram,entry+16)!=0x13cd18 || u32(ram,o-16)!=0x2d3e60 || u32(ram,o+2448)!=0x14377c ||
       u16(ram,o)!=3 || u16(ram,o+2)!=3 || u32(ram,o+8)!=o || u32(ram,o+28)!=4 || u32(ram,o+1032)!=1)return 0;
    constexpr std::uint32_t callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},{0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+i*4)!=callbacks[i] || u32(ram,o+32+i*4)!=stages[i].initialize || u32(ram,o+432+i*4)!=stages[i].update)return 0;
    if(!range(ram,0xa7720c,1)||!range(ram,0xc3f917,1)||!(ram[0xc3f917]&1))return 0;
    const bool load=static_cast<std::int8_t>(ram[0xa7720c])>0;
    const unsigned count=3+unsigned(load),w=o+1348;
    const auto selection=at1_source_ui::observe_selector(ram,w,{count,1,0x700,0x300,true,true});
    if(u32(ram,o+2408)!=count || !selection || selection->row!=1+unsigned(load))return 0;
    unsigned row=0;if(u32(ram,o+2392+4*row++)!=0)return 0;
    if(load&&u32(ram,o+2392+4*row++)!=1)return 0;
    if(u32(ram,o+2392+4*row++)!=2 || u32(ram,o+2392+4*row)!=3)return 0;
    return f.scope;
}
struct TitleLoadSourceContext {
    unsigned menu_depth{},framework_depth{};
    TitleFrameworkWitness framework{};
};
// Load origin uses the original framework identity, not root-session readiness.
inline std::uint64_t observe_title_load_scope(std::span<const std::uint8_t> ram,const TitleLoadSourceContext&context,std::uint32_t entry_stack){
    using title_detail::range;using title_detail::u32;using title_detail::u16;

    if(context.menu_depth || context.framework_depth!=1) return 0;
    const auto &f=context.framework;const auto o=f.object;
    if(!f.scope || f.stack!=o || f.caller!=0x2d3e60 || f.initial_stage!=0 ||
       std::uint64_t(entry_stack)+80!=o || !range(ram,o,2464) ||
       u32(ram,o+2448)!=0x14377c || u32(ram,o-16)!=0x2d3e60 || u32(ram,entry_stack+16)!=0x13cd18 ||
       u16(ram,o)!=3 || u32(ram,o+8)!=o || u32(ram,o+28)!=4 || u32(ram,o+1032)!=1 || u32(ram,o+2412)!=1) return 0;
    constexpr std::uint32_t callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},{0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    for(unsigned i=0;i<4;++i)
        if(u32(ram,o+12+i*4)!=callbacks[i] || u32(ram,o+32+i*4)!=stages[i].initialize || u32(ram,o+432+i*4)!=stages[i].update) return 0;
    const auto selected=u16(ram,o+2378);
    if(selected>=4 || u32(ram,o+2392+selected*4)!=1) return 0;
    return f.scope;
}
}
