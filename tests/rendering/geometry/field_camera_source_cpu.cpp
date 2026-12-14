// The optional Python driver extracts authenticated retail bodies privately.
#include "../../fixtures/ram_probe.hpp"
#include "at1_field_camera.hpp"
#include "at1_scene_camera.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <vector>

#define AT1_FIXTURE_ABORT_MMIO
#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t cycles{};
std::uint64_t now() {return cycles;}
bool preempt(Cpu &) {std::abort();}
void breakpoint(Cpu &,std::uint32_t) {std::abort();}
std::uint32_t cfc2(Cpu &c,std::uint32_t reg) {if(reg!=22)std::abort();return c.vu0.q;}
}
using namespace ps2;
namespace {void observe_field_camera(const Cpu &cpu,bool published);}
#include "retail_camera.inc"

namespace {
using scene_source::Basis;
using scene_source::Camera;
using scene_source::Matrix;
using scene_source::Vector;
constexpr unsigned source=0x1700000,context=0x1710000,stack=0x1f00000,world=stack-176+16;
void check(bool condition,const char *why) {if(!condition)throw std::runtime_error(why);}
template<class T> bool same_bits(const T &a,const T &b) {
    static_assert(std::is_trivially_copyable_v<T>);
    return !std::memcmp(&a,&b,sizeof a);
}
template<class T> std::remove_cv_t<T> read(unsigned address) {
    std::remove_cv_t<T> value;std::memcpy(&value,g_ram+address,sizeof value);return value;
}
template<class T> void write(unsigned address,const T &value) {
    std::memcpy(g_ram+address,&value,sizeof value);
}
void load_elf(const char *path) {
    std::ifstream file(path,std::ios::binary);
    const std::vector<std::uint8_t> image{std::istreambuf_iterator<char>(file),{}};
    const auto word=[&](std::size_t at,unsigned count) {
        check(at<=image.size() && count<=image.size()-at,"ELF bounds");
        unsigned value=0;for(unsigned i=0;i<count;++i)value|=unsigned(image[at+i])<<(i*8);return value;
    };
    check(word(0,4)==0x464c457f && word(4,1)==1,"ELF32 required");
    const auto ph=word(28,4),width=word(42,2),count=word(44,2);
    for(unsigned i=0;i<count;++i) {
        const auto at=ph+i*width;
        if(word(at,4)!=1)continue;
        const auto offset=word(at+4,4),address=word(at+8,4),size=word(at+16,4);
        check(offset<=image.size() && size<=image.size()-offset && address<=kRamSize && size<=kRamSize-address,
              "ELF segment bounds");
        std::memcpy(g_ram+address,image.data()+offset,size);
    }
}

struct Produced {Camera camera;Cpu cpu;Matrix world_to_screen;};
Produced produce(unsigned index) {
    // Independent source eye, offset, forward/up (including roll), bias and
    // zoom. The production source constructor performs all normalization.
    const float yaw=float(int(index%73)-36)*0.071f;
    const float pitch=float(int(index%31)-15)*0.043f;
    const float roll=float(int(index%47)-23)*0.093f;
    const Vector forward{std::sin(yaw)*std::cos(pitch),std::sin(pitch),std::cos(yaw)*std::cos(pitch),0};
    const Vector right{std::cos(yaw),0,-std::sin(yaw),0};
    const Vector upright{-std::sin(yaw)*std::sin(pitch),std::cos(pitch),-std::cos(yaw)*std::sin(pitch),0};
    Vector up{};
    for(unsigned k=0;k<3;++k)up[k]=std::cos(roll)*upright[k]+std::sin(roll)*right[k];
    const Vector eye{float(int(index%61)-30)*2.25f,float(int(index%37)-18)*1.5f,
                     float(int(index%97)-48)*3.f,1};
    const Vector offset{float(index%7)*0.125f,-float(index%11)*0.0625f,float(index%13)*0.03125f,0};
    write(source,eye);write(source+16,offset);write(source+32,forward);write(source+48,up);
    write(source+128,float(int(index%17)-8)*0.25f);
    write(source+132,float(int(index%19)-9)*0.125f);
    write(source+232,0.5f+float(index%25)*0.125f);
    // Controlled existing projection chart; the raw owner updates all three
    // zoom coefficients from the authentic ELF constants. W stays camera Z.
    const Matrix projection{{{0,0,0,0},{0,0,0,0},{2048,2048,0,1},{0,0,4096,0}}};
    write(context+144,projection);
    const Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    write(context+16,identity);
    Cpu cpu{};cpu.vu0.vf[0].f[3]=1.f;cpu.budget=1000000;
    set32(cpu.r[29],stack);set32(cpu.r[31],0x101234);
    set32(cpu.r[4],source);set32(cpu.r[5],context);
    retail_refresh(cpu);
    check(cpu.pc==0x101234 && cpu.r[29].w[0]==stack,"raw camera continuation/stack drift");
    const auto before=cpu;
    const auto memory=read<std::array<std::uint8_t,1184>>(context);
    const auto authored=read<std::array<std::uint8_t,264>>(source);
    const auto temporary=read<Matrix>(world);
    field_camera::publish(cpu,context,source,world);
    check(!std::memcmp(&before,&cpu,sizeof cpu) && memory==read<decltype(memory)>(context) &&
          authored==read<decltype(authored)>(source) && same_bits(temporary,read<Matrix>(world)),
          "camera publication modified source memory or CPU state");
    const auto *camera=field_camera::find(context);
    check(camera,"genuine raw field camera was refused");
    check(camera->identity==((std::uint64_t(context)<<32)|source),"camera context/source identity changed");
    check(same_bits(camera->view,read<Matrix>(context+80)) && same_bits(camera->projection,read<Matrix>(context+144)) &&
          same_bits(camera->axes,read<Basis>(world)) && same_bits(camera->eye,read<Vector>(world+48)),
          "camera source pose or matrix was reconstructed instead of copied exactly");
    check(camera->bias_zoom==Vector{read<float>(source+128),read<float>(source+132),read<float>(source+232),0},
          "camera bias/zoom lanes changed");
    check(field_camera::source_view(cpu,*camera),"source inverse differs from raw retail inverse");
    auto corrupt=*camera;corrupt.view[3][0]+=1.f;
    check(!field_camera::source_view(cpu,corrupt),"mismatched raw pose/view accepted");
    return {*camera,cpu,read<Matrix>(context+960)};
}

void camera_math() {
    Camera previous{};
    for(unsigned i=0;i<2048;++i) {
        const auto raw=produce(i);
        const auto &actual=raw.camera;
        if(previous.sample) {
            check(actual.generation==previous.generation && actual.sample>previous.sample,
                  "ordinary camera publication changed lifetime or reused a sample");
            check(scene_camera::compatible(previous,actual),"normal raw camera pair was refused");
            for(float alpha:{0.f,1.f}) {
                const auto evaluated=scene_camera::evaluate(previous,actual,alpha);
                const auto &endpoint=alpha==0 ? previous : actual;
                check(evaluated && same_bits(evaluated->view,endpoint.view) && same_bits(evaluated->projection,endpoint.projection),
                      "source endpoint did not retain exact EE/VU matrices");
            }
        }
        const auto combined=scene_camera::multiply(actual.projection,actual.view);
        for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row) {
            // The raw refresh writes P*V into context+960 before its local
            // object transform. Compare the independently authored composition
            // with that real VU result, including off-axis and depth rows.
            float scale=1;
            for(unsigned k=0;k<4;++k)scale+=std::abs(actual.projection[k][row]*actual.view[column][k]);
            check(std::abs(combined[column][row]-raw.world_to_screen[column][row])<=scale*0.000002f,
                  "native world projection disagrees with the raw field matrix writer");
        }
        const auto rebuilt=scene_camera::view_from_pose(actual.axes,actual.eye,actual.bias_zoom);
        for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row) {
            const auto expected=actual.view[column][row];
            // The intermediate evaluator uses ordinary float; endpoints above
            // remain bit-exact. Bound its independent reconstruction error by
            // the magnitudes entering the original translation dot product.
            float scale=1;
            if(column==3 && row<3)for(unsigned k=0;k<3;++k)scale+=std::abs(actual.axes[row][k]*actual.eye[k]);
            check(std::abs(rebuilt[column][row]-expected)<=scale*0.000002f,
                  "native camera view has the wrong source basis, sign or bias");
        }
        previous=actual;
    }
}

