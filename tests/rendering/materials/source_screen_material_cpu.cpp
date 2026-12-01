#include "at1_screen_material_source.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace ps2;
void check(bool value,const char *reason) {if(!value)throw std::runtime_error(reason);}
constexpr unsigned object=0x1800000,packet=object+0x1000,stack=0x1f00000,gp=0x1e00000,record=object+0x2000;
constexpr unsigned returned=0x12345678,cache=screen_material_source::material_cache;
bool native_mode{},accept=true;
std::vector<scene_source::WorldMaterial> materials;
std::vector<screen_source::Draw> draws;
std::vector<unsigned> order;
bool material(Cpu &,const scene_source::WorldMaterial &value) {
    if(!accept)return false;
    materials.push_back(value);order.push_back(1);return true;
}
bool draw(Cpu &,const screen_source::Draw &value) {
    if(!accept)return false;
    draws.push_back(value);order.push_back(2);return true;
}
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*) {throw std::runtime_error("native source still wrote transport memory");}
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("unexpected material MMIO read");}
std::uint32_t slow_ld32(unsigned a) {return slow_ld64(a);}
std::uint16_t slow_ld16(unsigned a) {return slow_ld64(a);}
std::uint8_t slow_ld8(unsigned a) {return slow_ld64(a);}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("unexpected material MMIO write");}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("unexpected material MMIO vector read");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("unexpected material MMIO vector write");}
bool preempt(Cpu&) {throw std::runtime_error("unexpected material preemption");}
}
#include "source_screen_material_oracle.inc"
namespace proof {
void unit_0001(ps2::Cpu&,unsigned,unsigned) {throw std::runtime_error("retired material capacity flush executed");}
void unit_0003(ps2::Cpu &c,unsigned entry,unsigned depth) {
    if(native_mode)oracle::native(c,source_pc(entry),depth);
    else oracle::original(c,source_pc(entry),depth);
}
}
namespace {
using V=scene_source::WorldMaterialValues;
using C=scene_source::WorldMaterialContext;
Cpu registers() {
    Cpu c{};
    for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234567800000000ull+i;c.r[i].d[1]=0x8765432100000000ull+i;}
    c.r[4].d[0]=object;c.r[5].d[0]=0;c.r[28].d[0]=gp;c.r[29].d[0]=stack;c.r[31].d[0]=returned;
    c.hi.d[0]=17;c.hi.d[1]=19;c.lo.d[0]=23;c.lo.d[1]=29;c.budget=1000000;
    return c;
}
void setup(unsigned depth=2) {
    g_watch_on=false;accept=true;materials.clear();draws.clear();order.clear();
    std::memset(g_ram+object,0x5a,0x100);std::memset(g_ram+packet,0x5a,256);std::memset(g_ram+stack-256,0xa7,256);
    std::memset(g_ram+cache,0xcd,144);
    st32(object,packet);st32(object+4,packet);st32(object+48,0);
    st32(gp-32088,64);st32(gp-32084,1);st32(gp-32080,0);
    st32(gp-32076,0);st32(gp-32072,0);st32(gp-32068,639);st32(gp-32064,447);
    // Oracle-only retired descriptors intentionally carry unrelated addresses.
    st64(0xade9a8,0x123|(std::uint64_t(depth)<<24));st64(0xade9b0,0x123|(std::uint64_t(depth)<<24)|(1ull<<32));
    using namespace ::at1::display_resources;
    const auto format=depth==0 ? DepthFormat::unsigned32:depth==1 ? DepthFormat::unsigned24:DepthFormat::unsigned16;
    at1_display_source::owner.initialize(object,scene_source::world_epoch.load(),{640,448,ColorFormat::rgb8,format},{640,448,true,false});
}
struct Result {
    std::array<std::uint8_t,256> packet{};
    std::array<std::uint8_t,144> cache{};
    std::array<std::uint8_t,256> stack{};
    Cpu cpu{};
};
Result differential(unsigned pc,Cpu input) {
    std::array<std::uint8_t,0x100> before_object;
    std::array<std::uint8_t,256> before_packet,before_stack;
    std::array<std::uint8_t,144> before_cache;
    std::memcpy(before_object.data(),g_ram+object,before_object.size());
    std::memcpy(before_packet.data(),g_ram+packet,before_packet.size());
    std::memcpy(before_stack.data(),g_ram+stack-256,before_stack.size());
    std::memcpy(before_cache.data(),g_ram+cache,before_cache.size());
    Result expected;expected.cpu=input;native_mode=false;oracle::original(expected.cpu,pc);
    std::memcpy(expected.packet.data(),g_ram+packet,expected.packet.size());
    std::memcpy(expected.stack.data(),g_ram+stack-256,expected.stack.size());
    std::memcpy(expected.cache.data(),g_ram+cache,expected.cache.size());
    std::memcpy(g_ram+object,before_object.data(),before_object.size());
    std::memcpy(g_ram+packet,before_packet.data(),before_packet.size());
    std::memcpy(g_ram+cache,before_cache.data(),before_cache.size());
    std::memcpy(g_ram+stack-256,before_stack.data(),before_stack.size());
    materials.clear();draws.clear();order.clear();
    g_watch_base=object;g_watch_end=packet+256;g_watch_on=true;native_mode=true;
    auto actual=input;oracle::native(actual,pc);g_watch_on=false;
    check(std::memcmp(g_ram+object,before_object.data(),before_object.size())==0,"native source changed output object");
    check(std::memcmp(g_ram+packet,before_packet.data(),before_packet.size())==0,"native source generated a packet");
    check(std::memcmp(g_ram+cache,expected.cache.data(),expected.cache.size())==0,"native source changed cached game material");
    auto reference=expected.cpu;
    // Only the source ABI matters after removing scratch output addresses.
    // Every other register, FPU/VU value, HI/LO, return and nominal budget is exact.
    for(unsigned i=12;i<=15;++i){reference.r[i]={};actual.r[i]={};}
    check(std::memcmp(&actual,&reference,sizeof actual)==0,"native source changed ABI or source timing");
    return expected;
}
std::uint64_t word(const Result &r,unsigned offset) {std::uint64_t v;std::memcpy(&v,r.packet.data()+offset,8);return v;}
void check_frame(const Result &reference,unsigned bytes,unsigned saved) {
    check(std::memcmp(g_ram+stack-bytes+16,reference.stack.data()+256-bytes+16,(saved+1)*8)==0,
          "native source changed saved-register stack stores");
    for(unsigned i=0;i<16;++i)check(g_ram[stack-bytes+i]==0xa7,"native source wrote a local packet envelope");
}
void test_materials() {
    for(unsigned context=0;context<2;++context) {
        for(unsigned mode=0;mode<63;++mode) {
            setup();auto c=registers();c.r[5].d[0]=context;c.r[6].d[0]=mode;c.r[7].d[0]=(mode*37)&255;
            auto ref=differential(0x10e6b8,c);check(materials.size()==1 && draws.empty(),"blend does not own one material");
            const auto &out=materials[0].values.contexts[context];
            check(out.fields==C::blend && out.blend_value==word(ref,16),"source artistic blend changed");check_frame(ref,64,4);
        }
        for(unsigned filter:{0u,1u,3u}) {
            setup();auto c=registers();c.r[5].d[0]=context;c.r[6].d[0]=filter;
            auto ref=differential(0x10e5ec,c);const auto &out=materials.at(0).values.contexts[context];
            check(out.fields==C::filter && out.filter_value==word(ref,16),"source filter changed");check_frame(ref,48,3);
        }
        for(unsigned mode:{0u,1u,2u,3u,11u}) {
            setup();auto c=registers();c.r[5].d[0]=context;c.r[6].d[0]=mode;c.r[7].d[0]=mode^3;
            c.r[8].d[0]=7;c.r[9].d[0]=127;c.r[10].d[0]=17;c.r[11].d[0]=255;
            auto ref=differential(0x10e490,c);const auto &out=materials.at(0).values.contexts[context];
            check(out.fields==C::clamp && out.clamp_value==word(ref,16),"source region clamp changed");check_frame(ref,96,8);
        }
        for(unsigned depth:{0u,1u,2u,10u})for(unsigned mode=0;mode<4;++mode) {
            setup(depth);auto c=registers();c.r[5].d[0]=context;c.r[6].d[0]=mode;
            auto ref=differential(0x10e79c,c);const auto &out=materials.at(0).values.contexts[context];
            check(out.fields==(C::test|C::depth_policy) && out.test_value==word(ref,16),"source alpha/depth test changed");
            check(out.depth_value==((std::uint64_t(depth==10?2:depth)<<24)|(std::uint64_t(!mode)<<32)),"native depth policy retains an address or wrong precision");
            check_frame(ref,48,3);
            setup(depth);ref=differential(0x10e8f8,c);const auto &write=materials.at(0).values.contexts[context];
            check(write.fields==C::depth_policy && write.depth_value==((std::uint64_t(depth==10?2:depth)<<24)|(std::uint64_t(bool(mode))<<32)),"source depth-write policy changed");
            check_frame(ref,48,3);
        }
        for(const auto bounds:{std::array<int,4>{12,18,478,323},std::array<int,4>{-17,-27,720,510}}) {
            setup();auto c=registers();c.r[5].d[0]=context;
            for(unsigned i=0;i<4;++i)c.r[6+i].sd[0]=bounds[i];
            const auto ref=differential(0x10e9d0,c);const auto &out=materials.at(0).values.contexts[context];
            check(out.fields==C::scissor && out.scissor_value==word(ref,16),"source scissor clipping changed");check_frame(ref,80,6);
        }
    }
    for(unsigned value:{0u,17u,128u,255u,1023u}) {
        setup();auto c=registers();c.r[5].d[0]=value;c.r[6].d[0]=value^255;c.r[7].d[0]=1;
        auto ref=differential(0x10df5c,c);check(materials.at(0).values.texture_alpha_value==word(ref,16),"source texture alpha changed");check_frame(ref,64,4);
        setup();ref=differential(0x10e02c,c);check(materials.at(0).values.fog_color_value==word(ref,16),"source fog color changed");check_frame(ref,64,4);
        setup();ref=differential(0x10e194,c);check(materials.at(0).values.palette_window_value==(word(ref,16)&0x3fffffull),"source palette row changed");check_frame(ref,48,2);
    }
}
void test_line() {
    for(const auto points:{std::array<int,6>{-5,20,0,320,220,123},std::array<int,6>{-32768,32767,-1,32767,-32768,-32768}}) {
        setup();st32(record,0x80665544);
        for(unsigned i=0;i<points.size();++i)st16(record+4+2*i,points[i]);
        auto c=registers();c.r[5].d[0]=record;
        const auto ref=differential(0x10ee70,c);check(draws.size()==1 && materials.empty(),"source line duplicated work");
        const auto &out=draws[0];check(out.topology==scene_source::WorldTopology::lines && out.count==2 && out.blend && !out.textured,"source line topology/material changed");
        for(unsigned i=0;i<2;++i) {
            const auto xyz=word(ref,32+i*8);const auto &v=out.vertices[i];
            check(v.x==(xyz&65535) && v.y==((xyz>>16)&65535) && v.z==(xyz>>32) && v.rgba==std::uint32_t(word(ref,24)),"native line source position/color changed");
        }
        check(out.material.color_value==word(ref,24),"native line did not carry its final source color");check_frame(ref,48,2);
    }
}
void test_order() {
    setup();st32(object+48,511);st32(object,0xdeadbeef);
    auto c=registers();c.r[6].d[0]=1;c.r[7].d[0]=128;
    oracle::native(c,0x10e6b8);st32(record,0x80554433);
    for(unsigned i=0;i<6;++i)st16(record+4+2*i,8*i);
    c=registers();c.r[5].d[0]=record;oracle::native(c,0x10ee70);
    c=registers();c.r[6].d[0]=0;oracle::native(c,0x10e8f8);
    check(order==std::vector<unsigned>({1,2,1}),"native material/draw source order changed");
    check(ld32(object)==0xdeadbeef && ld32(object+48)==511,"native material still depends on an output cursor/capacity");
    st32(cache+44,27);st32(record,0);check(materials[0].values.contexts[0].blend_value==0x8000000044ull && draws[0].vertices[0].rgba==0x80554433,"queued source values borrowed mutable RAM");
}
void test_guards() {
    setup();auto c=registers();c.r[6].d[0]=1;c.r[7].d[0]=128;
    const auto invoke=[&]{auto copy=c;oracle::native(copy,0x10e6b8);};
    invoke();
    for(unsigned at:{0x10e6b8u,0x94b1e4u}) {
        const auto before=ld32(at);st32(at,before^1);
        const auto count=materials.size();bool rejected=false;
        try{invoke();}catch(const std::runtime_error&){rejected=true;}
        check(rejected && materials.size()==count,"changed source material was published");st32(at,before);invoke();
    }
    for(unsigned pc:{0x10de48u,0x10eb08u,0x10eba8u,0x10ded4u,0x10e264u,0x10e648u}) {
        bool rejected=false;try{oracle::native(c,pc);}catch(const std::runtime_error&){rejected=true;}
        check(rejected,"retired generic SDK author resumed");
    }
    for(unsigned field:{5u,6u}) {
        const auto before=c.r[field];c.r[field].d[0]=64;bool rejected=false;
        try{invoke();}catch(const std::runtime_error&){rejected=true;}
        check(rejected,"unowned material input was accepted");c.r[field]=before;
    }
    accept=false;bool rejected=false;try{invoke();}catch(const std::runtime_error&){rejected=true;}
    check(rejected,"consumer refusal used another rendering route");accept=true;
    at1_display_source::owner.reset();rejected=false;
    try{oracle::native(c,0x10e8f8);}catch(const std::runtime_error&){rejected=true;}
    check(rejected,"source depth policy guessed a missing native target");
}
void test_wrappers() {
    for(unsigned pc:{0x10ec9cu,0x10ecbcu,0x10ecdcu,0x10ed04u,0x10ed3cu}) {
        setup();auto c=registers();c.r[5].d[0]=1;c.r[6].d[0]=128;
        if(pc==0x10ed04){c.r[5].d[0]=8;c.r[6].d[0]=16;c.r[7].d[0]=400;c.r[8].d[0]=320;}
        differential(pc,c);check(materials.size()==1,"source material wrapper did not reach native owner");
    }
}
}
int main(int argc,char **argv) {try {
    check(argc==3,"ELF and case required");
    std::ifstream input(argv[1],std::ios::binary);check(bool(input),"retail ELF missing");
    input.seekg(0x1000);input.read(reinterpret_cast<char*>(ps2::g_ram+0x100000),9938616);
    check(input.gcount()==9938616,"retail source RAM mapping");source_memory_revision::replace_ram(g_ram);
    screen_source::submit_material.store(material);screen_source::submit.store(draw);
    const std::string mode=argv[2];
    if(mode=="materials")test_materials();else if(mode=="line")test_line();else if(mode=="order")test_order();
    else if(mode=="guards")test_guards();else if(mode=="wrappers")test_wrappers();else throw std::runtime_error("unknown case");
    std::printf("PASS %s\n",mode.c_str());return 0;
}catch(const std::exception &error){std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}}
