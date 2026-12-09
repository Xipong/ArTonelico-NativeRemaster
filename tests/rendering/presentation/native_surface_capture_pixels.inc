// Capture consumes the published native color bank directly. Pixel patterns
// distinguish sample zero from a source-texel center at higher density.
void native_surface_capture_pixels() {
    namespace display=::at1::display_resources;
    using namespace live;
    constexpr unsigned logical_w=640,logical_h=448;
    const auto sample=[](unsigned x,unsigned y,unsigned bank) {
        if(x>100 && x%32<4 && y>150)return 0u;
        return ((x*13u+bank*37u)&255u)|(((y*17u+bank*61u)&255u)<<8)|
            (((x/256u+y/256u+bank*89u+31u)&255u)<<16);
    };
    const auto bytes=[](unsigned word) {
        return std::array<std::uint8_t,3>{std::uint8_t(word),std::uint8_t(word>>8),std::uint8_t(word>>16)};
    };
    const auto read_sample=[&](At1VkTexture texture,unsigned x,unsigned y,bool depth=false) {
        const auto output=gpu::make_buffer(256,At1VkBufferUsage_CopyDst|At1VkBufferUsage_CopySrc);
        const auto encoder=at1VkBeginEncoding(g_device);
        auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=texture;from.origin={x,y,0};
        if(depth)from.aspect=At1VkTextureAspect_DepthOnly;
        auto to=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=output;to.layout={0,256,1};
        const At1VkExtent3D extent{1,1,1};at1VkEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
        const auto command=at1VkEncoderFinish(encoder);
        need(command && at1VkSubmit(g_device,1,&command),"submit held capture color read");
        at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
        unsigned word{};need(read_replay_buffer(output,sizeof word,&word),"read held capture color");
        at1VkBufferRelease(output);return word;
    };
    for(bool wide:{false,true}) {
        gpu::wait_idle();gpu::restore_display(nullptr);
        hw::scene_reset(true);
        const unsigned width=(wide?896u:640u)*g_scale,height=448u*g_scale;
        hw::scene_extent(width,height,logical_w,logical_h,wide,wide?.75f:1.f);
        display::Owner owner;
        const auto resources=owner.initialize(0xade000,1,
            {logical_w,logical_h,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
            {logical_w,logical_h,true,false});
        for(unsigned bank=0;bank<2;++bank) {
            gpu::publish_display(owner.turn(bank,{true,0x80000000u,0},true));gpu::wait_idle();
            need(SC.gen && SC.gen->w==int(width) && SC.gen->h==int(height),"capture source physical extent");
            // The patterned fixture writes directly to the physical texture.
            // Finish its preceding logical clear before injecting the samples.
            hw::scene_read_color(resources->colors[bank].value);
            gpu::wait_idle();
            // Fixture input: a complete native color producer has just marked
            // the surface dirty. Give its physical samples distinct values.
            std::vector<unsigned> pixels(std::size_t(width)*height);
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)pixels[y*width+x]=sample(x,y,bank);
            auto destination=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;destination.texture=SC.gen->color;
            auto layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;layout.bytesPerRow=width*4;layout.rowsPerImage=height;
            const At1VkExtent3D extent{width,height,1};
            at1VkUploadTexture(g_device,&destination,pixels.data(),pixels.size()*4,&layout,&extent);
        }
        unsigned captures=0;
        const auto capture=[&](unsigned bank,unsigned x,unsigned y,unsigned count=1) {
            const auto current=owner.current();
            const auto first=(y/16)*(logical_w/16)+x/16;
            auto output=gpu::capture_span({current,current->colors[bank],first,count});
            need(output.rgb().size()==count*768,"capture native color tiles");
            ++captures;
            return output;
        };
        const auto check_pattern=[&](unsigned bank,unsigned x,unsigned y,unsigned count=1) {
            const auto tiles=capture(bank,x,y,count);
            const auto result=tiles.rgb();
            for(unsigned tile=0;tile<count;++tile) {
                const auto left=(x+tile*16)%logical_w,top=y+((x+tile*16)/logical_w)*16;
                for(unsigned j=0;j<16;++j)for(unsigned i=0;i<16;++i) {
                    // Exact rational form of the source sample-zero position.
                    const unsigned sx=wide ? (42u*g_scale*(left+i)+21u+4480u*g_scale)/40u : g_scale*(left+i);
                    const unsigned sy=g_scale*(top+j);
                    const auto expected=bytes(sample(sx,sy,bank));
                    if(!std::equal(expected.begin(),expected.end(),result.begin()+tile*768+(j*16+i)*3)) {
                        std::cerr<<"capture scale "<<g_scale<<" wide "<<wide<<" bank "<<bank
                            <<" source ("<<left+i<<','<<top+j<<") physical ("<<sx<<','<<sy<<")\n";
                        need(false,"native capture changed source sample-zero position");
                    }
                }
            }
        };
        // Keep both mapped image versions through a later bank write and pack.
        const auto first_zero=gpu::capture_span({resources,resources->colors[0],0,1});
        const auto first_one=gpu::capture_span({resources,resources->colors[1],0,1});
        check_pattern(0,608,32,4);check_pattern(1,320,224);
        check_pattern(0,624,432);check_pattern(1,0,0);
        auto *const byte_only=surface_generation(resources->colors[0].value);
        need(byte_only && byte_only->sealed_color.expired(),
             "an RGB24 cache entry must not seal its source color");
        const auto old_serial=byte_only->sealed_color_serial;
        const auto *const writable=writable_scene(byte_only,SceneForkReason::rgb24);
        need(writable==byte_only && old_serial && !writable->sealed_color_serial,
             "a byte-only capture must allow the next writer to reuse the physical image");
        const auto refreshed=gpu::capture_span({resources,resources->colors[0],0,1});
        need(refreshed.storage!=first_zero.storage && std::ranges::equal(refreshed.rgb(),first_zero.rgb()),
             "an in-place writer must separate RGB24 cache epochs");
        const auto held=hw::scene_read_color(resources->colors[0].value);
        need(bool(held),"retain native capture color lease");
        const auto snapshot=gpu::capture_span({resources,resources->colors[0],0,1,true}).raster;
        need(bool(snapshot),"retain a menu capture at physical raster density");
        constexpr unsigned held_x=17,held_y=23;
        const auto old=sample(held_x,held_y,0);
        const auto check_solid=[&](unsigned bank,unsigned color,unsigned x=16,unsigned y=32) {
            const auto tiles=capture(bank,x,y);
            const auto result=tiles.rgb();
            const auto expected=bytes(color);
            for(unsigned i=0;i<256;++i)
                need(std::equal(expected.begin(),expected.end(),result.begin()+i*3),
                     "native capture lost current bank pixels");
            return tiles;
        };
        gpu::wait_idle();
        const auto before_capture=at1VkDeviceGetCompletedSubmissionIndex(g_device);
        gpu::publish_display(owner.turn(2,{true,0x80315273u,0x1234u}));
        const auto first_capture=check_solid(0,0x315273u);
        const auto receipt=std::dynamic_pointer_cast<const gpu::CaptureReadback::Result>(first_capture.storage);
        need(bool(receipt),"capture has its own native submission receipt");
        const auto capture_submission=receipt->receipt.get();
        // Reading exact pixels no longer retires the Vulkan ledger. Verify
        // the producing receipt and physical completion, not a side effect
        // of a global DevicePoll on the observing thread.
        need(capture_submission==before_capture+1 &&
             at1VkDeviceObserveCompletedPrefix(g_device,capture_submission)==capture_submission,
             "capture must read newly painted pixels in the producing submission");
        const auto later_capture=check_solid(0,0x315273u,624,432);
        need(later_capture.storage==first_capture.storage,
             "another tile from the same color version submitted a readback");
        post::drain();
        need(g_live_submissions.last==capture_submission,
             "same color tile reuse issued an extra native submission");
        const unsigned original_x=wide ? (21u+4480u*g_scale)/40u : 0u;
        for(const auto *captured:{&first_zero,&first_one}) {
            const auto expected=bytes(sample(original_x,0,captured==&first_one));
            need(std::ranges::equal(captured->rgb().first(3),expected),
                 "a later capture reused a mapping with outstanding tile readers");
        }
        need(read_sample(held.color,held_x,held_y)==old,"later writer changed a held capture lease");
        // Replaying the guest's captured RGB must sample the same physical
        // texels as its tiled bytes, even when the retained raster is denser.
        const auto all=gpu::capture_span({resources,resources->colors[1],0,at1::backdrop::tile_count,true});
        const auto raw=all.rgb();
        auto guest=std::make_shared<std::vector<std::uint32_t>>(logical_w*logical_h);
        for(unsigned y=0;y<logical_h;++y)for(unsigned x=0;x<logical_w;++x) {
            const unsigned tile=(y/16)*(logical_w/16)+x/16;
            const auto *rgb=raw.data()+(tile*256+(y%16)*16+x%16)*3;
            (*guest)[y*logical_w+x]=rgb[0]|(unsigned(rgb[1])<<8)|(unsigned(rgb[2])<<16);
        }
        const auto target=resources->colors[0].value;
        DisplaySource guest_display{};guest_display.native_color=target;
        std::vector<std::uint32_t> uploaded,retained;
        unsigned image_w{},image_h{};
        for(bool surround:{false,true}) {
            gpu::upload_surface_pixels(target,logical_w,logical_h,guest,surround,{});
            need(gpu::display(guest_display,uploaded,image_w,image_h),"read guest RGB oracle");
            // Change the interior so a skipped raster write cannot pass.
            gpu::upload_surface_pixels(target,logical_w,logical_h,
                std::make_shared<const std::vector<std::uint32_t>>(guest->size(),0x441120u),surround,{});
            gpu::upload_surface_pixels(target,logical_w,logical_h,{},surround,all.raster,display::RasterGrid::guest);
            need(gpu::display(guest_display,retained,image_w,image_h) && uploaded==retained,
                 "retained capture changed guest RGB sampling, alpha or surround");
        }
        const auto cleared=hw::scene_read_color(resources->colors[0].value);
        gpu::upload_surface_rgb24(resources->colors[0].value,logical_w,logical_h,{},true,snapshot);
        gpu::wait_idle();
        const auto fade=hw::scene_read_color(resources->colors[0].value);
        for(const auto point:{std::pair{0u,0u},std::pair{held_x,held_y},std::pair{held_x+1,held_y}})
            need(read_sample(fade.color,point.first,point.second)==
                ((read_sample(cleared.color,point.first,point.second)&0xff000000u)|sample(point.first,point.second,0)),
                "menu fade re-quantized captured pixels");
        check_pattern(1,48,80);

        // A shifted/tinted band samples the old physical raster even after
        // bank zero has been cleared and used by a neutral upload.
        constexpr auto clear=0x80315273u;
        gpu::publish_display(owner.turn(3,{true,clear,0x1234u}));
        auto band_state=gpu::state(0,PSMCT24);
        band_state.prim=0x116u;band_state.texa=0x8000000080ull;
        auto &band_context=band_state.ctx[0];
        band_context.native_color=resources->colors[1].value;band_context.native_depth=resources->depth.value;
        band_context.native_width=logical_w;band_context.native_height=logical_h;
        band_context.frame=(10ull<<16)|(std::uint64_t(PSMCT24)<<24);
        band_context.zbuf=280u|(std::uint64_t(PSMZ16S&15u)<<24)|(1ull<<32);
        band_context.xyoffset=(1728u*16u)|(std::uint64_t(1824u*16u)<<32);
        band_context.scissor=(std::uint64_t(logical_w-1)<<16)|(std::uint64_t(logical_h-1)<<48);
        band_context.tex0=(1ull<<14)|(1ull<<20)|(10ull<<26)|(5ull<<30)|(1ull<<34);
        ++renderer::g_setup_generation;
        const auto band=[&](unsigned top,unsigned x,unsigned y,unsigned padding,unsigned tint) {
            const auto v=gpu::make_sprite({double(1728+x-padding),double(1824+y),double(logical_w+2*padding),32,
                .5,.5,double(logical_w+2*padding),32},tint);
            gpu::draw_raster_band(band_state,v.data(),{snapshot,top,padding});
        };
        band(32,20,3,0,0x80408080u);
        band(192,0,35,wide ? at1::backdrop::band_padding : 0u,0x80808080u);
        gpu::wait_idle();
        const auto band_color=hw::scene_read_color(resources->colors[1].value);
        const auto chart_left=(wide?112u:0u)*g_scale;
        const auto shifted=chart_left+(wide?21u:20u)*g_scale;
        const auto output_y=4u*g_scale;
        const auto source_y=33u*g_scale;
        const auto target_alpha=read_sample(band_color.color,chart_left,2u*g_scale)&0xff000000u;
        const auto want=[&](unsigned source_x,unsigned y,unsigned mask) {
            const auto pixel=sample(source_x,y,0);
            return target_alpha|(pixel&0x0000ffffu)|(((pixel>>16)&255u)>>mask<<16);
        };
        for(unsigned x=0;x<3;++x) {
            need(read_sample(band_color.color,shifted+x,output_y)==want(chart_left+x,source_y,1),
                "shifted tinted backdrop band changed physical samples");
            need(read_sample(band_color.color,chart_left+x,36u*g_scale)==want(chart_left+x,193u*g_scale,0),
                "second backdrop band sampled the preceding source rectangle");
        }
        need(read_sample(band_color.color,chart_left,2u*g_scale)==(target_alpha|(clear&0x00ffffffu)),
            "backdrop band affected pixels outside its destination");
        if(wide) {
            const auto x=8u*g_scale,y=36u*g_scale;
            const auto edge=sample(chart_left,193u*g_scale,0);
            const auto cell=static_cast<int>(std::floor((double(x)+.5-chart_left)/(1.05*g_scale)));
            const auto fade=unsigned(-cell-1);
            unsigned expected=target_alpha;
            for(unsigned channel=0;channel<3;++channel)
                expected|=at1::backdrop::surround_sample((edge>>(channel*8))&255u,channel,fade)<<(channel*8);
            need(read_sample(band_color.color,x,y)==expected,"backdrop band changed its authored surround ramp");
        }
        // The logical capture is the same immutable image as the guest's
        // ordinary RGB24 TIM2 descriptor. Compare the full target through
        // ordinary sprite addressing, TEXA, tint and both filtering modes.
        constexpr auto source_top=192u;
        const auto padding=wide ? ::at1::backdrop::band_padding : 0u;
        std::vector<std::uint8_t> band_bytes(1024u*32u*3u);
        for(unsigned y=0;y<32;++y)for(unsigned x=0;x<1024;++x) {
            const int column=int(x)-int(padding);
            const auto pixel=(*guest)[(source_top+y)*logical_w+std::clamp(column,0,int(logical_w-1))];
            for(unsigned k=0;k<3;++k) {
                unsigned channel=(pixel>>(8*k))&255u;
                if(padding && unsigned(column)>=logical_w)channel=::at1::backdrop::surround_sample(
                    channel,k,column<0 ? unsigned(-column-1) : unsigned(column)-logical_w);
                band_bytes[(1024*y+x)*3+k]=std::uint8_t(channel);
            }
        }
        constexpr unsigned band_object=0xadec20;
        DisplaySource band_display{};band_display.native_color=resources->colors[1].value;
        const auto reset=std::make_shared<const std::vector<std::uint32_t>>(logical_w*logical_h,0x5f3b17u);
        for(bool linear:{false,true}) {
            const unsigned view_width=!wide && linear ? 2048u : 1024u;
            band_context.tex0=(band_context.tex0&~(15ull<<26))|(std::uint64_t(view_width==2048 ? 11 : 10)<<26);
            std::vector<std::uint8_t> reference(view_width*32*3),poison(reference.size(),241);
            for(unsigned y=0;y<32;++y)for(unsigned x=0;x<view_width;++x)
                std::copy_n(band_bytes.data()+(y*1024+std::min(x,1023u))*3,3,reference.data()+(y*view_width+x)*3);
            gpu::publish_image({{band_object,0,0},view_width,32,PSMCT24,reference});
            band_state.texa=0x8000000080ull | (linear ? 1ull<<15 : 0);
            band_context.test=1u|(6u<<1)|(32u<<4);
            band_context.tex1=linear ? 1u<<5 : 0u;
            band_context.clamp=1u|(1u<<2);
            ++renderer::g_setup_generation;
            for(bool native:{false,true}) {
                gpu::upload_surface_pixels(band_display.native_color,logical_w,logical_h,reset,true,{});
                const auto v=gpu::make_sprite({1728.25,1826.5,639.5,37.25,.5+padding,.5,640.,32.},0x80408072u);
                if(native) {
                    gpu::publish_image({{band_object,0,0},view_width,32,PSMCT24,poison});
                    gpu::draw_raster_band(band_state,v.data(),{all.raster,source_top,padding,display::RasterGrid::guest,all.storage});
                }
                else gpu::draw(band_state,v.data(),2,{band_context.tex0,{band_object,0,0},{}},0);
                auto &out=native ? retained : uploaded;
                need(gpu::display(band_display,out,image_w,image_h),"cannot read tinted backdrop band");
            }
            need(uploaded==retained,"guest-grid captured band differs from ordinary GS texture sampling");
            // A scheduler boundary can separate the IMAGE and its sprite.
            // A matching descriptor samples the GPU version without asking
            // the CPU for pixels, even when no draw consumed the publication.
            struct CountReads final : display::CapturePixels {
                std::shared_ptr<const display::CapturePixels> original;
                mutable unsigned reads{};
                std::span<const std::uint8_t> read() const override {
                    ++reads;return original->read();
                }
            };
            auto counted=std::make_shared<CountReads>();
            counted->original=all.storage;
            gpu::publish_image({{band_object,0,0},view_width,32,PSMCT24,poison});
            gpu::publish_band_image({{all.raster,source_top,padding,display::RasterGrid::guest,counted},view_width});
            gpu::upload_surface_pixels(band_display.native_color,logical_w,logical_h,reset,true,{});
            const auto independent=gpu::make_sprite({1728.25,1826.5,639.5,37.25,.5+padding,.5,640.,32.},0x80408072u);
            gpu::draw(band_state,independent.data(),2,{band_context.tex0,{band_object,0,0},{}},0);
            need(gpu::display(band_display,retained,image_w,image_h) && retained==uploaded && !counted->reads,
                 "standalone band publication lost GPU ownership or its source bytes");
            if(linear) {
                // Frame restores discard the producer capture. Saving needs
                // only the last published band in its original image format.
                ps2::state::Writer saved;
                gpu::image_state(saved);
                need(counted->reads==1,"checkpoint missed the independently published IMAGE");
                gpu::publish_image({{band_object,0,0},view_width,32,PSMCT24,poison});
                ps2::state::Reader restored(saved.out.data(),saved.out.size());
                gpu::image_state(restored);
            }
            gpu::upload_surface_pixels(band_display.native_color,logical_w,logical_h,reset,true,{});
            need(gpu::display(band_display,retained,image_w,image_h) && retained!=uploaded,
                 "the tinted band did not draw over the control image");
            const auto v=gpu::make_sprite({1728.25,1826.5,639.5,37.25,.5+padding,.5,640.,32.},0x80408072u);
            gpu::draw(band_state,v.data(),2,{band_context.tex0,{band_object,0,0},{}},0);
            need(gpu::display(band_display,retained,image_w,image_h) && retained==uploaded,
                 "later descriptor reader lost the captured band");
        }
        // The same image identity can be looked up through the palette
        // input alone. Poison its old layout so stale CLUT views fail here.
        const scene_source::PaletteSource band_palette{{band_object,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
        const scene_source::ImageSource indices{band_object+320,0,0};
        const std::array<std::uint8_t,1> index{5};
        gpu::publish_image({{indices.object,indices.part,indices.bank},1,1,PSMT8,index});
        for(bool select:{true,false}) {
            gpu::publish_image({{band_object,0,0},1,1,PSMT8,index});
            const auto v=gpu::make_sprite({1728.25,1826.5,639.5,37.25,.5+padding,.5,640.,32.},0x80408072u);
            gpu::draw_raster_band(band_state,v.data(),{all.raster,source_top,padding,display::RasterGrid::guest,all.storage});
            if(select)need(gpu::select_palette(band_palette),"palette selection read the retired backdrop image");
            std::uint32_t state[24]{};
            state[0]=2;state[14]=PSMT8;state[16]=PSMCT24;
            const auto texture=gpu::bind_native_image(state,nullptr,indices,band_palette,{});
            const auto offset=3u*index[0];
            const unsigned rgb=band_bytes[offset]|(unsigned(band_bytes[offset+1])<<8)|(unsigned(band_bytes[offset+2])<<16);
            need(texture && (texture->palette->entries[index[0]]&0xffffffu)==rgb,
                 "indexed texture did not bind colors from its ordered capture band");
        }
        gpu::publish_display(owner.turn(4,{true,0x806b2517u,0x5678u}));
        const auto tail=gpu::capture_span({resources,resources->colors[0],at1::backdrop::tile_count-1,1});
        need(tail.storage && tail.offset==0 && tail.storage->read().size()==at1::backdrop::tile_bytes,
             "a new color at the last guest tile read back an earlier tile");
        check_solid(0,0x6b2517u,320,224);
        const auto expected_tail=bytes(0x6b2517u);
        need(std::ranges::equal(tail.rgb().first(3),expected_tail),"broader capture invalidated held suffix");
        gpu::publish_display(owner.turn(5,{true,0x8029a4d3u,0x9abcu}));
        check_solid(1,0x29a4d3u,624,432);

        // Independent native depth inputs: preserve float depth itself rather
        // than reconstructing it from the exact integer plane on resize/load.
        std::vector<unsigned> raw_depth(std::size_t(width)*height,0xfa009abcu);
        auto raw_destination=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;raw_destination.texture=SC.gen->depth_owner->integer;
        auto raw_layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;raw_layout.bytesPerRow=width*4;raw_layout.rowsPerImage=height;
        const At1VkExtent3D raw_extent{width,height,1};
        at1VkUploadTexture(g_device,&raw_destination,raw_depth.data(),raw_depth.size()*4,&raw_layout,&raw_extent);
        const auto depth_encoder=at1VkBeginEncoding(g_device);
        auto depth_attachment=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth_attachment.view=SC.gen->depth;depth_attachment.depthLoadOp=At1VkLoadOp_Clear;
        depth_attachment.depthStoreOp=At1VkStoreOp_Store;depth_attachment.depthClearValue=.375f;
        auto depth_descriptor=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;depth_descriptor.depthStencilAttachment=&depth_attachment;
        const auto depth_pass=at1VkEncoderBeginRenderPass(depth_encoder,&depth_descriptor);
        at1VkRenderPassEnd(depth_pass);
        const auto depth_command=at1VkEncoderFinish(depth_encoder);
        need(depth_command && at1VkSubmit(g_device,1,&depth_command),"seed independent native float depth");
        at1VkCommandBufferRelease(depth_command);at1VkEncoderRelease(depth_encoder);
        SC.gen->depth_owner->native_write(false,raw_depth.front());

        // A resize preserves both published banks even before either has a
        // new writer. Capture must not recreate one on demand from stale RAM.
        const auto check_depth=[&](unsigned expected_raw=0xfa009abcu,float expected_float=.375f,bool exterior=true) {
            for(unsigned bank=0;bank<2;++bank) {
                const auto surface=hw::scene_read_surface(resources->colors[bank].value);
                need(bool(surface) && surface.depth_resource==resources->depth.value,
                     "resize or restore replaced shared source depth identity");
                // Native snapshots own complete attachments, including the
                // exterior of the authored viewport in a wide presentation.
                for(const auto point:{std::pair{0u,0u},std::pair{surface.color.width/4,surface.color.height/4},
                                     std::pair{surface.color.width/2,surface.color.height/2}}) {
                    if(!exterior && point==std::pair{0u,0u})continue;
                    const auto raw=read_sample(surface.integer,point.first,point.second);
                    const auto depth=read_sample(surface.depth,point.first,point.second,true);
                    if(raw!=expected_raw || depth!=std::bit_cast<unsigned>(expected_float))
                        std::cerr<<"capture depth after "<<captures<<" reads, scale "<<g_scale<<" wide "<<wide
                            <<" bank "<<bank<<" sample ("<<point.first<<','<<point.second<<") raw 0x"<<std::hex<<raw
                            <<" float 0x"<<depth<<std::dec<<'\n';
                    need(raw==expected_raw,"native surface resize or restore lost shared exact depth");
                    need(depth==std::bit_cast<unsigned>(expected_float),
                         "native surface resize or restore lost fixed-function depth");
                }
            }
        };
        gpu::wait_idle();check_depth();
        {
            // Only bank one visits the intermediate chart. Bank zero's
            // color is still compatible on return, but authoritative Z is
            // now on the other chart. It must not be copied or replaced.
            const auto retained=hw::scene_read_color(resources->colors[0].value);
            hw::scene_extent(width+64u*g_scale,height+32u*g_scale,logical_w,logical_h,wide,wide?.75f:1.f);
            check_solid(1,0x29a4d3u);
            hw::scene_extent(width,height,logical_w,logical_h,wide,wide?.75f:1.f);
            check_solid(0,0x6b2517u);
            const auto joined=hw::scene_read_color(resources->colors[0].value);
            need(joined.color==retained.color,"compatible color was replaced while joining shared depth");
            check_solid(1,0x29a4d3u);
            check_depth();
        }
        hw::scene_extent(width+64u*g_scale,height+32u*g_scale,logical_w,logical_h,wide,wide?.75f:1.f);
        check_solid(0,0x6b2517u);check_solid(1,0x29a4d3u);
        check_depth();
        need(read_sample(held.color,held_x,held_y)==old,"resize destroyed an older native color lease");

        std::array<unsigned,2> saved_corners{};
        for(unsigned bank=0;bank<2;++bank) {
            const auto color=hw::scene_read_color(resources->colors[bank].value);
            saved_corners[bank]=read_sample(color.color,0,0);
        }
        ps2::state::Writer saved;gpu::surface_state(saved);
        {
            gpu::wait_idle();
            const auto before=at1VkDeviceGetCompletedSubmissionIndex(g_device);
            ps2::state::Writer repeated;gpu::surface_state(repeated);
            gpu::wait_idle();
            need(repeated.out==saved.out,"unchanged checkpoint changed its serialized pixels");
            need(at1VkDeviceGetCompletedSubmissionIndex(g_device)==before,
                 "unchanged checkpoint submitted another GPU readback");
        }
        ps2::state::Writer legacy;
        legacy.format_version=54;
        gpu::surface_state(legacy);
        const auto archived=hw::scene_read_color(resources->colors[0].value);
        const auto repeated_depth_bytes=2ull*(sizeof(std::uint32_t)+std::uint64_t(archived.width)*archived.height*4);
        need(legacy.out.size()==saved.out.size()+repeated_depth_bytes,
             "checkpoint did not store shared depth exactly once");
        const auto saved_owner=owner.snapshot();
        const auto saved_turn=owner.turn(6,{false,0,0});
        gpu::publish_display(owner.turn(6,{true,0x80eeddccu,0}));
        gpu::publish_display(owner.turn(7,{true,0x80775533u,0}));
        const unsigned restored_width=width+128u*g_scale,restored_height=height+64u*g_scale;
        hw::scene_extent(restored_width,restored_height,logical_w,logical_h,wide,wide?.75f:1.f);
        // Capture the last display picture from a separate lifetime, then
        // load the checkpoint. An F9 request can still name that picture.
        const auto replacement=owner.initialize(0xade000,1,
            {logical_w,logical_h,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
            {logical_w,logical_h,true,false});
        gpu::publish_display(owner.turn(0,{true,0x80651392u,0},true));
        const DisplaySource obsolete{replacement->colors[0].value,logical_w,logical_h,false};
        std::vector<std::uint32_t> screenshot;
        std::uint32_t screenshot_width{},screenshot_height{};
        need(gpu::display(obsolete,screenshot,screenshot_width,screenshot_height) &&
             screenshot_width==restored_width && screenshot_height==restored_height &&
             (screenshot[std::size_t(screenshot_height/2)*screenshot_width+screenshot_width/2]&0xffffffu)==0x651392u,
             "last display capture lost the current native picture");

        // Restore both colors and both independent depth representations.
        gpu::wait_idle();gpu::restore_display(nullptr);
        owner.restore(saved_owner,2);
        auto restored_turn=saved_turn;restored_turn.resources=owner.current();
        gpu::restore_display(&restored_turn);
        ps2::state::Reader older(legacy.out.data(),legacy.out.size());
        older.format_version=54;
        gpu::surface_state(older);older.require_end();
        ps2::state::Writer migrated;gpu::surface_state(migrated);
        need(migrated.out==saved.out,"legacy shared depth changed on migration");
        ps2::state::Reader restore(saved.out.data(),saved.out.size());gpu::surface_state(restore);
        {
            const auto before=at1VkDeviceGetCompletedSubmissionIndex(g_device);
            ps2::state::Writer cold;gpu::surface_state(cold);
            gpu::wait_idle();
            need(cold.out==saved.out,"unused restored banks changed their checkpoint bytes");
            need(at1VkDeviceGetCompletedSubmissionIndex(g_device)==before,
                 "saving unused restored banks submitted GPU materialization");
        }
        need(!gpu::display(obsolete,screenshot,screenshot_width,screenshot_height) &&
             screenshot.empty() && !screenshot_width && !screenshot_height,
             "capture of a retired display returned stale pixels after state replacement");
        check_solid(0,0x6b2517u);check_solid(1,0x29a4d3u);
        check_depth();
        for(unsigned bank=0;bank<2;++bank) {
            const auto color=hw::scene_read_color(resources->colors[bank].value);
            need(color.width==restored_width && color.height==restored_height,
                 "native state restored an obsolete drawable extent");
            need(read_sample(color.color,0,0)==saved_corners[bank],"native state lost color outside the wide source viewport");
        }
        need(read_sample(held.color,held_x,held_y)==old,"state restore changed a held native color lease");
        gpu::publish_display(owner.turn(8,{true,0x80abc987u,0x2468u}));
        check_solid(0,0xabc987u);check_solid(1,0x29a4d3u);
        check_depth(0x2468u,float(0x2468u)/16777216.f,false);

        // A rotating display can receive the same immutable RGB upload after
        // every clear. A write through the other bank changes their shared Z.
        const auto backdrop=std::make_shared<const std::vector<std::uint32_t>>(
            logical_w*logical_h,0x00314159u);
        const auto changed=std::make_shared<const std::vector<std::uint32_t>>(
            logical_w*logical_h,0x00271828u);
        for(unsigned tick=8;tick<=16;++tick) {
            const auto turn=owner.turn(tick,{true,0x80616161u,tick==13 ? 0x4321u : 0u});
            gpu::publish_display(turn);
            const auto bank=turn.resources->colors[turn.draw_bank].value;
            const auto pixels=tick==16 ? changed : backdrop;
            gpu::upload_surface_pixels(bank,logical_w,logical_h,pixels,true,{});
            gpu::wait_idle();
            const auto physical=hw::scene_read_surface(bank);
            need(physical && (read_sample(physical.color.color,width/2,height/2)&0xffffffu)==pixels->front(),
                 "backdrop reused pixels from a previous immutable image");
            const auto z=tick==13 ? 0x4321u : 0u;
            need(read_sample(physical.integer,width/2,height/2)==z &&
                 read_sample(physical.depth,width/2,height/2,true)==std::bit_cast<unsigned>(float(z)/16777216.f),
                 "repeated RGB backdrop lost a shared depth clear");
        }
        {
            const auto resource=owner.current()->colors[0].value;
            const auto paired=hw::scene_read_surface(resource);
            gpu::wait_idle();
            auto encoder=at1VkBeginEncoding(g_device);
            auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            z.view=paired.depth;z.depthLoadOp=At1VkLoadOp_Clear;z.depthStoreOp=At1VkStoreOp_Store;
            // Earlier wide-chart clears cover only their authored viewport.
            // Seed the entire allocation so this test starts from a proven
            // paired value, including the exterior texels at higher density.
            constexpr unsigned sentinel=7;
            auto raw=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            raw.view=paired.integer;raw.loadOp=At1VkLoadOp_Clear;raw.storeOp=At1VkStoreOp_Store;
            raw.clearValue.r=sentinel;
            z.depthClearValue=float(sentinel)/16777216.f;
            auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.depthStencilAttachment=&z;
            desc.colorAttachments=&raw;desc.colorAttachmentCount=1;
            auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);
            need(pass,"seed the complete checkpoint depth allocation");at1VkRenderPassEnd(pass);
            paired.depth_owner->native_clear();
            desc.colorAttachments=nullptr;desc.colorAttachmentCount=0;
            z.depthClearValue=3.5f/16777216.f;
            pass=at1VkEncoderBeginRenderPass(encoder,&desc);
            need(pass,"begin a raster-only depth write");at1VkRenderPassEnd(pass);
            auto command=at1VkEncoderFinish(encoder);
            need(command && at1VkSubmit(g_device,1,&command),"submit a raster-only depth write");
            at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
            paired.depth_owner->mark_native_depth_write();
            ps2::state::Writer raster;gpu::surface_state(raster);
            const auto captured=hw::scene_checkpoint_planes(paired);
            const auto physical_raw=read_sample(paired.integer,0,0);
            const bool preserved=captured.raster_depth && !captured.planes[1] && captured.planes[2] &&
                                 paired.depth_owner->integer_pending() && physical_raw==sentinel;
            if(!preserved)std::cerr<<"checkpoint "<<paired.color.width<<'x'<<paired.color.height
                <<" wide="<<wide<<" canonical="<<captured.raster_depth
                <<" raw_words="<<captured.planes[1].pixels.size()<<" raster_words="<<captured.planes[2].pixels.size()
                <<" pending="<<paired.depth_owner->integer_pending()<<" raw="<<physical_raw
                <<" expected sentinel="<<sentinel<<'\n';
            need(preserved,"raster-only checkpoint exports and reads no integer plane");
            ps2::state::Writer v55;v55.format_version=55;gpu::surface_state(v55);
            need(v55.out.size()==raster.out.size()+std::uint64_t(paired.color.width)*paired.color.height*4,
                 "checkpoint stores one depth payload for both color owners");
            ps2::state::Reader truncated(raster.out.data(),raster.out.size()-1);
            bool rejected=false;
            try { gpu::surface_state(truncated); } catch (const std::runtime_error &) { rejected=true; }
            ps2::state::Writer intact;gpu::surface_state(intact);
            need(rejected && intact.out==raster.out,"a truncated compact checkpoint preserves every live owner");
            ps2::state::Reader restore_raster(raster.out.data(),raster.out.size());
            gpu::surface_state(restore_raster);restore_raster.require_end();
            ps2::state::Writer cold;gpu::surface_state(cold);
            need(cold.out==raster.out,"cold save preserves the compact depth representation");
            ps2::state::Reader restore_v55(v55.out.data(),v55.out.size());restore_v55.format_version=55;
            gpu::surface_state(restore_v55);restore_v55.require_end();
            ps2::state::Writer migrated_v55;gpu::surface_state(migrated_v55);
            need(migrated_v55.out==raster.out,"v55's complete equivalent pair has the same canonical encoding");
            ps2::state::Reader restore_again(raster.out.data(),raster.out.size());
            gpu::surface_state(restore_again);
            const auto restored=hw::scene_read_surface(resource);
            gpu::wait_idle();
            need(restored.depth_owner->integer_pending() &&
                 read_sample(restored.depth,0,0,true)==std::bit_cast<unsigned>(3.5f/16777216.f),
                 "restore uploads D32 without reconstructing the unused raw plane");
            encoder=at1VkBeginEncoding(g_device);restored.export_depth(encoder);
            command=at1VkEncoderFinish(encoder);
            need(command && at1VkSubmit(g_device,1,&command),"submit the first integer consumer after restore");
            at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
            need(read_sample(restored.integer,0,0)==4 && !restored.depth_owner->integer_pending() &&
                 restored.depth_owner->raster_supplies_integer(),
                 "a completed raw export keeps its rounded D32 provenance at the half-step");
            ps2::state::Writer exported;gpu::surface_state(exported);
            need(exported.out==raster.out && !hw::scene_checkpoint_planes(restored).planes[1],
                 "checkpoint after a raw reader still downloads only the canonical depth");

            // Legacy files and direct imports supply this proof as a flag.
            // Two banks can name a low raw plane independent of fractional D32.
            ps2::state::Reader load_template(raster.out.data(),raster.out.size());gpu::surface_state(load_template);
            std::vector<hw::SceneSurfaceValue> imported;
            for(const auto &binding:hw::scene_surface_bindings()) {
                if(!binding.color)continue;
                const auto saved=hw::scene_saved_surface(binding.color);
                need(bool(saved),"retain both cold aliases for direct import");
                auto &value=imported.emplace_back(*saved.color);
                value.exact_float=1;
                if(!value.depth.empty())value.integer.assign(value.depth.size(),7u);
            }
            hw::scene_restore_surface_values(std::move(imported));
            const auto cold_pair=hw::scene_saved_surface(resource);
            need(cold_pair && !cold_pair.depth->exact_float && cold_pair.depth->integer.front()==7u,
                 "a claimed legacy exact-grid flag cannot discard the independently supplied raw value");
            const auto independent=hw::scene_read_surface(resource);gpu::wait_idle();
            need(!independent.depth_owner->raster_supplies_integer() &&
                 read_sample(independent.integer,0,0)==7u &&
                 read_sample(independent.depth,0,0,true)==std::bit_cast<unsigned>(3.5f/16777216.f),
                 "the admitted import preserves both independently supplied samples");
            ps2::state::Writer full_pair;gpu::surface_state(full_pair);
            need(full_pair.out.size()==v55.out.size(),"v56 keeps the independent R32 payload for the shared owner");
        }
    }
    std::cout<<"Native surface capture at "<<g_scale<<"x: both banks, sample zero, wide chart, interleaved writes, held leases, resize and restore preserve RGB and depth.\n";
}
