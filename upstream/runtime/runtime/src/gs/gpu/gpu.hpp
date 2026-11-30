#pragma once
#include "at1_dialogue_scene.hpp"

#include "../gs.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include "at1_camera_projection.hpp"
#include "at1_scene_source.hpp"
#include <span>
#include <vector>
#include "at1_native_ui.hpp"
#include "at1_window_ui.hpp"
#include "at1_title_backdrop.hpp"
#include "../../../../engine/include/at1/scene_motion.hpp"

namespace at1::hd { struct Image; }
namespace ps2::at1_tim2_transfer { struct SourceIdentity; struct Upload; }
namespace at1::display_resources { struct Turn; struct CaptureTile; }
namespace ps2::state { class Stream; }
namespace at1::effect_author { struct Group; }
namespace at1::battle_numbers { struct Draw; }

namespace ps2::gs::gpu {

enum class Mode { off, primary };

struct DisplaySource {
    std::uint32_t fbp, fbw, psm, dbx, dby, width, height;
    bool halved;
    DisplayOverlay overlay;
    bool movie_observed = false;
    bool gs_scanout = false; // actual GS display circuit, not an offscreen/synthetic source
    std::uint64_t native_color{};
};

struct SurfaceTarget {
    enum Kind { X11, Wayland, Win32, Metal } kind;
    void *display;
    std::uint64_t window;
    void *surface;
    std::uint32_t width, height;
};

extern Mode g_current_mode;  // set by init(); read through mode() on every shape, so it is not a call
inline Mode mode() { return g_current_mode; }
bool init(Mode m, const SurfaceTarget *target = nullptr);
void draw(const State &s, const Vertex *v, int count);
// Direct, ordered source object: transforms/camera never rebuild local vertices.
void draw_world_geometry(const State &,const scene_source::WorldDraw &);
void retire_world_geometry(std::uint32_t begin,std::uint32_t bytes);
void prepare_world_geometry(const scene_source::WorldMeshResource &);
void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &);
bool resolve_world_uv(std::span<const std::shared_ptr<scene_source::WorldUvValue>>,
                      std::span<std::array<std::uint32_t,2>>);
// Caller proves the authored RGB bytes and exact position of this sprite in
// the original stream. False means the caller must draw the original sprite.
bool draw_authored_rgb24_band(const State &,const Vertex *,std::span<const std::uint8_t> rgb,bool owning_cell=false);
bool prepare_title(const State &, const at1_title_backdrop::Plan &);
inline bool title_pending = false; // owned by the GS render thread
bool draw_title_sprite(const State &, const Vertex *, int);
// Only the fully validated, immutable title GIF replay may consume this.
void consume_title_sprite(const State &, const Vertex *);
bool can_draw_fmv();
void draw_fmv(const State &, const Vertex (&)[2], std::shared_ptr<const ::at1::hd::Image>,
              bool native_presentation);
