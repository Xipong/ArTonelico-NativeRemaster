#pragma once
#include "at1_actor_projection.hpp"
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

namespace ps2::at1_scene_capture {
constexpr unsigned kActors = 30, kActorBytes = 432, kContextBytes = 1184;
// Four scalar loads in source-bound actor draw 0x1b5034, not a guessed camera.
constexpr unsigned kOriginAddress = 0xa0ff98;
struct Actor {
    scene_registry_revision::Snapshot registry_revision{};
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
inline void configure(bool on, std::uint64_t (*number)() = nullptr) {
    // Host startup/shutdown only: never reconfigure beneath a running EE.
    enabled.store(on);
    ++observation_epoch;
    // The ordinary actor author also needs same-value registry writes. It is
    // independent of the opt-in diagnostic capture and its large snapshots.
    scene_registry_revision::configure(on || number);
    frame_number = number;
    reset_actor_scene();
    active = have_retained = have_previous = false;
    pending = {}; retained = {}; previous = {}; stats = {};
}
// Native source observations never span guest replacement.
inline void retire_for_guest_reset(bool reset_world=true) {
    ++observation_epoch;
    if(reset_world) {
        reset_actor_scene();
        scene_registry_revision::configure(enabled.load(std::memory_order_relaxed) || frame_number);
    }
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
// Authenticated field-actor call chain; these are source stack frames.
inline bool field_sprite_caller(unsigned sp) noexcept {
    return range(sp,352+16) && load<std::uint64_t>(PS2_RAM+sp+296)==0x127ab0u &&
        load<std::uint64_t>(PS2_RAM+sp+352)==0x1b5294u;
}
inline bool source_matches() noexcept {
    // Build uses complete ELF/AOT SHA-256 bindings. This bounded FNV check also
    // refuses ordinary live code drift; it is not a cryptographic attestation.
    constexpr unsigned spans[][3] = {
        {0x1b248c,0x34,0xe44463ca}, {0x1af380,0x6c,0x63fc564b},
        {0x1b5034,0x28c,0x24710ec4}, {0x127a88,0x34,0x129902c6},
        {0x127abc,0x544,0x1235d50b}, {0x128000,0x7d8,0x2ddab0f3},
    };
    for (const auto &span : spans) {
        unsigned hash=2166136261u;
        for (unsigned i=0;i<span[1];++i) hash=(hash^PS2_RAM[span[0]+i])*16777619u;
        if(hash!=span[2])return false;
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
inline constexpr std::uint64_t pending_cookie=std::uint64_t{0x41545753}<<32;
struct Parameters {
    std::array<std::uint8_t,28> part{};
    std::int32_t pose_x{},pose_y{};
    std::int16_t rotation{},pivot_x{},pivot_y{};
    std::uint32_t sx{},sy{},flags{};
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
};
struct WarmPose {
    unsigned first{},count{},cycles{};
    Parameters local{};
    std::array<std::int16_t,32> image_slots{};
    std::shared_ptr<const at1_geometry::WorldResources::InputRevision> parts;
    std::uint64_t epoch{},part_revision{};
    std::vector<Texture> textures;
    std::shared_ptr<const at1_geometry::WorldPlacementRoster> roster;
};
struct ActorState {
    unsigned address{};
    scene_registry_revision::Snapshot registration{};
    std::array<Part,max_parts> parts{};
    WarmPose warm;
    void reset() noexcept {
        address=0;registration={};warm={};
        for(auto &part:parts)part={};
    }
};
inline std::array<ActorState,kActors> actors{};
inline std::uint64_t next_identity{};
inline source_memory_revision::CachedCheck source_check;
struct Pending { unsigned stack{},slot{},ordinal{},actor{},component{}; };
inline Pending pending{};

struct SlotWitness {
    std::array<std::uint32_t,kActors> table{};
    unsigned actor{},slot{kActors};
    unsigned unique_slot(unsigned address) noexcept {
        constexpr auto bytes=kActors*sizeof(std::uint32_t);
        const auto *source=PS2_RAM+scene_registry_revision::base;
        if(actor==address && !std::memcmp(table.data(),source,bytes))return slot;
        std::memcpy(table.data(),source,bytes);actor=address;slot=kActors;
        for(unsigned i=0;i<kActors;++i)if(table[i]==address) {
            if(slot!=kActors){slot=kActors;break;}
            slot=i;
        }
        return slot;
    }
};
inline SlotWitness slot_witness;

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
    const auto u16=[&](unsigned at){return load<std::uint16_t>(in.part.data()+at);};
    const auto s16=[&](unsigned at){return load<std::int16_t>(in.part.data()+at);};
    const auto word=[&](unsigned at){return load<std::uint32_t>(in.part.data()+at);};
    const auto square=word(8)>>28;
    const unsigned width=square ? square*8u : u16(12),height=square ? square*8u : u16(14);
    if(!width || !height || u16(0)+width>256 || u16(2)+height>256)return false;
    std::uint32_t status{};
    const auto integer=[](std::int32_t n){return fp::cvt_s_w(std::bit_cast<std::uint32_t>(n));};
    const auto mul=[&](auto a,auto b){return fp::ee::mul(status,a,b);};
    const auto add=[&](auto a,auto b){return fp::ee::add(status,a,b);};
    const auto sub=[&](auto a,auto b){return fp::ee::sub(status,a,b);};
    const auto neg=[](std::uint32_t a){return a^fp::kSign;};
    const auto value=[](std::uint32_t a){return std::bit_cast<float>(a);};
    const auto w=integer(width),h=integer(height);
    auto x=add(integer(in.pose_x+s16(4)-128),mul(w,0x3f000000u));
    auto y=add(integer(in.pose_y+s16(6)-128),mul(h,0x3f000000u));
    auto hx=mul(mul(mul(w,integer(s16(24))),0x39800000u),0x3f000000u);
    auto hy=mul(mul(mul(h,integer(s16(26))),0x39800000u),0x3f000000u);
    const bool flip_x=in.flags&2,flip_y=in.flags&4;
    const auto combined=int(u16(16))+in.rotation;
    const bool rotated=combined%4096!=0 && combined%4096!=4095;
    std::uint32_t xx=hx,xy=0,yx=0,yy=hy;
    if(flip_x)x=neg(x);
    if(flip_y)y=neg(y);
    if(rotated) {
        int rotation=u16(16);
        if(flip_x){hx=neg(hx);rotation=-rotation;}
        if(flip_y){hy=neg(hy);rotation=-rotation;}
        const auto px=integer(in.pivot_x),py=integer(in.pivot_y);
        x=sub(x,px);y=sub(y,py);
        if(fp::exponent(x)>=158 || fp::exponent(y)>=158)return false;
        const auto ix=std::bit_cast<std::int32_t>(fp::cvt_w_s(x));
        const auto iy=std::bit_cast<std::int32_t>(fp::cvt_w_s(y));
        const auto angle=[&](int units){return ::at1::effect_trig::sample(nullptr,
            value(mul(integer(units+1024),0x3ac90fd8u)));};
        auto a=angle(in.rotation);if(!a)return false;
        auto sn=std::bit_cast<std::uint32_t>(a->sin),cs=std::bit_cast<std::uint32_t>(a->cos);
        x=add(fp::ee::madd(status,mul(integer(ix),sn),integer(iy),cs),px);
        y=add(fp::ee::madd(status,mul(integer(-ix),cs),integer(iy),sn),py);
        a=angle(rotation+in.rotation);if(!a)return false;
        sn=std::bit_cast<std::uint32_t>(a->sin);cs=std::bit_cast<std::uint32_t>(a->cos);
        xx=mul(hx,sn);xy=neg(mul(hx,cs));yx=mul(hy,cs);yy=mul(hy,sn);
    }
    draw.model={{{value(mul(xx,in.sx)),value(mul(xy,in.sy)),0,0},
                 {value(mul(yx,in.sx)),value(mul(yy,in.sy)),0,0},
                 {0,0,1,0},{value(mul(x,in.sx)),value(mul(y,in.sy)),0,1}}};
    if(!scene_source::finite(draw.model))return false;
    const auto interval=[](unsigned start,unsigned extent,bool flip) {
        return flip ? std::array<float,2>{float(start+extent-1),float(start)} :
                      std::array<float,2>{float(start),float(start+extent)};
    };
    const auto us=interval(u16(0),width,bool(word(20)&1)!=(!rotated && flip_x));
    const auto vs=interval(u16(2),height,bool(word(20)&2)!=(!rotated && flip_y));
    draw.uv_transform={us[1]-us[0],vs[1]-vs[0],us[0],vs[0]};
    const bool rectangle=in.sprites && !rotated;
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
    return source_check.matches(source_memory_revision::revision(PS2_RAM,proof),source_matches);
}

inline ActorPose read_pose(unsigned sprite,unsigned stack) noexcept {
    ActorPose pose;
    auto &local=pose.local;
    local.pose_x=load<std::int32_t>(PS2_RAM+stack+200);local.pose_y=load<std::int32_t>(PS2_RAM+stack+204);
    local.rotation=load<std::int16_t>(PS2_RAM+sprite+132);
    local.pivot_x=load<std::int16_t>(PS2_RAM+sprite+134);local.pivot_y=load<std::int16_t>(PS2_RAM+sprite+136);
    local.sx=ld32(sprite+140);local.sy=ld32(sprite+144);
    local.flags=ld32(sprite+148);local.sprites=ld32(context+1156)!=0;
    auto &placement=pose.placement;
    std::memcpy(placement.anchor.data(),PS2_RAM+context+64,sizeof placement.anchor);
    std::memcpy(placement.billboard.data(),PS2_RAM+context+336,sizeof placement.billboard);
    placement.rgba=ld32(sprite+116);
    return pose;
}
inline ActorState *resolve_actor(unsigned address) {
    const auto slot=slot_witness.unique_slot(address);
    const auto registration=scene_registry_revision::snapshot(slot);
    if(!registration.epoch)return nullptr;
    auto &actor=actors[slot];
    if(actor.address!=address || actor.registration!=registration) {
        if(actor.address)if(const auto retire=at1_geometry::world_retire.load(std::memory_order_acquire))
            retire(actor.address,kActorBytes);
        actor.reset();
        actor.address=address;
        actor.registration=registration;
    }
    return &actor;
}
inline Part *prepare_part(ActorState &actor,unsigned ordinal,unsigned part,Parameters source,std::uint64_t epoch) {
    std::memcpy(source.part.data(),PS2_RAM+part,source.part.size());
    auto &node=actor.parts[ordinal];
    auto &draw=node.draw;
    if(!draw.geometry || node.parameters!=source) {
        auto updated=draw;
        if(!parameters(source,updated))return nullptr;
        if(!updated.instance) {
            if(next_identity==UINT32_MAX)throw std::runtime_error("World actor instance identity exhausted");
            updated.instance=actor_namespace|++next_identity;
        }
        // Low32 identifies the allocation for retire_range. Identical unit
        // geometry remains shared across these actor allocation aliases.
        updated.resource=(std::uint64_t{0x41435452u+(updated.geometry->count==2 ? 1u : 0u)}<<32)|actor.address;
        const auto flags=load<std::uint32_t>(source.part.data()+20);
        updated.actor_opacity=static_cast<std::uint8_t>(128u-((flags&1023u)>>3));
        draw=std::move(updated);
        node.parameters=source;
        node.held.reset();
    }
    draw.lifetime=epoch;
    return &node;
}
inline auto image_at(unsigned part) noexcept {return (ld32(part+20)>>14)&31u;}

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

struct PartInput {};
inline bool publish_warm_pose(Cpu &c) {
    const auto emit=at1_geometry::world_actor_submit.load(std::memory_order_acquire);
    if(!emit || !frame_number || enabled.load(std::memory_order_relaxed) || c.r[30].w[0]!=context)return false;
    const auto sp=c.r[29].w[0],sprite=c.r[20].w[0],address=sprite-64u,first=c.r[19].w[0];
    if(!field_sprite_caller(sp) || !range(address,kActorBytes) || ld32(sp+192) || ld32(sp+208))return false;
    const auto count=ld32(sp+196);
    constexpr unsigned part_bytes=28;
    if(count<2 || count>max_parts || (first&3u) || first<0x100000u || first>kRamSize-count*part_bytes)return false;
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

    const auto pose=read_pose(sprite,sp);
    if(!scene_source::valid(pose.placement))return false;
    std::array<std::int16_t,32> image_slots;
    std::memcpy(image_slots.data(),PS2_RAM+sprite+52,sizeof image_slots);
    auto &saved=actor->warm;
    const bool unchanged=saved.roster && saved.epoch==epoch && saved.first==first && saved.count==count &&
        saved.parts->value==saved.part_revision && saved.part_revision &&
        saved.local==pose.local && saved.image_slots==image_slots &&
        std::ranges::all_of(saved.textures,[](const Texture &texture) {
            return texture_ready(texture.descriptor) && read_texture(texture.descriptor)==texture;
        });
    if(!unchanged) {
        WarmPose candidate;
        auto roster=std::make_shared<at1_geometry::WorldPlacementRoster>();
        roster->reserve(count);
        // Texture selectors repeat across a composed actor. Resolve the
        // authored binding once on the first part that uses this descriptor.
        std::array<const Texture *,32> images{};
        candidate.textures.reserve(images.size());
        for(unsigned ordinal=0;ordinal<count;++ordinal) {
            const auto part=first+ordinal*part_bytes;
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
        candidate.parts=at1_geometry::world_resources.watch_input<PartInput>(first,count*part_bytes);
        if(!candidate.parts || !candidate.parts->value)return false;
        candidate.first=first;
        candidate.count=count;
        candidate.local=pose.local;
        candidate.image_slots=image_slots;
        candidate.epoch=epoch;
        candidate.part_revision=candidate.parts->value;
        candidate.roster=std::move(roster);
        saved=std::move(candidate);
    }
    // If preemption could have fallen between parts, take the existing
    // serialized resource path so the machine services that exact boundary.
    if(c.budget<static_cast<int>(saved.cycles) ||
       !scene_source::valid(saved.roster->front()->source,camera.get()))return false;
    if(!emit(c,display,saved.roster,camera,frame_number(),pose.placement))
        throw std::runtime_error("World actor pose publication failed");
    // Run the real epilogue, including the authored material restore. This
    // ordinal is the final value left by the former per-part continuation.
    c.budget-=static_cast<int>(saved.cycles);
    st32(sp+208,count);
    set32(c.r[2],0);
    return true;
}

inline bool prepare(Cpu &c) {
    pending={};
    if(!frame_number || enabled.load(std::memory_order_relaxed) ||
       !at1_geometry::world_submit.load(std::memory_order_acquire) || c.r[30].w[0]!=context)return false;
    const auto sp=c.r[29].w[0],sprite=c.r[20].w[0],address=sprite-64u,part=c.r[19].w[0];
    if(!field_sprite_caller(sp) || !range(address,kActorBytes) || part<0x100000u ||
       part>kRamSize-28u || (part&3u) || ld32(sp+192))return false;
    const auto ordinal=ld32(sp+208);
    if(ordinal>=max_parts || ordinal>=ld32(sp+196))return false;
    const auto image=static_cast<std::int16_t>(ld16(sprite+52+2*image_at(part)));
    if(image<0)return false; // original invisible/missing-image branch retains its own continuation
    const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    const auto *camera=field_camera::resolve(context);
    if(!epoch || !camera || !source_valid())return false;
    auto *actor=resolve_actor(address);
    if(!actor)return false;
    const auto pose=read_pose(sprite,sp);
    auto *node=prepare_part(*actor,ordinal,part,pose.local,epoch);
    if(!node)return false;
    auto &draw=node->draw;
    scene_source::apply_actor_pose(draw,pose.placement);
    draw.frame=frame_number();
    draw.source.camera=*camera;
    if(!scene_source::valid(draw))return false;
    set32(c.r[21],unsigned(image));set32(c.r[2],0);
    pending={sp,unsigned(actor-actors.data()),ordinal,address,part};
    st64(sp+216,pending_cookie|sprite);
    return true;
}

// The original 352-byte leaf never uses bytes 212..223. The phase cookie
// lives with its continuation in guest RAM, so a state saved in a yielding
// texture upload or flush can restore the immutable source without host maps.
inline void begin(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed) &&
       at1_geometry::world_submit.load(std::memory_order_acquire) && range(c.r[29].w[0]-352u,352))
        st64(c.r[29].w[0]-352u+216u,0);
}
inline bool active(const Cpu &c) noexcept {
    const auto stack=c.r[29].w[0];
    return !enabled.load(std::memory_order_relaxed) && c.r[30].w[0]==context &&
        field_sprite_caller(stack) && load<std::uint64_t>(PS2_RAM+stack+216)==(pending_cookie|c.r[20].w[0]);
}
inline void restore(Cpu &c) {
    if(!active(c))throw std::runtime_error("World actor continuation lost its source phase");
    if(pending.stack==c.r[29].w[0] && pending.actor+64==c.r[20].w[0] && pending.component==c.r[19].w[0])return;
    const auto result=c.r[2],image=c.r[21];
    const bool restored=prepare(c);
    c.r[2]=result;c.r[21]=image;
    if(!restored)throw std::runtime_error("World actor state restore lost its source resource");
}
inline void finish_part(const Cpu &c) {
    if(active(c)){st64(c.r[29].w[0]+216,0);pending={};}
}
inline void submit(Cpu &c) {
    restore(c);
    const auto owner=std::exchange(pending,{});
    auto &draw=actors[owner.slot].parts[owner.ordinal].draw;
    const auto image=c.r[18].w[0];
    const auto descriptor=std::uint64_t{0xadeae0}+std::uint64_t(image)*320;
    if(descriptor>kRamSize-320u)throw std::runtime_error("World actor texture descriptor is invalid");
    bind_texture(draw,read_texture(static_cast<unsigned>(descriptor)));
    const auto emit=at1_geometry::world_submit.load(std::memory_order_acquire);
    if(!emit || !emit(c,c.r[16].w[0],draw))throw std::runtime_error("World actor publication failed");
    st64(owner.stack+216,0);
    set32(c.r[14],owner.ordinal);
}
} // namespace actor_scene

// The normal battle body supplies a view-space model before the part loop.
// The body writers share this source allocation and keep their material
// callbacks. The projector still owns the game cull and picking result.
namespace battle_body {
enum class Shape : unsigned { strip, rectangle, rotated_strip };
inline constexpr unsigned stride=35904,first=0xdfee0,slots=23,sprite_at=28080;
inline constexpr std::uint64_t phase=0x4248424400000000ull;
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
inline std::uint64_t cookie(const Cpu &cpu,Shape shape) {
    return phase|(std::uint64_t(shape)<<30)|cpu.r[19].w[0];
}
inline bool prepare(Cpu &cpu,Shape shape) {
    if(!frame_number || !at1_geometry::world_ordered_part_submit.load(std::memory_order_acquire))return false;
    const auto actor=owner(cpu);
    if(!actor) return false;
    const auto sp=cpu.r[29].w[0],sprite=cpu.r[20].w[0],part=cpu.r[19].w[0],context=cpu.r[30].w[0];
    const auto ordinal=ld32(sp+208),count=ld32(sp+196);
    if(!range(context,kContextBytes) || !field_camera::span(part,28) ||
       !field_camera::span(cpu.r[16].w[0],52) || cpu.r[16].w[0]!=ld32(context) ||
       ordinal>=actor_scene::max_parts || ordinal>=count || ld32(sp+192) ||
       ld32(sprite+140)!=fp::kOne || ld32(sprite+144)!=fp::kOne)
        return false;
    const bool rectangle=shape==Shape::rectangle;
    const auto *projected=at1_actor_projection::current(cpu);
    if(!projected || projected->count!=(rectangle ? 2u : 4u)) return false;
    const auto &corners=projected->corners;
    if(rectangle) {
        if(ld64(0xa76e28)!=0x60ab400000008001ull || !ld32(context+1156) ||
           corners[0].x16>=corners[1].x16 || corners[0].y16>=corners[1].y16)return false;
    } else if(ld64(0xa76e30)!=0xa0aa400000008001ull || ld64(0xa76e38)!=0xffffff5353535316ull)
        return false;
    const auto model_at=actor+30064;
    scene_source::Matrix model,projection;
    std::memcpy(model.data(),PS2_RAM+model_at,64);
    std::memcpy(projection.data(),PS2_RAM+context+144,64);
    // A camera-facing body has constant W across its local XY plane.
    // Check the source camera row and actor basis at this draw boundary.
    if(!scene_source::finite(model) || !scene_source::finite(projection) || model[3][3]!=1.f ||
       model[0][2]!=0.f || model[1][2]!=0.f || model[0][3]!=0.f || model[1][3]!=0.f ||
       projection[0][3]!=0.f || projection[1][3]!=0.f ||
       std::memcmp(&cpu.vu0.vf[20],PS2_RAM+context+208,64))
        return false;
    const auto clip_w=std::bit_cast<float>(cpu.vu0.vf[23].w[3]);
    if(!(clip_w>0.f) || !std::isfinite(clip_w))return false;
    for(unsigned i=0;i<(rectangle ? 2u : 4u);++i) {
        scene_source::Vector corner;
        std::memcpy(corner.data(),PS2_RAM+sp+64+16*i,16);
        if(!scene_source::finite(corner) || corner[2]!=0.f || corner[3]!=1.f ||
           corners[i].depth>0xffffffu || corners[i].masked)return false;
    }
    // The pose matrix at sp+0 was temporary scale work earlier in the leaf.
    // Retain the authored view-space model across a yielding resource flush.
    for(unsigned i=0;i<4;++i) {
        Reg128 column;
        std::memcpy(&column,model[i].data(),16);
        st128(sp+16*i,column);
    }
    st64(sp+216,cookie(cpu,shape));
    return true;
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

inline bool submit(Cpu &cpu) {
    const auto sp=cpu.r[29].w[0],part=cpu.r[19].w[0],context=cpu.r[30].w[0];
    if(!range(sp,352))return false;
    const auto tag=ld64(sp+216);
    const auto shape=static_cast<Shape>((tag>>30)&3u);
    if(shape>Shape::rotated_strip || tag!=cookie(cpu,shape))return false;
    st64(sp+216,0);
    const bool rectangle=shape==Shape::rectangle,rotated=shape==Shape::rotated_strip;
    const unsigned vertices_count=rectangle ? 2u : 4u;
    const auto actor=owner(cpu),ordinal=ld32(sp+208);
    const auto emit=at1_geometry::world_ordered_part_submit.load(std::memory_order_acquire);
    const auto *projected=at1_actor_projection::current(cpu);
    const auto image=cpu.r[18].w[0];
    const auto descriptor=std::uint64_t(0xadeae0)+std::uint64_t(image)*320;
    if(!actor || !emit || !frame_number || !projected || projected->count!=vertices_count ||
       ordinal>=actor_scene::max_parts || descriptor>kRamSize-320u ||
       !range(context,kContextBytes) || !field_camera::span(part,28))return false;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    scene_source::Matrix projection;
    std::memcpy(projection.data(),PS2_RAM+context+144,64);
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
    const auto flags=ld32(part+20),actor_flags=ld32(cpu.r[20].w[0]+148);
    PartGeometry geometry;
    geometry.count=vertices_count;
    std::memcpy(geometry.local.data(),PS2_RAM+sp+64,vertices_count*16);
    geometry.u=texture_interval(ld16(part),cpu.r[22].w[0],bool(flags&1u)!=(!rotated && bool(actor_flags&2u)));
    geometry.v=texture_interval(ld16(part+2),cpu.r[23].w[0],bool(flags&2u)!=(!rotated && bool(actor_flags&4u)));
    scene_source::Basis billboard;
    scene_source::Vector anchor;
    std::memcpy(billboard.data(),PS2_RAM+sp,sizeof billboard);
    std::memcpy(anchor.data(),PS2_RAM+sp+sizeof billboard,sizeof anchor);
    const auto color=ld32(cpu.r[20].w[0]+116);
    const auto tint=(color&0xffffffu)|((((color>>24)*(128u-((flags&1023u)>>3)))/128u)<<24);
    const auto tex0=ld64(static_cast<unsigned>(descriptor+32));
    const auto image_source=at1_texture_manager::image_source(static_cast<unsigned>(descriptor));
    const auto palette=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),tex0);
    const auto &prior=record.placement;
    const bool unchanged=prior && record.geometry==geometry;
    if(!unchanged || std::memcmp(prior->source.billboard.data(),billboard.data(),sizeof billboard) ||
       std::memcmp(prior->source.anchor.data(),anchor.data(),sizeof anchor) || prior->tint!=tint ||
       prior->tex0!=tex0 || prior->image_source!=image_source || prior->palette_source!=palette) {
        scene_source::WorldDraw draw;
        draw.resource=draw.instance=(std::uint64_t(resource_tag+ordinal)<<32)|actor;
        draw.lifetime=slot.lifetime;
        draw.geometry=unchanged ? prior->geometry : make_mesh(geometry);
        draw.source.version=scene_source::qmap_version;
        draw.source.kind=rectangle ? scene_source::qmap_rectangle : scene_source::actor_strip;
        draw.source.billboard=billboard;draw.source.anchor=anchor;
        draw.tint=tint;draw.prim=rectangle ? 0x156u : 0x154u;
        draw.tex0=tex0;draw.image_source=image_source;draw.palette_source=palette;
        if(!scene_source::valid(draw,camera->get()))return false;
        record={geometry,std::make_shared<const scene_source::WorldDraw>(std::move(draw))};
    }
    if(!emit(cpu,actor,record.placement,*camera,frame_number()))return false;
    pending_stack=sp;
    at1_battle_pointer::observe_body_draw({sp,cpu.r[20].w[0],part,vertices_count,3,projected->pick_points()});
    set32(cpu.r[14],ordinal);set32(cpu.r[12],0);
    return true;
}

} // namespace battle_body

inline void reset_actor_scene() noexcept {
    battle_body::reset();
    actor_scene::pending={};actor_scene::source_check={};
    actor_scene::slot_witness={};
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
        auto &actor=pending.actors[i];actor.registry_revision=scene_registry_revision::snapshot(i);actor.source_address=load<std::uint32_t>(PS2_RAM+0xd11e20+i*4);
        if(!actor.source_address)continue;
        if(!range(actor.source_address,kActorBytes)){++stats.rejected;return;}
        // Duplicate entries may be legitimate but cannot prove identity for a
        // replay snapshot. Preserve the game; refuse only this observation.
        for(unsigned j=0;j<i;++j)if(pending.actors[j].source_address==actor.source_address){++stats.rejected;return;}
        std::memcpy(actor.bytes.data(),PS2_RAM+actor.source_address,kActorBytes);
    }
    std::memcpy(pending.context_before.data(),PS2_RAM+0xd01850,kContextBytes);
    std::memcpy(pending.origin_before.data(),PS2_RAM+kOriginAddress,16);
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
       load<std::uint32_t>(PS2_RAM+c.r[29].w[0]+8)!=pending_ra || !source_matches() ||
       (frame_number && frame_number()!=pending.source_frame)) {++stats.rejected;return;}
    pending.table_unchanged=true;pending.actor_positions_restored=true;
    for(unsigned i=0;i<kActors;++i){
        const auto &actor=pending.actors[i];
        const auto pointer=load<std::uint32_t>(PS2_RAM+0xd11e20+i*4);
        if(pointer!=actor.source_address||scene_registry_revision::snapshot(i)!=actor.registry_revision){pending.table_unchanged=false;continue;}
        if(pointer && std::memcmp(actor.bytes.data()+96,PS2_RAM+pointer+96,16))pending.actor_positions_restored=false;
    }
    std::memcpy(pending.context_after.data(),PS2_RAM+0xd01850,kContextBytes);
    std::memcpy(pending.origin_after.data(),PS2_RAM+kOriginAddress,16);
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
