#pragma once

#include "effect_recipe.hpp"
#include "effect_hse_projected.hpp"
#include "effect_trig.hpp"

namespace at1::effect_recipe {

// These are source author families, not switches in the renderer. The direct
// dispatcher passes selector 1, which 0x1799b0 changes to selector 0 before
// choosing either direct HSE or the ordinary surface sprite. Consequently its
// phase argument does not rotate the surface. 0x17e110 likewise authors a zero
// selector for every outer layer; its phase array is not a rotated draw.
struct PlainInput : WaveInput {
    std::int32_t rotation_phase{};
};
struct LayeredInput : PlainInput {
    std::array<std::uint8_t,3> rgb{};
    std::int32_t stage{};
    // The surface selector tests the whole word at +40, while actor+131
    // receives its low byte. Do not silently treat the two as one field.
    std::uint32_t blend_word{};
};

inline std::optional<PlainInput> read_plain(std::span<const std::uint8_t> effect,
                                          std::span<const std::uint8_t> actor) noexcept {
    if (effect.size()<264) return {};
    const auto mode=detail::le<std::uint32_t>(effect,20);
    if (!plain_mode(mode)) return {};
    const auto common=detail::read_wave(effect,actor,mode,false);
    if (!common) return {};
    return PlainInput{*common,detail::le<std::int32_t>(effect,36)};
}
inline std::optional<LayeredInput> read_layered(std::span<const std::uint8_t> effect,
                                               std::span<const std::uint8_t> actor) noexcept {
    if (effect.size()<264) return {};
    const auto mode=detail::le<std::uint32_t>(effect,20), subtype=detail::le<std::uint32_t>(effect,24);
    if (!layered_mode(mode,subtype)) return {};
    const auto common=detail::read_wave(effect,actor,mode);
    if (!common) return {};
    return LayeredInput{{*common,detail::le<std::int32_t>(effect,36)},
        {effect[184],effect[185],effect[186]},detail::le<std::int32_t>(effect,28),
        detail::le<std::uint32_t>(effect,40)};
}

struct PlainDraw {
    Actor actor;
    std::int32_t phase{}; // nonzero only for an explicitly rotated source author
    bool texa_alpha{}; // wrapper replaces texture alpha, not an ordinary tint
    bool direct_hse{}; // source did not consume the intermediate surface
};
struct PlainGeneration {
    std::optional<Actor> paint;
    std::vector<PlainDraw> draws;
};
struct PlainRecipe {
    PlainGeneration leading,middle,trailing;
    WaveRecipe::SurfaceLayout layout{};
    // Describes original writes only. The recipe never modifies guest memory;
    // the retained source owner still performs them at their original PCs.
    std::optional<std::uint8_t> publish_middle_alpha;
    std::optional<std::uint8_t> force_live_alpha;
    bool dispatcher_bracket{};
};
using LayeredRecipe = PlainRecipe;

namespace detail {
inline Actor surface_paint(Actor actor,bool half) noexcept {
    actor.x=320;
    actor.y=half ? 224 : 320;
    actor.sx=actor.sy=half ? .5f : 1.f;
    actor.material.rgba={128,128,128,128};
    actor.material.blend=1;
    return actor;
}
inline void plain_middle(PlainGeneration &gen,Actor actor,bool half) {
    if (!actor.material.rgba[3]) return;
    const bool direct=actor.material.rgba[3]==128;
    if (!direct) gen.paint=surface_paint(actor,half);
    gen.draws.push_back({actor,0,false,direct});
}
}

inline std::optional<PlainRecipe> plan_plain(const PlainInput &in,bool /*scene_output*/) {
    using detail::bit;
    if (!plain_mode(in.mode) || !bit(in.flags,8)) return {};
    PlainRecipe out;
    const bool half=bit(in.flags,9);
    out.layout=half ? WaveRecipe::SurfaceLayout::half_scale : WaveRecipe::SurfaceLayout::full;
    out.dispatcher_bracket=bit(in.flags,14);
    auto actor=in.actor;
    if (in.mode!=0 && bit(in.flags,13)) {
        actor.material.rgba[3]=128;
        out.force_live_alpha=128;
    }
    if (!bit(in.flags,10)) return out;
    detail::plain_middle(out.middle,actor,half);
    // Only mode 0 publishes the actor alpha here (0x17f190). Modes 6/7
    // return directly to the common dispatcher epilogue at 0x17f214.
    if (in.mode==0) out.publish_middle_alpha=actor.material.rgba[3];
    return out;
}

inline std::optional<LayeredRecipe> plan_layered(const LayeredInput &in,bool /*scene_output*/) {
    using detail::bit;
    if (!layered_mode(in.mode,in.subtype) || !bit(in.flags,8) ||
        in.count>static_cast<int>(mode17_slots)) return {};
    LayeredRecipe out;
    const bool half=bit(in.flags,9);
    out.layout=half ? WaveRecipe::SurfaceLayout::half_scale : WaveRecipe::SurfaceLayout::full;
    out.dispatcher_bracket=bit(in.flags,14);
    const auto wrapper=[&](PlainGeneration &gen,bool trailing) {
        if (bit(in.flags,12) || in.count<=0) return;
        for (int i=0;i<in.count;++i) {
            const auto &layer=in.layers[i];
            if ((in.subtype==15 || in.subtype==16) && layer.phase<0) continue;
            auto actor=in.actor;
            actor.material.blend=in.blend;
            actor.material.rgba={in.rgb[0],in.rgb[1],in.rgb[2],
                static_cast<std::uint8_t>(trailing ? layer.alpha>>1 : layer.alpha)};
            actor.sx=detail::scaled(actor.sx,layer.sx);
            actor.sy=detail::scaled(actor.sy,layer.sy);
            actor.cel=static_cast<std::int16_t>(std::max(int(actor.cel)-i,0));
            // The wrapper always clears/paints its first retained actor,
            // before checking individual alphas. Filtering changes that owner.
            if (!gen.paint) gen.paint=detail::surface_paint(actor,half);
            if (!actor.material.rgba[3]) continue;
            const bool texa=in.blend_word!=3;
            gen.draws.push_back({actor,0,texa,!texa && actor.material.rgba[3]==128});
        }
    };
    wrapper(out.leading,false);
    if (bit(in.flags,10)) {
        auto actor=in.actor;
        if (bit(in.flags,11) && (in.subtype==13 || in.subtype==14)) {
            const auto prior=std::bit_cast<std::int32_t>(std::bit_cast<std::uint32_t>(in.stage)-1u);
            actor.material.rgba[3]=static_cast<std::uint8_t>(prior/2+128);
        } else if (bit(in.flags,11) && (in.subtype==15 || in.subtype==16)) {
            const auto stage=std::bit_cast<std::uint32_t>(in.stage);
            const auto alpha=std::bit_cast<std::int32_t>(in.stage<64 ? stage+128u : 256u-stage);
            actor.material.rgba[3]=static_cast<std::uint8_t>(std::max(alpha,128));
        }
        // 0x17e3cc is branch-likely: its alpha store executes only when
        // flags[11] is set. flags[13] then overrides either alpha value.
        if (bit(in.flags,13)) actor.material.rgba[3]=128;
        detail::plain_middle(out.middle,actor,half);
        out.publish_middle_alpha=actor.material.rgba[3];
    }
    wrapper(out.trailing,true);
    return out;
}

namespace detail {
// Common source-precision composer for 0x17b454 and 0x17b6cc. Pixel extents
// truncate before half-layout scaling, and rotation projects four count=1
// calls in strip order. The scene matrix is captured at the source boundary.
inline std::optional<model::SurfaceDraw> projected_plain(const PlainDraw &entry,bool half,
        const Source &source,model::SurfaceId surface) {
    const auto &a=entry.actor;
    if (entry.direct_hse || (entry.texa_alpha && a.material.blend!=1) ||
        (!entry.texa_alpha && a.material.rgba[3]>128) ||
        !std::isfinite(a.sx) || !std::isfinite(a.sy)) return {};
    auto material=a.material.resolve();
    if (entry.texa_alpha) {
        // 0x17abd8 selects HIGHLIGHT2 and replaces vertex RGBA with
        // (128,128,128,255). RGB therefore saturates to white; the source
        // alpha byte is supplied by the scratch coverage, not vertex tint.
        material=model::Material{{1,1,1,a.material.rgba[3]/128.f},
            model::Material::Blend::coverage_source_over_rgb};
    } else if (material) {
        material->blend=material->blend==model::Material::Blend::additive ?
            model::Material::Blend::additive_replace_alpha : model::Material::Blend::source_over_replace_alpha;
    }
    auto projector=effect_projection::Projector::prepare({a.flags,source.projection});
    if (!material || !projector) return {};
    // The source scratch keeps earlier RGB while every part replaces alpha.
    // Both MODULATE and HIGHLIGHT2 therefore sample its nonzero color/alpha
    // coverage; alpha alone loses colored history under transparent parts.
    material->coverage=model::Material::Coverage::nonzero_color_or_alpha;
    std::uint32_t fcr{};
    const auto word=[](float value){return std::bit_cast<std::uint32_t>(value);};
    const auto integer=[](std::int32_t value){return fp::cvt_s_w(std::bit_cast<std::uint32_t>(value));};
    const auto trunc=[](std::uint32_t value){return std::bit_cast<std::int32_t>(fp::cvt_w_s(value));};
    const auto mul=[&](auto x,auto y){return fp::ee::mul(fcr,x,y);};
    const auto add=[&](auto x,auto y){return fp::ee::add(fcr,x,y);};
    const auto sub=[&](auto x,auto y){return fp::ee::sub(fcr,x,y);};
    constexpr int extent=256;
    const int w=trunc(mul(integer(extent),word(a.sx))),h=trunc(mul(integer(extent),word(a.sy)));
    if (w<=0 || h<=0 || w>4096 || h>4096) return {};
    const int width=half ? w*2 : w,height=half ? h*2 : h;
    const int x=a.x-width/2;
    const int y=half ? a.y-height/2 :
        trunc(add(integer(a.y-h/2-96),mul(integer(96),sub(word(1.f),word(a.sy)))));
    model::SurfaceDraw draw;
    draw.source=surface;
    draw.scissor=source.scissor;
    draw.material=*material;
    draw.linear=source.linear;
    draw.address=model::Image::Address::repeat;
    // The source adds 360 in a 32-bit register before signed remainder.
    const auto phase=std::bit_cast<std::int32_t>(std::bit_cast<std::uint32_t>(entry.phase)+360u)%360;
    if (!phase) {
        const auto projected=projector->project({{{x,y,a.z},{x+width,y+height,a.z}}});
        if (!projected) return {};
        const auto &p=projected->diagonal;
        draw.sprites.push_back({{{{p[0].x16,p[0].y16,p[0].z,8,8},
                                  {p[1].x16,p[1].y16,p[1].z,extent*16+8,extent*16+8}}},projected->culled});
        return draw;
    }
    constexpr float degrees=0.017453288659453392f;
    const float angle=std::bit_cast<float>(mul(integer(phase),word(degrees)));
    const auto sn=word(std::sin(angle)),cs=word(std::cos(angle));
    const auto cx=integer(x+width/2),cy=integer(y+height/2);
    const std::array<int,4> xs{-width/2,width/2,-width/2,width/2};
    const std::array<int,4> ys{-height/2,-height/2,height/2,height/2};
    std::array<effect_projection::Corner,4> corners;
    for (unsigned i=0;i<4;++i) {
        const auto lx=integer(xs[i]),ly=integer(ys[i]);
        const auto px=fp::ee::madd(fcr,add(cx,mul(lx,cs)),ly,sn);
        const auto py=fp::ee::madd(fcr,sub(cy,mul(lx,sn)),ly,cs);
        corners[i]={trunc(px),trunc(py),a.z};
    }
    const auto projected=projector->project_quad(corners);
    if (!projected) return {};
    model::SurfaceDraw::Quad quad{};
    quad.culled=projected->culled;
    for (unsigned i=0;i<4;++i) {
        const auto &p=projected->corners[i];
        quad.vertices[i]={p.x16,p.y16,p.z,(i&1) ? extent*16+8 : 8,(i&2) ? extent*16+8 : 8};
    }
    draw.quads.push_back(quad);
    return draw;
}

inline bool append_hse(model::Group &group,const Actor &actor,const Source &source,model::SurfaceId target) {
    if (actor.animation<0) return true;
    auto material=actor.material.resolve();
    if (actor.cel<0 || actor.material.alpha_test || !material || !source.pose || !source.image) return false;
    auto pose=source.pose(source.resources,actor);
    if (!pose) return false;
    const auto origin=bit(actor.flags,4) ? hse_geometry::Origin{actor.x,actor.y} :
        hse_geometry::origin_2d(actor.x,actor.y);
    const hse_geometry::Transform transform{origin,actor.sx,actor.sy,actor.rotation,
        bit(actor.flags,1),bit(actor.flags,2)};
    for (const auto &part:pose->parts) {
        if (std::ranges::find(group.images,part.image,&model::Image::ordinal)!=group.images.end()) continue;
        auto image=source.image(source.resources,part.image);
        if (!image || image->indices.size()!=hse_source::IndexedImage::width*hse_source::IndexedImage::height) return false;
        model::Image resource{part.image,std::move(image)};
        resource.linear=source.linear;
        resource.address=model::Image::Address::repeat;
        resource.sampling=model::Image::Sampling::straight_coverage;
        resource.precision=model::Image::Precision::rgb5;
        group.images.push_back(std::move(resource));
    }
    material->blend=model::Material::Blend::source_over_replace_alpha;
    material->depth_compare=model::Material::DepthCompare::always;
    group.passes.emplace_back(model::HseDraw{target,std::move(*pose),
        transform,
        actor.z,*material,actor.color_mask,{}});
    return true;
}

inline std::optional<model::Group> compile_plain_plan(const PlainRecipe &plan,const Source &source,
                                                      ProjectionBatch *replay) {
    if (!source.scene_output || !source.scene.width || !source.scene.height) return {};
    model::Group group;
    group.surfaces.push_back({source.scene,source.scene_encoding});
    auto cursor=source;
    cursor.linear=source.linear || plan.dispatcher_bracket;
    for (const auto *gen:{&plan.leading,&plan.middle,&plan.trailing}) {
        model::SurfaceId id{};
        if (gen->paint) {
            id=static_cast<model::SurfaceId>(group.surfaces.size());
            group.surfaces.push_back({{1920*16,1920*16,256,256},model::Surface::Encoding::rgb5a1});
            group.passes.emplace_back(model::Clear{id,{}});
            if (!append_hse(group,*gen->paint,cursor,id)) return {};
        }
        for (const auto &entry:gen->draws) {
            if (entry.direct_hse) {
                const auto scissor=gen==&plan.middle ? source.inherited_scissor : source.scissor;
                if (!append_projected_hse(group,entry.actor,cursor,scissor,effect_trig::source)) return {};
                continue;
            }
            if (!id) return {};
            auto draw=projected_plain(entry,plan.layout==WaveRecipe::SurfaceLayout::half_scale,cursor,id);
            if (!draw) return {};
            group.passes.emplace_back(std::move(*draw));
        }
    }
    if (replay) {
        *replay={};
        if (source.projection) replay->matrix=*source.projection;
    }
    return group;
}
}

inline std::optional<model::Group> compile_plain(const PlainInput &in,const Source &source,
                                                ProjectionBatch *replay=nullptr) {
    const auto plan=plan_plain(in,source.scene_output);
    return plan ? detail::compile_plain_plan(*plan,source,replay) : std::nullopt;
}
inline std::optional<model::Group> compile_layered(const LayeredInput &in,const Source &source,
                                                  ProjectionBatch *replay=nullptr) {
    const auto plan=plan_layered(in,source.scene_output);
    return plan ? detail::compile_plain_plan(*plan,source,replay) : std::nullopt;
}

} // namespace at1::effect_recipe
