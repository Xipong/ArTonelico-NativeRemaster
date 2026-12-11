// Runs private original AOT. The texture binding call is an explicit controlled
// boundary; projection, rejection and all three packet writers are original.
#include "at1_widescreen.hpp"
#include "at1_scene_capture.hpp"
#include "at1_effect_surface_source.hpp"
#include "at1_effect_graph_state.hpp"
#include "at1_hse_screen.hpp"
#include "ps2/generated.hpp"
#include "at1/effect_hse_projected.hpp"
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace { std::uint64_t motion_number(); }
#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t now() {return ::motion_number()*(kEeClock/60);}
int kernel_thread=1;
namespace kernel { int current_thread() { return kernel_thread; } }
bool preempt(Cpu&) { throw std::runtime_error("preempt"); }
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("breakpoint");}
float tick_position{},tick_scale{1};
std::uint32_t tick_color{0x80808080};
void observe_actor_update(Cpu &c,unsigned pc) {
    constexpr unsigned owner=0x1a00000;
    switch(pc) {
        case 0x1c50e4:case 0x1b49ec:case 0x1a0610:break;
        case 0x1af104:set32(c.r[2],owner);break;
        case 0x1b44d8:st32(owner+96,std::bit_cast<unsigned>(tick_position));break;
        case 0x125e80:
            st32(owner+64+140,std::bit_cast<unsigned>(tick_scale));
            st32(owner+64+116,tick_color);break;
        default:throw std::runtime_error("unexpected actor simulation callback");
    }
    c.pc=c.r[31].w[0];
}

struct FieldReceipt {
    at1_model_transform::Vector position{},anchor{};
    at1_model_transform::Matrix clip{};
    bool deferred{};
    std::vector<unsigned> calls;
};
FieldReceipt field_receipt;
bool field_roundtrip{};

class FieldFixtureState final : public state::Stream {
    std::vector<std::uint8_t> &data_;
    std::size_t offset_{};
public:
    FieldFixtureState(bool saving,std::vector<std::uint8_t> &data) : state::Stream(saving),data_(data) {}
    void bytes(void *p,std::size_t n) override {
        if(saving()) {
            const auto *first=static_cast<const std::uint8_t *>(p);
            data_.insert(data_.end(),first,first+n);
        } else {
            if(offset_+n>data_.size())throw std::runtime_error("truncated field draw state");
            std::memcpy(p,data_.data()+offset_,n);
            offset_+=n;
        }
    }
};

void observe_field_turn(Cpu &c,unsigned address) {
    using namespace at1_actor_projection;
    field_receipt.calls.push_back(address);
    if(address==0x127a88) {
        const auto sprite=c.r[5].w[0],context=c.r[4].w[0],child_stack=c.r[29].w[0]-368;
        field_receipt.position=at1_model_transform::read_aligned<at1_model_transform::Vector>(sprite+32);
        Cpu child=c;
        set32(child.r[20],sprite);set32(child.r[30],context);set32(child.r[29],child_stack);
        st64(child_stack+296,0x127ab0);st64(child_stack+352,0x1b5294);
        if(const auto *draw=field_presentation(child)) {
            field_receipt.anchor=draw->anchor;
            begin(child);
            field_receipt.deferred=bool(active(child)->billboard_scale);
            if(field_roundtrip) {
                std::vector<std::uint8_t> data;
                FieldFixtureState save(true,data);
                source_state(save);
                reset();
                FieldFixtureState load(false,data);
                source_state(load);
            }
            LocalPart local;
            local.count=2;local.corners[0].w[3]=local.corners[1].w[3]=fp::kOne;
            observe_projection(child,*active(child),sprite,local);
            field_receipt.clip=active(child)->clip;
            finish(child);
        } else {
            field_receipt.anchor=at1_model_transform::read_aligned<at1_model_transform::Vector>(context+64);
            field_receipt.clip=at1_model_transform::read_aligned<Matrix>(context+208);
            // The same retail return PC can represent a transformed actor
            // without a native billboard owner.
            begin(child);
            if(!active(child) || active(child)->billboard_scale)
                throw std::runtime_error("Non-billboard field draw lost its shared projection path");
            finish(child);
        }
    }
    c.pc=c.r[31].w[0];
}

void observe_private_billboard_turn(Cpu &,unsigned);

unsigned material_calls{};
bool pause_material{};
std::vector<unsigned> boundaries;
std::vector<scene_source::WorldDraw> world_draws;
std::vector<std::shared_ptr<const at1_geometry::WorldPlacementRoster>> actor_rosters;
std::vector<scene_source::WorldActorPose> actor_placements;
std::shared_ptr<const scene_source::Camera> actor_camera;
std::uint64_t actor_frame{};
bool world_actor_pose(Cpu &,unsigned,
                      const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &roster,
                      const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame,
                      const scene_source::WorldActorPose &pose) {
    boundaries.push_back(0x128740);
    actor_rosters.push_back(roster);actor_placements.push_back(pose);actor_camera=camera;actor_frame=frame;
    return true;
}
bool accept_upload(Cpu &,unsigned,const at1_tim2_transfer::Upload &) { return true; }
std::vector<scene_source::WorldMaterial> material_tails;
bool world_material(Cpu &,unsigned,const scene_source::WorldMaterial &tail) {
    boundaries.push_back(0x10000000u);material_tails.push_back(tail);return true;
}
std::vector<std::pair<unsigned,unsigned>> retired_actors;
void world_retire(unsigned address,unsigned bytes) { retired_actors.emplace_back(address,bytes); }
void dispatch(Cpu &,std::uint32_t,std::uint32_t) {
    throw std::runtime_error("native source entered retired packet transport");
}
bool world_submit(Cpu &,unsigned,const scene_source::WorldDraw &draw) {
    boundaries.push_back(0x127ee0);world_draws.push_back(draw);return true;
}
std::vector<std::shared_ptr<const scene_source::WorldDraw>> battle_parts;
unsigned battle_finishes{};
bool battle_part_submit(Cpu &cpu,unsigned owner,const std::shared_ptr<const scene_source::WorldDraw> &part,
                        const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame) {
    if(std::uint32_t(part->instance)!=owner)throw std::runtime_error("battle part lost its actor identity");
    battle_parts.push_back(part);
    auto active=*part;
    active.source.camera=*camera;active.frame=frame;
    return world_submit(cpu,owner,active);
}
void battle_finish() {++battle_finishes;}
void material_call(Cpu &c, unsigned address) {
    if (address!=0x10d954 && address!=0x10cbd4 && address!=0x10cd80 && address!=0x10e194 && address!=0x10ecdc && address!=0x33d6e0)
        throw std::runtime_error("unexpected material boundary");
    ++material_calls;boundaries.push_back(address);
    if(address==0x10e194)st32(0xc26534,c.r[5].w[0]);
    if(address==0x33d6e0)
        for(unsigned i=0;i<8;++i) { st64(c.r[4].w[0]+16*i,0x1000000000000000ull+i);st64(c.r[4].w[0]+16*i+8,0x4c+i); }
    if(address==0x10d954 && pause_material) {
        pause_material=false;c.pc=address|kUnwind;return;
    }
    c.pc = c.r[31].w[0];
}
}
#include "actor_visibility_aot.inc"

namespace ps2 {
struct PrivateBillboardReceipt {
    std::vector<unsigned> calls;
    at1_model_transform::Vector anchor{};
    at1_model_transform::Matrix clip{};
    unsigned tint{},flags{},blend{};
};
PrivateBillboardReceipt private_billboard;
bool missing_private_animation{};

void observe_private_billboard_turn(Cpu &c,unsigned address) {
    using namespace at1_actor_projection;
    private_billboard.calls.push_back(address);
    switch(address) {
        case 0x125c00:
            std::memset(PS2_RAM+c.r[4].w[0],0,160);
            break;
        case 0x125d78:
            st32(c.r[4].w[0]+8,c.r[5].w[0]);
            break;
        case 0x12890c:
            st32(c.r[4].w[0],missing_private_animation ? -1u : 3u);st16(c.r[5].w[0],8);
            break;
        case 0x126278:
            st16(c.r[4].w[0]+124,c.r[5].w[0]);
            break;
        case 0x127a88: {
            const auto context=c.r[4].w[0],sprite=c.r[5].w[0];
            const auto stack=c.r[29].w[0]-BillboardDraw::nested_bytes;
            const auto caller=c.r[31].w[0];
            private_billboard.tint=ld32(sprite+116);
            private_billboard.flags=ld32(sprite+148);
            private_billboard.blend=ld8(sprite+130);
            if(!(private_billboard.tint>>24) || (ld16(sprite+124)&0x8000u))break;
            Cpu child=c;
            set32(child.r[20],sprite);set32(child.r[30],context);set32(child.r[29],stack);
            st64(stack+296,0x127ab0);st64(stack+352,caller);
            const auto source=billboard_source(child);
            if(!source)throw std::runtime_error("unexpected private billboard owner");
            if(const auto *draw=billboard_presentation(child,*source)) {
                private_billboard.anchor=draw->anchor;
                begin(child);
                if(caller==0x180878) {
                    std::vector<std::uint8_t> data;
                    FieldFixtureState save(true,data);
                    source_state(save);
                    reset();
                    FieldFixtureState load(false,data);
                    source_state(load);
                }
                LocalPart local;
                local.count=2;local.corners[0].w[3]=local.corners[1].w[3]=fp::kOne;
                observe_projection(child,*active(child),sprite,local);
                private_billboard.clip=active(child)->clip;
                finish(child);
            } else {
                private_billboard.anchor=at1_model_transform::read_aligned<at1_model_transform::Vector>(context+64);
                original_hse_transform::run(child);
                std::memcpy(private_billboard.clip.data(),child.vu0.vf+20,sizeof private_billboard.clip);
            }
            break;
        }
        default: throw std::runtime_error("unexpected private billboard callback");
    }
    c.pc=c.r[31].w[0];
}
}

