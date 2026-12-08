#pragma once

#include "at1/effect_hse_projected.hpp"
#include "at1/effect_trig.hpp"
#include "at1_hse_timeline.hpp"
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
using at1_model_transform::Vector;
using SourcePart=::at1::hse_source::Part;
using Orientation=::at1::effect_recipe::detail::HseOrientation;

struct Pose {
    std::shared_ptr<const at1_hse_timeline::Group> group;
    std::int16_t x{},y{};
    unsigned index{};
};

struct LocalPart {
    std::array<Reg128,4> corners{};
    unsigned count{};
    bool rotated{};
    unsigned turn_clocks{};
};

struct LocalPose {
    std::weak_ptr<const at1_hse_timeline::Group> group;
    Orientation orientation{};
    std::int16_t x{},y{};
    std::vector<std::optional<LocalPart>> parts;
};

// Render-only derived state. These slots do not retain game assets or follow
// camera/position changes. An overwritten slot is rebuilt from the live pose.
inline std::array<LocalPose,256> local_poses;

inline Orientation orientation(const Cpu &c) {
    const auto actor=c.r[20].w[0];
    return {static_cast<std::int16_t>(ld16(actor+132)),static_cast<std::int16_t>(ld16(actor+134)),
            static_cast<std::int16_t>(ld16(actor+136)),ld32(actor+148)&6u,ld32(c.r[30].w[0]+1156)!=0};
}

inline LocalPart local_geometry(const Pose &pose,const SourcePart &part,const Orientation &appearance) {
    LocalPart local;
    const ::at1::hse_geometry::Trig trig{&local.turn_clocks,[](void *clocks,float radians) noexcept
            -> std::optional<::at1::hse_geometry::SinCos> {
        const auto turn=::at1::effect_trig::turn(radians);
        if(!turn)return {};
        *static_cast<unsigned *>(clocks)+=turn->clocks;
        return turn->angle;
    }};
    const auto shape=::at1::effect_recipe::detail::hse_local_instance(pose.x,pose.y,part,appearance,trig);
    if(!shape)throw std::runtime_error("Invalid HSE part orientation");
    local.count=shape->rectangle ? 2 : 4;
    local.rotated=shape->rotated;
    const auto signed_axis=[](float component,bool positive) {
        return std::bit_cast<std::uint32_t>(component)^(positive ? 0u : fp::kSign);
    };
    const auto coordinate=[&](const auto &axis,unsigned corner) {
        unsigned status{};
        auto value=std::bit_cast<std::uint32_t>(axis[0]);
        value=fp::ee::add(status,value,signed_axis(axis[1],corner&1));
        value=fp::ee::add(status,value,signed_axis(axis[2],corner&2));
        return value;
    };
    for(unsigned index=0;index<local.count;++index) {
        const auto corner=local.count==2 && index==1 ? 3u : index;
        if(local.rotated) {
            local.corners[index].w[0]=coordinate(shape->x,corner);
            local.corners[index].w[1]=coordinate(shape->y,corner);
        } else {
            unsigned status{};
            local.corners[index].w[0]=fp::ee::add(status,std::bit_cast<unsigned>(shape->x[0]),signed_axis(shape->x[1],corner&1));
            local.corners[index].w[1]=fp::ee::add(status,std::bit_cast<unsigned>(shape->y[0]),signed_axis(shape->y[2],corner&2));
        }
        local.corners[index].w[3]=fp::kOne;
    }
    return local;
}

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

enum class BillboardSource : std::uint32_t { field_actor, attached_actor, animation_effect };

// A producer owns its presentation state until its HSE call returns. All
// three sources use camera-local axes and a world-space anchor.
struct BillboardDraw {
    static constexpr unsigned nested_bytes=16u+352u; // 127A88 then 127ABC
    unsigned stack{},sprite{},context{};
    int thread{};
    BillboardSource source{};
    Vector anchor{};
    std::array<Vector,3> axes{};
    Matrix view{},projection{};

    Matrix clip() const {
        using namespace at1_model_transform;
        const Matrix placement{axes[0],axes[1],axes[2],transform(view,anchor)};
        return compose(projection,placement);
    }
};
inline constexpr unsigned field_origin_address=0xa0ff98;
inline std::vector<BillboardDraw> billboard_draws;

inline auto billboard_turn(unsigned stack) {
    return std::ranges::find(billboard_draws,stack,&BillboardDraw::stack);
}

