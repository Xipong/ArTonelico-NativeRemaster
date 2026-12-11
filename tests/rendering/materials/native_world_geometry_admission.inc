// Geometry publication selects immutable CPU owners. Only actual raster and
// sampled UV readers admit GPU ranges, including after author retirement.
namespace pc_geometry_admission_test {
using namespace pc_material_test;

void no_geometry_work(const AdmissionWork &work,const char *reason) {
    for(const auto label:{"world geometry page","world topology indices"}) {
        const auto value=work.buffer(label);
        need(!value.allocations && !value.flush_bytes && !value.upload_bytes,reason);
    }
}

std::shared_ptr<scene_source::WorldGeometry> ordered_geometry(
        const scene_source::WorldGeometry &source,float normal_weight) {
    auto geometry=std::make_shared<scene_source::WorldGeometry>(source);
    using View=scene_source::WorldGeometry::VertexView;
    auto table=std::make_shared<View::Table>();
    for(unsigned i=0;i<source.count;++i)table->push_back(source.vertex(i));
    const auto count=source.count;
    auto order=std::make_shared<scene_source::DeferredIndexOrder>(count,[count] {
        scene_source::DeferredIndexOrder::Order result(count);
        std::iota(result.begin(),result.end(),0u);
        return result;
    });
    geometry->vertex_view=std::make_shared<View>(table,true,0,count,false,nullptr,nullptr,order);
    geometry->vertices.clear();
    geometry->normal_plan=scene_source::WorldNormalPrefixPlan::explicit_rows(
        std::vector<scene_source::WorldNormalPrefix>(count,{0.f,{normal_weight,0,0,0}}));
    return geometry;
}

Recipe skinned(Layer layer,unsigned format,unsigned resource) {
    auto item=pc_program_admission_test::modeled(layer,format,resource);
    auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
    for(auto &vertex:geometry->vertices) {
        vertex.local[3]=.5f;vertex.normal={1,0,0,0};vertex.q=vertex.uv_w=0;
    }
    item.source.geometry=ordered_geometry(*geometry,1.f);
    auto model=std::make_shared<scene_source::WorldModelState>(*item.source.program);
    model->program=5;model->normal={};
    model->lights[0]={1,0,0,0};model->light_color[0]={1,1,1,0};
    auto skin=std::make_shared<scene_source::WorldSkin>();
    skin->matrices[0]=identity;model->skin=std::move(skin);
    item.source.program=std::move(model);
    return item;
}

std::size_t packed_bytes(const scene_source::WorldGeometry &geometry,bool normals=false) {
    const WorldMeshPack mesh(geometry);
    const WorldSkinPrefixPack prefix(geometry,mesh.traits.source_count);
    return 4*(mesh.size()+(normals ? prefix.size() : 0));
}

void invisible_and_first_visible() {
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=7;leaf.w=24;leaf.z=200;leaf.color=0x80624b35u;
        leaf.alpha_test=true;leaf.alpha_fail=0;leaf.reference=64;
        auto item=pc_program_admission_test::modeled(leaf,format,0x47454f01);
        item.source.tint=0x20808080u;
        AdmissionWork work;AdmissionMeasure measure(work);
        const auto hidden=queue(item);
        need(!hidden->mesh->storage && !hidden->mesh->indices,
             "publication retains numerical mesh metadata without GPU geometry");
        no_geometry_work(work,"source publication performs no geometry or topology work");
        auto recording=encode();
        oracle(read(recording,SC.target().gen->color,SC.target().gen->depth),{},format,
               "all-fail geometry preserves the submitted background");
        no_geometry_work(work,"zero-pass material never admits its mesh");

        item.source.tint=0x80808080u;item.source.model[3][0]=256.f;
        ++item.source.frame;++item.source.source.camera.sample;
        const auto outside=queue(item);
        recording=encode();
        oracle(read(recording,SC.target().gen->color,SC.target().gen->depth),{},format,
               "offscreen model preserves color and depth");
        need(outside->mesh==hidden->mesh && !outside->mesh->storage,
             "later culled pose shares the still-unpublished mesh");
        no_geometry_work(work,"offscreen geometry performs no GPU admission");

        item.source.model=identity;++item.source.frame;++item.source.source.camera.sample;
        const auto visible=queue(item);
        recording=encode();
        oracle(read(recording,SC.target().gen->color,SC.target().gen->depth),std::span(&leaf,1),format,
               "first visible pose reads the original immutable geometry");
        const auto bytes=packed_bytes(*item.source.geometry);
        need(visible->mesh==hidden->mesh && visible->mesh->storage && visible->mesh->indices &&
             work.buffer("world geometry page").upload_bytes==bytes &&
             work.buffer("world geometry page").uploads==1,
             "first raster consumer uploads exactly one packed mesh");
        const auto topology=work.buffer("world topology indices");
        need(topology.allocations==1 && topology.flush_bytes==4*std::bit_ceil(visible->mesh->count),
             "first raster consumer admits one topology stream");
        item.source.model[3][0]=5.f;++item.source.frame;++item.source.source.camera.sample;
        queue(item);recording=encode();
        auto moved=leaf;moved.x+=5.f;
        oracle(read(recording,SC.target().gen->color,SC.target().gen->depth),std::span(&moved,1),format,
               "shared geometry follows the later pose");
        need(work.buffer("world geometry page").upload_bytes==bytes &&
             work.buffer("world topology indices").flush_bytes==topology.flush_bytes,
             "later visible source performs no duplicate mesh or topology upload");
        std::printf("World geometry admission: format=%u publication_bytes=0 rejected_bytes=0 first_mesh_bytes=%zu repeat_bytes=0\n",format,bytes);
    }
}

