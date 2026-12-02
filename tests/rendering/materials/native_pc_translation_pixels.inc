// Retained instance translation must use the same material and attachment
// contract at an interior sample as a source frame at that position.
namespace pc_translation_test {
using namespace pc_material_test;

void instance_motion() {
    pc_track_materials=true;
    for (unsigned format:{PSMCT24,PSMCT32}) for (bool split:{false,true}) {
        initialize(format);
        hw::scene_motion_capture(true);
        Layer layer;layer.x=8;layer.y=8;layer.w=16;layer.h=24;layer.z=120;
        layer.blend=Blend::over;
        layer.image=at1_tim2_transfer::kNativeSourceBit|(0x50434d3200ull+split);
        layer.texels.fill(0x40735129u);
        if (split) {
            layer.alpha_test=true;layer.alpha_fail=1;
            layer.texels[1]=layer.texels[3]=0x20735129u;
        }
        const auto initial_creations=pc_material_creations;
        const auto initial_draws=pc_material_draws;
        auto item=recipe(layer,format,0x3201);
        item.source.model=identity;
        const auto left=queue(item);
        auto encoded=encode();
        oracle(read(encoded,SC.gen->color,SC.gen->depth),std::span(&layer,1),format,
               "instance translation source endpoint");
        const auto source_creations=pc_material_creations;
        need(pc_material_draws>initial_draws,"source endpoint records a native material draw");
        need(source_creations-initial_creations<=(split ? 2u : 1u),
             "first source draw creates only the material pipeline work it uses");

        // Camera, source geometry, tint and material stay fixed. Only the
        // instance's model translation changes between the two source ticks.
        item.source.frame=2;item.source.source.camera.sample=2;
        item.source.model[3][0]=12.f;
        const auto right=queue(item);
        encoded=encode();
        oracle(read(encoded,SC.gen->color,SC.gen->depth),std::span(&layer,1),format,
               "instance translation destination endpoint",1,12.f);

        auto staging=make_gen(width,height,width,height);
        LOp opening{};opening.picture_layout=0x50434d32;
        opening.motion_clear=std::array<std::uint8_t,4>{
            background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
        motion_begin_native(*staging,opening);
        auto &frame=*staging->motion->native;frame.picture=1;frame.trace=true;
        const auto &source=left->source.object;
        const OrderedSceneFrame::WorldKey key{source.lifetime,source.instance};
        frame.world_nodes.emplace(key,left);frame.actions.emplace_back(left);
        auto next=frame;next.identity=std::make_shared<const unsigned>(0);next.picture=2;
        next.world_nodes.at(key)=right;next.actions[0]=right;
        const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({0x50434d32,width,height},0x50434d32,
            staging->color,staging->depth,0xffffffu);
        need(bool(output),"retain instance translation target");
        const auto preparation=at1HalBeginEncoding(g_device,nullptr);
        need(frame.prepare_pair(next,preparation),"prepare instance translation on source turn");
        submit(preparation);
        need(pc_material_creations==source_creations,"unchanged material is ready for first motion");

        // A refused presentation releases its encoder without submission.
        // Immutable preparations may be reused, but no cached binding may
        // depend on GPU initialization that existed only in that encoder.
        const auto cancelled=at1HalBeginEncoding(g_device,nullptr);
        const std::array cancelled_encoders{cancelled};
        need(frame.record_ordered(next,{1,2},cancelled_encoders,*output)==1,
             "prepare an optional translation that will be cancelled");
        at1HalEncoderRelease(cancelled);

        for (const auto phase:std::array<::at1::scene_motion::Sample,5>{{{1,4},{3,4},{1,2},{1,2},{1,4}}}) {
            const auto encoder=at1HalBeginEncoding(g_device,nullptr);
            const std::array encoders{encoder};
            const auto prior_draws=pc_material_draws;
            need(frame.record_ordered(next,phase,encoders,*output)==1,
                 "cached recorder accepts native instance translation");
            const auto shift=12.f*float(phase.offset_ns)/float(phase.span_ns);
            oracle(read(encoder,output->color(),output->depth()),std::span(&layer,1),format,
                   "cached instance translation shifts coverage, color and depth",1,shift);
            need(pc_material_draws>prior_draws,"interior pose records a native material draw");
            need(pc_material_creations==source_creations,"interior pose makes no new material pipeline");
        }

        // Replacing the successor changes the retained affine endpoint.
        // Reusing a material or its pose-buffer page cannot reuse its old
        // dynamic offset, even when the requested alpha remains the same.
        item.source.frame=3;item.source.source.camera.sample=3;
        item.source.model[3][0]=24.f;
        const auto third=queue(item);
        oracle(read(encode(),SC.gen->color,SC.gen->depth),std::span(&layer,1),format,
               "replacement translation endpoint",1,24.f);
        auto replacement=next;replacement.identity=std::make_shared<const unsigned>(0);replacement.picture=3;
        replacement.world_nodes.at(key)=third;replacement.actions[0]=third;
        for(const auto *successor:{&replacement,&next}) {
            const auto preparation=at1HalBeginEncoding(g_device,nullptr);
            need(frame.prepare_pair(*successor,preparation),"prepare changed translation successor");
            submit(preparation);
            const auto encoder=at1HalBeginEncoding(g_device,nullptr);
            const std::array encoders{encoder};
            need(frame.record_ordered(*successor,{1,2},encoders,*output)==1,
                 "record prepared translation after successor replacement");
            const float shift=successor==&replacement ? 12.f : 6.f;
            oracle(read(encoder,output->color(),output->depth()),std::span(&layer,1),format,
                   "successor replacement updates cached pose ranges",1,shift);
        }

        // A newer source uses the same descriptor and image but changes
        // opacity enough to change its native coverage contract. Older
        // retained preparations must keep their own passes and bindings.
        item.source.frame=4;item.source.source.camera.sample=4;item.source.tint=0x40808080u;
        queue(item);
        const auto faded=pc_transition_test::tinted(layer,64);
        oracle(read(encode(),SC.gen->color,SC.gen->depth),std::span(&faded,1),format,
               "new source opacity changes the shared material contract",1,24.f);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        const std::array encoders{encoder};
        const auto pipelines=pc_material_creations;
        need(frame.record_ordered(next,{1,2},encoders,*output)==1,
             "retained preparation survives a later source material contract");
        oracle(read(encoder,output->color(),output->depth()),std::span(&layer,1),format,
               "retained native coverage survives later material reuse",1,6.f);
        need(pc_material_creations==pipelines,"retained native preparation keeps its existing pipelines");
    }
    std::puts("PASS PC instance translation: single/split coverage on CT24/CT32 preserves RGBA/D32 across cancelled recordings, repeated phases and replacement successors.");
}
} // namespace pc_translation_test
