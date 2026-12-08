#include "at1_effect_graph_state.hpp"
#include "ps2/mmi.hpp"
#include <cassert>
#include <cstring>
#include <stdexcept>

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
namespace {
using namespace ps2;
namespace cut=at1_effect_graph_cut;
constexpr unsigned root=0x1000000,owner=0x18000,actor=0x13000,author_sp=root-1456,guest=7;
constexpr std::uint64_t copy_word=0x8889436257891234ull;
enum class Reply {staged,refused,failed};
Reply reply;
bool horizontal;
unsigned pauses,writers;
std::shared_ptr<const at1_authored_effect_ingress::Receipt> draw;
constexpr at1_authored_effect_ingress::Target destination{27,31};
std::shared_ptr<at1_authored_effect_ingress::Receipt> receipt;
bool renderer_completed;
void render_reply() {
    assert(!renderer_completed);
    renderer_completed=true;
    using at1_authored_effect_ingress::Admission;
    receipt->complete(reply==Reply::staged ? Admission::staged :
                      reply==Reply::refused ? Admission::refused : Admission::failed);
}

void unit_001E(Cpu &c,unsigned entry,unsigned) {
    assert(entry==315 && c.r[29].w[0]==author_sp && c.r[31].w[0]==0x17e7ac);
    // The pinned instructions copy an actual actor word before the
    // renderer acknowledges anything. An eager admission deadlocks here.
    assert(ld64(author_sp)==copy_word);
    const auto ra=c.r[31].w[0];
    set32(c.r[29],author_sp-128);
    st64(author_sp-128+104,ra);
    set32(c.r[31],horizontal ? 0x17b0c0 : 0x17b07c);
    assert(!cut::surface_owned(c,horizontal ? 3 : 2));
    const auto writer_ra=c.r[31].w[0];
    set32(c.r[29],author_sp-128-208);st64(c.r[29].w[0]+168,writer_ra);
    set32(c.r[31],horizontal ? 0x17c308 : 0x17bef0);
    auto foreign=c;assert(!cut::surface_alternative(foreign));
    const auto caller=ld64(root+8);
    st64(root+8,caller+8);assert(!cut::surface_alternative(c));st64(root+8,caller);
    draw=cut::surface_alternative(c);
    ++writers;
    set32(c.r[29],author_sp);set32(c.r[31],ra);c.pc=ra;
}
constexpr unsigned kMaxDepth=192;
#include "hse_wave_prologue.inc"

Cpu start() {
    cut::cancel();
    pauses=writers=0;draw.reset();
    renderer_completed=false;
    st64(author_sp,0);
    st32(owner+8,actor);st32(owner+20,horizontal ? 17 : 4);st32(owner+24,0);
    st8(owner+44,1);st64(owner+256,cut::observed_flags);
    st64(actor,copy_word);st64(root+8,0x1db8e8);
    st64(0x992a50,cut::wave_tag);st64(0x992a58,cut::wave_regs);
    st64(0xa76df0,0x60bb400000008001ull);st64(0xa76df8,0xa0ba400000008001ull);
    st64(0xa76e00,cut::hse_quad_regs);
    Cpu c{};set32(c.r[4],owner);set32(c.r[5],horizontal ? 1 : 0);
    set32(c.r[16],owner);set32(c.r[31],0x17f24c);set32(c.r[29],root);
    return c;
}
}
namespace ps2 {
bool preempt(Cpu &) {
    assert(ld64(author_sp)==copy_word && !writers && !renderer_completed && at1_effect_graph_cut::pending());
    ++pauses;return true;
}
}
int main() {
    for(bool axis:{false,true})for(auto status:{Reply::refused,Reply::staged,Reply::failed})for(bool pause:{false,true})for(bool checkpoint:{false,true}) {
        if(checkpoint && !pause)continue;
        horizontal=axis;reply=status;
        auto c=start();c.budget=pause ? 0 : 10000;
        receipt=std::make_shared<at1_authored_effect_ingress::Receipt>(200,13,81,destination);
        const auto accepted=reply==Reply::staged;
        assert(cut::can_begin(c));
        bool failed=false;
        try {
            {
                cut::Scoped scope(c,{guest,200,receipt},true);
                assert(cut::pending() && !cut::can_begin(c));
                prologue(c);
                if(pause)cut::after_dispatch(c,guest,false);
                else {
                    set32(c.r[29],root);set32(c.r[16],owner);
                    cut::finish(c,cut::Author::wave);
                }
            }
            if(pause) {
                assert(pauses==1 && c.pc==(0x17e64c|kUnwind) && !writers && !renderer_completed);
                c.pc&=~kUnwind;c.budget=10000;
                if(checkpoint) {
                    // The ordered checkpoint fence has consumed the graph,
                    // but the guest has not yet reached a dependent writer.
                    render_reply();
                    const auto saved=cut::snapshot(c);
                    assert(!saved.active);
                    cut::restore(saved,c);
                }
                cut::before_dispatch(c,guest+1,false);
                assert(!cut::surface_owned(c,horizontal ? 3 : 2));
                cut::before_dispatch(c,guest,false);
                prologue(c); // original preempt return is the same authenticated caller
                set32(c.r[29],root);set32(c.r[16],owner);cut::finish(c,cut::Author::wave);
            }
            assert(writers==1);
            if(!checkpoint)assert(!renderer_completed);
            // Even a failed renderer cannot hold the guest continuation.
            assert(!cut::pending());
            if(!renderer_completed)render_reply();
            assert(bool(draw)==!checkpoint);
            if(draw) {
                assert(!draw->replaces({destination.color,destination.depth+1}));
                assert(!draw->replaces({destination.color+1,destination.depth}));
                assert(draw->replaces(destination)==accepted);
            }
        } catch(const std::runtime_error &error) {
            assert(std::string_view(error.what())=="native HSE admission failed on the renderer");
            failed=true;
        }
        assert(failed==(reply==Reply::failed && !checkpoint));
        assert(writers==1);
        cut::cancel();
    }
}
