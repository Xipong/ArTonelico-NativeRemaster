#pragma once
#include "at1_geometry.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace ps2::at1_geometry::viewport {
// Source chart: the destination aperture is inverted once using the draw's
// captured aspect. The renderer must not apply this scale a second time.
struct Rect {double left{},top{},right{},bottom{};};
inline Rect aperture(double width,double height,double scale) noexcept {
    const double center=width*.5;
    return {center-center/scale,0,center+center/scale,height};
}
inline bool valid(Rect r) noexcept {
    return std::isfinite(r.left)&&std::isfinite(r.top)&&std::isfinite(r.right)&&
        std::isfinite(r.bottom)&&r.left<r.right&&r.top<r.bottom;
}
// Keep interpolants in double until the final raster record. In particular,
// do not pack depth/colour or quantize STQ at intermediate clipping planes.
struct Point {
    double x{},y{},z{},r{},g{},b{},a{},u{},v{},q{},fog{};
};
inline Point point(const Vertex &v) noexcept {
    return {v.x,v.y,double(v.z),double(v.rgba&255),double(v.rgba>>8&255),
        double(v.rgba>>16&255),double(v.rgba>>24),v.u,v.v,v.q,double(v.fog)};
}
inline Point lerp(Point a,Point b,double t) noexcept {
    return {std::lerp(a.x,b.x,t),std::lerp(a.y,b.y,t),std::lerp(a.z,b.z,t),
        std::lerp(a.r,b.r,t),std::lerp(a.g,b.g,t),std::lerp(a.b,b.b,t),
        std::lerp(a.a,b.a,t),std::lerp(a.u,b.u,t),std::lerp(a.v,b.v,t),
        std::lerp(a.q,b.q,t),std::lerp(a.fog,b.fog,t)};
}
struct Polygon {std::array<Point,8> vertices{};unsigned count{};};
inline Polygon triangle(const Shape &s,Rect r) noexcept {
    Polygon p{};
    if(s.count!=3 || !valid(r))return p;
    for(unsigned i=0;i<3;++i){
        const auto &v=s.vertices[i];
        if(!std::isfinite(v.x)||!std::isfinite(v.y)||!std::isfinite(v.u)||
            !std::isfinite(v.v)||!std::isfinite(v.q))return {};
        p.vertices[p.count++]=point(v);
    }
    // Preserve the original provoking vertex on every generated triangle.
    if(!(s.prim&8u))for(unsigned i=0;i<2;++i){
        auto &v=p.vertices[i];const auto &last=p.vertices[2];
        v.r=last.r;v.g=last.g;v.b=last.b;v.a=last.a;
    }
    for(unsigned edge=0;edge<4 && p.count;++edge){
        Polygon next{};
        const bool horizontal=edge<2;
        const double bound=edge==0?r.left:edge==1?r.right:edge==2?r.top:r.bottom;
        const auto axis=[&](Point v){return horizontal?v.x:v.y;};
        const auto inside=[&](Point v){return (edge&1)?axis(v)<=bound:axis(v)>=bound;};
        for(unsigned i=0;i<p.count;++i){
            const auto a=p.vertices[(i+p.count-1)%p.count],b=p.vertices[i];
            const bool ia=inside(a),ib=inside(b);
            if(ia!=ib){
                // For opposite-side endpoints the denominator cannot vanish.
                // Compute from the nearest endpoint to reduce cancellation.
                const bool reverse=std::abs(axis(b)-bound)<std::abs(axis(a)-bound);
                const auto from=reverse?b:a,to=reverse?a:b;
                const auto t=std::clamp((bound-axis(from))/(axis(to)-axis(from)),0.,1.);
                auto hit=lerp(from,to,t);
                if(horizontal)hit.x=bound;else hit.y=bound;
                if(next.count>=next.vertices.size())return {};
                next.vertices[next.count++]=hit;
            }
            if(ib){
                if(next.count>=next.vertices.size())return {};
                next.vertices[next.count++]=b;
            }
        }
        p=next;
    }
    if(p.count<3)return {};
    return p;
}
} // namespace ps2::at1_geometry::viewport
