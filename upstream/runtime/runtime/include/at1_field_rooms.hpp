#pragma once

#include "at1_room_qmap.hpp"
#include "ps2/fpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ps2::at1_field_rooms {

// Type 29 is a placed room in the field loader. Other object types embed the
// same guest renderer header but have their own construction and lifetime.
class Rooms {
    struct Proximity {
        unsigned owner,appearance,member;
        std::array<unsigned,3> position;
    };
    using ProximityIndex=std::multimap<double,Proximity>;
public:
    Rooms()=default;
    Rooms(const Rooms &)=delete;
    Rooms &operator=(const Rooms &)=delete;
    Rooms(Rooms &&)=default;
    Rooms &operator=(Rooms &&)=default;
    static constexpr unsigned max_rooms=2048;
    enum class Lane { field, depth };
    enum class QmapBlend { inherit, ignored_high_flags, additive };

    struct Room {
        unsigned address{};
        unsigned flags{};
        unsigned roster{}, roster_end{}, reject_first{};
        std::int16_t group{}, subgroup{};
        std::array<std::int16_t,4> extent{};
        at1_room_qmap::Plan qmap;
        std::vector<ProximityIndex::iterator> proximity;

        [[nodiscard]] bool active() const { return (flags&0x100u)!=0; }
        [[nodiscard]] bool ordered() const { return (flags&0x200u)!=0; }
        [[nodiscard]] bool draws(Lane lane) const {
            return address && active() && ordered()==(lane==Lane::depth);
        }
    };

    [[nodiscard]] unsigned size() const { return unsigned(rooms_.size()); }
    [[nodiscard]] const Room *at(unsigned index) const {
        return index<size() && rooms_[index].address ? &rooms_[index] : nullptr;
    }
    [[nodiscard]] unsigned address(unsigned index) const {
        const auto *room=at(index);
        return room ? room->address : 0;
    }
    [[nodiscard]] const Room *find(unsigned address) const {
        const auto it=addresses_.find(address);
        return it==addresses_.end() ? nullptr : at(it->second);
    }

    // The registry owns geometry across all camera samples and all traversals.
    // Only membership changes publish a new directory. An in-flight traversal
    // can keep the previous directory through retire, checkpoint or replacement.
    [[nodiscard]] const std::shared_ptr<const at1_geometry::WorldRoomDirectory> &visual_directory() const {
        if(!visual_directory_) {
            auto directory=std::make_shared<at1_geometry::WorldRoomDirectory>(size());
            for(unsigned i=0;i<size();++i)
                if(!rooms_[i].qmap.segments.empty())
                    (*directory)[i]=rooms_[i].qmap.segments.front().room;
            visual_directory_=std::move(directory);
        }
        return visual_directory_;
    }

    void clear() {
        visual_directory_.reset();
        rooms_.clear();
        groups_.clear();
        addresses_.clear();
        rejected_steps_.clear();
        qmap_materials_.clear();
        qmap_textures_.clear();
        proximity_.clear();
        indexed_=false;
    }

    // Called after the constructor has finished binding the authored room.
    // The remaining EE draw and release callers use the handle at this seam.
    void publish(unsigned address) {
        if(!span(address,44) || size()==max_rooms || find(address))
            throw std::runtime_error("invalid field room registration");
        append(address,read32(address+40));
    }

    void retire(unsigned index) {
        if(const auto *room=at(index)) {
            addresses_.erase(room->address);
            for(unsigned placement=room->roster;placement<room->roster_end;placement+=48u) {
                rejected_steps_.erase(placement);
                qmap_materials_.erase(placement);
            }
            for(const auto &section:room->qmap.segments)
                for(const auto &binding:section.textures) {
                    if(auto it=qmap_textures_.find(binding.texture);it!=qmap_textures_.end()) {
                        std::erase_if(it->second,[=](const auto &location) {return location.first==index;});
                        if(it->second.empty())qmap_textures_.erase(it);
                    }
                }
            for(const auto entry:room->proximity)proximity_.erase(entry);
            if(auto group=groups_.find(room->group);group!=groups_.end()) {
                std::erase(group->second,index);
                if(group->second.empty())groups_.erase(group);
            }
            visual_directory_.reset();
            rooms_[index]={};
            indexed_=false;
        }
    }

