// Keep the fixture identical across A/B builds. Compile and link each side
// against the production headers, support objects and Vulkan SDK for that side.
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
// CPU-only mode: recording-bench --sampling held|moving|live [objects [samples [warmup]]]
// The shared camera is a real publication channel. Build this same benchmark
// source against both revisions to compare their respective production samplers.
template<class Scene,class=void>
struct SamplingScratch {SceneWorldDraw pose;};
template<class Scene>
struct SamplingScratch<Scene,std::void_t<typename Scene::WorldPose>> {typename Scene::WorldPose pose;};

struct SamplingResult {
    const scene_source::Matrix &model;
    const scene_source::Camera &camera;
};
template<class Scene>
SamplingResult sample_for_benchmark(SamplingScratch<Scene> &scratch,const typename Scene::World &world,
                                    std::int64_t time) {
    if constexpr(requires{typename Scene::WorldPose;}) {
        const auto &sample=Scene::sample_world(scratch.pose,world,*world.object,time);
        if constexpr(requires {sample.pose;})return {sample.pose.model,sample.camera};
        else return {sample.object.model,*scratch.pose.view};
    } else {
        Scene::sample_world(scratch.pose,world,*world.object,time);
        return {scratch.pose.object.model,scratch.pose.object.source.camera};
    }
}

template<class Node>
void verify_sampling_viewport(Node node) {
    auto polygon=std::make_shared<scene_source::WorldGeometry>();
    polygon->count=4;polygon->topology=scene_source::WorldTopology::fan;
    node.source.object.geometry=polygon;
    node.mesh=std::make_shared<const WorldMesh>();
    node.source.setup[2]=640;node.source.setup[10]=639u<<16;
    Gen target;
    target.w=640;target.h=448;target.logical_w=640;target.logical_h=448;target.x_scale=.75f;
    using Sample=std::remove_cvref_t<decltype(OwnedScene::sample_world(
        std::declval<OwnedScene::WorldPose &>(),std::declval<const OwnedScene::World &>(),node,0))>;
    const auto source_uniform=[&] {
        if constexpr(requires(const Sample &sample){world_uniform(node.source,sample,target,*node.mesh);}) {
            const Sample sample(node.source.object,node.source.object,node.source.object.source.camera);
            return world_uniform(node.source,sample,target,*node.mesh);
        } else return world_uniform(node.source,target,*node.mesh);
    };
    const auto set_source_pose=[&] {
        if constexpr(requires{node.preparation(false);}) {
            auto &owner=node.preparation(false);
            owner.state=source_uniform();
            owner.pending_source_pose=false;
        } else node.state=source_uniform();
    };
    set_source_pose();
    const auto verify=[&](float extension) {
        std::optional<WorldDrawParameters> value;
        if constexpr(requires{sampled_world_uniform(value,node,node.source,target);})
            value=sampled_world_uniform(value,node,node.source,target);
        else {
            const Sample sample(node.source.object,node.source.object,node.source.object.source.camera);
            value=sampled_world_uniform(value,node,sample,target);
        }
        need(value->rect==std::array{float(target.logical_w),float(target.logical_h),float(target.h),target.x_scale} &&
             value->parameters[1]==float(target.w) && value->parameters[2]==extension,
             "sampled pose follows physical and logical viewport, scale and panorama");
    };
    verify(0);
    target.w+=32;verify(0);
    target.h+=32;verify(0);
    target.logical_h-=8;verify(0);
    target.x_scale=.625f;verify(0);
    target.logical_w-=64;verify(0);
    target.w=640;target.h=448;target.logical_w=640;target.logical_h=448;target.x_scale=.75f;
    node.source.object.panorama_edge=scene_source::PanoramaEdge::left;
    set_source_pose();
    target.widescreen=true;verify(float(scene_source::PanoramaEdge::left));
}

