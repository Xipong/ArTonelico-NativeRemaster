// Coverage can be mixed only inside a retained transition. Exercise the
// cache-only optional recorder after source preparation on a separate turn.
namespace pc_transition_test {
using namespace pc_material_test;

Layer tinted(Layer layer,unsigned alpha) {
    for (auto &texel:layer.texels) {
        const auto opacity=std::min(255u,(texel>>24)*alpha/128);
        texel=(texel&0xffffffu)|(opacity<<24);
    }
    return layer;
}

void coverage_motion() {
    for (unsigned format:{PSMCT24,PSMCT32}) for (unsigned fail:{1u,2u,3u}) {
        initialize(format);
        Layer leaf;leaf.z=200;leaf.blend=Blend::over;
        leaf.alpha_test=true;leaf.alpha_fail=fail;leaf.reference=60;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|(0x50434d3100ull+fail);
        leaf.texels={0x202060a0u,0x402060a0u,0x202060a0u,0x402060a0u};
        Layer behind;behind.y=24;behind.h=20;behind.z=150;behind.color=0x806b2517u;
        auto foreground=recipe(leaf,format,0x3101),background_layer=recipe(behind,format,0x3102);
        foreground.source.tint=0xff808080u;
        const std::array left{queue(foreground),queue(background_layer)};
        const std::array left_expected{tinted(leaf,255),behind};
        auto encoded=encode();
        oracle(read(encoded,SC.gen->color,SC.gen->depth),left_expected,format,"all-pass opacity endpoint");

        foreground.source.tint=0x40808080u;
        for (auto *item:{&foreground,&background_layer}) {
            item->source.frame=2;item->source.source.camera.sample=2;
        }
        const std::array right{queue(foreground),queue(background_layer)};
        const std::array right_expected{tinted(leaf,64),behind};
        encoded=encode();
        oracle(read(encoded,SC.gen->color,SC.gen->depth),right_expected,format,"all-fail opacity endpoint");

        auto staging=make_gen(width,height,width,height);
        LOp opening{};opening.picture_layout=0x50434d31;
        opening.motion_clear=std::array<std::uint8_t,4>{
            background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
        motion_begin_native(*staging,opening);
        auto &frame=*staging->motion->native;frame.picture=1;
        for (const auto &node:left) {
            const auto &source=node->source.object;
            frame.world_nodes.emplace(OrderedSceneFrame::WorldKey{source.lifetime,source.instance},node);
            frame.actions.emplace_back(node);
        }
        auto next=frame;next.identity=std::make_shared<const unsigned>(0);next.picture=2;
        for (unsigned i=0;i<right.size();++i) {
            const auto &source=right[i]->source.object;
            next.world_nodes.at({source.lifetime,source.instance})=right[i];
            next.actions[i]=right[i];
        }
        const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({0x50434d31,width,height},0x50434d31,
            staging->color,staging->depth,0xffffffu);
        need(bool(output),"retain opacity transition target");
        const auto preparation=at1HalBeginEncoding(g_device,nullptr);
        need(frame.prepare_pair(next,preparation),"prepare opacity transition on source turn");
        submit(preparation);

        // Tint 128 lies strictly between the two recorded endpoints. Its
        // texture has opacity [32,64]. The failed half writes depth only for
        // ZB_ONLY, color only for FB_ONLY, or RGB without alpha for RGB_ONLY.
        for (const auto phase:std::array<::at1::scene_motion::Sample,3>{{{127,191},{1,4},{3,4}}}) {
            const auto encoder=at1HalBeginEncoding(g_device,nullptr);
            const std::array encoders{encoder};
            const auto pipelines=pc_material_pipelines.size();
            const auto recorded=frame.record_ordered(next,phase,encoders,*output);
            need(recorded==1,"cached opacity transition accepts interior coverage");
            need(pc_material_pipelines.size()==pipelines,"optional opacity sample never compiles a pipeline");
            const auto alpha=unsigned(std::lround(std::lerp(255.,64.,double(phase.offset_ns)/phase.span_ns)));
            const std::array expected{tinted(leaf,alpha),behind};
            oracle(read(encoder,output->color(),output->depth()),expected,format,
                   "cached interior opacity preserves core/fringe color and occlusion");
        }
    }
    std::puts("PASS PC transition: CT24/CT32 FB_ONLY/ZB_ONLY/RGB_ONLY endpoints and mixed interiors preserve RGBA and occlusion with no optional pipeline creation.");
}
} // namespace pc_transition_test
