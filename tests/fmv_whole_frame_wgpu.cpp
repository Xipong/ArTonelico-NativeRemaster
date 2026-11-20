// Offscreen executable: retail source producer -> shared owned-image GS
// material -> unmodified production compute raster, scanout and blit shader.

#include "gs/gpu/gpu.cpp"
#include "gs/at1_fmv_transaction.hpp"
#include "fmv_ipu_csc.inc"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
using namespace at1_fmv;
using U = std::uint32_t;
constexpr U ox=1728*16, oy=1824*16, temp=0x3000;
constexpr U loop=0x1e10000, decoded=0x1400000;
constexpr U tint=0x80808080, background=0x804c321a, caption=0x80f08225;
constexpr U out_w=1365, out_h=767, pitch=(out_w*4+255)&~255u;

void require(bool ok,const char *message) { if (!ok) throw std::runtime_error(message); }
void write_pixels(const std::string &name,const U *words,std::size_t count) {
    std::ofstream f(name,std::ios::binary);
    f.write(reinterpret_cast<const char *>(words),count*4);
    require(bool(f),"write readback");
}

Vertex vertex(U x,U y,U rgba,U u=0,U v=0) {
    Vertex p{};
    p.x=ox+x; p.y=oy+y; p.u=u; p.v=v; p.q=1.0f;
    p.r=rgba; p.g=rgba>>8; p.b=rgba>>16; p.a=rgba>>24;
    return p;
}
State state(Geometry g,bool filtering) {
    State s{};
    s.prmodecont=s.colclamp=1; s.prim=0x156;
    auto &c=s.ctx[0];
    c.frame=(10ull<<16); c.xyoffset=ox|(std::uint64_t(oy)<<32);
    c.scissor=(639ull<<16)|(447ull<<48); c.zbuf=1ull<<32;
    c.test=0x30000; c.alpha=0x44; c.clamp=5; c.tex1=filtering ? 0x60 : 0;
    c.tex0=temp|(1ull<<14)|(6ull<<26)|(std::uint64_t(g.scale==2 ? 8 : 9)<<30)|(1ull<<34);
    s.bitbltbuf=(std::uint64_t(temp)<<32)|(1ull<<48);
    s.trxreg=strip_width|(std::uint64_t(g.decoded_height())<<32);
    return s;
}
void solid(State s,U x,U y,U w,U h,U rgba) {
    s.prim=6; ++g_setup_generation;
    const Vertex v[]{vertex(x*16,y*16,rgba),vertex((x+w)*16,(y+h)*16,rgba)};
    draw(s,v,2);
}

