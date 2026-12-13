#include "rendering/geometry/qmap_oracle.hpp"
#include "native_pipeline_layout.hpp"
// Ordinary GPU command owner and Vulkan recorder: real field strips, color/depth and source ownership.
#include "native_scene_consumer_vulkan.cpp"
#include "at1_scene_capture.hpp"
#include "at1_world_uv_endpoint.hpp"
#include "at1_room_visibility.hpp"
#include "ps2/native_video.hpp"
#include "at1_scene_camera.hpp"
#include <string_view>
#include <unordered_map>
#include <chrono>

// Observe native mesh/material residency and parameter traffic through the real Vulkan.
namespace {
bool refuse_held_canvas{};
std::uint64_t world_mesh_allocations{},world_mesh_bytes{},world_material_allocations{};
std::uint64_t world_texture_allocations{};
std::uint64_t world_parameter_writes{},world_parameter_bytes{},world_model_writes{},world_camera_writes{};
std::uint64_t world_uv_writes{},world_uv_dispatches{};
At1VkComputePipeline observed_world_uv_pipeline{};
enum class ParameterPage { other, immediate, replay, world, model, camera };
std::unordered_map<At1VkBuffer,ParameterPage> parameter_pages;
std::uint64_t native_parameter_queue_writes{},native_parameter_queue_bytes{};
std::uint64_t replay_uniform_bytes{};
}
extern "C" At1VkBuffer __real_at1VkDeviceCreateBuffer(At1VkDevice,const At1VkBufferDescriptor *);
extern "C" At1VkBool __real_at1VkUploadBuffer(At1VkDevice,At1VkBuffer,std::uint64_t,const void *,std::size_t);
extern "C" At1VkBuffer __wrap_at1VkDeviceCreateBuffer(At1VkDevice dev,const At1VkBufferDescriptor *d) {
    const std::string_view label=d->label.data ? std::string_view(d->label.data,
        d->label.length==AT1_VK_STRLEN ? std::strlen(d->label.data) : d->label.length) : std::string_view{};
    const bool replay=label=="replay world uniform";
    const auto buffer=__real_at1VkDeviceCreateBuffer(dev,d);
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
extern "C" At1VkBool __wrap_at1VkUploadBuffer(At1VkDevice queue,At1VkBuffer buffer,std::uint64_t offset,const void *data,std::size_t bytes) {
    const auto it=parameter_pages.find(buffer);
    const auto kind=it!=parameter_pages.end() ? it->second : ParameterPage::other;
    if(kind==ParameterPage::immediate || kind==ParameterPage::world || kind==ParameterPage::model || kind==ParameterPage::camera) {
        ++native_parameter_queue_writes;native_parameter_queue_bytes+=bytes;
    }
    if(kind==ParameterPage::world || (kind==ParameterPage::immediate && bytes==ps2::renderer::gpu::hw::kWorldUniformBytes)) {
        ++world_parameter_writes;world_parameter_bytes+=bytes;
    }
    if(kind==ParameterPage::camera || (kind==ParameterPage::immediate && bytes==ps2::renderer::gpu::hw::kWorldCameraUniformBytes))
        ++world_camera_writes;
    if(kind==ParameterPage::model || (kind==ParameterPage::immediate && bytes==640))
        ++world_model_writes;
    if(kind==ParameterPage::immediate && bytes==16)
        ++world_uv_writes;
    return __real_at1VkUploadBuffer(queue,buffer,offset,data,bytes);
}
extern "C" At1VkBool __real_at1VkEncoderSealUpload(At1VkEncoder,At1VkBuffer,std::uint64_t);
extern "C" At1VkBool __wrap_at1VkEncoderSealUpload(At1VkEncoder encoder,At1VkBuffer dest,std::uint64_t size) {
    const auto sealed=__real_at1VkEncoderSealUpload(encoder,dest,size);
    if(const auto it=parameter_pages.find(dest);sealed && size && it!=parameter_pages.end() && it->second==ParameterPage::replay) {
        replay_uniform_bytes+=size;
    }
    return sealed;
}
extern "C" At1VkComputePipeline __real_at1VkDeviceCreateComputePipeline(At1VkDevice,const At1VkComputePipelineDescriptor *);
extern "C" At1VkComputePipeline __wrap_at1VkDeviceCreateComputePipeline(At1VkDevice device,const At1VkComputePipelineDescriptor *desc) {
    const auto pipeline=__real_at1VkDeviceCreateComputePipeline(device,desc);
    const auto entry=desc->compute.entryPoint;
    if(entry.data && std::string_view(entry.data,entry.length==AT1_VK_STRLEN ? std::strlen(entry.data) : entry.length)=="resolve_world_uv")
        observed_world_uv_pipeline=pipeline;
    return pipeline;
}
extern "C" void __real_at1VkEncoderDispatch(At1VkEncoder,const At1VkComputeDispatch *,std::size_t,const At1VkComputeUse *,std::size_t);
extern "C" void __wrap_at1VkEncoderDispatch(At1VkEncoder encoder,const At1VkComputeDispatch *dispatches,std::size_t count,
                                              const At1VkComputeUse *uses,std::size_t use_count) {
    for(std::size_t i=0;i<count;++i)
        world_uv_dispatches+=dispatches[i].pipeline==observed_world_uv_pipeline;
    __real_at1VkEncoderDispatch(encoder,dispatches,count,uses,use_count);
}
extern "C" At1VkTexture __real_at1VkDeviceCreateTexture(At1VkDevice,const At1VkTextureDescriptor *);
extern "C" At1VkTexture __wrap_at1VkDeviceCreateTexture(At1VkDevice dev,const At1VkTextureDescriptor *d) {
    if (refuse_held_canvas && d->label.data &&
        std::string_view(d->label.data,d->label.length==AT1_VK_STRLEN ? std::strlen(d->label.data) : d->label.length)
            =="held canvas ink") {
        refuse_held_canvas=false;
        return nullptr;
    }
    return __real_at1VkDeviceCreateTexture(dev,d);
}

namespace ps2::renderer {
std::uint64_t render_source_frame() noexcept { return 0; }
std::uint64_t input_source_frame() noexcept { return 1; }
}
namespace ps2::renderer::gpu {
namespace {
constexpr unsigned bg_rgb=0x603040, front_rgb=0x2797d7, tail_rgb=0x7d3282;
constexpr std::uint64_t field_tex0=0x20058a0621b11000ull;

constexpr std::uint64_t color_a=fixture_color,color_b=fixture_color+1;
void reset_apron_scene(bool preserve_buffers=false) {
    // Each scenario owns its resources. Retire that publication before dropping
    // its generations, so an extent change cannot restore an unowned surface.
    hw::scene_surface_bindings({});
    hw::scene_reset(preserve_buffers);
}
State apron_state(std::uint64_t owner=color_a) {
    State s{};
    s.prim=6; s.colclamp=1; s.texa=0x8000008080ull;
    auto &c=s.ctx[0];
    c.xyoffset=0x720000006c00ull; c.scissor=0x1bf0000027f0000ull;
    c.frame=0x10a0000u; c.zbuf=0xa000118u;
    c.native_color=owner;c.native_depth=fixture_depth;c.native_width=640;c.native_height=448;
    // The test draws use the same material setup as the ordinary writer.
    c.tex0=0x20058a8621b11400ull; c.tex1=0x60; c.clamp=5; c.alpha=0x8000000044ull; c.test=0x5140b;
    return s;
}
void apron_draw(const State &s,const Vertex *vertices,int count,
                scene_source::ImageSource image={},scene_source::PaletteSource palette={},
                std::uint64_t surface=0) {
    initialize_fixture_target(s);
    ++g_setup_generation;
    draw(s,vertices,count,{s.ctx[(s.prim>>9)&1u].tex0,image,palette,surface});
}
void apron_solid(State s,unsigned x,unsigned y,unsigned w,unsigned h,unsigned z,unsigned rgb,bool clear=false) {
    auto &c=s.ctx[0]; c.test=clear?0x30000:0x50000;
    Vertex v[2]{};
    for(unsigned i=0;i<2;++i) {
        auto &p=v[i]; p.x=27648+16*(x+i*w); p.y=29184+16*(y+i*h); p.z=z;
        p.r=rgb; p.g=rgb>>8; p.b=rgb>>16; p.a=128;
    }
    apron_draw(s,v,2);
}
scene_source::ImageSource apron_image(unsigned width,unsigned height,unsigned format,
                                    const void *data,std::size_t bytes,
                                    std::uint64_t object=0,unsigned part=0) {
    static std::uint64_t next_owner=0x100000;
    if(!object)object=at1_tim2_transfer::kNativeSourceBit|++next_owner;
    at1_tim2_transfer::Upload value{{object,part,0},width,height,format,
        {static_cast<const std::uint8_t *>(data),bytes}};
    publish_image(value);
    return {object,part,0};
}
scene_source::PaletteSource apron_palette_source(const std::array<unsigned,256> &colors) {
    return {apron_image(16,16,PSMCT32,colors.data(),sizeof colors,0,1),0,256,0,0,
            scene_source::PaletteSource::Order::index8};
}
auto seal_scene_pixels(At1VkBuffer output,unsigned row_pitch) {
    const auto source=hw::scene_seal_texture();
    need(bool(source),"seal source-owned scene texture");
    submit();
    post::drain(); // Submit the producing work before queuing the readback copy.
    const auto encoder=at1VkBeginEncoding(g_device);
    copy_to_buffer(encoder,source.color,output,{source.width,source.height,1},{0,row_pitch,source.height});
    return std::pair{source,submit_replay(encoder)};
}
std::vector<unsigned> read_scene_pixels(unsigned width, unsigned height, const char *label) {
    const auto pitch=(width*4+255u)&~255u;
    const auto bytes = std::uint64_t(pitch) * height;
    const vulkan_test::Readback buffer(g_device,bytes);
    hw::scene_position(static_cast<unsigned>(g_commands.size()));
    const auto [source,producing]=seal_scene_pixels(buffer.get(),pitch);
    need(source.width==width && source.height==height,"readback must match the sealed picture extent");
    std::vector<unsigned> storage(bytes / sizeof(unsigned));
    need(buffer.read(bytes,storage.data(),producing), label);
    if (pitch==width*sizeof(unsigned)) return storage;
    // Texture copies leave row padding unwritten. Only source pixels belong
    // to the color oracle; expose the same dense shape as the depth probe.
    std::vector<unsigned> color(std::size_t(width)*height);
    for (unsigned y=0;y<height;++y)
        std::copy_n(storage.data()+std::size_t(y)*pitch/4,width,color.data()+std::size_t(y)*width);
    return color;
}

std::array<unsigned,256> apron_palette(unsigned high,unsigned low) {
    std::array<unsigned,256> colors;
    colors.fill(0x8000ff00u);
    // Independent check coordinates for the GS CSM1 bit 3/4 permutation:
    // index 141 (0x8d) -> 0x95, index 27 (0x1b) -> 0x1b.
    colors[0x95]=high; colors[0x1b]=low;
    return colors;
}
// Test-only read of every native depth sample through the real Vulkan queue.
struct ApronDepthProbe {
    At1VkComputePipeline pipeline{};
    vulkan_test::NativePipelineLayout layout;
    ApronDepthProbe() : layout(g_device,{{
        vulkan_test::binding(0,At1VkDescriptor_SampledImage),
        vulkan_test::binding(1,At1VkDescriptor_StorageBuffer)}}) {
        const auto module=at1VkLoadShaderProgram(g_device,At1VkShaderProgram_FixtureDepthRead);
        auto desc=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        desc.compute.module=module;desc.compute.entryPoint={"main",4};
        desc.layout=layout.value;
        pipeline=at1VkDeviceCreateComputePipeline(g_device,&desc);
        at1VkShaderModuleRelease(module);
        need(pipeline,"depth probe pipeline");
    }
    ~ApronDepthProbe() { at1VkComputePipelineRelease(pipeline); }
    std::vector<unsigned> read(At1VkTexture depth,unsigned w,unsigned h) const {
        const auto bytes=std::uint64_t(w)*h*4;
        const auto output=make_buffer(bytes,At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc);
        At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=0;entries[0].textureView=depth;
        entries[1].binding=1;entries[1].buffer=output;entries[1].size=bytes;
        auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;desc.layout=layout.groups[0];desc.entries=entries;desc.entryCount=2;
        const auto group=at1VkDeviceCreateDescriptorSet(g_device,&desc);
        const auto encoder=at1VkBeginEncoding(g_device);
        At1VkComputeDispatch dispatch{};
        dispatch.pipeline=pipeline;
        dispatch.sets[0]={group,0,nullptr};
        dispatch.workgroups[0]=(w+7)/8;
        dispatch.workgroups[1]=(h+7)/8;
        dispatch.workgroups[2]=1;
        const At1VkComputeUse uses[]{
            {.image=depth}, {.buffer=output,.writable=true}};
        at1VkEncoderDispatch(encoder,&dispatch,1,uses,std::size(uses));

        submit_replay(encoder);at1VkDescriptorSetRelease(group);
        std::vector<unsigned> result(std::size_t(w)*h);
        need(vulkan_test::capture_buffer(g_device,output,bytes,result.data()),"native depth readback");
        at1VkBufferRelease(output);
        return result;
    }
};

void wide_clear_scanout() {
    constexpr unsigned w=1281,h=721,pitch=(w*4+255)&~255u;
    const auto source=[](std::uint64_t owner,unsigned token) {
        return hw::SceneDisplay{owner,640,448,token};
    };
    const auto reset=[] {
        reset_apron_scene(); hw::scene_extent(w,h,640,448,true);
    };
    const auto draw=[](std::uint64_t bank,unsigned pixel,unsigned columns=640) {
        apron_solid(apron_state(bank),0,0,columns,448,0,pixel,true); flush_all();
    };
    const auto capture=[&](std::uint64_t bp,unsigned token) {
        const auto scene=hw::scene_picture(source(bp,token),true,true);
        need(scene.width==w && scene.height==h && scene.generation,"wide source not published");
        const vulkan_test::Readback buffer(g_device,std::uint64_t(pitch)*h);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        const auto producing=seal_scene_pixels(buffer.get(),pitch).second;
        std::vector<unsigned> pixels(std::size_t(pitch/4)*h);
        need(buffer.read(pixels.size()*4,pixels.data(),producing),"native clear readback");
        return pixels;
    };
    const auto read=[&](std::uint64_t bp,unsigned token,unsigned pixel) {
        const auto pixels=capture(bp,token);
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
            need((pixels[y*pitch/4+x]&0xffffffu)==pixel,"wide clear used stale color or missed an outer column");
    };
    const auto at=[](unsigned x,unsigned y) {
        return std::size_t(y*h/448)*pitch/4+std::size_t((.75*x+80)*w/640);
    };
    std::vector<std::uint8_t> seed(640*448*3);
    for (unsigned i=0;i<seed.size();++i) seed[i]=bg_rgb>>((i%3)*8);
    reset(); initialize_fixture_target(apron_state(color_a));
    fixture_data::upload_rgb24(color_a,640,448,seed); flush_all(); submit();
    draw(color_a,front_rgb,608);
    const auto partial=capture(color_a,1);
    need((partial[at(120,90)]&0xffffffu)==front_rgb && (partial[at(624,90)]&0xffffffu)==bg_rgb,
         "partial first writer dropped the untouched imported color");

    reset(); draw(color_a,front_rgb);
    auto outside=source(color_a,2);--outside.width;
    need(!hw::scene_picture(outside,true).width,"cropped source selected a whole native image");
    auto unowned=source(0xfeed000000000001ull,3);
    need(!hw::scene_picture(unowned,true).width,"unowned source selected another native image");
    read(color_a,4,front_rgb);

    reset(); draw(color_a,tail_rgb); draw(color_b,bg_rgb);
    // An authored no-op on the retained bank writes neither RGB nor Z.
    // It must not revoke A while B owns the working color/depth pair.
    auto noop=apron_state(color_a);
    noop.ctx[0].frame|=0xffffffull<<32;
    noop.ctx[0].zbuf|=1ull<<32;
    apron_solid(noop,0,0,640,448,0,front_rgb);
    flush_all();
    read(color_a,5,tail_rgb); // retained A remains the exact color owner
    hw::scene_extent(w,h,640,448,true);
    read(color_b,6,bg_rgb); // bank B was built before the scanout handed off
    hw::scene_extent(w,h,640,448,true);
    std::vector<std::uint8_t> edit(640*448*3);
    for(unsigned y=0;y<448;++y)for(unsigned x=0;x<640;++x)for(unsigned c=0;c<3;++c)
        edit[(y*640+x)*3+c]=(x<16 && y<16 ? front_rgb : tail_rgb)>>(8*c);
    fixture_data::upload_rgb24(color_a,640,448,edit); flush_all();
    const auto imported=capture(color_a,7);
    need((imported[at(8,8)]&0xffffffu)==front_rgb && (imported[at(32,8)]&0xffffffu)==tail_rgb,
         "source RGB image did not update the retained native bank exactly");
    // Encounter entry copies the previous CT24 bank before drawing its two
    // textured triangles. Compare physical pixels across the whole wide image.
    reset(); draw(color_a,bg_rgb);
    apron_solid(apron_state(color_a),unsigned(-90),64,60,80,200,front_rgb);
    apron_solid(apron_state(color_a),176,128,8,120,200,tail_rgb);
    flush_all();
    const auto prior=capture(color_a,8);
    draw(color_b,tail_rgb);
    auto copy=apron_state(color_b);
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
    apron_draw(copy,corners,2,{},{},color_a);flush_all();
    const auto copied=capture(color_b,9);
    for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
        const auto pixel=y*(pitch/4)+x;
        need(((copied[pixel]^prior[pixel])&0xffffffu)==0,"identity CT24 bank copy distorted a native texel");
    }
    std::cout<<"Wide clear: partial import and retained upload pixels; wrong extent/unknown owner refused; wide edges exact\n";
}

void retained_bank_writes() {
    constexpr unsigned w=1280,h=720;
    const auto seed=[](std::uint64_t bank,unsigned rgb,unsigned z) {
        apron_solid(apron_state(bank),0,0,640,448,z,rgb,true);
        flush_all();
    };
    const auto draw_edge=[](std::uint64_t bank,int x,unsigned z,unsigned rgb) {
        auto s=apron_state(bank); s.ctx[0].test=0x50000;
        Vertex v[2]{};
        for(unsigned i=0;i<2;++i) {
            v[i].x=27648+16*(x+int(i)*48); v[i].y=29184+16*(64+i*64);
            v[i].z=z; v[i].r=rgb; v[i].g=rgb>>8; v[i].b=rgb>>16; v[i].a=128;
        }
        apron_draw(s,v,2); flush_all();
    };
    for(bool submit_between:{false,true}) {
        reset_apron_scene(); hw::scene_extent(w,h,640,448,true);
        seed(color_a,bg_rgb,0);
        const auto a=hw::scene_attachment();
        seed(color_b,front_rgb,1500); // shared native depth owner, different RGB
        const auto b=hw::scene_attachment();
        if(submit_between) submit();
        // Return to A without another clear. The first draw is entirely
        // outside GS scissor and must see B's Z, not A's old zero.
        draw_edge(color_a,-100,1000,tail_rgb);
        draw_edge(color_a,-70,2000,tail_rgb);
        draw_edge(color_a,64,2000,tail_rgb);
        // B is still a valid RGB bank. Resume it and compare with the
        // depth written by A, then select A and B in normal source order.
        draw_edge(color_b,-70,1800,tail_rgb);
        auto select=[&](std::uint64_t bp,unsigned token) {
            const auto pic=hw::scene_picture({bp,640,448,token},true,true);
            need(pic.width==w && pic.height==h,"resumed bank is not a complete native source");
            const vulkan_test::Readback buffer(g_device,std::uint64_t(w)*h*4);
            hw::scene_position(static_cast<unsigned>(g_commands.size()));
            const auto producing=seal_scene_pixels(buffer.get(),w*4).second;
            submit();
            std::vector<unsigned> pixels(w*h);
            need(buffer.read(pixels.size()*4,pixels.data(),producing),"resumed bank readback");
            hw::scene_extent(w,h,640,448,true);
            return pixels;
        };
        const auto aa=select(color_a,43420),bb=select(color_b,43421);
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
    const auto target=apron_state(color_a);
    {
        reset_apron_scene();hw::scene_extent(w,h,640,448,true);
        apron_solid(target,0,0,640,448,0,bg_rgb,true);
        apron_solid(target,16,16,32,32,1000,front_rgb);
        flush_all();
        const auto before=hw::scene_attachment();
        need(before.generation,"depth reseed needs an initial full clear");
        auto masked=target;
        masked.ctx[0].frame|=0xffffffull<<32;
        apron_solid(masked,0,0,640,448,1500,tail_rgb,true);
        flush_all();
        apron_solid(target,64,64,32,32,1000,tail_rgb); // rejects
        apron_solid(target,128,64,32,32,2000,tail_rgb); // passes
        flush_all();
        const auto attachment=hw::scene_attachment();
        const auto pic=hw::scene_picture({color_a,640,448,43422},true,true);
        need(pic.width==w && pic.height==h,"depth-only write dropped valid RGB");
        auto color=read_scene_pixels(w,h,"depth reseed color readback");
        const auto at=[](unsigned x,unsigned y){return unsigned(y*h/448.f)*w+unsigned(160+1.5f*x);};
        need((color[at(32,32)]&0xffffffu)==front_rgb,"depth-only seed changed previous RGB");
        need((color[at(80,80)]&0xffffffu)==bg_rgb,"depth test read unowned or stale Z");
        need((color[at(144,80)]&0xffffffu)==tail_rgb,"later color draw did not read reseeded depth");
        {
            ApronDepthProbe probe;
            const auto depth=probe.read(attachment.depth,w,h);
            need(depth[10]==std::bit_cast<unsigned>(1500.f/16777216.f) &&
                 depth[w-11]==depth[10],"depth-only seed did not initialize both side apertures");
        }
    }
    std::cout<<"Depth-only native draws preserve RGB and update exact Z/Near-Far occlusion\n";
}

void center_clip_regression() {
    constexpr unsigned w=1281,h=721,token=43402;
    const auto live=apron_state(color_a);
    const auto run=[&](bool partial,unsigned clip,unsigned dead=0) {
        reset_apron_scene();hw::scene_extent(w,h,640,448,true);
        apron_solid(live,0,0,640,448,0,bg_rgb,true);
        apron_solid(live,20,20,10,10,200,front_rgb);
        apron_solid(live,100,100,30,30,1800,tail_rgb);
        auto candidate=live;
        auto &c=candidate.ctx[0];c.test=0x50000;
        if(partial)c.frame|=2ull<<32;
        if(clip==1)c.scissor=(c.scissor&0xffffffffull)|(900ull<<32)|(1023ull<<48);
        if(clip==2)c.scissor=(c.scissor&0xffffffff00000000ull)|900ull|(1023ull<<16);
        if(dead==1)c.test=0x50001; // alpha NEVER, KEEP
        if(dead==2)c.test=0x10000; // depth NEVER
        if(dead==3){c.frame|=0xffffffull<<32;c.zbuf|=1ull<<32;}
        if(dead==4){c.test=0x51001;c.frame|=0xffffffull<<32;} // alpha NEVER, masked FB_ONLY
        if(dead==5){c.test=0x52001;c.zbuf|=1ull<<32;} // alpha NEVER, masked ZB_ONLY
        if(dead==6){c.test=0x53001;c.frame|=0xffffffull<<32;} // alpha NEVER, masked RGB_ONLY
        Vertex vertices[2]{};
        for(unsigned i=0;i<2;++i){
            auto &v=vertices[i];v.x=27648+16*(200+i*80);v.y=29184+16*(160+i*80);
            v.z=1800;v.r=tail_rgb&255u;v.g=(tail_rgb>>8)&255u;v.b=tail_rgb>>16;v.a=128;
        }
        apron_draw(candidate,vertices,2);flush_all();
        const auto attachment=hw::scene_attachment();
        const auto picture=hw::scene_picture({color_a,640,448,token},true,true);
        need(picture.width==w&&picture.height==h,"invisible draw revoked a valid native source");
        auto color=read_scene_pixels(w,h,"center native scene readback");
        const auto x=unsigned((.75f*115.f+80.f)*w/640.f),y=unsigned(115.f*h/448.f);
        need((color[y*w+x]&0xffffffu)==tail_rgb,"preceding draw coverage changed");
        const auto px=unsigned((.75f*235.f+80.f)*w/640.f),py=unsigned(195.f*h/448.f);
        const auto written=(tail_rgb&~2u)|(bg_rgb&2u);
        need((color[py*w+px]&0xffffffu)==(clip || dead ? bg_rgb : partial ? written : tail_rgb),
             "candidate did not apply exact partial mask, clipping or attachment test");
        ApronDepthProbe probe;
        const auto depth=probe.read(attachment.depth,w,h);
        color.insert(color.end(),depth.begin(),depth.end());
        return color;
    };
    const auto control=run(false,1);
    need(run(true,1)==control,"vertically clipped source changed native color/depth");
    need(run(true,2)==control,"horizontally clipped source changed native color/depth");
    run(true,0);
    for(unsigned rule=1;rule<=6;++rule)
        need(run(true,0,rule)==control,"dead source writer changed native color/depth");
    std::cout<<"Central native scene: exact partial mask, clipped and six dead source writers preserve color/depth\n";
}

void triangle_alpha_edge() {
    constexpr unsigned w=1280,h=720;
    constexpr unsigned x=1119,y=144;
    const auto live=apron_state(color_a);
    const auto run = [&](unsigned low,unsigned high,unsigned threshold) {
        reset_apron_scene(); hw::scene_extent(w,h,640,448,true);
        std::array<unsigned,16> tex;
        tex.fill(0x80000000|front_rgb);
        const auto image=apron_image(4,4,PSMCT32,tex.data(),sizeof(tex));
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
        apron_draw(state,v,3,image); flush_all();
        const auto attachment=hw::scene_attachment();
        const auto picture=hw::scene_picture({color_a,640,448,43411},true,true);
        need(picture.width==w&&picture.height==h,"alpha triangle failed to reach the native scene");
        auto color=read_scene_pixels(w,h,"alpha scene readback");
        ApronDepthProbe probe;
        auto depth=probe.read(attachment.depth,w,h);
        // Both sample positions are strictly below the exact right vertex
        // alpha of 64. The last PC column is inside the old 0.001 bias.
        return std::array<unsigned,4>{color[y*w+x]&0xffffffu,depth[y*w+x],
            color[y*w+x-1]&0xffffffu,depth[y*w+x-1]};
    };
    const auto at = run(64,64,64);
    const auto below = run(63,63,64);
    const auto edge = run(63,64,64);
    need(at[0]==front_rgb && at[2]==front_rgb && at[1]!=below[1] && at[3]!=below[3] &&
         below[0]==bg_rgb && below[2]==bg_rgb &&
         at[1]==std::bit_cast<unsigned>(1800.f/16777216.f) && below[1]==0, "alpha threshold controls");
    need(run(65,65,64)==at && run(64,65,64)==at,
         "alpha at or above the threshold must preserve color and depth writes");
    need(edge==below,"fragment alpha just below the threshold must not change color or depth");
    std::cout<<"Central cutout: native color and depth obey the exact alpha threshold\n";
}

// Render the same source strips inside 4:3 and outside both clip planes.
// Non-convex strips take this ordinary triangle writer with an owned palette
// and blends each triangle in order, including two that cover the same pixels.
void projected_field_strips() {
    constexpr unsigned w=1280,h=720;
    auto state=apron_state(color_a);
    reset_apron_scene();
    hw::scene_extent(w,h,640,448,true);
    apron_solid(state,0,0,640,448,0,bg_rgb,true);
    flush_all();
    state.prim=0x174;
    state.ctx[0].tex0=field_tex0;
    state.ctx[0].tex1=0x260;
    std::vector<std::uint8_t> indices(256*256);
    for (unsigned i=0;i<indices.size();++i) indices[i]=(i&1) ? 27 : 141;
    const auto palette=apron_palette(0x60755028u,0x608be52cu);
    const auto image=apron_image(256,256,PSMT8H,indices.data(),indices.size());
    const auto palette_source=apron_palette_source(palette);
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
            apron_draw(state,strip.data(),3,image,palette_source);
            apron_draw(state,strip.data()+1,3,image,palette_source);
        }
    }
    flush_all();
    const auto attachment=hw::scene_attachment();
    const auto picture=hw::scene_picture({color_a,640,448,43412},true,true);
    need(picture.width==w && picture.height==h,"ordinary side triangles lost the field");
    auto color=read_scene_pixels(w,h,"ordinary field strip color");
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
    reset_apron_scene(); hw::scene_extent(w,h,640,448,true);
    auto s=apron_state(color_a);
    apron_solid(s,0,0,640,448,0,bg_rgb,true);
    flush_all();
    std::array<unsigned,128*64> tex{};
    for (unsigned y=0;y<64;++y) for (unsigned x=0;x<128;++x)
        tex[y*128+x]=0x80000000u|((x^y)&1u ? 0xe0c020u : 0x1040d0u);
    const auto image=apron_image(128,64,PSMCT32,tex.data(),sizeof tex);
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
        apron_draw(s,v,3,image);
    }
    flush_all();
    const auto attachment=hw::scene_attachment();
    const auto pic=hw::scene_picture({color_a,640,448,43413},true,true);
    need(pic.width==w && pic.height==h,"static material edge lost native attachment");
    auto color=read_scene_pixels(w,h,"static material RGB");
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
    const auto state=apron_state(color_a);
    for (bool descending : {false,true}) for (bool strict : {true,false}) {
        reset_apron_scene(); hw::scene_extent(w,h,640,448,true);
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
        apron_draw(tri,v,3); flush_all();
        const auto attachment=hw::scene_attachment();
        const auto picture=hw::scene_picture({color_a,640,448,43411},true,true);
        need(picture.width==w && picture.height==h,"depth layers missing native scene");
        auto color=read_scene_pixels(w,h,"depth layers color readback");
        ApronDepthProbe probe;
        const auto depth=probe.read(attachment.depth,w,h);
        const unsigned expected=strict ? front_rgb : tail_rgb;
        // The 4:3 viewport covers physical x=[160,1120) on this 16:9 target.
        const unsigned pixel=(96*h/448)*w+160+160*960/640;
        need((color[pixel]&0xffffffu)==expected,"fractional native Z changed overlapping layer order");
        need(depth[pixel]==std::bit_cast<unsigned>(1800.f/16777216.f),"fractional native Z stored in scene");
    }
    std::cout<<"Overlapping layers: exact integer Z on both slopes, GEQUAL and GREATER\n";
}

