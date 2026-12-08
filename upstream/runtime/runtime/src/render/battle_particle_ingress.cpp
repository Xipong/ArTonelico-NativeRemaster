#include "at1_battle_particle_ingress.hpp"
#include "at1_battle_particle_binding.hpp"
#include "at1_field_camera.hpp"
#include "at1_geometry.hpp"
#include "at1_texture_manager.hpp"
#include "at1/effect_trig.hpp"
#include "ps2/system.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace ps2::at1_battle_particle_ingress {
namespace {
namespace binding=at1_battle_particle_binding;
using scene_source::Matrix,scene_source::Vector;
constexpr Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
constexpr std::uint64_t particle_namespace=std::uint64_t{0x505254}<<32;
constexpr std::uint64_t phase_cookie=std::uint64_t{0x5057524c}<<32;
constexpr unsigned camera_address=0xc26870;
struct Lifetime {
    std::uint64_t birth{},source_frame{};
    unsigned pool{},countdown{},age{};
    scene_source::WorldDraw draw;
    std::uint32_t rotation{};
    bool has_rotation{};
    visual_state::ObjectOwner visual;
    std::shared_ptr<scene_source::VisualWorldChannel> updates;
};
struct Lifetimes {
    std::uint64_t epoch{};
    std::unordered_map<unsigned,Lifetime> records;
};
thread_local Lifetimes lifetimes;
struct CameraAttachment { std::uint64_t epoch{};Matrix model{identity},combined{}; };
thread_local CameraAttachment attachment;
struct CameraParameters { std::uint64_t epoch{};Matrix projection{},view{},combined{};bool ordinary{}; };
thread_local CameraParameters camera_parameters;
std::atomic<std::uint64_t> next_birth{1};

void current_lifetimes() {
    const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    if(epoch!=lifetimes.epoch){lifetimes.records.clear();lifetimes.epoch=epoch;attachment={};}
}
void retire(unsigned record) {
    lifetimes.records.erase(record);
    if(const auto release=at1_geometry::world_retire.load(std::memory_order_acquire))release(record,binding::record_bytes);
}
Lifetime &lifetime(const binding::PoolSlot &slot) {
    current_lifetimes();
    auto [it,inserted]=lifetimes.records.try_emplace(slot.record);
    auto &value=it->second;
    if(inserted || value.pool!=slot.pool || value.countdown!=slot.countdown) {
        const auto id=next_birth.fetch_add(1,std::memory_order_relaxed);
        if(!id || id>UINT32_MAX)throw std::runtime_error("Particle instance identity exhausted");
        value={};value.birth=particle_namespace|id;value.pool=slot.pool;value.countdown=slot.countdown;
    }
    return value;
}
template<class T>T read(unsigned address) {
    if(!binding::ram_span(address,sizeof(T)))throw std::runtime_error("Invalid particle source range");
    T result;std::memcpy(&result,ram_access_range(address,sizeof result),sizeof result);return result;
}
Matrix compose(const Matrix &left,const Matrix &right) {
    Matrix out;
    const auto word=[](float value){return std::bit_cast<unsigned>(value);};
    for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row) {
        auto value=fp::mul(word(left[0][row]),word(right[col][0]));
        for(unsigned k=1;k<4;++k)value=fp::add(value,fp::mul(word(left[k][row]),word(right[col][k])));
        out[col][row]=std::bit_cast<float>(value);
    }
    return out;
}
void camera(scene_source::WorldDraw &draw) {
    const auto projection=read<Matrix>(camera_address),view=read<Matrix>(camera_address+64);
    const auto combined=read<Matrix>(camera_address+192);
    if(camera_parameters.epoch!=lifetimes.epoch || camera_parameters.projection!=projection ||
       camera_parameters.view!=view || camera_parameters.combined!=combined) {
        camera_parameters={lifetimes.epoch,projection,view,combined,combined==compose(projection,view)};
    }
    const scene_source::Camera *published{};
    draw.particle.camera_transform=identity;
    if(camera_parameters.ordinary) {
        published=field_camera::find_matrices(view,projection);
        if(!published)published=field_camera::hold_matrices(camera_address,view,projection);
    } else if(attachment.epoch==lifetimes.epoch && combined==attachment.combined) {
        draw.particle.camera_transform=attachment.model;
        published=field_camera::find_matrices(view,projection);
        if(!published)published=field_camera::hold_matrices(camera_address,view,projection);
    } else {
        // A state restored inside an old camera helper has no native source
        // publication yet. Its exact authored combined matrix is still valid;
        // keep that endpoint until a complete camera source is published.
        published=field_camera::hold_matrices(camera_address+192,identity,combined);
    }
    if(!published)throw std::runtime_error("Particle camera source is invalid");
    draw.source.camera=*published;
}
const std::shared_ptr<const scene_source::WorldGeometry> &mesh(bool rectangle) {
    static const auto meshes=[] {
        std::array<std::shared_ptr<const scene_source::WorldGeometry>,2> result;
        for(unsigned rectangle=0;rectangle<2;++rectangle) {
            auto geometry=std::make_shared<scene_source::WorldGeometry>();
            geometry->revision=rectangle+1;geometry->count=rectangle ? 2u : 4u;
            geometry->topology=rectangle ? scene_source::WorldTopology::rectangle : scene_source::WorldTopology::strip;
            for(unsigned i=0;i<geometry->count;++i) {
                const auto corner=rectangle ? i*3 : i;
                auto &v=geometry->vertices[i];v.local={(corner&1)?1.f:-1.f,(corner&2)?1.f:-1.f,0,1};
                v.uv={float(corner&1),float((corner>>1)&1)};v.rgba=0x80808080;
            }
            result[rectangle]=std::move(geometry);
        }
        return result;
    }();
    return meshes[rectangle];
}
void source_pose(Lifetime &life,const binding::PoolSlot &slot) {
    auto &draw=life.draw;
    draw.source.version=scene_source::qmap_version;draw.source.kind=scene_source::actor_strip;
    draw.source.anchor=binding::retained_position(slot.record);
    draw.source.billboard={identity[0],identity[1],identity[2]};
    draw.particle.translation=read<Vector>(slot.pool+32);draw.particle.translation[3]=1;
    const auto model=ld32(slot.record+24);draw.model=model ? read<Matrix>(model) : identity;
    camera(draw);life.source_frame=frame_count();
}
void source_parameters(Lifetime &life,const binding::PoolSlot &slot) {
    auto &draw=life.draw;const auto record=slot.record;
    const auto angle=ld32(record+16);const bool rectangle=!fp::key(angle);
    draw.geometry=mesh(rectangle);draw.source.kind=rectangle ? scene_source::qmap_rectangle : scene_source::actor_strip;
    draw.source.local={};
    draw.resource=(std::uint64_t{0x505254u+unsigned(rectangle)}<<32)|record;
    draw.instance=life.birth;draw.lifetime=lifetimes.epoch;draw.frame=frame_count();
    draw.space=scene_source::WorldSpace::particle;draw.prim=rectangle ? 0x176u : 0x174u;
    draw.particle.extent_rotation[0]=std::bit_cast<float>(ld32(record+112));
    draw.particle.extent_rotation[1]=std::bit_cast<float>(ld32(record+116));
    if(!life.has_rotation || life.rotation!=angle) {
        const auto rotation=::at1::effect_trig::sample(nullptr,std::bit_cast<float>(angle));
        if(!rotation)throw std::runtime_error("Invalid particle rotation source");
        const auto cosine=std::bit_cast<unsigned>(rotation->cos);
        unsigned status{};
        auto sine=fp::sqrt(fp::ee::sub(status,fp::kOne,fp::ee::mul(status,cosine,cosine)));
        if(fp::key(angle)<0)sine^=fp::kSign;
        draw.particle.extent_rotation[2]=rotation->cos;
        draw.particle.extent_rotation[3]=std::bit_cast<float>(sine);
        life.rotation=angle;life.has_rotation=true;
    }
    const auto u0=std::bit_cast<std::int32_t>(ld32(record+96)),v0=std::bit_cast<std::int32_t>(ld32(record+100));
    const auto u1=std::bit_cast<std::int32_t>(ld32(record+104)),v1=std::bit_cast<std::int32_t>(ld32(record+108));
    draw.uv_transform={float(u1-u0)/16.f,float(v1-v0)/16.f,float(u0)/16.f,float(v0)/16.f};
    draw.image_source={std::uint64_t{0xadeae0}+std::uint64_t(ld16(record+8))*320,0,0};
    draw.tint=0;for(unsigned i=0;i<4;++i)draw.tint|=(ld32(record+64+4*i)&255u)<<(8*i);
}
void publish_motion(Lifetime &life) {
    auto &draw=life.draw;
    const scene_source::VisualTime time{scene_source::visual_epoch,
        scene_source::source_time_ns(ps2::now(),kEeClock)};
    // The projector supplies fog later, but all actual particle dynamics are
    // already authored here. They continue to update when draw culling skips
    // the packet writer. The generic fog channel remains independently owned.
    const auto curve=life.visual.publish(draw,time,false,life.source_frame+1,
        visual_state::ObjectCurve::all&~visual_state::ObjectCurve::fog);
    const auto view=field_camera::visual_lease(draw.source.camera);
    if(!draw.visual || draw.visual->object!=curve || draw.visual->camera!=view)
        draw.visual=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
            time,curve,{},view,field_camera::visual_updates(draw.source.camera)});
    if(!life.updates)life.updates=std::make_shared<scene_source::VisualWorldChannel>();
    life.updates->publish(draw.visual);draw.visual_updates=life.updates;
}
Lifetime &prepared(Cpu &c) {
    const auto sp=c.r[29].w[0],record=c.r[17].w[0];
    if(!binding::source_caller(c) || ld64(sp)!=(phase_cookie|record))
        throw std::runtime_error("Particle source continuation lost its owner");
    const auto slot=binding::retained_slot(record);
    if(!slot)throw std::runtime_error("Particle source continuation lost its pool");
    auto &life=lifetime(*slot);
    if(!life.draw.geometry || life.source_frame!=frame_count())source_pose(life,*slot);
    source_parameters(life,*slot);
    life.draw.fog=float((c.r[19].w[0]>>4)&255u);
    if(!life.draw.visual)publish_motion(life); // a checkpoint can resume inside the source writer
    return life;
}
}

