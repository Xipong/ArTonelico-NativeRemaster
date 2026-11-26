#pragma once

#include "effect_recipe.hpp"

namespace at1::effect_recipe {

// Retail 2f0a3fe2, 0x17f1a0 -> 0x17ea7c. Both generations are authored
// before GIF emission. Mode 5 is not mode 17 with its band axis exchanged:
// its tints, phases, periods, scale factors and trailing consumers differ.
struct Mode5Input : WaveInput {
    std::array<std::uint8_t,3> rgb{};
};
inline std::optional<Mode5Input> read_mode5(std::span<const std::uint8_t> effect,
                                          std::span<const std::uint8_t> actor) noexcept {
    const auto common=detail::read_wave(effect,actor,5);
    if (!common) return {};
    return Mode5Input{*common,{effect[188],effect[189],effect[190]}};
}

struct VerticalWave {
    Actor actor;
    std::int32_t phase{}, half_period{}, amplitude{};
};
struct Mode5Generation {
    std::optional<Actor> paint;
    // Actor is the ordinary type-0 consumer. At alpha 128 the original
    // wrapper switches to direct HSE; compile_mode5 refuses that whole group
    // until its projected-HSE writer and camera ownership are qualified.
    std::vector<std::variant<VerticalWave,Actor>> draws;
};
struct Mode5Recipe {
    Mode5Generation leading, trailing;
    Mode17Recipe::SurfaceLayout layout{};
    std::optional<std::uint8_t> publish_middle_alpha;
    bool dispatcher_bracket{};
};

inline std::optional<Mode5Recipe> plan_mode5(const Mode5Input &in, bool /*scene_output*/) {
    using detail::bit;
    if (!bit(in.flags,8) || in.count>static_cast<int>(mode17_slots)) return {};
    Mode5Recipe out;
    const bool half=bit(in.flags,9), waves=!bit(in.flags,12) && in.count>0;
    out.layout=half ? Mode17Recipe::SurfaceLayout::half_scale : Mode17Recipe::SurfaceLayout::full;
    out.dispatcher_bracket=bit(in.flags,14);
    const auto paint=[&](Actor a) {
        a.x=320; a.y=half ? 224 : 320;
        a.sx=a.sy=half ? 0.5f : 1.f;
        a.material.rgba={128,128,128,128};
        a.material.blend=1;
        return a;
    };
    const auto y_offset=[](Actor &a,int delta) {
        a.y=std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(int(a.y)+delta));
    };
    const auto add=[&](Mode5Generation &gen,Actor a,auto draw) {
        // Even an entirely transparent group clears and paints its first
        // actor before the original wrapper tests individual alphas.
        if (!gen.paint) gen.paint=paint(a);
        if (a.material.rgba[3]) gen.draws.emplace_back(std::move(draw));
    };
    if (waves) for (int i=0;i<in.count;++i) {
        const auto &layer=in.layers[i];
        auto a=in.actor;
        a.material.blend=3;
        a.material.rgba={in.rgb[0],in.rgb[1],in.rgb[2],static_cast<std::uint8_t>(unsigned(layer.alpha)*2)};
        a.sx=detail::scaled(a.sx,layer.sx);
        a.sy=detail::scaled(detail::scaled(a.sy,layer.sy),0.98f);
        y_offset(a,-i-8);
        const auto phase=layer.phase/(half ? 32 : 20);
        add(out.leading,a,VerticalWave{a,i&1 ? 360-phase : phase,half ? 42 : 16,layer.amplitude});
    }
    if (waves) for (int i=0;i<in.count;++i) {
        const auto &layer=in.layers[i];
        auto a=in.actor;
        a.material.blend=3;
        a.material.rgba={255,255,255,layer.alpha};
        a.sx=detail::scaled(a.sx,layer.sx);
        a.sy=detail::scaled(detail::scaled(a.sy,layer.sy),0.94f);
        y_offset(a,-i-8);
        const auto phase=layer.phase/(half ? 28 : 18);
        add(out.trailing,a,VerticalWave{a,i&1 ? 360-phase : phase,half ? 32 : 16,layer.amplitude});
    }
    if (bit(in.flags,10)) {
        auto a=in.actor;
        // The low-byte publication precedes the force-opaque flag (0x17ef0c).
        out.publish_middle_alpha=a.material.rgba[3];
        if (bit(in.flags,13)) a.material.rgba[3]=128;
        add(out.trailing,a,a);
    }
    if (waves) {
        auto a=in.actor;
        a.material.blend=3;
        a.material.rgba[3]=in.layers[0].alpha;
        a.sx=detail::scaled(a.sx,in.layers[0].sx);
        a.sy=0.95f;
        y_offset(a,-4);
        add(out.trailing,a,a);
    }
    return out;
}

