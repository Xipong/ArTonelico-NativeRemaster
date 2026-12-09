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
#include <exception>
#include <stdexcept>
#include <string>

namespace ps2::renderer {

std::uint64_t g_render_frame = 0;
namespace source { thread_local std::uint64_t last_draw_seal; }
using namespace source;

MaterialState g_state;
std::uint32_t g_setup_generation = 0;

void serve_state(const void *payload);

static void init_for_window(const WindowTarget *target) {
    static bool built = false;
    if (built) return;
    if (!gpu::init(target))
        throw std::runtime_error("native GPU initialization failed; no alternate renderer is installed");
    install_consumers();
    built = true;
}

void render_reset() {

    init_for_window(nullptr);
    g_state={};
    reset_render_rooms();
    g_world_material_bindings={};g_second_material_context=false;
    g_native_display_render.reset();g_native_surface.reset();
    if(gpu_on())gpu::restore_display(nullptr);
    ++g_setup_generation;
    g_primitives = 0;
}

// A source reset discards material and surface ownership.
void soft_reset() {

    g_state={};
    reset_render_rooms();
    g_world_material_bindings={};g_second_material_context=false;
    g_native_display_render.reset();g_native_surface.reset();
    if(gpu_on())gpu::restore_display(nullptr);
    ++g_setup_generation;
}

void reset() {
    reset_source_rooms();
    session_timing::session.clear_image();
    g_native_display_control.reset();
    ::at1::surface_resources::reset();
    at1_surface_source::clear();
    if (queue::active()) queue::render().post_boundary({queue::kReset, 0, 0});
    else render_reset();
}

void reset_source_surfaces() {
    reset_source_rooms();
    session_timing::session.clear_image();
    g_native_display_control.reset();
    if(queue::active())queue::render().post_boundary({queue::kSoftReset, 0, 0});
    else soft_reset();
}

void vblank(bool start) {
    if (start) {
        const auto frame=frame_count();
        motion_ingress::ee.turn(motion_ingress::range(),frame,"ee");
        if (queue::active()) queue::render().publish_vblank(static_cast<std::uint32_t>(frame));
        else {
            motion_ingress::render.turn(motion_ingress::range(),frame,"render");
            g_render_frame=frame_count();
            if (tail_trace::range().first) draw_trace::begin_source(g_render_frame);
            const draw_trace::Current trace(draw_trace::source_frame);
            if (gpu_on()) gpu::flush_until(SourceDeadline::max());
        }
    }
}

// Only the EE waits here. The queue publishes its request to the owner and
// the completion counter publishes the owner's result back to the EE.
static std::atomic<std::uint32_t> g_flush_done{0};
static std::exception_ptr g_flush_error;

static void wait_gpu_idle() {
    if (gpu_on()) gpu::wait_idle();
}

struct ProfileBoundary {
    std::uint64_t first,frame,epoch;
};

static void measure_boundary(const ProfileBoundary &marker) {
    using Clock=std::chrono::steady_clock;
    static Clock::time_point start;
    static std::uint64_t epoch,start_frame;
    wait_gpu_idle();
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
    if(!queue::active()) {measure_boundary(marker);return;}
    finish_field_placements();
    queue::render().post_boundary({queue::kProfileBoundary,0,0,marker});
    if(frame!=first)profile_issued.fetch_add(1,std::memory_order_release);
}

static void serve_flush() {
    try {
        wait_gpu_idle();
    } catch (...) {
        g_flush_error = std::current_exception();
    }
    g_flush_done.fetch_add(1, std::memory_order_release);
    queue::notify(g_flush_done);
}

void flush_and_wait() {
    if (!queue::active() || queue::role() == queue::Role::Render) {
        wait_gpu_idle();
        return;
    }
    g_flush_error = {};
    const auto seen = g_flush_done.load(std::memory_order_acquire);
    const tail_trace::Scope span("ee-render-flush", frame_count(), seen);
    const hitch_history::Scope wait("render-flush", "ee", frame_count(), seen);
    queue::render().post_boundary({queue::kFlush, 0, 0});
    while (g_flush_done.load(std::memory_order_acquire) == seen) queue::wait(g_flush_done, seen);
    if (g_flush_error) std::rethrow_exception(g_flush_error);
}

static Rendered consume_pending(bool surface,const std::function<void(const DisplayPicture &)> &on_present,
                                double budget_ms,unsigned source_limit) {
    queue::role() = queue::Role::Render;
    if(gpu_on())gpu::service_capture_readbacks();
    // A diagnostic selected the exact retained source. Yield to the host's
    // ordinary deadline pump before later screen/display work can replace it.
    if (gpu_on() && gpu::capture_source_pending()) return Rendered::busy;
    queue::Header h;
    const std::uint8_t *payload = nullptr;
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
    unsigned published=0;
    for (std::uint32_t n = 1; queue::render().peek(h, payload); ++n) {
        // One native item can consume the entire host slice. Check between
        // every complete FIFO message so the single display deadline stays
        // independent of source publication frequency.
        const auto now = n == 1 ? start : std::chrono::steady_clock::now();
        if (n > 1 && now>=deadline) return Rendered::busy;
        bool presented = false;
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
            h.type == queue::kNativeUi || h.type == queue::kPresent || h.type == queue::kFlush ||
            h.type == queue::kNativeCapture || h.type == queue::kVblank);
        const hitch_history::Scope message(trace_message ? "render-message" : nullptr, "graphics", next_seal, h.type, h.arg0,
                                          std::chrono::microseconds(250));
        switch (h.type) {
        case queue::kScreenPrimitive:
            consume_screen_primitive(h);
            break;
        case queue::kWorldScene:
            delivery=consume_world_geometry(h,payload,deadline);
            break;
        case queue::kRestoreDisplay:
            apply_native_surface({{},h.arg0,{},{},false,true});
            break;
        case queue::kImageRetire: {
            std::array<std::uint64_t,queue::Message::max_payload/sizeof(std::uint64_t)> objects;
            if (!h.bytes || h.bytes>sizeof objects || h.bytes%sizeof(std::uint64_t))
                throw std::logic_error("invalid image retirement event");
            std::memcpy(objects.data(),payload,h.bytes);
            retire_image_bindings(std::span(objects).first(h.bytes/sizeof(std::uint64_t)));
            break;
        }
        case queue::kNativeCapture:
            source_progress=consume_native_capture(h,deadline);
            break;

        case queue::kWorldEpoch:
            consume_world_epoch();
            break;
        case queue::kWorldRetire: {
            consume_world_retire(h,payload);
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
        case queue::kPresent:
            source_progress=consume_picture(h,surface,on_present,deadline);
            presented=source_progress==gpu::SourceProgress::complete;
            break;
        case queue::kState:
            serve_state(payload); break;
        case queue::kFlush:
            serve_flush(); break;
        case queue::kProfileBoundary: {
            ProfileBoundary marker{};
            if(h.bytes!=sizeof marker)throw std::logic_error("invalid profiling boundary");
            std::memcpy(&marker,payload,sizeof marker);
            measure_boundary(marker);
            if(marker.frame!=marker.first)profile_completed.fetch_add(1,std::memory_order_release);
            break;
        }
        case queue::kNativeDialogue:
            if (h.bytes==sizeof(at1::dialogue_scene::Ticket) && h.arg1<=unsigned(at1::dialogue_scene::Edge::finish_empty_body)) {
                at1::dialogue_scene::Ticket ticket;
                std::memcpy(&ticket,payload,sizeof ticket);
                render_dialogue(static_cast<at1::dialogue_scene::Edge>(h.arg1),ticket,h.arg0!=0);
            }
            break;
        case queue::kNativeUi:
            consume_native_ui(h);
            break;
        default: break;
        }
        if (message_begin != tail_trace::Clock::time_point{}) {
            const auto end = tail_trace::Clock::now();
            if (end - message_begin >= std::chrono::milliseconds(2)) {
                tail_trace::event("render-message", next_seal, h.type, h.bytes, message_begin, end);
                if (h.type==queue::kWorldScene)
                    tail_trace::event("render-world-work",next_seal,h.arg1,0,message_begin,end);
            }
        }
        if (hitch_on) {
            const double ms = hitch::ms_since(step_start);
            const unsigned kind = std::min<unsigned>(h.type,queue::kTypeCount);
            busy[kind] += ms;
            ++messages[kind];
            if (h.type == queue::kVblank) last_frame = h.arg0;
            if (ms > hitch::threshold_ms()) {
                std::fprintf(stderr, "[hitch] window thread: one message of kind %u (arg0=%u arg1=%u, %u payload bytes) took %.1f ms (its CPU time %.1f ms), around frame %u\n",
                             h.type, h.arg0, h.arg1, h.bytes, ms, hitch::thread_cpu_ms() - step_cpu, last_frame);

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
                    static const char *const names[] = {"reset", "soft-reset", "vblank", "present", "state", "flush", "native-ui", "authored-scene", "world-scene", "world-retire", "dialogue", "capture", "image-retire", "restore-display", "screen-primitive", "profile-boundary", "world-epoch", "other"};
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
            // consume_picture already popped the seal and delivered its
            // callback. Recovery can continue across a few seals inside
            // this *same* wall-time budget, never skipping a capture/ACK
            // boundary or popping the following message twice.
            if (++published>=source_limit ||
                (gpu_on() && gpu::capture_source_pending()))
                return Rendered::presented;
            continue;
        }
        switch(source_progress) {
        case gpu::SourceProgress::waiting_gpu: return Rendered::waiting_gpu;
        case gpu::SourceProgress::waiting_worker: return Rendered::waiting;
        case gpu::SourceProgress::more: return Rendered::busy;
        case gpu::SourceProgress::complete: break;
        }
        if (delivery==Delivery::waiting) return Rendered::waiting_gpu;
        if (delivery==Delivery::partial) return Rendered::busy;
        queue::render().pop();
    }
    return published ? Rendered::presented : Rendered::idle;
}

Rendered render_pending(bool surface,const std::function<void(const DisplayPicture &)> &on_present,
                        double budget_ms,unsigned source_limit) {
    const auto result=consume_pending(surface,on_present,budget_ms,source_limit);
    reported_primitives.store(g_primitives,std::memory_order_relaxed);
    return result;
}

std::uint64_t render_source_frame() noexcept { return g_render_frame; }
std::uint64_t input_source_frame() noexcept { return render_source_frame()+1; }
#ifdef AT1_SCENE_GEOMETRY_DIAG
std::uint64_t geometry_source() noexcept { return g_render_frame; }
#endif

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

void start_render_thread() {
    using namespace renderer::source;
    reported_primitives.store(g_primitives,std::memory_order_relaxed);
    start_ui_storage(); // start storage ownership before the first EE publication
    renderer::queue::render().start(4096, true);
}

std::uint64_t pending_source_pictures() noexcept {
    return renderer::queue::render().pending_pictures();
}

void report_render_statistics() {
    renderer::source::print_ui_storage_stats();
    renderer::gpu::stats();
    std::fprintf(stderr, "[native-scene] %llu primitives drawn\n",
        static_cast<unsigned long long>(renderer::source::g_primitives));
}

} // namespace ps2
