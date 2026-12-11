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
        auto older=*staging->motion->native;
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
        item.source.resource=0x50524721;item.source.program=model(5.f);
        ++item.source.frame;++item.source.source.camera.sample;
        std::weak_ptr<const scene_source::WorldModelState> live_author=item.source.program;
        auto newer=queue(item);
        submit(encode(true,background,false));scene_visual_reset();
        need(older.use_count()==1 && newer.use_count()==1,
             "retained readers independently own the submitted source publications");
        scene_world_retire_range(0x50524720,1);
        std::thread([last=std::move(older)]() mutable {last.reset();}).join();
        need(retired_author.expired(),"last reader cannot recycle an already retired resource");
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

void retained_model_reuse() {
    namespace visual=at1::vulkan_scene;
    struct Animation final : scene_source::WorldAnimation {
        bool sample(std::int64_t time,unsigned,scene_source::Matrix &world,scene_source::Matrix &normal) const override {
            world=normal=identity;
            world[3][0]=time ? 5.f : 0.f;
            return true;
        }
    };
    for(unsigned format:{PSMCT24,PSMCT32})for(bool animated:{false,true}) {
        initialize(format);
        Layer leaf;leaf.x=7;leaf.y=9;leaf.w=18;leaf.h=20;leaf.z=180;leaf.color=0x80634b29u;
        auto item=modeled(leaf,format,0x50524730);
        item.source.source.kind=scene_source::actor_strip;
        if(animated)item.source.animation=std::make_shared<Animation>();
        auto make_scene=[&](const std::shared_ptr<const WorldInstance> &node) {
            auto scene=std::make_shared<OwnedScene>();
            scene->device=g_device;scene->continuity=0x50524730;
            scene->width=scene->logical_w=width;scene->height=scene->logical_h=height;
            scene->projection=1.f;
            scene->clear={std::uint8_t(background),std::uint8_t(background>>8),
                std::uint8_t(background>>16),std::uint8_t(background>>24)};
            scene->actions.emplace_back(OwnedScene::World{node});
            return scene;
        };
        const auto first=queue(item);
        auto older=make_scene(first);
        submit(encode(true,background,false));
        const auto surface=make_gen(width,height,width,height);
        const auto target=visual::VisualTarget::retain({0x50524730,width,height},surface->id,
            surface->color,surface->depth,0xffffffu);
        const auto record=[&](const OwnedScene &scene,std::int64_t time,const Layer &expected) {
            const auto encoder=at1VkBeginEncoding(g_device);
            need(scene.record_at(time,encoder,*target),"record retained model publication");
            const auto *paint=scene.paint_for(*target);
            need(paint && paint->planes,"retained model has output-owned depth");
            auto &depth=*paint->planes->depth_owner;
            depth.ensure_integer(encoder,width,height,target->depth());
            auto pixels=read(encoder,target->color(),target->depth(),width,height,depth.integer);
            oracle(pixels,std::span(&expected,1),format,"retained model publication pixels");
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
                need(pixels.exact[y*width+x]==unsigned(reference_pixel(std::span(&expected,1),format,x+.5f,y+.5f).z),
                     "retained model publication keeps exact raw depth");
            scene.recording_submitted(*target);
            return pixels;
        };
        const auto original=record(*older,0,leaf);
        ++item.source.frame;++item.source.source.camera.sample;
        const auto second=queue(item);
        auto newer=make_scene(second);
        need(first!=second,"retained old pixels require an independent source publication");
        submit(encode(true,background,false));
        need(newer->reuse_recording(*older,*target,0).has_value(),
             "identical model result reuses an older publication's image");
        need(record(*newer,0,leaf)==original,"reused model proof agrees with a fresh complete recording");

        // Numerical equality is checked after resource equality. Moving the
        // sampled pose or changing model coefficients still
        // invalidates pixels even when source time and identities agree.
        auto moved=leaf;moved.x+=animated ? 5.f : 7.f;
        if(animated) {
            need(!newer->reuse_recording(*newer,*target,1),"animated model movement rejects old pixels");
            record(*newer,1,moved);
        } else {
            item.source.program=model(7.f);
            ++item.source.frame;++item.source.source.camera.sample;
            auto changed=make_scene(queue(item));
            submit(encode(true,background,false));
            need(!changed->reuse_recording(*newer,*target,0),"same-time model coefficient replacement rejects old pixels");
            record(*changed,0,moved);
        }
        need(!older->reuse_recording(*newer,*target,0),"older publication cannot reuse a later moved result");
        need(record(*older,0,leaf)==original,"delayed original model restores exact color and depth");
        std::printf("World publication reuse: format=%u animated=%u equal=hit changed=reject old_new_old=exact\n",
                    format,unsigned(animated));
    }
}

void pixels() {
    invisible_and_shared();
    retained_and_cancelled();
    shared_parts_and_camera();
    publication_return_lifetime();
    retained_model_reuse();
    std::puts("PASS World program admission: invisible sources, shared values, retained publication lifetimes and private cancellation preserve exact color/depth.");
}
} // namespace pc_program_admission_test
