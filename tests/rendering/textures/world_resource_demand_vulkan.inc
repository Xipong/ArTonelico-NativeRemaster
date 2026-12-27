// Source admission, prefix observation and sampled raster share one immutable
// resource. Verify the Vulkan work and the resulting pixels in the same run.
namespace pc_material_test {
enum class DemandSource { rgba,indexed,replacement };

void world_publication_reuse() {
    // Use numbered meshes to observe which publication owns each key. An
    // old frame retains its original mesh through replacement and retirement.
    using Key=SceneWork::WorldResourceKey;
    using Cache=WorldMeshCache<Key,unsigned,unsigned,SceneWork::WorldHash>;
    Cache first,other;
    Cache::Cursor cursor;
    const auto source=std::make_shared<const unsigned>(1),revision=std::make_shared<const unsigned>(2);
    const auto read=[](Cache &cache,Key key,const auto &geometry,Cache::Cursor *hint) {
        return cache.get(key,geometry,[&] {return std::make_shared<const unsigned>(*geometry);},
                         [](unsigned a,unsigned b){return a==b;},hint);
    };
    constexpr Key key{1,2,3};
    const auto original=read(first,key,source,&cursor);
    for(unsigned i=4;i<2048;++i)read(first,{1,i,3},revision,nullptr);
    need(read(first,key,source,&cursor)==original,"rehash preserves active World leases");
    const auto replacement=read(first,key,revision,nullptr);
    need(read(first,key,revision,&cursor)==replacement && *replacement==2 && *original==1,
         "another instance's geometry revision replaces only the selected World lease");
    const auto separate=read(other,key,revision,&cursor);
    need(separate!=replacement,"one owner's publication cannot be borrowed by another cache");
    read(other,{1,2,4},source,&cursor);
    need(read(other,key,revision,&cursor)==separate,"geometry variants retain independent leases");
    other.erase_if([](Key k){return k.variant==3;});
    const auto renewed=read(other,key,revision,&cursor);
    need(renewed!=separate,"a retired resource does not resurrect a captured mesh");
    other.clear();
    need(read(other,key,revision,&cursor)!=renewed,"source reset invalidates all World leases");

    SceneWork::WorldPublications world;
    const auto publish=[&](SceneWork::WorldKey id,unsigned prior,unsigned resource) {
        auto *entry=world.find(id);
        need(prior ? entry && entry->second.resource==prior : !entry,
             "reordered World publication must resolve its own instance and lifetime");
        world.publish_resource(world.admit(id,entry),resource);
    };
    publish({1,1},0,11);publish({1,2},0,22);
    for(unsigned i=3;i<256;++i)publish({1,i},0,100+i);
    publish({1,1},11,11);publish({1,2},22,23);
    publish({1,1},11,11);publish({2,2},0,42);
    publish({1,1},11,12);publish({2,2},42,43);publish({2,2},43,44);
    const WorldRetirements release{44,1};
    world.retire(WorldRetirementLookup(release));
    publish({1,1},12,12);publish({2,2},0,45);publish({1,2},23,23);
    world.clear();
    publish({1,1},0,22);
}

void world_retirement_boundaries() {
    // A selected field, a not-yet-selected composition and an unrelated
    // object in the gap between frees must keep separate visibility windows.
    const auto make=[](unsigned resource,unsigned instance) {
        auto node=std::make_shared<WorldInstance>();
        node->source.object.resource=resource;
        node->source.object.instance=instance;
        node->source.object.birth_time={7,10};
        return OwnedScene::World{node};
    };
    auto scene=std::make_shared<OwnedScene>();
    scene->actions.emplace_back(make(200,20));
    scene->actions.emplace_back(make(150,30));
    LV.visual_compositions.push_back(scene);
    auto [field,added]=LV.visual_roster.emplace(SceneWork::WorldKey{7,10},
        SceneWork::VisualRosterEntry{make(100,10)});
    need(added,"fresh roster key");
    auto &active=field->second.world;
    active.initialize_lifetime();
    const auto sealed=active;
    WorldRetirements batch{100,2,{8,12}}; // a different visual epoch
    batch.append(20,1,{7,60}); // composition-only instance
    batch.append(99,2,{7,40});
    batch.append(100,1,{7,50}); // overlap cannot postpone an explicit end
    batch.append(149,1,{7,20}); // exclusive end, outside the adjacent object
    batch.append(UINT32_MAX-1,4,{7,15});
    const WorldRetirementLookup lookup(batch);
    need(lookup.contains(UINT32_MAX) && !lookup.contains(0),"release extending past 32 bits never wraps");
    scene_world_retire(lookup);
    const auto &pending=std::get<OwnedScene::World>(scene->actions[0]);
    const auto &gap=std::get<OwnedScene::World>(scene->actions[1]);
    need(sealed.select(39).node && !sealed.select(40).node && sealed.select(40,true).node,
         "sealing keeps the authored field while interpolation observes its exact retirement");
    need(pending.select(59).node && !pending.select(60).node && gap.select(60).node,
         "unpublished compositions retain their own instance boundaries and live holes");
    LV.visual_roster.erase(field);
    LV.visual_compositions.pop_back();
}

void world_resource_demand() {
    world_publication_reuse();
    world_retirement_boundaries();
    using Work=world_resource_probe::Work;
    constexpr auto image_bytes=(2*2+1*1)*sizeof(std::uint32_t);
    constexpr auto first_image=at1_tim2_transfer::kNativeSourceBit|0x44454d4100ull;
    unsigned serial=0;
    const auto report=[](const char *family,const char *phase,Work work) {
        std::printf("WORLD_RESOURCE family=%s phase=%s images=%llu uploads=%llu bytes=%llu\n",
            family,phase,static_cast<unsigned long long>(work.images),
            static_cast<unsigned long long>(work.uploads),static_cast<unsigned long long>(work.bytes));
    };
    const auto require_idle=[](Work work,const char *message) {
        need(work==Work{},message);
    };
    const auto build=[&](DemandSource kind,Layer layer,unsigned id) {
        auto item=recipe(layer,PSMCT24,id,PSMZ16);
        if(kind==DemandSource::indexed) {
            constexpr std::array<std::uint8_t,4> indices{0,1,2,3};
            gpu::publish_image({{layer.image,0,0},2,2,PSMT8,indices});
            std::array<unsigned,256> palette{};
            std::ranges::copy(layer.texels,palette.begin());
            gpu::publish_image({{layer.image+1,0,0},256,1,PSMCT32,
                {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
            item.state.ctx[0].tex0=(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(1ull<<26)|(1ull<<30)|(1ull<<34);
            item.source.palette_source={{layer.image+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
        }
        return item;
    };
    const auto admit=[&](Recipe &item,DemandSource kind) {
        auto node=queue(item);
        if(kind==DemandSource::replacement) {
            auto image=std::make_shared<at1::hd::Image>();
            image->width=image->height=2;image->format=4;
            image->blocks=std::vector<std::uint32_t>(item.layer.texels.begin(),item.layer.texels.end());
            auto draw=node->source;
            draw.object.instance+=0x100000;
            draw.replacement=gpu::hd_replacement(image,0,0,2,2);
            scene_world_draw(std::move(draw));
            need(!LV.ops.empty() && LV.ops.back().world,"publish replacement through the World source owner");
            node=LV.ops.back().world;
        }
        return node;
    };
    const auto observe=[&](const std::shared_ptr<const WorldInstance> &node,Gen &target) {
        const auto outside=[](const auto &,const auto &) {return false;};
        OwnedScene scene;scene.actions.emplace_back(OwnedScene::World{node});
        OwnedScene::Execution execution(scene,0);
        visual_state::SceneSampleScope scope(*execution.sampler);
        const auto operand=physical_world_operand(execution,0,target,outside);
        need(bool(operand) && operand->texture,"prefix observation retains the sampled resource identity");
    };
    const auto record=[&](At1VkEncoder encoder,const WorldInstance &node,Gen &target) {
        SceneRenderPass pass;
        SceneBindings bindings;
        VisualWorldUploads uploads(g_device,encoder,0);
        const auto &author=node.source.object;
        need(record_world_instance(encoder,pass,bindings,node,SampledWorld{author,author,author.source.camera},
            target,target.color,target.depth,false,world_model_uniform({author,author.source.camera}),uploads),
            "record the demanded World texture");
        need(pass.finish(),"finish demanded World texture draw");
    };
    const auto painted=[&](const WorldInstance &node,Gen &target,const Layer &expected,const char *label) {
        const auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,target);
        record(encoder,node,target);
        const auto pixels=read_exact_planes(encoder,target);
        const std::array layers{expected};
        oracle(pixels,layers,PSMCT24,label,0);
        need(pixels.exact.size()==width*height,"read the integer depth plane");
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
            need(pixels.exact[y*width+x]==unsigned(reference_pixel(layers,PSMCT24,x+.5f,y+.5f).z),
                 "demanded texture preserves exact R32 depth");
        return pixels;
    };
    for(auto kind:{DemandSource::rgba,DemandSource::indexed,DemandSource::replacement}) {
        const auto *family=kind==DemandSource::rgba ? "rgba" : kind==DemandSource::indexed ? "indexed" : "replacement";
        initialize(PSMCT24,width,height,PSMZ16);
        auto target=make_gen(width,height,width,height);
        {
            world_resource_probe::Scope probe;
            // These sources are superseded before a visible consumer. The
            // production prefix probe still needs their exact opacity proof.
            for(unsigned i=0;i<8;++i) {
                Layer rejected;rejected.image=first_image+(++serial)*4;
                rejected.texels={0x80302210u+i,0x80604032u+i,0x80204630u+i,0x80403260u+i};
                rejected.alpha_test=true;rejected.reference=200;
                auto item=build(kind,rejected,serial);
                const auto node=admit(item,kind);
                if(i==0)report(family,"admission",probe.work);
                observe(node,*target);
                if(i==0)report(family,"prefix",probe.work);
                require_idle(probe.work,"publication and prefix selection must not upload sampled images");
                painted(*node,*target,rejected,"a rejected resource leaves all attachment planes unchanged");
                require_idle(probe.work,"a zero-pass World material must not upload an unused texture");
            }
            report(family,"abandoned-eight",probe.work);
        }
        initialize(PSMCT24,width,height,PSMZ16);
        target=make_gen(width,height,width,height);
        Layer first;first.image=first_image+(++serial)*4;
        first.texels={0x80223416u+serial,0x80446628u+serial,0x80624830u+serial,0x80706042u+serial};
        auto item=build(kind,first,serial);
        world_resource_probe::Scope probe;
        const auto older=admit(item,kind);
        observe(older,*target);
        report(family,"visible-prefix",probe.work);
        require_idle(probe.work,"a visible prefix probe is observation, not an upload consumer");
        const auto first_pixels=painted(*older,*target,first,"first demanded native or replacement texture");
        report(family,"first-raster",probe.work);
        need(probe.work.uploads==1 && probe.work.bytes==image_bytes,"the first used texture uploads exactly one immutable value");
        const auto uploaded=probe.work;
        need(painted(*older,*target,first,"repeated sample reuses the physical image")==first_pixels,
             "identical sampled inputs preserve every attachment bit");
        need(probe.work==uploaded,"repeated interpolation sample must not allocate or upload a texture");
        // The same descriptor can be rebound while the previous scene still
        // owns its image and palette. HD replacement owners have the same rule.
        auto second=first;second.texels={0x80764220u+serial,0x80205272u+serial,0x80604228u+serial,0x80306452u+serial};
        auto changed=build(kind,second,serial+1000);
        const auto newer=admit(changed,kind);
        observe(newer,*target);
        need(probe.work==uploaded,"republication cannot upload a new revision before its reader");
        const auto second_pixels=painted(*newer,*target,second,"changed pixels use the new immutable revision");
        need(second_pixels!=first_pixels,"republication must actually change sampled color");
        need(probe.work.uploads==2 && probe.work.bytes==2*image_bytes,"a changed revision uploads exactly once");
        const auto changed_work=probe.work;
        need(painted(*older,*target,first,"retained older scene survives descriptor and palette changes")==first_pixels,
             "retained scene changed when its source descriptor was rebound");
        need(probe.work==changed_work,"an older scene retains its original resident image");
        report(family,"revision-and-retained",probe.work);
    }
    initialize(PSMCT24,width,height,PSMZ16);
    auto target=make_gen(width,height,width,height);
    Layer retry;retry.image=first_image+(++serial)*4;
    retry.texels={0x80304622u,0x80604428u,0x80564230u,0x80706432u};
    auto item=build(DemandSource::rgba,retry,serial);
    const auto node=admit(item,DemandSource::rgba);
    {
        world_resource_probe::Scope probe;
        const auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*target);
        world_resource_probe::refuse_upload=true;
        bool refused=false;
        try {record(encoder,*node,*target);}catch(const std::runtime_error &) {refused=true;}
        at1VkEncoderRelease(encoder);
        need(refused && !world_resource_probe::refuse_upload && probe.work.uploads==0,
             "first use must observe the injected upload failure");
        need(node->material->texture && !node->material->texture->texture && node->material->texture->upload,
                       "failed materialization retains its immutable recipe for retry");
        painted(*node,*target,retry,"retry the same immutable texture after upload refusal");
        need(probe.work.uploads==1 && probe.work.bytes==image_bytes,"retry publishes exactly one complete sampled image");
        report("rgba","upload-refusal-retry",probe.work);
    }
    std::puts("PASS World resource demand: source/probe/zero-pass work, first sample, replay and retained revisions preserve RGBA8/R32/D32.");
}
} // namespace pc_material_test