std::vector<unsigned> ordinary_scene_pixels(unsigned w,unsigned h,unsigned frame) {
    flush_all();
    const auto picture=hw::scene_picture({color_a,640,448,frame},true,true);
    need(picture.width==w && picture.height==h,"ordinary test scene did not publish");
    return read_scene_pixels(w,h,"ordinary scene readback");
}

void ordinary_discrete_and_scanmask() {
    constexpr unsigned logical_w=640,logical_h=448;
    constexpr auto bg=0x00251b11u, diagonal=0x00d247a3u, point=0x00ffe060u;
    constexpr auto even=0x005968d1u, odd=0x00c4b03du;
    constexpr double sprite_x=252.3125,sprite_y=160.375,sprite_w=27.5,sprite_h=19.25;
    const auto texel=[](int x,int y) { return unsigned(11+13*x)|unsigned((19+11*y)<<8)|0x00490000u; };
    for (const auto &[w,h]:{std::array{2560u,1440u},std::array{2557u,1439u}}) {
        reset_apron_scene(); hw::scene_extent(w,h,logical_w,logical_h);
        auto s=apron_state(color_a);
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
            apron_draw(shape,vertices.data(),vertices.size());
        };
        line(100,70,132,70,0x00406020,0x00e080a0);
        line(211,141,179,109,diagonal,diagonal);
        auto dot=s;
        dot.prim=0;dot.ctx[0].test=0;
        for (int x:{300,639,640}) {
            const auto vertex=make_vertex(x,200,point);
            apron_draw(dot,&vertex,1);
        }
        // GS SCANMSK=2/3 discards even/odd logical rows respectively.
        s.scanmsk=2; apron_solid(s,410,110,38,14,1,odd);
        s.scanmsk=3; apron_solid(s,410,110,38,14,1,even);
        std::array<unsigned,16*16> texture{};
        for (int y=0;y<16;++y) for (int x=0;x<16;++x) texture[y*16+x]=0x80000000u|texel(x,y);
        const auto image=apron_image(16,16,PSMCT32,texture.data(),sizeof texture);
        auto textured=apron_state(color_a);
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
        apron_draw(textured,vertices.data(),vertices.size(),image);
        const auto actual=ordinary_scene_pixels(w,h,43501);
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
            reset_apron_scene(); hw::scene_extent(w,h,logical_w,logical_h);
            auto seed=apron_state(color_a);
            seed.ctx[0].frame=(10u<<16)|(format<<24);
            apron_solid(seed,0,0,logical_w,logical_h,0,0x00251b11,true);
            auto expected=ordinary_scene_pixels(w,h,frame++);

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
                apron_draw(feedback,vertices.data(),vertices.size(),{},{},color_a);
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
            check("identity strips",ordinary_scene_pixels(w,h,frame++));

            apron_solid(seed,96,60,112,139,1,0x008f7395);
            apron_solid(seed,185,129,219,91,1,0x00d247a3);
            apron_solid(seed,409,214,111,98,1,0x003bbf7f);
            expected=ordinary_scene_pixels(w,h,frame++);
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
            check("translated point and bilinear snapshots",ordinary_scene_pixels(w,h,frame++));
            std::cout<<"Ordinary exact framebuffer feedback "<<w<<'x'<<h<<" CT"
                     <<(format==PSMCT24 ? 24 : 32)<<": identity strips, translated point and bilinear pixels\n";
        }
    }
}


