#pragma once
// Source-bound native text metrics reduction. The original glyph decoder and
// final line-count stores remain AOT; this owns only the bounded line arrays.
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <array>
#include <bit>

namespace ps2::at1_text_layout {
inline bool reduce(Cpu &c) {
    const auto object = c.r[16].d[0], last = c.r[10].d[0];
    // Fresh entry only. Resumed iterations, executable storage,
    // aliases and non-retail scale/divisor contracts keep the original path.
    if (c.budget < 0 || c.r[12].d[0] != 0 || last >= 20 ||
        object < 0x3e6d30 || object > kRamSize-174 || (object & 1) ||
        c.r[8].d[0] > 65535 || c.r[11].d[0] != 100) return false;
    constexpr std::array<std::uint32_t,45> code{
        0x000c7840u,0x01f07821u,0x25ed0050u,0x95af000au,0x012f782bu,
        0x11e00006u,0x000c7840u,0x95af000au,0x960e001au,0x01ee7823u,
        0xa5af000au,0x000c7840u,0x01f07821u,0x25ed0050u,0x95ae000au,
        0x960f00aau,0x01ee782bu,0x11e00004u,0x000c7840u,0x95af000au,
        0xa60f00aau,0x000c7840u,0x01f07821u,0x25ed0080u,0x95af0002u,
        0x15e0000bu,0x000c7840u,0x960e0018u,0x01c87018u,0x01cb001au,
        0x00007012u,0x51600001u,0x000001cdu,0x960f001cu,0x01ee7821u,
        0xa5af0002u,0x000c7840u,0x01f07821u,0x960e00acu,0x95ef0082u,
        0x01cf7021u,0x258c0001u,0x014c782au,0x11e0ffd4u,0xa60e00acu,
    };
    if(std::memcmp(ram_access_range(0x132d70,sizeof code),code.data(),sizeof code)!=0)return false;
    const auto address=std::uint32_t(object);
    const unsigned spacing = ld16(address+26);
    if (c.r[9].d[0] != spacing) return false;
    const unsigned count = unsigned(last)+1;
    std::array<std::uint16_t,20> widths{}, heights{};
    auto *width_fields=ram_access_range(address+90,count*sizeof(std::uint16_t));
    auto *height_fields=ram_access_range(address+130,count*sizeof(std::uint16_t));
    auto *summary=ram_access_range(address+170,2*sizeof(std::uint16_t));
    std::memcpy(widths.data(),width_fields,count*sizeof(std::uint16_t));
    std::memcpy(heights.data(),height_fields,count*sizeof(std::uint16_t));
    std::uint16_t summary_fields[2];
    std::memcpy(summary_fields,summary,sizeof summary_fields);
    unsigned maximum=summary_fields[0],total=summary_fields[1],final_sum=total,cost=0;
    const unsigned font_height=ld16(address+24);
    const auto product = std::uint32_t(font_height*unsigned(c.r[8].w[0]));
    // Retail MMI division is signed after the low 32-bit multiplication wrap.
    const auto quotient = std::bit_cast<std::int32_t>(product)/100;
    const auto default_height = std::uint16_t(std::uint32_t(quotient)+ld16(address+28));
    bool supplied_height = false;
    for (unsigned i=0; i<count; ++i) {
        unsigned width=widths[i];
        cost += 27;
        if (width > spacing) { width = std::uint16_t(width-spacing); cost += 5; }
        if (width > maximum) { maximum = width; cost += 3; }
        widths[i] = std::uint16_t(width);
        auto height=heights[i];
        if (!height) { height = default_height; supplied_height = true; cost += 10; }
        heights[i] = height;
        final_sum = total+height;
        total = std::uint16_t(final_sum);
    }
    // Preflight is read-only. No work commits across a retail preemption point.
    if (unsigned(c.budget) < cost) return false;
    // These are authored EE writes, including when a borrowed object overlaps
    // a retained source. Publish only changed fields after the full admission;
    // a refused or byte-identical reduction must not invalidate other owners.
    const auto line_bytes=count*sizeof(std::uint16_t);
    if(std::memcmp(width_fields,widths.data(),line_bytes))
        copy_to_ram(address+90,widths.data(),line_bytes);
    if(std::memcmp(height_fields,heights.data(),line_bytes))
        copy_to_ram(address+130,heights.data(),line_bytes);
    summary_fields[0]=std::uint16_t(maximum);summary_fields[1]=std::uint16_t(total);
    if(std::memcmp(summary,summary_fields,sizeof summary_fields))
        copy_to_ram(address+170,summary_fields,sizeof summary_fields);
    if (supplied_height) {
        // Only the final missing-height operation survives in HI/LO. Preserve
        // their other lanes and retire through the exact original MMI owners.
        mmi::mult(c, 0, font_height, c.r[8].w[0]);
        mmi::div(c, 0, std::uint32_t(c.lo.d[0]), 100);
    }
    c.r[12].sd[0] = count;
    c.r[13].sd[0] = std::int32_t(object+128+last*2);
    c.r[14].sd[0] = std::int32_t(final_sum);
    c.r[15].d[0] = 1;
    c.budget -= int(cost);
    return true;
}
}
