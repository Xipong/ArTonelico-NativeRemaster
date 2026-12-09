#pragma once

#include "at1_scene_source.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>
#include <span>

namespace ps2::renderer::gpu::hw {

struct WorldMeshTraits {
    bool unit_w=true;
    std::uint32_t arity=3;
    std::uint32_t source_count{},rigid_triangles{};
    bool remapped_triangles{};
    bool rectangle_pair{};
    bool uniform_rgba=true;
    bool finite_depth_positions=true;
    bool byte_fog=true;
    unsigned alpha_min=255,alpha_max=0;
    float model_alpha_min=std::numeric_limits<float>::max();
    float model_alpha_max=std::numeric_limits<float>::lowest();
    std::array<scene_source::Vector,2> bounds{};
    bool operator==(const WorldMeshTraits &) const = default;
};

// Emitted source indices depend only on topology. A longer stream extends
// exactly the same prefix, independent of normals, poses or vertex data.
enum class WorldIndexPattern : unsigned { triangles, strip, fan, quad };

constexpr WorldIndexPattern world_index_pattern(scene_source::WorldTopology topology) {
    using Topology=scene_source::WorldTopology;
    switch (topology) {
    case Topology::triangles: return WorldIndexPattern::triangles;
    case Topology::strip: return WorldIndexPattern::strip;
    case Topology::fan: return WorldIndexPattern::fan;
    default: return WorldIndexPattern::quad;
    }
}

constexpr std::uint32_t world_source_index(WorldIndexPattern pattern,unsigned vertex) {
    constexpr std::array quad{0u,1u,2u,1u,3u,2u};
    switch (pattern) {
    case WorldIndexPattern::triangles: return vertex;
    case WorldIndexPattern::strip: return vertex/3+vertex%3;
    case WorldIndexPattern::fan: return vertex%3 ? vertex/3+vertex%3 : 0;
    default: return quad[vertex%6];
    }
}

// The first raster or UV reader packs the immutable geometry straight into
// its resident page reservation. Later consumers share that mesh.
class WorldMeshPack {
    using Topology=scene_source::WorldTopology;
    unsigned metadata_words_,primitive_count_;
    std::vector<std::uint32_t> compact_ordinals_;

public:
    const scene_source::WorldGeometry &geometry;
    WorldMeshTraits traits;

    explicit WorldMeshPack(const scene_source::WorldGeometry &source)
        :geometry(source) {
        assert(scene_source::valid_lease(geometry));
        const auto topology=geometry.topology;
        switch(topology) {
        case Topology::points: primitive_count_=geometry.count;break;
        case Topology::rectangle: case Topology::lines: primitive_count_=geometry.count/2;break;
        case Topology::line_strip: primitive_count_=geometry.count-1;break;
        case Topology::triangles: primitive_count_=geometry.count/3;break;
        default: primitive_count_=geometry.count-2;break;
        }
        if(topology==Topology::points || topology==Topology::rectangle ||
           topology==Topology::lines || topology==Topology::line_strip) traits.arity=6;
        traits.source_count=std::max(3u,source.count+source.guard_count);
        metadata_words_=traits.source_count*18u;
        if (traits.arity==3) {
            // Lists, strips and fans derive every source index from the ordinal.
            // Keep a map only when coincident rigid XYZ remove a primitive.
            const unsigned step=topology==Topology::triangles ? 3u : 1u;
            const auto identical=[&](unsigned a,unsigned b) {
                const auto first=source.vertex(a).local,second=source.vertex(b).local;
                return std::memcmp(first.data(),second.data(),3*sizeof(float))==0;
            };
            for(unsigned ordinal=0;ordinal<primitive_count_;++ordinal) {
                const auto base=ordinal*step;
                const auto a=topology==Topology::fan ? 0u : base;
                const auto b=base+1,c=base+2;
                if (identical(a,b) || identical(a,c) || identical(b,c)) continue;
                if (ordinal!=traits.rigid_triangles) {
                    if (compact_ordinals_.empty()) {
                        compact_ordinals_.resize(traits.rigid_triangles);
                        std::iota(compact_ordinals_.begin(),compact_ordinals_.end(),0u);
                    }
                    compact_ordinals_.push_back(ordinal);
                }
                ++traits.rigid_triangles;
            }
            traits.remapped_triangles=!compact_ordinals_.empty();
        }
    }

    std::size_t size() const noexcept {
        // The next mesh begins with vec4 position, normal, color and UV arrays.
        return (metadata_words_+(traits.arity==3 ? compact_ordinals_.size() : 1u)+3u)&~std::size_t(3);
    }
    unsigned vertex_count() const noexcept {return traits.arity*primitive_count_;}

    std::vector<std::uint32_t> take_rigid_ordinals() && noexcept {
        return std::move(compact_ordinals_);
    }

