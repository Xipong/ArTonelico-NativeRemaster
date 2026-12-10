#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace at1::hse_morph {

// Three intermediate texture cells, prepared from an immutable decoded
// atlas. This is a conservative silhouette warp, not optical flow or
// a screen-space blend. Keep source GS opacity (0 or 128) and texel colors.
using Pixel=std::uint32_t;
struct Cell {
    unsigned x{},y{},w{},h{};
    bool operator==(const Cell &) const=default;
};
struct Atlas {
    std::vector<Pixel> words;
    std::array<std::array<unsigned,2>,3> origin{};
};
namespace detail {
struct Run {unsigned first{},end{};};
struct Row {
    std::array<Run,4> runs{};
    unsigned count{};
};
struct Mask {
    std::vector<Row> rows;
    unsigned top{},bottom{},area{};
};
inline bool inside(Cell c,unsigned w,unsigned h) noexcept {
    return c.x>0 && c.y>0 && c.w>=4 && c.h>=4 && c.x<w && c.y<h &&
        c.w<w-c.x && c.h<h-c.y;
}
inline std::optional<Mask> inspect(std::span<const Pixel> pixels,unsigned stride,Cell c) {
    // Refuse ambiguous bleed across packed source cells, partial alpha,
    // empty silhouettes and rows whose topology cannot be paired.
    for(unsigned y=c.y-1;y<=c.y+c.h;++y)
        for(unsigned x=c.x-1;x<=c.x+c.w;++x)
            if((x==c.x-1 || y==c.y-1 || x==c.x+c.w || y==c.y+c.h) &&
               (pixels[std::size_t(y)*stride+x]>>24))return {};
    Mask mask;mask.top=c.h;mask.rows.resize(c.h);
    for(unsigned y=0;y<c.h;++y) {
        auto &row=mask.rows[y];
        const auto source=pixels.subspan(std::size_t(c.y+y)*stride+c.x,c.w);
        for(unsigned x=0;x<c.w;) {
            const auto alpha=source[x]>>24;
            if(alpha==0) {++x;continue;}
            if(alpha!=128 || row.count==row.runs.size())return {};
            const auto first=x;
            while(x<c.w && (source[x]>>24)==128)++x;
            row.runs[row.count++]={first,x};
            mask.area+=x-first;
        }
        if(row.count) {mask.top=std::min(mask.top,y);mask.bottom=y+1;}
    }
    if(mask.area<8 || mask.bottom<=mask.top)return {};
    for(unsigned y=mask.top;y<mask.bottom;++y)if(!mask.rows[y].count)return {};
    return mask;
}
inline unsigned row_at(const Mask &mask,double t) noexcept {
    return std::min(mask.bottom-1,mask.top+unsigned(t*(mask.bottom-mask.top)));
}
inline unsigned column_at(Run run,double t) noexcept {
    return std::min(run.end-1,run.first+unsigned(std::clamp(t,0.,1.)*(run.end-run.first)));
}
inline unsigned color_distance(Pixel a,Pixel b) noexcept {
    unsigned sum=0;
    for(unsigned shift=0;shift<24;shift+=8)
        sum+=unsigned(std::abs(int((a>>shift)&255)-int((b>>shift)&255)));
    return sum;
}
inline Pixel mix_ink(Pixel a,Pixel b,double t) noexcept {
    Pixel out=0x80000000u;
    for(unsigned shift=0;shift<24;shift+=8)
        out|=unsigned(std::lround(std::lerp(double((a>>shift)&255),double((b>>shift)&255),t)))<<shift;
    return out;
}
} // namespace detail

