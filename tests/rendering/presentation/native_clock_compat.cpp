// Include the production owner to inspect its private serialized thread state.
#include "kernel.cpp"

#include <cassert>
#include <cstring>
#include <string_view>

namespace {
using namespace ps2;
using namespace ps2::kernel;
constexpr std::uint32_t sentinel = 0xc17382a4;

std::vector<std::uint8_t> snapshot() {
    ps2::state::Writer stream;
    ps2::kernel::state(stream);
    return stream.out;
}

void restore(std::vector<std::uint8_t> bytes) {
    const auto n = bytes.size();
    bytes.resize(n + sizeof sentinel);
    std::memcpy(bytes.data() + n, &sentinel, sizeof sentinel);
    ps2::state::Reader stream(bytes.data(), bytes.size());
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
    auto saved = snapshot();
    g_threads.clear();
    restore(saved);
    assert(snapshot() == saved);
    assert(g_threads.at(2).wait == kWaitSema && g_threads.at(2).wait_id == 17);
    assert(g_threads.at(2).context.pc == waiting.context.pc);
    assert(g_threads.at(2).context.r[2].d[0] == waiting.context.r[2].d[0]);

    g_reschedule = false;
    pace_picture();
    on_vblank_start();
    assert(!g_reschedule && g_threads.at(1).status == kRun);
    assert(g_threads.at(2).status == kWait && g_threads.at(2).wait == kWaitSema);

    bool refused = false;
    saved.pop_back();
    try {
        ps2::state::Reader truncated(saved.data(), saved.size());
        ps2::kernel::state(truncated);
    } catch (const std::runtime_error &) { refused = true; }
    assert(refused);
    std::puts("PASS native kernel state wire layout and diagnostic-only display boundary");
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
