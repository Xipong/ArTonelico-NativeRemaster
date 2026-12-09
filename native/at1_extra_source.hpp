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
inline std::optional<ExtraSourceObservation> observe_extra_source(SourceRamView ram,const ExtraSourceContext&context,ExtraChild child=ExtraChild::none){
    namespace at1_source_ui=ps2::at1_source_ui;

    if(child<ExtraChild::none || child>ExtraChild::reyvateil)return {};
    const bool cards_child=child==ExtraChild::cards,music_child=child==ExtraChild::music,movie_child=child==ExtraChild::movie,gallery_child=child==ExtraChild::gallery,grathnode_child=child==ExtraChild::grathnode,reyvateil_child=child==ExtraChild::reyvateil,has_child=child!=ExtraChild::none;
    const auto o=context.object,p=o+1452;
    if(!context.ready||(has_child?!context.child_pending:context.child_pending)||!o||
       (has_child?(context.title.framework_depth<2||context.title.framework_depth>(reyvateil_child?5u:cards_child?4u:3u)):context.title.framework_depth!=2)||!ram.range(o,2608)||
       std::uint64_t(o)+2608!=context.entry||observe_title_extra_scope(ram,context.title,context.entry)!=context.parent_scope||!context.parent_scope)return std::nullopt;
    const auto &f=context.framework;
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d43f4||f.initial_stage!=0||ram.u32(o+2592)!=0x2d3d0c||ram.u32(o-16)!=0x2d43f4||
       ram.u16(o)!=0||ram.u16(o+2)!=0||ram.u32(o+8)!=o||ram.u32(o+28)!=1||ram.u32(o+1032)!=1)return std::nullopt;
    constexpr std::uint32_t cb[]={0x2d40d4,0x2d4144,0,0x2d4168};
    for(unsigned i=0;i<4;++i)if(ram.u32(o+12+i*4)!=cb[i])return std::nullopt;
    if(ram.u32(o+32)!=0x2d41c8||ram.u32(o+432)!=0x2d429c)return std::nullopt;
    constexpr std::uint32_t labels[]={0xa398d0,0xa398e8,0xa39900,0xa39918,0xa39928,0xa39938,0xa79690};
    const auto popup=at1_source_ui::observe_popup(ram,p,{0x895e30,o+2532,{7,1},std::nullopt,labels});
    if(!popup)return std::nullopt;
    const auto row=popup->selection.row;
    if((cards_child&&row!=0)||(music_child&&row!=6)||(movie_child&&row!=5)||(gallery_child&&row!=4)||(grathnode_child&&row!=3)||(reyvateil_child&&row!=1))return std::nullopt;
    // Parent availability belongs to the immutable presentation identity.
    return ExtraSourceObservation{o,f.scope,ram.u32(context.title.object+2408)};
}

struct ExtraChildSites {
    ExtraChild child;
    unsigned bytes, parent_return, enter, ready, leave;
};
inline constexpr ExtraChildSites music_sites{ExtraChild::music,4768,0x2d435c,0x2d6bdc,0x2d6c40,0x2d6c54};
inline constexpr ExtraChildSites movie_sites{ExtraChild::movie,4000,0x2d434c,0x2d7034,0x2d7098,0x2d70ac};
inline constexpr ExtraChildSites gallery_sites{ExtraChild::gallery,4160,0x2d433c,0x2d75f4,0x2d7658,0x2d7674};
inline constexpr ExtraChildSites grathnode_sites{ExtraChild::grathnode,27920,0x2d432c,0x2d685c,0x2d68c0,0x2d68d4};
inline constexpr ExtraChildSites reyvateil_sites{ExtraChild::reyvateil,7168,0x2d430c,0x2d5984,0x2d5a60,0x2d5a74};

struct ExtraChildFrame {
    unsigned object{},entry{};
    std::uint64_t parent_scope{};
    bool ready{},mapped{};

    bool matches(SourceRamView ram,const ExtraChildSites &sites,unsigned parent,std::uint64_t scope) const {
        return ready && object && parent && parent_scope && parent_scope==scope &&
            ram.range(object,sites.bytes) && std::uint64_t(object)+sites.bytes==entry &&
            std::uint64_t(entry)+64==parent && ram.u32(entry+8)==0x13cd18 &&
            ram.u32(object+sites.bytes-16)==sites.parent_return;
    }
};
struct MediaSourceContext {
    const ExtraChildFrame &frame;
    bool child_pending;
    unsigned framework_depth{};
    ExtraSourceObservation parent{};
    TitleFrameworkWitness framework{};
};
struct MediaMenu {
    const ExtraChildSites &sites;
    Owner owner;
    unsigned caller,rows_ready,draw_end;
    std::array<unsigned,4> callbacks;
    NativeMenuStage stage;
};
inline constexpr MediaMenu music_menu{music_sites,Owner::music_hall,0x2d6c4c,0x2d6b44,0x2d69f0,
    {0x2d68e0,0x2d6978,0,0x2d699c},{0x2d6a04,0x2d6b54}};
inline constexpr MediaMenu movie_menu{movie_sites,Owner::movie_theater,0x2d70a4,0x2d6f00,0x2d6db0,
    {0x2d6cd0,0x2d6d5c,0,0x2d6d64},{0x2d6dc4,0x2d6f10}};

template<class Rows>
std::optional<ExtraSourceObservation> observe_media_source(SourceRamView ram,const MediaSourceContext &c,
        const MediaMenu &menu,const Rows &rows,std::optional<Rows> (*read_rows)(SourceRamView,unsigned),bool require_map) {
    const auto o=c.frame.object;const auto &f=c.framework;
    if (!c.frame.matches(ram,menu.sites,c.parent.object,c.parent.scope) || c.framework_depth!=3 ||
        f.object!=o || f.stack!=o || !f.scope || f.caller!=menu.caller || f.initial_stage || ram.u32(o-16)!=menu.caller ||
        ram.u16(o)!=0 || ram.u32(o+8)!=o || ram.u32(o+28)!=1 || ram.u32(o+1032)!=1) return {};
    for (unsigned i=0;i<menu.callbacks.size();++i)
        if (ram.u32(o+12+4*i)!=menu.callbacks[i]) return {};
    if (ram.u32(o+32)!=menu.stage.initialize || ram.u32(o+432)!=menu.stage.update) return {};
    if (require_map) {
        if (!c.frame.mapped || c.child_pending || ram.u16(o+2)!=0 || read_rows(ram,o)!=rows) return {};
        const auto g=o+1040,w=g+58;
        if (ram.u32(g+28)!=1 || ram.u32(g+36)!=o+3328 || ram.u32(g)!=0x434ca0 ||
            ram.u32(g+12)!=10 || ram.u32(g+24)!=rows.count || ram.u16(w+1024)!=rows.count || ram.u16(w+1026)!=1 ||
            ram.u16(w+1028)!=0 || ram.u16(w+1030)>=rows.count || ram.u16(g+1088)>=rows.count ||
            (ram.u16(w+1036)&0x700)!=0x700) return {};
    }
    return ExtraSourceObservation{o,f.scope,c.parent.phase};
}
}