namespace detail {

inline std::optional<model::SurfaceDraw> mode5_draw(const Actor &a, const VerticalWave *wave, bool half,
        const Source &source, model::SurfaceId surface, ProjectionBatch *batch) {
    // Native materials currently cover alpha <= unity. Do not clamp a
    // doubled mode-5 alpha, or replace its alpha-128 direct HSE shortcut by
    // a sample from the temporary surface: either would change the picture.
    if (a.material.rgba[3]>128 || (!wave && a.material.rgba[3]==128) ||
        !std::isfinite(a.sx) || !std::isfinite(a.sy)) return {};
    const auto material=a.material.resolve();
    if (!material) return {};
    auto projector=effect_projection::Projector::prepare({a.flags,source.projection});
    if (!projector) return {};
    std::uint32_t fcr{};
    const auto word=[](float x){return std::bit_cast<std::uint32_t>(x);};
    const auto integer=[](std::int32_t x){return fp::cvt_s_w(std::bit_cast<std::uint32_t>(x));};
    const auto trunc=[](std::uint32_t x){return std::bit_cast<std::int32_t>(fp::cvt_w_s(x));};
    const auto mul=[&](auto x,auto y){return fp::ee::mul(fcr,x,y);};
    const auto add=[&](auto x,auto y){return fp::ee::add(fcr,x,y);};
    const auto sub=[&](auto x,auto y){return fp::ee::sub(fcr,x,y);};
    constexpr int extent=256;
    const int w=trunc(mul(integer(extent),word(a.sx))), h=trunc(mul(integer(extent),word(a.sy)));
    if (w<=0 || w>4096 || h<=0 || h>4096) return {};
    const int width=half ? w*2 : w, height=half ? h*2 : h;
    const int x0=(wave ? 0 : a.x)-width/2;
    const int y0=half ? (wave ? 0 : a.y)-height/2 :
        trunc(add(integer((wave ? 0 : a.y)-h/2-96),mul(integer(96),sub(word(1.f),word(a.sy)))));
    model::SurfaceDraw draw;
    draw.source=surface;
    draw.scissor=source.scissor;
    draw.material=*material;
    if (!wave) {
        const auto p=projector->project({{{x0,y0,a.z},{x0+width,y0+height,a.z}}});
        if (!p) return {};
        draw.sprites.push_back({{{{p->diagonal[0].x16,p->diagonal[0].y16,p->diagonal[0].z,8,8},
                                 {p->diagonal[1].x16,p->diagonal[1].y16,p->diagonal[1].z,extent*16+8,extent*16+8}}},p->culled});
        return draw;
    }
    const int half_period=trunc(mul(integer(wave->half_period),word(a.sx)));
    if (half_period<=0) return {};
    const int amplitude=trunc(mul(integer(wave->amplitude),word(a.sy)));
    constexpr auto pi=3.141592025756836f, degrees=0.017453288659453392f;
    const auto phase=mul(integer(wave->phase),word(degrees));
    const auto step=fp::ee::div(fcr,word(pi),integer(half_period));
    draw.wave=model::SurfaceDraw::Wave{effect_wave::Axis::vertical_bands,wave->phase,wave->half_period,
        wave->amplitude,a.x,a.y,a.z,a.sx,a.sy,true};
    draw.sprites.reserve(width);
    std::vector<effect_projection::StripState> *states=nullptr;
    constexpr std::size_t max_retained_strips=8192;
    if (batch && std::size_t(width)<=max_retained_strips-batch->retained_strips) {
        batch->retained_strips+=width;
        states=&batch->waves.emplace_back();
        states->reserve(width);
    }
    for (int i=0;i<width;++i) {
        auto angle=add(phase,mul(integer(i-extent/2),step));
        if (fp::key(angle)>=fp::key(word(pi))) angle=sub(angle,word(2*pi));
        else if (fp::key(angle)<fp::key(word(-pi))) angle=add(angle,word(2*pi));
        const auto offset=trunc(mul(integer(amplitude),word(std::sin(std::bit_cast<float>(angle)))));
        if (offset < -65536 || offset > 65536) return {};
        const auto p=projector->project({{{x0+i,y0+offset,a.z},{x0+i+1,y0+offset+height,a.z}}},
                                       states ? &states->emplace_back() : nullptr);
        if (!p) return {};
        const auto u16=i*extent/width*16+8;
        draw.sprites.push_back({{{{p->diagonal[0].x16,p->diagonal[0].y16,p->diagonal[0].z,u16,8},
                                 {p->diagonal[1].x16,p->diagonal[1].y16,p->diagonal[1].z,u16+16,extent*16+8}}},p->culled});
    }
    return draw;
}
}

