#pragma once
#include "at1_actor_projection.hpp"
#include "at1_scene_registry.hpp"
#include "ps2/at1_scene_trace.hpp"
#include "ps2/memory.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_camera_projection.hpp"
#include "at1_geometry.hpp"
#include "at1_texture_manager.hpp"
#include "at1_field_camera.hpp"
#include "at1/effect_trig.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace ps2::at1_scene_capture {
constexpr unsigned kActors = at1_scene_registry::slot_count;
constexpr unsigned kActorBytes = at1_scene_registry::actor_bytes;
constexpr unsigned kContextBytes = 1184;
// Four scalar loads in source-bound actor draw 0x1b5034, not a guessed camera.
constexpr unsigned kOriginAddress = at1_actor_projection::field_origin_address;
inline std::uint64_t (*frame_number)() = nullptr;
inline void reset_actor_scene() noexcept;
inline void actor_membership(unsigned,at1_scene_registry::ActorRegistration,at1_scene_registry::ActorRegistration);
inline void configure(std::uint64_t (*number)() = nullptr) {
    frame_number = number;
    at1_scene_registry::source_membership = number ? actor_membership : nullptr;
    reset_actor_scene();
}
inline void retire_for_guest_reset(bool reset_world = true) {
    if (reset_world) reset_actor_scene();
}
inline bool range(unsigned address, unsigned size) {
    return address >= 0x100000 && address <= kRamSize-size && !(address & 15);
}
inline bool source_matches() noexcept {
    // Build uses complete ELF/AOT SHA-256 bindings. This bounded FNV check also
    // refuses ordinary live code drift; it is not a cryptographic attestation.
    constexpr unsigned spans[][3] = {
        {0x1b248c,0x34,0xe44463ca}, {0x1af380,0x6c,0x63fc564b},
        {0x1b5034,0x28c,0x24710ec4}, {0x127a88,0x34,0x129902c6},
        {0x1b427c,0x184,0xa80bd67e},
        {0x127abc,0x544,0x1235d50b}, {0x128000,0x7d8,0x2ddab0f3},
    };
    for (const auto &span : spans) {
        if(ram_source_hash(span[0],span[1])!=span[2])return false;
    }
    return true;
}

// Source owner for the field HSE leaf. The two immutable unit meshes are
// shared by every actor part. Animation, mirroring, pivots, scale and fading
// change instance parameters; neither camera motion nor another source frame
// prepares local vertices, projects them on the CPU, or writes a GIF draw.
namespace actor_scene {
inline constexpr unsigned context=0xd01850, max_parts=128;
inline constexpr std::uint64_t actor_namespace=std::uint64_t{0x41435452}<<32;
struct SpriteTransform {
    std::int16_t rotation{},pivot_x{},pivot_y{};
    std::uint32_t sx{},sy{},flags{};
    bool operator==(const SpriteTransform &) const=default;
};
inline SpriteTransform read_sprite_transform(unsigned sprite) {
    return {std::int16_t(ld16(sprite+132)),std::int16_t(ld16(sprite+134)),
            std::int16_t(ld16(sprite+136)),ld32(sprite+140),ld32(sprite+144),ld32(sprite+148)};
}
struct Parameters : SpriteTransform {
    at1_actor_projection::SourcePart part{};
    std::int32_t pose_x{},pose_y{};
    bool sprites{};
    bool operator==(const Parameters &) const=default;
};
struct ActorPose {
    Parameters local{};
    scene_source::WorldActorPose placement{};
};
struct Texture {
    unsigned descriptor{};
    std::uint64_t tex0{};
    scene_source::ImageSource image{};
    scene_source::PaletteSource palette{};
    bool has_palette{};
    bool operator==(const Texture &) const=default;
};
struct Part {
    Parameters parameters{};
    scene_source::WorldDraw draw;
    std::shared_ptr<const scene_source::WorldDraw> held;
    visual_state::ActorPartOwner visual;
    std::uint64_t observation{};
};
struct MotionCursor {
    unsigned table{},command{},rate{},flags{};
    bool operator==(const MotionCursor &) const=default;
};
inline MotionCursor motion_cursor(unsigned sprite) {
    if(!visual_state::animation_transitions_enabled())return {};
    return {ld32(sprite+8),ld32(sprite+124),ld32(sprite+48),ld32(sprite+148)};
}
struct WarmPose {
    MotionCursor cursor{};
    unsigned cycles{};
    Parameters local{};
    std::array<std::int16_t,32> image_slots{};
    std::shared_ptr<const at1_hse_timeline::Group> group;
    std::uint64_t epoch{},chart_serial{};
    std::vector<Texture> textures;
    std::shared_ptr<const at1_geometry::WorldPlacementRoster> roster;
};
struct ActorState {
    unsigned address{};
    std::uint64_t registration{};
    visual_state::ActorOwner placement;
    std::vector<Part> parts;
    WarmPose warm;
    std::optional<SpriteTransform> common_transform;
    std::shared_ptr<const at1_hse_timeline::Group> common_group;
    struct CelKey {
        unsigned table{},animation{},frame{};
        bool valid{};
    };
    CelKey common_cel;
    scene_source::VisualTime common_time{};
    std::shared_ptr<scene_source::VisualWorldChannel> updates;
    std::uint64_t next_local_revision{};
    bool parts_dirty{};
    struct Edit {
        unsigned stack{};
        scene_source::VisualTime time{};
        SpriteTransform transform{};
        std::shared_ptr<const at1_hse_timeline::Group> group;
        bool cut{};
        CelKey cel{};
        bool adjacent{};
    } edit;
    struct Observation {scene_source::VisualTime time;std::uint64_t revision{};};
    Observation previous{},current{};

