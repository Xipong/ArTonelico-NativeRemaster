// A party panel with both hardware and destination-dependent blends and
// replacement ink must follow one dock without blending against its old position.
void battle_party_pixels() {
    namespace hud=at1::hud_source;
    namespace coord=at1::ui_coordinates::source;
    constexpr unsigned logical_w=640,logical_h=448;
    constexpr unsigned background=0x00201808u, panel=0x00406080u;
    constexpr unsigned tint=0x00786450u, bar=0x00102030u, ink=0x0020b0d0u;
    constexpr unsigned burst=0x00b07030u, ally=0x0038a046u, selection=0x008030d0u;
    const auto compose=[](unsigned first,unsigned second,bool halve){
        unsigned rgb=0;
        for(unsigned shift:{0u,8u,16u}) {
            const unsigned a=(first>>shift)&255u,b=(second>>shift)&255u;
            rgb|=(halve ? (a+b)/2 : std::min(a+b,255u))<<shift;
        }
        return rgb;
    };
    constexpr std::uint64_t scanout_bank=fixture_color+1;
    constexpr unsigned scanout_background=0x00395769u;
    unsigned frame=80;
    for(const auto &[size,aspect,dx,authored_y,alternate,rail_x,rail_dx]:std::array{
            std::tuple{std::array{1280u,720u},at1::camera::AspectRatio{16,9},106,170,false,0,0},
            std::tuple{std::array{1152u,720u},at1::camera::AspectRatio{16,10},64,0,false,0,0},
            std::tuple{std::array{960u,720u},at1::camera::AspectRatio{4,3},0,0,false,0,0},
            std::tuple{std::array{1152u,720u},at1::camera::AspectRatio{16,10},64,0,true,0,0},
            std::tuple{std::array{1280u,720u},at1::camera::AspectRatio{16,9},86,0,false,555,64},
            std::tuple{std::array{1152u,720u},at1::camera::AspectRatio{16,10},50,0,false,613,0},
            std::tuple{std::array{1020u,720u},at1::camera::AspectRatio{17,12},0,-62,false,555,64}}) {
        const auto [width,height]=size;
        const auto scale=at1::camera::x_scale(aspect);
        const bool wide=scale<at1::camera::classic_x_scale;
        constexpr auto x_offset=coord::gs_origin_x*coord::gs_units;
        constexpr auto y_offset=coord::gs_origin_y*coord::gs_units;
        const at1::ui_coordinates::DisplayMetrics display{int(width),int(height),int(width),int(height),++frame};
        at1::window_ui::publish_display(display);
        hud::enabled.store(true,std::memory_order_release);
        scene_reset();
        scene_extent(width,height,logical_w,logical_h,wide,scale);
        auto s=state(0,PSMCT24,logical_w,logical_h);
        s.ctx[0].xyoffset=std::uint64_t(x_offset)|(std::uint64_t(y_offset)<<32);
        const hud::ScenePartyTicket ticket{frame,frame,hud::epoch.load(),display};
        unsigned ordinal=0;
        const auto proof=[&](const Sprite &vertices,hud::Family family) {
            hud::Pair owner;
            for(unsigned i=0;i<vertices.size();++i) {
                const auto &v=vertices[i];
                auto &p=i ? owner.second : owner.first;
                p.owner=1;p.family=family;p.frame=ticket.frame;p.epoch=ticket.epoch;p.display=ticket.display;
                p.scene_invocation=ticket.invocation;p.reserved=ordinal;
                p.original=p.actual=std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);
            }
            return owner;
        };
        const auto source_vertices=[&](const Quad &q,unsigned rgb,unsigned alpha) {
            auto vertices=make_sprite(q,rgb);
            for(auto &v:vertices) {v.x+=x_offset;v.y+=y_offset;v.a=alpha;}
            return vertices;
        };
        const auto rect=[&](const Quad &q,unsigned rgb,unsigned alpha,std::uint64_t blend,bool member,
                            hud::Family family=hud::Family::party_card) {
            auto paint=s;
            if(blend) {paint.prim|=0x40;paint.ctx[0].alpha=blend;}
            auto bounds=q;
            if (member) bounds.y+=authored_y;
            const auto v=source_vertices(bounds,rgb,alpha);
            const auto owner=proof(v,family);
            const hud::Scope scope(member ? &owner : nullptr);
            ++g_setup_generation;
            gpu::draw(paint,v.data(),v.size(),{});
            if(member)++ordinal;
        };
        if (alternate) {
            auto front=s;
            front.ctx[0].native_color=scanout_bank;
            initialize_fixture_target(front);
            const auto v=source_vertices({0,0,640,448},scanout_background,128);
            ++g_setup_generation;
            gpu::draw(front,v.data(),v.size(),{});
            gpu::flush_all();
        }
        initialize_fixture_target(s);
        need(hud::begin_party(ticket),"battle party source registration");
        rect({0,0,640,448},background,128,0,false);
        rect({520,100,17,14},ally,128,0,false);
        rect({470,135,24,12},selection,128,0,false);
        const auto canvas=[&](Quad bounds,unsigned rgb,hud::Family family) {
            bounds.y+=authored_y;
            const auto v=source_vertices(bounds,rgb,128);
            const auto owner=proof(v,family);
            const hud::Scope scope(&owner);
            const auto x=int(bounds.x),y=int(bounds.y);
            const auto w=unsigned(bounds.w),h=unsigned(bounds.h);
            at1::native_ui::Canvas ink_canvas{x,y,w,h,std::vector<unsigned>(w*h,0x80000000u|rgb),1};
            ink_canvas.source_paint=at1::native_ui::SourcePaint{x*16,y*16,(x+int(w))*16,(y+int(h))*16,0,128,true};
            auto paint=s;
            paint.ctx[0].alpha=0x44;
            const char *why=nullptr;
            need(draw_native_ui(ps2::renderer::gpu::canvas_target(paint.ctx[0]),ink_canvas,&why),why ? why : "battle party caption canvas");
            ++ordinal;
        };
        // Burst and the cards share the same authenticated invocation.
        if (rail_x) {
            const auto x=double(rail_x);
            rect({x+7,96,10,37},bar,128,0,true,hud::Family::party_burst_fill);
            rect({x+7,106,10,22},burst,128,0x44,true,hud::Family::party_burst_fill);
            rect({x,90,7,48},tint,128,0,true,hud::Family::party_burst_frame);
            rect({x+17,90,9,48},tint,128,0,true,hud::Family::party_burst_frame);
            canvas({580,78,40,8},burst,hud::Family::party_burst_fill);
        } else {
            rect({580,78,40,8},burst,128,0,true,hud::Family::party_burst_fill);
        }
        rect({510,90,116,40},panel,128,0,true);
        rect({515,116,106,38},tint,64,0x44,true);
        rect({521,133,92,7},bar,128,0x8000000068ull,true);
        canvas({528,97,32,12},ink,hud::Family::party_card);
        gpu::flush_all();
        hud::publish_party(ticket,ordinal);
        scene_finish_hud(hud::seal_roster(frame),wide);
        const auto pitch=(width*4+255u)&~255u;
        const auto presented_pixels=[&](std::uint64_t color) {
            const auto picture=scene_picture({color,logical_w,logical_h,frame},true,true);
            auto owned=scene_seal_texture();
            need(picture.width==width && bool(owned),"battle party picture was not sealed");
            gpu::submit();
            gpu::post::drain(); // Order the source encoder before display and readback.
            const auto time=std::int64_t(frame)*visual_state::tick_ns;
            const auto layout=ps2::renderer::authored_scene::layout.load();
            const auto publication=take_visual_scene(frame,layout,time);
            need(bool(publication)==(color==fixture_color),"only the party bank publishes a visual scene");
            const vulkan_test::Readback buffer(g_device,std::uint64_t(pitch)*height);
            const auto encoder=at1VkBeginEncoding(g_device);
            auto source=owned.color;
            std::unique_ptr<live::Gen> output;
            ::at1::vulkan_scene::VisualTarget::Lease target;
            if (publication) {
                // As in the player, visible captions come from published game-time
                // canvas events rendered into an independent display target.
                output=live::make_gen(width,height,logical_w,logical_h);
                need(bool(output),"allocate party display target");
                target=::at1::vulkan_scene::VisualTarget::retain(publication->target->layout(),output->id,
                    output->color,output->depth,0xffffffu,scale);
                need(target && publication->scene->record_at(time,encoder,*target),"render the published party scene");
                source=target->color();
            }
            copy_to_buffer(encoder,source,buffer.get(),{width,height,1},{0,pitch,height});
            const auto producing=submit_replay(encoder,"copy battle party color");
            if (publication) publication->scene->recording_submitted(*target);
            std::vector<unsigned> pixels(pitch/4*height);
            need(buffer.read(std::uint64_t(pitch)*height,pixels.data(),producing),"battle party color readback");
            return pixels;
        };
        if (alternate) {
            const auto unmodified=presented_pixels(scanout_bank);
            for (unsigned y=0;y<height;++y)
                need(std::ranges::all_of(std::span(unmodified).subspan(y*pitch/4,width),[](unsigned rgba) {
                    return (rgba&0xffffffu)==scanout_background;
                }),"party dock changed the bank still being scanned out");
            ++frame; // the bank with the completed authored batch scans out next
        }
        const auto pixels=presented_pixels(fixture_color);
        const auto at=[&](int x,int y) {
            const auto px=unsigned(at1::camera::project_x(x,logical_w,scale)*width/logical_w);
            return pixels[(pitch/4)*(y*height/logical_h)+px]&0xffffffu;
        };
        need(at(570+dx,102+authored_y)==panel && at(534+dx,102+authored_y)==ink &&
             at(594+dx,82+authored_y)==burst, "party panel, name and Burst keep their authored height");
        if(authored_y>0) need(at(570+dx,24)==background,"party never jumps to the upper-right corner");
        need(at(560+dx,124+authored_y)==compose(tint,panel,true) &&
             at(560+dx,136+authored_y)==compose(compose(tint,background,true),bar,false),
             "party translucency and additive HP read the ordered color at the dock");
        need(at(479,140)==selection,"world selection keeps its authored position");
        if (rail_x) {
            const int shifted=rail_x+rail_dx+dx;
            need(at(shifted+15,110+authored_y)==burst && at(shifted+15,99+authored_y)==bar &&
                 at(shifted+20,97+authored_y)==tint,
                 "Burst frame, fill and track stay readable next to the card");
            if (rail_dx) need(at(rail_x+12+dx,110+authored_y)==panel,"the former rail position stays under the card");
        }
        if(dx) {
            need(at(519,102+authored_y)==background && at(519,142+authored_y)==background,
                 "wide party leaves no old frame or source-over pixels");
            need(at(525,106)==ally,"wide party exposes the ally below its new dock");
        } else if (!wide) {
            need(at(525,106)==panel,"classic party preserves its authored placement");
        } else {
            need(at(525,106)==ally,"rail-only movement keeps the already docked party clear of the ally");
        }
        std::printf("PASS battle party %u:%u canvas, Burst, ordered blends and ally aperture%s\n",
            aspect.width,aspect.height,alternate ? " with alternating scanout" : authored_y<0 ? " with rail-only movement" :
            rail_x ? " with Burst rail" : "");
    }
}

