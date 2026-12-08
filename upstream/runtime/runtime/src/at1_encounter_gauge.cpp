#include "at1_encounter_gauge.hpp"
#include "ps2/cpu.hpp"
#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <cstring>

namespace ps2::at1_encounter_gauge {
namespace {
constexpr int kPercent = 100;
constexpr int kHueRange = 250;
constexpr int kFillWidth = 130;
constexpr int kFillRight = 587;
constexpr std::uint32_t kHueScale = 0xa78bc0;

constexpr std::uint32_t list_position(std::uint32_t xy, int origin) {
    return (static_cast<std::int32_t>(xy) >> kGsFractionBits) - origin;
}
}

void prepare_tint(Cpu &c) {
    const auto widget = c.r[17].w[0];
    const int hue_progress = static_cast<std::int8_t>(ld8(widget + 90));
    const int scaled = kHueRange * hue_progress;
    const int hue = kHueRange - scaled / kPercent;
    c.budget -= 8;
    // Keep EE rounding/flags and the source FPU constant; host float math
    // is not equivalent to this sequence on all inputs.
    c.f[0] = fp::ee::mul(c.fcr31, fp::cvt_s_w(hue), ld32(kHueScale));
    c.f[1] = fp::cvt_w_s(c.f[0]);
    st16(widget + 74, static_cast<std::uint16_t>(c.f[1]));
    c.budget -= 13;
    st16(widget + 80, static_cast<std::uint16_t>(c.f[1]));

    // EE live-out at the HSV call (including upper register halves unchanged).
    c.hi.sd[0] = scaled % kPercent;
    c.lo.sd[0] = scaled / kPercent;
    c.r[4].sd[0] = static_cast<std::int32_t>(widget + 80);
    c.r[14].sd[0] = static_cast<std::int32_t>(c.f[1]);
    c.r[15].sd[0] = kPercent;
    c.r[16].sd[0] = kPercent;
}

void prepare_fill(Cpu &c) {
    const auto widget = c.r[17].w[0];
    const auto stack = c.r[29].w[0];
    // The original converter returned RGB in the caller's stack slots. The
    // descriptor uses GS half-intensity RGB and its independently animated alpha.
    for (unsigned channel = 0; channel < 3; ++channel)
        st8(kFillDescriptor + 28 + channel, ld8(stack + channel) >> 1);
    c.f[0] = ld32(widget + 64);
    c.f[1] = fp::cvt_w_s(c.f[0]);
    st8(kFillDescriptor + 31, static_cast<std::uint8_t>(c.f[1]));

    // The raw fill (not the eased hue) clips the left edge only. Preserve the
    // signed EE divide and HI/LO; s0 is 100 on the real path and survives yield.
    const int fill = static_cast<std::int8_t>(ld8(widget + 87));
    mmi::div(c, 0, fill * kFillWidth, c.r[16].w[0]);
    const auto width = static_cast<std::int16_t>(c.lo.w[0]);
    const auto u = kFillWidth - width;
    const auto left = kFillRight - width;
    c.budget -= 23;
    const auto sprite = ld32(kFillDescriptor);
    st16(sprite + 2, static_cast<std::uint16_t>(u));
    st16(ld32(kFillDescriptor) + 10, static_cast<std::uint16_t>(width));
    st16(kFillDescriptor + 4, static_cast<std::uint16_t>(left));

    c.r[5].sd[0] = kList;
    c.r[6].sd[0] = static_cast<std::int32_t>(list_position(ld32(widget + 4), kGsOriginX));
    c.r[7].sd[0] = static_cast<std::int32_t>(list_position(ld32(widget + 8), kGsOriginY));
    c.r[13].sd[0] = u;
    c.r[14].sd[0] = width;
    c.r[15].sd[0] = left;
}

namespace {
bool capture_prepared(const Cpu &c,std::uint32_t context,PreparedDraw &out) noexcept {
    constexpr std::array sprites{0x415c4cu,kFillSprite,0x415c38u};
    const auto widget=c.r[17].w[0];
    // Require the original field owner and live prepared inputs. The eventual
    // source hook must separately authenticate the dispatch site and code.
    if(c.r[5].w[0]!=kList ||
       !widget || (widget&3u) || widget>kRamSize-96 ||
       !context || (context&3u) || context>kRamSize-64 ||
       c.r[16].w[0]!=kPercent || !ld16(widget+36))return false;
    const auto origin_x=list_position(ld32(widget+4),kGsOriginX);
    const auto origin_y=list_position(ld32(widget+8),kGsOriginY);
    if(c.r[6].w[0]!=origin_x || c.r[7].w[0]!=origin_y)return false;
    const unsigned progress=ld8(widget+87);
    if(progress>kPercent)return false;
    const auto width=progress*kFillWidth/kPercent;
    if(ld16(kFillSprite+2)!=kFillWidth-width ||
       ld16(kFillSprite+10)!=width ||
       ld16(kFillDescriptor+4)!=kFillRight-width)return false;

    PreparedDraw candidate;
    candidate.x=static_cast<std::int32_t>(origin_x);
    candidate.y=static_cast<std::int32_t>(origin_y);
    for(unsigned i=0;i<sprites.size();++i) {
        const auto descriptor=kList+i*48;
        if(ld32(descriptor)!=sprites[i] || ld16(descriptor+8)!=0 ||
           ld16(descriptor+12)!=0)return false;
        if(i==1 && !width)continue;
        auto &copy=candidate.sprites[candidate.count++];
        std::memcpy(copy.descriptor.data(),ram_access_range(descriptor,copy.descriptor.size()),copy.descriptor.size());
        std::memcpy(copy.sprite.data(),ram_access_range(sprites[i],copy.sprite.size()),copy.sprite.size());
    }
    out=candidate;
    return true;
}

}

bool capture_prepared_draw(const Cpu &c,PreparedDraw &out) noexcept {
    return c.r[31].w[0]==kDrawReturn && capture_prepared(c,c.r[4].w[0],out);
}
bool capture_prepared_draw_before_call(const Cpu &c,PreparedDraw &out) noexcept {
    // jal 119060 at 1CAE50; daddu a0,s2,$zero at 1CAE54.
    if(ld32(0x1cae50)!=0x0c046418u || ld32(0x1cae54)!=0x0240202du)return false;
    return capture_prepared(c,c.r[18].w[0],out);
}

}
