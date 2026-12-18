#pragma once
#include "native_raster_state.hpp"

#include "at1_scene_source.hpp"
#include "native_pc_material.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ps2::renderer::gpu::hw::qmap_alpha_support {

using Point=std::array<double,2>;
using UvQuad=std::array<std::array<float,2>,4>;

inline UvQuad source_uv(const scene_source::WorldGeometry &geometry) noexcept {
    if (geometry.topology==scene_source::WorldTopology::rectangle) {
        const auto &a=geometry.vertex(0).uv,&b=geometry.vertex(1).uv;
        return {a,std::array{b[0],a[1]},std::array{a[0],b[1]},b};
    }
    return {geometry.vertex(0).uv,geometry.vertex(1).uv,
            geometry.vertex(2).uv,geometry.vertex(3).uv};
}

struct Bounds {
    Point low{},high{};
    double area() const noexcept {return (high[0]-low[0])*(high[1]-low[1]);}
    bool operator==(const Bounds &) const = default;
};

// Two UV regions retain the gap between groups of nonzero bilinear taps.
// Each region includes its own filtering halo at the partition boundary.
struct AtlasFootprint {
    std::array<Bounds,2> regions{};
    unsigned count{};
    Bounds bounds() const noexcept {
        if(count<2)return regions.front();
        return {{std::min(regions[0].low[0],regions[1].low[0]),std::min(regions[0].low[1],regions[1].low[1])},
                {std::max(regions[0].high[0],regions[1].high[0]),std::max(regions[0].high[1],regions[1].high[1])}};
    }
};

struct AddressAxis {
    unsigned extent{},mode{},low{},high{};
    auto operator<=>(const AddressAxis &) const = default;

    unsigned address(int coordinate,unsigned physical) const noexcept {
        switch(mode) {
        case 0: return std::min(unsigned(coordinate)&(extent-1),physical-1);
        case 1: return unsigned(std::clamp(coordinate,0,int(std::min(extent,physical)-1)));
        case 2: return std::min(unsigned(std::clamp(coordinate,int(low),int(high))),physical-1);
        default: return std::min((unsigned(coordinate)&low)|high,physical-1);
        }
    }
};

struct Chart {
    std::array<float,4> extrema{}; // min U/V, max U/V
    std::array<AddressAxis,2> axes{};
    auto operator<=>(const Chart &) const = default;
};

inline bool zero_opacity_is_inert(const pc_material::AuthoredRaster &raster) noexcept {
    return raster.color_mask==7 && !raster.partial_mask && raster.blends_rgb() &&
        raster.blend_a==0 && raster.blend_b==1 && raster.blend_c==0 && raster.blend_d==1 &&
        raster.alpha==pc_material::AlphaCompare::greater_equal && raster.reference>0 && raster.alpha_fail==1 &&
        (raster.texture_opacity==pc_material::TextureOpacity::modulate ||
         raster.texture_opacity==pc_material::TextureOpacity::replace);
}

inline std::optional<Chart> authored_chart(const std::uint32_t *setup,const UvQuad &uv) noexcept {
    constexpr unsigned textured_fixed_linear=2u|16u|16384u;
    // Alternate source sampling, anisotropic footprints and mip selection
    // require a different footprint. This chart describes only mip 0 and
    // its original four bilinear taps.
    constexpr unsigned continuous_rectangle=4u|262144u; // bounds for point sampling only
    if((setup[0]&textured_fixed_linear)!=textured_fixed_linear ||
       (setup[raster_word::source_flags] && setup[raster_word::source_flags]!=continuous_rectangle) || setup[raster_word::mip_policy])return {};
    Chart chart;
    for(unsigned axis=0;axis<2;++axis) {
        const auto exponent=(setup[15]>>(axis*8))&255u;
        if(exponent>11)return {};
        auto &address=chart.axes[axis];
        address={1u<<exponent,(setup[7]>>(24+axis*2))&3u,setup[18+axis]&65535u,setup[18+axis]>>16};
        if(address.mode==2 && address.low>address.high)return {};
        auto first=uv.front()[axis],last=first;
        for(const auto &point:uv) {
            if(!(point[axis]>=-4096.f && point[axis]<=4096.f))return {};
            first=std::min(first,point[axis]);
            last=std::max(last,point[axis]);
        }
        if(first==last)return {};
        chart.extrema[axis]=first;
        chart.extrema[axis+2]=last;
    }
    return chart;
}

