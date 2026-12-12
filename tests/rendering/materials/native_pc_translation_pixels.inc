// Compare published source endpoints and optional poses with the positions
// and material inputs that the original world instance authored.
namespace pc_translation_test {
using namespace pc_material_test;

void shared_actor_placement() {
    for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize_material_motion(format);
        Layer front;front.x=6;front.y=8;front.w=16;front.h=22;front.z=122;
        front.blend=Blend::over;
        front.image=at1_tim2_transfer::kNativeSourceBit|0x504348534501ull;
        front.texels.fill(0x40735129u);
        auto back=front;
        back.x=13;back.z=120;back.image++;
        back.texels.fill(0x40577540u);
        std::array parts{recipe(back,format,1),recipe(front,format,2)};
        parts[0].source.actor_opacity=96;parts[1].source.actor_opacity=60;
        for(auto &part:parts) {
            part.source.space=scene_source::WorldSpace::billboard;
            part.source.source.kind=scene_source::actor_strip;
        }
        auto camera=parts[0].source.source.camera;
        camera.sample=47;
        scene_source::WorldActorPose pose;
        pose.anchor={8,0,0,1};
        pose.billboard=camera.axes;
        pose.rgba=0x7f808080u;
        std::uint64_t picture=100;
        const auto endpoint=[&](const scene_source::WorldActorPose &sample,bool shared_pose) {
            scene_extent(width,height,width,height);
            screen_prefix(format,background,0);
            ++picture;
            for(const auto &part:parts) {
                if(shared_pose) {
                    gpu::draw_world_geometry(part.state,part.source,&camera,picture,&sample);
                } else {
                    auto explicit_part=part.source;
                    explicit_part.frame=picture;
                    explicit_part.source.camera=camera;
                    explicit_part.anchor=sample.anchor;
                    explicit_part.billboard=sample.billboard;
                    explicit_part.tint=(sample.rgba&0xffffffu)|
                        ((((sample.rgba>>24)*part.source.actor_opacity)/128u)<<24);
                    gpu::draw_world_geometry(part.state,explicit_part);
                }
            }
            return seal_material_endpoint(picture).pixels;
        };
        const auto first=endpoint(pose,false), shared_first=endpoint(pose,true);
        need(first.color==shared_first.color && first.depth==shared_first.depth,
             "shared actor placement changed RGBA or depth on the first source");
        need(std::ranges::any_of(first.depth,[](float depth){return depth!=0.f;}),
             "actor source test has no depth coverage");
        pose.anchor={42,3,0,1};
        pose.billboard[0][0]=-1.f;
        pose.rgba=0x609fa080u;
        const auto moved=endpoint(pose,false), shared_moved=endpoint(pose,true);
        need(moved.color==shared_moved.color && moved.depth==shared_moved.depth,
             "shared actor movement, billboard and fade changed RGBA or depth");
        need(moved.color!=first.color && moved.depth!=first.depth,
             "actor update must change both typed attachments");

    }
    std::puts("PASS PC actor placement: source RGBA and depth match explicit parts after translation, mirroring and fade.");
}

