// Headless production rasterer with the effective Viola 8504 CT24/Z16S
// writer descriptor. Small fixture textures/geometry, no retail payload.
#define AT1_NATIVE_AFAIL_HELPERS
#include "native_afail_wgpu.cpp"
#include "ps2/at1_tail_trace.hpp"

namespace { unsigned color_copies{}, depth_copies{}, direct_passes{};
std::uint64_t color_pixels{},depth_pixels{}; }
extern "C" void __real_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,
    const WGPUTexelCopyTextureInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder e,const WGPUTexelCopyTextureInfo *a,
    const WGPUTexelCopyTextureInfo *b,const WGPUExtent3D *n) {
    const auto pixels=std::uint64_t(n->width)*n->height;
    if (a->texture==planes[0]) { ++color_copies; color_pixels+=pixels; }
    if (a->texture==planes[1]) { ++depth_copies; depth_pixels+=pixels; }
    __real_wgpuCommandEncoderCopyTextureToTexture(e,a,b,n);
}
extern "C" WGPUComputePassEncoder __real_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder,const WGPUComputePassDescriptor *);
extern "C" WGPUComputePassEncoder __wrap_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder e,const WGPUComputePassDescriptor *d) {
    if (d && d->label.data) {
        const auto label=d->label.length==WGPU_STRLEN ? std::string_view(d->label.data) :
            std::string_view(d->label.data,d->label.length);
        if (label=="native field direct resolve") ++direct_passes;
    }
    return __real_wgpuCommandEncoderBeginComputePass(e,d);
}

