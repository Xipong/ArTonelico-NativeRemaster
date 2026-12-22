// Canvas ink and party HUD recording.
#include "source.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

void scene_party_record(const ScenePartyPart &part, const PartyPiece *piece) {
    auto &owner = scene_party;
    const auto &t = part.ticket;
    if (!t.invocation || !t.frame || !t.epoch || t.epoch < owner.epoch) return;
    if (t.epoch > owner.epoch) { owner.discard(); owner.epoch=t.epoch; owner.newest=0; }
    const bool current = !owner.closed && piece && SC.on && SC.target().valid && SC.target().gen && SC.chart().widescreen &&
        SC.chart().x_scale<::at1::camera::classic_x_scale &&
        SC.chart().logical_w==party_coords::width && SC.chart().logical_h==party_coords::height;
    for(auto &g:owner.groups) if(g.count && g.ticket.invocation==t.invocation) {
        if (!current || g.retained() || g.attachment || t!=g.ticket || g.gen!=SC.target().gen->id ||
            g.target!=portrait_target() || part.ordinal!=g.count || g.count==g.parts.size()) g.discard();
        else {
            auto &member=g.parts[g.count++];
            member=*piece; member.card=part.card; member.wide_panel=part.wide_panel;
        }
        return;
    }
    // Missing Begin or an early submit spends the serial; a suffix cannot
    // reopen it. A newer bank never steals another bank's pending handles.
    if(t.invocation<=owner.newest) return;
    owner.newest=t.invocation;
    if(!current || part.ordinal) return;
    for (auto &g:owner.groups) if(!g.count) {
        g.ticket=t; g.gen=SC.target().gen->id; g.target=portrait_target(); g.width=SC.chart().width; g.height=SC.chart().height;
        g.parts[0]=*piece; g.parts[0].card=part.card; g.parts[0].wide_panel=part.wide_panel; g.count=1;
        return;
    }
}

static LOp *scene_canvas_op(Gen &original,std::uint32_t x0,std::uint32_t y0,std::uint32_t width,
                      std::uint32_t height) {
    auto *target = writable_scene(&original,SceneForkReason::canvas);
    if (!target) return nullptr;
    auto &g = *target;
    auto &ctx = LV.ctx;
    auto color=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
    color.textureView=g.color;
    const auto group=make_group(ctx.device,g_gpu.scene_canvas_layout,{&color,1});
    if (!group) return nullptr;

    auto &op = push_op(LOp::SceneCanvas, &g);
    op.ui_canvas = true;
    op.rect[0] = x0;
    op.rect[1] = y0;
    op.rect[2] = width;
    op.rect[3] = height;
    op.canvas_group = group;
    pointer_color_write(g,ps2::renderer::input_source_frame());
    return &op;
}

