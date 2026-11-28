// The exact production initializer must expose the same partial guest
// workspace and continuation at an EE budget yield, not just the final links.
#include "at1_scene_lists.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace ps2;
constexpr unsigned bytes=32768, continuation=0x150110, base=0x1e00000;
bool suspend=true;
unsigned pauses{};
std::array<unsigned,2> watches{};
unsigned watch_count{};
void require(bool ok,const char *why) { if(!ok) throw std::runtime_error(why); }
void inspect(unsigned addr,unsigned initialized) {
    const auto *p=g_ram+addr;
    for(unsigned i=0;i<4096;++i) {
        const auto expected=i<initialized ?
            (i==4095 ? 0ull : std::uint64_t(addr+8*(i+1))) : 0x6d6d6d6d6d6d6d6dull;
        require(load<std::uint64_t>(p+8*i)==expected,"bucket bytes");
    }
}
Cpu start(unsigned addr,int budget) {
    std::memset(g_ram+addr,0x6d,bytes);
    Cpu c{}; set32(c.r[29],addr); c.budget=budget;
    return c;
}
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(unsigned addr,unsigned,const char*) { watches.at(watch_count++)=addr; }
void slow_st32(unsigned,std::uint32_t) { throw std::runtime_error("unexpected address"); }
#ifdef AT1_HSE_SHADOW
namespace at1_hse_shadow { void bank_written(std::uint32_t,std::uint32_t) noexcept {} }
#endif
bool preempt(Cpu &cpu) {
    ++pauses;
    inspect(cpu.r[29].w[0],cpu.r[13].w[0]);
    if(!suspend) cpu.budget=40000;
    return suspend;
}
}

int main() try {
    using ps2::at1_scene_lists::detail::init_depth_buckets;
    for(const auto budget:{0,7,8,15,16,17,1024,32751,32752,32760,32765,40000}) {
        auto cpu=start(base,budget);
        pauses=0;
        const unsigned prefix=unsigned(budget)/8+1;
        if(prefix<4095) {
            require(!init_depth_buckets(cpu),"missed yield");
            require(pauses==1 && cpu.r[13].w[0]==prefix &&
                    cpu.pc==(continuation|ps2::kUnwind) && cpu.budget==budget-int(8*prefix),
                    "different first suspension");
            inspect(base,prefix);
            cpu.budget=40000;
            require(init_depth_buckets(cpu),"resume failed");
            require(pauses==1 && cpu.budget==40000-int(8*(4095-prefix)+5),"wrong resumed charge");
        } else {
            require(init_depth_buckets(cpu),"unexpected yield");
            require(pauses==0 && cpu.budget==budget-(4095*8+5),"wrong full charge");
        }
        inspect(base,4096);
    }
    auto cpu=start(base+1,64);
    suspend=false; pauses=0;
    require(init_depth_buckets(cpu),"refilled budget did not resume");
    require(pauses==1 && cpu.budget==40000-8*(4095-9)-5,"slow path changed budget");
    inspect(base+1,4096);
    cpu=start(base,40000);
    ps2::g_watch_on=true;
    ps2::g_watch_base=base+8*3000; ps2::g_watch_end=ps2::g_watch_base+8;
    require(init_depth_buckets(cpu),"watched path did not complete");
    require(watch_count==2 && watches[0]==ps2::g_watch_base && watches[1]==ps2::g_watch_base+4,
            "watched stores coalesced");
    inspect(base,4096);
    ps2::g_watch_on=false;
    // Same-value/byte coverage is still reported to the scene registry.
    cpu=start(ps2::scene_registry_revision::base-8,40000);
    ps2::scene_registry_revision::configure(true);
    const auto prior=ps2::scene_registry_revision::snapshot(0);
    require(init_depth_buckets(cpu),"provenance fixture did not complete");
    for(unsigned i=0;i<ps2::scene_registry_revision::slots;++i)
        require(ps2::scene_registry_revision::snapshot(i).revision==prior.revision+1,
                "bulk initialization changed registry numbering");
    std::puts("Native sort workspace: 4096 exact links; budget, resume, watch and registry PASS");
    return 0;
} catch(const std::exception &error) { std::fprintf(stderr,"%s\n",error.what()); return 1; }
