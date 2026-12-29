#pragma once
#include "at1_source_witness.hpp"

#include "at1_projected_source.hpp"
#include "at1_strip_math.hpp"
#include "at1_effect_geometry.hpp"
#include "at1_field_camera.hpp"
#include <map>

namespace ps2::animated_strip_source {
// Animation and event order remain in the source author. Native value kernels
// own geometry, projection and clipping. The EE frame retains the projector
// and source points across callbacks, preemption and RAM checkpoints.
inline constexpr unsigned frame_bytes=928,vertices_at=352,vertex_words=10;
inline constexpr unsigned depth_at=472,emit_at=476,count_at=480;
inline constexpr unsigned projector_at=512,positions_at=576;
inline constexpr unsigned model_at=624,parent_at=688,view_at=752,projection_at=816;
inline void authenticate();

inline std::uint64_t point_owner(unsigned object) {return (std::uint64_t(0x16a658u)<<32)|object;}
struct RetainedPoint {
    scene_source::Vector position{};
    scene_source::Matrix view{},projection{};
    screen_source::Vertex endpoint{};
    scene_source::VisualTime time{};
    std::uint64_t lifetime{},frame{};
    unsigned object{},side{};
};
struct PublicationCache {
    struct Identity {std::array<std::uint64_t,6> points{};std::uint64_t lifetime{};};
    // The guest owns the exact vertex history. Host generations are only
    // evidence for interpolation and must never enter a RAM checkpoint.
    struct Point {unsigned stack{},object{},side{};std::uint64_t lifetime{};};
    std::array<Point,2> previous{};
    std::map<unsigned,RetainedPoint> points;
    std::map<std::uint64_t,Identity> triangles;
    std::uint64_t epoch{},world{},ram{};
};
inline PublicationCache &publication_cache() {
    static PublicationCache cache;
    const auto world=scene_source::world_epoch.load(std::memory_order_relaxed);
    if(cache.epoch!=scene_source::visual_epoch || cache.world!=world || cache.ram!=source_memory_revision::ram_generation) {
        cache={};cache.epoch=scene_source::visual_epoch;cache.world=world;cache.ram=source_memory_revision::ram_generation;
    }
    return cache;
}
inline void retire(unsigned object) {
    authenticate();
    screen_source::effect_lifetime::retire(point_owner(object));
    auto &cache=publication_cache();cache.points.erase(object+32);cache.points.erase(object+80);
    for(auto &point:cache.previous)if(point.object==object)point={};
}
inline void born(unsigned object) {
    retire(object);screen_source::effect_lifetime::begin(point_owner(object));
}
inline std::uint64_t triangle_lifetime(std::uint64_t owner,const std::array<std::uint64_t,6> &points) {
    auto &entry=publication_cache().triangles[owner];
    if(!entry.lifetime || entry.points!=points) {
        entry.points=points;entry.lifetime=screen_source::effect_lifetime::begin(owner);
    }
    return entry.lifetime;
}
inline void authenticate() {
    if (!source_witness::matches(source_witness::Proof::animated_strip))
        throw std::runtime_error("Animated source strip changed");
}
inline unsigned address(unsigned at,unsigned bytes) {
    at=ram_address::offset(at);
    if(!at || (at&3u) || bytes>kRamSize || at>kRamSize-bytes)
        throw std::runtime_error("Invalid animated strip source address");
    return at;
}
inline void enter(Cpu &c) {
    authenticate();const auto stack=ram_address::offset(c.r[29].w[0]);
    if(stack<frame_bytes || stack>kRamSize || (stack&15u))
        throw std::runtime_error("Invalid animated strip source stack");
    address(c.r[6].w[0],60988);
}
inline bool retained(const Cpu &c) {return ld8(address(c.r[17].w[0],352)+29)!=0;}
inline unsigned frame(const Cpu &c,unsigned offset,unsigned bytes=4) {
    return address(c.r[29].w[0]+offset,bytes);
}
inline unsigned slot(const Cpu &c,unsigned index) {
    return frame(c,vertices_at+index*vertex_words*4,vertex_words*4);
}
inline void begin(Cpu &c) {
    st32(frame(c,count_at),0);publication_cache().previous={};
}
inline void texture_coordinates(Cpu &c) {
    if(retained(c)) {st128(c.r[22].w[0]&~15u,c.r[8]);return;}
    const auto at=slot(c,2);
    st32(at+24,c.r[8].w[0]);st32(at+28,c.r[8].w[1]);st32(at+32,c.r[8].w[2]);
    st32(at+16,0);st32(at+20,0);st32(at+36,0);
}
inline void texture_s(Cpu &c) {
    st32(retained(c)?address(c.r[22].w[0],4):slot(c,2)+24,c.f[0]);
}
// The source rotation helper approximates sine with its authored polynomial
// and obtains the other component by sqrt(1-s*s). Keep that evaluation and
// EE angle arithmetic; host sin/cos would change clipped/sorted endpoints.
inline effect_math::Mat rotation(Cpu &c,unsigned axis) {
    c.f[0]=0;fpu_compare(c,fp::key(c.f[12])<fp::key(c.f[0]));
    const bool negative=c.fcr31&kFpuCondition;
    c.f[0]=0x3fc90fdbu;
    c.f[12]=negative ? fp::ee::add(c.fcr31,c.f[0],c.f[12]) : fp::ee::sub(c.fcr31,c.f[0],c.f[12]);
    const auto angle=c.f[12],square=fp::mul(angle,angle);
    auto terms=effect_math::scale(strip_math::vector(0x8c8940u),angle);
    terms=effect_math::scale(terms,square);
    for(unsigned i=0;i<3;++i)terms[i]=fp::mul(terms[i],square);
    auto cosine=fp::add(fp::add(0,angle),terms[3]);
    for(unsigned i=0;i<2;++i)terms[i]=fp::mul(terms[i],square);
    cosine=fp::add(cosine,terms[2]);
    terms[0]=fp::mul(terms[0],square);
    cosine=fp::add(fp::add(cosine,terms[1]),terms[0]);
    cosine=fp::add(0,cosine);
    auto sine=fp::add(0,fp::sqrt(fp::sub(fp::kOne,fp::mul(cosine,cosine))));
    sine=negative ? fp::sub(0,sine) : fp::add(0,sine);
    effect_math::Mat result{};
    for(unsigned i=0;i<4;++i)result[i][i]=fp::kOne;
    const auto a=(axis+1)%3,b=(axis+2)%3;
    result[a][a]=cosine;result[a][b]=sine;
    result[b][a]=fp::sub(0,sine);result[b][b]=cosine;
    return result;
}
inline void rotate(Cpu &c,unsigned axis) {
    const auto destination=c.r[4].w[0],source=c.r[5].w[0];
    strip_math::store(destination,effect_math::multiply(rotation(c,axis),strip_math::matrix(source)));
    set32(c.r[4],destination+64);set32(c.r[5],source+64);set32(c.r[7],0);
    c.budget-=axis==2?96:97;
}
inline void identity(Cpu &c) {strip_math::identity(c.r[4].w[0]);c.budget-=10;}
inline void rotate_xyz(Cpu &c) {
    const auto destination=c.r[4].w[0],source=c.r[5].w[0],angles=c.r[6].w[0];
    // Match the source's Z, X, Y order, including tests of zero angles.
    c.budget-=22;
    for(unsigned axis:{2u,0u,1u}) {
        c.f[12]=ld32(angles+4*axis);c.f[0]=0;
        fpu_compare(c,fp::key(c.f[12])==fp::key(c.f[0]));
        if(c.fcr31&kFpuCondition)continue;
        c.budget-=axis==2?2:axis==0?5:4;
        set32(c.r[4],destination);set32(c.r[5],axis==2?source:destination);
        rotate(c,axis);
    }
}
inline void bind_camera(Cpu &c) {
    const auto parent=strip_math::matrix(c.r[4].w[0]);
    const auto view=strip_math::matrix(0xc268b0u),projection=strip_math::matrix(0xc26870u);
    strip_math::store(frame(c,parent_at,64),parent);
    strip_math::store(frame(c,view_at,64),view);strip_math::store(frame(c,projection_at,64),projection);
    strip_math::store(0xc26930u,effect_math::multiply(projection,effect_math::multiply(view,parent)));
    c.budget-=64;
}
inline void capture_projection(Cpu &c,unsigned left,unsigned right) {
    strip_math::store(frame(c,projector_at,64),effect_math::multiply(strip_math::matrix(left),strip_math::matrix(right)));
    auto model=strip_math::matrix(frame(c,parent_at,64));
    if(!ld32(c.r[30].w[0]+428))model=effect_math::multiply(model,strip_math::matrix(c.r[17].w[0]+256));
    strip_math::store(frame(c,model_at,64),effect_math::multiply(model,strip_math::matrix(right)));
}
inline void color(Cpu &c,unsigned source) {
    const auto value=strip_math::vector(source);
    effect_math::Vec converted;
    unsigned rgba{};
    for(unsigned i=0;i<4;++i) {
        converted[i]=fp::to_fixed(value[i],0);
        rgba|=(converted[i]&255u)<<(8*i);
    }
    if(retained(c))strip_math::store(c.r[22].w[0]+16,converted);
    else st32(slot(c,2)+12,rgba);
}
inline unsigned projected(Cpu &c,unsigned source) {
    const auto point=strip_math::vector(source);
    const auto value=effect_math::project(strip_math::matrix(frame(c,projector_at,64)),point);
    auto converted=value.integer;
    converted[2]=fp::to_fixed(value.divided[2],4);
    // The global view/projection pair is common to the authored strip. Keep
    // the model transform in the world point so both local motion and object
    // placement can be sampled between ticks without interpolating matrices.
    strip_math::store(frame(c,positions_at+32,16),effect_math::transform(strip_math::matrix(frame(c,model_at,64)),point));
    if(retained(c))strip_math::store(c.r[22].w[0]+32,converted);
    else {
        const auto at=slot(c,2);
        st32(at,converted[0]&65535u);st32(at+4,converted[1]&65535u);
        st32(at+8,(converted[2]>>4)&0xffffffu);st32(frame(c,depth_at),converted[3]);
    }
    // The source tests sticky zero/sign after: perspective xyz, x/y/w-1,
    // and 4096-x/y. Evaluate precisely those numerical results; no MAC/status
    // register or unrelated vector lane participates in clipping.
    unsigned flags{};
    const auto include=[&](unsigned v) {
        if(!(v&0x7f800000u))flags|=0x40u;
        if(v&0x80000000u)flags|=0x80u;
    };
    for(unsigned i=0;i<3;++i)include(value.divided[i]);
    include(fp::sub(value.divided[0],0));include(fp::sub(value.divided[1],0));
    include(fp::sub(value.divided[3],fp::kOne));
    include(fp::sub(0x45800000u,value.divided[0]));include(fp::sub(0x45800000u,value.divided[1]));
    return flags;
}
inline unsigned depth_key(const Cpu &c) {
    return ld32(retained(c)?address(c.r[22].w[0]+44,4):frame(c,depth_at));
}
inline screen_source::Vertex source_vertex(unsigned at) {
    at=address(at,48);screen_source::Vertex out;
    out.s=std::bit_cast<float>(ld32(at));out.t=std::bit_cast<float>(ld32(at+4));out.q=std::bit_cast<float>(ld32(at+8));
    out.rgba=projected_source::color(at+16);out.x=ld32(at+32)&65535u;out.y=ld32(at+36)&65535u;
    out.z=(ld32(at+40)>>4)&0xffffffu;out.fog=std::uint8_t(ld32(at+44)>>4);return out;
}
inline void clipped(Cpu &c,bool value) {
    if(retained(c)) {
        st32(address(c.r[22].w[0]+44,4),value?32768u:0u);
        auto &point=publication_cache().points[c.r[22].w[0]];
        point.position=effect_math::to_float(strip_math::vector(frame(c,positions_at+32,16)));
        point.view=std::bit_cast<scene_source::Matrix>(strip_math::matrix(frame(c,view_at,64)));
        point.projection=std::bit_cast<scene_source::Matrix>(strip_math::matrix(frame(c,projection_at,64)));
        point.endpoint=source_vertex(c.r[22].w[0]);point.object=c.r[17].w[0];point.side=c.r[18].w[0]&1u;
        point.lifetime=screen_source::effect_lifetime::current(point_owner(point.object));
        point.frame=::at1::hud_source::source_frame();
        point.time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
    }
    else st32(frame(c,emit_at),!value);
}
// One authored particle update. Values stay in the native kernel through the
// color clamp and velocity integration, eliminating intermediate vector
// register transport and the unclamped color store/reload.
inline void update(Cpu &c) {
    authenticate();const auto object=address(c.r[4].w[0],368),settings=address(ld32(object+356),80);
    auto color=effect_math::add(strip_math::vector(object+192),strip_math::vector(settings+16));
    c.f[1]=0;c.f[0]=ld32(0xa77fe8u);
    for(auto &lane:color)lane=fp::vu_min(fp::vu_max(lane,0),c.f[0]);
    strip_math::store(object+192,color);
    strip_math::store(object+160,effect_math::add(strip_math::vector(object+160),strip_math::vector(object+176)));
    strip_math::store(object+176,effect_math::add(strip_math::vector(object+176),strip_math::vector(settings+48)));
    auto angle=std::uint16_t(ld16(object+332)+ld16(settings+4));
    c.budget-=41;
    if(std::int16_t(angle)<0){angle=std::uint16_t(angle+3600);c.budget-=2;}
    c.budget-=4;
    if(std::int16_t(angle)>=3600){angle=std::uint16_t(angle-3600);c.budget-=3;}
    st16(object+332,angle);
    c.f[0]=ld32(settings+76);strip_math::scale3(object+240,object+240,c.f[0]);
    strip_math::add3(object+128,object+128,object+240);c.budget-=15;
    if(const auto remaining=ld16(object+26)) {
        st16(object+26,std::uint16_t(remaining-1));c.budget-=6;
        if(remaining==1) {
            address(settings+80,80);st32(object+356,settings+80);st16(object+26,ld16(settings+80));
            strip_math::store(object+176,strip_math::vector(settings+112));
            strip_math::add3(object+240,object+240,settings+144);c.budget-=14;
        }
    }
    c.budget-=2;c.pc=c.r[31].w[0];
}
inline screen_source::Vertex read(const Cpu &c,unsigned index) {
    std::array<std::uint32_t,vertex_words> words;
    std::memcpy(words.data(),ram_access_range(slot(c,index),sizeof(words)),sizeof(words));
    return {words[0],words[1],words[2],words[3],words[4],words[5],std::bit_cast<float>(words[6]),
        std::bit_cast<float>(words[7]),std::bit_cast<float>(words[8]),std::uint8_t(words[9])};
}
inline screen_source::Draw make(unsigned index) {
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::triangles;draw.count=3;
    draw.smooth=draw.textured=draw.blend=true;draw.fixed_uv=false;
    draw.frame=::at1::hud_source::source_frame();screen_source::bind_texture(draw,index);return draw;
}
inline void publish(Cpu &c,const screen_source::Draw &draw) {
    authenticate();
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    if(!consume || !consume(c,draw))throw std::runtime_error("Animated source strip was not accepted");
}
inline void geometry(screen_source::Draw &draw,screen_source::EffectGeometry value,
                     const scene_source::Matrix &view,const scene_source::Matrix &projection,
                     const std::array<std::uint64_t,6> &points) {
    // Every triangle in this authored pass uses the same explicit P/V pair.
    // Cache only this pure numerical product, including signed-zero bits;
    // camera provenance and each particle's lifetime are still bound below.
    struct Product {scene_source::Matrix view{},projection{},combined{};bool ready{};};
    static Product product;
    if(!product.ready || std::memcmp(product.view.data(),view.data(),sizeof view) ||
       std::memcmp(product.projection.data(),projection.data(),sizeof projection)) {
        product={view,projection,std::bit_cast<scene_source::Matrix>(effect_math::multiply(
            std::bit_cast<effect_math::Mat>(projection),std::bit_cast<effect_math::Mat>(view))),true};
    }
    value.projector=product.combined;
    // Borrow only the explicitly owned global camera ABI used by 12CB38.
    // Unmatched draw matrices keep their exact endpoint without replacing an
    // authoritative pose. Equal matrices from another context are not proof.
    if(const auto *camera=field_camera::borrow_matrices(scene_camera::model_context,view,projection)) {
        value.source_camera=*camera;value.camera=field_camera::visual_snapshot(*camera);
    }
    value.lifetime=triangle_lifetime(value.owner,points);
    value.depth=screen_source::EffectKey::Depth::fixed4_24;
    screen_source::publish_effect_geometry(draw,std::move(value));
}
inline void complete(Cpu &c) {
    const auto count=ld32(frame(c,count_at));
    auto &previous=publication_cache().previous;
    const PublicationCache::Point current{c.r[29].w[0],c.r[17].w[0],c.r[18].w[0]&1u,
        screen_source::effect_lifetime::current(point_owner(c.r[17].w[0]))};
    const std::array ids{previous[0],previous[1],current};
    previous={previous[1],current};
    if(count>=2 && ld32(frame(c,emit_at))) {
        auto draw=make(ld32(frame(c,252)));
        const std::array indices{count&1u,(count&1u)^1u,2u};
        screen_source::EffectGeometry value;std::array<std::uint64_t,6> points{};
        for(unsigned i=0;i<3;++i) {
            draw.vertices[i]=read(c,indices[i]);
            value.positions[i]=effect_math::to_float(strip_math::vector(frame(c,positions_at+16*indices[i],16)));
            const auto &id=ids[indices[i]];
            points[2*i]=id.lifetime;points[2*i+1]=(std::uint64_t(id.object)<<1)|id.side;
        }
        value.owner=(std::uint64_t(0x169470u+(c.r[18].w[0]&1u))<<32)|c.r[17].w[0];
        value.part=c.r[18].w[0]&1u;
        value.time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
        // After a restore, stack switch or particle retirement, publish exact
        // triangles until both preceding points belong to this strip again.
        if(ids[0].stack==current.stack && ids[1].stack==current.stack)
            geometry(draw,std::move(value),std::bit_cast<scene_source::Matrix>(strip_math::matrix(frame(c,view_at,64))),
                std::bit_cast<scene_source::Matrix>(strip_math::matrix(frame(c,projection_at,64))),points);
        publish(c,draw);
    }
    constexpr auto bytes=vertex_words*4;
    const auto history=frame(c,vertices_at,3*bytes);
    if(count)move_ram(history,history+bytes,2*bytes);
    else move_ram(history+bytes,history+2*bytes,bytes);
    const auto start=frame(c,positions_at,48);
    if(count)move_ram(start,start+16,32);else move_ram(start+16,start+32,16);
    st32(frame(c,count_at),count+1);
}
// The deferred source keeps two completed vertices per object for its real
// depth sort. 12F450 invokes this owner in that order; these records have no
// output header, capacity or cursor and remain necessary game geometry.
inline void retained_geometry(screen_source::Draw &draw,const std::array<unsigned,3> &records,unsigned first,unsigned side) {
    const auto &cache=publication_cache();std::array<const RetainedPoint*,3> source{};
    screen_source::EffectGeometry value;std::array<std::uint64_t,6> points{};
    for(unsigned i=0;i<3;++i) {
        const auto at=cache.points.find(records[i]);if(at==cache.points.end())return;
        const auto &point=at->second;
        if(point.frame!=draw.frame || point.endpoint!=draw.vertices[i] ||
           point.lifetime!=screen_source::effect_lifetime::current(point_owner(point.object)))return;
        if(i && (point.view!=source[0]->view || point.projection!=source[0]->projection))return;
        source[i]=&point;value.positions[i]=point.position;value.time=point.time;
        points[2*i]=point.lifetime;points[2*i+1]=(std::uint64_t(point.object)<<1)|point.side;
    }
    value.owner=(std::uint64_t(0x16bd04u+side)<<32)|first;value.part=side;
    geometry(draw,std::move(value),source[0]->view,source[0]->projection,points);
}
inline void retained_strip(Cpu &c) {
    authenticate();const auto first=address(c.r[16].w[0],128),next=address(ld32(first+16),128);
    const std::array<unsigned,4> records{first+32,first+80,next+32,next+80};
    const bool first_triangle=!(ld32(records[2]+44)&32768u);
    const bool second_triangle=!(ld32(records[3]+44)&32768u);
    if(!first_triangle && !second_triangle)return;
    auto draw=make(c.r[18].w[0]);
    const auto left=source_vertex(records[1]),right=source_vertex(records[2]);
    if(first_triangle) {
        draw.vertices[0]=source_vertex(records[0]);draw.vertices[1]=left;draw.vertices[2]=right;
        retained_geometry(draw,{records[0],records[1],records[2]},first,0);
        publish(c,draw);
    }
    if(second_triangle) {
        draw.vertices[0]=right;draw.vertices[1]=left;draw.vertices[2]=source_vertex(records[3]);
        draw.effect_geometry.reset();retained_geometry(draw,{records[2],records[1],records[3]},first,1);
        publish(c,draw);
    }
}
[[noreturn]] inline void retired_continuation() {
    throw std::runtime_error("Retired animated strip output continuation");
}
} // namespace ps2::animated_strip_source
