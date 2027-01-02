// Source programs own immutable coefficients. A visible raster consumer owns
// their GPU admission, independently of publication and recording submission.
namespace pc_program_admission_test {
using namespace pc_material_test;

std::shared_ptr<const scene_source::WorldModelState> model(float translation=0.f) {
    auto result=std::make_shared<scene_source::WorldModelState>();
    result->program=6;result->camera=result->normal=identity;
    result->camera[3][0]=translation;
    result->clip={0,0,0,1000000};result->color={1,1,1,1};
    return result;
}

Recipe modeled(Layer layer,unsigned format,unsigned resource) {
    auto item=recipe(layer,format,resource);
    auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
    for(auto &vertex:geometry->vertices)
        for(unsigned channel=0;channel<4;++channel)
            vertex.extra[channel]=float((layer.color>>(8*channel))&255u);
    item.source.geometry=std::move(geometry);
    item.source.program=model();
    return item;
}

void invisible_and_shared() {
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=7;leaf.w=24;leaf.z=200;leaf.color=0x80624b35u;
        leaf.alpha_test=true;leaf.alpha_fail=0;leaf.reference=64;
        auto item=modeled(leaf,format,0x50524701);
        item.source.tint=0x20808080u;
        AdmissionWork work;
        AdmissionMeasure measure(work);
        const auto first=queue(item);
        need(first->program && !first->program->uniform,
             "source publication owns program coefficients without a GPU slice");
        const auto hidden_recording=encode();
        const auto invisible=read(hidden_recording,SC.target().gen->color,SC.target().gen->depth);
        auto hidden=leaf;hidden.color=(hidden.color&0xffffffu)|(32u<<24);
        oracle(invisible,std::span(&hidden,1),format,"all-fail model preserves color and depth");
        const auto unused=work.buffer("world model parameters");
        need(!first->program->uniform && !unused.allocations && !unused.flush_bytes,
             "zero-pass source program allocates and uploads no model constants");

        item.source.tint=0x80808080u;
        ++item.source.frame;++item.source.source.camera.sample;
        const auto second=queue(item);
        need(second->program==first->program && !second->program->uniform,
             "equal later publication shares the unused numerical program");
        const auto visible_recording=encode();
        const auto visible=read(visible_recording,SC.target().gen->color,SC.target().gen->depth);
        oracle(visible,std::span(&leaf,1),format,"first visible model selects exact source coefficients");
        const auto uploaded=work.buffer("world model parameters");
        need(second->program->uniform && uploaded.allocations==1 && uploaded.flush_bytes==sizeof(WorldModelUniform),
             "first visible source consumer publishes exactly one model value");
        const auto slice=second->program->uniform.slice;

        // A later publication changes its pose but keeps these coefficients.
        // It must share the source lease after the original publication retires.
        item.source.model[3][0]=5.f;
        ++item.source.frame;++item.source.source.camera.sample;
        const auto third=queue(item);
        need(third->program==first->program,"unchanged program survives a new source pose");
        const auto moved_recording=encode();
        const auto moved=read(moved_recording,SC.target().gen->color,SC.target().gen->depth);
        auto expected=leaf;expected.x+=5.f;
        oracle(moved,std::span(&expected,1),format,"reused program keeps the new source pose");
        need(third->program->uniform.slice.buffer==slice.buffer && third->program->uniform.slice.offset==slice.offset &&
             work.buffer("world model parameters").flush_bytes==sizeof(WorldModelUniform),
             "later source-equivalent consumer uploads no duplicate model constants");
        std::printf("World program admission: format=%u invisible_bytes=0 first_bytes=%zu repeated_bytes=0\n",
                    format,sizeof(WorldModelUniform));
    }
}

