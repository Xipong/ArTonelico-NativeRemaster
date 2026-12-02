#pragma once
// Source draw roster -> exact native color -> checked Present. This is a
// bounded companion to the existing HUD packet lane, not an input policy.
#include "native_input_geometry.hpp"
#include "at1_ui_coordinates.hpp"
#include <algorithm>
#include <atomic>
#include <bitset>
#include <utility>

namespace at1::presented_geometry {
using Identity=desktop_input::GeometryIdentity;
using Bounds=desktop_input::GeometryBounds;
using Receipt=desktop_input::GeometryReceipt;
inline constexpr unsigned parts_capacity=256;
struct Ticket {
    Identity identity;
    std::uint64_t packet_epoch{};
    bool operator==(const Ticket &) const = default;
    explicit operator bool() const noexcept {return identity.serial && identity.source && identity.epoch && identity.viewport && identity.owner && packet_epoch;}
};
struct Source {
    Ticket ticket;
    std::array<Bounds,desktop_input::geometry_capacity> bounds{}; // original logical pixels
    unsigned count{}, parts{};
    bool left_docked{};
    std::uint64_t actions_revision{};
    std::uint64_t dialogue_serial{};
    std::uint32_t dialogue_slot{};
    std::shared_ptr<const void> actions;
};
// EE only. A ticket changes on frame, viewport or modal-owner turnover.
inline thread_local Ticket active;
inline thread_local unsigned parts{};
inline thread_local bool refused{};
inline std::atomic<std::uint64_t> next_serial{1};
inline void begin(Identity identity,std::uint64_t packet_epoch) noexcept {
    identity.serial=active.identity.serial;
    if (active && active.identity==identity && active.packet_epoch==packet_epoch) return;
    active={};parts=0;refused=false;
    if (!identity.source || !identity.epoch || !identity.viewport || !identity.owner || !packet_epoch) return;
    auto serial=next_serial.load(std::memory_order_relaxed);
    for (;;) {
        if (!serial || serial==UINT64_MAX) return; // exhausted identities never wrap/reissue
        if (next_serial.compare_exchange_weak(serial,serial+1,std::memory_order_relaxed)) break;
    }
    identity.serial=serial;active={identity,packet_epoch};
}
inline void cancel() noexcept {active={};parts=0;refused=false;}
inline unsigned issue() noexcept {
    if (!active || refused || parts==parts_capacity) {refused=true;return parts_capacity;}
    return parts++;
}
inline void reject() noexcept {refused=true;}
inline void add(Source &s,ui_coordinates::source::Rect r) noexcept {
    if (r.right<=r.left || r.bottom<=r.top) return;
    if (s.count==s.bounds.size()) {s.actions.reset();return;}
    s.bounds[s.count++]={double(r.left),double(r.top),double(r.right),double(r.bottom)};
}
// Defined at the existing HUD frame owner. Its one mutex, four frame slots
// and packet epoch own both party and pointer source payloads.
inline bool publish(Source source) noexcept;
inline std::shared_ptr<const Source> find(std::uint64_t frame);
// Render only, attached to one writable native color. Missing/duplicate or
// cross-owner sprites cannot certify a partially executed source invocation.
struct Roster {
    std::uint64_t source{},serial{},packet_epoch{};
    std::bitset<parts_capacity> seen;
    bool refused{};
    void accept(std::uint64_t frame,std::uint64_t invocation,std::uint64_t epoch,unsigned ordinal) noexcept {
        if (refused) return;
        if (!source) source=frame,serial=invocation,packet_epoch=epoch;
        if (!frame || !invocation || !epoch || source!=frame || serial!=invocation || packet_epoch!=epoch ||
            ordinal>=parts_capacity || seen[ordinal]) {refused=true;return;}
        seen.set(ordinal);
    }
    bool complete(const Source &s) const noexcept {
        return !refused && s.parts && s.parts<=parts_capacity && source==s.ticket.identity.source &&
            serial==s.ticket.identity.serial && packet_epoch==s.ticket.packet_epoch && seen.count()==s.parts &&
            (seen>>s.parts).none();
    }
};
inline Receipt project(const std::shared_ptr<const Source> &s,std::uint64_t image,float x_scale,int dx=0) noexcept try {
    if (!s || !s->actions || !image || !s->count || s->count>s->bounds.size() ||
        !std::isfinite(x_scale) || x_scale<=0.f || x_scale>1.f) return {};
    auto out=std::make_shared<desktop_input::PresentedGeometry>();
    out->identity=s->ticket.identity;out->image=image;out->actions=s->actions;out->count=s->count;
    out->actions_revision=s->actions_revision;
    constexpr double extent=ui_coordinates::source::normalized_extent;
    constexpr double width=ui_coordinates::source::width,height=ui_coordinates::source::height;
    const auto offset=s->left_docked ? ui_coordinates::source::left_dock_delta(x_scale) : dx;
    out->left=(1.-x_scale)*extent/2.+offset*x_scale*extent/width;
    out->width=extent*x_scale;out->height=extent;
    for(unsigned i=0;i<s->count;++i) {
        const auto &r=s->bounds[i];
        out->bounds[i]={std::clamp(out->left+r.left*out->width/width,0.,extent),std::clamp(r.top*extent/height,0.,extent),
                        std::clamp(out->left+r.right*out->width/width,0.,extent),std::clamp(r.bottom*extent/height,0.,extent)};
    }
    return out;
} catch (const std::bad_alloc &) {return {};}
} // namespace at1::presented_geometry
