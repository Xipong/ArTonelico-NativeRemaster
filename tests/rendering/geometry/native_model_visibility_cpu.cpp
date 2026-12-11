// Exact retail model projection, viewport rejection and caller control flow.
// Resource/material/DMA execution is an explicit controlled boundary here;
// compilation verifies the retail source before replacing its projection and sort owners.
#include "at1_scene_lists.hpp"
#include "at1_hip_scene.hpp"
#include "at1_hip_game_pose.hpp"
#include "at1_dynamic_blend.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <chrono>
#include <bit>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(unsigned) { throw std::runtime_error("slow read8"); }
std::uint16_t slow_ld16(unsigned) { throw std::runtime_error("slow read16"); }
std::uint32_t slow_ld32(unsigned) { throw std::runtime_error("slow read32"); }
std::uint64_t slow_ld64(unsigned) { throw std::runtime_error("slow read64"); }
void slow_ld128(unsigned, Reg128&) { throw std::runtime_error("slow read128"); }
void slow_st8(unsigned, std::uint8_t) { throw std::runtime_error("slow write8"); }
void slow_st16(unsigned, std::uint16_t) { throw std::runtime_error("slow write16"); }
void slow_st32(unsigned, std::uint32_t) { throw std::runtime_error("slow write32"); }
void slow_st64(unsigned, std::uint64_t) { throw std::runtime_error("slow write64"); }
void slow_st128(unsigned at, const Reg128 &value) {
    // The retail order pass writes its staging allocation through the
    // uncached EE alias. Other slow accesses remain fixture errors.
    if(at>=0x20000000u && at<=0x20000000u+kRamSize-16) {
        std::memcpy(g_ram+(at-0x20000000u),&value,16);
        return;
    }
    throw std::runtime_error("slow write128");
}
bool suspend_dynamic{},account_dynamic_controls{},dynamic_interrupts{};
bool preempt(Cpu&) { if(suspend_dynamic)return true;throw std::runtime_error("preempt"); }
std::uint32_t mfc0(Cpu&,unsigned,unsigned) {return dynamic_interrupts ? 0x10000u : 0u;}
void model_call(Cpu&, unsigned);
void attachment_call(Cpu&, unsigned);
void rebuild_call(Cpu&, unsigned);
namespace kernel { int current_thread() { return 1; } bool in_handler() {return false;} }
std::uint64_t visual_cycles{};
std::uint64_t now() { return visual_cycles; }
unsigned draws{}, auxiliary{}, materials{};
std::array<unsigned, 8> draw_order{};
bool native_projector=false;
void bad_entry(Cpu&, unsigned) { throw std::runtime_error("bad native model entry"); }
void dispatch(Cpu& c,unsigned,unsigned);
unsigned g_vi24{}, scroll_group_stub{}, scroll_shape_stub{};
bool yield_attachment_lookups=false;
bool yield_model_camera_setup=false;

}
#include "model_visibility_aot.inc"
namespace ps2 {
void model_call(Cpu &c, unsigned address) {
    if (address == 0x151898) return original_matrix::run(c);
    if (address == 0x14f4bc) return original_cull::run(c);
    if (address == 0x12e070) return original_angles::run(c);
    if (address == 0x341ec0) return original_translate::run(c);
    if (address == 0x341f90) return original_sin_cos::run(c);
    if (address == 0x342008) return original_rotate_z::run(c);
    if (address == 0x3420b0) return original_rotate_x::run(c);
    if (address == 0x342158) return original_rotate_y::run(c);
    if (address == 0x12ec28) return original_sort::run(c);
    if (address == 0x341c70) return original_clip_matrix::run(c);
    if (address == 0x342898) return original_clip_bounds::run(c);
    switch (address) {
    case 0x33b9d8: return original_joint_row::run(c);
    case 0x33b9e8: return original_pivot_row::run(c);
    case 0x33b998: return original_clip_row::run(c);
    case 0x33c580: return original_blend_joint::run(c);
    case 0x33c300: return original_blend_rigid::run(c);
    case 0x33c398: return original_blend_scaled::run(c);
    case 0x33c4a8: return original_blend_vu_input::run(c);
    case 0x33c478: return original_dynamic_init::run(c);
    case 0x33cf98: return original_dynamic_identity::run(c);
    case 0x33c5c0: return original_blend_basis::run(c);
    case 0x33c648: return original_dynamic_single::run(c);
    case 0x33c708: return original_dynamic_weighted::run(c);
    case 0x33c8a0: return original_dynamic_normalized::run(c);
    case 0x33c960: return original_dynamic_normal::run(c);
    case 0x33c2b0: c.r[2].d[0]=0x1234;break; // controlled error publisher

    case 0x33bbb0: return original_animation_track::run(c);
    case 0x339810: case 0x339880: case 0x3398d8: case 0x339a50:
    case 0x339bc8: case 0x339be8: case 0x339db0: return original_animation::run(c,address);
    case 0x33b7a8: set32(c.r[2],c.r[4].w[0]==scroll_group_stub ? scroll_shape_stub : ld32(c.r[4].w[0])); break; // controlled Clip resource link
    case 0x33b7d0: return original_part::run(c);
    case 0x33b800: return original_section::run(c);
    case 0x33b888: return original_descriptor::run(c);
    case 0x33b8f8: return original_first_coefficient::run(c);
    case 0x33b928: return original_position::run(c);
    case 0x32bd50: st32(c.r[6].w[0],scroll_group_stub); c.r[2].d[0]=0; break;
    case 0x343360: c.r[2].d[0]=0; break; // controlled FlushCache system call
    case 0x33b9b0: set32(c.r[2],ld32(c.r[4].w[0]+4)); break; // controlled joint resource link
    case 0x12dfec: return original_attachment_rotation::run(c);
    case 0x12eb00: return original_attachment_forward::run(c);
    case 0x12eb94: return original_attachment_angles::run(c);
    case 0x341d00: return original_normalize_vector::run(c);
    case 0x341f90: return original_sin_cos::run(c);
    case 0x342008: return original_rotate_z::run(c);
    case 0x3420b0: return original_rotate_x::run(c);
    case 0x342158: return original_rotate_y::run(c);
    case 0x3cb090: // Both callers use the standard atan2f ABI.
        c.f[0]=hip_pose::bits(std::atan2(hip_pose::value(c.f[12]),hip_pose::value(c.f[13])));
        break;
    case 0x3387d0: return original_joint_pose::run(c);
    case 0x338e90: return original_axis_quaternions::run(c);
    case 0x338f98: return original_compose_quaternions::run(c);
    case 0x339058: return original_normal_root::run(c);
    case 0x339090: return original_pivot::run(c);
    case 0x339120: return original_joint_matrix::run(c);
    case 0x339220: return original_normal_matrix::run(c);
    case 0x341c40: return original_transform_vector::run(c);
    case 0x341ef0: return original_clip_copy::run(c);
    case 0x342788: return original_eye_copy::run(c);
    case 0x341f00: return original_copy_matrix::run(c);
    case 0x341f68: return original_identity_matrix::run(c);
    case 0x3427d8: return original_multiply_scalar::run(c);
    case 0x14f364: break; // controlled model program callback
    case 0x34c108:
        c.r[2].d[0]=account_dynamic_controls && dynamic_interrupts;
        if(account_dynamic_controls) {c.budget-=dynamic_interrupts?17:8;dynamic_interrupts=false;}
        break;
    case 0x34c158:
        c.r[2].d[0]=0;
        if(account_dynamic_controls) {c.budget-=6;dynamic_interrupts=true;}
        break;
    case 0x14f7c4:
        draw_order.at(draws++) = c.r[4].w[0];
        break;
    case 0x1511f0: ++auxiliary; break;
    case 0x100388: c.r[2].w[0]=0x1900000; break;
    case 0x1003c0: case 0x1028b8: break;
    case 0x10ec9c: case 0x12c888: break;
    case 0x32d5b8: case 0x32d808: case 0x10694c: case 0x33fa78: case 0x33dd00:
        if(native_projector)throw std::runtime_error("native model called retired graphics transport");
        break;
    case 0x10e8f8: case 0x10e6b8: ++materials; break;
    default:
        std::cerr<<"model boundary "<<std::hex<<address<<std::dec<<'\n';
        throw std::runtime_error("unexpected model boundary");
    }
    c.pc=c.r[31].w[0];
}
void dispatch(Cpu &c,unsigned,unsigned) { model_call(c,c.pc); }
void attachment_call(Cpu &c,unsigned address) {
    if(yield_model_camera_setup && address==0x14f364) {
        c.pc=address|kUnwind;
        return;
    }
    if(yield_attachment_lookups && (address==0x32bd50 || address==0x33b7a8 || address==0x33b9b0)) {
        c.pc=address|kUnwind;
        return;
    }
    model_call(c,address);
}
constexpr unsigned rebuild_source_file=0x1700000,rebuild_shape_frame=rebuild_source_file+0xe0;
constexpr unsigned rebuild_shape_link=rebuild_shape_frame+40,rebuild_heap=0x1900000;
unsigned rebuild_heap_cursor{};

void rebuild_call(Cpu &c,unsigned address) {
    switch(address) {
    case 0x32bd50: // Resource directory has already relocated its Shape group.
        if(c.r[4].w[0]!=rebuild_source_file)throw std::runtime_error("wrong model directory");
        st32(c.r[6].w[0],rebuild_shape_frame);
        c.r[2].w[0]=0;
        break;
    case 0x33b7a8:
        if(c.r[4].w[0]!=rebuild_shape_frame)throw std::runtime_error("wrong Shape group");
        set32(c.r[2],ld32(rebuild_shape_link)+16);
        break;
    case 0x33b7d0: return original_part::run(c);
    case 0x33b800: return original_section::run(c);
    case 0x33b888: return original_descriptor::run(c);
    case 0x12ec28: return original_sort::run(c);
    case 0x33b928: case 0x33b938: case 0x33b958: case 0x33b978: {
        const auto plane=(address-0x33b918)/32;
        set32(c.r[2],c.r[4].w[0]+16+16*(c.r[5].w[0]+plane*ld32(c.r[4].w[0]+12)));
        break;
    }
    case 0x100388:
        if(c.r[4].w[0]!=16 || c.r[5].w[0]>65536)
            throw std::runtime_error("unexpected Shape allocation");
        set32(c.r[2],rebuild_heap_cursor);
        rebuild_heap_cursor+=(c.r[5].w[0]+15)&~15u;
        break;
    case 0x3d5acc:
        std::memmove(g_ram+c.r[4].w[0],g_ram+c.r[5].w[0],c.r[6].w[0]);
        break;
    case 0x3d5ec8: case 0x343360: break;
    default: throw std::runtime_error("unexpected Shape rebuild boundary");
    }
    c.pc=c.r[31].w[0];
}
}

