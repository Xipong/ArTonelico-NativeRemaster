#include "source/internal.hpp"
#include "at1_surface_source.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/at1_scene_trace.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace ps2::renderer {

std::uint64_t g_render_frame = 0;
namespace source { thread_local std::uint64_t last_draw_seal; }
using namespace source;

MaterialState g_state;
std::uint32_t g_setup_generation = 0;

static void init_for_window(const WindowTarget *target) {
    static bool built = false;
    if (built) return;
    if (!gpu::init(target))
        throw std::runtime_error("native GPU initialization failed; no alternate renderer is installed");
    install_consumers();
    built = true;
}

static void soft_reset() {
    state_only=false;
    g_state={};
    g_world_material_bindings={};g_second_material_context=false;
    g_native_display_render.reset();g_native_surface.reset();
    if(gpu_on())gpu::restore_display(nullptr);
    ++g_setup_generation;
}

static void render_reset() {
    init_for_window(nullptr);
    soft_reset();
    g_primitives=0;
}

void reset() {
    session_timing::session.clear_image();
    g_native_display_control.reset();
    ::at1::surface_resources::reset();
    at1_surface_source::clear();
    if (queue::active()) queue::render().post_boundary({queue::kReset, 0, 0});
    else render_reset();
}

void reset_source_surfaces() {
    session_timing::session.clear_image();
    g_native_display_control.reset();
    if(queue::active())queue::render().post_boundary({queue::kSoftReset, 0, 0});
    else soft_reset();
}

void vblank() {
    const auto frame=frame_count();
    motion_ingress::ee.turn(motion_ingress::range(),frame,"ee");
    queue::render().publish_vblank(static_cast<std::uint32_t>(frame));
}

struct ReportPicture {
    DisplayPicture picture;
    std::function<void(const DisplayPicture &)> read;
};

void request_report_picture(std::function<void(const DisplayPicture &)> read) {
    finish_field_placements();
    auto &ring=queue::render();
    ring.prepare_operand<ReportPicture>()={display_picture(),std::move(read)};
    ring.post_boundary({queue::kReportPicture,0,0});
}

struct ProfileBoundary {
    std::uint64_t first,frame,epoch;
};

static void measure_boundary(const ProfileBoundary &marker) {
    using Clock=std::chrono::steady_clock;
    static Clock::time_point start;
    static std::uint64_t epoch,start_frame;
    if(gpu_on())gpu::wait_idle();
    const auto now=Clock::now();
    if(marker.frame==marker.first) {
        start=now;
        epoch=marker.epoch;
        start_frame=marker.first;
    } else if(start!=Clock::time_point{} && epoch==marker.epoch && start_frame==marker.first) {
        const auto ms=std::chrono::duration<double,std::milli>(now-start).count();
        std::fprintf(stderr,"[time] frames %llu-%llu: %.2f ms per frame (render completion)\n",
            static_cast<unsigned long long>(marker.first),static_cast<unsigned long long>(marker.frame),
            ms/static_cast<double>(marker.frame-marker.first));
        start={};
    }
}

// Both totals have a single writer. Teardown reads them after the EE has
// finished publishing; the renderer may already have completed the end marker.
static std::atomic<std::uint64_t> profile_issued{},profile_completed{};
bool profile_report_pending() noexcept {
    return profile_issued.load(std::memory_order_acquire)>profile_completed.load(std::memory_order_acquire);
}
void profile_frame_boundary(std::uint64_t first,std::uint64_t frame) {
    const ProfileBoundary marker{first,frame,scene_source::world_epoch.load(std::memory_order_acquire)};
    finish_field_placements();
    queue::render().prepare_operand<ProfileBoundary>()=marker;
    queue::render().post_boundary({queue::kProfileBoundary,0,0});
    if(frame!=first)profile_issued.fetch_add(1,std::memory_order_release);
}

