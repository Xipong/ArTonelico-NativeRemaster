// Real localized AT_BATTLE BC3, ordered two-piece frame from the retail draw list.
// Keep controlled background captures separate from live game observations.
#define main source_over_fixture_main
#include "pc_scene_source_over_wgpu.cpp"
#undef main

namespace ps2::gs::gpu::hw {
namespace {
int battle_atlas(const char *path, const std::string &out) {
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
    check(scene_init(ctx),"production PC scene init");

    constexpr unsigned hd_words=1024*512/4;
    std::vector<unsigned> image(hd_words+16);
    std::ifstream file(path,std::ios::binary);
    file.seekg(128);
    file.read(reinterpret_cast<char *>(image.data()),hd_words*4);
    check(bool(file) && file.peek()==EOF,"expected one complete BC3 page");
    image[hd_words]=~0u; // setup 0 is the ordinary color clear
    const std::array<unsigned,8> replacement{0,1024,512,0,0,256,128,3};
    std::copy(replacement.begin(),replacement.end(),image.begin()+hd_words+8);
    const auto arena=gpu.upload(image.data(),image.size()*4);
    for (const auto extent : {std::array{3200u,1800u},std::array{1301u,733u}}) {
        const auto [width,height]=extent;
        const unsigned pitch=(width*4+255)&~255u;
        scene_extent(width,height,640,448,true);
        std::array<unsigned,80> setups{};
        State st{};
        st.colclamp=1;
        auto &c=st.ctx[0];
        c.frame=0x10a0000;
        c.zbuf=0x10a000118ull;
        c.scissor=639ull<<16 | 447ull<<48;
        make_setup(st,6,setups.data());
        // Retained exact Battle Burst register trace (point even though the file's TEX1 is linear).
        c.tex0=0x20059485e13136c0ull; c.alpha=0x8000000044ull; c.test=0x30000;
        make_setup(st,0x156,setups.data()+40);
        std::array<unsigned,112> prim{};
        const auto sprite=[&](unsigned k,unsigned si,const std::array<float,8> &p,unsigned color) {
            auto *r=prim.data()+28*k;
            r[0]=si; r[1]=1; r[13]=color; r[20]=std::bit_cast<unsigned>(1.f);
            const unsigned at[]{4,5,6,7,15,16,18,19};
            for (unsigned j=0;j<p.size();++j) r[at[j]]=std::bit_cast<unsigned>(p[j]);
        };
        constexpr unsigned bg=0x00a32669;
        sprite(0,0,{0,0,640,448,0,0,0,0},bg);
        // The trace's authored UVs and 26x106/26x35 shapes. Place the joined cells at the
        // attachment reference's Y phase, not a synthetic aligned multiple of the PC sample grid.
        sprite(1,1,{380,205,26,106,8,360,424,2056},0x80808080);
        sprite(2,1,{380,311,26,35,424,360,840,920},0x80808080);
        // Intentional repeat includes guest samples on both sides of the page edge.
        sprite(3,1,{450,300,26,14,8,1928,424,2152},0x80808080);
        SceneBatch batch{};
        batch.prims=prim.data(); batch.prim_count=4; batch.setups=setups.data(); batch.setup_count=2;
        batch.fbw=10; batch.fpsm=1; batch.maxx=639; batch.maxy=447;
        scene_batch(batch,false,hd_words,image);
        const auto picture=scene_picture({0,10,1,0,0,640,448,0,false,false,1},true,true);
        check(picture.width==width && picture.rgba8_draws==3,"replacement scene selected");
        const auto readback=gpu.buffer(std::size_t(pitch)*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
        scene_seal(readback,pitch);
        scene_prepare(arena);
        const auto enc=wgpuDeviceCreateCommandEncoder(gpu.device,nullptr);
        check(!scene_encode(enc,0,nullptr,nullptr),"pending compute pass");
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(gpu.queue,1,&commands);
        gpu.save(readback,std::size_t(pitch)*height,out+'/'+std::to_string(width)+".rgba");
        scene_submitted();
        wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(enc); wgpuBufferRelease(readback);
    }
    check(!gpu.errors,"uncaptured GPU validation error");
    return 0;
}
}
}

int main(int argc,char **argv) try {
    return argc==3 ? ps2::gs::gpu::hw::battle_atlas(argv[1],argv[2]) : 1;
} catch (const std::exception &e) {
    std::cerr<<e.what()<<'\n'; return 2;
}
