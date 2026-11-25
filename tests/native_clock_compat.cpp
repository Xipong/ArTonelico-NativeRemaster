// Include the production owner to inspect its private serialized thread state.
// No copy of the retired picture-hold scheduler is used by this fixture.
#include "kernel.cpp"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <string_view>

namespace {
using namespace ps2;
using namespace ps2::kernel;
constexpr std::size_t legacy_bytes = 1 + 8 + 8 + 4;
constexpr std::uint32_t sentinel = 0xc17382a4;

std::vector<std::uint8_t> snapshot(unsigned version) {
    ps2::state::Writer stream;
    stream.set_version(version);
    ps2::kernel::state(stream);
    return stream.out;
}

void restore(std::vector<std::uint8_t> bytes, unsigned version) {
    const auto n = bytes.size();
    bytes.resize(n + sizeof sentinel);
    std::memcpy(bytes.data() + n, &sentinel, sizeof sentinel);
    ps2::state::Reader stream(bytes.data(), bytes.size());
    stream.set_version(version);
    ps2::kernel::state(stream);
    std::uint32_t next{};
    stream.pod(next);
    assert(next == sentinel); // the following state section keeps its offset
}

void state_cases() {
    reset();
    start_main_thread(0x100000, 0, 0, 0);
    Thread waiting{};
    waiting.id = 2;
    waiting.status = kWait;
    waiting.wait = kWaitSema;
    waiting.wait_id = 17;
    waiting.context.pc = 0x102030;
    waiting.context.r[2].d[0] = 0x123456789abcdef0;
    g_threads.emplace(2, waiting);
    const auto native_v9 = snapshot(9), native_v10 = snapshot(10);
    assert(native_v10.size() == native_v9.size() + legacy_bytes);
    assert(std::equal(native_v9.begin(), native_v9.end(), native_v10.begin()));
    assert(std::all_of(native_v10.end() - legacy_bytes, native_v10.end(), [](auto b) { return b == 0; }));
    for (const auto version : {9u, 10u}) {
        const auto &native = version == 9 ? native_v9 : native_v10;
        restore(native, version);
        assert(snapshot(version) == native);
        assert(g_threads.at(2).wait == kWaitSema && g_threads.at(2).wait_id == 17);
    }

    // The old wire enum value and scheduler metadata are recorded explicitly;
    // ordinary game waits and the held thread's registers remain independent.
    auto &held = g_threads.at(2);
    held.wait = static_cast<WaitType>(3);
    held.wait_id = 900000;
    Thread suspended = held;
    suspended.id = 3;
    suspended.status = kWaitSuspend;
    g_threads.emplace(3, suspended);
    Thread ordinary = waiting;
    ordinary.id = 4;
    g_threads.emplace(4, ordinary);
    auto legacy = snapshot(10);
    auto *tail = legacy.data() + legacy.size() - legacy_bytes;
    tail[0] = 1;
    const std::uint64_t last = 40, until = 900000;
    const std::int32_t owner = 2;
    std::memcpy(tail + 1, &last, 8);
    std::memcpy(tail + 9, &until, 8);
    std::memcpy(tail + 17, &owner, 4);
    restore(legacy, 10);
    assert(g_threads.at(2).status == kReady && g_threads.at(2).wait == kWaitNone && !g_threads.at(2).wait_id);
    assert(g_threads.at(3).status == kSuspend && g_threads.at(3).wait == kWaitNone && !g_threads.at(3).wait_id);
    assert(g_threads.at(2).context.pc == waiting.context.pc);
    assert(g_threads.at(2).context.r[2].d[0] == waiting.context.r[2].d[0]);
    assert(g_threads.at(4).status == kWait && g_threads.at(4).wait == kWaitSema && g_threads.at(4).wait_id == 17);
    const auto migrated = snapshot(10);
    assert(migrated.size() == legacy.size());
    assert(std::all_of(migrated.end() - legacy_bytes, migrated.end(), [](auto b) { return b == 0; }));

    // A display diagnostic cannot insert an extra wait or scheduling request.
    g_reschedule = false;
    pace_picture();
    on_vblank_start();
    assert(!g_reschedule && g_threads.at(1).status == kRun);
    assert(g_threads.at(2).status == kReady && g_threads.at(4).wait == kWaitSema);

    bool refused = false;
    legacy.pop_back();
    try {
        ps2::state::Reader truncated(legacy.data(), legacy.size());
        truncated.set_version(10);
        ps2::kernel::state(truncated);
    } catch (const std::runtime_error &) { refused = true; }
    assert(refused);
    std::puts("PASS native kernel state wire layout, legacy hold migration and diagnostic-only display boundary");
}
}

int main(int argc, char **argv) {
    if (argc == 1) {
        state_cases();
        return 0;
    }
    assert(argc == 3);
    ps2::g_options.replay_path = argv[2];
    const bool expected = std::string_view(argv[1]) == "accept";
    assert(ps2::replay_begin() == expected);
    assert(ps2::replay_active() == expected);
    std::puts("PASS native replay clock compatibility");
}
