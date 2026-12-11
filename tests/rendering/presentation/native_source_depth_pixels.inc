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
    auto *surface=visual_target_planes(target);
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

void rgb24_color(bool strict) {
    initialize(PSMCT24,w,h,PSMZ16S);
    constexpr unsigned rgb=0x00125476u,prior_z=17;
    for(unsigned mode=0;mode<3;++mode) {
        const bool captured=mode==1,sibling=mode==2;
        auto bank=make_gen(w,h,w,h),other=make_gen(w,h,w,h,false);
        bank->x_scale=.5f;other->depth_owner=bank->depth_owner;other->depth=bank->depth;
        auto empty=output::scene(w,h);empty->projection=.5f;
        auto producer=recipe(2);
        auto words=std::make_shared<const std::vector<unsigned>>(pixels,rgb);
        const auto image=output::ink(w,h,rgb);
        SceneColorRead held;
        held.color=image->texture;held.owner=image;held.resource=1;held.generation=1;
        held.width=held.logical_w=w;held.height=held.logical_h=h;held.scale=1;
        const auto raster=std::make_shared<CapturedSceneColor>(held);
        auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*bank,poison,prior_z);submit(encoder);fence();
        const auto defer=[&] {
            bank->defer_visual(empty);
            if(sibling)other->defer_visual(producer);
        };
        const auto queue=[&] {
            auto &op=push_op(LOp::SurfaceRgb24,bank.get());
            op.surface_layout.logical_w=w;op.surface_layout.logical_h=h;
            op.surface_layout.color=true;op.surface_layout.depth=false;
            if(captured)op.rgb24_raster=raster;
            else op.rgb24=words;
        };
        const auto observe=[&](BattleGpuWork &work) {
            queue();hw::scene_prepare();encoder=at1VkBeginEncoding(g_device);
            {output::Measure measure;need(hw::scene_encode(encoder,~0u),"encode RGB-only source import");work=measure.work;}
            return read_exact_planes(encoder,*bank,w,h);
        };
        const auto check_color=[&](const Pixels &actual,unsigned imported=0x00125476u) {
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
                const bool inside=captured || (x>=w/4 && x<3*w/4);
                need(actual.color[y*w+x]==(inside ? 0x5d000000u|imported : 0x5d392715u),
                     "RGB-only import lost the clear's alpha or pixels outside its projected chart");
            }
        };
        defer();BattleGpuWork first;
        const auto imported=observe(first);check_color(imported);
        if(strict)need(first.passes==1 && first.direct_draws==1 &&
            std::ranges::all_of(imported.exact,[](auto value){return value==prior_z;}) &&
            std::ranges::all_of(imported.depth,[](auto value){return value==prior_z*depth_unit;}),
            "RGB24 import executed an unread clear recipe or changed shared Z");
        report(captured ? "captured-rgb-with-pending-depth" : sibling ?
            "rgb24-with-sibling-pending-depth" : "rgb24-with-empty-pending-depth",first);

        // A new logical clear can leave exactly the same physical RGB image.
        // Its independently pending Z is neither a color invalidation nor a read.
        if(!captured) {
            defer();BattleGpuWork repeated;
            const auto reused=observe(repeated);check_color(reused);
            if(strict)need(!repeated.passes && !repeated.direct_draws && reused.exact==imported.exact &&
                reused.depth==imported.depth,"equal RGB24 pixels acquired a false dependency on pending Z");
            report("rgb24-repeat-with-pending-depth",repeated);
        }
        if(mode==0) {
            encoder=at1VkBeginEncoding(g_device);rejected_source_clear=encoder;
            rejected_source_clear_integer=bank->depth_owner->integer;
            const auto attempts=rejected_source_clear_count;
            bool refused=false;
            try {materialize_shared_depth(encoder,*bank->depth_owner);}
            catch(const std::runtime_error &error) {
                refused=std::string_view(error.what())=="Cannot clear pending source depth";
            }
            rejected_source_clear=nullptr;rejected_source_clear_integer=nullptr;
            at1VkEncoderRelease(encoder);hw::scene_submitted();
            need(refused && rejected_source_clear_count==attempts+1,"refuse exactly the pending depth-only clear");
        }
        encoder=at1VkBeginEncoding(g_device);
        At1VkResourceCounts before{},after{};BattleGpuWork late;
        at1VkGetResourceCounts(g_device,&before);
        {output::Measure measure;materialize_shared_depth(encoder,*bank->depth_owner);late=measure.work;}
        at1VkGetResourceCounts(g_device,&after);
        const auto depth=read_exact_planes(encoder,*bank,w,h);check_color(depth);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            const auto at=y*w+x,z=sibling ? raw(2,x,y) : 0;
            need(depth.exact[at]==z && depth.depth[at]==z*depth_unit,
                 "RGB24 replacement lost the still-unread depth recipe");
        }
        if(strict && !sibling)need(before.textures==after.textures && late.passes==1 && !late.direct_draws,
            "an empty depth consumer allocated a private color image or drew color-dependent geometry");
        report(sibling ? "late-depth-after-rgb24" : "empty-depth-after-rgb24",late);

        if(!captured) {
            // An actual color writer invalidates the reuse receipt, even if
            // the next logical clear and RGB publication are equal again.
            auto &write=push_op(LOp::Draw,bank.get());
            write.clear_color=write.surface_layout.color=true;write.clear_rgba=poison;
            hw::scene_prepare();encoder=at1VkBeginEncoding(g_device);
            need(hw::scene_encode(encoder,~0u),"overwrite the physical RGB24 destination");submit(encoder);fence();
            defer();BattleGpuWork rewritten;
            const auto updated=observe(rewritten);check_color(updated);
            if(strict)need(rewritten.passes==1 && rewritten.direct_draws==1,
                "an actual color write retained an obsolete RGB24 reuse receipt");
            report("rgb24-after-physical-color-write",rewritten);
        }
        if(mode==0) {
            constexpr unsigned changed=0x00614325u;
            words=std::make_shared<const std::vector<unsigned>>(pixels,changed);
            defer();queue();hw::scene_prepare();encoder=at1VkBeginEncoding(g_device);
            rejected_source_rgb=encoder;rejected_source_rgb_attachment=bank->color;
            const auto attempts=rejected_source_rgb_count;
            bool refused=false;
            try {hw::scene_encode(encoder,~0u);}
            catch(const std::runtime_error &error) {
                refused=std::string_view(error.what())=="Cannot begin native RGB surface update";
            }
            rejected_source_rgb=nullptr;rejected_source_rgb_attachment=nullptr;
            at1VkEncoderRelease(encoder);hw::scene_submitted();
            need(refused && rejected_source_rgb_count==attempts+1,"refuse exactly the RGB-only source pass");
            BattleGpuWork retried;
            const auto recovered=observe(retried);check_color(recovered,changed);
            if(strict)need(retried.passes==1 && retried.direct_draws==1,
                "a refused RGB24 pass published a reuse receipt before writing its pixels");
            encoder=at1VkBeginEncoding(g_device);materialize_shared_depth(encoder,*bank->depth_owner);
            const auto final=read_exact_planes(encoder,*bank,w,h);check_color(final,changed);
            need(std::ranges::all_of(final.exact,[](auto value){return value==0;}) &&
                 std::ranges::all_of(final.depth,[](auto value){return value==0.f;}),
                 "a refused RGB24 pass lost the pending empty depth recipe");
        }
    }
    std::puts("PASS RGB24 source demand: independent color clear, exact reuse, physical invalidation and refused-pass retry");
}

