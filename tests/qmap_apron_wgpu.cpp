// Ordinary GPU command owner and WGPU recorder: real field strips, color/depth and source ownership.
#define main ct16_fixture_main
#include "native_ct16_consumer_wgpu.cpp"
#undef main
#include "gs/gpu/native_texture_cache.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_camera.hpp"
#include <string_view>
#include <unordered_map>
#ifdef AT1_NATIVE_MODEL_SHADOW
#include "../upstream/runtime/runtime/src/gs/gpu/model_picture_evidence.hpp"
#endif

#ifdef AT1_NATIVE_MODEL_SHADOW
namespace { WGPUBindGroupLayout decline_seal_layout{}; }
extern "C" WGPUBindGroup __real_wgpuDeviceCreateBindGroup(WGPUDevice,const WGPUBindGroupDescriptor *);
extern "C" WGPUBindGroup __wrap_wgpuDeviceCreateBindGroup(WGPUDevice device,const WGPUBindGroupDescriptor *desc) {
    if (desc && decline_seal_layout && desc->layout==decline_seal_layout) {
        decline_seal_layout=nullptr;
        return nullptr; // first attempt binds the native texture; let the subsequent packed seal run
    }
    return __real_wgpuDeviceCreateBindGroup(device,desc);
}
#endif

// Count actual distinct native texture handles and nominal texel storage, not
// draw activations or Bridge entries that can share one depth texture.
namespace {
struct LiveTexture { std::uint64_t bytes; unsigned refs; };
std::unordered_map<WGPUTexture,LiveTexture> live_textures;
std::uint64_t live_texture_bytes{};
bool record_textures{};
WGPUBuffer world_mesh_buffer{};
unsigned world_mesh_writes{};
}
extern "C" WGPUBuffer __real_wgpuDeviceCreateBuffer(WGPUDevice,const WGPUBufferDescriptor *);
extern "C" void __real_wgpuQueueWriteBuffer(WGPUQueue,WGPUBuffer,std::uint64_t,const void *,std::size_t);
extern "C" WGPUBuffer __wrap_wgpuDeviceCreateBuffer(WGPUDevice device,const WGPUBufferDescriptor *d) {
    const auto buffer=__real_wgpuDeviceCreateBuffer(device,d);
    if(d && d->label.data) {
        const auto label=d->label.length==WGPU_STRLEN ? std::string_view(d->label.data) :
            std::string_view(d->label.data,d->label.length);
        if(label=="world Qmap geometry") world_mesh_buffer=buffer;
    }
    return buffer;
}
extern "C" void __wrap_wgpuQueueWriteBuffer(WGPUQueue queue,WGPUBuffer buffer,std::uint64_t offset,
                                            const void *data,std::size_t size) {
    if(world_mesh_buffer && buffer==world_mesh_buffer) ++world_mesh_writes;
    __real_wgpuQueueWriteBuffer(queue,buffer,offset,data,size);
}
extern "C" WGPUTexture __real_wgpuDeviceCreateTexture(WGPUDevice,const WGPUTextureDescriptor *);
extern "C" void __real_wgpuTextureAddRef(WGPUTexture);
extern "C" void __real_wgpuTextureRelease(WGPUTexture);
extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice dev,const WGPUTextureDescriptor *d) {
    const auto t=__real_wgpuDeviceCreateTexture(dev,d);
    if(record_textures && t && d->mipLevelCount==1 && d->sampleCount==1 &&
       (d->format==WGPUTextureFormat_RGBA8Unorm || d->format==WGPUTextureFormat_R32Uint ||
        d->format==WGPUTextureFormat_Depth32Float)) {
        const auto bytes=std::uint64_t(d->size.width)*d->size.height*d->size.depthOrArrayLayers*4;
        live_textures.emplace(t,LiveTexture{bytes,1});live_texture_bytes+=bytes;
    }
    return t;
}
extern "C" void __wrap_wgpuTextureAddRef(WGPUTexture t) {
    if(record_textures) if(auto it=live_textures.find(t);it!=live_textures.end()) ++it->second.refs;
    __real_wgpuTextureAddRef(t);
}
extern "C" void __wrap_wgpuTextureRelease(WGPUTexture t) {
    if(record_textures) if(auto it=live_textures.find(t);it!=live_textures.end() && !--it->second.refs) {
        live_texture_bytes-=it->second.bytes;live_textures.erase(it);
    }
    __real_wgpuTextureRelease(t);
}

namespace ps2::gs::gpu {
namespace hw::live { extern native_memory::Bridge native_memory_bridge; }
namespace {
constexpr unsigned texbp=0x1000, palbp=0x2c50, bg_rgb=0x603040, front_rgb=0x2797d7, tail_rgb=0x7d3282;
constexpr std::uint64_t field_tex0=0x20058a0621b11000ull;

State apron_state(unsigned bank) {
    State s{};
    s.prim=6; s.prmodecont=s.colclamp=1; s.texa=0x8000008080ull;
    auto &c=s.ctx[0];
    c.xyoffset=0x720000006c00ull; c.scissor=0x1bf0000027f0000ull;
    c.frame=0x10a0000u|bank; c.zbuf=0xa000118u;
    // The test draws use the same material setup as the ordinary writer.
    c.tex0=0x20058a8621b11400ull; c.tex1=0x60; c.clamp=5; c.alpha=0x8000000044ull; c.test=0x5140b;
    return s;
}
void apron_solid(State s,unsigned x,unsigned y,unsigned w,unsigned h,unsigned z,unsigned rgb,bool clear=false) {
    auto &c=s.ctx[0]; c.test=clear?0x30000:0x50000;
    Vertex v[2]{};
    for(unsigned i=0;i<2;++i) {
        auto &p=v[i]; p.x=27648+16*(x+i*w); p.y=29184+16*(y+i*h); p.z=z;
        p.r=rgb; p.g=rgb>>8; p.b=rgb>>16; p.a=128;
    }
    ++g_setup_generation;
    draw(s,v,2);
}
void apron_upload(unsigned bp,unsigned width,unsigned psm,unsigned w,unsigned h,const void *data,std::size_t bytes) {
    State s{};
    s.bitbltbuf=(std::uint64_t(bp)<<32)|(std::uint64_t(width)<<48)|(std::uint64_t(psm)<<56);
    s.trxreg=w|(std::uint64_t(h)<<32);
    image_begin(s);
    image_data(static_cast<const std::uint8_t *>(data),bytes);
}
std::array<unsigned,256> apron_palette(unsigned high,unsigned low) {
    std::array<unsigned,256> colors;
    colors.fill(0x8000ff00u);
    // Independent check coordinates for the GS CSM1 bit 3/4 permutation:
    // index 141 (0x8d) -> 0x95, index 27 (0x1b) -> 0x1b.
    colors[0x95]=high; colors[0x1b]=low;
    return colors;
}
// Test-only read of every native depth sample through the real WGPU queue.
struct ApronDepthProbe {
    WGPUComputePipeline pipeline{};
    WGPUBindGroupLayout layout{};
    ApronDepthProbe() {
        constexpr char code[]=R"(
@group(0) @binding(0) var depth: texture_depth_2d;
@group(0) @binding(1) var<storage,read_write> words: array<u32>;
@compute @workgroup_size(8,8) fn main(@builtin(global_invocation_id) id: vec3<u32>) {
    let size=textureDimensions(depth);
    if (all(id.xy<size)) {
        words[id.y*size.x+id.x]=bitcast<u32>(textureLoad(depth,vec2<i32>(id.xy),0));
    }
})";
        auto wgsl=WGPU_SHADER_SOURCE_WGSL_INIT;wgsl.code={code,sizeof code-1};
        auto shader=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;shader.nextInChain=&wgsl.chain;
        const auto module=wgpuDeviceCreateShaderModule(g_device,&shader);
        auto desc=WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        desc.compute.module=module;desc.compute.entryPoint={"main",4};
        pipeline=wgpuDeviceCreateComputePipeline(g_device,&desc);
        wgpuShaderModuleRelease(module);
        need(pipeline,"depth probe pipeline");
        layout=wgpuComputePipelineGetBindGroupLayout(pipeline,0);
    }
    ~ApronDepthProbe() { wgpuBindGroupLayoutRelease(layout);wgpuComputePipelineRelease(pipeline); }
    std::vector<unsigned> read(WGPUTextureView depth,unsigned w,unsigned h) const {
        const auto bytes=std::uint64_t(w)*h*4;
        const auto output=make_buffer(bytes,WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc);
        WGPUBindGroupEntry entries[]{WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT};
        entries[0].binding=0;entries[0].textureView=depth;
        entries[1].binding=1;entries[1].buffer=output;entries[1].size=bytes;
        auto desc=WGPU_BIND_GROUP_DESCRIPTOR_INIT;desc.layout=layout;desc.entries=entries;desc.entryCount=2;
        const auto group=wgpuDeviceCreateBindGroup(g_device,&desc);
        const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        const auto pass=wgpuCommandEncoderBeginComputePass(encoder,nullptr);
        wgpuComputePassEncoderSetPipeline(pass,pipeline);
        wgpuComputePassEncoderSetBindGroup(pass,0,group,0,nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass,(w+7)/8,(h+7)/8,1);
        wgpuComputePassEncoderEnd(pass);wgpuComputePassEncoderRelease(pass);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);wgpuBindGroupRelease(group);
        std::vector<unsigned> result(std::size_t(w)*h);
        need(read_replay_buffer(output,bytes,result.data()),"native depth readback");
        wgpuBufferRelease(output);
        return result;
    }
};