    void set_active(std::int64_t group,std::optional<std::int64_t> subgroup,bool enabled) {
        if(group!=std::int16_t(group))return;
        const auto it=groups_.find(std::int16_t(group));
        if(it==groups_.end())return;
        for(unsigned index:it->second) {
            auto &room=rooms_[index];
            if(!room.address || (subgroup && room.subgroup!=*subgroup) || room.active()==enabled)continue;
            room.flags=(room.flags&~0x100u)|(enabled ? 0x100u : 0u);
            indexed_=false;
        }
    }

    // Until the field task and the original scheduler are moved together,
    // charge the time of empty entries in bulk and keep their yield boundary.
    [[nodiscard]] unsigned advance(Cpu &c,unsigned index,Lane lane,unsigned entry_charge=0) {
        if(!at(index) || c.budget<0)return index;
        if(!indexed_)index_rooms();
        const auto &sequence=lanes_[unsigned(lane)];
        const auto candidate=std::min(sequence.next[index],max_rooms-1);
        if(index>=candidate)return index;
        const auto first=sequence.charge.begin()+index;
        const auto budget=std::uint64_t(*first)+unsigned(c.budget)+entry_charge;
        const auto end=std::upper_bound(first+1,sequence.charge.begin()+candidate+1,budget)-1;
        if(end!=first)c.budget-=int(*end-*first)-int(entry_charge);
        return unsigned(end-sequence.charge.begin());
    }

    // Room visibility may advance a descriptor's mutable appearance or
    // establish inherited draw state. Precompute only the affected rows.
    // Registered rooms and embedded objects have distinct lifetime owners.
    [[nodiscard]] unsigned first_rejected(unsigned nested,bool depth_lane,unsigned context) const {
        const auto *room=find(nested-8u);
        if(!room)return ld32(nested+12);
        if(depth_lane && (ld32(context+656)||ld32(context+660)))return room->roster;
        return room->reject_first;
    }

    [[nodiscard]] unsigned next_rejected(unsigned placement) const {
        const auto it=rejected_steps_.find(placement);
        return it==rejected_steps_.end() ? placement+48u : it->second;
    }

    [[nodiscard]] std::optional<QmapBlend> qmap_material(unsigned placement) const {
        const auto it=qmap_materials_.find(placement);
        if(it==qmap_materials_.end())return {};
        return it->second;
    }

    void qmap_texture_changed(unsigned texture) const {
        if(!texture) {
            for(const auto &room:rooms_)
                for(const auto &segment:room.qmap.segments)segment.invalidate_texture(0);
            return;
        }
        const auto it=qmap_textures_.find(texture);
        if(it==qmap_textures_.end())return;
        for(const auto &[room,segment]:it->second)
            rooms_[room].qmap.segments[segment].invalidate_texture(texture);
    }

