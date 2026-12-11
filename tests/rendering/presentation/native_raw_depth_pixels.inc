// The work mode compiles unchanged against eager and demand-owned depth.
// Readback is outside the measured recording: observing exact Z is itself a
// raw consumer, and must not hide the allocation avoided by a D32-only output.
namespace pc_material_test {
namespace raw_depth_test {
namespace output=output_depth_test;
struct Work {
    BattleGpuWork commands;
    FixtureRawDepthWork raw;
    std::uint64_t allocations{},bytes{};
};
struct Measure {
    Work &work;
    BattleGpuWork *old_commands;
    FixtureRawDepthWork *old_raw;
    std::uint64_t allocations=fixture_integer_allocations,bytes=fixture_integer_bytes;
    explicit Measure(Work &value):work(value),old_commands(std::exchange(battle_gpu_work,&value.commands)),
        old_raw(std::exchange(fixture_raw_depth_work,&value.raw)) {}
    ~Measure() {
        battle_gpu_work=old_commands;fixture_raw_depth_work=old_raw;
        work.allocations=fixture_integer_allocations-allocations;
        work.bytes=fixture_integer_bytes-bytes;
    }
};
void report(const char *name,const Work &work) {
    std::printf("RAW_DEPTH_WORK case=%s allocations=%llu bytes=%llu raw_passes=%llu clear_pixels=%llu passes=%llu draws=%llu dispatches=%llu workgroups=%llu copies=%llu copy_bytes=%llu\n",
        name,static_cast<unsigned long long>(work.allocations),static_cast<unsigned long long>(work.bytes),
        static_cast<unsigned long long>(work.raw.attachment_passes),static_cast<unsigned long long>(work.raw.clear_pixels),
        static_cast<unsigned long long>(work.commands.passes),static_cast<unsigned long long>(work.commands.direct_draws),
        static_cast<unsigned long long>(work.commands.dispatches),static_cast<unsigned long long>(work.commands.workgroups),
        static_cast<unsigned long long>(work.commands.image_copies),static_cast<unsigned long long>(work.commands.attachment_copy_bytes));
}
SceneDepth &depth(const output::Target &target) {
    auto *planes=output::planes<OwnedScene::TargetPaint>(target,LV);
    need(planes && planes->depth_owner,"a recorded output retains depth authority");
    return *planes->depth_owner;
}
template<class Depth>
bool virtual_scalar(const Depth &depth,unsigned raw) {
    if constexpr(requires{depth.deferred_integer_clear;})return !depth.integer && depth.deferred_integer_clear==raw;
    else return false;
}
std::shared_ptr<OwnedScene> scene() {
    auto value=output::scene(width,height);
    value->clear={std::uint8_t(background),std::uint8_t(background>>8),
        std::uint8_t(background>>16),std::uint8_t(background>>24)};
    return value;
}
Pixels paint(OwnedScene &scene,const output::Target &target,Work &work,bool raw=false) {
    const auto encoder=at1VkBeginEncoding(g_device);
    {
        Measure measure(work);
        need(scene.record_at(1,encoder,target),"record depth-demand output");
    }
    if(raw)depth(target).ensure_integer(encoder,width,height,target.depth());
    auto pixels=read(encoder,target.color(),target.depth(),width,height,raw ? depth(target).integer : nullptr);
    scene.recording_submitted(target);
    return pixels;
}
void verify_raw(const Pixels &pixels,std::span<const Layer> expected) {
    oracle(pixels,expected,PSMCT32,"demand-owned depth",0);
    need(pixels.exact.size()==width*height,"exact-depth observer received a complete plane");
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
        need(pixels.exact[y*width+x]==unsigned(reference_pixel(expected,PSMCT32,x+.5f,y+.5f).z),
            "materialized raw depth matches the independent attachment oracle");
}
void cancel_reader(const output::Target &target,bool seal) {
    at1::vulkan::UploadStream uploads(g_device);
    const auto encoder=at1VkBeginEncoding(g_device);
    need(encoder && at1VkEncoderSealPendingUploads(encoder),"seal before private late raw reader");
    {
        auto recording=uploads.record(encoder);
        depth(target).ensure_integer(encoder,width,height,target.depth());
        if(seal)recording.seal();
    }
    at1VkEncoderRelease(encoder);
}
Pixels retry_reader(const output::Target &target,Work &work) {
    at1::vulkan::UploadStream uploads(g_device);
    const auto encoder=at1VkBeginEncoding(g_device);
    need(encoder && at1VkEncoderSealPendingUploads(encoder),"seal before private late raw retry");
    {
        auto recording=uploads.record(encoder);
        Measure measure(work);
        depth(target).ensure_integer(encoder,width,height,target.depth());
        recording.seal();
    }
    return read(encoder,target.color(),target.depth(),width,height,depth(target).integer);
}
void feedback_handoff() {
    // The ordinary World feedback ABI must be selected before a cold output
    // owns an integer image. Exercise both the Field and HiP classifiers.
    for(bool model:{false,true}) {
        initialize(PSMCT24,width,height,PSMZ16);
        std::array<Layer,3> layers;
        constexpr unsigned colors[]{0xc12525e0u,0x3fca0473u,0x400082e7u};
        constexpr unsigned depths[]{400,450,425};
        for(unsigned i=0;i<layers.size();++i) {
            auto &layer=layers[i];layer.color=colors[i];layer.z=float(depths[i]);
            layer.x+=float(i)*2;layer.y+=float(i);layer.blend=Blend::over;
            layer.alpha_test=true;layer.alpha_fail=1;layer.reference=64;layer.upper_left_triangle=true;
        }
        auto item=recipe(layers.front(),PSMCT24,0x7e4000u+model,PSMZ16);
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        const auto corners=geometry->vertices;
        geometry->count=3*layers.size();geometry->vertices.resize(geometry->count);
        for(unsigned p=0;p<layers.size();++p)for(unsigned v=0;v<3;++v) {
            const auto &layer=layers[p];auto &vertex=geometry->vertices[p*3+v];
            vertex=corners[v];vertex.local={layer.x+(v==1 ? layer.w : 0.f),
                layer.y+(v==2 ? layer.h : 0.f),layer.z,1};
            vertex.rgba=layer.color;
            vertex.extra={float(layer.color&255u),float(layer.color>>8&255u),
                float(layer.color>>16&255u),float(layer.color>>24)};
        }
        item.source.geometry=geometry;
        if(model) {
            auto program=std::make_shared<scene_source::WorldModelState>();
            program->program=6;program->camera=program->normal=identity;
            program->clip={0,0,0,1000000};program->color.fill(1.f);
            item.source.program=program;
        }
        auto value=scene();value->actions.emplace_back(OwnedScene::World{queue(item)});
        hw::scene_prepare();
        auto encoder=at1VkBeginEncoding(g_device);
        need(hw::scene_encode(encoder,~0u),"prepare cold feedback owner");submit(encoder);fence();
        auto target=output::target(width,height);
        Pixels previous;
        Work cold;
        for(unsigned iteration=0;iteration<2;++iteration) {
            Work work;
            measure_world=true;world_color_copies=world_depth_copies=0;
            world_stock_feedback_draws=0;
            drew_general_map_feedback=drew_field_full_feedback=false;
            const auto pixels=paint(*value,*target,work,true);
            measure_world=false;
            oracle(pixels,layers,PSMCT24,"cold and warm ordered feedback",1);
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
                need(pixels.exact[y*width+x]==unsigned(reference_pixel(layers,PSMCT24,x+.5f,y+.5f).z),
                    "feedback preserves raw depth across opacity gates");
            const bool available=model ? bool(g_gpu.map_ordered_pipeline) : bool(g_gpu.field_feedback_ordered);
            if(available)need((model ? (drew_general_map_feedback || world_stock_feedback_draws) : drew_field_full_feedback) &&
                !world_color_copies && !world_depth_copies,
                "cold feedback takes the same ordered route as a warm raw owner");
            if(iteration)need(pixels==previous && work.commands.passes==cold.commands.passes &&
                work.commands.image_copies==cold.commands.image_copies &&
                work.commands.direct_draws==cold.commands.direct_draws,
                "cold and warm feedback preserve pixels and raster command counts");
            else {previous=pixels;cold=work;}
            report(model ? (iteration ? "map-feedback-warm" : "map-feedback-cold") :
                (iteration ? "field-feedback-warm" : "field-feedback-cold"),work);
        }
    }
}
} // namespace raw_depth_test

void raw_depth_demand_pixels(bool strict) {
    namespace test=raw_depth_test;
    namespace output=output_depth_test;
    initialize(PSMCT32,width,height,PSMZ24);
    auto native=test::scene(),empty=test::scene(),rejected=test::scene();
    std::array<Layer,2> layers;
    layers[0].x=8;layers[0].y=4;layers[0].w=18;layers[0].h=15;layers[0].z=100;
    layers[1].x=32;layers[1].y=18;layers[1].w=18;layers[1].h=16;layers[1].z=200;
    layers[1].color=0x80513419u;
    for(unsigned i=0;i<layers.size();++i) {
        auto item=recipe(layers[i],PSMCT32,0x7e1000u+i,PSMZ24);
        item.source.source.kind=scene_source::actor_strip;
        native->actions.emplace_back(OwnedScene::World{queue(item)});
    }
    // The source accepts a textured object before material opacity resolves.
    // An explicit NEVER gate would already disappear at source admission.
    auto culled=layers[0];culled.alpha_test=true;culled.reference=200;
    culled.image=at1_tim2_transfer::kNativeSourceBit|0x7e2000u;
    culled.texels.fill(0x80302010u);
    auto rejected_item=recipe(culled,PSMCT32,0x7e2000u,PSMZ24);
    const auto rejected_node=queue(rejected_item);
    need(rejected_node->source.object.instance==rejected_item.source.instance,
        "the rejection fixture observes its own published object");
    rejected->actions.emplace_back(OwnedScene::World{rejected_node});
    hw::scene_prepare();
    auto prepare=at1VkBeginEncoding(g_device);
    need(hw::scene_encode(prepare,~0u),"prepare native depth-demand resources");
    submit(prepare);fence();

    auto native_target=output::target(width,height);
    test::Work native_work;
    const auto native_pixels=test::paint(*native,*native_target,native_work);
    oracle(native_pixels,layers,PSMCT32,"ordinary native output without raw observer",0);
    if(strict)need(!test::depth(*native_target).integer && !native_work.allocations &&
        !native_work.raw.attachment_passes,
        "ordinary native output allocates, clears and exports no raw plane");
    test::report("native",native_work);
    output::digest("raw-demand-native",native_pixels);
    for(const auto &[name,value]:std::array{std::pair{"empty",empty},std::pair{"rejected",rejected}}) {
        auto target=output::target(width,height);
        test::Work work;
        const auto pixels=test::paint(*value,*target,work);
        oracle(pixels,{},PSMCT32,name,0);
        need(work.commands.passes==1 && !work.commands.direct_draws,
            "an empty or rejected scene still executes exactly one initializing clear");
        if(strict)need(!test::depth(*target).integer && !work.allocations && !work.raw.attachment_passes,
            "empty and rejected scenes have no integer attachment consumer");
        test::report(name,work);
    }

    // A physical bank already owns unrelated integer bytes. The source has
    // never requested R32. Its two-plane copy must invalidate those old bytes
    // before a later raw read, even though the destination texture exists.
    {
        auto destination=make_gen(width,height,width,height);
        constexpr unsigned poison=0xfedcba98u;
        const std::vector<unsigned> rgba(width*height,0x7d624321u),raw(width*height,poison),
            floating(width*height,std::bit_cast<unsigned>(.375019f));
        auto encoder=at1VkBeginEncoding(g_device);
        surface_resampler.restore(g_device,encoder,{destination->color,destination->depth_owner->integer,destination->depth},
            width,height,rgba,raw,floating);
        submit(encoder);fence();
        auto &z=*destination->depth_owner;
        z.authority=DepthAuthority::paired;z.exact_float_view=z.z16_range=z.z24_range=false;z.reset_dirty_integer();
        destination->defer_visual(native);
        encoder=at1VkBeginEncoding(g_device);
        test::Work work;
        {test::Measure measure(work);materialize_shared_depth(encoder,*destination->depth_owner);
            materialize_visual_surface(encoder,*destination,true);}
        if(strict)need(work.commands.image_copies==2 && !work.commands.direct_draws &&
            !work.commands.dispatches && z.integer_pending() && !test::depth(*native_target).integer,
            "D32-only submitted source imports two planes and invalidates old destination raw authority");
        test::Work raw_reader;
        {test::Measure measure(raw_reader);z.ensure_integer(encoder,width,height,destination->depth);}
        const auto pixels=read_exact_planes(encoder,*destination);
        test::verify_raw(pixels,layers);
        test::report("source-into-stale-raw",work);
        test::report("source-first-raw-reader",raw_reader);
        output::digest("raw-demand-source",pixels);
    }

    // An actual late raw observer pays materialization once. Repeating that
    // observer reads the same owner and records no clear or export.
    {
        auto encoder=at1VkBeginEncoding(g_device);
        test::Work work;
        {test::Measure measure(work);test::depth(*native_target).ensure_integer(encoder,width,height,native_target->depth());}
        auto pixels=read(encoder,native_target->color(),native_target->depth(),width,height,test::depth(*native_target).integer);
        test::verify_raw(pixels,layers);
        if(strict)need(work.allocations==1 && work.bytes==width*height*4 && work.commands.dispatches==1,
            "the first exact observer materializes one bounded integer image and exports native writes once");
        test::report("first-raw-reader",work);
        encoder=at1VkBeginEncoding(g_device);test::Work repeated;
        {test::Measure measure(repeated);test::depth(*native_target).ensure_integer(encoder,width,height,native_target->depth());}
        pixels=read(encoder,native_target->color(),native_target->depth(),width,height,test::depth(*native_target).integer);
        test::verify_raw(pixels,layers);
        need(!repeated.allocations && !repeated.commands.passes && !repeated.commands.dispatches,
            "a repeated exact reader performs no materialization work");
    }

    // Cancel only the first late reader of an already submitted D32 image.
    // The retry must recover raw contents without rerendering that scene.
    for(bool sealed:{false,true}) {
        auto target=output::target(width,height);test::Work paint;
        const auto before=test::paint(*native,*target,paint);
        test::cancel_reader(*target,sealed);
        test::Work retry;
        const auto pixels=test::retry_reader(*target,retry);
        test::verify_raw(pixels,layers);
        need(pixels.color==before.color && pixels.depth==before.depth,
            "canceled late raw reader preserves the submitted RGBA and D32");
        if(strict)need(!retry.allocations && retry.commands.dispatches==1,
            "late raw retry reuses storage and repeats its unsubmitted export");
        test::Work repeated;
        test::verify_raw(test::retry_reader(*target,repeated),layers);
        need(!repeated.allocations && !repeated.commands.passes && !repeated.commands.dispatches,
            "submitted raw retry needs no repeated clear or export");
    }

    auto mixed=test::scene();mixed->actions=native->actions;
    output::raster(*mixed,33,21,7,5,0x00336699u,739);
    Pixels mixed_pixels;
    {
        auto target=output::target(width,height);test::Work work;
        mixed_pixels=test::paint(*mixed,*target,work,true);
        need(work.commands.passes==native_work.commands.passes+1,
            "compiled Screen demand shares the existing native opening clear on cold mixed output");
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const auto at=y*width+x;const bool changed=x>=33 && x<40 && y>=21 && y<26;
            const auto expected=reference_pixel(layers,PSMCT32,x+.5f,y+.5f);
            need(mixed_pixels.color[at]==(changed ? (expected.color&0xff000000u)|0x00336699u : expected.color) &&
                mixed_pixels.depth[at]==(changed ? 739.f : expected.z)*depth_unit &&
                mixed_pixels.exact[at]==unsigned(changed ? 739.f : expected.z),
                "native-to-raw handoff preserves color, depth and untouched samples");
        }
        test::report("native-then-screen",work);
        output::digest("raw-demand-mixed",mixed_pixels);
        // A slot retains materialized raw storage until retirement. Measure
        // this mixed-to-native transition explicitly: its current full clear
        // still initializes that existing attachment, unlike a cold native
        // slot. Keep the cost visible independently of the later raw oracle.
        test::Work warm_native;
        const auto native_again=test::paint(*native,*target,warm_native);
        oracle(native_again,layers,PSMCT32,"native output after a mixed scene",0);
        need(!warm_native.allocations,"a transition reuses its bounded raw allocation");
        test::report("native-after-screen",warm_native);
        const auto reader=at1VkBeginEncoding(g_device);test::Work warm_reader;
        {test::Measure measure(warm_reader);test::depth(*target).ensure_integer(reader,width,height,target->depth());}
        const auto exact_again=read(reader,target->color(),target->depth(),width,height,test::depth(*target).integer);
        test::verify_raw(exact_again,layers);
        test::report("native-after-screen-raw-reader",warm_reader);
        auto cold=test::scene();output::raster(*cold,9,5,18,11,0x00517329u,157);
        auto cold_target=output::target(width,height);test::Work cold_work;
        const auto cold_pixels=test::paint(*cold,*cold_target,cold_work,true);
        need(cold_work.allocations==1 && cold_work.commands.passes==1 && cold_work.raw.clear_pixels==width*height,
            "the first raw writer shares its ordinary opening clear, including cold outputs");
        need(cold_pixels.exact[6*width+10]==157 && cold_pixels.exact.front()==0,
            "the first raw writer sees initialized surroundings");
        test::report("screen-cold",cold_work);
    }

