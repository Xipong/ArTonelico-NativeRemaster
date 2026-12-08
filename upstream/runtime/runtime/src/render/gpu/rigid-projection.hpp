#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <limits>

namespace rigid_math {

using Vec4=std::array<float,4>;
using Mat4=std::array<Vec4,4>;

template<unsigned Fraction>
inline std::uint32_t model_fixed(float value) {
    static_assert(Fraction==0 || Fraction==4);
    const auto bits=std::bit_cast<std::uint32_t>(value);
    if ((bits&0x7fffffffu)>=((158u-Fraction)<<23u)) return 0x7fffffffu+(bits>>31u);
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(value*static_cast<float>(1u<<Fraction)));
}

inline bool projection_environment() {
    if (!std::numeric_limits<float>::is_iec559 || !std::numeric_limits<double>::is_iec559 ||
        std::fegetround()!=FE_TONEAREST) return false;
    // Bounds must include both gradual underflow and device flush-to-zero.
    // Confirm this recording thread can represent the gradual endpoint.
    volatile float small=std::numeric_limits<float>::denorm_min(),one=1.f;
    return std::bit_cast<std::uint32_t>(small*one)==1u;
}

// Each endpoint includes values produced by binary32 round-to-nearest or
// directed rounding, including implementations that flush denormals to zero.
struct Bounds { float low{},high{}; };
inline bool finite(Bounds a) { return std::isfinite(a.low) && std::isfinite(a.high); }

// Move by one representable value without raising the floating-point
// underflow exception of nextafter. The caller needs only the endpoint.
template<bool Increase>
inline float adjacent(float value) {
    auto bits=std::bit_cast<std::uint32_t>(value);
    if (!(bits&0x7fffffffu)) return std::bit_cast<float>(Increase ? 1u : 0x80000001u);
    return std::bit_cast<float>(bits+(((bits>>31u)!=0)==Increase ? -1u : 1u));
}

inline Bounds outward(double lo,double hi,double low_residual=0.,double high_residual=0.) {
    float l=static_cast<float>(lo),h=static_cast<float>(hi);
    if (l>lo || (l==lo && low_residual<0.)) l=adjacent<false>(l);
    if (h<hi || (h==hi && high_residual>0.)) h=adjacent<true>(h);
    if (l>0.f && l<std::numeric_limits<float>::min()) l=0.f;
    if (h<0.f && h>-std::numeric_limits<float>::min()) h=0.f;
    return {l,h};
}
inline Bounds point(float a) { return outward(a,a); }
inline Bounds mul(Bounds a,Bounds b) {
    // The exact product of two binary32 values fits in binary64.
    const double ac=double(a.low)*b.low,ad=double(a.low)*b.high;
    const double bc=double(a.high)*b.low,bd=double(a.high)*b.high;
    return outward(std::min({ac,ad,bc,bd}),std::max({ac,ad,bc,bd}));
}
inline bool subnormal(float value) {
    const auto bits=std::bit_cast<std::uint32_t>(value)&0x7fffffffu;
    return bits!=0 && bits<0x00800000u;
}
inline Bounds scalar_product(float a,float b) {
    if (subnormal(a) || subnormal(b)) return mul(point(a),point(b));
    const auto exact=double(a)*b;
    return outward(exact,exact);
}
inline Bounds scale(Bounds a,float b) {
    if (subnormal(b)) return mul(a,point(b));
    if (b<0.f) return outward(double(a.high)*b,double(a.low)*b);
    return outward(double(a.low)*b,double(a.high)*b);
}
inline Bounds plus(Bounds a,Bounds b) {
    const auto exact_sum=[](double x,double y) {
        if (std::abs(x)<std::abs(y)) std::swap(x,y);
        const double sum=x+y;
        // FastTwoSum recovers the lost tail when the exponents are far apart.
        return std::array<double,2>{sum,y-(sum-x)};
    };
    const auto lo=exact_sum(a.low,b.low),hi=exact_sum(a.high,b.high);
    return outward(lo[0],hi[0],lo[1],hi[1]);
}
inline Bounds minus(Bounds a,Bounds b) {return plus(a,{-b.high,-b.low});}
inline bool reciprocal(Bounds w,Bounds &out) {
    // SPIR-V specifies a 2.5 ULP bound only for a normal divisor up to
    // 2^126. Reject the zero-crossing and subnormal domains.
    constexpr float maximum=0x1p126f,minimum=0x1p-126f;
    if (!((w.low>=minimum && w.high<=maximum) || (w.low>=-maximum && w.high<=-minimum))) return false;
    const auto limit=[](float operand,int side) {
        const double x=1./double(operand);
        // One ULP of headroom covers rounding of binary64 division and a
        // change of spacing at a binary32 exponent boundary.
        const double ulp=std::bit_cast<double>((std::bit_cast<std::uint64_t>(x)&0x7ff0000000000000ull)-(23ull<<52));
        return x+side*3.5*ulp;
    };
    out=outward(limit(w.high,-1),limit(w.low,1));
    return finite(out);
}

