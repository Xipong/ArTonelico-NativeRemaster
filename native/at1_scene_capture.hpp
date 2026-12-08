#pragma once
#include "at1_actor_projection.hpp"
#include "at1_scene_registry.hpp"
// Motion source and opt-in evidence at the real scene draw wrapper. Neither
// observes a whole scene or replays a guest draw. Moving parts carry values,
// not dereferenceable guest pointers, into the ordered render stream.
#include "ps2/at1_motion_ingress.hpp"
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
#include <cstdio>
#include <cstring>
#include <mutex>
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
struct Actor {
    std::uint64_t registration_generation{};
    std::uint32_t source_address{}; // provenance only, never dereferenced by a consumer
    std::array<std::uint8_t, kActorBytes> bytes{};
};
struct Frame {
    std::uint64_t transaction{}, source_frame{};
    std::uint64_t observation_epoch{};
    std::array<Actor, kActors> actors{};
    std::array<std::uint8_t, kContextBytes> context_before{}, context_after{};
    std::array<std::uint8_t,16> origin_before{}, origin_after{};
    bool table_unchanged{}, actor_positions_restored{}, origin_unchanged{};
};
struct Stats { std::uint64_t begun{}, completed{}, rejected{}, interrupted{}; };
// One EE producer owns pending state, the report reader receives a value copy.
// Two bounded immutable source endpoints; no per-frame allocation or I/O.
inline std::atomic<bool> enabled{false};
inline std::uint64_t (*frame_number)() = nullptr; // set before EE startup
inline Frame pending, retained, previous;
inline Stats stats;
inline std::uint32_t pending_sp{}, pending_ra{};
inline std::uint64_t pending_epoch{}, observation_epoch{1};
inline bool active{}, have_retained{}, have_previous{};
inline std::mutex report_mutex;
inline void reset_actor_scene() noexcept;
inline void actor_membership(unsigned,at1_scene_registry::ActorRegistration,at1_scene_registry::ActorRegistration);
inline void configure(bool on, std::uint64_t (*number)() = nullptr) {
    // Host startup/shutdown only: never reconfigure beneath a running EE.
    enabled.store(on);
    ++observation_epoch;
    frame_number = number;
    at1_scene_registry::source_membership=number ? actor_membership : nullptr;
    reset_actor_scene();
    active = have_retained = have_previous = false;
    pending = {}; retained = {}; previous = {}; stats = {};
}
// Native source observations never span guest replacement.
inline void retire_for_guest_reset(bool reset_world=true) {
    ++observation_epoch;
    if(reset_world) reset_actor_scene();
    if(!enabled.load(std::memory_order_relaxed))return;
    std::lock_guard lock(report_mutex);
    if(active)++stats.interrupted;
    active=have_retained=have_previous=false;
    pending_sp=pending_ra=0;
    pending_epoch=0;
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
    visual_state::ObjectOwner visual;
    std::uint64_t observation{};
};
struct WarmPose {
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
    scene_source::VisualTime birth_time{};
    visual_state::ActorOwner placement;
    std::shared_ptr<const visual_state::ActorCurve> placement_curve;
    std::vector<Part> parts;
    WarmPose warm;
    std::optional<SpriteTransform> common_transform;
    std::shared_ptr<const at1_hse_timeline::Group> common_group;
    std::shared_ptr<scene_source::VisualWorldChannel> updates;
    std::uint64_t next_local_revision{};
    bool parts_dirty{};
    struct Edit {
        unsigned stack{};
        scene_source::VisualTime time{};
        SpriteTransform transform{};
        std::shared_ptr<const at1_hse_timeline::Group> group;
        bool cut{};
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
                    const std::shared_ptr<const at1_hse_timeline::Group> &group,scene_source::VisualTime time) {
        if(edit.stack==stack)return;
        const bool cut=common_transform && *common_transform!=transform &&
            (!compatible_transform(*common_transform,transform) || common_group!=group);
        edit={stack,time,transform,group,cut};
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
            const auto active=next->size();
            if(charts)for(auto old:*charts) {
                const auto at=std::lower_bound(next->begin(),next->begin()+active,old.revision,
                    [](const auto &entry,std::uint64_t revision){return entry.revision<revision;});
                if(at!=next->begin()+active && at->revision==old.revision)continue;
                if(old.retired_ns==INT64_MAX)old.retired_ns=time.time_ns;
                if(old.retired_ns>=time.time_ns-scene_source::visual_history_ns)next->push_back(std::move(old));
            }
            std::ranges::sort(*next,{},&scene_source::ActorPartCurve::revision);
            charts=std::move(next);parts_dirty=false;
        }
        // Root placement/tint and all compatible local curves are one lease.
        // A suspended material callback may leave staged parts uncommitted;
        // it must not prevent the independent simulation root from advancing.
        updates->publish(std::make_shared<const scene_source::VisualWorldState>(
            scene_source::VisualWorldState{time,{},placement_curve,{},{},std::move(charts)}));
    }
    void finish_pose() {
        if(!edit.stack)return;
        publish_state(edit.time);
        common_transform=edit.transform;common_group=std::move(edit.group);edit={};
    }
    void reset() noexcept {
        address=0;registration={};birth_time={};warm={};placement={};placement_curve.reset();
        parts.clear();common_transform.reset();common_group.reset();updates.reset();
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
    draw.resource=actor_namespace|(rectangle ? 2u : 1u);
    draw.prim=rectangle ? 0x156u : 0x154u;
    draw.source.version=scene_source::qmap_version;
    draw.source.kind=rectangle ? scene_source::qmap_rectangle : scene_source::actor_strip;
    draw.source.local={};
    for(unsigned i=0;i<draw.geometry->count;++i)draw.source.local[i]=draw.geometry->vertices[i].local;
    return true;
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
            time,node.visual.publish(draw,time,new_chart,frame_number ? frame_number()+1 : 0,
                                     visual_state::ObjectCurve::model),{}, {}});
        if(!actor.updates)actor.updates=std::make_shared<scene_source::VisualWorldChannel>();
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
    if(!frame_number || enabled.load(std::memory_order_relaxed) || !range(address,kActorBytes) ||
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
    actor->placement_curve=actor->placement.publish(pose,time,false,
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
    if(held && held->lifetime==source.lifetime && held->tex0==texture.tex0 &&
       held->image_source==texture.image && held->palette_source==texture.palette)
        return true;
    auto draw=source;
    draw.source.camera={};
    draw.source.anchor={};
    draw.source.billboard={};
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
    if(!emit || !frame_number || enabled.load(std::memory_order_relaxed) || c.r[30].w[0]!=context)return false;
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
        scene_source::source_time_ns(ps2::now(),kEeClock)});
    std::array<std::int16_t,32> image_slots;
    std::memcpy(image_slots.data(),ram_access_range(sprite+52,sizeof image_slots),sizeof image_slots);
    auto &saved=actor->warm;
    const bool unchanged=saved.roster && saved.epoch==epoch &&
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
            if(!node || !retain_part(*node,*texture,*camera))return false;
            // The ready image/palette arms and loop latch still consume EE
            // time. The palette arm adds six instructions over direct color.
            candidate.cycles+=texture->has_palette ? 40 : 34;
            roster->push_back(node->held);
        }
        if(roster->empty())return false;
        candidate.group=cel->group;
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
    if(!frame_number || enabled.load(std::memory_order_relaxed) ||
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
        scene_source::source_time_ns(ps2::now(),kEeClock)});
    auto *node=prepare_part(*actor,ordinal,*part,pose.local,epoch);
    if(!node)return false;
    auto &draw=node->draw;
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
    return !enabled.load(std::memory_order_relaxed) && c.r[30].w[0]==context &&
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
    if(current.address)actor.birth_time={scene_source::visual_epoch,
        scene_source::source_time_ns(ps2::now(),kEeClock)};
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
       ordinal>=actor_scene::max_parts || ld32(sp+192) ||
       ld32(sprite+140)!=fp::kOne || ld32(sprite+144)!=fp::kOne)return false;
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
    const scene_source::Basis billboard{model[0],model[1],model[2]};
    const auto &anchor=model[3];
    const auto color=ld32(cpu.r[20].w[0]+116);
    const auto alpha=::at1::hse_source::part_alpha(color>>24,flags);
    const auto tint=(color&0xffffffu)|(unsigned(alpha)<<24);
    const auto tex0=ld64(static_cast<unsigned>(descriptor+32));
    const auto image_source=at1_texture_manager::image_source(static_cast<unsigned>(descriptor));
    const auto palette=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),tex0);
    const auto &prior=record.placement;
    const bool unchanged=prior && record.geometry==geometry;
    if(!unchanged || std::memcmp(prior->source.billboard.data(),billboard.data(),sizeof billboard) ||
       std::memcmp(prior->source.anchor.data(),anchor.data(),sizeof anchor) || prior->tint!=tint ||
       prior->tex0!=tex0 || prior->image_source!=image_source || prior->palette_source!=palette) {
        scene_source::WorldDraw placement;
        placement.resource=placement.instance=(std::uint64_t(resource_tag+ordinal)<<32)|actor;
        placement.lifetime=slot.lifetime;
        placement.geometry=unchanged ? prior->geometry : make_mesh(geometry);
        placement.source.version=scene_source::qmap_version;
        placement.source.kind=rectangle ? scene_source::qmap_rectangle : scene_source::actor_strip;
        placement.source.billboard=billboard;placement.source.anchor=anchor;
        placement.tint=tint;placement.prim=rectangle ? 0x156u : 0x154u;
        placement.tex0=tex0;placement.image_source=image_source;placement.palette_source=palette;
        if(!scene_source::valid(placement,camera->get()))return false;
        record={geometry,std::make_shared<const scene_source::WorldDraw>(std::move(placement))};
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
inline void begin(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed))return;
    if(active){++stats.interrupted;active=false;}
    ++stats.begun;
    if(!range(c.r[29].w[0]-16u,16) || !source_matches()) {++stats.rejected;return;}
    pending={};pending.transaction=stats.begun;
    pending.source_frame=frame_number?frame_number():0;
    pending_epoch=observation_epoch;
    pending.observation_epoch=pending_epoch;
    pending_sp=c.r[29].w[0];pending_ra=c.r[31].w[0];
    for(unsigned i=0;i<kActors;++i){
        const auto registration=at1_scene_registry::actors.registration(i);
        auto &actor=pending.actors[i];
        actor.registration_generation=registration.generation;
        actor.source_address=registration.address;
        if(!actor.source_address)continue;
        if(!range(actor.source_address,kActorBytes)){++stats.rejected;return;}
        // Duplicate entries may be legitimate but cannot prove identity for a
        // replay snapshot. Preserve the game; refuse only this observation.
        for(unsigned j=0;j<i;++j)if(pending.actors[j].source_address==actor.source_address){++stats.rejected;return;}
        std::memcpy(actor.bytes.data(),ram_access_range(actor.source_address,kActorBytes),kActorBytes);
    }
    std::memcpy(pending.context_before.data(),ram_access_range(0xd01850,kContextBytes),kContextBytes);
    std::memcpy(pending.origin_before.data(),ram_access_range(kOriginAddress,16),16);
    active=true;
}
// One EE writer, value-copy readers. A rejected/interrupted observation leaves a
// transaction gap, so it cannot accidentally bridge motion over the failure.
inline void retain_completed(const Frame &frame) {
    std::lock_guard lock(report_mutex);
    have_previous=have_retained;
    if(have_retained)previous=retained;
    retained=frame;have_retained=true;++stats.completed;
}
struct Pair { Frame before{}, after{}; };
inline bool consecutive(const Frame &a,const Frame &b) {
    return a.transaction && a.transaction!=~std::uint64_t{} && b.transaction==a.transaction+1 &&
        a.source_frame!=~std::uint64_t{} && b.source_frame==a.source_frame+1 &&
        a.observation_epoch && a.observation_epoch==b.observation_epoch &&
        a.observation_epoch==observation_epoch;
}
inline bool latest_pair(Pair &out) {
    std::lock_guard lock(report_mutex);
    if(!have_previous||!have_retained||!consecutive(previous,retained))return false;
    out={previous,retained};return true;
}
inline void end(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed)||!active)return;
    active=false;
    if(observation_epoch!=pending_epoch || c.r[29].w[0]!=pending_sp-16u ||
       ld32(c.r[29].w[0]+8)!=pending_ra || !source_matches() ||
       (frame_number && frame_number()!=pending.source_frame)) {++stats.rejected;return;}
    pending.table_unchanged=true;pending.actor_positions_restored=true;
    for(unsigned i=0;i<kActors;++i){
        const auto &actor=pending.actors[i];
        const auto registration=at1_scene_registry::actors.registration(i);
        const auto pointer=registration.address;
        if(pointer!=actor.source_address||registration.generation!=actor.registration_generation){pending.table_unchanged=false;continue;}
        if(pointer && std::memcmp(actor.bytes.data()+96,ram_access_range(pointer+96,16),16))pending.actor_positions_restored=false;
    }
    std::memcpy(pending.context_after.data(),ram_access_range(0xd01850,kContextBytes),kContextBytes);
    std::memcpy(pending.origin_after.data(),ram_access_range(kOriginAddress,16),16);
    pending.origin_unchanged=pending.origin_before==pending.origin_after;
    retain_completed(pending);
}
inline bool latest(Frame &out) {
    std::lock_guard lock(report_mutex);
    if(!have_retained)return false;
    out=retained;return true;
}
// Called after the EE has joined. The report owns actor and camera values.
inline bool write_report(std::FILE *file) {
    if(!file)return false;
    Frame f;const bool available=latest(f);
    std::fprintf(file,"{\"format\":\"at1-native-scene-observation-v2\",\"begun\":%llu,\"completed\":%llu,\"rejected\":%llu,\"interrupted\":%llu,\"available\":%s",(unsigned long long)stats.begun,(unsigned long long)stats.completed,(unsigned long long)stats.rejected,(unsigned long long)stats.interrupted,available?"true":"false");
    const auto hex=[&](const auto &bytes){for(auto byte:bytes)std::fprintf(file,"%02x",unsigned(byte));};
    if(available){
        std::fprintf(file,",\"transaction\":%llu,\"source_frame\":%llu,\"table_unchanged\":%s,\"actor_positions_restored\":%s,\"context_before\":\"",(unsigned long long)f.transaction,(unsigned long long)f.source_frame,f.table_unchanged?"true":"false",f.actor_positions_restored?"true":"false");hex(f.context_before);
        std::fputs("\",\"origin_before\":\"",file);hex(f.origin_before);
        std::fputs("\",\"origin_after\":\"",file);hex(f.origin_after);
        std::fprintf(file,"\",\"origin_unchanged\":%s,\"actor_generation_identity_proven\":false,\"origin_source_address\":%u",f.origin_unchanged?"true":"false",kOriginAddress);
        std::fputs(",\"context_after\":\"",file);hex(f.context_after);std::fputs("\",\"actors\":[",file);
        bool comma=false;for(unsigned i=0;i<kActors;++i){const auto &actor=f.actors[i];if(!actor.source_address)continue;
            std::fprintf(file,"%s{\"slot\":%u,\"source_address\":%u,\"bytes\":\"",comma?",":"",i,actor.source_address);hex(actor.bytes);std::fputs("\"}",file);comma=true;}
        std::fputc(']',file);
    }
    std::fputs("}\n",file);return !std::ferror(file);
}
}
