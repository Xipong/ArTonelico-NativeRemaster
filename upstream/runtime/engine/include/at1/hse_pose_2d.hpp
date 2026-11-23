#pragma once

#include "effect_author.hpp"
#include <algorithm>

namespace at1::hse_pose_2d {
namespace model = effect_author;
using Blend = model::Material::Blend;

// Supplied by the ordered scene owner, not inferred from HSE or GIF. These
// are already resolved for a scene target with compatible GS depth, alpha
// test (discard on failure), color writes and atlas sampling. nullopt scissor
// means known full target, never "unknown". This is not a render admission.
struct Scene {
    model::ClipTransform chart;
    std::optional<model::Scissor> scissor;
    std::uint32_t depth_max{};
    std::uint64_t draw_order{}; // insertion slot in the scene, not a Z-sort key
    std::optional<Blend> inherited_blend;
    model::Material::AlphaTest alpha_test;
    hse_source::Opacity opacity{}; // selected source palette policy (native UNORM8)
    bool depth_write{}, linear{};
};

struct Placement {
    hse_geometry::Transform transform;
    std::int32_t z{}; // converted writer Z, not the actor's original layer field
    std::array<std::uint8_t,4> rgba{};
    Blend blend{};
};

inline bool valid_scene(const Scene &scene) noexcept {
    const auto &s=scene.scissor;
    return scene.chart.width && scene.chart.height && scene.chart.width<=2048 && scene.chart.height<=2048 &&
        scene.depth_max && scene.alpha_test.compare<=model::Material::AlphaCompare::not_equal &&
        (!s || (s->left>=0 && s->top>=0 && s->right<=2047 && s->bottom<=2047 &&
                s->left<=s->right && s->top<=s->bottom));
}

constexpr std::uint8_t part_alpha(std::uint8_t alpha, std::uint32_t part_flags) noexcept {
    // Both original writers multiply by 128 minus the part's quantized fade.
    return static_cast<std::uint8_t>(unsigned(alpha)*(128-((part_flags&1023)>>3))/128);
}

inline bool valid_placement(const Scene &scene, const Placement &p) noexcept {
    return p.z>=0 && std::uint32_t(p.z)<=std::min(scene.depth_max, 0xffffffu) &&
        (p.blend==Blend::source_over || p.blend==Blend::additive);
}

// One main-scene image quad per authored part. The texture belongs to a
// decoded source lease, not a texel readback or copied guest packet. No
// sort, projection, clipping of source vertices or animation advancement.
// Keeping the original material inputs here does not establish GS integer
// fragment equivalence (including fog, filtering and alpha rounding).
inline std::optional<model::Group> assemble(const hse_source::Pose &pose, const Scene &scene,
        const Placement &placement, std::vector<model::Image> images, hse_geometry::Trig trig = {}) {
    if (!valid_scene(scene) || !valid_placement(scene,placement) || pose.parts.empty() ||
        pose.parts.size()>127 || images.empty() || images.size()>32) return {};
    std::vector<hse_geometry::Quad> quads(pose.parts.size());
    if (!hse_geometry::build(pose,placement.transform,quads,trig)) return {};
    for (const auto &img:images) {
        const auto *decoded=std::get_if<model::Image::Indexed>(&img.pixels);
        if (!decoded || !*decoded || (*decoded)->indices.size()!=hse_source::IndexedImage::width*hse_source::IndexedImage::height ||
            img.linear!=scene.linear || img.sampling!=model::Image::Sampling::premultiplied ||
            std::ranges::count(images,img.ordinal,&model::Image::ordinal)!=1) return {};
    }
    model::Group group{{{scene.chart}},std::move(images),{}};
    group.passes.reserve(quads.size());
    for (std::size_t i=0;i<quads.size();++i) {
        const auto &q=quads[i];
        if (std::ranges::find(group.images,q.image,&model::Image::ordinal)==group.images.end()) return {};
        auto rgba=placement.rgba;
        rgba[3]=part_alpha(rgba[3],pose.parts[i].flags);
        auto material=model::Material::from_alpha128_tint(rgba,placement.blend);
        material.alpha=scene.alpha_test;
        material.depth_write=scene.depth_write;
        if (!material.valid()) return {}; // no silent clamp of authored alpha
        model::ImageQuad draw{0,q.image,{},material,scene.scissor};
        for (unsigned j=0;j<4;++j) {
            const auto &v=q.vertices[j];
            if (v.x16<0 || v.x16>65535 || v.y16<0 || v.y16>65535) return {}; // avoid GS coordinate wrap
            draw.vertices[j]={v.x16,v.y16,placement.z,v.u16,v.v16};
        }
        group.passes.emplace_back(draw);
    }
    return group;
}
} // namespace at1::hse_pose_2d
