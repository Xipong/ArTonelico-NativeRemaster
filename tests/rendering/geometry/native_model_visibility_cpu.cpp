// Exact retail model projection, viewport rejection and caller control flow.
// Resource/material/DMA execution is an explicit controlled boundary here;
// compilation verifies the retail source before replacing its projection and sort owners.
#include "at1_scene_lists.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(unsigned, unsigned, const char*) { throw std::runtime_error("watch"); }
std::uint8_t slow_ld8(unsigned) { throw std::runtime_error("slow read8"); }
std::uint16_t slow_ld16(unsigned) { throw std::runtime_error("slow read16"); }
std::uint32_t slow_ld32(unsigned) { throw std::runtime_error("slow read32"); }
std::uint64_t slow_ld64(unsigned) { throw std::runtime_error("slow read64"); }
void slow_ld128(unsigned, Reg128&) { throw std::runtime_error("slow read128"); }
void slow_st8(unsigned, std::uint8_t) { throw std::runtime_error("slow write8"); }
void slow_st16(unsigned, std::uint16_t) { throw std::runtime_error("slow write16"); }
void slow_st32(unsigned, std::uint32_t) { throw std::runtime_error("slow write32"); }
void slow_st64(unsigned, std::uint64_t) { throw std::runtime_error("slow write64"); }
void slow_st128(unsigned, const Reg128&) { throw std::runtime_error("slow write128"); }
bool preempt(Cpu&) { throw std::runtime_error("preempt"); }
void model_call(Cpu&, unsigned);
unsigned draws{}, auxiliary{}, materials{}, render_v0{};
std::array<unsigned, 8> draw_order{};
bool native_projector=false;
void bad_entry(Cpu&, unsigned) { throw std::runtime_error("bad native model entry"); }
void dispatch(Cpu& c,unsigned,unsigned);
unsigned g_vi24{};
void drain_vu_thread() { throw std::runtime_error("unexpected VU1 drain"); }
void start_vu1(unsigned) { throw std::runtime_error("unexpected VU1 start"); }
namespace vu { Vu0Regs &regs(int) { throw std::runtime_error("unexpected VU1 registers"); } }
}
#include "model_visibility_aot.inc"
namespace ps2 {
void model_call(Cpu &c, unsigned address) {
    if (address == 0x151898) return original_matrix::run(c);
    if (address == 0x14f4bc) {
        if(native_projector) return at1_scene_lists::project_model(c, address, 0);
        original_cull::run(c);
        return;
    }
    if (address == 0x12ec28) return original_sort::run(c);
    if (address == 0x341c70) return original_clip_matrix::run(c);
    if (address == 0x342898) return original_clip_bounds::run(c);
    switch (address) {
    case 0x14f7c4:
        draw_order.at(draws++) = c.r[4].w[0];
        render_v0 = c.r[2].w[0];
        break;
    case 0x1511f0: ++auxiliary; break;
    case 0x100388: c.r[2].w[0]=0x1900000; break;
    case 0x1003c0: break;
    case 0x32d808: case 0x32d5b8: case 0x10e8f8: case 0x10694c:
    case 0x33fa78: case 0x33dd00: case 0x10e6b8: ++materials; break;
    default: throw std::runtime_error("unexpected model boundary");
    }
    c.pc=c.r[31].w[0];
}
void dispatch(Cpu &c,unsigned,unsigned) { model_call(c,c.pc); }
}