ScenePrimitive dialogue_test_rectangle(float x,float y,float w,float h,unsigned rgba) {
    ScenePrimitive sprite{};
    sprite.geometry=ScenePrimitive::Rectangle{{x,y},{w,h}};
    sprite.fog[1]=255;
    sprite.rgba[1]=rgba;
    return sprite;
}

// Native dialogue uses a portrait link or an exact actor-tip draw to relocate its artwork.
void qhd_portrait_dialogue_pixels() {
    using namespace live;
    namespace hud=at1::hud_source;
    constexpr unsigned tex_rgba=0x40d05010u, base_rgb=0x003c2814u, mix_rgb=0x00863c12u;
    const auto make_sprite=[](unsigned material,float x,float y,float w,float h,unsigned rgba) {
        auto sprite=dialogue_test_rectangle(x,y,w,h,rgba);
        sprite.material=material;
        sprite.stq[0]={8.f,8.f,0.f};
        sprite.stq[1]={88.f,88.f,1.f};
        return sprite;
    };
    constexpr std::uint64_t portrait_image=at1_tim2_transfer::kNativeSourceBit|0xf30100u,
        tail_image=at1_tim2_transfer::kNativeSourceBit|0xf30101u,tail_palette=at1_tim2_transfer::kNativeSourceBit|0xf30102u;
    std::array<unsigned,16*16> texels;texels.fill(tex_rgba);
    gpu::publish_image({{portrait_image,0,0},16,16,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(texels.data()),sizeof texels}});
    // The original T4HL tail has two palette entries. Its UV orientation is
    // tested independently on both sides of the dialogue bubble.
    constexpr unsigned tail_l=0x0020e9c7u,tail_r=0x00d124ddu;
    std::vector<std::uint8_t> atlas(256*256/2);
    for(unsigned v=0;v<256;++v)for(unsigned u=0;u<256;++u)
        atlas[(v*256+u)/2]|=std::uint8_t((u<94?3u:4u)<<((u&1u)*4));
    std::array<unsigned,16> entries{};entries[3]=0x80000000u|tail_l;entries[4]=0x80000000u|tail_r;
    gpu::publish_image({{tail_image,0,0},256,256,PSMT4HL,atlas});
    gpu::publish_image({{tail_palette,1,0},8,2,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
    const auto scale = at1::camera::x_scale({16, 9});
    constexpr unsigned width = 3200, height = 1800;
    constexpr unsigned pitch = (width * 4u + 255u) & ~255u;
    std::uint64_t invocation = 0;
    for (const auto &[left,actor,fade,empty] : std::array{std::tuple{true,false,false,false},
            std::tuple{false,false,false,false},std::tuple{true,true,false,false},std::tuple{true,false,true,false},
            std::tuple{true,false,false,true},std::tuple{false,false,false,true}}) {
        const bool name_visible=!fade && (!empty || !left);
        const bool body_visible=!fade && !empty;
        const auto family=left ? hud::Family::portrait_left : hud::Family::portrait_right;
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
        c.native_color=fixture_color;c.native_depth=fixture_depth;c.native_width=640;c.native_height=448;
        initialize_fixture_target(s);
        std::array<SceneMaterial,2> materials{};
        materials[0].raster.words=compiled_material(s,6).setup;
        c.tex0=1ull<<14 | 4ull<<26 | 4ull<<30 | 1ull<<34;
        c.alpha=0x8000000044ull;
        c.test=0x30000u;
        materials[1].raster.words=compiled_material(s,0x156u).setup;
        materials[1].image=bind_native_image(materials[1].raster.data(),0,{portrait_image,0,0});
        const std::array primitives{
            make_sprite(0,0,0,640,448,base_rgb),
            // The head and stone overlap horizontally but never in Y.
            make_sprite(1,left?24.f:552.f,96,64,176,0x80808080u),
            make_sprite(1,left?0.f:544.f,320,96,128,0x80808080u),
            // On an entering slide, one tile still touches the old 4:3 inset
            // but is outside the edge-anchored drawable. An earlier tile can
            // still be fully outside both charts. Neither may undo the motion
            // of the other pieces or separate the dialogue from the portrait.
            make_sprite(1,left?-64.f:688.f,56,16,24,0x80808080u),
            make_sprite(1,left?-192.f:816.f,56,16,24,0x80808080u)};
        std::array<ScenePortrait,4> parts{};
        for (unsigned j=0;j<parts.size();++j) {
            hud::Vertex v{};
            v.owner=1;v.family=family;v.reserved=8;
            v.frame=invocation;v.epoch=hud::epoch.load();v.display=display;
            v.portrait={invocation,static_cast<std::uint16_t>(j),1};
            parts[j]={j+1,v};
        }
        SceneBatch b{};
        b.primitives=primitives;b.materials=materials;
        b.width=640;b.height=448;b.color_format=1;b.depth_format=0x3a;b.maxx=639;b.maxy=447;
        b.portraits=parts;b.portrait_ordinals_valid=true;
        b.color_resource=fixture_color;b.depth_resource=fixture_depth;
        scene_position(0);
        scene_batch(b,false);
        constexpr int body_x = 244, body_y = 272;
        const int tail_x = left ? body_x - 43 : body_x + 120;
        const int shift = left ? -107 : 107;
        constexpr unsigned body_rgb = 0x00306090u, ink_rgb = 0x0044f3d1u, name_rgb = 0x008eeec5u;
        at1::dialogue_scene::Ticket ticket{
            invocation,7,0xc3fb98,scale,{{std::min(body_x-32,tail_x),body_y-24,std::max(body_x+120,tail_x+43),body_y+63},body_x+shift,body_x},
            false,0,0,{invocation,invocation,hud::epoch.load(),left?1u:2u}};
        if (actor) {
            ticket.portrait={};
            ticket.actor_tip=true;
            ticket.body_dx=shift;
            ticket.tip_dx=shift/2;
        }
        const int chrome_x=fade ? at1::dialogue_scene::portrait_offset(ticket.placement,scale,ticket.portrait) : 0;
        if (!fade)need(scene_dialogue_begin(ticket),"authored placement begins a native original-chart dialogue");
        auto chrome=b;
        const std::array chrome_primitives{
            make_sprite(0,float(body_x+chrome_x),float(body_y),120,30,0x80000000u|body_rgb),
            make_sprite(0,float(body_x-32+chrome_x),float(body_y-24),32,24,0x80000000u|body_rgb)};
        chrome.primitives=chrome_primitives;chrome.materials=std::span(materials).first(1);chrome.portraits={};
        scene_batch(chrome,false);
        ++g_commands.draws; // position of the ordinary native chrome
        State text=s;
        text.ctx[0].xyoffset=std::uint64_t(1728*16)|(std::uint64_t(1824*16)<<32);
        using Canvas=at1::native_ui::Canvas;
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
        auto emphasis=text_canvas(body_y+6,name_rgb,true);
        emphasis.x=body_x+64;
        emphasis.ink_opacity=64;
        const char *reason=nullptr;
        if (name_visible && !draw_native_ui(ps2::renderer::gpu::canvas_target(text.ctx[0]),name,&reason))
            throw std::runtime_error(std::string("ordinary native ink: ")+(reason?reason:"unknown"));

        auto pal=s;
        pal.prim=0x156;
        pal.ctx[0].tex0=4ull<<14 | 0x24ull<<20 |
            8ull<<26 | 8ull<<30 | 1ull<<34 | 1ull<<35;
        // Exact ATL UV arrangement of type0 list 5 and type3 list 6.
        std::array<Vertex,2> tip{};
        for (unsigned i=0;i<tip.size();++i) {
            auto &v=tip[i];
            v.x=(tail_x+i*43+chrome_x)*16;
            v.y=(body_y+24+i*39)*16;
            v.u=((left!=(i!=0))?73:115)*16+8;
            v.v=(189+i*38)*16+8;
            v.r=v.g=v.b=250;
            v.a=128;
            v.q=1.f;
        }
        hud::Pair source;
        for (unsigned i=0;i<tip.size();++i) {
            const auto &v=tip[i];
            auto &proof=i==0 ? source.first : source.second;
            proof.owner=ticket.slot;
            proof.family=hud::Family::dialogue_actor_tip;
            proof.frame=ticket.source;proof.epoch=hud::epoch.load();proof.display=display;
            proof.scene_invocation=actor ? ticket.serial : 0;
            proof.original=proof.actual=std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);
        }
        const hud::TextureSource sample{pal.ctx[0].tex0,{tail_image,0,0},
            {{tail_palette,1,0},0,16,0,0,scene_source::PaletteSource::Order::index4}};
        {
            const hud::Scope proof(actor ? &source : nullptr);
            ++g_setup_generation;
            gpu::draw(pal,tip.data(),tip.size(),sample);
            gpu::flush_all();
        }
        if (body_visible && !draw_native_ui(ps2::renderer::gpu::canvas_target(text.ctx[0]),text_body,&reason))
            throw std::runtime_error(std::string("ordinary native body: ")+(reason?reason:"unknown"));
        if (body_visible && !draw_native_ui(ps2::renderer::gpu::canvas_target(text.ctx[0]),emphasis,&reason))
            throw std::runtime_error(std::string("third native ink member: ")+(reason?reason:"unknown"));
        if (!fade) {
            const auto proven=scene_dialogue;
            const auto refusal=[&](const char *reason,const auto &which) {
                scene_dialogue=proven;scene_dialogue.ticket=which;
                need(!dialogue_scope(at1::dialogue_scene::Edge::finish,which),reason);
            };
            if (!actor) {
                auto wrong=ticket;++wrong.portrait.invocation;
                refusal("wrong invocation cannot authorize portrait movement",wrong);
                wrong=ticket;wrong.portrait={};wrong.actor_tip=true;
                wrong.body_dx=shift;wrong.tip_dx=shift/2;
                refusal("missing actor provenance cannot relocate the dialogue",wrong);
            }
            if (empty && !name_visible) {
                scene_dialogue=proven;
                need(!dialogue_scope(at1::dialogue_scene::Edge::finish,ticket),
                     "a missing visible body cannot be treated as an empty reveal");
            }
            scene_dialogue=proven;
            const auto completion=empty ? at1::dialogue_scene::Edge::finish_empty_body : at1::dialogue_scene::Edge::finish;
            need(dialogue_scope(completion,ticket),
                 "same-source portrait or actor proof authorizes dialogue with an immutable indexed tail");
        }
        const auto selected=scene_picture({fixture_color,640,448,invocation},true,true);
        need(selected.width==width,"selected portrait source");
        const vulkan_test::Readback buffer(g_device,std::uint64_t(pitch)*height);
        need(bool(scene_seal_texture()),"seal selected portrait texture");
        const auto painted = scene_dialogue_selected();
        need(fade ? !painted : painted.shown_at(invocation) && painted.dx == shift,
             "dialogue input receipt belongs to the interactive picture");
        ps2::renderer::gpu::submit();
        ps2::renderer::gpu::post::drain(); // The independent readback must follow the source encoder.
        const auto encoder=at1VkBeginEncoding(g_device);
        copy_scene_color(encoder,buffer.get(),pitch);
        const auto command=at1VkEncoderFinish(encoder);
        const auto producing=command ? at1VkSubmit(g_device,1,&command) : 0;
        need(producing,"copy selected portrait color");
        scene_submitted();
        at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);

        std::vector<unsigned> pixels(pitch * height / 4);
        need(buffer.read(pitch*height,pixels.data(),producing), "portrait color readback");
        const auto rgb = [&](unsigned x, unsigned y) { return pixels[(pitch / 4) * y + x] & 0xffffffu; };
        const unsigned edge = left ? 3u : width - 4u;
        const unsigned portrait_y = 390 * height / 448;
        need(rgb(edge, portrait_y) == mix_rgb && rgb(width / 2, portrait_y) == base_rgb,
             "portrait source-over pixels at the edge and center");
        const auto old_inset=unsigned(at1::camera::project_x(left?-56.f:696.f,640,scale)*width/640);
        need(rgb(old_inset,68*height/448)==base_rgb,
             "entrance tiles outside the shifted drawable leave the old inset untouched");

        const auto at = [&](int x, int y) {
            return rgb(unsigned(at1::camera::project_x(x + shift, 640, scale) * width / 640),
                       unsigned(y * height / 448));
        };
        const int tip_offset=actor ? ticket.tip_dx-shift : 0;
        const auto tail_a = at(tail_x + 8 + tip_offset, body_y + 40);
        const auto tail_b = at(tail_x + 34 + tip_offset, body_y + 40);
        if (actor)
            need(at(tail_x + 8,body_y + 40)==base_rgb,"actor tip did not follow the body-only shift");
        need(at(body_x + 20, body_y + 9) == (body_visible ? ink_rgb : body_rgb) &&
             at(body_x + 20, body_y - 17) == (name_visible ? name_rgb : base_rgb) &&
             at(body_x + 68, body_y + 9) == (body_visible ? (at1::native_ui::blend(name_rgb|0x40000000u,body_rgb)&0xffffffu) : body_rgb) &&
             at(body_x - 16, body_y - 18) == body_rgb && at(body_x + 90, body_y + 20) == body_rgb &&
             tail_a == (left ? tail_l : tail_r) && tail_b == (left ? tail_r : tail_l),
             "native body, speaker ink, chrome and directional tail follow the authorized placement");
        std::printf("PASS QHD %s dialogue side=%u body_shift=%d tip_shift=%d\n",
                    actor ? "actor" : fade ? "portrait fade" : empty ? "portrait empty reveal" : "portrait",
                    left ? 1u : 2u, shift, actor ? ticket.tip_dx : shift);
    }
}

