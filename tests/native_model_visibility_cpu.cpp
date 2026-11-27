// Exact retail model projection, viewport rejection and caller control flow.
// Resource/material/DMA execution is an explicit controlled boundary here;
// production admission separately authenticates the entire callback tree.
#include "at1_widescreen.hpp"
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
void (*after_draw)() = nullptr;
bool stale_sorted_accept=false;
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
        original_cull::run(c);
        // Test-only stale result at the actual sorted caller continuation.
        // Leave the projected vertices, axis count and all other data intact.
        if (stale_sorted_accept && c.pc==0x150194 && c.r[17].w[0]==0 &&
            c.r[2].d[0]==1 && c.r[13].d[0]==2) c.r[2].d[0]=0;
        return;
    }
    if (address == 0x12ec28) return original_sort::run(c);
    if (address == 0x341c70) return original_clip_matrix::run(c);
    if (address == 0x342898) return original_clip_bounds::run(c);
    switch (address) {
    case 0x14f7c4:
        draw_order.at(draws++) = c.r[4].w[0];
        render_v0 = c.r[2].w[0];
        if (after_draw) after_draw();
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
}

namespace {
using namespace ps2;
constexpr unsigned sp=0x1e00000, object=0x1a00000, list=0x1a10000;
constexpr unsigned interior=object+0x1000;
constexpr unsigned camera=0xc26870, matrix=camera+192;
constexpr unsigned graph_root=0x1b40000,graph_micro=0x1b40100,graph_hrchy=0x1b40200;
constexpr unsigned graph_shape=0x1b40300,graph_clip=0x1b40400;
constexpr unsigned micro_state=0x1b41000,hrchy_state=0x1b41100,graph_shape_state=0x1b41200,clip_state=0x1b41300;
constexpr unsigned graph_common=0x1b42000,hierarchy_blob=0x1b43000,micro_blob=0x1b44000;
constexpr unsigned graph_pool=0x1c00000,graph_buffer=0x1c10000;
unsigned checks{};std::uint64_t frame{};std::vector<std::uint8_t> initial;
void check(bool ok,const char*why) { ++checks; if(!ok) throw std::runtime_error(why); }
unsigned bits(float v) { return std::bit_cast<unsigned>(v); }

void graph() {
    // A controlled, fully linked receiver input. The callback bodies and
    // source packet writer are exercised separately below, without an asset dump.
    store(g_ram+object,graph_root);store(g_ram+object+4,graph_micro);
    store(g_ram+object+12,graph_hrchy);store(g_ram+object+20,graph_common);
    store(g_ram+object+40,object+320);
    store(g_ram+graph_root+16,std::uint8_t(4));
    const std::array<unsigned,4> nodes{graph_micro,graph_hrchy,graph_shape,graph_clip};
    const std::array<unsigned,4> functions{0x3360d0,0x338d80,0x338378,0x33c190};
    const std::array<unsigned,4> states{micro_state,hrchy_state,graph_shape_state,clip_state};
    for(unsigned i=0;i<nodes.size();++i) {
        const std::uint64_t id=(std::uint64_t(i+1)<<32)|0x10100;
        store(g_ram+nodes[i],id);store(g_ram+nodes[i]+8,functions[i]);store(g_ram+nodes[i]+24,states[i]);
        store(g_ram+graph_root+32+16*i,id);store(g_ram+graph_root+40+16*i,nodes[i]);
    }
    store(g_ram+graph_micro+17,std::uint8_t(1));
    store(g_ram+graph_micro+32,ld64(0xa638b0));store(g_ram+graph_micro+40,graph_common-16);
    store(g_ram+graph_common-16,ld64(0xa638b0));
    store(g_ram+micro_state+36,0x1b48000u);store(g_ram+micro_state+40,0x1b48100u);
    store(g_ram+micro_state+44,graph_pool);store(g_ram+micro_state+52,2u);
    store(g_ram+0x1b48000,graph_pool);store(g_ram+0x1b48004,graph_pool);
    store(g_ram+hrchy_state,hierarchy_blob);store(g_ram+hrchy_state+4,micro_blob);
    store(g_ram+graph_hrchy+28,object+40);store(g_ram+hierarchy_blob+12,1u);
    store(g_ram+hierarchy_blob+16+52,~0u);store(g_ram+micro_blob+12,1u);
    store(g_ram+clip_state,1u);store(g_ram+clip_state+4,0x1b45000u);
    store(g_ram+clip_state+8,micro_blob+16);store(g_ram+clip_state+12,graph_common);
    store(g_ram+graph_shape_state,0x1b47000u);store(g_ram+0x1b4700c,1u);
    store(g_ram+graph_shape_state+12,micro_blob);store(g_ram+graph_shape_state+52,0x1b46000u);
    store(g_ram+graph_shape_state+56,0x1b46100u);store(g_ram+0x1b46000,~0u);
    store(g_ram+0x1b46100,0x1234u);
    store(g_ram+0xa83708,graph_pool);store(g_ram+0xa8370c,3u);
    store(g_ram+0xa83710,0u);store(g_ram+0xa83740,graph_pool+36);
    for(unsigned i=0;i<3;++i) {
        const auto d=graph_pool+36*i,b=graph_buffer+8192*i;
        store(g_ram+d,b);store(g_ram+d+4,b+4096);store(g_ram+d+8,b);
        store(g_ram+d+12,256u);store(g_ram+d+16,i<2?1u:0u);store(g_ram+d+28,d);
    }
    store(g_ram+graph_pool+32,0x1234u);
    store(g_ram+0x8be684,0x1b49000u);store(g_ram+0x1b49008,0x1b49100u);
}

void setup(float x,float y,float width=32,float height=48,float w=1,unsigned type=0) {
    std::memcpy(g_ram,initial.data(),kRamSize);std::memset(g_spr,0x65,kScratchpadSize);
    std::memset(g_ram+object,0,608);store(g_ram+list,object);
    store(g_ram+object+88,type);store(g_ram+object+512,1u);store(g_ram+object+596,1u);
    store(g_ram+object+44,1u);store(g_ram+object+520,~0u);
    graph();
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
    after_draw = nullptr;
}

Cpu projected(unsigned continuation=0x14fcec,unsigned parent=0x150018) {
    Cpu c{};c.pc=0x14f4bc;c.budget=10000000;c.r[4].w[0]=object;c.r[29].w[0]=sp;c.r[31].w[0]=continuation;
    c.vu0.vf[0].w[3]=bits(1);
    if(continuation==0x14fcec) {
        c.r[16].w[0]=object;c.r[17].w[0]=list;c.r[18].w[0]=1;
        store(g_ram+sp,0ull);store(g_ram+sp+8,std::uint64_t(parent));
    } else {
        c.r[16].w[0]=list;c.r[17].w[0]=0;c.r[18].w[0]=list;c.r[19].w[0]=1;
    }
    original_cull::run(c);check(c.pc==continuation,"original cull return");return c;
}

Cpu caller(unsigned parent=0x150018) {
    Cpu c{};c.pc=0x14fccc;c.budget=10000000;c.r[4].w[0]=object;c.r[29].w[0]=sp+16;
    c.r[31].w[0]=parent;c.r[16].w[0]=0;c.r[17].w[0]=list;c.r[18].w[0]=1;
    c.vu0.vf[0].w[3]=bits(1);return c;
}

bool decision(const Cpu &c,unsigned pc=0x14fcec) {
    const Cpu before=c;const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize),spr(g_spr,g_spr+kScratchpadSize);
    const bool result=at1_widescreen::session().native_model_visible(c,pc);
    check(!std::memcmp(&before,&c,sizeof c),"predicate changed CPU");
    check(!std::memcmp(ram.data(),g_ram,kRamSize),"predicate changed RAM");
    check(!std::memcmp(spr.data(),g_spr,kScratchpadSize),"predicate changed scratchpad");return result;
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

void paired_sorted(float x, float y, unsigned type, bool admitted,
                   void (*interrupt)() = nullptr) {
    setup(x,y,32,48,1,type);
    store(g_ram + object + 308, 1u);
    std::memcpy(g_ram + interior, g_ram + object, 608);
    store(g_ram + interior + 88, 3u);
    for (unsigned i=0; i<8; ++i) {
        store(g_ram + interior + 144 + 16*i, bits(i&1 ? 112.f : 80.f));
        store(g_ram + interior + 148 + 16*i, bits(i&2 ? 144.f : 96.f));
    }
    store(g_ram + list + 4, interior);
    const std::vector<std::uint8_t> before(g_ram, g_ram+kRamSize);
    auto original = sorted_caller(2), native = original;
    original_sorted::run(original);
    check(draws==1 && draw_order[0]==interior,"original sorted draw order");
    check(ld32(object + 108)==1 && !auxiliary,"original sorted reject");
    const auto baseline_materials = materials;
    const std::vector<std::uint8_t> expected(g_ram, g_ram+kRamSize);

    std::memcpy(g_ram,before.data(),kRamSize);
    draws=auxiliary=materials=0;
    after_draw = interrupt;
    native_sorted::run(native);
    after_draw = nullptr;
    check(draws==1u+unsigned(admitted) && draw_order[0]==interior,"native sorted draw order");
    if (admitted) check(draw_order[1]==object,"fringe missing from original sorted batch");
    check(ld32(object + 108)==1 && !auxiliary,"native sorted changed source visibility or update");
    check(!std::memcmp(expected.data()+object, g_ram+object,608),"sorted object metadata changed");
    check(materials==baseline_materials,"native sorted changed ordinary material callbacks");
    if (!admitted && !interrupt) {
        check(!std::memcmp(expected.data(),g_ram,kRamSize),"sorted refusal changed RAM");
        check(!std::memcmp(&original,&native,sizeof native),"sorted refusal changed CPU");
    }
}

void sorted_outside_acceptance(bool authenticated) {
    setup(-240,96,32,48,1,3);
    store(g_ram + object + 308,1u);
    std::memcpy(g_ram + interior,g_ram + object,608);
    for(unsigned i=0;i<8;++i) {
        store(g_ram + interior + 144 + 16*i,bits(i&1 ? 112.f : 80.f));
        store(g_ram + interior + 148 + 16*i,bits(i&2 ? 144.f : 96.f));
    }
    store(g_ram+list+4,interior);
    if(!authenticated)store(g_ram+graph_shape+8,0x339e90u); // unsupported callback
    const std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);
    auto stock=sorted_caller(2),native=stock;
    stale_sorted_accept=true;
    original_sorted::run(stock);
    check(draws==2 && ld32(object+108)==0,"stale stock accept control");
    const std::vector<std::uint8_t> expected(g_ram,g_ram+kRamSize);
    std::memcpy(g_ram,before.data(),kRamSize);
    draws=auxiliary=materials=0;
    native_sorted::run(native);
    stale_sorted_accept=false;
    if(authenticated) {
        check(draws==1 && draw_order[0]==interior,"native outside candidate entered the sort list");
        check(ld32(object+108)==0,"native cull changed gameplay visibility flag");
        check(!std::memcmp(expected.data()+object,g_ram+object,608),"native cull changed source object");
    } else {
        check(draws==2,"unknown graph lost original sorted acceptance");
        check(!std::memcmp(expected.data(),g_ram,kRamSize),"unknown graph changed source RAM");
        check(!std::memcmp(&stock,&native,sizeof native),"unknown graph changed source CPU");
    }
}

