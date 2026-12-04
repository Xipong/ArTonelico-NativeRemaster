#pragma once
#include "at1/wgpu_scene.hpp"
#include "../../../runtime/include/at1_scene_camera.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace at1::wgpu_scene {
namespace effect_visual_detail {
using Matrix=ps2::scene_source::Matrix;
inline std::optional<SpriteState> sample_sprite(const SpriteState &a,const SpriteState &b,double alpha) noexcept {
    if(alpha==0)return a;
    if(alpha==1)return b;
    if((a.params[3]!=b.params[3] && (a.params[3]>=2 || b.params[3]>=2)) || a.chart!=b.chart || a.params[0]!=b.params[0] || a.params[1]!=b.params[1])return {};
    auto out=a;const auto t=static_cast<float>(alpha);
    const auto mix=[&](float x,float y){return x+t*(y-x);};
    const auto local=[](const SpriteState &s) {
        if(s.params[3]==0)return Matrix{{{float(s.axis[2]),0,0,0},{0,float(s.axis[3]),0,0},
            {0,0,1,0},{float(s.axis[0]),float(s.axis[1]),0,1}}};
        return Matrix{{{s.x[1],s.y[1],0,0},{s.x[2],s.y[2],0,0},
            {0,0,1,0},{s.x[0],s.y[0],0,1}}};
    };
    if(a.params[3]>=6) {
        if(a.params[3]>=10 || a.wave[3]!=b.wave[3])return {};
        constexpr float period=6.283184051513672f;
        const auto delta=std::remainder(b.wave[0]-a.wave[0],period);
        out.wave[0]=a.wave[0]+t*delta;
        for(unsigned i=1;i<3;++i)out.wave[i]=mix(a.wave[i],b.wave[i]);
        for(unsigned i=0;i<4;++i)out.box[i]=mix(a.box[i],b.box[i]);
        out.x[3]=mix(a.x[3],b.x[3]);
    } else {
    const auto transform=ps2::scene_camera::evaluate_transform(local(a),local(b),alpha);
    if(!transform)return {};
    out.x={(*transform)[3][0],(*transform)[0][0],(*transform)[1][0],mix(a.x[3],b.x[3])};
    out.y={(*transform)[3][1],(*transform)[0][1],(*transform)[1][1],a.y[3]};
    if(out.params[3]==0)out.params[3]=1; // retain source integer quantization after parameter sampling
    }
    for(unsigned i=0;i<4;++i)out.tint[i]=mix(a.tint[i],b.tint[i]);
    out.params[2]=mix(a.params[2],b.params[2]);
    if(a.params[3]>=2) {
        const auto model=ps2::scene_camera::evaluate_transform(a.model,b.model,alpha);
        const auto view=ps2::scene_camera::evaluate_transform(a.view,b.view,alpha);
        if(!model || !view)return {};
        out.model=*model;out.view=*view;
        for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row)
            out.projection[col][row]=mix(a.projection[col][row],b.projection[col][row]);
    }
    // Atlas cel/flip changes are discrete. The left material and its exact
    // UV interval remain together until the next original source sample.
    return out;
}
} // namespace effect_visual_detail

// Numeric channels belong to one authored sprite instance. Resource/cel
// selection stays discrete; only this owner's known time interval is sampled.
struct EffectVisualState {
    SpriteState previous{},current{};
    std::uint64_t epoch{},generation{};
    std::int64_t previous_ns{-1},current_ns{-1};
    void publish(const SpriteState &state,std::uint64_t timeline,std::uint64_t lifetime,std::int64_t time_ns) noexcept {
        if (time_ns<0 || epoch!=timeline || generation!=lifetime || current_ns<0 || time_ns<current_ns ||
            current.chart!=state.chart || current.params[0]!=state.params[0] || current.params[1]!=state.params[1]) {
            previous=current=state;previous_ns=current_ns=time_ns;epoch=timeline;generation=lifetime;return;
        }
        if (time_ns>current_ns) { previous=current;previous_ns=current_ns;current_ns=time_ns; }
        current=state;
    }
    SpriteState evaluate(std::int64_t time_ns) const noexcept {
        if (previous_ns<0 || current_ns<=previous_ns || time_ns>=current_ns) return current;
        if (time_ns<=previous_ns) return previous;
        const auto phase=double(time_ns-previous_ns)/double(current_ns-previous_ns);
        return effect_visual_detail::sample_sprite(previous,current,phase).value_or(current);
    }
};
} // namespace at1::wgpu_scene
