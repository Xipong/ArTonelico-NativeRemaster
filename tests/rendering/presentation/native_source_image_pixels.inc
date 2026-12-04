// Images, palette selections and every mip level enter the actual World
// renderer by native identity. Independent sample colors cover mip selection,
// filtering, retained revisions and both depth planes.
void native_source_image_pixels() {
    namespace display=::at1::display_resources;
    using namespace live;
    constexpr unsigned width=640,height=448,plane=width*height;
    constexpr std::uint64_t object=at1_tim2_transfer::kNativeSourceBit|0x10001u;
    constexpr std::uint64_t palette_object=at1_tim2_transfer::kNativeSourceBit|0x20001u;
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
    const auto read=[&](std::uint64_t resource) {
        gpu::wait_idle();
        hw::scene_prepare();
        Pixels result(plane*3);
        const auto output=gpu::make_buffer(result.size()*sizeof(unsigned),
            At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        if(const auto pass=hw::scene_encode(encoder,~0u,nullptr,nullptr)) {
            at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        }
        hw::scene_export_depth(encoder,resource);
        const auto surface=hw::scene_read_surface(resource);
        need(surface.color && surface.color.width==width && surface.color.height==height,"native World surface extent");
        unsigned lane=0;
        for(const auto texture:{surface.color.color,surface.integer,surface.depth}) {
            auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=texture;
            if(lane==2)from.aspect=At1HalTextureAspect_DepthOnly;
            auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=output;
            to.layout={std::uint64_t(lane++)*plane*sizeof(unsigned),width*sizeof(unsigned),height};
            const At1HalExtent3D extent{width,height,1};
            at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
        }
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        need(command && at1HalSubmit(g_device,1,&command),"submit source-only World pixels");
        at1HalCommandBufferRelease(command);at1HalEncoderRelease(encoder);hw::scene_submitted();
        need(read_replay_buffer(output,result.size()*sizeof(unsigned),result.data()),"read source-only World planes");
        at1HalBufferRelease(output);
        return result;
    };
    for(bool indexed:{false,true}) {
        gpu::wait_idle();gpu::restore_display(nullptr);gpu::reset_native_images();
        hw::scene_reset(true);hw::scene_motion_capture(false);
        hw::scene_extent(width,height,width,height);hw::scene_surface_bindings({});
        display::Owner owner;
        const auto resources=owner.initialize(0xade000,1,{width,height,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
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
            gpu::publish_image({{object+level,0,0},w,h,format,bytes});
            std::fill(bytes.begin(),bytes.end(),0xec); // author reuses its payload before encoding
        };
        const auto publish_palette=[&](unsigned bank,bool replace) {
            std::array<unsigned,256> entries{};entries.fill(0x80fedcbau);
            for(unsigned level=0;level<colors.size();++level) {
                const auto i=indices[level],at=(i&~0x18u)|((i&8u)<<1)|((i&16u)>>1);
                entries[at]=replace ? changed|0x80000000u : colors[level];
            }
            const std::span<const std::uint8_t> bytes{reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries};
            gpu::publish_image({{palette_object,1,bank},16,16,PSMCT32,bytes});
            entries.fill(0xeeeeeeeeu);
        };
        for(unsigned level=0;level<colors.size();++level)publish(level,colors[level]);
        if(indexed)publish_palette(3,false);
        auto state=gpu::state(140u*32u,PSMCT24);
        state.prim=3u|16u;state.colclamp=1;
        auto &context=state.ctx[0];
        context.native_color=resources->colors[0].value;context.native_depth=resources->depth.value;
        context.native_width=width;context.native_height=height;
        context.frame=140u|(10ull<<16)|(std::uint64_t(PSMCT24)<<24);
        context.zbuf=280u|(std::uint64_t(PSMZ16S&15u)<<24);context.test=0x30000;
        context.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        context.tex0=0x3fffu|(std::uint64_t(indexed?2u:1u)<<14)|
            (std::uint64_t(format)<<20)|(6ull<<26)|(5ull<<30)|(1ull<<34)|(1ull<<35)|
            (std::uint64_t(0x3ffeu)<<37);
        context.clamp=1u|(1u<<2);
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
        source.image_source={object,0,0};
        for(unsigned level=1;level<colors.size();++level)source.mip_sources[level-1]={object+level,0,0};
        const auto select_palette=[&](unsigned bank) {
            source.palette_source={{palette_object,1,bank},0,256,0,0,scene_source::PaletteSource::Order::index8};
        };
        if(indexed)select_palette(3);
        ps2::state::Writer saved;
        gpu::image_state(saved);
        std::vector<unsigned> expected;
        const auto draw=[&](int lod16,unsigned filter,unsigned color) {
            context.tex1=1ull|(6ull<<2)|(std::uint64_t(filter)<<6)|(std::uint64_t(lod16&4095)<<32);
            source.model[3][0]=float(expected.size()*24);++source.frame;++camera.sample;
            gpu::draw_world_geometry(state,source);expected.push_back(color&0xffffffu);
        };
        for(const auto selection:selections)draw(selection.lod16,selection.filter,selection.color);
        const auto all_mips=source.mip_sources;
        source.mip_sources={};
        draw(16,1,colors[0]); // TEX1 has a minification filter, but it does not select mip levels.
        draw(-16,3,colors[0]); // Fixed magnification also only samples the base image.
        source.mip_sources[0]=all_mips[0];
        draw(20,2,colors[1]); // Fixed nearest-mip selection rounds down to level one.
        draw(16,3,colors[1]); // Zero trilinear fraction does not read the next level.
        source.mip_sources[1]=all_mips[1];
        draw(24,3,0x80405060u); // A fractional LOD really does reach level two.
        source.mip_sources=all_mips;
        gpu::retire_images(0); // manager reset must preserve a separate native source namespace
        draw(32,2,colors[2]);
        if(indexed) {publish_palette(4,true);select_palette(4);}
        else publish(2,changed|0x80000000u);
        draw(32,2,changed);
        {
            for(unsigned level=0;level<colors.size();++level)gpu::retire_images(object+level);
            gpu::retire_images(palette_object);
            ps2::state::Reader restore(saved.out.data(),saved.out.size());gpu::image_state(restore);
            source.instance+=1000;
        }
        if(indexed)select_palette(3);
        draw(32,2,colors[2]);
        if(indexed) {
            {
                // Inheritance belongs to the source material. The native
                // image snapshot restores its palette resource, while the
                // immutable owner retains the exact bank selection.
                auto material=std::make_shared<scene_source::WorldMaterial>();
                material->palette_source=source.palette_source;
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
                need(gpu::select_palette(material->palette_source),"restored native palette is unavailable");
                bool refused=false;
                try { gpu::draw_world_geometry(state,source); }
                catch(const std::logic_error &) { refused=true; }
                need(refused,"palette cache supplied an unowned inherited palette");
                source.material=std::move(material);
            }
            draw(32,2,colors[2]);
        }
        const auto actual=read(resources->colors[0].value);
        for(unsigned i=0;i<expected.size();++i) {
            const unsigned at=6u*width+6u+i*24u;
            if(actual[at]!=expected[i] || actual[at+plane]!=32u ||
               actual[at+2*plane]!=std::bit_cast<unsigned>(32.f/16777216.f)) {
                std::cerr<<"native source indexed "<<indexed<<" sample "<<i
                    <<" got 0x"<<std::hex<<actual[at]<<" expected 0x"<<expected[i]<<std::dec<<'\n';
                need(false,"native source mip, palette or retained revision selected wrong pixels");
            }
        }
        need(actual[400*width+600]==background && actual[400*width+600+plane]==0,
             "native source draw changed unrelated surface pixels");
    }
    std::puts("Source-only World: seven native mip IDs, fractional LOD, explicit palettes, queued revisions, manager reset and restore preserve exact color and depth planes.");
}