void latest_color(bool strict) {
    rgb24_color(strict);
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

    // A real COW copies that color, then a later color-only writer replaces
    // it. Retiring the old Gen must leave the still-unread depth recipe alive.
    const auto old_color=bank->color;
    const auto old_lease=color_lease(*bank);
    auto next=make_gen(w,h,w,h,false);
    next->x_scale=source->projection;next->depth_owner=bank->depth_owner;next->depth=bank->depth;
    auto &fork=push_op(LOp::SceneFork,next.get());fork.src=bank.get();
    constexpr unsigned fresh=0x5d765432u;
    auto &color_write=push_op(LOp::Draw,next.get());
    color_write.clear_color=color_write.surface_layout.color=true;color_write.clear_rgba=fresh;
    hw::scene_prepare();
    encoder=at1VkBeginEncoding(g_device);
    need(hw::scene_encode(encoder,~0u),"copy a sealed color and apply its next color-only writer");
    LV.retired.push_back(std::move(bank));
    submit(encoder);fence();
    encoder=at1VkBeginEncoding(g_device);
    BattleGpuWork late;
    {
        output::Measure measure;
        materialize_shared_depth(encoder,*next->depth_owner);
        late=measure.work;
    }
    const vulkan_test::Readback held(g_device,pixels*4);
    copy_to_buffer(encoder,old_color,held.get(),{w,h,1},{0,w*4,h});
    const auto changed=read_exact_planes(encoder,*next,w,h);
    std::array<unsigned,pixels> old_pixels{};
    need(held.read(sizeof old_pixels,old_pixels.data(),last_submission),"read the sealed original color after retired-owner depth replay");
    need(std::ranges::equal(old_pixels,expected.color) && changed.exact==expected.exact && changed.depth==expected.depth &&
         std::ranges::all_of(changed.color,[](auto color){return color==fresh;}),
         "late shared Z must survive COW and Gen retirement without repainting either source color");
    // Stable output depth can supply the same exact tuple by copying it;
    // otherwise the independent recipe performs its one necessary draw.
    const bool restored=!late.passes && !late.direct_draws && !late.dispatches &&
        late.image_copies==3 && late.attachment_copy_bytes==pixels*12;
    if(strict)need(late.direct_draws==1 || restored,
        "the late Z consumer must replay once or import the exact retained tuple");
    report("late-depth-after-color-copy-and-retirement",late);

    // A full Z clear can accompany a partial color draw. The preserved color
    // has a matching submitted image; the original Z still has no consumer.
    auto replacement=make_gen(w,h,w,h);replacement->x_scale=source->projection;
    encoder=at1VkBeginEncoding(g_device);
    clear(encoder,*replacement,poison);submit(encoder);fence();
    replacement->defer_visual(source);
    auto patch=output::scene(w,h);
    output::raster(*patch,8,5,6,4,0x00776655u,301);
    const auto &draw=std::get<OwnedScene::Draw>(patch->actions.front());
    auto run=draw.run;
    const auto setup_index=unsigned(LV.setups.size()/kHwSetup);
    const auto &setup=patch->held_setups[draw.setup_index];
    LV.setups.insert(LV.setups.end(),setup.begin(),setup.end());LV.material_sources.emplace_back();
    run.first_vertex=unsigned(LV.vertices.size());
    for(auto vertex:patch->held_vertices) {vertex.si=setup_index;LV.vertices.push_back(vertex);}
    auto &replace=push_op(LOp::Draw,replacement.get());
    replace.clear_depth=replace.surface_layout.depth=replace.surface_layout.color=true;
    replace.run_first=unsigned(LV.runs.size());replace.run_count=1;LV.runs.push_back(run);
    hw::scene_prepare();encoder=at1VkBeginEncoding(g_device);
    BattleGpuWork replacement_work;
    {
        output::Measure measure;
        need(hw::scene_encode(encoder,~0u),"clear all Z while retaining color outside the new rectangle");
        materialize_shared_depth(encoder,*replacement->depth_owner);
        replacement_work=measure.work;
    }
    const auto replaced=read_exact_planes(encoder,*replacement,w,h);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        const auto at=y*w+x;
        const bool inside=x>=8 && y>=5 && x<14 && y<9;
        const auto z=inside ? 301u : 0u;
        need(replaced.color[at]==(inside ? 0x5d776655u : expected.color[at]) &&
             replaced.exact[at]==z && replaced.depth[at]==z*depth_unit,
             "full depth replacement with a partial color draw lost its preserved RGBA or exact cleared Z");
    }
    if(strict)need(replacement_work.direct_draws==1,"a full Z replacement executed its unconsumed predecessor");
    report("full-depth-clear-with-color-draw",replacement_work);

    // Replacing the submitted image removes the tuple-copy fast path. The
    // first private RGBA replay then fails after its clear and Screen geometry.
    // Retry imports the allocation's initialization and retains pending Z.
    constexpr unsigned retry_w=w+16;
    auto failed=recipe(3,retry_w,h),other_scene=recipe(1,retry_w,h);
    failed->actions.emplace_back(OwnedScene::Canvas{output::ink(retry_w,h,0x60132537u),{0,0,retry_w,h},
        {at1::native_ui::VisualProducer::dialogue,0x7d2000,0}});
    failed->actions_changed();
    const auto failed_output=output::target(retry_w,h),other_output=output::target(retry_w,h);
    const auto failed_reference=output::paint(*failed,*failed_output);
    (void)output::paint(*other_scene,*other_output);
    auto retry=make_gen(retry_w,h,retry_w,h);retry->x_scale=failed->projection;
    encoder=at1VkBeginEncoding(g_device);clear(encoder,*retry,poison);submit(encoder);fence();
    retry->defer_visual(failed);
    encoder=at1VkBeginEncoding(g_device);materialize_visual_surface(encoder,*retry,true);submit(encoder);fence();
    auto &overwrite=push_op(LOp::Draw,retry.get());
    overwrite.clear_color=overwrite.surface_layout.color=true;overwrite.clear_rgba=fresh;
    hw::scene_prepare();encoder=at1VkBeginEncoding(g_device);
    need(hw::scene_encode(encoder,~0u),"replace only color before the independent Z request");
    submit(encoder);fence();
    (void)output::paint(*other_scene,*failed_output);
    need(!failed->reusable_recording(*failed_output),
         "replacing the submitted output requires real replay for the pending Z recipe");
    const auto unavailable=std::exchange(g_gpu.canvas_replay,nullptr);
    encoder=at1VkBeginEncoding(g_device);
    bool refused=false;
    try { materialize_shared_depth(encoder,*retry->depth_owner); }
    catch(const std::runtime_error &error) {
        refused=std::string_view(error.what()).find("retained Canvas ink")!=std::string_view::npos;
    }
    g_gpu.canvas_replay=unavailable;at1VkEncoderRelease(encoder);hw::scene_submitted();
    need(refused,"a late Canvas failure must abandon the first private RGBA reader");
    encoder=at1VkBeginEncoding(g_device);materialize_shared_depth(encoder,*retry->depth_owner);
    const auto recovered=read_exact_planes(encoder,*retry,retry_w,h);
    need(recovered.exact==failed_reference.exact && recovered.depth==failed_reference.depth &&
         std::ranges::all_of(recovered.color,[](auto color){return color==fresh;}),
         "a failed private color reader lost pending Z, its initialization receipt, or the newer source color");
    std::puts("PASS latest source color: independent Z demand, full replacement, COW, retirement and failed private RGBA initialization");
}