void spawn(const Cpu &cpu) {
    current_lifetimes();const auto slot=binding::spawning_slot(cpu);
    if(!slot)throw std::runtime_error("Particle birth source ABI changed");
    retire(slot->record);
    auto &life=lifetime(*slot);
    life.draw.birth_time={scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
    // The previous occupant's retained pose is never a new particle's source.
    st32(slot->record+172,0);
}
void advance(const Cpu &cpu) {
    const auto slot=binding::updating_slot(cpu);
    if(!slot)throw std::runtime_error("Particle update source ABI changed");
    auto &life=lifetime(*slot);life.age=cpu.r[15].w[0];
}
void clear_pool(const Cpu &cpu) {
    current_lifetimes();const auto pool=cpu.r[4].w[0]+binding::pool_offset;
    for(auto it=lifetimes.records.begin();it!=lifetimes.records.end();) {
        if(it->second.pool!=pool){++it;continue;}
        const auto record=it->first;++it;retire(record);
    }
}
void retain_position(const Cpu &cpu) {
    const auto slot=binding::updating_slot(cpu);
    if(!slot)throw std::runtime_error("Particle position source ABI changed");
    // This is a simulation position snapshot, not another corner preparation
    // or screen-space reconstruction. The original sort/cull still follows.
    for(unsigned i=0;i<3;++i)st32(slot->record+160+4*i,ld32(slot->record+32+4*i));
    st32(slot->record+172,slot->pool);
    auto &life=lifetime(*slot);source_pose(life,*slot);source_parameters(life,*slot);
    publish_motion(life);
}
void camera_model(const Cpu &cpu) {
    current_lifetimes();const auto model=read<Matrix>(cpu.r[4].w[0]);
    const auto projection=read<Matrix>(camera_address),view=read<Matrix>(camera_address+64);
    attachment={lifetimes.epoch,model,compose(projection,compose(view,model))};
}
void entry(const Cpu &cpu) {
    const auto stack=cpu.r[29].w[0];
    if(stack<112 || !binding::ram_span(stack-112,112,16))throw std::runtime_error("Particle stack is invalid");
    st64(stack-112,0);
}
void prepare(Cpu &c) {
    if(!binding::source_caller(c))throw std::runtime_error("Particle source caller ABI changed");
    const auto slot=binding::retained_slot(c.r[17].w[0]);
    if(!slot)throw std::runtime_error("Particle has no retained source position");
    auto &life=lifetime(*slot);
    if(!life.draw.geometry || life.source_frame!=frame_count())source_pose(life,*slot);
    source_parameters(life,*slot);life.draw.fog=float((c.r[19].w[0]>>4)&255u);
    if(!life.draw.visual)publish_motion(life);
    if(!scene_source::valid(life.draw))throw std::runtime_error("Invalid persistent particle source");
    st64(c.r[29].w[0],phase_cookie|slot->record);
}
void complete(Cpu &c) {
    auto &life=prepared(c);auto &draw=life.draw;
    const auto record=c.r[17].w[0],writer=c.r[16].w[0];
    const auto image=ld16(record+8);const auto descriptor=std::uint64_t{0xadeae0}+std::uint64_t(image)*320;
    if(descriptor>kRamSize-at1_texture_manager::stride)throw std::runtime_error("Particle texture descriptor is invalid");
    draw.tex0=ld64(descriptor+32);
    draw.image_source={descriptor,0,0};
    draw.palette_source=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),*draw.tex0);
    const auto view=field_camera::visual_lease(draw.source.camera);
    if(draw.visual->camera!=view)
        draw.visual=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
            draw.visual->time,draw.visual->object,{},view,field_camera::visual_updates(draw.source.camera)});
    life.updates->publish(draw.visual);
    const auto submit=at1_geometry::world_submit.load(std::memory_order_acquire);
    if(!submit || !submit(c,writer,draw))throw std::runtime_error("Persistent particle publication failed");
    st64(c.r[29].w[0],0);
}
} // namespace ps2::at1_battle_particle_ingress