// A simulated tick publishes author coefficients, not a finished image.
// Divisible by 4, 6, 33 and 61 so the pixel controls use the exact sample.
constexpr std::int64_t apron_tick_ns=132*61*2069;
std::int64_t apron_time(std::uint64_t token) {return std::int64_t(token)*apron_tick_ns;}
struct ApronPhase {
    std::int64_t n,d;
    double alpha() const {return double(n)/double(d);}
    std::int64_t between(std::uint64_t a,std::uint64_t b) const {
        return apron_time(a)+n*(apron_time(b)-apron_time(a))/d;
    }
};

struct ApronWorldOwner {
    struct Placement {
        scene_source::VisualTime birth;
        visual_state::ObjectOwner object;
        std::shared_ptr<scene_source::VisualWorldChannel> updates=std::make_shared<scene_source::VisualWorldChannel>();
    };
    visual_state::CameraOwner camera;
    std::map<std::pair<std::uint64_t,std::uint64_t>,Placement> placement;
    void publish(scene_source::WorldDraw &draw) {
        const scene_source::VisualTime now{1,apron_time(draw.frame)};
        draw.source.camera.time=now;
        const auto key=std::pair{draw.lifetime,draw.instance};
        auto [it,born]=placement.try_emplace(key);
        auto &owner=it->second;
        if(born)owner.birth=now;
        draw.birth_time=owner.birth;
        auto state=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
            now,owner.object.publish(draw,now),{},camera.publish(draw.source.camera),camera.updates()});
        owner.updates->publish(state);
        draw.visual=std::move(state);
        draw.visual_updates=owner.updates;
    }
};

// A sealed bank carries a visual owner, not necessarily rasterized pixels.
auto resolve_apron_pixels() {
    auto surface=hw::scene_read_surface(fixture_color);
    need(bool(surface),"request the sealed apron color/depth");
    submit();
    post::drain(); // The Vulkan renderer readback must follow the async producer submit.
    return surface;
}