void retained_and_cancelled() {
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=6;leaf.w=24;leaf.z=180;leaf.color=0x80715b2du;
        auto item=modeled(leaf,format,0x50524702);
        const auto staging=make_gen(width,height,width,height);
        LOp opening{};opening.picture_layout=0x50524702;
        opening.motion_clear=std::array<std::uint8_t,4>{
            background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
        motion_begin_native(*staging,opening);
        auto older=*staging->motion;
        auto newer=older;
        const auto first=queue(item);
        older.actions.emplace_back(OwnedScene::World{first});
        item.source.program=model(12.f);
        ++item.source.frame;++item.source.source.camera.sample;
        const auto second=queue(item);
        newer.actions.emplace_back(OwnedScene::World{second});
        scene_world_retire_range(unsigned(item.source.resource),1);
        item.source.program.reset();
        need(first->program!=second->program && !first->program->uniform && !second->program->uniform,
             "retired old and new program selections keep independent unpublished values");
        const auto target=::at1::vulkan_scene::VisualTarget::retain(
            {opening.picture_layout,width,height},staging->id,staging->color,staging->depth,0xffffffu);
        need(bool(target),"retain program admission output");
        const auto initial=at1VkBeginEncoding(g_device);
        clear(initial,*staging);
        const auto untouched=read(initial,target->color(),target->depth());

        AdmissionWork work;
        AdmissionMeasure measure(work);
        // Production visual recording owns a private upload stream. Abandon
        // it before submission, then consume the same source on the physical
        // default stream while the private stream still exists.
        ::at1::vulkan::UploadStream private_uploads(g_device);
        const auto cancelled=at1VkBeginDeferredEncoding(g_device);
        need(cancelled && at1VkEncoderSealPendingUploads(cancelled),"seal source prefix before private visual recording");
        {
            auto uploads=private_uploads.record(cancelled);
            need(older.record_at(0,cancelled,*target),"record the first program consumer on a private stream");
            uploads.seal();
        }
        at1VkEncoderRelease(cancelled);
        const auto admitted=first->program->uniform.slice;
        need(admitted.buffer && work.buffer("world model parameters").flush_bytes==sizeof(WorldModelUniform),
             "cancelled recording publishes its immutable host-written model value once");
        const auto *bytes=static_cast<const std::byte *>(at1VkBufferHostPointer(admitted.buffer));
        need(bytes && !std::memcmp(bytes+admitted.offset,&first->program_state(),sizeof(WorldModelUniform)),
             "resident program retains exactly the old selected coefficients");
        need(read(at1VkBeginEncoding(g_device),target->color(),target->depth())==untouched,
             "cancelled private visual work preserves previously submitted output");

        const auto record=[&](const OwnedScene &scene,const Layer &expected) {
            const auto encoder=at1VkBeginEncoding(g_device);
            need(scene.record(0,encoder,*target,staging.get()),"consume retained program on the physical default stream");
            oracle(read(encoder,target->color(),target->depth()),std::span(&expected,1),format,
                   "retained program selection survives private cancellation and author retirement");
        };
        record(older,leaf);
        need(work.buffer("world model parameters").flush_bytes==sizeof(WorldModelUniform),
             "physical consumer reuses the immutable value admitted by cancelled visual work");
        auto moved=leaf;moved.x+=12.f;
        record(newer,moved);
        record(older,leaf);
        need(second->program->uniform && work.buffer("world model parameters").flush_bytes==2*sizeof(WorldModelUniform) &&
             first->program->uniform.slice.buffer==admitted.buffer && first->program->uniform.slice.offset==admitted.offset,
             "reordered old and new source consumers upload each selected program only once");
        std::printf("World retained program admission: format=%u private_cancel_bytes=%zu physical_reuse_bytes=0 successor_bytes=%zu\n",
                    format,sizeof(WorldModelUniform),sizeof(WorldModelUniform));
    }
}

void shared_parts_and_camera() {
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=5;leaf.w=8;leaf.z=180;leaf.color=0x80634b29u;
        auto item=modeled(leaf,format,0x50524710);
        // A live-camera author can keep every local part held. The same
        // immutable model coefficients then select a new camera per source.
        item.source.visual=std::make_shared<const scene_source::VisualWorldState>();
        const auto author=item.source.program;
        AdmissionWork work;AdmissionMeasure measure(work);
        unsigned picture=0;
        for(const auto offset:{0.f,5.f,-3.f,0.f}) {
            ++picture;
            std::vector<Layer> expected;
            std::shared_ptr<const WorldProgram> shared;
            for(unsigned part=0;part<4;++part) {
                item.source.instance=0x50524710+part;
                item.source.model[3][0]=12.f*part;
                item.source.frame=picture;
                auto &camera=item.source.source.camera;
                camera.sample=picture;camera.view[3][0]=offset;camera.eye[0]=-offset;
                const auto node=queue(item);
                if(shared)need(node->program==shared,"parts share one immutable source program and eventual GPU slice");
                else shared=node->program;
                auto placed=leaf;placed.x+=12.f*part+offset;expected.push_back(placed);
            }
            need(item.source.program==author,"camera updates leave the authored coefficient owner unchanged");
            const auto recording=encode();
            oracle(read(recording,SC.target().gen->color,SC.target().gen->depth),expected,format,
                   "shared source program uses each part's local model and current camera");
            need(work.buffer("world model parameters").flush_bytes==picture*sizeof(WorldModelUniform),
                 "each source camera publishes one program for all model parts");
        }
        std::printf("World shared program: format=%u parts=4 cameras=%u program_bytes=%zu\n",
                    format,picture,picture*sizeof(WorldModelUniform));
    }
}

