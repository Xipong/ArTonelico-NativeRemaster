#include "queue.hpp"
#include <bit>
#include <stdexcept>
#include <utility>
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <ctime>

#include "render/queue_wait.hpp"
#include "render/queue_stats.hpp"
#ifdef _WIN32
#include "simulation_wait.hpp"
#endif

namespace ps2::renderer::queue {

namespace {


Ring g_render;
thread_local Role g_role = Role::Emulation;

}

#include "render/ring_wait.inl"
#include "render/ring_deadline.inl"

Ring &render() { return g_render; }
Role &role() { return g_role; }

bool active() { return g_render.active(); }

namespace {
enum class JournalEffect { none, invalidate, observe };
constexpr JournalEffect journal_effect(Type type) noexcept {
    switch (type) {
    case kState: case kNativeCapture: case kProfileBoundary: case kReportPicture:
        return JournalEffect::observe;
    case kReset: case kSoftReset: case kWorldEpoch: case kAuthoredScene:
    case kRestoreDisplay: case kNativeDialogue:
        return JournalEffect::invalidate;
    default: return JournalEffect::none;
    }
}
}

#include "ps2/scene_journal_impl.inl"

// The ring is full: publish what is written (the consumer must see it to make room) and sleep until the tail reaches `until_tail`.
// The consumer checks producer_waiting_ after each pop with a plain load (no fence there), and with a seq_cst one whenever it finds the
// ring empty or goes to sleep; a wake missed between the two costs at most the 1 ms the sleep is bounded by, and needs the whole ring
// unread.
void Ring::wait_for_space(std::uint64_t until_tail) {
    const char *route = this != &g_render ? "private-ring" :
        g_role == Role::Emulation ? "ee-to-render" : "render-loopback";
    const hitch_history::Scope pressure("producer-backpressure", route, 0, until_tail, write_);
    const bool stats = this == &g_render && qs_on();
    const bool trace = tail_trace::defer_slow_steps();
    const auto begin = stats || trace ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    await_tail(until_tail);
    if (!stats && !trace) return;
    const auto end = tail_trace::Clock::now();
    if (stats) {
        auto &q = g_qs;
        q.full_waits.fetch_add(1);
        q.full_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(end-begin).count());
    }
    if (trace && end-begin >= std::chrono::milliseconds(1)) {
        // Producer pressure is not a source frame or GPU execution interval.
        // Correlate its monotonic interval with frame ACKs after capture.
        tail_trace::slow_journal().add("producer-backpressure",route,0,0,0,begin,end);
    }
}

}
