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
struct LegacyBinding {std::uint32_t object{};std::uint64_t generation{},scope{};std::uint32_t phase{};};
struct Legacy {
    src::SourceModalSession title_session_;
    unsigned menu_depth_{},framework_depth_{};
    std::uint64_t title_generation_{17};
    std::array<src::TitleFrameworkWitness,1> framework_{};
    explicit Legacy(const src::TitleSourceContext&c):menu_depth_(c.menu_depth),framework_depth_(c.framework_depth),framework_{c.framework}{
        title_session_.begin(c.object,c.entry);title_session_.mark_ready(c.ready);if(c.child_pending)title_session_.suspend_child();
    }
    std::uint64_t observe(std::span<const std::uint8_t> ram,std::uint32_t entry)const{
#include "title_extra_source_legacy.inc"
    }
};
int main(){
    constexpr std::uint32_t O=0x200000;std::vector<std::uint8_t> ram(16*1024*1024);
    auto w16=[&](unsigned p,unsigned v){ram[p]=v;ram[p+1]=v>>8;};
    auto w32=[&](unsigned p,unsigned v){for(unsigned i=0;i<4;++i)ram[p+i]=v>>(8*i);};
    src::TitleSourceContext ctx{O,O+2464,true,true,0,1,{O,O,44,0x2d3e60,0}};
    constexpr unsigned callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},{0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    auto fixture=[&](std::uint8_t available,std::uint8_t extra){
        for(unsigned i=0;i<2464;++i)ram[O+i]=0;
        w32(O+2448,0x14377c);w32(O-16,0x2d3e60);w16(O,3);w16(O+2,3);w32(O+8,O);w32(O+28,4);w32(O+1032,1);
        for(unsigned i=0;i<4;++i){w32(O+12+4*i,callbacks[i]);w32(O+32+4*i,stages[i].initialize);w32(O+432+4*i,stages[i].update);}
        ram[0xa7720c]=available;ram[0xc3f917]=extra;
        const bool load=static_cast<std::int8_t>(available)>0;unsigned count=2+unsigned(load)+unsigned(extra&1),row=0;
        w32(O+2408,count);w16(O+1348+1024,count);w16(O+1348+1026,1);w16(O+1348+1036,0x300);
        for(unsigned i=0;i<count;++i)ram[O+1348+i]=3;
        w32(O+2392+4*row++,0);if(load)w32(O+2392+4*row++,1);if(extra&1)w32(O+2392+4*row++,2);w32(O+2392+4*row,3);
    };
    unsigned checks=0;
    auto check=[&](const src::TitleSourceContext&c,std::size_t size,std::uint32_t entry=0x200000-80){
        auto view=std::span<const std::uint8_t>(ram.data(),size);auto a=src::observe_title_extra_scope(view,c,entry);auto b=Legacy(c).observe(view,entry);
        assert(a==b);++checks;
    };
    for(unsigned load:{0u,1u,127u,128u,255u})for(unsigned extra:{0u,1u,2u,3u,255u}){
        fixture(load,extra);w32(O-64,0x13cd18);w16(O+1348+1030,1+unsigned(static_cast<std::int8_t>(load)>0));assert(src::observe_title_extra_scope(ram,ctx,O-80)==((extra&1)?44u:0u));
        for(unsigned row=0;row<6;++row){w16(O+1348+1030,row);check(ctx,ram.size());}
    }
    fixture(1,1);w32(O-64,0x13cd18);w16(O+1348+1030,2);
    for(unsigned p=O-80;p<O+2464;++p)for(unsigned bit=0;bit<8;++bit){ram[p]^=1u<<bit;check(ctx,ram.size());ram[p]^=1u<<bit;}
    for(unsigned p:{O-16,O-15,O-14,O-13,0xa7720cu,0xc3f917u})for(unsigned bit=0;bit<8;++bit){ram[p]^=1u<<bit;check(ctx,ram.size());ram[p]^=1u<<bit;}
    for(unsigned flags=0;flags<65536;++flags){w16(O+1348+1036,flags);check(ctx,ram.size());}w16(O+1348+1036,0x300);
    for(auto size:{0u,O-16,O,O+2463,O+2464,0xa7720cu,0xa7720du,0xc3f917u,0xc3f918u})check(ctx,size);
    for(unsigned value:{0u,1u,2u,3u,1799u,1800u,UINT32_MAX}){
        auto c=ctx;c.object=value;check(c,ram.size());c=ctx;c.entry=value;check(c,ram.size());c=ctx;c.menu_depth=value;check(c,ram.size());c=ctx;c.framework_depth=value;check(c,ram.size());
        c=ctx;c.framework.object=value;check(c,ram.size());c=ctx;c.framework.stack=value;check(c,ram.size());c=ctx;c.framework.scope=value;check(c,ram.size());c=ctx;c.framework.caller=value;check(c,ram.size());c=ctx;c.framework.initial_stage=value;check(c,ram.size());
        w32(O+2416,value);check(ctx,ram.size());w32(O+2416,0);check(ctx,ram.size(),value);
    }
    auto c=ctx;c.ready=false;check(c,ram.size());c=ctx;c.child_pending=false;check(c,ram.size());
    std::cout<<"title Extra source equivalence PASS: "<<checks<<" observations\n";
}
