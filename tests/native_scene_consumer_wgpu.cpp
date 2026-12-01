// Native scene fixtures: source-owned color/depth and immutable image values.
#include "gs/gpu/gpu.cpp"
#include "gs/gpu/bounded_readback.hpp"
#include "at1/effect_author.hpp"
#include <iostream>
#include <stdexcept>

namespace { unsigned render_passes{}, queue_submits{}; }
extern "C" At1HalRenderPass __real_at1HalEncoderBeginRenderPass(At1HalEncoder,const At1HalRenderPassDescriptor *);
extern "C" At1HalRenderPass __wrap_at1HalEncoderBeginRenderPass(At1HalEncoder encoder,const At1HalRenderPassDescriptor *desc) {
    ++render_passes;return __real_at1HalEncoderBeginRenderPass(encoder,desc);
}
extern "C" At1HalSubmissionIndex __real_at1HalSubmit(At1HalQueue,std::size_t,const At1HalCommandBuffer *);
extern "C" At1HalSubmissionIndex __wrap_at1HalSubmit(At1HalQueue queue,std::size_t size,const At1HalCommandBuffer *commands) {
    ++queue_submits;return __real_at1HalSubmit(queue,size,commands);
}
namespace ps2::gs::gpu {
namespace {
constexpr unsigned width=64,height=48,pw=157,ph=117,pitch=768,bg=0x302010;
constexpr std::uint64_t fixture_color=0xf1c001u,fixture_depth=0xf1d001u;
void need(bool ok,const char *why) {if(!ok)throw std::runtime_error(why);}
bool read_replay_buffer(At1HalBuffer source,std::uint64_t bytes,void *out) {
    if(!source || !out || !bytes || bytes>at1HalBufferGetSize(source))return false;
    auto descriptor=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    descriptor.size=bytes;descriptor.usage=At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst;
    const auto staging=at1HalDeviceCreateBuffer(g_device,&descriptor);if(!staging)return false;
    const auto encoder=at1HalBeginEncoding(g_device,nullptr);
    at1HalEncoderCopyBufferToBuffer(encoder,source,0,staging,0,bytes);
    const auto command=at1HalEncoderFinish(encoder,nullptr);
    at1HalSubmit(g_queue,1,&command);at1HalCommandBufferRelease(command);at1HalEncoderRelease(encoder);
    std::atomic_int status{};
    auto callback=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;callback.userdata1=&status;
    callback.callback=[](At1HalMapAsyncStatus result,At1HalStringView,void *owner) {
        *static_cast<std::atomic_int *>(owner)=result==At1HalMapAsyncStatus_Success?1:-1;
    };
    at1HalBufferMapAsync(staging,At1HalMapMode_Read,0,bytes,callback);
    while(!status)at1HalDevicePoll(g_device,true,nullptr);
    const auto *mapped=status==1 ? at1HalBufferGetConstMappedRange(staging,0,bytes) : nullptr;
    if(mapped)std::memcpy(out,mapped,bytes);
    if(status==1)at1HalBufferUnmap(staging);at1HalBufferRelease(staging);
    return mapped!=nullptr;
}
using Sprite=std::array<Vertex,2>;
struct Quad {double x,y,w,h,u{},v{},du{},dv{};};
State state(unsigned fbp,unsigned fsm,unsigned logical_width=width,unsigned logical_height=height) {
    State s{};s.prmodecont=s.colclamp=1;s.prim=6;
    auto &c=s.ctx[0];c.frame=(fbp/32)|(1ull<<16)|(std::uint64_t(fsm)<<24);
    c.scissor=(std::uint64_t(logical_width-1)<<16)|(std::uint64_t(logical_height-1)<<48);c.zbuf=1ull<<32;
    c.native_color=fixture_color;c.native_depth=fixture_depth;
    c.native_width=logical_width;c.native_height=logical_height;
    return s;
}
Sprite make_sprite(const Quad &q,unsigned color) {
    Sprite v{};
    for(unsigned i=0;i<2;++i) {
        v[i].x=unsigned(16*(q.x+i*q.w));v[i].y=unsigned(16*(q.y+i*q.h));
        v[i].u=unsigned(16*(q.u+i*q.du));v[i].v=unsigned(16*(q.v+i*q.dv));
        v[i].q=1;v[i].r=color;v[i].g=color>>8;v[i].b=color>>16;v[i].a=128;
    }
    return v;
}
void initialize_fixture_target(const State &state) {
    const auto &c=state.ctx[(state.prim>>9)&1u];
    const auto fbp=unsigned(c.frame&0x1ffu)*32u,fbw=unsigned(c.frame>>16)&63u,psm=unsigned(c.frame>>24)&63u;
    const auto zbp=unsigned(c.zbuf&0x1ffu)*32u,zpsm=0x30u|(unsigned(c.zbuf>>24)&15u);
    std::array<hw::SceneSurfaceBinding,2> bindings{hw::SceneSurfaceBinding{c.native_color,c.native_depth,
        psm,zpsm,c.native_width,c.native_height},{}};
    for(const auto &prior:hw::scene_surface_bindings())
        if(prior.color && prior.color!=c.native_color && hw::scene_read_color(prior.color))bindings[1]=prior;
    hw::scene_surface_bindings(bindings);
    hw::SceneBatch target{};target.fbp=fbp;target.fbw=fbw;target.fpsm=psm;target.zbp=zbp;target.zpsm=zpsm;
    target.color_resource=c.native_color;target.depth_resource=c.native_depth;target.initialize_surfaces=true;
    hw::scene_display_target(target);
}
void queue_vertices(const State &s,std::span<const Vertex> vertices,unsigned at,
                    owned_image::TextureLease image={},std::uint64_t surface=0) {
    initialize_fixture_target(s);
    ++g_setup_generation;draw(s,vertices.data(),int(vertices.size()));
    auto &b=g_batch;
    need(b.prims.size()==kPrimWords && b.setups.size()==kSetupWords,"expected one native sprite setup");
    if(image || surface) {b.images.resize(1);b.images[0].texture=std::move(image);b.images[0].surface=surface;}
    auto batch=scene_input(b,b.prims.data(),1);
    hw::scene_position(at);record_scene_input(b,batch,~0u);reset_batch();
}
void queue_state(const State &s,const Sprite &vertices,unsigned at,
                 owned_image::TextureLease image={},std::uint64_t surface=0) {
    queue_vertices(s,vertices,at,std::move(image),surface);
}
void copy_scene_color(At1HalEncoder encoder,At1HalBuffer output,unsigned row_pitch,std::uint64_t resource=fixture_color) {
    const auto source=hw::scene_read_color(resource);need(bool(source),"read named native scene color");
    auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=source.color;
    auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=output;
    to.layout.bytesPerRow=row_pitch;to.layout.rowsPerImage=source.height;
    const At1HalExtent3D size{source.width,source.height,1};
    at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
}
int cold_states() {
    need(g_pc_scene,"production headless scene init");
    hw::scene_extent(pw,ph,width,height);
    auto clear=state(0,PSMCT24);
    clear.ctx[0].zbuf=0x01000080u; // Z24, disjoint base 0x1000
    clear.ctx[0].test=0x30000; // ZTE, ALWAYS
    const auto sprite=[&](const State &s,double x,double w,unsigned color,unsigned alpha,unsigned z) {
        auto v=make_sprite({x,0,w,height,0,0,0,0},color);
        for (auto &p:v) {p.a=alpha; p.z=z;}
        queue_state(s,v,0);
    };
    sprite(clear,0,width,bg,128,11);
    auto split=clear;
    split.prim|=64u;
    split.ctx[0].alpha=0x44; // source over with vertex alpha
    split.ctx[0].test=0x50000|(2u<<12)|(64u<<4)|(5u<<1)|1u; // GEQUAL Z; AFAIL=ZB_ONLY
    constexpr unsigned green=0x0040c020, blue=0x00c02040;
    sprite(split,0,16,green,32,32);    // colour rejected, depth written
    sprite(split,16,16,green,128,32); // colour and depth written
    auto probe=clear;
    probe.ctx[0].zbuf|=1ull<<32;
    probe.ctx[0].test=0x50000;
    sprite(probe,0,width,blue,128,20); // blocked in both split regions, passes elsewhere
    constexpr hw::SceneDisplay display{fixture_color,width,height,1};
    const auto pic=hw::scene_picture(display,true,true);
    need(pic.width==pw && pic.height==ph,"cold-state scene selection");
    const auto output=make_buffer(pitch*ph,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
    const auto sealed=hw::scene_seal_texture();need(bool(sealed),"seal native color texture");
    hw::scene_prepare(nullptr);
    const auto enc=at1HalBeginEncoding(g_device,nullptr);
    hw::scene_encode(enc,0,nullptr,nullptr);
    hw::scene_submitted();
    copy_scene_color(enc,output,pitch);
    const auto buf=at1HalEncoderFinish(enc,nullptr);
    at1HalSubmit(g_queue,1,&buf);
    at1HalCommandBufferRelease(buf); at1HalEncoderRelease(enc);
    std::array<unsigned,pitch*ph/4> pixels{};
    need(read_replay_buffer(output,sizeof pixels,pixels.data()),"cold-state readback");
    at1HalBufferRelease(output);
    for (unsigned y=0;y<ph;++y) for (unsigned x=0;x<pw;++x) {
        const unsigned area=(2*x+1)*width;
        const auto expected=area<32*pw ? bg : area<64*pw ? green : blue;
        need((pixels[y*pitch/4+x]&0xffffffu)==expected,"split depth/alpha or opaque colour changed");
    }
    std::cout<<"cold CT24 states: opaque clear and ordered alpha-fail-depth matched in all "<<pw*ph<<" pixels\n";
    return 0;
}

int authored_batch() {
    namespace author=::at1::effect_author;
    need(g_pc_scene,"production headless authored scene init");
    hw::scene_extent(pw,ph,width,height);
    auto seed=state(0,PSMCT24);
    seed.ctx[0].zbuf=0x01000080u;
    seed.ctx[0].test=0x30000;
    queue_state(seed,make_sprite({0,0,width,height},bg),0);

    const auto white=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{255,255,255,255}}});
    const auto append=[&](unsigned at,int left,int right,int z,std::array<float,4> color,bool write=true) {
        hw::scene_position(at);
        author::Group g;
        g.surfaces={{{0,0,width,height}}};
        g.images={{1,author::Image::Rgba{white},1,false}};
        const auto v=[z](int x,int y,int u,int v) {return author::SpriteVertex{16*x,16*y,z,u,v};};
        g.passes.emplace_back(author::ImageQuad{0,1,{v(left,0,0,0),v(right,0,16,0),
            v(left,height,0,16),v(right,height,16,16)}, {color,author::Material::Blend::source_over,{},write}, {}});
        need(hw::append_authored_scene(hw::scene_attachment(),g),"authored work rejected");
    };
    append(1,0,width/2,200,{1,0,0,1});
    append(1,0,width,100,{0,1,0,1});
    append(2,0,width/4,250,{0,0,1,1},false);
    auto barrier=seed;
    barrier.ctx[0].zbuf|=1ull<<32;
    queue_state(barrier,make_sprite({width/4,0,width/4,height},0x00ffff),2); // ordinary scene draw at same position
    append(2,0,width/2,190,{0,1,1,1}); // ordered depth blocks this
    append(2,width/2,width,150,{1,0,1,1});
    append(3,0,width,75,{1,1,1,1}); // same views/state, but a new canonical command position

