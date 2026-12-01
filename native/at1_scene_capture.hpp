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
#include "at1_scene_provenance.hpp"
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
constexpr unsigned kSpritePackets=256;
struct SpritePacket {
    std::uint32_t actor_slot{}, actor_address{}, component_address{}, component_index{}, scratch_offset{};
    // Value ownership only. These addresses are provenance, never replay pointers.
    std::array<std::uint8_t,112> packet{};
    std::array<std::uint8_t,32> local_vertices{}, projected_vertices{};
    std::array<std::uint8_t,64> transform{};
    // Source-bound inputs read by actor projection at 0x1b50f0.
    std::array<std::uint8_t,128> view_projection{}; // context+80,+144
    std::array<std::uint8_t,48> model_basis{}; // context+336, excluding position
    std::array<std::uint8_t,16> projected_origin{}; // context+384
};
struct Frame {
    std::uint64_t transaction{}, source_frame{};
    // EE-copied lifecycle witnesses, never read scratch state on render thread.
    std::uint64_t scratch_epoch{}, serial_floor{};
    std::array<Actor, kActors> actors{};
    std::array<std::uint8_t, kContextBytes> context_before{}, context_after{};
    std::array<std::uint8_t,16> origin_before{}, origin_after{};
    std::array<SpritePacket,kSpritePackets> sprites{};
    unsigned sprite_count{}, sprite_rejected{};
    bool sprite_overflow{};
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
inline std::uint64_t pending_epoch{};
inline bool active{}, have_retained{}, have_previous{};
struct SpritePending { unsigned stack{}, actor{}, component{}, index{}, packet{}, context{}; bool active{}; };
inline SpritePending sprite_pending;

inline std::mutex report_mutex;
inline void configure_battle_hse() noexcept;
inline void retire_battle_hse() noexcept;
inline void reset_battle_hse();
inline void reset_actor_scene() noexcept;
inline void configure(bool on, std::uint64_t (*number)() = nullptr) {
    // Host startup/shutdown only: never reconfigure beneath a running EE.
    enabled.store(on);
    at1_scene_provenance::configure(on);
    // The ordinary actor author also needs same-value registry writes. It is
    // independent of the opt-in diagnostic capture and its large snapshots.
    scene_registry_revision::configure(on || number);
    frame_number = number;
    reset_actor_scene();
    active = have_retained = have_previous = false;
    pending = {}; retained = {}; previous = {}; stats = {};sprite_pending={};
    configure_battle_hse();
}
// Same EE owner as scratch/DMAC invalidation. Keep the diagnostic counts,
// but never use endpoints (or a half-built sprite) across guest replacement.
inline void retire_for_guest_reset(bool reset_world=true) {
    at1_scene_provenance::invalidate();
    if(reset_world) {
        reset_actor_scene();
        scene_registry_revision::configure(enabled.load(std::memory_order_relaxed) || frame_number);
    }
    if(!enabled.load(std::memory_order_relaxed))return;
    reset_battle_hse();
    std::lock_guard lock(report_mutex);
    if(active)++stats.interrupted;
    active=have_retained=have_previous=false;
    sprite_pending={};
    pending_sp=pending_ra=0;
    pending_epoch=0;
}
inline bool range(unsigned address, unsigned size) {
    return address >= 0x100000 && address <= kRamSize-size && !(address & 15);
}
// 1b5034 calls the 16-byte 127a88 wrapper. The 352-byte projected
// writer saves the wrapper return, not the return of the actor call.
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
    if(const auto retire=at1_geometry::world_material.load(std::memory_order_acquire)) {
        const auto &source=instances[owner.slot][owner.ordinal].parameters;
        const auto flags=load<unsigned>(source.part.data()+20);
        const auto angle=(int(load<std::uint16_t>(source.part.data()+16))+source.rotation)%4096;
        const bool rotated=angle!=0 && angle!=4095;
        const bool flip_x=bool(flags&1)!=(!rotated && bool(source.flags&2));
        const bool flip_y=bool(flags&2)!=(!rotated && bool(source.flags&4));
        const auto u=static_cast<unsigned>((draw.uv_transform[2]+draw.uv_transform[0])*16.f)+(flip_x ? 4096u : 0u);
        const auto v=static_cast<unsigned>((draw.uv_transform[3]+draw.uv_transform[1])*16.f)+(flip_y ? 4096u : 0u);
        scene_source::MaterialTail tail;
        tail.mask=scene_source::material_prim|scene_source::material_rgbaq|scene_source::material_uv;
        tail.prim=draw.prim;tail.rgbaq=draw.tint|(std::uint64_t{0x3f800000}<<32);
        tail.uv=(u&0x3fffu)|(std::uint64_t(v&0x3fffu)<<16);
        if(!retire(c,c.r[16].w[0],tail))throw std::runtime_error("World actor material retirement failed");
    }
    st64(owner.stack+216,0);
    set32(c.r[14],owner.ordinal);
}
inline bool flush(Cpu &c,unsigned depth) {
    restore(c);
    const auto writer=c.r[16].w[0];
    // Texture and palette callbacks precede this seam. Flush only their
    // pending commands before the direct ordered scene reference.
    if(load<unsigned>(PS2_RAM+writer)!=load<unsigned>(PS2_RAM+writer+4)) {
        c.r[4].d[0]=c.r[16].d[0];set32(c.r[31],0x127efcu);c.pc=0x10694cu;
        if(depth<kMaxDepth)dispatch(c,0,depth+1);
        if(c.pc!=0x127efcu)return false;
    }
    submit(c);return true;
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
    if(!frame_number || g_watch_on || !at1_geometry::world_submit.load(std::memory_order_acquire) ||
       !at1_geometry::world_material.load(std::memory_order_acquire))return false;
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
    const auto material=at1_geometry::world_material.load(std::memory_order_acquire);
    const auto image=cpu.r[18].w[0];
    const auto descriptor=std::uint64_t(0xadeae0)+std::uint64_t(image)*320;
    if(g_watch_on || !actor || !emit || !material || !frame_number ||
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
    // An unfinished PATH3 transfer can still refuse this draw after the
    // source flush. Refusal publishes nothing, so preserve the original writer.
    if(!emit(cpu,writer,draw))return false;
    scene_source::MaterialTail tail;
    tail.mask=scene_source::material_prim|scene_source::material_rgbaq|scene_source::material_uv;
    tail.prim=draw.prim;tail.rgbaq=draw.tint|(std::uint64_t(fp::kOne)<<32);
    tail.uv=(unsigned(u[1]*16)&0x3fffu)|(std::uint64_t(unsigned(v[1]*16)&0x3fffu)<<16);
    // The accepted draw and its tail share an EE turn and the same ordered
    // queue boundary. Once committed, never run the packet writer as well.
    if(!material(cpu,writer,tail))throw std::runtime_error("Battle body material publication failed");
    set32(cpu.r[14],ordinal);set32(cpu.r[12],0);
    return true;
}

enum class Flush { empty, completed, yielded };

inline Flush flush(Cpu &cpu,unsigned depth,unsigned continuation) {
    const auto writer=cpu.r[16].w[0];
    if(!ld32(writer+48) || ld32(writer)==ld32(writer+4))return Flush::empty;
    cpu.r[4].d[0]=cpu.r[16].d[0];
    set32(cpu.r[31],continuation);cpu.pc=0x10694cu;
    if(depth<kMaxDepth)dispatch(cpu,0,depth+1);
    return cpu.pc==continuation ? Flush::completed : Flush::yielded;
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
    pending={};sprite_pending={};pending.transaction=stats.begun;
    pending.source_frame=frame_number?frame_number():0;
    pending_epoch=scratch_revision::snapshot80(0).epoch;
    pending.scratch_epoch=pending_epoch;
    pending.serial_floor=at1_scene_provenance::minimum_serial.load();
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
// Only the packed two-vertex sprite arm. No consumer attribution is inferred.
inline void sprite_begin(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed)||!active)return;
    if(sprite_pending.active)++pending.sprite_rejected;
    sprite_pending={};
    const unsigned sp=c.r[29].w[0], ptr=c.r[13].w[0], actor=c.r[20].w[0]-64u;
    if(g_watch_on||!pending_epoch||scratch_revision::snapshot80(0).epoch!=pending_epoch||!field_sprite_caller(sp)||
       c.r[30].w[0]!=0xd01850||!range(actor,kActorBytes)||
       ptr<0x70000000u||ptr>0x70004000u-112u||(ptr&15)||
       (ptr&8191u)>8192-112||!source_matches()) {++pending.sprite_rejected;return;}
    bool found=false;for(const auto &a:pending.actors)found|=a.source_address==actor;
    if(!found){++pending.sprite_rejected;return;}
    sprite_pending={sp,actor,c.r[19].w[0],load<unsigned>(PS2_RAM+sp+208),ptr,c.r[30].w[0],true};
}
inline void sprite_end(const Cpu &c) {
    actor_scene::finish_part(c);
    if(!enabled.load(std::memory_order_relaxed)||!active||!sprite_pending.active)return;
    const auto owner=sprite_pending;sprite_pending={};
    if(g_watch_on||scratch_revision::snapshot80(0).epoch!=pending_epoch||c.r[29].w[0]!=owner.stack||c.r[20].w[0]!=owner.actor+64||
       c.r[30].w[0]!=owner.context||c.r[19].w[0]!=owner.component||c.r[12].w[0]!=owner.packet||
       !field_sprite_caller(owner.stack)||
       load<unsigned>(PS2_RAM+owner.stack+208)!=owner.index||
       (frame_number&&frame_number()!=pending.source_frame)||!source_matches()) {++pending.sprite_rejected;return;}
    const auto *packet=scratch_bytes(owner.packet-kScratchpadBase,112);
    if(load<std::uint64_t>(packet)!=0x60ab400000008001ull||
       load<std::uint64_t>(packet+8)!=0xffffffffff535316ull) {++pending.sprite_rejected;return;}
    unsigned slot=0;for(;slot<kActors;++slot)if(pending.actors[slot].source_address==owner.actor)break;
    if(slot==kActors||load<unsigned>(PS2_RAM+0xd11e20+slot*4)!=owner.actor){++pending.sprite_rejected;return;}
    if(pending.sprite_count==kSpritePackets){pending.sprite_overflow=true;return;}
    auto &out=pending.sprites[pending.sprite_count++];
    out.actor_slot=slot;out.actor_address=owner.actor;out.component_address=owner.component;
    out.component_index=owner.index;out.scratch_offset=owner.packet-0x70000000u;
    std::memcpy(out.packet.data(),packet,112);
    std::memcpy(out.local_vertices.data(),PS2_RAM+owner.stack+64,32);
    std::memcpy(out.projected_vertices.data(),PS2_RAM+owner.stack+128,32);
    std::memcpy(out.transform.data(),PS2_RAM+owner.context+208,64);
    std::memcpy(out.view_projection.data(),PS2_RAM+owner.context+80,128);
    std::memcpy(out.model_basis.data(),PS2_RAM+owner.context+336,48);
    std::memcpy(out.projected_origin.data(),PS2_RAM+owner.context+384,16);
    at1_scene_provenance::stage(out.scratch_offset,out.packet,{pending.transaction,pending.source_frame,slot,owner.actor,owner.component,owner.index});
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
        a.scratch_epoch && a.scratch_epoch==b.scratch_epoch &&
        a.serial_floor && a.serial_floor==b.serial_floor &&
        a.serial_floor==at1_scene_provenance::minimum_serial.load();
}
inline bool latest_pair(Pair &out) {
    std::lock_guard lock(report_mutex);
    if(!have_previous||!have_retained||!consecutive(previous,retained))return false;
    out={previous,retained};return true;
}
inline void end(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed)||!active)return;
    active=false;
    if(sprite_pending.active){++pending.sprite_rejected;sprite_pending={};}
    if(g_watch_on || scratch_revision::snapshot80(0).epoch!=pending_epoch || c.r[29].w[0]!=pending_sp-16u ||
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
// Separate retail battle producer. This is an EE-thread-only observer, not a
// claim for the 112-byte world sprite join.
struct BattleHsePacket {
    std::uint64_t source_frame{};
    unsigned battle{}, actor{}, actor_id{}, side{}, resource{}, cel{},
        ordinal{}, part_count{}, part{}, writer_pc{}, scratch_offset{};
    std::array<std::uint8_t,176> packet{};
    std::array<std::uint8_t,64> projected{};
    // Optional handoff to the EE-side DMA observer. Never consult live
    // scratch revisions on the render thread; matching still is not DMA proof.
    std::array<scratch_revision::Snapshot,3> completed_writes{};
    bool scratch_unchanged() const noexcept {
        for(const auto &s:completed_writes)if(!scratch_revision::matches(s))return false;
        return true;
    }
};

class BattleHsePacketObserver {
    static constexpr unsigned kWriter=0xade9c0, kBattleRoot=0x863dd0,
        kFirstActor=0xdfee0, kActorStride=35904, kSprite=28080;
    unsigned battle_{}, actor_{}, id_{}, side_{}, context_{}, stack_{};
    std::uint64_t frame_{};
    bool renderer_{};
    struct Pending {
        unsigned pc{}, packet{}, part{}, ordinal{}, count{}, resource{}, cel{}, z_override{};
        std::array<scratch_revision::Snapshot,3> writes{}; // qwords 0..4,5..9,6..10
    } pending_;

    static bool ram(unsigned at, unsigned n, unsigned align=4) noexcept {
        return at>=0x100000 && at<=kRamSize-n && !(at&(align-1));
    }
    static unsigned word(unsigned at) noexcept {return load<std::uint32_t>(PS2_RAM+at);}
    static bool code_matches() noexcept {
        // FNV detects live drift; the AOT owner authenticates the complete ELF/units.
        constexpr unsigned spans[][3]={
            {0x12fe80,0x1c,0x8b9dda4e}, {0x1d573c,0x2ac,0xf99d22c6},
            {0x1db800,0x158,0x6b1563a8}, {0x127a88,0x578,0x2ea0c9c4},
            {0x128000,0x7d8,0x2ddab0f3}, {0x128f2c,0x110,0x45e4394c},
        };
        for(const auto &s:spans){
            unsigned h=2166136261u;
            for(unsigned i=0;i<s[1];++i) h=(h^PS2_RAM[s[0]+i])*16777619u;
            if(h!=s[2])return false;
        }
        return true;
    }
    bool owns(std::uint64_t frame) const noexcept {
        return actor_ && !g_watch_on && frame==frame_ && word(kBattleRoot)==battle_ &&
            word(actor_+36)==id_ && word(actor_+32)==side_ &&
            PS2_RAM[actor_+8] && PS2_RAM[actor_+35817] && word(context_)==kWriter;
    }
    bool sprite_stack(const Cpu &c) const noexcept {
        const auto sp=c.r[29].w[0];
        return sp==stack_-496 && c.r[20].w[0]==actor_+kSprite && c.r[16].w[0]==kWriter &&
            load<std::uint64_t>(PS2_RAM+sp+296)==0x127ab0 &&
            load<std::uint64_t>(PS2_RAM+sp+352)==0x1db93c &&
            load<std::uint64_t>(PS2_RAM+sp+384)==0x1d582c &&
            load<std::uint64_t>(PS2_RAM+sp+472)==0x12fe90;
    }
    static bool written_exactly(const Pending &p,
        std::array<scratch_revision::Snapshot,3> &completed) noexcept {
        // Both arms execute the same per-qword writes through the shared tail.
        // Unwritten packed lanes are not inferred to be zero.
        const unsigned xyz=1u+unsigned(p.z_override!=0);
        const unsigned deltas[]={2,1,4,2,xyz,2,xyz,2,xyz,2,xyz};
        constexpr unsigned first[]={0,5,6};
        for(unsigned i=0;i<p.writes.size();++i){
            const auto &before=p.writes[i];
            const auto after=scratch_revision::snapshot80(before.offset);
            completed[i]=after;
            if(!before.epoch || after.epoch!=before.epoch)return false;
            for(unsigned q=0;q<5;++q){
                const auto a=before.revisions[q], b=after.revisions[q];
                if(b<a || b-a!=deltas[first[i]+q])return false;
            }
        }
        return true;
    }
public:
    // AOT EE owner only. The thunk return retires the in-flight writer, not
    // packets already completed and waiting for their normal DMA flush.
    void clear() noexcept {*this={};}

    // PRE 1d573c; new actor entry invalidates the previous invocation.
    bool actor_enter(const Cpu &c,std::uint64_t frame) noexcept {
        clear();
        const auto actor=c.r[5].w[0], sp=c.r[29].w[0], ctx=c.r[4].w[0];
        if(g_watch_on || c.r[31].d[0]!=0x12fe90 || sp<496 || !ram(sp-496,496,16) ||
           !ram(ctx,1184,16) || word(ctx)!=kWriter)return false;
        const auto b=word(kBattleRoot);
        if(!ram(b,kFirstActor+23*kActorStride,16) || actor<b+kFirstActor)return false;
        const auto off=actor-(b+kFirstActor);
        if(off%kActorStride || off/kActorStride>=23 || !code_matches())return false;
        battle_=b; actor_=actor; id_=word(actor+36); side_=word(actor+32);
        context_=ctx; stack_=sp; frame_=frame;
        if(owns(frame))return true;
        clear();return false;
    }

    // PRE 1db800, only the renderer called by this actor invocation.
    bool renderer_enter(const Cpu &c,std::uint64_t frame) noexcept {
        if(renderer_ || !owns(frame) || c.r[31].d[0]!=0x1d582c || c.r[29].w[0]!=stack_-96 ||
           c.r[4].w[0]!=context_ || c.r[5].w[0]!=actor_+kSprite-16){clear();return false;}
        renderer_=true;return true;
    }

    // PRE 12820c / 1285c0: both calculate the new cursor from r13, not r12.
    bool reserve(const Cpu &c,std::uint64_t frame,unsigned pc) noexcept {
        if(pending_.pc || !renderer_ || !owns(frame) || !sprite_stack(c) ||
           (pc!=0x12820c && pc!=0x1285c0)){clear();return false;}
        const auto sp=c.r[29].w[0], packet=c.r[13].w[0], part=c.r[19].w[0];
        const auto ordinal=word(sp+208), count=word(sp+196);
        if(packet<kScratchpadBase || !ram(part,28) || ordinal>=count || count>255 ||
           word(kWriter)!=packet)return false;
        const auto offset=packet-kScratchpadBase;
        if((offset&15) || offset>=kScratchpadSize || offset%8192>8192-176)return false;
        const auto resource=word(actor_+kSprite+8);
        if(!ram(resource,20))return false;
        pending_={pc,packet,part,ordinal,count,resource,load<std::uint16_t>(PS2_RAM+actor_+kSprite+126),word(sp+192),
            {scratch_revision::snapshot80(offset),scratch_revision::snapshot80(offset+80),
             scratch_revision::snapshot80(offset+96)}};
        return true;
    }

    // PRE 128728: culls also reach this label; only an exact reservation can
    // complete. One value per successful tail, no allocation or replay handle.
    bool finish(const Cpu &c,std::uint64_t frame,BattleHsePacket &out) noexcept {
        const auto p=pending_;pending_={};
        if(!p.pc)return false;
        if(!owns(frame) || !sprite_stack(c)){clear();return false;}
        const auto sp=c.r[29].w[0];
        if(c.r[12].w[0]!=p.packet || c.r[19].w[0]!=p.part || word(sp+208)!=p.ordinal || word(sp+196)!=p.count ||
           word(sp+192)!=p.z_override || word(actor_+kSprite+8)!=p.resource ||
           load<std::uint16_t>(PS2_RAM+actor_+kSprite+126)!=p.cel || word(kWriter)!=p.packet+176)return false;
        const auto offset=p.packet-kScratchpadBase;
        const auto *bytes=scratch_bytes(offset,176);
        const auto alpha=load<std::uint32_t>(bytes+44);
        if(load<std::uint64_t>(bytes)!=0xa0aa400000008001ull ||
           load<std::uint64_t>(bytes+8)!=0xffffff5353535316ull || !alpha || alpha>255)return false;
        BattleHsePacket value{frame_,battle_,actor_,id_,side_,p.resource,p.cel,p.ordinal,p.count,p.part,p.pc,offset};
        if(!written_exactly(p,value.completed_writes))return false;
        std::memcpy(value.projected.data(),PS2_RAM+sp+128,value.projected.size());
        for(unsigned i=0;i<4;++i){
            const auto *projected=value.projected.data()+16*i;
            const auto *xyz=bytes+64+32*i;
            if(std::memcmp(xyz,projected,8) || std::memcmp(xyz+12,projected+12,4) ||
               load<std::uint32_t>(xyz+8)!=(p.z_override?p.z_override:load<std::uint32_t>(projected+8)))return false;
        }
        std::memcpy(value.packet.data(),bytes,value.packet.size());
        out=value;return true;
    }
};

// Independent bounded EE journal. A CPU packet gets DMA provenance only at
// the ordered channel-2 handoff. A matching GIF kick can own a separate
// triangle raster observation; it never becomes a sprite replay claim.
// A range rides only the byte stream that was sealed by the original DMA.
// `at` is rebased by PATH3; the source identity never changes. No guest or
// journal pointer crosses a queue. Both the wire and report have fixed bounds.
namespace hse_gif {
constexpr unsigned kQwords=11, kBytes=kQwords*16, kBank=8192;
constexpr unsigned kMaxClaims=64, kRecent=256;
static_assert(kBank/kBytes<=kMaxClaims);
constexpr std::uint64_t kTag=0xa0aa400000008001ull, kRegs=0xffffff5353535316ull;
struct Claim {
    std::uint64_t epoch, packet_id, dma_sequence;
    std::uint32_t address, qwc, offset, at;
    bool operator==(const Claim &) const=default;
};
static_assert(std::is_trivially_copyable_v<Claim> && sizeof(Claim)==40);
inline std::atomic<std::uint64_t> epoch{1};
inline bool current(const Claim &c) {return c.epoch==epoch.load(std::memory_order_acquire);}
inline bool contains(const Claim &c, std::size_t begin, std::size_t size) {
    return c.at>=begin && c.at-begin<=size && kBytes<=size-(c.at-begin);
}
inline bool valid(const Claim &c) {
    return c.packet_id && c.dma_sequence && (c.address==0x80000000u || c.address==0x80002000u) &&
        c.qwc>=kQwords && c.qwc<=kBank/16 && ((c.offset|c.at)&15)==0 && c.offset<=c.qwc*16-kBytes;
}
struct Kick {
    unsigned xyz2_ordinal; // 1-based among the four real XYZ2 descriptors, not receipt append order
    std::uint64_t tex0;
    // x/y/z, u/v, packed rgba and raw float bits q/s/t, fog; no resource handles.
    std::array<std::array<std::uint32_t,10>,3> vertices;
};
struct Result {
    std::array<Kick,2> kicks{};
    unsigned count{};
    bool complete{};
};
constexpr unsigned kShapeWords=28, kSetupWords=40, kParamWords=64;
enum class RasterStage : std::uint8_t {
    none, refused, culled, hw_only, appended, prepared, submitted, completed, failed, unobserved, stale
};
struct Raster {
    RasterStage stage{};
    // Only populated after checking the final relocated compute command.
    std::uint64_t submission{};
    unsigned command{}, param{}, word{}, batch_first{}, batch_count{}, x{}, y{};
    std::array<std::uint32_t,kShapeWords> shape{};
    std::array<std::uint32_t,kSetupWords> setup{};
    std::array<std::uint32_t,kParamWords> params{};
};
struct Slot { Claim sealed{}; Result result{}; std::array<Raster,2> raster{}; };
inline std::mutex mutex;
inline std::array<Slot,kRecent> slots;
inline Slot &slot(std::uint64_t id) {return slots[(id-1)%kRecent];}
inline void reset(bool clear) {
    std::lock_guard lock(mutex);
    epoch.fetch_add(1,std::memory_order_release);
    if(clear) slots={};
    else for(auto &s:slots)for(auto &r:s.raster)
        if(r.stage==RasterStage::appended || r.stage==RasterStage::prepared || r.stage==RasterStage::submitted)
            r.stage=RasterStage::stale;
}
inline void seal(const Claim &claim) {
    std::lock_guard lock(mutex);
    slot(claim.packet_id)={claim,{}};
}
struct RasterKey { Claim sealed; unsigned endpoint; };
inline Raster *raster_slot(const RasterKey &key) { // under mutex
    if(key.endpoint<3 || key.endpoint>4 || !key.sealed.packet_id || !current(key.sealed))return nullptr;
    auto &s=slot(key.sealed.packet_id);
    return s.sealed==key.sealed ? &s.raster[key.endpoint-3] : nullptr;
}
// Install only around the actual GS-to-GPU call. Nested or unrelated draws
// cannot take this key.
struct RasterScope;
inline thread_local RasterScope *raster_scope;
struct RasterScope {
    RasterKey key;
    const void *state, *vertices;
    RasterScope *const previous;
    bool taken{};
    RasterScope(Claim claim,unsigned endpoint,const void *s,const void *v)
        :key{claim,endpoint},state(s),vertices(v),previous(raster_scope) {
        key.sealed.at=key.sealed.offset;
        raster_scope=previous?nullptr:this;
    }
    ~RasterScope(){raster_scope=previous;}
    RasterScope(const RasterScope &)=delete;
};
inline const RasterKey *take_raster(const void *state,const void *vertices,int count) {
    auto *s=raster_scope;
    if(!s || s->taken || count!=3 || s->state!=state || s->vertices!=vertices)return nullptr;
    s->taken=true;
    std::lock_guard lock(mutex);
    if(auto *r=raster_slot(s->key);r && r->stage==RasterStage::none){r->stage=RasterStage::refused;return &s->key;}
    return nullptr;
}
inline void raster_decline(const RasterKey *key,RasterStage stage) {
    if(!key)return;
    std::lock_guard lock(mutex);
    if(auto *r=raster_slot(*key);r && r->stage==RasterStage::refused)r->stage=stage;
}

// Render-owner worklist. An open batch can survive unrelated submissions.
struct RasterPending {
    RasterKey key;
    std::uint64_t owner;
    std::size_t word, first;
    unsigned count, command, param, setup_count;
    bool bound, rejected;
};
inline thread_local std::array<RasterPending,kRecent*2> raster_pending;
inline thread_local unsigned raster_count;
inline void raster_append(const RasterKey &key,std::uint64_t owner,std::size_t word,unsigned kind) {
    if(!owner || kind!=0)return;
    std::lock_guard lock(mutex);
    auto *r=raster_slot(key);
    if(!r || r->stage!=RasterStage::refused)return;
    unsigned keep=0;
    bool duplicate=false;
    for(unsigned i=0;i<raster_count;++i){
        auto p=raster_pending[i];
        if(!raster_slot(p.key))continue;
        if(p.owner==owner && p.word==word)p.rejected=duplicate=true;
        raster_pending[keep++]=p;
    }
    raster_count=keep;
    if(raster_count==raster_pending.size())return;
    raster_pending[raster_count++]={key,owner,word,0,0,0,0,0,false,duplicate};
    r->stage=RasterStage::appended;
}
inline void raster_batch(std::uint64_t owner,std::size_t first,unsigned count,unsigned command,unsigned param,
                         unsigned setups,bool rewritten) {
    for(unsigned i=0;i<raster_count;++i){
        auto &p=raster_pending[i];
        if(p.owner!=owner || p.word<first || (p.word-first)%kShapeWords || (p.word-first)/kShapeWords>=count)continue;
        if(p.bound || rewritten)p.rejected=true;
        p.first=first;p.count=count;p.command=command;p.param=param;p.setup_count=setups;p.bound=true;
    }
}
inline void raster_discard_open(std::uint64_t owner,std::size_t first) {
    if(!raster_count)return;
    std::lock_guard lock(mutex);
    unsigned keep=0;
    for(unsigned i=0;i<raster_count;++i){
        const auto &p=raster_pending[i];
        if(p.owner==owner && !p.bound && p.word>=first){
            if(auto *r=raster_slot(p.key))r->stage=RasterStage::refused;
        } else raster_pending[keep++]=p;
    }
    raster_count=keep;
}
template<class Commands,class Params,class IsRaster>
inline bool raster_prepare(std::uint64_t owner,const Commands &commands,const Params &params,
                           std::span<const std::uint32_t> arena,std::span<const std::uint32_t> shapes,
                           std::size_t open_words,IsRaster is_raster,bool skip) {
    if(!raster_count)return false;
    std::lock_guard lock(mutex);
    bool prepared=false;
    unsigned keep=0;
    for(unsigned i=0;i<raster_count;++i){
        auto p=raster_pending[i];
        auto *r=raster_slot(p.key);
        if(!r || r->stage!=RasterStage::appended)continue;
        if(p.owner==owner && !p.bound && !p.rejected && p.word>=shapes.size() && p.word-shapes.size()<open_words){
            // Exactly the same move as Shapes::restart (also for post writes).
            p.word-=shapes.size();++p.owner;raster_pending[keep++]=p;continue;
        }
        r->stage=RasterStage::refused;
        if(skip || p.owner!=owner || !p.bound || p.rejected || p.command>=commands.size() || p.param>=params.size() ||
           p.first>shapes.size() || p.count>(shapes.size()-p.first)/kShapeWords || p.word<p.first ||
           (p.word-p.first)%kShapeWords || (p.word-p.first)/kShapeWords>=p.count)continue;
        const auto &cmd=commands[p.command];const auto &w=params[p.param];
        if(!is_raster(cmd) || cmd.param!=p.param || w.size()!=kParamWords || !w[3] ||
           cmd.x!=std::min(w[3],1024u) || cmd.y!=(std::uint64_t(w[3])+1023)/1024 ||
           std::uint64_t(w[1])!=arena.size()+p.first || w[2]>arena.size() ||
           p.setup_count>(arena.size()-w[2])/kSetupWords || w[10]!=~0u ||
           arena.size()+p.word>std::numeric_limits<unsigned>::max())continue;
        const auto shape=shapes.subspan(p.word,kShapeWords);
        if((shape[1]&0xffu)!=0 || shape[0]>=p.setup_count)continue;
        const auto setup=arena.subspan(w[2]+std::size_t(shape[0])*kSetupWords,kSetupWords);
        r->submission=owner;r->word=unsigned(arena.size()+p.word);r->batch_first=w[1];r->batch_count=p.count;
        r->command=p.command;r->param=p.param;r->x=cmd.x;r->y=cmd.y;
        std::copy(shape.begin(),shape.end(),r->shape.begin());
        std::copy(setup.begin(),setup.end(),r->setup.begin());
        std::copy(w.begin(),w.end(),r->params.begin());
        r->stage=RasterStage::prepared;prepared=true;
    }
    raster_count=keep;
    return prepared;
}
inline bool raster_submit_status(std::uint64_t owner,RasterStage from,RasterStage to) {
    std::lock_guard lock(mutex);
    bool matched=false;
    for(auto &s:slots)if(current(s.sealed))for(auto &r:s.raster)
        if(r.submission==owner && r.stage==from){r.stage=to;matched=true;}
    return matched;
}
inline void report_raster(std::FILE *file,const Raster &r) {
    if(r.stage==RasterStage::none){std::fputs("null",file);return;}
    constexpr const char *names[]={"none","refused","culled","hw_only","appended","prepared","submitted",
                                   "completed","failed","completion_unobserved","stale"};
    std::fprintf(file,"{\"status\":\"%s\",\"queue_completion_proven\":%s,\"present_proven\":false,\"command\":",
                 names[unsigned(r.stage)],r.stage==RasterStage::completed?"true":"false");
    if(!r.submission){std::fputs("null}",file);return;}
    std::fprintf(file,"{\"submission\":%llu,\"index\":%u,\"param\":%u,\"shape_word\":%u,\"batch_first_word\":%u,"
                      "\"batch_count\":%u,\"groups_x\":%u,\"groups_y\":%u,\"kind\":0,\"depth\":\"%s\"",
                 (unsigned long long)r.submission,r.command,r.param,r.word,r.batch_first,r.batch_count,r.x,r.y,
                 !(r.setup[0]&512u)?"disabled":((r.setup[7]>>8)&3u)==0?"never":((r.setup[7]>>8)&3u)==1?"always":"tested");
    const auto words=[&](const char *name,const auto &a){
        std::fprintf(file,",\"%s\":[",name);
        for(unsigned i=0;i<a.size();++i)std::fprintf(file,"%s%u",i?",":"",a[i]);
        std::fputs("]",file);
    };
    words("shape_words",r.shape);words("setup_words",r.setup);words("param_words",r.params);
    std::fputs("}}",file);
}
inline void report(std::FILE *file,const Claim &source) {
    std::lock_guard lock(mutex);
    const auto &s=slot(source.packet_id);
    if(s.sealed!=source || !s.result.complete){std::fputs("null",file);return;}
    std::fprintf(file,"{\"epoch\":%llu,\"packet_id\":%llu,\"prim\":4,\"kicks\":[",
                 (unsigned long long)source.epoch,(unsigned long long)source.packet_id);
    for(unsigned i=0;i<s.result.count;++i){
        const auto &k=s.result.kicks[i];
        std::fprintf(file,"%s{\"xyz2_ordinal\":%u,\"tex0\":%llu,\"vertices\":[",i?",":"",k.xyz2_ordinal,(unsigned long long)k.tex0);
        for(unsigned j=0;j<k.vertices.size();++j){
            std::fputs(j?",[":"[",file);
            for(unsigned w=0;w<k.vertices[j].size();++w)std::fprintf(file,"%s%u",w?",":"",k.vertices[j][w]);
            std::fputs("]",file);
        }
        std::fputs("],\"raster\":",file);
        report_raster(file,s.raster[k.xyz2_ordinal-3]);
        std::fputs("}",file);
    }
    std::fputs("]}",file);
}

// Transient on the real GS owner, installed only for a full owned PACKED run.
// Publish the run and all actual kicks together, or nothing. In particular a
// zero-kick ADC run is distinct from a claim consumed in the wrong GIF phase.
struct Assembly;
inline thread_local Assembly *active;
struct Assembly {
    const Claim claim;
    Result result;
    Assembly *const previous;
    unsigned endpoint{}, expected{}, seen{};
    bool refused{};
    explicit Assembly(Claim c):claim(c),previous(active) {active=previous?nullptr:this;}
    ~Assembly(){active=previous;}
    void xyz2(unsigned ordinal, bool adc) {
        endpoint=ordinal;
        if(ordinal>=3 && !adc)expected|=1u<<ordinal;
    }
    template<class Vertex> unsigned kick(unsigned prim,const Vertex *vertices,unsigned n,std::uint64_t tex0) {
        if(prim!=4 || n!=3 || endpoint<3 || endpoint>4) {refused=true;return 0;}
        const unsigned bit=1u<<endpoint;
        if(!(expected&bit) || (seen&bit) || result.count==result.kicks.size()) {refused=true;return 0;}
        seen|=bit;
        auto &k=result.kicks[result.count++];k.xyz2_ordinal=endpoint;k.tex0=tex0;
        for(unsigned i=0;i<n;++i){
            const auto &v=vertices[i];
            k.vertices[i]={v.x,v.y,v.z,v.u,v.v,
                unsigned(v.r)|(unsigned(v.g)<<8)|(unsigned(v.b)<<16)|(unsigned(v.a)<<24),
                std::bit_cast<std::uint32_t>(v.q),std::bit_cast<std::uint32_t>(v.s),std::bit_cast<std::uint32_t>(v.t),v.f};
        }
        return endpoint;
    }
    void finish() {
        if(previous || refused || seen!=expected || !current(claim))return;
        std::lock_guard lock(mutex);
        if(!current(claim))return;
        auto &s=slot(claim.packet_id);
        Claim sealed=claim;sealed.at=sealed.offset;
        if(s.sealed!=sealed || s.result.complete)return;
        result.complete=true;s.result=result;
    }
};
}

class BattleHseCapture {
    enum class State : std::uint8_t { cpu_only, waiting, dma };
    struct Receipt {
        BattleHsePacket source{};
        std::uint64_t dma_sequence{};
        unsigned dma_address{}, dma_qwc{};
        State state{};
        hse_gif::Claim seal{};
        std::uint64_t packet_id{};
    };
    static constexpr unsigned kBank=hse_gif::kBank, kRecent=hse_gif::kRecent, kPacket=hse_gif::kBytes;
    std::array<Receipt,kRecent> recent_{};
    unsigned next_{}, size_{}, waiting_{};
    std::uint64_t observed_{}, joined_{}, dma_sequence_{};

    void discard(Receipt &r) noexcept {
        if(r.state==State::waiting){r.state=State::cpu_only;--waiting_;}
    }
public:
    BattleHsePacketObserver writer;
    void configure() noexcept {
        retire();next_=size_=0;observed_=joined_=dma_sequence_=0;
        hse_gif::reset(true);
    }
    void retire() noexcept {
        writer.clear();
        if(waiting_)for(auto &r:recent_)discard(r);
    }
    void remember(const BattleHsePacket &packet) noexcept {
        // Only a successful writer tail calls this. Stale or ambiguous ranges
        // cannot lend their identity to a newer packet at the same address.
        auto &r=recent_[next_];
        bool unambiguous=true;
        if(waiting_)for(auto &older:recent_)if(older.state==State::waiting){
            const auto a=older.source.scratch_offset, b=packet.scratch_offset;
            if(a<b+kPacket&&b<a+kPacket){unambiguous&=!older.source.scratch_unchanged();discard(older);}
        }
        discard(r);
        r={packet};
        r.packet_id=++observed_;
        if(unambiguous&&packet.scratch_unchanged()){r.state=State::waiting;++waiting_;}
        next_=(next_+1)%kRecent;
        if(size_<kRecent)++size_;
    }

    template<class Deliver>
    [[gnu::noinline]] void transfer(unsigned address, std::span<const std::uint8_t> bytes,
                                 bool normal, bool libraries, std::uint64_t frame, Deliver &&deliver) {
        const auto sequence=++dma_sequence_; // EE channel-2 order, not a render-queue serial
        if(libraries||g_watch_on){retire();deliver(bytes.data(),{});return;}
        if(!waiting_||!(address&0x80000000u)){deliver(bytes.data(),{});return;}
        const auto bank=(address&(kScratchpadSize-1))/kBank*kBank;
        const bool supported=normal&&address==(0x80000000u|bank)&&
            bytes.size()>=kPacket&&bytes.size()<=kBank&&!(bytes.size()&15);
        const bool crosses=bytes.size()>kBank-(address&(kBank-1));
        std::array<Receipt*,kRecent> matches;
        unsigned count=0;
        for(auto &r:recent_)if(r.state==State::waiting){
            const auto &p=r.source;
            const bool in_bank=p.scratch_offset/kBank==bank/kBank;
            if(p.source_frame!=frame){discard(r);continue;}
            if(!in_bank&&!crosses)continue;
            discard(r); // every transfer touching the bank is terminal
            if(supported&&in_bank&&p.scratch_offset-bank<=bytes.size()-kPacket&&p.scratch_unchanged())
                matches[count++]=&r;
        }
        if(!count){deliver(bytes.data(),{});return;}
        // The copy accepted below is the one passed to the original GIF
        // delivery owner, not a second read of SPR or a second submission.
        alignas(16) std::array<std::uint8_t,kBank> owned;
        std::memcpy(owned.data(),bytes.data(),bytes.size());
        // Pending ranges cannot overlap; a scratch bank fits at most 46.
        std::array<hse_gif::Claim,kBank/kPacket> claims;
        unsigned admitted=0;
        const auto epoch=hse_gif::epoch.load(std::memory_order_acquire);
        for(unsigned i=0;i<count;++i){
            auto &r=*matches[i];const auto &p=r.source;
            const auto offset=p.scratch_offset-bank;
            if(!std::memcmp(owned.data()+offset,p.packet.data(),kPacket)){
                r.state=State::dma;r.dma_sequence=sequence;r.dma_address=address;
                r.dma_qwc=unsigned(bytes.size()/16);++joined_;
                if(admitted<claims.size()){
                    r.seal={epoch,r.packet_id,sequence,address,r.dma_qwc,offset,offset};
                    hse_gif::seal(r.seal);
                    claims[admitted++]=r.seal;
                }
            }
        }
        std::sort(claims.begin(),claims.begin()+admitted,[](const auto &a,const auto &b){return a.at<b.at;});
        deliver(owned.data(),std::span(claims).first(admitted));
    }
    void report(std::FILE *file) const {
        std::fprintf(file,",\"battle_hse\":{\"scope\":\"ee-channel2-path3-handoff\",\"gif_identity_proven\":false,\"gpu_identity_proven\":false,\"observed\":%llu,\"dma_joined\":%llu,\"evicted\":%llu,\"packets\":[",
                     (unsigned long long)observed_,(unsigned long long)joined_,(unsigned long long)(observed_-size_));
        auto hex=[&](const auto &bytes){for(auto byte:bytes)std::fprintf(file,"%02x",unsigned(byte));};
        for(unsigned i=0;i<size_;++i){
            const auto &r=recent_[(next_+kRecent-size_+i)%kRecent];const auto &p=r.source;
            std::fprintf(file,"%s{\"source_frame\":%llu,\"scratch_epoch\":%llu,\"battle\":%u,\"actor\":%u,\"actor_id\":%u,\"side\":%u,\"resource\":%u,\"cel\":%u,\"ordinal\":%u,\"part_count\":%u,\"part\":%u,\"writer_pc\":%u,\"scratch_offset\":%u,\"dma\":",
                 i?",":"",(unsigned long long)p.source_frame,(unsigned long long)p.completed_writes[0].epoch,
                 p.battle,p.actor,p.actor_id,p.side,p.resource,p.cel,p.ordinal,p.part_count,p.part,p.writer_pc,p.scratch_offset);
            if(r.state==State::dma)
                std::fprintf(file,"{\"sequence\":%llu,\"address\":%u,\"qwc\":%u,\"offset\":%u}",
                         (unsigned long long)r.dma_sequence,r.dma_address,r.dma_qwc,p.scratch_offset-(r.dma_address&0x3fffu));
            else std::fputs("null",file);
            std::fputs(",\"gif_cpu\":",file);
            if(r.seal.packet_id)hse_gif::report(file,r.seal);else std::fputs("null",file);
            std::fputs(",\"packet\":\"",file);hex(p.packet);
            std::fputs("\",\"projected\":\"",file);hex(p.projected);std::fputs("\"}",file);
        }
        std::fputs("]}",file);
    }
};
inline BattleHseCapture battle_hse;
inline void configure_battle_hse() noexcept {battle_hse.configure();}
inline void retire_battle_hse() noexcept {battle_hse.retire();}
inline void reset_battle_hse() {
    if(!enabled.load(std::memory_order_relaxed))return;
    battle_hse.retire();
    hse_gif::reset(false);
}

// True only for new observation-only seams. The existing body callbacks
// still go through the original desktop/pointer observer after this branch.
inline bool dispatch_battle_hse(const Cpu &c, at1_battle_pointer::Seam seam) noexcept {
    using at1_battle_pointer::Seam;
    const bool own=seam==Seam::hse_thunk_return||seam==Seam::hse_reserve_a||seam==Seam::hse_reserve_b;
    if(!enabled.load(std::memory_order_relaxed)||!frame_number)return own;
    auto &writer=battle_hse.writer;
    switch(seam){
    case Seam::body_enter: writer.actor_enter(c,frame_number()); break;
    case Seam::body_renderer: writer.renderer_enter(c,frame_number()); break;
    case Seam::hse_reserve_a: case Seam::hse_reserve_b: {
        const unsigned pc=seam==Seam::hse_reserve_a?0x12820c:0x1285c0;
        if(load<std::uint32_t>(PS2_RAM+pc)==0x25af00b0)writer.reserve(c,frame_number(),pc);
        else writer.clear();
        break;
    }
    case Seam::body_drawn: {
        BattleHsePacket packet;
        if(writer.finish(c,frame_number(),packet))battle_hse.remember(packet);
        break;
    }
    case Seam::hse_thunk_return: writer.clear(); break;
    default: break;
    }
    return own;
}

// Called only after the EE has joined. No live CPU, no GPU state and no guest
// resources are replayed. Existing raster presentation is the explicit fallback.
inline bool write_report(std::FILE *file) {
    if(!file)return false;
    Frame f;const bool available=latest(f);
    std::fprintf(file,"{\"format\":\"at1-scene-observation-v1\",\"replay_enabled\":false,\"interpolation_enabled\":false,\"fallback\":\"original-raster\",\"missing\":[\"background-draw\",\"slot0-draw\",\"camera-replay\",\"resource-lifetimes\",\"complete-GS-state\",\"actor-generations\"],\"begun\":%llu,\"completed\":%llu,\"rejected\":%llu,\"interrupted\":%llu,\"available\":%s",(unsigned long long)stats.begun,(unsigned long long)stats.completed,(unsigned long long)stats.rejected,(unsigned long long)stats.interrupted,available?"true":"false");
    const auto hex=[&](const auto &bytes){for(auto byte:bytes)std::fprintf(file,"%02x",unsigned(byte));};
    if(available){
        std::fprintf(file,",\"transaction\":%llu,\"source_frame\":%llu,\"table_unchanged\":%s,\"actor_positions_restored\":%s,\"context_before\":\"",(unsigned long long)f.transaction,(unsigned long long)f.source_frame,f.table_unchanged?"true":"false",f.actor_positions_restored?"true":"false");hex(f.context_before);
        std::fputs("\",\"origin_before\":\"",file);hex(f.origin_before);
        std::fputs("\",\"origin_after\":\"",file);hex(f.origin_after);
        std::fprintf(file,"\",\"origin_unchanged\":%s,\"actor_generation_identity_proven\":false,\"origin_source_address\":%u",f.origin_unchanged?"true":"false",kOriginAddress);
        std::fputs(",\"context_after\":\"",file);hex(f.context_after);std::fputs("\",\"actors\":[",file);
        bool comma=false;for(unsigned i=0;i<kActors;++i){const auto &actor=f.actors[i];if(!actor.source_address)continue;
            std::fprintf(file,"%s{\"slot\":%u,\"source_address\":%u,\"bytes\":\"",comma?",":"",i,actor.source_address);hex(actor.bytes);std::fputs("\"}",file);comma=true;}
        std::fprintf(file,"],\"sprite_packet_count\":%u,\"sprite_packet_rejected\":%u,\"sprite_packet_overflow\":%s,\"sprite_gpu_identity_proven\":false,\"sprite_packets\":[",f.sprite_count,f.sprite_rejected,f.sprite_overflow?"true":"false");
        for(unsigned i=0;i<f.sprite_count;++i){const auto &p=f.sprites[i];
            std::fprintf(file,"%s{\"actor_slot\":%u,\"actor_address\":%u,\"component_address\":%u,\"component_index\":%u,\"scratch_offset\":%u,\"packet\":\"",i?",":"",p.actor_slot,p.actor_address,p.component_address,p.component_index,p.scratch_offset);hex(p.packet);
            std::fputs("\",\"local_vertices\":\"",file);hex(p.local_vertices);
            std::fputs("\",\"projected_vertices\":\"",file);hex(p.projected_vertices);
            std::fputs("\",\"transform\":\"",file);hex(p.transform);
            std::fputs("\",\"view_projection\":\"",file);hex(p.view_projection);
            std::fputs("\",\"model_basis\":\"",file);hex(p.model_basis);
            std::fputs("\",\"projected_origin\":\"",file);hex(p.projected_origin);std::fputs("\"}",file);
        }
        std::fputc(']',file);
    }
    at1_scene_provenance::write_report(file);
    battle_hse.report(file);
    std::fputs("}\n",file);return !std::ferror(file);
}
}
