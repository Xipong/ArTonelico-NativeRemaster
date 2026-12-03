#pragma once

#include "at1_model_transform.hpp"
#include "ps2/fpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <span>

namespace ps2::kernel { int current_thread(); }

namespace ps2::at1_actor_projection {

using at1_model_transform::Matrix;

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
inline Evaluation project(const Matrix &matrix,std::span<const Reg128> local) {
    if(local.size()!=2 && local.size()!=4) return {};
    Evaluation result;
    Part part;
    for(const auto &p:local) {
        std::array<std::uint32_t,4> clip{};
        for(unsigned lane=0;lane<clip.size();++lane) {
            auto coordinate=fp::mul(matrix[0][lane],p.w[0]);
            for(unsigned axis=1;axis<matrix.size();++axis)
                coordinate=fp::add(coordinate,fp::mul(matrix[axis][lane],p.w[axis]));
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

// The invocation owns its clip transform across material callbacks. Each
// projected part is available through that same lease until its loop latch.
struct Invocation {
    unsigned stack{},sprite{},context{},component{};
    int thread{};
    Matrix clip{};
    bool authored{};
    std::optional<Part> part;
};
inline std::vector<Invocation> invocations;

inline auto find(unsigned stack) {
    return std::ranges::find(invocations,stack,&Invocation::stack);
}

inline Invocation *active(const Cpu &c) {
    const auto entry=find(c.r[29].w[0]);
    return entry!=invocations.end() && entry->sprite==c.r[20].w[0] &&
        entry->context==c.r[30].w[0] ? &*entry : nullptr;
}

inline const Part *current(const Cpu &c) {
    const auto *entry=active(c);
    return entry && entry->part && entry->component==c.r[19].w[0] ? &*entry->part : nullptr;
}

inline void release(const Cpu &c) {
    if(auto *entry=active(c)) {
        entry->component=0;
        entry->part.reset();
    }
}

inline void finish(const Cpu &c) {
    const auto entry=find(c.r[29].w[0]);
    if(entry!=invocations.end())invocations.erase(entry);
}

inline void reset() { invocations.clear(); }

inline void discard_thread(int thread) {
    std::erase_if(invocations,[thread](const Invocation &entry) { return entry.thread==thread; });
}

inline bool valid_source(unsigned stack,unsigned sprite,unsigned context) {
    return stack>=0x100000 && stack<=kRamSize-352 && !(stack&15) &&
        sprite && sprite<=kRamSize-160 && context && context<=kRamSize-1160;
}

inline void start(const Cpu &c,const Matrix &clip,bool authored,int thread=0) {
    const auto stack=c.r[29].w[0],sprite=c.r[20].w[0],context=c.r[30].w[0];
    if(!valid_source(stack,sprite,context))throw std::runtime_error("Invalid HSE projection source");
    Invocation value{stack,sprite,context,0,thread,clip,authored,{}};
    const auto prior=find(stack);
    if(prior!=invocations.end())*prior=value;
    else invocations.push_back(value);
}

inline Matrix scaled(const Matrix &matrix,unsigned x,unsigned y) {
    auto scale=at1_model_transform::identity;
    scale[0][0]=x;
    scale[1][1]=y;
    return at1_model_transform::compose(matrix,scale);
}

inline Matrix source_basis(unsigned projection,unsigned model) {
    using at1_model_transform::read_aligned;
    return at1_model_transform::compose(read_aligned<Matrix>(projection),read_aligned<Matrix>(model));
}

inline void publish_basis(Cpu &c,unsigned destination,const Matrix &prior,const Matrix &matrix) {
    for(unsigned column=0;column<matrix.size();++column) {
        const auto quad=std::bit_cast<Reg128>(matrix[column]);
        if(matrix[column]!=prior[column])st128(destination+column*16,quad);
        c.vu0.vf[20+column]=quad;
    }
}

inline void publish_shared_basis(Cpu &c,unsigned context,unsigned projection,unsigned model) {
    const auto destination=(context+208)&~15u;
    publish_basis(c,destination,at1_model_transform::read_aligned<Matrix>(destination),source_basis(projection,model));
}

inline void begin(Cpu &c) {
    const auto stack=c.r[29].w[0],sprite=c.r[20].w[0],context=c.r[30].w[0];
    if(!valid_source(stack,sprite,context))throw std::runtime_error("Invalid HSE projection source");
    const auto x=ld32(sprite+140),y=ld32(sprite+144),one=ld32(0xa76e40);
    const bool x_unit=fp::key(x)==fp::key(one),y_unit=fp::key(y)==fp::key(one);
    const auto continuation=ld32(stack+296);
    const bool projected_effect=continuation==0x127a58;
    const auto source=(context+208)&~15u;
    const auto caller=ld32(stack+352);
    const bool own_basis=continuation==0x127ab0 && (caller==0x12faac || caller==0x180878);
    const auto stored=own_basis ? source_basis(context+144,context+336) : at1_model_transform::read_aligned<Matrix>(source);
    Matrix clip=stored;
    bool authored=true;
    if(!x_unit || !y_unit) {
        clip=scaled(stored,x,y);
        if(projected_effect) {
            // The projected effect sequence consumes the scaled context in
            // later passes. Its matrix also feeds remaining source VU users.
            publish_basis(c,source,stored,clip);
        }
    } else if(!own_basis) {
        // The shared field, battle and effect authors also deliver an
        // active source transform to consumers outside this invocation.
        std::memcpy(clip.data(),&c.vu0.vf[20],sizeof clip);
        authored=clip==stored;
    }
    start(c,clip,authored,kernel::current_thread());
    c.r[5].d[0]=ld8(sprite+130);
    // Account for the original prologue and removed arithmetic while the
    // enclosing display/material callbacks still share the EE scheduler.
    c.budget-=30+(x_unit ? 4 : 0)+(x_unit && y_unit ? 0 : 51);
}

inline void source_state(state::Stream &s) {
    s.tag("hse-xfm");
    const auto count=s.count(invocations.size());
    if(count>255) throw std::runtime_error("Invalid HSE projection state count");
    std::vector<Invocation> restored;
    if(s.loading()) restored.reserve(count);
    for(unsigned i=0;i<count;++i) {
        auto value=s.saving() ? invocations[i] : Invocation{};
        unsigned vertices=value.part ? value.part->count : 0;
        s.pod(value.stack); s.pod(value.sprite); s.pod(value.context); s.pod(value.component);
        s.pod(value.thread); s.pod(value.clip); s.pod(value.authored); s.pod(vertices);
        if(!valid_source(value.stack,value.sprite,value.context) || value.thread<0 || value.thread>255 ||
           value.component>kRamSize-28 ||
           (vertices && (!value.component || (vertices!=2 && vertices!=4))))
            throw std::runtime_error("Invalid HSE projected part in state");
        if(s.loading() && vertices)value.part.emplace();
        for(unsigned vertex=0;vertex<vertices;++vertex) {
            auto corner=value.part->corners[vertex];
            s.pod(corner.x16); s.pod(corner.y16); s.pod(corner.depth); s.pod(corner.masked);
            if(s.loading()) value.part->add(corner);
        }
        if(s.loading()) {
            if(std::ranges::find(restored,value.stack,&Invocation::stack)!=restored.end())
                throw std::runtime_error("Duplicate HSE projection in state");
            restored.push_back(value);
        }
    }
    if(s.loading()) invocations.swap(restored);
}

inline void run(Cpu &c) {
    const auto stack=c.r[29].w[0], source=c.r[5].w[0], count=c.r[6].w[0], caller=c.r[31].w[0];
    if(stack<0x100000 || stack>kRamSize-352 || (stack&15) || source!=stack+64 ||
       !((caller==0x127e40 && count==2) || ((caller==0x128144 || caller==0x1284f8) && count==4)))
        throw std::runtime_error("Invalid HSE part projection caller");
    auto *entry=active(c);
    if(!entry)throw std::runtime_error("HSE part without its source transform");
    std::array<Reg128,4> local;
    std::memcpy(local.data(),PS2_RAM+source,count*sizeof(Reg128));
    const auto value=project(entry->clip,std::span(local).first(count));
    set32(c.r[2],value.visible ? 0u : UINT32_MAX);
    entry->component=value.projected ? c.r[19].w[0] : 0;
    entry->part=value.projected;
    // The guest scheduler still accounts for this HSE leaf. A part is now one
    // operation; scheduling remains at the enclosing material and part edges.
    c.budget-=value.clocks;
    c.pc=caller;
}

}
