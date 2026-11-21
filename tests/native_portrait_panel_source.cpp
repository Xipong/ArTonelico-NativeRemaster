#include "ps2/generated.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base=0, g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { std::abort(); }
#define TRAP_LOAD(W) std::uint##W##_t slow_ld##W(std::uint32_t) { std::abort(); }
#define TRAP_STORE(W) void slow_st##W(std::uint32_t,std::uint##W##_t) { std::abort(); }
TRAP_LOAD(8) TRAP_LOAD(16) TRAP_LOAD(32) TRAP_LOAD(64)
TRAP_STORE(8) TRAP_STORE(16) TRAP_STORE(32) TRAP_STORE(64)
#undef TRAP_LOAD
#undef TRAP_STORE
void slow_ld128(std::uint32_t,Reg128&) { std::abort(); }
void slow_st128(std::uint32_t,const Reg128&) { std::abort(); }
bool preempt(Cpu&) { std::abort(); }
void breakpoint(Cpu&,std::uint32_t) { std::abort(); }
std::uint32_t cfc2(Cpu&,unsigned) { std::abort(); }
void ctc2(Cpu&,unsigned,std::uint32_t) { std::abort(); }
}

using namespace ps2;
namespace {
constexpr unsigned display=0xade9c0, stack=0x1e00000, owner=0x573ee0, sentinel=0x1cf5f8;
struct Submission { unsigned list; int x,y; unsigned ret; };
std::vector<Submission> draws;
void done(Cpu& c) { c.pc=c.r[31].w[0]; }
void load(std::ifstream& elf,unsigned address,unsigned n) {
    assert(address+n<kRamSize);
    elf.seekg(address-0xff000);
    elf.read(reinterpret_cast<char*>(g_ram+address), n);
    assert(elf);
}
}

// Explicit controlled boundaries. Unsupported (animated-transform/rotated)
// branches must trap rather than masquerade as the ordinary list path.
void unit_0003(Cpu& c,unsigned e,unsigned) { assert(e==247||e==249); done(c); }
void unit_0004(Cpu& c,unsigned e,unsigned) { assert(e==255||e==264); done(c); }
void unit_000A(Cpu&,unsigned,unsigned) { std::abort(); }
void unit_000B(Cpu&,unsigned,unsigned) { std::abort(); }
void unit_00B5(Cpu&,unsigned,unsigned) { std::abort(); }
void unit_0006(Cpu& c,unsigned e,unsigned) {
    assert(e==77 && c.r[4].w[0]==display && c.r[31].w[0]==0x12597c);
    draws.push_back({c.r[5].w[0],c.r[6].sw[0],c.r[7].sw[0],ld32(c.r[29].w[0]+120)});
    done(c);
}
#include "portrait_panel_aot.inc"

namespace {
void seed(unsigned id,int panel_phase,int portrait_phase,unsigned side,bool active) {
    const auto p=owner+256*side;
    st32(p,id);
    st8(p+4,active);
    st32(p+8,0);
    st32(p+16,panel_phase);
    st32(p+20,portrait_phase);
    st16(p+170,std::uint16_t(-1));
    st32(p+224,0x43000000); // opacity 128, ordinary settled source state
    st32(p+240,0x43000000);
}
std::vector<Submission> run(unsigned id,int phase,unsigned side,bool active=true,int portrait_phase=-1) {
    for (unsigned i=0;i<3;++i) seed(id,phase,portrait_phase<0?phase:portrait_phase,i,i==side&&active);
    Cpu c{};
    c.budget=1000000;
    c.r[4].w[0]=display;
    c.r[29].w[0]=stack;
    c.r[31].w[0]=sentinel;
    draws.clear();
    unit_0009(c,85,0); // real three-slot story caller wrapper
    assert(c.pc==sentinel && c.r[29].w[0]==stack);
    return draws;
}
using Box=std::array<int,8>;
Box box(const Submission& s,unsigned i) {
    const auto p=s.list+48*i,r=ld32(p);
    assert(r && (ld32(p+12)==0));
    const auto x=s.x+std::int16_t(ld16(p+4)),y=s.y+std::int16_t(ld16(p+6));
    const auto u=ld16(r+2),v=ld16(r+4),w=ld16(r+10),h=ld16(r+12);
    return {x,y,x+w,y+h,u,v,u+w,v+h};
}
}

int main(int argc,char** argv) {
    assert(argc==2);
    std::ifstream elf(argv[1],std::ios::binary);
    load(elf,0x410c78,100);       // panel atlas records
    load(elf,0x4172d0,0x330);     // center/left/right panel lists and terminators
    load(elf,0x43cf20,0x130);     // portrait atlas records
    load(elf,0x441260,0x300);     // one captured left list and its right equivalent
    load(elf,0x443480,0x300);     // second pose with byte-equivalent relevant boxes
    load(elf,0x56e2a0,9*48);      // retail look-up rows, used by actual renderer root
    for (unsigned id:{1u,8u}) {
        const auto left=run(id,255,1);
        assert(left.size()==2 && left[0].ret==0x125460 && left[1].ret==0x125514);
        assert(left[0].list==(id==1?0x441260u:0x443480u) && left[1].list==0x417420);
        constexpr Box expected[]={
            {41,113,233,369,0,0,192,256},{233,177,297,369,192,64,256,256},
            {9,255,41,383,224,0,256,128},{103,81,199,113,0,96,96,128},
            {120,152,173,196,53,0,106,44},{-2,199,41,239,160,88,203,128},
            {-12,239,34,266,108,101,154,128},
            {0,362,128,448,0,0,128,86},{128,362,256,448,0,0,128,86},
            {256,362,305,448,0,170,49,256},{305,364,320,448,49,172,64,256},
        };
        for (unsigned i=0;i<7;++i) {
            const auto actual=box(left[0],i);
            if (actual!=expected[i]) {
                std::fprintf(stderr,"portrait id=%u part=%u:",id,i);
                for (int x:actual) std::fprintf(stderr," %d",x);
                std::fprintf(stderr,"\n");
                std::abort();
            }
        }
        for (unsigned i=0;i<4;++i) assert(box(left[1],i)==expected[i+7]);
        assert(ld32(left[1].list+48*4)==0);
        const auto incoming=run(id,128,1);
        assert(incoming.size()==2);
        assert(left[0].x-incoming[0].x==159 && left[1].x-incoming[1].x==159);
        assert(left[0].y==incoming[0].y && left[1].y==incoming[1].y);
        const auto split=run(id,255,1,true,128);
        assert(split.size()==2 && split[0].x==incoming[0].x && split[1].x==left[1].x);
        const auto right=run(id,255,2), opening_right=run(id,128,2);
        assert(right.size()==2 && opening_right.size()==2 && right[1].list==0x417510);
        assert(right[0].x-opening_right[0].x==right[1].x-opening_right[1].x);
        assert(right[1].x-opening_right[1].x==-159);
        const auto center=run(id,255,0), opening_center=run(id,128,0);
        assert(center.size()==2 && opening_center.size()==2 && center[1].list==0x4172d0);
        assert(center[0].x==opening_center[0].x && center[1].x==opening_center[1].x);
    }
    assert(run(1,255,1,false).empty());
}