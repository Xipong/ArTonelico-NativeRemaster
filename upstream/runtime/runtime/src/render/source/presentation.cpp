#include "picture.hpp"
#include "at1_field_camera.hpp"
#include "at1_widescreen.hpp"
#include "at1_world_map_timing.hpp"
#include "../at1_fmv_subtitle_source.hpp"
#include "../../../../host/presentation.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/native_pointer.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include <cstdio>
#include <stdexcept>
#include <string>

namespace ps2::renderer {
using namespace source;

static std::uint32_t last_source_frame;
static constexpr unsigned kAuthoredMapSource=16u;

namespace at1_fmv {
const subtitles::Movie *active_subtitles(unsigned record, unsigned picture, unsigned rate) noexcept {
    return subtitle_source().find(record,picture,rate);
}
void prepare_subtitle_source() noexcept {
    try {
        subtitle_source().prepare(os::env("PS2_PLAYER_MANIFEST_OWNS_PACKS") == "1"
            ? os::env("PS2_AT1_MOVIE_SUBTITLES") : std::string{});
    } catch (const std::exception &) {
        subtitle_source().prepare({});
    }
}
}

namespace {
// EE only. Guest clocks are serialized; this host generation never is.
struct SourceAspectTimeline {
    std::uint64_t sealed_frame{};
    std::uint32_t queued_aspect{}; // 0 inherit, 1 original media, 2 native world
    std::uint32_t generation{};
} g_source_aspect;
}

std::uint32_t reset_source_timeline(std::uint64_t next_frame) {
    if (g_source_aspect.generation == UINT32_MAX)
        throw std::runtime_error("native presentation timeline exhausted");
    queue::render().observe_scene();
    auto &wide = at1_widescreen::session();
    if (wide.enabled() && (!next_frame || next_frame == UINT64_MAX))
        throw std::runtime_error("invalid native presentation timeline start");
    wide.reset_presentation_timeline();
    at1::hud_source::roster_writer={};
    if (wide.enabled() && !wide.begin_frame(next_frame))
        throw std::runtime_error("invalid native presentation timeline start");
    host_presentation::source_stamp={}; // A restored frame can reuse the previous timeline's token.
    g_source_aspect.sealed_frame=0;
    g_source_aspect.queued_aspect=0;
    scene_source::visual_epoch=++g_source_aspect.generation;
    return g_source_aspect.generation;
}

static std::uint32_t submit_source_aspect(std::uint64_t frame,BattleReceipt &battle) {
    auto &sealed_frame = g_source_aspect.sealed_frame;
    auto &queued_aspect = g_source_aspect.queued_aspect;
    auto &wide = at1_widescreen::session();
    if (wide.enabled() && frame > sealed_frame) {
        const auto stamp = wide.finish_frame(frame);
        const auto before = queued_aspect;
        if (stamp.frame_id != frame) {
            queued_aspect = 1;
            std::fprintf(stderr, "[at1-wide-frame] missing content stamp frame=%llu\n", static_cast<unsigned long long>(frame));
        } else if (stamp.aspect == at1_widescreen::DisplayAspect::native_4_3) queued_aspect = 1;
        else if (stamp.aspect == at1_widescreen::DisplayAspect::hor_plus_16_9) {
            // A repeated FMV framebuffer does not become wide just because no
            // new movie strip was submitted this refresh. Switch on positively
            // observed UI/scene producers in this exact source frame. Camera
            // observations are read-only; no patched matrix or global counter
            // participates in presentation ownership.
            if (queued_aspect != 1 || stamp.ui_vertices || stamp.scene_observations) queued_aspect = 2;
        } else if (stamp.aspect == at1_widescreen::DisplayAspect::unsupported_mixed) {
            queued_aspect = 1;
            std::fprintf(stderr, "[at1-wide-frame] unsupported_mixed frame=%llu\n", static_cast<unsigned long long>(frame));
        } else {
            queued_aspect = 1;
            std::fprintf(stderr, "[at1-wide-frame] missing content stamp frame=%llu\n", static_cast<unsigned long long>(frame));
        }
        if (before != queued_aspect)
            std::fprintf(stderr, "[at1-wide-frame] frame=%llu chart=%s ui=%llu movie_strips=%llu scene_observations=%llu\n",
                static_cast<unsigned long long>(frame), queued_aspect == 1 ? "original" : "world",
                static_cast<unsigned long long>(stamp.ui_vertices), static_cast<unsigned long long>(stamp.movie_draws),
                static_cast<unsigned long long>(stamp.scene_observations));
        sealed_frame = frame;
        if (!wide.begin_frame(frame + 1)) throw std::runtime_error("invalid next native presentation frame");
    }
    // Admission is source-scoped and confirms ONLY in the matching selector.
    // Unsupported renderer/UI-coordinate modes never publish guessed hitboxes.
    // Requested widescreen alone is insufficient: movie/mixed/missing stamps
    // may queue a 4:3 surface while the host normalizes clicks for 16:9.
    const bool pointer_viewport_matches = native_pointer_viewport_matches(
        g_options.widescreen, wide.enabled(), queued_aspect);
    battle=native_pointer_submitted(frame,pointer_viewport_matches,1);
    return queued_aspect;
}

} // namespace ps2::renderer

