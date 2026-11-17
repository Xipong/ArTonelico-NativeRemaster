
    if(menu_depth_ || framework_depth_!=1) return 0;
    const auto &f=framework_[0];const auto o=f.object;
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