    // A source effect grows or fades room appearance around a world point.
    // Disabled rooms still receive the effect. Each slot owns its mesh byte.
    void approach(Cpu &c) {
        const auto position=c.r[4].w[0]&~15u;
        if(!span(position,16))throw std::runtime_error("invalid field effect position");
        const std::array origin{ld32(position),ld32(position+4),ld32(position+8)};
        const auto radius=c.f[12];
        const auto source_x=double(std::bit_cast<float>(origin[0]));
        const auto source_radius=double(std::bit_cast<float>(radius));
        const auto apply=[&](const Proximity &item) {
            const auto *room=at(item.owner);
            if(!room)return;
            const auto square=[&](unsigned axis) {
                const auto delta=fp::sub(origin[axis],item.position[axis]);
                return fp::mul(delta,delta);
            };
            const auto distance=fp::sqrt(fp::add(fp::add(square(0),square(1)),square(2)));
            if(fp::key(distance)>fp::key(radius))return;
            const auto current=ld8(item.appearance);
            const auto delta=fp::cvt_s_w(c.r[5].w[0]-current);
            const auto weight=fp::ee::div(c.fcr31,fp::ee::sub(c.fcr31,radius,distance),radius);
            const auto value=fp::ee::add(c.fcr31,fp::cvt_s_w(current),fp::ee::mul(c.fcr31,delta,weight));
            const auto opacity=std::uint8_t(fp::cvt_w_s(value));
            if(current!=opacity) {
                // The checkpoint and the other EE field consumers still use
                // the authored effect byte. The draw path consumes the event.
                st8(item.appearance,opacity);
                auto &plan=rooms_[item.owner].qmap;
                if(item.member<plan.order.size()) {
                    const auto entry=plan.order[item.member];
                    if(entry.segment)plan.segments[entry.segment-1].appearance(entry.member,opacity);
                }
            }
        };
        // The guard covers the VU's last-bit rounding at the range boundary.
        // The original three-dimensional radius is evaluated for all survivors.
        if(std::isfinite(source_x) && std::isfinite(source_radius) && source_radius>=0) {
            const auto margin=std::max({std::abs(source_x),source_radius,1.0})*0x1p-19;
            const auto reach=source_radius+margin;
            const auto end=proximity_.upper_bound(source_x+reach);
            for(auto it=proximity_.lower_bound(source_x-reach);it!=end;++it)apply(it->second);
        } else {
            for(const auto &[unused,item]:proximity_)apply(item);
        }
        c.budget-=2;
        c.pc=c.r[31].w[0];
    }

    void state(state::Stream &s) {
        s.tag("fieldrooms");
        const auto count=s.count(size());
        if(count>max_rooms)throw std::runtime_error("invalid field room count");
        if(s.saving()) {
            for(auto &room:rooms_) {
                s.pod(room.address);
                s.pod(room.flags);
            }
            return;
        }
        Rooms restored;
        for(unsigned i=0;i<count;++i) {
            unsigned address{},flags{};
            s.pod(address);
            s.pod(flags);
            if(address && restored.find(address))throw std::runtime_error("duplicate field room");
            restored.append(address,flags);
        }
        *this=std::move(restored);
    }

private:
    struct LaneIndex {
        std::vector<unsigned> next,charge;
    };
    static bool span(unsigned address,unsigned size) {
        return address && size<=kRamSize && address<=kRamSize-size;
    }
    static unsigned read32(unsigned address) {
        if(!span(address,4))throw std::runtime_error("invalid field room address");
        return ld32(address);
    }

