#include "at1_geometry.hpp"
#include "at1_display_source.hpp"
#include "at1_backdrop_source.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_lists.hpp"
#include "at1_scene_registry.hpp"
#include "at1_effect_graph_cut.hpp"
#include "at1_hip_scene.hpp"
#include "at1_actor_projection.hpp"
#include "at1_game_cadence.hpp"
#include "at1_projected_strip.hpp"
#include "at1_dynamic_blend.hpp"
#include "at1_hse_timeline.hpp"
#include "at1_field_collision.hpp"
#include "at1_field_rooms.hpp"
#include "at1_battle_targets_source.hpp"
#include "at1_battle_initiative.hpp"
#include "at1_room_objects_source.hpp"
#include "at1_model_collection.hpp"
#include "at1_archive_io.hpp"
#include "at1_encounter_gauge.hpp"
#include "at1_event_vm.hpp"
#include "at1_mono_audio.hpp"
#include "iop/at1_spu_mixer.hpp"
#include "at1_sequence_source.hpp"
#include "at1_card_service.hpp"
#include "at1_native_controller.hpp"
#include "at1_movie_file.hpp"
#include "at1_movie_read_source.hpp"
#include "dmac.hpp"
#include "graphics_sync.hpp"
#include "vif.hpp"
#include "vu_micro.hpp"
#include "render/renderer.hpp"
#include "render/queue.hpp"
#include "ee/hw.hpp"
#include "iop/iop.hpp"
#include "iop/sif.hpp"
#include "iop/sio2.hpp"
#include "iop/spu2.hpp"
#include "ipu/ipu.hpp"
#include "ps2/crash.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/disc.hpp"
#include "ee/kernel.hpp"
#include "kernel_adapter.hpp"
#include "load_stats.hpp"
#include "async_replay_record.hpp"
#include "replay_input.hpp"
#include "ps2/frame_dump.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/state.hpp"
#include "ps2/quick_file_worker.hpp"
#include "quick_report.hpp"
#include "ps2/rgb.hpp"
#include "ps2/crc32.hpp"
#include "ps2/system.hpp"
#include "ee/events.hpp"
#include "ee/boot_image.hpp"
#include "quick_files.hpp"
#include "ps2/video.hpp"
#include "at1_text_overlay.hpp"
#include "at1_ui_text.hpp"
#include "at1_retail_elf.hpp"
#include "at1_sha256.hpp"
#include "at1_texture_labels.hpp"
#include "at1_widescreen.hpp"
#include "at1_fastboot.hpp"
#include "at1_native_resources.hpp"
#include "at1_native_effect_assets.hpp"
#include "input/desktop/coordinator.hpp"
#include "at1_guest_source_ram.hpp"
#include "ps2/native_pointer.hpp"
#include "../../host/desktop_pointer.hpp"

#include <algorithm>
#ifndef _WIN32
#include <pthread.h>
#endif
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <future>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <ctime>
#include <charconv>
#include <deque>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ps2 {

BattleReceipt native_pointer_submitted(std::uint64_t frame,bool viewport_matches,unsigned playout_ticks) {
    auto &pointer = at1_desktop_pointer::session();
    const auto ram=guest_source_ram();
    auto battle=pointer.on_frame_submitted(ram,frame,viewport_matches,playout_ticks);
    pointer.frame_boundary(ram);
    return battle;
}
void native_pointer_presented(std::uint64_t source, bool success, bool source_viewport_matches,
                              desktop_input::GeometryReceipt geometry,BattleReceipt battle) {
    if (source) at1_desktop_pointer::session().on_frame_presented(native_pointer_source_frame(source),
        success, source_viewport_matches, native_pointer_source_timeline(source), std::move(geometry),std::move(battle));
}

namespace graphics = renderer;

namespace {
enum class Who { Emulation, Render };

constexpr const char *kCoreNames[] = {"emulation", "window"};
} // namespace

#include "ee/threads.inl"

#include "ee/execution.inl"

