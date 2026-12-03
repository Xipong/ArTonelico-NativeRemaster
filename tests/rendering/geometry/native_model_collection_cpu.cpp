// Run the native owner through its guest callback boundaries, including a
// checkpoint taken while a draw is suspended and a second collection is live.
#include "at1_scene_lists.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned stack=0x1e00000, second_stack=0x1d00000;
constexpr unsigned entry=0x1505e8, done=0x152ca8, draw_yield=0x1ff000;
constexpr unsigned objects=0x1a00000, unloaded=0x1a10000;
constexpr unsigned excluded=6, disabled=7;
constexpr unsigned object(unsigned ordinal) { return objects+608*ordinal; }
constexpr auto bits(float value) { return std::bit_cast<unsigned>(value); }

int thread=1;
bool slice=false, suspend_draw=false, edit_materials=false;
std::vector<unsigned> draws, material_phases, display_phases;
unsigned cameras{};

void require(bool ok,const char *why) { if(!ok) throw std::runtime_error(why); }

void prepare() {
    constexpr std::array<unsigned,10> types{2,3,2,1,4,4,2,3,5,0};
    constexpr std::array<float,10> depths{1,3,3,2,3,1,4,2,3,3};
    st32(0xa77af4,bits(4095.f));
    std::memcpy(g_ram+0xc26930,&at1_model_transform::identity,sizeof(at1_model_transform::identity));
    hip_scene::ordered_models.clear();hip_scene::ordered_shapes.clear();
    for(unsigned i=0;i<types.size();++i) {
        st32(object(i)+44,0);
        st32(object(i)+88,types[i]);
        st32(object(i)+108,99);
        st32(object(i)+288,i!=excluded);
        for(unsigned corner=0;corner<8;++corner) {
            st32(object(i)+144+16*corner,bits(-500.f));
            st32(object(i)+156+16*corner,bits(depths[i]));
        }
        std::memcpy(g_ram+object(i)+320,&at1_model_transform::identity,sizeof(at1_model_transform::identity));
        std::memcpy(g_ram+object(i)+384,&at1_model_transform::identity,sizeof(at1_model_transform::identity));
        st32(object(i)+308,128+i);
        st32(object(i)+512,i!=disabled);
        st32(object(i)+596,i==0 || i>=8);
        if(types[i]==1 || types[i]==2) {
            hip_scene::ordered_models.emplace(object(i),object(i));
            hip_scene::ordered_shapes[object(i)].object=object(i);
        }
    }
    draws.clear();
    material_phases.clear();
    display_phases.clear();
    cameras=0;
}

Cpu start(unsigned sp,unsigned count,int budget,unsigned base=objects) {
    Cpu cpu{};
    set32(cpu.r[4],base); set32(cpu.r[5],count);
    set32(cpu.r[29],sp); set32(cpu.r[31],done);
    cpu.r[16].d[0]=0x1234;
    cpu.budget=budget;
    return cpu;
}
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(unsigned) { throw std::runtime_error("slow byte read"); }
std::uint16_t slow_ld16(unsigned) { throw std::runtime_error("slow halfword read"); }
std::uint32_t slow_ld32(unsigned) { throw std::runtime_error("slow word read"); }
std::uint64_t slow_ld64(unsigned) { throw std::runtime_error("slow doubleword read"); }
void slow_ld128(unsigned,Reg128 &) { throw std::runtime_error("slow quadword read"); }
void slow_st32(unsigned,std::uint32_t) { throw std::runtime_error("slow word write"); }
void slow_st64(unsigned,std::uint64_t) { throw std::runtime_error("slow doubleword write"); }
void slow_st128(unsigned,const Reg128 &) { throw std::runtime_error("slow quadword write"); }

bool preempt(Cpu &) {
    if(!slice) throw std::runtime_error("unexpected budget exit");
    return true;
}
namespace kernel { int current_thread() { return thread; } }
namespace at1_widescreen { Patch &session() noexcept { static Patch viewport;return viewport; } }

void bad_entry(Cpu &,unsigned) { throw std::runtime_error("unexpected continuation"); }
void dispatch(Cpu &cpu,unsigned,unsigned) {
    const auto model=cpu.r[4].w[0];
    const auto ordinal=(model-objects)/608;
    switch(cpu.pc) {
    case 0x14f7c4:
        if(ordinal>=8)require(ld32(model+596)!=0,"unloaded unsorted model reached the author");
        require(ld32(model+44)==ld32(model+308),"material not visible at the draw boundary");
        draws.push_back(ordinal);
        if(ordinal==2 && edit_materials) {
            st32(object(3)+88,4);
            st32(object(5)+88,1);
            st32(object(5)+308,219);
            if(suspend_draw) {
                suspend_draw=false;
                cpu.pc=draw_yield|kUnwind;
                return;
            }
        }
        break;
    case 0x12c888:
        ++cameras;
        break;
    case 0x10ec9c:
        require(model==0xade9c0,"display callback address changed");
        display_phases.push_back(cpu.r[5].w[0]);
        break;
    case 0x10e8f8:
    case 0x10e6b8:
        require(model==0xade9c0 && cpu.r[5].d[0]==0,"display callback arguments changed");
        material_phases.push_back(cpu.r[6].w[0]);
        break;
    default: throw std::runtime_error("unexpected callback from the model collection");
    }
    cpu.pc=cpu.r[31].w[0];
}
}

