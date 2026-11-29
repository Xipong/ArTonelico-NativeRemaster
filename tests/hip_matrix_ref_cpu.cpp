#include "at1_hip_matrix_ref.hpp"
#include "at1_scene_fade.hpp"
#include "dmac.hpp"
#include "gs/gif.hpp"
#include "vif.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <random>
#include <utility>
#include <vector>

namespace ps2 {
[[noreturn]] void unexpected(const char *function) {
    std::fprintf(stderr,"unexpected fixture boundary: %s\n",function);
    std::abort();
}
alignas(64) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
alignas(64) std::uint8_t g_vu0_code[4096]{}, g_vu1_code[16384]{};
alignas(64) std::uint8_t g_vu0_mem[4096]{}, g_vu1_mem[16384]{};
bool g_watch_on;
std::uint32_t g_watch_base,g_watch_end;
std::vector<std::pair<unsigned,unsigned>> writes;
void watch_hit(unsigned address,unsigned value,const char *) { writes.emplace_back(address,value); }
void watch_span(unsigned,unsigned,const char *) { unexpected(__func__); }
std::uint32_t slow_ld32(unsigned address) {
    std::fprintf(stderr,"slow_ld32 at %08x\n",address);
    unexpected(__func__);
}
std::uint64_t slow_ld64(unsigned) { unexpected(__func__); }
void slow_st32(unsigned,unsigned) { unexpected(__func__); }
void drain_vu_thread() { unexpected(__func__); }
unsigned dma_done,vif_irqs;
namespace hw {
void dmac_raise(unsigned ch) { assert(ch==1); ++dma_done; }
void intc_raise(unsigned irq) { assert(irq==5); ++vif_irqs; }
unsigned read32(unsigned) { unexpected(__func__); }
}
namespace ipu { void dma_started(int) { std::abort(); } }
namespace kernel { bool in_handler() { return false; } int current_thread() { return 0; } }
namespace vu {
void code_changed(int) { unexpected(__func__); }
void code_changed(int,unsigned) { unexpected(__func__); }
void set_tops(unsigned,unsigned) { unexpected(__func__); }
unsigned tpc(int) { unexpected(__func__); }
void run(int,unsigned) { unexpected(__func__); }
}
namespace gs { void read_image(std::uint8_t *,unsigned) { std::abort(); } }
namespace gif {
void vif1_idle() { vif::flush(1); }
bool authored_path3_boundary() { return false; }
bool native_ui_transfer_ready() { return false; }
bool sparse_hse_ready() { unexpected(__func__); }
bool transfer_deferred(std::span<const std::uint8_t>, const at1::deferred_enter::DrawEvent &,
                       std::span<const std::uint8_t>) { unexpected(__func__); }
void transfer_sparse_hse(const at1::native_packets::Message &) { unexpected(__func__); }
void transfer_fade(const std::uint8_t *,std::uint32_t,gs::scene_fade::Receipt) { unexpected(__func__); }
void set_path3_masked(bool) { std::abort(); }
void scan_signals(int,const std::uint8_t *,unsigned) { std::abort(); }
void transfer(int,const std::uint8_t *,unsigned) { std::abort(); }
void transfer_native(const at1::native_packets::Message &) { std::abort(); }
void transfer_scene(const at1_scene_provenance::Message &) { std::abort(); }
void transfer_hse(const std::uint8_t *,unsigned,std::span<const at1_scene_capture::hse_gif::Claim>) { std::abort(); }
void transfer_q38(const std::uint8_t *,unsigned,const q38_source::Receipt &) { std::abort(); }
void transfer_native_capture(const std::uint8_t *,unsigned,const gs::at1_new_game_transition::ReadbackSlice &) { std::abort(); }
}

void original(Cpu &c) {
    goto L_0032EE44;
#include "hip_matrix_ref_original.inc"
}

void transformed(Cpu &c) {
    goto L_0032EE44;
#include "hip_matrix_ref_transformed.inc"
}
}

