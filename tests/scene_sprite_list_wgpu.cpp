// Exercise the production owned-list adapter with fresh images, overlapping
// sprite order, canonical downstream readers, and fixed recording budgets.
#include "gs/gpu/gpu.cpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace meter {
unsigned compute, render, draws, submits;
extern "C" {
WGPUComputePassEncoder __real_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder, const WGPUComputePassDescriptor*);
WGPUComputePassEncoder __wrap_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder e, const WGPUComputePassDescriptor* d) { ++compute; return __real_wgpuCommandEncoderBeginComputePass(e,d); }
WGPURenderPassEncoder __real_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder, const WGPURenderPassDescriptor*);
WGPURenderPassEncoder __wrap_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder e, const WGPURenderPassDescriptor* d) { ++render; return __real_wgpuCommandEncoderBeginRenderPass(e,d); }
void __real_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder,unsigned,unsigned,unsigned,unsigned);
void __wrap_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder e,unsigned n,unsigned i,unsigned v,unsigned j) { ++draws; __real_wgpuRenderPassEncoderDraw(e,n,i,v,j); }
WGPUSubmissionIndex __real_wgpuQueueSubmitForIndex(WGPUQueue,size_t,const WGPUCommandBuffer*);
WGPUSubmissionIndex __wrap_wgpuQueueSubmitForIndex(WGPUQueue q,size_t n,const WGPUCommandBuffer* c) { ++submits; return __real_wgpuQueueSubmitForIndex(q,n,c); }
}}
namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
using U=std::uint32_t;
using Sprite=std::array<Vertex,2>;
constexpr U W=128,H=64, TB=0x3000;
void need(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}

void scene_list(const State& mat,std::span<const Sprite> list,const std::shared_ptr<const at1::hd::Image> &image) {
    auto state=mat;
    if (image) state.ctx[0].tex0 &= ~(63ull << 20); // the producer already decoded CT16 + TEXA
    need(draw_owned_sprites(state,list,image),"production list admission");
}

// The two authored controls begin here. Nothing below selects a game owner.
struct Texture {
    std::shared_ptr<at1::hd::Image> rgba=std::make_shared<at1::hd::Image>();
    std::vector<std::uint16_t> raw;
    Texture(U ver,U w,U h) {
        rgba->width=w;rgba->height=h;rgba->format=4;
        std::vector<U> blocks;
        blocks.reserve(std::size_t(w)*h);
        for(U y=0;y<h;++y)for(U x=0;x<w;++x){
            const U a=(x/2+y/2+ver)%3!=0;
            const U r=(x*3+2+ver*11)%32,g=(y*5+4+ver*7)%32,b=(x+y*2+ver*13)%32;
            raw.push_back((a<<15)|(b<<10)|(g<<5)|r);
            blocks.push_back((a?96u:0u)<<24|(b<<19)|(g<<11)|(r<<3));
        }
        rgba->blocks=std::move(blocks);
    }
};
State material(const Texture* t,U alpha) {
    State st{};st.prim=t?0x156:6;st.prmodecont=st.colclamp=1;st.texa=96ull<<32;
    auto &c=st.ctx[0];c.frame=(std::uint64_t(W/64)<<16)|(1ull<<24);c.scissor=(std::uint64_t(W-1)<<16)|(std::uint64_t(H-1)<<48);
    c.zbuf=(1ull<<32)|(1ull<<24)|128; c.test=0x30000;c.clamp=5;c.alpha=alpha;
    if(t){c.tex0=TB|(1ull<<14)|(2ull<<20)|(std::uint64_t(std::countr_zero(t->rgba->width))<<26)|(std::uint64_t(std::countr_zero(t->rgba->height))<<30)|(1ull<<34);c.tex1=0x60;}
    return st;
}
Sprite quad(U x,U y,U w,U h,U rgba,U u=0,U v=0,U du=0,U dv=0){
    Sprite out{};for(U j=0;j<2;++j){auto &p=out[j]; p.x=(x+j*w)*16;p.y=(y+j*h)*16;p.z=1;p.q=1;
        p.u=u+j*du;p.v=v+j*dv;p.r=rgba;p.g=rgba>>8;p.b=rgba>>16;p.a=rgba>>24;}
    return out;
}
void upload_gs(const Texture &tex){State s{}; s.bitbltbuf=(std::uint64_t(TB)<<32)|(1ull<<48)|(2ull<<56);s.trxreg=tex.rgba->width|(std::uint64_t(tex.rgba->height)<<32);
    image_begin(s);image_data(reinterpret_cast<const std::uint8_t*>(tex.raw.data()),tex.raw.size()*2);}

