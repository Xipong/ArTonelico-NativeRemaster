// Actual native GPU commands and scene rasterization. Only completion delivery
// is controlled, after the real queue has finished all submitted work.
#include "at1/hal.h"
void fixture_queue_done(At1HalQueue,At1HalQueueWorkDoneCallbackInfo);
#define at1HalQueueOnSubmittedWorkDone fixture_queue_done
#include "gs/gpu/gpu.cpp"
#undef at1HalQueueOnSubmittedWorkDone
#include <cassert>
#include <map>

namespace {
struct NativeBatch { unsigned command;std::vector<std::uint32_t> shapes,setups; };
std::map<std::uint64_t,std::vector<NativeBatch>> submitted;
std::vector<std::pair<std::uint64_t,At1HalQueueWorkDoneCallbackInfo>> callbacks;
unsigned split{},kicks{};
bool recording{};
at1::hud_packets::TextureSource selected;
}
namespace ps2 {
Options g_options;
void native_pointer_presented(std::uint64_t token,bool){if(token)std::abort();}
std::uint64_t frame_count(){return 77;}
std::uint32_t video_options(){return 0;}
namespace hitch {double thread_cpu_ms(){return 0;}}
void native_pointer_presented(std::uint64_t,bool,bool,const ::at1::dialogue_scene::Receipt &,desktop_input::GeometryReceipt){std::abort();}
}
namespace ps2::gs {
std::uint64_t input_source_frame() noexcept {return 78;}
at1::hud_packets::TextureSource source_texture(unsigned){return selected;}
std::array<scene_source::ImageSource,6> source_texture_mips(unsigned){return {};}
namespace queue {void notify(std::atomic<unsigned>&){std::abort();}}
}
namespace ps2::gs::gpu::hw {
void observed_scene_batch(const SceneBatch &,bool,std::uint32_t,std::span<const std::uint32_t>);
void scene_batch(const SceneBatch &batch,bool mip,std::uint32_t hd,std::span<const std::uint32_t> arena) {
    submitted[g_serial].push_back({unsigned(g_commands.size()),
        {batch.prims,batch.prims+batch.prim_count*kPrimWords},
        {batch.setups,batch.setups+batch.setup_count*kSetupWords}});
    observed_scene_batch(batch,mip,hd,arena);
}
}
namespace ps2::gs::gpu {
void fixture_init(){
    g_options.widescreen=false;
    if(!init(Mode::primary))throw std::runtime_error("native HSE renderer initialization failed");
    native_scene_extent(640,448,640,448,false);
    hw::scene_surface_bindings({hw::SceneSurfaceBinding{101,103,PSMCT32,PSMZ32,640,448},
        hw::SceneSurfaceBinding{102,103,PSMCT32,PSMZ32,640,448}});
    for(auto color:{101u,102u}) {
        hw::SceneBatch target{};target.color_resource=color;target.depth_resource=103;
        target.fbw=10;target.fpsm=PSMCT32;target.zpsm=PSMZ32;target.initialize_surfaces=true;
        hw::scene_display_target(target);
    }
    recording=true;
}
void fixture_step(const char *why){split=std::strcmp(why,"split")==0?1:2;}
void fixture_draw(const State &original,const Vertex *v,int count){
    auto &st=const_cast<State &>(original);auto &c=st.ctx[0];
    c.native_color=split==1 && kicks==1?102:101;c.native_depth=103;
    c.native_width=640;c.native_height=448;
    // The test controls artwork explicitly. Retained retail witnesses prove
    // packet/geometry identity; they make no claim about unavailable textures.
    if(st.prim&16u) {
        constexpr auto object=at1_tim2_transfer::kNativeSourceBit|17u;
        const auto format=unsigned(c.tex0>>20)&63u;
        const auto width=1u<<std::min(10u,unsigned(c.tex0>>26)&15u);
        const auto height=1u<<std::min(10u,unsigned(c.tex0>>30)&15u);
        const auto bits=at1_tim2_transfer::transfer_bits(format);
        if(!bits)throw std::runtime_error("unsupported controlled HSE texture");
        std::vector<std::uint8_t> pixels((std::size_t(width)*height*bits+7)/8,0);
        publish_image({{object,0,0},width,height,format,pixels});
        selected={c.tex0,{object,0,0},{}};
        if(bits<=8) {
            const auto palette_format=unsigned(c.tex0>>51)&15u;
            const auto palette_bits=at1_tim2_transfer::transfer_bits(palette_format);
            std::vector<std::uint8_t> palette(512*palette_bits/8,0x80);
            publish_image({{object,1,0},512,1,palette_format,palette});
            selected.palette={{object,1,0},0,512,0,0,scene_source::PaletteSource::Order::linear};
        }
    } else selected={};
    ++g_setup_generation;
    draw(original,v,count);
    if(split==2 && kicks==0)flush_batch();
    ++kicks;
}
void fixture_submit(bool open){if(!open)flush_batch();submit();post::drain();}
void fixture_verify(){
    std::lock_guard lock(hse::mutex);
    for(const auto &s:hse::slots)for(unsigned i=0;i<s.result.count;++i){
        const auto &kick=s.result.kicks[i];const auto &r=s.raster[kick.xyz2_ordinal-3];
        if(!r.submission)continue;
        assert(r.stage==hse::RasterStage::submitted);
        const auto &batches=submitted.at(r.submission);
        const auto batch=std::find_if(batches.begin(),batches.end(),[&](const auto &b){return b.command==r.command;});
        assert(batch!=batches.end());
        const auto exact=[](const auto &words,const auto &actual,std::size_t off){
            assert(off<=actual.size()&&words.size()<=actual.size()-off);
            assert(std::equal(words.begin(),words.end(),actual.begin()+off));
        };
        assert(r.params[1]<=r.word && r.params[3]*kPrimWords==batch->shapes.size());
        exact(r.shape,batch->shapes,r.word-r.params[1]);exact(r.setup,batch->setups,r.shape[0]*kSetupWords);
        const auto z0=std::int64_t(kick.vertices[0][2]);assert(r.shape[24]==z0);
        for(unsigned v=1;v<3;++v)assert(std::bit_cast<float>(r.shape[24+v])==float(std::int64_t(kick.vertices[v][2])-z0));
    }
}
void fixture_finish(bool success,bool per_submit){
    at1HalDevicePoll(g_device,true,nullptr);
    const auto first_source=submitted.empty()?0:submitted.begin()->first;
    for(const auto &[submission,cb]:callbacks)
        cb.callback(success&&(!per_submit||submission==first_source)?At1HalQueueWorkDoneStatus_Success:At1HalQueueWorkDoneStatus_Error,{},cb.userdata1);
    callbacks.clear();
}
}
void fixture_queue_done(At1HalQueue queue,At1HalQueueWorkDoneCallbackInfo info){
    if(!recording){at1HalQueueOnSubmittedWorkDone(queue,info);return;}
    assert(info.callback && info.userdata1);
    const auto owner=static_cast<std::atomic<std::uint64_t>*>(info.userdata1)->load();
    assert(submitted.contains(owner));callbacks.emplace_back(owner,info);
}
