#include "ps2/generated.hpp"
#include "at1_battle_targets_source.hpp"
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <vector>

using namespace ps2;
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected IO read"); }
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected IO write"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned, Reg128&) { throw std::runtime_error("unexpected IO read"); }
void slow_st128(unsigned, const Reg128&) { throw std::runtime_error("unexpected IO write"); }
void bad_entry(Cpu&, unsigned) { throw std::runtime_error("unexpected AOT entry"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected preemption"); }
void breakpoint(Cpu&, unsigned) { throw std::runtime_error("unexpected breakpoint"); }
void dispatch(Cpu&, unsigned, unsigned) { throw std::runtime_error("unexpected indirect call"); }
}

void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
constexpr unsigned battle = 0x1000000, timeline = battle+0xccee0, stack = 0x1f00000;
constexpr unsigned boss_id = 10, checksum = 0xabcd;
unsigned actor(unsigned slot) { return battle+0xdfee0+35904*slot; }
std::vector<unsigned> effects, finished;
void service_outside_replay(Cpu& c, unsigned pc) {
    unsigned arg = c.r[4].w[0], result = 0;
    switch (pc) {
    case 0x1d2800: result = actor(2); break; // admitted actor before mutation
    case 0x1e2468: result = boss_id; break;  // committed self-target
    case 0x1d632c: result = c.r[5].w[0] == 0x28084; break; // admit this living actor
    case 0x213fd8: result = 1; break;
    case 0x1e95e0: effects.push_back(ld32(c.r[5].w[0]+36)); result=1; break;
    case 0x32b3b4: finished.push_back(c.r[5].w[0]); break;
    case 0x1d5104: // external model and animation reset
        st32(arg+36, ~0u);
        st8(arg+35817, 0);
        break;
    case 0x1d6988:
        st32(arg+32, 1); st32(arg+40,c.r[5].w[0]); st8(arg+35817,1);
        break;
    case 0x187264: result=0x6f2620+64*arg; break; // JP enemy table
    // Deterministic actor admission, empty status, display, sound and pose.
    case 0x1d2634: case 0x1d4e68: case 0x305474: case 0x1e0010: case 0x1d6758:
    case 0x213560: case 0x1d1d80: case 0x21658c: case 0x1e63b8: case 0x2b72c0:
    case 0x1d5288: case 0x1d96b0: case 0x1d4f10: case 0x1e3f04: case 0x3049c8:
    case 0x32b1e4: case 0x212480: case 0x1d2888: case 0x1d82dc: case 0x1e6f20:
    case 0x1e3e80: case 0x1e4d74: case 0x1d1860:
        break;
    default: std::fprintf(stderr,"unexpected service %#x\n",pc); throw std::runtime_error("service");
    }
    set32(c.r[2], result);
    c.pc = c.r[31].w[0];
}
#include "reinforcement.inc"

void run(UnitFn unit, bool stock, unsigned species, unsigned defeated, unsigned count) {
    std::fill_n(g_ram+battle,0x1b3c40,std::uint8_t{});
    effects.clear();
    finished.clear();
    st32(0x863dd0,battle);
    st16(battle+0x1a98a0,count);
    st16(battle+0x1a98a4,count);
    st32(timeline+828,count);
    for (unsigned i=0;i<23;++i) {
        st32(actor(i)+36,~0u);
        if (i>=count) continue;
        unsigned p=actor(i);
        st32(p+32,1); st32(p+36,8+i);
        st32(p+40,i==2 ? species : 103);
        st16(p+496,i); st16(p+598,1); st16(p+600,243);
        st8(p+35792, !(defeated & (1u<<i))); st8(p+35817,1);
        st32(p+44,checksum);
        st32(timeline+36*i+8,8+i);
    }
    unsigned lane=battle+0xcd920+2768*boss_id;
    st32(lane,103); st8(lane+10,41); // authored successful reinforcement
    st8(lane+16+10,18); // next committed effect clears its recipient's stat
    st32(lane+160,2);
    st16(lane+2762,1);
    Cpu c{}; c.budget=10000000;
    set32(c.r[29],stack); set32(c.r[31],0x12345678);
    unit(c, retail::entries_0038[0x15fc/4], 0);
    check(c.pc==0x12345678 && c.r[29].w[0]==stack,"action return");
    const auto resolved=at1_battle_targets::resolve(battle,boss_id);
    check(resolved && ld32(resolved+40)==species,"caster retained");
    const bool moved = count==4 && (defeated & 3u);
    unsigned credited = stock && moved ? 11 : boss_id;
    check(finished==std::vector<unsigned>{credited},"lane completion recipient");
    check(effects==std::vector<unsigned>({credited,credited}),"status recipient");
    check(ld32(at1_battle_targets::resolve(battle,credited)+44)==0,"next effect applies to recipient");
    if (credited!=boss_id) check(ld32(resolved+44)==checksum,"stock lost boss follow-up");
    check(ld32(timeline+36*(credited-8)+4)==1,"completed turn recorded");
    if (credited!=boss_id) check(ld32(timeline+36*2+4)==0,"stock lost boss action");
    unsigned live=0;
    for(unsigned i=0;i<ld16(battle+0x1a98a0);++i) live+=ld8(actor(i)+35792)!=0;
    unsigned expected=count-std::popcount(defeated);
    unsigned capacity=4-expected;
    unsigned attempts=species==120 && !(stock&&moved)?3:1;
    check(live==expected+std::min(attempts,capacity),"number of reinforcements");
}

int main(int argc,char**argv) {
    check(argc==2,"retail ELF required");
    std::ifstream elf(argv[1],std::ios::binary);
    elf.seekg(4096); elf.read(reinterpret_cast<char*>(g_ram+0x100000),0xf00000);
    for(auto fn: {retail::unit_0038,candidate::unit_0038}) {
        bool stock=fn==retail::unit_0038;
        for(unsigned ko: {0u,1u,2u,8u,11u}) run(fn,stock,112,ko,4);
        run(fn,stock,112,0,3); // empty position, no compaction
        run(fn,stock,120,11,4); // original three-spawn variant
    }
}
