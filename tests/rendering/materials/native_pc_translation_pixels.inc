// Compare published source endpoints and optional poses with the positions
// and material inputs that the original world instance authored.
namespace pc_translation_test {
using namespace pc_material_test;

void instance_motion() {
    constexpr float displacement=12.f;
    constexpr unsigned normal_alpha=128,faded_alpha=64;
    constexpr ::at1::scene_motion::Sample midpoint{1,2};
    for(unsigned format:{PSMCT24,PSMCT32}) for(bool split:{false,true}) {
        initialize_material_motion(format);
        Layer layer;layer.x=8;layer.y=8;layer.w=16;layer.h=24;layer.z=120;
        layer.blend=Blend::over;
        layer.image=at1_tim2_transfer::kNativeSourceBit|(0x50434d3200ull+split);
        layer.texels.fill(0x40735129u);
        if(split) {
            layer.alpha_test=true;layer.alpha_fail=1;
            layer.texels[1]=layer.texels[3]=0x20735129u;
        }
        auto item=recipe(layer,format,1);
        const auto endpoint=[&](std::uint64_t picture,float offset,unsigned alpha) {
            scene_extent(width,height,width,height);
            screen_prefix(format,background,0);
            item.source.frame=picture;
            item.source.source.camera.sample=picture;
            item.source.model[3][0]=offset;
            item.source.tint=(alpha<<24)|0x00808080u;
            gpu::draw_world_geometry(item.state,item.source);
            return seal_material_endpoint(picture);
        };
        const auto verify=[&](const Pixels &pixels,float offset,const char *label) {
            oracle(pixels,std::span(&layer,1),format,label,1,offset);
        };
        const auto left=endpoint(1,0.f,normal_alpha);
        verify(left.pixels,0.f,"translation source endpoint");
        const auto right=endpoint(2,displacement,normal_alpha);
        verify(right.pixels,displacement,"translation destination endpoint");
        const auto output=material_sample_target(left);
        need(left.motion.scene->moves_to(*right.motion.scene),"translation publishes a moving pair");

        constexpr ::at1::scene_motion::Sample quarter{1,4};
        verify(sample_material_endpoints(left,right,*output,quarter),displacement/4,"quarter pose before cancellation");
        {
            // Dropping encoded work must leave the visible image and the
            // inputs needed by the next submitted sample intact.
            const MaterialSample cancelled(left,right,*output,midpoint);
        }
        verify(read(at1HalBeginEncoding(g_device,nullptr),output->color(),output->depth()),displacement/4,
            "cancelled pose leaves previously submitted pixels intact");
        for(const auto phase:std::array<::at1::scene_motion::Sample,5>{{{3,4},midpoint,midpoint,quarter,{3,4}}}) {
            const auto offset=displacement*float(phase.offset_ns)/float(phase.span_ns);
            verify(sample_material_endpoints(left,right,*output,phase),offset,
                "retained translation shifts coverage, color and depth");
        }

        // Reuse the same output for a different successor and the older
        // pair. The same phase must not inherit another pair's pose.
        const auto third=endpoint(3,2*displacement,normal_alpha);
        verify(third.pixels,2*displacement,"new translation endpoint");
        need(right.motion.scene->moves_to(*third.motion.scene),"successor publishes a moving pair");
        verify(sample_material_endpoints(right,third,*output,midpoint),1.5f*displacement,
            "midpoint of the newer successor");
        verify(sample_material_endpoints(left,right,*output,midpoint),.5f*displacement,
            "older midpoint after recording a different successor");

        // A newer source changes the opacity of the same mesh and image.
        // Our older held sources and their next sampled pose keep the
        // material coverage they actually published.
        const auto fourth=endpoint(4,2*displacement,faded_alpha);
        const auto faded=pc_transition_test::tinted(layer,faded_alpha);
        oracle(fourth.pixels,std::span(&faded,1),format,"new source opacity",1,2*displacement);
        verify(sample_material_endpoints(left,right,*output,midpoint),.5f*displacement,
            "retained translation survives later material changes");
        for(const auto *held:{&left,&right}) {
            // Published source targets hold color only. Read the already
            // verified sample depth alongside the old source color.
            const auto pixels=read(at1HalBeginEncoding(g_device,nullptr),held->motion.target->color(),output->depth());
            need(pixels.color==held->pixels.color,"newer poses preserve the exact held source color");
        }
        scene_motion_capture(false);
    }
    std::puts("PASS PC translation: source and sampled CT24/CT32 pixels survive cancelled recordings, phase and successor changes, and later opacity.");
}
} // namespace pc_translation_test
