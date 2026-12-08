#pragma once
// Field camera publications from the five authenticated unit_0028 builders.
// Their temporary camera-world matrix is the source of pose; context +144
// is a separate projection and is never decomposed to invent a camera.
#include "at1_scene_source.hpp"
#include "at1_visual_state.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include <array>
#include <bit>
#include <cstring>

namespace ps2::field_camera {
// Source camera projection uses the retail VU accumulation grouping, not
// host matrix multiplication/FMA. Mask/flag differences belong to the live
// source point: composition records final flags, a Qmap corner does not.
template<unsigned First,unsigned Result,bool Flags>
inline void project_column(Vu0Regs &v,const Reg128 &input) noexcept {
    vu::mulabc4<0>(v,15,First,input.w[0]);
    vu::maddabc4<0>(v,15,First+1,input.w[1]);
    vu::maddabc4<0>(v,15,First+2,input.w[2]);
    vu::maddbc4<Flags>(v,15,Result,First+3,input.w[3]);
}

inline void finish_qmap_corner(Vu0Regs &v,std::uint32_t one) noexcept {
    vu::div(v,one,v.vf[5].w[3]);
    vu::mulbc4<true>(v,14,5,5,v.q);
    vu::ftoi4(v,15,6,5,4);
    vu::ftoi4(v,3,6,5,0);
}

// Value-only form for the render worker: the VU's temporary registers and
// MAC/sticky flags are not observable here. Keep its exact lane arithmetic,
// using the integer fallback for exponent-255/limit cases as the live VU does.
inline Reg128 source_product(const std::array<Reg128,4> &m,const Reg128 &x) noexcept {
    u32x4 bad{};
    auto r=vu::v4::mul(m[0].uw4,vu::v4::splat(x.w[0]),bad);
    for(unsigned j=1;j<3;++j)
        r=vu::v4::madd(r,m[j].uw4,vu::v4::splat(x.w[j]),bad);
    const auto w=x.w[3];
    if(w==0x3f800000u) {
        // Multiplication by one preserves the normal lanes and flushes
        // signed denormals, exactly like the retail operation.
        bad|=(u32x4)((m[3].uw4&0x7f800000u)==0x7f800000u);
        r=vu::v4::add(r,m[3].uw4,bad);
    } else if(!(w&fp::kAbs)) {
        // The original add of signed zero leaves nonzero lanes intact.
        // A zero sum retains a minus sign only if both zeros are negative.
        const auto product_sign=(m[3].uw4^vu::v4::splat(w))&fp::kSign;
        const auto zero=(u32x4)((r&fp::kAbs)==0u);
        r&=~zero|product_sign;
    } else {
        r=vu::v4::madd(r,m[3].uw4,vu::v4::splat(w),bad);
    }
    Reg128 result;
    result.uw4=r;
    for(auto lanes=vu::v4::tops(bad);lanes;lanes&=lanes-1) {
        const auto i=std::countr_zero(lanes);
        auto value=fp::mul(m[0].w[i],x.w[0]);
        for(unsigned j=1;j<4;++j)value=fp::add(value,fp::mul(m[j].w[i],x.w[j]));
        result.w[i]=value;
    }
    return result;
}

inline Reg128 fixed_corner(const Reg128 &clip) noexcept {
    const auto q=fp::div(0x3f800000u,clip.w[3]).value;
    u32x4 bad{};
    Reg128 divided=clip,result;
    divided.uw4=vu::v4::mul(clip.uw4,vu::v4::splat(q),bad);
    for(auto lanes=vu::v4::tops(bad)&7u;lanes;lanes&=lanes-1) {
        const auto i=std::countr_zero(lanes);
        divided.w[i]=fp::mul(clip.w[i],q);
    }
    for(unsigned i=0;i<3;++i)result.w[i]=fp::to_fixed(divided.w[i],i==2 ? 0 : 4);
    result.w[3]=fp::to_fixed(clip.w[3],0);
    return result;
}

// Qmap's billboard columns are already authored in camera space. Only the
// anchor is transformed into camera space by the view. Applying the field
// picker's P*V to the entire local quad, or reassociating P*(V*anchor),
// changes the result. This value-only helper is the CPU oracle used by the
// source/GPU contracts; production world geometry is projected by the shader.
template<std::size_t Count,unsigned Kind>
inline bool qmap_projected(const scene_source::Qmap &source,std::array<Reg128,Count> &out) noexcept {
    if(source.version!=scene_source::qmap_version || source.kind!=Kind ||
       !scene_source::valid(source) || source.anchor[3]!=1.f)return false;
    for(const auto &column:source.billboard)if(column[3]!=0.f)return false;
    for(unsigned i=0;i<Count;++i)if(source.local[i][3]!=1.f)return false;

    std::array<Reg128,4> view,projection,placed;
    Reg128 anchor,local;
    std::memcpy(view.data(),source.camera.view.data(),64);
    std::memcpy(projection.data(),source.camera.projection.data(),64);
    std::memcpy(&anchor,source.anchor.data(),16);
    std::memcpy(placed.data(),source.billboard.data(),48);
    placed[3]=source_product(view,anchor);
    for(auto &column:placed)column=source_product(projection,column);
    for(unsigned i=0;i<Count;++i) {
        std::memcpy(&local,source.local[i].data(),16);
        out[i]=fixed_corner(source_product(placed,local));
    }
    return true;
}

inline bool qmap_corners(const scene_source::Qmap &source,std::array<Reg128,4> &out) noexcept {
    return qmap_projected<4,scene_source::qmap_quad>(source,out);
}
inline bool qmap_rect_corners(const scene_source::Qmap &source,std::array<Reg128,2> &out) noexcept {
    return qmap_projected<2,scene_source::qmap_rectangle>(source,out);
}

// An ordered model may borrow a matrix-only camera's first observation
// from this slot. Before a second key can change the channel, pending
// draws take ownership of its exact starting curve and its subscription.
struct PendingMatrixCamera {
    virtual void preserve()=0;
    virtual std::shared_ptr<const scene_source::VisualWorldState> resolve(const scene_source::Camera &authored)=0;
protected:
    ~PendingMatrixCamera()=default;
};
struct Publication {
    unsigned context{}, source{};
    scene_source::Camera camera{};
    std::shared_ptr<const scene_source::Camera> lease{};
    visual_state::CameraOwner visual{};
    std::shared_ptr<const scene_source::VisualWorldState> draw_state{};
    bool first_matrix{};
    std::weak_ptr<PendingMatrixCamera> pending_matrix{};
};
inline void begin_key(Publication &slot,unsigned context,scene_source::VisualTime time,bool matrices=false) {
    const bool new_timeline=slot.context!=context || slot.visual.resets_on(time);
    // Closed/discarded channels cannot receive a successor. Borrowed draws
    // already carry their exact first matrices, so no camera credit is needed.
    if(new_timeline)slot.visual.reset();
    else if(auto pending=slot.pending_matrix.lock())pending->preserve();
    slot.first_matrix=matrices && !slot.visual.current();
    slot.pending_matrix.reset();
    slot.draw_state.reset();
}
inline std::array<Publication,visual_state::CameraFrame::capacity> cameras{};
inline std::uint64_t producer_epoch{}, publication_serial{};
inline std::uint32_t generation_serial{};
inline unsigned next{};
inline bool span(unsigned p,unsigned n) noexcept {return p && p<=kRamSize-n;}
inline bool current_epoch() noexcept {
    const auto id=scene_source::world_epoch.load(std::memory_order_relaxed);
    if(!id || id>UINT32_MAX)return false;
    if(producer_epoch!=id) {
        producer_epoch=id;cameras={};generation_serial=next=0;
    }
    return true;
}
inline void cut(unsigned source) noexcept {
    if(!current_epoch())return;
    for(auto &p:cameras) if(p.source==source)p.camera.generation=0;
}

inline void cut_yaw(const Cpu &cpu) noexcept {
    if(cpu.r[31].w[0]!=0x1a2994u)cut(cpu.r[4].w[0]);
}

// Check the captured source against the actual view using the original
// 341D88 multiply/add/subtract grouping, then the field owner's EE bias
// additions. This is once per camera publication, never per draw/vertex.
inline bool source_view(const Cpu &cpu,const scene_source::Camera &camera) noexcept {
    Vu0Regs v{};
    std::memcpy(&v.vf[5],camera.eye.data(),16);
    v.vf[4].w[3]=v.vf[5].w[3];
    v.vf[9]=v.vf[4];
    scene_source::Matrix expected{};
    for(unsigned column=0;column<3;++column) {
        for(unsigned row=0;row<3;++row)
            std::memcpy(&v.vf[6+column].w[row],&camera.axes[row][column],4);
        std::memcpy(expected[column].data(),&v.vf[6+column],16);
    }
    vu::mulabc4<0>(v,14,6,v.vf[5].w[0]);
    vu::maddabc4<0>(v,14,7,v.vf[5].w[1]);
    vu::maddbc4<0>(v,14,4,8,v.vf[5].w[2]);
    vu::sub4<1>(v,14,4,9,4);
    auto fcr=cpu.fcr31;
    for(unsigned axis=0;axis<2;++axis) {
        std::uint32_t bias;std::memcpy(&bias,&camera.bias_zoom[axis],4);
        v.vf[4].w[axis]=fp::ee::add(fcr,v.vf[4].w[axis],bias);
    }
    std::memcpy(expected[3].data(),&v.vf[4],16);
    return !std::memcmp(expected.data(),camera.view.data(),sizeof expected);
}

enum class CameraWrite { endpoint, cut, focus_probe };

inline void publish(const Cpu &cpu,unsigned context,unsigned source,unsigned world,
                    CameraWrite write=CameraWrite::endpoint) noexcept {
    if((context&15u) || (source&15u) || (world&15u) ||
       !span(context,1184) || !span(source,264) || !span(world,64) || !current_epoch())return;
    const auto overlaps=[](unsigned a,unsigned n,unsigned b,unsigned m){return a<b+m && b<a+n;};
    if(overlaps(context,1184,source,264) || overlaps(context,1184,world,64) || overlaps(source,264,world,64))return;
    scene_source::Camera value;
    value.identity=(std::uint64_t(context)<<32)|source;
    std::memcpy(value.view.data(),ram_access_range(context+80, sizeof value.view),sizeof value.view);
    std::memcpy(value.projection.data(),ram_access_range(context+144, sizeof value.projection),sizeof value.projection);
    std::memcpy(value.axes.data(),ram_access_range(world, sizeof value.axes),sizeof value.axes);
    std::memcpy(value.eye.data(),ram_access_range(world+48, sizeof value.eye),sizeof value.eye);
    std::memcpy(value.bias_zoom.data(),ram_access_range(source+128, 8),8);
    std::memcpy(&value.bias_zoom[2],ram_access_range(source+232, 4),4);
    if(!scene_source::finite(value.view) || !scene_source::finite(value.projection) ||
       !scene_source::finite(value.axes) || !scene_source::finite(value.eye) ||
       !scene_source::finite(value.bias_zoom) || value.eye[3]!=1.f ||
       value.axes[0][3]!=0.f || value.axes[1][3]!=0.f || value.axes[2][3]!=0.f ||
       !source_view(cpu,value))return;
    Publication *slot=nullptr;
    for(auto &p:cameras) if(p.context==context){slot=&p;break;}
    if(!slot) for(auto &p:cameras) if(!p.context){slot=&p;break;}
    if(!slot)slot=&cameras[next++%cameras.size()];
    value.generation=slot->context==context && slot->source==source && write!=CameraWrite::cut
        ? slot->camera.generation : 0;
    if(!value.generation) {
        if(generation_serial==UINT32_MAX)return;
        value.generation=(producer_epoch<<32)|++generation_serial;
    }
    if(publication_serial==UINT64_MAX)return;
    value.sample=++publication_serial;
    value.time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
    // A scratch focus probe may update the observed field-camera registers,
    // but it does not replace the authored camera curve or cut its channel.
    // Preserve a borrowed first key only when a real successor is published.
    if(write!=CameraWrite::focus_probe || slot->context!=context)begin_key(*slot,context,value.time);
    slot->context=context;slot->source=source;slot->camera=value;slot->lease.reset();
    const auto trace_source=scene_trace::authored_source();
    if(write==CameraWrite::focus_probe) {
        if(trace_source)scene_trace::ee(value.time.epoch,trace_source,scene_trace::Stage::camera_focus_probe,{},&value);
    } else {
        slot->visual.publish(value,false,trace_source);
    }
}

// At 1A3024 the target setter has finished writing the original matrices.
// Its caller at 1A22F4 uses the adjusted eye to update the field focus, then
// writes the drawable camera at 1A271C. Keep the intermediate matrices
// available to immediate consumers without letting them close a scene curve.
inline void publish_target_camera(const Cpu &cpu,unsigned context,unsigned source,unsigned world) noexcept {
    const auto sp=cpu.r[29].w[0];
    const bool focus_probe=span(sp,192) && ld64(sp+184)==0x1a22f4u;
    publish(cpu,context,source,world,focus_probe ? CameraWrite::focus_probe : CameraWrite::endpoint);
}

inline Publication *find_publication(unsigned context) noexcept {
    if(!current_epoch() || generation_serial==UINT32_MAX ||
       publication_serial==UINT64_MAX || !span(context,208))return nullptr;
    for(auto &p:cameras) if(p.context==context && p.camera.generation &&
        !std::memcmp(p.camera.view.data(),ram_access_range(context+80, sizeof p.camera.view),sizeof p.camera.view) &&
        !std::memcmp(p.camera.projection.data(),ram_access_range(context+144, sizeof p.camera.projection),sizeof p.camera.projection))return &p;
    return nullptr;
}
inline const scene_source::Camera *find(unsigned context) noexcept {
    const auto *publication=find_publication(context);
    return publication ? &publication->camera : nullptr;
}

// The model camera shares the actual field publication when the source
// matrices agree. This also admits the independently authored battle camera
// below, without extracting a pose from a projected matrix.
inline const scene_source::Camera *find_matrices(const scene_source::Matrix &view,
                                                const scene_source::Matrix &projection) noexcept {
    if(!current_epoch())return nullptr;
    for(const auto &entry:cameras)if(entry.camera.generation &&
        !std::memcmp(entry.camera.view.data(),view.data(),sizeof view) &&
        !std::memcmp(entry.camera.projection.data(),projection.data(),sizeof projection))
        return &entry.camera;
    return nullptr;
}

// 12C9B8 supplies position, direction and up to the retail 342278 camera
// constructor. Its guest frame contains the original world pose immediately
// after 341D88 publishes the inverse view. Capture that source value before
// the constructor restores its frame; all normal game stores remain intact.
inline void publish_look_at(const Cpu &cpu) noexcept {
    constexpr unsigned context=0xc26870,source=context+400;
    const auto sp=cpu.r[29].w[0];
    if(!span(sp,176) || cpu.r[20].w[0]!=context+64 ||
       ld64(sp+160)!=0x12c9dcu || !current_epoch())return;
    scene_source::Camera value;
    value.identity=(std::uint64_t(context)<<32)|source;
    std::memcpy(value.view.data(),ram_access_range(context+64, sizeof value.view),sizeof value.view);
    std::memcpy(value.projection.data(),ram_access_range(context, sizeof value.projection),sizeof value.projection);
    std::memcpy(value.axes.data(),ram_access_range(sp, sizeof value.axes),sizeof value.axes);
    std::memcpy(value.eye.data(),ram_access_range(sp+48, sizeof value.eye),sizeof value.eye);
    value.bias_zoom={0,0,1,0};
    if(!scene_source::finite(value.view) || !scene_source::finite(value.projection) ||
       !scene_source::finite(value.axes) || !scene_source::finite(value.eye) ||
       value.eye[3]!=1.f || !source_view(cpu,value))return;
    Publication *slot=nullptr;
    for(auto &entry:cameras)if(entry.context==context){slot=&entry;break;}
    if(!slot)for(auto &entry:cameras)if(!entry.context){slot=&entry;break;}
    if(!slot)slot=&cameras[next++%cameras.size()];
    value.generation=slot->context==context && slot->source==source ? slot->camera.generation : 0;
    if(!value.generation) {
        if(generation_serial==UINT32_MAX)return;
        value.generation=(producer_epoch<<32)|++generation_serial;
    }
    if(publication_serial==UINT64_MAX)return;
    value.sample=++publication_serial;
    value.time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
    begin_key(*slot,context,value.time);
    slot->context=context;slot->source=source;slot->camera=value;slot->lease.reset();
    slot->visual.publish(value,false,scene_trace::authored_source());
}
// Other authored contexts (battle, orthographic background and interface
// scenes) already publish an exact view/projection pair in the same source
// ABI. They can render resident geometry before a camera-pose author has been
// recovered for that context. Hold those exact matrices and cut on any change;
// never infer an intermediate camera pose from a projected object or matrix.
inline Publication *hold_matrix_publication(unsigned context,const scene_source::Matrix &view,
                                            const scene_source::Matrix &projection) noexcept {
    if(!context || !current_epoch() || generation_serial==UINT32_MAX ||
       publication_serial==UINT64_MAX)return nullptr;
    for(auto &entry:cameras)if(entry.context==context && !entry.source && entry.camera.generation &&
        entry.camera.time.epoch==scene_source::visual_epoch &&
        !std::memcmp(entry.camera.view.data(),view.data(),sizeof view) &&
        !std::memcmp(entry.camera.projection.data(),projection.data(),sizeof projection))return &entry;
    if(!scene_source::finite(view) || !scene_source::finite(projection))return nullptr;
    scene_source::Camera value;
    value.view=view;value.projection=projection;value.identity=std::uint64_t(context)<<32;
    value.generation=(producer_epoch<<32)|++generation_serial;value.sample=++publication_serial;
    // A fixed marker permits object interpolation under an unchanged source
    // view. A changed matrix has a new generation and keeps its exact endpoint.
    value.axes={scene_source::Vector{1,0,0,0},scene_source::Vector{0,1,0,0},scene_source::Vector{0,0,1,0}};
    value.eye={0,0,0,1};value.bias_zoom={0,0,1,0};
    Publication *slot=nullptr;
    for(auto &entry:cameras)if(entry.context==context){slot=&entry;break;}
    if(!slot)for(auto &entry:cameras)if(!entry.context){slot=&entry;break;}
    if(!slot)slot=&cameras[next++%cameras.size()];
    value.time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
    begin_key(*slot,context,value.time,true);
    slot->context=context;slot->source=0;slot->camera=value;slot->lease.reset();
    slot->visual.publish(value,true,scene_trace::authored_source());return slot;
}
inline const scene_source::Camera *hold_matrices(unsigned context,const scene_source::Matrix &view,
                                               const scene_source::Matrix &projection) noexcept {
    const auto *publication=hold_matrix_publication(context,view,projection);
    return publication ? &publication->camera : nullptr;
}
inline const scene_source::Camera *resolve_matrices(unsigned context) noexcept {
    if((context&15u) || !span(context,208))return nullptr;
    scene_source::Matrix view,projection;
    std::memcpy(view.data(),ram_access_range(context+80, sizeof view),sizeof view);
    std::memcpy(projection.data(),ram_access_range(context+144, sizeof projection),sizeof projection);
    return hold_matrices(context,view,projection);
}
inline const scene_source::Camera *resolve(unsigned context) noexcept {
    if(const auto *published=find(context))return published;
    return resolve_matrices(context);
}

// Retained placements share the exact sample without embedding it in each
// transport item. Replacing a camera publication drops only the owner's copy.
inline const std::shared_ptr<const scene_source::Camera> *camera_lease(Publication &publication) {
    if(!publication.lease || publication.lease->sample!=publication.camera.sample)
        publication.lease=std::make_shared<const scene_source::Camera>(publication.camera);
    return &publication.lease;
}
inline Publication *visual_publication(const scene_source::Camera &camera) noexcept {
    for(auto &publication:cameras) {
        const auto &source=publication.camera;
        const auto &curve=publication.visual.current();
        if(source.identity==camera.identity && source.generation==camera.generation &&
           source.sample==camera.sample && curve && curve->end_sample()==camera.sample)
            return &publication;
    }
    return nullptr;
}
// A live camera slot owns one immutable draw snapshot. A caller that has
// already authenticated the publication need not search the registry again.
inline std::shared_ptr<const scene_source::VisualWorldState> visual_snapshot(
        Publication &publication,scene_source::VisualTime time) {
    auto &state=publication.draw_state;
    const auto &curve=publication.visual.current();
    if(!state || state->camera!=curve || state->time!=time)
        state=std::make_shared<const scene_source::VisualWorldState>(
            scene_source::VisualWorldState{time,{},{},curve,publication.visual.updates()});
    return state;
}
inline std::shared_ptr<const scene_source::VisualWorldState> detached_visual_snapshot(const scene_source::Camera &camera) {
    using State=scene_source::VisualWorldState;
    struct Detached {
        scene_source::Camera camera;
        std::shared_ptr<const State> state;
    };
    static Detached last;
    if(!last.state || last.camera!=camera) {
        auto curve=std::make_shared<const visual_state::CameraCurve>(camera,camera,true);
        last={camera,std::make_shared<const State>(State{camera.time,{},{},std::move(curve)})};
    }
    return last.state;
}
inline std::shared_ptr<const scene_source::VisualWorldState> visual_snapshot(const scene_source::Camera &camera) {
    if(auto *publication=visual_publication(camera))return visual_snapshot(*publication,camera.time);
    return detached_visual_snapshot(camera);
}
inline std::shared_ptr<const visual_state::CameraCurve> visual_lease(const scene_source::Camera &camera) {
    return visual_snapshot(camera)->camera;
}
inline std::shared_ptr<const visual_state::CoefficientChannel<visual_state::CameraCurve>>
visual_updates(const scene_source::Camera &camera) noexcept {
    const auto *publication=visual_publication(camera);
    return publication ? publication->visual.updates() : nullptr;
}
// Called once at the EE source boundary, before later camera publications
// can compact the interval needed by this queued source. No draw traversal.
inline visual_state::CameraFrame seal_visual_cameras(std::int64_t time_ns) {
    visual_state::CameraFrame frame;
    if(!current_epoch())return frame;
    for(auto &publication:cameras) {
        const auto &curve=publication.visual.current();
        if(curve && curve->epoch()==scene_source::visual_epoch)
            frame.bindings[frame.count++]=publication.visual.seal(time_ns);
    }
    return frame;
}
inline const std::shared_ptr<const scene_source::Camera> *hold_matrices_lease(
    unsigned context,const scene_source::Matrix &view,const scene_source::Matrix &projection) {
    auto *publication=hold_matrix_publication(context,view,projection);
    return publication ? camera_lease(*publication) : nullptr;
}
inline const std::shared_ptr<const scene_source::Camera> *resolve_lease(unsigned context) {
    auto *publication=find_publication(context);
    if(!publication) {
        const auto *camera=resolve_matrices(context);
        if(!camera)return nullptr;
        for(auto &entry:cameras) if(&entry.camera==camera) {
            publication=&entry;
            break;
        }
    }
    return publication ? camera_lease(*publication) : nullptr;
}

// The ordinary field draw composes this exact world-to-clip matrix once
// with the retail VU grouping. Picking can consume the matching camera
// sample directly, not the per-object draw basis stored at context +208.
using WorldMatrix = std::array<float,16>;
struct WorldProjection {
    unsigned context{};
    std::uint64_t generation{}, sample{};
    WorldMatrix matrix{};
};
inline WorldProjection world_projection{};

inline void publish_world_projection(unsigned context) noexcept {
    world_projection.context=0;
    if(!span(context,1024) || (context&15u))return;
    // Picking observes this producer before floor and character draws resolve
    // their camera. Bind the exact matrix pair here even on the first frame
    // of a matrix-only view, so both consumers receive the same generation.
    const auto *camera=resolve(context);
    if(!camera)return;
    std::memcpy(world_projection.matrix.data(),ram_access_range(context+960, sizeof(WorldMatrix)),sizeof(WorldMatrix));
    world_projection.generation=camera->generation;
    world_projection.sample=camera->sample;
    world_projection.context=context;
}

inline const WorldMatrix *world_matrix(unsigned context) noexcept {
    const auto &p=world_projection;
    if(!context || p.context!=context || !span(context,1024))return nullptr;
    const auto *camera=find(context);
    if(!camera || p.generation!=camera->generation || p.sample!=camera->sample ||
       std::memcmp(p.matrix.data(),ram_access_range(context+960, sizeof p.matrix),sizeof p.matrix))return nullptr;
    return &p.matrix;
}
// The two floor-roster entries load this basis before any polygon culling.
// Use the same immutable P*V sample as field picking; the physical +960
// read remains authoritative for direct continuations, stale/orphaned
// publications and unusual guest/scratch layouts.
struct FloorPose {
    unsigned context{};
    scene_source::Matrix model{};
    scene_source::Camera camera{};
};
inline FloorPose floor_pose{};
inline void load_floor_basis(Cpu &c) {
    const auto model=c.r[16].w[0],context=c.r[18].w[0];
    floor_pose={};
    if(span(model,64))if(const auto *camera=resolve(context)) {
        floor_pose.context=context;floor_pose.camera=*camera;
        std::memcpy(floor_pose.model.data(),ram_access_range(model, sizeof floor_pose.model),sizeof floor_pose.model);
    }
    for(unsigned i=0;i<4;++i)ld128((model+16*i)&~15u,c.vu0.vf[16+i]);
    set32(c.r[15],context+960u);
    if(!(context&15u) && context<=kRamSize-1024 && model==context+16u) {
        if(const auto *world=world_matrix(context)) {
            std::memcpy(c.vu0.vf+20,world->data(),64);
            return;
        }
    }
    for(unsigned i=0;i<4;++i)ld128((c.r[15].w[0]+16*i)&~15u,c.vu0.vf[20+i]);
}

} // namespace ps2::field_camera
