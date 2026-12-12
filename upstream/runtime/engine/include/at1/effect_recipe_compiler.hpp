#pragma once

#include "effect_mode5_recipe.hpp"
#include "effect_plain_recipe.hpp"
#include <type_traits>

namespace at1::effect_recipe {

namespace detail {
template<class Wave>
inline std::optional<model::SurfaceDraw> projected_wave(const Wave &wave, bool half,
        const Source &source, model::SurfaceId surface) {
    const auto &a=wave.actor;
    constexpr bool mode5=std::is_same_v<Wave,VerticalWave>;
    // Mode 5 doubles its leading alpha. Do not lose over-unity values
    // through the standard surface material's alpha clamp.
    if constexpr (mode5)
        if (a.material.rgba[3]>128 || !std::isfinite(a.sx) || !std::isfinite(a.sy)) return {};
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
    if (!mode5 && (horizontal ? h : w)<=0) return draw;
    const auto material=a.material.resolve();
    if (!material) return {};
    draw.material=*material;
    if (w<=0 || h<=0 || w>4096 || h>4096) return {};
    const auto transform=surface_source(source,a);
    if (!transform) return {};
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
    draw.resident.emplace(model::SurfaceDraw::Source{});
    draw.resident->transform=*transform;
    if constexpr (mode5) {
        draw.resident->transform.x={x0+width/2.f,width/2.f,0,float(a.z)};
        draw.resident->transform.y={y0+height/2.f,0,height/2.f,0};
    } else draw.resident->transform.x[3]=float(a.z);
    draw.resident->box={float(x0),float(y0),float(width),float(height)};
    draw.resident->wave={std::bit_cast<float>(phase),std::bit_cast<float>(step),float(amplitude),float(count)};
    draw.resident->horizontal=horizontal;
    return draw;
}
}

// Turns a prepared HSE recipe into one immutable render group. This owner
// allocates distinct surface generations, resolves each HSE/TIM image once,
// publishes local instance parameters only after the complete group succeeds. Source bindings own live memory and call ABI;
// the scene renderer consumes the resulting generic group without mode IDs.
class Compiler {
public:
    static std::optional<model::Group> compile(const WaveInput &in, const Source &source) {
        const auto plan=plan_wave(in,source.scene_output);
        return plan ? compile(*plan,source) : std::nullopt;
    }

    static std::optional<model::Group> compile(const Mode5Input &in, const Source &source) {
        const auto plan=plan_mode5(in,source.scene_output);
        return plan ? compile(*plan,source) : std::nullopt;
    }

    // Bindings already need the plan to identify which source assets to
    // snapshot. Consume that exact plan instead of recomputing it after the
    // resources were admitted; no source state is reread here.
    static std::optional<model::Group> compile(const PlainRecipe &recipe, const Source &source) {
        return detail::compile_plain_plan(recipe,source);
    }

    static std::optional<model::Group> compile(const WaveRecipe &recipe, const Source &source) {
        if (!usable(source)) return {};
        Compiler compiler(source);
        const bool half=recipe.layout==WaveRecipe::SurfaceLayout::half_scale;
        for (const auto *generation:{&recipe.leading,&recipe.middle,&recipe.trailing}) {
            if (!generation->paint) continue;
            const auto surface=compiler.paint(*generation->paint);
            if (!surface) return {};
            for (const auto &wave:generation->waves) {
                auto draw=detail::projected_wave(wave,half,source,*surface);
                if (!draw) return {};
                if (draw->resident) compiler.group_.passes.emplace_back(std::move(*draw));
            }
        }
        return std::move(compiler.group_);
    }

    static std::optional<model::Group> compile(const Mode5Recipe &recipe, const Source &source) {
        if (!usable(source)) return {};
        Compiler compiler(source);
        const bool half=recipe.layout==WaveRecipe::SurfaceLayout::half_scale;
        auto cursor=source;
        for (const auto *generation:{&recipe.leading,&recipe.trailing}) {
            if (!generation->paint) continue;
            const auto surface=compiler.paint(*generation->paint);
            if (!surface) return {};
            for (const auto &entry:generation->draws) {
                if (const auto *actor=mode5_direct_hse(entry)) {
                    if (!detail::append_projected_hse(compiler.group_,*actor,cursor,source.scissor,effect_trig::source))
                        return {};
                    continue;
                }
                const auto *wave=std::get_if<VerticalWave>(&entry);
                auto draw=wave ? detail::projected_wave(*wave,half,cursor,*surface) :
                    detail::projected_plain({std::get<Actor>(entry)},half,cursor,*surface,
                        model::Material::Coverage::alpha);
                if (!draw) return {};
                compiler.group_.passes.emplace_back(std::move(*draw));
            }
        }
        return std::move(compiler.group_);
    }

private:
    explicit Compiler(const Source &source) : source_(source) {
        group_.surfaces.push_back({source.scene});
    }

    static bool usable(const Source &source) noexcept {
        return source.scene_output && source.scene.width && source.scene.height;
    }

    std::optional<model::SurfaceId> paint(const Actor &actor) {
        // Both wave authors paint neutral layers that their consumers only
        // sample. Consecutive identical cels can use the same immutable paint.
        if (painted_ && *painted_==actor) return painted_surface_;
        const auto id=static_cast<model::SurfaceId>(group_.surfaces.size());
        painted_=&actor;
        painted_surface_=id;
        group_.surfaces.push_back({{1920*16,1920*16,256,256}});
        group_.passes.emplace_back(model::Clear{id,{}});
        if (!detail::append_hse(group_,actor,source_,id,model::Material::Coverage::alpha)) return {};
        return id;
    }

    const Source &source_;
    model::Group group_;
    const Actor *painted_{};
    model::SurfaceId painted_surface_{};
};

} // namespace at1::effect_recipe