// The source actions belong to the selected native color, including an
// untouched color whose source publication has already left the short ring.
void retained_pointer_geometry_pixels() {
    using namespace live;
    namespace pg=at1::presented_geometry;
    namespace hud=at1::hud_source;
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
    s.ctx[0].native_color=fixture_color;s.ctx[0].native_depth=fixture_depth;
    s.ctx[0].native_width=640;s.ctx[0].native_height=448;
    initialize_fixture_target(s);
    SceneMaterial material{};
    material.raster.words=compiled_material(s,6).setup;
    const std::array primitives{
        dialogue_test_rectangle(0,0,640,448,0x80000000u|0x00112233u),
        dialogue_test_rectangle(160,112,80,48,0x80000000u|fill)};
    SceneBatch batch{};
    batch.primitives=primitives;batch.materials={&material,1};
    batch.color_resource=fixture_color;batch.depth_resource=fixture_depth;
    batch.width=640;batch.height=448;batch.color_format=1;batch.depth_format=0x3a;batch.maxx=639;batch.maxy=447;
    bool wide_source=true,classic_ui_source=false;
    const auto select=[&](std::uint64_t source) {
        scene_finish_hud(hud::seal_roster(source),wide_source);
        need(scene_picture({fixture_color,640,448,source,false,classic_ui_source},wide_source,true).width==width,
             "pointer source selects a native color");
        auto sealed=scene_seal_texture(nullptr,nullptr);
        need(bool(sealed),"pointer source has an immutable texture lease");
        ps2::renderer::gpu::submit();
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
        ++g_commands.draws;
        batch.pointer_parts={};
        return select(source);
    };
    const auto pixel=[&](const SceneTexture &sealed) {
        // Submit the render worker's source draw before queuing the readback copy.
        ps2::renderer::gpu::post::drain();
        const auto x=unsigned(at1::camera::project_x(200,640,scale)*width/640);
        const auto y=136u*height/448;
        const vulkan_test::Readback read(g_device,256);
        const auto encoder=at1VkBeginEncoding(g_device);
        copy_to_buffer(encoder,sealed.color,read.get(),{1,1,1},{0,256,1},At1VkTextureAspect_Undefined,{x,y,0});
        const auto commands=at1VkEncoderFinish(encoder);
        at1VkEncoderRelease(encoder);
        const auto producing=at1VkSubmit(g_device,1,&commands);at1VkCommandBufferRelease(commands);
        std::array<unsigned,64> words{};
        need(read.read(sizeof words,words.data(),producing),"read selected pointer color");
        return words[0]&0xffffffu;
    };
    const auto first=draw(frame);
    need(first.geometry && first.geometry->identity.source==frame && first.geometry->image==first.generation &&
         first.geometry->count==1 && pixel(first)==fill,"actual accepted sprite owns its visible action map");
    const auto original=first.geometry;
    // Drive the real input mailbox from the renderer's selected image,
    // not from a separately generated hit map. Coordinates come from the
    // authored sprite above (160..240,112..160) and the 16:9 client.
    desktop_input::PointerBridge input;
    input.publish_environment({true,true,true,81,int(width),int(height),int(width),int(height)});
    const desktop_input::ClientViewport viewport{0,0,int(width),int(height)};
    constexpr int click_x=345,click_y=164;
    auto accept_click=[&](std::uint64_t tick) {
        input.click_window(tick,click_x,click_y,viewport,81,false);
        desktop_input::PointerCommand command{};
        need(input.take(tick,77,command) && command.action==desktop_input::PointerAction::activate &&
             command.presented_frame==frame && command.frame==tick,
             "displayed sprite did not deliver the exact source-owned click");
        need(!input.take(tick,77,command),"click replayed");
    };
    auto reject_click=[&](std::uint64_t tick,int x,int y) {
        input.click_window(tick,x,y,viewport,81,false);
        desktop_input::PointerCommand command{};
        need(!input.take(tick,77,command),"undrawn or superseded sprite admitted a click");
    };
    input.shown_scene(0,frame,{},first.geometry);
    input.publish({desktop_input::SurfaceKind::menu,77,frame,false,true,false},first.geometry);
    accept_click(frame);
    reject_click(frame,40,40);
    const auto center_x=at1::camera::project_x(200,640,scale)*65536./640;
    need(original->bounds[0].contains(center_x,136.*65536./448),"receipt projects the rendered source chart");
    for(unsigned tick=1;tick<=6;++tick) {
        // New EE data cannot replace the geometry of an untouched older image.
        pg::begin({frame+tick,7,81,0,3},epoch);need(pg::issue()==0,"later source part");
        pg::Source newer{};newer.ticket=pg::active;newer.actions_revision=frame+tick;
        newer.actions=std::make_shared<const unsigned>(999);pg::add(newer,{400,200,480,248});
        need(pg::publish(std::move(newer)),"later independent source publication");
        const auto held=select(frame+tick);
        need(held.geometry && held.geometry->identity==original->identity &&
             held.geometry->bounds[0].contains(center_x,136.*65536./448) && pixel(held)==fill,
             "held color retains exact geometry across more than two source boundaries");
        input.shown_scene(0,frame+tick,{},held.geometry);
        accept_click(frame+tick);
        // Later authored geometry is not the selected image.
        reject_click(frame+tick,650,270);
    }

    // A depth-only preserving fork keeps the unchanged color's immutable proof.
    auto z=s;z.ctx[0].frame|=0xffffffffull<<32;z.ctx[0].zbuf=0xa000118u;z.ctx[0].test=0x30000u;
    SceneMaterial depth_material{};depth_material.raster.words=compiled_material(z,6).setup;
    auto depth=batch;depth.materials={&depth_material,1};depth.frame=frame+7;depth.input_source=frame+7;
    scene_position(static_cast<unsigned>(g_commands.size()));scene_batch(depth,false);++g_commands.draws;
    const auto depth_only=select(frame+7);
    need(depth_only.geometry &&
         depth_only.geometry->identity==original->identity && depth_only.geometry->image==depth_only.generation &&
         depth_only.geometry->actions==original->actions && pixel(depth_only)==fill,
         "depth-only write retains the exact input of unchanged color after source eviction");
    input.shown_scene(0,frame+7,{},depth_only.geometry);
    accept_click(frame+7);

    const auto missing=draw(frame+8,2);
    need(!missing.geometry,"an omitted original sprite cannot inherit a complete action map");
    input.shown_scene(0,frame+8,{},missing.geometry);
    reject_click(frame+8,click_x,click_y);
    const auto fresh=draw(frame+9);
    need(bool(fresh.geometry),"fresh complete source restores pointer geometry");
    input.shown_scene(0,frame+9,{},fresh.geometry);
    input.publish({desktop_input::SurfaceKind::menu,78,frame+9,false,true,false},fresh.geometry);
    input.click_window(frame+9,click_x,click_y,viewport,81,false);
    desktop_input::PointerCommand fresh_command{};
    need(input.take(frame+9,78,fresh_command) && fresh_command.presented_frame==frame+9,
         "fresh rendered image failed to restore input");
    constexpr unsigned replacement=0x0088bb22u;
    auto image=std::make_shared<const std::vector<std::uint32_t>>(640*448,replacement);
    scene_position(static_cast<unsigned>(g_commands.size()));
    scene_surface_rgb24(fixture_color,640,448,std::move(image));++g_commands.draws;
    const auto replaced=select(frame+10);
    need(!replaced.geometry && pixel(replaced)==replacement && pixel(fresh)==fill,
         "new RGB producer revokes only the new image receipt and keeps the held pixels");
    input.shown_scene(0,frame+10,{},replaced.geometry);
    input.click_window(frame+10,click_x,click_y,viewport,81,false);
    need(!input.take(frame+10,78,fresh_command),"RGB replacement retained stale click authority");
    // Ordinary 4:3 UI has no wide source classification. The selected classic
    // bank still owns its painted rows, except when a movie packet is shown.
    scene_reset();scene_extent(width,height,640,448,false);
    initialize_fixture_target(s);
    wide_source=false;classic_ui_source=true;
    const auto classic=draw(frame+11);
    need(classic.geometry && classic.geometry->bounds[0].contains(200.*65536./640,136.*65536./448),
         "confirmed classic UI projects its painted row in the original chart");
    classic_ui_source=false;
    need(!select(frame+12).geometry,"classic movie scanout cannot expose retained menu geometry");
    pg::cancel();
    std::puts("PASS retained pointer geometry: six held sources, source eviction, exact pixels, depth fork and color-write revoke");
}