void battle_camera() {
    constexpr unsigned global=0xc26870;
    Camera previous{};
    for(unsigned i=0;i<128;++i) {
        // The global camera constructor consumes a direction, not a target.
        // Its original normalization and inverse publish the genuine pose.
        const float yaw=float(int(i%31)-15)*0.09f,pitch=float(int(i%17)-8)*0.05f;
        const Vector eye{float(i)*1.25f,float(i%13)*-0.5f,12.f-float(i),1};
        const Vector direction{std::sin(yaw)*std::cos(pitch),std::sin(pitch),
                               std::cos(yaw)*std::cos(pitch),0};
        const Vector up{0.15f,1.f,0.125f,0};
        const Matrix projection{{{512,0,0,0},{0,-512,0,0},{2048,2048,0,1},{0,0,4096,0}}};
        write(global,projection);write(global+400,eye);write(global+416,direction);write(global+432,up);
        Cpu c{};c.vu0.vf[0].f[3]=1;c.budget=1000000;
        set32(c.r[29],stack);set32(c.r[31],0x12c9dc);set32(c.r[4],global+64);
        set32(c.r[5],global+400);set32(c.r[6],global+416);set32(c.r[7],global+432);
        retail_math(c,179,0);
        check(c.pc==0x12c9dc && c.r[29].w[0]==stack,"battle camera guest continuation changed");
        const auto view=read<Matrix>(global+64);
        const auto *camera=field_camera::find_matrices(view,projection);
        check(camera,"genuine battle source pose was refused");
        check(same_bits(camera->view,view) && same_bits(camera->projection,projection) &&
              same_bits(camera->axes,read<Basis>(stack-176)) &&
              same_bits(camera->eye,read<Vector>(stack-128)),"battle camera pose was reconstructed");
        check(camera->identity==((std::uint64_t(global)<<32)|(global+400)) &&
              field_camera::source_view(c,*camera),"battle camera identity or source inverse changed");
        if(previous.sample) {
            check(scene_camera::compatible(previous,*camera),"battle camera motion lost source continuity");
            const auto midpoint=scene_camera::evaluate(previous,*camera,0.5);
            check(midpoint && midpoint->view!=previous.view && midpoint->view!=camera->view,
                  "battle camera midpoint reused an endpoint");
        }
        previous=*camera;
    }
}

