#pragma once
#include "at1_title_source.hpp"
#include "at1_source_media.hpp"
namespace at1::source_ui {
enum class ExtraChild { none, cards, music, movie, gallery, grathnode, reyvateil };
struct ExtraSourceContext {
    std::uint32_t object{},entry{};
    bool ready{},child_pending{};
    std::uint64_t parent_scope{};
    TitleSourceContext title{};
    TitleFrameworkWitness framework{};
};
struct ExtraSourceObservation {
    std::uint32_t object{};
    std::uint64_t scope{};
    std::uint32_t phase{};
    bool operator==(const ExtraSourceObservation&)const=default;
};
// Read-only source observation; native generations and input leases stay outside.
inline std::optional<ExtraSourceObservation> observe_extra_source(std::span<const std::uint8_t> ram,const ExtraSourceContext&context,ExtraChild child=ExtraChild::none){
    using title_detail::range;using title_detail::u32;using title_detail::u16;
    namespace at1_source_ui=ps2::at1_source_ui;

    if(child<ExtraChild::none || child>ExtraChild::reyvateil)return {};
    const bool cards_child=child==ExtraChild::cards,music_child=child==ExtraChild::music,movie_child=child==ExtraChild::movie,gallery_child=child==ExtraChild::gallery,grathnode_child=child==ExtraChild::grathnode,reyvateil_child=child==ExtraChild::reyvateil,has_child=child!=ExtraChild::none;
    const auto o=context.object,p=o+1452;
    if(!context.ready||(has_child?!context.child_pending:context.child_pending)||!o||
       (has_child?(context.title.framework_depth<2||context.title.framework_depth>(reyvateil_child?5u:cards_child?4u:3u)):context.title.framework_depth!=2)||!range(ram,o,2608)||
       std::uint64_t(o)+2608!=context.entry||observe_title_extra_scope(ram,context.title,context.entry)!=context.parent_scope||!context.parent_scope)return std::nullopt;
    const auto &f=context.framework;
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d43f4||f.initial_stage!=0||u32(ram,o+2592)!=0x2d3d0c||u32(ram,o-16)!=0x2d43f4||
       u16(ram,o)!=0||u16(ram,o+2)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return std::nullopt;
    constexpr std::uint32_t cb[]={0x2d40d4,0x2d4144,0,0x2d4168};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+i*4)!=cb[i])return std::nullopt;
    if(u32(ram,o+32)!=0x2d41c8||u32(ram,o+432)!=0x2d429c)return std::nullopt;
    constexpr std::uint32_t labels[]={0xa398d0,0xa398e8,0xa39900,0xa39918,0xa39928,0xa39938,0xa79690};
    const auto popup=at1_source_ui::observe_popup(ram,p,{0x895e30,o+2532,{7,1},std::nullopt,labels});
    if(!popup)return std::nullopt;
    const auto row=popup->selection.row;
    if((cards_child&&row!=0)||(music_child&&row!=6)||(movie_child&&row!=5)||(gallery_child&&row!=4)||(grathnode_child&&row!=3)||(reyvateil_child&&row!=1))return std::nullopt;
    // Parent availability belongs to the immutable presentation identity.
    return ExtraSourceObservation{o,f.scope,u32(ram,context.title.object+2408)};
}

struct MusicSourceContext {
    std::uint32_t object{},entry{};
    bool ready{},mapped{};
    std::uint64_t parent_scope{};
    unsigned framework_depth{};
    ExtraSourceObservation parent{};
    TitleFrameworkWitness framework{};
};
// Authenticates source shape against a previously captured immutable row map.
// It neither changes lifecycle state nor grants a generation or input lease.
// require_map=false is the existing constructor/reinitialization observation.
inline std::optional<ExtraSourceObservation> observe_music_source(
        std::span<const std::uint8_t> ram,const MusicSourceContext &context,
        const MusicRows &rows,bool require_map=true) {
    using title_detail::range;using title_detail::u32;using title_detail::u16;
    const auto o=context.object;const auto &parent=context.parent;
    const auto rows_match=[&] {
        const auto observed=observe_music_rows(ram,o);
        return observed && *observed==rows;
    };
    if(!context.ready||!o||!parent.object||!context.parent_scope||parent.scope!=context.parent_scope||context.framework_depth!=3||
       !range(ram,o,4768)||std::uint64_t(o)+4768!=context.entry||std::uint64_t(context.entry)+64!=parent.object||
       u32(ram,context.entry+8)!=0x13cd18||u32(ram,o+4752)!=0x2d435c)return {};
    const auto &f=context.framework;
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d6c4c||f.initial_stage!=0||u32(ram,o-16)!=0x2d6c4c||
       u16(ram,o)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d68e0,0x2d6978,0,0x2d699c};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d6a04||u32(ram,o+432)!=0x2d6b54)return {};
    if(require_map) {
        if(!context.mapped||u16(ram,o+2)!=0||!rows_match())return {};
        const auto g=o+1040,w=g+58;
        if(u32(ram,g+28)!=1||u32(ram,g+36)!=o+3328||u32(ram,g)!=0x434ca0||u32(ram,g+12)!=10||u32(ram,g+24)!=rows.count||u16(ram,w+1024)!=rows.count||u16(ram,w+1026)!=1||
           u16(ram,w+1028)!=0||u16(ram,w+1030)>=rows.count||u16(ram,g+1088)>=rows.count||
           (u16(ram,w+1036)&0x700)!=0x700)return {};
    }
    return ExtraSourceObservation{o,f.scope,parent.phase};
}
}
