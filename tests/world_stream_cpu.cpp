#include "at1/scene_stream.hpp"
#include "queue.hpp"

#include <cassert>
#include <cstring>
#include <memory>
#include <thread>

namespace {
namespace transport = at1::scene_transport;
namespace bus = ps2::renderer::queue;
using transport::Delivery;
using transport::Publish;
using transport::Stamp;
using transport::Ticket;
using Value = std::unique_ptr<unsigned>;
std::atomic<unsigned> wakes{};
void notify(std::atomic<std::uint32_t> &word) {
    ++wakes;
    bus::notify(word);
}
constexpr Stamp initial{17, 4};
constexpr auto marker = bus::kWorldScene;

void credits_and_lifetimes() {
    transport::WorkStream<2, Value> stream{notify};
    Ticket a, b, refused, c;
    auto publish = [&](unsigned value, Ticket &ticket) {
        auto owned = std::make_unique<unsigned>(value);
        assert(stream.try_publish(initial, std::move(owned), [&](Ticket t) noexcept {
            ticket = t;
            return true;
        }) == Publish::queued);
        assert(!owned);
    };
    const auto unexpected = [](const auto &) { assert(false); };
    publish(1, a);
    publish(2, b);
    auto pending = std::make_unique<unsigned>(3);
    const auto *identity = pending.get();
    auto refuse = [&](Ticket t) noexcept { refused = t; return false; };
    assert(stream.try_publish(initial, std::move(pending), refuse) == Publish::full);
    assert(!refused.serial && pending.get() == identity);
    assert(stream.consume(b, initial, unexpected) == Delivery::unknown_ticket);
    assert(stream.consume({a.serial, 99}, initial, unexpected) == Delivery::unknown_ticket);
    unsigned waits = 0;
    stream.wait_for_space([&](auto &word, auto expected) {
        ++waits;
        // Completion after arming but before sleeping changes the expected
        // word; the author cannot sleep on a credit that was already retired.
        assert(word.load() == expected);
        assert(stream.consume(a, initial, [&](const auto &work) { assert(*work.group == 1); }) == Delivery::delivered);
        assert(word.load() != expected);
    });
    assert(waits == 1 && wakes == 1);
    assert(stream.try_publish(initial, std::move(pending), refuse) == Publish::bus_refused);
    assert(pending.get() == identity && refused.serial != a.serial);
    assert(stream.try_publish(initial, std::move(pending), [&](Ticket t) noexcept {
        c = t; return true;
    }) == Publish::queued);
    assert(stream.consume(a, initial, unexpected) == Delivery::unknown_ticket);
    assert(stream.consume(refused, initial, unexpected) == Delivery::unknown_ticket);
    assert(stream.consume(b, {initial.scene, initial.layout + 1}, [&](const auto &work) {
        assert(*work.group == 2 && work.stamp == initial);
    }, transport::StampScope::source) == Delivery::delivered);
    assert(stream.consume(c, {initial.scene + 1, initial.layout}, unexpected) == Delivery::stale);
    assert(wakes == 1); // ordinary consumption never notifies
    stream.wait_for_space([&](auto &, auto) { assert(false); });
    publish(4, a);
    bool threw = false;
    try {
        (void)stream.consume(a, initial, [](const auto &) { throw 42; });
    } catch (int value) { threw = value == 42; }
    assert(threw);
    publish(5, b);
    stream.reset_quiescent();
    publish(6, c);
    assert(stream.consume(b, initial, unexpected) == Delivery::unknown_ticket);
    assert(stream.consume(c, initial, [&](const auto &work) { assert(*work.group == 6); }) == Delivery::delivered);
}

void suspended_ticket() {
    transport::WorkStream<1, Value> stream{notify};
    Ticket ticket;
    const auto publish=[&](unsigned value) {
        return stream.try_publish(initial,std::make_unique<unsigned>(value),[&](Ticket t) noexcept {
            ticket=t;
            return true;
        });
    };
    assert(publish(12)==Publish::queued);
    const auto step=[](const auto &item,std::size_t &offset) {
        assert(*item.group==12 && offset==0);
        ++offset;
        return Delivery::partial;
    };
    assert(stream.resume(ticket,initial,step)==Delivery::partial);
    assert(publish(13)==Publish::full);
    assert(stream.resume(ticket,initial,[](const auto &item,std::size_t &offset) {
        assert(*item.group==12 && offset==1);
        return Delivery::waiting;
    })==Delivery::waiting);
    assert(stream.resume(ticket,{initial.scene+1,initial.layout},step)==Delivery::stale);
    assert(publish(12)==Publish::queued);
    assert(stream.resume(ticket,initial,step)==Delivery::partial);
    assert(stream.resume(ticket,{initial.scene,initial.layout+1},[](const auto &,std::size_t &offset) {
        assert(offset==1);
        return Delivery::delivered;
    },transport::StampScope::source)==Delivery::delivered);
    assert(publish(13)==Publish::queued);
}

void ordered_threads() {
    constexpr unsigned count = 20000;
    transport::WorkStream<3, Value> stream{notify};
    bus::Ring render;
    render.start(4096);
    std::atomic<unsigned> blocked{};
    std::thread author([&] {
        render.hold();
        for (unsigned id = 1; id <= count; ++id) {
            auto owned = std::make_unique<unsigned>(id);
            for (;;) {
                const auto status = stream.try_publish(initial, std::move(owned), [&](Ticket t) noexcept {
                    return render.try_post({marker, id, 0, t});
                });
                if (status == Publish::queued) break;
                assert(status == Publish::full || status == Publish::bus_refused);
                assert(owned && *owned == id);
                ++blocked;
                render.flush();
                stream.wait_for_space(bus::wait);
                render.hold();
            }
        }
        render.flush();
    });
    // Saturate before allowing any consumer to retire the first credit.
    while (!blocked.load(std::memory_order_acquire)) std::this_thread::yield();
    bus::Header header;
    const std::uint8_t *payload;
    for (unsigned id = 1; id <= count;) {
        if (!render.peek(header, payload)) {
            render.wait_for_work(1);
            continue;
        }
        assert(header.type == marker && header.arg0 == id);
        Ticket ticket;
        std::memcpy(&ticket, payload, sizeof ticket);
        assert(stream.consume(ticket, initial, [&](const auto &work) {
            assert(work.group && *work.group == id);
        }) == Delivery::delivered);
        ++id;
        render.pop();
    }
    author.join();
    assert(render.empty() && blocked > 0);
}
} // namespace

int main() {
    credits_and_lifetimes();
    suspended_ticket();
    ordered_threads();
}
