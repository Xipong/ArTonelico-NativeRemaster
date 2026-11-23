// Producer -> two versions at one GPU address -> fractional shared draws ->
// native destination -> external GS copy. Exercises the real submit planner.
#include "wave_offscreen_gpu.cpp"
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
constexpr unsigned W=64, H=32, source=0x3000, zbp=128*32, capture=64*32;
constexpr unsigned pc_w=321, pc_h=161, pitch=1536;
using Sprite=std::array<Vertex,2>;
void need(bool ok,const char *why) { if (!ok) throw std::runtime_error(why); }
State frame(unsigned bp,unsigned psm,unsigned w,unsigned h) {
    State s{}; s.prmodecont=s.colclamp=1; s.prim=6;
    s.ctx[0].frame=(bp/32)|(1ull<<16)|(std::uint64_t(psm)<<24);
    s.ctx[0].scissor=(std::uint64_t(w-1)<<16)|(std::uint64_t(h-1)<<48);
    return s;
}
Sprite sprite(unsigned x,unsigned y,unsigned w,unsigned h,unsigned rgba,unsigned z=0) {
    Sprite out{};
    for (unsigned j=0;j<2;++j) {
        auto &v=out[j]; v.x=x+j*w; v.y=y+j*h; v.z=z; v.q=1;
        v.r=rgba; v.g=rgba>>8; v.b=rgba>>16; v.a=rgba>>24;
    }
    return out;
}
void kick(const State &s,const Sprite &v) { ++g_setup_generation; draw(s,v.data(),2); }

void shade_version(unsigned rgb,unsigned tint,unsigned left) {
    kick(frame(source,PSMCT16,32,32),sprite(0,0,512,512,rgb));
    auto s=frame(0,PSMCT24,W,H); s.prim=0x156; s.texa=0x8000008080ull;
    auto &c=s.ctx[0];
    c.tex0=source|(1ull<<14)|(2ull<<20)|(5ull<<26)|(5ull<<30)|(1ull<<34)|(1ull<<61);
    c.tex1=0x60; c.alpha=0x48; c.test=0x50000; c.zbuf=(1ull<<32)|(0xaull<<24)|(zbp/32);
    // Splits at the original CLUT placement and consumes the real drawn
    // source, not host-linear pixels fed to the native callback.
    for (unsigned i=0;i<13;++i) {
        load_clut(c.tex0,0);
        auto stripe=sprite((left+i)*16-3,5,16,480,tint,20);
        stripe[0].u=i*16+8; stripe[0].v=8; stripe[1].u=(i+1)*16+8; stripe[1].v=520;
        kick(s,stripe);
    }
}

int run(bool reference) {
    build_tables(); need(init(Mode::primary)&&g_scale==5,"headless scale 5");
    hw::Context context{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    g_pc_scene=hw::scene_init(context); need(g_pc_scene,"scene initialization");
    g_dec_on=false; // exercise physically distinct CLD requests on both legs
    hw::scene_extent(pc_w,pc_h,W,H,true);
    auto clear=frame(0,PSMCT24,W,H);
    clear.ctx[0].zbuf=(0xaull<<24)|(zbp/32); clear.ctx[0].test=0x30000;
    kick(clear,sprite(0,0,W*16,H*16,0x00100c08));
    // Depth is read-only: the bottom half has prior depth 21, just above
    // the tested strips' 20, while the top half has depth zero.
    kick(clear,sprite(0,16*16,W*16,16*16,0x00100c08,21));

    shade_version(0x80f80000,0x20ff0000,1); // blue phase
    State copy{}; copy.bitbltbuf=(1ull<<16)|(1ull<<24)|(std::uint64_t(capture)<<32)|(1ull<<48)|(1ull<<56);
    copy.trxreg=W|(std::uint64_t(H)<<32); local_copy(copy);
    shade_version(0x8000f800,0x10ffffff,24); // replace the same address before white modulation
    flush_all();
    const auto pic=hw::scene_picture({0,1,PSMCT24,0,0,W,H,0,false,false,1},true,true);
    need(pic.width==pc_w && pic.height==pc_h,"native scene did not retain an eligible target");
    auto image=make_buffer(pitch*pc_h,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(image,pitch);
    submit(); need(wait_gpu(),"queue completion");
    std::vector<std::uint32_t> v((capture*256+8192)*25/4);
    need(read_back(g_vram,v.size()*4,v.data()),"target readback");
    const auto pixel=[&](unsigned bp,unsigned x,unsigned y) {const auto a=address32(bp,1,x,y)/4;return v[a*25+12]&0xffffff;};
    // Assert real pixel contribution, order, depth and unmodified neighbors.
    for (unsigned bp : {0u,capture}) {
        need(pixel(bp,8,8)==0x004f0c08,"blue phase or retained external read lost");
        need(pixel(bp,8,20)==0x00100c08,"GEQUAL incorrectly passed below the depth boundary");
        need(pixel(bp,14,8)==0x00100c08,"fractional half-open edge leaked");
        need(pixel(bp,29,8)==(bp?0x00100c08u:0x00102b08u),"white phase used stale/default surface or moved past its reader");
    }
    std::vector<std::uint32_t> pc(pitch*pc_h/4);
    need(read_back(image,pc.size()*4,pc.data()),"native scene pixels");
    const auto project=[&](double x,double y) {return pc[unsigned(y*pc_h/H)*pitch/4 + unsigned((0.75*x+0.125*W)*pc_w/W)] & 0xffffff;};
    need(project(8.5,8.5)==0x004f0c08 && project(29.5,8.5)==0x00102b08,"native seal lost one of its ordered versions");
    need(project(14.5,8.5)==0x00100c08 && project(8.5,20.5)==0x00100c08,"native projection lost clipping or Z");
    wgpuBufferRelease(image);
    need(reference ? g_dispatches[kRaster]>=26 : g_dispatches[kRaster]<10,"wrong raster route");
    std::cout<<(reference?"reference":"owned")<<" raster="<<g_dispatches[kRaster]<<'\n';
    return 0;
}
}
}
int main(int argc,char**) try { return ps2::gs::gpu::run(argc==2); }
catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
