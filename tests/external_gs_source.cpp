// Synthetic seam test: real native GS/GIF/queue, fake DLL boundary, no EE or window.
#include "gs/gs.hpp"
#include "gs/gif.hpp"
#include "gs/queue.hpp"
#include "gs/external.hpp"
#include "gs/external_contract.hpp"
#include "gs/raster.hpp"
#include "hw.hpp"
#include "ps2/hitch.hpp"
#include "gs/readback_profile.hpp"
#include <array>
#include <atomic>
#include <cassert>
#include <cstring>
#include <thread>
#include <vector>
#include <cstdio>
#include <stdexcept>

namespace {
std::vector<int> paths, resets;
std::vector<std::vector<std::uint8_t>> packets;
ps2::gs::external::Progress progress;
std::vector<Pcsx2GsPrivRegs> presented;
std::function<void()> finish;
std::uint64_t scheduled = UINT64_MAX;
int interrupts = 0, fifo = 0, fullresets = 0, csrresets = 0;
bool select_external = true;
std::atomic<bool> downloading{false};
ps2::Reg128 tag(unsigned n, unsigned flg = 0, std::uint64_t regs = 0xE, unsigned nreg = 1) {
    ps2::Reg128 q{}; q.d[0] = n | 0x8000u | (std::uint64_t(flg) << 58) | (std::uint64_t(nreg) << 60); q.d[1] = regs; return q;
}
ps2::Reg128 ad(unsigned reg, std::uint64_t value) { ps2::Reg128 q{}; q.d[0] = value; q.d[1] = reg; return q; }
void send(int path, const ps2::Reg128 *q, unsigned n) { ps2::gif::transfer(path, reinterpret_cast<const std::uint8_t *>(q), n); }
void drain() {
    while (ps2::gs::render_pending([](const ps2::gs::DisplayRegs &r) { assert(ps2::gs::present(r)); }, 10000.0) != ps2::Rendered::idle) {}
    ps2::gs::queue::role() = ps2::gs::queue::Role::Emulation;
}
}
namespace ps2 {
Options g_options;
std::uint64_t frames_run() { return 77; }
std::uint64_t frame_count() { return 77; }
// No host/window in this GS/GIF fixture; this receipt has no GS authority.
void native_pointer_submitted(std::uint64_t) {}
std::uint64_t now() { return 55; }
void schedule(int, std::uint64_t at, std::function<void()> action) { scheduled = at; finish = action; }
std::uint64_t scheduled_at(int) { return scheduled; }
}
namespace ps2::hw { void intc_raise(std::uint32_t) { ++interrupts; } std::uint32_t crt_mode() { return 2; } }
namespace ps2::kernel { void pace_picture() {} }
namespace ps2::vif { void flush(int) {} }
namespace ps2::vu { std::uint32_t g_trace_vu1_pc = 0; void trace_dump(const char *) {} }
namespace ps2::gs::raster {
Probe g_probe;
void reset() { assert(!select_external); }
void draw(const State &, const Vertex *, int) { assert(!select_external); }
}
namespace ps2::gs::external {
bool selected() { return select_external; }
void validate() {}
void open(void *, std::uint32_t, std::uint32_t, int, bool) { assert(false); }
void close() {}
void resize(std::uint32_t, std::uint32_t) {}
void reset(bool clear) { clear ? ++fullresets : ++csrresets; progress.reset(clear); }
void gif_soft_reset(std::uint32_t mask) { resets.push_back(mask); }
void gif(int p, const std::uint8_t *data, std::uint32_t qwc) {
    paths.push_back(p); packets.emplace_back(data, data + qwc * 16);
}
void read_fifo(std::uint8_t *data, std::uint32_t qwc) {
    assert(paths.size() >= 2); // the queued TRXDIR/GIF must arrive before this barrier
    ++fifo; for (unsigned i = 0; i < qwc * 16; ++i) data[i] = std::uint8_t(0x90 + fifo + i);
}
void present(const Pcsx2GsPrivRegs &regs) { presented.push_back(regs); }
void note_write(std::uint32_t reg, std::uint64_t value) { progress.write(reg, value); }
std::uint64_t primitives() { return progress.total; }
void stats() {}
}
int main() {
    using namespace ps2;
    using namespace ps2::gs;
    static_assert(PCSX2GS_API_VERSION == 4);
    static_assert(sizeof(Pcsx2GsPrivRegs) == 19 * 8);
    assert(external::absolute_windows_path("C:\\GS\\pcsx2gs.dll"));
    assert(external::absolute_windows_path("\\\\server\\share\\pack"));
    assert(!external::absolute_windows_path("C:relative"));
    assert(!external::absolute_windows_path("/mnt/c/pack"));
    assert(external::aspect(false) == 0 && external::aspect(true) == 1);

    // Nonqueued: independent partial tags and EE side effects, without any software draws.
    write_privileged(0x12001010, 0); // unmask GS interrupts
    const Reg128 p2[] = {tag(2), ad(0x60, 0xFFFFFFFF12345678ull), ad(0x62, 0xFFFFFFFF87654321ull)};
    send(2, p2, 1); assert(gif::busy(2));
    const Reg128 p1[] = {tag(2), ad(0, 6), ad(5, 0)};
    send(1, p1, 3);
    send(2, p2 + 1, 1); assert(gif::busy(2));
    send(2, p2 + 2, 1); assert(!gif::busy(2));
    assert(read_privileged(0x12001080) == 0x8765432112345678ull);
    assert(interrupts == 1 && paths == std::vector<int>({2, 1, 2, 2}));
    const Reg128 xyz[] = {tag(1), ad(5, 0)}; send(1, xyz, 2);
    assert(gs::primitives_drawn() == 1); // actual sprite kick, not a timer
    gif::reset(); assert(resets.back() == 7);
    send(1, p1, 1); assert(gif::busy(1));
    gif::end_runaway_kick(0x123); assert(!gif::busy(1) && resets.back() == 1);
    assert(paths.back() == 1); // marker never reached raw GIF API
    const Reg128 after_marker[] = {tag(1), ad(0x62, 0xFFFFFFFF11111111ull)};
    send(1, after_marker, 2);
    assert(read_privileged(0x12001080) == 0x1111111112345678ull); // scanner must also leave runaway continuation
    // Restore the explicit label expected by the snapshot check.
    send(2, p2, 3);

    // Masked PATH3 data goes after an intervening PATH2, and keeps its exact bytes.
    const Reg128 img[] = {tag(1, 2), {}};
    const auto old = paths.size();
    gif::set_path3_masked(true); send(3, img, 2); assert(paths.size() == old);
    send(2, xyz, 2); assert(paths.back() == 2);
    gif::set_path3_masked(false); assert(paths.back() == 3);
    assert(packets.back().size() == sizeof img && std::memcmp(packets.back().data(), img, sizeof img) == 0);

    // FINISH remains a scheduler event, not a renderer callback or immediate bit.
    const Reg128 fin[] = {tag(1), ad(0x61, 0)};
    send(2, fin, 2); assert(scheduled == 1055 && !(read_privileged(0x12001000) & 2));
    assert(finish); scheduled = UINT64_MAX; finish(); assert(read_privileged(0x12001000) & 2);

    // Full privileged snapshots survive later producer changes, including CSR field and LABEL.
    start_thread();
    for (unsigned i = 0; i < 15; ++i) write_privileged(0x12000000 + i * 16, 0x10000 + i);
    write_privileged(0x12001010, 0x3456); write_privileged(0x12001040, 1);
    vblank(true); // FIELD is part of this producer snapshot
    gs::post_present();
    vblank(true); // changed again before render consumes it
    for (unsigned i = 0; i < 15; ++i) write_privileged(0x12000000 + i * 16, 0x20000 + i);
    write_privileged(0x12001080, 999); write_privileged(0x12001040, 0);
    drain(); assert(presented.size() == 1);
    for (unsigned i = 0; i < 15; ++i) assert(presented[0].regset1[i] == 0x10000 + i);
    assert(presented[0].imr == 0x3456 && presented[0].busdir == 1);
    assert(presented[0].siglblid == 0x8765432112345678ull);
    assert(presented[0].csr & 2);
    assert(presented[0].csr & 0x2000); // not the later global FIELD

    // Queued GIF preserves data after producer reuse; side effects happen once, on producer.
    write_privileged(0x12001000, 1);
    write_privileged(0x12001010, 0);
    const auto before_irq = interrupts;
    Reg128 sig[] = {tag(1), ad(0x60, 0xFFFFFFFFAABBCCDDull)};
    send(3, sig, 2); assert(interrupts == before_irq + 1);
    std::memset(sig, 0, sizeof sig);
    drain(); assert(interrupts == before_irq + 1);
    assert(packets.back()[16] == 0xDD);

    // Fresh synchronous FIFO every time. Identical read keys cannot hit native stale cache.
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::array<std::uint8_t, 33> result{};
        std::thread producer([&] { downloading = true; read_image(result.data() + 1, 2); downloading = false; });
        while (!downloading.load()) std::this_thread::yield();
        while (downloading.load()) drain();
        producer.join();
        assert(result[1] == 0x91 + attempt && result[32] == std::uint8_t(0x91 + attempt + 31));
    }
    assert(fifo == 2);

    // Parser reset never calls full reset; CSR and whole-machine resets remain distinct.
    gif::reset(); drain(); assert(fullresets == 0 && csrresets == 0);
    gif::set_path3_masked(true);
    send(3, img, 2);
    const auto held_at_csr = paths.size();
    write_privileged(0x12001000, 0x200); drain(); assert(csrresets == 1 && fullresets == 0);
    assert(gif::read(0x20) & 2); // GS CSR reset must not reset the GIF's MSKPATH3
    gif::set_path3_masked(false); drain();
    assert(paths.size() == held_at_csr + 1 && paths.back() == 3); // nor discard its held data
    gs::reset(); drain(); assert(fullresets == 1);
    std::vector<std::uint32_t> stale{123}; std::uint32_t w = 9, h = 9;
    assert(!gs::copy_frame(stale, w, h) && stale.empty() && w == 0 && h == 0);
    // The unselected route still uses the software GS, rather than the external sink.
    select_external = false;
    gs::render_reset(); gif::render_reset();
    gif::render(1, reinterpret_cast<const std::uint8_t *>(p1), 3);
    gif::render(1, reinterpret_cast<const std::uint8_t *>(xyz), 2);
    assert(gs::primitives_drawn() == 1);
    readback_profile::ee_boundary(78);
    readback_profile::render_boundary(78);
    std::puts("native GS/GIF/queue synthetic contracts PASS");
}
