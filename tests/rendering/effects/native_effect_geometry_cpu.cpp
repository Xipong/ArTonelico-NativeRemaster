#include "at1_effect_geometry.hpp"
#include <cassert>
#include <iostream>

using namespace ps2;
using namespace ps2::screen_source;
using scene_source::Matrix;
using scene_source::Vector;
constexpr Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};

static Draw shape(std::uint64_t frame,float x,float z=1) {
    Draw draw;draw.frame=frame;draw.count=3;draw.topology=scene_source::WorldTopology::triangles;
    for(unsigned i=0;i<3;++i) {
        draw.vertices[i].x=unsigned(16*(x+i)/z);draw.vertices[i].y=unsigned(16*(8+i)/z);
        draw.vertices[i].z=400;draw.vertices[i].rgba=0x80808080u;
    }
    return draw;
}
static EffectGeometry key(std::uint64_t owner,std::uint64_t lifetime,std::int64_t time,float x,float w=1) {
    EffectGeometry value;value.owner=owner;value.lifetime=lifetime;value.time={1,time};
    value.projector=identity;
    for(unsigned i=0;i<3;++i)value.positions[i]={x+i,8.f+i,400.f*w,w};
    return value;
}

static void local_motion_and_lifetime() {
    scene_source::visual_epoch=1;
    constexpr auto tick=scene_source::nominal_tick_ns;
    const auto lifetime=effect_lifetime::begin(17);
    auto first=shape(1,10),last=shape(2,30,2);
    publish_effect_geometry(first,key(17,lifetime,0,10));
    publish_effect_geometry(last,key(17,lifetime,tick,30,2));
    assert(sample_effect(*first.effect_geometry,0).vertices==first.vertices);
    assert(sample_effect(*last.effect_geometry,tick).vertices==last.vertices);
    const auto middle=sample_effect(*first.effect_geometry,tick/2);
    // Interpolate homogeneous geometry before perspective division. A linear
    // blend of endpoint screen X would be 200, instead of this 213.
    assert(middle.vertices[0].x==213 && middle.vertices[0].x!=(160+240)/2);
    for(unsigned step=1;step<8;++step) {
        const auto time=tick*step/8;
        const auto sample=sample_effect(*last.effect_geometry,time);
        const auto t=double(time)/tick;
        assert(std::abs(int(sample.vertices[0].x)-int(16*(10+20*t)/(1+t)))<=1);
    }
    effect_lifetime::retire(17);
    const auto reborn=effect_lifetime::begin(17);
    assert(reborn!=lifetime);
    auto replacement=shape(3,60);
    publish_effect_geometry(replacement,key(17,reborn,2*tick,60));
    assert(sample_effect(*replacement.effect_geometry,3*tick/2).vertices==replacement.vertices);
    assert(sample_effect(*first.effect_geometry,tick/2)==middle);
    auto cut=shape(8,70);
    publish_effect_geometry(cut,key(17,reborn,8*tick,70));
    assert(sample_effect(*cut.effect_geometry,7*tick).vertices==cut.vertices);
    ++scene_source::world_epoch;
    assert(effect_lifetime::current(17)!=reborn);
}

static void retained_effect_holds_latest_key() {
    constexpr auto tick=scene_source::nominal_tick_ns;
    const auto lifetime=effect_lifetime::begin(0xabf);
    auto first=shape(1,10),last=shape(2,30);
    last.vertices[1].rgba=0x20304050;
    publish_effect_geometry(first,key(0xabf,lifetime,0,10));
    publish_effect_geometry(last,key(0xabf,lifetime,tick,30));
    // A delayed source frame can still own the draw after the next key
    // closes. No extrapolation or rewind while waiting for another key.
    for(const auto time:{tick,tick+1,2*tick}) {
        assert(sample_effect(*first.effect_geometry,time).vertices==last.vertices);
        assert(sample_effect(*first.effect_geometry,time,true).vertices==first.vertices);
    }
    auto changed=shape(3,60);changed.antialias=true;
    publish_effect_geometry(changed,key(0xabf,lifetime,2*tick,60));
    assert(sample_effect(*first.effect_geometry,2*tick).vertices==last.vertices);
    assert(sample_effect(*changed.effect_geometry,tick+1).vertices==changed.vertices);

    // Pruning may not wrap and evict a valid key near the clock limit.
    auto penultimate=shape(4,10),final=shape(5,30);
    publish_effect_geometry(penultimate,key(0xabf,lifetime,INT64_MAX-tick,10));
    publish_effect_geometry(final,key(0xabf,lifetime,INT64_MAX,30));
    assert(sample_effect(*penultimate.effect_geometry,INT64_MAX).vertices==final.vertices);
}

