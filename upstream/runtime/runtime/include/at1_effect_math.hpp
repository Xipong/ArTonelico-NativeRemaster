#pragma once

// Numerical values for native effect owners. These operations preserve the
// authored arithmetic, but have no emulated register file, flags, accumulator,
// instruction masks or architectural side effects.
#include "at1_scene_source.hpp"
#include "ps2/fpu.hpp"
#include "ps2/vu.hpp"
#include <array>
#include <bit>
#include <cstdint>

namespace ps2::effect_math {
using Vec=std::array<std::uint32_t,4>;
using Mat=std::array<Vec,4>;
inline Vec from_float(const scene_source::Vector &v) noexcept {
    return std::bit_cast<Vec>(v);
}
inline scene_source::Vector to_float(const Vec &v) noexcept {
    return std::bit_cast<scene_source::Vector>(v);
}
inline Vec from_integer(const Vec &v,int fraction=0) noexcept {
    Vec out;
    for(unsigned i=0;i<4;++i)out[i]=fp::from_fixed(std::bit_cast<std::int32_t>(v[i]),fraction);
    return out;
}
inline Vec add(const Vec &a,const Vec &b) noexcept {
    Vec out;for(unsigned i=0;i<4;++i)out[i]=fp::add(a[i],b[i]);return out;
}
inline Vec sub(const Vec &a,const Vec &b) noexcept {
    Vec out;for(unsigned i=0;i<4;++i)out[i]=fp::sub(a[i],b[i]);return out;
}
inline Vec scale(const Vec &a,std::uint32_t b) noexcept {
    Vec out;for(unsigned i=0;i<4;++i)out[i]=fp::mul(a[i],b);return out;
}
inline Vec transform(const Mat &matrix,const Vec &point) noexcept {
    // Reuse the exact four-lane numerical primitives without their register
    // publication or MAC/status work. Ordinary vertices need one value chain;
    // exceptional exponents retain the scalar arithmetic's exact behavior.
    u32x4 bad{};
    auto lanes=vu::v4::mul(std::bit_cast<u32x4>(matrix[0]),vu::v4::splat(point[0]),bad);
    for(unsigned column=1;column<4;++column)
        lanes=vu::v4::madd(lanes,std::bit_cast<u32x4>(matrix[column]),vu::v4::splat(point[column]),bad);
    if(!vu::v4::tops(bad))return std::bit_cast<Vec>(lanes);
    auto out=scale(matrix[0],point[0]);
    for(unsigned column=1;column<4;++column)out=add(out,scale(matrix[column],point[column]));
    return out;
}
inline Vec cross3(const Vec &a,const Vec &b) noexcept {
    Vec out{};
    for(unsigned i=0;i<3;++i)out[i]=fp::sub(fp::mul(a[(i+1)%3],b[(i+2)%3]),
                                         fp::mul(a[(i+2)%3],b[(i+1)%3]));
    return out;
}
inline Mat multiply(const Mat &a,const Mat &b) noexcept {
    Mat out;for(unsigned i=0;i<4;++i)out[i]=transform(a,b[i]);return out;
}
inline std::uint32_t dot3(const Vec &a,const Vec &b) noexcept {
    return fp::add(fp::add(fp::mul(a[0],b[0]),fp::mul(a[1],b[1])),fp::mul(a[2],b[2]));
}
struct Projected {
    Vec clip{},divided{},integer{};
    std::uint32_t reciprocal{};
};
inline Projected project(const Mat &matrix,const Vec &point) noexcept {
    Projected out;
    out.clip=transform(matrix,point);
    out.reciprocal=fp::div(0x3f800000u,out.clip[3]).value;
    out.divided=out.clip;
    for(unsigned i=0;i<3;++i)out.divided[i]=fp::mul(out.clip[i],out.reciprocal);
    for(unsigned i=0;i<4;++i)out.integer[i]=fp::to_fixed(out.divided[i],i<2?4:0);
    return out;
}
} // namespace ps2::effect_math
