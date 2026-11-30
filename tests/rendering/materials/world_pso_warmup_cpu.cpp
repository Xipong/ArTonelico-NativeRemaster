// Execute production startup and material lookup with controlled driver failures.
#include "gs/gpu/hwdraw.hpp"
#include <webgpu/wgpu.h>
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
namespace ps2::gs::gpu::hw {
namespace memlog {
WGPURenderPipeline new_rpipe(WGPUDevice device,const WGPURenderPipelineDescriptor *desc) {
    return wgpuDeviceCreateRenderPipeline(device,desc);
}
void del_rpipe(WGPURenderPipeline pipeline) { wgpuRenderPipelineRelease(pipeline); }
}
namespace {
constexpr float g_round=.496f;
#include "world_pso_warmup_production.inc"
}
}
namespace {
using namespace ps2::gs::gpu::hw;
template<class T,unsigned Id=0> T token() { static int value;return reinterpret_cast<T>(&value); }
const auto device=token<WGPUDevice>();
std::mutex driver;
struct Pipeline { bool rejected{},released{}; };
std::deque<Pipeline> resources;
std::vector<WGPUErrorFilter> scopes;
bool reject{},defer{};
WGPUPopErrorScopeCallbackInfo pending=WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
WGPUErrorType pending_error{};

void usable(WGPURenderPipeline handle) {
    assert(handle);
    const auto &p=*reinterpret_cast<const Pipeline *>(handle);
    assert(!p.released&&!p.rejected);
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
extern "C" void wgpuDevicePushErrorScope(WGPUDevice d,WGPUErrorFilter filter) {
    assert(d==device);
    std::lock_guard lock(driver);scopes.push_back(filter);
}
extern "C" WGPURenderPipeline wgpuDeviceCreateRenderPipeline(WGPUDevice d,const WGPURenderPipelineDescriptor *desc) {
    assert(d==device&&desc);
    std::lock_guard lock(driver);
    resources.push_back({reject,false});
    return reinterpret_cast<WGPURenderPipeline>(&resources.back());
}
extern "C" WGPUFuture wgpuDevicePopErrorScope(WGPUDevice d,WGPUPopErrorScopeCallbackInfo callback) {
    assert(d==device&&callback.callback);
    WGPUErrorFilter filter;
    { std::lock_guard lock(driver);assert(!scopes.empty());filter=scopes.back();scopes.pop_back(); }
    const auto error=reject&&filter==WGPUErrorFilter_Validation?WGPUErrorType_Validation:WGPUErrorType_NoError;
    if (defer) { assert(!pending.callback);pending=callback;pending_error=error; }
    else callback.callback(WGPUPopErrorScopeStatus_Success,error,{},callback.userdata1,callback.userdata2);
    return {};
}
extern "C" WGPUBool wgpuDevicePoll(WGPUDevice d,WGPUBool,const WGPUSubmissionIndex *) {
    assert(d==device);
    if (pending.callback) {
        const auto callback=pending;pending=WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        callback.callback(WGPUPopErrorScopeStatus_Success,pending_error,{},callback.userdata1,callback.userdata2);
    }
    return true;
}
extern "C" void wgpuRenderPipelineRelease(WGPURenderPipeline handle) {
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
    g_gpu.render_module=token<WGPUShaderModule>();
    g_gpu.render_pl=token<WGPUPipelineLayout>();
    g_gpu.world_pl=token<WGPUPipelineLayout,1>();
    if (mode=="diagnostics") {
        const PipelineSite site{1310,4,2,1,118};
        auto look=material();
        reject=defer=true;
        assert(!pipeline_for(look,false,false,&site,PipelineUse::Startup));
        reject=defer=false;
        usable(pipeline_for(look,false,false,&site,PipelineUse::Draw));
        // Enough distinct requests to prove logging stays bounded, without
        // depending on a particular budget, key representation or warm list.
        for (unsigned i=0;i<4096;++i) {
            look.mask=i&15u;look.src=(i>>4)%7;look.dst=(i>>7)%7;
            look.ztest=(i>>10)%3;look.zwrite=(i&512u)!=0;
            usable(pipeline_for(look,false,false,&site,PipelineUse::Draw));
        }
    } else {
        reject=mode.ends_with("retry");defer=reject;
        prepare_scene_pipelines(mode.starts_with("batch"));
        reject=defer=false;
        draw_materials(); // optional startup failure must not poison real draws
        if (mode=="batch-qa") {
            const auto key=std::to_string(pipe_key(material(),false,false));
            const auto extra="field:"+key+",model:"+key+",particle:"+key+",particle_model:"+key+",invalid:not-a-key";
            assert(setenv("AT1_RENDER_WARM_KEYS",extra.c_str(),1)==0);
        }
        prepare_scene_pipelines(mode.starts_with("batch"));
        draw_materials();
    }
    assert(scopes.empty()&&!pending.callback);
    for (const auto &p:resources) assert(!p.rejected||p.released);
    std::puts("PASS startup recovery, usable material pipelines and validation cleanup");
}