static scene_source::Camera camera(std::int64_t time,unsigned sample,float eye_x) {
    scene_source::Camera c;c.identity=11;c.generation=12;c.sample=sample;c.time={1,time};
    c.axes={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0}};
    c.eye={eye_x,0,0,1};c.bias_zoom={0,0,1,0};
    c.view=scene_camera::view_from_pose(c.axes,c.eye,c.bias_zoom);c.projection=identity;
    return c;
}

// Authored projection cuts are not just camera cuts: a camera-bound flash
// must not borrow the next shot's tint, UV or local position before its seal.
static void projection_shot_cut() {
    constexpr auto tick=scene_source::nominal_tick_ns;
    for (bool cut:{true,false}) {
        const auto owner=cut ? 0x713u : 0x714u;
        const auto life=effect_lifetime::begin(owner);
        const auto from=camera(0,1,0);
        auto to=camera(tick,2,0);
        if(cut)to.projection[3][0]=16;
        else to.projection[0][0]=2;
        auto state=std::make_shared<scene_source::VisualWorldState>();
        state->time=to.time;
        state->camera=std::make_shared<const visual_state::CameraCurve>(from,to,false);
        assert(state->camera->last_segment()->continuous()!=cut);
        auto first=shape(1,10),last=shape(2,30);
        auto a=key(owner,life,0,10),b=key(owner,life,tick,30);
        a.camera=b.camera=state;
        a.source_camera=from;b.source_camera=to;
        a.projector=from.projection;b.projector=to.projection;
        for(unsigned i=0;i<last.count;++i) {
            last.vertices[i].x=cut ? (46+i)*16 : (30+i)*32;
            last.vertices[i].rgba=0x80808080u;
            first.vertices[i].rgba=0x40202020u;
        }
        publish_effect_geometry(first,a);
        publish_effect_geometry(last,b);
        assert(sample_effect(*first.effect_geometry,0,true).vertices==first.vertices);
        assert(sample_effect(*last.effect_geometry,tick,true).vertices==last.vertices);
        assert(sample_effect(*last.effect_geometry,tick).vertices==last.vertices);
        const auto penultimate=sample_effect(*first.effect_geometry,tick-1);
        visual_state::SceneSampler sampler;
        visual_state::SceneSampleScope scope(&sampler,false,{}, {},tick/2);
        const auto middle=sample_effect_for_output(first.effect_geometry,tick/2);
        if(cut) {
            if(middle.geometry.vertices!=first.vertices)
                std::cerr << "old shot x16=" << first.vertices[0].x << ", midpoint="
                          << middle.geometry.vertices[0].x << ", tint=0x" << std::hex
                          << middle.geometry.vertices[0].rgba << std::dec << '\n';
            assert(middle.geometry.vertices==first.vertices && penultimate.vertices==first.vertices);
            assert(!middle.interval.segment && !select_effect_camera(*first.effect_geometry,tick/2));
        } else {
            // Authored diagonal zoom is allowed to interpolate together
            // with local positions and opacity, on both sampled paths.
            assert(std::abs(int(middle.geometry.vertices[0].x)-480)<=1);
            assert(middle.geometry.vertices[0].rgba==0x60505050u);
            const auto shader=select_effect_camera(*first.effect_geometry,tick/2);
            assert(shader && shader->paired && shader->phase>0 && shader->phase<1);
        }
    }
}