    void observe(Part &part) const noexcept {
        if(part.observation<previous.revision)part.visual.observe(previous.time);
        if(part.observation<current.revision)part.visual.observe(current.time);
        part.observation=current.revision;
    }
    void observe_all(scene_source::VisualTime time) noexcept {
        if(current.revision && current.time==time)return;
        if(current.revision && !visual_state::ordered(current.time,time)) {
            for(auto &part:parts)if(part.draw.geometry)observe(part);
            previous={};
        } else previous=current;
        // Only the latest two distinct observations can bound a later edit.
        // Recording them once also covers parts omitted by a warm draw.
        current={time,current.revision+1};
    }
    // The local HSE chart changes discretely on a mirror or a change between
    // the authored unrotated/rotated writers. It cannot be interpolated as
    // unrelated part matrices. A compatible change has one shared timestamp.
    bool compatible_transform(const SpriteTransform &from,const SpriteTransform &to) const noexcept {
        if((from.flags^to.flags)&6u)return false;
        const auto scale_class=[](std::uint32_t value) {
            return (value&0x7fffffffu)==0 ? 0u : (value>>31)+1u;
        };
        if(scale_class(from.sx)!=scale_class(to.sx) || scale_class(from.sy)!=scale_class(to.sy))return false;
        const auto rotated=[](int part,int actor) {
            const auto turn=(part+actor)%4096;
            return turn!=0 && turn!=4095;
        };
        for(const auto &part:parts)if(part.draw.geometry &&
            rotated(part.parameters.part.rotation,from.rotation)!=rotated(part.parameters.part.rotation,to.rotation))
            return false;
        return true;
    }
    void begin_pose(unsigned stack,const SpriteTransform &transform,
                    const std::shared_ptr<const at1_hse_timeline::Group> &group,scene_source::VisualTime time,
                    unsigned sprite,bool smooth=visual_state::animation_transitions_enabled()) {
        if(edit.stack==stack)return;
        const bool cut=common_transform && *common_transform!=transform &&
            (!compatible_transform(*common_transform,transform) || common_group!=group);
        edit={stack,time,transform,group,cut};
        if(!smooth)return;
        // Witness adjacency from the normalized authored timeline, not
        // similarity of texture pixels or the current actor RAM address.
        const auto table=ld32(sprite+8),animation=unsigned(ld16(sprite+124)),frame=unsigned(ld16(sprite+126));
        const auto &clip=at1_hse_timeline::resolve(table,static_cast<std::uint16_t>(animation));
        if(frame>=unsigned(clip.size()) || !clip[frame].duration || clip.group(clip[frame])!=group)return;
        edit.cel={table,animation,frame,true};
        if(!common_cel.valid || common_cel.table!=table || common_cel.animation!=animation ||
           common_cel.frame>=unsigned(clip.size()) || !common_transform ||
           !visual_state::ordered(common_time,time) ||
           time.time_ns-common_time.time_ns>scene_source::visual_history_ns)return;
        const auto &prior=clip[common_cel.frame];
        edit.adjacent=frame!=common_cel.frame && prior.duration && clip.group(prior)==common_group &&
            (int(frame)==prior.next || int(frame)==prior.previous) &&
            compatible_transform(*common_transform,transform);
    }
    static bool same_part_chart(const at1_actor_projection::SourcePart &a,
                                const at1_actor_projection::SourcePart &b) noexcept {
        return a.flags==b.flags && a.size_flags==b.size_flags && a.image==b.image &&
            a.u==b.u && a.v==b.v && a.width==b.width && a.height==b.height;
    }
    bool compatible_cel_part(unsigned ordinal,const Parameters &old,const Parameters &next) const {
        if(!edit.adjacent || !common_group || !edit.group ||
           ordinal>=common_group->size() || ordinal>=edit.group->size() ||
           old.sprites!=next.sprites || !same_part_chart(old.part,next.part))return false;
        auto before=(*common_group)[ordinal],after=(*edit.group)[ordinal];
        before.offset=after.offset=0;
        if(before!=old.part || after!=next.part)return false;
        // Same ordinal alone is not an identity when the artist repeats one
        // atlas cell on several parts. Refuse ambiguous correspondence.
        const auto unique=[&](const auto &group) {
            return std::ranges::count_if(*group,[&](const auto &part){return same_part_chart(part,next.part);})==1;
        };
        return unique(common_group) && unique(edit.group);
    }
    void publish_state(scene_source::VisualTime time,bool parent_changed=false,bool commit_parts=true) {
        if(!parent_changed && (!commit_parts || !parts_dirty))return;
        const auto prior=updates->lease();
        auto charts=prior && prior->time.epoch==time.epoch ? prior->actor_parts : nullptr;
        if(commit_parts && parts_dirty) {
            auto next=std::make_shared<scene_source::ActorPartCurves>();
            next->reserve(parts.size());
            for(const auto &part:parts)if(part.draw.actor_local_revision && part.draw.visual)
                next->push_back({part.draw.actor_local_revision,INT64_MAX,part.draw.visual->object});
            std::ranges::sort(*next,{},&scene_source::ActorPartCurve::revision);
            // Both rosters are ordered by chart revision. Walk them once,
            // retaining a retired chart only for its last sample interval.
            const auto active=next->size();
            std::size_t cursor=0;
            if(charts)for(const auto &old:*charts) {
                while(cursor<active && (*next)[cursor].revision<old.revision)++cursor;
                if(cursor<active && (*next)[cursor].revision==old.revision)continue;
                const auto retired=old.retired_ns==INT64_MAX ? time.time_ns : old.retired_ns;
                if(retired>=time.time_ns-scene_source::visual_history_ns)
                    next->push_back({old.revision,retired,old.curve});
            }
            if(next->size()!=active)std::ranges::sort(*next,{},&scene_source::ActorPartCurve::revision);
            charts=std::move(next);parts_dirty=false;
        }
        // Root placement/tint and all compatible local curves are one lease.
        // A suspended material callback may leave staged parts uncommitted;
        // it must not prevent the independent simulation root from advancing.
        updates->publish(std::make_shared<const scene_source::VisualWorldState>(
            scene_source::VisualWorldState{time,{},placement.current(),{},{},std::move(charts)}));
    }
    void finish_pose() {
        if(!edit.stack)return;
        publish_state(edit.time);
        common_transform=edit.transform;common_group=std::move(edit.group);
        common_cel=edit.cel;common_time=edit.time;edit={};
    }
    void reset() noexcept {
        address=0;registration={};warm={};placement={};
        parts.clear();common_transform.reset();common_group.reset();common_cel={};common_time={};updates.reset();
        next_local_revision=0;parts_dirty=false;edit={};previous={};current={};
    }
};
inline std::array<ActorState,kActors> actors{};
inline std::uint64_t next_identity{};
inline source_memory_revision::CachedCheck source_check;
struct Pending { unsigned stack{},slot{},ordinal{},actor{},component{}; };
inline Pending pending{};

inline std::shared_ptr<const scene_source::WorldGeometry> mesh(bool rectangle) {
    static const auto meshes=[] {
        std::array<std::shared_ptr<const scene_source::WorldGeometry>,2> out;
        for(unsigned shape=0;shape<2;++shape) {
            auto geometry=std::make_shared<scene_source::WorldGeometry>();
            geometry->revision=shape+1;
            geometry->count=shape ? 2 : 4;
            geometry->topology=shape ? scene_source::WorldTopology::rectangle : scene_source::WorldTopology::strip;
            for(unsigned i=0;i<geometry->count;++i) {
                const auto corner=shape && i ? 3u : i;
                geometry->vertices[i]={{corner&1 ? 1.f : -1.f,corner&2 ? 1.f : -1.f,0,1},
                    {corner&1 ? 1.f : 0.f,corner&2 ? 1.f : 0.f},0x80808080u,255.f};
            }
            out[shape]=std::move(geometry);
        }
        return out;
    }();
    return meshes[rectangle];
}

// The retail local HSE arithmetic, factored into one affine instance matrix.
// This is evaluated only when the source part or actor transform changes.
// The GPU applies the result to the same resident unit corners in all frames.
inline bool parameters(const Parameters &in,scene_source::WorldDraw &draw) noexcept {
    const auto &part=in.part;
    if(!part.width || !part.height || part.u+part.width>256 || part.v+part.height>256)return false;
    const auto shape=::at1::effect_recipe::detail::hse_local_instance(in.pose_x,in.pose_y,part,
        {in.rotation,in.pivot_x,in.pivot_y,in.flags,in.sprites},::at1::effect_trig::source);
    if(!shape)return false;
    unsigned status{};
    const auto scaled=[&](float value,unsigned scale) {
        return std::bit_cast<float>(fp::ee::mul(status,std::bit_cast<unsigned>(value),scale));
    };
    draw.model={{{scaled(shape->x[1],in.sx),scaled(shape->y[1],in.sy),0,0},
                 {scaled(shape->x[2],in.sx),scaled(shape->y[2],in.sy),0,0},
                 {0,0,1,0},{scaled(shape->x[0],in.sx),scaled(shape->y[0],in.sy),0,1}}};
    if(!scene_source::finite(draw.model))return false;
    const auto &uv=shape->uv16;
    draw.uv_transform={(uv[2]-uv[0])/16.f,(uv[3]-uv[1])/16.f,uv[0]/16.f,uv[1]/16.f};
    const bool rectangle=shape->rectangle;
    draw.geometry=mesh(rectangle);
    draw.prim=rectangle ? 0x156u : 0x154u;
    draw.source.version=scene_source::qmap_version;
    draw.source.kind=scene_source::actor_sprite;
    draw.source.local={};
    for(unsigned i=0;i<draw.geometry->count;++i)draw.source.local[i]=draw.geometry->vertex(i).local;
    return true;
}

// The same hand may move to another slot when the sword crosses the body.
// Match both ways, rejecting ties, layer births and unmatched artwork.
inline const at1_actor_projection::SourcePart *match_part(
        const at1_hse_timeline::Group &from,const at1_hse_timeline::Group &to,unsigned ordinal) {
    using Piece=at1_actor_projection::SourcePart;
    if(ordinal>=from.size())return nullptr;
    const auto closest=[](const Piece &a,const auto &group) {
        const Piece *match=nullptr;
        float score=1e9f;
        for(const auto &b:group) {
            // Only mirror, alpha and the image selector address this draw.
            if(((a.flags^b.flags)&(3u|0x3f8u|(31u<<14))) ||
               a.x_scale!=b.x_scale || a.y_scale!=b.y_scale || !a.width || !a.height ||
               !b.width || !b.height)continue;
            const bool exact=a.u==b.u && a.v==b.v && a.width==b.width && a.height==b.height;
            const float dx=(2.f*(a.x-b.x)+a.width-b.width)/(a.width+b.width);
            const float dy=(2.f*(a.y-b.y)+a.height-b.height)/(a.height+b.height);
            const float dw=float(int(a.width)-b.width)/(a.width+b.width);
            const float dh=float(int(a.height)-b.height)/(a.height+b.height);
            const float distance=dx*dx+dy*dy;
            if(!exact && (distance>.4f || std::abs(dw)>.28f || std::abs(dh)>.28f))continue;
            const float cost=(exact ? 0.f : 4.f)+distance+4*(dw*dw+dh*dh);
            if(cost==score)match=nullptr;
            if(cost<score) {match=&b;score=cost;}
        }
        return match;
    };
    const auto &a=from[ordinal];
    const auto *b=closest(a,to);
    if(!b || closest(*b,from)!=&a)return nullptr;
    if(a.u==b->u && a.v==b->v && a.width==b->width && a.height==b->height)return b;
    if(from.size()==1 && to.size()==1)return b;
    // A cut to a completely redrawn strike can place unrelated pieces
    // in the same footprint. Only replace ink on a composed character
    // when the surrounding stack still identifies that particular layer.
    if(from.size()!=to.size() || b!=&to[ordinal] || a.rotation!=b->rotation ||
       a.width!=b->width || a.height!=b->height)return nullptr;
    unsigned anchors=0;
    for(unsigned i=0;i<from.size();++i) {
        const auto &p=from[i],&q=to[i];
        if(p.u==q.u && p.v==q.v && p.width==q.width && p.height==q.height &&
           !((p.flags^q.flags)&(3u|(31u<<14))))++anchors;
    }
    return 2*anchors>=from.size() ? b : nullptr;
}

// A redrawn pose can change the number, order and atlas of all its parts
// at once. Register the whole figure in actor space. Do not invent a
// correspondence between an outgoing weapon and an incoming arm.
inline scene_source::CelMotion::Shift stack_shift(
        const at1_hse_timeline::Group &from,const at1_hse_timeline::Group &to,
        const at1_hse_timeline::Cel &a,const at1_hse_timeline::Cel &b,unsigned flags) {
    if(from.size()<4 || to.size()<4)return {};
    const auto centre=[](const auto &group) {
        std::array<float,3> sum{};
        for(const auto &p:group) {
            if((p.flags&0x3f8u) || !p.width || !p.height)continue;
            sum[0]+=p.x+.5f*p.width;sum[1]+=p.y+.5f*p.height;
            ++sum[2];
        }
        return sum;
    };
    const auto f=centre(from),t=centre(to);
    if(f[2]<4 || t[2]<4)return {};
    const float x=(t[0]/t[2]-f[0]/f[2]+b.x-a.x)*(flags&2u ? -1.f : 1.f);
    const float y=(t[1]/t[2]-f[1]/f[2]+b.y-a.y)*(flags&4u ? -1.f : 1.f);
    // Keep small, anchored edits and deliberate teleports on their own
    // timeline. Transparent arc effects must not pull the body with them.
    const float distance=x*x+y*y;
    if(distance<16 || distance>64*64)return {};
    unsigned anchors=0;
    for(const auto &p:from) {
        if(p.flags&0x3f8u)continue;
        if(std::ranges::any_of(to,[&](const auto &q){
            return p.u==q.u && p.v==q.v && p.width==q.width && p.height==q.height &&
                !((p.flags^q.flags)&(3u|0x3f8u|(31u<<14)));
        }))++anchors;
    }
    if(4*anchors>=std::min(f[2],t[2]))return {};
    return {x,y};
}

// The ordinary field controller reselects its directional animation
// once it finishes (1B49EC -> 1B4FA0 -> 1B4CE4). The HSE repeat bit
// need not be set. Scripted poses and explicit frame selections opt out.
inline bool field_cycle(unsigned sprite) {
    if(sprite<64 || !range(sprite-64,kActorBytes))return false;
    const auto actor=sprite-64;
    return !(ld32(actor+416)&(1u<<17)) && ld8(actor+225)!=1 && ld8(actor+236)!=4 &&
           !(ld32(actor+272)&256u);
}

// Read the next drawing from this actor's timeline without advancing EE.
// The draw and its image lease remain an indivisible authored event.
inline void describe_motion(scene_source::WorldDraw &draw,unsigned sprite,unsigned ordinal,
        const at1_actor_projection::SourcePart &part,bool battle,scene_source::VisualTime now) {
    using namespace at1_hse_timeline;
    draw.cel_motion.reset();
    const unsigned flags=ld32(sprite+148);
    if(!visual_state::animation_transitions_enabled() || (flags&(paused|reverse)))return;
    const bool looping=(flags&repeat) || (!battle && field_cycle(sprite));
    if((flags&finished) && !looping)return;
    const auto &clip=resolve(ld32(sprite+8),ld16(sprite+124));
    const auto index=int(ld16(sprite+126));
    if(index>=clip.size())return;
    const auto &cel=clip[index];
    int next=cel.next;
    if(next>=clip.size() && looping)next=clip[0].duration ? 0 : clip[0].next;
    if(!cel.duration)return;
    const auto before=clip.group(cel);
    const auto after=next<clip.size() && next!=index ? clip.group(clip[next]) : nullptr;
    if(!before || ordinal>=before->size() ||
       (*before)[ordinal]!=part)return;
    const float rate=std::bit_cast<float>(ld32(sprite+48));
    const float length=std::ceil(cel.duration*rate);
    const auto age=int(std::int16_t(ld16(sprite+128)));
    if(!(length>=2 && length<=120) || age<0 || age>=length)return;
    using Motion=scene_source::CelMotion;
    const Motion::Cell a{part.u,part.v,part.width,part.height};
    const auto tick=visual_state::tick_ns;
    Motion motion{a,a,draw.model,now.time_ns-age*tick,std::int64_t(length)*tick,
                  before->size()==1 && after && after->size()==1};
    if(battle && before->size()>=4 && !ld16(sprite+132)) {
        if(after && std::ceil(clip[next].duration*rate)>=2) {
            motion.outgoing=stack_shift(*before,*after,cel,clip[next],flags);
            for(auto &x:motion.outgoing)x*=.625f;
        }
        const int prev=cel.previous;
        if(prev>=0 && std::ceil(clip[prev].duration*rate)>=2) {
            if(const auto prior=clip.group(clip[prev])) {
                motion.incoming=stack_shift(*prior,*before,clip[prev],cel,flags);
                for(auto &x:motion.incoming)x*=-.375f;
            }
        }
        if(motion.incoming!=Motion::Shift{} || motion.outgoing!=Motion::Shift{}) {
            draw.cel_motion=std::make_shared<const Motion>(motion);
            if(motion.outgoing!=Motion::Shift{})return;
        }
    }
    if(!after)return;
    const auto *match=match_part(*before,*after,ordinal);
    if(!match)return;
    const auto &other=*match;
    if(part.u+part.width>256 || part.v+part.height>256 ||
       other.u+other.width>256 || other.v+other.height>256)return;
    Parameters param{};
    static_cast<SpriteTransform &>(param)=read_sprite_transform(sprite);
    // The battle parent contains the actor scale. Both local charts
    // therefore use unscaled sprite space, including their translations.
    if(battle)param.sx=param.sy=fp::kOne;
    const auto rotated=[&](const auto &p) {
        const auto angle=(p.rotation+param.rotation)&4095;
        return angle!=0 && angle!=4095;
    };
    if((param.flags&6u) && rotated(part)!=rotated(other))return;
    param.sprites=draw.geometry->count==2;
    param.part=other;param.pose_x=clip[next].x;param.pose_y=clip[next].y;
    scene_source::WorldDraw target;
    if(!parameters(param,target))return;
    if(battle) {
        // Battle vertices already include the local chart. Map them to
        // the next chart in actor space, preserving the parent billboard.
        param.part=part;param.pose_x=cel.x;param.pose_y=cel.y;
        scene_source::WorldDraw origin;
        if(!parameters(param,origin))return;
        const auto &m=origin.model;
        const float det=m[0][0]*m[1][1]-m[1][0]*m[0][1];
        if(std::abs(det)<1e-6f)return;
        for(unsigned axis=0;axis<2;++axis) {
            auto &u=target.model[0][axis],&v=target.model[1][axis];
            const float a=(u*m[1][1]-v*m[0][1])/det,b=(v*m[0][0]-u*m[1][0])/det;
            u=a;v=b;
            target.model[3][axis]-=a*m[3][0]+b*m[3][1];
        }
        if(!scene_source::finite(target.model))return;
    }
    const Motion::Cell b{other.u,other.v,other.width,other.height};
    if(a==b && draw.model==target.model)return;
    motion.to=b;motion.target=target.model;
    draw.cel_motion=std::make_shared<const Motion>(motion);
}

inline void trace_motion(const scene_source::WorldDraw &draw,unsigned sprite,unsigned ordinal) {
    if(!scene_trace::journal)return;
    const auto &m=draw.cel_motion;
    scene_trace::ee(scene_source::visual_epoch,scene_trace::authored_source(),scene_trace::Stage::cel_source,
        {draw.resource,ld16(sprite+124),ld16(sprite+126),ld16(sprite+128),ld32(sprite+148),ld32(sprite+48),
         m ? scene_trace::ns(m->start) : 0,m ? scene_trace::ns(m->duration) : 0,m && m->from!=m->to,ordinal});
}

inline bool source_valid() noexcept {
    constexpr auto proof=source_memory_revision::Proof::actor;
    return source_check.matches(source_memory_revision::revision(ram_identity(),proof),source_matches);
}

inline ActorPose read_pose(unsigned sprite,const at1_actor_projection::Pose &cel,
                          const at1_actor_projection::BillboardDraw &turn) noexcept {
    ActorPose pose;
    auto &local=pose.local;
    local.pose_x=cel.x;local.pose_y=cel.y;
    static_cast<SpriteTransform &>(local)=read_sprite_transform(sprite);local.sprites=true;
    auto &placement=pose.placement;
    placement.anchor=std::bit_cast<scene_source::Vector>(turn.anchor);
    placement.billboard=std::bit_cast<scene_source::Basis>(turn.axes);
    placement.rgba=ld32(sprite+116);
    return pose;
}
inline ActorState *resolve_actor(unsigned address) {
    const auto slot=at1_scene_registry::actors.unique_slot(address);
    if(slot==kActors)return nullptr;
    const auto registration=at1_scene_registry::actors.registration(slot).generation;
    auto &actor=actors[slot];
    if(actor.address!=address || actor.registration!=registration) {
        if(actor.address)if(const auto retire=at1_geometry::world_retire.load(std::memory_order_acquire))
            retire(actor.address,kActorBytes);
        actor.reset();
        actor.address=address;
        actor.registration=registration;
    }
    if(!actor.updates)actor.updates=std::make_shared<scene_source::VisualWorldChannel>();
    return &actor;
}
inline Part *prepare_part(ActorState &actor,unsigned ordinal,const at1_actor_projection::SourcePart &part,
                          Parameters source,std::uint64_t epoch) {
    source.part=part;
    source.part.offset=0;
    if(ordinal>=actor.parts.size())actor.parts.resize(ordinal+1);
    auto &node=actor.parts[ordinal];
    auto &draw=node.draw;
    if(draw.geometry)actor.observe(node);
    else node.observation=actor.current.revision;
    const scene_source::VisualTime time=actor.edit.stack ? actor.edit.time : scene_source::VisualTime{
        scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
    if(!draw.geometry || node.parameters!=source) {
        auto updated=draw;
        if(!parameters(source,updated))return nullptr;
        // The entire local chart (including UVs, pivot, part opacity and
        // topology) is selected by the sealed resource event. A new chart
        // starts its own model history, even if it shares a GPU mesh/image.
        const bool new_chart=!draw.geometry || actor.edit.cut ||
            node.parameters.part!=source.part ||
            node.parameters.pose_x!=source.pose_x || node.parameters.pose_y!=source.pose_y ||
            node.parameters.sprites!=source.sprites || ((node.parameters.flags^source.flags)&6u) ||
            updated.geometry!=draw.geometry || updated.uv_transform!=draw.uv_transform;
        if(new_chart) {
            if(actor.next_local_revision==UINT64_MAX)throw std::runtime_error("HSE local chart identity exhausted");
            // Preserve a predecessor hint only for a complete compatible
            // cel. Texture/palette/material leases are checked by the
            // renderer before using it. The original chart remains exact.
            updated.actor_previous_revision=draw.geometry && updated.geometry==draw.geometry &&
                updated.uv_transform==draw.uv_transform &&
                actor.compatible_cel_part(ordinal,node.parameters,source) ? draw.actor_local_revision : 0;
            updated.actor_local_revision=++actor.next_local_revision;
            node.visual.reset();
        }
        if(!updated.instance) {
            if(next_identity==UINT32_MAX)throw std::runtime_error("World actor instance identity exhausted");
            updated.instance=actor_namespace|++next_identity;
            updated.birth_time=time;
        }
        // Low32 identifies the allocation for retire_range. Identical unit
        // geometry remains shared across these actor allocation aliases.
        updated.resource=(std::uint64_t{0x41435452u+(updated.geometry->count==2 ? 1u : 0u)}<<32)|actor.address;
        updated.actor_opacity=::at1::hse_source::part_alpha(128,part.flags);
        draw=std::move(updated);
        draw.visual=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
            time,node.visual.publish(draw.model,time,new_chart,frame_number ? frame_number()+1 : 0),{}, {}});
        draw.visual_updates=actor.updates;
        actor.parts_dirty=true;
        node.parameters=source;
        node.held.reset();
    } else node.visual.observe(time);
    draw.placement_updates=actor.updates;
    draw.lifetime=epoch;
    return &node;
}