int sampling_benchmark(int argc,char **argv) {
    const std::string_view mode=argc>2 ? argv[2] : "held";
    const unsigned count=argc>3 ? std::stoul(argv[3]) : 1100;
    const unsigned samples=argc>4 ? std::stoul(argv[4]) : 200;
    const unsigned warmup=argc>5 ? std::stoul(argv[5]) : 50;
    need((mode=="held" || mode=="moving" || mode=="live") && count && count<=8192 &&
         samples && samples<=10000 && warmup<=1000,"--sampling held|moving|live [objects [samples [warmup]]]");
    constexpr scene_source::VisualTime begin{1,0},end{1,8};
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    scene_source::Camera left;
    left.identity=left.generation=left.sample=1;left.time=begin;left.eye={0,0,0,1};
    left.axes={identity[0],identity[1],identity[2]};left.bias_zoom={0,0,1,0};
    left.projection=identity;left.view=scene_camera::view_from_pose(left.axes,left.eye,left.bias_zoom);
    auto right=left;right.sample=2;right.time=end;right.eye[0]=8;
    right.view=scene_camera::view_from_pose(right.axes,right.eye,right.bias_zoom);
    need(scene_camera::compatible(left,right),"sampling benchmark needs continuous camera motion");
    visual_state::CameraOwner owner;
    owner.publish(left);
    const auto camera=owner.publish(right);
    auto geometry=std::make_shared<const scene_source::WorldGeometry>();
    std::vector<OwnedScene::World> worlds;
    worlds.reserve(count);
    std::vector<std::shared_ptr<scene_source::VisualWorldChannel>> live_channels;
    for(unsigned i=0;i<count;++i) {
        auto node=std::make_shared<WorldInstance>();
        auto &draw=node->source.object;
        draw.geometry=geometry;draw.instance=i+1;draw.model[3][0]=float(i%21);draw.source.camera=left;
        visual_state::ObjectOwner local;
        local.publish(draw,begin);
        auto successor=draw;
        if(mode=="moving")successor.model[3][0]+=8;
        const auto object=local.publish(successor,end);
        draw.visual=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
            end,object,{},camera,owner.updates()});
        if(mode=="live") {
            auto channel=std::make_shared<scene_source::VisualWorldChannel>();
            channel->publish(draw.visual);draw.visual_updates=channel;live_channels.push_back(std::move(channel));
        }
        worlds.emplace_back(std::move(node));
    }
    SamplingScratch<OwnedScene> scratch;
    const auto verify=[&](unsigned time) {
        std::size_t borrowed{};
        for(unsigned i=0;i<count;++i) {
            const auto sample=sample_for_benchmark<OwnedScene>(scratch,worlds[i],time);
            need(sample.model[3][0]==float(i%21+(mode=="moving" ? time : 0)) &&
                 sample.camera.eye[0]==float(time) && sample.camera.view[3][0]==-float(time),
                 "local translation and moving shared camera match the authored timeline");
            borrowed+=&sample.model==&worlds[i].object->source.object.model;
        }
        return borrowed;
    };
    for(unsigned time=0;time<=8;++time)verify(time);
    const auto borrowed=verify(4);
    verify_sampling_viewport(*worlds.front().object);
    double checksum{};
    const auto record=[&](unsigned index,bool timed) {
        const unsigned time=1+index%7;
        const auto start_cpu=thread_cpu_ns();
        const auto start=std::chrono::steady_clock::now();
        for(const auto &world:worlds) {
            const auto sample=sample_for_benchmark<OwnedScene>(scratch,world,time);
            checksum+=sample.model[3][0]+sample.camera.eye[0];
        }
        const auto stop=std::chrono::steady_clock::now();
        const auto stop_cpu=thread_cpu_ns();
        if(timed)std::printf("WORLD_SAMPLE index=%u wall_us=%.3f cpu_us=%.3f\n",index,
            std::chrono::duration<double,std::micro>(stop-start).count(),double(stop_cpu-start_cpu)/1000.);
    };
    for(unsigned i=0;i<warmup;++i)record(i,false);
    for(unsigned i=0;i<samples;++i)record(i,true);

    // A new camera value at the exact same game time invalidates the former
    // camera while an immutable mesh-local source remains safe to borrow.
    auto replacement=right;replacement.sample=3;replacement.eye[0]=11;
    replacement.view=scene_camera::view_from_pose(replacement.axes,replacement.eye,replacement.bias_zoom);
    owner.publish(replacement,true);
    for(const auto &world:worlds) {
        const auto sample=sample_for_benchmark<OwnedScene>(scratch,world,end.time_ns);
        need(sample.camera==replacement,"same-time shared camera replacement must be sampled");
    }
    for(std::size_t i=0;i<live_channels.size();++i) {
        auto changed=worlds[i].object->source.object;
        changed.model[3][0]+=16;
        visual_state::ObjectOwner local;
        const auto updated=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
            end,local.publish(changed,end,true),{},camera,owner.updates()});
        live_channels[i]->publish(updated);
        const auto sample=sample_for_benchmark<OwnedScene>(scratch,worlds[i],end.time_ns);
        need(sample.model==changed.model && sample.camera==replacement,"same-time live local replacement");
    }
    const auto sample_bytes=[](const auto &scratch) {
        if constexpr(requires {scratch.pose.sampled;})return sizeof(scratch.pose.sampled);
        else return sizeof(scratch.pose);
    }(scratch);
    std::printf("WORLD_SAMPLE_ACCEPT mode=%.*s objects=%u samples=%u warmup=%u borrowed=%zu copied=%zu"
                " scene_world_bytes=%zu sample_bytes=%zu checksum=%.0f\n",int(mode.size()),mode.data(),count,samples,warmup,
                borrowed,count-borrowed,sizeof(SceneWorldDraw),sample_bytes,checksum);
    return 0;
}

int recording_benchmark(int argc,char **argv) {
    if(argc>1 && std::string_view(argv[1])=="--sampling")return sampling_benchmark(argc,argv);
    const unsigned samples=argc>1 ? unsigned(std::stoul(argv[1])) : 50;
    const unsigned warmup=argc>2 ? unsigned(std::stoul(argv[2])) : 16;
    const unsigned instances=argc>3 ? unsigned(std::stoul(argv[3])) : 1100;
    const unsigned texture_run=argc>5 ? unsigned(std::stoul(argv[5])) : 0;
    visibility_batches=argc>4 ? unsigned(std::stoul(argv[4])) : 0;
    need(visibility_batches<=64,"bounded isolated visibility repetitions");
    need(samples && samples<=1000 && warmup<=100 && instances && instances<=2200,"bounded recording benchmark inputs");
    need(gpu::init(nullptr) && g_pc_scene,"headless benchmark renderer initialization");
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
    oracle(read(encode(),SC.target().gen->color,SC.target().gen->depth),expected,PSMCT32,"benchmark original",3);
    for(auto &item:recipes) {
        item.source.frame=2;
        auto &camera=item.source.source.camera;
        camera.sample=2;camera.eye={-8,0,0,1};
        camera.view=scene_camera::view_from_pose(camera.axes,camera.eye,camera.bias_zoom);
        right.push_back(queue(item));
    }
    oracle(read(encode(),SC.target().gen->color,SC.target().gen->depth),expected,PSMCT32,"benchmark successor",3,8);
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