void publication_return_lifetime() {
    struct StaticJoint final : scene_source::WorldAnimation {
        bool sample(std::int64_t,unsigned,scene_source::Matrix &world,scene_source::Matrix &normal) const override {
            world=normal=identity;
            return true;
        }
    };
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=7;leaf.w=24;leaf.z=180;
        auto item=modeled(leaf,format,0x50524720);
        // A single instance may switch resources before the former resource
        // retires. Last-reader returns must not put that retired author back
        // into the still-live replacement state's allocation cache.
        item.source.instance=0x50524722;
        std::weak_ptr<const scene_source::WorldModelState> retired_author=item.source.program;
        auto older=queue(item);
        item.source.resource=0x50524724;item.source.program=model(2.f);
        item.source.animation=std::make_shared<StaticJoint>();
        ++item.source.frame;++item.source.source.camera.sample;
        const std::weak_ptr<const scene_source::WorldModelState> transient_author=item.source.program;
        auto transient=queue(item);
        item.source.animation.reset();
        item.source.resource=0x50524721;item.source.program=model(5.f);
        ++item.source.frame;++item.source.source.camera.sample;
        std::weak_ptr<const scene_source::WorldModelState> live_author=item.source.program;
        auto newer=queue(item);
        submit(encode(true,background,false));scene_visual_reset();
        need(older.use_count()==1 && transient.use_count()==1 && newer.use_count()==1,
             "retained readers independently own the submitted source publications");
        scene_world_retire_range(0x50524720,1);
        std::thread([last=std::move(older)]() mutable {last.reset();}).join();
        need(retired_author.expired(),"last reader cannot recycle an already retired resource");
        scene_world_retire_range(0x50524724,1);
        need(!transient_author.expired(),"an animated publication remains readable after switching back to pooled storage");
        std::thread([last=std::move(transient)]() mutable {last.reset();}).join();
        need(transient_author.expired(),"retired animated source is released by its final reader");
        item.source.program.reset();
        scene_world_retire_range(0x50524721,1);
        need(!live_author.expired(),"cache retirement preserves a live reader's source program");
        std::thread([last=std::move(newer)]() mutable {last.reset();}).join();
        need(live_author.expired(),"last reader releases its author after the allocation owner has retired");

        initialize(format);
        item=modeled(leaf,format,0x50524723);
        std::vector<std::shared_ptr<const WorldInstance>> readers;
        std::vector<std::weak_ptr<const WorldInstance>> observations;
        std::vector<std::weak_ptr<const scene_source::WorldModelState>> authors;
        for(unsigned i=0;i<24;++i) {
            item.source.program=model(float(i%5));
            ++item.source.frame;++item.source.source.camera.sample;
            authors.emplace_back(item.source.program);
            readers.push_back(queue(item));observations.emplace_back(readers.back());
        }
        submit(encode(true,background,false));scene_visual_reset();
        item.source.program.reset();
        need(std::ranges::all_of(readers,[](const auto &node){return node.use_count()==1;}),
             "the delayed consumer holds the last reader of every submitted publication");
        scene_world_retire_range(0x5052ffff,1);
        std::thread([last=std::move(readers)]() mutable {last.clear();}).join();
        const auto idle_authors=std::ranges::count_if(authors,[](const auto &author){return !author.expired();});
        need(idle_authors>0 && idle_authors<=8,
             "unrelated retirement preserves bounded warm storage from the last delayed readers");
        need(std::ranges::all_of(observations,[](const auto &node){return node.expired();}),
             "weak observers cannot reopen a retired publication when its storage is reused");

        item.source.program=model(9.f);
        ++item.source.frame;++item.source.source.camera.sample;
        live_author=item.source.program;
        auto last=queue(item);
        auto moved=leaf;moved.x+=9.f;
        const auto recording=encode();
        oracle(read(recording,SC.target().gen->color,SC.target().gen->depth),std::span(&moved,1),format,
               "warm publication storage selects the new immutable source coefficients");
        scene_visual_reset();item.source.program.reset();
        need(last.use_count()==1,"final delayed reader remains independent of warm storage");
        std::binary_semaphore release(0);
        std::thread consumer([&release,reader=std::move(last)]() mutable {release.acquire();reader.reset();});
        release.release();
        scene_world_retire_range(0x50524723,1);
        consumer.join();
        need(live_author.expired() &&
             std::ranges::all_of(authors,[](const auto &author){return author.expired();}),
             "cache teardown racing the last reader releases every idle and retained author");
        std::printf("World publication lifetime: format=%u delayed_readers=24 idle_authors=%td last_reader_thread=pass retirement=pass\n",
                    format,idle_authors);
    }
}

