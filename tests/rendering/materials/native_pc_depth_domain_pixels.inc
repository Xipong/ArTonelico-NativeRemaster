// Read both planes from the real scene receiver and the published motion pair.
namespace pc_material_test {
struct MaterialEndpoint {
    VisualPublication motion;
    Pixels pixels;
};

void initialize_material_motion(unsigned format) {
    initialize(format);
    // Restore through the source owner: a raw Vulkan clear bypasses the state
    // describing the hidden alpha kept by the subsequent CT24 RGB fill.
    SceneSurfaceValue seed;
    seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
    seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=seed.exact_float=1;
    seed.color.resize(width*height,background);
    seed.integer.resize(width*height,0);
    seed.depth.resize(width*height,0);
    scene_restore_surface_values({std::move(seed)});
    auto initial=gpu::state(0,format,width,height);
    initial.ctx[0].zbuf=std::uint64_t(PSMZ16&15u)<<24;
    initialize_fixture_target(initial);
    submit(encode(false,background,false));
}

MaterialEndpoint seal_material_endpoint(std::uint64_t picture) {
    const auto selected=scene_picture({fixture_color,width,height,picture},true);
    need(selected.width==width && selected.height==height,"select the authored material endpoint");
    auto color=scene_seal_texture();
    need(bool(color),"seal the authored material endpoint");
    const auto surface=scene_read_surface(fixture_color);
    need(bool(surface),"retain read access to the source depth");
    const auto encoder=encode(false);
    const auto layout=authored_scene::layout.load(std::memory_order_acquire);
    auto motion=take_visual_scene(picture,layout,std::int64_t(picture)*visual_fixture_period);
    need(motion && motion->scene && motion->target,"publish a retained material endpoint");
    auto pixels=read(encoder,color.color,surface.depth);
    return {std::move(*motion),std::move(pixels)};
}

auto material_sample_target(const MaterialEndpoint &left) {
    const auto &prior=*left.motion.target;
    const auto layout=prior.layout();
    auto descriptor=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    descriptor.size={layout.width,layout.height,1};
    const auto usage=At1VkTextureUsage_TextureBinding|
        At1VkTextureUsage_CopyDst|At1VkTextureUsage_CopySrc;
    using Texture=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
    descriptor.format=::at1::vulkan_scene::Painter::depth_format;
    descriptor.usage=usage|At1VkTextureUsage_DepthStencilAttachment;
    Texture depth(at1VkDeviceCreateTexture(g_device,&descriptor),at1VkTextureRelease);
    descriptor.format=::at1::vulkan_scene::Painter::color_format;
    descriptor.usage=usage|At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_StorageBinding;
    Texture color(at1VkDeviceCreateTexture(g_device,&descriptor),at1VkTextureRelease);
    need(color && depth,"allocate material output color and depth");
    auto output=::at1::vulkan_scene::VisualTarget::retain(layout,UINT64_MAX,color.get(),depth.get(),
        prior.views().depth_max,prior.views().x_scale);
    need(bool(output) && output->disjoint(prior),"retain a disjoint material sample target");
    return output;
}

class MaterialSample {
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1VkEncoder>,decltype(&at1VkEncoderRelease)>;
    Encoder encoder_{at1VkBeginEncoding(g_device),at1VkEncoderRelease};
public:
    MaterialSample(const MaterialEndpoint &left,const MaterialEndpoint &right,
            const ::at1::vulkan_scene::VisualTarget &output,VisualFixturePhase phase) {
        const auto &a=static_cast<const OwnedScene &>(*left.motion.scene);
        const auto &b=static_cast<const OwnedScene &>(*right.motion.scene);
        need(encoder_ && fixture_record(a,b,phase,encoder_.get(),output),"record native material at an authored time");
    }

    Pixels read_output(const ::at1::vulkan_scene::VisualTarget &output) {
        return read(encoder_.release(),output.color(),output.depth());
    }