inline std::optional<Atlas> prepare(std::span<const Pixel> pixels,unsigned width,unsigned height,Cell a,Cell b) {
    using namespace detail;
    if(!width || !height || width>256 || height>256 || pixels.size()!=std::size_t(width)*height ||
       a==b || a.w!=b.w || a.h!=b.h || !inside(a,width,height) || !inside(b,width,height) ||
       2*(a.w+2)>width || 2*(a.h+2)>height)return {};
    const auto left=inspect(pixels,width,a),right=inspect(pixels,width,b);
    if(!left || !right || std::max(left->area,right->area)>2*std::min(left->area,right->area))return {};
    const auto ink=[&](Cell cell,unsigned x,unsigned y){return pixels[std::size_t(cell.y+y)*width+cell.x+x];};
    // Match vertical rank and ordered opaque runs. Verify topology and
    // color evidence before generating any intermediate atlas. A repeated
    // limb or different silhouette topology remains an authored cut.
    std::uint64_t error=0,samples=0;
    const auto rows=std::max(left->bottom-left->top,right->bottom-right->top);
    // Inspect the union of both normalized row boundary grids, not only
    // one sampled grid: every mapping used by a generated row is verified.
    for(unsigned side=0;side<2;++side) {
        const auto &mask=side ? *right : *left;
        const auto count=mask.bottom-mask.top;
        for(unsigned y=0;y<=count;++y) {
            const double t=double(y)/count;
            for(const auto fraction:{t,std::nextafter(t,0.)}) {
                if(fraction<0 || fraction>=1)continue;
                if(left->rows[row_at(*left,fraction)].count!=right->rows[row_at(*right,fraction)].count)return {};
            }
        }
    }
    for(unsigned y=0;y<rows;++y) {
        const double t=(y+.5)/rows;
        const auto ya=row_at(*left,t),yb=row_at(*right,t);
        const auto &la=left->rows[ya],&lb=right->rows[yb];
        if(la.count!=lb.count)return {};
        for(unsigned run=0;run<la.count;++run) {
            const auto ra=la.runs[run],rb=lb.runs[run];
            const unsigned columns=std::max(ra.end-ra.first,rb.end-rb.first);
            for(unsigned x=0;x<columns;++x) {
                const double u=(x+.5)/columns;
                error+=color_distance(ink(a,column_at(ra,u),ya),ink(b,column_at(rb,u),yb));
                ++samples;
            }
        }
    }
    if(!samples || error>samples*3*40)return {};
    Atlas out;out.words.resize(pixels.size());
    out.origin={{{1,1},{a.w+3,1},{1,a.h+3}}};
    for(unsigned phase=0;phase<3;++phase) {
        const double t=(phase+1)*.25;
        const auto top=std::lerp(double(left->top),double(right->top),t);
        const auto bottom=std::lerp(double(left->bottom),double(right->bottom),t);
        const auto [ox,oy]=out.origin[phase];
        for(unsigned y=0;y<a.h;++y) {
            if(y+.5<top || y+.5>=bottom)continue;
            const auto v=(y+.5-top)/(bottom-top);
            const auto ya=row_at(*left,v),yb=row_at(*right,v);
            const auto &la=left->rows[ya],&lb=right->rows[yb];
            if(la.count!=lb.count)return {};
            for(unsigned run=0;run<la.count;++run) {
                const auto ra=la.runs[run],rb=lb.runs[run];
                const auto l=std::lerp(double(ra.first),double(rb.first),t);
                const auto r=std::lerp(double(ra.end),double(rb.end),t);
                for(unsigned x=0;x<a.w;++x) {
                    if(x+.5<l || x+.5>=r)continue;
                    const auto u=(x+.5-l)/(r-l);
                    out.words[std::size_t(oy+y)*width+ox+x]=mix_ink(
                        ink(a,column_at(ra,u),ya),ink(b,column_at(rb,u),yb),t);
                }
            }
        }
    }
    return out;
}

// Interior phases are discrete texture assets; use the nearest prepared
// quarter phase without activating the next source cell before its event.
inline unsigned phase(std::int64_t begin,std::int64_t end,std::int64_t time) noexcept {
    if(begin>=end || time<=begin || time>=end)return 0;
    return std::min(3u,unsigned(.5+4.*double(time-begin)/double(end-begin)));
}
} // namespace at1::hse_morph