namespace {

bool boot_started = false;
struct InstalledRestart {
    disc::AssetBytes image;
    ee::Region initial;
    std::string program;
    std::optional<disc::Entry> entry;
    std::vector<at1_ui_text::CrystalHelp> help;
    void show_help(bool present) const {
        if(!help.empty())at1_ui_text::present_crystal_help(help,*image,present);
    }
};
InstalledRestart installed_restart;
bool native_labels_cold_boot() {
    // Lazy caption loading must not allow a pre-hook state restore to bypass
    // the cold-process contract. The first normal ELF load is still permitted.
    return at1_texture_labels::state_requires_cold_boot() || !os::env("PS2_AT1_NATIVE_LABELS").empty();
}

at1::input::Timeline<> g_input_events;
// Only the EE owner reads quick::Replay. Host producers consult this flag
// under g_pad_lock, never the replay object's unsynchronized mutable fields.
bool g_input_replaying = false;
std::atomic<bool> g_resample_buttons{};
std::uint16_t g_replay_buttons[2]{};
void apply_controls(bool buttons_active, std::uint16_t buttons, int first_axis,
                    const std::uint8_t (&axes)[4]) {
    std::lock_guard hold(g_pad_lock);
    if (g_input_replaying) return;
    if (buttons_active)
        g_input_events.replace(at1::input::Source::automation, 0, at1::input::native_actions(buttons));
    for (int axis = first_axis; axis < 4; ++axis) set_axis_locked(0, axis, axes[axis]);
}

void clear_native_input_locked() {
    // The pointer mailbox shares the same timeline lifetime as button events.
    // These owners are independently locked and never call a pad setter.
    desktop_input::keyboard_navigation().revoke_context();
    desktop_input::pointer_bridge().clear();
    g_input_events.reset_session();
    g_resample_buttons.store(true, std::memory_order_relaxed);
    for (auto &buttons : g_replay_buttons) buttons = 0;
    neutralize_input_locked();
}

struct ControllerPorts {
    const bool replay = replay_active(); // EE owner only
    void before_snapshot() const {
        if (replay != g_input_replaying) {
            clear_native_input_locked();
            g_input_replaying = replay;
        }
        if (!replay) {
            const auto &frame = g_input_events.latch();
            for (unsigned port=0;port<2;++port) {
                const auto buttons=frame.buttons(port);
                if(g_pad_in[port].buttons!=buttons) g_pad_dirty|=1u<<port;
                g_pad_in[port].buttons=buttons;
            }
        }
    }
    void recorded(const PadSample (&pads)[2], unsigned apply) const {
        if (!replay) return;
        std::lock_guard<std::mutex> hold(g_pad_lock);
        // Recordings contain sparse changes to the state actually presented to
        // the original controller, not live host events. Keep each last recorded
        // state until another entry arrives; a disconnected port is neutral.
        for (unsigned port=0;port<2;++port) {
            if (apply & (1u << port))
                g_replay_buttons[port] = pads[port].connected ? pads[port].buttons : 0;
            g_input_events.replace(at1::input::Source::automation, port,
                at1::input::native_actions(g_replay_buttons[port]));
        }
        g_input_events.latch();
    }
    static void publish(int port, const PadSample &sample) {
        at1_native_controller::publish(port, sample);
    }
};

void timing_boundary(std::uint64_t from, std::uint64_t frame) {
    renderer::profile_frame_boundary(from, frame);
}

struct VideoHooks {
    static void frame_output() {
        if (g_options.trace_iop_modules && g_frames % 25 == 0)
            std::fprintf(stderr, "[frame] %llu prims %llu\n", static_cast<unsigned long long>(g_frames),
                         static_cast<unsigned long long>(primitives_drawn()));
    }
    static void publish_cadence() { at1_game_cadence::publish(hw::graphics_status()); }
};

} // namespace