void retained_and_cancelled() {
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=5;leaf.w=24;leaf.z=180;leaf.color=0x80604820u;
        auto item=skinned(leaf,format,0x47454f02);
        const auto staging=make_gen(width,height,width,height);
        LOp opening{};opening.picture_layout=0x47454f02;
        opening.motion_clear=std::array<std::uint8_t,4>{
            background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
        motion_begin_native(*staging,opening);
        auto older=*staging->motion->native,aliased=older,newer=older;
        const auto first=queue(item);older.actions.emplace_back(OwnedScene::World{first});
        auto other_normals=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        other_normals->normal_plan=scene_source::WorldNormalPrefixPlan::explicit_rows(
            std::vector<scene_source::WorldNormalPrefix>(other_normals->count,{0.f,{.25f,0,0,0}}));
        ++other_normals->revision;item.source.geometry=std::move(other_normals);
        ++item.source.frame;++item.source.source.camera.sample;
        const auto second=queue(item);aliased.actions.emplace_back(OwnedScene::World{second});
        auto shifted=leaf;shifted.x+=12.f;
        auto replacement=skinned(shifted,format,unsigned(item.source.resource));
        replacement.source.frame=3;replacement.source.source.camera.sample=3;
        const auto third=queue(replacement);newer.actions.emplace_back(OwnedScene::World{third});
        need(first->mesh==second->mesh && first->mesh!=third->mesh &&
             first->source.object.geometry!=second->source.object.geometry &&
             first->skin_prefix!=second->skin_prefix,
             "ordered vertex-equivalent sources share a mesh but select their own normal histories");
        const auto first_bytes=packed_bytes(*first->source.object.geometry,true);
        const auto prefix_bytes=first_bytes-packed_bytes(*first->source.object.geometry);
        need(!first->mesh->storage && !third->mesh->storage &&
             !first->skin_prefix->storage && !second->skin_prefix->storage,
             "retained CPU geometry and normal selections remain unallocated before a reader");
        // Keep every delayed consumer alive while admission moves far beyond
        // its small recycling cache. Old mesh, camera and normal choices
        // below must remain usable after cancellation and author retirement.
        std::vector<std::shared_ptr<const WorldInstance>> backlog;
        backlog.reserve(530);
        for(unsigned i=0;i<530;++i) {
            replacement.source.frame=4+i;replacement.source.source.camera.sample=4+i;
            replacement.source.source.camera.view[3][0]=float(i%7);
            replacement.source.model[3][0]=float(i%5);
            backlog.push_back(queue(replacement));
        }
        scene_world_retire_range(unsigned(item.source.resource),1);
        item.source.geometry.reset();item.source.program.reset();
        replacement.source.geometry.reset();replacement.source.program.reset();
        const auto target=::at1::vulkan_scene::VisualTarget::retain(
            {opening.picture_layout,width,height},staging->id,staging->color,staging->depth,0xffffffu);
        need(bool(target),"retain geometry admission output");
        const auto initial=at1VkBeginEncoding(g_device);clear(initial,*staging);
        const auto untouched=read(initial,target->color(),target->depth());

        AdmissionWork work;AdmissionMeasure measure(work);
        ::at1::vulkan::UploadStream private_uploads(g_device);
        const auto cancelled=at1VkBeginDeferredEncoding(g_device);
        need(cancelled && at1VkEncoderSealPendingUploads(cancelled),"seal source uploads before cancelled geometry reader");
        {
            auto uploads=private_uploads.record(cancelled);
            need(older.record_at(0,cancelled,*target),"record first geometry admission on a private visual stream");
            uploads.seal();
        }
        at1VkEncoderRelease(cancelled);
        need(work.buffer("world geometry page").upload_bytes==first_bytes &&
             work.buffer("world geometry page").uploads==1,
             "cancelled first consumer batches its mesh and normal prefix into one page upload");
        need(read(at1VkBeginEncoding(g_device),target->color(),target->depth())==untouched,
             "cancelled geometry consumer writes no output");
        const auto render=[&](const OwnedScene &scene,const Layer &expected) {
            const auto encoder=at1VkBeginEncoding(g_device);
            need(scene.record(0,encoder,*target,staging.get()),"record retired geometry on the physical default stream");
            oracle(read(encoder,target->color(),target->depth()),std::span(&expected,1),format,
                   "retained mesh and selected normal history preserve exact pixels after cancellation");
        };
        render(older,leaf);
        need(work.buffer("world geometry page").upload_bytes==first_bytes,
             "physical reader reuses geometry admitted by cancelled visual work");
        auto dimmed=leaf;dimmed.color=0x803c2d14u; // (0.5 + 0.5*0.25) times authored RGB
        render(aliased,dimmed);
        need(work.buffer("world geometry page").upload_bytes==first_bytes+prefix_bytes,
             "vertex-equivalent source admits only its distinct selected normal prefix");
        render(newer,shifted);render(older,leaf);render(aliased,dimmed);
        need(work.buffer("world geometry page").upload_bytes==2*first_bytes+prefix_bytes &&
             work.buffer("world geometry page").uploads==3,
             "retained old and replacement geometry upload each selected range only once");
        std::printf("World retained geometry: format=%u backlog=%zu private_cancel_bytes=%zu physical_repeat_bytes=0 alias_prefix_bytes=%zu replacement_bytes=%zu\n",
                    format,backlog.size(),first_bytes,prefix_bytes,first_bytes);
    }
}

