#pragma once

#include "effect_hse_projected.hpp"
#include "effect_trig.hpp"

namespace at1::effect_recipe {
namespace detail {
// Plain and wave sprites share the exact 256-texel scratch grid. Truncate
// the authored extents before applying the half-layout multiplier. The
// wave shader uses local coordinates, the plain shader uses the actor anchor.
inline bool append_surface(model::Group &group,const Draw &entry,bool half,bool mode5,
                           const Source &source,model::SurfaceId surface,model::Material::Coverage coverage) {
    const auto &a=entry.actor;
    const bool wave=entry.op==Op::wave;
    const bool horizontal=entry.axis==effect_wave::Axis::horizontal_bands;
    if (!std::isfinite(a.sx) || !std::isfinite(a.sy)) return false;
    std::uint32_t fcr{};
    const auto word=[](float x){return std::bit_cast<std::uint32_t>(x);};
    const auto integer=[](std::int32_t x){return fp::cvt_s_w(std::bit_cast<std::uint32_t>(x));};
    const auto trunc=[](std::uint32_t x){return std::bit_cast<std::int32_t>(fp::cvt_w_s(x));};
    const auto mul=[&](auto x,auto y){return fp::ee::mul(fcr,x,y);};
    const auto add=[&](auto x,auto y){return fp::ee::add(fcr,x,y);};
    const auto sub=[&](auto x,auto y){return fp::ee::sub(fcr,x,y);};
    constexpr int extent=256;
    const int w=trunc(mul(integer(extent),word(a.sx))), h=trunc(mul(integer(extent),word(a.sy)));
    if (wave && !mode5 && (horizontal ? h : w)<=0) return true;
    if (w<=0 || h<=0 || w>4096 || h>4096) return false;
    auto material=a.material.resolve();
    if (entry.op==Op::coverage) {
        // HIGHLIGHT2 reads the mask of the entire scratch, including RGB
        // history under a later transparent paint. Tint supplies opacity.
        if (a.material.blend!=1) return false;
        material=model::Material{{1,1,1,a.material.rgba[3]/128.f},
                                 model::Material::Blend::coverage_source_over_rgb};
    } else if ((!wave || mode5) && a.material.rgba[3]>128) return false;
    const auto transform=surface_source(source,a);
    if (!material || !transform) return false;
    const int width=half ? w*2 : w, height=half ? h*2 : h;
    const int x=(wave ? 0 : a.x)-width/2;
    const int anchor=wave ? 0 : a.y;
    const int y=half ? anchor-height/2 :
        trunc(add(integer(anchor-h/2-96),mul(integer(96),sub(word(1.f),word(a.sy)))));
    model::SurfaceDraw draw;
    draw.source=surface;
    draw.scissor=source.scissor;
    draw.material=*material;
    draw.material.coverage=coverage;
    auto &resident=draw.resident.emplace(model::SurfaceDraw::Source{});
    resident.transform=*transform;
    auto &instance=resident.transform;
    // 0x1799b0 maps selector 1 to 0. No plain wrapper rotates the surface.
    if (!wave || mode5) {
        instance.x={x+width/2.f,width/2.f,0,float(a.z)};
        instance.y={y+height/2.f,0,height/2.f,0};
    } else instance.x[3]=float(a.z);
    if (wave) {
        const int half_period=trunc(mul(integer(entry.half_period),word(horizontal ? a.sy : a.sx)));
        if (half_period<=0) return false;
        const int amplitude=trunc(mul(integer(entry.amplitude),word(horizontal ? a.sx : a.sy)));
        constexpr auto pi=3.141592025756836f, degrees=0.017453288659453392f;
        const auto phase=mul(integer(entry.phase),word(degrees));
        const auto step=fp::ee::div(fcr,word(pi),integer(half_period));
        draw.wave=model::SurfaceDraw::Wave{entry.axis,entry.phase,entry.half_period,
            entry.amplitude,a.x,a.y,a.z,a.sx,a.sy,true};
        resident.box={float(x),float(y),float(width),float(height)};
        resident.wave={std::bit_cast<float>(phase),std::bit_cast<float>(step),float(amplitude),
                       float(horizontal ? height : width)};
        resident.horizontal=horizontal;
    }
    group.passes.emplace_back(std::move(draw));
    return true;
}

inline bool append_hse(model::Group &group,const Actor &actor,const Source &source,model::SurfaceId target,
                       model::Material::Coverage coverage) {
    if (actor.animation<0) return true;
    auto material=actor.material.resolve();
    const bool replacing=coverage==model::Material::Coverage::nonzero_color_or_alpha;
    if (actor.cel<0 || (replacing && actor.material.alpha_test) || !material || !source.pose || !source.image)
        return false;
    auto pose=source.pose(source.resources,actor);
    if (!pose) return false;
    // Coverage composition is equivalent to the cleared CT16 surface only
    // when every painted texel is opaque. Faded parts can quantize to clear
    // in CT16 even while a native RGBA surface retains fractional coverage.
    if (replacing && std::ranges::any_of(pose->parts,
        [](const auto &part){ return ((part.flags&1023)>>3)!=0; })) return false;
    const auto origin=bit(actor.flags,4) ? hse_geometry::Origin{actor.x,actor.y} :
        hse_geometry::origin_2d(actor.x,actor.y,{1728*16,1824*16});
    const hse_geometry::Transform transform{origin,actor.sx,actor.sy,actor.rotation,
        bit(actor.flags,1),bit(actor.flags,2)};
    for (const auto &part:pose->parts)
        if (!retain_image(group,source,part.image)) return false;
    if (replacing) material->blend=model::Material::Blend::source_over_replace_alpha;
    group.passes.emplace_back(model::HseDraw{target,std::move(pose),
        transform,
        actor.z,*material,actor.color_mask,{}});
    return true;
}

} // namespace detail

inline std::optional<model::Group> compile(const Plan &steps, Author author, bool half, Source &source) {
    if (!source.scene_output || !source.scene.width || !source.scene.height) return {};
    using Coverage=model::Material::Coverage;
    const auto coverage=author==Author::plain || author==Author::layered ?
        Coverage::nonzero_color_or_alpha : Coverage::alpha;
    model::Group group;
    group.surfaces.push_back({source.scene});
    model::SurfaceId surface{};
    for (const auto &step:steps) {
        if (step.op==Op::paint) {
            surface=static_cast<model::SurfaceId>(group.surfaces.size());
            group.surfaces.push_back({{1920*16,1920*16,256,256}});
            group.passes.emplace_back(model::Clear{surface,{}});
            if (!detail::append_hse(group,step.actor,source,surface,coverage)) return {};
        } else if (step.op==Op::direct) {
            const bool inherited=step.actor.motion_layer==layer_id(LayerPhase::plain_middle);
            if (!detail::append_projected_hse(group,step.actor,source,
                    inherited ? source.inherited_scissor : source.scissor,effect_trig::source)) return {};
        } else if (!surface || !detail::append_surface(group,step,half,author==Author::mode5,
                                                       source,surface,coverage)) return {};
    }
    return group;
}

} // namespace at1::effect_recipe
