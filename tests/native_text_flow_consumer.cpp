// Exercise the actual dialogue adapter, with RAM/metrics as explicit inputs.
// Unused configure/render/allocator sections are removed at link time; no mocks
// replace the production planner or the source control parser.
#include "../native/at1_text_overlay.cpp"
#include <cassert>
#include <iostream>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){std::abort();}
std::uint8_t slow_ld8(std::uint32_t){std::abort();}
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
}
int main() {
    using namespace ps2;using namespace ps2::at1_text;
    constexpr unsigned text=0x150000;
    auto put16=[](unsigned p,unsigned v){g_ram[p]=v;g_ram[p+1]=v>>8;};
    put16(text+22,24);put16(text+24,24);put16(text+28,2);
    put16(text+174,100);put16(text+176,100);g_ram[text+30]=1;
    config.metrics.fill({10,10});config.metrics[kRussianCount]={4,0};config.blank={4,0};
    Target t;t.version=3;t.virtual_ascii=true;
    t.replacement={0x84,0x50,0xf0,0x40,'C','L','R','E',0x84,0x51,0x84,0x52,0};
    auto out=plan_layout(t,text);
    assert((out.layout==Bytes{0x84,0x50,0xf0,0x40,'C','R','C','L','R','E',0x84,0x51,0x84,0x52,0}));
    assert((out.offsets==std::vector<std::uint32_t>{0,2,10,12}));
    assert((out.advances==std::vector<std::uint32_t>{10,4,10,10}));
    assert(out.d==24 && out.h==24 && out.v==2 && out.metric);
    // The source adapter retains the existing geometry guard before planning.
    put16(text+26,1);bool refused=false;
    try{plan_layout(t,text);}catch(const std::runtime_error&){refused=true;}
    assert(refused);
    std::cout<<"PASS actual native dialogue adapter -> measured flow\n";
}
