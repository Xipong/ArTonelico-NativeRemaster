// Ordered offscreen handoff to the production scene painter. The fixture
// owns packed producer bytes; legacy VRAM deliberately holds another color.
#include "gs/gpu/gpu.cpp"
#include "gs/gpu/bounded_readback.hpp"
#include "at1/effect_author.hpp"
#include <iostream>
#include <stdexcept>

namespace { unsigned render_passes{}, queue_submits{}; }
extern "C" WGPURenderPassEncoder __real_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder,const WGPURenderPassDescriptor *);
extern "C" WGPURenderPassEncoder __wrap_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder encoder,const WGPURenderPassDescriptor *desc) {
    ++render_passes;
    return __real_wgpuCommandEncoderBeginRenderPass(encoder,desc);
}
extern "C" void __real_wgpuQueueSubmit(WGPUQueue,std::size_t,const WGPUCommandBuffer *);
extern "C" void __wrap_wgpuQueueSubmit(WGPUQueue queue,std::size_t size,const WGPUCommandBuffer *commands) {
    ++queue_submits;
    __real_wgpuQueueSubmit(queue,size,commands);
}
extern "C" WGPUSubmissionIndex __real_wgpuQueueSubmitForIndex(WGPUQueue,std::size_t,const WGPUCommandBuffer *);
extern "C" WGPUSubmissionIndex __wrap_wgpuQueueSubmitForIndex(WGPUQueue queue,std::size_t size,const WGPUCommandBuffer *commands) {
    ++queue_submits;
    return __real_wgpuQueueSubmitForIndex(queue,size,commands);
}

namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
constexpr unsigned width=64, height=48, pw=157, ph=117, pitch=768;
constexpr unsigned tw=8, th=4, sw=31, sh=17, row=256, source=0x3000;
constexpr unsigned bg=0x302010, compat=0xe01898;
constexpr unsigned alpha0=27, alpha1=133, alpha_ref=62;
using Sprite=std::array<Vertex,2>;
void need(bool ok,const char *why) { if (!ok) throw std::runtime_error(why); }
bool read_replay_buffer(WGPUBuffer source,std::uint64_t bytes,void *out) {
    return source && g_readback && bounded_readback::copy(wgpuBufferGetSize(source),wgpuBufferGetSize(g_readback),bytes,out,
        [&](std::uint64_t offset,std::uint64_t count,void *destination) {
            return read_back(source,count,destination,offset);
        });
}

struct Quad {
    double x,y,w,h,u,v,du,dv;
    unsigned wrapx=0, wrapy=0;
    bool alpha=false, strip=false;
};
constexpr Quad thin[]{
    {3.75,2,0.625,9,0,0,1,4,0,0,false,true},
    {4.75,2,0.625,9,1,0,1,4,0,0,false,true},
    {5.75,2,0.625,9,2,0,1,4,0,0,false,true},
};
constexpr Quad thin_next{9.75,2,0.625,9,2,0,1,4,0,0,false,true};
constexpr Quad box{16,1,14,12,10,0,-10,4,2,1,true};
constexpr Quad no_generation{34,4,8,8,0,0,5,3};
constexpr Quad different_layout{46,4,8,8,0,0,5,3};
constexpr Quad different_format{46,16,8,8,0,0,5,3};

State state(unsigned fbp,unsigned fsm) {
    State s{};
    s.prmodecont=s.colclamp=1;
    s.prim=6;
    auto &c=s.ctx[0];
    c.frame=(fbp/32)|(1ull<<16)|(std::uint64_t(fsm)<<24);
    c.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
    c.zbuf=1ull<<32;
    return s;
}

Sprite make_sprite(const Quad &q,unsigned color) {
    Sprite v{};
    for (unsigned i=0;i<2;++i) {
        v[i].x=unsigned(16*(q.x+i*q.w)); v[i].y=unsigned(16*(q.y+i*q.h));
        v[i].u=unsigned(16*(q.u+i*q.du)); v[i].v=unsigned(16*(q.v+i*q.dv));
        v[i].q=1; v[i].r=color; v[i].g=color>>8; v[i].b=color>>16; v[i].a=128;
    }
    return v;
}

