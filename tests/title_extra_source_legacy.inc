
    const auto o=title_session_.object();
    if(!title_session_.ready() || !title_session_.child_pending() || !o || menu_depth_ || !framework_depth_ ||
       std::uint64_t(entry)+80!=o || !range(ram,entry,80+2464) || std::uint64_t(o)+2464!=title_session_.entry())return 0;
    const auto &f=framework_[0];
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
