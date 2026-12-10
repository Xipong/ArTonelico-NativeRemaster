#pragma once

// Native shape construction and source-cell bounds. Geometry stays typed
// throughout CPU admission; the native vertex compiler owns GPU expansion.
#include "../renderer.hpp"
#include "native_raster_shape.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Preserve separate multiply/add rounding on every supported compiler target.
#if defined(__clang__)
#define PS2_SETUP_NO_FMA _Pragma("clang fp contract(off)")
#else
#define PS2_SETUP_NO_FMA
#endif

namespace ps2::renderer::gpu::prim_setup {

inline void corner_attrs(hw::ScenePrimitive &shape,int n,const Vertex &v,bool fst,const Vertex *color) {
    const auto &c=color ? *color : v;
    shape.rgba[n]=c.r | (std::uint32_t(c.g)<<8) | (std::uint32_t(c.b)<<16) | (std::uint32_t(c.a)<<24);
    shape.stq[n]={fst ? float(v.u) : v.s,fst ? float(v.v) : v.t,fst ? 1.f : v.q};
    shape.fog[n]=v.f;
}

namespace vec {
typedef float F4 __attribute__((vector_size(16)));
typedef std::int32_t I4 __attribute__((vector_size(16)));
typedef std::uint32_t U4 __attribute__((vector_size(16)));

inline F4 ceil4(F4 a) {
#if defined(__has_builtin) && __has_builtin(__builtin_elementwise_ceil)
    return __builtin_elementwise_ceil(a);
#else
    return F4{std::ceil(a[0]), std::ceil(a[1]), std::ceil(a[2]), std::ceil(a[3])};
#endif
}
inline F4 floor4(F4 a) {
#if defined(__has_builtin) && __has_builtin(__builtin_elementwise_floor)
    return __builtin_elementwise_floor(a);
#else
    return F4{std::floor(a[0]), std::floor(a[1]), std::floor(a[2]), std::floor(a[3])};
#endif
}
// std::min (b < a ? b : a) and std::max (a < b ? b : a), lane by lane
inline F4 min4(F4 a, F4 b) {
    const I4 m = b < a;
    return (F4)((m & (I4)b) | (~m & (I4)a));
}
inline F4 max4(F4 a, F4 b) {
    const I4 m = a < b;
    return (F4)((m & (I4)b) | (~m & (I4)a));
}
inline I4 imin4(I4 a, I4 b) {
    const I4 m = b < a;
    return (m & b) | (~m & a);
}
inline I4 imax4(I4 a, I4 b) {
    const I4 m = a < b;
    return (m & b) | (~m & a);
}
}  // namespace vec

// Preserve packed color and the source STQ shuffle while writing typed fields.
inline void corner_attrs3(hw::ScenePrimitive &rec, const Vertex *v, bool fst, bool iip) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    static_assert(offsetof(Vertex, g) == offsetof(Vertex, r) + 1 && offsetof(Vertex, b) == offsetof(Vertex, r) + 2 && offsetof(Vertex, a) == offsetof(Vertex, r) + 3);
    static_assert(offsetof(Vertex, s) == offsetof(Vertex, q) + 4 && offsetof(Vertex, t) == offsetof(Vertex, q) + 8 && offsetof(Vertex, u) == offsetof(Vertex, q) + 12);
    static_assert(offsetof(Vertex, v) == offsetof(Vertex, u) + 4);
    using vec::F4;
    using vec::U4;
    for (int n = 0; n < 3; ++n) {
        const Vertex &c = iip ? v[n] : v[2];
        std::memcpy(&rec.rgba[n], &c.r, 4);
        F4 stq;
        if (fst) {
            std::uint32_t uv[2];
            std::memcpy(uv, &v[n].u, 8);
            const U4 w = {uv[0], uv[1], 0u, 0u};
            stq = __builtin_convertvector(w, F4);
            stq[2] = 1.0f;
        } else {
            F4 qstu;
            std::memcpy(&qstu, &v[n].q, 16);
            stq = __builtin_shufflevector(qstu, qstu, 1, 2, 0, 3);
        }
        std::memcpy(rec.stq[n].data(), &stq, sizeof(rec.stq[n]));
    }
    rec.fog={v[0].f,v[1].f,v[2].f};
#else
    for (int n = 0; n < 3; ++n) corner_attrs(rec, n, v[n], fst, iip ? nullptr : &v[2]);
#endif
}