// Source recording and its later samples share these short-lived texture
// leases. A recycled tile's preceding encoders have all been handed off to
// the same queue before the new capture can overwrite its contents.
static std::shared_ptr<HeldCanvasInk> canvas_ink(unsigned width,unsigned height,std::uint64_t epoch,const OutlineCapture *outline,bool &reuse) {
    auto &pool=LV.canvas_storage;
    if (pool.epoch!=epoch) {
        pool.slots.clear();
        pool.epoch=epoch;
    }
    SceneWork::CanvasStorage::Slot *available=nullptr,*best=nullptr;
    for (auto &slot:pool.slots) {
        if (outline && slot.ink && slot.ink->outline && slot.ink->outline->matches(*outline)) {
            reuse=true;
            return slot.ink;
        }
        if (!slot.ink || slot.reusable()) {
            if (!available || (!available->ink && slot.ink) ||
                (slot.ink && slot.ink->bytes()>available->ink->bytes())) available=&slot;
        }
        if (slot.reusable() && width<=slot.ink->width && height<=slot.ink->height &&
            (!best || slot.ink->bytes()<best->ink->bytes())) best=&slot;
    }
    if (best) {
        best->handed_off=false;
        best->ink->outline.reset();
        return best->ink;
    }
    if (!available) available=&pool.slots.emplace_back();
    const auto capacity=[](unsigned size) {
        const auto quantum=std::max(64u,std::bit_floor(size)/4u);
        return (size+quantum-1u)&~(quantum-1u);
    };
    const auto w=capacity(width),h=capacity(height);
    if (!w || !h) throw std::runtime_error("invalid native canvas extent");
    // A live scene owns every admitted canvas. Grow only when all suitable
    // resources are leased; completed storage is reused on the same queue.
    auto next=std::make_shared<HeldCanvasInk>();
    next->width=w;next->height=h;
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.label=sv("held canvas ink");
    desc.size={w,h,1};
    desc.mipLevelCount=1;
    desc.format=At1VkTextureFormat_RGBA8Unorm;
    desc.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_StorageBinding;
    auto &ctx=LV.ctx;
    next->texture=at1VkDeviceCreateTexture(ctx.device,&desc);
    if (next->texture) {
        At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].textureView=next->texture;
        next->capture=make_group(ctx.device,g_gpu.scene_canvas_layout,entries);
    }
    if (!next->capture) throw std::runtime_error("cannot allocate native canvas storage");
    *available={next,false};
    return next;
}

const HeldCanvasInk *retain_scene_canvas(const LOp &op,const SceneCanvasData &data,bool &reuse) {
    auto &gen=*op.g;
    auto *tape=gen.motion.get();
    if (!tape) return nullptr;
    if (!op.ui_canvas || op.motion_epoch!=LV.motion_epoch || tape->continuity!=op.motion_epoch ||
        !g_gpu.canvas_capture || !g_gpu.canvas_replay || !op.rect[2] || !op.rect[3])
        throw std::runtime_error("native canvas has no valid scene owner");
    const auto row=op.param/sizeof(ScenePartyParam);
    std::optional<OutlineCapture> outline;
    if (row<LV.canvas_storage.outlines.size() && row<data.rows.size() && data.rows[row][13]==9) {
        const auto &source=LV.canvas_storage.outlines[row];
        if (source.geometry) {
            outline.emplace(OutlineCapture{source.geometry,source.tint,unsigned(gen.w),unsigned(gen.h),data.rows[row],{}});
            // This lane addresses the submission arena. The immutable glyph
            // owner proves its contents independently of upload placement.
            outline->params[6]=0;
        }
    }
    auto ink=canvas_ink(op.rect[2],op.rect[3],op.motion_epoch,outline ? &*outline : nullptr,reuse);
    if (!reuse) {
        ink->content_key=op.canvas_content_key;
        ink->preserve_alpha=op.canvas_preserve_alpha;
        if (outline) {
            outline->submitted=LV.pending_capture();
            ink->outline=std::make_unique<OutlineCapture>(std::move(*outline));
        }
    }
    const auto capture=ink.get();
    if(!op.canvas_owner)throw std::runtime_error("native visual canvas has no author identity");
    tape->actions.emplace_back(OwnedScene::Canvas{std::move(ink),{op.rect[0],op.rect[1],op.rect[2],op.rect[3]},op.canvas_owner,{}});
    tape->actions_changed();
    return capture;
}
} // namespace live

