#include "at1_effect_graph_state.hpp"
#include <cassert>
#include <cstdlib>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*){std::abort();}
#define LOAD(N,T) T slow_ld##N(unsigned){std::abort();}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned,T){std::abort();}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned,Reg128&){std::abort();}
void slow_st128(unsigned,const Reg128&){std::abort();}
}
int main() {
    using namespace ps2;namespace cut=at1_effect_graph_cut;
    constexpr unsigned root=0x100000,owner=0x18000,actor=0x19000,wrapper=root-128;
    st64(0x992a50,cut::wave_tag);st64(0x992a58,cut::wave_regs);
    st64(0xa76df0,0x60bb400000008001ull);st64(0xa76df8,0xa0ba400000008001ull);
    st64(0xa76e00,cut::hse_quad_regs);st64(0xa76e28,cut::wave_tag);
    st64(0xa76e30,0xa0aa400000008001ull);st64(0xa76e38,cut::projected_hse_quad_regs);
    st32(owner+8,actor);st32(owner+20,0);st32(owner+36,0);st64(owner+256,0x500);
    st64(root+8,0x1db8e8);st64(wrapper+32,owner);st64(wrapper+104,0x17f190);
    Cpu original{};original.r[16].d[0]=owner;original.r[4].d[0]=actor;original.r[5].d[0]=1;
    original.r[29].d[0]=root;original.r[31].d[0]=0x17f190;cut::stage_guest(7);
    {
        cut::Scoped admitted(original,true,true,cut::Author::plain);
        assert(cut::pending());original.r[29].d[0]=wrapper;original.r[31].d[0]=0x179d14;
        original.pc=0x17b454|kUnwind;cut::after_dispatch(original,7,false);
    }
    const auto saved=cut::snapshot(original);cut::cancel();
    renderer::authored_scene::invalidate_layout();Cpu restored=original;
    cut::restore(saved,restored);assert(cut::pending());restored.pc&=~kUnwind;
    assert(!cut::surface_owned(restored,0));
    cut::before_dispatch(restored,8,false);assert(!cut::surface_owned(restored,0));
    cut::before_dispatch(restored,7,true);assert(!cut::surface_owned(restored,0));
    cut::before_dispatch(restored,7,false);assert(cut::surface_owned(restored,0));
    assert(!cut::surface_owned(original,0));
    restored.r[29].d[0]=root;restored.r[16].d[0]=owner;
    cut::finish(restored,cut::Author::plain);assert(!cut::pending());
    auto other=original;other.pc=0x100100;other.r[29].d[0]=0x200000;other.r[31].d[0]=0x200100;
    cut::restore(saved,other);cut::before_dispatch(other,8,false);assert(!cut::surface_owned(other,0));
    other=original;other.pc&=~kUnwind;
    cut::before_dispatch(other,7,false);assert(cut::surface_owned(other,0));
    auto altered=saved;altered.next_ra+=8;cut::restore(altered,other);
    cut::before_dispatch(other,7,false);assert(!cut::surface_owned(other,0));
    altered=saved;altered.caller+=8;bool rejected=false;
    try {cut::restore(altered,other);}catch(const std::runtime_error&){rejected=true;}
    assert(rejected && !cut::pending());
    cut::restore({},original);assert(!cut::pending() && !cut::snapshot(original).active);
}