// A publication retains its selected resources. A separate target owns
// the last submitted pixels against which later reuse is proved.
std::shared_ptr<OwnedScene> single_model_scene(std::shared_ptr<const WorldInstance> node,
        std::uint64_t layout,std::optional<std::int64_t> publish_at={}) {
    auto scene=std::make_shared<OwnedScene>();
    scene->device=g_device;
    scene->continuity=layout;
    scene->width=scene->logical_w=width;
    scene->height=scene->logical_h=height;
    scene->projection=1.f;
    scene->clear={std::uint8_t(background),std::uint8_t(background>>8),
        std::uint8_t(background>>16),std::uint8_t(background>>24)};
    scene->actions.emplace_back(OwnedScene::World{std::move(node)});
    if(publish_at)scene->publish_events(*publish_at);
    return scene;
}

struct PublishedModel {
    unsigned format;
    std::unique_ptr<Gen> surface=make_gen(width,height,width,height);
    ::at1::vulkan_scene::VisualTarget::Lease target;

    PublishedModel(unsigned format,std::uint64_t layout):format(format),
        target(::at1::vulkan_scene::VisualTarget::retain({layout,width,height},surface->id,
            surface->color,surface->depth,0xffffffu)) {
        need(bool(target),"retain model publication target");
    }
    Pixels record(const OwnedScene &scene,const Layer &expected,std::int64_t time=0) const {
        const auto encoder=at1VkBeginEncoding(g_device);
        need(scene.record_at(time,encoder,*target),"record retained model publication");
        const auto *paint=scene.paint_for(*target);
        need(paint && paint->planes,"retained model has output-owned depth");
        auto &depth=*paint->planes->depth_owner;
        depth.ensure_integer(encoder,width,height,target->depth());
        auto pixels=read(encoder,target->color(),target->depth(),width,height,depth.integer);
        oracle(pixels,std::span(&expected,1),format,"retained model publication pixels",1,0,true);
        scene.recording_submitted(*target);
        return pixels;
    }
};

void shared_material_plans() {
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=2;leaf.y=8;leaf.w=8;leaf.h=24;leaf.z=180;leaf.color=0x80808080u;
        leaf.alpha_test=true;leaf.alpha_fail=1;leaf.reference=64;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|0x5052476000ull|format;
        leaf.texels={0x40462831u,0x80685c2au,0x40585c4au,0x807d3655u};
        constexpr unsigned layout=0x50524760u;
        auto item=modeled(leaf,format,layout);
        // GEQUAL + FB_ONLY: write depth everywhere, nowhere, on the right,
        // then everywhere again. The tint proof belongs to each instance.
        constexpr std::array<unsigned,6> fades{128,32,96,128,128,128};
        std::array<Layer,fades.size()> expected;
        std::array<std::shared_ptr<const WorldInstance>,fades.size()> rows;
        for(unsigned i=0;i<rows.size();++i) {
            if(i==4) {
                leaf.reference=96;
                item.state.ctx[0].test|=32u<<4; // AREF 64 -> 96, same image
            }
            if(i==5) {
                leaf.texels.fill(0x8028735au);
                publish(leaf); // replace the same address before consuming the old lease
            }
            item.source.resource=item.source.instance=layout+i;
            item.source.model[3][0]=10.f*i;
            item.source.tint=0x00808080u|(fades[i]<<24);
            rows[i]=queue(item);
            need(rows[i]->material && rows[i]->source.native_image &&
                 rows[i]->material->native_image==rows[i]->source.native_image,
                 "each programmed draw retains its own source image revision");
            expected[i]=leaf;expected[i].x+=10.f*i;
        }
        expected[1].texels={0x10462831u,0x20685c2au,0x10585c4au,0x207d3655u};
        expected[2].texels={0x30462831u,0x60685c2au,0x30585c4au,0x607d3655u};
        for(unsigned i=1;i<4;++i)
            need(rows[i]->material==rows[0]->material,
                 "adjacent programmed parts share one material across distinct tint proofs");
        const auto &a=*rows[3]->material,&b=*rows[4]->material,&c=*rows[5]->material;
        need(&a!=&b && a.native_image==b.native_image && a.setup!=b.setup,
             "changed setup must split owners even with an unchanged image");
        need(&b!=&c && b.native_image!=c.native_image && b.setup==c.setup && b.look==c.look &&
             b.look.fused_afail==c.look.fused_afail && b.look.hardware_z==c.look.hardware_z &&
             b.look.live_exact_depth==c.look.live_exact_depth && b.look.reads_fork_alpha==c.look.reads_fork_alpha,
             "a new lease must split owners even with identical complete setup and look");

        const auto pixels=read_exact_planes(encode(),*SC.target().gen);
        oracle(pixels,expected,format,"shared material per-instance coverage and old image",0,0,true);
        const PublishedModel output(format,layout);
        for(unsigned i=0;i<rows.size();++i)
            output.record(*single_model_scene(rows[i],layout),expected[i]);
    }
}

