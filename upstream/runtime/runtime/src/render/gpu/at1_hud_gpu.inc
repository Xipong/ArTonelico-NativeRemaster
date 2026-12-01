// Render owner only. The immutable source proof comes from real GIF vertices;
// no stack or EE memory is consulted here, and no GPU pixels are read back.
namespace {
at1::ui_canvas::Hud g_hud_builder;
// stats() can sample these on the emulation thread while the renderer
// owns admission. They do not order any render data.
std::atomic<std::uint64_t> g_hud_accepted{0},g_hud_refused{0};

SpriteImageMaterial scene_sprite_image(const State &state,const Vertex *vertices,int count,
                                      const std::uint32_t *setup,const std::uint32_t *mip) {
    const auto attr=state.prim;
    const auto context=(attr>>9)&1u;
    const auto selected=renderer::source_texture(context);
    if((setup[0]&2u) && selected && selected.tex0==state.ctx[context].tex0) {
        if(selected.surface)return {{},{},{},selected.surface};
        return {selected.image,selected.palette,bind_native_image(setup,mip,selected.image,selected.palette,
            renderer::source_texture_mips(context)),0};
    }
    const auto *proof=at1::hud_source::active_source;
    if(!proof || count!=2 || !vertices || !(setup[0]&2u) ||
       !at1::hud_source::current(*proof) || !proof->first.texture)return {};
    const auto xyz=[](const Vertex &v) {
        return std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);
    };
    const auto &source=proof->first.texture;
    if((attr&7u)!=6u || xyz(vertices[0])!=proof->first.actual || xyz(vertices[1])!=proof->second.actual ||
       source.tex0!=state.ctx[(attr>>9)&1u].tex0)return {};
    if(source.surface)return {{},{},{},source.surface};
    return {source.image,source.palette,bind_native_image(setup,mip,source.image,source.palette),0};
}

bool stage_hud_canvas(const at1::window_ui::Canvas &canvas) {
    return draw_window_ui(canvas);
}
bool draw_original_hud(const State &state,const Vertex *vertices,int count) {
    const auto *proof=at1::hud_source::active;
    if(!proof)return false;
    const auto &pair=*proof;
    at1::hud_bridge::Draw draw;
    const auto refused=[](){g_hud_refused.fetch_add(1,std::memory_order_relaxed);return false;};
    if(g_mode!=Mode::primary || !g_device || !g_surface ||
       !at1::hud_bridge::admit(state,vertices,count,pair,draw))return refused();

    // Commit preceding ordered work before publishing this window layer.
    // Source-owned materials resolve only their selected image and palette.
    flush_all();
    try {
        at1::window_ui::ImageQuad image;
        if(!draw.textured) {
            if(!at1::hud_canvas::solid(pair,draw.space,draw.rgba,image,draw.source_clip))return refused();
        } else {
            at1::ui_coordinates::RectD uv;
            if(!at1::hud_canvas::gs_uv_to_window(pair,draw.uv,uv))return refused();
            const auto request=hd_request(state,state.prim);
            std::uint32_t setup[kSetupWords]{},mip[kMipWords]{};
            make_setup(state,state.prim,setup);make_mip(state,state.prim,mip);
            const auto source_image=scene_sprite_image(state,vertices,count,setup,mip);
            if(!source_image.texture)return refused();
            const auto clamp_axis=[](unsigned mode,unsigned lo,unsigned hi,double a,double b) {
                if(mode==3)return false; // region-repeat needs a different sampler
                return mode!=2 || (std::min(a,b)>=lo && std::max(a,b)<=hi+1.0);
            };
            if(!clamp_axis(unsigned(request.clamp)&3u,unsigned(request.clamp>>4)&1023u,
                    unsigned(request.clamp>>14)&1023u,uv.left,uv.right) ||
               !clamp_axis(unsigned(request.clamp>>2)&3u,unsigned(request.clamp>>24)&1023u,
                    unsigned(request.clamp>>34)&1023u,uv.top,uv.bottom))return refused();
            hd_bind_sources();
            const auto captions=std::atomic_load(&battle::materials);
            const auto slot=battle::caption(request.tex0,vertices[0].u,vertices[0].v,vertices[1].u,vertices[1].v);
            const auto *caption=captions?captions->find(slot):nullptr;
            const at1::hud_canvas::Material material{draw.rgba,draw.tfx,draw.tcc};
            bool prepared=false,locale_command=false;
            const auto use_caption=[&] {
                const auto &r=battle::slots[slot];
                const at1::hud_canvas::TextureView texture{caption->rgba,caption->width*caption->raster_scale,
                    caption->height*caption->raster_scale,{double(r.x),double(r.y),double(r.x+r.width),double(r.y+r.height)}};
                return at1::hud_canvas::image(pair,draw.space,texture,uv,material,image,draw.source_clip);
            };
            if(caption) {
                auto source_request=request;source_request.clamp=0;
                const auto source=g_battle_probe.source_match_native(source_request,*source_image.texture);
                if(source.status==at1::hd::SourceMatch::Status::unique_package_content && battle::owns(slot,*source.asset)) {
                    prepared=use_caption();
                    if(!prepared)return refused();
                } else locale_command=source.status==at1::hd::SourceMatch::Status::unresolved && slot<battle::names;
            }
            if(!prepared) {
                const auto left=std::floor(std::min(uv.left,uv.right));
                const auto top=std::floor(std::min(uv.top,uv.bottom));
                const auto right=std::ceil(std::max(uv.left,uv.right));
                const auto bottom=std::ceil(std::max(uv.top,uv.bottom));
                if(left<0 || top<0 || right>1024 || bottom>1024 || left>=right || top>=bottom)return refused();
                const at1::hd::TextureRect required{unsigned(left),unsigned(top),unsigned(right-left),unsigned(bottom-top)};
                const auto snapshot=g_hd.snapshot_native(request,*source_image.texture,required);
                if(!snapshot)return refused();
                if(locale_command && snapshot->source.layer==at1::hd::OverrideLayer::localization &&
                   battle::localized_command_slot(slot,snapshot->source.key,snapshot->source_width,snapshot->source_height)) {
                    // The snapshot has already checked the actual source
                    // texels and selected replacement. Share the caption
                    // pixels with the native scene material.
                    if(!use_caption())return refused();
                } else {
                    const auto &r=snapshot->source_rect;
                    const at1::hud_canvas::TextureView texture{snapshot->pixels,snapshot->width,snapshot->height,
                        {double(r.x),double(r.y),double(r.x+r.width),double(r.y+r.height)}};
                    if(!at1::hud_canvas::image(pair,draw.space,texture,uv,material,image,draw.source_clip))return refused();
                }
            }
        }
        // Allocation/admission succeeds before the caller suppresses its GS
        // primitive. A failed append preserves every earlier accepted image.
        if(!at1::hud_canvas::append(g_hud_builder,pair,draw.space,std::move(image),stage_hud_canvas))return refused();
        g_hud_accepted.fetch_add(1,std::memory_order_relaxed);return true;
    } catch(const std::bad_alloc &) {return refused();}
}

