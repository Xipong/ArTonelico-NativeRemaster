#include "at1_qmap_atlas.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
std::uint8_t slow_ld8(std::uint32_t){std::abort();}
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint64_t slow_ld64(std::uint32_t){std::abort();}
void slow_st32(std::uint32_t,std::uint32_t){std::abort();}
void slow_st8(std::uint32_t,std::uint8_t){std::abort();}
void slow_st16(std::uint32_t,std::uint16_t){std::abort();}
void slow_st64(std::uint32_t,std::uint64_t){std::abort();}
void slow_ld128(std::uint32_t,Reg128&){std::abort();}
void slow_st128(std::uint32_t,const Reg128&){std::abort();}
bool preempt(Cpu&){std::abort();}
void bad_entry(Cpu&,unsigned){std::abort();}
}
using namespace ps2;
namespace {
constexpr unsigned room=0x1830000,object=0x1860000,stack=0x1f00000;
unsigned projections{};
std::vector<std::pair<unsigned,unsigned>> writes;
void check(bool value,const char *reason) {
    if(!value)throw std::runtime_error(reason);
}

std::vector<unsigned> appearance_actions;
std::vector<std::pair<unsigned,int>> timed_material_actions;
unsigned blend_mode{};
unsigned material_dispatches{};

void retail_sampler(Cpu &,unsigned);
void retail_blend_begin(Cpu &,unsigned);
void retail_blend_callback(Cpu &,unsigned,unsigned);
void retail_hidden_suffix(Cpu &,unsigned);
void retail_screen_blend(Cpu &,unsigned);

void record_material(Cpu &c,unsigned action) {
    appearance_actions.push_back(action);
    timed_material_actions.emplace_back(action,c.budget);
}

bool native_material(Cpu &c,const scene_source::WorldMaterial &material) {
    using Context=scene_source::WorldMaterialContext;
    const auto &context=material.values.contexts[0];
    check(material.values.contexts[1].fields==0,"Qmap leaves secondary material context untouched");
    if(context.fields==Context::clamp) {
        check(context.clamp_value==0 || context.clamp_value==5,"Qmap sampler value and bounds");
        record_material(c,context.clamp_value ? 10 : 0);
    } else {
        check(context.fields==Context::blend,"Qmap material fields");
        check(context.blend_value==(128ull<<32|0x48u) || context.blend_value==(128ull<<32|0x44u),
              "Qmap named blend and fixed alpha");
        blend_mode=context.blend_value&8u ? 3 : 1;
        record_material(c,blend_mode);
    }
    return true;
}

void unit_0003(Cpu &c,unsigned entry,unsigned depth) {
    constexpr auto cache=screen_material_source::material_cache;
    switch(entry) {
    case 225:
        check(c.r[5].w[0]==0 && c.r[6].w[0]==c.r[7].w[0],"retail sampler context");
        record_material(c,c.r[6].w[0] ? 10 : 0);
        for(unsigned i=0;i<6;++i)st32(cache+60+4*i,c.r[6+i].w[0]);
        c.budget-=83;
        break;
    case 229:
        check(c.r[5].w[0]==0 && c.r[7].w[0]==128,"retail blend context and FIX");
        blend_mode=c.r[6].w[0];
        record_material(c,blend_mode);
        st32(cache+44,blend_mode);
        st32(cache+48,c.r[7].w[0]);
        c.budget-=53;
        break;
    case 249:
        return retail_screen_blend(c,depth);
    default:
        throw std::runtime_error("unexpected material service");
    }
    c.pc=c.r[31].w[0];
}

void unit_0016(Cpu &c,unsigned entry,unsigned depth) {
    check(entry==67,"unexpected sampler call");
    ++material_dispatches;
    retail_sampler(c,depth);
}

std::int16_t fixture_mode(unsigned descriptor) {
    return std::int16_t(ld16(ld32(descriptor)+20u*std::int16_t(ld16(descriptor+8))+14u));
}

void unit_0017(Cpu &c,unsigned entry,unsigned depth) {
    if(entry==15) {
        record_material(c,20+blend_mode);
        c.pc=0x15c350u|kUnwind;
        return;
    }
    check(entry==146,"offscreen descriptor callback");
    const auto descriptor=ld32(c.r[5].w[0]);
    const auto type=ld16(descriptor+12);
    if(type==45) {
        appearance_actions.push_back(45);
        st32(c.r[4].w[0]+656,2u);
    }
    if(type==50 || type==51) {
        ++material_dispatches;
        return retail_blend_begin(c,depth);
    }
    if(const auto mode=fixture_mode(descriptor);mode>=256 && (mode&0x100)) {
        blend_mode=3;
        appearance_actions.push_back(blend_mode);
    }
    c.pc=c.r[31].w[0];
}

void unit_0005(Cpu &c,unsigned entry,unsigned depth) {
    ++material_dispatches;
    retail_blend_callback(c,entry,depth);
}

void unit_0018(Cpu &c,unsigned entry,unsigned depth) {
    check(entry==49,"ordered offscreen context operation");
    retail_hidden_suffix(c,depth);
}

#include "retail_field_registry_projection.inc"

void compare(const Cpu &start,bool cached,unsigned depth=0) {
    std::array<std::uint8_t,48> expected{};
    std::fill_n(PS2_RAM+stack-16,expected.size(),0xf3);
    auto retail=start;
    writes.clear();
    retail_call(retail,depth);
    std::memcpy(expected.data(),PS2_RAM+stack-16,expected.size());
    const auto expected_writes=writes;
    const auto before=projections;

    std::fill_n(PS2_RAM+stack-16,expected.size(),0xf3);
    auto owned=start;
    writes.clear();
    native_call(owned,depth);
    check(std::memcmp(&retail,&owned,sizeof owned)==0,"anchor projection CPU/VU, PC or budget differs");
    check(std::memcmp(expected.data(),PS2_RAM+stack-16,expected.size())==0,"anchor projection stack differs");
    check(writes==expected_writes,"anchor projection stack writes or order differ");
    check(projections-before==unsigned(!cached && depth<kMaxDepth),"incorrect source projection reuse");
}

void exercise_field_projection() {
    using projection=at1_qmap_atlas::FieldRegistryProjection;
    copy_to_ram(projection::call_pc,caller_code.data(),caller_code.size());
    copy_to_ram(projection::target_pc,projector_code.data(),projector_code.size());
    st32(room+20,object);
    scene_registry_revision::watch_world_page(stack>>ram_write_pages::shift,true);
    scene_source::world_write_observer.store([](unsigned at,unsigned size){writes.emplace_back(at,size);});

    Cpu root{};
    root.vu0.vf[0].f[3]=1.f;
    for(unsigned i=0;i<4;++i)root.vu0.vf[16+i].f[i]=1.f;
    native_begin(root); // Start without a preceding camera sample.
    native_begin(root); // A stationary pass may learn and reuse room values.

    std::mt19937 random(0xf8a1);
    Cpu input=root;
    set32(input.r[16],room);
    set32(input.r[29],stack);
    for(unsigned i=0;i<512;++i) {
        Reg128 anchor;
        for(auto &value:anchor.w)value=random();
        st128(object+16,anchor);
        set32(input.r[17],(i*67u)&2047u);
        input.budget=static_cast<int>(i)-256;
        input.r[15].d[1]=0x1234567887654321ull;
        for(unsigned j=16;j<20;++j)for(auto &value:input.vu0.vf[j].w)value=random();
        if(i%3==0)input.vu0.vf[0].w[3]=random();
        input.vu0.status=random();
        input.vu0.mac=random();
        compare(input,false);
        input.vu0.status=random();
        input.vu0.mac=random();
        compare(input,true);
        input.vu0.status=random();
        compare(input,true);
    }

    // Same root camera, but a layer controller updated the actual matrix.
    input.vu0.vf[18].w[1]^=1;
    compare(input,false);
    compare(input,true);
    input.vu0.vf[0].w[3]^=1;
    compare(input,false);
    compare(input,true);
    st32(object+20,ld32(object+20)^1);
    compare(input,false);
    compare(input,true);
    set32(input.r[29],stack+4);
    compare(input,false);
    set32(input.r[29],stack);

    // Direct retail path for a moving camera. The call-depth unwind retains
    // the original PC/delay slot and discards this pass's reuse admission.
    root.vu0.vf[16].w[1]^=1;
    native_begin(root);
    compare(input,false);
    native_begin(root);
    compare(input,true);
    compare(input,false,kMaxDepth);
    compare(input,false);
    native_begin(root);
    compare(input,true);

    for(const auto pc:{projection::call_pc,projection::target_pc}) {
        const auto opcode=ld32(pc);
        st32(pc,opcode^1);
        native_begin(root);
        compare(input,false);
        st32(pc,opcode);
        native_begin(root);
        compare(input,true);
    }
    scene_source::world_epoch.fetch_add(1,std::memory_order_release);
    native_begin(root);
    compare(input,false);
    native_begin(root);
    compare(input,false);
    compare(input,true);
}

void check_room_membership() {
    using namespace at1_qmap_atlas;
    using at1_field_rooms::Rooms;
    auto &registry=at1_field_rooms::rooms;
    registry.clear();
    constexpr unsigned count=36, stride=64;
    std::array<unsigned,count> flags{};
    for(unsigned index=0;index<count;++index) {
        const auto address=room+stride*index;
        const auto placement=object+48*index;
        flags[index]=index%2 ? 0x300u : 0x200u;
        if(index==4 || index==25)flags[index]=index==25 ? 0x100u : 0u;
        st32(address+4,29);
        st16(address+16,0);
        st32(address+20,placement);
        st16(address+28,index);
        st16(address+30,9);
        st32(address+40,flags[index]);
        st32(placement,0);
        registry.publish(address);
    }

    const auto compare=[&]<bool Begin>(unsigned index,int budget) {
        Cpu input{};
        input.budget=budget;
        set32(input.r[14],0xd10000u);
        set32(input.r[15],4*index);
        set32(input.r[17],index);
        set32(input.r[22],0x1234u);
        input.r[14].d[1]=0x1234567887654321ull;
        input.r[15].d[1]=0xaabbccddu;
        const auto walk=[&](Cpu &cpu,bool indexed) {
            auto &r=cpu.r;
            bool begin=Begin;
            for(;;begin=true) {
                RegistryMember selection;
                if(indexed)selection=begin ? select_field_registry_member<true>(cpu) :
                    select_field_registry_member<false>(cpu);
                else {
                    if(begin){set32(r[14],0xD10000u);--cpu.budget;}
                    set32(r[14],r[14].w[0]+7712u);
                    set32(r[15],r[15].w[0]+r[14].w[0]);
                    const auto slot=r[17].w[0];
                    set32(r[16],slot<count ? room+stride*slot : 0u);cpu.budget-=5;
                    if(!r[16].d[0]){r[16].d[0]=r[22].d[0];return RegistryMember::end;}
                    set32(r[14],flags[slot]);
                    r[15].d[0]=r[14].d[0]&256u;cpu.budget-=4;
                    if(r[15].d[0]) {
                        r[15].d[0]=r[14].d[0]&512u;cpu.budget-=3;
                        if(!r[15].d[0])return RegistryMember::candidate;
                    }
                    set32(r[17],r[17].w[0]+1u);selection=RegistryMember::skip;
                }
                if(selection!=RegistryMember::skip)return selection;
                r[15].d[0]=r[17].sd[0]<Rooms::max_rooms;
                cpu.budget-=3;
                const bool more=r[15].d[0]!=0;
                set32(r[15],r[17].w[0]<<2);
                if(!more){r[16].d[0]=r[22].d[0];--cpu.budget;return RegistryMember::end;}
                if(cpu.budget<0)return RegistryMember::skip;
            }
        };
        auto expected=input,actual=input;
        const auto expected_member=walk(expected,false);
        const auto actual_member=walk(actual,true);
        check(expected_member==actual_member && actual.r[16].w[0]==expected.r[16].w[0] &&
              actual.r[17].w[0]==expected.r[17].w[0] && actual.budget==expected.budget,
              "indexed room selection retains source ordering, mutations and suspension boundary");
        return actual.r[16].w[0];
    };
    for(int budget:{0,13,16,24,107,500,5000}) {
        compare.template operator()<true>(0,budget);
        compare.template operator()<false>(1,budget);
    }
    check(compare.template operator()<true>(0,5000)==room+stride*25,"first active room");
    registry.set_active(9,4,true);
    flags[4]=0x100u;
    check(compare.template operator()<true>(0,5000)==room+stride*4,"script activation changes membership");
    registry.set_active(9,std::nullopt,false);
    for(auto &value:flags)value&=~0x100u;
    check(compare.template operator()<true>(0,5000)==0x1234u,"script group activation ends field traversal");
    registry.set_active(9,3,true);
    Cpu sorted{};
    sorted.budget=500;
    check(at1_field_rooms::select_ordered_room(sorted)==at1_field_rooms::OrderedRoom::candidate &&
          sorted.r[4].w[0]==room+3*stride,"enabled Type 29 retains its source depth insertion position");
    registry.retire(0);
    check(!registry.address(0),"retired room handle is absent");
    registry.clear();
    check(compare.template operator()<true>(count,5000)==0x1234u,"unloaded location ends traversal");
}

void check_room_appearance() {
    auto &registry=at1_field_rooms::rooms;
    constexpr unsigned roster=object+0x1000, materials=object+0x2000, context=object+0x3000;
    constexpr unsigned descriptor=object+0x4000, mesh=object+0x5000, origin=object+0x6000;
    constexpr unsigned second_context=context+0x400, unregistered=descriptor+0x200;
    constexpr std::array<std::uint16_t,5> types{50,45,51,50,51};
    constexpr std::array<std::uint16_t,5> modes{0,0,512,256,0};
    st32(room+4,29);
    st16(room+16,types.size());
    st32(room+20,roster);
    st32(room+40,0x200);
    for(unsigned i=0;i<types.size();++i) {
        const auto placement=roster+48*i;
        const auto source=descriptor+16*i;
        st32(source,materials+20*i);
        st16(source+8,0);
        st16(source+12,types[i]);
        st16(materials+20*i+14,modes[i]);
        st32(placement,source);
        st32(placement+16,fp::cvt_s_w(i*8u));
        st32(placement+20,0);
        st32(placement+24,0);
        st8(placement+32,0);
        st32(placement+36,mesh+64*i);
        st8(mesh+64*i+40,40);
    }
    st32(roster+48*types.size(),0);
    registry.publish(room);

    st32(0x992ea8+4,0x15f7a4);
    st32(0x992a9c,0x159f38); st32(0x992aa0,0x159f38);
    st32(0x992f84,0x160ccc); st32(0x992f88,0x160ccc);
    screen_source::submit_material.store(native_material);
    const auto visible=[&](unsigned placement,unsigned material_context,unsigned nested=0) {
        Cpu input{};
        input.budget=5000;
        set32(input.r[4],material_context);
        set32(input.r[5],placement);
        set32(input.r[29],stack);
        set32(input.r[31],0x1234);
        set32(input.r[16],0xaf0000);
        set32(input.r[17],0xa00000);
        blend_mode=2;
        appearance_actions.clear();
        timed_material_actions.clear();
        material_dispatches=0;
        const auto route=[&](unsigned pc) {
            return at1_qmap_atlas::route_item<unit_0016,unit_0017,unit_0005>(input,pc,0);
        };
        check(route(0x15f730) && input.pc==0x15f7a4,"kind 1 retains its exact draw entry");
        check(!route(0x15f7a4)&&input.pc==(0x15c350u|kUnwind),"writer suspends with blend live");
        if(nested) {
            const auto outer_stack=input.r[29].w[0];
            set32(input.r[4],second_context);
            set32(input.r[5],nested);
            set32(input.r[31],0x5678);
            check(route(0x15f730) && input.pc==0x15f7a4,"nested kind 1 draw entry");
            check(!route(0x15f7a4) && !route(0x15f7b0) && input.pc==0x5678 &&
                  input.r[29].w[0]==outer_stack,"nested draw restores outer material owner");
        }
        check(!route(0x15f7b0) && input.pc==0x1234 && input.r[29].w[0]==stack &&
              input.r[16].w[0]==0xaf0000 && input.r[17].w[0]==0xa00000,"writer restores caller on resume");
        return std::tuple{timed_material_actions, input.budget, blend_mode, ld32(material_context+656),
            ld32(material_context+660), ld32(screen_material_source::material_cache+44)};
    };
    for(unsigned i:{0u,2u,3u,4u}) {
        const auto placement=roster+48*i;
        st8(placement+32,1);
        copy_to_ram(unregistered,PS2_RAM+placement,48);
        for(auto clamp: {std::pair{0u,0u},std::pair{1u,2u},std::pair{1u,1u}}) {
            st32(context+656,clamp.first);st32(context+660,clamp.second);
            st32(second_context+656,clamp.first);st32(second_context+660,clamp.second);
            st32(screen_material_source::material_cache+44,2);
            const auto expected=visible(unregistered,context);
            check(material_dispatches>=2,"oracle used retail material callbacks");
            st32(screen_material_source::material_cache+44,2);
            check(visible(placement,second_context)==expected && material_dispatches==0,
                  "owned material preserves sampler, source-over and additive pairing across yield");
        }
        st8(placement+32,0);
    }
    const auto outer=roster+48*3;
    const auto inner=roster+48*4;
    for(unsigned address:{outer,inner})st8(address+32,1);
    copy_to_ram(unregistered,PS2_RAM+outer,96);
    const auto mixed_contexts=[&](unsigned outside,unsigned inside) {
        st32(context+656,0); st32(context+660,1);
        st32(second_context+656,2); st32(second_context+660,0);
        st32(screen_material_source::material_cache+44,2);
        auto result=visible(outside,context,inside);
        check(ld32(second_context+656)==1&&ld32(second_context+660)==1,"nested sampler reaches its context");
        return result;
    };
    const auto nested_result=mixed_contexts(unregistered,unregistered+48);
    check(mixed_contexts(outer,inner)==nested_result && material_dispatches==0,
          "nested author inherits live blend and restores the correct enclosing continuation");
    for(unsigned address:{outer,inner})st8(address+32,0);

    const auto rejected_chain=[&](auto function,unsigned inherited) {
        Cpu input{};
        input.budget=5000;
        set32(input.r[4],context);
        set32(input.r[5],room+8);
        set32(input.r[29],stack);
        set32(input.r[31],0x1234);
        st32(context+656,inherited);
        st32(context+660,0);
        blend_mode=2;
        appearance_actions.clear();
        function(input,0);
        check(input.pc==0x1234&&input.r[29].w[0]==stack,"offscreen source return");
        return std::tuple{appearance_actions,blend_mode,ld32(context+656)};
    };
    for(unsigned inherited:{0u,1u}) {
        check(rejected_chain(retail_rejected_field,inherited)==rejected_chain(native_rejected_field,inherited),
              "field rejection retains only the original observable appearance and material changes");
        check(rejected_chain(retail_rejected_depth,inherited)==rejected_chain(native_rejected_depth,inherited),
              "ordered rejection closes inherited state in the original sequence");
    }

    // No inert placements are skipped here, so the complete budget observes
    // identical transitions as well as action order and final state.
    registry.clear();
    constexpr std::array<std::uint16_t,5> active_modes{256,0,768,256,256};
    for(unsigned i=0;i<active_modes.size();++i)st16(materials+20*i+14,active_modes[i]);
    registry.publish(room);
    for(unsigned inherited:{0u,1u}) {
        for(auto lane : {std::pair{&retail_rejected_field,&native_rejected_field},
                         std::pair{&retail_rejected_depth,&native_rejected_depth}}) {
            timed_material_actions.clear();
            const auto expected=rejected_chain(lane.first,inherited);
            const auto schedule=timed_material_actions;
            timed_material_actions.clear();
            check(rejected_chain(lane.second,inherited)==expected && timed_material_actions==schedule,
                  "hidden material scopes preserve context transitions at their source scheduling boundary");
        }
    }

    Cpu effect{};
    set32(effect.r[4],origin);
    set32(effect.r[5],100u);
    set32(effect.r[31],0x1234u);
    effect.f[12]=fp::cvt_s_w(16u);
    registry.approach(effect);
    check(effect.pc==0x1234u && ld8(mesh+40)==100 && ld8(mesh+64+40)==70 &&
          ld8(mesh+128+40)==40 && ld8(mesh+192+40)==40,
          "the source effect updates disabled rooms with authored distance falloff");

    struct StateBuffer final : state::Stream {
        std::vector<std::uint8_t> &data;
        std::size_t offset{};
        StateBuffer(bool writing,std::vector<std::uint8_t> &bytes) : Stream(writing),data(bytes) {}
        void bytes(void *destination,std::size_t size) override {
            if(saving()) {
                const auto *source=static_cast<const std::uint8_t *>(destination);
                data.insert(data.end(),source,source+size);
            } else {
                if(size>data.size()-offset)throw std::runtime_error("truncated test checkpoint");
                std::memcpy(destination,data.data()+offset,size);
                offset+=size;
            }
        }
    };
    registry.set_active(std::int16_t(ld16(room+30)),std::nullopt,true);
    std::vector<std::uint8_t> checkpoint;
    StateBuffer sink(true,checkpoint);
    at1_field_rooms::source_state(sink);
    registry.clear();
    StateBuffer input(false,checkpoint);
    at1_field_rooms::source_state(input);
    Cpu sorted{};
    sorted.budget=500;
    check(at1_field_rooms::select_ordered_room(sorted)==at1_field_rooms::OrderedRoom::candidate &&
          sorted.r[4].w[0]==room,"restored authored order retains scripted activation");
    checkpoint.pop_back();
    StateBuffer truncated(false,checkpoint);
    bool rejected=false;
    try { at1_field_rooms::source_state(truncated); }
    catch(const std::runtime_error &) { rejected=true; }
    check(rejected && registry.address(0)==room,"truncated room checkpoint keeps the current owner");
    registry.clear();
}
}

int main() {
    exercise_field_projection();
    check_room_membership();
    check_room_appearance();
    std::puts("retail Qmap field anchor projection: 512 rooms, changing layer/camera, unwind and RAM proof PASS");
}
