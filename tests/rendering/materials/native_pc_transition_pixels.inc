// An opacity transition can have mixed coverage even though each source
// endpoint tests uniformly. Exercise the ordinary retained source turn.
namespace pc_transition_test {
using namespace pc_material_test;

Layer tinted(Layer layer,unsigned alpha) {
    for(auto &texel:layer.texels) {
        const auto opacity=std::min(255u,(texel>>24)*alpha/128);
        texel=(texel&0xffffffu)|(opacity<<24);
    }
    return layer;
}

void queue_image_layer(const Recipe &item,const std::shared_ptr<const ::at1::hd::Image> &replacement) {
    if(!replacement) {
        gpu::draw_world_geometry(item.state,item.source);
        return;
    }
    // Supply the replacement at the typed boundary where the asset resolver
    // normally hands over the immutable selected image.
    gpu::emit_all();
    SceneWorldDraw draw;
    draw.object=item.source;
    const auto &state=item.state;
    const auto &context=state.ctx[0];
    gpu::make_setup(state,draw.object.prim,draw.setup.data(),&context);
    gpu::make_mip(state,draw.object.prim,draw.mipmaps.data(),&context);
    draw.xy_offset={unsigned(context.xyoffset&65535u),unsigned(context.xyoffset>>32)&65535u};
    draw.color_resource=context.native_color;draw.depth_resource=context.native_depth;
    draw.width=context.native_width;draw.height=context.native_height;
    draw.native_image=gpu::bind_native_image(draw.setup.data(),draw.mipmaps.data(),draw.object.image_source);
    draw.replacement=gpu::hd_replacement(replacement,0,0,2,2);
    need(bool(draw.replacement),"construct a valid scaled transition image");
    hw::scene_position(static_cast<std::uint32_t>(gpu::g_commands.size()));
    hw::scene_world_draw(draw);
}

void coverage_motion() {
    constexpr unsigned opaque_tint=255,transparent_tint=64,neutral_tint=128;
    constexpr unsigned fb_only=1,zb_only=2,rgb_only=3;
    for(unsigned format:{PSMCT24,PSMCT32}) for(unsigned fail:{fb_only,zb_only,rgb_only}) for(bool hd:{false,true}) {
        initialize_material_motion(format);
        Layer leaf;leaf.z=200;leaf.blend=Blend::over;
        leaf.alpha_test=true;leaf.alpha_fail=fail;leaf.reference=60;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|(0x50434d3100ull+fail);
        leaf.texels={0x202060a0u,0x402060a0u,0x202060a0u,0x402060a0u};
        Layer behind;behind.y=24;behind.h=20;behind.z=150;behind.color=0x806b2517u;
        // A 2x replacement duplicates the logical texels. The stock control
        // has different alpha and RGB so a wrong texture cannot pass the oracle.
        auto stock=leaf;
        if(hd)stock.texels.fill(0x80808080u);
        auto foreground=recipe(stock,format,1),background_layer=recipe(behind,format,2);
        std::shared_ptr<::at1::hd::Image> image;
        if(hd) {
            image=std::make_shared<::at1::hd::Image>();
            image->width=image->height=4;image->format=4;
            std::vector<unsigned> texels;
            for(unsigned y=0;y<image->height;++y)for(unsigned x=0;x<image->width;++x)
                texels.push_back(leaf.texels[(y/2)*2+x/2]);
            image->blocks=std::move(texels);
        }
        const auto endpoint=[&](std::uint64_t picture,unsigned alpha) {
            scene_extent(width,height,width,height);
            screen_prefix(format,background,0);
            foreground.source.tint=(alpha<<24)|0x00808080u;
            for(auto *item:{&foreground,&background_layer}) {
                item->source.frame=picture;
                item->source.source.camera.sample=picture;
            }
            queue_image_layer(foreground,image);
            gpu::draw_world_geometry(background_layer.state,background_layer.source);
            return seal_material_endpoint(picture);
        };
        const auto verify=[&](const Pixels &pixels,unsigned alpha,const char *label) {
            const std::array expected{tinted(leaf,alpha),behind};
            oracle(pixels,expected,format,label);
        };
        const auto left=endpoint(1,opaque_tint);
        verify(left.pixels,opaque_tint,"all-pass opacity endpoint");
        const auto right=endpoint(2,transparent_tint);
        verify(right.pixels,transparent_tint,"all-fail opacity endpoint");
        need(left.motion.scene->moves_to(*right.motion.scene),"transition publishes a changing opacity");
        const auto output=material_sample_target(left);

        // Visit the mixed coverage twice around other phases to catch reuse
        // that carries the preceding sample's gate or texture into this pose.
        constexpr ::at1::scene_motion::Sample mixed{opaque_tint-neutral_tint,opaque_tint-transparent_tint};
        for(const auto phase:std::array<::at1::scene_motion::Sample,4>{{mixed,{3,4},{1,4},mixed}}) {
            const auto alpha=unsigned(std::lround(std::lerp(double(opaque_tint),double(transparent_tint),
                double(phase.offset_ns)/phase.span_ns)));
            verify(sample_material_endpoints(left,right,*output,phase),alpha,
                "retained opacity preserves core and fringe RGBA and occlusion");
        }
        scene_motion_capture(false);
    }
    std::puts("PASS PC transition: CT24/CT32 stock and scaled FB_ONLY/ZB_ONLY/RGB_ONLY retain endpoint and interior RGBA and occlusion.");
}
} // namespace pc_transition_test