// Uploaded RGBA owns this bit plane for its actual palette, TEXA and AEM
// revision. A chart whose image lease expires cannot reuse another palette's
// support. Only zero vs. nonzero is required for conservative geometry.
class Image {
    static constexpr unsigned chart_limit=256;
    // Fractional UV changes can move a chart's edges while preserving every
    // bilinear tap. Cache the untrimmed texel footprint, not its first crop.
    struct ScanKey {
        std::array<int,2> low{},high{};
        std::array<AddressAxis,2> axes;
        auto operator<=>(const ScanKey &) const = default;
    };
public:
    static std::size_t retention_limit(unsigned width,unsigned height) noexcept {
        if(!width || !height || std::uint64_t(width)*height>(1u<<20))return 0;
        // Include the complete future chart working set and tree links, not
        // just today's bit plane. Required live consumers own excess work.
        return sizeof(Image)+((std::size_t(width)*height+63)/64)*sizeof(std::uint64_t)+
            chart_limit*(sizeof(ScanKey)+sizeof(std::optional<AtlasFootprint>)+4*sizeof(void *));
    }
    bool allocate(unsigned width,unsigned height) {
        charts_.clear();
        nonzero_.clear();
        if(!width || !height || std::uint64_t(width)*height>(1u<<20))return false;
        width_=width;height_=height;
        nonzero_.resize((std::size_t(width)*height+63)/64);
        return true;
    }

    void set_nonzero(std::size_t pixel) noexcept {
        nonzero_[pixel/64]|=std::uint64_t(1)<<(pixel%64);
    }

    std::optional<AtlasFootprint> support(const Chart &chart) const {
        if(nonzero_.empty())return {};
        ScanKey key{{},{},chart.axes};
        for(unsigned axis=0;axis<2;++axis) {
            key.low[axis]=int(std::floor(chart.extrema[axis]-.5f))-1;
            key.high[axis]=int(std::floor(chart.extrema[axis+2]-.5f))+1;
        }
        std::optional<AtlasFootprint> taps;
        if(const auto prior=charts_.find(key);prior!=charts_.end())taps=prior->second;
        else {
            taps=scan(key);
            if(charts_.size()<chart_limit)charts_.emplace(key,taps);
        }
        if(!taps)return {};
        AtlasFootprint result;
        for(unsigned i=0;i<taps->count;++i) {
            auto region=taps->regions[i];
            for(unsigned axis=0;axis<2;++axis) {
                region.low[axis]=std::max(double(chart.extrema[axis]),region.low[axis]);
                region.high[axis]=std::min(double(chart.extrema[axis+2]),region.high[axis]);
            }
            if(region.low[0]<=region.high[0] && region.low[1]<=region.high[1])
                result.regions[result.count++]=region;
        }
        return result;
    }

private:
    // Return offsets relative to the first texel. Rows are packed without
    // padding, so the first and last word can also contain a neighboring row.
    std::optional<std::pair<std::size_t,std::size_t>> occupied_edges(
            std::size_t left,std::size_t right) const noexcept {
        const auto head=left/64,tail=right/64;
        const auto bits=[&](std::size_t word) {
            auto value=nonzero_[word];
            if(word==head)value&=UINT64_MAX<<(left%64);
            if(word==tail)value&=UINT64_MAX>>(63-right%64);
            return value;
        };
        auto first=head;
        while(first<=tail && !bits(first))++first;
        if(first>tail)return {};
        auto last=tail;
        while(!bits(last))--last;
        return std::pair{64*first+std::countr_zero(bits(first))-left,
                         64*last+63-std::countl_zero(bits(last))-left};
    }

