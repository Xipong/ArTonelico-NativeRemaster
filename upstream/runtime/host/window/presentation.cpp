#include "session.hpp"
#include "audio.hpp"
#include "diagnostics.hpp"
#include "controls.hpp"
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
#include "pacing.hpp"
#include "../window.hpp"
#include "../big_stack_thread.hpp"
#include "../presentation.hpp"
#include "../native_snapshot.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/crash.hpp"
#include "at1_scene_capture.hpp"
#include "../input_response_qpc.hpp"
#include "../../runtime/src/render/gpu/gpu.hpp"
#include "../../runtime/src/render/gpu/overlay.hpp"
#include <SDL_syswm.h>
#ifdef _WIN32
#include <windows.h>
#include "../wsl_code_prewarm.hpp"
#ifdef PS2_PROFILE
#include "../profile.hpp"
#endif
#ifdef AT1_EMBEDDED_PLAYER
namespace port { void complete_embedded_window(int code) noexcept; }
#endif
#endif

namespace host_window {

bool g_gpu_present = false;
host_presentation::GraphicsThread g_graphics;
enum class WindowMode { hidden, visible, animating };
std::atomic<WindowMode> g_render_window{WindowMode::hidden};
bool attach_gpu() {

    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) {
        std::fprintf(stderr, "[window] Vulkan attach refused: SDL WMInfo: %s\n", SDL_GetError());
        return false;
    }
    ps2::WindowTarget target;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    target.width = static_cast<std::uint32_t>(w);
    target.height = static_cast<std::uint32_t>(h);
    switch (info.subsystem) {
#if defined(SDL_VIDEO_DRIVER_X11)
    case SDL_SYSWM_X11:
        target.kind = ps2::WindowTarget::X11;
        target.display = info.info.x11.display;
        target.window = static_cast<std::uint64_t>(info.info.x11.window);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
    case SDL_SYSWM_WAYLAND:
        target.kind = ps2::WindowTarget::Wayland;
        target.display = info.info.wl.display;
        target.surface = info.info.wl.surface;
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
    case SDL_SYSWM_WINDOWS:
        target.kind = ps2::WindowTarget::Win32;
        target.display = info.info.win.hinstance;
        target.surface = info.info.win.window;
        break;
#endif
    default:
        std::fprintf(stderr, "[window] Vulkan attach refused: unsupported SDL subsystem=%d\n", int(info.subsystem));
        return false;
    }
    // attach_window selects the native Vulkan adapter against this surface.
    const bool attached = ps2::attach_window(target);
    if (!attached) std::fprintf(stderr, "[window] Vulkan attach refused downstream: kind=%d drawable=%dx%d\n", int(target.kind), w, h);
    return attached;
}

void window_pixels(int &w, int &h) {
    w = h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
}

// SDL owns window flags and menu state. Publish only the derived state consumed
// by the graphics owner and wake it on a real transition.
WindowMode current_window_mode() {
    const bool visible=g_window && !(SDL_GetWindowFlags(g_window)&(SDL_WINDOW_MINIMIZED|SDL_WINDOW_HIDDEN));
    return !visible ? WindowMode::hidden :
        window_overlay_visible() ? WindowMode::visible : WindowMode::animating;
}
void publish_window_mode() {
    const auto next=current_window_mode();
    if (g_render_window.exchange(next,std::memory_order_acq_rel)!=next && g_gpu_present)
        ps2::wake_render_thread();
}

