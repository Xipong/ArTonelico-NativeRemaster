#pragma once

#include "at1_geometry.hpp"
#include "at1_texture_manager.hpp"
#include "at1_capture_source.hpp"
#include <stdexcept>
#include "at1_field_camera.hpp"
#include "at1_qmap_material.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_scene_visibility.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <bitset>
#include <cstring>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace ps2::at1_qmap_atlas {
// The original type-50/51 descriptor owns the flattened quad's resource and
// UV record. Resolve it once for both emitted cells and culled native quads;
// a map address, a texture handle or one captured record is never an owner.
using at1_qmap_records::word;
using at1_qmap_records::Cell;
using at1_qmap_records::atlas_bounds;
struct Source {
    unsigned row;
    unsigned kind, handle;
};
inline std::optional<Source> source(unsigned slot, unsigned data, bool sprite=false, unsigned compact_kind=0) {
    const auto span=[](unsigned p,unsigned n){return p && p<=kRamSize-n;};
    if (!span(slot,40) || !span(data,sprite?(compact_kind==4?52u:compact_kind==2?39u:45u):(compact_kind==3?59u:80u)) ||
        ld8(slot+32)!=(sprite?compact_kind:(compact_kind==3?3:1)) || ld32(slot+36)!=data)
        return {};
    const auto descriptor=ld32(slot);
    if (!span(descriptor,16)) return {};
    const auto kind=ld32(descriptor+12);
    if (kind!=50 && kind!=51) return {};
    const auto records=ld32(descriptor);
    const auto index=std::int16_t(ld16(descriptor+8));
    if(!span(records,20) || index<0) return {};
    const auto record=records+unsigned(index)*20;
    if (!span(record,20)) return {};
    const auto handle=ld16(data+(sprite?(compact_kind?20:32):(compact_kind==3?40:64)));
    if (handle>0x7fffu || handle!=ld16(record)) return {};
    return Source{record,kind,handle};
}

// The source descriptor supplies the cell for this placement's material.
// Type 51 arbitrary UV and mirrored/non-rectangular records do not get
// inferred atlas limits.
inline std::optional<Cell> source_cell(const Source &owner) {
    if(owner.kind!=50)return {};
    return at1_qmap_records::cell(ram_access_range(owner.row, 14));
}

// The address registry retains its exact source, lifetime and write watch.
// Only the immutable mesh allocation is shared across equal authored bytes.
// A changed record takes a new mesh without rewriting any queued placement.
template<unsigned Kind>
inline std::shared_ptr<const scene_source::WorldGeometry> qmap_mesh(
        std::span<const std::uint8_t> input) {
    using Key=std::array<std::uint8_t,at1_qmap_records::mesh_bytes(Kind)>;
    struct Hash {
        std::size_t operator()(const Key &key) const noexcept {
            return std::hash<std::string_view>{}({reinterpret_cast<const char *>(key.data()),key.size()});
        }
    };
    static std::unordered_map<Key,std::weak_ptr<const scene_source::WorldGeometry>,Hash> meshes;
    static std::uint64_t epoch{};
    static std::size_t until_sweep=128;
    const auto scene=scene_source::world_epoch.load(std::memory_order_acquire);
    if(scene!=epoch) {meshes.clear();epoch=scene;until_sweep=128;}
    Key key;
    std::ranges::copy(input,key.begin());
    if(auto it=meshes.find(key);it!=meshes.end())
        if(auto mesh=it->second.lock())return mesh;
    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    at1_qmap_records::decode(*mesh,Kind,input.data());
    mesh->revision=at1_geometry::world_resources.next_revision();
    if(!--until_sweep) {
        std::erase_if(meshes,[](const auto &item){return item.second.expired();});
        until_sweep=std::max(std::size_t{128},meshes.size());
    }
    meshes.insert_or_assign(key,mesh);
    return mesh;
}

template<unsigned Kind>
inline std::shared_ptr<const scene_source::WorldGeometry> world_geometry(unsigned record) {
    static_assert(Kind<5);
    constexpr auto bytes=at1_qmap_records::mesh_bytes(Kind);
    if(!field_camera::span(record,bytes))return {};
    return at1_geometry::world_resources.get_geometry(record,bytes,
        [&]{return std::span<const std::uint8_t>(ram_access_range(record,bytes),bytes);},
        qmap_mesh<Kind>,Kind+1);
}

// A location's placement survives its individual source pictures. The RAM
// resource owner retires it on room allocation release and timeline changes.
// Published versions remain immutable while queued pictures use them.
struct Placement {
    mutable std::shared_ptr<const scene_source::WorldDraw> value;
    mutable std::optional<Cell> atlas_input;
};

// A resumed list is a new producer scope. An authored callback can publish
// another ordered message or yield, which closes the visited prefix.
inline bool local_placement_run=false;

inline void finish_qmap_run() {
    if(const auto finish=at1_geometry::finish_world_placements.load(std::memory_order_acquire))
        finish();
}

struct LocalPlacementRun {
    bool previous=std::exchange(local_placement_run,true);
    bool keep_run=false;
    ~LocalPlacementRun() {
        local_placement_run=previous;
        if(!keep_run)finish_qmap_run();
    }
};

inline bool submit_room_segment(Cpu &c,unsigned depth);
inline void prepare_field_scene_basis(Cpu &c);

struct WorldWriter {
    unsigned entry,light_return,callback_alternate,callback_base;
    unsigned fog_callback,fog_alternate,fog_base;
    unsigned clut,upload,palette,epilogue,restore;
};
inline constexpr auto &world_records=at1_qmap_records::layouts;
inline constexpr std::array<WorldWriter,5> world_writers{{
    {0x15bcb0,0x15c044,0x15c08c,0x15c0c4,0x15c0f0,0x15c134,0x15c168,0x15c1ac,0x15c1ec,0x15c238,0x15c324,0x15c328},
    {0x15c33c,0x15c780,0x15c7c8,0x15c800,0x15c82c,0x15c870,0x15c8a4,0x15c8f0,0x15c930,0x15c97c,0x15cab8,0x15cabc},
    {0x15cad0,0,0x15ced0,0x15cf08,0x15cf34,0x15cf7c,0x15cfb0,0x15cff4,0x15d034,0x15d080,0x15d16c,0x15d170},
    {0x15d848,0,0x15dd28,0x15dd60,0x15dd8c,0x15ddd4,0x15de08,0x15de54,0x15de94,0x15dee0,0x15e01c,0x15e020},
    {0x15d184,0,0x15d594,0x15d5cc,0x15d5f8,0x15d640,0x15d674,0x15d6b8,0x15d6f8,0x15d744,0x15d830,0x15d834},
}};