// Original actor update 1B427C reaches this continuation after movement,
// sprite animation and shake, before its caller can choose to draw anything.
// Only its published values cross threads; the renderer never reads RAM.
inline void simulation_updated(const Cpu &c) {
    const auto address=c.r[16].w[0];
    if(!frame_number || !range(address,kActorBytes) ||
       ld32(address+48) || ld32(address+52))return;
    auto *actor=resolve_actor(address);if(!actor)return;
    const scene_source::VisualTime time{scene_source::visual_epoch,
        scene_source::source_time_ns(ps2::now(),kEeClock)};
    scene_source::WorldActorPose pose;
    auto position=at1_model_transform::read_aligned<at1_model_transform::Vector>(address+96);
    const auto shake=at1_model_transform::read_aligned<at1_model_transform::Vector>(address+400);
    for(unsigned lane=0;lane<3;++lane)
        position[lane]=fp::add(fp::add(position[lane],shake[lane]),ld32(kOriginAddress+4*lane));
    pose.anchor=std::bit_cast<scene_source::Vector>(position);
    pose.rgba=ld32(address+64+116);
    if(!scene_source::finite(pose.anchor))throw std::runtime_error("Invalid actor simulation placement");
    actor->placement.publish(pose,time,false,
        visual_state::ActorCurve::placement|visual_state::ActorCurve::appearance);

    // The local affine parameters are also simulation-owned. Existing parts
    // keep their resources while rotation, pivot and scale continue to evolve.
    if(actor->parts.empty() || actor->edit.stack) {
        actor->publish_state(time,true,!actor->edit.stack);
        return;
    }
    const auto transform=read_sprite_transform(address+64);
    // Geometry/UV changes belong to the next complete authored composition,
    // not to a live model update on an older retained cel.
    if(actor->common_transform==transform ||
       (actor->common_transform && !actor->compatible_transform(*actor->common_transform,transform))) {
        actor->observe_all(time);
        actor->publish_state(time,true);
        return;
    }
    for(unsigned ordinal=0;ordinal<actor->parts.size();++ordinal) {
        auto &node=actor->parts[ordinal];if(!node.draw.geometry)continue;
        auto local=node.parameters;
        static_cast<SpriteTransform &>(local)=transform;
        if(!prepare_part(*actor,ordinal,local.part,local,node.draw.lifetime))
            throw std::runtime_error("Invalid actor simulation transform");
    }
    actor->common_transform=transform;
    actor->publish_state(time,true);
}
inline auto image_at(const at1_actor_projection::SourcePart &part) noexcept {return (part.flags>>14)&31u;}

