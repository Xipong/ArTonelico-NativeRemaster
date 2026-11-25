#pragma once

#include "queue.hpp"
#include "at1_scene_epoch.hpp"
#include "../../../engine/include/at1/scene_transport.hpp"
#ifdef AT1_NATIVE_MODEL_SHADOW
#include "at1_native_model_ingress.hpp"
#endif

namespace ps2::gif { bool native_ui_transfer_ready(); }

namespace ps2::gs::authored_scene {
namespace transport = ::at1::scene_transport;
inline transport::WorkPool<8> commands;
// Shape ownership advances at host layout/reset barriers. The ordered VBlank
// stamp independently identifies the source drawing interval, not the shown frame.
inline transport::Stamp source_stamp(std::uint64_t frame) noexcept {
    return {frame,layout.load(std::memory_order_acquire)};
}
enum class Admission : std::uint32_t { pending, refused, staged };
enum class Cutover : std::uint32_t { standard, battle_particle };
// One EE author and one render owner. Keep the waiter word alive past the
// terminal store: the wake syscall may still be completing as EE resumes.
inline std::atomic<std::uint32_t> cutover_receipt;
struct Command {
    transport::Ticket ticket;
    std::uint32_t requires_receipt{};
    // Nonzero transfer denotes a producer-only observation after the complete
    // original transfer. It never requests authority over the live scene.
    std::uint32_t offset{}, bytes{};
    std::uint64_t invocation{}, transfer{};
    enum class Shadow : std::uint32_t { none, model } shadow{};
    Cutover cutover{};
};
static_assert(std::is_trivially_copyable_v<Command>);
inline transport::Publish offer(transport::Stamp stamp, ::at1::effect_author::Group &&group,
                               bool requires_receipt=false, Cutover cutover=Cutover::standard) noexcept {
    if (queue::role()!=queue::Role::Emulation || !queue::active() ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready())) return transport::Publish::bus_refused;
    return commands.try_publish(stamp,std::move(group),[=](transport::Ticket ticket) noexcept {
        const Command packet{ticket,requires_receipt,0,0,0,0,Command::Shadow::none,cutover};
        return queue::outbox().try_post(queue::kAuthoredScene,0,0,&packet,sizeof packet);
    });
}
#ifdef AT1_HSE_SHADOW
inline bool offer_shadow(transport::Stamp stamp, std::uint64_t invocation, std::uint64_t transfer,
                         std::uint32_t offset, std::uint32_t bytes, ::at1::effect_author::Group &&group) noexcept {
    if (queue::role()!=queue::Role::Emulation || !queue::active() ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready())) return false;
    return commands.try_publish(stamp,std::move(group),[=](transport::Ticket ticket) noexcept {
        const Command packet{ticket,0,offset,bytes,invocation,transfer};
        return queue::outbox().try_post(queue::kAuthoredScene,0,0,&packet,sizeof packet);
    })==transport::Publish::queued;
}
#endif
#ifdef AT1_NATIVE_MODEL_SHADOW
struct ModelCommand {
    Command base;
    at1_native_model_ingress::PoseWitness pose;
    std::int64_t time_ns{};
};
static_assert(std::is_trivially_copyable_v<ModelCommand>);
inline bool offer_model_shadow(transport::Stamp stamp, const at1_native_model_ingress::PoseWitness &pose,
                               std::int64_t time_ns,
                               ::at1::effect_author::Group &&group) noexcept {
    if (!pose.generation || !pose.timeline || pose.layout!=stamp.layout ||
        queue::role()!=queue::Role::Emulation || !queue::active()) return false;
    return commands.try_publish(stamp,std::move(group),[=](transport::Ticket ticket) noexcept {
        const ModelCommand packet{{ticket,0,0,0,pose.generation,0,Command::Shadow::model},pose,time_ns};
        return queue::outbox().try_post(queue::kAuthoredScene,0,0,&packet,sizeof packet);
    })==transport::Publish::queued;
}
#endif
template<class Stage>
transport::Delivery receive(Command command, transport::Stamp stamp, Stage &&stage) {
    bool staged=false;
    const auto status=commands.consume(command.ticket,stamp,[&](const transport::Work &work) {
        staged=std::invoke(std::forward<Stage>(stage),work);
    });
    if (command.requires_receipt && status!=transport::Delivery::unknown_ticket) {
        cutover_receipt.store(static_cast<std::uint32_t>(staged ? Admission::staged : Admission::refused),std::memory_order_release);
        queue::notify(cutover_receipt);
    }
    return status;
}
// Transitional first-cut qualification only: block the original author at
// its entry until the render owner either owns the exact scene work or refuses.
// Never call without a running render pump or from inside its owner.
inline bool stage_for_cutover(transport::Stamp stamp, ::at1::effect_author::Group &&group,
                              Cutover cutover=Cutover::standard) noexcept {
    cutover_receipt.store(static_cast<std::uint32_t>(Admission::pending),std::memory_order_relaxed);
    if (offer(stamp,std::move(group),true,cutover)!=transport::Publish::queued) return false;
    queue::outbox().flush();
    std::uint32_t value;
    while ((value=cutover_receipt.load(std::memory_order_acquire))==static_cast<std::uint32_t>(Admission::pending))
        queue::wait(cutover_receipt,value);
    return value==static_cast<std::uint32_t>(Admission::staged);
}
} // namespace ps2::gs::authored_scene
