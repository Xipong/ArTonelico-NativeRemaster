#include "at1_effect_graph_cut.hpp"

#include <array>
#include <cassert>
#include <cstdlib>
#include <cstring>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char *) { std::abort(); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { std::abort(); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#undef LOAD
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { std::abort(); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef STORE
void slow_ld128(std::uint32_t,Reg128 &) { std::abort(); }
void slow_st128(std::uint32_t,const Reg128 &) { std::abort(); }
}

int main() {
    using namespace ps2;
    namespace cut=at1_effect_graph_cut;
    constexpr unsigned root=0x100000,owner=0x18000,actor=0x19000,caller=0x1db8e8;
    const Reg128 original{{cut::wave_tag,cut::wave_regs}};
    st64(0x992a50,cut::wave_tag);st64(0x992a58,cut::wave_regs);
    st64(0xa76df0,0x60bb400000008001ULL);st64(0xa76df8,0xa0ba400000008001ULL);
    st64(0xa76e00,cut::hse_quad_regs);
    st64(0xa76e28,cut::wave_tag);st64(0xa76e30,0xa0aa400000008001ULL);
    st64(0xa76e38,cut::projected_hse_quad_regs);

    for (const auto mode:{0u,6u,7u,1u,2u,8u,9u,10u,11u,13u,14u,15u,16u,33u,34u,35u}) {
        const bool direct=mode==0 || mode==6 || mode==7;
        const auto author=direct ? cut::Author::plain : cut::Author::layered;
        const unsigned return_pc=direct ? (mode==0 ? 0x17f190 : 0x17f214) : 0x17f234;
        const auto root_cpu=[&] {
            Cpu c{};
            c.r[4].d[0]=direct ? actor : owner;c.r[16].d[0]=owner;
            c.r[5].d[0]=direct ? 1 : 0;c.r[29].d[0]=root;c.r[31].d[0]=return_pc;
            st32(owner+8,actor);st32(owner+20,mode);st32(owner+24,2);st32(owner+36,0);
            st64(owner+256,0x500);st64(root+8,caller);
            return c;
        };
        // Check the actual callee-stack shapes, with both compound wrapper
        // continuations. The direct call has no compound-author stack frame.
        for (unsigned outer=0;outer<(direct ? 1u : 3u);++outer) {
            const bool middle=outer==0;
            const unsigned owner_sp=direct ? root : root-1376;
            const unsigned wrapper=owner_sp-128,leaf=wrapper-112-112;
            const auto make_leaf=[&](Cpu &c) {
                c.r[29].d[0]=leaf;c.r[31].d[0]=0x158038;c.pc=0x15806c;
                st64(leaf+104,0x17b62c);
                st64(leaf+112+96,middle ? 0x179d14 : 0x17af74);
                st64(wrapper+104,direct ? return_pc : middle ? 0x17e41c : outer==1 ? 0x17e2d4 : 0x17e5dc);
                if (direct) st64(wrapper+32,owner);
                else { st64(owner_sp+1360,return_pc);st64(owner_sp+1344,owner); }
            };
            auto c=root_cpu();cut::cancel();
            assert(cut::can_begin(c,author));
            cut::stage_guest(7);
            {
                cut::Scoped active(c,true,true,author);
                assert(cut::pending());make_leaf(c);
                const auto changed=cut::projected_wave_tag(c,original,0x20000);
                assert(changed.d[0]==original.d[0]);
                assert(changed.d[1]==cut::detail::no_kick(original.d[1],6));
                assert(changed.d[1]!=original.d[1]);
                c.pc|=kUnwind;cut::after_dispatch(c,7,false);c.pc&=~kUnwind;
            }
            const auto unchanged=[&](const Cpu &cpu) {
                const auto value=cut::projected_wave_tag(cpu,original,0x20000);
                assert(std::memcmp(&value,&original,sizeof value)==0);
            };
            unchanged(c); // an expired C++ scope grants no authority
            cut::before_dispatch(c,8,false);unchanged(c);
            cut::before_dispatch(c,7,true);unchanged(c);
            cut::before_dispatch(c,7,false);
            assert(cut::projected_wave_tag(c,original,0x20000).d[1]!=original.d[1]);
            auto foreign=c;unchanged(foreign);
            // A source-looking leaf must not escape the exact admitted owner.
            st64(root+8,caller+8);unchanged(c);st64(root+8,caller);
            st64(wrapper+104,0x17e8b4);unchanged(c);make_leaf(c);
            const auto offset=direct ? wrapper+32 : owner_sp+1344;
            st64(offset,owner+8);unchanged(c);st64(offset,owner);
            st64(leaf+112+96,0x179d54);unchanged(c);make_leaf(c);
            st64(leaf+104,0x17be5c);unchanged(c);make_leaf(c);
            const auto layout=gs::authored_scene::layout.load();
            gs::authored_scene::invalidate_layout();unchanged(c);
            gs::authored_scene::layout.store(layout);

            // The same resumed ownership retires clear/HSE kicks, preserving
            // register headers and side effects for the following producer.
            c.r[29].d[0]=wrapper-96;c.r[31].d[0]=0x17b324;
            st64(wrapper-96+88,middle ? 0x179b38 : 0x17ad00);
            assert(cut::clear_address(c,5)==13);assert(cut::clear_address(c,4)==4);
            c.r[29].d[0]=wrapper-144;
            st64(wrapper-144+120,middle ? 0x179bc4 : 0x17ad90);
            assert(cut::hse_regs(c,cut::hse_sprite_regs)==cut::detail::no_kick(cut::hse_sprite_regs,6));
            assert(cut::hse_regs(c,cut::hse_quad_regs)==cut::detail::no_kick(cut::hse_quad_regs,10));

            // Opaque HSE bypasses the scratch surface and has a different
            // source frame. Only the same acknowledged owner may retire it.
            const auto projected=wrapper-352-80;
            c.r[29].d[0]=projected;
            st64(projected+296,0x127a58);
            st64(projected+352+72,middle ? 0x179a80 : 0x17aff8);
            for (auto regs:{cut::projected_hse_sprite_regs,cut::projected_hse_quad_regs}) {
                assert(cut::projected_hse_regs(c,regs)!=regs);
                st64(projected+296,0x1b5294);assert(cut::projected_hse_regs(c,regs)==regs);
                st64(projected+296,0x127a58);
                st64(projected+352+72,0x179bc4);assert(cut::projected_hse_regs(c,regs)==regs);
                st64(projected+352+72,middle ? 0x179a80 : 0x17aff8);
                st64(root+8,caller+8);assert(cut::projected_hse_regs(c,regs)==regs);st64(root+8,caller);
            }
            assert(cut::projected_hse_regs(c,cut::hse_sprite_regs)==cut::hse_sprite_regs);

            c.r[29].d[0]=root;c.r[16].d[0]=owner;
            cut::finish(c,author);assert(!cut::pending());
            make_leaf(c);unchanged(c);
        }
        auto c=root_cpu();cut::cancel();
        { cut::Scoped refused(c,false,true,author);assert(!cut::pending()); }
        st64(0xa76e38,0);assert(!cut::can_begin(c,author));st64(0xa76e38,cut::projected_hse_quad_regs);
        if (direct) {
            c.r[4].d[0]=owner;assert(!cut::can_begin(c,author));
            c=root_cpu();c.r[31].d[0]+=8;assert(!cut::can_begin(c,author));
        } else if (mode==10) {
            st32(owner+24,1);assert(!cut::can_begin(c,author));
        }
    }
}
