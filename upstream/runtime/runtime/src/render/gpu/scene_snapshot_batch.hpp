#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>

namespace ps2::renderer::gpu::hw::scene_snapshot_batch {

struct Rect {
    std::uint32_t x{}, y{}, w{}, h{};
    std::uint64_t area() const { return std::uint64_t(w)*h; }
    bool operator==(const Rect &) const = default;
};
// Dependencies are directional: only a later snapshot is hoisted. A
// hardware read/write in the ordered pass still sees preceding draws.
enum Plane : unsigned { color=1u, depth=2u };
inline bool snapshot_conflict(Rect prior, unsigned writes, Rect next, unsigned reads) {
    return (writes & reads) && prior.area() && next.area() &&
        std::uint64_t(prior.x)+prior.w>next.x && std::uint64_t(next.x)+next.w>prior.x &&
        std::uint64_t(prior.y)+prior.h>next.y && std::uint64_t(next.y)+next.h>prior.y;
}

inline Rect unite(Rect a, Rect b) {
    if (!a.area()) return b;
    if (!b.area()) return a;
    const auto x=std::min(a.x,b.x), y=std::min(a.y,b.y);
    return {x,y,std::max(a.x+a.w,b.x+b.w)-x,std::max(a.y+a.h,b.y+b.h)-y};
}

// Both rectangles are clipped to the same physical attachment.
inline Rect intersection(Rect a,Rect b) {
    const auto x=std::max(a.x,b.x),y=std::max(a.y,b.y);
    const auto right=std::min(a.x+a.w,b.x+b.w),bottom=std::min(a.y+a.h,b.y+b.h);
    return right>x && bottom>y ? Rect{x,y,right-x,bottom-y} : Rect{};
}

// Damage for pixel-local recordings. Overlapping boxes can be conservatively
// enlarged, but a pixel never appears in two independently replayed regions.
class DisjointRects {
public:
    static constexpr std::size_t capacity=8;
    std::span<const Rect> parts() const { return std::span(boxes_).first(count_); }
    Rect bounds() const {
        Rect bounds{};
        for (auto box:parts()) bounds=unite(bounds,box);
        return bounds;
    }
    std::uint64_t area() const {
        std::uint64_t pixels=0;
        for (auto box:parts()) pixels+=box.area();
        return pixels;
    }
    // False leaves the set untouched. It means a new isolated region
    // needs padding or another pass, never that a merge ran out of space.
    bool try_include(Rect box) {
        if (!box.area()) return true;
        for (std::size_t i=0;i<count_;) {
            const auto part=boxes_[i];
            const auto overlap=intersection(part,box);
            if (overlap==box) return true;
            if (!overlap.area() &&
                !(part.x==box.x && part.w==box.w && (part.y+part.h==box.y || box.y+box.h==part.y)) &&
                !(part.y==box.y && part.h==box.h && (part.x+part.w==box.x || box.x+box.w==part.x))) {
                ++i;
                continue;
            }
            box=unite(part,box);
            boxes_[i]=boxes_[--count_];
            // A bounding box can now intersect a part that was tested before.
            i=0;
        }
        if (count_==capacity) return false;
        boxes_[count_++]=box;
        return true;
    }
    void include(Rect box) {
        if (try_include(box)) return;
        // Keep sparse screen edits and depth publications local. All
        // nine boxes are disjoint here, so the extra pixel count is
        // exact for each pair, including pairs of older boxes.
        std::size_t first=0,second=capacity;
        auto least=UINT64_MAX;
        for (std::size_t i=0;i<count_;++i) {
            const auto a=boxes_[i];
            for (std::size_t j=i+1;j<=count_;++j) {
                const auto b=j==count_ ? box : boxes_[j];
                const auto extra=unite(a,b).area()-a.area()-b.area();
                if (extra<least) { least=extra;first=i;second=j; }
            }
        }
        if (second!=count_) std::swap(box,boxes_[second]);
        box=unite(box,boxes_[first]);
        boxes_[first]=boxes_[--count_];
        // Padding can cross another box. A blend must still run once.
        try_include(box);
    }