bool advance_cadence_wait(Cpu &c) {
    if(!at1_game_cadence::parked(c,kernel::current_thread()))return false;
    // The waiting EE thread still owns its runnable slot. Advance only to
    // the same device/slice horizon that its former active loop observed.
    const auto at=now();
    const auto slice=c.budget>0 ? std::min<std::int64_t>(c.budget,kMaxSlice) : kMaxSlice;
    g_base=std::max(at,std::min(g_events.next(),at+std::uint64_t(slice)));
    g_given=0;
    c.budget=0;
    return true;
}

namespace {


// This format belongs to a live, already admitted widescreen RU session.
// It is deliberately *not* a boot/replay PS2STATE file, even at the same
// machine version: a raw image alone cannot recover native text ownership.
struct WideQuickProfile {
    std::array<std::uint8_t,32> text{}, labels{};
    bool operator==(const WideQuickProfile &) const = default;
};

bool wide_play_picture() {
    // The map publishes its context *before* loading the scene. Require
    // its actual picture finish, not a nonzero pointer in a loading screen.
    // 198FE8 and 13CD58 are the respective retail calls back from 106B50.
    const auto &active=at1_game_cadence::clock.finishes;
    if(active.size()!=1 || active.front().display!=world_map_timing::graphics ||
       ld32(at1_battle_targets::battle_pointer))return false;
    const auto map=ld32(world_map_timing::owner_slot);
    const auto caller=active.front().invocation.return_pc;
    if(!map)return caller==0x198fe8;
    return caller==0x13cd58 && !(map&15) && map>=0x100000 && map<=kRamSize-33564;
}

bool wide_menu_picture(at1_desktop_pointer::Coordinator::MenuCheckpoint &menu,bool restore) {
    // Items also returns through 13CD58. Require an authenticated menu
    // stack and an idle capture pipeline, not just the shared return PC.
    const auto &active=at1_game_cadence::clock.finishes;
    if(active.size()!=1 || active.front().display!=world_map_timing::graphics ||
       ld32(at1_battle_targets::battle_pointer) || ld32(world_map_timing::owner_slot) ||
       at1_backdrop_source::pending_backdrop.snapshot || at1_backdrop_source::previous_capture.snapshot ||
       at1_backdrop_source::prepared_band.source)return false;
    const auto &call=active.front().invocation;
    auto &input=at1_desktop_pointer::session();
    return restore ? input.restore_menu_checkpoint(guest_source_ram(),call.return_pc,call.stack,menu)
                   : input.capture_menu_checkpoint(guest_source_ram(),call.return_pc,call.stack,menu);
}

struct QuickRefusal {
    const char *reason{}, *russian{};
};

QuickRefusal wide_quick_error(WideQuickProfile &profile) {
    using at1_desktop_pointer::Owner;
    using at1_fastboot::Phase;
    const auto &skip=at1_fastboot::session();
    if(!at1_widescreen::session().enabled())return {"native quick saves require widescreen", "F5/F8 недоступны. Используйте сохранения в игре."};
    if(replay_active())return {"replay active", "F5/F8 недоступны во время повтора."};
    if(skip.phase()!=Phase::finished && (skip.state_requires_cold_boot() ||
       (skip.phase()!=Phase::disabled && skip.phase()!=Phase::waiting_title)))
        return {"opening skip has not finished", "F5/F8. Дождитесь окончания заставки."};
    if(wide_play_picture()) {
        const auto expected=ld32(world_map_timing::owner_slot) ? Owner::none : Owner::field;
        if(at1_desktop_pointer::session().owner()!=expected)
            return {"input not owned by the active field or world map", "F5/F8. Дождитесь возврата управления."};
    } else {
        at1_desktop_pointer::Coordinator::MenuCheckpoint menu;
        if(!wide_menu_picture(menu,false))return {"no stable field, world map or supported menu", "F5/F8 недоступны в этой сцене."};
    }
    if(!at1_text::checkpoint_identity(profile.text))return {"text profile unavailable", "F5/F8. Текст перевода ещё не готов."};
    if(!at1_texture_labels::checkpoint_identity(profile.labels))return {"label profile unavailable", "F5/F8. Подписи перевода недоступны."};
    return {};
}

enum class TimelineOperation { state, elf, boot };

const char *timeline_admission_error(TimelineOperation operation) {
    const bool state = operation == TimelineOperation::state;
    const bool elf = operation == TimelineOperation::elf;
    const bool warm = state || elf || boot_started;
    const bool labels = state ? native_labels_cold_boot() :
        (elf && at1_texture_labels::state_requires_cold_boot()) ||
        (boot_started && native_labels_cold_boot());
    if (labels) return "native labels require process cold boot; memory cards unchanged";
    if (warm && at1_fastboot::session().state_requires_cold_boot())
        return "title-opening skip requires process cold boot; memory cards unchanged";
    if (warm && (at1_text::state_requires_cold_boot() || at1_widescreen::session().enabled()))
        return "native text/projection state requires process cold boot; memory cards unchanged";
    return nullptr;
}

// Only admitted transitions reach this boundary. A later partial restore and
// its rollback each retire a host generation; guest time never identifies it.
void retire_native_timeline(bool replacing_elf) {
    at1_backdrop_source::retire_capture();
    at1_archive_io::reset();
    at1_movie_read_source::reset();
    at1_movie_file::reset();
    at1_game_cadence::reset();
    projected_strip::reset();
    dynamic_blend::active.clear();
    ::at1::field_grid::collision_owner().reset();
    at1_field_rooms::rooms.clear();
    at1_room_objects_source::retire_timeline();
    at1_battle_targets::encounter.clear();
    at1_battle_initiative::encounter.clear();
    at1_effect_graph_cut::cancel();
    at1_actor_projection::reset();
    at1_hse_timeline::reset();
    at1_model_collection::reset();
    at1_scene_lists::stage_environment::reset_source();
    at1_event_vm::reset();
    iop::spu2::reset_cinematic_audio();
    at1_mono_audio::reset();
    at1_sequence_source::reset();
    if (replacing_elf) at1_card_service::reset();
    if (replacing_elf) at1_scene_registry::actors.clear();
    renderer::advance_world_epoch();
    // ELF and state loads may replace RAM without going through guest stores.
    source_memory_revision::replace_ram(ram_identity());
    if (replacing_elf) at1_display_source::owner.reset();
    if (replacing_elf) hip_textures::reset();
    hip_scene::reset_source(replacing_elf);
    at1_geometry::world_resources.clear();
    if (const auto retire=at1_geometry::world_retire.load(std::memory_order_acquire))
        retire(0,UINT32_MAX);
    at1_native_effect_assets::session().reset();
    iop::spu2::output_discontinuity();
}

struct MachineCheckpoint {
    const WideQuickProfile *profile;
    std::string_view *read_failure;
    MachineCheckpoint(const WideQuickProfile *wide=nullptr, std::string_view *failure=nullptr)
        : profile(wide), read_failure(failure) {}
    const char *magic() const { return profile ? "AT1WQR01" : "PS2STATE"; }
    static state::MemorySeed memory_seed() {
        // Only arm_installed_restart binds this immutable, digest-checked SLPS.
        // Standalone machines have no initializer and use a zero baseline.
        if (!installed_restart.image) return {};
        return {RetailElf::guest_base, std::span<const std::uint8_t>(*installed_restart.image)
            .subspan(RetailElf::file_offset, RetailElf::initialized_size)};
    }
    void resources(state::Stream &s, bool restore) const {
        s.use_memory_pages();
        if (profile) {
            auto saved = *profile;
            s.fields(saved.text, saved.labels);
            if (saved != *profile) throw std::runtime_error("quick save uses a different translation, font or label catalog");
        } else if (const auto *error = timeline_admission_error(TimelineOperation::state)) {
            throw std::runtime_error(error);
        }
        // Validate package identity before replacing the running timeline.
        if (restore && s.loading()) retire_native_timeline(false);
        at1_native_resources::session().state(s, restore);
    }
    // Machine checkpoints carry original strings, not the current pack. The
    // EE owner is paused here; restore even if the state writer throws.
    bool resume_help=false;
    ~MachineCheckpoint() { if(resume_help)installed_restart.show_help(true); }
    void before_memory(bool loading) {
        at1_scene_capture::retire_for_guest_reset(loading);
        if(!loading && !installed_restart.help.empty()) {
            resume_help=true;
            installed_restart.show_help(false);
        }
        if (loading) {
            reset_native_input();
            // The native route admits only post-opening play. Never rearm a
            // consumed automatic skip or inherit a mid-movie request.
            if (!profile) at1_fastboot::session().cancel();
        }
    }
    static void restored() { installed_restart.show_help(true); }
    static void restored_clock() {
        // Use restored time only to open the next wide frame. Each restore
        // (including rollback) issues a fresh generation for pointer ACKs.
        at1_desktop_pointer::session().reset_timeline(renderer::reset_source_timeline(g_frames + 1));
    }
    static void before_vif() {
        // Publish EE work before serializing source state. The ordered render
        // state command below separately waits for the render owner and GPU.
        publish_render_work();
    }
    static void before_ipu(state::Stream &s) {
        hip_scene::source_state(s);
        at1_model_collection::source_state(s);
        at1_game_cadence::source_state(s);
        at1_event_vm::state(s);
        at1_actor_projection::source_state(s);
        at1_display_source::state(s);
        hip_textures::source_state(s);
    }
    static void graphics(state::Stream &s) {
        projected_strip::state(s);
        dynamic_blend::state(s);
        kernel::validate_projected_strips();
        kernel::validate_dynamic_blends();
        renderer::state(s,&at1_tim2_transfer::publications());
        graphics_sync::state(s);
    }
    static void after_iop(state::Stream &s) {
        iop::spu2::cinematic_audio_state(s);
        at1_mono_audio::source_state(s);
        at1_sequence_source::source_state(s);
    }
    void trailing(state::Stream &s) const {
        at1_archive_io::source_state(s);
        at1_card_service::state(s);
        at1_movie_file::source_state(s);
        at1_movie_read_source::state(s);
        at1_room_objects_source::state(s);
        at1_scene_registry::actors.state(s);
        at1_field_rooms::source_state(s);
        at1_scene_lists::stage_environment::source_state(s);
        at1_battle_targets::encounter.state(s, ld32(at1_battle_targets::battle_pointer));
        at1_battle_initiative::encounter.state(s, ld32(at1_battle_initiative::battle_pointer));
        if (profile) {
            if (!wide_play_picture()) {
                // Existing field and map files keep their exact layout. Only a
                // menu carries this proof, independently checked against RAM.
                at1_desktop_pointer::Coordinator::MenuCheckpoint menu;
                if (s.saving() && !wide_menu_picture(menu,false))
                    throw std::runtime_error("invalid widescreen quick-save scene");
                s.tag("ru-menu");
                s.fields(menu.root,menu.items);
                if (s.loading() && !wide_menu_picture(menu,true))
                    throw std::runtime_error("invalid widescreen quick-save menu");
            }
            at1_text::checkpoint_state(s);
        }
    }
};

// Only preflight has a Reader. The shared Stream implementation remains the
// authority for admission, writing, full restore and rollback.
void checkpoint_prefix(state::Reader &, const MachineCheckpoint &, bool);
} // namespace

