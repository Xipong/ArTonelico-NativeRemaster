// A source color and the latest shared depth have independent consumers.
// This workload also builds against the preceding ordered-bank renderer;
// work mode reports its real Vulkan commands without assuming an algorithm.
namespace pc_material_test {
namespace source_depth_test {
namespace output {
using Target=::at1::vulkan_scene::VisualTarget;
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
    auto *surface=LV.replay_scratch.planes.get();
    need(surface && surface->depth_owner,"recorded output owns an exact Z representation");
    auto &depth=*surface->depth_owner;
    const auto [generation,w,h]=target.layout();
    depth.ensure_integer(encoder,w,h,target.depth());
    auto pixels=read(encoder,target.color(),target.depth(),w,h,depth.integer);
    scene.recording_submitted(target);
    return pixels;
}

} // namespace output

constexpr unsigned count=8,w=64,h=32,pixels=w*h;
constexpr unsigned poison=0xa7654321u;

std::shared_ptr<OwnedScene> recipe(unsigned index,unsigned width=w,unsigned height=h) {
    auto scene=output::scene(width,height);
    output::raster(*scene,3,2,width-6,height-4,0x00204060u+index*0x00110307u,101+index);
    return scene;
}
unsigned rgba(unsigned index,unsigned x,unsigned y,unsigned width=w,unsigned height=h) {
    const bool inside=x>=3 && y>=2 && x<width-3 && y<height-2;
    return inside ? 0x5d204060u+index*0x00110307u : 0x5d392715u;
}
unsigned raw(unsigned index,unsigned x,unsigned y,unsigned width=w,unsigned height=h) {
    return x>=3 && y>=2 && x<width-3 && y<height-2 ? 101+index : 0;
}
void report(const char *name,const BattleGpuWork &work) {
    std::printf("SOURCE_DEPTH_WORK case=%s passes=%llu draws=%llu dispatches=%llu copies=%llu copy_bytes=%llu\n",
        name,static_cast<unsigned long long>(work.passes),static_cast<unsigned long long>(work.direct_draws),
        static_cast<unsigned long long>(work.dispatches),static_cast<unsigned long long>(work.image_copies),
        static_cast<unsigned long long>(work.attachment_copy_bytes));
}

void latest_color(bool strict) {
    initialize(PSMCT24,w,h,PSMZ16S);
    const auto source=recipe(0),unrelated=recipe(1);
    const auto shown=output::target(w,h),other=output::target(w,h);
    const auto expected=output::paint(*source,*shown);
    (void)output::paint(*unrelated,*other);
    need(source->reuse_recording(*source,*shown,source->source_time_ns).has_value(),
         "an unrelated output preserves the exact submitted source color");
    auto bank=make_gen(w,h,w,h);
    bank->x_scale=source->projection;
    auto encoder=at1VkBeginEncoding(g_device);
    clear(encoder,*bank,poison);submit(encoder);fence();
    bank->defer_visual(source);
    encoder=at1VkBeginEncoding(g_device);
    BattleGpuWork work;
    {
        output::Measure measure;
        // This is only a color consumer. Reading the physical planes below
        // observes what the recorder touched; it does not demand logical Z.
        materialize_visual_surface(encoder,*bank,true);
        work=measure.work;
    }
    const auto actual=read_exact_planes(encoder,*bank,w,h);
    need(actual.color==expected.color,"latest source color must match its submitted visual image");
    const bool untouched=std::ranges::all_of(actual.exact,[](auto value){return value==0;}) &&
        std::ranges::all_of(actual.depth,[](auto value){return value==0.f;});
    report("latest-color-after-unrelated-output",work);
    std::printf("LATEST_COLOR_CONSUMERS color=1 depth=0 retained_depth_clear=%u\n",unsigned(untouched));
    if(strict)need(!work.direct_draws && untouched,
        "a matching color-only reader consumed the latest scene's unrequested depth");
}

void demand(bool strict) {
    initialize(PSMCT24,w,h,PSMZ16S);
    std::array<std::unique_ptr<Gen>,count> banks;
    std::array<std::shared_ptr<OwnedScene>,count> scenes;
    banks[0]=make_gen(w,h,w,h);
    for(unsigned i=1;i<count;++i) {
        banks[i]=make_gen(w,h,w,h,false);
        banks[i]->depth_owner=banks[0]->depth_owner;banks[i]->depth=banks[0]->depth;
    }
    auto encoder=at1VkBeginEncoding(g_device);
    for(unsigned i=0;i<count;++i) {
        clear(encoder,*banks[i],poison);
        scenes[i]=recipe(i);
        banks[i]->defer_visual(scenes[i]);
    }
    BattleGpuWork last;
    {
        output::Measure measure;
        materialize_shared_depth(encoder,*banks[0]->depth_owner);
        last=measure.work;
    }
    const vulkan_test::Readback buffer(g_device,(count+2)*pixels*4);
    const auto observe=[&](unsigned slot,At1VkTexture texture,bool depth=false) {
        copy_to_buffer(encoder,texture,buffer.get(),{w,h,1},{slot*pixels*4,w*4,h},
            depth ? At1VkTextureAspect_DepthOnly : At1VkTextureAspect_Undefined);
    };
    for(unsigned i=0;i<count;++i) observe(i,banks[i]->color);
    banks[0]->depth_owner->ensure_integer(encoder,w,h,banks[0]->depth);
    observe(count,banks[0]->depth_owner->integer);observe(count+1,banks[0]->depth,true);
    submit(encoder);
    std::array<std::array<unsigned,pixels>,count+2> result{};
    need(buffer.read(sizeof result,result.data(),last_submission),"read independent source colors and latest shared depth");
    unsigned untouched=0;
    for(unsigned i=0;i<count;++i) {
        const bool still_poison=std::ranges::all_of(result[i],[](unsigned value){return value==poison;});
        if(i+1<count && still_poison)++untouched;
        if(strict && i+1<count)need(still_poison,"unconsumed source color performed physical raster work");
        if(!still_poison || i+1==count)
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)
                need(result[i][y*w+x]==rgba(i,x,y),"source color differs from its authored rectangle and clear");
    }
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        const auto z=raw(count-1,x,y),at=y*w+x;
        need(result[count][at]==z && result[count+1][at]==std::bit_cast<unsigned>(z*depth_unit),
             "latest shared integer and floating depth disagree with the independent oracle");
    }
    if(strict)need(last.direct_draws==1,"one shared-depth consumer rasterized more than its latest producer");
    report("latest-depth",last);
    std::printf("SOURCE_DEPTH_CONSUMERS authored=%u demanded=1 unused_colors=%u\n",count,untouched);

    // Every older color is now a real consumer. Its original depth is an
    // intermediate, while the newest physical Z must remain unchanged.
    encoder=at1VkBeginEncoding(g_device);
    BattleGpuWork colors;
    {
        output::Measure measure;
        for(unsigned i=0;i+1<count;++i)materialize_visual_surface(encoder,*banks[i],true);
        colors=measure.work;
    }
    for(unsigned i=0;i<count;++i) observe(i,banks[i]->color);
    observe(count,banks[0]->depth_owner->integer);observe(count+1,banks[0]->depth,true);
    submit(encoder);
    need(buffer.read(sizeof result,result.data(),last_submission),"read old source colors without changing newer depth");
    for(unsigned i=0;i<count;++i)for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)
        need(result[i][y*w+x]==rgba(i,x,y),"late source consumer lost its original color");
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        const auto z=raw(count-1,x,y),at=y*w+x;
        need(result[count][at]==z && result[count+1][at]==std::bit_cast<unsigned>(z*depth_unit),
             "late old color replay overwrote the latest shared depth");
    }
    need(last.direct_draws+colors.direct_draws==count,"all genuine color consumers must execute exactly their own draws");
    report("all-late-colors",colors);

    // A real whole-depth replacement has no consumer for the overwritten
    // value, including when its own color still has a deferred recipe.
    for(unsigned mode=0;mode<3;++mode) {
        encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*banks.front(),poison);clear(encoder,*banks.back(),poison);
        banks.front()->defer_visual(scenes.front());banks.back()->defer_visual(scenes.back());
        auto &overwrite=push_op(LOp::Draw,banks.back().get());
        overwrite.picture_layout=1;
        overwrite.clear_depth=overwrite.surface_layout.depth=true;
        overwrite.surface_layout.color=mode!=0;
        constexpr unsigned replacement=0x5d563412u;
        if(mode==1) {
            overwrite.clear_color=true;overwrite.clear_rgba=replacement;
        } else if(mode==2) {
            overwrite.motion_clear=std::array<std::uint8_t,4>{0x12,0x34,0x56,0x5d};
            overwrite.overwrite_canvas_bank=true;
        }
        hw::scene_prepare();
        BattleGpuWork replacement_work;
        {
            output::Measure measure;
            need(hw::scene_encode(encoder,~0u),"encode a complete source depth replacement");
            materialize_shared_depth(encoder,*banks.front()->depth_owner);
            replacement_work=measure.work;
        }
        if(strict)need(!replacement_work.direct_draws,
            "complete source depth replacement rasterized an unconsumed predecessor");
        materialize_visual_surface(encoder,*banks.front(),true);
        const auto color=banks.back()->color;
        copy_to_buffer(encoder,color,buffer.get(),{w,h,1},{0,w*4,h});
        const auto replaced=read_exact_planes(encoder,*banks.front(),w,h);
        need(buffer.read(pixels*4,result[0].data(),last_submission),"read replacement's own independent color");
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            const auto at=y*w+x;
            need(replaced.color[at]==rgba(0,x,y) && !replaced.exact[at] && replaced.depth[at]==0.f,
                "late color after full overwrite resurrected an older depth value");
            if(mode)need(result[0][at]==replacement,"paired clear changed its authored RGBA");
            else if(strict)need(result[0][at]==poison,"depth-only clear consumed its own deferred color");
        }
        report(mode==0 ? "depth-only-clear" : mode==1 ? "paired-clear" : "masked-clear",replacement_work);
        if(mode==0) {
            encoder=at1VkBeginEncoding(g_device);
            materialize_visual_surface(encoder,*banks.back(),true);
            const auto same_bank=read_exact_planes(encoder,*banks.back(),w,h);
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
                const auto at=y*w+x;
                need(same_bank.color[at]==rgba(count-1,x,y) && !same_bank.exact[at] && same_bank.depth[at]==0.f,
                    "same-bank late color after a depth-only clear lost color or replaced cleared Z");
            }
        }
    }

    // A partial writer really does need its preceding depth. The capture
    // consumes the old color and the newest shared Z, then owns both inputs
    // independently. Values outside the new rectangle must survive exactly.
    encoder=at1VkBeginEncoding(g_device);
    clear(encoder,*banks.front(),poison);clear(encoder,*banks.back(),poison);
    banks.front()->defer_visual(scenes.front());banks.back()->defer_visual(scenes.back());
    BattleGpuWork partial;
    {
        output::Measure measure;
        LOp writer{};writer.picture_layout=1;
        motion_begin_native(*banks.front(),writer);
        need(motion_snapshot_seed(encoder,*banks.front()),"capture actual color and latest shared depth inputs");
        auto &continued=*banks.front()->motion->native;
        output::raster(continued,8,5,6,4,0x00336699u,301);
        banks.front()->defer_visual(banks.front()->motion->native);
        materialize_shared_depth(encoder,*banks.front()->depth_owner);
        partial=measure.work;
    }
    const auto continuation=read_exact_planes(encoder,*banks.front(),w,h);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        const bool changed=x>=8 && y>=5 && x<14 && y<9;
        const auto at=y*w+x,z=changed ? 301u : raw(count-1,x,y);
        need(continuation.color[at]==(changed ? 0x5d336699u : rgba(0,x,y)) &&
             continuation.exact[at]==z && continuation.depth[at]==z*depth_unit,
             "partial writer lost its actual color or depth predecessor outside the patch");
    }
    need(partial.direct_draws==3,"a seed and partial writer must retain all three actually consumed draws");
    report("seeded-partial-write",partial);

    // A later source reader begins after the preceding recording's handoff.
    // A fresh private extent must carry its initialization across an abort;
    // no command from that abandoned recorder may be required.
    const unsigned retry_w=w+8;
    auto old=make_gen(retry_w,h,retry_w,h),latest=make_gen(retry_w,h,retry_w,h,false);
    latest->depth_owner=old->depth_owner;latest->depth=old->depth;
    const auto first=recipe(0,retry_w,h),second=recipe(1,retry_w,h);
    // Publication prepares immutable geometry before any reader enters its
    // private recording stream. Keep that real producer lifetime here; the
    // fresh private depth extent is still created by the abandoned reader.
    first->prepare_source();second->prepare_source();
    encoder=at1VkBeginEncoding(g_device);
    clear(encoder,*old,poison);clear(encoder,*latest,poison);
    submit(encoder);fence();
    old->defer_visual(first);latest->defer_visual(second);
    {
        ::at1::vulkan::UploadStream uploads(g_device);
        const auto abandoned=at1VkBeginEncoding(g_device);
        need(abandoned && at1VkEncoderSealPendingUploads(abandoned),"seal before abandoned source read");
        {
            auto recording=uploads.record(abandoned);
            materialize_visual_surface(abandoned,*old,true);
            recording.seal();
        }
        at1VkEncoderRelease(abandoned);
        // The real source handoff ends all within-encoder raster proofs,
        // including when the recorder did not become a GPU submission.
        hw::scene_submitted();
    }
    old->defer_visual(first);latest->defer_visual(second);
    encoder=at1VkBeginEncoding(g_device);
    materialize_visual_surface(encoder,*old,true);
    materialize_shared_depth(encoder,*old->depth_owner);
    const auto retry=read_exact_planes(encoder,*old,retry_w,h);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<retry_w;++x) {
        const auto at=y*retry_w+x,z=raw(1,x,y,retry_w,h);
        const auto color=rgba(0,x,y,retry_w,h);
        const bool matches=retry.color[at]==color && retry.exact[at]==z && retry.depth[at]==z*depth_unit;
        if(!matches)std::fprintf(stderr,
            "SOURCE_DEPTH_RETRY_MISMATCH x=%u y=%u color=%08x expected_color=%08x raw=%08x expected_raw=%08x "
            "depth=%08x expected_depth=%08x old_dirty=%u latest_dirty=%u\n",
            x,y,retry.color[at],color,retry.exact[at],z,std::bit_cast<unsigned>(retry.depth[at]),
            std::bit_cast<unsigned>(z*depth_unit),unsigned(old->visual_dirty),unsigned(latest->visual_dirty));
        need(matches,
             "retried old color and latest shared depth require no abandoned command buffer");
    }
    // Metadata changes during recording do not retire a depth producer.
    // Fail after its clear and Screen draw, then retry the demanded Z without
    // publishing the source again. The failed encoder owns no valid pixels.
    auto failed_bank=make_gen(w,h,w,h);
    auto failed_scene=recipe(3);
    failed_scene->actions.emplace_back(OwnedScene::Canvas{output::ink(w,h,0x60132537u),{0,0,w,h},
        {at1::native_ui::VisualProducer::dialogue,0x7d1000,0}});
    failed_scene->actions_changed();
    encoder=at1VkBeginEncoding(g_device);
    clear(encoder,*failed_bank,poison);submit(encoder);fence();
    failed_bank->defer_visual(failed_scene);
    const auto unavailable=std::exchange(g_gpu.canvas_replay,nullptr);
    const auto failed_encoder=at1VkBeginEncoding(g_device);
    bool failed=false;
    try { materialize_shared_depth(failed_encoder,*failed_bank->depth_owner); }
    catch(const std::runtime_error &error) {
        failed=std::string_view(error.what()).find("retained Canvas ink")!=std::string_view::npos;
    }
    g_gpu.canvas_replay=unavailable;
    at1VkEncoderRelease(failed_encoder);
    need(failed,"late Canvas failure must occur after source depth initialization");
    const auto reference_target=output::target(w,h);
    const auto reference=output::paint(*failed_scene,*reference_target);
    encoder=at1VkBeginEncoding(g_device);
    materialize_shared_depth(encoder,*failed_bank->depth_owner);
    const auto retried=read_exact_planes(encoder,*failed_bank,w,h);
    need(retried==reference,"failed source recording lost the pending producer before a successful retry");

    // A replacement may be refused before it records any attachment write.
    // The source request reports its error, then another bank can still read
    // the previously published shared depth without publishing it again.
    for(unsigned mode=0;mode<3;++mode) {
        auto producer=make_gen(w,h,w,h),replacement=make_gen(w,h,w,h,false);
        replacement->depth_owner=producer->depth_owner;replacement->depth=producer->depth;
        const auto published=recipe(2);
        published->prepare_source();
        encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*producer,poison);clear(encoder,*replacement,poison);
        submit(encoder);fence();
        producer->defer_visual(published);
        auto &overwrite=push_op(LOp::Draw,replacement.get());
        overwrite.picture_layout=1;
        overwrite.clear_depth=overwrite.surface_layout.depth=true;
        overwrite.surface_layout.color=mode!=0;
        if(mode==1)overwrite.clear_color=true;
        else if(mode==2) {
            overwrite.motion_clear=std::array<std::uint8_t,4>{18,52,86,93};
            overwrite.overwrite_canvas_bank=true;
        }
        hw::scene_prepare();
        encoder=at1VkBeginEncoding(g_device);
        rejected_source_clear=encoder;
        rejected_source_clear_attachment=replacement->color;
        rejected_source_clear_integer=replacement->depth_owner->integer;
        const auto before=rejected_source_clear_count;
        bool refused=false;
        try { hw::scene_encode(encoder,~0u); }
        catch(const std::runtime_error &error) {
            refused=std::string_view(error.what())==(mode==2 ?
                "Cannot store uniform masked source clear" : "Cannot begin source clear");
        }
        rejected_source_clear=nullptr;
        rejected_source_clear_attachment=nullptr;
        rejected_source_clear_integer=nullptr;
        at1VkEncoderRelease(encoder);
        hw::scene_submitted();
        need(refused && rejected_source_clear_count==before+1,
             "refuse exactly the requested physical source clear");
        encoder=at1VkBeginEncoding(g_device);
        materialize_shared_depth(encoder,*replacement->depth_owner);
        const auto survived=read_exact_planes(encoder,*producer,w,h);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            const auto at=y*w+x,z=raw(2,x,y);
            need(survived.color[at]==rgba(2,x,y) && survived.exact[at]==z && survived.depth[at]==z*depth_unit,
                 "a refused full clear withdrew another bank's unconsumed depth producer");
        }
    }

    std::puts("PASS independent source color/depth: last consumer, late colors and cancelled initialization preserve RGBA8/R32/D32");
}
} // namespace source_depth_test
} // namespace pc_material_test
