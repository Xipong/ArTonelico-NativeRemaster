// Authored point-indexed head cutout and expression, through the production
// native scene sampler. One 256x256 T8 page and its actual latched CT32 palette.
#define main source_over_fixture_main
#include "pc_scene_source_over_wgpu.cpp"
#undef main

namespace ps2::gs::gpu::hw {
namespace {
using namespace live;
struct Art {
    std::array<std::uint8_t,65536> pixels{};
    std::array<unsigned,512> clut{};
    explicit Art(const char *path) {
        if (path) {
            std::ifstream f(path,std::ios::binary);
            f.read(reinterpret_cast<char *>(pixels.data()),pixels.size());
            f.read(reinterpret_cast<char *>(clut.data()),256u*4u);
            check(bool(f) && f.peek()==std::char_traits<char>::eof(),"T8 page and CLUT input");
        } else {
            for (unsigned y=0;y<256;++y) for (unsigned x=0;x<256;++x) pixels[256*y+x]=1+(3*x+11*y)%254;
            for (unsigned i=1;i<256;++i) clut[i]=0x80000000u|((17*i&255)<<16)|((5*i&255)<<8)|(3*i&255);
            for (unsigned y=51;y<102;++y) for (unsigned x=62;x<108;++x) pixels[256*y+x]=0;
        }
        for (unsigned u=62;u<108;++u)
            check(alpha(u,50)==128 && alpha(u,51)==0 && alpha(u,52)==0,"head source coverage");
        for (unsigned u=0;u<46;++u) check(alpha(u,205)==128 && alpha(u,206)==128,"expression source coverage");
    }
    unsigned color(unsigned u,unsigned v) const {return clut[pixels[256*v+u]];}
    unsigned alpha(unsigned u,unsigned v) const {return color(u,v)>>24;}
};

void replay(Device &gpu,const Art &art,unsigned width,unsigned height,bool wide,bool mirror) {
    constexpr unsigned bg=0x009f4c1e;
    scene_reset(); scene_extent(width,height,640,448,wide);
    State st{};
    st.colclamp=1;
    auto &c=st.ctx[0];
    c.frame=0x10a0000; // CT24
    c.scissor=639ull<<16|447ull<<48;
    c.zbuf=0x10a000118ull;
    std::array<unsigned,80> setup{};
    make_setup(st,6,setup.data());
    c.tex0=0x621310000ull|0x3000u; // 256x256 PSMT8 (TBW=4), CT32 CLUT, TCC, MODULATE
    c.tex1=0; c.clamp=0; c.alpha=0x8000000044ull; c.test=0x30000;
    make_setup(st,0x156,setup.data()+40);
    std::array<unsigned,84> prim{};
    const auto rectangle=[&](unsigned n,unsigned x,unsigned y,unsigned w,unsigned h,unsigned u,unsigned v) {
        auto *r=prim.data()+28*n;
        r[0]=bool(n); r[1]=1; r[11]=0xff00;
        r[13]=n?0x80808080u:bg; r[24]=n?16777215:0;
        const auto f=[&](unsigned i,float value){r[i]=std::bit_cast<unsigned>(value);};
        f(4,x); f(5,y); f(6,w); f(7,h);
        // Type 3 emits U + page width when mirroring. Its excluded endpoint
        // falls in the previous repeat period; the covered centers do not.
        f(15,n?float((u+(mirror?256+w-1:0))*16+8):0.f); f(16,float(v*16+8));
        f(18,n?float((u+(mirror?255:w))*16+8):0.f); f(19,float((v+h)*16+8));
        f(20,1.f);
    };
    rectangle(0,0,0,640,448,0,0);
    const unsigned face_x=42+(mirror?84:62);
    rectangle(1,42,77,192,102,0,0);
    rectangle(2,face_x,128,46,51,0,205);
    SceneBatch b{};
    b.prims=prim.data(); b.prim_count=3; b.setups=setup.data(); b.setup_count=2;
    b.fbw=10; b.fpsm=1; b.maxx=639; b.maxy=447;
    scene_batch(b,false);
    const auto picture=scene_picture({0,10,1,0,0,640,448,0,false,false,1},true,true);
    check(picture.width==width,picture.reason);
    const unsigned pitch=(width*4+255)&~255u;
    const auto size=std::size_t(pitch)*height;
    const auto readback=gpu.buffer(size,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    scene_seal(readback,pitch);
    scene_prepare(nullptr);
    auto enc=wgpuDeviceCreateCommandEncoder(gpu.device,nullptr);
    check(!scene_encode(enc,~0u,nullptr,nullptr),"scene encode");
    auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(gpu.queue,1,&cmd);
    scene_submitted();
    wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(enc);
    WGPUMapAsyncStatus status=WGPUMapAsyncStatus_Aborted;
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowProcessEvents; cb.userdata1=&status;
    cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void *){*static_cast<WGPUMapAsyncStatus *>(p)=s;};
    wgpuBufferMapAsync(readback,WGPUMapMode_Read,0,size,cb);
    wgpuDevicePoll(gpu.device,true,nullptr); wgpuInstanceProcessEvents(gpu.instance);
    check(status==WGPUMapAsyncStatus_Success,"indexed cell GPU readback");
    const auto *got=static_cast<const unsigned *>(wgpuBufferGetConstMappedRange(readback,0,size));
    unsigned covered=0,leaked=0,wrong=0;
    for (unsigned py=0;py<height;++py) {
        const unsigned y=(2*py+1)*448/(2*height);
        if (y<126 || y>129) continue;
        for (unsigned px=0;px<width;++px) {
            const int x=wide?(4*(2*int(px)+1)-int(width))*640/(6*int(width)):
                int((2*px+1)*640/(2*width));
            if (x<int(face_x) || x>=int(face_x+46)) continue;
            const auto local=unsigned(x)-face_x;
            const unsigned u=mirror?45-local:local;
            const auto expected=y<128?art.color(62+u,y-77):art.color(u,205+y-128);
            const auto rgb=got[std::size_t(py)*pitch/4+px]&0xffffffu;
            if (rgb!=(expected&0xffffffu) && wrong<4) {
                std::cerr << "px=" << px << "," << py << " xy=" << x << "," << y << " uv=" << (y<128?62+u:u)
                          << "," << (y<128?y-77:205+y-128) << " got=" << std::hex << rgb << " want=" << (expected&0xffffffu) << std::dec << '\n';
            }
            ++covered; leaked+=rgb==bg; wrong+=rgb!=(expected&0xffffffu);
        }
    }
    wgpuBufferUnmap(readback); wgpuBufferRelease(readback);
    std::cout<<(mirror?"mirrored":"forward")<<(wide?" wide":" classic")<<" "<<width<<"x"<<height
             <<": "<<covered<<" join samples, "<<leaked<<" background leaks, "<<wrong<<" wrong RGB\n";
    check(covered>300 && !wrong && !gpu.errors,"indexed point cell join disagrees with authored pixels");
}

int indexed_cells_main(int argc,char **argv) {
    check(argc==1 || argc==2,"expected optional private T8 page and palette");
    const Art art(argc==2?argv[1]:nullptr);
    Device gpu;
    ps2::gs::build_tables();
    std::vector<unsigned> tables;
    ps2::gs::swizzle_tables(tables);
    for (unsigned y=0;y<256;++y) for (unsigned x=0;x<256;++x)
        ps2::gs::g_memory[0x300000+(y/64*2+x/128)*8192+ps2::gs::g_off8[y%64][x%128]]=art.pixels[256*y+x];
    std::array<WGPUBindGroupLayoutEntry,8> entries;
    for (unsigned i=0;i<entries.size();++i) {
        auto &e=entries[i]; e=WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        e.binding=i; e.visibility=WGPUShaderStage_Compute;
        e.buffer.type=i==2?WGPUBufferBindingType_Uniform:(i==1||i==3||i==6)?WGPUBufferBindingType_ReadOnlyStorage:WGPUBufferBindingType_Storage;
    }
    auto desc=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    desc.entries=entries.data(); desc.entryCount=entries.size();
    Context ctx{gpu.device,gpu.queue,gpu.upload(ps2::gs::g_memory,sizeof ps2::gs::g_memory),gpu.upload(tables.data(),tables.size()*4),
        gpu.upload(art.clut.data(),sizeof art.clut),wgpuDeviceCreateBindGroupLayout(gpu.device,&desc),1,kFixtureGsShader};
    check(scene_init(ctx),"indexed cell scene init");
    for (bool wide:{false,true}) for (bool mirrored:{false,true})
        replay(gpu,art,wide?1365:1280,wide?767:960,wide,mirrored);
    return 0;
}
} // namespace
} // namespace ps2::gs::gpu::hw

int main(int argc,char **argv) try { return ps2::gs::gpu::hw::indexed_cells_main(argc,argv); }
catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 2; }
