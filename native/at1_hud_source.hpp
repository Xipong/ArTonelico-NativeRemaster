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
#include <mutex>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

namespace at1::hud_source {
inline constexpr unsigned capacity=256;
enum class Family : std::uint32_t { party=1, encounter=2, burst=3, dialogue_advance=4, portrait_left=5, portrait_right=6, encounter_retired=7, party_burst_fill=8, party_card=9, party_bar=10, party_burst_frame=11, dialogue_actor_tip=12, pointer_group=13, source_sprite=14 };
constexpr bool scene_party(Family f) {
    return f==Family::party_burst_fill || f==Family::party_burst_frame || f==Family::party_card || f==Family::party_bar;
}
constexpr bool scene_party_card(Family f) {return f==Family::party_card || f==Family::party_bar;}
constexpr bool scene_dialogue_tip(Family f) {return f==Family::dialogue_actor_tip;}
constexpr bool exact_scene_sprite(Family f) {return scene_party(f) || scene_dialogue_tip(f);}
constexpr bool source_material(Family f) {return f==Family::source_sprite;}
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
    TextureSource texture{};
};
inline std::atomic_bool enabled{false};
using FrameProvider=std::uint64_t(*)();
inline std::atomic<FrameProvider> frame_provider{nullptr};
inline std::uint64_t source_frame(){const auto fn=frame_provider.load(std::memory_order_acquire);return fn?fn():0;}
inline std::atomic<std::uint64_t> epoch{1};
inline std::mutex mutex;
struct ScenePartyTicket {
    std::uint64_t invocation{}, frame{}, epoch{};
    ui_coordinates::DisplayMetrics display{};
    bool operator==(const ScenePartyTicket &) const = default;
};
struct PartyCanvas {ScenePartyTicket ticket; unsigned ordinal; bool card;};
inline thread_local const PartyCanvas *active_party_canvas=nullptr;
class PartyCanvasScope {
    const PartyCanvas *previous_;
public:
    explicit PartyCanvasScope(const PartyCanvas *part):previous_(std::exchange(active_party_canvas,part)) {}
    ~PartyCanvasScope() {active_party_canvas=previous_;}
};
struct PartyRoster {ScenePartyTicket ticket{}; unsigned count{};};
// One source invocation per picture. This is a receipt for issued commands,
// not renderer admission. No render callback or extra flush on EE Return.
struct FrameRoster {
    std::uint64_t frame{};
    PartyRoster party;
    std::shared_ptr<const presented_geometry::Source> pointer;
};
inline std::array<FrameRoster,4> frame_rosters{};
inline std::uint64_t party_consumed{};
inline bool begin_party(const ScenePartyTicket &t) {
    std::lock_guard lock(mutex);
    if (!t.frame || t.frame<=party_consumed || t.epoch!=epoch.load(std::memory_order_relaxed)) return false;
    auto &frame=frame_rosters[t.frame%frame_rosters.size()];
    if (frame.frame>t.frame) return false;
    if (frame.frame!=t.frame) frame={t.frame,{},{}};
    auto &slot=frame.party;
    if (slot.ticket.frame>=t.frame) {
        if (slot.ticket.frame==t.frame) slot.count=0,slot.ticket.invocation=0;
        return false;
    }
    slot={t,0};
    return true;
}
inline void publish_party(const ScenePartyTicket &t,unsigned count) {
    std::lock_guard lock(mutex);
    auto &slot=frame_rosters[t.frame%frame_rosters.size()].party;
    if (t.frame>party_consumed && slot.ticket==t && count<=party_capacity) slot.count=count;
}
inline PartyRoster take_party(std::uint64_t frame) {
    std::lock_guard lock(mutex);
    if (!frame || frame<=party_consumed) return {};
    party_consumed=frame;
    auto &slot=frame_rosters[frame%frame_rosters.size()].party;
    if (slot.ticket.frame!=frame || slot.ticket.epoch!=epoch.load(std::memory_order_relaxed)) return {};
    return std::exchange(slot,{});
}
inline bool valid(const TextureSource &source) noexcept {
    using Id=ps2::at1_tim2_transfer::SourceIdentity;
    const auto id=[](const auto &s){return Id{s.object,s.part,s.bank}.valid();};
    if(!source || (source.surface && (source.image || source.palette)) ||
       !id(source.image) || !id(source.palette.image) || source.image.part)return false;
    if(source.palette && (source.palette.image.part!=1 || source.palette.first>=512 ||
       (source.palette.count!=16 && source.palette.count!=256) ||
       source.palette.row>1023 || source.palette.column>1008 ||
       source.palette.order>ps2::scene_source::PaletteSource::Order::index8))return false;
    return true;
}
inline bool family_valid(Family f){return unsigned(f)>=1 && unsigned(f)<=unsigned(Family::source_sprite);}
inline bool valid(const Vertex &v){
    if(!v.owner || !v.frame || !v.epoch || !family_valid(v.family) ||
       (!scene_dialogue_tip(v.family) && !ui_coordinates::valid(v.display)) ||
       (v.texture && !valid(v.texture)))return false;
    if(scene_dialogue_tip(v.family))
        return v.scene_invocation && !v.reserved && v.portrait==PortraitTicket{} && v.original==v.actual;
    if(v.family==Family::source_sprite)
        return valid(v.texture) && !v.scene_invocation && !v.reserved &&
            v.portrait==PortraitTicket{} && v.original==v.actual;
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
    return same_owner(a,b) && a.texture==b.texture && a.reserved==b.reserved &&
        a.scene_invocation==b.scene_invocation && a.portrait==b.portrait;
}
inline void reset(){
    std::lock_guard lock(mutex);
    frame_rosters={};party_consumed=0;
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
// This scope surrounds one completed native primitive or prepared caption.
inline thread_local const Pair *active=nullptr;
// Separate scope because the portrait is an ordered scene primitive, never
// window HUD. Both endpoints retain the source invocation.
inline thread_local const Pair *active_portrait=nullptr;
inline thread_local const Pair *active_scene_party=nullptr;
inline thread_local const Pair *active_dialogue_tip=nullptr;
inline thread_local const Pair *active_pointer=nullptr;
// Every authenticated source sprite, including owners that stay in the
// original target, lends its immutable material to the scene recorder.
inline thread_local const Pair *active_source=nullptr;
class Scope {
    const Pair *previous_;
    const Pair *previous_portrait_;
    const Pair *previous_scene_party_;
    const Pair *previous_dialogue_tip_;
    const Pair *previous_pointer_;
    const Pair *previous_source_;
public:
    explicit Scope(const Pair *p):previous_(active),previous_portrait_(active_portrait),previous_scene_party_(active_scene_party),previous_dialogue_tip_(active_dialogue_tip),previous_pointer_(active_pointer),previous_source_(active_source){
        if(p&&!current(*p))p=nullptr;
        active_source=p;
        active_portrait=p&&portrait_family(p->first.family)?p:nullptr;
        active_scene_party=p&&scene_party(p->first.family)?p:nullptr;
        active_dialogue_tip=p&&scene_dialogue_tip(p->first.family)?p:nullptr;
        active_pointer=p&&p->first.family==Family::pointer_group?p:nullptr;
        active=p&&!active_portrait&&!active_scene_party&&!active_dialogue_tip&&!active_pointer&&p->first.family!=Family::party&&p->first.family!=Family::encounter_retired&&!source_material(p->first.family)?p:nullptr;
    }
    ~Scope(){active=previous_;active_portrait=previous_portrait_;active_scene_party=previous_scene_party_;active_dialogue_tip=previous_dialogue_tip_;active_pointer=previous_pointer_;active_source=previous_source_;}
};
} // namespace at1::hud_source

