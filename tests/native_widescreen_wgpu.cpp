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
void canvas(bool wide_metadata) {
    at1::native_ui::Canvas dense{400,350,8,8,{},1};
    dense.rgba.assign(64,0x80e6dc14);
    require(draw_native_ui(source_state(),dense),"native dense canvas refused");
    at1::native_ui::Canvas glyph{80,350,14,14,{},4};
    auto ink=std::make_shared<at1::native_ui::HighGlyph>();
    ink->fill(0xff);
    glyph.glyphs.push_back({0,0,14,{{},24,ink}});
    glyph.glyph_mode=true; glyph.wide_pc=wide_metadata;
    require(draw_native_ui(source_state(),glyph),"native glyph canvas refused");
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
    require(!seal_pc_scene(source,{0,0,1280,720},blit,frame,false),"unowned wide scene was promoted");
    require(!(blit[7]&kBlitScene),"refused scene retained native blit source");
    std::vector<U> rgba;
    U width=0,height=0;
    require(display(source,rgba,width,height) && width==logical_w && height==logical_h,
            "canonical GPU fallback scanout");
    std::ofstream f(name+".rgba",std::ios::binary);
    f.write(reinterpret_cast<const char *>(rgba.data()),rgba.size()*sizeof(U));
    require(bool(f),"fallback scanout write");
}

std::vector<std::uint8_t> canonical_bytes() {
    require(g_scale==1,"native-only VRAM comparison requires canonical scale");
    auto pixels=make_buffer(kMemorySize,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc,g_vram,0,pixels,0,kMemorySize);
    auto cmd=wgpuCommandEncoderFinish(enc,nullptr);wgpuQueueSubmit(g_queue,1,&cmd);
    WGPUMapAsyncStatus status=WGPUMapAsyncStatus_Aborted;
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowProcessEvents;cb.userdata1=&status;
    cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void *){*static_cast<WGPUMapAsyncStatus *>(p)=s;};
    wgpuBufferMapAsync(pixels,WGPUMapMode_Read,0,kMemorySize,cb);
    wgpuDevicePoll(g_device,true,nullptr);wgpuInstanceProcessEvents(g_instance);
    require(status==WGPUMapAsyncStatus_Success,"native-only VRAM map");
    const auto *data=static_cast<const std::uint8_t *>(wgpuBufferGetConstMappedRange(pixels,0,kMemorySize));
    require(data,"native-only VRAM range");
    std::vector<std::uint8_t> result(data,data+kMemorySize);
    wgpuBufferUnmap(pixels);wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);wgpuBufferRelease(pixels);
    return result;
}

constexpr U rgb(U r,U g,U b){return 0x80000000u|r|(g<<8)|(b<<16);}
struct NativeVuCase {
    const char *name;
    float x,y,width,height;
    U color;
    U left=0,right=639,top=0,bottom=447,texture=0,primitive=3;
    int count=3;
    U context_mode=0;
};

