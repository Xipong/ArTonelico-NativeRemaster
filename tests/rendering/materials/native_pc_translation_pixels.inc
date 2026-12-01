// Retained instance translation must use the same material and attachment
// contract at an interior sample as a source frame at that position.
namespace pc_translation_test {
using namespace pc_material_test;

void instance_motion() {
    for (unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer layer;layer.x=8;layer.y=8;layer.w=16;layer.h=24;layer.z=120;
        layer.blend=Blend::over;
        layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d3200ull;
        layer.texels.fill(0x40735129u);
        auto item=recipe(layer,format,0x3201);
        item.source.model=identity;
        const auto left=queue(item);
        auto encoded=encode();
        oracle(read(encoded,SC.gen->color,SC.gen->depth),std::span(&layer,1),format,
               "instance translation source endpoint");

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

        for (const auto phase:std::array<::at1::scene_motion::Sample,3>{{{1,4},{1,2},{3,4}}}) {
            const auto encoder=at1HalBeginEncoding(g_device,nullptr);
            const std::array encoders{encoder};
            const auto pipelines=pc_material_pipelines.size();
            need(frame.record_ordered(next,phase,encoders,*output)==1,
                 "cached recorder accepts native instance translation");
            need(pc_material_pipelines.size()==pipelines,
                 "optional instance translation never compiles a pipeline");
            const auto shift=12.f*float(phase.offset_ns)/float(phase.span_ns);
            oracle(read(encoder,output->color(),output->depth()),std::span(&layer,1),format,
                   "cached instance translation shifts coverage, color and depth",1,shift);
        }
    }
    std::puts("PASS PC instance translation: fixed-camera CT24/CT32 cached samples preserve shifted coverage, source-over color and depth without optional pipeline creation.");
}
} // namespace pc_translation_test
