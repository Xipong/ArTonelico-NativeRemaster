#pragma once
#include "../simulation_clock.hpp"
#include <chrono>
#include <cstdint>
namespace host_window {
extern host_simulation::Clock g_simulation_clock;
struct TimedSourcePost {
    using Clock=std::chrono::steady_clock;
    std::uint64_t source;
    bool measure;
    Clock::time_point &begin, &end;
    void post(std::uint64_t target=0, std::uint64_t frequency=0) const;
};
void pace(const TimedSourcePost &source);
void hold_for_menu();
}