void queue_state(const State &s,const Sprite &v,unsigned at,hw::NativeEffect effect={},bool strip=false) {
    ++g_setup_generation;
    draw(s,v.data(),2);
    auto &b=g_batch;
    need(b.prims.size()==kPrimWords && b.setups.size()==kSetupWords,"expected one real sprite setup");
    // Manual handoff in this consumer-only fixture; no GS planner modifies it.
    if (s.prim&16u) b.prims[1]=1u|hw::kSceneRenderedTexture;
    hw::scene_position(at);
    hw::scene_batch({b.prims.data(),1,b.setups.data(),1,b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,b.zte,b.zwrite,
        b.minx,b.miny,b.maxx,b.maxy,nullptr,0,1,false,{},true,nullptr,strip,effect},false);
    reset_batch();
}

void queue_batch(const Quad &q,unsigned at,unsigned color,hw::NativeEffect effect={},bool textured=true,unsigned tbp=source) {
    auto s=state(0,PSMCT24);
    if (textured) {
        s.prim=0x116; s.texa=alpha0|(1ull<<15)|(std::uint64_t(alpha1)<<32);
        auto &c=s.ctx[0];
        c.tex0=tbp|(1ull<<14)|(2ull<<20)|(3ull<<26)|(2ull<<30)|(1ull<<34)|(1ull<<35); // TCC + DECAL
        c.tex1=0x60;
        c.clamp=q.wrapx|(q.wrapy<<2)|(2ull<<4)|(5ull<<14);
        if (q.alpha) c.test=1u|(5u<<1)|(alpha_ref<<4); // GEQUAL TEXA after filtering
    }
    queue_state(s,make_sprite(q,color),at,effect,q.strip);
}

unsigned packed(unsigned generation,int x,int y) {
    if (generation==2 && ((x+y*2)%7)==0) return 0; // AEM must not invent alpha
    const unsigned r=generation==1 ? 20+(x+y*3)%12 : (x*3+y)%13;
    const unsigned g=generation==1 ? (x*5+y)%19 : 18+(x+y*2)%14;
    const unsigned b=(x+y*5+generation*7)%32;
    return r|(g<<5)|(b<<10)|(((x+y+generation)%3==0)?0x8000u:0u);
}

WGPUBuffer staging(unsigned generation) {
    std::array<unsigned,row*sh/4> data{};
    for (unsigned y=0;y<sh;++y) for (unsigned x=0;x<sw;++x) data[y*row/4+x]=0x67ba0000|packed(generation,x,y);
    const auto b=make_buffer(sizeof data,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue,b,0,data.data(),sizeof data);
    return b;
}

void producer(WGPUCommandEncoder enc,WGPUTexture tex,WGPUBuffer buf) {
    auto src=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    src.buffer=buf; src.layout.bytesPerRow=row; src.layout.rowsPerImage=sh;
    auto dst=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture=tex;
    const WGPUExtent3D size{sw,sh,1};
    wgpuCommandEncoderCopyBufferToTexture(enc,&src,&dst,&size);
}

// CPU oracle: in logical UV units, translate each tap centre to the addressed
// guest cell and pick the nearest physical sample in that cell. No assumption
// that every guest cell owns the same number of physical samples.
int tap(int ix,int p,int l,unsigned mode) {
    const double centre=(ix+0.5)*l/p;
    const int cell=int(std::floor(centre));
    const int mapped=mode==0 ? cell&(l-1) : mode==1 ? std::clamp(cell,0,l-1) : std::clamp(cell,2,5);
    if (mapped==cell) return ix;
    const double wanted=centre-cell+mapped;
    int best=-1;
    double distance=100.;
    for (int i=0;i<p;++i) {
        const double c=(i+0.5)*l/p;
        if (int(std::floor(c))!=mapped) continue;
        const double d=std::abs(c-wanted);
        if (d<=distance+1e-12) best=i,distance=d;
    }
    need(best>=0,"unrepresented guest cell");
    return best;
}

std::array<int,4> sample(const Quad &q,unsigned generation,double x,double y) {
    const double px=(q.u+(x-q.x-0.5)*q.du/q.w)*sw/tw-0.5;
    const double py=(q.v+(y-q.y-0.5)*q.dv/q.h)*sh/th-0.5;
    const int left=int(std::floor(px)), top=int(std::floor(py));
    std::array<double,4> sum{};
    for (int dy=0;dy<2;++dy) for (int dx=0;dx<2;++dx) {
        const auto raw=packed(generation,tap(left+dx,sw,tw,q.wrapx),tap(top+dy,sh,th,q.wrapy));
        const double fx=px-left,fy=py-top;
        const double w=(dx ? fx : 1-fx)*(dy ? fy : 1-fy);
        for (unsigned k=0;k<3;++k) sum[k]+=double((raw>>(5*k))&31)*8*w;
        sum[3]+=(raw&0x8000 ? alpha1 : raw ? alpha0 : 0)*w;
    }
    return {int(std::round(sum[0])),int(std::round(sum[1])),int(std::round(sum[2])),int(std::round(sum[3]))};
}

