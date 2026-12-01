// Fixture boundaries only. EE kernel, INTC/DMAC registers, context save/restore,
// interrupt-enable entrypoints, module matching and native dispatcher are production sources.
// Only dynamic compilation and unrelated peripherals are stubbed. The test
// supplies two real native UnitFn functions; production dispatch selects them.
#include "ps2/system.hpp"
#include "ps2/memory.hpp"
#include "iop/sif.hpp"
#include <cstdlib>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{};
alignas(64) std::uint8_t g_spr[16384]{};
bool g_watch_on = false;
std::uint32_t g_watch_base = 0, g_watch_end = 0;
void watch_hit(std::uint32_t, unsigned, const char*) { std::abort(); }
void watch_span(std::uint32_t, std::uint32_t, const char*) { if (g_watch_on) std::abort(); }
// This ELF fixture uses physical RAM only; address translation is not replaced
// with a guessed alias map or exercised by the dispatch-cache observer.
std::uint32_t physical(std::uint32_t a) { if (a >= kRamSize) std::abort(); return a; }
std::uint8_t slow_ld8(std::uint32_t) { std::abort(); }
std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
void slow_st8(std::uint32_t, std::uint8_t) { std::abort(); }
void slow_st32(std::uint32_t, std::uint32_t) { std::abort(); }

namespace renderer {
void reset() {}
}
namespace graphics_sync {
void reset() {}
std::uint64_t read_privileged(std::uint32_t) { std::abort(); }
void write_privileged(std::uint32_t, std::uint64_t) { std::abort(); }
}
namespace vif { void reset() {} }
namespace vu { void reset() {} }
namespace dmac { void reset() {} }
namespace ipu { void reset() {} }
namespace sif {
std::int32_t dma_stat(std::uint32_t) { std::abort(); }
std::uint32_t set_dma(std::uint32_t, std::uint32_t) { std::abort(); }
void packet_processed() { std::abort(); }
std::uint32_t get_reg(std::uint32_t) { std::abort(); }
void set_reg(std::uint32_t, std::uint32_t) { std::abort(); }
}
}

// Unrelated optional native subsystems/device state are disabled in this
// synthetic machine; real EE RAM/CPU, kernel and hardware sections are kept.
#include "at1_native_resources.hpp"
#include "at1_native_effect_assets.hpp"
#include "at1_desktop_pointer.hpp"
#include "desktop_pointer.hpp"
#include "at1_fastboot.hpp"
#include "at1_widescreen.hpp"
#include "ps2/state.hpp"
#include "render/queue.hpp"
#include "render/renderer.hpp"
#include "ipu/ipu.hpp"
#include "iop/sio2.hpp"
namespace fixture {
bool fail_snapshot{};
bool text_cold_boot{};
unsigned snapshots{};
unsigned input_timeline_audio_resets{}, music_bindings_resets{}, music_loop_resets{};
}
namespace ps2::at1_native_resources {
Session& session(){static Session s;return s;}
void Session::state(ps2::state::Stream& s,bool){
    if(s.saving())++fixture::snapshots;
    if (s.saving() && fixture::fail_snapshot) throw std::runtime_error("fixture: cannot snapshot");
    s.tag("fixture-resource");
}
}
namespace ps2::at1_native_effect_assets {
// Public load_state retires renderer-only leases; this fixture admits none.
Session& session() noexcept {static Session s;return s;}
void Session::reset() noexcept {}
}
namespace ps2::at1_desktop_pointer {
Coordinator::Coordinator(desktop_input::PointerBridge& t,at1_pointer::Runtime& c,at1_dialogue_pointer::Bridge& d):transport_(t),choice_(c),dialogue_(d){}
Coordinator& session(){static desktop_input::PointerBridge t;static at1_pointer::Runtime c(t);static at1_dialogue_pointer::Bridge d;static Coordinator s(t,c,d);return s;}
void Coordinator::cancel(){}
void Coordinator::reset_timeline(std::uint32_t){}
}
namespace ps2::at1_fastboot {
SkipOpening& session() noexcept {static SkipOpening s;return s;}
void SkipOpening::cancel() noexcept {}
}
namespace ps2::at1_widescreen {Patch& session() noexcept {static Patch s;return s;}}
namespace ps2::at1_text {bool state_requires_cold_boot(){return fixture::text_cold_boot;}}
namespace ps2::at1_texture_labels {bool state_requires_cold_boot(){return false;}}
namespace ps2::renderer::external {bool selected(){return false;}}
namespace ps2::renderer {
std::uint32_t reset_source_timeline(std::uint64_t){static std::uint32_t generation{};return ++generation;}
}
namespace ps2::renderer::queue {
bool ingress_active(){return false;}
Ring& ingress(){std::abort();}
void Ring::post(Type,std::uint32_t,std::uint32_t,const void*,std::uint32_t){std::abort();}
void wait(std::atomic<std::uint32_t>&,std::uint32_t){std::abort();}
}
namespace ps2::dmac {void state(ps2::state::Stream&) {}}
namespace ps2::vif {void state(ps2::state::Stream&) {}}
namespace ps2::vu {void state(ps2::state::Stream&) {}}
namespace ps2::ipu {void state(ps2::state::Stream&) {}}
namespace ps2::renderer {void state(ps2::state::Stream&) {}}
namespace ps2::gif {void state(ps2::state::Stream&) {}}
namespace ps2::iop {void state(ps2::state::Stream&) {}}
namespace ps2::sif {void state(ps2::state::Stream&) {}}
namespace ps2 {
void slow_st64(std::uint32_t,std::uint64_t){std::abort();}
void slow_st16(std::uint32_t,std::uint16_t){std::abort();}
namespace renderer {
void vblank(bool){std::abort();}
void raise_finish(){std::abort();}
bool display(std::vector<std::uint32_t>&,unsigned&,unsigned&){std::abort();}
void flush_and_wait(){std::abort();}
std::uint64_t primitives_drawn(){std::abort();}
}
namespace ipu {void decode_event(){std::abort();}}
namespace iop {
void vblank(bool){std::abort();}
namespace sio2 {
// The input lifecycle fixture now latches real native events as well. These
// sinks consume the resulting controller projection without emulating a device.
void set_buttons(int,std::uint16_t){}
void set_axis(int,int,std::uint8_t){}
void set_pressure(int,int,std::uint8_t){}
void set_connected(int,bool){}
void flush_cards(){std::abort();}
}
}
}

namespace ps2::at1_pointer {Runtime::Runtime(desktop_input::PointerBridge& t):transport_(t){}}
namespace ps2::at1_dialogue_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::at1_crafting_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::at1_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::at1_recipe_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::at1_battle_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::at1_shop_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::at1_items_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::ipu {std::uint64_t decode_commands(){return 0;}}
namespace ps2::at1_native_music {
void invalidate_replacement_bindings(){++fixture::music_bindings_resets;}
void invalidate_loop_capture_owners(){++fixture::music_loop_resets;}
}
namespace ps2::iop::spu2 {void output_discontinuity(){++fixture::input_timeline_audio_resets;}}
namespace ps2 {
bool memory_card_image(std::vector<std::uint8_t>&, bool) { return false; }
}
