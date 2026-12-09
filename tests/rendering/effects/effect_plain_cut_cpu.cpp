#include "at1_effect_graph_state.hpp"

#include <array>
#include <cassert>
#include <cstdlib>
#include <cstring>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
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
    st64(0x992a50,cut::wave_tag);st64(0x992a58,cut::wave_regs);
    st64(0xa76df0,0x60bb400000008001ULL);st64(0xa76df8,0xa0ba400000008001ULL);
    st64(0xa76e00,cut::hse_quad_regs);
    st64(0xa76e28,cut::wave_tag);st64(0xa76e30,0xa0aa400000008001ULL);
    st64(0xa76e38,cut::projected_hse_quad_regs);

    at1_geometry::world_material.store(+[](Cpu &,unsigned,const scene_source::WorldMaterial &) {return true;});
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
            const unsigned wrapper=owner_sp-128,leaf=wrapper;
            const auto make_leaf=[&](Cpu &c) {
                c.r[29].d[0]=leaf;c.r[31].d[0]=middle ? 0x179d14 : 0x17af74;c.pc=0x17b454;
                st64(wrapper+104,direct ? return_pc : middle ? 0x17e41c : outer==1 ? 0x17e2d4 : 0x17e5dc);
                if (direct) st64(wrapper+32,owner);
                else { st64(owner_sp+1360,return_pc);st64(owner_sp+1344,owner); }
            };
            const auto hse_leaf=[&](Cpu &c) {
                constexpr unsigned part=actor+256;
                make_leaf(c);
                c.r[29].d[0]=wrapper-144;
                st64(wrapper-144+120,middle ? 0x179bc4 : 0x17ad90);
                set32(c.r[18],actor);set32(c.r[19],part);
                st32(part+20,0);st16(actor+52,123);
                st32(wrapper-144+44,0);set32(c.r[12],97);set32(c.r[22],98);
            };
            auto c=root_cpu();cut::cancel();
            assert(cut::can_begin(c,author));
            auto receipt=std::make_shared<at1_authored_effect_ingress::Receipt>(1,1,1,at1_authored_effect_ingress::Target{10,11});
            {
                cut::Scoped active(c,{7,0,receipt},author);
                assert(cut::pending());make_leaf(c);
                // Independent prologue and a foreign stack must never await the marker.
                auto other=c;assert(!cut::surface_owned(other,0));
                // Before graphics runs, the EE still executes the ordinary
                // clear, callbacks, scratch pass and completed geometry.
                assert(!cut::surface_owned(c,0));
                const auto wrapper_ra=c.r[31].w[0];
                set32(c.r[29],wrapper-112);st64(wrapper-112+96,wrapper_ra);
                set32(c.r[31],0x17b6c0);
                assert(cut::surface_alternative(c)==receipt);
                st64(wrapper-112+96,0);assert(!cut::surface_alternative(c));
                make_leaf(c);
                c.pc|=kUnwind;cut::after_dispatch(c,7,false);c.pc&=~kUnwind;
            }
            receipt->complete(at1_authored_effect_ingress::Admission::staged);
            assert(!cut::snapshot(c).active);
            cut::before_dispatch(c,7,false);
            const auto suspended=c;
            hse_leaf(c);
            assert(cut::hse_alternative(c,false)==receipt);
            auto foreign_hse=c;assert(!cut::hse_alternative(foreign_hse,false));
            c=suspended;
            // Published v61 saved precisely this suspended stack after its
            // graph committed. The canonical scratch was never allocated.
            const cut::Snapshot checkpoint{true,root,owner,caller,7,c.pc,c.r[29].w[0],
                c.r[31].d[0],unsigned(direct ? cut::detail::Route::plain : cut::detail::Route::layered),return_pc};
            cut::restore(checkpoint,c);
            const auto unchanged=[&](const Cpu &cpu) {
                assert(!cut::surface_owned(cpu,0));
            };
            unchanged(c); // an expired C++ scope grants no authority
            cut::before_dispatch(c,8,false);unchanged(c);
            cut::before_dispatch(c,7,true);unchanged(c);
            cut::before_dispatch(c,7,false);
            assert(cut::surface_owned(c,0));
            auto foreign=c;unchanged(foreign);
            // A source-looking leaf must not escape the exact admitted owner.
            st64(root+8,caller+8);unchanged(c);st64(root+8,caller);
            st64(wrapper+104,0x17e8b4);unchanged(c);make_leaf(c);
            const auto offset=direct ? wrapper+32 : owner_sp+1344;
            st64(offset,owner+8);unchanged(c);st64(offset,owner);
            c.r[31].d[0]=0x179d54;unchanged(c);make_leaf(c);
            c.r[31].d[0]=0x17be5c;unchanged(c);make_leaf(c);
            renderer::authored_scene::invalidate_layout();
            assert(cut::surface_owned(c,0));  // resize does not replace guest state
            auto nested=root_cpu();
            assert(!cut::can_begin(nested,author));
            state::Writer saved;cut::checkpoint(saved,c);
            assert(saved.out.size()==53 && saved.out[8]==1);
            cut::cancel();
            unchanged(c);  // source replacement really retires host ownership
            state::Reader restored(saved.out.data(),saved.out.size());cut::checkpoint(restored,c);
            unchanged(c);  // restoration is not a dispatch receipt
            cut::before_dispatch(c,7,false);
            assert(cut::surface_owned(c,0));

            // The same resumed ownership retires clear/HSE kicks, preserving
            // register headers and side effects for the following producer.
            c.r[29].d[0]=wrapper;c.r[31].d[0]=middle ? 0x179b38 : 0x17ad00;
            assert(cut::restored_surface_turn(c,false));
            hse_leaf(c);
            assert(cut::hse_prepare(c));
            assert(ld32(wrapper-144+44)==(cut::hse_phase^actor));
            assert(c.r[12].w[0]==123 && c.r[22].w[0]==123);

            // Opaque HSE bypasses the scratch surface and has a different
            // source frame. Only the same acknowledged owner may retire it.
            const auto projected=wrapper-352-80;
            c.r[29].d[0]=projected;
            st64(projected+296,0x127a58);
            st64(projected+352+72,middle ? 0x179a80 : 0x17aff8);
            assert(cut::projected_hse_writer(c));
            st64(projected+296,0x1b5294);assert(!cut::projected_hse_writer(c));
            st64(projected+296,0x127a58);
            st64(projected+352+72,0x179bc4);assert(!cut::projected_hse_writer(c));
            st64(projected+352+72,middle ? 0x179a80 : 0x17aff8);
            st64(root+8,caller+8);assert(!cut::projected_hse_writer(c));st64(root+8,caller);

            c.r[29].d[0]=root;c.r[16].d[0]=owner;
            cut::finish(c,author);assert(!cut::pending());
            make_leaf(c);unchanged(c);

            c=root_cpu();
            auto rejected=std::make_shared<at1_authored_effect_ingress::Receipt>(2,2,2);
            {
                cut::Scoped submitted(c,{7,0,rejected},author);
                hse_leaf(c);
                rejected->complete(at1_authored_effect_ingress::Admission::refused);
                assert(!cut::hse_prepare(c));
                assert(!ld32(wrapper-144+44) && c.r[12].w[0]==97 && c.r[22].w[0]==98);
                assert(cut::hse_alternative(c,false)==rejected);
                assert(!rejected->accepted());
                set32(c.r[29],root);set32(c.r[16],owner);cut::finish(c,author);
                assert(!cut::pending());
            }
        }
        if (mode==0) {
            auto c=root_cpu();
            c.pc=0x1799b0;
            const auto offer=std::make_shared<at1_authored_effect_ingress::Receipt>(1,1,541);
            {
                cut::Scoped submitted(c,{7,48,offer},author);
                cut::finish(c,cut::Author::layered); // wrong author
                assert(cut::pending());
                cut::after_dispatch(c,7,false);
            }
            cut::before_dispatch(c,7,false);
            cut::finish(c,author);
            cut::finish(c,author); // no duplicate completion
            const auto cancelled=std::make_shared<at1_authored_effect_ingress::Receipt>(1,1,542);
            cut::Scoped unfinished(c,{7,48,cancelled},author);
            cut::cancel(); // no completion row for a cancelled source
        }
        auto c=root_cpu();cut::cancel();
        auto unobserved=std::make_shared<at1_authored_effect_ingress::Receipt>(3,3,3);
        {
            cut::Scoped submitted(c,{7,0,unobserved},author);
            cut::finish(c,author);
            assert(!cut::pending());
        }
        unobserved->complete(at1_authored_effect_ingress::Admission::refused);
        { cut::Scoped refused(c,{},author);assert(!cut::pending()); }
        auto retired=std::make_shared<at1_authored_effect_ingress::Receipt>(4,4,4);
        { cut::Scoped submitted(c,{7,0,retired},author);assert(cut::pending()); }
        cut::discard_thread(8);
        assert(cut::pending());
        cut::discard_thread(7);
        assert(!cut::pending() && cut::can_begin(c,author));
        retired->complete(at1_authored_effect_ingress::Admission::staged);
        assert(!cut::pending());
        st64(0xa76e38,0);assert(!cut::can_begin(c,author));st64(0xa76e38,cut::projected_hse_quad_regs);
        if (direct) {
            c.r[4].d[0]=owner;assert(!cut::can_begin(c,author));
            c=root_cpu();c.r[31].d[0]+=8;assert(!cut::can_begin(c,author));
        } else if (mode==10) {
            st32(owner+24,1);assert(!cut::can_begin(c,author));
        }
    }
}