namespace {
using namespace ps2;
constexpr unsigned sp=0x1e00000, actor=0x1a00000, component=0x1800000;
constexpr unsigned context=0xd01850, command=0x1700000;
constexpr unsigned scratch=0x70000100;
unsigned checks{};
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
unsigned bits(float value) { return std::bit_cast<unsigned>(value); }
std::vector<std::uint8_t> initial;
std::uint64_t frame{};
std::uint64_t motion_frame{};
std::uint64_t motion_number() { return motion_frame; }

void start_test_projection(const Cpu &c,bool authored=true) {
    at1_actor_projection::Matrix matrix;
    std::memcpy(matrix.data(),c.vu0.vf+20,sizeof matrix);
    at1_actor_projection::start(c,matrix,authored);
}

void fixture_pose(Cpu &c) {
    static std::shared_ptr<const at1_hse_timeline::Group> prior;
    const auto first=c.r[19].w[0];
    at1_hse_timeline::Group parts;
    for(unsigned i=0;i<ld32(sp+196);++i) {
        const auto address=first+28*i;
        parts.push_back(::at1::hse_source::decode_part(std::span<const std::uint8_t,28>(PS2_RAM+address,28),address));
    }
    if(!prior || *prior!=parts)prior=std::make_shared<const at1_hse_timeline::Group>(std::move(parts));
    at1_actor_projection::active(c)->pose={prior,static_cast<std::int16_t>(ld32(sp+200)),
                                          static_cast<std::int16_t>(ld32(sp+204)),0};
}

void fixture_projection(Cpu &c) {
    at1_actor_projection::LocalPart local;
    local.count=c.r[6].w[0];local.rotated=c.r[31].w[0]==0x1284f8;
    std::memcpy(local.corners.data(),PS2_RAM+sp+64,local.count*16);
    at1_actor_projection::observe_projection(c,*at1_actor_projection::active(c),c.r[19].w[0],local);
    c.pc=c.r[31].w[0];
}

void verify_normalized_pose() {
    using namespace at1_actor_projection;
    constexpr unsigned descriptor=0x1d00000,commands=descriptor+0x40,counts=descriptor+0x90,
        parts=descriptor+0xa0,first=descriptor+0xc0,sprite=actor+0x400;
    st8(descriptor,3);st8(descriptor+8,2);
    st32(descriptor+4,commands);st32(descriptor+12,counts);st32(descriptor+16,parts);
    st16(commands,0);st16(commands+6,3);st16(commands+8,0xfffb);
    st32(sp+200,3);st32(sp+204,std::uint32_t(-5));
    st16(commands+10,0);st16(commands+16,7);st16(commands+18,5);
    st16(commands+20,1);
    st8(counts,5);st8(counts+1,0);
    st32(parts,first);st32(parts+4,first+140);
    st32(sprite+8,descriptor);st16(sprite+124,0);st16(sprite+126,0);
    st16(sprite+52,7);st16(sprite+54,0xffff);
    st16(sprite+134,5);st16(sprite+136,0xfff7);
    constexpr std::array<unsigned,5> angles{0,513,4095,32768,65535};
    for(unsigned i=0;i<angles.size();++i) {
        const auto address=first+28*i;
        st16(address,250);st16(address+2,247);
        st16(address+4,37+i);st16(address+6,71-i);
        st32(address+8,i==1 ? 3u<<28 : 0);
        st16(address+12,i==3 ? 0u : 37u);st16(address+14,21);
        st16(address+16,angles[i]);st32(address+20,256u|(i==1 ? 1u<<14 : i%4));
        st16(address+24,4096);st16(address+26,i&1 ? 0xf000 : 2048);
    }
    at1_hse_timeline::publish(descriptor);
    const auto &clip=at1_hse_timeline::resolve(descriptor,0);
    check(clip.size()==3 && clip.group(clip[0])==clip.group(clip[1]) && clip[1].x==7 &&
          clip.group(clip[2])->empty(),"normalized descriptor lost its shared or empty group");
    for(const bool sprites:{false,true})for(unsigned flips:{0u,2u,4u,6u})
    for(const int turn:{-32768,-4097,-1,0,17,4095,32767}) {
        st32(context+1156,sprites);
        st32(sprite+148,flips);st16(sprite+132,static_cast<std::uint16_t>(turn));
        Cpu native{};
        set32(native.r[29],sp);set32(native.r[30],context);set32(native.r[20],sprite);
        native.budget=100000;
        start(native,at1_model_transform::identity,true);
        check(select_pose(native),"typed source did not open a populated cel");
        do {
            auto old=native;
            old.f[26]=ld32(0xa76e44);old.f[29]=ld32(0xa76e48);
            old.f[28]=ld32(0xa76e4c);old.f[27]=ld32(0xa76e40);
            original_pose::run(old);
            std::array<Reg128,4> expected;
            std::memcpy(expected.data(),g_ram+sp+64,64);
            std::memset(g_ram+sp+64,0xa7,64);
            const auto pc=project_source_part(native);
            check(pc==old.pc && native.r[21].d[0]==old.r[21].d[0],"typed HSE part changed its image skip or shape");
            if(pc) {
                const auto &local=active(native)->local;
                const bool equal=native.r[22].w[0]==old.r[22].w[0] && native.r[23].w[0]==old.r[23].w[0] &&
                    local.count==old.r[6].w[0] && !std::memcmp(local.corners.data(),expected.data(),local.count*16);
                const auto clocks=project(active(native)->clip,std::span(local.corners).first(local.count)).clocks;
                if(!equal || native.budget+clocks!=old.budget) {
                    std::cerr<<"shape="<<std::hex<<pc<<" turn="<<std::dec<<turn<<" flips="<<flips
                             <<" part="<<ordinal(native)<<" clocks="<<native.budget+clocks<<'/'<<old.budget;
                    for(unsigned vertex=0;vertex<local.count;++vertex)for(unsigned lane=0;lane<4;++lane)
                        if(local.corners[vertex].w[lane]!=expected[vertex].w[lane])
                            std::cerr<<" ["<<vertex<<','<<lane<<"] "<<std::hex<<local.corners[vertex].w[lane]
                                     <<'/'<<expected[vertex].w[lane];
                    std::cerr<<'\n';
                }
                check(equal,"typed HSE local corners differ from original AOT");
                check(native.budget+clocks==old.budget,"typed HSE part changed source-time accounting");
                check(std::all_of(g_ram+sp+64,g_ram+sp+128,[](auto x){return x==0xa7;}),
                      "typed HSE part staged corners on the EE stack");
            }
        } while(advance_pose(native));
        finish(native);
    }
    Cpu native{};
    set32(native.r[29],sp);set32(native.r[30],context);set32(native.r[20],sprite);
    start(native,at1_model_transform::identity,true);
    check(select_pose(native) && current_source(native)->u==250,"published HSE cel missing");
    st16(first,19);
    st16(commands+6,113);
    at1_hse_timeline::publish(descriptor);
    check(current_source(native)->u==250 && current_pose(native)->x==3,"republication altered a suspended cel");
    finish(native);
    start(native,at1_model_transform::identity,true);
    check(select_pose(native) && current_source(native)->u==19 && current_pose(native)->x==113,
          "synthesized HSE publication did not replace its cel and parts");
    finish(native);
}

void verify_hse_transition_witness() {
    namespace scene=at1_scene_capture::actor_scene;
    constexpr unsigned descriptor=0x1d01000,commands=descriptor+0x40,counts=descriptor+0x80,
        parts=descriptor+0xa0,first=descriptor+0xc0,second=first+28,sprite=actor+0x400;
    st8(descriptor,3);st8(descriptor+8,2);
    st32(descriptor+4,commands);st32(descriptor+12,counts);st32(descriptor+16,parts);
    for(unsigned i=0;i<3;++i) {
        st16(commands+10*i,i==0 ? 0 : 1);
        st16(commands+10*i+2,1);
        st16(commands+10*i+6,0);st16(commands+10*i+8,0);
    }
    st8(counts,1);st8(counts+1,1);st32(parts,first);st32(parts+4,second);
    for(const auto address:{first,second}) {
        std::memset(g_ram+address,0,28);
        st16(address+4,address==first ? 128 : 132);st16(address+6,128);
        st16(address+12,8);st16(address+14,8);
        st16(address+24,4096);st16(address+26,4096);
    }
    st32(sprite+8,descriptor);st16(sprite+124,0);st16(sprite+126,0);
    at1_hse_timeline::publish(descriptor);
    const auto &clip=at1_hse_timeline::resolve(descriptor,0);
    const auto old=clip.group(clip[0]),next=clip.group(clip[1]);
    scene::ActorState owner;
    owner.updates=std::make_shared<scene_source::VisualWorldChannel>();
    scene::Parameters a,b;
    a.sx=a.sy=b.sx=b.sy=fp::kOne;a.sprites=b.sprites=true;
    a.part=old->front();a.part.offset=0;b.part=next->front();b.part.offset=0;
    owner.begin_pose(1,a,old,{71,0},sprite,true);
    owner.finish_pose();
    st16(sprite+126,1);
    owner.begin_pose(1,b,next,{71,scene_source::nominal_tick_ns},sprite,true);
    check(owner.edit.adjacent && owner.compatible_cel_part(0,a,b),"adjacent HSE pose lost unique atlas match");
    auto changed=b;changed.part.u=1;
    check(!owner.compatible_cel_part(0,a,changed),"different UV admitted as a compatible HSE cel");
    auto duplicate=std::make_shared<at1_hse_timeline::Group>(*next);duplicate->push_back(next->front());
    owner.edit.group=duplicate;
    check(!owner.compatible_cel_part(0,a,b),"ambiguous repeated atlas cell was matched by ordinal");
    owner.edit.group=next;
    owner.finish_pose();
    st16(sprite+126,0);
    owner.begin_pose(1,a,old,{71,2*scene_source::nominal_tick_ns},sprite,true);
    check(owner.edit.adjacent,"reverse HSE adjacency was not recognized");
    owner.finish_pose();
    owner.begin_pose(1,a,old,{71,2*scene_source::nominal_tick_ns+1},sprite,true);
    check(!owner.edit.adjacent,"held cel was incorrectly treated as a transition");
    owner.finish_pose();
    st16(sprite+126,2);
    owner.begin_pose(1,b,clip.group(clip[2]),{71,3*scene_source::nominal_tick_ns},sprite,true);
    check(!owner.edit.adjacent,"HSE seek across an authored cel was treated as continuous");
    at1_hse_timeline::retire(descriptor);
}

void verify_source_transform() {
    using namespace at1_actor_projection;
    constexpr auto state_sp=sp-0x1000,state_context=context+0x1000,sprite=actor+0x1000;
    const Matrix stored{{{bits(1.05f),bits(-0.2f),bits(0.1f),bits(0)},
                         {bits(0.12f),bits(0.9f),bits(-0.1f),bits(-0.01f)},
                         {bits(0.03f),bits(0.02f),bits(189),bits(0.03f)},
                         {bits(1728),bits(1824),bits(100),bits(1)}}};
    auto active_projection=stored;
    active_projection[3][0]=bits(1724);
    st32(0xa76e40,fp::kOne);
    st8(sprite+130,37);
    const auto model_at=state_context+336;
    auto model=at1_model_transform::identity;
    model[1][0]=bits(0.35f);model[3][1]=bits(-31.25f);model[3][2]=bits(2.5f);
    std::memcpy(g_ram+state_context+144,stored.data(),sizeof stored);
    std::memcpy(g_ram+model_at,model.data(),sizeof model);
    Cpu original_basis{},native_basis{};
    set32(original_basis.r[4],state_context);set32(original_basis.r[5],model_at-2000);
    set32(original_basis.r[13],state_context+208);
    original_hse_basis::publish(original_basis);
    Matrix original_clip;
    std::memcpy(original_clip.data(),original_basis.vu0.vf+20,sizeof original_clip);
    std::memset(g_ram+state_context+208,0xa7,64);
    publish_shared_basis(native_basis,state_context,state_context+144,model_at);
    check(!std::memcmp(native_basis.vu0.vf+20,original_clip.data(),64) &&
          !std::memcmp(g_ram+state_context+208,original_clip.data(),64),"shared HSE author changed its projection");
    for(const auto caller:{0x127ab0u,0x127a58u}) {
        // Effects read the matrix changed by an earlier call. A regular
        // sprite owns the same scale locally without publishing it.
        const auto install=[&](Cpu &cpu,const Matrix &base,const Matrix &active) {
            set32(cpu.r[29],state_sp);set32(cpu.r[30],state_context);set32(cpu.r[5],sprite);set32(cpu.r[20],sprite);
            st32(state_sp+296,caller);st32(state_sp+352,0x1db93c);
            std::memcpy(g_ram+state_context+208,base.data(),sizeof base);
            std::memcpy(cpu.vu0.vf+20,active.data(),sizeof active);
            cpu.vu0.vf[0].w[3]=bits(1);
            cpu.budget=1000;
        };
        auto base=stored;
        auto basis=active_projection;
        for(const auto &[x,y]:{std::pair{1.f,1.f},{1.f,.7f},{-1.25f,1.f},{0.f,-0.f},{1.f,1.f}}) {
            st32(sprite+140,bits(x));st32(sprite+144,bits(y));
            Cpu original{},native{};
            install(original,base,basis);
            original_hse_transform::run(original);
            Matrix expected_transform,expected_context;
            std::memcpy(expected_transform.data(),original.vu0.vf+20,sizeof expected_transform);
            std::memcpy(expected_context.data(),g_ram+state_context+208,sizeof expected_context);
            install(native,base,basis);
            std::memset(g_ram+state_sp,0x85,64);
            begin(native);
            const auto *invocation=active(native);
            check(invocation && invocation->clip==expected_transform,"native HSE scale differs from exact source");
            check(native.budget==original.budget && native.r[5].w[0]==37,"HSE scale changed display ingress");
            check(std::all_of(g_ram+state_sp,g_ram+state_sp+64,[](auto x){return x==0x85;}),
                  "HSE scale wrote temporary matrix");
            if(caller==0x127a58) {
                check(!std::memcmp(g_ram+state_context+208,expected_context.data(),64),"effect scale lost persistent context");
                base=expected_context;basis=expected_transform;
            } else {
                check(!std::memcmp(g_ram+state_context+208,base.data(),64),"normal HSE scale rewrote context");
                check(!std::memcmp(native.vu0.vf+20,basis.data(),64),"normal HSE scale changed the VU0 chart");
            }
            finish(native);
            check(!active(native),"completed HSE invocation kept its transform");
        }
    }
    Cpu first{},second{};
    set32(first.r[29],state_sp);set32(first.r[20],sprite);set32(first.r[30],state_context);
    second=first;set32(second.r[29],state_sp-512);
    start(first,stored,true,13);start(second,active_projection,true,14);
    discard_thread(13);
    check(!active(first) && active(second)->clip==active_projection,"terminating one HSE author retired another transform");
    discard_thread(14);
}

Cpu projected(unsigned continuation, float x, float y, float width=32, float height=48,
              float w=1, unsigned mirror=0) {
    std::memcpy(g_ram, initial.data(), kRamSize);
    source_memory_revision::replace_ram(g_ram);
    std::memset(g_spr, 0x65, kScratchpadSize);
    at1_scene_registry::actors.set(1,actor);
    store(g_ram+sp+296, 0x1b5294u);
    store(g_ram+sp+192, 0u);
    store(g_ram+sp+196, 1u);
    store(g_ram+sp+208, 0u);
    store(g_ram+context, command);
    store(g_ram+command, scratch);
    store(g_ram+command+48, 0u);
    store(g_ram+actor+64+144, std::uint64_t(mirror)<<33);
    store(g_ram+actor+64+8, 0x1c00000u); // initialized animation owner for the retail projector fixture
    std::memset(g_ram+component,0,28);
    store(g_ram+component, std::uint16_t(9));
    store(g_ram+component+2, std::uint16_t(17));
    store(g_ram+component+20, 0u);
    std::memset(g_ram+0xadeae0, 0, 320); // Source texture descriptor zero.
    Cpu c{};
    c.pc=0x128f2c;c.budget=10000;c.r[31].w[0]=continuation;
    c.r[29].w[0]=sp;c.r[30].w[0]=context;c.r[20].w[0]=actor+64;
    c.r[19].w[0]=component;c.r[21].w[0]=0;c.r[22].w[0]=32;c.r[23].w[0]=48;
    c.r[4].w[0]=sp+128;c.r[5].w[0]=sp+64;c.r[6].w[0]=continuation==0x127e40?2:4;
    c.vu0.vf[0].w[3]=bits(1);
    c.vu0.vf[20].w[0]=bits(1);c.vu0.vf[21].w[1]=bits(1);c.vu0.vf[22].w[2]=bits(1);
    c.vu0.vf[23].w[0]=bits(1728);c.vu0.vf[23].w[1]=bits(1824);
    c.vu0.vf[23].w[2]=bits(100);c.vu0.vf[23].w[3]=bits(w);
    std::memcpy(g_ram+context+208, &c.vu0.vf[20], 64);
    for (unsigned i=0;i<c.r[6].w[0];++i) {
        const bool right=c.r[6].w[0]==2 ? i==1 : i==1 || i==2;
        const bool bottom=c.r[6].w[0]==2 ? i==1 : i>=2;
        const unsigned p=sp+64+i*16;
        store(g_ram+p,bits(x+(right?width:0)));store(g_ram+p+4,bits(y+(bottom?height:0)));
        store(g_ram+p+8,bits(0));store(g_ram+p+12,bits(1));
    }
    auto projected_source=c;
    original_projector::run(projected_source); // raw packet oracle
    start_test_projection(c);
    st16(component+12,32);st16(component+14,48);
    fixture_pose(c);
    fixture_projection(c);
    check(c.pc==continuation && c.r[2].d[0]==projected_source.r[2].d[0],
        "native projector continuation and classic admission");
    material_calls=0;
    return c;
}

bool decision(const Cpu &c, unsigned continuation) {
    const Cpu before=c;
    std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize), spr(g_spr,g_spr+kScratchpadSize);
    const bool visible=at1_widescreen::session().native_sprite_visible(c,continuation);
    check(!std::memcmp(&before,&c,sizeof c),"predicate changed source CPU");
    check(!std::memcmp(ram.data(),g_ram,kRamSize),"predicate changed source RAM");
    check(!std::memcmp(spr.data(),g_spr,kScratchpadSize),"predicate changed scratchpad");
    return visible;
}