static void camera_and_vertex_models() {
    const auto a=camera(0,1,0),b=camera(1000,2,10);
    auto curve=std::make_shared<const visual_state::CameraCurve>(a,b,false);
    auto state=std::make_shared<scene_source::VisualWorldState>();state->time=b.time;state->camera=curve;
    auto draw=shape(1,20);
    auto value=key(0,0,0,20);value.camera=state;value.source_camera=a;
    auto transforms=std::make_shared<EffectTransforms>();
    for(unsigned i=0;i<3;++i) {
        transforms->models[i]=identity;transforms->models[i][3][0]=float(i*2);
        transforms->projectors[i]=transforms->models[i];
        draw.vertices[i].x+=32*i;
    }
    value.transforms=transforms;
    publish_effect_geometry(draw,value);
    assert(sample_effect(*draw.effect_geometry,0).vertices==draw.vertices);
    const auto middle=sample_effect(*draw.effect_geometry,500);
    for(unsigned i=0;i<3;++i)assert(middle.vertices[i].x==16*(15+3*i));
    // Endpoint and original source recording must stay independent of the
    // latest camera curve that the presenter can already observe.
    assert(sample_effect(*draw.effect_geometry,500,true).vertices==draw.vertices);
    auto detached=value;detached.camera.reset();
    auto fixed=draw;publish_effect_geometry(fixed,detached);
    assert(sample_effect(*fixed.effect_geometry,500).vertices==draw.vertices);
}

static void stq_and_depth() {
    auto draw=shape(1,20);auto value=key(0,0,0,20);
    const auto a=camera(0,1,0),b=camera(1000,2,5);
    auto state=std::make_shared<scene_source::VisualWorldState>();state->time=b.time;
    state->camera=std::make_shared<const visual_state::CameraCurve>(a,b,false);
    value.camera=state;value.source_camera=a;value.texture=EffectKey::Texture::integer_w;
    for(unsigned i=0;i<3;++i) {value.positions[i][3]=2.75f;value.texture_coordinates[i]={3,5,7,0};}
    publish_effect_geometry(draw,value);
    const auto sample=sample_effect(*draw.effect_geometry,500);
    assert(sample.vertices[0].s==1.5f && sample.vertices[0].t==2.5f && sample.vertices[0].q==3.5f);
    // Degenerate camera-space inputs hold the exact original primitive.
    value.positions[0][3]=0;publish_effect_geometry(draw,value);
    assert(sample_effect(*draw.effect_geometry,500).vertices==draw.vertices);
}

static void stationary_attributes_preserve_source_geometry() {
    constexpr auto tick=scene_source::nominal_tick_ns;
    for(unsigned mode=0;mode<2;++mode) {
        const auto owner=41+mode;
        const auto lifetime=effect_lifetime::begin(owner);
        auto first=shape(1,20),last=shape(2,20);
        auto before=key(owner,lifetime,0,20),after=key(owner,lifetime,tick,20);
        before.texture=after.texture=mode ? EffectKey::Texture::integer_w : EffectKey::Texture::literal;
        for(unsigned i=0;i<3;++i) {
            // The authored VU endpoint is the rounding oracle. Give it values
            // different from a fresh host projection, including its STQ.
            auto &a=first.vertices[i],&b=last.vertices[i];
            ++a.x;++a.y;++a.z;b=a;
            a.rgba=0x20202020u;b.rgba=0x60606060u;a.fog=20;b.fog=60;
            a.u=20;b.u=60;a.v=40;b.v=80;
            a.s=1.25f;b.s=2.25f;a.t=2.5f;b.t=4.5f;a.q=.5f;b.q=1.5f;
            before.texture_coordinates[i]={3,5,7,0};after.texture_coordinates[i]={5,9,11,0};
        }
        publish_effect_geometry(first,before);publish_effect_geometry(last,after);
        assert(sample_effect(*last.effect_geometry,0).vertices==first.vertices);
        assert(sample_effect(*last.effect_geometry,tick).vertices==last.vertices);
        const auto middle=sample_effect(*last.effect_geometry,tick/2);
        for(unsigned i=0;i<3;++i) {
            const auto &v=middle.vertices[i],&source=first.vertices[i];
            assert(v.x==source.x && v.y==source.y && v.z==source.z);
            assert(v.rgba==0x40404040u && v.fog==40 && v.u==40 && v.v==60);
            assert(v.s==1.75f && v.t==3.5f && v.q==1.f);
        }
    }
}

