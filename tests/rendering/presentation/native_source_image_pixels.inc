// Source-only images, palette selections and every mip level enter the actual
// World renderer by native identity. The old linear IMAGE path is an exact
// raster oracle; independent sample colors make that comparison non-vacuous.
void native_source_image_pixels() {
    namespace display=::at1::display_resources;
    using namespace live;
    constexpr unsigned width=640,height=448,plane=width*height;
    constexpr std::uint64_t object=at1_tim2_transfer::kNativeSourceBit|0x10001u;
    constexpr std::uint64_t palette_object=at1_tim2_transfer::kNativeSourceBit|0x20001u;
    constexpr unsigned source_block=448u*32u,palette_block=480u*32u;
    constexpr unsigned background=0x00132040u,changed=0x0031577bu;
    constexpr std::array<unsigned,7> colors{0x80102030u,0x80304050u,0x80506070u,
        0x80708090u,0x8090a0b0u,0x80b0c0d0u,0x80d0e0f0u};
    constexpr std::array<unsigned,7> indices{8,16,24,40,48,56,72};
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    struct Selection {int lod16;unsigned filter,color;};
    constexpr Selection selections[]{
        {0,2,colors[0]}, {16,2,colors[1]}, {32,2,colors[2]},
        {96,2,colors[6]}, {40,2,colors[3]},
        {24,3,0x80405060u}, {88,3,0x80c0d0e0u},
        {-16,3,colors[0]}, {144,3,colors[6]},
    };
    using Pixels=std::vector<unsigned>;
    const auto read=[&] {
        gpu::wait_idle(); // execute IMAGE/CLUT and World operations in their production order
        hw::scene_prepare(nullptr);
        need(SC.gen && SC.gen->w==int(width) && SC.gen->h==int(height),"source-only World surface extent");
        Pixels result(plane*3);
        const auto output=gpu::make_buffer(result.size()*sizeof(unsigned),
            At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        if(const auto pass=hw::scene_encode(encoder,~0u,nullptr,nullptr)) {
            at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        }
        unsigned lane=0;
        for(const auto texture:{SC.gen->color,SC.gen->depth_owner->integer,SC.gen->depth}) {
            auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=texture;
            if(lane==2)from.aspect=At1HalTextureAspect_DepthOnly;
            auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=output;
            to.layout={std::uint64_t(lane++)*plane*sizeof(unsigned),width*sizeof(unsigned),height};
            const At1HalExtent3D extent{width,height,1};
            at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
        }
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        need(command && at1HalSubmit(g_queue,1,&command),"submit source-only World pixels");
        at1HalCommandBufferRelease(command);at1HalEncoderRelease(encoder);hw::scene_submitted();
        need(read_replay_buffer(output,result.size()*sizeof(unsigned),result.data()),"read source-only World planes");
        at1HalBufferRelease(output);
        return result;
    };
    for(bool indexed:{false,true}) {
        Pixels reference;
        for(bool native:{false,true}) {
            gpu::write_state(std::vector<unsigned>(kMemorySize/4),1,std::vector<unsigned>(512));
            hw::scene_reset(true);hw::scene_motion_capture(false);
            hw::scene_extent(width,height,width,height);hw::scene_surface_bindings({});
            measure_display_imports=true;display_memory_imports=0;
            const auto uploads=gpu::g_dispatches[gpu::kUpload],palettes=gpu::g_dispatches[gpu::kLoadClut];
            display::Owner owner;
            owner.initialize(0xade000,1,{width,height,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
                {width,height,true,false});
            gpu::publish_display(owner.turn(0,{true,background|0x80000000u,0},true));

            const auto format=indexed ? PSMT8 : PSMCT32;
            const auto publish=[&](unsigned level,unsigned color) {
                const unsigned w=std::max(1u,64u>>level),h=std::max(1u,32u>>level);
                std::vector<std::uint8_t> bytes(w*h*(indexed?1u:4u));
                for(unsigned i=0;i<w*h;++i) {
                    if(indexed)bytes[i]=indices[level];
                    else std::memcpy(bytes.data()+i*4,&color,4);
                }
                if(native)gpu::publish_image({{object+level,0,0},w,h,format,0xdeadbeefu,0,bytes,false});
                else {
                    State transfer{};
                    transfer.bitbltbuf=(std::uint64_t(source_block+level*128u)<<32)|
                        (std::uint64_t(indexed?2u:1u)<<48)|(std::uint64_t(format)<<56);
                    transfer.trxreg=w|(std::uint64_t(h)<<32);
                    gpu::image_begin(transfer);gpu::image_data(bytes.data(),bytes.size());
                }
                std::fill(bytes.begin(),bytes.end(),0xec); // author reuses its payload before encoding
            };
            const auto publish_palette=[&](unsigned bank,bool replace) {
                std::array<unsigned,256> entries{};entries.fill(0x80fedcbau);
                for(unsigned level=0;level<colors.size();++level) {
                    const auto i=indices[level],at=(i&~0x18u)|((i&8u)<<1)|((i&16u)>>1);
                    entries[at]=replace ? changed|0x80000000u : colors[level];
                }
                const std::span<const std::uint8_t> bytes{reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries};
                if(native)gpu::publish_image({{palette_object,1,bank},16,16,PSMCT32,0xcafebabeu,0,bytes,false});
                else {
                    State transfer{};transfer.bitbltbuf=(std::uint64_t(palette_block)<<32)|(1ull<<48);
                    transfer.trxreg=16|(16ull<<32);gpu::image_begin(transfer);gpu::image_data(bytes.data(),bytes.size());
                }
                entries.fill(0xeeeeeeeeu);
            };
            for(unsigned level=0;level<colors.size();++level)publish(level,colors[level]);
            if(indexed)publish_palette(3,false);
            auto state=gpu::state(140u*32u,PSMCT24);
            state.prim=3u|16u;state.colclamp=1;
            auto &context=state.ctx[0];
            context.frame=140u|(10ull<<16)|(std::uint64_t(PSMCT24)<<24);
            context.zbuf=280u|(std::uint64_t(PSMZ16S&15u)<<24);context.test=0x30000;
            context.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
            context.tex0=(native?0x3fffu:source_block)|(std::uint64_t(indexed?2u:1u)<<14)|
                (std::uint64_t(format)<<20)|(6ull<<26)|(5ull<<30)|(1ull<<34)|(1ull<<35)|
                (std::uint64_t(native?0x3ffeu:palette_block)<<37);
            context.clamp=1u|(1u<<2);
            for(unsigned level=1;level<colors.size();++level) {
                const auto descriptor=std::uint64_t(native ? 0x3fffu-level : source_block+level*128u)|
                    (std::uint64_t(indexed?2u:1u)<<14);
                (level<=3 ? context.miptbp1 : context.miptbp2)|=descriptor<<(((level-1)%3)*20);
            }
            auto geometry=std::make_shared<scene_source::WorldGeometry>();
            geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
            for(unsigned i=0;i<3;++i) {
                auto &vertex=geometry->vertices[i];
                vertex.local={i==1?20.f:2.f,i==2?20.f:2.f,32.f,1.f};
                vertex.uv={.25f,.25f};vertex.rgba=0x80808080u;
            }
            scene_source::WorldDraw source;
            source.instance=source.resource=77;source.lifetime=55;source.frame=1;
            source.geometry=geometry;source.prim=state.prim;source.space=scene_source::WorldSpace::world;
            source.source.version=scene_source::qmap_version;source.source.kind=scene_source::actor_strip;
            auto &camera=source.source.camera;
            camera.identity=camera.generation=camera.sample=1;camera.view=camera.projection=identity;
            if(native) {
                source.image_source={object,0,0};
                for(unsigned level=1;level<colors.size();++level)source.mip_sources[level-1]={object+level,0,0};
            }
            const auto select_palette=[&](unsigned bank) {
                if(native)source.palette_source={{palette_object,1,bank},0,256,0,0,scene_source::PaletteSource::Order::index8};
                else gpu::load_clut(context.tex0,0);
            };
            if(indexed)select_palette(3);
            ps2::state::Writer saved;
            if(native)gpu::image_state(saved);
            std::vector<unsigned> expected;
            const auto draw=[&](int lod16,unsigned filter,unsigned color) {
                context.tex1=1ull|(6ull<<2)|(std::uint64_t(filter)<<6)|(std::uint64_t(lod16&4095)<<32);
                source.model[3][0]=float(expected.size()*24);++source.frame;++camera.sample;
                gpu::draw_world_geometry(state,source);expected.push_back(color&0xffffffu);
            };
            for(const auto selection:selections)draw(selection.lod16,selection.filter,selection.color);
            if(native)gpu::retire_images(0); // manager reset must preserve a separate native source namespace
            draw(32,2,colors[2]);
            if(indexed) {publish_palette(4,true);select_palette(4);}
            else publish(2,changed|0x80000000u);
            draw(32,2,changed);
            if(native) {
                for(unsigned level=0;level<colors.size();++level)gpu::retire_images(object+level);
                gpu::retire_images(palette_object);
                ps2::state::Reader restore(saved.out.data(),saved.out.size());gpu::image_state(restore);
                source.instance+=1000;
            } else {
                for(unsigned level=0;level<colors.size();++level)publish(level,colors[level]);
                if(indexed)publish_palette(3,false);
            }
            if(indexed)select_palette(3);
            draw(32,2,colors[2]);
            if(indexed) {
                if(native) {
                    // Inherited palette values must survive independently of
                    // their source image and the physical CLUT. Save, mutate,
                    // then restore without any packed-memory checkpoint.
                    need(gpu::select_palette(source.palette_source),"native inherited palette selection failed");
                    ps2::state::Writer inherited;
                    gpu::image_state(inherited);
                    publish_palette(4,true);
                    select_palette(4);
                    need(gpu::select_palette(source.palette_source),"changed inherited palette selection failed");
                    gpu::retire_images(palette_object);
                    ps2::state::Reader restore(inherited.out.data(),inherited.out.size());
                    gpu::image_state(restore);
                    source.palette_source={};
                }
                draw(32,2,colors[2]);
            }
            const auto actual=read();
            for(unsigned i=0;i<expected.size();++i) {
                const unsigned at=6u*width+6u+i*24u;
                if(actual[at]!=expected[i] || actual[at+plane]!=32u ||
                   actual[at+2*plane]!=std::bit_cast<unsigned>(32.f/16777216.f)) {
                    std::cerr<<"source-only "<<native<<" indexed "<<indexed<<" sample "<<i
                        <<" got 0x"<<std::hex<<actual[at]<<" expected 0x"<<expected[i]<<std::dec<<'\n';
                    need(false,"native source mip, palette or retained revision selected wrong pixels");
                }
            }
            need(actual[400*width+600]==background && actual[400*width+600+plane]==0,
                 "native source draw changed unrelated surface pixels");
            if(native) {
                need(actual==reference,"source-only World RGBA/raw/float Z differs from original IMAGE result");
                need(gpu::g_dispatches[gpu::kUpload]==uploads && gpu::g_dispatches[gpu::kLoadClut]==palettes,
                     "source-only World still dispatched packed IMAGE or CLUT work");
                need(display_memory_imports==0,"source-only World still imported packed source memory");
            } else {
                need(gpu::g_dispatches[gpu::kUpload]>uploads && display_memory_imports>0,
                     "original source reference did not execute packed uploads and imports");
                reference=actual;
            }
            measure_display_imports=false;
        }
    }
    std::puts("Source-only World: seven native mip IDs, fractional LOD, explicit palettes, queued revisions, manager reset and restore preserve exact planes with no packed imports.");
}
