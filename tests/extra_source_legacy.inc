
    const bool cards_child=child==ExtraChild::cards,music_child=child==ExtraChild::music,movie_child=child==ExtraChild::movie,gallery_child=child==ExtraChild::gallery,grathnode_child=child==ExtraChild::grathnode,reyvateil_child=child==ExtraChild::reyvateil,has_child=child!=ExtraChild::none;
    const auto o=extra_session_.object(),p=o+1452;
    if(!extra_session_.ready()||(has_child?!extra_session_.child_pending():extra_session_.child_pending())||!o||
       (has_child?(framework_depth_<2||framework_depth_>(reyvateil_child?5u:cards_child?4u:3u)):framework_depth_!=2)||!range(ram,o,2608)||
       std::uint64_t(o)+2608!=extra_session_.entry()||extra_parent_scope(ram,extra_session_.entry())!=extra_parent_scope_||!extra_parent_scope_)return {};
    const auto &f=framework_[1];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d43f4||f.initial_stage!=0||u32(ram,o+2592)!=0x2d3d0c||u32(ram,o-16)!=0x2d43f4||
       u16(ram,o)!=0||u16(ram,o+2)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d40d4,0x2d4144,0,0x2d4168};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+i*4)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d41c8||u32(ram,o+432)!=0x2d429c)return {};
    constexpr std::uint32_t labels[]={0xa398d0,0xa398e8,0xa39900,0xa39918,0xa39928,0xa39938,0xa79690};
    const auto popup=at1_source_ui::observe_popup(ram,p,{0x895e30,o+2532,{7,1},std::nullopt,labels});
    if(!popup)return {};
    const auto row=popup->selection.row;
    if((cards_child&&row!=0)||(music_child&&row!=6)||(movie_child&&row!=5)||(gallery_child&&row!=4)||(grathnode_child&&row!=3)||(reyvateil_child&&row!=1))return {};
    // Parent availability belongs to the immutable presentation identity.
    return {o,extra_generation_,f.scope,u32(ram,title_session_.object()+2408)};