    // D32-only seed copies retain fractional D32 bits. They do not manufacture
    // a paired raw receipt, and their first exact reader derives all texels.
    {
        constexpr float floating=.375019f;
        auto bank=make_gen(width,height,width,height);
        const std::vector<unsigned> rgba(width*height,background),raw(width*height,0xfedcba98u),
            depth_words(width*height,std::bit_cast<unsigned>(floating));
        auto encoder=at1VkBeginEncoding(g_device);
        surface_resampler.restore(g_device,encoder,{bank->color,bank->depth_owner->integer,bank->depth},
            width,height,rgba,raw,depth_words);
        auto seeded=test::scene();seeded->seed=std::make_shared<OwnedScene::Seed>();
        auto &seed=*seeded->seed;
        need(seed.prepare(g_device,{width,height,1},{{},true}),"allocate two-plane fractional seed");
        seed.authority=DepthAuthority::raster;seed.content_key=0x7e3000;
        copy_seed_attachments(encoder,{width,height,1},{{{bank->color,seed.color},{bank->depth,seed.depth}}});
        submit(encoder);fence();
        auto target=output::target(width,height);test::Work work;
        const auto pixels=test::paint(*seeded,*target,work);
        need(std::ranges::all_of(pixels.color,[](unsigned value){return value==background;}) &&
            std::ranges::all_of(pixels.depth,[=](float value){return std::bit_cast<unsigned>(value)==std::bit_cast<unsigned>(floating);}),
            "two-plane seed preserves exact color and fractional D32 bits");
        if(strict)need(!test::depth(*target).integer && !work.allocations && work.commands.image_copies==2,
            "a D32-only seed performs no integer allocation or copy");
        test::report("fractional-seed",work);
        encoder=at1VkBeginEncoding(g_device);test::depth(*target).ensure_integer(encoder,width,height,target->depth());
        const auto exact=read(encoder,target->color(),target->depth(),width,height,test::depth(*target).integer);
        need(exact.color==pixels.color && exact.depth==pixels.depth &&
            std::ranges::all_of(exact.exact,[](unsigned value){return value==unsigned(std::nearbyint(floating*16777216.f));}),
            "late integer export does not quantize or overwrite canonical fractional D32");
    }

