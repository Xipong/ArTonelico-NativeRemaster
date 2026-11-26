#pragma once

#include "effect_surface_recipe.hpp"

namespace at1::effect_recipe {

// Retail mode 37 owns one scratch generation. It first paints the actor,
// then overlays a scrolling image only where that paint set destination
// alpha, and finally projects the result. The original setup/update owners
// choose image 817..819 and advance the two offsets; this author only reads
// their values and never advances them again.
struct OffsetInput : WaveInput {
    std::uint32_t image{};
    std::int32_t u{},v{};
};
inline std::optional<OffsetInput> read_offset(std::span<const std::uint8_t> effect,
                                             std::span<const std::uint8_t> actor) noexcept {
    const auto common=detail::read_wave(effect,actor,37,false);
    if (!common) return {};
    return OffsetInput{*common,detail::le<std::uint32_t>(effect,88),
        detail::le<std::int32_t>(effect,92),detail::le<std::int32_t>(effect,96)};
}

struct OffsetRecipe {
    std::optional<Actor> paint;
    WaveRecipe::SurfaceLayout layout{};
    bool dispatcher_bracket{};
};
inline std::optional<OffsetRecipe> plan_offset(const OffsetInput &in,bool /*scene_output*/) {
    if (in.mode!=37 || !detail::bit(in.flags,8)) return {};
    OffsetRecipe out;
    const bool half=detail::bit(in.flags,9);
    out.layout=half ? WaveRecipe::SurfaceLayout::half_scale : WaveRecipe::SurfaceLayout::full;
    out.dispatcher_bracket=detail::bit(in.flags,14);
    // Unlike plain-middle, this author does not test flags[10] and never
    // takes the alpha-128 direct-HSE shortcut.
    if (in.actor.material.rgba[3]) out.paint=detail::surface_paint(in.actor,half);
    return out;
}

inline std::optional<model::Group> compile_offset(const OffsetInput &in,const Source &source,
                                                 ProjectionBatch *replay=nullptr) {
    const auto plan=plan_offset(in,source.scene_output);
    if (!plan || !source.scene_output || !source.scene.width || !source.scene.height) return {};
    model::Group group;
    group.surfaces.push_back({source.scene,source.scene_encoding});
    if (replay) {
        *replay={};
        if (source.projection) replay->matrix=*source.projection;
    }
    if (!plan->paint) return group;
    // The executable's descriptor registry has 0x1055 rows. Do not truncate
    // its signed input to the 16-bit native image handle or accept a missing
    // overlay after already painting the actor.
    if (in.image>=0x1055 || !source.image) return {};
    const auto image=source.image(source.resources,static_cast<std::uint16_t>(in.image));
    if (!image || image->indices.size()!=hse_source::IndexedImage::width*hse_source::IndexedImage::height)
        return {};
    constexpr model::SurfaceId scratch=1;
    group.surfaces.push_back({{1920*16,1920*16,256,256},model::Surface::Encoding::rgb5a1});
    group.passes.emplace_back(model::Clear{scratch,{}});
    if (!detail::append_hse(group,*plan->paint,source,scratch)) return {};
    const bool linear=source.linear || plan->dispatcher_bracket;
    for (auto &image:group.images) {
        image.precision=model::Image::Precision::rgb5;
        image.linear=linear;
        image.sampling=model::Image::Sampling::straight_coverage;
        image.address=model::Image::Address::repeat;
    }
    for (auto &pass:group.passes) if (auto *paint=std::get_if<model::HseDraw>(&pass))
        paint->material.depth_compare=model::Material::DepthCompare::always;

    // Image handles are local to a graph. Retain separate source roles if
    // the selected overlay image is also used by an HSE part.
    auto ordinal=static_cast<std::uint16_t>(in.image);
    if (std::ranges::find(group.images,ordinal,&model::Image::ordinal)!=group.images.end()) {
        ordinal=65535;
        while (std::ranges::find(group.images,ordinal,&model::Image::ordinal)!=group.images.end()) {
            if (!ordinal) return {};
            --ordinal;
        }
    }
    model::Image overlay{ordinal,image};
    overlay.linear=linear;
    overlay.sampling=model::Image::Sampling::straight_coverage;
    overlay.address=model::Image::Address::repeat;
    overlay.precision=model::Image::Precision::rgb5;
    group.images.push_back(std::move(overlay));
    // The source writes two 14-bit fixed-point UV endpoints. Preserve each
    // endpoint independently: folding the initial offset modulo the image
    // size would change interpolation when the second endpoint wraps.
    const auto uv=[](std::int32_t offset,std::uint32_t extent) {
        return static_cast<std::int32_t>(((std::bit_cast<std::uint32_t>(offset)+extent)*16u+8u)&0x3fffu);
    };
    const auto u=uv(in.u,0),v=uv(in.v,0),u1=uv(in.u,256),v1=uv(in.v,256);
    const auto z=std::bit_cast<std::int32_t>(std::bit_cast<std::uint32_t>(in.actor.z)-10u);
    constexpr auto lo=1920*16,hi=2176*16;
    model::ImageQuad mask;
    mask.target=scratch; mask.image=ordinal;
    mask.vertices={{{lo,lo,z,u,v},{hi,lo,z,u1,v},{lo,hi,z,u,v1},{hi,hi,z,u1,v1}}};
    mask.material.blend=model::Material::Blend::source_over_replace_alpha;
    mask.material.destination_alpha=model::Material::DestinationAlpha::one;
    mask.material.depth_compare=model::Material::DepthCompare::always;
    group.passes.emplace_back(std::move(mask));
    auto draw=detail::special_surface(in.actor,
        plan->layout==WaveRecipe::SurfaceLayout::half_scale,source,scratch);
    if (!draw) return {};
    draw->linear=linear;
    draw->address=model::Image::Address::repeat;
    draw->material.blend=in.actor.material.blend==3 ?
        model::Material::Blend::additive_replace_alpha : model::Material::Blend::source_over_replace_alpha;
    group.passes.emplace_back(*draw);
    return group;
}

} // namespace at1::effect_recipe
