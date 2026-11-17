    const auto o=music_object_;const auto parent=extra_binding(ram,ExtraChild::music);
    if(!music_ready_||!o||!parent.object||parent.scope!=music_parent_scope_||framework_depth_!=3||
       !range(ram,o,4768)||std::uint64_t(o)+4768!=music_entry_stack_||std::uint64_t(music_entry_stack_)+64!=parent.object||
       u32(ram,music_entry_stack_+8)!=0x13cd18||u32(ram,o+4752)!=0x2d435c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d6c4c||f.initial_stage!=0||u32(ram,o-16)!=0x2d6c4c||
       u16(ram,o)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d68e0,0x2d6978,0,0x2d699c};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d6a04||u32(ram,o+432)!=0x2d6b54)return {};
    if(require_map) {
        if(!music_mapped_||u16(ram,o+2)!=0||!music_map_matches(ram))return {};
        const auto g=o+1040,w=g+58;
        if(u32(ram,g+28)!=1||u32(ram,g+36)!=o+3328||u32(ram,g)!=0x434ca0||u32(ram,g+12)!=10||u32(ram,g+24)!=music_rows_.count||u16(ram,w+1024)!=music_rows_.count||u16(ram,w+1026)!=1||
           u16(ram,w+1028)!=0||u16(ram,w+1030)>=music_rows_.count||u16(ram,g+1088)>=music_rows_.count||
           (u16(ram,w+1036)&0x700)!=0x700)return {};
    }
    return {o,music_generation_,f.scope,parent.phase};
