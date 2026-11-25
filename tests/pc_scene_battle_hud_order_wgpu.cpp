// Replay authenticated retail draws on one production scene target. The
// candidate affine is private to this stand; it does not affect a PLAYER.
#define main source_over_fixture_main
#include "pc_scene_source_over_wgpu.cpp"
#undef main
#include "at1_ui_coordinates.hpp"

namespace ps2::gs::gpu::hw {
namespace {
struct Draw {
    unsigned attr, rgba;
    std::array<int,8> xyuv;
};

int battle_hud(const std::string &atlas,const std::string &rows,const std::string &out) {
    std::ifstream file(atlas,std::ios::binary), source(rows);
    constexpr unsigned atlas_words=256*128;
    std::vector<unsigned> image(atlas_words+24);
    file.read(reinterpret_cast<char *>(image.data()),atlas_words*4);
    check(bool(file) && file.peek()==EOF,"complete stock atlas");
    std::uint64_t tex0;
    check(bool(source >> tex0),"captured TEX0");
    std::vector<Draw> commands;
    for (Draw d{}; source >> d.attr >> d.rgba;) {
        for (auto &x : d.xyuv) source >> x;
        check(bool(source),"complete draw record");
        commands.push_back(d);
    }
    check(commands.size()==88 || commands.size()==89,"complete retail HUD draws");
    std::array<unsigned,24> materials{~0u,0,0,0,0,0,0,0,
        0,256,128,0,0,256,128,4,~0u,0,0,0,0,0,0,0};
    std::copy(materials.begin(),materials.end(),image.begin()+atlas_words);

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
    const auto arena=gpu.upload(image.data(),image.size()*4);

    namespace hud = at1::ui_coordinates::source;
    using at1::ui_coordinates::Edge;
    hud::Rect bounds{65535,65535,-65535,-65535};
    for (const auto &d : commands) {
        const auto &[x,y,x2,y2,u,v,u2,v2]=d.xyuv;
        bounds.left=std::min(bounds.left,x); bounds.right=std::max(bounds.right,x2);
        bounds.top=std::min(bounds.top,y); bounds.bottom=std::max(bounds.bottom,y2);
    }
    // Inverse of the scene's existing centre projection at x=[0,640].
    // The test inset chooses an exactly integer physical displacement at
    // 1280 wide, so the original whole-image readback is a simple oracle.
    constexpr int wide_edge=(640-80)*16*4/3;
    constexpr hud::Rect wide_aperture{-80*16*4/3,0,wide_edge,448*16};
    constexpr auto margin=wide_edge-735*16;
    const auto plan=hud::dock_group(bounds,wide_aperture,hud::AxisDock{Edge::end,margin});
    const auto classic=hud::dock_group(bounds,{0,0,640*16,448*16},{});
    check(plan && plan->dx16>0 && classic && !classic->dx16 && !classic->dy16,"group fits aperture; classic is identity");
    check(!hud::dock_group(bounds,{0,0,1,448*16},hud::AxisDock{Edge::end,0}),"reject undersized aperture");
    for (unsigned mode=0;mode<5;++mode) {
        const bool wide=mode<3;
        const unsigned width=1280,height=wide?720:960,pitch=width*4;
        scene_extent(width,height,640,448,wide);
        State st{};
        st.colclamp=1;
        auto &c=st.ctx[0];
        c.frame=0x10a0000;
        c.zbuf=0x10a000118ull;
        c.scissor=639ull<<16 | 447ull<<48;
        std::array<unsigned,120> setups{};
        make_setup(st,6,setups.data());
        c.tex0=tex0; c.alpha=0x8000000044ull; c.test=0x30000;
        make_setup(st,0x156,setups.data()+40);
        c.alpha=0x8000000048ull;
        make_setup(st,0x46,setups.data()+80);
        std::vector<unsigned> prim(28*(commands.size()+1));
        const auto bits=[](float f){return std::bit_cast<unsigned>(f);};
        prim[1]=1; prim[6]=bits(640); prim[7]=bits(448); prim[13]=0x00423925;
        auto draw=[&,i=1u](const Draw &d) mutable {
            const bool bar=d.attr==0x46;
            auto *r=prim.data()+28*i++;
            r[0]=bar?2:1; r[1]=1; r[13]=d.rgba; r[20]=bits(1);
            auto [x,y,x2,y2,u,v,u2,v2]=d.xyuv;
            // Control mode 2 draws additive bars too early, leaving their
            // original data and geometry intact to isolate ordering.
            const float dx=(mode ? (wide?plan->dx16:classic->dx16) : 0)/16.f;
            r[4]=bits(x/16.f+dx); r[5]=bits(y/16.f);
            r[6]=bits((x2-x)/16.f); r[7]=bits((y2-y)/16.f);
            r[15]=bits(float(u)); r[16]=bits(float(v)); r[18]=bits(float(u2)); r[19]=bits(float(v2));
        };
        if (mode==2) for (const auto &d:commands) if (d.attr==0x46) draw(d);
        for (const auto &d:commands) if (mode!=2 || d.attr!=0x46) draw(d);
        SceneBatch batch{};
        batch.prims=prim.data(); batch.prim_count=unsigned(prim.size()/28);
        batch.setups=setups.data(); batch.setup_count=3;
        batch.fbw=10; batch.fpsm=1; batch.maxx=639; batch.maxy=447;
        const auto before=prim;
        scene_batch(batch,false,atlas_words,image);
        check(before==prim,"consumer changed original draw words");
        const auto picture=scene_picture({0,10,1,0,0,640,448,0,false,false,1},true,true);
        check(picture.width==width && picture.height==height,picture.reason);
        const auto readback=gpu.buffer(std::size_t(pitch)*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
        scene_seal(readback,pitch);
        scene_prepare(arena);
        const auto enc=wgpuDeviceCreateCommandEncoder(gpu.device,nullptr);
        check(!scene_encode(enc,0,nullptr,nullptr),"pending compute pass");
        const auto encoded=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(gpu.queue,1,&encoded);
        gpu.save(readback,std::size_t(pitch)*height,out+'/'+std::to_string(mode)+".rgba");
        scene_submitted();
        wgpuCommandBufferRelease(encoded); wgpuCommandEncoderRelease(enc); wgpuBufferRelease(readback);
    }
    check(!gpu.errors,"uncaptured Vulkan validation error");
    return 0;
}
}
}

int main(int argc,char **argv) try {
    return argc==4?ps2::gs::gpu::hw::battle_hud(argv[1],argv[2],argv[3]):1;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 2; }
