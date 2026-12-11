#pragma once

#include "at1_scene_source.hpp"

namespace ps2::screen_source {
struct EffectGeometry;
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

struct EffectCameraSample {
    EffectSample geometry;
    std::optional<scene_source::Camera> camera;
};
} // namespace ps2::screen_source