template<class Mutation> void refused(const char*name,Mutation mutate) {
    setup(-80,96);auto native=projected();mutate(native);
    if(decision(native)) { std::cerr<<"admitted negative: "<<name<<'\n';check(false,"guard negative admitted"); }
    auto original=native;
    const std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize),spr(g_spr,g_spr+kScratchpadSize);
    original_model::run(original);const std::vector<std::uint8_t> expected(g_ram,g_ram+kRamSize);
    const auto baseline=draws;draws=0;std::memcpy(g_ram,before.data(),kRamSize);
    native_model::run(native);
    check(!draws&&!baseline,"refusal reached render boundary");
    check(!std::memcmp(&original,&native,sizeof native),"refusal changed caller CPU");
    check(!std::memcmp(expected.data(),g_ram,kRamSize),"refusal changed caller RAM");
    check(!std::memcmp(spr.data(),g_spr,kScratchpadSize),"refusal changed caller scratchpad");
}

void graph_refusals() {
    for(const auto fn:{0x339e90u,0x33ce78u,0x123456u})
        refused("stateful or unknown callback",[=](Cpu&){store(g_ram+graph_shape+8,fn);});
    refused("graph cycle",[](Cpu&){store(g_ram+graph_hrchy+16,std::uint8_t(1));
        store(g_ram+graph_hrchy+32,ld64(graph_root));store(g_ram+graph_hrchy+40,graph_root);});
    refused("shared node",[](Cpu&){store(g_ram+graph_root+48,ld64(graph_micro));store(g_ram+graph_root+56,graph_micro);});
    refused("signed child count",[](Cpu&){store(g_ram+graph_root+16,std::uint8_t(128));});
    refused("signed data count",[](Cpu&){store(g_ram+graph_micro+17,std::uint8_t(255));});
    refused("edge identity",[](Cpu&){g_ram[graph_root+33]^=1;});
    refused("resource identity",[](Cpu&){g_ram[graph_micro+33]^=1;});
    refused("state extent",[](Cpu&){store(g_ram+graph_shape+24,kRamSize-16);});
    refused("hierarchy cycle",[](Cpu&){store(g_ram+hierarchy_blob+16+52,0u);});
    refused("hierarchy count",[](Cpu&){store(g_ram+hierarchy_blob+12,513u);});
    refused("Clip record binding",[](Cpu&){store(g_ram+clip_state+8,micro_blob+20);});
    refused("Shape record binding",[](Cpu&){store(g_ram+graph_shape_state+12,micro_blob+16);});
    refused("common overwrites later state",[](Cpu&){store(g_ram+graph_hrchy+24,graph_common+208);
        store(g_ram+graph_common+208,hierarchy_blob);store(g_ram+graph_common+212,micro_blob);});
    refused("matrix overwrites flags metadata",[](Cpu&){store(g_ram+micro_state+40,micro_blob+32);});
    refused("fixed template metadata alias",[](Cpu&){store(g_ram+micro_state+40,0xa837b0u);});
    refused("future stack metadata",[](Cpu&){std::memcpy(g_ram+sp-256,g_ram+graph_root,96);store(g_ram+object,sp-256);});
    refused("foreign hierarchy parameter",[](Cpu&){store(g_ram+graph_hrchy+28,~0u);});
    refused("foreign hierarchy matrix",[](Cpu&){store(g_ram+object+40,graph_common);});
    refused("unbounded remaining",[](Cpu&){store(g_ram+graph_pool+12,0x10000000u);});
    refused("unaligned cursor",[](Cpu&){store(g_ram+graph_pool+8,graph_buffer+1);});
    refused("foreign active context",[](Cpu&){store(g_ram+0xa83710,graph_hrchy);});
    refused("nested active context",[](Cpu&){store(g_ram+0xa83710,graph_pool);});
    refused("foreign queue",[](Cpu&){store(g_ram+0xa83740,graph_hrchy);});
    refused("foreign descriptor link",[](Cpu&){store(g_ram+graph_pool+20,graph_hrchy);});
    refused("descriptor cycle",[](Cpu&){store(g_ram+graph_pool+20,graph_pool);});
    refused("free cached packet",[](Cpu&){store(g_ram+graph_pool+16,0u);});
    refused("exhausted allocator",[](Cpu&){store(g_ram+graph_pool+88,1u);});
    refused("queue budget",[](Cpu&){const auto d=graph_pool+36;
        store(g_ram+d+8,ld32(d+4)-3*16);store(g_ram+d+12,3u);});
    refused("Shape budget",[](Cpu&){const auto d=graph_pool+72;
        store(g_ram+d+8,ld32(d+4)-6*16);store(g_ram+d+12,6u);});
    refused("source is queue",[](Cpu&){store(g_ram+0xa83740,graph_pool);});
    refused("source in queue chain",[](Cpu&){store(g_ram+graph_pool+24,graph_pool+36);
        store(g_ram+graph_pool+56,graph_pool);store(g_ram+graph_pool+64,graph_pool);});
    refused("buffer overwrites transforms",[](Cpu&){const auto d=graph_pool+72;
        store(g_ram+d,micro_blob+32);store(g_ram+d+4,micro_blob+160);
        store(g_ram+d+8,micro_blob+32);store(g_ram+d+12,8u);});
    refused("overlapping pool buffers",[](Cpu&){const auto d=graph_pool+72;
        store(g_ram+d,graph_buffer+128);store(g_ram+d+4,graph_buffer+384);
        store(g_ram+d+8,graph_buffer+128);store(g_ram+d+12,16u);});
    refused("pool role aliases node",[](Cpu&){store(g_ram+0xa83708,graph_micro);store(g_ram+0xa8370c,1u);});
    refused("missing Shape packet ID",[](Cpu&){store(g_ram+0x1b46100,0xf0f0f0f0u);});
    refused("temporary Shape packet ID",[](Cpu&){store(g_ram+graph_pool+32,0x8fffffffu);store(g_ram+0x1b46100,0x8fffffffu);});
    refused("code drift",[](Cpu&){g_ram[0x33c244]^=1;});
    refused("registry drift",[](Cpu&){g_ram[0x592cc8]^=1;});
    refused("cull source drift",[](Cpu&){g_ram[0x14f4bc]^=1;});
    refused("parent owner",[](Cpu&){store(g_ram+sp+8,std::uint64_t(0x123456));});
    refused("list owner",[](Cpu&){store(g_ram+list,object+16);});
    refused("foreign object type",[](Cpu&){store(g_ram+object+88,1u);});
    for(const auto material:{7u,8u,10u})
        refused("stateful UV material",[=](Cpu&){store(g_ram+object+44,material);});
    refused("bone rotation update",[](Cpu&){store(g_ram+object+520,0u);});
    for(const auto offset:{96u,304u,568u,592u})
        refused("unsupported object path",[=](Cpu&){store(g_ram+object+offset,1u);});
}

