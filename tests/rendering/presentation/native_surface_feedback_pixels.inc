namespace pc_material_test {
void submit(At1VkEncoder);
void fence();
}

// Named surface reads preserve native physical samples at different drawable
// densities and projections. Source pixels are deliberately not guest cells.
void native_surface_feedback_pixels(bool measure_frames=false) {
    namespace display=::at1::display_resources;
    using namespace live;
    constexpr unsigned logical_w=640,logical_h=448,depth_block=280u*32u;
    constexpr std::array<unsigned,2> blocks{140u*32u,0};
    const auto pattern=[](unsigned x,unsigned y,unsigned bank) {
        return ((x*13u+bank*37u)&255u)|(((y*17u+bank*61u)&255u)<<8)|
            (((x/256u+y/256u+bank*89u+31u)&255u)<<16);
    };
    for(unsigned density:{1u,2u})for(bool wide:{false,true}) {
        gpu::restore_display(nullptr);
        gpu::wait_idle();gpu::restore_display(nullptr);
        hw::scene_reset(true);
        const unsigned width=(wide?896u:640u)*density,height=logical_h*density;
        const auto chart=[&] {hw::scene_extent(width,height,logical_w,logical_h,wide,wide?.75f:1.f);};
        chart();
        display::Owner owner;
        const auto resources=owner.initialize(0xade200,1,
            {logical_w,logical_h,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
            {logical_w,logical_h,true,false});
        std::array<std::vector<unsigned>,2> pixels;
        for(unsigned bank=0;bank<2;++bank) {
            gpu::publish_display(owner.turn(bank,{true,0x80000000u,0x5678u},true));gpu::wait_idle();
            pixels[bank].resize(std::size_t(width)*height);
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
                pixels[bank][y*width+x]=pattern(x,y,bank);
            auto to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;to.texture=SC.gen->color;
            auto layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            layout.bytesPerRow=width*4;layout.rowsPerImage=height;
            const At1VkExtent3D extent{width,height,1};
            at1VkUploadTexture(g_device,&to,pixels[bank].data(),pixels[bank].size()*4,&layout,&extent);
            SceneDisplay request{resources->colors[bank].value,logical_w,logical_h,bank+1u};
            need(hw::scene_picture(request,true,true).width==width,"select physical feedback source");
        }
        const auto read=[&](unsigned plane=0) {
            hw::scene_prepare();
            const auto width=unsigned(SC.gen->w),height=unsigned(SC.gen->h);
            std::vector<unsigned> result(std::size_t(width)*height);
            const auto buffer=gpu::make_buffer(result.size()*4,At1VkBufferUsage_CopyDst|At1VkBufferUsage_CopySrc);
            const auto encoder=at1VkBeginEncoding(g_device);
            hw::scene_encode(encoder,~0u);
            auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
            if(plane==1)SC.gen->depth_owner->ensure_integer(encoder,width,height);
            from.texture=plane==1 ? SC.gen->depth_owner->integer : plane==2 ? SC.gen->depth : SC.gen->color;
            if(plane==2)from.aspect=At1VkTextureAspect_DepthOnly;
            auto to=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buffer;
            to.layout={0,width*4,height};
            const At1VkExtent3D extent{width,height,1};
            at1VkEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
            const auto command=at1VkEncoderFinish(encoder);
            need(command && at1VkSubmit(g_device,1,&command),"submit native feedback pixels");
            at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);hw::scene_submitted();
            need(read_replay_buffer(buffer,result.size()*4,result.data()),"read native feedback pixels");
            at1VkBufferRelease(buffer);return result;
        };
        struct Sample {unsigned x,y,w,h,u,v;};
        const auto copy=[&](std::uint64_t source,std::span<const Sample> samples,unsigned sampler=PSMCT24,
                            bool partial_mask=false,bool clip_scissor=false,
                            bool fractional_linear=false,bool region_clamp=false,bool additive=false,bool test_depth=false) {
            chart();
            auto state=gpu::state(blocks[1],PSMCT24,logical_w,logical_h);
            state.prim=0x116;state.texa=0x8000000080ull;
            if(additive) {
                state.prim|=0x40;
                state.ctx[0].alpha=0x48; // Cs*As/128 + Cd
            }
            if(fractional_linear)state.ctx[0].tex1=(1ull<<5)|(1ull<<6);
            if(test_depth)state.ctx[0].test=(1ull<<16)|(2ull<<17); // read-only GEQUAL
            if(region_clamp)state.ctx[0].clamp=2ull|(2ull<<2)|(1023ull<<14)|(511ull<<34);
            if (partial_mask) state.ctx[0].frame|=1ull<<32;
            state.ctx[0].zbuf=(depth_block/32)|(std::uint64_t(PSMZ16S&15u)<<24)|(1ull<<32);
            state.ctx[0].scissor=(std::uint64_t(logical_w-1)<<16)|
                (std::uint64_t((clip_scissor ? logical_h/4 : logical_h)-1)<<48);
            state.ctx[0].tex0=0x70ull|(1ull<<14)|(std::uint64_t(sampler)<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34);
            SceneMaterial material{};gpu::make_setup(state,state.prim,material.raster.data());
            std::vector<std::array<unsigned,kPrimWords>> rectangles(samples.size());
            for(unsigned i=0;i<samples.size();++i) {
                const auto &p=samples[i];auto &r=rectangles[i];
                r[1]=1;r[2]=p.x|(p.y<<16);r[3]=(p.x+p.w-1)|((p.y+p.h-1)<<16);
                for(unsigned axis=0;axis<2;++axis) {
                    r[4+axis]=std::bit_cast<unsigned>(float(axis?p.y:p.x));
                    r[6+axis]=std::bit_cast<unsigned>(float(axis?p.h:p.w));
                    r[15+axis]=std::bit_cast<unsigned>(float((axis?p.v:p.u)*16+(fractional_linear ? 13 : 8)));
                    r[18+axis]=std::bit_cast<unsigned>(float(((axis?p.v:p.u)+(axis?p.h:p.w))*16+(fractional_linear ? 13 : 8)));
                }
                if(test_depth)r[24]=p.x/20%4>=2 ? 0x5677u : 0x5678u;
                r[11]=255u<<8;r[13]=additive ? 0x40808080u : 0x80808080u;r[20]=std::bit_cast<unsigned>(1.f);
            }
            material.surface=source;
            SceneBatch draw{};
            draw.prims=rectangles.front().data();draw.prim_count=rectangles.size();
            draw.materials={&material,1};draw.width=logical_w;draw.height=logical_h;draw.color_format=PSMCT24;
            draw.zte=test_depth;draw.depth_format=PSMZ16S;draw.maxx=logical_w-1;draw.maxy=logical_h-1;
            draw.color_resource=resources->colors[1].value;draw.depth_resource=resources->depth.value;
            hw::scene_batch(draw,false);
        };
        const auto check=[&](std::span<const unsigned> wanted,const char *reason) {
            const auto actual=read();
            const auto mismatch=std::mismatch(wanted.begin(),wanted.end(),actual.begin());
            if(mismatch.first!=wanted.end()) {
                std::cerr<<"surface feedback density "<<density<<" wide "<<wide<<" sample "
                    <<(mismatch.first-wanted.begin())<<" expected "<<std::hex<<*mismatch.first
                    <<" got "<<*mismatch.second<<std::dec<<'\n';
                need(false,reason);
            }
        };
        const std::array patch{Sample{160,80,80,40,80,40}};
        copy(resources->colors[0].value,patch);
        auto wanted=pixels[1];
        // Both horizontal charts have integral physical endpoints here:
        // wide(x) = density * (1.05*x + 112); ordinary(x) = density*x.
        const unsigned step=(wide?84u:80u)*density,left=(wide?280u:160u)*density;
        const unsigned top=80*density,rows=40*density;
        for(unsigned y=top;y<top+rows;++y)for(unsigned x=left;x<left+step;++x)
            wanted[y*width+x]=pixels[0][(y-40*density)*width+x-step];
        check(wanted,"native source sampling lost physical color detail");
        const auto before_blend=world_color_copies;
        measure_world=true;
        copy(resources->colors[0].value,patch,PSMCT24,false,false,false,false,true);
        for(unsigned y=top;y<top+rows;++y)for(unsigned x=left;x<left+step;++x) {
            const auto source=pixels[0][(y-40*density)*width+x-step];
            auto &dest=wanted[y*width+x];
            for(unsigned shift:{0u,8u,16u}) {
                const auto result=std::min(255u,((dest>>shift)&255u)+(((source>>shift)&255u)>>1u));
                dest=(dest&~(255u<<shift))|(result<<shift);
            }
        }
        check(wanted,"additive named surface lost CT24 color or rounding");
        measure_world=false;
        if(g_native_color_state)need(world_color_copies==before_blend,"additive named surface copied destination color");
        const std::array clipped{Sample{160,logical_h/2,80,40,80,40}};
        const std::array beyond_edge{Sample{160,logical_h+16,80,40,80,40}};
        const auto before_copy=world_color_copies;
        measure_world=true;
        copy(resources->colors[1].value,clipped,PSMCT24,true,true);
        copy(resources->colors[1].value,beyond_edge,PSMCT24,true);
        check(wanted,"culled masked self-sample changed the target");
        measure_world=false;
        need(world_color_copies==before_copy,"culled self-sample copied a framebuffer");
        const auto before_feedback=wanted;
        const std::array swap{Sample{160,80,80,40,240,80},Sample{240,80,80,40,160,80}};
        const auto before_bytes=world_color_copy_bytes;
        measure_world=true;
        copy(resources->colors[1].value,swap);
        for(unsigned y=top;y<top+rows;++y)for(unsigned x=left;x<left+2*step;++x)
            wanted[y*width+x]=before_feedback[y*width+(x<left+step ? x+step : x)];
        check(wanted,"ordered feedback lost high-density samples from its preceding draw");
        measure_world=false;
        std::printf("SCREEN_FEEDBACK width=%u height=%u copied_bytes=%llu\n",
            width,height,(unsigned long long)(world_color_copy_bytes-before_bytes));
        const std::array whole{Sample{0,0,logical_w,logical_h,0,0}};
        copy(resources->colors[0].value,whole);
        check(pixels[0],"whole native copy lost physical samples or widescreen side bands");

        // Both wrap policies address the same interior texels. The region
        // clamp takes the general chart and supplies an independent image
        // for all fractional taps on both the wide and standard projection.
        copy(resources->colors[1].value,swap,PSMCT24,false,false,true,true);
        const auto general=read();
        copy(resources->colors[0].value,whole);
        copy(resources->colors[1].value,swap,PSMCT24,false,false,true,false);
        check(general,"interior bilinear feedback disagrees with the general surface chart");
        // The first two sprites sample independent parts of the old image.
        // The third needs the first sprite's newly written color. Compare a
        // single batch with a submitted boundary after each sprite.
        const std::array chain{Sample{100,80,40,40,320,200},Sample{170,80,40,40,325,205},
                               Sample{240,80,40,40,100,80}};
        copy(resources->colors[0].value,whole);
        for(const auto &piece:chain) {
            copy(resources->colors[1].value,std::span(&piece,1),PSMCT24,false,false,true);
            read();
        }
        const auto serial=read();
        copy(resources->colors[0].value,whole);
        copy(resources->colors[1].value,chain,PSMCT24,false,false,true);
        check(serial,"grouped feedback crossed an intervening write");
        copy(resources->colors[0].value,whole);
        copy(resources->colors[1].value,swap,PSMCT24,false,false,true,false);
        if(measure_frames && density==2 && wide) {
            for(unsigned frame=0;frame<28;++frame) {
                std::array<Sample,32> patches;
                for(unsigned i=0;i<patches.size();++i)
                    patches[i]={80+40*(i%8),40+64*(i/8),32,32,96+(11*i+frame)%240,80+(3*i+frame)%160};
                const auto before=render_passes,draws_before=world_raster_draws;
                measure_world=true;
                const auto start=std::chrono::steady_clock::now();
                const auto cpu=std::clock();
                copy(resources->colors[1].value,patches,PSMCT24,false,false,true);
                hw::scene_prepare();
                const auto encoder=at1VkBeginEncoding(g_device);
                hw::scene_encode(encoder,~0u);
                pc_material_test::submit(encoder);
                pc_material_test::fence();
                measure_world=false;
                if(frame>=4)std::printf("SCREEN wall_ms=%.6f cpu_ms=%.6f passes=%u draws=%u submit=%llu\n",
                    std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),
                    (std::clock()-cpu)*1000./CLOCKS_PER_SEC,render_passes-before,world_raster_draws-draws_before,
                    (unsigned long long)at1VkDeviceGetCompletedSubmissionIndex(g_device));
            }
            std::uint64_t hash=14695981039346656037ull;
            for(unsigned color:read())hash=(hash^color)*1099511628211ull;
            at1VkFinishQueueTiming(g_device);
            std::printf("SCREEN_PIXELS %016llx\n",(unsigned long long)hash);
        }
        copy(resources->colors[0].value,whole);
        // Ordered strips read an independent bank and compare with the same
        // unwritten integer depth. Overlap, rejected fragments and changing
        // source coordinates make incorrect binding or draw order observable.
        std::array<Sample,32> strips;
        for(unsigned i=0;i<strips.size();++i)
            strips[i]={20u*i,0,std::min(48u,logical_w-20u*i),logical_h,(13u*i)%512u,0};
        const auto paint=[&](std::span<const Sample> s) {
            copy(resources->colors[0].value,s,PSMCT24,false,false,false,false,true,true);
        };
        const auto initial_integer=read(1),initial_depth=read(2);
        need(initial_integer[width*height/2]==0x5678u,"cross-bank fixture requires nonzero integer depth");
        for(const auto &strip:strips) {
            paint(std::span(&strip,1));
            hw::scene_prepare();
            const auto encoder=at1VkBeginEncoding(g_device);
            hw::scene_encode(encoder,~0u);
            pc_material_test::submit(encoder);
        }
        const auto reference=read();
        need(reference!=pixels[0],"depth-tested cross-bank strips must paint accepted pixels");
        if(!wide) {
            const auto rejected=std::size_t(13*density)*width+72*density;
            need(reference[rejected]==pixels[0][rejected],"cross-bank GEQUAL painted a rejected strip");
        }
        copy(resources->colors[0].value,whole);
        read();
        const auto old_passes=render_passes,old_draws=world_raster_draws;
        const auto old_color_copies=world_color_copies,old_depth_copies=world_depth_copies;
        measure_world=true;
        paint(strips);
        check(reference,"read-only cross-bank grouping changed the complete RGBA image");
        measure_world=false;
        if(g_native_color_state)
            need(render_passes==old_passes+1 && world_raster_draws==old_draws+1 &&
                 world_color_copies==old_color_copies && world_depth_copies==old_depth_copies,
                 "independent cross-bank strips require one draw and no target snapshots");
        need(read(1)==initial_integer && read(2)==initial_depth,
            "cross-bank GEQUAL changed a read-only depth plane");
        copy(resources->colors[0].value,whole);
        // The battle transition samples an RGBA5551 capture with the
        // authored CT16S sampler, while the native owner publishes CT16.
        namespace offscreen=::at1::surface_resources;
        const auto capture=offscreen::create(0xade201,1,
            {256,256,display::ColorFormat::rgba5551,display::DepthFormat::unsigned32});
        hw::scene_extent(width,height+32,logical_w,logical_h,wide,wide?.75f:1.f);
        constexpr unsigned capture_color=0x00d09028u;
        constexpr unsigned authored=0x83d5972fu;
        const auto turn=[&](unsigned rgba,bool initializing=false) {
            gpu::publish_surface({capture,1,{0,0,256,256},{true,rgba,0},initializing});
        };
        turn(authored,true);
        const auto captured=read();
        need(std::ranges::all_of(captured,[](unsigned rgba) {return rgba==(0x80000000u|capture_color);}),
             "offscreen clear did not retain the packed RGB and alpha bits");

        constexpr unsigned expected_z=0xfa009abcu;
        constexpr float expected_raster_z=.375f;
        auto exact=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        exact.view=SC.gen->depth_owner->integer;exact.loadOp=At1VkLoadOp_Clear;
        exact.storeOp=At1VkStoreOp_Store;exact.clearValue.r=double(expected_z);
        auto raster=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        raster.view=SC.gen->depth;raster.depthLoadOp=At1VkLoadOp_Clear;
        raster.depthStoreOp=At1VkStoreOp_Store;raster.depthClearValue=expected_raster_z;
        auto pass=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount=1;pass.colorAttachments=&exact;pass.depthStencilAttachment=&raster;
        const auto encoder=at1VkBeginEncoding(g_device);
        const auto seeded=at1VkEncoderBeginRenderPass(encoder,&pass);
        need(bool(seeded),"seed both offscreen depth attachments");
        at1VkRenderPassEnd(seeded);pc_material_test::submit(encoder);
        SC.gen->depth_owner->native_write(false,expected_z);
        turn(0);
        measured_sprite_target=SC.gen->color;
        sprite_clear_binds_depth.reset();
        const auto cleared=read();
        measured_sprite_target=nullptr;
        need(sprite_clear_binds_depth==false,"offscreen color clear bound a depth plane");
        need(std::ranges::all_of(cleared,[](unsigned rgba) {return rgba==0;}),
             "reused offscreen color did not clear to zero");
        need(std::ranges::all_of(read(1),[](unsigned z) {return z==expected_z;}) &&
             std::ranges::all_of(read(2),[expected_raster_z](unsigned z) {return z==std::bit_cast<unsigned>(expected_raster_z);}),
             "offscreen color clear changed depth samples");

        // A clipped clear still covers only its viewport. Both halves use
        // the GS raster path to supply a reference for the attachment clear.
        gpu::publish_surface({capture,1,{0,0,128,256},{true,authored,0},false});
        const auto half=read();
        const auto capture_width=unsigned(SC.gen->w);
        const auto half_edge=scene_edge(128,capture_width,256);
        for(unsigned i=0;i<half.size();++i)
            need(half[i]==(i%capture_width<half_edge ? (0x80000000u|capture_color) : 0u),
                 "offscreen partial clear wrote outside the authored viewport");
        gpu::publish_surface({capture,1,{128,0,128,256},{true,authored,0},false});
        need(read()==captured,"offscreen attachment clear differs from GS color rasterization");
        copy(capture->color.value,patch,PSMCT16S);
        wanted=pixels[0];
        for(unsigned y=top;y<top+rows;++y)for(unsigned x=left;x<left+step;++x)
            wanted[y*width+x]=capture_color;
        check(wanted,"the battle sampler lost the native RGBA5551 capture");
        offscreen::retire(capture->object);
    }
    std::puts("Native surface feedback: 1x/2x physical detail, wide side bands and ordered feedback match every source sample without packed imports.");
}
