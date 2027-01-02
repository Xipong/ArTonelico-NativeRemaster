#include "dmac.hpp"
#include "graphics_sync.hpp"
#include "ee/hw.hpp"
#include "vif.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <array>
#include <cassert>
#include <cstdio>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace ps2 {
[[noreturn]] void unexpected() { throw std::runtime_error("unexpected device work"); }
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
alignas(64) std::uint8_t g_vu0_code[4096]{},g_vu0_mem[4096]{};
Cpu g_cpu{};
Options g_options{};
std::uint32_t slow_ld32(unsigned) { unexpected(); }
std::uint64_t slow_ld64(unsigned) { unexpected(); }
void slow_st32(unsigned,unsigned) { unexpected(); }
void slow_st64(unsigned,std::uint64_t) { unexpected(); }
std::uint64_t now() { return 0; }
std::uint64_t hblank_cycles() { return 100; }
std::uint64_t scheduled_at(int) { return UINT64_MAX; }
void schedule(int,std::uint64_t,std::function<void()>) { unexpected(); }
namespace ipu {
void decode_event() { unexpected(); }
void reset() {}
void dma_started(int channel) { if (channel != 3 && channel != 4) unexpected(); }
unsigned read32(unsigned) { unexpected(); }
void write32(unsigned,unsigned) { unexpected(); }
void write_fifo(const std::uint8_t *) { unexpected(); }
void read_fifo(std::uint8_t *) { unexpected(); }
}
namespace kernel {
bool in_handler() { return false; }
bool interruptible() { return true; }
int current_thread() { return 0; }
void wake_idle() {}
}
namespace vu {
void code_changed() {}
void code_changed_pages(unsigned) { unexpected(); }
unsigned tpc() { unexpected(); }
void run(unsigned) { unexpected(); }
}
namespace renderer {
void vblank() { unexpected(); }
void reset() {}
unsigned surface_resets{};
void reset_source_surfaces() {++surface_resets;}
}
namespace sif {
unsigned get_reg(unsigned) { unexpected(); }
void set_reg(unsigned,unsigned) { unexpected(); }
}
}

