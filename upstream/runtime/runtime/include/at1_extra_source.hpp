#pragma once
#include "at1_title_source.hpp"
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
}