std::vector<std::uint8_t> packet(unsigned continuation) {
    const unsigned size=continuation==0x127e40?112:176;
    return {g_spr+256,g_spr+256+size};
}

void verify_battle_camera_fit() {
    namespace body=at1_scene_capture::battle_body;
    constexpr unsigned owner=0x1400000, registry=0xc265e0, animations=0x1680000;
    constexpr unsigned rows=0x1690000, allocations=0x16a0000, source=0x16b0000;
    constexpr unsigned view_at=context+80, model_view=0xc268b0, model_projection=0xc26870;
    constexpr unsigned ally=owner+body::first, enemy=ally+body::stride;
    constexpr scene_source::Matrix view{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    constexpr scene_source::Matrix projection{{{1024,0,0,0},{0,1024,0,0},{2048,2048,-126,1},{0,0,4168076,0}}};
    auto &wide=at1_widescreen::session();
    const auto write_scene=[&](float ally_x,float enemy_x) {
        std::memcpy(g_ram+view_at,view.data(),sizeof view);
        std::memcpy(g_ram+context+144,projection.data(),sizeof projection);
        std::memcpy(g_ram+model_projection,projection.data(),sizeof projection);
        st32(ally+29968,bits(ally_x));
        st32(enemy+29968,bits(enemy_x));
    };
    st32(0x863dd0,owner);
    st32(owner,context);
    st64(sp+184,0x1cf6b0);
    st16(registry,2);
    st32(registry+4,animations);st32(registry+8,rows);st32(registry+12,allocations);st16(registry+16,1);
    st8(animations,2);st32(animations+4,source+12);st8(animations+8,2);
    st32(animations+12,rows+516);st32(animations+16,rows+4);
    st32(allocations,source);
    constexpr unsigned first=source+36, second=first+28;
    st32(rows+4,first);st32(rows+8,second);st8(rows+516,1);st8(rows+517,1);
    std::memcpy(g_ram+source,"HSE",3);
    st8(source+3,2);st8(source+4,2);st16(source+8,2);
    st16(source+22,1);st8(source+32,1);st8(source+33,1);
    for(const auto part:{first,second}) {
        st16(part+4,part==first?112:120);
        st16(part+6,104);st16(part+12,part==first?32:24);st16(part+14,48);
        st16(part+24,4096);st16(part+26,4096);
    }
    for(const auto a:{ally,enemy}) {
        st32(a+32,a==enemy);st8(a+8,1);st8(a+35817,1);
        for(unsigned offset:{12u,16u,20u,24u}) st32(a+offset,bits(1));
        st32(a+29976,bits(1024));st32(a+29980,bits(1));
        const auto sprite=a+body::sprite_at;
        st64(sprite-16+184,1ull<<48);
        st32(sprite+8,animations);st16(sprite+52,21);st32(sprite+116,0x80808080);st16(sprite+122,2);
    }
    Cpu c{};set32(c.r[20],view_at);set32(c.r[23],owner);set32(c.r[29],sp);set32(c.r[30],context);
    set32(c.r[18],0x1780000);
    const auto compare=[&](int w,int h,float ally_x,float enemy_x,float expected) {
        ::at1::camera::publish_x_scale(::at1::camera::x_scale({w,h}));
        check(wide.begin_frame(++frame),"battle camera frame");
        write_scene(ally_x,enemy_x);
        const std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);
        auto original=c,native=c;
        original_battle_view::run(original);
        const std::vector<std::uint8_t> stock(g_ram,g_ram+kRamSize);
        std::memcpy(g_ram,before.data(),kRamSize);
        native_battle_view::run(native);
        const auto x=std::bit_cast<float>(ld32(view_at+48));
        check(std::abs(x-expected)<0.001f,"battle camera did not produce the smallest safe pan");
        check(ld32(model_view+48)==bits(x),"battle actors and arena received different view translations");
        check(ld32(context+960+12*4)==ld32(0xc26930+12*4),"body and arena projected to different X");
        check(ld32(enemy+29968)==bits(enemy_x) && ld32(ally+29968)==bits(ally_x),"battle camera altered positions");
        if(expected==0)
            check(!std::memcmp(stock.data(),g_ram,kRamSize)&&!std::memcmp(&original,&native,sizeof native),
                  "already-safe/authored battle camera did not preserve the exact source result");
        else {
            const auto view_x=std::bit_cast<float>(ld32(context+960+48));
            const auto left=::at1::camera::project_x(320.+enemy_x-16+view_x/1024,640,
                                                     ::at1::camera::active_x_scale());
            check(left>=0.99 && left<=1.01,"corrected source projection still clips the enemy");
        }
        wide.finish_frame(frame);
    };
    compare(4,3,240,-394,0);
    compare(16,9,240,-394,0);
    compare(16,10,240,-394,27.2f);
    st16(enemy+body::sprite_at+126,1);
    compare(16,10,240,-394,27.2f); // A narrower idle cel cannot nudge the scene camera.
    st16(enemy+body::sprite_at+126,0);
    compare(16,10,240,-446,79.2f); // Camera travel follows the roster, beyond the render side apron.
    compare(16,10,408,-394,0);
    compare(16,10,408,-365,0); // Keep the authored view when only the party reaches an edge.
    constexpr auto enemy_body=enemy+body::sprite_at-16;
    st64(enemy_body+184,0);
    compare(16,10,240,-394,0); // Body disabled by the same draw owner.
    st64(enemy_body+184,1ull<<48);
    st32(enemy_body+180,1);
    compare(16,10,240,-394,0); // The actor is drawing an effect through a different owner.
    st32(enemy_body+180,0);
    st16(first+4,144);st16(second+4,152);
    compare(16,10,240,-394,0); // A changed source lease no longer crosses the edge.
    ::at1::camera::publish_x_scale(.75f);
}

// v61 stored a committed effect and the exact suspended retail writer. The
// host retired material tails only when resuming this saved continuation.
at1_effect_graph_cut::Snapshot committed_root(const Cpu &c, at1_effect_graph_cut::Author author) {
    namespace cut = at1_effect_graph_cut;
    check(cut::can_begin(c, author), "invalid source owner for saved effect");
    const auto stack = c.r[29].w[0];
    return {true, stack, c.r[16].w[0], ld64(stack+8), 1, 0, 0, 0,
            unsigned(cut::detail::eligible_route(c, author)), c.r[31].w[0]};
}
void resume_committed(at1_effect_graph_cut::Snapshot checkpoint, Cpu &c) {
    namespace cut = at1_effect_graph_cut;
    checkpoint.next_pc = c.pc;
    checkpoint.next_sp = c.r[29].w[0];
    checkpoint.next_ra = c.r[31].d[0];
    cut::restore(checkpoint, c);
    cut::before_dispatch(c, checkpoint.guest, false);
    check(cut::pending(), "saved effect owner did not resume");
}