    // Importing a new D32-only output and serving its first raw reader must
    // retain demand for bounded native writes, just like an eager raw owner.
    // Record the next native tail directly so no scene clear or seed import
    // can establish a different authority between the two actual readers.
    {
        auto bank=make_gen(width,height,width,height);
        auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*bank);
        auto seeded=test::scene();seeded->seed=std::make_shared<OwnedScene::Seed>();
        auto &seed=*seeded->seed;
        need(seed.prepare(g_device,{width,height,1},{{},true}),"allocate fresh derivable seed");
        seed.authority=DepthAuthority::raster;seed.content_key=0x7e6000;
        seed.exact_float_view=seed.z16_range=seed.z24_range=true;
        copy_seed_attachments(encoder,{width,height,1},{{{bank->color,seed.color},{bank->depth,seed.depth}}});
        submit(encoder);fence();
        auto target=output::target(width,height);test::Work imported;
        const auto pixels=test::paint(*seeded,*target,imported);
        oracle(pixels,{},PSMCT32,"fresh derivable seed before raw demand",0);
        auto &z=test::depth(*target);
        if(strict)need(!z.integer && !imported.allocations,"a fresh derivable import has no raw image");
        encoder=at1VkBeginEncoding(g_device);test::Work first_reader;
        {test::Measure measure(first_reader);z.ensure_integer(encoder,width,height,target->depth());}
        const auto first=read(encoder,target->color(),target->depth(),width,height,z.integer);
        test::verify_raw(first,{});
        need(first_reader.commands.dispatches==1 && first_reader.commands.workgroups==((width+7)/8)*((height+7)/8),
            "the first derivable reader exports the complete imported D32 plane");