SceneCanvas scene_canvas(const at1::native_ui::CanvasTarget &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset) {
    namespace hud=at1::hud_source;
    if (const auto *p=hud::active_party_canvas) {
        const auto &t=p->ticket;
        const ScenePartyPart part{{t.invocation,t.frame,t.epoch,t.display},p->ordinal,p->card,p->wide_panel};
        return scene_canvas(target,canvas,param_offset,&part);
    }
    // A translated label can replace its source rectangle with a canvas.
    // It still occupies the original ordered slot in the battle party.
    if (const auto *p=hud::active_pair; p && canvas.source_paint && hud::scene_party(p->first.family) && hud::current(*p)) {
        const auto &paint=*canvas.source_paint;
        const auto matches=[&](std::uint64_t xyz,int x,int y) {
            return int(xyz&65535u)==x+live::party_coords::gs_origin_x*live::party_coords::gs_units &&
                int((xyz>>16)&65535u)==y+live::party_coords::gs_origin_y*live::party_coords::gs_units &&
                xyz>>32==paint.depth;
        };
        if (matches(p->first.actual,paint.x0,paint.y0) && matches(p->second.actual,paint.x1,paint.y1)) {
            const auto &v=p->first;
            const ScenePartyPart part{{v.scene_invocation,v.frame,v.epoch,v.display},v.reserved,
                hud::scene_party_card(v.family)};
            return scene_canvas(target,canvas,param_offset,&part);
        }
    }
    return scene_canvas(target,canvas,param_offset,nullptr);
}