void verify_effect_sources() {
    namespace cut=at1_effect_graph_cut;
    constexpr unsigned object=actor+64,writer=0xade9c0,resource=0x1680000,slot=17,owner=0x1660000;
    const auto setup=[&] {
        std::memset(g_ram+object,0,160);std::memset(g_ram+resource,0,128);
        st32(object+8,resource);st32(resource+4,resource+32);st32(resource+12,resource+48);
        st32(resource+16,resource+64);st32(resource+64,component);
        st16(resource+32,0);st16(resource+38,0);st16(resource+40,0);st8(resource+48,1);
        st16(object+52,slot);st16(object+124,0);st16(object+126,0);
        st32(object+116,0x80808080);st8(object+130,7);st8(object+131,1);st32(object+140,bits(1));st32(object+144,bits(1));
        st16(component,11);st16(component+2,17);st16(component+4,128);st16(component+6,128);
        st32(component+8,0);st16(component+12,32);st16(component+14,48);st16(component+16,0);
        st32(component+20,0);st16(component+24,4096);st16(component+26,4096);
        st32(0xadeae0+320*slot,0);st32(0xadeae0+320*slot+4,0);st16(0xadeae0+320*slot+16,8);
        st16(0xadeae0+320*slot+304,2);st16(0xadeae0+320*slot+306,2);st32(0xc26534,7);
        st64(0xadeae0+320*slot+32,0x2000000400000000ull|(0x14ull<<20)|(2ull<<51)|(1ull<<55)|(3ull<<56));
        st32(writer,scratch);st32(writer+4,scratch);st32(writer+48,0);st32(context,writer);st32(context+1156,1);
        boundaries.clear();material_tails.clear();material_calls=0;
    };
    setup();Cpu original{};original.pc=0x126328;original.budget=1000000;
    set32(original.r[4],object);set32(original.r[29],sp);set32(original.r[31],0xdeadbeef);
    original_hse::run(original);check(original.pc==0xdeadbeef,"original HSE source returned");
    const auto expected_policy=ld64(scratch+16)&scene_source::material_texture_fields;
    const auto packet = ld32(writer) - 112; // retail two-vertex HSE rectangle
    std::array<std::uint32_t, 28> words{};
    for (unsigned i=0; i<words.size(); ++i) words[i] = ld32(packet + i*4);
    setup();
    static std::vector<screen_source::Draw> shapes;
    shapes.clear();
    const auto previous = screen_source::submit.exchange(+[](Cpu &, const screen_source::Draw &draw) {
        shapes.push_back(draw);
        return true;
    });
    Cpu live{};
    live.pc = 0x126328; live.budget = 1000000;
    set32(live.r[4], object); set32(live.r[29], sp); set32(live.r[31], 0xdeadbeef);
    std::fill(g_spr, g_spr+kScratchpadSize, 0xa5);
    resident_hse::run(live);
    screen_source::submit.store(previous);
    check(live.pc==original.pc && shapes.size()==1, "live HSE did not return one completed draw");
    const auto &draw = shapes.front();
    check(draw.topology==scene_source::WorldTopology::rectangle && draw.count==2 && draw.textured &&
          draw.texture.tex0==ld64(0xadeae0+320*slot+32), "live HSE source material or topology changed");
    const auto rgba = (words[8]&255) | ((words[9]&255)<<8) | ((words[10]&255)<<16) | ((words[11]&255)<<24);
    for (unsigned i=0; i<draw.count; ++i) {
        const auto &v=draw.vertices[i]; const auto *retail=words.data()+12+8*i;
        check(v.u==(retail[0]&16383) && v.v==(retail[1]&16383) && v.x==(retail[4]&65535) &&
              v.y==(retail[5]&65535) && v.z==((retail[6]>>4)&0xffffff) &&
              v.fog==std::uint8_t(retail[7]>>4) && v.rgba==rgba, "live HSE geometry differs from retail packet");
    }
    check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}), "live HSE wrote a retired packet");
    for(bool projected:{false,true})for(bool yielding:{false,true}) {
        setup();const auto root=projected ? sp+560 : sp+128;
        st32(owner+8,object);st32(owner+20,0);st32(owner+24,0);st32(owner+36,0);st64(owner+256,0x500);
        st64(root+8,0x1db8e8);
        Cpu c{};c.budget=1000000;set32(c.r[16],owner);set32(c.r[4],object);set32(c.r[5],1);
        set32(c.r[29],root);set32(c.r[31],0x17f190);
        cut::cancel();at1_geometry::world_material.store(&world_material);
        {
            const auto checkpoint = committed_root(c, cut::Author::plain);
            const auto wrapper=projected ? sp+432 : sp;
            st64(wrapper+32,owner);st64(wrapper+104,0x17f190);
            set32(c.r[29],sp);set32(c.r[4],object);set32(c.r[31],0x179bc4);
            if(projected) {
                set32(c.r[20],object);set32(c.r[19],component);set32(c.r[30],context);
                st64(sp+296,0x127a58);st64(sp+352+72,0x179a80);st32(sp+208,0);
                start_test_projection(c);fixture_pose(c);
                at1_geometry::world_material.store(nullptr);
                set32(c.r[22],65);set32(c.r[23],91);
                check(!cut::projected_hse_prepare(c) && c.r[22].d[0]==65 && c.r[23].d[0]==91,
                      "an unclaimed effect must preserve the source registers");
                at1_geometry::world_material.store(world_material);
            }
            std::fill(g_spr,g_spr+1024,0xa5);st32(writer,scratch+16);pause_material=yielding;
            c.pc=projected ? 0x127ca4 : 0x126328;
            resume_committed(checkpoint, c);
            if(projected)resident_effect::run(c);else resident_hse::run(c);
            if(yielding) {
                check(c.pc==(0x10d954u|kUnwind) && material_tails.empty(),"HSE must wait for its source image");
                if(projected)check(c.r[22].d[0]==32 && c.r[23].d[0]==48,
                                   "projected effect texture callback lost the source part dimensions");
                st8(object+130,9); // The earlier source selector write is already complete.
                cut::cancel(); // saved guest phase, no host continuation after load
                c.pc=c.r[31].w[0];
                if(projected)resident_effect::run(c);else resident_hse::run(c);
            }
            check(material_tails.size()==1,"HSE publishes one material after its source image is ready");
            const auto &tail=material_tails.front();
            const auto &policy=tail.values.contexts[0];
            check(policy.fields==scene_source::WorldMaterialContext::texture &&
                  policy.texture_mask==scene_source::material_texture_fields &&
                  policy.texture_value==expected_policy && policy.replaces_image,
                  "HSE inherited texture policy changed");
            check(tail.image_source==scene_source::ImageSource{0xadeae0+320*slot,0,0},
                  "HSE material must retain its manager-owned source resource");
            check(tail.palette_source.image==scene_source::ImageSource{0xadeae0+320*slot,1,2} &&
                  tail.palette_source.row==7 && tail.palette_source.first==48 && tail.palette_source.count==16 &&
                  tail.palette_source.order==scene_source::PaletteSource::Order::linear,
                  "HSE material captures the completed source palette selection across a yield");
            check(std::all_of(g_spr,g_spr+1024,[](auto byte){return byte==0xa5;}),"HSE generated a replaced vertex packet");
            check(boundaries.back()==0x10000000u &&
                  std::find(boundaries.begin(),boundaries.end(),0x10d954)!=boundaries.end(),
                  "HSE typed material state must follow image readiness");
            check(ld32(writer)==scratch+16 && !ld32(writer+48),"HSE must not access the retired writer");
        }
        at1_geometry::world_material.store(nullptr);cut::cancel();
    }
}

void verify_surface_sources() {
    namespace cut=at1_effect_graph_cut;
    constexpr unsigned object=actor+64,writer=0xade9c0,owner=0x1660000,gp=0x100000;
    std::memcpy(g_ram,initial.data(),kRamSize);
    const auto prepare=[&](Cpu &c,unsigned kind,bool half) {
        const bool wave=kind>=2;
        const auto root=sp+128+(wave ? 1456 : 0);
        std::memset(g_ram+object,0,160);std::memset(g_ram+owner,0,264);
        st32(object+116,0x53627f11);st32(object+140,bits(1));st32(object+144,bits(1));st32(object+148,32);
        st32(owner+8,object);st32(owner+20,wave ? (kind==2 ? 4 : 17) : 0);
        st64(owner+256,wave ? cut::observed_flags : 0x500);
        st64(root+8,0x1db8e8);st32(context,writer);st32(writer,scratch+16);st32(writer+4,scratch);st32(writer+48,1);
        st16(gp-26614,256);st16(gp-26612,256);st8(gp-26615,half);
        set32(c.r[16],owner);set32(c.r[4],wave ? owner : object);set32(c.r[5],wave ? kind==3 : 1);
        set32(c.r[29],root);set32(c.r[31],wave ? 0x17f24c : 0x17f190);set32(c.r[28],gp);c.budget=100000;
        boundaries.clear();material_tails.clear();material_calls=0;
        cut::cancel();at1_geometry::world_material.store(world_material);
    };
    for(unsigned kind=0;kind<4;++kind)for(bool half:{false,true}) {
        Cpu c{};prepare(c,kind,half);
        const auto caller=kind==0 ? 0x179d14 : kind==1 ? 0x179d30 : kind==2 ? 0x17b07c : 0x17b0c0;
        const auto entry=kind==0 ? 0x17b454 : kind==1 ? 0x17b6cc : kind==2 ? 0x17bb2c : 0x17bf44;
        const auto checkpoint = committed_root(c, kind<2 ? cut::Author::plain : cut::Author::wave);
        st64(sp+32,owner);st64(sp+104,kind<2 ? 0x17f190 : 0x17e7ac);
        if(kind>=2) { st64(sp+128+1440,0x17f24c);st64(sp+128+1408,owner); }
        set32(c.r[29],sp);set32(c.r[5],object);c.r[6].d[0]=0x2000000400200000ull;
        set32(c.r[7],kind==1 ? 19 : 0);set32(c.r[31],caller);
        if(half) renderer::authored_scene::invalidate_layout();
        c.pc=entry;
        const auto vu=c.vu0;const auto selected=at1_surface_source::snapshot();
        std::fill(g_spr,g_spr+kScratchpadSize,0xa5);
        resume_committed(checkpoint, c);
        resident_surface::run(c);
        check(c.pc==unsigned(caller) && c.r[29].w[0]==sp,"private graph must preserve caller continuation");
        check(material_tails.empty(),"private graph must not publish a nonexistent public texture");
        check(!std::memcmp(&vu,&c.vu0,sizeof vu),"private graph repeated its source projector");
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}),"private graph emitted retired output");
        check(at1_surface_source::snapshot().surface==selected.surface,"private graph changed public texture selection");
        cut::cancel();
    }
    {
        Cpu c{};prepare(c,0,false);st32(writer,scratch);st32(writer+48,0);
        const auto checkpoint = committed_root(c, cut::Author::plain);
        st64(sp+32,owner);st64(sp+104,0x17f190);
        set32(c.r[29],sp);set32(c.r[4],writer);set32(c.r[5],0x1234);set32(c.r[31],0x179b38);c.pc=0x17b1dc;
        const auto saved16=c.r[16].d[0],saved17=c.r[17].d[0],saved18=c.r[18].d[0];
        resume_committed(checkpoint, c);
        std::fill(g_spr,g_spr+kScratchpadSize,0xa5);resident_clear::run(c);
        check(c.pc==0x179b38 && c.r[29].w[0]==sp && c.r[16].d[0]==saved16 && c.r[17].d[0]==saved17 && c.r[18].d[0]==saved18,
              "clear must preserve source callee state");
        check(!material_calls && material_tails.size()==1,"private clear must publish only inherited policy");
        check(ld32(writer)==scratch && !ld32(writer+48),"private clear modified retired writer state");
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}),"private clear emitted old setup output");
        const auto &policy=material_tails.front().values.contexts[0];
        const auto &values=material_tails.front().values;
        check(policy.test_value==0x30000 && policy.fields==scene_source::WorldMaterialContext::test,
              "private clear inherited test changed");
        check(values.fields==(scene_source::WorldMaterialValues::color_clamp|scene_source::WorldMaterialValues::dither) &&
                  values.color_clamp_value==1 && values.dither_value==1,
              "private clear inherited global policy changed");
        check(boundaries==std::vector<unsigned>{0x10000000},"private clear dispatched an old graphics helper");
        cut::cancel();
    }
    at1_geometry::world_material.store(nullptr);
}

