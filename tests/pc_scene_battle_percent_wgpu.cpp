// The admitted number plan is already a single rectangle. This fixture
// drives the real scene consumer, with synthetic texels, not a retail battle.
#define main source_over_fixture_main
#include "pc_scene_source_over_wgpu.cpp"
#undef main
#include "at1_battle_numbers.hpp"

namespace ps2::gs::gpu::hw {
namespace {
int battle_percent(const std::string &out) {
    Device gpu;
    ps2::gs::build_tables();
    std::vector<unsigned> tables;
    ps2::gs::swizzle_tables(tables);
    std::array<unsigned,512> clut{};
    std::array<WGPUBindGroupLayoutEntry,8> entries;
    for (unsigned i=0;i<entries.size();++i) {
        auto &e=entries[i]; e=WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        e.binding=i; e.visibility=WGPUShaderStage_Compute;
        e.buffer.type=i==2 ? WGPUBufferBindingType_Uniform : (i==1 || i==3 || i==6) ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Storage;
    }
    auto desc=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    desc.entries=entries.data(); desc.entryCount=entries.size();
    Context ctx{gpu.device,gpu.queue,gpu.upload(ps2::gs::g_memory,sizeof ps2::gs::g_memory),
        gpu.upload(tables.data(),tables.size()*4),gpu.upload(clut.data(),sizeof clut),
        wgpuDeviceCreateBindGroupLayout(gpu.device,&desc),1,kFixtureGsShader};
    check(scene_init(ctx),"native scene init");

    namespace num=at1::battle_numbers;
    namespace hud=at1::hud_packets;
    constexpr unsigned width=1301, height=733, pitch=(width*4+255)&~255u;
    constexpr unsigned color=0x801167d1u, bg=0x334455, fw=98, fh=22, texels=fw*fh;
    std::vector<unsigned> pixels(texels+16,color);
    pixels[texels]=~0u;
    const std::array<unsigned,8> material{0,fw,fh,0,0,fw,fh,4};
    std::copy(material.begin(),material.end(),pixels.begin()+texels+8);
    const auto arena=gpu.upload(pixels.data(),pixels.size()*4);
    hud::enabled=true;
    const auto row=num::percentage({*num::format(2520),485*16,156*16,16});
    check(row && row->width()==fw,"whole percentage row");

    for (unsigned mode=0; mode<4; ++mode) {
        const bool wide=mode!=2;
        scene_extent(width,height,640,448,wide);
        std::array<unsigned,80> setups{};
        State st{};
        st.colclamp=1;
        auto &c=st.ctx[0];
        c.frame=0x10a0000;
        c.zbuf=0x10a000118ull;
        c.scissor=639ull<<16 | 447ull<<48;
        make_setup(st,6,setups.data());
        c.tex0=0x20059485e13136c0ull; c.alpha=0x8000000044ull; c.test=0x30000;
        make_setup(st,0x156,setups.data()+40);
        std::array<unsigned,56> prim{};
        const auto sprite=[&](unsigned k,const std::array<float,8> &p,unsigned rgba) {
            auto *r=prim.data()+28*k;
            r[0]=k; r[1]=1; r[13]=rgba; r[20]=std::bit_cast<unsigned>(1.f);
            const unsigned at[]{4,5,6,7,15,16,18,19};
            for (unsigned j=0;j<p.size();++j) r[at[j]]=std::bit_cast<unsigned>(p[j]);
        };
        sprite(0,{0,0,640,448,0,0,0,0},bg);
        sprite(1,{485,156,fw,fh,0,0,fw*16,fh*16},0x80808080);
        const auto original=prim;
        const std::uint64_t frame=10+mode;
        auto owned=*row;
        owned.placement={{505*16,629*16,175*16},frame+1,hud::epoch.load()};
        const auto origin=num::percent_origin(owned);
        check(origin && origin->x==531*16 && origin->y==151*16,"authored source anchor");
        const num::ScenePercent place{1,1,frame+1,owned.placement.epoch+(mode==3),
            owned.current.x,owned.current.y,fw*16,fh*16,origin->x,origin->y};
        SceneBatch batch{};
        batch.prims=prim.data(); batch.prim_count=2; batch.setups=setups.data(); batch.setup_count=2;
        batch.fbw=10; batch.fpsm=1; batch.maxx=639; batch.maxy=447; batch.frame=frame;
        if (mode) batch.battle_percent=&place;
        scene_batch(batch,false,texels,pixels);
        check(prim==original,"native placement rewrote canonical draw records");
        const auto picture=scene_picture({0,10,1,0,0,640,448,0,false,false,frame+1},true,true);
        check(picture.width==width && picture.rgba8_draws==1,picture.reason);
        const auto readback=gpu.buffer(std::size_t(pitch)*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
        scene_seal(readback,pitch);
        scene_prepare(arena);
        const auto enc=wgpuDeviceCreateCommandEncoder(gpu.device,nullptr);
        check(!scene_encode(enc,0,nullptr,nullptr),"pending compute pass");
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(gpu.queue,1,&commands);
        gpu.save(readback,std::size_t(pitch)*height,out+'/'+std::to_string(mode)+".rgba");
        scene_submitted();
        wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(enc); wgpuBufferRelease(readback);
    }
    check(!gpu.errors,"uncaptured GPU validation error");
    return 0;
}
}
}

int main(int argc,char **argv) try {
    return argc==2 ? ps2::gs::gpu::hw::battle_percent(argv[1]) : 1;
} catch (const std::exception &e) {
    std::cerr<<e.what()<<'\n'; return 2;
}