#include "ee/checkpoint.inl"

namespace {
void checkpoint_prefix(state::Reader &s, const MachineCheckpoint &layout, bool restore) {
    auto header = s;
    try {
        checkpoint_prefix<MachineCheckpoint>(s, layout, restore);
    } catch (const std::runtime_error &) {
        // Diagnose only a complete version after the expected magic, never
        // mislabel a wrong profile, corrupt section or missing resource.
        header.tag(layout.magic());
        std::uint32_t version{};
        header.pod(version);
        if (version == state::current_version) throw;

        // Before v71 the input latched between VBlank and the game's poll
        // was absent. Neutral controls cannot reconstruct that tick.
        std::string message = std::string(layout.magic()) + " v" + std::to_string(version) +
            " is incompatible; expected v" + std::to_string(state::current_version) +
            ". Load an in-game save from the memory card.";
        if (layout.read_failure) {
            // QuickNotice borrows static text. Bound the table to previous
            // formats; unknown future IDs use the full English diagnostic.
            static const auto previous = [] {
                std::array<std::string, state::current_version> text;
                for (std::size_t i = 0; i < text.size(); ++i)
                    text[i] = "Снимок v" + std::to_string(i) + " несовместим с v" + std::to_string(state::current_version) +
                              ". Загрузите игру с карты памяти.";
                return text;
            }();
            *layout.read_failure = version < previous.size() ? std::string_view(previous[version]) : std::string_view{};
        } else {
            message += " If needed, open this snapshot in its original build and save in-game first.";
        }
        throw std::runtime_error(message);
    }
}
} // namespace

