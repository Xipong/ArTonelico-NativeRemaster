#pragma once
#include "at1_ui_coordinates.hpp"
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

namespace at1::dialogue_scene {
using ui_coordinates::source::Rect;
constexpr int edge_margin=8;

// Bounds and anchor are in the unprojected source chart. The drawable only
// changes the clip aperture; wrap, decoration offsets and native sizes stay.
struct Placement {
    Rect baseline; // complete frame/header/name/tail extents at the fallback origin
    int original_x{}; // root after the authored anchors and smoothed pose
    int fallback_x{};
    std::optional<int> shift(float scale) const {
        using namespace ui_coordinates::source;
        if (!(scale>0.f && scale<=camera::classic_x_scale) ||
            baseline.left<edge_margin || baseline.right>width-edge_margin ||
            baseline.left>=baseline.right || baseline.top<0 || baseline.bottom>height ||
            baseline.top>=baseline.bottom || original_x<-(1<<20) || original_x>(1<<20) ||
            fallback_x<0 || fallback_x>=width)return std::nullopt;
        const auto min_x=camera::unproject_x(0,width,scale);
        const auto max_x=camera::unproject_x(width,width,scale);
        if (min_x<-(1<<20) || max_x>(1<<20))return std::nullopt;
        const auto left=int(std::ceil(min_x))+edge_margin-baseline.left;
        const auto right=int(std::floor(max_x))-edge_margin-baseline.right;
        if (left>right)return std::nullopt;
        return std::clamp(original_x-fallback_x,left,right);
    }
    bool operator==(const Placement &other) const {
        return baseline.left==other.baseline.left && baseline.top==other.baseline.top &&
            baseline.right==other.baseline.right && baseline.bottom==other.baseline.bottom &&
            original_x==other.original_x && fallback_x==other.fallback_x;
    }
};

// One source frame can own one proved dialogue draw. A serial identifies
// the exact generated draw, not the text value or an atlas entry.
struct PortraitLink {
    std::uint64_t invocation{}, source{}, epoch{};
    unsigned side{};
    explicit operator bool() const {return invocation && source && epoch && (side==1 || side==2);}
    bool operator==(const PortraitLink &) const = default;
};
struct Ticket {
    std::uint64_t source{}, serial{};
    std::uint32_t slot{};
    float x_scale{};
    Placement placement;
    bool actor_tip{};
    int body_dx{}, tip_dx{};
    PortraitLink portrait;
    bool chrome_only{};
    std::optional<int> shift() const {
        if (!actor_tip)return placement.shift(x_scale);
        if (x_scale>0.f && x_scale<camera::classic_x_scale && body_dx &&
            body_dx>-(1<<20) && body_dx<(1<<20) && tip_dx>-(1<<20) && tip_dx<(1<<20))return body_dx;
        return {};
    }
    bool operator==(const Ticket &) const = default;
};
struct Receipt {
    std::uint64_t source{}, serial{};
    std::uint32_t slot{};
    int dx{};
    float x_scale{};
    std::uint64_t generation{}, scanout{};
    explicit operator bool() const {return source && serial && slot && dx;}
    bool shown_at(std::uint64_t frame) const {
        return bool(*this) && generation && scanout==frame && frame>=source;
    }
};
enum class Edge : std::uint32_t { begin, finish, cancel, finish_empty_body };
using Source = std::uint64_t (*)();
using Enqueue = bool (*)(Edge, const Ticket &);
inline std::atomic<Source> source_now{};
inline std::atomic<Enqueue> enqueue{};
namespace producer {
struct Scope {
    Ticket ticket;
    std::uint32_t stack{}, draw_context{};
    Edge body{Edge::cancel};
};
inline thread_local Scope open;
inline thread_local std::uint64_t serial{};
struct PortraitWriter {
    PortraitLink link;
    unsigned art{};
};
inline thread_local std::array<PortraitWriter,2> portraits;
}

// EE thread. Both markers travel by value on the ordered native render queue.
inline void begin(std::uint32_t slot, std::uint32_t stack, std::uint32_t context, Placement placement,
                  bool actor_tip=false,int body_dx=0,int tip_dx=0,PortraitLink portrait={},bool chrome_only=false) {
    const auto source=source_now.load(std::memory_order_acquire);
    const auto post=enqueue.load(std::memory_order_acquire);
    if (!source || !post)return;
    const auto old=std::exchange(producer::open,{});
    if (old.ticket.serial) post(Edge::cancel,old.ticket);
    const auto scale=camera::active_x_scale();
    const auto frame=source();
    if (!frame || producer::serial==UINT64_MAX)return;
    if ((portrait && (portrait.source!=frame || actor_tip)) || (chrome_only && !portrait))return;
    const Ticket ticket{frame,producer::serial+1,slot,scale,placement,actor_tip,body_dx,tip_dx,portrait,chrome_only};
    if (!ticket.shift().value_or(0))return;
    producer::serial=ticket.serial;
    if (post(Edge::begin,ticket))producer::open={ticket,stack,context};
}
inline std::uint64_t serial_for(std::uint64_t source,std::uint32_t slot,float scale) {
    const auto &ticket=producer::open.ticket;
    return ticket.source==source && ticket.slot==slot && ticket.x_scale==scale ? ticket.serial : 0;
}
inline void admit_body(std::uint32_t slot,std::uint32_t stack,std::uint32_t context,bool has_ink) {
    auto &current=producer::open;
    current.body=Edge::cancel;
    if (current.ticket.slot==slot && current.stack==stack && current.draw_context==context)
        current.body=has_ink ? Edge::finish : Edge::finish_empty_body;
}
inline void finish_chrome(std::uint32_t stack,std::uint32_t slot,std::uint32_t context) {
    const auto &open=producer::open;
    if (!open.ticket.chrome_only || open.stack<stack || open.stack-stack!=128 ||
        open.ticket.slot!=slot || open.draw_context!=context)return;
    const auto current=std::exchange(producer::open,{});
    const auto source=source_now.load(std::memory_order_acquire);
    if (const auto post=enqueue.load(std::memory_order_acquire))
        post(source && current.ticket.source==source() ? Edge::finish : Edge::cancel,current.ticket);
}
inline void leave(std::uint32_t stack,std::uint32_t slot,std::uint32_t context,bool body_return) {
    if (producer::open.stack!=stack || !producer::open.ticket.serial)return;
    const auto current=std::exchange(producer::open,{});
    const auto source=source_now.load(std::memory_order_acquire);
    const auto post=enqueue.load(std::memory_order_acquire);
    if (!post)return;
    const bool complete=body_return && current.ticket.slot==slot &&
        current.draw_context==context && source && current.ticket.source==source();
    post(complete ? current.body : Edge::cancel,current.ticket);
}
} // namespace at1::dialogue_scene