    std::optional<AtlasFootprint> scan(const ScanKey &chart) const {
        // Include neighboring cells at the authored UV boundary and carry a
        // further half-texel halo into the projected chart. Any uncertainty
        // at a texel center enlarges raster support.
        const auto &low=chart.low,&high=chart.high;
        if(std::uint64_t(high[0]-low[0]+1)*(high[1]-low[1]+1)>(1u<<20))return {};
        // Along a chart, adjacent taps normally address adjacent texels. Split
        // at wrap/mask discontinuities and collapse repeated clamp-edge taps.
        struct Span { int begin,end; unsigned left,right; };
        std::vector<Span> spans;
        for(int x=low[0];x<=high[0]+1;++x) {
            const unsigned texel=chart.axes[0].address(x,width_);
            if(!spans.empty()) {
                auto &span=spans.back();
                const bool constant=span.left==span.right && texel==span.right;
                const bool adjacent=span.right-span.left==unsigned(span.end-span.begin) &&
                    texel==span.right+1;
                if(constant || adjacent) {
                    span.end=x;span.right=texel;
                    continue;
                }
            }
            spans.push_back({x,x,texel,texel});
        }

        struct Range { std::array<int,2> first,last; };
        const Range empty{{high[0]+1,high[1]+1},{low[0]-1,low[1]-1}};
        std::array ranges{empty,empty};
        const int middle=low[1]+(high[1]-low[1]+2)/2;
        for(int y=low[1];y<=high[1]+1;++y) {
            auto &[first,last]=ranges[y>=middle];
            const auto row=std::size_t(chart.axes[1].address(y,height_))*width_;
            for(const auto &span:spans) {
                const auto edges=occupied_edges(row+span.left,row+span.right);
                if(!edges)continue;
                const int start=span.begin+int(edges->first);
                const int end=span.left==span.right ? span.end : span.begin+int(edges->second);
                // One nonzero texel supports each bilinear cell which taps it.
                first[0]=std::min(first[0],std::max(low[0],start-1));
                last[0]=std::max(last[0],std::min(high[0],end));
                first[1]=std::min(first[1],std::max(low[1],y-1));
                last[1]=std::max(last[1],std::min(high[1],y));
            }
        }
        AtlasFootprint result;
        for(const auto &[first,last]:ranges) {
            if(first[0]>last[0])continue;
            result.regions[result.count++]={{double(first[0]),double(first[1])},
                                            {double(last[0]+2),double(last[1]+2)}};
        }
        return result;
    }

    unsigned width_{},height_{};
    std::vector<std::uint64_t> nonzero_;
    mutable std::map<ScanKey,std::optional<AtlasFootprint>> charts_;
};

inline double cross(const Point &a,const Point &b,const Point &p) noexcept {
    return (b[0]-a[0])*(p[1]-a[1])-(b[1]-a[1])*(p[0]-a[0]);
}

struct LocalFootprint {
    Bounds support;
    Bounds original;
};

