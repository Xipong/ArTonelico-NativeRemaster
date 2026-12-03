#pragma once

#include "hse_geometry.hpp"
#include "../../../runtime/include/ps2/fpu.hpp"

#include <bit>

namespace at1::effect_trig {
namespace detail {
namespace fp=ps2::fp;
using Bits=std::uint32_t;

// Value-only form of the retail binary32 sin/cos kernels used by the HSE
// author. Retain EE multiplication/addition order, including the split
// pi/2 remainder. No live CPU, guest memory, libm or cached guest outputs.
struct Arithmetic {
    Bits status{};
    Bits add(Bits x,Bits y) noexcept { return fp::ee::add(status,x,y); }
    Bits sub(Bits x,Bits y) noexcept { return fp::ee::sub(status,x,y); }
    Bits mul(Bits x,Bits y) noexcept { return fp::ee::mul(status,x,y); }
    Bits msub(Bits acc,Bits x,Bits y) noexcept { return fp::ee::msub(status,acc,x,y); }
};
struct Remainder { Bits head{},tail{}; int quadrant{}; unsigned clocks{}; };

inline Remainder reduce(Arithmetic &a,Bits input) noexcept {
    constexpr Bits first=0x3fc90f80,first_tail=0x37354442;
    constexpr Bits second=0x373543ff,second_tail=0x2e85a308;
    constexpr Bits third=0x2e85a300,third_tail=0x248d3131;
    const auto absolute=input&~fp::kSign;
    const bool negative=input&fp::kSign;
    if (absolute<=0x3f490fd8) return {input,0,0,0};
    if (absolute<=0x4016cbe3) {
        auto head=negative ? a.add(input,first) : a.sub(input,first);
        auto tail=first_tail;
        const bool extra_split=(absolute&~15u)==0x3fc90fd0;
        if (extra_split) {
            head=negative ? a.add(head,second) : a.sub(head,second);
            tail=second_tail;
        }
        const auto rounded=negative ? a.add(head,tail) : a.sub(head,tail);
        const auto error=negative ? a.add(a.sub(head,rounded),tail) : a.sub(a.sub(head,rounded),tail);
        return {rounded,error,negative ? -1 : 1,47u+unsigned(negative)+6u*unsigned(extra_split)};
    }
    // Rounded high words of the first 32 multiples of pi/2. The source
    // uses them only to decide when cancellation needs a second split.
    constexpr std::array<Bits,32> multiples{
        0x3fc90f00,0x40490f00,0x4096cb00,0x40c90f00,0x40fb5300,0x4116cb00,0x412fed00,0x41490f00,
        0x41623100,0x417b5300,0x418a3a00,0x4196cb00,0x41a35c00,0x41afed00,0x41bc7e00,0x41c90f00,
        0x41d5a000,0x41e23100,0x41eec200,0x41fb5300,0x4203f200,0x420a3a00,0x42108300,0x4216cb00,
        0x421d1400,0x42235c00,0x4229a500,0x422fed00,0x42363600,0x423c7e00,0x4242c700,0x42490f00};
    const auto count=fp::cvt_w_s(a.add(a.mul(absolute,0x3f22f984),0x3f000000));
    const auto turns=fp::cvt_s_w(count);
    auto head=a.sub(absolute,a.mul(turns,first));
    auto tail=a.mul(turns,first_tail);
    auto rounded=a.sub(head,tail);
    const auto exponent=[](Bits x){return int((x>>23)&255);};
    unsigned clocks=76u+7u*unsigned(negative);
    if (count>=32 || (absolute&~255u)==multiples[count-1]) {
        clocks=count>=32 ? clocks-1 : clocks+7;
        if (exponent(absolute)-exponent(rounded)>=9) {
            clocks+=21;
            const auto before=head,part=a.mul(turns,second);
            head=a.sub(head,part);
            tail=a.sub(a.mul(turns,second_tail),a.sub(a.sub(before,head),part));
            rounded=a.sub(head,tail);
            if (exponent(absolute)-exponent(rounded)>=26) {
                clocks+=16;
                const auto prior=head,last=a.mul(turns,third);
                head=a.sub(head,last);
                tail=a.sub(a.mul(turns,third_tail),a.sub(a.sub(prior,head),last));
                rounded=a.sub(head,tail);
            }
        }
    }
    const auto error=a.sub(a.sub(head,rounded),tail);
    return {rounded^(negative ? fp::kSign : 0),error^(negative ? fp::kSign : 0),
            negative ? -int(count) : int(count),clocks};
}

inline Bits sine(Arithmetic &a,Bits x,Bits y,bool reduced) noexcept {
    if ((x&~fp::kSign)<=0x31ffffff && !fp::cvt_w_s(x)) return x;
    constexpr std::array<Bits,5> coefficients{0x2f2ec9d2,0xb2d72f34,0x3638ef1a,0xb9500d01,0x3c088889};
    constexpr Bits linear=0xbe2aaaaa;
    const auto z=a.mul(x,x),cube=a.mul(z,x);
    auto polynomial=coefficients[0];
    for (unsigned i=1;i<coefficients.size();++i) polynomial=a.add(a.mul(z,polynomial),coefficients[i]);
    if (!reduced) return a.add(x,a.mul(cube,a.add(a.mul(z,polynomial),linear)));
    const auto tail=a.msub(a.mul(y,0x3f000000),cube,polynomial);
    return a.sub(x,a.msub(a.sub(a.mul(z,tail),y),cube,linear));
}

inline Bits cosine(Arithmetic &a,Bits x,Bits y) noexcept {
    const auto absolute=x&~fp::kSign;
    if (absolute<=0x31ffffff && !fp::cvt_w_s(x)) return fp::kOne;
    constexpr std::array<Bits,6> coefficients{0xad47d74e,0x310f74f5,0xb493f27b,0x37d00d00,0xbab60b60,0x3d2aaaaa};
    const auto z=a.mul(x,x);
    auto polynomial=coefficients[0];
    for (unsigned i=1;i<coefficients.size();++i) polynomial=a.add(a.mul(z,polynomial),coefficients[i]);
    polynomial=a.mul(z,polynomial);
    const auto correction=a.msub(a.mul(z,polynomial),x,y);
    const auto half=a.mul(z,0x3f000000);
    if (absolute<=0x3e999999) return a.sub(fp::kOne,a.sub(half,correction));
    const auto quarter=absolute>0x3f480000 ? 0x3e900000 : absolute-0x01000000;
    return a.sub(a.sub(fp::kOne,quarter),a.sub(a.sub(half,quarter),correction));
}
}

// Every HSE angle (signed actor turn plus mirrored unsigned part turn and
// quarter-turn bias, multiplied by 0x3ac90fd8) lies inside this range. Other
// callers must not silently fall through to the unowned large-angle kernel.
struct Turn {
    hse_geometry::SinCos angle;
    unsigned clocks{};
};

inline std::optional<Turn> turn(float radians) noexcept {
    const auto input=std::bit_cast<detail::Bits>(radians);
    if ((input&~detail::fp::kSign)>0x43490f80) return {};
    detail::Arithmetic a;
    const bool reduced=(input&~detail::fp::kSign)>0x3f490fd8;
    const auto remainder=detail::reduce(a,input);
    const auto sine=detail::sine(a,remainder.head,remainder.tail,reduced);
    const auto cosine=detail::cosine(a,remainder.head,remainder.tail);
    detail::Bits s{},c{};
    const unsigned quadrant=unsigned(remainder.quadrant)&3;
    switch (quadrant) {
    case 0: s=sine; c=cosine; break;
    case 1: s=cosine; c=sine^detail::fp::kSign; break;
    case 2: s=sine^detail::fp::kSign; c=cosine^detail::fp::kSign; break;
    default: s=cosine^detail::fp::kSign; c=sine; break;
    }
    // The projected game author called both kernels separately. Account for
    // the two source calls with the shared reduction's actual branch costs.
    constexpr std::array<unsigned,4> reduced_wrappers{57,50,57,55};
    const auto magnitude=remainder.head&~detail::fp::kSign;
    const auto sine_clocks=magnitude<=0x31ffffff ? 15u : reduced ? 51u : 45u;
    const auto cosine_clocks=magnitude<=0x31ffffff ? 16u : magnitude<=0x3e999999 ? 56u :
                            magnitude>0x3f480000 ? 65u : 67u;
    return Turn{{std::bit_cast<float>(s),std::bit_cast<float>(c)},
                (reduced ? reduced_wrappers[quadrant]+2*remainder.clocks : 34)+sine_clocks+cosine_clocks};
}

inline std::optional<hse_geometry::SinCos> sample(void *,float radians) noexcept {
    const auto result=turn(radians);
    return result ? std::optional(result->angle) : std::nullopt;
}
inline constexpr hse_geometry::Trig source{nullptr,sample};
} // namespace at1::effect_trig
