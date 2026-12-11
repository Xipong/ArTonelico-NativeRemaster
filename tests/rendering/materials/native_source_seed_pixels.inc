// Observe the production capture, deferred World tape and physical reader.
// Copies are counted at the encoder boundary; pixels include both Z owners.
namespace pc_material_test {
void source_seed_receipt() {
    using namespace live;
    namespace visual=::at1::vulkan_scene;
    constexpr unsigned original=0xb1532f17u,revised=0xb179351du,poison=0xd4e291c3u;
    constexpr unsigned seed_z=17,revised_z=31,independent_raw=0xfedcba98u;
    constexpr float independent_float=.375019f;
    const bool receipts=[](const auto &receipt) {
        return requires {receipt.captured_seed;receipt.seed_revision;};
    }(LV.applied_raster);
    const auto measured=[](auto &&record) {
        BattleGpuWork work;
        struct Restore {
            BattleGpuWork *previous;
            ~Restore(){battle_gpu_work=previous;}
        } restore{std::exchange(battle_gpu_work,&work)};
        record();
        return work;
    };
    enum class Boundary {current,forced,handoff,bank,revision,independent,shared_depth};
    const auto run=[&](Boundary boundary,bool force=false) {
        initialize(PSMCT24);
        Layer first;
        first.x=4;first.y=4;first.w=20;first.h=16;first.z=80;first.color=0x8048a624u;
        Layer second=first;
        second.x=25;second.y=9;second.w=22;second.h=18;second.z=120;second.color=0x80952b71u;
        if(boundary==Boundary::independent) {
            first.zwrite=second.zwrite=false;
            first.compare=second.compare=1;
        }
        auto a=recipe(first,PSMCT24,0x9101),b=recipe(second,PSMCT24,0x9102);
        queue(a);queue(b);
        auto &bank=*SC.target().gen;
        bank.discard_deferred();bank.pending_visual.reset();bank.published_scene.reset();bank.motion.reset();
        bank.motion_clean_color={};bank.depth_owner->motion_clean_z={};bank.depth_owner->seed_depth_prefix={};
        // The seal publishes the same retained tape without changing its
        // captured pixels. The following physical read is in this encoder.
        auto &seal=push_op(LOp::SceneSeal,&bank);
        seal.picture=0x9103;seal.picture_layout=bank.admitted_layout;seal.source_live_bank=true;
        scene_prepare();
        auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,bank,original,seed_z);
        if(boundary==Boundary::independent) {
            const std::vector<unsigned> color(width*height,original),raw(width*height,independent_raw),
                depth(width*height,std::bit_cast<unsigned>(independent_float));
            surface_resampler.restore(g_device,encoder,{bank.color,bank.depth_owner->integer,bank.depth},
                width,height,color,raw,depth);
            auto &owner=*bank.depth_owner;
            owner.authority=DepthAuthority::paired;
            owner.exact_float_view=owner.z16_range=owner.z24_range=false;
            owner.reset_dirty_integer();
        }
        const auto capture=measured([&]{need(scene_encode(encoder,~0u),"publish seeded World tape");});
        const auto scene=bank.pending_visual;
        need(scene && scene->seed && scene->actions.size()==2 && bank.visual_dirty,
             "two logical World draws retain their physical prefix without painting it");
        const unsigned seed_planes=boundary==Boundary::independent ? 3u : 2u;
        need(capture.image_copies==seed_planes && capture.attachment_copy_bytes==std::uint64_t(seed_planes)*width*height*4,
             "capture copies exactly its canonical or independent seed planes");

        std::unique_ptr<Gen> other;
        std::unique_ptr<vulkan_test::Readback> intervening_depth;
        Gen *destination=&bank;
        if(boundary==Boundary::handoff) {
            submit(encoder);
            encoder=at1VkBeginEncoding(g_device);
        } else if(boundary==Boundary::bank) {
            other=make_gen(width,height,width,height);
            clear(encoder,*other,poison,0xeabdu);
            other->defer_visual(scene);destination=other.get();
        } else if(boundary==Boundary::revision) {
            // Reuse the same seed allocations through their actual content
            // generation API. The old physical tuple still holds original.
            other=make_gen(width,height,width,height);
            clear(encoder,*other,revised,revised_z);
            auto &seed=*scene->seed;
            need(seed.prepare(g_device,{width,height,1},{{},true}),"advance pooled seed content generation");
            copy_seed_attachments(encoder,{width,height,1},{{{other->color,seed.color},
                {nullptr,nullptr},{other->depth,seed.depth}}});
        } else if(boundary==Boundary::shared_depth) {
            // A different physical color bank can overwrite the shared Z
            // after consuming this source's older deferred World work.
            other=make_gen(width,height,width,height,false);
            other->depth_owner=bank.depth_owner;other->depth=bank.depth;
            auto &writer=push_op(LOp::Draw,other.get());
            writer.clear_depth=writer.surface_layout.depth=true;
            scene_prepare();
            need(scene_encode(encoder,~0u),"execute another bank's physical shared-depth clear");
            intervening_depth=std::make_unique<vulkan_test::Readback>(g_device,width*height*4);
            copy_to_buffer(encoder,bank.depth,intervening_depth->get(),{width,height,1},{0,width*4,height},
                At1VkTextureAspect_DepthOnly);
            // Select the still-retained recipe again. Its source seed no
            // longer occupies the physical attachment tuple.
            bank.defer_visual(scene);
        }
        if(force || boundary==Boundary::forced)LV.applied_raster={};
        const auto painted=measured([&]{
            queue_visual_read(*destination,true);
            need(scene_encode(encoder,~0u),"materialize seeded World at the physical reader");
        });
        const bool current=(boundary==Boundary::current || boundary==Boundary::independent) && !force && receipts;
        need(painted.image_copies==(current ? 0u : seed_planes),
             "only the current encoder, bank and seed generation can elide restoration");
        const auto physical=read_exact_planes(encoder,*destination);
        if(intervening_depth) {
            std::vector<unsigned> cleared(width*height);
            need(intervening_depth->read(cleared.size()*4,cleared.data(),last_submission) &&
                 std::ranges::all_of(cleared,[](unsigned value){return value==0;}),
                 "the intervening peer really replaced every shared D32 sample");
        }
        const unsigned margin=width*height-1;
        need(physical.color[margin]==(boundary==Boundary::revision ? revised : original),
             "physical seed reuse preserves the untouched background generation");
        if(boundary==Boundary::independent) {
            need(std::ranges::all_of(physical.exact,[=](unsigned value){return value==independent_raw;}) &&
                 std::ranges::all_of(physical.depth,[=](float value){return value==independent_float;}),
                 "in-place seed consumption preserves independent raw bits and fractional D32");
        } else {
            const auto background_z=boundary==Boundary::revision ? revised_z : seed_z;
            need(physical.exact[margin]==background_z && physical.depth[margin]==background_z*depth_unit &&
                 physical.exact[width*8+8]==80u && physical.exact[width*13+30]==120u,
                 "seed restoration and subsequent World writers retain exact depth");
        }
        if(boundary==Boundary::current || boundary==Boundary::independent) {
            auto output=make_gen(width,height,width,height);
            const auto target=visual::VisualTarget::retain({scene->layout_generation,width,height},output->id,
                output->color,output->depth,0xffffffu,scene->projection);
            encoder=at1VkBeginEncoding(g_device);
            clear(encoder,*output,poison,0xeabdu);
            const auto replay=measured([&]{
                need(scene->record_at(scene->source_time_ns,encoder,*target),"replay seeded World on an independent visual output");
            });
            need(replay.image_copies>=seed_planes,"independent visual output must restore the immutable seed");
            auto &depth=*visual_target_planes(*target)->depth_owner;
            depth.ensure_integer(encoder,width,height,output->depth);
            const auto visual_pixels=read(encoder,output->color,output->depth,width,height,depth.integer);
            scene->recording_submitted(*target);
            need(visual_pixels==physical,"source seed elision and independent visual restoration agree at every pixel");
        }
        std::printf("SOURCE_SEED_WORK boundary=%u force=%u receipts=%u capture_copies=%llu restore_copies=%llu restore_bytes=%llu\n",
            unsigned(boundary),unsigned(force),unsigned(receipts),static_cast<unsigned long long>(capture.image_copies),
            static_cast<unsigned long long>(painted.image_copies),static_cast<unsigned long long>(painted.attachment_copy_bytes));
        return physical;
    };
    const auto restored=run(Boundary::forced),in_place=run(Boundary::current);
    need(restored==in_place,"eliding the immediate source restore changes no RGBA/R32/D32 bit");
    need(run(Boundary::handoff)==restored,"encoder handoff restores the same authored source pixels");
    need(run(Boundary::bank)==restored,"another bank restores all independent output planes");
    need(run(Boundary::shared_depth)==restored,"a physical shared-depth writer revokes the prior seed tuple");
    run(Boundary::revision);
    need(run(Boundary::independent,true)==run(Boundary::independent),
         "independent raw and raster seeds match forced restoration exactly");