inline Texture read_texture(unsigned descriptor) {
    const auto tex0=ld64(descriptor+32);
    return {descriptor,tex0,at1_texture_manager::image_source(descriptor),
            at1_texture_manager::palette_source(descriptor,tex0),ld16(descriptor+16)!=0};
}
inline void bind_texture(scene_source::WorldDraw &draw,const Texture &texture) noexcept {
    draw.tex0=texture.tex0;
    draw.image_source=texture.image;
    draw.palette_source=texture.palette;
}
inline bool retain_part(Part &part,const Texture &texture,const scene_source::Camera &camera) {
    const auto &source=part.draw;
    const auto &held=part.held;
    if(held && held->cel_motion==source.cel_motion && held->lifetime==source.lifetime && held->tex0==texture.tex0 &&
       held->image_source==texture.image && held->palette_source==texture.palette)
        return true;
    auto draw=source;
    draw.source.camera={};
    draw.anchor={};
    draw.billboard={};
    draw.tint=0x80808080u;
    draw.frame=0;
    bind_texture(draw,texture);
    if(!scene_source::valid(draw,&camera))return false;
    part.held=std::make_shared<const scene_source::WorldDraw>(std::move(draw));
    return true;
}
inline bool texture_ready(unsigned descriptor) {
    // Match the image/palette arms of the native-residency leaf. Ordered
    // callbacks that upload new images or commit a new palette bank still
    // run at their individual part boundary.
    return at1_texture_manager::image_ready(descriptor) &&
        (!ld16(descriptor+16) ||
         (ld16(descriptor+304)==ld16(descriptor+306) && at1_texture_manager::palette_ready(descriptor)));
}