    void append(unsigned address,unsigned flags) {
        const auto index=size();
        if(!address) {
            rooms_.push_back({});
            indexed_=false;
            return;
        }
        if(!span(address,44) || read32(address+4)!=29u)
            throw std::runtime_error("invalid field room header");
        Room room;
        room.address=address;
        room.flags=flags;
        room.roster=read32(address+20);
        room.group=std::int16_t(ld16(address+30));
        room.subgroup=std::int16_t(ld16(address+28));
        for(unsigned axis=0;axis<room.extent.size();++axis)
            room.extent[axis]=std::int16_t(ld16(address+32+axis*2u));
        const auto count=std::int16_t(ld16(address+16));
        if(count<0 || !span(room.roster,(unsigned(count)+1u)*48u))
            throw std::runtime_error("invalid field room placements");
        const auto end=room.roster+unsigned(count)*48u;
        room.roster_end=end;
        std::vector<std::pair<double,Proximity>> nearby;
        const auto lifetime=++next_placement_lifetime_;
        for(unsigned placement=room.roster;placement<end;placement+=48) {
            const auto descriptor=read32(placement);
            if(!descriptor) {
                room.roster_end=placement;
                break;
            }
            const auto kind=std::int8_t(ld8(placement+32));
            constexpr std::array<unsigned,4> opacity_offsets{40,72,34,54};
            const auto mesh=read32(placement+36);
            const auto member=(placement-room.roster)/48;
            if(!room.ordered() && span(descriptor,16)) {
                const auto type=ld16(descriptor+12);
                const auto row=read32(descriptor)+20u*std::int16_t(ld16(descriptor+8));
                if(span(row,20))
                    if(auto tile=at1_room_qmap::ordinary(placement,unsigned(kind),mesh,type,row,lifetime))
                        room.qmap.append(std::move(*tile));
            }
            if(room.qmap.order.size()==member)room.qmap.boundary();
            if(unsigned(kind)<opacity_offsets.size() && span(mesh,opacity_offsets[kind]+1u)) {
                const std::array origin{ld32(placement+16),ld32(placement+20),ld32(placement+24)};
                const auto x=double(std::bit_cast<float>(origin[0]));
                if(std::isfinite(x))nearby.emplace_back(x,Proximity{index,mesh+opacity_offsets[kind],member,origin});
            }
        }
        room.qmap.seal();
        std::vector<std::pair<unsigned,unsigned>> effects;
        std::vector<std::pair<unsigned,QmapBlend>> materials;
        auto next=room.roster_end;
        for(unsigned placement=room.roster_end;placement>room.roster;) {
            placement-=48;
            // All rows that can interact with renderer or simulation retain
            // the draw context and the exact callback order of the author.
            const auto descriptor=read32(placement);
            if(!span(descriptor,14))throw std::runtime_error("invalid room placement descriptor");
            const auto type=std::int16_t(ld16(descriptor+12));
            const auto row=read32(descriptor)+20u*std::int16_t(ld16(descriptor+8));
            if(!span(row,16))throw std::runtime_error("invalid field material row");
            const auto mode=std::int16_t(ld16(row+14));
            const auto blend=mode<256 ? QmapBlend::inherit :
                (mode&0x100) ? QmapBlend::additive : QmapBlend::ignored_high_flags;
            if(type==50 || type==51)materials.emplace_back(placement,blend);
            const bool dynamic=type<0 || type>53 || type==30 || type==31 ||
                type==32 || type==33 || type==43 || type==45 || type==52 || type==53;
            const bool consumed=dynamic || blend==QmapBlend::additive;
            if(consumed || placement==room.roster)effects.emplace_back(placement,next);
            if(consumed)next=placement;
        }
        room.reject_first=next;
        room.proximity.reserve(nearby.size());
        for(const auto &[x,item]:nearby)room.proximity.push_back(proximity_.emplace(x,item));
        rejected_steps_.insert(effects.begin(),effects.end());
        qmap_materials_.insert(materials.begin(),materials.end());
        groups_[room.group].push_back(index);
        addresses_.emplace(address,index);
        for(unsigned section=0;section<room.qmap.segments.size();++section)
            for(const auto &binding:room.qmap.segments[section].textures)
                qmap_textures_[binding.texture].emplace_back(index,section);
        visual_directory_.reset();
        rooms_.push_back(std::move(room));
        indexed_=false;
    }

    void index_rooms() {
        for(unsigned kind=0;kind<lanes_.size();++kind) {
            const auto lane=Lane(kind);
            auto &index=lanes_[kind];
            index.next.resize(size());
            index.charge.resize(size()+1u);
            index.charge[0]=0;
            auto next=size();
            for(unsigned i=size();i>0;) {
                const auto &room=rooms_[--i];
                if(!room.address || room.draws(lane))next=i;
                index.next[i]=next;
            }
            for(unsigned i=0;i<size();++i) {
                const auto &room=rooms_[i];
                const auto cost=lane==Lane::field ? (room.active() ? 16u : 13u) :
                    (room.ordered() ? 24u : 11u);
                index.charge[i+1u]=index.charge[i]+cost;
            }
        }
        indexed_=true;
    }