namespace {
using namespace ps2;
constexpr unsigned sp=0x1e00000, object=0x1a00000, list=0x1a10000;
constexpr unsigned interior=object+0x1000;
constexpr unsigned camera=0xc26870, matrix=camera+192;
unsigned checks{};std::uint64_t frame{};std::vector<std::uint8_t> initial;
void check(bool ok,const char*why) { ++checks; if(!ok) throw std::runtime_error(why); }
unsigned bits(float v) { return std::bit_cast<unsigned>(v); }

void setup(float x,float y,float width=32,float height=48,float w=1,unsigned type=0) {
    std::memcpy(g_ram,initial.data(),kRamSize);std::memset(g_spr,0x65,kScratchpadSize);
    std::memset(g_ram+object,0,608);store(g_ram+list,object);
    store(g_ram+object+88,type);store(g_ram+object+512,1u);store(g_ram+object+596,1u);
    store(g_ram+object+44,1u);store(g_ram+object+520,~0u);
    store(g_ram+camera+456,bits(10000));
    std::memset(g_ram+matrix,0,64);
    for(unsigned lane=0;lane<3;++lane) store(g_ram+matrix+20*lane,bits(w));
    store(g_ram+matrix+48,bits(1728*w));store(g_ram+matrix+52,bits(1824*w));
    store(g_ram+matrix+56,bits(100*w));store(g_ram+matrix+60,bits(w));
    for(unsigned lane=0;lane<4;++lane) {
        store(g_ram+object+320+20*lane,bits(1));store(g_ram+object+384+20*lane,bits(1));
    }
    for(unsigned i=0;i<8;++i) {
        const auto p=object+144+16*i;
        store(g_ram+p,bits(x+(i&1?width:0)));store(g_ram+p+4,bits(y+(i&2?height:0)));
        store(g_ram+p+8,bits(i&4?1.f:0.f));store(g_ram+p+12,bits(1));
    }
    draws=auxiliary=materials=render_v0=0;
}

Cpu caller(unsigned parent=0x150018) {
    Cpu c{};c.pc=0x14fccc;c.budget=10000000;c.r[4].w[0]=object;c.r[29].w[0]=sp+16;
    c.r[31].w[0]=parent;c.r[16].w[0]=0;c.r[17].w[0]=list;c.r[18].w[0]=1;
    c.vu0.vf[0].w[3]=bits(1);return c;
}

Cpu sorted_caller(unsigned count) {
    Cpu c{};
    c.budget = 10000000;
    c.r[4].w[0] = list;
    c.r[5].w[0] = count;
    c.r[6].w[0] = 1;
    c.r[29].w[0] = sp;
    c.r[31].w[0] = 0x150084;
    c.vu0.vf[0].w[3] = bits(1);
    return c;
}

void paired_sorted(float x,unsigned type,bool admitted) {
    const auto pair=[&] {
        setup(x,96,32,48,1,type);
        store(g_ram + object + 308, 1u);
        std::memcpy(g_ram + interior, g_ram + object, 608);
        store(g_ram + interior + 88, 3u);
        for (unsigned i=0; i<8; ++i) {
            store(g_ram + interior + 144 + 16*i, bits(i&1 ? 112.f : 80.f));
            store(g_ram + interior + 148 + 16*i, bits(i&2 ? 144.f : 96.f));
        }
        store(g_ram + list + 4, interior);
    };
    pair();
    auto original = sorted_caller(2), native = original;
    original_sorted::run(original);
    check(draws==1 && draw_order[0]==interior,"original sorted draw");
    check(ld32(object+108)==1,"original sorted rejection");

    pair();
    native_projector=true;
    at1_scene_lists::sort_models(native,0x1500b8,0);
    native_projector=false;
    check(native.pc==original.pc && native.r[29].w[0]==original.r[29].w[0],"sort caller ABI");
    check(draws==1u+unsigned(admitted),"native sorted draw count");
    check(ld32(object+108)==unsigned(!admitted),"shared visibility flag");
    if(!admitted) check(draw_order[0]==interior,"native sort lost center");
    else
        check(draw_order[0]==interior && draw_order[1]==object,
              type==1 || type==4 ? "native material pass order" : "native reverse insertion for ties");
}

void paired_first(float x,float y,float w,bool stock_visible,bool native_visible,
                  bool enabled=true,unsigned type=0,float custom_far=0) {
    const auto parent=type==5?0x14ff18u:0x150018u;
    const auto prepare=[&] {
        setup(x,y,32,48,w,type);
        if(custom_far) {
            constexpr unsigned descriptor=object+0x400;
            store(g_ram+object+304,descriptor);
            store(g_ram+descriptor+36,bits(custom_far));
        }
    };
    prepare(); auto original=caller(parent);
    original_model::run(original);
    check(draws==unsigned(stock_visible),"stock unsorted draw");
    prepare(); auto native=caller(parent);
    store(g_ram+object+512,unsigned(enabled));
    native_projector=true;
    original_model::run(native);
    native_projector=false;
    if(draws!=unsigned(native_visible && enabled))
        std::cerr<<"native model x="<<x<<" y="<<y<<" w="<<w<<" type="<<type
                 <<" scale="<<::at1::camera::active_x_scale()<<" draws="<<draws<<"\n";
    check(draws==unsigned(native_visible && enabled),"native unsorted draw");
    check(native.pc==original.pc && native.r[29].w[0]==original.r[29].w[0],"model caller ABI");
    if(draws) check(draw_order[0]==object && render_v0==0,"native visible result did not reach packet author");
}

void clip_guardband(float x,float w,bool rejected,float near=.125f) {
    setup(x,96,32,48,w);
    constexpr unsigned state=0x1b00000,micro=0x1b10000,common=0x1b20000,box=0x1b30000;
    store(g_ram+camera+452,bits(near));
    Cpu source{};source.budget=10000000;source.r[16].w[0]=camera;source.r[29].w[0]=sp-32;
    store(g_ram+sp-8,std::uint64_t(0x12c8ac));original_guardband::run(source);
    check(source.pc==0x12c8ac,"camera guardband continuation");
    source.r[4].w[0]=common+224;source.r[5].w[0]=camera+464;source.r[31].w[0]=0x14fa28;
    original_clip_copy::run(source);check(source.pc==0x14fa28,"common clip vector copy");
    check(!std::memcmp(g_ram+common+224,g_ram+camera+464,16),"source clip vector changed");
    const auto extent=std::bit_cast<float>(ld32(common+236))/std::bit_cast<float>(ld32(common+224));
    check(extent>2047.49f&&extent<2047.51f,"source clip must retain GS guardband");
    std::memcpy(g_ram+common,g_ram+matrix,64);
    for(unsigned lane=0;lane<4;++lane) store(g_ram+micro+16+20*lane,bits(1));
    store(g_ram+state,1u);store(g_ram+state+4,box);store(g_ram+state+8,micro);store(g_ram+state+12,common);
    store(g_ram+box,bits(x));store(g_ram+box+4,bits(96));store(g_ram+box+8,bits(0));
    store(g_ram+box+16,bits(x+32));store(g_ram+box+20,bits(144));store(g_ram+box+24,bits(1));
    Cpu c{};c.budget=10000000;c.r[4].w[0]=state;c.r[29].w[0]=sp;c.r[31].w[0]=0x33c260;
    c.vu0.vf[0].w[3]=bits(1);original_clip::run(c);
    check(c.pc==0x33c260,"original HiP Clip return");
    if(ld32(micro+8)!=unsigned(rejected)) std::cerr<<"Clip x="<<x<<" w="<<w<<" flag="<<ld32(micro+8)<<" expected="<<rejected<<'\n';
    check(ld32(micro+8)==unsigned(rejected),"original HiP Clip guardband visibility");
}
}