// A signed UV chart also covers Type 51 mirrors and irregular quads. Clip
// each original triangle before mapping to the asset's local XY footprint.
inline std::optional<LocalFootprint> local_bounds(const scene_source::WorldGeometry &geometry,
        const UvQuad &uv,const Bounds &support,bool trim_only=true) noexcept {
    using Topology=scene_source::WorldTopology;
    const bool rectangle=geometry.topology==Topology::rectangle && geometry.count==2;
    if((!rectangle && (geometry.topology!=Topology::strip || geometry.count!=4)) || geometry.guard_count)return {};
    Bounds original{{INFINITY,INFINITY},{-INFINITY,-INFINITY}};
    Bounds result=original;
    std::array<Point,4> positions;
    for(unsigned i=0;i<4;++i) {
        // Sprite triangles are expanded from opposite corners by selecting
        // X and Y independently, just like their authored FST coordinates.
        const auto &x=geometry.vertex(rectangle ? i&1u : i).local;
        const auto &y=geometry.vertex(rectangle ? i>>1u : i).local;
        if(x[3]!=1.f || y[3]!=1.f || !(std::abs(x[0])<=0x1p14f && std::abs(y[1])<=0x1p14f))return {};
        positions[i]={x[0],y[1]};
        for(unsigned axis=0;axis<2;++axis) {
            original.low[axis]=std::min(original.low[axis],positions[i][axis]);
            original.high[axis]=std::max(original.high[axis],positions[i][axis]);
        }
    }
    constexpr std::array triangles{std::array{0u,1u,2u},std::array{1u,2u,3u}};
    bool occupied=false;
    for(const auto &triangle:triangles) {
        std::array<Point,3> points;
        for(unsigned i=0;i<3;++i)points[i]={uv[triangle[i]][0],uv[triangle[i]][1]};
        const auto determinant=cross(points[0],points[1],points[2]);
        if(std::abs(determinant)<1.)return {};
        // A triangle clipped by four half-planes has at most seven corners.
        std::array<Point,8> polygon{points[0],points[1],points[2]},scratch;
        unsigned count=3;
        for(unsigned edge=0;edge<4 && count;++edge) {
            const unsigned axis=edge%2;
            const auto boundary=edge<2 ? support.low[axis] : support.high[axis];
            const auto inside=[&](const Point &p) {return edge<2 ? p[axis]>=boundary : p[axis]<=boundary;};
            unsigned next=0;
            for(unsigned i=0;i<count;++i) {
                const auto &p=polygon[i],&q=polygon[(i+1)%count];
                const bool keep=inside(p),keep_next=inside(q);
                if(keep)scratch[next++]=p;
                if(keep!=keep_next && p[axis]!=boundary && q[axis]!=boundary) {
                    Point crossing;
                    crossing[axis]=boundary;
                    crossing[1-axis]=std::lerp(p[1-axis],q[1-axis],(boundary-p[axis])/(q[axis]-p[axis]));
                    scratch[next++]=crossing;
                }
            }
            std::copy_n(scratch.begin(),next,polygon.begin());
            count=next;
        }
        for(unsigned i=0;i<count;++i) {
            const auto b=cross(points[2],points[0],polygon[i])/determinant;
            const auto c=cross(points[0],points[1],polygon[i])/determinant;
            for(unsigned axis=0;axis<2;++axis) {
                const double x=positions[triangle[0]][axis];
                const double y=positions[triangle[1]][axis];
                const double z=positions[triangle[2]][axis];
                const auto projected=x+(y-x)*b+(z-x)*c;
                result.low[axis]=std::min(result.low[axis],projected);
                result.high[axis]=std::max(result.high[axis],projected);
            }
            occupied=true;
        }
    }
    // A small margin does not pay for changing scissor per placement.
    if(!occupied || (trim_only && !(result.area()<=original.area()*.875)))return {};
    return LocalFootprint{result,original};
}

struct LocalCoverage {
    LocalFootprint outer;
    std::array<Bounds,2> regions;
    unsigned count{};
};

inline std::optional<LocalCoverage> local_coverage(const scene_source::WorldGeometry &geometry,
        const UvQuad &uv,const AtlasFootprint &atlas) noexcept {
    if(geometry.guard_count)return {};
    if(!atlas.count)return LocalCoverage{};
    const auto outer=local_bounds(geometry,uv,atlas.bounds(),false);
    if(!outer)return {};
    LocalCoverage coverage{*outer,{},1};
    if(atlas.count==2) {
        double area=0;
        for(unsigned i=0;i<2;++i) {
            auto part=local_bounds(geometry,uv,atlas.regions[i],false);
            if(!part)break;
            coverage.regions[i]=part->support;
            area+=part->support.area();
            if(i==1 && area<outer->support.area()*.875)coverage.count=2;
        }
    }
    if(coverage.count==1 && outer->support.area()>outer->original.area()*.875)return {};
    return coverage;
}

using Scissor=std::array<std::uint32_t,4>;