    mutable std::shared_ptr<const at1_geometry::WorldRoomDirectory> visual_directory_;
    std::vector<Room> rooms_;
    std::unordered_map<unsigned,unsigned> addresses_;
    std::map<std::int16_t,std::vector<unsigned>> groups_;
    std::array<LaneIndex,2> lanes_;
    std::unordered_map<unsigned,unsigned> rejected_steps_;
    std::unordered_map<unsigned,QmapBlend> qmap_materials_;
    std::unordered_map<unsigned,std::vector<std::pair<unsigned,unsigned>>> qmap_textures_;
    ProximityIndex proximity_;
    inline static std::uint64_t next_placement_lifetime_=1ull<<63;
    bool indexed_{};
};

inline Rooms rooms;
inline const bool qmap_texture_events=[] {
    at1_tim2_transfer::descriptor_changed.store(+[](std::uint64_t texture) {
        rooms.qmap_texture_changed(unsigned(texture));
    },std::memory_order_release);
    return true;
}();
inline void source_state(state::Stream &stream) { rooms.state(stream); }

inline bool visible_to_source(unsigned address) {
    const auto *room=rooms.find(address);
    return room ? room->active() : (ld32(address+40)&0x100u)!=0;
}

enum class OrderedRoom { end, skip, candidate };
inline OrderedRoom select_ordered_room(Cpu &c) {
    const auto next=rooms.advance(c,c.r[16].w[0],Rooms::Lane::depth);
    const auto *room=rooms.at(next);
    if(!room) {
        c.budget-=4;
        return OrderedRoom::end;
    }
    set32(c.r[16],next+1u);
    c.budget-=8;
    if(!room->draws(Rooms::Lane::depth)) {
        if(room->ordered())c.budget-=13;
        return OrderedRoom::skip;
    }
    set32(c.r[4],room->address);
    return OrderedRoom::candidate;
}

inline void clear_source() { rooms.clear(); }
inline void retire_source(unsigned index) { rooms.retire(index); }
inline unsigned room_address(unsigned index) { return rooms.address(index); }
inline bool more_rooms(unsigned index) { return index < rooms.size(); }
inline unsigned visibility_mask(unsigned object) { return visible_to_source(object) ? 256u : 0u; }
inline void approach_source(Cpu& c) { rooms.approach(c); }

inline void reset_source(Cpu& c) {
    rooms.clear();
    c.r[14].d[0] = c.r[15].d[0] = 0;
    set32(c.r[13], 0xd11e20);
}

inline unsigned reserve_source(Cpu& c) {
    if (rooms.size() < Rooms::max_rooms) return 0x1afbe0;
    c.r[2].d[0] = 0;
    c.budget += 5; // A full native roster skips the original allocation prologue charge.
    return 0x1afc14;
}

inline void retain_source(Cpu& c) { c.r[16].d[0] = c.r[2].d[0]; }
inline void release_argument(Cpu& c) { c.r[4].d[0] = c.r[16].d[0]; }
inline void publish_source(Cpu& c) {
    rooms.publish(c.r[16].w[0]);
    c.r[2].d[0] = c.r[16].d[0];
}

inline void activate_source(Cpu& c, bool subgroup) {
    if (subgroup) rooms.set_active(c.r[4].sd[0], c.r[5].sd[0], c.r[6].w[0] & 1u);
    else rooms.set_active(c.r[4].sd[0], std::nullopt, c.r[5].w[0] & 1u);
}

inline unsigned ordered_source(Cpu& c) {
    const auto next = select_ordered_room(c);
    if (next == OrderedRoom::candidate) return 0x1b03cc;
    if (next == OrderedRoom::skip) return 0x1b03d4;
    c.r[16].d[0] = ld64(c.r[29].w[0]);
    return 0x1b03e4;
}

} // namespace ps2::at1_field_rooms