// Production compute gs::gpu::display populated g_scratch at base 0. Use the
// shipping blit entry points with an offscreen view rather than an OS surface.
void blit_4_3(const std::string &name,U w,U h) {
    const auto view_rect=native_video::fit(out_w,out_h,false);
    require(view_rect.height==out_h && view_rect.width==1022 && view_rect.x==171 && view_rect.y==0,"4:3 fit");
    const U blit[]{w,h,0,0,0,U(view_rect.width),U(view_rect.height),0};
    auto uniform=make_buffer(sizeof blit,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue,uniform,0,blit,sizeof blit);
    WGPUShaderSourceWGSL wgsl=WGPU_SHADER_SOURCE_WGSL_INIT; wgsl.code=view(kBlitShader);
    WGPUShaderModuleDescriptor md=WGPU_SHADER_MODULE_DESCRIPTOR_INIT; md.nextInChain=&wgsl.chain;
    auto module=wgpuDeviceCreateShaderModule(g_device,&md);
    WGPUColorTargetState color=WGPU_COLOR_TARGET_STATE_INIT; color.format=WGPUTextureFormat_RGBA8Unorm;
    WGPUFragmentState fs=WGPU_FRAGMENT_STATE_INIT;
    fs.module=module; fs.entryPoint=view("fs"); fs.targetCount=1; fs.targets=&color;
    WGPURenderPipelineDescriptor pd=WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pd.vertex.module=module; pd.vertex.entryPoint=view("vs"); pd.fragment=&fs;
    auto pipeline=wgpuDeviceCreateRenderPipeline(g_device,&pd);
    auto layout=wgpuRenderPipelineGetBindGroupLayout(pipeline,0);
    WGPUBindGroupEntry bindings[2]={WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT};
    bindings[0].binding=0; bindings[0].buffer=g_scratch; bindings[0].size=WGPU_WHOLE_SIZE;
    bindings[1].binding=1; bindings[1].buffer=uniform; bindings[1].size=sizeof blit;
    WGPUBindGroupDescriptor gd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    gd.layout=layout; gd.entryCount=2; gd.entries=bindings;
    auto group=wgpuDeviceCreateBindGroup(g_device,&gd);
    WGPUTextureDescriptor td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc;
    td.size={out_w,out_h,1}; td.format=color.format;
    auto texture=wgpuDeviceCreateTexture(g_device,&td);
    auto target=wgpuTextureCreateView(texture,nullptr);
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    WGPURenderPassColorAttachment ca=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    ca.view=target; ca.clearValue={0,0,0,1};ca.loadOp=WGPULoadOp_Clear;ca.storeOp=WGPUStoreOp_Store;
    WGPURenderPassDescriptor rd=WGPU_RENDER_PASS_DESCRIPTOR_INIT; rd.colorAttachmentCount=1;rd.colorAttachments=&ca;
    auto pass=wgpuCommandEncoderBeginRenderPass(enc,&rd);
    wgpuRenderPassEncoderSetViewport(pass,view_rect.x,view_rect.y,view_rect.width,view_rect.height,0,1);
    wgpuRenderPassEncoderSetPipeline(pass,pipeline);
    wgpuRenderPassEncoderSetBindGroup(pass,0,group,0,nullptr);
    wgpuRenderPassEncoderDraw(pass,3,1,0,0);
    wgpuRenderPassEncoderEnd(pass); wgpuRenderPassEncoderRelease(pass);
    auto result=make_buffer(pitch*out_h,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    WGPUTexelCopyTextureInfo src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=texture;
    WGPUTexelCopyBufferInfo dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=result; dst.layout.bytesPerRow=pitch;
    wgpuCommandEncoderCopyTextureToBuffer(enc,&src,&dst,&td.size);
    auto cmd=wgpuCommandEncoderFinish(enc,nullptr); wgpuQueueSubmit(g_queue,1,&cmd);
    WGPUMapAsyncStatus status=WGPUMapAsyncStatus_Aborted;
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowProcessEvents; cb.userdata1=&status;
    cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void *) { *static_cast<WGPUMapAsyncStatus *>(p)=s; };
    wgpuBufferMapAsync(result,WGPUMapMode_Read,0,pitch*out_h,cb);
    wgpuDevicePoll(g_device,true,nullptr); wgpuInstanceProcessEvents(g_instance);
    require(status==WGPUMapAsyncStatus_Success,"blit readback");
    write_pixels(name,static_cast<const U *>(wgpuBufferGetConstMappedRange(result,0,pitch*out_h)),pitch*out_h/4);
    wgpuBufferUnmap(result); wgpuBufferRelease(result);
    wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(enc);
    wgpuTextureViewRelease(target); wgpuTextureRelease(texture); wgpuBindGroupRelease(group);
    wgpuBindGroupLayoutRelease(layout); wgpuRenderPipelineRelease(pipeline); wgpuShaderModuleRelease(module);
    wgpuBufferRelease(uniform);
}

