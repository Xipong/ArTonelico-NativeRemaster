#include "at1_extra_source.hpp"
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
using ExtraChild=src::ExtraChild;
static_assert(int(ExtraChild::none)==0&&int(ExtraChild::cards)==1&&int(ExtraChild::music)==2&&int(ExtraChild::movie)==3&&int(ExtraChild::gallery)==4&&int(ExtraChild::grathnode)==5&&int(ExtraChild::reyvateil)==6);
struct LegacyBinding {std::uint32_t object{};std::uint64_t generation{},scope{};std::uint32_t phase{};};
struct Legacy {
    src::SourceModalSession title_session_,extra_session_;
    unsigned menu_depth_{},framework_depth_{};
    std::uint64_t extra_generation_{17},extra_parent_scope_{};
    std::array<src::TitleFrameworkWitness,2> framework_{};
    explicit Legacy(const src::ExtraSourceContext&c):menu_depth_(c.title.menu_depth),framework_depth_(c.title.framework_depth),extra_parent_scope_(c.parent_scope),framework_{c.title.framework,c.framework}{
        title_session_.begin(c.title.object,c.title.entry);title_session_.mark_ready(c.title.ready);if(c.title.child_pending)title_session_.suspend_child();
        extra_session_.begin(c.object,c.entry);extra_session_.mark_ready(c.ready);if(c.child_pending)extra_session_.suspend_child();
    }
    std::uint64_t extra_parent_scope(std::span<const std::uint8_t> ram,std::uint32_t entry)const{
#include "title_extra_source_legacy.inc"
    }
    LegacyBinding observe(std::span<const std::uint8_t> ram,ExtraChild child)const{
#include "extra_source_legacy.inc"
    }
};
int main(){
    constexpr unsigned T=0x200000,E=T-80-2608,P=E+1452;std::vector<std::uint8_t> ram(16*1024*1024);
    auto w16=[&](unsigned p,unsigned v){ram[p]=v;ram[p+1]=v>>8;};
    auto w32=[&](unsigned p,unsigned v){for(unsigned i=0;i<4;++i)ram[p+i]=v>>(8*i);};
    src::ExtraSourceContext ctx{E,E+2608,true,false,44,{T,T+2464,true,true,0,2,{T,T,44,0x2d3e60,0}},{E,E,55,0x2d43f4,0}};
    constexpr unsigned callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},{0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    auto fixture=[&](bool load){
        for(unsigned i=E-16;i<T+2464;++i)ram[i]=0;
        w32(T+2448,0x14377c);w32(T-16,0x2d3e60);w32(T-64,0x13cd18);w16(T,3);w16(T+2,3);w32(T+8,T);w32(T+28,4);w32(T+1032,1);
        for(unsigned i=0;i<4;++i){w32(T+12+4*i,callbacks[i]);w32(T+32+4*i,stages[i].initialize);w32(T+432+4*i,stages[i].update);}
        ram[0xa7720c]=load;ram[0xc3f917]=1;unsigned count=3+unsigned(load),row=0;
        w32(T+2408,count);w16(T+1348+1024,count);w16(T+1348+1026,1);w16(T+1348+1036,0x300);w16(T+1348+1030,1+unsigned(load));
        for(unsigned i=0;i<count;++i)ram[T+1348+i]=3;
        w32(T+2392+4*row++,0);if(load)w32(T+2392+4*row++,1);w32(T+2392+4*row++,2);w32(T+2392+4*row,3);
        w32(E+2592,0x2d3d0c);w32(E-16,0x2d43f4);w32(E+8,E);w32(E+28,1);w32(E+1032,1);
        constexpr unsigned cb[]={0x2d40d4,0x2d4144,0,0x2d4168};for(unsigned i=0;i<4;++i)w32(E+12+4*i,cb[i]);w32(E+32,0x2d41c8);w32(E+432,0x2d429c);
        w32(P,0x895e30);w32(P+12,7);w32(P+16,1);w32(P+24,E+2532);w16(P+28+1024,7);w16(P+28+1026,1);w16(P+28+1036,0x700);
        constexpr unsigned labels[]={0xa398d0,0xa398e8,0xa39900,0xa39918,0xa39928,0xa39938,0xa79690};for(unsigned i=0;i<7;++i){w16(E+2532+8*i,3);w16(E+2532+8*i+2,3);w32(E+2532+8*i+4,labels[i]);}
    };
    unsigned checks=0;
    auto check=[&](const src::ExtraSourceContext&c,ExtraChild child,std::size_t size){auto bytes=std::span<const std::uint8_t>(ram.data(),size);auto a=src::observe_extra_source(bytes,c,child);auto b=Legacy(c).observe(bytes,child);assert(bool(a)==bool(b.object));if(a){assert(a->object==b.object&&a->scope==b.scope&&a->phase==b.phase&&b.generation==17);}++checks;};
    for(bool load:{false,true}){fixture(load);assert(src::observe_extra_source(ram,ctx));
        for(unsigned kind:{0u,1u,2u,3u,4u,5u,6u,7u,255u})for(unsigned row=0;row<8;++row)for(unsigned depth=0;depth<8;++depth)for(bool pending:{false,true}){auto c=ctx;c.title.framework_depth=depth;c.child_pending=pending;w16(P+28+1030,row);check(c,static_cast<ExtraChild>(kind),ram.size());}
    }
    fixture(true);assert(src::observe_extra_source(ram,ctx));
    for(unsigned p=E-16;p<T+2464;++p)for(unsigned bit=0;bit<8;++bit){ram[p]^=1u<<bit;check(ctx,ExtraChild::none,ram.size());ram[p]^=1u<<bit;}
    for(unsigned flags=0;flags<65536;++flags){w16(P+28+1036,flags);check(ctx,ExtraChild::none,ram.size());}w16(P+28+1036,0x700);
    for(unsigned size:{0u,E,E+2607,E+2608,T+2463,T+2464,0xa7720cu,0xc3f917u,0xc3f918u})check(ctx,ExtraChild::none,size);
    for(unsigned value:{0u,1u,2u,UINT32_MAX}){
        auto c=ctx;c.object=value;check(c,ExtraChild::none,ram.size());c=ctx;c.entry=value;check(c,ExtraChild::none,ram.size());c=ctx;c.parent_scope=value;check(c,ExtraChild::none,ram.size());c=ctx;c.framework.scope=value;check(c,ExtraChild::none,ram.size());c=ctx;c.title.framework.scope=value;check(c,ExtraChild::none,ram.size());
    }
    std::cout<<"Extra source equivalence PASS: "<<checks<<" observations\n";
}
