#include "iop/kernel.hpp"
#include <optional>

namespace ps2::iop::kernel {
namespace {

// Additional ordinals are only exposed when the installed module set
// and its checkpoint representation support them. The base exports are common.
constexpr bool has_dynamic_modules = false;

// The scheduler stores the two callback words directly.
Job alarm_job(std::uint32_t handler, std::uint32_t argument) {
    return {kJobAlarm, handler, argument};
}
std::optional<Job> take_alarm(const Job &job) { return job; }
void cancel_alarm_jobs(std::uint32_t handler, std::uint32_t argument) { cancel_alarms(handler, argument); }
void reset_alarm_jobs() {} // The scheduler owns all pending alarm jobs.

}
}

#include "iop/library_services.inl"

namespace ps2::iop::kernel {

void libs_state(ps2::state::Stream &s) {
    sync_objects(s);
    for (auto &queue : g_vblank_waiters) s.vec(queue);
    s.map(g_hard_timers);
    s.fields(g_next_object, g_next_hard_timer, g_dma_direction);
}

}
