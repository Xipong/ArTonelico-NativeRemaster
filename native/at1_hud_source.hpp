#pragma once
// Immutable source ownership accompanies completed native draws. The render
// owner sees no guest pointer, packet cursor or scratchpad revision.
#include "at1_ui_coordinates.hpp"
#include "at1_presented_geometry.hpp"
#include "at1_scene_source.hpp"
#include "at1_tim2_transfer.hpp"
#include <array>
#include <atomic>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

namespace at1::hud_source {
inline constexpr unsigned capacity=256;
enum class Family : std::uint32_t { party=1, encounter=2, burst=3, dialogue_advance=4, portrait_left=5, portrait_right=6, encounter_retired=7, party_burst_fill=8, party_card=9, party_bar=10, party_burst_frame=11, dialogue_actor_tip=12, pointer_group=13 };
constexpr bool scene_party(Family f) {
    return f==Family::party_burst_fill || f==Family::party_burst_frame || f==Family::party_card || f==Family::party_bar;
}
constexpr bool scene_party_card(Family f) {return f==Family::party_card || f==Family::party_bar;}
constexpr bool scene_dialogue_tip(Family f) {return f==Family::dialogue_actor_tip;}
inline constexpr unsigned party_capacity=160;
constexpr bool portrait_family(Family f) noexcept {
    return f==Family::portrait_left || f==Family::portrait_right;
}
// Both endpoints of the same sprite carry the exact ordered source intent.
// Presence is not permission to shift a primitive: only the scene recorder
// can commit the complete invocation before it exports any member.
struct PortraitTicket {
    std::uint64_t invocation{};
    std::uint16_t ordinal{}, portrait_count{}; // sprite units, not XYZ endpoints
    bool operator==(const PortraitTicket &) const = default;
};
// The author selects an image and palette before its ordered command is
// copied. TEX0 verifies the material boundary; it is not the resource key.
struct TextureSource {
    std::uint64_t tex0{};
    ps2::scene_source::ImageSource image{};
    ps2::scene_source::PaletteSource palette{};
    std::uint64_t surface{};
    explicit operator bool() const noexcept { return bool(image) || surface!=0; }
    bool operator==(const TextureSource &) const = default;
};
struct Vertex {
    std::uint32_t owner{};
    Family family=Family::party;
    std::uint32_t reserved{}; // portrait endpoint count or encounter/Burst part ordinal
    std::uint64_t original{}, actual{}, frame{}, epoch{};
    ui_coordinates::DisplayMetrics display{};
    PortraitTicket portrait{};
    std::uint64_t scene_invocation{};
};
inline std::atomic_bool enabled{false};
using FrameProvider=std::uint64_t(*)();
inline std::atomic<FrameProvider> frame_provider{nullptr};
inline std::uint64_t source_frame(){const auto fn=frame_provider.load(std::memory_order_acquire);return fn?fn():0;}
inline std::atomic<std::uint64_t> epoch{1};
struct ScenePartyTicket {
    std::uint64_t invocation{}, frame{}, epoch{};
    ui_coordinates::DisplayMetrics display{};
    bool operator==(const ScenePartyTicket &) const = default;
};
struct PartyCanvas {ScenePartyTicket ticket; unsigned ordinal; bool card, wide_panel{};};
inline thread_local const PartyCanvas *active_party_canvas=nullptr;
class PartyCanvasScope {
    const PartyCanvas *previous_;
public:
    explicit PartyCanvasScope(const PartyCanvas *part):previous_(std::exchange(active_party_canvas,part)) {}
    ~PartyCanvasScope() {active_party_canvas=previous_;}
};
struct PartyRoster {ScenePartyTicket ticket{}; unsigned count{};};
// World space survives the source handoff. Only the displayed camera can
// project a destination, including when a visual pose reuses this source.
struct FieldMarker {
    std::array<float,3> position{};
    std::uint64_t camera{}, generation{}, viewport{};
};
// One source invocation per picture. This is a receipt for issued commands,
// not renderer admission. No render callback or extra flush on EE Return.
struct FrameRoster {
    std::uint64_t frame{};
    PartyRoster party;
    std::shared_ptr<const presented_geometry::Source> pointer;
    FieldMarker marker{};
    ps2::scene_source::CameraKey field_camera{};
};
// EE assembles one source at a time. Its existing ordered picture marker
// carries the finished roster, including when the render owner is delayed.
struct RosterWriter {
    FrameRoster current;
    std::uint64_t sealed{};
    bool select(std::uint64_t frame) {
        if (!frame || frame<sealed || frame<current.frame) return false;
        if (current.frame!=frame) current={frame,{},{}};
        return true;
    }
};
inline thread_local RosterWriter roster_writer;
inline void publish_field(std::uint64_t frame,ps2::scene_source::CameraKey camera,
                          std::uint64_t viewport,const std::array<float,3> *destination) {
    if (frame<=roster_writer.sealed || !roster_writer.select(frame)) return;
    auto &source=roster_writer.current;
    source.field_camera=camera;
    source.marker=destination ? FieldMarker{*destination,camera.identity,camera.generation,viewport} : FieldMarker{};
}
inline bool begin_party(const ScenePartyTicket &t) {
    if (t.epoch!=epoch.load(std::memory_order_acquire) || t.frame<=roster_writer.sealed || !roster_writer.select(t.frame)) return false;
    auto &slot=roster_writer.current.party;
    if (slot.ticket.frame==t.frame) {
        slot.count=0;slot.ticket.invocation=0;
        return false;
    }
    slot={t,0};
    return true;
}
inline void publish_party(const ScenePartyTicket &t,unsigned count) {
    auto &slot=roster_writer.current.party;
    if (t.frame>roster_writer.sealed && slot.ticket==t && count<=party_capacity) slot.count=count;
}
inline FrameRoster seal_roster(std::uint64_t frame) {
    auto &writer=roster_writer;
    if (!frame || frame<writer.sealed) return {};
    writer.sealed=frame;
    return writer.current.frame==frame ? std::exchange(writer.current,{}) : FrameRoster{};
}
inline bool valid(const TextureSource &source) noexcept {
    if(!source || (source.surface && (source.image || source.palette)) ||
       !valid_image_source(source.image) || !valid_image_source(source.palette.image) || source.image.part)return false;
    if(source.palette && (source.palette.image.part!=1 || source.palette.first>=512 ||
       (source.palette.count!=16 && source.palette.count!=256) ||
       source.palette.row>1023 || source.palette.column>1008 ||
       source.palette.order>ps2::scene_source::PaletteSource::Order::index8))return false;
    return true;
}
inline bool family_valid(Family f){return unsigned(f)>=1 && unsigned(f)<=unsigned(Family::pointer_group);}
inline bool valid(const Vertex &v){
    if(!v.owner || !v.frame || !v.epoch || !family_valid(v.family) ||
       (!scene_dialogue_tip(v.family) && !ui_coordinates::valid(v.display)))return false;
    if(scene_dialogue_tip(v.family))
        return v.scene_invocation && !v.reserved && v.portrait==PortraitTicket{} && v.original==v.actual;
    if(v.family==Family::pointer_group)
        return v.scene_invocation && v.reserved<presented_geometry::parts_capacity &&
            v.portrait==PortraitTicket{} && v.original==v.actual;
    if(scene_party(v.family))
        return v.scene_invocation && v.reserved<party_capacity && v.portrait==PortraitTicket{} && v.original==v.actual;
    if(v.scene_invocation)return false;
    if(portrait_family(v.family)){
        const unsigned count=v.reserved/2;
        return v.reserved<=capacity && !(v.reserved&1) && v.portrait.invocation &&
            v.portrait.portrait_count && v.portrait.portrait_count<count && v.portrait.ordinal<count && v.original==v.actual;
    }
    return v.portrait==PortraitTicket{} && (v.family==Family::encounter_retired ?
        v.reserved>=1 && v.reserved<=3 && v.original==v.actual : !v.reserved);
}
inline bool same_owner(const Vertex &a,const Vertex &b){
    return a.owner==b.owner && a.family==b.family && a.frame==b.frame && a.epoch==b.epoch && a.display==b.display;
}
inline bool same_sprite(const Vertex &a,const Vertex &b){
    return same_owner(a,b) && a.reserved==b.reserved &&
        a.scene_invocation==b.scene_invocation && a.portrait==b.portrait;
}
inline void reset(){
    roster_writer={};
    const auto value=epoch.load(std::memory_order_relaxed);
    if(value==UINT64_MAX){enabled.store(false);return;}
    epoch.store(value+1,std::memory_order_release);
}
struct Pair {Vertex first,second;};
inline bool current(const Pair &p) {
    return enabled.load(std::memory_order_acquire) && valid(p.first) && valid(p.second) && same_sprite(p.first,p.second) &&
        p.first.epoch==epoch.load(std::memory_order_acquire);
}
// Window ownership is separate from proof of source identity. A party card
// combines source-over artwork with destination-dependent additive HP/MP
// strips. The window layer cannot composite those strips; lending it only
// the eligible artwork (or a prepared caption) splits one card over two
// targets. Keep the entire owner on the ordered original-target route.
// A scope carries the one exact source pair for this primitive or caption.
inline thread_local const Pair *active_pair=nullptr;
inline const Pair *window_pair() {
    if (!active_pair) return nullptr;
    const auto family=active_pair->first.family;
    if (portrait_family(family) || scene_party(family) || scene_dialogue_tip(family) ||
        family==Family::pointer_group || family==Family::party || family==Family::encounter_retired) return nullptr;
    return active_pair;
}
class Scope {
    const Pair *previous_;
public:
    explicit Scope(const Pair *pair)
        :previous_(std::exchange(active_pair,pair && current(*pair) ? pair : nullptr)) {}
    ~Scope() {active_pair=previous_;}
};
} // namespace at1::hud_source

namespace at1::presented_geometry {
inline bool publish(Source source) noexcept try {
    if (!active || refused || source.ticket!=active || !source.actions || !source.count ||
        source.ticket.packet_epoch!=hud_source::epoch.load(std::memory_order_acquire)) return false;
    source.parts=parts;
    auto &writer=hud_source::roster_writer;
    if (!writer.select(source.ticket.identity.source)) return false;
    writer.current.pointer=std::make_shared<const Source>(std::move(source));
    return true;
} catch (const std::bad_alloc &) {return false;}
} // namespace at1::presented_geometry
