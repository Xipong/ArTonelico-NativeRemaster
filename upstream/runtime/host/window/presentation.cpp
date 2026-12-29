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

#include "window/scheduled.inl"

namespace host_window {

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

struct WindowDisplay : ScheduledDisplay {
    static constexpr FinalOwner final_owner = FinalOwner::window;
    static constexpr auto publish_tail = ps2::publish_render_work;
    static constexpr const char *snapshot_source = "the native selected picture";

    static bool read_frame(std::vector<std::uint32_t> &pixels, std::uint32_t &w, std::uint32_t &h) {
        return ps2::renderer::display(ps2::renderer::display_picture(), pixels, w, h);
    }

    static PresentationOptions options() {
        PresentationOptions settings;
        settings.defer_log = ps2::os::env("AT1_FRAME_LOG_DEFER_FLUSH_QA") == "1";
        settings.history_ticks = 1;
        settings.before_poll = [] { sync_present_mode(ps2::window_present_mode()); };
        settings.wait_for_render = wait_for_render_event;
        settings.stop_output = stop_output;
        settings.enter_render = [] {
            ps2::enter_render_thread();
#if defined(_WIN32) && defined(PS2_PROFILE)
            register_at1_render_trace_target();
#endif
        };
        settings.after_audio = []([[maybe_unused]] int status) {
#ifdef _WIN32
            if (status == 0) ps2::renderer::gpu::save_vulkan_pipeline_cache();
#endif
        };
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
        settings.complete = port::complete_embedded_window;
#endif
        return settings;
    }

    static bool attach() {
        ps2::at1_scene_capture::configure(ps2::frames_run);
#ifdef _WIN32
        at1::wsl_code_prewarm::DuringShaderInit code_prewarm;
#endif
        g_gpu_present = attach_gpu();
        if (!g_gpu_present) {
            std::fprintf(stderr, "[video] cannot attach the required native GPU drawable\n");
            return false;
        }
        sync_present_mode(ps2::window_present_mode());
#ifdef _WIN32
        code_prewarm.finish();
#endif
        return true;
    }

    static int limit() { return configured_present_fps(); }

    static void post(WindowFrame &frame) {
        const bool tracing = ps2::tail_trace::includes(frame.source);
        frame.post(ps2::post_present, tracing);
        ps2::wake_render_thread();
        if (tracing)
            ps2::tail_trace::event("ee-vblank", frame.source, 0, 0, frame.timing.begin, frame.timing.end);
        ps2::hitch_history::observe(ps2::hitch_history::Counter::ee, frame.source);
    }

    void start(bool want_native_snapshot) {
        const bool want_present_capture = !ps2::os::env("PS2_PRESENT_CAPTURE_FRAMES").empty();
        drain_diagnostic_sources = want_native_snapshot || want_present_capture || !ps2::g_options.frames_dir.empty() ||
            !ps2::os::env("PS2_GPU_SCENE_AUDIT").empty();
        start_scheduled_output();
    }

    void drain() {
        drain_scheduled_output([] { sync_present_mode(ps2::window_present_mode()); });
    }

    static void stop_output() {
        ps2::renderer::gpu::stop_presentation();
        ps2::renderer::gpu::finish_visual_output();
        ps2::disc::report_archive_stats();
        ps2::report_render_statistics();
    }

    static SaveShutdownText save_text() {
        return {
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
    }

    static void release() {
        if (g_gpu_present) ps2::renderer::gpu::shutdown();
        g_gpu_present = false;
        release_window_cursor();
    }

    void report() {
        if (ps2::tail_trace::defer_slow_steps()) ps2::tail_trace::slow_journal().finish(stderr);
        ps2::hitch_history::write(stderr);
        host_presentation::finish_source_ack_route();
#ifdef _WIN32
        LARGE_INTEGER input_frequency{};
        if (at1_input_response::enabled() && QueryPerformanceFrequency(&input_frequency))
            at1_input_response::journal().dump(GetCurrentProcessId(),input_frequency.QuadPart);
#endif
    }
};

} // namespace host_window

#include "window/run.inl"
