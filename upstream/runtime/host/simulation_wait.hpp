#pragma once

#include <algorithm>
#include <cstdint>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace host_simulation {
// Use only the last 250 us for active waiting. The clock that supplied the
// deadline remains authoritative; timer delivery and scheduling can be late.
constexpr double kFinalWait100ns = 2500.0;

template <typename Counter, typename Block, typename Relax, typename Interrupted>
bool try_wait_for_deadline(std::uint64_t target, std::uint64_t frequency,
                           Counter counter, Block block, Relax relax, Interrupted interrupted) {
    for (;;) {
        if (interrupted()) return true;
        const auto now = counter();
        if (now >= target) return true;
        const double remaining = static_cast<double>(target - now) * 10'000'000.0 / frequency;
        if (remaining <= kFinalWait100ns) {
            relax();
        } else {
            // Use a nonzero relative interval, with bounded conversion even
            // if an out-of-range deadline is supplied. Resample after waking.
            const auto duration = static_cast<std::int64_t>(
                std::clamp(remaining - kFinalWait100ns, 1.0, 10'000'000.0));
            if (!block(duration)) return false;
        }
    }
}

template <typename Counter, typename Block, typename Relax>
bool try_wait_for_deadline(std::uint64_t target, std::uint64_t frequency,
                           Counter counter, Block block, Relax relax) {
    return try_wait_for_deadline(target, frequency, counter, block, relax, [] { return false; });
}

// The original SDL-style wait, used on other platforms or if the native
// timer is unavailable. Recompute the remainder, including on API failure.
template <typename Counter, typename Delay, typename Yield>
void wait_for_deadline_fallback(std::uint64_t target, std::uint64_t frequency,
                                Counter counter, Delay delay, Yield yield) {
    for (;;) {
        const auto now = counter();
        if (now >= target) return;
        const double left_ms = static_cast<double>(target - now) * 1000.0 / frequency;
        if (left_ms > 2.0) delay(static_cast<std::uint32_t>(left_ms - 1.5));
        else yield();
    }
}

#ifdef _WIN32
class DeadlineTimer {
public:
    DeadlineTimer() : handle_(CreateWaitableTimerExW(nullptr, nullptr,
        0x00000002,  // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803+)
        TIMER_MODIFY_STATE | SYNCHRONIZE)) {}
    DeadlineTimer(const DeadlineTimer&) = delete;
    DeadlineTimer& operator=(const DeadlineTimer&) = delete;
    ~DeadlineTimer() { if (handle_) CloseHandle(handle_); }

    bool available() const noexcept { return handle_ != nullptr; }

    bool block(std::int64_t duration_100ns, HANDLE wake = nullptr) {
        if (!handle_) return false;
        LARGE_INTEGER due;
        due.QuadPart = -duration_100ns;
        if (SetWaitableTimer(handle_, &due, 0, nullptr, nullptr, FALSE)) {
            if (!wake && WaitForSingleObject(handle_, INFINITE) == WAIT_OBJECT_0) return true;
            if (wake) {
                // Wake first: a source/worker signal takes priority when both
                // objects become ready before the render owner is scheduled.
                const HANDLE waits[]{wake,handle_};
                const auto result = WaitForMultipleObjects(2,waits,FALSE,INFINITE);
                if (result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0+1) return true;
            }
        }
        // On failure stop retrying this backend on this thread.
        CloseHandle(handle_);
        handle_ = nullptr;
        return false;
    }

private:
    HANDLE handle_;
};

template <typename Counter>
bool try_wait_for_windows_deadline(std::uint64_t target, std::uint64_t frequency, Counter counter) {
    return try_wait_for_deadline(target, frequency, counter, [](std::int64_t duration) {
        // Start lazily. The calling thread owns its own deadline timer.
        thread_local DeadlineTimer timer;
        return timer.block(duration);
    }, [] { YieldProcessor(); });
}
#endif
}