#ifdef AT1_NATIVE_MODEL_SHADOW
void author_suffix_regression() {
    namespace a=::at1::effect_author;
    using Pixel=::at1::hse_source::Pixel;
    constexpr unsigned w=640,h=448;
    const auto state=apron_state(0);
    g_surface_width=1280;
    g_surface_height=720;
    const auto prior_widescreen=std::exchange(g_options.widescreen,true);
    g_blit_params=make_buffer(32,WGPUBufferUsage_Uniform);
    WGPUBindGroupLayoutEntry entries[]{WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    entries[0].visibility=entries[1].visibility=entries[2].visibility=WGPUShaderStage_Fragment;
    entries[0].buffer.type=WGPUBufferBindingType_ReadOnlyStorage;
    entries[1].binding=1; entries[1].buffer.type=WGPUBufferBindingType_Uniform;
    entries[2].binding=2; entries[2].texture.sampleType=WGPUTextureSampleType_UnfilterableFloat;
    entries[2].texture.viewDimension=WGPUTextureViewDimension_2D;
    auto layout_desc=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.entryCount=std::size(entries); layout_desc.entries=entries;
    g_blit_layout=wgpuDeviceCreateBindGroupLayout(g_device,&layout_desc);
    auto dummy=WGPU_TEXTURE_DESCRIPTOR_INIT;
    dummy.size={1,1,1}; dummy.format=WGPUTextureFormat_RGBA8Unorm;
    dummy.usage=WGPUTextureUsage_TextureBinding; dummy.mipLevelCount=dummy.sampleCount=1;
    const auto dummy_texture=wgpuDeviceCreateTexture(g_device,&dummy);
    g_blit_dummy_view=wgpuTextureCreateView(dummy_texture,nullptr);
    auto group=[](unsigned version) {
        const auto image=std::make_shared<const a::RgbaImage>(a::RgbaImage{1,1,{Pixel{255,0,0,255}}});
        const a::ImageQuad quad{0,1,{{{16,16,400,0,0},{160,16,400,16,0},
                                   {16,160,400,0,16},{160,160,400,16,16}}}};
        return a::Group{{{{0,0,w,h}}},{{1,image,version,false}},{quad}};
    };
    const auto append=[&](unsigned version) {
        auto working=group(version);
        need(draw_authored_scene(working),"direct authored group not recorded");
        working.images[0].generation=999; // the immutable receipt must own its value
        submit();
    };
    const auto background=[&] {
        hw::scene_reset(); native_scene_extent(1280,720,w,h,true);
        apron_solid(state,0,0,w,h,0,bg_rgb,true);
        apron_solid(state,20,20,10,10,200,front_rgb);
        flush_all();submit();
        need(hw::scene_attachment().generation!=0,"source suffix needs live color/depth bank");
    };
    const auto seal=[&](std::uint64_t token,bool texture) {
        const auto bank=hw::scene_attachment().generation;
        const auto layout=authored_scene::layout.load();
        const ::at1::scene_transport::Stamp stamp{token-1,layout};
        const at1_native_model_ingress::PoseWitness witness{17,3,layout,{}};
        auto model=group(17);
        const auto mesh=std::make_shared<const a::MeshGeometry>(a::MeshGeometry{{{},{},{}},{0,1,2}});
        a::Material material;
        material.depth_write=true;
        model.passes={a::MeshDraw{0,1,mesh,0,3,material,{}}};
        hw::reset_model_motion();
        need(bank && hw::stage_model_motion(stamp,witness,100,model),"stage a model witness on the live bank");
        hw::seal_model_motion(stamp,token); // the same boundary used by kPresent, before source selection
        if (!texture) decline_seal_layout=g_blit_layout;
        bool wide=true;
        std::uint32_t blit[8]{};
        g_picture.pc_scene=seal_pc_scene({0,10,1,0,0,w,h,false,{}},native_video::fit(1280,720,true),blit,token,true,wide);
        need(!decline_seal_layout,"packed seal control did not exercise the texture admission boundary");
        need(g_picture.pc_scene && g_picture.texture_scene==texture && bool(blit[7]&kBlitTexture)==texture,
             "wrong seal route for model and authored receipts");
        const auto &interval=g_picture.model_interval;
        need(interval && interval->picture==token && interval->bank==bank && interval->interval.stamp==stamp &&
             interval->interval.witness==witness,"present lost the model interval on this scene seal route");
        need(!hw::take_model_motion(token,layout,bank),"model interval was consumed twice");
        g_picture.frame=token;
        g_picture.author_layout=layout;
        submit();
        auto suffix=std::exchange(g_picture.author_suffix,{});
        g_picture={};

        need(suffix.picture==token&&suffix.bank==bank&&suffix.layout==layout,
             "wrong source token, bank or layout");
        need(!hw::take_scene_authored_suffix(token,layout).count,"receipt was consumed twice");
        return suffix;
    };

    need(hw::authored_scene_init(g_device,g_queue),"author painter");
    background();
    append(7); append(8);
    auto both=seal(52401,true);
    need(both.count==2&&both.first_submit<both.last_submit,"lost authored prefix on an intermediate submit");
    need(both.suffix[0].group->images[0].generation==7&&both.suffix[1].group->images[0].generation==8,
         "authored groups lost immutable order or version");
    background();
    append(9);
    apron_solid(state,20,20,10,10,200,front_rgb);flush_all();submit();
    append(10);
    const auto partial=seal(52402,false);
    need(partial.count==1&&partial.suffix[0].group->images[0].generation==10,
         "opaque raster writer didn't cut the authored suffix");
    background();
    for (unsigned i=0;i<hw::SceneAuthoredHistory::limit+1;++i) append(20+i);
    need(!seal(52403,true).count,"overflow advertised a truncated suffix as an ordered sequence");
    retire_scene_texture();
    wgpuBindGroupRelease(std::exchange(g_scene_group,nullptr));
    wgpuBufferRelease(std::exchange(g_scene_pixels,nullptr));
    g_scene_capacity=0;
    wgpuTextureViewRelease(std::exchange(g_blit_dummy_view,nullptr));
    wgpuTextureRelease(dummy_texture);
    wgpuBindGroupLayoutRelease(std::exchange(g_blit_layout,nullptr));
    wgpuBufferRelease(std::exchange(g_blit_params,nullptr));
    g_options.widescreen=prior_widescreen;
    std::cout<<"Scene motion and authored suffix: exact bank and token on texture and packed seals; two real submissions, cut on opaque write\n";
}
#endif

void wide_clear_scanout() {
    constexpr unsigned w=1281,h=721,pitch=(w*4+255)&~255u;
    const auto source=[](unsigned bp,unsigned token,bool movie=false) {
        return hw::SceneDisplay{bp,10,1,0,0,640,448,0,false,false,token,movie};
    };
    const auto reset=[] {
        hw::scene_reset(); hw::scene_extent(w,h,640,448,true);
    };
    const auto draw=[](unsigned bank,unsigned pixel,unsigned columns=640) {
        apron_solid(apron_state(bank),0,0,columns,448,0,pixel,true); flush_all();
    };
    const auto capture=[&](unsigned bp,unsigned token) {
        const auto scene=hw::scene_picture(source(bp,token),true,true);
        need(scene.width==w && scene.height==h && scene.audit_bank,"wide source not published");
        auto buffer=make_buffer(std::uint64_t(pitch)*h,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_seal(buffer,pitch); submit();
        std::vector<unsigned> pixels(std::size_t(pitch/4)*h);
        need(read_replay_buffer(buffer,pixels.size()*4,pixels.data()),"native clear readback");
        wgpuBufferRelease(buffer);
        return pixels;
    };
    const auto read=[&](unsigned bp,unsigned token,unsigned pixel) {
        const auto pixels=capture(bp,token);
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
            need((pixels[y*pitch/4+x]&0xffffffu)==pixel,"wide clear used stale color or missed an outer column");
    };
    const auto at=[](unsigned x,unsigned y) {
        return std::size_t(y*h/448)*pitch/4+std::size_t((.75*x+80)*w/640);
    };
    std::vector<std::uint8_t> seed(640*448*3);
    for (unsigned i=0;i<seed.size();++i) seed[i]=bg_rgb>>((i%3)*8);
    reset(); apron_upload(0,10,PSMCT24,640,448,seed.data(),seed.size()); flush_all(); submit();
    draw(0,front_rgb,608);
    const auto partial=capture(0,1);
    need((partial[at(120,90)]&0xffffffu)==front_rgb && (partial[at(624,90)]&0xffffffu)==bg_rgb,
         "partial first writer dropped the untouched imported color");

    reset(); draw(0,front_rgb);
    auto outside=source(0,2); outside.dbx=1; --outside.width;
    need(!hw::scene_picture(outside,true).width,"cropped source selected a whole native image");
    auto overlay=source(0,3); overlay.overlay=true;
    need(!hw::scene_picture(overlay,true).width,"overlay source selected a single native image");
    read(0,4,front_rgb);

    reset(); draw(0,tail_rgb); draw(0x8c,bg_rgb);
    // A real GS packet to the retained bank writes neither RGB nor Z.
    // It must not revoke A while B owns the working color/depth pair.
    auto noop=apron_state(0);
    noop.ctx[0].frame|=0xffffffull<<32;
    noop.ctx[0].zbuf|=1ull<<32;
    apron_solid(noop,0,0,640,448,0,front_rgb);
    flush_all();
    read(0,5,tail_rgb); // retained A remains the exact color owner
    hw::scene_extent(w,h,640,448,true);
    read(0x1180,6,bg_rgb); // bank B was built before the scanout handed off
    hw::scene_extent(w,h,640,448,true);
    std::array<std::uint8_t,3*16*16> edit;
    for (unsigned i=0;i<edit.size();++i) edit[i]=front_rgb>>((i%3)*8);
    apron_upload(0,10,PSMCT24,16,16,edit.data(),edit.size()); flush_all();
    const auto imported=capture(0,7);
    need((imported[at(8,8)]&0xffffffu)==front_rgb && (imported[at(32,8)]&0xffffffu)==tail_rgb,
         "physical CT24 upload did not update the retained native bank exactly");
    std::cout<<"Wide clear: partial import and retained upload pixels; cropped/overlay selection refused; wide edges exact\n";
}

void retained_bank_writes() {
    constexpr unsigned w=1280,h=720;
    const auto seed=[](unsigned bank,unsigned rgb,unsigned z) {
        apron_solid(apron_state(bank),0,0,640,448,z,rgb,true);
        flush_all();
    };
    const auto draw_edge=[](unsigned bank,int x,unsigned z,unsigned rgb) {
        auto s=apron_state(bank); s.ctx[0].test=0x50000;
        Vertex v[2]{};
        for(unsigned i=0;i<2;++i) {
            v[i].x=27648+16*(x+int(i)*48); v[i].y=29184+16*(64+i*64);
            v[i].z=z; v[i].r=rgb; v[i].g=rgb>>8; v[i].b=rgb>>16; v[i].a=128;
        }
        ++g_setup_generation; draw(s,v,2); flush_all();
    };
    for(bool submit_between:{false,true}) {
        hw::scene_reset(); hw::scene_extent(w,h,640,448,true);
        seed(0,bg_rgb,0);
        const auto a=hw::scene_attachment();
        seed(0x8c,front_rgb,1500); // same physical Z address, different RGB
        const auto b=hw::scene_attachment();
        need(a.generation && b.generation && a.generation!=b.generation && a.depth==b.depth,
             "color banks must share the exact same physical native depth owner");
        if(submit_between) submit();
        // Return to A without another clear. The first draw is entirely
        // outside GS scissor and must see B's Z, not A's old zero.
        draw_edge(0,-100,1000,tail_rgb);
        need(hw::scene_attachment().generation==a.generation,"native-only writer did not resume A");
        draw_edge(0,-70,2000,tail_rgb);
        draw_edge(0,64,2000,tail_rgb);
        // B is still a valid RGB bank. Resume it and compare with the
        // depth written by A, then select A and B in normal source order.
        draw_edge(0x8c,-70,1800,tail_rgb);
        need(hw::scene_attachment().generation==b.generation,"writer did not resume B");
        auto select=[&](unsigned bp,unsigned token) {
            const auto pic=hw::scene_picture({bp,10,1,0,0,640,448,0,false,false,token,false,true,true},true,true);
            need(pic.width==w && pic.height==h,"resumed bank is not a complete native source");
            const auto buffer=make_buffer(std::uint64_t(w)*h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
            hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(buffer,w*4);
            submit();
            std::vector<unsigned> pixels(w*h);
            need(read_replay_buffer(buffer,pixels.size()*4,pixels.data()),"resumed bank readback");
            wgpuBufferRelease(buffer);
            hw::scene_extent(w,h,640,448,true);
            return pixels;
        };
        const auto aa=select(0,43420),bb=select(0x1180,43421);
        const auto row=unsigned(96.f*h/448.f)*w;
        const auto edge=row+80, middle=row+280, rejected=row+22;
        need((aa[rejected]&0xffffffu)==bg_rgb,"A read stale depth instead of B's clear");
        need((aa[edge]&0xffffffu)==tail_rgb && (aa[middle]&0xffffffu)==tail_rgb,
             "resumed A lost side or center draw");
        need((bb[edge]&0xffffffu)==front_rgb,"B did not see A's newer shared Z");
    }
    std::cout<<"Retained native banks: ordered A/B/A/B partial draws and shared depth with or without submit\n";
}

void depth_reseed_keeps_rgb() {
    constexpr unsigned w=1280,h=720;
    const auto target=apron_state(0);
    for(bool authored_depth:{false,true}) {
        hw::scene_reset();hw::scene_extent(w,h,640,448,true);
        apron_solid(target,0,0,640,448,0,bg_rgb,true);
        apron_solid(target,16,16,32,32,1000,front_rgb);
        flush_all();
        const auto before=hw::scene_attachment();
        need(before.generation,"depth reseed needs an initial full clear");
        if(authored_depth) {
            auto masked=target;
            masked.ctx[0].frame|=0xffffffull<<32;
            apron_solid(masked,0,0,640,448,1500,tail_rgb,true);
        } else {
            // Exercise the actual native import, not a made-up page update
            // with no uploaded source values.
            std::vector<std::uint16_t> z(640*448,1500);
            apron_upload(0x2300,10,PSMZ16S,640,448,z.data(),z.size()*sizeof(z[0]));
        }
        flush_all();
        need(hw::scene_attachment().generation==before.generation,"depth-only write lost the RGB owner");
        apron_solid(target,64,64,32,32,1000,tail_rgb); // rejects
        apron_solid(target,128,64,32,32,2000,tail_rgb); // passes
        flush_all();
        const auto attachment=hw::scene_attachment();
        const auto pic=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,43422,false,true,true},true,true);
        need(pic.width==w && pic.height==h,"depth-only write dropped valid RGB");
        const auto output=make_buffer(std::uint64_t(w)*h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));hw::scene_seal(output,w*4);submit();
        std::vector<unsigned> color(w*h);
        need(read_replay_buffer(output,color.size()*4,color.data()),"depth reseed color readback");
        wgpuBufferRelease(output);
        const auto at=[](unsigned x,unsigned y){return unsigned(y*h/448.f)*w+unsigned(160+1.5f*x);};
        need((color[at(32,32)]&0xffffffu)==front_rgb,"depth-only seed changed previous RGB");
        need((color[at(80,80)]&0xffffffu)==bg_rgb,"depth test read unowned or stale Z");
        need((color[at(144,80)]&0xffffffu)==tail_rgb,"later color draw did not read reseeded depth");
        if(authored_depth) {
            ApronDepthProbe probe;
            const auto depth=probe.read(attachment.depth,w,h);
            need(depth[10]==std::bit_cast<unsigned>(1500.f/16777216.f) &&
                 depth[w-11]==depth[10],"depth-only seed did not initialize both side apertures");
        }
    }
    std::cout<<"Depth-only native draws and source DMA preserve RGB and update exact Z/Near-Far occlusion\n";
}

