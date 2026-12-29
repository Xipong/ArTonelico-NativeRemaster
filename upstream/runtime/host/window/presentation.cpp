#include "session.hpp"
#include "window/presentation.inl"
#include "../quickmenu.hpp"
#include "ps2/system.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include "ps2/hitch.hpp"
#include "ps2/video.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include "../window.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/crash.hpp"
#include "at1_scene_capture.hpp"
#include "../input_response_qpc.hpp"
#include "../../runtime/src/render/gpu/gpu.hpp"
#include "../../runtime/src/render/gpu/overlay.hpp"
#ifdef _WIN32
#include <windows.h>
#include "../wsl_code_prewarm.hpp"
#ifdef PS2_PROFILE
#include "../at1_profile.hpp"
#endif
#ifdef AT1_EMBEDDED_PLAYER
namespace port { void complete_embedded_window(int code) noexcept; }
#endif
#endif

namespace host_window {

bool g_gpu_present = false;
static std::atomic<bool> g_render_window_visible{false};
// Only actual drawable visibility can suspend scheduling. Quick-save notices
// are nonmodal paint, not a change to the running visual clock or scene demand.
void publish_window_mode() {
    const bool visible=g_window && !(SDL_GetWindowFlags(g_window)&(SDL_WINDOW_MINIMIZED|SDL_WINDOW_HIDDEN));
    if (g_render_window_visible.exchange(visible,std::memory_order_acq_rel)!=visible && g_gpu_present)
        ps2::wake_render_thread();
}

struct PresentationService {
    bool admitted{}, cap_limited{};
};
static PresentationService service_gpu_presentation(bool visible, ps2::tail_trace::WindowPresentTrace *trace = nullptr,
                                                     bool allow_record = true, bool successor_queued = false) {
    using ps2::tail_trace::WindowDecision;
    const auto begin=trace ? ps2::tail_trace::Clock::now() : ps2::tail_trace::Clock::time_point{};
    WindowDecision result=WindowDecision::unavailable;
    if (!visible) {
        ps2::renderer::gpu::suspend_presentation();
        result=WindowDecision::hidden;
    } else {
        ps2::renderer::gpu::set_visual_running(true);
        using ps2::renderer::gpu::PictureAdmission;
        switch (ps2::renderer::gpu::present_scheduled_picture(allow_record,successor_queued)) {
        case PictureAdmission::no_work: result=WindowDecision::no_work; break;
        case PictureAdmission::deferred: result=WindowDecision::capped; break;
        case PictureAdmission::pending: result=WindowDecision::pending; break;
        case PictureAdmission::admitted: result=WindowDecision::admitted; break;
        case PictureAdmission::rejected: result=WindowDecision::rejected; break;
        }
    }
    if (trace) trace->decision(ps2::picture_frame(),true,result,false,begin,host_presentation::boundary.deadline());
    return {result==WindowDecision::admitted,result==WindowDecision::capped};
}

void wait_for_render_event(std::uint32_t ticket, bool held_head, bool awaiting_gpu) {
    using Clock=host_presentation::Clock;
    const auto now=Clock::now();
    auto until=now+std::chrono::milliseconds(4); // Recheck native availability even when client geometry stays unchanged.
    if(awaiting_gpu)until=now+ps2::gpu_fence_poll_interval;
    if (g_render_window_visible.load(std::memory_order_acquire) &&
        ps2::renderer::gpu::scheduled_picture_available() &&
        !ps2::renderer::gpu::waiting_for_surface()) {
        const auto due=host_presentation::boundary.deadline();
        // A due slot with no free GPU recording target must poll its fence.
        until=std::min(until,due>now ? due : now+ps2::gpu_fence_poll_interval);
    }
    if (!ps2::wait_render_deadline(until,ticket,held_head)) {
        const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(until-Clock::now()).count();
        if (held_head) std::this_thread::sleep_until(until);
        else if (ms<=0) std::this_thread::yield();
        else ps2::wait_render_work(int(ms),ticket);
    }
}

void publish_overlay(const quickmenu::Picture *picture) {
    if (!g_gpu_present) return;
    g_graphics.invoke([&] {
        if(picture) {
            const auto &p=*picture;
            ps2::renderer::gpu::set_overlay(p.rgba.empty() ? nullptr : p.rgba.data(),
                static_cast<std::uint32_t>(p.width),static_cast<std::uint32_t>(p.height),
                static_cast<std::uint32_t>(p.x),static_cast<std::uint32_t>(p.y));
        } else ps2::renderer::gpu::set_overlay(nullptr,0,0,0,0);
    });
}

static bool write_closing_native_snapshot() {
    return write_native_snapshot([](auto &pixels, auto &w, auto &h) {
        return ps2::renderer::display(ps2::renderer::display_picture(), pixels, w, h);
    }, "the native selected picture");
}

} // namespace host_window