void complete_motion_regression() {
    namespace a=::at1::effect_author;
    namespace s=::at1::vulkan_scene;
    constexpr unsigned w=64,h=48;
    constexpr std::uint64_t first=52401;
    constexpr unsigned clear_rgba=0x80603040u;
    constexpr unsigned authored_z=1u<<18,depth_max=0xffffffu;
    reset_apron_scene(); hw::scene_extent(w,h,w,h);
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
    const auto append=[&](std::uint64_t token,int x,bool flush=true) {
        a::Material depth; depth.depth_write=true;
        // Projected owner input, as for a real HSE part. Local quad, model,
        // view and projection are separate; the scissor of the later
        // producer must still cut the resulting source-time motion.
        a::ImageQuad moving{0,7,{},depth,{},31,19};
        auto &part=moving.source.emplace(a::ImageQuad::Source{});
        part.x={4,4,0,0};part.y={6,0,6,0};part.uv16={0,0,16,16};part.rectangle=true;
        for(unsigned i=0;i<4;++i)part.model[i][i]=part.view[i][i]=part.projection[i][i]=1;
        part.model[3][0]=float(x);part.model[3][1]=12;part.projection[3][2]=float(authored_z);
        auto group=a::Group{{{{0,0,w,h}}},{{7,red,11,false}},{moving}};
        group.owner=101;group.lifetime=19;group.generation=1;
        group.time_ns=apron_time(token);group.visual_epoch=1;
        need(hw::append_authored_scene(hw::scene_attachment(),std::make_shared<const ::at1::effect_author::Group>(group),0,0),"canonical authored projected part");
        if (flush) submit();

        // A second producer reuses the local ordinal with another version,
        // its own origin and different scissor. It occludes the moving part.
        const auto v=[](int x,int y,int u,int v){return a::SpriteVertex{16*x+16,16*y+32,8388608,u,v};};
        const a::ImageQuad hud{0,7,{v(0,0,0,0),v(w,0,16,0),v(0,h,0,16),v(w,h,16,16)},
            depth,a::Scissor{28,16,33,21},62,23};
        group={{{{16,32,w,h}}},{{7,blue,12,false}},{hud}};
        // Both producers enter the same source epoch and clock, as the
        // authored ingress requires even for a stationary foreground.
        group.owner=102;group.lifetime=23;group.generation=1;
        group.time_ns=apron_time(token);group.visual_epoch=1;
        need(hw::append_authored_scene(hw::scene_attachment(),std::make_shared<const ::at1::effect_author::Group>(group),0,0),"canonical authored HUD");
        if (flush) submit();
    };
    const auto seal=[&](std::uint64_t token,bool movie=false) {
        const auto scene=hw::scene_picture({fixture_color,w,h,token},!movie,true);
        need(scene.width==w && scene.height==h,"production display lost mixed-source scene");
        const auto canonical=hw::scene_seal_texture();
        need(bool(canonical),"canonical texture seal failed");
        need(!hw::take_visual_scene(token,layout,apron_time(token)),"scene escaped before its seal encoder");
        submit();
        need(!hw::take_visual_scene(token+1000,layout,apron_time(token)),"scene offered for a different source token");
        auto visual=hw::take_visual_scene(token,layout,apron_time(token));
        need(visual && visual->scene && visual->picture==token && visual->layout==layout &&
             visual->target && visual->target->color()==canonical.color &&
             visual->target->generation()==canonical.generation &&
             visual->target->layout()==s::VisualLayout{layout,canonical.width,canonical.height},
             "scene publication does not own the exact sealed picture");
        need(visual->fixed_sample_ns==(movie ? std::optional{apron_time(token)} : std::nullopt),
             "discrete display must retain the authored source time");
        need(!hw::take_visual_scene(token,layout,apron_time(token)),"scene publication reused after consumption");
        resolve_apron_pixels();
        hw::scene_extent(w,h,w,h);
        return visual;
    };
    const auto read_color=[&](At1VkTexture tex) {
        const vulkan_test::Readback buffer(g_device,w*h*4);
        const auto encoder=at1VkBeginEncoding(g_device);
        copy_to_buffer(encoder,tex,buffer.get(),{w,h,1},{0,w*4,AT1_VK_COPY_STRIDE_UNDEFINED});
        const auto producing=submit_replay(encoder);
        std::array<unsigned,w*h> out{};
        need(buffer.read(sizeof out,out.data(),producing),"motion color readback");
        return out;
    };
    seed(); append(first,12); const auto left=seal(first);
    const auto frozen=read_color(left->target->color());
    need(frozen[0]==clear_rgba,"ordinary CT32 clear color/alpha not reproduced");
    seed(); append(first+1,36,false); const auto right=seal(first+1); // only pending typed draws
    need(left->continuity==right->continuity && left->target->disjoint(*right->target),"source continuity or immutable banks");
    need(read_color(left->target->color())==frozen,"future canonical color overwrote the retained source");
    ApronDepthProbe probe;

    auto td=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size={w,h,1}; td.format=s::Painter::color_format;
    td.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst|At1VkTextureUsage_StorageBinding;
    const auto out=at1VkDeviceCreateTexture(g_device,&td);
    td.format=s::Painter::depth_format; td.usage=At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
    const auto depth=at1VkDeviceCreateTexture(g_device,&td);
    const auto target=s::VisualTarget::retain(left->target->layout(),UINT64_MAX,out,depth,depth_max);
    need(bool(target),"independent intermediate target");
    const auto encode=[&](auto record) {
        const auto encoder=at1VkBeginEncoding(g_device);
        need(record(encoder),"actual producer replay refused");
        submit_replay(encoder);
    };
    encode([&](auto encoder){return left->scene->record_at(apron_time(first),encoder,*target);});
    need(read_color(out)==frozen,"left source replay does not match exact producer pixels");
    const auto replayed_z=probe.read(target->views().depth,w,h);
    // The projected integer Z is normalized by the target's full depth range.
    constexpr float projected_depth=float(authored_z)/float(depth_max+1u);
    need(replayed_z[14*w+14]==std::bit_cast<unsigned>(projected_depth) && replayed_z[14*w+38]==0,
         "later Z writer changed replay of the held endpoint");
    encode([&](auto encoder){return right->scene->record_at(ApronPhase{1,2}.between(first,first+1),encoder,*target);});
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
    // A repeat keeps the same coefficients. A discrete selector keeps the
    // deferred tape at its authored time until its first pixel reader.
    const auto held=seal(first+2);
    need(held->scene==right->scene,"repeated bank invented a new visual scene");
    seed();append(first+3,12);seal(first+3,true);

    at1VkTextureRelease(depth);at1VkTextureRelease(out);
    hw::scene_visual_reset();
    std::cout<<"Complete authored source: exact source seal and ordered foreground coverage across submissions\n";
}

