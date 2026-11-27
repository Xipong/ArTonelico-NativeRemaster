// Actual GPU command owner and WGPU recorder; synthetic source bytes, retained D007 strip geometry.
#define main ct16_fixture_main
#include "native_ct16_consumer_wgpu.cpp"
#undef main
#include <string_view>
#ifdef AT1_NATIVE_MODEL_SHADOW
#include "../upstream/runtime/runtime/src/gs/gpu/model_picture_evidence.hpp"
#endif

namespace {
unsigned apron_copies{}, apron_draws{};
bool refuse_depth_pipeline{};
unsigned refused_depth_pipelines{};
std::uint64_t apron_copy_pixels{};
thread_local bool count_recording_allocations{};
thread_local std::size_t byte_allocations{};
thread_local std::size_t tape_allocations{}, tape_bytes{};
}
extern "C" void *__real__Znwm(std::size_t);
extern "C" void *__wrap__Znwm(std::size_t bytes) {
    if (count_recording_allocations) {
        if (bytes==1) ++byte_allocations;
        if (bytes>=4096) { ++tape_allocations; tape_bytes+=bytes; }
    }
    return __real__Znwm(bytes);
}
extern "C" void __real_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder,
    const WGPUTexelCopyTextureInfo *,const WGPUTexelCopyTextureInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder encoder,
    const WGPUTexelCopyTextureInfo *from,const WGPUTexelCopyTextureInfo *to,const WGPUExtent3D *size) {
    ++apron_copies;
    apron_copy_pixels+=std::uint64_t(size->width)*size->height*size->depthOrArrayLayers;
    __real_wgpuCommandEncoderCopyTextureToTexture(encoder,from,to,size);
}
extern "C" void __real_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder,std::uint32_t,std::uint32_t,
    std::uint32_t,std::uint32_t);
extern "C" void __wrap_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder encoder,std::uint32_t vertices,
    std::uint32_t instances,std::uint32_t first,std::uint32_t instance) {
    ++apron_draws;
    __real_wgpuRenderPassEncoderDraw(encoder,vertices,instances,first,instance);
}

extern "C" WGPURenderPipeline __real_wgpuDeviceCreateRenderPipeline(WGPUDevice,const WGPURenderPipelineDescriptor *);
extern "C" WGPURenderPipeline __wrap_wgpuDeviceCreateRenderPipeline(WGPUDevice device,
        const WGPURenderPipelineDescriptor *desc) {
    if (refuse_depth_pipeline && desc && desc->fragment && desc->fragment->targetCount==1 &&
        !desc->fragment->targets[0].writeMask) {
        ++refused_depth_pipelines;
        return nullptr;
    }
    return __real_wgpuDeviceCreateRenderPipeline(device,desc);
}

