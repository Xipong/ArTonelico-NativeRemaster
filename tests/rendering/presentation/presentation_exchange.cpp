#include "at1_presentation_exchange.hpp"
#include "at1_presented_history.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <thread>

struct Record {
    std::uint64_t frame{}, identity{};
    bool acknowledged{}, success{};
    bool operator==(const Record&) const = default;
};
struct PointerRecord {
    std::uint64_t frame{};
    bool acknowledged{}, success{}, viewport_matches{true};
};

template<class Records>
static auto record_for(const Records &records, std::uint64_t frame) {
    return std::find_if(records.begin(), records.end(),
                        [=](const auto &record) { return record.frame == frame; });
}

static void exchange() {
    using Exchange = ps2::at1_input::PresentationExchange<Record, 3>;
    Exchange flow;
    assert(flow.submit({10, 100}));
    assert(flow.submit({11, 200}));
    assert(flow.submit({12, 300}));
    assert(!flow.submit({13, 400}));
    assert(!flow.acknowledge(99, true));
    assert(!flow.has_acknowledged());
    assert(flow.acknowledge(11, false));
    assert(!flow.acknowledge(10, true));
    auto ready = flow.drain_acknowledged();
    const auto failed = record_for(ready, 11);
    assert(failed != ready.end() && *failed == (Record{11, 200, true, false}));
    assert(record_for(ready, 10) == ready.end() && record_for(ready, 12) == ready.end());
    assert(!flow.has_acknowledged());
    assert(flow.submit({13, 400}));
    assert(flow.acknowledge(12, true));
    assert(flow.acknowledge(13, true));
    ready = flow.drain_acknowledged();
    for (const auto frame : {12u, 13u}) {
        auto found = record_for(ready, frame);
        assert(found != ready.end() && found->success && found->identity == (frame - 9) * 100);
    }
    // Draining a completion is destructive; a late duplicate cannot act again.
    assert(!flow.acknowledge(13, true));
    ready = flow.drain_acknowledged();
    assert(std::none_of(ready.begin(), ready.end(), [](auto r) { return r.frame; }));
    flow.clear_pending();
    assert(!flow.acknowledge(10, true));

    // Exercise repeated reuse without prescribing slot positions or a mutex type.
    for (unsigned batch = 0; batch < 1000; ++batch) {
        const std::uint64_t first = 100 + 3 * batch;
        for (unsigned i = 0; i < 3; ++i) assert(flow.submit({first + i, 7 * (first + i)}));
        for (unsigned i = 0; i < 3; ++i) assert(flow.acknowledge(first + i, i != 1));
        ready = flow.drain_acknowledged();
        for (unsigned i = 0; i < 3; ++i) {
            const auto found = record_for(ready, first + i);
            assert(found != ready.end());
            assert(found->identity == 7 * (first + i) && found->acknowledged && found->success == (i != 1));
        }
    }

    Exchange retired;
    assert(retired.submit({200, 9}));
    retired.clear_pending();
    std::thread late_render([&] { assert(!retired.acknowledge(200, true)); });
    late_render.join();
    assert(!retired.has_acknowledged());

    Exchange threaded;
    std::atomic<unsigned> phase{0};
    std::thread render([&] {
        for (unsigned i = 1; i <= 128; ++i) {
            while (phase.load() != 2 * i - 1) std::this_thread::yield();
            assert(threaded.acknowledge(i, i % 2));
            phase.store(2 * i);
        }
    });
    for (unsigned i = 1; i <= 128; ++i) {
        assert(threaded.submit({i, i + 1000}));
        phase.store(2 * i - 1);
        while (phase.load() != 2 * i) std::this_thread::yield();
        const auto out = threaded.drain_acknowledged();
        const auto found = record_for(out, i);
        assert(found != out.end() && *found == (Record{i, i + 1000, true, bool(i % 2)}));
    }
    render.join();

    // Surface success and input-coordinate compatibility have separate effects.
    ps2::at1_input::PresentationExchange<PointerRecord, 4> pointer;
    assert(pointer.submit({301, false, false, true}));
    assert(pointer.submit({302, false, false, false}));
    assert(pointer.submit({303, false, false, true}));
    assert(pointer.submit({304, false, false, true}));
    assert(pointer.acknowledge(301, true, false));
    assert(pointer.acknowledge(302, true, true));
    assert(pointer.acknowledge(303, false, true));
    assert(pointer.acknowledge(304, true, true));
    const auto pictures = pointer.drain_acknowledged();
    for (const auto frame : {301u, 302u, 303u, 304u}) {
        auto found = record_for(pictures, frame);
        assert(found != pictures.end());
        assert(found->success == (frame != 303));
        assert(found->viewport_matches == (frame >= 303));
    }
    // Loading/rewinding may reuse a frame number. Old completions must not bless it.
    for (std::uint32_t timeline = 1; timeline < 8; ++timeline) {
        pointer.reset_timeline(timeline);
        assert(pointer.submit({301, false, false, true}));
        std::thread stale([&] { assert(!pointer.acknowledge(301, true, true, timeline - 1)); });
        stale.join();
        assert(!pointer.has_acknowledged());
        assert(pointer.acknowledge(301, true, true, timeline));
        auto out = pointer.drain_acknowledged();
        auto found = record_for(out, 301);
        assert(found != out.end() && found->success && found->viewport_matches);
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