void verify_motion() {
    namespace scene=at1_scene_capture::actor_scene;
    // Slot zero belongs to the singleton glyph cache; this actor owns a
    // normal texture-manager image and its independently uploaded palette.
    constexpr unsigned image_slot=23,image_descriptor=0xadeae0+320*image_slot;
    at1_scene_capture::configure(motion_number);
    at1_geometry::world_submit.store(world_submit);at1_geometry::world_retire.store(world_retire);
    std::memcpy(g_ram,initial.data(),kRamSize);
    std::memset(g_spr,0x65,kScratchpadSize);
    at1_scene_registry::actors.clear();
    at1_scene_registry::actors.set(1,actor);
    store(g_ram+sp+296,std::uint64_t(0x127ab0));
    store(g_ram+sp+352,std::uint64_t(0x1b5294));
    store(g_ram+sp+192,0u);store(g_ram+sp+196,1u);store(g_ram+sp+208,0u);
    store(g_ram+sp+200,17u);store(g_ram+sp+204,9u);
    store(g_ram+context,command);store(g_ram+context+1156,1u);
    std::memset(g_ram+actor+64,0,160);
    store(g_ram+actor+64+8,0x1c00000u);
    st16(actor+64+52,image_slot);
    store(g_ram+actor+64+116,0x80808080u);
    store(g_ram+actor+64+140,bits(1));store(g_ram+actor+64+144,bits(1));
    std::memset(g_ram+component,0,28);
    store(g_ram+component,std::uint16_t(9));store(g_ram+component+2,std::uint16_t(17));
    store(g_ram+component+4,std::int16_t(128));store(g_ram+component+6,std::int16_t(128));
    store(g_ram+component+12,std::uint16_t(32));store(g_ram+component+14,std::uint16_t(48));
    store(g_ram+component+24,std::int16_t(4096));store(g_ram+component+26,std::int16_t(4096));
    std::memset(g_ram+image_descriptor,0,320);store(g_ram+image_descriptor+32,0x20157c85ddb09d00ull);
    st16(image_descriptor+16,4);st16(image_descriptor+304,2);st16(image_descriptor+306,2);
    scene_source::Camera camera;
    camera.identity=1;camera.generation=1;camera.sample=1;
    camera.view={{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    camera.projection=camera.view;camera.axes={{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
    camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
    std::memcpy(g_ram+context+80,camera.view.data(),64);std::memcpy(g_ram+context+144,camera.projection.data(),64);
    std::memcpy(g_ram+context+336,camera.axes.data(),48);
    field_camera::current_epoch();field_camera::cameras[0]={context,1,camera};
    field_camera::cameras[0].visual.publish(camera);
    std::memset(g_ram+sp+64,0xa5,128);
    const auto source_bytes=std::vector<std::uint8_t>(g_ram+sp+64,g_ram+sp+192);
    const auto scratch_bytes=std::vector<std::uint8_t>(g_spr,g_spr+kScratchpadSize);
    std::memset(g_ram+context+64,0x7f,16);
    std::memset(g_ram+at1_scene_capture::kOriginAddress,0,16);
    std::memset(g_ram+actor+400,0,16);
    scene_source::Vector field_anchor{80,96,100,1};
    auto field_turn=[&] {
        std::memcpy(g_ram+actor+96,field_anchor.data(),16);
        Cpu producer{};
        set32(producer.r[29],sp+368);set32(producer.r[18],context);set32(producer.r[19],actor);
        check(at1_actor_projection::begin_field_turn(producer),"fixture did not author an ordinary field turn");
    };
    auto run=[&](float x,bool yielding=false,bool restored=false) {
        ++motion_frame;world_draws.clear();boundaries.clear();material_calls=0;
        field_anchor[0]=x;
        field_turn();
        // Old cursor values cannot affect native publication. Resource
        // readiness, including a real callback yield, still orders the draw.
        store(g_ram+command,scratch+16);store(g_ram+command+4,scratch);store(g_ram+command+48,1u);
        Cpu c{};c.pc=0x127ca4;c.budget=10000;c.r[29].w[0]=sp;c.r[30].w[0]=context;
        c.r[20].w[0]=actor+64;c.r[19].w[0]=component;
        start_test_projection(c);fixture_pose(c);
        st16(actor+64+52,0xffff);
        set32(c.r[22],65);set32(c.r[23],91);
        check(!scene::prepare(c) && c.r[22].d[0]==65 && c.r[23].d[0]==91,
              "a declined field part must leave the texture registers alone");
        st16(actor+64+52,image_slot);
        pause_material=yielding;motion_actor::run(c);
        if(yielding) {
            check(world_draws.empty() && c.pc==(0x10d954u|kUnwind),"a yielded image callback must not publish out of order");
            check(c.r[22].d[0]==32 && c.r[23].d[0]==48,
                  "field texture callback lost the source part dimensions");
            if(restored) {
                scene_source::world_epoch.fetch_add(1);
                at1_scene_capture::retire_for_guest_reset();
                check(scene::active(c) && !scene::pending.stack,"saved HSE phase must survive host scene reset");
                set32(c.r[22],17);set32(c.r[23],23);
                scene::restore(c);
                check(c.r[22].d[0]==17 && c.r[23].d[0]==23,
                      "rebuilding the native material must preserve the guest loader registers");
            }
            c.pc=c.r[31].w[0];motion_actor::run(c);
        }
        check(material_calls==1,"world actor retains the original image callback");
        check(boundaries==std::vector<unsigned>({0x10d954,0x127ee0}),"world actor image/publication order");
        check(world_draws.size()==1 && !scene::active(c),"world actor owns exactly one source part");
        check(ld32(command)==scratch+16 && ld32(command+48)==1,"world actor must not access the retired writer");
        check(std::equal(source_bytes.begin(),source_bytes.end(),g_ram+sp+64),"world actor prepared/projected scratch again");
        check(std::equal(scratch_bytes.begin(),scratch_bytes.end(),g_spr),"world actor wrote a GIF draw");
        return world_draws.front();
    };
    const auto first=run(80),moved=run(83,true);
    check(first.geometry==moved.geometry && first.instance==moved.instance && first.lifetime==moved.lifetime,
          "camera/actor movement must retain the same mesh and allocation identity");
    check(first.anchor[0]+3==moved.anchor[0] && first.model==moved.model &&
          first.uv_transform==moved.uv_transform,"movement changes only instance placement");
    check(first.tex0==0x20157c85ddb09d00ull && first.prim==0x156,"original HSE material and primitive");
    check(first.image_source==scene_source::ImageSource{image_descriptor,0,0} && moved.image_source==first.image_source,
          "actor movement must retain the manager-owned image resource");
    check(first.palette_source.image==scene_source::ImageSource{image_descriptor,1,2} &&
          first.palette_source.count==256 && first.palette_source.order==scene_source::PaletteSource::Order::index8 &&
          moved.palette_source==first.palette_source,"actor movement retains its selected palette asset");
    store(g_ram+image_descriptor+32,0x20157c85ddb09c00ull);
    const auto relocated=run(83);
    check(relocated.image_source==first.image_source && relocated.tex0!=first.tex0 &&
          first.tex0==0x20157c85ddb09d00ull,
          "GS placement changes must not replace the actor's source image resource");
    check(std::uint32_t(first.resource)==actor,"actor GPU alias must retire with its source allocation");
    at1_scene_capture::retire_for_guest_reset(false);
    const auto saved=run(83);
    check(saved.geometry==first.geometry && saved.instance==first.instance && saved.lifetime==first.lifetime,
          "saving must retain the resident actor identity");
    store(g_ram+actor+64+119,std::uint8_t(64));const auto faded=run(84);
    check(faded.geometry==first.geometry && faded.tint==0x40808080u,"fade must only update material tint");
    store(g_ram+component,std::uint16_t(11));const auto cel=run(85);
    check(cel.geometry==first.geometry && cel.instance==first.instance && cel.uv_transform[2]==11,
          "animation cel changes UV parameters while retaining the mesh");
    // Independent existing HSE source math is the local transform oracle.
    for(unsigned mirror=0;mirror<4;++mirror)for(int rotation:{0,137,4095}) {
        store(g_ram+actor+64+148,mirror<<1);store(g_ram+actor+64+132,std::int16_t(rotation));
        store(g_ram+actor+64+134,std::int16_t(3));store(g_ram+actor+64+136,std::int16_t(-7));
        const auto draw=run(86);
        ::at1::hse_source::Pose pose;pose.x=17;pose.y=9;
        ::at1::hse_source::Part part;part.u=11;part.v=17;part.width=32;part.height=48;
        part.x=128;part.y=128;part.x_scale=part.y_scale=4096;
        ::at1::effect_recipe::Actor actor;actor.rotation=std::int16_t(rotation);actor.flags=mirror<<1;
        actor.pivot_x=3;actor.pivot_y=-7;
        const auto reference=::at1::effect_recipe::detail::projected_hse_instance(pose,part,actor,true,::at1::effect_trig::source);
        check(bool(reference),"original HSE local oracle");
        for(unsigned i=0;i<draw.geometry->count;++i) {
            const auto &v=draw.geometry->vertices[i].local;
            const float x=draw.model[0][0]*v[0]+draw.model[1][0]*v[1]+draw.model[3][0];
            const float y=draw.model[0][1]*v[0]+draw.model[1][1]*v[1]+draw.model[3][1];
            const float expected_x=reference->x[0]+reference->x[1]*v[0]+reference->x[2]*v[1];
            const float expected_y=reference->y[0]+reference->y[1]*v[0]+reference->y[2]*v[1];
            check(std::abs(x-expected_x)<0.00003f && std::abs(y-expected_y)<0.00003f,
                  "world actor affine transform changed source HSE corners");
        }
    }
    const auto prior=run(87);const auto retired_count=retired_actors.size();
    at1_scene_registry::actors.set(1,actor);const auto reused=run(88);
    check(prior.instance!=reused.instance && prior.geometry==reused.geometry,"registry reuse replaces instance identity, retaining immutable resource");
    check(retired_actors.size()==retired_count+1 && retired_actors.back()==std::pair<unsigned,unsigned>{actor,432},
          "registry reuse must retire the old GPU allocation");
    const auto restored=run(89,true,true);
    check(restored.geometry==reused.geometry && restored.lifetime!=reused.lifetime && restored.instance!=reused.instance,
          "saved material continuation must republish source into the restored scene lifetime");
    check(restored.anchor[0]==89 && restored.model==reused.model,
          "restored material continuation must retain exact source transforms");
    // Execute the authenticated multi-part owner and its real epilogue.
    // The movie/effect and paused cold-resource paths above use the original
    // part continuation. Warm actors submit their whole authored order.
    at1_geometry::world_actor_submit.store(world_actor_pose);
    at1_tim2_transfer::submit.store(accept_upload);
    constexpr unsigned part_size=28, other=image_descriptor+320;
    st32(sp+196,3u);
    st16(actor+64+54,static_cast<std::uint16_t>(-1));
    st16(actor+64+56,image_slot+1);
    st8(actor+64+131,0); // Keep the material-restore callback in the epilogue.
    st16(actor+64+132,0);
    st32(actor+64+148,0);
    for(unsigned i=1;i<3;++i) {
        std::memcpy(g_ram+component+i*part_size,g_ram+component,part_size);
        st16(component+i*part_size,11u+i);
        st32(component+i*part_size+20,(i<<14)|256u);
    }
    std::memset(g_ram+other,0,320);
    st64(other+32,0x20357c85ddb09d00ull);
    st16(other+16,4);st16(other+304,3);st16(other+306,3);
    const auto publish_textures=[](unsigned descriptor,unsigned bank) {
        const std::array<std::uint8_t,4> image{};
        const std::array<std::uint8_t,1024> palette{};
        Cpu cpu{};
        check(at1_tim2_transfer::publish(cpu,command,{{descriptor,0,0},1,1,0,image}),
              "actor image publication failed");
        check(at1_tim2_transfer::publish(cpu,command,{{descriptor,1,bank},16,16,0,palette}),
              "actor palette publication failed");
    };
    publish_textures(image_descriptor,2);
    publish_textures(other,3);
    auto run_actor=[&](bool warm,std::vector<unsigned> expected_cold={}) {
        ++motion_frame;material_calls=0;boundaries.clear();world_draws.clear();
        st32(sp+208,0);
        st64(sp+296,0x127ab0);
        field_turn();
        Cpu c{};
        c.pc=0x127ca4;c.budget=10000;
        set32(c.r[29],sp);set32(c.r[30],context);
        set32(c.r[20],actor+64);set32(c.r[19],component);
        start_test_projection(c);fixture_pose(c);
        const auto before=actor_rosters.size();
        warm_actor::run(c);
        check(c.pc==0x127ab0 && c.r[29].w[0]==sp+352,
              "actor must return through the original epilogue");
        check(!scene::active(c) && ld64(sp+216)==0,"whole actor left a pending part continuation");
        check(std::equal(scratch_bytes.begin(),scratch_bytes.end(),g_spr),"actor pose emitted retired geometry");
        if(warm) {
            check(actor_rosters.size()==before+1 && world_draws.empty(),"warm actor published individual parts");
            check(material_calls==1 && boundaries==std::vector<unsigned>{0x128740,0x10ecdc},
                  "warm actor changed the material restore order");
            check(actor_frame==motion_frame && actor_camera,"actor must carry the game frame and independent camera");
        } else {
            check(actor_rosters.size()==before && world_draws.size()==2,
                  "uncommitted actor texture was included in a batch");
            check(boundaries==expected_cold,"cold actor changed image, palette or restore ordering");
        }
        return c.budget;
    };
    at1_geometry::world_actor_submit.store(nullptr);
    const auto unbatched_budget=run_actor(false,{0x127ee0,0x127ee0,0x10ecdc});
    const auto unbatched_pose=world_draws;
    at1_geometry::world_actor_submit.store(world_actor_pose);
    check(run_actor(true)==unbatched_budget,"actor batching changed the authored guest instruction charge");
    const auto warm_pose=actor_rosters.back();
    const auto warm_placement=actor_placements.back();
    const auto warm_camera=actor_camera;
    check(warm_pose->size()==2 && warm_pose->at(0)->uv_transform[2]==11 &&
          warm_pose->at(1)->uv_transform[2]==13 && warm_pose->at(0)->image_source.object==image_descriptor &&
          warm_pose->at(1)->image_source.object==other && warm_pose->at(1)->actor_opacity==96,
          "warm actor reordered parts or changed their authored state");
    for(unsigned i=0;i<warm_pose->size();++i) {
        auto batched=*warm_pose->at(i);
        scene_source::apply_actor_pose(batched,warm_placement);
        const auto &unbatched=unbatched_pose[i];
        check(batched.instance==unbatched.instance && batched.resource==unbatched.resource &&
              batched.geometry==unbatched.geometry && batched.model==unbatched.model &&
              batched.anchor==unbatched.anchor && batched.billboard==unbatched.billboard &&
              batched.tint==unbatched.tint && batched.tex0==unbatched.tex0 &&
              batched.palette_source==unbatched.palette_source,
              "native pose publication differs from the original per-part native output");
    }
    ++field_camera::cameras[0].camera.sample;
    run_actor(true);
    check(actor_rosters.back()==warm_pose && actor_camera!=warm_camera &&
          actor_camera->sample==warm_camera->sample+1 && actor_frame!=actor_camera->sample,
          "camera-only movement must reuse the complete immutable pose");
    const scene_source::Vector moved_anchor{92.f,100.f,101.f,1.f};
    auto moved_billboard=warm_placement.billboard;
    moved_billboard[0][0]=-.5f;
    field_anchor=moved_anchor;
    std::memcpy(g_ram+context+336,moved_billboard.data(),sizeof moved_billboard);
    constexpr std::uint32_t moved_color=0x60112233u;
    st32(actor+64+116,moved_color);
    run_actor(true);
    const auto moved_placement=actor_placements.back();
    check(actor_rosters.back()==warm_pose && moved_placement.anchor==moved_anchor &&
          moved_placement.billboard==moved_billboard && moved_placement.rgba==moved_color &&
          warm_placement.anchor!=moved_anchor && warm_placement.rgba!=moved_color,
          "movement, orientation and tint must be one pose update on the same roster");
    auto moved_front=*warm_pose->at(0),moved_back=*warm_pose->at(1);
    scene_source::apply_actor_pose(moved_front,moved_placement);
    scene_source::apply_actor_pose(moved_back,moved_placement);
    check(moved_front.tint==moved_color && moved_back.tint==0x48112233u &&
          moved_front.anchor==moved_anchor && moved_back.billboard==moved_billboard,
          "actor-level tint and body basis changed part opacity or orientation");
    st16(component+2*part_size,15);
    run_actor(true);
    const auto advanced=actor_rosters.back();
    check(advanced!=warm_pose && advanced->at(0)==warm_pose->at(0) && advanced->at(1)!=warm_pose->at(1) &&
          advanced->at(1)->uv_transform[2]==15 && warm_pose->at(1)->uv_transform[2]==13 &&
          advanced->at(1)->instance==warm_pose->at(1)->instance,
          "changing one cel must replace only the changed part and keep its identity");
    check(advanced->at(0)->visual_updates==advanced->at(1)->visual_updates &&
          advanced->at(0)->visual_updates==advanced->at(0)->placement_updates &&
          advanced->at(1)->actor_local_revision!=warm_pose->at(1)->actor_local_revision,
          "local atlas edits must retain one actor observation and a distinct chart");
    const auto old_chart=visual_state::evaluate(*warm_pose->at(1),scene_source::source_time_ns(ps2::now(),kEeClock));
    check(old_chart.model==warm_pose->at(1)->model && old_chart.uv_transform==warm_pose->at(1)->uv_transform,
          "new actor publication replaced the retained local chart");
    st16(other+304,4);
    run_actor(false,{0x127ee0,0x10cd80,0x127ee0,0x10ecdc});
    st16(other+304,3);
    at1_tim2_transfer::invalidate(other,0);
    run_actor(false,{0x127ee0,0x10cbd4,0x127ee0,0x10ecdc});
    publish_textures(other,3);
    run_actor(true);
    check(actor_rosters.back()==advanced,"restored palette selects the same authored pose");
    const auto parked=actor_rosters.back()->front();
    for(unsigned i=0;i<60;++i)run_actor(true);
    const auto rest_time=scene_source::source_time_ns(ps2::now(),kEeClock);
    const auto old_scale=ld32(actor+64+140);
    st32(actor+64+140,bits(2*std::bit_cast<float>(old_scale)));run_actor(true);
    const auto changed_time=scene_source::source_time_ns(ps2::now(),kEeClock);
    const auto after_rest=visual_state::evaluate(*parked,rest_time+(changed_time-rest_time)/2);
    check(std::abs(after_rest.model[0][0]-parked->model[0][0]*1.5f)<.0001f,
          "unchanged warm actor failed to timestamp its local transform observation");
    st32(actor+64+140,old_scale);run_actor(true);
    {
        Cpu c{};
        st32(sp+208,0);
        set32(c.r[29],sp);set32(c.r[30],context);
        set32(c.r[20],actor+64);set32(c.r[19],component);
        start_test_projection(c);fixture_pose(c);
        const auto before=actor_rosters.size();
        check(!scene::publish_warm_pose(c) && actor_rosters.size()==before,
              "an exhausted guest slice must preserve the part preemption boundary");
    }
    const auto source_instruction=ld32(0x1b248c);
    st32(0x1b248c,source_instruction^1);
    {
        Cpu c{};
        st32(sp+208,0);
        set32(c.r[29],sp);set32(c.r[30],context);
        set32(c.r[20],actor+64);set32(c.r[19],component);
        start_test_projection(c);fixture_pose(c);
        check(!scene::publish_warm_pose(c),"actor batching must invalidate its code witness after a source write");
    }
    st32(0x1b248c,source_instruction);
    run_actor(true);
    at1_scene_registry::actors.set(1,actor);
    run_actor(true);
    check(actor_rosters.back()!=advanced && actor_rosters.back()->front()->instance!=advanced->front()->instance,
          "same-value actor registration must begin a distinct pose lifetime");
    at1_geometry::world_actor_submit.store(nullptr);
    at1_tim2_transfer::submit.store(nullptr);
    at1_scene_capture::retire_for_guest_reset();check(!scene::pending.stack,"reset retires unfinished actor source state");
    at1_actor_projection::reset();
    at1_geometry::world_submit.store(nullptr);at1_geometry::world_retire.store(nullptr);at1_scene_capture::configure();
}

void verify_field_billboard() {
    using at1_model_transform::Vector;
    using at1_model_transform::Matrix;
    constexpr unsigned turn_stack=sp+368;
    const Matrix view{{{bits(.8f),0,bits(.3f),0},{0,bits(1),0,0},{bits(-.3f),0,bits(.8f),0},
                       {bits(-23.f),bits(11.f),bits(42.f),bits(1)}}};
    const Matrix projection{{{bits(1.7f),0,0,0},{0,bits(-2.2f),0,0},{bits(.4f),bits(.1f),bits(1),0},
                             {bits(2048.f),bits(2048.f),0,bits(1)}}};
    const Matrix model{{{bits(.9f),bits(.12f),0,0},{bits(-.77f),bits(.5f),0,0},{0,0,bits(1),0},{}}};
    const Vector origin{bits(44.25f),bits(-15.f),bits(3.75f),bits(99.f)};
    const Vector world{bits(-12.125f),bits(20.f),bits(16.5f),bits(1)};
    const Vector shake{bits(.117f),bits(-2.25f),bits(3.625f),bits(117.5f)};
    const auto run=[&](bool native,unsigned special,bool material,bool scaled_part) {
        at1_actor_projection::reset();field_receipt={};
        std::memcpy(PS2_RAM+context+80,&view,sizeof view);
        std::memcpy(PS2_RAM+context+144,&projection,sizeof projection);
        std::memcpy(PS2_RAM+context+336,&model,sizeof model);
        std::memcpy(PS2_RAM+at1_scene_capture::kOriginAddress,&origin,sizeof origin);
        std::memcpy(PS2_RAM+actor+96,&world,sizeof world);
        std::memcpy(PS2_RAM+actor+400,&shake,sizeof shake);
        std::memset(PS2_RAM+context+64,0xa5,16);std::memset(PS2_RAM+context+208,0xa5,64);
        std::memset(PS2_RAM+context+384,0xa5,16);std::memset(PS2_RAM+turn_stack,0xa6,48);
        st32(actor+48,special==1);st32(actor+52,special==2);
        st32(actor+64+140,scaled_part ? bits(.7f) : fp::kOne);
        st32(actor+64+144,scaled_part ? bits(1.25f) : fp::kOne);
        st8(actor+183,128);st32(context+656,material ? 17u : 0u);st32(context+660,0);
        Cpu cpu{};
        cpu.budget=10000;
        set32(cpu.r[29],turn_stack+96);set32(cpu.r[31],0x12ff18);
        set32(cpu.r[4],context);set32(cpu.r[5],actor);
        cpu.vu0.vf[0].w[3]=fp::kOne;
        if(native)native_field_billboard::run(cpu);
        else original_field_billboard::run(cpu);
        check(cpu.pc==0x12ff18 && cpu.r[29].w[0]==turn_stack+96 && at1_actor_projection::billboard_draws.empty(),
              "field sprite failed to close its authored draw turn");
        check(at1_model_transform::read_aligned<Vector>(actor+96)==world,
              "field sprite changed simulation position after returning");
        check(ld32(context+656)==0 && ld32(context+660)==0,"field sprite changed the ordered material reset");
        if(native && !special) {
            const auto untouched=[](unsigned first,unsigned bytes,std::uint8_t marker) {
                return std::all_of(PS2_RAM+first,PS2_RAM+first+bytes,[marker](auto byte){return byte==marker;});
            };
            check(untouched(context+64,16,0xa5) && untouched(context+208,64,0xa5) &&
                  untouched(context+384,16,0xa5) && untouched(turn_stack,48,0xa6),
                  "ordinary native sprite wrote retired pose scratch");
            check(field_receipt.position==world && field_receipt.deferred,"ordinary sprite changed live position or projected a retained pose");
        }
        return std::pair{cpu.budget,field_receipt};
    };
    for(unsigned special=0;special<=2;++special)for(bool material:{false,true}) {
        const auto [legacy_budget,legacy]=run(false,special,material,false);
        field_roundtrip=!special && material;
        const auto [native_budget,native]=run(true,special,material,false);
        field_roundtrip=false;
        check(legacy_budget==native_budget && legacy.calls==native.calls,"native field turn changed the source draw or its scheduler budget");
        if(!special) {
            check(legacy.position!=world && legacy.anchor==native.anchor && legacy.clip==native.clip,
                  "native field anchor or its on-demand clip projection differs from retail VU");
        }
    }
    const auto base=run(false,0,false,false).second;
    const auto scaled=run(true,0,false,true).second;
    check(scaled.clip==at1_actor_projection::scaled(base.clip,bits(.7f),bits(1.25f)),
          "native field turn lost anisotropic HSE scale at the projection boundary");
}

void verify_private_billboards() {
    using namespace at1_actor_projection;
    const Matrix view{{{bits(.8f),0,bits(.3f),0},{0,bits(1),0,0},{bits(-.3f),0,bits(.8f),0},
                       {bits(-23.f),bits(11.f),bits(42.f),bits(1)}}};
    const Matrix projection{{{bits(1.7f),0,0,0},{0,bits(-2.2f),0,0},{bits(.4f),bits(.1f),bits(1),0},
                             {bits(2048.f),bits(2048.f),0,bits(1)}}};
    const Matrix model{{{bits(.9f),bits(.12f),0,0},{bits(-.77f),bits(.5f),0,0},{0,0,bits(1),0},{}}};
    const Vector world{bits(-12.125f),bits(20.f),bits(16.5f),bits(.875f)};
    constexpr unsigned return_address=0x1304b4;
    const auto run=[&](bool native,bool animated,bool scaled,bool visible,bool resource_present) {
        reset();private_billboard={};
        missing_private_animation=!resource_present;
        std::memset(PS2_RAM+context+16,0xa5,64);
        std::memcpy(PS2_RAM+context+80,&view,sizeof view);
        std::memcpy(PS2_RAM+context+144,&projection,sizeof projection);
        std::memcpy(PS2_RAM+context+336,&model,sizeof model);
        std::memset(PS2_RAM+context+208,0xa5,64);std::memset(PS2_RAM+context+384,0xa5,16);
        std::memcpy(PS2_RAM+actor+32,&world,sizeof world);
        const auto sx=scaled ? bits(.7f) : fp::kOne,sy=scaled ? bits(1.25f) : fp::kOne;
        st32(actor+140,sx);st32(actor+144,sy);
        st16(actor+124,resource_present ? 3u : 0xffffu);
        st32(actor+148,2);st8(actor+130,3);
        st32(actor+116,(visible ? 0x60000000u : 0u)|0x00214788u);
        for(unsigned i=0;i<4;++i)st32(sp+i*8,ld8(actor+116+i));
        Cpu cpu{};
        cpu.budget=10000;
        cpu.vu0.vf[0].w[3]=fp::kOne;
        set32(cpu.r[29],sp);set32(cpu.r[31],return_address);
        set32(cpu.r[4],context);set32(cpu.r[5],actor);
        set32(cpu.r[6],2137);set32(cpu.r[7],3);set32(cpu.r[8],7);
        set32(cpu.r[9],static_cast<unsigned>(-31));set32(cpu.r[10],27);set32(cpu.r[11],-6u);
        cpu.f[12]=sx;cpu.f[13]=sy;
        if(animated) {
            if(native)native_animation_effect::run(cpu);
            else original_animation_effect::run(cpu);
        } else {
            if(native)native_attached_actor::run(cpu);
            else original_attached_actor::run(cpu);
        }
        check(cpu.pc==return_address && cpu.r[29].w[0]==sp && billboard_draws.empty(),
              "private billboard failed to finish its draw");
        if(native) {
            const auto untouched=[](unsigned first,unsigned bytes) {
                return std::all_of(PS2_RAM+first,PS2_RAM+first+bytes,[](auto byte){return byte==0xa5;});
            };
            check(untouched(context+16,64) && untouched(context+208,64) && untouched(context+384,16),
                  "private billboard touched retired camera scratch");
            check(ld32(context+1156)==1,"private billboard lost the source sprite material flag");
        }
        return std::pair{cpu.budget,private_billboard};
    };
    for(bool animated:{false,true})for(bool scaled:{false,true})for(unsigned state=0;state<3;++state) {
        const auto [legacy_budget,legacy]=run(false,animated,scaled,state!=1,state!=2);
        const auto [native_budget,native]=run(true,animated,scaled,state!=1,state!=2);
        check(legacy_budget==native_budget && legacy.calls==native.calls,"private billboard changed callback order or game clock");
        check(legacy.anchor==native.anchor && legacy.clip==native.clip,"private billboard changed its visible projection");
        check(legacy.tint==native.tint && legacy.flags==native.flags && legacy.blend==native.blend,
              "private billboard changed tint, flip, or blending");
    }
}

void verify_actor_simulation_updates() {
    namespace capture=at1_scene_capture;
    namespace scene=capture::actor_scene;
    namespace registry=at1_scene_registry;
    capture::configure(motion_number);
    registry::actors={};registry::set_source(1,actor);
    std::memset(g_ram+actor,0,capture::kActorBytes);
    std::memset(g_ram+capture::kOriginAddress,0,12);
    st64(actor+416,1);st8(actor+225,1);st32(actor+108,bits(1));
    st32(actor+64+140,bits(1));st32(actor+64+144,bits(1));st32(actor+64+116,0x80808080);
    motion_frame=100;
    auto *owner=scene::resolve_actor(actor);check(owner,"simulation actor registration missing");
    scene::Parameters local;
    local.part.width=32;local.part.height=16;local.part.x_scale=local.part.y_scale=4096;
    local.sx=local.sy=bits(1);local.sprites=true;
    auto *part=scene::prepare_part(*owner,0,local.part,local,scene_source::world_epoch.load());
    check(part && part->draw.visual_updates && part->draw.placement_updates,"actor owner channels missing");
    const auto retained=part->draw;
    const auto width=retained.model[0][0];check(width!=0,"fixture local basis is degenerate");
    std::vector<std::uint8_t> before(kRamSize),expected(kRamSize);
    const auto tick=[&](float position,float scale,std::uint32_t color) {
        tick_position=position;tick_scale=scale;tick_color=color;
        Cpu source{};source.budget=10000;set32(source.r[4],actor);set32(source.r[29],sp);
        set32(source.r[31],0x777770);source.f[20]=bits(9);
        auto native=source;
        std::copy_n(g_ram,kRamSize,before.data());
        original_actor_update::run(source);std::copy_n(g_ram,kRamSize,expected.data());
        std::copy(before.begin(),before.end(),g_ram);
        native_actor_update::run(native);
        check(!std::memcmp(&source,&native,sizeof source),"native owner update changed EE state or cycles");
        check(std::equal(expected.begin(),expected.end(),g_ram),"native owner update changed guest memory");
        check(source.pc==0x777770 && source.r[29].w[0]==sp,"actor simulation did not complete its source call");
        return scene_source::source_time_ns(ps2::now(),kEeClock);
    };
    const auto start=tick(0,1,0x80808080);
    ++motion_frame;
    const auto turn=tick(12,2,0x40404040);
    const auto halfway=visual_state::evaluate(retained,start+(turn-start)/2);
    check(std::abs(halfway.anchor[0]-6)<.0001f,"retained actor lost simulation movement without a draw");
    check(std::abs(halfway.model[0][0]-width*1.5f)<.0001f,"retained actor lost simulation scale without a draw");
    check(halfway.tint==0x60606060,"retained actor lost simulation tint without a draw");
    auto immutable=retained;retained.visual->object->sample(immutable,turn);
    check(immutable.model==retained.model,"native updates mutated an older coefficient lease");
    ++motion_frame;
    const auto end=tick(0,1,0x80808080);
    check(std::abs(visual_state::evaluate(retained,turn+(end-turn)/2).anchor[0]-6)<.0001f,
          "retained actor joined two drawn endpoints and lost the simulated turn");

    // Keep the model stationary for a second without rebuilding a raster
    // roster, then start moving. Its next segment begins at the last tick.
    for(unsigned i=0;i<60;++i) {++motion_frame;tick(0,1,0x80808080);}
    const auto rest=scene_source::source_time_ns(ps2::now(),kEeClock);
    ++motion_frame;const auto moved=tick(4,3,0x80808080);
    const auto after_rest=visual_state::evaluate(retained,rest+(moved-rest)/2);
    check(std::abs(after_rest.model[0][0]-2*width)<.0001f,"actor local transform interpolated through a long rest");
    check(std::abs(after_rest.anchor[0]-2)<.0001f,"actor placement interpolated through a long rest");
    check(world_draws.empty(),"simulation owner updates entered a raster writer");
    capture::configure();
}
}

int main(int argc,char **argv) { try {
    using namespace ps2;
    check(argc==2,"ELF required");
    std::ifstream input(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"ELF size");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    initial.assign(g_ram,g_ram+kRamSize);
    auto &wide=at1_widescreen::session();std::string error;
    // With the native view disabled, these instrumented call sites retain the
    // original 4:3 rejection and all CPU/RAM/SPR side effects byte-for-byte.
    for(const unsigned pc:{0x127e40u,0x128144u,0x1284f8u}) {
        auto native=projected(pc,-80,96),original=native;
        std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize),spr(g_spr,g_spr+kScratchpadSize);
        original_actor::run(original);native_actor::run(native);
        check(!std::memcmp(&original,&native,sizeof native),"4:3 rejection CPU differs");
        check(!std::memcmp(ram.data(),g_ram,kRamSize)&&!std::memcmp(spr.data(),g_spr,kScratchpadSize),"4:3 source bytes differ");
        check(!material_calls,"4:3 added a material call");
    }
    std::memcpy(g_ram,initial.data(),kRamSize);
    source_memory_revision::replace_ram(g_ram);
    check(wide.bind_cold_boot(elf,error),"retail bind");
    for (const unsigned pc : {0x127e40u,0x128144u,0x1284f8u}) {
        for (unsigned mirror=0;mirror<4;++mirror) {
            check(wide.begin_frame(++frame),"source frame");
            Cpu source=projected(pc,80,96,32,48,1,mirror), native=source;
            check(source.r[2].sd[0]==0,"onscreen source accepted");
            std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);
            original_actor::run(source);
            std::vector<std::uint8_t> expected(g_ram,g_ram+kRamSize), spr(g_spr,g_spr+kScratchpadSize);
            const auto baseline=packet(pc);const unsigned calls=material_calls;
            scene_registry_revision::written_ram(0,kRamSize);
            std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0x65,kScratchpadSize);material_calls=0;
            native_actor::run(native);
            check(!std::memcmp(&source,&native,sizeof source),"onscreen CPU differs");
            check(!std::memcmp(expected.data(),g_ram,kRamSize),"onscreen RAM differs");
            check(!std::memcmp(spr.data(),g_spr,kScratchpadSize),"onscreen packets differ");
            check(calls==1&&material_calls==calls,"original material call count");
            for (const float x : {-80.f,680.f}) {
                auto c=projected(pc,x,96,32,48,1,mirror);
                check(c.r[2].sd[0]==-1,"source fringe must reject");
                check(decision(c,pc),"native fringe rejected");
                auto original=c;original_actor::run(original);
                check(!material_calls&&ld32(command)==scratch,"source rejected before material/packet");
                c=projected(pc,x,96,32,48,1,mirror);
                std::array<std::uint8_t,432> actor_before{};std::memcpy(actor_before.data(),g_ram+actor,432);
                native_actor::run(c);
                check(material_calls==1,"native material preparation count");
                const auto native_packet=packet(pc);
                auto translated=baseline;
                for(unsigned i=0;i<(pc==0x127e40?2u:4u);++i) {
                    const unsigned offset=64+i*32;
                    unsigned old;std::memcpy(&old,translated.data()+offset,4);
                    const unsigned next=old+static_cast<int>((x-80)*16);
                    std::memcpy(translated.data()+offset,&next,4);
                    check(load<unsigned>(native_packet.data()+offset)==ld32(sp+128+i*16),"source XYZ compressed or rewritten");
                }
                check(native_packet==translated,"packet differs beyond authored X positions");
                check(!std::memcmp(actor_before.data(),g_ram+actor,432),"actor gameplay data changed");
                check(ld32(command)==scratch+native_packet.size(),"one packet allocation");
            }
            wide.finish_frame(frame);
        }
        check(wide.begin_frame(++frame),"negative source frame");
        for (const auto x : {-210.f,800.f}) {
            auto c=projected(pc,x,96);
            check(c.r[2].sd[0]==-1 && !decision(c,pc),"16:9 actor outside");
            ::at1::camera::publish_x_scale(.5f);
            check(decision(c,pc),"same authenticated source actor visible on 8:3 chart");
            auto y_outside=projected(pc,x,448);
            check(!decision(y_outside,pc),"8:3 must retain source Y rejection");
            ::at1::camera::publish_x_scale(1.f);
            c=projected(pc,x,96);
            check(!decision(c,pc),"identity chart retains source rejection in bound frame");
            ::at1::camera::publish_x_scale(.75f);
        }
        for (const auto edge : std::array<std::array<float,2>,4>{{{-138.625f,1},{-138.6875f,0},{746.625f,1},{746.6875f,0}}}) {
            auto c=projected(pc,edge[0],96);
            check(c.r[2].sd[0]==-1,"edge source must reject");
            check(decision(c,pc)==bool(edge[1]),"native 1/64-pixel viewport boundary");
        }
        for (const auto xy : std::array<std::array<float,2>,6>{{{-150,96},{750,96},{-80,-60},{680,448},{-1800,96},{2500,96}}}) {
            auto c=projected(pc,xy[0],xy[1]);
            check(c.r[2].sd[0]==-1&&!decision(c,pc),"outside/native or Y/hardware rejection lost");
            const auto original=c;const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
            auto expected=c;original_actor::run(expected);native_actor::run(c);
            check(!material_calls&&ld32(command)==scratch,"rejected component emitted");
            check(!std::memcmp(&expected,&c,sizeof c),"rejected control flow changed");
            check(!std::memcmp(ram.data(),g_ram,kRamSize),"rejected source memory changed");
            (void)original;
        }
        for(float w : {-1.f,0.f}) {
            auto c=projected(pc,-80,96,32,48,w);
            check(c.r[2].sd[0]==-1&&!decision(c,pc),"W rejection lost");
        }
        // Both horizontal branch outcomes are now derived from the same
        // projected source, rather than conditioning native on a stock reject.
        auto inward=projected(pc,80,96);
        inward.r[2].sd[0]=-1;inward.r[8].d[0]=0;inward.r[10].d[0]=0;
        check(decision(inward,pc),"native visible actor depends on stale X flags");
        auto outward=projected(pc,750,96);
        outward.r[2].d[0]=0;outward.r[8].d[0]=1;outward.r[10].d[0]=1;
        check(!decision(outward,pc),"stock acceptance overrides native aperture");
        auto c=projected(pc,-80,96);
        const auto valid=c;
        c.r[19].w[0]+=28;check(!decision(c,pc),"foreign part projection reused");c=valid;
        c.r[30].w[0]+=16;check(!decision(c,pc),"foreign camera accepted");c=valid;
        c.r[31].w[0]+=4;check(!decision(c,pc),"foreign continuation accepted");c=valid;
        c.vu0.vf[20].w[0]^=1;check(decision(c,pc),"global VU0 change replaced the actor transform");c=valid;
        store(g_ram+sp+296,0x1db810u);check(!decision(c,pc),"battle/UI caller accepted");store(g_ram+sp+296,0x1b5294u);
        at1_scene_registry::actors.set(1,0);check(!decision(c,pc),"unowned actor accepted");at1_scene_registry::actors.set(1,actor);
        at1_scene_registry::actors.set(2,actor);check(!decision(c,pc),"duplicate actor accepted");at1_scene_registry::actors.set(2,0);
        check(decision(c,pc),"tracked actor code rejected");
        for (unsigned address:{0x128f2cu,0x128144u}) {
            const auto word=ld8(address);
            st8(address,word^1u);
            check(!decision(c,pc),"code drift accepted after EE store");
            st8(address,word);
            check(decision(c,pc),"restored original code rejected");
        }
        g_ram[0x128f2c]^=1;
        source_memory_revision::replace_ram(g_ram);
        check(!decision(c,pc),"different RAM image reused original code proof");
        g_ram[0x128f2c]^=1;
        source_memory_revision::replace_ram(g_ram);
        check(decision(c,pc),"restored RAM image rejected");
        wide.movie_packet();check(!decision(c,pc),"movie accepted");wide.finish_frame(frame);
        check(!decision(c,pc),"sealed source frame accepted");
    }
    // A battle camera can move a whole body part past the original 640px
    // chart while it is still visible in the wider viewport. Keep that part
    // in the actual body writer, including each retail projection branch.
    at1_scene_capture::configure(motion_number);
    at1_geometry::world_ordered_part_submit.store(battle_part_submit);
    at1_geometry::finish_world_placements.store(battle_finish);
    at1_geometry::world_retire.store(world_retire);
    static std::vector<at1_battle_pointer::BodyDraw> body_draws;
    at1_battle_pointer::body_draw_observer=+[](const at1_battle_pointer::BodyDraw &draw) { body_draws.push_back(draw); };
    for (const auto pc:{0x127e40u,0x128144u,0x1284f8u}) {
        namespace battle=at1_scene_capture::battle_body;
        check(wide.begin_frame(++frame),"wide battle frame");
        ++motion_frame;
        auto c=projected(pc,-80,96);
        set32(c.r[20],actor+battle::sprite_at);
        start_test_projection(c);
        fixture_pose(c);
        fixture_projection(c);
        st32(0x863dd0,actor-battle::first);
        st8(actor+8,1);
        st8(actor+35817,1);
        st64(sp+296,0x127ab0);
        st64(sp+352,0x1db93c);
        st64(sp+384,0x1d582c);
        st64(sp+472,0x12fe90);
        check(c.r[2].sd[0]==-1,"retail battle fringe must reject");
        auto original=c;
        original_actor::run(original);
        check(!material_calls && ld32(command)==scratch,"original battle fringe submitted material");
        st8(actor+35817,0);
        check(!decision(c,pc),"inactive battle slot admitted");
        st8(actor+35817,1);
        st64(sp+352,0x1db8e8);
        check(!decision(c,pc),"foreign battle effect admitted as a body");
        st64(sp+352,0x1db93c);
        ::at1::camera::publish_x_scale(1.f);
        check(!decision(c,pc),"4:3 admitted battle fringe");
        ::at1::camera::publish_x_scale(.75f);
        constexpr scene_source::Matrix model{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
        std::memcpy(g_ram+actor+30064,model.data(),sizeof model);
        std::memcpy(g_ram+context+144,c.vu0.vf+20,sizeof model);
        st32(context+1156,1);
        st32(actor+battle::sprite_at+116,0x80808080);
        st32(actor+battle::sprite_at+140,bits(1));
        st32(actor+battle::sprite_at+144,bits(1));
        constexpr unsigned image_slot=23,image_descriptor=0xadeae0+320*image_slot;
        set32(c.r[21],image_slot);
        st16(image_descriptor+16,4);
        st16(image_descriptor+304,2);st16(image_descriptor+306,2);
        st64(image_descriptor+32,0x20157c85ddb09d00ull);
        world_draws.clear();
        battle_parts.clear();
        body_draws.clear();
        const auto finishes=battle_finishes;
        const auto continuation=c;
        std::memset(g_ram+sp,0x85,64);
        resident_effect::run(c);
        check(material_calls==1 && world_draws.size()==1,"wide battle body part disappeared");
        check(std::all_of(g_ram+sp,g_ram+sp+64,[](auto x){return x==0x85;}),"battle draw staged its model in EE RAM");
        check(body_draws.size()==1 && body_draws[0].stack==sp && body_draws[0].sprite==actor+battle::sprite_at &&
              body_draws[0].part==component && body_draws[0].vertices==(pc==0x127e40u?2u:4u) &&
              body_draws[0].triangles==3,"accepted wide body did not publish its projected picking shape");
        const auto &draw=world_draws.front();
        check(draw.geometry->vertices[0].local==scene_source::Vector{-80,96,0,1} &&
              draw.geometry->vertices[0].uv==std::array{9.f,17.f} && draw.tint==0x80808080 &&
              draw.image_source==scene_source::ImageSource{image_descriptor,0,0},
              "restored part changed its position or material");
        check(draw.frame==motion_frame && battle_finishes==finishes+1,"battle part lost its source frame or close");
        check(ld32(command)==scratch,"restored part entered the retired packet writer");
        const auto first=battle_parts.back();
        const auto first_camera=draw.source.camera;
        ++motion_frame;
        c=continuation;
        fixture_projection(c);
        resident_effect::run(c);
        check(battle_parts.back()==first && world_draws.back().frame==motion_frame &&
              world_draws.back().source.camera==first_camera,"unchanged battle pose rebuilt its placement");
        check(body_draws.size()==2 && body_draws.back().part==component && battle_finishes==finishes+2,
              "unchanged battle pose skipped the source picking or close");
        st16(image_descriptor+306,3);
        c=continuation;
        fixture_projection(c);
        resident_effect::run(c);
        const auto changed=battle_parts.back();
        check(changed!=first && changed->geometry==first->geometry && changed->palette_source.image.bank==3 &&
              first->palette_source.image.bank==2,"battle palette update replaced geometry or an earlier placement");
        retired_actors.clear();
        battle::retire(actor);
        c=continuation;
        fixture_projection(c);
        resident_effect::run(c);
        check(retired_actors==std::vector{std::pair{actor,battle::stride}} &&
              battle_parts.back()->lifetime!=changed->lifetime && battle_parts.back()->instance==changed->instance,
              "reused battle actor allocation kept the old scene lifetime");
        wide.finish_frame(frame);
    }
    at1_battle_pointer::body_draw_observer=nullptr;
    at1_geometry::world_ordered_part_submit.store(nullptr);
    at1_geometry::finish_world_placements.store(nullptr);
    at1_geometry::world_retire.store(nullptr);
    at1_scene_capture::configure();
    verify_source_transform();
    verify_normalized_pose();
    verify_hse_transition_witness();
    verify_battle_camera_fit();
    verify_effect_sources();
    verify_surface_sources();
    verify_field_billboard();
    verify_private_billboards();
    verify_motion();
    world_draws.clear();verify_actor_simulation_updates();
    std::cout<<"PASS original actor projector/3 packet arms: "<<checks<<" checks; source coordinates and motion identity retained\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; } }