bool covers(const Quad &q,double x,double y) {
    return x>=std::ceil(q.x) && x<std::ceil(q.x+q.w) && y>=std::ceil(q.y) && y<std::ceil(q.y+q.h);
}

int cold_states() {
    build_tables(); need(init(Mode::primary),"headless initialization");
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
    constexpr hw::SceneDisplay display{0,1,PSMCT24,0,0,width,height,0,false,false,1};
    const auto pic=hw::scene_picture(display,true,true);
    need(pic.width==pw && pic.height==ph,"cold-state scene selection");
    const auto output=make_buffer(pitch*ph,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    hw::scene_seal(output,pitch);
    hw::scene_prepare(nullptr);
    const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    hw::scene_encode(enc,0,nullptr,nullptr);
    hw::scene_submitted();
    const auto buf=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&buf);
    wgpuCommandBufferRelease(buf); wgpuCommandEncoderRelease(enc);
    std::array<unsigned,pitch*ph/4> pixels{};
    need(read_back(output,sizeof pixels,pixels.data()),"cold-state readback");
    wgpuBufferRelease(output);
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
    build_tables(); need(init(Mode::primary),"headless initialization");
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

    constexpr hw::SceneDisplay display{0,1,PSMCT24,0,0,width,height,0,false,false,1};
    const auto pic=hw::scene_picture(display,true,true);
    need(pic.width==pw && pic.height==ph,"authored scene selection");
    const auto output=make_buffer(pitch*ph,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    hw::scene_position(4);
    hw::scene_seal(output,pitch);
    hw::scene_prepare(nullptr);
    const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    auto before=render_passes;
    hw::scene_encode(encoder,0,nullptr,nullptr);
    need(render_passes-before==1,"scene seed pass");
    before=render_passes;
    hw::scene_encode(encoder,1,nullptr,nullptr);
    need(render_passes-before==1,"two adjacent authored buffers did not share a render pass");
    before=render_passes;
    hw::scene_encode(encoder,4,nullptr,nullptr);
    need(render_passes-before==4,"same-index legacy work or distinct canonical position lost its boundary");

    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);
    hw::scene_submitted();
    std::array<unsigned,pitch*ph/4> pixels{};
    need(read_back(output,sizeof pixels,pixels.data()),"authored scene readback");
    wgpuBufferRelease(output);
    for (unsigned y=0;y<ph;++y) for (unsigned x=0;x<pw;++x) {
        const unsigned u=(2*x+1)*width;
        const auto expected=u<(width/2)*pw ? 0xff0000u : u<width*pw ? 0x00ffffu : 0xff00ffu;
        need((pixels[y*pitch/4+x]&0xffffffu)==expected,"authored color/depth or legacy interleave changed");
    }
    hw::authored_scene_device_reset();
    std::cout<<"authored consumer: 6 authored draws in 4 passes; legacy draw and command boundary unchanged; "
             <<pw*ph<<" color/depth-dependent pixels matched\n";
    return 0;
}

