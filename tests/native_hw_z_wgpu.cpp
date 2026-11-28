// Exercise real Depth32Float compare and both previous-plane copy decisions.
#define AT1_NATIVE_AFAIL_HELPERS
#include "native_afail_wgpu.cpp"

namespace { unsigned rgb_copies{}, z_copies{}; }
namespace ps2::gs { extern std::uint32_t g_offz16s[64][64]; }
extern "C" void __real_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,
    const WGPUTexelCopyTextureInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder e,const WGPUTexelCopyTextureInfo *a,
    const WGPUTexelCopyTextureInfo *b,const WGPUExtent3D *n) {
    rgb_copies+=a->texture==planes[0];
    z_copies+=a->texture==planes[1];
    __real_wgpuCommandEncoderCopyTextureToTexture(e,a,b,n);
}

namespace ps2::gs::gpu {
namespace {
constexpr unsigned base=0xfffffcu;
constexpr float off_grid=std::bit_cast<float>(0x3e000001u);
struct Draw {
    unsigned x,y,z,color,mask=0,afail=0;
    bool greater=false, slope=false, blend=false;
    bool zmask=false, fixed=false;
};
constexpr Draw draws[]{
    {0,0,base,0xd719c345},
    {3,3,base+1,0x90123445}, {8,3,base,0x90234556}, // overlap rejects only where drawn earlier
    {13,3,base,0x90345667,0,0,true}, // strict equality reject
    {20,3,base+2,0x90456778,0xff00u}, {32,3,base+1,0x90567889,0x3cu},
    {40,3,base+2,0x9067899a,0,0,false,false,true}, // true blend needs RGB copy
    {3,10,base+1,0x20789aab,0,1}, {8,10,base+1,0x2089abbc,0,2},
    {14,10,base+2,0x209abccd,0,3}, {18,10,base+2,0x90a1cdde,0,3},
    {3,26,base+2,0x90aabbcc}, // saturated old Z still rejects this candidate
    {9,26,0xffffffu,0x90bbccdd}, // would pass falsely on a clamped GEQUAL
    {16,26,far_z+1,0x90ccddee,0,0,true}, // distinct saturated values must still order exactly
    {25,3,base+2,0x90ddeeff,0,0,false,true}, // positive depth slope, even though all sample floors are zero
    {8,3,0x200000u,0x20436587,0,1}, {3,30,0x200000u,0x906789ab}
};
constexpr unsigned base16=0xfffcu;
constexpr Draw z16_draws[]{
    {0,0,0x10000u,0x80123445},
    {3,3,base16+1,0x80123445,0xff00u,0,false,false,false,true},
    {8,3,base16,0x90234556,0,0,true,false,false,true},
    {13,3,base16,0x90345667,0,0,false,false,false,true},
    {20,3,base16+2,0x90456778,0x3cu,0,false,false,true,true},
    {25,3,0x12345u,0x9067899a}, // clamp both exact and float write
    {3,10,0x10000u,0x20789aab,0,1}, {8,10,0x10000u,0x2089abbc,0,2},
    {14,10,0x10000u,0x209abccd,0,3}, {18,10,0x10000u,0x90a1cdde,0,3},
    {3,26,base16+2,0x90aabbcc,0,0,false,false,false,true},
    {9,26,0xffffu,0x90bbccdd,0,0,true,false,false,true},
    {16,26,0x10000u,0x90ccddee},
    {45,26,0xffffu,0x90ddeeff,0,0,false,false,false,true,true}, // fixed-function, no snapshots
    {8,3,0x10000u,0x20436587,0,1}, // authored high bits need masked integer compare
    {3,30,0x10000u,0x906789ab}
};

void record(const Draw &s,unsigned at,bool z16) {
    auto gs=state(0,PSMCT24);
    gs.prim=3;
    auto &c=gs.ctx[0];
    c.frame |= std::uint64_t(s.mask)<<32;
    c.zbuf=z_page | (z16 ? 0x0a000000ull : 0ull) | (std::uint64_t(s.zmask)<<32);
    c.test=s.greater ? 0x70000u : 0x50000u;
    if (s.afail) c.test|=(s.afail<<12) | (64u<<4) | (5u<<1) | 1u;
    if (s.blend) { gs.prim|=64u; c.alpha=0x64u | (64ull<<32); } // (Cs-Cd)*64/128+Cd
    else if (z16 && !s.fixed) gs.prim|=64u; // effective source-only ABE, still native composition with Z
    std::array<Vertex,3> v{};
    for (unsigned i=0;i<v.size();++i) {
        v[i].x=16*(s.x+(i==1 ? leg_x : 0)); v[i].y=16*(s.y+(i==2 ? leg_y : 0));
        v[i].z=s.z+unsigned(s.slope && i==1); v[i].q=1;
        v[i].r=s.color; v[i].g=s.color>>8; v[i].b=s.color>>16; v[i].a=s.color>>24;
    }
    ++g_setup_generation;
    draw(gs,v.data(),v.size());
    auto &b=g_batch;
    hw::scene_position(at);
    hw::scene_batch({b.prims.data(),1,b.setups.data(),1,b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,
        b.zte,b.zwrite,b.minx,b.miny,b.maxx,b.maxy,nullptr,0,1},false);
    reset_batch();
}

struct ScopedDepthWrite {
    WGPUTextureView depth{};
    WGPURenderPipeline pipeline{};
    ~ScopedDepthWrite() { if(pipeline) wgpuRenderPipelineRelease(pipeline); }
};
std::shared_ptr<ScopedDepthWrite> authored_write(WGPUTextureView depth) {
    auto work=std::make_shared<ScopedDepthWrite>();
    work->depth=depth;
    auto wgsl=WGPU_SHADER_SOURCE_WGSL_INIT;
    wgsl.code={R"WGSL(
@vertex fn vs(@builtin(vertex_index) i:u32)->@builtin(position) vec4<f32> {
    let p=array<vec2<f32>,3>(vec2<f32>(-1.,-1.),vec2<f32>(3.,-1.),vec2<f32>(-1.,3.));
    return vec4<f32>(p[i],0.,1.);
}
@fragment fn fs()->@builtin(frag_depth) f32 { return bitcast<f32>(0x3e000001u); }
)WGSL",WGPU_STRLEN};
    auto shader=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shader.nextInChain=&wgsl.chain;
    const auto module=wgpuDeviceCreateShaderModule(g_device,&shader);
    auto pipeline=WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipeline.vertex.module=module;
    pipeline.vertex.entryPoint={"vs",2};
    auto fragment=WGPU_FRAGMENT_STATE_INIT;
    fragment.module=module;
    fragment.entryPoint={"fs",2};
    pipeline.fragment=&fragment;
    auto z=WGPU_DEPTH_STENCIL_STATE_INIT;
    z.format=WGPUTextureFormat_Depth32Float;
    z.depthCompare=WGPUCompareFunction_Always;
    z.depthWriteEnabled=WGPUOptionalBool_True;
    pipeline.depthStencil=&z;
    work->pipeline=wgpuDeviceCreateRenderPipeline(g_device,&pipeline);
    wgpuShaderModuleRelease(module);
    need(work->pipeline,"scoped authored depth pipeline");
    return work;
}

void run_z(const char *output,bool control,bool z16,bool authored_snapshot) {
    build_tables();
    need(init(Mode::primary) && g_scale==1 && g_pc_scene,"production headless scene initialization");
    hw::scene_extent(w,h,w,h);
    constexpr unsigned page=8192;
    std::array<unsigned,2*page/4> rgba{},z{};
    const auto sequence=z16 ? std::span<const Draw>(z16_draws) : std::span<const Draw>(draws);
    const auto authored_at=sequence.size()-2;
    const auto initial=[z16](unsigned y) { return z16 ? (y<24 ? base16 : 0xffffu) : (y<24 ? base : far_z); };
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        rgba[address32(0,1,x,y)/4]=background(x,y);
        if (z16) z[g_offz16s[y][x]/4]|=initial(y)<<(8*(g_offz16s[y][x]%4));
        else z[((y/32)*page+g_offz32[y%32][x])/4]=initial(y);
    }
    wgpuQueueWriteBuffer(g_queue,g_vram,0,rgba.data(),sizeof rgba);
    wgpuQueueWriteBuffer(g_queue,g_vram,z_page*page,z.data(),sizeof z);
    hw::source_memory_written();
    capture_targets=true;
    record(sequence[0],0,z16);
    capture_targets=false;
    const auto attachment=hw::scene_attachment();
    for (unsigned i=1;i<sequence.size();++i) {
        if (i==authored_at) {
            // A real opaque author writes an off-grid float. The production
            // bridge rounds integer Z but does not rewrite that float.
            hw::scene_position(i);
            const auto owner=authored_write(attachment.depth);
            need(hw::scene_append(attachment.generation,owner,+[](WGPUCommandEncoder enc,std::span<const void *const> work) noexcept {
                const auto &author=*static_cast<const ScopedDepthWrite *>(work.front());
                auto depth=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                depth.view=author.depth;
                depth.depthLoadOp=WGPULoadOp_Load; depth.depthStoreOp=WGPUStoreOp_Store;
                auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT; desc.depthStencilAttachment=&depth;
                const auto pass=wgpuCommandEncoderBeginRenderPass(enc,&desc);
                wgpuRenderPassEncoderSetScissorRect(pass,0,0,w,24); // preserve saturated raw Z below the cut
                wgpuRenderPassEncoderSetPipeline(pass,author.pipeline);
                wgpuRenderPassEncoderDraw(pass,3,1,0,0);
                wgpuRenderPassEncoderEnd(pass); wgpuRenderPassEncoderRelease(pass);
            },hw::SceneDepthAccess::may_write),"ordered off-grid authored depth");
        }
        record(sequence[i],i,z16);
    }
    hw::scene_prepare(nullptr);
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    constexpr std::size_t bytes=w*h*sizeof(unsigned);
    auto buf=make_buffer(2*bytes*planes.size(),WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    const auto snapshot=[&](unsigned checkpoint) {
        for (unsigned i=0;i<planes.size();++i) {
            auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=planes[i];
            if (i==2) from.aspect=WGPUTextureAspect_DepthOnly;
            auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
            to.buffer=buf; to.layout={bytes*(checkpoint*planes.size()+i),w*4,h};
            const WGPUExtent3D size{w,h,1};
            wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&size);
        }
    };
    for (unsigned i=0;i<sequence.size();++i) {
        if (i==authored_at) snapshot(0);
        const auto old_z=z_copies,old_rgb=rgb_copies,before=draw_calls;
        need(!hw::scene_encode(enc,i,nullptr,nullptr),"AFAIL/compare left a compute pass open");
        const auto &s=sequence[i];
        const bool fallback=z16 ? !s.zmask && s.z<=0xffffu : s.z>=0xffffffu || s.slope;
        const unsigned expect_z=(!s.fixed && (control || fallback || i>=authored_at))+unsigned(authored_snapshot && i==authored_at);
        const unsigned expect_rgb=!s.fixed && (control || s.blend || s.mask==0x3cu);
        if (z_copies-old_z!=expect_z || rgb_copies-old_rgb!=expect_rgb)
            throw std::runtime_error("snapshot counts at " + std::to_string(i) + ": Z=" + std::to_string(z_copies-old_z) +
                " RGBA=" + std::to_string(rgb_copies-old_rgb));
        if (!control && s.afail && i<authored_at) need(draw_calls-before==2,"copy-free split alpha phases not retained");
    }
    snapshot(1);
    auto commands=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands); hw::scene_submitted();
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
    std::array<unsigned,2*3*w*h> actual{};
    need(read_replay_buffer(buf,sizeof actual,actual.data()),"three attachment readback");
    wgpuBufferRelease(buf);
    for (auto tex:planes) wgpuTextureRelease(tex);