void save(WGPUBuffer b,size_t bytes,const std::string& dest){
    WGPUMapAsyncStatus status=WGPUMapAsyncStatus_Aborted;auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowProcessEvents;cb.userdata1=&status;
    cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void* p,void*){*static_cast<WGPUMapAsyncStatus*>(p)=s;};
    wgpuBufferMapAsync(b,WGPUMapMode_Read,0,bytes,cb);wgpuDevicePoll(g_device,true,nullptr);wgpuInstanceProcessEvents(g_instance);
    need(status==WGPUMapAsyncStatus_Success,"external read");
    auto* data=static_cast<const U*>(wgpuBufferGetConstMappedRange(b,0,bytes));need(data,"mapped pixels");
    if(!dest.empty()){std::ofstream f(dest,std::ios::binary);for(U y=0;y<H;++y)for(U x=0;x<W;++x){const auto p=data[address32(0,W/64,x,y)/4];f.write((const char*)&p,4);} f.close();need(bool(f),"save image");}
    wgpuBufferUnmap(b);wgpuBufferRelease(b);
}
int replay(std::string dir,bool native) {
    build_tables();need(init(Mode::primary)&&g_scale==1,"headless painter");
    auto adapter=WGPU_ADAPTER_INFO_INIT;wgpuAdapterGetInfo(g_adapter,&adapter);
    need(adapter.adapterType==WGPUAdapterType_CPU && adapter.backendType==WGPUBackendType_Vulkan,"expected CPU Vulkan");
    std::cout<<"adapter "<<std::string(adapter.device.data,adapter.device.length)<<'\n';wgpuAdapterInfoFreeMembers(adapter);
    const Texture a(0,8,8), b(1,16,4), old_pattern(0,16,4);
    if (native) {
        const auto m=material(nullptr,0);
        std::vector<Sprite> max(hw::kOwnedSpriteLimit,quad(0,0,1,1,0x00201007));
        const auto admitted=[&]{return draw_owned_sprites(m,max,nullptr);};
        need(admitted() && admitted() && admitted() && admitted(),"four lists fit one recording");
        const auto before=g_param_records.size();
        need(!admitted() && g_param_records.size()==before,"whole-list budget must refuse the fifth list");
        submit();
        need(wait_gpu(),"budget submission");
        max.push_back(max.back());
        need(!admitted(),"oversized roster refused after a fresh submit");
        max.pop_back();
        ++max.back()[1].x;
        need(!admitted() && !hw::scene_pending(),"late invalid geometry must leave no partial native work");
        --max.back()[1].x;
        need(admitted(),"fresh budget after submit");
        submit();
        need(wait_gpu(),"fresh budget submission");
        // The same decoded frame takes exactly one route. Fractional coverage
        // is legal for the GS replay but not for the owned FMV draw.
        auto state=material(&a,0x44); state.ctx[0].tex0 &= ~(63ull<<20);
        const auto q=quad(0,0,8,8,0x80808080u,0,0,128,128);
        Vertex v[]{q[0],q[1]};
        draw_fmv(state,v,a.rgba);
        need(g_fmv_list_draws.load()==1 && !g_fmv_raster_draws.load(),"owned FMV drew twice or refused");
        ++v[1].x; draw_fmv(state,v,a.rgba);
        need(g_fmv_list_draws.load()==1 && g_fmv_raster_draws.load()==1,"FMV fallback not distinguished");
        flush_all(); submit(); need(wait_gpu(),"FMV draw route submission");
    }
    for(int profile:{0,1}) for(int frame=-1;frame<20;++frame){
        const bool timing=frame>=4;const U tick=U(std::max(frame,0))%4;
        // Negative controls use the same producer/consumer; only content/order changes.
        const bool stale=getenv("PROBE_STALE")!=nullptr, reverse=getenv("PROBE_REVERSE")!=nullptr;

        unsigned lists=0, shapes=0;
        auto send=[&](const State &m,const std::vector<Sprite>& v,const Texture* tex){
            if(native)scene_list(m,v,tex?tex->rgba:nullptr);
            else {++g_setup_generation;for(auto &s:v) draw(m,s.data(),2);} ++lists;shapes+=v.size();
        };
        meter::render=meter::compute=meter::draws=meter::submits=0; const auto rs=g_dispatches[kRaster];
        auto start=std::chrono::steady_clock::now();
        send(material(nullptr,0),{quad(0,0,W,H,0x0030180c)},nullptr);
        const int stages=profile?2:1;
        for(int stage=0;stage<stages;++stage){
            auto &tex=stage?(stale?old_pattern:b):a;
            if(!native)upload_gs(tex);
            const U n=!profile?23:stage?9:5;
            std::vector<Sprite> items;
            for(U i=0;i<n;++i){
                const U x=profile?(stage?27:14)+(i%4)*9+tick*2:8+(i%8)*8+tick*2;
                const U y=profile?(stage?16:9)+(i/4)*9+((i+tick)%3):5+(i/8)*13+((i+tick)%4);
                const U color=((i%4+1)*24)<<24|((64+i*3)%112)<<16|((48+i*7)%120)<<8|((72+i*5)%128);
                // Bilinear 2x enlargement with an authored half-texel origin.
                items.push_back(quad(x,y,tex.rgba->width*2,tex.rgba->height*2,color,8,8,tex.rgba->width*16,tex.rgba->height*16));
            }
            if(reverse)std::reverse(items.begin(),items.end());
            send(material(&tex,stage?0x48:0x44),items,&tex);
            flush_all();

            // Stage 0 of the two-source stream has an actual external reader;
            // its output must exist before the source at TB is overwritten.
            const bool read=!timing || stage+1!=stages;
            if(read){const size_t bytes=W*H*4;auto buf=make_buffer(bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
                submit(nullptr,0,{g_vram,buf,0,bytes});
                save(buf,bytes,timing?"":dir+"/"+std::to_string(profile)+"-"+std::to_string(frame)+"-"+std::to_string(stage)+".rgba");
            } else submit();
        }
        need(wait_gpu(),"work completion");
        auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        std::cout<<"row "<<profile<<' '<<frame<<' '<<shapes<<' '<<lists<<' '<<meter::submits<<' '<<meter::compute<<' '<<meter::render<<' '<<meter::draws<<' '<<g_dispatches[kRaster]-rs<<' '<<ms<<'\n';
    }
    return 0;
}
}}
int main(int argc,char**argv) try {if(argc!=3)return 2;return ps2::gs::gpu::replay(argv[1],std::string_view(argv[2])=="native");}
catch(const std::exception &e){std::cerr<<"failure: "<<e.what()<<'\n';return 1;}
