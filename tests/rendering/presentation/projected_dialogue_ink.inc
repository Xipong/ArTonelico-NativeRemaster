// Capture through the real canvas source submission. Compare the baked ink
// after replay into a different target, including transparent edge pixels.
void projected_dialogue_ink() {
    using namespace live;
    namespace ui=at1::native_ui;
    constexpr unsigned w=512,h=192;
    scene_reset(true);
    scene_extent(w,h,w,h);
    auto s=gpu::state(0,PSMCT32,w,h);
    s.ctx[0].alpha=0x44;
    initialize_fixture_target(s);
    gpu::submit();
    post::drain();

    auto glyph=std::make_shared<ui::HighGlyph>();
    glyph->fill(255);
    auto geometry=std::make_shared<ui::InkGeometry>();
    geometry->mode=ui::OutlineMode::area;
    for (unsigned row=0;row<5;++row) for (unsigned col=0;col<20;++col)
        geometry->glyphs.push_back({glyph,int(col*16*1536),int(row*16*1536),192,192,0,0,96,96,0x80804020});
    geometry->max_label_alpha4=15;
    ui::Canvas canvas{10,8,320,80,{},4};
    canvas.ink=geometry;
    canvas.visual_owner={ui::VisualProducer::dialogue,71,1};
    const auto frame=[&] {
        LOp start{};start.picture_layout=authored_scene::layout.load();
        motion_begin_native(*SC.gen,start);
        const char *reason=nullptr;
        if (!draw_native_ui(gpu::canvas_target(s.ctx[0]),canvas,&reason))
            throw std::runtime_error(reason ? reason : "projected canvas admission");
        gpu::submit();post::drain();
        need(at1VkDevicePoll(g_device,true,nullptr),"complete projected canvas source");
        auto &actions=SC.gen->motion->native->actions;
        need(actions.size()==1 && std::holds_alternative<OwnedScene::Canvas>(actions[0]),"projected ink action");
        return std::get<OwnedScene::Canvas>(actions[0]);
    };
    const auto check=[&](const OwnedScene::Canvas &held,unsigned expected_ink) {
        const auto target=make_gen(w,h,w,h);
        auto enc=at1VkBeginEncoding(g_device);
        auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view=target->color;color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;
        color.clearValue={0.,0.,0.,1.};
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachments=&color;desc.colorAttachmentCount=1;
        at1VkRenderPassEnd(at1VkEncoderBeginRenderPass(enc,&desc));
        need(replay_held_canvas(enc,target->color,held),"replay projected ink");
        auto out=gpu::make_buffer(w*h*4,At1VkBufferUsage_CopyDst|At1VkBufferUsage_CopySrc);
        auto src=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=target->color;
        auto dst=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer=out;dst.layout={0,w*4,h};
        const At1VkExtent3D extent{w,h,1};
        at1VkEncoderCopyTextureToBuffer(enc,&src,&dst,&extent);
        const auto command=at1VkEncoderFinish(enc);
        need(command && at1VkSubmit(g_device,1,&command),"submit projected ink readback");
        at1VkCommandBufferRelease(command);at1VkEncoderRelease(enc);
        std::vector<unsigned> pixels(w*h);
        need(read_replay_buffer(out,w*h*4,pixels.data()),"read projected ink");
        at1VkBufferRelease(out);
        for (unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
            const bool covered=x>=unsigned(canvas.x) && y>=unsigned(canvas.y) &&
                x<unsigned(canvas.x)+320 && y<unsigned(canvas.y)+80 &&
                (x-canvas.x)%16<12 && (y-canvas.y)%16<12;
            const unsigned expected=covered ? expected_ink : 0xff000000u;
            if (pixels[y*w+x]!=expected) {
                std::fprintf(stderr,"projected ink at (%u,%u) got %08x, expected %08x\n",
                             x,y,pixels[y*w+x],expected);
                throw std::runtime_error("projected ink pixels");
            }
        }
    };
    auto original=frame();
    check(original,0x80804020u);
    const auto begin=std::chrono::steady_clock::now();
    constexpr unsigned repeats=32;
    for(unsigned i=0;i<repeats;++i)frame();
    const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
    check(frame(),0x80804020u);
    canvas.x+=7;
    check(frame(),0x80804020u);
    auto label=std::make_shared<ui::InkGeometry>(*geometry);
    label->mode=ui::OutlineMode::label;
    canvas.ink=label;
    canvas.ink_rgb=0x804020u;
    check(frame(),0x80804020u);
    canvas.ink_opacity=64;
    check(frame(),0x40402010u);
    canvas.ink_opacity=128;
    auto different=std::make_shared<ui::InkGeometry>(*geometry);
    for(auto &g:different->glyphs)g.rgba=0x80806040u;
    canvas.ink=different;
    check(frame(),0x80806040u);
    canvas.x-=7;
    check(original,0x80804020u);
    // Each replacement owns new outlines and changes the displayed color.
    constexpr unsigned changes=16;
    const auto transition_begin=std::chrono::steady_clock::now();
    for (unsigned i=0;i<changes;++i) {
        auto next=std::make_shared<ui::InkGeometry>(*geometry);
        for (auto &g:next->glyphs) g.rgba+=i;
        canvas.ink=std::move(next);
        frame();
    }
    const auto transitions=std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now()-transition_begin).count();
    check(frame(),0x80804020u+changes-1);
    std::printf("PROJECTED_INK held_frames=%u completed_ms=%.6f changed_frames=%u completed_ms=%.6f\n",
                repeats,ms,changes,transitions);
}
