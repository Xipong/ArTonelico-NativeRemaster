// Standalone benchmark translation unit; the linked support objects must
// come from the same revision as AT1_BENCH_FIXTURE.
#define AT1_NATIVE_PC_ONLY
#define AT1_BENCH_VISIBILITY
#define main material_fixture_main
#include AT1_BENCH_FIXTURE
#undef main
#include <time.h>
#include <cinttypes>

namespace {
unsigned created_sets{},descriptor_entries{},sealed_pages{},buffer_refs{},set_refs{};
std::uint64_t sealed_bytes{};
}

extern "C" void __real_at1VkBufferAddRef(At1VkBuffer);
extern "C" void __wrap_at1VkBufferAddRef(At1VkBuffer buffer) {
    buffer_refs+=measure_world;
    __real_at1VkBufferAddRef(buffer);
}
extern "C" void __real_at1VkDescriptorSetAddRef(At1VkDescriptorSet);
extern "C" void __wrap_at1VkDescriptorSetAddRef(At1VkDescriptorSet set) {
    set_refs+=measure_world;
    __real_at1VkDescriptorSetAddRef(set);
}
extern "C" At1VkDescriptorSet __real_at1VkDeviceCreateDescriptorSet(At1VkDevice,const At1VkDescriptorSetDescriptor *);
extern "C" At1VkDescriptorSet __wrap_at1VkDeviceCreateDescriptorSet(At1VkDevice device,const At1VkDescriptorSetDescriptor *desc) {
    const auto set=__real_at1VkDeviceCreateDescriptorSet(device,desc);
    if(measure_world && set) {
        ++created_sets;
        descriptor_entries+=desc->entryCount;
    }
    return set;
}
extern "C" At1VkBool __real_at1VkEncoderSealUpload(At1VkEncoder,At1VkBuffer,std::uint64_t);
extern "C" At1VkBool __wrap_at1VkEncoderSealUpload(At1VkEncoder encoder,At1VkBuffer buffer,std::uint64_t bytes) {
    const auto sealed=__real_at1VkEncoderSealUpload(encoder,buffer,bytes);
    if(measure_world && sealed) {
        ++sealed_pages;
        sealed_bytes+=bytes;
    }
    return sealed;
}

