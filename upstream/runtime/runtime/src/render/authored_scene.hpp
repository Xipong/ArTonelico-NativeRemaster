#pragma once

#include "queue.hpp"
#include <stdexcept>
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
enum class Admission : std::uint64_t { pending, refused, staged, failed };
constexpr unsigned admission_bits=2;
constexpr std::uint64_t admission_mask=(1u<<admission_bits)-1;
constexpr std::uint64_t admission_word(transport::Ticket ticket, Admission state) noexcept {
    return (ticket.serial<<admission_bits) | static_cast<std::uint64_t>(state);
}
// Keep a process-lifetime waiter word: wake can still be completing after
// EE resumes. Publishing the serial and state together prevents a retired
// marker from acknowledging a different active effect.
inline std::atomic<std::uint64_t> cutover_receipt;
struct Command {
    transport::Ticket ticket;
};
static_assert(std::is_trivially_copyable_v<Command>);

inline void finish_admission(transport::Ticket ticket, Admission result) noexcept {
    if(!ticket.serial || ticket.serial>(UINT64_MAX>>admission_bits))return;
    auto pending=admission_word(ticket,Admission::pending);
    if(cutover_receipt.compare_exchange_strong(pending,admission_word(ticket,result),std::memory_order_release))
        cutover_receipt.notify_one();
}
template<class Stage>
transport::Delivery receive(Command command, transport::Stamp stamp, Stage &&stage) {
    const bool trace=hitch_history::enabled();
    const hitch_history::Scope consume(trace ? "hse-admission-consume" : nullptr,"graphics",
        stamp.scene,command.ticket.serial,stamp.layout);
    bool staged=false;
    transport::Delivery status;
    try {
        status=commands.consume_owned(command.ticket,stamp,[&](transport::Work &&work) {
            staged=std::invoke(std::forward<Stage>(stage),std::move(work));
        });
    } catch(...) {
        // A renderer fault is not an ordinary rejection. Wake EE without
        // authorizing either legacy continuation or a duplicate native draw.
        finish_admission(command.ticket,Admission::failed);
        if(trace) hitch_history::mark("hse-admission-result","graphics",stamp.scene,command.ticket.serial,4);
        throw;
    }
    const auto result=status==transport::Delivery::unknown_ticket ? Admission::failed :
        staged ? Admission::staged : Admission::refused;
    finish_admission(command.ticket,result);
    if(trace) hitch_history::mark("hse-admission-result","graphics",stamp.scene,command.ticket.serial,
        status==transport::Delivery::stale ? 3u : result==Admission::failed ? 4u : static_cast<std::uint32_t>(result));
    return status;
}
// Source entry waits until the render owner owns the exact effect work or
// refuses it; retained geometry and parameters then serve visual samples.
// Never call without a running render pump or from inside its owner.
inline bool stage_for_cutover(transport::Stamp stamp, ::at1::effect_author::Group &&group) {
    // The effect recorder cannot stage a group with no passes. Keep the
    // source callbacks and continuation on their ordinary path in this case.
    if(group.passes.empty() || queue::role()!=queue::Role::Emulation || !queue::active())return false;
    const bool trace=hitch_history::enabled();
    transport::Ticket ticket;
    // The span starts before publication, including when a hot consumer can
    // pick up the marker before try_post returns.
    const hitch_history::Scope admission(trace ? "hse-admission-turn" : nullptr,"ee",
        stamp.scene,stamp.layout,group.passes.size());
    const auto published=commands.try_publish(stamp,std::move(group),[&](transport::Ticket value) noexcept {
        ticket=value;
        if(ticket.serial>(UINT64_MAX>>admission_bits))return false;
        cutover_receipt.store(admission_word(ticket,Admission::pending),std::memory_order_relaxed);
        // The pool owns this graph and bounds the number in flight.
        // FIFO pressure is not a renderer refusal. Keep the marker ordered,
        // then wait for the real staging result as before.
        if(queue::render().try_post({queue::kAuthoredScene,0,0,Command{ticket}},
                                   queue::Ring::Admission::owned))return true;
        cutover_receipt.store(0,std::memory_order_relaxed);
        return false;
    });
    if(published!=transport::Publish::queued) {
        if(trace) hitch_history::mark("hse-admission-rejected","ee",stamp.scene,ticket.serial,
            static_cast<std::uint32_t>(published));
        return false;
    }
    const hitch_history::Scope receipt(trace ? "hse-admission-receipt" : nullptr,"ee",
        stamp.scene,ticket.serial,stamp.layout);
    queue::render().flush();
    const auto pending=admission_word(ticket,Admission::pending);
    cutover_receipt.wait(pending,std::memory_order_acquire);
    const auto value=cutover_receipt.exchange(0,std::memory_order_acquire);
    if(value==admission_word(ticket,Admission::failed))
        throw std::runtime_error("native HSE admission failed on the renderer");
    return value==admission_word(ticket,Admission::staged);
}

} // namespace ps2::renderer::authored_scene