inline void begin_billboard(const Cpu &c,unsigned sprite,unsigned context,const Vector &anchor,
                            BillboardSource source) {
    using at1_model_transform::read_aligned;
    const auto stack=c.r[29].w[0];
    if(stack<0x100000+BillboardDraw::nested_bytes || stack>kRamSize-32 || (stack&15u) ||
       !sprite || sprite>kRamSize-160 || !context || context>kRamSize-1160)
        throw std::runtime_error("Invalid HSE billboard source");
    BillboardDraw draw{stack,sprite,context,kernel::current_thread(),source,anchor,
                       read_aligned<std::array<Vector,3>>(context+336),
                       read_aligned<Matrix>(context+80),read_aligned<Matrix>(context+144)};
    const auto existing=billboard_turn(stack);
    if(existing!=billboard_draws.end())*existing=draw;
    else billboard_draws.push_back(draw);
}

inline bool begin_field_turn(const Cpu &c) {
    using at1_model_transform::read_aligned;
    const auto actor=c.r[19].w[0];
    if(!actor || actor>kRamSize-416 || (actor&15u))
        throw std::runtime_error("Invalid ordinary field actor source");
    // Effects and transformed objects have their own source authors.
    if(ld32(actor+52) || ld32(actor+48))return false;
    const auto stack=c.r[29].w[0], context=c.r[18].w[0];
    if(stack>kRamSize-96 || (context&15u))
        throw std::runtime_error("Invalid ordinary field actor turn");
    auto anchor=read_aligned<Vector>(actor+96);
    const auto shake=read_aligned<Vector>(actor+400);
    for(unsigned lane=0;lane<3;++lane)
        anchor[lane]=fp::add(fp::add(anchor[lane],shake[lane]),ld32(field_origin_address+4u*lane));
    begin_billboard(c,actor+64,c.r[18].w[0],anchor,BillboardSource::field_actor);
    return true;
}

inline bool visible_billboard_source(unsigned sprite) {
    // Both private owners enter through 127A88, which skips these draws.
    return ld8(sprite+119)!=0 && static_cast<std::int16_t>(ld16(sprite+124))>=0;
}

inline void begin_attached_actor_turn(const Cpu &c) {
    const auto sprite=c.r[18].w[0];
    if(!sprite || sprite>kRamSize-160)
        throw std::runtime_error("Invalid HSE attachment source");
    if(!visible_billboard_source(sprite))return;
    begin_billboard(c,sprite,c.r[17].w[0],at1_model_transform::read_aligned<Vector>(sprite+32),
                    BillboardSource::attached_actor);
}

inline void begin_animation_effect_turn(const Cpu &c) {
    const auto sprite=c.r[29].w[0];
    if(sprite<0x100000+BillboardDraw::nested_bytes || sprite>kRamSize-160 || (sprite&15u))
        throw std::runtime_error("Invalid HSE animation effect source");
    if(!visible_billboard_source(sprite))return;
    const Vector anchor{fp::cvt_s_w(c.r[20].w[0]),fp::cvt_s_w(c.r[21].w[0]),
                        fp::cvt_s_w(c.r[22].w[0]),ld32(0x9a0d9cu)};
    begin_billboard(c,sprite,c.r[16].w[0],anchor,BillboardSource::animation_effect);
}

inline bool finish_field_turn(const Cpu &c) {
    const auto prior=billboard_turn(c.r[29].w[0]);
    if(prior==billboard_draws.end() || prior->source!=BillboardSource::field_actor ||
       prior->sprite!=c.r[19].w[0]+64u || prior->context!=c.r[18].w[0])return false;
    billboard_draws.erase(prior);
    return true;
}

inline void finish_effect_turn(const Cpu &c,BillboardSource source) {
    const auto prior=billboard_turn(c.r[29].w[0]);
    if(prior==billboard_draws.end())return;
    if(prior->source!=source)throw std::runtime_error("Wrong HSE effect draw owner");
    billboard_draws.erase(prior);
}

inline std::optional<BillboardSource> billboard_source(const Cpu &c) {
    const auto sp=c.r[29].w[0];
    if(sp<0x100000 || sp>kRamSize-464 || (sp&15u) || ld64(sp+296)!=0x127ab0)return {};
    switch(ld64(sp+352)) {
        case 0x1b5294: return BillboardSource::field_actor;
        case 0x12faac: return BillboardSource::attached_actor;
        case 0x180878: return BillboardSource::animation_effect;
        default: return {};
    }
}