// Always inlined into draw(): the call passed ten arguments, some on the stack, for every triangle.
[[gnu::always_inline]] inline bool triangle(hw::ScenePrimitive &rec, int box[4], const Vertex *v, int ofx, int ofy, float samples, std::uint32_t scissor_x, std::uint32_t scissor_y,
                     bool fst, bool iip) {
    PS2_SETUP_NO_FMA
    using vec::F4;
    using vec::I4;
    using vec::U4;
    // The corners one 32-bit word at a time: the GS wrote x and y with two 32-bit stores just before (vertex() in renderer.cpp), and one 64-bit
    // load across both cannot take them from the store buffer, it waits until they reach the cache. A relaxed atomic load is a plain load
    // that the compiler does not merge with its neighbour.
    const auto word = [](const std::uint32_t &w) { return __atomic_load_n(&w, __ATOMIC_RELAXED); };
    const std::uint32_t x0 = word(v[0].x), y0 = word(v[0].y), x1 = word(v[1].x), y1 = word(v[1].y), x2 = word(v[2].x), y2 = word(v[2].y);
    // a = {x0, y0, x1, y1}, b = {x2, y2, x2, y2}: the corners in pixels
    const U4 ia = {x0,y0,x1,y1};
    const U4 ib = {x2,y2,x2,y2};
    const float fx = static_cast<float>(ofx), fy = static_cast<float>(ofy);
    const F4 off = {fx, fy, fx, fy};
    const F4 sixteen = {16.0f, 16.0f, 16.0f, 16.0f};
    const F4 a = (__builtin_convertvector(ia, F4) - off) / sixteen, b = (__builtin_convertvector(ib, F4) - off) / sixteen;
    // d = {x1 - x0, y1 - y0, x2 - x0, y2 - y0}; area = d0 * d3 - d2 * d1
    const F4 d = __builtin_shufflevector(a, b, 2, 3, 4, 5) - __builtin_shufflevector(a, a, 0, 1, 0, 1);
    const F4 p = d * __builtin_shufflevector(d, d, 3, 2, 1, 0);
    const float area = p[0] - p[1];
    if (area == 0.0f) return false;
    // Source-cell bounds: first = floor(ceil(v * samples) / samples), last = ceil(v) - 1.
    const F4 lo2 = vec::min4(a, b), hi2 = vec::max4(a, b);  // {x0 ? x2, y0 ? y2, x1 ? x2, y1 ? y2}
    const F4 lo = vec::min4(lo2, __builtin_shufflevector(lo2, lo2, 2, 3, 0, 1)), hi = vec::max4(hi2, __builtin_shufflevector(hi2, hi2, 2, 3, 0, 1));
    const F4 ext = __builtin_shufflevector(lo, hi, 0, 1, 4, 5);
    const F4 scale = {samples, samples, 1.0f, 1.0f};
    const I4 whole = __builtin_convertvector(vec::floor4(vec::ceil4(ext * scale) / scale), I4) + I4{0, 0, -1, -1};
    const int scax0 = static_cast<int>(scissor_x & 0xFFFFu), scax1 = static_cast<int>(scissor_x >> 16);
    const int scay0 = static_cast<int>(scissor_y & 0xFFFFu), scay1 = static_cast<int>(scissor_y >> 16);
    const I4 low = {std::max(scax0, 0), std::max(scay0, 0), INT32_MIN, INT32_MIN}, high = {INT32_MAX, INT32_MAX, std::min(scax1, 2047), std::min(scay1, 2047)};
    const I4 clamped = vec::imin4(vec::imax4(whole, low), high);
    std::memcpy(box, &clamped, 16);
    auto &shape=rec.geometry.emplace<hw::ScenePrimitive::Triangle>();
    rec.provenance=0;
    std::memcpy(shape.points.data(), &a, 16);
    std::memcpy(&shape.points[2], &b, 8);
    corner_attrs3(rec, v, fst, iip);
    rec.depth = v[0].z;
    rec.depth_delta[0] = static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z));
    rec.depth_delta[1] = static_cast<float>(static_cast<std::int64_t>(v[2].z) - static_cast<std::int64_t>(v[0].z));
    return true;
}

}  // namespace ps2::renderer::gpu::prim_setup