namespace field_light {
inline constexpr unsigned slots=0xd10de0,camera_owner=0xd10890;
inline constexpr unsigned anchor_slot=camera_owner+1344;
inline constexpr unsigned quad_probe=0x1c26e8;

// The field registry prepares its per-item basis at +384 and shares the
// anchor at +64. Local billboard lists can author +64 for each placement.
inline bool has_shared_field_anchor(const Cpu &c,unsigned writer_frame) {
    const auto stack=c.r[29].w[0];
    return field_camera::span(stack,writer_frame+24) && ld64(stack+writer_frame+16)==0x1b02d8u;
}

inline bool verified_source(bool quad) {
    static ram_revision::Proof author,probe;
    return author.check(0x19de6c,0x25c,[]{return ram_source_hash(0x19de6c,0x25c)==0xa0ddf00f;}) &&
        (!quad || probe.check(quad_probe,8,[]{return ram_source_hash(quad_probe,8)==0x7e2f8d04;}));
}

inline constexpr std::array<int,5> inactive_light_costs{31,47,0,0,0};

inline bool inactive() {
    return !(ld8(slots+19) | ld8(slots+51));
}

// The inactive-light branch only clears the authored selection bit. Commit
// a changed bit, then retain the exact scratch register and scheduler effects
// of the authenticated source. A small budget takes the ordinary EE call so
// its mid-loop yield can still happen on the original boundary.
template<unsigned Kind>
inline bool finish_inactive(Cpu &c,unsigned data,unsigned resume,unsigned depth) {
    static_assert(Kind<2);
    constexpr int cost=inactive_light_costs[Kind];
    if(depth>=kMaxDepth || c.budget<cost || !inactive() || !verified_source(false))
        return false;
    auto &r=c.r;
    const auto flags=data+world_records[Kind].flags;
    const auto value=ld32(flags);
    set32(r[31],resume);
    if constexpr(Kind==1) {
        const auto stack=r[29].w[0],sp=stack-64;
        set32(r[29],sp);
        for(unsigned i=0;i<6;++i)st64(sp+8*i,r[16+i].d[0]);
        st64(sp+48,r[31].d[0]);
        if(value&1u)st32(flags,value&~1u);
        set32(r[14],0u-2u);
        set32(r[29],stack);
    } else {
        if(value&1u)st32(flags,value&~1u);
        set32(r[9],camera_owner);
        set32(r[10],100);
        set32(r[11],slots);
        set32(r[13],slots+32);
        set32(r[14],2);
    }
    set32(r[15],Kind==1 ? 64 : 0);c.budget-=cost;c.pc=resume;
    return true;
}

struct Sample {
    Reg128 position{},anchor{},distance{};
    unsigned radius{},radius_squared{},mac{},status{},factor{},factor_flags{};
    bool valid{},outside{};
};

// Projection, radius comparison and falloff depend only on this light and
// the shared camera anchor. Per-record alpha stays with the ordered author.
inline const Sample &sample(unsigned index,unsigned anchor) {
    static std::array<Sample,2> samples;
    auto &result=samples[index];
    const auto source=slots+32*index;
    Reg128 position,origin;
    ld128(source,position);
    ld128(anchor&~15u,origin);
    const auto radius=100u*ld8(source+18);
    if(result.valid && result.radius==radius &&
       !std::memcmp(&result.position,&position,sizeof position) &&
       !std::memcmp(&result.anchor,&origin,sizeof origin))return result;

    Vu0Regs vu{};
    vu.vf[4]=position;vu.vf[5]=origin;
    vu::sub4<0>(vu,14,4,4,5);
    vu::mul4<0>(vu,14,4,4,4);
    vu::addbc4<0>(vu,8,4,4,vu.vf[4].w[1]);
    vu::addbc4<1>(vu,8,4,4,vu.vf[4].w[2]);
    result.position=position;result.anchor=origin;result.distance=vu.vf[4];
    result.mac=vu.mac;result.status=vu.status;
    result.radius=radius;result.radius_squared=fp::cvt_s_w(radius*radius);
    result.outside=fp::key(result.radius_squared)<fp::key(result.distance.w[0]);
    if(!result.outside) {
        const auto radius_float=fp::cvt_s_w(radius);
        result.factor_flags=0;
        const auto length=fp::ee::sqrt(result.factor_flags,result.distance.w[0]);
        const auto remaining=fp::ee::sub(result.factor_flags,radius_float,length);
        result.factor=fp::ee::div(result.factor_flags,remaining,radius_float);
    }
    result.valid=true;
    return result;
}

template<unsigned Kind>
inline bool finish_active(Cpu &c,unsigned data,unsigned resume,unsigned depth) {
    static_assert(Kind<2);
    constexpr bool quad=Kind==1;
    constexpr int longest=quad ? 117 : 85;
    constexpr auto layout=world_records[Kind];
    if(depth>=kMaxDepth-unsigned(quad) || c.budget<longest ||
       inactive())return false;
    const auto camera=ld32(anchor_slot);
    const auto anchor=camera+64;
    if(!camera || !field_camera::span(anchor&~15u,16) || !verified_source(quad))return false;

    auto &r=c.r;
    auto &f=c.f;
    const auto record_arg=r[5].d[0];
    const auto stack=r[29].w[0],sp=stack-64;
    set32(r[31],resume);
    if constexpr(quad) {
        set32(r[29],sp);
        for(unsigned i=0;i<6;++i)st64(sp+8*i,r[16+i].d[0]);
        st64(sp+48,r[31].d[0]);
        set32(r[14],0u-2u);
    } else {
        set32(r[9],camera_owner);set32(r[10],100);set32(r[11],slots);
    }
    const auto flags=data+layout.flags;
    st32(flags,ld32(flags)&~1u);
    int cost=quad ? 29 : 11; // entry and, for the quad, restore
    bool selected=false;
    for(unsigned index=0;index<2;++index) {
        const auto source=slots+32*index;
        if constexpr(!quad)set32(r[13],source);
        cost+=4;
        if(ld8(source+19)) {
            if constexpr(quad) {
                // The authenticated 0x1C26E8 body only returns.
                set32(r[4],slots-24720);
                set32(r[5],anchor);
                r[6].d[0]=record_arg;
                cost+=7;
            }
            const auto &light=sample(index,anchor);
            c.vu0.vf[4]=light.distance;c.vu0.vf[5]=light.anchor;
            c.vu0.status=(c.vu0.status&0xff0u)|light.status;c.vu0.mac=light.mac;
            r[8]=light.distance;f[4]=light.distance.w[0];
            set32(r[quad ? 13 : 12],light.radius);
            mmi::mult(c,0,light.radius,light.radius);
            f[0]=light.radius_squared;fpu_compare(c,light.outside);
            cost+=18;
            if(!light.outside) {
                st32(flags,ld32(flags)|1u);
                const auto base=ld8(data+layout.fog+3),peak=ld8(source+16);
                r[14].d[0]=base;
                f[3]=fp::cvt_s_w(base);f[1]=fp::cvt_s_w(unsigned(peak)-base);
                f[2]=fp::cvt_s_w(light.radius);c.fcr31|=light.factor_flags;
                f[1]=fp::ee::mul(c.fcr31,f[1],light.factor);
                f[3]=fp::ee::add(c.fcr31,f[3],f[1]);f[0]=fp::cvt_w_s(f[3]);
                set32(r[15],f[0]);st8(data+layout.fog+7,std::uint8_t(r[15].w[0]));
                cost+=25;
                selected=true;
                break;
            }
        }
        cost+=5;
    }
    if(!selected) {
        set32(r[15],quad ? 64 : 0);
        if constexpr(!quad){set32(r[14],2);cost+=2;}
    }
    if constexpr(quad) {
        for(unsigned i=0;i<6;++i)r[16+i].d[0]=ld64(sp+8*i);
        r[31].d[0]=ld64(sp+48);
        set32(r[29],stack);
    }
    c.budget-=cost;c.pc=r[31].w[0];
    return true;
}
} // namespace field_light

struct RoomLight {
    const field_light::Sample *sample{};
    unsigned peak{};
    std::array<unsigned,2> cost{31,47};
};

inline RoomLight room_light() {
    RoomLight result{nullptr,0,{11,29}};
    const auto anchor=ld32(field_light::anchor_slot)+64;
    for(unsigned index=0;index<2;++index) {
        const auto source=field_light::slots+32*index;
        for(auto &cost:result.cost)cost+=4;
        if(ld8(source+19)) {
            result.cost[0]+=18;
            result.cost[1]+=25;
            const auto &light=field_light::sample(index,anchor);
            if(!light.outside) {
                for(auto &cost:result.cost)cost+=25;
                result.sample=&light;
                result.peak=ld8(source+16);
                return result;
            }
        }
        for(auto &cost:result.cost)cost+=5;
    }
    result.cost[0]+=2;
    return result;
}

inline unsigned room_fog(Cpu &c,const at1_room_qmap::Tile &tile,const RoomLight &light) {
    if(tile.kind>=2 || !light.sample)return tile.fog();
    const auto base=tile.base_fog>>24;
    c.fcr31|=light.sample->factor_flags;
    const auto delta=fp::ee::mul(c.fcr31,fp::cvt_s_w(light.peak-base),light.sample->factor);
    const auto opacity=std::uint8_t(fp::cvt_w_s(fp::ee::add(c.fcr31,fp::cvt_s_w(base),delta)));
    return (tile.alternate_fog&0xffffffu)|(unsigned(opacity)<<24);
}

inline unsigned apply_room_fog_callback(Cpu &c,unsigned callback,unsigned fog,unsigned depth) {
    constexpr unsigned resume=0x1b02d8;
    const auto sp=c.r[29].w[0];
    const auto saved=c.r[31].d[0];
    set32(c.r[29],sp-16);
    st32(sp-16,fog);
    set32(c.r[4],sp-16);
    set32(c.r[5],1);
    set32(c.r[31],resume);
    c.pc=callback;
    // The retail ambient callbacks process one color here. Their only
    // preemption point continues to another record, so this call completes.
    dispatch(c,0,std::min(depth+1,kMaxDepth));
    if(c.pc!=resume)throw std::runtime_error("room fog callback did not return");
    const auto value=ld32(sp-16);
    set32(c.r[29],sp);
    c.r[31].d[0]=saved;
    return value;
}

inline bool submit_room_segment(Cpu &c,unsigned depth) {
    const auto *room=at1_field_rooms::rooms.at(c.r[17].w[0]);
    if(!room || room->ordered())return false;
    const auto slot=c.r[16].w[0];
    if(slot<room->roster || slot>=room->roster_end)return false;
    const auto entry=room->qmap.order[(slot-room->roster)/48];
    if(!entry.segment)return false;  // A distinct ordered source author.
    const auto &segment=room->qmap.segments[entry.segment-1];
    const auto context=c.r[22].w[0];
    const auto *camera=field_camera::resolve_lease(context);
    const auto submit=at1_geometry::world_room_submit.load(std::memory_order_acquire);
    if(!camera || !submit)throw std::runtime_error("room Qmap transport is not available");

    finish_qmap_run();
    st32(context+1156,1);
    constexpr auto clamp=at1_qmap_material::AddressMode::clamp_to_edge;
    if(!at1_qmap_material::sampler_matches(context,clamp)) {
        c.budget-=95+3*unsigned(ld32(context+656)==unsigned(clamp));
        at1_qmap_material::set_sampler(c,context,clamp);
    }
    scene_source::WorldRoomView view;
    std::memcpy(view.billboard.data(),ram_access_range(context+336,sizeof view.billboard),sizeof view.billboard);
    view.visibility=segment.visibility;
    for(unsigned i=0;i<4;++i)view.rgba|=(ld32(0xc265d0+4*i)&255u)<<(8*i);
    view.authored_alpha=ld32(0xc265dc)==128;
    const auto ambient=ld32(0x58eba8);
    const bool active_lights=segment.lighting && !field_light::inactive();
    const auto start=entry.member;
    const auto stop=segment.effects.next(start,unsigned(segment.tiles.size()));
    unsigned count=1;
    auto charge=segment.costs[start+1]-segment.costs[start];
    const bool batch=!ambient && !active_lights && start!=stop;
    if(!batch) {
        const auto &tile=segment.tiles[start];
        const auto light=active_lights && tile.kind<2 ? room_light() : RoomLight{};
        if(tile.kind<2)charge=charge+light.cost[tile.kind]-field_light::inactive_light_costs[tile.kind];
        auto fog=room_fog(c,tile,light);
        if(ambient)fog=apply_room_fog_callback(c,ambient,fog,depth);
        view.fog=float(fog>>24);
        if(view.fog!=255.f) {
            for(unsigned axis=0;axis<3;++axis)st8(context+704+axis,std::uint8_t(fog>>(8*axis)));
            scene_source::WorldMaterial material;
            material.values.fields=scene_source::WorldMaterialValues::fog_color;
            material.values.fog_color_value=fog&0xffffffu;
            screen_material_source::publish(c,material);
            charge+=45;
        }
    }
    const auto &roster=segment.bind(c,ld32(context),start);
    if(batch) {
        const auto limit=segment.pending_textures.next(start+1,stop);
        const auto available=segment.costs[start]+unsigned(std::max(c.budget,0));
        const auto end=std::upper_bound(segment.costs.begin()+start+1,segment.costs.begin()+limit,available);
        count=unsigned(end-(segment.costs.begin()+start));
        charge=segment.costs[start+count]-segment.costs[start];
    }
    if(!submit(c,at1_field_rooms::rooms.visual_directory(),c.r[17].w[0],roster,*camera,start,count,view))
        throw std::runtime_error("room Qmap submission failed");
    c.budget-=int(charge)-4; // 1B02D8 charges the final cursor step.
    set32(c.r[16],slot+48*(count-1));
    c.pc=0x1b02d8;
    return true;
}