inline const BillboardDraw *billboard_presentation(const Cpu &c,BillboardSource source) {
    const auto prior=billboard_turn(c.r[29].w[0]+BillboardDraw::nested_bytes);
    if(prior==billboard_draws.end() || prior->source!=source || prior->sprite!=c.r[20].w[0] ||
       prior->context!=c.r[30].w[0])
        return nullptr;
    return &*prior;
}

inline const BillboardDraw *field_presentation(const Cpu &c) {
    return billboard_source(c)==BillboardSource::field_actor ?
        billboard_presentation(c,BillboardSource::field_actor) : nullptr;
}

enum class MaterialRoute : std::uint8_t { regular, field_actor, effect_graph };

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
    Pose pose;
    LocalPart local;
    MaterialRoute material{};
    std::optional<std::array<unsigned,2>> billboard_scale;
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

inline const Pose *current_pose(const Cpu &c) {
    const auto *entry=active(c);
    return entry && entry->pose.group ? &entry->pose : nullptr;
}

inline const SourcePart *current_source(const Cpu &c) {
    const auto *pose=current_pose(c);
    if(!pose || pose->index>=pose->group->size())return nullptr;
    return &(*pose->group)[pose->index];
}

// 0x127CA4 leaves the admitted part's dimensions live through the guest
// texture calls. Their allocator spills s6/s7 even on native draw paths.
inline void set_part_dimensions(Cpu &c,const SourcePart &part) {
    set32(c.r[22],part.width);
    set32(c.r[23],part.height);
}

inline unsigned ordinal(const Cpu &c) {
    const auto *pose=current_pose(c);
    return pose ? pose->index : 0;
}

inline bool uses_material(const Cpu &c,MaterialRoute route) {
    const auto *entry=active(c);
    return entry && entry->material==route;
}

inline void material_route(const Cpu &c,MaterialRoute route) {
    auto *entry=active(c);
    if(!entry)throw std::runtime_error("HSE material without its invocation");
    entry->material=route;
}

inline void release(const Cpu &c) {
    if(auto *entry=active(c)) {
        entry->component=0;
        entry->part.reset();
        entry->local={};
        entry->material=MaterialRoute::regular;
    }
}

inline void finish(const Cpu &c) {
    const auto entry=find(c.r[29].w[0]);
    if(entry!=invocations.end())invocations.erase(entry);
}

inline void reset() {
    invocations.clear();
    billboard_draws.clear();
    for(auto &pose:local_poses)pose={};
}

inline void discard_thread(int thread) {
    std::erase_if(invocations,[thread](const Invocation &entry) { return entry.thread==thread; });
    std::erase_if(billboard_draws,[thread](const BillboardDraw &entry) { return entry.thread==thread; });
}

inline bool valid_source(unsigned stack,unsigned sprite,unsigned context) {
    return stack>=0x100000 && stack<=kRamSize-352 && !(stack&15) &&
        sprite && sprite<=kRamSize-160 && context && context<=kRamSize-1160;
}

inline void start(const Cpu &c,const Matrix &clip,bool authored,int thread=0) {
    const auto stack=c.r[29].w[0],sprite=c.r[20].w[0],context=c.r[30].w[0];
    if(!valid_source(stack,sprite,context))throw std::runtime_error("Invalid HSE projection source");
    Invocation value{stack,sprite,context,0,thread,clip,authored,{},{},{},MaterialRoute::regular,{}};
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
    c.r[5].d[0]=ld8(sprite+130);
    c.budget-=30+(x_unit ? 4 : 0)+(x_unit && y_unit ? 0 : 51);
    const auto thread=kernel::current_thread();
    if(const auto source=billboard_source(c)) {
        const auto *draw=billboard_presentation(c,*source);
        if(draw) {
            if(draw->thread!=thread)throw std::runtime_error("HSE source draw belongs to another thread");
            start(c,{},true,thread);
            active(c)->billboard_scale=std::array{x_unit && y_unit ? fp::kOne : x,x_unit && y_unit ? fp::kOne : y};
            return;
        }
        // Transformed field actors share this return PC, but deliberately
        // retain the shared published basis instead of a billboard turn.
        if(*source!=BillboardSource::field_actor)
            throw std::runtime_error("HSE source draw lost its billboard placement");
    }
    const auto continuation=ld32(stack+296);
    const bool projected_effect=continuation==0x127a58;
    const auto source=(context+208)&~15u;
    const auto stored=at1_model_transform::read_aligned<Matrix>(source);
    Matrix clip=stored;
    bool authored=true;
    if(!x_unit || !y_unit) {
        clip=scaled(stored,x,y);
        if(projected_effect) {
            // The projected effect sequence consumes the scaled context in
            // later passes. Its matrix also feeds remaining source VU users.
            publish_basis(c,source,stored,clip);
        }
    } else {
        // The shared field, battle and effect authors also deliver an
        // active source transform to consumers outside this invocation.
        std::memcpy(clip.data(),&c.vu0.vf[20],sizeof clip);
        authored=clip==stored;
    }
    start(c,clip,authored,thread);
}

