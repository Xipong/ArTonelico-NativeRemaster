#include "session.hpp"
#include "audio.hpp"
#include "diagnostics.hpp"
#include "controls.hpp"
#include "ps2/system.hpp"
#include "ps2/os.hpp"
#include "ps2/hitch.hpp"
#include "ps2/video.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include "audio_state.hpp"
#include "../presentation.hpp"
#include "ps2/crash.hpp"
#include "ps2/at1_hitch_history.hpp"
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#endif
#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <csignal>
#include <cerrno>
#include <cstring>
#include <sys/prctl.h>
#include <sys/syscall.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#endif

namespace host_window {

#ifdef __linux__
std::atomic<const char *> g_window_stage{nullptr};
std::atomic<std::int64_t> g_window_stage_since_ns{0};
bool watchdog_enabled() {
    static const bool enabled = !std::getenv("PS2_NO_WATCHDOG");
    return enabled;
}
void window_stage(const char *name) {
    if (!watchdog_enabled()) return;
    g_window_stage_since_ns.store(ps2::hitch::now_ns(), std::memory_order_relaxed);
    g_window_stage.store(name, std::memory_order_release);
}
#else
void window_stage(const char *) {}
#endif
double process_cpu_seconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME &t) { return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
#endif
}

double resident_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
    return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

void show_speed() {
    static std::uint64_t start = 0;
    static double cpu_start = 0.0;
    static host_presentation::Snapshot seen;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (!start) {
        start = now;
        cpu_start = process_cpu_seconds();
        seen = host_presentation::boundary.snapshot();
    }
    const double seconds = static_cast<double>(now - start) / static_cast<double>(SDL_GetPerformanceFrequency());
    if (seconds < 1.0) return;
    const auto current = host_presentation::boundary.snapshot();
    const double cpu = process_cpu_seconds();
    const auto gaps = current.intervals-seen.intervals;
    char frame[160] = "present dt n/a";
    if (gaps) std::snprintf(frame,sizeof frame,"present dt %.1f ms; recent %zu median/p95/p99/max %.1f/%.1f/%.1f/%.1f",(current.interval_ms-seen.interval_ms)/gaps,current.recent_intervals,current.median_ms,current.p95_ms,current.p99_ms,current.max_ms);
    char title[384],present_rate[64];
    std::snprintf(present_rate,sizeof present_rate,"present %.1f FPS",double(current.presents-seen.presents)/seconds);
    const double queued = queued_ms();
    char stretched[40] = "";
    if (g_pipe && g_pipe->tempo() < 0.995) std::snprintf(stretched, sizeof stretched, ", stretched x%.1f", 1.0 / g_pipe->tempo());
    // Process CPU seconds/wall seconds is occupied CPU CORES, not machine load.
    std::snprintf(title, sizeof title, "EE/vblank %.1f Hz | %s | %s | CPU %.2f cores | RAM %.0f MB | audio %.0f ms%s",
                  double(current.ee-seen.ee)/seconds,present_rate,frame,
                  (cpu-cpu_start)/seconds,resident_mb(),queued,stretched);
    set_speed_title(title);
    start = now;
    seen = current;
    cpu_start = cpu;
}

WaitLog g_waits;
FrameLog g_frame_log;
void WaitLog::start() {
    on = std::getenv("PS2_PRESENT_LOG") != nullptr;
    if (on) since = Clock::now();
}

double WaitLog::ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }

void WaitLog::emulation_frame() {
    if (++frames < 60) return;
    const auto now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - since).count();
    const auto total_working = working.load(std::memory_order_relaxed);
    const auto total_idle = idle.load(std::memory_order_relaxed);
    std::fprintf(stderr, "[waits] %.1f frames/s; emulation thread per frame: publishing source %.2f ms, pacing sound %.2f ms; graphics thread per second: rendering %.0f ms, no work %.0f ms\n",
                 frames / seconds, post / frames, sound / frames, (total_working - seen_working) / seconds, (total_idle - seen_idle) / seconds);
    since = now;
    post = sound = 0;
    seen_working = total_working;
    seen_idle = total_idle;
    frames = 0;
}

