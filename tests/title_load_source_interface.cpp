#include "at1_title_source.hpp"
#include "at1_source_title_session.hpp"
#include <array>
#include <cassert>
#include <iostream>
#include <vector>
namespace src=at1::source_ui;
namespace at1_source_ui=ps2::at1_source_ui;
using src::NativeMenuStage;
// Independent frozen legacy reads, not aliases to the extracted implementation.
static bool range(std::span<const std::uint8_t> r,std::uint64_t a,unsigned n){return a&&a+n<=r.size()&&a+n<=32u*1024u*1024u;}
static std::uint32_t u32(std::span<const std::uint8_t> r,std::uint32_t a){if(!range(r,a,4))return 0xffffffffu;return r[a]|(std::uint32_t(r[a+1])<<8)|(std::uint32_t(r[a+2])<<16)|(std::uint32_t(r[a+3])<<24);}
static unsigned u16(std::span<const std::uint8_t> r,std::uint32_t a){return range(r,a,2)?r[a]|(unsigned(r[a+1])<<8):0xffffu;}
struct Legacy {
    unsigned menu_depth_{},framework_depth_{};
    std::array<src::TitleFrameworkWitness,1> framework_{};
    explicit Legacy(const src::TitleLoadSourceContext&c):menu_depth_(c.menu_depth),framework_depth_(c.framework_depth),framework_{c.framework}{}
    std::uint64_t observe(std::span<const std::uint8_t> ram,std::uint32_t entry_stack)const{
#include "title_load_source_legacy.inc"
    }
};
int main(){
    constexpr unsigned O=0x200000,E=O-80;std::vector<std::uint8_t> ram(4*1024*1024);
    auto w16=[&](unsigned p,unsigned v){ram[p]=v;ram[p+1]=v>>8;};
    auto w32=[&](unsigned p,unsigned v){for(unsigned i=0;i<4;++i)ram[p+i]=v>>(8*i);};
    src::TitleLoadSourceContext context{0,1,{O,O,44,0x2d3e60,0}};
    constexpr unsigned callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},{0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    w32(O+2448,0x14377c);w32(O-16,0x2d3e60);w32(E+16,0x13cd18);w16(O,3);w32(O+8,O);w32(O+28,4);w32(O+1032,1);w32(O+2412,1);
    for(unsigned i=0;i<4;++i){w32(O+12+4*i,callbacks[i]);w32(O+32+4*i,stages[i].initialize);w32(O+432+4*i,stages[i].update);}
    w16(O+2378,1);w32(O+2396,1);assert(src::observe_title_load_scope(ram,context,E)==44);
    unsigned checks=0;
    auto check=[&](const src::TitleLoadSourceContext&c,std::size_t size,unsigned entry){
        auto bytes=std::span<const std::uint8_t>(ram.data(),size);assert(src::observe_title_load_scope(bytes,c,entry)==Legacy(c).observe(bytes,entry));++checks;
    };
    for(unsigned p=E;p<O+2464;++p)for(unsigned bit=0;bit<8;++bit){ram[p]^=1u<<bit;check(context,ram.size(),E);ram[p]^=1u<<bit;}
    for(unsigned selected=0;selected<65536;++selected){w16(O+2378,selected);check(context,ram.size(),E);}w16(O+2378,1);
    for(unsigned selected=0;selected<4;++selected)for(unsigned action:{0u,1u,2u,3u,UINT32_MAX}){w16(O+2378,selected);w32(O+2392+selected*4,action);check(context,ram.size(),E);}
    w16(O+2378,1);w32(O+2396,1);assert(src::observe_title_load_scope(ram,context,E)==44);
    for(unsigned size:{0u,E,E+16,E+20,O,O+2463,O+2464})check(context,size,E);
    for(unsigned value:{0u,1u,2u,3u,UINT32_MAX}){
        auto c=context;c.menu_depth=value;check(c,ram.size(),E);c=context;c.framework_depth=value;check(c,ram.size(),E);
        c=context;c.framework.object=value;check(c,ram.size(),E);c=context;c.framework.stack=value;check(c,ram.size(),E);
        c=context;c.framework.scope=value;check(c,ram.size(),E);c=context;c.framework.caller=value;check(c,ram.size(),E);
        c=context;c.framework.initial_stage=value;check(c,ram.size(),E);check(context,ram.size(),value);
    }
    // No readiness/pending/availability fields exist in this source contract.
    std::cout<<"title Load source equivalence PASS: "<<checks<<" observations\n";
}