    // This physical Screen draw captures its clean prefix inside the same
    // operation and then changes RGB. Replaying its new retained tape must
    // restore that prefix or the fractional blend would be applied twice.
    initialize(PSMCT24);
    auto state=gpu::state(0,PSMCT24,width,height);
    state.prim|=64u;state.ctx[0].alpha=0x44u;state.ctx[0].test=0x30000u;
    state.ctx[0].zbuf=(std::uint64_t(PSMZ16S&15u)<<24)|(1ull<<32);
    constexpr unsigned tint=0x403f79d1u;
    auto vertices=gpu::make_sprite({0,0,width,height},tint);
    for(auto &vertex:vertices)vertex.a=64;
    gpu::queue_state(state,vertices,1);
    auto &physical_draw=LV.ops.back();
    need(physical_draw.kind==LOp::Draw && physical_draw.run_count==1 && !physical_draw.motion_clear,
         "fractional Screen writer enters the physical source path");
    auto &bank=*physical_draw.g;
    bank.discard_deferred();bank.pending_visual.reset();bank.published_scene.reset();bank.motion.reset();
    physical_draw.motion_marked=true;physical_draw.picture_layout=bank.admitted_layout;
    bank.motion_clean_color=bank.depth_owner->motion_clean_z={physical_draw.motion_epoch,physical_draw.picture_layout};
    bank.depth_owner->seed_depth_prefix={};
    scene_prepare();
    auto encoder=at1VkBeginEncoding(g_device);
    clear(encoder,bank,original,seed_z);
    need(scene_encode(encoder,~0u),"capture then execute the physical Screen writer");
    need(bank.motion && bank.motion->native && bank.motion->native->seed && bank.motion->native->actions.size()==1,
         "the physical writer retains its original seed and one authored blend");
    const auto scene=bank.motion->native;
    bank.defer_visual(scene);
    const auto replay=measured([&]{
        queue_visual_read(bank,true);
        need(scene_encode(encoder,~0u),"materialize after the capturing operation changed physical RGB");
    });
    need(replay.image_copies>=2,"a physical writer inside the capturing op revokes seed reuse");
    const auto pixels=read_exact_planes(encoder,bank);
    unsigned expected=original&0xff000000u;
    for(unsigned channel=0;channel<3;++channel) {
        const int before=(original>>(channel*8))&255u,source=(tint>>(channel*8))&255u;
        expected|=unsigned((((source-before)*64)>>7)+before)<<(channel*8);
    }
    need(std::ranges::all_of(pixels.color,[&](unsigned value){return value==expected;}) &&
         std::ranges::all_of(pixels.exact,[](unsigned value){return value==seed_z;}),
         "capture-before-write replay applies its fractional Screen blend exactly once");
    std::puts("PASS source seed receipts: current tuple, independent visual output, encoder/bank/generation changes and capture-before-write preserve every observed plane.");
}
} // namespace pc_material_test
