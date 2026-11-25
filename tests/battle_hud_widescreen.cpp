#include "at1_widescreen.hpp"
#include "at1_battle_numbers_source.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on=false;
bool preempt(Cpu &) { throw std::runtime_error("unexpected EE preemption"); }
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("watch"); }
void breakpoint(Cpu&,std::uint32_t) { throw std::runtime_error("unexpected EE breakpoint"); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected IO load"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
void slow_ld128(std::uint32_t, Reg128 &) { throw std::runtime_error("unexpected IO load128"); }
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected IO store"); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
}
using namespace ps2;
void battle_frame(Cpu&, unsigned);
void battle_charge_list(Cpu&, unsigned);
void check(bool ok,const char *why) { if (!ok) throw std::runtime_error(why); }
void unit_0001(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected packet flush"); }
void unit_0004(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected texture load"); }
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    check(entry==175,"expected resident texture selection");
    c.pc=c.r[31].w[0];
}
constexpr unsigned listsp=0x1d00000, packet=0x1b00000, first=0x4a2d78, last=0x4a31f8;

std::vector<std::array<unsigned,3>> charge_rows;
void record_charge_row(Cpu &c) { charge_rows.push_back({c.r[5].w[0],c.r[6].w[0],c.r[7].w[0]}); }

void verify_charge_source(bool wide) {
    namespace hud = ps2::at1_battle_hud;
    namespace packets = ::at1::hud_packets;
    constexpr unsigned battle=0x1700000, b= battle+hud::burst_offset, p=battle+hud::party_offset;
    st32(0x863dd0,battle);
    st8(battle+0x1260e0+28199,1);
    st32(b,0);
    st16(b+40+100,540);
    st16(b+40+102,180); // stock white 1859% starts at (485,156)
    st32(p+4,1728*16); st32(p+8,1824*16); st64(p+448,0x10000);
    for (unsigned i=0; i<4; ++i) st16(p+64+96*i+56,i==0 ? 0 : 0xffff);
    packets::frame_provider=+[]()->std::uint64_t{return 42;};
    Cpu c{};
    c.budget=10000;
    set32(c.r[6],570);
    set32(c.r[7],125);
    set32(c.r[23],battle);
    set32(c.r[18],0x7777); // enclosing call's saved origin is not modified
    set32(c.r[29],listsp);
    set32(c.r[31],0x307a58);
    st64(listsp,battle+hud::charge_offset);
    st64(listsp+8,0x2f41c4);
    st64(listsp+32,0x1cf4b4);
    const unsigned numeric=0x4a8088, value=ld32(numeric+16), white=ld32(hud::burst_sign+48+16);
    check(ld32(0x8aee94)==0x8ae748 && ld32(0x8ae83c)==0x4a8058 && ld32(0x8ae8b4)==numeric,
          "effect 7 binds sign and multiplier as distinct source rows");
    check(ld32(0x307a50)==0x0c046418 && ld32(0x2f41bc)==0x0c0c1e7b && ld32(0x1cf4ac)==0x0c0bd05b,
          "exact battle effect caller identity");
    check(ld32(0x4a8058)==0x4a18dc && ld16(0x4a8058+12)==7 && ld32(numeric)==0x4a1940 &&
          ld16(numeric+12)==22, "purple effect descriptor sources/types");
    st32(numeric+16,190);
    st32(hud::burst_sign+48+16,1859);

    auto *start=g_ram+0x4a8058;
    const std::vector<std::uint8_t> original(start,start+100);
    const auto verify=[&](unsigned d, unsigned n, unsigned x) {
        auto run=c;
        set32(run.r[5],d);
        charge_rows.clear();
        battle_charge_list(run,0);
        check(run.pc==0x307a58u && run.r[29].w[0]==listsp && run.r[18].w[0]==0x7777,
              "purple effect continuation and callee-saved registers");
        check(std::equal(original.begin(),original.end(),start),"purple effect descriptors changed");
        check(charge_rows.size()==n,"complete charge list");
        for (unsigned i=0;i<n;++i) {
            const std::array expected{d+48*i,(1728u+x)*16,(1824u+125)*16};
            check(charge_rows[i]==expected,"both original charge rows must share the same group placement");
        }
    };
    packets::enabled=false;
    verify(0x4a8058,2,wide?440:570); // purple right x=613; the stock white begins at x=485
    st16(b+40+102,200); // no vertical intersection with the original white row
    verify(0x4a8058,2,570);
    packets::enabled=true;
    // The native HUD can be enabled even when this white row was refused.
    // Neither a capability flag nor live party positions prove it was docked.
    verify(0x4a8058,2,570);
    const auto acknowledge=[&](unsigned sp,std::uint64_t generation) {
        namespace num = ::at1::battle_numbers;
        num::Draw white_draw;
        const auto eligible=num::percentage({*num::format(1859),485*16,176*16,16});
        check(bool(eligible),"white row must fit before a native receipt can exist");
        white_draw.row=*eligible;
        white_draw.row.placement={{505*16,629*16,180*16},42,generation};
        white_draw.frame=42;white_draw.epoch=generation;white_draw.wide=wide;
        Cpu white_cpu{}; set32(white_cpu.r[29],sp);
        st64(sp+64,b);st64(sp+96,0x1cf414);
        ps2::at1_battle_numbers_source::detail::remember_docked_burst(white_cpu,white_draw);
        // The earlier writer has returned; the same stack area is reused.
        st64(listsp,battle+hud::charge_offset);
        st64(listsp+8,0x2f41c4);
        st64(listsp+32,0x1cf4b4);
    };
    const auto generation=packets::epoch.load();
    constexpr auto numbers_sp=listsp-64; // 119060 (16) -> 1163B0 (48)
    acknowledge(numbers_sp-16,generation); // same battle, wrong parent frame
    verify(0x4a8058,2,570);
    acknowledge(numbers_sp,generation+1);
    verify(0x4a8058,2,570);
    // Match the white and purple 1163B0 stack depth, but change live party
    // positions before purple runs. Only the immutable accepted placement matters.
    acknowledge(numbers_sp,generation);
    st16(p+64+56,0xffff);
    verify(0x4a8058,2,wide?486:570);
    verify(0x4a8058,2,570); // consuming the list cannot reuse a prior receipt
    verify(0x4a7f98,1,570); verify(0x4a7ff8,1,570); // independent headings stay in place
    st64(listsp+32,0x1cf414); // sibling draw lineage must not move the list
    verify(0x4a8058,2,570);
    st64(listsp+32,0x1cf4b4);
    st8(battle+0x1260e0+28199,0);
    verify(0x4a8058,2,570);
    packets::enabled=false;
    st32(numeric+16,value);
    st32(hud::burst_sign+48+16,white);
}

struct Primitive { char kind; unsigned desc,sprite,route; std::uint64_t a,b,u0,u1; };
unsigned stack_for(Cpu &c,const Primitive &p) {
    std::fill(g_ram+listsp-4352,g_ram+listsp+2376,0);
    st64(listsp+2216,0x1163f4); st64(listsp+2256,0x11907c);
    st64(listsp+2272,0x2b8d70); st64(listsp+2296,0x2b9264); st64(listsp+2368,0x1cf4a0);
    unsigned sp=listsp;
    if (p.kind=='C') {
        sp-=224;
        st64(sp+216,0x11715c); st64(sp+184,p.desc); st32(sp+36,listsp+272);
        st32(listsp+272,0x49d7c8);
    }
    if (p.kind=='S' || p.kind=='C') {
        sp-=96;
        st64(sp+48,0x114a70); st64(sp+80,p.kind=='S'?0x118b90:p.route); st64(sp+40,p.desc);
        if(p.kind=='S') st16(p.desc+8,(p.sprite-ld32(p.desc))/20);
    }
    if (p.kind=='N') {
        sp-=4352;
        st64(sp+4216,0x119a88); st64(sp+4224,0x11a8f4); st64(sp+4280,p.desc);
        st64(sp+4296,0x11ba08); st64(sp+4336,0x118248);
    }
    if (p.kind=='B') {
        sp-=256;
        st64(sp+32,p.route); st64(sp+168,p.desc); st64(sp+200,0x124458); st64(sp+240,0x118f84);
    }
    c.r[29].w[0]=sp;
    return sp;
}
std::array<std::uint64_t,2> render(Cpu &c,const Primitive &p) {
    auto &w=at1_widescreen::session();
    switch(p.kind) {
    case 'S': case 'C': return {w.party_panel_xyz(c,p.sprite,p.a),w.party_panel_xyz(c,p.sprite,p.b)};
    case 'N': return {w.party_number_xyz(c,p.a),w.party_number_xyz(c,p.b)};
    case 'B': return {w.party_bar_xyz(c,p.a),w.party_bar_xyz(c,p.b)};
    default: throw std::runtime_error("unknown primitive type");
    }
}
std::uint64_t expected(std::uint64_t v) {
    const auto x=static_cast<int>(v&65535), right=37888;
    return (v&~65535ull)|std::uint64_t(right-(3*(right-x)+3)/4);
}
void retail_stretched_frame(const Primitive *card,unsigned pass) {
    constexpr unsigned context=packet-128, texture=0xae0000-5408+785*320;
    Cpu c{};
    stack_for(c,card[0]);
    st32(context,packet); st32(context+48,0);
    st16(texture+16,1); // resident texture; resource selection is a stub
    st32(0x56e288,0x3f800000); st32(0x56e28c,0x3f800000);
    st32(0xa7a798,0); // depth of the retained frame quads
    c.budget=100000;
    c.r[29].w[0]=listsp;
    c.r[21].w[0]=card[0].desc;
    c.r[22].w[0]=card[5].a&65535;
    c.r[30].w[0]=(card[5].a>>16)&65535;
    c.r[23].w[0]=context;
    if(pass==3) st64(listsp+2272,0x2ba510);
    if(pass==4) st64(listsp+2368,0x1cf4b4);
    if(pass==5) st64(listsp+2296,0x2b8f20);
    if(pass==6) {
        std::memcpy(g_ram+0x1c00000,g_ram+card[0].desc,48);
        c.r[21].w[0]=0x1c00000;
    }
    const auto sibling=card[0].desc>=0x4a2f28?0x4a3198:0x4a2ec8;
    const auto saved=ld32(sibling);
    if(pass==7) st32(sibling,0);
    battle_frame(c,0);
    st32(sibling,saved);
    check(c.pc==0x11715c && c.r[29].w[0]==listsp,"retail type11 continuation");
    check(ld8(listsp+272+35)==1,"retail type11 actually selects stretch");
    check(ld32(context)==packet+5*80 && ld32(context+48)==25,"retail type11 stretched packet count");
    for(unsigned i=0;i<5;++i) {
        const auto at=packet+i*80;
        check(ld64(at+16)==342,"retail frame sprite primitive");
        check(ld64(at+40)==card[i].u0 && ld64(at+56)==card[i].u1,"retail stretched frame UV mismatch");
        // Layout callbacks are witnesses; the authenticated AOT writer keeps
        // the actual XYZ unchanged until the ordered scene consumer.
        check(ld64(at+48)==card[i].a && ld64(at+64)==card[i].b,"retail stretched frame XYZ changed");
    }
}
int main(int argc,char **argv) try {
    check(argc==2 || argc==4,"ELF, optionally with retained list bytes and GS replay rows");
    std::ifstream f(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
    check(elf.size()==9974324,"retail size");
    std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
    verify_charge_source(false);
    if (argc==2) {
        auto &w=at1_widescreen::session();
        std::string error;
        check(w.bind_cold_boot(elf,error),error.c_str());
        check(w.begin_frame(2),"wide source frame");
        verify_charge_source(true);
        return 0;
    }
    std::ifstream g(argv[2],std::ios::binary);
    const std::vector<std::uint8_t> lists((std::istreambuf_iterator<char>(g)),{});
    check(lists.size()==last-first,"live list bytes");
    std::copy(lists.begin(),lists.end(),g_ram+first);
    std::ifstream rows(argv[3]);
    std::vector<Primitive> cases;
    for (Primitive p{}; rows >> p.kind >> std::hex >> p.desc >> p.sprite >> p.route >> p.a >> p.b >> p.u0 >> p.u1;) cases.push_back(p);
    check(cases.size()==80,"missing actual HUD primitives");
    auto &w=at1_widescreen::session();
    for(unsigned pass=0;pass<9;++pass) {
        if(pass==1) { std::string error; check(w.bind_cold_boot(elf,error),error.c_str()); }
        if(pass>=2) check(w.begin_frame(pass),"frame begin");
        if(pass==8) w.movie_packet();
        if(pass==2) verify_charge_source(true);
        for(const auto &p:cases) {
            if(p.kind=='R') {
                if(!p.route) retail_stretched_frame(&p,pass);
                continue;
            }
            Cpu c{};
            const auto sp=stack_for(c,p);
            const auto desc=p.desc;
            if(pass==3) st64(listsp+2272,0x2ba510); // actual action-ring caller
            if(pass==4) st64(listsp+2368,0x1cf4b4); // sibling battle draw
            if(pass==5) st64(listsp+2296,0x2b8f20); // status data update, not party draw
            unsigned slot=listsp-224+184;
            if(p.kind=='C') slot=sp+96+184;
            else if(p.kind=='S') slot=sp+40;
            else if(p.kind=='N') slot=sp+4280;
            else if(p.kind=='B') slot=sp+168;
            if(pass==6) { // byte-identical descriptors at a foreign owner address
                std::memcpy(g_ram+0x1c00000,g_ram+desc,48);
                st64(slot,0x1c00000);
            }
            const auto sibling=desc>=0x4a2f28?0x4a3198:0x4a2ec8;
            const auto saved=ld32(sibling);
            if(pass==7) st32(sibling,0); // refuse every part if list shape is broken
            const auto before=c;
            const auto actual=render(c,p);
            check(actual[0]==(pass==2?expected(p.a):p.a)&&actual[1]==(pass==2?expected(p.b):p.b),
                  "captured primitive endpoint mismatch");
            check(!std::memcmp(&before,&c,sizeof(Cpu)),"endpoint transform changed CPU");
            st32(sibling,saved);
        }
        if(pass>=2) {
            const auto result=w.finish_frame(pass);
            check(result.ui_vertices==(pass==2?cases.size()*2:0),"frame ownership/count");
            check(result.movie_draws==(pass==8?1:0),"movie fallback");
        }
    }
    std::cout << "80 retained retail HUD primitives; actual stretch producer emits all 15 previously missed frame quads\n";
    return 0;
} catch(const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