static void output_sample_tracks_publication() {
    constexpr auto tick=scene_source::nominal_tick_ns;
    const auto lifetime=effect_lifetime::begin(0xabc);
    auto first=shape(1,10),last=shape(2,30);
    publish_effect_geometry(first,key(0xabc,lifetime,0,10));
    visual_state::SceneSampler sampler;
    {
        visual_state::SceneSampleScope scope(&sampler,false,{}, {},tick/2);
        const auto initial=sample_effect_for_output(first.effect_geometry,tick/2);
        publish_effect_geometry(last,key(0xabc,lifetime,tick,30));
        const auto repeated=sample_effect_for_output(first.effect_geometry,tick/2);
        assert(initial.geometry==repeated.geometry);
        assert(initial.geometry.vertices==first.vertices);
        assert(sample_effect_for_output(first.effect_geometry,tick/2,true).geometry.vertices==first.vertices);
    }
    {
        visual_state::SceneSampleScope scope(&sampler,false,{}, {},tick/2);
        const auto middle=sample_effect_for_output(first.effect_geometry,tick/2);
        assert(middle.geometry.vertices[0].x==320);
        assert(middle.geometry==sample_effect(*first.effect_geometry,tick/2));
        assert(sample_effect_for_output(first.effect_geometry,tick/2,true).geometry.vertices==first.vertices);
    }
}

static void initial_interval_retains_closing_pair() {
    constexpr auto tick=scene_source::nominal_tick_ns;
    const auto lifetime=effect_lifetime::begin(0xabd);
    auto first=shape(1,10),last=shape(2,30);
    ++first.vertices[0].x;first.vertices[0].s=-0.f;
    last.vertices[0].rgba=0x20202020u;
    publish_effect_geometry(first,key(0xabd,lifetime,0,10));
    EffectInterval interval;
    const EffectSample exact_first{first.vertices,first.count},exact_last{last.vertices,last.count};
    assert(same_effect_upload(sample_effect(*first.effect_geometry,0,false,nullptr,&interval),exact_first));
    assert(!interval.segment && !first.effect_geometry->curve && !first.effect_geometry->updates->lease());
    publish_effect_geometry(last,key(0xabd,lifetime,tick,30));
    assert(same_effect_upload(sample_effect(*first.effect_geometry,-1,false,nullptr,&interval),exact_first));
    assert(!interval.segment);
    assert(same_effect_upload(sample_effect(*first.effect_geometry,0,false,nullptr,&interval),exact_first));
    const auto pair=interval.segment;
    assert(pair->begin.time_ns==0 && pair->end.time_ns==tick && interval.phase==0.f);
    sample_effect(*first.effect_geometry,tick/2,false,nullptr,&interval);
    assert(interval.segment==pair && interval.phase>0.f && interval.phase<1.f);
    assert(same_effect_upload(sample_effect(*first.effect_geometry,tick,false,nullptr,&interval),exact_last));
    assert(interval.segment==pair && interval.phase==1.f);
    assert(same_effect_upload(sample_effect(*first.effect_geometry,0,true,nullptr,&interval),exact_first));
    assert(!interval.segment);
    auto cut=shape(7,60);
    publish_effect_geometry(cut,key(0xabd,lifetime,2*tick,60));
    assert(same_effect_upload(sample_effect(*first.effect_geometry,0,false,nullptr,&interval),exact_first));
    assert(interval.segment==pair && interval.phase==0.f);
}

