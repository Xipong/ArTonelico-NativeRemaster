// Execute production startup and material lookup with controlled driver failures.
#include "render/gpu/hwdraw.hpp"
#include <at1/hal.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ps2::hitch { bool on() { return std::getenv("PS2_HITCH_LOG")!=nullptr; } }
namespace ps2::tail_trace {
using Clock=std::chrono::steady_clock;
constexpr std::uint64_t source_frame=0;
bool includes(std::uint64_t) { return false; }
void event(const char *,std::uint64_t,std::uint64_t,std::uint64_t,Clock::time_point,Clock::time_point) {}
}
namespace ps2::renderer::gpu::hw {
namespace memlog {
At1HalRenderPipeline new_rpipe(At1HalDevice device,const At1HalRenderPipelineDescriptor *desc) {
    return at1HalDeviceCreateRenderPipeline(device,desc);
}
void del_rpipe(At1HalRenderPipeline pipeline) { at1HalRenderPipelineRelease(pipeline); }
}
namespace {
constexpr float g_round=.496f;
#include "world_pso_warmup_production.inc"
}
}
namespace {
using namespace ps2::renderer::gpu::hw;
template<class T,unsigned Id=0> T token() { static int value;return reinterpret_cast<T>(&value); }
const auto device=token<At1HalDevice>();
std::mutex driver;
struct Pipeline { bool released{}; };
std::deque<Pipeline> resources;
bool reject{};

void usable(At1HalRenderPipeline handle) {
    assert(handle);
    const auto &p=*reinterpret_cast<const Pipeline *>(handle);
    assert(!p.released);
}
Look material() {
    std::uint32_t setup[40]{};
    setup[0]=512u|2048u|8u|64u;
    setup[3]=1;setup[6]=0x31;
    setup[7]=(0x44u<<12)|(2u<<8)|(2u<<4)|5u;
    setup[9]=64;
    auto look=classify(setup,true);
    assert(look.ok&&!look.skip);
    look.sloped_depth=true;look.native_compose=true;
    return look;
}
void draw_materials() {
    const PipelineSite source{1310,4,2,1,118};
    for (auto path:{WorldPath::none,WorldPath::field,WorldPath::model,WorldPath::particle,WorldPath::particle_model}) {
        for (bool depth:{false,true}) {
            const auto look=material();
            usable(pipeline_for(look,depth,false,&source,PipelineUse::Draw,path));
            usable(pipeline_for(look,depth,false,&source,PipelineUse::Draw,path));
        }
    }
}
}
extern "C" At1HalRenderPipeline at1HalDeviceCreateRenderPipeline(At1HalDevice d,const At1HalRenderPipelineDescriptor *desc) {
    assert(d==device&&desc);
    std::lock_guard lock(driver);
    if (reject) return nullptr;
    resources.emplace_back();
    return reinterpret_cast<At1HalRenderPipeline>(&resources.back());
}
extern "C" void at1HalRenderPipelineRelease(At1HalRenderPipeline handle) {
    assert(handle);
    std::lock_guard lock(driver);
    auto &p=*reinterpret_cast<Pipeline *>(handle);assert(!p.released);p.released=true;
}
int main(int argc,char **argv) {
    assert(argc==2);
    const std::string_view mode=argv[1];
    Context context{};context.device=device;
    context.localized_title_rgba8=mode=="localized";
    g_gpu.ctx=&context;
    g_gpu.render_module=token<At1HalShaderModule>();
    g_gpu.render_pl=token<At1HalPipelineLayout>();
    g_gpu.world_pl=token<At1HalPipelineLayout,1>();
    if (mode=="diagnostics") {
        const PipelineSite site{1310,4,2,1,118};
        auto look=material();
        reject=true;
        assert(!pipeline_for(look,false,false,&site,PipelineUse::Startup));
        reject=false;
        usable(pipeline_for(look,false,false,&site,PipelineUse::Draw));
        // Enough distinct requests to prove logging stays bounded, without
        // depending on a particular budget, key representation or warm list.
        for (unsigned i=0;i<4096;++i) {
            look.mask=i&15u;look.src=(i>>4)%7;look.dst=(i>>7)%7;
            look.ztest=(i>>10)%3;look.zwrite=(i&512u)!=0;
            usable(pipeline_for(look,false,false,&site,PipelineUse::Draw));
        }
    } else {
        reject=mode.ends_with("retry");
        prepare_scene_pipelines(mode.starts_with("batch"));
        reject=false;
        draw_materials(); // optional startup failure must not poison real draws
        if (mode=="batch-qa") {
            const auto key=std::to_string(pipe_key(material(),false,false));
            const auto extra="field:"+key+",model:"+key+",particle:"+key+",particle_model:"+key+",invalid:not-a-key";
            assert(setenv("AT1_RENDER_WARM_KEYS",extra.c_str(),1)==0);
        }
        prepare_scene_pipelines(mode.starts_with("batch"));
        draw_materials();
    }
    std::puts("PASS startup recovery, usable material pipelines");
}
