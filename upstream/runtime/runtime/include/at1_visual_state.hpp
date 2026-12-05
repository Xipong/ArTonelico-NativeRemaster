#pragma once

#include "at1_scene_camera.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <span>
#include <unordered_map>
#include <vector>

namespace ps2::visual_state {
using scene_source::Basis;
using scene_source::Camera;
using scene_source::Matrix;
using scene_source::Vector;
using scene_source::VisualTime;
using scene_source::WorldDraw;

inline constexpr std::int64_t tick_ns=scene_source::nominal_tick_ns;

// The producer replaces an immutable coefficient lease. The render owner
// acquires it once for a sample; it never observes mutable guest storage.
template<class Value> class CoefficientChannel {
    using Lease=std::shared_ptr<const Value>;
#if defined(__cpp_lib_atomic_shared_ptr) && __cpp_lib_atomic_shared_ptr >= 201711L
    std::atomic<Lease> current_;
#else
    // The pinned Windows libc++ provides the shared_ptr atomic operations,
    // but not the C++20 atomic<shared_ptr> specialization.
    Lease current_;
#endif
public:
    CoefficientChannel()=default;
    CoefficientChannel(const CoefficientChannel &)=delete;
    CoefficientChannel &operator=(const CoefficientChannel &)=delete;
    void publish(Lease value) noexcept {
        std::atomic_store_explicit(&current_,std::move(value),std::memory_order_release);
    }
    Lease lease() const noexcept {
        return std::atomic_load_explicit(&current_,std::memory_order_acquire);
    }
};

inline bool ordered(VisualTime a,VisualTime b) noexcept {
    return a.epoch && a.epoch==b.epoch && a.time_ns>=0 && b.time_ns>a.time_ns;
}
inline float phase(VisualTime a,VisualTime b,std::int64_t time_ns) noexcept {
    if(!ordered(a,b) || time_ns>=b.time_ns)return 1.f;
    if(time_ns<=a.time_ns)return 0.f;
    return float(double(time_ns-a.time_ns)/double(b.time_ns-a.time_ns));
}
inline Vector mix(const Vector &a,const Vector &b,float t) noexcept {
    if(t==0 || a==b)return a;
    if(t==1)return b;
    Vector out;
    for(unsigned i=0;i<4;++i)out[i]=std::lerp(a[i],b[i],t);
    return out;
}
inline std::uint32_t mix_tint(std::uint32_t from,std::uint32_t to,float t) noexcept {
    if(from==to || t==0)return from;
    if(t==1)return to;
    std::uint32_t tint{};
    for(unsigned shift=0;shift<32;shift+=8) {
        const auto channel=std::lround(std::lerp(float((from>>shift)&255),float((to>>shift)&255),t));
        tint|=std::uint32_t(std::clamp(channel,0l,255l))<<shift;
    }
    return tint;
}
inline Vector rotation(const Vector &a,const Vector &source,float t) noexcept {
    auto b=source;
    auto cosine=scene_camera::detail::dot(a,b,4);
    if(cosine<0) {cosine=-cosine;for(auto &v:b)v=-v;}
    if(cosine>0.9995)return scene_camera::detail::normalize(mix(a,b,t));
    const auto angle=std::acos(std::clamp(cosine,-1.,1.));
    const auto inverse=1./std::sin(angle);
    const auto left=std::sin((1.-t)*angle)*inverse,right=std::sin(t*angle)*inverse;
    Vector out;
    for(unsigned i=0;i<4;++i)out[i]=float(a[i]*left+b[i]*right);
    return out;
}

// Rotation/scale are decoded when their owner publishes, not for each draw
// or output. Singular transforms and a reflection change are discrete events.
struct TransformKey {
    Matrix exact{};
    Vector orientation{},scale{};
    bool continuous{};