void world_qmap_motion_regression(float x_scale,std::uint64_t first,bool world_fan=false,bool panorama=false,bool replacement=false,bool affine=false,unsigned discrete=0,int model_program=-1,unsigned particle=0,bool verify_held_source=false,bool right_panorama=false,bool partial_panorama=false,unsigned percent=100) {
    using namespace scene_source;
    namespace scene=::at1::vulkan_scene;
    const bool modeled=model_program>=0,skinned=model_program==5,mirrored=particle>=5;
    // The affine case uses distinct immutable tints, so consecutive arena
    // uploads cannot accidentally hide per-instance camera writes.
    const unsigned instances=affine ? 8u : 1u;
    const auto tint_for=[](unsigned i) {return 0x80808080u^(128u*(i&1u))^(0x4000u*(i&2u))^(0x200000u*(i&4u));};
    const unsigned logical_w=panorama ? 640 : 128;
    constexpr unsigned logical_h=80,tbp=0x2200;
    const auto raster=native_video::scene_extent(logical_w,logical_h,percent);
    const auto select_extent=[&] {hw::scene_extent(raster.width,raster.height,logical_w,logical_h,true,x_scale);};
    const auto source=[panorama,affine,particle,right_panorama,partial_panorama](double t) {
        qmap_oracle::Qmap q{};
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
        const auto yaw=-.38*t;
        const auto x=float(std::cos(yaw)), z=float(std::sin(yaw));
        c.axes={Vector{x,0,-z,0},Vector{0,1,0,0},Vector{z,0,x,0}};
        c.eye={float(t*9.5),float(t*3.125),float(t*7.25),1};
        c.bias_zoom={0,0,affine ? float(1+t/4) : 1.f,0};
        c.view={Vector{x,0,z,0},Vector{0,1,0,0},Vector{-z,0,x,0},
                Vector{-x*c.eye[0]+z*c.eye[2],-c.eye[1],-z*c.eye[0]-x*c.eye[2],1}};
        c.projection={Vector{112,0,0,0},Vector{0,98,0,0},Vector{2048,2048,1300,1},Vector{0,0,-2048,0}};
        if(right_panorama || partial_panorama) {
            // The narrow slice occupies the apron but a single reflection
            // cannot cover its entire remaining width. Its valid coverage
            // must not disappear as a result.
            q.anchor={0,1.125f,42.f,1.f};
            const float lo=right_panorama ? (partial_panorama ? 135.f : 100.f) : -145.f;
            const float hi=right_panorama ? 145.f : -135.f;
            q.local={Vector{lo,-8,0,1},Vector{hi,-8,0,1},Vector{lo,8,0,1},Vector{hi,8,0,1}};
            c.axes={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0}};
            c.eye={0,float(t*3.125),0,1};
            c.view={c.axes[0],c.axes[1],c.axes[2],Vector{0,-c.eye[1],0,1}};
        }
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
            world_fan || mirrored ? 0x80808080u : 118u|(111u<<8)|(126u<<16)|(87u<<24),world_fan || mirrored ? 255.f : 231.f};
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
    const auto model_state=[multiply,model_program](const qmap_oracle::Qmap &q,Matrix &model) {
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
        auto skin=std::make_shared<WorldSkin>();
        for(unsigned i=0;i<4;++i) {
            const auto angle=.12f+float(i)*.17f;
            const auto c=std::cos(angle),s=std::sin(angle);
            skin->matrices[i]={Vector{c,0,-s,0},Vector{0,1,0,0},Vector{s,0,c,0},q.anchor};
            skin->matrices[i][3][0]+=float(i)-1.5f+q.camera.eye[0]*(float(i)+1)*.125f;
            skin->matrices[i][3][1]-=q.camera.eye[1]*float(i)*.125f;
        }
        p->skin=std::move(skin);
        return p;
    };
    // A skinned mesh receives its 4 joint matrices from an author. The
    // unclaimed reference below independently computes skinning and raster.
    class SkinJoints final : public WorldAnimation {
        const std::uint64_t begin_,end_;
        const decltype(source) source_;
        const decltype(model_state) state_;
    public:
        SkinJoints(std::uint64_t begin,std::uint64_t end,decltype(source) source,decltype(model_state) state)
            :begin_(begin),end_(end),source_(source),state_(state) {}
        bool sample(std::int64_t time,unsigned joint,Matrix &matrix,Matrix &normal) const override {
            if(joint>=4)return false;
            const auto t=std::clamp(double(time-apron_time(begin_))/double(apron_time(end_)-apron_time(begin_)),0.,1.);
            const auto q=source_(t);
            Matrix model{{{1,0,0,0},{0,1,0,0},{0,0,1,0},q.anchor}};
            const auto pose=state_(q,model);
            matrix=pose->blend()[joint];normal=pose->normal;
            return true;
        }
    };
    const auto skin=skinned ? std::make_shared<const SkinJoints>(first,first+1+verify_held_source,source,model_state) : nullptr;
    if(modeled) {
        float residual=1;Vector prefix{};
        std::vector<WorldNormalPrefix> prefixes;
        for(unsigned i=0;i<4;++i) {
            auto &v=geometry->vertices[i];
            v.uv={v.uv[0]*.5f,v.uv[1]*.5f};
            v.extra={118.f+float(i)*9,111.f-float(i)*7,126.f+float(i)*11,87.f+float(i)*5};
            v.normal={.25f,.375f,.8125f,0};
            if(!skinned)continue;
            const Vector weights{float(i+1)/32.f,3.f/16.f,1.f/8.f,float(4-i)/32.f};
            v.local[3]=weights[0];v.normal[3]=weights[1];v.q=weights[2];v.uv_w=weights[3];
            prefixes.push_back({residual,prefix});
            const auto remain=1.f-(((weights[0]+weights[1])+weights[2])+weights[3]);
            residual*=remain;
            for(unsigned j=0;j<4;++j)prefix[j]=prefix[j]*remain+weights[j];
        }
        if(skinned)geometry->normal_plan=WorldNormalPrefixPlan::explicit_rows(std::move(prefixes));
        if(model_program==4) {geometry->guard_count=2;geometry->guard_previous={Vector{1500,0,0,1},Vector{0,0,0,1}};}
        if(model_program==1)geometry->vertices[3].local={-15,-8,0,1};
    }
    reset_apron_scene(); select_extent();
    const std::array<unsigned,4> texels=right_panorama
        ? std::array{0x60487c1fu,0x60487c1fu,0x60487c1fu,0x60487c1fu}
        : std::array{0x80487c1fu,0x80675492u,0x80309f52u,0x80f04b82u};
    std::shared_ptr<::at1::hd::Image> image;
    if(replacement) {
        image=std::make_shared<::at1::hd::Image>();
        image->width=image->height=2;image->format=4;
        image->blocks=std::vector<unsigned>(texels.begin(),texels.end());
    }
    const auto source_image=apron_image(2,2,PSMCT32,texels.data(),sizeof texels);
    flush_all(); submit();
    unsigned source_prim=right_panorama ? 0x15u : world_fan ? 0x75u : 0x174u;
    if(particle==1)source_prim=0x176u;
    if(mirrored)source_prim&=~0x60u; // Opaque texels isolate geometry and UVs.
    if(discrete)source_prim=0x178u+(discrete-1u);
    if(modeled)source_prim=discrete ? 0x58u+discrete-1u : 0x5cu; // Lit textures, no FGE.
    ApronWorldOwner owner;
    const auto layout=authored_scene::layout.load();
    const auto room=affine ? std::make_shared<RoomVisibility>(
        std::vector<RoomPlacement>{{{0,0,geometry},source(0).anchor}}) : nullptr;
    const auto frame=[&](std::uint64_t token,const qmap_oracle::Qmap &q,bool claimed,double time=0,
                         ApronWorldOwner *control_owner=nullptr,bool capture_cut=false) {
        const unsigned w=logical_w,h=logical_h;
        auto &author=control_owner ? *control_owner : owner;
        hw::scene_visual_audit(token);
        const unsigned color_psm=right_panorama ? PSMCT32 : PSMCT24;
        auto ground=state(0,color_psm,w,h);
        ground.ctx[0].frame=std::uint64_t(w/64)<<16|std::uint64_t(color_psm)<<24;
        ground.ctx[0].scissor=(std::uint64_t(w-1)<<16)|(std::uint64_t(h-1)<<48);
        ground.ctx[0].zbuf=0x0a000080u;
        ground.ctx[0].test=0x30000;
        auto bg=make_sprite({0,0,double(w),h},0x80603040u);
        bg[0].z=bg[1].z=900;
        auto back=ground;back.ctx[0].native_color=color_b;
        queue_state(back,bg,0); submit();
        queue_state(ground,bg,0); submit();
        auto field=ground;
        field.prim=source_prim;
        field.fogcol=0x005f9182u;
        auto &c=field.ctx[0];
        c.xyoffset=(std::uint64_t(2048-h/2)<<36)|(std::uint64_t(2048-w/2)<<4);
        c.tex0=tbp|(1ull<<14)|(1ull<<26)|(1ull<<30)|(1ull<<34);
        c.tex1=right_panorama || mirrored ? 0u : 1u<<5;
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
                // Dot/cross give the mirrored oracle its own shortest-turn solution.
                const auto turn=mirrored ? std::atan2(double(c0)*s1-double(s0)*c1,double(c0)*c1+double(s0)*s1)
                    : std::remainder(angle1-angle0,2*std::acos(-1.0));
                const auto angle=angle0+turn*time;
                cosine=float(std::cos(angle));sinus=float(std::sin(angle));
            }
            const auto x=std::lerp(300.375f,382.625f,t),y=std::lerp(210.625f,165.375f,t);
            particle_state.extent_rotation={particle==5 ? -x : x,particle==6 ? -y : y,cosine,sinus};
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
            if(claimed) {
                // The sampled program 8 consumes the current program 7 expression.
                // Give each publication the producer's model and camera history.
                WorldDraw producing;
                producing.frame=token;producing.lifetime=expression->lifetime;producing.instance=expression->instance;
                producing.geometry=uv_geometry;producing.model=model;producing.source=q;producing.anchor=q.anchor;producing.billboard=q.billboard;producing.program=producer;
                producing.space=WorldSpace::world;
                author.publish(producing);
                expression->camera=producing.source.camera;
                expression->visual=producing.visual;
            }
            program->uv=std::make_shared<WorldUvValue>(expression,token);
        }
        if(world_fan && !panorama) {
            std::array<Reg128,4> view,projection,chart;
            std::memcpy(view.data(),q.camera.view.data(),64);
            std::memcpy(projection.data(),q.camera.projection.data(),64);
            std::memcpy(chart.data(),model.data(),64);
            for(auto &column:chart)column=qmap_oracle::source_product(view,column);
            for(auto &column:chart)column=qmap_oracle::source_product(projection,column);
            for(unsigned i=0;i<4;++i) {
                Reg128 local;std::memcpy(&local,q.local[i].data(),16);
                corners[i]=qmap_oracle::fixed_corner(qmap_oracle::source_product(chart,local));
            }
        } else if(!particle)need(qmap_oracle::qmap_corners(q,corners),"original Qmap projector");
        std::array<Vertex,4> v{};
        for (unsigned i=0;i!=4;++i) {
            const auto &p=corners[i];
            v[i].x=p.w[0]; v[i].y=p.w[1]; v[i].z=std::max(0,std::int32_t(p.w[2]));
            v[i].u=4+(i%2)*23; v[i].v=5+(i/2)*23;
            v[i].r=118; v[i].g=111; v[i].b=126; v[i].a=87; v[i].f=231;
            if(mirrored) { v[i].r=v[i].g=v[i].b=v[i].a=128; v[i].f=255; }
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
                for(auto &column:b)column=qmap_oracle::source_product(a,column);
                return b;
            };
            Matrix translation{{{1,0,0,0},{0,1,0,0},{0,0,1,0},particle_state.translation}};
            const auto view=compose(columns(q.camera.view),columns(particle_state.camera_transform));
            const auto chart=compose(compose(compose(columns(q.camera.projection),view),columns(translation)),columns(model));
            Reg128 center;std::memcpy(&center,q.anchor.data(),16);
            center=qmap_oracle::source_product(chart,center);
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
                    float value=program->blend()[0][column][row]*weights[0];
                    for(unsigned j=1;j<4;++j)value+=program->blend()[j][column][row]*weights[j];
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
            if(skin) {
                constexpr Matrix inverse_bind{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
                auto binding=std::make_shared<WorldSkin>(*program->skin);
                for(unsigned joint=0;joint<4;++joint)
                    binding->joints[joint]={skin,joint,inverse_bind,{1,apron_time(token)}};
                program->skin=std::move(binding);
            }
            if(program && program->uv) {
                flush_all();hw::scene_position(g_commands.size());hw::scene_world_uv_prepare(program->uv);
            }
            WorldDraw object;
            object.resource=object.instance=first;
            object.lifetime=first;object.frame=token;object.geometry=geometry;
            object.source=q;object.anchor=q.anchor;object.billboard=q.billboard;object.tex0=c.tex0;object.prim=field.prim;object.image_source=source_image;
            if(particle) {object.space=WorldSpace::particle;object.particle=particle_state;object.model=model;}
            if(program) {object.program=program;object.space=WorldSpace::world;object.model=model;}
            if(world_fan) {
                if(!panorama){object.space=WorldSpace::world;object.model=model;}
                object.tint=118u|(111u<<8)|(126u<<16)|(87u<<24);object.fog=231;
                if(panorama)object.panorama_edge=right_panorama ? PanoramaEdge::right : PanoramaEdge::left;
            }
            if(image) {
                author.publish(object);
                flush_all();
                hw::SceneWorldDraw native;
                native.object=object;
                const auto &program=compiled_material(field,field.prim);
                native.setup=program.setup;
                native.mip_policy=program.mip_policy;
                native.xy_offset={unsigned(c.xyoffset&65535u),unsigned((c.xyoffset>>32)&65535u)};
                native.color_resource=c.native_color;native.depth_resource=c.native_depth;
                native.width=c.native_width;native.height=c.native_height;
                native.native_image=bind_native_image(native.setup.data(),program.mip_top,source_image);
                native.replacement=hd_replacement(image,0,0,2,2);
                hw::scene_position(g_commands.size());hw::scene_world_draw(std::move(native));
            } else for(unsigned i=0;i<instances;++i) {
                object.instance=first+i;
                if(affine)object.tint=tint_for(i);
                author.publish(object);
                // Fresh control publications use the ordinary GPU visibility
                // path for the same meshes, tints and sampled camera.
                const WorldRoomView member{q.billboard,object.tint,false,object.fog,room,0};
                draw_world_geometry(field,object,nullptr,std::nullopt,nullptr,room && !control_owner ? &member : nullptr);
            }
        } else if(particle==1) {
            const std::array diagonal{v[0],v[3]};apron_draw(field,diagonal.data(),2,source_image);
        } else if(discrete) {
            if(discrete==1)for(unsigned i=model_program==4 ? 2 : 0;i<4;++i)apron_draw(field,v.data()+i,1,source_image);
            else for(unsigned i=0;i<3;i+=discrete==2 ? 2 : 1)apron_draw(field,v.data()+i,2,source_image);
        } else if(panorama) {
            std::array fan{v[0],v[1],v[3],v[2]};
            for(auto &corner:fan){corner.r=118;corner.g=111;corner.b=126;corner.a=87;}
            const auto render_fan=[&] {
                flush_all();
                hw::SceneMaterial material{};
                const auto &setup=material.raster.words;
                const auto &program=compiled_material(field,field.prim);
                material.raster.words=program.setup;
                material.mip_policy=program.mip_policy;
                std::array<hw::ScenePrimitive,2> triangles{};
                for(unsigned i=1;i<3;++i) {
                    const std::array corners{fan[0],fan[i],fan[i+1]};
                    int box[4]{};
                    need(prim_setup::triangle(triangles[i-1],box,corners.data(),
                        int(c.xyoffset&65535u),int((c.xyoffset>>32)&65535u),float(g_scale),
                        setup[10],setup[11],(field.prim&0x100u)!=0,(field.prim&8u)!=0),
                        "independent panorama triangle");
                }
                hw::SceneBatch batch{};
                batch.primitives=triangles;
                batch.materials={&material,1};
                batch.width=c.native_width;batch.height=c.native_height;batch.color_format=setup[3];
                batch.depth_format=setup[6];batch.zte=batch.zwrite=true;
                batch.maxy=h-1;batch.frame=token;
                material.image=bind_native_image(setup.data(),program.mip_top,source_image);
                batch.color_resource=c.native_color;batch.depth_resource=c.native_depth;
                hw::scene_position(g_commands.size());hw::scene_batch(batch,false);
            };
            render_fan();
            const auto left=v[0].x,right=v[1].x,origin=unsigned(c.xyoffset&65535u);
            const bool rectangle=v[2].x==left && v[3].x==right &&
                v[0].y==v[1].y && v[2].y==v[3].y && v[0].y<v[2].y;
            const auto logical_left=(double(left)-origin)/16.0;
            const auto logical_right=(double(right)-origin)/16.0;
            const auto apron=(double(w)/x_scale-w)*.5;
            need(rectangle,"panorama witness must project a rectangle");
            // Build independent geometry only when the authored edge exposes
            // part of the actual aperture, not based on the production shader.
            const bool reflection=right_panorama
                ? logical_right>=w && logical_right<w+apron
                : logical_left<=0. && logical_left> -apron;
            if(partial_panorama) {
                need(reflection && (right_panorama
                    ? logical_left>w && 2*logical_right-logical_left<w+apron
                    : logical_right<0. && 2*logical_left-logical_right> -apron),
                    "narrow panorama witness must leave some uncovered apron");
            } else if(right_panorama) {
                need(logical_right>704. && logical_right<746. &&
                    reflection==(x_scale==.75f),"right panorama aperture witness");
            } else {
                need(reflection,"left panorama aperture witness");
            }
            if(reflection) {
                const auto edge=right_panorama ? right : left;
                for(auto &corner:fan)corner.x=2u*edge-corner.x;
                render_fan();
            }
        } else if(world_fan) {
            for(const auto indices:{std::array{0u,1u,3u},std::array{0u,3u,2u}}) {
                const std::array triangle{v[indices[0]],v[indices[1]],v[indices[2]]};
                apron_draw(field,triangle.data(),3,source_image);
            }
        } else for(unsigned instance=0;instance<instances;++instance) {
            auto vertices=v;
            if(affine) {
                const auto tint=tint_for(instance);
                for(auto &v:vertices) {
                    v.r*=bool(tint&0x80u);v.g*=bool(tint&0x8000u);v.b*=bool(tint&0x800000u);
                }
            }
            for(unsigned i=0;i<(model_program==1 ? 1u : 2u);++i) apron_draw(field,vertices.data()+i,3,source_image);
        }
        flush_all(); submit();
        // The intermediate must still obey this later, nearer writer.
        auto near=ground;
        near.ctx[0].test=0x50000u;
        auto blocker=make_sprite({63,27,9,29},0x809c2859u);
        blocker[0].z=blocker[1].z=affine ? 4060 : 1411;
        queue_state(near,blocker,0);
        flush_all(); submit();
        hw::scene_visual_audit(token);
        const auto depth_view=hw::scene_attachment().depth;
        if(capture_cut) {
            // The effect reads the field and the loader retires that World
            // before the completed bank gets its first display timestamp.
            resolve_apron_pixels();
            hw::scene_world_retire_range(std::uint32_t(first),1,{1,apron_time(token)+1});
        }
        const auto picture=hw::scene_picture({fixture_color,w,h,token},claimed,true);
        if (picture.width!=raster.width || picture.height!=raster.height) {
            std::cerr<<"Qmap picture "<<token<<" "<<picture.reason()<<" "<<picture.width<<'x'<<picture.height<<" detail";
            for (auto d:picture.detail) std::cerr<<' '<<std::hex<<d;
            std::cerr<<std::dec<<'\n';
        }
        auto target=hw::scene_seal_texture();
        need(bool(target) && depth_view,"Qmap source seal");
        ApronDepthProbe probe;
        submit();
        auto pose=hw::take_visual_scene(token,layout,apron_time(token)+2*capture_cut);
        resolve_apron_pixels();
        const auto depth=probe.read(depth_view,raster.width,raster.height);
        select_extent();
        return std::tuple{std::move(target),std::move(pose),depth};
    };
    const auto [w,h]=raster;
    const auto read_color=[&](At1VkTexture t) {
        const vulkan_test::Readback buf(g_device,w*h*4);
        const auto encoder=at1VkBeginEncoding(g_device);
        copy_to_buffer(encoder,t,buf.get(),{w,h,1},{0,w*4,AT1_VK_COPY_STRIDE_UNDEFINED});
        const auto producing=submit_replay(encoder);
        std::vector<unsigned> words(w*h);
        need(buf.read(words.size()*sizeof(unsigned),words.data(),producing),"Qmap color readback");
        return words;
    };
    const auto mesh_before=world_mesh_allocations,bytes_before=world_mesh_bytes,texture_before=world_texture_allocations;
    const auto [left,left_pose,left_z]=frame(first,source(0),true);

    const auto mesh_uploaded=world_mesh_allocations,material_uploaded=world_material_allocations;
    const auto uploaded_camera=world_camera_writes,uploaded_object=world_parameter_writes;
    hw::SceneTexture held_source;
    if (verify_held_source) {
        hw::scene_visual_audit(first+1);
        const auto picture=hw::scene_picture({fixture_color,logical_w,logical_h,first+1},true,true);
        held_source=hw::scene_seal_texture();
        need(picture.width==w && bool(held_source),
             "world hold did not publish the retained source");
        submit();
        need(read_color(held_source.color)==read_color(left.color),"world hold changed the retained source pixels");
        auto retained=hw::take_visual_scene(first+1,layout,apron_time(first+1));
        need(retained && left_pose && retained->scene==left_pose->scene,
             "repeated display bank invented a new authored scene");
        select_extent();
    }
    const auto right_token=first+1+verify_held_source;
    const auto [right,right_pose,right_z]=frame(right_token,source(1),true,1);

    need(left_pose && right_pose && left_pose->scene && right_pose->scene &&
        left_pose->continuity==right_pose->continuity,"no persistent Qmap scene states");
    const auto rgba_a=read_color(left.color),rgba_b=read_color(right.color);
    need(rgba_a!=rgba_b && left_z!=right_z,"Qmap source images were stationary");
    const auto make=[&](At1VkTextureFormat fmt,At1VkTextureUsage usage) {
        auto d=AT1_VK_TEXTURE_DESCRIPTOR_INIT;d.size={w,h,1};
        d.format=fmt;d.usage=usage;return at1VkDeviceCreateTexture(g_device,&d);
    };
    const auto out=make(scene::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TextureBinding|
        At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst|At1VkTextureUsage_StorageBinding);
    const auto z=make(scene::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_TextureBinding|
        At1VkTextureUsage_CopyDst);
    const auto target=scene::VisualTarget::retain(left_pose->target->layout(),UINT64_MAX-2,out,z,0xffffff,x_scale);
    need(bool(target),"world Qmap motion output");
    ApronDepthProbe probe;
    const auto reference_frame=[&](std::uint64_t token,double phase) {
        // With overlapping tinted instances, rounding from independent
        // source-alpha layers can accumulate. Use a fresh, single-key native
        // publication at the independently calculated camera pose for that
        // exact comparison. It cannot sample the live camera history.
        ApronWorldOwner control;
        return frame(token,source(phase),affine,phase,affine ? &control : nullptr);
    };
    // The independently projected source uses integer blend arithmetic;
    // fixed-function Vulkan blending quantizes the RGB result differently.
    // Permit one 8-bit RGB code only for source-alpha blend. Depth and
    // stored alpha remain exact, as do reads of the same retained picture.
    const auto pixel_matches=[tolerance=(!affine && (source_prim&0x40u)) ? 1 : 0](unsigned a,unsigned b) {
        if ((a>>24)!=(b>>24)) return false;
        for (unsigned shift:{0u,8u,16u})
            if (std::abs(int((a>>shift)&255)-int((b>>shift)&255))>tolerance) return false;
        return true;
    };
    const auto matches_source=[&](std::span<const unsigned> actual,std::span<const unsigned> expected) {
        return std::ranges::equal(actual,expected,pixel_matches);
    };
    std::vector<unsigned> midpoint_color,midpoint_depth;
    unsigned n=0;
    for (const auto sample:{ApronPhase{1,4},{1,2},{3,4},{23,61}}) {
        const auto enc=at1VkBeginEncoding(g_device);
        need(right_pose->scene->record_at(sample.between(first,right_token),enc,*target),"GPU Qmap camera sample");
        submit_replay(enc);
        const auto rgba=read_color(out);
        const auto depth=probe.read(target->views().depth,w,h);
        if(right_panorama) {
            const unsigned center=(h/2)*w;
            const auto body=center+(partial_panorama ? 600u : 560u);
            const auto edge=center+(partial_panorama ? 620u : 639u), ground=center+400;
            need(depth[body]==depth[edge] && depth[body]!=depth[ground],
                 "panorama side must retain source depth across its reflected coverage");
            need((rgba[body]>>24)==(rgba[edge]>>24) && (rgba[body]>>24)!=(rgba[ground]>>24),
                 "panorama side must retain source alpha across its reflected coverage");
            if(partial_panorama) {
                need(depth[center+639]==depth[ground] && rgba[center+639]==rgba[ground],
                     "one short reflection must not stretch to the edge");
            }
        }
        if(partial_panorama && !right_panorama) {
            const unsigned center=(h/2)*w;
            need(depth[center+40]==depth[center+20] && depth[center+40]!=depth[center+400],
                 "left panorama entirely outside the classic aperture must still reflect");
        }
        auto [reference,unused,expected_z]=reference_frame(right_token+1+n++,sample.alpha());
        auto expected_rgba=read_color(reference.color);
        if(!matches_source(rgba,expected_rgba) || depth!=expected_z) {
            unsigned color_changes=0,z_changes=0,shown=0;
            for(unsigned p=0;p<w*h;++p) {
                color_changes+=rgba[p]!=expected_rgba[p];z_changes+=depth[p]!=expected_z[p];
                if((!pixel_matches(rgba[p],expected_rgba[p]) || depth[p]!=expected_z[p]) && shown++<8)
                    std::cerr<<"world mismatch "<<p%w<<','<<p/w<<" rgba="<<std::hex<<rgba[p]<<'/'<<expected_rgba[p]
                        <<" z="<<depth[p]<<'/'<<expected_z[p]<<std::dec<<'\n';
            }
            std::cerr<<"world case "<<first<<" differences rgba="<<color_changes<<" depth="<<z_changes<<" alpha="<<sample.alpha()<<'\n';
        }
        need(matches_source(rgba,expected_rgba) && depth==expected_z,
             "Qmap GPU sample differs from independent source camera/raster");
        need(rgba!=rgba_a && rgba!=rgba_b,"Qmap sample repeated a source image");
        if(mirrored) need(depth!=left_z && depth!=right_z,"mirrored particle sample repeated an endpoint depth plane");
        if (sample.n*2==sample.d) {
            midpoint_color=rgba;
            midpoint_depth=depth;
        }
    }
    const auto [control_a,unused_a,control_z_a]=reference_frame(right_token+5,0);
    const auto [control_b,unused_b,control_z_b]=reference_frame(right_token+6,1);
    const auto control_rgba_a=read_color(control_a.color),control_rgba_b=read_color(control_b.color);
    if(!matches_source(rgba_a,control_rgba_a) || !matches_source(rgba_b,control_rgba_b) ||
       control_z_a!=left_z || control_z_b!=right_z) {
        unsigned ca=0,cb=0,za=0,zb=0,bad_a=0,bad_b=0,shown=0;
        for(unsigned p=0;p<w*h;++p) {
            ca+=control_rgba_a[p]!=rgba_a[p];cb+=control_rgba_b[p]!=rgba_b[p];
            za+=control_z_a[p]!=left_z[p];zb+=control_z_b[p]!=right_z[p];
            const bool fail_a=!pixel_matches(rgba_a[p],control_rgba_a[p]);
            const bool fail_b=!pixel_matches(rgba_b[p],control_rgba_b[p]);
            bad_a+=fail_a;bad_b+=fail_b;
            if((control_z_a[p]!=left_z[p] || control_z_b[p]!=right_z[p] || fail_a || fail_b) && shown++<5)
                std::cerr<<"world endpoint "<<p%w<<','<<p/w<<" rgba_a="<<std::hex<<rgba_a[p]<<'/'<<control_rgba_a[p]
                    <<" rgba_b="<<rgba_b[p]<<'/'<<control_rgba_b[p]<<" za="<<left_z[p]<<'/'<<control_z_a[p]
                    <<" zb="<<right_z[p]<<'/'<<control_z_b[p]<<std::dec<<'\n';
        }
        std::cerr<<"world case "<<first<<" endpoint differences rgba="<<ca<<'/'<<cb
                 <<" outside tolerance="<<bad_a<<'/'<<bad_b<<" depth="<<za<<'/'<<zb<<'\n';
    }
    need(matches_source(rgba_a,control_rgba_a) && matches_source(rgba_b,control_rgba_b) &&
        control_z_a==left_z && control_z_b==right_z,"native Qmap changed an original endpoint");

    // Bound the standalone workload to three submissions in flight.
    std::array<At1VkSubmissionIndex,3> pending{};
    unsigned next_submission=0;
    std::chrono::steady_clock::duration record_submit{};
    const auto record=[&](ApronPhase sample) {
        auto &slot=pending[next_submission];
        if (slot>at1VkDeviceGetCompletedSubmissionIndex(g_device)) {
            at1VkDevicePoll(g_device,true,&slot);
            need(at1VkDeviceGetCompletedSubmissionIndex(g_device)>=slot,"retire the oldest sampled submission");
        }
        const auto begin=std::chrono::steady_clock::now();
        const auto enc=at1VkBeginEncoding(g_device);
        need(right_pose->scene->record_at(sample.between(first,right_token),enc,*target),"resident scene sample");
        const auto command=at1VkEncoderFinish(enc);
        need(command,"finish resident scene sample");
        slot=at1VkSubmit(g_device,1,&command);
        need(slot,"submit resident scene sample");
        next_submission=(next_submission+1)%pending.size();
        at1VkCommandBufferRelease(command);at1VkEncoderRelease(enc);
        record_submit+=std::chrono::steady_clock::now()-begin;
    };
    // Discarding recorded motion is checked through the submitted attachment
    // pixels in native-pc-depth-domain, not through an arbitrary uniform page.
    record({1,2});
    record({1,2});

    const auto time_before=record_submit;
    const auto writes_before=world_parameter_writes,object_bytes_before=world_parameter_bytes;
    const auto model_writes_before=world_model_writes,camera_writes_before=world_camera_writes;
    const auto copy_bytes_before=replay_uniform_bytes;
    for(unsigned i=1;i<33;++i) record({i,33});
    const auto micros=std::chrono::duration<double,std::micro>(record_submit-time_before).count()/32.;

    std::cout<<"Resident world: "<<world_mesh_bytes-bytes_before<<" immutable bytes once; 32 visual samples, "
        <<world_parameter_bytes-object_bytes_before+(world_model_writes-model_writes_before)*640+
          (world_camera_writes-camera_writes_before)*128<<" queued parameter bytes, "
        <<replay_uniform_bytes-copy_bytes_before<<" encoder-owned parameter bytes, 0 geometry bytes; record+submit "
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

    if(verify_held_source && !particle) {
        const auto [captured,cut,cut_z]=frame(first+103,source(1),true,1,nullptr,true);
        const auto expected=read_color(reloaded.color);
        need(cut && read_color(captured.color)==expected && cut_z==reloaded_z,"capture changed the completed field");
        auto displayed=cut->target->color();
        if(!cut->can_present_source()) {
            const auto encoder=at1VkBeginEncoding(g_device);
            const auto sample=cut->fixed_sample_ns.value_or(apron_time(first+103)+2);
            need(cut->scene && cut->scene->record_at(sample,encoder,*target),"sample the captured field");
            submit_replay(encoder);
            displayed=out;
        }
        need(read_color(displayed)==expected,"a pre-display retirement erased the captured field");
    }

    // Outstanding frame leases must survive a location/resource unload.
    record({1,2});
    need(read_color(out)==midpoint_color && probe.read(target->views().depth,w,h)==midpoint_depth,
        "post-retirement midpoint changed previously verified RGBA or depth");
    if (particle && held_source) {
        need(read_color(left_pose->target->color())==rgba_a &&
             read_color(held_source.color)==rgba_a,
             "retired particle source lost its original or intervening held image");
    }
    at1VkTextureRelease(z);at1VkTextureRelease(out);
    hw::scene_visual_reset();
    std::cout<<(particle ? "Resident particle center/size/rotation" : skinned ? "Resident HiP skin and lighting" : modeled ? "Resident HiP source clip guard" : discrete ? "GPU logical cells" : replacement ? "Resident DDS material" : panorama ? "Reflected panorama" : world_fan ? "World STQ fan" : "Qmap local strip")
             <<": source controls and four poses (exact depth/alpha, RGB within blend precision), projection "
             <<x_scale<<'\n';
}