namespace ps2 {

std::uint32_t picture_frame() { return renderer::last_source_frame; }

void post_present() {
    using namespace renderer;
    using namespace renderer::source;
    const auto frame = frame_count();
    BattleReceipt battle;
    const auto queued_aspect = submit_source_aspect(frame,battle);
    const auto content = at1_widescreen::session().take_source_content();
    const auto &stamp=host_presentation::source_stamp;
    // Cross-clock observation can reject a preempted SDL sample. Bind the
    // scene to its actual publication in that case, never to the GPU drain
    // or to a zero edge that VisualClock would ignore.
    using Clock=host_presentation::Clock;
    const bool paced=stamp.token==frame && stamp.period>Clock::duration::zero();
    const auto host=paced && stamp.deadline!=Clock::time_point{} ? stamp.deadline : Clock::now();
    const auto period=paced ? stamp.period : std::chrono::nanoseconds(1'000'000'000/(g_options.pal ? 50 : 60));
    const scene_source::Frame source{static_cast<std::uint32_t>(frame),g_source_aspect.generation,
        scene_source::source_time_ns(ps2::now(),kEeClock),
        std::chrono::duration_cast<std::chrono::nanoseconds>(host.time_since_epoch()).count(),
        std::chrono::duration_cast<std::chrono::nanoseconds>(period).count()};
    QueuedPicture picture{source,display_picture(),::at1::camera::latch_aspect(),field_camera::seal_visual_cameras(source.time_ns,source.period_ns),
                          at1::hud_source::seal_roster(frame),session_timing::session.ready(source.token, source.epoch),std::move(battle)};
    picture.cameras.field_camera=picture.hud.field_camera;
    if(scene_trace::journal && scene_trace::journal->includes(source.token)) {
        scene_trace::ee(source.epoch,source.token,scene_trace::Stage::sealed,
            {scene_trace::ns(source.time_ns),scene_trace::ns(source.host_time_ns),scene_trace::ns(source.period_ns),
             picture.scanout.native_color,picture.cameras.count});
        for(const auto &binding:picture.cameras.view())
            scene_trace::ee(source.epoch,source.token,scene_trace::Stage::sealed_camera,
                {scene_trace::ns(binding.curve->end_time_ns())},&binding.curve->endpoint());
    }
    {
        const tail_trace::Scope enqueue("ee-present-enqueue", frame);
        const hitch_history::Scope publish("source-enqueue", "ee", frame, source.token, queued_aspect);
        const auto flags = queued_aspect | (content.movie_packet ? 4u : 0u) | (content.projected_scene ? 8u : 0u) |
            (world_map_timing::active() ? kAuthoredMapSource : 0u);
        auto &ring=queue::render();
        ring.seal(std::make_unique<SealedPicture>(std::move(picture), flags));
        observed_work_end=ring.producer_work_end();
    }
    session_timing::session.published(source.token, source.epoch);
    hitch_history::observe(hitch_history::Counter::source_publish, source.token);
}

} // namespace ps2

namespace ps2::renderer::source {
gpu::SourceProgress consume_picture(const queue::Header &h, bool surface, const std::function<void(const DisplayPicture &)> &on_present, SourceDeadline deadline,bool superseded) {
    auto source_progress = gpu::SourceProgress::complete;
    tail_trace::source_frame = h.arg0;
    const tail_trace::Scope seal_trace("render-seal",h.arg0);
    auto *seal = static_cast<SealedPicture *>(queue::render().front_picture());
    if (!seal || seal->value.source.token != h.arg0)
        throw std::runtime_error("native source marker lost its owner");
    auto &picture = seal->value;
    const scene_trace::Scope source_scope(picture.source.token,picture.source.epoch);
    if(!picture.received) {
        scene_trace::graphics(scene_trace::Stage::source_received,
            {scene_trace::ns(picture.source.time_ns),picture.scanout.native_color,picture.cameras.count});
        const tail_trace::Scope prepare("render-seal-prepare",h.arg0);
        session_timing::session.received(picture.timing);
        motion_ingress::render.seal(picture.source.token);
        if (gpu_on() && (picture.hud.party.count || picture.hud.pointer)) {
            const auto aspect=h.arg1&3u;
            gpu::finish_source_hud(picture.hud,aspect ? aspect==2 : g_options.widescreen);
        }
        picture.received=true;
    }
    const bool scanout_available=surface && gpu::has_surface() && picture.scanout;
    if(superseded && scanout_available &&
       gpu::advance_unshown_source(picture.source,picture.next_scene_aspect)) {
        native_pointer_presented(native_pointer_source(picture.source.epoch,picture.source.token),false);
    } else if(scanout_available) {
        const auto &scan=picture.scanout;
        const gpu::DisplaySource src{scan.native_color,scan.width,scan.height,(h.arg1&4u)!=0,(h.arg1&8u)!=0,
                                     (h.arg1&kAuthoredMapSource)!=0,picture.hud.marker,picture.battle};
        const auto aspect=h.arg1&3u;
        source_progress=gpu::publish_source_until(src,picture.source,aspect==1 ? 0 : aspect==2 ? 1 : -1,
                                                  picture.next_scene_aspect,picture.cameras,picture.timing,deadline);
        if(source_progress!=gpu::SourceProgress::complete) return source_progress;
    } else {
        if(surface && gpu::has_surface())gpu::advance_blank_source(picture.next_scene_aspect);
        native_pointer_presented(native_pointer_source(picture.source.epoch,picture.source.token),false);
    }
    const auto scanout=picture.scanout;
    last_source_frame=h.arg0;
    queue::render().pop();
    if(!superseded && on_present)on_present(scanout);
    draw_trace::seal_source(h.arg0);
    last_draw_seal=h.arg0;
    return gpu::SourceProgress::complete;
}
}