using namespace host_window;

int run_window(const std::function<int()> &emulate,
               const std::function<int()> &finish_startup) {
    if (!g_frame_log.start(ps2::os::env("PS2_FRAME_LOG"), ps2::os::env("AT1_FRAME_LOG_DEFER_FLUSH_QA") == "1")) return 1;
    g_waits.start();
    struct CloseTimingLog { ~CloseTimingLog() { g_frame_log.finish(); } } close_timing_log;
    ps2::at1_scene_capture::configure(ps2::frames_run);
    const bool want_native_snapshot = !ps2::os::env("PS2_NATIVE_SNAPSHOT").empty();
    const bool want_present_capture = !ps2::os::env("PS2_PRESENT_CAPTURE_FRAMES").empty();
    const bool drain_diagnostic_sources = want_native_snapshot || want_present_capture || !ps2::g_options.frames_dir.empty() ||
        !ps2::os::env("PS2_GPU_SCENE_AUDIT").empty();
#ifdef _WIN32
    at1::wsl_code_prewarm::DuringShaderInit code_prewarm;
#endif
    g_gpu_present = attach_gpu();
    if (!g_gpu_present) {
        std::fprintf(stderr, "[video] cannot attach the required native GPU drawable\n");
        return 1;
    }
    sync_present_mode(ps2::window_present_mode());
#ifdef _WIN32
    code_prewarm.finish();
#endif
    // Join and publish independently admitted startup inputs before either
    // runtime owner is created. A failed mount cannot start the EE.
    if (finish_startup) if (const int error=finish_startup()) return error;
    std::fprintf(stderr, "[window] presenting through the native Vulkan renderer\n");
#ifdef _WIN32
    const auto dispatch_sent_messages=+[] {
        MSG message;
        PeekMessageW(&message,nullptr,0,0,PM_NOREMOVE|PM_QS_SENDMESSAGE);
    };
#else
    constexpr void (*dispatch_sent_messages)()=nullptr;
#endif
    ps2::renderer::gpu::start_presentation(ps2::wake_render_thread,dispatch_sent_messages);
    ps2::g_options.on_vblank = [] {
        WindowFrame frame;
        const bool tracing = ps2::tail_trace::includes(frame.source);
        frame.post(ps2::post_present, tracing);
        ps2::wake_render_thread();
        if (tracing)
            ps2::tail_trace::event("ee-vblank", frame.source, 0, 0, frame.timing.begin, frame.timing.end);
        ps2::hitch_history::observe(ps2::hitch_history::Counter::ee, frame.source);
        frame.report();
    };
    report_presentation_settings(g_window, configured_present_fps(), 1);
    const bool trace_slow = ps2::os::env("AT1_HOST_PRESENT_TAIL") == "1";
    const bool trace_window = trace_slow || ps2::tail_trace::range().first;
    const bool hitch_history = ps2::hitch_history::enabled();
    std::unique_ptr<ps2::tail_trace::WindowPresentTrace> present_trace;
    if (trace_window) present_trace = std::make_unique<ps2::tail_trace::WindowPresentTrace>();
    ps2::start_render_thread(!drain_diagnostic_sources);
    publish_window_mode();
    std::atomic<std::uint32_t> observed_picture{};
    host_presentation::SceneDemand demand;
    std::uint64_t peak_pending{},superseded{};
    start_graphics_owner([] {
        ps2::enter_render_thread();
#if defined(_WIN32) && defined(PS2_PROFILE)
        register_at1_render_trace_target();
#endif
    }, [&](std::uint32_t observed_wake) {
        const auto prior_marker=trace_window || hitch_history ? ps2::picture_frame() : 0;
        const bool trace_prior=trace_window && ps2::tail_trace::includes(prior_marker);
        const auto t0=g_waits.mark();
        const bool visible=g_render_window_visible.load(std::memory_order_acquire);
        const auto [pending,consumed,observation]=ps2::source_queue_progress();
        peak_pending=std::max(peak_pending,pending);
        const bool exact=drain_diagnostic_sources;
        const bool allow_record=exact || !visible || demand.allow_visual(pending);
        const auto service=service_gpu_presentation(visible,trace_slow || trace_prior ? present_trace.get() : nullptr,
            allow_record,demand.preparing());
        if(service.admitted || !visible || !ps2::renderer::gpu::scheduled_picture_available())demand.admitted();
        const bool ready=!visible || ps2::renderer::gpu::scene_requested();
        const auto selection=exact ? 0 : demand.select(consumed,pending,ready,observation,ps2::pin_latest_scene);
        const bool maintenance=!exact && !selection;
        const ps2::SceneRequest request{maintenance && pending ? consumed+pending : selection,maintenance};
        const bool held=maintenance && pending<=2 && !observation;
        const auto budget=service.cap_limited ? host_presentation::boundary.work_budget_ms(1.0) : 1.0;
        const bool capture_held=ps2::renderer::gpu::capture_source_pending();
        const auto render_begin = trace_window ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        const auto rendered = [&] {
            if (capture_held) return ps2::Rendered::idle;
            if(held) {
                ps2::renderer::gpu::service_capture_readbacks();
                return ps2::Rendered::idle;
            }
            const ps2::hitch_history::Scope work("render-turn", "graphics", prior_marker, observed_wake, 0,
                                                std::chrono::milliseconds(1));
            const auto result=ps2::render_pending(true,{},budget,request);
            if(request.through) {
                const auto advanced=ps2::source_queue_progress().consumed-consumed;
                superseded+=advanced-(result==ps2::Rendered::presented);
                if(result==ps2::Rendered::presented)demand.prepared();
            }
            return result;
        }();
        const bool idle = rendered == ps2::Rendered::idle || ps2::render_waiting(rendered);
        const auto marker = trace_window || hitch_history ? ps2::picture_frame() : 0;
        const bool trace_marker = trace_window && ps2::tail_trace::includes(marker);
        if (trace_slow || trace_marker) {
            const auto now = WaitLog::Clock::now();
            if ((trace_marker && rendered == ps2::Rendered::presented) ||
                now - render_begin >= std::chrono::milliseconds(trace_marker ? 1 : 6))
                present_trace->record("window-render",marker,prior_marker,static_cast<unsigned>(rendered),render_begin,now);
        }
        const auto t1=g_waits.mark();
        if (idle) {
            const ps2::hitch_history::Scope wait("window-wait", "graphics", marker, observed_wake, 0,
                                                std::chrono::milliseconds(1));
            const auto wait_begin = trace_slow || trace_marker ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
            wait_for_render_event(observed_wake,maintenance || capture_held || ps2::render_waiting(rendered),rendered==ps2::Rendered::waiting_gpu);
            if (wait_begin != WaitLog::Clock::time_point{}) {
                const auto now = WaitLog::Clock::now();
                const auto wake_after = ps2::render_wake_ticket();
                if (now - wait_begin >= std::chrono::milliseconds(trace_marker ? 1 : 8) ||
                    (trace_marker && wake_after != observed_wake))
                    present_trace->record("window-wait",marker,observed_wake,wake_after,wait_begin,now);
            }
        }
        if (g_waits.on) g_waits.graphics_pass(t0, t1, idle);
        if (trace_window || hitch_history) observed_picture.store(marker,std::memory_order_relaxed);
    });
    std::unique_ptr<ps2::tail_trace::WindowPresentTrace> input_trace;
    if (trace_window)input_trace=std::make_unique<ps2::tail_trace::WindowPresentTrace>();
    int result = run_sdl_loop(emulate, want_native_snapshot, ps2::publish_render_work, [&] {
        const auto prior_marker=observed_picture.load(std::memory_order_relaxed);
        const bool trace_prior=trace_window && ps2::tail_trace::includes(prior_marker);
        const auto observed_wake=trace_window || hitch_history ? ps2::render_wake_ticket() : 0;
        const auto poll_begin = trace_slow || trace_prior ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        const PollSample sample{prior_marker, observed_wake};
        sync_present_mode(ps2::window_present_mode());
        poll_window(sample);
        const auto end=trace_slow || trace_prior ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        if (poll_begin!=WaitLog::Clock::time_point{} && end-poll_begin>=std::chrono::milliseconds(trace_prior ? 1 : 3))
            input_trace->record("window-poll",prior_marker,observed_wake,ps2::render_wake_ticket(),poll_begin,end);
        return sample;
    });
    g_graphics.stop();
    std::fprintf(stderr,"[scene-demand] peak_pending=%llu unshown_sources=%llu\n",
        static_cast<unsigned long long>(peak_pending),static_cast<unsigned long long>(superseded));
    ps2::enter_render_thread(); // Quiescent graphics ownership returns to SDL for final readback and teardown.
    // The EE may finish before the render owner consumes its last source.
    // Drain queued sources for the audit/captures without fabricating a
    // source or waiting for a frame that the game did not produce.
    while(drain_diagnostic_sources || ps2::renderer::profile_report_pending()) {
        const auto ticket=ps2::render_wake_ticket();
        sync_present_mode(ps2::window_present_mode());
        poll();
        service_gpu_presentation(g_render_window_visible.load(std::memory_order_acquire));
        const bool capture_held=ps2::renderer::gpu::capture_source_pending();
        const auto state=capture_held ? ps2::Rendered::waiting :
            ps2::render_pending(true,{},drain_diagnostic_sources ? 1.0 : 0.0);
        if (state==ps2::Rendered::idle) break;
        if (ps2::render_waiting(state)) wait_for_render_event(ticket,true,state==ps2::Rendered::waiting_gpu);
    }
    // Read the native display while the scene still owns its selected surface.
    if (!write_closing_native_snapshot() && result == 0) result = 1;
    ps2::renderer::gpu::stop_presentation();
    ps2::renderer::gpu::finish_visual_output();
    ps2::disc::report_archive_stats();
    ps2::report_render_statistics();

    const SaveShutdownText save_text{
        "Ar Tonelico",
        quickmenu::player_text(
            "The latest memory card could not be written. Retry after fixing the disk, or explicitly exit without the unsaved progress.",
            "Не удалось записать карту памяти. Исправьте проблему с диском и повторите запись либо выйдите без несохранённого прогресса.").data(),
        quickmenu::player_text("Retry", "Повторить").data(),
        quickmenu::player_text("Exit without saving", "Выйти без сохранения").data(),
        quickmenu::player_text(
            "File writer did not finish. Pending quick saves/reports may be incomplete.",
            "Запись файлов не завершилась. Последние быстрые сохранения или отчёты могут быть неполными.").data(),
    };
    finish_window(result, save_text, []([[maybe_unused]] int status) {
#if defined(_WIN32)
        if (status == 0) ps2::renderer::gpu::save_vulkan_pipeline_cache();
#endif
    }, [] {
        ps2::renderer::gpu::shutdown();
        release_window_cursor();
    });
    ps2::tail_trace::finish_events(stderr);
    if (present_trace) present_trace->finish(stderr);
    if (input_trace) input_trace->finish(stderr);
    if(ps2::tail_trace::defer_slow_steps()) ps2::tail_trace::slow_journal().finish(stderr);
    ps2::hitch_history::write(stderr);
    host_presentation::finish_source_ack_route();
#ifdef _WIN32
    LARGE_INTEGER input_frequency{};
    if (at1_input_response::enabled() && QueryPerformanceFrequency(&input_frequency))
        at1_input_response::journal().dump(GetCurrentProcessId(),input_frequency.QuadPart);
#endif
    finish_window_logs();
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
    port::complete_embedded_window(result);
#endif
    std::_Exit(result);
}