#include "quick_controls.inl"

namespace {
struct Boot {
    bool replacing{};

    bool admit_image() const {
        if (replacing) return true;
        if (const auto *error = timeline_admission_error(TimelineOperation::elf)) {
            std::fprintf(stderr, "[elf] cannot reload: %s\n", error);
            return false;
        }
        return true;
    }
    void prepare_image(std::span<const ee::Region> segments) const {
        reset_native_input();
        at1_scene_capture::retire_for_guest_reset();
        at1_desktop_pointer::session().cancel();
        if (at1_fastboot::session().phase() != at1_fastboot::Phase::disabled)
            at1_fastboot::session().cancel();
        // The validated overlay owns these bytes. Only the surviving ranges
        // can require a capture from the retiring graphics timeline.
        if (replacing) ram_overwrite(0, kRamSize);
        else for (const auto &segment : segments)
            if (!segment.scratch) ram_overwrite(segment.at, segment.extent());
        retire_native_timeline(true);
        if (replacing) {
            fill_ram(0, 0, kRamSize);
            std::memset(g_spr, 0, kScratchpadSize);
        }
    }
    static void retire_heap() { at1_text::retire_replaced_heap(); }
    void prepare() const {
        // The native host already mounted and checked its layout before loading
        // the ELF. Keep those exact component handles through guest boot.
        if (!g_options.game_data_dir.empty() && !disc::is_open())
            throw std::runtime_error("native component data was not mounted before boot");
        if (!replacing) {
            if (const auto *error = timeline_admission_error(TimelineOperation::boot))
                throw std::runtime_error(error);
        }
        if (boot_started) {
            at1_desktop_pointer::session().cancel();
            at1_fastboot::session().cancel();
        }
        reset_native_input();
        if (!replacing) retire_native_timeline(true);
        at1_encounter_gauge::field_resources.store(at1_archive_io::warm_battle_resources,std::memory_order_release);
        boot_started = true;
        at1_native_resources::session().reset();
    }
    void before_kernel() const {
        if (replacing) kernel::retire_replaced_heap();
    }
    static void started() {
        installed_restart.show_help(true);
        // Publish the same nonzero timeline to the visual clock, wide
        // frame owner and pointer receipts before the first VBlank.
        at1_desktop_pointer::session().reset_timeline(renderer::reset_source_timeline(g_frames + 1));
    }
};

// The AOT program is linked for this placement. Headers, symbol tables and
// disc padding remain file data, not a second source of execution policy.
ee::Region initial_region(const RetailElf &retail) {
    return {RetailElf::guest_base, retail.initialized(), RetailElf::memory_size, false};
}
ee::Program linked_program(const ee::Region &region) {
    return {RetailElf::entry_point, {&region, 1}};
}
} // namespace

