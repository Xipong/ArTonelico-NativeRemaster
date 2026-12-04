#include "at1_presentation_exchange.hpp"
#include "at1_presented_history.hpp"
#include <atomic>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <thread>

struct Source {
    std::uint64_t frame{}, identity{};
};
struct Receipt {
    bool success{}, viewport_matches{};
};

static void exchange() {
    using Exchange = ps2::at1_input::PresentationExchange<Source, Receipt, 3>;
    Exchange flow;
    Exchange::Batch batch;
    auto submit = [&](unsigned frame, unsigned identity, unsigned limit = 3) {
        auto *source = flow.submit(frame, limit);
        if (source) source->identity = identity;
        return source != nullptr;
    };
    assert(submit(10, 100) && submit(11, 200));
    assert(!submit(12, 300, 2));
    assert(submit(12, 300) && !submit(13, 400));
    assert(!flow.acknowledge(99, 0, {true, true}));
    assert(!flow.has_acknowledged());
    assert(flow.acknowledge(11, 0, {false, true}));
    assert(!flow.acknowledge(10, 0, {true, true}));
    auto ready = flow.drain(batch);
    assert(ready.size() == 1 && ready[0].source->frame == 11 && ready[0].source->identity == 200);
    assert(!ready[0].receipt.success && ready[0].receipt.viewport_matches);
    assert(!flow.has_acknowledged());

    // The skipped source cannot be acknowledged after 11. It must not consume
    // one of the three slots forever. A full new batch can now complete.
    assert(submit(13, 400) && submit(14, 500));
    assert(flow.acknowledge(12, 0, {true, false}));
    assert(flow.acknowledge(13, 0, {true, true}));
    assert(flow.acknowledge(14, 0, {false, false}));
    ready = flow.drain(batch);
    assert(ready.size() == 3);
    assert(ready[0].source->identity == 300 && ready[0].receipt.success && !ready[0].receipt.viewport_matches);
    assert(ready[1].source->identity == 400 && ready[1].receipt.success && ready[1].receipt.viewport_matches);
    assert(ready[2].source->identity == 500 && !ready[2].receipt.success && !ready[2].receipt.viewport_matches);
    assert(!flow.acknowledge(14, 0, {true, true}) && flow.drain(batch).empty());

    for (unsigned n = 0; n < 1000; ++n) {
        const unsigned first = 100 + 3 * n;
        for (unsigned i = 0; i < 3; ++i) assert(submit(first + i, 7 * (first + i)));
        for (unsigned i = 0; i < 3; ++i) assert(flow.acknowledge(first + i, 0, {i != 1, true}));
        ready = flow.drain(batch);
        assert(ready.size() == 3);
        for (unsigned i = 0; i < 3; ++i) {
            assert(ready[i].source->identity == 7 * (first + i));
            assert(ready[i].receipt.success == (i != 1));
        }
    }
    assert(submit(4000, 9));
    flow.clear_pending();
    std::thread late_render([&] { assert(!flow.acknowledge(4000, 0, {true, true})); });
    late_render.join();
    assert(flow.drain(batch).empty());

    Exchange threaded;
    std::atomic<unsigned> phase{0};
    std::thread render([&] {
        for (unsigned i = 1; i <= 128; ++i) {
            while (phase.load() != 2 * i - 1) std::this_thread::yield();
            assert(threaded.acknowledge(i, 0, {bool(i % 2), true}));
            phase.store(2 * i);
        }
    });
    for (unsigned i = 1; i <= 128; ++i) {
        auto *source = threaded.submit(i);
        assert(source);
        source->identity = i + 1000;
        phase.store(2 * i - 1);
        while (phase.load() != 2 * i) std::this_thread::yield();
        const auto out = threaded.drain(batch);
        assert(out.size() == 1 && out[0].source->identity == i + 1000 && out[0].receipt.success == bool(i % 2));
    }
    render.join();

    // A machine restore can reuse frame IDs, including one with a queued result.
    for (std::uint32_t timeline = 1; timeline < 8; ++timeline) {
        flow.reset_timeline(timeline);
        assert(submit(301, timeline));
        std::thread stale([&] { assert(!flow.acknowledge(301, timeline - 1, {true, true})); });
        stale.join();
        assert(!flow.has_acknowledged());
        assert(flow.acknowledge(301, timeline, {true, true}));
        const auto out = flow.drain(batch);
        assert(out.size() == 1 && out[0].source->identity == timeline && out[0].receipt.success);
        assert(submit(302, timeline) && flow.acknowledge(302, timeline, {true, false}));
    }
    std::cout << "presentation exchange: completion identity, retirement and timeline isolation PASS\n";
}

struct Image {
    std::uint64_t frame{}, owner{}, payload{};
    bool operator==(const Image&) const = default;
};
static void history() {
    at1::input::PresentedHistory<Image, 3> history;
    for (std::uint64_t frame = 1; frame <= 1000; ++frame) {
        const Image image{frame, frame % 5 + 1, frame * 11};
        history.remember(image);
        // Exact identity lookup and bounded retention; storage order is irrelevant.
        for (auto retained = frame > 2 ? frame - 2 : 1; retained <= frame; ++retained) {
            auto found = history.find([=](auto i) { return i.frame == retained && i.owner == retained % 5 + 1; });
            assert(found && found->payload == retained * 11);
        }
        if (frame > 3) assert(!history.find([=](auto i) { return i.frame == frame - 3; }));
        assert(!history.find([=](auto i) { return i.frame == frame && i.owner == image.owner + 5; }));
    }
    const Image saved = *history.find([](auto i) { return i.frame == 1000; });
    history.clear();
    assert(!history.find([](auto i) { return i.frame != 0; }));
    assert(saved == (Image{1000, 1, 11000}));
    history.remember({7, 2, 99});
    assert(history.find([](auto i) { return i.frame == 7 && i.owner == 2; })->payload == 99);
    assert(!history.find([](auto i) { return i.frame == 1000; }));
    std::cout << "presented history: exact identities, bounded retention and reset PASS\n";
}
int main() { exchange(); history(); }
