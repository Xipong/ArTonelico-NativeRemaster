#pragma once
// Source ownership travels beside the original DMA bytes. The graphics owner
// never reads the guest stack, a live pointer, or the EE scratchpad tracker.
#include "at1_ui_coordinates.hpp"
#include "at1_presented_geometry.hpp"
#include "at1_scene_source.hpp"
#include "ps2/scratch_revision.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace at1::hud_packets {
inline constexpr unsigned bank_bytes=8192, capacity=256;
enum class Family : std::uint32_t { party=1, encounter=2, burst=3, dialogue_advance=4, portrait_left=5, portrait_right=6, encounter_retired=7, party_burst_fill=8, party_card=9, party_bar=10, party_burst_frame=11, dialogue_actor_tip=12, pointer_group=13, source_sprite=14, source_tile=15 };
constexpr bool scene_party(Family f) {
    return f==Family::party_burst_fill || f==Family::party_burst_frame || f==Family::party_card || f==Family::party_bar;
}
constexpr bool scene_party_card(Family f) {return f==Family::party_card || f==Family::party_bar;}
constexpr bool scene_dialogue_tip(Family f) {return f==Family::dialogue_actor_tip;}
constexpr bool exact_scene_sprite(Family f) {return scene_party(f) || scene_dialogue_tip(f);}
constexpr bool exact_packet(Family f) {return exact_scene_sprite(f) || f==Family::pointer_group || f==Family::source_sprite;}
constexpr bool source_material(Family f) {return f==Family::source_sprite || f==Family::source_tile;}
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
    std::uint32_t offset{}, owner{};
    Family family=Family::party;
    std::uint32_t reserved{}; // portrait endpoint count or encounter/Burst part ordinal
    std::uint64_t original{}, actual{}, frame{}, epoch{};
    ui_coordinates::DisplayMetrics display{};
    PortraitTicket portrait{};
    std::uint64_t scene_invocation{};
    TextureSource texture{};
};
struct Claims {
    std::uint32_t count{}, reserved{};
    std::uint64_t serial{};
    std::array<Vertex,capacity> vertices{};
};
static_assert(std::is_trivially_copyable_v<Claims>);
inline std::atomic_bool enabled{false};
using FrameProvider=std::uint64_t(*)();
inline std::atomic<FrameProvider> frame_provider{nullptr};
inline std::uint64_t source_frame(){const auto fn=frame_provider.load(std::memory_order_acquire);return fn?fn():0;}
inline std::atomic<std::uint64_t> epoch{1};
inline std::uint64_t next_serial=1;
using SpritePacket = std::array<std::uint8_t,80>;
inline constexpr std::uint64_t burst_fill_tag=0x8400000000008001ull, burst_fill_regs=0xf5353160ull;
inline constexpr std::uint64_t party_bar_tag=0x4400000000008001ull, party_bar_regs=0x5510;
inline constexpr std::uint64_t tile_material_tag=0x3400000000008001ull, tile_material_regs=0xf160;
inline constexpr std::uint64_t tile_tag=0x4400000000008000ull, tile_regs=0x5353;
constexpr unsigned packet_size(Family f) {return f==Family::party_bar?48:80;}
constexpr unsigned first_xyz(Family f) {return f==Family::party_bar?32:48;}
constexpr unsigned last_xyz(Family f) {return f==Family::party_bar?40:64;}
struct Pending {
    Vertex vertex;
    ps2::scratch_revision::LaneSnapshot revision;
    ps2::scratch_revision::Snapshot packet;
    SpritePacket bytes;
    std::array<ps2::scratch_revision::LaneSnapshot,6> bar{};
};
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
inline std::array<std::uint64_t,128> issued{};
// Keep only written lanes, in source offset order. Restaging a lane replaces
// its witness; the physical lane count still bounds each bank.
inline std::array<std::vector<Pending>,2> pending;
inline std::atomic<unsigned> staged_banks{};
inline bool family_valid(Family f) {
    return f==Family::party || f==Family::encounter || f==Family::burst || f==Family::dialogue_advance ||
        f==Family::encounter_retired || f==Family::source_tile || exact_packet(f) || portrait_family(f);
}
constexpr bool whole_packet(Family f) {return portrait_family(f) || f==Family::encounter_retired || exact_packet(f);}
inline bool valid(const Vertex &v,unsigned bytes) {
    if ((v.offset&7u) || bytes<8 || v.offset>bytes-8 || !v.owner || !family_valid(v.family) ||
        !v.frame || !v.epoch || (!scene_dialogue_tip(v.family) && !ui_coordinates::valid(v.display))) return false;
    if (scene_dialogue_tip(v.family))
        return v.scene_invocation && !v.reserved && v.portrait==PortraitTicket{} && v.original==v.actual;
    if (v.family==Family::source_sprite)
        return bool(v.texture) && !v.scene_invocation && !v.reserved &&
            v.portrait==PortraitTicket{} && v.original==v.actual;
    if (v.family==Family::source_tile)
        return bool(v.texture) && !v.scene_invocation && !(v.reserved&15u) &&
            v.offset>=v.reserved+72 && v.offset/bank_bytes==v.reserved/bank_bytes &&
            (v.offset-v.reserved)%16==8 && v.portrait==PortraitTicket{} && v.original==v.actual;
    if (v.family==Family::pointer_group)
        return v.scene_invocation && v.reserved<presented_geometry::parts_capacity &&
            v.portrait==PortraitTicket{} && v.original==v.actual;
    if (scene_party(v.family))
        return v.scene_invocation && v.reserved<party_capacity && v.portrait==PortraitTicket{} && v.original==v.actual;
    if (v.scene_invocation) return false;
    if (portrait_family(v.family)) {
        const unsigned count=v.reserved/2;
        return v.reserved<=capacity && !(v.reserved&1) && v.portrait.invocation &&
               v.portrait.portrait_count && v.portrait.portrait_count<count && v.portrait.ordinal<count &&
               v.original==v.actual;
    }
    return v.portrait==PortraitTicket{} && (v.family==Family::encounter_retired ?
        v.reserved>=1 && v.reserved<=3 && v.original==v.actual : !v.reserved);
}
inline bool same_owner(const Vertex &a,const Vertex &b) {
    return a.owner==b.owner && a.family==b.family && a.frame==b.frame && a.epoch==b.epoch && a.display==b.display;
}
inline bool same_sprite(const Vertex &a,const Vertex &b) {
    return same_owner(a,b) && a.texture==b.texture &&
           (!source_material(a.family) || (a.reserved==b.reserved && b.offset==a.offset+16)) &&
           (!exact_packet(a.family) || a.family==Family::source_sprite ||
           (a.scene_invocation && a.scene_invocation==b.scene_invocation && a.reserved==b.reserved &&
            b.offset==a.offset+last_xyz(a.family)-first_xyz(a.family))) &&
           (a.family!=Family::encounter_retired || (a.reserved==b.reserved && b.offset==a.offset+16)) &&
           (!portrait_family(a.family) ||
           (a.portrait.invocation && a.reserved==b.reserved && a.portrait==b.portrait && b.offset==a.offset+16));
}
inline bool valid(const Claims &c,unsigned bytes) {
    if(c.reserved || c.count>capacity || (c.count&&!c.serial))return false;
    unsigned end=0;
    for(unsigned i=0;i<c.count;++i){const auto &v=c.vertices[i];
        if(!valid(v,bytes) || v.offset<end)return false;
        end=v.offset+8;
    }
    return true;
}
inline void discard_range(unsigned offset,std::size_t bytes) {
    if (!bytes) return;
    const auto mask=offset>=2*bank_bytes || bytes>2*bank_bytes-offset ||
        offset/bank_bytes!=(offset+bytes-1)/bank_bytes ? 3u : 1u<<(offset/bank_bytes);
    if (!(staged_banks.load(std::memory_order_acquire)&mask)) return;
    std::lock_guard lock(mutex);
    for (unsigned bank=0;bank<pending.size();++bank)
        if (mask&(1u<<bank)) pending[bank].clear();
    staged_banks.fetch_and(~mask,std::memory_order_release);
}
inline void discard_pending() {discard_range(0,2*bank_bytes);}
inline void on_kernel_yield() {
    if (!staged_banks.load(std::memory_order_acquire)) return;
    std::lock_guard lock(mutex);
    // Completed scene parts are bound to all 80 original packet bytes, not
    // a suspended writer stack. The DMA seal still verifies every lane.
    unsigned mask=0;
    for (unsigned index=0;index<pending.size();++index) {
        auto &bank=pending[index];
        std::erase_if(bank, [](const Pending &item) {
            return !portrait_family(item.vertex.family) && !exact_packet(item.vertex.family) && item.vertex.family!=Family::source_tile;
        });
        if (!bank.empty()) mask|=1u<<index;
    }
    staged_banks.store(mask,std::memory_order_release);
}
inline bool has_staged(unsigned bank) {
    return bank<pending.size() && (staged_banks.load(std::memory_order_acquire)&(1u<<bank))!=0;
}
inline bool overlaps_pending(unsigned offset,unsigned bytes) {
    if (!has_staged(offset/bank_bytes)) return false;
    std::lock_guard lock(mutex);
    if (!enabled.load(std::memory_order_acquire)) return false;
    return std::ranges::any_of(pending[offset/bank_bytes],[&](const Pending &item) {
        const auto &v=item.vertex;
        if (v.epoch!=epoch.load(std::memory_order_acquire) ||
            !ps2::scratch_revision::matches64(item.revision)) return false;
        const bool whole=whole_packet(v.family);
        const auto at=whole || v.family==Family::source_tile ? item.packet.offset : v.offset;
        const auto size=v.family==Family::source_tile ? v.offset+8-at : whole ? packet_size(v.family) : 8u;
        return at<offset+bytes && offset<at+size;
    });
}
inline void reset() {
    std::lock_guard lock(mutex);
    for(auto &bank:pending)bank.clear();
    staged_banks.store(0,std::memory_order_release);
    issued={};
    frame_rosters={};
    party_consumed=0;
    auto value=epoch.load(std::memory_order_relaxed);
    if(value==UINT64_MAX){enabled.store(false);return;}
    epoch.store(value+1,std::memory_order_release);
}
namespace detail {
// Inputs own one bank and epoch. Publishing while locked keeps the DMA mask
// and the ordered list in step, including a partial insertion failure.
inline bool stage_pending(std::span<const Pending> items) {
    const auto &first=items.front().vertex;
    const std::lock_guard lock(mutex);
    if (first.epoch!=epoch.load(std::memory_order_relaxed) || !enabled.load(std::memory_order_relaxed)) return false;
    const auto index=first.offset/bank_bytes;
    auto &bank=pending[index];
    const bool was_empty=bank.empty();
    try {
        for (const auto &item:items) {
            const auto slot=std::lower_bound(bank.begin(),bank.end(),item.vertex.offset,
                [](const Pending &entry,unsigned offset){return entry.vertex.offset<offset;});
            if (slot!=bank.end() && slot->vertex.offset==item.vertex.offset) *slot=item;
            else bank.insert(slot,item);
        }
    } catch (const std::bad_alloc &) {
        bank.clear();
        staged_banks.fetch_and(~(1u<<index),std::memory_order_release);
        return false;
    }
    if (was_empty) staged_banks.fetch_or(1u<<index,std::memory_order_release);
    return true;
}
}
// Called AFTER an authenticated original store. A byte-identical rewrite
// changes its lane revision and cannot resurrect this witness at DMA time.
inline bool stage(Vertex value, ps2::scratch_revision::Snapshot packet={}, const SpritePacket *bytes=nullptr) {
    // A producer that owns a multi-sprite invocation supplies its birth
    // epoch. Never relabel its delayed stores after reset.
    if(!value.epoch)value.epoch=epoch.load(std::memory_order_acquire);
    if(!enabled.load(std::memory_order_acquire) || value.family==Family::source_tile || !valid(value,2*bank_bytes))return false;
    if (exact_packet(value.family)!=bool(bytes)) return false;
    const auto bar=value.family==Family::party_bar;
    const auto revision=ps2::scratch_revision::snapshot64(value.offset);
    if(!ps2::scratch_revision::matches64(revision) || (whole_packet(value.family) &&
       ((!bar && !ps2::scratch_revision::matches(packet)) ||
        (value.offset!=packet.offset+first_xyz(value.family) && value.offset!=packet.offset+last_xyz(value.family)))))return false;
    Pending item{value,revision,packet,bytes?*bytes:SpritePacket{}};
    if (bar) {
        if ((packet.offset&15) || packet.offset%bank_bytes>bank_bytes-48) return false;
        for (unsigned i=0;i<item.bar.size();++i) {
            item.bar[i]=ps2::scratch_revision::snapshot64(packet.offset+8*i);
            if (!ps2::scratch_revision::matches64(item.bar[i])) return false;
        }
    }
    return detail::stage_pending(std::span{&item,1});
}

