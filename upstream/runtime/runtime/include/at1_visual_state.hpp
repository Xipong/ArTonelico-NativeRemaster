#pragma once

#include "at1_scene_camera.hpp"
#include "at1_effect_sample.hpp"
#include "at1_effect_projection.hpp"
#include "at1_published_lease.hpp"
#include "ps2/at1_scene_trace.hpp"
#include <algorithm>
#include <cstdlib>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <span>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>
#include "ps2/visual_interpolation.hpp"

namespace ps2::visual_state {
using scene_source::Basis;
using scene_source::Camera;
using scene_source::Matrix;
using scene_source::Vector;
using scene_source::VisualTime;
using scene_source::WorldDraw;
using scene_source::WorldPose;
using scene_source::WorldMotion;
using scene_source::WorldSample;

// The producer replaces an immutable coefficient lease. The render owner
// acquires it once for a sample; it never observes mutable guest storage.
template<class Value> using CoefficientChannel=PublishedLease<Value>;

struct CameraTrace {
    template<class Segment> static void sample(const Segment &segment,std::int64_t time_ns) noexcept {
        if(scene_trace::observing())
            scene_trace::graphics(scene_trace::Stage::segment,{scene_trace::ns(time_ns),scene_trace::ns(segment.begin.time_ns),
                scene_trace::ns(segment.end.time_ns),segment.continuous(),segment.begin_sample(),segment.endpoint().sample},
                &segment.endpoint());
    }
};
using CameraSegment=visual_state::CameraInterval<CameraTrace>;

class CameraCurve : public CoefficientHistory<CameraSegment> {
    // Only the owner may fill this once for a sealed source. The existing
    // curve allocation carries the closing leaf; no successor curve chain.
    mutable CoefficientChannel<CameraSegment> forward_;
    friend class CameraOwner;
public:
    CameraCurve(const Camera &from,const Camera &to,bool cut)
        :CameraCurve(std::make_shared<const CameraSegment>(from,to,cut),nullptr) {}
    using CoefficientHistory::CoefficientHistory;
    Camera sample(std::int64_t time_ns) const noexcept {return segment_at(time_ns).sample(time_ns);}
    std::uint64_t epoch() const noexcept {return last_segment()->end.epoch;}
    std::int64_t end_time_ns() const noexcept {return last_segment()->end.time_ns;}
    const Camera &endpoint() const noexcept {return last_segment()->endpoint();}
    std::uint64_t end_sample() const noexcept {return endpoint().sample;}
    std::shared_ptr<const CameraSegment> forward() const noexcept {return forward_.lease();}
};
using CameraChannel=CoefficientChannel<CameraCurve>;

struct CameraBinding {
    std::shared_ptr<const CameraChannel> channel;
    std::shared_ptr<const CameraCurve> curve;
};

class CameraOwner {
    Camera last_{},previous_{};
    std::shared_ptr<const CameraCurve> curve_;
    std::shared_ptr<const CameraSegment> sealed_arrival_;
    std::shared_ptr<CameraChannel> updates_;
    bool forward_pending_{},cut_at_time_{};
    // Same-timestamp edits can supersede an endpoint already sealed for a
    // consumer. Keep only weak references to those distinct sealed curves.
    std::vector<std::weak_ptr<const CameraCurve>> pending_;
public:
    bool resets_on(VisualTime time) const noexcept {
        return curve_ && (time.epoch!=curve_->epoch() || time.time_ns<last_.time.time_ns);
    }
    const std::shared_ptr<const CameraCurve> &publish(Camera camera,bool cut=false,std::uint64_t source_token=0) {
        // A retained owner channel belongs to exactly one visual timeline.
        // Old surfaces and source markers must not see the new epoch.
        if(resets_on(camera.time))reset();
        if(curve_ && camera==last_ && !cut)return curve_;
        const bool advanced=camera.time!=last_.time;
        if(advanced) {
            previous_=last_;
            sealed_arrival_.reset();
        }
        // Coalescing an endpoint must not erase the discontinuity that
        // admitted it. Only a distinct source timestamp starts a new event.
        cut_at_time_=cut || (!advanced && cut_at_time_);
        auto leaf=std::make_shared<const CameraSegment>(previous_,camera,cut_at_time_,sealed_arrival_);
        if(source_token)
            scene_trace::ee(camera.time.epoch,source_token,scene_trace::Stage::authored,
                {scene_trace::ns(leaf->begin.time_ns),scene_trace::ns(leaf->end.time_ns),
                 leaf->continuous(),leaf->begin_sample()},&camera);
        if(advanced) {
            for(const auto &weak:pending_)if(auto closing=weak.lock()) {
                // Use the ordinary owner coefficient whenever possible. A
                // same-time revision must not alter an older sealed endpoint.
                if(closing->endpoint()==previous_)closing->forward_.publish(leaf);
                else closing->forward_.publish(std::make_shared<const CameraSegment>(closing->endpoint(),camera,cut_at_time_));
                sealed_arrival_=leaf;
            }
            pending_.clear();
        }
        forward_pending_=false;
        // Two source periods at the slowest supported cadence (PAL, 50 Hz).
        // This is coefficient retention, not additional display delay.
        constexpr std::int64_t scene_history_ns=2*1'000'000'000/50;
        curve_=std::make_shared<const CameraCurve>(std::move(leaf),curve_.get(),scene_history_ns);
        if(!updates_)updates_=std::make_shared<CameraChannel>();
        updates_->publish(curve_);
        last_=std::move(camera);
        return curve_;
    }
    CameraBinding seal(std::int64_t time_ns) {
        if(!curve_)return {};
        // A later same-time revision can change the endpoint, but an
        // admitted output may already have sampled its incoming interval.
        if(!sealed_arrival_)sealed_arrival_=curve_->last_segment();
        // A later key is only needed when the source seal lies beyond this
        // endpoint. Register once per curve; the next distinct key closes it.
        if(time_ns>curve_->end_time_ns() && !forward_pending_) {
            std::erase_if(pending_,[](const auto &weak){return weak.expired();});
            pending_.push_back(curve_);
            forward_pending_=true;
        }
        return {updates_,curve_};
    }
    void reset() noexcept {
        last_={};previous_={};curve_.reset();updates_.reset();sealed_arrival_.reset();
        forward_pending_=false;cut_at_time_=false;pending_.clear();
    }
    const std::shared_ptr<const CameraCurve> &current() const noexcept {return curve_;}
    std::shared_ptr<const CameraChannel> updates() const noexcept {return updates_;}
};

// The source marker owns these immutable histories, not the individual
// World draws. The same fixed camera-context table exists on the EE owner.
struct CameraFrame {
    static constexpr std::size_t capacity=16;
    std::array<CameraBinding,capacity> bindings{};
    std::size_t count{};
    scene_source::CameraKey field_camera{};
    std::span<const CameraBinding> view() const noexcept {return std::span(bindings).first(count);}
};

struct ObjectSegment {
    enum Field :unsigned {model=1,placement=2,particle=4,appearance=8,clipping=16,fog=32,all=63};
    VisualTime begin,end;
    bool continuous{};
    unsigned fields{};
    ObjectSegment(VisualTime first,VisualTime last,bool cut,unsigned selected)
        :begin(first),end(last),continuous(!cut && ordered(first,last)),fields(selected) {}
    float sample_phase(std::int64_t time) const noexcept {
        // The constructor already checked the epoch and order for a
        // continuous interval. A cut still follows its exact author event.
        if(time>=end.time_ns)return 1.f;
        if(!continuous)return ordered(begin,end) ? 0.f : 1.f;
        if(time<=begin.time_ns)return 0.f;
        return float(double(time-begin.time_ns)/double(end.time_ns-begin.time_ns));
    }
    virtual ~ObjectSegment()=default;
    virtual void sample(WorldPose &,std::int64_t) const noexcept=0;
};

struct FogSegment final : ObjectSegment {
    float from,to;
    FogSegment(VisualTime first,float a,VisualTime last,float b,bool cut)
        :ObjectSegment(first,last,cut,fog),from(a),to(b) {}
    void sample(WorldPose &draw,std::int64_t time) const noexcept override {
        draw.fog=std::lerp(from,to,sample_phase(time));
    }
};
struct ModelSegment final : ObjectSegment {
    Matrix from,to;
    std::optional<TransformMotion> motion;
    ModelSegment(VisualTime first,const Matrix &a,VisualTime last,const Matrix &b,bool cut)
        :ObjectSegment(first,last,cut,model),from(a),to(b) {
        if(a!=b)motion.emplace();
    }
    void sample(WorldPose &draw,std::int64_t time) const noexcept override {
        draw.model=motion ? motion->at(from,to,sample_phase(time)) : from;
    }
};
// Pure translations need neither a second basis nor a lazily published
// rotation. Check the exact identity bytes so signed zeros in other bases
// still follow the general endpoint rules.
struct TranslationSegment final : ObjectSegment {
    static constexpr Basis axes{{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
    Vector from,to;
    TranslationSegment(VisualTime first,const Vector &a,VisualTime last,const Vector &b,bool cut)
        :ObjectSegment(first,last,cut,model),from(a),to(b) {}
    void sample(WorldPose &draw,std::int64_t time) const noexcept override {
        draw.model[0]=axes[0];draw.model[1]=axes[1];draw.model[2]=axes[2];
        draw.model[3]=mix(from,to,sample_phase(time));
    }
    static bool accepts(const Matrix &m) noexcept {
        return !std::memcmp(m.data(),axes.data(),sizeof axes) &&
            m[3][3]==1.f && scene_camera::detail::finite(m[3]);
    }
};

inline std::shared_ptr<const ObjectSegment> model_segment(VisualTime first,const Matrix &a,
                                                          VisualTime last,const Matrix &b,bool cut) {
    if(TranslationSegment::accepts(a) && TranslationSegment::accepts(b))
        return std::make_shared<const TranslationSegment>(first,a[3],last,b[3],cut);
    return std::make_shared<const ModelSegment>(first,a,last,b,cut);
}
// Most emitter updates move the anchor and particle without changing any
// basis. Keep those fixed channels just once and omit three motion records.
struct ParticleSegment final : ObjectSegment {
    WorldPose base;
    Vector anchor,translation,extent;
    ParticleTurn rotation;
    static bool accepts(const WorldPose &a,const WorldPose &b) noexcept {
        return !a.floor_plane_count && !b.floor_plane_count && a.tint==b.tint &&
            a.uv_transform==b.uv_transform && a.model==b.model && a.billboard==b.billboard &&
            a.particle.camera_transform==b.particle.camera_transform;
    }
    ParticleSegment(VisualTime first,const WorldPose &a,VisualTime last,const WorldPose &b,bool cut)
        :ObjectSegment(first,last,cut,all&~fog),base(a),anchor(b.anchor),
         translation(b.particle.translation),extent(b.particle.extent_rotation) {
        // Even unused clipping slots enter the exact pose digest.
        base.floor_planes=b.floor_planes;
    }
    void sample(WorldPose &draw,std::int64_t time) const noexcept override {
        const auto t=sample_phase(time);
        const auto projected=draw.fog;
        draw=base;
        draw.fog=projected;
        draw.anchor=mix(base.anchor,anchor,t);
        draw.particle.translation=mix(base.particle.translation,translation,t);
        draw.particle.extent_rotation=rotation.sample(base.particle.extent_rotation,extent,t);
    }
};

struct ObjectChannels final : ObjectSegment {
    WorldPose from,to;
    bool same_uv_mapping;
    ParticleTurn rotation;
    std::optional<TransformMotion> model_motion,billboard_motion,attachment_motion;
    ObjectChannels(VisualTime first,const WorldPose &a,VisualTime last,const WorldPose &b,
                   bool cut,unsigned selected,bool same_uv)
        :ObjectSegment(first,last,cut,selected),from(a),to(b),same_uv_mapping(same_uv) {
        if((fields&model) && a.model!=b.model)model_motion.emplace();
        if((fields&placement) && a.billboard!=b.billboard)billboard_motion.emplace();
        if((fields&particle) && a.particle.camera_transform!=b.particle.camera_transform)
            attachment_motion.emplace();
    }
    void sample(WorldPose &draw,std::int64_t time_ns) const noexcept override {
        const auto t=sample_phase(time_ns);
        if(fields&model)draw.model=model_motion ? model_motion->at(from.model,to.model,t) : from.model;
        if(fields&placement) {
            draw.anchor=mix(from.anchor,to.anchor,t);
            draw.billboard=billboard_motion ? billboard_motion->at(from.billboard,to.billboard,t) : from.billboard;
        }
        if(fields&particle) {
            draw.particle.translation=mix(from.particle.translation,to.particle.translation,t);
            draw.particle.camera_transform=attachment_motion ?
                attachment_motion->at(from.particle.camera_transform,to.particle.camera_transform,t) : from.particle.camera_transform;
            draw.particle.extent_rotation=rotation.sample(from.particle.extent_rotation,to.particle.extent_rotation,t);
        }
        if(fields&appearance) {
            draw.tint=mix_tint(from.tint,to.tint,t);
            const auto uv_phase=same_uv_mapping ? t : continuous_phase(begin,end,time_ns,false);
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

struct ObjectCurve : CoefficientHistory<ObjectSegment> {
    using enum ObjectSegment::Field;
    const unsigned fields;
    ObjectCurve(Leaf leaf,const ObjectCurve *previous)
        :CoefficientHistory(std::move(leaf),previous),fields(last_segment()->fields) {}
    void sample(WorldPose &draw,std::int64_t time_ns) const noexcept {
        segment_at(time_ns).sample(draw,time_ns);
    }
};
// An actor chart owns only the local matrix. Its image, geometry and
// appearance are bound separately and a chart change resets this history.
template<class Source> class PoseOwner {
    static constexpr bool model_only=std::is_same_v<Source,Matrix>;
    // Only the publisher compares geometry identities. A sealed curve needs
    // the UV continuity decision and the two poses, never a mesh lease.
    struct UvMapping {
        std::shared_ptr<const scene_source::WorldGeometry> geometry;
        scene_source::ImageSource image;
        std::optional<std::array<std::int32_t,4>> atlas_cell;
        std::uint64_t surface{};
        bool operator==(const UvMapping &) const=default;
        explicit UvMapping(const WorldDraw &draw) noexcept
            :geometry(draw.geometry),image(draw.image_source.object ? draw.image_source :
                draw.material ? draw.material->image_source : scene_source::ImageSource{}),
             atlas_cell(draw.atlas_cell),surface(draw.material ? draw.material->surface_source : 0) {}
    };
    struct ObjectKey {
        WorldPose pose;
        UvMapping uv;
        bool matches(const WorldPose &value,const UvMapping &mapping) const noexcept {
            return pose==value && uv==mapping;
        }
    };
    using Key=std::conditional_t<model_only,Matrix,ObjectKey>;
    KeyHistory<Key,ObjectCurve> history_;
public:
    const std::shared_ptr<const ObjectCurve> &publish(const Source &draw,VisualTime time,bool cut=false,
                          std::uint64_t serial=0,unsigned selected=ObjectCurve::all) {
        const unsigned fields=model_only ? unsigned(ObjectCurve::model) : selected;
        return history_.publish(time,cut,serial,fields,[&](auto &out,const auto &last,const auto &previous,
                VisualTime begin,bool discontinuity,bool compatible,bool held,bool &stationary,VisualTime latest,
                const auto &publish_leaf) {
            if constexpr(model_only) {
                if(!compatible || !held || *last!=draw) {
                    const auto &from=previous ? *previous : draw;
                    publish_leaf(model_segment(begin,from,time,draw,discontinuity));
                    stationary=from==draw;
                    out=draw;
                } else if(&out!=&last)out=last;
            } else {
                const WorldPose &pose=draw;
                UvMapping mapping(draw);
                const bool fog_only=fields==ObjectCurve::fog;
                const bool reuse=compatible && (held || (fog_only && time.time_ns>=latest.time_ns)) &&
                    (fog_only ? pose.fog==last->pose.fog : last->matches(pose,mapping));
                if(!reuse) {
                    const auto &from=previous ? previous->pose : pose;
                    const bool same_uv=!previous || previous->uv==mapping;
                    if(fog_only)
                        publish_leaf(std::make_shared<const FogSegment>(begin,from.fog,time,pose.fog,discontinuity));
                    else if(fields==ObjectCurve::model)
                        publish_leaf(model_segment(begin,from.model,time,pose.model,discontinuity));
                    else if(fields==(ObjectCurve::all&~ObjectCurve::fog) && ParticleSegment::accepts(from,pose))
                        publish_leaf(std::make_shared<const ParticleSegment>(begin,from,time,pose,discontinuity));
                    else
                        publish_leaf(std::make_shared<const ObjectChannels>(begin,from,time,pose,discontinuity,fields,same_uv));
                    stationary=same_uv && from==pose;
                }
                // Even held fog can acquire another field next time.
                if(!reuse || fog_only)out.emplace(pose,std::move(mapping));
                else if(&out!=&last)out=last;
            }
        });
    }
    void reset() noexcept { history_.reset(); }
    void observe(VisualTime time) noexcept { history_.observe(time); }
};

using ObjectOwner=PoseOwner<WorldDraw>;
using ActorPartOwner=PoseOwner<Matrix>;

struct ActorSegment {
    enum Field :unsigned {placement=1,orientation=2,appearance=4,all=7};
    VisualTime begin,end;
    scene_source::WorldActorPose from,to;
    std::optional<TransformMotion> orientation_motion;
    bool continuous{};
    unsigned fields{};
    ActorSegment(VisualTime first,const scene_source::WorldActorPose &a,VisualTime last,
               const scene_source::WorldActorPose &b,bool cut,unsigned selected)
        :begin(first),end(last),from(a),to(b),continuous(!cut && ordered(first,last)),fields(selected) {
        if(continuous && (fields&orientation) && a.billboard!=b.billboard)
            orientation_motion.emplace();
    }
    struct Sample {
        unsigned fields{};
        scene_source::WorldActorPose pose{};
        void apply(WorldPose &draw,unsigned opacity) const noexcept {
            if(fields&placement)draw.anchor=pose.anchor;
            if(fields&orientation)draw.billboard=pose.billboard;
            if(fields&appearance)
                draw.tint=(pose.rgba&0xffffffu)|((((pose.rgba>>24)*opacity)/128u)<<24);
        }
    };

    Sample at(std::int64_t time_ns) const noexcept {
        const auto t=continuous_phase(begin,end,time_ns,continuous);
        if(t==0)return {fields,from};
        if(t==1) {
            Sample value{fields,to};
            // Equal endpoints retain the first exact value, including signed zeroes.
            if((fields&placement) && from.anchor==to.anchor)value.pose.anchor=from.anchor;
            if((fields&orientation) && from.billboard==to.billboard)value.pose.billboard=from.billboard;
            return value;
        }
        Sample value{fields,{}};
        if(fields&placement)value.pose.anchor=mix(from.anchor,to.anchor,t);
        if(fields&orientation)
            value.pose.billboard=orientation_motion ? orientation_motion->at(from.billboard,to.billboard,t) : from.billboard;
        if(fields&appearance)value.pose.rgba=mix_tint(from.rgba,to.rgba,t);
        return value;
    }
    void sample(WorldPose &draw,std::int64_t time_ns,unsigned opacity=128) const noexcept {at(time_ns).apply(draw,opacity);}
};
struct ActorCurve : CoefficientHistory<ActorSegment> {
    using enum ActorSegment::Field;
    using CoefficientHistory::CoefficientHistory;
    ActorSegment::Sample at(std::int64_t time_ns) const noexcept {return segment_at(time_ns).at(time_ns);}
    void sample(WorldPose &draw,std::int64_t time_ns,unsigned opacity=128) const noexcept {at(time_ns).apply(draw,opacity);}
};
class ActorOwner {
    scene_source::WorldActorPose last_{},previous_{};
    VisualTime time_{},previous_time_{};
    std::shared_ptr<const ActorCurve> curve_;
    bool cut_at_time_{};
public:
    const std::shared_ptr<const ActorCurve> &current() const noexcept {return curve_;}
    const std::shared_ptr<const ActorCurve> &publish(const scene_source::WorldActorPose &pose,VisualTime time,bool cut=false,
                                                   unsigned fields=ActorCurve::all) {
        cut_at_time_=cut || (time==time_ && cut_at_time_);
        if(time!=time_) {previous_=last_;previous_time_=time_;}
        auto leaf=std::make_shared<const ActorSegment>(previous_time_,previous_,time,pose,cut_at_time_,fields);
        curve_=std::make_shared<const ActorCurve>(std::move(leaf),curve_.get());
        time_=time;last_=pose;return curve_;
    }
};

} // namespace ps2::visual_state

namespace ps2::scene_source {
// A publication retains coefficients from the owners of its local pose,
// parent placement and camera. It holds no completed source frame or pixels.
struct ActorPartCurve {
    std::uint64_t revision{};
    std::int64_t retired_ns{INT64_MAX};
    std::shared_ptr<const visual_state::ObjectCurve> curve;
};
using ActorPartCurves=std::vector<ActorPartCurve>;
struct VisualWorldState {
    VisualTime time;
    std::shared_ptr<const visual_state::ObjectCurve> object;
    std::shared_ptr<const visual_state::ActorCurve> actor;
    std::shared_ptr<const visual_state::CameraCurve> camera;
    std::shared_ptr<const visual_state::CoefficientChannel<visual_state::CameraCurve>> camera_updates{};
    // All parts of one actor are published as a single immutable observation.
    // Sorted by local chart revision, including recently retired charts.
    std::shared_ptr<const ActorPartCurves> actor_parts{};
    const visual_state::ObjectCurve *part_at(std::uint64_t revision,VisualTime sample) const noexcept {
        if(!actor_parts || (sample.epoch && sample.epoch!=time.epoch))return nullptr;
        const auto at=std::ranges::lower_bound(*actor_parts,revision,{},&ActorPartCurve::revision);
        return at!=actor_parts->end() && at->revision==revision && at->curve->covers(sample.time_ns)
            ? at->curve.get() : nullptr;
    }
    bool covers(VisualTime sample) const noexcept {
        return (!sample.epoch || sample.epoch==time.epoch) &&
            (!object || object->covers(sample.time_ns)) && (!actor || actor->covers(sample.time_ns));
    }
};
class VisualWorldChannel : public visual_state::CoefficientChannel<VisualWorldState> {};
}

namespace ps2::visual_state {
// Exact physical recordings can outlive the source marker. Accumulate their
// owner histories during the existing World admission, not a render-time
// prepass. The latest authored endpoint (including same-time revisions) is
// independent of insertion order.
inline void remember_camera(std::vector<CameraBinding> &bindings,const scene_source::VisualWorldState &state) {
    if(!state.camera_updates || !state.camera || state.camera->epoch()!=state.time.epoch)return;
    const auto at=std::find_if(bindings.begin(),bindings.end(),[&](const CameraBinding &binding) {
        return binding.channel==state.camera_updates && binding.curve->epoch()==state.time.epoch;
    });
    if(at==bindings.end())bindings.push_back({state.camera_updates,state.camera});
    else if(state.camera->end_time_ns()>at->curve->end_time_ns() ||
            (state.camera->end_time_ns()==at->curve->end_time_ns() &&
             state.camera->end_sample()>at->curve->end_sample()))
        at->curve=state.camera;
}

// Every output and its reuse probes observe the owner histories published at
// the admitted source seal, plus the first known closing segment. Pin these
// before walking any draws. A source may be delayed without requiring either
// the original draw's birth pose or a lucky preceding rendered output.
enum class SceneHistory { visual, authored };
class CameraSampler {
    struct Entry {
        std::shared_ptr<const CameraChannel> channel;
        std::uint64_t epoch{};
        std::shared_ptr<const CameraCurve> selected;
        std::shared_ptr<const CameraSegment> forward;
        Camera value{};
        std::int64_t time{};
        bool sampled{};
        enum class Origin : unsigned { sealed, recording, live, draw } origin{};
    };
    std::vector<Entry> entries_;
    SceneHistory history_{SceneHistory::visual};
    auto find(const CameraChannel *channel,std::uint64_t epoch,const CameraCurve *captured=nullptr) {
        return std::find_if(entries_.begin(),entries_.end(),[&](const Entry &entry) {
            return entry.channel.get()==channel && entry.epoch==epoch && (channel || entry.selected.get()==captured);
        });
    }
    auto capture(const std::shared_ptr<const CameraChannel> &channel,std::uint64_t epoch,
                 const std::shared_ptr<const CameraCurve> &fallback,std::int64_t time,Entry::Origin origin) {
        auto &entry=entries_.emplace_back();
        entry.channel=channel;
        entry.epoch=epoch;
        // A compacted live channel must not clamp an older sample to its
        // first future key while a draw or recording still owns the interval.
        if(channel && history_==SceneHistory::visual) {
            auto current=channel->lease();
            if(current && current->epoch()==epoch && current->covers(time)) {
                entry.selected=std::move(current);
                entry.origin=Entry::Origin::live;
                return std::prev(entries_.end());
            }
        }
        entry.selected=fallback;
        entry.origin=origin;
        return std::prev(entries_.end());
    }
public:
    void reset() noexcept {entries_.clear();}
    void begin(std::span<const CameraBinding> source={},std::int64_t time=-1,
               SceneHistory history=SceneHistory::visual) {
        reset();
        history_=history;
        entries_.reserve(source.size());
        for(const auto &binding:source) {
            if(!binding.channel || !binding.curve)continue;
            auto &entry=entries_.emplace_back();
            entry.channel=binding.channel;
            entry.epoch=binding.curve->epoch();
            entry.selected=binding.curve;
            if(history_==SceneHistory::visual && (time<0 || time>entry.selected->end_time_ns()))
                entry.forward=binding.curve->forward();
        }
    }
    void bind_recording(std::span<const CameraBinding> recording,std::int64_t time) {
        for(const auto &binding:recording) {
            const auto epoch=binding.curve->epoch();
            auto at=find(binding.channel.get(),epoch);
            if(at!=entries_.end()) {
                // A sealed owner is authoritative. Only repair a genuinely
                // missing interval before that owner has been sampled.
                if(!at->sampled && (!at->selected || !at->selected->covers(time)) &&
                   binding.curve->covers(time)) {
                    at->selected=binding.curve;
                    at->origin=Entry::Origin::recording;
                    at->forward.reset();
                }
                continue;
            }
            capture(binding.channel,epoch,binding.curve,time,Entry::Origin::recording);
        }
    }
    bool sample(Camera &out,const scene_source::VisualWorldState &state,std::int64_t time) {
        if(!state.camera_updates && !state.camera)return false;
        auto at=find(state.camera_updates.get(),state.time.epoch,state.camera.get());
        if(at==entries_.end())
            at=capture(state.camera_updates,state.time.epoch,state.camera,time,Entry::Origin::draw);
        auto &entry=*at;
        if(!entry.selected)return false;
        if(!entry.sampled || entry.time!=time) {
            const bool forward=entry.forward && time>entry.selected->end_time_ns() &&
                entry.forward->end.epoch==entry.epoch && entry.forward->begin.time_ns<=time;
            entry.value=forward ? entry.forward->sample(time) : entry.selected->sample(time);
            if(scene_trace::observing())
                scene_trace::graphics(scene_trace::Stage::sampled,{scene_trace::ns(time),
                    scene_trace::ns(entry.selected->end_time_ns()),entry.selected->end_sample(),
                    forward,static_cast<unsigned>(entry.origin)},&entry.value);
            entry.time=time;entry.sampled=true;
        }
        out=entry.value;
        return true;
    }
};
// The FIFO writer alone changes the retirement boundary. Fixed source tapes
// have no roster birth until an explicit retirement binds their interval.
struct WorldLifetime {
    const std::uint64_t epoch;
    const std::int64_t born_ns;
    const bool fixed_source;
    bool explicit_retirement{}; // writer only
    WorldLifetime(std::uint64_t epoch,std::int64_t born,std::int64_t end=INT64_MAX,
                  bool fixed=false,bool explicit_end=false) noexcept
        :epoch(epoch),born_ns(born),fixed_source(fixed),explicit_retirement(explicit_end),retired_(end) {}
    std::int64_t retirement() const noexcept {return retired_.load(std::memory_order_acquire);}
    void retire(std::int64_t time,bool explicit_end) noexcept {
        const auto prior=retired_.load(std::memory_order_relaxed);
        if(explicit_end || prior==INT64_MAX)
            retired_.store(std::min(prior,time),std::memory_order_release);
        explicit_retirement|=explicit_end;
    }
private:
    std::atomic<std::int64_t> retired_;
};

// Camera projection and model products are pure functions of their matrix
// bits. Many native effects (and the vertices of a strip) share these values.
// A small bounded cache avoids multiplying the same matrices per primitive.
class EffectProjectors {
    using Bits=std::array<std::uint32_t,16>;
    static Bits bits(const Matrix &m) noexcept {return std::bit_cast<Bits>(m);}
    struct Model {Bits key;Matrix product;};
    std::optional<Bits> view_,projection_;
    Matrix camera_{};
    std::array<Model,4> models_{};
    unsigned count_{},next_{};
public:
    void reset() noexcept {view_.reset();projection_.reset();count_=next_=0;}
    void select(const Camera &camera) {
        const auto v=bits(camera.view),p=bits(camera.projection);
        if(view_==v && projection_==p)return;
        view_=v;projection_=p;
        camera_=scene_camera::multiply(camera.projection,camera.view);
        count_=next_=0;
    }
    const Matrix &project(const Matrix &model) {
        const auto key=bits(model);
        for(unsigned i=0;i<count_;++i)if(models_[i].key==key)return models_[i].product;
        const auto at=next_;
        models_[at]={key,scene_camera::multiply(camera_,model)};
        if(count_<models_.size())++count_;
        next_=(next_+1)%models_.size();
        return models_[at].product;
    }
};

// Parts of one actor and separate resource bindings can reference the same
// live owner. Pin its publication at first use for the entire output, across
// reuse probes, visibility, geometry recording and the camera receipt.
class SceneSampler {
    // A draw often has several parts from the same publication. References to
    // hash nodes survive rehash; discard the shortcut before any node can die.
    template<class Key,class Sample>
    class Samples {
        using Map=std::unordered_map<Key,Sample>;
        Map entries_;
        typename Map::value_type *last_{};
    public:
        Samples()=default;
        Samples(const Samples &)=delete;
        Samples &operator=(const Samples &)=delete;
        void begin() {
            last_=nullptr;
            for(auto at=entries_.begin();at!=entries_.end();) {
                if(std::exchange(at->second.used,false))++at;
                else at=entries_.erase(at);
            }
        }
        void reset() {last_=nullptr;entries_.clear();}
        Sample &get(const auto &owner,const auto &...args) {
            if(!last_ || last_->first!=owner)last_=&*entries_.try_emplace(owner,args...).first;
            return last_->second;
        }
    };
    template<class T>
    struct Timed {
        std::optional<std::int64_t> time;
        T value{};
        bool used{};
        const T &at(std::int64_t t,const auto &evaluate) {
            if(time!=t) {value=evaluate();time=t;}
            used=true;
            return value;
        }
    };
    template<class T> struct Pinned {
        T value{};
        bool used{};
        const T &get(const auto &read) {
            if(!used) {
                value=read();
                used=true;
            }
            return value;
        }
    };
    Samples<std::shared_ptr<const void>,Pinned<std::shared_ptr<const void>>> observations_;
    // Keep an immutable world publication across outputs. The channel key
    // owns its slot lifetime; refresh still checks for a same-time replacement
    // on every new observation, without pinning a stable slot for every draw.
    struct WorldPublication {
        scene_source::VisualWorldChannel::Observer reader;
        bool used{};
    };
    Samples<std::shared_ptr<const scene_source::VisualWorldChannel>,WorldPublication> world_publications_;
    // Unlike immutable actor coefficients, an effect can see a newly
    // published curve or camera at the same timestamp in the next output.
    struct OutputEffect {
        screen_source::EffectCameraSample value;
        std::int64_t time{};
        bool used{},authored{};
    };
    Samples<std::shared_ptr<const screen_source::EffectGeometry>,OutputEffect> effects_;
    struct ProjectionProgram {
        std::unique_ptr<screen_source::EffectProjectionProgram> value;
        bool initialized{},phase_initialized{},used{};
    };
    Samples<std::shared_ptr<const screen_source::EffectSegment>,ProjectionProgram> effect_programs_;
    struct PerspectiveProgram {
        std::shared_ptr<const screen_source::EffectPerspectiveKeys> value;
        bool initialized{},used{};
    };
    Samples<std::shared_ptr<const screen_source::EffectSegment>,PerspectiveProgram> effect_perspectives_;
    Samples<std::shared_ptr<const ActorCurve>,Timed<ActorSegment::Sample>> actors_;
    // Consecutive meshes in a ModelRun share a single immutable curve.
    // Keep its identity alive without retaining a mesh or animation lease.
    std::shared_ptr<const ObjectCurve> model_curve_;
    std::int64_t model_time_{};
    Matrix model_value_;
    using Animation=scene_source::WorldAnimation;
    struct LastJoint {
        std::shared_ptr<const Animation> binding;
        std::int64_t time{};
        unsigned joint{};
        scene_source::JointMatrices value;
    };
    LastJoint last_joint_;
    struct SampledAnimation {
        explicit SampledAnimation(const Animation &source):reader(source.make_reader()) {}
        std::unique_ptr<Animation::Reader> reader;
        bool used{};
    };
    Samples<std::shared_ptr<const Animation>,SampledAnimation> animations_;
public:
    struct SampledSkin {
        std::shared_ptr<scene_source::SkinPalette> palette;
        std::int64_t time{};
        bool used{};

        template<class Build>
        std::shared_ptr<const scene_source::SkinPalette> at(const std::shared_ptr<const scene_source::WorldSkin> &source,
                                                            std::int64_t sample_time,Build build) {
            if(!used || time!=sample_time) {
                used=false;
                build(palette);
                time=sample_time;
                used=true;
            }
            if(palette)return palette;
            return {source,&source->matrices};
        }
    };
private:
    Samples<std::shared_ptr<const scene_source::WorldSkin>,SampledSkin> skins_;
    Samples<std::shared_ptr<const scene_source::WorldUvAnimation>,Timed<std::array<std::uint32_t,2>>> uvs_;
    Samples<std::shared_ptr<WorldLifetime>,Pinned<std::int64_t>> memberships_;
    SceneHistory history_{SceneHistory::visual};
    bool smooth_transitions_{};
public:
    CameraSampler cameras;
    scene_source::CameraKey field_camera{};
    EffectProjectors effect_projectors;
    screen_source::EffectPointCache effect_points;
    std::uint64_t effect_prepared_points{},effect_coefficient_points{};

    void begin(std::span<const CameraBinding> source,std::int64_t time,SceneHistory scene_history,
               scene_source::CameraKey field={},bool smooth_transitions=false) {
        history_=scene_history;
        smooth_transitions_=smooth_transitions && history_==SceneHistory::visual;
        field_camera=field;
        cameras.begin(source,time,scene_history);
        model_curve_.reset();
        last_joint_.binding.reset();
        actors_.begin();animations_.begin();skins_.begin();
        uvs_.begin();memberships_.begin();world_publications_.begin();observations_.begin();effects_.begin();effect_programs_.begin();effect_perspectives_.begin();
        effect_points.reset();effect_prepared_points=effect_coefficient_points=0;
    }
    void reset() {
        field_camera={};
        smooth_transitions_=false;
        cameras.reset();effect_projectors.reset();
        model_curve_.reset();
        last_joint_.binding.reset();
        actors_.reset();animations_.reset();skins_.reset();
        uvs_.reset();memberships_.reset();world_publications_.reset();observations_.reset();effects_.reset();effect_programs_.reset();effect_perspectives_.reset();
        effect_points.reset();effect_prepared_points=effect_coefficient_points=0;
    }

    std::int64_t retirement(const std::shared_ptr<WorldLifetime> &life) {
        return memberships_.get(life).get([&] {return life->retirement();});
    }

    bool smooth_transitions() const noexcept {return smooth_transitions_;}

    Animation::Reader *reader(const std::shared_ptr<const Animation> &publication) {
        auto &sample=animations_.get(publication,*publication);
        sample.used=true;
        return sample.reader.get();
    }

    // Rigid pieces attached to the same animated joint need precisely the
    // same pair of matrices. Key on the actual binding, never just a joint
    // number or a publication timestamp shared by independent skeletons.
    bool reuse_joint(WorldSample &draw,const WorldMotion &motion,std::int64_t time) const {
        if(last_joint_.binding!=motion.animation || last_joint_.time!=time ||
           last_joint_.joint!=motion.animation_joint)return false;
        draw.model=last_joint_.value.world;
        draw.normal=last_joint_.value.normal;
        return true;
    }
    void remember_joint(const WorldSample &draw,const WorldMotion &motion,std::int64_t time) {
        last_joint_.binding=motion.animation;
        last_joint_.joint=motion.animation_joint;
        last_joint_.time=time;
        last_joint_.value={draw.model,*draw.normal};
    }

    SampledSkin &skin(const std::shared_ptr<const scene_source::WorldSkin> &source) { return skins_.get(source); }

    auto sample_uv(const std::shared_ptr<const scene_source::WorldUvAnimation> &clip,std::int64_t time) {
        return uvs_.get(clip).at(time,[&] {return clip->sample(time);});
    }

    void sample_actor(WorldPose &draw,const std::shared_ptr<const ActorCurve> &curve,std::int64_t time,unsigned opacity) {
        actors_.get(curve).at(time,[&] {return curve->at(time);}).apply(draw,opacity);
    }

    void sample_model(WorldPose &draw,const std::shared_ptr<const ObjectCurve> &curve,
                      const ObjectSegment &segment,std::int64_t time) {
        if(model_curve_==curve && model_time_==time) {
            draw.model=model_value_;
            return;
        }
        segment.sample(draw,time);
        model_curve_=curve;
        model_time_=time;
        model_value_=draw.model;
    }

    template<class Build>
    const screen_source::EffectProjectionProgram *effect_program(
        const std::shared_ptr<const screen_source::EffectSegment> &segment,bool phase_requested,Build build) {
        auto &entry=effect_programs_.get(segment);
        const bool rows=!entry.initialized;
        const bool coefficients=phase_requested && !entry.phase_initialized;
        if(rows || coefficients) {
            // Irregular output phases cannot consume a dyadic proof at all.
            // Delay that work until a compatible phase actually asks for it.
            if(entry.value)build(*entry.value,rows,coefficients);
            else {
                screen_source::EffectProjectionProgram value;
                build(value,rows,coefficients);
                if(value.any())entry.value=std::make_unique<screen_source::EffectProjectionProgram>(std::move(value));
            }
            entry.initialized=true;
            entry.phase_initialized|=coefficients;
        }
        entry.used=true;
        return entry.value.get();
    }

    template<class Build>
    std::shared_ptr<const screen_source::EffectPerspectiveKeys> effect_perspective(
        const std::shared_ptr<const screen_source::EffectSegment> &segment,Build build) {
        auto &entry=effect_perspectives_.get(segment);
        if(!entry.initialized) {
            if(auto value=build())entry.value=std::make_shared<const screen_source::EffectPerspectiveKeys>(*value);
            entry.initialized=true;
        }
        entry.used=true;
        return entry.value;
    }

    template<class Build>
    const screen_source::EffectCameraSample &effect(
        const std::shared_ptr<const screen_source::EffectGeometry> &source,
        std::int64_t time,Build build,bool authored=false) {
        auto &entry=effects_.get(source);
        if(!entry.used || entry.time!=time || entry.authored!=authored) {
            entry.value=build();
            entry.time=time;
            entry.authored=authored;
            entry.used=true;
        }
        return entry.value;
    }

    const std::shared_ptr<const scene_source::VisualWorldState> &observe(
            const std::shared_ptr<const scene_source::VisualWorldChannel> &channel) {
        static const std::shared_ptr<const scene_source::VisualWorldState> empty;
        if(history_==SceneHistory::authored)return empty;
        auto &entry=world_publications_.get(channel);
        if(!entry.used) {
            channel->refresh(entry.reader);
            entry.used=true;
        }
        return entry.reader.value();
    }

    template<class Channel>
    auto observe(const std::shared_ptr<const Channel> &channel) {
        using Value=typename decltype(channel->lease())::element_type;
        if(history_==SceneHistory::authored)return std::shared_ptr<Value>{};
        auto &entry=observations_.get(channel);
        return std::static_pointer_cast<Value>(entry.get([&] {return channel->lease();}));
    }
};
inline thread_local SceneSampler *active_scene_sampler=nullptr;

// Read once for publication and presentation. Exact samples opt out separately.
inline bool animation_transitions_enabled() noexcept {
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_ACCENTED_ANIMATION");
        return !(value && value[0]=='0' && value[1]=='\0');
    }();
    return enabled;
}
inline bool smooth_animation_transitions() noexcept {
    return active_scene_sampler && active_scene_sampler->smooth_transitions();
}

inline auto sample_uv_literal(const std::shared_ptr<const scene_source::WorldUvAnimation> &clip,std::int64_t time) {
    return active_scene_sampler ? active_scene_sampler->sample_uv(clip,time) : clip->sample(time);
}

inline bool world_visible(const std::shared_ptr<WorldLifetime> &life,std::int64_t time) {
    const auto end=active_scene_sampler ? active_scene_sampler->retirement(life) : life->retirement();
    return (life->fixed_source && end==INT64_MAX) || (time>=life->born_ns && time<end);
}

// Physical source resolution gets an independent observation even when
// nested inside an output. Ordinary reuse probes and raster passes share it.
class SceneSampleScope {
    std::optional<SceneSampler> local_;
    SceneSampler *previous_=active_scene_sampler;
    bool resumed_{};
public:
    // A scene execution can resume its pinned observations for several
    // probes and the final record without leaving a thread-local scope live
    // while the scheduler handles unrelated work.
    explicit SceneSampleScope(SceneSampler &prepared):resumed_(true) {
        active_scene_sampler=&prepared;
    }
    explicit SceneSampleScope(SceneSampler *persistent=nullptr,bool inherit=true,
                              std::span<const CameraBinding> source={},
                              std::span<const CameraBinding> recording={},std::int64_t time=-1,
                              SceneHistory scene_history=SceneHistory::visual,
                              scene_source::CameraKey field={},bool smooth_transitions=false) {
        if(!previous_ || !inherit || (scene_history==SceneHistory::authored && previous_->smooth_transitions())) {
            auto *sampler=persistent && persistent!=previous_ ? persistent : &local_.emplace();
            sampler->begin(source,time,scene_history,field,smooth_transitions);
            active_scene_sampler=sampler;
        }
        active_scene_sampler->cameras.bind_recording(recording,time);
    }
    ~SceneSampleScope() {
        if(!resumed_ && active_scene_sampler!=previous_) {
            active_scene_sampler->cameras.reset();
        }
        active_scene_sampler=previous_;
    }
    SceneSampleScope(const SceneSampleScope &)=delete;
    SceneSampleScope &operator=(const SceneSampleScope &)=delete;
};

template<class Channel>
auto observe_channel(const std::shared_ptr<const Channel> &channel) {
    // Standalone author-side queries read the current publication directly.
    return active_scene_sampler ? active_scene_sampler->observe(channel) : channel->lease();
}

inline bool evaluate_camera(Camera &out,const scene_source::VisualWorldState &state,std::int64_t time) {
    if(active_scene_sampler)return active_scene_sampler->cameras.sample(out,state,time);
    if(state.camera_updates)return CameraSampler{}.sample(out,state,time);
    if(!state.camera)return false;
    out=state.camera->sample(time);
    return true;
}
inline void evaluate_into(WorldSample &draw,const WorldMotion &motion,VisualTime time,
                          const WorldMotion *placement=nullptr) {
    // A sampler already owns the immutable states through this output.
    // Only a standalone invocation needs a separate lease for each input.
    using State=scene_source::VisualWorldState;
    const auto observe=[](const auto &channel,std::shared_ptr<const State> &lease) -> const State * {
        if(!channel)return nullptr;
        if(active_scene_sampler)return active_scene_sampler->observe(channel).get();
        lease=channel->lease();
        return lease.get();
    };
    std::shared_ptr<const State> local_lease,parent_lease;
    const auto *current=observe(motion.visual_updates,local_lease);
    const auto *primary=motion.visual.get();
    const auto epoch=time.epoch ? time.epoch : primary ? primary->time.epoch : 0;
    const auto *part_curve=current && motion.actor_local_revision ?
        current->part_at(motion.actor_local_revision,{epoch,time.time_ns}) : nullptr;
    if(current && !motion.actor_local_revision && current->covers({epoch,time.time_ns}))primary=current;
    const auto &parent_motion=placement ? *placement : motion;
    const auto *parent=active_scene_sampler && parent_motion.placement_updates==motion.visual_updates ?
        current : observe(parent_motion.placement_updates,parent_lease);
    const auto parent_epoch=time.epoch ? time.epoch : primary ? primary->time.epoch :
        parent_motion.placement_visual ? parent_motion.placement_visual->time.epoch : 0;
    const auto *live_parent=parent && parent->covers({parent_epoch,time.time_ns}) ? parent : nullptr;
    bool has_camera=false;
    // Each pointer stays pinned by the draw or by this operation's live lease.
    const auto *part=part_curve && (!primary || part_curve!=primary->object.get()) ?
        &part_curve->segment_at(time.time_ns) : nullptr;
    const auto apply=[&](const scene_source::VisualWorldState *state,bool replace_model) {
        if(!state || (time.epoch && state->time.epoch!=time.epoch))return;
        if(const auto &curve=state->object) {
            // A joint (or a live local part) supplies the final matrix.
            // Earlier leaves may own other channels, even on a curve
            // whose newest publication only writes a model.
            const auto &segment=curve->segment_at(time.time_ns);
            if(segment.fields!=ObjectSegment::model)segment.sample(draw,time.time_ns);
            else if(!replace_model && !motion.animation) {
                if(active_scene_sampler)active_scene_sampler->sample_model(draw,curve,segment,time.time_ns);
                else segment.sample(draw,time.time_ns);
            }
        }
        if(state->actor) {
            if(active_scene_sampler)active_scene_sampler->sample_actor(draw,state->actor,time.time_ns,motion.actor_opacity);
            else state->actor->sample(draw,time.time_ns,motion.actor_opacity);
        }
        // The native camera owner takes precedence over a generic placement
        // channel's older camera observation. A reset cannot change epochs
        // underneath an already retained scene.
        if(!has_camera)has_camera=evaluate_camera(draw.camera,*state,time.time_ns);
    };
    const auto *captured_parent=parent_motion.placement_visual.get();
    apply(primary,part && (part->fields&ObjectSegment::model));
    if(part && (!motion.animation || part->fields!=ObjectSegment::model))part->sample(draw,time.time_ns);
    if(captured_parent!=primary)apply(captured_parent,false);
    // Retain the captured parent as the base for a partial live override.
    if(live_parent!=captured_parent && (live_parent!=primary || captured_parent))apply(live_parent,false);
    const bool animated=motion.program && motion.program->skin && motion.program->skin->animated();
    if(!motion.animation && !animated)return;
    if(!animated && active_scene_sampler && active_scene_sampler->reuse_joint(draw,motion,time.time_ns))return;
    // One render operation pins each distinct skeleton once. Source authors
    // may publish another value at the same game timestamp, so the next
    // operation must acquire anew rather than memoizing by timestamp alone.
    using Animation=scene_source::WorldAnimation;
    struct Lease {
        const Animation *source{};
        std::shared_ptr<const Animation> value;
        Animation::Reader *reader{};
        bool sample(std::int64_t t,unsigned joint,Matrix &world,Matrix &normal) {
            // Merely comparing a skin anchor with its pinned publication
            // needs no per-skeleton reader or joint scratch.
            if(!reader && active_scene_sampler)reader=active_scene_sampler->reader(value);
            return reader ? reader->sample(t,joint,world,normal) : value->sample(t,joint,world,normal);
        }
    };
    std::array<Lease,5> leases;unsigned count{}; // one model plus four skin bindings
    const auto lease=[&](const std::shared_ptr<const Animation> &source)->Lease & {
        for(unsigned i=0;i<count;++i)if(leases[i].source==source.get())return leases[i];
        auto &entry=leases[count++];entry.source=source.get();entry.value=source->lease_at(time.time_ns);
        if(!entry.value)entry.value=source;
        return entry;
    };
    if(motion.animation) {
        Matrix normal;
        auto &model=lease(motion.animation);
        if(!model.sample(time.time_ns,motion.animation_joint,draw.model,normal))
            throw std::runtime_error("Invalid visual animation joint");
        draw.normal=normal;
        if(!animated && model.reader)active_scene_sampler->remember_joint(draw,motion,time.time_ns);
    }
    if(animated) {
        const auto build=[&](std::shared_ptr<scene_source::SkinPalette> &palette) {
            const auto &skin=*motion.program->skin;
            bool changed=false;
            for(unsigned i=0;i<skin.joints.size();++i) {
                const auto &binding=skin.joints[i];
                Matrix value;
                if(binding.animation && (binding.time.time_ns!=time.time_ns ||
                   (smooth_animation_transitions() && lease(binding.animation).value->visual_adjusted_at(time.time_ns)))) {
                    Matrix world,normal;
                    if(!lease(binding.animation).sample(time.time_ns,binding.joint,world,normal))
                        throw std::runtime_error("Invalid visual skin joint");
                    value=scene_camera::multiply(world,binding.inverse_bind);
                } else if(!binding.animation || !binding.animation->refresh_skin_anchor(
                        *lease(binding.animation).value,time.time_ns,binding.joint,binding.inverse_bind,value)) {
                    if(changed)(*palette)[i]=skin.matrices[i];
                    continue;
                }
                // Allocate only at the first changed slot. A fully authored
                // palette keeps its original owner without copying any rows.
                if(!changed) {
                    if(!palette || palette.use_count()!=1)palette=std::make_shared_for_overwrite<scene_source::SkinPalette>();
                    std::copy_n(skin.matrices.begin(),i,palette->begin());
                    changed=true;
                }
                (*palette)[i]=value;
            }
            if(!changed)palette.reset();
        };
        SceneSampler::SampledSkin standalone;
        auto &skin=active_scene_sampler ? active_scene_sampler->skin(motion.program->skin) : standalone;
        draw.skin=skin.at(motion.program->skin,time.time_ns,build);
    }
}

inline WorldSample evaluate(const WorldDraw &source,VisualTime time) {
    WorldSample draw(source,source.source.camera);
    if(active_scene_sampler) {
        evaluate_into(draw,source,time);
    } else {
        // A standalone evaluation is a complete one-draw recording. It has
        // the captured bindings of that draw even without a display seal.
        std::vector<CameraBinding> recording;
        if(source.visual)remember_camera(recording,*source.visual);
        if(source.placement_visual)remember_camera(recording,*source.placement_visual);
        SceneSampleScope scope(nullptr,true,{},recording,time.time_ns);
        evaluate_into(draw,source,time);
    }
    return draw;
}
inline WorldSample evaluate(const WorldDraw &source,std::int64_t game_time_ns) {
    return evaluate(source,VisualTime{0,game_time_ns});
}
} // namespace ps2::visual_state