    explicit TransformKey(const Matrix &value={}) noexcept :exact(value) {
        if(!scene_source::finite(value))return;
        for(unsigned i=0;i<4;++i)if(value[i][3]!=(i==3 ? 1.f : 0.f))return;
        const auto parts=scene_camera::detail::scaled_basis({value[0],value[1],value[2]});
        if(!parts)return;
        orientation=scene_camera::detail::quaternion(parts->rotation);
        scale=parts->scale;continuous=true;
    }
};
inline Matrix transform(const TransformKey &a,const TransformKey &b,float t) noexcept {
    if(t==0 || a.exact==b.exact)return a.exact;
    if(t==1)return b.exact;
    if(!a.continuous || !b.continuous ||
       std::signbit(a.scale[0])!=std::signbit(b.scale[0]))return a.exact;
    auto axes=scene_camera::detail::basis(rotation(a.orientation,b.orientation,t));
    const auto scale=mix(a.scale,b.scale,t);
    for(unsigned column=0;column<3;++column)
        for(unsigned row=0;row<3;++row)axes[column][row]*=scale[column];
    return {axes[0],axes[1],axes[2],mix(a.exact[3],b.exact[3],t)};
}
inline TransformKey basis_key(const Basis &basis) noexcept {
    return TransformKey({basis[0],basis[1],basis[2],{0,0,0,1}});
}

// Leaves contain coefficients only. A published view references a bounded
// time window of leaves, never another published view or a completed scene.
// This also covers a source paced ahead of its natural host deadline.
template<class Segment> class CoefficientHistory {
public:
    using Leaf=std::shared_ptr<const Segment>;
    using View=std::span<const Leaf>;
    CoefficientHistory(Leaf leaf,const CoefficientHistory *previous) {
        View prior=previous ? previous->view() : View{};
        const auto time=leaf->end;
        if(!prior.empty()) {
            const auto last=prior.back()->end;
            if(time.epoch!=last.epoch || time.time_ns<last.time_ns)prior={};
            else if(time.time_ns==last.time_ns)prior=prior.first(prior.size()-1);
        }
        // Preserve the interval crossing the oldest supported sample.
        const auto oldest=time.time_ns-scene_source::visual_history_ns;
        while(prior.size()>1 && prior[1]->end.time_ns<=oldest)prior=prior.subspan(1);
        size_=prior.size()+1;
        if(size_>inline_.size())overflow_=std::make_unique<Leaf[]>(size_);
        auto *out=overflow_ ? overflow_.get() : inline_.data();
        std::copy(prior.begin(),prior.end(),out);
        out[prior.size()]=std::move(leaf);
    }
    View view() const noexcept {return {overflow_ ? overflow_.get() : inline_.data(),size_};}
private:
    // Two ticks of history and the preceding endpoint fit inline at 60 Hz.
    std::array<Leaf,3> inline_{};
    std::unique_ptr<Leaf[]> overflow_;
    std::size_t size_{};
};
template<class Segment>
const Segment &coefficient_at(std::span<const std::shared_ptr<const Segment>> leaves,std::int64_t time_ns) noexcept {
    const auto at=std::lower_bound(leaves.begin(),leaves.end(),time_ns,[](const auto &leaf,std::int64_t time) {
        return leaf->end.time_ns<time;
    });
    return **(at==leaves.end() ? leaves.end()-1 : at);
}
template<class Segment>
bool covers_time(std::span<const std::shared_ptr<const Segment>> leaves,std::int64_t time_ns) noexcept {
    const auto &first=*leaves.front();
    // Future samples hold the most recently authored value. Earlier samples
    // need a retained segment; a compacted live channel cannot supply them.
    return time_ns>=(ordered(first.begin,first.end) ? first.begin.time_ns : first.end.time_ns);
}
inline float continuous_phase(VisualTime begin,VisualTime end,std::int64_t time_ns,bool continuous) noexcept {
    if(continuous)return phase(begin,end,time_ns);
    // A cut takes effect at its author event; before it the old exact value
    // remains visible. An epoch reset has no earlier state in this timeline.
    return ordered(begin,end) && time_ns<end.time_ns ? 0.f : 1.f;
}

class CameraSegment {
    Camera from_,to_;
    Vector from_rotation_{},to_rotation_{};
    bool continuous_{};
    bool stationary_{};
    // One render owner samples these immutable coefficients. The EE owner
    // retains its own source values and never reads this render-only cache.
    mutable std::int64_t cached_time_{-1};
    mutable Camera cached_{};
public:
    VisualTime begin,end;
    CameraSegment(const Camera &from,const Camera &to,bool cut) noexcept :from_(from),to_(to),begin(from.time),end(to.time) {
        continuous_=!cut && ordered(from.time,to.time) && scene_camera::compatible(from,to);
        stationary_=from.view==to.view && from.projection==to.projection &&
            from.axes==to.axes && from.eye==to.eye && from.bias_zoom==to.bias_zoom;
        if(continuous_) {
            from_rotation_=scene_camera::detail::quaternion(from.axes);
            to_rotation_=scene_camera::detail::quaternion(to.axes);
        }
    }
    const Camera &sample(std::int64_t time_ns) const noexcept {
        if(!continuous_)return ordered(begin,end) && time_ns<end.time_ns ? from_ : to_;
        if(time_ns>=end.time_ns)return to_;
        if(time_ns<=begin.time_ns)return from_;
        if(stationary_)return to_;
        if(cached_time_==time_ns)return cached_;
        const auto t=phase(from_.time,to_.time,time_ns);
        cached_=to_;
        cached_.time.time_ns=time_ns;
        cached_.axes=scene_camera::detail::basis(rotation(from_rotation_,to_rotation_,t));
        cached_.eye=mix(from_.eye,to_.eye,t);
        cached_.bias_zoom=mix(from_.bias_zoom,to_.bias_zoom,t);
        cached_.view=scene_camera::view_from_pose(cached_.axes,cached_.eye,cached_.bias_zoom);
        for(unsigned i=0;i<3;++i)
            cached_.projection[i][i]=std::lerp(from_.projection[i][i],to_.projection[i][i],t);
        cached_time_=time_ns;
        return cached_;
    }
    std::uint64_t epoch() const noexcept {return to_.time.epoch;}
};

class CameraCurve {
    CoefficientHistory<CameraSegment> segments_;
public:
    CameraCurve(const Camera &from,const Camera &to,bool cut)
        :CameraCurve(std::make_shared<const CameraSegment>(from,to,cut),nullptr) {}
    CameraCurve(std::shared_ptr<const CameraSegment> leaf,const CameraCurve *previous)
        :segments_(std::move(leaf),previous ? &previous->segments_ : nullptr) {}
    const Camera &sample(std::int64_t time_ns) const noexcept {
        return coefficient_at<CameraSegment>(segments_.view(),time_ns).sample(time_ns);
    }
    std::uint64_t epoch() const noexcept {return segments_.view().back()->end.epoch;}
    std::int64_t end_time_ns() const noexcept {return segments_.view().back()->end.time_ns;}
    bool covers(std::int64_t time_ns) const noexcept {return covers_time<CameraSegment>(segments_.view(),time_ns);}
};
class CameraOwner {
    Camera last_{},previous_{};
    std::shared_ptr<const CameraCurve> curve_;
    std::shared_ptr<CoefficientChannel<CameraCurve>> updates_;
public:
    const std::shared_ptr<const CameraCurve> &publish(Camera camera,bool cut=false) {
        if(curve_ && camera==last_ && !cut)return curve_;
        if(camera.time!=last_.time)previous_=last_;
        auto leaf=std::make_shared<const CameraSegment>(previous_,camera,cut);
        curve_=std::make_shared<const CameraCurve>(std::move(leaf),curve_.get());
        if(!updates_)updates_=std::make_shared<CoefficientChannel<CameraCurve>>();
        updates_->publish(curve_);
        last_=std::move(camera);
        return curve_;
    }
    void reset() noexcept {last_={};previous_={};curve_.reset();updates_.reset();}
    const std::shared_ptr<const CameraCurve> &current() const noexcept {return curve_;}
    std::shared_ptr<const CoefficientChannel<CameraCurve>> updates() const noexcept {return updates_;}
};

struct ObjectValues {
    struct UvMapping {
        std::shared_ptr<const scene_source::WorldGeometry> geometry;
        scene_source::ImageSource image;
        std::optional<std::array<std::int32_t,4>> atlas_cell;
        std::uint64_t surface{};
        bool operator==(const UvMapping &) const=default;
    } uv_mapping;
    Matrix model{};
    Vector anchor{};
    Basis billboard{};
    scene_source::WorldParticleState particle{};
    std::uint32_t tint{};
    float fog{};
    Vector uv_transform{};
    std::array<Vector,scene_source::floor_clip_capacity> floor_planes{};
    unsigned floor_plane_count{};
    bool operator==(const ObjectValues &) const=default;
    explicit ObjectValues(const WorldDraw &draw) noexcept
        :uv_mapping{draw.geometry,draw.image_source.object ? draw.image_source :
            draw.material ? draw.material->image_source : scene_source::ImageSource{},draw.atlas_cell,
            draw.material ? draw.material->surface_source : 0},
         model(draw.model),anchor(draw.source.anchor),billboard(draw.source.billboard),
         particle(draw.particle),tint(draw.tint),fog(draw.fog),uv_transform(draw.uv_transform),
         floor_planes(draw.floor_planes),floor_plane_count(draw.floor_plane_count) {}
};
struct ObjectSegment {
    enum Field :unsigned {model=1,placement=2,particle=4,appearance=8,clipping=16,fog=32,all=63};
    VisualTime begin,end;
    struct Motion {
        TransformKey from,to;
        Motion(const Matrix &a,const Matrix &b):from(a),to(b) {}
        Motion(const Basis &a,const Basis &b):from(basis_key(a)),to(basis_key(b)) {}
        Matrix at(float t) const noexcept {return transform(from,to,t);}
    };
    bool continuous{};
    unsigned fields{};
    ObjectSegment(VisualTime first,VisualTime last,bool cut,unsigned selected)
        :begin(first),end(last),continuous(!cut && ordered(first,last)),fields(selected) {}
    virtual ~ObjectSegment()=default;
    virtual void sample(WorldDraw &,std::int64_t) const noexcept=0;
};

struct FogSegment final : ObjectSegment {
    float from,to;
    FogSegment(VisualTime first,float a,VisualTime last,float b,bool cut)
        :ObjectSegment(first,last,cut,fog),from(a),to(b) {}
    void sample(WorldDraw &draw,std::int64_t time) const noexcept override {
        draw.fog=std::lerp(from,to,continuous_phase(begin,end,time,continuous));
    }
};
struct ModelSegment final : ObjectSegment {
    Matrix held;
    std::optional<Motion> motion;
    ModelSegment(VisualTime first,const Matrix &a,VisualTime last,const Matrix &b,bool cut)
        :ObjectSegment(first,last,cut,model),held(a) {
        if(a!=b)motion.emplace(a,b);
    }
    void sample(WorldDraw &draw,std::int64_t time) const noexcept override {
        draw.model=motion ? motion->at(continuous_phase(begin,end,time,continuous)) : held;
    }
};
struct ObjectChannels final : ObjectSegment {
    ObjectValues from,to;
    std::optional<Motion> model_motion,billboard_motion,attachment_motion;
    ObjectChannels(VisualTime first,const ObjectValues &a,VisualTime last,const ObjectValues &b,bool cut,unsigned selected)
        :ObjectSegment(first,last,cut,selected),from(a),to(b) {
        if((fields&model) && a.model!=b.model)model_motion.emplace(a.model,b.model);
        if((fields&placement) && a.billboard!=b.billboard)billboard_motion.emplace(a.billboard,b.billboard);
        if((fields&particle) && a.particle.camera_transform!=b.particle.camera_transform)
            attachment_motion.emplace(a.particle.camera_transform,b.particle.camera_transform);
    }
    void sample(WorldDraw &draw,std::int64_t time_ns) const noexcept override {
        const auto t=continuous_phase(begin,end,time_ns,continuous);
        if(fields&model)draw.model=model_motion ? model_motion->at(t) : from.model;
        if(fields&placement) {
            draw.source.anchor=mix(from.anchor,to.anchor,t);
            if(billboard_motion) {
                const auto basis=billboard_motion->at(t);
                draw.source.billboard={basis[0],basis[1],basis[2]};
            } else draw.source.billboard=from.billboard;
        }
        if(fields&particle) {
        draw.particle.translation=mix(from.particle.translation,to.particle.translation,t);
        draw.particle.camera_transform=attachment_motion ? attachment_motion->at(t) : from.particle.camera_transform;
        // Authored particle extents are linear; its angle follows the shortest
        // arc rather than a chord that changes the quad's area during a turn.
        draw.particle.extent_rotation=mix(from.particle.extent_rotation,to.particle.extent_rotation,t);
        const auto &a=from.particle.extent_rotation,&b=to.particle.extent_rotation;
        if(t>0 && t<1 && (a[2]!=1.f || b[2]!=1.f ||
                std::bit_cast<std::uint32_t>(a[3]) || std::bit_cast<std::uint32_t>(b[3]))) {
            const auto angle=std::atan2(a[3],a[2]);
            const auto delta=std::remainder(std::atan2(b[3],b[2])-angle,2*std::acos(-1.f));
            draw.particle.extent_rotation[2]=std::cos(angle+t*delta);
            draw.particle.extent_rotation[3]=std::sin(angle+t*delta);
        }
        }
        if(fields&appearance) {
        draw.tint=mix_tint(from.tint,to.tint,t);
        const auto uv_phase=from.uv_mapping==to.uv_mapping ? t : continuous_phase(begin,end,time_ns,false);
        draw.uv_transform=mix(from.uv_transform,to.uv_transform,uv_phase);
        }
        if(fields&fog)draw.fog=std::lerp(from.fog,to.fog,t);
        if(fields&clipping) {
            // A clipping topology change is an owner event. Only coefficients
            // of the same plane roster describe a continuous authored motion.
            const bool same=from.floor_plane_count==to.floor_plane_count;
            const auto &selected=!same && continuous_phase(begin,end,time_ns,false)==0 ? from : to;
            draw.floor_plane_count=selected.floor_plane_count;
            draw.floor_planes=selected.floor_planes;
            if(same)
                for(unsigned plane=0;plane<draw.floor_plane_count;++plane)
                    draw.floor_planes[plane]=mix(from.floor_planes[plane],to.floor_planes[plane],t);
        }
    }
};

struct ObjectCurve {
    using Field=ObjectSegment::Field;
    static constexpr unsigned model=ObjectSegment::model,placement=ObjectSegment::placement,
        particle=ObjectSegment::particle,appearance=ObjectSegment::appearance,clipping=ObjectSegment::clipping,fog=ObjectSegment::fog,
        all=ObjectSegment::all;
    unsigned fields{};
    ObjectCurve(std::shared_ptr<const ObjectSegment> leaf,const ObjectCurve *previous)
        :fields(leaf->fields),segments_(std::move(leaf),previous ? &previous->segments_ : nullptr) {}
    void sample(WorldDraw &draw,std::int64_t time_ns) const noexcept {
        coefficient_at<ObjectSegment>(segments_.view(),time_ns).sample(draw,time_ns);
    }
    bool held() const noexcept {
        const auto leaves=segments_.view();
        return leaves.size()==1 && !ordered(leaves.front()->begin,leaves.front()->end);
    }
    bool covers(std::int64_t time_ns) const noexcept {return covers_time<ObjectSegment>(segments_.view(),time_ns);}
private:
    CoefficientHistory<ObjectSegment> segments_;
};
class ObjectOwner {
    std::optional<ObjectValues> last_,previous_;
    VisualTime time_{},previous_time_{};
    std::shared_ptr<const ObjectCurve> curve_;
    std::uint64_t serial_{};
    bool stationary_{},observed_{};
public:
    const std::shared_ptr<const ObjectCurve> &publish(const WorldDraw &draw,VisualTime time,bool cut=false,
                                                    std::uint64_t serial=0,unsigned fields=ObjectCurve::all) {
        // A later author at the exact observation timestamp can replace that
        // key several times. Pin the previous endpoint before its first edit.
        if(observed_ && time==time_)previous_=last_;
        observed_=false;
        ObjectValues value(draw);
        // The particle owner publishes motion separately from projected fog.
        // A moving particle cannot start a new fog curve on its own.
        const bool same_owner=curve_ && fields==curve_->fields && time.epoch==time_.epoch && !cut;
        const bool unchanged=same_owner && (fields==ObjectCurve::fog ? value.fog==last_->fog : value==*last_);
        if(unchanged && time==time_ && serial && serial==serial_) {
            if(fields==ObjectCurve::fog)last_=std::move(value);
            return curve_;
        }
        if(time!=time_) {previous_=last_;previous_time_=time_;}
        if(unchanged && (stationary_ || (fields==ObjectCurve::fog && time.time_ns>=time_.time_ns))) {
            if(fields==ObjectCurve::fog)last_=std::move(value);
            time_=time;serial_=serial;return curve_;
        }
        const auto &from=previous_ ? *previous_ : value;
        stationary_=from==value;
        std::shared_ptr<const ObjectSegment> leaf;
        if(fields==ObjectCurve::fog)
            leaf=std::make_shared<const FogSegment>(previous_time_,from.fog,time,value.fog,cut);
        else if(fields==ObjectCurve::model)
            leaf=std::make_shared<const ModelSegment>(previous_time_,from.model,time,value.model,cut);
        else
            leaf=std::make_shared<const ObjectChannels>(previous_time_,from,time,value,cut,fields);
        curve_=std::make_shared<const ObjectCurve>(std::move(leaf),curve_.get());
        last_=std::move(value);time_=time;serial_=serial;
        return curve_;
    }
    void reset() noexcept {
        last_.reset();previous_.reset();time_={};previous_time_={};serial_=0;stationary_=false;observed_=false;curve_.reset();
    }
    // A native owner has observed the same coefficients at this source time.
    // Advancing the observation requires neither a new curve nor resources.
    void observe(VisualTime time) noexcept {
        if(!last_ || !ordered(time_,time))return;
        previous_time_=time_;time_=time;stationary_=true;observed_=true;
    }
};

struct ActorSegment {
    enum Field :unsigned {placement=1,orientation=2,appearance=4,all=7};
    VisualTime begin,end;
    scene_source::WorldActorPose from,to;
    std::optional<ObjectSegment::Motion> orientation_motion;
    bool continuous{};
    unsigned fields{};
    ActorSegment(VisualTime first,const scene_source::WorldActorPose &a,VisualTime last,
               const scene_source::WorldActorPose &b,bool cut,unsigned selected)
        :begin(first),end(last),from(a),to(b),continuous(!cut && ordered(first,last)),fields(selected) {
        if(continuous && (fields&orientation) && a.billboard!=b.billboard)
            orientation_motion.emplace(a.billboard,b.billboard);
    }
    // Only the render owner samples leaves. The EE publishes new leaves;
    // it never accesses this derived pose. Part opacity stays independent.
    mutable std::int64_t cached_time{-1};
    mutable scene_source::WorldActorPose cached{};
    void sample(WorldDraw &draw,std::int64_t time_ns) const noexcept {
        const auto t=continuous_phase(begin,end,time_ns,continuous);
        const auto *pose=t==0 ? &from : &to;
        if(t>0 && t<1) {
            if(cached_time!=time_ns) {
                if(fields&placement)cached.anchor=mix(from.anchor,to.anchor,t);
                if(fields&orientation) {
                    if(orientation_motion) {
                        const auto basis=orientation_motion->at(t);
                        cached.billboard={basis[0],basis[1],basis[2]};
                    } else cached.billboard=from.billboard;
                }
                if(fields&appearance)cached.rgba=mix_tint(from.rgba,to.rgba,t);
                cached_time=time_ns;
            }
            pose=&cached;
        }
        // mix() and transform() retain the first exact value when both
        // endpoints compare equal, including differently signed zeroes.
        if(fields&placement)draw.source.anchor=t==1 && from.anchor==to.anchor ? from.anchor : pose->anchor;
        if(fields&orientation)draw.source.billboard=t==1 && from.billboard==to.billboard ? from.billboard : pose->billboard;
        if(fields&appearance)
            draw.tint=(pose->rgba&0xffffffu)|((((pose->rgba>>24)*draw.actor_opacity)/128u)<<24);
    }
};
struct ActorCurve {
    static constexpr unsigned placement=ActorSegment::placement,orientation=ActorSegment::orientation,
        appearance=ActorSegment::appearance,all=ActorSegment::all;
    ActorCurve(std::shared_ptr<const ActorSegment> leaf,const ActorCurve *previous)
        :segments_(std::move(leaf),previous ? &previous->segments_ : nullptr) {}
    void sample(WorldDraw &draw,std::int64_t time_ns) const noexcept {
        coefficient_at<ActorSegment>(segments_.view(),time_ns).sample(draw,time_ns);
    }
    bool held() const noexcept {
        const auto leaves=segments_.view();
        return leaves.size()==1 && !ordered(leaves.front()->begin,leaves.front()->end);
    }
    bool covers(std::int64_t time_ns) const noexcept {return covers_time<ActorSegment>(segments_.view(),time_ns);}
private:
    CoefficientHistory<ActorSegment> segments_;
};
class ActorOwner {
    scene_source::WorldActorPose last_{},previous_{};
    VisualTime time_{},previous_time_{};
    std::shared_ptr<const ActorCurve> curve_;
public:
    const std::shared_ptr<const ActorCurve> &publish(const scene_source::WorldActorPose &pose,VisualTime time,bool cut=false,
                                                   unsigned fields=ActorCurve::all) {
        if(time!=time_) {previous_=last_;previous_time_=time_;}
        auto leaf=std::make_shared<const ActorSegment>(previous_time_,previous_,time,pose,cut,fields);
        curve_=std::make_shared<const ActorCurve>(std::move(leaf),curve_.get());
        time_=time;last_=pose;return curve_;
    }
};

} // namespace ps2::visual_state