void center_clip_regression() {
    constexpr unsigned w=1281,h=721,pitch=(w*4+255)&~255u,token=43402;
    const auto live=apron_state(0);
    const auto draw=[&](bool unrepresentable,bool empty,bool width_clipped,
                        bool mipmapped=false,bool both_clipped=false,bool bad_table=false,
                        unsigned no_write=0) -> std::vector<unsigned> {
        hw::scene_reset();hw::scene_extent(w,h,640,448,true);
        apron_solid(live,0,0,640,448,0,bg_rgb,true);
        apron_solid(live,20,20,10,10,200,front_rgb);
        flush_all();submit();
        // Use the actual GS geometry/setup producer; override precisely the
        // rendering state under test before the ordinary PC batch admission.
        std::array<std::uint32_t,2*kPrimWords> prims;
        std::array<std::uint32_t,2*kSetupWords> setups;
        const auto capture=[&](unsigned index) {
            const auto &batch=g_batch;
            need(batch.prims.size()==kPrimWords && batch.setups.size()==kSetupWords,"center fixture setup");
            std::copy_n(batch.prims.data(),kPrimWords,prims.begin()+index*kPrimWords);
            std::copy_n(batch.setups.data(),kSetupWords,setups.begin()+index*kSetupWords);
            prims[index*kPrimWords]=index;
        };
        apron_solid(live,100,100,30,30,1800,tail_rgb);
        capture(0);
        reset_batch();
        apron_solid(live,200,160,80,80,1800,tail_rgb);
        capture(1);
        const auto &b=g_batch;
        auto *candidate=setups.data()+kSetupWords;
        if (unrepresentable) candidate[4]=2; // preserve a red bit set in tail_rgb but clear in bg_rgb
        if (empty) candidate[width_clipped?10:11]=(1023u<<16)|900u;
        if (both_clipped) setups[11]=(1023u<<16)|900u;
        const auto mask_no_write=[](std::uint32_t *s,unsigned kind) {
            if (kind==1) { s[0]|=64u; s[7]&=~0x37u; } // ATST NEVER + KEEP, even with unsupported FBMSK
            if (kind==2) { s[0]|=512u; s[7]&=~0x300u; } // ZTST NEVER
            if (kind==3) { s[4]=0xffffffu; s[0]|=32u; } // all RGB bits masked and ZMSK
            if (kind==4) { s[0]|=64u; s[7]=(s[7]&~0x37u)|0x10u; s[4]=0xffffffu; } // NEVER + FB_ONLY + masked RGB
            if (kind==5) { s[0]|=64u|32u; s[7]=(s[7]&~0x37u)|0x20u; } // NEVER + ZB_ONLY + ZMSK
            if (kind==6) { s[0]|=64u; s[7]=(s[7]&~0x37u)|0x30u; s[4]=0xffffffu; } // NEVER + RGB_ONLY + masked RGB
        };
        if (no_write) {
            mask_no_write(candidate,no_write);
            if (mipmapped || bad_table) mask_no_write(setups.data(),no_write);
        }
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        const bool malformed_writer=bad_table && !no_write;
        bool rejected=false;
        try {
            hw::scene_batch({prims.data(),2,setups.data(),2,b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,b.zte,b.zwrite,
                             100,100,b.maxx,b.maxy,nullptr,0,1,false,{},true},mipmapped,bad_table?0u:~0u);
        } catch (const std::runtime_error &error) {
            if (!malformed_writer || std::string_view(error.what()).find("replacement table bounds")==std::string_view::npos) throw;
            rejected=true;
        }
        reset_batch(); // this consumer fixture does not also execute the packed GS commands
        need(rejected==malformed_writer,"malformed active replacement was not refused");
        const auto attachment=hw::scene_attachment();
        const auto picture=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,token,false,true,true},true,true);
        if (rejected) {
            need(!picture.width,"malformed replacement published a scene");
            return {};
        }
        need(picture.width==w&&picture.height==h,"invisible draw revoked a valid native source");
        const auto output=make_buffer(std::uint64_t(pitch)*h,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_seal(output,pitch);submit();
        std::vector<unsigned> color(std::size_t(pitch/4)*h);
        need(read_replay_buffer(output,color.size()*4,color.data()),"center native scene readback");
        const auto x=unsigned((0.75f*115.f+80.f)*w/640.f),y=unsigned(115.f*h/448.f);
        need((color[y*pitch/4+x]&0xffffffu)==(both_clipped || (no_write && (mipmapped || bad_table))?bg_rgb:tail_rgb),"preceding draw coverage changed");
        const auto probe_x=unsigned((0.75f*235.f+80.f)*w/640.f),probe_y=unsigned(195.f*h/448.f);
        const auto written=(tail_rgb&~2u)|(bg_rgb&2u);
        need((color[probe_y*pitch/4+probe_x]&0xffffffu)==(empty || no_write ? bg_rgb : unrepresentable ? written : tail_rgb),
             "candidate draw did not apply exact partial mask, clipping or attachment test");
        wgpuBufferRelease(output);
        ApronDepthProbe probe;
        const auto depth=probe.read(attachment.depth,w,h);
        color.insert(color.end(),depth.begin(),depth.end());
        return color;
    };
    const auto control=draw(false,true,false);
    need(draw(true,true,false)==control,"vertically empty source changed native color/depth");
    need(draw(true,true,true)==control,"horizontally empty source changed native color/depth");
    draw(true,false,false);
    const auto no_draw=draw(false,true,false,false,true);
    need(draw(false,true,false,true,true)==no_draw,"invisible mipmapped batch revoked native scene");
    draw(false,false,false,true);
    draw(false,true,false,false,true,true); // invalid replacement metadata on active writers must fail closed
    draw(false,false,false,false,false,true);
    for (unsigned rule=1; rule<=6; ++rule) {
        need(draw(true,false,false,false,false,false,rule)==control,"provably dead writer changed native color/depth");
        need(draw(false,false,false,true,false,false,rule)==no_draw,"no-op mip batch fell back to GS");
        need(draw(false,false,false,false,false,true,rule)==no_draw,"no-op invalid table fell back to GS");
    }
    std::cout<<"Central native scene: exact partial mask, clipped and dead writers; malformed active descriptors refused\n";
}

void triangle_alpha_edge() {
    constexpr unsigned w=1280,h=720,pitch=w*4;
    constexpr unsigned x=1119,y=144,gs_x=639,gs_y=89;
    const auto live=apron_state(0);
    const auto run = [&](unsigned low,unsigned high,unsigned threshold) {
        hw::scene_reset(); hw::scene_extent(w,h,640,448,true);
        std::array<unsigned,16> tex;
        tex.fill(0x80000000|front_rgb);
        apron_upload(0x3a00,1,0,4,4,tex.data(),sizeof(tex));
        apron_solid(live,0,0,640,448,0,bg_rgb,true);
        flush_all();submit();
        auto state=live;
        state.prim=3|8|16|256;
        auto &c=state.ctx[0];
        c.tex0=0x3a00|(1ull<<14)|(2ull<<26)|(2ull<<30)|(1ull<<34);
        c.tex1=0; c.clamp=5; c.test=0x5000b|(threshold<<4);
        Vertex v[3]{};
        for(unsigned i=0;i<3;++i) {
            v[i].x=27648+16*(i?640:128);
            v[i].y=29184+16*(i==2?400:64);
            v[i].z=1800;v[i].u=v[i].v=8;
            v[i].r=v[i].g=v[i].b=128;
            v[i].a=i?high:low;
        }
        ++g_setup_generation; draw(state,v,3); flush_all();
        const auto attachment=hw::scene_attachment();
        const auto picture=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,43411,false,true,true},true,true);
        need(picture.width==w&&picture.height==h,"alpha triangle failed to reach the native scene");
        const auto output=make_buffer(std::uint64_t(pitch)*h,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_seal(output,pitch); submit();
        std::vector<unsigned> color(w*h);
        need(read_replay_buffer(output,color.size()*4,color.data()),"alpha scene readback");
        wgpuBufferRelease(output);
        ApronDepthProbe probe;
        auto depth=probe.read(attachment.depth,w,h);
        // Both sample positions are strictly below the exact right vertex
        // alpha of 64. The last PC column is inside the old 0.001 bias.
        unsigned cf[5],zf[5];
        fmt_words(1,0,10,cf);
        fmt_words(0x3a,0x118*32,10,zf);
        std::vector<unsigned> vram(kMemorySize/4);
        need(read_back(g_vram,vram.size()*4,vram.data()),"canonical cutout readback");
        const auto pc0=color[y*w+x]&0xffffffu, pz0=depth[y*w+x];
        const auto pc1=color[y*w+x-1]&0xffffffu, pz1=depth[y*w+x-1];
        const auto g0=vram[word_at(cf,gs_x,gs_y)]&0xffffffu;
        const auto half = g_swizzle[zf[2]+(gs_y&63u)*64u+(gs_x&63u)] & 2u;
        const auto gz0=(vram[word_at(zf,gs_x,gs_y)]>>(8u*half))&0xffffu;
        return std::array<unsigned,6>{pc0,pz0,pc1,pz1,g0,gz0};
    };
    const auto at = run(64,64,64);
    const auto below = run(63,63,64);
    const auto edge = run(63,64,64);
    need(at[0]==front_rgb && at[2]==front_rgb && at[1]!=below[1] && at[3]!=below[3] &&
         below[0]==bg_rgb && below[2]==bg_rgb && at[4]==front_rgb && at[5]==1800 &&
         below[4]==bg_rgb && below[5]==0, "alpha threshold controls");
    need(run(65,65,64)==at && run(64,65,64)==at,
         "alpha at or above the threshold must preserve color and depth writes");
    need(edge==below,"fragment alpha just below the threshold must not change color or depth");
    std::cout<<"Central cutout: GS and PC agree on color and depth around the alpha threshold\n";
}

// Render the same source strips inside 4:3 and outside both clip planes.
// Non-convex strips take this ordinary triangle writer, which loads the CLUT
// and blends each triangle in order, including two that cover the same pixels.
void projected_field_strips() {
    constexpr unsigned w=1280,h=720;
    auto state=apron_state(0);
    hw::scene_reset();
    hw::scene_extent(w,h,640,448,true);
    apron_solid(state,0,0,640,448,0,bg_rgb,true);
    flush_all();
    state.prim=0x174;
    state.ctx[0].tex0=field_tex0;
    state.ctx[0].tex1=0x260;
    std::vector<std::uint8_t> indices(256*256);
    for (unsigned i=0;i<indices.size();++i) indices[i]=(i&1) ? 27 : 141;
    const auto palette=apron_palette(0x60755028u,0x608be52cu);
    apron_upload(texbp,4,PSMT8H,256,256,indices.data(),indices.size());
    apron_upload(palbp,1,PSMCT32,16,16,palette.data(),sizeof palette);
    load_clut(state.ctx[0].tex0,0);
    const std::array<std::array<int,4>,4> xs{{{8,32,8,0},{8,32,8,32},{8,32,20,32},{8,32,8,8}}};
    const std::array<std::array<int,4>,4> ys{{{0,0,24,40},{0,0,24,0},{0,0,0,24},{0,0,24,0}}};
    for (int origin : {-64,-16,128,256,624,688}) {
        for (unsigned row=0;row<xs.size();++row) {
            std::array<Vertex,4> strip{};
            for (unsigned i=0;i<4;++i) {
                auto &v=strip[i];
                v.x=27648+16*(origin+xs[row][i]);
                v.y=29184+16*(32+64*row+ys[row][i]);
                v.z=1200;
                v.r=v.g=v.b=v.a=128;
                v.u=origin==256 ? 128 : 136; // integer-UV control vs live half texel
                v.v=136;
                v.f=255;
            }
            ++g_setup_generation;
            draw(state,strip.data(),3);
            draw(state,strip.data()+1,3);
        }
    }
    flush_all();
    const auto attachment=hw::scene_attachment();
    const auto picture=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,43412,false,true,true},true,true);
    need(picture.width==w && picture.height==h,"ordinary side triangles lost the field");
    const auto output=make_buffer(std::uint64_t(w)*h*4,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    hw::scene_position(static_cast<unsigned>(g_commands.size()));hw::scene_seal(output,w*4);submit();
    std::vector<unsigned> color(w*h);
    need(read_replay_buffer(output,color.size()*4,color.data()),"ordinary field strip color");
    wgpuBufferRelease(output);
    ApronDepthProbe probe;
    const auto depth=probe.read(attachment.depth,w,h);
    for (unsigned row=0;row<xs.size();++row) {
        unsigned covered=0, different_uv=0;
        for(unsigned y=(32+64*row)*h/448;y<(80+64*row)*h/448;++y) for(unsigned x=0;x<60;++x) {
            const unsigned center=y*w+352+x; // 160 + 128 * 1.5
            for(unsigned edge : {center-288,center-216,center+744,center+840}) {
                need(depth[edge]==depth[center],"ordinary field strip side coverage or depth");
                if(depth[center]) need(color[edge]==color[center],"ordinary field strip side blending");
            }
            covered+=depth[center]!=0;
            different_uv+=depth[center] && color[center]!=color[center+192];
        }
        need(covered>100,"empty reference field strip");
        need(different_uv>100,"live and integer UV controls sampled the same color");
    }
    std::cout<<"Ordinary field strips: both wide edges match center color and depth for concave, collapsed and overlapping triangles\n";
}

// A direct-color material must retain the same static-texture provenance
// when its original primitive moves outside the classic scissor.
void static_material_at_native_edge() {
    constexpr unsigned w=1280,h=720;
    hw::scene_reset(); hw::scene_extent(w,h,640,448,true);
    auto s=apron_state(0);
    apron_solid(s,0,0,640,448,0,bg_rgb,true);
    flush_all();
    std::array<unsigned,128*64> tex{};
    for (unsigned y=0;y<64;++y) for (unsigned x=0;x<128;++x)
        tex[y*128+x]=0x80000000u|((x^y)&1u ? 0xe0c020u : 0x1040d0u);
    apron_upload(0x3a00,2,PSMCT32,128,64,tex.data(),sizeof tex);
    s.prim=3|16|256;
    auto &c=s.ctx[0];
    c.tex0=0x3a00|(2ull<<14)|(7ull<<26)|(6ull<<30)|(1ull<<34);
    c.tex1=0x60; c.clamp=5; c.test=0x50000;
    for (int origin : {128,-64,672}) {
        Vertex v[3]{};
        for(unsigned i=0;i<3;++i) {
            v[i].x=27648+16*(origin+(i==1?40:0));
            v[i].y=29184+16*(64+(i==2?48:0));
            v[i].z=1800; v[i].r=v[i].g=v[i].b=v[i].a=128; v[i].f=255;
            v[i].u=8+(i==1?120*16:0); v[i].v=8+(i==2?4*16:0);
        }
        ++g_setup_generation; draw(s,v,3);
        if(origin==128)
            need(g_batch.prims.size()==kPrimWords && (g_batch.prims[1]&hw::kSceneStaticTexture),
                 "central material must be certified by the production producer");
    }
    flush_all();
    const auto attachment=hw::scene_attachment();
    const auto pic=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,43413,false,true,true},true,true);
    need(pic.width==w && pic.height==h,"static material edge lost native attachment");
    const auto output=make_buffer(std::uint64_t(w)*h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(output,w*4); submit();
    std::vector<unsigned> color(w*h);
    need(read_replay_buffer(output,color.size()*4,color.data()),"static material RGB");
    wgpuBufferRelease(output);
    ApronDepthProbe probe;
    const auto depth=probe.read(attachment.depth,w,h);
    unsigned samples=0;
    for(unsigned y=104;y<180;++y) for(unsigned x=354;x<409;++x) {
        const auto center=y*w+x;
        for(unsigned edge:{center-288,center+816}) {
            need(depth[edge]==depth[center],"native material edge depth differs from center");
            if(depth[center]) for(unsigned shift:{0u,8u,16u,24u}) {
                const int a=(color[edge]>>shift)&255u,b=(color[center]>>shift)&255u;
                need(std::abs(a-b)<=1,"native material edge sampler differs from center");
            }
        }
        samples+=depth[center]!=0;
    }
    need(samples>100,"static material comparison must contain real shaded samples");
    std::cout<<"Static material: matching color/depth at center and both native edges\n";
}

