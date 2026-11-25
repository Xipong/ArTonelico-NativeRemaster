// Render owner only. The immutable source proof comes from real GIF vertices;
// no stack or EE memory is consulted here, and no GPU pixels are read back.
namespace {
at1::hud_canvas::Builder g_hud_builder;
// stats() can sample these on the emulation thread while the renderer
// owns admission. They do not order any render data.
std::atomic<std::uint64_t> g_hud_accepted{0},g_hud_refused{0},g_hud_encounter_qa_hidden{0};

bool stage_hud_canvas(const at1::window_ui::Canvas &canvas) {
    return draw_window_ui(canvas);
}
bool draw_original_hud(const State &state,const Vertex *vertices,int count) {
    const auto *proof=at1::hud_packets::active;
    if(!proof)return false;
    const auto &pair=*proof;
    at1::hud_bridge::Draw draw;
    const auto refused=[](){g_hud_refused.fetch_add(1,std::memory_order_relaxed);return false;};
    if(g_mode!=Mode::primary || !g_device || !g_surface ||
       !at1::hud_bridge::admit(state,vertices,count,pair,draw))return refused();
    // The QA mode is scoped to successful geometry/state authentication.
    // Original game packet production and GS commands still run; only this
    // known render-only sprite skips the fallback raster on native refusal.
    const auto declined=[&]() {
        if(g_hud_qa_no_encounter_fallback && draw.textured && at1::hud_packets::current(pair) &&
           pair.first.display==at1::window_ui::display() &&
           pair.first.family==at1::hud_packets::Family::encounter &&
           pair.first.actual==pair.first.original && pair.second.actual==pair.second.original) {
            g_hud_encounter_qa_hidden.fetch_add(1,std::memory_order_relaxed);
            return true;
        }
        return refused();
    };
    // Previous queued GS writes must invalidate uploaded CPU shadow pages
    // before this material can be admitted. Snapshot never trusts stale VRAM.
    flush_all();
    try {
        at1::window_ui::ImageQuad image;
        if(!draw.textured) {
            if(!at1::hud_canvas::solid(pair,draw.space,draw.rgba,image,draw.source_clip))return declined();
        } else {
            at1::ui_coordinates::RectD uv;
            if(!at1::hud_canvas::gs_uv_to_window(pair,draw.uv,uv))return declined();
            const auto request=hd_request(state,state.prim);
            const auto clamp_axis=[](unsigned mode,unsigned lo,unsigned hi,double a,double b) {
                if(mode==3)return false; // region-repeat needs a different sampler
                return mode!=2 || (std::min(a,b)>=lo && std::max(a,b)<=hi+1.0);
            };
            if(!clamp_axis(unsigned(request.clamp)&3u,unsigned(request.clamp>>4)&1023u,
                    unsigned(request.clamp>>14)&1023u,uv.left,uv.right) ||
               !clamp_axis(unsigned(request.clamp>>2)&3u,unsigned(request.clamp>>24)&1023u,
                    unsigned(request.clamp>>34)&1023u,uv.top,uv.bottom))return declined();
            hd_bind_sources();
            const auto captions=std::atomic_load(&battle::materials);
            const auto slot=battle::caption(request.tex0,vertices[0].u,vertices[0].v,vertices[1].u,vertices[1].v);
            const auto *caption=captions?captions->find(slot):nullptr;
            const at1::hud_canvas::Material material{draw.rgba,draw.tfx,draw.tcc};
            bool prepared=false;
            if(caption) {
                auto source_request=request;source_request.clamp=0;
                const auto source=g_battle_probe.source_match(source_request);
                if(source.status==at1::hd::SourceMatch::Status::unique_package_content && battle::owns(slot,*source.asset)) {
                    const auto &r=battle::slots[slot];
                    const at1::hud_canvas::TextureView texture{caption->rgba,caption->width*caption->raster_scale,
                        caption->height*caption->raster_scale,{double(r.x),double(r.y),double(r.x+r.width),double(r.y+r.height)}};
                    prepared=at1::hud_canvas::image(pair,draw.space,texture,uv,material,image,draw.source_clip);
                    // A selected native caption never silently reverts to a
                    // differently worded original in this new compositor.
                    if(!prepared)return declined();
                }
            }
            if(!prepared) {
                const auto left=std::floor(std::min(uv.left,uv.right));
                const auto top=std::floor(std::min(uv.top,uv.bottom));
                const auto right=std::ceil(std::max(uv.left,uv.right));
                const auto bottom=std::ceil(std::max(uv.top,uv.bottom));
                if(left<0 || top<0 || right>1024 || bottom>1024 || left>=right || top>=bottom)return declined();
                const at1::hd::TextureRect required{unsigned(left),unsigned(top),unsigned(right-left),unsigned(bottom-top)};
                const auto snapshot=g_hd.snapshot(request,required);
                if(!snapshot)return declined();
                const auto &r=snapshot->source_rect;
                const at1::hud_canvas::TextureView texture{snapshot->pixels,snapshot->width,snapshot->height,
                    {double(r.x),double(r.y),double(r.x+r.width),double(r.y+r.height)}};
                if(!at1::hud_canvas::image(pair,draw.space,texture,uv,material,image,draw.source_clip))return declined();
            }
        }
        // Allocation/admission succeeds before the caller suppresses its GS
        // primitive. A failed append preserves every earlier accepted image.
        if(!g_hud_builder.append(pair,draw.space,image,stage_hud_canvas))return declined();
        g_hud_accepted.fetch_add(1,std::memory_order_relaxed);return true;
    } catch(const std::bad_alloc &) {return declined();}
}

// A prepared translation has already been tinted by its original owner.
// Carry those exact high-density pixels into the same ordered HUD as its
// frame. The existing source fallback remains available until admission.
bool draw_hud_caption(const State &state,const at1::native_ui::Canvas &canvas,const char **reason) {
    const auto fail=[&](const char *why){if(reason)*reason=why;g_hud_refused.fetch_add(1,std::memory_order_relaxed);return false;};
    const auto *proof=at1::hud_packets::active;
    if(!proof || !at1::hud_packets::current(*proof) || !canvas.textured_state || canvas.glyph_mode ||
       canvas.texture_tail.xyz0!=proof->first.actual || canvas.texture_tail.xyz1!=proof->second.actual ||
       g_mode!=Mode::primary || !g_device || !g_surface)return fail("window-hud-caption-owner");
    const auto space=at1::ui_coordinates::make_canvas(proof->first.display);
    if(!at1::hud_canvas::metadata(*proof,space))return fail("window-hud-caption-space");
    const auto point=[](std::uint64_t p){return at1::ui_coordinates::Point{
        (int(p&65535u)-1728*16)/16.0,(int((p>>16)&65535u)-1824*16)/16.0};};
    const auto a=point(proof->first.actual),b=point(proof->second.actual);
    const auto oa=point(proof->first.original),ob=point(proof->second.original);
    if(a.x>=b.x || a.y>=b.y || oa.x>=ob.x || oa.y>=ob.y)return fail("window-hud-caption-geometry");
    const auto placement=at1::hud_canvas::placement(proof->first.family);
    const auto transform=at1::hud_layout::resolve(space,placement);
    if(!transform.valid())return fail("window-hud-caption-layout");
    const auto mapx=[&](double x){return transform.tx+(oa.x+(x-a.x)*(ob.x-oa.x)/(b.x-a.x))*transform.sx;};
    const auto mapy=[&](double y){return transform.ty+(oa.y+(y-a.y)*(ob.y-oa.y)/(b.y-a.y))*transform.sy;};
    const at1::ui_coordinates::RectD bounds{mapx(canvas.x),mapy(canvas.y),
        mapx(canvas.x+canvas.width),mapy(canvas.y+canvas.height)};
    const auto &c=state.ctx[0];
    const bool aperture_clip=at1::hud_canvas::placement_owned(proof->first.family);
    at1::ui_coordinates::RectD clipped{std::max(bounds.left,mapx(unsigned(c.scissor)&2047u)),
        std::max(bounds.top,mapy(unsigned(c.scissor>>32)&2047u)),
        std::min(bounds.right,mapx((unsigned(c.scissor>>16)&2047u)+1.0)),
        std::min(bounds.bottom,mapy((unsigned(c.scissor>>48)&2047u)+1.0))};
    if(!aperture_clip)clipped={std::max(0.0,clipped.left),std::max(0.0,clipped.top),
        std::min(space.width,clipped.right),std::min(space.height,clipped.bottom)};
    if(aperture_clip ? !at1::window_ui::valid_hud_bounds(space,clipped)
                     : !at1::window_ui::valid_bounds(space,clipped))return fail("window-hud-caption-clip");
    try {
        at1::window_ui::ImageQuad image;image.bounds=clipped;
        image.width=canvas.width*canvas.raster_scale;image.height=canvas.height*canvas.raster_scale;
        image.pixels.reserve(canvas.rgba.size());
        for(auto pixel:canvas.rgba){if(pixel>>24>128)return fail("window-hud-caption-alpha");
            image.pixels.push_back(at1::hud_canvas::conventional_alpha(pixel));}
        image.source_uv=at1::ui_coordinates::RectD{
            (clipped.left-bounds.left)/(bounds.right-bounds.left)*image.width,
            (clipped.top-bounds.top)/(bounds.bottom-bounds.top)*image.height,
            (clipped.right-bounds.left)/(bounds.right-bounds.left)*image.width,
            (clipped.bottom-bounds.top)/(bounds.bottom-bounds.top)*image.height};
        image.sampling=at1::window_ui::ImageSampling::area;
        image.hud_anchor=placement.anchor;
        image.aperture_clip=aperture_clip;
        if(!g_hud_builder.append(*proof,space,image,stage_hud_canvas))return fail("window-hud-caption-admission");
        g_hud_accepted.fetch_add(1,std::memory_order_relaxed);return true;
    } catch(const std::bad_alloc &){return fail("window-hud-caption-allocation");}
}
}

bool prepend_authored_hud(const at1::window_ui::Canvas &canvas) {
    return g_hud_builder.prepend_authored(canvas,stage_hud_canvas);
}
