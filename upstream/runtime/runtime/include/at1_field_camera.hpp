#pragma once
// Field camera publications from the five authenticated unit_0028 builders.
// Their temporary camera-world matrix is the source of pose; context +144
// is a separate projection and is never decomposed to invent a camera.
#include "at1_world_map_timing.hpp"
#include "at1_model_matrix.hpp"
#include "at1_scene_source.hpp"
#include "at1_visual_state.hpp"
#include "ps2/ee_clock.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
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

// Ordered World draws carry the full authored camera in their FIFO operand.
// A fresh matrix registration has no preceding key. Until a
// successor is authored, every sample of its curve is that exact camera.
// Borrow the live EE registration. Upon an edit, preserve() pins the original
// history before publication. Eviction without an edit closes the timeline.
class PendingMatrixCamera {
    using State=scene_source::VisualWorldState;
    std::weak_ptr<const State> first_;
    std::weak_ptr<const visual_state::CameraChannel> updates_;
    // EE only. The consumer locks first_; the two shared owners overlap
    // when the registration transfers its obligation to this receipt.
    std::shared_ptr<const State> retained_;
    // Render thread only. A scene tape can keep the sampled state after
    // the FIFO consumes this receipt without holding any transport credit.
    std::weak_ptr<const State> resolved_;
public:
    explicit PendingMatrixCamera(const std::shared_ptr<const State> &state)
        :first_(state),updates_(state->camera_updates) {}
    void preserve() {
        if(!retained_)retained_=first_.lock();
    }
    std::shared_ptr<const State> resolve(const scene_source::Camera &authored) {
        if(auto original=first_.lock())return original;
        if(auto ready=resolved_.lock())return ready;
        auto state=std::make_shared<State>();
        state->time=authored.time;
        if(auto channel=updates_.lock()) {
            // An independently retained source seal still owns this exact
            // channel. No successor was published after its first matrix.
            state->camera=channel->lease();
            state->camera_updates=std::move(channel);
        } else {
            state->camera=std::make_shared<const visual_state::CameraCurve>(scene_source::Camera{},authored,true);
        }
        resolved_=state;
        return state;
    }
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

enum class CameraWrite { endpoint, cut, focus_probe, matrices };

// Matrix-only contexts cut on every change. Authored endpoints continue the
// existing generation, except when the source explicitly starts a new shot.
inline Publication *publish_camera(unsigned context,unsigned source,scene_source::Camera &value,
                                   CameraWrite write) noexcept {
    const bool matrices=write==CameraWrite::matrices;
    value.identity=(std::uint64_t(context)<<32)|source;
    Publication *slot=nullptr;
    for(auto &p:cameras) if(p.context==context){slot=&p;break;}
    if(!slot) for(auto &p:cameras) if(!p.context){slot=&p;break;}
    if(!slot)slot=&cameras[next++%cameras.size()];
    value.generation=slot->context==context && slot->source==source && write!=CameraWrite::cut && !matrices
        ? slot->camera.generation : 0;
    if(!value.generation) {
        if(generation_serial==UINT32_MAX)return nullptr;
        value.generation=(producer_epoch<<32)|++generation_serial;
    }
    if(publication_serial==UINT64_MAX)return nullptr;
    value.sample=++publication_serial;
    value.time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
    // A scratch focus probe may update the observed field-camera registers,
    // but it does not replace the authored camera curve or cut its channel.
    // Preserve a borrowed first key only when a real successor is published.
    if(write!=CameraWrite::focus_probe || slot->context!=context)begin_key(*slot,context,value.time,matrices);
    slot->context=context;slot->source=source;slot->camera=value;slot->lease.reset();
    const auto trace_source=scene_trace::authored_source();
    if(write==CameraWrite::focus_probe) {
        if(trace_source)scene_trace::ee(value.time.epoch,trace_source,scene_trace::Stage::camera_focus_probe,{},&value);
    } else {
        slot->visual.publish(value,matrices,trace_source);
    }
    return slot;
}

// The map prepares the next bank while the display still holds the
// previous camera. Keep the draw's real timestamp and its immutable source
// coefficients for physical readers. At the display seal place each new
// endpoint one picture ahead, not at matrix-construction time. A repeated
// field shares the interval; later EE work cannot advance a sealed image.
struct MapPicture {
    std::uint64_t sample{};
    scene_source::Matrix product{};
    std::shared_ptr<const visual_state::CameraCurve> exposed;
    std::int64_t last_period{};