// A one-unit Z slope stays in the same integer bin as the flat layer.
// Probe well inside the triangle, away from coverage and rounding boundaries.
void triangle_depth_layers() {
    constexpr unsigned w=1280,h=720;
    const auto state=apron_state(0);
    for (bool descending : {false,true}) for (bool strict : {true,false}) {
        hw::scene_reset(); hw::scene_extent(w,h,640,448,true);
        apron_solid(state,0,0,640,448,0,bg_rgb,true);
        apron_solid(state,64,64,320,160,1800,front_rgb);
        auto tri=state;
        tri.prim=3;
        tri.ctx[0].test=strict ? 0x70000 : 0x50000;
        Vertex v[3]{};
        for (unsigned i=0;i<3;++i) {
            v[i].x=27648+16*(i==1 ? 384 : 64);
            v[i].y=29184+16*(i==2 ? 224 : 64);
            v[i].z=1800+unsigned(descending ? i==0 : i!=0);
            v[i].r=tail_rgb&255; v[i].g=(tail_rgb>>8)&255; v[i].b=tail_rgb>>16; v[i].a=128;
        }
        ++g_setup_generation; draw(tri,v,3); flush_all();
        const auto attachment=hw::scene_attachment();
        const auto picture=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,43411,false,true,true},true,true);
        need(picture.width==w && picture.height==h,"depth layers missing native scene");
        const auto output=make_buffer(std::uint64_t(w)*h*4,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_seal(output,w*4); submit();
        std::vector<unsigned> color(w*h),vram(kMemorySize/4);
        need(read_replay_buffer(output,color.size()*4,color.data()),"depth layers color readback");
        wgpuBufferRelease(output);
        need(read_back(g_vram,vram.size()*4,vram.data()),"depth layers canonical readback");
        ApronDepthProbe probe;
        const auto depth=probe.read(attachment.depth,w,h);
        unsigned fmt[5]; fmt_words(1,0,10,fmt);
        const unsigned expected=strict ? front_rgb : tail_rgb;
        need((vram[word_at(fmt,160,96)]&0xffffffu)==expected,"canonical integer Z comparison");
        // The 4:3 viewport covers physical x=[160,1120) on this 16:9 target.
        const unsigned pixel=(96*h/448)*w+160+160*960/640;
        need((color[pixel]&0xffffffu)==expected,"fractional native Z changed overlapping layer order");
        need(depth[pixel]==std::bit_cast<unsigned>(1800.f/16777216.f),"fractional native Z stored in scene");
    }
    std::cout<<"Overlapping layers: native and canonical integer Z agree on both slopes, GEQUAL and GREATER\n";
}

void retained_target_pressure() {
    constexpr unsigned w=1280,h=720;
    constexpr auto mib=1ull<<20;
    const auto stat=[] {
        WGPUGlobalReport report{};
        wgpuGenerateReport(g_instance,&report);
        return report.hub.textures.numKeptFromUser;
    };
    record_textures=true;
    hw::scene_reset(); hw::scene_extent(w,h,640,448,true);
    for (const auto &[bp,base,edge]:{std::array{0u,bg_rgb,front_rgb},std::array{0x1180u,front_rgb,tail_rgb}}) {
        apron_solid(apron_state(bp/32),0,0,640,448,0,base,true);
        apron_solid(apron_state(bp/32),unsigned(-100),64,48,64,100,edge);
        flush_all();
        if(!bp) {
            const auto front=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,1,false,true,true},true,true);
            need(front.width==w && front.height==h,"pressure fixture never published the front bank");
        }
        submit();
    }
    const auto baseline_handles=stat();
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    hw::TextureDecoder decoder;
    need(decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables),"pressure alias decoder");
    const auto check_alias=[&](unsigned bp,unsigned bw,unsigned pixel) {
        // The latest scratch target wrote CT24 after a CT32 upload. Read it
        // through the shared texture decoder as CT32 after the overlay folded.
        const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        std::array<unsigned,60> setup{};
        setup[12]=bp*32;setup[13]=bw;setup[14]=PSMCT32;
        fmt_words(PSMCT32,setup[12],setup[13],setup.data()+25);
        const auto texture=decoder.decode(enc,setup.data(),hw::texture_import::epoch,hw::live::native_memory_bridge.sources());
        need(bool(texture),"pressure alias decode");
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
        unsigned got{};
        if(!read_back(texture->pixels,4,&got) || got!=pixel) {
            std::fprintf(stderr,"pressure alias FBP %u: %#010x expected %#010x\n",bp,got,pixel);
            throw std::runtime_error("pressure export lost CT24 RGB or CT32 alpha");
        }
    };
    check_alias(0,10,bg_rgb);
    std::uint64_t peak{};
    std::size_t max_handles=baseline_handles;
    unsigned folds{};
    // Overlapping ordinary targets are neither wide nor displayable. Their
    // invalid draw proofs must not retain all three depth planes forever.
    for(unsigned i=0;i<200;++i) {
        const auto bp=355+i%65,bw=9-i/65;
        const unsigned alpha=0x6d000000, color=0x130000|i;
        apron_upload(bp*32,bw,PSMCT32,1,1,&alpha,sizeof alpha);
        auto s=apron_state(0);s.ctx[0].frame=bp|(bw<<16)|(1u<<24);
        s.ctx[0].zbuf=(1ull<<32)|(0xaull<<24)|bp;  // independent, masked Z16S in the scratch range
        s.ctx[0].scissor=(299ull<<48)|(std::uint64_t(bw*64-1)<<16);
        apron_solid(s,0,0,4,4,1,color,true);
        flush_all(); submit();
        wgpuDevicePoll(g_device,true,nullptr);
        const auto bytes=live_texture_bytes;
        peak=std::max(peak,bytes);max_handles=std::max(max_handles,stat());
        if(hw::live::native_memory_bridge.empty()) {
            ++folds;
            check_alias(bp,bw,alpha|color);  // last dirty draw at the fold
            check_alias(0,10,bg_rgb);        // older source, disjoint from the churn
        }
        if(peak>256*mib || max_handles>baseline_handles+180) {
            std::cerr<<"ordinary target pressure: "<<peak<<" texel bytes, "<<max_handles<<" live WGPU textures after "<<i+1<<" submissions\n";
            throw std::runtime_error("ordinary invalid targets retain unbounded native attachments");
        }
    }
    if(folds<2) {
        std::cerr<<"pressure folds="<<folds<<" peak="<<peak<<" live handles="<<max_handles<<'\n';
        throw std::runtime_error("ordinary target churn did not exercise two ordered pressure folds");
    }
    for(const auto &[bp,edge]:{std::array{0u,front_rgb},std::array{0x1180u,tail_rgb}}) {
        const auto picture=hw::scene_picture({bp,10,1,0,0,640,448,0,false,false,bp+2,false,true,true},true,true);
        need(picture.width==w && picture.height==h,"pressure evicted a display bank");
        const auto buf=make_buffer(std::uint64_t(w)*h*4,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));hw::scene_seal(buf,w*4);submit();
        std::vector<unsigned> color(w*h);
        need(read_replay_buffer(buf,color.size()*4,color.data()),"pressure display readback");
        wgpuBufferRelease(buf);
        need((color[(96*h/448)*w+40]&0xffffffu)==edge,"pressure lost exact nonreconstructible Hor+ pixels");
    }
    std::cout<<"Ordinary target pressure: "<<folds<<" ordered folds, peak "<<peak<<" unique native texel bytes; "
             <<max_handles<<" live WGPU textures, CT32 alias and both Hor+ banks exact\n";
    record_textures=false;
}