inline bool publish_warm_pose(Cpu &c) {
    const auto emit=at1_geometry::world_actor_submit.load(std::memory_order_acquire);
    if(!emit || !frame_number || c.r[30].w[0]!=context)return false;
    const auto sp=c.r[29].w[0],sprite=c.r[20].w[0],address=sprite-64u;
    const auto *cel=at1_actor_projection::current_pose(c);
    const auto *turn=at1_actor_projection::field_presentation(c);
    if(!cel || !turn || cel->index || !range(address,kActorBytes) || ld32(sp+192))return false;
    const auto count=cel->group->size();
    if(count<2 || count>max_parts)return false;
    const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    if(!epoch || !source_valid())return false;
    const auto *camera_slot=field_camera::resolve_lease(context);
    if(!camera_slot)return false;
    // Keep an owned sample even if retiring a replaced registration flushes
    // an older, already queued use of this camera.
    const auto camera=*camera_slot;
    const auto display=ld32(context);
    auto *actor=resolve_actor(address);
    if(!actor)return false;

    const auto pose=read_pose(sprite,*cel,*turn);
    if(!scene_source::valid(pose.placement))return false;
    actor->begin_pose(sp,pose.local,cel->group,{scene_source::visual_epoch,
        scene_source::source_time_ns(ps2::now(),kEeClock)},sprite);
    std::array<std::int16_t,32> image_slots;
    std::memcpy(image_slots.data(),ram_access_range(sprite+52,sizeof image_slots),sizeof image_slots);
    auto &saved=actor->warm;
    const auto cursor=motion_cursor(sprite);
    const bool unchanged=saved.roster && saved.epoch==epoch && saved.cursor==cursor &&
        saved.chart_serial==actor->next_local_revision && saved.group==cel->group &&
        saved.local==pose.local && saved.image_slots==image_slots &&
        std::ranges::all_of(saved.textures,[](const Texture &texture) {
            return texture_ready(texture.descriptor) && read_texture(texture.descriptor)==texture;
        });
    if(!unchanged) {
        WarmPose candidate;
        auto roster=std::make_shared<at1_geometry::WorldPlacementRoster>();
        roster->reserve(count);
        actor->parts.reserve(count);
        // Texture selectors repeat across a composed actor. Resolve the
        // authored binding once on the first part that uses this descriptor.
        std::array<const Texture *,32> images{};
        candidate.textures.reserve(images.size());
        for(unsigned ordinal=0;ordinal<count;++ordinal) {
            const auto &part=(*cel->group)[ordinal];
            const auto selector=image_at(part);
            const auto image=image_slots[selector];
            if(image<0) {
                // Missing-image branch 127CA4/128724 and the loop latch.
                candidate.cycles+=14;
                continue;
            }
            if(unsigned(image)>=at1_texture_manager::count)return false;
            const auto descriptor=at1_texture_manager::descriptors+unsigned(image)*at1_texture_manager::stride;
            auto &texture=images[selector];
            if(!texture) {
                const auto existing=std::ranges::find(candidate.textures,descriptor,&Texture::descriptor);
                if(existing!=candidate.textures.end())texture=&*existing;
                else {
                    if(!texture_ready(descriptor))return false;
                    texture=&candidate.textures.emplace_back(read_texture(descriptor));
                }
            }
            auto *node=prepare_part(*actor,ordinal,part,pose.local,epoch);
            if(!node)return false;
            describe_motion(node->draw,sprite,ordinal,part,false,actor->edit.time);
            trace_motion(node->draw,sprite,ordinal);
            if(!retain_part(*node,*texture,*camera))return false;
            // The ready image/palette arms and loop latch still consume EE
            // time. The palette arm adds six instructions over direct color.
            candidate.cycles+=texture->has_palette ? 40 : 34;
            roster->push_back(node->held);
        }
        if(roster->empty())return false;
        candidate.group=cel->group;
        candidate.cursor=cursor;
        candidate.local=pose.local;
        candidate.image_slots=image_slots;
        candidate.epoch=epoch;candidate.chart_serial=actor->next_local_revision;
        candidate.roster=std::move(roster);
        saved=std::move(candidate);
    } else {
        const scene_source::VisualTime time{scene_source::visual_epoch,
            scene_source::source_time_ns(ps2::now(),kEeClock)};
        actor->observe_all(time);
    }
    // If preemption could have fallen between parts, take the existing
    // serialized resource path so the machine services that exact boundary.
    if(c.budget<static_cast<int>(saved.cycles) ||
       !scene_source::valid(saved.roster->front()->source,camera.get()))return false;
    actor->finish_pose();
    if(!emit(c,display,saved.roster,camera,frame_number(),pose.placement))
        throw std::runtime_error("World actor pose publication failed");
    // Run the real epilogue, including the authored material restore.
    c.budget-=static_cast<int>(saved.cycles);
    set32(c.r[2],0);
    return true;
}