// This owner retains the retail material/CLUT and game lighting calls, with
// their actual continuation PCs. Its guest frame survives yielding callbacks
// and state saves. No projected scratch or GIF geometry is constructed.
template<unsigned Kind>
inline void render_world(Cpu &c,unsigned pc,unsigned depth) {
    constexpr bool rectangle=Kind==0 || Kind==2 || Kind==4;
    constexpr unsigned frame=rectangle ? 192 : 288,saved=frame-32;
    constexpr unsigned context_reg=rectangle ? 17 : 18,display_reg=rectangle ? 18 : 17;
    constexpr unsigned tint=rectangle ? 128 : 224,fog_color=rectangle ? 144 : 240;
    constexpr auto layout=world_records[Kind];
    constexpr auto handle_at=layout.handle,flags_at=layout.flags,base_at=layout.fog,tag=layout.tag;
    constexpr auto flow=world_writers[Kind];
    auto &r=c.r;
    const auto invoke=[&](unsigned target,unsigned resume) {
        set32(r[31],resume);c.pc=target;
        if(depth<kMaxDepth)dispatch(c,0,depth+1);
        return c.pc==resume;
    };
    const auto table=[&] {
        r[14].sd[0]=std::int16_t(ld16(r[16].w[0]+handle_at));
        set32(r[15],320);mmi::mult(c,0,r[14].w[0],r[15].w[0]);
        r[14].d[0]=c.lo.d[0];set32(r[15],0xadeae0);
        set32(r[14],r[14].w[0]+r[15].w[0]);return r[14].w[0];
    };
    const auto surface=[&] {const auto index=std::int16_t(ld16(r[16].w[0]+handle_at));return index>=2 && index<=4;};
    if(pc==flow.entry) {
        set32(r[29],r[29].w[0]-frame);
        const auto sp=r[29].w[0];
        st64(sp+saved,r[16].d[0]);st64(sp+saved+8,r[17].d[0]);
        st64(sp+saved+16,r[18].d[0]);st64(sp+saved+24,r[31].d[0]);
        const auto slot=r[16].w[0];
        r[context_reg].d[0]=r[4].d[0];r[16].d[0]=r[5].d[0];
        set32(r[display_reg],ld32(r[context_reg].w[0]));
        st32(sp,field_camera::span(slot,40) && ld32(slot+36)==r[16].w[0] ? slot : 0u);
        for(unsigned i=0;i<4;++i)st32(sp+tint+4*i,ld32(0xc265d0+4*i));
        if constexpr(Kind==4)if(ld32(sp+tint+12)==128)st32(sp+tint+12,ld8(r[16].w[0]+25));
        if(!world_geometry<Kind>(r[16].w[0]))throw std::runtime_error("Invalid authored Qmap mesh");
        c.budget-=12;
        if constexpr(Kind<2) {
            // These callbacks own game lighting changes in the source
            // record; neither reads the discarded projected scratch.
            set32(r[4],sp+32);r[5].d[0]=r[16].d[0];
            const auto data=r[16].w[0];
            const bool finished=field_light::finish_inactive<Kind>(c,data,flow.light_return,depth) ||
                (field_light::has_shared_field_anchor(c,frame) &&
                 field_light::finish_active<Kind>(c,data,flow.light_return,depth));
            if(!finished && !invoke(Kind==0 ? 0x19de6c : 0x19df70,flow.light_return))return;
        }
        goto select_fog;
    }
    if(pc==flow.light_return)goto select_fog;
    if(pc==flow.callback_alternate || pc==flow.callback_base)goto apply_fog;
    if(pc==flow.fog_callback || pc==flow.fog_alternate || pc==flow.fog_base)goto material;
    if(pc==flow.clut)goto texture;
    if(pc==flow.upload)goto palette;
    if(pc==flow.palette)goto submit;
    if(pc==flow.epilogue)goto epilogue;
    if(pc==flow.restore)goto restore;
    bad_entry(c,pc);return;
select_fog: {
        const auto sp=r[29].w[0],data=r[16].w[0];
        const bool alternate=(ld16(data+flags_at)&1)!=0;
        const auto color=data+base_at+(alternate ? 4 : 0);
        for(unsigned i=0;i<4;++i)st8(sp+fog_color+i,ld8(color+i));
        const auto callback=ld32(0x58eba8);
        if(callback) {
            set32(r[4],sp+fog_color);set32(r[5],1);
            if(!invoke(callback,alternate ? flow.callback_alternate : flow.callback_base))return;
        }
    }
apply_fog: {
        const auto sp=r[29].w[0],context=r[context_reg].w[0];
        if(ld8(sp+fog_color+3)!=255) {
            for(unsigned i=0;i<3;++i) {
                r[5+i].d[0]=ld8(sp+fog_color+i);
                st8(context+704+i,std::uint8_t(r[5+i].w[0]));
            }
            set32(r[4],ld32(context));
            if(!invoke(0x10e02c,flow.fog_callback))return;
        }
    }
material:
    if(surface())goto submit;
    if(ld16(table()+16)>=2) {
        r[4].d[0]=r[display_reg].d[0];
        r[5].sd[0]=std::int8_t(ld8(r[16].w[0]+handle_at+2));
        if(!invoke(0x10e194,flow.clut))return;
    }
texture: {
        if(surface())goto submit;
        const auto texture=table();
        if(!at1_texture_manager::image_ready(texture)) {
            // The retail uploader indexes the texture table by a1, not by
            // the preceding fog channel or CLUT selector left in that register.
            r[4].d[0]=r[display_reg].d[0];
            r[5].sd[0]=std::int16_t(ld16(r[16].w[0]+handle_at));
            if(!invoke(0x10cbd4,flow.upload))return;
        }
    }
palette: {
        if(surface())goto submit;
        const auto texture=table();
        if(ld16(texture+16) && (!at1_texture_manager::palette_ready(texture) || ld16(texture+304)!=ld16(texture+306))) {
            r[4].d[0]=r[display_reg].d[0];
            r[5].sd[0]=std::int16_t(ld16(r[16].w[0]+handle_at));
            if(!invoke(0x10cd80,flow.palette))return;
        }
    }
submit: {
        const auto sp=r[29].w[0],data=r[16].w[0],context=r[context_reg].w[0];
        const auto *camera=field_camera::resolve_lease(context);
        if(!camera)throw std::runtime_error("Qmap source camera is not published");
        const auto geometry=world_geometry<Kind>(data);
        if(!geometry)throw std::runtime_error("Invalid authored Qmap mesh");
        const auto slot=ld32(sp),placement_id=slot ? slot : data;
        const auto instance=(0x51ull<<56)|(std::uint64_t(context&0x1ffffffu)<<25)|placement_id;
        const auto resource=scene_source::field_qmap_resource|(std::uint64_t(Kind)<<48)|data;
        const auto ctx=ld8(data+handle_at+3);
        if(ctx>1)throw std::runtime_error("Invalid Qmap material context");
        const auto prim=unsigned((ld64(tag+16*ctx)>>47)&0x7ff);
        scene_source::Vector anchor;
        scene_source::Basis billboard;
        std::memcpy(anchor.data(),ram_access_range((slot ? slot+16 : context+64),sizeof anchor),sizeof anchor);
        std::memcpy(billboard.data(),ram_access_range(context+336,sizeof billboard),sizeof billboard);
        unsigned color=0;
        for(unsigned i=0;i<4;++i)color|=(ld32(sp+tint+4*i)&255u)<<(8*i);
        const auto fog=float(ld8(sp+fog_color+3));

        std::optional<Cell> cell;
        if(const auto owner=source(slot,data,rectangle,Kind==1 ? 0 : Kind))cell=source_cell(*owner);
        const auto make_placement=[&](std::uint64_t lifetime) {
            scene_source::WorldDraw draw;
            draw.geometry=geometry;draw.resource=resource;draw.instance=instance;draw.lifetime=lifetime;
            draw.source.version=scene_source::qmap_version;
            draw.source.kind=rectangle ? scene_source::qmap_rectangle : scene_source::qmap_quad;
            draw.anchor=anchor;draw.billboard=billboard;
            draw.tint=color;draw.fog=fog;draw.prim=prim;
            return draw;
        };
        if(surface()) {
            // Bank selections and captured surfaces are ordered per draw. The
            // location must never retain a capture after its source is retired.
            auto draw=make_placement(at1_geometry::world_resources.lifetime(data));
            if(cell)draw.atlas_cell=atlas_bounds(*geometry,*cell,rectangle);
            draw.source.camera=**camera;draw.frame=(*camera)->sample;
            at1_capture_source::texture(draw,ld16(data+handle_at),ctx);
            const auto consumer=at1_geometry::world_submit.load(std::memory_order_acquire);
            if(!consumer || !consumer(c,r[display_reg].w[0],draw))
                throw std::runtime_error("Qmap native surface submission failed");
        } else {
            const auto texture=table();
            if(std::int16_t(ld16(data+handle_at))<0 || !field_camera::span(texture,320))
                throw std::runtime_error("Invalid Qmap texture descriptor");
            const auto tex0=ld64(texture+32);
            const auto image=at1_texture_manager::image_source(texture);
            const auto palette=at1_texture_manager::palette_source(texture,tex0);
            // Keep one current version per authored placement/format. Camera is
            // carried independently so camera motion never replaces this version.
            const auto key=(std::uint64_t(Kind)<<56)|(instance&0x00ffffffffffffffull);
            const auto [placement,lifetime]=at1_geometry::world_resources.get_attachment<Placement>(data,key);
            if(!placement)throw std::runtime_error("Missing Qmap placement owner");
            const auto &prior=placement->value;
            const bool same_atlas=prior && geometry==prior->geometry && cell==placement->atlas_input;
            if(!same_atlas || color!=prior->tint || fog!=prior->fog || prim!=prior->prim ||
               tex0!=prior->tex0 || image!=prior->image_source || palette!=prior->palette_source ||
               std::memcmp(anchor.data(),prior->anchor.data(),sizeof anchor) ||
               std::memcmp(billboard.data(),prior->billboard.data(),sizeof billboard)) {
                auto draw=make_placement(lifetime);
                if(same_atlas)draw.atlas_cell=prior->atlas_cell;
                else if(cell)draw.atlas_cell=atlas_bounds(*geometry,*cell,rectangle);
                draw.tex0=tex0;draw.image_source=image;draw.palette_source=palette;
                if(!scene_source::valid(draw,camera->get()))
                    throw std::runtime_error("Invalid Qmap placement");
                placement->value=std::make_shared<const scene_source::WorldDraw>(std::move(draw));
                placement->atlas_input=cell;
            }
            const auto consumer=at1_geometry::world_placement_submit.load(std::memory_order_acquire);
            if(!consumer || !consumer(c,r[display_reg].w[0],placement->value,*camera,local_placement_run))
                throw std::runtime_error("Qmap native placement submission failed");
        }
    }
epilogue:
    r[16].d[0]=ld64(r[29].w[0]+saved);
restore:
    const auto sp=r[29].w[0];
    r[17].d[0]=ld64(sp+saved+8);r[18].d[0]=ld64(sp+saved+16);r[31].d[0]=ld64(sp+saved+24);
    c.budget-=5;set32(r[29],sp+frame);c.pc=r[31].w[0];
}

