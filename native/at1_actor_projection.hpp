#pragma once

#include "ps2/fpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <span>

namespace ps2::at1_actor_projection {

struct Corner {
    std::uint16_t x16{}, y16{};
    std::uint32_t depth{};
    bool masked{};
};

struct Part {
    std::array<Corner,4> corners{};
    unsigned count{};
    std::uint16_t min_x=65535,max_x{},min_y=65535,max_y{};

    void add(Corner point) noexcept {
        corners[count++]=point;
        min_x=std::min(min_x,point.x16);
        max_x=std::max(max_x,point.x16);
        min_y=std::min(min_y,point.y16);
        max_y=std::max(max_y,point.y16);
    }

    bool inside_vertical_view() const noexcept {
        return max_y>=1824*16 && min_y<(1824+448)*16;
    }

    std::array<std::array<std::uint16_t,2>,4> pick_points() const noexcept {
        std::array<std::array<std::uint16_t,2>,4> points{};
        for(unsigned i=0;i<count;++i) points[i]={corners[i].x16,corners[i].y16};
        return points;
    }
};

struct Evaluation {
    std::optional<Part> projected;
    bool visible{};
    int clocks{7}; // charge for the remaining EE scheduler at the part boundary
};

// Coordinates at the clipping and picking boundaries are quantized by the
// source projection. Keep those rounding rules without updating VU registers.
inline Evaluation project(std::span<const Reg128,4> matrix,std::span<const Reg128> local) {
    if(local.size()!=2 && local.size()!=4) return {};
    Evaluation result;
    Part part;
    for(const auto &p:local) {
        std::array<std::uint32_t,4> clip{};
        for(unsigned lane=0;lane<clip.size();++lane) {
            auto coordinate=fp::mul(matrix[0].w[lane],p.w[0]);
            for(unsigned axis=1;axis<matrix.size();++axis)
                coordinate=fp::add(coordinate,fp::mul(matrix[axis].w[lane],p.w[axis]));
            clip[lane]=coordinate;
        }
        const auto w=fp::to_fixed(clip[3],0);
        const auto reciprocal=fp::div(fp::kOne,clip[3]).value;
        const auto x=fp::to_fixed(fp::mul(clip[0],reciprocal),4);
        const auto y=fp::to_fixed(fp::mul(clip[1],reciprocal),4);
        if(w&fp::kSign) { result.clocks+=21; return result; }
        if(x&fp::kSign) { result.clocks+=24; return result; }
        if(x>65535) { result.clocks+=27; return result; }
        if(y&fp::kSign) { result.clocks+=30; return result; }
        if(y>65535) { result.clocks+=32; return result; }
        part.add({std::uint16_t(x),std::uint16_t(y),
                  fp::to_fixed(fp::mul(clip[2],reciprocal),0),bool(w&0x8000)});
        result.clocks+=48;
    }
    const bool crosses_left=part.max_x>=1728*16, crosses_right=part.min_x<(1728+640)*16;
    const bool crosses_top=part.max_y>=1824*16;
    result.visible=crosses_left && crosses_right && part.inside_vertical_view();
    result.clocks+=4;
    if(crosses_left) {
        result.clocks+=2;
        if(crosses_right) {
            result.clocks+=2;
            if(crosses_top) result.clocks+=result.visible ? 2 : 3;
        }
    }
    result.projected=part;
    return result;
}

// A material callback can yield after projection. The active part belongs to
// the invoking HSE leaf until its loop latch, even if another EE thread runs.
struct Pending {
    unsigned stack{}, sprite{}, component{};
    Part part;
};
inline std::vector<Pending> pending;

inline auto find(unsigned stack) {
    return std::ranges::find(pending,stack,&Pending::stack);
}

inline const Part *current(const Cpu &c) {
    const auto entry=find(c.r[29].w[0]);
    return entry!=pending.end() && entry->sprite==c.r[20].w[0] &&
        entry->component==c.r[19].w[0] ? &entry->part : nullptr;
}

inline void release(const Cpu &c) {
    const auto entry=find(c.r[29].w[0]);
    if(entry!=pending.end()) pending.erase(entry);
}

inline void reset() { pending.clear(); }

inline void source_state(state::Stream &s) {
    s.tag("hsecorn");
    const auto count=s.count(pending.size());
    if(count>255) throw std::runtime_error("Invalid HSE projection state count");
    std::vector<Pending> restored;
    if(s.loading()) restored.reserve(count);
    for(unsigned i=0;i<count;++i) {
        Pending value=s.saving() ? pending[i] : Pending{};
        unsigned vertices=value.part.count;
        s.pod(value.stack); s.pod(value.sprite); s.pod(value.component); s.pod(vertices);
        if(value.stack<0x100000 || value.stack>kRamSize-352 || (value.stack&15) ||
           value.sprite>kRamSize-160 || value.component>kRamSize-28 ||
           (vertices!=2 && vertices!=4))
            throw std::runtime_error("Invalid HSE projected part in state");
        for(unsigned vertex=0;vertex<vertices;++vertex) {
            auto corner=value.part.corners[vertex];
            s.pod(corner.x16); s.pod(corner.y16); s.pod(corner.depth); s.pod(corner.masked);
            if(s.loading()) value.part.add(corner);
        }
        if(s.loading()) {
            if(std::ranges::find(restored,value.stack,&Pending::stack)!=restored.end())
                throw std::runtime_error("Duplicate HSE projection in state");
            restored.push_back(value);
        }
    }
    if(s.loading()) pending.swap(restored);
}

inline void run(Cpu &c) {
    const auto stack=c.r[29].w[0], source=c.r[5].w[0], count=c.r[6].w[0], caller=c.r[31].w[0];
    if(stack<0x100000 || stack>kRamSize-352 || (stack&15) || source!=stack+64 ||
       !((caller==0x127e40 && count==2) || ((caller==0x128144 || caller==0x1284f8) && count==4)))
        throw std::runtime_error("Invalid HSE part projection caller");
    std::array<Reg128,4> local;
    std::memcpy(local.data(),PS2_RAM+source,count*sizeof(Reg128));
    const auto value=project(std::span<const Reg128,4>(&c.vu0.vf[20],4),std::span(local).first(count));
    release(c);
    set32(c.r[2],value.visible ? 0u : UINT32_MAX);
    if(value.projected) pending.push_back({stack,c.r[20].w[0],c.r[19].w[0],*value.projected});
    // The guest scheduler still accounts for this HSE leaf. A part is now one
    // operation; scheduling remains at the enclosing material and part edges.
    c.budget-=value.clocks;
    c.pc=caller;
}

}
