// Real presentation transport with authored frames, no game or Vulkan device.
#include "at1_presentation_exchange.hpp"
#include "desktop_pointer.hpp"
#include "at1_presented_history.hpp"
#include <cassert>
#include <cstdint>
#include <chrono>
#include <future>
#include <memory>
#include <latch>
#include <thread>

struct Frame {
    std::uint64_t frame{}, owner{};
    std::shared_ptr<unsigned> pixels;
};
struct Receipt { bool shown{}, viewport_matches{}; };

void verify_retirement_during_ack() {
    ps2::at1_input::PresentationExchange<Frame, Receipt, 3> transport;
    std::latch releasing(1), acknowledged(1);
    auto *first = transport.submit(1);
    assert(first);
    first->pixels = std::shared_ptr<unsigned>(new unsigned(11), [&](unsigned *pixels) {
        releasing.count_down();
        acknowledged.wait();
        delete pixels;
    });
    assert(transport.submit(2) && transport.submit(3));
    assert(transport.acknowledge(2, 0, {true, true}));
    std::thread render([&] {
        releasing.wait();
        assert(transport.acknowledge(3, 0, {true, false}));
        acknowledged.count_down();
    });
    transport.drain([](auto ready) {
        assert(ready.size() == 1 && ready[0].source->frame == 2 && ready[0].receipt.viewport_matches);
    });
    render.join();
    assert(transport.has_acknowledged());
    transport.drain([](auto ready) {
        assert(ready.size() == 1 && ready[0].source->frame == 3 && !ready[0].receipt.viewport_matches);
    });
}

void verify_drops_before_present() {
    ps2::at1_input::PresentationExchange<Frame, Receipt, 3> transport;
    assert(transport.submit(10));
    for (unsigned frame=11; frame<20; ++frame) {
        assert(transport.submit(frame));
        assert(transport.acknowledge(frame,0,{false,true}));
        transport.drain([&](auto ready) {
            assert(ready.size()==1 && ready[0].source->frame==frame && !ready[0].receipt.shown);
        });
    }
    assert(transport.acknowledge(10,0,{true,true}));
    transport.drain([](auto ready) {
        assert(ready.size()==1 && ready[0].source->frame==10 && ready[0].receipt.shown);
    });
}

void verify_image_owned_overflow() {
    ps2::at1_input::PresentationExchange<Frame, Receipt, 1> transport;
    assert(transport.submit(10));
    assert(!transport.submit(12,1,true));
    assert(!transport.submit(13,1,true));
    assert(!transport.submit(14,1,true));
    assert(!transport.acknowledge(11,0,{true,true})); // never submitted
    assert(transport.acknowledge(13,0,{false,true}));
    assert(!transport.acknowledge(13,0,{true,true})); // terminal drop
    assert(transport.acknowledge(12,0,{true,true}));
    assert(!transport.acknowledge(12,0,{true,true}));
    transport.drain([](auto completed) {
        assert(completed.size()==1 && !completed[0].source && completed[0].frame==12);
    });
    transport.clear_pending();
    assert(!transport.acknowledge(14,0,{true,true}));
}

void verify_stalled_display_and_sparse_drops() {
    ps2::at1_input::PresentationExchange<Frame, Receipt, 1> transport;
    constexpr unsigned count=100'000;
    assert(transport.submit(1));
    for(unsigned n=2;n<=count;++n)assert(!transport.submit(n,1,n!=25));
    assert(!transport.acknowledge(25,0,{true,true}));
    // Drop the middle, first and last IDs of an admitted run. A terminal
    // callback that arrives later for one of those holes must be rejected.
    for(unsigned n: {500u,2u,count}) {
        assert(transport.acknowledge(n,0,{false,true}));
        assert(!transport.acknowledge(n,0,{true,true}));
    }
    for(unsigned n=502;n<count;n+=2)assert(transport.acknowledge(n,0,{false,true}));
    assert(transport.acknowledge(count-3,0,{true,true}));
    assert(!transport.acknowledge(3,0,{true,true}));
    assert(transport.acknowledge(count-1,0,{true,true}));
    transport.drain([&](auto completed) {
        assert(completed.size()==1 && !completed[0].source && completed[0].frame==count-1);
    });
    transport.reset_timeline(1);
    assert(transport.submit(1));
    assert(!transport.acknowledge(1,0,{true,true}));
    assert(transport.acknowledge(1,1,{true,true}));
}
void verify_image_release_independent_of_submit() {
    struct Image {bool shown;std::shared_ptr<unsigned> action;};
    ps2::at1_input::PresentationExchange<Frame, Image, 1> transport;
    std::latch releasing(1),submitted(1);
    assert(transport.submit(10));
    assert(!transport.submit(11,1,true) && !transport.submit(12,1,true));
    assert(transport.acknowledge(11,0,{true,std::shared_ptr<unsigned>(new unsigned(42),[&](unsigned *p){
        releasing.count_down();
        submitted.wait();
        delete p;
    })}));
    std::thread graphics([&]{assert(transport.acknowledge(12,0,{true,{}}));});
    releasing.wait();
    assert(!transport.submit(13,1,true));
    submitted.count_down();
    graphics.join();
    assert(transport.acknowledge(13,0,{true,{}}));
}

