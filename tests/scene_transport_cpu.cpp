#include "queue.hpp"
#include "authored_scene.hpp"

#include <cassert>
#include <cstring>
#include <thread>

namespace {
namespace bus = ps2::renderer::queue;
namespace transport = at1::scene_transport;
namespace effect = at1::effect_author;
using transport::Delivery;
using transport::Stamp;
namespace live = ps2::renderer::authored_scene;
using Payload = std::variant<std::monostate, live::Marker>;

effect::Group group(unsigned id) {
    effect::Group value;
    value.surfaces.push_back({{0, 0, 640, 448}});
    value.surfaces.push_back({{0, 0, 128, 32}});
    auto image = std::make_shared<at1::hse_source::IndexedImage>();
    image->palette[0] = static_cast<std::uint16_t>(id);
    value.images.push_back({static_cast<std::uint16_t>(id), std::move(image)});
    value.passes.emplace_back(effect::Clear{1, {}});
    effect::SurfaceDraw draw;
    draw.source = 1;
    draw.sprites.push_back({{{{std::int32_t(id), 0, 0, 0, 0}, {}}}, false});
    value.passes.emplace_back(std::move(draw));
    return value;
}

const effect::Image::Indexed &indexed(const effect::Image &image) {
    return std::get<effect::Image::Indexed>(image.pixels);
}

void check(const effect::Group &group,unsigned id) {
    assert(group.surfaces.at(0).clip.height == 448);
    assert(group.images.at(0).ordinal == id);
    assert(indexed(group.images.at(0))->palette[0] == id);
    assert(std::get<effect::Clear>(group.passes.at(0)).target == 1);
    const auto &draw = std::get<effect::SurfaceDraw>(group.passes.at(1));
    assert(draw.source == 1 && draw.target == 0);
    assert(draw.sprites.at(0).vertices[0].x16 == std::int32_t(id));
}

void bus_order() {
    constexpr unsigned count = 8192;
    auto &render = bus::render();
    std::thread consumer([&] {
        bus::role() = bus::Role::Render;
        bus::Header h;
        const std::uint8_t *bytes;
        const auto receive = [&](bus::Type type, unsigned id) {
            for (;;) {
                const auto wake = render.wake_ticket();
                if (render.peek(h, bytes)) break;
                render.wait_for_work(1,wake);
            }
            assert(h.type == type && h.arg0 == id);
        };
        Stamp current{51, 9};
        for (unsigned i = 1; i <= count; ++i) {
            if (i == count / 2) {
                receive(bus::kReset, i);
                ++current.scene;
                render.pop();
            }
            receive(bus::kWorldScene, i);
            render.pop();
            receive(bus::kAuthoredScene, 0);
            auto &payload = render.front_operand<Payload>();
            const auto result = live::receive(payload, current,
                [&](std::shared_ptr<const effect::Group> work, auto scene, auto, auto) {
                    assert(scene == current.scene && i != count / 2);
                    check(*work, i);
                    return true;
                });
            assert(result == (i == count / 2 ? Delivery::stale : Delivery::delivered));
            render.pop();
            receive(bus::kPresent, i);
            render.pop();
        }
    });
    bus::role() = bus::Role::Emulation;
    Stamp source{51, 9};
    for (unsigned i = 1; i <= count; ++i) {
        if (i == count / 2) bus::render().post_boundary({bus::kReset, i, 0});
        render.hold();
        bus::render().post({bus::kWorldScene, i, 0});
        auto packet = group(i);
        while (!live::publish<Payload>(render, source, std::move(packet)))
            std::this_thread::yield();
        if (i == count / 2) ++source.scene;
        bus::render().post_boundary({bus::kPresent, i, 0});
    }
    consumer.join();
    assert(render.empty());
}

void held_boundaries() {
    auto &render = bus::render();
    for (const auto boundary : {bus::kReset, bus::kSoftReset, bus::kVblank, bus::kState, bus::kFlush, bus::kPresent}) {
        // The producer can reuse its source as soon as the marker is posted.
        std::uint8_t owned[16];
        std::memset(owned, 0x7d, sizeof owned);
        render.hold();
        bus::render().post({bus::kWorldScene, 41, 0, owned});
        assert(render.empty());
        std::memset(owned, 0, sizeof owned);
        bus::render().post_boundary({boundary, 42, 0});

        bus::Header h;
        const std::uint8_t *bytes;
        assert(render.peek(h, bytes) && h.type == bus::kWorldScene && h.arg0 == 41 && h.bytes == sizeof owned);
        for (std::size_t i = 0; i < sizeof owned; ++i) assert(bytes[i] == 0x7d);
        render.pop();
        assert(render.peek(h, bytes) && h.type == boundary && h.arg0 == 42);
        render.pop();
        assert(render.empty());
    }
}

void cutover_admission() {
    auto &render=bus::render();
    const auto stamp=live::source_stamp(551);
    bus::role()=bus::Role::Render;
    auto refused=group(9);
    assert(!live::publish<Payload>(render,stamp,std::move(refused)) && !refused.passes.empty() && render.empty());
    bus::role()=bus::Role::Emulation;
    auto without_passes=group(0);
    without_passes.passes.clear();
    assert(!live::publish<Payload>(render,stamp,std::move(without_passes)));
    assert(!without_passes.images.empty());

    // Independent guest work can cross the publication frontier with a fully
    // stopped renderer. Each renderer operand observes only its own outcome.
    std::array<std::shared_ptr<live::Receipt>,5> receipts;
    const effect::Pass *source_allocation{};
    for(unsigned i=1;i<=receipts.size();++i) {
        auto value=group(i);
        if(i==1)source_allocation=value.passes.data();
        receipts[i-1]=live::publish<Payload>(render,stamp,std::move(value),{40+i,60+i});
        assert(receipts[i-1]);
    }
    std::shared_ptr<const effect::Group> retained;
    std::thread consumer([&] {
        bus::role()=bus::Role::Render;
        bus::Header h;
        const std::uint8_t *bytes;
        for(unsigned i=1;i<=receipts.size();++i) {
            assert(render.peek(h,bytes) && h.type==bus::kAuthoredScene && !h.bytes);
            auto &slot=render.front_operand<Payload>();
            try {
                const auto result=live::receive(slot,i==3 ? Stamp{} : stamp,[&](std::shared_ptr<const effect::Group> group,std::uint64_t scene,std::uint64_t serial,live::Target destination) {
                    assert((destination==live::Target{40+i,60+i}));
                    assert(i!=3 && scene==stamp.scene && serial==receipts[i-1]->serial);
                    check(*group,i);
                    if(i==4)throw std::runtime_error("controlled renderer admission failure");
                    if(i==1) {
                        retained=std::move(group);
                        assert(retained->passes.data()==source_allocation);
                    }
                    return i==1 || i==5;
                });
                assert(i!=4 && result==(i==3 ? Delivery::stale : Delivery::delivered));
            } catch(const std::runtime_error &error) {
                assert(i==4 && std::string_view(error.what())=="controlled renderer admission failure");
            }
            assert(std::holds_alternative<std::monostate>(slot));
            render.pop();
        }
    });
    consumer.join();
    for(unsigned i=1;i<=receipts.size();++i) {
        if(i==4) {
            bool failed=false;
            try { (void)receipts[i-1]->accepted(); }
            catch(const std::runtime_error &error) {
                failed=std::string_view(error.what())=="native HSE admission failed on the renderer";
            }
            assert(failed);
        } else {
            assert(receipts[i-1]->replaces({40+i,60+i})==(i==1 || i==5));
            assert(!receipts[i-1]->replaces({40+i,60+i+1}));
        }
    }
    assert(retained && retained->passes.data()==source_allocation);
    assert(render.empty());
}

void cutover_after_saturated_prefix() {
    auto &render=bus::render();
    const auto stamp=live::source_stamp(552);
    bus::role()=bus::Role::Emulation;
    const auto count=static_cast<unsigned>(render.capacity())+1;
    render.hold();
    for(unsigned i=0;i<count;++i)render.post({bus::kWorldScene,i,0});
    assert(!render.try_post({bus::kWorldScene,count,0}));

    // A stopped renderer leaves the admission decision pending. The EE can
    // publish both forms and dispatch the next source writer immediately.
    auto work=group(12);
    auto receipt=live::publish<Payload>(render,stamp,std::move(work));
    assert(receipt);
    bus::role()=bus::Role::Render;
    bus::Header h;
    const std::uint8_t *bytes;
    for(unsigned i=0;i<count;++i) {
        assert(render.peek(h,bytes) && h.type==bus::kWorldScene && h.arg0==i);
        render.pop();
    }
    assert(render.peek(h,bytes) && h.type==bus::kAuthoredScene && !h.bytes);
    auto &slot=render.front_operand<Payload>();
    assert(live::receive(slot,stamp,[&](std::shared_ptr<const effect::Group> group,std::uint64_t scene,std::uint64_t serial,live::Target) {
        assert(scene==stamp.scene && serial==receipt->serial);
        check(*group,12);
        return true;
    })==Delivery::delivered);
    render.pop();
    assert(receipt->accepted() && render.empty());

    bus::role()=bus::Role::Emulation;
    bus::Ring bounded;
    bounded.start(2);
    bounded.post({bus::kWorldScene,0,0});
    bounded.post({bus::kWorldScene,1,0});
    auto refused=group(13);
    assert(!live::publish<Payload>(bounded,stamp,std::move(refused)));
    check(refused,13);
    for(unsigned i=0;i<2;++i) {
        assert(bounded.peek(h,bytes) && h.type==bus::kWorldScene && h.arg0==i);
        bounded.pop();
    }
    assert(bounded.empty());

    std::shared_ptr<live::Receipt> abandoned;
    {
        bus::Ring retired;
        retired.start(2);
        abandoned=live::publish<Payload>(retired,stamp,std::move(refused));
        assert(abandoned);
    }
    try { (void)abandoned->accepted(); assert(false); }
    catch(const std::runtime_error &error) {
        assert(std::string_view(error.what())=="native HSE admission failed on the renderer");
    }
}

void wake_between_poll_and_wait() {
    bus::Ring ring;
    ring.start(128);
    const auto before_poll=ring.wake_ticket();
    assert(ring.empty());
    // An out-of-band notification (new present eligibility, shutdown) has
    // no queued message. An old sleep that resamples here would block forever.
    ring.wake();
    assert(ring.empty());
    ring.wait_for_work(-1,before_poll);
}

void wake_aware_deadline([[maybe_unused]] bool passive) {
#if defined(__linux__) || defined(_WIN32)
    using Clock=std::chrono::steady_clock;
    using namespace std::chrono_literals;
    bus::Ring ring;
    ring.start(128);
    const auto expired=Clock::now();
    assert(ring.wait_for_deadline(expired,ring.wake_ticket(),false,passive));
    // A notification already observed by the caller's external-work poll
    // must not be replaced by a fresh ticket when entering the timer wait.
    const auto old=ring.wake_ticket();
    ring.wake();
    assert(ring.wait_for_deadline(Clock::now()+2s,old,false,passive));
    // Waiting on an empty ring and waiting behind an owned source marker
    // use the same external wake. A marker remains byte-for-byte queued.
    for (const bool held : {false,true}) {
        if (held) ring.post({bus::kPresent, 71, 3});
        const auto seen=ring.wake_ticket();
        const auto begin=Clock::now();
        std::thread worker([&] {
            std::this_thread::sleep_for(2ms);
            ring.wake();
        });
        assert(ring.wait_for_deadline(begin+2s,seen,held,passive));
        worker.join();
        assert(Clock::now()-begin<1s); // notification, not the two-second timer
        if (held) {
            bus::Header h;
            const std::uint8_t *bytes;
            assert(ring.peek(h,bytes) && h.type==bus::kPresent && h.arg0==71 && h.arg1==3);
            ring.pop();
        }
    }
    // Available queued work cannot be hidden behind a precise idle wait.
    ring.post({bus::kVblank, 90, 0});
    const auto begin=Clock::now();
    assert(ring.wait_for_deadline(begin+2s,ring.wake_ticket(),false,passive));
    assert(Clock::now()-begin<1s);
    bus::Header h;
    const std::uint8_t *bytes;
    assert(ring.peek(h,bytes) && h.arg0==90);
    ring.pop();
    const auto due=Clock::now()+2ms;
    assert(ring.wait_for_deadline(due,ring.wake_ticket(),false,passive));
    assert(Clock::now()>=due && ring.empty());
#endif
}
} // namespace

int main() {
    bus::render().start(4096,true);
    held_boundaries();
    namespace hitch=ps2::hitch_history;
    const bool trace=hitch::enabled();
    if(trace) hitch::history().observe(hitch::Counter::ee,550,hitch::Clock::now()-std::chrono::milliseconds(30),
                                      std::chrono::milliseconds(20));
    cutover_admission();
    if(trace) {
        hitch::history().observe(hitch::Counter::ee,551,hitch::Clock::now(),std::chrono::milliseconds(20));
        hitch::history().write(stdout);
    }
    cutover_after_saturated_prefix(); // outside the trace assertions above
    bus_order();
    wake_between_poll_and_wait();
    wake_aware_deadline(false);
    wake_aware_deadline(true);
}
