#include "at1_native_memory.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstring>
namespace ps2::at1_native_memory {
unsigned fill_blocks(Cpu &c) {
    if(g_watch_on || c.budget<7)return 0;
    const auto pointer=c.r[7].d[0],remaining=c.r[6].d[0];
    // Keep code/low-memory destinations on the original store path. The upper
    // boundary includes the pinned retail text/init/fini/VU-code sections.
    if(pointer<0x3e6d30 || pointer>=kRamSize || (pointer&15) ||
       remaining<64 || remaining>kRamSize-pointer)return 0;
    constexpr unsigned words[]{0x7ce80000,0x24c6ffe0,0x24e70010,0x2cc20020,0x7ce80000,0x1040fffa,0x24e70010};
    for(unsigned i=0;i<7;++i){unsigned value;std::memcpy(&value,g_ram+0x3d5bb8+i*4,4);if(value!=words[i])return 0;}
    const unsigned byte=c.r[8].b[0];
    for(unsigned i=1;i<16;++i)if(c.r[8].b[i]!=byte)return 0;
    const unsigned chunks=std::min({256u,unsigned(c.budget)/7,unsigned((remaining-32)/32)});
    if(!chunks)return 0;
    const unsigned bytes=chunks*32;
    scene_registry_revision::written(unsigned(pointer),bytes);
    std::memset(g_ram+pointer,byte,bytes);
    c.r[6].sd[0]=static_cast<std::int32_t>(remaining-bytes);
    c.r[7].sd[0]=static_cast<std::int32_t>(pointer+bytes);
    c.r[2].d[0]=0;
    c.budget-=static_cast<int>(chunks*7);
    return chunks;
}
}