    bool rectangle_pair() const {
        using Topology=scene_source::WorldTopology;
        const auto topology=geometry.topology;
        const bool list=topology==Topology::triangles && geometry.count==6;
        if (!list && !((topology==Topology::strip || topology==Topology::fan) && geometry.count==4))
            return false;
        const auto &low=traits.bounds[0],&high=traits.bounds[1];
        for (const auto &bound:traits.bounds)
            for (float value:bound) if (!(value>=-65536.f && value<=65536.f)) return false;
        if (!traits.unit_w || low[0]==high[0] || low[1]==high[1] || low[2]!=high[2]) return false;
        unsigned first{},second{};
        for (unsigned i=0;i<geometry.count;++i) {
            const auto &p=geometry.vertex(i).local;
            if (p[2]!=low[2] || p[3]!=1.f) return false;
            if ((p[0]!=low[0] && p[0]!=high[0]) || (p[1]!=low[1] && p[1]!=high[1])) return false;
            const unsigned bit=1u<<((p[0]==high[0]) | ((p[1]==high[1])<<1));
            if (i<3) first|=bit;
            if (list ? i>=3 : (i>=2 || i==(topology==Topology::strip ? 1u : 0u))) second|=bit;
        }
        // The only shared raster edge is the diagonal, in either winding.
        return (first|second)==15 && ((first&second)==9 || (first&second)==6);
    }

    void pack(std::span<std::uint32_t> words) {
        assert(words.size()==size());
        const auto local_count=traits.source_count;
        const auto count=geometry.count;
        const auto first=geometry.vertex(0);
        traits.bounds.fill(first.local);
        const auto write_vector=[&](unsigned at,const scene_source::Vector &value) {
            const auto bits=std::bit_cast<std::array<std::uint32_t,4>>(value);
            std::ranges::copy(bits,words.begin()+at);
        };
        for(unsigned i=0;i<count;++i) {
            const auto &vertex=geometry.vertex(i);
            traits.unit_w &= vertex.local[3]==1.f;
            const auto z_bits=std::bit_cast<std::uint32_t>(vertex.local[2]) & 0x7fffffffu;
            // Identity-model Z may flush a denormal while adding zero.
            traits.finite_depth_positions &= std::isfinite(vertex.local[0]) && std::isfinite(vertex.local[1]) &&
                z_bits<0x7f800000u && (z_bits==0 || z_bits>=0x00800000u);
            traits.byte_fog &= vertex.fog>=0.f && vertex.fog<=255.f;
            for(unsigned axis=0;axis<3;++axis) {
                traits.bounds[0][axis]=std::min(traits.bounds[0][axis],vertex.local[axis]);
                traits.bounds[1][axis]=std::max(traits.bounds[1][axis],vertex.local[axis]);
            }
            traits.uniform_rgba &= vertex.rgba==first.rgba;
            const auto alpha=vertex.rgba>>24;
            traits.alpha_min=std::min(traits.alpha_min,alpha);
            traits.alpha_max=std::max(traits.alpha_max,alpha);
            traits.model_alpha_min=std::min(traits.model_alpha_min,vertex.extra[3]);
            traits.model_alpha_max=std::max(traits.model_alpha_max,vertex.extra[3]);
            write_vector(i*4,vertex.local);
            write_vector((local_count+i)*4,vertex.normal);
            write_vector((2*local_count+i)*4,vertex.extra);
            write_vector((3*local_count+i)*4,{vertex.uv[0],vertex.uv[1],vertex.q,vertex.uv_w});
            words[local_count*16+i]=vertex.rgba;
            words[local_count*17+i]=std::bit_cast<std::uint32_t>(vertex.fog);
        }
        traits.rectangle_pair=rectangle_pair();
        for(unsigned i=count;i<local_count;++i) {
            const auto guard=i-count;
            write_vector(i*4,guard<geometry.guard_count ? geometry.guard_position(guard) : scene_source::Vector{});
            write_vector((local_count+i)*4,{});
            write_vector((2*local_count+i)*4,{});
            write_vector((3*local_count+i)*4,{});
            words[local_count*16+i]=words[local_count*17+i]=0;
        }
        auto metadata=words.subspan(metadata_words_);
        if(traits.arity==3) {
            std::ranges::copy(compact_ordinals_,metadata.begin());
            metadata=metadata.subspan(compact_ordinals_.size());
        } else {
            // Program 4 can read clip history preceding a point, line or rectangle.
            metadata.front()=(count<<2)|geometry.guard_count;
            metadata=metadata.subspan(1);
        }
        std::ranges::fill(metadata,0u);
    }
};

// Skinning is the only GPU consumer of the sequential normal recurrence.
// Pack its companion only when a skinned model actually needs it. Align the
// residual column so each weight vector is one storage-buffer fetch.
class WorldSkinPrefixPack {
    std::span<const scene_source::WorldNormalPrefix> rows_;
    unsigned source_count_,residual_words_;
public:
    WorldSkinPrefixPack(const scene_source::WorldGeometry &source,unsigned source_count)
        :rows_(source.normal_rows()),source_count_(source_count),residual_words_((source_count+3u)&~3u) {
        if(std::ranges::all_of(rows_,[](const auto &row){return row.identity();}))rows_={};
    }
    std::size_t size() const noexcept {return rows_.empty() ? 0u : residual_words_+4u*source_count_;}

    void pack(std::span<std::uint32_t> words) const noexcept {
        assert(!rows_.empty() && words.size()==size());
        for(unsigned i=0;i<rows_.size();++i) {
            words[i]=std::bit_cast<std::uint32_t>(rows_[i].residual);
            const auto blend=std::bit_cast<std::array<std::uint32_t,4>>(rows_[i].blend);
            std::ranges::copy(blend,words.begin()+residual_words_+4u*i);
        }
        std::ranges::fill(words.first(residual_words_).subspan(rows_.size()),0u);
        std::ranges::fill(words.subspan(residual_words_+4u*rows_.size()),0u);
    }
};

} // namespace ps2::renderer::gpu::hw