// A prepared translation has already been tinted by its original owner.
// Carry those exact high-density pixels into the same ordered HUD as its
// frame under its explicit native material and source geometry.
bool draw_hud_caption(const State &state,const at1::native_ui::Canvas &canvas,const char **reason) {
    const auto fail=[&](const char *why){if(reason)*reason=why;g_hud_refused.fetch_add(1,std::memory_order_relaxed);return false;};
    const auto *proof=at1::hud_source::active;
    if(!proof || !at1::hud_source::current(*proof) || !canvas.source_paint || canvas.glyph_mode ||
       g_mode!=Mode::primary || !g_device || !g_surface)return fail("window-hud-caption-owner");
    const auto &paint=*canvas.source_paint;
    const auto owns=[&](std::uint64_t source,int x,int y) {
        return int(source&65535u)-1728*16==x && int((source>>16)&65535u)-1824*16==y &&
            unsigned(source>>32)==paint.depth;
    };
    if(!owns(proof->first.actual,paint.x0,paint.y0) || !owns(proof->second.actual,paint.x1,paint.y1))
        return fail("window-hud-caption-source");
    // This bridge carries already-composed texture-caption replacements.
    // Native label/dialogue coverage has its own source-target draw command;
    // it must not silently become a full CPU bitmap at a window HUD boundary.
    if(canvas.ink || !canvas.ink_layers.empty())return fail("window-hud-caption-representation");
    const auto space=at1::ui_coordinates::make_canvas(proof->first.display);
    if(!at1::hud_canvas::metadata(*proof,space))return fail("window-hud-caption-space");
    if(!at1::native_ui::valid(canvas))return fail("window-hud-caption-payload");
    const auto &c=state.ctx[0];
    const at1::ui_coordinates::RectD ink{double(canvas.x),double(canvas.y),
        double(canvas.x)+canvas.width,double(canvas.y)+canvas.height};
    const at1::ui_coordinates::RectD scissor{double(unsigned(c.scissor)&2047u),double(unsigned(c.scissor>>32)&2047u),
        double((unsigned(c.scissor>>16)&2047u)+1),double((unsigned(c.scissor>>48)&2047u)+1)};
    at1::hud_canvas::Mapping geometry;
    if(!at1::hud_canvas::caption_geometry(*proof,space,ink,scissor,geometry))
        return fail("window-hud-caption-geometry");
    try {
        at1::window_ui::ImageQuad image;image.bounds=geometry.bounds;
        image.width=canvas.width*canvas.raster_scale;image.height=canvas.height*canvas.raster_scale;
        image.pixels.reserve(std::size_t(image.width)*image.height);
        for(const auto pixel:canvas.rgba) {
            if(pixel>>24>128)return fail("window-hud-caption-alpha");
            image.pixels.push_back(at1::hud_canvas::conventional_alpha(pixel));
        }
        const auto uv=geometry.fraction;
        image.source_uv=at1::ui_coordinates::RectD{uv.left*image.width,uv.top*image.height,
            uv.right*image.width,uv.bottom*image.height};
        image.sampling=at1::window_ui::ImageSampling::area;
        image.hud_anchor=at1::hud_canvas::placement(proof->first.family).anchor;
        image.aperture_clip=geometry.aperture_clip;
        if(!at1::hud_canvas::append(g_hud_builder,*proof,space,std::move(image),stage_hud_canvas))return fail("window-hud-caption-admission");
        g_hud_accepted.fetch_add(1,std::memory_order_relaxed);return true;
    } catch(const std::bad_alloc &){return fail("window-hud-caption-allocation");}
}
}

bool prepend_authored_hud(const at1::window_ui::Canvas &canvas) {
    return at1::hud_canvas::prepend_authored(g_hud_builder,canvas,stage_hud_canvas);
}
