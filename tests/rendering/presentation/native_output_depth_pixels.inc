// The same workload can be compiled with the shared-depth baseline. Only the
// fixture's depth lookup is conditional; all recording and pixels are production.
namespace pc_material_test {
// Match the ordered plane requests of scene_export_depth, leaving raw
// materialization to the exact reader so it can be measured separately.
void materialize_color_and_depth(At1VkEncoder encoder,Gen &bank) {
    materialize_shared_depth(encoder,*bank.depth_owner);
    materialize_visual_surface(encoder,bank,true);
}

namespace output_depth_test {
using Target=::at1::vulkan_scene::VisualTarget;

template<class Paint,class Work>
Gen *planes(const Target &target,Work &work) {
    if constexpr(requires(Paint &paint){paint.planes;}) {
        const auto *paint=dynamic_cast<const Paint *>(target.recording.get());
        return paint ? paint->planes.get() : nullptr;
    } else return work.replay_scratch.planes.get();
}

template<class Paint>
std::weak_ptr<Gen> lease(const Target &target) {
    if constexpr(requires(Paint &paint){paint.planes;}) {
        const auto *paint=dynamic_cast<const Paint *>(target.recording.get());
        return paint ? paint->planes : std::shared_ptr<Gen>{};
    } else return {};
}

template<class Paint>
constexpr bool independent=requires(Paint &paint){paint.planes;};

struct Measure {
    BattleGpuWork work;
    BattleGpuWork *previous=std::exchange(battle_gpu_work,&work);
    ~Measure(){battle_gpu_work=previous;}
};

Target::Lease target(unsigned w,unsigned h,std::uint64_t layout=1) {
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={w,h,1};desc.format=At1VkTextureFormat_RGBA8Unorm;
    desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TextureBinding|
        At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst|At1VkTextureUsage_StorageBinding;
    if(at1VkDeviceHasFeature(g_device,At1VkFeatureName_OrderedColorAttachmentRead))
        desc.usage|=At1VkTextureUsage_InputAttachment;
    using Texture=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
    Texture color(at1VkDeviceCreateTexture(g_device,&desc),at1VkTextureRelease);
    desc.format=At1VkTextureFormat_Depth32Float;
    desc.usage=At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_TextureBinding|
        At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst;
    Texture depth(at1VkDeviceCreateTexture(g_device,&desc),at1VkTextureRelease);
    need(color && depth,"allocate exclusive output color and D32");
    static std::uint64_t next=0x7d0000;
    return Target::retain({layout,w,h},++next,color.get(),depth.get(),0xffffffu);
}

std::shared_ptr<HeldCanvasInk> ink(unsigned w,unsigned h,unsigned color) {
    auto value=std::make_shared<HeldCanvasInk>();
    value->preserve_alpha=true;value->content_key=color;
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={w,h,1};desc.format=At1VkTextureFormat_RGBA8Unorm;
    desc.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
    value->texture=at1VkDeviceCreateTexture(g_device,&desc);
    need(value->texture,"allocate output ownership ink");
    std::vector<unsigned> pixels(std::size_t(w)*h,color);
    auto to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;to.texture=value->texture;
    auto rows=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;rows.bytesPerRow=w*4;rows.rowsPerImage=h;
    at1VkUploadTexture(g_device,&to,pixels.data(),pixels.size()*4,&rows,&desc.size);
    return value;
}

void raster(OwnedScene &scene,unsigned x,unsigned y,unsigned w,unsigned h,unsigned rgb,unsigned z) {
    OwnedScene::RasterSetup setup{};
    setup[0]=512u|2048u;setup[3]=PSMCT24;setup[6]=PSMZ16S;
    setup[23]=0xffffu;setup[48]=z;setup[7]=1u<<8;
    OwnedScene::Draw draw{};
    draw.run.look.zwrite=true;draw.run.look.mask=7;draw.run.shapes=1;draw.run.vertices=6;
    draw.run.scissor[2]=scene.width;draw.run.scissor[3]=scene.height;
    const auto vertex=[&](unsigned vx,unsigned vy) {
        return Vtx{float(vx),float(vy),z*depth_unit,float(rgb&255u),float(rgb>>8&255u),
            float(rgb>>16&255u),128,0,0,1,0,0};
    };
    const auto a=vertex(x,y),b=vertex(x+w,y),c=vertex(x,y+h),d=vertex(x+w,y+h);
    const std::array vertices{a,b,c,b,d,c};
    scene.hold_draw(draw,setup.data(),vertices);
}

std::shared_ptr<OwnedScene> scene(unsigned w,unsigned h) {
    auto value=std::make_shared<OwnedScene>();
    value->device=g_device;value->width=value->logical_w=w;value->height=value->logical_h=h;
    value->projection=1.f;value->continuity=1;value->layout_generation=1;value->source_time_ns=1;
    value->clear={21,39,57,93};
    return value;
}

Pixels paint(OwnedScene &scene,const Target &target,const OwnedScene *prior=nullptr,BattleGpuWork *work=nullptr) {
    const auto encoder=at1VkBeginEncoding(g_device);
    {
        Measure measured;
        need(prior ? scene.record_over(*prior,1,encoder,target) : scene.record_at(1,encoder,target),
             "record output ownership workload");
        if(work)*work=measured.work;
    }
    auto *surface=planes<OwnedScene::TargetPaint>(target,LV);
    need(surface && surface->depth_owner,"recorded output owns an exact Z representation");
    auto &depth=*surface->depth_owner;
    const auto [generation,w,h]=target.layout();
    depth.ensure_integer(encoder,w,h,target.depth());
    auto pixels=read(encoder,target.color(),target.depth(),w,h,depth.integer);
    scene.recording_submitted(target);
    return pixels;
}

void digest(const char *name,const Pixels &pixels) {
    std::printf("OUTPUT_DEPTH_PIXELS case=%s rgba=%016llx raw=%016llx float=%016llx\n",name,
        static_cast<unsigned long long>(XXH3_64bits(pixels.color.data(),pixels.color.size()*4)),
        static_cast<unsigned long long>(XXH3_64bits(pixels.exact.data(),pixels.exact.size()*4)),
        static_cast<unsigned long long>(XXH3_64bits(pixels.depth.data(),pixels.depth.size()*4)));
}
} // namespace output_depth_test

void output_depth_ownership_pixels() {
    namespace test=output_depth_test;
    constexpr unsigned w=640,h=360;
    constexpr bool independent=test::independent<OwnedScene::TargetPaint>;
    initialize(PSMCT24,w,h);
    auto first=test::target(w,h),neighbor=test::target(w,h),reference=test::target(w,h);
    need(!first->recording && !neighbor->recording && !reference->recording,
         "reserving output images must not allocate scene depth or evidence");
    auto old=test::scene(w,h),current=test::scene(w,h),poison=test::scene(w,h);
    const auto overlay=test::ink(w,h,0x60311320);
    test::raster(*old,19,13,16,12,0x0013a751u,101);
    test::raster(*current,23,17,16,12,0x0071b431u,149);
    test::raster(*poison,0,0,w,h,0x00c21742u,631);
    for(auto scene:{old,current})scene->actions.emplace_back(OwnedScene::Canvas{overlay,{0,0,w,h},
        {at1::native_ui::VisualProducer::dialogue,1,0}});
    const auto allocated_before=fixture_integer_allocations,bytes_before=fixture_integer_bytes;
    const auto original=test::paint(*old,*first);
    const auto first_allocations=fixture_integer_allocations-allocated_before;
    const auto first_depth=test::lease<OwnedScene::TargetPaint>(*first);
    const auto noise=test::paint(*poison,*neighbor);
    const auto neighbor_depth=test::lease<OwnedScene::TargetPaint>(*neighbor);
    const auto second_allocations=fixture_integer_allocations-allocated_before-first_allocations;
    need(first_allocations==1 && second_allocations==(independent ? 1u : 0u),
         "only first execution allocates each output integer plane");
    std::printf("OUTPUT_DEPTH_MEMORY independent=%u first_allocations=%llu second_allocations=%llu nominal_bytes=%llu\n",
        unsigned(independent),static_cast<unsigned long long>(first_allocations),
        static_cast<unsigned long long>(second_allocations),static_cast<unsigned long long>(fixture_integer_bytes-bytes_before));
    need(original.exact!=noise.exact,"neighbor actually overwrites the baseline's shared exact plane");
    if(independent)need(first_depth.lock()!=neighbor_depth.lock(),"each recorded output has one exclusive raw-depth owner");
    BattleGpuWork repaired_work,full_work;
    const auto repaired=test::paint(*current,*first,old.get(),&repaired_work);
    const auto complete=test::paint(*current,*reference,nullptr,&full_work);
    need(repaired==complete && repaired!=original,"interleaved repair matches an independent complete three-plane paint");
    need(original.exact[14*w+20]==101 && repaired.exact[14*w+20]==0 && repaired.exact[18*w+24]==149,
         "damage must restore old Z and write the new object depth");
    if(independent)need(repaired_work.workgroups<full_work.workgroups &&
        current->changed_bounds(*first).has_value(),"neighbor output must not force a full-screen Canvas replay");
    std::printf("OUTPUT_DEPTH_WORK case=interleaved independent=%u full_workgroups=%llu repaired_workgroups=%llu extra_raw_bytes=%llu\n",
        unsigned(independent),static_cast<unsigned long long>(full_work.workgroups),
        static_cast<unsigned long long>(repaired_work.workgroups),
        static_cast<unsigned long long>(independent ? std::uint64_t(w)*h*4 : 0));
    test::digest("interleaved",repaired);

    // Dropping a command buffer invalidates only its own output evidence.
    // The CPU depth authority may have advanced, so the next paint must rebuild.
    {
        const auto encoder=at1VkBeginEncoding(g_device);
        need(old->record_over(*current,1,encoder,*first),"record then abandon one output");
        at1VkEncoderRelease(encoder);
        need(!old->reusable_recording(*first) && !current->reuse_recording(*current,*first,1),
             "unsubmitted output must expose no previous or replacement paint proof");
        need(poison->reuse_recording(*poison,*neighbor,1).has_value(),
             "abandoned output must preserve the neighbor's submitted image");
        need(test::paint(*old,*first)==original,"full recovery after abandonment restores every plane");
    }
    // A precondition failure records no commands and must leave the preceding
    // submitted output intact. A new layout owns fresh depth on first paint.
    {
        auto invalid=*old;invalid.layout_generation=2;
        const auto encoder=at1VkBeginEncoding(g_device);
        bool failed=false;
        try { invalid.record_at(1,encoder,*first); } catch(const std::runtime_error &) {failed=true;}
        at1VkEncoderRelease(encoder);
        need(failed && old->reuse_recording(*old,*first,1).has_value(),
             "rejected layout must preserve the already submitted output");
        auto resized=test::target(w/2,h/2,2);
        auto new_scene=test::scene(w/2,h/2);new_scene->layout_generation=2;new_scene->continuity=2;
        test::raster(*new_scene,0,0,w/2,h/2,0x00215739u,91);
        need(!resized->recording,"new chart does not allocate integer depth before recording");
        const auto resized_pixels=test::paint(*new_scene,*resized);
        need(std::ranges::all_of(resized_pixels.exact,[](unsigned z){return z==91;}),"resized epoch has its own exact-depth contents");
        need(test::paint(*old,*first)==original,"recording another extent leaves the old output's pixels intact");
        const auto retired=test::lease<OwnedScene::TargetPaint>(*resized);
        resized.reset();
        if(independent)need(retired.expired(),"retired output releases its exact-depth owner");
    }

    // A late physical consumer follows another visual sample. Preserve an
    // independent high-bit R32 and fractional D32; conversion cannot recreate it.
    {
        constexpr unsigned raw=0xfedcba98u,color=0x7d624321u;
        constexpr float floating=.375019f;
        auto source=test::scene(w,h);
        source->seed=std::make_shared<OwnedScene::Seed>();
        auto &seed=*source->seed;
        need(seed.prepare(g_device,{w,h,1},{{},false}),"allocate independent source seed planes");
        seed.content_key=0x7d123456;seed.authority=DepthAuthority::paired;
        auto seed_bank=make_gen(w,h,w,h);
        const std::vector<unsigned> rgba(w*h,color),exact(w*h,raw),depth(w*h,std::bit_cast<unsigned>(floating));
        const auto encoder=at1VkBeginEncoding(g_device);
        surface_resampler.restore(g_device,encoder,{seed_bank->color,seed_bank->depth_owner->integer,seed_bank->depth},w,h,rgba,exact,depth);
        copy_seed_attachments(encoder,{w,h,1},{{{seed_bank->color,seed.color},
            {seed_bank->depth_owner->integer,seed.exact},{seed_bank->depth,seed.depth}}});
        submit(encoder);
        const auto caption=test::ink(13,9,0x8035a971u);
        source->actions.emplace_back(OwnedScene::Canvas{caption,{17,11,13,9},
            {at1::native_ui::VisualProducer::dialogue,2,0}});
        const auto visual=test::paint(*source,*first);
        need(std::ranges::all_of(visual.exact,[](unsigned z){return z==raw;}) &&
             std::ranges::all_of(visual.depth,[=](float z){return std::bit_cast<unsigned>(z)==std::bit_cast<unsigned>(floating);}),
             "visual seed retains independent raw and fractional depth bits");
        test::paint(*poison,*neighbor);
        auto destination=make_gen(w,h,w,h);
        destination->defer_visual(source);
        auto physical=at1VkBeginEncoding(g_device);
        BattleGpuWork work;
        {
            test::Measure measured;
            materialize_color_and_depth(physical,*destination);
            work=measured.work;
        }
        const auto observed=read_exact_planes(physical,*destination,w,h);
        need(observed==visual && !destination->visual_dirty,"late physical reader sees the exact submitted output");
        if(independent)need(!work.direct_draws && !work.dispatches && work.image_copies==3,
            "physical reader imports the submitted three planes without replaying Canvas or geometry");
        std::printf("OUTPUT_DEPTH_WORK case=late-source independent=%u draws=%llu dispatches=%llu workgroups=%llu copies=%llu bytes=%llu\n",
            unsigned(independent),static_cast<unsigned long long>(work.direct_draws),
            static_cast<unsigned long long>(work.dispatches),static_cast<unsigned long long>(work.workgroups),
            static_cast<unsigned long long>(work.image_copies),static_cast<unsigned long long>(work.attachment_copy_bytes));
        test::digest("late-source",observed);
    }
    if(independent) {
        auto failed_target=test::target(w,h);
        const auto attempts=rejected_fixture_integer_allocations;
        const auto allocations=fixture_integer_allocations;
        reject_fixture_integer_allocation=true;
        const auto encoder=at1VkBeginEncoding(g_device);
        bool failed=false;
        try { current->record_at(1,encoder,*failed_target); } catch(const std::runtime_error &) {failed=true;}
        at1VkEncoderRelease(encoder);
        const auto *failed_planes=test::planes<OwnedScene::TargetPaint>(*failed_target,LV);
        need(failed && !reject_fixture_integer_allocation && rejected_fixture_integer_allocations==attempts+1 &&
             fixture_integer_allocations==allocations && !current->reusable_recording(*failed_target) &&
             (!failed_planes || !failed_planes->depth_owner->integer),
             "failed exact-depth allocation publishes neither storage nor paint evidence");
        need(test::paint(*current,*failed_target)==complete,"allocation failure can retry with a complete accurate paint");
    }
    const auto retired=test::lease<OwnedScene::TargetPaint>(*first);
    first->recording.reset();
    if(independent)need(retired.expired() && !old->reusable_recording(*first),
        "resetting output evidence releases depth and cannot resurrect a previous source paint");
    need(test::paint(*old,*first)==original,"record after reset establishes a new complete output");
    std::puts("PASS output-owned exact depth: interleaving, source read, cancellation, layout, resize and retirement.");
}
} // namespace pc_material_test