void graph_variants() {
    setup(-80,96);auto c=projected();
    for(const auto d:{graph_pool+36,graph_pool+72}) {
        const auto remaining=d==graph_pool+36?4u:7u;
        store(g_ram+d+8,ld32(d+4)-16*remaining);store(g_ram+d+12,remaining);
    }
    check(decision(c),"exact queue/Shape capacity refused");
    setup(-80,96);c=projected();store(g_ram+0xa83740,0u);store(g_ram+graph_pool+52,0u);
    check(decision(c),"first source queue allocation refused");
    setup(-80,96);c=projected();store(g_ram+graph_shape_state+48,1u);store(g_ram+graph_shape_state+60,graph_pool);
    check(decision(c),"cached Shape refused");
    store(g_ram+0xa83740,0u);store(g_ram+graph_pool+52,0u);
    store(g_ram+graph_pool+44,ld32(graph_pool+40)-4*16);store(g_ram+graph_pool+48,4u);
    check(decision(c),"cached Shape first queue threshold refused");
    setup(-80,96);c=projected();store(g_ram+object,graph_root|0x20000000u);
    store(g_ram+graph_root+40,graph_micro|0x30000000u);store(g_ram+graph_micro+24,micro_state|0x80000000u);
    store(g_ram+hrchy_state+4,micro_blob|0xa0000000u);store(g_ram+0xa83708,graph_pool|0x20000000u);
    check(decision(c),"runtime RAM aliases refused");
}

