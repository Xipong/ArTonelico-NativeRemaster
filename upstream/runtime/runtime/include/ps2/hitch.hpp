#pragma once

// PS2_HITCH_LOG=<ms> enables slow host, render, disc and audio diagnostics.
#include <chrono>
#include <cstdint>
#include <cstdlib>

namespace ps2::hitch {

inline double threshold_ms() {
    static const double value = [] {
        const char *text = std::getenv("PS2_HITCH_LOG");
        if (!text || !*text) return 0.0;
        const double ms = std::atof(text);
        return ms <= 1.0 ? 30.0 : ms;
    }();
    return value;
}

inline bool on() {
    static const bool value = threshold_ms() > 0.0;
    return value;
}

using Clock = std::chrono::steady_clock;

inline double ms_since(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }

inline std::int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

// CPU time (user + kernel) this thread has used, in milliseconds (defined in render/queue.cpp, which has the Windows header). Windows counts
// it in clock ticks of about 15.6 ms, so it only says "the thread was running the whole time" or "it was not" for steps of 50 ms and more.
double thread_cpu_ms();

}  // namespace ps2::hitch
