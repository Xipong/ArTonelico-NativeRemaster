#pragma once

#include "queue.hpp"
#include "at1_authored_effect_ingress.hpp"
#include <functional>
#include <variant>
#include "ps2/at1_hitch_history.hpp"
#include "at1_scene_epoch.hpp"
#include "../../../engine/include/at1/scene_transport.hpp"
#include "../../../engine/include/at1/effect_author.hpp"

namespace ps2::renderer::authored_scene {
namespace transport = ::at1::scene_transport;

// Shape ownership advances at host layout/reset barriers. The ordered VBlank
// stamp independently identifies the source drawing interval, not the shown frame.
inline transport::Stamp source_stamp(std::uint64_t frame) noexcept {
    return {frame,layout.load(std::memory_order_acquire)};
}
using at1_authored_effect_ingress::Admission;
using at1_authored_effect_ingress::Receipt;
using at1_authored_effect_ingress::Target;
struct Request : Receipt {
    ::at1::effect_author::Group group;
    queue::Ring::HeldMarker held;
    std::uint64_t world{};
    mutable unsigned display_contexts{};
    mutable bool certified=true; // changed only before FIFO publication
    Request(transport::Stamp stamp,std::uint64_t serial,Target target):Receipt(stamp.scene,stamp.layout,serial,target) {}
};

// Only published HSE work awaiting its recording decision uses a credit.
// Guest receipts and immutable geometry can outlive the FIFO marker.
struct Marker {
    static constexpr unsigned capacity=8;
    inline static std::atomic<unsigned> pending{};
    static bool reserve() noexcept {
        auto used=pending.load(std::memory_order_relaxed);
        while(used<capacity) {
            if(pending.compare_exchange_weak(used,used+1,std::memory_order_relaxed))return true;
        }
        return false;
    }
    explicit Marker(std::shared_ptr<Request> value) noexcept:request(std::move(value)) {}
    Marker(Marker &&) noexcept=default;
    ~Marker() {
        if(request) {
            pending.fetch_sub(1,std::memory_order_relaxed);
            request->complete(result);
        }
    }
    std::shared_ptr<Request> request;
    Admission result{Admission::failed};
};

// The FIFO and the active guest continuation each own their side of a
// single receipt. A discarded continuation cannot acknowledge a later one.
template<class Payload>
std::shared_ptr<Receipt> publish(queue::Ring &ring,transport::Stamp stamp,::at1::effect_author::Group &&group,Target target={},Receipt::Close close={},std::uint64_t world=0) {
    if(!stamp || group.passes.empty() || queue::role()!=queue::Role::Emulation || !ring.active())return {};
    const hitch_history::Scope admission(hitch_history::enabled() ? "hse-admission-turn" : nullptr,"ee",
        stamp.scene,stamp.layout,group.passes.size());
    try {
        auto &slot=ring.prepare_operand<Payload>();
        auto request=std::make_shared<Request>(stamp,ring.producer_position()+1,target);
        if(!Marker::reserve())return {};
        slot.template emplace<Marker>(request);
        request->group=std::move(group);
        // The graph already owns its payload. Ordinary FIFO pressure cannot
        // select the fallback writer before the renderer examines the graph.
        const queue::Message message{queue::kAuthoredScene,0,0};
        request->world=world;
        request->close_source=close;
        request->certified=!close;
        if(close)request->held=ring.try_hold_owned(message);
        if(close ? !request->held.sequence : !ring.try_post(message,queue::Ring::Admission::owned)) {
            group=std::move(request->group);
            slot.template emplace<std::monostate>();
            return {};
        }
        if(!close)ring.flush();
        return request;
    } catch(const std::bad_alloc &) { return {}; }
}
std::shared_ptr<Receipt> publish_for_cutover(transport::Stamp stamp,::at1::effect_author::Group &&group);

template<class Payload,class Stage>
transport::Delivery receive(Payload &slot,transport::Stamp current,Stage &&stage) {
    auto marker=std::move(std::get<Marker>(slot));
    slot.template emplace<std::monostate>();
    const auto &request=marker.request;
    const transport::Stamp stamp{request->scene,request->layout};
    const bool trace=hitch_history::enabled();
    const hitch_history::Scope consume(trace ? "hse-admission-consume" : nullptr,"graphics",
        current.scene,request->serial,current.layout);
    const bool matches=current && current==stamp;
    Admission result=Admission::refused;
    try {
        if(matches && request->certified) {
            std::shared_ptr<const ::at1::effect_author::Group> group(request,&request->group);
            if(std::invoke(std::forward<Stage>(stage),std::move(group),stamp.scene,request->serial,request->target))
                result=Admission::staged;
        }
    } catch(...) {
        if(trace) hitch_history::mark("hse-admission-result","graphics",current.scene,request->serial,4);
        throw;
    }
    marker.result=result;
    if(trace) hitch_history::mark("hse-admission-result","graphics",current.scene,request->serial,
        matches ? static_cast<unsigned>(result) : 3u);
    return matches ? transport::Delivery::delivered : transport::Delivery::stale;
}

} // namespace ps2::renderer::authored_scene