inline bool prepare(Cpu &c,bool publish_registers=true) {
    pending={};
    if(!frame_number ||
       !at1_geometry::world_submit.load(std::memory_order_acquire) || c.r[30].w[0]!=context)return false;
    const auto sp=c.r[29].w[0],sprite=c.r[20].w[0],address=sprite-64u;
    const auto *cel=at1_actor_projection::current_pose(c);
    const auto *part=at1_actor_projection::current_source(c);
    const auto *turn=at1_actor_projection::field_presentation(c);
    if(!cel || !part || !turn || !range(address,kActorBytes) || ld32(sp+192))return false;
    const auto ordinal=cel->index;
    if(ordinal>=max_parts)return false;
    const auto image=static_cast<std::int16_t>(ld16(sprite+52+2*image_at(*part)));
    if(image<0)return false; // original invisible/missing-image branch retains its own continuation
    const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    const auto *camera=field_camera::resolve(context);
    if(!epoch || !camera || !source_valid())return false;
    auto *actor=resolve_actor(address);
    if(!actor)return false;
    const auto pose=read_pose(sprite,*cel,*turn);
    actor->begin_pose(sp,pose.local,cel->group,{scene_source::visual_epoch,
        scene_source::source_time_ns(ps2::now(),kEeClock)},sprite);
    auto *node=prepare_part(*actor,ordinal,*part,pose.local,epoch);
    if(!node)return false;
    auto &draw=node->draw;
    describe_motion(draw,sprite,ordinal,*part,false,actor->edit.time);
    trace_motion(draw,sprite,ordinal);
    scene_source::apply_actor_pose(draw,pose.placement);
    draw.actor_rgba=pose.placement.rgba;
    draw.frame=frame_number();
    draw.source.camera=*camera;
    if(!scene_source::valid(draw))return false;
    if(publish_registers) {
        set32(c.r[21],unsigned(image));set32(c.r[2],0);
        at1_actor_projection::set_part_dimensions(c,*part);
    }
    pending={sp,unsigned(actor-actors.data()),ordinal,address,part->offset};
    at1_actor_projection::material_route(c,at1_actor_projection::MaterialRoute::field_actor);
    return true;
}

