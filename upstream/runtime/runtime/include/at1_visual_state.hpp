#pragma once

#include "at1_scene_camera.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>

namespace ps2::visual_state {
using scene_source::Basis;
using scene_source::Camera;
using scene_source::Matrix;
using scene_source::Vector;
using scene_source::VisualTime;
using scene_source::WorldDraw;

inline constexpr std::int64_t tick_ns=scene_source::nominal_tick_ns;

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
    if(t==1 || !a.continuous || !b.continuous ||
       std::signbit(a.scale[0])!=std::signbit(b.scale[0]))return b.exact;
    auto axes=scene_camera::detail::basis(rotation(a.orientation,b.orientation,t));
    const auto scale=mix(a.scale,b.scale,t);
    for(unsigned column=0;column<3;++column)
        for(unsigned row=0;row<3;++row)axes[column][row]*=scale[column];
    return {axes[0],axes[1],axes[2],mix(a.exact[3],b.exact[3],t)};
}
inline TransformKey basis_key(const Basis &basis) noexcept {
    return TransformKey({basis[0],basis[1],basis[2],{0,0,0,1}});
}

class CameraCurve {
    Camera from_,to_;
    Vector from_rotation_{},to_rotation_{};
    bool continuous_{};
    bool stationary_{};
    // One render owner samples these immutable coefficients. The EE owner
    // retains its own source values and never reads this render-only cache.
    mutable std::int64_t cached_time_{-1};
    mutable Camera cached_{};
public:
    CameraCurve(const Camera &from,const Camera &to,bool cut) noexcept :from_(from),to_(to) {
        continuous_=!cut && ordered(from.time,to.time) && scene_camera::compatible(from,to);
        stationary_=from.view==to.view && from.projection==to.projection &&
            from.axes==to.axes && from.eye==to.eye && from.bias_zoom==to.bias_zoom;
        if(continuous_) {
            from_rotation_=scene_camera::detail::quaternion(from.axes);
            to_rotation_=scene_camera::detail::quaternion(to.axes);
        }
    }
    const Camera &sample(std::int64_t time_ns) const noexcept {
        if(!continuous_ || stationary_ || time_ns>=to_.time.time_ns)return to_;
        if(time_ns<=from_.time.time_ns)return from_;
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

class CameraOwner {
    Camera last_{};
    std::shared_ptr<const CameraCurve> curve_;
public:
    const std::shared_ptr<const CameraCurve> &publish(Camera camera,bool cut=false) {
        if(curve_ && camera==last_ && !cut)return curve_;
        curve_=std::make_shared<const CameraCurve>(last_,camera,cut);
        last_=std::move(camera);
        return curve_;
    }
    void reset() noexcept {last_={};curve_.reset();}
    const std::shared_ptr<const CameraCurve> &current() const noexcept {return curve_;}
};

struct ObjectValues {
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
        :model(draw.model),anchor(draw.source.anchor),billboard(draw.source.billboard),
         particle(draw.particle),tint(draw.tint),fog(draw.fog),uv_transform(draw.uv_transform),
         floor_planes(draw.floor_planes),floor_plane_count(draw.floor_plane_count) {}
};
struct ObjectCurve {
    enum Field :unsigned {model=1,placement=2,particle=4,appearance=8,clipping=16,all=31};
    VisualTime begin,end;
    ObjectValues from,to;
    TransformKey from_model,to_model,from_basis,to_basis,from_attachment,to_attachment;
    bool continuous{};
    unsigned fields{all};

    ObjectCurve(VisualTime first,const ObjectValues &a,VisualTime last,const ObjectValues &b,bool cut,unsigned selected=all)
        :begin(first),end(last),from(a),to(b),from_model(a.model),to_model(b.model),
         from_basis(basis_key(a.billboard)),to_basis(basis_key(b.billboard)),
         from_attachment(a.particle.camera_transform),to_attachment(b.particle.camera_transform),
         continuous(!cut && ordered(first,last)),fields(selected) {}
    void sample(WorldDraw &draw,std::int64_t time_ns) const noexcept {
        const auto t=continuous ? phase(begin,end,time_ns) : 1.f;
        if(fields&model)draw.model=transform(from_model,to_model,t);
        if(fields&placement) {
            draw.source.anchor=mix(from.anchor,to.anchor,t);
            const auto basis=transform(from_basis,to_basis,t);
            draw.source.billboard={basis[0],basis[1],basis[2]};
        }
        if(fields&particle) {
        draw.particle.translation=mix(from.particle.translation,to.particle.translation,t);
        draw.particle.camera_transform=transform(from_attachment,to_attachment,t);
        // Authored particle extents are linear; its angle follows the shortest
        // arc rather than a chord that changes the quad's area during a turn.
        draw.particle.extent_rotation=mix(from.particle.extent_rotation,to.particle.extent_rotation,t);
        if(t>0 && t<1) {
            const auto &a=from.particle.extent_rotation,&b=to.particle.extent_rotation;
            const auto angle=std::atan2(a[3],a[2]);
            const auto delta=std::remainder(std::atan2(b[3],b[2])-angle,2*std::acos(-1.f));
            draw.particle.extent_rotation[2]=std::cos(angle+t*delta);
            draw.particle.extent_rotation[3]=std::sin(angle+t*delta);
        }
        }
        if(fields&appearance) {
        draw.tint=0;
        for(unsigned shift=0;shift<32;shift+=8) {
            const auto channel=std::lround(std::lerp(float((from.tint>>shift)&255),float((to.tint>>shift)&255),t));
            draw.tint|=std::uint32_t(std::clamp(channel,0l,255l))<<shift;
        }
        draw.fog=std::lerp(from.fog,to.fog,t);
        draw.uv_transform=mix(from.uv_transform,to.uv_transform,t);
        }
        if(fields&clipping) {
            // A clipping topology change is an owner event. Only coefficients
            // of the same plane roster describe a continuous authored motion.
            draw.floor_plane_count=to.floor_plane_count;
            draw.floor_planes=to.floor_planes;
            if(from.floor_plane_count==to.floor_plane_count)
                for(unsigned plane=0;plane<draw.floor_plane_count;++plane)
                    draw.floor_planes[plane]=mix(from.floor_planes[plane],to.floor_planes[plane],t);
        }
    }
};

class ObjectOwner {
    std::optional<ObjectValues> last_;
    VisualTime time_{};
    std::shared_ptr<const ObjectCurve> curve_;
    std::uint64_t serial_{};
public:
    const std::shared_ptr<const ObjectCurve> &publish(const WorldDraw &draw,VisualTime time,bool cut=false,
                                                    std::uint64_t serial=0,unsigned fields=ObjectCurve::all) {
        ObjectValues value(draw);
        if(curve_ && time.epoch==time_.epoch && serial && serial==serial_ && value==*last_ && !cut)return curve_;
        if(curve_ && time.epoch==time_.epoch && value==*last_ && curve_->from==curve_->to && !cut) {
            time_=time;serial_=serial;
            return curve_;
        }
        curve_=std::make_shared<const ObjectCurve>(time_,last_.value_or(value),time,value,cut,fields);
        last_=std::move(value);time_=time;serial_=serial;
        return curve_;
    }
    void reset() noexcept {last_.reset();time_={};serial_=0;curve_.reset();}
};

struct ActorCurve {
    VisualTime begin,end;
    scene_source::WorldActorPose from,to;
    TransformKey from_basis,to_basis;
    ActorCurve(VisualTime first,const scene_source::WorldActorPose &a,VisualTime last,
               const scene_source::WorldActorPose &b,bool cut)
        :begin(cut?last:first),end(last),from(a),to(b),from_basis(basis_key(a.billboard)),to_basis(basis_key(b.billboard)) {}
    void sample(WorldDraw &draw,std::int64_t time_ns) const noexcept {
        const auto t=phase(begin,end,time_ns);
        draw.source.anchor=mix(from.anchor,to.anchor,t);
        const auto basis=transform(from_basis,to_basis,t);
        draw.source.billboard={basis[0],basis[1],basis[2]};
        std::uint32_t tint{};
        for(unsigned shift=0;shift<32;shift+=8) {
            const auto channel=std::lround(std::lerp(float((from.rgba>>shift)&255),float((to.rgba>>shift)&255),t));
            tint|=std::uint32_t(std::clamp(channel,0l,255l))<<shift;
        }
        draw.tint=(tint&0xffffffu)|((((tint>>24)*draw.actor_opacity)/128u)<<24);
    }
};
class ActorOwner {
    scene_source::WorldActorPose last_{};
    VisualTime time_{};
    std::shared_ptr<const ActorCurve> curve_;
public:
    const std::shared_ptr<const ActorCurve> &publish(const scene_source::WorldActorPose &pose,VisualTime time,bool cut=false) {
        curve_=std::make_shared<const ActorCurve>(time_,last_,time,pose,cut);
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
};
}

namespace ps2::visual_state {
inline void evaluate_into(WorldDraw &draw,VisualTime time) {
    for(const auto &state:{draw.visual,draw.placement_visual}) {
        if(!state || (time.epoch && state->time.epoch!=time.epoch))continue;
        if(state->object)state->object->sample(draw,time.time_ns);
        if(state->actor)state->actor->sample(draw,time.time_ns);
        if(state->camera)draw.source.camera=state->camera->sample(time.time_ns);
    }
    if(draw.animation) {
        Matrix normal;
        if(!draw.animation->sample(time.time_ns,draw.animation_joint,draw.model,normal))
            throw std::runtime_error("Invalid visual animation joint");
        draw.visual_normal=normal;
    }
    if(draw.program) {
        bool animated=false;
        for(const auto &binding:draw.program->blend_animation)animated|=bool(binding.animation);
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
                if(!binding.animation->sample(time.time_ns,binding.joint,world,normal))
                    throw std::runtime_error("Invalid visual skin joint");
                (*draw.visual_blend)[i]=scene_camera::multiply(world,binding.inverse_bind);
            }
        }
    }
}
inline WorldDraw evaluate(const WorldDraw &source,VisualTime time) {
    auto draw=source;evaluate_into(draw,time);return draw;
}
inline WorldDraw evaluate(const WorldDraw &source,std::int64_t game_time_ns) {
    return evaluate(source,VisualTime{0,game_time_ns});
}
} // namespace ps2::visual_state
