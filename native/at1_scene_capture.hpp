#pragma once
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
inline bool source_matches() {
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
struct Instance {
    scene_registry_revision::Snapshot registration{};
    unsigned actor{},component{};
    std::uint64_t identity{};
    Parameters parameters{};
    scene_source::WorldDraw draw;
};
inline std::array<std::array<Instance,max_parts>,kActors> instances{};
struct SlotOwner { unsigned actor{};scene_registry_revision::Snapshot registration{}; };
inline std::array<SlotOwner,kActors> slot_owners{};
inline std::uint64_t next_identity{}, checked_epoch{};
inline bool code_valid{};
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

inline bool prepare(Cpu &c) {
    pending={};
    if(!frame_number || g_watch_on || enabled.load(std::memory_order_relaxed) ||
       !at1_geometry::world_submit.load(std::memory_order_acquire) || c.r[30].w[0]!=context)return false;
    const auto sp=c.r[29].w[0],actor=c.r[20].w[0]-64u,part=c.r[19].w[0];
    if(!field_sprite_caller(sp) || !range(actor,kActorBytes) || part<0x100000u ||
       part>kRamSize-28u || (part&3u) || load<unsigned>(PS2_RAM+sp+192))return false;
    const auto slot=slot_witness.unique_slot(actor),ordinal=load<unsigned>(PS2_RAM+sp+208);
    if(slot==kActors || ordinal>=max_parts || ordinal>=load<unsigned>(PS2_RAM+sp+196))return false;
    const auto registration=scene_registry_revision::snapshot(slot);
    const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    const auto *camera=field_camera::resolve(context);
    if(!registration.epoch || !epoch || !camera)return false;
    if(checked_epoch!=epoch){checked_epoch=epoch;code_valid=source_matches();}
    if(!code_valid)return false;
    const auto sprite=actor+64;
    Parameters source;
    std::memcpy(source.part.data(),PS2_RAM+part,source.part.size());
    source.pose_x=load<std::int32_t>(PS2_RAM+sp+200);source.pose_y=load<std::int32_t>(PS2_RAM+sp+204);
    source.rotation=load<std::int16_t>(PS2_RAM+sprite+132);
    source.pivot_x=load<std::int16_t>(PS2_RAM+sprite+134);source.pivot_y=load<std::int16_t>(PS2_RAM+sprite+136);
    source.sx=load<unsigned>(PS2_RAM+sprite+140);source.sy=load<unsigned>(PS2_RAM+sprite+144);
    source.flags=load<unsigned>(PS2_RAM+sprite+148);source.sprites=load<unsigned>(PS2_RAM+context+1156)!=0;
    const auto image=load<std::int16_t>(PS2_RAM+sprite+52+((load<unsigned>(source.part.data()+20)>>13)&62u));
    if(image<0)return false; // original invisible/missing-image branch retains its own continuation
    auto &allocation=slot_owners[slot];
    if(allocation.actor!=actor || allocation.registration!=registration) {
        if(allocation.actor)if(const auto retire=at1_geometry::world_retire.load(std::memory_order_acquire))
            retire(allocation.actor,kActorBytes);
        for(auto &old:instances[slot])old={};
        allocation={actor,registration};
    }
    auto &node=instances[slot][ordinal];
    if(!node.identity || node.actor!=actor || node.registration!=registration) {
        if(next_identity==UINT32_MAX)throw std::runtime_error("World actor instance identity exhausted");
        node={};node.identity=actor_namespace|++next_identity;node.actor=actor;node.registration=registration;
    }
    if(!node.draw.geometry || node.parameters!=source) {
        if(!parameters(source,node.draw))return false;
        node.parameters=source;
    }
    node.component=part;
    auto &draw=node.draw;
    // Low32 names the source allocation for retire_range; identical unit
    // geometry is shared by the renderer across these allocation aliases.
    draw.resource=(std::uint64_t{0x41435452u+(draw.geometry->count==2 ? 1u : 0u)}<<32)|actor;
    draw.instance=node.identity;draw.lifetime=epoch;draw.frame=frame_number();
    draw.source.camera=*camera;
    std::memcpy(draw.source.anchor.data(),PS2_RAM+context+64,16);
    std::memcpy(draw.source.billboard.data(),PS2_RAM+context+336,48);
    draw.tint=load<unsigned>(PS2_RAM+sprite+116)&0xffffffu;
    const auto alpha=load<std::uint8_t>(PS2_RAM+sprite+119);
    const auto opacity=128-((load<unsigned>(source.part.data()+20)&1023u)>>3);
    draw.tint|=((alpha*opacity)/128u)<<24;
    if(!scene_source::valid(draw))return false;
    set32(c.r[21],unsigned(image));set32(c.r[2],0);
    pending={sp,slot,ordinal,actor,part};
    st64(sp+216,pending_cookie|c.r[20].w[0]);
    return true;
}

// The original 352-byte leaf never uses bytes 212..223. The phase cookie
// lives with its continuation in guest RAM, so a state saved in a yielding
// texture upload or flush can restore the immutable source without host maps.
inline void begin(const Cpu &c) {
    if(!g_watch_on && !enabled.load(std::memory_order_relaxed) &&
       at1_geometry::world_submit.load(std::memory_order_acquire) && range(c.r[29].w[0]-352u,352))
        st64(c.r[29].w[0]-352u+216u,0);
}
inline bool active(const Cpu &c) noexcept {
    const auto stack=c.r[29].w[0];
    return !g_watch_on && !enabled.load(std::memory_order_relaxed) && c.r[30].w[0]==context &&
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
    auto &draw=instances[owner.slot][owner.ordinal].draw;
    const auto image=c.r[18].w[0];
    const auto descriptor=std::uint64_t{0xadeae0}+std::uint64_t(image)*320;
    if(descriptor>kRamSize-320u)throw std::runtime_error("World actor texture descriptor is invalid");
    draw.tex0=load<std::uint64_t>(PS2_RAM+descriptor+32);
    draw.image_source=at1_texture_manager::image_source(static_cast<unsigned>(descriptor));
    draw.palette_source=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),*draw.tex0);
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
struct Part {
    std::array<scene_source::WorldVertex,4> source{};
    std::shared_ptr<const scene_source::WorldGeometry> mesh;
};
struct Actor {
    unsigned address{};
    std::uint64_t lifetime{};
    std::array<Part,actor_scene::max_parts> parts{};
};
inline std::array<Actor,slots> actors{};
inline std::uint32_t battle{};
inline std::uint64_t epoch{},serial{};
inline void reset() noexcept { for(auto &actor:actors) actor={};battle=0; }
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
    if(!frame_number || g_watch_on || !at1_geometry::world_submit.load(std::memory_order_acquire))return false;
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
    if(rectangle) {
        if(ld64(0xa76e28)!=0x60ab400000008001ull || !ld32(context+1156) ||
           ld32(sp+128)>=ld32(sp+144) || ld32(sp+132)>=ld32(sp+148))return false;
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
           ld32(sp+136+16*i)>0xffffffu || (ld32(sp+140+16*i)&0x8000u))return false;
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
    const auto emit=at1_geometry::world_submit.load(std::memory_order_acquire);
    const auto image=cpu.r[18].w[0];
    const auto descriptor=std::uint64_t(0xadeae0)+std::uint64_t(image)*320;
    if(g_watch_on || !actor || !emit || !frame_number ||
       ordinal>=actor_scene::max_parts || descriptor>kRamSize-320u ||
       !range(context,kContextBytes) || !field_camera::span(part,28))return false;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    scene_source::Matrix projection;
    std::memcpy(projection.data(),PS2_RAM+context+144,64);
    const auto *camera=field_camera::hold_matrices(context|0x20000000u,identity,projection);
    if(!camera)return false;
    const auto root=ld32(0x863dd0);
    const auto generation=scene_source::world_epoch.load(std::memory_order_acquire);
    if(battle!=root || epoch!=generation) {reset();battle=root;epoch=generation;}
    auto &slot=actors[(actor-root-first)/stride];
    if(!slot.lifetime) {slot.address=actor;slot.lifetime=++serial;}
    auto &record=slot.parts[ordinal];
    const auto flags=ld32(part+20),actor_flags=ld32(cpu.r[20].w[0]+148);
    const auto interval=[](unsigned start,unsigned extent,bool flipped) {
        // PACKED UV keeps 14 fixed-point bits, including four fractional bits.
        const auto texel=[](unsigned x) {return float(x&1023u);};
        return flipped ? std::array{texel(start+extent+255),texel(start+256)} :
                         std::array{texel(start),texel(start+extent)};
    };
    const auto u=interval(ld16(part),cpu.r[22].w[0],bool(flags&1u)!=(!rotated && bool(actor_flags&2u)));
    const auto v=interval(ld16(part+2),cpu.r[23].w[0],bool(flags&2u)!=(!rotated && bool(actor_flags&4u)));
    std::array<scene_source::WorldVertex,4> vertices{};
    for(unsigned i=0;i<vertices_count;++i) {
        std::memcpy(vertices[i].local.data(),PS2_RAM+sp+64+16*i,16);
        vertices[i].uv={u[i&1u],v[rectangle ? i : i>>1u]};
        vertices[i].rgba=0x80808080u;
    }
    if(!record.mesh || record.mesh->count!=vertices_count || record.source!=vertices) {
        auto mesh=std::make_shared<scene_source::WorldGeometry>();
        mesh->count=vertices_count;
        mesh->topology=rectangle ? scene_source::WorldTopology::rectangle : scene_source::WorldTopology::strip;
        mesh->revision=at1_geometry::world_resources.next_revision();
        std::ranges::copy(vertices,mesh->vertices.begin());
        record={vertices,std::move(mesh)};
    }
    scene_source::WorldDraw draw;
    draw.resource=draw.instance=(std::uint64_t(resource_tag+ordinal)<<32)|actor;
    draw.lifetime=slot.lifetime;draw.frame=frame_number();draw.geometry=record.mesh;
    draw.source.version=scene_source::qmap_version;
    draw.source.kind=rectangle ? scene_source::qmap_rectangle : scene_source::actor_strip;
    draw.source.camera=*camera;
    std::memcpy(draw.source.billboard.data(),PS2_RAM+sp,48);
    std::memcpy(draw.source.anchor.data(),PS2_RAM+sp+48,16);
    const auto color=ld32(cpu.r[20].w[0]+116);
    draw.tint=(color&0xffffffu)|((((color>>24)*(128u-((flags&1023u)>>3)))/128u)<<24);
    draw.prim=rectangle ? 0x156u : 0x154u;
    draw.tex0=ld64(static_cast<unsigned>(descriptor+32));
    draw.image_source=at1_texture_manager::image_source(static_cast<unsigned>(descriptor));
    draw.palette_source=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),*draw.tex0);
    const auto writer=cpu.r[16].w[0];
    // Publication owns the complete shape and its explicit resource values.
    if(!emit(cpu,writer,draw))return false;
    set32(cpu.r[14],ordinal);set32(cpu.r[12],0);
    return true;
}

} // namespace battle_body

inline void reset_actor_scene() noexcept {
    battle_body::reset();
    actor_scene::pending={};actor_scene::checked_epoch=0;actor_scene::code_valid=false;
    actor_scene::slot_witness={};actor_scene::slot_owners={};
    for(auto &actor:actor_scene::instances)for(auto &part:actor)part={};
}
inline void begin(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed))return;
    if(active){++stats.interrupted;active=false;}
    ++stats.begun;
    if(g_watch_on || !range(c.r[29].w[0]-16u,16) || !source_matches()) {++stats.rejected;return;}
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
    if(g_watch_on || observation_epoch!=pending_epoch || c.r[29].w[0]!=pending_sp-16u ||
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