void map_model_camera() {
    check(os::set_env("AT1_EXPERIMENTAL_MAP_INTERPOLATION","1"),"enable map presentation in test");
    constexpr unsigned global=0xc26870;
    const Matrix projection{{{256,0,0,0},{0,224,0,0},{2048,2048,0,1},{0,0,4096,0}}};
    const auto publish=[&](float x,bool right_origin=true) {
        const Vector eye{x,32.f,-64.f,1.f};
        const Matrix pose{{{1,0,0,0},{0,1,0,0},{0,0,1,0},eye}};
        write(world,pose);
        write(global,projection);
        write(global+400,eye);
        write(world_map_timing::owner_slot,source);
        Cpu c{}; c.vu0.vf[0].f[3]=1.f;c.budget=1000000;
        set32(c.r[4],global+64);set32(c.r[5],world);set32(c.r[29],stack);
        retail_math(c,157,0);
        set32(c.r[16],global);
        write(stack+24,std::uint64_t{0x151a60});
        write(stack+32,std::uint64_t{right_origin?0x2cf968u:0x152c54u});
        const auto view=read<Matrix>(global+64);
        write(global+192,scene_camera::multiply(projection,view)); // exactly representable integral chart
        const auto before=c;
        const auto serial=field_camera::publication_serial;
        field_camera::publish_map_model_camera(c);
        check(!std::memcmp(&before,&c,sizeof c) && same_bits(view,read<Matrix>(global+64)),
              "map camera modified guest state");
        check(field_camera::publication_serial==serial+unsigned(right_origin),
              "map camera admitted the wrong source");
        const auto *created=field_camera::find_matrices(view,projection);
        check(bool(created)==right_origin,"HiP matrix did not resolve to the map pose");
        if(!created)return Camera{};
        check(same_bits(created->eye,eye) && same_bits(created->view,view),"map source endpoint changed");
        return *created;
    };
    (void)publish(-3,false);
    cycles+=kEeClock/60;
    const auto a=publish(-12);
    cycles+=kEeClock/60;
    const auto b=publish(12);
    const auto midpoint=scene_camera::evaluate(a,b,0.5f);
    check(midpoint && midpoint->view[3][0]==0.f,"map camera lost a real midpoint");
    field_camera::cut_map_model_camera();
    check(!field_camera::find_matrices(b.view,b.projection),"map exit left the old camera registered");
    cycles+=kEeClock/60;
    check(!scene_camera::compatible(b,publish(-16)),"map re-entry spliced the old camera");
    write(world_map_timing::owner_slot,0u);
}