SceneCanvas scene_canvas(const at1::native_ui::CanvasTarget &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset, const ScenePartyPart *party) {
    using namespace live;
    struct Observe {
        const ScenePartyPart *part;
        std::optional<PartyPiece> piece;
        ~Observe() { if (part) scene_party_record(*part,piece ? &*piece : nullptr); }
    } observe{party,{}};
    if (!g_gpu.scene_canvas) return {};
    const bool current=SC.target().valid && SC.target().gen && target.color_resource==SC.target().gen->color_resource;
    // The canvas has no Z dependency. An intervening offscreen draw can
    // leave its exact color bank resident without making that bank current.
    // Party geometry still binds to the current ordered group.
    if (!current) {
        if (party || !target.color_resource || !can_resume()) return {};
        if (!saved_colors.empty()) admit_saved_color(target.color_resource);
    }
    auto *bank=surface_target(target.color_resource);
    if (!bank || (!current && !compatible_scale(*bank->gen))) return {};
    auto *gen=demand_chart(*bank->gen);
    const auto logical_w=gen->logical_w,logical_h=gen->logical_h;
    const auto physical_w=std::uint32_t(gen->w),physical_h=std::uint32_t(gen->h);
    const bool wide=gen->widescreen;
    const float scale=gen->x_scale;
    const bool clip=canvas.source_paint && canvas.source_paint->clip_to_surface;
    if (!clip && std::uint32_t(canvas.y)+canvas.height>logical_h) return {};

    // Include partially covered edge samples, and apply the original scissor
    // using the same center test as the surrounding scene draws.
    const auto axis = [](std::uint32_t start, std::uint32_t end, std::uint32_t left, std::uint32_t right,
                         std::uint32_t logical, std::uint32_t physical) {
        const auto floor_sample = std::uint32_t(std::uint64_t(start) * physical / logical);
        const auto ceil_sample = std::uint32_t((std::uint64_t(end) * physical + logical - 1) / logical);
        return std::pair{std::max(floor_sample, scene_edge(std::min(left, logical), physical, logical)),
                         std::min(ceil_sample, scene_edge(std::min(right + 1, logical), physical, logical))};
    };
    auto x = std::uint32_t(canvas.x);
    auto y = std::uint32_t(canvas.y);
    // The full wide scissor includes both side regions. A signed authored
    // origin is only a displacement of this scene's ink, never a bank write.
    std::optional<at1::ui_coordinates::source::CanvasSpan> placement;
    if (canvas.wide_origin && wide && logical_w==640 && logical_h==448 &&
        target.left==0 && target.right>=639 && (*canvas.wide_origin)[1]>=int(target.top) &&
        (*canvas.wide_origin)[1]+int(canvas.height)<=int(target.bottom)+1) {
        const auto origin=*canvas.wide_origin;
        placement=at1::ui_coordinates::source::HorizontalPlacement{
            physical_w,scale,origin[0]-canvas.x}.canvas(canvas.x,canvas.width);
        if(placement) {
            x=placement->logical_x;
            y=std::uint32_t(origin[1]);
        }
    }
    const auto source_width = canvas.width;
    const auto xbounds = [&] {
        if(placement)return std::pair{placement->left,placement->left+placement->width};
        if (scale == ::at1::camera::classic_x_scale) return axis(x,x+source_width,target.left,target.right,logical_w,physical_w);
        const auto left = std::max(x,target.left), right = std::min(x+source_width,target.right+1);
        if (left>=right) return std::pair{0u,0u};
        const auto project = [&](std::uint32_t at) { return scene_project_x(float(at),logical_w,scale); };
        const auto edge = [&](std::uint32_t at) { return projected_sample_start(project(at),physical_w,logical_w); };
        const auto floor_sample = std::uint32_t(std::max(0.0,std::floor(double(project(x))*physical_w/logical_w)));
        const auto ceil_sample = std::uint32_t(std::min(double(physical_w),std::ceil(double(project(x+source_width))*physical_w/logical_w)));
        return std::pair{std::max(floor_sample,edge(target.left)),std::min(ceil_sample,edge(target.right+1))};
    }();
    const auto [x0,x1] = xbounds;
    const auto [y0,y1] = axis(y,y+canvas.height,target.top,target.bottom,logical_h,physical_h);
    if (x1<=x0 || y1<=y0) {
        return {0,0,0,0,logical_w,logical_h,wide,x,y,scale,physical_w,physical_h};
    }
    const auto width=x1-x0, height=y1-y0;
    auto *op=scene_canvas_op(*gen,x0,y0,width,height);
    if (!op) return {};
    op->param=param_offset;
    ::at1::VisualContent content;
    content.add(canvas.width);content.add(canvas.height);content.add(canvas.raster_scale);
    content.add(canvas.glyph_mode);content.add(canvas.glyph_opacity);
    content.bytes(std::as_bytes(std::span(canvas.pixels())));
    if(canvas.tint!=at1::native_ui::neutral_tint)content.add(canvas.tint);
    content.bytes(std::as_bytes(std::span(canvas.glyphs)));
    content.bytes(std::as_bytes(std::span(canvas.chrome)));
    content.add(canvas.ink_opacity);content.add(canvas.ink_rgb);
    if(canvas.ink)for(const auto &glyph:canvas.ink->glyphs) {
        content.add(reinterpret_cast<std::uintptr_t>(glyph.tile.get()));
        content.add(glyph.x);content.add(glyph.y);content.add(glyph.cell_x);content.add(glyph.cell_y);
        content.add(glyph.x0);content.add(glyph.y0);content.add(glyph.x1);content.add(glyph.y1);content.add(glyph.rgba);
    }
    op->canvas_preserve_alpha=target.preserve_alpha;
    content.add(target.preserve_alpha);
    op->canvas_content_key=content.key();
    if (canvas.ink) {
        auto &outlines=LV.canvas_storage.outlines;
        const auto row=param_offset/sizeof(ScenePartyParam);
        if(row>=outlines.size())outlines.resize(row+1);
        outlines[row]={canvas.ink,canvas.ink_rgb | (canvas.ink_opacity<<24)};
    }
    op->canvas_owner=canvas.visual_owner;
    op->picture_layout=authored_scene::layout.load(std::memory_order_acquire);
    if(party) {
        // The native party author supplies the slot; this is not an index
        // inferred from a finished renderer composition.
        if(!op->canvas_owner)op->canvas_owner={at1::native_ui::VisualProducer::party,unsigned(party->card),0};
        op->canvas_owner.part=party->ordinal;
    }
    if (party && canvas.source_paint && !canvas.glyph_mode &&
        target.left==0 && target.right>=logical_w-1 && y>=target.top && y+canvas.height<=target.bottom+1 &&
        (placement || x+source_width<=logical_w)) {
        // The baseline row may already have its own above-party placement.
        // Use that same origin, never the canonical GS write coordinates.
        constexpr auto u=party_coords::gs_units;
        observe.piece=PartyPiece{{int(x)*u,int(y)*u,int(x+source_width)*u,int(y+canvas.height)*u},LV.ops.size()-1};
        observe.piece->canvas=true;
    }
    ++bank->canvases;
    return {x0,y0,width,height,logical_w,logical_h,wide,x,y,scale,physical_w,physical_h};
}

