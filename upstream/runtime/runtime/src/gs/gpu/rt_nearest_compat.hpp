#pragma once
#include <cstdint>
#include <initializer_list>
#include <numeric>

// GS fixed16-to-native-sample compatibility boundary. This header owns only
// bounded integer coordinate conversion, not GS registers, VRAM, texture
// formats, command packing, GPU resources or presentation policy.
// Keep the existing domain limits: this is not a general native scene API.
// source_inside requires an Axis admitted by axis(), the same scale and a
// nonnegative pixel span within the admitted range. The caller owns that proof.
namespace ps2::gs::compat::rt_nearest {
struct Axis { std::int32_t base{}, pixel{}, sample{}, denominator{}; };
// Original fixed16 screen/UV endpoints. Output coordinate is a native source
// sample index, not a console texel or a resampled presentation coordinate.
inline bool axis(int screen0, int screen1, unsigned uv0, unsigned uv1,
                 int low, int high, unsigned scale, Axis &out) {
    if (scale<2 || scale>6 || uv0>16383 || uv1>16383 || low<0 || high<low || high>2047 ||
        screen0 < -65535 || screen0>65535 || screen1 < -65535 || screen1>65535 || screen0==screen1) return false;
    // P=(2*S*x+2*sub+1-S)/(2*S) is the existing sample centre.
    // Native source index = floor(S/16 * (U0 + dU*(16*P-X0)/dX)).
    // Keep the entire expression rational, including exact ties at S=3/5.
    const std::int64_t s=scale, delta=std::int64_t(screen1)-screen0, du=std::int64_t(uv1)-uv0;
    std::int64_t d=32*delta;
    std::int64_t b=2*s*delta*uv0 + du*(32*s*low+16*(1-s)-2*s*screen0);
    std::int64_t p=32*s*du, k=32*du;
    if(d<0){d=-d;b=-b;p=-p;k=-k;}
    const auto gcd=std::gcd(std::gcd(b,p),std::gcd(k,d)); b/=gcd;p/=gcd;k/=gcd;d/=gcd;
    const auto fits=[](std::int64_t n){return n>=INT32_MIN && n<=INT32_MAX;};
    if(!fits(b)||!fits(p)||!fits(k)||!fits(d)||!fits(p*(high-low))||!fits(k*(scale-1))) return false;
    for(int x:{0,high-low})for(unsigned sub:{0u,scale-1})
        if(!fits(b+p*x)||!fits(b+p*x+k*sub)) return false;
    out={std::int32_t(b),std::int32_t(p),std::int32_t(k),std::int32_t(d)};return true;
}

inline bool source_inside(const Axis &a, int pixels, unsigned scale, unsigned extent, int lo, int hi) {
    if(!extent || extent>2048 || lo<0 || hi<lo) return false;
    for(int x:{0,pixels})for(unsigned k:{0u,scale-1}) {
        const std::int64_t n=std::int64_t(a.base)+std::int64_t(a.pixel)*x+std::int64_t(a.sample)*k;
        const auto q=n/a.denominator-(n%a.denominator<0);
        if(q<0 || q>=std::int64_t(extent)*scale || q/scale<lo || q/scale>hi) return false;
    }
    return true;
}
}