void publication_lifetime() {
    auto value=produce(17);
    bool padding_observed=false;
    publish_ram_probe(context+208,1,[&](std::uint8_t *bytes){*bytes=0x81;padding_observed=true;});
    field_camera::publish(value.cpu,context,source,world);
    check(field_camera::find(context) && !padding_observed,
          "camera accessed unrelated bytes in the larger context");
    check(ld8(context+208)==0x81 && padding_observed,"deferred context write was lost");
    const auto generation=value.camera.generation;
    check(!field_camera::world_matrix(context),"unpublished world matrix admitted");
    field_camera::publish_world_projection(context);
    const auto *clip=field_camera::world_matrix(context);
    check(clip && !std::memcmp(clip->data(),value.world_to_screen.data(),sizeof value.world_to_screen),
          "picker's world matrix differs from the original draw producer");
    auto world_clip=value.world_to_screen;world_clip[3][0]+=1;
    bool projection_observed=false;
    publish_ram_probe(context+960,sizeof world_clip,[&](std::uint8_t *bytes){
        std::memcpy(bytes,world_clip.data(),sizeof world_clip);
        projection_observed=true;
    });
    check(!field_camera::world_matrix(context) && projection_observed,
          "world matrix proof missed a pending write to its storage");
    write(context+960,value.world_to_screen);
    field_camera::publish_world_projection(context);
    write(context+960,world_clip);
    check(!field_camera::world_matrix(context),"unpublished world matrix write reused stale sample");
    write(context+960,value.world_to_screen);
    write(context+208,world_clip);
    check(field_camera::world_matrix(context),"per-object draw basis invalidated the world matrix");
    field_camera::publish(value.cpu,context,source,world);
    check(!field_camera::world_matrix(context),"same-generation camera refresh reused the old world sample");
    field_camera::publish_world_projection(context);
    check(field_camera::world_matrix(context),"fresh world sample refused");
    field_camera::cut(source);
    check(!field_camera::find(context) && !field_camera::world_matrix(context),"authored cut kept a stale camera or world matrix");
    field_camera::publish(value.cpu,context,source,world);
    check(field_camera::find(context),"camera was not republished after a cut");
    auto current=*field_camera::find(context);
    check(current.generation!=generation && current.sample>value.camera.sample,"camera cut reused its generation");
    check(!scene_camera::compatible(value.camera,current),"cut camera pair was admitted");
    scene_source::world_epoch.fetch_add(1,std::memory_order_acq_rel);
    check(!field_camera::find(context) && !field_camera::world_matrix(context),"reset retained a previous renderer camera");
    field_camera::publish(value.cpu,context,source,world);
    check(field_camera::find(context) && field_camera::find(context)->generation!=current.generation,
          "reset did not assign a fresh camera generation");
    current=*field_camera::find(context);
    auto view=read<Matrix>(context+80);view[3][0]+=1;
    write(context+80,view);
    check(!field_camera::find(context),"unpublished view write reused stale pose");
    field_camera::publish(value.cpu,context,source,world);
    check(!field_camera::find(context),"new projection-only state invented a source pose");
    write(context+80,current.view);
    auto projection=current.projection;projection[0][0]+=1;
    write(context+144,projection);
    check(!field_camera::find(context),"unpublished projection write reused stale matrix");
    write(context+144,current.projection);
    const auto before=field_camera::publication_serial;
    field_camera::publish(value.cpu,context+1,source,world);
    field_camera::publish(value.cpu,context,kRamSize-16,world);
    field_camera::publish(value.cpu,context,source,context+80);
    auto bad=read<Matrix>(world);bad[0][0]=std::numeric_limits<float>::quiet_NaN();
    write(world,bad);
    field_camera::publish(value.cpu,context,source,world);
    check(field_camera::publication_serial==before,"invalid source camera spent a publication");
}

