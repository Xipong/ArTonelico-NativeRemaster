// Read both planes from the real scene receiver and the published motion pair.
namespace pc_material_test {
struct MaterialEndpoint {
    SceneMotionFrame motion;
    Pixels pixels;
};

void initialize_material_motion(unsigned format) {
    initialize(format);
    // The logical CT24 source preserves the hidden attachment alpha.
    submit(encode(true));
    scene_motion_capture(true);
}

void screen_prefix(unsigned format,unsigned color,unsigned z) {
    auto screen=gpu::state(0,format,width,height);
    auto &raster=screen.ctx[0];
    raster.zbuf=std::uint64_t(PSMZ24&15u)<<24;
    raster.test=(1u<<16)|(1u<<17); // always pass depth
    auto vertices=gpu::make_sprite({0,0,width,height},color);
    for(auto &vertex:vertices) {
        vertex.a=color>>24;
        vertex.z=z;
    }
    gpu::queue_state(screen,vertices,0);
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
    auto motion=take_scene_motion(picture,layout);
    need(motion && motion->scene && motion->target,"publish a retained material endpoint");
    auto pixels=read(encoder,color.color,surface.depth);
    return {std::move(*motion),std::move(pixels)};
}

auto material_sample_target(const MaterialEndpoint &left) {
    const auto &prior=*left.motion.target;
    const auto layout=prior.layout();
    auto descriptor=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    descriptor.size={layout.width,layout.height,1};
    descriptor.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|
        At1HalTextureUsage_CopyDst|At1HalTextureUsage_CopySrc;
    using Texture=std::unique_ptr<std::remove_pointer_t<At1HalTexture>,decltype(&at1HalTextureRelease)>;
    descriptor.format=::at1::wgpu_scene::Painter::depth_format;
    Texture depth(at1HalDeviceCreateTexture(g_device,&descriptor),at1HalTextureRelease);
    descriptor.format=::at1::wgpu_scene::Painter::color_format;
    descriptor.usage|=At1HalTextureUsage_StorageBinding;
    Texture color(at1HalDeviceCreateTexture(g_device,&descriptor),at1HalTextureRelease);
    need(color && depth,"allocate material output color and depth");
    auto output=::at1::wgpu_scene::HeldSceneTarget::retain(layout,UINT64_MAX,color.get(),depth.get(),
        prior.views().depth_max,prior.views().x_scale);
    need(bool(output) && output->disjoint(prior),"retain a disjoint material sample target");
    return output;
}

class MaterialSample {
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1HalEncoder>,decltype(&at1HalEncoderRelease)>;
    using MotionScene=::at1::wgpu_scene::MotionScene;
    std::vector<Encoder> encoders_;
    unsigned used_{};
public:
    MaterialSample(const MaterialEndpoint &left,const MaterialEndpoint &right,
            const ::at1::wgpu_scene::HeldSceneTarget &output,::at1::scene_motion::Sample phase) {
        std::array<At1HalEncoder,MotionScene::max_encoder_count> handles{};
        for(auto &handle:handles) {
            handle=at1HalBeginEncoding(g_device,nullptr);
            need(handle,"open material sample encoder");
            encoders_.emplace_back(handle,at1HalEncoderRelease);
        }
        used_=left.motion.scene->record_ordered(*right.motion.scene,phase,handles,output);
        need(used_ && used_<=handles.size(),"record an interior pose of the published material pair");
    }

    Pixels read_output(const ::at1::wgpu_scene::HeldSceneTarget &output) {
        for(auto &encoder:std::span(encoders_).first(used_-1))submit(encoder.release());
        return read(encoders_[used_-1].release(),output.color(),output.depth());
    }
};

Pixels sample_material_endpoints(const MaterialEndpoint &left,const MaterialEndpoint &right,
        const ::at1::wgpu_scene::HeldSceneTarget &output,::at1::scene_motion::Sample phase) {
    return MaterialSample(left,right,output,phase).read_output(output);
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
    scene_motion_capture(true);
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
    const auto endpoint=[&](std::uint64_t picture,float offset) {
        scene_extent(width,height,width,height);
        screen_prefix(PSMCT32,background,0);
        const auto attachment=scene_attachment_for_color(fixture_color);
        need(attachment.color && append_authored_scene(attachment,effect),"publish fractional authored depth");
        for(auto &layer:std::span(layers).subspan(1))layer.source.model[3][0]=offset;
        for(auto &layer:layers) {
            layer.source.frame=picture;
            layer.source.source.camera.sample=picture;
            gpu::draw_world_geometry(layer.state,layer.source);
        }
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
    need(left.motion.scene->moves_to(*right.motion.scene),"depth fixture publishes moving geometry");
    const auto output=material_sample_target(left);
    for(const auto phase:std::array<::at1::scene_motion::Sample,3>{{{1,4},{3,4},{2,4}}}) {
        const auto offset=displacement*float(phase.offset_ns)/float(phase.span_ns);
        verify(sample_material_endpoints(left,right,*output,phase),offset,"sampled canonical depth");
    }
    scene_motion_capture(false);
    std::puts("PASS PC depth domain: authored fractional D32 occludes a lower World draw and preserves strict ties in both sources and interior poses.");
}
} // namespace pc_material_test