namespace {
using namespace ps2;
constexpr unsigned sp=0x1e00000, object=0x1a00000, list=0x1a10000;
constexpr unsigned interior=object+608;
constexpr unsigned camera=0xc26870, matrix=camera+192;
unsigned checks{};std::uint64_t frame{};std::vector<std::uint8_t> initial;
void check(bool ok,const char*why) { ++checks; if(!ok) throw std::runtime_error(why); }
unsigned bits(float v) { return std::bit_cast<unsigned>(v); }

at1_model_collection::Bounds fixture_bounds(unsigned model) {
    using at1_model_transform::read_aligned;
    using at1_model_collection::BoundPoint;
    return {read_aligned<BoundPoint>(model+144),read_aligned<BoundPoint>(model+256),
            read_aligned<BoundPoint>(model+272)};
}

void setup(float x,float y,float width=32,float height=48,float w=1,unsigned type=0) {
    std::memcpy(g_ram,initial.data(),kRamSize);std::memset(g_spr,0x65,kScratchpadSize);
    at1_model_collection::reset();
    at1_model_collection::publish(object,type,1);
    std::memset(g_ram+object,0,608);store(g_ram+list,object);
    store(g_ram+object+88,type);store(g_ram+object+512,1u);store(g_ram+object+596,1u);
    store(g_ram+object+44,1u);store(g_ram+object+520,~0u);
    store(g_ram+camera+456,bits(10000));
    std::memset(g_ram+matrix,0,64);
    for(unsigned lane=0;lane<3;++lane) store(g_ram+matrix+20*lane,bits(w));
    store(g_ram+matrix+48,bits(1728*w));store(g_ram+matrix+52,bits(1824*w));
    store(g_ram+matrix+56,bits(100*w));store(g_ram+matrix+60,bits(w));
    for(unsigned lane=0;lane<4;++lane) {
        store(g_ram+object+320+20*lane,bits(1));store(g_ram+object+384+20*lane,bits(1));
    }
    for(unsigned i=0;i<8;++i) {
        const auto p=object+144+16*i;
        store(g_ram+p,bits(x+(i&1?width:0)));store(g_ram+p+4,bits(y+(i&2?height:0)));
        store(g_ram+p+8,bits(i&4?1.f:0.f));store(g_ram+p+12,bits(1));
    }
    at1_model_collection::prepare_bounds(object,fixture_bounds(object));
    draws=auxiliary=materials=0;
    hip_scene::ordered_models.clear();hip_scene::ordered_shapes.clear();
    if(type==1 || type==2) {
        hip_scene::ordered_models.emplace(object,object);
        hip_scene::ordered_shapes[object].object=object;
    }
}

Cpu caller(unsigned parent=0x150018) {
    Cpu c{};c.pc=0x14fccc;c.budget=10000000;c.r[4].w[0]=object;c.r[29].w[0]=sp+16;
    c.r[31].w[0]=parent;c.r[16].w[0]=0;c.r[17].w[0]=list;c.r[18].w[0]=1;
    c.vu0.vf[0].w[3]=bits(1);return c;
}

Cpu sorted_caller(unsigned count) {
    Cpu c{};
    c.budget = 10000000;
    c.r[4].w[0] = list;
    c.r[5].w[0] = count;
    c.r[6].w[0] = 1;
    c.r[29].w[0] = sp;
    c.r[31].w[0] = 0x150084;
    c.vu0.vf[0].w[3] = bits(1);
    return c;
}

void paired_sorted(float x,unsigned type,bool admitted) {
    const auto pair=[&] {
        setup(x,96,32,48,1,type);
        store(g_ram + object + 308, 1u);
        std::memcpy(g_ram + interior, g_ram + object, 608);
        at1_model_collection::publish(interior,3,1);
        store(g_ram + interior + 88, 3u);
        for (unsigned i=0; i<8; ++i) {
            store(g_ram + interior + 144 + 16*i, bits(i&1 ? 112.f : 80.f));
            store(g_ram + interior + 148 + 16*i, bits(i&2 ? 144.f : 96.f));
        }
        at1_model_collection::prepare_bounds(interior,fixture_bounds(interior));
        store(g_ram + list + 4, interior);
    };
    pair();
    auto original = sorted_caller(2), native = original;
    original_sorted::run(original);
    check(draws==1 && draw_order[0]==interior,"original sorted draw");
    check(ld32(object+108)==1,"original sorted rejection");

    pair();
    native_projector=true;
    set32(native.r[4],object);
    at1_scene_lists::model_pass(native,0x1505e8,0);
    native_projector=false;
    check(native.pc==original.pc && native.r[29].w[0]==original.r[29].w[0],"sort caller ABI");
    check(draws==1u+unsigned(admitted),"native sorted draw count");
    check(at1_model_collection::registry.find(object)->visible==admitted && !ld32(object+108),
          "projection publishes visibility without writing the source record");
    if(!admitted) check(draw_order[0]==interior,"native sort lost center");
    else
        check(draw_order[0]==interior && draw_order[1]==object,
              type==1 || type==4 ? "native material pass order" : "native reverse insertion for ties");
}

void paired_first(float x,float y,float w,bool stock_visible,bool native_visible,
                  bool enabled=true,unsigned type=0,float custom_far=0) {
    const auto parent=type==5?0x14ff18u:0x150018u;
    const auto prepare=[&] {
        setup(x,y,32,48,w,type);
        if(custom_far) {
            constexpr unsigned descriptor=object+0x400;
            store(g_ram+object+304,descriptor);
            store(g_ram+descriptor+36,bits(custom_far));
        }
    };
    prepare(); auto original=caller(parent);
    original_model::run(original);
    check(draws==unsigned(stock_visible),"stock unsorted draw");
    prepare(); auto native=sorted_caller(1);
    native.r[4].d[0]=object;native.r[31].d[0]=parent;
    at1_model_collection::enable(object,enabled);
    native_projector=true;
    at1_scene_lists::model_pass(native,0x1505e8,0);
    native_projector=false;
    if(draws!=unsigned(native_visible && enabled))
        std::cerr<<"native model x="<<x<<" y="<<y<<" w="<<w<<" type="<<type
                 <<" scale="<<::at1::camera::active_x_scale()<<" draws="<<draws<<"\n";
    check(draws==unsigned(native_visible && enabled),"native unsorted draw");
    check(native.pc==original.pc && native.r[29].w[0]==sp,"model caller ABI");
    if(draws) check(draw_order[0]==object,"native visible result did not reach packet author");
}

void check_model_lifetime_authors() {
    using namespace at1_model_collection;
    constexpr unsigned micro=0x1af0000;
    at1_model_collection::reset();
    std::memset(g_ram+object,0,4*model_stride);
    auto publish=caller();
    publish.r[19].w[0]=object; publish.r[16].w[0]=3; publish.r[17].w[0]=7;
    auto original=publish, native=publish;
    original_model_publish::run(original);
    const auto authored_type=ld32(object+88), authored_program=ld32(object+44);
    at1_model_collection::retire(object);
    st32(object+88,99); st32(object+44,99); st32(object+308,99);
    native_model_publish::run(native);
    const auto *model=registry.find(object);
    check(model && model->ready && model->enabled && unsigned(model->type)==authored_type &&
          model->program==authored_program && native.pc==original.pc && native.budget==original.budget,
          "the retail constructor publishes the registered model at its original continuation");
    const auto first_lifetime=model->lifetime;
    check(ld32(object+88)==99 && ld32(object+44)==99 && ld32(object+308)==99,
          "registration leaves the retired guest words untouched");

    st32(micro+52,11);
    auto select=caller();
    select.r[2].w[0]=object+44; select.r[17].w[0]=micro;
    original=native=select;
    st32(object+44,authored_program);
    original_model_micro_selection::run(original);
    const auto selected=ld32(micro+32);
    st32(object+44,99);
    native_model_micro_selection::run(native);
    check(ld32(micro+32)==selected && native.pc==original.pc && native.budget==original.budget,
          "Micro selects the authored program without a guest program copy");
    st32(micro+128,2);
    native=select;
    native.r[2].w[0]=micro+128;
    native_model_micro_selection::run(native);
    check(ld32(micro+32)==2,"independent Micro inputs keep their authored value");

    auto field=caller();
    field.r[4].w[0]=object-1040; field.r[15].w[0]=0;
    original=native=field;
    original_field_activation::run(original);
    st32(object+512,99);
    native_field_activation::run(native);
    check(!registry.find(object)->enabled && native.pc==original.pc && native.budget==original.budget &&
          ld32(object+512)==99,"field stage changes the active model through its original branch");
    auto battle=caller();
    battle.r[18].w[0]=object-1056; battle.r[15].w[0]=1;
    original=native=battle;
    original_battle_activation::run(original);
    st32(object+512,99);
    native_battle_activation::run(native);
    check(registry.find(object)->enabled && native.pc==original.pc && native.budget==original.budget &&
          ld32(object+512)==99,"battle stage changes the active model through its original branch");

    auto inventory=caller();
    inventory.r[5].w[0]=2;
    original=native=inventory;
    original_inventory_selection::run(original);
    for(unsigned i=0;i<4;++i) {
        const auto address=object+608*i;
        if(i)at1_model_collection::publish(address,3,7);
        check(ld32(address+512)==unsigned(i==2),"source Inventory selects one model");
        st32(address+512,99);
    }
    native_inventory_selection::run(native);
    for(unsigned i=0;i<4;++i) {
        const auto address=object+608*i;
        check(registry.find(address)->enabled==(i==2) && ld32(address+512)==99,
              "Inventory selection updates persistent activation without writing the model array");
    }
    check(native.pc==original.pc && native.budget==original.budget,"Inventory selection returns to its caller");

    auto dying=caller();
    st32(object+596,1);
    original=native=dying;
    original_model_retire::run(original);
    st32(object+596,0);
    native_model_retire::run(native);
    check(!registry.find(object) && native.pc==original.pc && native.budget==original.budget,
          "retirement takes the real loaded-resource continuation");
    native=dying;
    native_model_retire::run(native);
    check(native.pc==0x14fe0c,"retirement of an absent model skips resource release");
    native=publish;
    native_model_publish::run(native);
    check(registry.find(object)->lifetime!=first_lifetime && registry.find(object)->enabled,
          "reuse of a model allocation starts a new active lifetime");
}

void check_model_bounds_loader(unsigned shape) {
    using namespace at1_model_collection;
    constexpr unsigned model=0x1af5000, end=0x152ca8, first_corner=model+144;
    const auto actor=caller(end);
    auto old=actor;
    old.r[4].w[0]=model;
    scroll_group_stub=0x1af6000;
    scroll_shape_stub=shape;
    original_model_bounds::run(old);
    check(old.pc==end && old.r[29].w[0]==actor.r[29].w[0],"retail bounds loader returns to its model");
    const auto oracle=hip_pose::read<std::array<BoundPoint,9>>(first_corner);
    const Bounds expected{oracle[0],oracle[7],oracle[8]};
    for(bool suspend:{false,true}) {
        at1_model_collection::retire(model);
        std::memset(g_ram+first_corner,0x65,sizeof(oracle));
        auto current=actor;
        current.r[4].w[0]=model;
        yield_attachment_lookups=suspend;
        native_model_bounds::run(current,0x150698);
        if(suspend) {
            for(const auto &[callback,resume]:std::array{
                    std::pair{0x32bd50u,0x1506e8u},std::pair{0x33b7a8u,0x15071cu}}) {
                check(current.pc==(callback|kUnwind) && current.r[31].w[0]==resume,
                      "model bounds loader suspends at its legitimate resource callback");
                model_call(current,callback);
                check(current.pc==resume,"bounds resource callback resumes in the authored loader");
                native_model_bounds::run(current,current.pc);
            }
        }
        yield_attachment_lookups=false;
        const auto &bounds=bounds_at(model);
        if(current.budget!=old.budget)
            std::cerr<<"bounds loader credits "<<current.budget<<" vs "<<old.budget<<'\n';
        check(current.pc==old.pc && current.r[29].w[0]==old.r[29].w[0] && current.budget==old.budget,
              "bounds loader keeps the callback return and the source credit");
        for(unsigned corner=0;corner<8;++corner)
            check(bounds.corner(corner)==oracle[corner],"Shape bounds preserve the source corner words");
        check(bounds.center==oracle[8],"Shape bounds retain the source center");
        check(std::all_of(g_ram+first_corner,g_ram+first_corner+sizeof(oracle),[](auto byte){return byte==0x65;}),
              "bounds loader leaves the retired guest corners untouched");
    }
    at1_model_collection::publish(model,2,6);
    check(registry.find(model)->ready && registry.find(model)->enabled &&
          bounds_at(model).lower==expected.lower && bounds_at(model).upper==expected.upper,
          "model registration activates the already decoded bounds");

    std::memcpy(g_ram+first_corner,oracle.data(),sizeof(oracle));
    auto billboard=actor;
    billboard.r[4].w[0]=model; billboard.r[5].w[0]=3;
    const auto authored_billboard=[&] {
        auto cpu=billboard;
        original_billboard_bounds::run(cpu);
        return cpu;
    }();
    const auto cube=hip_pose::read<std::array<BoundPoint,9>>(first_corner);
    std::memset(g_ram+first_corner,0x65,sizeof(oracle));
    st32(model+568,0); st32(model+572,~0u);
    native_billboard_bounds::run(billboard);
    for(unsigned corner=0;corner<8;++corner)
        check(bounds_at(model).corner(corner)==cube[corner],"billboard preserves the source enclosing cube");
    const auto *model_entry=at1_model_collection::registry.find(model);
    check(bounds_at(model).center==cube[8] &&
          model_entry->facing==at1_model_collection::CameraFacing::joint && model_entry->facing_joint==3 &&
          billboard.pc==authored_billboard.pc && billboard.budget==authored_billboard.budget &&
          billboard.fcr31==authored_billboard.fcr31,
          "billboard keeps its center, selected joint, virtual credit and live FP status");
    check(std::all_of(g_ram+first_corner,g_ram+first_corner+sizeof(oracle),[](auto byte){return byte==0x65;}) &&
          ld32(model+568)==0 && ld32(model+572)==~0u,"billboard leaves the retired guest values untouched");
    at1_model_collection::retire(model);
    scroll_group_stub=scroll_shape_stub=0;
}

void check_spatial_bound_authors() {
    using namespace at1_model_collection;
    constexpr unsigned shape=0x1af3000;
    st32(shape+12,2);
    auto target=shape+16;
    for(const auto sections:{std::array{5u,40u,33u},std::array{31u,7u,19u}}) {
        const auto part=target;
        st32(part+12,2);
        target+=16;
        for(unsigned section=0;section<2;++section) {
            const auto num_meshes=section ? 1u : 2u;
            st32(target+4,num_meshes);
            st32(target+28,0);
            st32(target+32,0);
            target+=48;
            for(unsigned mesh=0;mesh<num_meshes;++mesh) {
                const auto size=sections[section ? 2 : mesh];
                st32(target+4,4*size); st32(target+12,size);
                for(unsigned i=0;i<size;++i) {
                    const float x=i&1 ? -200.f-i : float(i);
                    const auto position=BoundPoint{bits(x),bits(8.f-i),bits(float(i)),bits(1.f+float(i)/64)};
                    st128(target+16*(i+1),std::bit_cast<Reg128>(position));
                }
                target+=16*(size+1);
            }
        }
        st32(part+4,(target-part-16)/4);
    }
    check_model_bounds_loader(shape);

    constexpr unsigned field=0x1ab0000, first=field+1040;
    st32(field+62040,1); st32(field+62448,3);
    for(unsigned index=0;index<3;++index) {
        const auto address=first+model_stride*index;
        const auto make=[](float x,float y,float z,float w) {return BoundPoint{bits(x),bits(y),bits(z),bits(w)};};
        const auto distance=index ? float(index) : 180.f;
        const Bounds bounds{make(-50.f-distance,10.f,-100.f-distance,1.f),
            make(30.f+distance,60.f,80.f+distance,2.f),make(0,0,0,1)};
        at1_model_collection::publish(address,index ? 1u : 5u,6);
        at1_model_collection::prepare_bounds(address,bounds);
        st32(field+63284+4*index,index==0);
        st128(address+144,std::bit_cast<Reg128>(bounds.lower));
        st128(address+256,std::bit_cast<Reg128>(bounds.upper));
    }
    auto begin=caller();
    begin.r[4].w[0]=field; begin.r[5].w[0]=first; begin.r[6].w[0]=3;
    auto old=begin, native=begin;
    original_field_camera_bounds::run(old);
    const auto fitted=hip_pose::read<std::array<BoundPoint,2>>(old.r[29].w[0]+32);
    for(unsigned index=0;index<3;++index)st32(field+63284+4*index,0);
    native_field_camera_bounds::run(native);
    check(native.pc==old.pc && native.budget==old.budget && native.f[5]==old.f[5] &&
          hip_pose::read<std::array<BoundPoint,2>>(native.r[29].w[0]+32)==fitted,
          "field camera fits native bounds with the original backdrop exclusions");
    old=native=begin;
    original_field_fog_bounds::run(old);
    const auto fog=hip_pose::read<std::array<BoundPoint,2>>(old.r[29].w[0]);
    native_field_fog_bounds::run(native);
    check(native.pc==old.pc && native.budget==old.budget && native.r[18].d[0]==old.r[18].d[0] &&
          hip_pose::read<std::array<BoundPoint,2>>(native.r[29].w[0])==fog && fog!=fitted,
          "field fog uses the complete authored volume, including backdrop bounds");
}

void transforms_and_camera() {
    constexpr unsigned parent=object+0x1000,grandparent=parent+0x1000;
    struct Sample { bool visible; at1_model_transform::Matrix world; std::uint32_t depth; };
    const auto frame_sample=[&](bool native,unsigned phase) {
        if(phase==0) {
            for(const auto model:{object,parent,grandparent}) {
                const auto transform=model+320;
                std::memcpy(g_ram+transform,&at1_model_transform::identity,sizeof(at1_model_transform::identity));
                std::memcpy(g_ram+transform+64,&at1_model_transform::identity,sizeof(at1_model_transform::identity));
                st32(model+480,bits(.75f));st32(model+484,bits(1.25f));st32(model+488,bits(1.5f));
                st32(model+464,bits(model==object ? .7f : -.3f));
                st32(model+468,bits(model==object ? -4.5f : .45f));
                st32(model+472,bits(model==object ? .23f : 0.f));
                st32(model+500,1);
            }
            st32(object+496,parent+320);st32(parent+496,grandparent+320);
        }
        if(phase==1) {
            st32(matrix+48,bits(3000.f));
            st32(parent+448,bits(250.f));st32(parent+500,1);
        }
        if(phase==2) {
            st32(matrix+48,bits(1910.f));
            st32(object+496,0); // Same object and local transform with a different parent.
            st32(object+484,bits(.25f));st32(object+500,1);
        }
        if(phase==3) {
            st32(object+288,1);
            st32(matrix+60,bits(-1.f));
        }
        auto c=caller();
        at1_model_transform::Projection projection;
        if(native) {
            int credit=0;
            projection=at1_model_transform::admit(object,fixture_bounds(object),1,false,true,c.fcr31,credit);
        } else {
            original_cull::run(c);
            const auto corner=at1_model_transform::read_aligned<at1_model_transform::Vector>(object+144);
            const auto stack=std::bit_cast<Reg128>(corner);
            c.vu0.vf[4]=stack;
            vu::mulabc4<0>(c.vu0,15,16,stack.w[0]);
            vu::maddabc4<0>(c.vu0,15,17,stack.w[1]);
            vu::maddabc4<0>(c.vu0,15,18,stack.w[2]);
            vu::maddbc4<1>(c.vu0,15,5,19,stack.w[3]);
            projection.visible=c.r[2].w[0]==0;projection.first_depth=c.vu0.vf[5].w[3];
        }
        return Sample{projection.visible,at1_model_transform::read_aligned<at1_model_transform::Matrix>(object+320),
                      projection.first_depth};
    };
    std::array<Sample,4> old;
    setup(50,65);
    for(unsigned phase=0;phase<old.size();++phase)old[phase]=frame_sample(false,phase);
    setup(50,65);
    for(unsigned phase=0;phase<old.size();++phase) {
        const auto next=frame_sample(true,phase);
        check(next.world==old[phase].world,"render-visible world transform changed after authored motion or reparent");
        check(next.depth==old[phase].depth,"native W row changed sorting depth during camera movement");
        check(next.visible==old[phase].visible,"native bounds changed admission during camera movement");
    }
    for(float side:{-700.f,-.0625f,0.f,.0625f,639.9375f,640.f,1280.f}) {
        setup(side,96);
        st32(matrix+44,bits(1));st32(matrix+60,0);
        for(unsigned corner=0;corner<8;++corner)
            st32(object+152+16*corner,bits(corner<4 ? -1.f : 1.f));
        auto c=caller();
        original_cull::run(c);
        unsigned status=0;int credit=0;
        const auto current=at1_model_transform::admit(object,fixture_bounds(object),1,false,true,status,credit);
        check(current.visible==(c.r[2].w[0]==0),"native mixed-W edge decision changed");
        check(current.first_depth==bits(-1),"native mixed-W first-corner depth changed");
    }
}

void clip_guardband(float x,float w,bool rejected,float near=.125f) {
    setup(x,96,32,48,w);
    constexpr unsigned state=0x1b00000,micro=0x1b10000,common=0x1b20000,box=0x1b30000;
    store(g_ram+camera+452,bits(near));
    Cpu source{};source.budget=10000000;source.r[16].w[0]=camera;source.r[29].w[0]=sp-32;
    store(g_ram+sp-8,std::uint64_t(0x12c8ac));original_guardband::run(source);
    check(source.pc==0x12c8ac,"camera guardband continuation");
    source.r[4].w[0]=common+224;source.r[5].w[0]=camera+464;source.r[31].w[0]=0x14fa28;
    original_clip_copy::run(source);check(source.pc==0x14fa28,"common clip vector copy");
    check(!std::memcmp(g_ram+common+224,g_ram+camera+464,16),"source clip vector changed");
    const auto extent=std::bit_cast<float>(ld32(common+236))/std::bit_cast<float>(ld32(common+224));
    check(extent>2047.49f&&extent<2047.51f,"source clip must retain GS guardband");
    std::memcpy(g_ram+common,g_ram+matrix,64);
    store(g_ram+micro-4,1u); // Clip allocation count, 16 bytes before its first row.
    for(unsigned lane=0;lane<4;++lane) store(g_ram+micro+16+20*lane,bits(1));
    store(g_ram+state,1u);store(g_ram+state+4,box);store(g_ram+state+8,micro);store(g_ram+state+12,common);
    store(g_ram+box,bits(x));store(g_ram+box+4,bits(96));store(g_ram+box+8,bits(0));
    store(g_ram+box+16,bits(x+32));store(g_ram+box+20,bits(144));store(g_ram+box+24,bits(1));
    Cpu c{};c.budget=10000000;c.r[4].w[0]=state;c.r[29].w[0]=sp;c.r[31].w[0]=0x33c260;
    c.vu0.vf[0].w[3]=bits(1);original_clip::run(c);
    check(c.pc==0x33c260,"original HiP Clip return");
    if(ld32(micro+8)!=unsigned(rejected)) std::cerr<<"Clip x="<<x<<" w="<<w<<" flag="<<ld32(micro+8)<<" expected="<<rejected<<'\n';
    check(ld32(micro+8)==unsigned(rejected),"original HiP Clip guardband visibility");
    at1_geometry::world_resources.clear();
    st32(micro+8,~0u);
    hip_pose::update_visibility(state,c.fcr31);
    check(ld32(micro+8)==unsigned(rejected),"native HiP Clip guardband");
    st32(micro+8,~0u);
    at1_geometry::world_resource_written(micro+8,4);
    hip_pose::update_visibility(state,c.fcr31);
    check(ld32(micro+8)==unsigned(rejected),"native HiP Clip tracks external flags");
    if(!rejected) {
        const auto pose=hip_pose::clip_transforms(micro-16);
        const auto original=pose->at(0);
        auto moved=original;
        moved.world[3][0]=20000.f;
        auto rows=pose->materialize();rows[0]=moved;
        pose->publish(std::make_shared<const hip_pose::ExactClipPose>(rows));
        hip_pose::update_visibility(state,c.fcr31);
        check(ld32(micro+8)==1 && hip_pose::read<scene_source::Matrix>(micro+16)==original.world,
              "visibility consumes the changed native pose with the same source matrices");
        rows[0]=original;
        pose->publish(std::make_shared<const hip_pose::ExactClipPose>(std::move(rows)));
        hip_pose::update_visibility(state,c.fcr31);
        check(ld32(micro+8)==0,"restored native pose reopens visibility");
    }
}
}

