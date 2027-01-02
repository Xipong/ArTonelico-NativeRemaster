// Production native display publication against the existing rendered clear
// path. Read every color, exact-depth and fixed-function-depth sample.
void native_display_resource_pixels() {
    namespace display=::at1::display_resources;
    using namespace live;
    constexpr unsigned width=640,height=448,plane=width*height;
    constexpr std::array<unsigned,2> blocks{140u*32u,0};
    constexpr unsigned depth_block=280u*32u;
    constexpr display::SurfaceSpec spec{width,height,display::ColorFormat::rgb8,
                                       display::DepthFormat::unsigned16};
    constexpr display::Scanout scanout{width,height,true,false};
    const std::array<display::Clear,8> clears{{
        {true,0x80000000u,0},{true,0x80000000u,0},
        {true,0x80315273u,0x1234},{true,0x806b2517u,0x5678},
        {false,0x80eeddccu,0xdead},{true,0x8029a4d3u,0x9abc},
        {true,0x805a216fu,0xfffe},{false,0x80abcdefu,0xbeef},
    }};
    using Pixels=std::vector<unsigned>;
    const auto finish=[](At1VkEncoder encoder) {
        const auto command=at1VkEncoderFinish(encoder);
        need(command,"finish display surface operations");
        const auto producing=at1VkSubmit(g_device,1,&command);
        need(producing,"submit display surface operations");
        at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
        hw::scene_submitted();
        return producing;
    };
    const auto read=[&](At1VkTexture color,At1VkTexture raw=nullptr,At1VkTexture depth=nullptr,std::uint64_t resource=0) {
        const unsigned planes=raw ? 3 : 1;
        Pixels result(plane*planes);
        const vulkan_test::Readback buffer(g_device,result.size()*sizeof(unsigned));
        const auto encoder=at1VkBeginEncoding(g_device);
        hw::scene_encode(encoder,~0u);
        if(resource) {
            hw::scene_export_depth(encoder,resource);
            raw=hw::scene_read_surface(resource).integer;
        }
        const std::array textures{color,raw,depth};
        copy_planes(encoder,buffer.get(),std::span(textures).first(planes),width,height,2);
        const auto producing=finish(encoder);
        need(buffer.read(result.size()*sizeof(unsigned),result.data(),producing),
             "read native display surface planes");
        return result;
    };
    const auto current=[&] {
        hw::scene_prepare();
        need(SC.target().gen && SC.target().gen->w==int(width) && SC.target().gen->h==int(height),"display bank extent");
        return read(SC.target().gen->color,SC.target().gen->depth_owner->integer,SC.target().gen->depth,SC.target().gen->color_resource);
    };
    const auto select=[&](unsigned bank,std::uint64_t resource,unsigned serial) {
        SceneDisplay request{resource,width,height,serial};
        const auto picture=hw::scene_picture(request,true,true);
        need(picture.width==width && picture.height==height,"select authored display color by surface ID");
    };
    const auto reset=[&] {
        gpu::wait_idle();gpu::restore_display(nullptr);
        hw::scene_reset(true);
        hw::scene_extent(width,height,width,height);
        hw::scene_surface_bindings({});
    };
    {
        gpu::VisualSceneOutput::SampledImage slot;
        slot.width=width;slot.height=height;
        gpu::WindowPlan window{};
        window.drawable={width,height};
        window.content=1;
        ps2::native_video::BlitParams params{width,height,width,height,ps2::native_video::kOutputDriven};
        slot.paint_serial=0x100000001ull;
        const auto first=gpu::visual::blit_tag(slot,params,window);
        ++slot.paint_serial;
        const auto second=gpu::visual::blit_tag(slot,params,window);
        --slot.paint_serial;
        need(first && second!=first && gpu::visual::blit_tag(slot,params,window)==first,
             "alternating scene recordings preserve the identity of each previous paint");
        slot.base_paint_serial=slot.paint_serial;
        slot.paint_serial+=2;
        slot.changed_pixels=std::array<unsigned,4>{0,0,8,8};
        const auto partial=gpu::visual::blit_tag(slot,params,window);
        using gpu::visual::damage_since;
        need(partial!=first && partial!=second && damage_since(partial,first)==ps2::native_video::PixelRect::from_array(*slot.changed_pixels),
             "damage uses its exact older paint");
        slot.base_paint_serial=slot.paint_serial++;
        slot.changed_pixels=std::array<unsigned,4>{5,9,10,7};
        const auto latest=gpu::visual::blit_tag(slot,params,window);
        need(damage_since(latest,first)==ps2::native_video::PixelRect{0,0,15,16},
             "a swapchain image two paints behind needs both changed rectangles");
        need(!damage_since(latest,second),"an unrelated paint cannot supply preserved pixels");
        params.options^=ps2::native_video::kCubicLook;
        need(!damage_since(gpu::visual::blit_tag(slot,params,window),latest),
             "changing the filter invalidates pixel and damage identities");
    }
    std::array<Pixels,clears.size()> expected;
    // Disabled clears retain this color and the latest shared depth.
    std::array<unsigned,2> color{};
    unsigned raw_z{};
    for(unsigned counter=0;counter<clears.size();++counter) {
        const auto bank=counter&1u;
        if(clears[counter].enabled) {color[bank]=clears[counter].rgba&0xffffffu;raw_z=clears[counter].depth;}
        const std::array wanted{color[bank],raw_z,std::bit_cast<unsigned>(float(raw_z)/16777216.f)};
        expected[counter].resize(plane*3);
        for(unsigned lane=0;lane<wanted.size();++lane)
            std::fill_n(expected[counter].begin()+lane*plane,plane,wanted[lane]);
    }

    reset();
    {
        const SceneSurfaceBinding withdrawn{0x12345000,0x12345200,PSMCT24,PSMZ16S,16,16,false};
        auto restored=withdrawn;
        ++restored.color;
        hw::scene_surface_binding(withdrawn);
        hw::scene_surface_binding(restored);
        hw::scene_surface_bindings({});
        hw::scene_surface_binding(restored);
        hw::scene_submitted();
        need(!native_targets.contains(withdrawn.color) && native_targets.contains(restored.color),
             "handoff retires only withdrawn, unowned targets");
        hw::scene_surface_bindings({});
    }
    {
        auto expired=std::make_shared<int>(1),survivor=std::make_shared<int>(2);
        const SceneSurfaceBinding first{0x12345010,0x12345210,PSMCT24,PSMZ16S,16,16,false};
        auto sibling=first,alone=first;
        ++sibling.color;
        alone.color+=2;++alone.depth;
        std::vector<SceneSurfaceValue> checkpoint;
        for(const auto &binding:{first,sibling,alone}) {
            hw::scene_surface_binding(binding);
            hw::scene_surface_owner(binding.color,expired);
            auto &value=checkpoint.emplace_back();
            value.color_resource=binding.color;value.depth_resource=binding.depth;
            value.width=value.height=value.logical_w=value.logical_h=16;
            value.x_scale=1;value.scale=1;
            value.color.assign(256,0x123456);
            if(binding.color!=sibling.color) {
                value.integer.assign(256,0);value.depth.assign(256,0);
            }
        }
        hw::scene_restore_surface_values(checkpoint);
        const auto original=hw::scene_saved_surface(first.color);
        need(original && hw::scene_saved_surface(sibling.color).depth==original.depth,
             "checkpoint siblings share the first depth payload");
        const auto reject=[&](auto bad) {
            try { hw::scene_restore_surface_values(std::move(bad)); }
            catch(const std::runtime_error &) {
                const auto current=hw::scene_saved_surface(first.color);
                return current.color==original.color && current.depth==original.depth;
            }
            return false;
        };
        auto invalid=checkpoint;
        invalid[1].depth.assign(256,1);
        need(reject(std::move(invalid)),"a second Z payload must not replace the live checkpoint");
        invalid=checkpoint;invalid[0].integer.pop_back();
        need(reject(std::move(invalid)),"a truncated raw plane must not replace the live checkpoint");
        checkpoint[1].color_resource=first.color;
        need(reject(std::move(checkpoint)),"a repeated color must not replace the live checkpoint");
        hw::scene_surface_owner(sibling.color,survivor);
        const auto retained_depth=hw::scene_saved_surface(sibling.color).depth;
        expired.reset();
        hw::scene_submitted();
        need(!hw::scene_saved_surface(first.color) && !hw::scene_saved_surface(alone.color) &&
             retained_depth && hw::scene_saved_surface(sibling.color).depth==retained_depth &&
             !saved_depths.contains(alone.depth),"retiring colors preserves the exact surviving checkpoint Z");
        reset();
    }
    display::Owner owner;
    const auto first=owner.initialize(0xade000,1,spec,scanout);
    std::array<SceneTexture,2> held;
    std::array<Pixels,2> held_pixels;
    for(unsigned counter=0;counter<clears.size();++counter) {
        const auto turn=owner.turn(counter,clears[counter],counter<2);
        const auto bank=turn.draw_bank;
        need(turn.draw_color()==first->colors[bank] && turn.present_color()==first->colors[bank^1u],
             "native display bank selection changed resource identities");
        // Replace the registry while the same source still owns both banks.
        // Its next turn must register both without losing their pixels or Z.
        if(counter==2)hw::scene_surface_bindings({});
        gpu::publish_display(turn);
        SceneDisplay wrong{0xfeed000000000001ull,width,height,counter+1u};
        need(!hw::scene_picture(wrong,true,true).width,"display ignored its explicit surface ID");
        select(bank,turn.draw_color().value,counter+1u);
        if(counter==2 || counter==3) {
            held[bank]=hw::scene_seal_texture();
            need(bool(held[bank]),"retain native display color for a delayed present");
            need(held[bank].color_serial && hw::scene_seal_texture().color_serial==held[bank].color_serial,
                 "two seals of the same immutable color have one display identity");
            held_pixels[bank].assign(expected[counter].begin(),expected[counter].begin()+plane);
        }
        const auto actual=current();
        if(actual!=expected[counter]) {
            const auto mismatch=std::mismatch(actual.begin(),actual.end(),expected[counter].begin());
            std::cerr<<"native display turn "<<counter<<" sample "<<(mismatch.first-actual.begin())
                <<" got 0x"<<std::hex<<*mismatch.first<<" expected 0x"<<*mismatch.second<<std::dec<<'\n';
            need(false,"native display turn differs from rendered original RGBA/raw/float Z");
        }
        if(counter==0) {
            // The first publication advertises both banks. A presentation
            // chart change between their first clears must retain only the
            // initialized bank and let the next authored turn initialize the other.
            hw::scene_extent(width*2,height*2,width,height);
            need(!hw::scene_read_color(first->colors[1].value),
                 "resize initialized a bank that still belongs to the source clear");
            hw::scene_extent(width,height,width,height);
            need(current()==expected[counter],"resize lost the first bank before the second bank's clear");
        }
        if(counter==4) {
            SceneBatch selected{};
            selected.width=width;selected.height=height;
            selected.color_format=PSMCT24;selected.depth_format=PSMZ16S;
            selected.color_resource=turn.draw_color().value;
            selected.depth_resource=turn.resources->depth.value;
            hw::scene_display_target(selected);
            need(current()==expected[counter],"reselecting a native target changed its color or depth");
        }
        if((counter==5 || counter==6) && held[bank]) {
            need(hw::scene_attachment().generation!=held[bank].generation,
                 "writing a published display color did not detach its allocation");
            select(bank,turn.draw_color().value,counter+1u);
            need(hw::scene_seal_texture().color_serial!=held[bank].color_serial,
                 "rewritten color reused an earlier display identity");
        }
        for(unsigned old=0;old<held.size();++old)if(held[old])
            need(read(held[old].color)==held_pixels[old],"a new display turn changed a held previous color");
    }
    const auto replacement=owner.initialize(first->object,1,spec,scanout);
    need(replacement->lifetime!=first->lifetime && replacement->colors[0]!=first->colors[0] &&
         replacement->colors[1]!=first->colors[1] && replacement->depth!=first->depth,
         "display reinitialization reused its retired surface identities");
    for(unsigned bank=0;bank<2;++bank) {
        gpu::publish_display(owner.turn(bank,{true,0x80000000u,0},true));
        select(bank,replacement->colors[bank].value,clears.size()+bank+1u);
        need(current()==expected[bank],"new display lifetime inherited a previous color or depth");
    }
    for(unsigned old=0;old<held.size();++old)
        need(read(held[old].color)==held_pixels[old],"reinitialization destroyed a delayed display picture");

    // Independent color identities retain their contents and immutable
    // versions while sharing one explicitly published depth resource.
    reset();
    display::Owner independent;
    const auto resources=independent.initialize(0xade100,1,spec,scanout);
    std::array<SceneSurfaceBinding,2> bindings{};
    for(unsigned bank=0;bank<2;++bank)
        bindings[bank]={resources->colors[bank].value,resources->depth.value,
            PSMCT24,PSMZ16S,width,height};
    hw::scene_surface_bindings(bindings);
    const auto native_clear=[&](unsigned bank,unsigned rgba,unsigned z,bool initialize) {
        SceneMaterial material{};
        auto state=gpu::state(0,PSMCT24,width,height);
        state.ctx[0].zbuf=(depth_block/32)|(std::uint64_t(PSMZ16S&15u)<<24);
        state.ctx[0].test=0x30000;
        state.ctx[0].scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        material.raster.words=gpu::compiled_material(state,state.prim).setup;
        ScenePrimitive primitive{};
        primitive.geometry=ScenePrimitive::Rectangle{{0.f,0.f},{float(width),float(height)}};
        primitive.bounds={0,0,width-1,height-1};
        primitive.fog[1]=255;
        primitive.rgba[1]=rgba;
        primitive.stq[1][2]=1.f;
        primitive.depth=z;
        SceneBatch draw{};
        draw.primitives={&primitive,1};draw.materials={&material,1};
        draw.width=width;draw.height=height;draw.color_format=PSMCT24;draw.depth_format=PSMZ16S;
        draw.zte=draw.zwrite=true;draw.maxx=width-1;draw.maxy=height-1;
        draw.color_resource=resources->colors[bank].value;draw.depth_resource=resources->depth.value;
        draw.initialize_surfaces=initialize;
        hw::scene_batch(draw,false);
    };
    native_clear(0,0x80315273,0x1234,true);current();
    const auto before=hw::scene_read_color(resources->colors[0].value);
    need(bool(before),"retain independent native color");
    native_clear(1,0x8029a4d3,0x5678,true);current();
    native_clear(0,0x806b2517,0x9abc,false);current();
    for(unsigned bank=0;bank<2;++bank) {
        const auto surface=hw::scene_read_surface(resources->colors[bank].value);
        need(bool(surface),"native object was invalidated by an unrelated legacy placement");
        const auto actual=read(surface.color.color,surface.integer,surface.depth,resources->colors[bank].value);
        const std::array wanted{bank ? 0x29a4d3u : 0x6b2517u,0x9abcu,
            std::bit_cast<unsigned>(float(0x9abc)/16777216.f)};
        for(unsigned lane=0;lane<wanted.size();++lane)
            need(std::ranges::all_of(std::span(actual).subspan(lane*plane,plane),
                 [&](unsigned pixel){return pixel==wanted[lane];}),
                 "independent native color or shared depth changed through a legacy alias");
        select(bank,resources->colors[bank].value,20+bank);
    }
    const auto preserved=read(before.color);
    need(std::ranges::all_of(preserved,[](unsigned pixel){return pixel==0x315273u;}),
         "native object reuse changed an immutable color lease");

    struct Sample {unsigned x,y,w,h,u,v;};
    const auto copy=[&](unsigned destination,unsigned source,std::span<const Sample> samples) {
        hw::scene_extent(width,height,width,height);
        SceneMaterial material{};
        auto state=gpu::state(0,PSMCT24,width,height);
        state.prim=0x116;state.texa=0x8000000080ull;
        state.ctx[0].frame=10ull<<16 | std::uint64_t(PSMCT24)<<24;
        state.ctx[0].zbuf=(depth_block/32)|(std::uint64_t(PSMZ16S&15u)<<24)|(1ull<<32);
        state.ctx[0].scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        // The source is selected exclusively by its object. These unused
        // legacy fields name neither native color's historical placement.
        state.ctx[0].tex0=0x70ull|(1ull<<14)|(1ull<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34);
        material.raster.words=gpu::compiled_material(state,state.prim).setup;
        std::vector<ScenePrimitive> primitives(samples.size());
        for(unsigned i=0;i<samples.size();++i) {
            const auto &p=samples[i];
            auto &r=primitives[i];
            r.geometry=ScenePrimitive::Rectangle{{float(p.x),float(p.y)},{float(p.w),float(p.h)}};
            r.bounds={std::uint16_t(p.x),std::uint16_t(p.y),std::uint16_t(p.x+p.w-1),std::uint16_t(p.y+p.h-1)};
            r.stq[0]={float(p.u*16+8),float(p.v*16+8),0.f};
            r.stq[1]={float((p.u+p.w)*16+8),float((p.v+p.h)*16+8),1.f};
            r.fog[1]=255;
            r.rgba[1]=0x80808080u;
        }
        material.surface=resources->colors[source].value;
        SceneBatch draw{};
        draw.primitives=primitives;
        draw.materials={&material,1};draw.width=width;draw.height=height;draw.color_format=PSMCT24;
        draw.depth_format=PSMZ16S;draw.maxx=width-1;draw.maxy=height-1;
        draw.color_resource=resources->colors[destination].value;draw.depth_resource=resources->depth.value;
        hw::scene_batch(draw,false);
    };
    const std::array patch{Sample{16,16,64,64,0,0}};
    copy(1,0,patch);
    auto sampled=current();
    Pixels wanted_color(plane,0x29a4d3u);
    for(unsigned y=16;y<80;++y)for(unsigned x=16;x<80;++x)wanted_color[y*width+x]=0x6b2517u;
    need(std::equal(wanted_color.begin(),wanted_color.end(),sampled.begin()),
         "named surface sampling used a different legacy source or target");
    const auto before_feedback=hw::scene_read_color(resources->colors[1].value);
    need(bool(before_feedback),"retain source before native self-feedback");
    const auto held_feedback=wanted_color;
    // The second draw reads the first draw result within this same batch.
    const std::array swap{Sample{16,16,64,64,80,16},Sample{80,16,64,64,16,16}};
    copy(1,1,swap);sampled=current();
    for(unsigned y=16;y<80;++y)for(unsigned x=16;x<144;++x)
        wanted_color[y*width+x]=0x29a4d3u;
    if(!std::equal(wanted_color.begin(),wanted_color.end(),sampled.begin())) {
        const auto mismatch=std::mismatch(wanted_color.begin(),wanted_color.end(),sampled.begin());
        std::cerr<<"surface feedback sample "<<(mismatch.first-wanted_color.begin())<<" expected "
            <<std::hex<<*mismatch.first<<" got "<<*mismatch.second<<std::dec<<'\n';
    }
    need(std::equal(wanted_color.begin(),wanted_color.end(),sampled.begin()),
         "native feedback did not read the latest ordered surface version");
    need(read(before_feedback.color)==held_feedback,"feedback changed a retained native source image");
    const std::array whole{Sample{0,0,width,height,0,0}};
    copy(1,0,whole);sampled=current();
    need(std::ranges::all_of(std::span(sampled).first(plane),[](unsigned pixel){return pixel==0x6b2517u;}),
         "whole native surface copy used obsolete address placement");
    for(unsigned lane=1;lane<3;++lane) {
        const auto depth=lane==1 ? 0x9abcu : std::bit_cast<unsigned>(float(0x9abc)/16777216.f);
        need(std::ranges::all_of(std::span(sampled).subspan(lane*plane,plane),
             [&](unsigned pixel){return pixel==depth;}),"native surface sampling changed shared depth");
    }
    // An authored caption can move past both edges of the draw bank.
    auto caption_state=gpu::state(0,PSMCT24,width,height);
    auto &caption_context=caption_state.ctx[0];
    caption_context.native_color=resources->colors[1].value;
    caption_context.native_depth=resources->depth.value;
    caption_context.native_width=width;caption_context.native_height=height;
    caption_context.scissor=(2047ull<<16)|(2047ull<<48);
    caption_context.xyoffset=(1728ull*16)|((1824ull*16)<<32);
    caption_context.alpha=0x44;caption_context.test=0x30000;
    caption_context.zbuf=1ull<<32;
    constexpr unsigned ink=0x80e8b071u;
    at1::native_ui::Canvas caption{int(width)-2,int(height)-2,4,4,std::vector<unsigned>(16,ink)};
    caption.source_paint=at1::native_ui::SourcePaint{caption.x*16,caption.y*16,
        (caption.x+4)*16,(caption.y+4)*16,0,128,true};
    caption.rgba[0]=0x8028709au;
    caption.retain_caption();
    caption.tint=0x80404080u; // source sample becomes exactly 0x8014389a before filtering
    AdmissionWork cold;
    {
        const AdmissionMeasure measure(cold);
        need(gpu::draw_native_ui(ps2::renderer::gpu::canvas_target(caption_state.ctx[0]),caption),"admit source caption crossing the viewport");
        caption.x+=2;caption.source_paint->x0+=32;caption.source_paint->x1+=32;
        need(gpu::draw_native_ui(ps2::renderer::gpu::canvas_target(caption_state.ctx[0]),caption),"admit a fully clipped source caption");
        gpu::wait_idle();
    }
    need(cold.canvas_data_bytes==16*sizeof(unsigned),"upload the immutable caption exactly once");
    sampled[plane-2]=sampled[plane-1]=sampled[plane-width-1]=0x745871u;
    sampled[plane-width-2]=0x14389au;
    need(current()==sampled,"clip the source caption with its original pixel origin and preserve depth");
    // Repeat the same raster across a real submission, this time in two
    // positions with different color modulation. Count Vulkan writes, not
    // just the display owner's own byte totals.
    AdmissionWork warm;
    {
        const AdmissionMeasure measure(warm);
        for(unsigned tint:{0x80808080u,0x80804040u}) {
            caption.x-=4;caption.source_paint->x0-=64;caption.source_paint->x1-=64;
            caption.tint=tint;
            need(gpu::draw_native_ui(ps2::renderer::gpu::canvas_target(caption_state.ctx[0]),caption),"reuse source caption with live tint");
            for(unsigned y=0;y<2;++y)for(unsigned x=0;x<4;++x) {
                const auto color=x||y ? (tint==0x80808080u ? 0xe8b071u : 0xe85838u) :
                                         (tint==0x80808080u ? 0x28709au : 0x28384du);
                sampled[(caption.y+y)*width+caption.x+x]=color;
            }
        }
        gpu::wait_idle();
    }
    need(!warm.canvas_data_bytes && current()==sampled,"reuse unmodified caption pixels across tints and submissions");
    std::puts("Native display surfaces: both banks, shared exact Z, disabled clears, delayed colors and clipped captions match original RGBA/raw/float planes.");
}
