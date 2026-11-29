// The late T4HL tail and both text canvases move with their native portrait.
void qhd_portrait_dialogue_pixels() {
    using namespace live;
    namespace hud=at1::hud_packets;
    constexpr unsigned tex_bp=0x2000,tex_rgba=0x40d05010u, base_rgb=0x003c2814u, mix_rgb=0x00863c12u;
    const auto make_sprite=[](unsigned *r,float x,float y,float w,float h,unsigned rgba) {
        r[1]=1; r[4]=std::bit_cast<unsigned>(x);r[5]=std::bit_cast<unsigned>(y);
        r[6]=std::bit_cast<unsigned>(w);r[7]=std::bit_cast<unsigned>(h);
        r[11]=255u<<8;r[13]=rgba;
        r[15]=std::bit_cast<unsigned>(8.0f);r[16]=r[15];
        r[18]=std::bit_cast<unsigned>(88.0f);r[19]=r[18];
        r[20]=std::bit_cast<unsigned>(1.0f);
    };
    std::array<unsigned,8192/4> texels;
    texels.fill(tex_rgba);
    wgpuQueueWriteBuffer(g_queue,g_vram,256u*tex_bp,texels.data(),sizeof texels);
    // Plate selector 43 shares the native packed color target. Sample two
    // distinct CLUT entries to prove the original direction of the UVs.
    constexpr unsigned tail_bp=1024, tail_bw=4;
    constexpr unsigned tail_l=0x0020e9c7u, tail_r=0x00d124ddu;
    std::vector<unsigned> atlas(256*256);
    for (unsigned v=0;v<256;++v)for (unsigned u=0;u<256;++u) {
        const auto byte=ps2::gs::address32(tail_bp,tail_bw,u,v)-256u*tail_bp;
        atlas[byte/4]=((u<94 ? 3u : 4u)<<24)|0x00edede0u;
    }
    const unsigned entries[]{0x80000000u|tail_l,0x80000000u|tail_r};
    wgpuQueueWriteBuffer(g_queue,g_vram,256u*tail_bp,atlas.data(),atlas.size()*4);
    wgpuQueueWriteBuffer(g_queue,g_clut,(g_clut_slot*kClutEntries+3)*4,entries,sizeof entries);
    hw::source_memory_written();
    const auto scale = at1::camera::x_scale({16, 9});
    constexpr unsigned width = 3200, height = 1800;
    constexpr unsigned pitch = (width * 4u + 255u) & ~255u;
    std::uint64_t invocation = 0;
    for (const auto family : {hud::Family::portrait_left, hud::Family::portrait_right}) {
        scene_reset();
        scene_extent(width,height,640,448,true,scale);
        const at1::ui_coordinates::DisplayMetrics display{int(width),int(height),int(width),int(height),++invocation};
        at1::window_ui::publish_display(display);
        hud::enabled.store(true,std::memory_order_release);
        State s{};
        s.prim=6;s.colclamp=1;
        auto &c=s.ctx[0];
        c.frame=0x10a0000;c.scissor=639ull<<16 | 447ull<<48;
        c.zbuf=0x10a000118ull;
        std::array<unsigned,80> setup{};
        make_setup(s,6,setup.data());
        c.tex0=tex_bp | 1ull<<14 | 4ull<<26 | 4ull<<30 | 1ull<<34;
        c.alpha=0x8000000044ull;
        c.test=0x30000u;
        make_setup(s,0x156u,setup.data()+40);
        const auto material=classify(setup.data()+40,true);
        need(material.native_compose && !material.ztest && !material.zwrite,"retail ABE test material");
        std::array<unsigned,3*kPrimWords> prim{};
        make_sprite(prim.data(),0,0,640,448,base_rgb);
        const bool left=family==hud::Family::portrait_left;
        // The head and stone overlap horizontally but never in Y.
        make_sprite(prim.data()+kPrimWords,left?24.f:552.f,96,64,176,0x80808080u);
        make_sprite(prim.data()+2*kPrimWords,left?0.f:544.f,320,96,128,0x80808080u);
        prim[kPrimWords]=prim[2*kPrimWords]=1;
        std::array<ScenePortrait,2> parts{};
        for (unsigned j=0;j<parts.size();++j) {
            hud::Vertex v{};
            v.offset=48;v.owner=1;v.family=family;v.reserved=4;
            v.frame=invocation;v.epoch=hud::epoch.load();v.display=display;
            v.portrait={invocation,static_cast<std::uint16_t>(j),1};
            parts[j]={j+1,v};
        }
        SceneBatch b{};
        b.prims=prim.data();b.prim_count=3;b.setups=setup.data();b.setup_count=2;
        b.fbw=10;b.fpsm=1;b.zbp=0x118u*32;b.zpsm=0x3a;b.maxx=639;b.maxy=447;
        b.portraits=parts;b.portrait_ordinals_valid=true;
        scene_position(0);
        scene_batch(b,false);
        need(LV.vertices.size()==18,"three primitive geometry");
        std::array<float,2> old{LV.vertices[6].x,LV.vertices[12].x};
        unsigned copies = 0;
        for (const auto &op : LV.ops) {
            if (op.kind != LOp::Copy) continue;
            need(op.copy_color && !op.copy_exact_depth, "owned portrait snapshot planes");
            ++copies;
        }
        need(copies == 2, "two ordered portrait destination snapshots");
        constexpr int body_x = 244, body_y = 272;
        const int tail_x = left ? body_x - 43 : body_x + 120;
        const int shift = left ? -107 : 107;
        constexpr unsigned body_rgb = 0x00306090u, ink_rgb = 0x0044f3d1u, name_rgb = 0x008eeec5u;
        at1::dialogue_scene::Ticket ticket{
            invocation,7,0xc3fb98,scale,{{std::min(body_x-32,tail_x),body_y-24,std::max(body_x+120,tail_x+43),body_y+63},body_x+shift,body_x},
            false,0,0,{invocation,invocation,hud::epoch.load(),left?1u:2u}};
        need(scene_dialogue_begin(ticket),"portrait link begins a native original-chart dialogue");
        auto chrome=b;
        std::array<unsigned,2*kPrimWords> r{};
        make_sprite(r.data(),float(body_x),float(body_y),120,30,0x80000000u|body_rgb);
        make_sprite(r.data()+kPrimWords,float(body_x-32),float(body_y-24),32,24,0x80000000u|body_rgb);
        chrome.prims=r.data();chrome.prim_count=2;chrome.setup_count=1;chrome.portraits={};
        scene_batch(chrome,false);
        dispatch_linear(kSceneDraw,1,0); // position of the ordinary native chrome
        State text=s;
        text.prmodecont=1;
        text.ctx[0].xyoffset=std::uint64_t(1728*16)|(std::uint64_t(1824*16)<<32);
        using Canvas=at1::native_ui::Canvas;
        const auto ink_canvas=[&](int x,int y,unsigned rgba,at1::native_ui::InkMode mode,unsigned coverage) {
            auto ink=std::make_shared<at1::native_ui::Ink>();
            ink->width=8;ink->height=8;ink->mode=mode;
            ink->samples.assign(8*8*16,coverage);
            Canvas value{x,y,8,8,{},4};value.ink_layers.push_back({ink,x,y,rgba});return value;
        };
        using InkMode=at1::native_ui::InkMode;
        auto glyph=std::make_shared<at1::native_ui::HighGlyph>();glyph->fill(255);
        const auto text_canvas=[&](int y,unsigned rgb,bool outline) {
            Canvas result{body_x+16,y,8,8,{},4};
            auto ink=std::make_shared<at1::native_ui::InkGeometry>();
            ink->mode=outline?at1::native_ui::OutlineMode::speaker:at1::native_ui::OutlineMode::area;
            const int origin=outline?1536:0,cell=outline?96:128;
            ink->glyphs.push_back({glyph,origin,origin,cell,cell,0,0,96,96,0x80000000u|rgb});
            ink->max_label_alpha4=15;result.ink_rgb=rgb;result.ink=std::move(ink);return result;
        };
        Canvas name=text_canvas(body_y-20,name_rgb,true);
        Canvas text_body=text_canvas(body_y+6,ink_rgb,false);
        const auto emphasis=ink_canvas(body_x+64,body_y+6,0x40000000u|name_rgb,InkMode::outlined_label,(68u<<8)|43u);
        const char *reason=nullptr;
        if (!draw_native_ui(text,name,&reason))
            throw std::runtime_error(std::string("ordinary native ink: ")+(reason?reason:"unknown"));

        const auto &old_ink=LV.ops.back();
        const auto moved_ink=scene_canvas_x(name.x+shift,name.width,width,scale);
        need(name.x==260 && old_ink.rect[2]==30 && moved_ink && moved_ink->width==31 &&
             wgpuTextureGetWidth(old_ink.canvas_scratch)>=31,
             "exact fractional QHD move must already have 31 sample storage for a 30 sample tile");
        const auto late=LV.ops.size();
        auto tail=chrome;
        std::array<unsigned,kPrimWords> quad{};
        make_sprite(quad.data(),float(tail_x),float(body_y+24),43,39,0x80fafafau);
        // Exact ATL UV arrangement of type0 list 5 and type3 list 6.
        quad[15]=std::bit_cast<unsigned>((left?73.f:115.f)*16.f+8.f);
        quad[18]=std::bit_cast<unsigned>((left?115.f:73.f)*16.f+8.f);
        quad[16]=std::bit_cast<unsigned>(189.f*16.f+8.f);
        quad[19]=std::bit_cast<unsigned>(227.f*16.f+8.f);
        std::array<unsigned,kSetupWords> tail_setup{};
        auto pal=s;
        pal.ctx[0].tex0=tail_bp | (std::uint64_t(tail_bw)<<14) | 0x24ull<<20 |
            8ull<<26 | 8ull<<30 | 1ull<<34 | 1ull<<35;
        make_setup(pal,0x156,tail_setup.data());
        tail.prims=quad.data();tail.prim_count=1;tail.setups=tail_setup.data();
        tail.frozen_snapshot=true;
        need((scene_pages(tail_bp,tail_bw,0x24u,{73,189,115,227})&SC.color_pages).any(),
             "the exact sampled atlas region must alias the native color bank");
        scene_position(g_commands.size());
        scene_batch(tail,false);
        need(LV.ops.size()==late+3 && LV.ops[late].kind==LOp::TextureFreeze &&
             LV.ops[late+1].kind==LOp::Copy && LV.ops[late+2].kind==LOp::Draw,
             "ordered late freeze, destination snapshot and texture reader");
        dispatch_linear(kSceneDraw,1,0); // position of the ordinary native tail draw
        if (!draw_native_ui(text,text_body,&reason))
            throw std::runtime_error(std::string("ordinary native body: ")+(reason?reason:"unknown"));
        const auto key=std::uint64_t(reinterpret_cast<std::uintptr_t>(glyph.get()))^0xC19A54FBD56239C1ull;
        const auto [cached_first,cached_last]=g_cache_index.equal_range(key);
        unsigned resident_count=0;
        for(auto it=cached_first;it!=cached_last;++it)resident_count+=it->second->ink_owner.lock()==glyph;
        need(resident_count==1 && g_param_records.back()[13]==9,"speaker and body must share one resident outline");
        if (!draw_native_ui(text,emphasis,&reason))
            throw std::runtime_error(std::string("third native ink member: ")+(reason?reason:"unknown"));
        const auto proven=scene_dialogue;
        const auto saved_params=g_param_records;
        const auto saved_vertices=LV.vertices;
        const auto tail_run=LV.ops[late+2].run_first;
        const auto tail_vertex=LV.runs[tail_run].first_vertex;
        auto *words=LV.setups.data()+std::size_t(LV.vertices[tail_vertex].si&0x3fffffffu)*kHwSetup;
        need(!proven.actor_tips && source_needs_decode(words,false) && words[14]==0x24u && !(words[41]&128u),
             "original untagged mirrored high-lane portrait material");
        const auto refusal=[&](const char *reason,const auto &which) {
            scene_dialogue=proven;scene_dialogue.ticket=which;
            need(!dialogue_scope(at1::dialogue_scene::Edge::finish,which) &&
                 g_param_records==saved_params && std::equal(LV.vertices.begin(),LV.vertices.end(),
                     saved_vertices.begin(),[](const auto &a,const auto &b){return a.x==b.x;}),reason);
        };
        auto wrong=ticket;
        ++wrong.portrait.invocation;
        refusal("wrong invocation cannot edit the checked dialogue or its art",wrong);
        wrong=ticket;
        wrong.actor_tip=true;
        refusal("missing independent actor provenance must not get portrait permission",wrong);
        words[14]=0;
        refusal("late RGB texture can still depend on moved writes",ticket);
        words[14]=0x24u;
        words[41]|=128u;
        refusal("direct palette may still depend on moved writes",ticket);
        words[41]&=~128u;
        ++LV.ops[late].memory_layout.width;
        refusal("foreign target geometry must not bypass the alias proof",ticket);
        --LV.ops[late].memory_layout.width;
        auto unrelated=make_gen(64,32,64,32,false);
        need(bool(unrelated),"unrelated native generation");
        auto *target_generation=LV.ops[late].g;
        LV.ops[late].g=unrelated.get();
        refusal("another generation must not alter the dialogue or art",ticket);
        LV.ops[late].g=target_generation;
        --LV.ops[late+3].after;
        refusal("unknown reader must not join freeze frontier",ticket);
        ++LV.ops[late+3].after;
        auto &first_command=g_commands.front();
        first_command.pipeline=kLoadClut;
        refusal("source palette/packed command must split the native extent",ticket);
        first_command.pipeline=kSceneDraw;
        const auto old_s=LV.vertices[tail_vertex].s;
        const auto old_t=LV.vertices[tail_vertex].t;
        const auto saved_setup=LV.setups;
        scene_dialogue=proven;
        need(dialogue_scope(at1::dialogue_scene::Edge::finish,ticket) &&
             SC.gen->dialogue_paint.dx==shift && SC.gen->dialogue_paint.generation==SC.gen->id,
             "same-source portrait paint authorizes whole dialogue with a late frozen tail");
        need(LV.ops[late].kind==LOp::TextureFreeze && LV.setups==saved_setup &&
             LV.vertices[tail_vertex].s==old_s && LV.vertices[tail_vertex].t==old_t,
             "keep the freeze, sampled lanes and original mirrored UVs byte-identical");
        const auto selected=scene_picture({0,10,1,0,0,640,448,0,false,false,invocation},true,true);
        need(selected.width==width,"selected portrait source");
        const auto buffer=ps2::gs::gpu::make_buffer(std::uint64_t(pitch)*height,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
        scene_seal(buffer,pitch);
        const float inset = static_cast<float>(at1::camera::project_x(0, 640, scale));
        const float dx = left ? -inset : inset;
        for (unsigned j = 0; j < old.size(); ++j) {
            need(LV.vertices[6 * (j + 1)].x == old[j] + dx, "both portrait and stone move together");
        }
        const auto painted = scene_dialogue_selected();
        need(painted.shown_at(invocation) && painted.dx == shift, "exact source bank receipt");
        ps2::gs::gpu::submit();

        std::vector<unsigned> pixels(pitch * height / 4);
        need(read_replay_buffer(buffer, pitch * height, pixels.data()), "portrait color readback");
        wgpuBufferRelease(buffer);
        const auto rgb = [&](unsigned x, unsigned y) { return pixels[(pitch / 4) * y + x] & 0xffffffu; };
        const unsigned edge = left ? 3u : width - 4u;
        const unsigned portrait_y = 390 * height / 448;
        need(rgb(edge, portrait_y) == mix_rgb && rgb(width / 2, portrait_y) == base_rgb,
             "portrait source-over pixels at the edge and center");

        const auto at = [&](int x, int y) {
            return rgb(unsigned(at1::camera::project_x(x + shift, 640, scale) * width / 640),
                       unsigned(y * height / 448));
        };
        const auto tail_a = at(tail_x + 8, body_y + 40);
        const auto tail_b = at(tail_x + 34, body_y + 40);
        const auto ink_over=[&](const Canvas &canvas,unsigned background) {
            return at1::native_ui::blend(at1::native_ui::ink_pixel(canvas,16,16),background)&0xffffffu;
        };
        need(at(body_x + 20, body_y + 9) == ink_rgb &&
             at(body_x + 20, body_y - 17) == name_rgb &&
             at(body_x + 68, body_y + 9) == ink_over(emphasis,body_rgb) &&
             at(body_x - 16, body_y - 18) == body_rgb && at(body_x + 90, body_y + 20) == body_rgb &&
             tail_a == (left ? tail_l : tail_r) && tail_b == (left ? tail_r : tail_l),
             "native body, speaker ink, chrome and original directional late tail follow portrait");
        std::printf("PASS QHD portrait dialogue side=%u source_shift=%d\n", left ? 1u : 2u, shift);
    }
}

// The source actions belong to the selected native color, including an
// untouched color whose source publication has already left the short ring.
void retained_pointer_geometry_pixels() {
    using namespace live;
    namespace pg=at1::presented_geometry;
    namespace hud=at1::hud_packets;
    constexpr unsigned width=960,height=540,fill=0x00865432u;
    constexpr std::uint64_t frame=501;
    const auto scale=at1::camera::x_scale({16,9});
    scene_reset();scene_extent(width,height,640,448,true,scale);
    at1::window_ui::publish_display({int(width),int(height),int(width),int(height),81});
    const auto epoch=hud::epoch.load(std::memory_order_acquire);
    hud::enabled.store(true,std::memory_order_release);
    State s{};s.prim=6;s.colclamp=1;
    s.ctx[0].frame=0x10a0000;s.ctx[0].scissor=639ull<<16|447ull<<48;
    s.ctx[0].zbuf=0x10a000118ull;
    std::array<unsigned,kSetupWords> setup{};
    make_setup(s,6,setup.data());
    const auto sprite=[](unsigned *r,float x,float y,float w,float h,unsigned color) {
        r[1]=1;r[4]=std::bit_cast<unsigned>(x);r[5]=std::bit_cast<unsigned>(y);
        r[6]=std::bit_cast<unsigned>(w);r[7]=std::bit_cast<unsigned>(h);
        r[11]=255u<<8;r[13]=0x80000000u|color;
    };
    std::array<unsigned,2*kPrimWords> prim{};
    sprite(prim.data(),0,0,640,448,0x00112233u);
    sprite(prim.data()+kPrimWords,160,112,80,48,fill);
    SceneBatch batch{};
    batch.prims=prim.data();batch.prim_count=2;batch.setups=setup.data();batch.setup_count=1;
    batch.fbw=10;batch.fpsm=1;batch.zbp=0x118u*32;batch.zpsm=0x3a;batch.maxx=639;batch.maxy=447;
    const auto select=[&](std::uint64_t source) {
        need(scene_picture({0,10,1,0,0,640,448,0,false,false,source},true,true).width==width,
             "pointer source selects a native color");
        auto sealed=scene_seal_texture(nullptr,nullptr);
        need(bool(sealed),"pointer source has an immutable texture lease");
        ps2::gs::gpu::submit();
        return sealed;
    };
    const auto draw=[&](std::uint64_t source,unsigned declared_parts=1) {
        pg::begin({source,7,81,0,3},epoch);
        const auto ticket=pg::active;
        need(pg::issue()==0,"first exact pointer part");
        for(unsigned i=1;i<declared_parts;++i) need(pg::issue()==i,"declared pointer part");
        pg::Source proof{};proof.ticket=ticket;proof.actions_revision=source;
        proof.actions=std::make_shared<const unsigned>(unsigned(source));
        pg::add(proof,{160,112,240,160});
        need(pg::publish(std::move(proof)),"publish immutable source actions");
        hud::Vertex vertex{};
        vertex.family=hud::Family::pointer_group;vertex.frame=source;vertex.epoch=epoch;
        vertex.scene_invocation=ticket.identity.serial;
        vertex.original=vertex.actual=std::uint64_t((1728+160)*16)|std::uint64_t((1824+112)*16)<<16;
        const ScenePortrait part{1,vertex};
        batch.frame=source;batch.input_source=source;batch.pointer_parts=std::span(&part,1);
        scene_position(static_cast<unsigned>(g_commands.size()));scene_batch(batch,false);
        dispatch_linear(kSceneDraw,1,0);
        batch.pointer_parts={};
        return select(source);
    };
    const auto pixel=[&](const SceneTexture &sealed) {
        const auto x=unsigned(at1::camera::project_x(200,640,scale)*width/640);
        const auto y=136u*height/448;
        const auto read=ps2::gs::gpu::make_buffer(256,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=sealed.color;from.origin={x,y,0};
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=read;to.layout.bytesPerRow=256;to.layout.rowsPerImage=1;
        const WGPUExtent3D extent{1,1,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuCommandEncoderRelease(encoder);wgpuQueueSubmit(g_queue,1,&commands);wgpuCommandBufferRelease(commands);
        std::array<unsigned,64> words{};
        need(read_replay_buffer(read,sizeof words,words.data()),"read selected pointer color");
        wgpuBufferRelease(read);return words[0]&0xffffffu;
    };
    const auto first=draw(frame);
    need(first.geometry && first.geometry->identity.source==frame && first.geometry->image==first.generation &&
         first.geometry->count==1 && pixel(first)==fill,"actual accepted sprite owns its visible action map");
    const auto original=first.geometry;
    const auto center_x=at1::camera::project_x(200,640,scale)*65536./640;
    need(original->bounds[0].contains(center_x,136.*65536./448),"receipt projects the rendered source chart");
    for(unsigned tick=1;tick<=6;++tick) {
        // New EE data cannot replace the geometry of an untouched older image.
        pg::begin({frame+tick,7,81,0,3},epoch);need(pg::issue()==0,"later source part");
        pg::Source newer{};newer.ticket=pg::active;newer.actions_revision=frame+tick;
        newer.actions=std::make_shared<const unsigned>(999);pg::add(newer,{400,200,480,248});
        need(pg::publish(std::move(newer)),"later independent source publication");
        const auto held=select(frame+tick);
        need(held.geometry==original && held.generation==first.generation && pixel(held)==fill,
             "held color retains exact geometry across more than two source boundaries");
    }
    need(!pg::find(frame),"held test must outlive its source ring entry");

    // A depth-only preserving fork keeps the unchanged color's immutable proof.
    auto z=s;z.ctx[0].frame|=0xffffffffull<<32;z.ctx[0].zbuf=0xa000118u;z.ctx[0].test=0x30000u;
    std::array<unsigned,kSetupWords> depth_setup{};make_setup(z,6,depth_setup.data());
    auto depth=batch;depth.setups=depth_setup.data();depth.frame=frame+7;depth.input_source=frame+7;
    scene_position(static_cast<unsigned>(g_commands.size()));scene_batch(depth,false);dispatch_linear(kSceneDraw,1,0);
    const auto depth_only=select(frame+7);
    need(depth_only.generation!=first.generation && depth_only.geometry &&
         depth_only.geometry->identity==original->identity && depth_only.geometry->image==depth_only.generation &&
         depth_only.geometry->actions==original->actions && pixel(depth_only)==fill,
         "depth-only fork retains the exact input of copied color after source eviction");

    const auto missing=draw(frame+8,2);
    need(!missing.geometry,"an omitted original sprite cannot inherit a complete action map");
    const auto fresh=draw(frame+9);
    need(bool(fresh.geometry),"fresh complete source restores pointer geometry");
    const auto at=ps2::gs::address32(0,10,200,136);
    const unsigned replacement=0x0088bb22u;
    wgpuQueueWriteBuffer(g_queue,g_vram,at,&replacement,sizeof replacement);
    scene_position(static_cast<unsigned>(g_commands.size()));scene_writer(at,at+4,1,nullptr);
    const auto imported=select(frame+10);
    need(!imported.geometry && pixel(fresh)==fill,"unproved color import revokes only the new image receipt");
    pg::cancel();
    std::puts("PASS retained pointer geometry: six held sources, source eviction, exact pixels, depth fork and color-write revoke");
}