// Unlike the offscreen bank fixture above, drive the ordinary display owner,
// compositor, asynchronous SurfaceWorker and completion collection. Only the
// platform surface and the EE consumer are fixture boundaries. The test never
// calls shown_scene(), acknowledge_present(), or constructs a GeometryReceipt.
void scheduled_pointer_geometry_pixels(bool wide=false) {
    namespace pg=at1::presented_geometry;
    namespace hud=at1::hud_source;
    auto &input=desktop_input::pointer_bridge();
    const int width=wide?960:640,height=wide?540:480;
    constexpr unsigned first=501,timeline=7,revision=81;
    const auto aspect=wide ? ::at1::camera::wide_aspect : ::at1::camera::classic_aspect;
    const int left=wide?-80:160;
    const int click_x=wide?66:200,click_y=wide?164:146;
    constexpr unsigned background=0x00112233u,fill=0x00865432u;
    ps2::g_options.widescreen=wide;
    ::at1::camera::request_aspect(aspect);
    ::at1::camera::latch_aspect();
    WindowTarget target{WindowTarget::X11,&synthetic_display,1,nullptr,unsigned(width),unsigned(height)};
    need(prepare_surface(target) && attach_surface(target),"attach pointer WSI fixture");
    start_presentation(nullptr,nullptr);
    host_presentation::boundary.configure(0);
    input.reset_scene_timeline(timeline);
    input.publish_environment({true,true,wide,revision,width,height,width,height});
    at1::window_ui::publish_display({width,height,width,height,revision});
    hud::enabled.store(true,std::memory_order_release);
    const auto epoch=hud::epoch.load(std::memory_order_acquire);
    struct Ack {std::uint64_t token;bool shown,viewport;desktop_input::GeometryReceipt geometry;};
    std::vector<Ack> acks;
    ::fixture::pointer_presented=[&](auto token,bool shown,bool viewport,auto geometry) {
        acks.push_back({token,shown,viewport,std::move(geometry)});
    };
    struct Cleanup {
        ~Cleanup() {
            ::fixture::pointer_presented={};
            ::fixture::input_source=1;::fixture::source_frame=0;
            ps2::g_options.widescreen=false;
        }
    } cleanup;

    native_scene_extent(unsigned(width),unsigned(height),640,448,wide,aspect);
    auto s=state(0,PSMCT24,640,448);
    s.ctx[0].frame=0x10a0000ull;
    s.ctx[0].xyoffset=1728*16ull|(1824*16ull<<32);
    initialize_fixture_target(s);
    const auto draw=[&](unsigned frame,bool pointer) {
        ::fixture::input_source=frame;::fixture::source_frame=frame-1;
        const auto clear=make_sprite({1728,1824,640,448},background);
        ++g_setup_generation;
        ps2::renderer::gpu::draw(s,clear.data(),int(clear.size()),{});
        // Entirely left of the original 4:3 scissor, but visible in the
        // actual wide aperture. The wide-only direct path must carry proof too.
        const auto sprite=make_sprite({double(1728+left),1824+112,wide?64.:80.,48},fill);
        if(pointer) {
            pg::begin({frame,7,revision,0,3},epoch);
            const auto ticket=pg::active;
            need(pg::issue()==0,"issue one original pointer sprite");
            hud::Vertex a{};
            a.owner=3;a.family=hud::Family::pointer_group;
            a.frame=frame;a.epoch=epoch;a.scene_invocation=ticket.identity.serial;
            a.display={width,height,width,height,revision};
            const auto pack=[](const Vertex &v) {
                return std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);
            };
            auto b=a;
            a.original=a.actual=pack(sprite[0]);b.original=b.actual=pack(sprite[1]);
            const hud::Pair proof{a,b};
            {
                hud::Scope scope(&proof);
                ps2::renderer::gpu::draw(s,sprite.data(),int(sprite.size()),{});
            }
            pg::Source authored{};
            authored.ticket=ticket;authored.actions_revision=frame;
            authored.actions=std::make_shared<const unsigned>(42);
            pg::add(authored,{left,112,left+(wide?64:80),160});
            need(pg::publish(std::move(authored)),"seal original action source");
            // Delayed recording can cross a VBlank before the final batch is
            // flushed. The sprite still belongs to the interval of its draw.
            ::fixture::input_source=frame+1;::fixture::source_frame=frame;
            finish_source_hud(hud::seal_roster(frame),wide);
        } else {
            ps2::renderer::gpu::draw(s,sprite.data(),int(sprite.size()),{});
        }
    };
    const auto publish=[&](unsigned frame) {
        const auto limit=PresentationClock::now()+std::chrono::seconds(5);
        while(PresentationClock::now()<limit) {
            if(publish_source_until({fixture_color,640,448},{frame,timeline,
                std::int64_t(frame-first)*16'666'667},int(wide),aspect,{},{},
                PresentationClock::now()+std::chrono::milliseconds(5))==SourceProgress::complete)return;
            std::this_thread::yield();
        }
        throw std::runtime_error("pointer source never published");
    };
    const auto present=[&] {
        const auto limit=PresentationClock::now()+std::chrono::seconds(5);
        while(PresentationClock::now()<limit) {
            if(present_scheduled_picture()==PictureAdmission::admitted) {
                surface_worker->wait();collect_display();return;
            }
            std::this_thread::yield();
        }
        throw std::runtime_error("pointer source never presented");
    };
    const desktop_input::ClientViewport viewport{0,0,width,height};
    const auto click=[&](unsigned tick,unsigned generation,bool expected,unsigned source=0) {
        input.click_window(tick,click_x,click_y,viewport,revision,false);
        desktop_input::PointerCommand command{};
        need(input.take(tick,generation,command)==expected,"visible pointer action delivery mismatch");
        if(expected)need(command.presented_frame==source &&
            command.action==desktop_input::PointerAction::activate,"wrong visible input source");
        need(!input.take(tick,generation,command),"repeated input command");
    };
    const auto check_pixels=[&] {
        std::vector<unsigned> rgba;
        need(scheduled_drawable && read_native_surface_pixels(scheduled_drawable,unsigned(width),unsigned(height),
            At1VkTextureAspect_All,rgba),"read completed drawable");
        need((rgba[click_y*width+click_x]&0xffffffu)==fill &&
            (rgba[40*width+width/2]&0xffffffu)==background,"actual drawable does not contain authored pointer sprite");
    };
    const auto accept=[&](unsigned frame,unsigned authored,unsigned generation) {
        need(!acks.empty(),"production Present did not reach EE acknowledgement boundary");
        const auto &ack=acks.back();
        need(ack.token==native_pointer_source(timeline,frame) && ack.shown && ack.viewport &&
             ack.geometry && ack.geometry->identity.source==authored,
             "production Present lost the actual action geometry or source token");
        need(input.displayed_source()==frame && input.image_current(ack.geometry),
             "production completion did not publish the exact visible image to host input");
        // This is the EE consumer boundary: admit only the actual ACK returned
        // by the renderer. The native selector is tested by the AOT fixtures.
        input.publish({desktop_input::SurfaceKind::menu,generation,authored,false,true,false},ack.geometry);
        check_pixels();
        click(frame,generation,true,authored);
    };
    draw(first,true);publish(first);
    need(acks.empty() && !input.displayed_source(),"source seal alone became visible");
    present();accept(first,first,77);
    const auto original=acks.back().geometry;
    // The pending token can be replaced while the selected pixels remain the
    // same. A skipped source must not revoke the last displayed geometry.
    publish(first+1);publish(first+2);
    need(acks.back().token==native_pointer_source(timeline,first+1) && !acks.back().shown,
         "superseded source was not retired exactly once");
    need(input.displayed_source()==first && input.image_current(original),
         "pending source replacement revoked the still displayed sprite");
    present();accept(first+2,first,77);
    const auto count=acks.size();
    present();
    need(acks.size()==count && input.image_current(original),
         "visual redraw repeated the source ACK or lost its geometry");
    click(first+2,77,true,first);

    // Identical pixels without the authored proof must not inherit input.
    draw(first+3,false);publish(first+3);present();
    need(acks.back().token==native_pointer_source(timeline,first+3) && acks.back().shown &&
         !acks.back().geometry && !input.image_current(original),
         "displayed replacement inherited an unrelated action roster");
    check_pixels();click(first+3,77,false);
    draw(first+4,true);publish(first+4);present();accept(first+4,first+4,78);

    // Keep the original display revision throughout. Native occlusion may
    // precede SDL's visibility event or never produce a resize.
    const auto visible=acks.back().geometry;
    const auto ack_count=acks.size();
    for (const auto status:{At1VkSurfaceGetCurrentTextureStatus_Timeout,
                            At1VkSurfaceGetCurrentTextureStatus_Occluded}) {
        scheduled_acquire_status.store(status);
        need(present_scheduled_picture(false)==PictureAdmission::pending,"start asynchronous acquisition");
        surface_worker->wait();
        need(present_scheduled_picture(false)==PictureAdmission::rejected && acks.size()==ack_count,
             "acquisition failure must not invent a source ACK");
        const bool still_visible=status==At1VkSurfaceGetCurrentTextureStatus_Timeout;
        need(input.image_current(visible)==still_visible && input.displayed_source()==(still_visible ? first+4 : 0),
             "host input must track actual visibility across WSI stalls");
        click(first+4,78,still_visible,first+4);
    }
    scheduled_acquire_status.store(At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal);
    draw(first+5,true);publish(first+5);present();accept(first+5,first+5,79);
    stop_presentation();
    input.clear();input.reset_scene_timeline(0);
    at1VkTextureRelease(std::exchange(scheduled_drawable,nullptr));
    pg::cancel();
    std::printf("PASS scheduled pointer %s: authored sprite -> production Present -> actual ACK -> host input\n",wide?"wide":"classic");
}
