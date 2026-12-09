// Fixture boundaries only. EE kernel, INTC/DMAC registers, context save/restore,
// interrupt-enable entrypoints, module matching and native dispatcher are production sources.
// Only dynamic compilation and unrelated peripherals are stubbed. The test
// supplies two real native UnitFn functions; production dispatch selects them.
#include "ps2/system.hpp"
#include "ps2/memory.hpp"
#include "ps2/disc.hpp"
#include "iop/kernel.hpp"
#include "ps2/state.hpp"
#include "render/renderer.hpp"
#include "iop/sif.hpp"
#include <cstdlib>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{};
alignas(64) std::uint8_t g_spr[16384]{};
// This ELF fixture uses physical RAM only; address translation is not replaced
// with a guessed alias map or exercised by the dispatch-cache observer.
std::uint32_t physical(std::uint32_t a) { if (a >= kRamSize) std::abort(); return a; }
std::uint8_t slow_ld8(std::uint32_t) { std::abort(); }
std::uint16_t slow_ld16(std::uint32_t) { std::abort(); }
std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
void slow_st8(std::uint32_t, std::uint8_t) { std::abort(); }
void slow_st32(std::uint32_t, std::uint32_t) { std::abort(); }

namespace renderer {
void reset() {}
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
#include "at1_native_effect_assets.hpp"
#include "at1_desktop_pointer.hpp"
#include "desktop_pointer.hpp"
#include "at1_fastboot.hpp"
#include "at1_widescreen.hpp"
#include "render/renderer.hpp"
#include "ipu/ipu.hpp"
#include "iop/sio2.hpp"
namespace fixture {
bool fail_snapshot{};
bool text_cold_boot{}, labels_cold_boot{};
unsigned snapshots{};
unsigned input_timeline_audio_resets{}, archive_audio_resets{};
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
namespace ps2::at1_texture_labels {bool state_requires_cold_boot(){return fixture::labels_cold_boot;}}
namespace ps2::renderer::external {bool selected(){return false;}}
namespace ps2::renderer {
void advance_world_epoch(){++scene_source::world_epoch;}
std::uint32_t reset_source_timeline(std::uint64_t){static std::uint32_t generation{};return ++generation;}
}
namespace ps2::dmac {void state(ps2::state::Stream&) {}}
namespace ps2::vif {void state(ps2::state::Stream&) {}}
namespace ps2::vu {void state(ps2::state::Stream&) {}}
namespace ps2::ipu {void state(ps2::state::Stream&) {}}
namespace ps2::renderer {
void state(ps2::state::Stream &, at1_tim2_transfer::Publications *, bool (*)(const at1_tim2_transfer::Upload &)) {}
}
namespace ps2::iop {
#ifndef AT1_STATE_FIXTURE_WITH_SPU2
void state(ps2::state::Stream&) {}
#endif
void run(std::uint64_t) {}
}
namespace ps2::sif {
void state(ps2::state::Stream&) {}
void pump() {}
}
namespace ps2 {
std::uint64_t slow_ld64(std::uint32_t){std::abort();}
void slow_st64(std::uint32_t,std::uint64_t){std::abort();}
void slow_st16(std::uint32_t,std::uint16_t){std::abort();}
namespace renderer {
void vblank(bool){std::abort();}
void reset_source_surfaces(){std::abort();}
void raise_finish(){std::abort();}
bool display(std::vector<std::uint32_t>&,unsigned&,unsigned&){std::abort();}
void flush_and_wait(){std::abort();}
void profile_frame_boundary(std::uint64_t,std::uint64_t){std::abort();}
std::uint64_t primitives_drawn(){std::abort();}
}
namespace ipu {void decode_event(){std::abort();}}
namespace iop {
void vblank(bool){std::abort();}
namespace sio2 {
bool card_differs(std::span<const std::uint8_t>) {return false;}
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
namespace ps2::at1_mono_audio {
void reset(){++fixture::archive_audio_resets;}
void source_state(ps2::state::Stream &s) { s.tag("afs-audio"); }
}
namespace ps2::at1_archive_io {
bool busy() { return false; }
void reset() {}
void source_state(ps2::state::Stream &s) {
    s.tag("rpk-read");
    bool active = false;
    s.pod(active);
}
}
namespace ps2::at1_event_vm {
void discard_thread(int) {}
void reset() {}
void state(ps2::state::Stream &s) {
    s.tag("event-vm");
    s.count(0);
}
}
namespace ps2::at1_card_service {
void reset() {}
void state(ps2::state::Stream &s) { s.tag("at1-card"); }
}
namespace ps2::disc {
bool native_read_current(std::uint64_t) { return false; }
std::optional<std::uint32_t> native_movie_sector(const std::string &) { return {}; }
}
namespace ps2::iop::kernel {
std::vector<Job> scheduled_movie_reads() { return {}; }
}
namespace ps2::at1_movie_file {
bool has_pending_reads() { return false; }
bool has_source_files() { return false; }
disc::NativeFile source_file(std::uint32_t, const std::string &, std::uint32_t) { return {}; }
void reset() {}
void source_state(ps2::state::Stream &s) { s.tag("movie-io"); }
}
#ifndef AT1_STATE_FIXTURE_WITH_SPU2
namespace ps2::iop::spu2 {void output_discontinuity(){++fixture::input_timeline_audio_resets;}}
#endif
namespace ps2 {
bool memory_card_image(std::vector<std::uint8_t>&, bool) { return false; }
}

// No sequenced audio is playing in the synthetic save/load machine.
namespace ps2::at1_sequence_source {
void reset() {}
void source_state(ps2::state::Stream&) {}
}
