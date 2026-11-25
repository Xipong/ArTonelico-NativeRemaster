// Standalone probe: compile as -mwindows -municode with the project SDL2
// DLL, then pass an output text path. No SDL_Init, window, audio or timer-period
// override. Alternate equal-duration observations of the old and new waits.
#include "simulation_wait.hpp"
#include <SDL.h>
#include <array>
#include <cstdio>
#include <thread>

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    FILE* report = _wfopen(argv[1], L"w");
    if (!report) return 2;

    constexpr std::size_t count = 30;
    constexpr int durations_us[] = {11000, 13370, 14600, 15000, 16000};
    std::array<std::array<double, count>, 2> late_ms{};
    std::array<ULONG64, 2> cycles{};
    bool native_available = true;
    unsigned early = 0;
    const auto frequency = SDL_GetPerformanceFrequency();
    for (std::size_t i = 0; i < count; ++i) {
        for (unsigned j = 0; j < 2; ++j) {
            const auto mode = (i + j) % 2;
            ULONG64 before = 0, after = 0;
            QueryThreadCycleTime(GetCurrentThread(), &before);
            const auto target = SDL_GetPerformanceCounter() +
                durations_us[i % std::size(durations_us)] * frequency / 1'000'000;
            if (mode == 0) {
                host_simulation::wait_for_deadline_fallback(target, frequency, SDL_GetPerformanceCounter,
                                                           SDL_Delay, std::this_thread::yield);
            } else if (!host_simulation::try_wait_for_windows_deadline(target, frequency, SDL_GetPerformanceCounter)) {
                native_available = false;
            }
            const auto now = SDL_GetPerformanceCounter();
            QueryThreadCycleTime(GetCurrentThread(), &after);
            cycles[mode] += after - before;
            if (now < target) ++early;
            else late_ms[mode][i] = static_cast<double>(now - target) * 1000.0 / frequency;
        }
        if (!native_available) break;
    }

    SDL_version version{};
    SDL_GetVersion(&version);
    std::fprintf(report, "SDL=%u.%u.%u frequency=%llu native_available=%d early=%u\n",
                 unsigned(version.major), unsigned(version.minor), unsigned(version.patch),
                 static_cast<unsigned long long>(frequency), native_available, early);
    if (native_available) {
        for (unsigned mode = 0; mode < 2; ++mode) {
            auto& times = late_ms[mode];
            std::sort(times.begin(), times.end());
            std::fprintf(report, "%s n=%zu p50=%.4f p95=%.4f max=%.4f ms late_ge_1ms=%td thread_cycles=%llu\n",
                         mode ? "waitable" : "SDL", count, (times[count / 2 - 1] + times[count / 2]) / 2,
                         times[(count * 95 + 99) / 100 - 1], times.back(),
                         std::count_if(times.begin(), times.end(), [](double value) { return value >= 1.0; }),
                         cycles[mode]);
        }
    }
    std::fclose(report);
    return native_available && !early ? 0 : 1;
}