namespace ps2::gs::gpu {
namespace {
constexpr unsigned n=24, initial_raw_z=64, atlas_index=0x8b;
constexpr float grid_z=initial_raw_z/16777216.f;
constexpr float authored_z=std::bit_cast<float>(std::bit_cast<unsigned>(grid_z)+1);
struct Ink { unsigned r,g,b,a,z; };
Ink ink(unsigned i) {
    constexpr unsigned alpha[]{31,63,64,98,128,170,0,255};
    return {128,i%2 ? 78u : 128u,i%2 ? 120u : 64u,alpha[i%8],(i%5==3 ? 58u : 64u+i%4)};
}

void push(State &s,std::array<Vertex,3> &v,unsigned at,bool descriptor) {
    ++g_setup_generation;
    draw(s,v.data(),v.size());
    auto &b=g_batch;
    need(b.prims.size()==kPrimWords && b.setups.size()==kSetupWords,"expected one field triangle");
    if (descriptor) need(b.setups[0]==0xea5e && (b.setups[7]==0x05044215u || b.setups[7]==0x06044215u) &&
        b.setups[3]==1 && b.setups[6]==0x3a && b.setups[4]==0 && b.setups[8]==64 && b.setups[23]==0xffff,
        "fixture diverged from observed 8504 descriptor");
    hw::scene_position(at);
    hw::scene_batch({b.prims.data(),1,b.setups.data(),1,b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,
        b.zte,b.zwrite,b.minx,b.miny,b.maxx,b.maxy,nullptr,0,1},false);
    reset_batch();
}

void run_field(const char *output,std::string_view route,bool depth_alias,bool sparse,bool varied) {
    build_tables();
    need(init(Mode::primary) && g_scale==1 && g_pc_scene,"headless field initialization");
    hw::scene_extent(w,h,w,h);
    constexpr unsigned page_bytes=8192;
    std::array<unsigned,2*page_bytes/4> rgba{};
    std::array<unsigned,kClutEntries> palette{};
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
        rgba[address32(0,1,x,y)/4]=background(x,y);
    palette[atlas_index]=0x808e471fu;
    wgpuQueueWriteBuffer(g_queue,g_clut,std::uint64_t(g_clut_slot)*sizeof(palette),palette.data(),sizeof(palette));
    wgpuQueueWriteBuffer(g_queue,g_vram,0,rgba.data(),sizeof(rgba));
    hw::source_memory_written();
    auto state0=state(0,PSMCT24);
    state0.ctx[0].zbuf=0x0a000000u | z_page;
    state0.ctx[0].test=0x30000u;
    state0.prim=3;
    std::array<Vertex,3> seed{};
    seed[0].x=48*16; seed[0].y=32*16;
    seed[1].x=56*16; seed[1].y=32*16;
    seed[2].x=48*16; seed[2].y=36*16;
    for (auto &p:seed) {p.z=initial_raw_z;p.q=1;p.a=128;}
    capture_targets=true;
    push(state0,seed,0,false);
    capture_targets=false;
    const auto target=hw::scene_attachment();
    need(target.generation && target.depth,"field target opened");
    hw::scene_position(1);
    auto owner=std::make_shared<WGPUTextureView>(target.depth);
    need(hw::scene_append(target.generation,owner,+[](WGPUCommandEncoder enc,std::span<const void *const> work) noexcept {
        auto depth=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=*static_cast<const WGPUTextureView *>(work.front());
        depth.depthLoadOp=WGPULoadOp_Clear; depth.depthStoreOp=WGPUStoreOp_Store;
        depth.depthClearValue=authored_z;
        auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT; desc.depthStencilAttachment=&depth;
        auto pass=wgpuCommandEncoderBeginRenderPass(enc,&desc);
        wgpuRenderPassEncoderEnd(pass); wgpuRenderPassEncoderRelease(pass);
    },hw::SceneDepthAccess::may_write),"off-grid authored depth invalidation");

    auto draw_state=state0;
    draw_state.prim=0x173u;
    draw_state.texa=1u<<15;
    draw_state.fogcol=0x005f9182u;
    auto &c=draw_state.ctx[0];
    c.tex0=(depth_alias ? z_page*32u : 0u) | (1ull<<14) | (std::uint64_t(PSMT8H)<<20) |
        (1ull<<26) | (1ull<<30) | (1ull<<34);
    c.tex1=1u<<5;
    c.alpha=0x44u | (128ull<<32);
    c.test=0x50000u | (1u<<12) | (64u<<4) | (5u<<1) | 1u;
    const auto aref=[varied](unsigned i) {
        constexpr unsigned refs[]{0,64,255,96,128,170,0,255};
        return varied ? refs[i%8] : 64u;
    };
    const auto textured=[varied](unsigned i) { return !varied || i%2==0; };
    if (sparse) {
        draw_state.prim=3u|64u; // untextured destination-dependent alpha blend
        c.alpha=0x64u | (64ull<<32);
        c.test=0x50000u;
        for (unsigned i=0;i<4;++i) {
            const unsigned x=i<2 ? 4u : 44u, y=4u, edge=8u;
            const auto vertices=i&1 ? std::array{std::pair{x+edge,y+edge},std::pair{x,y+edge},std::pair{x+edge,y}}
                                    : std::array{std::pair{x,y},std::pair{x+edge,y},std::pair{x,y+edge}};
            std::array<Vertex,3> v{};
            for (unsigned j=0;j<v.size();++j) {
                v[j].x=vertices[j].first*16; v[j].y=vertices[j].second*16;
                v[j].z=initial_raw_z+i+1; v[j].q=1;
                v[j].r=121u+i*21u; v[j].g=42u+i*29u; v[j].b=84u+i*11u; v[j].a=128;
            }
            // Distinct timeline frontiers produce the independent serial
            // control. Co-located frontiers can combine exact shared edges.
            push(draw_state,v,route=="serial" ? i+2 : 2,false);
        }
    } else for (unsigned i=0;i<n;++i) {
        c.clamp=i&1 ? 6 : 5;
        draw_state.prim=textured(i) ? 0x173u : 0x43u;
        c.test=0x50000u | (1u<<12) | (aref(i)<<4) | (5u<<1) | 1u;
        auto s=ink(i);
        if (varied && i==0) { s.a=0; s.z=82; } // first pixel requires a zero-alpha depth write
        const auto left=i==0 ? 2u : 4u;
        std::array<Vertex,3> v{};
        for (unsigned j=0;j<v.size();++j) {
            v[j].x=16*(left+(j==1 ? 16 : 0)); v[j].y=16*(4+(j==2 ? 16 : 0));
            v[j].z=s.z+(j==1 ? 16 : 0); v[j].u=v[j].v=8; v[j].q=1;
            v[j].r=s.r; v[j].g=s.g; v[j].b=s.b; v[j].a=s.a; v[j].f=255;
        }
        push(draw_state,v,2,!varied);
    }
    hw::scene_prepare(nullptr);
    ps2::tail_trace::source_frame=1;
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    need(!hw::scene_encode(enc,1,nullptr,nullptr),"unexpected seed compute pass");
    color_copies=depth_copies=draw_calls=render_passes=0;
    color_pixels=depth_pixels=0;
    need(!hw::scene_encode(enc,~0u,nullptr,nullptr),"unexpected field compute pass");
    const bool serial=route=="serial" || depth_alias;
    const bool direct=route=="direct" && !depth_alias;
    const unsigned copies=serial ? n : direct ? 0u : 2u;
    if (sparse) {
        const auto expected=route=="serial" ? 4u : 2u;
        std::cout<<"sparse frontier: RGB="<<color_copies<<" Z="<<depth_copies
                 <<" RGB pixels="<<color_pixels<<" Z pixels="<<depth_pixels<<std::endl;
        need(color_copies==expected && depth_copies==expected && color_pixels==expected*100u &&
             depth_pixels==expected*100u && direct_passes==0,
            "sparse frontier requires two independent copy regions per plane");
    } else if (color_copies!=copies || depth_copies!=copies ||
        render_passes!=(serial ? n : 4) || draw_calls!=(serial ? 2*n : n+4) || direct_passes!=(direct ? 2u : 0u))
        throw std::runtime_error("wrong field copy/pass admission: RGB=" + std::to_string(color_copies) + " Z=" + std::to_string(depth_copies) +
            " passes=" + std::to_string(render_passes) + " draws=" + std::to_string(draw_calls) +
            " direct=" + std::to_string(direct_passes));

    constexpr std::size_t bytes=w*h*sizeof(unsigned);
    auto buf=make_buffer(bytes*planes.size(),WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    for (unsigned i=0;i<planes.size();++i) {
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=planes[i];
        if (i==2) from.aspect=WGPUTextureAspect_DepthOnly;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=buf; to.layout={bytes*i,w*4,h};
        const WGPUExtent3D size{w,h,1};
        wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&size);
    }
    const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands); hw::scene_submitted();
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(enc);
    std::array<unsigned,3*w*h> actual{};
    need(read_replay_buffer(buf,sizeof actual,actual.data()),"field three-plane readback");
    wgpuBufferRelease(buf);
    for (auto tex:planes) wgpuTextureRelease(tex);
    if (sparse) {
        need(actual[5*w+5]!=background(5,5) && actual[5*w+45]!=background(45,5) &&
             actual[5*w+33]==background(33,5),"sparse draw coverage");
    } else if (!depth_alias) {
        for (auto x:{2u,8u,17u}) {
            constexpr unsigned y=5;
            unsigned color=background(x,y),z=initial_raw_z;
            float fz=authored_z;
            for (unsigned i=0;i<n;++i) {
                auto s=ink(i);
                if (varied && i==0) { s.a=0; s.z=82; }
                const auto left=i==0 ? 2u : 4u;
                if (x<left || (2*(x-left)+1)+(2*(y-4)+1)>=32) continue;
                const auto source_z=s.z+x-left;
                if (source_z<z) continue;
                const unsigned mul[]{s.r,s.g,s.b};
                for (unsigned c=0;c<3;++c) {
                    const auto shift=c*8;
                    const int texel=(palette[atlas_index]>>shift)&255u;
                    const int src=textured(i) ? (((texel*int(mul[c]))>>7)*255)>>8 : int(mul[c]);
                    const int dst=(color>>shift)&255u;
                    const auto out=std::clamp(dst+(((src-dst)*int(s.a))>>7),0,255);
                    color=(color&~(255u<<shift)) | (unsigned(out)<<shift);
                }
                if (s.a>=aref(i)) {z=source_z; fz=float(z)/16777216.f;}
            }
            const auto at=y*w+x;
            const std::array expected{color,z,std::bit_cast<unsigned>(fz)};
            for (unsigned k=0;k<3;++k) if (actual[k*w*h+at]!=expected[k]) {
                std::cerr<<"x="<<x<<" plane="<<k<<" expected="<<std::hex<<expected[k]<<" actual="<<actual[k*w*h+at]<<'\n';
                throw std::runtime_error("field exact integer/float oracle mismatch");
            }
        }
    }
    std::ofstream file(output,std::ios::binary);
    file.write(reinterpret_cast<const char *>(actual.data()),sizeof actual); file.close();
    need(bool(file),"field A/B output");
    std::cout<<"PASS field "<<(sparse ? "sparse disjoint snapshot frontier" :
                               depth_alias ? "Z16S dependency fallback" : varied ? "variable AREF and source shading" : "CT24 high-byte alias")<<": RGB="<<color_copies<<" Z="<<depth_copies
             <<" render="<<render_passes<<" draws="<<draw_calls<<" direct-compute="<<direct_passes<<'\n';
}
}
}

int main(int argc,char **argv) try {
    if (argc!=4) throw std::runtime_error("usage: native-field OUTPUT serial|snapshot|direct rgb-alias|depth-alias|sparse|varied");
    ps2::gs::gpu::run_field(argv[1],argv[2],std::string_view(argv[3])=="depth-alias",
                            std::string_view(argv[3])=="sparse",std::string_view(argv[3])=="varied");
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
