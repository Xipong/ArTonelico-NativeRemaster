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
    constexpr unsigned background=0x5d9f4c1e,replay_background=0xa8327fbc;
    std::vector<unsigned> initial(f.width*f.height,background);
    auto target=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;target.texture=SC.gen->color;
    auto replay_target=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    auto replay=make_gen(f.width,f.height,640,448,false);
    check(bool(replay),"dialogue replay attachment");
    replay_target.texture=replay->color;
    auto rows=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;rows.bytesPerRow=f.width*4;rows.rowsPerImage=f.height;
    const WGPUExtent3D size{f.width,f.height,1};
    wgpuQueueWriteTexture(f.gpu.queue,&target,initial.data(),initial.size()*4,&rows,&size);
    std::fill(initial.begin(),initial.end(),replay_background);
    wgpuQueueWriteTexture(f.gpu.queue,&replay_target,initial.data(),initial.size()*4,&rows,&size);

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
        const SceneBatch geometry{rect.data(),1,setup.data(),1,0,10,1,0,0,false,false,
            panel_left,panel_top,panel_right-1,panel_bottom-1,nullptr,0,7};
        scene_batch(geometry,false,~0u,{});
        check(LV.ops.size()==(blend_chrome ? 2u:1u) && LV.ops.back().kind==LOp::Draw &&
              (!blend_chrome || LV.ops.front().kind==LOp::Copy),
              "ordinary chrome and its source-over copy did not enter the ordered tape");
        if (actor) {
            rect[4]=std::bit_cast<unsigned>(float(tip_left));rect[5]=std::bit_cast<unsigned>(float(tip_top));
            rect[6]=std::bit_cast<unsigned>(float(tip_right-tip_left));rect[7]=std::bit_cast<unsigned>(float(tip_bottom-tip_top));
            rect[13]=0x80000000u|tip_rgb;
            setup[0]=2048u;setup[7]=0;
            SceneBatch tip{rect.data(),1,setup.data(),1,0,10,1,0,0,false,false,
                tip_left,tip_top,tip_right-1,tip_bottom-1,nullptr,0,7};
            tip.actor_tip_ordinal=0;tip.actor_tip_source=ticket.source;
            tip.actor_tip_serial=ticket.serial;tip.actor_tip_slot=ticket.slot;
            scene_batch(tip,false,~0u,{});
            check(scene_dialogue.actor_tips==1,"authenticated actor primitive reached native scene");
        }
        chrome_ops=unsigned(LV.ops.size());
    }
    const auto clip=scene_canvas(admitted,canvas,0);
    check(clip.width && clip.height && LV.ops.size()==chrome_ops+1 && LV.ops.back().after==1 &&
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
        scene_dialogue=proven;
        const auto moved=scene_dialogue_end(ticket,{&parameters,1});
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
    }
    const auto param=f.gpu.buffer(256,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst,parameters.data());
    const auto data=f.gpu.buffer(canvas.rgba.size()*4,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst,canvas.rgba.data());
    const WGPUBuffer dummy[]{f.gpu.buffer(256,WGPUBufferUsage_Storage),f.gpu.buffer(256,WGPUBufferUsage_Storage),
                             f.gpu.buffer(256,WGPUBufferUsage_Storage)};
    const WGPUBuffer buffers[]{f.vram,f.tables,param,data,f.clut,dummy[0],dummy[1],dummy[2]};
    WGPUBindGroupEntry entries[8];
    for(unsigned i=0;i<8;++i) {
        entries[i]=WGPU_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;entries[i].buffer=buffers[i];
        entries[i].size=i==2?256:WGPU_WHOLE_SIZE;
    }
    auto bd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;bd.layout=f.layout;bd.entryCount=8;bd.entries=entries;
    const auto group=wgpuDeviceCreateBindGroup(f.gpu.device,&bd);
    const auto bytes=std::size_t(f.pitch)*f.height*4;
    const auto readback=f.gpu.buffer(bytes*2,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    if (side) scene_prepare(data);
    const auto encoder=wgpuDeviceCreateCommandEncoder(f.gpu.device,nullptr);
    check(!scene_encode(encoder,0,nullptr,group) && LV.cursor==0,"dialogue scene ran before source boundary");
    check(!scene_encode(encoder,1,nullptr,group) && LV.cursor==LV.ops.size(),"dialogue scene was not consumed once");
    if (!side) {
        check(owner.motion && owner.motion->native->actions.size()==1,"dialogue ink lost its ordered replay");
        const auto *ink=std::get_if<OrderedSceneFrame::Canvas>(&owner.motion->native->actions.front());
        check(ink && replay_held_canvas(encoder,replay->color,replay->color_view,*ink),"actual dialogue ink did not replay");
    }
    auto destination=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;destination.buffer=readback;
    destination.layout.bytesPerRow=f.pitch*4;destination.layout.rowsPerImage=f.height;
    wgpuCommandEncoderCopyTextureToBuffer(encoder,&target,&destination,&size);
    destination.layout.offset=bytes;
    wgpuCommandEncoderCopyTextureToBuffer(encoder,&replay_target,&destination,&size);
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(f.gpu.queue,1,&commands);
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
             <<" shift="<<dx<<" ink_outside_4_3="<<outside<<" fixed_actor_pixels="<<actor_pixels<<" max_rgb_lsb="<<max_error<<'\n';
    scene_submitted();
    scene_motion_capture(false);
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);wgpuBufferRelease(readback);
    wgpuBindGroupRelease(group);wgpuBufferRelease(param);wgpuBufferRelease(data);
    for(const auto buffer:dummy)wgpuBufferRelease(buffer);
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
}
