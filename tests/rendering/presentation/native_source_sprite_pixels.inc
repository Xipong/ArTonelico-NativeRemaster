// Check the immutable inputs retained by two adjacent Screen paints. In this
// material CT24 masks alpha, depth is read-only and texel RGB ignores vertex alpha.
static void retained_source_over_sprites() {
    using namespace live;
    OwnedScene scene;
    auto texture=std::make_shared<DecodedTexture>();
    texture->alpha=pc_material::AlphaRange::constant(128);
    OwnedScene::RasterSetup setup{};
    setup[0]=2u|8u|16u|32u|512u|2048u|8192u;
    setup[3]=PSMCT24;setup[7]=0x44100;
    OwnedScene::Draw draw{};
    draw.texture=texture;draw.destination=true;
    draw.run.look.native_compose=draw.run.look.ct24_sprite=true;
    draw.run.look.mask=7;draw.run.shapes=1;draw.run.vertices=6;
    std::array<Vtx,6> vertices{};
    const auto paint=[&](unsigned alpha) {
        for(auto &v:vertices)v.a=float(alpha);
        scene.hold_draw(draw,setup.data(),vertices);
    };
    paint(0);
    need(scene.actions.empty(),"zero source-over leaves the original CT24 bytes in place");
    paint(128);paint(47);paint(207);
    need(scene.actions.size()==1 && scene.held_setups[0][51]==2 &&
        !std::get<OwnedScene::Draw>(scene.actions[0]).destination,"same RGB never needs a second blend");
    vertices[0].s+=0.5f;paint(47);
    need(scene.actions.size()==2 && std::get<OwnedScene::Draw>(scene.actions.back()).destination,
        "different texel coordinates retain fractional source-over");
    texture=std::make_shared<DecodedTexture>();
    texture->alpha={0,128,true};draw.texture=texture;paint(128);paint(47);
    need(scene.actions.size()==4 && scene.held_setups.back()[51]==0,"mixed texel alpha retains the destination");
}