void source_switch_event() {
    cycles=100*(kEeClock/60);
    const auto first=produce(17);
    const auto lease=field_camera::visual_lease(first.camera);
    const auto updates=field_camera::visual_updates(first.camera);
    scene_source::WorldDraw retained;
    retained.source.camera=first.camera;
    retained.visual=field_camera::visual_snapshot(first.camera);
    check(retained.visual==field_camera::visual_snapshot(first.camera) && retained.visual->camera==lease &&
          retained.visual->camera_updates==updates,"draws must share the live camera publication");
    cycles+=kEeClock/60;
    const auto second=produce(23);
    // The raw retail constructor has already produced exact matrices. Bind
    // that authored value to a different camera object in the same context.
    constexpr unsigned alternate=source+0x1000;
    write(alternate,read<std::array<std::uint8_t,264>>(source));
    field_camera::publish(second.cpu,context,alternate,world);
    const auto *current=field_camera::find(context);
    check(current && current->identity!=first.camera.identity && current->generation!=first.camera.generation,
          "camera source switch lost its identity event");
    check(field_camera::visual_updates(*current)==updates,"source switch detached the context's retained owners");
    const auto curve=field_camera::visual_lease(*current);
    const auto activation=current->time.time_ns;
    const auto before=visual_state::evaluate(retained,activation-1).camera;
    check(before.identity==first.camera.identity && same_bits(before.view,first.camera.view) &&
          same_bits(before.projection,first.camera.projection),"new camera applied before its source-switch event");
    const auto detached=field_camera::visual_snapshot(first.camera);
    check(detached!=retained.visual && !detached->camera_updates && detached==field_camera::visual_snapshot(first.camera),
          "an old observation attached to the replacement camera");
    const auto after=visual_state::evaluate(retained,activation).camera;
    check(after.identity==current->identity && same_bits(after.view,current->view) &&
          same_bits(after.projection,current->projection),"camera source switch missed its exact activation");
    check(curve->sample(activation-1).identity==first.camera.identity && lease->sample(activation).identity==first.camera.identity,
          "source switch discarded or changed retained camera coefficients");
}

struct FieldWrite {
    std::uint64_t cycle{},caller{};
    Camera immediate;
    std::shared_ptr<const visual_state::CameraCurve> exact;
    std::shared_ptr<const visual_state::CameraChannel> live;
    bool closed_previous{};
};
std::array<FieldWrite,2> field_writes;
unsigned field_write_count{};
std::uint64_t field_start{};
constexpr int field_budget=1'000'000;
std::shared_ptr<const visual_state::CameraCurve> field_seal;

void observe_field_camera(const Cpu &cpu,bool published) {
    if(!published) {
        cycles=field_start+field_budget-cpu.budget;
        return;
    }
    const auto *camera=field_camera::find(context);
    check(camera && field_write_count<field_writes.size(),"raw field writer missed its immediate publication");
    const auto caller=ld64(cpu.r[29].w[0]+(cpu.r[31].w[0]==0x1a3024 ? 184 : 200));
    field_writes[field_write_count++]={cycles,caller,*camera,field_camera::visual_lease(*camera),
        field_camera::visual_updates(*camera),field_seal && bool(field_seal->forward())};
}

