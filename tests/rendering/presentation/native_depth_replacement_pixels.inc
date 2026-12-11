// A complete admitted Screen writer ends the lifetime of incoming depth,
// including its deferred export and range/equivalence restrictions.
void native_depth_replacement_pixels(bool strict) {
    using namespace live;
    namespace output=pc_material_test::output_depth_test;
    namespace work=pc_material_test::raw_depth_test;
    constexpr unsigned width=64,height=16,plane=width*height;
    constexpr unsigned background=0x9a32170du,probe_color=0xb1457893u,high=0xfedcba98u;
    constexpr float saturated=float(0xffffffu)/16777216.f;
    const auto emit=[](const State &state,const Quad &quad,unsigned color,unsigned z,unsigned at) {
        auto sprite=make_sprite(quad,color);
        for(auto &vertex:sprite) {vertex.a=color>>24;vertex.z=z;}
        scene_position(at);queue_state(state,sprite,at);
    };
    const auto finish=[](At1VkEncoder encoder) {
        submit_replay(encoder,"submit depth replacement fixture");scene_submitted();
    };
    const auto state=[] {
        auto value=gpu::state(0,PSMCT32,width,height);
        value.ctx[0].zbuf=0x80u;value.ctx[0].test=0x30000u;
        return value;
    };
    const auto replace=[&](bool clipped,unsigned at) {
        auto value=state();value.ctx[0].frame|=0xffffffffull<<32;
        if(clipped)value.ctx[0].scissor=(std::uint64_t(width-2)<<16)|(std::uint64_t(height-1)<<48);
        emit(value,{0,0,width,height},0,0,at);
        need(!LV.ops.empty() && LV.ops.back().kind==LOp::Draw &&
             LV.ops.back().full_exact_depth_write==!clipped,
             "production admission must distinguish complete and clipped depth writes");
    };
    const auto probe=[&](unsigned at) {
        auto value=state();value.ctx[0].zbuf|=1ull<<32;value.ctx[0].test=0x50000u;
        emit(value,{0,0,width,height},probe_color,0,at);
    };
    const auto verify=[&](const pc_material_test::Pixels &pixels,bool clipped,unsigned raw,float floating) {
        need(pixels.exact.size()==plane,"read every exact-depth sample after replacement");
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const auto i=y*width+x;const bool replaced=!clipped || x+1<width;
            need(pixels.color[i]==(replaced ? probe_color : background) &&
                 pixels.exact[i]==(replaced ? 0u : raw) &&
                 std::bit_cast<unsigned>(pixels.depth[i])==std::bit_cast<unsigned>(replaced ? 0.f : floating),
                 "complete depth replacement or following GEQUAL changed exact RGBA/R32/D32");
        }
    };

    // The physical source begins with high raw bits. A native D32 writer
    // changes all but its last column, making an export pending. The next
    // complete writer consumes it; a clipped writer must publish the gap.
    for(bool clipped:{false,true}) {
        scene_reset(true);scene_extent(width,height,width,height);
        scene_surface_bindings({SceneSurfaceBinding{fixture_color,fixture_depth,PSMCT32,PSMZ32,width,height},{}});
        SceneSurfaceValue seed;
        seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
        seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=seed.exact_float=1;
        seed.color.assign(plane,background);seed.integer.assign(plane,high);
        seed.depth.assign(plane,std::bit_cast<unsigned>(saturated));
        scene_restore_surface_values({std::move(seed)});
        initialize_fixture_target(state());scene_prepare({});
        auto encoder=at1VkBeginEncoding(g_device);scene_encode(encoder,~0u);finish(encoder);
        scene_extent(width,height,width,height);
        const auto attachment=scene_attachment_for_color(fixture_color);
        need(bool(attachment.depth),"borrow physical D32 for an authored writer");
        need(scene_append(attachment.generation,std::make_shared<At1VkTexture>(attachment.depth),
            +[](At1VkEncoder encoder,std::span<const void *const> values) noexcept {
                for(auto value:values) {
                    auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                    depth.view=*static_cast<const At1VkTexture *>(value);
                    depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
                    depth.depthClearValue=19.f/16777216.f;
                    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.depthStencilAttachment=&depth;
                    desc.renderArea[2]=width-1;desc.renderArea[3]=height;
                    const auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);
                    if(pass)at1VkRenderPassEnd(pass);
                }
            },SceneDepthAccess::may_write),"append the physical native depth writer");
        replace(clipped,2);
        scene_prepare({});encoder=at1VkBeginEncoding(g_device);
        work::Work measured;
        {work::Measure measure(measured);scene_encode(encoder,~0u);}
        auto &depth=*SC.target().gen->depth_owner;
        need(!strict || clipped || (depth.exact_float_view && depth.z16_range && depth.z24_range && !depth.integer_pending()),
             "source complete write must replace the old depth proofs and consume pending export");
        finish(encoder);scene_extent(width,height,width,height);
        probe(3);scene_prepare({});encoder=at1VkBeginEncoding(g_device);scene_encode(encoder,~0u);
        scene_export_depth(encoder,fixture_color);
        const auto pixels=pc_material_test::read_exact_planes(encoder,*SC.target().gen,width,height);
        scene_submitted();verify(pixels,clipped,high,saturated);
        work::report(clipped ? "source-depth-clipped" : "source-depth-complete",measured);
        need(!strict || (clipped ? measured.commands.dispatches!=0 : measured.commands.dispatches==0),
             "only the source writer preserving the high-bit gap requires an old-depth export");
    }

    // Retain the writer through the real source path, then replay it from an
    // independent imported pair and a lazy D32-only seed. Neither seed may
    // poison the complete writer's new proof. The clipped controls preserve
    // both the independent raw bits and the fractional floating sample.
    for(bool clipped:{false,true})for(bool lazy:{false,true}) {
        scene_reset(true);scene_surface_bindings({});scene_extent(width,height,width,height);
        emit(state(),{0,0,width,height},background,0,0);
        replace(clipped,1);probe(2);
        scene_prepare({});auto encoder=at1VkBeginEncoding(g_device);scene_encode(encoder,~0u);
        need(SC.target().gen->motion && SC.target().gen->motion->native,"retain admitted depth replacement");
        auto scene=std::make_shared<OwnedScene>(*SC.target().gen->motion->native);
        const auto found=std::ranges::find_if(scene->actions,[](const auto &action) {
            const auto *draw=std::get_if<OwnedScene::Draw>(&action);return draw && draw->run.look.zwrite;
        });
        need(found!=scene->actions.end() && std::get<OwnedScene::Draw>(*found).full_depth_overwrite==!clipped,
             "immutable Screen action lost the producer's complete-depth proof");
        finish(encoder);
        constexpr float fractional=.375019f;
        const auto old_float=lazy ? .375f : fractional;
        scene->seed=std::make_shared<OwnedScene::Seed>();
        auto &seed=*scene->seed;
        need(seed.prepare(g_device,{width,height,1},{{},lazy}),"allocate replacement input seed");
        seed.content_key=0x7d123456u+unsigned(lazy);seed.authority=lazy ? DepthAuthority::raster : DepthAuthority::paired;
        auto bank=make_gen(width,height,width,height);
        const std::vector<unsigned> rgba(plane,background),raw(plane,high),floating(plane,std::bit_cast<unsigned>(old_float));
        encoder=at1VkBeginEncoding(g_device);
        surface_resampler.restore(g_device,encoder,{bank->color,bank->depth_owner->integer,bank->depth},width,height,rgba,raw,floating);
        copy_seed_attachments(encoder,{width,height,1},{{{bank->color,seed.color},
            {seed.exact ? bank->depth_owner->integer : nullptr,seed.exact},{bank->depth,seed.depth}}});
        finish(encoder);
        auto target=output::target(width,height,scene->layout_generation);
        encoder=at1VkBeginEncoding(g_device);work::Work measured;
        {work::Measure measure(measured);need(scene->record_at(1000,encoder,*target),"record retained replacement and GEQUAL");}
        auto &depth=work::depth(*target);
        need(!strict || clipped || (depth.exact_float_view && depth.z16_range && depth.z24_range && !depth.integer_pending()),
             "retained complete write must establish its own equivalent depth range");
        depth.ensure_integer(encoder,width,height,target->depth());
        const auto pixels=pc_material_test::read(encoder,target->color(),target->depth(),width,height,depth.integer);
        scene->recording_submitted(*target);verify(pixels,clipped,lazy ? 0x600000u : high,old_float);
        work::report(lazy ? (clipped ? "visual-lazy-clipped" : "visual-lazy-complete") :
            (clipped ? "visual-independent-clipped" : "visual-independent-complete"),measured);
        need(!strict || !lazy || clipped || !measured.commands.dispatches,
             "a lazy raw plane must not export incoming D32 that is completely replaced");
    }
    std::puts("PASS complete depth replacement: physical/retained, pending/lazy, high-bit/fractional, clipped and GEQUAL.");
}
