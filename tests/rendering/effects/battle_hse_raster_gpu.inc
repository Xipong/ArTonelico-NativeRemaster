// Keep production gpu.cpp and stub only the native scene and WebGPU boundaries.
#define AT1_HSE_SCENE_FIXTURE
#define main upload_fixture_main
#include "../../gpu_upload_batch_cpu.cpp"
#undef main
#include <cassert>

namespace {
struct NativeBatch {
    unsigned command;
    std::vector<std::uint32_t> shapes, setups;
};
std::vector<std::vector<NativeBatch>> submitted;
std::vector<WGPUQueueWorkDoneCallbackInfo> callbacks;
unsigned split{}, kicks{};
}
namespace ps2::gs::gpu {
void fixture_init(){
    g_mode=Mode::primary;
    fake::init();
    g_pc_scene=true;
    fake::scene_input_observer=[](const hw::SceneBatch &batch) {
        const NativeBatch captured{fake::scene_at,
            {batch.prims,batch.prims+batch.prim_count*kPrimWords},
            {batch.setups,batch.setups+batch.setup_count*kSetupWords}};
        fake::scene_draw_observer=[captured] {
            submitted.resize(fake::submits);
            submitted.back().push_back(captured);
        };
    };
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
    std::lock_guard lock(hse::mutex);
    for(const auto &s:hse::slots)for(unsigned i=0;i<s.result.count;++i){
        const auto &kick=s.result.kicks[i];
        const auto &r=s.raster[kick.xyz2_ordinal-3];
        if(!r.submission)continue;
        assert(r.stage==hse::RasterStage::submitted);
        const auto &batches=submitted.at(r.submission-1);
        const auto batch=std::find_if(batches.begin(),batches.end(),[&](const auto &b){return b.command==r.command;});
        assert(batch!=batches.end());
        const auto exact=[](const auto &words,const auto &actual,std::size_t off){
            assert(off<=actual.size()&&words.size()<=actual.size()-off);
            assert(std::equal(words.begin(),words.end(),actual.begin()+off));
        };
        assert(r.params[1]<=r.word && r.params[3]*kPrimWords==batch->shapes.size());
        exact(r.shape,batch->shapes,r.word-r.params[1]);
        exact(r.setup,batch->setups,r.shape[0]*kSetupWords);
        const auto z0=std::int64_t(kick.vertices[0][2]);
        assert(r.shape[24]==z0);
        for(unsigned v=1;v<3;++v)
            assert(std::bit_cast<float>(r.shape[24+v])==float(std::int64_t(kick.vertices[v][2])-z0));
    }
}
void fixture_finish(bool success,bool per_submit){
    if(per_submit)assert(callbacks.size()==2);
    for(unsigned i=0;i<callbacks.size();++i){
        const auto &cb=callbacks[i];
        cb.callback(success&&(!per_submit||i==0)?WGPUQueueWorkDoneStatus_Success:WGPUQueueWorkDoneStatus_Error,{},cb.userdata1,cb.userdata2);
    }
    callbacks.clear();
}
}
// The shared source-transport fixture can name the RGB24 publication route,
// but an HSE trailer must never instantiate it.
namespace ps2::gs::gpu::hw {
bool scene_color_write_isolated(SceneColorTarget, std::uint64_t, std::uint64_t) { fake::forbidden(); return false; }
SceneAttachment scene_attachment_for_color(SceneColorTarget) { fake::forbidden(); return {}; }
bool scene_append(std::uint64_t, std::shared_ptr<const void>, RecordSceneWork, SceneDepthAccess,
                  const ::at1::effect_author::Group *) { fake::forbidden(); return false; }
}
extern "C" WGPUShaderModule wgpuDeviceCreateShaderModule(WGPUDevice,const WGPUShaderModuleDescriptor *) { fake::forbidden(); return nullptr; }
extern "C" WGPURenderPipeline wgpuDeviceCreateRenderPipeline(WGPUDevice,const WGPURenderPipelineDescriptor *) { fake::forbidden(); return nullptr; }
extern "C" void wgpuComputePipelineAddRef(WGPUComputePipeline) { fake::forbidden(); }
extern "C" WGPUFuture wgpuQueueOnSubmittedWorkDone(WGPUQueue,WGPUQueueWorkDoneCallbackInfo info){
    assert(info.mode==WGPUCallbackMode_AllowProcessEvents && fake::submits>0);
    callbacks.push_back(info);
    return {};
}