// Qmap field traversals build the projection basis at context+208 from
// the distinct input matrices at +144 and +336. These are the actual four
// homogeneous columns, not the other camera matrix used by mouse picking.
inline void compose_basis_column(Cpu &c) {
    field_camera::project_column<4,9,true>(c.vu0,c.vu0.vf[8]);
}

// Ordinary field draw 0x199650. +960 is the world projection used
// by picking; the first draw basis is +960 composed with +16. +208 is
// reusable scratch later overwritten by per-object Qmap composition.
inline void prepare_field_world_camera(Cpu &c) {
    auto &r=c.r;
    auto &v=c.vu0;
    set32(r[14],ld32(r[16].w[0]+1344u)); // field camera slot
    const auto camera=r[14].w[0];
    const auto compose=[&](unsigned out,unsigned left,unsigned right) {
        set32(r[12],camera+out);set32(r[13],camera+left);set32(r[15],camera+right);
        for(unsigned i=0;i<4;++i) ld128((r[13].w[0]+16*i)&~15u,v.vf[4+i]);
        for(unsigned i=0;i<4;++i) {
            ld128((r[15].w[0]+16*i)&~15u,v.vf[8]);
            compose_basis_column(c);
            st128((r[12].w[0]+16*i)&~15u,v.vf[9]);
        }
    };
    compose(960,144,80);
    field_camera::publish_world_projection(camera);
    compose(208,960,16);
    set32(r[15],camera+208);
    ld128(r[15].w[0]&~15u,v.vf[20]);
    c.budget-=65;
}

inline void publish_field_basis(Cpu &c,unsigned caller) {
    set32(c.r[15],1);
    st32(c.r[18].w[0]+1156u,c.r[15].w[0]);
    c.r[4].d[0]=c.r[caller].d[0];
}

// Only placement and the original context-ready flag are CPU work. The
// camera-local billboard and world anchor remain separate source factors;
// the vertex shader performs the projection for every presentation.
template<bool Selected>
inline void prepare_field_record_basis(Cpu &c) {
    auto &r=c.r;
    if constexpr(Selected)set32(r[15],r[16].w[0]+16u);
    ld128(r[15].w[0]&~15u,r[6]);
    st128(r[Selected ? 19 : 17].w[0]&~15u,r[6]);
    publish_field_basis(c,Selected ? 17 : 19);
    c.budget-=Selected ? 50 : 49; // decoded JAL and slot charge the remaining two
}
inline void prepare_field_list_basis(Cpu &c) {
    publish_field_basis(c,22);c.budget-=14;
}
inline void resume_field_list_basis(Cpu &c) {
    publish_field_basis(c,22);c.budget-=14;
}

// A room anchor projection is independent of the residency decision. Keep
// its exact VU inputs and outputs, and leave the live room walk in charge of
// offsets, residency, resource lifetime and ordered callbacks.
class FieldRegistryProjection {
public:
    static constexpr unsigned call_pc=0x1b00f4, target_pc=0x1afe60;

    void begin(const Cpu &c) {
        const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
        if(epoch!=epoch_) {
            samples_.fill({});
            epoch_=epoch;
            previous_q_numerator_=0;
            observed_=false;
        }
        const auto &v=c.vu0;
        const auto q_numerator=v.vf[0].w[3];
        const auto unchanged=observed_ && previous_q_numerator_==q_numerator &&
            std::memcmp(previous_matrix_.data(),v.vf+16,sizeof previous_matrix_)==0;
        observed_=true;
        previous_q_numerator_=q_numerator;
        std::memcpy(previous_matrix_.data(),v.vf+16,sizeof previous_matrix_);
        // The moving-camera path calls the actual projector directly.
        active_=unchanged && code(call_,call_pc,caller_) && code(target_,target_pc,projector_);
    }

    void end() noexcept { active_=false; }
    [[nodiscard]] bool active() const noexcept { return active_; }

    bool project(Cpu &c,auto invoke) {
        constexpr std::uint32_t sticky=0xfc0;
        const auto slot=c.r[17].w[0];
        const auto source=c.r[5].w[0]&~15u;
        const auto output=c.r[4].w[0];
        // MMIO or a misaligned output must keep the original memory operations.
        if(slot>=samples_.size() || source>=kRamSize || output>=kRamSize || (output&15u)) {
            return invoke();
        }
        auto &v=c.vu0;
        auto &sample=samples_[slot];
        const auto q_numerator=v.vf[0].w[3];
        Reg128 anchor;
        ld128(source,anchor);
        if(sample.valid && sample.q_numerator==q_numerator &&
           std::memcmp(&anchor,&sample.anchor,sizeof anchor)==0 &&
           std::memcmp(v.vf+16,sample.matrix.data(),sizeof sample.matrix)==0) {
            v.vf[4]=anchor;
            v.vf[5]=sample.projected;
            v.vf[6]=sample.fixed;
            v.acc=sample.acc;
            v.q=sample.q;
            v.mac=sample.mac;
            v.status=(v.status&sticky)|sample.status;
            st128(output,v.vf[6]);
            set32(c.r[15],sample.x);
            st32(output,c.r[15].w[0]);
            set32(c.r[15],sample.y);
            c.budget-=20;
            st32(output+4,c.r[15].w[0]);
            c.pc=c.r[31].w[0];
            return true;
        }
        const auto inherited=v.status&sticky;
        // The source only ORs its newly raised sticky flags with inherited
        // flags. Retain the former so a hit never resurrects a caller's flags.
        v.status&=~sticky;
        if(!invoke()) { v.status|=inherited;return false; }
        sample.valid=true;
        sample.q_numerator=q_numerator;
        sample.anchor=anchor;
        std::memcpy(sample.matrix.data(),v.vf+16,sizeof sample.matrix);
        sample.projected=v.vf[5];
        sample.fixed=v.vf[6];
        sample.acc=v.acc;
        sample.q=v.q;
        sample.mac=v.mac;
        sample.status=v.status;
        sample.x=ld32(output);
        sample.y=c.r[15].w[0];
        v.status|=inherited;
        return true;
    }

private:
    template<std::size_t N>
    static bool code(ram_revision::Proof &proof,unsigned pc,
                     const std::array<std::uint32_t,N> &expected) noexcept {
        return proof.check(pc,sizeof expected,[&]{
            return std::memcmp(ram_access_range(pc,sizeof expected),expected.data(),sizeof expected)==0;
        });
    }

    static constexpr std::array<std::uint32_t,4> caller_{
        0x8e050014,0x24a50010,0x0c06bf98,0x03a0202d,
    };
    static constexpr std::array<std::uint32_t,20> projector_{
        0xd8a40000,0x4be481bc,0x4be488bd,0x4be490be,0x4be4994b,
        0x4be503bc,0x4a0003bf,0x4bc0295c,0x4be6297d,0x4a66297c,
        0xf8860000,0x8c8f0000,0x000f7903,0x25eff940,0xac8f0000,
        0x8c8f0004,0x000f7903,0x25eff8e0,0x03e00008,0xac8f0004,
    };
    using Matrix=std::array<Reg128,4>;
    struct Sample {
        Matrix matrix;
        Reg128 anchor,projected,fixed,acc;
        std::uint32_t x,y,q,mac,status,q_numerator;
        bool valid;
    };
    std::array<Sample,2048> samples_{};
    ram_revision::Proof call_,target_;
    Matrix previous_matrix_{};
    std::uint32_t previous_q_numerator_{};
    std::uint64_t epoch_{};
    bool observed_{},active_{};
};

inline FieldRegistryProjection field_registry_projection;

inline void finish_field() {
    field_registry_projection.end();
    finish_qmap_run();
}

inline bool field_call(auto invoke) {
    if(invoke())return true;
    finish_field();
    return false;
}

inline bool field_preempt(auto resume) {
    finish_qmap_run();
    if(resume())return true;
    field_registry_projection.end();
    return false;
}

inline bool project_field(Cpu &c,unsigned depth,auto invoke) {
    if(depth>=kMaxDepth || !field_registry_projection.active())return field_call(invoke);
    return field_call([&]{return field_registry_projection.project(c,invoke);});
}

// A placement run spans separately allocated rooms until a source suspension.
inline unsigned route_field_scene_item(Cpu &c,unsigned depth,auto draw) {
    constexpr unsigned resume=0x1b02d8;
    if(submit_room_segment(c,depth))return resume;
    LocalPlacementRun run;
    prepare_field_scene_basis(c);
    c.r[5].d[0]=c.r[16].d[0];
    run.keep_run=draw();
    if(!run.keep_run)field_registry_projection.end();
    return run.keep_run ? resume : 0;
}

// The main field roster checks registry state before it projects an anchor.
enum class RegistryMember { end, skip, candidate };

inline unsigned field_room_has_placement(const Cpu &c) {
    const auto *room=at1_field_rooms::rooms.at(c.r[17].w[0]);
    if(!room)throw std::runtime_error("missing field room placement owner");
    const auto slot=c.r[16].w[0];
    return slot>=room->roster && slot<room->roster_end;
}

template<bool Begin>
inline RegistryMember select_field_registry_member(Cpu &c) { // 0x1B0090 / 0x1B0094
    auto &r=c.r;
    constexpr auto lane=at1_field_rooms::Rooms::Lane::field;
    const auto first=r[17].w[0];
    const auto index=at1_field_rooms::rooms.advance(c,first,lane,unsigned(!Begin));
    set32(r[17],index);
    c.budget-=5+unsigned(Begin || index!=first);
    const auto *room=at1_field_rooms::rooms.at(index);
    if(!room) {
        r[16].d[0]=r[22].d[0];
        return RegistryMember::end;
    }
    set32(r[16],room->address);
    set32(r[14],room->flags);
    c.budget-=4+3*unsigned(room->active());
    if(room->draws(lane))return RegistryMember::candidate;
    set32(r[17],index+1u);
    return RegistryMember::skip;
}

