#pragma once

#include "queue.hpp"
#include "at1_native_ui.hpp"
#include "at1_scene_epoch.hpp"
#include "../../../engine/include/at1/scene_transport.hpp"

namespace ps2::gif { bool native_ui_transfer_ready(); }

namespace ps2::gs::native_text_queue {
namespace ui = ::at1::native_ui;
namespace transport = ::at1::scene_transport;
inline transport::WorkPool<4, ui::Canvas> ink;
inline transport::Stamp target() noexcept {
    // The bus position identifies the drawing interval, including draws before
    // the first vblank. The epoch rejects a genuinely stale layout instead of
    // letting the canvas paint a newly configured target.
    return {1, authored_scene::layout.load(std::memory_order_acquire)};
}
inline bool offer(ui::Canvas &&canvas) noexcept {
    constexpr std::size_t max_pixels = (1u << 20) / sizeof(std::uint32_t);
    if (!queue::active() || queue::role() != queue::Role::Emulation ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready()) ||
        canvas.sprite_state || canvas.textured_state || canvas.glyph_mode ||
        canvas.rgba.size() > max_pixels || !ui::valid(canvas)) return false;
    return ink.try_publish(target(), std::move(canvas), [](const auto &ticket) noexcept {
        return queue::outbox().try_post(queue::kNativeText,0,0,&ticket,sizeof ticket);
    }) == transport::Publish::queued;
}
template<class Draw>
transport::Delivery consume(const queue::Header &header, const std::uint8_t *data, Draw &&draw) {
    transport::Ticket ticket{};
    if (header.type != queue::kNativeText || header.bytes != sizeof ticket) return transport::Delivery::unknown_ticket;
    std::memcpy(&ticket, data, sizeof ticket);
    return ink.consume(ticket, header.arg0 ? transport::Stamp{} : target(), [&](const auto &work) {
        draw(work.group);
    });
}
} // namespace ps2::gs::native_text_queue