namespace ps2::scene_source {
// A publication retains coefficients from the owners of its local pose,
// parent placement and camera. It holds no completed source frame or pixels.
struct VisualWorldState {
    VisualTime time;
    std::shared_ptr<const visual_state::ObjectCurve> object;
    std::shared_ptr<const visual_state::ActorCurve> actor;
    std::shared_ptr<const visual_state::CameraCurve> camera;
    std::shared_ptr<const visual_state::CoefficientChannel<visual_state::CameraCurve>> camera_updates{};
    bool covers(VisualTime sample) const noexcept {
        return (!sample.epoch || sample.epoch==time.epoch) &&
            (!object || object->covers(sample.time_ns)) && (!actor || actor->covers(sample.time_ns));
    }
};
class VisualWorldChannel : public visual_state::CoefficientChannel<VisualWorldState> {};
}

namespace ps2::visual_state {
// A complete output (including reuse probes) observes one immutable camera
// trajectory per owner. The EE can publish or compact its history while the
// renderer walks that output. Keep the last observed covering curve so a
// delayed scene cannot jump back to its original captured camera.
class CameraSampler {
    using Channel=CoefficientChannel<CameraCurve>;
    struct Entry {
        std::shared_ptr<const Channel> channel;
        std::uint64_t epoch{};
        std::shared_ptr<const CameraCurve> retained, selected;
        Camera value{};
        std::int64_t time{};
        bool used{}, sampled{};
    };
    std::vector<Entry> entries_;
public:
    void reset() noexcept {entries_.clear();}
    void begin() {
        std::erase_if(entries_,[](const Entry &entry){return !entry.used;});
        for(auto &entry:entries_) {
            entry.used=false;
            entry.sampled=false;
            entry.selected.reset();
        }
    }
    bool sample(Camera &out,const scene_source::VisualWorldState &state,std::int64_t time) {
        auto at=std::find_if(entries_.begin(),entries_.end(),[&](const Entry &entry){
            return entry.channel==state.camera_updates && entry.epoch==state.time.epoch;
        });
        if(at==entries_.end()) {
            entries_.emplace_back();
            at=std::prev(entries_.end());
            at->channel=state.camera_updates;
            at->epoch=state.time.epoch;
        }
        auto &entry=*at;
        if(!entry.used) {
            entry.used=true;
            auto current=entry.channel->lease();
            if(current && current->epoch()==entry.epoch && current->covers(time)) {
                entry.selected=std::move(current);
            } else {
                entry.selected=state.camera;
                // Coverage takes precedence over the newest endpoint. A
                // compacted captured curve may start after this sample.
                if(entry.retained && entry.retained->epoch()==entry.epoch &&
                   entry.retained->covers(time) &&
                   (!entry.selected || entry.selected->epoch()!=entry.epoch ||
                    !entry.selected->covers(time) ||
                    entry.retained->end_time_ns()>=entry.selected->end_time_ns()))
                    entry.selected=entry.retained;
            }
            if(entry.selected && entry.selected->epoch()==entry.epoch && entry.selected->covers(time))
                entry.retained=entry.selected;
        }
        if(!entry.selected)return false;
        if(!entry.sampled || entry.time!=time) {
            entry.value=entry.selected->sample(time);
            entry.time=time;
            entry.sampled=true;
        }
        out=entry.value;
        return true;
    }
};
// Parts of one actor and separate resource bindings can reference the same
// live owner. Pin its publication at first use for the entire output, across
// reuse probes, visibility, geometry recording and the camera receipt.
class SceneSampler {
    struct Observation {
        std::shared_ptr<const void> owner, value;
        bool used{};
    };
    std::unordered_map<const void *,Observation> observations_;
public:
    CameraSampler cameras;

