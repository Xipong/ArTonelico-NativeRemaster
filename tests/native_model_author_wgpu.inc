// Private source qualification build only. The included spans are extracted
// in the owned test run from authenticated, unmodified AOT units.
#include "at1_native_model_author.hpp"
#include "at1_native_model_ingress.hpp"
#include "authored_scene.hpp"
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*) { throw std::runtime_error("watch"); }
#define REFUSE(OP,TYPE) TYPE OP(unsigned) { throw std::runtime_error(#OP); }
REFUSE(slow_ld8,std::uint8_t)
REFUSE(slow_ld16,std::uint16_t)
REFUSE(slow_ld32,std::uint32_t)
REFUSE(slow_ld64,std::uint64_t)
#undef REFUSE
void slow_ld128(unsigned,Reg128&) { throw std::runtime_error("unexpected slow read"); }
void slow_st8(unsigned,std::uint8_t) { throw std::runtime_error("unexpected slow write"); }
void slow_st16(unsigned,std::uint16_t) { throw std::runtime_error("unexpected slow write"); }
void slow_st32(unsigned,std::uint32_t) { throw std::runtime_error("unexpected slow write"); }
void slow_st64(unsigned,std::uint64_t) { throw std::runtime_error("unexpected slow write"); }
void slow_st128(unsigned,const Reg128&) { throw std::runtime_error("unexpected slow write"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected AOT preempt"); }
void preview_call(Cpu&,unsigned);
}
#include "native_model_author_aot.inc"

namespace {
constexpr unsigned cam=0xc26870, stack=0x1f00000, view=0x1a01000, state=0x1a02000,
                   chunk=0x1a03000, local=0x1a04000, shape_delta=0x1a05000,
                   scale=0x1a06000, rotation=0x1a07000, indices=0x1a08000;
constexpr unsigned record=chunk+16, ret=0x14f410;
constexpr unsigned object=0x1a09000, asset=0x1a10000, common=0x1a20000;
std::vector<unsigned> legacy;
std::span<const std::uint8_t> loading;
namespace bus = ps2::gs::authored_scene;
struct Sample { bus::transport::Stamp stamp; ps2::at1_native_model_ingress::PoseWitness witness;
    std::int64_t time_ns; author::Group group; };
std::optional<Sample> delivered;
std::optional<bus::ModelCommand> queued;
std::uint64_t source_frame=51;
void put(unsigned a,unsigned value) { std::memcpy(ps2::g_ram+a,&value,sizeof(value)); }
void storef(unsigned a,float value) { put(a,std::bit_cast<unsigned>(value)); }
void columns(unsigned a,const std::array<float,16> &value) { std::memcpy(ps2::g_ram+a,value.data(),64); }
ps2::Cpu source_cpu() {
    ps2::Cpu c{}; c.budget=1000000; c.r[29].w[0]=stack; c.r[31].w[0]=ret;
    c.vu0.vf[0].w[3]=0x3f800000;
    return c;
}
}
namespace ps2 {
namespace gs::queue {
Role &role() { static Role current=Role::Emulation; return current; }
bool active() { return true; }
Ring &outbox() { static Ring outgoing; return outgoing; }
void notify(std::atomic<std::uint32_t> &) { assert(false && "diagnostic command cannot notify an ACK waiter"); }
bool Ring::try_post(Type type,std::uint32_t arg0,std::uint32_t arg1,const void *data,std::uint32_t bytes) noexcept {
    assert(type==kAuthoredScene && !arg0 && !arg1 && bytes==sizeof(bus::ModelCommand) && !queued);
    queued.emplace();
    std::memcpy(&*queued,data,bytes);
    return true;
}
}
namespace at1_native_model_ingress {
std::uint64_t lifetime() noexcept { return bus::source_stamp(source_frame).layout; }
void publish(const PoseWitness &pose,author::Group &&group) noexcept {
    assert(group.images.size()==1 && group.passes.size()==1 && group.images[0].generation==pose.generation);
    const auto &mesh=std::get<author::MeshDraw>(group.passes.front());
    assert(mesh.motion_part==((std::uint64_t{0x484950}<<32)|0x1000001) && mesh.motion_lifetime==pose.generation);
    assert(bus::offer_model_shadow(bus::source_stamp(source_frame),pose,source_frame==51?1'000'000:17'000'000,std::move(group)));
}
}
void preview_call(Cpu &c,unsigned pc) {
    if (pc==0x342450) return original_camera_projection::run(c);
    if (pc==0x341f68) return original_identity::run(c);
    if (pc==0x341c70) return original_matrix_product::run(c);
    if (pc==0x33b998) return original_micro_record::run(c);
    if (pc==0x32bc80) return original_relocate::run(c);
    if (pc==0x32bad0) return original_relocate_node::run(c);
    if (pc==0x32b9f0) return original_registry::run(c);
    if (pc==0x32b9a0) return original_mark::run(c);
    if (pc==0x102298) { // bounded installed RPK/LZR I/O seam
        assert(!loading.empty());
        std::memcpy(g_ram+asset,loading.data(),loading.size());
        put(c.r[5].w[0],loading.size());c.r[2].w[0]=asset;c.pc=c.r[31].w[0];return;
    }
    if (pc==0x14f3f8) { // controlled Frame mode-3 dispatch, same relocated Shape state
        const auto r=c.r[31].w[0];c.r[4].w[0]=state;auto_shape::run(c);assert(c.pc==r);return;
    }
    switch (pc) {
    case 0x34c108: break; // fixture owns the EE and enters with interrupts disabled
    case 0x32e4c0: case 0x32f710: case 0x32eb28: case 0x32e538: case 0x32ef80:
        legacy.push_back(pc); break; // controlled original writer sinks, no packet readback
    case 0x32edb8:
        assert(c.r[4].w[0]==0 && c.r[5].w[0]==record+16 && c.r[6].w[0]==8);
        legacy.push_back(pc); break;
    default: throw std::runtime_error("unexpected private source call");
    }
    c.r[2].d[0]=0; c.pc=c.r[31].w[0];
}
}
namespace {
std::optional<Sample> publish_live(std::span<const std::uint8_t> source,std::string_view control,bool repeat=false) {
    using namespace ps2;
    namespace ingress=ps2::at1_native_model_ingress;
    source_frame=repeat?52:51;
    // The original 0x12C8B8 writer obtains projection inputs from the live
    // camera object (fixture pose, original constants). No clip matrix is injected.
    storef(cam+448,320.f);storef(cam+452,10.f);storef(cam+456,1200.f);storef(cam+460,1.f);
    storef(0xa76e94,1.f);storef(0xa76e98,2048.f);storef(0xa76e9c,65000.f);
    storef(0xa76ea0,4095.f);storef(0xa76ea4,0.5f);
    auto c=source_cpu(); original_camera::run(c); assert(c.pc==ret);
    // Camera world-to-view author frame: exact dyadic rotation/shear for the
    // private fixture; the original SDK product writes the live screen columns.
    columns(view,{1,0,0.125f,0, 0,1,0,0, 0,0,1,0, -8,0,0,1});
    c=source_cpu(); c.r[4].w[0]=cam+192; c.r[5].w[0]=cam; c.r[6].w[0]=view;
    original_matrix_product::run(c);assert(c.pc==ret);
    // Shape's authenticated local transform enters the actual Hrchy world
    // writer. Parent and author-motion inputs are injected at their own seams.
    assert(source.size()>=0x2590);
    std::memcpy(g_ram+local,source.data()+0x2550,64);
    columns(rotation,{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1});
    storef(scale,1);storef(scale+4,1);storef(scale+8,1);
    storef(shape_delta,control=="move"?40.f:control=="center"?29.f:control=="quarter"?23.5f:18.f);
    storef(shape_delta+4,-9.f);storef(shape_delta+8,240.f);
    c=source_cpu(); c.r[4].w[0]=record+16; c.r[5].w[0]=local; c.r[6].w[0]=shape_delta;
    c.r[7].w[0]=rotation;c.r[8].w[0]=scale;
    original_world::run(c);assert(c.pc==ret);
    std::ifstream elf(std::string(std::getenv("AT1_MODEL_GAME_DATA"))+"/boot.elf",std::ios::binary);
    elf.seekg(0x592cc0-0xff000);elf.read(reinterpret_cast<char*>(g_ram+0x592cc0),128);assert(elf);
    put(0xa836d0,0x592cc0);put(0xa836d4,8);
    if (!repeat) {
        loading=source;
        auto ctor=source_cpu();ctor.r[4].w[0]=object;ctor.r[5].w[0]=1;
        auto_load::run(ctor);assert(ctor.pc==0x14f104 && ld32(asset)==0x02000001);
        loading={};
    }
    const auto node=ld32(asset+0x4c);
    assert(node==asset+0x120 && ld32(node+8)==0x338378);
    // Scope of replay: mode-1 SDK allocators/record initialization is a
    // controlled boundary; no native owner is set here. The relocated node,
    // original constructor return, and original source hooks do all binding.
    put(node+24,state);put(object,ld32(asset+0x1c));put(object+20,common);
    std::memcpy(g_ram+common,g_ram+cam+192,64);
    put(state+12,chunk);put(state+52,indices);put(state+56,indices+16);
    put(chunk+12,1);put(record+8,control=="clipped"?1:0);put(record+12,0);
    put(indices,0xffffffffu);put(indices+16,1);
    if (!repeat) {
        auto ready=source_cpu();ready.r[19].w[0]=object;ready.r[31].w[0]=0x14f4a0;
        put(stack+32,ret);auto_ready::run(ready);assert(ready.pc==ret);
    }
    if (control=="wrong-owner") {auto retired=source_cpu();retired.r[4].w[0]=asset;ingress::freed(retired);}
    if (control=="wrong-camera") put(common,ld32(common)^1);
    if (control=="reset") ingress::reset();
    const std::vector<std::uint8_t> entry(g_ram,g_ram+kRamSize);
    auto before=source_cpu();before.r[4].w[0]=state;
    legacy.clear(); original_shape::run(before);assert(before.pc==ret && !queued);

    const auto stock=legacy;
    std::memcpy(g_ram,entry.data(),entry.size());
    c=source_cpu(); c.r[17].w[0]=object;
    put(stack+40,ret);
    legacy.clear(); auto_dispatch::run(c);
    assert(c.pc==ret && legacy==stock);
    if (control=="clipped" || control=="wrong-owner" || control=="wrong-camera" || control=="reset") {
        assert(!queued);return {};
    }
    const auto incoming=std::exchange(queued,{});
    assert(incoming && incoming->pose.generation==1 && incoming->base.shadow==bus::Command::Shadow::model &&
           !incoming->base.requires_receipt && std::ranges::count(stock,0x32edb8u)==1);
    const auto delivery=bus::receive(incoming->base,bus::source_stamp(source_frame),[&](const bus::transport::Work &work) {
        delivered=Sample{work.stamp,incoming->pose,incoming->time_ns,work.group};
        return false; // no acknowledged live draw
    });
    assert(delivery==bus::transport::Delivery::delivered && delivered);
    return std::exchange(delivered,{});
}
}
