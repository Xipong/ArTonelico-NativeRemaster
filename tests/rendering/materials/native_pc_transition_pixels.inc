// An opacity transition can have mixed coverage even though each source
// endpoint tests uniformly. Exercise the ordinary retained source turn.
namespace pc_transition_test {
using namespace pc_material_test;

constexpr auto stock_mip_bytes=(2*2+1*1)*sizeof(std::uint32_t);
constexpr auto hd_mip_bytes=(4*4+2*2+1*1)*sizeof(std::uint32_t);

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
    gpu::flush_all();
    SceneWorldDraw draw;
    draw.object=item.source;
    const auto &state=item.state;
    const auto &context=state.ctx[0];
    const auto &program=gpu::compiled_material(state,draw.object.prim,&context);
    draw.setup=program.setup;
    draw.mip_policy=program.mip_policy;
    draw.xy_offset={unsigned(context.xyoffset&65535u),unsigned(context.xyoffset>>32)&65535u};
    draw.color_resource=context.native_color;draw.depth_resource=context.native_depth;
    draw.width=context.native_width;draw.height=context.native_height;
    draw.native_image=gpu::bind_native_image(draw.setup.data(),program.mip_top,draw.object.image_source);
    draw.replacement=gpu::hd_replacement(replacement,0,0,2,2);
    need(bool(draw.replacement),"construct a valid scaled transition image");
    hw::scene_position(static_cast<std::uint32_t>(gpu::g_commands.size()));
    hw::scene_world_draw(std::move(draw));
}

void unpainted_images() {
    for (unsigned format:{PSMCT24,PSMCT32}) for (bool hd:{false,true}) {
        initialize(format);
        Layer leaf;leaf.z=200;leaf.blend=Blend::over;
        leaf.alpha_test=true;leaf.alpha_fail=0;leaf.reference=64;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|0x50434d3200ull|(format<<4)|unsigned(hd);
        leaf.texels.fill(0x40694f2du+format+unsigned(hd)*0x100u);
        auto foreground=recipe(leaf,format,0x3200);
        std::shared_ptr<::at1::hd::Image> image;
        if (hd) {
            image=std::make_shared<::at1::hd::Image>();
            image->width=image->height=4;image->format=4;
            image->blocks=std::vector<unsigned>(16,leaf.texels.front());
        }
        foreground.source.tint=0x40808080u;
        sampled_image_allocations=sampled_image_upload_bytes=0;
        measure_sampled_images=true;
        queue_image_layer(foreground,image);
        const auto first=LV.ops.back().world;
        need(!first->material->buffer && !first->material->uniform_texel_buffer,
            "source publication retains material words without a GPU setup range");
        const auto invisible=read(encode(),SC.target().gen->color,SC.target().gen->depth);
        measure_sampled_images=false;
        const auto hidden=tinted(leaf,64);
        oracle(invisible,std::span(&hidden,1),format,"all-fail texture preserves both attachments");
        need(!sampled_image_allocations && !sampled_image_upload_bytes,
            "opacity-only material proof allocates and uploads no sampled image");
        const auto &prepared=hd ? first->material->replacement->texture : first->material->texture;
        need(prepared && !prepared->texture && prepared->alpha==pc_material::AlphaRange::constant(64),
            "exact opacity is available independently of GPU residency");
        need(!first->material->buffer && !first->material->uniform_texel_buffer,
            "zero-pass material proof uploads no GPU setup range");

        // The very same selected image becomes observable at a later source
        // time. Promotion must occur once, and its pixels/depth must agree
        // with the independent material oracle.
        foreground.source.tint=0x80808080u;
        ++foreground.source.frame;++foreground.source.source.camera.sample;
        measure_sampled_images=true;
        queue_image_layer(foreground,image);
        const auto visible=read(encode(),SC.target().gen->color,SC.target().gen->depth);
        measure_sampled_images=false;
        oracle(visible,std::span(&leaf,1),format,"late visibility promotes the selected image");
        const auto expected_bytes=hd ? hd_mip_bytes : stock_mip_bytes;
        need(sampled_image_allocations<=1 && sampled_image_upload_bytes==expected_bytes && prepared->texture,
            "first visible consumer uploads exactly one selected image");
        std::printf("World sampled image admission: format=%u hd=%u hidden_allocations=0 hidden_bytes=0 visible_allocations=%llu visible_bytes=%llu\n",
            format,unsigned(hd),static_cast<unsigned long long>(sampled_image_allocations),
            static_cast<unsigned long long>(sampled_image_upload_bytes));
    }
}