void uv_without_raster() {
    initialize(PSMCT32);
    Layer leaf;leaf.color=0x80604820u;
    auto item=skinned(leaf,PSMCT32,0x47454f03);
    struct Pose final : scene_source::WorldAnimation {
        bool sample(std::int64_t,unsigned,scene_source::Matrix &world,scene_source::Matrix &normal) const override {
            world=identity;world[3][0]=3.f;normal={};return true;
        }
    };
    auto first=std::make_shared<scene_source::WorldUvExpression>();
    first->kind=scene_source::WorldUvExpression::Kind::color;first->frame=1;
    first->resource=item.source.resource;first->lifetime=item.source.lifetime;
    first->geometry=item.source.geometry;first->program=item.source.program;
    first->model=identity;first->camera=item.source.source.camera;first->animation=std::make_shared<Pose>();
    auto second=std::make_shared<scene_source::WorldUvExpression>(*first);
    auto geometry=std::make_shared<scene_source::WorldGeometry>(*first->geometry);
    geometry->normal_plan=scene_source::WorldNormalPrefixPlan::explicit_rows(
        std::vector<scene_source::WorldNormalPrefix>(geometry->count,{0.f,{.25f,0,0,0}}));
    second->geometry=std::move(geometry);
    const std::array values{std::make_shared<scene_source::WorldUvValue>(first,1),
                            std::make_shared<scene_source::WorldUvValue>(second,1)};
    AdmissionWork work;AdmissionMeasure measure(work);
    for(const auto &value:values)resolve_world_uv_value(value);
    no_geometry_work(work,"authored UV endpoints need no geometry residency");
    const vulkan_test::Readback readback(g_device,16);
    const auto encoder=at1VkBeginDeferredEncoding(g_device);
    need(encoder && at1VkEncoderSealPendingUploads(encoder),"seal source UV values before visual compute");
    WorldUvSamples samples;
    {
        // The scene recorder keeps one geometry reader scope across all of
        // its UV and raster consumers. Nested UV evaluation must preserve it.
        WorldGeometryReads geometry_reads(encoder);
        for(unsigned i=0;i<values.size();++i) {
            const auto sampled=sample_world_uv_value(encoder,values[i],1,samples,{});
            need(sampled && sampled!=retained_world_uv_value(values[i]),"changed UV animation executes the real compute consumer");
            at1VkEncoderCopyBufferToBuffer(encoder,sampled->value.slice.buffer,sampled->value.slice.offset,
                                          readback.get(),i*8,8);
        }
        geometry_reads.finish();
    }
    const auto mesh_bytes=packed_bytes(*first->geometry);
    const auto prefix_bytes=packed_bytes(*first->geometry,true)-mesh_bytes;
    need(work.buffer("world geometry page").upload_bytes==mesh_bytes+2*prefix_bytes &&
         work.buffer("world geometry page").uploads==1,
         "UV-only sources batch shared geometry and distinct normal prefixes into one page upload");
    const auto topology=work.buffer("world topology indices");
    need(!topology.allocations && !topology.flush_bytes && !topology.upload_bytes,
         "UV-only readers allocate no raster topology stream");
    submit(encoder);
    std::array<unsigned,4> observed{};
    need(readback.read(sizeof observed,observed.data(),last_submission),"read sampled UV color words");
    need(observed==std::array<unsigned,4>{32,72,20,45},
         "UV compute uses each expression's selected normal history despite a shared mesh source");
    std::printf("World UV-only geometry: mesh_bytes=%zu selected_prefix_bytes=%zu topology_bytes=0 color_words=32,72,20,45\n",
                mesh_bytes,2*prefix_bytes);
}

