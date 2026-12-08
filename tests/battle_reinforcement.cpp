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
constexpr unsigned checksum = 0xabcd;
unsigned boss_id, retired_id;
unsigned actor(unsigned slot) { return battle+0xdfee0+35904*slot; }
std::vector<unsigned> effects, finished;
unsigned declined;
std::vector<unsigned> presenters;
enum class Notice { none, moved, changed, retired, reuse_same_species, reuse_other_species };
Notice notice;
bool reuses_presenter_id() {
    return notice == Notice::reuse_same_species || notice == Notice::reuse_other_species;
}
void service_outside_replay(Cpu& c, unsigned pc) {
    unsigned arg = c.r[4].w[0], result = 0;
    switch (pc) {
    case 0x1f1a08: ++declined; break; // separate non-summon branch
    case 0x1d2800: result = actor(2); break; // admitted actor before mutation
    case 0x1e2468: result = boss_id; break;  // committed self-target
    case 0x1d632c: result = c.r[5].w[0] == 0x28084; break; // admit this living actor
    case 0x213fd8: result = 1; break;
    case 0x1e95e0:
        effects.push_back(ld32(c.r[5].w[0]+36));
        if (notice==Notice::changed && effects.size()>1)
            st16(at1_battle_targets::resolve(battle,boss_id)+598,7);
        if (reuses_presenter_id() && effects.size()>1) {
            const auto replacement=at1_battle_targets::resolve(battle,retired_id);
            check(replacement && ld8(replacement+35792) && ld32(replacement+40)==103,
                  "a living duplicate reused the retired presenter's ID");
            st16(replacement+598,7); // the replacement has its own pending action
        }
        result=1;
        break;
    case 0x2f47c8: presenters.push_back(c.r[6].w[0]); break;
    case 0x304f54: case 0x2f46b4: case 0x2f579c: break;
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

void run(UnitFn unit, bool stock, unsigned species, unsigned defeated, unsigned count, bool miss=false, Notice source_notice=Notice::none) {
    std::fill_n(g_ram+battle,0x1b3c40,std::uint8_t{});
    notice=source_notice;
    const unsigned first_id=reuses_presenter_id() ? 0 : 8;
    const unsigned retired_slot=defeated==8 ? 3 : 0;
    retired_id=first_id+retired_slot;
    boss_id=first_id+2;
    bool earlier_lane=notice!=Notice::none;
    presenters.clear();
    declined=0;
    st32(0x8fb7f8,0x1800000);
    st64(0x1800000+168,miss?2u:1u); // retail draws 88 (failure) or 48 (success)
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
        st32(p+32,1); st32(p+36,first_id+i);
        st32(p+40,i==2 ? species : 103);
        st16(p+496,i); st16(p+598,i==3 ? 3 : (i==0 ? 2 : 1)); st16(p+600,243);
        if (reuses_presenter_id() && i==retired_slot) {
            st16(p+598,2);
            st32(p+40,notice==Notice::reuse_same_species ? 103 : 104);
        }
        st8(p+35792, !(defeated & (1u<<i))); st8(p+35817,1);
        st32(p+44,checksum);
        st32(timeline+36*i+8,first_id+i);
    }
    unsigned lane=battle+0xcd920+2768*boss_id;
    st16(lane+2762,1);
    if (earlier_lane) {
        unsigned prior=battle+0xcd920+2768*first_id;
        st8(prior+10,0xff); st32(prior+160,1);
        st16(prior+168,notice==Notice::retired || reuses_presenter_id() ? retired_id : boss_id);
        st8(prior+2756,1); st16(prior+2762,1);
    }
    Cpu c{}; c.budget=10000000;
    set32(c.r[29],stack); set32(c.r[31],0x12345678);
    unit(c, retail::entries_0038[0x15fc/4], 0);
    check(c.pc==0x12345678 && c.r[29].w[0]==stack,"action return");
    const auto resolved=at1_battle_targets::resolve(battle,boss_id);
    check(resolved && ld32(resolved+40)==species,"caster retained");
    check(declined==unsigned(miss),"authored chance branch");
    if (miss) {
        check(effects.empty() && finished.empty() && ld32(resolved+44)==checksum,"declined summon queued");
        check(ld32(timeline+36*2+4)==1 && ld16(battle+0x1a98a0)==count,"declined turn");
        return;
    }
    const bool moved = count==4 && (defeated & 3u);
    unsigned credited = stock && moved ? first_id+3 : boss_id;
    check(finished==std::vector<unsigned>{credited},"lane completion recipient");
    auto expected_effects = earlier_lane ? std::vector<unsigned>{first_id,credited,credited} :
                                         std::vector<unsigned>{credited,credited};
    check(effects==expected_effects,"status recipient");
    if (earlier_lane) {
        unsigned kind=1;
        if (reuses_presenter_id()) {
            check(at1_battle_targets::resolve(battle,retired_id)==actor(3),"replacement appended after compaction");
            kind=stock ? (retired_slot==3 ? 7 : 1) : 2;
        } else if (notice==Notice::retired) kind=stock ? 1 : 2;
        else if (stock && moved) kind=3;
        else if (notice==Notice::changed) kind=7;
        check(presenters==std::vector<unsigned>{kind},"last completed source action kind");
    }
    check(ld32(at1_battle_targets::resolve(battle,credited)+44)==0,"next effect applies to recipient");
    if (credited!=boss_id) check(ld32(resolved+44)==checksum,"stock lost boss follow-up");
    check(ld32(timeline+36*(credited-first_id)+4)==1,"completed turn recorded");
    if (credited!=boss_id) check(ld32(timeline+36*2+4)==0,"stock lost boss action");
    unsigned live=0;
    for(unsigned i=0;i<ld16(battle+0x1a98a0);++i) live+=ld8(actor(i)+35792)!=0;
    unsigned expected=count-std::popcount(defeated);
    unsigned capacity=4-expected;
    unsigned attempts=species==120 && !(stock&&moved)?3:1;
    check(live==expected+std::min(attempts,capacity),"number of reinforcements");
}

void resume_legacy_turn() {
    // An old checkpoint can resume at the common completion seam with the
    // original -1 sentinel and a raw target pointer. The native timeline
    // still identifies the admitted actor after the roster moved.
    auto& initiative=at1_battle_initiative::encounter;
    initiative.begin(battle);
    initiative.require(timeline).force(boss_id);
    st32(timeline+36*2+4,0);
    st32(timeline+36*3+4,0);
    st32(stack+48,0x12345678);
    Cpu c{};
    c.budget=100000;
    set32(c.r[18],actor(2)); set32(c.r[19],battle); set32(c.r[20],~0u);
    set32(c.r[21],actor(2)); set32(c.r[29],stack);
    candidate::unit_0038(c,candidate::entries_0038[0x1824/4],0);
    check(c.pc==0x12345678 && ld32(timeline+36*2+4)==1 &&
          ld32(timeline+36*3+4)==0,"original checkpoint action identity");
    initiative.end(battle);
}

void resume_legacy_presenter() {
    // Old checkpoints store only a 32-bit source address at the end of the
    // pass. A still-live source must deliver its current action kind.
    presenters.clear();
    unsigned active=at1_battle_targets::resolve(battle,boss_id);
    st16(active+598,6);
    st32(stack+64,0x12345678);
    Cpu c{};
    c.budget=100000;
    set32(c.r[20],battle+0xcd920); set32(c.r[22],22); set32(c.r[23],active); set32(c.r[29],stack);
    candidate::unit_0044(c,candidate::entries_0044[0x3f14/4],0);
    check(c.pc==0x12345678 && presenters==std::vector<unsigned>{6},"legacy presenter");
}

void check_explicit_ids() {
    // The explicit registrar has no row-ID range check. It may update the
    // same model or reject a collision. Only a successful new ownership of
    // a scheduler row advances that row's incarnation.
    using namespace at1_battle_targets;
    Cpu c{};
    c.budget=100000;
    set32(c.r[29],stack); set32(c.r[31],0x12345678);
    auto assign = [&](unsigned slot, unsigned id) {
        set32(c.r[4],actor(slot)); set32(c.r[5],id);
        candidate::unit_0034(c,candidate::entries_0034[0x368c/4],0);
        check(c.pc==0x12345678,"explicit ID return");
    };
    const auto before = effect_incarnation(battle,22);
    assign(0,22);
    check(ld32(actor(0)+36)==22 && effect_incarnation(battle,22)==before+1,
          "explicit new owner");
    assign(0,22); assign(1,22);
    check(ld32(actor(1)+36)!=22 && effect_incarnation(battle,22)==before+1,
          "same owner and denied collision");
    assign(0,128);
    check(ld32(actor(0)+36)==128 && effect_incarnation(battle,128)==0 &&
          current_actor(battle,128,actor(0))==actor(0) &&
          retain_effect_source(actor(0))==actor(0), "explicit non-scheduler actor");
    // Complete an admitted action after its owner left. Try both an empty
    // ID and a newly assigned owner of that ID at the very same address.
    st32(timeline+8,22);
    st32(timeline+4,0);
    auto complete = [&](unsigned id, unsigned incarnation, unsigned credits) {
        st8(battle+2468,0);
        st32(stack+48,0x12345678);
        set32(c.r[18],actor(0)); set32(c.r[19],battle);
        set32(c.r[20],id); c.r[20].w[1]=incarnation;
        set32(c.r[21],0); set32(c.r[29],stack);
        candidate::unit_0038(c,candidate::entries_0038[0x1824/4],0);
        check(c.pc==0x12345678 && ld8(battle+2468)==1 &&
              ld32(timeline+4)==credits,"turn credit follows the admitted model");
    };
    complete(22,before+1,0);
    assign(0,22);
    complete(22,before+1,0);
    complete(22,effect_incarnation(battle,22),1);
    assign(0,128);
    st32(timeline+8,128);
    complete(128,0,2);
}

int main(int argc,char**argv) {
    check(argc==2,"retail ELF required");
    std::ifstream elf(argv[1],std::ios::binary);
    elf.seekg(4096); elf.read(reinterpret_cast<char*>(g_ram+0x100000),0xf00000);
    for(auto fn: {retail::unit_0038,candidate::unit_0038}) {
        bool stock=fn==retail::unit_0038;
        for(unsigned ko: {0u,1u,2u,8u,11u}) run(fn,stock,112,ko,4);
        for(auto variant : {Notice::moved,Notice::changed,Notice::retired})
            run(fn,stock,112,1,4,false,variant);
        for(auto variant : {Notice::reuse_same_species,Notice::reuse_other_species})
            for(unsigned defeated : {1u,8u}) run(fn,stock,112,defeated,4,false,variant);
        run(fn,stock,112,1,4,true);
        run(fn,stock,112,0,3); // empty position, no compaction
        run(fn,stock,120,11,4); // original three-spawn variant
        if (!stock) { resume_legacy_turn(); resume_legacy_presenter(); check_explicit_ids(); }
    }
}
