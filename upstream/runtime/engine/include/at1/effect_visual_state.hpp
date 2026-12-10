#pragma once
#include "at1/vulkan_scene.hpp"
#include "../../../runtime/include/at1_scene_camera.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace at1::vulkan_scene {
namespace effect_visual_detail {
using Matrix=ps2::scene_source::Matrix;
inline std::optional<SpriteState> sample_sprite(const SpriteState &a,const SpriteState &b,double alpha) noexcept {
    if(alpha==0)return a;
    if(alpha==1)return b;
    if(a==b)return a;
    if((a.params[3]!=b.params[3] && (a.params[3]>=2 || b.params[3]>=2)) || a.chart!=b.chart || a.params[0]!=b.params[0] || a.params[1]!=b.params[1])return {};
    auto out=a;const auto t=static_cast<float>(alpha);
    const auto mix=[&](float x,float y){return x+t*(y-x);};
    const auto local=[](const SpriteState &s) {
        if(s.params[3]==0)return Matrix{{{float(s.axis[2]),0,0,0},{0,float(s.axis[3]),0,0},
            {0,0,1,0},{float(s.axis[0]),float(s.axis[1]),0,1}}};
        return Matrix{{{s.x[1],s.y[1],0,0},{s.x[2],s.y[2],0,0},
            {0,0,1,0},{s.x[0],s.y[0],0,1}}};
    };
    // Source axis-aligned cels carry exact integer corners. For pure
    // translation of the same rectangle, the interior position is already
    // known in source coordinate units; quantizing it again would hold the
    // sprite still until it crosses the original 1/16-pixel grid. Only this
    // compatible path uses the continuous axis mode. Source endpoints,
    // reflected/resized/rotated cels, projection and waves keep their
    // existing arithmetic and material/cel ownership.
    if(a.params[3]==0 && b.params[3]==0 && a.axis[2]==b.axis[2] && a.axis[3]==b.axis[3]) {
        if(a.axis!=b.axis) {
            out.x={static_cast<float>(std::lerp(double(a.axis[0]),double(b.axis[0]),alpha)),
                   float(a.axis[2]),0,mix(a.x[3],b.x[3])};
            out.y={static_cast<float>(std::lerp(double(a.axis[1]),double(b.axis[1]),alpha)),
                   0,float(a.axis[3]),0};
            out.params[3]=-1.f; // sampled axis rectangle, no source-grid truncation
        }
    } else if(a.params[3]>=6) {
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
// Retain the formal visual-clock history plus its preceding key, so early
// source publication cannot discard a still-visible numeric segment.
struct EffectVisualState {
    struct Key { SpriteState value; std::uint64_t generation; std::int64_t time_ns; bool active; };
    std::vector<Key> keys;
    std::uint64_t epoch{},generation{};
    std::int64_t current_ns{-1};
    void publish(const SpriteState &state,std::uint64_t timeline,std::uint64_t lifetime,std::int64_t time_ns) {
        if(time_ns<0 || epoch!=timeline || time_ns<current_ns)keys.clear();
        append({state,lifetime,time_ns,true});
        current_ns=time_ns;epoch=timeline;generation=lifetime;
    }
    void retire(std::int64_t time_ns) {
        if(keys.empty() || time_ns<current_ns)return;
        append({keys.back().value,generation,time_ns,false});current_ns=time_ns;
    }
    void append(Key key) {
        if(keys.empty() || key.time_ns>current_ns)keys.push_back(std::move(key));
        else keys.back()=std::move(key);
        const auto time_ns=keys.back().time_ns;
        const auto oldest=time_ns-ps2::scene_source::visual_history_ns;
        auto keep=std::upper_bound(keys.begin(),keys.end(),oldest,
            [](auto value,const auto &key){return value<key.time_ns;});
        if(keep!=keys.begin())keys.erase(keys.begin(),keep-1);
    }
    SpriteState evaluate(std::int64_t time_ns) const noexcept {
        if(keys.empty())return {};
        auto right=std::lower_bound(keys.begin(),keys.end(),time_ns,
            [](const auto &key,auto time){return key.time_ns<time;});
        if(right==keys.end())return keys.back().value;
        if(right==keys.begin() || right->time_ns==time_ns)return right->value;
        const auto &left=*(right-1);
        if(!left.active || !right->active || left.generation!=right->generation)return left.value;
        const auto phase=double(time_ns-left.time_ns)/double(right->time_ns-left.time_ns);
        // A chart/representation change is an authored cut: the preceding
        // representation remains valid until the new key's activation time.
        return effect_visual_detail::sample_sprite(left.value,right->value,phase).value_or(left.value);
    }
};
} // namespace at1::vulkan_scene