        encoder=at1VkBeginEncoding(g_device);
        auto &planes=*output::planes<OwnedScene::TargetPaint>(*target,LV);
        const auto &node=*std::get<OwnedScene::World>(native->actions.front()).object;
        const auto &source=node.source.object;
        const SampledWorld sample(source,source,source.source.camera);
        SceneRenderPass pass;SceneBindings bindings;VisualWorldUploads uploads(g_device,encoder,0);
        test::Work writer;
        {
            test::Measure measure(writer);
            need(record_world_instance(encoder,pass,bindings,node,sample,planes,target->color(),target->depth(),
                z.world_attachment_compare(node.material->setup[23]),node.program_state(),uploads),
                "record bounded native tail after the first raw reader");
            need(pass.finish() && uploads.finish(),"finish bounded native tail");
        }
        need(z.integer_pending() && writer.commands.passes==1 && !writer.raw.attachment_passes && !writer.allocations,
            "the bounded tail writes canonical D32 without touching raw storage");
        test::Work next_reader;
        {test::Measure measure(next_reader);z.ensure_integer(encoder,width,height,target->depth());}
        const auto changed=read(encoder,target->color(),target->depth(),width,height,z.integer);
        test::verify_raw(changed,std::span<const Layer>(layers).first(1));
        test::report("derivable-import-first-reader",first_reader);
        test::report("derivable-import-native-tail",writer);
        test::report("derivable-import-tail-reader",next_reader);
        output::digest("raw-demand-derivable-tail",changed);
        need(next_reader.commands.dispatches==1 && next_reader.commands.workgroups>0 &&
            next_reader.commands.workgroups<first_reader.commands.workgroups && !next_reader.allocations &&
            !next_reader.raw.attachment_passes,
            "a raw reader after fresh D32 materialization exports only the bounded native write");
    }

    // Dropped command buffers never publish the logical clear. A retry must
    // execute it before the new reader, including failures at raw allocation.
    {
        auto target=output::target(width,height);
        const auto encoder=at1VkBeginEncoding(g_device);
        need(native->record_at(1,encoder,*target),"record an abandoned D32-only output");
        at1VkEncoderRelease(encoder);
        need(!native->reusable_recording(*target),"abandoned initialization publishes no reusable output");
        test::Work work;
        need(test::paint(*mixed,*target,work,true)==mixed_pixels,"retry after abandoned D32-only clear initializes all raw samples");
        target=output::target(width,height);
        const auto failed=at1VkBeginEncoding(g_device);
        reject_fixture_integer_allocation=true;bool caught=false;
        try {mixed->record_at(1,failed,*target);}catch(const std::runtime_error &){caught=true;}
        at1VkEncoderRelease(failed);
        need(caught && !reject_fixture_integer_allocation && !mixed->reusable_recording(*target),
            "failed first raw allocation publishes no output proof");
        test::Work retry;
        need(test::paint(*mixed,*target,retry,true)==mixed_pixels,"retry after first raw allocation failure restores all planes");
    }
    // The production display keeps uploads private until its output is
    // submitted. Retire that stream as well as the abandoned encoder: a retry
    // on a different stream must still initialize the retained raw allocation.
    for(bool sealed:{false,true}) {
        auto target=output::target(width,height);
        test::Work abandoned_work;
        {
            at1::vulkan::UploadStream abandoned(g_device);
            const auto encoder=at1VkBeginEncoding(g_device);
            need(encoder && at1VkEncoderSealPendingUploads(encoder),"seal before private raw-depth recording");
            {
                auto recording=abandoned.record(encoder);
                test::Measure measure(abandoned_work);
                need(mixed->record_at(1,encoder,*target),"record raw depth on a private upload stream");
                if(sealed)recording.seal();
            }
            at1VkEncoderRelease(encoder);
        }
        need(!mixed->reusable_recording(*target),"retired private recording publishes no output proof");
        at1::vulkan::UploadStream retry(g_device);
        const auto encoder=at1VkBeginEncoding(g_device);
        need(encoder && at1VkEncoderSealPendingUploads(encoder),"seal before raw-depth retry recording");
        test::Work retry_work;
        {
            auto recording=retry.record(encoder);
            test::Measure measure(retry_work);
            need(mixed->record_at(1,encoder,*target),"retry retained raw depth on a new upload stream");
            test::depth(*target).ensure_integer(encoder,width,height,target->depth());
            recording.seal();
        }
        const auto pixels=read(encoder,target->color(),target->depth(),width,height,test::depth(*target).integer);
        mixed->recording_submitted(*target);
        need(pixels==mixed_pixels,"private stream cancellation preserves RGBA, R32 and D32 on retry");
        if(strict)need(abandoned_work.allocations==1 && !retry_work.allocations,
            "retry consumes the retained initialization without reallocating raw depth");
    }
    // A uniform exact seed can be independent of fractional D32 while still
    // owning no raw texture. Canceling a physical consumer must not mutate
    // that submitted source into a false materialization receipt.
    {
        constexpr unsigned raw_value=321,poison=0xfedcba98u;
        constexpr float floating=.375019f,old_floating=.625031f;
        auto bank=make_gen(width,height,width,height);
        const std::vector<unsigned> rgba(width*height,background),raw(width*height,poison),
            floating_words(width*height,std::bit_cast<unsigned>(floating));
        auto encoder=at1VkBeginEncoding(g_device);
        surface_resampler.restore(g_device,encoder,{bank->color,bank->depth_owner->integer,bank->depth},
            width,height,rgba,raw,floating_words);
        auto source=test::scene();source->seed=std::make_shared<OwnedScene::Seed>();
        auto &seed=*source->seed;
        need(seed.prepare(g_device,{width,height,1},{SeedDepthValue{raw_value,false},false}),
            "allocate independent scalar seed without raw storage");
        seed.authority=DepthAuthority::paired;seed.content_key=0x7e5000;
        copy_seed_attachments(encoder,{width,height,1},{{{bank->color,seed.color},{bank->depth,seed.depth}}});
        submit(encoder);fence();
        auto target=output::target(width,height);test::Work recording;
        const auto source_pixels=test::paint(*source,*target,recording);
        if(strict)need(test::virtual_scalar(test::depth(*target),raw_value) && !recording.allocations,
            "the independent scalar stays virtual after submitted D32-only output");
        encoder=at1VkBeginEncoding(g_device);
        const std::vector<unsigned> old_depth(width*height,std::bit_cast<unsigned>(old_floating));
        surface_resampler.restore(g_device,encoder,{bank->color,bank->depth_owner->integer,bank->depth},
            width,height,rgba,raw,old_depth);
        submit(encoder);fence();
        bank->defer_visual(source);
        const auto abandoned=at1VkBeginEncoding(g_device);
        materialize_shared_depth(abandoned,*bank->depth_owner);
        materialize_visual_surface(abandoned,*bank,true);
        at1VkEncoderRelease(abandoned);
        need(source->reusable_recording(*target),"an abandoned scalar reader preserves the submitted source proof");
        if(strict)need(test::virtual_scalar(test::depth(*target),raw_value),
            "an abandoned scalar reader cannot create unsubmitted source raw authority");
        const auto unchanged=read(at1VkBeginEncoding(g_device),bank->color,bank->depth,width,height,bank->depth_owner->integer);
        need(std::ranges::all_of(unchanged.exact,[](unsigned value){return value==poison;}) &&
            std::ranges::all_of(unchanged.depth,[=](float value){return std::bit_cast<unsigned>(value)==std::bit_cast<unsigned>(old_floating);}),
            "canceled physical import leaves the destination's old GPU bytes unchanged");
        bank->defer_visual(source);encoder=at1VkBeginEncoding(g_device);
        test::Work work;
        {test::Measure measure(work);materialize_shared_depth(encoder,*bank->depth_owner);
            materialize_visual_surface(encoder,*bank,true);}
        const auto pixels=read_exact_planes(encoder,*bank);
        need(pixels.color==source_pixels.color && pixels.depth==source_pixels.depth &&
            std::ranges::all_of(pixels.exact,[](unsigned value){return value==raw_value;}),
            "scalar import retry preserves independent raw and every fractional D32 bit");
        if(strict)need(test::virtual_scalar(test::depth(*target),raw_value) && !work.allocations &&
            work.commands.image_copies==2 && work.raw.clear_pixels==width*height && !work.commands.dispatches,
            "physical scalar import copies two planes and clears only its own raw image");
        test::report("independent-scalar-source",work);
        output::digest("raw-demand-independent-scalar",pixels);
        test::cancel_reader(*target,true);
        test::Work retry;
        const auto recovered=test::retry_reader(*target,retry);
        need(recovered.color==source_pixels.color && recovered.depth==source_pixels.depth &&
            std::ranges::all_of(recovered.exact,[](unsigned value){return value==raw_value;}),
            "canceled scalar materialization retries the independent raw clear without changing D32");
        if(strict)need(!retry.allocations && retry.raw.clear_pixels==width*height && !retry.commands.dispatches,
            "scalar retry reuses storage and repeats only the unsubmitted raw clear");
    }
    const auto owner=output::lease<OwnedScene::TargetPaint>(*native_target);
    native_target.reset();
    need(owner.expired(),"retiring the output releases its lazily materialized raw storage");
    test::feedback_handoff();
    std::puts("PASS raw-depth demand: native, empty, rejected, raw handoff, stale destination, fractional seed, cancel and retry.");
}
} // namespace pc_material_test
