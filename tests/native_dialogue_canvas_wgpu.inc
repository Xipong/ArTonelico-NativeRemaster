// Optional consumer for canvases captured by the real editable-dialogue AOT
// fixture. Reuses only the Vulkan device/context above; the scene projection,
// operation ordering, compute shader and readback are the production path.
void dialogue_canvas(Fixture &f,const at1::native_ui::Canvas &canvas,unsigned index,
                     bool use_retained_target,int side=0,bool actor=false) {
    using namespace live;
    scene_reset();
    const auto aspect=::at1::camera::drawable_aspect(int(f.width),int(f.height),f.wide);
    const auto scale=::at1::camera::x_scale(aspect);
    scene_extent(f.width,f.height,640,448,f.wide,scale);
    scene_motion_capture(!side);
    SC.gen=make_gen(f.width,f.height,640,448);
    check(bool(SC.gen),"dialogue native attachment");
    SC.gen->widescreen=f.wide;
    SC.gen->x_scale=scale;
    SC.valid=true;SC.fbp=0;SC.fbw=10;SC.fpsm=1;
    SC.logical_w=640;SC.logical_h=448;
    SC.width=f.width;SC.height=f.height;SC.widescreen=f.wide;SC.x_scale=scale;
    Rect view;view.add(0,0,639,447);
    SC.color_pages=scene_pages(0,10,1,view);SC.depth_pages.reset();
    constexpr unsigned panel_rgb=0x004e3029,tip_rgb=0x00a053d2;
    const bool blend_chrome=side>0;
    const bool freeze_chrome=actor && blend_chrome;
    constexpr unsigned background=0x5d9f4c1e,replay_background=0xa8327fbc;
    std::vector<unsigned> initial(f.width*f.height,background);
    auto target=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;target.texture=SC.gen->color;
    auto replay_target=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    auto replay=make_gen(f.width,f.height,640,448,false);
    check(bool(replay),"dialogue replay attachment");
    replay_target.texture=replay->color;
    auto rows=AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;rows.bytesPerRow=f.width*4;rows.rowsPerImage=f.height;
    const At1HalExtent3D size{f.width,f.height,1};
    at1HalQueueWriteTexture(f.gpu.queue,&target,initial.data(),initial.size()*4,&rows,&size);
    std::fill(initial.begin(),initial.end(),replay_background);
    at1HalQueueWriteTexture(f.gpu.queue,&replay_target,initial.data(),initial.size()*4,&rows,&size);

    // Admit the actual unclobbered canvas through the real renderer bridge.
    // This is a controlled full-screen CT24 target, not a gameplay capture.
    ps2::gs::State state{};state.prmodecont=1;
    state.ctx[0].frame=0x10a0000;
    state.ctx[0].xyoffset=std::uint64_t(1728*16)|(std::uint64_t(1824*16)<<32);
    state.ctx[0].scissor=(639ull<<16)|(447ull<<48);
    native_ui_bridge::Target admitted;
    check(native_ui_bridge::admit(state,canvas,admitted),"captured dialogue bridge admission");
    scene_position(1);
    const auto destination_id=SC.gen->id;
    std::uint64_t offscreen_id=0;
    if(use_retained_target) {
        scene_retain_work(true,true);
        SC.gen=make_gen(320,224,320,224);
        check(bool(SC.gen),"unrelated offscreen attachment");
        offscreen_id=SC.gen->id;
        SC.fbp=0x2800;SC.fbw=5;SC.logical_w=320;SC.logical_h=224;
        SC.width=320;SC.height=224;SC.widescreen=false;SC.x_scale=1.f;
        Rect offscreen;offscreen.add(0,0,319,223);
        SC.color_pages=scene_pages(SC.fbp,SC.fbw,SC.fpsm,offscreen);
    }
    at1::dialogue_scene::Ticket ticket;
    int panel_left=0,panel_right=0,panel_top=0,panel_bottom=0,dx=0;
    int tip_left=0,tip_right=0,tip_top=0,tip_bottom=0;
    unsigned chrome_ops=0;
    if (side) {
        panel_left=canvas.x-1;panel_right=canvas.x+canvas.width+1;
        panel_top=canvas.y-2;panel_bottom=canvas.y+canvas.height+2;
        ticket={7,5,0xc3fb98,scale,{{panel_left,panel_top,panel_right,panel_bottom},
            side<0 ? -2000 : 2000,canvas.x}};
        if (actor) {
            const auto body_dx=ticket.placement.shift(scale);
            check(body_dx && *body_dx,"controlled body must enter the wide apron");
            tip_left=panel_left+12;tip_right=tip_left+39;
            tip_top=panel_bottom+2;tip_bottom=tip_top+43;
            check(tip_right<=632 && tip_bottom<=440,"controlled actor tip extent");
            ticket.placement.baseline.right=std::max(panel_right,tip_right);
            ticket.placement.baseline.bottom=tip_bottom;
            ticket.placement.original_x=canvas.x;
            ticket.actor_tip=true;ticket.body_dx=*body_dx;ticket.tip_dx=0;
        }
        check(scene_dialogue_begin(ticket),"side group begin");
        std::array<unsigned,kPrimWords> rect{};
        rect[1]=1;
        rect[4]=std::bit_cast<unsigned>(float(panel_left));rect[5]=std::bit_cast<unsigned>(float(panel_top));
        rect[6]=std::bit_cast<unsigned>(float(panel_right-panel_left));
        rect[7]=std::bit_cast<unsigned>(float(panel_bottom-panel_top));
        rect[13]=(blend_chrome ? 0x40000000u : 0x80000000u)|panel_rgb;
        std::array<unsigned,kSetupWords> setup{};
        setup[0]=2048u|(blend_chrome ? 8u : 0u);setup[2]=10;setup[3]=1;
        if (blend_chrome)setup[7]=0x44u<<12;
        setup[10]=639u<<16;setup[11]=447u<<16;
        if (freeze_chrome) {
            // Exact packed CT32 texel. DECAL RGB makes the frozen texture
            // distinguishable from the original vertex tint.
            constexpr unsigned texture_block=0x3f00, texel=0x80000000u|panel_rgb;
            setup[0]|=2u|16u;setup[7]|=1u<<20;rect[13]=0x40fafafau;
            setup[12]=texture_block;setup[13]=1;
            setup[25]=texture_block*256;setup[26]=1;setup[28]=6u|(5u<<4);setup[29]=~0u;
            at1HalQueueWriteBuffer(f.gpu.queue,f.vram,std::uint64_t(setup[25])*f.scale*f.scale,&texel,sizeof texel);
            SC.gen->memory_layout={SC.fbp,SC.fbw,SC.fpsm,SC.zbp,SC.zpsm,SC.logical_w,SC.logical_h,
                SC.width,SC.height,f.scale,scene_x_projection(scale),true,false};
        }
        SceneBatch geometry{rect.data(),1,setup.data(),1,0,10,1,0,0,false,false,
            panel_left,panel_top,panel_right-1,panel_bottom-1,nullptr,0,7};
        geometry.frozen_snapshot=freeze_chrome;
        scene_batch(geometry,false,~0u,{});
        check(LV.ops.size()==(blend_chrome ? 2u:1u)+unsigned(freeze_chrome) &&
              LV.ops.back().kind==LOp::Draw &&
              (!blend_chrome || LV.ops[unsigned(freeze_chrome)].kind==LOp::Copy) &&
              (!freeze_chrome || LV.ops.front().kind==LOp::TextureFreeze),
              "ordinary chrome and its exact snapshots did not enter the ordered tape");
        if (actor) {
            rect[4]=std::bit_cast<unsigned>(float(tip_left));rect[5]=std::bit_cast<unsigned>(float(tip_top));
            rect[6]=std::bit_cast<unsigned>(float(tip_right-tip_left));rect[7]=std::bit_cast<unsigned>(float(tip_bottom-tip_top));
            rect[13]=0x80000000u|tip_rgb;
            setup[0]=2048u;setup[7]=0;
            if (freeze_chrome) {
                // Like the live even bank, the late actor-tip texture
                // overlaps the CT24 target's packed pages. Its indices use
                // T4HL; a separate CLUT entry supplies the expected color.
                constexpr unsigned texture_block=1024, index=3;
                constexpr unsigned word=(index<<24)|0x00fefdfcu, palette=0x80000000u|tip_rgb;
                setup[0]|=2u|8u|16u;setup[7]=(0x44u<<12)|(1u<<20);rect[13]=0x80fafafau;
                setup[12]=texture_block;setup[13]=4;setup[14]=0x24u;
                setup[25]=texture_block*256;setup[26]=4;setup[28]=6u|(5u<<4)|(24u<<11);setup[29]=0xfu;
                check((scene_pages(texture_block,4,0x24u,{0,0,0,0})&SC.color_pages).any(),
                      "actor-tip fixture lost the packed page alias");
                at1HalQueueWriteBuffer(f.gpu.queue,f.vram,std::uint64_t(setup[25])*f.scale*f.scale,&word,sizeof word);
                at1HalQueueWriteBuffer(f.gpu.queue,f.clut,index*sizeof palette,&palette,sizeof palette);
                scene_position(2);
            }
            SceneBatch tip{rect.data(),1,setup.data(),1,0,10,1,0,0,false,false,
                tip_left,tip_top,tip_right-1,tip_bottom-1,nullptr,0,7};
            tip.actor_tip_ordinal=0;tip.actor_tip_source=ticket.source;
            tip.actor_tip_serial=ticket.serial;tip.actor_tip_slot=ticket.slot;
            tip.frozen_snapshot=freeze_chrome;
            scene_batch(tip,false,~0u,{});
            check(scene_dialogue.actor_tips==1,"authenticated actor primitive reached native scene");
        }
        chrome_ops=unsigned(LV.ops.size());
    }
    const auto canvas_frontier=freeze_chrome ? 3u : 1u;
    scene_position(canvas_frontier);
    const auto clip=scene_canvas(admitted,canvas,0);
    check(clip.width && clip.height && LV.ops.size()==chrome_ops+1 && LV.ops.back().after==canvas_frontier &&
          LV.ops.back().g->id==destination_id,
          "captured dialogue lost its native target or ordering");
    if(use_retained_target) {
        check(SC.gen->id==offscreen_id,"dialogue displaced the unrelated offscreen writer");
        const auto selected=scene_picture({0,10,1,0,0,640,448,0,false,false,7},true,true);
        check(selected.width==f.width && selected.height==f.height && selected.audit_bank==destination_id &&
              selected.canvases==1 && SC.selection && SC.selection->widescreen==f.wide,
              "dialogue fell back from the retained native target");
    }
    auto &owner=*LV.ops.back().g;
    if (!side) motion_begin_native(owner,LV.ops.back());
    std::array<unsigned,64> parameters{};
    const unsigned words[]{admitted.bp,admitted.bw,unsigned(canvas.x),unsigned(canvas.y),canvas.width,canvas.height,
        0,admitted.left,admitted.right,admitted.top,admitted.bottom,admitted.psm,canvas.raster_scale,
        0,canvas.width*canvas.height,canvas.width,unsigned(canvas.x),clip.logical_w,clip.logical_h,
        clip.x,clip.y,clip.width,clip.height,scene_x_projection(clip.x_scale),0,clip.source_x,clip.source_y,
        unsigned(clip.logical_w!=0)};
    std::copy(std::begin(words),std::end(words),parameters.begin());
    const auto original=parameters;
    if (side) {
        const auto original_vertices=LV.vertices;
        const auto proven=scene_dialogue;
        auto wrong=ticket;
        wrong.serial++;
        check(!scene_dialogue_end(wrong,{&parameters,1}) && parameters==original &&
              LV.vertices.front().x==original_vertices.front().x,"mismatched token changed ordered commands");
        // Recreate the same group in the existing tape after consuming the
        // mismatch, so the positive test never edits partially accepted work.
        check(!scene_dialogue_selected(),"mismatched token minted a source receipt");
        // The fixture only restores the capture cursor. Admission and all
        // mutation still go through the production owner.
        if (actor) {
            scene_dialogue=proven;
            scene_dialogue.actor_tips=0;
            check(!scene_dialogue_end(ticket,{&parameters,1}) && parameters==original,
                  "unproven actor intent must leave canonical layout");
        }
        if (freeze_chrome) {
            auto &freeze=LV.ops[proven.first];
            auto &copy=LV.ops[proven.first+1];
            auto &draw=LV.ops[proven.first+2];
            check(freeze.after==copy.after && copy.after==draw.after &&
                  source_needs_decode(LV.setups.data(),false),"leading freeze has no real material dependency");
            const auto refused=[&](const char *reason,SceneDialogueNativeCommands commands={1,4}) {
                scene_dialogue=proven;
                check(!scene_dialogue_end(ticket,{&parameters,1},commands) && parameters==original &&
                      std::equal(LV.vertices.begin(),LV.vertices.end(),original_vertices.begin(),
                          [](const auto &a,const auto &b){return a.x==b.x;}),reason);
            };
            const auto first=LV.ops.begin()+proven.first;
            std::rotate(first,first+1,first+3); // first relocated destination copy and draw precede the freeze
            refused("freeze after relocation entered the group");
            std::rotate(first,first+2,first+3);
            const auto source=freeze.g;
            freeze.g=replay.get();
            refused("freeze from another generation entered the group");
            freeze.g=source;
            ++freeze.memory_layout.width;
            refused("freeze from another target layout entered the group");
            --freeze.memory_layout.width;
            copy.kind=LOp::SourceCopy;
            refused("color feedback dependency entered the group");
            copy.kind=LOp::Copy;
            ++copy.after;
            refused("dependency crossed the material freeze command");
            --copy.after;

            const auto late=proven.first+3;
            check(LV.ops[late].kind==LOp::TextureFreeze && LV.ops[late+1].kind==LOp::Copy &&
                  LV.ops[late+2].kind==LOp::Draw && LV.ops[late+2].after==2,
                  "late tip did not preserve its frozen material and destination snapshot");
            const auto tip_setup=std::size_t(LV.vertices[proven.actor_tip_first].si&0x3fffffffu)*kHwSetup;
            auto *tip_words=LV.setups.data()+tip_setup;
            check(source_needs_decode(tip_words,false) && tip_words[14]==0x24u && !(tip_words[41]&128u),
                  "late freeze has no actual high-lane latched read");
            refused("missing native command proof accepted a late CLUT read",{});
            refused("packed or palette command entered the proven prefix",{2,4});
            refused("freeze outside the native command proof was accepted",{1,2});
            tip_words[14]=0;
            refused("late RGB texels depended on moved color");
            tip_words[14]=0x24u;
            tip_words[41]|=128u;
            refused("late unlatched palette depended on moved color");
            tip_words[41]&=~128u;
            draw.memory_layout.depth=true;
            refused("earlier depth write escaped the color lane proof");
            draw.memory_layout.depth=false;
            --LV.ops.back().after;
            refused("unknown reader joined the late freeze frontier");
            ++LV.ops.back().after;
        }
        const auto original_setups=freeze_chrome ? LV.setups : std::vector<std::uint32_t>{};
        scene_dialogue=proven;
        const auto moved=scene_dialogue_end(ticket,{&parameters,1},freeze_chrome ? SceneDialogueNativeCommands{1,4}
                                                                                : SceneDialogueNativeCommands{});
        if (freeze_chrome)
            check(LV.ops[proven.first].kind==LOp::TextureFreeze && LV.setups==original_setups,
                  "relocation rewrote the material freeze or original packed data");
        check(moved && moved.serial==ticket.serial && moved.dx*side>0 &&
              std::equal(parameters.begin(),parameters.begin()+17,original.begin()),
              "side group upload parameters or signed shift changed");
        dx=moved.dx;
        check(parameters[25]==unsigned(canvas.x+dx),"body did not move with chrome");
        const auto scene=SceneDisplay{0,10,1,0,0,640,448,0,false,false,7};
        auto wrong_source=scene;wrong_source.source_frame=8;
        scene_picture(wrong_source,true);
        check(!scene_dialogue_selected(),"side receipt escaped its source");
        scene_picture(scene,true);
        check(scene_dialogue_selected().dx==dx,"side receipt lost selected color owner");
        const auto texture=scene_seal_texture();
        check(texture && texture.dialogue.shown_at(ticket.source) && texture.dialogue.generation==texture.generation &&
              texture.dialogue.serial==ticket.serial,"texture seal lost its actual painted balloon");
    }
    const auto param=f.gpu.buffer(256,At1HalBufferUsage_Uniform|At1HalBufferUsage_CopyDst,parameters.data());
    const auto data=f.gpu.buffer(canvas.rgba.size()*4,At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst,canvas.rgba.data());
    const At1HalBuffer dummy[]{f.gpu.buffer(256,At1HalBufferUsage_Storage),f.gpu.buffer(256,At1HalBufferUsage_Storage),
                             f.gpu.buffer(256,At1HalBufferUsage_Storage)};
    const At1HalBuffer buffers[]{f.vram,f.tables,param,data,f.clut,dummy[0],dummy[1],dummy[2]};
    At1HalBindGroupEntry entries[8];
    for(unsigned i=0;i<8;++i) {
        entries[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;entries[i].buffer=buffers[i];
        entries[i].size=i==2?256:AT1_HAL_WHOLE_SIZE;
    }
    auto bd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;bd.layout=f.layout;bd.entryCount=8;bd.entries=entries;
    const auto group=at1HalDeviceCreateBindGroup(f.gpu.device,&bd);
    const auto bytes=std::size_t(f.pitch)*f.height*4;
    const auto readback=f.gpu.buffer(bytes*2,At1HalBufferUsage_CopyDst|At1HalBufferUsage_MapRead);
    if (side) scene_prepare(data);
    const auto encoder=at1HalBeginEncoding(f.gpu.device,nullptr);
    check(!scene_encode(encoder,0,nullptr,group) && LV.cursor==0,"dialogue scene ran before source boundary");
    if (freeze_chrome) {
        check(!scene_encode(encoder,1,nullptr,group) && LV.cursor==3,"first native batch crossed the late freeze");
        check(!scene_encode(encoder,2,nullptr,group) && LV.cursor==chrome_ops,"late tip snapshot crossed the body canvas");
    }
    check(!scene_encode(encoder,canvas_frontier,nullptr,group) && LV.cursor==LV.ops.size(),
          "dialogue scene was not consumed once");
    if (!side) {
        check(owner.motion && owner.motion->native->actions.size()==1,"dialogue ink lost its ordered replay");
        const auto *ink=std::get_if<OrderedSceneFrame::Canvas>(&owner.motion->native->actions.front());
        check(ink && replay_held_canvas(encoder,replay->color,replay->color_view,*ink),"actual dialogue ink did not replay");
    }
    auto destination=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;destination.buffer=readback;
    destination.layout.bytesPerRow=f.pitch*4;destination.layout.rowsPerImage=f.height;
    at1HalEncoderCopyTextureToBuffer(encoder,&target,&destination,&size);
    destination.layout.offset=bytes;
    at1HalEncoderCopyTextureToBuffer(encoder,&replay_target,&destination,&size);
    const auto commands=at1HalEncoderFinish(encoder,nullptr);
    at1HalSubmit(f.gpu.queue,1,&commands);
    const auto actual=f.gpu.read(readback,bytes*2);

    // Independent rational-area oracle: invert the fitted scene chart at
    // every physical pixel edge, apply the original scissor at sample centers,
    // integrate captured four-density ink and apply signed GS /128 source-over.
    // No production clip/projection helper is
    // used here. A <=2 RGB LSB allowance covers f32 integration at half ties;
    // truly uncovered pixels and CT24 alpha must remain bit-identical.
    const std::int64_t d=canvas.raster_scale,deny=f.height;
    const std::int64_t chart_w=f.wide ? 3LL*f.width : 4;
    const std::int64_t chart_h=f.wide ? 4LL*f.height : 4;
    const auto denx=chart_h*f.width;
    const auto xstep=640*chart_w;
    const auto xoffset=320*(chart_w-chart_h)*f.width;
    const auto area=std::uint64_t(d*d*xstep*448);
    unsigned changed=0,untouched=0,max_error=0,outside=0,actor_pixels=0;
    auto panel=background&0xff000000u;
    for (unsigned shift : {0u,8u,16u}) {
        const int src=(panel_rgb>>shift)&255u, dst=(background>>shift)&255u;
        panel|=unsigned(blend_chrome ? dst+((src-dst)>>1) : src)<<shift;
    }
    for(unsigned y=0;y<f.height;++y)for(unsigned x=0;x<f.width;++x) {
        const auto xlo=std::clamp(d*(x*xstep-xoffset-(canvas.x+dx)*denx),std::int64_t(0),canvas.width*d*denx);
        const auto xhi=std::clamp(d*((x+1)*xstep-xoffset-(canvas.x+dx)*denx),std::int64_t(0),canvas.width*d*denx);
        const auto ylo=std::clamp(d*(std::int64_t(y)*448-canvas.y*deny),std::int64_t(0),canvas.height*d*deny);
        const auto yhi=std::clamp(d*(std::int64_t(y+1)*448-canvas.y*deny),std::int64_t(0),canvas.height*d*deny);
        std::uint64_t alpha=0,rgb[3]{};
        const auto center_x=(2*std::int64_t(x)+1)*xstep-2*xoffset;
        const bool in_scissor=side || (center_x>=0 && center_x<2*640*denx);
        const auto center_y=(2*std::int64_t(y)+1)*448;
        const bool chrome=side && center_x>=2*(panel_left+dx)*denx &&
            center_x<2*(panel_right+dx)*denx &&
            center_y>=2*panel_top*deny && center_y<2*panel_bottom*deny;
        const bool actor_ink=actor && center_x>=2*tip_left*denx && center_x<2*tip_right*denx &&
            center_y>=2*tip_top*deny && center_y<2*tip_bottom*deny;
        const auto near_tip_edge=actor && center_y>=2*tip_top*deny && center_y<2*tip_bottom*deny &&
            std::min(std::abs(center_x-2*tip_left*denx),std::abs(center_x-2*tip_right*denx))<xstep;
        if(in_scissor && xhi>xlo && yhi>ylo) {
            for(auto sy=ylo/deny;sy<(yhi+deny-1)/deny;++sy)for(auto sx=xlo/denx;sx<(xhi+denx-1)/denx;++sx) {
                const auto wx=std::min(xhi,(sx+1)*denx)-std::max(xlo,sx*denx);
                const auto wy=std::min(yhi,(sy+1)*deny)-std::max(ylo,sy*deny);
                const auto pixel=canvas.rgba[sy*canvas.width*d+sx];
                const auto weight=std::uint64_t(pixel>>24)*wx*wy;
                alpha+=weight;
                for(unsigned ch=0;ch<3;++ch)rgb[ch]+=((pixel>>(8*ch))&255u)*weight;
            }
        }
        const auto pixel=y*f.pitch+x;
        const auto compare=[&](unsigned value,unsigned backdrop) {
            check((value>>24)==(backdrop>>24),"dialogue changed CT24 destination alpha");
            if(!alpha) {
                check(value==backdrop,"dialogue escaped captured ink/clipping or wide gutters");
                return;
            }
            const auto a=unsigned((alpha+area/2)/area);
            for(unsigned ch=0;ch<3;++ch) {
                const int src=int((rgb[ch]+alpha/2)/alpha),dst=int((backdrop>>(8*ch))&255u);
                const int expected=dst+((src-dst)*int(a)>>7);
                const auto error=unsigned(std::abs(int((value>>(8*ch))&255u)-expected));
                max_error=std::max(max_error,error);
                if(error>2) {
                    std::cerr<<"dialogue mismatch canvas="<<index<<" at="<<x<<','<<y<<" channel="<<ch
                             <<" expected="<<expected<<" actual="<<((value>>(8*ch))&255u)<<'\n';
                    throw std::runtime_error("captured dialogue mapping/blend mismatch");
                }
            }
        };
        if (side && !alpha && std::min(std::abs(center_x-2*(panel_left+dx)*denx),
                                        std::abs(center_x-2*(panel_right+dx)*denx))<xstep &&
            center_y>=2*panel_top*deny && center_y<2*panel_bottom*deny) continue; // raster tie
        if (near_tip_edge) continue;
        compare(actual[pixel],chrome ? panel : actor_ink ? (background&0xff000000u)|tip_rgb : background);
        actor_pixels+=actor_ink;
        if (!side) compare(actual[bytes/4+pixel],replay_background);
        outside+=alpha && ((side<0 && center_x<0) || (side>0 && center_x>=2*640*denx));
        untouched+=!alpha;
        changed+=actual[pixel]!=background;
    }
    check(changed && untouched && (!side || outside) && !f.gpu.errors,"dialogue pixels missing or WGPU validation failed");
    check(!actor || actor_pixels,"stationary tip owner lost RGBA coverage");
    std::cout<<(actor?"PASS actor side balloon canvas=":side?"PASS side balloon canvas=":"PASS editable dialogue canvas=")<<index<<" retained="<<use_retained_target
             <<" source="<<canvas.x<<','<<canvas.y<<' '
             <<canvas.width<<'x'<<canvas.height<<" physical="<<f.width<<'x'<<f.height<<" wide="<<f.wide
             <<" checked="<<f.width*f.height<<" changed="<<changed<<" untouched="<<untouched
             <<" shift="<<dx<<" ink_outside_4_3="<<outside<<" fixed_actor_pixels="<<actor_pixels
             <<" high_lane_freeze="<<freeze_chrome<<" max_rgb_lsb="<<max_error<<'\n';
    scene_submitted();
    scene_motion_capture(false);
    at1HalCommandBufferRelease(commands);at1HalEncoderRelease(encoder);at1HalBufferRelease(readback);
    at1HalBindGroupRelease(group);at1HalBufferRelease(param);at1HalBufferRelease(data);
    for(const auto buffer:dummy)at1HalBufferRelease(buffer);
}

void dialogue_receipt_banks(Fixture &f) {
    using namespace live;
    scene_reset();
    const auto scale=::at1::camera::x_scale({int(f.width),int(f.height)});
    scene_extent(f.width,f.height,640,448,true,scale);
    const auto paint=[&](unsigned fbp,unsigned source,unsigned serial) {
        SC.gen=make_gen(f.width,f.height,640,448,false);
        check(bool(SC.gen),"dialogue receipt fixture attachment");
        SC.gen->widescreen=true;SC.gen->x_scale=scale;
        SC.fbp=fbp;SC.fbw=10;SC.fpsm=1;SC.valid=true;
        SC.gen->dialogue_paint={source,serial,0xc3fb98,102,scale,SC.gen->id};
        return SC.gen->id;
    };
    const auto bank_a=paint(0,19,101);
    scene_retain_work(true,true);
    const auto bank_b=paint(0x1180,20,102);
    scene_retain_work(true,true);
    const auto scanout=[&](unsigned fbp,unsigned frame,bool non_movie=true) {
        scene_picture({fbp,10,1,0,0,640,448,0,false,false,frame},non_movie);
        return scene_seal_texture();
    };
    const auto a=scanout(0,20);
    check(a && a.generation==bank_a && a.dialogue.shown_at(20) &&
          a.dialogue.source==19 && a.dialogue.serial==101,"first retained bank lost its own paint");
    const auto b=scanout(0x1180,21);
    check(b && b.generation==bank_b && b.dialogue.shown_at(21) &&
          b.dialogue.source==20 && b.dialogue.serial==102,"second retained bank inherited first paint");
    check(!scanout(0,21).dialogue,"stale retained author escaped");
    auto *selected=SC.selection;
    selected->dialogue_paint=b.dialogue;
    check(!scanout(0,20).dialogue,"wrong color generation accepted");
    check(!scanout(0x1180,21).dialogue,"already selected bank minted a second adjacent receipt");
    check(!scanout(0x1180,20,false).dialogue,"movie admitted a dialogue receipt");
    scene_dialogue_retire();
    check(!scanout(0x1180,20).dialogue && a.dialogue.shown_at(20) && b.dialogue.shown_at(21),
          "a lifecycle cut must retire unsealed proof and preserve already leased values");
    scene_reset();
    scene_submitted();
    std::cout<<"PASS retained dialogue paint and scanout identities\n";
}

void dialogue_canvases(Fixture &fixture,const char *path) {
    std::ifstream input(path,std::ios::binary);
    char magic[8]{};unsigned count{};
    input.read(magic,8);input.read(reinterpret_cast<char *>(&count),4);
    check(std::string_view(magic,8)==std::string_view("AT1DIA1\0",8) && count==3,"missing real dialogue captures");
    for(unsigned i=0;i<count;++i) {
        unsigned header[5]{};input.read(reinterpret_cast<char *>(header),sizeof header);
        check(header[0]<640 && header[1]<448 && header[2] && header[2]<=640 &&
              header[3] && header[3]<=448 && header[4]==4,"invalid dialogue capture bounds");
        at1::native_ui::Canvas canvas{int(header[0]),int(header[1]),header[2],header[3],{},header[4]};
        canvas.rgba.resize(std::size_t(canvas.width)*canvas.height*16);
        input.read(reinterpret_cast<char *>(canvas.rgba.data()),canvas.rgba.size()*4);
        check(bool(input) && at1::native_ui::valid(canvas),"incomplete dense dialogue capture");
        dialogue_canvas(fixture,canvas,i,false);
        dialogue_canvas(fixture,canvas,i,true);
        if (fixture.wide && i==0) for (int side : {-1,1}) {
            auto placed=canvas;
            placed.x=side<0 ? 24 : 616-int(canvas.width);
            dialogue_canvas(fixture,placed,i,false,side);
            placed.y=32;
            dialogue_canvas(fixture,placed,i,false,side,true);
        }
    }
    check(input.peek()==std::ifstream::traits_type::eof(),"trailing dialogue capture data");
    if (fixture.wide) dialogue_receipt_banks(fixture);
}
