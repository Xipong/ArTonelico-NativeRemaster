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

bool preempt(Cpu &) { throw std::runtime_error("unexpected EE preemption"); }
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
    constexpr unsigned battle=0x1700000;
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
    const unsigned numeric=0x4a8088, initial=ld32(numeric+16);
    check(ld32(0x8aee94)==0x8ae748 && ld32(0x8ae83c)==0x4a8058 && ld32(0x8ae8b4)==numeric,
          "effect 7 binds sign and multiplier as distinct source rows");
    check(ld32(0x307a50)==0x0c046418 && ld32(0x2f41bc)==0x0c0c1e7b && ld32(0x1cf4ac)==0x0c0bd05b,
          "exact battle effect caller identity");
    check(ld32(0x4a8058)==0x4a18dc && ld16(0x4a8058+12)==7 && ld32(numeric)==0x4a1940 &&
          ld16(numeric+12)==22, "purple effect descriptor sources/types");
    const auto verify=[&](unsigned d,unsigned count,unsigned caller,unsigned authored_x,
                          unsigned y,unsigned painted_x) {
        auto run=c;
        set32(run.r[5],d);
        set32(run.r[6],authored_x);
        set32(run.r[7],y);
        set32(run.r[31],caller);
        charge_rows.clear();
        battle_charge_list(run,0);
        check(run.pc==caller && run.r[29].w[0]==listsp && run.r[18].w[0]==0x7777,
              "charge effect continuation and callee-saved registers");
        check(charge_rows.size()==count,"complete charge list");
        for (unsigned i=0;i<count;++i) {
            const std::array expected{d+48*i,(1728u+painted_x)*16,(1824u+y)*16};
            check(charge_rows[i]==expected,"charge rows must share the same group placement");
        }
    };
    st32(numeric+16,190);
    verify(0x4a7f98,1,0x307a28,357,27,wide?323:357); // 254 px heading
    verify(0x4a7ff8,1,0x307a40,336,79,wide?323:336); // 255 px heading
    verify(0x4a8058,2,0x307a58,570,125,wide?452:570); // 3 digits centered around x-2
    st32(numeric+16,9);
    verify(0x4a8058,2,0x307a58,570,125,wide?438:570); // sign sets the right edge
    st32(numeric+16,2500);
    verify(0x4a8058,2,0x307a58,570,125,wide?452:570);
    // The white Burst widget can move or disappear without moving the message.
    st16(battle+hud::burst_offset+40+100,500);
    st16(battle+hud::burst_offset+40+102,160);
    verify(0x4a8058,2,0x307a58,570,125,wide?452:570);
    verify(0x4a8058,2,0x307a40,570,125,570);
    st64(listsp+32,0x1cf414);
    verify(0x4a8058,2,0x307a58,570,125,570);
    st32(numeric+16,initial);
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