void reset_title();
// Append an already authored group to this native scene position. This
// returns staging success, not permission to replace calls to the old author.
bool draw_authored_scene(const ::at1::effect_author::Group &);
// A cut that reads scene depth must bind the original FRAME/ZBUF owner.
bool draw_authored_scene_for_target(const ::at1::effect_author::Group &,std::uint64_t frame,std::uint64_t zbuf);
// Render owner: atomic admission, owned canvas copy, ordered framebuffer write.
bool dialogue_scope(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket);
bool draw_native_ui(const State &, const at1::native_ui::Canvas &, const char **reason = nullptr);
bool draw_battle_numbers(const State &, const at1::battle_numbers::Draw &, const char **reason = nullptr);
// Render owner: owned full-window layer, sealed only with its exact source frame.
bool draw_window_ui(const at1::window_ui::Canvas &, const char **reason = nullptr);
bool prepend_authored_hud(const at1::window_ui::Canvas &);
void image_begin(const State &s);
void image_source(const at1_tim2_transfer::SourceIdentity &);
void publish_image(const at1_tim2_transfer::Upload &);
void retire_images(std::uint64_t object);
void publish_display(const ::at1::display_resources::Turn &);
void restore_display(const ::at1::display_resources::Turn *);
bool capture_tile(const ::at1::display_resources::CaptureTile &,std::span<std::uint8_t,768>);
bool select_palette(const scene_source::PaletteSource &);
void image_state(ps2::state::Stream &);
void surface_state(ps2::state::Stream &);
void image_data(const std::uint8_t *data, std::size_t bytes);
// The complete, source-certified CT24 image may enter the existing upload cache
// on its first use. Destination writes still happen on every invocation.
void image_data_resident(const std::uint8_t *data, std::size_t bytes);
// Render-owner admission for a complete checked scratch upload. A refusal
// does not write RGB and leaves original host-to-local replay available.
inline bool (*upload_authored_rgb24_scratch)(std::uint32_t block, std::span<const std::uint8_t> rgb){};
void local_copy(const State &s);
void load_clut(std::uint64_t tex0, std::uint64_t texclut);
void flush();
void texflush();
void wait_idle();
void download(std::uint8_t *memory, std::uint32_t offset = 0, std::uint32_t bytes = kMemorySize);
bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial);
bool finish_download(std::uint32_t serial);
// Render owner only. Hard reset/load cancel the existing ticket; soft reset
// invalidates reuse but preserves an already admitted transfer snapshot.
void reset_downloads(bool cancel_pending);
void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut);
void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut);
bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool attach_surface(const SurfaceTarget &target);
void resize_surface(std::uint32_t width, std::uint32_t height);
const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency);
bool has_surface();
void advance_blank_source(::at1::camera::AspectRatio next_aspect);
// The bool remains "handled by GPU", not "shown" (an acquire can be dropped).
// Nonzero frame: acknowledge the exact submitted snapshot after native present.
// aspect_override: -1 uses the host preference, 0 uses the original media
// chart, 1 selects the source's native world chart.
// ee_time_ns is stamped on the EE at the exact queued source edge; -1 means absent.
bool present(const DisplaySource &src, std::uint64_t source = 0, int aspect_override = -1,
             std::optional<::at1::camera::AspectRatio> next_scene_aspect = {}, std::int64_t ee_time_ns = -1);
// Render owner only. An open deadline can present with the source submission;
// otherwise ingest and let the independent host deadline pump the retained one.
void set_scheduled_presentation(bool enabled, void (*wake_render)() = nullptr);
void set_scheduled_surface_visible(bool visible);
// Render owner: an unreleased successor would replace one eligible, exact
// unsubmitted predecessor. No submission, timing or capture-policy change.
bool pending_source_precedes(std::uint64_t next_source,bool *exact_original=nullptr);
// Leave a successor marker queued while the due source owns the next worker turn.
bool hold_for_canonical_present();
std::size_t pending_world_draws();
bool scheduled_picture_available();
// With an available retained picture, can a busy source queue defer its repeat?
bool scheduled_picture_needs_present();
bool scheduled_repeat_due(); // identical pixels only; first attempts/redraws do not wait
enum class PictureAdmission { no_work, deferred, pending, completed, rejected };
using PresentationClock = std::chrono::steady_clock;
struct PreparedOriginal {
    std::uint64_t token{};
    PresentationClock::time_point deadline{};
};
PreparedOriginal prepared_original(); // oldest retained exact source, before its admission opens
struct ScheduledMotionPair {
    std::uint64_t before{}, after{};
    PresentationClock::time_point before_deadline{}, after_deadline{}, shown{};
    PresentationClock::time_point midpoint{}, midpoint_expires{}; // fixed pair-local host turn
    std::array<PresentationClock::time_point,::at1::scene_motion::max_held_sources> held_deadlines{};
    explicit operator bool() const noexcept { return before && after; }
};
struct ScheduledMotionSlot {
    std::uint64_t before{}, after{};
    PresentationClock::time_point deadline{}, expires{};
    unsigned hz{}, ordinal{};
};
ScheduledMotionPair scheduled_motion_pair();
void prepare_nominal_motion(const ScheduledMotionSlot &slot); // optional draw preparation; never acquires or presents
bool pending_midpoint_turn(); // nonblocking render-queue handoff to the host pump
PresentationClock::time_point scheduled_source_deadline();
PictureAdmission present_scheduled_picture(bool allow_idle_repeat, bool redraw);
PictureAdmission present_scheduled_picture(bool allow_idle_repeat, bool redraw,
                                            const ScheduledMotionSlot *motion);
void finish_motion_output();
// Render owner: an explicitly requested source is held for its next normal
// capped present (at most two seconds). Pump host events/presentation before
// consuming more GS messages; normal gameplay never takes this barrier.
bool capture_source_pending();
void suspend_presentation(); // drain completion, retire an unseen token; keep pixels for restore
void reset_presentation();   // drain completion, invalidate source/field history
bool present_again();
double busy_ms();
void stats();

}