static Rendered consume_pending(bool surface,const std::function<void(const DisplayPicture &)> &on_present,
                                double budget_ms,SceneRequest request) {
    queue::role() = queue::Role::Render;
    if(gpu_on())gpu::service_capture_readbacks();
    // A diagnostic selected the exact retained source. Yield to the host's
    // ordinary deadline pump before later screen/display work can replace it.
    if (gpu_on() && gpu::capture_source_pending()) return Rendered::busy;
    queue::Header h;
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::duration_cast<SourceDeadline::duration>(
        std::chrono::duration<double,std::milli>(budget_ms));
    // PS2_HITCH_LOG=<ms>: per picture, how long the window thread worked on each kind of message (wall clock and its own CPU time), and any
    // single message that took longer than the limit (docs/hitches.md). The picture's lines are printed when it is handed to the screen.
    static std::array<double,queue::kTypeCount+1> busy{};
    static std::array<std::uint32_t,queue::kTypeCount+1> messages{};
    static std::uint32_t last_frame = 0;
    static double cpu_at_start = 0;
    const bool hitch_on = hitch::on();
    const bool hitch_history_on = hitch_history::enabled();
    // A request owns one immutable frontier across all budget and GPU retries.
    // Earlier publications are state transitions, not pictures to prepare.
    const auto intermediate=[&] { return queue::render().consumed_pictures()+1<request.through; };
    for (std::uint32_t n = 1; queue::render().peek(h); ++n) {
        // With no drawable, release superseded state up to the two live
        // banks. An unsealed synchronous reader stops at its own command.
        if(request.maintenance && (request.through ?
            queue::render().consumed_pictures()+2>=request.through : !queue::render().observation_pending()))
            return Rendered::idle;
        // One native item can consume the entire host slice. Check between
        // every complete FIFO message so the single display deadline stays
        // independent of source publication frequency.
        const auto now = n == 1 ? start : std::chrono::steady_clock::now();
        if (n > 1 && now>=deadline) return Rendered::busy;
        if(h.type==queue::kWorldScene && request.through && surface && !request.maintenance)
            select_scanout(h,request.through);
        unsigned delivered=1;
        bool presented = false;
        bool profile_end = false;
        auto delivery=Delivery::delivered;
        auto source_progress=gpu::SourceProgress::complete;
        hitch::Clock::time_point step_start{};
        double step_cpu = 0;
        if (hitch_on) {
            step_start = hitch::Clock::now();
            step_cpu = hitch::thread_cpu_ms();
            if (!cpu_at_start) cpu_at_start = step_cpu;
        }
        // Match an expensive queue item to the interval before the next seal.
        // The ID here is a queue-side hint, not a claim about the item author.
        const auto next_seal = h.type == queue::kPresent ? h.arg0 : tail_trace::source_frame + 1;
        const auto message_begin = tail_trace::includes(next_seal) ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
        const scene_trace::Scope scene_trace_scope(next_seal);
        const auto draw_frame=h.type==queue::kPresent ? h.arg0 : last_draw_seal+1;
        if (tail_trace::range().first) draw_trace::begin_source(draw_frame);
        const auto draw_capture=draw_trace::source_frame;
        const draw_trace::Current draw_scope(draw_capture);
        const bool trace_message = hitch_history_on && (h.type == queue::kScreenPrimitive || h.type == queue::kWorldScene || h.type == queue::kImageRetire ||
            h.type == queue::kRestoreDisplay || h.type == queue::kAuthoredScene ||
            h.type == queue::kNativeUi || h.type == queue::kPresent || h.type == queue::kState ||
            h.type == queue::kNativeCapture || h.type == queue::kReportPicture || h.type == queue::kVblank);
        const hitch_history::Scope message(trace_message ? "render-message" : nullptr, "graphics", next_seal, h.type, h.arg0,
                                          std::chrono::microseconds(250));
        switch (h.type) {
        case queue::kScreenPrimitive:
            consume_screen_primitive(h);
            break;
        case queue::kWorldScene:
            delivery=consume_world_geometry(h,deadline,request.through);
            break;
        case queue::kRestoreDisplay:
            apply_native_surface({{},h.arg0,{},{},false,true});
            break;
        case queue::kImageRetire: {
            const auto &batch=queue::render().front_operand<queue::ImageRetirements>();
            retire_image_bindings(std::span(batch.objects).first(batch.count));
            break;
        }
        case queue::kNativeCapture:
            source_progress=consume_native_capture(h,deadline);
            break;

        case queue::kWorldEpoch:
            consume_world_epoch();
            break;
        case queue::kWorldRetire: {
            delivered=consume_world_retire();
            break;
        }
        case queue::kAuthoredScene: {
            consume_authored_scene(h);
            break;
        }
        case queue::kReset: render_reset(); break;
        case queue::kSoftReset: soft_reset(); break;
        case queue::kVblank:
            tail_trace::source_frame = h.arg0;
            motion_ingress::render.turn(motion_ingress::range(),h.arg0,"render");
            g_render_frame=h.arg0;
            if(gpu_on())source_progress=gpu::flush_until(deadline,queue::render().vblank_intervals());
            break;
        case queue::kPresent: {
            const bool advance=intermediate();
            source_progress=consume_picture(h,surface,on_present,deadline,advance);
            presented=source_progress==gpu::SourceProgress::complete;
            break;
        }
        case queue::kState:
            serve_state(); break;
        case queue::kReportPicture: {
            auto request=std::move(queue::render().front_operand<ReportPicture>());
            request.read(request.picture);
            break;
        }
        case queue::kProfileBoundary: {
            const auto &marker=queue::render().front_operand<ProfileBoundary>();
            measure_boundary(marker);
            profile_end=marker.frame!=marker.first;
            break;
        }
        case queue::kNativeDialogue:
            gpu::dialogue_scope(static_cast<at1::dialogue_scene::Edge>(h.arg1),
                                queue::render().front_operand<at1::dialogue_scene::Ticket>());
            break;
        case queue::kNativeUi:
            consume_native_ui(h);
            break;
        default: break;
        }
        if (message_begin != tail_trace::Clock::time_point{}) {
            const auto end = tail_trace::Clock::now();
            if (end - message_begin >= std::chrono::milliseconds(2)) {
                tail_trace::event("render-message", next_seal, h.type, h.arg1, message_begin, end);
                if (h.type==queue::kWorldScene)
                    tail_trace::event("render-world-work",next_seal,h.arg1,0,message_begin,end);
            }
        }
        if (hitch_on) {
            const double ms = hitch::ms_since(step_start);
            const unsigned kind = std::min<unsigned>(h.type,queue::kTypeCount);
            busy[kind] += ms;
            messages[kind]+=delivered;
            if (h.type == queue::kVblank) last_frame = h.arg0;
            if (ms > hitch::threshold_ms()) {
                std::fprintf(stderr, "[hitch] window thread: one message of kind %u (arg0=%u arg1=%u) took %.1f ms (its CPU time %.1f ms), around frame %u\n",
                             h.type, h.arg0, h.arg1, ms, hitch::thread_cpu_ms() - step_cpu, last_frame);

            }
            if (presented) {
                double total = 0;
                for (const double b : busy) total += b;
                static std::FILE *const table = [] {  // PS2_HITCH_PICTURES=<file>: one line per picture
                    const std::string path = os::env("PS2_HITCH_PICTURES");
                    std::FILE *f = path.empty() ? nullptr : os::open(path.c_str(), "w");
                    if (f) std::fprintf(f, "frame gap_ms native_msgs native_ms other_ms source_seal_ms\n");
                    return f;
                }();
                if (table) {
                    static hitch::Clock::time_point last_picture = hitch::Clock::now();
                    const auto now = hitch::Clock::now();
                    const auto native_messages=messages[queue::kWorldScene]+messages[queue::kScreenPrimitive]+
                        messages[queue::kImageRetire]+messages[queue::kRestoreDisplay];
                    const auto native_ms=busy[queue::kWorldScene]+busy[queue::kScreenPrimitive]+
                        busy[queue::kImageRetire]+busy[queue::kRestoreDisplay];
                    std::fprintf(table, "%u %.2f %u %.2f %.2f %.2f\n", h.arg0,
                                 std::chrono::duration<double, std::milli>(now-last_picture).count(), native_messages,
                                 native_ms, total-native_ms-busy[queue::kPresent], busy[queue::kPresent]);
                    last_picture = now;
                }
                if (total > hitch::threshold_ms()) {
                    std::fprintf(stderr, "[hitch] window thread, picture after frame %u: %.1f ms busy (CPU %.1f ms):", last_frame, total, hitch::thread_cpu_ms() - cpu_at_start);
                    static const char *const names[] = {"reset", "soft-reset", "vblank", "present", "state", "native-ui", "authored-scene", "world-scene", "world-retire", "dialogue", "capture", "image-retire", "restore-display", "screen-primitive", "profile-boundary", "world-epoch", "report-picture", "other"};
                    static_assert(std::size(names)==queue::kTypeCount+1);
                    for (unsigned k = 0; k < messages.size(); ++k)
                        if (messages[k]) std::fprintf(stderr, " %s %u msgs %.1f ms;", names[k], messages[k], busy[k]);
                    std::fprintf(stderr, "\n");
                }
                busy.fill(0);
                messages.fill(0);
                cpu_at_start = 0;
            }
        }
        if (presented) {
            if(queue::render().consumed_pictures()<request.through)continue;
            return Rendered::presented;
        }
        switch(source_progress) {
        case gpu::SourceProgress::waiting_gpu: return Rendered::waiting_gpu;
        case gpu::SourceProgress::waiting_worker: return Rendered::waiting;
        case gpu::SourceProgress::more: return Rendered::busy;
        case gpu::SourceProgress::complete: break;
        }
        if (delivery==Delivery::waiting) return Rendered::waiting_gpu;
        if (delivery==Delivery::partial) return Rendered::busy;
        for(unsigned i=0;i<delivered;++i)queue::render().pop();
        if (profile_end) {
            // Let the owner stop exactly here, without expiring the recording
            // budget for preceding work. Live and capture turns can resume now.
            profile_completed.fetch_add(1,std::memory_order_release);
            return Rendered::busy;
        }
    }
    return Rendered::idle;
}