    const auto sample_depth=[](unsigned depth) { return float(std::min(depth,0xffffffu))/16777216.f; };
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        unsigned color=background(x,y), depth=initial(y);
        float fdepth=sample_depth(depth);
        const auto check=[&](unsigned checkpoint) {
            const std::array expected{color,depth,std::bit_cast<unsigned>(fdepth)};
            for (unsigned p=0;p<planes.size();++p) {
                const auto value=actual[(checkpoint*planes.size()+p)*w*h+y*w+x];
                if (value==expected[p]) continue;
                std::cerr<<x<<','<<y<<" checkpoint "<<checkpoint<<" plane "<<p<<" actual="<<std::hex<<value
                         <<" expected="<<expected[p]<<'\n';
                throw std::runtime_error("CT24 depth compare oracle mismatch");
            }
        };
        for (unsigned i=0;i<sequence.size();++i) {
            if (i==authored_at) {
                check(0);
                if(y<24) { depth=0x200000u; fdepth=off_grid; }
            }
            const auto &s=sequence[i];
            const auto mask=z16 ? 0xffffu : ~0u;
            const auto src_z=std::min(s.z,mask), old_z=depth&mask;
            if (x<s.x || y<s.y || (2*(x-s.x)+1)*leg_y+(2*(y-s.y)+1)*leg_x>=2*leg_x*leg_y ||
                src_z<old_z || (s.greater && src_z==old_z)) continue;
            const bool pass=!s.afail || s.color>>24>=64;
            if (!s.zmask && (pass || s.afail==2)) { depth=src_z; fdepth=sample_depth(depth); }
            if (pass || s.afail!=2) {
                unsigned c=s.color;
                if (s.blend) {
                    c=0;
                    for (unsigned shift:{0u,8u,16u}) c|=((((s.color>>shift)&255u)+((color>>shift)&255u))/2u)<<shift;
                }
                const auto mask=s.mask|0xff000000u;
                color=(c&~mask)|(color&mask);
            }
        }
        check(1);
    }
    std::ofstream file(output,std::ios::binary);
    file.write(reinterpret_cast<const char *>(actual.data()),sizeof actual); file.close();
    need(bool(file),"write bitwise A/B evidence");
    std::cout<<"PASS CT24/"<<(z16 ? "Z16S" : "Z32")<<" physical copies: RGBA="<<rgb_copies<<" Z="<<z_copies
             <<"; authored sync="<<(authored_snapshot ? "snapshot" : "in-place")
             <<"; 3072 exact samples/plane at each of two checkpoints\n";
}
}
}

int main(int argc,char **argv) try {
    if (argc!=5) throw std::runtime_error("usage: native-hw-z OUTPUT snapshot|attachment 32|16s snapshot|in-place");
    ps2::gs::gpu::run_z(argv[1],std::string_view(argv[2])=="snapshot",std::string_view(argv[3])=="16s",
                        std::string_view(argv[4])=="snapshot");
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; }