int authored_capacity(unsigned limit) {
    namespace author=::at1::effect_author;
    build_tables(); need(init(Mode::primary),"headless initialization");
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
    const auto record=[](WGPUCommandEncoder,std::span<const void *const> jobs) noexcept {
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
    constexpr hw::SceneDisplay display{0,1,PSMCT24,0,0,width,height,0,false,false,1};
    const auto pic=hw::scene_picture(display,true,true);
    need(pic.width==pw && pic.height==ph,"authored scene selection");
    const auto output=make_buffer(pitch*ph,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    hw::scene_position(4);
    hw::scene_seal(output,pitch);
    hw::scene_prepare(nullptr);
    const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    hw::scene_encode(encoder,0,nullptr,nullptr);
    auto before=render_passes;
    hw::scene_encode(encoder,1,nullptr,nullptr);
    need(render_passes-before==(expanded ? 2u : 1u) && !calls,"width split moved work past the observer");

    // Canonical observer overwrites color, not depth. A later draw that
    // passes on the left must still fail under the 33rd draw's deeper mark.
    auto color=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view=target.color; color.loadOp=WGPULoadOp_Clear; color.storeOp=WGPUStoreOp_Store;
    color.clearValue={0,0,1,1};
    auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount=1; desc.colorAttachments=&color;
    const auto observer=wgpuCommandEncoderBeginRenderPass(encoder,&desc);
    wgpuRenderPassEncoderEnd(observer); wgpuRenderPassEncoderRelease(observer);

    before=render_passes;
    hw::scene_encode(encoder,2,nullptr,nullptr);
    need(render_passes-before==(expanded ? 6u : 0u) && calls==unsigned(expanded),"lost callback or width boundary");
    need(!hw::scene_before(3),"refusal modified the scene tape");
    hw::scene_encode(encoder,4,nullptr,nullptr);
    need(!hw::scene_pending() && queue_submits==submits,"scene recording submitted work early");
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmitForIndex(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
    hw::scene_submitted();

    // Read the sealed buffer directly so the pixel oracle needs no extra submit.
    WGPUMapAsyncStatus status{};
    auto map=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    map.mode=WGPUCallbackMode_AllowProcessEvents;
    map.userdata1=&status;
    map.callback=[](WGPUMapAsyncStatus result,WGPUStringView,void *out,void *) { *static_cast<WGPUMapAsyncStatus *>(out)=result; };
    wgpuBufferMapAsync(output,WGPUMapMode_Read,0,pitch*ph,map);
    while (!status) pump();
    need(status==WGPUMapAsyncStatus_Success,"authored capacity readback");
    const auto *pixels=static_cast<const unsigned *>(wgpuBufferGetConstMappedRange(output,0,pitch*ph));
    need(pixels && queue_submits==submits+1,"expected one queue submit");
    for (unsigned y=0;y<ph;++y) for (unsigned x=0;x<pw;++x) {
        const unsigned u=(2*x+1)*width;
        const unsigned expected=!expanded ? 0xff0000u : u<32*pw ? 0x00ff00u : u<96*pw ? 0xff0000u : 0x00ffffu;
        need((pixels[y*pitch/4+x]&0xffffffu)==expected,"depth/order across observer or last effect changed");
    }
    wgpuBufferUnmap(output); wgpuBufferRelease(output);
    hw::authored_scene_device_reset();
    std::cout<<"authored capacity: "<<limit<<" accepted, "<<(limit+1)<<" refused; width 32, pixel and callback order, one submit\n";
    return 0;
}

int run() {
    build_tables(); need(init(Mode::primary)&&g_scale==1,"headless 1x initialization");
    // Actual CT16 VRAM producer: distinguishes the fallback from the dense
    // source without treating a comparison of identical images as evidence.
    auto cpu=state(source,PSMCT16);
    auto sprite=make_sprite({0,0,tw,th,0,0,0,0},compat);
    ++g_setup_generation; draw(cpu,sprite.data(),2);
    flush_all(); submit(); need(wgpuDevicePoll(g_device,true,nullptr),"compatibility source completion");

    need(g_pc_scene,"production headless scene init");
    hw::scene_extent(pw,ph,width,height);
    queue_batch({0,0,width,height,0,0,0,0},0,bg,{},false);
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    td.dimension=WGPUTextureDimension_2D; td.size={sw,sh,1}; td.format=WGPUTextureFormat_RGBA8Unorm;
    auto texture=wgpuDeviceCreateTexture(g_device,&td);
    auto view=wgpuTextureCreateView(texture,nullptr);
    const hw::NativeEffect first{view,17,source,1,tw,th}, second{view,18,source,1,tw,th};
    for (const auto &q:thin) queue_batch(q,1,0,first);
    queue_batch(thin_next,2,0,second);
    queue_batch(box,2,0,second);
    queue_batch(no_generation,2,0,{view,0,source,1,tw,th});
    queue_batch(different_layout,2,0,{view,18,source,2,tw,th});
    queue_batch(different_format,2,0,{view,18,source,1,tw,th,PSMCT16S});
    constexpr hw::SceneDisplay display{0,1,PSMCT24,0,0,width,height,0,false,false,1};
    const auto pic=hw::scene_picture(display,true,true);
    need(pic.width==pw && pic.height==ph,"scene selection");
    auto output=make_buffer(pitch*ph,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    hw::scene_position(3); hw::scene_seal(output,pitch);
    const auto before=staging(1), after=staging(2);
    // Give adjacent strips a coalescible canonical classification. The exact
    // native generation must still break their join across the producer copy.
    hw::scene_prepare(nullptr,[](unsigned){return hw::SceneCommand::raster;});
    const auto cmd=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    hw::scene_encode(cmd,0,nullptr,nullptr);
    producer(cmd,texture,before);
    hw::scene_encode(cmd,1,nullptr,nullptr);
    producer(cmd,texture,after);
    hw::scene_encode(cmd,3,nullptr,nullptr);
    const auto finish=wgpuCommandEncoderFinish(cmd,nullptr);
    wgpuQueueSubmit(g_queue,1,&finish);
    wgpuCommandBufferRelease(finish); wgpuCommandEncoderRelease(cmd);
    hw::scene_submitted();
    wgpuBufferRelease(before); wgpuBufferRelease(after);
    wgpuTextureViewRelease(view); wgpuTextureRelease(texture);

    std::array<unsigned,pitch*ph/4> pixels{};
    need(read_back(output,sizeof pixels,pixels.data()),"native readback");
    wgpuBufferRelease(output);
    unsigned native1=0,native2=0,native_box=0,untouched=0,fallback=0;
    for (unsigned j=0;j<ph;++j) for (unsigned i=0;i<pw;++i) {
        const double x=(i+0.5)*width/pw, y=(j+0.5)*height/ph;
        unsigned expected=bg, tolerance=0;
        const auto shade=[&](const Quad &q,unsigned ver) {
            if (!covers(q,x,y)) return;
            const auto c=sample(q,ver,x,y);
            if (q.alpha && c[3]<int(alpha_ref)) {++untouched; return;}
            expected=unsigned(c[0]|(c[1]<<8)|(c[2]<<16)); tolerance=1;
            ++(q.strip ? ver==1 ? native1 : native2 : native_box);
        };
        for (const auto &q:thin) shade(q,1);
        shade(thin_next,2);
        shade(box,2);
        if (covers(no_generation,x,y)||covers(different_layout,x,y)||covers(different_format,x,y)) expected=compat,++fallback;
        const auto got=pixels[j*pitch/4+i]&0xffffff;
        for (unsigned k=0;k<3;++k) if (std::abs(int((got>>(8*k))&255)-int((expected>>(8*k))&255))>int(tolerance)) {
            std::cerr<<"pixel "<<i<<','<<j<<" logical "<<x<<','<<y<<" got 0x"<<std::hex<<got<<" wanted 0x"<<expected<<'\n';
            throw std::runtime_error("ordered CT16 pixel mismatch");
        }
    }
    need(native1>=80 && native2>=30 && native_box>=70 && untouched>=30 && fallback>=600,"missing fixture coverage");
    // An apparently matching CT16 view cannot certify a read/write alias.
    // The prior scene remains valid until this actual alias batch is planned.
    const auto poison=wgpuDeviceCreateTexture(g_device,&td);
    const auto invalid_view=wgpuTextureCreateView(poison,nullptr);
    queue_batch(box,5,0,{invalid_view,19,0,1,tw,th},true,0);
    const auto invalid=hw::scene_picture(display,true,true);
    need(!invalid.width && std::string_view(invalid.reason).find("alias")!=std::string_view::npos,"CT16 alias was admitted");
    wgpuTextureViewRelease(invalid_view); wgpuTextureRelease(poison);
    std::cout<<"native CT16: two ordered generations, same view; "<<native1<<'+'<<native2<<" strip pixels, "<<native_box
             <<" whole-box pixels, "<<untouched<<" alpha-test discards, "<<fallback<<" legacy pixels; physical alias refused\n";
    return 0;
}
}
}
int main(int argc,char **argv) try {
    if (argc==1) return ps2::gs::gpu::run();
    if (std::string_view(argv[1])=="--authored-batch") return ps2::gs::gpu::authored_batch();
    if (argc==3 && std::string_view(argv[1])=="--authored-capacity")
        return ps2::gs::gpu::authored_capacity(std::stoul(argv[2]));
    return ps2::gs::gpu::cold_states();
}
catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
