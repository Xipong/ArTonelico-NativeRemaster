// Real queue publication and renderer command handlers around controlled GPU
// completion and scene state. No surface or driver is needed for this boundary.
#define PS2_GPU 1
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/state.hpp"
#include "queue.hpp"

#include <cassert>
#include <string_view>
#include <thread>

namespace ps2 {
std::uint64_t frame_count() { return 1; }

namespace renderer {

std::atomic<unsigned> entered{}, released{}, completed{};
unsigned last_draw{};
bool gpu_on() { return true; }
void flush_and_wait();

void wait_for_at_least(std::atomic<unsigned> &counter, unsigned target) {
    auto seen = counter.load();
    while (seen < target) {
        counter.wait(seen);
        seen = counter.load();
    }
}

namespace gpu {
void wait_idle() {
    assert(queue::role() == queue::Role::Render);
    const auto turn = entered.fetch_add(1) + 1;
    entered.notify_one();
    assert(last_draw == turn);
    wait_for_at_least(released, turn);
    if (turn == 4) throw std::runtime_error("controlled GPU idle failure");
}
}

void render_state(ps2::state::Stream &s) {
    flush_and_wait(); // The owner waits on the GPU directly during state I/O.
    s.pod(last_draw);
}

/* CONTROL_OWNER */

void consume_commands() {
    queue::role() = queue::Role::Render;
    auto &ring = queue::render();
    for (unsigned turn = 1; turn <= 5; ++turn) {
        queue::Header h{};
        const std::uint8_t *payload = nullptr;
        while (!ring.peek(h, payload)) ring.wait_for_work(100);
        assert(h.type == queue::kWorldScene && h.arg0 == turn);
        last_draw = h.arg0;
        ring.pop(h);
        while (!ring.peek(h, payload)) ring.wait_for_work(100);
        assert(h.type == (turn == 2 || turn == 3 ? queue::kState : queue::kFlush));
        switch (h.type) {
        /* CONTROL_DISPATCH */
        default: assert(false);
        }
        ring.pop(h);
    }
    assert(last_draw == 5 && ring.empty());
}

void produce_commands() {
    auto &ring = queue::render();
    ps2::state::Writer saved;
    for (unsigned turn = 1; turn <= 5; ++turn) {
        ring.hold();
        queue::post(queue::kWorldScene, turn, 0, nullptr, 0);
        bool failed = false;
        try {
            if (turn == 2) {
                state(saved);
            } else if (turn == 3) {
                ps2::state::Reader restore(saved.out.data(), saved.out.size());
                state(restore);
                assert(last_draw == 2);
            } else {
                flush_and_wait();
            }
        } catch (const std::runtime_error &error) {
            assert(std::string_view(error.what()) == "controlled GPU idle failure");
            failed = true;
        }
        assert(failed == (turn == 4));
        completed.store(turn);
    }
}

} // namespace renderer
} // namespace ps2

int main() {
    using namespace ps2::renderer;
    queue::render().start(4096);
    std::thread render(consume_commands);
    std::thread ee(produce_commands);
    for (unsigned turn = 1; turn <= 5; ++turn) {
        wait_for_at_least(entered, turn);
        assert(completed.load() == turn - 1);
        released.store(turn);
        released.notify_one();
    }
    ee.join();
    render.join();
    assert(completed.load() == 5);
}
