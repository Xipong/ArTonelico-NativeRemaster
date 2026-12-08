#pragma once

#include "queue.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "at1_scene_epoch.hpp"
#include "../../../engine/include/at1/scene_transport.hpp"
#include "../../../engine/include/at1/scene_stream.hpp"

namespace ps2::renderer::authored_scene {
namespace transport = ::at1::scene_transport;
inline transport::WorkPool<8> commands;
// Shape ownership advances at host layout/reset barriers. The ordered VBlank
// stamp independently identifies the source drawing interval, not the shown frame.
inline transport::Stamp source_stamp(std::uint64_t frame) noexcept {
    return {frame,layout.load(std::memory_order_acquire)};
}
enum class Admission : std::uint32_t { pending, refused, staged };
// One EE author and one render owner. Keep the waiter word alive past the
// terminal store: the wake syscall may still be completing as EE resumes.
inline std::atomic<std::uint32_t> cutover_receipt;
struct Command {
    transport::Ticket ticket;
    std::uint32_t requires_receipt{};
};
static_assert(std::is_trivially_copyable_v<Command>);
inline transport::Publish offer(transport::Stamp stamp, ::at1::effect_author::Group &&group,
                               bool requires_receipt=false, transport::Ticket *posted=nullptr) noexcept {
    if (queue::role()!=queue::Role::Emulation || !queue::active()) return transport::Publish::bus_refused;
    return commands.try_publish(stamp,std::move(group),[=](transport::Ticket ticket) noexcept {
        if (posted) *posted=ticket;
        const Command packet{ticket,requires_receipt};
        return queue::render().try_post({queue::kAuthoredScene, 0, 0, packet});
    });
}
template<class Stage>
transport::Delivery receive(Command command, transport::Stamp stamp, Stage &&stage) {
    const bool trace=hitch_history::enabled();
    const hitch_history::Scope consume(trace ? "hse-admission-consume" : nullptr,"graphics",
        stamp.scene,command.ticket.serial,stamp.layout);
    bool staged=false;
    const auto status=commands.consume_owned(command.ticket,stamp,[&](transport::Work &&work) {
        staged=std::invoke(std::forward<Stage>(stage),std::move(work));
    });
    if (command.requires_receipt && status!=transport::Delivery::unknown_ticket) {
        const auto result=staged ? Admission::staged : Admission::refused;
        if(trace) hitch_history::mark("hse-admission-result","graphics",stamp.scene,command.ticket.serial,
            status==transport::Delivery::stale ? 3u : static_cast<std::uint32_t>(result));
        cutover_receipt.store(static_cast<std::uint32_t>(result),std::memory_order_release);
        queue::notify(cutover_receipt);
    }
    return status;
}
// Source entry waits until the render owner owns the exact effect work or
// refuses it; retained geometry and parameters then serve visual samples.
// Never call without a running render pump or from inside its owner.
inline bool stage_for_cutover(transport::Stamp stamp, ::at1::effect_author::Group &&group) noexcept {
    // The effect recorder cannot stage a group with no passes. Keep the
    // source callbacks and continuation on their ordinary path in this case.
    if(group.passes.empty())return false;
    cutover_receipt.store(static_cast<std::uint32_t>(Admission::pending),std::memory_order_relaxed);
    const bool trace=hitch_history::enabled();
    transport::Ticket ticket;
    // The span starts before publication, including when a hot consumer can
    // pick up the marker before try_post returns.
    const hitch_history::Scope admission(trace ? "hse-admission-turn" : nullptr,"ee",
        stamp.scene,stamp.layout,group.passes.size());
    const auto published=offer(stamp,std::move(group),true,trace ? &ticket : nullptr);
    if(published!=transport::Publish::queued) {
        if(trace) hitch_history::mark("hse-admission-rejected","ee",stamp.scene,ticket.serial,
            static_cast<std::uint32_t>(published));
        return false;
    }
    const hitch_history::Scope receipt(trace ? "hse-admission-receipt" : nullptr,"ee",
        stamp.scene,ticket.serial,stamp.layout);
    queue::render().flush();
    std::uint32_t value;
    while ((value=cutover_receipt.load(std::memory_order_acquire))==static_cast<std::uint32_t>(Admission::pending))
        queue::wait(cutover_receipt,value);
    return value==static_cast<std::uint32_t>(Admission::staged);
}
} // namespace ps2::renderer::authored_scene
