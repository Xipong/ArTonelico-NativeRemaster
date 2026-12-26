#pragma once

#include "at1_scene_source.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstring>
#include <optional>

namespace ps2::at1_qmap_records {

struct Layout { unsigned bytes,handle,flags,fog,tag; };
inline constexpr std::array<Layout,5> layouts{{
    {45,32,36,37,0x992c58},
    {77,64,68,69,0x992c78},
    {39,20,30,31,0x992c98},
    {59,40,50,51,0x992cd8},
    {52,20,24,44,0x992cb8},
}};

inline bool span(unsigned address,unsigned size) noexcept {
    return address && size<=kRamSize && address<=kRamSize-size;
}

template<class T> inline T word(const std::uint8_t *data) noexcept {
    T value;
    std::memcpy(&value,data,sizeof value);
    return value;
}

inline constexpr bool rectangle(unsigned kind) noexcept {return kind==0 || kind==2 || kind==4;}

inline constexpr unsigned mesh_bytes(unsigned kind) noexcept {
    return (kind<2 ? 16u : 10u)*(rectangle(kind) ? 2u : 4u);
}

inline void decode(scene_source::WorldGeometry &mesh,unsigned kind,const std::uint8_t *data) {
    mesh.count=rectangle(kind) ? 2 : 4;
    mesh.topology=rectangle(kind) ? scene_source::WorldTopology::rectangle : scene_source::WorldTopology::strip;
    for(unsigned i=0;i<mesh.count;++i) {
        auto &v=mesh.vertices[i];
        v.local[3]=1.f;
        v.rgba=0x80808080u;
        for(unsigned axis=0;axis<3;++axis) {
            v.local[axis]=kind<2 ? word<float>(data+12*i+4*axis) :
                float(word<std::int16_t>(data+10*i+4+2*axis));
        }
        for(unsigned axis=0;axis<2;++axis) {
            const auto offset=kind<2 ? 12*mesh.count+4*i+2*axis : 10*i+2*axis;
            v.uv[axis]=float(word<std::int16_t>(data+offset))/16.f;
        }
    }
}

struct Cell {
    std::int32_t left{},top{},right{},bottom{};
    bool operator==(const Cell &) const = default;
};

inline std::optional<Cell> cell(const std::uint8_t *row) noexcept {
    const Cell value{word<std::uint16_t>(row+2),word<std::uint16_t>(row+4),
                     word<std::uint16_t>(row+6),word<std::uint16_t>(row+8)};
    // Signed dimensions include both endpoints. Keep their order until
    // we have matched the writer's actual (possibly mirrored) UVs.
    const auto span=[](int first,int last){return last-first+(last<first ? -1 : 1);};
    // Type 50 also encodes a mirrored U starting at the last column
    // of a 256-texel page as a signed delta. Its recorded UV endpoints
    // are unchanged. Both diagonals still have to match in atlas_bounds.
    const auto width=word<std::int16_t>(row+10);
    const bool page_edge=value.left==0xff && value.right<value.left && width==value.right-value.left;
    if((!page_edge && width!=span(value.left,value.right)) ||
       word<std::int16_t>(row+12)!=span(value.top,value.bottom))return {};
    return value;
}

inline std::optional<std::array<std::int32_t,4>> atlas_bounds(
    const scene_source::WorldGeometry &geometry,const Cell &cell) {
    using T=scene_source::WorldTopology;
    const bool sprite=geometry.topology==T::rectangle;
    if((!sprite && geometry.topology!=T::strip) || geometry.count!=(sprite ? 2u : 4u))return {};
    // Certify the two diagonals, not a particular winding. Both must
    // span the author's exact endpoints, including descending UVs.
    const auto diagonal=[&](const auto &a,const auto &b) {
        const float u=cell.left,v=cell.top,end_u=cell.right+1,end_v=cell.bottom+1;
        return ((a[0]==u && b[0]==end_u) || (a[0]==end_u && b[0]==u)) &&
               ((a[1]==v && b[1]==end_v) || (a[1]==end_v && b[1]==v));
    };
    const auto first=geometry.vertex(0).uv;
    if(!diagonal(first,geometry.vertex(geometry.count-1).uv))return {};
    if(!sprite) {
        const auto second=geometry.vertex(1).uv;
        if(!diagonal(second,geometry.vertex(2).uv))return {};
        // A two-texel reversed axis collapses to a single UV in the writer.
        // Otherwise two identical diagonals would admit a folded strip.
        if(cell.left!=cell.right+1 && cell.top!=cell.bottom+1 &&
           (first[0]==second[0])==(first[1]==second[1]))return {};
    }
    // Address bounds are always ascending. Do not reverse the mesh.
    return std::array{std::min(cell.left,cell.right),std::min(cell.top,cell.bottom),
                      std::max(cell.left,cell.right),std::max(cell.top,cell.bottom)};
}

} // namespace ps2::at1_qmap_records
