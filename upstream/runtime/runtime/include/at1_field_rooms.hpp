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
#include <tuple>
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

    void clear() {
        rooms_.clear();
        groups_.clear();
        addresses_.clear();
        routes_.clear();
        qmap_textures_.clear();
        proximity_.clear();
        appearance_users_.clear();
        appearance_candidates_.clear();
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
            for(unsigned placement=room->roster;placement<room->roster_end;placement+=48u)
                routes_.erase(placement);
            for(const auto &section:room->qmap.segments)
                for(const auto &binding:section.textures) {
                    if(auto it=qmap_textures_.find(binding.texture);it!=qmap_textures_.end()) {
                        std::erase_if(it->second,[=](const auto &location) {return location.room==index;});
                        if(it->second.empty())qmap_textures_.erase(it);
                    }
                }
            for(const auto entry:room->proximity) {
                if(auto users=appearance_users_.find(entry->second.appearance);users!=appearance_users_.end()) {
                    std::erase_if(users->second,[=](const auto &user) {return user.owner==index;});
                    if(users->second.empty())appearance_users_.erase(users);
                }
                proximity_.erase(entry);
            }
            if(auto group=groups_.find(room->group);group!=groups_.end()) {
                std::erase(group->second,index);
                if(group->second.empty())groups_.erase(group);
            }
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
        const auto candidate=std::min(sequence[index].next,max_rooms-1);
        if(index>=candidate)return index;
        const auto first=sequence.begin()+index;
        const auto budget=std::int64_t(first->charge)+c.budget+entry_charge;
        const auto end=std::ranges::upper_bound(first+1,sequence.begin()+candidate+1,budget,{},&LaneStep::charge)-1;
        if(end!=first)c.budget-=end->charge-first->charge-int(entry_charge);
        return unsigned(end-sequence.begin());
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
        const auto it=routes_.find(placement);
        return it==routes_.end() ? placement+48u : it->second.next;
    }

    [[nodiscard]] std::optional<QmapBlend> qmap_material(unsigned placement) const {
        const auto it=routes_.find(placement);
        return it==routes_.end() ? std::nullopt : it->second.blend;
    }

    void qmap_texture_changed(unsigned texture) const {
        if(!texture) {
            for(const auto &room:rooms_)
                for(const auto &segment:room.qmap.segments)segment.reset_bindings=true;
            return;
        }
        const auto it=qmap_textures_.find(texture);
        if(it==qmap_textures_.end())return;
        for(const auto &[room,segment,binding]:it->second)
            rooms_[room].qmap.segments[segment].invalidate_texture(binding);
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
                // All admitted draws of a shared opacity byte observe the
                // same value, even when a sibling is outside this effect.
                const auto users=appearance_users_.find(item.appearance);
                if(users!=appearance_users_.end())
                    for(const auto &user:users->second) {
                        auto &plan=rooms_[user.owner].qmap;
                        const auto entry=plan.order[user.member];
                        plan.segments[entry.segment-1].appearance(entry.member,opacity);
                    }
            }
        };
        // The guard covers the VU's last-bit rounding at the range boundary.
        // The original three-dimensional radius is evaluated for all survivors.
        auto first=proximity_.cbegin(),last=proximity_.cend();
        if(std::isfinite(source_x) && std::isfinite(source_radius) && source_radius>=0) {
            const auto margin=std::max({std::abs(source_x),source_radius,1.0})*0x1p-19;
            const auto reach=source_radius+margin;
            first=proximity_.lower_bound(source_x-reach);
            last=proximity_.upper_bound(source_x+reach);
        }
        // The X index only rejects placements. Two placements may update
        // one mesh byte; each rounded update reads the result of the previous
        // authored update, so forwarding spatial order changes the effect.
        auto &candidates=appearance_candidates_;
        candidates.clear();
        for(auto it=first;it!=last;++it)candidates.push_back(&it->second);
        std::ranges::sort(candidates,{},[](const Proximity *item) {
            return std::pair{item->owner,item->member};
        });
        for(const auto *item:candidates)apply(*item);
        candidates.clear();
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
    struct LaneStep {
        unsigned next;
        int charge;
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
        // Decode the descriptor once for the ordered writer and the hidden
        // traversal. Each consumed slot completes the previous forward link.
        std::vector<std::pair<unsigned,Route>> routes;
        routes.reserve(count);
        unsigned *next=&room.reject_first;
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
            if(!span(descriptor,14))throw std::runtime_error("invalid room placement descriptor");
            const auto type=std::int16_t(ld16(descriptor+12));
            const auto row=read32(descriptor)+20u*std::int16_t(ld16(descriptor+8));
            if(!span(row,16))throw std::runtime_error("invalid field material row");
            const auto mode=std::int16_t(ld16(row+14));
            const auto blend=mode<256 ? QmapBlend::inherit :
                (mode&0x100) ? QmapBlend::additive : QmapBlend::ignored_high_flags;
            const bool dynamic=type<0 || type>53 || (type>=30 && type<=33) ||
                type==43 || type==45 || type==52 || type==53;
            const bool consumed=dynamic || blend==QmapBlend::additive;
            const bool qmap=type==50 || type==51;
            if(qmap || consumed || !member) {
                auto &route=routes.emplace_back(placement,Route{placement+48u,{}}).second;
                if(qmap)route.blend=blend;
                if(consumed) {
                    *next=placement;
                    next=&route.next; // reserve(count) keeps each link stable
                }
            }
            if(qmap && !room.ordered() && blend==QmapBlend::inherit && span(descriptor,16) && span(row,20))
                if(auto tile=at1_room_qmap::ordinary(placement,unsigned(kind),mesh,type,row,lifetime))
                    room.qmap.append(std::move(*tile));
            if(room.qmap.order.size()==member)room.qmap.order.emplace_back();
            if(unsigned(kind)<opacity_offsets.size() && span(mesh,opacity_offsets[kind]+1u)) {
                const std::array origin{ld32(placement+16),ld32(placement+20),ld32(placement+24)};
                const auto x=double(std::bit_cast<float>(origin[0]));
                if(std::isfinite(x))nearby.emplace_back(x,Proximity{index,mesh+opacity_offsets[kind],member,origin});
            }
        }
        room.qmap.seal();
        *next=room.roster_end;
        // A depth traversal may start on the first row to restore its sampler.
        if(room.reject_first!=room.roster)routes.front().second.next=room.reject_first;
        room.proximity.reserve(nearby.size());
        for(const auto &[x,item]:nearby) {
            room.proximity.push_back(proximity_.emplace(x,item));
            if(room.qmap.order[item.member].segment)
                appearance_users_[item.appearance].push_back({item.owner,item.member});
        }
        routes_.insert(routes.begin(),routes.end());
        groups_[room.group].push_back(index);
        addresses_.emplace(address,index);
        for(unsigned section=0;section<room.qmap.segments.size();++section) {
            const auto &textures=room.qmap.segments[section].textures;
            for(unsigned i=0;i<textures.size();++i)
                qmap_textures_[textures[i].texture].push_back({index,section,i});
        }
        rooms_.push_back(std::move(room));
        indexed_=false;
    }

    void index_rooms() {
        // Costs are relative to the end of the list. One reverse walk
        // computes both lanes' increasing charges and next active rooms.
        for(auto &lane:lanes_) {
            lane.resize(size()+1);
            lane.back()={size(),0};
        }
        for(unsigned i=size();i>0;) {
            const auto &room=rooms_[--i];
            const auto step=[&](Lane lane,int cost) {
                auto &sequence=lanes_[unsigned(lane)];
                const auto &next=sequence[i+1];
                sequence[i]={!room.address || room.draws(lane) ? i : next.next,next.charge-cost};
            };
            step(Lane::field,room.active() ? 16 : 13);
            step(Lane::depth,room.ordered() ? 24 : 11);
        }
        indexed_=true;
    }

    std::vector<Room> rooms_;
    std::unordered_map<unsigned,unsigned> addresses_;
    std::map<std::int16_t,std::vector<unsigned>> groups_;
    std::array<std::vector<LaneStep>,2> lanes_;
    struct Route { unsigned next; std::optional<QmapBlend> blend; };
    struct Binding { unsigned room,segment,index; };
    std::unordered_map<unsigned,Route> routes_;
    std::unordered_map<unsigned,std::vector<Binding>> qmap_textures_;
    struct AppearanceUser { unsigned owner,member; };
    ProximityIndex proximity_;
    std::unordered_map<unsigned,std::vector<AppearanceUser>> appearance_users_;
    std::vector<const Proximity *> appearance_candidates_;
    inline static std::uint64_t next_placement_lifetime_=1ull<<63;
    bool indexed_{};
};

// Keep registration attached to the live registry. An unreferenced
// initializer can be discarded separately by the Windows linker.
inline Rooms rooms=[] {
    at1_tim2_transfer::descriptor_changed.store(+[](std::uint64_t texture) {
        rooms.qmap_texture_changed(unsigned(texture));
    },std::memory_order_release);
    return Rooms{};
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