// A tiled material header precedes many 32-byte UV/XYZ pairs. Freeze only
// its identity lanes and this pair: later tiles must not revoke earlier ones.
// bytes = first 32 header bytes, 16-byte tile tag, 32-byte UV/XYZ pair.
inline bool stage_tile(Vertex value,unsigned header,unsigned tuple,const SpritePacket &bytes) {
    if(!value.epoch)value.epoch=epoch.load(std::memory_order_acquire);
    value.family=Family::source_tile;value.reserved=header;value.offset=tuple+8;
    std::memcpy(&value.actual,bytes.data()+56,8);value.original=value.actual;
    auto second=value;second.offset+=16;
    std::memcpy(&second.actual,bytes.data()+72,8);second.original=second.actual;
    if(!enabled.load(std::memory_order_acquire) || !valid(value,2*bank_bytes) || !valid(second,2*bank_bytes) ||
        (tuple&15u) || (tuple-header-64)%32 || tuple%bank_bytes>bank_bytes-32) return false;
    const auto material=ps2::scratch_revision::snapshot80(header);
    if(!ps2::scratch_revision::matches(material))return false;
    Pending item{value,ps2::scratch_revision::snapshot64(value.offset),material,bytes};
    for(unsigned i=0;i<4;++i) {
        item.bar[i]=ps2::scratch_revision::snapshot64(tuple+8*i);
        if(!ps2::scratch_revision::matches64(item.bar[i]))return false;
    }
    std::array items{item,item};items[1].vertex=second;items[1].revision=item.bar[3];
    return detail::stage_pending(items);
}