inline bool active(const Cpu &c) noexcept {
    return c.r[30].w[0]==context &&
        at1_actor_projection::field_presentation(c) &&
        at1_actor_projection::uses_material(c,at1_actor_projection::MaterialRoute::field_actor);
}
inline void restore(Cpu &c) {
    if(!active(c))throw std::runtime_error("World actor continuation lost its source phase");
    if(pending.stack==c.r[29].w[0] && pending.actor+64==c.r[20].w[0] && pending.component==c.r[19].w[0])return;
    // The save already includes the guest texture call's register state.
    if(!prepare(c,false))throw std::runtime_error("World actor state restore lost its source resource");
}
// The ordered writer may yield between parts. Only the original whole
// actor epilogue may publish its staged local curves to existing pictures.
inline void finish_actor(const Cpu &c) {
    if(c.r[30].w[0]!=context || c.r[20].w[0]<64)return;
    const auto address=c.r[20].w[0]-64u;
    const auto slot=at1_scene_registry::actors.unique_slot(address);
    if(slot<actors.size() && actors[slot].address==address && actors[slot].edit.stack==c.r[29].w[0])
        actors[slot].finish_pose();
}
inline void finish_part(const Cpu &c) {
    if(active(c)){at1_actor_projection::material_route(c,at1_actor_projection::MaterialRoute::regular);pending={};}
}
inline void submit(Cpu &c) {
    restore(c);
    const auto owner=std::exchange(pending,{});
    auto &draw=actors[owner.slot].parts.at(owner.ordinal).draw;
    const auto image=c.r[18].w[0];
    const auto descriptor=std::uint64_t{0xadeae0}+std::uint64_t(image)*320;
    if(descriptor>kRamSize-320u)throw std::runtime_error("World actor texture descriptor is invalid");
    bind_texture(draw,read_texture(static_cast<unsigned>(descriptor)));
    const auto emit=at1_geometry::world_submit.load(std::memory_order_acquire);
    if(!emit || !emit(c,c.r[16].w[0],draw))throw std::runtime_error("World actor publication failed");
    at1_actor_projection::material_route(c,at1_actor_projection::MaterialRoute::regular);
    set32(c.r[14],owner.ordinal);
}
inline bool submit_active(Cpu &c) {
    if(!active(c))return false;
    submit(c);
    return true;
}

} // namespace actor_scene

inline void actor_membership(unsigned slot,at1_scene_registry::ActorRegistration previous,
                             at1_scene_registry::ActorRegistration current) {
    if(slot>=actor_scene::actors.size())throw std::runtime_error("invalid actor visual membership slot");
    // Unregister/reuse is observable even when the actor is culled or never
    // enters another draw. Retire the prior identity at this exact EE time.
    if(previous.address)
        if(const auto retire=at1_geometry::world_retire.load(std::memory_order_acquire))
            retire(previous.address,kActorBytes);
    auto &actor=actor_scene::actors[slot];
    actor.reset();actor.address=current.address;actor.registration=current.generation;
}