bool FrameLog::start() {
    // The embedded player clears inherited PS2_* before invoking the game.
    // Do not inspect the environment or touch files during static initialization.
    const std::string path = ps2::os::env("PS2_FRAME_LOG");
    if (path.empty()) return true;
    file = ps2::os::open(path, "wx");
    if (!file) {
        std::fprintf(stderr, "[frame-timing] cannot create a new timing log\n");
        return false;
    }
    if (ps2::os::env("AT1_FRAME_LOG_DEFER_FLUSH_QA") == "1") {
        deferred_buffer = std::make_unique_for_overwrite<char[]>(deferred_buffer_size);
        if (std::setvbuf(file, deferred_buffer.get(), _IOFBF, deferred_buffer_size) != 0) {
            std::fprintf(stderr, "[frame-timing] cannot set the QA timing buffer\n");
            finish();
            return false;
        }
        std::fputs("[frame-timing] QA deferred disk flush enabled\n", stderr);
    }
    last_counter = last_prims = 0;
    last_cpu = last_ee_ms = 0;
    std::fprintf(file, "frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes audio_ms ee_cpu_ms\n");
    return true;
}

void FrameLog::finish() {
    if (file) std::fclose(file);
    file = nullptr;
    deferred_buffer.reset();
}

void FrameLog::frame(double wait_window_ms, double wait_sound_ms, double queued_ms) {
    const std::uint64_t now = SDL_GetPerformanceCounter();
    const double cpu = process_cpu_seconds();
    const double ee_ms = ps2::hitch::thread_cpu_ms();
    const std::uint64_t prims = ps2::primitives_drawn();
    const auto source = ps2::frames_run();
    if (last_counter) {
        const ps2::hitch_history::Scope row("frame-log-row", "ee", source, 0, 0, std::chrono::milliseconds(1));
        const double ee_delta_ms = last_ee_ms > 0 && ee_ms >= last_ee_ms ? ee_ms - last_ee_ms : -1;
        std::fprintf(file, "%llu %.2f %.2f %.2f %.2f %llu %.0f %.3f\n", static_cast<unsigned long long>(source),
                     static_cast<double>(now - last_counter) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()), (cpu - last_cpu) * 1000.0,
                     wait_window_ms, wait_sound_ms, static_cast<unsigned long long>(prims >= last_prims ? prims - last_prims : 0), queued_ms, ee_delta_ms);
    }
    last_counter = now;
    last_cpu = cpu;
    last_ee_ms = ee_ms;
    last_prims = prims;
    if (!deferred_buffer && source % 60 == 0) {
        const ps2::hitch_history::Scope flush("frame-log-flush", "ee", source, 0, 0, std::chrono::milliseconds(1));
        std::fflush(file);
    }
}
#ifdef __linux__
// A window run whose game stops (no new frame) used to stay silent: the owner closed the window, nothing answered, the compositor's
// "not responding" window killed the process, and the log ended without a word about where the threads were. This watches the frame
// counter; after kWatchdogSeconds without a new frame it writes one line and the stack of every thread (each thread is sent SIGUSR2 and
// writes its own, which is what the unwinder needs), once per stall. Nothing here touches the game.
namespace {
constexpr int kWatchdogSeconds = 10;
std::atomic<int> g_stack_done{0};

void write_number(long long value) {
    char digits[24];
    int n = 0;
    unsigned long long v = value < 0 ? 0ull : static_cast<unsigned long long>(value);
    do digits[n++] = static_cast<char>('0' + v % 10);
    while ((v /= 10) && n < 23);
    char text[24];
    for (int i = 0; i < n; ++i) text[i] = digits[n - 1 - i];
    ssize_t ignored = write(2, text, static_cast<std::size_t>(n));
    (void)ignored;
}

void on_stack_request(int) {
    const int saved = errno;
    char name[32] = {};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    ssize_t ignored = write(2, "[watchdog] thread ", 18);
    write_number(syscall(SYS_gettid));
    ignored = write(2, " (", 2);
    ignored = write(2, name, std::strlen(name));
    ignored = write(2, "):\n", 3);
    (void)ignored;
#ifdef __GLIBC__
    void *frames[48];
    const int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
#endif
    g_stack_done.fetch_add(1);
    errno = saved;
}

void report_threads(std::uint64_t frame, int stalled_seconds) {
    std::fprintf(stderr, "[watchdog] no new frame for %d s (stuck at frame %llu); the stack of every thread, as addresses in ps2run (addr2line -f -C -e ps2run <address>):\n", stalled_seconds,
                 static_cast<unsigned long long>(frame));
    if (const char *loop = g_window_stage.load(std::memory_order_acquire))
        std::fprintf(stderr, "[watchdog] the window thread's loop has been in \"%s\" for %.1f s\n", loop,
                     static_cast<double>(ps2::hitch::now_ns() - g_window_stage_since_ns.load(std::memory_order_relaxed)) / 1e9);
    if (key_card_state() == 1) std::fprintf(stderr, "[watchdog] the key card is open (its box runs on a thread of its own)\n");
    std::fflush(stderr);
    const pid_t self = getpid();
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task", error)) {
        const long tid = std::strtol(entry.path().filename().string().c_str(), nullptr, 10);
        if (tid <= 0 || tid == syscall(SYS_gettid)) continue;
        const int before = g_stack_done.load();
        if (syscall(SYS_tgkill, self, tid, SIGUSR2) != 0) continue;
        for (int waited = 0; g_stack_done.load() == before && waited < 500; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (g_stack_done.load() == before) std::fprintf(stderr, "[watchdog] thread %ld did not answer in 1 s (blocked inside the kernel)\n", tid);
    }
}

void watchdog() {
    ps2::crash::enter_thread(ps2::crash::Thread::Watchdog);
    std::signal(SIGUSR2, on_stack_request);
#ifdef __GLIBC__
    void *warm[2];
    backtrace(warm, 2);  // loads the unwinder now, not inside the handler
#endif
    std::uint64_t seen = ps2::frames_run();
    auto since = std::chrono::steady_clock::now();
    bool reported = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::uint64_t frame = ps2::frames_run();
        const auto now = std::chrono::steady_clock::now();
        const int stalled = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - since).count());
        if (menu_holding()) since = now;  // the game waits for the quick menu: no stall
        if (frame != seen) {
            if (reported) std::fprintf(stderr, "[watchdog] the game runs again at frame %llu after %d s\n", static_cast<unsigned long long>(frame), stalled);
            seen = frame;
            since = now;
            reported = false;
        } else if (!reported && stalled >= kWatchdogSeconds) {
            reported = true;
            report_threads(frame, stalled);
        }
    }
}
}  // namespace
#endif
void report_presentation_statistics() {
    const auto s = host_presentation::boundary.snapshot();
    std::fprintf(stderr, "[window-stats] ee=%llu presents=%llu failed=%llu capped=%llu intervals=%llu interval_total_ms=%.3f p95_ms=%.3f max_ms=%.3f median_ms=%.3f p99_ms=%.3f recent_intervals=%zu session_max_ms=%.3f\n",
                 static_cast<unsigned long long>(s.ee), static_cast<unsigned long long>(s.presents),
                 static_cast<unsigned long long>(s.failed), static_cast<unsigned long long>(s.capped),
                 static_cast<unsigned long long>(s.intervals), s.interval_ms, s.p95_ms, s.max_ms,
                 s.median_ms, s.p99_ms, s.recent_intervals, s.session_max_ms);
    if (s.deadline_samples)
        std::fprintf(stderr, "[present-deadline] recent_slots=%zu late_p95_ms=%.3f late_p99_ms=%.3f resyncs=%llu\n",
                     s.deadline_samples, s.deadline_p95_ms, s.deadline_p99_ms,
                     static_cast<unsigned long long>(s.deadline_resyncs));
}

void report_presentation_settings() {
    const int display=g_window ? SDL_GetWindowDisplayIndex(g_window) : -1;
    SDL_DisplayMode display_mode{};
    const int display_hz=display>=0 && SDL_GetCurrentDisplayMode(display,&display_mode)==0 ? display_mode.refresh_rate : 0;
    std::fprintf(stderr,"[present-settings] requested_cap=%d desktop_mode_hz=%d owner_history_ticks=1\n",
                 configured_present_fps(),display_hz);
}

void start_window_watchdog() {
#ifdef __linux__
    if(watchdog_enabled())std::thread(watchdog).detach();
#endif
}

} // namespace host_window
