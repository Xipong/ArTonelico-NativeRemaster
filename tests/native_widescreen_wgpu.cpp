// Exercise the shipping GS -> native scene owner on an offscreen device.
// Inputs are synthetic source primitives. No game assets or guest patches.
#include "gs/gpu/gpu.cpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
using U = std::uint32_t;
constexpr U logical_w=640, logical_h=448, atlas=0x3000;
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }

State source_state() {
    State s{};
    s.prim=6; s.prmodecont=s.colclamp=1;
    auto &c=s.ctx[0];
    c.frame=10ull<<16; c.zbuf=1ull<<32;
    c.xyoffset=1728ull*16 | (1824ull*16<<32);
    c.scissor=639ull<<16 | 447ull<<48;
    return s;
}
Vertex point(float x,float y,U color,float u=0,float v=0) {
    Vertex p{};
    p.x=U((1728+x)*16); p.y=U((1824+y)*16);
    p.r=color; p.g=color>>8; p.b=color>>16; p.a=color>>24;
    p.u=U(u*16); p.v=U(v*16);
    return p;
}
void sprite(State s,float x,float y,float w,float h,U color,
            float u=0,float v=0,float tw=0,float th=0) {
    const Vertex p[]{point(x,y,color,u,v),point(x+w,y+h,color,u+tw,v+th)};
    ++g_setup_generation;
    draw(s,p,2);
}
void triangle(State s,float x,float y,U color) {
    s.prim=3;
    const Vertex p[]{point(x,y,color),point(x+60,y,color),point(x,y+60,color)};
    ++g_setup_generation;
    draw(s,p,3);
}
void source_draws() {
    auto s=source_state();
    sprite(s,0,0,640,448,0x801e140a); // Full native clear: RGB 10,20,30.
    triangle(s,280,80,0x80284edc);
    triangle(s,-90,200,0x8050c828); // Both entirely beyond the original GS scissor.
    triangle(s,670,200,0x80dc503c);
    triangle(s,800,200,0x80ffffff); // Outside the native view, too.
    s.ctx[0].scissor=300ull | 339ull<<16 | 447ull<<48;
    sprite(s,270,300,100,20,0x80c8b446); // Preserve an explicit UI/scene subscissor.
    s=source_state(); s.prim=0x116;
    s.ctx[0].tex0=atlas | 1ull<<14 | 4ull<<26 | 4ull<<30 | 3ull<<34;
    s.ctx[0].clamp=5;
    sprite(s,120,120,16,16,0x80808080,0,0,16,16); // Authored 1:1 texels.
    flush_all();
}
void canvas(bool placed=false, bool clipped=false) {
    auto state=source_state();
    if (clipped) state.ctx[0].scissor=1ull | 638ull<<16 | 447ull<<48;
    at1::native_ui::Canvas dense{400,350,8,8,{},1};
    dense.rgba.assign(64,0x80e6dc14);
    if (placed) dense.wide_origin=std::array{150,372};
    require(draw_native_ui(state,dense),"native dense canvas refused");
    at1::native_ui::Canvas glyph{80,350,14,14,{},4};
    auto ink=std::make_shared<at1::native_ui::HighGlyph>();
    ink->fill(0xff);
    glyph.glyphs.push_back({0,0,14,{{},24,ink}});
    glyph.glyph_mode=true;
    if (placed) glyph.wide_origin=std::array{450,360};
    require(draw_native_ui(state,glyph),"native glyph canvas refused");
    flush_all();
}
void identity() {
    auto s=source_state(); s.prim=0x116;
    s.ctx[0].tex0=10ull<<14 | 10ull<<26 | 9ull<<30 | 3ull<<34;
    s.ctx[0].clamp=5;
    sprite(s,0,0,640,448,0x80808080,0,0,640,448);
    flush_all();
}
void fade() {
    auto s=source_state(); s.prim=0x46; s.ctx[0].alpha=0x44;
    sprite(s,0,0,640,448,0x40000000);
    flush_all();
}
void dump(WGPUBuffer from,std::size_t bytes,const std::string &name) {
    WGPUMapAsyncStatus status=WGPUMapAsyncStatus_Aborted;
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowProcessEvents; cb.userdata1=&status;
    cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void *) { *static_cast<WGPUMapAsyncStatus *>(p)=s; };
    wgpuBufferMapAsync(from,WGPUMapMode_Read,0,bytes,cb);
    wgpuDevicePoll(g_device,true,nullptr); wgpuInstanceProcessEvents(g_instance);
    require(status==WGPUMapAsyncStatus_Success,"readback map");
    const auto *data=static_cast<const char *>(wgpuBufferGetConstMappedRange(from,0,bytes));
    require(data,"readback range");
    std::ofstream f(name,std::ios::binary); f.write(data,bytes); require(bool(f),"readback write");
    wgpuBufferUnmap(from);
}
void snapshot(const std::string &name,U w,U h,std::uint64_t frame) {
    const hw::SceneDisplay source{0,10,0,0,0,logical_w,logical_h,0,false,false,frame};
    const auto image=hw::scene_picture(source,true,true);
    if (image.width!=w || image.height!=h) {
        std::cerr<<"refused: "<<(image.reason ? image.reason : "unknown")<<'\n';
        require(false,"native scene not owned");
    }
    const U pitch=(w*4+255)&~255u;
    const auto bytes=std::uint64_t(pitch)*h;
    auto pixels=make_buffer(bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    hw::scene_position(static_cast<U>(g_commands.size()));
    hw::scene_seal(pixels,pitch);
    submit();
    dump(pixels,bytes,name+".rgba");
    wgpuBufferRelease(pixels);
}
void vram_snapshot(const std::string &name) {
    const auto bytes=std::uint64_t(kMemorySize)*g_scale*g_scale;
    auto pixels=make_buffer(bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc,g_vram,0,pixels,0,bytes);
    auto cmd=wgpuCommandEncoderFinish(enc,nullptr); wgpuQueueSubmit(g_queue,1,&cmd);
    dump(pixels,bytes,name+".vram");
    wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(enc); wgpuBufferRelease(pixels);
}
void refused_snapshot(const std::string &name,std::uint64_t frame) {
    const DisplaySource source{0,10,0,0,0,logical_w,logical_h,false,{}};
    U blit[8]{logical_w,logical_h,0,0,0,1280,720,0};
    // Without an authenticated non-movie source decision, the wide scene
    // must be refused. Read the shipping GPU scanout used by that fallback;
    // this fixture has no OS swapchain or private source assets.
    bool target_wide=true;
    require(!seal_pc_scene(source,{0,0,1280,720},blit,frame,false,target_wide),"unowned wide scene was promoted");
    require(!(blit[7]&kBlitScene),"refused scene retained native blit source");
    std::vector<U> rgba;
    U width=0,height=0;
    require(display(source,rgba,width,height) && width==logical_w && height==logical_h,
            "canonical GPU fallback scanout");
    std::ofstream f(name+".rgba",std::ios::binary);
    f.write(reinterpret_cast<const char *>(rgba.data()),rgba.size()*sizeof(U));
    require(bool(f),"fallback scanout write");
}
int run(const std::string &dir) {
    build_tables();
    require(init(Mode::primary),"headless GPU init");
    require(g_scale==1,"fixture requires canonical scale 1");
    g_surface_format=WGPUTextureFormat_RGBA8Unorm;
    require(make_window_ui_pipeline(),"native window compositor pipeline");
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    require(g_pc_scene=hw::scene_init(ctx),"native scene init");
    std::vector<U> memory(kMemorySize/4);
    for (U y=0;y<16;++y) for (U x=0;x<16;++x)
        memory[address32(atlas,1,x,y)/4]=0x80000000u | (17u*y<<8) | 17u*x | (113u<<16);
    const auto reset=[&](U w,U h,bool wide) {
        g_options.widescreen=wide;
        hw::scene_extent(w,h,logical_w,logical_h,wide);
        wgpuQueueWriteBuffer(g_queue,g_vram,0,memory.data(),kMemorySize);
    };
    reset(896,672,false);
    source_draws();
    snapshot(dir+"/source",896,672,1);
    vram_snapshot(dir+"/source");
    canvas();
    snapshot(dir+"/canvas-source",896,672,1);
    vram_snapshot(dir+"/canvas-source");
    reset(896,672,false);
    source_draws();canvas(true);
    snapshot(dir+"/canvas-source-placed",896,672,1);
    vram_snapshot(dir+"/canvas-source-placed");
    reset(1280,720,true);
    source_draws();
    const hw::SceneDisplay unknown{0,10,0,0,0,logical_w,logical_h,0,false,false,2};
    require(!hw::scene_picture(unknown,false).width,"unknown/movie frame admitted as wide scene");
    snapshot(dir+"/wide",1280,720,2);
    vram_snapshot(dir+"/wide");
    identity();
    snapshot(dir+"/identity",1280,720,2);
    reset(1280,720,true);
    source_draws();
    canvas();
    snapshot(dir+"/canvas",1280,720,2);
    vram_snapshot(dir+"/canvas");
    reset(1280,720,true);
    source_draws();
    canvas(true);
    snapshot(dir+"/canvas-placed",1280,720,2);
    vram_snapshot(dir+"/canvas-placed");
    reset(1280,720,true);
    source_draws();canvas(true,true);
    snapshot(dir+"/canvas-clipped",1280,720,2);
    vram_snapshot(dir+"/canvas-clipped");
    fade();
    snapshot(dir+"/fade",1280,720,2);
    // A different render extent keeps the same native view and pixel aspect.
    reset(1600,900,true);
    source_draws();
    snapshot(dir+"/resized",1600,900,3);
    // Aspect changes retire the wider image instead of reusing it under 4:3.
    reset(896,672,false);
    source_draws();
    snapshot(dir+"/restored",896,672,4);
    for(bool placed:{false,true}) {
        reset(1280,720,true);
        source_draws();canvas(placed);
        refused_snapshot(dir+(placed?"/fallback-placed":"/fallback"),5+unsigned(placed));
    }
    std::cout<<"PASS native widescreen: source VRAM, fringe, clipping, texels, canonical canvas, owned wide placement, unsquashed fallback, feedback, fade, resize, source gate\n";
    return 0;
}
} // namespace
} // namespace ps2::gs::gpu
int main(int argc,char **argv) {
    try { if (argc!=2) return 2; return ps2::gs::gpu::run(argv[1]); }
    catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