    void discard() {
        const auto command=at1VkEncoderFinish(encoder_.get());
        need(command,"finish the recording without submitting it");
        at1VkCommandBufferRelease(command);
        encoder_.reset();
    }
};

Pixels sample_material_endpoints(const MaterialEndpoint &left,const MaterialEndpoint &right,
        const ::at1::vulkan_scene::VisualTarget &output,VisualFixturePhase phase) {
    return MaterialSample(left,right,output,phase).read_output(output);
}

void authored_uv_during_camera_motion() {
    // All vertices share an unshifted UV. The authored shift picks an
    // unambiguous texel; the camera changes placement but not the texel.
    constexpr unsigned ink=0x80913256u;
    initialize_material_motion(PSMCT24);
    std::vector<Recipe> draws;
    for (unsigned shader:{7u,8u,10u}) {
        Layer layer;
        layer.x=4+20*draws.size();layer.y=16;layer.w=12;layer.h=12;layer.z=200;
        layer.image=at1_tim2_transfer::kNativeSourceBit|0x5043555600ull|shader;
        layer.texels={0x801727a4u,ink,0x806bbf28u,0x804883b2u};
        auto draw=recipe(layer,PSMCT24,100+shader);
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*draw.source.geometry);
        for (auto &vertex:mesh->vertices) {
            vertex.uv={0,0};
            vertex.extra={128,128,128,128};
        }
        draw.source.geometry=std::move(mesh);
        auto program=std::make_shared<scene_source::WorldModelState>();
        program->program=shader;
        program->normal=identity;program->clip={0,0,0,1000};program->color={1,1,1,1};
        program->eye={.75f,.25f,0,0}; // Authored ST offset in these modes.
        draw.source.program=std::move(program);
        draws.push_back(std::move(draw));
    }
    const auto endpoint=[&](unsigned picture,float camera_y) {
        scene_extent(width,height,width,height);
        screen_prefix(PSMCT24,background,0);
        for (auto &draw:draws) {
            auto &camera=draw.source.source.camera;
            camera.eye={0,camera_y,0,1};
            camera.view=identity;camera.view[3][1]=-camera_y;
            camera.sample=draw.source.frame=picture;
            auto authored=std::make_shared<scene_source::WorldModelState>(*draw.source.program);
            authored->camera=camera.view;
            draw.source.program=std::move(authored);
            gpu::draw_world_geometry(draw.state,draw.source);
        }
        return seal_material_endpoint(picture);
    };
    const auto a=endpoint(1,2.f), b=endpoint(2,10.f);
    const auto output=material_sample_target(a);
    for (unsigned numerator:{0u,1u,2u,3u,4u}) {
        std::vector<Layer> expected;
        for (const auto &draw:draws) {
            auto layer=draw.layer;
            layer.y-=2.f+2.f*numerator;
            layer.texels.fill(ink);
            expected.push_back(layer);
        }
        oracle(sample_material_endpoints(a,b,*output,{numerator,4}),expected,
            PSMCT24,"camera motion retains the authored HiP texture-coordinate shift",0);
    }
    // Texture motion can be the sole difference between two presentations.
    // The endpoint stays still while the literal changes which texel it reads.
    using Words=scene_source::uv_endpoint::Words;
    struct AnimatedUv final : scene_source::WorldUvAnimation {
        const float before,after;
        mutable unsigned evaluations{};
        AnimatedUv(float before=.75f,float after=.25f):before(before),after(after) {}
        Words sample(std::int64_t time) const override {
            ++evaluations;
            return std::bit_cast<Words>(std::array{time<4*visual_fixture_period ? before : after,.25f});
        }
    };
    auto expression=std::make_shared<scene_source::WorldUvExpression>();
    expression->frame=3;
    const auto clip=std::make_shared<AnimatedUv>();
    expression->literal_animation=clip;
    expression->literal=expression->literal_animation->sample(3*visual_fixture_period);
    auto uv=std::make_shared<scene_source::WorldUvValue>(expression,expression->frame);
    scene_world_uv_prepare(uv);
    for (auto &draw:draws) {
        auto program=std::make_shared<scene_source::WorldModelState>(*draw.source.program);
        program->uv=uv;
        program->eye={}; // The texture offset comes exclusively from the UV producer.
        draw.source.program=std::move(program);
    }
    const auto still=endpoint(3,0.f);
    const auto &scene=*still.motion.scene;
    const auto target=material_sample_target(still);
    const auto paint_uv=[&](const MaterialEndpoint &selected,const std::shared_ptr<AnimatedUv> &animation,
            const ::at1::vulkan_scene::VisualTarget &output,std::int64_t time,unsigned texel) {
        const auto &selected_scene=*selected.motion.scene;
        const auto encoder=at1VkBeginEncoding(g_device);
        const auto previous=animation->evaluations;
        need(encoder && selected_scene.record_at(time,encoder,output),"record sampled UV");
        // A reuse probe or another output may already have sampled this
        // immutable author at the exact same time. Keeping that value is
        // valid; selecting a different author must still select its numbers.
        const auto evaluations=animation->evaluations-previous;
        need(evaluations<=1,"all three materials share at most one new evaluation of the immutable UV operand");
        const auto pixels=read(encoder,output.color(),output.depth());
        selected_scene.recording_submitted(output);
        std::vector<Layer> expected;
        for (const auto &draw:draws) {
            auto layer=draw.layer;
            layer.texels.fill(layer.texels[texel]);
            expected.push_back(layer);
        }
        oracle(pixels,expected,PSMCT24,"sampled HiP UV color and depth",0);
        std::printf("World sampled UV: time=%lld new_evaluations=%u texel=%u\n",
                    static_cast<long long>(time),evaluations,texel);
        return pixels;
    };
    const auto start=3*visual_fixture_period,change=4*visual_fixture_period;
    paint_uv(still,clip,*target,start,1);
    need(scene.reuse_recording(scene,*target,start+visual_fixture_period/2).has_value(),
         "held UV sample retains the submitted image at a new presentation time");
    need(!scene.reuse_recording(scene,*target,change),"an animated texture offset requires a new image");
    const auto original=paint_uv(still,clip,*target,change,0);
    need(scene.reuse_recording(scene,*target,change+1).has_value(),"the next held texel can reuse its own image");

