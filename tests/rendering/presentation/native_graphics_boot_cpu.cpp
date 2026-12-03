#include "at1_graphics_boot_source.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {
using namespace ps2;
void check(bool value,const char *why) {if(!value)throw std::runtime_error(why);}
constexpr unsigned display=0xade9c0,env=0xade670,stack=0x1f00000,gp=0x1e00000,returned=0x12345678;
constexpr unsigned local=0x1c00000,global=0x1c01000;
std::map<unsigned,std::uint64_t> hardware;
std::vector<std::pair<unsigned,std::uint64_t>> hardware_writes;
std::vector<scene_source::WorldMaterial> materials;
std::vector<::at1::display_resources::Turn> turns;
std::vector<unsigned> order,calls;
bool oracle_material{},accept=true;
unsigned sync_calls{};
std::uint64_t clock_now{};
constexpr std::uint64_t scanline_period=18724;
bool material(Cpu &,const scene_source::WorldMaterial &value) {
    if(!accept)return false;
    materials.push_back(value);order.push_back(1);return true;
}
bool display_turn(const ::at1::display_resources::Turn &turn) {turns.push_back(turn);order.push_back(2);return true;}
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint64_t slow_ld64(unsigned at) {
    if(at==0x12001000)return (3u<<16)|(1u<<13);
    return hardware[at];
}
std::uint32_t slow_ld32(unsigned a) {return slow_ld64(a);}
std::uint16_t slow_ld16(unsigned a) {return slow_ld64(a);}
std::uint8_t slow_ld8(unsigned a) {return slow_ld64(a);}
void slow_st64(unsigned at,std::uint64_t v) {
    if((at==0x10009000 || at==0x1000a000) && (v&256))
        throw std::runtime_error("boot attempted retired graphics DMA");
    hardware[at]=v;hardware_writes.emplace_back(at,v);
    if(at==0x12001000 && (v&512))order.push_back(3);
}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("boot read retired FIFO");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("boot wrote retired FIFO");}
bool preempt(Cpu&) {throw std::runtime_error("unexpected source preemption");}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("unexpected source trap");}
std::uint64_t now() {return clock_now;}
std::uint64_t hblank_cycles() {return scanline_period;}
}
#include "native_graphics_boot_oracle.inc"
namespace proof {
using namespace ps2;
void leaf(Cpu&c,unsigned pc) {calls.push_back(pc);c.r[2].d[0]=0;c.pc=c.r[31].w[0];}
void unit_008B(Cpu&,unsigned,unsigned) {
    throw std::runtime_error("boot retained a graphics allocator/packet error path");
}
void unit_008C(Cpu&c,unsigned entry,unsigned) {
    check(oracle_material && (entry==107 || entry==108),"boot called a retired graphics SDK owner");
    c.r[2].d[0]=entry==107 ? local:global;c.pc=c.r[31].w[0];
}
void unit_008D(Cpu&c,unsigned entry,unsigned depth) {
    check(oracle_material,"native boot called a material packet author");
    oracle::setters(c,pc_008D(entry),depth);
}
void unit_008F(Cpu&c,unsigned entry,unsigned depth) {
    if(entry==207)return oracle::publish(c,0x33ef60,depth);
    if(entry==92 || entry==98)return oracle::crt(c,pc_008F(entry),depth);
    if(entry==128) {++sync_calls;c.r[2].d[0]=1;c.pc=c.r[31].w[0];return;}
    // These are independent EE/VIF reset leaves, kept by the source owner.
    check(entry==261 || entry==99 || entry==231,"native source retained a graphics SDK call");
    leaf(c,pc_008F(entry));
}
void unit_0001(Cpu&c,unsigned entry,unsigned depth) {
    check(entry==249,"boot main internal entry");oracle::main(c,0x10681c,depth);
}
void unit_0002(Cpu&c,unsigned entry,unsigned depth) {
    check(entry==220 || entry==222,"unexpected descriptor dimension call");
    oracle::dimensions(c,entry==220 ? 0x109f70:0x109fac,depth);
}
void unit_0003(Cpu&c,unsigned entry,unsigned depth) {
    if(entry==135 || entry==138)return oracle::descriptors(c,entry==135 ? 0x10d1ec:0x10d288,depth);
    throw std::runtime_error("boot called retired texture LRU housekeeping");
}
void unit_0090(Cpu&c,unsigned entry,unsigned) {
    // Preserve actual source device-reset, interrupt and vblank syscall calls.
    check(entry==8 || entry==223 || entry==314 || entry==320 || entry==321 || entry==322 || entry==323,
          "unexpected EE source call");
    leaf(c,0x900000+entry);
}
void unit_0091(Cpu&c,unsigned entry,unsigned) {leaf(c,0x910000+entry);}
void unit_0013(Cpu&,unsigned,unsigned) {throw std::runtime_error("boot retained a packet initialization error log");}
void unit_000C(Cpu&c,unsigned entry,unsigned) {check(entry==117,"frame source callback");leaf(c,0x1315f0);}
void unit_00B5(Cpu&,unsigned,unsigned) {throw std::runtime_error("boot retained display address logging");}
}
namespace {
Cpu registers() {
    Cpu c{};
    for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234567800000000ull+i;c.r[i].d[1]=0x8765432100000000ull+i;}
    c.r[4].d[0]=display;c.r[28].d[0]=gp;c.r[29].d[0]=stack;c.r[31].d[0]=returned;c.budget=1000000;
    return c;
}
void setup() {
    std::memset(g_ram+env,0xa5,840);
    std::memset(g_ram+0x8be350,0xa5,48);
    st32(display,0x5a5a5a5a);st32(display+4,0x5a5a5a5a);st32(display+48,77);
    st16(display+52,640);st16(display+54,448);st16(display+56,1);
    st16(display+58,1);st16(display+60,1);st16(display+62,58);
    st32(gp-32408,0x1800000);st32(gp-32404,0x1804000);
    screen_source::submit_material.store(material);::at1::display_resources::consumer.store(display_turn);
    hardware.clear();hardware_writes.clear();materials.clear();turns.clear();order.clear();calls.clear();sync_calls=0;
    at1_game_cadence::reset();
    clock_now=100;
    accept=true;oracle_material=false;
}
void initialize() {auto c=registers();oracle::main(c,0x106320);check(c.pc==returned,"native boot return");}
void boot() {
    setup();auto c=registers();const auto before=c;
    oracle::main(c,0x106320);
    check(c.pc==returned && c.r[29].d[0]==stack,"native boot return/stack");
    for(unsigned i=16;i<24;++i)check(!std::memcmp(&c.r[i],&before.r[i],sizeof c.r[i]),"boot callee-saved registers");
    check(order==std::vector<unsigned>({3,1,2,2}),"native boot material/display order");
    check(sync_calls==1,"boot lost the true field wait");
    check(turns[0].draw_bank==0 && turns[1].draw_bank==1 && turns[0].resources==turns[1].resources,"boot resource banks");
    check(turns[0].clear.enabled && turns[1].clear.enabled && turns[0].clear.rgba==0x80000000,"boot clear");
    check(ld32(display+32)==0 && ld32(display+36)==0 && ld32(display+64)==0 &&
          ld32(display+68)==0 && ld32(display+72)==1 && ld32(display+80)==1 && ld32(display+100)==0,
          "source display bookkeeping");
    clock_now+=2*scanline_period;
    check(at1_game_cadence::scanlines()==2 && !hardware.contains(0x10000010),
          "boot did not start native scanline accounting");
    for(unsigned i=0;i<840;++i)check(g_ram[env+i]==0xa5,"boot still builds the old display envelope");
    check(ld32(0x8be35c)==0xa5a5a5a5 && ld32(0x8be370)==0xa5a5a5a5,"boot initialized a retired VRAM pool");
    check(ld32(display)==0x5a5a5a5a && ld32(display+4)==0x5a5a5a5a && ld32(display+48)==77,
          "boot initialized a retired graphics cursor");
    check(std::find(calls.begin(),calls.end(),0x33fbb0)!=calls.end() &&
          std::find(calls.begin(),calls.end(),0x33d190)!=calls.end(),"boot device reset calls changed");
}
void frames() {
    setup();initialize();const auto resources=turns.back().resources;
    for(unsigned counter:{0u,1u,2u,0xffffffffu})for(bool clear:{false,true}) {
        turns.clear();order.clear();hardware_writes.clear();st32(display+32,counter);st32(display+64,counter&1);
        st32(display+48,77);st32(display+80,clear);st32(display+84,31);st32(display+88,61);st32(display+92,97);
        clock_now+=3*scanline_period;
        auto c=registers();oracle::main(c,0x10682c);
        check(c.pc==returned && turns.size()==1 && turns[0].resources==resources,"native frame source publication");
        check(turns[0].draw_bank==(counter&1) && turns[0].clear.enabled==clear &&
              (!clear || turns[0].clear.rgba==0x80613d1f),"native frame clear policy");
        check(ld32(display+32)==counter+1 && ld32(display+48)==77 &&
              ld32(display)==0x5a5a5a5a && ld32(display+4)==0x5a5a5a5a,"frame touched a retired graphics cursor");
        check(at1_display_source::texture_descriptor(2)==turns[0].draw_color() &&
              at1_display_source::texture_descriptor(3)==turns[0].present_color(),"explicit surface descriptor selection");
        for(unsigned i=0;i<840;++i)check(g_ram[env+i]==0xa5,"frame used a retired display envelope");
        for(unsigned index:{2u,3u}) {
            constexpr unsigned descriptors=0xadeae0,stride=320;
            const auto descriptor=descriptors+index*stride;
            check(ld32(descriptor)==0,"surface descriptor retained a framebuffer address");
            check(ld16(descriptor+8)==1 && ld16(descriptor+18)==10 && ld16(descriptor+20)==9,
                  "surface sampling dimensions changed");
        }
        check(at1_game_cadence::scanlines()==0 && !hardware.contains(0x10000000),
              "frame did not restart native scanline accounting");
    }
}
std::uint64_t material_values() {
    setup();std::memset(g_ram+local,0,80);std::memset(g_ram+global,0,80);
    oracle_material=true;auto reference=registers();oracle::defaults(reference,0x10642c);oracle_material=false;
    auto c=registers();c.r[18].d[0]=display;c.r[19].d[0]=env;c.r[2].d[0]=0;
    graphics_boot_source::initialize(c,at1_graphics_boot_binding);
    check(materials.size()==1,"one native boot material");
    const auto &v=materials[0].values;const auto &m=v.contexts[0];
    check(m.clamp_value==ld64(local+24) && m.filter_value==ld64(local+56) &&
          m.test_value==ld64(local+64) && m.blend_value==ld64(local+72),"native boot local material differs from retail setters");
    check(v.fog_color_value==ld64(global+32) && v.texture_alpha_value==ld64(global+48),
          "native boot global material differs from retail setters");
    const auto model_flags=ld64(global+56)&0x7f8u;
    check(graphics_boot_source::model_attributes()==model_flags,"model attributes differ from the actual boot source");
    st32(0x8be684,0xffffffff);
    check(graphics_boot_source::model_attributes()==model_flags,"model still reads SDK context");
    return model_flags;
}
template<class F> void refuses(F work) {bool rejected=false;try{work();}catch(const std::runtime_error&){rejected=true;}check(rejected,"unowned source was accepted");}
void guards() {
    const auto model_flags=material_values();
    auto c=registers();c.r[18].d[0]=display;c.r[19].d[0]=env;c.r[2].d[0]=0;
    const auto count=materials.size();accept=false;
    refuses([&]{graphics_boot_source::initialize(c,at1_graphics_boot_binding);});accept=true;
    st16(display+52,641);refuses([&]{graphics_boot_source::initialize(c,at1_graphics_boot_binding);});st16(display+52,640);
    check(materials.size()==count,"rejected boot mutated renderer material");
    for(unsigned address:{0x1064ccu,0x335d08u}) {
        const auto old=ld8(address);st8(address,old^1);
        refuses([&]{graphics_boot_source::initialize(c,at1_graphics_boot_binding);});
        refuses([&]{(void)graphics_boot_source::model_attributes();});st8(address,old);
        check(graphics_boot_source::model_attributes()==model_flags,"restored source failed to revalidate");
    }
    for(unsigned pc:{0x10063cu,0x100908u,0x100934u})refuses([&]{oracle::allocation(c,pc);});
    for(unsigned pc:{0x1509d0u,0x1509e0u,0x1509f8u})refuses([&]{oracle::release(c,pc);});
    for(unsigned pc:{0x32eb28u,0x32f710u,0x32f830u})refuses([&]{oracle::retired_008B(c,pc);});
    for(unsigned pc:{0x330100u,0x330188u,0x330698u,0x330e78u,0x331300u})refuses([&]{oracle::retired_008C(c,pc);});
    refuses([&]{oracle::retired_008D(c,0x335d08);});
    for(unsigned pc:{0x33e200u,0x33e4c0u,0x33e7c4u})refuses([&]{oracle::retired_008F(c,pc);});
    refuses([&]{oracle::main(c,0x1063dc);});
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"boot fixture arguments");std::ifstream input(argv[1],std::ios::binary);
        std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
        check(elf.size()==9974324,"retail ELF size");std::memcpy(ps2::g_ram+0x100000,elf.data()+0x1000,9938616);
        ps2::source_memory_revision::replace_ram(ps2::g_ram);const std::string mode=argv[2];
        if(mode=="boot")boot();else if(mode=="frame")frames();else if(mode=="material")material_values();else if(mode=="guards")guards();
        else throw std::runtime_error("unknown boot fixture mode");
        std::printf("PASS %s\n",mode.c_str());return 0;
    } catch(const std::exception &error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
