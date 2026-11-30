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
    const auto finish=[](At1HalEncoder encoder) {
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        need(command,"finish display surface operations");
        need(at1HalSubmit(g_queue,1,&command)!=0,"submit display surface operations");
        at1HalCommandBufferRelease(command);at1HalEncoderRelease(encoder);
        hw::scene_submitted();
    };
    const auto read=[&](At1HalTexture color,At1HalTexture raw=nullptr,At1HalTexture depth=nullptr) {
        const unsigned planes=raw ? 3 : 1;
        Pixels result(plane*planes);
        const auto buffer=gpu::make_buffer(result.size()*sizeof(unsigned),
            At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        if(const auto pass=hw::scene_encode(encoder,~0u,nullptr,nullptr)) {
            at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        }
        const std::array textures{color,raw,depth};
        for(unsigned i=0;i<planes;++i) {
            auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=textures[i];
            if(i==2)from.aspect=At1HalTextureAspect_DepthOnly;
            auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buffer;
            to.layout={std::uint64_t(i)*plane*sizeof(unsigned),width*sizeof(unsigned),height};
            const At1HalExtent3D extent{width,height,1};
            at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
        }
        finish(encoder);
        need(read_replay_buffer(buffer,result.size()*sizeof(unsigned),result.data()),
             "read native display surface planes");
        at1HalBufferRelease(buffer);
        return result;
    };
    const auto current=[&] {
        hw::scene_prepare(nullptr);
        need(SC.gen && SC.gen->w==int(width) && SC.gen->h==int(height),"display bank extent");
        return read(SC.gen->color,SC.gen->depth_owner->integer,SC.gen->depth);
    };
    const auto select=[&](unsigned bank,std::uint64_t resource,unsigned serial) {
        // A named image does not inherit the obsolete memory address, pitch
        // or pixel-storage mode carried by a remaining scanout adapter.
        SceneDisplay request{blocks[bank]+32,1,PSMCT16,0,0,width,height,0,false,false,serial};
        request.color_resource=resource;
        const auto picture=hw::scene_picture(request,true,true);
        need(picture.width==width && picture.height==height,"select authored display color by surface ID");
    };
    const auto reset=[&] {
        gpu::write_state(std::vector<unsigned>(kMemorySize/4),1,std::vector<unsigned>(512));
        hw::scene_reset(true);hw::scene_motion_capture(false);
        hw::scene_extent(width,height,width,height);
        hw::scene_surface_bindings({});
    };
    const auto original=[&](unsigned bank,display::Clear clear) {
        auto state=gpu::state(blocks[bank],PSMCT24);
        state.ctx[0].frame=(blocks[bank]/32)|(10ull<<16)|(std::uint64_t(PSMCT24)<<24);
        state.ctx[0].zbuf=(depth_block/32)|(std::uint64_t(PSMZ16S&15u)<<24);
        state.ctx[0].test=0x30000; // ZTE, always pass; write exact source Z.
        state.ctx[0].scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        if(!clear.enabled) {
            std::array<unsigned,kSetupWords> setup{};
            gpu::make_setup(state,state.prim,setup.data());
            SceneBatch target{};target.setups=setup.data();target.setup_count=1;
            target.fbp=blocks[bank];target.fbw=10;target.fpsm=PSMCT24;
            target.zbp=depth_block;target.zpsm=PSMZ16S;target.maxx=width-1;target.maxy=height-1;
            hw::scene_display_target(target);
            return;
        }
        auto vertices=gpu::make_sprite({0,0,width,height,0,0,0,0},clear.rgba);
        for(auto &vertex:vertices) {vertex.z=clear.depth;vertex.a=clear.rgba>>24;}
        gpu::queue_state(state,vertices,0);
    };
    std::array<Pixels,clears.size()> expected;
    reset();
    measure_display_imports=true;display_memory_imports=0;
    for(unsigned counter=0;counter<clears.size();++counter) {
        original(counter&1u,clears[counter]);
        expected[counter]=current();
    }
    need(display_memory_imports>0,"display reference did not exercise the packed surface importer");
    measure_display_imports=false;
    // Independent values make the A/B oracle non-vacuous. Disabled clears
    // retain that color bank and the latest shared depth, not its old depth.
    std::array<unsigned,2> color{};
    unsigned raw_z{};
    for(unsigned counter=0;counter<clears.size();++counter) {
        const auto bank=counter&1u;
        if(clears[counter].enabled) {color[bank]=clears[counter].rgba&0xffffffu;raw_z=clears[counter].depth;}
        const std::array wanted{color[bank],raw_z,std::bit_cast<unsigned>(float(raw_z)/16777216.f)};
        for(unsigned lane=0;lane<wanted.size();++lane) {
            const auto samples=std::span(expected[counter]).subspan(lane*plane,plane);
            const auto wrong=std::ranges::find_if(samples,[&](unsigned pixel){return pixel!=wanted[lane];});
            if(wrong!=samples.end()) {
                std::cerr<<"display reference turn "<<counter<<" plane "<<lane<<" pixel "
                    <<(wrong-samples.begin())<<" got 0x"<<std::hex<<*wrong<<" expected 0x"<<wanted[lane]<<std::dec<<'\n';
                need(false,"original display clear differs from independent RGB24/Z16 oracle");
            }
        }
    }

    reset();
    measure_display_imports=true;display_memory_imports=0;
    display::Owner owner;
    const auto first=owner.initialize(0xade000,1,spec,scanout);
    std::array<SceneTexture,2> held;
    std::array<Pixels,2> held_pixels;
    const auto uploads=gpu::g_dispatches[gpu::kUpload];
    for(unsigned counter=0;counter<clears.size();++counter) {
        const auto turn=owner.turn(counter,clears[counter],counter<2);
        const auto bank=turn.draw_bank;
        need(turn.draw_color()==first->colors[bank] && turn.present_color()==first->colors[bank^1u],
             "native display bank selection changed resource identities");
        gpu::publish_display(turn);
        // A plausible address with the wrong resource must not select the
        // native image. Surface ownership is independently authoritative.
        SceneDisplay wrong{blocks[bank],10,PSMCT24,0,0,width,height,0,false,false,counter+1u};
        wrong.color_resource=0xfeed000000000001ull;
        need(!hw::scene_picture(wrong,true,true).width,"display ignored its explicit surface ID");
        select(bank,turn.draw_color().value,counter+1u);
        if(counter==2 || counter==3) {
            held[bank]=hw::scene_seal_texture();
            need(bool(held[bank]),"retain native display color for a delayed present");
            held_pixels[bank].assign(expected[counter].begin(),expected[counter].begin()+plane);
        }
        const auto actual=current();
        if(actual!=expected[counter]) {
            const auto mismatch=std::mismatch(actual.begin(),actual.end(),expected[counter].begin());
            std::cerr<<"native display turn "<<counter<<" sample "<<(mismatch.first-actual.begin())
                <<" got 0x"<<std::hex<<*mismatch.first<<" expected 0x"<<*mismatch.second<<std::dec<<'\n';
            need(false,"native display turn differs from rendered original RGBA/raw/float Z");
        }
        if(counter==4) {
            SceneBatch moved{};
            moved.fbp=32;moved.fbw=1;moved.fpsm=PSMCT32;
            moved.zbp=64;moved.zpsm=PSMZ32;
            moved.maxy=7;
            moved.color_resource=turn.draw_color().value;
            moved.depth_resource=turn.resources->depth.value;
            hw::scene_display_target(moved);
            need(current()==expected[counter],"native target relocation changed its extent, color or depth");
        }
        if((counter==5 || counter==6) && held[bank])
            need(hw::scene_attachment().generation!=held[bank].generation,
                 "writing a published display color did not detach its allocation");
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
    need(gpu::g_dispatches[gpu::kUpload]==uploads,"native display clear uploaded packed pixels");
    need(display_memory_imports==0,"native display surfaces still imported packed source memory");

    // Two objects with the same historical placement remain independent.
    // This is an ordinary native draw/scanout sequence, with a retained old
    // color and one shared depth object. The packed image is deliberately not
    // an authority for either resource.
    reset();
    display::Owner independent;
    const auto resources=independent.initialize(0xade100,1,spec,scanout);
    std::array<SceneSurfaceBinding,2> bindings{};
    for(unsigned bank=0;bank<2;++bank)
        bindings[bank]={resources->colors[bank].value,resources->depth.value,
            0,10,PSMCT24,depth_block,PSMZ16S,width,height};
    hw::scene_surface_bindings(bindings);
    const auto native_clear=[&](unsigned bank,unsigned rgba,unsigned z,bool initialize) {
        std::array<unsigned,kSetupWords> setup{};
        auto state=gpu::state(0,PSMCT24);
        state.ctx[0].zbuf=(depth_block/32)|(std::uint64_t(PSMZ16S&15u)<<24);
        state.ctx[0].test=0x30000;
        state.ctx[0].scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        gpu::make_setup(state,state.prim,setup.data());
        std::array<unsigned,kPrimWords> rectangle{};
        rectangle[1]=1;rectangle[3]=(width-1)|((height-1)<<16);
        rectangle[6]=std::bit_cast<unsigned>(float(width));rectangle[7]=std::bit_cast<unsigned>(float(height));
        rectangle[11]=255u<<8;rectangle[13]=rgba;
        rectangle[20]=std::bit_cast<unsigned>(1.f);rectangle[24]=z;
        SceneBatch draw{};
        draw.prims=rectangle.data();draw.prim_count=1;draw.setups=setup.data();draw.setup_count=1;
        draw.fbw=10;draw.fpsm=PSMCT24;draw.zbp=depth_block;draw.zpsm=PSMZ16S;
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
        const auto actual=read(surface.color.color,surface.integer,surface.depth);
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
    need(display_memory_imports==0,"native identity draw imported a packed-memory alias");

    struct Sample {unsigned x,y,w,h,u,v;};
    const auto copy=[&](unsigned destination,unsigned source,std::span<const Sample> samples,bool frozen) {
        hw::scene_extent(width,height,width,height);
        std::array<unsigned,kSetupWords> setup{};
        auto state=gpu::state(0,PSMCT24);
        state.prim=0x116;state.texa=0x8000000080ull;
        state.ctx[0].frame=10ull<<16 | std::uint64_t(PSMCT24)<<24;
        state.ctx[0].zbuf=(depth_block/32)|(std::uint64_t(PSMZ16S&15u)<<24)|(1ull<<32);
        state.ctx[0].scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        // The source is selected exclusively by its object. These unused
        // legacy fields name neither native color's historical placement.
        state.ctx[0].tex0=0x70ull|(1ull<<14)|(1ull<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34);
        gpu::make_setup(state,state.prim,setup.data());
        std::vector<std::array<unsigned,kPrimWords>> rectangles(samples.size());
        for(unsigned i=0;i<samples.size();++i) {
            const auto &p=samples[i];auto &r=rectangles[i];
            r[1]=1;r[2]=p.x|(p.y<<16);r[3]=(p.x+p.w-1)|((p.y+p.h-1)<<16);
            for(unsigned axis=0;axis<2;++axis) {
                r[4+axis]=std::bit_cast<unsigned>(float(axis?p.y:p.x));
                r[6+axis]=std::bit_cast<unsigned>(float(axis?p.h:p.w));
                r[15+axis]=std::bit_cast<unsigned>(float((axis?p.v:p.u)*16+8));
                r[18+axis]=std::bit_cast<unsigned>(float(((axis?p.v:p.u)+(axis?p.h:p.w))*16+8));
            }
            r[11]=255u<<8;r[13]=0x80808080u;r[20]=std::bit_cast<unsigned>(1.f);
        }
        const std::array source_ids{resources->colors[source].value};
        SceneBatch draw{};
        draw.prims=rectangles.front().data();draw.prim_count=rectangles.size();
        draw.setups=setup.data();draw.setup_count=1;draw.fbw=10;draw.fpsm=PSMCT24;
        draw.zbp=depth_block;draw.zpsm=PSMZ16S;draw.maxx=width-1;draw.maxy=height-1;
        draw.color_resource=resources->colors[destination].value;draw.depth_resource=resources->depth.value;
        draw.surface_sources=source_ids;draw.frozen_snapshot=frozen;
        hw::scene_batch(draw,false);
    };
    const std::array patch{Sample{16,16,64,64,0,0}};
    copy(1,0,patch,false);
    auto sampled=current();
    Pixels wanted_color(plane,0x29a4d3u);
    for(unsigned y=16;y<80;++y)for(unsigned x=16;x<80;++x)wanted_color[y*width+x]=0x6b2517u;
    need(std::equal(wanted_color.begin(),wanted_color.end(),sampled.begin()),
         "named surface sampling used a different legacy source or target");
    const auto before_feedback=hw::scene_read_color(resources->colors[1].value);
    need(bool(before_feedback),"retain source before native self-feedback");
    const auto held_feedback=wanted_color;
    const std::array swap{Sample{16,16,64,64,80,16},Sample{80,16,64,64,16,16}};
    copy(1,1,swap,true);sampled=current();
    for(unsigned y=16;y<80;++y)for(unsigned x=16;x<144;++x)
        wanted_color[y*width+x]=x<80 ? 0x29a4d3u : 0x6b2517u;
    if(!std::equal(wanted_color.begin(),wanted_color.end(),sampled.begin())) {
        const auto mismatch=std::mismatch(wanted_color.begin(),wanted_color.end(),sampled.begin());
        std::cerr<<"surface feedback sample "<<(mismatch.first-wanted_color.begin())<<" expected "
            <<std::hex<<*mismatch.first<<" got "<<*mismatch.second<<std::dec<<'\n';
    }
    need(std::equal(wanted_color.begin(),wanted_color.end(),sampled.begin()),
         "frozen native feedback did not read the batch-start surface version");
    need(read(before_feedback.color)==held_feedback,"feedback changed a retained native source image");
    const std::array whole{Sample{0,0,width,height,0,0}};
    copy(1,0,whole,false);sampled=current();
    need(std::ranges::all_of(std::span(sampled).first(plane),[](unsigned pixel){return pixel==0x6b2517u;}),
         "whole native surface copy used obsolete address placement");
    for(unsigned lane=1;lane<3;++lane) {
        const auto depth=lane==1 ? 0x9abcu : std::bit_cast<unsigned>(float(0x9abc)/16777216.f);
        need(std::ranges::all_of(std::span(sampled).subspan(lane*plane,plane),
             [&](unsigned pixel){return pixel==depth;}),"native surface sampling changed shared depth");
    }
    need(display_memory_imports==0,"native surface feedback decoded packed memory instead of its resource");
    measure_display_imports=false;
    std::puts("Native display surfaces: both banks, shared exact Z, disabled clears, delayed colors and new lifetimes match original RGBA/raw/float planes.");
}
