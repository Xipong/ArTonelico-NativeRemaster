#include "at1_effect_graph_state.hpp"
#include "at1_scene_epoch.hpp"

#include <cassert>
#include <stdexcept>

#define AT1_FIXTURE_ABORT_MMIO
#include "../../fixtures/ee_ram_only.hpp"

// Build the published wire fields independently of the checkpoint writer.
// A completed graph has no serializable permission to suppress guest writers.
static auto effect_block(bool active=false,std::uint32_t root=0,std::uint32_t owner=0,
                         std::uint64_t caller=0,std::int32_t guest=-1,std::uint32_t pc=0,
                         std::uint32_t sp=0,std::uint64_t ra=0,std::uint32_t route=0,
                         std::uint32_t return_pc=0) {
    ps2::state::Writer writer;
    writer.tag("effect-continuation");
    writer.fields(active,root,owner,caller,guest,pc,sp,ra,route,return_pc);
    return std::move(writer.out);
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

    const auto empty=effect_block();
    assert(empty.size()==53);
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
            const auto surface_leaf=[&](Cpu &c) {
                make_leaf(c);
                st64(wrapper-112+96,c.r[31].w[0]);
                set32(c.r[29],wrapper-112);
                set32(c.r[31],0x17b6c0);
            };
            const auto hse_leaf=[&](Cpu &c) {
                make_leaf(c);
                set32(c.r[29],wrapper-144);
                st64(wrapper-144+120,middle ? 0x179bc4 : 0x17ad90);
            };
            auto c=root_cpu();cut::cancel();
            assert(cut::can_begin(c,author));
            auto receipt=std::make_shared<at1_authored_effect_ingress::Receipt>(1,1,1,at1_authored_effect_ingress::Target{10,11});
            static unsigned completions;
            const auto prior=completions;
            receipt->close_source=[](const auto &,bool complete) { if (complete) ++completions; };
            {
                cut::Scoped active(c,{7,0,receipt},author);
                assert(cut::pending());
                make_leaf(c);
                assert(!cut::surface_alternative(c)); // prologue, no completed corners
                surface_leaf(c);
                assert(cut::surface_alternative(c)==receipt);
                auto foreign=c;
                assert(!cut::surface_alternative(foreign));
                st64(wrapper-112+96,0);
                assert(!cut::surface_alternative(c));
                make_leaf(c);
                c.pc|=kUnwind;
                cut::after_dispatch(c,7,false);
                c.pc&=~kUnwind;
            }
            receipt->complete(at1_authored_effect_ingress::Admission::staged);
            assert(receipt->replaces({10,11}));
            const auto suspended=c;
            surface_leaf(c);
            assert(!cut::surface_alternative(c)); // no active scope or resumed dispatch
            c=suspended;
            state::Writer saved;
            cut::checkpoint(saved);
            assert(saved.out==empty && cut::pending());

            // Restore valid leaf registers *after* each rejected dispatch, so
            // it is the failed resume proof that denies the writer its token.
            const auto denied=[&](int guest=7,bool handler=false) {
                cut::before_dispatch(c,guest,handler);
                surface_leaf(c);
                assert(!cut::surface_alternative(c));
                c=suspended;
            };
            denied(8);
            denied(7,true);
            c.pc+=4;
            denied();
            c.r[29].d[0]-=16;
            denied();
            c.r[31].d[0]+=8;
            denied();
            cut::before_dispatch(c,7,false);
            surface_leaf(c);
            assert(cut::surface_alternative(c)==receipt);
            const auto corrupt=[&](unsigned address,std::uint64_t value) {
                const auto original=ld64(address);
                st64(address,value);
                assert(!cut::surface_alternative(c));
                st64(address,original);
            };
            corrupt(root+8,caller+8);
            corrupt(wrapper+104,0x17e8b4);
            corrupt(direct ? wrapper+32 : owner_sp+1344,owner+8);
            corrupt(wrapper-112+96,0x179d54);
            corrupt(wrapper-112+96,0x17be5c);
            renderer::authored_scene::invalidate_layout();
            assert(cut::surface_alternative(c)==receipt);
            auto nested=root_cpu();
            assert(!cut::can_begin(nested,author));

            make_leaf(c);
            set32(c.r[31],middle ? 0x179b38 : 0x17ad00);
            assert(cut::surface_turn_serial(c,false)==receipt->serial);
            assert(!cut::surface_turn_serial(c,true));
            set32(c.r[31],middle ? 0x179bcc : 0x17ad98);
            assert(cut::surface_turn_serial(c,true)==receipt->serial);
            hse_leaf(c);
            assert(cut::hse_alternative(c,false)==receipt);
            auto foreign_hse=c;
            assert(!cut::hse_alternative(foreign_hse,false));
            const auto projected=wrapper-352-80;
            set32(c.r[29],projected);
            st64(projected+296,0x127a58);
            st64(projected+352+72,middle ? 0x179a80 : 0x17aff8);
            assert(cut::hse_alternative(c,true)==receipt);
            st64(projected+296,0x1b5294);
            assert(!cut::hse_alternative(c,true));
            st64(projected+296,0x127a58);
            st64(projected+352+72,0x179bc4);
            assert(!cut::hse_alternative(c,true));
            st64(projected+352+72,middle ? 0x179a80 : 0x17aff8);
            st64(root+8,caller+8);
            assert(!cut::hse_alternative(c,true));
            st64(root+8,caller);
            set32(c.r[29],root);
            set32(c.r[16],owner);
            cut::finish(c,author);
            assert(!cut::pending() && completions==prior+1);

            // A real v61 active record had the exact stack and continuation
            // of an already-rendered group (plain=4, layered=5). It must
            // neither reopen the group nor skip another canonical writer.
            c=suspended;
            auto old=effect_block(true,root,owner,caller,7,c.pc,c.r[29].w[0],c.r[31].d[0],
                                  direct ? 4u : 5u,return_pc);
            for (const bool active:{true,false}) {
                old[8]=active; // also reject stale fields behind an inactive flag
                state::Reader input(old.data(),old.size());
                bool refused=false;
                try { cut::checkpoint(input); }
                catch (const std::runtime_error &) { refused=true; }
                input.require_end();
                assert(refused && !cut::pending());
                denied();
            }
            c=root_cpu();
            cut::finish(c,author);
            assert(completions==prior+1);

            // Restoring an empty block cancels any current host permission.
            auto outstanding=std::make_shared<at1_authored_effect_ingress::Receipt>(1,1,2);
            { cut::Scoped active(c,{7,0,outstanding},author); }
            assert(cut::pending());
            state::Reader restored(saved.out.data(),saved.out.size());
            cut::checkpoint(restored);
            restored.require_end();
            state::Writer second;
            cut::checkpoint(second);
            assert(second.out==empty && !cut::pending());

            c=root_cpu();
            auto rejected=std::make_shared<at1_authored_effect_ingress::Receipt>(2,2,2);
            {
                cut::Scoped submitted(c,{7,0,rejected},author);
                hse_leaf(c);
                rejected->complete(at1_authored_effect_ingress::Admission::refused);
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
