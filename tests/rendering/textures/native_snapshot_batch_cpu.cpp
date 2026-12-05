#include "scene_snapshot_batch.hpp"

#include <algorithm>
#include <array>
#include <cassert>

namespace batch=ps2::renderer::gpu::hw::scene_snapshot_batch;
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

// Compare ordered draws against copies hoisted to each frontier. In
// particular, two writes may overlap when neither consumes that plane's
// old contents, and a later read must see the newest same-plane write.
static void test_world_frontiers() {
    struct Draw {
        batch::Rect box;
        unsigned reads, writes;
    };
    using enum batch::Plane;
    const std::array runs{
        Draw{{0,0,2,1},color,color},
        Draw{{0,0,2,1},depth,depth}, // cross-plane overlap is safe
        Draw{{2,0,2,1},color,color}, // disjoint same-plane feedback
        Draw{{0,0,2,1},0,color}, // no snapshot, even on an overlap
        Draw{{1,0,2,1},color|depth,color}, // must observe earlier writes
        Draw{{1,0,2,1},depth,0}, // read-only Z at same version
        Draw{{1,0,2,1},depth,0},
        Draw{{1,0,2,1},0,depth},
        Draw{{1,0,2,1},depth,depth}, // must observe the unsnapped Z write
    };

    using Pixel=std::array<unsigned,2>;
    using Surface=std::array<Pixel,4>;
    const auto paint=[](Surface &live,const Surface &snapshot,const Draw &draw,unsigned id) {
        for (auto x=draw.box.x; x<draw.box.x+draw.box.w; ++x) {
            Pixel read{};
            for (unsigned plane=0;plane<2;++plane)
                if (draw.reads&(1u<<plane)) read[plane]=snapshot[x][plane];
            for (unsigned plane=0;plane<2;++plane)
                if (draw.writes&(1u<<plane)) live[x][plane]=id+read[plane]+3*read[plane^1u];
        }
    };
    const Surface initial{{{10,20},{11,21},{12,22},{13,23}}};
    auto serial=initial, grouped=initial;
    for (unsigned i=0;i<runs.size();++i) {
        const auto before=serial;
        paint(serial,before,runs[i],i+1);
    }
    std::array<unsigned,3> group_sizes{};
    unsigned groups=0;
    for (unsigned start=0;start<runs.size();) {
        auto end=start+1;
        for (;end<runs.size();++end) {
            if (std::any_of(runs.begin()+start,runs.begin()+end,[&](const Draw &prior) {
                return batch::snapshot_conflict(prior.box,prior.writes,runs[end].box,runs[end].reads);
            })) break;
        }
        assert(groups<group_sizes.size());
        group_sizes[groups++]=end-start;
        const auto before=grouped;
        for (auto i=start;i<end;++i) paint(grouped,before,runs[i],i+1);
        start=end;
    }
    assert((group_sizes==std::array{4u,4u,1u}));
    assert(serial==grouped);
    assert(!batch::snapshot_conflict({0,0,0,4},color,{0,0,4,4},color));
}

int main() {
    batch::AttachmentSnapshot<unsigned,unsigned> depth;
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
    depth.written({0,0,10,80}); // touching edge, disjoint scissor
    depth.written({50,20,10,30});
    assert(depth.covers(1,2,3,inside));
    depth.written({49,20,1,30});
    assert(!depth.covers(1,2,3,inside));
    depth.record(1,2,3,copied);
    depth.invalidate();
    assert(!depth.covers(1,2,3,inside));
    depth.record(1,2,3,{0,0,5,5});
    assert(!depth.covers(1,2,3,inside)); // no invented union with old copies

    test_world_frontiers();
    const batch::Rect box{1,1,19,19};
    const batch::Footprint a{box,{{{2,2},{18,2},{2,18}}},true};
    const batch::Footprint b{box,{{{18,2},{18,18},{2,18}}},true};
    assert(batch::disjoint(a,b)); // boxes are identical; diagonal crosses sample centers
    auto wide_error=b;
    wide_error.error=4;
    assert(!batch::disjoint(a,wide_error)); // perturbation can reverse a thin shared edge
    auto large_a=a,large_b=wide_error;
    for (auto *shape:{&large_a,&large_b}) {
        shape->bounds={0,0,320,320};
        for (auto &p:shape->xy) { p.x*=16; p.y*=16; }
    }
    assert(batch::disjoint(large_a,large_b));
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