void complete_motion_regression() {
    namespace a=::at1::effect_author;
    namespace s=::at1::wgpu_scene;
    constexpr unsigned w=64,h=48;
    constexpr std::uint64_t first=52401;
    constexpr unsigned clear_rgba=0x80603040u;
    hw::scene_reset(); hw::scene_extent(w,h,w,h);
    hw::scene_motion_capture(true);
    const auto layout=authored_scene::layout.load();
    auto gs=state(0,PSMCT32);
    gs.ctx[0].zbuf=0x80; // independent, fully writable Z32 plane
    gs.ctx[0].test=0x30000; // unconditionally initialize both planes
    const auto seed=[&](unsigned rgb=clear_rgba) {
        queue_state(gs,make_sprite({0,0,w,h},rgb),0);
        submit(); // consume actual clear on an earlier submit
    };
    const auto image=[](std::array<std::uint8_t,4> rgba) {
        return std::make_shared<const a::RgbaImage>(a::RgbaImage{1,1,{rgba}});
    };
    const auto red=image({255,0,0,255}), blue=image({0,0,255,255});
    const auto append=[&](int x,bool valid=true,bool flush=true) {
        const auto make_v=[](int x,int y,float u,float v) {
            return a::MeshVertex{{2.f*x/w-1.f,1.f-2.f*y/h,0.25f,1.f},{u,v}};
        };
        const auto geom=std::make_shared<const a::MeshGeometry>(a::MeshGeometry{{
            make_v(x,12,0,0),make_v(x+8,12,1,0),make_v(x,24,0,1),make_v(x+8,24,1,1)},{0,1,2,1,3,2}});
        a::Material depth; depth.depth_write=true;
        const a::MeshDraw mesh{0,7,geom,0,6,depth,{},valid ? 31u : 0u,19};
        auto group=a::Group{{{{0,0,w,h}}},{{7,red,11,false}},{mesh}};
#ifndef AT1_NATIVE_MODEL_SHADOW
        const auto held=geom.use_count();
#endif
        need(hw::append_authored_scene(hw::scene_attachment(),group),"canonical authored mesh");
#ifndef AT1_NATIVE_MODEL_SHADOW
        need(geom.use_count()-held==1,"canonical mesh was not retained for the ordered replay");
#endif
        if (flush) submit();

        // A second producer reuses the local ordinal with another version,
        // its own origin and different scissor. It occludes the moving mesh.
        const auto v=[](int x,int y,int u,int v){return a::SpriteVertex{16*x+16,16*y+32,8388608,u,v};};
        const a::ImageQuad hud{0,7,{v(0,0,0,0),v(w,0,16,0),v(0,h,0,16),v(w,h,16,16)},
            depth,a::Scissor{28,16,33,21},62,valid ? 23u : 0u};
        group={{{{16,32,w,h}}},{{7,blue,12,false}},{hud}};
        need(hw::append_authored_scene(hw::scene_attachment(),group),"canonical authored HUD");
        if (flush) submit();
    };
    const auto seal=[&](std::uint64_t token,bool expect,bool movie=false,bool maybe=false) {
        const auto scene=hw::scene_picture({0,1,PSMCT32,0,0,w,h,0,false,false,token},!movie,true);
        need(scene.width==w && scene.height==h,"production display lost mixed-source scene");
        auto canonical=hw::scene_seal_texture();
        need(bool(canonical),"canonical texture seal failed");
        if(canonical.motion_candidate!=(expect || maybe ? token : 0))
            std::cerr<<"source "<<token<<" candidate="<<canonical.motion_candidate<<" expect="<<(expect||maybe)<<'\n';
        need(canonical.motion_candidate==(expect || maybe ? token : 0),"incorrect typed draw preflight for exact scanout");
        need(!hw::take_scene_motion(token,layout),"motion recipe escaped before the seal encoder");
        submit();
        need(!hw::take_scene_motion(token+1000,layout),"recipe offered for a different source token");
        auto motion=hw::take_scene_motion(token,layout);
        need(bool(motion)==expect,"complete recipe admission/refusal mismatch");
        need(!hw::take_scene_motion(token,layout),"recipe reused after consumption");
        if (motion) {
            need(motion->target->color()==canonical.color && motion->parts.size()==2 &&
                 motion->group.passes.size()==3 && motion->group.images.size()==2,
                 "recipe does not cover the exact sealed color and all ordered contributors");
            need(motion->parts[0].part==31 && motion->parts[1].part==62 &&
                 motion->group.images[0].generation==11 && motion->group.images[1].generation==12,
                 "mixed producer identity, order or image remap changed");
        }
        // Selecting next source starts a new draw interval but cannot
        // release the tested seal's shared motion lease.
        hw::scene_extent(w,h,w,h);
        return motion;
    };
    const auto read_color=[&](WGPUTexture tex) {
        const auto buffer=make_buffer(w*h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=tex;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=buffer; to.layout.bytesPerRow=w*4;
        const WGPUExtent3D size{w,h,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);
        std::array<unsigned,w*h> out{};
        need(read_replay_buffer(buffer,sizeof out,out.data()),"motion color readback");
        wgpuBufferRelease(buffer);
        return out;
    };
    seed(); append(12); const auto left=seal(first,true);
    const auto frozen=read_color(left->target->color());
    need(frozen[0]==clear_rgba,"ordinary CT32 clear color/alpha not reproduced");
    seed(); append(36,true,false); const auto right=seal(first+1,true); // only pending typed draws
    need(left->continuity==right->continuity && left->target->disjoint(*right->target),"source continuity or immutable banks");
    need(read_color(left->target->color())==frozen,"future canonical color overwrote the retained source");
    ApronDepthProbe probe;
    const auto z=probe.read(left->target->views().depth,w,h);
    need(z[14*w+14]==std::bit_cast<unsigned>(.25f) && z[14*w+38]==0,"later Z writer modified a held endpoint");

    const auto &renderer=hw::scene_motion_renderer();
    s::ScenePlayback playback(g_device,16'666'667); // two 120 Hz cadence periods, rounded up
    need(playback.configure(120),"configure mixed-source interpolation");
    const auto publish=[&](const hw::SceneMotionFrame &frame,std::int64_t ns) {
        const auto target=frame.target->layout();
        return playback.publish_authored(renderer,{frame.picture,frame.continuity,ns,target,frame.parts,s::TargetCoverage::complete},
            frame.group,frame.target->views(),{0,255,255});
    };
    // Use an exact 60 Hz interval aligned to this fixture's cadence.
    constexpr std::int64_t time=50'000'000,step=16'666'666;
    const auto left_draw=publish(*left,time);
    need(bool(left_draw) && bool(publish(*right,time+step)),"consumer refused complete producer frames");
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT; td.dimension=WGPUTextureDimension_2D;
    td.size={w,h,1}; td.format=s::Painter::color_format;
    td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst|WGPUTextureUsage_StorageBinding;
    const auto out=wgpuDeviceCreateTexture(g_device,&td);
    td.format=s::Painter::depth_format; td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    const auto depth=wgpuDeviceCreateTexture(g_device,&td);
    const auto target=s::HeldSceneTarget::retain(left->target->layout(),UINT64_MAX,out,depth,0xffffff);
    need(bool(target),"independent intermediate target");
    const auto encode=[&](auto record) {
        const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        need(record(encoder),"actual producer replay refused");
        const auto cmd=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&cmd);
        wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(encoder);
    };
    encode([&](auto encoder){return left_draw->record(renderer,encoder,target->layout(),target->views());});
    need(read_color(out)==frozen,"left source replay does not match exact producer pixels");
    encode([&](auto encoder){return playback.record_intermediate(time+25'000'000,
         renderer,encoder,target->layout(),target->views());});
    const auto result=read_color(out);
    const auto expected=[&](unsigned x,unsigned y){
        if (x>=28 && x<=33 && y>=16 && y<=21) return 0xffff0000u;
        if (x>=24 && x<32 && y>=12 && y<24) return 0xff0000ffu;
        return clear_rgba;
    };
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) if (result[y*w+x]!=expected(x,y)) {
        std::cerr<<"midpoint pixel "<<x<<','<<y<<": actual="<<std::hex<<result[y*w+x]
                 <<" expected="<<expected(x,y)<<std::dec<<'\n';
        throw std::runtime_error("midpoint pixels differ from independent geometry, clear or foreground occlusion");
    }
    // Ordinary valid canonical raster after the clear still paints, but an
    // authored suffix cannot claim it or revive that expired proof.
    seed(); queue_state(gs,make_sprite({40,4,6,6},0x20a0c0),0); submit();
    append(12,true,false); seal(first+2,false,false,true); // pending typed draw isn't coverage
    seed(); append(12,false,false); seal(first+3,false); // no IDs; old tape ordinals may be reused
    seed(); append(12); seal(first+4,false,true); // movie/transition ownership
    seed(); append(12); const auto restarted=seal(first+5,true);
    need(restarted->continuity!=left->continuity,"producer paired across refused sources");
    seal(first+6,false); // repeat bank without a new clear

    // Use the production typed geometry intake and material planner, with
    // an ordinary GS background and a native authored foreground at real Z.
    // The control paints independently, directly at the intermediate input.
    constexpr unsigned motion_tbp=0x3000; // disjoint from color and the ZBUF at 0x1000
    std::array<std::uint32_t,8*8> material_pixels{};
    for (unsigned i=0;i<material_pixels.size();++i) material_pixels[i]=0x805040d0u+(i%8)*5;
    const auto upload_motion_material=[&] {
        apron_upload(motion_tbp,1,PSMCT32,8,8,material_pixels.data(),sizeof material_pixels);
        flush_all(); submit();
    };
    upload_motion_material();
    const auto transfer=[](unsigned bp,unsigned psm,unsigned x,unsigned y,unsigned w,unsigned h,
                           const void *pixels,std::size_t bytes) {
        State dma{};
        dma.bitbltbuf=(std::uint64_t(bp)<<32)|(1ull<<48)|(std::uint64_t(psm)<<56);
        dma.trxpos=(std::uint64_t(x)<<32)|(std::uint64_t(y)<<48);
        dma.trxreg=w|(std::uint64_t(h)<<32);
        image_begin(dma);
        image_data(static_cast<const std::uint8_t *>(pixels),bytes);
        flush_all(); submit();
    };
    const auto source_edits=[&](std::uint8_t alpha,std::uint16_t z) {
        std::array<std::uint8_t,8> nibbles; nibbles.fill(alpha);
        std::array<std::uint16_t,16> z16; z16.fill(z);
        transfer(0,0x24,26,14,4,4,nibbles.data(),sizeof nibbles); // CT24 neighbouring alpha nibble
        transfer(0x1000,PSMZ16S,25,12,4,4,z16.data(),sizeof z16);
    };
    std::vector<unsigned> control_depth;
    const auto native_frame=[&](std::uint64_t token, int x, bool mark, std::uint64_t life=77, bool newer=false) {
        namespace geometry=::ps2::at1_geometry;
        auto state=gs;
        state.ctx[0].frame|=1ull<<24; // ordinary field CT24 path, preserving the high byte
        state.ctx[0].zbuf|=0x0aull<<24; // retail field Z16S (0x3a), not Z32
        auto clear=make_sprite({0,0,w,h},clear_rgba);
        clear[0].z=clear[1].z=900;
        // Leave an independently owned back color bank on the same physical
        // Z16S plane. The following H2L Z patch must be mirrored to both;
        // it is one ordered source assignment, not a foreign depth change.
        auto back=state;
        back.ctx[0].frame|=0x8cu;
        queue_state(back,clear,0); submit();
        const auto back_owner=hw::scene_attachment();
        queue_state(state,clear,0); submit();
        const auto front_owner=hw::scene_attachment();
        need(back_owner.generation && front_owner.generation && back_owner.generation!=front_owner.generation &&
             back_owner.depth==front_owner.depth,"regression must mirror the upload into two banks sharing Z16S");
        state.ctx[0].test=0x50000; // GEQUAL
        // Non-byte-aligned FBMSK uses the production integer composition
        // shader and its ordered R32Uint depth snapshot, not just float Z.
        auto masked=state;
        masked.ctx[0].frame|=0x0full<<32;
        const auto depth_gate=[&](double x,unsigned z) {
            auto sprite=make_sprite({x,2,6,6},0xa09870);
            sprite[0].z=sprite[1].z=z;
            queue_state(masked,sprite,0);
        };
        depth_gate(2,899);  // must fail against the retained seed's exact 900
        depth_gate(12,900); // must pass GEQUAL and preserve the masked red nibble
        state.prim=0x116; // actual direct-color fixed-UV material, TFX decal
        state.ctx[0].tex0=motion_tbp|(1ull<<14)|(3ull<<26)|(3ull<<30)|(1ull<<34)|(1ull<<35);
        geometry::Draw draw;
        draw.header={unsigned(state.prim),state.ctx[0].tex0,1,geometry::world,2,unsigned(geometry::Family::qmap)};
        draw.vertices[0]={float(x),12.f,3456,0x80808080,0,0};
        draw.vertices[1]={float(x+8),24.f,3456,0x80808080,128,128};
        if (mark) { draw.motion_part=0x5100000000000001ull; draw.motion_lifetime=life; }
        need(draw_native_geometry(state,draw),"production native sprite intake");
        const auto neighbor=[&](float x,unsigned rgba,unsigned part) {
            auto solid=state;
            solid.prim=6;
            geometry::Draw q;
            q.header={6,0,1,geometry::world,2,unsigned(geometry::Family::qmap)};
            q.vertices[0]={x,30.f,4000,rgba}; q.vertices[1]={x+6,38.f,4000,rgba};
            if (mark) { q.motion_part=0x5100000000000000ull|part; q.motion_lifetime=900; }
            need(draw_native_geometry(solid,q),"neighbor through production typed intake");
        };
        if (newer) neighbor(48,0x80f01010,4); // new contributor: not visible on the held left tape
        else neighbor(2,0x8010e010,2); // disappearing: still exactly visible during this interior
        neighbor(25,newer ? 0x8010f0f0 : 0x80f010a0,3); // fixed XY, changed authored tint
        flush_all(); submit();
        source_edits(0x99,2100);
        const auto V=[](int x,int y,int u,int v) { return a::SpriteVertex{16*x,16*y,8388608,u,v}; };
        a::Material depth; depth.depth_write=true;
        const a::ImageQuad foreground{0,1,{V(0,0,0,0),V(w,0,16,0),V(0,h,0,16),V(w,h,16,16)},
            depth,a::Scissor{28,16,33,21}};
        need(hw::append_authored_scene(hw::scene_attachment(),{{{{0,0,w,h}}},{{1,blue,12,false}},{foreground}}),
            "ordered foreground over native sprite");
        const auto depth_view=hw::scene_attachment().depth;
        hw::scene_motion_audit(token);
        hw::scene_picture({0,1,PSMCT24,0,0,w,h,0,false,false,token,false,true,true},true,true);
        auto texture=hw::scene_seal_texture();
        need(bool(texture) && texture.motion_candidate==(mark ? token : 0),"wrong production native candidate");
        submit();
        auto motion=hw::take_scene_motion(token,layout);
        need(bool(motion)==mark && (!motion || motion->replay),"incorrect mixed ordered tape certification");
        if (!mark) control_depth=probe.read(depth_view,w,h);
        hw::scene_extent(w,h,w,h);
        return std::pair{std::move(texture),std::move(motion)};
    };
    const auto [original_a,a_pose]=native_frame(first+7,12,true);
    const auto [original_b,b_pose]=native_frame(first+8,36,true,77,true);
    need(a_pose->replay->moves_to(*b_pose->replay),"exact native scene pair refused");
    const auto [control,no_motion]=native_frame(first+9,24,false);
    const auto before=read_color(original_a.color), after=read_color(original_b.color), reference=read_color(control.color);
    const auto reference_z=control_depth;
    const auto [quarter_control,quarter_no_motion]=native_frame(first+10,18,false);
    const auto quarter_reference=read_color(quarter_control.color);
    const auto quarter_z=control_depth;
    td.format=s::Painter::color_format;
    td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst|WGPUTextureUsage_StorageBinding;
    const auto quarter_out=wgpuDeviceCreateTexture(g_device,&td);
    td.format=s::Painter::depth_format;
    td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    const auto quarter_depth=wgpuDeviceCreateTexture(g_device,&td);
    const auto quarter_target=s::HeldSceneTarget::retain(left->target->layout(),UINT64_MAX-1,quarter_out,quarter_depth,0xffffff);
    need(bool(quarter_target),"second independent intermediate target");
    need(before[14*w+13]!=reference[14*w+13] && after[14*w+39]!=reference[14*w+39] &&
         reference[14*w+25]!=before[14*w+25] && reference[14*w+25]!=after[14*w+25],
         "control does not exercise vacated and newly covered pixels");
    for (unsigned x:{4u,27u,50u}) need(reference[32*w+x]==before[32*w+x] && reference[32*w+x]!=after[32*w+x],
        "control does not exercise left hold against disappeared/spawned/retinted parts");
    need((reference[4*w+4]&0xffffffu)==(clear_rgba&0xffffffu) && (reference[4*w+14]&0xffffffu)==0xa09870u,
        "Z16S exact GEQUAL witness did not distinguish Z=899 from the seeded Z=900");
    need(reference_z[4*w+4]==std::bit_cast<unsigned>(900.f/16777216.f),"Z16S seed lost the independent float-depth value");
    need(((reference[14*w+26]>>24)&15u)==9 && (reference[14*w+26]&0xffffffu)!=(clear_rgba&0xffffffu),
        "covered high alpha nibble did not leave the midpoint geometry RGB independent");
    need(reference_z[12*w+25]==std::bit_cast<unsigned>(2100.f/16777216.f),"ordered Z16S upload did not reach the control");
    // Rewrite the source texture before submitting the retained midpoint. It
    // must still consume the texture version used by the two real endpoints.
    material_pixels.fill(0x8000e010);
    upload_motion_material();
    source_edits(0x55,7000); // change the same physical packed source after both endpoint seals
    encode([&](auto encoder){
        return a_pose->replay->record_to(*b_pose->replay,{1,2},encoder,*target) &&
            a_pose->replay->record_to(*b_pose->replay,{1,4},encoder,*quarter_target);
    });
    need(read_color(out)==reference,"production mixed native midpoint did not equal the independent raster");
    need(probe.read(target->views().depth,w,h)==reference_z,"mixed midpoint lost ordered float Z");
    need(quarter_reference!=reference && read_color(quarter_out)==quarter_reference,
        "second fraction of one prepared pair did not match its independent raster");
    need(probe.read(quarter_target->views().depth,w,h)==quarter_z,"second slot reused stale exact depth");
    need(read_color(original_a.color)==before && read_color(original_b.color)==after,"midpoint mutated the endpoint colors");
    wgpuTextureRelease(quarter_depth); wgpuTextureRelease(quarter_out);
    const auto [rebound,rebound_pose]=native_frame(first+11,36,true,78,true);
    need(!b_pose->replay->moves_to(*rebound_pose->replay),"sprite rebound despite its changed lifetime");
    wgpuTextureRelease(depth); wgpuTextureRelease(out);
    hw::scene_motion_capture(false);
    wgpuDevicePoll(g_device,true,nullptr);
    std::cout<<"Complete mixed-source motion: ordered CT24 RGB/nonzero Z16S seed, production marked sprite and authored Z foreground; "
        "exact held endpoint colors and independent midpoint raster across submits\n";
}