namespace {
void check_result(const Cpu &cpu,unsigned sp,bool changed) {
    const std::vector<unsigned> expected=changed ? std::vector<unsigned>{8,9,2,1,0,5,4,3} :
        std::vector<unsigned>{8,9,2,1,0,3,4,5};
    require(cpu.pc==done && cpu.r[29].w[0]==sp && cpu.r[16].d[0]==0x1234,"caller continuation or registers changed");
    for(unsigned ordinal:{0u,2u,3u})
        require(hip_scene::ordered_shapes.at(object(ordinal)).projection.has_value(),"visible model lost triangle admission");
    require(!hip_scene::ordered_shapes.at(object(excluded)).projection.has_value(),"rejected model reached triangle admission");
    require(draws==expected,"depth, tie, or live material/ordinal order changed");
    require(material_phases==std::vector<unsigned>{1,3,1},"phase effects changed");
    require(cameras==2 && display_phases==std::vector<unsigned>{0,2},"background pass ordering changed");
    require(ld32(object(excluded)+108)==1 && ld32(object(disabled)+108)==0, "visibility fields changed");
    require(ld32(object(0)+124)==bits(1) && ld32(object(2)+124)==bits(3), "projected depths changed");
    require(ld32(object(8)+108)==99 && ld32(object(9)+108)==99,"unsorted model was touched");
}

void roundtrip() {
    state::Writer writer;
    at1_model_collection::source_state(writer);
    at1_model_collection::reset();
    state::Reader reader(writer.out.data(),writer.out.size());
    at1_model_collection::source_state(reader);
}
}

int main() try {
    prepare();
    auto cpu=start(stack,10,120000);
    constexpr unsigned retired_bucket_bytes=32768, native_frame_bytes=16;
    constexpr std::uint8_t bucket_pattern=0xa5;
    auto *const retired_buckets=g_ram+stack-native_frame_bytes-retired_bucket_bytes;
    std::fill_n(retired_buckets,retired_bucket_bytes,bucket_pattern);
    at1_scene_lists::model_pass(cpu,entry,0);
    check_result(cpu,stack,false);
    require(std::all_of(retired_buckets,retired_buckets+retired_bucket_bytes,
                        [=](std::uint8_t byte){return byte==bucket_pattern;}),
            "retired bucket workspace was written");

    prepare();
    cpu=start(stack,10,120000,unloaded);
    at1_scene_lists::model_pass(cpu,entry,0);
    require(cpu.pc==done && cpu.r[29].w[0]==stack,"unloaded range did not return");
    require(draws.empty() && cameras==0,"unloaded range reached model submission");

    prepare();
    cpu=start(stack,10,38);
    slice=edit_materials=suspend_draw=true;
    at1_scene_lists::model_pass(cpu,entry,0);
    require(cpu.pc==(0x150628|kUnwind),"active model range did not suspend");
    // Interleave a second guest thread before the first collection resumes.
    // Its empty pass uses the same continuation PCs but a distinct owner.
    thread=2;
    auto nested=start(second_stack,10,38,unloaded);
    at1_scene_lists::model_pass(nested,entry,0);
    require(nested.pc==(0x150628|kUnwind),"second collection did not suspend");
    roundtrip();
    nested.budget=120000;
    at1_scene_lists::model_pass(nested,nested.pc&~kUnwind,0);
    require(nested.pc==done && nested.r[29].w[0]==second_stack,"second collection corrupted resume");

    thread=1;
    bool checkpointed_draw=false, checkpointed_order=false;
    for(unsigned i=0;cpu.pc!=done;++i) {
        require(i<1000,"collection stuck while resuming");
        auto pc=cpu.pc&~kUnwind;
        cpu.budget=997;
        if(pc==0x150170) {
            const auto *active=at1_model_collection::find(thread,cpu.r[29].w[0]);
            require(active!=nullptr,"model admission lost its continuation");
            // End each remaining active admission at a native boundary. The
            // two unsorted records then leave one depth-key iteration to run.
            cpu.budget=active->ordinal<8 ? 1 : 50;
        }
        if(pc==0x150304 && !checkpointed_order) {
            roundtrip();
            checkpointed_order=true;
        }
        if(pc==draw_yield) {
            require(cpu.r[31].w[0]==0x15040c,"wrong continuation after a suspended draw");
            roundtrip();
            checkpointed_draw=true;
            pc=cpu.r[31].w[0];
        }
        at1_scene_lists::model_pass(cpu,pc,0);
    }
    require(checkpointed_draw && checkpointed_order,"checkpoints did not exercise material and order continuations");
    check_result(cpu,stack,true);
    std::puts("Native model collection, callback resume, thread interleave, and checkpoints PASS");
    return 0;
} catch(const std::exception &error) { std::fprintf(stderr,"%s\n",error.what()); return 1; }