// Suspend an acknowledgement while it is constructing its receipt, after
// validating the old source. The EE must still submit, drain and rewind. A
// delayed receipt for the old timeline must not retire the reused frame ID.
void verify_stalled_acknowledgement() {
    struct PausedReceipt {
        bool shown{};
        std::latch *entered{},*resume{};
        PausedReceipt()=default;
        PausedReceipt(bool shown,std::latch *entered=nullptr,std::latch *resume=nullptr)
            :shown(shown),entered(entered),resume(resume) {}
        PausedReceipt(PausedReceipt &&other) noexcept:shown(other.shown) {
            if(other.entered) {
                other.entered->count_down();
                other.resume->wait();
            }
        }
        PausedReceipt &operator=(PausedReceipt &&)=default;
    };
    ps2::at1_input::PresentationExchange<Frame,PausedReceipt,2> transport;
    std::latch entered(1),resume(1);
    assert(transport.submit(1));
    assert(!transport.submit(2,1,true));
    std::thread render([&] {assert(transport.acknowledge(2,0,{true,&entered,&resume}));});
    entered.wait();
    auto ee=std::async(std::launch::async,[&] {
        assert(transport.submit(3));
        for(unsigned n=4;n<10000;++n)assert(!transport.submit(n,2,true));
        transport.drain([](auto ready) {assert(ready.empty());});
        // Each cancelled generation has thousands of gaps. Only the graph
        // inside the suspended read can remain pinned across the resets.
        for(unsigned timeline=1;timeline<=32;++timeline) {
            transport.reset_timeline(timeline);
            for(unsigned n=2;n<4096;n+=2)assert(!transport.submit(n,0,true));
        }
        transport.reset_timeline(7);
        assert(transport.submit(1));
    });
    const auto status=ee.wait_for(std::chrono::seconds(3));
    resume.count_down();
    ee.get();
    render.join();
    assert(status==std::future_status::ready);
    assert(!transport.acknowledge(555,7,{true}));
    assert(!transport.acknowledge(1,0,{true}));
    transport.drain([](auto ready) {assert(ready.empty());});
    assert(transport.acknowledge(1,7,{true}));
    transport.drain([](auto ready) {assert(ready.size()==1 && ready[0].source->frame==1);});
}

void verify_pointer_handoff() {
    using namespace desktop_input;
    PointerBridge input;
    input.publish_environment({true,true,false,5,640,480,640,480});
    input.publish({SurfaceKind::menu,42,15,false,true,true});
    PointerCommand command;
    for (int batch=0; batch<5; ++batch) {
        const int base=100*batch;
        input.click(16,base,20,false);
        input.wheel(16,base+1,20,7);
        input.click(16,base+2,20,false);
        // Neither the old menu nor a source hook from the preceding tick
        // may drain input that arrived for the current displayed surface.
        assert(!input.take(16,41,command));
        assert(!input.take(15,42,command));
        assert(!input.take(16,42,command,true));
        assert(input.take(16,42,command) && command.x==base);
        for (int n=0; n<7; ++n) {
            assert(input.take(16,42,command,true));
            assert(command.action==PointerAction::increment && command.x==base+1);
        }
        assert(input.take(16,42,command) && command.x==base+2);
        assert(!input.take(16,42,command));
    }
}

int main() {
    verify_pointer_handoff();
    verify_stalled_acknowledgement();
    verify_retirement_during_ack();
    verify_drops_before_present();
    verify_image_owned_overflow();
    verify_stalled_display_and_sparse_drops();
    verify_image_release_independent_of_submit();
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

    // A render worker that started before the handoff completes afterwards.
    const auto abandoned = publish(4, 0);
    std::latch entered(1), resume(1);
    std::thread delayed([&] {
        entered.count_down();
        resume.wait();
        assert(!transport.acknowledge(4, 0, {true, true}));
    });
    entered.wait();
    transport.reset_timeline(1);
    assert(abandoned.expired());
    const auto replacement = publish(4, 1);
    resume.count_down();
    delayed.join();
    assert(transport.acknowledge(4, 1, {true, false}));
    transport.drain([&](auto ready) {
        assert(ready.size() == 1 && ready[0].source->owner == 1);
        assert(ready[0].receipt.shown && !ready[0].receipt.viewport_matches);
    });
    assert(replacement.expired());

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
            if (frame >= 5) assert(!find(frame - 3, epoch));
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