static void first_camera_pair_tracks_publication() {
    constexpr auto tick=scene_source::nominal_tick_ns;
    const auto lifetime=effect_lifetime::begin(0xabe);
    auto first=shape(1,10),last=shape(2,30);
    auto before=key(0xabe,lifetime,0,10),after=key(0xabe,lifetime,tick,30);
    auto state=std::make_shared<scene_source::VisualWorldState>();
    const auto observed_first=camera(0,3,1),observed_last=camera(tick,4,2);
    state->time=observed_last.time;
    state->camera=std::make_shared<const visual_state::CameraCurve>(observed_first,observed_last,false);
    before.camera=after.camera=state;
    before.source_camera=camera(0,1,0);after.source_camera=camera(tick,2,0);
    publish_effect_geometry(first,before);
    visual_state::SceneSampler sampler;
    {
        visual_state::SceneSampleScope scope(&sampler,false,{}, {},0);
        const auto initial=select_effect_camera(*first.effect_geometry,0);
        assert(initial && !initial->segment && !initial->paired);
        publish_effect_geometry(last,after);
        // Even a previously empty channel is pinned for this output.
        const auto repeated=select_effect_camera(*first.effect_geometry,0);
        assert(repeated && !repeated->segment && !repeated->paired);
    }
    {
        visual_state::SceneSampleScope scope(&sampler,false,{}, {},0);
        const auto initial=select_effect_camera(*first.effect_geometry,0);
        assert(initial && initial->paired && initial->phase==0.f);
        assert(initial->first(*first.effect_geometry).endpoint==first.vertices);
        assert(initial->last(*first.effect_geometry).endpoint==last.vertices);
        assert(initial->camera.view==observed_first.view);
        assert(sample_effect(*first.effect_geometry,0,true).vertices==first.vertices);
    }
    const auto middle=select_effect_camera(*first.effect_geometry,tick/2);
    const auto end=select_effect_camera(*first.effect_geometry,tick);
    assert(middle && middle->paired && middle->phase>0.f && middle->phase<1.f);
    assert(end && end->paired && end->phase==1.f);
    const auto held=select_effect_camera(*first.effect_geometry,tick+1);
    assert(held && held->key(*first.effect_geometry).endpoint==last.vertices);
    assert(held->camera.view==observed_last.view);
    const auto retained=end->segment;
    auto cut=shape(7,60);after.time.time_ns=2*tick;
    publish_effect_geometry(cut,after);
    assert(!cut.effect_geometry->curve && !cut.effect_geometry->updates->lease());
    assert(select_effect_camera(*first.effect_geometry,tick)->segment==retained);
}

static void shared_projection_matches_original_arithmetic() {
    visual_state::EffectProjectors shared;
    scene_source::Camera camera;
    camera.view=identity;camera.projection=identity;
    camera.view[3][0]=7.5f;camera.projection[0][0]=1.25f;
    std::array<Matrix,6> models;
    for(unsigned i=0;i<models.size();++i) {
        models[i]=identity;models[i][3][1]=float(i)*.25f;
    }
    // Repeat across cache hits, eviction, and a distinct camera. The two
    // multiplications retain the source order; never substitute an identity
    // shortcut or reassociate matrix products.
    for(unsigned camera_index=0;camera_index<3;++camera_index) {
        camera.view[3][0]+=float(camera_index);
        shared.select(camera);
        const auto combined=scene_camera::multiply(camera.projection,camera.view);
        for(unsigned i:{0u,0u,1u,2u,3u,1u,4u,5u,0u,5u}) {
            const auto actual=std::bit_cast<std::array<std::uint32_t,16>>(shared.project(models[i]));
            const auto expected=std::bit_cast<std::array<std::uint32_t,16>>(scene_camera::multiply(combined,models[i]));
            assert(actual==expected);
        }
    }
}

static EffectProjectedPoint original_project(const Matrix &m,const Vector &p,bool fixed4) {
    Vector clip{};
    for(unsigned row=0;row<4;++row) {
        auto sum=m[0][row]*p[0];sum+=m[1][row]*p[1];
        sum+=m[2][row]*p[2];clip[row]=sum+m[3][row]*p[3];
    }
    if(!scene_source::finite(clip) || !(clip[3]>0))return {};
    const auto q=1.0/double(clip[3]);
    const auto x=std::trunc(double(clip[0])*q*16),y=std::trunc(double(clip[1])*q*16);
    const auto z=std::trunc(double(clip[2])*q*(fixed4 ? 16 : 1));
    if(x<0 || x>65535 || y<0 || y>65535 || !std::isfinite(z) || z<INT32_MIN || z>INT32_MAX)return {};
    return {std::uint32_t(x),std::uint32_t(y),std::uint32_t(std::int32_t(z)),clip[3],true};
}