void actor_cel_motion_regression(bool ordinary,bool dialogue=false) {
    namespace s=::at1::vulkan_scene;
    namespace a=::ps2::at1_scene_capture::actor_scene;
    constexpr unsigned w=64,h=48,tbp=0x3000,cbp=0x2d00;
    constexpr unsigned bg=0x80362412,left_ink=0x802080d0,right_ink=0x80e06010,front=0x80784a12;
    constexpr std::uint64_t part=a::actor_namespace,life=41;
    reset_apron_scene(); hw::scene_extent(w,h,w,h);
    ApronWorldOwner owner;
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
    const auto palette_source=apron_palette_source(palette);
    constexpr auto cel_owner=at1_tim2_transfer::kNativeSourceBit|0x50000;
    scene_source::ImageSource cel;
    const auto upload_cel=[&](unsigned ink) {
        std::array<std::uint8_t,64> indices{};
        for (unsigned y=0;y<8;++y) for (unsigned x=0;x<8;++x)
            if (ink==1 ? x!=2 : y!=2) indices[y*8+x]=std::uint8_t(ink);
        cel=apron_image(8,8,PSMT8,indices.data(),indices.size(),cel_owner);
        flush_all();submit();
    };
    const auto read_color=[&](At1VkTexture texture) {
        const vulkan_test::Readback buf(g_device,w*h*4);
        const auto enc=at1VkBeginEncoding(g_device);
        copy_to_buffer(enc,texture,buf.get(),{w,h,1},{0,w*4,AT1_VK_COPY_STRIDE_UNDEFINED});
        const auto producing=submit_replay(enc);
        std::vector<unsigned> pixels(w*h);
        need(buf.read(pixels.size()*4,pixels.data(),producing),"actor cel color readback");
        return pixels;
    };
    const auto same_pixels=[&](const auto &actual,const auto &expected) {
        unsigned count{},rgb{},alpha{};
        std::array<unsigned,4> max_error{};
        for (unsigned i=0;i<actual.size();++i) if (actual[i]!=expected[i]) {
            rgb+=(actual[i]&0xffffffu)!=(expected[i]&0xffffffu);
            alpha+=(actual[i]>>24)!=(expected[i]>>24);
            for (unsigned c=0;c<4;++c) max_error[c]=std::max(max_error[c],unsigned(std::abs(
                int((actual[i]>>(8*c))&255u)-int((expected[i]>>(8*c))&255u))));
            if (count<8) std::cerr<<"actor pixel "<<i%w<<','<<i/w<<": actual="<<std::hex
                <<actual[i]<<" expected="<<expected[i]<<std::dec<<'\n';
            ++count;
        }
        if (count) std::cerr<<"actor pixel differences="<<count<<" rgb="<<rgb<<" alpha="<<alpha
            <<" max_rgba="<<max_error[0]<<','<<max_error[1]<<','<<max_error[2]<<','<<max_error[3]<<'\n';
        return count==0;
    };
    auto ink_state=gs;
    ink_state.ctx[0].xyoffset=std::uint64_t(1728*16)|(std::uint64_t(1824*16)<<32);
    const auto draw_dialogue=[&](unsigned reveal,bool authored) {
        ::at1::native_ui::Canvas canvas;
        // The reference is an independent stable canvas owner, so drawing it
        // cannot advance the held dialogue's reveal or open/close timeline.
        canvas.visual_owner={::at1::native_ui::VisualProducer::dialogue,authored ? 1u : 2u,0};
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
        if (!draw_native_ui(ps2::renderer::gpu::canvas_target(ink_state.ctx[0]),canvas,&reason))
            throw std::runtime_error(reason ? reason : "dialogue canvas refused");
    };
    std::optional<ApronDepthProbe> depth_probe;
    std::vector<unsigned> reference_depth;
    if (dialogue) depth_probe.emplace();
    const auto frame=[&](std::uint64_t token,float x,unsigned ink,std::uint64_t name,std::uint64_t lifetime,
                         float span=6,unsigned uv=8,unsigned reveal=0) {
        if (ordinary) hw::scene_visual_audit(token);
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
            object.image_source=cel;object.palette_source=palette_source;
            object.source.version=scene_source::qmap_version;object.source.kind=scene_source::qmap_rectangle;
            object.source.local[0]=object.geometry->vertices[0].local;
            object.source.local[1]=object.geometry->vertices[1].local;
            object.anchor={x+span/2,15,900,1};
            object.billboard={scene_source::Vector{1,0,0,0},scene_source::Vector{0,1,0,0},scene_source::Vector{0,0,1,0}};
            auto &camera=object.source.camera;
            camera.identity=camera.generation=1;camera.sample=token;
            camera.view={scene_source::Vector{1,0,0,0},scene_source::Vector{0,1,0,0},
                         scene_source::Vector{0,0,1,0},scene_source::Vector{0,0,0,1}};
            camera.projection=camera.view;camera.axes=object.billboard;camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
            object.model[0][0]=span/2;object.model[1][1]=3;
            object.uv_transform={4,4,float(uv)/16.f,0.5f};
            owner.publish(object);
            draw_world_geometry(material,object);
        } else {
            // Independent projected corners at the requested sampled pose,
            // without an animation owner or interpolation channel.
            std::array<Vertex,2> stock{};
            const auto origin=material.ctx[0].xyoffset;
            for(unsigned i=0;i<stock.size();++i) {
                auto &corner=stock[i];
                corner.x=unsigned(origin&65535u)+unsigned((x+i*span)*16.f);
                corner.y=unsigned((origin>>32)&65535u)+(12+i*6)*16;
                corner.z=900;corner.r=corner.g=corner.b=corner.a=128;
                corner.u=uv+i*64;corner.v=8+i*64;corner.q=1;corner.f=255;
            }
            if (ordinary) {
                // Native source-over uses fractional attachment blending;
                // the raw Screen alpha-test path rounds its signed integer
                // product first. Compare exact native pixels against literal
                // projected corners, without the actor's model or history.
                auto mesh=std::make_shared<scene_source::WorldGeometry>();
                mesh->revision=1;mesh->count=2;mesh->topology=scene_source::WorldTopology::rectangle;
                for (unsigned i=0;i<stock.size();++i) {
                    auto &vertex=mesh->vertices[i];
                    vertex.local={float(stock[i].x)/16.f,float(stock[i].y)/16.f,float(stock[i].z),1};
                    vertex.uv={float(stock[i].u)/16.f,float(stock[i].v)/16.f};
                    vertex.rgba=0x80808080u;
                }
                scene_source::WorldDraw control;
                control.resource=0x514d4150;control.instance=1;control.lifetime=1;control.frame=token;
                control.geometry=std::move(mesh);control.space=scene_source::WorldSpace::world;
                control.tex0=material.ctx[0].tex0;control.prim=0x156;
                control.image_source=cel;control.palette_source=palette_source;
                control.source.version=scene_source::qmap_version;control.source.kind=scene_source::qmap_rectangle;
                control.source.local[0]=control.geometry->vertices[0].local;
                control.source.local[1]=control.geometry->vertices[1].local;
                auto &camera=control.source.camera;
                camera.identity=2;camera.generation=1;camera.sample=token;
                camera.view=camera.projection=control.model;
                camera.axes={control.model[0],control.model[1],control.model[2]};
                camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
                draw_world_geometry(material,control);
            } else apron_draw(material,stock.data(),int(stock.size()),cel,palette_source);
        }
        if (dialogue) {
            if (reveal) draw_dialogue(reveal,bool(name));
            else flush_all();
            queue_state(gs,occluder,0);
        }
        flush_all();submit();
        hw::scene_picture({fixture_color,w,h,token},bool(name),true);
        const auto seal=hw::scene_seal_texture();
        need(bool(seal),"actor native color seal");submit();
        auto motion=hw::take_visual_scene(token,layout,apron_time(token));
        need(motion && motion->picture==token && motion->layout==layout && motion->target &&
             motion->target->color()==seal.color && motion->target->generation()==seal.generation &&
             motion->target->layout()==s::VisualLayout{layout,seal.width,seal.height},
             "actor or control publication must own the exact sealed picture");
        if (name) need(motion->scene && !motion->fixed_sample_ns,"actor motion endpoint retention");
        else if (motion->scene) {
            // The independent control has no authored clock. Its deferred
            // tape is sampled at its fixed source time.
            need(motion->fixed_sample_ns==0,"ordinary control invented a live motion sample");
        } else need(motion->source_pixels_current && motion->can_present_source() && !motion->fixed_sample_ns,
                    "ordinary control must certify its exact physical color");
        const auto surface=resolve_apron_pixels();
        if (dialogue && !name) reference_depth=depth_probe->read(surface.depth,w,h);
        auto pixels=read_color(seal.color);
        hw::scene_extent(w,h,w,h);
        return std::pair{std::move(motion),std::move(pixels)};
    };
    if (dialogue) {
        auto [left,left_rgb]=frame(52601,18.25f,1,part,life,6,8,1);
        auto [right,right_rgb]=frame(52602,24.25f,2,part,life,6,8,2);
        need(left->continuity==right->continuity,"dialogue or changed reveal broke the moving world pair");
        const auto pixel=[&](const auto &rgb,unsigned x,unsigned y){return rgb[y*w+x]&0xffffffu;};
        need(pixel(left_rgb,18,14)!=(left_ink&0xffffffu) && pixel(left_rgb,21,14)==(front&0xffffffu),
             "left native ink and subsequently drawn foreground must both be visible");
        need(pixel(right_rgb,27,14)!=(bg&0xffffffu) && pixel(right_rgb,27,14)!=(right_ink&0xffffffu) &&
             pixel(left_rgb,27,14)==(bg&0xffffffu),
             "right source did not publish a distinct reveal");
        auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        desc.size={w,h,1};desc.mipLevelCount=1;
        desc.format=s::Painter::color_format;
        desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TextureBinding|
            At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst|At1VkTextureUsage_StorageBinding;
        const auto color=at1VkDeviceCreateTexture(g_device,&desc);
        desc.format=s::Painter::depth_format;
        desc.usage=At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
        const auto depth=at1VkDeviceCreateTexture(g_device,&desc);
        const auto target=s::VisualTarget::retain(left->target->layout(),UINT64_MAX,color,depth,0xffffff,
                                                     left->target->views().x_scale);
        need(bool(target),"dialogue interpolation target");
        const auto record=[&](const auto &a,const auto &b,unsigned step) {
            const auto encoder=at1VkBeginEncoding(g_device);
            need(b->scene->record_at(ApronPhase{step,6}.between(a->picture,b->picture),encoder,*target),"ordered dialogue sample refused");
            submit_replay(encoder);
        };
        for (unsigned step=1;step<6;++step) {
            record(left,right,step);
            // Ordinary draws at the independently calculated pose, with
            // the same source-owned left ink and subsequent foreground.
            const auto [unmarked,expected]=frame(52602+step,18.25f+step,1,0,0,6,8,1);
            need(unmarked && same_pixels(read_color(color),expected),"retained ink order, blend or reveal differed from source");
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
        need(open_before->continuity==opens->continuity && opens->continuity==closes->continuity,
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

        hw::scene_visual_reset(); // no cached ink for the forced failed allocation
        refuse_held_canvas=true;
        bool refused=false;
        try {
            frame(52620,18.25f,1,part,life,6,8,1);
        } catch(const std::runtime_error &error) {
            refused=std::string_view(error.what())=="cannot allocate native canvas storage";
        }
        need(!refuse_held_canvas && refused,"native canvas allocation failure was swallowed");
        at1VkTextureRelease(depth);at1VkTextureRelease(color);
        hw::scene_visual_reset();
        std::cout<<"Ordered dialogue "<<(ordinary ? "CT24" : "CT32")
                 <<": five exact interior poses, held reveal and open/close, depth/foreground order, unchanged endpoints and refusal\n";
        return;
    }
    auto [left,left_rgb]=frame(52601,18.25f,1,part,life);
    auto [right,right_rgb]=frame(52602,22.25f,2,part,life);
    need(left->continuity==right->continuity,"same actor cannot move through a decoded cel replacement");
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
    auto td=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size={w,h,1};td.format=s::Painter::color_format;
    td.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst|At1VkTextureUsage_StorageBinding;
    const auto out=at1VkDeviceCreateTexture(g_device,&td);
    td.format=s::Painter::depth_format;
    td.usage=At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
    const auto depth=at1VkDeviceCreateTexture(g_device,&td);
    const auto target=s::VisualTarget::retain(left->target->layout(),UINT64_MAX,out,depth,0xffffff,left->target->views().x_scale);
    need(bool(target),"actor midpoint target");
    upload_cel(0); // the new source publication cannot replace either retained cel
    const auto enc=at1VkBeginEncoding(g_device);
    need(right->scene->record_at(ApronPhase{1,2}.between(left->picture,right->picture),enc,*target),"actor-only midpoint encode");
    submit_replay(enc);
    need(same_pixels(read_color(out),reference),"midpoint does not match independently drawn left cel at the new origin");
    // Keep each actual pair through its final assertion, then return its seed
    // lease before the next source. Cuts cannot reset the bounded pool while
    // its prior endpoints are still owned.
    const auto sample_after=[&](const auto &before,const auto &after) {
        const auto encoder=at1VkBeginEncoding(g_device);
        need(after->scene->record_at(ApronPhase{1,2}.between(before->picture,after->picture),encoder,*target),
             "actor boundary sample unavailable");
        submit_replay(encoder);
        return read_color(out);
    };
    left.reset();
    auto [cut,cut_rgb]=frame(52604,18.25f,1,part,life+1);
    need(sample_after(right,cut)==right_rgb,"recycled actor lifetime borrowed the next pose");
    right.reset();
    auto [other,other_rgb]=frame(52605,22.25f,2,part+4,life+1);
    need(sample_after(cut,other)==cut_rgb,"unrelated actor part borrowed the next pose");
    cut.reset();
    auto [resized,resized_rgb]=frame(52606,18.25f,1,part+4,life+1,5);
    const auto scaled=sample_after(other,resized);
    need(scaled!=other_rgb && scaled!=resized_rgb,"actor scale stayed at an endpoint");
    other.reset();
    auto [jump,jump_rgb]=frame(52607,40.25f,2,part+4,life+1,5);
    const auto translated=sample_after(resized,jump);
    need(translated!=resized_rgb && translated!=jump_rgb,"world actor translation stayed at an endpoint");
    resized.reset();
    auto [changed_uv,changed_rgb]=frame(52608,38.25f,1,part+4,life+1,5,24);
    const auto uv_sample=sample_after(jump,changed_uv);
    need(uv_sample!=jump_rgb && uv_sample!=changed_rgb,"actor UV and translation stayed at an endpoint");
    at1VkTextureRelease(depth);at1VkTextureRelease(out);
    hw::scene_visual_reset();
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
        auto value=std::make_shared<WorldUvValue>(expression,17);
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
    const auto bits=[](float value){return std::bit_cast<unsigned>(value);};
    const std::vector<std::array<unsigned,2>> expected{{bits(.25f),bits(.125f)},
        {bits(.375f),bits(.4375f)},{257u,0xfffffffeu},{130u,0xffffffe4u},{bits(8.125f),bits(-1.75f)},
        {bits(.4375f),bits(.59375f)},{bits(.25f),0xfeffffffu},{0x80000000u,0x7fc01234u}};
    const auto submissions=queue_submits;
    const auto dispatches=world_uv_dispatches;
    need(*world_uv_words(values[6])==expected[6],"recursive UV endpoint lost its predecessor's raw bits");
    for(std::size_t i=0;i<values.size();++i)output[i]=world_uv_words(values[i]).value();
    need(output==expected,"authored UV generated/raw values changed source bits");
    for(auto &value:values)value->retire_source();
    for(std::size_t i=0;i<values.size();++i)output[i]=world_uv_words(values[i]).value();
    need(output==expected,"retiring render operands changed checkpoint UV words");
    need(queue_submits==submissions && world_uv_dispatches==dispatches,
         "authored UV checkpoint submitted GPU work");
    std::cout<<"Authored UV history: recursive offsets, raw color, position and anchor survive retirement.\n";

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
    object.billboard={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0}};
    auto &camera=object.source.camera;
    camera.identity=camera.generation=camera.sample=1;
    camera.view={Vector{1,0,0,0},Vector{0,1,0,0},Vector{0,0,1,0},Vector{0,0,0,1}};
    camera.projection=camera.view;camera.axes=object.billboard;camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
    auto ground=state(0,PSMCT24);
    ground.ctx[0].zbuf=0x0a000080u;
    ground.ctx[0].test=0x30000u;
    auto material=ground;
    material.ctx[0].test=0x50000u;
    auto alternate=material;
    alternate.ctx[0].frame|=std::uint64_t(255)<<32; // a distinct, live red-channel write mask
    struct Result { std::vector<unsigned> rgba,depth; unsigned passes{}; std::uint64_t writes{},bytes{},materials{}; };
    const auto run=[&](bool separate) {
        reset_apron_scene(true);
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
            object.anchor={float(18+i%7),float(15+i%5),float(20+(i*13)%37),1};
            object.tint=0x80000000u | (11u+i*2)<<16 | (89u-i*2)<<8 | (41u+i);
            draw_world_geometry(alternate_material && i%2 ? alternate : material,object);
            if(separate)submit();
        }
        submit();
        const auto pic=hw::scene_picture({fixture_color,width,height,object.frame},true);
        need(pic.width==w && pic.height==h,"joined world fixture lost its QHD target");
        // Sealing publishes the visual scene; requesting the named surface
        // records the resolve before either attachment is read back.
        const auto surface=hw::scene_read_surface(fixture_color);
        need(bool(surface),"joined world fixture has no named color/depth surface");
        const auto depth=at1VkTextureAddRef(surface.depth);
        need(depth!=nullptr,"joined world fixture has no readable depth view");
        const vulkan_test::Readback buffer(g_device,std::uint64_t(w)*h*4);
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        const auto producing=seal_scene_pixels(buffer.get(),w*4).second;
        result.rgba.resize(w*h);
        need(buffer.read(result.rgba.size()*4,result.rgba.data(),producing),"joined world color readback");
        ApronDepthProbe probe;
        result.depth=probe.read(depth,w,h);
        at1VkTextureRelease(depth);
        result.passes=render_passes-before;
        result.writes=native_parameter_queue_writes-writes;
        result.bytes=native_parameter_queue_bytes-bytes;
        result.materials=world_material_allocations-materials;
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
    need(init(nullptr)&&g_scale==1,"offscreen GPU");
    if (test=="depth-layers") { triangle_depth_layers(); projected_field_strips(); static_material_at_native_edge(); return 0; }
    if (test=="alpha-edge") { triangle_alpha_edge(); return 0; }
    if (test=="center-clip") { center_clip_regression(); wide_clear_scanout(); retained_bank_writes(); depth_reseed_keeps_rgb(); return 0; }
    if (test=="ordinary-discrete") { ordinary_discrete_and_scanmask(); return 0; }
    if (test=="ordinary-feedback") { ordinary_feedback_pixels(); return 0; }
    if (test=="stock-stream" || test=="stock-stream-reference") {
        const bool reference=test=="stock-stream-reference";
        world_pass_join_regression(545,640,448,reference);
        world_pass_join_regression(34,640,448,reference,true);return 0;
    }
    if (test=="complete-motion") { complete_motion_regression(); return 0; }
    if(test=="world-uv-history" || test=="world-uv-motion") {
        world_uv_history_regression();
        if(test=="world-uv-motion")world_qmap_motion_regression(3.f/4,70101,false,false,false,false,0,8);
        return 0;
    }
    if (test=="particle-motion") {
        for(unsigned mode=1;mode<=4;++mode)
            world_qmap_motion_regression(3.f/4,70001+mode*8,false,false,false,false,0,-1,mode);
        return 0;
    }
    if (test=="mirrored-particle-motion") {
        world_qmap_motion_regression(3.f/4,70041,false,false,false,false,0,-1,5,true); // mirrored X
        world_qmap_motion_regression(1.f,70049,false,false,false,false,0,-1,6,true); // mirrored Y
        return 0;
    }
    if (test=="world-qmap-motion") {
        world_pass_join_regression();
        world_qmap_motion_regression(1.f,69801);       // 4:3
        world_qmap_motion_regression(5.f/6,69809);     // 16:10
        world_qmap_motion_regression(3.f/4,69817,false,false,false,false,0,-1,0,true); // 16:9 with an exact held transport tick
        world_qmap_motion_regression(3.f/4,69825,true); // world transform, quantized perspective STQ and instance material
        world_qmap_motion_regression(3.f/4,69833,true,true); // authored panorama side is another GPU instance
        world_qmap_motion_regression(3.f/4,69857,true,true,false,false,0,-1,0,false,true); // right panorama apron
        world_qmap_motion_regression(5.f/6,69865,true,true,false,false,0,-1,0,false,true); // narrower frame already covered
        world_qmap_motion_regression(3.f/4,69873,true,true,false,false,0,-1,0,false,true,true); // short right apron
        world_qmap_motion_regression(3.f/4,69881,true,true,false,false,0,-1,0,false,false,true); // left panel entirely outside classic aperture
        world_qmap_motion_regression(3.f/4,69841,false,false,true); // retained DDS payload and the original filter
        world_qmap_motion_regression(3.f/4,69849,false,false,false,true); // retail affine camera W=1024 and zoom
        world_qmap_motion_regression(1.f,69901,false,false,false,false,1); // authored logical point cells
        world_qmap_motion_regression(3.f/4,69909,false,false,false,false,2); // signed line coverage and byte attributes
        world_qmap_motion_regression(5.f/6,69917,false,false,false,false,3); // connected line order and nonbinary aperture
        // The physical sample test must not round a projected fractional
        // edge onto the center of the adjacent pixel at 150% render scale.
        world_qmap_motion_regression(5.f/6,69957,false,false,false,false,3,-1,0,false,false,false,150);
        world_qmap_motion_regression(3.f/4,69925,false,false,false,false,0,5); // HiP weighted pose and source normal recurrence
        world_qmap_motion_regression(1.f,69933,false,false,false,false,1,4); // source clip history across descriptors
        world_qmap_motion_regression(3.f/4,69941,false,false,false,false,0,1); // source backface rejection and strip parity
        world_qmap_motion_regression(3.f/4,69949,false,false,false,false,1); // fractional point edges at pixel centers
        return 0;
    }
    if (test=="actor-cel-motion" || test=="ordinary-actor-cel-motion") { actor_cel_motion_regression(test=="ordinary-actor-cel-motion"); return 0; }
    if (test=="dialogue-motion" || test=="ordinary-dialogue-motion") { actor_cel_motion_regression(test=="ordinary-dialogue-motion",true); return 0; }
    throw std::runtime_error("unknown native field regression");
}
}
}

int main(int argc,char **argv) try {
    struct RendererLifetime {
        ~RendererLifetime() { ps2::renderer::gpu::shutdown(); }
    } renderer_lifetime;
    std::cout<<std::unitbuf;
    return ps2::renderer::gpu::field_regression(argc==2 ? std::string_view(argv[1]) : "depth-layers");
}
catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