#include "native_model_shape_packets.hpp"

namespace {
constexpr unsigned pose_state=0x1b40000, pose_joints=0x1b50000;
constexpr unsigned reference_joints=pose_joints+8192;
constexpr unsigned pose_clips=0x1b60000, pose_pivots=0x1b70000, pose_parent=0x1b80000;
constexpr unsigned frames_state=0x1b90000, frames_tracks=frames_state+64;
constexpr unsigned frames_modes=frames_state+160, frames_times=frames_state+192, frames_values=frames_state+224;
constexpr unsigned sample_times=frames_state+256, sample_values=frames_state+1024;

Cpu call_pose(unsigned at) {
    Cpu c{}; c.r[4].w[0]=at; c.r[29].w[0]=sp; c.r[31].w[0]=0x123450;
    c.vu0.vf[0].w[3]=bits(1.f); c.budget=10000000;
    return c;
}
void near_pose(float actual,float expected,const char *label) {
    if (std::abs(actual-expected)>4e-4f)
        std::cerr<<label<<": "<<actual<<" != "<<expected<<'\n';
    check(std::abs(actual-expected)<=4e-4f,label);
}
void compare_pose(unsigned joint_count) {
    const auto actual_address=ld32(pose_state+4);
    const auto comparison=pose_clips+4096;
    const auto bytes=16+144*joint_count;
    std::vector<std::uint8_t> authored(g_ram+actual_address,g_ram+actual_address+bytes);
    at1_geometry::world_resources.release(comparison,bytes);
    std::memcpy(g_ram+comparison,authored.data(),bytes);
    const auto joint_address=ld32(pose_state);
    const auto &channels=hip_pose::joint_channels(joint_address);
    std::memcpy(g_ram+reference_joints,g_ram+joint_address,16+64*joint_count);
    for(unsigned index=0;index<joint_count;++index)
        std::memcpy(g_ram+reference_joints+16+64*index,&channels.rows[index].local,sizeof(hip_pose::LocalJoint));
    st32(pose_state,reference_joints);
    auto c=call_pose(pose_state);
    original_hrchy::run(c);
    st32(pose_state,joint_address);
    check(c.pc==0x123450,"retail hierarchy returns to its caller");
    std::vector<scene_source::Matrix> expected;
    for (unsigned i=0;i<joint_count;++i) {
        expected.push_back(hip_pose::read<scene_source::Matrix>(actual_address+32+144*i));
        expected.push_back(hip_pose::read<scene_source::Matrix>(actual_address+96+144*i));
    }
    st32(pose_state+4,comparison);
    hip_pose::update_hierarchy(pose_state,ld32(pose_state+12));
    const auto pose=hip_pose::clip_transforms(comparison);
    check(!std::memcmp(g_ram+comparison,authored.data(),bytes),"Hrchy leaves source Clip data intact");
    for (unsigned i=0;i<joint_count;++i)
        for (unsigned type=0;type<2;++type) {
            const auto &actual=type==0 ? pose->at(i).world : pose->at(i).normal;
            for (unsigned col=0;col<4;++col)
                for (unsigned row=0;row<4;++row) {
                    const auto reference=expected[2*i+type][col][row];
                    if (std::abs(actual[col][row]-reference)>4e-4f)
                        std::cerr<<"joint "<<i<<", matrix "<<type<<", column "<<col<<", row "<<row<<": ";
                    near_pose(actual[col][row],reference,"native hierarchy pose vs original");
                }
        }
    st32(pose_state+4,actual_address);
}
// Exercise two source roots, a leaf, and a Clip row absent from Hrchy.
void check_demanded_pose_paths() {
    using namespace hip_pose;
    at1_geometry::world_resources.clear();
    constexpr unsigned hierarchy=0x1930000,joints=0x1931000,clip=0x1932000,vis=0x1933000;
    constexpr unsigned bounds=0x1934000,camera=0x1935000,count=4;
    store(hierarchy,joints);store(hierarchy+4,clip);store(hierarchy+8,0u);
    store(joints+12,count);store(clip+12,count+1);
    for(unsigned i=0;i<count+1;++i) {
        const auto row=clip+block_header+i*clip_stride;
        store(row+16,identity);store(row+80,identity);
        store(bounds+i*32,Vector{2044,2044,0,1});store(bounds+i*32+16,Vector{2052,2052,0,1});
        if(i==count)continue;
        const auto local=joints+block_header+i*joint_stride;
        store(local,Vector{float(i+1),0,0,1});store(local+16,Vector{});store(local+32,Vector{1,1,1,0});
        store(local+52,i==0 ? 2u : i==3 ? 1u : ~0u);
    }
    store(vis,count+1);store(vis+4,bounds);store(vis+8,clip+block_header);store(vis+12,camera);
    store(camera,identity);store(camera+224,Vector{1,1,1,1024});
    update_hierarchy(hierarchy,0);
    const auto pose=clip_transforms(clip);
    const auto retained=pose->exact;
    check(pose->source_cache.joints.empty(),"publishing Hrchy evaluated an undemanded source joint");
    JointPathCache reader;
    check(retained->at(0,reader).world[3][0]==4 && reader.joints[2].revision &&
          !reader.joints[1].revision && !reader.joints[3].revision && pose->source_cache.joints.empty(),
          "a retained exact-pose reader composed an unrelated branch or populated the EE cache");
    check(pose->at(1).world[3][0]==2 && !pose->source_cache.joints[0].revision,
          "an EE attachment query composed an unrequested sibling");
    Word fcr=0;update_visibility(vis,fcr);
    for(unsigned i=0;i<count+1;++i)check(ld32(clip+24+i*clip_stride)==0,"visible source flag");
    pose->source_cache={};
    auto &channels=joint_channels(joints);
    auto changed=channels.rows[2].local;changed.translation[0]=9000;channels.replace(2,changed);
    update_hierarchy(hierarchy,0);
    const auto next=pose->exact;
    check(pose->source_cache.joints.empty() && next->joint_revision(0)!=retained->joint_revision(0) &&
          next->joint_revision(1)==retained->joint_revision(1),"root author invalidated the sibling branch");
    st32(clip+24+3*clip_stride,~0u);at1_geometry::world_resource_written(clip+24+3*clip_stride,4);
    update_visibility(vis,fcr);
    check(ld32(clip+24)==1 && ld32(clip+24+2*clip_stride)==1 && ld32(clip+24+3*clip_stride)==0 &&
          !pose->source_cache.joints[1].revision && !pose->source_cache.joints[3].revision,
          "Clip failed to restore an external flag without recomputing unchanged branches");
    check(retained->at(0,reader).world[3][0]==4 && next->at(0,reader).world[3][0]==9001,
          "an out-of-order exact reader lost the old root");
    // The next source topology disconnects the former parent. Its old rows
    // remain the last values written by Hrchy and survive subsequent authors.
    store(joints+block_header+2*joint_stride+52,2u);store(joints+8,64u);
    at1_geometry::world_resource_written(joints+8,4);
    update_hierarchy(hierarchy,0);
    const auto disconnected=pose->exact;
    check(disconnected->at(0,reader).world[3][0]==9001 && disconnected->at(2,reader).world[3][0]==9000 &&
          disconnected->at(count,reader).world==identity,"topology replacement lost an unreachable Clip row");
    auto sibling=channels.rows[1].local;sibling.translation[0]=16;channels.replace(1,sibling);
    update_hierarchy(hierarchy,0);
    check(pose->at(3).world[3][0]==20 && pose->at(0).world[3][0]==9001 &&
          disconnected->at(3,reader).world[3][0]==6,"a later author rewrote an old pose or its disconnected rows");
    at1_geometry::world_resources.clear();
}
void check_hierarchy_and_attachment() {
    using hip_pose::store;
    using scene_source::Vector;
    using scene_source::Matrix;
    at1_geometry::world_resources.clear();
    constexpr unsigned count=3;
    store(pose_state,pose_joints); store(pose_state+4,pose_clips);
    store(pose_state+8,pose_pivots); store(pose_state+12,pose_parent);
    store(pose_joints+12,count); store(pose_clips+12,count); store(pose_pivots+12,count);
    store(pose_parent,Matrix{{{1.2f,0.2f,0,0},{0.1f,0.7f,0,0},{0,0.25f,1.3f,0},{2,3,7,1}}});
    for (unsigned i=0;i<count;++i) {
        auto joint=pose_joints+16+64*i;
        store(joint,Vector{2.f+i,3.f-i,0.5f+i,1.f});
        store(joint+16,Vector{0.51f+i,0.37f-i,0.5f,0.f});
        store(joint+32,Vector{1.f+i,0.8f,1.5f,0.f});
        store(joint+52,i==0 ? 2u : ~0u); // child before its root, plus an independent root
        store(pose_pivots+16+16*i,Vector{0.5f+i,-0.4f,1.4f,1.f});
    }
    for (unsigned order:{0u,64u,128u,256u,512u,1024u,2048u}) {
        store(pose_joints+8,order);
        at1_geometry::world_resource_written(pose_joints+8,4);
        compare_pose(count);
    }
    store(pose_state+8,0u);
    store(pose_state+12,0u);
    compare_pose(count);
    constexpr unsigned hrchy_node=pose_parent+64;
    store(hrchy_node+24,pose_state);
    check(hip_pose::update_hierarchy_node(hrchy_node),"native Hrchy node resolves current parent");
    const auto pose=hip_pose::clip_transforms(pose_clips);
    const auto stable=pose->revision;
    hip_pose::update_hierarchy_node(hrchy_node);
    check(pose->revision==stable,"unchanged hierarchy leaves its pose stable");
    const auto child=pose->at(0).world, independent=pose->at(1).world, root=pose->at(2).world;
    const auto source_before=hip_pose::read<Matrix>(pose_clips+32);
    const auto &channels=hip_pose::joint_channels(pose_joints);
    auto changed=channels.rows[2].local;
    changed.translation={10.f,20.f,30.f,1.f};
    channels.replace(2,changed);
    hip_pose::update_hierarchy_node(hrchy_node);
    check(child!=pose->at(0).world && independent==pose->at(1).world && root!=pose->at(2).world,
          "a changed root updates exactly its branch");
    check(hip_pose::read<Matrix>(pose_clips+32)==source_before,"a change does not write Clip matrices into RAM");

    const auto expected_world=pose->at(0).world;
    const auto expected_normal=pose->at(0).normal;
    state::Writer checkpoint;
    hip_pose::clip_state(checkpoint);
    state::Writer joint_checkpoint;
    hip_pose::joint_state(joint_checkpoint);
    at1_geometry::world_resources.clear();
    const auto authored_joint=hip_pose::read<hip_pose::LocalJoint>(pose_joints+16+64*2);
    state::Reader truncated_joints(joint_checkpoint.out.data(),joint_checkpoint.out.size()-1);
    bool refused_joint=false;
    try { hip_pose::joint_state(truncated_joints); }
    catch(const std::runtime_error &) { refused_joint=true; }
    check(refused_joint && hip_pose::joint_channels(pose_joints).rows[2].local.translation==authored_joint.translation,
          "truncated Joint state leaves the authored resource intact");
    state::Reader restored_joints(joint_checkpoint.out.data(),joint_checkpoint.out.size());
    hip_pose::joint_state(restored_joints);
    check(hip_pose::joint_channels(pose_joints).rows[2].local.translation==changed.translation,
          "Joint checkpoint restores the live local channel");
    state::Reader truncated(checkpoint.out.data(),checkpoint.out.size()-1);
    bool refused=false;
    try { hip_pose::clip_state(truncated); }
    catch(const std::runtime_error &) { refused=true; }
    check(refused && hip_pose::clip_transforms(pose_clips)->at(0).world==source_before,
          "truncated Clip state leaves the source pose intact");
    state::Reader restored(checkpoint.out.data(),checkpoint.out.size());
    hip_pose::clip_state(restored);
    const auto live_pose=hip_pose::clip_transforms(pose_clips);
    check(live_pose->at(0).world==expected_world && live_pose->at(0).normal==expected_normal,
          "Clip restores its last published pose before another hierarchy update");

    constexpr auto graph=pose_parent+128, descriptor=graph+64, position=descriptor+64, reference_clip=pose_clips+8192;
    store(reference_clip+12,count);
    for(unsigned i=0;i<count;++i) {
        store(reference_clip+28+144*i,(i+1)*19);
        store(reference_clip+32+144*i,live_pose->at(i).world);
        store(pose_clips+28+144*i,(i+1)*19);
    }
    constexpr unsigned blend=pose_parent+512, bind=blend+32, result=bind+256, indices=result+256;
    store(blend,bind);store(blend+4,result);store(blend+8,indices);store(blend+12,0u);
    store(result+12,2u);
    store(indices+16,2u);store(indices+20,0u);
    store(bind+16,hip_pose::identity);
    store(bind+80,Matrix{{{1,1,0,0},{.5f,1,0,0},{0,.25f,1,0},{1,-2,3,1}}});
    store(blend+16,reference_clip);
    auto old_blend=call_pose(blend);
    original_blend::run(old_blend);
    const auto expected_blend=hip_pose::read<std::array<Matrix,2>>(result+16);
    store(result+16,Matrix{});store(result+80,Matrix{});
    store(blend+16,pose_clips);
    auto new_blend=call_pose(blend);
    native_blend::run(new_blend);
    check(new_blend.pc==old_blend.pc && new_blend.budget==old_blend.budget &&
          hip_pose::read<std::array<Matrix,2>>(result+16)==expected_blend,
          "Blend consumes the native pose in authored joint order");
    for(unsigned mode:{0u,1u}) {
        auto basis=call_pose(blend);
        basis.r[5].w[0]=mode;basis.r[6].w[0]=38;basis.vu0.vf[29]=std::bit_cast<Reg128>(Vector{1,1,1,1});
        store(blend+16,reference_clip);
        auto old_basis=basis;
        original_blend_basis::run(old_basis);
        const auto inverse=dynamic_blend::resolve_basis(pose_clips,38,mode).matrix;
        check(std::memcmp(inverse.data(),&old_basis.vu0.vf[17],sizeof(Matrix))==0,
              "native inverse basis consumes the exact Clip row");
    }
    store(object+12,graph);
    store(graph,pose_clips);
    store(graph+4,pose_joints);
    store(object+320,hip_pose::identity);
    store(descriptor+8,0u);
    store(descriptor+16,Vector{10,20,30,1});
    const auto invocation=[&] {
        auto c=call_pose(object);
        c.r[5].w[0]=descriptor; c.r[6].w[0]=position;
        c.r[7].w[0]=position+16; c.r[8].w[0]=position+32;
        return c;
    };
    auto c=invocation();
    check(!hip_pose::query_attachment(c),"cold attachment resolves source payloads");
    hip_pose::owner<hip_pose::Attachment>(graph,32).bind(pose_joints,pose_clips);
    for (const auto &angles:{Vector{0,0,0,0},Vector{.29f,-.79f,.17f,0},Vector{1.7f,.13f,-.5f,0}}) {
        store(descriptor+32,angles);
        c=invocation();
        store(position+28,bits(43.f));
        store(graph,reference_clip);
        original_attachment::run(c);
        store(graph,pose_clips);
        check(c.pc==0x123450,"source attachment returns to caller");
        const auto original=hip_pose::read<std::array<Vector,3>>(position);
        for(bool suspend:{false,true}) {
            at1_geometry::world_resources.release(graph,32);
            store(position,Vector{}); store(position+16,Vector{0,0,0,43.f}); store(position+32,Vector{});
            c=invocation();
            yield_attachment_lookups=suspend;
            native_attachment::run(c,0x1543a8);
            if(suspend) {
                for(const auto &[callee,continuation]:std::array{
                        std::pair{0x33b7a8u,0x154468u},std::pair{0x33b9b0u,0x1546b4u}}) {
                    check(c.pc==(callee|kUnwind) && c.r[31].w[0]==continuation,"attachment lookup suspends before its source continuation");
                    model_call(c,callee);
                    check(c.pc==continuation,"attachment lookup returns its source continuation");
                    native_attachment::run(c,c.pc);
                }
            }
            yield_attachment_lookups=false;
            check(c.pc==0x123450 && c.r[29].w[0]==sp,"cold native attachment returns to caller");
            const auto result=hip_pose::read<std::array<Vector,3>>(position);
            check(result[0]==original[0] && result[2]==original[2],"cold native attachment position and scale");
            check(result[1][3]==43.f,"cold attachment preserves caller W");
            for(unsigned axis=0;axis<3;++axis) {
                const auto delta=std::remainder(result[1][axis]-original[1][axis],6.28318530718f);
                near_pose(delta,0.f,"cold attachment orientation vs original");
            }
        }
        c=invocation();
        check(hip_pose::query_attachment(c) && c.pc==0x123450,"warm attachment queries typed binding");
        const auto result=hip_pose::read<std::array<Vector,3>>(position);
        check(result[0]==original[0] && result[2]==original[2],"native attachment position and scale");
        check(result[1][3]==43.f,"attachment preserves caller W");
        for (unsigned axis=0;axis<3;++axis) {
            const auto delta=std::remainder(result[1][axis]-original[1][axis],6.28318530718f);
            near_pose(delta,0.f,"attachment orientation vs original");
        }
    }
    const auto &active_channels=hip_pose::joint_channels(pose_joints);
    auto scaled=active_channels.rows[0].local;
    scaled.scale={7,5,3,1};
    active_channels.replace(0,scaled);
    c=invocation();
    check(hip_pose::query_attachment(c) && hip_pose::read<Vector>(position+32)==scaled.scale &&
          hip_pose::read<Vector>(pose_joints+48)!=scaled.scale,
          "an attachment reads the current native scale before the next Clip update");
    at1_geometry::world_resources.release(pose_joints,16);
    c=invocation();
    check(!hip_pose::query_attachment(c),"attachment rejects a retired source");
    check(hip_pose::joint_channels(pose_joints).rows[2].local.translation==authored_joint.translation,
          "reused Joint storage starts from the new resource");
    at1_geometry::world_resources.release(pose_clips,16+144*count);
    check(hip_pose::clip_transforms(pose_clips)->at(0).world==source_before,
          "reused Clip storage starts from the new resource");
}

void check_keyed_animation() {
    using hip_pose::store;
    using scene_source::Vector;
    at1_geometry::world_resources.clear();
    store(frames_state,frames_tracks); store(frames_state+4,pose_joints);
    store(frames_state+8,frames_modes); store(frames_state+12,frames_times); store(frames_state+16,frames_values);
    store(frames_tracks+12,5u);
    store(pose_joints+12,3u);
    store(reference_joints+12,3u);
    const Vector initial{13,17,19,23};
    for(unsigned i=0;i<3;++i)
        for(unsigned j=0;j<3;++j)store(pose_joints+16+64*i+16*j,initial);
    constexpr std::array<unsigned,5> modes{1,2,4,8,16};
    constexpr std::array<unsigned,5> targets{0,1,1,2,0};
    for (unsigned track=0;track<modes.size();++track) {
        const auto row=frames_tracks+16+16*track;
        const auto times=sample_times+16*track, values=sample_values+512*track+16;
        store(row,targets[track]); store(row+4,4u); store(row+8,track); store(row+12,track);
        store(frames_modes+4*track,modes[track]); store(frames_times+4*track,times);
        store(frames_values+4*track,values);
        store(times,0u); store(times+4,2u+track); store(times+8,4u+track); store(times+12,10u-track);
        // Translation and scale: the later Hermite track overwrites the
        // earlier linear track on the same joint.
        store(values-16,0x10200u);
        for (unsigned i=0;i<(track==2 || track==3 ? 24u : 8u);++i)
            store(values+16*i,Vector{float(i)+1.f,float(i)*0.4f-1.f,1.1f-float(i),float(i)*.02f});
    }
    for (unsigned frame:{0u,2u,3u,4u,5u,6u,7u,19u,77u,57u}) {
        auto c=call_pose(frames_state);
        c.r[5].w[0]=frame;
        store(frames_state+4,reference_joints);
        for (unsigned i=0;i<3;++i)
            for (unsigned j=0;j<3;++j) store(reference_joints+16+64*i+16*j,initial);
        original_animation::run(c);
        std::array<std::array<Vector,3>,3> original{};
        for (unsigned i=0;i<3;++i)
            original[i]=hip_pose::read<std::array<Vector,3>>(reference_joints+16+64*i);
        store(frames_state+4,pose_joints);
        const auto oldreturn=c.r[2].w[0];
        check(hip_pose::sample_animation(frames_state,frame)==oldreturn,"native Anime returns the original result");
        const auto &channels=hip_pose::joint_channels(pose_joints);
        for (unsigned i=0;i<3;++i) {
            const auto result=std::bit_cast<std::array<Vector,3>>(channels.rows[i].local);
            check(hip_pose::read<Vector>(pose_joints+16+64*i)==initial,
                  "Anime samples without publishing local channels to the source resource");
            for (unsigned j=0;j<3;++j)
                for (unsigned lane=0;lane<4;++lane)
                    near_pose(result[j][lane],original[i][j][lane],"native Anime channel vs original");
        }
        const auto revision=channels.revision;
        const auto expected=channels.rows[1].local.translation;
        check(hip_pose::sample_animation(frames_state,frame)==oldreturn && channels.revision==revision,
              "unchanged Anime frame reuses the sampled channels");
        auto edit=channels.rows[1].local;
        edit.translation={39,41,43,47};
        channels.replace(1,edit);
        check(hip_pose::sample_animation(frames_state,frame)==oldreturn && channels.rows[1].local.translation==expected,
              "Anime reapplies the same frame after a different author edits its destination");
    }
    check(hip_pose::sample_animation(frames_state,0)==0,"Anime samples the start of the clip");
    const auto &channels=hip_pose::joint_channels(pose_joints);
    const auto revision=channels.revision;
    check(hip_pose::sample_animation(frames_state,10)==0 && channels.revision==revision,
          "overlapping tracks commit only their final channels after a wrap");
    constexpr unsigned clock=frames_state+48;
    store(frames_state+32,15u);
    store(clock,29u);
    store(clock+4,0u);
    check(hip_pose::update_animation_node(frames_state,clock)==0 && ld32(clock+8)==15 &&
        ld32(frames_state+32)==16,"Anime external clock keeps an unforced local frame");
    store(clock+4,1u);
    check(hip_pose::update_animation_node(frames_state,clock)==0 && ld32(clock+8)==29 &&
        ld32(frames_state+32)==30,"Anime seeks before sampling and increments afterwards");
}

void check_visual_animation_owner() {
    using hip_pose::store;
    using scene_source::Vector;
    using scene_source::Matrix;
    at1_geometry::world_resources.clear();
    store(pose_state,pose_joints);store(pose_state+4,pose_clips);
    store(pose_state+8,0u);store(pose_state+12,0u);
    store(pose_joints+8,0u);store(pose_joints+12,1u);store(pose_clips+12,1u);
    store(pose_joints+16,Vector{0,0,0,1});store(pose_joints+32,Vector{});
    store(pose_joints+48,Vector{1,1,1,0});store(pose_joints+68,~0u);
    store(frames_state,frames_tracks);store(frames_state+4,pose_joints);
    store(frames_state+8,frames_modes);store(frames_state+12,frames_times);store(frames_state+16,frames_values);
    store(frames_tracks+12,1u);store(frames_tracks+16,0u);store(frames_tracks+20,2u);
    store(frames_tracks+24,0u);store(frames_tracks+28,0u);
    store(frames_modes,2u);store(frames_times,sample_times);store(frames_values,sample_values+16);
    store(sample_times,0u);store(sample_times+4,60u);store(sample_values,0x200u);
    store(sample_values+16,Vector{0,0,0,1});store(sample_values+32,Vector{60,0,0,1});
    visual_cycles=0;hip_pose::sample_animation(frames_state,0);hip_pose::update_hierarchy(pose_state,0);
    visual_cycles=kEeClock/60;hip_pose::sample_animation(frames_state,1);hip_pose::update_hierarchy(pose_state,0);
    const auto transforms=hip_pose::clip_transforms(pose_clips);
    check(bool(transforms->animation),"hierarchy publishes its authored visual owner");
    const auto source_local=hip_pose::joint_channels(pose_joints).rows[0].local;
    const auto source_world=transforms->at(0).world;
    constexpr unsigned output=pose_parent+512,inverse=output+64;
    auto inverse_matrix=hip_pose::identity;inverse_matrix[3][0]=2;
    store(inverse,inverse_matrix);hip_pose::update_blend_matrix(output,pose_clips,0,inverse);
    const auto weighted=hip_pose::blend_animation(output);
    check(weighted.animation==transforms->animation && weighted.joint==0,
          "weighted palette retains the skeleton author instead of endpoint matrices");
    auto previous_binding=std::exchange(hip_scene::binding,{});
    hip_scene::binding.common=pose_parent;
    hip_scene::bind_blend(output);
    const auto material=[&](unsigned index) {
        hip_scene::binding.program=hip_scene::programs[index];
        return hip_scene::model_state(hip_pose::identity,{inverse,inverse,inverse,inverse},{},hip_pose::identity);
    };
    const auto program=std::make_shared<scene_source::WorldModelState>(material(5));
    const auto skin=program->skin;
    check(skin && skin->joints[0]==weighted && skin->matrices[0]==hip_pose::read<Matrix>(output),
          "weighted program retains its authored skin and exact anchor");
    for(unsigned i=0;i<hip_scene::programs.size();++i)if(i!=5)
        check(!material(i).skin,"rigid program retained a preceding weighted skin");
    hip_scene::bind_blend(output);
    check(material(5).skin==skin,"unchanged source skin lost identity across materials");
    hip_scene::binding=std::move(previous_binding);
    scene_source::WorldDraw draw;draw.animation=transforms->animation;draw.program=program;
    const auto before=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
    const auto sampled=visual_state::evaluate(draw,8'333'333);
    near_pose(sampled.model[3][0],.5f,"arbitrary render time evaluates the authored joint");
    check(sampled.normal.has_value() && sampled.skin,"visual normal and skin palette are published");
    near_pose((*sampled.skin)[0][3][0],2.5f,"weighted matrix follows the same visual clock");
    const auto exact_visual=visual_state::evaluate(draw,weighted.time);
    check(exact_visual.skin && *exact_visual.skin==skin->matrices,
          "visual skin anchor preserves authored EE arithmetic exactly");
    check(std::equal(before.begin(),before.end(),g_ram) &&
          hip_pose::joint_channels(pose_joints).rows[0].local.translation==source_local.translation &&
          transforms->at(0).world==source_world,"render evaluation changed EE animation state");
    visual_cycles=2*kEeClock/60;hip_pose::sample_animation(frames_state,2);hip_pose::update_hierarchy(pose_state,0);
    // Keep the old model resource: an omitted raster author must not stop
    // the hierarchy or its weighted palette from receiving numeric updates.
    const auto without_draw=visual_state::evaluate(draw,25'000'000);
    near_pose(without_draw.model[3][0],1.5f,"omitted model draw lost its current hierarchy channels");
    near_pose((*without_draw.skin)[0][3][0],3.5f,"omitted model draw froze its weighted palette");
    const auto retained=visual_state::evaluate(draw,8'333'333);
    near_pose(retained.model[3][0],.5f,"new EE tick mutated an already published skeleton");
    constexpr unsigned next_state=frames_state+2048,next_values=next_state+64;
    store(next_state,frames_tracks);store(next_state+4,pose_joints);
    store(next_state+8,frames_modes);store(next_state+12,frames_times);store(next_state+16,next_values);
    store(next_values,next_values+32);store(next_values+16,0x200u);
    store(next_values+32,Vector{100,0,0,1});store(next_values+48,Vector{160,0,0,1});
    visual_cycles=3*kEeClock/60;hip_pose::sample_animation(next_state,0);hip_pose::update_hierarchy(pose_state,0);
    scene_source::WorldDraw switched;switched.animation=transforms->animation;
    const auto before_switch=visual_state::evaluate(switched,41'666'666);
    near_pose(before_switch.model[3][0],2.5f,"new source clip appeared before its activation time");
    const auto after_switch=visual_state::evaluate(switched,50'000'000);
    near_pose(after_switch.model[3][0],100.f,"source clip activation did not select its exact new pose");
    const auto retained_switch=visual_state::evaluate(draw,50'000'000);
    near_pose(retained_switch.model[3][0],100.f,"an omitted model draw did not receive the clip activation");
    near_pose((*retained_switch.skin)[0][3][0],102.f,"a retained skin palette missed the clip activation");
    store(output,Matrix{});at1_geometry::world_resource_written(output,sizeof(Matrix));
    check(!hip_pose::blend_animation(output).animation,"another palette author invalidates stale joint provenance");
    at1_geometry::world_resources.clear();
    const auto retired=visual_state::evaluate(draw,8'333'333);
    near_pose(retired.model[3][0],.5f,"retiring guest resources changed an in-flight native animation");

    // Native callbacks continue while an unkeyed hierarchy is stationary.
    // A later edit begins at the last idle callback, not at resource birth.
    store(pose_joints+16,Vector{0,0,0,1});store(pose_joints+32,Vector{});
    store(pose_joints+48,Vector{1,1,1,0});store(pose_parent,hip_pose::identity);
    visual_cycles=0;hip_pose::update_hierarchy(pose_state,pose_parent);
    scene_source::WorldDraw idle;idle.animation=hip_pose::clip_transforms(pose_clips)->animation;
    for(unsigned tick=1;tick<=60;++tick) {
        visual_cycles=tick*(kEeClock/60);hip_pose::update_hierarchy(pose_state,pose_parent);
    }
    auto root=hip_pose::identity;root[3][0]=10;store(pose_parent,root);
    const auto &procedural=hip_pose::joint_channels(pose_joints);
    auto local=procedural.rows[0].local;local.translation[0]=4;procedural.replace(0,local);
    visual_cycles=61*(kEeClock/60);hip_pose::update_hierarchy(pose_state,pose_parent);
    near_pose(visual_state::evaluate(idle,995'000'000).model[3][0],0.f,
              "root or procedural motion smeared across the stationary interval");
    near_pose(visual_state::evaluate(idle,1'008'333'333).model[3][0],7.f,
              "root and procedural channels did not share the latest idle anchor");
    near_pose(visual_state::evaluate(idle,1'016'666'666).model[3][0],14.f,
              "the first same-time author did not publish its exact pose");
    local.translation[0]=8;procedural.replace(0,local);
    hip_pose::update_hierarchy(pose_state,pose_parent); // a later author at the same EE time
    near_pose(visual_state::evaluate(idle,1'016'666'666).model[3][0],18.f,
              "a repeated render timestamp kept the preceding author publication");
    near_pose(visual_state::evaluate(idle,1'008'333'333).model[3][0],9.f,
              "same-time procedural authors lost the preceding distinct channel key");
    const auto saved_epoch=scene_source::visual_epoch;
    ++scene_source::visual_epoch;
    hip_pose::update_hierarchy(pose_state,pose_parent);
    const auto reset_pose=hip_pose::clip_transforms(pose_clips);
    check(reset_pose->animation_time==hip_pose::visual_time(),
          "a stationary hierarchy retained a binding from an earlier visual epoch");
    near_pose(visual_state::evaluate(idle,1'016'666'666).model[3][0],0.f,
              "an old draw acquired the root from a new timeline");
    scene_source::WorldDraw after_reset;after_reset.animation=reset_pose->animation;
    local.translation[0]=12;procedural.replace(0,local);
    visual_cycles=62*(kEeClock/60);hip_pose::update_hierarchy(pose_state,pose_parent);
    visual_cycles=0;hip_pose::update_hierarchy(pose_state,pose_parent);
    check(reset_pose->animation_time==hip_pose::visual_time(),"unchanged hierarchy lost the rewound clock");
    near_pose(visual_state::evaluate(after_reset,1'016'666'666).model[3][0],18.f,
              "a same-epoch rewind replaced an older draw's captured root");
    const auto &hierarchy=hip_pose::owner<hip_pose::Hierarchy>(pose_state,16);
    const auto held_locals=hierarchy.local_channels;
    root[3][0]=20;store(pose_parent,root);
    visual_cycles=kEeClock/60;hip_pose::update_hierarchy(pose_state,pose_parent);
    check(hierarchy.local_channels==held_locals && reset_pose->at(0).world[3][0]==32.f,
          "a parent-only pose recopied its local joints or missed the world transform");
    local.translation[0]=3;procedural.replace(0,local);
    hip_pose::update_hierarchy(pose_state,pose_parent);
    check(hierarchy.local_channels!=held_locals && held_locals->at(0).translation[0]==12.f &&
          reset_pose->at(0).world[3][0]==23.f,
          "a joint edit replaced an older publication's local values");
    scene_source::visual_epoch=saved_epoch;
    at1_geometry::world_resources.clear();
    visual_cycles=0;
}

void check_model_camera_author() {
    using namespace at1_model_collection;
    using scene_source::Matrix;
    using scene_source::Vector;
    constexpr unsigned original=0x1850000, original_common=0x1851000;
    constexpr unsigned native=0x1860000, native_common=0x1861000, micro=native_common+1024;
    constexpr Matrix projection{{{2,0,0,.1f},{0,3,-.25f,0},{.25f,0,4,.5f},{7,11,13,1}}};
    constexpr Matrix view{{{0,1,0,0},{1,0,0,0},{0,0,-1,0},{-10,15,-20,1}}};
    constexpr Vector clip{.5f,.5f,100.f,640.f};
    hip_pose::store(0xc26870,projection);hip_pose::store(0xc268b0,view);
    hip_pose::store(0xc26930,hip_pose::clip_product(projection,view));
    st32(original+20,original_common);st32(native+20,native_common);
    const auto run_camera=[&](auto routine,unsigned object,bool yield) {
        auto cpu=call_pose(object);
        yield_model_camera_setup=yield;
        routine(cpu,0x14f7c4);
        if(yield) {
            check(cpu.pc==(0x14f364|kUnwind) && cpu.r[31].w[0]==0x14f7e0,
                  "model camera waits for the genuine program callback");
            model_call(cpu,0x14f364);
            routine(cpu,cpu.pc);
        }
        yield_model_camera_setup=false;
        return cpu;
    };
    for(const auto mode:{CameraFacing::scene,CameraFacing::translation,CameraFacing::joint}) {
        const auto joint=mode==CameraFacing::translation ? -1 : 2;
        st32(original+568,mode!=CameraFacing::scene);st32(original+572,std::uint32_t(joint));
        std::memset(g_ram+original_common,0,128);
        std::memset(g_ram+native_common,0,128);
        hip_pose::store(original_common+224,clip);hip_pose::store(native_common+224,clip);
        publish(native,0,8);
        if(mode!=CameraFacing::scene)face_camera(native,joint);
        hip_scene::bind_model_common(native,native_common);
        const auto expected=run_camera(original_model_camera::run,original,false);
        for(const bool suspend:{false,true}) {
            const auto actual=run_camera(native_model_camera::run,native,suspend);
            const auto matrices=hip_scene::common_camera(native_common);
            check(actual.pc==expected.pc && actual.budget==expected.budget,
                  "model camera preserves both directions of the program callback");
            check(std::memcmp(matrices.combined.data(),g_ram+original_common,64)==0 &&
                  std::memcmp(matrices.view.data(),g_ram+original_common+64,64)==0,
                  "ordinary and billboard models keep the exact source camera projection");
            check(hip_pose::read<Matrix>(native_common)==Matrix{} &&
                  hip_pose::read<Matrix>(native_common+64)==Matrix{},
                  "the model camera reaches consumers without a Common matrix copy");
        }
        hip_pose::Visibility raw_clip, owned_clip;
        auto old_fpu=0u,new_fpu=0u;
        check(raw_clip.update_camera(original_common,old_fpu) &&
              owned_clip.update_camera(native_common,new_fpu) &&
              raw_clip.camera_matrix==owned_clip.camera_matrix &&
              raw_clip.lower==owned_clip.lower && raw_clip.upper==owned_clip.upper,
              "Clip consumes the current camera and clipping parameters from the same model");
        st32(micro+32,0);st32(micro+36,micro+64);st32(micro+40,micro+80);
        st32(micro+44,native_common);st32(micro+52,1);
        st32(micro+64,hip_scene::programs[8]);st32(micro+80,0);
        hip_scene::bind_micro(micro);
        for(unsigned slot=0;slot<8;++slot) {
            const auto captured=hip_scene::binding.uv.sample(16+slot,0);
            check(captured->source_snapshot()->literal_words()==hip_scene::read<hip_scene::UvWord>(original_common+16*slot),
                  "Bank8 can inherit the source camera words in their original slots");
        }
        const auto before=hip_scene::common_camera(native_common);
        state::Writer checkpoint;
        registry.state(checkpoint);
        reset();
        state::Reader restored(checkpoint.out.data(),checkpoint.out.size());
        registry.state(restored);
        const auto after=hip_scene::common_camera(native_common);
        check(after.view==before.view && after.combined==before.combined &&
              registry.find(native)->facing==mode,"camera matrices and facing survive a checkpoint");
        check(retire(native),"camera owner retires with its model");
    }
}

void check_scripted_joint_authors() {
    using hip_pose::store;
    using scene_source::Vector;
    using scene_source::Matrix;
    constexpr unsigned author_object=pose_parent+1536, owner=author_object+1024;
    constexpr unsigned common=owner+256, eye=0xc26a00;
    constexpr Vector initial{.3f,-.5f,.8f,19.f};
    constexpr Matrix view{{{0,1,0,0},{1,0,0,0},{0,0,1,0},{50,60,70,1}}};
    constexpr Matrix projection{{{2,0,0,0},{0,3,0,0},{0,0,4,0},{5,6,7,1}}};
    at1_geometry::world_resources.clear();
    store(author_object+12,owner); store(author_object+20,common);
    store(owner+4,pose_joints);
    store(pose_joints+12,2u);
    store(pose_joints+16+52,~0u); store(pose_joints+16+64+52,0u);
    store(pose_joints+16+64+16,initial);
    store(pose_joints+16+64+32,Vector{2,3,4,0});
    store(author_object+572,1u); store(author_object+520,1u);
    store(0xc26930,view); store(0xc268b0,projection);
    at1_model_collection::publish(author_object,0,6);
    at1_model_collection::face_camera(author_object,1);
    hip_scene::bind_model_common(author_object,common);
    constexpr auto source=pose_joints+16+64, reference=reference_joints+16+64;
    const auto run_original=[&](auto call,const Vector *translation=nullptr) {
        std::memcpy(g_ram+reference_joints,g_ram+pose_joints,16+64*2);
        if(translation)store(reference,*translation);
        store(owner+4,reference_joints);
        auto cpu=call_pose(author_object);
        cpu.r[17].w[0]=author_object;
        set32(cpu.r[15],ld32(author_object+520));
        call(cpu);
        store(owner+4,pose_joints);
        return cpu;
    };
    const auto run_native=[&](auto call,unsigned start,unsigned resume,unsigned end,bool suspend) {
        auto cpu=call_pose(author_object);
        cpu.r[17].w[0]=author_object;
        set32(cpu.r[15],ld32(author_object+520));
        yield_attachment_lookups=suspend;
        call(cpu,start);
        if(suspend) {
            check(cpu.pc==(0x33b9b0|kUnwind) && cpu.r[31].w[0]==resume,
                  "joint resource lookup preserves resumable dispatch");
            model_call(cpu,0x33b9b0);
            check(cpu.pc==resume,"joint resource lookup returns to its author");
            call(cpu,cpu.pc);
        }
        yield_attachment_lookups=false;
        check(cpu.pc==end && cpu.r[29].w[0]==sp,"joint author returns to the live model continuation");
        return cpu;
    };
    const auto &channels=hip_pose::joint_channels(pose_joints);
    for(const auto &point:{Vector{5,17,-24,1},Vector{-20,15,37,1},Vector{0,0,-12,1},
                          Vector{0,5,0,1},Vector{0,0,0,1}}) {
        auto row=channels.rows[1].local;
        row.translation=point; row.euler=initial;
        store(eye,Vector{});
        channels.replace(1,row);
        run_original(original_joint_face::run,&point);
        const auto expected=hip_pose::read<Vector>(reference+16);
        for(bool suspend:{false,true}) {
            channels.replace(1,row);
            store(common,Matrix{}); store(common+64,Matrix{});
            run_native(native_joint_face::run,0x14f924,0x14f99c,0x14fa04,suspend);
            const auto matrices=hip_scene::common_camera(common);
            check(matrices.combined==view && matrices.view==projection &&
                  hip_pose::read<Matrix>(common)==Matrix{} && hip_pose::read<Matrix>(common+64)==Matrix{},
                  "billboard publishes the source camera matrices through the model owner");
            const auto &actual=channels.rows[1].local.euler;
            for(unsigned axis=0;axis<3;++axis)
                near_pose(std::remainder(actual[axis]-expected[axis],6.28318530718f),0.f,
                          "billboard geometry matches the source Euler angles");
            check(actual[3]==initial[3] && hip_pose::read<Vector>(source+16)==initial,
                  "billboard preserves authored W and leaves the source row intact");
        }
    }
    store(author_object+528,Vector{8.3f,-16.2f,3.8f,91.f});
    const auto expected_path=run_original(original_joint_advance::run);
    const auto expected=hip_pose::read<Vector>(reference+16);
    for(bool suspend:{false,true}) {
        auto row=channels.rows[1].local;
        row.euler=initial;
        channels.replace(1,row);
        const auto actual=run_native(native_joint_advance::run,0x14fbf8,0x14fc78,0x14fca4,suspend);
        check(actual.budget==expected_path.budget && actual.fcr31==expected_path.fcr31,
              "wrapped joint offsets keep the live source timing and FP status");
        check(channels.rows[1].local.euler==expected && hip_pose::read<Vector>(source+16)==initial,
              "scripted offsets wrap XYZ exactly and retain the authored W");
    }
    store(author_object+520,~0u);
    const auto unchanged=channels.revision;
    run_native(native_joint_advance::run,0x14fbf8,0x14fc78,0x14fca4,false);
    check(channels.revision==unchanged,"a negative joint selection skips the author");
}

void check_ordered_model(const std::vector<std::uint8_t> &asset,bool retail) {
    (void)model_source(3,{});
    const auto load=[&] {
        std::memset(g_ram+object,0,608);
        std::memcpy(g_ram+rebuild_source_file,asset.data(),asset.size());
        st32(rebuild_source_file+0x3c,rebuild_shape_frame);
        st32(rebuild_shape_link,rebuild_source_file+0x240);
        st32(object+76,rebuild_source_file);
        for(unsigned i=0;i<9;++i) {
            const scene_source::Vector point{i&1u ? 200.f : -200.f,i&2u ? 200.f : -200.f,
                i&4u ? 200.f : -200.f,1.f};
            std::memcpy(g_ram+object+144+16*i,point.data(),16);
        }
        rebuild_heap_cursor=rebuild_heap;
    };
    const auto invoke=[&](auto routine,const scene_source::Vector &depth={}) {
        Cpu cpu{};cpu.budget=1000000;cpu.r[4].w[0]=object;cpu.r[29].w[0]=sp;cpu.r[31].w[0]=0x14f470;
        for(unsigned i=0;i<4;++i)cpu.vu0.vf[16+i].w[3]=bits(depth[i]);
        routine(cpu);
        check(cpu.pc==0x14f470&&cpu.r[29].w[0]==sp,"ordered model operation return");
    };
    const auto publish=[&](unsigned shape) {
        st32(shape_state,shape);
        Cpu cpu{};cpu.r[4].w[0]=shape_state;cpu.r[31].w[0]=0x3384a4;cpu.budget=2000;
        hip_scene::author_part(cpu);
        check(cpu.pc==0x3384a4,"Inventory native Shape preparation return");
        return hip_scene::prepare_part(shape_state,0);
    };

    constexpr unsigned part_offset=16,descriptor_offset=0x90;
    constexpr std::array<scene_source::Vector,5> cameras{{{1,0,0,3},{-1,0,0,4},{0,1,1,3},
        {0.337f,-0.619f,1.281f,0.317f},{0,0,0,8}}};
    std::vector<std::shared_ptr<const hip_scene::Part>> expected;
    for(unsigned phase=0;phase<=cameras.size();++phase) {
        load();
        invoke(original_rebuild::run);
        const auto shape=ld32(rebuild_shape_link)+16;
        check(shape==rebuild_heap+16 && ld32(shape+12)==1,"original rebuilt Shape link");
        if(phase)invoke(original_triangle_order::run,cameras[phase-1]);
        // The SDK walker's extent excludes each record header. Only the
        // fixture decodes the retail writer's inclusive length in the oracle.
        for(const auto offset:{part_offset,descriptor_offset}) {
            const auto length=shape+offset+4;
            st32(length,ld32(length)-4);
        }
        expected.push_back(publish(shape));
        at1_geometry::world_resources.clear();
    }

    load();
    const auto unchanged_source=std::vector(g_ram+rebuild_source_file,g_ram+rebuild_source_file+asset.size());
    invoke(hip_scene::admit_model_order);
    const auto shape=rebuild_source_file+0x250;
    if(retail)check_model_bounds_loader(shape);
    check(rebuild_heap_cursor==rebuild_heap && ld32(rebuild_shape_link)+16==shape,
          "native model admission changed the original Shape link or allocated guest memory");
    // The order owner already decoded the vertices. Reordering the retained
    // mesh must not join a pending RAM write to its old vertex storage.
    const auto vertex=hip_scene::ordered_shapes.at(shape).parts.at(0).sections.at(0).descriptor+16;
    const auto vertex_word=ld32(vertex);
    bool observed_vertex=false;
    defer_ram_write(vertex,4,[&](std::uint8_t *out) {
        std::memcpy(out,&vertex_word,4);
        observed_vertex=true;
    });
    const auto initial=publish(shape);
    auto &materials=hip_scene::part_materials(*initial,shape_state);
    check(initial->sections.size()==1 && !materials.get(0,initial->sections.front().address),
          "retail Inventory Shape must inherit the active material with no section texture selector");
    const auto compare=[&](const hip_scene::Part &old,const hip_scene::Part &next,unsigned phase) {
        check(old.meshes.size()==next.meshes.size(),"ordered Shape changed the source batch count");
        unsigned vertices=0;
        for(unsigned i=0;i<old.meshes.size();++i) {
            const auto &a=old.meshes[i],&b=next.meshes[i];
            const auto &before=*a.source_geometry,&after=*b.source_geometry;
            check(before.count==after.count && before.topology==after.topology &&
                  before.guard_positions()==after.guard_positions() && before.guard_count==after.guard_count,
                  "ordered Shape changed logical neighbours or topology");
            for(unsigned slot=0;slot<before.count;++slot) {
                const auto &original=before.vertex(slot),&native=after.vertex(slot);
                if(std::memcmp(&original,&native,sizeof original)) {
                    std::cerr<<"phase "<<phase<<", mesh "<<i<<", slot "<<slot
                             <<", position "<<original.local[0]<<' '<<original.local[1]<<' '<<original.local[2]
                             <<" -> "<<native.local[0]<<' '<<native.local[1]<<' '<<native.local[2]<<'\n';
                    throw std::runtime_error("ordered Shape changed geometry, appearance or normal dependencies");
                }
            }
            const auto before_prefix=before.normal_rows(),after_prefix=after.normal_rows();
            check(before_prefix.size()==after_prefix.size(),"ordered Shape changed normal prefix extent");
            for(std::size_t row=0;row<before_prefix.size();++row) {
                check(std::bit_cast<std::uint32_t>(before_prefix[row].residual)==std::bit_cast<std::uint32_t>(after_prefix[row].residual),
                      "ordered Shape changed the normal residual");
                for(unsigned j=0;j<4;++j)
                    check(std::bit_cast<std::uint32_t>(before_prefix[row].blend[j])==std::bit_cast<std::uint32_t>(after_prefix[row].blend[j]),
                          "ordered Shape changed the normal blend dependency");
            }
            check(bool(a.input)==bool(b.input),"ordered Shape changed Bank8 input ownership");
            if(a.input) {
                check(a.input->size()==b.input->size(),"ordered Shape changed Bank8 input extent");
                for(unsigned word=0;word<a.input->size();++word)
                    check(a.input->at(word)==b.input->at(word),"ordered Shape changed the Bank8 source inputs");
            }
            vertices+=after.count;
        }
        check(vertices==(retail ? 234u : 12u),"ordered model lost authored vertices");
    };
    compare(*expected.front(),*initial,0);
    const auto &initial_plan=initial->uv_plan(hip_scene::UvMode::animated,true);
    bool order_changed=false;
    const auto bounds=fixture_bounds(object);
    for(unsigned phase=0;phase<cameras.size();++phase) {
        const auto depth=std::bit_cast<hip_scene::DepthRow>(cameras[phase]);
        hip_scene::update_model_order(object,bounds,depth);
        const auto &owner=hip_scene::ordered_shapes.at(shape);
        const auto previous=owner.parts.front().applied_projection;
        Cpu cache{};cache.r[4].w[0]=shape_state;cache.r[31].w[0]=0x3384a4;cache.budget=2000;
        hip_scene::author_part(cache);hip_scene::cached_prepare(cache);
        check(owner.parts.front().applied_projection==previous && !owner.buckets,
              "Shape registration observed pending depth order before selection");
        const auto ordered=hip_scene::prepare_part(shape_state,0);
        check(owner.buckets && !owner.buckets->parameters.ready(),
              "EE prepare_part projected the model bounds or divided the depth interval");
        for(const auto &section:owner.parts.front().sections)
            if(section.frozen_order)check(!section.frozen_order->ready(),
                "EE prepare_part materialized the new triangle order");
        order_changed|=ordered!=initial;
        check(&ordered->uv_plan(hip_scene::UvMode::animated,true)==&initial_plan,
              "depth-only revision recreated the Bank8 producer layout");
        compare(*expected[phase+1],*ordered,phase+1);
        hip_scene::update_model_order(object,bounds,depth);
        check(hip_scene::prepare_part(shape_state,0)==ordered,"unchanged logical order prepared a new mesh");
    }
    check(order_changed,"camera witness left the authored triangle order unchanged");
    check(!observed_vertex && ld32(vertex)==vertex_word && observed_vertex,
          "HiP reordered a resident vertex by observing its source RAM again");
    // Saving a skipped camera update must keep its exact range without
    // rebuilding any mesh or observing more vertex words.
    const auto &owner=hip_scene::ordered_shapes.at(shape);
    const auto last=owner.parts.front().applied_projection;
    hip_scene::update_model_order(object,bounds,std::bit_cast<hip_scene::DepthRow>(cameras.front()));
    check(!owner.buckets,"an undrawn camera already projected the source bounds");
    state::Writer checkpoint;
    hip_scene::source_state(checkpoint);
    check(!owner.buckets && owner.parts.front().applied_projection==last,
          "checkpoint ordered triangles while serializing their source depth range");
    hip_scene::reset_source(false);
    state::Reader restored(checkpoint.out.data(),checkpoint.out.size());
    hip_scene::source_state(restored);
    compare(*expected[1],*hip_scene::prepare_part(shape_state,0),1);
    invoke(hip_scene::retire_model_order);
    check(!ld32(object+96),"released model kept its gameplay activation");
    invoke(hip_scene::admit_model_order);
    compare(*expected.front(),*publish(shape),0);
    invoke(hip_scene::retire_model_order);
    check(std::equal(unchanged_source.begin(),unchanged_source.end(),g_ram+rebuild_source_file),
          "native order wrote into the source model allocation");
}

void check_retail_pose(const std::vector<std::uint8_t> &asset) {
    using hip_pose::store;
    using scene_source::Vector;
    const auto offset=[&](unsigned at) { return rebuild_source_file+at; };
    at1_geometry::world_resources.clear();
    std::memcpy(g_ram+rebuild_source_file,asset.data(),asset.size());
    const auto clip=offset(ld32(offset(0x1e8))+16);
    const auto joints=offset(ld32(offset(0x1d8))+16);
    const auto pivots=offset(ld32(offset(0x1f8))+16);
    const auto track=offset(ld32(offset(0x178))+16);
    const auto times=offset(ld32(offset(0x188))+16);
    const auto values=offset(ld32(offset(0x198))+16);
    check(ld32(clip+12)==2 && ld32(joints+12)==2 && ld32(pivots+12)==2,
        "retail Anime, Hrchy and Shape share two joint and Clip rows");
    check(ld32(track+12)==1 && ld32(times+12)==1 && ld32(values+12)==1,
        "retail Grathnode contains one keyed channel");
    store(pose_state,joints); store(pose_state+4,clip);
    store(pose_state+8,pivots); store(pose_state+12,0u);
    store(frames_state,track); store(frames_state+4,joints);
    store(frames_state+8,frames_modes); store(frames_state+12,frames_times);
    store(frames_state+16,frames_values);
    store(frames_modes,ld32(times+16)); store(frames_times,times+32);
    store(frames_values,values+32);
    const auto rotation=reference_joints+32;
    const auto authored=hip_pose::read<Vector>(joints+32);
    for (auto frame:{0u,37u,120u,239u,372u}) {
        auto c=call_pose(frames_state);
        c.r[5].w[0]=frame;
        std::memcpy(g_ram+reference_joints,g_ram+joints,16+64*2);
        store(frames_state+4,reference_joints);
        original_animation::run(c);
        const auto expected=hip_pose::read<Vector>(rotation);
        store(frames_state+4,joints);
        check(hip_pose::sample_animation(frames_state,frame)==0,"retail Grathnode Anime frame");
        const auto animated=hip_pose::joint_channels(joints).rows[0].local.euler;
        check(hip_pose::read<Vector>(joints+32)==authored,"retail Anime leaves the authored joint resource intact");
        for (unsigned i=0;i<4;++i)
            near_pose(animated[i],expected[i],"retail Grathnode rotation channel");
        compare_pose(2);
    }
}

struct ScrollFixture {
    unsigned model{},group{},shape{},common{};
    std::array<unsigned,3> rows{};
};
ScrollFixture uv_model(unsigned base,std::span<const std::uint8_t> asset,
                       std::span<const std::uint8_t> auv,bool enable) {
    if(base>kRamSize-65536)throw std::runtime_error("UV model fixture exceeds RAM");
    constexpr unsigned shape_offset=0x20ae0;
    constexpr std::array<unsigned,4> section_offsets{0x20b00,0x20d40,0x20f80,0x212c0};
    const auto file=base+1024, group=file+128, chunk=file+256, common=base+8192;
    const auto shape=chunk+16, part=shape+16;
    st32(base+20,common); st32(base+76,file);
    st32(file+12,2u);
    std::memcpy(g_ram+file+16,"Shape",6); st32(file+28,group);
    st32(group,0x00030101u); st32(group+4,0x01000001u); st32(group+16,0x100u);
    st32(group+32,0x00030101u); st32(group+36,0x01000001u); st32(group+40,chunk);
    st32(chunk,0x00030101u); st32(chunk+4,0x01000001u);
    std::memcpy(g_ram+shape,asset.data()+shape_offset,32);
    ScrollFixture fixture{base,group,shape,common};
    unsigned at=part+16;
    for(unsigned i=0;i<fixture.rows.size();++i) {
        const auto first=section_offsets[i], bytes=section_offsets[i+1]-first;
        check(load<unsigned>(asset.data()+first+28)==0,"retail uvtest starts with no mutable coefficients");
        std::memcpy(g_ram+at,asset.data()+first,48);
        auto tail=at+48;
        if(enable) {
            st32(at+28,1);
            fixture.rows[i]=tail;
            st32(tail,bits(i==0 ? .9f : .03f)); st32(tail+4,bits(i==1 ? .97f : .08f));
            st64(tail+8,load<std::uint64_t>(auv.data()+32+8*i));
            if(i==2)st32(tail+12,bits(-.35f)); // distinguish the lower wrap
            tail+=16;
        }
        std::memcpy(g_ram+tail,asset.data()+first+48,bytes-48);
        at=tail+bytes-48;
    }
    st32(part+4,(at-part-16)/4);
    st32(shape+12,1u);
    std::memset(g_ram+common,0x1e,832);
    return fixture;
}

void check_original_auv(const char *model_file,const char *auv_file) {
    using hip_scene::advance_model_uv;
    std::ifstream model_input(model_file,std::ios::binary), auv_input(auv_file,std::ios::binary);
    const std::vector<std::uint8_t> asset((std::istreambuf_iterator<char>(model_input)),{});
    const std::vector<std::uint8_t> auv((std::istreambuf_iterator<char>(auv_input)),{});
    check(asset.size()==137040 && auv.size()==56 && load<unsigned>(auv.data()+16)==3,
          "retail UV validation assets");
    constexpr unsigned reference=0x1c00000,native=0x1c10000;
    for(bool enabled:{false,true})for(bool owned:{false,true}) {
        hip_scene::reset_source(true);
        at1_model_collection::reset();
        at1_geometry::world_resources.clear();
        const auto old=uv_model(reference,asset,auv,enabled);
        const auto now=uv_model(native,asset,auv,enabled);
        if(owned) {
            at1_model_collection::publish(now.model,0,8);
            hip_scene::bind_model_common(now.model,now.common);
            for(const auto offset:{244u,248u,252u})st32(old.common+offset,offset==244 ? bits(.05f) : bits(1.f));
        }
        scroll_group_stub=old.group;
        scroll_shape_stub=old.shape;
        std::array<hip_scene::UvWord,3> original_data{};
        if(enabled)for(unsigned i=0;i<original_data.size();++i)
            original_data[i]=hip_scene::read<hip_scene::UvWord>(now.rows[i]);
        for(unsigned tick=0;tick<130;++tick) {
            auto a=call_pose(old.model), b=call_pose(now.model);
            original_scroll::run(a);
            advance_model_uv(b);
            check(a.pc==b.pc && b.pc==0x123450,"UV animation returns to the model draw site");
            if(owned) {
                const auto appearance=hip_scene::model_appearance(now.common);
                check(std::memcmp(g_ram+old.common+192,appearance.data(),64)==0,
                      "retail AUV overlap with native eye and Clip parameters");
                check(ld32(now.common+192)==0x1e1e1e1eu && ld32(now.common+224)==0x1e1e1e1eu,
                      "retail AUV kept a single native appearance owner");
            } else check(std::memcmp(g_ram+old.common,g_ram+now.common,832)==0,"retail Common phase writes vs original");
            if(enabled)for(unsigned i=0;i<original_data.size();++i) {
                const auto actual=hip_scene::coefficient_value(now.rows[i]);
                const auto expected=hip_scene::read<scene_source::Vector>(old.rows[i]);
                check(actual==expected,"native UV phase, rates and inherited coefficients");
                check(hip_scene::read<hip_scene::UvWord>(now.rows[i])==original_data[i],
                      "advanced UV did not mutate the authored Shape phase");
            }
        }
        if(!enabled)continue;
        state::Writer checkpoint;
        hip_scene::scroll_state(checkpoint);
        const auto before=hip_scene::coefficient_value(now.rows[0]);
        Reg128 seed{};
        seed.w[0]=bits(.7f); seed.w[1]=bits(.3f);
        seed.w[2]=bits(.45f); seed.w[3]=bits(-.43f);
        hip_scene::seed_shape_coefficients(now.rows[0],seed);
        check(hip_scene::coefficient_value(now.rows[0])[0]==.7f && ld32(now.rows[0]+8)==seed.w[2],
              "seed updates native phase and the live rate author");
        state::Reader restored(checkpoint.out.data(),checkpoint.out.size());
        hip_scene::scroll_state(restored);
        check(hip_scene::coefficient_value(now.rows[0])[0]==before[0],"restored UV accumulator");
        at1_geometry::world_resources.release(now.shape,4096);
        check(hip_scene::coefficient_value(now.rows[0])[0]==.9f,"retired UV allocation releases its accumulator");
    }
}

void check_visual_uv_owner() {
    const auto saved_cycles=visual_cycles;
    hip_scene::UvBoundary owner;
    const auto words=[](float u,float v) {return hip_scene::UvWord{
        std::bit_cast<std::uint32_t>(u),std::bit_cast<std::uint32_t>(v)};};
    const auto value=[](const auto &lease,std::int64_t time) {
        return std::bit_cast<float>(lease->source_snapshot()->literal_animation->sample(time)[0]);
    };
    constexpr auto tick=kEeClock/60;
    visual_cycles=0;const auto initial=owner.literal_value(20,words(0,0),true,0x151234);
    visual_cycles=tick;const auto held=owner.literal_value(20,words(0,0),true,0x151234);
    visual_cycles=2*tick;const auto moving=owner.literal_value(20,words(4,-2),true,0x151234);
    const auto t1=scene_source::source_time_ns(tick,kEeClock);
    const auto t2=scene_source::source_time_ns(2*tick,kEeClock);
    check(value(moving,t1/2)==0 && value(moving,t1)==0,"UV owner moved before its authored interval");
    check(std::abs(value(moving,t1+(t2-t1)/2)-2)<0.000002f,"UV owner did not evaluate its authored scroll");
    check(value(initial,t2)==0 && value(held,t2)==0,"UV owner changed an immutable numeric history lease");
    visual_cycles=3*tick;const auto advanced=owner.literal_value(20,words(8,-4),true,0x151234);
    check(std::abs(value(advanced,t1+(t2-t1)/2)-2)<0.000002f,"early UV publication lost the active interval");
    check(value(advanced,t2)==4,"UV owner did not preserve an exact authored key");
    visual_cycles=saved_cycles;
}

void check_appearance_authors() {
    using at1_model_collection::MaterialVector;
    constexpr unsigned authored=0x5930a0, old_model=0x1800000, new_model=0x1810000;
    constexpr unsigned old_common=0x1820000, new_common=0x1821000;
    const auto properties=[](unsigned address) {
        return hip_scene::read<MaterialVector>(address);
    };
    const auto stage=[](unsigned model,unsigned descriptor,bool battle) {
        Cpu c{};
        c.budget=100000;
        set32(c.r[29],sp);
        if(battle) {
            set32(c.r[13],1);
            set32(c.r[16],model-1056);
            set32(c.r[18],descriptor);
            set32(c.r[20],608);set32(c.r[22],608);
            set32(c.r[23],authored+64);
            st32(model-1056+31456,0);
        } else {
            set32(c.r[13],608);
            set32(c.r[17],descriptor);
            set32(c.r[18],authored);
            set32(c.r[20],model);
            set32(c.r[23],model);
            st32(sp+260,model);
            st32(model+30504,0);
        }
        return c;
    };
    unsigned checked{};
    for(unsigned descriptor=0;descriptor<364;++descriptor) {
        const auto program=ld32(authored+96*descriptor+8);
        if(program!=6 && program!=7 && program!=9 && program!=10)continue;
        ++checked;
        for(const bool battle:{false,true}) {
            at1_model_collection::reset();
            for(const auto model:{old_model,new_model}) {
                const auto common=model==old_model ? old_common : new_common;
                std::memset(g_ram+model,0,608);
                std::memset(g_ram+common,0,832);
                for(unsigned lane=0;lane<4;++lane)st32(model+576+4*lane,bits(1.f));
                st32(model+20,common);st32(model+44,program);
                st32(common+244,bits(.05f));st32(common+248,bits(1.f));st32(common+252,bits(1.f));
            }
            at1_model_collection::publish(new_model,0,program);
            hip_scene::bind_model_common(new_model,new_common);
            auto old=stage(old_model,descriptor,battle), now=stage(new_model,descriptor,battle);
            if(battle) {
                original_battle_appearance::run(old);native_battle_appearance::run(now);
            } else {
                original_field_appearance::run(old);native_field_appearance::run(now);
            }
            auto &appearance=at1_model_collection::registry.find(new_model)->appearance;
            check(old.pc==now.pc && old.budget==now.budget && old.fcr31==now.fcr31,
                  "retail HiP appearance author schedule and numeric state");
            check(appearance.rate==hip_scene::read<hip_scene::UvWord>(old_model+552) &&
                  appearance.tint==properties(old_model+576),
                  "field and battle select authored motion periods and scaled RGBA");
            for(unsigned axis=0;axis<2;++axis) {
                appearance.phase[axis]=appearance.rate[axis]&fp::kSign ? 0u : 0x3f7fffffu;
                st32(old_model+544+4*axis,appearance.phase[axis]);
            }
            for(unsigned index=0;index<4;++index) {
                st32(0xc26a00+4*index,bits(float(index)+.125f));
                st32(0xc26a40+4*index,bits(float(index)+.625f));
            }
            for(unsigned step=0;step<4;++step) {
                if(step==1) {
                    hip_scene::model_fade_rgb(new_model,bits(.25f));
                    hip_scene::model_fade_alpha(new_model,bits(.5f));
                    for(unsigned lane=0;lane<4;++lane)st32(old_model+576+4*lane,bits(lane<3 ? .25f : .5f));
                }
                old=Cpu{};now=Cpu{};old.budget=now.budget=100000;
                set32(old.r[4],old_common);set32(now.r[4],new_common);
                set32(old.r[17],old_model);set32(now.r[17],new_model);
                original_model_appearance::run(old);native_model_appearance::run(now);
                const auto applied=hip_scene::model_appearance(new_common);
                check(old.pc==now.pc && old.budget==now.budget && old.fcr31==now.fcr31,
                      "retail HiP appearance update preserves clock and following source callback");
                check(std::memcmp(g_ram+old_common+192,applied.data(),64)==0 &&
                      appearance.phase==hip_scene::read<hip_scene::UvWord>(old_model+544),
                      "native render uses the pre-tick phase and complete tint including alpha");
                check(ld32(new_common+192)==0 && ld32(new_common+224)==0 &&
                      ld32(new_model+544)==0 && ld32(new_model+552)==0,
                      "HiP draw keeps no guest appearance or phase mirror");
            }
        }
    }
    check(checked==244,"retail Banks 6, 7, 9 and 10 descriptor coverage");
    const auto expected=*at1_model_collection::registry.appearance_for(new_common);
    state::Writer checkpoint;
    at1_model_collection::registry.state(checkpoint);
    at1_model_collection::reset();
    check(!at1_model_collection::registry.appearance_for(new_common),"model reset removes Common ownership");
    state::Reader restored(checkpoint.out.data(),checkpoint.out.size());
    at1_model_collection::registry.state(restored);
    check(at1_model_collection::registry.appearance_for(new_common)->phase==expected.phase &&
          at1_model_collection::registry.appearance_for(new_common)->clip==expected.clip,
          "HiP appearance round trip reconstructs reverse Common ownership");
    check(at1_model_collection::retire(new_model) && !at1_model_collection::registry.appearance_for(new_common),
          "model retirement releases Common ownership");
}

void check_retail_appearance_asset(const char *file,unsigned program,unsigned shape_offset) {
    constexpr unsigned authored=0x5930a0, model=0x1830000, common=0x1831000;
    constexpr unsigned reference=0x1840000, reference_common=0x1841000;
    constexpr unsigned resource=0x1870000, shape_state=0x18a0000, part_table=shape_state+64;
    constexpr unsigned micro=shape_state+128, program_table=micro+64, flags_table=micro+80;
    std::ifstream input(file,std::ios::binary);
    const std::vector<std::uint8_t> asset((std::istreambuf_iterator<char>(input)),{});
    check(asset.size()>shape_offset+64,"retail animated Shape asset size");
    const auto shape=resource+shape_offset;
    std::memcpy(g_ram+resource,asset.data(),asset.size());
    check(ld32(shape+12)==1,"retail animated Shape contains one Part");
    st32(shape_state,shape);st32(shape_state+56,part_table);st32(shape_state+16,250);
    st32(part_table,shape+16);
    const auto part=hip_scene::prepare_part(shape_state,0);
    check(!part->meshes.empty() && part->meshes.front().source_geometry,
          "retail animated Shape prepares addressable local geometry");

    unsigned descriptor{};
    const std::string_view authored_name=program==7 ? "lw/holse_main_B/holse_cloud_03n_va_uv" : "lw/nearth/nearth_03_uv";
    for(;descriptor<364;++descriptor) {
        const auto row=authored+96*descriptor;
        const auto name=ld32(row+4);
        if(name && authored_name==reinterpret_cast<const char*>(g_ram+name) &&
           ld32(row+8)==program && ld32(row+48)==3000 && ld32(row+52)==std::uint32_t(-8000))break;
    }
    check(descriptor<364,"retail cloud and sky motion uses signed authored periods");
    auto old=Cpu{}, now=Cpu{};
    for(const auto &[object,node]:{std::pair{model,common},std::pair{reference,reference_common}}) {
        std::memset(g_ram+object,0,608);
        std::memset(g_ram+node,0,832);
        st32(object+20,node);st32(object+44,program);
        st32(node+244,bits(.05f));st32(node+248,bits(1.f));st32(node+252,bits(1.f));
    }
    at1_model_collection::publish(model,0,program);
    hip_scene::bind_model_common(model,common);
    const auto setup=[&](Cpu &cpu,unsigned object) {
        set32(cpu.r[13],608);set32(cpu.r[17],descriptor);set32(cpu.r[18],authored);
        set32(cpu.r[20],object);set32(cpu.r[23],object);set32(cpu.r[29],sp);
        st32(sp+260,object);st32(object+30504,0);
    };
    setup(old,reference);original_field_appearance::run(old);
    setup(now,model);native_field_appearance::run(now);
    st32(micro+32,0);st32(micro+36,program_table);st32(micro+40,flags_table);
    st32(micro+44,common);st32(micro+52,1);
    st32(program_table,hip_scene::programs[program]);st32(flags_table,0);
    const std::array coefficients{common+128,common+144,common+160,common+176};
    for(unsigned tick=0;tick<6;++tick) {
        set32(old.r[4],reference_common);set32(now.r[4],common);
        set32(old.r[17],reference);set32(now.r[17],model);
        original_model_appearance::run(old);native_model_appearance::run(now);
        hip_scene::bind_micro(micro);
        const auto appearance=hip_scene::model_appearance(common);
        const auto renderer=hip_scene::model_state({},coefficients,appearance,hip_scene::common_camera(common).combined);
        check(renderer.program==program && std::memcmp(&renderer.eye,g_ram+reference_common+192,16)==0 &&
              std::memcmp(&renderer.color,g_ram+reference_common+240,16)==0,
              "retail sky or cloud publishes original appearance to its real shader program");
        for(const auto &[slot,offset]:{std::pair{28u,192u},std::pair{30u,224u},std::pair{31u,240u}}) {
            const auto value=hip_scene::binding.uv.sample(slot,tick);
            check(value->source_snapshot()->literal_words()==hip_scene::read<hip_scene::UvWord>(reference_common+offset),
                  "retail typed appearance supplies original UV lineage words");
        }
        check(hip_scene::prepare_part(shape_state,0)==part,
              "moving sky or cloud texture reuses its retail geometry");
    }
    check(at1_model_collection::retire(model),"retail animated model retires");
}

void check_inventory_model(const char *path,bool mixed) {
    std::ifstream input(path,std::ios::binary);
    std::vector<std::uint8_t> asset((std::istreambuf_iterator<char>(input)),{});
    check(asset.size()==17456,"retail Grathnode source size");
    check_retail_pose(asset);
    check_ordered_model(asset,true);
    if(!mixed)return;
    // Replace the source geometry in the same model envelope. Both appearance
    // policies must survive an out-of-order strip and a separate triangle.
    unsigned descriptor=0x2e0;
    for(const auto &[topology,count]:{std::pair{4u,5u},std::pair{3u,3u}}) {
        const std::array header{0u,16u*count,0x80001808u|topology,count};
        std::memcpy(asset.data()+descriptor,header.data(),16);
        descriptor+=16;
        for(unsigned plane=0;plane<4;++plane) {
            for(unsigned i=0;i<count;++i) {
                const scene_source::Vector sample{float(i%2 ? int(i) : -int(i)),float(plane+i),float(plane+i*2),0.125f};
                std::memcpy(asset.data()+descriptor,sample.data(),16);
                descriptor+=16;
            }
        }
    }
    store(asset.data()+0x264,(descriptor-0x270)/4u);
    store(asset.data()+0x274,2u);
    check_ordered_model(asset,false);
    store(asset.data()+0x27c,1u);
    check_ordered_model(asset,false);
}

std::vector<std::pair<std::size_t,std::shared_ptr<scene_source::WorldUvValue>>> uv_preparations;
void long_mixed_model_sections() {
    (void)model_source(4,{3});
    at1_geometry::world_resources.clear();
    // One real-size strip crosses the retained topology/anchor parameters.
    // Small later sections exercise both source buffers and the full UV
    // continuation wrap without inventing a smaller SDK capacity.
    constexpr unsigned sections=1031;
    constexpr std::array<unsigned,7> counts{4,4,5,6,5,5,4};
    struct SectionCoefficients { unsigned first_descriptor,source,count; };
    std::vector<SectionCoefficients> section_coefficients;
    std::vector<std::pair<unsigned,bool>> descriptors;
    auto cursor=authored_section;
    for(unsigned section=0;section<sections;++section) {
        const auto meshes=section && section%3==0 ? 2u : 1u;
        const auto coefficient_count=section%5;
        std::memset(g_ram+cursor,0,48+16*coefficient_count);
        store(g_ram+cursor+4,meshes);
        store(g_ram+cursor+28,coefficient_count);
        const auto coefficient_source=cursor+48;
        cursor=coefficient_source+16*coefficient_count;
        section_coefficients.push_back({cursor,coefficient_source,coefficient_count});
        for(unsigned slot=0;slot<coefficient_count;++slot) {
            const scene_source::Vector value{float(section),float(slot),.5f,-.5f};
            std::memcpy(g_ram+coefficient_source+16*slot,value.data(),16);
        }
        for(unsigned mesh=0;mesh<meshes;++mesh) {
            const auto kind=section ? (section+mesh)%7 : 4u;
            const auto count=section ? counts[kind] : 4200u;
            const auto descriptor=cursor;
            check(cursor+16+64*count<sp-4096,"long source overlaps the retail stack");
            std::memset(g_ram+cursor,0,16);
            store(g_ram+cursor+4,16*count);
            store(g_ram+cursor+8,kind|((section&1u)?16u:0u));
            store(g_ram+cursor+12,count);
            for(unsigned i=0;i<count;++i) {
                const std::array<scene_source::Vector,4> streams{{
                    {float(i)+.125f,float(section)-.25f,float(mesh)+.5f,.1f},
                    {0,0,1,.2f},{float(i)/16.f,float(section)/8.f,.15f,.05f},
                    {320.f+float(i),-2.f-float(mesh),64,128}}};
                for(unsigned stream=0;stream<4;++stream)
                    std::memcpy(g_ram+cursor+16+16*(stream*count+i),streams[stream].data(),16);
            }
            descriptors.emplace_back(descriptor,mesh+1==meshes);
            cursor+=16+64*count;
        }
    }
    store(g_ram+authored_part+4,(cursor-authored_part-16)/4);
    store(g_ram+authored_part+12,sections);
    store(g_ram+shape_packet_ids,0u);
    Cpu prepare{};prepare.r[4].w[0]=shape_state;prepare.r[31].w[0]=0x337d68;
    hip_scene::author_part(prepare);
    const auto prepared=hip_scene::prepare_part(shape_state,0);

    source_batches_seen.clear();source_phase=0;collecting_source=false;
    Cpu c{};c.budget=100000000;c.r[29].w[0]=sp;c.r[31].w[0]=0x14f410;
    c.r[4].w[0]=202;c.r[5].w[0]=250;source_capacity::run(c);
    collecting_source=true;
    bool begin=true;
    for(const auto &[descriptor,last]:descriptors) {
        // 3379B74 resets capacity at each section; it does not consume an
        // additional source continuation. Only a completed batch does so.
        if(begin)source_reset::run(c);
        c.r[4].w[0]=descriptor;c.r[5].w[0]=unsigned(last);
        source_batches::run(c);
        check(c.pc==0x14f410&&c.r[2].w[0]==0,"long retail batch owner result");
        begin=last;
    }
    collecting_source=false;
    check(source_phase>1024,"long mixed sections did not reach UV continuation wrap");
    check(prepared->meshes.size()==source_batches_seen.size(),"long source batch extent");
    for(unsigned m=0;m<prepared->meshes.size();++m) {
        const auto &mesh=prepared->meshes[m];const auto &original=source_batches_seen[m];
        check(mesh.address==original.descriptor&&mesh.buffer==original.phase,
              "long source descriptor and phase");
        check(mesh.geometry&&mesh.geometry->count==original.count,"long source primitive extent");
        check(original.indices.size()==original.count,"long source carry extent");
        const auto local=hip_scene::geometry(original.descriptor);
        for(unsigned i=0;i<original.count;++i) {
            const auto &expected=local->vertices[original.indices[i]];
            const auto &actual=mesh.geometry->vertex(i);
            check(actual.local==expected.local&&actual.normal==expected.normal&&
                  actual.uv==expected.uv&&actual.extra==expected.extra,
                  "long source lost a local or carried vertex");
        }
    }
    check(hip_scene::prepare_part(shape_state,0)==prepared,"long unchanged source lost its lease");

    using UvKind=scene_source::WorldUvExpression::Kind;
    struct ExpectedUv {
        UvKind kind=UvKind::constant;
        std::array<std::uint32_t,2> literal{};
        unsigned batch{},vertex{};
    };
    std::array<ExpectedUv,1024> expected{};
    const auto word=[&](unsigned at,std::array<std::uint32_t,2> value) {
        expected[at&1023u]={UvKind::constant,value,0,0};
    };
    const auto source_words=[&](unsigned at,unsigned source,unsigned count) {
        for(unsigned i=0;i<count;++i)word(at+i,{ld32(source+16*i),ld32(source+16*i+4)});
    };
    constexpr unsigned record=0x1b10000;
    for(unsigned offset=20;offset<48;offset+=4)st32(shape_state+offset,0x3e000001u+offset);
    source_words(0,record+16,8);source_words(10,shape_state+16,2);
    source_words(16,common_source,52);
    word(8,{1,0x20000000});word(9,{0,0x30000000});
    st32(program_table,hip_scene::programs[8]);hip_scene::bind_micro(micro_state);
    at1_geometry::world_submit.store(collect_resident);
    at1_geometry::world_batch_submit.store(collect_model_group);
    at1_geometry::world_retained_submit.store(collect_model_roster);
    at1_geometry::world_uv_prepare.store(+[](Cpu&,unsigned,const std::shared_ptr<scene_source::WorldUvValue> &value) {
        uv_preparations.emplace_back(resident_draws.size(),value);
        return value&&value->source_snapshot();
    });
    resident_draws.clear();
    uv_preparations.clear();
    hip_scene::draw(c,shape_state);
    check(resident_draws.size()==source_batches_seen.size(),"long bank8 source draw extent");
    std::array<bool,4> consumed{};
    unsigned phase=~0u,base=0,output_offset=0;bool side=false;
    ExpectedUv sampled;
    auto next_section=section_coefficients.begin();
    auto next_preparation=uv_preparations.begin();
    std::array<scene_source::Vector,4> expected_coefficients{};
    std::memcpy(expected_coefficients.data(),g_ram+common_source+128,sizeof(expected_coefficients));
    for(unsigned m=0;m<source_batches_seen.size();++m) {
        const auto &original=source_batches_seen[m];
        if(next_section!=section_coefficients.end() && original.descriptor==next_section->first_descriptor) {
            for(unsigned slot=0;slot<next_section->count;++slot) {
                const auto address=next_section->source+16*slot;
                word(24+slot,{ld32(address),ld32(address+4)});
                std::memcpy(expected_coefficients[slot].data(),g_ram+address,16);
            }
            ++next_section;
        }
        check(resident_draws[m].program->coefficients==expected_coefficients,
              "native Shape lost a section coefficient or its inherited suffix");
        if(original.phase!=phase) {
            check(next_preparation!=uv_preparations.end() && next_preparation->first==m &&
                  next_preparation->second==resident_draws[m].program->uv,
                  "HiP group crossed an ordered UV preparation");
            ++next_preparation;
            phase=original.phase;base=side?572:120;side=!side;output_offset=0;
            auto input=base;
            for(unsigned j=m;j<source_batches_seen.size()&&source_batches_seen[j].phase==phase;++j) {
                const auto &batch=source_batches_seen[j];
                const auto flags=ld32(batch.descriptor+8),count=ld32(batch.descriptor+12);
                word(input++,{batch.count|(batch.flush?0x8000u:0u),flags&7u});
                // Retail boot enables both IIP and TME; each descriptor
                // independently retains its authored texturing flag.
                word(input++,{8u|(flags&16u),0});
                for(const auto index:batch.indices)for(unsigned stream=0;stream<4;++stream) {
                    const auto address=batch.descriptor+16+16*(stream*count+index);
                    word(input++,{ld32(address),ld32(address+4)});
                }
            }
            sampled=expected[(28u+phase)&1023u];
        }
        const auto &value=resident_draws[m].program->uv;
        check(value&&value->source_snapshot(),"long bank8 lost its native UV dependency");
        const auto source=value->source_snapshot();
        const auto &actual=*source;
        check(actual.kind==sampled.kind,"long bank8 UV last-writer kind");
        consumed[unsigned(sampled.kind)]=true;
        if(sampled.kind==UvKind::constant)
            check(actual.literal_words()==sampled.literal,"long bank8 UV raw source words");
        else {
            check(actual.geometry==prepared->meshes[sampled.batch].source_geometry&&
                  actual.vertex==sampled.vertex,"long bank8 UV source vertex owner");
            check(actual.program&&actual.program->program==8,"long bank8 lost producer parameters");
        }
        if(m&&source_batches_seen[m-1].phase==phase)
            check(value==resident_draws[m-1].program->uv,"same source batch resampled its UV offset");
        const auto out=base+202+output_offset;
        word(out,{1,0x20000000});word(out+1,{ld32(original.descriptor+8)&7u,0});
        word(out+2,{8u|(ld32(original.descriptor+8)&16u),0});
        word(out+3,{original.count|(original.flush?0x8000u:0u),0x30000000});
        constexpr UvKind kinds[]{UvKind::stq,UvKind::color,UvKind::position};
        for(unsigned i=0;i<original.count;++i)for(unsigned component=0;component<3;++component)
            expected[(out+4+3*i+component)&1023u]={kinds[component],{},m,i};
        output_offset+=4+3*original.count;
    }
    check(next_preparation==uv_preparations.end(),"unexpected extra source UV preparation");
    check(std::all_of(consumed.begin(),consumed.end(),[](bool value){return value;}),
          "long bank8 did not consume raw, STQ, color and projected source values");
    for(unsigned at=0;at<expected.size();++at) {
        const auto &last=expected[at];
        const auto value=hip_scene::binding.uv.sample(at,0);
        const auto source=value->source_snapshot();
        const auto &actual=*source;
        check(actual.kind==last.kind,"long bank8 retained the wrong final writer");
        if(last.kind==UvKind::constant)
            check(actual.literal_words()==last.literal,"long bank8 changed a final raw word");
        else
            check(actual.geometry==prepared->meshes[last.batch].source_geometry&&actual.vertex==last.vertex,
                  "long bank8 changed the final source vertex");
    }
    std::array<hip_scene::UvWord,1024> endpoints;
    for(unsigned at=0;at<endpoints.size();++at)
        endpoints[at]=*scene_source::world_uv_words(hip_scene::binding.uv.sample(at,0));
    state::Writer checkpoint;hip_scene::source_state(checkpoint);
    hip_scene::reset_source(false);
    state::Reader restored(checkpoint.out.data(),checkpoint.out.size());hip_scene::source_state(restored);
    check(hip_scene::binding.input_side==side,"long bank8 checkpoint changed the next input bank");
    for(unsigned at=0;at<expected.size();++at) {
        const auto value=hip_scene::binding.uv.sample(at,0);
        check(value->source_snapshot()->kind==UvKind::constant&&value->source_snapshot()->literal_words()==endpoints[at],
              "long bank8 checkpoint lost a resolved word");
    }
    // The same large part with no sampled dependencies still keeps
    // renderer credit bounded and preserves the identity of every draw.
    st32(program_table,hip_scene::programs[0]);
    hip_scene::bind_micro(micro_state);
    auto animated_draws=std::move(resident_draws);
    resident_draws.clear();
    resident_publications=0;
    hip_scene::draw(c,shape_state);
    check(resident_draws.size()==animated_draws.size() &&
          resident_publications>1 && resident_publications<resident_draws.size(),
          "large HiP part failed to publish in bounded groups");
    for(unsigned m=0;m<resident_draws.size();++m)
        check(resident_draws[m].instance==animated_draws[m].instance &&
              resident_draws[m].resource==animated_draws[m].resource &&
              resident_draws[m].geometry==animated_draws[m].geometry,
              "HiP group changed the authored order or source lease");
    at1_geometry::world_submit.store(nullptr);at1_geometry::world_material.store(nullptr);
    at1_geometry::world_batch_submit.store(nullptr);
    at1_geometry::world_retained_submit.store(nullptr);
    at1_geometry::world_uv_prepare.store(nullptr);
    uv_preparations.clear();
}
#include "native_dynamic_blend_cpu.inc"

}

int main(int argc,char**argv) { try {
    using namespace ps2;check(argc==2||argc==3||argc==4||argc==5||argc==6,"ELF and optional model resources required");
    std::ifstream input(argv[1],std::ios::binary);const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    if(argc==3 && std::string(argv[2])=="--blend-bench") {
        benchmark_dynamic_blend();return 0;
    }
    if(argc==4) {
        check_original_auv(argv[2],argv[3]);
        std::cout<<checks<<" retail HiP UV author and phase checks PASS (ASan/UBSan)\n";
        return 0;
    }
    if(argc==5) {
        check(std::string_view(argv[2])=="--appearance","retail animated resources mode");
        check_retail_appearance_asset(argv[3],7,0x82c0);
        check_retail_appearance_asset(argv[4],10,0x22c0);
        std::cout<<checks<<" retail animated resource checks PASS (ASan/UBSan)\n";
        return 0;
    }
    if(argc==6) {
        for(int i=2;i<argc;++i)check_inventory_model(argv[i],i==2);
        std::cout<<checks<<" retail Inventory constructor and native publication checks PASS (ASan/UBSan)\n";
        return 0;
    }
    check_visual_uv_owner();
    check_appearance_authors();
    check_demanded_pose_paths();
    check_hierarchy_and_attachment();
    check_keyed_animation();
    check_visual_animation_owner();
    check_model_camera_author();
    check_dynamic_blend();
    check_scripted_joint_authors();
    check_model_lifetime_authors();
    check_spatial_bound_authors();
    initial.assign(g_ram,g_ram+kRamSize);source_memory_revision::replace_ram(g_ram);auto &wide=at1_widescreen::session();std::string error;
    paired_first(-80,96,1,false,false);
    paired_first(80,96,1,true,true);
    check(wide.bind_cold_boot(elf,error),"retail bind");
    check(wide.begin_frame(++frame),"native frame");
    for(const auto type:{0u,5u}) {
        paired_first(-80,96,1,false,true,true,type);
        paired_first(680,96,1,false,true,true,type);
        paired_first(80,96,1,true,true,true,type);
        paired_first(-80,96,1,false,true,false,type);
    }
    paired_first(-200,96,1,false,true);
    paired_first(-240,96,1,false,false);
    paired_first(80,-96,1,false,true);
    paired_first(80,-140,1,false,false);
    paired_first(-80,96,10000,false,true);  // no loss on the exact far plane
    paired_first(-80,96,20000,false,false);
    paired_first(-80,96,-1,false,false);
    paired_first(-80,96,0,false,false);
    paired_first(680,96,8,false,true,true,0,8);
    paired_first(680,96,9,false,false,true,0,8);
    ::at1::camera::publish_x_scale(::at1::camera::x_scale({14,9}));
    paired_first(-200,96,1,false,false);
    paired_first(-80,96,1,false,true);
    ::at1::camera::publish_x_scale(::at1::camera::classic_x_scale);
    paired_first(-80,96,1,false,false);
    paired_first(680,96,1,false,false);
    paired_first(80,96,1,true,true);
    ::at1::camera::publish_x_scale(::at1::camera::wide_x_scale);
    for(const auto type:{1u,2u,3u,4u}) {
        paired_sorted(-80,type,true);
        paired_sorted(680,type,true);
        paired_sorted(-240,type,false);
    }
    transforms_and_camera();
    clip_guardband(-80,1,false);clip_guardband(680,1,false);
    clip_guardband(-1800,1,true);clip_guardband(2500,1,true);clip_guardband(-80,20000,true);
    clip_guardband(-80,1,true,1);
    clip_to_packets(-80,false);clip_to_packets(680,false);
    clip_to_packets(-1800,true);clip_to_packets(2500,true);
    resident_models();
    long_mixed_model_sections();
    wide.finish_frame(frame);
    paired_first(-80,96,1,false,false);
    std::cout<<checks<<" original model AOT visibility checks PASS (ASan/UBSan)\n";
    return 0;
} catch(const std::exception &error) { std::cerr<<error.what()<<'\n';return 1; } }