static void prepared_effect_projection() {
    // Includes varying perspective W, invariant rows, cancellation and
    // multiple fixed products before/after a single moving product.
    Matrix m{{{.875f,.125f,-.5f,.03125f},{.5f,2.f,.125f,.0625f},
              {.25f,.125f,1.f,.0078125f},{12.f,9.f,300.f,1.f}}};
    const Vector from{4.f,5.f,8.f,1.f};
    for(unsigned moving=0;moving<4;++moving) {
        auto to=from;to[moving]+=3.125f;
        for(bool fixed4:{false,true}) {
            EffectProjectionProgram plan;plan.prepare(0,m,from,to,fixed4);
            assert(plan.prepared(0));
            for(unsigned j=0;j<=1024;++j) {
                const auto point=visual_state::mix(from,to,float(j)/1024.f);
                assert(plan.project(0,point,fixed4)==original_project(m,point,fixed4));
            }
        }
    }
    EffectProjectionProgram dense;
    dense.prepare(0,m,from,{8.f,9.f,10.f,1.f},false);
    assert(!dense.prepared(0));

    // On the real sampling path, the same immutable interval uses its
    // prepared projector rather than a full four-by-four product.
    const auto lifetime=effect_lifetime::begin(0x456);
    auto first=shape(1,10),last=shape(2,30);
    publish_effect_geometry(first,key(0x456,lifetime,0,10));
    publish_effect_geometry(last,key(0x456,lifetime,1000,30));
    visual_state::SceneSampler sampler;
    for(std::int64_t time:{125,375,500,875}) {
        const auto expected=sample_effect(*first.effect_geometry,time);
        visual_state::SceneSampleScope scope(&sampler,false,{}, {},time);
        const auto result=sample_effect_for_output(first.effect_geometry,time);
        assert(same_effect_upload(expected,result.geometry));
        assert(sampler.effect_prepared_points+sampler.effect_coefficient_points==3 && !sampler.effect_points.computed());
    }
}

static void exact_effect_phase_coefficients() {
    // All four coordinates change and every row is dense. A sparse
    // projection cannot handle this; the significand proof can.
    const Matrix m{{{.875f,.125f,-.5f,.03125f},{.5f,2.f,.125f,.0625f},
                    {.25f,.125f,1.f,.0078125f},{12.f,9.f,300.f,1.f}}};
    const Vector from{4.f,5.f,8.f,1.f},to{8.f,9.f,10.f,2.f};
    EffectPhaseProjection proof;
    assert(proof.prepare(m,from,to) && proof.bits()>=5);
    const auto count=1u<<proof.bits();
    for(unsigned i=0;i<=count;++i) {
        const auto phase=float(i)/float(count);
        for(bool fixed4:{false,true}) {
            const auto value=proof.project(phase,fixed4);
            assert(value && *value==original_project(m,visual_state::mix(from,to,phase),fixed4));
        }
    }
    assert(!proof.project(.5f/float(count),false));
    auto dense=m;dense[0][0]=std::nextafter(1.f,2.f);
    assert(!proof.prepare(dense,from,to));
    EffectProjectionProgram program;program.prepare(0,m,from,to,false);
    assert(!program.prepared(0) && program.at_phase(0,.5f,false));

    // The full output path should select an exact coefficient rather than
    // performing the old four-by-four projection or a sparse row evaluation.
    const auto lifetime=effect_lifetime::begin(0x457);
    auto first=shape(1,10),last=shape(2,30);
    auto a=key(0x457,lifetime,0,10),b=key(0x457,lifetime,1024,30);
    a.projector=b.projector=m;
    for(unsigned i=0;i<3;++i) {
        a.positions[i]=from;b.positions[i]=to;
        a.positions[i][0]+=i;b.positions[i][0]+=i;
    }
    publish_effect_geometry(first,a);publish_effect_geometry(last,b);
    visual_state::SceneSampler sampler;
    // A dense interval may first be observed at an irregular phase.
    // Negative sparse admission must not prevent a later exact phase.
    // Use a nanosecond interval with a non-power-of-two denominator below.
    for(std::int64_t time:{128,256,512,768}) {
        const auto expected=sample_effect(*first.effect_geometry,time);
        visual_state::SceneSampleScope scope(&sampler,false,{}, {},time);
        const auto actual=sample_effect_for_output(first.effect_geometry,time);
        assert(same_effect_upload(expected,actual.geometry));
        assert(sampler.effect_coefficient_points==3 && !sampler.effect_prepared_points &&
            !sampler.effect_points.computed());
    }
    const auto second_life=effect_lifetime::begin(0x458);
    first=shape(1,10);last=shape(2,30);
    a.owner=b.owner=0x458;a.lifetime=b.lifetime=second_life;
    a.time.time_ns=0;b.time.time_ns=1000;
    publish_effect_geometry(first,a);publish_effect_geometry(last,b);
    for(std::int64_t time:{123,500,753}) {
        const auto expected=sample_effect(*first.effect_geometry,time);
        visual_state::SceneSampleScope scope(&sampler,false,{}, {},time);
        const auto actual=sample_effect_for_output(first.effect_geometry,time);
        assert(same_effect_upload(expected,actual.geometry));
        if(time==500)assert(sampler.effect_coefficient_points==3);
        else assert(!sampler.effect_coefficient_points && sampler.effect_points.computed()==3);
    }
}

