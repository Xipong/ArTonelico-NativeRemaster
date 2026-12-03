#pragma once
#include <array>
#include <cmath>

namespace ps2::renderer::gpu::hw::qmap_quad_coverage {

using Vector=std::array<float,4>;
using Matrix=std::array<Vector,4>;
struct ClipTranslation {
    std::array<double,3> value{},error{};
    bool valid=true;
};

// This certificate only covers the identity-model World field vertex path.
// GPU rasterization still owns the vertices. Open intervals prove whether
// changing the order of the two coverage gates can ever reorder a pixel.
class Projection {
    struct Row {std::array<double,4> value{},error{};};
    struct Point {std::array<double,2> xy{},error{};};
    std::array<Row,3> rows_;
    bool valid_{};

    // Bound a four-term f32 dot product and the viewport arithmetic. Division
    // permits 2.5 ulps in WGSL. The absolute guard covers flushed subnormals.
    static constexpr double arithmetic=0x1p-16,small=0x1p-40;

    static double side(const Point &a,const Point &b,const Point &c) noexcept {
        const double x=b.xy[0]-a.xy[0],y=b.xy[1]-a.xy[1];
        const double u=c.xy[0]-a.xy[0],v=c.xy[1]-a.xy[1];
        const double ex=a.error[0]+b.error[0],ey=a.error[1]+b.error[1];
        const double eu=a.error[0]+c.error[0],ev=a.error[1]+c.error[1];
        const double area=x*v-y*u;
        const double uncertainty=(std::abs(x)+ex)*ev+std::abs(v)*ex+
            (std::abs(y)+ey)*eu+std::abs(u)*ey+small;
        return std::abs(area)>uncertainty ? area : 0.;
    }

public:
    Projection()=default;
    Projection(const Matrix &view,const Matrix &projection) noexcept {
        for (const auto *matrix:std::array{&view,&projection}) for (const auto &column:*matrix)
            for (float v:column) if (!(std::abs(v)<=0x1p24f)) return;
        constexpr unsigned rows[]{0,1,3};
        for (unsigned i=0;i<3;++i) for (unsigned col=0;col<4;++col) {
            double coefficient=0,magnitude=0;
            for (unsigned k=0;k<4;++k) {
                const double term=double(projection[k][rows[i]])*view[col][k];
                coefficient+=term;
                magnitude+=std::abs(term);
            }
            rows_[i].value[col]=coefficient;
            // P*V rounding plus the subsequent dot product's rounding.
            rows_[i].error[col]=arithmetic*(magnitude+std::abs(coefficient))+small;
        }
        valid_=true;
    }

    ClipTranslation transform_anchor(const Vector &anchor) const noexcept {
        const std::array magnitude{std::abs(double(anchor[0])),std::abs(double(anchor[1])),
            std::abs(double(anchor[2])),std::abs(double(anchor[3]))};
        if (!valid_ || !(magnitude[0]<=0x1p24 && magnitude[1]<=0x1p24 &&
                         magnitude[2]<=0x1p24 && magnitude[3]<=0x1p24)) return {{},{},false};
        ClipTranslation clip;
        for (unsigned axis=0;axis<3;++axis) {
            const auto &r=rows_[axis];
            clip.value[axis]=r.value[0]*anchor[0]+r.value[1]*anchor[1]+r.value[2]*anchor[2]+r.value[3]*anchor[3];
            // The shader first multiplies V*anchor and then P by that
            // result. Summing the absolute P*V products before multiplying
            // by each absolute anchor component bounds either grouping.
            clip.error[axis]=r.error[0]*magnitude[0]+r.error[1]*magnitude[1]+
                r.error[2]*magnitude[2]+r.error[3]*magnitude[3]+arithmetic*std::abs(clip.value[axis]);
        }
        return clip;
    }

    bool disjoint(const std::array<Vector,4> &quad,const std::array<float,4> &rect,
                  const std::array<float,2> &origin,float width,const ClipTranslation &anchor={}) const noexcept {
        if (!valid_ || !anchor.valid || !(rect[0]>0 && rect[1]>0 && rect[2]>0 && rect[3]>0 && width>0)) return false;
        const std::array<double,2> density{double(width)/rect[0],double(rect[2])/rect[1]};
        const std::array<double,2> aperture{rect[3],1.};
        const std::array<double,2> extent{width,rect[2]};
        std::array<Point,4> projected{};
        for (unsigned i=0;i<4;++i) {
            const auto &p=quad[i];
            const std::array magnitude{std::abs(double(p[0])),std::abs(double(p[1])),std::abs(double(p[2]))};
            if (!(p[3]==1.f && magnitude[0]<=0x1p24 && magnitude[1]<=0x1p24 && magnitude[2]<=0x1p24))
                return false;
            std::array<double,3> position{},error{};
            for (unsigned axis=0;axis<3;++axis) {
                const auto &r=rows_[axis];
                position[axis]=r.value[0]*p[0]+r.value[1]*p[1]+r.value[2]*p[2]+r.value[3]+anchor.value[axis];
                error[axis]=r.error[0]*magnitude[0]+r.error[1]*magnitude[1]+r.error[2]*magnitude[2]+r.error[3]+anchor.error[axis];
            }
            const auto w=position[2],w_error=error[2];
            if (!(w>w_error+small)) return false; // no change to the shader's W/clipping branch
            const auto inv_w=1./w,inv_min_w=1./(w-w_error);
            for (unsigned axis=0;axis<2;++axis) {
                const auto q=position[axis]*inv_w,off=double(origin[axis])/16.;
                const auto center=double(rect[axis])*.5;
                const auto logical=(q-off-center)*aperture[axis]+center;
                const auto quotient_error=(error[axis]+std::abs(q)*w_error)*inv_min_w;
                const auto screen_error=(quotient_error+1./16.)*aperture[axis]+
                    arithmetic*((std::abs(q)+std::abs(off)+center)*aperture[axis]+std::abs(logical)+rect[axis]);
                auto &out=projected[i];
                out.xy[axis]=logical*density[axis];
                // GS fixed coordinates truncate to 1/16 logical pixel above.
                // Reserve another 1/8 physical pixel for raster snapping (the
                // Vulkan minimum is four fractional bits, D3D uses eight).
                out.error[axis]=screen_error*density[axis]+1./8.;
                if (!(out.xy[axis]>out.error[axis] && out.xy[axis]+out.error[axis]<extent[axis]))
                    return false; // clipped edges need their original order
            }
        }
        // Strip triangles (0,1,2), (1,2,3) emit identical diagonal endpoints.
        // On opposite sides, the raster fill rule owns each sample once.
        const auto first=side(projected[1],projected[2],projected[0]);
        const auto second=side(projected[1],projected[2],projected[3]);
        return (first>0 && second<0) || (first<0 && second>0);
    }
};

} // namespace ps2::renderer::gpu::hw::qmap_quad_coverage
