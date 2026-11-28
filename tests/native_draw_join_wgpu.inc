// Included by scene_texture_seal_wgpu.cpp: it owns the real headless renderer.
namespace {
struct DrawCallCensus {
    bool split_for_control{};
    unsigned physical_calls{}, joined_calls{};
};
DrawCallCensus *draw_call_census{};
unsigned native_draw_calls{};
}
extern "C" void __real_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder pass,std::uint32_t n,std::uint32_t instances,std::uint32_t first,std::uint32_t instance) {
    ++native_draw_calls;
    if (auto *c=draw_call_census) {
        ps2::gs::gpu::need(n && n%6==0 && instances==1,"join replay must contain only complete sprites");
        c->joined_calls+=n>6;
        if (c->split_for_control) {
            // Same pass, pipeline, bind group and vertices as the candidate;
            // restore one GPU call per sprite without introducing a barrier.
            for (auto off=0u;off<n;off+=6) {
                ++c->physical_calls;
                __real_wgpuRenderPassEncoderDraw(pass,6,instances,first+off,instance);
            }
            return;
        }
        ++c->physical_calls;
    }
    __real_wgpuRenderPassEncoderDraw(pass,n,instances,first,instance);
}

namespace ps2::gs { extern std::uint32_t g_offz32[32][64]; }
namespace ps2::gs::gpu {
namespace {
void native_draw_join_order() {
    constexpr unsigned draw_w=3200,draw_h=1800, count=32;
    constexpr unsigned zbp=0x80u*32, tex_a=0x2000u, tex_b=0x2100u;
    constexpr unsigned colors[]{0x8026d162,0x80ec5d27};
    constexpr auto depth_bytes=2u*8192;
    struct Result {
        std::vector<unsigned> pixels;
        std::array<unsigned,depth_bytes/4> depth;
        DrawCallCensus dense,mixed;
    };
    const auto run=[&](bool control) {
        hw::scene_reset(true);
        hw::scene_extent(draw_w,draw_h,width,height);
        wgpuQueueWriteBuffer(g_queue,g_vram,tex_a*256,&colors[0],4);
        wgpuQueueWriteBuffer(g_queue,g_vram,tex_b*256,&colors[1],4);
        hw::source_memory_written();
        auto seed=state(0,PSMCT24);
        seed.ctx[0].zbuf=0x01000080u; // Z24 writes to a disjoint packed plane
        seed.ctx[0].test=0x30000; // unconditional
        const auto emit=[&](const State &s,Quad q,unsigned rgb,unsigned a,unsigned z,unsigned at) {
            auto v=make_sprite(q,rgb);
            for (auto &p:v) { p.a=a; p.z=z; }
            queue_state(s,v,at);
        };
        emit(seed,{0,0,width,height},0x473625,128,10,0);
        seal_submit();

        auto depth=seed;
        depth.ctx[0].test=0x50000; // GEQUAL depth, simultaneous write
        for (unsigned i=0;i<count;++i)
            emit(depth,{double(2+(i%8)*3),double(2+(i/8)*6),4,5},0x673123u+i*0x123u,64+16*(i%4),40+i,1);

        auto blend=seed;
        blend.prim|=64u;
        blend.ctx[0].test=0;
        blend.ctx[0].zbuf|=1ull<<32;
        blend.ctx[0].alpha=0xa4u|(128ull<<32); // unit (Cs-Cd): order is observable
        emit(blend,{26,0,5,9},0x907050,128,0,2);
        emit(blend,{26,0,5,9},0x806040,128,0,2);

        auto dec=seed;
        dec.ctx[0].zbuf|=1ull<<32;
        dec.prim=0x116;
        dec.ctx[0].tex0=tex_a|(1ull<<14)|(1ull<<34)|(1ull<<35); // CT32 1x1 DECAL, one binding
        emit(dec,{32,0,7,12},0,128,0,2);
        emit(dec,{32,12,7,12},0,128,0,2);
        dec.ctx[0].tex0=(dec.ctx[0].tex0&~0x3fffull)|tex_b; // different texture, same pipeline
        emit(dec,{39,0,9,12},0,128,0,2);
        emit(dec,{39,12,9,12},0,128,0,2);
        dec.ctx[0].scissor|=52u; // same texture, distinguish the per-run scissor
        emit(dec,{48,0,16,24},0,128,0,2);

        // The split alpha-fail draws must retain their per-sprite gates.
        auto split=depth;
        split.ctx[0].test=0x50000|(2u<<12)|(64u<<4)|(5u<<1)|1u; // AFAIL=ZB_ONLY
        emit(split,{0,30,12,12},0x447234,32,200,3);
        emit(split,{8,30,12,12},0x7bcc2b,128,150,3);
        auto probe=seed;
        probe.ctx[0].zbuf|=1ull<<32;
        probe.ctx[0].test=0x50000;
        emit(probe,{0,30,24,12},0xf8241e,128,125,4);

        hw::scene_position(5);
        need(hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,301},true,true).width==draw_w,
             "joined replay did not select the QHD/125% target");
        const auto image=hw::scene_seal_texture();
        need(bool(image),"joined replay did not seal color");
        hw::scene_prepare(nullptr);
        auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        Result out{};
        out.dense.split_for_control=out.mixed.split_for_control=control;
        draw_call_census=&out.dense;
        const auto before=render_passes;
        need(!hw::scene_encode(enc,1,nullptr,nullptr) && render_passes-before==1,"dense draw pass changed");
        draw_call_census=&out.mixed;
        need(!hw::scene_encode(enc,~0u,nullptr,nullptr),"joined replay left a compute pass open");
        draw_call_census=nullptr;
        hw::export_dirty_surfaces(enc);
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(enc);
        hw::scene_submitted();
        out.pixels=seal_read(image);
        need(read_back(g_vram,depth_bytes,out.depth.data(),zbp*256),"packed exact-Z replay readback");
        return out;
    };
    const auto joined=run(false), control=run(true);
    need(joined.dense.physical_calls==1 && control.dense.physical_calls==count && joined.dense.joined_calls==1,
         "32 consecutive ordered runs were not encoded as one sprite draw");
    need(joined.mixed.joined_calls==3 && joined.mixed.physical_calls+3==control.mixed.physical_calls,
         "call count disagrees with texture, scissor or split-pass barriers");
    need(joined.pixels==control.pixels,"joining changed QHD RGBA bytes");
    need(joined.depth==control.depth,"joining changed the packed exact-Z plane");
    const auto rgb=[&](unsigned x,unsigned y) {
        const auto px=(2*x+1)*draw_w/(2*width), py=(2*y+1)*draw_h/(2*height);
        return joined.pixels[py*((draw_w+63)&~63u)+px]&0xffffffu;
    };
    const auto z=[&](unsigned x,unsigned y) {
        // Independent GS address-table oracle: two pages at FBW 1.
        return joined.depth[((y/32)*8192+g_offz32[y%32][x])/4]&0xffffffu;
    };
    need(z(3,3)==40 && z(5,3)==41 && z(9,33)==200 && z(16,33)==150 && z(22,33)==10,
         "depth oracle did not distinguish overlap, split gate and unchanged samples");
    need(rgb(28,3)==0x372615 && rgb(33,3)==(colors[0]&0xffffffu) && rgb(42,3)==(colors[1]&0xffffffu) &&
         rgb(50,3)==0x473625 && rgb(53,3)==(colors[1]&0xffffffu) &&
         rgb(9,33)==0x473625 && rgb(16,33)==0x7bcc2b && rgb(22,33)==0xf8241e,
         "color oracle did not distinguish material, scissor and depth state");
    std::cout<<"PASS ordered QHD draw join: dense calls "<<control.dense.physical_calls<<" -> "<<joined.dense.physical_calls
             <<", mixed calls "<<control.mixed.physical_calls<<" -> "<<joined.mixed.physical_calls
             <<", exact RGBA and packed Z\n";
}
}
}
