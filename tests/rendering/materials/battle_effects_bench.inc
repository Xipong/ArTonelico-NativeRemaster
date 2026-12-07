// Fixed stress reconstructions, not captures of projection or battle state.
// Render original World particles and an arena-sized ordered feedback stack.
namespace pc_material_test {
void battle_effects_bench(std::string_view workload,const char *image_file,unsigned warmup,unsigned samples) {
    constexpr unsigned w=2560,h=1440,tex=128,sx=w/width,sy=h/height;
    const bool particles=workload=="hypnos-particles";
    need(particles || workload=="arena-feedback","unknown battle effect workload");
    initialize(PSMCT24,w,h,PSMZ16S);
    need(at1VkTextureGetWidth(SC.gen->color)==w && at1VkTextureGetHeight(SC.gen->color)==h,
         "battle fixture requires native QHD");
    const auto image_base=at1_tim2_transfer::kNativeSourceBit|0x5050;
    const unsigned material_count=particles ? 2 : 1;
    std::array<std::uint8_t,2*tex*tex*4> rgba{};
    if (std::string_view(image_file)!="-") {
        std::ifstream input(image_file,std::ios::binary);
        need(input.read(reinterpret_cast<char *>(rgba.data()),rgba.size()).good() &&
             input.peek()==std::char_traits<char>::eof(),"two exact RGBA8 retail textures required");
    } else for (unsigned page=0;page<2;++page) for (unsigned y=0;y<tex;++y) for (unsigned x=0;x<tex;++x) {
        const int dx=int(x)-64,dy=int(y)-64;
        const int radius=dx*dx+dy*dy;
        const auto i=4*(page*tex*tex+y*tex+x);
        rgba[i]=std::uint8_t(124u+page*44u+(x&31u));
        rgba[i+1]=std::uint8_t(53u+(y&31u));
        rgba[i+2]=std::uint8_t(158u+(y&63u));
        rgba[i+3]=std::uint8_t(std::clamp((4096-radius)/28,0,128));
    }
    for (unsigned i=0;i<material_count;++i)
        gpu::publish_image({{image_base+i,0,0},tex,tex,PSMCT32,
            std::span(rgba).subspan(i*tex*tex*4,tex*tex*4)});

    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    mesh->revision=1;mesh->count=4;mesh->topology=scene_source::WorldTopology::strip;
    for (unsigned i=0;i<4;++i) {
        auto &v=mesh->vertices[i];
        v.local={(i&1)?1.f:-1.f,(i&2)?1.f:-1.f,0,1};
        v.uv={float(i&1),float((i>>1)&1)};v.rgba=0x80808080u;v.fog=255.f;
    }
    Layer occluder;
    occluder.x=25;occluder.y=9;occluder.w=6;occluder.h=27;occluder.z=900;
    occluder.color=0x804fa367;
    auto blocker=recipe(occluder,PSMCT24,0x5000,PSMZ16S);

    const unsigned count=particles ? 68u : 12u;
    std::vector<Recipe> effects;
    for (unsigned i=0;i<count;++i) {
        Layer layer;
        // The particle workload is anchored to the 68 matching
        // strips retained from frame 30525; no source coordinates are assumed.
        layer.x=8+float((i*7)%27);layer.y=6+float((i*11)%18);
        layer.w=particles ? 26.f+float(i%5) : 92.f;
        layer.h=particles ? 23.f+float(i%3) : 67.f;
        layer.z=200+float(i*3);
        layer.zwrite=false;
        layer.blend=particles ? Blend::add : i%2 ? Blend::reverse_over : Blend::reverse;
        if(!particles) {
            layer.x=-14+float(i%4)*4;layer.y=-9+float(i%3)*3;
        }
        auto item=recipe(layer,PSMCT24,0x6000+i,PSMZ16S);
        auto &source=item.source;
        auto &state=item.state.ctx[0];
        item.state.prim=source.prim=particles ? 0x174u : source.prim|16u;
        state.tex0=(1ull<<14)|(7ull<<26)|(7ull<<30)|(1ull<<34);
        state.tex1=(1u<<5)|(1u<<6);
        state.clamp=1u|(1u<<2);
        source.image_source={image_base+(particles ? i/34 : 0),0,0};
        if(particles) {
            source.geometry=mesh;
            source.space=scene_source::WorldSpace::particle;
            source.source.kind=scene_source::actor_strip;
            source.source.anchor={layer.x+layer.w/2,layer.y+layer.h/2,layer.z,1};
            const float tilt=i%2 ? .6f : -.6f;
            source.particle.extent_rotation={layer.w/2,layer.h/2,.8f,tilt};
            source.uv_transform={float(tex),float(tex),0,0};
            source.tint=70u|(20u<<8)|(150u<<16)|((64u+i%49u)<<24);
        }
        effects.push_back(std::move(item));
    }

    std::uint64_t frame=0;
    const auto render_frame=[&] {
        blocker.source.frame=++frame;
        queue(blocker);
        for (auto &effect:effects) {
            auto &source=effect.source;
            source.frame=frame;
            auto &camera=source.source.camera;
            camera.sample=frame;
            camera.view[3][0]=float(frame%4)*.5f;
            queue(effect);
        }
        submit(encode());
    };
    if (samples) {
        measure_world_frames(warmup,samples,count+1,material_count,workload,render_frame);
        return;
    }
    for (unsigned i=0;i<4;++i)render_frame();
    const auto pixels=read(at1VkBeginEncoding(g_device),SC.gen->color,SC.gen->depth,w,h);
    std::size_t changed=0,covered=0;
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        const auto k=std::size_t(y)*w+x;
        const auto c=pixels.color[k];
        const bool blocked=x>=25*sx && x<31*sx && y>=9*sy && y<36*sy;
        if (blocked) {
            need(c==((background&0xff000000u)|(occluder.color&0xffffffu)),
                 "battle effect changed opaque foreground");
            ++covered;
        } else changed+=c!=background;
        need(pixels.depth[k]==(blocked ? occluder.z*depth_unit : 0.f),
             "transparent battle effect changed the depth plane");
    }
    need(covered==6*sx*27*sy && changed>w*h/20,"battle effect failed to cover the target");
    ::at1::VisualContent color,depth;
    color.bytes(std::as_bytes(std::span(pixels.color)));
    depth.bytes(std::as_bytes(std::span(pixels.depth)));
    std::cout<<"WORLD_PIXELS color="<<color.key()<<" d32="<<depth.key()<<" changed="<<changed<<'\n';
}
}