// Source sprites carry immutable image/palette selections through the actual
// generic scene recorder. The same TEX0 may select independent resources.
void native_source_sprite_pixels() {
    retained_source_over_sprites();
    namespace display=::at1::display_resources;
    namespace source=::at1::hud_source;
    constexpr unsigned width=640,height=448,texture_size=16;
    constexpr std::uint64_t image_a=at1_tim2_transfer::kNativeSourceBit|0x31001u;
    constexpr std::uint64_t image_b=at1_tim2_transfer::kNativeSourceBit|0x31002u;
    constexpr std::uint64_t palette_id=at1_tim2_transfer::kNativeSourceBit|0x32001u;
    const auto pixel=[](unsigned version,unsigned x,unsigned y) {
        return 0x80000000u|((version*47u+x*7u+y*3u)&255u)|
            (((version*23u+x*5u+y*13u)&255u)<<8)|(((version*31u+x*11u+y*17u)&255u)<<16);
    };
    source::enabled.store(true);
    unsigned wrong_pixels=0;
    for(unsigned transform=0;transform<7;++transform)for(unsigned format:{PSMCT32,PSMCT16,PSMCT16S,PSMT8}) {
        const bool indexed=format==PSMT8,packed16=format==PSMCT16 || format==PSMCT16S;
        const bool atlas_edges=transform==4 || transform==6;
        const bool blended=transform>=5;
        constexpr unsigned clear=0x80123456u, alpha=93u;
        const auto texel=[&](unsigned version,unsigned x,unsigned y) {
            if(!atlas_edges)return pixel(version,x,y);
            return x>=3 && x<=6 ? 0x80c08840u+version*8u : 0x803000f0u;
        };
        gpu::restore_display(nullptr);
        gpu::wait_idle();gpu::reset_native_images();
        hw::scene_reset(true);
        hw::scene_extent(width,height,width,height);hw::scene_surface_bindings({});
        display::Owner owner;
        const auto resources=owner.initialize(0xade000,1,
            {width,height,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
            {width,height,true,false});
        gpu::publish_display(owner.turn(0,{true,clear,0},true));
        auto state=gpu::state(140u*32u,PSMCT24);
        state.prim=0x116u;state.texa=0x8000000080ull; // FST, textured DECAL, no blending
        auto &context=state.ctx[0];
        context.native_color=resources->colors[0].value;context.native_depth=resources->depth.value;
        context.native_width=width;context.native_height=height;
        context.frame=140u|(10ull<<16)|(std::uint64_t(PSMCT24)<<24);
        context.zbuf=280u|(std::uint64_t(PSMZ16S&15u)<<24)|(1ull<<32);
        context.xyoffset=(1728u*16u)|(std::uint64_t(1824u*16u)<<32);
        context.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        // Deliberately alias the destination in the old address model.
        // A native asset must never turn into framebuffer feedback.
        context.tex0=(140u*32u)|(std::uint64_t(indexed?2u:1u)<<14)|
            (std::uint64_t(format)<<20)|(4ull<<26)|(4ull<<30)|(1ull<<34)|(1ull<<35)|
            (std::uint64_t(140u*32u)<<37)|(1ull<<61);
        if(blended) {
            state.prim|=1u<<6; // ABE
            context.tex0&=~(3ull<<35); // MODULATE component and alpha
            context.test=0x30000; // Z enabled, ALWAYS, masked writes
            context.alpha=transform==5 ? 0x44u : 0x48u; // (Cs-Cd)*As+Cd or Cs*As+Cd
        }
        context.clamp=0; // mirrored retail UVs include one repeat period
        if(atlas_edges)context.tex1=1u<<5; // linear magnification
        if(transform==6)context.tex1|=1u<<6; // same filter for minification, no mip policy
        const auto publish=[&](std::uint64_t object,unsigned version,unsigned bank) {
            std::vector<std::uint8_t> bytes(texture_size*texture_size*(indexed?1u:packed16?2u:4u));
            for(unsigned y=0;y<texture_size;++y)for(unsigned x=0;x<texture_size;++x) {
                const auto i=y*texture_size+x,color=texel(version,x,y);
                if(indexed)bytes[i]=std::uint8_t(i);
                else if(packed16) {
                    const std::uint16_t cell=0x8000u|((color>>3)&31u)|(((color>>11)&31u)<<5)|(((color>>19)&31u)<<10);
                    std::memcpy(bytes.data()+i*2,&cell,2);
                } else std::memcpy(bytes.data()+i*4,&color,4);
            }
            gpu::publish_image({{object,0,0},16,16,format,bytes});
            if(indexed) {
                std::array<unsigned,256> entries{};
                for(unsigned i=0;i<256;++i)
                    entries[(i&~24u)|((i&8u)<<1)|((i&16u)>>1)]=texel(version,i%16,i/16);
                gpu::publish_image({{palette_id,1,bank},16,16,PSMCT32,
                    {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
            }
        };
        ++::ps2::renderer::g_setup_generation;
        const auto draw=[&](unsigned ordinal,std::uint64_t object,unsigned bank) {
            const double size=transform==3?32:16;
            const bool mirror=(ordinal&1u)!=0;
            const auto u=atlas_edges ? (mirror ? 22.5 : 3.5) : (transform==1 ? 31.5 : .5);
            const auto du=atlas_edges ? (mirror ? -4. : 4.) : (transform==1 ? -16. : 16.);
            auto vertices=gpu::make_sprite({double(1728+ordinal*32),1824,size,size,
                u,transform==2?31.5:.5,du,transform==2?-16.:16.},0x80808080u);
            if(blended)for(auto &vertex:vertices)vertex.a=alpha;

            source::TextureSource sample{context.tex0,{object,0,0},{}};
            if(indexed)sample.palette={{palette_id,1,bank},0,256,0,0,scene_source::PaletteSource::Order::index8};
            const auto period=mirror ? texture_size : 0u;
            // Keep the last sprite unbounded to check that the edge policy
            // lives with its draw and that this fixture exposes outside taps.
            gpu::draw(state,vertices.data(),2,sample,atlas_edges && ordinal<3 ? (period+3)|((period+7)<<16) : 0);

        };
        publish(image_a,1,0);publish(image_b,2,1);
        draw(0,image_a,0);draw(1,image_b,1);draw(2,image_a,0);
        // The clipped and unclipped atlas draws share the same resident
        // binding and setup. Other cases exercise image revision retention.
        if(!atlas_edges)publish(image_a,3,0);
        draw(3,image_a,0);
        gpu::retire_images(image_a);gpu::retire_images(image_b);gpu::retire_images(palette_id);
        for(unsigned ordinal=0;ordinal<4;++ordinal) {
            const auto actual=gpu::capture_span({resources,resources->colors[0],ordinal*2,1}).rgb;
            need(actual.size()==768,
                "capture source-owned sprite after image retirement");
            if(blended && hw::g_native_color_state) {
                hw::Look expected;
                expected.native_compose=expected.ct24_sprite=expected.blend=true;
                expected.mask=7;
                if(transform==6) { expected.dst=hw::kOne;expected.premul=1; }
                need(hw::g_gpu.pipelines.contains(hw::pipe_key(expected,false,false)),
                     "native source draw selects the CT24 sprite shader");
            }
            const auto version=ordinal==1 ? 2u : ordinal==3 && !atlas_edges ? 3u : 1u;
            for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x) {
                // The stretched rectangle keeps its existing continuous
                // chart: floor(.5 + (pixel + .5)/2). Unit sprites own
                // exact source cells, including either mirrored axis.
                const auto tx=transform==1?15-x:transform==3?(x+1)/2:x;
                const auto ty=transform==2?15-y:transform==3?(y+1)/2:y;
                const auto sampled=texel(version,atlas_edges ? 3 : tx,ty)&
                    (packed16?0xfff8f8f8u:0xffffffffu);
                auto expected=sampled;
                if(blended) {
                    expected=0;
                    for(unsigned lane=0;lane<3;++lane) {
                        const int src=(sampled>>(lane*8))&255u, dst=(clear>>(lane*8))&255u;
                        const int factor=transform==5 ? src-dst : src;
                        const auto code=std::clamp(dst+((factor*int(alpha))>>7),0,255);
                        expected|=unsigned(code)<<(lane*8);
                    }
                }
                if(atlas_edges && ordinal==3 && x>=12) {
                    if(x==15)need(actual[(y*16+x)*3]!=std::uint8_t(expected),
                                  "unbounded sprite still blends the adjacent atlas color");
                    continue;
                }
                for(unsigned lane=0;lane<3;++lane) {
                    if(actual[(y*16+x)*3+lane]!=std::uint8_t(expected>>(lane*8))) {
                        if(wrong_pixels++<40)std::cerr<<"sprite pixel format="<<format<<" transform="<<transform<<" ordinal="<<ordinal
                            <<" xy="<<x<<','<<y<<" lane="<<lane<<" actual="
                            <<unsigned(actual[(y*16+x)*3+lane])<<" expected="<<unsigned(std::uint8_t(expected>>(lane*8)))<<'\n';
                    }
                }
            }
        }
    }
    source::enabled.store(false);
    need(!wrong_pixels,"source sprite changed nearest texels, image identity or palette generation");
    std::cout<<"native source sprite pixels PASS: CT32/CT16/CT16S/T8, palette revisions, mirrored/stretched draws and linear atlas edges\n";
}
