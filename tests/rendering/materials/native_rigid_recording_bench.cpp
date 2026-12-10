// Build this identical workload against each revision's production renderer.
#define AT1_NATIVE_PC_ONLY
#define main material_fixture_main
#include AT1_BENCH_FIXTURE
#undef main
#include <numeric>
#include <time.h>
namespace gpu=ps2::renderer::gpu;
namespace scene_source=ps2::scene_source;

namespace {
std::uint64_t sealed_bytes{};
unsigned sealed_pages{};
}
extern "C" At1VkBool __real_at1VkEncoderSealUpload(At1VkEncoder,At1VkBuffer,std::uint64_t);
extern "C" At1VkBool __wrap_at1VkEncoderSealUpload(At1VkEncoder encoder,At1VkBuffer buffer,std::uint64_t bytes) {
    const auto sealed=__real_at1VkEncoderSealUpload(encoder,buffer,bytes);
    if(measure_world && sealed) {sealed_bytes+=bytes;++sealed_pages;}
    return sealed;
}

int main(int argc,char **argv) try {
    using namespace ps2;
    using namespace ps2::renderer;
    using namespace ps2::renderer::gpu;
    using namespace hw;
    using namespace hw::pc_material_test;
    struct RendererLifetime {~RendererLifetime(){gpu::shutdown();}} renderer;
    const unsigned samples=argc>1 ? std::stoul(argv[1]) : 60;
    const unsigned warmup=argc>2 ? std::stoul(argv[2]) : 12;
    const unsigned meshes=argc>3 ? std::stoul(argv[3]) : 128;
    const bool occluded=argc>4 && std::string_view(argv[4])=="occluded";
    need(samples && samples<=1000 && warmup<=100 && meshes && meshes<=512 &&
         (argc<=4 || occluded || std::string_view(argv[4])=="perspective"),
         "rigid-bench [samples [warmup [meshes [perspective|occluded]]]]");
    need(init(nullptr) && g_pc_scene,"headless rigid benchmark initialization");
    need(g_gpu.paired_vertex_layout && g_gpu.map_ordered_local,"paired local-read capability");
    constexpr unsigned physical_w=1280,physical_h=960,quads=32;
    initialize(PSMCT24,physical_w,physical_h,PSMZ16);
    constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x524947494442ull;
    std::array<std::uint8_t,128*128> indices{};
    for(unsigned i=0;i<indices.size();++i)indices[i]=(11*(i%128)+19*(i/128))&255u;
    std::array<unsigned,256> palette{};
    for(unsigned i=0;i<palette.size();++i)palette[i]=((96u+i%33u)<<24)|(i*0x010103u&0xffffffu);
    gpu::publish_image({{image,0,0},128,128,PSMT8,indices});
    gpu::publish_image({{image+1,0,0},256,1,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
    std::vector<Recipe> recipes;
    for(unsigned i=0;i<meshes;++i) {
        auto item=recipe({},PSMCT24,0x510000+i,PSMZ16);
        item.source.prim|=16u;item.state.prim=item.source.prim;
        item.source.image_source={image,0,0};
        item.source.palette_source={{image+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
        auto &ctx=item.state.ctx[0];
        ctx.tex0=(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(7ull<<26)|(7ull<<30)|(1ull<<34);
        ctx.tex1=(1u<<5)|(1u<<6);ctx.clamp=0;
        using View=scene_source::WorldGeometry::VertexView;
        auto table=std::make_shared<View::Table>();
        constexpr std::array<std::array<float,2>,6> corners{{{0,0},{1,0},{0,1},{1,0},{1,1},{0,1}}};
        for(unsigned j=0;j<quads;++j)for(const auto &corner:corners) {
            const auto [u,v]=corner;
            auto &vertex=table->emplace_back();
            vertex.local={float((j+(occluded ? 0u : i))%16)*3.5f+.125f+u*3.f,
                float((j/16+(occluded ? 0u : i/16))%12)*3.5f+.125f+v*3.f,
                occluded ? 10000.f-8.f*i : 100.f+float(i+j),float(j+2)};
            vertex.extra={120.f+float(i%7),100.f+float(j%17),130.f,128.f};
            vertex.uv={u*2.f,v*2.f};vertex.q=.75f+float(j%4)*.0625f;
            vertex.rgba=0x80808080u;
        }
        auto geometry=std::make_shared<scene_source::WorldGeometry>(
            std::make_shared<View>(table,true,0,table->size()));
        geometry->revision=1;geometry->count=table->size();geometry->topology=scene_source::WorldTopology::triangles;
        item.source.geometry=std::move(geometry);recipes.push_back(std::move(item));
    }
    const auto cpu_time=[] {
        timespec stamp{};
        need(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&stamp)==0,"rigid recording CPU clock");
        return std::uint64_t(stamp.tv_sec)*1'000'000'000u+std::uint64_t(stamp.tv_nsec);
    };
    unsigned source_frame=1;
    std::vector<unsigned> draw_sizes;draw_sizes.reserve(16);
    const auto record=[&](unsigned phase,unsigned program,bool timed) {
        auto model=std::make_shared<scene_source::WorldModelState>();
        model->program=program;model->camera=model->normal=identity;model->clip={0,0,0,1000000};
        if(!occluded) {model->camera[0][3]=.00017f;model->camera[1][3]=-.00006f;}
        model->camera[3][0]=float(phase)*.0625f;model->camera[3][1]=float(phase)*.09375f;
        const auto prepared_before=prepared_vertex_draws[0];
        sealed_bytes=sealed_pages=0;measure_world=true;
        draw_sizes.clear();captured_prepared_sizes=&draw_sizes;
        const auto cpu=cpu_time();const auto begin=std::chrono::steady_clock::now();
        for(auto &item:recipes) {item.source.frame=source_frame;item.source.program=model;queue(item);}
        ++source_frame;
        const auto encoder=encode();
        const auto recorded=std::chrono::steady_clock::now();const auto cpu_recorded=cpu_time();
        submit(encoder);
        const auto submitted=std::chrono::steady_clock::now();const auto cpu_submitted=cpu_time();
        fence();measure_world=false;captured_prepared_sizes=nullptr;
        const auto complete=std::chrono::steady_clock::now();
        if(program==6)need(prepared_vertex_draws[0]>prepared_before &&
            std::accumulate(draw_sizes.begin(),draw_sizes.end(),0u)==meshes*quads*6,
            "rigid workload executed every prepared triangle");
        if(timed)std::printf("RIGID_RECORD phase=%u submission=%llu record_us=%.3f record_cpu_us=%.3f "
            "finish_submit_us=%.3f finish_submit_cpu_us=%.3f complete_us=%.3f sealed_bytes=%llu pages=%u draws=%u\n",
            phase,(unsigned long long)last_submission,
            std::chrono::duration<double,std::micro>(recorded-begin).count(),double(cpu_recorded-cpu)/1000.,
            std::chrono::duration<double,std::micro>(submitted-recorded).count(),double(cpu_submitted-cpu_recorded)/1000.,
            std::chrono::duration<double,std::micro>(complete-begin).count(),(unsigned long long)sealed_bytes,sealed_pages,
            prepared_vertex_draws[0]-prepared_before);
    };
    // Both routes execute identical color, perspective UV and depth inputs.
    // General Model projection supplies the independent device reference.
    for(unsigned phase=0;phase<3;++phase) {
        record(phase,8,false);
        const auto reference=read_exact_planes(at1VkBeginEncoding(g_device),*SC.target().gen,physical_w,physical_h);
        record(phase,6,false);
        const auto actual=read_exact_planes(at1VkBeginEncoding(g_device),*SC.target().gen,physical_w,physical_h);
        need(actual==reference,"rigid benchmark differs from general Model RGBA8/R32/D32");
        need(std::ranges::count(actual.color,background)<std::ptrdiff_t(actual.color.size()-16),
             "rigid benchmark must shade visible pixels after each target clear");
    }
    for(unsigned i=0;i<warmup+samples;++i)record(i%3,6,i>=warmup);
    std::fflush(stdout);
    at1VkFinishQueueTiming(g_device);
    std::printf("RIGID_ACCEPT samples=%u warmup=%u meshes=%u triangles=%u dimensions=%ux%u mode=%s vertex_bytes=%zu\n",
        samples,warmup,meshes,meshes*quads*2,physical_w,physical_h,occluded ? "occluded" : "perspective",sizeof(PairedWorldVertex));
    return 0;
} catch(const std::exception &error) {
    std::fprintf(stderr,"RIGID_FAILURE %s\n",error.what());return 1;
}
