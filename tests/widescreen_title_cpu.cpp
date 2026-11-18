#include "at1_widescreen.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("unexpected watch"); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected I/O read"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected I/O write"); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_st128(std::uint32_t,const Reg128&) { throw std::runtime_error("unexpected I/O write"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected preemption in bounded draw"); }
void breakpoint(Cpu&,std::uint32_t) { throw std::runtime_error("unexpected EE breakpoint"); }
}

using namespace ps2;
using namespace ps2::at1_widescreen;
using Bytes=std::vector<std::uint8_t>;
void check(bool pass,const char* why) { if(!pass)throw std::runtime_error(why); }

// Explicit offscreen boundaries: no live animation tick, texture/cache, DMA,
// idle timer or child wait. Every visible sprite's placement and packet writer
// are original AOT; unexpected external entries are not no-ops.
void unit_0001(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected DMA flush"); }
void unit_0003(Cpu& c,unsigned e,unsigned) {
    check(e==92||e==108||e==175||e==247||e==249||e==251,"unexpected GS state/cache entry");
    c.pc=c.r[31].w[0];
}
void unit_000D(Cpu& c,unsigned e,unsigned) {
    check(e==91,"unexpected title wait entry");
    c.pc=c.r[31].w[0];
}
void unit_000E(Cpu& c,unsigned e,unsigned) {
    check(e==15,"unexpected title blend-state entry");
    c.pc=c.r[31].w[0];
}
void unit_000F(Cpu& c,unsigned e,unsigned) {
    check(e==139||e==158,"unexpected title widget entry");
    c.pc=c.r[31].w[0];
}

namespace {
constexpr unsigned SP=0x1e00000, OBJECT=0x1600000, Q=0x1700000, BUFFER=0x1800000;
constexpr unsigned RETURN=0x11111110;
constexpr unsigned PACKET=80, X0=48, X1=64, BIAS=1728*16;
Bytes retail;
Cpu cpu(unsigned a0=Q,unsigned a1=OBJECT) {
    Cpu c{};
    c.budget=1000000; c.r[29].w[0]=SP; c.r[31].w[0]=RETURN;
    c.r[4].w[0]=a0; c.r[5].w[0]=a1;
    return c;
}
unsigned half(const Bytes& b,unsigned off) { return b.at(off)|(unsigned(b.at(off+1))<<8); }
struct Picture { Cpu final; Bytes packets, title, rows; };
void restore() {
    std::copy(retail.begin(),retail.end(),g_ram+0x100000);
    std::memset(g_ram+OBJECT,0,2464);
    st32(Q,BUFFER); st32(Q+48,0);
}
Picture capture(const Cpu& c) {
    check(c.pc==RETURN&&c.r[29].w[0]==SP,"title return ABI");
    const auto end=ld32(Q);
    check(end>=BUFFER && end<BUFFER+4096,"offscreen packet bounds");
    return {c,{g_ram+BUFFER,g_ram+end},{g_ram+OBJECT,g_ram+OBJECT+2464},
              {g_ram+0x42d8f0,g_ram+0x42d8f0+12*48}};
}
// Use the original widget record setup; initialize only its active animation
// flags because the fixture starts at a settled frame, not the fade scheduler.
void widget(unsigned offset,unsigned list,unsigned x,unsigned y,bool visible) {
    auto c=cpu(OBJECT+offset,list);
    c.r[6].w[0]=x; c.r[7].w[0]=y;
    unit_0007(c,104,0);
    st8(OBJECT+offset+17,visible); st8(OBJECT+offset+44,128);
}
Picture title(int selected,unsigned availability,bool child) {
    restore();
    st32(OBJECT+1044,128); st32(OBJECT+1040,64);
    st32(OBJECT+1036,1); // ordinary frame between idle audio/timer callbacks
    const auto root=selected>=0;
    widget(1048,0x42d830,198,336,!root);
    widget(1148,0x42d8f0,263,303,root);
    widget(1248,0x42db60,0,0,true);
    if(root) {
        st8(0xa7720c,availability&1); st8(0xc3f917,(availability>>1)&1);
        st32(OBJECT+2408,2+((availability&1)!=0)+((availability&2)!=0));
        st32(OBJECT+2396,(availability&1)?1:(availability&2)?2:3);
        st32(OBJECT+2400,(availability&1)?((availability&2)?2:3):3);
        st32(OBJECT+2404,3);
        st16(OBJECT+2378,selected);
        auto init=cpu(OBJECT);
        unit_0074(init,335,0); // original 2d3a48 selector map + row visual selection
        check(ld16(OBJECT+2378)==selected,"native selector changed fixture row");
    }
    auto c=child?cpu(Q):cpu();
    if(child) {
        // This second title-art route looks up the parent from the guest GP.
        c.r[28].w[0]=0x1500000; st32(0x1500000-21488,OBJECT);
        unit_0074(c,302,0); // 2d36f4, backdrop while a native child owns input
    } else {
        unit_0074(c,281,0); // 2d3504, original title draw callback
    }
    return capture(c);
}
Picture unrelated_title_template() {
    restore();
    auto c=cpu(Q,0x42d710); c.r[6].w[0]=55; c.r[7].w[0]=21;
    unit_0006(c,77,0); // same template, no title caller
    return capture(c);
}
void equal_state(const Picture& a,const Picture& b) {
    check(std::memcmp(&a.final,&b.final,sizeof(Cpu))==0,"title CPU changed");
    check(a.title==b.title && a.rows==b.rows,"title animation/selection/row map changed");
}
void verify_composition(const Bytes& base,const Bytes& fixed,unsigned expected) {
    check(base.size()==expected*PACKET && fixed.size()==base.size(),"title primitive count");
    auto want=base;
    for(unsigned i=0;i<base.size();i+=PACKET) {
        for(unsigned field:{X0,X1}) {
            const auto original=half(base,i+field);
            const auto x=80*16+3*(original-BIAS)/4+BIAS;
            check(original>=BIAS && original<=BIAS+640*16,"retail endpoints inside authored canvas");
            want[i+field]=static_cast<std::uint8_t>(x);
            want[i+field+1]=static_cast<std::uint8_t>(x>>8);
        }
        // Equal physical width when displayed at the same height. Raw wide
        // presentation was 4/3 wider; this is not an origin-only adjustment.
        const auto width=half(base,i+X1)-half(base,i+X0);
        if(4*(half(fixed,i+X1)-half(fixed,i+X0))!=3*width) {
            std::cerr<<"title packet "<<i/PACKET<<" width "<<width<<" -> "
                     <<half(fixed,i+X1)-half(fixed,i+X0)<<'\n';
            throw std::runtime_error("title sprite still stretched at 16:9");
        }
    }
    check(fixed==want,"title endpoint composition or non-X packet byte drift");
    for(unsigned plane:{0u,5u}) {
        const auto origin=plane*PACKET;
        check(half(fixed,origin+X1)==half(fixed,origin+PACKET+X0),"gap at title artwork tile seam");
        check(half(fixed,origin+2*PACKET+X1)==half(fixed,origin+3*PACKET+X0),"gap at title artwork lower tile seam");
    }
    check(half(fixed,X0)==BIAS+121*16+4,"left edge safe anchor");
    check(half(fixed,4*PACKET+X1)==BIAS+518*16+12,"right edge safe anchor");
}
}

int main(int argc,char** argv) { try {
    check(argc==2,"ELF required");
    std::ifstream in(argv[1],std::ios::binary);
    Bytes elf((std::istreambuf_iterator<char>(in)),{});
    check(elf.size()==9974324,"retail ELF size");
    retail.assign(elf.begin()+0x1000,elf.begin()+0x1000+9938616);
    restore();
    auto& patch=session(); std::string error;
    const auto disabled=title(-1,0,false);
    check(patch.bind_cold_boot(elf,error),error.c_str());
    retail.assign(g_ram+0x100000,g_ram+0x100000+retail.size());
    const auto inactive=title(-1,0,false);
    check(disabled.packets==inactive.packets,"native 4:3 packets changed");
    equal_state(disabled,inactive);
    unsigned frame=0;
    auto verify=[&](int row,unsigned availability,bool child,unsigned count) {
        auto base=title(row,availability,child);
        check(patch.begin_frame(++frame),"wide frame begin");
        auto fixed=title(row,availability,child);
        verify_composition(base.packets,fixed.packets,count);
        equal_state(base,fixed);
        auto stamp=patch.finish_frame(frame);
        check(stamp.aspect==DisplayAspect::hor_plus_16_9&&stamp.ui_vertices==2*count,"title frame coverage");
    };
    verify(-1,0,false,14);
    verify(-1,0,true,14);
    for(unsigned availability=0;availability<4;++availability) {
        const unsigned count=2+((availability&1)!=0)+((availability&2)!=0);
        for(unsigned row=0;row<count;++row)
            verify(static_cast<int>(row),availability,false,13+count);
    }
    verify(3,3,true,17); // child backdrop path with root labels still visible
    const auto foreign=unrelated_title_template();
    check(patch.begin_frame(++frame),"foreign frame begin");
    check(unrelated_title_template().packets==foreign.packets,"foreign draw using title assets moved");
    check(patch.finish_frame(frame).ui_vertices==0,"foreign witness recorded");
    check(patch.begin_frame(++frame),"movie frame begin");
    patch.movie_packet();
    const auto movie=title(-1,0,false);
    check(movie.packets==inactive.packets,"movie-tagged frame double corrected");
    equal_state(movie,inactive);
    const auto stamp=patch.finish_frame(frame);
    check(stamp.aspect==DisplayAspect::native_4_3&&stamp.movie_draws==1&&!stamp.ui_vertices,"FMV classification changed");
    check(patch.begin_frame(++frame),"mixed frame begin");
    verify_composition(inactive.packets,title(-1,0,false).packets,14);
    patch.movie_packet();
    check(patch.finish_frame(frame).aspect==DisplayAspect::unsupported_mixed,"late movie must not authenticate wide title");
    verify(-1,0,false,14); // no movie/foreign state carried into the next title draw
    std::cout << "PASS: title press-start/child backdrop/all 12 selector variants; actual packet widths, seams, ABI and movie gate\n";
    return 0;
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; } }
