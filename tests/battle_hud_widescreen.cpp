#include "at1_widescreen.hpp"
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
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("watch"); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected IO load"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected IO store"); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
}
using namespace ps2;
void tile_stores(Cpu&, unsigned);
void check(bool ok,const char *why) { if (!ok) throw std::runtime_error(why); }
constexpr unsigned listsp=0x1d00000, packet=0x1b00000, first=0x4a2d78, last=0x4a31f8;

struct Primitive { char kind; unsigned desc,sprite,route; std::uint64_t a,b; };
unsigned stack_for(Cpu &c,const Primitive &p) {
    std::fill(g_ram+listsp-4352,g_ram+listsp+2376,0);
    st64(listsp+2216,0x1163f4); st64(listsp+2256,0x11907c);
    st64(listsp+2272,0x2b8d70); st64(listsp+2296,0x2b9264); st64(listsp+2368,0x1cf4a0);
    unsigned sp=listsp;
    if (p.kind=='T' || p.kind=='C') {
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
    case 'T': {
        // Execute both real, instrumented store expressions at the appropriate
        // basic block, with captured endpoints as their inputs. No full EE loop.
        const bool center=p.route==0;
        c.r[center?13:15].w[0]=packet;
        c.r[center?15:17].d[0]=p.a;
        c.r[center?14:16].d[0]=p.b;
        const auto before=c;
        tile_stores(c,p.route);
        check(!std::memcmp(&before,&c,sizeof(Cpu)),"tile changed CPU");
        return {ld64(packet+72),ld64(packet+88)};
    }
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
int main(int argc,char **argv) try {
    check(argc==4,"ELF, retained list bytes, retained GS replay rows required");
    std::ifstream f(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
    check(elf.size()==9974324,"retail size");
    std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
    std::ifstream g(argv[2],std::ios::binary);
    const std::vector<std::uint8_t> lists((std::istreambuf_iterator<char>(g)),{});
    check(lists.size()==last-first,"live list bytes");
    std::copy(lists.begin(),lists.end(),g_ram+first);
    std::ifstream rows(argv[3]);
    std::vector<Primitive> cases;
    for (Primitive p{}; rows >> p.kind >> std::hex >> p.desc >> p.sprite >> p.route >> p.a >> p.b;) cases.push_back(p);
    check(cases.size()==80,"missing actual HUD primitives");
    auto &w=at1_widescreen::session();
    for(unsigned pass=0;pass<9;++pass) {
        if(pass==1) { std::string error; check(w.bind_cold_boot(elf,error),error.c_str()); }
        if(pass>=2) check(w.begin_frame(pass),"frame begin");
        if(pass==8) w.movie_packet();
        for(const auto &p:cases) {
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
            if(p.kind!='T') check(!std::memcmp(&before,&c,sizeof(Cpu)),"non-tile changed CPU");
            st32(sibling,saved);
        }
        if(pass>=2) {
            const auto result=w.finish_frame(pass);
            check(result.ui_vertices==(pass==2?cases.size()*2:0),"frame ownership/count");
            check(result.movie_draws==(pass==8?1:0),"movie fallback");
        }
    }
    std::cout << "80 retained retail HUD primitives: both X endpoints, all Y/Z lanes, seven refusal modes, four authenticated new AOT stores\n";
    return 0;
} catch(const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
