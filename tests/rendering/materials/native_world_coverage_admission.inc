// A visible mesh can have no surviving opacity support inside its scissor.
// Coverage admission must precede GPU resources, including a retained replay.
namespace pc_coverage_admission_test {
using namespace pc_material_test;

constexpr auto qmap_mip_bytes=(4*2+2*1+1*1)*sizeof(std::uint32_t);

void oracle_columns(const Pixels &pixels,const Layer &leaf,unsigned format,const char *label,
        float offset=0.f,unsigned scissor_left=0) {
    std::vector<Layer> columns;
    for (unsigned i=0;i<unsigned(leaf.w);++i) {
        auto column=leaf;
        column.x+=float(i)+offset;column.w=1;
        if(column.x<float(scissor_left))continue;
        // The 4x2 image repeats the same row: two opaque texels followed
        // by two transparent texels. Compute its original bilinear sample
        // at each pixel center, independently of the support implementation.
        const auto u=(double(i)+.5)*4.0/leaf.w-.5;
        const auto alpha=unsigned(std::lround(std::lerp(double(leaf.texels[1]>>24),
            double(leaf.texels[0]>>24),std::clamp(2.0-u,0.0,1.0))));
        column.image=0;column.color=(leaf.texels[0]&0xffffffu)|(alpha<<24);
        columns.push_back(column);
    }
    oracle(pixels,columns,format,label);
}

void cancelled_prepared_image(const std::shared_ptr<const WorldInstance> &hidden,const Layer &leaf,unsigned format) {
    auto visible=std::make_shared<WorldInstance>(*hidden);
    visible->scissor={0,0,width,height};
    reset_world_preparation(*visible);
    const auto staging=make_gen(width,height,width,height);
    LOp opening{};opening.picture_layout=0x434f564552ull;
    opening.motion_clear=std::array<std::uint8_t,4>{
        background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
    motion_begin_native(*staging,opening);
    auto scene=*staging->motion;
    scene.actions.emplace_back(OwnedScene::World{visible});
    const auto output=::at1::vulkan_scene::VisualTarget::retain(
        {opening.picture_layout,width,height},staging->id,staging->color,staging->depth,0xffffffu);
    need(bool(output),"retain prepared-image cancellation output");
    const auto initial=at1VkBeginEncoding(g_device);
    clear(initial,*staging);
    const auto untouched=read(initial,output->color(),output->depth());

    ::at1::vulkan::UploadStream private_uploads(g_device);
    const auto cancelled=at1VkBeginDeferredEncoding(g_device);
    need(cancelled && at1VkEncoderSealPendingUploads(cancelled),"seal source prefix before private Qmap admission");
    sampled_image_allocations=sampled_image_upload_bytes=0;
    measure_sampled_images=true;
    {
        auto uploads=private_uploads.record(cancelled);
        need(scene.record_at(0,cancelled,*output),"record first visible Qmap on a private stream");
        uploads.seal();
    }
    measure_sampled_images=false;
    const auto &prepared=visible->preparation(false).prepared_native;
    need(prepared && prepared->ready && sampled_image_upload_bytes==qmap_mip_bytes,
        "cancelled first consumer freezes prepared bindings and initializes the selected image once");
    const auto command=at1VkEncoderFinish(cancelled);
    need(command,"finish the private Qmap recording before cancellation");
    at1VkCommandBufferRelease(command);
    at1VkEncoderRelease(cancelled);
    need(read(at1VkBeginEncoding(g_device),output->color(),output->depth())==untouched,
        "cancelled prepared Qmap leaves both submitted attachments unchanged");

    const auto recording=at1VkBeginEncoding(g_device);
    sampled_image_allocations=sampled_image_upload_bytes=0;
    measure_sampled_images=true;
    need(scene.record_at(0,recording,*output),"consume prepared Qmap on the default stream after cancellation");
    measure_sampled_images=false;
    oracle_columns(read(recording,output->color(),output->depth()),leaf,PSMCT24,
        "prepared Qmap consumes its cancelled image initialization before sampling");
    need(!sampled_image_allocations && !sampled_image_upload_bytes,
        "prepared consumer reuses selected texels without reallocation or duplicate upload");
    std::printf("World prepared image admission: format=%u private_cancel_bytes=%zu prepared_reuse_bytes=0\n",
        format,qmap_mip_bytes);
}

void cancelled_feedback_pool() {
    initialize(PSMCT32);
    constexpr unsigned ink=0x804b2d17u,raw=173;
    const auto seed=make_gen(width,height,width,height);
    const auto discarded_seed=make_gen(width,height,width,height);
    const auto initial=at1VkBeginEncoding(g_device);
    clear(initial,*seed,ink,raw);
    clear(initial,*discarded_seed,0x80224488u,449);
    submit(initial);
    SceneWork::ReplayFeedback pool;
    pool.width=width;pool.height=height;
    const auto images=[&](At1VkEncoder encoder) {
        struct Readable {
            bool previous=std::exchange(readable_feedback_attachment,true);
            ~Readable(){readable_feedback_attachment=previous;}
        } readable;
        return std::array{pool.image(encoder,pool.color,At1VkTextureFormat_RGBA8Unorm),
            pool.image(encoder,pool.depth,At1VkTextureFormat_R32Uint),
            pool.image(encoder,pool.frozen,At1VkTextureFormat_RGBA8Unorm,false),pool.raster_input(encoder)};
    };
    const vulkan_test::Owned<At1VkShaderModule,at1VkShaderModuleRelease> module(
        at1VkLoadShaderProgram(g_device,At1VkShaderProgram_FixtureRecycleRead));
    const vulkan_test::NativePipelineLayout layout(g_device,{{
        vulkan_test::binding(0,At1VkDescriptor_SampledImage),
        vulkan_test::binding(1,At1VkDescriptor_SampledImage),
        vulkan_test::binding(2,At1VkDescriptor_SampledImage),
        vulkan_test::binding(3,At1VkDescriptor_StorageBuffer)}});
    auto pipeline_descriptor=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipeline_descriptor.layout=layout.value;
    pipeline_descriptor.compute.module=module.get();
    pipeline_descriptor.compute.entryPoint={"recycle_check",13};
    const vulkan_test::Owned<At1VkComputePipeline,at1VkComputePipelineRelease> pipeline(
        at1VkDeviceCreateComputePipeline(g_device,&pipeline_descriptor));
    need(module && pipeline,"build the sampler for actual feedback snapshot pixels");
    const SceneBuffer sampled(gpu::make_buffer(3*sizeof(unsigned),
        At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc),at1VkBufferRelease);
    const auto write=[&](At1VkEncoder encoder,const auto &textures,const Gen &source,unsigned value) {
        const At1VkExtent3D extent{width,height,1};
        for(unsigned i=0;i<3;++i) {
            auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture=i==1 ? source.depth_owner->integer : source.color;
            to.texture=textures[i];
            at1VkEncoderCopyTextureToTexture(encoder,&from,&to,&extent);
        }
        auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view=textures[3];color.loadOp=At1VkLoadOp_Load;color.storeOp=At1VkStoreOp_Store;
        color.clearValue.r=value;
        auto pass=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachments=&color;pass.colorAttachmentCount=1;
        const At1VkRect2D bounds{0,0,width,height};
        need(at1VkEncoderClearRenderRectangles(encoder,&pass,1,&bounds),
            "write the pooled Qmap integer attachment through the real render API");
    };
    ::at1::vulkan::UploadStream private_uploads(g_device);
    std::array<At1VkTexture,4> selected{};
    const auto cancel=[&] {
        const auto encoder=at1VkBeginDeferredEncoding(g_device);
        need(encoder && at1VkEncoderSealPendingUploads(encoder),"seal source work before cancelled feedback recording");
        {
            auto uploads=private_uploads.record(encoder);
            const auto textures=images(encoder);
            if(selected[0])need(textures==selected,"cancelled overwrite retains every feedback image");
            selected=textures;
            write(encoder,textures,*discarded_seed,449);
            uploads.seal();
        }
        const auto command=at1VkEncoderFinish(encoder);
        need(command,"finish cancelled feedback attachment and copy commands");
        at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
    };
    const auto verify=[&](bool populate) {
        const auto encoder=at1VkBeginEncoding(g_device);
        const auto textures=images(encoder);
        need(textures==selected,"default feedback consumer reuses cancelled allocations");
        if(populate)write(encoder,textures,*seed,raw);
        std::array<At1VkDescriptorSetEntry,4> entries;
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entries[i].binding=i;}
        entries[0].textureView=textures[0];entries[1].textureView=textures[2];entries[2].textureView=textures[1];
        entries[3].buffer=sampled.get();entries[3].size=3*sizeof(unsigned);
        auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        descriptor.layout=layout.groups[0];descriptor.entries=entries.data();descriptor.entryCount=entries.size();
        const vulkan_test::Owned<At1VkDescriptorSet,at1VkDescriptorSetRelease> group(
            at1VkDeviceCreateDescriptorSet(g_device,&descriptor));
        need(bool(group),"bind feedback images through their real sampled-image contract");
        At1VkComputeDispatch dispatch{};
        dispatch.pipeline=pipeline.get();dispatch.sets[0]={group.get(),0,nullptr};
        dispatch.workgroups[0]=dispatch.workgroups[1]=dispatch.workgroups[2]=1;
        const At1VkComputeUse uses[]{
            {.image=textures[0]},{.image=textures[2]},{.image=textures[1]},{.buffer=sampled.get(),.writable=true}};
        at1VkEncoderDispatch(encoder,&dispatch,1,uses,std::size(uses));
        constexpr auto plane_bytes=width*height*sizeof(unsigned);
        const vulkan_test::Readback readback(g_device,3*sizeof(unsigned)+plane_bytes);
        at1VkEncoderCopyBufferToBuffer(encoder,sampled.get(),0,readback.get(),0,3*sizeof(unsigned));
        copy_planes(encoder,readback.get(),std::span(textures).last(1),width,height,1,3*sizeof(unsigned));
        submit(encoder);
        std::array<unsigned,3+width*height> pixels{};
        need(readback.read(sizeof pixels,pixels.data(),last_submission),"read all pooled feedback images");
        need(pixels[0]==ink && pixels[1]==ink && pixels[2]==raw &&
            std::ranges::all_of(std::span(pixels).subspan(3),[&](unsigned value){return value==raw;}),
            "feedback initialization survives cancellation while cancelled mutable writes stay unsubmitted");
    };
    cancel();verify(true);
    cancel();verify(false);
    std::puts("PASS replay feedback cancellation: color, depth, frozen source and Qmap integer retain exact submitted pixels.");
}

void pixels() {
    for (unsigned format:{PSMCT24,PSMCT32}) {
        initialize_material_motion(format);
        Layer leaf;leaf.z=200;leaf.blend=Blend::over;leaf.linear=true;
        leaf.alpha_test=true;leaf.alpha_fail=1;leaf.reference=96;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|0x434f56455200ull|(format<<4);
        leaf.texels={0x804d7391u+format,0x004d7391u+format,0x804d7391u+format,0x004d7391u+format};
        auto item=recipe(leaf,format,0x343400,PSMZ16);
        constexpr std::array<std::uint8_t,8> indices{1,1,2,2,1,1,2,2};
        std::array<unsigned,256> palette{};
        palette[1]=leaf.texels[0];palette[2]=leaf.texels[1];
        gpu::publish_image({{leaf.image,0,0},4,2,PSMT8H,indices});
        const auto publish_palette=[&] {
            gpu::publish_image({{leaf.image+1,0,0},256,1,PSMCT32,
                {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
        };
        publish_palette();
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        geometry->topology=scene_source::WorldTopology::strip;
        geometry->vertices[3]=geometry->vertices[4];
        geometry->vertices.resize(4);geometry->count=4;
        for (auto &vertex:geometry->vertices) {vertex.uv[0]*=4.f;vertex.uv[1]*=2.f;}
        using View=scene_source::WorldGeometry::VertexView;
        const auto rows=std::make_shared<View::Table>(geometry->vertices);
        const auto order=std::make_shared<scene_source::DeferredIndexOrder>(4,[] {
            return scene_source::DeferredIndexOrder::Order{0,1,2,3};
        });
        geometry->vertex_view=std::make_shared<View>(rows,true,0,4,false,nullptr,nullptr,order);
        geometry->vertices.clear();
        item.source.geometry=geometry;
        item.source.resource=scene_source::field_qmap_resource|0x343400ull;
        item.source.space=scene_source::WorldSpace::billboard;
        for (unsigned i=0;i<4;++i)item.source.source.camera.projection[i][i]=1024.f;
        item.source.palette_source={{leaf.image+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
        item.source.prim=(item.source.prim&~7u)|unsigned(scene_source::WorldTopology::strip)|256u;
        item.state.prim=item.source.prim;
        auto &context=item.state.ctx[0];
        context.tex0=(1ull<<14)|(std::uint64_t(PSMT8H)<<20)|(2ull<<26)|(1ull<<30)|(1ull<<34);
        // Alpha must be retained for zero-opacity source-over to be inert.
        // CT24 supplies that contract; CT32 explicitly masks its alpha lane.
        if(format==PSMCT32)context.frame|=0xff000000ull<<32;
        context.scissor=54ull|(63ull<<16)|(47ull<<48);

        AdmissionWork hidden_work;
        sampled_image_allocations=sampled_image_upload_bytes=0;
        std::shared_ptr<const WorldInstance> hidden;
        At1VkEncoder encoder{};
        {
            AdmissionMeasure measure(hidden_work);
            measure_sampled_images=true;
            hidden=queue(item);
            encoder=encode();
            flush_world_parameters();
            measure_sampled_images=false;
        }
        const auto blank=read_exact_planes(encoder,*SC.target().gen);
        oracle(blank,{},format,"visible mesh with empty opacity support preserves both attachments",0);
        need(std::ranges::all_of(blank.exact,[](auto value){return value==0;}),
            "empty opacity support preserves the raw depth plane");
        const auto &material=*hidden->material;
        need(material.qmap_support && material.qmap_support->count && material.texture &&
            !material.texture->texture && !material.buffer && !material.uniform_texel_buffer &&
            !hidden->mesh->storage && !hidden->mesh->indices,
            "nonempty asset support is resolved without admitting its out-of-scissor image, setup or geometry");
        need(!sampled_image_allocations && !sampled_image_upload_bytes &&
            !hidden_work.world_descriptors && !hidden_work.camera_descriptors &&
            !hidden_work.pipelines && !hidden_work.raster_materials,
            "empty raster coverage performs no image, descriptor or pipeline work");
        for (const auto label:{"world material descriptors","world pose parameters","world model parameters","world camera parameters"}) {
            const auto buffer=hidden_work.buffer(label);
            need(!buffer.allocations && !buffer.flush_bytes,"empty raster coverage admits no World parameter range");
        }
        for (const auto label:{"world geometry page","world topology indices"}) {
            const auto buffer=hidden_work.buffer(label);
            need(!buffer.allocations && !buffer.flush_bytes && !buffer.upload_bytes,
                "empty raster coverage admits no geometry or index range");
        }
        std::printf("World empty coverage: format=%u image_allocations=0 image_bytes=0 world_descriptors=0 camera_descriptors=0 parameter_bytes=0 geometry_bytes=0 pipelines=0\n",format);

        // A new lazy source snapshot can select the same ordered rows. The
        // material and its exact opacity footprint belong to that mesh, so
        // the transparent margin must still reject all downstream admission.
        item.source.geometry=std::make_shared<scene_source::WorldGeometry>(*geometry);
        ++item.source.frame;++item.source.source.camera.sample;
        AdmissionWork equivalent_work;
        sampled_image_allocations=sampled_image_upload_bytes=0;
        std::shared_ptr<const WorldInstance> equivalent;
        {
            AdmissionMeasure measure(equivalent_work);
            measure_sampled_images=true;
            equivalent=queue(item);
            encoder=encode();
            flush_world_parameters();
            measure_sampled_images=false;
        }
        const auto unchanged=read_exact_planes(encoder,*SC.target().gen);
        need(unchanged==blank,"equivalent Qmap publication preserves exact empty color and depth");
        need(equivalent->source.object.geometry!=hidden->source.object.geometry &&
             equivalent->mesh==hidden->mesh && equivalent->material==hidden->material,
             "equivalent Qmap snapshot retains its completed material and opacity proof");
        need(!sampled_image_allocations && !sampled_image_upload_bytes &&
             !equivalent_work.world_descriptors && !equivalent_work.camera_descriptors &&
             !equivalent_work.pipelines && !equivalent_work.raster_materials,
             "equivalent empty coverage performs no image, descriptor or pipeline work");
        for(const auto label:{"world material descriptors","world pose parameters","world model parameters",
                "world camera parameters","world geometry page","world topology indices"}) {
            const auto buffer=equivalent_work.buffer(label);
            need(!buffer.allocations && !buffer.flush_bytes && !buffer.upload_bytes,
                 "equivalent opacity support admits no parameters or geometry");
        }
        std::printf("World equivalent coverage: format=%u material=retained color_depth=exact image_bytes=0 parameter_bytes=0 geometry_bytes=0 pipelines=0\n",format);
        cancelled_prepared_image(hidden,leaf,format);

        // Geometry equivalence says nothing about whether the source may use
        // an authored opacity chart. Exercise each independent key input at
        // the production publication boundary before the visible pixel test.
        const auto admit_chart=[&](Recipe candidate) {
            const auto node=queue(candidate);
            submit(encode(true,background,false));
            return node;
        };
        need(equivalent->material->qmap_chart && equivalent->material->atlas_taps,
             "ordinary Qmap publication owns both authored chart proofs");
        auto other_kind=item;other_kind.source.source.kind=scene_source::actor_strip;
        const auto non_qmap=admit_chart(other_kind);
        need(non_qmap->mesh==equivalent->mesh && !non_qmap->material->qmap_chart && !non_qmap->material->atlas_taps,
             "source-kind change invalidates Qmap and atlas eligibility despite equal geometry");
        const auto restored=admit_chart(item);
        need(restored->mesh==equivalent->mesh && restored->material->qmap_chart && restored->material->atlas_taps,
             "returning Qmap source restores its own chart eligibility");
        auto programmed=item;programmed.source.program=pc_program_admission_test::model();
        const auto modeled=admit_chart(programmed);
        need(modeled->mesh==equivalent->mesh && !modeled->material->qmap_chart && !modeled->material->atlas_taps,
             "model program disables authored charts despite equal geometry");

        auto floor=item;
        auto fan=std::make_shared<scene_source::WorldGeometry>(*floor.source.geometry);
        fan->topology=scene_source::WorldTopology::fan;floor.source.geometry=fan;
        floor.source.space=scene_source::WorldSpace::world;
        floor.source.prim=(floor.source.prim&~7u)|unsigned(scene_source::WorldTopology::fan);
        floor.state.prim=floor.source.prim;
        const auto unclipped=admit_chart(floor);
        need(unclipped->material->atlas_taps.has_value(),"ordinary source fan owns an authored atlas proof");
        floor.source.floor_plane_count=1;floor.source.floor_planes[0]={0,0,1,-1};
        const auto clipped=admit_chart(floor);
        need(clipped->mesh==unclipped->mesh && !clipped->material->qmap_chart && !clipped->material->atlas_taps,
             "floor projection disables authored atlas proof despite equal geometry");
        const auto restored_after_floor=admit_chart(item);
        need(restored_after_floor->material->qmap_chart && restored_after_floor->material->atlas_taps,
             "returning unprojected Qmap restores both chart proofs");
        std::printf("World geometry chart guards: format=%u changed_kind=reject model=reject floor=reject restored=valid\n",format);

        // Retain camera endpoints of this exact image. The geometry moves
        // across the aperture while its source-owned opacity chart stays fixed.
        context.scissor=(63ull<<16)|(47ull<<48);
        std::shared_ptr<const WorldInstance> published;
        const auto endpoint=[&](unsigned picture,float offset) {
            scene_extent(width,height,width,height);
            screen_prefix(format,background,0);
            item.source.frame=picture;item.source.source.camera.sample=picture;
            item.source.source.camera.eye[0]=-offset;
            item.source.source.camera.view[3][0]=offset;
            published=queue(item);
            return seal_material_endpoint(picture);
        };
        sampled_image_allocations=sampled_image_upload_bytes=0;
        measure_sampled_images=true;
        const auto visible=endpoint(2,0);
        const auto visible_node=published;
        measure_sampled_images=false;
        oracle_columns(visible.pixels,leaf,PSMCT24,"later visibility admits the original Qmap image");
        need(!sampled_image_upload_bytes && material.texture->texture,
            "later source visibility reuses the image admitted by its cancelled visual consumer");
        const auto outside=endpoint(3,-48.f);
        const auto outside_node=published;
        oracle_columns(outside.pixels,leaf,PSMCT24,"camera moves opacity support beyond the output",-48.f);
        const auto output=material_sample_target(visible);
        // Author the test's zero-based camera curve from the selected leases.
        // Their real source history also contains the earlier narrow scissor;
        // that history uses publication timestamps, not these fixture times.
        const auto staging=make_gen(width,height,width,height);
        LOp opening{};opening.picture_layout=visible.motion.target->layout().generation;
        opening.motion_clear=std::array<std::uint8_t,4>{
            background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
        motion_begin_native(*staging,opening);
        auto sampled=*staging->motion;
        auto next=sampled;
        sampled.actions.emplace_back(OwnedScene::World{visible_node});
        next.actions.emplace_back(OwnedScene::World{outside_node});
        fixture_curve(sampled,next);
        const auto verify=[&](VisualFixturePhase phase) {
            const auto offset=-48.f*float(phase.offset_ns)/float(phase.span_ns);
            const auto recording=at1VkBeginEncoding(g_device);
            AdmissionWork work;
            sampled_image_allocations=sampled_image_upload_bytes=0;
            {
                AdmissionMeasure measure(work);
                measure_sampled_images=true;
                need(sampled.record_at(fixture_time(phase),recording,*output),"record retained coverage at an exact camera time");
                flush_world_parameters();
                measure_sampled_images=false;
            }
            const auto &prepared=std::get<OwnedScene::World>(sampled.actions.back()).object->preparation(false).prepared_native;
            need(prepared && prepared->ready,"retained camera sequence exercises the prepared World path");
            if(phase.offset_ns==phase.span_ns) {
                need(!sampled_image_allocations && !sampled_image_upload_bytes &&
                    !work.world_descriptors && !work.camera_descriptors && !work.pipelines && !work.raster_materials,
                    "empty prepared coverage performs no image, descriptor or pipeline work");
                for(const auto label:{"world material descriptors","world pose parameters","world model parameters","world camera parameters"}) {
                    const auto buffer=work.buffer(label);
                    need(!buffer.allocations && !buffer.flush_bytes,"empty prepared coverage admits no World parameter range");
                }
            }
            oracle_columns(read(recording,output->color(),output->depth()),leaf,PSMCT24,
                "prepared coverage starts from the original scissor at every camera",offset);
        };
        for (auto phase:std::array<VisualFixturePhase,5>{{{0,1},{1,1},{1,2},{1,1},{0,1}}})verify(phase);

        // Replacing and retiring the current publication cannot change either
        // retained endpoint's alpha support, sampled pixels or later admission.
        auto replacement=leaf;
        replacement.texels={0x805a2e47u+format,0x005a2e47u+format,0x805a2e47u+format,0x005a2e47u+format};
        palette[1]=replacement.texels[0];palette[2]=replacement.texels[1];
        publish_palette();
        const auto changed=endpoint(4,0);
        oracle_columns(changed.pixels,replacement,PSMCT24,"replacement owns its new sampled pixels");
        const std::array retired{leaf.image,leaf.image+1};
        gpu::retire_images(retired);
        hw::scene_world_retire_range(unsigned(item.source.resource),1);
        for (auto phase:std::array<VisualFixturePhase,3>{{{1,1},{0,1},{1,2}}})verify(phase);
        if(format==PSMCT32) {
            // The same RGB-inert margin has observable alpha when its mask
            // is removed. It must keep the original sampling and writes.
            gpu::publish_image({{leaf.image,0,0},4,2,PSMT8H,indices});
            palette[1]=0x80274165u;palette[2]=0x00274165u;publish_palette();
            context.frame&=~(0xff000000ull<<32);
            context.scissor=54ull|(63ull<<16)|(47ull<<48);
            item.source.source.camera.eye[0]=0;
            item.source.source.camera.view[3][0]=0;
            ++item.source.frame;++item.source.source.camera.sample;
            scene_extent(width,height,width,height);
            screen_prefix(format,background,0);
            sampled_image_upload_bytes=0;measure_sampled_images=true;
            queue(item);
            // Select the source output before obtaining its attachments. The
            // publication can replace the target generation during encoding.
            const auto recording=encode();
            const auto alpha=read(recording,SC.target().gen->color,SC.target().gen->depth);
            measure_sampled_images=false;
            auto observable=leaf;observable.texels={palette[1],palette[2],palette[1],palette[2]};
            oracle_columns(alpha,observable,PSMCT32,"unmasked transparent samples still write source alpha",0,54);
            need(sampled_image_upload_bytes==qmap_mip_bytes && alpha.color!=blank.color,
                "observable zero-opacity alpha retains real image admission and output writes");
        }
    }
    cancelled_feedback_pool();
    std::puts("PASS exact Qmap coverage admits GPU resources only after nonempty samples and survives camera, palette and owner changes.");
}
} // namespace pc_coverage_admission_test