int run(const std::string &dir,unsigned scale) {
    std::vector<std::uint8_t> ram(0x2000000);
    const auto put=[&](U addr,U word){std::memcpy(ram.data()+addr,&word,4);};
    std::ifstream f(dir+"/source.bin",std::ios::binary);
    std::array<U,12> source_words{}; // record, 5 retail table words, 6 path words
    f.read(reinterpret_cast<char *>(source_words.data()),sizeof source_words);
    const U record=source_words[0];
    const auto *movie=retail_movie(record);
    require(bool(f) && movie && source_words[1]==movie->path_addr,"source fixture record/path");
    const bool vm=record==92;
    const U object=vm ? source::vm_object : loop+208, ready=object+56;
    const auto g=movie->geometry;
    const auto iw=g.decoded_width(), ih=g.decoded_height();
    const auto descriptor=loop-g.strips()*96;
    std::vector<std::array<U,21>> desc(g.strips());
    for (auto &d:desc) f.read(reinterpret_cast<char *>(d.data()),sizeof d);
    std::vector<std::uint8_t> yuv(iw*ih*3/2);
    f.read(reinterpret_cast<char *>(yuv.data()),yuv.size()); require(bool(f),"source fixture size");
    require(f.peek()==EOF,"trailing fixture bytes");
    for (U i=0;i<5;++i) put(source::movie_table+record*20+4*i,source_words[1+i]);
    for (U i=0;i<6;++i) put(source_words[1]+4*i,source_words[6+i]);
    for (U i=0;i<desc[0].size();++i) put(descriptor+4*i,desc[0][i]);
    put(source::current_record,vm ? 35u : record);
    if (vm) { put(source::vm_movie,1); put(source::vm_movie+4,record); }
    put(object+200,31); put(object+204,(source_words[2]>>16)&255u);
    put(object+412,source_words[3]);put(object+416,source_words[4]);
    put(loop+20,temp);put(loop+32,decoded);put(loop+40,descriptor);
    put(loop+152,0x14d5f8);put(loop+160,0x14cec0);put(loop+192,vm ? source::vm_poll_return : source::poll_return);
    put(ready,decoded);put(ready+12,iw);put(ready+16,ih);
    for (U i=0;i<g.strips();++i) for (U j=0;j<ih/16;++j) {
        std::uint8_t raw[384];
        for (U row=0;row<16;++row)
            std::memcpy(raw+row*16,yuv.data()+((j*16+row)*iw)+i*16,16);
        for (U c=0;c<2;++c) for (U row=0;row<8;++row)
            std::memcpy(raw+256+c*64+row*8,yuv.data()+iw*ih+c*iw*ih/4+((j*8+row)*(iw/2))+i*8,8);
        ps2::ipu::convert_block<false>(raw,ram.data()+decoded+i*g.strip_size()+j*1024);
    }
    build_tables(); require(init(Mode::primary),"production headless GS");
    require(wgpuGetVersion()==0x1d000101 && g_scale==scale,"pinned WGPU / GS scale");
    const DisplaySource source{0,10,0,0,0,width,height,false,{}};
    const auto snapshot=[&](const std::string &name) {
        std::vector<U> rgba;U w=0,h=0;
        require(display(source,rgba,w,h) && w==width*scale && h==height*scale,"GS scanout dimensions");
        write_pixels(dir+"/"+name+".rgba",rgba.data(),rgba.size());
        blit_4_3(dir+"/"+name+"-blit.rgba",w,h);
        return rgba;
    };
    FrameMaterial materials;
    const auto strips=[&](State s,bool whole,U rgba) {
        for (U i=0;i<4;++i) put(descriptor+i*4,(rgba>>(8*i))&255u);
        Cpu guest{};
        guest.r[30].w[0]=loop; guest.r[19].w[0]=object; guest.r[16].w[0]=descriptor;
        auto picture=whole ? capture_before_submit(ram,guest) : std::nullopt;
        std::optional<FrameReplay> replay;
        if (whole) require(bool(picture) && can_draw_fmv(),"retail producer/backend refused");
        const auto raster_before=g_dispatches[kRaster];
        solid(s,0,0,width,height,background);
        for (U i=0;i<g.strips();++i) {
            image_begin(s);image_data(ram.data()+decoded+i*g.strip_size(),g.strip_size());
            const auto &d=desc[i];
            const Vertex pair[]{vertex(d[8]-ox,d[9]-oy,rgba,d[4],d[5]),
                                vertex(d[16]-ox,d[17]-oy,rgba,d[12],d[13])};
            if (!whole) { ++g_setup_generation;draw(s,pair,2); }
            else {
                if (!i) {
                    require(bool(expand(*picture,s,pair)),"whole-frame draw state refused");
                    replay=FrameReplay{materials.take(*picture),g};
                    require(bool(replay->image),"whole-frame material refused");
                }
                replay->kick(s,pair,draw_fmv);
            }
        }
        if (whole) require(replay && replay->consumed==g.strips(),"whole-frame replay did not consume the strip draws");
        if (rgba!=tint) solid(s,147,341,19,8,caption); // isolated ordering control, not in retail crops
        flush_all(); submit();
        return g_dispatches[kRaster]-raster_before;
    };
    for (const auto [filter,rgba] : {std::pair{false,tint},std::pair{true,0x40547880u}}) {
        if (filter && g.scale==2) continue; // the 2x profile admits only point sampling
        const std::string test=filter?"blend":"point";
        const auto old_count=strips(state(g,filter),false,rgba);
        snapshot(test+"-legacy");
        const auto new_count=strips(state(g,filter),true,rgba);
        const auto replaced=snapshot(test+"-whole");
        const auto repeated=snapshot(test+"-repeat");
        require(old_count>=g.strips() && new_count==(filter ? 3u : 2u),"whole image did not remove strip rasters");
        require(repeated==replaced,"readback repeat changed the held frame");
        if (filter) require((replaced[(341*width*scale+147)*scale]&0xffffffu)==(caption&0xffffffu),"later overlay order");
        std::cout<<test<<" legacy_rasters="<<old_count<<" whole_rasters="<<new_count<<'\n';
    }
    std::cout<<"PASS FMV whole image, held source scanout, 4:3 production blit"<<(g.scale==1 ? " and overlay" : "")<<'\n';
    return 0;
}
}
}
int main(int argc,char **argv) {
    if (argc<2 || argc>3 || (argc==3 && std::string_view(argv[2])!="3")) return 2;
    try { return ps2::gs::gpu::run(argv[1],argc==3?3u:1u); }
    catch (const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; }
}