void equivalent_publications() {
    namespace visual=at1::vulkan_scene;
    for(unsigned format:{PSMCT24,PSMCT32})for(bool skin:{false,true}) {
        initialize(format);
        Layer leaf;leaf.x=7;leaf.y=9;leaf.w=18;leaf.h=20;leaf.z=180;leaf.color=0x80604820u;
        auto item=skin ? skinned(leaf,format,0x47454f04) :
            pc_program_admission_test::modeled(leaf,format,0x47454f04);
        if(!skin)item.source.geometry=ordered_geometry(*item.source.geometry,1.f);
        const auto make_scene=[&](const std::shared_ptr<const WorldInstance> &node) {
            auto scene=std::make_shared<OwnedScene>();
            scene->device=g_device;scene->continuity=0x47454f04;
            scene->width=scene->logical_w=width;scene->height=scene->logical_h=height;
            scene->projection=1.f;
            scene->clear={std::uint8_t(background),std::uint8_t(background>>8),
                std::uint8_t(background>>16),std::uint8_t(background>>24)};
            scene->actions.emplace_back(OwnedScene::World{node});
            return scene;
        };
        const auto first=queue(item);
        const auto older=make_scene(first);
        submit(encode(true,background,false));
        const auto surface=make_gen(width,height,width,height);
        const auto target=visual::VisualTarget::retain({0x47454f04,width,height},surface->id,
            surface->color,surface->depth,0xffffffu);
        const auto record=[&](const OwnedScene &scene,const Layer &expected) {
            const auto encoder=at1VkBeginEncoding(g_device);
            need(scene.record_at(0,encoder,*target),"record equivalent geometry publication");
            const auto *paint=scene.paint_for(*target);
            need(paint && paint->planes,"equivalent geometry owns its selected depth");
            auto &depth=*paint->planes->depth_owner;
            depth.ensure_integer(encoder,width,height,target->depth());
            auto pixels=read(encoder,target->color(),target->depth(),width,height,depth.integer);
            oracle(pixels,std::span(&expected,1),format,"equivalent geometry publication pixels");
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
                need(pixels.exact[y*width+x]==unsigned(reference_pixel(std::span(&expected,1),format,x+.5f,y+.5f).z),
                     "equivalent geometry keeps exact raw depth");
            scene.recording_submitted(*target);
            return pixels;
        };
        const auto original=record(*older,leaf);
        auto equivalent=ordered_geometry(*item.source.geometry,1.f);
        equivalent->normal_plan=item.source.geometry->normal_plan;
        ++equivalent->revision;item.source.geometry=std::move(equivalent);
        ++item.source.frame;++item.source.source.camera.sample;
        const auto second=queue(item);
        const auto newer=make_scene(second);
        submit(encode(true,background,false));
        need(first->source.object.geometry!=second->source.object.geometry && first->mesh==second->mesh &&
             first->material==second->material && first->skin_prefix==second->skin_prefix,
             "distinct ordered geometry publications retain one proven raster resource");
        need(newer->reuse_recording(*older,*target,0).has_value(),
             "equivalent ordered geometry retains the completed image proof");
        need(record(*newer,leaf)==original,"equivalent geometry agrees with complete raster color and depth");

        if(skin) {
            auto normals=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            normals->normal_plan=scene_source::WorldNormalPrefixPlan::explicit_rows(
                std::vector<scene_source::WorldNormalPrefix>(normals->count,{0.f,{.25f,0,0,0}}));
            ++normals->revision;item.source.geometry=std::move(normals);
            ++item.source.frame;++item.source.source.camera.sample;
            const auto selected=queue(item);
            const auto changed=make_scene(selected);
            submit(encode(true,background,false));
            need(selected->mesh==second->mesh && selected->skin_prefix!=second->skin_prefix,
                 "changed normal history shares only the ordered vertex allocation");
            need(!changed->reuse_recording(*newer,*target,0),"changed normal prefix rejects completed pixels");
            auto dimmed=leaf;dimmed.color=0x803c2d14u; // (0.5 + 0.5*0.25) times authored RGB
            record(*changed,dimmed);
            record(*newer,leaf);
        }

        auto moved=leaf;moved.x+=5.f;
        auto replacement=skin ? skinned(moved,format,unsigned(item.source.resource)) :
            pc_program_admission_test::modeled(moved,format,unsigned(item.source.resource));
        if(!skin)replacement.source.geometry=ordered_geometry(*replacement.source.geometry,1.f);
        replacement.source.frame=3;replacement.source.source.camera.sample=3;
        const auto changed=make_scene(queue(replacement));
        submit(encode(true,background,false));
        need(!changed->reuse_recording(*newer,*target,0),"changed ordered vertices reject completed pixels");
        record(*changed,moved);
        need(!older->reuse_recording(*changed,*target,0),"old geometry cannot reuse a moved mesh result");
        need(record(*older,leaf)==original,"delayed geometry remains exact after a changed publication");
        std::printf("World geometry equivalence: format=%u skin=%u new_snapshot=hit changed_vertices=reject changed_normals=reject old_new_old=exact\n",format,unsigned(skin));
    }
}