void constant_images() {
    for (unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer leaf;leaf.z=200;leaf.linear=true;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|0x50434d3300ull|(format<<4);
        leaf.texels.fill(0x80562a39u+format);
        auto foreground=recipe(leaf,format,0x3300);
        // The repeat program uses the authored indexed filter. Direct-color
        // linear images retain the general anisotropic sampling path.
        constexpr std::array<std::uint8_t,4> indices{};
        std::array<unsigned,256> palette;
        palette.fill(leaf.texels.front());
        gpu::publish_image({{leaf.image,0,0},2,2,PSMT8,indices});
        gpu::publish_image({{leaf.image+1,0,0},256,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
        foreground.source.palette_source={{leaf.image+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
        foreground.state.ctx[0].tex0|=std::uint64_t(PSMT8)<<20;
        foreground.state.ctx[0].clamp=0;
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*foreground.source.geometry);
        for (auto &vertex:mesh->vertices) vertex.extra={128,128,128,128};
        foreground.source.geometry=std::move(mesh);
        const auto model=[](unsigned program) {
            auto result=std::make_shared<scene_source::WorldModelState>();
            result->program=program;result->camera=result->normal=identity;
            result->clip={0,0,0,1000000};result->color={1,1,1,1};
            return result;
        };
        foreground.source.program=model(6);
        sampled_image_allocations=sampled_image_upload_bytes=0;
        measure_sampled_images=true;
        queue_image_layer(foreground,{});
        const auto first=LV.ops.back().world;
        const auto constant=read(encode(),SC.target().gen->color,SC.target().gen->depth);
        measure_sampled_images=false;
        oracle(constant,std::span(&leaf,1),format,"constant RGBA model matches the independent pixel oracle");
        const auto &prepared=first->material->texture;
        const bool constant_route=g_gpu.world_indirect && g_gpu.pc_dual_source;
        if (constant_route)
            need(prepared && !prepared->texture && first->material->uniform_texel_buffer &&
                !sampled_image_allocations && !sampled_image_upload_bytes,
                "constant RGBA program consumes its packed value without allocating or uploading an image");

        // A later consumer of the same selected image uses the general
        // sampler. Its lifetime and exact pixels survive the constant route.
        foreground.source.program=model(8);
        ++foreground.source.frame;++foreground.source.source.camera.sample;
        measure_sampled_images=true;
        queue_image_layer(foreground,{});
        const auto general=read(encode(),SC.target().gen->color,SC.target().gen->depth);
        measure_sampled_images=false;
        oracle(general,std::span(&leaf,1),format,"general consumer promotes the same constant image");
        need(general==constant && prepared->texture && sampled_image_allocations<=1 &&
            sampled_image_upload_bytes==stock_mip_bytes,
            "real sampler uploads the selected pixels once after a texture-free consumer");
        std::printf("World constant image admission: format=%u constant_image_bytes=%u sampler_bytes=%llu\n",
            format,constant_route ? 0u : unsigned(stock_mip_bytes),
            static_cast<unsigned long long>(sampled_image_upload_bytes));
    }
}

void retired_selection() {
    for (unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format);
        Layer original;original.z=200;
        original.image=at1_tim2_transfer::kNativeSourceBit|0x50434d3400ull|format;
        original.texels.fill(0x80713569u+format);
        auto foreground=recipe(original,format,0x3400);
        auto image=std::make_shared<::at1::hd::Image>();
        image->width=image->height=4;image->format=4;
        image->blocks=std::vector<unsigned>(16,original.texels.front());
        const auto staging=make_gen(width,height,width,height);
        LOp opening{};opening.picture_layout=0x50434d34;
        opening.motion_clear=std::array<std::uint8_t,4>{
            background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
        motion_begin_native(*staging,opening);
        auto older=*staging->motion;
        auto newer=older;
        sampled_image_allocations=sampled_image_upload_bytes=0;
        measure_sampled_images=true;
        queue_image_layer(foreground,image);
        const auto first=LV.ops.back().world;
        older.actions.emplace_back(OwnedScene::World{first});
        auto changed=original;changed.texels.fill(0x80256971u+format);
        image=std::make_shared<::at1::hd::Image>(*image);
        image->blocks=std::vector<unsigned>(16,changed.texels.front());
        ++foreground.source.frame;++foreground.source.source.camera.sample;
        queue_image_layer(foreground,image);
        const auto second=LV.ops.back().world;
        newer.actions.emplace_back(OwnedScene::World{second});
        gpu::retire_images(original.image);
        hw::scene_world_retire_range(unsigned(foreground.source.resource),1);
        image.reset();
        need(first->material->replacement!=second->material->replacement &&
            !first->material->replacement->texture && !second->material->replacement->texture &&
            !sampled_image_allocations && !sampled_image_upload_bytes,
            "replaced and retired unpublished selections retain their own pixels without GPU work");
        const auto target=::at1::vulkan_scene::VisualTarget::retain(
            {opening.picture_layout,width,height},staging->id,staging->color,staging->depth,0xffffffu);
        need(bool(target),"retain delayed HD output target");
        const auto record=[&](const OwnedScene &scene,const Layer &expected) {
            const auto encoder=at1VkBeginEncoding(g_device);
            need(scene.record_at(0,encoder,*target),"record the first consumer after author retirement");
            oracle(read(encoder,target->color(),target->depth()),std::span(&expected,1),format,
                "deferred retained selection survives replacement and author retirement");
        };
        record(newer,changed);
        record(older,original);
        measure_sampled_images=false;
        need(sampled_image_allocations<=2 && sampled_image_upload_bytes==2*hd_mip_bytes,
            "each retained selection uploads exactly its own image on its first consumer");
    }
}

void coverage_motion() {
    unpainted_images();
    constant_images();
    retired_selection();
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
            if (hd && picture==1) {
                const auto &node=LV.ops.back().world;
                need(node && node->material->replacement && !node->material->replacement->texture,
                    "World publication retains HD selection without decoding or uploading sampled pixels");
            }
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

        if (hd) {
            // Replace the same source object's asset before revisiting either
            // older picture. Their deferred image selection must be the one
            // admitted with each material, never the current resolver result.
            auto replacement=std::make_shared<::at1::hd::Image>(*image);
            constexpr unsigned changed_color=0x80751943u;
            replacement->blocks=std::vector<unsigned>(16,changed_color);
            image=std::move(replacement);
            const auto changed=endpoint(3,neutral_tint);
            auto changed_leaf=leaf;
            changed_leaf.texels.fill(changed_color);
            const std::array expected{changed_leaf,behind};
            oracle(changed.pixels,expected,format,"new HD publication uses its own immutable image");
            gpu::retire_images(stock.image);
            hw::scene_world_retire_range(unsigned(foreground.source.resource),1);
            image.reset();
        }

        const auto output=material_sample_target(left);

        // Visit the mixed coverage twice around other phases to catch reuse
        // that carries the preceding sample's gate or texture into this pose.
        constexpr VisualFixturePhase mixed{opaque_tint-neutral_tint,opaque_tint-transparent_tint};
        for(const auto phase:std::array<VisualFixturePhase,4>{{mixed,{3,4},{1,4},mixed}}) {
            const auto alpha=unsigned(std::lround(std::lerp(double(opaque_tint),double(transparent_tint),
                double(phase.offset_ns)/phase.span_ns)));
            verify(sample_material_endpoints(left,right,*output,phase),alpha,
                "retained opacity preserves core and fringe RGBA and occlusion");
        }

    }
    std::puts("PASS PC transition: CT24/CT32 stock and scaled FB_ONLY/ZB_ONLY/RGB_ONLY retain endpoint and interior RGBA and occlusion after HD replacement and author retirement.");
}
} // namespace pc_transition_test
