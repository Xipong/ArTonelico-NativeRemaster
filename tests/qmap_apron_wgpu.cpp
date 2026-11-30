// Ordinary GPU command owner and WGPU recorder: real field strips, color/depth and source ownership.
#define main ct16_fixture_main
#include "native_ct16_consumer_wgpu.cpp"
#undef main
#include "gs/gpu/native_texture_cache.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_camera.hpp"
#include <string_view>
#include <unordered_map>
#include <chrono>


// Count actual distinct native texture handles and nominal texel storage, not
// draw activations or Bridge entries that can share one depth texture.
namespace {
struct LiveTexture { std::uint64_t bytes; unsigned refs; };
std::unordered_map<At1HalTexture,LiveTexture> live_textures;
std::uint64_t live_texture_bytes{};
bool record_textures{};
bool refuse_held_canvas{};
std::uint64_t world_mesh_allocations{},world_mesh_bytes{},world_material_allocations{};
std::uint64_t world_texture_allocations{};
std::uint64_t world_parameter_writes{},world_parameter_bytes{},world_model_writes{},world_camera_writes{};
std::uint64_t world_uv_writes{},world_uv_dispatches{};
enum class ParameterPage { other, immediate, replay, world, model, camera };
std::unordered_map<At1HalBuffer,ParameterPage> parameter_pages;
std::uint64_t native_parameter_queue_writes{},native_parameter_queue_bytes{};
std::uint64_t replay_uniform_copies{},replay_uniform_bytes{};
bool capture_replay_uniform{};
At1HalBuffer captured_replay_uniform{};
}
extern "C" At1HalBuffer __real_at1HalDeviceCreateBuffer(At1HalDevice,const At1HalBufferDescriptor *);
extern "C" void __real_at1HalQueueWriteBuffer(At1HalQueue,At1HalBuffer,std::uint64_t,const void *,std::size_t);
extern "C" At1HalBuffer __wrap_at1HalDeviceCreateBuffer(At1HalDevice dev,const At1HalBufferDescriptor *d) {
    const std::string_view label=d->label.data ? std::string_view(d->label.data,
        d->label.length==AT1_HAL_STRLEN ? std::strlen(d->label.data) : d->label.length) : std::string_view{};
    auto descriptor=*d;
    const bool replay=label=="replay world uniform";
    if(replay && capture_replay_uniform) descriptor.usage|=At1HalBufferUsage_CopySrc;
    const auto buffer=__real_at1HalDeviceCreateBuffer(dev,&descriptor);
    if(label.starts_with("world mesh")) {++world_mesh_allocations;world_mesh_bytes+=d->size;}
    if(label=="world material") ++world_material_allocations;
    if(label=="world texture replacement") ++world_texture_allocations;
    parameter_pages[buffer]=replay ? ParameterPage::replay :
        label=="world pose parameters" ? ParameterPage::world :
        label=="world model parameters" ? ParameterPage::model :
        label=="world camera parameters" ? ParameterPage::camera :
        label=="native parameter arena" ? ParameterPage::immediate : ParameterPage::other;
    return buffer;
}
extern "C" void __wrap_at1HalQueueWriteBuffer(At1HalQueue queue,At1HalBuffer buffer,std::uint64_t offset,const void *data,std::size_t bytes) {
    const auto it=parameter_pages.find(buffer);
    const auto kind=it!=parameter_pages.end() ? it->second : ParameterPage::other;
    if(kind==ParameterPage::immediate || kind==ParameterPage::world || kind==ParameterPage::model || kind==ParameterPage::camera) {
        ++native_parameter_queue_writes;native_parameter_queue_bytes+=bytes;
    }
    if(kind==ParameterPage::world || (kind==ParameterPage::immediate && bytes==ps2::gs::gpu::hw::kWorldUniformBytes)) {
        ++world_parameter_writes;world_parameter_bytes+=bytes;
    }
    if(kind==ParameterPage::camera || (kind==ParameterPage::immediate && bytes==128))
        ++world_camera_writes;
    if(kind==ParameterPage::model || (kind==ParameterPage::immediate && bytes==640))
        ++world_model_writes;
    if(kind==ParameterPage::immediate && bytes==16)
        ++world_uv_writes;
    __real_at1HalQueueWriteBuffer(queue,buffer,offset,data,bytes);
}
extern "C" void __real_at1HalEncoderCopyBufferToBuffer(At1HalEncoder,At1HalBuffer,std::uint64_t,
    At1HalBuffer,std::uint64_t,std::uint64_t);