    void begin() {
        cameras.begin();
        std::erase_if(observations_,[](const auto &item){return !item.second.used;});
        for(auto &[key,observation]:observations_)observation.used=false;
    }
    void reset() {cameras.reset();observations_.clear();}

    template<class Channel>
    auto observe(const std::shared_ptr<const Channel> &channel) {
        using Value=typename decltype(channel->lease())::element_type;
        auto [at,inserted]=observations_.try_emplace(channel.get());
        auto &entry=at->second;
        if(inserted)entry.owner=channel;
        if(!entry.used) {
            entry.value=channel->lease();
            entry.used=true;
        }
        return std::static_pointer_cast<Value>(entry.value);
    }
};
inline thread_local SceneSampler *active_scene_sampler=nullptr;

// Physical source resolution gets an independent observation even when
// nested inside an output. Ordinary reuse probes and raster passes share it.
class SceneSampleScope {
    std::optional<SceneSampler> local_;
    SceneSampler *previous_=active_scene_sampler;
public:
    explicit SceneSampleScope(SceneSampler *persistent=nullptr,bool inherit=true) {
        if(!previous_ || !inherit) {
            auto *sampler=persistent ? persistent : &local_.emplace();
            sampler->begin();
            active_scene_sampler=sampler;
        }
    }
    ~SceneSampleScope() {active_scene_sampler=previous_;}
    SceneSampleScope(const SceneSampleScope &)=delete;
    SceneSampleScope &operator=(const SceneSampleScope &)=delete;
};

template<class Channel>
auto observe_channel(const std::shared_ptr<const Channel> &channel) {
    // Standalone author-side queries read the current publication directly.
    return active_scene_sampler ? active_scene_sampler->observe(channel) : channel->lease();
}

inline bool evaluate_camera(Camera &out,const scene_source::VisualWorldState &state,std::int64_t time) {
    if(state.camera_updates) {
        SceneSampleScope scope;
        return active_scene_sampler->cameras.sample(out,state,time);
    }
    if(!state.camera)return false;
    out=state.camera->sample(time);
    return true;
}
inline void evaluate_into(WorldDraw &draw,VisualTime time) {
    const auto current=draw.visual_updates ? observe_channel(draw.visual_updates) : nullptr;
    const auto *primary=draw.visual.get();
    const auto epoch=time.epoch ? time.epoch : primary ? primary->time.epoch : 0;
    if(current && current->covers({epoch,time.time_ns}))primary=current.get();
    const auto parent=draw.placement_updates ? observe_channel(draw.placement_updates) : nullptr;
    const auto parent_epoch=time.epoch ? time.epoch : primary ? primary->time.epoch :
        draw.placement_visual ? draw.placement_visual->time.epoch : 0;
    const auto *live_parent=parent && parent->covers({parent_epoch,time.time_ns}) ? parent.get() : nullptr;
    bool has_camera=false;
    // Each pointer stays pinned by the draw or by this operation's live lease.
    const auto apply=[&](const scene_source::VisualWorldState *state) {
        if(!state || (time.epoch && state->time.epoch!=time.epoch))return;
        if(state->object)state->object->sample(draw,time.time_ns);
        if(state->actor)state->actor->sample(draw,time.time_ns);
        // The native camera owner takes precedence over a generic placement
        // channel's older camera observation. A reset cannot change epochs
        // underneath an already retained scene.
        if(!has_camera)has_camera=evaluate_camera(draw.source.camera,*state,time.time_ns);
    };
    const auto *captured_parent=draw.placement_visual.get();
    apply(primary);
    if(captured_parent!=primary)apply(captured_parent);
    // Retain the captured parent as the base for a partial live override.
    if(live_parent!=captured_parent && (live_parent!=primary || captured_parent))apply(live_parent);
    bool animated=false;
    if(draw.program)for(const auto &binding:draw.program->blend_animation)animated|=bool(binding.animation);
    if(!draw.animation && !animated)return;
    // One render operation pins each distinct skeleton once. Source authors
    // may publish another value at the same game timestamp, so the next
    // operation must acquire anew rather than memoizing by timestamp alone.
    struct Lease { const scene_source::WorldAnimation *source{};std::shared_ptr<const scene_source::WorldAnimation> value; };
    std::array<Lease,5> leases;unsigned count{}; // one model plus four skin bindings
    const auto lease=[&](const std::shared_ptr<const scene_source::WorldAnimation> &source)
            ->const scene_source::WorldAnimation & {
        for(unsigned i=0;i<count;++i)if(leases[i].source==source.get())return *leases[i].value;
        auto &entry=leases[count++];entry.source=source.get();entry.value=source->lease_at(time.time_ns);
        if(!entry.value)entry.value=source;
        return *entry.value;
    };
    if(draw.animation) {
        Matrix normal;
        if(!lease(draw.animation).sample(time.time_ns,draw.animation_joint,draw.model,normal))
            throw std::runtime_error("Invalid visual animation joint");
        draw.visual_normal=normal;
    }
    if(draw.program) {
        if(animated) {
            draw.visual_blend=draw.program->blend;
            for(unsigned i=0;i<draw.program->blend_animation.size();++i) {
                const auto &binding=draw.program->blend_animation[i];
                if(!binding.animation)continue;
                // The authored source palette uses EE multiply/add rounding.
                // Keep those exact bytes at its anchor; visual timestamps use
                // the continuous native skeleton and inverse-bind product.
                if(binding.time.time_ns==time.time_ns)continue;
                Matrix world,normal;
                if(!lease(binding.animation).sample(time.time_ns,binding.joint,world,normal))
                    throw std::runtime_error("Invalid visual skin joint");
                (*draw.visual_blend)[i]=scene_camera::multiply(world,binding.inverse_bind);
            }
        }
    }
}
inline WorldDraw evaluate(const WorldDraw &source,VisualTime time) {
    SceneSampleScope scope;
    auto draw=source;evaluate_into(draw,time);return draw;
}
inline WorldDraw evaluate(const WorldDraw &source,std::int64_t game_time_ns) {
    return evaluate(source,VisualTime{0,game_time_ns});
}
} // namespace ps2::visual_state
