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
    static constexpr auto axis=effect_wave::Axis::vertical_bands;
    Actor actor;
    std::int32_t phase{}, half_period{}, amplitude{};
};
struct Mode5Generation {
    std::optional<Actor> paint;
    // The type-0 consumer bypasses the surface at alpha 128 (0x17af38).
    using Draw=std::variant<VerticalWave,Actor>;
    std::vector<Draw> draws;
};

inline const Actor *mode5_direct_hse(const Mode5Generation::Draw &draw) noexcept {
    const auto *actor=std::get_if<Actor>(&draw);
    return actor && actor->material.rgba[3]==128 ? actor : nullptr;
}
struct Mode5Recipe {
    Mode5Generation leading, trailing;
    WaveRecipe::SurfaceLayout layout{};
    std::optional<std::uint8_t> publish_middle_alpha;
    bool dispatcher_bracket{};
};

inline std::optional<Mode5Recipe> plan_mode5(const Mode5Input &in, bool /*scene_output*/) {
    using detail::bit;
    if (!bit(in.flags,8) || in.count>static_cast<int>(wave_slots)) return {};
    Mode5Recipe out;
    const bool half=bit(in.flags,9), waves=!bit(in.flags,12) && in.count>0;
    out.layout=half ? WaveRecipe::SurfaceLayout::half_scale : WaveRecipe::SurfaceLayout::full;
    out.dispatcher_bracket=bit(in.flags,14);
    const auto y_offset=[](Actor &a,int delta) {
        a.y=std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(int(a.y)+delta));
    };
    const auto add=[&](Mode5Generation &gen,Actor a,auto draw) {
        // Even an entirely transparent group clears and paints its first
        // actor before the original wrapper tests individual alphas.
        if (!gen.paint) gen.paint=detail::surface_paint(a,half);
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
        a.motion_layer=layer_id(LayerPhase::mode5_leading,i);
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
        a.motion_layer=layer_id(LayerPhase::mode5_trailing,i);
        add(out.trailing,a,VerticalWave{a,i&1 ? 360-phase : phase,half ? 32 : 16,layer.amplitude});
    }
    if (bit(in.flags,10)) {
        auto a=in.actor;
        // The low-byte publication precedes the force-opaque flag (0x17ef0c).
        out.publish_middle_alpha=a.material.rgba[3];
        if (bit(in.flags,13)) a.material.rgba[3]=128;
        a.motion_layer=layer_id(LayerPhase::mode5_middle);
        add(out.trailing,a,a);
    }
    if (waves) {
        auto a=in.actor;
        a.material.blend=3;
        a.material.rgba[3]=in.layers[0].alpha;
        a.sx=detail::scaled(a.sx,in.layers[0].sx);
        a.sy=0.95f;
        y_offset(a,-4);
        a.motion_layer=layer_id(LayerPhase::mode5_tail);
        add(out.trailing,a,a);
    }
    return out;
}

} // namespace at1::effect_recipe