extern "C" void __wrap_at1HalEncoderCopyBufferToBuffer(At1HalEncoder encoder,At1HalBuffer source,
        std::uint64_t source_offset,At1HalBuffer dest,std::uint64_t dest_offset,std::uint64_t size) {
    if(const auto it=parameter_pages.find(dest);it!=parameter_pages.end() && it->second==ParameterPage::replay) {
        ++replay_uniform_copies;replay_uniform_bytes+=size;
        if(capture_replay_uniform && !captured_replay_uniform) {
            at1HalBufferAddRef(dest);
            captured_replay_uniform=dest;
        }
    }
    __real_at1HalEncoderCopyBufferToBuffer(encoder,source,source_offset,dest,dest_offset,size);
}
extern "C" At1HalComputePass __real_at1HalEncoderBeginComputePass(At1HalEncoder,const At1HalComputePassDescriptor *);
extern "C" At1HalComputePass __wrap_at1HalEncoderBeginComputePass(At1HalEncoder encoder,const At1HalComputePassDescriptor *descriptor) {
    if(descriptor && descriptor->label.data && std::string_view(descriptor->label.data,
       descriptor->label.length==AT1_HAL_STRLEN ? std::strlen(descriptor->label.data) : descriptor->label.length)=="native UV dependency")++world_uv_dispatches;
    return __real_at1HalEncoderBeginComputePass(encoder,descriptor);
}
extern "C" At1HalTexture __real_at1HalDeviceCreateTexture(At1HalDevice,const At1HalTextureDescriptor *);
extern "C" void __real_at1HalTextureAddRef(At1HalTexture);
extern "C" void __real_at1HalTextureRelease(At1HalTexture);
extern "C" At1HalTexture __wrap_at1HalDeviceCreateTexture(At1HalDevice dev,const At1HalTextureDescriptor *d) {
    if (refuse_held_canvas && d->label.data &&
        std::string_view(d->label.data,d->label.length==AT1_HAL_STRLEN ? std::strlen(d->label.data) : d->label.length)
            =="held canvas ink") {
        refuse_held_canvas=false;
        return nullptr;
    }
    const auto t=__real_at1HalDeviceCreateTexture(dev,d);
    if(record_textures && t && d->mipLevelCount==1 && d->sampleCount==1 &&
       (d->format==At1HalTextureFormat_RGBA8Unorm || d->format==At1HalTextureFormat_R32Uint ||
        d->format==At1HalTextureFormat_Depth32Float)) {
        const auto bytes=std::uint64_t(d->size.width)*d->size.height*d->size.depthOrArrayLayers*4;
        live_textures.emplace(t,LiveTexture{bytes,1});live_texture_bytes+=bytes;
    }
    return t;
}
extern "C" void __wrap_at1HalTextureAddRef(At1HalTexture t) {
    if(record_textures) if(auto it=live_textures.find(t);it!=live_textures.end()) ++it->second.refs;
    __real_at1HalTextureAddRef(t);
}
extern "C" void __wrap_at1HalTextureRelease(At1HalTexture t) {
    if(record_textures) if(auto it=live_textures.find(t);it!=live_textures.end() && !--it->second.refs) {
        live_texture_bytes-=it->second.bytes;live_textures.erase(it);
    }
    __real_at1HalTextureRelease(t);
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
    At1HalComputePipeline pipeline{};
    At1HalBindGroupLayout layout{};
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
        auto shader=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        shader.code = {code,sizeof code-1};
        const auto module=at1HalCompileShader(g_device,&shader);
        auto desc=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        desc.compute.module=module;desc.compute.entryPoint={"main",4};
        pipeline=at1HalDeviceCreateComputePipeline(g_device,&desc);
        at1HalShaderModuleRelease(module);
        need(pipeline,"depth probe pipeline");
        layout=at1HalComputePipelineGetBindGroupLayout(pipeline,0);
    }
    ~ApronDepthProbe() { at1HalBindGroupLayoutRelease(layout);at1HalComputePipelineRelease(pipeline); }
    std::vector<unsigned> read(At1HalTextureView depth,unsigned w,unsigned h) const {
        const auto bytes=std::uint64_t(w)*h*4;
        const auto output=make_buffer(bytes,At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc);
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        entries[0].binding=0;entries[0].textureView=depth;
        entries[1].binding=1;entries[1].buffer=output;entries[1].size=bytes;
        auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;desc.layout=layout;desc.entries=entries;desc.entryCount=2;
        const auto group=at1HalDeviceCreateBindGroup(g_device,&desc);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto pass=at1HalEncoderBeginComputePass(encoder,nullptr);
        at1HalComputePassSetPipeline(pass,pipeline);
        at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,(w+7)/8,(h+7)/8,1);
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        const auto commands=at1HalEncoderFinish(encoder,nullptr);
        at1HalSubmit(g_queue,1,&commands);
        at1HalCommandBufferRelease(commands);at1HalEncoderRelease(encoder);at1HalBindGroupRelease(group);
        std::vector<unsigned> result(std::size_t(w)*h);
        need(read_replay_buffer(output,bytes,result.data()),"native depth readback");
        at1HalBufferRelease(output);
        return result;
    }
};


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
        auto buffer=make_buffer(std::uint64_t(pitch)*h,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_seal(buffer,pitch); submit();
        std::vector<unsigned> pixels(std::size_t(pitch/4)*h);
        need(read_replay_buffer(buffer,pixels.size()*4,pixels.data()),"native clear readback");
        at1HalBufferRelease(buffer);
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
    // Encounter entry copies the previous CT24 bank before drawing its two
    // textured triangles. Compare physical pixels across the whole wide image.
    reset(); draw(0,bg_rgb);
    apron_solid(apron_state(0),unsigned(-90),64,60,80,200,front_rgb);
    apron_solid(apron_state(0),176,128,8,120,200,tail_rgb);
    flush_all();
    const auto prior=capture(0,8);
    draw(0x8c,tail_rgb);
    auto copy=apron_state(0x8c);
    copy.prim=6|16|256;
    auto &ctx=copy.ctx[0];
    ctx.test=0x30000;ctx.zbuf|=1ull<<32;
    ctx.tex0=(10ull<<14)|(1ull<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34);
    ctx.tex1=0;ctx.clamp=0;
    Vertex corners[2]{};
    for(unsigned i=0;i<2;++i) {
        auto &v=corners[i];
        v.x=27648+640*16*i;v.y=29184+448*16*i;
        v.u=8+640*16*i;v.v=8+448*16*i;
        v.r=v.g=v.b=v.a=128;
    }
    ++g_setup_generation;ps2::gs::gpu::draw(copy,corners,2);flush_all();
    const auto copied=capture(0x1180,9);
    for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
        const auto pixel=y*(pitch/4)+x;
        need(((copied[pixel]^prior[pixel])&0xffffffu)==0,"identity CT24 bank copy distorted a native texel");
    }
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
        if(submit_between) submit();
        // Return to A without another clear. The first draw is entirely
        // outside GS scissor and must see B's Z, not A's old zero.
        draw_edge(0,-100,1000,tail_rgb);
        draw_edge(0,-70,2000,tail_rgb);
        draw_edge(0,64,2000,tail_rgb);
        // B is still a valid RGB bank. Resume it and compare with the
        // depth written by A, then select A and B in normal source order.
        draw_edge(0x8c,-70,1800,tail_rgb);
        auto select=[&](unsigned bp,unsigned token) {
            const auto pic=hw::scene_picture({bp,10,1,0,0,640,448,0,false,false,token,false,true,true},true,true);
            need(pic.width==w && pic.height==h,"resumed bank is not a complete native source");
            const auto buffer=make_buffer(std::uint64_t(w)*h*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
            hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(buffer,w*4);
            submit();
            std::vector<unsigned> pixels(w*h);
            need(read_replay_buffer(buffer,pixels.size()*4,pixels.data()),"resumed bank readback");
            at1HalBufferRelease(buffer);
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
        apron_solid(target,64,64,32,32,1000,tail_rgb); // rejects
        apron_solid(target,128,64,32,32,2000,tail_rgb); // passes
        flush_all();
        const auto attachment=hw::scene_attachment();
        const auto pic=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,43422,false,true,true},true,true);
        need(pic.width==w && pic.height==h,"depth-only write dropped valid RGB");
        const auto output=make_buffer(std::uint64_t(w)*h*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));hw::scene_seal(output,w*4);submit();
        std::vector<unsigned> color(w*h);
        need(read_replay_buffer(output,color.size()*4,color.data()),"depth reseed color readback");
        at1HalBufferRelease(output);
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
        const auto output=make_buffer(std::uint64_t(pitch)*h,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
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
        at1HalBufferRelease(output);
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
        const auto output=make_buffer(std::uint64_t(pitch)*h,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_seal(output,pitch); submit();
        std::vector<unsigned> color(w*h);
        need(read_replay_buffer(output,color.size()*4,color.data()),"alpha scene readback");
        at1HalBufferRelease(output);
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
    const auto output=make_buffer(std::uint64_t(w)*h*4,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
    hw::scene_position(static_cast<unsigned>(g_commands.size()));hw::scene_seal(output,w*4);submit();
    std::vector<unsigned> color(w*h);
    need(read_replay_buffer(output,color.size()*4,color.data()),"ordinary field strip color");
    at1HalBufferRelease(output);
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
    const auto output=make_buffer(std::uint64_t(w)*h*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(output,w*4); submit();
    std::vector<unsigned> color(w*h);
    need(read_replay_buffer(output,color.size()*4,color.data()),"static material RGB");
    at1HalBufferRelease(output);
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
        const auto output=make_buffer(std::uint64_t(w)*h*4,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_seal(output,w*4); submit();
        std::vector<unsigned> color(w*h),vram(kMemorySize/4);
        need(read_replay_buffer(output,color.size()*4,color.data()),"depth layers color readback");
        at1HalBufferRelease(output);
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

std::vector<unsigned> ordinary_scene_pixels(unsigned w,unsigned h,unsigned format,unsigned frame) {
    flush_all();
    const auto picture=hw::scene_picture({0,10,format,0,0,640,448,0,false,false,frame,false,true,true},true,true);
    need(picture.width==w && picture.height==h,"ordinary test scene did not publish");
    const auto pitch=(w*4+255u)&~255u;
    const auto bytes=std::uint64_t(pitch)*h;
    const auto buffer=make_buffer(bytes,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
    hw::scene_position(static_cast<unsigned>(g_commands.size()));
    hw::scene_seal(buffer,pitch);
    submit();
    std::vector<unsigned> padded(bytes/4),pixels(std::size_t(w)*h);
    need(read_replay_buffer(buffer,bytes,padded.data()),"ordinary scene readback");
    at1HalBufferRelease(buffer);
    for (unsigned y=0;y<h;++y) std::copy_n(padded.data()+std::size_t(y)*pitch/4,w,pixels.data()+std::size_t(y)*w);
    return pixels;
}

void ordinary_discrete_and_scanmask() {
    constexpr unsigned logical_w=640,logical_h=448;
    constexpr auto bg=0x00251b11u, diagonal=0x00d247a3u, point=0x00ffe060u;
    constexpr auto even=0x005968d1u, odd=0x00c4b03du;
    constexpr double sprite_x=252.3125,sprite_y=160.375,sprite_w=27.5,sprite_h=19.25;
    const auto texel=[](int x,int y) { return unsigned(11+13*x)|unsigned((19+11*y)<<8)|0x00490000u; };
    for (const auto &[w,h]:{std::array{2560u,1440u},std::array{2557u,1439u}}) {
        hw::scene_reset(); hw::scene_extent(w,h,logical_w,logical_h);
        auto s=apron_state(0);
        apron_solid(s,0,0,logical_w,logical_h,0,bg,true);
        auto make_vertex=[](int x,int y,unsigned rgb) {
            Vertex v{};
            v.x=27648+16*x;v.y=29184+16*y;v.q=1;
            v.r=rgb;v.g=rgb>>8;v.b=rgb>>16;v.a=128;
            return v;
        };
        const auto line=[&](int x,int y,int x1,int y1,unsigned start,unsigned end) {
            auto shape=s;
            shape.prim=1|8; // LINE and IIP
            shape.ctx[0].test=0;
            const std::array vertices{make_vertex(x,y,start),make_vertex(x1,y1,end)};
            ++g_setup_generation; draw(shape,vertices.data(),vertices.size());
        };
        line(100,70,132,70,0x00406020,0x00e080a0);
        line(211,141,179,109,diagonal,diagonal);
        auto dot=s;
        dot.prim=0;dot.ctx[0].test=0;
        for (int x:{300,639,640}) {
            const auto vertex=make_vertex(x,200,point);
            ++g_setup_generation;draw(dot,&vertex,1);
        }
        // GS SCANMSK=2/3 discards even/odd logical rows respectively.
        s.scanmsk=2; apron_solid(s,410,110,38,14,1,odd);
        s.scanmsk=3; apron_solid(s,410,110,38,14,1,even);
        std::array<unsigned,16*16> texture{};
        for (int y=0;y<16;++y) for (int x=0;x<16;++x) texture[y*16+x]=0x80000000u|texel(x,y);
        apron_upload(0x3000,1,PSMCT32,16,16,texture.data(),sizeof texture);
        auto textured=apron_state(0);
        textured.prim=6|16|256;
        auto &material=textured.ctx[0];
        material.test=0;material.tex1=0;
        material.tex0=0x3000|(1ull<<14)|(4ull<<26)|(4ull<<30)|(1ull<<34)|(1ull<<35);
        std::array<Vertex,2> vertices{};
        for (unsigned i=0;i<vertices.size();++i) {
            auto &v=vertices[i];
            v.x=27648+unsigned(16*(sprite_x+i*sprite_w));v.y=29184+unsigned(16*(sprite_y+i*sprite_h));
            v.u=v.v=i*16*16;v.r=v.g=v.b=v.a=128;v.q=1;
        }
        ++g_setup_generation;draw(textured,vertices.data(),vertices.size());
        const auto actual=ordinary_scene_pixels(w,h,PSMCT24,43501);
        unsigned subcell_edges=0;
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            const auto gx=(2*x+1)*logical_w/(2*w), gy=(2*y+1)*logical_h/(2*h);
            const auto at=std::size_t(y)*w+x;
            const auto got=actual[at]&0xffffffu;
            auto expected=bg;
            if (gy==70 && gx>=100 && gx<132) {
                const auto step=gx-100;
                expected=(32+4*step)|((96+step)<<8)|((64+5*step)<<16);
            }
            if (gx>179 && gx<=211 && gy+70==gx) expected=diagonal;
            if (gy==200 && (gx==300 || gx==639)) expected=point;
            if (gx>=410 && gx<448 && gy>=110 && gy<124) expected=gy%2 ? odd : even;
            const auto cx=(x+.5)*logical_w/w,cy=(y+.5)*logical_h/h;
            if (cx>=sprite_x && cx<sprite_x+sprite_w && cy>=sprite_y && cy<sprite_y+sprite_h) {
                const auto tx=16*(cx-sprite_x)/sprite_w,ty=16*(cy-sprite_y)/sprite_h;
                const auto ix=std::clamp(int(std::floor(tx)),0,15),iy=std::clamp(int(std::floor(ty)),0,15);
                expected=texel(ix,iy);
                if (x && gx==(2*x-1)*logical_w/(2*w) && got!=(actual[at-1]&0xffffffu)) ++subcell_edges;
                // The rasterizer's subpixel grid can move a nearest tap
                // to the immediately adjacent texel at an analytic boundary.
                const auto accepted=[](double position,int texel,int value) {
                    return value==texel || (std::abs(value-texel)==1 &&
                           std::abs(position-std::round(position))<=1./64.);
                };
                const int red=got&255u,green=(got>>8)&255u;
                if ((got>>16)==73 && red>=11 && green>=19 && (red-11)%13==0 && (green-19)%11==0 &&
                    accepted(tx,ix,(red-11)/13) && accepted(ty,iy,(green-19)/11)) continue;
            }
            if (got!=expected) {
                std::cerr<<"ordinary discrete/SCANMSK "<<w<<'x'<<h<<" sample "<<x<<','<<y
                         <<" GS "<<gx<<','<<gy<<" got "<<std::hex<<got
                         <<" expected "<<expected<<std::dec<<'\n';
                throw std::runtime_error("point, line or scan mask changed an ordinary scene pixel");
            }
        }
        need(subcell_edges>100,"fractional sprite must retain native subcell edges");
        std::cout<<"Ordinary GS points, lines, logical SCANMSK and fractional CT32 sprite: RGB matches at "
                 <<w<<'x'<<h<<'\n';
    }
}

void ordinary_feedback_pixels() {
    constexpr unsigned logical_w=640,logical_h=448;
    struct Sample { unsigned x,y,w,h; int dx16,dy16; bool linear; };
    // Both passes cross color boundaries written by the seed and the other
    // pass. The second samples the result of the first from its own snapshot.
    constexpr std::array samples{
        Sample{74,40,480,320,16*16,-14*16,false},
        Sample{181,63,258,233,-36,56,true},
    };
    unsigned frame=43601;
    for (const auto &[w,h]:{std::array{2560u,1440u},std::array{2557u,1439u}}) {
        for (unsigned format:{PSMCT24,PSMCT32}) {
            hw::scene_reset(); hw::scene_extent(w,h,logical_w,logical_h);
            auto seed=apron_state(0);
            seed.ctx[0].frame=(10u<<16)|(format<<24);
            apron_solid(seed,0,0,logical_w,logical_h,0,0x00251b11,true);
            auto expected=ordinary_scene_pixels(w,h,format,frame++);

            auto feedback=seed;
            feedback.prim=6|16|256;  // fixed-UV textured sprite, GS MODULATE
            auto &context=feedback.ctx[0];
            context.zbuf|=1ull<<32;context.test=0;
            context.tex0=(10ull<<14)|(std::uint64_t(format)<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34);
            feedback.texa=128;
            const auto paint=[&](const Sample &rect,int bottom16) {
                context.tex1=rect.linear ? 0x60 : 0;
                std::array<Vertex,2> vertices{};
                for (unsigned i=0;i<vertices.size();++i) {
                    auto &v=vertices[i];
                    const int x16=16*int(rect.x+i*rect.w);
                    const int y16=16*int(rect.y)+i*bottom16;
                    v.x=27648+x16;v.y=29184+y16;
                    v.u=x16+rect.dx16;v.v=y16+rect.dy16;
                    v.r=v.g=v.b=64;v.a=128;v.q=1;
                }
                ++g_setup_generation;
                draw(feedback,vertices.data(),vertices.size());
                flush_all();
            };

            // Cover the whole logical target with the same almost-touching
            // 32-row identity strips used by the original coverage probe.
            for (unsigned y=0;y<logical_h;y+=32) paint(Sample{0,y,logical_w,32,0,0,false},32*16-1);
            const auto half=[](unsigned rgba) { return (rgba&0xff000000u)|((rgba&0x00fefefeu)>>1); };
            for (auto &pixel:expected) pixel=half(pixel);
            const auto check=[&](std::string_view stage,const auto &actual) {
                for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
                    const auto at=std::size_t(y)*w+x;
                    const auto mask=format==PSMCT24 ? 0xffffffu : 0xffffffffu;
                    if ((actual[at]&mask)==(expected[at]&mask)) continue;
                    std::cerr<<stage<<" "<<w<<'x'<<h<<" CT"<<(format==PSMCT24 ? 24 : 32)
                             <<" sample "<<x<<','<<y<<" got "<<std::hex<<actual[at]
                             <<" expected "<<expected[at]<<std::dec<<'\n';
                    throw std::runtime_error("framebuffer feedback changed the ordered image");
                }
            };
            check("identity strips",ordinary_scene_pixels(w,h,format,frame++));

            apron_solid(seed,96,60,112,139,1,0x008f7395);
            apron_solid(seed,185,129,219,91,1,0x00d247a3);
            apron_solid(seed,409,214,111,98,1,0x003bbf7f);
            expected=ordinary_scene_pixels(w,h,format,frame++);
            for (const auto &rect:samples) {
                paint(rect,int(rect.h)*16);
                const auto source=expected;
                const auto source_pixel=[&](int x,int y) {
                    return source[std::size_t(std::clamp(y,0,int(h)-1))*w+std::clamp(x,0,int(w)-1)];
                };
                const auto edge=[](unsigned cell,unsigned extent,unsigned logical) {
                    return unsigned(std::ceil(double(cell)*extent/logical-.5));
                };
                const auto left=edge(rect.x,w,logical_w),right=edge(rect.x+rect.w,w,logical_w);
                const auto top=edge(rect.y,h,logical_h),bottom=edge(rect.y+rect.h,h,logical_h);
                // Coverage snaps to the first physical sample of each
                // logical cell. UV endpoints still refer to the authored
                // coordinates, so interpolate over these physical edges.
                for (unsigned y=top;y<bottom;++y) for (unsigned x=left;x<right;++x) {
                    const double u=(rect.x+rect.dx16/16. + (x+.5-left)*rect.w/(right-left))*w/logical_w;
                    const double v=(rect.y+rect.dy16/16. + (y+.5-top)*rect.h/(bottom-top))*h/logical_h;
                    const auto at=std::size_t(y)*w+x;
                    if (!rect.linear) {
                        expected[at]=half(source_pixel(int(std::floor(u)),int(std::floor(v))));
                        continue;
                    }
                    const int sx=int(std::floor(u-.5)),sy=int(std::floor(v-.5));
                    const double fx=u-.5-sx,fy=v-.5-sy;
                    const auto a=source_pixel(sx,sy), b=source_pixel(sx+1,sy);
                    const auto c=source_pixel(sx,sy+1), d=source_pixel(sx+1,sy+1);
                    unsigned rgba=0;
                    for (unsigned shift:{0u,8u,16u,24u}) {
                        const auto channel=[&](unsigned pixel) { return (pixel>>shift)&255u; };
                        const double top=channel(a)*(1-fx)+channel(b)*fx;
                        const double bottom=channel(c)*(1-fx)+channel(d)*fx;
                        rgba|=unsigned(std::floor(top*(1-fy)+bottom*fy+.5))<<shift;
                    }
                    expected[at]=half(rgba);
                }
            }
            check("translated point and bilinear snapshots",ordinary_scene_pixels(w,h,format,frame++));
            std::cout<<"Ordinary exact framebuffer feedback "<<w<<'x'<<h<<" CT"
                     <<(format==PSMCT24 ? 24 : 32)<<": identity strips, translated point and bilinear pixels\n";
        }
    }
}

void retained_target_pressure() {
    constexpr unsigned w=1280,h=720;
    constexpr auto mib=1ull<<20;
    const auto stat=[] {
        At1HalResourceCounts counts{};
        at1HalGetResourceCounts(g_device,&counts);
        return counts.textures;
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
    need(!live_textures.empty() && baseline_handles>=live_textures.size(),
        "HAL texture count includes the live retained targets");
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    hw::TextureDecoder decoder;
    need(decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables),"pressure alias decoder");
    const auto check_alias=[&](unsigned bp,unsigned bw,unsigned pixel) {
        // The latest scratch target wrote CT24 after a CT32 upload. Read it
        // through the shared texture decoder as CT32 after the overlay folded.
        const auto enc=at1HalBeginEncoding(g_device,nullptr);
        std::array<unsigned,60> setup{};
        setup[12]=bp*32;setup[13]=bw;setup[14]=PSMCT32;
        fmt_words(PSMCT32,setup[12],setup[13],setup.data()+25);
        const auto texture=decoder.decode(enc,setup.data(),hw::texture_import::epoch,hw::live::native_memory_bridge.sources());
        need(bool(texture),"pressure alias decode");
        const auto commands=at1HalEncoderFinish(enc,nullptr);
        at1HalSubmit(g_queue,1,&commands);
        at1HalCommandBufferRelease(commands);at1HalEncoderRelease(enc);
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
        at1HalDevicePoll(g_device,true,nullptr);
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
        const auto buf=make_buffer(std::uint64_t(w)*h*4,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));hw::scene_seal(buf,w*4);submit();
        std::vector<unsigned> color(w*h);
        need(read_replay_buffer(buf,color.size()*4,color.data()),"pressure display readback");
        at1HalBufferRelease(buf);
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
    const auto seed=[&](unsigned rgb=0x80603040u) {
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
        need(hw::append_authored_scene(hw::scene_attachment(),group),"canonical authored mesh");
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
    const auto read_color=[&](At1HalTexture tex) {
        const auto buffer=make_buffer(w*h*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=tex;
        auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=buffer; to.layout.bytesPerRow=w*4;
        const At1HalExtent3D size{w,h,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        const auto commands=at1HalEncoderFinish(encoder,nullptr);
        at1HalSubmit(g_queue,1,&commands);
        at1HalCommandBufferRelease(commands);at1HalEncoderRelease(encoder);
        std::array<unsigned,w*h> out{};
        need(read_replay_buffer(buffer,sizeof out,out.data()),"motion color readback");
        at1HalBufferRelease(buffer);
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
    auto td=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size={w,h,1}; td.format=s::Painter::color_format;
    td.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst|At1HalTextureUsage_StorageBinding;
    const auto out=at1HalDeviceCreateTexture(g_device,&td);
    td.format=s::Painter::depth_format; td.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst;
    const auto depth=at1HalDeviceCreateTexture(g_device,&td);
    const auto target=s::HeldSceneTarget::retain(left->target->layout(),UINT64_MAX,out,depth,0xffffff);
    need(bool(target),"independent intermediate target");
    const auto encode=[&](auto record) {
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        need(record(encoder),"actual producer replay refused");
        const auto cmd=at1HalEncoderFinish(encoder,nullptr);
        at1HalSubmit(g_queue,1,&cmd);
        at1HalCommandBufferRelease(cmd); at1HalEncoderRelease(encoder);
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

    at1HalTextureRelease(depth);at1HalTextureRelease(out);
    hw::scene_motion_capture(false);
    std::cout<<"Complete authored source: exact source seal and ordered foreground coverage across submissions\n";
}

void world_qmap_motion_regression(float x_scale,std::uint64_t first,bool world_fan=false,bool panorama=false,bool replacement=false,bool affine=false,unsigned discrete=0,int model_program=-1,unsigned particle=0,bool verify_held_source=false) {
    using namespace scene_source;
    namespace scene=::at1::wgpu_scene;
    const bool modeled=model_program>=0,skinned=model_program==5;
    // The affine case uses distinct immutable tints, so consecutive arena
    // uploads cannot accidentally hide per-instance camera writes.
    const unsigned instances=affine ? 8u : 1u;
    const auto tint_for=[](unsigned i) {return 0x80808080u^(128u*(i&1u))^(0x4000u*(i&2u))^(0x200000u*(i&4u));};
    const unsigned w=panorama ? 640 : 128;
    constexpr unsigned h=80,tbp=0x2200;
    const auto old_width=g_dense_logical_w,old_height=g_dense_logical_h;
    const auto old_aspect=g_hardware_scene_aspect;
    const auto old_wide=g_hardware_scene_wide;
    if(panorama) {
        g_dense_logical_w=w;g_dense_logical_h=h;
        g_hardware_scene_aspect=::at1::camera::wide_aspect;g_hardware_scene_wide=true;
    }

    const auto source=[panorama,affine,particle](double t) {
        Qmap q{};
        q.version=qmap_version;q.kind=qmap_quad;
        q.anchor={-8.375f,1.125f,42.f,1.f};
        const float slope=affine ? 2.f : 1.f;
        q.local={Vector{-11,-8,0,1},Vector{11,-8,slope,1},Vector{-11,8,0,1},Vector{11,8,slope,1}};
        if(panorama)q.local={Vector{-120,-8,0,1},Vector{120,-8,0,1},Vector{-120,8,0,1},Vector{120,8,0,1}};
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
        if(particle) {
            q.kind=particle==1 ? qmap_rectangle : qmap_quad;
            q.local={Vector{-1,-1,0,1},Vector{1,-1,0,1},Vector{-1,1,0,1},Vector{1,1,0,1}};
            q.anchor={std::lerp(-8.375f,-5.125f,float(t)),std::lerp(1.125f,-.625f,float(t)),
                std::lerp(42.f,45.75f,float(t)),1};
            if(particle==4) {
                // An exact raw camera publication can be held independently
                // of moving particles even when it has no authored pose.
                c.axes={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0}};
                c.eye={0,0,0,1};c.bias_zoom={0,0,1,0};
                c.view={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0},Vector{0,0,0,1}};
                c.projection[0][1]=.3125f;c.projection[3][0]=2.125f;
            }
        }
        return q;
    };
    auto geometry=std::make_shared<WorldGeometry>();
    geometry->revision=1;geometry->count=4;
    geometry->topology=world_fan ? WorldTopology::fan : WorldTopology::strip;
    if(discrete)geometry->topology=discrete==1 ? WorldTopology::points : discrete==2 ? WorldTopology::lines : WorldTopology::line_strip;
    const auto local=source(0).local;
    for(unsigned i=0;i<4;++i) {
        const auto j=world_fan ? std::array{0u,1u,3u,2u}[i] : i;
        const auto divisor=world_fan ? 32.f : 16.f;
        geometry->vertices[i]={local[j],{float(4+(j%2)*23)/divisor,float(5+(j/2)*23)/divisor},
            world_fan ? 0x80808080u : 118u|(111u<<8)|(126u<<16)|(87u<<24),world_fan ? 255.f : 231.f};
        if(discrete)geometry->vertices[i].rgba=(118+i*21u)|((111-i*17u)<<8)|((126+i*13u)<<16)|((87+i*9u)<<24);
    }
    if(particle==1) {
        geometry->topology=WorldTopology::rectangle;geometry->count=2;
        geometry->vertices[1]=geometry->vertices[3];
    }
    auto uv_geometry=std::make_shared<WorldGeometry>();
    uv_geometry->revision=1;uv_geometry->count=1;uv_geometry->topology=WorldTopology::points;
    uv_geometry->vertices[0]={{2.25f,-1.5f,4,1},{64,32},0x80808080u};
    const auto multiply=[](const Matrix &matrix,const Vector &value) {
        Vector result;
        for(unsigned row=0;row<4;++row) {
            result[row]=matrix[0][row]*value[0];
            for(unsigned column=1;column<4;++column)result[row]+=matrix[column][row]*value[column];
        }
        return result;
    };
    const auto model_state=[&](const Qmap &q,Matrix &model) {
        auto p=std::make_shared<WorldModelState>();
        p->program=unsigned(model_program);
        for(unsigned column=0;column<4;++column)p->camera[column]=multiply(q.camera.projection,q.camera.view[column]);
        p->normal={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0},Vector{0,0,0,1}};
        p->lights={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0}};
        p->light_color={Vector{.4f,.15f,.25f,0},Vector{.2f,.5f,.1f,0},Vector{.1f,.2f,.6f,0},Vector{.125f,.0625f,.09375f,0}};
        p->clip={1,1,0,300};
        if(model_program==1) {p->light_color={};p->light_color[3]={1,1,1,0};}
        if(model_program==4) {p->coefficients[2]={118,111,126,0};p->coefficients[0][3]=87;}
        model[3][0]+=q.camera.eye[0]*.25f;model[3][1]-=q.camera.eye[1]*.25f;
        for(unsigned i=0;i<4;++i) {
            const auto angle=.12f+float(i)*.17f;
            const auto c=std::cos(angle),s=std::sin(angle);
            p->blend[i]={Vector{c,0,-s,0},Vector{0,1,0,0},Vector{s,0,c,0},q.anchor};
            p->blend[i][3][0]+=float(i)-1.5f+q.camera.eye[0]*(float(i)+1)*.125f;
            p->blend[i][3][1]-=q.camera.eye[1]*float(i)*.125f;
        }
        return p;
    };
    if(modeled) {
        float residual=1;Vector prefix{};
        for(unsigned i=0;i<4;++i) {
            auto &v=geometry->vertices[i];
            v.uv={v.uv[0]*.5f,v.uv[1]*.5f};
            v.extra={118.f+float(i)*9,111.f-float(i)*7,126.f+float(i)*11,87.f+float(i)*5};
            v.normal={.25f,.375f,.8125f,0};
            if(!skinned)continue;
            const Vector weights{float(i+1)/32.f,3.f/16.f,1.f/8.f,float(4-i)/32.f};
            v.local[3]=weights[0];v.normal[3]=weights[1];v.q=weights[2];v.uv_w=weights[3];
            v.normal_residual=residual;v.normal_prefix=prefix;
            const auto remain=1.f-(((weights[0]+weights[1])+weights[2])+weights[3]);
            residual*=remain;
            for(unsigned j=0;j<4;++j)prefix[j]=prefix[j]*remain+weights[j];
        }
        if(model_program==4) {geometry->guard_count=2;geometry->guard_previous={Vector{1500,0,0,1},Vector{0,0,0,1}};}
        if(model_program==1)geometry->vertices[3].local={-15,-8,0,1};
    }
    hw::scene_reset(); hw::scene_extent(w,h,w,h,true,x_scale);
    const std::array<unsigned,4> texels{0x80487c1fu,0x80675492u,0x80309f52u,0x80f04b82u};
    std::shared_ptr<::at1::hd::Image> image;
    if(replacement) {
        image=std::make_shared<::at1::hd::Image>();
        image->width=image->height=2;image->format=4;
        image->blocks=std::vector<unsigned>(texels.begin(),texels.end());
    }
    apron_upload(tbp,1,PSMCT32,2,2,texels.data(),sizeof texels);
    flush_all(); submit();
    hw::scene_motion_capture(true);
    const auto layout=authored_scene::layout.load();
    const auto frame=[&](std::uint64_t token,const Qmap &q,bool claimed,double time=0) {
        hw::scene_motion_audit(token);
        auto ground=state(0,PSMCT24);
        ground.ctx[0].frame=std::uint64_t(w/64)<<16|std::uint64_t(PSMCT24)<<24;
        ground.ctx[0].scissor=(std::uint64_t(w-1)<<16)|(std::uint64_t(h-1)<<48);
        ground.ctx[0].zbuf=0x0a000080u;
        ground.ctx[0].test=0x30000;
        auto bg=make_sprite({0,0,double(w),h},0x80603040u);
        bg[0].z=bg[1].z=900;
        auto back=ground; back.ctx[0].frame|=0x8cu;
        queue_state(back,bg,0); submit();
        queue_state(ground,bg,0); submit();
        auto field=ground;
        field.prim=world_fan ? 0x75u : 0x174u;
        if(particle==1)field.prim=0x176u;
        if(discrete)field.prim=0x178u+(discrete-1u);
        if(modeled)field.prim=discrete ? 0x58u+discrete-1u : 0x5cu; // lit, textured Gouraud; these banks have no FGE
        field.fogcol=0x005f9182u;
        auto &c=field.ctx[0];
        c.xyoffset=(std::uint64_t(2048-h/2)<<36)|(std::uint64_t(2048-w/2)<<4);
        c.tex0=tbp|(1ull<<14)|(1ull<<26)|(1ull<<30)|(1ull<<34);
        c.tex1=1u<<5;
        c.alpha=0x44u|(128ull<<32);
        c.test=0x50000u;
        std::array<Reg128,4> corners{};
        Matrix model{{{1,0,0,0},{0,1,0,0},{0,0,1,0},q.anchor}};
        WorldParticleState particle_state;
        if(particle) {
            const auto t=float(time);
            model={Vector{1.125f,0,0,0},Vector{0,.875f,0,0},Vector{0,0,1.0625f,0},
                Vector{std::lerp(1.125f,2.75f,t),std::lerp(.625f,-.125f,t),1.75f,1}};
            particle_state.translation={std::lerp(2.375f,3.625f,t),std::lerp(-1.625f,-.75f,t),.3125f,1};
            const auto sine=[](float cosine,bool negative) {
                std::uint32_t fcr=0;
                const auto square=fp::ee::mul(fcr,std::bit_cast<unsigned>(cosine),std::bit_cast<unsigned>(cosine));
                auto result=fp::sqrt(fp::ee::sub(fcr,fp::kOne,square));
                if(negative)result^=fp::kSign;
                return std::bit_cast<float>(result);
            };
            const float c0=-.94222234f,c1=-.90407214f,s0=sine(c0,false),s1=sine(c1,true);
            auto cosine=c0,sinus=s0;
            if(time==1) {cosine=c1;sinus=s1;}
            else if(time>0) {
                const auto angle0=std::atan2(double(s0),double(c0)),angle1=std::atan2(double(s1),double(c1));
                const auto angle=angle0+std::remainder(angle1-angle0,2*std::acos(-1.0))*time;
                cosine=float(std::cos(angle));sinus=float(std::sin(angle));
            }
            particle_state.extent_rotation={std::lerp(300.375f,382.625f,t),std::lerp(210.625f,165.375f,t),cosine,sinus};
            if(particle==3)particle_state.camera_transform={Vector{.984375f,0,-.1760848f,0},Vector{0,1,0,0},
                Vector{.1760848f,0,.984375f,0},Vector{std::lerp(.75f,1.125f,t),-.375f,.625f,1}};
        }
        const auto program=modeled ? model_state(q,model) : nullptr;
        if(model_program==8) {
            auto producer=std::make_shared<WorldModelState>(*program);producer->program=7;
            auto expression=std::make_shared<WorldUvExpression>();
            expression->kind=WorldUvExpression::Kind::stq;
            expression->frame=token;expression->lifetime=first;expression->instance=first+0x100000000ull;
            expression->resource=first|0x5500000000000000ull;expression->geometry=uv_geometry;
            expression->camera=q.camera;expression->model=model;expression->program=producer;
            program->uv=std::make_shared<WorldUvValue>();program->uv->frame=token;program->uv->source=expression;
        }
        if(world_fan && !panorama) {
            std::array<Reg128,4> view,projection,chart;
            std::memcpy(view.data(),q.camera.view.data(),64);
            std::memcpy(projection.data(),q.camera.projection.data(),64);
            std::memcpy(chart.data(),model.data(),64);
            for(auto &column:chart)column=field_camera::source_product(view,column);
            for(auto &column:chart)column=field_camera::source_product(projection,column);
            for(unsigned i=0;i<4;++i) {
                Reg128 local;std::memcpy(&local,q.local[i].data(),16);
                corners[i]=field_camera::fixed_corner(field_camera::source_product(chart,local));
            }
        } else if(!particle)need(field_camera::qmap_corners(q,corners),"original Qmap projector");
        std::array<Vertex,4> v{};
        for (unsigned i=0;i!=4;++i) {
            const auto &p=corners[i];
            v[i].x=p.w[0]; v[i].y=p.w[1]; v[i].z=std::max(0,std::int32_t(p.w[2]));
            v[i].u=4+(i%2)*23; v[i].v=5+(i/2)*23;
            v[i].r=118; v[i].g=111; v[i].b=126; v[i].a=87; v[i].f=231;
            if(discrete) {v[i].r+=i*21;v[i].g-=i*17;v[i].b+=i*13;v[i].a+=i*9;}
            if(world_fan) {
                v[i].q=1.f/float(std::int32_t(p.w[3]));
                v[i].s=(float(v[i].u)/32.f)*v[i].q;
                v[i].t=(float(v[i].v)/32.f)*v[i].q;
            }
        }
        if(particle) {
            // Independent original source order: camera/optional attached
            // view, emitter translation, model, pre-step center; only then
            // reciprocal-W extents, EE rotation and the VU final addition.
            using Columns=std::array<Reg128,4>;
            const auto columns=[](const Matrix &m) {Columns out;std::memcpy(out.data(),m.data(),64);return out;};
            const auto compose=[](const Columns &a,Columns b) {
                for(auto &column:b)column=field_camera::source_product(a,column);
                return b;
            };
            Matrix translation{{{1,0,0,0},{0,1,0,0},{0,0,1,0},particle_state.translation}};
            const auto view=compose(columns(q.camera.view),columns(particle_state.camera_transform));
            const auto chart=compose(compose(compose(columns(q.camera.projection),view),columns(translation)),columns(model));
            Reg128 center;std::memcpy(&center,q.anchor.data(),16);
            center=field_camera::source_product(chart,center);
            const auto reciprocal=fp::div(fp::kOne,center.w[3]);need(!reciprocal.invalid,"particle reference W");
            for(unsigned axis=0;axis<3;++axis)center.w[axis]=fp::mul(center.w[axis],reciprocal.value);
            const auto &p=particle_state.extent_rotation;
            const auto hx=fp::mul(std::bit_cast<unsigned>(p[0]),reciprocal.value);
            const auto hy=fp::mul(std::bit_cast<unsigned>(p[1]),reciprocal.value);
            std::uint32_t fcr=0;
            const auto mul=[&](float a,unsigned b) {return fp::ee::mul(fcr,std::bit_cast<unsigned>(a),b);};
            const auto add=[&](unsigned a,unsigned b) {return fp::ee::add(fcr,a,b);};
            const auto sub=[&](unsigned a,unsigned b) {return fp::ee::sub(fcr,a,b);};
            const auto cx=mul(p[2],hx),cy=mul(p[2],hy),sx=mul(p[3],hx),sy=mul(p[3],hy);
            const std::array<std::array<unsigned,2>,4> delta=particle==1 ?
                std::array<std::array<unsigned,2>,4>{{{hx^fp::kSign,hy^fp::kSign},{hx,hy^fp::kSign},{hx^fp::kSign,hy},{hx,hy}}} :
                std::array<std::array<unsigned,2>,4>{{{sub(sy,cx),sub(sx^fp::kSign,cy)},{add(cx,sy),sub(sx,cy)},
                    {sub(cx^fp::kSign,sy),sub(cy,sx)},{sub(cx,sy),add(sx,cy)}}};
            for(unsigned i=0;i<4;++i) {
                v[i].x=fp::to_fixed(fp::add(center.w[0],delta[i][0]),4)&65535u;
                v[i].y=fp::to_fixed(fp::add(center.w[1],delta[i][1]),4)&65535u;
                v[i].z=(fp::to_fixed(center.w[2],4)>>4)&0xffffffu;
            }
        }
        if(program) {
            // Independent original-order skinning: normal state recurs from
            // the previous vertex; this does not use the native prefix form.
            auto normal=program->normal;
            for(unsigned i=0;i<4;++i) {
                const auto &a=geometry->vertices[i];
                const Vector weights{a.local[3],a.normal[3],a.q,a.uv_w};
                const float remaining=1.f-(((weights[0]+weights[1])+weights[2])+weights[3]);
                Matrix blend;
                for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row) {
                    float value=program->blend[0][column][row]*weights[0];
                    for(unsigned j=1;j<4;++j)value+=program->blend[j][column][row]*weights[j];
                    blend[column][row]=value;
                    if(column<3)normal[column][row]=normal[column][row]*remaining+value;
                }
                auto local=a.local;local[3]=1;
                const auto original=multiply(model,local),weighted=multiply(blend,local);
                Vector world;
                for(unsigned j=0;j<3;++j)world[j]=weighted[j]+original[j]*remaining;
                world[3]=1;
                const auto clip=multiply(program->camera,skinned ? world : original);
                const auto reciprocal=1.f/clip[3];
                auto &dst=v[i];
                dst.x=std::uint32_t(std::int32_t(std::trunc(clip[0]*reciprocal*16)))&65535u;
                dst.y=std::uint32_t(std::int32_t(std::trunc(clip[1]*reciprocal*16)))&65535u;
                dst.z=(std::uint32_t(std::int32_t(std::trunc(clip[2]*reciprocal*16)))>>4)&0xffffffu;
                dst.s=a.uv[0]*reciprocal;dst.t=a.uv[1]*reciprocal;dst.q=reciprocal;dst.f=0;
                if(model_program==8) {
                    Matrix chart;
                    for(unsigned j=0;j<4;++j)chart[j]=multiply(program->camera,model[j]);
                    const auto previous=multiply(chart,uv_geometry->vertices[0].local);
                    dst.s=(a.uv[0]+64.f/previous[3])*reciprocal;
                    dst.t=(a.uv[1]+32.f/previous[3])*reciprocal;
                }
                auto n=a.normal;n[3]=0;
                const auto lit=multiply(normal,n);
                std::array<unsigned,4> color;
                for(unsigned j=0;j<3;++j) {
                    float light=program->light_color[0][j]*std::max(0.f,lit[0]);
                    for(unsigned k=1;k<3;++k)light+=program->light_color[k][j]*std::max(0.f,lit[k]);
                    light=std::min(1.f,light+program->light_color[3][j]);
                    color[j]=unsigned(std::trunc(light*a.extra[j]))&255u;
                }
                color[3]=unsigned(a.extra[3])&255u;
                if(model_program==4)color={118,111,126,87};
                if(model_program==8)for(unsigned j=0;j<4;++j)color[j]=unsigned(std::trunc(a.extra[j]))&255u;
                dst.r=color[0];dst.g=color[1];dst.b=color[2];dst.a=color[3];
            }
        }
        if (claimed) {
            if(program && program->uv) {
                emit_all();hw::scene_position(g_commands.size());hw::scene_world_uv_prepare(program->uv);
            }
            WorldDraw object;
            object.resource=object.instance=first;
            object.lifetime=first;object.frame=token;object.geometry=geometry;
            object.source=q;object.tex0=c.tex0;object.prim=field.prim;
            if(particle) {object.space=WorldSpace::particle;object.particle=particle_state;object.model=model;}
            if(program) {object.program=program;object.space=WorldSpace::world;object.model=model;}
            if(world_fan) {
                if(!panorama){object.space=WorldSpace::world;object.model=model;}
                object.tint=118u|(111u<<8)|(126u<<16)|(87u<<24);object.fog=231;
                object.extend_left=panorama;
            }
            if(image) {
                emit_all();
                hw::SceneWorldDraw native;
                native.object=object;
                make_setup(field,field.prim,native.setup.data());make_mip(field,field.prim,native.mipmaps.data());
                native.xy_offset={unsigned(c.xyoffset&65535u),unsigned((c.xyoffset>>32)&65535u)};
                native.replacement=image;native.replacement_rect={0,0,2,2};native.replacement_generation=1;
                note_clut_setup(native.setup.data());hw::scene_position(g_commands.size());hw::scene_world_draw(native);
            } else for(unsigned i=0;i<instances;++i) {
                object.instance=first+i;
                if(affine)object.tint=tint_for(i);
                draw_world_geometry(field,object);
            }
        } else if(particle==1) {
            const std::array diagonal{v[0],v[3]};draw(field,diagonal.data(),2);
        } else if(discrete) {
            if(discrete==1)for(unsigned i=model_program==4 ? 2 : 0;i<4;++i)draw(field,v.data()+i,1);
            else for(unsigned i=0;i<3;i+=discrete==2 ? 2 : 1)draw(field,v.data()+i,2);
        } else if(panorama) {
            std::array fan{v[0],v[1],v[3],v[2]};
            for(auto &corner:fan){corner.r=118;corner.g=111;corner.b=126;corner.a=87;}
            const auto render_fan=[&] {
                emit_all();
                std::array<unsigned,kSetupWords> setup{};
                std::array<unsigned,kMipWords> mips{};
                make_setup(field,field.prim,setup.data());make_mip(field,field.prim,mips.data());
                std::vector<unsigned> triangles;
                for(unsigned i=1;i<3;++i) {
                    const std::array corners{fan[0],fan[i],fan[i+1]};
                    std::array<unsigned,kPrimWords> record{};
                    int box[4]{};
                    need(prim_setup::triangle_scalar(record.data(),box,corners.data(),
                        int(c.xyoffset&65535u),int((c.xyoffset>>32)&65535u),float(g_scale),
                        setup[10],setup[11],(field.prim&0x100u)!=0,(field.prim&8u)!=0),
                        "independent panorama triangle");
                    triangles.insert(triangles.end(),record.begin(),record.end());
                }
                hw::SceneBatch batch{};
                batch.prims=triangles.data();batch.prim_count=triangles.size()/kPrimWords;
                batch.setups=setup.data();batch.setup_count=1;
                batch.fbp=setup[1];batch.fbw=setup[2];batch.fpsm=setup[3];
                batch.zbp=setup[5];batch.zpsm=setup[6];batch.zte=batch.zwrite=true;
                batch.maxy=h-1;batch.frame=token;batch.mipmaps=mips;
                note_clut_setup(setup.data());hw::scene_position(g_commands.size());
                hw::scene_batch(batch,false,~0u,{});
            };
            render_fan();
            const auto edge=v[0].x,right=v[1].x,origin=unsigned(c.xyoffset&65535u);
            const bool reflected=edge<origin && origin-edge<(640u*16+5)/6 && right>origin && 2u*edge>=right &&
                v[2].x==edge && v[3].x==right && v[0].y==v[1].y && v[2].y==v[3].y && v[0].y<v[2].y;
            need(reflected,"panorama control must expose the authored side");
            for(auto &corner:fan)corner.x=2u*edge-corner.x;
            render_fan();
        } else if(world_fan) {
            for(const auto indices:{std::array{0u,1u,3u},std::array{0u,3u,2u}}) {
                const std::array triangle{v[indices[0]],v[indices[1]],v[indices[2]]};
                draw(field,triangle.data(),3);
            }
        } else for(unsigned instance=0;instance<instances;++instance) {
            auto vertices=v;
            if(affine) {
                const auto tint=tint_for(instance);
                for(auto &v:vertices) {
                    v.r*=bool(tint&0x80u);v.g*=bool(tint&0x8000u);v.b*=bool(tint&0x800000u);
                }
            }
            for(unsigned i=0;i<(model_program==1 ? 1u : 2u);++i) draw(field,vertices.data()+i,3);
        }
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
        const auto picture=hw::scene_picture({0,w/64,PSMCT24,0,0,w,h,0,false,false,token,false,true,true},true,true);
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
    const auto read_color=[&](At1HalTexture t) {
        const auto buf=make_buffer(w*h*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=t;
        auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buf;to.layout.bytesPerRow=w*4;
        const At1HalExtent3D size{w,h,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        const auto cmds=at1HalEncoderFinish(encoder,nullptr);
        at1HalSubmit(g_queue,1,&cmds);
        at1HalCommandBufferRelease(cmds);at1HalEncoderRelease(encoder);
        std::vector<unsigned> words(w*h);
        need(read_replay_buffer(buf,words.size()*sizeof(unsigned),words.data()),"Qmap color readback");
        at1HalBufferRelease(buf);return words;
    };
    const auto mesh_before=world_mesh_allocations,bytes_before=world_mesh_bytes,texture_before=world_texture_allocations;
    if(model_program==8) {
        hw::scene_world_prepare({first,first,geometry});

        hw::scene_world_prepare({first,first,geometry});

    }
    const auto [left,left_pose,left_z]=frame(first,source(0),true);


    const auto mesh_uploaded=world_mesh_allocations,material_uploaded=world_material_allocations;
    const auto uploaded_camera=world_camera_writes,uploaded_object=world_parameter_writes;
    if (verify_held_source) {
        hw::scene_motion_audit(first+1);
        const auto picture=hw::scene_picture({0,w/64,PSMCT24,0,0,w,h,0,false,false,first+1,false,true,true},true,true);
        auto held=hw::scene_seal_texture();
        need(picture.width==w && bool(held) && !held.motion_candidate,
             "world hold did not publish the retained source");
        submit();
        need(read_color(held.color)==read_color(left.color),"world hold changed the retained source pixels");
        need(!hw::take_scene_motion(first+1,layout),"world hold invented a pose");
        hw::scene_extent(w,h,w,h,true,x_scale);
    }
    const auto right_token=first+1+verify_held_source;
    const auto [right,right_pose,right_z]=frame(right_token,source(1),true,1);
    if (verify_held_source) need(right_pose && right_pose->held_world_source==first+1,
        "next world pose lost its intervening immutable color proof");


    need(left_pose && right_pose && left_pose->scene && right_pose->scene &&
        left_pose->scene->moves_to(*right_pose->scene),"no persistent Qmap scene states");
    const auto rgba_a=read_color(left.color),rgba_b=read_color(right.color);
    need(rgba_a!=rgba_b && left_z!=right_z,"Qmap source images were stationary");
    const auto make=[&](At1HalTextureFormat fmt,At1HalTextureUsage usage) {
        auto d=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;d.size={w,h,1};
        d.format=fmt;d.usage=usage;return at1HalDeviceCreateTexture(g_device,&d);
    };
    const auto out=make(scene::Painter::color_format,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|
        At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst|At1HalTextureUsage_StorageBinding);
    const auto z=make(scene::Painter::depth_format,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|
        At1HalTextureUsage_CopyDst);
    const auto target=scene::HeldSceneTarget::retain(left_pose->target->layout(),UINT64_MAX-2,out,z,0xffffff,x_scale);
    need(bool(target),"world Qmap motion output");
    ApronDepthProbe probe;
    unsigned n=0;
    for (const auto sample:{::at1::scene_motion::Sample{1,4},{1,2},{3,4},{23,61}}) {
        const auto enc=at1HalBeginEncoding(g_device,nullptr);
        need(left_pose->scene->record_to(*right_pose->scene,sample,enc,*target),"GPU Qmap camera sample");
        const auto cmd=at1HalEncoderFinish(enc,nullptr);
        at1HalSubmit(g_queue,1,&cmd);at1HalCommandBufferRelease(cmd);at1HalEncoderRelease(enc);
        const auto rgba=read_color(out);
        const auto depth=probe.read(target->views().depth,w,h);
        const auto [reference,unused,expected_z]=frame(right_token+1+n++,source(sample.alpha()),false,sample.alpha());
        const auto expected_rgba=read_color(reference.color);
        if(rgba!=expected_rgba || depth!=expected_z) {
            unsigned color_changes=0,z_changes=0,shown=0;
            for(unsigned p=0;p<w*h;++p) {
                color_changes+=rgba[p]!=expected_rgba[p];z_changes+=depth[p]!=expected_z[p];
                if((rgba[p]!=expected_rgba[p] || depth[p]!=expected_z[p]) && shown++<8)
                    std::cerr<<"world mismatch "<<p%w<<','<<p/w<<" rgba="<<std::hex<<rgba[p]<<'/'<<expected_rgba[p]
                        <<" z="<<depth[p]<<'/'<<expected_z[p]<<std::dec<<'\n';
            }
            std::cerr<<"world differences rgba="<<color_changes<<" depth="<<z_changes<<" alpha="<<sample.alpha()<<'\n';
        }
        need(rgba==expected_rgba && depth==expected_z,"Qmap GPU sample differs from independent source camera/raster");
        need(rgba!=rgba_a && rgba!=rgba_b,"Qmap sample repeated a source image");
    }
    const auto [control_a,unused_a,control_z_a]=frame(right_token+5,source(0),false);
    const auto [control_b,unused_b,control_z_b]=frame(right_token+6,source(1),false,1);
    const auto control_rgba_a=read_color(control_a.color),control_rgba_b=read_color(control_b.color);
    if(control_rgba_a!=rgba_a || control_rgba_b!=rgba_b || control_z_a!=left_z || control_z_b!=right_z) {
        unsigned ca=0,cb=0,za=0,zb=0,shown=0;
        for(unsigned p=0;p<w*h;++p) {
            ca+=control_rgba_a[p]!=rgba_a[p];cb+=control_rgba_b[p]!=rgba_b[p];
            za+=control_z_a[p]!=left_z[p];zb+=control_z_b[p]!=right_z[p];
            if((control_z_a[p]!=left_z[p] || control_z_b[p]!=right_z[p] || control_rgba_a[p]!=rgba_a[p] ||
                control_rgba_b[p]!=rgba_b[p]) && shown++<5)
                std::cerr<<"world endpoint "<<p%w<<','<<p/w<<" rgba_a="<<std::hex<<rgba_a[p]<<'/'<<control_rgba_a[p]
                    <<" rgba_b="<<rgba_b[p]<<'/'<<control_rgba_b[p]<<" za="<<left_z[p]<<'/'<<control_z_a[p]
                    <<" zb="<<right_z[p]<<'/'<<control_z_b[p]<<std::dec<<'\n';
        }
        std::cerr<<"world endpoint differences rgba="<<ca<<'/'<<cb<<" depth="<<za<<'/'<<zb<<'\n';
    }
    need(control_rgba_a==rgba_a && control_rgba_b==rgba_b &&
        control_z_a==left_z && control_z_b==right_z,"native Qmap changed an original endpoint");

    const auto record=[&](::at1::scene_motion::Sample sample,bool queued=true) {
        const auto enc=at1HalBeginEncoding(g_device,nullptr);
        need(left_pose->scene->record_to(*right_pose->scene,sample,enc,*target),"resident scene sample");
        const auto command=at1HalEncoderFinish(enc,nullptr);
        if(queued)at1HalSubmit(g_queue,1,&command);
        at1HalCommandBufferRelease(command);at1HalEncoderRelease(enc);
    };
    if(modeled && model_program==1) {
        const auto queued_pose=world_parameter_writes,queued_model=world_model_writes;
        const auto previous_copies=replay_uniform_copies;
        capture_replay_uniform=true;
        for(bool submitted:{false,true}) {
            record({1,2},submitted);
            std::array<std::uint32_t,4> words{};
            need(captured_replay_uniform && read_replay_buffer(captured_replay_uniform,sizeof(words),words.data()),
                "replay uniform cancellation readback");
            need(std::ranges::any_of(words,[](auto value) {return value!=0;})==submitted,
                "unsubmitted replay changed the queue or submitted replay lost its exact copy");
            at1HalBufferRelease(std::exchange(captured_replay_uniform,nullptr));
        }
        capture_replay_uniform=false;

        std::cout<<"Dropped World replay left its uniform buffer at zero on the next real queue submission.\n";
    }
    record({1,2});
    const auto unchanged_writes=world_parameter_writes;
    const auto unchanged_model_writes=world_model_writes,unchanged_camera_writes=world_camera_writes;
    record({1,2});



    const auto begin=std::chrono::steady_clock::now();
    const auto writes_before=world_parameter_writes,object_bytes_before=world_parameter_bytes;
    const auto model_writes_before=world_model_writes,camera_writes_before=world_camera_writes;
    const auto copies_before=replay_uniform_copies,copy_bytes_before=replay_uniform_bytes;
    for(unsigned i=1;i<33;++i) record({i,33});
    const auto micros=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count()/32.;





    std::cout<<"Resident world: "<<world_mesh_bytes-bytes_before<<" immutable bytes once; 32 visual samples, "
        <<world_parameter_bytes-object_bytes_before+(world_model_writes-model_writes_before)*640+
          (world_camera_writes-camera_writes_before)*128<<" queued parameter bytes, "
        <<replay_uniform_bytes-copy_bytes_before<<" encoder-copy bytes, 0 geometry bytes; record+submit "
        <<micros<<" us/sample.\n";
    if(affine) std::cout<<"Shared camera: "<<instances<<" stationary Qmap instances, "<<world_camera_writes-camera_writes_before
        <<" camera writes and "<<world_parameter_writes-writes_before<<" object writes over 32 visual poses.\n";
    const auto stable_writes=world_parameter_writes;
    const auto stable_uv_writes=world_uv_writes,stable_uv_dispatches=world_uv_dispatches;
    const auto stable_model_writes=world_model_writes;
    const auto [held,held_pose,held_z]=frame(first+100,source(1),true,1);


    geometry=std::make_shared<WorldGeometry>(*geometry);
    ++geometry->revision;geometry->vertices[0].rgba^=1u;
    const auto [changed,changed_pose,changed_z]=frame(first+101,source(1),true,1);

    hw::scene_world_retire_range(std::uint32_t(first),1);
    const auto [reloaded,reloaded_pose,reloaded_z]=frame(first+102,source(1),true,1);

    // Outstanding frame leases must survive a location/resource unload.
    record({1,2});
    need(read_color(out)!=rgba_a && read_color(out)!=rgba_b,
        "retiring a resource invalidated a retained visual frame");
    at1HalTextureRelease(z);at1HalTextureRelease(out);
    hw::scene_motion_capture(false);
    std::cout<<(particle ? "Resident particle center/size/rotation" : skinned ? "Resident HiP skin and lighting" : modeled ? "Resident HiP source clip guard" : discrete ? "GPU logical cells" : replacement ? "Resident DDS material" : panorama ? "Reflected panorama" : world_fan ? "World STQ fan" : "Qmap local strip")
             <<": exact source controls and four intermediate poses (RGBA and depth), projection "
             <<x_scale<<'\n';
    g_dense_logical_w=old_width;g_dense_logical_h=old_height;
    g_hardware_scene_aspect=old_aspect;g_hardware_scene_wide=old_wide;
}

void actor_cel_motion_regression(bool ordinary,bool dialogue=false) {
    namespace s=::at1::wgpu_scene;
    namespace a=::ps2::at1_scene_capture::actor_scene;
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
    const auto read_color=[&](At1HalTexture texture) {
        const auto buf=make_buffer(w*h*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const auto enc=at1HalBeginEncoding(g_device,nullptr);
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=texture;
        auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buf;to.layout.bytesPerRow=w*4;
        const At1HalExtent3D extent{w,h,1};
        at1HalEncoderCopyTextureToBuffer(enc,&from,&to,&extent);
        const auto commands=at1HalEncoderFinish(enc,nullptr);
        at1HalSubmit(g_queue,1,&commands);
        at1HalCommandBufferRelease(commands);at1HalEncoderRelease(enc);
        std::vector<unsigned> pixels(w*h);
        need(read_replay_buffer(buf,pixels.size()*4,pixels.data()),"actor cel color readback");
        at1HalBufferRelease(buf);
        return pixels;
    };
    auto ink_state=gs;
    ink_state.ctx[0].xyoffset=std::uint64_t(1728*16)|(std::uint64_t(1824*16)<<32);
    const auto draw_dialogue=[&](unsigned reveal) {
        ::at1::native_ui::Canvas canvas;
        canvas.x=18;canvas.y=14;canvas.width=12;canvas.height=2;canvas.raster_scale=4;
        const auto stride=canvas.width*canvas.raster_scale;
        canvas.rgba.resize(stride*canvas.height*canvas.raster_scale);
        for (std::size_t at=0;at<canvas.rgba.size();++at) {
            const auto column=at%stride;
            const auto row=at/stride;
            if (column>=reveal*20 || (row+column)%4==0) continue;
            canvas.rgba[at]=reveal==1 ? 0x400fe8f8u : 0x657020f0u;
        }
        const char *reason=nullptr;
        if (!draw_native_ui(ink_state,canvas,&reason))
            throw std::runtime_error(reason ? reason : "dialogue canvas refused");
    };
    std::optional<ApronDepthProbe> depth_probe;
    std::vector<unsigned> reference_depth;
    if (dialogue) depth_probe.emplace();
    const auto frame=[&](std::uint64_t token,float x,unsigned ink,std::uint64_t name,std::uint64_t lifetime,
                         float span=6,unsigned uv=8,unsigned reveal=0,bool expect_refusal=false) {
        if (ordinary) hw::scene_motion_audit(token);
        upload_cel(ink);
        queue_state(gs,make_sprite({0,0,w,h},bg),0);submit();
        // A nearer stationary object wins depth at one of the midpoint samples.
        auto occluder=make_sprite({21,14,1,2},front);
        occluder[0].z=occluder[1].z=1000;
        if (!dialogue) { queue_state(gs,occluder,0);submit(); }
        if(name) {
            scene_source::WorldDraw object;
            object.resource=part;object.instance=name;object.lifetime=lifetime;object.frame=token;
            object.geometry=a::mesh(true);object.tex0=material.ctx[0].tex0;object.prim=0x156;
            object.source.version=scene_source::qmap_version;object.source.kind=scene_source::qmap_rectangle;
            object.source.local[0]=object.geometry->vertices[0].local;
            object.source.local[1]=object.geometry->vertices[1].local;
            object.source.anchor={x+span/2,15,900,1};
            object.source.billboard={scene_source::Vector{1,0,0,0},scene_source::Vector{0,1,0,0},scene_source::Vector{0,0,1,0}};
            auto &camera=object.source.camera;
            camera.identity=camera.generation=1;camera.sample=token;
            camera.view={scene_source::Vector{1,0,0,0},scene_source::Vector{0,1,0,0},
                         scene_source::Vector{0,0,1,0},scene_source::Vector{0,0,0,1}};
            camera.projection=camera.view;camera.axes=object.source.billboard;camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
            object.model[0][0]=span/2;object.model[1][1]=3;
            object.uv_transform={4,4,float(uv)/16.f,0.5f};
            draw_world_geometry(material,object);
        } else {
            // Independent ordinary raster control at the requested sampled
            // pose, with no persistent resource or interpolation identity.
            std::array<Vertex,2> stock{};
            const auto origin=material.ctx[0].xyoffset;
            for(unsigned i=0;i<stock.size();++i) {
                auto &corner=stock[i];
                corner.x=unsigned(origin&65535u)+unsigned((x+i*span)*16.f);
                corner.y=unsigned((origin>>32)&65535u)+(12+i*6)*16;
                corner.z=900;corner.r=corner.g=corner.b=corner.a=128;
                corner.u=uv+i*64;corner.v=8+i*64;corner.q=1;corner.f=255;
            }
            draw(material,stock.data(),int(stock.size()));
        }
        if (dialogue) {
            if (reveal) draw_dialogue(reveal);
            else flush_all();
            queue_state(gs,occluder,0);
        }
        flush_all();submit();
        if (dialogue && !name)
            reference_depth=depth_probe->read(hw::scene_attachment().depth,w,h);
        hw::scene_picture({0,1,fpsm,0,0,w,h,0,false,false,token,false,true,true},true,true);
        const auto seal=hw::scene_seal_texture();
        need(bool(seal),"actor native color seal");submit();
        auto motion=hw::take_scene_motion(token,layout);
        need(bool(motion)==(bool(name) && !expect_refusal) && (!motion || motion->scene),
             "actor motion endpoint retention");
        auto pixels=read_color(seal.color);
        hw::scene_extent(w,h,w,h);
        return std::pair{std::move(motion),std::move(pixels)};
    };
    if (dialogue) {
        auto [left,left_rgb]=frame(52601,18.25f,1,part,life,6,8,1);
        auto [right,right_rgb]=frame(52602,24.25f,2,part,life,6,8,2);
        need(left->scene->moves_to(*right->scene),"dialogue or changed reveal broke the moving world pair");
        const auto pixel=[&](const auto &rgb,unsigned x,unsigned y){return rgb[y*w+x]&0xffffffu;};
        need(pixel(left_rgb,18,14)!=(left_ink&0xffffffu) && pixel(left_rgb,21,14)==(front&0xffffffu),
             "left native ink and subsequently drawn foreground must both be visible");
        need(pixel(right_rgb,27,14)!=(bg&0xffffffu) && pixel(right_rgb,27,14)!=(right_ink&0xffffffu) &&
             pixel(left_rgb,27,14)==(bg&0xffffffu),
             "right source did not publish a distinct reveal");
        auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        desc.size={w,h,1};desc.mipLevelCount=desc.sampleCount=1;
        desc.format=s::Painter::color_format;
        desc.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|
            At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst|At1HalTextureUsage_StorageBinding;
        const auto color=at1HalDeviceCreateTexture(g_device,&desc);
        desc.format=s::Painter::depth_format;
        desc.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst;
        const auto depth=at1HalDeviceCreateTexture(g_device,&desc);
        const auto target=s::HeldSceneTarget::retain(left->target->layout(),UINT64_MAX,color,depth,0xffffff,
                                                     left->target->views().x_scale);
        need(bool(target),"dialogue interpolation target");
        const auto record=[&](const auto &a,const auto &b,unsigned step) {
            const auto encoder=at1HalBeginEncoding(g_device,nullptr);
            need(a->scene->record_to(*b->scene,{step,6},encoder,*target),"ordered dialogue sample refused");
            const auto commands=at1HalEncoderFinish(encoder,nullptr);
            at1HalSubmit(g_queue,1,&commands);
            at1HalCommandBufferRelease(commands);at1HalEncoderRelease(encoder);
        };
        for (unsigned step=1;step<6;++step) {
            record(left,right,step);
            // Ordinary draws at the independently calculated pose, with
            // the same source-owned left ink and subsequent foreground.
            const auto [unmarked,expected]=frame(52602+step,18.25f+step,1,0,0,6,8,1);
            need(!unmarked && read_color(color)==expected,"retained ink order, blend or reveal differed from source");
            need(depth_probe->read(target->views().depth,w,h)==reference_depth,"held canvas changed scene depth");
        }
        need(read_color(left->target->color())==left_rgb && read_color(right->target->color())==right_rgb,
             "replay modified an immutable source endpoint");
        // The presenter holds a pair and the next source, not every source
        // tested since process start. Release this pair after its last reader.
        left.reset();right.reset();
        auto open_before=frame(52609,18.25f,1,part,life).first;
        auto opens=frame(52610,24.25f,1,part,life,6,8,1).first;
        auto closes=frame(52611,18.25f,1,part,life).first;
        need(open_before->scene->moves_to(*opens->scene) && opens->scene->moves_to(*closes->scene),
             "opening or closing the canvas broke a moving world pair");
        record(open_before,opens,3);
        const auto before_open=read_color(color);
        record(opens,closes,3);
        const auto before_close=read_color(color);
        const auto no_ink=frame(52612,21.25f,1,0,0).second;
        const auto still_ink=frame(52613,21.25f,1,0,0,6,8,1).second;
        need(before_open==no_ink && before_close==still_ink && no_ink!=still_ink,
             "a dialogue open or close escaped its source boundary");
        open_before.reset();opens.reset();closes.reset();

        hw::scene_motion_capture(false);
        hw::scene_motion_capture(true); // no compatible ink lease for the forced failed allocation
        refuse_held_canvas=true;
        const auto [refused,fallback]=frame(52620,18.25f,1,part,life,6,8,1,true);
        need(!refuse_held_canvas && !refused && fallback==left_rgb,
             "optional capture failure changed the required native canvas");
        at1HalTextureRelease(depth);at1HalTextureRelease(color);
        hw::scene_motion_capture(false);
        std::cout<<"Ordered dialogue "<<(ordinary ? "CT24" : "CT32")
                 <<": five exact interior poses, held reveal and open/close, depth/foreground order, unchanged endpoints and refusal\n";
        return;
    }
    auto [left,left_rgb]=frame(52601,18.25f,1,part,life);
    auto [right,right_rgb]=frame(52602,22.25f,2,part,life);
    need(left->scene->moves_to(*right->scene),"same actor cannot move through a decoded cel replacement");
    const auto [unmarked,reference]=frame(52603,20.25f,1,0,0);
    const auto pixel=[](const auto &rgb,unsigned x,unsigned y){return rgb[y*w+x]&0xffffffu;};
    need(pixel(left_rgb,18,13)==(left_ink&0xffffffu) && pixel(right_rgb,22,13)==(right_ink&0xffffffu),
         "actor original endpoints lack distinct cel colors");
    need(pixel(reference,18,13)==(bg&0xffffffu) && pixel(left_rgb,25,13)==(bg&0xffffffu) &&
         pixel(reference,25,13)==(left_ink&0xffffffu),"actor control lacks vacated and newly covered pixels");
    need(pixel(reference,20,13)==(left_ink&0xffffffu) &&
         pixel(reference,23,13)!=(left_ink&0xffffffu) && (ordinary || pixel(reference,23,13)==(bg&0xffffffu)),
         "actor control lacks an alpha stripe"); // bilinear taps can partially fill the stripe under FB_ONLY
    need(pixel(reference,21,14)==(front&0xffffffu),"actor control lacks a nearer occluder");
    auto td=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size={w,h,1};td.format=s::Painter::color_format;
    td.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst|At1HalTextureUsage_StorageBinding;
    const auto out=at1HalDeviceCreateTexture(g_device,&td);
    td.format=s::Painter::depth_format;
    td.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst;
    const auto depth=at1HalDeviceCreateTexture(g_device,&td);
    const auto target=s::HeldSceneTarget::retain(left->target->layout(),UINT64_MAX,out,depth,0xffffff,left->target->views().x_scale);
    need(bool(target),"actor midpoint target");
    upload_cel(0); // live VRAM must not supply either retained image
    const auto enc=at1HalBeginEncoding(g_device,nullptr);
    need(left->scene->record_to(*right->scene,{1,2},enc,*target),"actor-only midpoint encode");
    const auto commands=at1HalEncoderFinish(enc,nullptr);
    at1HalSubmit(g_queue,1,&commands);
    at1HalCommandBufferRelease(commands);at1HalEncoderRelease(enc);
    need(read_color(out)==reference,"midpoint does not match independently drawn left cel at the new origin");
    at1HalTextureRelease(depth);at1HalTextureRelease(out);
    // Keep each actual pair through its final assertion, then return its seed
    // lease before the next source. Cuts cannot reset the bounded pool while
    // its prior endpoints are still owned.
    left.reset();
    auto cut=frame(52604,18.25f,1,part,life+1).first;
    need(!right->scene->moves_to(*cut->scene),"recycled actor lifetime admitted");
    right.reset();
    auto other=frame(52605,22.25f,2,part+4,life+1).first;
    need(!cut->scene->moves_to(*other->scene),"different actor part admitted");
    cut.reset();
    auto resized=frame(52606,18.25f,1,part+4,life+1,5).first;
    need(other->scene->moves_to(*resized->scene),"actor scale must sample instance transform without replacing the mesh");
    other.reset();
    auto jump=frame(52607,40.25f,2,part+4,life+1,5).first;
    need(resized->scene->moves_to(*jump->scene),"world actor translation must not depend on screen-space bounds");
    resized.reset();
    const auto changed_uv=frame(52608,38.25f,1,part+4,life+1,5,24).first;
    need(jump->scene->moves_to(*changed_uv->scene),"actor UV updates retain the resident mesh and discrete source cel");
    hw::scene_motion_capture(false);
    std::cout<<(ordinary ? "Ordinary bilinear field" : "Point atlas")
        <<" actor world scene: immutable mesh/cels, sampled transforms, vacated coverage, nearer occluder, allocation/part cuts\n";
}

void world_uv_history_regression() {
    using namespace scene_source;
    auto geometry=std::make_shared<WorldGeometry>();geometry->revision=1;
    geometry->count=1;geometry->topology=WorldTopology::points;
    geometry->vertices[0]={{16.25f,-3.5f,4,1},{.5f,.75f},0x80808080u};
    geometry->vertices[0].extra={257.75f,-2.75f,128,128};
    const Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    auto parameters=std::make_shared<WorldModelState>();parameters->program=8;
    parameters->camera=parameters->normal=identity;parameters->camera[3][3]=2;
    std::vector<std::shared_ptr<const WorldUvExpression>> expressions;
    std::vector<std::shared_ptr<WorldUvValue>> values;
    const auto append=[&](std::shared_ptr<WorldUvExpression> expression) {
        expression->frame=17;expression->lifetime=991;if(!expression->instance)expression->instance=992;expression->resource=993;
        auto value=std::make_shared<WorldUvValue>();value->frame=17;value->source=expression;
        expressions.push_back(expression);values.push_back(value);return value;
    };
    auto literal=std::make_shared<WorldUvExpression>();
    literal->literal={std::bit_cast<unsigned>(.25f),std::bit_cast<unsigned>(.125f)};
    parameters->uv=append(literal);
    for(const auto kind:{WorldUvExpression::Kind::stq,WorldUvExpression::Kind::color,
        WorldUvExpression::Kind::position,WorldUvExpression::Kind::anchor}) {
        auto expression=std::make_shared<WorldUvExpression>();expression->kind=kind;
        expression->geometry=geometry;expression->model=identity;expression->program=parameters;
        append(expression);
    }
    for(unsigned dependency:{1u,2u}) {
        auto source=std::make_shared<WorldModelState>(*parameters);source->uv=values[dependency];
        auto expression=std::make_shared<WorldUvExpression>(*expressions[1]);expression->program=source;
        expression->instance+=dependency+1;append(expression);
    }
    auto raw=std::make_shared<WorldUvExpression>();raw->literal={0x80000000u,0x7fc01234u};append(raw);
    std::vector<std::array<unsigned,2>> output(values.size());
    flush_all();submit();
    need(hw::scene_world_uv_resolve(values,output),"native UV history save capture");
    const auto bits=[](float value){return std::bit_cast<unsigned>(value);};
    const std::vector<std::array<unsigned,2>> expected{{bits(.25f),bits(.125f)},
        {bits(.375f),bits(.4375f)},{257u,0xfffffffeu},{130u,0xffffffe4u},{bits(8.125f),bits(-1.75f)},
        {bits(.4375f),bits(.59375f)},{bits(.25f),0xfeffffffu},{0x80000000u,0x7fc01234u}};
    if(output!=expected)for(unsigned i=0;i<output.size();++i)if(output[i]!=expected[i])
        std::cerr<<"UV value "<<i<<" actual="<<std::hex<<output[i][0]<<','<<output[i][1]
            <<" expected="<<expected[i][0]<<','<<expected[i][1]<<std::dec<<'\n';
    need(output==expected,"native UV generated/raw values changed source bits");
    const auto writes=world_parameter_writes+world_model_writes+world_uv_writes;
    const auto dispatches=world_uv_dispatches,meshes=world_mesh_allocations;
    std::vector<std::shared_ptr<WorldUvValue>> again;
    for(const auto &expression:expressions) {
        auto source=std::make_shared<WorldUvExpression>(*expression);source->frame=18;
        auto value=std::make_shared<WorldUvValue>();value->frame=18;value->source=source;again.push_back(value);
    }
    need(hw::scene_world_uv_resolve(again,output) && output==expected,"native UV second publication changed values");

    std::cout<<"Resident UV history: source STQ, full integer RGBA/XYZ, projected anchor, recursive offset, "
        "raw NaN/negative-zero bits; repeated publications preserve every value.\n";
}

void world_pass_join_regression(unsigned draws=34,unsigned w=3200,unsigned h=1800,bool reference=false,
                                bool alternate_material=false) {
    using namespace scene_source;
    constexpr unsigned background=0x302010;
    auto geometry=std::make_shared<WorldGeometry>();
    geometry->revision=1;geometry->count=2;geometry->topology=WorldTopology::rectangle;
    geometry->vertices[0]={{-4,-4,0,1},{0,0},0x80808080u};
    geometry->vertices[1]={{ 4, 4,0,1},{1,1},0x80808080u};
    WorldDraw object;
    object.resource=1;object.lifetime=8000;object.geometry=geometry;object.prim=0x106u;
    object.source.version=qmap_version;object.source.kind=qmap_rectangle;
    object.source.local[0]=geometry->vertices[0].local;
    object.source.local[1]=geometry->vertices[1].local;
    object.source.billboard={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0}};
    auto &camera=object.source.camera;
    camera.identity=camera.generation=camera.sample=1;
    camera.view={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0},Vector{0,0,0,1}};
    camera.projection=camera.view;camera.axes=object.source.billboard;camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
    auto ground=state(0,PSMCT24);
    ground.ctx[0].zbuf=0x0a000080u;
    ground.ctx[0].test=0x30000u;
    auto material=ground;
    material.ctx[0].test=0x50000u;
    auto alternate=material;
    alternate.ctx[0].frame|=std::uint64_t(255)<<32; // a distinct, live red-channel write mask
    struct Result { std::vector<unsigned> rgba,depth; unsigned passes{}; std::uint64_t writes{},bytes{},materials{}; };
    const auto run=[&](bool separate) {
        hw::scene_reset(true);
        hw::scene_extent(w,h,width,height,true);
        queue_state(ground,make_sprite({0,0,width,height},background),0);submit();
        Result result;
        const auto before=render_passes;
        const auto writes=native_parameter_queue_writes,bytes=native_parameter_queue_bytes;
        const auto materials=world_material_allocations;
        for(unsigned i=0;i<draws;++i) {
            object.frame=separate ? 8001 : 8002;object.instance=i+1;
            // Overlapping, deliberately unsorted source Z writes exercise
            // ordered occlusion rather than a list of disjoint rectangles.
            object.source.anchor={float(18+i%7),float(15+i%5),float(20+(i*13)%37),1};
            object.tint=0x80000000u | (11u+i*2)<<16 | (89u-i*2)<<8 | (41u+i);
            draw_world_geometry(alternate_material && i%2 ? alternate : material,object);
            if(separate)submit();
        }
        submit();
        result.passes=render_passes-before;
        result.writes=native_parameter_queue_writes-writes;
        result.bytes=native_parameter_queue_bytes-bytes;
        result.materials=world_material_allocations-materials;
        const auto depth=hw::scene_attachment().depth;
        need(depth!=nullptr,"joined world fixture has no authoritative depth");
        const auto pic=hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,object.frame},true);
        need(pic.width==w && pic.height==h,"joined world fixture lost its QHD target");
        auto buffer=make_buffer(std::uint64_t(w)*h*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));hw::scene_seal(buffer,w*4);submit();
        result.rgba.resize(w*h);
        need(read_replay_buffer(buffer,result.rgba.size()*4,result.rgba.data()),"joined world color readback");
        at1HalBufferRelease(buffer);
        ApronDepthProbe probe;
        result.depth=probe.read(depth,w,h);
        return result;
    };
    const auto serial=run(true), batched=run(false);
    std::cout<<w<<'x'<<h<<" resident world draws="<<draws
             <<(reference ? " (reference)" : "")<<" render passes: "<<serial.passes<<" -> "<<batched.passes
             <<", parameter writes: "<<serial.writes<<" -> "<<batched.writes
             <<", bytes: "<<serial.bytes<<" -> "<<batched.bytes
             <<", material buffers: "<<serial.materials<<'/'<<batched.materials<<std::endl;
    need(serial.rgba==batched.rgba && serial.depth==batched.depth,"joining world passes changed RGBA or depth");
    need(std::ranges::any_of(batched.rgba,[](auto p) { return (p&0xffffffu)!=background; }) &&
         std::ranges::any_of(batched.depth,[](auto z) { return z!=0; }),"world joins exercised no raster coverage");
    std::cout<<"Overlapping native color and depth exact\n";
}

int field_regression(std::string_view test) {
    build_tables(); need(init(Mode::primary)&&g_scale==1,"offscreen GPU");
    need(at1HalAbiVersion()==2,"direct HAL implementation");
    need(g_pc_scene,"production headless scene pipelines");
    if (test=="depth-layers") { triangle_depth_layers(); projected_field_strips(); static_material_at_native_edge(); return 0; }
    if (test=="alpha-edge") { triangle_alpha_edge(); return 0; }
    if (test=="center-clip") { center_clip_regression(); wide_clear_scanout(); retained_bank_writes(); depth_reseed_keeps_rgb(); return 0; }
    if (test=="ordinary-discrete") { ordinary_discrete_and_scanmask(); return 0; }
    if (test=="ordinary-feedback") { ordinary_feedback_pixels(); return 0; }
    if (test=="target-pressure") { retained_target_pressure(); return 0; }
    if (test=="stock-stream" || test=="stock-stream-reference") {
        const bool reference=test=="stock-stream-reference";
        world_pass_join_regression(545,640,448,reference);
        world_pass_join_regression(34,640,448,reference,true);return 0;
    }
    if (test=="complete-motion") { complete_motion_regression(); return 0; }
    if(test=="world-uv-motion") {
        world_uv_history_regression();
        world_qmap_motion_regression(3.f/4,70101,false,false,false,false,0,8);
        return 0;
    }
    if (test=="particle-motion") {
        for(unsigned mode=1;mode<=4;++mode)
            world_qmap_motion_regression(3.f/4,70001+mode*8,false,false,false,false,0,-1,mode);
        return 0;
    }
    if (test=="world-qmap-motion") {
        world_pass_join_regression();
        world_qmap_motion_regression(1.f,69801);       // 4:3
        world_qmap_motion_regression(5.f/6,69809);     // 16:10
        world_qmap_motion_regression(3.f/4,69817,false,false,false,false,0,-1,0,true); // 16:9 with an exact held transport tick
        world_qmap_motion_regression(3.f/4,69825,true); // world transform, quantized perspective STQ and instance material
        world_qmap_motion_regression(3.f/4,69833,true,true); // authored panorama side is another GPU instance
        world_qmap_motion_regression(3.f/4,69841,false,false,true); // retained DDS payload and the original filter
        world_qmap_motion_regression(3.f/4,69849,false,false,false,true); // retail affine camera W=1024 and zoom
        world_qmap_motion_regression(1.f,69901,false,false,false,false,1); // authored logical point cells
        world_qmap_motion_regression(3.f/4,69909,false,false,false,false,2); // signed line coverage and byte attributes
        world_qmap_motion_regression(5.f/6,69917,false,false,false,false,3); // connected line order and nonbinary aperture
        world_qmap_motion_regression(3.f/4,69925,false,false,false,false,0,5); // HiP weighted pose and source normal recurrence
        world_qmap_motion_regression(1.f,69933,false,false,false,false,1,4); // source clip history across descriptors
        world_qmap_motion_regression(3.f/4,69941,false,false,false,false,0,1); // source backface rejection and strip parity
        return 0;
    }
    if (test=="actor-cel-motion" || test=="ordinary-actor-cel-motion") { actor_cel_motion_regression(test=="ordinary-actor-cel-motion"); return 0; }
    if (test=="dialogue-motion" || test=="ordinary-dialogue-motion") { actor_cel_motion_regression(test=="ordinary-dialogue-motion",true); return 0; }
    throw std::runtime_error("unknown native field regression");
}
}
}

int main(int argc,char **argv) try {
    return ps2::gs::gpu::field_regression(argc==2 ? std::string_view(argv[1]) : "depth-layers");
}
catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