template<class Reset>
void native_vu_cases(const std::string &dir,Reset reset) {
    // These inputs are independent of source_draws() and its existing oracle.
    // A native-only triangle partly inside 4:3 must still leave canonical VRAM
    // unchanged; the usual offscreen-only seam would not prove that contract.
    const NativeVuCase cases[]{
        {"left-fringe",-96,48,64,64,rgb(220,80,40)},
        {"right-fringe",672,48,64,64,rgb(40,180,220)},
        {"partial-left",-36,144,96,80,rgb(71,121,211),0,639,0,447,0,4},
        {"partial-right",604,144,104,88,rgb(211,91,171),0,639,0,447,0,5},
        {"clip-left",-36,240,96,80,rgb(211,201,51),8,39},
        {"clip-right",604,240,104,88,rgb(51,211,201),620,639},
        {"clip-y",-80,96,64,80,rgb(110,220,70),0,639,110,139},
        {"texture-fringe",-80,336,64,64,0x80808080,0,639,0,447,1},
        {"texture-partial",-20,336,64,64,0x80808080,0,31,0,447,1},
        {"texture-stq",-24,336,64,64,0x80808080,0,639,0,447,2},
        {"outside-left",-200,80,64,64,rgb(255,255,255)},
        {"outside-right",760,80,64,64,rgb(255,255,255)},
        {"above-y",80,-80,64,64,rgb(255,255,255)},
        {"below-y",80,460,64,64,rgb(255,255,255)},
        {"unsupported",200,100,80,80,rgb(255,255,255),0,639,0,447,0,6},
        {"short-count",200,100,80,80,rgb(255,255,255),0,639,0,447,0,3,2},
        {"wrong-offset",200,100,80,80,rgb(255,255,255),0,639,0,447,0,3,3,1},
        {"alternate-context",-36,240,96,80,rgb(81,191,221),0,639,0,447,0,3,3,2},
        {"alternate-wrong-offset",200,100,80,80,rgb(255,255,255),0,639,0,447,0,3,3,3},
    };
    const NativeVuCase classic{"classic",200,100,80,80,rgb(255,255,255)};
    std::vector<std::string> checked;
    std::uint64_t frame=100;
    const auto one=[&](const NativeVuCase &test,U w,U h,bool wide,const std::string &prefix) {
        reset(w,h,wide);
        sprite(source_state(),0,0,640,448,0x801e140a);
        // A same-color source triangle establishes normal scene ownership;
        // a clear by itself is intentionally insufficient for that contract.
        triangle(source_state(),280,80,0x801e140a);
        flush_all();submit();
        const auto before=canonical_bytes();
        auto state=source_state();
        state.prim=test.primitive|(test.texture?0x10u:0u)|(test.texture==1?0x100u:0u);
        state.ctx[0].scissor=test.left|(std::uint64_t(test.right)<<16)|
            (std::uint64_t(test.top)<<32)|(std::uint64_t(test.bottom)<<48);
        if(test.texture){
            state.ctx[0].tex0=atlas|1ull<<14|4ull<<26|4ull<<30|3ull<<34;
            state.ctx[0].clamp=5;
        }
        if(test.context_mode==1)state.ctx[0].xyoffset+=16;
        if(test.context_mode>=2){
            state.ctx[1]=state.ctx[0];
            state.prmodecont=0;state.prmode=state.prim|512u;state.prim&=7u;
            // Only PRMODE's context owns the offset when PRMODECONT is clear.
            state.ctx[test.context_mode==2?0:1].xyoffset+=16;
        }
        Vertex vertices[]{point(test.x,test.y,test.color,0,0),
            point(test.x+test.width,test.y,test.color,16,0),
            point(test.x,test.y+test.height,test.color,0,16)};
        if(test.texture==2){
            vertices[0].q=1;
            vertices[1].q=2;vertices[1].s=2;
            vertices[2].q=0.5f;vertices[2].t=0.5f;
        }
        const auto name=prefix+test.name;
        ++g_setup_generation;
        draw_native_vu(state,vertices,test.count);
        flush_all();
        snapshot(dir+"/"+name,w,h,++frame);
        const auto after=canonical_bytes();
        if(before!=after){
            const auto first=std::mismatch(before.begin(),before.end(),after.begin()).first-before.begin();
            std::cerr<<name<<": canonical VRAM changed at byte "<<first<<'\n';
            throw std::runtime_error("native-only VU draw wrote canonical VRAM");
        }
        checked.push_back(name);
    };
    one(classic,896,672,false,"native-vu-4x3-");
    for(const auto &test:cases)one(test,1280,720,true,"native-vu-720-");
    for(const auto &test:cases)one(test,1600,900,true,"native-vu-900-");
    one(classic,896,672,false,"native-vu-restored-");
    one(cases[0],1280,720,true,"native-vu-reopened-");
    std::ofstream receipt(dir+"/native-vu-vram.json");
    receipt<<"{\"canonical_bytes_per_draw\":"<<kMemorySize<<",\"verified_draws\":[";
    for(std::size_t i=0;i<checked.size();++i)receipt<<(i?",":"")<<'"'<<checked[i]<<'"';
    receipt<<"]}\n";require(bool(receipt),"native-only VRAM receipt write");
    std::cout<<"PASS native-only VU: "<<checked.size()<<" direct draws; 4 MiB before/after each; source-only VRAM preserved\n";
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
    canvas(false);
    snapshot(dir+"/canvas-source",896,672,1);
    vram_snapshot(dir+"/canvas-source");
    reset(896,672,false);
    source_draws();canvas(true);
    snapshot(dir+"/canvas-source-metadata",896,672,1);
    vram_snapshot(dir+"/canvas-source-metadata");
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
    canvas(false);
    snapshot(dir+"/canvas",1280,720,2);
    vram_snapshot(dir+"/canvas");
    reset(1280,720,true);
    source_draws();
    canvas(true);
    snapshot(dir+"/canvas-metadata",1280,720,2);
    vram_snapshot(dir+"/canvas-metadata");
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
    for(bool metadata:{false,true}) {
        reset(1280,720,true);
        source_draws();canvas(metadata);
        refused_snapshot(dir+(metadata?"/fallback-metadata":"/fallback"),5+unsigned(metadata));
    }
    native_vu_cases(dir,reset);
    std::cout<<"PASS native widescreen: source VRAM, fringe, clipping, texels, canonical canvas, unsquashed fallback, feedback, fade, resize, source gate\n";
    return 0;
}
} // namespace
} // namespace ps2::gs::gpu
int main(int argc,char **argv) {
    try { if (argc!=2) return 2; return ps2::gs::gpu::run(argv[1]); }
    catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