void lifetime() {
    initialize(PSMCT24,w,h,PSMZ16S);
    {
        constexpr unsigned width=w+24;
        auto bank=make_gen(width,h,width,h);
        auto encoder=at1VkBeginEncoding(g_device);clear(encoder,*bank,poison);submit(encoder);fence();
        auto scene=recipe(4,width,h);
        const std::weak_ptr<const OwnedScene> history=scene;
        bank->defer_visual(std::move(scene));
        const auto depth=bank->depth_owner;
        const auto color=bank->color_storage;
        LV.retired.push_back(std::move(bank));
        hw::scene_visual_reset();
        need(history.expired(),"a source epoch reset must release its unread depth recipe");
        encoder=at1VkBeginEncoding(g_device);
        BattleGpuWork work;
        {output::Measure measure;materialize_shared_depth(encoder,*depth);work=measure.work;}
        const auto actual=read(encoder,color.get(),depth->texture,width,h,depth->integer);
        need(!work.direct_draws && std::ranges::all_of(actual.color,[](auto value){return value==poison;}) &&
             std::ranges::all_of(actual.exact,[](auto value){return value==0;}) &&
             std::ranges::all_of(actual.depth,[](auto value){return value==0.f;}),
             "reset must not reconstruct the preceding source epoch into retained physical planes");
    }
    {
        constexpr unsigned width=w+32;
        auto bank=make_gen(width,h,width,h);
        auto encoder=at1VkBeginEncoding(g_device);clear(encoder,*bank,poison);submit(encoder);fence();
        auto scene=recipe(4,width,h);
        const std::weak_ptr<const OwnedScene> history=scene;
        bank->defer_visual(std::move(scene));
        LV.retired.push_back(std::move(bank));
        hw::scene_submitted();
        need(history.expired(),"unobserved recycled depth must not retain an author recipe outside its backing budget");
        auto reused=make_gen(width,h,width,h);
        encoder=at1VkBeginEncoding(g_device);
        BattleGpuWork work;
        {output::Measure measure;materialize_shared_depth(encoder,*reused->depth_owner);work=measure.work;}
        const auto actual=read_exact_planes(encoder,*reused,width,h);
        need(!work.direct_draws && std::ranges::all_of(actual.exact,[](auto value){return value==0;}) &&
             std::ranges::all_of(actual.depth,[](auto value){return value==0.f;}),
             "recycled backing must not inherit the retired generation's pending depth value");
    }
    {
        constexpr unsigned width=w+40;
        auto bank=make_gen(width,h,width,h);
        auto encoder=at1VkBeginEncoding(g_device);clear(encoder,*bank,poison);submit(encoder);fence();
        auto scene=recipe(5,width,h);
        const std::weak_ptr<const OwnedScene> history=scene;
        bank->defer_visual(std::move(scene));
        const auto depth=bank->depth_owner;
        const auto color=bank->color_storage;
        LV.retired.push_back(std::move(bank));
        hw::scene_submitted();
        need(!history.expired(),"an independent depth lease must retain its producer after color retirement");
        encoder=at1VkBeginEncoding(g_device);
        materialize_shared_depth(encoder,*depth);
        depth->ensure_integer(encoder,width,h,depth->texture);
        const auto actual=read(encoder,color.get(),depth->texture,width,h,depth->integer);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<width;++x) {
            const auto at=y*width+x,z=raw(5,x,y,width,h);
            need(actual.color[at]==poison && actual.exact[at]==z && actual.depth[at]==z*depth_unit,
                 "a live depth lease lost its producer or repainted a retired source color");
        }
        need(history.expired(),"the consumed independent depth recipe must release its source operands");
    }
    std::puts("PASS source depth lifetime: reset, unobserved backing reuse and independent live readers own exactly their recipes");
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
    for(unsigned same=0;same<2;++same)for(unsigned mode=0;mode<3;++mode) {
        auto producer=make_gen(w,h,w,h),replacement=make_gen(w,h,w,h,false);
        replacement->depth_owner=producer->depth_owner;replacement->depth=producer->depth;
        const auto published=recipe(2);
        published->prepare_source();
        encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*producer,poison);clear(encoder,*replacement,poison);
        submit(encoder);fence();
        producer->defer_visual(published);
        auto *destination=same ? producer.get() : replacement.get();
        auto &overwrite=push_op(LOp::Draw,destination);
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
        rejected_source_clear_attachment=destination->color;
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
            // A failed full color replacement has already revoked that color
            // recipe. Independent Z recovery must preserve its physical bytes;
            // this does not assert rollback of the complete source journal.
            const auto color=same && mode ? poison : rgba(2,x,y);
            need(survived.color[at]==color && survived.exact[at]==z && survived.depth[at]==z*depth_unit,
                 "a refused full clear withdrew its unconsumed depth producer or repainted revoked color");
        }
    }

    // A native World color needs only D32 during its private reconstruction.
    // Observe real allocations and raw attachment passes before the later
    // readback of the separate shared depth, which already owns its R32.
    initialize(PSMCT32,width,height,PSMZ24);
    Layer layer;layer.x=8;layer.y=4;layer.w=18;layer.h=15;layer.z=123;
    auto item=pc_material_test::recipe(layer,PSMCT32,0x7d2000u,PSMZ24);
    item.source.source.kind=scene_source::actor_strip;
    auto native=raw_depth_test::scene();
    native->actions.emplace_back(OwnedScene::World{queue(item)});
    hw::scene_prepare();
    encoder=at1VkBeginEncoding(g_device);
    need(hw::scene_encode(encoder,~0u),"prepare native late-color geometry");
    submit(encoder);fence();
    auto native_old=make_gen(width,height,width,height),native_latest=make_gen(width,height,width,height,false);
    native_latest->depth_owner=native_old->depth_owner;native_latest->depth=native_old->depth;
    native_old->defer_visual(native);
    native_latest->defer_visual(output::scene(width,height));
    encoder=at1VkBeginEncoding(g_device);
    materialize_shared_depth(encoder,*native_latest->depth_owner);
    raw_depth_test::Work native_work;
    {
        raw_depth_test::Measure measure(native_work);
        materialize_visual_surface(encoder,*native_old,true);
    }
    if(strict)need(!native_work.allocations && !native_work.raw.attachment_passes,
        "canonical old-color reconstruction allocated or attached an unconsumed raw plane");
    const auto native_result=read_exact_planes(encoder,*native_old,width,height);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto at=y*width+x;
        need(native_result.color[at]==reference_pixel(std::span(&layer,1),PSMCT32,x+.5f,y+.5f).color &&
             !native_result.exact[at] && native_result.depth[at]==0.f,
             "native private D32 color differs from the oracle or changed the newer shared depth");
    }
    raw_depth_test::report("private-native-color",native_work);

    std::puts("PASS independent source color/depth: last consumer, late colors and cancelled initialization preserve RGBA8/R32/D32");
}
} // namespace source_depth_test
} // namespace pc_material_test