inline bool select_pose(Cpu &c) {
    auto *entry=active(c);
    if(!entry)throw std::runtime_error("HSE cel without its source transform");
    const auto actor=entry->sprite;
    const auto animation=ld16(actor+124),frame=ld16(actor+126);
    const auto &clip=at1_hse_timeline::resolve(ld32(actor+8),animation);
    c.budget-=27;
    if(frame>=unsigned(clip.size()))return false;
    const auto &cel=clip[frame];
    entry->pose={clip.group(cel),cel.x,cel.y,0};
    if(!entry->pose.group || entry->pose.group->empty())return false;
    c.budget-=11;
    set32(c.r[19],entry->pose.group->front().offset);
    return true;
}

inline bool advance_pose(Cpu &c) {
    auto *entry=active(c);
    if(!entry || !entry->pose.group)throw std::runtime_error("HSE part without its current cel");
    release(c);
    const auto next=++entry->pose.index;
    c.budget-=6;
    if(next>=entry->pose.group->size())return false;
    set32(c.r[19],(*entry->pose.group)[next].offset);
    return true;
}

inline void observe_projection(Cpu &c,Invocation &entry,unsigned component,const LocalPart &local) {
    if(entry.billboard_scale) {
        const auto source=billboard_source(c);
        const auto *draw=source ? billboard_presentation(c,*source) : nullptr;
        if(!draw || draw->thread!=entry.thread)throw std::runtime_error("HSE projection lost its billboard turn");
        const auto [x,y]=*entry.billboard_scale;
        entry.clip=draw->clip();
        if(x!=fp::kOne || y!=fp::kOne)entry.clip=scaled(entry.clip,x,y);
        entry.billboard_scale.reset();
    }
    const auto value=project(entry.clip,std::span(local.corners).first(local.count));
    set32(c.r[2],value.visible ? 0u : UINT32_MAX);
    entry.component=value.projected ? component : 0;
    entry.part=value.projected;
    entry.local=local;
    c.budget-=value.clocks;
}

