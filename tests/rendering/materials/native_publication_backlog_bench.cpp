// Compile this same source against each revision's production source receiver.
#define AT1_NATIVE_PC_ONLY
#define main material_fixture_main
#include AT1_BENCH_FIXTURE
#undef main
#include <time.h>

int main(int argc,char **argv) try {
    using namespace ps2;
    using namespace ps2::renderer;
    using namespace ps2::renderer::gpu;
    using namespace hw;
    using namespace hw::pc_material_test;
    constexpr auto width=pc_material_test::width,height=pc_material_test::height;
    struct RendererLifetime {~RendererLifetime(){gpu::shutdown();}} renderer;
    const unsigned backlog=argc>1 ? std::stoul(argv[1]) : 530;
    const unsigned samples=argc>2 ? std::stoul(argv[2]) : 2000;
    need(backlog && backlog<=4096 && samples && samples<=100000,
         "publication-backlog [retained publications [measured sources]]");
    need(init(nullptr) && g_pc_scene,"headless source publication initialization");
    initialize(PSMCT24);
    Layer leaf;leaf.x=8;leaf.w=24;leaf.z=180;
    auto item=recipe(leaf,PSMCT24,0x4241434b);
    std::vector<std::shared_ptr<const live::WorldInstance>> held(backlog);
    const auto clock=[](clockid_t domain=CLOCK_THREAD_CPUTIME_ID) {
        timespec stamp{};
        need(clock_gettime(domain,&stamp)==0,"source publication CPU clock");
        return std::uint64_t(stamp.tv_sec)*1'000'000'000ull+std::uint64_t(stamp.tv_nsec);
    };
    std::vector<std::uint64_t> times;times.reserve(samples);
    const auto warmup=backlog+32,total=warmup+samples;
    std::uint64_t begin_cpu{};
    std::chrono::steady_clock::time_point begin_wall;
    for(unsigned i=0;i<total;++i) {
        if(i==warmup) {
            fence();
            begin_cpu=clock(CLOCK_PROCESS_CPUTIME_ID);
            begin_wall=std::chrono::steady_clock::now();
        }
        item.source.frame=i+1;
        auto &camera=item.source.source.camera;
        camera.sample=i+1;camera.view[3][0]=float(i%7);camera.eye[0]=-float(i%7);
        const auto start=clock();
        auto publication=queue(item);
        const auto elapsed=clock()-start;
        if(i>=warmup)times.push_back(elapsed);
        held[i%backlog]=std::move(publication);
        // Every source passes through ordinary scene encoding and submission.
        // The retained leases model delayed readers; only their admission
        // cost is timed, independently of clear/submit/fence and readback.
        submit(encode(true,background,false));
        if((i+1)%16==0)fence();
    }
    fence();
    const auto process_ns=clock(CLOCK_PROCESS_CPUTIME_ID)-begin_cpu;
    const auto wall_ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin_wall).count();
    const auto staging=make_gen(width,height,width,height);
    live::LOp opening{};opening.picture_layout=0x4241434b;
    opening.motion_clear=std::array<std::uint8_t,4>{
        background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
    live::motion_begin_native(*staging,opening);
    const auto target=::at1::vulkan_scene::VisualTarget::retain(
        {opening.picture_layout,width,height},staging->id,staging->color,staging->depth,0xffffffu);
    need(bool(target),"retain source backlog output");
    for(const auto i:{total-backlog,total-1,total-backlog}) {
        auto scene=*staging->motion->native;
        scene.actions.emplace_back(live::OwnedScene::World{held[i%backlog]});
        const auto encoder=at1VkBeginEncoding(g_device);
        need(scene.record(0,encoder,*target,staging.get()),"record the oldest/newest delayed source");
        auto expected=leaf;expected.x+=float(i%7);
        oracle(read(encoder,target->color(),target->depth()),std::span(&expected,1),PSMCT24,
               "publication backlog retains each original camera and geometry");
    }
    std::uint64_t sum=0;for(const auto elapsed:times)sum+=elapsed;
    std::ranges::sort(times);
    std::printf("PUBLICATION_BACKLOG retained=%u samples=%u mean_ns=%.3f p50_ns=%llu p95_ns=%llu process_ns=%llu wall_ns=%llu submitted_sources=%u oldest_source=%u newest_source=%u pixels=pass\n",
        backlog,samples,double(sum)/samples,(unsigned long long)times[times.size()/2],
        (unsigned long long)times[(times.size()-1)*95/100],(unsigned long long)process_ns,
        (unsigned long long)wall_ns,samples,total-backlog+1,total);
    return 0;
} catch(const std::exception &error) {
    std::fprintf(stderr,"PUBLICATION_BACKLOG_FAILURE %s\n",error.what());return 1;
}