void retained_model_reuse() {
    struct Animation final : scene_source::WorldAnimation {
        float normal_x=1.f;
        bool sample(std::int64_t time,unsigned,scene_source::Matrix &world,scene_source::Matrix &normal) const override {
            world=normal=identity;
            world[3][0]=time ? 5.f : 0.f;
            normal[0][0]=normal_x;
            return true;
        }
    };
    for(unsigned format:{PSMCT24,PSMCT32})for(bool animated:{false,true}) {
        initialize(format);
        Layer leaf;leaf.x=7;leaf.y=9;leaf.w=18;leaf.h=20;leaf.z=180;leaf.color=0x80634b29u;
        auto item=modeled(leaf,format,0x50524730);
        item.source.source.kind=scene_source::actor_strip;
        if(animated)item.source.animation=std::make_shared<Animation>();
        constexpr auto layout=0x50524730;
        const auto first=queue(item);
        auto older=single_model_scene(first,layout);
        submit(encode(true,background,false));
        const PublishedModel output(format,layout);
        const auto original=output.record(*older,leaf);
        ++item.source.frame;++item.source.source.camera.sample;
        const auto second=queue(item);
        auto newer=single_model_scene(second,layout);
        need(first!=second,"retained old pixels require an independent source publication");
        submit(encode(true,background,false));
        need(newer->reuse_recording(*older,*output.target,0).has_value(),
             "identical model result reuses an older publication's image");
        need(output.record(*newer,leaf)==original,"reused model proof agrees with a fresh complete recording");

        // Numerical equality is checked after resource equality. Moving the
        // sampled pose or changing model coefficients still
        // invalidates pixels even when source time and identities agree.
        auto moved=leaf;moved.x+=animated ? 5.f : 7.f;
        if(animated) {
            need(!newer->reuse_recording(*newer,*output.target,1),"animated model movement rejects old pixels");
            output.record(*newer,moved,1);
        } else {
            item.source.program=model(7.f);
            ++item.source.frame;++item.source.source.camera.sample;
            auto changed=single_model_scene(queue(item),layout);
            submit(encode(true,background,false));
            need(!changed->reuse_recording(*newer,*output.target,0),"same-time model coefficient replacement rejects old pixels");
            output.record(*changed,moved);
        }
        need(!older->reuse_recording(*newer,*output.target,0),"older publication cannot reuse a later moved result");
        need(output.record(*older,leaf)==original,"delayed original model restores exact color and depth");
        auto exact=single_model_scene(first,layout);
        need(output.record(*exact,leaf)==original,"same author time paints the same World endpoint");
        const auto repeated=exact->sample_at(0);
        const auto reused=repeated->reuse_recording(*exact,*output.target);
        const auto recorded=exact->recorded_sample(*output.target,0);
        need(reused && reused->content==recorded.content &&
             repeated->work().world_evaluations==1,"repeat a live paint only after proving the sampled pose");
        need(reused->camera && recorded.camera && reused->camera->identity==recorded.camera->identity &&
             reused->camera->generation==recorded.camera->generation &&
             reused->camera->source_sample==recorded.camera->source_sample &&
             reused->camera->world_to_screen==recorded.camera->world_to_screen &&
             reused->camera->x_scale==recorded.camera->x_scale,"repeat the original camera receipt");
        if(animated) {
            need(!exact->reuse_recording(*exact,*output.target,1),"a later pose cannot use the exact sample proof");
            // Like the map, use a sampled camera alongside animated normals.
            auto driven=std::make_shared<WorldInstance>();
            driven->source.object=first->source.object;
            driven->source.object.visual=std::make_shared<const scene_source::VisualWorldState>();
            auto shared=single_model_scene(driven,layout);
            shared->actions.emplace_back(OwnedScene::World{driven});
            auto changed=std::make_shared<WorldInstance>();
            changed->source.object=driven->source.object;
            auto normal=std::make_shared<Animation>();
            normal->normal_x=2.f;
            changed->source.object.animation=std::move(normal);
            shared->actions.emplace_back(OwnedScene::World{std::move(changed)});
            OwnedScene::Execution sample(*shared,0);
            ps2::visual_state::SceneSampleScope scope(*sample.sampler);
            const auto one=sample.model(sample.world(0,true,false));
            const auto two=sample.model(sample.world(1,true,false));
            need(one==two && sample.work().model_evaluations==1,
                 "consecutive animated meshes reuse identical resolved coefficients");
            const auto three=sample.model(sample.world(2,true,false));
            need(three.normal[0][0]==2.f && one.normal[0][0]==1.f && sample.work().model_evaluations==2,
                 "a distinct sampled normal invalidates a shared source program");
        }
        std::printf("World publication reuse: format=%u animated=%u equal=hit changed=reject old_new_old=exact\n",
                    format,unsigned(animated));
    }
}