    // The source publisher replaces an immutable curve when its coefficients
    // change, even at the same game time. New and retained outputs must keep
    // their respective authors while reusing the sampler's storage.
    const auto replacement=std::make_shared<AnimatedUv>(.25f,.75f);
    auto revised_expression=std::make_shared<scene_source::WorldUvExpression>();
    revised_expression->frame=4;revised_expression->literal_animation=replacement;
    revised_expression->literal=replacement->sample(change);
    const auto revised_uv=std::make_shared<scene_source::WorldUvValue>(revised_expression,revised_expression->frame);
    scene_world_uv_prepare(revised_uv);
    for(auto &draw:draws) {
        auto program=std::make_shared<scene_source::WorldModelState>(*draw.source.program);
        program->uv=revised_uv;draw.source.program=std::move(program);
    }
    const auto revised=endpoint(4,0.f);
    const auto replacement_target=material_sample_target(revised);
    const auto changed=paint_uv(revised,replacement,*replacement_target,change,1);
    need(changed.color!=original.color,"replacing the UV author changes visible texels at the same timestamp");
    const auto retained_target=material_sample_target(still);
    need(paint_uv(still,clip,*retained_target,change,0)==original,
         "a fresh output preserves the retained UV author after a same-time replacement");
    std::puts("PASS HiP authored UV: exact texel and depth at five camera poses, same-time author replacement and retained outputs for all three UV modes.");
}

void flat_screen_depth_before_world() {
    initialize(PSMCT32);
    Layer prefix;prefix.x=prefix.y=0;prefix.w=width;prefix.h=height;
    prefix.z=42000;prefix.color=0x8071394au;
    screen_prefix(PSMCT32,prefix.color,unsigned(prefix.z));

    Layer below;below.w=16;below.compare=3;below.z=prefix.z-1;below.color=0x802080e0u;
    Layer equal=below;equal.x+=below.w;equal.z=prefix.z;
    Layer passing=equal;passing.x+=equal.w;passing.z=prefix.z+1;passing.color=0x80528d26u;
    const std::array expected{prefix,below,equal,passing};
    std::vector<Recipe> recipes;
    for(const auto &layer:std::span(expected).subspan(1))
        recipes.push_back(recipe(layer,PSMCT32,unsigned(recipes.size()+1),PSMZ16));
    oracle(render(recipes),expected,PSMCT32,"flat Z24 Screen prefix and Z16 World compare");
    std::puts("PASS PC depth domain: flat Z24 Screen depth preserves strictly compared Z16 World visibility.");
}