inline void stage_encounter(Vertex first,std::uint64_t xyz1) {
    first.family=Family::encounter;
    first.offset+=first_xyz(first.family);
    auto second=first;
    second.offset+=last_xyz(first.family)-first_xyz(first.family);
    second.original=second.actual=xyz1;
    if (!valid(first,2*bank_bytes) || !valid(second,2*bank_bytes)) return;
    if (first.offset/bank_bytes!=second.offset/bank_bytes) {
        stage(first);
        stage(second);
        return;
    }
    const auto initial=ps2::scratch_revision::snapshot64(first.offset);
    const auto terminal=ps2::scratch_revision::snapshot64(second.offset);
    if (!initial.epoch || !terminal.epoch) return;
    const std::array items{Pending{first,initial,{},{}}, Pending{second,terminal,{},{}}};
    detail::stage_pending(items);
}

// This group already owns both endpoints as ordinary fallback draws. On
// window admission the caller changes the GIF tag nibble, preserving both
// lane stamps. Attach the new whole-packet proof without reinserting lanes.
inline bool promote_encounter(std::span<const ps2::scratch_revision::Snapshot> packets,
                              Vertex owner,unsigned leaf) {
    if (packets.empty() || packets.size()>3) return false;
    const auto index=packets.front().offset/bank_bytes;
    if (index>=pending.size() || !has_staged(index)) return false;
    const std::lock_guard lock(mutex);
    if (owner.epoch!=epoch.load(std::memory_order_relaxed) ||
        !enabled.load(std::memory_order_relaxed)) return false;
    auto &bank=pending[index];
    std::array<Pending *,6> selected{};
    for (unsigned i=0;i<packets.size();++i) {
        const auto &packet=packets[i];
        if (packet.offset/bank_bytes!=index || !ps2::scratch_revision::matches(packet)) return false;
        for (unsigned j=0;j<2;++j) {
            const auto offset=packet.offset+first_xyz(Family::encounter)+j*16;
            const auto slot=std::lower_bound(bank.begin(),bank.end(),offset,
                [](const Pending &item,unsigned address){return item.vertex.offset<address;});
            if (slot==bank.end() || slot->vertex.offset!=offset) return false;
            const auto &v=slot->vertex;
            if (v.family!=Family::encounter || v.owner!=leaf || v.frame!=owner.frame ||
                v.epoch!=owner.epoch || v.display!=owner.display || !ps2::scratch_revision::matches64(slot->revision))
                return false;
            selected[2*i+j]=&*slot;
        }
    }
    for (unsigned i=0;i<packets.size();++i) {
        for (unsigned j=0;j<2;++j) {
            auto &item=*selected[2*i+j];
            item.vertex.family=Family::encounter_retired;
            item.vertex.owner=owner.owner;
            item.vertex.reserved=i+1;
            item.packet=packets[i];
        }
    }
    return true;
}
// A DMA attempt consumes the bank's metadata, including every rejected entry.
inline void seal(unsigned offset,std::span<const std::uint8_t> bytes,Claims &out) {
    out.count=0;out.reserved=0;out.serial=0;
    if((offset!=0 && offset!=bank_bytes) || bytes.empty() || bytes.size()>bank_bytes || (bytes.size()&15))return;
    const auto index=offset/bank_bytes;
    if (!has_staged(index)) return;
    std::lock_guard lock(mutex);
    auto &bank=pending[index];
    staged_banks.fetch_and(~(1u<<index),std::memory_order_release);
    if(next_serial==UINT64_MAX){bank.clear();return;}
    for(const auto &item:bank){
        const auto &v=item.vertex;
        if(!enabled.load(std::memory_order_acquire) || v.epoch!=epoch.load(std::memory_order_acquire) ||
           !ps2::scratch_revision::matches64(item.revision) || v.offset<offset || v.offset-offset+8>bytes.size())continue;
        const auto size=packet_size(v.family);
        if(v.family==Family::source_tile) {
            const auto header=item.packet.offset;
            const auto tuple=item.bar[0].offset;
            if(header<offset || tuple<offset || header-offset+64>bytes.size() || tuple-offset+32>bytes.size() ||
               !ps2::scratch_revision::matches(item.packet) ||
               !std::ranges::all_of(std::span{item.bar}.first(4),ps2::scratch_revision::matches64) ||
               std::memcmp(item.bytes.data(),bytes.data()+header-offset,32) ||
               std::memcmp(item.bytes.data()+32,bytes.data()+header-offset+48,16) ||
               std::memcmp(item.bytes.data()+48,bytes.data()+tuple-offset,32))continue;
        }
        if(whole_packet(v.family) && (item.packet.offset<offset || item.packet.offset-offset+size>bytes.size() ||
            (v.family==Family::party_bar ? !std::ranges::all_of(item.bar, ps2::scratch_revision::matches64) :
             !ps2::scratch_revision::matches(item.packet))))continue;
        if(exact_packet(v.family) && !std::equal(item.bytes.begin(),item.bytes.begin()+size,
            bytes.data()+item.packet.offset-offset)) continue;
        std::uint64_t actual{};std::memcpy(&actual,bytes.data()+v.offset-offset,8);
        if(actual!=v.actual)continue;
        if(out.count==capacity){out.count=0;break;}
        out.vertices[out.count]=v;
        if(v.family==Family::source_tile)out.vertices[out.count].reserved-=offset;
        out.vertices[out.count++].offset-=offset;
    }
    bank.clear();
    // A group may span DMA banks; a sprite may not. Each 80-byte packet
    // and its endpoint revisions are checked above, and Walker only lends
    // matching endpoints to its second XYZ. The render owner, not DMA,
    // decides whether the full ordered invocation is still reversible.
    if(out.count){
        const auto free=std::find(issued.begin(),issued.end(),0);
        if(free==issued.end()){out.count=0;return;}
        out.serial=next_serial++;*free=out.serial;
    }
}
inline Claims seal(unsigned offset,std::span<const std::uint8_t> bytes) {
    Claims out{};seal(offset,bytes,out);return out;
}
inline void drop(const Claims &c) {
    if(!c.serial)return;
    std::lock_guard lock(mutex);
    for(auto &token:issued)if(token==c.serial){token=0;break;}
}
// Take once on render, or drop on any transfer/render refusal. A bounded
// token registry avoids racing a shared render cursor from EE/VU fallbacks.
inline bool accept(const Claims &c,unsigned bytes) {
    std::lock_guard lock(mutex);
    if(!c.serial)return false;
    for(auto &token:issued)if(token==c.serial){token=0;return valid(c,bytes)&&c.count;}
    return false;
}
inline const Vertex *find(const Claims &c,unsigned offset) {
    for(unsigned i=0;i<c.count;++i){const auto &v=c.vertices[i];if(v.offset==offset)return &v;if(v.offset>offset)break;}
    return nullptr;
}
struct Pair {Vertex first,second;};
inline bool current(const Pair &p) {
    return enabled.load(std::memory_order_acquire) && same_sprite(p.first,p.second) &&
        p.first.epoch==epoch.load(std::memory_order_acquire);
}
// Window ownership is separate from proof of source identity. A party card
// combines source-over artwork with destination-dependent additive HP/MP
// strips. The window layer cannot composite those strips; lending it only
// the eligible artwork (or a prepared caption) splits one card over two
// targets. Keep the entire owner on the ordered original-target route.
// This scope exists only around the second XYZ or its native caption.
inline thread_local const Pair *active=nullptr;
// Separate scope because the portrait is an ordered scene primitive, never
// window HUD, even when this same packet walker authenticates its endpoints.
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
// Per GIF walk, never retained across a fragmented/masked transfer. Both
// endpoints must be authentic members of the same source owner and frame.
class Walker {
    const std::uint8_t *bytes_=nullptr;
    const Claims *claims_=nullptr;
    const std::uint8_t *party_tag_=nullptr;
    const std::uint8_t *tile_tag_=nullptr;
    bool party_bar_{};
    std::optional<Vertex> first_;
public:
    Walker()=default;
    Walker(const std::uint8_t *bytes,const Claims &claims):bytes_(bytes),claims_(&claims){}
    void begin_tag(const std::uint8_t *tag,unsigned remaining,std::uint64_t lo,std::uint64_t hi) {
        party_bar_=remaining>=3 && lo==party_bar_tag && hi==party_bar_regs;
        party_tag_=bytes_ && (party_bar_ || (remaining>=5 && lo==burst_fill_tag && hi==burst_fill_regs)) ? tag : nullptr;
        const auto tiles=unsigned(lo&0x7fff);
        tile_tag_=bytes_ && tiles && remaining>=1+2*tiles && (lo&~0x7fffull)==tile_tag && hi==tile_regs ? tag : nullptr;
    }
    std::optional<Pair> endpoint(const std::uint8_t *word,std::uint64_t value,bool first) {
        const auto *v=bytes_&&claims_&&word>=bytes_?find(*claims_,unsigned(word-bytes_)):nullptr;
        if(!v || v->actual!=value || v->epoch!=epoch.load(std::memory_order_acquire)){first_.reset();return {};}
        if(exact_packet(v->family) && (!party_tag_ || party_bar_!=(v->family==Family::party_bar) ||
           word!=party_tag_+(first?first_xyz(v->family):last_xyz(v->family)))) {
            first_.reset();return {};
        }
        if(v->family==Family::source_tile && (!tile_tag_ || tile_tag_!=bytes_+v->reserved+48 ||
           (v->offset-v->reserved-64)%32!=(first?8u:24u))) {first_.reset();return {};}
        if(first){first_=*v;return {};}
        auto a=std::move(first_);first_.reset();
        if(!a || !same_sprite(*a,*v))return {};
        return Pair{*a,*v};
    }
    std::optional<Pair> caption(const std::uint8_t *packet) const {
        if(!bytes_ || !claims_ || packet<bytes_)return {};
        const auto offset=unsigned(packet-bytes_);
        const auto *a=find(*claims_,offset+48),*b=find(*claims_,offset+64);
        if(!a || !b || !same_owner(*a,*b) || whole_packet(a->family))return {};
        std::uint64_t actual0{},actual1{};
        std::memcpy(&actual0,packet+48,8);std::memcpy(&actual1,packet+64,8);
        if(a->actual!=actual0 || b->actual!=actual1)return {};
        Pair p{*a,*b};return current(p)?std::optional<Pair>{p}:std::nullopt;
    }
    bool awaiting_retired() const noexcept {return first_ && first_->family==Family::encounter_retired;}
    void clear(){first_.reset();}
};
} // namespace at1::hud_packets

