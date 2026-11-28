#include "load_stats.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <type_traits>
int main() {
    using namespace ps2::cost;
    EeMeter meter;
    meter.snapshot(100);
    const auto outer = meter.enter(kEeDispatch, 110);
    const auto inner = meter.enter(kEeSyscall, 130);
    const auto active = meter.snapshot(160);
    assert(active.ns[kEeOutside] == 10 && active.ns[kEeDispatch] == 20 && active.ns[kEeSyscall] == 30);
    const auto repeated = meter.snapshot(160);
    for (int i=0;i<kEeParts;++i) assert(active.ns[i] == repeated.ns[i]);
    meter.leave(inner, 180);
    meter.leave(outer, 200);
    auto closed = meter.snapshot(210);
    assert(closed.ns[kEeOutside] == 20 && closed.ns[kEeDispatch] == 40 && closed.ns[kEeSyscall] == 50);
    assert(closed.count[kEeDispatch] == 1 && closed.count[kEeSyscall] == 1);
    const auto event1 = meter.enter(kEeEvents, 220);
    const auto event2 = meter.enter(kEeEvents, 230);
    meter.leave(event2, 240);meter.leave(event1, 250);
    closed = meter.snapshot(260);
    assert(closed.ns[kEeEvents] == 30 && closed.count[kEeEvents] == 2);
    std::uint64_t total = 0;for (const auto n:closed.ns)total+=n;
    assert(total == 160); // No lost active scope or double-counted nested bucket.
    static_assert(!std::is_copy_constructible_v<EeScope> && !std::is_copy_assignable_v<EeScope>);
    {
        const EeScope dispatch(kEeDispatch);
        { const EeScope event(kEeEvents); }
        try { const EeScope syscall(kEeSyscall);throw 1; } catch(int) {}
    }
    const auto actual = ee_snapshot();
    if (g_on) {
        assert(actual.count[kEeDispatch] == 1 && actual.count[kEeEvents] == 1 && actual.count[kEeSyscall] == 1);
        const auto prior = g_ee.enter(kEeEvents, ee_now_ns());
        assert(prior == kEeOutside);g_ee.leave(prior, ee_now_ns());
    } else {
        for (const auto n:actual.ns)assert(n == 0);
        for (const auto n:actual.count)assert(n == 0);
    }
    std::printf("{\"status\":\"passed\",\"enabled\":%s,\"deterministic_timeline_ns\":160,\"active_snapshot\":true,\"nested_exclusive\":true,\"exception_restore\":true}\n",g_on?"true":"false");
}
