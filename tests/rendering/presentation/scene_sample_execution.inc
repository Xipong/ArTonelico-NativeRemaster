// The same production workload builds against the preceding public API.
// Count actual animation evaluation, independently of optional diagnostics,
// and compare all three output planes with the material oracle.
namespace scene_sample_test {
using namespace live;
using namespace pc_material_test;

template<class Paint,class Work>
Gen *target_planes(const at1::vulkan_scene::VisualTarget &target,Work &work) {
    if constexpr(requires(Paint &paint){paint.planes;}) {
        const auto *paint=dynamic_cast<const Paint *>(target.recording.get());
        return paint ? paint->planes.get() : nullptr;
    } else return work.replay_scratch.planes.get();
}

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

void execution_pixels() {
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
        auto binding=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        binding.visibility=At1VkShaderStage_Fragment;binding.type=At1VkDescriptor_SampledImage;
        auto descriptor=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
        descriptor.entryCount=1;descriptor.entries=&binding;
        const auto layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&descriptor);
        need(layout,"create sampled execution descriptor layout");
        const auto group=[&](At1VkTexture texture) {
            auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.textureView=texture;
            auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            desc.layout=layout;desc.entryCount=1;desc.entries=&entry;
            return at1VkDeviceCreateDescriptorSet(g_device,&desc);
        };
        const auto pixels=[&](At1VkEncoder encoder,const visual::VisualTarget &paint) {
            auto *planes=target_planes<OwnedScene::TargetPaint>(paint,LV);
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
            std::uint64_t requests=0,computed=0,models=0,retained=0;
            if constexpr(requires{image.sampling.world_evaluations;}) {
                requests=image.sampling.world_requests;computed=image.sampling.world_evaluations;
                models=image.sampling.model_evaluations;retained=image.sampling.retained_worlds;
                need(computed==count && calls==count,"one World evaluation per output decision");
                if(scenario.first)need(retained==1,"first mismatch retains no unprobed raster suffix");
            }
            std::printf("SCENE_SAMPLE case=%s sample=%u calls=%u requests=%llu evaluations=%llu models=%llu retained=%llu wall_us=%.3f reused=%u\n",
                scenario.name,sample,calls,static_cast<unsigned long long>(requests),
                static_cast<unsigned long long>(computed),static_cast<unsigned long long>(models),
                static_cast<unsigned long long>(retained),wall_us,unsigned(image.reused));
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