struct ProjectedCorner {
    std::array<Bounds,3> gs;
    Bounds w;
};
inline bool projected_corner(const Mat4 &matrix,const Vec4 &local,ProjectedCorner &out) {
    std::array<Bounds,4> clip;
    for (unsigned row=0;row<4;++row) {
        auto sum=scalar_product(matrix[0][row],local[0]);
        if (!finite(sum)) return false;
        for (unsigned col=1;col<4;++col) {
            const auto term=scalar_product(matrix[col][row],local[col]);
            if (!finite(term)) return false;
            sum=plus(sum,term);
            if (!finite(sum)) return false;
        }
        clip[row]=sum;
    }
    Bounds inverse;
    if (!reciprocal(clip[3],inverse)) return false;
    out.w=clip[3];
    for (unsigned i=0;i<3;++i) {
        out.gs[i]=mul(clip[i],inverse);
        if (!finite(out.gs[i])) return false;
    }
    return true;
}

inline bool packed_position(const ProjectedCorner &corner,std::array<std::uint32_t,3> &codes) {
    for (unsigned i=0;i<3;++i) {
        const auto [lo,hi]=corner.gs[i];
        const auto value=[i](float x) {
            const auto packed=model_fixed<4>(i==2 ? std::max(x,0.f) : x);
            return i==2 ? packed>>4u : packed;
        };
        if (value(lo)!=value(hi)) return false;
        codes[i]=value(lo)&(i==2 ? 0xffffffu : 0xffffu);
    }
    return true;
}

enum class Visibility { outside,inside,uncertain };
inline Visibility triangle_visibility(unsigned flags,unsigned program,const Vec4 &clip,
        const std::array<ProjectedCorner,3> &points) {
    if (!std::ranges::all_of(clip,[](float f){return std::isfinite(f);})) return Visibility::uncertain;
    bool uncertain=false;
    const float limit=std::abs(clip[3]);
    for (const auto &p:points) {
        const std::array tests{scale(minus(p.gs[0],point(2048.f)),clip[0]),
            scale(minus(p.gs[1],point(2048.f)),clip[1]),minus(point(clip[2]),p.w)};
        for (const auto &v:tests) {
            if (!finite(v)) return Visibility::uncertain;
            if (v.low>limit || v.high< -limit) return Visibility::outside;
            uncertain|=v.low< -limit || v.high>limit;
        }
    }
    if ((flags&7u)>=3u && (program==1u || program==2u || program==3u || program==6u || program==9u)) {
        const auto &a=points[0].gs,&b=points[1].gs,&c=points[2].gs;
        auto area=minus(mul(minus(b[0],a[0]),minus(c[1],a[1])),
                        mul(minus(b[1],a[1]),minus(c[0],a[0])));
        if (!finite(area)) return Visibility::uncertain;
        if (flags&256u) area={-area.high,-area.low};
        if (area.high<0.f) return Visibility::outside;
        uncertain|=area.low<0.f;
    }
    return uncertain ? Visibility::uncertain : Visibility::inside;
}
}