void paired_first(bool fringe,float x,float y,unsigned type=0) {
    const auto parent=type==5?0x14ff18u:0x150018u;
    setup(x,y,32,48,1,type);auto original=caller(parent),native=original;
    const std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);
    original_model::run(original);
    const std::vector<std::uint8_t> expected(g_ram,g_ram+kRamSize),spr(g_spr,g_spr+kScratchpadSize);
    const unsigned baseline=draws;draws=0;std::memcpy(g_ram,before.data(),kRamSize);
    native_model::run(native);
    check(draws==baseline+(fringe?1:0),"first caller draw count");
    check(!auxiliary,"unexpected auxiliary path");
    check(!std::memcmp(expected.data()+object,g_ram+object,608),"model gameplay fields changed");
    check(!std::memcmp(spr.data(),g_spr,kScratchpadSize),"packet boundary mutated scratchpad");
    if(fringe) check(baseline==0&&render_v0==1,"source cull return overwritten");
    else {
        check(!std::memcmp(&original,&native,sizeof native),"canonical caller CPU differs");
        check(!std::memcmp(expected.data(),g_ram,kRamSize),"canonical caller RAM differs");
    }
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
    paired_first(false,-80,96);paired_first(false,80,96);paired_first(false,680,96);
    check(wide.bind_cold_boot(elf,error),"retail bind");check(wide.begin_frame(++frame),"native frame");
    for(const unsigned type:{0u,5u}) {
        paired_first(true,-80,96,type);paired_first(true,680,96,type);
        paired_first(false,80,96,type);
        paired_first(true,80,-96,type);paired_first(true,80,460,type);
        paired_first(true,-80,-96,type);paired_first(true,680,460,type);
        paired_first(false,80,-130,type);paired_first(false,680,530,type);
        for(float x:{-200.f,-80.f,680.f,800.f}) {
            setup(x,96,32,48,1,type);auto c=projected(0x14fcec,type==5?0x14ff18:0x150018);
            check(c.r[2].w[0]==1&&c.r[13].w[0]==2&&c.r[11].w[0]==1,"source X-only rejection");
            check(decision(c),"native model fringe refused");
        }
    }
    // The original axis-loop witness still authenticates the real bounds;
    // stale return values alone do not own admission on the unsorted path.
    setup(-80,96);auto stale=projected();
    check(stale.r[2].d[0]==1 && decision(stale),"native fringe");
    stale.r[2].d[0]=0;
    check(decision(stale),"native fringe with stock acceptance");
    setup(-230,96);stale=projected();
    check(stale.r[2].d[0]==1 && !decision(stale),"native outside");
    stale.r[2].d[0]=0;
    check(!decision(stale),"native outside with stale stock acceptance");
    // A failed source witness must not suppress a stock-accepted model.
    stale.r[13].d[0]=0;
    check(decision(stale),"unknown source preserves original acceptance");
    setup(80,96);stale=projected();
    check(stale.r[2].d[0]==0 && decision(stale),"original acceptance preserved");
    for (float x : {80.f,-80.f}) {
        for (const auto xy : std::array<std::array<float,2>,2>{{{x,-48.f-1274.f/16.f},{x,448.f+1274.f/16.f}}}) {
            setup(xy[0],xy[1]);auto c=projected();
            check(c.r[2].w[0]==1 && c.r[13].w[0]==2 && c.r[11].w[0]==unsigned(x>0) &&
                  decision(c),"source Y-only and corner rejections retain the exact inside sample");
            c.r[11].d[0] ^= 1;
            check(!decision(c),"model axis count must match the original projected bounds");
        }
    }
    for (const auto xy : std::array<std::array<float,2>,8>{{
            {-230,96},{850,96},{-80,-48.f-1275.f/16.f},{680,448.f+1275.f/16.f},
            {80,-48.f-1275.f/16.f},{80,448.f+1275.f/16.f},{-1800,96},{2500,96}}}) {
        setup(xy[0],xy[1]);auto c=projected();check(!decision(c),"outside the apron or hardware reject lost");
    }
    for(float w:{-1.f,0.f,.5f,20000.f}) {
        setup(-80,96,32,48,w);auto c=projected();check(!decision(c),"W/far reject lost");
    }
    clip_guardband(-80,1,false);clip_guardband(680,1,false);
    clip_guardband(-1800,1,true);clip_guardband(2500,1,true);clip_guardband(-80,20000,true);
    clip_guardband(-80,1,true,1); // Exact source near-plane equality remains rejected.
    clip_to_packets(-80,false);clip_to_packets(680,false);
    clip_to_packets(-1800,true);clip_to_packets(2500,true);
    graph_refusals();graph_variants();
    paired_sorted(-80,96,3,true);
    paired_sorted(680,96,3,true);
    paired_sorted(-180,96,3,true);
    paired_sorted(-240,96,3,false);
    sorted_outside_acceptance(true);
    sorted_outside_acceptance(false);
    paired_sorted(80,-96,3,true);
    paired_sorted(-80,-96,3,true);
    paired_sorted(680,460,3,true);
    paired_sorted(-80,-130,3,false);
    paired_sorted(680,530,3,false);
    paired_sorted(-80,96,2,false);
    paired_sorted(-80,96,3,false, [] { at1_widescreen::session().finish_frame(frame); });
    check(wide.begin_frame(++frame),"new sorted test frame");
    paired_sorted(-80,96,3,false, [] { store(g_ram + graph_shape + 8,0x339e90u); });
    setup(-80,96);auto c=projected(0x150194);check(c.r[2].w[0]==1&&!decision(c,0x150194),"sorted caller admitted");
    for(unsigned type=1;type<=4;++type) {
        setup(-80,96,32,48,1,type);
        auto original=sorted_caller(1);
        auto native=original;const std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);
        original_sorted::run(original);const std::vector<std::uint8_t> expected(g_ram,g_ram+kRamSize);
        std::memcpy(g_ram,before.data(),kRamSize);native_sorted::run(native);
        check(!std::memcmp(&original,&native,sizeof native),"sorted fallback CPU differs");
        check(!std::memcmp(expected.data(),g_ram,kRamSize),"sorted fallback RAM differs");
        check(ld32(object+108)==1&&!draws,"sorted original hidden field/draw differs");
    }
    wide.finish_frame(frame);setup(-80,96);c=projected();check(!decision(c),"unowned frame admitted");
    std::cout<<checks<<" original model AOT visibility checks PASS (ASan/UBSan)\n";
    return 0;
} catch(const std::exception &error) { std::cerr<<error.what()<<'\n';return 1; } }