void scene_party_finish(const ScenePartyTicket &ticket, unsigned count) {
    using namespace live;
    for (auto &g:scene_party.groups) if (g.count && ticket==g.ticket) {
        const auto admissible=[&](const Gen *gen) {
            return gen && gen->id==g.gen && gen->widescreen && gen->x_scale<::at1::camera::classic_x_scale &&
                unsigned(gen->w)==g.width && unsigned(gen->h)==g.height && portrait_target(gen)==g.target;
        };
        const auto *bank=surface_target(g.target.color);
        auto *attachment=bank && admissible(bank->gen.get()) ? bank->gen.get() : nullptr;
        // The source closes the authored write batch. Scanout can select
        // the other display bank while these exact writes are still mutable.
        if (g.attachment || count!=g.count || !attachment) g.discard();
        else { g.attachment=attachment; g.end=LV.ops.size(); }
        return;
    }
}

void scene_finish_hud(const at1::hud_source::FrameRoster &hud,bool wide) {
    using namespace live;
    const auto epoch=at1::hud_source::epoch.load(std::memory_order_acquire);
    const auto &t=hud.party.ticket;
    if (wide && hud.party.count && t.epoch==epoch && t.frame==hud.frame)
        scene_party_finish({t.invocation,t.frame,t.epoch,t.display},hud.party.count);
    if (!hud.pointer || hud.pointer->ticket.packet_epoch!=epoch ||
        hud.pointer->ticket.identity.source!=hud.frame) return;

    // The draw bank can be selected for the first time several sources later.
    // Pin its action proof with the original paint, independently of EE progress.
    const auto bind=[&](Gen *gen) {
        if (gen && (gen->pointer_roster.source==hud.frame || gen->dialogue_paint.source==hud.frame))
            gen->pointer_author=hud.pointer;
    };
    for (auto &bank:std::views::values(native_targets)) bind(bank.gen.get());
}