    bool matches(const scene_source::Camera &camera,const scene_source::Matrix &combined) const noexcept {
        return sample && camera.sample==sample && camera.generation && camera.time.epoch==scene_source::visual_epoch &&
               std::uint32_t(camera.identity)==ld32(world_map_timing::owner_slot) &&
               !std::memcmp(&combined,&product,sizeof(product));
    }

    visual_state::CameraBinding seal(const Publication &slot,std::int64_t now,std::int64_t period) {
        const auto &key=slot.camera;
        if(!exposed || exposed->end_sample()!=key.sample) {
            auto prior=exposed ? exposed->endpoint() : scene_source::Camera{};
            auto next=key;
            next.time.time_ns=now+period;
            // The previous endpoint must be on this field (nearest
            // field within half a tick). Do not span a lost picture.
            const bool cut=last_period!=period || prior.generation!=key.generation ||
                prior.time.epoch!=key.time.epoch || std::abs(prior.time.time_ns-now)>period/4;
            if(cut) {
                exposed.reset();
                prior=key;
            }
            // EE timestamps full cycles. A duration truncated to ns can
            // otherwise put the anchor 1-2 ns inside a rotation.
            prior.time.time_ns=now;
            last_period=period;
            auto segment=std::make_shared<const visual_state::CameraSegment>(prior,next,cut);
            exposed=std::make_shared<const visual_state::CameraCurve>(
                std::move(segment),exposed.get(),2*period);
        }
        return {slot.visual.updates(),exposed};
    }
};
inline MapPicture map_picture;

// Background collection temporarily changes the projection registers
// (14FEA8), but the HiP draws still reference the exact original V and
// P*V pair. Only those two immutable operands can witness the common pose.
inline const scene_source::Camera *map_model_view(const scene_source::Matrix &view,
                                                  const scene_source::Matrix &product) noexcept {
    if(!map_picture.sample || !current_epoch())return nullptr;
    for(const auto &slot:cameras)
        if(map_picture.matches(slot.camera,product) &&
           !std::memcmp(&view,&slot.camera.view,sizeof(view)))return &slot.camera;
    return nullptr;
}

// The map calls 151A3C -> 151A6C to form the HiP model camera. The
// orthogonal basis is transposed verbatim by 341D88; the author stores
// the same eye independently before installing the projection and clip product.
inline void cut_map_model_camera() noexcept {
    if(!current_epoch())return;
    map_picture={};
    for(auto &slot:cameras)if(scene_camera::map_model(slot.camera))
        slot.camera.generation=0;
}

inline void publish_map_model_camera(const Cpu &c) noexcept {
    constexpr unsigned context=scene_camera::model_context;
    const auto owner=ld32(world_map_timing::owner_slot),sp=c.r[29].w[0];
    if(!owner || !world_map_timing::interpolate_camera(world_map_timing::fields()) ||
       !current_epoch() || !span(sp,48) ||
       ld64(sp+24)!=0x151a60u || ld64(sp+32)!=0x2cf968u || c.r[16].w[0]!=context)return;
    scene_source::Camera value;
    std::memcpy(value.projection.data(),ram_access_range(context,64),64);
    std::memcpy(value.view.data(),ram_access_range(context+64,64),64);
    std::memcpy(value.eye.data(),ram_access_range(context+400,16),16);
    for(unsigned row=0;row<3;++row)
        for(unsigned col=0;col<3;++col)value.axes[row][col]=value.view[col][row];
    value.bias_zoom={0,0,1,0};
    if(!scene_camera::detail::rigid(value.axes) || !scene_source::finite(value.eye) ||
       value.eye[3]!=1.f || !scene_source::finite(value.projection) || !source_view(c,value)) {
        cut_map_model_camera();
        return;
    }
    // Never exchange a matrix-only endpoint for a typed view unless
    // the render sampler can reproduce the exact clip product.
    const auto product=at1_model_transform::compose_clip(value.projection,value.view);
    if(std::memcmp(product.data(),ram_access_range(context+192,64),64) ||
       !publish_camera(context,owner,value,CameraWrite::endpoint)) {
        cut_map_model_camera();
        return;
    }
    map_picture.sample=value.sample;
    map_picture.product=product;
}

inline void publish(const Cpu &cpu,unsigned context,unsigned source,unsigned world,
                    CameraWrite write=CameraWrite::endpoint) noexcept {
    if((context&15u) || (source&15u) || (world&15u) ||
       !span(context,1184) || !span(source,264) || !span(world,64) || !current_epoch())return;
    const auto overlaps=[](unsigned a,unsigned n,unsigned b,unsigned m){return a<b+m && b<a+n;};
    if(overlaps(context,1184,source,264) || overlaps(context,1184,world,64) || overlaps(source,264,world,64))return;
    scene_source::Camera value;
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
    publish_camera(context,source,value,write);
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

inline void publish_source(const Cpu &c,unsigned pc) noexcept {
    switch(pc) {
    case 0x1a1fa8: return publish(c,c.r[18].w[0]-80u,c.r[30].w[0],c.r[29].w[0]+32u,CameraWrite::cut);
    case 0x1a271c: return publish(c,c.r[18].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+48u);
    case 0x1a2c98: return publish(c,c.r[18].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+32u,CameraWrite::cut);
    case 0x1a3024: return publish_target_camera(c,c.r[18].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+32u);
    case 0x1a350c: return publish(c,c.r[17].w[0]-80u,c.r[21].w[0],c.r[29].w[0]+16u);
    }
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
    constexpr unsigned context=scene_camera::model_context,source=scene_camera::look_at_source;
    const auto sp=cpu.r[29].w[0];
    if(!span(sp,176) || cpu.r[20].w[0]!=context+64 ||
       ld64(sp+160)!=0x12c9dcu || !current_epoch())return;
    scene_source::Camera value;
    std::memcpy(value.view.data(),ram_access_range(context+64, sizeof value.view),sizeof value.view);
    std::memcpy(value.projection.data(),ram_access_range(context, sizeof value.projection),sizeof value.projection);
    std::memcpy(value.axes.data(),ram_access_range(sp, sizeof value.axes),sizeof value.axes);
    std::memcpy(value.eye.data(),ram_access_range(sp+48, sizeof value.eye),sizeof value.eye);
    value.bias_zoom={0,0,1,0};
    if(!scene_source::finite(value.view) || !scene_source::finite(value.projection) ||
       !scene_source::finite(value.axes) || !scene_source::finite(value.eye) ||
       value.eye[3]!=1.f || !source_view(cpu,value))return;
    publish_camera(context,source,value,CameraWrite::endpoint);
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
    value.view=view;value.projection=projection;
    // A fixed marker permits object interpolation under an unchanged source
    // view. A changed matrix has a new generation and keeps its exact endpoint.
    value.axes={scene_source::Vector{1,0,0,0},scene_source::Vector{0,1,0,0},scene_source::Vector{0,0,1,0}};
    value.eye={0,0,0,1};value.bias_zoom={0,0,1,0};
    return publish_camera(context,0,value,CameraWrite::matrices);
}
inline const scene_source::Camera *hold_matrices(unsigned context,const scene_source::Matrix &view,
                                               const scene_source::Matrix &projection) noexcept {
    const auto *publication=hold_matrix_publication(context,view,projection);
    return publication ? &publication->camera : nullptr;
}
inline Publication *resolve_publication(unsigned context) noexcept {
    if(auto *publication=find_publication(context))return publication;
    if((context&15u) || !span(context,208))return nullptr;
    scene_source::Matrix view,projection;
    std::memcpy(view.data(),ram_access_range(context+80, sizeof view),sizeof view);
    std::memcpy(projection.data(),ram_access_range(context+144, sizeof projection),sizeof projection);
    return hold_matrix_publication(context,view,projection);
}
inline const scene_source::Camera *resolve(unsigned context) noexcept {
    const auto *publication=resolve_publication(context);
    return publication ? &publication->camera : nullptr;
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
    // Camera slots live on EE. A detached endpoint can be sampled on either owner.
    static thread_local Detached last;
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
inline visual_state::CameraFrame seal_visual_cameras(std::int64_t time_ns,std::int64_t field_ns=0) {
    visual_state::CameraFrame frame;
    if(!current_epoch())return frame;
    for(auto &publication:cameras) {
        const auto &curve=publication.visual.current();
        if(!curve || curve->epoch()!=scene_source::visual_epoch)continue;
        if(field_ns>0 && field_ns<=INT64_MAX/4 && time_ns>=0 && time_ns<=INT64_MAX-2*field_ns &&
           publication.camera.generation && publication.camera.sample==map_picture.sample &&
           publication.source==ld32(world_map_timing::owner_slot) &&
           world_map_timing::fields()==world_map_timing::stock_fields)
            frame.bindings[frame.count++]=map_picture.seal(publication,time_ns,world_map_timing::stock_fields*field_ns);
        else frame.bindings[frame.count++]=publication.visual.seal(time_ns);
    }
    return frame;
}
inline const std::shared_ptr<const scene_source::Camera> *hold_matrices_lease(
    unsigned context,const scene_source::Matrix &view,const scene_source::Matrix &projection) {
    auto *publication=hold_matrix_publication(context,view,projection);
    return publication ? camera_lease(*publication) : nullptr;
}
inline const std::shared_ptr<const scene_source::Camera> *resolve_lease(unsigned context) {
    auto *publication=resolve_publication(context);
    return publication ? camera_lease(*publication) : nullptr;
}

// Temporary draw matrices have no authority over the interpolated source
// camera. Retain the exact endpoint independently of the live camera slots.
inline const std::shared_ptr<const scene_source::Camera> *detached_matrices_lease(
        unsigned context,const scene_source::Matrix &view,const scene_source::Matrix &projection) {
    if(!context || !current_epoch())return nullptr;
    struct DetachedMatrices {
        std::array<std::shared_ptr<const scene_source::Camera>,8> leases;
        std::uint64_t epoch{};
        unsigned next{};
    };
    static DetachedMatrices detached;
    if(detached.epoch!=producer_epoch) {
        detached={};
        detached.epoch=producer_epoch;
    }
    scene_source::Camera value;
    value.identity=std::uint64_t(context)<<32;
    value.view=view;value.projection=projection;
    for(auto &lease:detached.leases)
        if(lease && lease->identity==value.identity && lease->time.epoch==scene_source::visual_epoch &&
           !std::memcmp(&lease->view,&value.view,sizeof value.view) &&
           !std::memcmp(&lease->projection,&value.projection,sizeof value.projection))return &lease;
    if(!scene_source::finite(value.view) || !scene_source::finite(value.projection) ||
       generation_serial==UINT32_MAX || publication_serial==UINT64_MAX)return nullptr;
    value.generation=(producer_epoch<<32)|++generation_serial;
    value.sample=++publication_serial;
    value.time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
    value.axes={scene_source::Vector{1,0,0,0},scene_source::Vector{0,1,0,0},scene_source::Vector{0,0,1,0}};
    value.eye={0,0,0,1};value.bias_zoom={0,0,1,0};
    // No camera channel: a later draw must never replace this lease's exact
    // matrix in a sealed tape. Reuse equal matrices without republishing.
    auto &lease=detached.leases[detached.next++%detached.leases.size()];
    lease=std::make_shared<const scene_source::Camera>(value);
    return &lease;
}

// A borrower of an explicit context can reuse its exact owner. A mismatch
// may be a historical or per-layer matrix; do not make that observation
// replace the pose author. Preserve the matrix-only path if there is no
// typed owner in this context.
inline const scene_source::Camera *borrow_matrices(unsigned context,const scene_source::Matrix &view,
                                                  const scene_source::Matrix &projection) {
    if(!context || !current_epoch())return nullptr;
    for(const auto &entry:cameras) {
        if(entry.context!=context || entry.camera.time.epoch!=scene_source::visual_epoch)continue;
        if(entry.camera.generation &&
           !std::memcmp(&entry.camera.view,&view,sizeof view) &&
           !std::memcmp(&entry.camera.projection,&projection,sizeof projection))
            return &entry.camera;
        if(entry.source) {
            const auto *lease=detached_matrices_lease(context,view,projection);
            return lease ? lease->get() : nullptr;
        }
        break;
    }
    return hold_matrices(context,view,projection);
}

// A field room can temporarily rewrite the shared projection registers,
// several times in one picture. Those per-layer matrices are draw operands,
// not successive keys of the camera used for interpolation and picking.
inline const std::shared_ptr<const scene_source::Camera> *resolve_room_lease(unsigned context) {
    if(auto *publication=find_publication(context); publication && publication->source)
        return camera_lease(*publication);
    if((context&15u) || !span(context,208) || !current_epoch())return nullptr;
    scene_source::Matrix view,projection;
    std::memcpy(view.data(),ram_access_range(context+80,sizeof view),sizeof view);
    std::memcpy(projection.data(),ram_access_range(context+144,sizeof projection),sizeof projection);
    return detached_matrices_lease(context,view,projection);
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