namespace ps2::gs::gpu {
namespace {
constexpr unsigned texbp=0x1000, palbp=0x2c50, bg_rgb=0x603040, front_rgb=0x2797d7, tail_rgb=0x7d3282;
constexpr unsigned early_high=0xbe755028, early_low=0x207bbcda;
constexpr atlas_dma::SideQuad original{{{{37825,30919,1984,4080,0}, {39905,30919,2103,3056,0},
    {37825,36423,1981,4080,2752}, {39905,36423,2101,3056,2752}}},0x20058a0621b11000ull,176,0};
static_assert(original.rgba==0x80808080u);
static_assert(hw::SceneSideQuad{}.rgba==0x80808080u);

State apron_state(unsigned bank) {
    State s{};
    s.prim=6; s.prmodecont=s.colclamp=1; s.texa=0x8000008080ull;
    auto &c=s.ctx[0];
    c.xyoffset=0x720000006c00ull; c.scissor=0x1bf0000027f0000ull;
    c.frame=0x10a0000u|bank; c.zbuf=0xa000118u;
    // An unrelated live TEX0 must not override the transported exact row.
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
unsigned apron_blend(unsigned dst,unsigned rgba,unsigned fog=255,unsigned fog_color=0) {
    unsigned out=0;
    for(unsigned c=0;c<3;++c) {
        const int old=(dst>>(c*8))&255;
        const int src=(int(fog)*int((rgba>>(c*8))&255)+(255-int(fog))*int((fog_color>>(c*8))&255))>>8;
        out |= unsigned(std::clamp(old+(((src-old)*int(rgba>>24))>>7),0,255))<<(c*8);
    }
    return out;
}
unsigned apron_modulate(unsigned texture,unsigned vertex) {
    // Independent GS MODULATE oracle, including texture alpha and channel
    // saturation before fog, alpha test and source-over blending.
    unsigned result=0;
    for(unsigned channel=0;channel<4;++channel) {
        const auto t=(texture>>(8*channel))&255u, v=(vertex>>(8*channel))&255u;
        result|=std::min(255u,(t*v)>>7)<<(8*channel);
    }
    return result;
}

// Test-only read of every native depth sample. Production depth attachments
// need no CopySrc usage or readback to batch the original ordered draws.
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

void apron_group_regression() {
    enum Case {Dense,Holes,Overlap,OverlapBoundary,BothSides,PaletteBoundary,DrawBoundary,Reverse,OddExtent};
    const auto palette=apron_palette(early_high,early_low), late=apron_palette(0x8040d010u,0x205044d0u);
    const auto alternate=apron_palette(0x8070c040u,0x208030c0u);
    std::vector<std::uint8_t> indices(256*256);
    for(unsigned i=0;i<indices.size();++i)indices[i]=i%256>=227?141:27;
    ApronDepthProbe depth_probe;
    struct Result {
        std::vector<unsigned> color,depth;
        unsigned passes,copies,draws;
        std::uint64_t pixels;
    };
    for(const auto test:{Dense,Holes,Overlap,OverlapBoundary,BothSides,PaletteBoundary,DrawBoundary,Reverse,OddExtent}) {
        const unsigned w=test==OddExtent?1281:3200,h=test==OddExtent?721:1800;
        const unsigned pitch=(w*4+255)&~255u;
        std::array<atlas_dma::SideQuad,16> quads;
        for(unsigned i=0;i<quads.size();++i) {
            const auto at=test==Overlap || (test==OverlapBoundary && i==8)?0:i;
            const int x=test==BothSides && !(i&1) ? -92 : 652+40*(at&1);
            const unsigned y=56*(at/2), width=test==Holes?32:40, height=test==Holes?48:56;
            auto &q=quads[i];q=original;
            if(i&1)q.tex0=(q.tex0&~(0x3fffull<<37))|(std::uint64_t(palbp+32)<<37);
            q.rgba=i%3==0?0x40d040b0u:i%3==1?0x80808080u:0x20b0d060u;
            q.fog=i%2?255:120;q.fog_color=0x395e21;
            for(unsigned v=0;v<4;++v) {
                q.strip[v].x16=27648+16*(x+int((v&1)*width));
                q.strip[v].y16=29184+16*(y+((v>>1)*height));
                q.strip[v].z=i%2?2000:1000;
            }
        }
        if(test==Reverse)std::reverse(quads.begin(),quads.end());
        const auto render=[&](bool batched, std::uint64_t tex1=0x60) {
            hw::scene_reset();hw::scene_extent(w,h,640,448,true);
            auto live=apron_state(0);
            live.ctx[0].tex1=tex1;
            apron_upload(texbp,4,PSMT8H,256,256,indices.data(),indices.size());
            apron_upload(palbp,1,PSMCT32,16,16,palette.data(),sizeof palette);
            apron_upload(palbp+32,1,PSMCT32,16,16,alternate.data(),sizeof alternate);
            flush_all();submit();
            const auto passes=render_passes,copies=apron_copies,draws=apron_draws;
            const auto pixels=apron_copy_pixels;
            apron_solid(live,0,0,640,448,0,bg_rgb,true);
            apron_solid(live,665,70,42,100,3000,front_rgb);
            const auto section=[&](unsigned first,unsigned count) {
                if(batched) {
                    byte_allocations=0;
                    count_recording_allocations=true;
                    draw_qmap_apron(live,std::span(quads).subspan(first,count));
                    count_recording_allocations=false;
                    need(byte_allocations==0,"fixed Qmap draw allocated per-quad shape counts");
                } else for(unsigned i=first;i<first+count;++i)draw_qmap_apron(live,{&quads[i],1});
            };
            if(test==PaletteBoundary || test==DrawBoundary) {
                section(0,8);
                if(test==PaletteBoundary)apron_upload(palbp,1,PSMCT32,16,16,late.data(),sizeof late);
                else apron_solid(live,640,0,100,448,2500,front_rgb);
                section(8,8);
            } else section(0,16);
            // Probe both branches of A>=64/FB_ONLY with a later depth reader.
            apron_solid(live,640,0,100,448,1500,tail_rgb);
            flush_all();
            const auto attachment=hw::scene_attachment();need(attachment.depth,"native group depth owner");
            const auto picture=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,43309,false,true,true},true);
            need(picture.width==w && picture.height==h,"dense group scene selection");
            const auto output=make_buffer(std::uint64_t(pitch)*h,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
            hw::scene_position(static_cast<unsigned>(g_commands.size()));hw::scene_seal(output,pitch);submit();
            Result result{{},{},render_passes-passes,apron_copies-copies,apron_draws-draws,apron_copy_pixels-pixels};
            std::vector<unsigned> padded(std::size_t(pitch/4)*h);
            need(read_replay_buffer(output,padded.size()*4,padded.data()),"dense group color readback");
            wgpuBufferRelease(output);
            result.color.reserve(std::size_t(w)*h);
            for(unsigned y=0;y<h;++y)result.color.insert(result.color.end(),padded.begin()+y*(pitch/4),padded.begin()+y*(pitch/4)+w);
            result.depth=depth_probe.read(attachment.depth,w,h);
            return result;
        };
        const auto reference=render(false), grouped=render(true);
        std::cout<<"Qmap group "<<test<<' '<<w<<'x'<<h<<": render passes "<<reference.passes<<"->"<<grouped.passes
            <<", copies "<<reference.copies<<"->"<<grouped.copies<<", copied pixels "<<reference.pixels<<"->"<<grouped.pixels
            <<", draw calls "<<reference.draws<<"->"<<grouped.draws<<'\n';
        need(reference.color==grouped.color,"grouped Qmap full color differs from ordered singleton reference");
        need(reference.depth==grouped.depth,"grouped Qmap full depth differs from ordered singleton reference");
        need(reference.draws>=quads.size()*2 && reference.draws==grouped.draws,"grouping lost a color/depth draw");
        need(reference.pixels==grouped.pixels,"grouping copied pixels outside the exact scissor union");
        need(reference.copies>=16,"singleton reference did not snapshot each side quad");
        if(test==BothSides) {
            // The TIM2 headers in the Viola field use 0x260. Changing MTBA
            // with level zero and the same min/mag filters cannot hide art.
            const auto missing=render(true,0x164u); // requests a mip level
            std::array<unsigned,3> changed{};
            for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
                const auto i=std::size_t(y)*w+x;
                if (reference.color[i]!=missing.color[i])
                    ++changed[x<w/8 ? 0 : x>=w-w/8 ? 2 : 1];
            }
            need(changed[0] && !changed[1] && changed[2],
                 "filter control must remove visible pixels from both edges only");
            std::cout<<"Qmap base filter control: left="<<changed[0]<<" center="<<changed[1]
                     <<" right="<<changed[2]<<'\n';
            for (const auto tex1 : {0x260ull,0x260ull | 1u | (2ull<<19) | (16ull<<32)}) {
                const auto field=render(true,tex1);
                need(field.color==reference.color && field.depth==reference.depth,
                     "base-level TEX1 changed visible Qmap layers on the widescreen edges");
            }
        }
        if(test==Overlap)need(grouped.passes==reference.passes && grouped.copies==reference.copies,"overlap lost its ordered snapshot barrier");
        else if(test!=OddExtent) {
            const unsigned groups=test==OverlapBoundary || test==PaletteBoundary || test==DrawBoundary?2:1;
            need(grouped.passes==reference.passes-16+groups,"disjoint quads did not share their render pass");
            if(test==Holes)need(grouped.copies==reference.copies,"copy merge filled a hole");
            else need(grouped.copies<reference.copies,"adjacent exact snapshots did not merge");
        }
        std::cout<<"Qmap group "<<test<<": full color/depth identical\n";
    }
}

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
        g_midpoint_repeat_enabled=!texture; // the renderer's existing packed-control path
        bool wide=true;
        std::uint32_t blit[8]{};
        g_picture.pc_scene=seal_pc_scene({0,10,1,0,0,w,h,false,{}},native_video::fit(1280,720,true),blit,token,true,wide);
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
        g_midpoint_repeat_enabled=false;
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

void apron_pipeline_refusal(unsigned w,unsigned h) {
    const unsigned pitch=(w*4+255)&~255u;
    const std::vector<std::uint8_t> indices(256*256,141);
    const auto palette=apron_palette(early_high,early_low);
    for (bool failed_first:{true,false}) {
        hw::scene_reset();hw::scene_extent(w,h,640,448,true);
        const auto state=apron_state(0);
        apron_upload(texbp,4,PSMT8H,256,256,indices.data(),indices.size());
        apron_upload(palbp,1,PSMCT32,16,16,palette.data(),sizeof palette);
        apron_solid(state,0,0,640,448,0,bg_rgb,true);
        apron_solid(state,10,10,30,30,2000,front_rgb);
        flush_all();submit();
        auto contexts=state;
        contexts.ctx[1]=contexts.ctx[0];
        contexts.ctx[1].test&=~0x3000u; // KEEP does not need the failed depth-only pipeline.
        auto keep=original;
        keep.context=1;
        const auto quads=failed_first?std::array{original,keep}:std::array{keep,original};
        refuse_depth_pipeline=true;
        draw_qmap_apron(contexts,quads);
        refuse_depth_pipeline=false;
        need(refused_depth_pipelines==1,"fault injection did not hit the Qmap split pipeline");
        const auto picture=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,43401,false,true,true},true);
        need(picture.width==w,"no qmap scanout during pipeline refusal");
        const auto output=make_buffer(std::uint64_t(pitch)*h,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_seal(output,pitch);submit();
        std::vector<unsigned> pixels(std::size_t(pitch/4)*h);
        need(read_replay_buffer(output,pixels.size()*4,pixels.data()),"pipeline failure fixture readback");
        wgpuBufferRelease(output);
        const auto x=unsigned((0.75f*655.f+80.f)*w/640.f),y=unsigned(185.f*h/448.f);
        need((pixels[y*pitch/4+x]&0xffffffu)==apron_blend(bg_rgb,early_high),
             "pipeline refusal discarded the valid neighboring layer");
    }
    std::cout<<"Qmap: failed split pipeline didn't drop a valid neighboring cutout in either order\n";
}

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
    const auto read=[&](unsigned bp,unsigned token,unsigned pixel) {
        const auto scene=hw::scene_picture(source(bp,token),true,true);
        need(scene.width==w && scene.height==h && !scene.sprites && !scene.triangles && scene.audit_bank,
             "a fully initialized wide clear fell back to GS");
        auto buffer=make_buffer(std::uint64_t(pitch)*h,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_seal(buffer,pitch); submit();
        std::vector<unsigned> pixels(std::size_t(pitch/4)*h);
        need(read_replay_buffer(buffer,pixels.size()*4,pixels.data()),"native clear readback");
        wgpuBufferRelease(buffer);
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
            need((pixels[y*pitch/4+x]&0xffffffu)==pixel,"wide clear used stale color or missed an outer column");
    };
    reset(); draw(0,front_rgb,639);
    need(!hw::scene_picture(source(0,1),true).width,"partial clear selected a native source"); submit();

    reset(); draw(0,front_rgb);
    need(!hw::scene_picture(source(0,2),false).width,"unknown source admitted based on the clear alone");
    need(!hw::scene_picture(source(0,3,true),true).width,"film source admitted based on the clear alone");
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
    hw::scene_writer(0,8192,1);
    need(!hw::scene_picture(source(0,7),true).width,"physical GS write did not revoke the previous clear");
    std::cout<<"Wide clear: partial, unknown and film sources refused; both banks and wide edges verified\n";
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
        if (unrepresentable) candidate[4]=1; // GS can write a sub-byte FBMSK, hardware painter cannot.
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
        hw::scene_batch({prims.data(),2,setups.data(),2,b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,b.zte,b.zwrite,
                         100,100,b.maxx,b.maxy,nullptr,0,1,false,{},true},mipmapped,bad_table?0u:~0u);
        reset_batch(); // this consumer fixture does not also execute the packed GS commands
        const auto attachment=hw::scene_attachment();
        const auto picture=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,token,false,true,true},true,true);
        if (!no_write && ((unrepresentable && !empty) || ((mipmapped || bad_table) && !both_clipped))) {
            const std::string_view why=bad_table ? "replacement table bounds" : mipmapped ? "mipmaps" : "partial frame mask";
            if (picture.width || std::string_view(picture.reason)!=why)
                std::cerr<<"visible unsupported: "<<picture.width<<'x'<<picture.height<<" "<<picture.reason<<'\n';
            need(!picture.width&&std::string_view(picture.reason)==why,
                 "visible unsupported writer must still refuse the incomplete native source");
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
    need(draw(false,true,false,false,true,true)==no_draw,"invisible unaddressable replacement revoked native scene");
    draw(false,false,false,false,false,true);
    for (unsigned rule=1; rule<=6; ++rule) {
        need(draw(true,false,false,false,false,false,rule)==control,"provably dead writer changed native color/depth");
        need(draw(false,false,false,true,false,false,rule)==no_draw,"no-op mip batch fell back to GS");
        need(draw(false,false,false,false,false,true,rule)==no_draw,"no-op invalid table fell back to GS");
    }
    std::cout<<"Central native scene: fully clipped unknown material leaves all color/depth intact; visible material still refuses\n";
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
    state.ctx[0].tex0=original.tex0;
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

int apron_run(unsigned aw, unsigned ah, std::string_view test={}) {
    build_tables(); need(init(Mode::primary)&&g_scale==1,"offscreen GPU");
    need(wgpuGetVersion()==0x1d000101,"pinned WGPU");
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    need(hw::scene_init(ctx),"production scene pipelines"); g_pc_scene=true;
    if (test=="pipeline-refusal") { apron_pipeline_refusal(aw,ah); return 0; }
    if (test=="depth-layers") { triangle_depth_layers(); projected_field_strips(); static_material_at_native_edge(); return 0; }
    if (test=="alpha-edge") { triangle_alpha_edge(); return 0; }
    if (test=="center-clip") { center_clip_regression(); wide_clear_scanout(); return 0; }
    std::array<unsigned,512> canon_clut; canon_clut.fill(0x807a0d55u);
    wgpuQueueWriteBuffer(g_queue,g_clut,0,canon_clut.data(),sizeof canon_clut);
    const auto late=apron_palette(0x800060feu,0x80e03008u), early=apron_palette(early_high,early_low);
    std::vector<std::uint8_t> indices(256*256), old_indices(256*256,27);
    for(unsigned i=0;i<indices.size();++i) indices[i]=i%256>=227?141:27;
    enum Variant {Off, On, BadTexFirst, BadTexLast, WrongFrameFirst, WrongFrameLast,
                  WrongDepthFirst, WrongDepthLast, Tint, TintFog, TintLowAlpha, AlphaKeep, SlopedDepth,
                  OffBank1, OnBank1, WrongPair, PaletteAlias, DepthAlias,
                  Left, LeftT8H128, LeftT4HL, LeftT4HH, LeftTallT8H, LeftWideT8H, LeftWrongStride, LeftT8, LeftT8ColorAlias,
                  LeftTallT8, LeftWideT8, LeftT4HL128, LeftTallT4HH, LeftPackedT4, LeftPackedT4ColorAlias,
                  LeftCellT8, LeftCellT8Poison, Classic, NoOpen};
    constexpr unsigned left_fog=120, left_fog_color=0x395e21;
    std::vector<unsigned> canonical(kMemorySize/4), reference(canonical.size());
    std::vector<unsigned> cell_reference;
    // The standalone source flush carries no original GIF bytes. Replay the
    // same material/attachment oracle through its production value-owned wire
    // decoder as well as the existing direct consumer. Queue ordering and
    // PATH3 refusal are covered by the production transport fixture.
    for(const bool side_only:{false,true})
    for(auto variant:{Off,On,BadTexFirst,BadTexLast,WrongFrameFirst,WrongFrameLast,
                      WrongDepthFirst,WrongDepthLast,Tint,TintFog,TintLowAlpha,AlphaKeep,SlopedDepth,
                      OffBank1,OnBank1,WrongPair,PaletteAlias,DepthAlias,
                      Left,LeftT8H128,LeftT4HL,LeftT4HH,LeftTallT8H,LeftWideT8H,LeftWrongStride,LeftT8,LeftT8ColorAlias,
                      LeftTallT8,LeftWideT8,LeftT4HL128,LeftTallT4HH,LeftPackedT4,LeftPackedT4ColorAlias,
                      LeftCellT8,LeftCellT8Poison,Classic,NoOpen}) {
        const bool left = variant>=Left && variant<=LeftCellT8Poison;
        const bool mixed = variant>=BadTexFirst && variant<=WrongDepthLast;
        const bool tinted = variant>=Tint && variant<=TintLowAlpha;
        const unsigned bank=(variant==OffBank1 || variant==OnBank1)?0x8c:0;
        const bool keep=variant==AlphaKeep;
        const bool enabled=variant==On || variant==OnBank1 || mixed || tinted || keep || variant==SlopedDepth;
        const unsigned tint=tinted ? (variant==TintLowAlpha ? 0x20d040b0u : 0x40d040b0u) : 0x80808080u;
        const unsigned fog=variant==TintFog ? left_fog : 255u;
        const unsigned fog_color=variant==TintFog ? left_fog_color : 0u;
        const bool wide=variant!=Classic;
        const unsigned width=wide?aw:(ah/3u)*4u;
        const unsigned pitch=(width*4+255)&~255u;
        const auto deliver=[side_only](const State &state,std::span<const atlas_dma::SideQuad> batch) {
            if(!side_only) { draw_qmap_apron(state,batch);return; }
            std::vector<atlas_dma::SideQuad> source(batch.begin(),batch.end());
            for(auto &q:source)q.offset=0;
            atlas_dma::WireBuffer storage;
            const auto wire=atlas_dma::side_only::encode(atlas_dma::epoch.load(),source,storage);
            need(!wire.empty(),"side-only source envelope was not encoded");
            unsigned delivered=0;
            need(atlas_dma::side_only::consume(wire,[&](std::span<const atlas_dma::SideQuad> values) {
                delivered+=unsigned(values.size());
                draw_qmap_apron(state,values);
            }),"side-only source envelope was not consumed");
            need(delivered==source.size(),"side-only source geometry was lost or repeated");
        };
        hw::scene_reset(); hw::scene_extent(width,ah,640,448,wide);
        const auto live=apron_state(bank);
        // Before the callback: pending palette and index writes with old values
        // already in VRAM. Subsequent writes poison the same exact resource.
        apron_upload(texbp,4,PSMT8H,256,256,old_indices.data(),old_indices.size());
        apron_upload(palbp,1,PSMCT32,16,16,late.data(),sizeof late);
        flush_all(); submit();
        if(variant!=NoOpen) {
            apron_solid(live,0,0,640,448,0,bg_rgb,true);
            apron_solid(live,630,120,92,42,3000,front_rgb);
        }
        apron_upload(texbp,4,PSMT8H,256,256,indices.data(),indices.size());
        apron_upload(palbp,1,PSMCT32,16,16,early.data(),sizeof early);
        if(variant!=Off && variant!=OffBank1) {
            auto q=original;
            auto state=live;
            if(tinted) {
                q.rgba=tint;
                q.fog=fog;
                q.fog_color=fog_color;
            }
            if(variant==SlopedDepth) {
                for(unsigned i=0;i<4;++i) q.strip[i].z=1200+(i&1);
            }
            if(keep) state.ctx[0].test&=~0x3000u; // AFAIL=KEEP: discard color and depth together
            if(variant==WrongPair) state.ctx[0].zbuf^=1u;
            if(variant==PaletteAlias) q.tex0=(q.tex0&~(0x3fffull<<37))|(std::uint64_t(bank*32)<<37);
            if(variant==DepthAlias) q.tex0=(q.tex0&~0x3fffull)|0x2300u;
            if(left) for(auto &v:q.strip) v.x16=27648-1000+(v.x16-37825)/4;
            if(variant==LeftT8H128 || variant==LeftT8 || variant==LeftT8ColorAlias) {
                const auto psm = variant==LeftT8H128 ? PSMT8H : PSMT8;
                q.tex0 = (original.tex0 & ~0x3ffffffffull) | 0x1800u | (2ull<<14) |
                         (std::uint64_t(psm)<<20) | (7ull<<26) | (7ull<<30);
                std::vector<std::uint8_t> samples(128*128,141);
                apron_upload(0x1800,2,psm,128,128,samples.data(),samples.size());
                if(variant==LeftT8ColorAlias) q.tex0&=~0x3fffull;
            }
            if((variant>=LeftTallT8H && variant<=LeftWrongStride) || variant==LeftTallT8 || variant==LeftWideT8) {
                const bool tall=variant!=LeftWideT8H && variant!=LeftWideT8;
                const auto fmt=(variant==LeftTallT8 || variant==LeftWideT8)?PSMT8:PSMT8H;
                const unsigned w=tall?128:256, h=tall?256:128;
                const unsigned u=tall?112:202, v=tall?202:112;
                q.tex0=(original.tex0&~0x3ffffffffull)|0x1800u|(std::uint64_t(w/64)<<14)|
                    (std::uint64_t(fmt)<<20)|(std::uint64_t(tall?7:8)<<26)|(std::uint64_t(tall?8:7)<<30);
                if(variant==LeftWrongStride) q.tex0^=1ull<<14;
                std::vector<std::uint8_t> samples(std::size_t(w)*h,27);
                for(unsigned y=v-2;y<=v+2;++y)
                    std::fill_n(samples.begin()+y*w+u-2,5,141);
                apron_upload(0x1800,w/64,fmt,w,h,samples.data(),samples.size());
                for(auto &corner:q.strip) {corner.u16=u*16+8; corner.v16=v*16+8;}
            }
            const bool high4=variant==LeftT4HL || variant==LeftT4HH || variant==LeftT4HL128 || variant==LeftTallT4HH;
            const bool packed4=variant==LeftPackedT4 || variant==LeftPackedT4ColorAlias;
            if(high4 || packed4) {
                const bool upper=variant==LeftT4HH || variant==LeftTallT4HH;
                const unsigned w=variant==LeftT4HL128 || variant==LeftTallT4HH || packed4?128:256;
                const unsigned h=variant==LeftT4HL128 || packed4?128:256;
                const auto fmt=packed4?PSMT4:upper?PSMT4HH:PSMT4HL;
                q.tex0=(original.tex0 & ~0x3ffffffffull)|0x1800u|(std::uint64_t(w/64)<<14)|
                    (std::uint64_t(fmt)<<20)|(std::uint64_t(w==128?7:8)<<26)|(std::uint64_t(h==128?7:8)<<30);
                q.strip[1].y16+=96;
                q.strip[2].x16+=64;
                q.fog=left_fog;
                q.fog_color=left_fog_color;
                // Poison the other nibble. Both encodings should select 11.
                if(packed4) {
                    std::vector<std::uint8_t> samples(std::size_t(w)*h/2,0xbb);
                    apron_upload(0x1800,w/64,PSMT4,w,h,samples.data(),samples.size());
                    if(variant==LeftPackedT4ColorAlias)q.tex0&=~0x3fffull;
                } else {
                    std::vector<unsigned> samples(std::size_t(w)*h,upper?0xbe000000u:0xeb000000u);
                    apron_upload(0x1800,w/64,PSMCT32,w,h,samples.data(),samples.size()*4);
                }
                // The smaller source owns its own texel extent; do not read
                // the old 256px row as a substitute for the new material.
                if(w==128 || h==128)
                    for(auto &corner:q.strip){corner.u16=96*16+8;corner.v16=96*16+8;}
                std::array<unsigned,16> colors{};
                colors[11]=early_high;
                apron_upload(palbp,1,PSMCT32,8,2,colors.data(),sizeof colors);
            }
            if(variant==LeftCellT8 || variant==LeftCellT8Poison) {
                q.tex0=(original.tex0&~0x3ffffffffull)|0x1800u|(2ull<<14)|
                    (std::uint64_t(PSMT8)<<20)|(7ull<<26)|(7ull<<30);
                // The neighbor is poisoned on both sides of the source cell.
                // Every sample in the admitted U interval must remain the
                // same as the atlas with uniform contents.
                std::vector<std::uint8_t> samples(128*128,variant==LeftCellT8?141:27);
                for(unsigned y=0;y<128;++y)std::fill_n(samples.begin()+y*128+32,8,141);
                apron_upload(0x1800,2,PSMT8,128,128,samples.data(),samples.size());
                q.cell={32,0,39,127};
                for(unsigned i=0;i<4;++i) {
                    q.strip[i].u16=(i&1?40u:32u)*16;
                    q.strip[i].v16=(i&2?128u:0u)*16;
                }
            }
            const auto cslot=g_clut_slot, cload=g_clut_loads;
            if(mixed) {
                // Both source contexts can share one command boundary. A
                // refused neighbor must neither hide this valid draw nor paint
                // a second copy of it, regardless of source list order.
                state.ctx[1]=state.ctx[0];
                if(variant==BadTexFirst || variant==BadTexLast) state.ctx[1].tex1=0x164u; // MXL=1, mipmapped minification
                if(variant==WrongFrameFirst || variant==WrongFrameLast) state.ctx[1].frame^=0x8cu;
                if(variant==WrongDepthFirst || variant==WrongDepthLast) state.ctx[1].zbuf^=1u;
                auto neighbor=q;
                neighbor.context=1;
                const bool first=variant==BadTexFirst || variant==WrongFrameFirst || variant==WrongDepthFirst;
                const std::array batch=first ? std::array{neighbor,q} : std::array{q,neighbor};
                deliver(state,batch);
            } else deliver(state,{&q,1});
            need(state.ctx[0].tex0==live.ctx[0].tex0 && state.prim==live.prim,"callback rewrote live GS state");
            need(g_clut_slot==cslot && g_clut_loads==cload,"side draw changed canonical palette latch");
        }
        if(variant==NoOpen) {
            need(!hw::scene_attachment_for_buffers({bank*32,10,1},0x2300,0x3a).generation,"apron opened an invalid target");
            flush_all(); submit();
            continue;
        }
        apron_upload(palbp,1,PSMCT32,16,16,late.data(),sizeof late);
        apron_upload(texbp,4,PSMT8H,256,256,old_indices.data(),old_indices.size());
        apron_solid(live,630,215,115,50,1200,tail_rgb);
        flush_all();
        const auto pic=hw::scene_picture({bank*32,10,1,0,0,640,448,0,false,false,43309,false,true,true},true);
        need(pic.width==width && pic.height==ah,"ordinary scene selection lost");
        auto out=make_buffer(pitch*ah,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(out,pitch);
        submit();
        std::vector<unsigned> rgba(pitch*ah/4);
        need(read_replay_buffer(out,rgba.size()*4,rgba.data()),"native color readback");
        wgpuBufferRelease(out);
        const auto at=[&](float x,float y) {
            const auto px=unsigned((wide?0.75f*x+80.f:x)*width/640.f), py=unsigned(y*ah/448.f);
            return rgba[py*pitch/4+px]&0xffffffu;
        };
        const auto pixel=[&](float x,float y,unsigned expected,const char *msg) {
            const auto actual=at(x,y);
            if (actual!=expected) std::cerr<<"variant="<<variant<<" logical="<<x<<','<<y<<" got="<<std::hex<<actual<<" want="<<expected<<std::dec<<'\n';
            need(actual==expected,msg);
        };
        if(variant==LeftCellT8)cell_reference=rgba;
        if(variant==LeftCellT8Poison)need(rgba==cell_reference,"side Qmap sampling crossed the owned atlas cell");
        pixel(639,185,bg_rgb,"native apron leaked into the classic aperture");
        if(wide) {
            if(left) {
                const bool four=variant==LeftT4HL || variant==LeftT4HH || variant==LeftT4HL128 ||
                    variant==LeftTallT4HH || variant==LeftPackedT4 || variant==LeftPackedT4ColorAlias;
                const auto fill = four ? apron_blend(bg_rgb,early_high,left_fog,left_fog_color)
                                       : apron_blend(bg_rgb,early_high);
                pixel(-56,185,variant==LeftT8ColorAlias || variant==LeftPackedT4ColorAlias || variant==LeftWrongStride ? bg_rgb : fill,"left native draw and source material/fog");
                pixel(0,185,bg_rgb,"left apron crossed the classic edge");
                pixel(-96,185,bg_rgb,"left apron painted outside its geometry");
            }
            pixel(655,143,front_rgb,"side draw overtook earlier depth");
            const auto high=apron_modulate(early_high,tint), low=apron_modulate(early_low,tint);
            pixel(655,185,enabled?apron_blend(bg_rgb,high,fog,fog_color):bg_rgb,"source RGBA, latest T8H/CSM1 palette+index and blend");
            pixel(730,185,enabled&&!keep?apron_blend(bg_rgb,low,fog,fog_color):bg_rgb,"AFAIL must preserve its own color policy");
            pixel(655,240,enabled && variant!=SlopedDepth && (high>>24)>=64 ? apron_blend(bg_rgb,high,fog,fog_color) : tail_rgb,
                  "following draw must test depth after modulated alpha / FB_ONLY");
            pixel(730,240,tail_rgb,"FB_ONLY incorrectly wrote native Z");
            if(enabled) {
                // Between the two texture columns; the physical pixel center
                // determines a fractional alpha and RGB from both palette rows.
                const double x=693;
                const unsigned px=unsigned((0.75*x+80)*width/640);
                const double guest=((px+0.5)*640.0/width-80.0)/0.75;
                const double high=255.0-(guest-636.0625)*64.0/130.0-226.5;
                need(high>0.1 && high<0.9,"oracle did not reach a mixed bilinear sample");
                unsigned rgba=0;
                for(unsigned c=0;c<4;++c) {
                    const auto lo=(early_low>>(8*c))&255u, hi=(early_high>>(8*c))&255u;
                    rgba|=unsigned(std::lround(lo*(1-high)+hi*high))<<(8*c);
                }
                const auto shaded=apron_modulate(rgba,tint);
                pixel(x,185,keep && (shaded>>24)<64 ? bg_rgb : apron_blend(bg_rgb,shaded,fog,fog_color),
                      "bilinear sample must precede source modulation, fog and blend");
            }
        }
        if(variant<=OnBank1) {
            need(read_back(g_vram,canonical.size()*4,canonical.data()),"packed VRAM readback");
            if(enabled) need(canonical==reference,"native-only apron changed packed VRAM");
            else reference=canonical;
        }
        std::array<unsigned,512> actual_clut{};
        need(read_back(g_clut,sizeof actual_clut,actual_clut.data()) && actual_clut==canon_clut,"canonical CLUT bytes changed");
    }
    std::cout<<"Qmap native apron: both edges, packed T4/T8 and high-lane T8H/T4HL/T4HH, rectangular extents, alpha KEEP/FB_ONLY, independent mixed-context admission, source RGBA/fog, "
                "ordered palettes, modulated alpha/depth, source-over and canonical VRAM isolation; "
                "direct and zero-byte source envelopes\n";
    apron_group_regression();
#ifdef AT1_NATIVE_MODEL_SHADOW
    if (hw::model_motion_enabled()) author_suffix_regression();
#endif
    // Many separate source tags cannot be coalesced. Amortize the command
    // tape's capacity without skipping any color/depth work or source fence.
    hw::scene_reset();
    hw::scene_extent(1280,720,640,448,true);
    const auto state=apron_state(0);
    apron_solid(state,0,0,640,448,0,bg_rgb,true);
    flush_all();submit();
    need(hw::scene_attachment().generation!=0,"no live scene for Qmap command tape stress");
    constexpr unsigned tags=96;
    const auto prior_draws=apron_draws, prior_copies=apron_copies;
    tape_allocations=tape_bytes=0;
    count_recording_allocations=true;
    for(unsigned i=0;i<tags;++i)draw_qmap_apron(state,{&original,1});
    count_recording_allocations=false;
    std::cout<<tags<<" Qmap tags: "<<tape_allocations<<" recording allocations >=4 KiB, "
             <<tape_bytes<<" bytes requested\n"<<std::flush;
    need(tape_allocations<=32,"Qmap recording reallocated its whole tape at successive GIF boundaries");
    submit();
    // The tape stress has no readback to wait for its last GPU work.
    need(wgpuDevicePoll(g_device,true,nullptr),"complete final Qmap tape submission");
    need(apron_draws-prior_draws==tags*2 && apron_copies-prior_copies==tags,
         "Qmap tape growth did not keep every source tag's color/depth passes");
    return 0;
}
}
}

int main(int argc,char **argv) try {
    const std::string_view test=argc==2 ? argv[1] : "";
    if(test=="alpha-edge" || test=="depth-layers")
        return ps2::gs::gpu::apron_run(1280,720,test);
    if(test=="center-clip" || test=="pipeline-refusal")
        return ps2::gs::gpu::apron_run(1281,721,test);
    if(argc==1 || (argc==2 && std::string_view(argv[1])=="1281x721"))
        return ps2::gs::gpu::apron_run(1281,721);
    if(argc==2 && std::string_view(argv[1])=="1280x720")
        return ps2::gs::gpu::apron_run(1280,720);
    if(argc==2 && std::string_view(argv[1])=="2560x1440")
        return ps2::gs::gpu::apron_run(2560,1440);
    throw std::runtime_error("expected one of: 1280x720, 1281x721, 2560x1440");
}
catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