static void scene_commit_party_group(live::PartyRecording &g,bool prepare,std::span<ScenePartyParam> params) {
    using namespace live;
    struct Clear { PartyRecording &g; ~Clear() { g.discard(); } } clear{g};
    if (!prepare || !g.attachment || g.end<=LV.cursor || g.end>LV.ops.size()) return;
    const auto &target=*g.attachment;
    if (target.id!=g.gen || unsigned(target.w)!=g.width || unsigned(target.h)!=g.height ||
        portrait_target(&target)!=g.target) return;
    namespace source=at1::ui_coordinates::source;
    if (!at1::hud_source::enabled.load(std::memory_order_relaxed) ||
        g.ticket.epoch!=at1::hud_source::epoch.load(std::memory_order_acquire) ||
        !at1::window_ui::same_display(g.ticket.display,at1::window_ui::display())) return;

    constexpr int u=source::gs_units;
    int left=std::numeric_limits<int>::max(), right=std::numeric_limits<int>::min();
    constexpr unsigned rail_parts=4;
    // The authenticated source publishes track, fill, and the two frame
    // sprites before the percentage canvas, followed by the cards.
    const bool has_rail=g.count>rail_parts && g.parts[rail_parts].canvas && !g.parts[rail_parts].card &&
        std::ranges::none_of(std::span(g.parts).first(rail_parts),[](const PartyPiece &p) {return p.card || p.canvas;});
    // Independently placed Burst keeps its own panel even when the real
    // window later extends the status-card row into the wider aperture.
    const bool fixed_panel=has_rail && g.parts[rail_parts].wide_panel;
    const auto fixed=[=](unsigned i){return fixed_panel && i<=rail_parts;};
    const auto fill=has_rail && !fixed_panel ? g.parts[1].bounds : source::Rect{};
    int card_right=-65535, rail_right=-65535;
    bool fill_under_card=false;
    const auto visible_y=[](const source::Rect &r) { return r.bottom>0 && r.top<source::height*u; };
    for (unsigned i=0;i<g.count;++i) {
        const auto &p=g.parts[i];
        const auto &r=p.bounds;
        if (fixed(i) || !visible_y(r)) continue;
        left=std::min(left,r.left);
        right=std::max(right,r.right);
        if (has_rail && i<rail_parts) rail_right=std::max(rail_right,r.right);
        if (p.card) {
            card_right=std::max(card_right,r.right);
            fill_under_card |= has_rail && !p.canvas && r.left<=fill.left && fill.right<=r.right &&
                r.top<=fill.top && fill.bottom<=r.bottom;
        }
    }
    if (card_right<=0 || card_right>source::width*u) return;
    // Preserve the party card's authored right inset, but include the Burst
    // extent so a gauge extending further right can limit the entire move.
    const auto x_scale=target.x_scale;
    const auto project = [=](double x) {return ::at1::camera::project_x(x,source::width,x_scale);};
    const auto apron = static_cast<int>(std::min(-::at1::camera::unproject_x(0,source::width,x_scale)*u,
                                               double(INT32_MAX/4)));
    const source::Rect aperture{-apron,0,source::width*u+apron,source::height*u};
    if (left<aperture.left || right>aperture.right) return;
    // A wide battle camera can project the entire fill behind a card. Keep an
    // already exposed fill at its authored origin, or clear the card edge
    // with the whole four-piece rail and include that extent in the dock.
    int rail_dx=0;
    if (!fixed_panel && fill_under_card && fill.right<=card_right) {
        const auto move=(card_right-fill.left+u-1)/u;
        if (rail_right+move*u<=aperture.right) {
            rail_dx=move;
            right=std::max(right,rail_right+move*u);
        }
    }
    constexpr auto policy=at1::ui_layout::battle_party;
    if (policy.anchor==at1::ui_layout::SceneAnchor::authored) return;
    // Widen the original right margin. Keep the vertical positions the
    // battle UI supplies when the party expands, collapses, or changes focus.
    const int inset=source::width*u-card_right+policy.extra_inset16;
    const int dx=std::max(0,aperture.right-right-inset)/(2*u)*2;
    if (!dx && !rail_dx) return;
    const auto placement_for=[=](unsigned i) {
        return source::HorizontalPlacement{g.width,x_scale,dx+(i<rail_parts ? rail_dx : 0)};
    };
    std::array<SceneCanvasX,kScenePartyParts> edits{};
    std::size_t last_op=LV.cursor,last_vertex=0;
    const auto owns=[&](const LOp &o,LOp::Kind kind) {return o.kind==kind && o.g==&target;};
    for (unsigned i=0;i<g.count;++i) {
        const auto &member=g.parts[i];
        if (member.op<last_op || member.op>=g.end) return;
        const auto &op=LV.ops[member.op];
        const auto &r=member.bounds;
        last_op=member.op;
        if (fixed(i) || !visible_y(r)) continue;
        if (member.canvas) {
            if (!owns(op,LOp::SceneCanvas) || op.param%sizeof(ScenePartyParam) ||
                op.param/sizeof(ScenePartyParam)>=params.size()) return;
            const auto &p=params[op.param/sizeof(ScenePartyParam)];
            if (p[11]!=g.target.color_format || (p[13]!=0 && p[13]!=8) ||
                p[17]!=source::width || p[18]!=source::height || p[23]!=scene_x_projection(x_scale) || p[24]!=0 || p[27]!=1 ||
                p[19]!=op.rect[0] || p[20]!=op.rect[1] || p[21]!=op.rect[2] || p[22]!=op.rect[3] ||
                p[25]!=unsigned(r.left/u) || p[26]!=unsigned(r.top/u) ||
                p[4]!=unsigned((r.right-r.left)/u) || p[5]!=unsigned((r.bottom-r.top)/u)) return;
            const auto x=scene_canvas_x(r.left/u+dx,unsigned((r.right-r.left)/u),g.width,x_scale);
            if (!x) return;
            edits[i]=*x;
        } else {
            if (!owns(op,LOp::Draw) || op.src ||
                (op.destination_snapshot && member.copy==no_party_field) ||
                member.run!=op.run || member.run>=LV.runs.size() ||
                member.vertex<last_vertex || member.vertex+6>LV.vertices.size()) return;
            const auto &run=LV.runs[member.run];
            if (member.vertex<run.first_vertex || member.vertex+6>std::size_t(run.first_vertex)+run.vertices ||
                run.scissor[0] || run.scissor[2]!=g.width) return;
            if (member.phase!=no_party_field) {
                if (member.phase<6 || member.phase>=LV.setups.size() || LV.setups.size()-member.phase<=3 ||
                    LV.setups[member.phase]!=1 || LV.setups[member.phase+3]!=scene_x_projection(x_scale)) return;
                for (unsigned k=0;k<6;++k) if (std::size_t(LV.vertices[member.vertex+k].si)*kHwSetup+raster_word::chart+5!=member.phase) return;
            }
            if (member.copy!=no_party_field) {
                // Destination-dependent labels and bars read only their
                // immediately preceding same-surface snapshot. Move the
                // snapshot with the sprite so the blend sees its new pixels.
                if (member.copy<LV.cursor || member.copy+1!=member.op ||
                    !owns(LV.ops[member.copy],LOp::Copy) ||
                    LV.ops[member.copy].after!=op.after) return;
                const auto x=placement_for(i).snapshot(project(std::floor(r.left/double(u))),
                    project(std::ceil(r.left/double(u))+(r.right-r.left)/double(u)));
                if (!x) return;
                edits[i]={x->left,x->width,0};
            }
            last_vertex=member.vertex+6;
        }
    }
    // Validate every handle before changing one: all operations retain their
    // original command position, and shared uniforms keep the canonical lanes.
    for (unsigned i=0;i<g.count;++i) {
        const auto &member=g.parts[i];
        if (fixed(i) || !visible_y(member.bounds)) continue;
        const auto &e=edits[i];
        if (member.canvas) {
            auto &op=LV.ops[member.op];
            auto &p=params[op.param/sizeof(ScenePartyParam)];
            scene_canvas_apply_x(op,p,e);
        } else {
            const auto placement=placement_for(i);
            const auto projected=placement.projected_delta();
            for (unsigned k=0;k<6;++k) LV.vertices[member.vertex+k].x+=projected;
            if (member.phase!=no_party_field) {
                const auto phase=placement.phase();
                LV.setups[member.phase]=phase.offset;
                LV.setups[member.phase+3]=phase.projection;
            }
            if (member.copy!=no_party_field) {
                auto &copy=LV.ops[member.copy];
                copy.rect[0]=e.left;
                copy.rect[2]=e.width;
            }
        }
    }
}

void scene_commit_party(bool prepare,std::span<ScenePartyParam> params) {
    auto &owner=live::scene_party;
    if(owner.closed) return;
    owner.closed=true;
    for(auto &g:owner.groups) if(g.count) scene_commit_party_group(g,prepare,params);
}

void scene_prepare(std::span<ScenePartyParam> params) {
    using namespace live;
    scene_dialogue_cancel();
    if(!LV.prepared) {LV.encoded_work=false;LV.source_raster_uploaded=false;}
    LV.prepared=true;
    if(!LV.vertices.empty() || !LV.setups.empty() || scene_pending()) {
        scene_portrait_close(true);
        scene_commit_party(true,params);
    }
}
} // namespace ps2::renderer::gpu::hw