bool load_installed_program(const RetailElf &retail, std::uint32_t &entry) {
    const auto region = initial_region(retail);
    return !region.initial.empty() && install_program(linked_program(region), entry, Boot{});
}

bool arm_installed_restart(const RetailElf &retail, const std::string &program) {
    // The host can arm once, after authenticating the ELF it actually loaded,
    // before guest execution. Normal load_elf/load_state keep their admission.
    if (boot_started || installed_restart.entry) return false;
    auto image = disc::program_image();
    if (!image || retail.bytes().empty() || retail.bytes().data() != image->data()) return false;
    const auto entry = disc::find(program);
    if (!entry || entry->directory || !entry->component || entry->size != image->size()) return false;
    std::vector<at1_ui_text::CrystalHelp> help;
    if(os::env("PS2_PLAYER_MANIFEST_OWNS_PACKS")=="1") {
        try {
            help=at1_ui_text::load_crystal_help(os::path(os::env("PS2_AT1_CRYSTAL_HELP")),retail);
        } catch(const std::exception &error) {
            std::fprintf(stderr,"[at1-text] crystal_help: %s\n",error.what());
            return false;
        }
    }
    installed_restart = {std::move(image), initial_region(retail), program, entry, std::move(help)};
    return true;
}

bool request_installed_restart(std::uint32_t path, std::uint32_t argc) {
    if (argc || !installed_restart.entry || g_restart_pending ||
        installed_restart.entry->mount != disc::mount_revision())
        return false;
    const auto base = physical(path);
    if (!base || base >= kRamSize) return false;
    std::string name;
    for (unsigned i = 0; i < 128 && base + i < kRamSize; ++i) {
        const auto ch = ld8(base + i);
        if (!ch) {
            // Resolve through the mounted catalogue, never the host filesystem.
            const auto target = disc::find(name);
            if (!target || target->directory || target->mount != installed_restart.entry->mount ||
                target->component != installed_restart.entry->component) return false;
            g_restart_pending = true;
            return true;
        }
        name.push_back(static_cast<char>(ch));
    }
    return false;
}