inline unsigned project_source_part(Cpu &c) {
    auto *entry=active(c);
    const auto *part=current_source(c);
    if(!entry || !part)throw std::runtime_error("HSE projection without a source part");
    const auto slot=(part->flags>>14)&31;
    const auto image=static_cast<std::int16_t>(ld16(entry->sprite+52+slot*2));
    c.r[21].sd[0]=image;
    c.budget-=7;
    if(image<0)return 0;

    const auto appearance=orientation(c);
    const auto &pose=entry->pose;
    auto &cache=local_poses[(entry->sprite>>4)&255];
    if(cache.group.lock()!=pose.group || cache.x!=pose.x || cache.y!=pose.y || cache.orientation!=appearance) {
        cache.group=pose.group;
        cache.x=pose.x;
        cache.y=pose.y;
        cache.orientation=appearance;
        cache.parts.assign(pose.group->size(),std::nullopt);
    }
    auto &local=cache.parts[pose.index];
    if(!local)local=local_geometry(pose,*part,appearance);
    set_part_dimensions(c,*part);
    const unsigned continuation=local->count==2 ? 0x127e40 : local->rotated ? 0x1284f8 : 0x128144;
    set32(c.r[31],continuation);
    c.pc=continuation;
    const bool mirror_x=appearance.flags&2,mirror_y=appearance.flags&4;
    const bool check_rotation=(unsigned(part->rotation+appearance.rotation)&4095u)!=0;
    // Keep source-time accounting at each part and material boundary. The
    // native turn and projection complete together before the next yield.
    const auto geometry_clocks=local->rotated ? 109+3*mirror_x+3*mirror_y+int(local->turn_clocks) :
        3+(local->count==2 ? 32 : 41)-mirror_x-mirror_y;
    c.budget-=44+(check_rotation ? 8 : 0)+geometry_clocks;
    observe_projection(c,*entry,part->offset,*local);
    return continuation;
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
        bool needs_billboard_clip=bool(value.billboard_scale);
        s.pod(needs_billboard_clip);
        if(needs_billboard_clip) {
            if(s.loading())value.billboard_scale.emplace();
            s.pod(*value.billboard_scale);
        }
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
        s.pod(value.local.count);s.pod(value.local.rotated);s.pod(value.local.turn_clocks);
        s.pod(value.material);
        if((value.local.count!=0 && value.local.count!=2 && value.local.count!=4) ||
           value.material>MaterialRoute::effect_graph)
            throw std::runtime_error("Invalid HSE local part in state");
        for(unsigned n=0;n<value.local.count;++n)s.pod(value.local.corners[n]);
        bool has_pose=bool(value.pose.group);
        s.pod(has_pose);
        if(has_pose) {
            auto size=s.count(s.saving() ? value.pose.group->size() : 0);
            s.pod(value.pose.x);s.pod(value.pose.y);s.pod(value.pose.index);
            if(size>127 || value.pose.index>size)throw std::runtime_error("Invalid HSE cel in state");
            auto restored_group=s.loading() ? std::make_shared<at1_hse_timeline::Group>() : nullptr;
            if(restored_group)restored_group->reserve(size);
            for(unsigned n=0;n<size;++n) {
                SourcePart source=s.saving() ? (*value.pose.group)[n] : SourcePart{};
                s.pod(source.offset);s.pod(source.flags);s.pod(source.size_flags);
                s.pod(source.u);s.pod(source.v);s.pod(source.width);s.pod(source.height);s.pod(source.rotation);
                s.pod(source.x);s.pod(source.y);s.pod(source.x_scale);s.pod(source.y_scale);
                if(!source.offset || source.offset>kRamSize-28 || (source.offset&3u))
                    throw std::runtime_error("Invalid HSE source part in state");
                if(restored_group)restored_group->push_back(source);
            }
            if(restored_group)value.pose.group=std::move(restored_group);
        }
        if(s.loading()) {
            if(std::ranges::find(restored,value.stack,&Invocation::stack)!=restored.end())
                throw std::runtime_error("Duplicate HSE projection in state");
            restored.push_back(value);
        }
    }
    s.tag("hse-bill");
    const auto turns=s.count(billboard_draws.size());
    if(turns>255)throw std::runtime_error("Invalid HSE billboard turn count");
    std::vector<BillboardDraw> saved;
    if(s.loading())saved.reserve(turns);
    for(unsigned i=0;i<turns;++i) {
        auto value=s.saving() ? billboard_draws[i] : BillboardDraw{};
        s.pod(value.stack);s.pod(value.sprite);s.pod(value.context);s.pod(value.thread);
        s.pod(value.source);s.pod(value.anchor);s.pod(value.axes);s.pod(value.view);s.pod(value.projection);
        if(value.stack<BillboardDraw::nested_bytes || value.stack>kRamSize-32 ||
           !valid_source(value.stack-BillboardDraw::nested_bytes,value.sprite,value.context) ||
           value.thread<0 || value.thread>255 ||
           value.source>BillboardSource::animation_effect ||
           (value.source==BillboardSource::animation_effect && value.sprite!=value.stack))
            throw std::runtime_error("Invalid saved HSE billboard turn");
        if(s.loading()) {
            if(std::ranges::find(saved,value.stack,&BillboardDraw::stack)!=saved.end())
                throw std::runtime_error("Duplicate HSE billboard turn in state");
            saved.push_back(value);
        }
    }
    if(s.loading()) {
        for(const auto &invocation:restored) {
            if(!invocation.billboard_scale && invocation.material!=MaterialRoute::field_actor)continue;
            const auto turn=std::ranges::find(saved,invocation.stack+BillboardDraw::nested_bytes,&BillboardDraw::stack);
            if(turn==saved.end() || turn->sprite!=invocation.sprite || turn->context!=invocation.context ||
               turn->thread!=invocation.thread ||
               (invocation.material==MaterialRoute::field_actor && turn->source!=BillboardSource::field_actor))
                throw std::runtime_error("Saved HSE invocation lost its billboard turn");
        }
        invocations.swap(restored);
        billboard_draws.swap(saved);
    }
}

}
