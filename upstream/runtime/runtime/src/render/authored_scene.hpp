#pragma once

#include "queue.hpp"
#include "at1_authored_effect_ingress.hpp"
#include <variant>
#include "ps2/at1_hitch_history.hpp"
#include "at1_scene_epoch.hpp"
#include "../../../engine/include/at1/scene_transport.hpp"
#include "../../../engine/include/at1/scene_stream.hpp"

namespace ps2::renderer::authored_scene {
namespace transport = ::at1::scene_transport;

// Shape ownership advances at host layout/reset barriers. The ordered VBlank
// stamp independently identifies the source drawing interval, not the shown frame.
inline transport::Stamp source_stamp(std::uint64_t frame) noexcept {
    return {frame,layout.load(std::memory_order_acquire)};
}
using at1_authored_effect_ingress::Admission;
using at1_authored_effect_ingress::Receipt;
struct Request : Receipt {
    ::at1::effect_author::Group group;
    Request(transport::Stamp stamp,std::uint64_t serial,::at1::effect_author::Group &&group)
        :Receipt(stamp.scene,stamp.layout,serial), group(std::move(group)) {}
};

// The FIFO and the active guest continuation each own their side of a
// single receipt. A discarded continuation cannot acknowledge a later one.
template<class Payload>
std::shared_ptr<Receipt> publish(queue::Ring &ring,transport::Stamp stamp,::at1::effect_author::Group &&group) {
    if(!stamp || group.passes.empty() || queue::role()!=queue::Role::Emulation || !ring.active())return {};
    const hitch_history::Scope admission(hitch_history::enabled() ? "hse-admission-turn" : nullptr,"ee",
        stamp.scene,stamp.layout,group.passes.size());
    try {
        auto &slot=ring.prepare_operand<Payload>();
        auto request=std::make_shared<Request>(stamp,ring.producer_position()+1,std::move(group));
        slot.template emplace<std::shared_ptr<Request>>(request);
        // The graph already owns its payload. Ordinary FIFO pressure cannot
        // select the fallback writer before the renderer examines the graph.
        if(!ring.try_post({queue::kAuthoredScene,0,0},queue::Ring::Admission::owned)) {
            group=std::move(request->group);
            slot.template emplace<std::monostate>();
            return {};
        }
        ring.flush();
        return request;
    } catch(const std::bad_alloc &) { return {}; }
}
std::shared_ptr<Receipt> publish_for_cutover(transport::Stamp stamp,::at1::effect_author::Group &&group);

template<class Payload,class Stage>
transport::Delivery receive(Payload &slot,transport::Stamp current,Stage &&stage) {
    auto request=std::move(std::get<std::shared_ptr<Request>>(slot));
    slot.template emplace<std::monostate>();
    const transport::Stamp stamp{request->scene,request->layout};
    const bool trace=hitch_history::enabled();
    const hitch_history::Scope consume(trace ? "hse-admission-consume" : nullptr,"graphics",
        current.scene,request->serial,current.layout);
    const bool matches=current && current==stamp;
    Admission result=Admission::refused;
    try {
        if(matches) {
            std::shared_ptr<const ::at1::effect_author::Group> group(request,&request->group);
            if(std::invoke(std::forward<Stage>(stage),std::move(group),stamp.scene,request->serial))
                result=Admission::staged;
        }
    } catch(...) {
        request->complete(Admission::failed);
        if(trace) hitch_history::mark("hse-admission-result","graphics",current.scene,request->serial,4);
        throw;
    }
    request->complete(result);
    if(trace) hitch_history::mark("hse-admission-result","graphics",current.scene,request->serial,
        matches ? static_cast<unsigned>(result) : 3u);
    return matches ? transport::Delivery::delivered : transport::Delivery::stale;
}

} // namespace ps2::renderer::authored_scene
