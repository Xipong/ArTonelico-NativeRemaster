// Source sprites carry immutable image/palette selections through the actual
// generic scene recorder. The same TEX0 may select independent resources.
void native_source_sprite_pixels() {
    namespace display=::at1::display_resources;
    namespace packets=::at1::hud_packets;
    constexpr unsigned width=640,height=448,texture_size=16;
    constexpr std::uint64_t image_a=at1_tim2_transfer::kNativeSourceBit|0x31001u;
    constexpr std::uint64_t image_b=at1_tim2_transfer::kNativeSourceBit|0x31002u;
    constexpr std::uint64_t palette_id=at1_tim2_transfer::kNativeSourceBit|0x32001u;
    constexpr unsigned texture_block=448u*32u,palette_block=480u*32u;
    const auto pixel=[](unsigned version,unsigned x,unsigned y) {
        return 0x80000000u|((version*47u+x*7u+y*3u)&255u)|
            (((version*23u+x*5u+y*13u)&255u)<<8)|(((version*31u+x*11u+y*17u)&255u)<<16);
    };
    packets::enabled.store(true);
    unsigned wrong_pixels=0;
    for(unsigned transform=0;transform<5;++transform)for(bool indexed:{false,true}) {
        std::array<std::array<std::uint8_t,768>,4> reference{};
        for(bool native:{false,true}) {
            gpu::restore_display(nullptr);
            gpu::write_state(std::vector<unsigned>(kMemorySize/4),1,std::vector<unsigned>(512));
            hw::scene_reset(true);hw::scene_motion_capture(false);
            hw::scene_extent(width,height,width,height);hw::scene_surface_bindings({});
            display::Owner owner;
            const auto resources=owner.initialize(0xade000,1,
                {width,height,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
                {width,height,true,false});
            measure_display_imports=measure_native_capture=true;
            display_memory_imports=native_capture_exports=native_capture_packed_copies=0;
            const auto uploads=gpu::g_dispatches[gpu::kUpload],palettes=gpu::g_dispatches[gpu::kLoadClut];
            gpu::publish_display(owner.turn(0,{true,0x80123456u,0},true));
            const auto format=indexed?PSMT8:PSMCT32;
            auto state=gpu::state(140u*32u,PSMCT24);
            state.prim=0x116u; // FST, textured DECAL, no blending
            auto &context=state.ctx[0];
            context.frame=140u|(10ull<<16)|(std::uint64_t(PSMCT24)<<24);
            context.zbuf=280u|(std::uint64_t(PSMZ16S&15u)<<24)|(1ull<<32);
            context.xyoffset=(1728u*16u)|(std::uint64_t(1824u*16u)<<32);
            context.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
            // Deliberately alias the destination in the old address model.
            // A native asset must never turn into framebuffer feedback.
            context.tex0=(native?140u*32u:texture_block)|(std::uint64_t(indexed?2u:1u)<<14)|
                (std::uint64_t(format)<<20)|(4ull<<26)|(4ull<<30)|(1ull<<34)|(1ull<<35)|
                (std::uint64_t(native?140u*32u:palette_block)<<37)|(1ull<<61);
            context.clamp=0; // mirrored retail UVs include one repeat period
            const auto publish=[&](std::uint64_t object,unsigned version,unsigned bank) {
                std::vector<std::uint8_t> bytes(texture_size*texture_size*(indexed?1u:4u));
                for(unsigned y=0;y<texture_size;++y)for(unsigned x=0;x<texture_size;++x) {
                    const auto i=y*texture_size+x,color=pixel(version,x,y);
                    if(indexed)bytes[i]=std::uint8_t(i);
                    else std::memcpy(bytes.data()+i*4,&color,4);
                }
                const auto send=[&](at1_tim2_transfer::SourceIdentity identity,unsigned psm,unsigned bp,
                                    unsigned pitch,std::span<const std::uint8_t> payload) {
                    if(native)gpu::publish_image({identity,16,16,psm,0,0,payload,false});
                    else {
                        State transfer{};transfer.bitbltbuf=(std::uint64_t(bp)<<32)|
                            (std::uint64_t(pitch)<<48)|(std::uint64_t(psm)<<56);
                        transfer.trxreg=16|(16ull<<32);
                        gpu::image_begin(transfer);gpu::image_data(payload.data(),payload.size());
                    }
                };
                send({object,0,0},format,texture_block,indexed?2u:1u,bytes);
                if(indexed) {
                    std::array<unsigned,256> entries{};
                    for(unsigned i=0;i<256;++i)
                        entries[(i&~24u)|((i&8u)<<1)|((i&16u)>>1)]=pixel(version,i%16,i/16);
                    send({palette_id,1,bank},PSMCT32,palette_block,1,
                        {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries});
                    if(!native)gpu::load_clut(context.tex0,0);
                }
            };
            ++::ps2::gs::g_setup_generation;
            const auto draw=[&](unsigned ordinal,std::uint64_t object,unsigned bank) {
                const double size=transform==3?32:16;
                auto vertices=gpu::make_sprite({double(1728+ordinal*32),1824,size,size,
                    transform==1?31.5:.5,transform==2?31.5:.5,
                    transform==1?-16.:16.,transform==2?-16.:16.},0x80808080u);
                packets::Pair pair{};
                for(unsigned i=0;i<2;++i) {
                    auto &p=i?pair.second:pair.first;const auto &v=vertices[i];
                    p.offset=(transform==4?72:48)+i*16;p.owner=0x500000;
                    p.family=transform==4?packets::Family::source_tile:packets::Family::source_sprite;
                    p.frame=1;p.epoch=packets::epoch.load();p.display={640,448,640,448,1};
                    p.original=p.actual=std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);
                    p.texture.tex0=context.tex0;p.texture.image={object,0,0};
                    if(indexed)p.texture.palette={{palette_id,1,bank},0,256,0,0,scene_source::PaletteSource::Order::index8};
                }
                const packets::Scope scope(native?&pair:nullptr);
                gpu::draw(state,vertices.data(),2);
            };
            if(native) {
                publish(image_a,1,0);publish(image_b,2,1);
                draw(0,image_a,0);draw(1,image_b,1);draw(2,image_a,0);
            } else {
                publish(image_a,1,0);draw(0,image_a,0);
                publish(image_b,2,1);draw(1,image_b,1);
                publish(image_a,1,0);draw(2,image_a,0);
            }
            // Queued earlier draws must keep the previous image and selected
            // palette when the owner replaces its current value.
            publish(image_a,3,0);draw(3,image_a,0);
            if(native) {
                gpu::retire_images(image_a);gpu::retire_images(image_b);gpu::retire_images(palette_id);
            }
            for(unsigned ordinal=0;ordinal<4;++ordinal) {
                std::array<std::uint8_t,768> actual{};
                need(gpu::capture_tile({resources,resources->colors[0],ordinal*32,0},actual),
                    "capture source-owned sprite after image retirement");
                const auto version=ordinal==1?2u:ordinal==3?3u:1u;
                for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x) {
                    // The stretched rectangle keeps its existing continuous
                    // chart: floor(.5 + (pixel + .5)/2). Unit sprites own
                    // exact source cells, including either mirrored axis.
                    const auto tx=transform==1?15-x:transform==3?(x+1)/2:x;
                    const auto ty=transform==2?15-y:transform==3?(y+1)/2:y;
                    const auto expected=pixel(version,tx,ty);
                    for(unsigned lane=0;lane<3;++lane) {
                        if(actual[(y*16+x)*3+lane]!=std::uint8_t(expected>>(lane*8))) {
                            if(wrong_pixels++<40)std::cerr<<"sprite pixel native="<<native<<" indexed="<<indexed<<" transform="<<transform<<" ordinal="<<ordinal
                                <<" xy="<<x<<','<<y<<" lane="<<lane<<" actual="
                                <<unsigned(actual[(y*16+x)*3+lane])<<" expected="<<unsigned(std::uint8_t(expected>>(lane*8)))<<'\n';
                        }
                    }
                }
                if(native)need(actual==reference[ordinal],"native sprite differs from ordered IMAGE/CLUT reference");
                else reference[ordinal]=actual;
            }
            if(native)need(gpu::g_dispatches[gpu::kUpload]==uploads && gpu::g_dispatches[gpu::kLoadClut]==palettes &&
                !display_memory_imports && !native_capture_exports && !native_capture_packed_copies,
                "source-owned sprite used packed image, palette, texture import or capture");
            measure_display_imports=measure_native_capture=false;
        }
    }
    packets::enabled.store(false);
    need(!wrong_pixels,"source sprite changed nearest texels, image identity or palette generation");
    std::cout<<"native source sprite pixels PASS: same-TEX0 images, palette revisions, mirrored/stretched/tiled retained draws, no packed reads\n";
}
