#include "at1_callback_screen_source.hpp"
#include "../../native_image_source_fixture.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned record=0x1c00000,env=0x1b00000,output=0x1800000,stack=0x1f00000,returned=0x12345678,gp=0xc00000;
constexpr unsigned image_index=12,descriptor=0xadeae0+320*image_index;
struct Call {unsigned pc,a,b;bool operator==(const Call&)const=default;};
std::vector<Call> calls;
std::vector<screen_source::Draw> draws;
unsigned suspend_at{},checks{},cases{},active_case{};
bool native_mode{},accept=true;
void check(bool value,const char *why) {++checks;if(!value)throw std::runtime_error(why);}
bool publish(Cpu&,const screen_source::Draw &draw) {if(!accept)return false;draws.push_back(draw);return true;}
void callee(Cpu&,unsigned,unsigned,unsigned);
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*) {throw std::runtime_error("callback source touched retired output");}
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("unexpected callback source MMIO read");}
std::uint32_t slow_ld32(unsigned a) {return slow_ld64(a);}
std::uint16_t slow_ld16(unsigned a) {return slow_ld64(a);}
std::uint8_t slow_ld8(unsigned a) {return slow_ld64(a);}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("callback source attempted raw graphics transfer");}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("callback source attempted FIFO read");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("callback source attempted FIFO write");}
bool preempt(Cpu&) {return false;}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("callback source breakpoint");}
}
namespace {
#include "callback_screen_oracle.inc"
void native(Cpu &c,unsigned pc,unsigned depth=0) {
    if(pc==0x110080)native_image_fixture::seed(descriptor);
    native_aot(c,pc,depth);
}
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned) {
    if(unit==1 && entry==259) {
        check(!native_mode,"callback source retained capacity drain");c.pc=c.r[31].w[0];return;
    }
    check(unit==3,"unexpected callback source unit");unsigned pc{};
    switch(entry){case 175:pc=0x10d954;break;case 92:pc=0x10cbd4;break;case 108:pc=0x10cd80;break;}
    check(pc!=0,"unexpected callback source resource function");
    calls.push_back({pc,c.r[4].w[0],c.r[5].w[0]});
    if(native_mode)native_image_fixture::complete(pc,descriptor);
    if(pc==0x10cd80)st16(descriptor+306,ld16(descriptor+304));
    c.pc=suspend_at==calls.size()?pc:c.r[31].w[0];
}
Cpu seed(unsigned owner,unsigned variation,bool native_execution,unsigned resource=0) {
    g_watch_on=false;calls.clear();draws.clear();accept=true;suspend_at=0;native_mode=native_execution;
    std::memset(PS2_RAM+record,0,128);std::memset(PS2_RAM+output,0xa5,1024);std::memset(PS2_RAM+env,0x91,64);
    std::memset(PS2_SPR,0xb7,kScratchpadSize);
    st32(env,output);st32(env+4,output);st32(env+48,variation&1?510:0);
    st32(descriptor,resource&1?0xffffffffu:0x2000);st32(descriptor+4,resource&2?0xffffffffu:0x2800);
    st16(descriptor+16,resource&4?4:0);st16(descriptor+26,7);
    st64(descriptor+32,0x2000u|(2ull<<14)|((resource&4?0x13ull:0ull)<<20)|(5ull<<26)|(5ull<<30)|(1ull<<34));
    st16(descriptor+304,3);st16(descriptor+306,resource&8?2:3);
    if(owner==0x110080) {
        st32(record,0x80604020u+variation*0x1020304u);st16(record+4,image_index);
        const unsigned values[]{0,1,7,0x7fff,0x8000,0xffff,0x9000,0xf900};
        for(unsigned i=0;i<10;++i)st16(record+6+2*i,values[(i+variation)%8]);
        st32(gp-32056,variation&2?0xfffffff8u:8u);st32(gp-32052,variation&4?0xfffffff8u:8u);
    }else for(unsigned i=0;i<2;++i) {
        for(unsigned j=0;j<4;++j)st32(record+32*i+4*j,(variation*13+43*i+71*j)|0xabc00000);
        st32(record+32*i+16,0x12340000u+27000+variation*37+i*700);
        st32(record+32*i+20,0xffff0000u+28000+variation*51+i*900);
        st32(record+32*i+24,0xffffffffu-variation*701-i*1101);
        st32(record+32*i+28,variation&(1u<<i)?0x8000:0);
    }
    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    c.r[4].d[0]=env;c.r[5].d[0]=record;c.r[28].d[0]=gp;c.r[29].d[0]=stack;c.r[31].d[0]=returned;c.budget=1000000;
    screen_source::submit.store(publish);
    if(native_execution){g_watch_base=output;g_watch_end=output+1024;g_watch_on=true;}
    return c;
}
screen_source::Draw emitted(unsigned owner) {
    screen_source::Draw draw;draw.count=2;
    const auto primitive=owner==0x110080?ld32(output+16):unsigned(ld64(output)>>47)&2047;
    draw.topology=scene_source::WorldTopology(primitive&7);draw.smooth=primitive&8;draw.textured=primitive&16;
    draw.fog=primitive&32;draw.blend=primitive&64;draw.antialias=primitive&128;draw.fixed_uv=primitive&256;
    for(unsigned i=0;i<2;++i) {
        auto &v=draw.vertices[i];
        if(owner==0x110080) {
            v.rgba=ld32(output+24);v.q=std::bit_cast<float>(ld32(output+28));
            const auto uv=ld64(output+40+16*i),xyz=ld64(output+48+16*i);
            v.u=uv&16383;v.v=uv>>16&16383;v.x=xyz&65535;v.y=xyz>>16&65535;v.z=xyz>>32;
        }else {
            const auto at=output+16+32*i;
            for(unsigned j=0;j<4;++j)v.rgba|=(ld32(at+4*j)&255)<<(8*j);
            v.x=ld32(at+16)&65535;v.y=ld32(at+20)&65535;v.z=ld32(at+24);
            if(i==1)draw.material_only=(ld32(at+28)&0x8000)!=0;
        }
    }
    if(owner==0x110080)draw.texture.tex0=ld64(output+32)&scene_source::material_texture_fields;
    return draw;
}
void same(const screen_source::Draw &a) {
    check(draws.size()==1,"callback source draw count changed");const auto &b=draws[0];
    check(a.count==b.count && a.topology==b.topology && !b.context,"callback topology changed");
    check(a.smooth==b.smooth && a.textured==b.textured && a.fog==b.fog && a.blend==b.blend &&
          a.antialias==b.antialias && a.fixed_uv==b.fixed_uv && a.material_only==b.material_only,"callback artistic/ADC policy changed");
    check(a.texture.tex0==b.texture.tex0,"callback texture policy changed");
    for(unsigned i=0;i<2;++i) {
        const auto &v=a.vertices[i],&w=b.vertices[i];
        check(v.x==w.x && v.y==w.y && v.z==w.z && v.rgba==w.rgba && v.u==w.u && v.v==w.v &&
              std::bit_cast<unsigned>(v.q)==std::bit_cast<unsigned>(w.q),"callback position/color/UV/Q changed");
    }
}
void compare(unsigned owner,unsigned variation,unsigned resource=0) {
    ++cases;active_case=variation;auto a=seed(owner,variation,false,resource);raw(a,owner);
    const auto expected=emitted(owner);const auto expected_calls=native_image_fixture::source_calls(calls);
    auto b=seed(owner,variation,true,resource);native(b,owner);
    check(a.pc==returned && b.pc==returned && a.r[29].d[0]==b.r[29].d[0],"callback return ABI changed");
    for(unsigned i=16;i<24;++i)check(a.r[i].d[0]==b.r[i].d[0],"callback callee-saved register changed");
    check(expected_calls==calls,"callback source resource order changed");same(expected);
    check(ld32(env)==output && ld32(env+48)==(variation&1?510u:0u),"callback retained old cursor/capacity state");
    for(unsigned i=0;i<1024;++i)check(PS2_RAM[output+i]==0xa5,"callback wrote retired output storage");
    for(unsigned i=0;i<kScratchpadSize;++i)check(PS2_SPR[i]==0xb7,"callback wrote retired scratchpad");
}
void geometry_case(){for(auto owner:{0x110080u,0x1115e8u,0x1116b8u})for(unsigned i=0;i<32;++i)compare(owner,i);}
void resources_case(){
    for(unsigned i=0;i<16;++i)compare(0x110080,4,i);
    for(unsigned alias:{2u,3u,4u}) {
    const unsigned capture=at1_texture_manager::descriptors+alias*320;
    auto c=seed(0x110080,4,false);st16(record+4,alias);std::memcpy(PS2_RAM+capture,PS2_RAM+descriptor,320);
    raw(c,0x110080);const auto expected=emitted(0x110080);
    c=seed(0x110080,4,true);st16(record+4,alias);
    const auto surface=native_image_fixture::surface(alias,record,32,32);native(c,0x110080);same(expected);
    check(calls.empty(),"captured callback rectangle retained residency/upload callbacks");
    check(draws[0].texture.surface==surface.id && draws[0].surface_lease && !draws[0].texture.image,
          "captured callback rectangle lost native surface ownership");
    native_image_fixture::retire_surface(record);
    }
}
void suspend_case() {
    for(unsigned resource=0;resource<16;++resource) {
        auto a=seed(0x110080,4,true,resource);native(a,0x110080);
        const auto expected=draws[0];const auto expected_calls=native_image_fixture::source_calls(calls);
        for(unsigned n=1;n<=expected_calls.size();++n) {
            auto b=seed(0x110080,4,true,resource);suspend_at=n;native(b,0x110080);
            check(b.pc!=returned && draws.empty() && calls.size()==n,"callback resource did not suspend before draw");
            const auto saved=b;std::array<unsigned char,48> frame;
            std::memcpy(frame.data(),PS2_RAM+stack-48,48);std::memset(PS2_RAM+stack-48,0,48);b={};
            std::memcpy(PS2_RAM+stack-48,frame.data(),48);b=saved;source_memory_revision::replace_ram(PS2_RAM);
            suspend_at=0;native(b,b.r[31].w[0]);
            auto restored_calls=expected_calls;
            if((resource&4) && expected_calls[n-1].pc==0x10cbd4 && n==expected_calls.size())
                restored_calls.push_back({0x10cd80,env,image_index});
            check(b.pc==returned && calls==restored_calls,"callback resource continuation changed");same(expected);++cases;
        }
    }
}
template<class F> void rejects(F call) {bool rejected{};try{call();}catch(const std::runtime_error&){rejected=true;}check(rejected,"callback source accepted invalid input");}
void guards_case() {
    for(auto owner:{0x110080u,0x1115e8u,0x1116b8u}) {
        auto c=seed(owner,4,true);accept=false;rejects([&]{native(c,owner);});
        c=seed(owner,4,true);st8(owner,ld8(owner)^1);rejects([&]{native(c,owner);});st8(owner,ld8(owner)^1);
        c=seed(owner,4,true);native(c,owner);++cases;
    }
    for(auto at:{0x94b470u,0x94b500u,0x94b510u}) {
        auto c=seed(0x1115e8,4,true);st8(at,ld8(at)^1);rejects([&]{native(c,0x1115e8);});st8(at,ld8(at)^1);
    }
    auto c=seed(0x1115e8,4,true);
    for(auto pc:{0x1100a8u,0x110158u,0x110164u,0x111634u,0x11163cu,0x111704u,0x11170cu,0x1100d8u,0x1100dcu})rejects([&]{native(c,pc);});
    c=seed(0x1115e8,4,true);c.r[5].w[0]=record+4;rejects([&]{native(c,0x1115e8);});
    c=seed(0x110080,4,true);st16(record+4,0xffff);rejects([&]{native(c,0x110080);});
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"requires retail ELF and case");std::ifstream input(argv[1],std::ios::binary);
        check(bool(input),"missing ELF");input.seekg(0x1000);
        input.read(reinterpret_cast<char*>(PS2_RAM+0x100000),9938616);check(bool(input),"short ELF");
        source_memory_revision::replace_ram(PS2_RAM);const std::string test=argv[2];
        if(test=="geometry")geometry_case();else if(test=="resources")resources_case();
        else if(test=="suspend")suspend_case();else if(test=="guards")guards_case();else throw std::runtime_error("unknown case");
        std::printf("PASS %s: %u scenarios, %u checks\n",test.c_str(),cases,checks);return 0;
    }catch(const std::exception &error){std::fprintf(stderr,"FAIL case %u: %s\n",active_case,error.what());return 1;}
}