namespace at1::presented_geometry {
inline bool publish(Source source) noexcept try {
    if (!active || refused || source.ticket!=active || !source.actions || !source.count ||
        source.ticket.packet_epoch!=hud_packets::epoch.load(std::memory_order_acquire)) return false;
    source.parts=parts;
    auto owned=std::make_shared<const Source>(std::move(source));
    std::lock_guard lock(hud_packets::mutex);
    auto &slot=hud_packets::frame_rosters[owned->ticket.identity.source%hud_packets::frame_rosters.size()];
    if (owned->ticket.packet_epoch!=hud_packets::epoch.load(std::memory_order_relaxed) ||
        slot.frame>owned->ticket.identity.source) return false;
    if (slot.frame!=owned->ticket.identity.source) slot={owned->ticket.identity.source,{},{}};
    slot.pointer=std::move(owned);
    return true;
} catch (const std::bad_alloc &) {return false;}
inline std::shared_ptr<const Source> find(std::uint64_t frame) {
    std::lock_guard lock(hud_packets::mutex);
    const auto &slot=hud_packets::frame_rosters[frame%hud_packets::frame_rosters.size()];
    const auto &source=slot.pointer;
    return slot.frame==frame && source && source->ticket.packet_epoch==hud_packets::epoch.load(std::memory_order_relaxed) ? source : nullptr;
}
} // namespace at1::presented_geometry
