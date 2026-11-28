#pragma once

#include "at1_atlas_dma.hpp"
#include "at1_field_camera.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_scene_visibility.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <optional>

namespace ps2::at1_qmap_atlas {
inline constexpr std::uint64_t sprite_namespace=0x51ull<<56;
// The original type-50/51 descriptor owns the flattened quad's resource and
// UV record. Resolve it once for both emitted cells and culled native quads;
// a map address, a texture handle or one captured record is never an owner.
struct Source {
    const std::uint8_t *row;
    unsigned kind, handle;
};
inline std::optional<Source> source(unsigned slot, unsigned data, bool sprite=false, unsigned compact_kind=0) noexcept {
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    const auto span=[](unsigned p,unsigned n){return p && p<=kRamSize-n;};
    if (!span(slot,40) || !span(data,sprite?(compact_kind==4?52u:compact_kind==2?39u:45u):(compact_kind==3?59u:80u)) ||
        ram[slot+32]!=(sprite?compact_kind:(compact_kind==3?3:1)) || word<unsigned>(ram+slot+36)!=data)
        return {};
    const auto descriptor=word<unsigned>(ram+slot);
    if (!span(descriptor,16)) return {};
    const auto kind=word<unsigned>(ram+descriptor+12);
    if (kind!=50 && kind!=51) return {};
    const auto records=word<unsigned>(ram+descriptor);
    const auto index=word<std::int16_t>(ram+descriptor+8);
    if(!span(records,20) || index<0) return {};
    const auto record=records+unsigned(index)*20;
    if (!span(record,20)) return {};
    const auto *row=ram+record;
    const auto handle=word<std::uint16_t>(ram+data+(sprite?(compact_kind?20:32):(compact_kind==3?40:64)));
    if (handle>0x7fffu || handle!=word<std::uint16_t>(row)) return {};
    return Source{row,kind,handle};
}

// The original writer's cell receipt follows the same emitted packet.
// Type 51 arbitrary UV and mirrored/non-rectangular records do not get
// inferred atlas limits.
inline std::optional<atlas_dma::Cell> source_cell(const Source &owner) noexcept {
    using atlas_dma::word;
    if(owner.kind!=50)return {};
    const auto *p=owner.row;
    const atlas_dma::Cell cell{word<std::uint16_t>(p+2),word<std::uint16_t>(p+4),
                               word<std::uint16_t>(p+6),word<std::uint16_t>(p+8)};
    if(cell.left>cell.right || cell.top>cell.bottom ||
       word<std::uint16_t>(p+10)!=cell.right-cell.left+1 ||
       word<std::uint16_t>(p+12)!=cell.bottom-cell.top+1)return {};
    return cell;
}

// The native field placement author supplies the actual matrix factors.
// A matching local-corner intake consumes this receipt once, before divide;
// only its completed original packet writer may seal the resulting value.
namespace quad_source {
struct Placement {
    unsigned context{},slot{};
    scene_source::Qmap value{};
    std::array<Reg128,4> prepared{};
};
struct Pending {
    unsigned sp{},slot{},data{},context{};
    atlas_dma::Motion identity{};
    scene_source::Qmap value{};
    scene_source::Matrix chart{};
};
inline Placement placement{};
inline std::array<Pending,8> pending{};
inline std::uint64_t producer_epoch{};
inline unsigned next{};
inline bool epoch() noexcept {
    const auto id=atlas_dma::epoch.load(std::memory_order_relaxed);
    if(!id || id>UINT32_MAX)return false;
    if(producer_epoch!=id){producer_epoch=id;placement={};pending={};next=0;}
    return true;
}
inline bool disjoint(unsigned a,unsigned n,unsigned b,unsigned m) noexcept {
    return std::uint64_t(a)+n<=b || std::uint64_t(b)+m<=a;
}
inline bool motion_enabled() noexcept {
    return atlas_dma::quad_lifetimes::enabled.load(std::memory_order_relaxed);
}
inline bool camera_enabled() noexcept {
    return atlas_dma::quad_kick::camera_enabled.load(std::memory_order_relaxed);
}
inline void invalidate_placement() noexcept { placement.context=0; }
inline void place(const Cpu &c,unsigned context,unsigned slot,bool layout,bool copied_anchor=true) noexcept {
    invalidate_placement();
    if(!layout || g_watch_on || !(motion_enabled() || camera_enabled()) ||
       !epoch() || (context&15u) || (slot&15u) || !field_camera::span(context,1184) ||
       !field_camera::span(slot,48) || !disjoint(context,1184,slot,48))return;
    if(copied_anchor && std::memcmp(PS2_RAM+slot+16,PS2_RAM+context+64,16))return;
    const auto *camera=field_camera::find(context);
    if(!camera || std::memcmp(c.vu0.vf+20,PS2_RAM+context+208,64))return;
    auto &value=placement.value;
    value.version=scene_source::qmap_version;value.kind=scene_source::qmap_quad;value.camera=*camera;
    std::memcpy(value.anchor.data(),PS2_RAM+slot+16,16);
    std::memcpy(value.billboard.data(),PS2_RAM+context+336,48);
    if(!scene_source::finite(value.anchor) || !scene_source::finite(value.billboard) ||
       value.anchor[3]!=1.f || value.billboard[0][3]!=0.f ||
       value.billboard[1][3]!=0.f || value.billboard[2][3]!=0.f)return;
    placement.context=context;placement.slot=slot;
    std::memcpy(placement.prepared.data(),c.vu0.vf+20,64);
}
template<unsigned Kind,std::size_t Count>
inline void begin(const Cpu &c,const std::array<Reg128,Count> &local,bool retained) noexcept {
    static_assert(Kind<=4);
    constexpr bool rectangle=Kind==0 || Kind==2 || Kind==4;
    static_assert(Count==(rectangle ? 2 : 4));
    constexpr unsigned frame=rectangle ? 192 : 288;
    constexpr unsigned data_bytes=std::array{45u,80u,39u,59u,52u}[Kind];
    constexpr unsigned return_pc=std::array{0x15f79cu,0x15f7b0u,0x15f7c4u,0x15f7d8u,0x15f7ecu}[Kind];
    if(!epoch()){invalidate_placement();return;}
    const auto placed_context=std::exchange(placement.context,0u);
    const auto &placed=placement;
    const auto sp=c.r[29].w[0],data=c.r[16].w[0],context=c.r[rectangle ? 17 : 18].w[0];
    for(auto &p:pending)if(p.sp==sp)p.sp=0;
    if(!retained || !placed_context || placed_context!=context || g_watch_on ||
       !(camera_enabled() || (!rectangle && motion_enabled())) ||
       !field_camera::span(sp,frame) || !field_camera::span(data,data_bytes) ||
       atlas_dma::word<unsigned>(PS2_RAM+sp+frame-8)!=return_pc ||
       atlas_dma::word<unsigned>(PS2_RAM+sp+frame-32)!=placed.slot ||
       !disjoint(sp,frame,data,data_bytes) || !disjoint(sp,frame,context,1184) ||
       !disjoint(sp,frame,placed.slot,48) ||
       std::memcmp(placed.prepared.data(),c.vu0.vf+20,64) ||
       std::memcmp(placed.value.anchor.data(),PS2_RAM+placed.slot+16,16))return;
    if constexpr(Kind==0) {
        const auto unity=local[0].w[3];
        if(fp::key(atlas_dma::word<unsigned>(PS2_RAM+0x56e288u))!=fp::key(unity) ||
           fp::key(atlas_dma::word<unsigned>(PS2_RAM+0x56e28cu))!=fp::key(unity))return;
    }
    const auto owner=source(placed.slot,data,rectangle,Kind==1 ? 0 : Kind);
    if(!owner)return;
    // No re-entrant call occurs before the owned pending slot is filled.
    // Reuse the unkeyed placement buffer instead of copying it to a temporary.
    auto &value=placement.value;
    value.kind=rectangle ? scene_source::qmap_rectangle : scene_source::qmap_quad;
    std::memcpy(value.local.data(),local.data(),Count*16);
    if constexpr(rectangle)value.local[2]=value.local[3]={};
    if(!scene_source::valid(value))return;
    for(unsigned i=0;i<Count;++i)if(value.local[i][3]!=1.f)return;
    const auto row=unsigned(owner->row-PS2_RAM);
    const atlas_dma::sprite_lifetimes::Owner binding{placed.slot,
        atlas_dma::word<unsigned>(PS2_RAM+placed.slot),row,data,context};
    const auto life=rectangle ? atlas_dma::sprite_lifetimes::bind(binding) : atlas_dma::quad_lifetimes::bind(binding);
    if(!life)return;
    const auto family=rectangle ? sprite_namespace : atlas_dma::quad_namespace|atlas_dma::quad_bit;
    const atlas_dma::Motion motion{family|(std::uint64_t(row)<<25)|placed.slot,life};
    Pending *out=nullptr;
    for(auto &p:pending)if(!p.sp){out=&p;break;}
    if(!out)out=&pending[next++%pending.size()];
    *out={sp,placed.slot,data,context,motion,value};
    if constexpr(!rectangle) std::memcpy(out->chart.data(),placed.prepared.data(),sizeof(out->chart));
}
inline const Pending *take(unsigned sp) noexcept {
    if(!sp || !epoch())return nullptr;
    for(auto &p:pending)if(p.sp==sp) {
        // Physically immutable for this synchronous writer; clearing the
        // key consumes it without copying or zeroing the camera payload.
        p.sp=0;
        return &p;
    }
    return nullptr;
}
} // namespace quad_source

namespace quad_motion {
template<unsigned Kind>
inline atlas_dma::Motion source_proof(const Cpu &c,const Source &owner,unsigned sp,unsigned slot,
        unsigned data,unsigned display,const std::uint8_t *packet,atlas_dma::TypedQuad *projected) noexcept {
    if(g_watch_on)return {};
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    const auto chart=c.r[18].w[0];
    const auto ctx=ram[data+(Kind==3 ? 43 : 67)];
    const auto table=0xadeae0u+owner.handle*320u;
    if((sp&15u) || !chart || chart>kRamSize-4 || word<unsigned>(ram+chart)!=display ||
       ctx>1 || table>kRamSize-320 || !atlas_dma::quad_header(packet,ctx) ||
       std::memcmp(packet,ram+sp+16*ctx,16) || std::memcmp(packet+16,ram+sp+224,16) ||
       word<std::uint64_t>(packet+32)!=word<std::uint64_t>(ram+table+32) || word<std::uint64_t>(packet+40))return {};
    // The authenticated writer's operands are still in its own EE frame.
    // Reuse the slots being verified; don't decode its emitted GIF tail.
    unsigned flags=atlas_dma::TypedQuad::present;
    for(unsigned i=0;i<4;++i) {
        const auto uv=word<Reg128>(ram+sp+96+16*i),xyz=word<Reg128>(ram+sp+160+16*i);
        const auto *pair=packet+48+32*i;
        if(std::memcmp(pair,&uv,16) || std::memcmp(pair+16,&xyz,16))return {};
        if(projected) {
            flags|=((xyz.w[3]>>15)&1u)<<i;
            projected->vertices[i]={std::uint16_t(xyz.w[0]),std::uint16_t(xyz.w[1]),
                std::uint16_t(uv.w[0]&0x3fffu),std::uint16_t(uv.w[1]&0x3fffu),
                ((xyz.w[2]>>4)&0xffffffu)|((xyz.w[3]&0xff0u)<<20)};
        }
    }
    const auto row=unsigned(owner.row-ram);
    const auto life=atlas_dma::quad_lifetimes::bind({slot,word<unsigned>(ram+slot),row,data,chart});
    if(life && projected)projected->flags=flags;
    return life ? atlas_dma::Motion{atlas_dma::quad_namespace|atlas_dma::quad_bit|(std::uint64_t(row)<<25)|slot,life}
                : atlas_dma::Motion{};
}
} // namespace quad_motion

// Only invoked after the last original store of an authenticated 11-QW
// PACKED writer (full precision or compact), not on its common (also reachable by culling) epilogue label.
template<unsigned Kind=1>
inline void written_quad(const Cpu &c) noexcept {
    static_assert(Kind==1 || Kind==3);
    constexpr unsigned return_pc=Kind==3 ? 0x15f7d8u : 0x15f7b0u;
    constexpr auto family=motion_ingress::Family::qmap_quad;
    motion_ingress::ee.hit(family,motion_ingress::Step::writer);
    if(!atlas_dma::consumer)return;
    const auto *ram=PS2_RAM;
    using atlas_dma::word;
    const auto span=[](std::uint32_t p,unsigned n){return p && p<=kRamSize-n;};
    const auto sp=c.r[29].w[0], display=c.r[17].w[0], data=c.r[16].w[0];
    if(!span(sp,288)||!span(display,52)||word<std::uint32_t>(ram+sp+280)!=return_pc) return;
    const auto slot=word<unsigned>(ram+sp+256);
    const auto owner=source(slot,data,false,Kind==3 ? 3 : 0);
    if(!owner)return;
    const auto end=word<std::uint32_t>(ram+display), begin=word<std::uint32_t>(ram+display+4);
    if((begin&15) || (end&15) || end<begin || end-begin<atlas_dma::quad_bytes ||
       end-begin>atlas_dma::bank_bytes)return;
    const auto at=end-atlas_dma::quad_bytes;
    // No yields/foreign calls between the original stores and this hook.
    // The same authentic writer uses RAM and the two SPR banks.
    const bool scratch=begin==kScratchpadBase || begin==kScratchpadBase+atlas_dma::bank_bytes;
    if(scratch) {
        if(!span(display,68) || word<unsigned>(ram+display+64)!=(begin-kScratchpadBase)/atlas_dma::bank_bytes)return;
    } else if(!span(begin,atlas_dma::quad_bytes) || end>kRamSize)return;
    const auto *packet=scratch ? PS2_SPR+(at-kScratchpadBase) : ram+at;
    const std::span<const std::uint8_t,atlas_dma::quad_bytes> bytes(packet,atlas_dma::quad_bytes);
    atlas_dma::Proof proof;
    if constexpr(Kind==1) {
        const auto cell=source_cell(*owner);
        if(cell && atlas_dma::quad(bytes,*cell)) {proof.cell=*cell;proof.apron=1;}
    }
    const auto *source=quad_source::take(sp);
    const bool motion=quad_source::motion_enabled();
    const bool camera=source && (motion || quad_source::camera_enabled()) &&
        source->slot==slot && source->data==data && source->context==c.r[18].w[0] &&
        !std::memcmp(source->value.local.data(),ram+sp+32,64);
    if((Kind==1 && motion) || camera) {
        const auto identity=quad_motion::source_proof<Kind>(c,*owner,sp,slot,data,display,packet,camera?&proof.quad:nullptr);
        if constexpr(Kind==1) { if(motion)proof.motion=identity; }
        if(camera && identity.part && source->identity.part==identity.part &&
           source->identity.lifetime==identity.lifetime) {
            proof.motion=identity; // protects the camera from stale placement/epoch
            proof.source=source->value;
            if(scene_source::finite(source->chart)) {
                proof.quad.chart=source->chart;
                proof.quad.flags|=atlas_dma::TypedQuad::source_chart;
            }
        } else proof.quad.flags=0;
    }
    if(!proof.apron && !proof.motion.part)return;
    motion_ingress::ee.hit(family,motion_ingress::Step::owned);
    const bool staged=scratch ? atlas_dma::scratch_cells::stage(display,at-kScratchpadBase,bytes,proof) : atlas_dma::stage(at,bytes,proof);
    if(staged && proof.motion.part)motion_ingress::ee.hit(family,motion_ingress::Step::stamped);
}

// The ordinary writer alone publishes scratch quad receipts.
inline void arm(std::uint32_t display,std::uint32_t dma_qwc) noexcept {
    if(!display || display>kRamSize-8 || !atlas_dma::scratch_cells::has_pending()) return;
    const auto bank=atlas_dma::word<std::uint32_t>(PS2_RAM+display+4);
    atlas_dma::scratch_cells::arm(display,bank,dma_qwc);
}

inline void discard_pending() noexcept {
    atlas_dma::scratch_cells::discard();
}

// The real Qmap object writer supplies local XYZ and signed UV before any
// divide or screen clipping. Keep its observable EE frame and original
// packet blocks, but feed the projector from these typed source corners
// without rereading the transient guest copies on ordinary aligned RAM.
template<unsigned Count,unsigned Kind=Count==2 ? 0 : 1,bool Resume=false>
inline void prepare_source_corners(Cpu &c) {
    static_assert(Count == 2 || Count == 4);
    static_assert(Kind<5 && (Count==4)==(Kind==1 || Kind==3));
    static_assert(!Resume || Kind==3);
    constexpr bool sprite=Count==2;
    constexpr bool compact=Kind>=2, alpha=Kind==4;
    constexpr unsigned frame=sprite ? 192 : 288;
    constexpr unsigned saved=frame-32;
    constexpr unsigned xyz=32, st=xyz+16*Count, projected=st+16*Count;
    constexpr unsigned tint=projected+16*Count;
    constexpr unsigned tag=std::array{0x992c58u,0x992c78u,0x992c98u,0x992cd8u,0x992cb8u}[Kind];
    constexpr unsigned homogeneous_w=std::array{0xa77cecu,0xa77cf8u,0xa77d04u,0xa77d1cu,0xa77d10u}[Kind];
    constexpr unsigned color=0xc265d0;

    auto &r=c.r;
    if constexpr(!Resume) set32(r[29],r[29].w[0]-frame);
    const auto sp=r[29].w[0], data=r[5].w[0];
    if constexpr(!Resume) {
        st64(sp+saved,r[16].d[0]);
        st64(sp+saved+8,r[17].d[0]);
        st64(sp+saved+16,r[18].d[0]);
        st64(sp+saved+24,r[31].d[0]);
        r[sprite ? 17 : 18].d[0]=r[4].d[0];
        r[16].d[0]=r[5].d[0];
        set32(r[14],tag);
        for(unsigned i=0;i<4;++i) {
            r[15].d[0]=ld64(tag+8*i);
            st64(sp+8*i,r[15].d[0]);
        }
    }

    std::array<Reg128,Count> corners{};
    const bool retain=!Resume && !(sp&15u) && sp<=kRamSize-frame && !g_watch_on;
    const auto forward=[&](unsigned from,unsigned to) {
        for(unsigned i=0;i<Count;++i) {
            if (retain) r[15]=corners[i];
            else ld128((sp+from+16*i)&~15u,r[15]);
            st128((sp+to+16*i)&~15u,r[15]);
        }
    };
    for(unsigned i=Resume ? 2 : 0;i<Count;++i) {
        for(unsigned axis=Resume && i==2 ? 1 : 0;axis<3;++axis) {
            if constexpr(compact) {
                r[15].sd[0]=std::int16_t(ld16(data+10*i+4+2*axis));
                c.f[0]=fp::cvt_s_w(r[15].w[0]);
            } else c.f[0]=ld32(data+12*i+4*axis);
            corners[i].w[axis]=c.f[0];
            st32(sp+st+16*i+4*axis,c.f[0]);
            // Kind 3 has an independently dispatched continuation after its
            // third X store. A direct resume preserves the already published
            // corners, W and saved registers in the real guest frame.
            if constexpr(Kind==3 && !Resume) if(i==2 && axis==0) c.budget-=50;
        }
        if (i==0) {
            set32(r[15],homogeneous_w);
            c.f[1]=ld32(homogeneous_w);
        }
        corners[i].w[3]=c.f[1];
        st32(sp+st+16*i+12,c.f[1]);
    }
    forward(st,xyz);
    if constexpr(!Resume) quad_source::begin<Kind>(c,corners,retain);
    else {
        quad_source::invalidate_placement();
        if constexpr(Kind==3) (void)quad_source::take(sp);
    }

    for(unsigned i=0;i<Count;++i) {
        for(unsigned axis=0;axis<2;++axis) {
            const auto from=compact ? data+10*i+2*axis : data+12*Count+4*i+2*axis;
            r[15].sd[0]=std::int16_t(ld16(from));
            corners[i].w[axis]=r[15].w[0];
            st32(sp+projected+16*i+4*axis,r[15].w[0]);
        }
        corners[i].w[2]=corners[i].w[3]=0;
        st32(sp+projected+16*i+8,0u);
        st32(sp+projected+16*i+12,0u);
    }
    forward(projected,st);

    set32(r[14],color);
    for(unsigned i=0;i<(alpha ? 3u : 4u);++i) {
        set32(r[15],ld32(color+4*i));
        st32(sp+tint+4*i,r[15].w[0]);
    }
    if constexpr(alpha) {
        set32(r[14],ld32(color+12));
        set32(r[15],128);
        c.budget-=78;
        st32(sp+tint+12,r[14].w[0]);
        if(r[14].d[0]==r[15].d[0]) {
            r[15].d[0]=ld8(data+25);
            st32(sp+tint+12,r[15].w[0]);
            c.budget-=2;
        }
    }
    set32(r[sprite ? 18 : 17],ld32(r[alpha ? 17 : 4].w[0]));
    set32(r[11],sp+projected);
    set32(r[10],sp+xyz);
    set32(r[9],Count);
    r[12].d[0]=0;
    set32(r[15],0);
    c.budget-=alpha ? 6 : (compact ? (sprite ? 82 : 78) : (sprite ? 70 : 104));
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

// The field roster computes P * billboard for each record. The first three
// columns are independent of the per-record anchor written to +384. Keep
// only those immutable results, rechecking the actual VU and RAM operands;
// a matching context/address or a previous camera publication is not proof.
struct FieldBasis {
    std::uint64_t epoch{};
    unsigned context{}, sticky{};
    std::array<Reg128,4> projection{};
    std::array<Reg128,3> billboard{}, columns{};
};
inline FieldBasis field_basis;

template<bool FirstLoaded>
inline void compose_field_basis(Cpu &c,unsigned context,unsigned right,unsigned output,unsigned consumer) {
    auto &v=c.vu0;
    // No callback or safe point between the four stores and their reads.
    // Unaligned, watched or nonidentical memory keeps the exact guest reads.
    const bool retain=consumer==output && !(output&15u) && output<=kRamSize-64 && !g_watch_on;
    const bool cacheable=retain && field_camera::span(context,400) &&
        output==context+208 && right==context+336 &&
        (!FirstLoaded || !std::memcmp(&v.vf[8],PS2_RAM+right,16));
    const auto epoch=cacheable ? atlas_dma::epoch.load(std::memory_order_relaxed) : 0;
    auto &basis=field_basis;
    const bool reuse=epoch && basis.epoch==epoch && basis.context==context &&
        !std::memcmp(basis.projection.data(),v.vf+4,64) &&
        !std::memcmp(basis.billboard.data(),PS2_RAM+right,48);
    // The fourth column overwrites vf8, vf9, ACC, MAC and the current
    // arithmetic bits. Sticky arithmetic flags from *all* instructions
    // in the first three columns survive, including intermediate MACs.
    constexpr unsigned sticky_mask=0x3c0u;
    const auto output_column=[&](unsigned i,const Reg128 &result) {
        if constexpr(FirstLoaded) {
            if(i==2) c.budget-=16; // original 0x161040 independently dispatchable boundary
        }
        if(retain) v.vf[20+i]=result;
        st128((output+16*i)&~15u,result);
    };
    if(reuse) {
        v.status|=basis.sticky;
        for(unsigned i=0;i<3;++i) output_column(i,basis.columns[i]);
    } else {
        const auto incoming=v.status&sticky_mask;
        if(epoch) v.status&=~sticky_mask;
        for(unsigned i=0;i<3;++i) {
            if(!FirstLoaded || i) ld128((right+16*i)&~15u,v.vf[8]);
            compose_basis_column(c);
            output_column(i,v.vf[9]);
        }
        if(epoch) {
            basis.sticky=v.status&sticky_mask;
            v.status|=incoming;
            basis.epoch=epoch;basis.context=context;
            std::memcpy(basis.projection.data(),v.vf+4,64);
            std::memcpy(basis.billboard.data(),PS2_RAM+right,48);
            std::memcpy(basis.columns.data(),v.vf+20,48);
        }
    }
    ld128((right+48u)&~15u,v.vf[8]);
    compose_basis_column(c);
    if(retain) v.vf[23]=v.vf[9];
    st128((output+48u)&~15u,v.vf[9]);
    if(!retain)
        for(unsigned i=0;i<4;++i) ld128((consumer+16*i)&~15u,v.vf[20+i]);
}

template<bool Selected>
inline void prepare_field_record_basis(Cpu &c) { // 0x15F428 and selected 0x161314 caller
    auto &r=c.r;
    auto &v=c.vu0;
    const auto context=r[18].w[0],slot=r[16].w[0];
    const bool layout=r[22].w[0]==context+80 && r[23].w[0]==context+384 &&
        r[20].w[0]==context+144 && r[21].w[0]==context+208 &&
        r[Selected ? 19 : 17].w[0]==context+64 && (Selected || r[15].w[0]==slot+16);
    if constexpr(Selected) set32(r[15],r[16].w[0]+16u);
    const auto position=r[Selected ? 19 : 17].w[0];
    ld128(r[15].w[0]&~15u,r[6]);
    st128(position&~15u,r[6]);
    for(unsigned i=0;i<4;++i) ld128((r[22].w[0]+16*i)&~15u,v.vf[4+i]);
    ld128(position&~15u,v.vf[8]);
    compose_basis_column(c);
    st128(r[23].w[0]&~15u,v.vf[9]);
    set32(r[15],r[18].w[0]+336u);
    for(unsigned i=0;i<4;++i) ld128((r[20].w[0]+16*i)&~15u,v.vf[4+i]);
    compose_field_basis<false>(c,context,r[15].w[0],r[21].w[0],context+208u);
    publish_field_basis(c,Selected ? 17 : 19);
    quad_source::place(c,context,slot,layout);
    c.budget-=Selected ? 52 : 51;
}

inline void prepare_field_list_basis(Cpu &c) { // 0x161000, first right column in vf8
    const auto context=c.r[18].w[0];
    compose_field_basis<true>(c,context,c.r[20].w[0],c.r[23].w[0],c.r[19].w[0]);
    publish_field_basis(c,22);
    quad_source::place(c,context,c.r[16].w[0],
        c.r[20].w[0]==context+336 && c.r[23].w[0]==context+208 && c.r[19].w[0]==context+208 &&
        c.r[21].w[0]==context+144 && c.r[30].w[0]==context+80 && c.r[17].w[0]==context+64);
    c.budget-=16;
}

inline void resume_field_list_basis(Cpu &c) { // independent 0x161040 entry, third result in vf9
    auto &v=c.vu0;
    const auto output=c.r[23].w[0], consumer=c.r[19].w[0];
    st128((output+32u)&~15u,v.vf[9]);
    ld128((c.r[20].w[0]+48u)&~15u,v.vf[8]);
    compose_basis_column(c);
    st128((output+48u)&~15u,v.vf[9]);
    for(unsigned i=0;i<4;++i) ld128((consumer+16*i)&~15u,v.vf[20+i]);
    publish_field_basis(c,22);
    const auto context=c.r[18].w[0];
    quad_source::place(c,context,c.r[16].w[0],
        c.r[20].w[0]==context+336 && c.r[23].w[0]==context+208 && c.r[19].w[0]==context+208 &&
        c.r[21].w[0]==context+144 && c.r[30].w[0]==context+80 && c.r[17].w[0]==context+64);
    c.budget-=16;
}

// The main field roster checks registry state before it projects an anchor.
enum class RegistryMember { end, skip, candidate };
template<bool Begin>
inline RegistryMember select_field_registry_member(Cpu &c) { // 0x1B0090 / 0x1B0094
    auto &r=c.r;
    if constexpr(Begin){r[14].sd[0]=0xD10000;--c.budget;}
    set32(r[14],r[14].w[0]+7712);
    set32(r[15],r[15].w[0]+r[14].w[0]);
    set32(r[16],ld32(r[15].w[0]+120));c.budget-=5;
    if(!r[16].d[0]){r[16].d[0]=r[22].d[0];return RegistryMember::end;}
    set32(r[14],ld32(r[16].w[0]+40));r[15].d[0]=r[14].d[0]&256u;c.budget-=4;
    if(r[15].d[0]){
        r[15].d[0]=r[14].d[0]&512u;c.budget-=3;
        if(!r[15].d[0])return RegistryMember::candidate;
    }
    set32(r[17],r[17].w[0]+1);return RegistryMember::skip;
}

// The home-room residency gate consumes the projected anchor plus its
// original per-layer offsets and signed extents. Its authored margin is
// not a drawable aperture. A reject still calls the original room release.
inline bool select_field_registry_bounds(Cpu &c) { // 0x1B0138
    auto &r=c.r;
    st32(r[29].w[0]+4,r[13].w[0]);
    const auto compare=[&](unsigned offset,unsigned axis,bool upper) {
        r[15].sd[0]=std::int16_t(ld16(r[16].w[0]+offset));
        set32(r[15],r[15].w[0]+r[axis].w[0]);
        r[15].d[0]=upper ? r[12].sd[0]<r[15].sd[0] : r[15].sd[0]<-350;
        return r[15].d[0]!=0;
    };
    const bool left=compare(34,14,false);c.budget-=6;
    set32(r[12],990);
    if(left){
        set32(r[5],r[16].w[0]+8);--c.budget;
    } else {
        const bool right=compare(32,14,true);c.budget-=5;
        set32(r[5],r[16].w[0]+8);
        if(!right){
            const bool top=compare(38,13,false);c.budget-=5;
            if(top){r[4].sd[0]=0xD00000;return false;}
            const bool bottom=compare(36,13,true);c.budget-=5;
            if(!bottom){set32(r[16],r[16].w[0]+8);return true;}
            set32(r[5],r[16].w[0]+8);--c.budget;
        }
    }
    r[4].sd[0]=0xD00000;--c.budget;return false;
}

// The main field-scene list has the same factors, but places its world
// anchor directly into +384 rather than first publishing context +64.
inline void prepare_field_scene_basis(Cpu &c) { // 0x1B0218
    auto &r=c.r;auto &v=c.vu0;
    const auto context=r[19].w[0],slot=r[16].w[0];
    set32(r[14],ld32(r[29].w[0]+28u));
    const bool layout=r[22].w[0]==context && r[30].w[0]==context+80 &&
        r[21].w[0]==context+144 && r[20].w[0]==context+336 && r[23].w[0]==context+208 &&
        r[18].w[0]==context+208 && r[14].w[0]==context+384 && r[15].w[0]==slot+16;
    for(unsigned i=0;i<4;++i)ld128((r[30].w[0]+16*i)&~15u,v.vf[4+i]);
    ld128(r[15].w[0]&~15u,v.vf[8]);
    compose_basis_column(c);
    st128(r[14].w[0]&~15u,v.vf[9]);
    for(unsigned i=0;i<4;++i)ld128((r[21].w[0]+16*i)&~15u,v.vf[4+i]);
    compose_field_basis<false>(c,context,r[20].w[0],r[23].w[0],r[18].w[0]);
    set32(r[15],1);st32(context+1156u,r[15].w[0]);
    r[4].d[0]=r[22].d[0];
    c.budget-=48;
    quad_source::place(c,context,slot,layout,false);
}

// Native owner of the authenticated Qmap homogeneous projection, shared
// by the two-corner sprite and four-corner quad. The same stack spans hold local corners and projected
// result, and the existing source writer owns clip, material and packet
// order afterward. This must also be entered on an original EE yield resume.
template<unsigned Resume, class Observe>
inline bool project_corners(Cpu &c, Observe observe) {
    constexpr auto failure=0u-1u;
    for (;;) {
        set32(c.r[14],c.r[11].w[0]+c.r[15].w[0]);
        set32(c.r[15],c.r[10].w[0]+c.r[15].w[0]);
        ld128(c.r[15].w[0]&~15u,c.vu0.vf[4]);
        field_camera::project_column<20,5,false>(c.vu0,c.vu0.vf[4]);
        observe(c); // stock Q38 observes homogeneous W immediately before divide
        field_camera::finish_qmap_corner(c.vu0,c.vu0.vf[0].w[3]);
        const auto stored=c.r[14].w[0]&~15u;
        st128(stored,c.vu0.vf[6]);
        // Match the authenticated stores and reads, not just equivalent
        // floats. The writer sees rounded Z/W and the same early exits.
        set32(c.r[14],(c.r[12].w[0]<<4)+c.r[11].w[0]);
        // Only the full-precision quad owns this exact producer/consumer
        // seam. A chained continuation may otherwise read a different word
        // than the one just written; never bypass guest/MMIO or watched RAM.
        const auto readback=c.r[14].w[0];
        const auto sp=c.r[29].w[0];
        const bool forwarded=Resume==0x15c4dc && stored==readback &&
            sp && sp<=kRamSize-288 && !((sp|stored)&15u) &&
            c.r[12].w[0]<4 && stored==sp+160+16*c.r[12].w[0] && !g_watch_on;
        const auto result=[&](unsigned lane) {
            return forwarded ? c.vu0.vf[6].w[lane] : ld32(readback+4*lane);
        };
        const auto w=result(3);
        c.budget-=18;
        set32(c.r[15],failure);
        if (std::int32_t(w)<0) return true;

        const auto x=result(0);
        c.r[13].d[0]=65535;
        c.budget-=3;
        if (std::int32_t(x)<0) { c.budget-=2;return true; }
        c.budget-=3;
        if (x>65535) return true;

        const auto y=result(1);
        c.budget-=3;
        if (std::int32_t(y)<0) return true;
        c.budget-=3;
        if (y>65535) { c.budget-=2;return true; }
        // The original branch-likely annulled this delay slot on overflow.
        set32(c.r[12],c.r[12].w[0]+1);

        c.budget-=3;
        set32(c.r[15],c.r[12].w[0]<<4);
        if(c.r[12].sd[0]>=c.r[9].sd[0]) {
            c.r[15].d[0]=0;
            --c.budget;
            return true;
        }
        if(c.budget<0 && preempt(c)) {
            c.pc=Resume|kUnwind;
            return false;
        }
    }
}

inline bool project_quad_corners(Cpu &c) {
    return project_corners<0x15c4dc>(c,[](const Cpu &) noexcept {});
}

// Continue in the original source projection domain. This stage preserves
// the historical fixed16 -> whole-pixel comparisons, negative Z clamp and
// all four accumulator flags; the frame aperture is selected by the caller
// after all corners have completed. The legacy no-wide case stays identical.
template<unsigned Projected, unsigned Count, unsigned Resume>
inline bool accumulate_clip_flags(Cpu &c) {
    static_assert((Projected==96 && Count==2) || (Projected==160 && Count==4));
    for (;;) {
        set32(c.r[13],c.r[13].w[0]+c.r[29].w[0]);
        const auto xyzw=c.r[13].w[0]+Projected;
        set32(c.r[15],ld32(xyzw+8));
        c.r[14].d[0]=c.r[15].sd[0]<0;
        if(c.r[14].d[0]) c.r[15].d[0]=0;
        st32(xyzw+8,c.r[15].w[0]);
        const auto whole=[](unsigned fixed) { return unsigned(std::int32_t(fixed)>>4); };
        set32(c.r[15],whole(ld32(xyzw))-1728u);
        c.f[0]=fp::cvt_s_w(c.r[15].w[0]);
        set32(c.r[15],whole(ld32(xyzw+4))-1824u);
        c.f[1]=c.r[15].w[0];
        fpu_compare(c,fp::key(c.f[5])<=fp::key(c.f[0]));
        c.budget-=17;
        c.f[1]=fp::cvt_s_w(c.f[1]); // executes in the original delay slot
        if(c.fcr31&kFpuCondition) {set32(c.r[11],1);--c.budget;}
        fpu_compare(c,fp::key(c.f[0])<fp::key(c.f[4]));
        c.budget-=3;
        if(c.fcr31&kFpuCondition) set32(c.r[10],1);
        fpu_compare(c,fp::key(c.f[3])<=fp::key(c.f[1]));
        c.budget-=3;
        if(c.fcr31&kFpuCondition) set32(c.r[9],1);
        fpu_compare(c,fp::key(c.f[1])<fp::key(c.f[2]));
        c.budget-=3;
        if(c.fcr31&kFpuCondition) set32(c.r[8],1);
        set32(c.r[12],c.r[12].w[0]+1);
        const bool more=c.r[12].sd[0]<Count;
        c.r[15].d[0]=more;
        c.budget-=4;
        set32(c.r[13],c.r[12].w[0]<<4);
        if(!more) return true;
        if(c.budget<0 && preempt(c)) {
            c.pc=Resume|kUnwind;
            return false;
        }
    }
}

// Orthographic/local list candidate bounds, before any sprite/quad
// projector or material dispatch. This chart belongs to its original
// caller; do not interpret 320/224 as the perspective frame aperture.
inline void test_local_list_bounds(Cpu &c) { // 0x15F5C4
    auto &r=c.r;
    auto &f=c.f;
    const auto ret=[&] {c.budget-=2;c.pc=r[31].w[0];};
    const auto compare=[&](unsigned offset,bool lower) {
        f[1]=fp::cvt_s_w(r[15].w[0]);
        f[0]=ld32(r[14].w[0]+offset);
        fpu_compare(c,lower ? fp::key(f[1])<=fp::key(f[0]) : fp::key(f[0])<=fp::key(f[1]));
        return (c.fcr31 & kFpuCondition)!=0;
    };
    set32(r[15],r[4].w[0]-320u);
    f[1]=fp::cvt_s_w(r[15].w[0]);
    set32(r[14],ld32(r[6].w[0]+36));
    f[0]=ld32(r[14].w[0]+12);
    fpu_compare(c,fp::key(f[1])<=fp::key(f[0]));
    c.budget-=8;
    r[2].d[0]=0;
    if(!(c.fcr31 & kFpuCondition)){ret();return;}

    set32(r[15],r[4].w[0]+320u);
    const bool right=compare(0,false);c.budget-=7;
    set32(r[15],r[5].w[0]-224u); // delay slot is not annulled
    if(!right){ret();return;}

    const bool top=compare(16,true);c.budget-=6;
    set32(r[15],r[5].w[0]+224u);
    if(!top){ret();return;}

    const bool bottom=compare(4,false);c.budget-=6;
    set32(r[2],1);
    if(!bottom){r[2].d[0]=0;--c.budget;}
    ret();
}

// Authenticated local Qmap roster, before any perspective projection. The
// sentinel and slot reads occur after callbacks; the list is not immutable.
template<UnitFn Unit>
inline void route_local_list(Cpu &c,unsigned pc,unsigned depth) {
    auto &r=c.r;auto &f=c.f;auto &v=c.vu0;
    const auto call=[&](unsigned entry,unsigned target,unsigned resume) {
        r[31].sd[0]=static_cast<std::int32_t>(resume);
        if(depth>=kMaxDepth){c.pc=target;return false;}
        Unit(c,entry,depth+1);
        return c.pc==resume;
    };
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
        goto test;
    }
    case 0x15F6DC:test:
        set32(r[4],f[0]);f[0]=fp::cvt_w_s(f[20]);set32(r[5],f[0]);
        c.budget-=5;r[6].d[0]=r[16].d[0];
        if(!call(126,0x15F5C4,0x15F6F0))return;
        [[fallthrough]];
    case 0x15F6F0:
        c.budget-=2;
        if(!r[2].d[0]){set32(r[16],r[16].w[0]+48);goto next;}
        r[4].d[0]=r[17].d[0];c.budget-=3;
        r[5].d[0]=r[16].d[0];
        if(!call(132,0x15F730,0x15F704))return;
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

// Regular Qmap per-item owner (15F730). The dynamic kind jump retains its
// live guest table and is delivered by the original unit's dispatch veneer,
// without adding a host stack frame. All called source owners preserve their
// continuation labels; a yield never reruns material/setup or a writer.
template<UnitFn Unit16, UnitFn Unit17, UnitFn Unit05>
inline bool route_item(Cpu &c,unsigned pc,unsigned depth) {
    const auto invoke=[&]<UnitFn Unit,unsigned Entry,unsigned Target,unsigned Resume>() {
        set32(c.r[31],Resume);
        if (depth<kMaxDepth) Unit(c,Entry,depth+1);
        else c.pc=Target;
        return c.pc==Resume;
    };
    constexpr std::uint32_t kinds=0x992ea8;
    auto sp=c.r[29].w[0];
    switch(pc) {
    case 0x15f730:
        sp-=32;set32(c.r[29],sp);
        st64(sp,c.r[16].d[0]);st64(sp+8,c.r[17].d[0]);st64(sp+16,c.r[31].d[0]);
        c.r[17].d[0]=c.r[4].d[0];
        set32(c.r[15],ld32(c.r[5].w[0]));
        c.budget-=8;
        c.r[16].d[0]=c.r[5].d[0];
        if (!c.r[15].d[0]) goto FinishItem;
        c.budget-=2;
        c.r[5].sd[0]=std::int16_t(ld16(c.r[15].w[0]+12));
        if (!invoke.template operator()<Unit16,67,0x159e0c,0x15f758>()) return false;
        [[fallthrough]];
    case 0x15f758:
        c.r[4].d[0]=c.r[17].d[0];c.budget-=3;
        c.r[5].d[0]=c.r[16].d[0];
        if (!invoke.template operator()<Unit17,146,0x15f840,0x15f764>()) return false;
        [[fallthrough]];
    case 0x15f764:
        c.r[14].sd[0]=std::int8_t(ld8(c.r[16].w[0]+32));
        c.r[15].d[0]=c.r[14].d[0]<5;
        c.budget-=4;
        if (!c.r[15].d[0]) {
            set32(c.r[14],ld32(c.r[16].w[0]));
            goto ItemSuffix;
        }
        set32(c.r[15],c.r[14].w[0]<<2);
        set32(c.r[14],kinds);
        set32(c.r[15],c.r[15].w[0]+c.r[14].w[0]);
        set32(c.r[15],ld32(c.r[15].w[0]));
        c.budget-=7;
        c.pc=c.r[15].w[0];
        return true;
    case 0x15f790:
        c.r[4].d[0]=c.r[17].d[0];c.budget-=3;
        set32(c.r[5],ld32(c.r[16].w[0]+36));
        if (!invoke.template operator()<Unit16,183,0x15bcb0,0x15f79c>()) return false;
        [[fallthrough]];
    case 0x15f79c:
        c.budget-=2;set32(c.r[14],ld32(c.r[16].w[0]));goto ItemSuffix;
    case 0x15f7a4:
        c.r[4].d[0]=c.r[17].d[0];c.budget-=3;
        set32(c.r[5],ld32(c.r[16].w[0]+36));
        if (!invoke.template operator()<Unit17,15,0x15c33c,0x15f7b0>()) return false;
        [[fallthrough]];
    case 0x15f7b0:
        c.budget-=2;set32(c.r[14],ld32(c.r[16].w[0]));goto ItemSuffix;
    case 0x15f7b8:
        c.r[4].d[0]=c.r[17].d[0];c.budget-=3;
        set32(c.r[5],ld32(c.r[16].w[0]+36));
        if (!invoke.template operator()<Unit17,29,0x15cad0,0x15f7c4>()) return false;
        [[fallthrough]];
    case 0x15f7c4:
        c.budget-=2;set32(c.r[14],ld32(c.r[16].w[0]));goto ItemSuffix;
    case 0x15f7cc:
        c.r[4].d[0]=c.r[17].d[0];c.budget-=3;
        set32(c.r[5],ld32(c.r[16].w[0]+36));
        if (!invoke.template operator()<Unit17,56,0x15d848,0x15f7d8>()) return false;
        [[fallthrough]];
    case 0x15f7d8:
        c.budget-=2;set32(c.r[14],ld32(c.r[16].w[0]));goto ItemSuffix;
    case 0x15f7e0:
        c.r[4].d[0]=c.r[17].d[0];c.budget-=3;
        set32(c.r[5],ld32(c.r[16].w[0]+36));
        if (!invoke.template operator()<Unit17,42,0x15d184,0x15f7ec>()) return false;
        [[fallthrough]];
    case 0x15f7ec:
        set32(c.r[14],ld32(c.r[16].w[0]));--c.budget;
ItemSuffix:
        c.r[15].sd[0]=std::int16_t(ld16(c.r[14].w[0]+8));
        set32(c.r[13],ld32(c.r[14].w[0]));
        set32(c.r[14],20);
        mmi::mult(c,0,c.r[15].w[0],c.r[14].w[0]);
        c.r[15].d[0]=c.lo.d[0];
        set32(c.r[15],c.r[15].w[0]+c.r[13].w[0]);
        c.r[14].sd[0]=std::int16_t(ld16(c.r[15].w[0]+14));
        c.r[15].d[0]=c.r[14].sd[0]<256;
        c.budget-=9;
        c.r[16].d[0]=ld64(c.r[29].w[0]);
        if (c.r[15].d[0]) goto RestoreItem;
        set32(c.r[5],c.r[14].w[0]+255);
        c.r[15].d[0]=c.r[14].sd[0]<0;
        if (!c.r[15].d[0]) c.r[5].d[0]=c.r[14].d[0];
        set32(c.r[5],unsigned(std::int32_t(c.r[5].w[0])>>8));
        c.budget-=6;
        set32(c.r[4],ld32(c.r[17].w[0]));
        if (!invoke.template operator()<Unit05,144,0x1164e4,0x15f82c>()) return false;
        [[fallthrough]];
    case 0x15f82c:
FinishItem:
        c.r[16].d[0]=ld64(c.r[29].w[0]);--c.budget;
RestoreItem:
        sp=c.r[29].w[0];
        c.r[17].d[0]=ld64(sp+8);c.r[31].d[0]=ld64(sp+16);
        c.budget-=4;set32(c.r[29],sp+32);c.pc=c.r[31].w[0];return false;
    default:
        bad_entry(c,pc);return false;
    }
}

// The full-precision sprite publishes two local corners and atlas bounds.
// Keep the existing direct 0x161400 entry for the second half.
inline void author_local_sprite(Cpu &c) { // 0x1613C0
    auto &r=c.r;
    const auto &f=c.f;
    set32(r[14],ld32(r[4].w[0]+36));
    const auto record=r[14].w[0];
    const std::array<std::uint32_t,6> xyz{f[12],f[13],f[14],f[15],f[16],f[14]};
    for(unsigned i=0;i<xyz.size();++i) st32(record+4*i,xyz[i]);
    for(unsigned i=0;i<2;++i) {
        c.f[0]=fp::cvt_w_s(f[17+i]);
        set32(r[15],c.f[0]<<4);
        st16(record+24+2*i,std::uint16_t(r[15].w[0]));
    }
    c.f[0]=fp::cvt_w_s(f[19]);
    c.budget-=16;
}

inline void finish_local_sprite(Cpu &c) { // 0x161400
    auto &r=c.r;
    const auto record=r[14].w[0];
    const auto upper_uv=[&](unsigned at) {
        set32(r[15],(c.f[0]<<4)+16u);
        st16(record+at,std::uint16_t(r[15].w[0]));
    };
    upper_uv(28);
    c.f[0]=fp::cvt_w_s(c.f[1]);
    upper_uv(30);
    r[15].d[0]=ld16(r[6].w[0]);st16(record+32,std::uint16_t(r[15].w[0]));
    r[15].d[0]=ld8(r[6].w[0]+14);st8(record+34,std::uint8_t(r[15].w[0]));
    st8(record+35,std::uint8_t(r[5].w[0]));
    set32(r[13],0u-1);
    for(unsigned at:{40u,37u,38u,39u}) st8(record+at,255);
    set32(r[15],ld32(record+36));set32(r[12],0u-2);
    r[15].d[0]&=r[12].d[0];st32(record+36,r[15].w[0]);
    for(unsigned at:{44u,41u,42u}) st8(record+at,255);
    c.budget-=28;
    st8(record+43,255); // original branch delay slot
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
    for(unsigned i=0;i<points.size();++i) {
        const auto &v=points[i];
        st32(record+12*i,v.x);st32(record+12*i+4,v.y);st32(record+12*i+8,v.z);
    }
    const auto uv=[&](unsigned reg,unsigned scalar,bool last) {
        c.f[0]=fp::cvt_w_s(scalar);
        set32(r[reg],(c.f[0]<<4)+(last?16u:0u));
        return std::uint16_t(r[reg].w[0]);
    };
    const auto u0=uv(12,f[17],false);st16(record+48,u0);
    const auto v0=uv(14,f[18],false);st16(record+50,v0);
    const auto u1=uv(13,f[19],true);st16(record+52,u1);
    st16(record+54,v0);st16(record+56,u0);
    const auto v1=uv(14,f[1],true);st16(record+58,v1);
    st16(record+60,u1);st16(record+62,v1);
    r[14].d[0]=ld16(r[6].w[0]);st16(record+64,std::uint16_t(r[14].w[0]));
    r[14].d[0]=ld8(r[6].w[0]+14);st8(record+66,std::uint8_t(r[14].w[0]));
    st8(record+67,std::uint8_t(r[5].w[0]));
    set32(r[13],0u-1);
    for(unsigned at:{72u,69u,70u,71u}) st8(record+at,255);
    set32(r[14],ld32(record+68));set32(r[12],0u-2);
    r[14].d[0]&=r[12].d[0];st32(record+68,r[14].w[0]);
    for(unsigned at:{76u,73u,74u}) st8(record+at,255);
    c.budget-=54;
    st8(record+75,255); // original branch delay slot
}

// Kind 3 shares the same local shape and atlas coordinates as the full
// precision quad, but publishes signed 16-bit positions in an interleaved slot.
inline void author_local_compact_quad(Cpu &c) { // 0x161708
    auto &r=c.r;
    const auto &f=c.f;
    set32(r[14],ld32(r[4].w[0]+36));
    const auto record=r[14].w[0];
    const auto convert=[&](unsigned reg,unsigned scalar) {
        c.f[0]=fp::cvt_w_s(scalar);
        set32(r[reg],c.f[0]);
        return std::uint16_t(r[reg].w[0]);
    };
    const auto x0=convert(11,f[12]);st16(record+4,x0);
    const auto y0=convert(13,f[13]);st16(record+6,y0);
    const auto z=convert(15,f[14]);st16(record+8,z);
    const auto x1=convert(12,f[15]);st16(record+14,x1);
    st16(record+16,y0);st16(record+18,z);st16(record+24,x0);
    const auto y1=convert(13,f[16]);st16(record+26,y1);
    st16(record+28,z);st16(record+34,x1);st16(record+36,y1);st16(record+38,z);
    const auto uv=[&](unsigned reg,unsigned scalar,bool last) {
        convert(reg,scalar);
        set32(r[reg],(r[reg].w[0]<<4)+(last?16u:0u));
        return std::uint16_t(r[reg].w[0]);
    };
    const auto u0=uv(12,f[17],false);st16(record,u0);
    const auto v0=uv(15,f[18],false);st16(record+2,v0);
    const auto u1=uv(13,f[19],true);st16(record+10,u1);
    st16(record+12,v0);st16(record+20,u0);
    const auto v1=uv(15,f[1],true);st16(record+22,v1);
    st16(record+30,u1);st16(record+32,v1);
    r[15].d[0]=ld16(r[6].w[0]);st16(record+40,std::uint16_t(r[15].w[0]));
    r[15].d[0]=ld8(r[6].w[0]+14);st8(record+42,std::uint8_t(r[15].w[0]));
    st8(record+43,std::uint8_t(r[5].w[0]));
    st16(record+46,0);st16(record+44,0);st8(record+48,0);
    set32(r[13],0u-1);
    for(unsigned at:{54u,51u,52u,53u}) st8(record+at,255);
    r[15].d[0]=ld16(record+50)&65534ull;st16(record+50,std::uint16_t(r[15].w[0]));
    for(unsigned at:{58u,55u,56u,57u}) st8(record+at,255);
    c.budget-=65;
}

// Kinds 2 and 4 share their two local corners, atlas bounds and material
// prefix. The record register and the subsequent ABI writes differ.
template<unsigned RecordReg>
inline std::uint32_t write_local_compact_pair(Cpu &c) {
    auto &r=c.r;
    const auto &f=c.f;
    set32(r[RecordReg],ld32(r[4].w[0]+36));
    const auto record=r[RecordReg].w[0];
    const auto store_x_y=[&](unsigned offset,unsigned scalar) {
        c.f[0]=fp::cvt_w_s(scalar);set32(r[15],c.f[0]);
        st16(record+offset,std::uint16_t(r[15].w[0]));
    };
    store_x_y(4,f[12]);store_x_y(6,f[13]);
    c.f[0]=fp::cvt_w_s(f[14]);set32(r[14],c.f[0]);
    const auto z=std::uint16_t(r[14].w[0]);st16(record+8,z);
    store_x_y(14,f[15]);store_x_y(16,f[16]);st16(record+18,z);
    const auto uv=[&](unsigned offset,unsigned scalar,bool last) {
        c.f[0]=fp::cvt_w_s(scalar);
        set32(r[15],(c.f[0]<<4)+(last?16u:0u));
        st16(record+offset,std::uint16_t(r[15].w[0]));
    };
    uv(0,f[17],false);uv(2,f[18],false);uv(10,f[19],true);uv(12,f[1],true);
    r[15].d[0]=ld16(r[6].w[0]);st16(record+20,std::uint16_t(r[15].w[0]));
    r[15].d[0]=ld8(r[6].w[0]+14);st8(record+22,std::uint8_t(r[15].w[0]));
    st8(record+23,std::uint8_t(r[5].w[0]));
    return record;
}

inline void author_local_compact_plain_pair(Cpu &c) { // 0x161548
    auto &r=c.r;
    const auto record=write_local_compact_pair<13>(c);
    st16(record+26,0);st16(record+24,0);st8(record+28,0);
    set32(r[14],0u-1);
    for(unsigned at:{34u,31u,32u,33u}) st8(record+at,255);
    r[15].d[0]=ld16(record+30)&65534ull;st16(record+30,std::uint16_t(r[15].w[0]));
    for(unsigned at:{38u,35u,36u}) st8(record+at,255);
    c.budget-=56;
    st8(record+37,255); // original branch delay slot
}

// Kind 4's original initializer call and its resume edge stay in AOT.
inline void author_local_compact_pair(Cpu &c) { // 0x161628
    write_local_compact_pair<16>(c);
    c.budget-=42;
}

inline void finish_local_compact_pair(Cpu &c) { // 0x1616D0
    auto &r=c.r;
    const auto record=r[16].w[0];
    st8(record+25,0);set32(r[14],0u-1);
    for(unsigned at:{47u,44u,45u,46u}) st8(record+at,255);
    r[15].d[0]=ld16(record+24)&65534ull;st16(record+24,std::uint16_t(r[15].w[0]));
    for(unsigned at:{51u,48u,49u}) st8(record+at,255);
    c.budget-=14;
    st8(record+50,255); // original branch delay slot
}

namespace field_visibility {
// A valid writer context is an ABI/safety witness, not a room or residency
// check. Reservation and material work remain in the one ordinary writer.
inline bool writer_context(unsigned display) noexcept {
    using atlas_dma::word;
    if (!display || display>kRamSize-104) return false;
    const auto *ram=PS2_RAM;
    const auto get=[ram](unsigned at){return word<unsigned>(ram+at);};
    const auto span=[](unsigned p,unsigned n){return p && p<=kRamSize-n;};
    const auto bank_index=get(display+64),bank=get(display+4),cursor=get(display);
    const auto qwc=get(display+48);
    const bool scratch=bank_index<2 && bank==kScratchpadBase+bank_index*atlas_dma::bank_bytes;
    const bool ram_bank=span(bank,atlas_dma::bank_bytes) && !(bank&15u);
    if ((!scratch && !ram_bank) || qwc>=atlas_dma::bank_bytes/16 ||
        cursor<bank || cursor-bank>atlas_dma::bank_bytes || (cursor&15u) ||
        word<std::int32_t>(ram+display+100)<0) return false;
    // Material prefix charges three QW and writes two; that legitimate
    // surplus does not affect visibility.
    const auto used=(cursor-bank)/16;
    return used<=qwc && (!used)==(!qwc);
}

// Authenticate the completed projection independently
// of the *result* of the original horizontal tests. Vertical/W/Z and
// source/packet ownership remain unchanged for this source family.
template<bool Compact=false>
inline std::optional<at1_scene_visibility::Bounds> projected_bounds(const Cpu &c) noexcept {
    if (c.r[11].d[0]>1 || c.r[10].d[0]>1 ||
        c.r[9].d[0] != 1 || c.r[8].d[0] != 1) return {};
    using atlas_dma::word;
    const auto *ram = PS2_RAM;
    const auto span = [](std::uint32_t p, unsigned n) { return p && p <= kRamSize - n; };
    const auto get = [ram](std::uint32_t at) { return word<std::uint32_t>(ram + at); };

    const auto sp = c.r[29].w[0], display = c.r[17].w[0], data = c.r[16].w[0];
    if ((sp & 15u) || !span(sp,288) || get(sp+280) != (Compact?0x15f7d8u:0x15f7b0u) ||
        !span(display,104) || !span(data,Compact?59:80)) return {};
    const auto owner=source(get(sp+256),data,false,Compact?3:0);
    if (!owner) return {};
    const auto table=0xadeae0u+owner->handle*320u;
    if (!span(table,320)) return {};
    const auto context = ram[data+(Compact?43:67)];
    constexpr unsigned limits=Compact?0xa77d20:0xa77cfc;
    if (context > 1 || get(limits) != 0x44200000 || get(limits+4) != 0x43e00000)
        return {};


    if constexpr(Compact) {
        const auto root=c.r[18].w[0];
        if(!span(root,4) || get(root)!=display ||
           !atlas_dma::quad_header(ram+sp+16*context,context))return {};
    }

    struct Vertex { std::uint32_t x16,y16; };
    std::array<Vertex,4> vertices{};
    std::uint32_t xmin = 65535, xmax = 0, ymin = 65535, ymax = 0;
    for (unsigned i=0; i<vertices.size(); ++i) {
        const auto at = sp+160+16*i;
        auto &point = vertices[i];
        point = {get(at),get(at+4)};
        // The writer packs Z by shifting left four, and the GS XYZF decoder
        // shifts it back. Keep the already clamped pre-rejection Z.
        if (point.x16 > 65535 || point.y16 > 65535 || get(at+8)>0xffffff ||
            word<std::int32_t>(ram+at+12)<=0 || word<std::uint16_t>(ram+data+(Compact?10*i:48+4*i))>0x3fffu ||
            word<std::uint16_t>(ram+data+(Compact?10*i+2:50+4*i))>0x3fffu) return {};
        if constexpr(Compact) {
            const auto uv=sp+96+16*i;
            if(get(uv)!=word<std::uint16_t>(ram+data+10*i) ||
               get(uv+4)!=word<std::uint16_t>(ram+data+10*i+2))return {};
        }
        xmin = std::min(xmin,point.x16);
        xmax = std::max(xmax,point.x16);
        ymin = std::min(ymin,point.y16);
        ymax = std::max(ymax,point.y16);
    }

    const at1_scene_visibility::Bounds bounds{int(xmin),int(xmax),int(ymin),int(ymax)};
    const auto cross = [](const auto &a,const auto &b,const auto &v) {
        return (std::int64_t(b.x16)-a.x16)*(std::int64_t(v.y16)-a.y16) -
               (std::int64_t(b.y16)-a.y16)*(std::int64_t(v.x16)-a.x16);
    };
    // The ordinary source emits (0,1,2) and (1,3,2). Either may cover
    // pixels independently; do not drop state-bearing degenerate packets.
    if (!bounds.has_area() || (!cross(vertices[0],vertices[1],vertices[2]) &&
        !cross(vertices[1],vertices[3],vertices[2]))) return {};
    return bounds;
}
} // namespace field_visibility

// The native scene owner decides horizontal visibility before the ordinary
// writer, for both accepted and rejected classic candidates. Refusal to
// authenticate is not a cull: preserve the original decision (including
// state-bearing degenerate packets). No material residency, private
// transport, or later GPU acknowledgement participates in this decision.
template<bool Compact=false>
inline at1_scene_visibility::Decision visibility(const Cpu &cpu,bool authored_source) noexcept {
    using at1_scene_visibility::Decision;
    const auto x_scale=::at1::camera::active_x_scale();
    // Source opt-in and native scene capability authenticate the connection
    // to the writer. Geometry comes from the source chart, not a GPU target.
    if(!authored_source || x_scale==::at1::camera::classic_x_scale || g_watch_on ||
       !gs::authored_scene::wide_geometry_owner.load(std::memory_order_acquire))
        return Decision::unavailable;
    const auto bounds=field_visibility::projected_bounds<Compact>(cpu);
    if(!bounds || !field_visibility::writer_context(cpu.r[17].w[0]))return Decision::unavailable;
    return bounds->visible(x_scale)?Decision::visible:Decision::outside;
}
inline bool reject_quad_horizontal(Cpu &c,bool authored_source) noexcept {
    c.budget-=2;
    const auto decision=visibility(c,authored_source);
    if(at1_scene_visibility::reject(decision,c.r[11].d[0]==0)) return true;
    c.budget-=2;
    return at1_scene_visibility::reject(decision,c.r[10].d[0]==0);
}

// Compact quad uses the same exact triangle strip and native off-scissor
// consumer, but rescue only stock rejects. Never remove a stock state write.
inline bool reject_compact_quad_horizontal(Cpu &c,bool authored_source) noexcept {
    using at1_scene_visibility::Decision;
    c.budget-=2;
    const bool first=c.r[11].d[0]==0,second=c.r[10].d[0]==0;
    const bool rescue=(first || second) && visibility<true>(c,authored_source)==Decision::visible;
    if(first && !rescue)return true;
    c.budget-=2;
    return second && !rescue;
}

// 15bcb0's two-vertex writer continues at 15c000 with projected positions
// already rounded. Rescue horizontal rejects only; the original UVs, Z,
// vertical gates, material calls, packet reservation and rollover stay live.
template<unsigned Kind=0>
inline bool sprite_visible(const Cpu &c,bool authored_source) noexcept {
    static_assert(Kind==0 || Kind==2 || Kind==4);
    constexpr bool compact=Kind!=0;
    constexpr unsigned resume=Kind==4?0x15f7ec:(compact?0x15f7c4:0x15f79c);
    constexpr unsigned clip_limits=Kind==4?0xa77d14:(compact?0xa77d08:0xa77cfc);
    const auto x_scale=::at1::camera::active_x_scale();
    if(!authored_source || x_scale==::at1::camera::classic_x_scale || g_watch_on ||
       c.r[9].d[0]!=1 || c.r[8].d[0]!=1 ||
       !gs::authored_scene::wide_geometry_owner.load(std::memory_order_acquire)) return false;
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    const auto get=[ram](unsigned address){return word<unsigned>(ram+address);};
    const auto sp=c.r[29].w[0], data=c.r[16].w[0], root=c.r[17].w[0], display=c.r[18].w[0];
    if(!sp || (sp&15u) || sp>kRamSize-192 || !root || root>kRamSize-4 || get(root)!=display ||
       get(sp+184)!=resume || get(clip_limits)!=0x44200000u || get(clip_limits+4)!=0x43e00000u)
        return false;
    const auto owner=source(get(sp+160),data,true,Kind);
    if(!owner || ram[data+(compact?23:35)]>1 || 0xadeae0u+owner->handle*320u>kRamSize-320 ||
       !field_visibility::writer_context(display)) return false;
    const auto x0=get(sp+96),y0=get(sp+100),x1=get(sp+112),y1=get(sp+116);
    if(std::max({x0,y0,x1,y1})>65535u) return false;
    if constexpr(compact) {
        // The source is in its real compact layout, but its emitted tag is
        // the same ordinary sprite tag used by the full-precision writer.
        for(unsigned i=0;i<2;++i) {
            const auto at=sp+96+16*i,uv=sp+64+16*i;
            if(get(at+8)>0xffffffu || std::int32_t(get(at+12))<=0 ||
               get(uv)>0x3fffu || get(uv+4)>0x3fffu)return false;
        }
    }
    return at1_scene_visibility::Bounds{int(std::min(x0,x1)),int(std::max(x0,x1)),
        int(std::min(y0,y1)),int(std::max(y0,y1))}.visible(x_scale);
}

// If either stock edge rejected, inspect the original sprite and aperture
// only once. Both branch charges and their early-exit order remain exact.
template<unsigned Kind=0>
inline bool reject_sprite_horizontal(Cpu &c,bool authored_source) noexcept {
    c.budget-=2;
    const bool first=c.r[11].d[0]==0, second=c.r[10].d[0]==0;
    const bool rescue=(first || second) && sprite_visible<Kind>(c,authored_source);
    if(first && !rescue) return true;
    c.budget-=2;
    return second && !rescue;
}

}
