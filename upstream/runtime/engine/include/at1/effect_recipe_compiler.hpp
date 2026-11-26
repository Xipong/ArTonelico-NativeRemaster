#pragma once

#include "effect_mode5_recipe.hpp"
#include "effect_plain_recipe.hpp"

namespace at1::effect_recipe {

namespace detail {
inline std::optional<model::SurfaceDraw> projected_wave(const LayerWave &wave, bool half,
        const Source &source, model::SurfaceId surface, ProjectionBatch *batch) {
    const auto &a=wave.actor;
    // 0x17bb2c/0x17bf44. Keep the original axis, strip count and integer UV
    // phase. Host sine replaces the retail libm only; EE multiplication,
    // division, quantization and the normal source projector are retained.
    std::uint32_t fcr{};
    const auto word=[](float x){return std::bit_cast<std::uint32_t>(x);};
    const auto integer=[](std::int32_t x){return fp::cvt_s_w(std::bit_cast<std::uint32_t>(x));};
    const auto trunc=[](std::uint32_t x){return std::bit_cast<std::int32_t>(fp::cvt_w_s(x));};
    const auto mul=[&](auto x,auto y){return fp::ee::mul(fcr,x,y);};
    const auto add=[&](auto x,auto y){return fp::ee::add(fcr,x,y);};
    const auto sub=[&](auto x,auto y){return fp::ee::sub(fcr,x,y);};
    constexpr int extent=256;
    const int w=trunc(mul(integer(extent),word(a.sx))), h=trunc(mul(integer(extent),word(a.sy)));
    model::SurfaceDraw draw;
    draw.source=surface;
    draw.scissor=source.scissor;
    const bool horizontal=wave.axis==effect_wave::Axis::horizontal_bands;
    if ((horizontal ? h : w)<=0) return draw;
    const auto material=a.material.resolve();
    if (!material) return {};
    draw.material=*material;
    if (w<=0 || h<=0 || w>4096 || h>4096) return {};
    auto projector=effect_projection::Projector::prepare({a.flags,source.projection});
    if (!projector) return {};
    const int width=half ? w*2 : w, height=half ? h*2 : h;
    const int count=horizontal ? height : width;
    const int x0=-width/2;
    const int y0=half ? -height/2 : trunc(add(integer(-h/2-96),mul(integer(96),sub(word(1.f),word(a.sy)))));
    const int half_period=trunc(mul(integer(wave.half_period),word(horizontal ? a.sy : a.sx)));
    if (half_period<=0) return {};
    const int amplitude=trunc(mul(integer(wave.amplitude),word(horizontal ? a.sx : a.sy)));
    constexpr auto pi=3.141592025756836f, degrees=0.017453288659453392f;
    const auto phase=mul(integer(wave.phase),word(degrees));
    const auto step=fp::ee::div(fcr,word(pi),integer(half_period));
    draw.wave=model::SurfaceDraw::Wave{wave.axis,wave.phase,wave.half_period,
        wave.amplitude,a.x,a.y,a.z,a.sx,a.sy,true};
    draw.sprites.reserve(count);
    std::vector<effect_projection::StripState> *states=nullptr;
    if (batch && std::size_t(count)<=ProjectionBatch::max_retained_strips-batch->retained_strips) {
        batch->retained_strips+=count;
        states=&batch->waves.emplace_back();
        states->reserve(count);
    }
    for (int i=0; i<count; ++i) {
        auto angle=add(phase,mul(integer(i-extent/2),step));
        if (fp::key(angle)>=fp::key(word(pi))) angle=sub(angle,word(2*pi));
        else if (fp::key(angle)<fp::key(word(-pi))) angle=add(angle,word(2*pi));
        const auto offset=trunc(mul(integer(amplitude),word(std::sin(std::bit_cast<float>(angle)))));
        if (offset < -65536 || offset > 65536) return {};
        const auto local=horizontal
            ? std::array<effect_projection::Corner,2>{{{x0+offset,y0+i,a.z},{x0+offset+width,y0+i+1,a.z}}}
            : std::array<effect_projection::Corner,2>{{{x0+i,y0+offset,a.z},{x0+i+1,y0+offset+height,a.z}}};
        const auto projected=projector->project(local,states ? &states->emplace_back() : nullptr);
        if (!projected) return {};
        const auto &p=projected->diagonal;
        const auto uv16=i*extent/count*16+8;
        draw.sprites.push_back({{{{p[0].x16,p[0].y16,p[0].z,horizontal ? 8 : uv16,horizontal ? uv16 : 8},
                                 {p[1].x16,p[1].y16,p[1].z,horizontal ? extent*16+8 : uv16+16,
                                     horizontal ? uv16+16 : extent*16+8}}},projected->culled});
    }
    return draw;
}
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
        const auto p=projector->project({{{x0,y0,a.z},{x0+width,y0+height,a.z}}},
            batch ? batch->retain_surface(*source.projection) : nullptr);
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
    if (batch && std::size_t(width)<=ProjectionBatch::max_retained_strips-batch->retained_strips) {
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

// Turns a prepared HSE recipe into one immutable render group. This owner
// allocates distinct surface generations, resolves each HSE/TIM image once,
// projects the selected consumers and publishes projection replay only after
// the complete group succeeds. Source bindings own live memory and call ABI;
// the scene renderer consumes the resulting generic group without mode IDs.
class Compiler {
public:
    static std::optional<model::Group> compile(const WaveInput &in, const Source &source,
                                               ProjectionBatch *replay=nullptr) {
        const auto plan=plan_wave(in,source.scene_output);
        return plan ? compile(*plan,source,replay) : std::nullopt;
    }

    static std::optional<model::Group> compile(const Mode5Input &in, const Source &source,
                                               ProjectionBatch *replay=nullptr) {
        const auto plan=plan_mode5(in,source.scene_output);
        return plan ? compile(*plan,source,replay) : std::nullopt;
    }

    // Bindings already need the plan to identify which source assets to
    // snapshot. Consume that exact plan instead of recomputing it after the
    // resources were admitted; no source state is reread here.
    static std::optional<model::Group> compile(const PlainRecipe &recipe, const Source &source,
                                               ProjectionBatch *replay=nullptr) {
        return detail::compile_plain_plan(recipe,source,replay);
    }

    static std::optional<model::Group> compile(const WaveRecipe &recipe, const Source &source,
                                               ProjectionBatch *replay=nullptr) {
        if (!usable(source)) return {};
        Compiler compiler(source,replay!=nullptr);
        const bool half=recipe.layout==WaveRecipe::SurfaceLayout::half_scale;
        for (const auto *generation:{&recipe.leading,&recipe.middle,&recipe.trailing}) {
            if (!generation->paint) continue;
            const auto surface=compiler.paint(*generation->paint);
            if (!surface) return {};
            for (const auto &wave:generation->waves) {
                auto draw=detail::projected_wave(wave,half,source,*surface,compiler.replay());
                if (!draw) return {};
                if (!draw->sprites.empty()) compiler.group_.passes.emplace_back(std::move(*draw));
            }
        }
        return compiler.finish(replay);
    }

    static std::optional<model::Group> compile(const Mode5Recipe &recipe, const Source &source,
                                               ProjectionBatch *replay=nullptr) {
        if (!usable(source)) return {};
        Compiler compiler(source,replay!=nullptr);
        const bool half=recipe.layout==WaveRecipe::SurfaceLayout::half_scale;
        for (const auto *generation:{&recipe.leading,&recipe.trailing}) {
            if (!generation->paint) continue;
            const auto surface=compiler.paint(*generation->paint);
            if (!surface) return {};
            for (const auto &entry:generation->draws) {
                const auto *wave=std::get_if<VerticalWave>(&entry);
                const auto &actor=wave ? wave->actor : std::get<Actor>(entry);
                auto draw=detail::mode5_draw(actor,wave,half,source,*surface,compiler.replay());
                if (!draw) return {};
                compiler.group_.passes.emplace_back(std::move(*draw));
            }
        }
        return compiler.finish(replay);
    }

private:
    explicit Compiler(const Source &source,bool keep_replay) : source_(source), keep_replay_(keep_replay) {
        group_.surfaces.push_back({source.scene});
        if (keep_replay && source.projection) projection_.matrix=*source.projection;
    }

    static bool usable(const Source &source) noexcept {
        return source.scene_output && source.scene.width && source.scene.height;
    }

    std::optional<model::SurfaceId> paint(const Actor &actor) {
        const auto id=static_cast<model::SurfaceId>(group_.surfaces.size());
        group_.surfaces.push_back({{1920*16,1920*16,256,256}});
        group_.passes.emplace_back(model::Clear{id,{}});
        if (actor.animation<0) return id;
        const auto material=actor.material.resolve();
        if (actor.cel<0 || !material || !source_.pose || !source_.image) return {};
        auto pose=source_.pose(source_.resources,actor);
        if (!pose) return {};
        for (const auto &part:pose->parts) {
            if (std::ranges::find(group_.images,part.image,&model::Image::ordinal)!=group_.images.end()) continue;
            auto image=source_.image(source_.resources,part.image);
            if (!image || image->indices.size()!=hse_source::IndexedImage::width*hse_source::IndexedImage::height) return {};
            group_.images.push_back({part.image,std::move(image)});
        }
        const auto origin=detail::bit(actor.flags,4) ? hse_geometry::Origin{actor.x,actor.y} :
                                                       hse_geometry::origin_2d(actor.x,actor.y);
        group_.passes.emplace_back(model::HseDraw{id,std::move(*pose),
            {origin,actor.sx,actor.sy,actor.rotation,detail::bit(actor.flags,1),detail::bit(actor.flags,2)},
            actor.z,*material,actor.color_mask,{}});
        return id;
    }

    ProjectionBatch *replay() noexcept { return keep_replay_ ? &projection_ : nullptr; }
    model::Group finish(ProjectionBatch *output) {
        if (output) *output=std::move(projection_);
        return std::move(group_);
    }

    const Source &source_;
    bool keep_replay_;
    model::Group group_;
    ProjectionBatch projection_;
};

} // namespace at1::effect_recipe