static void restart_installed_machine() {
    g_restart_pending = false;
    if (installed_restart.entry->mount != disc::mount_revision() ||
        installed_restart.image != disc::program_image())
        throw std::runtime_error("installed restart lost its authenticated source");
    replace_process(linked_program(installed_restart.initial), {installed_restart.program}, Boot{true});
}

namespace {
struct MachineHooks {
    static bool restart() {
        if (!g_restart_pending) return false;
        restart_installed_machine();
        return true;
    }
    static bool parked(Cpu &c) {
        return c.pc == at1_game_cadence::wait_resume && (g_state_request || advance_cadence_wait(c));
    }
    static void before_dispatch(Cpu &c) {
        if (at1_effect_graph_cut::pending())
            at1_effect_graph_cut::before_dispatch(c, kernel::current_thread(), kernel::in_handler());
    }
    static void after_dispatch(Cpu &c) {
        if (at1_effect_graph_cut::pending())
            at1_effect_graph_cut::after_dispatch(c, kernel::current_thread(), kernel::in_handler());
    }
    static void report_render() { if (!renderer::queue::active()) report_render_statistics(); }
    static void cancel() {
        at1_effect_graph_cut::cancel();
        if (native_labels_cold_boot()) {
            const auto captions = at1_texture_labels::counters();
            std::fprintf(stderr, "[at1-labels] summary loaded=%llu matched=%llu submitted=%llu refused=%llu layout_refused=%llu\n",
                static_cast<unsigned long long>(captions.loaded), static_cast<unsigned long long>(captions.matched),
                static_cast<unsigned long long>(captions.submitted), static_cast<unsigned long long>(captions.refused),
                static_cast<unsigned long long>(captions.layout_refused));
        }
    }
};
} // namespace

#include "ee/lifecycle.inl"
#include "ee/presentation.inl"

void publish_render_work() { renderer::queue::render().flush(); }