// The home-room visibility gate combines the projected anchor with authored
// layer offsets and extents. Its margin is wider than the drawable aperture.
inline bool select_field_registry_bounds(Cpu &c) { // 0x1B0138
    auto &r=c.r;
    const auto *room=at1_field_rooms::rooms.at(r[17].w[0]);
    if(!room || room->address!=r[16].w[0])
        throw std::runtime_error("invalid field room visibility owner");
    st32(r[29].w[0]+4,r[13].w[0]);
    const auto compare=[&](unsigned extent,unsigned axis,bool upper) {
        r[15].sd[0]=room->extent[extent];
        set32(r[15],r[15].w[0]+r[axis].w[0]);
        r[15].d[0]=upper ? r[12].sd[0]<r[15].sd[0] : r[15].sd[0]<-350;
        return r[15].d[0]!=0;
    };
    const bool left=compare(1,14,false);c.budget-=6;
    set32(r[12],990);
    if(left){
        set32(r[5],r[16].w[0]+8);--c.budget;
    } else {
        const bool right=compare(0,14,true);c.budget-=5;
        set32(r[5],r[16].w[0]+8);
        if(!right){
            const bool top=compare(3,13,false);c.budget-=5;
            if(top){r[4].sd[0]=0xD00000;return false;}
            const bool bottom=compare(2,13,true);c.budget-=5;
            if(!bottom){set32(r[16],r[16].w[0]+8);return true;}
            set32(r[5],r[16].w[0]+8);--c.budget;
        }
    }
    r[4].sd[0]=0xD00000;--c.budget;return false;
}

template<bool Begin>
inline unsigned field_member(Cpu &c) {
    const auto selected=select_field_registry_member<Begin>(c);
    return selected==RegistryMember::candidate ? 0x1b00c4 : selected==RegistryMember::skip ? 0x1b02ec : 0x1b02fc;
}

inline unsigned field_bounds(Cpu &c) {
    return select_field_registry_bounds(c) ? 0x1b01a4 : 0x1b0194;
}

// The main field-scene list has the same factors, but places its world
// anchor directly into +384 rather than first publishing context +64.
inline void prepare_field_scene_basis(Cpu &c) { // 0x1B0218
    auto &r=c.r;
    set32(r[15],1);st32(r[19].w[0]+1156u,r[15].w[0]);
    r[4].d[0]=r[22].d[0];c.budget-=48;
}

// Source visibility bounds control the local list's authored callbacks. The
// renderer independently clips the resulting visible geometry.
struct LocalQmapAdmission {
    template<class T> using Axes=std::array<T,4>;
    using Extents=Axes<std::int32_t>;
    struct Aperture {
        Axes<unsigned> integer,floating;
        Extents ordered;

        static Aperture centered(unsigned x,unsigned y) noexcept {
            Aperture result;
            result.integer={x-320u,x+320u,y-224u,y+224u};
            for(unsigned axis=0;axis<result.integer.size();++axis) {
                result.floating[axis]=fp::cvt_s_w(result.integer[axis]);
                result.ordered[axis]=fp::key(result.floating[axis]);
            }
            return result;
        }
    };

    unsigned data{};
    Axes<unsigned> source{};
    Extents ordered{};

    static LocalQmapAdmission read(unsigned data) {
        LocalQmapAdmission result{data,{ld32(data+12),ld32(data),ld32(data+16),ld32(data+4)},{}};
        std::ranges::transform(result.source,result.ordered.begin(),fp::key);
        return result;
    }

    [[nodiscard]] unsigned comparison(const Extents &query) const noexcept {
        for(unsigned axis=0;axis<ordered.size();++axis) {
            if(axis&1u ? query[axis]<ordered[axis] : query[axis]>ordered[axis])return axis;
        }
        return unsigned(ordered.size());
    }

    void return_to_ee(Cpu &c,const Aperture &query) const noexcept {
        // The source continuation still observes the last comparison and its
        // instruction charge. Earlier skipped cells have the same continuation.
        constexpr std::array costs{10,17,23,30,29};
        constexpr std::array result_axes{0u,2u,3u,3u,3u};
        const auto stage=comparison(query.ordered);
        const auto axis=std::min(stage,3u);
        set32(c.r[14],data);
        set32(c.r[15],query.integer[result_axes[stage]]);
        c.f[1]=query.floating[axis];
        c.f[0]=source[axis];
        fpu_compare(c,stage==4);
        c.r[2].d[0]=unsigned(stage==4);
        c.budget-=costs[stage];
        c.pc=c.r[31].w[0];
    }
};

inline void test_local_list_bounds(Cpu &c) { // 0x15F5C4
    LocalQmapAdmission::read(ld32(c.r[6].w[0]+36)).return_to_ee(c,
        LocalQmapAdmission::Aperture::centered(c.r[4].w[0],c.r[5].w[0]));
}

template<unsigned Capacity>
struct RosterPages {
    struct Page {
        unsigned address{};
        std::uint64_t revision{};
    };
    std::array<Page,Capacity> pages{};
    unsigned page_count{};

    bool watch(unsigned address,unsigned bytes) {
        if(!field_camera::span(address,bytes))return false;
        constexpr unsigned page_size=1u<<ram_revision::page_shift;
        for(auto page=address&~(page_size-1);page<address+bytes;page+=page_size) {
            const auto used=std::span(pages).first(page_count);
            if(std::ranges::any_of(used,[&](const auto &item){return item.address==page;}))continue;
            if(page_count==pages.size())return false;
            pages[page_count++]={page,ram_revision::stamp(page,1,true)};
        }
        return true;
    }

    bool current() const {
        return std::ranges::all_of(std::span(pages).first(page_count),[](const auto &item) {
            return ram_revision::stamp(item.address,1,false)==item.revision;
        });
    }
};

// The local roster uses 48-byte ordered slots terminated by a null descriptor.
// Its admission bounds and the camera query have independent lifetimes. An
// ordered bounds tree retains that partition even when the camera moves.
class LocalQmapBounds {
public:
    static constexpr unsigned record_bytes=48;
    using Extents=LocalQmapAdmission::Extents;

    void refresh(unsigned first) {
        if(first_==first && input_ && !input_->pending)return;

        first_=first;
        input_=std::make_shared<at1_geometry::WorldResources::InputChange>();
        auto &resources=at1_geometry::world_resources;
        members_.clear();
        for(auto slot=first;field_camera::span(slot,4);slot+=record_bytes) {
            if(!resources.watch_input<SlotDescriptor>(slot,4,{{slot,4}},input_) || !ld32(slot))break;
            if(!field_camera::span(slot,40) ||
               !resources.watch_input<SlotRecord>(slot+36,4,{{slot+36,4}},input_))break;
            const auto data=ld32(slot+36);
            // Fog, material selection and lighting live beside the bounds in
            // the source allocation. Their writes must leave this tree intact.
            if(!field_camera::span(data,20) || !resources.watch_input<LocalQmapAdmission>(
                data,20,{{data,8},{data+12,8}},input_))break;
            members_.push_back(LocalQmapAdmission::read(data));
        }
        tree_.clear();
        tree_.reserve(members_.size()*2);
        if(!members_.empty())build(0,unsigned(members_.size()));
    }

    // Both draw callbacks and a budget suspension may alter the next slot.
    // Skip only complete rejection intervals before either boundary. The last
    // slot is delegated to the remaining guest ABI for its scratch outputs.
    const LocalQmapAdmission *select(Cpu &c,const Extents &query) const noexcept {
        const auto slot=c.r[16].w[0];
        if(slot<first_)return nullptr;
        const auto offset=slot-first_;
        if(offset%record_bytes)return nullptr;
        auto cursor=offset/record_bytes;
        if(cursor>=members_.size())return nullptr;
        const auto &member=members_[cursor];
        if(c.budget<20 || member.comparison(query)==4)return &member;

        const auto begin=cursor;
        auto remaining=c.budget;
        int last_cost=0;
        consume(0,cursor,query,remaining,last_cost);
        if(cursor<=begin+1)return &member;
        c.budget=remaining+last_cost;
        set32(c.r[16],first_+(cursor-1)*record_bytes);
        return &members_[cursor-1];
    }

private:
    struct SlotDescriptor {};
    struct SlotRecord {};
    struct Node {
        unsigned begin,end,right;
        Extents lower,upper;

        [[nodiscard]] int rejected_cost(const Extents &query) const noexcept {
            // These are boundary charges for the still-active EE scheduler.
            // To charge an entire interval, its members must all reject at the
            // same comparison, including the list's advance and branch costs.
            constexpr std::array costs{20,27,33,40};
            for(unsigned axis=0;axis<query.size();++axis) {
                const bool lesser=(axis&1u)!=0;
                const auto agree=lesser ? lower[axis] : upper[axis];
                const auto disagree=lesser ? upper[axis] : lower[axis];
                if(lesser ? query[axis]<agree : query[axis]>agree)return costs[axis];
                if(lesser ? query[axis]<disagree : query[axis]>disagree)return 0;
            }
            return 0;
        }
    };

    void build(unsigned begin,unsigned end) {
        const auto index=tree_.size();
        const auto &bounds=members_[begin].ordered;
        tree_.push_back({begin,end,0,bounds,bounds});
        if(end-begin==1)return;
        const auto middle=begin+(end-begin)/2;
        build(begin,middle);
        tree_[index].right=unsigned(tree_.size());
        build(middle,end);
        auto &node=tree_[index];
        const auto &left=tree_[index+1];
        const auto &right=tree_[node.right];
        for(unsigned axis=0;axis<node.lower.size();++axis) {
            node.lower[axis]=std::min(left.lower[axis],right.lower[axis]);
            node.upper[axis]=std::max(left.upper[axis],right.upper[axis]);
        }
    }

    bool consume(unsigned index,unsigned &cursor,const Extents &query,int &remaining,int &last_cost) const {
        const auto &node=tree_[index];
        if(cursor>=node.end)return true;
        if(const auto cost=node.rejected_cost(query)) {
            const auto skip=std::min(node.end-cursor,unsigned(remaining/cost));
            cursor+=skip;
            remaining-=int(skip)*cost;
            if(skip)last_cost=cost;
            return cursor==node.end;
        }
        return node.right && consume(index+1,cursor,query,remaining,last_cost) &&
            consume(node.right,cursor,query,remaining,last_cost);
    }