void pooled_equivalent_publications() {
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=7;leaf.y=9;leaf.w=18;leaf.h=20;leaf.z=180;leaf.color=0x80604820u;
        auto item=recipe(leaf,format,0x47454f06);
        item.source.geometry=ordered_geometry(*item.source.geometry,1.f);
        auto node=queue(item);
        const auto original=read_exact_planes(encode(),*SC.target().gen);
        oracle(original,std::span(&leaf,1),format,"pooled geometry original pixels");
        const auto &prepared=node->preparation(true);
        need(!prepared.pending_source_pose &&
             prepared.prepared_native && prepared.prepared_native->ready,
             "first physical consumer completes pose and native paint preparation");
        const auto native=prepared.prepared_native;
        const auto slice=prepared.uniform.slice;
        const auto address=node.get();
        scene_visual_reset();
        need(node.use_count()==1,"completed publication can return after its last consumer");
        node.reset();
        auto equivalent=ordered_geometry(*item.source.geometry,1.f);
        equivalent->normal_plan=item.source.geometry->normal_plan;
        ++equivalent->revision;item.source.geometry=std::move(equivalent);
        ++item.source.frame;++item.source.source.camera.sample;
        node=queue(item);
        const auto &reused=node->preparation(true);
        need(node.get()==address && !reused.pending_source_pose &&
             reused.prepared_native==native && native->ready,
             "equivalent geometry keeps the pooled pose and native paint completion");
        const auto unchanged=read_exact_planes(encode(),*SC.target().gen);
        need(unchanged==original && reused.uniform.slice.buffer==slice.buffer && reused.uniform.slice.offset==slice.offset,
             "pooled completion reuse keeps exact color, raw depth, raster depth and uniform bytes");

        scene_visual_reset();node.reset();
        item.source.model[3][0]=5.f;
        ++item.source.frame;++item.source.source.camera.sample;
        node=queue(item);
        need(node->preparation(true).pending_source_pose && !native->ready,
             "real pose change invalidates a pooled completed paint");
        auto moved=leaf;moved.x+=5.f;
        oracle(read_exact_planes(encode(),*SC.target().gen),std::span(&moved,1),format,
               "pooled changed pose selects new projected pixels");
        std::printf("World pooled geometry: format=%u equivalent_pose=retained native_paint=retained color_depth=exact changed_pose=reject\n",format);
    }
}