void depth_domain() {
    namespace author=::at1::effect_author;
    initialize(PSMCT32);

    constexpr float z=70000.f;
    constexpr float depth_unit=1.f/16777216.f;
    constexpr float prefix=(z+.5f)*depth_unit;
    constexpr unsigned prefix_color=0xff71262bu;

    // The effect's authored clip coordinates supply fractional D32. A World
    // GTE draw at the floor of that value must stay occluded.
    auto mesh=std::make_shared<author::MeshGeometry>();
    for(const auto [x,y]:std::array<std::array<float,2>,4>{{{-1,1},{1,1},{-1,-1},{1,-1}}})
        mesh->vertices.push_back({{x,y,prefix,1},{0,0},{1,1,1,1}});
    mesh->indices={0,1,2,1,3,2};
    const auto image=std::make_shared<const author::RgbaImage>(author::RgbaImage{1,1,
        {{prefix_color&255u,(prefix_color>>8)&255u,(prefix_color>>16)&255u,prefix_color>>24}}});
    author::Group effect;
    effect.surfaces={{{0,0,width,height}}};
    effect.images={{1,author::Image::Rgba{image},1,false}};
    author::Material opaque;
    opaque.depth_write=true;
    effect.passes.emplace_back(author::MeshDraw{0,1,mesh,0,std::uint32_t(mesh->indices.size()),opaque,{},1,1});

    Layer below;below.x=4;below.w=12;below.z=z;below.color=0x80e050a0u;
    Layer passing=below;passing.x=24;passing.z=z+1;passing.color=0x80684828u;
    Layer tied=passing;tied.compare=3;tied.color=0x802080e0u;
    std::array layers{recipe(below,PSMCT32,1),recipe(passing,PSMCT32,2),recipe(tied,PSMCT32,3)};
    const auto endpoint=[&](std::uint64_t picture,float offset,At1VkBuffer probe=nullptr) {
        scene_extent(width,height,width,height);
        screen_prefix(PSMCT32,background,0);
        const auto attachment=scene_attachment_for_color(fixture_color);
        need(attachment.color && append_authored_scene(attachment,std::make_shared<const ::at1::effect_author::Group>(effect),0,0),"publish fractional authored depth");
        // A read at either boundary must observe only the commands before it,
        // even when all of them share the same source position and submission.
        struct Sample { std::array<At1VkTexture,2> views; At1VkBuffer buffer; std::uint64_t offset; };
        const auto observe=[&](std::uint64_t at) {
            if (!probe) return;
            auto sample=std::make_shared<Sample>(Sample{{attachment.color,attachment.depth},probe,at});
            need(scene_append(attachment.generation,std::move(sample),
                +[](At1VkEncoder encoder,std::span<const void *const> jobs) noexcept {
                    for (auto job:jobs) {
                        const auto &s=*static_cast<const Sample *>(job);
                        copy_planes(encoder,s.buffer,s.views,width,height,1,s.offset);
                    }
                },SceneDepthAccess::read_only),"queue authored/World boundary read");
        };
        observe(0);
        for(auto &layer:std::span(layers).subspan(1))layer.source.model[3][0]=offset;
        for(auto &layer:layers) {
            layer.source.frame=picture;
            layer.source.source.camera.sample=picture;
            gpu::draw_world_geometry(layer.state,layer.source);
        }
        observe(width*height*8);
        return seal_material_endpoint(picture);
    };
    const auto verify=[&](const Pixels &actual,float offset,const char *label) {
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const bool visible=x+.5f>=passing.x+offset && x+.5f<passing.x+offset+passing.w &&
                y+.5f>=passing.y && y+.5f<passing.y+passing.h;
            const auto color=visible ? passing.color : prefix_color;
            const auto depth=visible ? passing.z*depth_unit : prefix;
            const auto at=y*width+x;
            // The bound allows raster interpolation round-off while still
            // distinguishing the fractional prefix from either integer code.
            const bool depth_matches=std::abs(actual.depth[at]-depth)<=depth_unit/16;
            if(actual.color[at]!=color || !depth_matches) {
                std::cerr<<label<<" pixel "<<x<<','<<y<<" got="<<std::hex<<actual.color[at]
                    <<" expected="<<color<<std::dec<<" depth="<<actual.depth[at]<<" expected="<<depth<<'\n';
                throw std::runtime_error("fractional D32 prefix changed World visibility or strict depth ties");
            }
        }
    };
    constexpr float displacement=16.f;
    const auto left=endpoint(1,0.f);
    verify(left.pixels,0.f,"left source canonical depth");
    const auto right=endpoint(2,displacement);
    verify(right.pixels,displacement,"right source canonical depth");

    const auto output=material_sample_target(left);
    constexpr VisualFixturePhase first{1,4},abandoned{3,4},middle{2,4};
    MaterialSample pending(left,right,*output,first);
    MaterialSample(left,right,*output,abandoned).discard();
    verify(pending.read_output(*output),displacement/4.f,
           "discarded recording cannot affect a pending pose");
    verify(sample_material_endpoints(left,right,*output,middle),displacement/2.f,
           "a later submitted pose still draws its own color and depth");
    verify(sample_material_endpoints(left,right,*output,abandoned),displacement*3.f/4.f,
           "a discarded pose can be recorded afresh and displayed");

    constexpr unsigned pixels=width*height;
    std::array<unsigned,4*pixels> samples{};
    const vulkan_test::Readback probe(g_device,sizeof samples);
    const auto observed=endpoint(3,0.f,probe.get());
    verify(observed.pixels,0.f,"World after ordered effect read");
    need(probe.read(sizeof samples,samples.data(),last_submission),"ordered color and D32 reads");
    for(unsigned i=0;i<pixels;++i) {
        need(samples[i]==prefix_color && std::abs(std::bit_cast<float>(samples[pixels+i])-prefix)<=depth_unit/16,
             "first read must see the fractional depth and color before World");
        need(samples[2*pixels+i]==observed.pixels.color[i] &&
             samples[3*pixels+i]==std::bit_cast<unsigned>(observed.pixels.depth[i]),
             "second read must see the World result before the seal");
    }
    std::puts("PASS PC depth domain: authored fractional D32 occludes a lower World draw and preserves strict ties in both sources and interior poses.");
}
} // namespace pc_material_test