namespace {
using namespace ps2;
constexpr unsigned sdk=0xa80000, active=0xa83710, double_buffer=0xa83758, config=0x8be348;
constexpr unsigned stack=0x4000, descriptor=0x6000, chain=0x8000, matrix=0x9000;

void poke(unsigned address,unsigned value) { store(fast<std::uint8_t>(address),value); }

void differential() {
    std::mt19937 rng(0x32ee44);
    g_watch_base=0; g_watch_end=UINT32_MAX; g_watch_on=true;
    for(unsigned i=0;i<2048;++i) {
        Cpu input{};
        for(auto &reg:input.r) for(auto &word:reg.w) word=rng();
        input.r[29].sd[0]=stack;
        const auto owner=i%3 ? sdk : 0x100000u;
        set32(input.r[17],owner);
        input.budget=static_cast<int>(i%120)-40;
        for(unsigned off=0;off<80;off+=4) poke(stack+off,rng());
        const auto cursor=i%7==0 ? config-4 : i%5==0 ? kScratchpadBase+256 : chain;
        std::array<std::uint8_t,16> poison{};
        for(auto &v:poison) v=static_cast<std::uint8_t>(rng());
        const auto format=static_cast<unsigned>(rng()), irq=i%7==0 ? 0u : static_cast<unsigned>(rng());
        const auto room=static_cast<unsigned>(rng());
        auto seed=[&] {
            std::memcpy(fast<std::uint8_t>(cursor),poison.data(),poison.size());
            poke(config,format); poke(config+4,irq);
            poke(owner+14096,descriptor); poke(double_buffer,i&1);
            poke(descriptor+8,cursor); poke(descriptor+12,room);
            writes.clear();
        };
        auto a=input,b=input;
        seed(); original(a);
        const auto expected=writes;
        seed(); transformed(b);
        assert(writes==expected && writes.size()==6);
        assert(std::memcmp(a.r,b.r,sizeof a.r)==0 && a.pc==b.pc && a.budget==b.budget);
        assert(b.budget==input.budget-(i&1 ? 50 : 48));
        assert(ld32(descriptor+8)==cursor+16 && ld32(descriptor+12)==room-1);
        if (cursor==config-4) assert((writes[2].second>>31)==0 && (writes[3].second>>31)==1);
    }
    g_watch_on=false;
}

void consume(void (*writer)(Cpu &),bool tops,bool irq) {
    dmac::reset(); vif::reset(); dma_done=vif_irqs=0;
    std::memset(g_vu1_mem,0xa5,sizeof g_vu1_mem);
    std::memset(g_ram+matrix,0,128);
    poke(active,descriptor); poke(double_buffer,tops); poke(config,0x0c); poke(config+4,irq);
    poke(descriptor+8,chain); poke(descriptor+12,2);
    poke(stack+64,0x337e98); poke(stack+68,0);
    Cpu c{};
    set32(c.r[29],stack);
    set32(c.r[17],sdk);
    set32(c.r[16],8);  // REF QWC and UNPACK NUM for these V4-32 coefficients
    set32(c.r[18],matrix); set32(c.r[2],8); set32(c.r[6],0x35); set32(c.r[19],19);
    writer(c);
    assert(c.pc==0x337e98 && c.r[2].d[0]==0);
    // The original finalizer's END follows the writer's one REF tag. Change
    // the source after emission to verify VIF receives live referenced bytes.
    poke(chain+16,0x70000000u);
    for(unsigned at=20;at<32;at+=4) poke(chain+at,0);
    for(unsigned i=0;i<128;++i) g_ram[matrix+i]=static_cast<std::uint8_t>(i*13+17);
    const std::array<std::uint32_t,2> set_base{0x03000040,0x02000080};
    vif::transfer_words(1,set_base.data(),set_base.size());
    dmac::write(0x10009030,chain);
    dmac::write(0x10009020,0);
    dmac::write(0x10009000,0x145); // channel 1 source chain, TTE
    const auto pos=(19+(tops ? 64 : 0))*16;
    if(irq) {
        assert(vif_irqs==1 && g_vu1_mem[pos]==0xa5);
        vif::write(1,0x10,8); // cancel STCYCL interrupt stall; consume UNPACK
        assert(vif_irqs==2);
        vif::write(1,0x10,8); // cancel UNPACK interrupt stall
    }
    assert(dma_done==1 && vif::read(1,0x40)==0x101);
    assert(std::memcmp(g_vu1_mem+pos,g_ram+matrix,128)==0);
    assert(g_vu1_mem[pos-1]==0xa5 && g_vu1_mem[pos+128]==0xa5);
}
}

int main() {
    differential();
    for(auto writer:{ps2::original,ps2::transformed})
        for(bool tops:{false,true}) for(bool irq:{false,true}) consume(writer,tops,irq);
    std::puts("HiP VIF REF: 2048 writer comparisons, 8 live DMA/VIF1 transfers");
}
