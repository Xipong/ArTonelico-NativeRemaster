#pragma once

#include "at1_screen_source.hpp"
#include "at1_visual_state.hpp"
#include <map>
#include <tuple>
#include <limits>

namespace ps2::screen_source {

namespace effect_lifetime {
struct Registry {
    std::map<std::uint64_t,std::uint64_t> objects;
    std::uint64_t serial{},epoch{},world{};
};
inline Registry &registry() {
    static Registry value;
    const auto world=scene_source::world_epoch.load(std::memory_order_relaxed);
    if(value.epoch!=scene_source::visual_epoch || value.world!=world) {
        value.objects.clear();value.epoch=scene_source::visual_epoch;value.world=world;
    }
    return value;
}
inline std::uint64_t begin(std::uint64_t owner) {
    auto &state=registry();
    if(!owner || state.serial==UINT64_MAX)throw std::runtime_error("Effect lifetime exhausted");
    return state.objects[owner]=++state.serial;
}
inline void retire(std::uint64_t owner) {registry().objects.erase(owner);}
inline std::uint64_t current(std::uint64_t owner) {
    const auto &objects=registry().objects;
    const auto at=objects.find(owner);
    return at==objects.end() ? begin(owner) : at->second;
}
} // namespace effect_lifetime

// Numerical inputs owned by an effect, before perspective division. Exact
// authored vertices remain the endpoint oracle; no camera is reconstructed
// from those screen coordinates or from an arbitrary projection matrix.
struct EffectTransforms {
    std::array<scene_source::Matrix,4> projectors{},models{};
};
// An authenticated, rigid Screen step in whole source pixels. The endpoint
// owns every non-position attribute. Only display samples interpolate: the
// physical bank, captures, hit targets and all subsequent consumers stay exact.
struct ScreenSlide {
    std::int8_t x{},y{},prior_x{},prior_y{};
    explicit operator bool() const noexcept {return x || y;}
    EffectSample sample(EffectSample value,std::int64_t published,std::int64_t time) const noexcept {
        if(published<=0 || time>=published)return value;
        constexpr auto tick=scene_source::nominal_tick_ns;
        // The newest scene can reach the renderer while the presentation
        // clock is still in the previous interval. Clamp at the oldest
        // authenticated pose rather than predicting either end of the move.
        const auto age=std::min(2*tick,published-time);
        const auto shift=[&](int delta,int prior){
            return std::lround(16.*(delta*std::min(age,tick)+prior*std::max<std::int64_t>(0,age-tick))/tick);
        };
        const auto dx=shift(x,prior_x),dy=shift(y,prior_y);
        for(unsigned i=0;i<value.count;++i) {
            value.vertices[i].x-=dx;value.vertices[i].y-=dy;
        }
        return value;
    }
};

struct EffectKey {
    enum class Depth : std::uint8_t { integer, integer24, fixed4_24 };
    enum class Texture : std::uint8_t { literal, integer_w };
    scene_source::Matrix positions{},projector{};
    EffectLocalBounds local_bounds;
    scene_source::Matrix model{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    std::array<scene_source::Vector,4> texture_coordinates{};
    std::array<Vertex,4> endpoint{};
    scene_source::Camera source_camera{};
    std::shared_ptr<const scene_source::VisualWorldState> camera;
    std::shared_ptr<const EffectTransforms> transforms;
    scene_source::VisualTime time{};
    std::uint64_t owner{},lifetime{},part{},frame{};
    unsigned count{};
    Depth depth{Depth::integer};
    Texture texture{Texture::literal};
};
struct EffectCurve;
using EffectChannel=visual_state::CoefficientChannel<EffectCurve>;
struct EffectGeometry : EffectKey {
    std::shared_ptr<const EffectCurve> curve;
    std::shared_ptr<const EffectChannel> updates;
    ScreenSlide slide{};
};

struct EffectSegment {
    scene_source::VisualTime begin,end;
    EffectKey from,to;
    EffectSegment(const EffectKey &a,const EffectKey &b):begin(a.time),end(b.time),from(a),to(b) {}
};
// Build only when the render owner needs a perspective GPU pair. The
// interior's fixed projector belongs to the later key. Endpoint codes
// remain the oracle, including old authored rounding. A candidate may be
// approximate between them; the raster owner admits only exact samples.
inline std::optional<EffectPerspectiveKeys> effect_perspective_keys(const EffectSegment &segment) {
    const auto &a=segment.from,&b=segment.to;
    if(a.count!=b.count || !a.count || a.count>4)return {};
    std::array<std::array<float,2>,4> w{};
    bool changed_w=false;
    for(unsigned i=0;i<b.count;++i) {
        const auto &m=b.transforms ? b.transforms->projectors[i] : b.projector;
        w[i]={effect_clip_row(m,a.positions[i],3),effect_clip_row(m,b.positions[i],3)};
        if(!(w[i][0]>0.f && w[i][1]>0.f) || !std::isfinite(w[i][0]) || !std::isfinite(w[i][1]))return {};
        changed_w|=w[i][0]!=w[i][1];
    }
    // Constant W keeps the cheaper affine program. Do not evaluate the
    // other projector rows just to discover that no rational key is needed.
    if(!changed_w)return {};
    EffectPerspectiveKeys keys;
    bool varying=false;
    for(unsigned i=0;i<b.count;++i) {
        const auto &m=b.transforms ? b.transforms->projectors[i] : b.projector;
        const auto maximum=std::max(double(w[i][0]),double(w[i][1]));
        int exponent{};
        std::frexp(maximum,&exponent);
        auto wa=std::ldexp(double(w[i][0]),16-exponent),wb=std::ldexp(double(w[i][1]),16-exponent);
        // Prefer an exactly scaled binary ratio (e.g. 1:2) whenever it
        // fits, before approximating arbitrary floating homogeneous weights.
        if(wa<1 || wb<1 || wa>65535 || wb>65535 ||
           std::trunc(wa)!=wa || std::trunc(wb)!=wb) {
            wa=std::round(double(w[i][0])/maximum*65535.0);
            wb=std::round(double(w[i][1])/maximum*65535.0);
        }
        if(wa<1 || wb<1 || wa>65535 || wb>65535)return {};
        const auto left=std::uint32_t(wa),right=std::uint32_t(wb);
        auto &point=keys.points[i];
        point.weights=left|(right<<16);varying|=left!=right;
        for(unsigned endpoint=0;endpoint<2;++endpoint) {
            const auto &position=endpoint ? b.positions[i] : a.positions[i];
            const auto &source=endpoint ? b.endpoint[i] : a.endpoint[i];
            const auto weight=endpoint ? right : left;
            for(unsigned axis=0;axis<2;++axis) {
                const auto code=axis ? source.y : source.x;
                const auto projected=double(effect_clip_row(m,position,axis))/double(w[i][endpoint])*16.0;
                if(code>65535 || !std::isfinite(projected) || projected<0 || projected>65536)return {};
                const auto low=std::uint64_t(code)*weight,high=low+weight-1;
                // This clamp guarantees the two authored endpoints; a
                // disagreement inside the interval cannot pass certification.
                const auto value=std::clamp(std::round(projected*weight),double(low),double(high));
                point.numerator[endpoint*2+axis]=std::uint32_t(value);
            }
        }
    }
    return varying ? std::optional{keys} : std::nullopt;
}

struct EffectCurve {
    visual_state::CoefficientHistory<EffectSegment> segments;
    EffectCurve(const EffectKey &a,const EffectKey &b,const EffectCurve *previous)
        :segments(std::make_shared<const EffectSegment>(a,b),previous ? &previous->segments : nullptr) {}
    bool covers(scene_source::VisualTime time) const noexcept {
        const auto all=segments.view();
        // A retained draw must hold the newest compatible key after its
        // closing time, just like the sampled camera and world objects.
        return time.epoch==all.back()->end.epoch && visual_state::covers_time<EffectSegment>(all,time.time_ns);
    }
};

inline bool compatible_effect(const EffectKey &a,const EffectKey &b) noexcept {
    if(!a.lifetime || a.owner!=b.owner || a.lifetime!=b.lifetime || a.part!=b.part ||
       a.count!=b.count || a.depth!=b.depth || a.texture!=b.texture ||
       !visual_state::ordered(a.time,b.time) || b.time.time_ns-a.time.time_ns>2*visual_state::tick_ns ||
       !a.frame || b.frame!=a.frame+1)return false;
    if(bool(a.camera)!=bool(b.camera) || bool(a.transforms)!=bool(b.transforms))return false;
    if(a.camera)return a.source_camera.identity==b.source_camera.identity &&
        a.source_camera.generation==b.source_camera.generation &&
        // Sampling holds the old camera across a projection chart change.
        // Cut the effect interval too, instead of mixing the next shot's
        // geometry, UV and flash tint under that held camera.
        scene_camera::same_projection_chart(a.source_camera.projection,b.source_camera.projection) &&
        (a.transforms ? a.transforms->models==b.transforms->models : a.model==b.model);
    return a.transforms ? a.transforms->projectors==b.transforms->projectors : a.projector==b.projector;
}

// `lifetime` is supplied by the actual constructor/reset owner. Zero permits
// camera resampling only. It never authorizes matching unrelated records that
// happen to reuse a guest address.
inline void publish_effect_geometry(Draw &draw,EffectGeometry geometry) {
    geometry.count=draw.count;geometry.endpoint=draw.vertices;geometry.frame=draw.frame;
    if(!geometry.count || geometry.count>4 || !scene_source::finite(geometry.positions) ||
       !scene_source::finite(geometry.projector) || !scene_source::finite(geometry.model))return;
    if(geometry.transforms)for(unsigned i=0;i<geometry.count;++i)
        if(!scene_source::finite(geometry.transforms->projectors[i]) || !scene_source::finite(geometry.transforms->models[i]))return;
    geometry.local_bounds=EffectLocalBounds::make(std::span(geometry.positions).first(geometry.count));
    using Id=std::tuple<std::uint64_t,std::uint64_t,std::uint64_t>;
    // Retain the immutable key already published to the draw. Only the
    // material identity is needed from Primitive, not another vertex array.
    struct Material {
        scene_source::WorldTopology topology{};
        unsigned context{};
        bool smooth{},textured{},fog{},blend{},antialias{},fixed_uv{};
        ::at1::hud_source::TextureSource texture;
        bool operator==(const Material &) const = default;
    };
    struct Owner {
        std::shared_ptr<const EffectGeometry> last;
        Material material;
        std::shared_ptr<EffectChannel> channel;
    };
    static std::map<Id,Owner> owners;
    static std::uint64_t epoch{},world_epoch{};
    static std::uint64_t last_frame{};
    const auto world=scene_source::world_epoch.load(std::memory_order_relaxed);
    if(epoch!=geometry.time.epoch || world_epoch!=world) {
        owners.clear();epoch=geometry.time.epoch;world_epoch=world;last_frame=0;
    }
    // This index is only an EE publication cache. Retained draws own their
    // immutable curves/channels independently, including after retirement.
    if(last_frame!=geometry.frame) {
        last_frame=geometry.frame;
        const auto oldest=geometry.time.time_ns>=0 ? geometry.time.time_ns-scene_source::visual_history_ns : INT64_MIN;
        for(auto it=owners.begin();it!=owners.end();) {
            if(!it->second.last || it->second.last->time.time_ns<oldest)
                it=owners.erase(it);
            else ++it;
        }
    }
    Owner *record=nullptr;
    if(geometry.owner && geometry.lifetime && geometry.time.epoch) {
        auto &owner=owners[{geometry.owner,geometry.lifetime,geometry.part}];
        const Material material{draw.topology,draw.context,draw.smooth,draw.textured,draw.fog,
                                draw.blend,draw.antialias,draw.fixed_uv,draw.texture};
        if(owner.last && owner.material==material && compatible_effect(*owner.last,geometry)) {
            geometry.curve=std::make_shared<const EffectCurve>(*owner.last,geometry,owner.last->curve.get());
            owner.channel->publish(geometry.curve);
        } else {
            // Until the next compatible publication, the authored key is the
            // sample. A zero-length segment would hide the first real interval.
            owner.channel=std::make_shared<EffectChannel>();
            geometry.curve.reset();
        }
        owner.material=material;
        geometry.updates=owner.channel;
        record=&owner;
    }
    draw.effect_geometry=std::make_shared<const EffectGeometry>(std::move(geometry));
    if(record)record->last=draw.effect_geometry;
}

// Selection without projecting any points. Used by the resident camera
// program and its image-reuse proof. The selected leaf pins the exact
// endpoint and its camera provenance even when the channel advances.
struct EffectCameraInput {
    std::shared_ptr<const EffectSegment> segment;
    bool before{},paired{};
    float phase{};
    scene_source::Camera camera;
    scene_source::Matrix projector;
    const EffectKey &key(const EffectGeometry &geometry) const noexcept {
        return segment ? (before ? segment->from : segment->to) : geometry;
    }
    const EffectKey &first(const EffectGeometry &geometry) const noexcept {return paired ? segment->from : key(geometry);}
    const EffectKey &last(const EffectGeometry &geometry) const noexcept {return paired ? segment->to : key(geometry);}
    EffectLocalBounds bounds(const EffectGeometry &geometry) const noexcept {
        auto value=first(geometry).local_bounds;
        if(paired)value.include(last(geometry).local_bounds);
        return value;
    }
};

inline bool same_effect_camera_vertices(const EffectKey &a,const EffectKey &b) noexcept {
    if(a.count!=b.count || a.depth!=b.depth ||
       std::bit_cast<std::array<std::uint32_t,16>>(a.positions)!=std::bit_cast<std::array<std::uint32_t,16>>(b.positions))return false;
    EffectSample x{a.endpoint,a.count},y{b.endpoint,b.count};
    for(unsigned i=0;i<a.count;++i) {
        x.vertices[i].x=x.vertices[i].y=x.vertices[i].z=0;
        y.vertices[i].x=y.vertices[i].y=y.vertices[i].z=0;
    }
    return same_effect_upload(x,y);
}

inline bool effect_gpu_key(const EffectKey &key,bool moving) noexcept {
    if(!key.local_bounds.valid || (moving && !key.local_bounds.moving_safe) ||
       key.transforms || key.texture!=EffectKey::Texture::literal)return false;
    for(unsigned i=0;i<key.count;++i) {
        const auto &v=key.endpoint[i];
        if(v.u>0xffffffu || v.v>0xffffffu)return false;
        for(float value:{v.s,v.t,v.q})if(!(moving ? EffectLocalBounds::motion_normal(value) : EffectLocalBounds::normal(value)) ||
            std::bit_cast<std::uint32_t>(value)==0x80000000u)return false;
    }
    return true;
}

// The original std::lerp contract used by the supported host libraries,
// spelled out to give the RTE shader the identical noncontracted sequence.
// Keep the original endpoint shortcuts in the vector/attribute owners.
inline float effect_lerp(float a,float b,float t) noexcept {
    if(!std::isfinite(a) || !std::isfinite(b))return std::lerp(a,b,t);
    if((a<=0.f && b>=0.f) || (a>=0.f && b<=0.f))return t*b+(1.f-t)*a;
    if(t==1.f)return b;
    const auto x=a+t*(b-a);
    return (t>1.f)==(b>a) ? std::max(b,x) : std::min(b,x);
}
inline scene_source::Vector effect_mix(const scene_source::Vector &a,const scene_source::Vector &b,float t) noexcept {
    if(t==0.f || a==b)return a;
    if(t==1.f)return b;
    scene_source::Vector value;
    for(unsigned i=0;i<4;++i)value[i]=effect_lerp(a[i],b[i],t);
    return value;
}
inline std::uint32_t effect_tint(std::uint32_t a,std::uint32_t b,float t) noexcept {
    if(a==b || t==0.f)return a;
    if(t==1.f)return b;
    std::uint32_t value{};
    for(unsigned shift=0;shift<32;shift+=8)
        value|=std::uint32_t(std::clamp(std::lround(effect_lerp(float((a>>shift)&255u),float((b>>shift)&255u),t)),0l,255l))<<shift;
    return value;
}

inline EffectInterval effect_interval(const EffectGeometry &geometry,std::int64_t time) {
    const auto latest=geometry.updates ? visual_state::observe_channel(geometry.updates) : nullptr;
    const auto &curve=latest && latest->covers({geometry.time.epoch,time}) ? latest : geometry.curve;
    if(!curve)return {nullptr,1.f};
    const auto leaves=curve->segments.view();
    const auto at=std::lower_bound(leaves.begin(),leaves.end(),time,[](const auto &leaf,std::int64_t t) {
        return leaf->end.time_ns<t;
    });
    const auto &leaf=at==leaves.end() ? leaves.back() : *at;
    return {leaf,visual_state::phase(leaf->begin,leaf->end,time)};
}

inline std::optional<EffectCameraInput> select_effect_camera(const EffectGeometry &geometry,std::int64_t time) {
    if(!geometry.camera)return {};
    auto [segment,phase]=effect_interval(geometry,time);
    EffectCameraInput input;
    if(segment) {
        input.segment=std::move(segment);
        input.before=phase==0.f;
        const auto &a=input.segment->from,&b=input.segment->to;
        if(!same_effect_camera_vertices(a,b)) {
            // A common RTE program can sample both original local keys.
            // Bound the exponent of every nonzero intermediate, including
            // cancellation during point interpolation, before projection.
            const bool interior=phase>0.f && phase<1.f;
            const bool safe_phase=!interior || (phase>=0x1p-25f && 1.f-phase>=0x1p-25f);
            if(a.count==b.count && a.depth==b.depth && safe_phase &&
               effect_gpu_key(a,true) && effect_gpu_key(b,true)) {
                input.paired=true;input.phase=phase;
            } else if(interior)return {};
        }
    }
    const auto &key=input.key(geometry);
    if(!key.camera || !effect_gpu_key(key,input.paired))return {};
    input.camera=key.source_camera;
    if(!visual_state::evaluate_camera(input.camera,*key.camera,time) ||
       input.camera.identity!=key.source_camera.identity || input.camera.generation!=key.source_camera.generation)return {};
    if(input.camera.view==key.source_camera.view && input.camera.projection==key.source_camera.projection)return {};
    auto *sampler=visual_state::active_scene_sampler;
    if(sampler) {
        sampler->effect_projectors.select(input.camera);
        input.projector=sampler->effect_projectors.project(key.model);
    } else {
        const auto camera=scene_camera::multiply(input.camera.projection,input.camera.view);
        input.projector=scene_camera::multiply(camera,key.model);
    }
    return input;
}

inline EffectSample sample_effect(const EffectGeometry &geometry,std::int64_t time,bool authored=false,
                                 std::optional<scene_source::Camera> *observed_camera=nullptr,
                                 EffectInterval *interval=nullptr) {
    if(observed_camera)observed_camera->reset();
    if(interval)*interval={};
    if(authored) {
        if(observed_camera && geometry.camera)*observed_camera=geometry.source_camera;
        return {geometry.endpoint,geometry.count};
    }
    const auto [selected_segment,phase]=effect_interval(geometry,time);
    const EffectKey *a=&geometry,*b=&geometry;
    if(selected_segment) {
        a=&selected_segment->from;
        b=&selected_segment->to;
        if(interval)*interval={selected_segment,phase};
    }
    const auto &endpoint=phase==0 ? *a : *b;
    EffectSample result{endpoint.endpoint,endpoint.count};
    const auto hold=[&] {
        if(observed_camera && endpoint.camera)*observed_camera=endpoint.source_camera;
        return EffectSample{endpoint.endpoint,endpoint.count};
    };
    auto projector=endpoint.projector;
    std::optional<visual_state::EffectProjectors> local_projectors;
    visual_state::EffectProjectors *projectors=nullptr;
    if(endpoint.camera) {
        auto camera=endpoint.source_camera;
        if(!visual_state::evaluate_camera(camera,*endpoint.camera,time) ||
           camera.identity!=endpoint.source_camera.identity || camera.generation!=endpoint.source_camera.generation)
            camera=endpoint.source_camera;
        if(observed_camera)*observed_camera=camera;
        if(camera.view!=endpoint.source_camera.view || camera.projection!=endpoint.source_camera.projection) {
            projectors=visual_state::active_scene_sampler ? &visual_state::active_scene_sampler->effect_projectors :
                &local_projectors.emplace();
            projectors->select(camera);
        }
    }
    // Per-point transforms have their own model matrices: do not compute the
    // unused common model product before replacing it in the loop.
    if(projectors && !endpoint.transforms)projector=projectors->project(endpoint.model);
    const bool interior=phase>0 && phase<1;
    const bool reproject=projectors || (interior && a->positions!=b->positions);
    if(!reproject) {
        if(!interior)return result;
        // Even a stationary effect can scroll its texture or fade. Continue
        // below only for attributes that actually changed, retaining exact
        // authored position/depth and their original perspective division.
        if(a->texture_coordinates==b->texture_coordinates && a->endpoint==b->endpoint)return result;
    }
    const auto fixed4=endpoint.depth==EffectKey::Depth::fixed4_24;
    auto *sampler=visual_state::active_scene_sampler;
    const EffectProjectionProgram *program=nullptr;
    // The interior uses b's actual projector. A moving sampled camera has
    // another projector and must not consume the fixed interval program.
    // Build on the render owner, never on every EE publication.
    if(reproject && interior && !projectors && selected_segment && sampler) {
        const auto lattice=phase*65536.f;
        const bool phase_requested=std::trunc(lattice)==lattice;
        program=sampler->effect_program(selected_segment,phase_requested,
            [&](EffectProjectionProgram &prepared,bool rows,bool coefficients) {
                for(unsigned i=0;i<result.count;++i) {
                    const auto &m=endpoint.transforms ? endpoint.transforms->projectors[i] : endpoint.projector;
                    if(rows)prepared.prepare(i,m,a->positions[i],b->positions[i],fixed4,coefficients);
                    else if(coefficients)prepared.prepare_phase(i,m,a->positions[i],b->positions[i]);
                }
            });
    }
    std::optional<unsigned> common_projection;
    for(unsigned i=0;i<result.count;++i) {
        auto &out=result.vertices[i];
        EffectProjectedPoint projected{};
        if(reproject) {
            if(endpoint.transforms)projector=projectors ? projectors->project(endpoint.transforms->models[i]) :
                endpoint.transforms->projectors[i];
            const auto coefficient=program ? program->at_phase(i,phase,fixed4) : std::nullopt;
            if(coefficient) {
                // No position lerp or projector multiplication is required
                // for this certified phase of the immutable source interval.
                projected=*coefficient;++sampler->effect_coefficient_points;
            } else {
                const auto point=interior ? effect_mix(a->positions[i],b->positions[i],phase) : endpoint.positions[i];
                if(program && program->prepared(i)) {
                    projected=program->project(i,point,fixed4);++sampler->effect_prepared_points;
                } else if(sampler) {
                    auto &cache=sampler->effect_points;
                    if(endpoint.transforms)projected=cache.project(projector,point,fixed4);
                    else {
                        if(!common_projection)common_projection=cache.select(projector);
                        projected=cache.project(*common_projection,projector,point,fixed4);
                    }
                } else projected=quantize_effect_clip(effect_clip(projector,point),fixed4);
            }
            if(!projected.valid)return hold();
            out.x=projected.x;out.y=projected.y;
            auto depth=projected.z;
            if(fixed4)depth>>=4;
            out.z=endpoint.depth==EffectKey::Depth::integer ? depth : depth&0xffffffu;
        }
        if(interior) {
            const auto &before=a->endpoint[i],&after=b->endpoint[i];
            out.rgba=effect_tint(before.rgba,after.rgba,phase);
            out.fog=std::uint8_t(std::lround(effect_lerp(float(before.fog),float(after.fog),phase)));
            out.u=std::uint32_t(std::lround(effect_lerp(float(before.u),float(after.u),phase)));
            out.v=std::uint32_t(std::lround(effect_lerp(float(before.v),float(after.v),phase)));
            out.s=effect_lerp(before.s,after.s,phase);out.t=effect_lerp(before.t,after.t,phase);out.q=effect_lerp(before.q,after.q,phase);
        }
        if(reproject && endpoint.texture==EffectKey::Texture::integer_w) {
            const auto w=std::trunc(double(projected.w));
            if(w<=0 || w>INT32_MAX)return hold();
            const auto uv=interior ? visual_state::mix(a->texture_coordinates[i],b->texture_coordinates[i],phase) : endpoint.texture_coordinates[i];
            out.s=float(uv[0]/w);out.t=float(uv[1]/w);out.q=float(uv[2]/w);
        }
    }
    return result;
}

// A single display output pins the effect observation alongside its World
// and camera observations. Keep exact source queries out of this memo.
inline EffectCameraSample sample_effect_for_output(const std::shared_ptr<const EffectGeometry> &geometry,
                                                   std::int64_t time,bool authored=false) {
    const auto build=[&] {
        EffectCameraSample sample;
        sample.geometry=sample_effect(*geometry,time,authored,&sample.camera,&sample.interval);
        return sample;
    };
    if(!authored && visual_state::active_scene_sampler)
        return visual_state::active_scene_sampler->effect(geometry,time,build,authored);
    return build();
}

} // namespace ps2::screen_source