    unsigned first_{};
    std::shared_ptr<at1_geometry::WorldResources::InputChange> input_;
    std::vector<LocalQmapAdmission> members_;
    std::vector<Node> tree_;
};

// A consecutive region of Type-50/51 placements can be retained as a single
// draw run. Its cells may use any of the five layouts. Lighting, palettes and
// surface sampling that perform ordered work delimit these runs.
struct LocalQmapDrawRun {
    using Roster=at1_geometry::WorldPlacementRoster;
    static constexpr std::array kind_route{0x15f790u,0x15f7a4u,0x15f7b8u,0x15f7ccu,0x15f7e0u};
    static constexpr unsigned record_bytes=LocalQmapBounds::record_bytes;
    static constexpr unsigned kind_table=0x992ea8, type_table=0x992ebc;
    static constexpr unsigned context_mode_table=0x992a80;
    static constexpr unsigned fog_callback=0x58eba8;
    static constexpr unsigned tint_address=0xc265d0;
    static int guest_cost(unsigned kind) noexcept {
        return (kind==4 ? 178 : 179)+field_light::inactive_light_costs[kind];
    }

    unsigned first{},last{},context{};
    std::uint64_t epoch{},device{},textures{};
    bool examined{}, alpha_from_record{}, inactive_lights{};
    RosterPages<32> source;
    scene_source::Basis billboard;
    unsigned tint{};
    int examined_x{},examined_y{};
    int total_cost{};
    std::array<int,4> aperture{-1000000,-1000000,1000000,1000000};
    std::shared_ptr<const Roster> roster;

    bool admits(int x,int y) const noexcept {
        return x>=aperture[0] && y>=aperture[1] && x<=aperture[2] && y<=aperture[3];
    }

    bool narrow_aperture(unsigned data,int x,int y) {
        const auto axis=[](unsigned at){return double(std::bit_cast<float>(ld32(at)));};
        const auto left=axis(data),top=axis(data+4),right=axis(data+12),bottom=axis(data+16);
        const auto bounded=[](double value){return std::isfinite(value) && std::abs(value)<1000000.;};
        if(!bounded(left)||!bounded(top)||!bounded(right)||!bounded(bottom))return false;
        auto limited=aperture;
        // Exact integer-to-single conversion holds over this interval.
        // Leave the equality edges to the ordinary EE admission predicate.
        limited[0]=std::max(limited[0],int(std::floor(left-320))+1);
        limited[1]=std::max(limited[1],int(std::floor(top-224))+1);
        limited[2]=std::min(limited[2],int(std::ceil(right+320))-1);
        limited[3]=std::min(limited[3],int(std::ceil(bottom+224))-1);
        if(x<limited[0] || y<limited[1] || x>limited[2] || y>limited[3])return false;
        aperture=limited;
        return true;
    }

    std::shared_ptr<const scene_source::WorldDraw> existing_member(unsigned slot,unsigned kind,int x,int y) {
        if(kind>=world_records.size() || (kind<2 && !inactive_lights) ||
           !source.watch(slot,40) || !source.watch(world_records[kind].tag,32) ||
           ld32(kind_table+kind*4)!=kind_route[kind])return {};
        const auto descriptor=ld32(slot),data=ld32(slot+36);
        const auto layout=world_records[kind];
        if(!source.watch(descriptor,16) || !source.watch(data,layout.bytes))return {};
        const auto type=ld32(descriptor+12);
        if((type!=50 && type!=51) || ld32(type_table+4*type)!=0x160ccc ||
           ld32(context_mode_table+4*(type-43))!=0x159f38)return {};
        const auto index=std::int16_t(ld16(descriptor+8));
        const auto base=ld32(descriptor);
        if(index<0 || !field_camera::span(base,20))return {};
        const auto row=base+20*unsigned(index);
        if(!source.watch(row,20) || std::int16_t(ld16(row+14))>=256)return {};
        const auto handle=std::int16_t(ld16(data+layout.handle));
        const auto ctx=ld8(data+layout.handle+3);
        const auto texture=at1_texture_manager::descriptors+unsigned(handle)*at1_texture_manager::stride;
        if(handle<5 || ctx>1 || !source.watch(texture,at1_texture_manager::stride) ||
           ld16(texture+16)>1 || !at1_texture_manager::image_ready(texture) ||
           (ld16(texture+16) && (ld16(texture+304)!=ld16(texture+306) ||
                                !at1_texture_manager::palette_ready(texture))))return {};
        const bool alternate=(ld16(data+layout.flags)&1u)!=0;
        if(kind<2 && alternate)return {};
        const auto color=data+layout.fog+(alternate ? 4u : 0u);
        if(ld8(color+3)!=255)return {};
        const auto instance=(0x51ull<<56)|(std::uint64_t(context&0x1ffffffu)<<25)|slot;
        const auto key=(std::uint64_t(kind)<<56)|(instance&0x00ffffffffffffffull);
        const auto [attachment,lifetime]=at1_geometry::world_resources.get_attachment<Placement>(data,key);
        if(!attachment || !attachment->value)return {};
        const auto &draw=attachment->value;
        const auto tex0=ld64(texture+32);
        const auto primitive=unsigned((ld64(layout.tag+16*ctx)>>47)&0x7ff);
        const bool rectangle=kind==0 || kind==2 || kind==4;
        const auto owner=at1_qmap_atlas::source(slot,data,rectangle,kind==1 ? 0 : kind);
        const auto cell=owner ? source_cell(*owner) : std::nullopt;
        const auto color_tint=alpha_from_record && kind==4
            ? (tint&0x00ffffffu)|(unsigned(ld8(data+25))<<24) : tint;
        if(draw->lifetime!=lifetime || draw->instance!=instance || draw->tint!=color_tint ||
           draw->fog!=255.f || draw->prim!=primitive || draw->tex0!=tex0 || draw->material ||
           (draw->palette_source && draw->palette_source.order==scene_source::PaletteSource::Order::linear) ||
           draw->image_source!=at1_texture_manager::image_source(texture) ||
           draw->palette_source!=at1_texture_manager::palette_source(texture,tex0) ||
           attachment->atlas_input!=cell ||
           std::memcmp(draw->anchor.data(),ram_access_range(slot+16,sizeof draw->anchor),sizeof draw->anchor) ||
           std::memcmp(draw->billboard.data(),billboard.data(),sizeof billboard))return {};
        std::shared_ptr<const scene_source::WorldGeometry> geometry;
        switch(kind) {
        case 0: geometry=world_geometry<0>(data);break;
        case 1: geometry=world_geometry<1>(data);break;
        case 2: geometry=world_geometry<2>(data);break;
        case 3: geometry=world_geometry<3>(data);break;
        case 4: geometry=world_geometry<4>(data);break;
        }
        if(draw->geometry!=geometry || !narrow_aperture(data,x,y))return {};
        return draw;
    }

    [[gnu::noinline]] void examine(int x,int y) {
        examined=true;examined_x=x;examined_y=y;
        if(!source.watch(kind_table,4*kind_route.size()) || !source.watch(type_table+50*4,8) ||
           !source.watch(context_mode_table+4*(50-43),8))return;
        Roster entries;
        int cost=0,last_cost=0;
        for(auto slot=first;field_camera::span(slot,40) && ld32(slot);
            slot+=record_bytes) {
            const auto kind=ld8(slot+32);
            auto member=existing_member(slot,kind,x,y);
            if(!member)break;
            last_cost=guest_cost(kind);
            cost+=last_cost;
            entries.push_back(std::move(member));last=slot;
        }
        if(entries.size()<5 || !source.current())return;
        // The last member crosses back to the EE boundary. It restores the
        // scratch state expected by callers still using the source ABI.
        entries.pop_back();
        total_cost=cost-last_cost;
        roster=std::make_shared<const Roster>(std::move(entries));
    }
};

struct LocalQmapRoom {
    mutable LocalQmapDrawRun draw_run;
    mutable LocalQmapBounds bounds;
};

[[gnu::noinline]] inline bool publish_local_qmap_run(Cpu &c,unsigned depth,const LocalQmapRoom &owner) {
    constexpr auto max_direct_depth=kMaxDepth-2;
    const auto publish=at1_geometry::world_placement_batch_submit.load(std::memory_order_acquire);
    const auto context=c.r[17].w[0],first=c.r[16].w[0];
    if(!publish || depth>=max_direct_depth || c.budget<4*179 || !field_camera::span(first,40))return false;
    if(!field_camera::span(context,664) || ld32(context+656)!=1 || ld32(context+660)!=1 ||
       ld32(LocalQmapDrawRun::fog_callback))return false;
    const int x=std::int32_t(c.f[0]),y=std::int32_t(fp::cvt_w_s(c.f[20]));
    const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    const auto device=at1_tim2_transfer::publication_epoch.load(std::memory_order_acquire);
    const auto textures=at1_tim2_transfer::descriptor_revision;
    unsigned tint=0;
    for(unsigned i=0;i<4;++i)tint|=(ld32(LocalQmapDrawRun::tint_address+4*i)&255u)<<(8*i);
    const bool alpha_from_record=ld32(LocalQmapDrawRun::tint_address+12)==128;
    const bool inactive_lights=field_light::inactive() && field_light::verified_source(false);
    auto &section=owner.draw_run;
    if(section.first!=first || section.context!=context || section.epoch!=epoch ||
       section.device!=device || section.textures!=textures || section.tint!=tint ||
       section.alpha_from_record!=alpha_from_record || section.inactive_lights!=inactive_lights ||
       std::memcmp(section.billboard.data(),ram_access_range(context+336,sizeof section.billboard),sizeof section.billboard) ||
       (section.examined && !section.source.current()) ||
       (section.roster ? !section.admits(x,y) : section.examined_x!=x || section.examined_y!=y)) {
        section={};
        section.first=first;section.context=context;section.epoch=epoch;section.device=device;
        section.textures=textures;section.tint=tint;section.alpha_from_record=alpha_from_record;
        section.inactive_lights=inactive_lights;
        section.examined_x=x;section.examined_y=y;
        std::memcpy(section.billboard.data(),ram_access_range(context+336,sizeof section.billboard),sizeof section.billboard);
        // Existing placement versions are prepared by the ordinary resource
        // owners before the first registration of a section.
        return false;
    }
    if(!section.examined)section.examine(x,y);
    if(!section.roster || !device || section.total_cost>c.budget)return false;
    const auto *camera=field_camera::resolve_lease(context);
    if(!camera)throw std::runtime_error("Qmap static section camera is not published");
    if(!publish(c,ld32(context),section.roster,*camera,(*camera)->sample))
        throw std::runtime_error("Qmap static section publication failed");
    c.budget-=section.total_cost;
    set32(c.r[16],section.last);
    return true;
}