void focus_probe() {
    // The retargeting object publishes a scratch camera inside the field
    // update. Move its initial eye past the focus the outer writer commits.
    constexpr unsigned target=source+0x2000, room=0xd10000-30572;
    scene_source::world_epoch.fetch_add(1,std::memory_order_acq_rel);
    std::fill_n(g_ram+source,264,0);
    write(source+32,Vector{0,0,1,0});write(source+48,Vector{0,1,0,0});
    write(source+192,Vector{0,0,0,1});write(source+208,Vector{0,0,0,1});
    write(source+236,1.f);
    write(context+144,Matrix{{{0,0,0,0},{0,0,0,0},{2048,2048,0,1},{0,0,4096,0}}});
    write(room,std::int16_t{57});
    const auto run=[&](unsigned entry,unsigned caller) {
        field_write_count=0;
        Cpu cpu{};cpu.vu0.vf[0].f[3]=1;cpu.budget=field_budget;
        set32(cpu.r[29],stack);set32(cpu.r[31],caller);
        set32(cpu.r[4],source);set32(cpu.r[5],context);set32(cpu.r[6],target+96);
        retail_field_camera(cpu,entry);
        check(cpu.pc==caller && cpu.r[29].w[0]==stack,"raw field writer changed the guest continuation");
    };
    field_start=180*kEeClock/60;
    run(252,0x199154);
    check(field_write_count==1 && field_writes[0].live,"missing initial finalized field camera");
    const auto first=field_writes[0];
    const auto sealed=field_camera::seal_visual_cameras(first.immediate.time.time_ns+16'000'000);
    check(sealed.count==1 && sealed.view().front().curve==first.exact,"source sealed a different field history");
    field_seal=first.exact;

    field_start+=kEeClock/60;
    write(source,Vector{24,0,0,1});
    write(source+224,std::uint32_t{target});
    write(source+256,std::uint64_t{0x301});
    write(target+96,Vector{40,0,0,1});
    write(target+416,std::uint64_t{1<<13});
    run(252,0x199154);
    const auto &[probe,final]=field_writes;
    check(field_write_count==2 && probe.caller==0x1a22f4 && final.caller==0x199154,
          "missing the authenticated nested target writer and final camera");
    check(final.cycle-probe.cycle==398,"retail focus path changed its EE cycle count");
    check(probe.immediate.generation==first.immediate.generation && final.immediate.generation==first.immediate.generation &&
          probe.immediate.sample>first.immediate.sample && final.immediate.sample>probe.immediate.sample,
          "focus calculation changed the field camera generation or sample ordering");
    check(probe.immediate.eye[0]>final.immediate.eye[0]+10 && final.immediate.eye[0]>first.immediate.eye[0],
          "raw focus fixture lost the intermediate eye overshoot");
    check(probe.exact && probe.exact->endpoint()==probe.immediate && !probe.live && !probe.closed_previous,
          "intermediate camera failed to stay exact and independent of the published scene");
    check(final.exact && final.exact->endpoint()==final.immediate && final.live==first.live && final.closed_previous,
          "final camera failed to close the sealed source on the original timeline");
    const auto closing=field_seal->forward();
    check(closing && closing->continuous() && closing->begin_sample()==first.immediate.sample &&
          closing->endpoint()==final.immediate && closing->end.time_ns==final.immediate.time.time_ns,
          "sealed camera history includes the focus probe or changes endpoint time");
    const auto sampled=closing->sample(probe.immediate.time.time_ns);
    check(sampled.eye[0]>=first.immediate.eye[0] && sampled.eye[0]<=final.immediate.eye[0],
          "interpolation still overshoots at the raw probe's time");
    check(same_bits(final.immediate.view,read<Matrix>(context+80)) &&
          same_bits(final.immediate.projection,read<Matrix>(context+144)),
          "final visual endpoint altered the guest matrices");

    field_seal.reset();
    const auto channel=final.live;
    field_start+=kEeClock/60;
    run(285,0x19a358);
    check(field_write_count==1 && field_writes[0].caller==0x19a358 && field_writes[0].live==channel &&
          field_writes[0].live->lease()->endpoint()==field_writes[0].immediate,
          "ordinary target camera caller lost its published endpoint");
    std::puts("raw field focus probe: exact guest matrices, finalized visual endpoints PASS");
}
}

int main(int argc,char **argv) {
    try {
        check(argc==2,"retail ELF argument required");load_elf(argv[1]);
        camera_math();battle_camera();map_model_camera();publication_lifetime();source_switch_event();focus_probe();
        std::puts("raw field camera: 2048 field and 128 battle source poses, exact publication and lifetime guards PASS");
        return 0;
    } catch(const std::exception &error) {
        std::fprintf(stderr,"raw field camera: FAIL: %s\n",error.what());return 1;
    }
}