    template<class Emit>
    void clip(Rect box,Emit emit) const {
        for (auto part:parts())
            if (auto clipped=intersection(box,part);clipped.area()) emit(clipped);
    }
private:
    std::array<Rect,capacity> boxes_{};
    std::size_t count_{};
};

template<class Emit>
void outside(Rect whole,Rect covered,Emit emit) {
    if(!whole.area())return;
    const auto in=intersection(whole,covered);
    if(!in.area()) {emit(whole);return;}
    const auto right=whole.x+whole.w,bottom=whole.y+whole.h;
    const auto ix=in.x+in.w,iy=in.y+in.h;
    if(in.y>whole.y)emit(Rect{whole.x,whole.y,whole.w,in.y-whole.y});
    if(iy<bottom)emit(Rect{whole.x,iy,whole.w,bottom-iy});
    if(in.x>whole.x)emit(Rect{whole.x,in.y,in.x-whole.x,in.h});
    if(ix<right)emit(Rect{ix,in.y,right-ix,in.h});
}

// An exact attachment copy proves only the actual copied rectangle in the
// current recording/plane pair. An untracked operation or an overlapping
// writer retires the proof. Disjoint writes and pass boundaries preserve it.
template<class Encoder, class Texture>
struct AttachmentSnapshot {
    Encoder encoder{};
    Texture live{}, snapshot{};
    Rect copied{};

    bool covers(Encoder enc, Texture source, Texture destination, Rect read) const {
        return enc==encoder && source==live && destination==snapshot &&
            copied.area() && read.area() && read.x>=copied.x && read.y>=copied.y &&
            std::uint64_t(read.x)+read.w<=std::uint64_t(copied.x)+copied.w &&
            std::uint64_t(read.y)+read.h<=std::uint64_t(copied.y)+copied.h;
    }
    void record(Encoder enc, Texture source, Texture destination, Rect region) {
        *this={enc,source,destination,region};
    }
    void invalidate() { *this={}; }
    void written(Rect bounds) {
        if (snapshot_conflict(copied,1,bounds,1)) invalidate();
    }
};

// Regions already belong to one authorized copy frontier for one plane.
// A caller can spend a bounded amount on gaps for one copy of the entire
// frontier. The union adds at most one eighth of the requested area, and
// splitting into clusters still uses the original zero-padding rule.
template<class Emit>
void emit_copy_regions(std::span<const Rect> regions, Emit emit,std::uint64_t max_padding_pixels=0) {
    Rect combined{};
    std::uint64_t pixels=0;
    for (const auto r:regions) {
        combined=unite(combined,r);
        pixels+=r.area();
    }
    if (!pixels) return;
    if (combined.area()<=pixels+std::min(max_padding_pixels,pixels/8)) {
        emit(combined);
        return;
    }

    combined={};
    pixels=0;
    for (const auto r:regions) {
        const auto next=unite(combined,r);
        const auto area=r.area();
        if (next.area()>pixels+area) {
            emit(combined);
            combined=r;
            pixels=area;
        } else {
            combined=next;
            pixels+=area;
        }
    }
    if (pixels) emit(combined);
}

struct Point {
    double x{},y{};
    bool operator==(const Point &) const = default;
};
using Triangle=std::array<Point,3>;
constexpr double raster_pad=1.0; // Screen transform, viewport and raster rounding
struct Footprint {
    Rect bounds; // conservative, scissored rectangle used by the original copy
    Triangle xy; // actual projected vertices in physical pixel coordinates
    bool inside; // every vertex strictly inside the viewport, beyond rounding allowance
    double error=raster_pad; // maximum position error on either physical pixel axis
    bool hull{}; // XY/error also bound clipped raster; no shared-edge ownership proof
};

// Raster fragments of a certified triangle lie within its projected convex
// hull padded by the vertex error on each axis. Intersect the hull with the
// tile's padded Y interval, then pad the resulting X interval. A clipped or
// uncertain projection keeps its full conservative rectangle. Viewport clipping
// only removes pixels from a certified hull; it need not disable this bound.
inline Rect horizontal_slice(const Footprint &shape, Rect tile) {
    const auto box=intersection(shape.bounds,tile);
    if (!box.area() || !(shape.inside || shape.hull) || box.h==shape.bounds.h) return box;
    const double pad=shape.error+1.0;
    const double top=double(box.y)-pad, bottom=double(box.y+box.h)+pad;
    double left=double(box.x+box.w)+pad, right=double(box.x)-pad;
    const auto include=[&](double x) { left=std::min(left,x); right=std::max(right,x); };
    for (unsigned i=0;i<shape.xy.size();++i) {
        const Point a=shape.xy[i], b=shape.xy[(i+1)%shape.xy.size()];
        if (a.y>=top && a.y<=bottom) include(a.x);
        for (double y:{top,bottom}) {
            if (y>std::min(a.y,b.y) && y<std::max(a.y,b.y))
                include(std::lerp(a.x,b.x,(y-a.y)/(b.y-a.y)));
        }
    }
    if (left>right) return {};
    const auto limit=[&](double x) {
        return static_cast<std::uint32_t>(std::clamp(x,double(box.x),double(box.x+box.w)));
    };
    const auto x=limit(std::floor(left-pad)), end=limit(std::ceil(right+pad));
    return {x,box.y,end-x,box.h};
}

// One scratch rectangle per authored primitive, followed by one pixel-local
// fold over their bounding rectangle. Joining exact, disjoint tiles does not
// admit new pixels or allocate more scratch than the separate tiles did.
template<std::size_t MaxShapes>
struct FieldTile {
    std::array<Rect,MaxShapes> shapes{};
    Rect covered{};
    std::uint64_t samples{};

