#pragma once

#include "at1_qmap_material.hpp"
#include "at1_atlas_dma.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_scene_visibility.hpp"
#include "ps2/memory.hpp"
#include "ps2/fpu.hpp"
#include "at1_native_fog.hpp"
#include <algorithm>
#include <optional>

namespace ps2::at1_qmap_atlas {
// The original type-50/51 descriptor owns the flattened quad's resource and
// UV record. Resolve it once for both emitted cells and culled native quads;
// a map address, a texture handle or one captured record is never an owner.
struct Source {
    const std::uint8_t *row;
    unsigned kind, handle;
};
inline std::optional<Source> source(unsigned slot, unsigned data) noexcept {
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    const auto span=[](unsigned p,unsigned n){return p && p<=kRamSize-n;};
    if (!span(slot,40) || !span(data,80) || ram[slot+32]!=1 || word<unsigned>(ram+slot+36)!=data)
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
    const auto handle=word<std::uint16_t>(ram+data+64);
    if (handle>0x7fffu || handle!=word<std::uint16_t>(row)) return {};
    return Source{row,kind,handle};
}

// The same source cell is used by the emitted and native-only paths.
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

// Only invoked after the last original store of the authenticated 15c33c
// PACKED writer, not on its common (also reachable by culling) epilogue label.
inline void written_quad(const Cpu &c) noexcept {
    if(!atlas_dma::consumer)return;
    const auto *ram=PS2_RAM;
    using atlas_dma::word;
    const auto span=[](std::uint32_t p,unsigned n){return p && p<=kRamSize-n;};
    const auto sp=c.r[29].w[0], display=c.r[17].w[0], data=c.r[16].w[0];
    if(!span(sp,288)||!span(display,52)||word<std::uint32_t>(ram+sp+280)!=0x15f7b0u) return;
    const auto owner=source(word<unsigned>(ram+sp+256),data);
    if(!owner)return;
    const auto cell=source_cell(*owner);
    if(!cell)return;
    const auto end=word<std::uint32_t>(ram+display), begin=word<std::uint32_t>(ram+display+4);
    if((begin&15) || end<begin || end-begin<atlas_dma::quad_bytes ||
       end-begin>atlas_dma::bank_bytes)return;
    const auto at=end-atlas_dma::quad_bytes;
    // No yields/foreign calls between the original stores and this hook.
    // The same authentic writer uses RAM and the two SPR banks.
    if(begin==kScratchpadBase || begin==kScratchpadBase+atlas_dma::bank_bytes) {
        if(!span(display,68) || word<unsigned>(ram+display+64)!=(begin-kScratchpadBase)/atlas_dma::bank_bytes)return;
        const auto offset=at-kScratchpadBase;
        atlas_dma::scratch_cells::stage(display,offset,
            std::span<const std::uint8_t,atlas_dma::quad_bytes>(PS2_SPR+offset,atlas_dma::quad_bytes),*cell);
    } else if(span(begin,atlas_dma::quad_bytes) && end<=kRamSize) {
        atlas_dma::stage(at,std::span<const std::uint8_t,atlas_dma::quad_bytes>(ram+at,atlas_dma::quad_bytes),*cell);
    }
}

struct Shading {
    std::uint32_t rgba, fog_color;
    std::uint8_t fog;
};

// Resolve the two authored fog lights as 19DF70 does. Its position helper
// 1C26E8 is an authenticated no-op, so both lights use the live reference
// position, not a guessed quad centre. Read-only evaluation lets a culled
// quad keep the same shading without running its old GIF/material writer.
inline std::optional<std::array<std::uint8_t,4>> light_fog(unsigned data) noexcept {
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    std::array<std::uint8_t,4> fog{ram[data+69],ram[data+70],ram[data+71],ram[data+72]};
    for (unsigned i=0;i<2;++i) {
        const auto light=0xd10de0u+32*i;
        if (!ram[light+19]) continue;
        const auto object=word<unsigned>(ram+0xd10dd0u);
        if (!object || object>kRamSize-80 || (object&15u)) return {};
        std::array<std::uint32_t,3> squared{};
        for (unsigned axis=0;axis<3;++axis) {
            const auto delta=fp::sub(word<unsigned>(ram+light+4*axis),word<unsigned>(ram+object+64+4*axis));
            squared[axis]=fp::mul(delta,delta);
        }
        const auto distance=fp::add(fp::add(squared[0],squared[1]),squared[2]);
        const unsigned radius=unsigned(ram[light+18])*100;
        if (fp::key(fp::cvt_s_w(radius*radius))<fp::key(distance)) continue;
        std::uint32_t flags=0;
        const auto span=fp::cvt_s_w(radius);
        const auto weight=fp::ee::div(flags,fp::ee::sub(flags,span,fp::ee::sqrt(flags,distance)),span);
        const auto delta=fp::cvt_s_w(unsigned(int(ram[light+16])-int(fog[3])));
        const auto value=fp::ee::add(flags,fp::cvt_s_w(fog[3]),fp::ee::mul(flags,delta,weight));
        fog={ram[data+73],ram[data+74],ram[data+75],std::uint8_t(fp::cvt_w_s(value))};
        break; // source order: the first in-range light owns the result
    }
    return fog;
}

inline std::optional<Shading> source_shading(unsigned sp,unsigned data,unsigned gp) noexcept {
    const auto fog=light_fog(data);
    if (!fog) return {};
    // The authenticated gamma callback preserves intensity. Both material
    // equations multiply its RGB by (255-fog), so at 255 its color has no
    // contribution. Unknown callbacks could change intensity and still fail.
    const auto callback=atlas_dma::word<unsigned>(PS2_RAM+0x58eba8u);
    const auto shaded=(*fog)[3]==255 && callback==0x135bdcu ? fog :
        at1_native_fog::shade(callback,*fog,gp);
    if (!shaded) return {};
    std::uint32_t rgba=0;
    for (unsigned i=0;i<4;++i) rgba|=std::uint32_t(PS2_RAM[sp+224+4*i])<<(8*i);
    return Shading{rgba,std::uint32_t((*shaded)[0])|(std::uint32_t((*shaded)[1])<<8)|
                       (std::uint32_t((*shaded)[2])<<16),(*shaded)[3]};
}

// A side-only first tile has no guest bytes until an ordinary tag submits
// the same scratch bank. The generic transport owns that ordering boundary.
inline void arm(std::uint32_t display,std::uint32_t dma_qwc) noexcept {
    if(!display || display>kRamSize-8 ||
       (!atlas_dma::sides::pending.count && !atlas_dma::scratch_cells::has_pending())) return;
    const auto bank=atlas_dma::word<std::uint32_t>(PS2_RAM+display+4);
    atlas_dma::sides::arm(display,bank,dma_qwc);
    atlas_dma::scratch_cells::arm(display,bank,dma_qwc);
}

inline void discard_pending() noexcept {
    atlas_dma::sides::discard();
    atlas_dma::scratch_cells::discard();
}

// An upload on an empty bank has no original GIF prefix to flush. Submit
// its source-owned side records before the next material can reuse VRAM.
// With a nonempty bank the original uploader flushes that bank itself.
inline void before_material_upload(const Cpu &c) {
    const auto display=c.r[17].w[0];
    const auto &p=atlas_dma::sides::pending;
    if(!p.count || p.display!=display || !display || display>kRamSize-104) return;
    const auto *d=PS2_RAM+display;
    const auto bank=atlas_dma::word<unsigned>(d+4), index=atlas_dma::word<unsigned>(d+64);
    if(!atlas_dma::word<unsigned>(d+48) && atlas_dma::word<unsigned>(d)==bank &&
       index<2 && bank==kScratchpadBase+index*atlas_dma::bank_bytes &&
       atlas_dma::word<std::int32_t>(d+100)>=0)
        (void)atlas_dma::sides::finish_empty(display,bank);
}

namespace field_side {
// Source projection is independent of the diagnostic DMA record.
struct ProjectedVertex { std::uint32_t x16,y16,z,u16,v16; };
struct Geometry {
    Source owner;
    std::array<ProjectedVertex,4> strip;
    std::uint32_t display,table,context;
    bool nondegenerate{};
    at1_scene_visibility::Bounds bounds{};
};
struct WriterFrontier { std::uint32_t bank,offset; };
struct Capture {
    atlas_dma::SideQuad quad;
    std::uint32_t display, bank;
    bool material_ready{};
};

inline ::at1::qmap_material::Texture material_extent(std::uint64_t tex0, unsigned kind) noexcept {
    const auto psm=unsigned(tex0>>20)&63u;
    if ((tex0>>51)!=(1u<<10) || ((tex0>>34)&7u)!=1u) return {};
    // The descriptor kind determines UV encoding, not the indexed material
    // format. The same GS texture and private palette sampler serve both.
    if (kind!=50 && kind!=51) return {};
    const auto extent=::at1::qmap_material::texture_view(psm,(tex0>>14)&63u,(tex0>>26)&15u,(tex0>>30)&15u);
    return extent.disjoint_vram(tex0&0x3fffu,(tex0>>37)&0x3fffu) ? extent : ::at1::qmap_material::Texture{};
}

// Validate the real source writer's ABI, not available room or material readiness.
inline std::optional<WriterFrontier> writer_frontier(unsigned display) noexcept {
    using atlas_dma::word;
    if (!display || display>kRamSize-104) return {};
    const auto *ram=PS2_RAM;
    const auto get=[ram](unsigned at){return word<unsigned>(ram+at);};
    const auto span=[](unsigned p,unsigned n){return p && p<=kRamSize-n;};
    const auto bank_index = get(display+64), bank = get(display+4), cursor = get(display);
    const auto qwc = get(display+48);
    // A culled first tile owns offset zero without emitting guest bytes.
    // It remains inert until an authenticated DMA or empty final frontier
    // submits this same bank.
    const bool scratch=bank_index<2 && bank==kScratchpadBase+bank_index*atlas_dma::bank_bytes;
    const bool ram_bank=span(bank,atlas_dma::bank_bytes) && !(bank&15u);
    if ((!scratch && !ram_bank) ||
        qwc >= atlas_dma::bank_bytes/16 || cursor<bank || cursor-bank>atlas_dma::bank_bytes ||
        (cursor&15u) || word<std::int32_t>(ram+display+100)<0) return {};
    const auto used=(cursor-bank)/16;
    // The original 10E194 material prefix charges three QW but stores
    // two. A preceding material can leave a legitimate charge surplus.
    // The actual byte cursor owns the side-tag position; arm/seal and
    // the GIF walker still authenticate the real submitted packet.
    if(used>qwc || (!used)!=(!qwc))return {};

    return WriterFrontier{bank,cursor-bank};
}

// Authenticate the completed projection independently
// of the *result* of the original horizontal tests. Vertical/W/Z and
// source/packet ownership remain unchanged for this source family.
inline std::optional<Geometry> projected_geometry(const Cpu &c, bool wide16x9) noexcept {
    if (!wide16x9 || c.r[11].d[0]>1 || c.r[10].d[0]>1 ||
        c.r[9].d[0] != 1 || c.r[8].d[0] != 1) return {};
    using atlas_dma::word;
    const auto *ram = PS2_RAM;
    const auto span = [](std::uint32_t p, unsigned n) { return p && p <= kRamSize - n; };
    const auto get = [ram](std::uint32_t at) { return word<std::uint32_t>(ram + at); };

    const auto sp = c.r[29].w[0], display = c.r[17].w[0], data = c.r[16].w[0];
    if ((sp & 15u) || !span(sp,288) || get(sp+280) != 0x15f7b0u ||
        !span(display,104) || !span(data,80)) return {};
    const auto owner=source(get(sp+256),data);
    if (!owner) return {};
    const auto table=0xadeae0u+owner->handle*320u;
    if (!span(table,320)) return {};
    const auto context = ram[data+67];
    if (context > 1 || get(0xa77cfc) != 0x44200000 || get(0xa77d00) != 0x43e00000)
        return {};


    Geometry result{*owner,{},display,table,context};
    auto &vertices = result.strip;
    std::uint32_t xmin = 65535, xmax = 0, ymin = 65535, ymax = 0;
    for (unsigned i=0; i<vertices.size(); ++i) {
        const auto at = sp+160+16*i;
        auto &point = vertices[i];
        point = {get(at),get(at+4),get(at+8),word<std::uint16_t>(ram+data+48+4*i),
                 word<std::uint16_t>(ram+data+50+4*i)};
        // The writer packs Z by shifting left four, and the GS XYZF decoder
        // shifts it back. Keep the already clamped pre-rejection Z.
        if (point.x16 > 65535 || point.y16 > 65535 || point.z > 0xffffff ||
            word<std::int32_t>(ram+at+12) <= 0 || point.u16 > 0x3fffu || point.v16 > 0x3fffu) return {};
        xmin = std::min(xmin,point.x16);
        xmax = std::max(xmax,point.x16);
        ymin = std::min(ymin,point.y16);
        ymax = std::max(ymax,point.y16);
    }

    result.bounds={int(xmin),int(xmax),int(ymin),int(ymax)};
    const auto cross = [](const auto &a,const auto &b,const auto &v) {
        return (std::int64_t(b.x16)-a.x16)*(std::int64_t(v.y16)-a.y16) -
               (std::int64_t(b.y16)-a.y16)*(std::int64_t(v.x16)-a.x16);
    };
    // The source emits (0,1,2) and (1,3,2). Either can cover pixels
    // independently. Only the private single-snapshot draw needs a convex quad.
    const auto a=cross(vertices[0],vertices[1],vertices[2]);
    const auto b=cross(vertices[1],vertices[3],vertices[2]);
    result.nondegenerate=a||b;
    return result;
}

// Only the historical QA transport needs a proven classic-culled quad.
// Production uses the native decision below for BOTH branch outcomes.
inline std::optional<Geometry> geometry(const Cpu &c, bool wide16x9) noexcept {
    const auto left=c.r[11].d[0],right=c.r[10].d[0];
    if(left==right)return {};
    const auto g=projected_geometry(c,wide16x9);
    if(!g || !g->nondegenerate || !g->bounds.visible())return {};
    // Preserve the probe's original no-classic-pixel proof, including
    // quantized equality on the left. It is not production visibility.
    constexpr auto origin=at1_scene_visibility::source_origin_x16;
    constexpr auto far=origin+at1_scene_visibility::logical_width*16;
    if(!left ? g->bounds.xmax>origin : g->bounds.xmin<far)return {};
    return g;
}

inline std::optional<Capture> capture(const Cpu &c, const Geometry &g) noexcept {
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    // The private transfer attaches to a scratch GIF frontier. The original
    // writer also supports RAM packets and consumes the live UV values.
    const auto frontier=writer_frontier(g.display);
    if (!frontier || frontier->bank<kRamSize) return {};
    const auto &v=g.strip;
    const auto cross=[](const auto &a,const auto &b,const auto &p) {
        return (std::int64_t(b.x16)-a.x16)*(std::int64_t(p.y16)-a.y16) -
               (std::int64_t(b.y16)-a.y16)*(std::int64_t(p.x16)-a.x16);
    };
    const auto a=cross(v[0],v[1],v[2]), b=cross(v[1],v[3],v[2]);
    const auto c0=cross(v[0],v[1],v[3]), c2=cross(v[3],v[2],v[0]);
    if (!((a>0 && b>0 && c0>0 && c2>0) || (a<0 && b<0 && c0<0 && c2<0))) return {};
    const auto kind=g.owner.kind;
    const auto *row=g.owner.row;
    for (unsigned i=0;i<g.strip.size();++i) {
        // Type 50 is a rectangular cell; the right/bottom corner includes
        // the terminal texel. Type 51 supplies each corner as a packed byte.
        constexpr unsigned u_slot[]{3,2,7,6}, v_slot[]{5,4,9,8};
        const auto u = kind == 50 ? int(word<std::int16_t>(row+(i&1 ? 6 : 2)))+int(i&1) : int(row[u_slot[i]]);
        const auto v = kind == 50 ? int(word<std::int16_t>(row+(i&2 ? 8 : 4)))+int((i>>1)&1) : int(row[v_slot[i]]);
        const auto &point=g.strip[i];
        if (u<0 || v<0 || u>1023 || v>1023 ||
            point.u16!=unsigned(u)*16 || point.v16!=unsigned(v)*16) return {};
    }
    const auto table=g.table;
    if (word<std::uint16_t>(ram+table+16)!=1) return {};
    const auto tex0=word<std::uint64_t>(ram+table+32);
    const auto extent=material_extent(tex0,g.owner.kind);
    if (!extent || std::any_of(g.strip.begin(),g.strip.end(),[&](const auto &v) {
        return v.u16>extent.width*16u || v.v16>extent.height*16u;
    })) return {};
    const auto shading=source_shading(c.r[29].w[0],c.r[16].w[0],c.r[28].w[0]);
    if (!shading) return {};
    Capture result{{{},0,frontier->offset,static_cast<std::uint8_t>(g.context)},g.display,frontier->bank};
    for(unsigned i=0;i<g.strip.size();++i) {
        const auto &p=g.strip[i];
        result.quad.strip[i]={p.x16,p.y16,p.z,p.u16,p.v16};
    }
    result.quad.tex0=tex0;
    result.quad.rgba=shading->rgba;
    result.quad.fog_color=shading->fog_color;
    result.quad.fog=shading->fog;
    if(((tex0>>20)&63u)==0x13u)
        if(const auto cell=source_cell(g.owner))result.quad.cell=*cell;
    // +16 is palette mode, not residency. Neither an empty bank nor a
    // nonempty bank proves that this *culled* source ran its material writer.
    // Its cached TEX0 can point at an earlier occupant of the allocation.
    result.material_ready=word<unsigned>(ram+table)==(tex0&0x3fffu) &&
        word<unsigned>(ram+table+4)==((tex0>>37)&0x3fffu) &&
        word<std::uint16_t>(ram+table+304)==word<std::uint16_t>(ram+table+306);
    return result;
}
inline std::optional<Capture> capture(const Cpu &c,bool wide16x9) noexcept {
    const auto g=geometry(c,wide16x9);
    return g?capture(c,*g):std::nullopt;
}
} // namespace field_side

// The native scene owner decides horizontal visibility before the ordinary
// writer, for both accepted and rejected classic candidates. Refusal to
// authenticate is not a cull: preserve the original decision (including
// state-bearing degenerate packets). No material residency, private
// transport, or later GPU acknowledgement participates in this decision.
inline at1_scene_visibility::Decision visibility(const Cpu &cpu,bool wide16x9) noexcept {
    using at1_scene_visibility::Decision;
    if(!wide16x9 || g_watch_on ||
       !gs::authored_scene::wide_geometry_owner.load(std::memory_order_acquire))
        return Decision::unavailable;
    const auto g=field_side::projected_geometry(cpu,wide16x9);
    if(!g || !g->nondegenerate || !g->bounds.has_area() ||
       !field_side::writer_frontier(g->display))return Decision::unavailable;
    return g->bounds.visible()?Decision::visible:Decision::outside;
}
inline bool reject_visibility(const Cpu &cpu,bool wide16x9,unsigned reg) noexcept {
    return at1_scene_visibility::reject(visibility(cpu,wide16x9),cpu.r[reg].d[0]==0);
}

// Compatibility predicate for the explicitly constructed QA transport
// and its historical classic-culled test. The authenticated writer is the
// owner of real field geometry. A validated wide candidate must continue:
// only it has the actual TEX/CLUT residency, light callback, GS state,
// scratch reservation and ordering. The native renderer consumes its real
// off-scissor triangles via draw_native_unclipped.
//
// Never retire a real quad merely because optional side metadata could be
// staged. The later GIF queue and painter may decline that metadata for a
// different effective material, target, pipeline or boundary. Such a refusal
// cannot reconstruct the omitted source packet. Native scene capability is
// published by its renderer, independently of the private transport probe.
// This route does not submit private side metadata.
inline bool route_side(const Cpu &cpu,bool wide16x9) noexcept {
    if(!gs::authored_scene::wide_geometry_owner.load(std::memory_order_acquire) || g_watch_on)return false;
    const auto g=field_side::geometry(cpu,wide16x9);
    return g && field_side::writer_frontier(g->display).has_value();
}

// These two final flushes have completed the original SDK waits and are about
// to test the stock QW count. A wholly classic-culled tail can contain authored
// side quads without a single GIF word; its zero-count branch never calls DMA.
// Publish that tail at this exact frontier, before the existing terminal
// discard and any next upload/present. The transport owns ordering and the
// renderer independently requires an already open matching color/depth bank.
inline bool finish_empty(const Cpu &cpu, std::uint32_t pc, bool wide16x9) {
    if (!wide16x9 || !atlas_dma::side_consumer || !atlas_dma::sides::pending.count ||
        (pc!=0x106a4cu && pc!=0x106bacu) || cpu.r[31].d[0]!=pc ||
        cpu.r[17].d[0]!=0xade670u) return false;
    const auto sp=cpu.r[29].w[0], display=cpu.r[16].w[0];
    if ((sp&15u) || !sp || sp>kRamSize-32 || !display || display>kRamSize-104) return false;
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    const auto bank=word<std::uint32_t>(ram+display+4);
    const auto index=word<std::uint32_t>(ram+display+64);
    if (index>1 || bank!=kScratchpadBase+index*atlas_dma::bank_bytes ||
        word<std::uint32_t>(ram+display)!=bank || word<std::uint32_t>(ram+display+48) ||
        word<std::int32_t>(ram+display+100)<0) return false;
    return atlas_dma::sides::finish_empty(display,bank);
}
}
