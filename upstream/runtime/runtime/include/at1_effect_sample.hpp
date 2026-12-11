#pragma once

#include "at1_scene_source.hpp"
#include <bit>

namespace ps2::screen_source {
struct EffectGeometry;
struct EffectSegment;
// Completed source values, captured before the author would have written a
// transport envelope. Positions and fixed UVs retain the source's 12.4 units;
// texture resources have native identities independent of their source words.
struct Vertex {
    std::uint32_t x{},y{},z{},rgba{};
    std::uint32_t u{},v{};
    float s{},t{},q=1.f;
    std::uint8_t fog{};
    bool operator==(const Vertex &) const = default;
};

struct EffectSample {
    std::array<Vertex,4> vertices{};
    unsigned count{};
    bool operator==(const EffectSample &other) const noexcept {
        if(count!=other.count)return false;
        for(unsigned i=0;i<count;++i) {
            const auto &a=vertices[i],&b=other.vertices[i];
            if(a.x!=b.x || a.y!=b.y || a.z!=b.z || a.rgba!=b.rgba || a.u!=b.u || a.v!=b.v ||
               a.s!=b.s || a.t!=b.t || a.q!=b.q || a.fog!=b.fog)return false;
        }
        return true;
    }
};

// The GPU upload key also distinguishes float bit patterns (including -0).
// Do not compare padding in the source vertex representation.
inline bool same_effect_upload(const EffectSample &a,const EffectSample &b) noexcept {
    if(a.count!=b.count)return false;
    for(unsigned i=0;i<a.count;++i) {
        const auto &x=a.vertices[i],&y=b.vertices[i];
        if(x.x!=y.x || x.y!=y.y || x.z!=y.z || x.rgba!=y.rgba ||
           x.u!=y.u || x.v!=y.v || x.fog!=y.fog ||
           std::bit_cast<std::uint32_t>(x.s)!=std::bit_cast<std::uint32_t>(y.s) ||
           std::bit_cast<std::uint32_t>(x.t)!=std::bit_cast<std::uint32_t>(y.t) ||
           std::bit_cast<std::uint32_t>(x.q)!=std::bit_cast<std::uint32_t>(y.q))return false;
    }
    return true;
}

struct EffectInterval {
    std::shared_ptr<const EffectSegment> segment;
    float phase{};
};

struct EffectCameraSample {
    EffectSample geometry;
    std::optional<scene_source::Camera> camera;
    EffectInterval interval;
};
} // namespace ps2::screen_source
