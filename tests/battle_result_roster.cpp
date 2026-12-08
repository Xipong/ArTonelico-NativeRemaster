#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <vector>

using namespace ps2;
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected IO read"); }
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected IO write"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void bad_entry(Cpu&, unsigned) { throw std::runtime_error("unexpected AOT entry"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected preemption"); }
void breakpoint(Cpu&, unsigned) { throw std::runtime_error("unexpected breakpoint"); }
}

void check(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
void unit_0004(Cpu& c, unsigned e, unsigned) { check(e == 282, "result setup service"); c.pc=c.r[31].w[0]; }
void unit_001D(Cpu& c, unsigned e, unsigned) { check(e == 143, "result setup service"); c.pc=c.r[31].w[0]; }
void unit_0044(Cpu&, unsigned, unsigned) { throw std::runtime_error("unexpected status service"); }
void end_xp_commit(Cpu& c) { c.pc=0x3091f8; }
#include "battle_results.inc"

constexpr unsigned battle=0x1000000, result=0x1500000, level_list=result+58928;
constexpr unsigned formation=0xd04390, actors=0xd03c70, stack=0x1f00000;
using List=std::vector<unsigned>;

void run_case(UnitFn unit, const List& members, const List& regular, const List& fighters,
              const List& expected, unsigned event=557) {
    std::fill_n(g_ram, kRamSize, std::uint8_t{});
    st32(0x863dd0, battle);
    st32(battle+0x1b2b78, event);
    st32(battle+0x1b3c34, 100);
    st16(battle+0x1b2b80, 40);  // Finishing blow gets the retail 110% grant.
    st16(formation+32, members.size());
    for (unsigned i=0; i<members.size(); ++i) {
        st16(formation+2*i, members[i]);
        auto slot=std::find(regular.begin(), regular.end(), members[i]);
        st16(formation+16+2*i, slot==regular.end() ? 0xffff : unsigned(slot-regular.begin()));
    }
    // Include one defeated enemy whose bestiary/drop data is independent of this list.
    st16(battle+0x1a98a0, fighters.size()+1);
    for (unsigned i=0; i<=fighters.size(); ++i) {
        unsigned actor=battle+0xdfee0+i*35904;
        bool enemy=i==fighters.size();
        st32(actor+32, enemy);
        st32(actor+36, 40+i);
        st32(actor+40, enemy ? 35 : fighters[i]);
        st8(actor+35792, !enemy && i!=1);
        st8(actor+35793, 1);
        st16(actor+35880, 77);
    }
    Cpu cpu{};
    cpu.budget=100000;
    cpu.r[4].w[0]=result;
    cpu.r[5].w[0]=level_list;
    cpu.r[29].w[0]=stack;
    cpu.r[31].w[0]=0x12345678;
    unit(cpu,455,0);
    check(cpu.pc==0x12345678 && cpu.r[29].w[0]==stack,"roster return");
    check(ld16(result+1088)==expected.size() && ld16(level_list+16)==expected.size(),"reward count");
    std::array<unsigned,8> xp{};
    for (unsigned i=0; i<expected.size(); ++i) {
        check(ld16(result+1036+2*i)==expected[i] && ld16(level_list+2*i)==expected[i],"actor order");
        unsigned grant=(i==0 && !fighters.empty()) ? 110 : (i==1 && fighters.size()>1 && expected[i]==fighters[1]) ? 50 : 100;
        check(ld32(result+1052+4*i)==grant,"authored XP amount");
        xp.at(expected[i])+=grant;
    }
    check(ld16(result+1090)==1 && ld16(result+1092)==35 && ld16(result+1100)==77,"enemy result changed");
    cpu.r[4].w[0]=result;
    cpu.r[5].w[0]=level_list;
    // Entry 477 commits the roster's XP using the original 185844 setter.
    // Stop before the subsequent separate level-up service.
    unit(cpu,477,0);
    check(cpu.pc==0x3091f8,"reward commit completed");
    for (unsigned id=0; id<xp.size(); ++id)
        check(ld32(actors+228*id+84)==xp[id],"committed XP");
}

int main() {
    const List members{0,7,6,3,5,4};
    for (auto entry : {retail::unit_0038, candidate::unit_0038}) {
        bool stock=entry==retail::unit_0038;
        run_case(entry,members,{0,6,7,5},silver_horn,stock ? List{0,3,7,5,3,4} : List{0,3,7,5,4});
        run_case(entry,members,{0,3,7,6},silver_horn,stock ? List{0,3,7,5,5,4} : List{0,3,7,5,4});
        run_case(entry,members,silver_horn,silver_horn,{0,3,7,5,6,4});
        run_case(entry,{0},{0},{0},{0});
        run_case(entry,{0,1,2,3,4,5,6,7},{0,1,3,4},{0,1,3,4},{0,1,3,4,2,5,6,7});
        for (unsigned special : {85u,102u})
            run_case(entry,{0,4,3},{0,4},{0,4},{0,3},special);
    }
}