Rendered render_pending(bool surface, double budget_ms, SceneRequest request) {
    enter_render_thread();
    core_sample(Who::Render);
    return renderer::render_pending(surface, capture_picture, budget_ms, request);
}

bool wait_render_deadline(std::chrono::steady_clock::time_point deadline,
                          std::uint32_t observed_wake, bool held_marker) {
    return renderer::queue::render().wait_for_deadline(deadline,observed_wake,held_marker);
}

// All button producers use the same ordered timeline. Analog/connection values
// remain frame-latched alongside it; native consumers can inspect both edges.
void submit_native_input(at1::input::Event event) {
    std::lock_guard<std::mutex> hold(g_pad_lock);
    if (g_input_replaying || (event.action==at1::input::Action::skip_movie &&
        (event.source!=at1::input::Source::desktop || event.port!=0))) return;
    g_input_events.submit(event);
}
void revoke_native_input(at1::input::Source source, int port) {
    if(port<0 || port>1) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    if (g_input_replaying) return;
    g_input_events.revoke(source,unsigned(port));
    if(source==at1::input::Source::desktop && port==0)
        g_input_events.take_press(at1::input::Action::skip_movie, 0);
}
void resample_native_buttons(std::uint32_t desktop, std::uint32_t navigation,
                             const std::array<std::uint32_t, 2> &controllers) {
    // The flag skips the lock on ordinary polls. The timeline and the
    // decision to accept a sample are protected by the same mailbox lock.
    if (!g_resample_buttons.load(std::memory_order_relaxed)) return;
    std::lock_guard hold(g_pad_lock);
    g_resample_buttons.store(false, std::memory_order_relaxed);
    if (g_input_replaying) return;
    using at1::input::Source;
    const auto sync = [](Source source, unsigned port, std::uint32_t levels) {
        // Only pad levels survive. Never synthesize pointer clicks or movie skips.
        constexpr auto mask = at1::input::native_actions(UINT16_MAX);
        const auto other = g_input_events.held(source, port) & ~mask;
        g_input_events.replace(source, port, other | (levels & mask));
    };
    sync(Source::desktop, 0, desktop);
    sync(Source::navigation, 0, navigation);
    for (unsigned port = 0; port < controllers.size(); ++port)
        sync(Source::controller, port, controllers[port]);
}
void reset_native_input() {
    std::lock_guard<std::mutex> hold(g_pad_lock);
    clear_native_input_locked();
}
bool native_input_replaying() {
    std::lock_guard<std::mutex> hold(g_pad_lock);
    return g_input_replaying;
}
at1::input::Frame native_input_frame() {
    std::lock_guard<std::mutex> hold(g_pad_lock);
    return g_input_events.current();
}
bool take_native_movie_skip() {
    std::lock_guard<std::mutex> hold(g_pad_lock);
    return !g_input_replaying && g_input_events.take_press(at1::input::Action::skip_movie, 0);
}
// Explicit state-based automation is adapted to edges at its producer boundary.

void set_pad_buttons(std::uint16_t pressed, int pad) {
    if (pad < 0 || pad > 1) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    if (g_input_replaying) return;
    g_input_events.replace(at1::input::Source::automation,unsigned(pad),at1::input::native_actions(pressed));
}
void publish_pad(int port, const PadSample &sample) {
    if (port < 0 || port > 1) return;
    std::lock_guard hold(g_pad_lock);
    const auto &current = g_pad_in[port];
    // Replay owns the values, but physical disconnects must survive its end.
    auto next = g_input_replaying ? current : sample;
    next.connected = sample.connected;
    next.buttons = current.buttons; // only the ordered timeline writes these at latch
    if (!g_input_replaying && current.connected && !next.connected)
        g_input_events.revoke(at1::input::Source::controller, unsigned(port));
    publish_pad_locked(port, next);
}
// For tests without a running emulation (host/pad_test.cpp): take over the host's pad state now, as the next frame boundary would.
std::uint16_t pad_rumble(int pad) { return at1_native_controller::rumble(pad); }

} // namespace ps2
