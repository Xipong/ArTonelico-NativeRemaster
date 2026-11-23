#include "gs/native_text_queue.hpp"
#include <cassert>
#include <vector>

namespace bus=ps2::gs::queue;
namespace text=ps2::gs::native_text_queue;
namespace tx=at1::scene_transport;
namespace ui=at1::native_ui;
namespace ps2::gif { bool native_ui_transfer_ready() { return true; } }

namespace {
ui::Canvas pixels(unsigned id) { return {0,0,1,1,{0x80000000u|id}}; }
std::vector<unsigned> shown;
bool sync_ink(const ui::Canvas &c) {
    shown.push_back(c.rgba.at(0)&255u);
    return true;
}
}

int main() {
    bus::role() = bus::Role::Emulation;
    bus::vu().start(1024);
    bus::render().start(1024);
    ui::install(sync_ink,nullptr);
    ui::queue_ink.store(text::offer);
    bus::outbox().hold();
    bus::post(bus::kGif,3,0,nullptr,0);
    auto first=pixels(1);
    const auto *owned=first.rgba.data();
    assert(ui::submit_authored_ink(std::move(first)));
    assert(text::offer(pixels(2)));
    assert(text::offer(pixels(3)));
    assert(text::offer(pixels(4)));
    assert(shown.empty() && bus::vu().empty()); // no receipt or flush while EE produces
    auto extra=pixels(5);
    assert(!text::offer(std::move(extra)) && extra.rgba.at(0)==0x80000005u);
    bus::post(bus::kPresent,8,0,nullptr,0);
    bus::outbox().flush();

    bus::role() = bus::Role::Vu;
    bus::Header h; const std::uint8_t *payload{};
    unsigned index=0;
    while (bus::vu().peek(h,payload)) {
        if (h.type==bus::kNativeText && index==2) h.arg0=1;
        bus::render().post(static_cast<bus::Type>(h.type),h.arg0,h.arg1,payload,h.bytes);
        bus::vu().pop(h);
        ++index;
    }
    assert(index==6);
    bus::role() = bus::Role::Render;
    assert(bus::render().peek(h,payload) && h.type==bus::kGif);
    bus::render().pop(h);
    assert(bus::render().peek(h,payload) && h.type==bus::kNativeText);
    tx::Ticket first_ticket;
    std::memcpy(&first_ticket,payload,sizeof first_ticket);
    const auto draw=[&](const ui::Canvas &c) {
        if (shown.empty()) assert(c.rgba.data()==owned);
        sync_ink(c);
    };
    assert(text::consume(h,payload,draw)==tx::Delivery::delivered);
    assert(text::consume(h,reinterpret_cast<const std::uint8_t*>(&first_ticket),draw)==tx::Delivery::unknown_ticket);
    bus::render().pop(h);
    assert(bus::render().peek(h,payload) && h.arg0);
    assert(text::consume(h,payload,draw)==tx::Delivery::stale);
    bus::render().pop(h);
    assert(bus::render().peek(h,payload) && text::consume(h,payload,draw)==tx::Delivery::delivered);
    bus::render().pop(h);
    ps2::gs::authored_scene::invalidate_layout();
    assert(bus::render().peek(h,payload) && text::consume(h,payload,draw)==tx::Delivery::stale);
    bus::render().pop(h);
    assert(bus::render().peek(h,payload) && h.type==bus::kPresent && h.arg0==8);
    bus::render().pop(h);
    assert((shown==std::vector<unsigned>{1,3}));

    bus::role()=bus::Role::Emulation;
    auto unsupported=pixels(6); unsupported.sprite_state=true;
    assert(ui::submit_authored_ink(std::move(unsupported)) && shown.back()==6);
    std::array<std::uint8_t,32> data{};
    while (bus::vu().try_post(bus::kGif,3,0,data.data(),data.size())) {}
    while (bus::vu().try_post(bus::kGif,3,0,nullptr,0)) {}
    assert(ui::submit_authored_ink(std::move(extra)) && shown.back()==5); // bus refusal restores the canvas
}