static void shared_effect_points() {
    EffectPointCache cache;
    auto m=identity;
    const Vector a{10,8,400,1},b{20,8,400,1},c{10,24,400,1},d{20,24,400,1};
    // Adjacent triangles of a strip have distinct author/material identity
    // but their two shared projections must be computed just once.
    for(const auto &p:{a,b,c,b,c,d})
        assert(cache.project(m,p,false)==original_project(m,p,false));
    assert(cache.computed()==4 && cache.reused()==2);
    assert(cache.project(m,b,true)==original_project(m,b,true));
    m[3][0]=.125f;
    assert(cache.project(m,b,false)==original_project(m,b,false));
    assert(cache.computed()==6);
    // Signed-zero/projector bits, varying W, invalid samples and eviction
    // must not authorize another matrix's projected result.
    for(unsigned j=0;j<20;++j) {
        m[3][0]=float(j);
        auto p=b;p[3]=j%3 ? float(j+1) : 0.f;
        assert(cache.project(m,p,j%2)==original_project(m,p,j%2));
    }
}

static void effect_lerp_matches_previous_arithmetic() {
    std::uint32_t random=0xf14a96b3u;
    const auto next=[&] {random^=random<<13;random^=random>>17;random^=random<<5;return random;};
    for(unsigned i=0;i<100000;++i) {
        const auto a=std::ldexp(float(int(next()%65536)-32768),int(next()%40)-20);
        const auto b=std::ldexp(float(int(next()%65536)-32768),int(next()%40)-20);
        const auto t=float(next())/float(UINT32_MAX);
        assert(std::bit_cast<std::uint32_t>(effect_lerp(a,b,t))==
               std::bit_cast<std::uint32_t>(std::lerp(a,b,t)));
        const auto ca=next(),cb=next();
        assert(effect_tint(ca,cb,t)==visual_state::mix_tint(ca,cb,t));
    }
}

static void exact_effect_ratio_codes() {
    // Includes ratios exactly on an integer boundary for which the
    // historical binary64 reciprocal product rounds just below it.
    assert(effect_ratio_code(49.f,49.f,0)==0);
    for(unsigned w=1;w<2048;++w)for(unsigned n:{1u,2u,3u,7u,17u,100u,255u,512u,1023u,65535u})
        for(unsigned shift:{0u,4u}) {
            const auto x=std::ldexp(float(w*n),-int(shift));
            const auto expected=std::uint32_t(std::trunc(double(x)*(1.0/double(w))*(1u<<shift)));
            assert(effect_ratio_code(x,float(w),shift)==expected);
        }
    std::uint32_t random=0x9e3779b9u;
    const auto next=[&] {random^=random<<13;random^=random>>17;random^=random<<5;return random;};
    for(unsigned i=0;i<200000;++i) {
        const auto w=std::ldexp(std::bit_cast<float>(0x3f800000u|(next()&0x7fffffu)),int(next()%61)-30);
        const auto x=std::ldexp(std::bit_cast<float>(0x3f800000u|(next()&0x7fffffu)),int(next()%80)-50+std::ilogb(w));
        for(unsigned shift:{0u,4u}) {
            const auto code=std::trunc(double(x)*(1.0/double(w))*(1u<<shift));
            if(code<=INT32_MAX)assert(effect_ratio_code(x,w,shift)==std::uint32_t(code));
        }
    }
}

int main() {
    local_motion_and_lifetime();retained_effect_holds_latest_key();
    projection_shot_cut();
    camera_and_vertex_models();stq_and_depth();stationary_attributes_preserve_source_geometry();output_sample_tracks_publication();initial_interval_retains_closing_pair();first_camera_pair_tracks_publication();shared_projection_matches_original_arithmetic();prepared_effect_projection();exact_effect_phase_coefficients();shared_effect_points();
    effect_lerp_matches_previous_arithmetic();exact_effect_ratio_codes();
    std::cout<<"PASS native effects: perspective geometry, shared camera, per-vertex models, exact source endpoints and stationary geometry, STQ, lifetime reuse and epoch cuts\n";
}
