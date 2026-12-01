#include "at1_screen_record_source.hpp"
#include "../../native_image_source_fixture.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned record=0x1c00000,env=0x1b00000,output=0x1800000,stack=0x1f00000,returned=0x12345678;
constexpr unsigned image_index=12,descriptor=0xadeae0+320*image_index;
struct Call {unsigned pc,a,b,n;bool operator==(const Call&)const=default;};
struct Emission {screen_source::Draw draw;unsigned after;};
std::vector<Call> calls;
std::vector<Emission> draws;
bool native_mode{},accept=true,preempt_once{},suspend_once{};
void check(bool value,const char *why) {if(!value)throw std::runtime_error(why);}
bool publish(Cpu&,const screen_source::Draw &draw) {
    if(!accept)return false;
    draws.push_back({draw,unsigned(calls.size())});return true;
}
void callee(Cpu&,unsigned,unsigned,unsigned);
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*) {throw std::runtime_error("native source touched retired output");}
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("unexpected screen source MMIO read");}
std::uint32_t slow_ld32(unsigned a) {return slow_ld64(a);}
std::uint16_t slow_ld16(unsigned a) {return slow_ld64(a);}
std::uint8_t slow_ld8(unsigned a) {return slow_ld64(a);}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("screen source attempted raw graphics transfer");}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("unexpected screen FIFO read");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("screen source attempted raw FIFO write");}
bool preempt(Cpu&) {return std::exchange(preempt_once,false);}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("screen source breakpoint");}
}
namespace {
#include "screen_records_oracle.inc"
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned) {
    check(unit==3,"source screen record retained capacity flush");unsigned pc{};
    switch(entry){case 249:pc=0x10ecdc;break;case 209:pc=0x10e194;break;case 175:pc=0x10d954;break;
                  case 92:pc=0x10cbd4;break;case 108:pc=0x10cd80;break;
                  default:throw std::runtime_error("unexpected screen source callback");}
    calls.push_back({pc,c.r[4].w[0],c.r[5].w[0],pc==0x10ecdc?c.r[6].w[0]:0});
    // The resource/material boundary completes this owned value. The real
    // writer executes every predicate, argument, call order and continuation.
    if(pc==0x10e194)st32(0xc26534,c.r[5].w[0]);
    if(native_mode)native_image_fixture::complete(pc,descriptor);
    if(pc==0x10cd80)st16(descriptor+306,ld16(descriptor+304));
    c.pc=std::exchange(suspend_once,false)?pc:c.r[31].w[0];
}
Cpu seed(unsigned owner,unsigned variation,bool native_execution) {
    g_watch_on=false;calls.clear();draws.clear();accept=true;suspend_once=preempt_once=false;native_mode=native_execution;
    std::memset(PS2_RAM+record,0,8192);std::memset(PS2_RAM+output,0xa5,8192);std::memset(PS2_RAM+env,0x91,64);
    st32(env,output);st32(env+4,output);st32(env+48,0);
    for(unsigned i=0;i<4;++i)st32(record+4*i,(31+17*i+variation)&255);
    st32(descriptor,0x2000);st32(descriptor+4,0x2800);st16(descriptor+16,0);
    st64(descriptor+32,0x2000u|(2ull<<14)|(5ull<<26)|(5ull<<30)|(1ull<<34));
    st16(descriptor+304,3);st16(descriptor+306,3);
    unsigned selected{};
    if(owner==0x1104e8)for(unsigned i=0;i<4;++i) {
        st32(record+10*i,0x80604020u+variation+0x1010101*i);
        st16(record+10*i+4,std::uint16_t(-200+int(variation)*23+int(i)*117));
        st16(record+10*i+6,std::uint16_t(-180+int(variation)*17+int(i)*71));
        st16(record+10*i+8,std::uint16_t(-3+int(variation)+int(i)*13));
    }
    if(owner==0x111b00) {
        st32(record+144,image_index);st32(record+148,7);
        for(unsigned i=0;i<4;++i) {
            st32(record+16+32*i,0x80000000u+17+variation+31*i);
            st32(record+20+32*i,0xfffffff0u+variation+17*i);
            st32(record+32+32*i,0x12340000u+17000+variation+43*i);
            st32(record+36+32*i,0x43210000u+21000+variation+71*i);
            st32(record+40+32*i,0xffffffffu-variation-13*i);
        }
    }
    if(owner==0x123068) {
        st64(record+7472,variation%3==0?0:variation%3==1?0x1000000:0x3000000);
        st32(record+16,30000+variation*31);st32(record+20,32000+variation*17);
        st32(record+24,5000-variation*101);st32(record+28,2000+variation*171);
    }
    if(owner==0x123408)for(unsigned i=0;i<256;++i) {
        const bool active=variation==0?false:variation==1?true:(i*17+variation)%(variation+1)==0;
        selected+=active;st8(record+7218+i,active);
        for(unsigned j=0;j<4;++j)st32(record+48+16*i+4*j,(31+i*7+j*19+variation)&255);
        st32(record+4144+8*i,25000+13*i+variation);st32(record+4148+8*i,29000+7*i+variation);
    }
    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    c.r[4].d[0]=env;c.r[5].d[0]=record;c.r[6].d[0]=selected;c.r[29].d[0]=stack;c.r[31].d[0]=returned;c.budget=1000000;
    screen_source::submit.store(publish);
    if(native_execution){g_watch_base=output;g_watch_end=output+8192;g_watch_on=true;}
    return c;
}
void run(Cpu &c,unsigned pc,bool native_execution) {
    if(native_execution && pc==0x111b00)native_image_fixture::seed(descriptor);
    if(pc<0x120000)(native_execution?native0004:raw0004)(c,pc,0);
    else (native_execution?native0008:raw0008)(c,pc,0);
}
unsigned rgba(unsigned at) {unsigned result{};for(unsigned i=0;i<4;++i)result|=(ld32(at+4*i)&255)<<(8*i);return result;}
screen_source::Draw make(unsigned primitive,unsigned count) {
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology(primitive&7);draw.count=count;
    draw.smooth=primitive&8;draw.textured=primitive&16;draw.fog=primitive&32;draw.blend=primitive&64;
    draw.antialias=primitive&128;draw.fixed_uv=primitive&256;draw.context=primitive>>9&1;return draw;
}
std::vector<screen_source::Draw> emitted(unsigned owner) {
    std::vector<screen_source::Draw> result;
    if(ld32(env)==output)return result;
    if(owner==0x123408) {
        for(unsigned i=0;i<(ld64(output+32)&32767);++i) {
            auto draw=make(ld32(output+16),1);auto &v=draw.vertices[0];
            v.rgba=ld32(output+48+16*i);const auto p=ld64(output+56+16*i);
            v.x=p&65535;v.y=p>>16&65535;v.z=p>>32;result.push_back(draw);
        }
        return result;
    }
    const auto primitive=owner==0x1104e8?ld32(output+16):unsigned(ld64(output)>>47)&2047;
    auto draw=make(primitive,owner==0x123068?2:4);
    for(unsigned i=0;i<draw.count;++i) {
        auto &v=draw.vertices[i];
        if(owner==0x1104e8) {
            v.rgba=ld32(output+24+16*i);const auto p=ld64(output+32+16*i);
            v.x=p&65535;v.y=p>>16&65535;v.z=p>>32;
        } else {
            v.rgba=rgba(output+16);const auto p=output+(owner==0x123068?32+16*i:64+32*i);
            v.x=ld32(p)&65535;v.y=ld32(p+4)&65535;v.z=ld32(p+8);
            if(owner==0x111b00){v.u=ld32(p-16)&16383;v.v=ld32(p-12)&16383;}
        }
    }
    if(owner==0x111b00)draw.texture.tex0=ld64(output+32)&scene_source::material_texture_fields;
    result.push_back(draw);return result;
}
void same(const screen_source::Draw &a,const screen_source::Draw &b) {
    check(a.count==b.count && a.topology==b.topology && a.context==b.context,"source screen topology changed");
    check(a.smooth==b.smooth && a.textured==b.textured && a.fog==b.fog && a.blend==b.blend &&
          a.antialias==b.antialias && a.fixed_uv==b.fixed_uv,"source artistic primitive policy changed");
    check(a.texture.tex0==b.texture.tex0,"source texture sampling policy changed");
    for(unsigned i=0;i<a.count;++i) {
        const auto &v=a.vertices[i],&w=b.vertices[i];
        check(v.x==w.x && v.y==w.y && v.z==w.z && v.rgba==w.rgba && v.u==w.u && v.v==w.v,
              "source screen vertex or color changed");
    }
}
void compare(unsigned owner,unsigned variation) {
    auto a=seed(owner,variation,false);run(a,owner,false);
    const auto expected=emitted(owner);const auto expected_calls=native_image_fixture::source_calls(calls);
    auto b=seed(owner,variation,true);run(b,owner,true);
    check(a.pc==returned && b.pc==returned && a.r[29].d[0]==b.r[29].d[0],"source return or stack changed");
    check(expected_calls==calls,"source resource/material callback order changed");
    check(expected.size()==draws.size(),"source active primitive count changed");
    for(unsigned i=0;i<expected.size();++i) {
        same(expected[i],draws[i].draw);
        check(draws[i].after==(owner==0x123068?1u:unsigned(calls.size())),"draw moved across source material callback");
    }
    for(unsigned i=16;i<24;++i)check(a.r[i].d[0]==b.r[i].d[0],"source callee register changed");
    check(ld32(env)==output && !ld32(env+48),"native source advanced retired output storage");
}
void geometry_case() {
    for(auto owner:{0x1104e8u,0x111b00u,0x123068u,0x123408u})for(unsigned variation=0;variation<16;++variation)compare(owner,variation);
}
void resources_case() {
    for(bool loaded:{false,true})for(bool palette:{false,true})for(bool bank_changed:{false,true}) {
        const auto prepare=[&](bool native_execution) {
            auto c=seed(0x111b00,3,native_execution);st32(descriptor,loaded?0x2000u:~0u);
            st16(descriptor+16,palette?4:0);st32(descriptor+4,bank_changed?~0u:0x2800u);
            st16(descriptor+306,bank_changed?1:3);
            if(palette)st64(descriptor+32,ld64(descriptor+32)|(19ull<<20));
            return c;
        };
        auto a=prepare(false);run(a,0x111b00,false);const auto expected=emitted(0x111b00);const auto expected_calls=native_image_fixture::source_calls(calls);
        auto b=prepare(true);run(b,0x111b00,true);check(expected_calls==calls && draws.size()==1,"source texture callbacks changed");
        same(expected[0],draws[0].draw);const auto &texture=draws[0].draw.texture;
        check(texture.image==at1_texture_manager::image_source(descriptor),"source image owner lost");
        if(palette)check(texture.palette.image.object==descriptor && texture.palette.image.bank==3,"completed palette bank lost");
        else check(!texture.palette,"nonindexed source acquired palette");
    }
    for(unsigned alias:{2u,3u,4u}) {
    auto c=seed(0x111b00,3,true);st32(record+144,alias);
    const auto surface=native_image_fixture::surface(alias,record,64,32);
    run(c,0x111b00,true);
    check(draws.size()==1 && calls.empty(),"capture screen source retained descriptor callbacks");const auto saved=draws.front().draw;
    native_image_fixture::retire_surface(record);
    check(saved.texture.surface==surface.id && saved.surface_lease &&
          !saved.texture.image && !saved.texture.palette,"capture source lost its explicit lease");
    check(saved.texture.tex0==((6ull<<26)|(5ull<<30)|(1ull<<34)),"capture source retained an obsolete descriptor layout");
    }
}
void suspend_case() {
    for(auto owner:{0x111b00u,0x123068u}) {
        auto a=seed(owner,2,true);if(owner==0x111b00)st32(descriptor,~0u);
        run(a,owner,true);const auto expected=draws;const auto expected_calls=native_image_fixture::source_calls(calls);
        auto b=seed(owner,2,true);if(owner==0x111b00)st32(descriptor,~0u);
        suspend_once=true;run(b,owner,true);
        check(b.pc!=returned && draws.empty(),"source callback did not suspend before drawing");
        const auto continuation=b.r[31].w[0];run(b,continuation,true);
        check(b.pc==returned && expected_calls==calls && draws.size()==expected.size(),"source callback continuation changed");
        for(unsigned i=0;i<draws.size();++i)same(expected[i].draw,draws[i].draw);
    }
    auto a=seed(0x123408,1,true);run(a,0x123408,true);const auto expected=draws;
    auto b=seed(0x123408,1,true);b.budget=-1;preempt_once=true;run(b,0x123408,true);
    check(b.pc==(0x1234b8|kUnwind) && draws.size()==1,"point source lost exact loop yield");
    b.budget=1000000;run(b,b.pc&~kUnwind,true);check(b.pc==returned && draws.size()==expected.size(),"point source resume duplicated/lost work");
    for(unsigned i=0;i<draws.size();++i)same(expected[i].draw,draws[i].draw);
}
template<class F> void rejects(F call) {bool rejected{};try{call();}catch(const std::runtime_error&){rejected=true;}check(rejected,"source boundary accepted invalid input");}
void guards_case() {
    auto c=seed(0x1104e8,0,true);accept=false;rejects([&]{run(c,0x1104e8,true);});
    c=seed(0x111b00,0,true);st32(record+144,4);at1_surface_source::clear();
    rejects([&]{run(c,0x111b00,true);});check(draws.empty(),"unselected capture source submitted");
    c=seed(0x1104e8,0,true);st8(0x94b490,ld8(0x94b490)^1);rejects([&]{run(c,0x1104e8,true);});
    st8(0x94b490,ld8(0x94b490)^1);c=seed(0x1104e8,0,true);run(c,0x1104e8,true);
    st8(0x111b00,ld8(0x111b00)^1);rejects([&]{run(c,0x111b00,true);});st8(0x111b00,ld8(0x111b00)^1);
    for(auto pc:{0x110534u,0x11053cu,0x111c08u,0x111c14u,0x123100u,0x123110u,0x123454u,0x123458u,0x111b8cu})
        rejects([&]{run(c,pc,true);});
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"requires retail ELF and case");std::ifstream input(argv[1],std::ios::binary);
        check(bool(input),"missing ELF");input.seekg(0x1000);
        input.read(reinterpret_cast<char*>(PS2_RAM+0x100000),9938616);check(bool(input),"short ELF");
        source_memory_revision::replace_ram(PS2_RAM);const std::string test=argv[2];
        if(test=="geometry")geometry_case();else if(test=="resources")resources_case();
        else if(test=="suspend")suspend_case();else if(test=="guards")guards_case();
        else throw std::runtime_error("unknown case");
        std::printf("PASS %s\n",test.c_str());return 0;
    }catch(const std::exception &error){std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
}
