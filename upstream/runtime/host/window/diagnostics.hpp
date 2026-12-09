#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
namespace host_window {
void window_stage(const char *name);
void start_window_watchdog();
void show_speed();
void report_presentation_statistics();
void report_presentation_settings();
struct WaitLog {
    using Clock=std::chrono::steady_clock;
    bool on=false;
    Clock::time_point since;
    double post=0, sound=0, seen_working=0, seen_idle=0;
    std::atomic<double> working{0}, idle{0};
    std::uint32_t frames=0;
    void start();
    static double ms(Clock::time_point from);
    void emulation_frame();
};
struct FrameLog {
    static constexpr std::size_t deferred_buffer_size=4*1024*1024;
    std::FILE *file=nullptr;
    std::unique_ptr<char[]> deferred_buffer;
    std::uint64_t last_counter=0, last_prims=0;
    double last_cpu=0, last_ee_ms=0;
    bool start();
    void finish();
    void frame(double wait_window_ms, double wait_sound_ms, double queued_ms);
};
extern WaitLog g_waits;
extern FrameLog g_frame_log;
}