namespace {
using namespace ps2;
constexpr unsigned dma1=0x10009000,dma2=0x1000a000;
constexpr unsigned control=0x10003000,status=control+0x20;

template<class Work> void refuses(Work work,std::string_view origin) {
    bool rejected=false;
    try { work(); }
    catch(const std::exception &error) {
        rejected=std::string_view(error.what()).find(origin)!=std::string_view::npos;
    }
    assert(rejected);
}

void graphics_ports() {
    hw::reset();
    hw::write32(control+0x10,1);
    const unsigned mask=0x06008000;
    vif::transfer_words(1,&mask,1);
    assert(hw::read32(status)==3);
    state::Writer checkpoint;
    graphics_sync::state(checkpoint);
    hw::write32(control,1);
    assert(hw::read32(status)==0);
    state::Reader restore(checkpoint.out.data(),checkpoint.out.size());
    graphics_sync::state(restore);
    assert(hw::read32(status)==3);
    for(auto port:{graphics_sync::Port::dma,graphics_sync::Port::vif_direct,graphics_sync::Port::fifo})
        graphics_sync::retired_transfer(port,0);

    // A header alone must fail. There is no payload buffer to fill, no
    // signal-only decoder and no masked transfer that can be held for later.
    for(unsigned command:{0x50000000u,0x50000001u,0x5100ffffu}) {
        vif::reset();
        refuses([&]{vif::transfer_words(1,&command,1);},"VIF DIRECT");
        assert(hw::read32(status)==3 && vif::read(1,0x30)==0);
    }
    Reg128 raw{};raw.d[0]=0x1000000000008001ull;raw.d[1]=0xeeeeeeeeeeeeeeeeull;
    refuses([&]{hw::write128(0x10006000,raw);},"EE graphics FIFO");

    // An invalid VU1 source would throw another error if DMA tried to read
    // the retired payload. Rejection must occur before source dereference.
    dmac::write(dma2+0x10,0x11008000);
    dmac::write(dma2+0x20,1);
    refuses([&]{dmac::write(dma2,0x101);},"DMA2");
    assert(!(hw::read32(0x1000e010)&4u));
    dmac::reset();
    dmac::write(dma2+0x20,0);
    dmac::write(dma2,0x101);
    assert(!(dmac::read(dma2)&0x100u) && (hw::read32(0x1000e010)&4u));
    refuses([&]{hw::read128(0x10005000,raw);},"unowned graphics FIFO read");
}

void ipu_dma_input() {
    constexpr unsigned channel = 0x1000b400, irq = 0x1000e010;
    const auto start = [&](unsigned address, unsigned qwc) {
        hw::reset();
        dmac::write(channel + 0x10, address);
        dmac::write(channel + 0x20, qwc);
        dmac::write(channel, 0x101);
    };
    start(0x4000, 4);
    assert(dmac::ipu_pull(0).empty());
    const auto first = dmac::ipu_pull(3);
    assert(first.data() == g_ram + 0x4000 && first.size() == 48);
    assert(dmac::read(channel + 0x10) == 0x4030 && dmac::read(channel + 0x20) == 1);
    assert(!(hw::read32(irq) & 16));
    const auto last = dmac::ipu_pull(20);
    assert(last.data() == g_ram + 0x4030 && last.size() == 16);
    assert((hw::read32(irq) & 16) && dmac::ipu_pull(1).empty());

    start(kRamSize - 16, 2);
    assert(dmac::ipu_pull(2).data() == g_ram + kRamSize - 16);
    assert(dmac::ipu_pull(1).data() == g_ram);
    start(0x80000000u + kScratchpadSize - 16, 2);
    assert(dmac::ipu_pull(2).data() == g_spr + kScratchpadSize - 16);
    assert(dmac::ipu_pull(1).data() == g_spr);

    // A REF, an empty CNT, then one inline END qword. Do not consume
    // the next tag until another request actually needs its data.
    hw::reset();
    const std::uint64_t ref = (std::uint64_t{0x6000} << 32) | 0x30000002u;
    const std::uint64_t cnt = 0x10000000u, end = 0x70000001u;
    std::memcpy(g_ram + 0x5000, &ref, 8);
    std::memcpy(g_ram + 0x5010, &cnt, 8);
    std::memcpy(g_ram + 0x5020, &end, 8);
    dmac::write(channel + 0x30, 0x5000);
    dmac::write(channel, 0x105);
    const auto payload = dmac::ipu_pull(24);
    assert(payload.data() == g_ram + 0x6000 && payload.size() == 32);
    assert(!(hw::read32(irq) & 16) && dmac::read(channel + 0x30) == 0x5010);
    assert(dmac::ipu_pull(24).data() == g_ram + 0x5030);
    assert((hw::read32(irq) & 16) && dmac::ipu_pull(24).empty());
}

void video_interrupts() {
    hw::reset();renderer::surface_resets=0;
    hw::write64(0x12001010,0);
    const auto initial=hw::read64(0x12001000);
    graphics_sync::vblank();
    const auto raised=hw::read64(0x12001000);
    assert((raised&8u) && ((initial^raised)&0x2000u) && (hw::read32(0x1000f000)&1u));
    hw::write32(0x10003010, 1);
    graphics_sync::set_path3_masked(true);
    assert(hw::read32(0x10003020) == 3);
    hw::write32(0x10003000, 1);
    assert(hw::read32(0x10003020) == 0);
    assert(hw::read64(0x12001000) == raised && hw::read64(0x12001010) == 0);
    assert(renderer::surface_resets == 0);
    state::Writer checkpoint;graphics_sync::state(checkpoint);
    hw::write64(0x12001000,8);assert(!(hw::read64(0x12001000)&8u));
    graphics_sync::vblank();
    state::Reader restore(checkpoint.out.data(),checkpoint.out.size());graphics_sync::state(restore);
    assert(hw::read64(0x12001000)==raised);
    hw::write64(0x12001000,0x200);assert(renderer::surface_resets==1);
    assert(hw::read64(0x12001000) == (0x551b4000ull | (raised & 0x2000u)));
    assert(hw::read64(0x12001010) == 0);
}

void interrupt_timeline() {
    hw::reset();
    constexpr unsigned stat = 0x1000f000;
    constexpr unsigned both = (1u << 4) | (1u << 6);
    hw::write32(hw::kIntcMask, both);
    hw::intc_raise(4);
    hw::intc_raise(6);
    hw::intc_ack(6);
    assert(hw::intc_pending() == (1u << 4) && hw::read32(stat) == both);
    state::Writer checkpoint;
    hw::state(checkpoint);
    hw::write32(stat, both);
    hw::intc_raise(5);
    hw::intc_ack(5);
    assert(hw::read32(stat) == (1u << 5));
    state::Reader restore(checkpoint.out.data(), checkpoint.out.size());
    hw::state(restore);
    restore.require_end();
    assert(hw::intc_pending() == (1u << 4) && hw::read32(stat) == both);
    hw::intc_ack(4);
    assert(hw::intc_pending() == 0 && hw::read32(stat) == both);
    hw::write32(stat, 1u << 6);
    assert(hw::read32(stat) == (1u << 4));
    hw::write32(stat, 1u << 4);
    assert(hw::read32(stat) == 0);
}

void scratchpad_wrap() {
    hw::reset();
    constexpr unsigned from_spr = 0x1000d000, to_spr = 0x1000d400;
    constexpr unsigned src = 0x10000, dst = 0x20000;
    constexpr unsigned bytes = kScratchpadSize + 48;
    const auto send = [](unsigned ch, unsigned ram) {
        dmac::write(ch + 0x10, ram);
        dmac::write(ch + 0x20, bytes / 16);
        dmac::write(ch + 0x80, kScratchpadSize - 16);
        dmac::write(ch, ch == to_spr ? 0x101 : 0x100);
        assert(dmac::read(ch + 0x80) == 32);
        assert(dmac::read(ch + 0x10) == ram + bytes);
        assert(!dmac::read(ch + 0x20));
    };
    for (unsigned i = 0; i < bytes; ++i) g_ram[src + i] = std::uint8_t(i ^ (i >> 10));
    send(to_spr, src);
    send(from_spr, dst);
    for (unsigned i = 0; i < bytes; ++i) {
        const auto last = i < 48 ? i + kScratchpadSize : i;
        assert(g_ram[dst + i] == g_ram[src + last]);
    }
    assert((hw::read32(0x1000e010) & 0x300u) == 0x300u);
}

void ee_control() {
    hw::reset();
    constexpr unsigned source=0x4000;
    const std::array<unsigned,4> commands{0x06008000,0x80000000,0x07004321,0x06000000};
    std::memcpy(g_ram+source,commands.data(),sizeof commands);
    // D_ENABLE holds the start and permits the guest to finish programming
    // its source. The VIF IRQ then holds MARK until explicit acknowledgement.
    dmac::enable_write(0x10000);
    dmac::write(dma1+0x10,0x11008000);
    dmac::write(dma1+0x20,1);
    dmac::write(dma1,0x101);
    assert(hw::read32(status)==0 && !(hw::read32(0x1000e010)&2u));
    state::Writer held;
    dmac::state(held);
    dmac::reset();
    state::Reader pending(held.out.data(),held.out.size());
    dmac::state(pending);
    pending.require_end();
    dmac::write(dma1+0x10,source);
    dmac::enable_write(0);
    assert(hw::read32(status)==2 && vif::read(1,0x30)==0);
    assert(vif::read(1,0)&0x400u);
    assert((hw::read32(0x1000f000)&(1u<<5)) && (hw::read32(0x1000e010)&2u));
    state::Writer checkpoint;
    graphics_sync::state(checkpoint);vif::state(checkpoint);
    vif::write(1,0x10,8);
    assert(vif::read(1,0x30)==0x4321 && hw::read32(status)==0);
    vif::reset();graphics_sync::reset();
    state::Reader restore(checkpoint.out.data(),checkpoint.out.size());
    graphics_sync::state(restore);vif::state(restore);
    assert(hw::read32(status)==2 && vif::read(1,0x30)==0 && (vif::read(1,0)&0x400u));
    vif::write(1,0x10,8);
    assert(vif::read(1,0x30)==0x4321 && hw::read32(status)==0);

    // A chained TTE transfer carries only EE control words. Its END event
    // and MARK are still visible without a renderer or a worker queue.
    hw::reset();
    const std::array<unsigned,8> chain{0x70000001,0,0x06008000,0x07001111,
                                    0x06000000,0x87002222,0,0};
    std::memcpy(g_ram+source,chain.data(),sizeof chain);
    dmac::write(dma1+0x30,source);
    dmac::write(dma1,0x145);
    assert(vif::read(1,0x30)==0x2222 && hw::read32(status)==0);
    assert((hw::read32(0x1000f000)&(1u<<5)) && (hw::read32(0x1000e010)&2u));
    assert(!(dmac::read(dma1)&0x100u));
}

std::vector<std::pair<unsigned,unsigned>> writes;
void observe_write(unsigned address,unsigned bytes) {
    for(unsigned i=0;i<bytes;++i)assert(g_ram[address+i]==0);
    writes.emplace_back(address,bytes);
}
void owned_source_writes() {
    hw::reset();
    constexpr unsigned target=0xd11e20;
    constexpr unsigned page=target>>ram_write_pages::shift;
    scene_registry_revision::watch_world_page(page,true);
    scene_source::world_write_observer=&observe_write;
    const auto proof=ram_revision::stamp(target,32,true);
    for(unsigned i=0;i<16;++i) { g_spr[kScratchpadSize-16+i]=std::uint8_t(17+i);g_spr[i]=std::uint8_t(33+i); }
    std::memset(g_ram+target,0,32);
    dmac::write(0x1000d010,target);dmac::write(0x1000d020,2);
    dmac::write(0x1000d080,kScratchpadSize-16);dmac::write(0x1000d000,0x100);
    for(unsigned i=0;i<32;++i)assert(g_ram[target+i]==17+i);
    assert((writes==std::vector<std::pair<unsigned,unsigned>>{{target,16},{target+16,16}}));
    assert(ram_revision::stamp(target,32,false)>proof);
    assert(hw::read32(0x1000e010)&(1u<<8));
    scene_source::world_write_observer=nullptr;
    scene_registry_revision::watch_world_page(page,false);
    dmac::write(0x1000d410,target);dmac::write(0x1000d420,2);
    dmac::write(0x1000d480,0x100);dmac::write(0x1000d400,0x101);
    assert(!std::memcmp(g_spr+0x100,g_ram+target,32));
    assert(hw::read32(0x1000e010)&(1u<<9));
}

struct DmaPixels final : DeviceRamBytes {
    bool ready = false;
    bool readable() const override { return ready; }
    void copy(std::size_t extent, std::size_t offset, std::span<std::uint8_t> bytes) const override {
        if (!ready) throw std::logic_error("DMA requested unobserved capture pixels");
        assert(offset <= extent && bytes.size() <= extent - offset);
        for (auto &value : bytes) value = std::uint8_t(0x80 + offset++);
    }
};

void dma_capture_visibility() {
    hw::reset();
    constexpr unsigned from_spr=0x1000d000, to_spr=0x1000d400;
    constexpr unsigned from_ipu=0x1000b000, to_ipu=0x1000b400;
    constexpr unsigned dst=0x4800, tag=0x5000;
    auto pixels=std::make_shared<DmaPixels>();
    publish_device_ram(dst,64,pixels);
    // A transfer ending at the pending capture can still group both qwords,
    // including across the scratchpad wrap, without waiting for its pixels.
    assert(ram_policy::group_ram_writes(dst-32,32));
    assert(!ram_policy::group_ram_writes(dst-32,48));
    std::fill_n(g_spr+kScratchpadSize-16,16,0x11);
    std::fill_n(g_spr,16,0x22);
    dmac::write(from_spr+0x10,dst-32);
    dmac::write(from_spr+0x20,2);
    dmac::write(from_spr+0x80,kScratchpadSize-16);
    dmac::write(from_spr,0x100);
    assert(dmac::read(from_spr+0x80)==16);
    for(unsigned i=0;i<32;++i)assert(ram_access_range(dst-32+i,1)[0]==(i<16?0x11:0x22));
    dmac::write(from_spr+0x80,0);
    std::fill_n(g_spr,16,0x33);
    dmac::write(from_spr+0x10,dst+16);
    dmac::write(from_spr+0x20,1);
    dmac::write(from_spr,0x100);
    // IPU output through a mirrored address takes the per-qword path.
    std::array<std::uint8_t,16> decoded;
    decoded.fill(0x55);
    dmac::write(from_ipu+0x10,kRamSize+dst+32);
    dmac::write(from_ipu+0x20,1);
    dmac::write(from_ipu,0x100);
    assert(dmac::ipu_push_many(decoded.data(),1)==1);
    assert(hw::read32(0x1000e010)&(1u<<3));
    assert(hw::read32(0x1000e010)&(1u<<8));
    for(unsigned i=16;i<48;++i)assert(ram_access_range(dst+i,1)[0]==(i<32?0x33:0x55));

    // Neither the ordinary chain nor the IPU input chain consumes the tag's
    // high half. Enabling toSPR tag forwarding does consume those bytes.
    st64(tag,0x70000000ull);
    publish_device_ram(tag+8,8,pixels);
    dmac::write(to_spr+0x30,tag);
    dmac::write(to_spr,0x105);
    assert(dmac::read(to_spr+0x80)==0 && !(dmac::read(to_spr)&0x100));
    dmac::write(to_ipu+0x30,tag);
    dmac::write(to_ipu,0x105);
    assert(dmac::ipu_pull(1).empty() && !(dmac::read(to_ipu)&0x100));
    auto still_pending=snapshot_deferred_ram_region(tag+8,8);
    assert(still_pending && !still_pending->ready());

    pixels->ready=true;
    dmac::write(to_spr+0x30,tag);
    dmac::write(to_spr,0x145);
    assert(g_spr[3]==0x70 && dmac::read(to_spr+0x80)==16);
    for(unsigned i=0;i<8;++i)assert(g_spr[8+i]==0x80+i);
    for(unsigned i=0;i<64;++i) {
        const auto expected=i<16 || i>=48 ? 0x80+i : i<32 ? 0x33 : 0x55;
        assert(ram_access_range(dst+i,1)[0]==expected);
    }
    assert(!deferred_ram::pending.load());
}

}

int main() {
    interrupt_timeline();scratchpad_wrap();
    graphics_ports();ipu_dma_input();video_interrupts();ee_control();owned_source_writes();dma_capture_visibility();
    std::puts("graphics boundary: raw rejection, EE controls/IRQ/checkpoint and owned source writes PASS");
}