#include "native_model_shape_packets.hpp"

int main(int argc,char**argv) { try {
    using namespace ps2;check(argc==2,"ELF required");
    std::ifstream input(argv[1],std::ios::binary);const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    initial.assign(g_ram,g_ram+kRamSize);auto &wide=at1_widescreen::session();std::string error;
    paired_first(-80,96,1,false,false);
    paired_first(80,96,1,true,true);
    check(wide.bind_cold_boot(elf,error),"retail bind");
    check(wide.begin_frame(++frame),"native frame");
    for(const auto type:{0u,5u}) {
        paired_first(-80,96,1,false,true,true,type);
        paired_first(680,96,1,false,true,true,type);
        paired_first(80,96,1,true,true,true,type);
        paired_first(-80,96,1,false,true,false,type);
    }
    paired_first(-200,96,1,false,true);
    paired_first(-240,96,1,false,false);
    paired_first(80,-96,1,false,true);
    paired_first(80,-140,1,false,false);
    paired_first(-80,96,10000,false,true);  // no loss on the exact far plane
    paired_first(-80,96,20000,false,false);
    paired_first(-80,96,-1,false,false);
    paired_first(-80,96,0,false,false);
    paired_first(680,96,8,false,true,true,0,8);
    paired_first(680,96,9,false,false,true,0,8);
    ::at1::camera::publish_x_scale(::at1::camera::x_scale({14,9}));
    paired_first(-200,96,1,false,false);
    paired_first(-80,96,1,false,true);
    ::at1::camera::publish_x_scale(::at1::camera::classic_x_scale);
    paired_first(-80,96,1,false,false);
    paired_first(680,96,1,false,false);
    paired_first(80,96,1,true,true);
    ::at1::camera::publish_x_scale(::at1::camera::wide_x_scale);
    for(const auto type:{1u,2u,3u,4u}) {
        paired_sorted(-80,type,true);
        paired_sorted(680,type,true);
        paired_sorted(-240,type,false);
    }
    clip_guardband(-80,1,false);clip_guardband(680,1,false);
    clip_guardband(-1800,1,true);clip_guardband(2500,1,true);clip_guardband(-80,20000,true);
    clip_guardband(-80,1,true,1);
    clip_to_packets(-80,false);clip_to_packets(680,false);
    clip_to_packets(-1800,true);clip_to_packets(2500,true);
    wide.finish_frame(frame);
    paired_first(-80,96,1,false,false);
    std::cout<<checks<<" original model AOT visibility checks PASS (ASan/UBSan)\n";
    return 0;
} catch(const std::exception &error) { std::cerr<<error.what()<<'\n';return 1; } }
