#pragma once
#include <array>
#include <cstdint>
#include <vector>

// A title screen including the two unlock flags and its actual selectable rows.
struct TitleMenuMemory {
    static constexpr unsigned title = 0x200000;
    std::vector<std::uint8_t> ram = std::vector<std::uint8_t>(16*1024*1024);

    void u16(unsigned address,unsigned value) {
        ram[address]=value;
        ram[address+1]=value>>8;
    }
    void u32(unsigned address,unsigned value) {
        for(unsigned i=0;i<4;++i)ram[address+i]=value>>(8*i);
    }
    void open(std::uint8_t load,std::uint8_t extra) {
        constexpr std::array callbacks{0x2d333c,0x2d3448,0,0x2d3504};
        constexpr std::array start{0x2d379c,0x2d3834,0x2d3940,0x2d3a00};
        constexpr std::array update{0x2d37f4,0x2d3868,0x2d395c,0x2d3bec};
        u32(title+2448,0x14377c);
        u32(title-16,0x2d3e60);
        u32(title-64,0x13cd18);
        u16(title,3);u16(title+2,3);u32(title+8,title);
        u32(title+28,4);u32(title+1032,1);
        for(unsigned i=0;i<4;++i) {
            u32(title+12+4*i,callbacks[i]);u32(title+32+4*i,start[i]);u32(title+432+4*i,update[i]);
        }
        ram[0xa7720c]=load;ram[0xc3f917]=extra;
        unsigned count=0;
        const auto add=[&](unsigned action) {ram[title+1348+count]=3;u32(title+2392+4*count++,action);};
        add(0);if(load && load<128)add(1);if(extra&1)add(2);add(3);
        u32(title+2408,count);u16(title+2372,count);u16(title+2374,1);u16(title+2384,0x300);
        select(0);
    }
    void select(unsigned row) { u16(title+2378,row); }
};
