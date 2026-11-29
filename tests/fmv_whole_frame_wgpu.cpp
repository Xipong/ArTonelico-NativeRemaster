// Offscreen executable: retail source producer -> shared owned-image GS
// material -> production sprite list -> ordered VRAM consumer, scanout and blit.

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
constexpr U ox=1728*16, oy=1824*16, temp=0x2cc0;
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
    c.frame=(10ull<<16)|(1ull<<24); c.xyoffset=ox|(std::uint64_t(oy)<<32);
    c.scissor=(639ull<<16)|(447ull<<48); c.zbuf=(10ull<<24)|280u; // real opening also writes Z16S
    c.test=0x30000; c.alpha=0x44; c.clamp=5; c.tex1=filtering ? 0x60 : 0;
    c.tex0=temp|(1ull<<14)|(6ull<<26)|(std::uint64_t(g.scale==2 ? 8 : 9)<<30)|(1ull<<34);
    s.bitbltbuf=(std::uint64_t(temp)<<32)|(1ull<<48);
    s.trxreg=strip_width|(std::uint64_t(g.decoded_height())<<32);
    return s;
}
void solid(State s,U x,U y,U w,U h,U rgba,U z=0) {
    s.prim=6; ++g_setup_generation;
    Vertex v[]{vertex(x*16,y*16,rgba),vertex((x+w)*16,(y+h)*16,rgba)};
    v[0].z=v[1].z=z;
    draw(s,v,2);
}

// These headless fixtures bypass attach_surface, which normally creates the
// unused texture binding required by the packed-pixel blit path.
void fixture_blit_texture() {
    if (g_blit_dummy_view) return;
    auto d=WGPU_TEXTURE_DESCRIPTOR_INIT;
    d.size={1,1,1}; d.format=WGPUTextureFormat_RGBA8Unorm;
    d.usage=WGPUTextureUsage_TextureBinding;
    g_blit_dummy=wgpuDeviceCreateTexture(g_device,&d);
    require(g_blit_dummy!=nullptr,"dummy blit texture");
    g_blit_dummy_view=wgpuTextureCreateView(g_blit_dummy,nullptr);
    require(g_blit_dummy_view!=nullptr,"dummy blit view");
}