// The normal battle body supplies a view-space model before the part loop.
// The body writers share this source allocation and keep their material
// callbacks. The projector still owns the game cull and picking result.
namespace battle_body {
enum class Shape : unsigned { strip, rectangle, rotated_strip };
inline constexpr unsigned stride=35904,first=0xdfee0,slots=23,sprite_at=28080;
inline constexpr std::uint32_t resource_tag=0x42482000u;
struct PartGeometry {
    std::array<scene_source::Vector,4> local{};
    std::array<unsigned,2> u{},v{};
    unsigned count{};
    bool operator==(const PartGeometry &) const=default;
};
struct Part {
    PartGeometry geometry;
    actor_scene::MotionCursor cursor;
    std::shared_ptr<const scene_source::WorldDraw> placement;
};
struct Actor {
    unsigned address{};
    std::uint64_t lifetime{};
    std::array<Part,actor_scene::max_parts> parts{};
};
inline std::array<Actor,slots> actors{};
inline std::uint32_t battle{},pending_stack{};
inline std::uint64_t epoch{},serial{};
inline void reset() noexcept { for(auto &actor:actors) actor={};battle=0;pending_stack=0; }
inline void retire(unsigned address) {
    if(!battle || address<battle+first) return;
    const auto offset=address-battle-first;
    if(offset%stride || offset/stride>=slots) return;
    auto &actor=actors[offset/stride];
    if(actor.address!=address) return;
    if(const auto release=at1_geometry::world_retire.load(std::memory_order_acquire)) release(address,stride);
    actor={};
}
inline unsigned owner(const Cpu &cpu) {
    const auto sp=cpu.r[29].w[0],sprite=cpu.r[20].w[0];
    if(!range(sp,496) || sprite<sprite_at || ld64(sp+296)!=0x127ab0 ||
       ld64(sp+352)!=0x1db93c || ld64(sp+384)!=0x1d582c || ld64(sp+472)!=0x12fe90) return 0;
    const auto root=ld32(0x863dd0),actor=sprite-sprite_at;
    if(!range(root,first+slots*stride) || actor<root+first) return 0;
    const auto offset=actor-root-first;
    return offset%stride || offset/stride>=slots || !ld8(actor+8) || !ld8(actor+35817) ? 0 : actor;
}
inline auto texture_interval(unsigned start,unsigned extent,bool flipped) noexcept {
    // PACKED UV keeps 14 fixed-point bits, including four fractional bits.
    return flipped ? std::array{(start+extent+255)&1023u,(start+256)&1023u} :
                     std::array{start&1023u,(start+extent)&1023u};
}

inline std::shared_ptr<const scene_source::WorldGeometry> make_mesh(const PartGeometry &source) {
    const bool rectangle=source.count==2;
    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    mesh->count=source.count;
    mesh->topology=rectangle ? scene_source::WorldTopology::rectangle : scene_source::WorldTopology::strip;
    mesh->revision=at1_geometry::world_resources.next_revision();
    for(unsigned i=0;i<source.count;++i) {
        mesh->vertices[i].local=source.local[i];
        mesh->vertices[i].uv={float(source.u[i&1u]),float(source.v[rectangle ? i : i>>1u])};
        mesh->vertices[i].rgba=0x80808080u;
    }
    return mesh;
}

inline void finish(const Cpu &cpu) {
    if(!pending_stack || cpu.r[29].w[0]!=pending_stack)return;
    pending_stack=0;
    if(const auto emit=at1_geometry::finish_world_placements.load(std::memory_order_acquire))emit();
}

inline bool draw(Cpu &cpu,Shape shape) {
    const auto actor=owner(cpu);
    const auto emit=at1_geometry::world_ordered_part_submit.load(std::memory_order_acquire);
    if(!actor || !emit || !frame_number)return false;
    const auto sp=cpu.r[29].w[0],sprite=cpu.r[20].w[0],context=cpu.r[30].w[0];
    const auto *source=at1_actor_projection::current_source(cpu);
    const auto ordinal=at1_actor_projection::ordinal(cpu);
    if(!source || !range(context,kContextBytes) ||
       !field_camera::span(cpu.r[16].w[0],52) || cpu.r[16].w[0]!=ld32(context) ||
       ordinal>=actor_scene::max_parts || ld32(sp+192))return false;
    const bool rectangle=shape==Shape::rectangle,rotated=shape==Shape::rotated_strip;
    const unsigned vertices_count=rectangle ? 2u : 4u;
    const auto *invocation=at1_actor_projection::active(cpu);
    const auto *projected=at1_actor_projection::current(cpu);
    const auto image=cpu.r[18].w[0];
    const auto descriptor=std::uint64_t(0xadeae0)+std::uint64_t(image)*320;
    if(!invocation || !invocation->authored || !projected || projected->count!=vertices_count ||
       invocation->local.count!=vertices_count ||
       descriptor>kRamSize-320u)return false;
    const auto &corners=projected->corners;
    if(rectangle) {
        if(ld64(0xa76e28)!=0x60ab400000008001ull || !ld32(context+1156) ||
           corners[0].x16>=corners[1].x16 || corners[0].y16>=corners[1].y16)return false;
    } else if(ld64(0xa76e30)!=0xa0aa400000008001ull || ld64(0xa76e38)!=0xffffff5353535316ull)
        return false;
    scene_source::Matrix model,projection;
    std::memcpy(model.data(),ram_access_range(actor+30064,64),64);
    std::memcpy(projection.data(),ram_access_range(context+144,64),64);
    // The typed world path requires constant W on a camera-facing body.
    if(!scene_source::finite(model) || !scene_source::finite(projection) || model[3][3]!=1.f ||
       model[0][2]!=0.f || model[1][2]!=0.f || model[0][3]!=0.f || model[1][3]!=0.f ||
       projection[0][3]!=0.f || projection[1][3]!=0.f)return false;
    const auto clip_w=std::bit_cast<float>(invocation->clip[3][3]);
    if(!(clip_w>0.f) || !std::isfinite(clip_w))return false;
    PartGeometry geometry;
    geometry.count=vertices_count;
    std::memcpy(geometry.local.data(),invocation->local.corners.data(),vertices_count*16);
    for(unsigned i=0;i<vertices_count;++i) {
        const auto &corner=geometry.local[i];
        if(!scene_source::finite(corner) || corner[2]!=0.f || corner[3]!=1.f ||
           corners[i].depth>0xffffffu || corners[i].masked)return false;
    }
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const auto *camera=field_camera::hold_matrices_lease(context|0x20000000u,identity,projection);
    if(!camera)return false;
    const auto root=ld32(0x863dd0);
    const auto generation=scene_source::world_epoch.load(std::memory_order_acquire);
    if(battle!=root || epoch!=generation) {
        if(battle && epoch==generation)
            for(auto &old:actors) if(old.address)retire(old.address);
        reset();battle=root;epoch=generation;
    }
    auto &slot=actors[(actor-root-first)/stride];
    if(!slot.lifetime) {
        if(serial==UINT64_MAX)throw std::runtime_error("Battle body instance identity exhausted");
        slot.address=actor;slot.lifetime=++serial;
    }
    auto &record=slot.parts[ordinal];
    const auto flags=source->flags,actor_flags=ld32(sprite+148);
    geometry.u=texture_interval(source->u,source->width,bool(flags&1u)!=(!rotated && bool(actor_flags&2u)));
    geometry.v=texture_interval(source->v,source->height,bool(flags&2u)!=(!rotated && bool(actor_flags&4u)));
    // The projected writer postmultiplies the clip chart by the HSE
    // scale. Carry it on the two billboard axes, leaving the anchor
    // and the unscaled mesh used by the projection owner intact.
    scene_source::Basis billboard{model[0],model[1],model[2]};
    for(unsigned axis=0;axis<2;++axis) {
        const auto scale=ld32(sprite+140+4*axis);
        if(scale==fp::kOne)continue;
        const auto factor=std::bit_cast<float>(scale);
        if(!std::isnormal(factor) || factor<0)return false;
        for(auto &value:billboard[axis])value*=factor;
        if(!scene_source::finite(billboard[axis]))return false;
    }
    const auto &anchor=model[3];
    const auto color=ld32(cpu.r[20].w[0]+116);
    const auto alpha=::at1::hse_source::part_alpha(color>>24,flags);
    const auto tint=(color&0xffffffu)|(unsigned(alpha)<<24);
    const auto tex0=ld64(static_cast<unsigned>(descriptor+32));
    const auto image_source=at1_texture_manager::image_source(static_cast<unsigned>(descriptor));
    const auto palette=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),tex0);
    const auto &prior=record.placement;
    const bool unchanged=prior && record.geometry==geometry;
    const auto cursor=actor_scene::motion_cursor(sprite);
    if(!unchanged || record.cursor!=cursor || std::memcmp(prior->billboard.data(),billboard.data(),sizeof billboard) ||
       std::memcmp(prior->anchor.data(),anchor.data(),sizeof anchor) || prior->tint!=tint ||
       prior->tex0!=tex0 || prior->image_source!=image_source || prior->palette_source!=palette) {
        scene_source::WorldDraw placement;
        placement.resource=placement.instance=(std::uint64_t(resource_tag+ordinal)<<32)|actor;
        placement.lifetime=slot.lifetime;
        placement.geometry=unchanged ? prior->geometry : make_mesh(geometry);
        // A battle cel carries its UVs in the mesh and its part fade in
        // tint. Publish them together at the HSE seal, including the first
        // appearance after an omitted part. A palette-only change keeps
        // this local chart and has its own material event.
        placement.actor_local_revision=unchanged && prior->tint==tint ?
            prior->actor_local_revision : at1_geometry::world_resources.next_revision();
        placement.source.version=scene_source::qmap_version;
        placement.source.kind=scene_source::actor_sprite;
        placement.billboard=billboard;placement.anchor=anchor;
        placement.tint=tint;placement.prim=rectangle ? 0x156u : 0x154u;
        placement.tex0=tex0;placement.image_source=image_source;placement.palette_source=palette;
        actor_scene::describe_motion(placement,sprite,ordinal,*source,true,
            {scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)});
        if(!scene_source::valid(placement,camera->get()))return false;
        actor_scene::trace_motion(placement,sprite,ordinal);
        record={geometry,cursor,std::make_shared<const scene_source::WorldDraw>(std::move(placement))};
    }
    if(!emit(cpu,actor,record.placement,*camera,frame_number()))return false;
    pending_stack=sp;
    at1_battle_pointer::observe_body_draw({sp,sprite,source->offset,vertices_count,3,projected->pick_points(),alpha});
    set32(cpu.r[14],ordinal);set32(cpu.r[12],0);
    return true;
}

} // namespace battle_body

inline void reset_actor_scene() noexcept {
    battle_body::reset();
    actor_scene::pending={};actor_scene::source_check={};
    for(auto &actor:actor_scene::actors)actor.reset();
}
} // namespace ps2::at1_scene_capture
