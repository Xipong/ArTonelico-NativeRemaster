// Real presentation transport with authored frames, no game or Vulkan device.
#include "at1_presentation_exchange.hpp"
#include "at1_presented_history.hpp"
#include <cassert>
#include <cstdint>
#include <memory>
#include <thread>

struct Frame {
    std::uint64_t frame{}, owner{};
    std::shared_ptr<unsigned> pixels;
};
struct Receipt { bool shown{}, viewport_matches{}; };

int main() {
    ps2::at1_input::PresentationExchange<Frame, Receipt, 3> transport;
    at1::input::PresentedHistory<Frame, 3> history;
    const auto publish = [&](unsigned frame, unsigned owner) {
        auto *source = transport.submit(frame);
        assert(source);
        source->owner = owner;
        source->pixels = std::make_shared<unsigned>(frame * 11 + owner);
        return std::weak_ptr<unsigned>(source->pixels);
    };
    const auto find = [&](unsigned frame, unsigned owner) {
        return history.find([=](const auto &image) {
            return image.frame == frame && image.owner == owner;
        });
    };
    const auto skipped = publish(1, 0), shown = publish(2, 0), pending = publish(3, 0);
    std::thread render([&] {
        assert(!transport.acknowledge(99, 0, {true, true}));
        assert(transport.acknowledge(2, 0, {true, true}));
        assert(!transport.acknowledge(1, 0, {true, true}));
    });
    render.join();
    transport.drain([&](auto ready) {
        assert(ready.size() == 1 && skipped.expired() && !shown.expired());
        assert(ready[0].source->frame == 2 && ready[0].receipt.shown);
        transport.clear_pending(); // a scene handoff while the consumer owns the frame
        assert(pending.expired() && *ready[0].source->pixels == 22);
    });
    assert(shown.expired());

    // Restore can repeat source frame IDs; an old render thread cannot publish
    // into the new timeline, and a failed present cannot become a shown image.
    for (unsigned epoch = 1; epoch <= 8; ++epoch) {
        transport.reset_timeline(epoch);
        history.clear();
        for (unsigned frame = 1; frame <= 32; ++frame) {
            const auto payload = publish(frame, epoch);
            std::thread gpu([&] {
                assert(!transport.acknowledge(frame, epoch - 1, {true, true}));
                assert(transport.acknowledge(frame, epoch, {frame != 1, true}));
                assert(!transport.acknowledge(frame, epoch, {true, true}));
            });
            gpu.join();
            transport.drain([&](auto ready) {
                assert(ready.size() == 1);
                const auto &result = ready[0];
                assert(result.source->owner == epoch && result.source->frame == frame);
                assert(*result.source->pixels == frame * 11 + epoch);
                assert(result.receipt.shown == (frame != 1) && result.receipt.viewport_matches);
                if (result.receipt.shown) history.remember(*result.source);
            });
            assert(!find(frame, epoch - 1));
            if (frame == 1) assert(payload.expired() && !find(frame, epoch));
            else assert(find(frame, epoch) && *find(frame, epoch)->pixels == frame * 11 + epoch);
        }
        const auto queued = publish(33, epoch);
        assert(transport.acknowledge(33, epoch, {true, true}));
        transport.reset_timeline(epoch + 1);
        assert(queued.expired() && !transport.has_acknowledged());
        history.clear();
        assert(!find(32, epoch));
    }
}