void normal_history_events() {
    namespace visual=at1::vulkan_scene;
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=7;leaf.y=9;leaf.w=18;leaf.h=20;leaf.z=180;leaf.color=0x80604820u;
        auto item=skinned(leaf,format,0x47454f05);
        const auto make_scene=[&](const std::shared_ptr<const WorldInstance> &node,std::int64_t time) {
            auto scene=std::make_shared<OwnedScene>();
            scene->device=g_device;scene->continuity=0x47454f05;
            scene->width=scene->logical_w=width;scene->height=scene->logical_h=height;
            scene->projection=1.f;
            scene->clear={std::uint8_t(background),std::uint8_t(background>>8),
                std::uint8_t(background>>16),std::uint8_t(background>>24)};
            scene->actions.emplace_back(OwnedScene::World{node});
            scene->publish_events(time);
            return scene;
        };
        const auto first=queue(item);
        submit(encode(true,background,false));
        const auto older=make_scene(first,0);
        const auto surface=make_gen(width,height,width,height);
        const auto target=visual::VisualTarget::retain({0x47454f05,width,height},surface->id,
            surface->color,surface->depth,0xffffffu);
        const auto record=[&](const OwnedScene &scene,std::int64_t time,const Layer &expected) {
            const auto encoder=at1VkBeginEncoding(g_device);
            need(scene.record_at(time,encoder,*target),"record normal history event");
            const auto *paint=scene.paint_for(*target);
            need(paint && paint->planes,"normal event owns its selected depth");
            auto &depth=*paint->planes->depth_owner;
            depth.ensure_integer(encoder,width,height,target->depth());
            auto pixels=read(encoder,target->color(),target->depth(),width,height,depth.integer);
            oracle(pixels,std::span(&expected,1),format,"live normal history activation pixels");
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
                need(pixels.exact[y*width+x]==unsigned(reference_pixel(std::span(&expected,1),format,x+.5f,y+.5f).z),
                     "normal event preserves exact raw depth");
            scene.recording_submitted(*target);
            return pixels;
        };
        const auto original=record(*older,0,leaf);
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        geometry->normal_plan=scene_source::WorldNormalPrefixPlan::explicit_rows(
            std::vector<scene_source::WorldNormalPrefix>(geometry->count,{0.f,{.25f,0,0,0}}));
        ++geometry->revision;item.source.geometry=std::move(geometry);
        ++item.source.frame;++item.source.source.camera.sample;
        const auto second=queue(item);
        submit(encode(true,background,false));
        const auto newer=make_scene(second,10);
        need(first->mesh==second->mesh && first->material==second->material && first->skin_prefix!=second->skin_prefix,
             "normal update is independent of the shared base geometry and material");
        need(record(*newer,9,leaf)==original,"new publication keeps the old prefix before its exact activation");
        auto dimmed=leaf;dimmed.color=0x803c2d14u;
        const auto changed=record(*newer,10,dimmed);
        need(changed!=original && record(*newer,11,dimmed)==changed,
             "new prefix becomes visible at activation and remains selected afterwards");
        need(record(*older,11,leaf)==original,"retained older scene owns its original normal prefix");
        need(record(*newer,9,leaf)==original && record(*newer,10,dimmed)==changed,
             "out-of-order visual samples retain both normal histories");
        std::printf("World normal events: format=%u before=original at=updated after=updated retained_old=exact\n",format);
    }
}

void pixels() {
    invisible_and_first_visible();
    retained_and_cancelled();
    uv_without_raster();
    equivalent_publications();
    pooled_equivalent_publications();
    normal_history_events();
    std::puts("PASS lazy World geometry: empty consumers, retained source revisions, private cancellation and UV-only normal selections preserve actual GPU output.");
}
} // namespace pc_geometry_admission_test
