#pragma once

#include "at1_qmap_material.hpp"
#include "at1_atlas_dma.hpp"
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
    const auto index=word<std::int16_t>(ram+descriptor+8);
    const auto record=std::int64_t(word<unsigned>(ram+descriptor))+std::int64_t(index)*20;
    if (index<0 || record<=0 || record>kRamSize-20) return {};
    const auto *row=ram+record;
    const auto handle=word<std::uint16_t>(ram+data+64);
    if (handle>0x7fffu || handle!=word<std::uint16_t>(row)) return {};
    return Source{row,kind,handle};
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
    if (!owner || owner->kind!=50) return;
    const auto *p=owner->row;
    const atlas_dma::Cell cell{word<std::uint16_t>(p+2),word<std::uint16_t>(p+4),
                               word<std::uint16_t>(p+6),word<std::uint16_t>(p+8)};
    if(cell.left>cell.right || cell.top>cell.bottom ||
       word<std::uint16_t>(p+10)!=cell.right-cell.left+1 ||
       word<std::uint16_t>(p+12)!=cell.bottom-cell.top+1)return;
    const auto end=word<std::uint32_t>(ram+display), begin=word<std::uint32_t>(ram+display+4);
    if((begin&15)||!span(begin,atlas_dma::quad_bytes)||end<begin+atlas_dma::quad_bytes ||
       end-begin>atlas_dma::bank_bytes || end>kRamSize)return;
    const auto at=end-atlas_dma::quad_bytes;
    // No yields/foreign calls between the original stores and this hook.
    // Validate the actual packet, not the UV extrema as an ownership guess.
    atlas_dma::stage(at,std::span<const std::uint8_t,atlas_dma::quad_bytes>(ram+at,atlas_dma::quad_bytes),cell);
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
    if(atlas_dma::sides::pending.count && display && display<=kRamSize-8)
        atlas_dma::sides::arm(display,atlas_dma::word<std::uint32_t>(PS2_RAM+display+4),dma_qwc);
}