    constexpr hw::SceneDisplay display{fixture_color,width,height,1};
    const auto pic=hw::scene_picture(display,true,true);
    need(pic.width==pw && pic.height==ph,"authored scene selection");
    const auto output=make_buffer(pitch*ph,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
    hw::scene_position(4);
    const auto sealed=hw::scene_seal_texture();need(bool(sealed),"seal native color texture");
    hw::scene_prepare(nullptr);
    const auto encoder=at1HalBeginEncoding(g_device,nullptr);

    hw::scene_encode(encoder,0,nullptr,nullptr);


    hw::scene_encode(encoder,1,nullptr,nullptr);


    hw::scene_encode(encoder,4,nullptr,nullptr);


    copy_scene_color(encoder,output,pitch);
    const auto commands=at1HalEncoderFinish(encoder,nullptr);
    at1HalSubmit(g_queue,1,&commands);
    at1HalCommandBufferRelease(commands);
    at1HalEncoderRelease(encoder);
    hw::scene_submitted();
    std::array<unsigned,pitch*ph/4> pixels{};
    need(read_replay_buffer(output,sizeof pixels,pixels.data()),"authored scene readback");
    at1HalBufferRelease(output);
    for (unsigned y=0;y<ph;++y) for (unsigned x=0;x<pw;++x) {
        const unsigned u=(2*x+1)*width;
        const auto expected=u<(width/2)*pw ? 0xff0000u : u<width*pw ? 0x00ffffu : 0xff00ffu;
        need((pixels[y*pitch/4+x]&0xffffffu)==expected,"authored color/depth or source interleave changed");
    }
    hw::authored_scene_device_reset();
    std::cout<<"authored consumer: 6 authored draws in 4 passes; source draw and command boundary unchanged; "
             <<pw*ph<<" color/depth-dependent pixels matched\n";
    return 0;
}

int authored_capacity(unsigned limit) {
    namespace author=::at1::effect_author;
    need(g_pc_scene,"production headless authored scene init");
    const auto submits=queue_submits;
    auto seed=state(0,PSMCT24);
    seed.ctx[0].zbuf=0x01000080u; seed.ctx[0].test=0x30000;
    const auto open=[&](int w) {
        hw::scene_extent(w,ph,width,height);
        queue_state(seed,make_sprite({0,0,width,height},bg),0);
        return hw::scene_attachment();
    };
    const auto stale=open(pw+1), target=open(pw);
    need(stale.generation && target.generation && stale.generation!=target.generation,"scene generation rollover");
    auto raster=seed;
    raster.ctx[0].zbuf|=1ull<<32;
    queue_state(raster,make_sprite({0,0,1,1},bg),0); // a clear alone is not a scanout candidate

    struct Mark { unsigned *calls; };
    unsigned calls=0;
    const auto record=[](At1HalEncoder,std::span<const void *const> jobs) noexcept {
        if (jobs.size()!=1) std::terminate();
        ++*static_cast<const Mark *>(jobs.front())->calls;
    };
    const auto refuse=[&](std::uint64_t generation) {
        auto work=std::make_shared<Mark>(Mark{&calls});
        const std::weak_ptr<Mark> lifetime=work;
        need(!hw::scene_append(generation,std::move(work),record),"stale or overflow work accepted");
        need(lifetime.expired(),"refusal retained work");
    };
    refuse(stale.generation);

    author::Group g;
    g.surfaces={{{0,0,width,height}}};
    g.images={{1,author::Image::Rgba{std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{255,255,255,255}}})},1,false}};
    const auto append=[&](int left,int right,int z,std::array<float,4> color) {
        const auto v=[z](int x,int y,int u,int v) {return author::SpriteVertex{16*x,16*y,z,u,v};};
        g.passes.clear();
        g.passes.emplace_back(author::ImageQuad{0,1,{v(left,0,0,0),v(right,0,16,0),
            v(left,height,0,16),v(right,height,16,16)}, {color,author::Material::Blend::source_over,{},true}, {}});
        return hw::append_authored_scene(target,g);
    };
    hw::scene_position(1);
    for (unsigned i=0;i<32;++i) need(append(0,16,100,{1,0,0,1}),"baseline effect refused");
    const bool expanded=limit>32;
    need(append(16,32,200,{1,0,0,1})==expanded,"33rd effect admission");
    if (expanded) {
        hw::scene_position(2);
        need(append(0,32,150,{0,1,0,1}),"effect after observer refused");
        auto mark=std::make_shared<Mark>(Mark{&calls});
        need(hw::scene_append(target.generation,std::move(mark),record),"generic callback boundary refused");
        for (unsigned i=36;i<limit;++i) need(append(0,32,150,{0,1,0,1}),"effect below expanded cap refused");
        need(append(48,64,150,{1,1,0,1}),"effect at expanded cap refused");
    }
    hw::scene_position(3);
    refuse(target.generation);
    need(!append(0,64,255,{1,0,1,1}),"overflow effect accepted");
    constexpr hw::SceneDisplay display{fixture_color,width,height,1};
    const auto pic=hw::scene_picture(display,true,true);
    need(pic.width==pw && pic.height==ph,"authored scene selection");
    const auto output=make_buffer(pitch*ph,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst);
    hw::scene_position(4);
    const auto sealed=hw::scene_seal_texture();need(bool(sealed),"seal native color texture");
    hw::scene_prepare(nullptr);
    const auto encoder=at1HalBeginEncoding(g_device,nullptr);
    hw::scene_encode(encoder,0,nullptr,nullptr);

    hw::scene_encode(encoder,1,nullptr,nullptr);
    need(!calls,"work moved past the observer");

    // Canonical observer overwrites color, not depth. A later draw that
    // passes on the left must still fail under the 33rd draw's deeper mark.
    auto color=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view=target.color; color.loadOp=At1HalLoadOp_Clear; color.storeOp=At1HalStoreOp_Store;
    color.clearValue={0,0,1,1};
    auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount=1; desc.colorAttachments=&color;
    const auto observer=at1HalEncoderBeginRenderPass(encoder,&desc);
    at1HalRenderPassEnd(observer); at1HalRenderPassRelease(observer);

    hw::scene_encode(encoder,2,nullptr,nullptr);
    need(calls==unsigned(expanded),"lost callback at the requested boundary");
    need(!hw::scene_before(3),"refusal modified the scene tape");
    hw::scene_encode(encoder,4,nullptr,nullptr);
    need(!hw::scene_pending() && queue_submits==submits,"scene recording submitted work early");
    copy_scene_color(encoder,output,pitch);
    const auto commands=at1HalEncoderFinish(encoder,nullptr);
    at1HalSubmit(g_queue,1,&commands);
    at1HalCommandBufferRelease(commands); at1HalEncoderRelease(encoder);
    hw::scene_submitted();

    // Read the sealed buffer directly so the pixel oracle needs no extra submit.
    At1HalMapAsyncStatus status{};
    auto map=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    map.userdata1=&status;
    map.callback=[](At1HalMapAsyncStatus result,At1HalStringView,void *out) { *static_cast<At1HalMapAsyncStatus *>(out)=result; };
    at1HalBufferMapAsync(output,At1HalMapMode_Read,0,pitch*ph,map);
    while (!status) pump();
    need(status==At1HalMapAsyncStatus_Success,"authored capacity readback");
    const auto *pixels=static_cast<const unsigned *>(at1HalBufferGetConstMappedRange(output,0,pitch*ph));
    need(pixels && queue_submits==submits+1,"expected one queue submit");
    for (unsigned y=0;y<ph;++y) for (unsigned x=0;x<pw;++x) {
        const unsigned u=(2*x+1)*width;
        const unsigned expected=!expanded ? 0xff0000u : u<32*pw ? 0x00ff00u : u<96*pw ? 0xff0000u : 0x00ffffu;
        need((pixels[y*pitch/4+x]&0xffffffu)==expected,"depth/order across observer or last effect changed");
    }
    at1HalBufferUnmap(output); at1HalBufferRelease(output);
    hw::authored_scene_device_reset();
    std::cout<<"authored capacity: "<<limit<<" accepted, "<<(limit+1)<<" refused; width 32, pixel and callback order, one submit\n";
    return 0;
}


} // namespace
} // namespace ps2::gs::gpu