void owner_cell_motion_regression() {
    namespace g=::ps2::at1_geometry;
    namespace s=::at1::wgpu_scene;
    constexpr unsigned lw=64,lh=48,w=128,h=96,tbp=0x3000,cbp=0x2d00;
    constexpr unsigned bg=0x80603040,z_seed=900,z_sprite=3456;
    constexpr unsigned gate_rgb=0x80aa74d0;
    std::array<std::uint8_t,64> indices{};
    for (unsigned y=0;y<8;++y) for (unsigned x=0;x<8;++x) indices[y*8+x]=1+(x+2*y)%7;
    std::array<unsigned,256> palette{};
    for (unsigned i=1;i<8;++i) palette[i]=0x80203040u+i*0x000d0705u;
    hw::scene_reset(); hw::scene_extent(w,h,lw,lh,true);
    hw::scene_motion_capture(true);
    apron_upload(tbp,1,PSMT8,8,8,indices.data(),sizeof indices);
    apron_upload(cbp,1,PSMCT32,16,16,palette.data(),sizeof palette);
    auto gs=state(0,PSMCT24);
    gs.ctx[0].scissor=(std::uint64_t(lw-1)<<16u)|(std::uint64_t(lh-1)<<48u);
    gs.ctx[0].zbuf=0x0a000080u;
    gs.ctx[0].test=0x30000;
    auto sprite=gs;
    sprite.prim=0x156; // indexed point-sampled textured sprite, fixed UV, ABE
    sprite.ctx[0].tex0=tbp|(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(3ull<<26)|(3ull<<30)|
        (1ull<<34)|(1ull<<35)|(std::uint64_t(cbp)<<37)|(1ull<<61);
    sprite.ctx[0].alpha=0x8000000044ull;
    sprite.ctx[0].zbuf|=1ull<<32; // source owner: ALWAYS with ZMSK, never a depth transfer
    load_clut(sprite.ctx[0].tex0,0);
    flush_all(); submit();
    ApronDepthProbe probe;
    const auto layout=authored_scene::layout.load();
    const auto read_color=[&](WGPUTexture source) {
        const auto buf=make_buffer(w*h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=source;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=buf; to.layout.bytesPerRow=w*4;
        const WGPUExtent3D size{w,h,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
        std::vector<unsigned> out(w*h);
        need(read_replay_buffer(buf,out.size()*4,out.data()),"owner-cell RGB readback");
        wgpuBufferRelease(buf);
        return out;
    };
    struct Pose { int x,y; };
    const Pose left_pos{12,13},right_pos{27,8};
    constexpr unsigned other_bank=0x1180, prefix_left=0x80c07030, prefix_right=0x803070c0;
    enum class Reset { split, opaque_abe, translucent_abe, none };
    enum class Tail { delayed, own_color, own_z };
    const auto frame=[&](std::uint64_t token,Pose pos,unsigned bank,unsigned phase=0,Reset reset=Reset::split,
                         Tail tail=Tail::delayed) {
        auto source=gs,material=sprite;
        source.ctx[0].frame|=bank/32;
        material.ctx[0].frame=source.ctx[0].frame;
        auto clear=make_sprite({0,0,lw,lh},bg);
        clear[0].z=clear[1].z=z_seed;
        hw::scene_motion_audit(token);
        auto rgb_writer=source;
        rgb_writer.ctx[0].zbuf|=1ull<<32;
        if (reset==Reset::split) {
            auto z=source;
            z.ctx[0].frame|=0xffffffffull<<32;
            // No single draw can supply an eager complete seed. RGB and
            // exact Z16S are separate source ops; Z is shared across banks.
            queue_state(rgb_writer,clear,0); submit();
            queue_state(z,clear,0); submit();
        } else if (reset!=Reset::none) {
            // Viola's full rectangle: setup flags 0xaa08, modes 0x44100,
            // FBMSK=0, ALWAYS. ABE does not make its depth conditional.
            auto solid=source;
            solid.prim|=0x40u;
            solid.texa=1ull<<15;
            solid.ctx[0].tex0=1ull<<34;
            solid.ctx[0].alpha=0x8000000044ull;
            clear[0].a=clear[1].a=reset==Reset::opaque_abe ? 128 : 64;
            queue_state(solid,clear,0); submit();
        }
        if (reset==Reset::split || reset==Reset::opaque_abe) {
            // A source-specific static prefix flushes separately, so baking
            // the wrong bank or the later pose cannot pass the oracle.
            queue_state(rgb_writer,make_sprite({6,3,8,3},bank ? prefix_right : prefix_left),0);
            submit();
        }
        for (unsigned mirror=0;mirror<2;++mirror) {
            const float x=pos.x+mirror*12,y=pos.y+mirror*15;
            g::Draw draw;
            draw.header={unsigned(material.prim),material.ctx[0].tex0,1,g::world,2,unsigned(g::Family::qmap)};
            draw.vertices[0]={x,y,z_sprite,0x80808080,float((mirror ? 56 : 24)+phase),24};
            draw.vertices[1]={x+3,y+3,z_sprite,0x80808080,float((mirror ? 8 : 72)+phase),72};
            draw.motion_part=0x5100000000000080ull+mirror; draw.motion_lifetime=7;
            need(draw_native_geometry(material,draw),"owner-cell typed Qmap sprite");
        }
        flush_all(); submit();
        if (reset==Reset::split || reset==Reset::opaque_abe) {
            // A realistic long suffix across multiple ordered submissions.
            // Keep the same exact known patch RGB, but retain every action.
            const auto paint=make_sprite({6,3,8,3},bank ? prefix_right : prefix_left);
            for (unsigned i=0;i<600;++i) {
                queue_state(rgb_writer,paint,0);
                if ((i+1)%100==0) submit();
            }
        }
        // A masked later writer consults the integer depth snapshot, not
        // the float attachment. Distinguish 899 from the exact seed 900,
        // including under the sprite whose own 3456 must stay masked.
        auto masked=source;
        masked.ctx[0].test=0x50000;
        masked.ctx[0].frame|=0x0full<<32;
        for (unsigned y:{8u,23u}) for (unsigned i=0;i<2;++i) {
            auto gate=make_sprite({4.0+26*i,double(y),26,8},gate_rgb);
            gate[0].z=gate[1].z=z_seed-1+i;
            queue_state(masked,gate,0);
        }
        flush_all(); submit();
        const auto depth_view=hw::scene_attachment().depth;
        need(depth_view,"owner-cell depth view before scanout");
        auto depth=probe.read(depth_view,w,h);
        if (reset==Reset::split || reset==Reset::opaque_abe) {
            // The next live color bank advances this exact same physical
            // Z16S plane before the previous bank's delayed texture seal.
            auto next=source;
            next.ctx[0].frame^=other_bank/32;
            next.ctx[0].frame|=0xffffffffull<<32;
            auto foreign=clear;
            foreign[0].z=foreign[1].z=z_seed-1;
            queue_state(next,foreign,0); submit();
            const auto current=hw::scene_attachment();
            need(current.depth==depth_view,"delayed seal regression must actually share the physical Z attachment");
            need(probe.read(current.depth,w,h)[0]==std::bit_cast<unsigned>(float(z_seed-1)/16777216.f),
                 "foreign Z16S write did not reach the live owner before delayed seal");
            if (tail!=Tail::delayed) {
                // The old generation cannot claim the broken suffix merely
                // because its depth was already frozen before the switch.
                queue_state(tail==Tail::own_color ? rgb_writer : source,make_sprite({3,3,4,4},0x80102030),0);
                submit();
            }
        }
        const auto pic=hw::scene_picture({bank,1,PSMCT24,0,0,lw,lh,0,false,false,token,false,true,true},true,true);
        need(pic.width==w && pic.height==h,"owner-cell native viewport");
        const auto seal=hw::scene_seal_texture();
        const bool expect_motion=tail==Tail::delayed && (reset==Reset::split || reset==Reset::opaque_abe);
        need(bool(seal) && seal.motion_candidate==(expect_motion ? token : 0),"owner-cell candidate preflight");
        submit();
        auto motion=hw::take_scene_motion(token,layout);
        need(expect_motion ? motion && motion->replay : !motion,"owner-cell prefix missing or mixed with a previously sealed pose");
        if (motion) {
            need(motion->target->views().depth!=depth_view && probe.read(motion->target->views().depth,w,h)==depth,
                 "delayed seal leased next bank's 899 instead of its own exact 900");
        }
        auto rgb=read_color(seal.color);
        hw::scene_extent(w,h,lw,lh,true);
        return std::tuple{std::move(motion),std::move(rgb),std::move(depth)};
    };
    // Independent oracle in logical GS cells: 16:9 chart is x -> 8+3*x/4,
    // and the 2x target's sample centre in projected coordinates is (2x+1)/4.
    const auto expect=[&](const auto &rgb,const auto &depth,double x0,double y0,unsigned prefix) {
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            const double gx=(2.0*x+1.0-32.0)/3.0, gy=(2.0*y+1.0)/4.0;
            unsigned c=bg&0xffffffu,z=z_seed;
            if (gx>=6 && gx<14 && gy>=3 && gy<6) c=prefix&0xffffffu;
            for (unsigned mirror=0;mirror<2;++mirror) {
                const double u=gx-x0-mirror*12, v=gy-y0-mirror*15;
                if (u<0 || v<0 || u>=3 || v>=3) continue;
                const unsigned tx=mirror ? 3-unsigned(u) : 1+unsigned(u),ty=1+unsigned(v);
                c=palette[indices[8*ty+tx]]&0xffffffu;
            }
            if (gx>=4 && gx<56 && ((gy>=8 && gy<16) || (gy>=23 && gy<31))) {
                const unsigned test=z_seed-1+unsigned(gx>=30);
                if (test>=z) { c=(gate_rgb&0xfffff0u)|(c&15); z=test; }
            }
            if ((rgb[y*w+x]&0xffffffu)!=c || depth[y*w+x]!=std::bit_cast<unsigned>(float(z)/16777216.f)) {
                std::cerr<<"owner-cell at "<<x<<','<<y<<" pose "<<x0<<','<<y0<<" RGB/Z="<<std::hex
                         <<(rgb[y*w+x]&0xffffffu)<<'/'<<depth[y*w+x]<<" expected "<<c<<'/'
                         <<std::bit_cast<unsigned>(float(z)/16777216.f)<<std::dec<<'\n';
                throw std::runtime_error("owner-cell translated RGB or exact Z differs from independent source chart");
            }
        }
    };
    const auto [left,left_rgb,left_z]=frame(52501,left_pos,0);
    const auto [right,right_rgb,right_z]=frame(52502,right_pos,other_bank,0,Reset::opaque_abe);
    expect(left_rgb,left_z,left_pos.x,left_pos.y,prefix_left);
    expect(right_rgb,right_z,right_pos.x,right_pos.y,prefix_right);
    need(left->replay->moves_to(*right->replay),"proved pure translation refused (normal or mirrored Qmap)");
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension=WGPUTextureDimension_2D; td.size={w,h,1}; td.format=s::Painter::color_format;
    td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst|WGPUTextureUsage_StorageBinding;
    const auto out=wgpuDeviceCreateTexture(g_device,&td);
    td.format=s::Painter::depth_format;
    td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    const auto depth=wgpuDeviceCreateTexture(g_device,&td);
    const auto target=s::HeldSceneTarget::retain(left->target->layout(),UINT64_MAX,out,depth,0xffffff,left->target->views().x_scale);
    need(bool(target),"owner-cell replay target");
    for (const auto &[from,to]:{std::pair{left,right},std::pair{right,left}}) {
        const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        need(from->replay->record_to(*to->replay,{1,2},encoder,*target),"owner-cell midpoint encode");
        const auto cmd=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&cmd);
        wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(encoder);
        expect(read_color(out),probe.read(target->views().depth,w,h),19.5,10.5,from->picture==left->picture ? prefix_left : prefix_right);
    }
    const auto [rephased,phase_rgb,phase_z]=frame(52503,left_pos,0,16);
    need(!right->replay->moves_to(*rephased->replay),"changed UV phase was mistaken for a translation");
    frame(52504,right_pos,0,0,Reset::none); // previous pose is not a source prefix
    frame(52505,right_pos,0,0,Reset::translucent_abe); // exact Z reset does not erase stale RGB
    frame(52506,left_pos,0,0,Reset::split,Tail::own_color);
    frame(52507,right_pos,other_bank,0,Reset::opaque_abe,Tail::own_z);
    wgpuTextureRelease(depth); wgpuTextureRelease(out);
    hw::scene_motion_capture(false);
    std::cout<<"Owner-cell Qmap motion: delayed bank seals retain private Z16S, exact signed midpoints; own tail invalidates\n";
}

// Distinct source-authored positions with the exact field composition
// descriptor, so this witnesses the sampled gather path rather than just
// ordinary source batching. Compare the complete independent endpoint raster.
void ordered_field_motion_regression() {
    namespace s=::at1::wgpu_scene;
    namespace geometry=::ps2::at1_geometry;
    constexpr unsigned w=64,h=48,n=8,tbp=0x2200,idx=0x8b;
    constexpr std::uint64_t first=60801;
    hw::scene_reset(); hw::scene_extent(w,h,w,h);
    std::array<std::uint32_t,4> indices{};
    indices.fill(idx<<24);
    apron_upload(tbp,1,PSMCT32,2,2,indices.data(),sizeof indices);
    flush_all(); submit();
    std::array<std::uint32_t,kClutEntries> palette{};
    palette[idx]=0x808e471fu;
    wgpuQueueWriteBuffer(g_queue,g_clut,std::uint64_t(g_clut_slot)*sizeof(palette),palette.data(),sizeof(palette));
    hw::source_memory_written();
    hw::scene_motion_capture(true);
    const auto layout=authored_scene::layout.load();
    const auto frame=[&](std::uint64_t token,unsigned left,bool mark) {
        hw::scene_motion_audit(token);
        auto ground=state(0,PSMCT24);
        ground.ctx[0].scissor=(std::uint64_t(w-1)<<16)|(std::uint64_t(h-1)<<48);
        ground.ctx[0].zbuf=0x0a000080u;
        ground.ctx[0].test=0x30000;
        auto bg=make_sprite({0,0,w,h},0x80603040u);
        bg[0].z=bg[1].z=900;
        auto back=ground;
        back.ctx[0].frame|=0x8cu;
        queue_state(back,bg,0); submit();
        queue_state(ground,bg,0); submit();
        auto field=ground;
        field.prim=0x173u;
        field.texa=1u<<15;
        field.fogcol=0x005f9182u;
        auto &c=field.ctx[0];
        c.tex0=tbp | (1ull<<14) | (std::uint64_t(PSMT8H)<<20) | (1ull<<26) | (1ull<<30) | (1ull<<34);
        c.tex1=1u<<5;
        c.alpha=0x44u | (128ull<<32);
        c.test=0x50000u | (1u<<12) | (64u<<4) | (5u<<1) | 1u;
        for (unsigned i=0;i<n;++i) {
            c.clamp=i&1 ? 6 : 5;
            geometry::Draw draw{};
            draw.header={unsigned(field.prim),c.tex0,1,geometry::world,3,unsigned(geometry::Family::floor)};
            if (mark) {
                draw.motion_part=(0x46ull<<56)+i+1;
                draw.motion_lifetime=77;
            }
            const unsigned rgba=(i&1 ? 0x98784e80u : 0x3f408080u);
            const float x=float(left+i%2);
            for (unsigned j=0;j<3;++j)
                draw.vertices[j]={x+(j==1 ? 16.f : 0.f),8.f+(j==2 ? 16.f : 0.f),960u+i+(j==1 ? 16u : 0u),
                    rgba,0.25f,0.25f,1.f,255};
            need(draw_native_geometry(field,draw),"field triangle intake");
        }
        flush_all(); submit();
        const auto depth_view=hw::scene_attachment().depth;
        hw::scene_motion_audit(token);
        hw::scene_picture({0,1,PSMCT24,0,0,w,h,0,false,false,token,false,true,true},true,true);
        auto target=hw::scene_seal_texture();
        need(bool(target),"field source target");
        submit();
        auto pose=hw::take_scene_motion(token,layout);
        hw::scene_extent(w,h,w,h);
        return std::tuple{std::move(target),std::move(pose),depth_view};
    };
    const auto [left,left_pose,left_depth]=frame(first,8,true);
    const auto [right,right_pose,right_depth]=frame(first+1,28,true);
    need(left_pose && right_pose && left_pose->replay && right_pose->replay &&
         left_pose->replay->moves_to(*right_pose->replay),"authored field motion pair lost");
    const auto [reference,ref_pose,ref_depth]=frame(first+2,18,false);
    ApronDepthProbe depth_probe;
    const auto reference_z=depth_probe.read(ref_depth,w,h);
    const auto make_target=[](WGPUTextureFormat format,WGPUTextureUsage usage) {
        auto d=WGPU_TEXTURE_DESCRIPTOR_INIT; d.dimension=WGPUTextureDimension_2D;d.size={w,h,1};
        d.format=format; d.usage=usage;return wgpuDeviceCreateTexture(g_device,&d);
    };
    const auto out=make_target(s::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|
        WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst|WGPUTextureUsage_StorageBinding);
    const auto z=make_target(s::Painter::depth_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|
        WGPUTextureUsage_CopyDst);
    auto target=s::HeldSceneTarget::retain(left_pose->target->layout(),UINT64_MAX-2,out,z,0xffffff);
    need(bool(target),"independent field motion output");
    const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    const auto passes=render_passes;
    need(left_pose->replay->record_to(*right_pose->replay,{1,2},enc,*target),"ordered field motion recording");
    need(render_passes-passes<n,"sampled field fell back to a pass per triangle");
    const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&cmd);
    wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(enc);
    const auto read_color=[&](WGPUTexture t) {
        const auto buf=make_buffer(w*h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const auto capture=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=t;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buf;to.layout.bytesPerRow=w*4;
        const WGPUExtent3D size{w,h,1};
        wgpuCommandEncoderCopyTextureToBuffer(capture,&from,&to,&size);
        const auto commands=wgpuCommandEncoderFinish(capture,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(capture);
        std::array<unsigned,w*h> words{};
        need(read_replay_buffer(buf,sizeof words,words.data()),"field motion readback");
        wgpuBufferRelease(buf);return words;
    };
    const auto midpoint=read_color(out);
    need(midpoint==read_color(reference.color) && midpoint!=read_color(left.color) &&
         midpoint!=read_color(right.color),"sampled ordered field pixels disagree with independent renderer");
    need(depth_probe.read(target->views().depth,w,h)==reference_z,"sampled ordered field depth mismatch");
    wgpuTextureRelease(z);wgpuTextureRelease(out);
    hw::scene_motion_capture(false);
    std::cout<<"Sampled ordered CT24 field: exact independent RGBA and depth with fewer passes than serial.\n";
}

void world_qmap_motion_regression(float x_scale, std::uint64_t first, bool affine=false) {
    using namespace scene_source;
    namespace scene=::at1::wgpu_scene;
    constexpr unsigned w=128,h=80,tbp=0x2200;

    const auto source=[affine](double t) {
        Qmap q{};
        q.version=qmap_version;q.kind=qmap_quad;
        q.anchor={-8.375f,1.125f,42.f,1.f};
        const float slope=affine ? 2.f : 1.f;
        q.local={Vector{-11,-8,0,1},Vector{11,-8,slope,1},Vector{-11,8,0,1},Vector{11,8,slope,1}};
        q.billboard={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0}};
        auto &c=q.camera;
        c.identity=c.generation=1;c.sample=t==0 ? 1 : 2;
        // Independent one-axis solution of the shortest-path quaternion
        // interpolation, not scene_camera::evaluate or the GPU formula.
        const auto yaw=2*std::atan2(t*std::sin(-0.19),1-t+t*std::cos(-0.19));
        const auto x=float(std::cos(yaw)), z=float(std::sin(yaw));
        c.axes={Vector{x,0,-z,0},Vector{0,1,0,0},Vector{z,0,x,0}};
        c.eye={float(t*9.5),float(t*3.125),float(t*7.25),1};
        c.bias_zoom={0,0,affine ? float(1+t/4) : 1.f,0};
        c.view={Vector{x,0,z,0},Vector{0,1,0,0},Vector{-z,0,x,0},
                Vector{-x*c.eye[0]+z*c.eye[2],-c.eye[1],-z*c.eye[0]-x*c.eye[2],1}};
        c.projection={Vector{112,0,0,0},Vector{0,98,0,0},Vector{2048,2048,1300,1},Vector{0,0,-2048,0}};
        if (affine) {
            // Retail field context +144: camera-space XY plus GS center,
            // and reversed Z (4096 - zoom*cameraZ), divided by W=1024.
            const auto z=c.bias_zoom[2]*1024;
            c.projection={Vector{z,0,0,0},Vector{0,z,0,0},Vector{0,0,-z,0},Vector{2097152,2097152,4194304,1024}};
        }
        return q;
    };
    if (affine) {
        auto a=source(0), b=source(1);
        const auto envelope=scene_camera::qmap_envelope(a,b);
        need(envelope && !envelope->flat_depth,"retail affine sweep did not certify sloped Z");
        auto foreign=b;
        foreign.camera.projection[3][3]=a.camera.projection[3][3]=512;
        need(!scene_camera::qmap_envelope(a,foreign),"different projection W admitted");
        a=source(0);
        a.anchor[2]=b.anchor[2]=-1000;
        b.camera.axes=a.camera.axes;
        b.camera.view=a.camera.view;
        b.camera.eye={0,0,8000,1}; b.camera.view[3][2]=-8000;
        const auto zoom=[](Qmap &m,float factor) {
            m.camera.bias_zoom[2]=factor;
            m.camera.projection[0][0]=m.camera.projection[1][1]=1024*factor;
            m.camera.projection[2][2]=-1024*factor;
        };
        zoom(a,9000); zoom(b,1000);
        // Both endpoints have representable Z ~9M. The authored camera
        // translation and zoom yield Z ~25M at alpha=.5: do not wrap it.
        need(scene_camera::qmap_envelope(a,a) && scene_camera::qmap_envelope(b,b) &&
             !scene_camera::qmap_envelope(a,b),"affine Z must be bounded over the whole sweep");
    }
    hw::scene_reset(); hw::scene_extent(w,h,w,h,true,x_scale);
    const std::array<unsigned,4> texels{0x80487c1fu,0x80675492u,0x80309f52u,0x80f04b82u};
    apron_upload(tbp,1,PSMCT32,2,2,texels.data(),sizeof texels);
    flush_all(); submit();
    hw::scene_motion_capture(true);
    const auto layout=authored_scene::layout.load();
    const auto frame=[&](std::uint64_t token,const Qmap &q,bool claimed) {
        hw::scene_motion_audit(token);
        auto ground=state(0,PSMCT24);
        ground.ctx[0].frame=2ull<<16|std::uint64_t(PSMCT24)<<24;
        ground.ctx[0].scissor=(std::uint64_t(w-1)<<16)|(std::uint64_t(h-1)<<48);
        ground.ctx[0].zbuf=0x0a000080u;
        ground.ctx[0].test=0x30000;
        auto bg=make_sprite({0,0,w,h},0x80603040u);
        bg[0].z=bg[1].z=900;
        auto back=ground; back.ctx[0].frame|=0x8cu;
        queue_state(back,bg,0); submit();
        queue_state(ground,bg,0); submit();
        auto field=ground;
        field.prim=0x174u;
        field.fogcol=0x005f9182u;
        auto &c=field.ctx[0];
        c.xyoffset=(std::uint64_t(2048-h/2)<<36)|(std::uint64_t(2048-w/2)<<4);
        c.tex0=tbp|(1ull<<14)|(1ull<<26)|(1ull<<30)|(1ull<<34);
        c.tex1=1u<<5;
        c.alpha=0x44u|(128ull<<32);
        c.test=0x50000u;
        std::array<Reg128,4> corners;
        atlas_dma::Proof proof{};
        need(field_camera::qmap_corners(q,corners,&proof.quad.chart),"original Qmap projector");
        Vertex v[4]{};
        for (unsigned i=0;i!=4;++i) {
            const auto &p=corners[i];
            v[i].x=p.w[0]; v[i].y=p.w[1]; v[i].z=std::max(0,std::int32_t(p.w[2]));
            v[i].u=4+(i%2)*23; v[i].v=5+(i/2)*23;
            v[i].r=118; v[i].g=111; v[i].b=126; v[i].a=87; v[i].f=231;
            proof.quad.vertices[i]={std::uint16_t(v[i].x),std::uint16_t(v[i].y),
                std::uint16_t(v[i].u),std::uint16_t(v[i].v),v[i].z|(std::uint32_t(v[i].f)<<24)};
        }
        // Whole-quad production admission, with a stock control which
        // deliberately does not transfer ownership.
        proof.source=q;
        proof.quad.flags=atlas_dma::TypedQuad::present|atlas_dma::TypedQuad::source_chart;
        proof.motion={atlas_dma::quad_namespace|atlas_dma::quad_bit|1,
            (atlas_dma::epoch.load()<<32)|1};
        if (claimed) need(replace_native_qmap_quad(field,v,nullptr,proof),"native Qmap quad owner refused");
        else for (unsigned i=0;i<2;++i) draw(field,v+i,3);
        flush_all(); submit();
        // The intermediate must still obey this later, nearer writer.
        auto near=ground;
        near.ctx[0].test=0x50000u;
        auto blocker=make_sprite({63,27,9,29},0x809c2859u);
        blocker[0].z=blocker[1].z=affine ? 4060 : 1411;
        queue_state(near,blocker,0);
        flush_all(); submit();
        hw::scene_motion_audit(token);
        const auto depth_view=hw::scene_attachment().depth;
        const auto picture=hw::scene_picture({0,2,PSMCT24,0,0,w,h,0,false,false,token,false,true,true},true,true);
        if (picture.width!=w || picture.height!=h) {
            std::cerr<<"Qmap picture "<<token<<" "<<picture.reason<<" "<<picture.width<<'x'<<picture.height<<" detail";
            for (auto d:picture.detail) std::cerr<<' '<<std::hex<<d;
            std::cerr<<std::dec<<'\n';
        }
        auto target=hw::scene_seal_texture();
        need(bool(target) && depth_view,"Qmap source seal");
        ApronDepthProbe probe;
        submit();
        auto pose=hw::take_scene_motion(token,layout);
        const auto depth=probe.read(depth_view,w,h);
        hw::scene_extent(w,h,w,h,true,x_scale);
        return std::tuple{std::move(target),std::move(pose),depth};
    };
    const auto read_color=[&](WGPUTexture t) {
        const auto buf=make_buffer(w*h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=t;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buf;to.layout.bytesPerRow=w*4;
        const WGPUExtent3D size{w,h,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        const auto cmds=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&cmds);
        wgpuCommandBufferRelease(cmds);wgpuCommandEncoderRelease(encoder);
        std::array<unsigned,w*h> words{};
        need(read_replay_buffer(buf,sizeof words,words.data()),"Qmap color readback");
        wgpuBufferRelease(buf);return words;
    };
    // Perspective uses one mesh at all aspects; affine uses a different
    // local slope. Neither the camera nor the viewport is a geometry key.
    const auto expected_writes=world_mesh_writes+unsigned(x_scale==1.f || affine);
    const auto [left,left_pose,left_z]=frame(first,source(0),true);
    need(world_mesh_writes==expected_writes,"Qmap mesh identity includes display state or omits local geometry");
    const auto [right,right_pose,right_z]=frame(first+1,source(1),true);
    need(world_mesh_writes==expected_writes,"camera motion uploaded unchanged Qmap geometry");
    need(left_pose && right_pose && left_pose->replay && right_pose->replay &&
        left_pose->replay->moves_to(*right_pose->replay),"no sampled pre-projection Qmap pair");
    const auto rgba_a=read_color(left.color),rgba_b=read_color(right.color);
    need(rgba_a!=rgba_b && left_z!=right_z,"Qmap source images were stationary");
    const auto make=[](WGPUTextureFormat fmt,WGPUTextureUsage usage) {
        auto d=WGPU_TEXTURE_DESCRIPTOR_INIT;d.dimension=WGPUTextureDimension_2D;d.size={w,h,1};
        d.format=fmt;d.usage=usage;return wgpuDeviceCreateTexture(g_device,&d);
    };
    const auto out=make(scene::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|
        WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst|WGPUTextureUsage_StorageBinding);
    const auto z=make(scene::Painter::depth_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|
        WGPUTextureUsage_CopyDst);
    const auto target=scene::HeldSceneTarget::retain(left_pose->target->layout(),UINT64_MAX-2,out,z,0xffffff,x_scale);
    need(bool(target),"world Qmap motion output");
    ApronDepthProbe probe;
    unsigned n=0;
    for (const auto sample:{::at1::scene_motion::Sample{1,4},{1,2},{3,4},{23,61}}) {
        const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        need(left_pose->replay->record_to(*right_pose->replay,sample,enc,*target),"GPU Qmap camera sample");
        const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&cmd);wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);
        const auto rgba=read_color(out);
        const auto depth=probe.read(target->views().depth,w,h);
        const auto [reference,unused,expected_z]=frame(first+2+n++,source(sample.alpha()),false);
        need(rgba==read_color(reference.color) && depth==expected_z,"Qmap GPU sample differs from independent source camera/raster");
        need(rgba!=rgba_a && rgba!=rgba_b,"Qmap sample repeated a source image");
    }
    const auto [control_a,unused_a,control_z_a]=frame(first+6,source(0),false);
    const auto [control_b,unused_b,control_z_b]=frame(first+7,source(1),false);
    need(read_color(control_a.color)==rgba_a && read_color(control_b.color)==rgba_b &&
        control_z_a==left_z && control_z_b==right_z,"native Qmap changed an original endpoint");
    need(world_mesh_writes==expected_writes,"intermediate poses uploaded unchanged Qmap geometry");
    wgpuTextureRelease(z);wgpuTextureRelease(out);
    hw::scene_motion_capture(false);
    std::cout<<"Qmap local strip: exact source controls and four intermediate poses (RGBA and depth), projection "
             <<x_scale<<(affine ? " affine W=1024\n" : " perspective W=Z\n");
}

