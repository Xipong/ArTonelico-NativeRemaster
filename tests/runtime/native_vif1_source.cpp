#include "ps2/generated.hpp"
#include "at1_scene_fade.hpp"
#include "dmac.hpp"
#include "gs/gif.hpp"
#include "vif.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <vector>

namespace ps2 {
[[noreturn]] void unexpected() { std::abort(); }
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
alignas(64) std::uint8_t g_vu0_code[4096]{},g_vu0_mem[4096]{};
bool g_watch_on;
std::uint32_t g_watch_base,g_watch_end;
void watch_hit(unsigned,unsigned,const char *) { unexpected(); }
void watch_span(unsigned,unsigned,const char *) { unexpected(); }
std::uint32_t slow_ld32(unsigned) { unexpected(); }
std::uint64_t slow_ld64(unsigned) { unexpected(); }
void slow_st32(unsigned,unsigned) { unexpected(); }
void slow_st64(unsigned,std::uint64_t) { unexpected(); }
void drain_ingress_thread() { unexpected(); }
unsigned dma_done,vif_irqs;
std::vector<std::uint8_t> delivered;
namespace hw {
void dmac_raise(unsigned ch) { assert(ch==1);++dma_done; }
void intc_raise(unsigned irq) { assert(irq==5);++vif_irqs; }
unsigned read32(unsigned) { unexpected(); }
}
namespace ipu { void dma_started(int) { unexpected(); } }
namespace kernel { bool in_handler() { return false; } int current_thread() { return 0; } }
namespace vu {
void code_changed() { unexpected(); }
void code_changed(unsigned) { unexpected(); }
unsigned tpc() { unexpected(); }
void run(unsigned) { unexpected(); }
}
namespace gs { void read_image(std::uint8_t *,unsigned) { unexpected(); } }
namespace gif {
void vif1_idle() {}
bool authored_path3_boundary() { return false; }
bool native_ui_transfer_ready() { return false; }
bool try_tim2_upload(unsigned,const std::uint8_t *,unsigned) { return false; }
void set_path3_masked(bool) { unexpected(); }
void scan_signals(int,const std::uint8_t *,unsigned) { unexpected(); }
void transfer(int path,const std::uint8_t *data,unsigned qwc) {
    assert(path==2);delivered.insert(delivered.end(),data,data+16*qwc);
}
void transfer_native(const at1::native_packets::Message &) { unexpected(); }
bool sparse_hse_ready() { unexpected(); }
bool transfer_deferred(std::span<const std::uint8_t>,std::span<const at1::deferred_enter::Operation>) { unexpected(); }
void transfer_sparse_hse(const at1::native_packets::Message &) { unexpected(); }
void transfer_fade(const std::uint8_t *,unsigned,gs::scene_fade::Receipt) { unexpected(); }
void transfer_scene(const at1_scene_provenance::Message &) { unexpected(); }
void transfer_hse(const std::uint8_t *,unsigned,std::span<const at1_scene_capture::hse_gif::Claim>) { unexpected(); }
void transfer_q38(const std::uint8_t *,unsigned,const q38_source::Receipt &) { unexpected(); }
void transfer_native_capture(const std::uint8_t *,unsigned,const gs::at1_new_game_transition::ReadbackSlice &) { unexpected(); }
}

void unit_008B(Cpu &,unsigned,unsigned) { unexpected(); }
void original_flush(Cpu &c,unsigned depth=0) {
#include "original_flush.inc"
}
void original_direct(Cpu &c,unsigned depth=0) {
#include "original_direct.inc"
}
void native_flush(Cpu &c,unsigned depth=0) {
#include "native_flush.inc"
}
void native_direct(Cpu &c,unsigned depth=0) {
#include "native_direct.inc"
}
}

int main() {
    using namespace ps2;
    constexpr unsigned active=0xa83710,config=0x8be348;
    constexpr unsigned stack=0x4000,descriptor=0x6000,chain=0x8000,source=0x9000;
    const auto poke=[](unsigned address,unsigned value) { store(fast<std::uint8_t>(address),value); };
    std::array<std::uint8_t,96> expected{};
    for(unsigned i=0;i<expected.size();++i)expected[i]=std::uint8_t(i*13+17);
    for(bool native:{false,true})for(bool high_priority:{false,true})for(bool interrupt:{false,true}) {
        dmac::reset();vif::reset();dma_done=vif_irqs=0;delivered.clear();
        std::memset(g_ram+chain,0,64);std::memset(g_ram+source,0,expected.size());
        poke(active,descriptor);poke(config,12);poke(config+4,interrupt);poke(config+12,high_priority);
        poke(descriptor+8,chain);poke(descriptor+12,8);
        Cpu c{};set32(c.r[29],stack);set32(c.r[31],0xdeadbeef);c.budget=1000;
        (native ? native_flush : original_flush)(c,0);
        assert(c.pc==0xdeadbeef && c.r[2].d[0]==0 && c.r[29].w[0]==stack);
        set32(c.r[4],source);set32(c.r[5],expected.size()/16);
        (native ? native_direct : original_direct)(c,0);
        assert(c.pc==0xdeadbeef && c.r[2].d[0]==0 && c.r[29].w[0]==stack);
        const auto end=ld32(descriptor+8);
        poke(end,0x70000000);poke(end+4,0);poke(end+8,0x070000a5);poke(end+12,0);
        // REF consumes the current source, not a copy captured by the writer.
        std::memcpy(g_ram+source,expected.data(),expected.size());
        dmac::write(0x10009030,chain);dmac::write(0x10009020,0);dmac::write(0x10009000,0x145);
        // STAT.VIS can be set while the DMA FIFO still has room. A short
        // pending MARK must wait for the guest to acknowledge the VIF IRQ.
        constexpr unsigned vis=0x400;
        for(unsigned attempts=0;(vif::read(1,0)&vis) && attempts<8;++attempts)vif::write(1,0x10,8);
        assert(!(vif::read(1,0)&vis));assert(dma_done==1);assert(vif::read(1,0x30)==0xa5);
        assert(delivered==std::vector<std::uint8_t>(expected.begin(),expected.end()));
        assert(interrupt ? vif_irqs!=0 : vif_irqs==0);
    }
    std::puts("native VIF1 material source: original/native DIRECT, DIRECTHL, FLUSH and IRQ transfers passed");
}