    void include(unsigned shape,Rect box) {
        shapes[shape]=box;
        covered=unite(covered,box);
        samples+=box.area();
    }

    bool join(const FieldTile &next,unsigned shape_count,std::uint64_t available) {
        if (samples+next.samples>available || intersection(covered,next.covered).area()) return false;
        const auto bounds=unite(covered,next.covered);
        if (bounds.area()!=covered.area()+next.covered.area()) return false;
        for (unsigned i=0;i<shape_count;++i) {
            if (unite(shapes[i],next.shapes[i]).area()!=shapes[i].area()+next.shapes[i].area())
                return false;
        }
        for (unsigned i=0;i<shape_count;++i) shapes[i]=unite(shapes[i],next.shapes[i]);
        samples+=next.samples;
        covered=bounds;
        return true;
    }
};

inline Point delta(Point a, Point b) { return {b.x-a.x,b.y-a.y}; }
inline double norm1(Point a) { return std::abs(a.x)+std::abs(a.y); }
inline double cross(Point a, Point b) { return a.x*b.y-a.y*b.x; }

inline bool disjoint(const Footprint &a, const Footprint &b) {
    const auto &x=a.bounds;
    const auto &y=b.bounds;
    if (x.x+x.w<=y.x || y.x+y.w<=x.x || x.y+x.h<=y.y || y.y+y.h<=x.y) return true;
    // Do not reason about the shared edges or precision of a generated clip
    // vertex. Outside the viewport only the original conservative box is used.
    if (!a.inside || !b.inside) return false;
    const auto pad=std::max(a.error,b.error);
    const auto separated=[pad](const Triangle &p,const Triangle &q) {
        for (unsigned i=0;i<3;++i) {
            const auto u=p[i], v=p[(i+1)%3];
            const auto edge=delta(u,v);
            const double e=norm1(edge);
            if (!e) continue;
            const auto side=[&](Point r) { return cross(edge,delta(u,r)); };
            double lo=side(q[0]), hi=lo;
            for (unsigned j=1;j<3;++j) { lo=std::min(lo,side(q[j])); hi=std::max(hi,side(q[j])); }
            const double opposite=side(p[(i+2)%3]), margin=2*pad*e;
            // The fixed axis separates both triangles even after each
            // endpoint moves within the certified error on each axis.
            if (lo>std::max(opposite,0.0)+margin || hi<std::min(opposite,0.0)-margin) return true;
            for (unsigned j=0;j<3;++j) {
                const auto s=q[j], t=q[(j+1)%3];
                if (!((u==s && v==t) || (u==t && v==s))) continue;
                const auto w=q[(j+2)%3];
                const auto other=side(w);
                // The exact same unclipped, invariant vertex positions
                // produce one raster edge. Top-left ownership is exclusive
                // when the third vertices stay on opposite sides. Bound
                // all three terms of cross(edge+dE, vertex+dV).
                const auto stable=[&](Point r, double value) {
                    return std::abs(value)>2*pad*(e+norm1(delta(u,r)))+8*pad*pad;
                };
                if ((opposite<0)!=(other<0) && stable(p[(i+2)%3],opposite) && stable(w,other)) return true;
            }
        }
        return false;
    };
    return separated(a.xy,b.xy) || separated(b.xy,a.xy);
}

}
