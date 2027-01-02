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
#include "fixtures/ee_device_boundaries.hpp"

// Unrelated optional native subsystems/device state are disabled in this
// synthetic machine; real EE RAM/CPU, kernel and hardware sections are kept.
#include "at1_native_effect_assets.hpp"
#include "input/desktop/coordinator.hpp"
#include "desktop_pointer.hpp"
#include "at1_fastboot.hpp"
#include "at1_game_cadence.hpp"
#include "at1_ui_text.hpp"
#include "at1_widescreen.hpp"
#include "render/renderer.hpp"
#include "ipu/ipu.hpp"
#include "iop/sio2.hpp"
namespace fixture {
bool fail_snapshot{};
std::function<void(const ps2::renderer::DisplayPicture &)> delayed_report;
unsigned report_color{}, report_reads{};
bool text_cold_boot{}, labels_cold_boot{};
std::uint8_t story_id{}, label_id{};
std::uint64_t next_wide_frame{};
void wide_field(bool enabled) {
    std::string unused;
    text_cold_boot=labels_cold_boot=enabled;
    auto &active=ps2::at1_game_cadence::clock.finishes;
    active.clear();
    if(enabled)active.push_back({{0x1800000,0x198fe8,1},ps2::world_map_timing::graphics});
    ps2::at1_widescreen::session().bind_cold_boot(std::span<const std::uint8_t>{},unused);
    ps2::at1_desktop_pointer::session().bind_cold_boot(enabled ? "field" : "");
}
constexpr unsigned menu_stack=0x1800000;
void wide_menu(bool shutter) {
    auto &active=ps2::at1_game_cadence::clock.finishes;
    active={{{menu_stack,shutter?0x2bf008u:0x2bf69cu,1},ps2::world_map_timing::graphics}};
    ps2::at1_desktop_pointer::session().bind_cold_boot("tab");
}
bool menu_live() {
    return ps2::at1_desktop_pointer::session().owner()==ps2::at1_desktop_pointer::Owner::main_menu;
}
unsigned snapshots{};
unsigned input_timeline_audio_resets{}, archive_audio_resets{};
}
namespace ps2::at1_native_effect_assets {
// Public load_state retires renderer-only leases; this fixture admits none.
Session& session() noexcept {static Session s;return s;}
void Session::reset() noexcept {}
}
namespace ps2::at1_desktop_pointer {
Coordinator::Coordinator(desktop_input::PointerBridge& t,at1_dialogue_pointer::Bridge& d):transport_(t),dialogue_(d){}
Coordinator& session(){static desktop_input::PointerBridge t;static at1_dialogue_pointer::Bridge d;static Coordinator s(t,d);return s;}
void Coordinator::cancel(){}
bool Coordinator::bind_cold_boot(std::string_view scene){
    owner_=scene=="field"?Owner::field:scene=="tab"?Owner::main_menu:Owner::none;
    return true;
}
void Coordinator::reset_timeline(std::uint32_t){owner_=fixture::text_cold_boot?Owner::field:Owner::none;}
// This fixture exercises machine serialization, not the retail menu layout.
// The actual owner and Items returns run in items_desktop_fixture.cpp.
bool Coordinator::capture_menu_checkpoint(SourceRam,unsigned caller,unsigned stack,MenuCheckpoint &out) const {
    if(owner_!=Owner::main_menu || caller!=0x2bf69c || stack!=fixture::menu_stack)return false;
    out={stack+16,0};
    return true;
}
bool Coordinator::restore_menu_checkpoint(SourceRam,unsigned caller,unsigned stack,MenuCheckpoint saved) {
    if(caller!=0x2bf69c || stack!=fixture::menu_stack || saved.root!=stack+16 || saved.items)return false;
    owner_=Owner::main_menu;
    return true;
}
}
namespace ps2::at1_fastboot {
SkipOpening& session() noexcept {static SkipOpening s;return s;}
void SkipOpening::cancel() noexcept {}
}
namespace ps2::at1_widescreen {
Patch& session() noexcept {static Patch s;return s;}
bool Patch::bind_cold_boot(std::span<const std::uint8_t>,std::string &){
    return enabled_=fixture::text_cold_boot;
}
}
namespace ps2::at1_text {
bool state_requires_cold_boot(){return fixture::text_cold_boot;}
bool checkpoint_identity(std::array<std::uint8_t,32> &id){
    id.fill(fixture::story_id);
    return fixture::story_id!=0;
}
void checkpoint_state(state::Stream &s){s.tag("ru-evd");}
}
namespace ps2::at1_ui_text {
// No retail help pack is mounted. A checkpoint must not touch the text overlay.
void present_crystal_help(std::span<const CrystalHelp>, std::span<const std::uint8_t>, bool) {
    std::abort();
}
}
namespace ps2::at1_texture_labels {
bool state_requires_cold_boot(){return fixture::labels_cold_boot;}
bool checkpoint_identity(std::array<std::uint8_t,32> &id){
    id.fill(fixture::label_id);
    return fixture::label_id!=0;
}
}
namespace ps2::renderer::external {bool selected(){return false;}}
namespace ps2::renderer {
void advance_world_epoch(){++scene_source::world_epoch;}
std::uint32_t reset_source_timeline(std::uint64_t frame){
    static std::uint32_t generation{};
    if(at1_widescreen::session().enabled())fixture::next_wide_frame=frame;
    return ++generation;
}
}
namespace ps2::dmac {void state(ps2::state::Stream&) {}}
namespace ps2::vif {void state(ps2::state::Stream&) {}}
namespace ps2::vu {void state(ps2::state::Stream&) {}}
namespace ps2::ipu {void state(ps2::state::Stream&) {}}
namespace ps2::renderer {
void state(ps2::state::Stream &, at1_tim2_transfer::Publications *) {}
}
namespace ps2::iop {
#ifndef AT1_STATE_FIXTURE_WITH_SPU2
void state(ps2::state::Stream&) {}
#endif
}
namespace ps2::sif {
void state(ps2::state::Stream&) {}
}
namespace ps2 {
namespace renderer {
void vblank(){std::abort();}
DisplayPicture display_picture(){std::abort();}
void request_report_picture(std::function<void(const DisplayPicture &)> read) {
    if (!fixture::report_color) fixture::delayed_report = std::move(read);
    else read({fixture::report_color, 1, 1});
}
bool display(const DisplayPicture &picture,std::vector<std::uint32_t> &pixels,unsigned &w,unsigned &h) {
    ++fixture::report_reads;
    pixels.assign(1, static_cast<unsigned>(picture.native_color));
    w = h = 1;
    return true;
}
void profile_frame_boundary(std::uint64_t,std::uint64_t){std::abort();}
}
std::uint64_t primitives_drawn(){std::abort();}
void report_render_statistics(){std::abort();}
namespace ipu {void decode_event(){std::abort();}}
namespace iop {
void vblank(bool){std::abort();}
namespace sio2 {
bool card_differs(std::span<const std::uint8_t>) {return false;}
void flush_cards(){std::abort();}
bool flush_cards_now(bool){return true;}
}
}
}

namespace ps2::at1_dialogue_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::at1_crafting_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::at1_pointer {Bridge::Bridge(std::string_view){}}
namespace ps2::at1_battle_pointer {Bridge::Bridge(std::string_view){}}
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
// Full guest fixtures link the production disc registry for the restart
// syscall. Lightweight clock and input fixtures still have no disc owner.
#ifndef AT1_STATE_FIXTURE_WITH_DISC
namespace ps2::disc {
bool native_read_current(std::uint64_t) { return false; }
std::optional<std::uint32_t> native_movie_sector(const std::string &) { return {}; }
}
#endif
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
