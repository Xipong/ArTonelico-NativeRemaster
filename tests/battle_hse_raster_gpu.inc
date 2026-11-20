// Include after the untouched gpu.cpp. The CPU route records at the WebGPU
// ABI; the offscreen route uses real WebGPU. Neither creates a surface.
#include <cassert>
#include "ps2/crash.hpp"
#ifndef AT1_HSE_OFFSCREEN
namespace {
struct Encoded {unsigned param{},x{},y{};};
struct Submitted {
    std::vector<std::uint32_t> arena,params;
    std::vector<Encoded> commands;
};
std::vector<Submitted> submits;
std::vector<WGPUQueueWorkDoneCallbackInfo> callbacks;
Submitted recording;
unsigned parameter;
char handles[8];
}
#endif
namespace ps2::gs::gpu {
namespace {unsigned split{},kicks{};}
void fixture_init(){
#ifdef AT1_HSE_OFFSCREEN
    assert(init(Mode::primary,nullptr));
#else
    g_mode=Mode::primary;g_scale=1;g_tile=16;
    tiles::configure(1,16);
    swizzle_tables(g_swizzle);
    dec_reset();
    g_device=reinterpret_cast<WGPUDevice>(handles+0);
    g_queue=reinterpret_cast<WGPUQueue>(handles+1);
    g_group=reinterpret_cast<WGPUBindGroup>(handles+2);
    g_data=reinterpret_cast<WGPUBuffer>(handles+3);
    g_params=reinterpret_cast<WGPUBuffer>(handles+4);
    g_data_size=g_params_size=1u<<20;
#endif
}
void fixture_step(const char *why){split=std::strcmp(why,"split")==0?1:2;}
void fixture_draw(const State &original,const Vertex *v,int count){
    // Same real GS scope and identities; change only the submit/batch cuts.
    auto &st=const_cast<State &>(original);
    const auto fb=st.ctx[0].frame;
    if(split==1 && kicks==1){st.ctx[0].frame=(fb&~511ull)|96;++g_setup_generation;}
    draw(original,v,count);
    if(split==1 && kicks==1){st.ctx[0].frame=fb;++g_setup_generation;}
    if(split==2 && kicks==0)flush_batch();
    ++kicks;
}
void fixture_submit(bool open){
    if(!open)flush_batch();
    else assert(g_shapes.begin==kPrimWords && g_shapes.size()==kPrimWords);
    submit();
    post::drain();
}
void fixture_verify(){
#ifndef AT1_HSE_OFFSCREEN
    std::lock_guard lock(hse::mutex);
    for(const auto &s:hse::slots)for(unsigned i=0;i<s.result.count;++i){
        const auto &kick=s.result.kicks[i];
        const auto &r=s.raster[kick.xyz2_ordinal-3];
        if(!r.submission)continue;
        assert(r.stage==hse::RasterStage::submitted);
        const auto &sub=submits.at(r.submission-1);
        const auto &cmd=sub.commands.at(r.command);
        assert(cmd.param==r.param && cmd.x==r.x && cmd.y==r.y);
        const auto exact=[](const auto &words,const auto &actual,std::size_t off){
            assert(off<=actual.size()&&words.size()<=actual.size()-off);
            assert(std::equal(words.begin(),words.end(),actual.begin()+off));
        };
        exact(r.shape,sub.arena,r.word);
        exact(r.setup,sub.arena,r.params[2]+r.shape[0]*kSetupWords);
        exact(r.params,sub.params,r.param*kParamStride/4);
        const auto z0=std::int64_t(kick.vertices[0][2]);
        assert(r.shape[24]==z0);
        for(unsigned v=1;v<3;++v)
            assert(std::bit_cast<float>(r.shape[24+v])==float(std::int64_t(kick.vertices[v][2])-z0));
    }
#endif
}
void fixture_finish(bool success,bool per_submit){
#ifdef AT1_HSE_OFFSCREEN
    // Force driver progress only in the fixture. HSE's own callback must
    // advance each receipt before the caller checks the report.
    assert(success && !per_submit && wait_gpu());
#else
    if(per_submit)assert(callbacks.size()==2);
    for(unsigned i=0;i<callbacks.size();++i){
        const auto &cb=callbacks[i];
        cb.callback(success&&(!per_submit||i==0)?WGPUQueueWorkDoneStatus_Success:WGPUQueueWorkDoneStatus_Error,{},cb.userdata1,cb.userdata2);
    }
    callbacks.clear();
#endif
}
}
namespace ps2 {
Options g_options;
std::uint64_t frame_count(){return 1;}
void native_pointer_presented(std::uint64_t token,bool,bool){assert(!token);}
void native_pointer_presented(std::uint64_t token,bool){assert(!token);}
namespace crash {void enter_thread(Thread){}}
}
#ifndef AT1_HSE_OFFSCREEN
extern const char kWindowUiShader[]="forbidden in HSE CPU fixture";
extern "C" {
void wgpuQueueWriteBuffer(WGPUQueue,WGPUBuffer buffer,std::uint64_t offset,const void *source,std::size_t bytes){
    if(!bytes)return;
    assert(buffer==reinterpret_cast<WGPUBuffer>(handles+3)||buffer==reinterpret_cast<WGPUBuffer>(handles+4));
    auto &words=buffer==reinterpret_cast<WGPUBuffer>(handles+3)?recording.arena:recording.params;
    assert(offset%4==0 && bytes%4==0);
    words.resize(std::max<std::size_t>(words.size(),(offset+bytes)/4));
    std::memcpy(words.data()+offset/4,source,bytes);
}
WGPUCommandEncoder wgpuDeviceCreateCommandEncoder(WGPUDevice,const WGPUCommandEncoderDescriptor *){return reinterpret_cast<WGPUCommandEncoder>(handles+5);}
WGPUComputePassEncoder wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder,const WGPUComputePassDescriptor *){return reinterpret_cast<WGPUComputePassEncoder>(handles+6);}
void wgpuComputePassEncoderSetPipeline(WGPUComputePassEncoder,WGPUComputePipeline){}
void wgpuComputePassEncoderSetBindGroup(WGPUComputePassEncoder,std::uint32_t,WGPUBindGroup,std::size_t count,const std::uint32_t *off){assert(count==1);parameter=*off/256;}
void wgpuComputePassEncoderDispatchWorkgroups(WGPUComputePassEncoder,std::uint32_t x,std::uint32_t y,std::uint32_t z){assert(z==1);recording.commands.push_back({parameter,x,y});}
void wgpuComputePassEncoderEnd(WGPUComputePassEncoder){}
void wgpuComputePassEncoderRelease(WGPUComputePassEncoder){}
WGPUCommandBuffer wgpuCommandEncoderFinish(WGPUCommandEncoder,const WGPUCommandBufferDescriptor *){return reinterpret_cast<WGPUCommandBuffer>(handles+7);}
void wgpuCommandBufferRelease(WGPUCommandBuffer){}
void wgpuCommandEncoderRelease(WGPUCommandEncoder){}
WGPUSubmissionIndex wgpuQueueSubmitForIndex(WGPUQueue,std::size_t count,const WGPUCommandBuffer *cmd){
    assert(count==1 && *cmd==reinterpret_cast<WGPUCommandBuffer>(handles+7));
    submits.push_back(std::exchange(recording,{}));
    return submits.size();
}
WGPUFuture wgpuQueueOnSubmittedWorkDone(WGPUQueue,WGPUQueueWorkDoneCallbackInfo info){
    assert(info.mode==WGPUCallbackMode_AllowProcessEvents && !submits.empty());
    callbacks.push_back(info);
    return {};
}
WGPUBool wgpuDevicePoll(WGPUDevice,WGPUBool,const WGPUSubmissionIndex *){return true;}
}
#endif