namespace field_side {
struct Capture {
    atlas_dma::SideQuad quad;
    std::uint32_t display, bank;
    bool empty_material_ready{};
};

inline ::at1::qmap_material::Texture material_extent(std::uint64_t tex0, unsigned kind) noexcept {
    const auto psm=unsigned(tex0>>20)&63u;
    if ((tex0>>51)!=(1u<<10) || ((tex0>>34)&7u)!=1u) return {};
    // CT32 CSM1, CSA0/CLD1 and MODULATE with texture alpha. Preserve
    // distinct source writer layouts for type 50 vs the packed UV type 51.
    if (kind==51 ? (psm!=0x24u && psm!=0x2cu) :
        kind!=50 || (psm!=0x13u && psm!=0x1bu)) return {};
    const auto extent=::at1::qmap_material::texture_view(psm,(tex0>>14)&63u,(tex0>>26)&15u,(tex0>>30)&15u);
    return extent.disjoint_vram(tex0&0x3fffu,(tex0>>37)&0x3fffu) ? extent : ::at1::qmap_material::Texture{};
}

inline std::optional<Capture> capture(const Cpu &c, bool wide16x9) noexcept {
    const auto left = c.r[11].d[0], right = c.r[10].d[0];
    if (!wide16x9 || left > 1 || right > 1 || left == right ||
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
    const auto kind=owner->kind;
    const auto *row=owner->row;
    const auto table=0xadeae0u+owner->handle*320u;
    if (!span(table,320) || word<std::uint16_t>(ram+table+16)!=1) return {};
    const auto tex0 = word<std::uint64_t>(ram+table+32);
    const auto extent = material_extent(tex0,kind);
    const auto context = ram[data+67];
    if (!extent || context > 1 || get(0xa77cfc) != 0x44200000 || get(0xa77d00) != 0x43e00000)
        return {};

    const auto bank_index = get(display+64), bank = get(display+4), cursor = get(display);
    const auto qwc = get(display+48);
    // A culled first tile owns offset zero without emitting guest bytes.
    // It remains inert until an authenticated DMA or empty final frontier
    // submits this same bank.
    if (bank_index > 1 || bank != kScratchpadBase+bank_index*atlas_dma::bank_bytes ||
        qwc >= atlas_dma::bank_bytes/16 || cursor != bank+qwc*16 ||
        word<std::int32_t>(ram+display+100) < 0) return {};

    const auto shading = source_shading(sp,data,c.r[28].w[0]);
    if (!shading) return {};
    Capture result{{{},tex0,cursor-bank,context,shading->fog_color,shading->fog,shading->rgba},display,bank};
    // The original 15c8f4/15c934 material branches would upload when either
    // allocation is negative or the CLUT generation differs. +16==1 alone
    // describes palette mode, not residency. An empty native-only tail has no
    // original material call to repair this; permit it only when both live
    // allocations already match its captured TEX0 and the palette is current.
    result.empty_material_ready = get(table)==(tex0&0x3fffu) &&
        get(table+4)==((tex0>>37)&0x3fffu) &&
        word<std::uint16_t>(ram+table+304)==word<std::uint16_t>(ram+table+306);
    auto &vertices = result.quad.strip;
    std::uint32_t xmin = 65535, xmax = 0, ymin = 65535, ymax = 0;
    for (unsigned i=0; i<vertices.size(); ++i) {
        const auto at = sp+160+16*i;
        // Type 50 is a rectangular cell; the right/bottom corner includes
        // the terminal texel. Type 51 supplies each corner as a packed byte.
        constexpr unsigned u_slot[]{3,2,7,6}, v_slot[]{5,4,9,8};
        const auto u = kind == 50 ? int(word<std::int16_t>(row+(i&1 ? 6 : 2)))+int(i&1) : int(row[u_slot[i]]);
        const auto v = kind == 50 ? int(word<std::int16_t>(row+(i&2 ? 8 : 4)))+int((i>>1)&1) : int(row[v_slot[i]]);
        auto &point = vertices[i];
        point = {get(at),get(at+4),get(at+8),word<std::uint16_t>(ram+data+48+4*i),
                 word<std::uint16_t>(ram+data+50+4*i)};
        // The writer packs Z by shifting left four, and the GS XYZF decoder
        // shifts it back. Keep the already clamped pre-rejection Z.
        if (point.x16 > 65535 || point.y16 > 65535 || point.z > 0xffffff ||
            word<std::int32_t>(ram+at+12) <= 0 || u < 0 || v < 0 ||
            u > int(extent.width) || v > int(extent.height) ||
            point.u16 != unsigned(u)*16 || point.v16 != unsigned(v)*16) return {};
        xmin = std::min(xmin,point.x16);
        xmax = std::max(xmax,point.x16);
        ymin = std::min(ymin,point.y16);
        ymax = std::max(ymax,point.y16);
    }

    constexpr int origin_x16 = 1728*16, origin_y16 = 1824*16;
    const auto wide_x64 = [](int x16) { return 3*(x16-origin_x16)+80*64; };
    if (xmin >= xmax || ymin >= ymax || ymax <= origin_y16 || ymin >= (1824+448)*16 ||
        (!left ? xmax >= origin_x16 || wide_x64(int(xmax)) <= 0 :
                 xmin < (1728+640)*16 || wide_x64(int(xmin)) >= 640*64)) return {};
    const auto cross = [](const auto &a,const auto &b,const auto &v) {
        return (std::int64_t(b.x16)-a.x16)*(std::int64_t(v.y16)-a.y16) -
               (std::int64_t(b.y16)-a.y16)*(std::int64_t(v.x16)-a.x16);
    };
    const auto a = cross(vertices[0],vertices[1],vertices[2]);
    const auto b = cross(vertices[1],vertices[3],vertices[2]);
    if (!a || !b || (a > 0) != (b > 0)) return {};
    return result;
}
} // namespace field_side

inline void stage_side(const Cpu &cpu, bool wide16x9) noexcept {
    if (!atlas_dma::side_consumer) return;
    if (const auto field = field_side::capture(cpu,wide16x9)) {
        atlas_dma::sides::stage(field->display,field->bank,field->quad);
        if (!field->empty_material_ready) atlas_dma::sides::invalidate_empty_frontier();
    }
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
