#pragma once

#include "at1_atlas_dma.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_scene_visibility.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <optional>

namespace ps2::at1_qmap_atlas {
// The original type-50/51 descriptor owns the flattened quad's resource and
// UV record. Resolve it once for both emitted cells and culled native quads;
// a map address, a texture handle or one captured record is never an owner.
struct Source {
    const std::uint8_t *row;
    unsigned kind, handle;
};
inline std::optional<Source> source(unsigned slot, unsigned data, bool sprite=false) noexcept {
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    const auto span=[](unsigned p,unsigned n){return p && p<=kRamSize-n;};
    if (!span(slot,40) || !span(data,sprite?45u:80u) || ram[slot+32]!=(sprite?0:1) || word<unsigned>(ram+slot+36)!=data)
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
    const auto handle=word<std::uint16_t>(ram+data+(sprite?32:64));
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

// Only invoked after the last original store of the authenticated 15c33c
// PACKED writer, not on its common (also reachable by culling) epilogue label.
inline void written_quad(const Cpu &c) noexcept {
    motion_ingress::ee.hit(motion_ingress::Family::qmap_quad,motion_ingress::Step::writer);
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
    motion_ingress::ee.hit(motion_ingress::Family::qmap_quad,motion_ingress::Step::owned);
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

// The ordinary writer alone publishes scratch cell receipts.
inline void arm(std::uint32_t display,std::uint32_t dma_qwc) noexcept {
    if(!display || display>kRamSize-8 || !atlas_dma::scratch_cells::has_pending()) return;
    const auto bank=atlas_dma::word<std::uint32_t>(PS2_RAM+display+4);
    atlas_dma::scratch_cells::arm(display,bank,dma_qwc);
}

inline void discard_pending() noexcept {
    atlas_dma::scratch_cells::discard();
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
inline std::optional<at1_scene_visibility::Bounds> projected_bounds(const Cpu &c) noexcept {
    if (c.r[11].d[0]>1 || c.r[10].d[0]>1 ||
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
            word<std::int32_t>(ram+at+12)<=0 || word<std::uint16_t>(ram+data+48+4*i)>0x3fffu ||
            word<std::uint16_t>(ram+data+50+4*i)>0x3fffu) return {};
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
inline at1_scene_visibility::Decision visibility(const Cpu &cpu,bool authored_source) noexcept {
    using at1_scene_visibility::Decision;
    const auto x_scale=::at1::camera::active_x_scale();
    // Source opt-in and native scene capability authenticate the connection
    // to the writer. Geometry comes from the source chart, not a GPU target.
    if(!authored_source || x_scale==::at1::camera::classic_x_scale || g_watch_on ||
       !gs::authored_scene::wide_geometry_owner.load(std::memory_order_acquire))
        return Decision::unavailable;
    const auto bounds=field_visibility::projected_bounds(cpu);
    if(!bounds || !field_visibility::writer_context(cpu.r[17].w[0]))return Decision::unavailable;
    return bounds->visible(x_scale)?Decision::visible:Decision::outside;
}
inline bool reject_visibility(const Cpu &cpu,bool authored_source,unsigned reg) noexcept {
    return at1_scene_visibility::reject(visibility(cpu,authored_source),cpu.r[reg].d[0]==0);
}

// 15bcb0's two-vertex writer continues at 15c000 with projected positions
// already rounded. Rescue horizontal rejects only; the original UVs, Z,
// vertical gates, material calls, packet reservation and rollover stay live.
inline bool sprite_visible(const Cpu &c,bool authored_source) noexcept {
    const auto x_scale=::at1::camera::active_x_scale();
    if(!authored_source || x_scale==::at1::camera::classic_x_scale || g_watch_on ||
       c.r[9].d[0]!=1 || c.r[8].d[0]!=1 ||
       !gs::authored_scene::wide_geometry_owner.load(std::memory_order_acquire)) return false;
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    const auto get=[ram](unsigned address){return word<unsigned>(ram+address);};
    const auto sp=c.r[29].w[0], data=c.r[16].w[0], root=c.r[17].w[0], display=c.r[18].w[0];
    if(!sp || (sp&15u) || sp>kRamSize-192 || !root || root>kRamSize-4 || get(root)!=display ||
       get(sp+184)!=0x15f79cu || get(0xa77cfc)!=0x44200000u || get(0xa77d00)!=0x43e00000u)
        return false;
    const auto owner=source(get(sp+160),data,true);
    if(!owner || ram[data+35]>1 || 0xadeae0u+owner->handle*320u>kRamSize-320 ||
       !field_visibility::writer_context(display)) return false;
    const auto x0=get(sp+96),y0=get(sp+100),x1=get(sp+112),y1=get(sp+116);
    if(std::max({x0,y0,x1,y1})>65535u) return false;
    return at1_scene_visibility::Bounds{int(std::min(x0,x1)),int(std::max(x0,x1)),
        int(std::min(y0,y1)),int(std::max(y0,y1))}.visible(x_scale);
}

}
