// Count actual animation evaluation, independently of optional diagnostics,
// and compare all three output planes with the material oracle.
namespace scene_sample_test {
using namespace live;
using namespace pc_material_test;

struct CountedAnimation final : scene_source::WorldAnimation {
    std::shared_ptr<unsigned> evaluations;
    bool moving{};
    CountedAnimation(std::shared_ptr<unsigned> counter,bool movement)
        :evaluations(std::move(counter)),moving(movement) {}
    bool sample(std::int64_t time,unsigned,scene_source::Matrix &world,scene_source::Matrix &normal) const override {
        ++*evaluations;
        world=normal=pc_material_test::identity;
        if(moving)world[3][0]=float(time)*4.f;
        return true;
    }
};

// One animated pose can feed distinct resident meshes in a single draw
// bucket. An older resource or a different animation must still select its own
// sample. The material oracle covers both sides of the resource boundary.
void rigid_part_pixels() {
    using Topology=scene_source::WorldTopology;
    const bool supported=g_gpu.world_indirect;
    for(bool indirect:{false,true}) {
        if(indirect && !supported)continue;
        initialize(PSMCT32,width,height,0x30u);
        g_gpu.world_indirect=indirect;
        auto evaluations=std::make_shared<unsigned>();
        const auto moving=std::make_shared<CountedAnimation>(evaluations,true);
        const auto still=std::make_shared<CountedAnimation>(evaluations,false);
        const auto program=fixture_model(6);
        OwnedScene scene;
        scene.device=g_device;scene.continuity=319;
        scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;scene.projection=1.f;
        scene.clear={std::uint8_t(background),std::uint8_t(background>>8),
            std::uint8_t(background>>16),std::uint8_t(background>>24)};
        std::array<Layer,6> layers;
        std::shared_ptr<const WorldInstance> old;
        for(unsigned i=0;i<layers.size();++i) {
            auto &layer=layers[i];
            layer.x=std::array{34.f,1.f,80.f,17.f,36.f,51.f}[i];
            layer.w=9;layer.h=21;layer.z=32+i;layer.color=0x80302010u+i*0x00070a12u;
            auto item=recipe(layer,PSMCT32,0xc340+i,0x30u);
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            if(i==1 || i==3) {
                mesh->topology=i==1 ? Topology::strip : Topology::fan;
                const auto lower=mesh->vertices[2],right=mesh->vertices[4];
                mesh->vertices[2]=i==1 ? lower : right;
                mesh->vertices[3]=i==1 ? right : lower;
                mesh->count=4;
                item.source.prim=item.state.prim=8u|unsigned(mesh->topology);
            }
            const auto c=layer.color;
            for(auto &v:mesh->vertices)v.extra={float(c&255),float(c>>8&255),float(c>>16&255),float(c>>24)};
            item.source.geometry=mesh;item.source.program=program;item.source.animation=i==5 ? still : moving;
            const auto node=queue(item);
            if(!i){old=node;continue;}
            auto &entry=std::get<OwnedScene::World>(scene.actions.emplace_back(OwnedScene::World{node}));
            if(i==4)entry.resources=std::make_shared<OwnedScene::PastResources>(OwnedScene::PastResources{{old,1}});
        }
        submit(encode(true,background,false));fence();
        const auto display=make_gen(width,height,width,height);
        const auto target=::at1::vulkan_scene::VisualTarget::retain({319,width,height},display->id,
            display->color,display->depth,0xffffffu);
        for(unsigned time:{0u,1u}) {
            OwnedScene::Execution execution(scene,time);
            const auto encoder=at1VkBeginEncoding(g_device);
            need(execution.record_at(encoder,*target),"record sampled rigid parts");
            const auto *paint=scene.paint_for(*target);
            need(paint && paint->planes && paint->planes->depth_owner,"retain rigid sample depth");
            auto &depth=*paint->planes->depth_owner;
            depth.ensure_integer(encoder,width,height,target->depth());
            const auto actual=read(encoder,target->color(),target->depth(),width,height,depth.integer);
            scene.recording_submitted(*target);
            auto expected=std::array{layers[1],layers[3],layers[time ? 4 : 0],layers[5]};
            if(time)for(unsigned i=0;i<3;++i)expected[i].x+=4;
            oracle(actual,expected,PSMCT32,"mixed strip, clipped mesh, fan and animated resource",0);
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
                need(actual.exact.at(y*width+x)==unsigned(reference_pixel(expected,PSMCT32,x+.5f,y+.5f).z),
                     "each rigid part retains its own raw depth");
            need(paint->worlds.entries.size()==5 && paint->worlds.locals.size()<=1,
                 "sample receipts share one moved pose and retain all five owners");
            need(execution.work().world_evaluations==(time ? 2u : 3u),
                 "only matching adjacent animated parts share a sampled transform");
        }
    }
    g_gpu.world_indirect=supported;
}

void execution_pixels() {
    rigid_part_pixels();
    namespace visual=at1::vulkan_scene;
    constexpr unsigned count=16;
    struct Case { const char *name;bool prefix,first,stable,fixed; };
    for(const auto scenario:std::array<Case,5>{{
            {"tail",false,false,false,false}, {"prefix",true,false,false,false},
            {"first",false,true,false,false}, {"stable",false,false,true,false},
            {"fixed",true,false,false,true}}}) {
        initialize(PSMCT32,width,height,0x30u);
        auto evaluations=std::make_shared<unsigned>();
        auto scene=std::make_shared<OwnedScene>();
        scene->device=g_device;scene->continuity=317;
        scene->width=scene->logical_w=width;scene->height=scene->logical_h=height;scene->projection=1.f;
        scene->clear={std::uint8_t(background),std::uint8_t(background>>8),
            std::uint8_t(background>>16),std::uint8_t(background>>24)};
        scene->fixed_lifetimes=scenario.fixed;
        std::vector<Layer> original,changed;
        for(unsigned i=0;i<count;++i) {
            Layer layer;layer.x=8;layer.y=6;layer.w=24;layer.h=20;layer.z=32;layer.compare=1;
            layer.color=0x80302010u+i;
            auto item=recipe(layer,PSMCT32,i+1,0x30u);
            const bool moving=!scenario.stable && (scenario.first || i+1==count);
            item.source.animation=std::make_shared<CountedAnimation>(evaluations,moving);
            item.source.source.kind=scenario.prefix ? scene_source::qmap_quad : scene_source::actor_strip;
            scene->actions.emplace_back(OwnedScene::World{queue(item)});
            original.push_back(layer);
            if(moving)layer.x+=4;
            changed.push_back(layer);
        }
        hw::scene_prepare();
        const auto source_encoder=at1VkBeginEncoding(g_device);
        need(hw::scene_encode(source_encoder,~0u),"admit sampled execution resources");
        submit(source_encoder);fence();

        std::shared_ptr<Gen> source=make_gen(width,height,width,height);
        auto target=visual::VisualTarget::retain({317,width,height},source->id,source->color,source->depth,0xffffffu);
        auto binding=At1VkDescriptorSetLayoutEntry{};
        binding.visibility=At1VkShaderStage_Fragment;binding.type=At1VkDescriptor_SampledImage;
        auto descriptor=At1VkDescriptorSetLayoutDescriptor{};
        descriptor.entryCount=1;descriptor.entries=&binding;
        const auto layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&descriptor);
        need(layout,"create sampled execution descriptor layout");
        const auto group=[&](At1VkTexture texture) {
            auto entry=At1VkDescriptorSetEntry{};entry.textureView=texture;
            auto desc=At1VkDescriptorSetDescriptor{};
            desc.layout=layout;desc.entryCount=1;desc.entries=&entry;
            return at1VkDeviceCreateDescriptorSet(g_device,&desc);
        };
        const auto pixels=[&](At1VkEncoder encoder,const visual::VisualTarget &paint) {
            const auto *receipt=scene->paint_for(paint);
            auto *planes=receipt ? receipt->planes.get() : nullptr;
            need(planes && planes->depth_owner,"sampled output retains exact depth");
            planes->depth_owner->ensure_integer(encoder,width,height,paint.depth());
            return read(encoder,paint.color(),paint.depth(),width,height,planes->depth_owner->integer);
        };
        const auto verify=[&](const Pixels &actual,std::span<const Layer> expected) {
            oracle(actual,expected,PSMCT32,"sample execution pixel oracle",0);
            need(actual.exact.size()==width*height,"sample execution read raw depth");
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
                need(actual.exact[y*width+x]==unsigned(reference_pixel(expected,PSMCT32,x+.5f,y+.5f).z),
                     "sample execution raw depth equals the independent oracle");
        };
        const auto witness=[&](const auto &image,unsigned calls,unsigned sample,double wall_us) {
            const auto &work=image.sampling;
            need(work.world_evaluations==count && calls==count,"one World evaluation per output decision");
            if(scenario.first)need(work.retained_worlds==1,"first mismatch retains no unprobed raster suffix");
            std::printf("SCENE_SAMPLE case=%s sample=%u calls=%u requests=%llu evaluations=%llu models=%llu retained=%llu wall_us=%.3f reused=%u\n",
                scenario.name,sample,calls,static_cast<unsigned long long>(work.world_requests),
                static_cast<unsigned long long>(work.world_evaluations),static_cast<unsigned long long>(work.model_evaluations),
                static_cast<unsigned long long>(work.retained_worlds),wall_us,unsigned(image.reused));
        };
        {
            VisualSceneOutput output(g_device,2);
            std::uint64_t paint_serial{};
            for(unsigned iteration=0;iteration<8;++iteration) {
                // Three independent old images have equal pixels. The two
                // output slots are both candidates even though their fences
                // really completed during readback.
                output.publish({},VisualPublication{.target=target,.scene=scene});
                VisualSceneOutput::Slot *first{},*second{};
                for(unsigned i=0;i<2;++i) {
                    const auto completed=i ? first->submitted.index-1 : at1VkDeviceGetCompletedSubmissionIndex(g_device);
                    const auto reservation=output.reserve({23,completed},group);
                    need(reservation && reservation->target,"reserve separate sampled output");
                    auto *slot=reservation->target;
                    if(!i)first=slot;else second=slot;
                    if(i)need(slot!=first,"seed two independent output slots");
                    const auto encoder=at1VkBeginEncoding(g_device);
                    const auto image=output.sample(*reservation,{23,completed},0,false,encoder,++paint_serial);
                    verify(pixels(encoder,*slot->target),original);
                    output.submitted(image.recording,{23,last_submission});
                }
                need(first && second,"both old output candidates are retained");
                const auto encoder=at1VkBeginEncoding(g_device);
                need(scene->record_at(0,encoder,*target),"paint old physical sample");
                verify(pixels(encoder,*target),original);scene->recording_submitted(*target);
                output.publish({source->color,source,source->id,1,true},VisualPublication{
                    .target=target,.scene=scene,.fixed_sample_ns=scenario.fixed ? std::optional<std::int64_t>{1} : std::nullopt,
                    .source_recording=target});
                reset_physical_prefix();
                *evaluations=0;
                const auto begin=std::chrono::steady_clock::now();
                const auto reservation=output.reserve({23,last_submission},group,scenario.fixed);
                need(reservation && reservation->target,"failed reuse reserves writable output");
                const auto image_encoder=at1VkBeginEncoding(g_device);
                visual_state::SceneSampleScope observing;
                const auto image=output.sample(*reservation,{23,last_submission},1,true,image_encoder,++paint_serial);
                const auto wall_us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
                const auto calls=*evaluations;
                need(image.reused==scenario.stable,"only the held output reuses old pixels");
                const auto &paint=image.source_pixels ? *target : *image.recording.slot->target;
                verify(pixels(image_encoder,paint),changed);
                output.submitted(image.recording,{23,last_submission});
                if(iteration>=2)witness(image,calls,iteration-2,wall_us);
                // Reopen the same real slots for the next pair of seeds.
                output.reset();
            }
        }
        at1VkDescriptorSetLayoutRelease(layout);
        reset_physical_prefix();
    }
    std::puts("PASS sampled execution: source and two output probes, moving first/last controls, prefix, fixed preflight, exact RGBA8/R32/D32.");
}
} // namespace scene_sample_test