// Adjacent HiP actions keep their own material, content and camera receipts.
// Only the exact pose of the hidden pair is repeated. The last mesh shares
// the authored coefficients but selects another (visible) skeleton joint.
void exact_hidden_siblings() {
    struct Animation final : scene_source::WorldAnimation {
        mutable unsigned evaluations{};
        bool sample(std::int64_t,unsigned joint,scene_source::Matrix &world,scene_source::Matrix &normal) const override {
            ++evaluations;
            world=normal=identity;
            if(!joint)world[3][3]=0.25f;
            return true;
        }
    };
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.x=7;leaf.y=9;leaf.w=18;leaf.h=20;leaf.z=180;leaf.color=0x80634b29u;
        auto item=modeled(leaf,format,0x50524741);
        item.source.source.kind=scene_source::actor_strip;
        const auto animation=std::make_shared<Animation>();
        item.source.animation=animation;
        auto program=std::make_shared<scene_source::WorldModelState>(*item.source.program);
        program->clip={0,0,1,0.25f};
        item.source.program=program;
        const auto first=queue(item);
        ++item.source.resource;++item.source.instance;
        const auto second=queue(item);
        ++item.source.resource;++item.source.instance;
        item.source.animation_joint=1;
        const auto third=queue(item);
        submit(encode(true,background,false));
        constexpr auto layout=0x50524741;
        const PublishedModel output(format,layout);
        auto scene=single_model_scene(first,layout);
        scene->actions.emplace_back(OwnedScene::World{second});
        scene->actions.emplace_back(OwnedScene::World{third});
        const auto original=output.record(*scene,leaf);
        const auto observed=scene->recorded_sample(*output.target,0);
        scene->fixed_lifetimes=true;
        animation->evaluations=0;
        need(output.record(*scene,leaf)==original,"hidden siblings and changed joint keep all color and depth");
        const auto pinned=scene->recorded_sample(*output.target,0);
        const auto *paint=scene->paint_for(*output.target);
        need(animation->evaluations==2 && paint && paint->worlds.entries.size()==3 &&
             paint->worlds.entries[1].node==second.get(),"hidden mesh retains its own ordinal without another pose sample");
        need(pinned.content==observed.content && pinned.camera && observed.camera &&
             pinned.camera->world_to_screen==observed.camera->world_to_screen,
             "clipped sibling retains the sampled content and camera receipt");
    }
}

