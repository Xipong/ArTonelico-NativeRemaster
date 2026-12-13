#pragma once
#include <algorithm>
#include <cmath>
#include <span>

namespace ps2::renderer::gpu::hw {

// A closed ribbon may have N faces but N+1 texture stations including
// the duplicate end. Using the station count as the divisor skips the
// last interval. Only admit an entire uniformly parameterized loop.
template<class Vertex,class SameMaterial>
inline std::size_t close_additive_ribbon(std::span<Vertex> vertices,SameMaterial same) {
    if(vertices.size()<24)return 0;
    const auto &a=vertices[0],&b=vertices[1];
    if(a.s!=b.s || a.t==b.t || a.q!=1 || b.q!=1)return 0;
    const float step=vertices[2].s-a.s;
    if(!std::isfinite(step) || std::abs(step)<.5f/(vertices.size()/6+1) || std::abs(step)>.2f)return 0;
    const auto count=std::size_t(std::round(1.f/std::abs(step)))-1;
    if(count<4 || count>vertices.size()/6)return 0;
    const auto loop=vertices.first(6*count);
    const auto close_enough=[](float x,float y){return std::abs(x-y)<1e-5f;};
    if(!close_enough(a.s,step>0 ? 0.f : float(count)/(count+1)))return 0;
    const auto point=[](const Vertex &p,const Vertex &q){return p.x==q.x && p.y==q.y;};
    const float dx=b.x-a.x,dy=b.y-a.y;
    if(dx==0 && dy==0)return 0;
    // Projection onto the axis perpendicular to the ribbon's rulings.
    const auto side=[&](const Vertex &v){return (v.x-a.x)*dy-(v.y-a.y)*dx;};
    float lo=0,hi=0;
    for(std::size_t i=0;i<count;++i) {
        const auto face=loop.subspan(6*i,6);
        const auto next=loop.subspan(6*((i+1)%count),2);
        if(!point(face[2],face[3]) || !point(face[1],face[4]) ||
           !point(face[2],next[0]) || !point(face[5],next[1]))return 0;
        for(unsigned j=0;j<6;++j) {
            const auto &v=face[j];
            const bool right=j==2 || j==3 || j==5;
            const auto station=i+unsigned(right);
            const float u=float(step>0 ? station : count-station)/(count+1);
            if(!close_enough(v.s,u) || v.t!=((j==1 || j>=4) ? b.t : a.t) || v.q!=1 || !same(v))return 0;
            const auto d=side(v);
            lo=std::min(lo,d);hi=std::max(hi,d);
        }
    }
    if(!(hi>lo))return 0;
    // Two additive faces meet at each silhouette. Taper their light over
    // one projected station without moving the depth or alpha-test edge.
    for(auto &v:loop) {
        const float d=side(v);
        const float weight=std::clamp(std::min(d-lo,hi-d)*count/(hi-lo),0.f,1.f);
        v.r*=weight;v.g*=weight;v.b*=weight;
        v.s=std::round(v.s*(count+1))/count;
    }
    return loop.size();
}

} // namespace ps2::renderer::gpu::hw