std::vector<U> read_native_pixels(native_video::SceneExtent extent) {
    const auto row=scene_copy_pitch(extent);
    const auto bytes=std::uint64_t(row)*extent.height;
    struct Temporary {
        WGPUBuffer buffer{};
        ~Temporary() { if (buffer) wgpuBufferRelease(buffer); }
    } copy;
    WGPUBuffer source=g_scene_pixels;
    if (g_picture.texture_scene) {
        const auto &texture=g_scene_texture.texture;
        require(texture.color && texture.width==extent.width && texture.height==extent.height,"retained scene extent");
        source=copy.buffer=make_buffer(bytes,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
        auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=texture.color;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=source; to.layout.bytesPerRow=row;
        const WGPUExtent3D size{extent.width,extent.height,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        auto command=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&command);
        wgpuCommandBufferRelease(command); wgpuCommandEncoderRelease(encoder);
    }
    std::vector<U> result(bytes/4);
    constexpr std::size_t chunk=kMemorySize/4u;
    for (std::size_t at=0;at<result.size();at+=chunk)
        require(read_back(source,std::min(chunk,result.size()-at)*4,result.data()+at,at*4),"retained scene readback");
    return result;
}

// Production compute gs::gpu::display populated g_scratch at base 0. Use the
// shipping blit entry points with an offscreen view rather than an OS surface.
void blit_4_3(const std::string &name,U w,U h, const U *sealed=nullptr) {
    const auto view_rect=native_video::fit(out_w,out_h,false);
    require(view_rect.height==out_h && view_rect.width==1022 && view_rect.x==171 && view_rect.y==0,"4:3 fit");
    const U blit[]{w,h,0,0,0,U(view_rect.width),U(view_rect.height),0};
    auto uniform=make_buffer(sizeof blit,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue,uniform,0,sealed ? sealed : blit,sizeof blit);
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
    fixture_blit_texture();
    const bool texture_source=sealed && (sealed[7]&kBlitTexture);
    WGPUBindGroupEntry bindings[]={WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT};
    bindings[0].binding=0; bindings[0].buffer=sealed && !texture_source ? g_scene_pixels : g_scratch; bindings[0].size=WGPU_WHOLE_SIZE;
    bindings[1].binding=1; bindings[1].buffer=uniform; bindings[1].size=sizeof blit;
    bindings[2].binding=2; bindings[2].textureView=texture_source ? g_scene_texture.texture.view : g_blit_dummy_view;
    WGPUBindGroupDescriptor gd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    gd.layout=layout; gd.entryCount=std::size(bindings); gd.entries=bindings;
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
    require(g_pc_scene && !g_pipelines[kSceneDraw] && !g_pipelines[kNativeUi],
            "production headless graphics owner without compute draw pipelines");
    // The compatibility pixel oracle observes the same logical grid as the
    // producer, independent of the default 4:3 fitted presentation extent.
    native_scene_extent(width*scale,height*scale,width,height,false);
    const DisplaySource source{0,10,1,0,0,width,height,false,{}};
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
        std::optional<PreparedFrame> prepared;
        if (whole) {
            require(bool(picture) && can_draw_fmv(),"retail producer/backend refused");
            std::vector<Reg128> stream;
            const auto q=[&](std::uint64_t lo,std::uint64_t hi) { stream.push_back({.d={lo,hi}}); };
            constexpr auto ad=1ull<<60;
            for (U i=0;i<g.strips();++i) {
                q(ad|2u,0xe); q(s.bitbltbuf,0x50); q(s.trxreg,0x52);
                q(ad|2u,0xe); q(0,0x51); q(0,0x53);
                const auto count=g.strip_size()/16;
                q((2ull<<58)|0x8000u|count,0);
                const auto at=stream.size();
                stream.resize(at+count);
                std::memcpy(stream.data()+at,ram.data()+decoded+i*g.strip_size(),g.strip_size());
                const auto &d=desc[i];
                const auto xy=[](U a,U b) { return a|(std::uint64_t(b)<<32); };
                q(ad|0x8001u,0xe); q(0,0x3f); q(0x60ab400000008001ull,0xffffffffff535361ull);
                q(xy(rgba&255u,(rgba>>8)&255u),xy((rgba>>16)&255u,rgba>>24));
                q(s.ctx[0].tex0,0); q(xy(d[4],d[5]),0); q(xy(d[8],d[9]),0);
                q(xy(d[12],d[13]),0); q(xy(d[16],d[17]),0);
            }
            prepared=prepare(stream,*picture,s,materials);
            require(prepared && prepared->image,"immutable packet/whole-frame material refused");
        }
        solid(s,0,0,width,height,background,4096);
        for (U i=0;i<g.strips();++i) {
            image_begin(s);image_data(ram.data()+decoded+i*g.strip_size(),g.strip_size());
            if ((s.ctx[0].tex0>>61)==1) load_clut(s.ctx[0].tex0,s.texclut);
            const auto &d=desc[i];
            const Vertex pair[]{vertex(d[8]-ox,d[9]-oy,rgba,d[4],d[5]),
                                vertex(d[16]-ox,d[17]-oy,rgba,d[12],d[13])};
            if (!whole) { ++g_setup_generation;draw(s,pair,2); }
            else if (!i) {
                const auto vertices = prepared->strip_vertices(i);
                const auto whole_frame = whole_draw(s,vertices.data(),prepared->geometry);
                draw_fmv(whole_frame.state,whole_frame.vertices,prepared->image);
            }
        }
        if (rgba!=tint) {
            s.ctx[0].test=0x50000; // GEQUAL can draw only if the movie published its Z16S first
            s.ctx[0].zbuf|=1ull<<32;
            solid(s,147,341,19,8,caption); // control, not in the clean retail crop
        }
        flush_all(); submit();
    };
    for (const auto [filter,rgba] : {std::pair{false,tint},std::pair{true,0x40547880u}}) {
        if (filter && g.scale==2) continue; // the 2x profile admits only point sampling
        const std::string test=filter?"blend":"point";
        strips(state(g,filter),false,rgba);
        snapshot(test+"-legacy");
        strips(state(g,filter),true,rgba);
        const auto replaced=snapshot(test+"-whole");
        const auto repeated=snapshot(test+"-repeat");
        require(repeated==replaced,"readback repeat changed the held frame");
        if (filter) require((replaced[(341*width*scale+147)*scale]&0xffffffu)==(caption&0xffffffu),"later overlay order");
    }
    // Reuse the genuine scanout selector, submit encoder and final shader
    // without opening any OS window. An initial 16:9 working target must not
    // force the first certified 4:3 picture back through GS.

    g_surface_width=out_w; g_surface_height=out_h;
    g_blit_params=make_buffer(32,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
    WGPUBindGroupLayoutEntry entries[]{WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    entries[0].visibility=WGPUShaderStage_Fragment;
    entries[0].buffer.type=WGPUBufferBindingType_ReadOnlyStorage;
    entries[1].binding=1; entries[1].visibility=WGPUShaderStage_Fragment;
    entries[1].buffer.type=WGPUBufferBindingType_Uniform;
    entries[2].binding=2; entries[2].visibility=WGPUShaderStage_Fragment;
    entries[2].texture.sampleType=WGPUTextureSampleType_UnfilterableFloat;
    entries[2].texture.viewDimension=WGPUTextureViewDimension_2D;
    auto layout=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    layout.entryCount=std::size(entries); layout.entries=entries;
    g_blit_layout=wgpuDeviceCreateBindGroupLayout(g_device,&layout);
    const auto fit=native_video::fit(out_w,out_h,false);
    native_scene_extent(out_w,out_h,width,height,true);
    std::uint64_t frame=0;
    unsigned movie_records=0, movie_reuses=0;
    const auto seal=[&](const DisplaySource &d,bool wide,bool expect_movie,const std::string &name="",
                        bool expect_reuse=false) {
        const auto rect=native_video::fit(out_w,out_h,wide);
        U blit[8]{d.width*g_scale,d.height*g_scale,0,0,0,U(rect.width),U(rect.height),0x80000000u};
        flush_all();
        const bool selected=seal_pc_scene(d,rect,blit,++frame,wide,wide);
        const bool recording=bool(g_fmv_seal.group);
        if (recording!=(expect_movie && !expect_reuse) || (expect_movie && !selected)) {
            std::cerr << "FMV seal frame=" << frame << " selected=" << selected << " expected_movie=" << expect_movie << '\n';
            require(false,"certified FMV scanout selection and recording");
        }
        movie_records+=recording;
        movie_reuses+=expect_movie && !recording;
        submit();
        if (name.empty()) return;
        if (!expect_movie) {
            // Fade+caption revokes the special FMV image seal, not the
            // composed native attachment. Read the published texture itself.
            const native_video::SceneExtent extent{blit[0],blit[1]};
            require(selected && g_picture.texture_scene && (blit[7]&kBlitTexture), "composed native film scanout");
            const auto rgba=read_native_pixels(extent);
            const auto pixel=rgba[std::size_t(345*extent.height/448)*scene_copy_pitch(extent)/4+155*extent.width/640];
            require((pixel&0xffffffu)==(caption&0xffffffu),"caption missing from composed native film seal");
            return;
        }
        const auto extent=native_video::scene_extent(fit.width,fit.height,g_render_percent);
        require(blit[0]==extent.width && blit[1]==extent.height && (blit[7]&kBlitScene) &&
                blit[5]==U(fit.width) && blit[6]==U(fit.height),"native FMV target/viewport");
        const auto rgba=read_native_pixels(extent);
        write_pixels(dir+"/"+name+".rgba",rgba.data(),rgba.size());
        blit_4_3(dir+"/"+name+"-blit.rgba",blit[0],blit[1],blit);
    };
    auto point=state(g,false);
    g_render_percent=100;
    strips(point,true,tint);
    seal(source,false,true,"native-100");
    const auto initial_extent=native_video::scene_extent(fit.width,fit.height,g_render_percent);
    const auto initial_pixels=read_native_pixels(initial_extent);
    seal(source,false,true,"",true);
    require(read_native_pixels(initial_extent)==initial_pixels,"exact FMV repeat changed output");

    g_render_percent=125;
    seal(source,false,true,"native-125");
    if (g.scale==1) {
        const auto larger_extent=native_video::scene_extent(fit.width,fit.height,g_render_percent);
        const auto point_pixels=read_native_pixels(larger_extent);
        fmv_bank(source.fbp)->linear=true;
        seal(source,false,true);
        require(read_native_pixels(larger_extent)!=point_pixels,"FMV filter change reused old output");
        fmv_bank(source.fbp)->linear=false;
        seal(source,false,true);
        require(read_native_pixels(larger_extent)==point_pixels,"restored FMV filter changed point output");
        strips(state(g,true),true,tint);
        seal(source,false,true,"native-linear-125");
        strips(state(g,true),true,0x40547880u); // destination-dependent fade + ordered caption
        seal(source,false,false,"native-composed-caption");
    }
    strips(point,true,tint);
    auto with_overlay=source;
    with_overlay.overlay.active=true;
    seal(with_overlay,false,false);
    seal(source,false,false); // do not revive the old film after a source change
    strips(point,true,tint);
    seal(source,true,false);
    seal(source,false,false);
    strips(point,true,tint);
    auto cropped=source; cropped.dbx=1; --cropped.width;
    seal(cropped,false,false);
    seal(source,false,false);
    strips(point,true,tint);
    solid(point,147,341,19,8,caption); // later ordinary draw invalidates the exact bank
    seal(source,false,false);
    strips(point,true,tint);
    auto upload=point;
    upload.bitbltbuf=(10ull<<48)|(1ull<<56); upload.trxreg=4ull|(1ull<<32);
    std::uint8_t data[]{0x01,0x17,0x2d,0x01,0x17,0x2d,0x01,0x17,0x2d,0x01,0x17,0x2d};
    image_begin(upload); image_data(data,sizeof data);
    seal(source,false,false);
    strips(point,true,tint);
    reset_presentation();
    seal(source,false,false);
    // Opening movie uses two physically disjoint CT24 banks, with the
    // display commonly still reading the previous bank while the next kick
    // writes a fresh image. Its exact TEX0 includes TCC and the CT32 CLUT load.
    constexpr U bank_b=0x1180, altered=0x80db0f73;
    auto a=state(g,false);
    a.ctx[0].tex0|=(1ull<<61)|(1ull<<34);
    a.ctx[0].clamp=0;
    auto b=a;
    b.ctx[0].frame|=bank_b/32;
    auto source_b=source;
    source_b.fbp=bank_b;
    strips(a,true,tint);
    seal(source_b,false,false); // no previously certified image in B
    seal(source,false,true,"movie-bank-a");
    U original;
    std::memcpy(&original,ram.data()+decoded,4);
    put(decoded,altered);
    strips(b,true,tint);
    seal(source,false,true,"movie-bank-hold-a",true);
    seal(source_b,false,true,"movie-bank-b");
    put(decoded,original);
    strips(a,true,tint);
    seal(source_b,false,true,"movie-bank-hold-b",true);
    require(movie_reuses==3 && movie_records>=4,"missing FMV repeat or rebuild control");
    std::puts("PASS FMV exact output reuse and extent/filter/color invalidation");
    // Upload with base 0 + 448 lines aliases the first row of B, not A.
    upload.trxpos=448ull<<48;
    image_begin(upload); image_data(data,sizeof data);
    seal(source_b,false,false);
    seal(source,false,true,"movie-bank-after-b-write");
    strips(b,true,tint);
    seal(source_b,true,false);
    seal(source,false,false);
    seal(source_b,false,false);

    if (record==35) {
        const bool old_wide=g_options.widescreen;
        g_options.widescreen=true;
        const auto wide_rect=native_video::fit(out_w,out_h,true);
        const auto wide_size=native_video::scene_extent(wide_rect.width,wide_rect.height,g_render_percent);
        const auto scan=[&](const DisplaySource &d,bool wide,bool classic_stamp,bool expect_native,bool expect_wide,bool movie=false) {
            const auto rect=wide ? wide_rect : fit;
            U words[8]{d.width,d.height,0,0,0,U(rect.width),U(rect.height),0x80000000u};
            const bool non_movie=wide;
            flush_all();
            require(seal_pc_scene(d,rect,words,++frame,non_movie,wide,classic_stamp)==expect_native,
                    "exact FMV entry hold admission");
            require(wide==expect_wide && bool(g_fmv_seal.group)==movie,"FMV entry selected the wrong projection or producer");
            require(g_picture.texture_scene==(expect_native && !movie),"native bank hold did not retain its texture source");
            const auto &actual=wide ? wide_rect : fit;
            require(words[5]==U(actual.width) && words[6]==U(actual.height),"FMV entry viewport");
            submit();
        };
        const auto native_pixels=[&](native_video::SceneExtent extent) {
            const auto result=read_native_pixels(extent);
            require((result.front()&0xffffffu)==(background&0xffffffu),"wide bank lost its distinct prior color");
            return result;
        };
        const auto begin_wide=[&] {
            reset_presentation();
            native_scene_extent(wide_size.width,wide_size.height,width,height,true);
            solid(b,0,0,width,height,background);
            solid(b,147,341,19,8,caption);
            scan(source_b,true,false,true,true);
        };
        begin_wide();
        const auto before=native_pixels(wide_size);
        strips(a,true,tint); // new movie in A; shared Z does not touch B's color
        for (unsigned hold=0;hold<4;++hold) {
            // The guest may keep scanning B for several refreshes after A
            // receives its first movie. Every source still selects B's exact
            // unchanged color; the movie cue is not itself a bank flip.
            if (hold==2) strips(a,true,tint); // another movie still owns A, not B
            auto selected=source_b;
            selected.movie_observed=hold==0 || hold==2;
            scan(selected,false,true,true,true);
            require(native_pixels(wide_size)==before,"wide FMV entry was not the exact prior RGBA seal");
        }
        scan(source,false,true,true,false,true); // first actual movie scanout
        scan(source_b,false,true,false,false); // the old wide seal cannot outlive the real flip

        begin_wide();
        scan(source_b,false,true,false,false); // no new movie certificate
        begin_wide();
        strips(a,true,tint);
        scan(source_b,false,true,true,true);
        scan(source_b,false,false,false,false); // extending the hold still requires the queued movie stamp
        begin_wide();
        strips(a,true,tint);
        scan(source_b,false,true,true,true);
        scan(source_b,false,true,true,true);
        ++frame;
        scan(source_b,false,true,false,false); // gap after an extended hold still revokes continuity
        begin_wide();
        strips(a,true,tint);
        scan(source_b,false,true,true,true);
        auto other_layout=source_b;
        other_layout.psm=PSMCT32;
        scan(other_layout,false,true,false,false); // same address, different selected layout
        begin_wide();
        strips(a,true,tint);
        scan(source_b,false,true,true,true);
        scan(source_b,false,true,true,true);
        image_begin(upload); image_data(data,sizeof data); // base 0 + y=448 aliases B
        scan(source_b,false,true,false,false);
        begin_wide();
        strips(a,true,tint);
        scan(source_b,false,true,true,true);
        auto aliased_z=a;
        aliased_z.ctx[0].zbuf=(10ull<<24)|140u; // valid FMV writes Z16S into B's RGB pages
        strips(aliased_z,true,tint);
        scan(source_b,false,true,false,false);
        scan(source,false,true,true,false,true);
        begin_wide();
        strips(a,true,tint);
        scan(source_b,false,true,true,true);
        g_render_percent=100;
        scan(source_b,false,true,false,false); // a live scale edit cannot retain the old resolution proof
        g_render_percent=125;
        std::cout<<"PASS FMV entry repeated exact prior wide RGBA, next-bank 4:3, no certificate/stamp, token/layout/RGB/Z/scale refusals\n";

        g_options.widescreen=false;
        const auto classic_size=native_video::scene_extent(fit.width,fit.height,g_render_percent);
        const auto begin_classic=[&] {
            reset_presentation();
            native_scene_extent(classic_size.width,classic_size.height,width,height,false);
            solid(b,0,0,width,height,background);
            auto triangle=b;
            triangle.prim=3; ++g_setup_generation;
            const Vertex v[]{vertex(100*16,100*16,caption),vertex(180*16,100*16,caption),vertex(100*16,180*16,caption)};
            draw(triangle,v,3);
            scan(source_b,false,false,true,false);
            hw::scene_reset(); // remove the mutable working attachment, not the earlier immutable seal
        };
        begin_classic();
        const auto classic_before=native_pixels(classic_size);
        solid(a,0,0,width,height,caption); // other RGB bank and working Z; leaves scanned RGB unchanged
        scan(source_b,false,false,true,false);
        scan(source_b,false,false,true,false);
        require(native_pixels(classic_size)==classic_before,"4:3 hold must preserve the exact same bank's RGBA");
        image_begin(upload); image_data(data,sizeof data); // exact overlapping upload into bank B, different base/row
        scan(source_b,false,false,false,false);
        begin_classic();
        auto movie_cued=source_b; movie_cued.movie_observed=true;
        scan(movie_cued,false,false,false,false);
        begin_classic();
        ++frame;
        scan(source_b,false,false,false,false);
        g_options.widescreen=old_wide;
        std::cout<<"PASS exact classic hold across unrelated writes; RGB, movie cue and token gap revoke it\n";
    }
    std::cout<<"PASS certified native FMV 100%/125%, producer/two-bank/overlay/aspect/clip/write/reset ownership\n";
    std::cout<<"PASS FMV whole image, held source scanout, 4:3 production blit"<<(g.scale==1 ? " and overlay" : "")<<'\n';
    if (scale==1) {
        // The selected native attachment can be smaller than the source UI
        // grid. A dense uniform canvas has an exact area-filtered answer.
        reset_presentation();
        native_scene_extent(width/2,height/2,width,height,false);
        solid(point,0,0,width,height,background);
        flush_all(); submit();
        at1::native_ui::Canvas canvas{32,40,16,16,std::vector<U>(16*16,0x40f08225u)};
        const char *why=nullptr;
        const bool drawn=draw_native_ui(point,canvas,&why);
        require(drawn,why ? why : "native UI after reduced native target draw");
        std::vector<U> rgba; U w=0,h=0;
        require(display(source,rgba,w,h) && w==width && h==height,"canvas source-memory scanout");
        require((rgba[44*width+36]&0xffffffu)==0x9e5a1f && (rgba[44*width+25]&0xffffffu)==(background&0xffffffu),
                "native UI dirtied and published the reduced native target");
        std::cout<<"PASS native UI at reduced target density via source-memory display\n";
    }
    return 0;
}
}
}
int main(int argc,char **argv) {
    if (argc<2 || argc>3 || (argc==3 && std::string_view(argv[2])!="3")) return 2;
    try { return ps2::gs::gpu::run(argv[1],argc==3?3u:1u); }
    catch (const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; }
}