// Authenticated local Qmap roster, before any perspective projection. The
// sentinel and slot reads occur after callbacks; the list is not immutable.
inline void route_local_list(Cpu &c,unsigned pc,unsigned depth,auto draw) {
    const LocalPlacementRun placements;
    auto &r=c.r;auto &f=c.f;auto &v=c.vu0;
    unsigned first=0;
    std::shared_ptr<const LocalQmapRoom> room;
    const auto center=[&](unsigned direction) {
        ld128(r[29].w[0]&~15u,v.vf[4]);
        ld128(direction&~15u,v.vf[5]);
        vu::mul4<0>(v,14,5,4,5);
        vu::addbc4<0>(v,8,5,5,v.vf[5].w[1]);
        vu::addbc4<1>(v,8,5,5,v.vf[5].w[2]);
        r[2]=v.vf[5];f[0]=r[2].w[0];
    };
    switch(pc) {
    case 0x15F63C: {
        set32(r[29],r[29].w[0]-48);
        const auto sp=r[29].w[0];
        st64(sp+16,r[16].d[0]);st64(sp+24,r[17].d[0]);st64(sp+32,r[31].d[0]);
        st32(sp+44,f[21]);st32(sp+40,f[20]);
        r[17].d[0]=r[4].d[0];r[16].d[0]=r[5].d[0];
        const auto source=r[6].w[0];
        set32(r[15],source+22784);ld128(r[15].w[0]&~15u,r[8]);st128(sp&~15u,r[8]);
        for(unsigned offset:{0u,8u}) {
            f[1]=ld32(source+9376+offset/2);
            f[0]=ld32(sp+offset);
            f[0]=fp::ee::sub(c.fcr31,f[0],f[1]);st32(sp+offset,f[0]);
        }
        set32(r[15],source+22944);center(r[15].w[0]);f[21]=f[0]^fp::kSign;
        set32(r[6],source+22960);center(r[6].w[0]);
        set32(r[15],ld32(r[5].w[0]));
        c.budget-=39;f[20]=f[0]^fp::kSign;
        if(!r[15].d[0])goto done;
        f[0]=fp::cvt_w_s(f[21]);--c.budget;
        first=r[16].w[0];
        if(depth<kMaxDepth && c.budget>0 && field_camera::span(first,40)) {
            room=at1_geometry::world_resources.get_object<LocalQmapRoom>(first,4,
                [=]{return std::span<const std::uint8_t>(ram_access_range(first,4),4);},
                [](LocalQmapRoom &,std::span<const std::uint8_t>){return true;},r[17].w[0]);
            if(room)publish_local_qmap_run(c,depth,*room);
        }
        goto test;
    }
    case 0x15F6DC:test: {
        const auto y=fp::cvt_w_s(f[20]);
        const auto aperture=LocalQmapAdmission::Aperture::centered(f[0],y);
        const LocalQmapAdmission *admission=nullptr;
        if(room) {
            room->bounds.refresh(first);
            admission=room->bounds.select(c,aperture.ordered);
        }
        set32(r[4],f[0]);f[0]=y;set32(r[5],y);
        c.budget-=5;r[6].d[0]=r[16].d[0];
        set32(r[31],0x15F6F0);
        if(depth>=kMaxDepth){c.pc=0x15F5C4;return;}
        if(admission)admission->return_to_ee(c,aperture);
        else LocalQmapAdmission::read(ld32(r[6].w[0]+36)).return_to_ee(c,aperture);
    }
        [[fallthrough]];
    case 0x15F6F0:
        c.budget-=2;
        if(!r[2].d[0]){set32(r[16],r[16].w[0]+48);goto next;}
        r[4].d[0]=r[17].d[0];c.budget-=3;
        r[5].d[0]=r[16].d[0];
        if(!draw())return;
        [[fallthrough]];
    case 0x15F704:
        set32(r[16],r[16].w[0]+48);--c.budget;
    next:
        set32(r[15],ld32(r[16].w[0]));c.budget-=3;
        if(r[15].d[0]) {
            f[0]=fp::cvt_w_s(f[21]);
            if(c.budget<0 && preempt(c)){c.pc=0x15F6DC|kUnwind;return;}
            goto test;
        }
        goto done;
    case 0x15F710:
        f[0]=fp::cvt_w_s(f[21]);--c.budget;
    done:
        const auto sp=r[29].w[0];
        r[16].d[0]=ld64(sp+16);r[17].d[0]=ld64(sp+24);r[31].d[0]=ld64(sp+32);
        f[21]=ld32(sp+44);f[20]=ld32(sp+40);
        c.budget-=7;set32(r[29],sp+48);c.pc=r[31].w[0];return;
    }
}

// Registered room placements already own the material. Let the original
// descriptor callbacks handle all other items, preserving their return PCs.
inline bool begin_item(Cpu &c) {
    const auto blend=at1_field_rooms::rooms.qmap_material(c.r[5].w[0]);
    if(!blend)return false;
    c.r[16].d[0]=c.r[5].d[0];
    c.budget-=5;
    at1_qmap_material::begin_visible(c,c.r[17].w[0],*blend);
    return true;
}

inline bool finish_item(Cpu &c) {
    const auto blend=at1_field_rooms::rooms.qmap_material(c.r[16].w[0]);
    if(!blend) {
        set32(c.r[14],ld32(c.r[16].w[0]));
        return false;
    }
    at1_qmap_material::finish_visible(c,*blend);
    c.r[16].d[0]=ld64(c.r[29].w[0]);
    return true;
}

// An authored local record keeps the original field values and store order,
// but its page is watched by the resident mesh owner. Stage one writer's
// stores and publish each contiguous run of written bytes once instead of once
// per field. Unwritten gaps are neither rewritten nor announced. Batch only
// direct CPU-owned RAM: per-store EE accesses must retain the order of pending
// RAM completion, and material reads through the slow path have side effects.
template<unsigned First,unsigned Bytes>
class RecordStores {
    static_assert(Bytes>0 && Bytes<=128);
    std::uint32_t base_;
    bool staged_;
    std::array<std::uint8_t,Bytes> data_{};
    std::bitset<Bytes> written_{};
    static bool can_stage(std::uint32_t record,std::optional<std::uint32_t> material) {
        // Material is read as a halfword at +0 and a byte at +14.
        constexpr unsigned material_bytes=15;
        if(record>kRamSize-First-Bytes || (material && *material>kRamSize-material_bytes))return false;
        if(!deferred_ram::pending.load(std::memory_order_relaxed))return true;
        // Prove both ranges without materializing any queued bytes. If this
        // isn't the EE owner, let the original access report the violation.
        return deferred_ram::active && ram_uncontended_span(record+First,Bytes).size()==Bytes &&
            (!material || ram_uncontended_span(*material,material_bytes).size()==material_bytes);
    }
    bool inside(std::uint32_t address,unsigned bytes) const noexcept {
        return staged_ && address>=base_ && std::uint64_t(address)+bytes<=std::uint64_t(base_)+Bytes;
    }
    template<class T> void store(std::uint32_t address,T value) {
        if(inside(address,sizeof value)) {
            const auto at=address-base_;
            std::memcpy(data_.data()+at,&value,sizeof value);
            for(unsigned i=0;i<sizeof value;++i)written_.set(at+i);
            return;
        }
        // Any other store, including an alias of the record, follows the
        // bytes already authored.
        publish();
        if constexpr(sizeof value==1)ps2::st8(address,value);
        else if constexpr(sizeof value==2)ps2::st16(address,value);
        else ps2::st32(address,value);
    }
    template<class T> T load(std::uint32_t address) {
        auto value=[&] {
            if constexpr(sizeof(T)==1)return ps2::ld8(address);
            else if constexpr(sizeof(T)==2)return ps2::ld16(address);
            else return ps2::ld32(address);
        }();
        if(written_.any() && address<base_+Bytes && base_<address+sizeof(T)) {
            auto *bytes=reinterpret_cast<std::uint8_t *>(&value);
            for(unsigned i=0;i<sizeof(T);++i) {
                const auto at=address+i-base_;
                if(at<Bytes && written_[at])bytes[i]=data_[at];
            }
        }
        return value;
    }
public:
    explicit RecordStores(std::uint32_t record,std::optional<std::uint32_t> material={})
        : base_(record+First),staged_(can_stage(record,material)) {}
    RecordStores(const RecordStores &)=delete;
    RecordStores &operator=(const RecordStores &)=delete;
    void st8(std::uint32_t address,std::uint8_t value) {store(address,value);}
    void st16(std::uint32_t address,std::uint16_t value) {store(address,value);}
    void st32(std::uint32_t address,std::uint32_t value) {store(address,value);}
    std::uint8_t ld8(std::uint32_t address) {return load<std::uint8_t>(address);}
    std::uint16_t ld16(std::uint32_t address) {return load<std::uint16_t>(address);}
    std::uint32_t ld32(std::uint32_t address) {return load<std::uint32_t>(address);}
    // Must precede any consumer of the record, including its mesh lookup.
    void publish() {
        if(written_.none())return;
        for(unsigned i=0;i<Bytes;) {
            if(!written_[i]) {++i;continue;}
            auto end=i+1;
            while(end<Bytes && written_[end])++end;
            copy_to_ram(base_+i,data_.data()+i,end-i);
            i=end;
        }
        written_.reset();
    }
};

// The full-precision sprite publishes two local corners and atlas bounds.
// Keep the existing direct 0x161400 entry for the second half.
inline void author_local_sprite(Cpu &c) { // 0x1613C0
    auto &r=c.r;
    const auto &f=c.f;
    set32(r[14],ld32(r[4].w[0]+36));
    const auto record=r[14].w[0];
    RecordStores<0,28> out(record);
    const std::array<std::uint32_t,6> xyz{f[12],f[13],f[14],f[15],f[16],f[14]};
    for(unsigned i=0;i<xyz.size();++i) out.st32(record+4*i,xyz[i]);
    for(unsigned i=0;i<2;++i) {
        c.f[0]=fp::cvt_w_s(f[17+i]);
        set32(r[15],c.f[0]<<4);
        out.st16(record+24+2*i,std::uint16_t(r[15].w[0]));
    }
    c.f[0]=fp::cvt_w_s(f[19]);
    c.budget-=16;
    out.publish();
}