namespace at1::presented_geometry {
inline bool publish(Source source) noexcept try {
    if (!active || refused || source.ticket!=active || !source.actions || !source.count ||
        source.ticket.packet_epoch!=hud_source::epoch.load(std::memory_order_acquire)) return false;
    source.parts=parts;
    auto owned=std::make_shared<const Source>(std::move(source));
    std::lock_guard lock(hud_source::mutex);
    auto &slot=hud_source::frame_rosters[owned->ticket.identity.source%hud_source::frame_rosters.size()];
    if (owned->ticket.packet_epoch!=hud_source::epoch.load(std::memory_order_relaxed) ||
        slot.frame>owned->ticket.identity.source) return false;
    if (slot.frame!=owned->ticket.identity.source) slot={owned->ticket.identity.source,{},{}};
    slot.pointer=std::move(owned);
    return true;
} catch (const std::bad_alloc &) {return false;}
inline std::shared_ptr<const Source> find(std::uint64_t frame) {
    std::lock_guard lock(hud_source::mutex);
    const auto &slot=hud_source::frame_rosters[frame%hud_source::frame_rosters.size()];
    const auto &source=slot.pointer;
    return slot.frame==frame && source && source->ticket.packet_epoch==hud_source::epoch.load(std::memory_order_relaxed) ? source : nullptr;
}
} // namespace at1::presented_geometry