// The admitted billboard has identity axes and a constant W camera. Its
// original raster triangles each differ from the continuous projection by at
// most one 12.4 sample step at a corner. Expand for float evaluation and fixed
// conversion in logical space, then include a full physical pixel per edge.
inline Scissor project(const LocalFootprint &footprint,const scene_source::Vector &anchor,
        const scene_source::Camera &camera,const std::array<float,4> &rect,
        float physical_width,const std::array<float,4> &origin,Scissor scissor) noexcept {
    const auto &p=camera.projection;
    const auto &v=camera.view;
    const auto &bounds=footprint.support;
    if(anchor[3]!=1.f || p[0][1]!=0.f || p[1][0]!=0.f || p[2][0]!=0.f || p[2][1]!=0.f ||
       p[0][3]!=0.f || p[1][3]!=0.f || p[2][3]!=0.f || p[3][3]!=1024.f ||
       v[0][3]!=0.f || v[1][3]!=0.f || v[2][3]!=0.f || v[3][3]!=1.f ||
       !(p[0][0]>0.f && p[1][1]>0.f && rect[3]>0.f && rect[3]<=1.f))return scissor;
    Scissor cropped=scissor;
    for(unsigned axis=0;axis<2;++axis) {
        double camera_position=0,absolute=0;
        for(unsigned basis=0;basis<4;++basis) {
            const auto operand=double(v[basis][axis])*anchor[basis];
            camera_position+=operand;
            absolute+=std::abs(operand);
        }
        const auto scale=double(p[axis][axis]);
        const auto &original=footprint.original;
        const auto magnitude=std::max(std::abs(original.low[axis]),std::abs(original.high[axis]));
        // This bound keeps float32 projection errors below 1/16 logical
        // pixel even if the shader's products and sums round separately.
        if(!(scale*(absolute+magnitude)+std::abs(p[3][axis])<=0x1p24) ||
           !(rect[axis]>0.f && rect[axis]<=0x1p16f && std::abs(origin[axis])<=65535.f))return scissor;
        const auto density=axis ? double(rect[2])/rect[1] : double(physical_width)/rect[0];
        if(!(density>0. && density<=32.))return scissor;
        const auto screen=[&](double value) {
            auto logical=(scale*(value+camera_position)+p[3][axis])/1024.-origin[axis]/16.;
            if(!axis)logical=(logical-rect[0]*.5)*rect[3]+rect[0]*.5;
            return logical;
        };
        const auto first=std::max(double(scissor[axis]),std::floor((screen(bounds.low[axis])-.25)*density)-1);
        const auto last=std::min(double(scissor[axis])+scissor[axis+2],
                                 std::ceil((screen(bounds.high[axis])+.25)*density)+1);
        if(last<=first) {
            cropped[axis+2]=0;
            continue;
        }
        // A scissor that only encloses a smaller viewport or a subpixel
        // margin has no raster benefit. Keep the existing dynamic state.
        const auto visible_first=std::max(double(scissor[axis]),std::ceil((screen(original.low[axis])+.25)*density)+1);
        const auto visible_last=std::min(double(scissor[axis])+scissor[axis+2],
                                         std::floor((screen(original.high[axis])-.25)*density)-1);
        if(visible_last<=visible_first || (first<=visible_first && last>=visible_last))continue;
        cropped[axis]=std::uint32_t(first);
        cropped[axis+2]=std::uint32_t(last-first);
    }
    return cropped;
}

// Each row of samples has a single owner, even where filtering halos or a
// mirrored chart make the projected regions overlap. Rasterize the original
// triangles with native scissors, preserving edge rules and interpolation.
struct RasterCoverage {
    std::array<Scissor,3> strips{};
    unsigned count{};
};

inline RasterCoverage raster_coverage(Scissor first,Scissor second,Scissor outer) noexcept {
    if(!first[2] || !first[3])return {{second},unsigned(second[2] && second[3])};
    if(!second[2] || !second[3])return {{first},1};
    std::array rows{first[1],first[1]+first[3],second[1],second[1]+second[3]};
    std::sort(rows.begin(),rows.end());
    RasterCoverage result;
    std::uint64_t area=0;
    for(unsigned i=1;i<rows.size();++i) {
        auto y=rows[i-1],height=rows[i]-y;
        if(!height)continue;
        bool a=y>=first[1] && y<first[1]+first[3],b=y>=second[1] && y<second[1]+second[3];
        if(!a && !b)continue;
        const auto left=a && b ? std::min(first[0],second[0]) : (a ? first[0] : second[0]);
        const auto right=a && b ? std::max(first[0]+first[2],second[0]+second[2]) :
            (a ? first[0]+first[2] : second[0]+second[2]);
        area+=std::uint64_t(right-left)*height;
        if(result.count) {
            auto &prior=result.strips[result.count-1];
            if(prior[0]==left && prior[2]==right-left && prior[1]+prior[3]==y) {
                prior[3]+=height;
                continue;
            }
        }
        result.strips[result.count++]={left,y,right-left,height};
    }
    if(area>=std::uint64_t(outer[2])*outer[3])return {{outer},1};
    return result;
}

} // namespace ps2::renderer::gpu::hw::qmap_alpha_support
