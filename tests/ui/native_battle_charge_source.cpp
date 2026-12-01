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
void battle_charge_list(Cpu&, unsigned);
void check(bool ok,const char *why) { if (!ok) throw std::runtime_error(why); }
constexpr unsigned listsp=0x1d00000;

std::vector<std::array<unsigned,3>> charge_rows;
void record_charge_row(Cpu &c) { charge_rows.push_back({c.r[5].w[0],c.r[6].w[0],c.r[7].w[0]}); }

void verify_charge_source(bool wide) {
    namespace hud = ps2::at1_battle_hud;
    namespace source = ::at1::hud_source;
    constexpr unsigned battle=0x1700000, b= battle+hud::burst_offset, p=battle+hud::party_offset;
    st32(0x863dd0,battle);
    st8(battle+0x1260e0+28199,1);
    st32(b,0);
    st16(b+40+100,540);
    st16(b+40+102,180); // stock white 1859% starts at (485,156)
    st32(p+4,1728*16); st32(p+8,1824*16); st64(p+448,0x10000);
    for (unsigned i=0; i<4; ++i) st16(p+64+96*i+56,i==0 ? 0 : 0xffff);
    source::frame_provider=+[]()->std::uint64_t{return 42;};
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
    source::enabled=false;
    verify(0x4a8058,2,wide?440:570); // purple right x=613; the stock white begins at x=485
    st16(b+40+102,200); // no vertical intersection with the original white row
    verify(0x4a8058,2,570);
    source::enabled=true;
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
    const auto generation=source::epoch.load();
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
    source::enabled=false;
    st32(numeric+16,value);
    st32(hud::burst_sign+48+16,white);
}

int main(int argc,char **argv) try {
    check(argc==2,"retail ELF required");
    std::ifstream f(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
    check(elf.size()==9974324,"retail size");
    std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
    verify_charge_source(false);
    auto &wide=at1_widescreen::session();
    std::string error;
    check(wide.bind_cold_boot(elf,error),error.c_str());
    check(wide.begin_frame(2),"wide source frame");
    verify_charge_source(true);
    std::cout<<"NATIVE_BATTLE_CHARGE_SOURCE PASS: real source list, placement, continuation and publication lifetime; NO GAME\n";
} catch(const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