void actor_filter_pixels() {
    initialize(PSMCT32);
    Layer layer;
    layer.x=layer.y=8;layer.w=layer.h=4;layer.linear=true;
    layer.image=at1_tim2_transfer::kNativeSourceBit|0x4143544654ull;
    layer.texels={0x80000000u,0x80f0f0f0u,0x80000000u,0x80f0f0f0u};
    auto sprite=recipe(layer,PSMCT32,1);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*sprite.source.geometry);
    mesh->topology=scene_source::WorldTopology::rectangle;
    mesh->count=2;mesh->vertices[1]=mesh->vertices[4];mesh->vertices[1].uv={2,2};
    sprite.source.geometry=mesh;
    sprite.source.space=scene_source::WorldSpace::billboard;
    sprite.state.prim=sprite.source.prim=0x156;
    const auto check=[&](unsigned kind,unsigned left,unsigned right) {
        sprite.source.source.kind=kind;
        const auto pixels=render({sprite});
        const auto channel=[&](unsigned x){return int(pixels.color[9*width+x]&255u);};
        need(std::abs(channel(9)-int(left))<=1 && std::abs(channel(10)-int(right))<=1,
             "actor shoulders and ordinary billboard filtering must stay distinct");
    };
    // Two pixels per texel. At half a pixel from the boundary the
    // integrated ramp contributes 0.20 / 4 = 5% of the adjacent texel.
    check(scene_source::qmap_rectangle,60,180);
    check(scene_source::actor_sprite,12,228);
    check(scene_source::qmap_rectangle,60,180);
    sprite.state.ctx[0].tex1=0;
    check(scene_source::actor_sprite,0,240);

    // Mirrored indexed strip, as used for palette-backed character parts.
    const auto image=layer.image+1;
    const std::array<std::uint8_t,4> indices{0,1,0,1};
    std::array<unsigned,256> entries{layer.texels[0],layer.texels[1]};
    gpu::publish_image({{image,0,0},2,2,PSMT8,indices});
    gpu::publish_image({{image+1,0,0},256,1,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
    sprite=recipe(layer,PSMCT32,2);
    mesh=std::make_shared<scene_source::WorldGeometry>(*sprite.source.geometry);
    mesh->topology=scene_source::WorldTopology::strip;
    mesh->count=4;mesh->vertices[3]=mesh->vertices[4];
    for(auto &vertex:mesh->vertices)vertex.uv={2-2*vertex.uv[0],2*vertex.uv[1]};
    sprite.source.geometry=mesh;
    sprite.source.space=scene_source::WorldSpace::billboard;
    sprite.state.prim=sprite.source.prim=0x154;
    sprite.source.image_source={image,0,0};
    sprite.source.palette_source={{image+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
    sprite.state.ctx[0].tex0|=std::uint64_t(PSMT8)<<20;
    check(scene_source::actor_sprite,228,12);
    std::puts("PASS actor filtering: rounded 2x shoulders, point shadow, map control and mirrored indexed strip");
}

void instance_motion() {
    actor_filter_pixels();
    shared_actor_placement();
    constexpr float displacement=12.f;
    constexpr unsigned normal_alpha=128,faded_alpha=64;
    constexpr VisualFixturePhase midpoint{1,2};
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


        constexpr VisualFixturePhase quarter{1,4};
        verify(sample_material_endpoints(left,right,*output,quarter),displacement/4,"quarter pose before cancellation");
        {
            // Dropping encoded work must leave the visible image and the
            // inputs needed by the next submitted sample intact.
            const MaterialSample cancelled(left,right,*output,midpoint);
        }
        verify(read(at1VkBeginEncoding(g_device),output->color(),output->depth()),displacement/4,
            "cancelled pose leaves previously submitted pixels intact");
        for(const auto phase:std::array<VisualFixturePhase,5>{{{3,4},midpoint,midpoint,quarter,{3,4}}}) {
            const auto offset=displacement*float(phase.offset_ns)/float(phase.span_ns);
            verify(sample_material_endpoints(left,right,*output,phase),offset,
                "retained translation shifts coverage, color and depth");
        }

        // Reuse the same output for a different successor and the older
        // pair. The same phase must not inherit another pair's pose.
        const auto third=endpoint(3,2*displacement,normal_alpha);
        verify(third.pixels,2*displacement,"new translation endpoint");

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
            const auto pixels=read(at1VkBeginEncoding(g_device),held->motion.target->color(),output->depth());
            need(pixels.color==held->pixels.color,"newer poses preserve the exact held source color");
        }

    }
    std::puts("PASS PC translation: source and sampled CT24/CT32 pixels survive cancelled recordings, phase and successor changes, and later opacity.");
}
} // namespace pc_translation_test