inline void finish_local_sprite(Cpu &c) { // 0x161400
    auto &r=c.r;
    const auto record=r[14].w[0];
    RecordStores<28,17> out(record,r[6].w[0]);
    const auto upper_uv=[&](unsigned at) {
        set32(r[15],(c.f[0]<<4)+16u);
        out.st16(record+at,std::uint16_t(r[15].w[0]));
    };
    upper_uv(28);
    c.f[0]=fp::cvt_w_s(c.f[1]);
    upper_uv(30);
    r[15].d[0]=out.ld16(r[6].w[0]);out.st16(record+32,std::uint16_t(r[15].w[0]));
    r[15].d[0]=out.ld8(r[6].w[0]+14);out.st8(record+34,std::uint8_t(r[15].w[0]));
    out.st8(record+35,std::uint8_t(r[5].w[0]));
    set32(r[13],0u-1);
    for(unsigned at:{40u,37u,38u,39u}) out.st8(record+at,255);
    set32(r[15],out.ld32(record+36));set32(r[12],0u-2);
    r[15].d[0]&=r[12].d[0];out.st32(record+36,r[15].w[0]);
    for(unsigned at:{44u,41u,42u}) out.st8(record+at,255);
    c.budget-=28;
    out.st8(record+43,255); // original branch delay slot
    out.publish();
    (void)world_geometry<0>(record);
}

// Own the kind-1 asset's pre-projection local quad. Geometry and atlas
// coordinates come from the live asset author's values, not projected XY.
// The guest record publication remains until its other callers are native.
inline void author_local_quad(Cpu &c) { // 0x161470
    struct LocalPoint { std::uint32_t x,y,z; };
    const auto &f=c.f;
    const std::array<LocalPoint,4> points{{
        {f[12],f[13],f[14]}, {f[15],f[13],f[14]},
        {f[12],f[16],f[14]}, {f[15],f[16],f[14]}
    }};
    auto &r=c.r;
    set32(r[15],ld32(r[4].w[0]+36));
    const auto record=r[15].w[0];
    RecordStores<0,77> out(record,r[6].w[0]);
    for(unsigned i=0;i<points.size();++i) {
        const auto &v=points[i];
        out.st32(record+12*i,v.x);out.st32(record+12*i+4,v.y);out.st32(record+12*i+8,v.z);
    }
    const auto uv=[&](unsigned reg,unsigned scalar,bool last) {
        c.f[0]=fp::cvt_w_s(scalar);
        set32(r[reg],(c.f[0]<<4)+(last?16u:0u));
        return std::uint16_t(r[reg].w[0]);
    };
    const auto u0=uv(12,f[17],false);out.st16(record+48,u0);
    const auto v0=uv(14,f[18],false);out.st16(record+50,v0);
    const auto u1=uv(13,f[19],true);out.st16(record+52,u1);
    out.st16(record+54,v0);out.st16(record+56,u0);
    const auto v1=uv(14,f[1],true);out.st16(record+58,v1);
    out.st16(record+60,u1);out.st16(record+62,v1);
    r[14].d[0]=out.ld16(r[6].w[0]);out.st16(record+64,std::uint16_t(r[14].w[0]));
    r[14].d[0]=out.ld8(r[6].w[0]+14);out.st8(record+66,std::uint8_t(r[14].w[0]));
    out.st8(record+67,std::uint8_t(r[5].w[0]));
    set32(r[13],0u-1);
    for(unsigned at:{72u,69u,70u,71u}) out.st8(record+at,255);
    set32(r[14],out.ld32(record+68));set32(r[12],0u-2);
    r[14].d[0]&=r[12].d[0];out.st32(record+68,r[14].w[0]);
    for(unsigned at:{76u,73u,74u}) out.st8(record+at,255);
    c.budget-=54;
    out.st8(record+75,255); // original branch delay slot
    out.publish();
    (void)world_geometry<1>(record);
}

// Kind 3 shares the same local shape and atlas coordinates as the full
// precision quad, but publishes signed 16-bit positions in an interleaved slot.
inline void author_local_compact_quad(Cpu &c) { // 0x161708
    auto &r=c.r;
    const auto &f=c.f;
    set32(r[14],ld32(r[4].w[0]+36));
    const auto record=r[14].w[0];
    RecordStores<0,59> out(record,r[6].w[0]);
    const auto convert=[&](unsigned reg,unsigned scalar) {
        c.f[0]=fp::cvt_w_s(scalar);
        set32(r[reg],c.f[0]);
        return std::uint16_t(r[reg].w[0]);
    };
    const auto x0=convert(11,f[12]);out.st16(record+4,x0);
    const auto y0=convert(13,f[13]);out.st16(record+6,y0);
    const auto z=convert(15,f[14]);out.st16(record+8,z);
    const auto x1=convert(12,f[15]);out.st16(record+14,x1);
    out.st16(record+16,y0);out.st16(record+18,z);out.st16(record+24,x0);
    const auto y1=convert(13,f[16]);out.st16(record+26,y1);
    out.st16(record+28,z);out.st16(record+34,x1);out.st16(record+36,y1);out.st16(record+38,z);
    const auto uv=[&](unsigned reg,unsigned scalar,bool last) {
        convert(reg,scalar);
        set32(r[reg],(r[reg].w[0]<<4)+(last?16u:0u));
        return std::uint16_t(r[reg].w[0]);
    };
    const auto u0=uv(12,f[17],false);out.st16(record,u0);
    const auto v0=uv(15,f[18],false);out.st16(record+2,v0);
    const auto u1=uv(13,f[19],true);out.st16(record+10,u1);
    out.st16(record+12,v0);out.st16(record+20,u0);
    const auto v1=uv(15,f[1],true);out.st16(record+22,v1);
    out.st16(record+30,u1);out.st16(record+32,v1);
    r[15].d[0]=out.ld16(r[6].w[0]);out.st16(record+40,std::uint16_t(r[15].w[0]));
    r[15].d[0]=out.ld8(r[6].w[0]+14);out.st8(record+42,std::uint8_t(r[15].w[0]));
    out.st8(record+43,std::uint8_t(r[5].w[0]));
    out.st16(record+46,0);out.st16(record+44,0);out.st8(record+48,0);
    set32(r[13],0u-1);
    for(unsigned at:{54u,51u,52u,53u}) out.st8(record+at,255);
    r[15].d[0]=out.ld16(record+50)&65534ull;out.st16(record+50,std::uint16_t(r[15].w[0]));
    for(unsigned at:{58u,55u,56u,57u}) out.st8(record+at,255);
    c.budget-=65;
    out.publish();
    (void)world_geometry<3>(record);
}

// Kinds 2 and 4 share their two local corners, atlas bounds and material
// prefix. The record register and the subsequent ABI writes differ.
template<unsigned RecordReg>
inline std::uint32_t local_compact_record(Cpu &c) {
    set32(c.r[RecordReg],ld32(c.r[4].w[0]+36));
    return c.r[RecordReg].w[0];
}
template<class Stores>
inline void write_local_compact_pair(Cpu &c,std::uint32_t record,Stores &out) {
    auto &r=c.r;
    const auto &f=c.f;
    const auto store_x_y=[&](unsigned offset,unsigned scalar) {
        c.f[0]=fp::cvt_w_s(scalar);set32(r[15],c.f[0]);
        out.st16(record+offset,std::uint16_t(r[15].w[0]));
    };
    store_x_y(4,f[12]);store_x_y(6,f[13]);
    c.f[0]=fp::cvt_w_s(f[14]);set32(r[14],c.f[0]);
    const auto z=std::uint16_t(r[14].w[0]);out.st16(record+8,z);
    store_x_y(14,f[15]);store_x_y(16,f[16]);out.st16(record+18,z);
    const auto uv=[&](unsigned offset,unsigned scalar,bool last) {
        c.f[0]=fp::cvt_w_s(scalar);
        set32(r[15],(c.f[0]<<4)+(last?16u:0u));
        out.st16(record+offset,std::uint16_t(r[15].w[0]));
    };
    uv(0,f[17],false);uv(2,f[18],false);uv(10,f[19],true);uv(12,f[1],true);
    r[15].d[0]=out.ld16(r[6].w[0]);out.st16(record+20,std::uint16_t(r[15].w[0]));
    r[15].d[0]=out.ld8(r[6].w[0]+14);out.st8(record+22,std::uint8_t(r[15].w[0]));
    out.st8(record+23,std::uint8_t(r[5].w[0]));
}

inline void author_local_compact_plain_pair(Cpu &c) { // 0x161548
    auto &r=c.r;
    const auto record=local_compact_record<13>(c);
    RecordStores<0,39> out(record,r[6].w[0]);
    write_local_compact_pair(c,record,out);
    out.st16(record+26,0);out.st16(record+24,0);out.st8(record+28,0);
    set32(r[14],0u-1);
    for(unsigned at:{34u,31u,32u,33u}) out.st8(record+at,255);
    r[15].d[0]=out.ld16(record+30)&65534ull;out.st16(record+30,std::uint16_t(r[15].w[0]));
    for(unsigned at:{38u,35u,36u}) out.st8(record+at,255);
    c.budget-=56;
    out.st8(record+37,255); // original branch delay slot
    out.publish();
    (void)world_geometry<2>(record);
}

// Kind 4's original initializer call and its resume edge stay in AOT.
inline void author_local_compact_pair(Cpu &c) { // 0x161628
    const auto record=local_compact_record<16>(c);
    RecordStores<0,24> out(record,c.r[6].w[0]);
    write_local_compact_pair(c,record,out);
    c.budget-=40;
    out.publish();
}

inline void finish_local_compact_pair(Cpu &c) { // 0x1616D0
    auto &r=c.r;
    const auto record=r[16].w[0];
    RecordStores<24,28> out(record);
    out.st8(record+25,0);set32(r[14],0u-1);
    for(unsigned at:{47u,44u,45u,46u}) out.st8(record+at,255);
    r[15].d[0]=out.ld16(record+24)&65534ull;out.st16(record+24,std::uint16_t(r[15].w[0]));
    for(unsigned at:{51u,48u,49u}) out.st8(record+at,255);
    c.budget-=14;
    out.st8(record+50,255); // original branch delay slot
    out.publish();
    (void)world_geometry<4>(record);
}

} // namespace ps2::at1_qmap_atlas