void actor_cel_motion_regression(bool ordinary) {
    namespace g=::ps2::at1_geometry;
    namespace s=::at1::wgpu_scene;
    namespace a=::ps2::at1_scene_capture::actor_motion;
    constexpr unsigned w=64,h=48,tbp=0x3000,cbp=0x2d00;
    constexpr unsigned bg=0x80362412,left_ink=0x802080d0,right_ink=0x80e06010,front=0x80784a12;
    constexpr std::uint64_t part=a::actor_namespace,life=41;
    hw::scene_reset(); hw::scene_extent(w,h,w,h);
    hw::scene_motion_capture(true);
    const auto layout=authored_scene::layout.load();
    const auto fpsm=ordinary ? PSMCT24 : PSMCT32;
    auto gs=state(0,fpsm);
    gs.ctx[0].zbuf=ordinary ? 0x0a000080u : 0x80u;
    gs.ctx[0].test=0x30000;
    auto material=gs;
    material.prim=0x156;
    material.ctx[0].tex0=tbp|(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(3ull<<26)|(3ull<<30)|
        (1ull<<34)|(1ull<<35)|(std::uint64_t(cbp)<<37)|(1ull<<61);
    material.ctx[0].alpha=0x8000000044ull;
    material.ctx[0].test=0x5000du; // GEQUAL Z and positive alpha
    // Same inherited base-level bilinear, CT24/Z16S and test as the
    // stock PRIM=0x156 in ordinary field traces. Cell bytes are test art.
    if (ordinary) {
        material.ctx[0].tex1=0x60;
        material.ctx[0].test=0x5140b;
        material.texa=0x8000008080ull;
    }
    std::array<unsigned,256> palette{};
    palette[1]=left_ink;palette[2]=right_ink;
    apron_upload(cbp,1,PSMCT32,16,16,palette.data(),sizeof palette);
    load_clut(material.ctx[0].tex0,0);
    const auto upload_cel=[&](unsigned ink) {
        std::array<std::uint8_t,64> indices{};
        for (unsigned y=0;y<8;++y) for (unsigned x=0;x<8;++x)
            if (ink==1 ? x!=2 : y!=2) indices[y*8+x]=std::uint8_t(ink);
        apron_upload(tbp,1,PSMT8,8,8,indices.data(),indices.size());
        flush_all();submit();
    };
    const auto read_color=[&](WGPUTexture texture) {
        const auto buf=make_buffer(w*h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=texture;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buf;to.layout.bytesPerRow=w*4;
        const WGPUExtent3D extent{w,h,1};
        wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&extent);
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
        std::vector<unsigned> pixels(w*h);
        need(read_replay_buffer(buf,pixels.size()*4,pixels.data()),"actor cel color readback");
        wgpuBufferRelease(buf);
        return pixels;
    };
    const auto frame=[&](std::uint64_t token,float x,unsigned ink,std::uint64_t name,std::uint64_t lifetime,float span=6,unsigned uv=8) {
        if (ordinary) hw::scene_motion_audit(token);
        upload_cel(ink);
        queue_state(gs,make_sprite({0,0,w,h},bg),0);submit();
        // A nearer stationary object wins depth at one of the midpoint samples.
        auto occluder=make_sprite({21,14,1,2},front);
        occluder[0].z=occluder[1].z=1000;
        queue_state(gs,occluder,0);submit();
        // Original projected writer's PACKED register order and ignored-bit
        // source stamp. Decode via the same owner as the complete GIF tag.
        std::array<std::uint32_t,28> packet{};
        const auto put=[&](unsigned at,std::uint64_t word) { std::memcpy(packet.data()+at,&word,sizeof word); };
        put(0,a::sprite_tag);put(2,a::sprite_regs);put(4,material.ctx[0].tex0);
        packet[8]=128|(a::magic<<8);packet[9]=128|(0x800000u<<8);
        packet[10]=128|(0x3fu<<8)|(unsigned((name^part)>>2)&0x3ffu)<<16;
        packet[11]=128|(unsigned(lifetime ? lifetime : life)<<8);
        packet[12]=uv;packet[13]=8;packet[16]=unsigned(x*16);packet[17]=12*16;packet[18]=900;
        packet[20]=uv+64;packet[21]=72|(a::guard<<14);packet[24]=unsigned((x+span)*16);packet[25]=18*16;packet[26]=900;
        g::Draw draw{};
        need(a::decode({reinterpret_cast<const std::uint8_t *>(packet.data()),sizeof packet},draw),"ordinary PACKED actor stamp");
        if (!name) draw.motion_part=draw.motion_lifetime=0; // independent original draw control
        need(draw_native_geometry(material,draw),"native indexed actor cel");
        flush_all();submit();
        hw::scene_picture({0,1,fpsm,0,0,w,h,0,false,false,token,false,true,true},true,true);
        const auto seal=hw::scene_seal_texture();
        need(bool(seal),"actor native color seal");submit();
        auto motion=hw::take_scene_motion(token,layout);
        need(bool(motion)==bool(name) && (!motion || motion->replay),"actor motion endpoint retention");
        auto pixels=read_color(seal.color);
        hw::scene_extent(w,h,w,h);
        return std::pair{std::move(motion),std::move(pixels)};
    };
    const auto [left,left_rgb]=frame(52601,18.25f,1,part,life);
    const auto [right,right_rgb]=frame(52602,22.25f,2,part,life);
    need(left->replay->moves_to(*right->replay),"same actor cannot move through a decoded cel replacement");
    const auto [cut,cut_rgb]=frame(52603,18.25f,1,part,life+1);
    need(!right->replay->moves_to(*cut->replay),"recycled actor lifetime admitted");
    const auto [other,other_rgb]=frame(52604,22.25f,2,part+4,life+1);
    need(!cut->replay->moves_to(*other->replay),"different actor part admitted");
    const auto [resized,resized_rgb]=frame(52605,18.25f,1,part+4,life+1,5);
    need(!other->replay->moves_to(*resized->replay),"different local geometry admitted as translation");
    const auto [jump,jump_rgb]=frame(52606,40.25f,2,part+4,life+1,5);
    need(!resized->replay->moves_to(*jump->replay),"camera jump admitted by a reused actor tag");
    const auto [changed_uv,uv_rgb]=frame(52607,38.25f,1,part+4,life+1,5,24);
    need(!jump->replay->moves_to(*changed_uv->replay),"changed UV origin admitted across the atlas seam");
    const auto [unmarked,reference]=frame(52608,20.25f,1,0,0);
    const auto pixel=[](const auto &rgb,unsigned x,unsigned y){return rgb[y*w+x]&0xffffffu;};
    need(pixel(left_rgb,18,13)==(left_ink&0xffffffu) && pixel(right_rgb,22,13)==(right_ink&0xffffffu),
         "actor original endpoints lack distinct cel colors");
    need(pixel(reference,18,13)==(bg&0xffffffu) && pixel(left_rgb,25,13)==(bg&0xffffffu) &&
         pixel(reference,25,13)==(left_ink&0xffffffu),"actor control lacks vacated and newly covered pixels");
    need(pixel(reference,20,13)==(left_ink&0xffffffu) &&
         pixel(reference,23,13)!=(left_ink&0xffffffu) && (ordinary || pixel(reference,23,13)==(bg&0xffffffu)),
         "actor control lacks an alpha stripe"); // bilinear taps can partially fill the stripe under FB_ONLY
    need(pixel(reference,21,14)==(front&0xffffffu),"actor control lacks a nearer occluder");
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension=WGPUTextureDimension_2D;td.size={w,h,1};td.format=s::Painter::color_format;
    td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst|WGPUTextureUsage_StorageBinding;
    const auto out=wgpuDeviceCreateTexture(g_device,&td);
    td.format=s::Painter::depth_format;
    td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    const auto depth=wgpuDeviceCreateTexture(g_device,&td);
    const auto target=s::HeldSceneTarget::retain(left->target->layout(),UINT64_MAX,out,depth,0xffffff,left->target->views().x_scale);
    need(bool(target),"actor midpoint target");
    upload_cel(0); // live VRAM must not supply either retained image
    const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    need(left->replay->record_to(*right->replay,{1,2},enc,*target),"actor-only midpoint encode");
    const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
    need(read_color(out)==reference,"midpoint does not match independently drawn left cel at the new origin");
    wgpuTextureRelease(depth);wgpuTextureRelease(out);
    hw::scene_motion_capture(false);
    std::cout<<(ordinary ? "Ordinary bilinear field" : "Point atlas")
        <<" actor cel motion: immutable cels, vacated coverage, nearer occluder, registry/part/span/UV refusal\n";
}

int field_regression(std::string_view test) {
    build_tables(); need(init(Mode::primary)&&g_scale==1,"offscreen GPU");
    need(wgpuGetVersion()==0x1d000101,"pinned WGPU");
    need(g_pc_scene,"production headless scene pipelines");
    if (test=="depth-layers") { triangle_depth_layers(); projected_field_strips(); static_material_at_native_edge(); return 0; }
    if (test=="alpha-edge") { triangle_alpha_edge(); return 0; }
    if (test=="center-clip") { center_clip_regression(); wide_clear_scanout(); retained_bank_writes(); depth_reseed_keeps_rgb(); return 0; }
    if (test=="target-pressure") { retained_target_pressure(); return 0; }
    if (test=="complete-motion") { complete_motion_regression(); return 0; }
    if (test=="ordered-field-motion") { ordered_field_motion_regression(); return 0; }
    if (test=="world-qmap-motion") {
        world_qmap_motion_regression(1.f,69801);       // 4:3
        world_qmap_motion_regression(5.f/6,69809);     // 16:10
        world_qmap_motion_regression(3.f/4,69817);     // 16:9
        world_qmap_motion_regression(3.f/4,69825,true); // retail affine 16:9
        return 0;
    }
    if (test=="owner-cell-motion") { owner_cell_motion_regression(); return 0; }
    if (test=="actor-cel-motion" || test=="ordinary-actor-cel-motion") { actor_cel_motion_regression(test=="ordinary-actor-cel-motion"); return 0; }
#ifdef AT1_NATIVE_MODEL_SHADOW
    if (test=="authored-suffix") {
        need(hw::model_motion_enabled(),"authored-suffix requires model motion");
        author_suffix_regression();
        return 0;
    }
#endif
    throw std::runtime_error("unknown native field regression");
}
}
}

int main(int argc,char **argv) try {
    return ps2::gs::gpu::field_regression(argc==2 ? std::string_view(argv[1]) : "depth-layers");
}
catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
