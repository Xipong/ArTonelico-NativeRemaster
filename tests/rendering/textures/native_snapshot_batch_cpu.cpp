#include "scene_snapshot_batch.hpp"

#include <algorithm>
#include <array>
#include <cassert>

namespace batch=ps2::gs::gpu::hw::scene_snapshot_batch;
using batch::Point;
using batch::Triangle;

// Independent integer half-space test, on a 1/4-pixel grid. The signed
// edge rule makes shared pixel-center coverage exclusive for either winding.
static bool covers(Triangle t, int x, int y) {
    const auto edge=[](Point a,Point b,int px,int py) {
        const int ax=4*a.x,ay=4*a.y,bx=4*b.x,by=4*b.y;
        return (bx-ax)*(py-ay)-(by-ay)*(px-ax);
    };
    const auto area=edge(t[0],t[1],4*t[2].x,4*t[2].y);
    if (!area) return false;
    if (area<0) std::swap(t[1],t[2]);
    for (unsigned i=0;i<3;++i) {
        const auto a=t[i],b=t[(i+1)%3];
        const auto q=edge(a,b,4*x+2,4*y+2);
        if (q<0 || (q==0 && !(b.y<a.y || (a.y==b.y && b.x>a.x)))) return false;
    }
    return true;
}

int main() {
    batch::ExactDepthSnapshot<unsigned,unsigned> depth;
    const batch::Rect copied{10,20,40,30}, inside{15,21,12,5};
    assert(!depth.covers(1,2,3,inside));
    depth.record(1,2,3,copied);
    assert(depth.covers(1,2,3,copied));
    assert(depth.covers(1,2,3,inside));
    assert(!depth.covers(2,2,3,inside)); // different command recording
    assert(!depth.covers(1,4,3,inside)); // different live plane
    assert(!depth.covers(1,2,4,inside)); // different frozen plane
    assert(!depth.covers(1,2,3,{9,21,12,5}));
    assert(!depth.covers(1,2,3,{15,21,36,5}));
    assert(!depth.covers(1,2,3,{15,21,0,5}));
    depth.invalidate();
    assert(!depth.covers(1,2,3,inside));
    depth.record(1,2,3,{0,0,5,5});
    assert(!depth.covers(1,2,3,inside)); // no invented union with old copies

    const batch::Rect box{1,1,19,19};
    const batch::Footprint a{box,{{{2,2},{18,2},{2,18}}},true};
    const batch::Footprint b{box,{{{18,2},{18,18},{2,18}}},true};
    assert(batch::disjoint(a,b)); // boxes are identical; diagonal crosses sample centers
    auto reverse=b;
    std::reverse(reverse.xy.begin(),reverse.xy.end());
    assert(batch::disjoint(a,reverse));
    auto separated=b;
    for (auto &p:separated.xy) { p.x+=3; p.y+=3; }
    separated.bounds=batch::unite(box,{19,19,4,4});
    assert(batch::disjoint(a,separated)); // boxes overlap but not even 1px expansions of triangles
    auto overlap=b;
    overlap.xy[0].x-=0.25;
    assert(!batch::disjoint(a,overlap));
    auto clipped=b;
    clipped.inside=false;
    assert(!batch::disjoint(a,clipped));
    clipped.bounds={20,1,10,10};
    assert(batch::disjoint(a,clipped)); // original scissored boxes are enough
    auto nearly_flat=b;
    nearly_flat.xy[1]={10.25,10.25};
    assert(!batch::disjoint(a,nearly_flat)); // not safe across subpixel rounding
    assert(batch::unite(a.bounds,b.bounds).area()==a.bounds.area());
    for (double shift : {-1.0,-0.25,0.0,0.75,1.0}) {
        auto p=a.xy,q=reverse.xy,r=separated.xy;
        for (auto &v:p) {v.x+=shift;v.y-=shift;}
        for (auto &v:q) {v.x+=shift;v.y-=shift;}
        for (auto &v:r) {v.x-=shift;v.y-=shift;}
        for (int y=0;y<24;++y) for (int x=0;x<24;++x) {
            assert(!(covers(p,x,y) && covers(q,x,y)));
            assert(!(covers(p,x,y) && covers(r,x,y)));
        }
    }
}