Rendered render_pending(bool surface,const std::function<void(const DisplayPicture &)> &on_present,
                        double budget_ms,SceneRequest request) {
    const auto result=consume_pending(surface,on_present,budget_ms,request);
    reported_primitives.store(g_primitives,std::memory_order_relaxed);
    return result;
}

std::uint64_t render_source_frame() noexcept { return g_render_frame; }
std::uint64_t input_source_frame() noexcept { return render_source_frame()+1; }

} // namespace ps2::renderer

namespace ps2 {

std::uint64_t primitives_drawn() {
    // EE diagnostics sample the latest completed render turn, including
    // partial/budgeted turns. Checkpoints own the exact renderer counter.
    if(renderer::queue::active() && renderer::queue::role()!=renderer::queue::Role::Render)
        return renderer::source::reported_primitives.load(std::memory_order_relaxed);
    return renderer::source::g_primitives;
}

void init_graphics() { renderer::init_for_window(nullptr); }

bool attach_window(const WindowTarget &target) {
    renderer::init_for_window(&target);
    return renderer::gpu::attach_surface(target);
}

std::uint64_t pin_latest_scene() {return renderer::queue::render().pin_latest();}

void start_render_thread(bool live_scene) {
    using namespace renderer::source;
    reported_primitives.store(g_primitives,std::memory_order_relaxed);
    start_ui_storage(); // start storage ownership before the first EE publication
    renderer::queue::render().start(4096, true);
    if(live_scene)renderer::queue::render().use_live_scene();
}

SourceQueueProgress source_queue_progress() noexcept {
    const auto &ring=renderer::queue::render();
    return {ring.pending_pictures(),ring.consumed_pictures(),ring.observation_pending()};
}

void report_render_statistics() {
    renderer::source::print_ui_storage_stats();
    std::fprintf(stderr,"[scene-demand] replaced_display_turns=%llu\n",
        static_cast<unsigned long long>(renderer::source::replaced_turns));
    const auto &reuse=renderer::source::scene_reuse;
    std::fprintf(stderr,"[scene-store] layers=%llu reused_indices=%llu reused_sprites=%llu\n",
        static_cast<unsigned long long>(reuse.layers),static_cast<unsigned long long>(reuse.indices),
        static_cast<unsigned long long>(reuse.sprites));
    renderer::gpu::stats();
    std::fprintf(stderr, "[native-scene] %llu primitives drawn\n",
        static_cast<unsigned long long>(renderer::source::g_primitives));
}

} // namespace ps2