inline std::optional<model::Group> compile_mode5(const Mode5Input &in, const Source &source,
                                                ProjectionBatch *replay=nullptr) {
    if (!source.scene_output || !source.scene.width || !source.scene.height) return {};
    const auto recipe=plan_mode5(in,source.scene_output);
    if (!recipe) return {};
    ProjectionBatch batch{};
    if (replay && source.projection) batch.matrix=*source.projection;
    model::Group result;
    result.surfaces.push_back({source.scene});
    for (const auto *gen:{&recipe->leading,&recipe->trailing}) {
        if (!gen->paint) continue;
        const auto id=static_cast<model::SurfaceId>(result.surfaces.size());
        result.surfaces.push_back({{1920*16,1920*16,256,256}});
        result.passes.emplace_back(model::Clear{id,{}});
        const auto &p=*gen->paint;
        if (p.animation>=0) {
            const auto material=p.material.resolve();
            if (p.cel<0 || !material || !source.pose || !source.image) return {};
            auto pose=source.pose(source.resources,p);
            if (!pose) return {};
            for (const auto &part:pose->parts) {
                if (std::ranges::find(result.images,part.image,&model::Image::ordinal)!=result.images.end()) continue;
                auto image=source.image(source.resources,part.image);
                if (!image || image->indices.size()!=hse_source::IndexedImage::width*hse_source::IndexedImage::height) return {};
                result.images.push_back({part.image,std::move(image)});
            }
            const auto origin=detail::bit(p.flags,4) ? hse_geometry::Origin{p.x,p.y} : hse_geometry::origin_2d(p.x,p.y);
            result.passes.emplace_back(model::HseDraw{id,std::move(*pose),
                {origin,p.sx,p.sy,p.rotation,detail::bit(p.flags,1),detail::bit(p.flags,2)},
                p.z,*material,p.color_mask,{}});
        }
        for (const auto &entry:gen->draws) {
            const auto *wave=std::get_if<VerticalWave>(&entry);
            const auto &actor=wave ? wave->actor : std::get<Actor>(entry);
            auto draw=detail::mode5_draw(actor,wave,recipe->layout==Mode17Recipe::SurfaceLayout::half_scale,
                                        source,id,replay ? &batch : nullptr);
            if (!draw) return {};
            result.passes.emplace_back(std::move(*draw));
        }
    }
    if (replay) *replay=std::move(batch);
    return result;
}

} // namespace at1::effect_recipe