void observed_model_prefix() {
    namespace visual=at1::vulkan_scene;
    struct Animation final : scene_source::WorldAnimation {
        bool suffix{};
        explicit Animation(bool tail=false):suffix(tail) {}
        bool sample(std::int64_t time,unsigned,scene_source::Matrix &world,scene_source::Matrix &normal) const override {
            world=normal=identity;
            world[3][0]=suffix ? float(time%3)*2.f : time>=200 ? 5.f : 0.f;
            return true;
        }
    };
    enum class Author { animation,skin,channel };
    constexpr unsigned prefix_size=16;
    for(auto author:{Author::animation,Author::skin,Author::channel})for(bool physical:{false,true}) {
        if(physical && author==Author::channel)continue; // physical source observes its captured publication
        initialize(PSMCT32);
        const auto animation=std::make_shared<Animation>();
        const auto channel=std::make_shared<scene_source::VisualWorldChannel>();
        visual_state::ObjectOwner owner;
        scene_source::WorldDraw motion;
        const auto publish=[&](float shift) {
            motion.model[3][0]=shift;
            const scene_source::VisualTime key{1,102};
            auto state=std::make_shared<const scene_source::VisualWorldState>(
                scene_source::VisualWorldState{key,owner.publish(motion,key,true),{},{}});
            channel->publish(state);return state;
        };
        const auto captured=publish(0.f);
        auto scene=std::make_shared<OwnedScene>();
        scene->device=g_device;scene->continuity=0x50524740;
        scene->width=scene->logical_w=width;scene->height=scene->logical_h=height;scene->projection=1.f;
        scene->clear={std::uint8_t(background),std::uint8_t(background>>8),
            std::uint8_t(background>>16),std::uint8_t(background>>24)};
        std::vector<Layer> layers;
        for(unsigned i=0;i<=prefix_size;++i) {
            Layer leaf;leaf.x=3.f+(i%4)*13;leaf.y=3.f+(i/4)*9;leaf.w=8;leaf.h=6;
            leaf.z=180+i;leaf.color=0x80634b29u+i;
            if(i==prefix_size) {leaf.x=40;leaf.y=4;leaf.z=400;}
            auto item=modeled(leaf,PSMCT32,0x50524740+i);
            if(i==prefix_size)item.source.animation=std::make_shared<Animation>(true);
            else if(author==Author::animation)item.source.animation=animation;
            else if(author==Author::channel) {
                item.source.visual=captured;item.source.visual_updates=channel;
            } else {
                auto program=std::make_shared<scene_source::WorldModelState>(*item.source.program);
                program->program=5;program->lights[0]={1,0,0,0};program->light_color[0]={1,1,1,0};
                auto skin=std::make_shared<scene_source::WorldSkin>();
                skin->matrices[0]=identity;skin->joints[0]={animation,0,identity,{1,0}};
                program->skin=std::move(skin);item.source.program=std::move(program);
                auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
                for(auto &vertex:geometry->vertices) {vertex.q=0.f;vertex.normal={1,0,0,0};}
                item.source.geometry=std::move(geometry);
            }
            scene->actions.emplace_back(OwnedScene::World{queue(item)});
            layers.push_back(leaf);
        }
        submit(encode(true,background,false));reset_physical_prefix();
        const auto surface=make_gen(width,height,width,height);
        surface->surface_layout.color_format=PSMCT32;surface->surface_layout.depth_format=0x31u;
        const auto target=visual::VisualTarget::retain({0x50524740,width,height},surface->id,
            surface->color,surface->depth,0xffffffu);
        if(!physical && author==Author::animation) {
            // A stable opening followed by one moving model and a long offscreen
            // roster. Count real sample requests, not allocated key capacity.
            OwnedScene large;
            large.device=g_device;large.continuity=scene->continuity;
            large.width=large.logical_w=width;large.height=large.logical_h=height;
            large.projection=1.f;large.clear=scene->clear;
            for(const auto &action:scene->actions)
                large.actions.emplace_back(OwnedScene::World{std::get<OwnedScene::World>(action).object});
            const auto tail=std::get<OwnedScene::World>(large.actions.back()).object;
            while(large.actions.size()<4096)large.actions.emplace_back(OwnedScene::World{tail});
            PhysicalPrefixCache probe,other;
            unsigned visits{};
            const auto observe=[&](auto time) {
                visits=0;
                OwnedScene::Execution execution(large,time);
                return probe.select(large,*surface,execution,[&](const auto &,const auto &) {
                    return ++visits>prefix_size+1;
                },true,other);
            };
            const auto trial=observe(100);
            const auto cold_visits=visits;
            const auto selected=observe(101);
            std::printf("World long prefix: trial=%u repeated=%u models=%zu\n",
                        cold_visits,visits,large.actions.size());
            need(!trial.capture && cold_visits<large.actions.size()/2,
                 "unproven prefix does not sample the distant model tail");
            need(selected.capture && selected.key && selected.key->end()==prefix_size &&
                 visits==prefix_size+1,"the first moving model ends the recurring prefix proof");
        }
        auto &cache=physical ? physical_prefix : visual_model_prefix;
        const auto record=[&](std::int64_t time,float shift,const OwnedScene::Execution *pinned=nullptr) {
            std::vector<Layer> expected=layers;
            for(unsigned i=0;i<prefix_size;++i)expected[i].x+=shift;
            expected.back().x+=float(time%3)*2.f;
            BattleGpuWork work;
            auto *prior_work=std::exchange(battle_gpu_work,&work);
            std::vector<IndirectCall> indirect;
            auto *prior_indirect=std::exchange(capture_indirect_calls,&indirect);
            measure_world=true;const auto before=world_raster_draws;
            const auto encoder=at1VkBeginEncoding(g_device);
            need(scene->record(time,encoder,*target,physical ? surface.get() : nullptr,{},nullptr,nullptr,nullptr,false,pinned),
                 "record observed model prefix");
            auto &depth=physical ? *surface->depth_owner : *scene->paint_for(*target)->planes->depth_owner;
            depth.ensure_integer(encoder,width,height,target->depth());
            measure_world=false;battle_gpu_work=prior_work;
            capture_indirect_calls=prior_indirect;
            read_battle_indirect(encoder,indirect,work);
            const auto pixels=read(at1VkBeginEncoding(g_device),target->color(),target->depth(),width,height,depth.integer);
            scene->recording_submitted(*target);
            oracle(pixels,expected,PSMCT32,"observed model prefix retains color and both depth planes",1,0,true);
            return std::tuple{pixels,world_raster_draws-before,work};
        };
        const auto cold=record(100,0.f);
        record(101,0.f);
        need(cache.captures==1,"recurring sampled models capture their unchanged ordered prefix");
        const auto warm=record(102,0.f);
        const auto &cold_work=std::get<2>(cold),&warm_work=std::get<2>(warm);
        const auto vertices=[](const BattleGpuWork &work){return work.direct_vertices+work.indirect_vertices;};
        std::printf("World observed prefix: author=%u physical=%u cold_draws=%u warm_draws=%u cold_vertices=%llu warm_vertices=%llu restores=%llu prefix_models=%u pixels=exact\n",
                    unsigned(author),unsigned(physical),std::get<1>(cold),std::get<1>(warm),
                    (unsigned long long)vertices(cold_work),(unsigned long long)vertices(warm_work),
                    (unsigned long long)cache.restores,prefix_size);
        need(cache.restores==1,"unchanged sampled prefix restores submitted attachment planes");
        need(vertices(warm_work)<vertices(cold_work),
             "unchanged sampled prefix removes submitted raster vertices before its moving suffix");

        if(!physical) {
            // Hold one complete observation while a later output evaluates
            // new coefficients. The prior skin palette and live-channel
            // observation must remain valid through the delayed recording.
            OwnedScene::Execution pinned(*scene,102);
            need(pinned.reuse_recording(*scene,*target).has_value(),"pin unchanged model operands");
            if(author==Author::channel)publish(5.f);
            const auto moved_time=author==Author::channel ? 102 : 200;
            record(moved_time,5.f);
            need(std::get<0>(record(102,0.f,&pinned))==std::get<0>(warm),
                 "delayed sampled palette and same-time channel observation reproduce old pixels");
            if(author==Author::channel) {
                need(!scene->reuse_recording(*scene,*target,102),"next output observes same-time channel replacement");
                record(102,5.f);
            }
            if(author==Author::animation) {
                // Both recorders may hold independently submitted planes.
                // Keep actual captures alive while creating the competing
                // value, including a shorter prefix before a moving suffix.
                const auto shorter=std::atomic_load(&cache.published);
                need(shorter && shorter->key->end()==prefix_size,"retain the submitted shorter model prefix");
                reset_physical_prefix();
                record(100,0.f);record(100,0.f);
                const auto longer=std::atomic_load(&cache.published);
                need(longer && longer->key->end()==prefix_size+1,"capture the full stationary model tape");
                std::atomic_store(&physical_prefix.published,shorter);
                const auto restores=cache.restores;
                const auto fallback=record(101,0.f);
                need(cache.restores==restores+1 && vertices(std::get<2>(fallback))==6,
                     "a completed shorter resident prefix survives disagreement in the longer suffix");
                need(vertices(std::get<2>(record(100,0.f)))==0,
                     "the longer resident prefix remains available after using its shorter fallback");

                reset_physical_prefix();
                record(200,5.f);record(201,5.f);
                const auto shifted=std::atomic_load(&cache.published);
                need(shifted && shifted->key->end()==prefix_size,"capture an independently shifted prefix");
                std::atomic_store(&cache.published,longer);
                std::atomic_store(&physical_prefix.published,shifted);
                cache.previous=longer->key;cache.previous_probe=false;
                const auto before=cache.restores;
                need(vertices(std::get<2>(record(202,5.f)))==6 && cache.restores==before+1,
                     "an opening miss considers the other submitted prefix before rejecting reuse");
            }
        } else {
            const auto restored=cache.restores;
            record(200,5.f);
            need(cache.restores==restored,"changed authored animation rejects old prefix pixels");
            need(std::get<0>(record(102,0.f))==std::get<0>(warm),"older authored palette remains independently replayable");
        }
    }
}

void pixels() {
    invisible_and_shared();
    retained_and_cancelled();
    shared_parts_and_camera();
    shared_material_plans();
    publication_return_lifetime();
    retained_model_reuse();
    exact_hidden_siblings();
    observed_model_prefix();
    std::puts("PASS World program admission: invisible sources, shared values, retained publication lifetimes and private cancellation preserve exact color/depth.");
}
} // namespace pc_program_admission_test