struct PresentationService {
    bool admitted{}, cap_limited{};
};
static PresentationService service_gpu_presentation(WindowMode mode, ps2::tail_trace::WindowPresentTrace *trace = nullptr,
                                                     bool allow_record = true, bool successor_queued = false) {
    using ps2::tail_trace::WindowDecision;
    const auto begin=trace ? ps2::tail_trace::Clock::now() : ps2::tail_trace::Clock::time_point{};
    WindowDecision result=WindowDecision::unavailable;
    if (mode==WindowMode::hidden) {
        ps2::renderer::gpu::suspend_presentation();
        result=WindowDecision::hidden;
    } else {
        ps2::renderer::gpu::set_visual_running(mode==WindowMode::animating);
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
    if (g_render_window.load(std::memory_order_acquire)!=WindowMode::hidden &&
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
    const auto mode=current_window_mode();
    if (!g_gpu_present) return;
    g_graphics.invoke([&] {
        if(picture) {
            const auto &p=*picture;
            ps2::renderer::gpu::set_overlay(p.rgba.empty() ? nullptr : p.rgba.data(),
                static_cast<std::uint32_t>(p.width),static_cast<std::uint32_t>(p.height),
                static_cast<std::uint32_t>(p.x),static_cast<std::uint32_t>(p.y));
        } else ps2::renderer::gpu::set_overlay(nullptr,0,0,0,0);
        g_render_window.store(mode,std::memory_order_release);
    });
}
// Diagnostic only: native CPU/GPU readback on the SDL/render owner. A failed
// adapter/path is visible and never replaced with stale/zero-filled pixels.
bool write_closing_native_snapshot() {
    const std::string target = ps2::os::env("PS2_NATIVE_SNAPSHOT");
    if (target.empty()) return true;
    std::uint32_t width = 0, height = 0;
    std::string error;
    bool ok = false;
    try {
        ok = native_snapshot::capture(target, [](auto &pixels, auto &w, auto &h) {
            return ps2::renderer::display(ps2::renderer::display_picture(), pixels, w, h);
        }, error, width, height);
    } catch (const std::exception &e) { error = e.what(); }
    if (ok) std::fprintf(stderr, "[native-snapshot] wrote P6 %ux%u from the native selected picture: %s\n", width, height, target.c_str());
    else std::fprintf(stderr, "[native-snapshot] ERROR: %s; target=%s\n", error.c_str(), target.c_str());
    return ok;
}

} // namespace host_window

using namespace host_window;

int run_window(const std::function<int()> &emulate,
               const std::function<int()> &finish_startup) {
    if (!g_frame_log.start()) return 1;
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
    // The host may receive a scene before its paced EE edge. Only its time
    // mapping crosses threads; simulation waits are unchanged and render
    // frequency never decides which EE tick may execute next.
    ps2::g_options.on_vblank = [] {
        host_presentation::boundary.ee_vblank();
        const auto source = ps2::frames_run();
        const bool tracing = ps2::tail_trace::includes(source);
        const bool hitch = ps2::hitch::on();
        const bool logging = hitch || g_frame_log.file || g_waits.on;
        const auto pace_begin = logging ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        WaitLog::Clock::time_point t0{}, t1{};
        const TimedSourcePost post{source,tracing || logging,t0,t1};
        pace(post);
        const double post_ms = std::chrono::duration<double,std::milli>(t1-t0).count();
        const double sound_ms = logging ? std::max(0.0,WaitLog::ms(pace_begin) - post_ms) : 0.0;
        ps2::wake_render_thread();
        if (tracing)
            ps2::tail_trace::event("ee-vblank",source,0,0,t0,t1);
        ps2::hitch_history::observe(ps2::hitch_history::Counter::ee,source);
        hold_for_menu();
        if (hitch) {
            static auto last = WaitLog::Clock::now();
            static double last_cpu = ps2::hitch::thread_cpu_ms();
            const auto now = WaitLog::Clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(now - last).count(), cpu = ps2::hitch::thread_cpu_ms();
            if (frame_ms > ps2::hitch::threshold_ms())
                std::fprintf(stderr, "[hitch] frame %llu took %.1f ms: source publication %.1f ms, sound pacing %.1f ms; the emulation thread itself used %.1f ms of CPU; sound queued %.0f ms\n",
                             static_cast<unsigned long long>(source), frame_ms, post_ms, sound_ms, cpu - last_cpu, queued_ms());
            last = now;
            last_cpu = cpu;
        }
        if (g_frame_log.file)
            g_frame_log.frame(post_ms, sound_ms, queued_ms());
        if (g_waits.on) {
            g_waits.post += post_ms;
            g_waits.sound += sound_ms;
            g_waits.emulation_frame();
        }
    };
    report_presentation_settings();
    const bool trace_slow = ps2::os::env("AT1_HOST_PRESENT_TAIL") == "1";
    const bool trace_window = trace_slow || ps2::tail_trace::range().first;
    const bool hitch_history = ps2::hitch_history::enabled();
    std::unique_ptr<ps2::tail_trace::WindowPresentTrace> present_trace;
    if (trace_window) present_trace = std::make_unique<ps2::tail_trace::WindowPresentTrace>();
    ps2::start_render_thread(!drain_diagnostic_sources);
    start_window_watchdog();
    std::atomic<bool> done{false};
    int result = 0;
    publish_window_mode();
    std::atomic<std::uint32_t> observed_picture{};
    host_presentation::SceneDemand demand;
    std::uint64_t peak_pending{},superseded{};
    g_graphics.start(ps2::wake_render_thread,[] {
        ps2::host::reserve_crash_stack();
        ps2::enter_render_thread();
#if defined(_WIN32) && defined(PS2_PROFILE)
        register_at1_render_trace_target();
#endif
    },ps2::render_wake_ticket,[&](std::uint32_t observed_wake) {
        const auto prior_marker=trace_window || hitch_history ? ps2::picture_frame() : 0;
        const bool trace_prior=trace_window && ps2::tail_trace::includes(prior_marker);
        const auto t0=g_waits.on ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        const auto mode=g_render_window.load(std::memory_order_acquire);
        const auto [pending,consumed,observation]=ps2::source_queue_progress();
        peak_pending=std::max(peak_pending,pending);
        const bool exact=drain_diagnostic_sources;
        const bool interactive=mode!=WindowMode::animating;
        const bool allow_record=exact || interactive || demand.allow_visual(pending);
        const auto service=service_gpu_presentation(mode,trace_slow || trace_prior ? present_trace.get() : nullptr,
            allow_record,demand.preparing());
        if(service.admitted || interactive || !ps2::renderer::gpu::scheduled_picture_available())demand.admitted();
        const bool ready=interactive || ps2::renderer::gpu::scene_requested();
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
        const auto t1=g_waits.on ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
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
        if (g_waits.on) {
            g_waits.working.store(g_waits.working.load() + std::chrono::duration<double, std::milli>(t1 - t0).count());
            if (idle) g_waits.idle.store(g_waits.idle.load() + WaitLog::ms(t1));
        }
        if (trace_window || hitch_history) observed_picture.store(marker,std::memory_order_relaxed);
    });
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        if (want_native_snapshot) ps2::post_present();
        ps2::publish_render_work();
        done.store(true);
        ps2::wake_render_thread();
    });
    std::unique_ptr<ps2::tail_trace::WindowPresentTrace> input_trace;
    if (trace_window)input_trace=std::make_unique<ps2::tail_trace::WindowPresentTrace>();
    while (!done.load(std::memory_order_acquire)) try {
        const auto prior_marker=observed_picture.load(std::memory_order_relaxed);
        const bool trace_prior=trace_window && ps2::tail_trace::includes(prior_marker);
        const auto observed_wake=trace_window || hitch_history ? ps2::render_wake_ticket() : 0;
        const auto poll_begin = trace_slow || trace_prior ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        {
            const ps2::hitch_history::Scope activity("window-poll", "window", prior_marker, observed_wake, 0,
                                                     std::chrono::milliseconds(1));
            sync_present_mode(ps2::window_present_mode());
            if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: the window's own event handling
                const auto p0 = WaitLog::Clock::now();
                poll();
                const double p_ms = WaitLog::ms(p0);
                if (p_ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] window event polling took %.1f ms (around frame %llu)\n", p_ms, static_cast<unsigned long long>(ps2::frames_run()));
            } else {
                poll();
            }
        }
        const auto end=trace_slow || trace_prior ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        if (poll_begin!=WaitLog::Clock::time_point{} && end-poll_begin>=std::chrono::milliseconds(trace_prior ? 1 : 3))
            input_trace->record("window-poll",prior_marker,observed_wake,ps2::render_wake_ticket(),poll_begin,end);
        // Keep the same 4ms input-service cadence. An arriving SDL event wakes
        // the owner immediately and remains in the queue for the regular poll.
        if (!done.load(std::memory_order_acquire)) {
            window_stage("waiting for SDL events");
            // SDL may pump native messages inside the wait. Record prolonged
            // waits separately from time spent delivering dequeued events.
            const ps2::hitch_history::Scope wait("sdl-event-wait","window",prior_marker,4,0,
                                                 std::chrono::milliseconds(8));
            SDL_WaitEventTimeout(nullptr,4);
        }
    } catch (...) {
        std::terminate();
    }
    g_graphics.stop();
    std::fprintf(stderr,"[scene-demand] peak_pending=%llu unshown_sources=%llu\n",
        static_cast<unsigned long long>(peak_pending),static_cast<unsigned long long>(superseded));
    ps2::enter_render_thread(); // Quiescent graphics ownership returns to SDL for final readback and teardown.
    emulation.join();
    // The EE may finish before the render owner consumes its last source.
    // Drain queued sources for the audit/captures without fabricating a
    // source or waiting for a frame that the game did not produce.
    while(drain_diagnostic_sources || ps2::renderer::profile_report_pending()) {
        const auto ticket=ps2::render_wake_ticket();
        sync_present_mode(ps2::window_present_mode());
        poll();
        service_gpu_presentation(g_render_window.load(std::memory_order_acquire));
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

    // The EE can complete another card operation after the close request.
    // Retry from the final quiescent image; never exit successfully on failure.
    while (!ps2::flush_memory_card()) {
        const auto message=quickmenu::player_text(
            "The latest memory card could not be written. Retry after fixing the disk, or explicitly exit without the unsaved progress.",
            "Не удалось записать карту памяти. Исправьте проблему с диском и повторите запись либо выйдите без несохранённого прогресса.");
        const auto retry=quickmenu::player_text("Retry", "Повторить");
        const auto discard=quickmenu::player_text("Exit without saving", "Выйти без сохранения");
        const SDL_MessageBoxButtonData buttons[]={
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT,1,retry.data()},
            {0,0,discard.data()}};
        SDL_MessageBoxData box{};
        box.flags=SDL_MESSAGEBOX_ERROR;box.window=g_window;box.title="Ar Tonelico";
        box.message=message.data();box.numbuttons=2;box.buttons=buttons;
        int choice=-1;
        if (SDL_ShowMessageBox(&box,&choice)==0 && choice==1) continue;
        // A dismissed/failed dialog is an unsuccessful shutdown, not a save.
        std::fprintf(stderr,"[mc] shutdown with unsaved memory card\n");
        result=2;
        break;
    }
    if (ps2::quick_file_shutdown_failed()) {
        result=2;
        const auto message=quickmenu::player_text(
            "File writer did not finish. Pending quick saves/reports may be incomplete.",
            "Запись файлов не завершилась. Последние быстрые сохранения или отчёты могут быть неполными.");
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Ar Tonelico",message.data(),g_window);
    }
    finish_audio();
#if defined(_WIN32)
    if (result == 0) ps2::renderer::gpu::save_vulkan_pipeline_cache();
#endif
    report_presentation_statistics();
    ps2::renderer::gpu::shutdown();
    release_window_cursor();
    if (!key_card_open()) SDL_Quit();  // a key card still open is on a thread inside SDL: the program ends without taking SDL down under it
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
    if (ps2::g_options.on_exit) ps2::g_options.on_exit();  // the host's log copy hands over the last lines before the process ends
    g_frame_log.finish();  // _Exit bypasses the guard in threaded player builds.
    std::fflush(nullptr);
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
    port::complete_embedded_window(result);
#endif
    std::_Exit(result);
}