namespace ps2::renderer::gpu::hw {
namespace {
#include "native_pc_batching_pixels.inc"
namespace pc_batching_test {
std::uint64_t thread_cpu_ns() {
    timespec stamp{};
    need(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&stamp)==0,"recording thread CPU clock");
    return std::uint64_t(stamp.tv_sec)*1'000'000'000u+std::uint64_t(stamp.tv_nsec);
}
int recording_benchmark(int argc,char **argv) {
    const unsigned samples=argc>1 ? unsigned(std::stoul(argv[1])) : 50;
    const unsigned warmup=argc>2 ? unsigned(std::stoul(argv[2])) : 16;
    const unsigned instances=argc>3 ? unsigned(std::stoul(argv[3])) : 1100;
    const unsigned texture_run=argc>5 ? unsigned(std::stoul(argv[5])) : 0;
    visibility_batches=argc>4 ? unsigned(std::stoul(argv[4])) : 0;
    need(visibility_batches<=64,"bounded isolated visibility repetitions");
    need(samples && samples<=1000 && warmup<=100 && instances && instances<=2200,"bounded recording benchmark inputs");
    need(gpu::init(Mode::primary) && g_pc_scene,"headless benchmark renderer initialization");
    initialize(PSMCT32);
    need(g_gpu.world_indirect && g_gpu.world_indirect_count,"counted indirect benchmark capabilities");
    auto base=shared_recipe(PSMCT32,0x8101,at1_tim2_transfer::kNativeSourceBit|0x50434d8101ull);
    const bool homogeneous=argc==7 && std::string_view(argv[6])=="homogeneous";
    need(argc<=6 || homogeneous,"unsupported World workload");
    // Alternate real texture bindings in runs; run=1 forces singleton
    // raster buckets, while zero keeps one resident atlas.
    auto alternate=texture_run ? shared_recipe(PSMCT32,0x8102,base.layer.image+1) : base;
    if (homogeneous) {
        // Scaling all four local coordinates preserves projected pixels and
        // depths while exercising the general homogeneous geometry path.
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*base.source.geometry);
        for(auto &vertex:std::span(mesh->vertices).first(mesh->count))
            for(auto &coordinate:vertex.local)coordinate*=2.f;
        base.source.geometry=alternate.source.geometry=std::move(mesh);
    }
    std::vector<Recipe> recipes;
    std::vector<Layer> expected;
    std::vector<std::shared_ptr<const WorldInstance>> left,right;
    for(unsigned i=0;i<instances;++i) {
        auto item=texture_run && ((i/texture_run)&1u) ? alternate : base;
        item.source.instance=0x10000+i;
        item.source.model[3]={i%37==0 ? 2000.f : float(4+(i%5)*8),
            float(4+((i/5)%3)*12),float((i%3)*8),1};
        expected.push_back(describe(item,i,2));
        left.push_back(queue(item));recipes.push_back(std::move(item));
    }
    oracle(read(encode(),SC.gen->color,SC.gen->depth),expected,PSMCT32,"benchmark original",3);
    for(auto &item:recipes) {
        item.source.frame=2;
        auto &camera=item.source.source.camera;
        camera.sample=2;camera.eye={-8,0,0,1};
        camera.view=scene_camera::view_from_pose(camera.axes,camera.eye,camera.bias_zoom);
        right.push_back(queue(item));
    }
    oracle(read(encode(),SC.gen->color,SC.gen->depth),expected,PSMCT32,"benchmark successor",3,8);
    auto staging=make_gen(width,height,width,height);
    LOp opening{};opening.picture_layout=0x504342;
    opening.motion_clear=std::array<std::uint8_t,4>{
        background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
    motion_begin_native(*staging,opening);
    auto &frame=*staging->motion->native;frame.picture=1;
    for(const auto &node:left)frame.actions.emplace_back(OwnedScene::World{node});
    auto next=frame;next.picture=2;next.actions.clear();
    for(const auto &node:right)next.actions.emplace_back(OwnedScene::World{node});
    // Author continuous input channels once. Timed samples use the same
    // persistent composition and normal record_at entry point as presentation.
    fixture_curve(frame,next);
    const auto output=::at1::vulkan_scene::VisualTarget::retain({0x504342,width,height},0x504342,
        staging->color,staging->depth,0xffffffu);
    need(bool(output),"benchmark retained target");
    const auto verify=[&] {
        for(unsigned quarter=1;quarter<=3;++quarter) {
            const auto encoder=at1VkBeginEncoding(g_device);
            need(frame.record_at(fixture_time({quarter,4}),encoder,*output),"benchmark oracle sample");
            oracle(read(encoder,output->color(),output->depth()),expected,PSMCT32,
                "benchmark independent sampled color and depth",3,float(quarter)*2);
        }
    };
    verify();
    const auto record=[&](unsigned index,bool timed) {
        const auto encoder=at1VkBeginEncoding(g_device);
        if(visibility_batches) {
            visibility_encoder=at1VkBeginEncoding(g_device);
            need(visibility_encoder,"allocate the isolated visibility encoder");
        }
        const unsigned quarter=1+index%3;
        const auto cpu_begin=thread_cpu_ns();
        const auto begin=std::chrono::steady_clock::now();
        const bool ok=frame.record_at(fixture_time({quarter,4}),encoder,*output);
        const auto end=std::chrono::steady_clock::now();
        const auto cpu_end=thread_cpu_ns();
        need(ok,"benchmark sample recording");
        // Measure the full CPU publication path as well as command recording:
        // native resource publication can live in Finish. GPU retirement stays
        // outside both timers, with one completed sample before the next one.
        const auto cpu_submit_begin=thread_cpu_ns();
        const auto submit_begin=std::chrono::steady_clock::now();
        submit(encoder);
        const auto submitted=std::chrono::steady_clock::now();
        const auto cpu_submitted=thread_cpu_ns();
        const auto record_us=std::chrono::duration<double,std::micro>(end-begin).count();
        const auto finish_submit_us=std::chrono::duration<double,std::micro>(submitted-submit_begin).count();
        const auto record_cpu_us=double(cpu_end-cpu_begin)/1000.;
        const auto finish_submit_cpu_us=double(cpu_submitted-cpu_submit_begin)/1000.;
        fence();
        const auto completed=std::chrono::steady_clock::now();
        // The source submission has published the exact inputs used here. All
        // descriptors, offsets and visible-scene resources were recorded while
        // live. Isolate that culling batch from the framebuffer and readbacks.
        if (visibility_encoder) {
            const auto visibility_begin=std::chrono::steady_clock::now();
            submit(std::exchange(visibility_encoder,nullptr));
            fence();
            if(timed)std::printf("BENCH_VISIBILITY index=%u batches=%u completed_us=%.3f\n",
                index,visibility_batches,std::chrono::duration<double,std::micro>(
                    std::chrono::steady_clock::now()-visibility_begin).count()/visibility_batches);
        }
        if(timed)std::printf("BENCH_RECORD index=%u quarter=%u record_us=%.3f finish_submit_us=%.3f record_cpu_us=%.3f finish_submit_cpu_us=%.3f completed_us=%.3f\n",
            index,quarter,record_us,finish_submit_us,record_cpu_us,finish_submit_cpu_us,std::chrono::duration<double,std::micro>(completed-begin).count());
    };
    for(unsigned i=0;i<warmup;++i)record(i,false);
    std::vector<IndirectCall> indirect;
    capture_indirect_calls=&indirect;
    world_raster_draws=world_passes=world_compute_dispatches=0;
    measure_world=true;
    record(1,false);
    measure_world=false;capture_indirect_calls=nullptr;
    need(!visibility_batches || world_compute_dispatches,"isolated visibility requires a recorded compute workload");
    std::printf("BENCH_COUNTS instances=%u buckets=%u passes=%u dispatches=%u draws=%u descriptor_sets=%u descriptor_entries=%u sealed_pages=%u sealed_bytes=%" PRIu64 " buffer_refs=%u set_refs=%u visibility_dependencies=%u\n",
        instances,unsigned(indirect.size()),world_passes,world_compute_dispatches,world_raster_draws,
        created_sets,descriptor_entries,sealed_pages,sealed_bytes,buffer_refs,set_refs,visibility_dependencies);
    for(unsigned i=0;i<samples;++i)record(i,true);
    verify();
    std::printf("BENCH_ACCEPT samples=%u warmup=%u original_oracles=2 sampled_oracles=6 dimensions=%ux%u\n",
        samples,warmup,width,height);
    return 0;
}
} // namespace pc_batching_test
} // namespace
} // namespace ps2::renderer::gpu::hw

int main(int argc,char **argv) try {
    // Keep teardown before process-exit destruction of Vulkan-layer globals.
    struct RendererLifetime {
        ~RendererLifetime() { ps2::renderer::gpu::shutdown(); }
    } renderer_lifetime;
    return ps2::renderer::gpu::hw::pc_batching_test::recording_benchmark(argc,argv);
} catch(const std::exception &error) {
    std::fprintf(stderr,"BENCH_FAILURE %s\n",error.what());
    return 1;
}
