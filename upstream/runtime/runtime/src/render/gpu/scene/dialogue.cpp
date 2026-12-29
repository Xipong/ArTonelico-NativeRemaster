// Portrait retention and authored dialogue composition.
#include "source.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

SceneTarget *scene_portrait_owner(const PortraitGroup &g) {
    auto *bank=surface_target(g.target.color);
    if(!bank || bank->gen->id!=g.gen || g.target!=portrait_target(bank->gen.get()) ||
       (bank!=SC.writer && !bank->awaiting_source && !bank->non_movie_source))return nullptr;
    return bank;
}

void scene_portrait_record(const ScenePortrait &ticket, const PortraitPiece *piece) {
    using namespace at1;
    auto &p = scene_portraits;
    const auto &source = ticket.source;
    const auto &id = source.portrait;
    if (!id.invocation || !source.epoch || source.epoch < p.epoch) return;
    if (source.epoch > p.epoch) {
        scene_portrait_discard(PortraitDiscard::All);
        p.epoch = source.epoch;
        p.newest = 0;
    }
    const unsigned total = source.reserved / 2;
    const bool valid = piece && !p.closed && SC.on && SC.target().valid && SC.target().gen && SC.chart().widescreen && SC.chart().logical_w == 640 &&
        SC.chart().x_scale<::at1::camera::classic_x_scale &&
        hud_source::portrait_family(source.family) && hud_source::valid(source) &&
        id.portrait_count && id.portrait_count < total && id.ordinal < total;
    for (auto &g : p.groups) {
        if (!g.count || g.source.portrait.invocation != id.invocation) continue;
        if (!valid || g.seal != kNoPortraitField || g.retained() || g.recording != p.recording || g.gen != SC.target().gen->id ||
            g.target != portrait_target() || !hud_source::same_owner(g.source, source) ||
            g.source.reserved != source.reserved || g.source.portrait.portrait_count != id.portrait_count || id.ordinal != g.count) {
            g.count = 0; // never restart this invocation from a repeated Begin
            return;
        }
        g.pieces[g.count++] = *piece;
        return;
    }
    // The source serial is monotonic within an epoch. Remember even a missed
    // Begin or budget refusal so replay cannot reopen it after an upload.
    if (id.invocation <= p.newest) return;
    p.newest = id.invocation;
    if (!valid || id.ordinal) return;
    for (auto &g : p.groups) if (!g.count) {
        g.source = source;
        g.recording = p.recording;
        g.gen = SC.target().gen->id;
        g.target = portrait_target();
        g.count = 1;
        g.seal = kNoPortraitField;
        g.pieces[0] = *piece;
        return;
    }
}

// Geometry edits belong exclusively to the renderer. Validate against the
// display observed at this admission, then edit only the matching target.
static bool scene_portrait_commit(const PortraitGroup &g,const at1::ui_coordinates::DisplayMetrics &display) {
    using namespace at1;
    const auto &source = g.source;
    if (!g.count || g.count != source.reserved / 2 || g.recording != scene_portraits.recording ||
        !hud_source::enabled.load(std::memory_order_relaxed) || source.epoch != hud_source::epoch.load(std::memory_order_acquire) ||
        !window_ui::same_display(source.display,display) || !SC.on) return false;
    // An exact queued copy owns its original wide Gen and projection;
    // SC may already describe the next source at a different extent.
    if(g.seal==kNoPortraitField) {
        const auto *owner=scene_portrait_owner(g);
        if(!owner || !owner->gen->widescreen || owner->gen->logical_w!=640)return false;
    }
    std::size_t last_vertex = 0, last_draw = LV.cursor;
    bool valid = true;
    for (unsigned i = 0; i < g.count && valid; ++i) {
        const auto &h = g.pieces[i];
        valid = h.vertex >= last_vertex && h.vertex + h.x.size() <= LV.vertices.size() &&
            h.run < LV.runs.size() && h.draw >= last_draw && h.draw < LV.ops.size();
        if (!valid) break;
        const auto owns = [&g](const LOp &op, LOp::Kind kind) { return op.kind == kind && op.g && op.g->id == g.gen; };
        const auto &draw = LV.ops[h.draw];
        const auto &run = LV.runs[h.run];
        valid = owns(draw, LOp::Draw) && (!draw.src || draw.src == draw.g) &&
            h.run == draw.run && h.vertex >= run.first_vertex &&
            h.vertex + h.x.size() <= std::size_t(run.first_vertex) + run.vertices;
        if (g.seal != kNoPortraitField)
            valid &= g.seal > h.draw && g.seal < LV.ops.size() && owns(LV.ops[g.seal], LOp::SceneSeal);
        if (h.phase != kNoPortraitField) {
            valid &= h.phase < LV.setups.size() && LV.setups[h.phase] == 1u;
            for (unsigned k = 0; k < h.x.size(); ++k)
                valid &= std::size_t(LV.vertices[h.vertex+k].si&0x3fffffffu)*kHwSetup+raster_word::chart+5 == h.phase;
        }
        if (h.copy != kNoPortraitField) {
            if (h.copy < last_draw || h.copy + 1 != h.draw) { valid=false; break; }
            const auto &copy=LV.ops[h.copy];
            const bool ordered_destination=!draw.src && copy.after==draw.after &&
                draw.destination_snapshot &&
                (copy.copy_color || copy.copy_exact_depth);
            valid &= owns(copy,LOp::Copy) && (draw.src==draw.g || ordered_destination);
        }
        last_vertex = h.vertex + h.x.size();
        last_draw = h.draw;
    }
    if (!valid) return false;
    const auto side=source.family==hud_source::Family::portrait_left ? 1u : 2u;
    auto &generation=*LV.ops[g.pieces[0].draw].g;
    generation.portrait_paint[side-1]={{source.portrait.invocation,source.frame,source.epoch,side},source.display};
    for (unsigned i = 0; i < g.count; ++i) {
        const auto &h = g.pieces[i];
        if (h.copy != kNoPortraitField && !h.copy_rect[2]) {
            LV.ops[h.copy].kind=LOp::Absorbed;
            LV.ops[h.draw].kind=LOp::Absorbed;
            continue;
        }
        for (unsigned k = 0; k < h.x.size(); ++k) LV.vertices[h.vertex+k].x = h.x[k];
        if (h.phase != kNoPortraitField) LV.setups[h.phase]=h.sampling_phase;
        if (h.copy != kNoPortraitField) std::copy(h.copy_rect.begin(), h.copy_rect.end(), LV.ops[h.copy].rect);
    }
    return true;
}

void scene_portrait_close(bool prepare) {
    using namespace at1;
    auto &p=scene_portraits;
    if (p.closed)return;
    p.closed=true;
    if (prepare && std::any_of(p.groups.begin(),p.groups.end(),[](const auto &g){return g.count;})) {
        const auto display=window_ui::display();
        for (const auto &g:p.groups) scene_portrait_commit(g,display);
    }
    scene_portrait_discard(PortraitDiscard::All);
}

// Both authenticated story loops emit the portrait before its dialogue.
// Commit the earlier exact group, or accept its commit on this same color
// generation if an unrelated upload already prepared it.
static bool scene_portrait_for_dialogue(at1::dialogue_scene::PortraitLink link,std::size_t before) {
    using namespace at1;
    if (!link || !SC.target().gen)return false;
    const auto display=window_ui::display();
    if (!hud_source::enabled.load(std::memory_order_relaxed) ||
        hud_source::epoch.load(std::memory_order_relaxed)!=link.epoch)return false;
    const auto &paint=SC.target().gen->portrait_paint[link.side-1];
    if (paint.link==link && window_ui::same_display(paint.display,display))return true;
    const auto family=link.side==1 ? hud_source::Family::portrait_left : hud_source::Family::portrait_right;
    if (scene_portraits.closed)return false;
    for (auto &g:scene_portraits.groups) {
        if (g.count && g.gen==SC.target().gen->id && g.source.family==family && g.source.frame==link.source &&
            g.source.epoch==link.epoch && g.source.portrait.invocation==link.invocation &&
            g.pieces[g.count-1].draw<before && scene_portrait_commit(g,display)) {
            g.count=0;
            return true;
        }
    }
    return false;
}
} // namespace live

bool scene_dialogue_begin(const at1::dialogue_scene::Ticket &ticket) {
    using namespace live;
    if (scene_dialogue.bank) {scene_dialogue={};return false;}
    if (!ticket.source || !ticket.serial || !ticket.slot || !SC.on || !SC.target().valid || !SC.target().gen)return false;
    demand_chart(*SC.target().gen);
    if (!SC.chart().widescreen || SC.chart().x_scale!=ticket.x_scale || SC.chart().logical_w!=at1::ui_coordinates::source::width ||
        SC.chart().logical_h!=at1::ui_coordinates::source::height || !ticket.shift().value_or(0))
        return false;
    scene_dialogue={ticket,SC.target().gen->id,LV.ops.size(),LV.runs.size(),LV.vertices.size()};
    SC.target().gen->dialogue_paint={};
    return true;
}

void scene_dialogue_cancel() {scene_dialogue={};}

void scene_dialogue_retire() {
    using namespace live;
    scene_dialogue_cancel();
    for (auto &bank:std::views::values(native_targets))
        if (bank.gen) bank.gen->dialogue_paint={};
}

at1::dialogue_scene::Receipt scene_dialogue_selected() {
    using namespace live;
    if (!SC.selection || !SC.selection->widescreen || !SC.non_movie_source) return {};
    auto paint=SC.selection->dialogue_paint;
    if (!paint || paint.generation!=SC.selection->id || paint.x_scale!=SC.selection->x_scale ||
        paint.source>SC.source_frame) return {};
    paint.scanout=SC.source_frame;
    return paint;
}

at1::dialogue_scene::Receipt scene_dialogue_end(const at1::dialogue_scene::Ticket &ticket,
        std::span<ScenePartyParam> params, bool empty_body) {
    using namespace live;
    constexpr auto width=at1::ui_coordinates::source::width;
    constexpr auto height=at1::ui_coordinates::source::height;
    const auto captured=std::exchange(scene_dialogue,{});
    if (!captured.bank || captured.ticket!=ticket || !SC.on || !SC.target().valid || !SC.target().gen ||
        SC.chart().x_scale!=ticket.x_scale || !SC.chart().widescreen || LV.cursor>captured.first ||
        captured.first>=LV.ops.size() || captured.first_run>LV.runs.size() ||
        captured.first_vertex>LV.vertices.size()) return {};
    auto first=captured.first;
    if (SC.target().gen->id!=captured.bank) {
        // A previous source may still own the immutable color. Its one
        // leading full-color detach is outside the balloon's operations.
        const auto &fork=LV.ops[first++];
        if (fork.kind!=LOp::SceneFork || fork.g!=SC.target().gen.get() || !fork.src ||
            fork.src->id!=captured.bank || fork.src->x_scale!=ticket.x_scale ||
            fork.src->w!=fork.g->w || fork.src->h!=fork.g->h) return {};
    }
    const bool actor_tip=ticket.actor_tip;
    // The actor plan can move the tip independently. Its exact source draw
    // must be present before any vertex, copy or Canvas is relocated.
    if (actor_tip && (captured.actor_tips!=1 || captured.actor_tip_first<captured.first_vertex ||
        captured.actor_tip_first+6>LV.vertices.size())) return {};
    const auto shifted=ticket.shift();
    if (!shifted || !*shifted)return {};
    const int dx=*shifted;
    const at1::ui_coordinates::source::HorizontalPlacement placement{SC.chart().width,ticket.x_scale,dx};
    const float projected=placement.projected_delta();
    const auto same_bank=[&](const LOp &op) {return op.g==SC.target().gen.get();};
    auto &bounds=ticket.placement.baseline;
    auto next_run=captured.first_run,next_vertex=captured.first_vertex;
    constexpr unsigned max_chrome_runs=64, max_vertices=4096;
    if (LV.vertices.size()-captured.first_vertex>max_vertices || LV.runs.size()-captured.first_run>max_chrome_runs)
        return {};
    std::array<DialogueHorizontalEdit,max_chrome_runs> canvases{};
    std::array<DialogueHorizontalEdit,max_chrome_runs> copies{};
    std::array<std::pair<std::size_t,int>,max_chrome_runs> phases{};
    unsigned count=0, copy_count=0, phase_count=0;
    std::size_t snapshot=LV.ops.size();
    bool has_draw=false;
    for (auto i=first;i<LV.ops.size();++i) {
        const auto &op=LV.ops[i];
        if (!same_bank(op) || op.clear_color || op.clear_depth || op.backdrop ||
            op.src) return {};
        if (op.kind==LOp::Copy) {
            if (snapshot!=LV.ops.size() || copy_count==copies.size() || !op.copy_color || op.copy_exact_depth)
                return {};
            snapshot=i;
            continue;
        }
        const bool has_snapshot=snapshot!=LV.ops.size();
        if (op.kind==LOp::Draw) {
            if (op.run!=next_run || next_run>=LV.runs.size() ||
                (has_snapshot && snapshot+1!=i) || (op.destination_snapshot && !has_snapshot)) return {};
            const auto &run=LV.runs[next_run++];
            if (run.first_vertex!=next_vertex || !run.vertices || run.vertices>LV.vertices.size()-next_vertex ||
                run.look.zwrite || run.look.ztest || run.scissor[0] || run.scissor[2]!=SC.chart().width ||
                run.snapshot_afail)return {};
            const auto si=LV.vertices[next_vertex].si&0x3fffffffu;
            const bool has_tip=actor_tip && captured.actor_tip_first>=next_vertex &&
                captured.actor_tip_first<next_vertex+run.vertices;
            if (has_tip && (run.vertices!=6 || captured.actor_tip_first!=next_vertex || run.shapes!=1))return {};
            const int shift=has_tip ? ticket.tip_dx : dx;
            if (std::size_t(si)*kHwSetup+kHwSetup>LV.setups.size())return {};
            const auto *setup=LV.setups.data()+std::size_t(si)*kHwSetup;
            const bool phase=(setup[raster_word::source_flags]&64u)!=0;
            if (phase) {
                const auto field=std::size_t(si)*kHwSetup+raster_word::chart+5;
                if (setup[raster_word::chart+5]!=1u || setup[raster_word::chart+4]!=SC.chart().width ||
                    setup[raster_word::projection]!=scene_x_projection(ticket.x_scale) ||
                    (phase_count && phases[phase_count-1].first>=field))return {};
                phases[phase_count++]={field,shift};
            }
            float xlo=std::numeric_limits<float>::infinity(), xhi=-xlo;
            for (auto v=next_vertex;v<next_vertex+run.vertices;++v) {
                const auto &point=LV.vertices[v];
                // The scene vertices are already projected. A conservative
                // one-source-pixel raster pad covers sprite grid rounding.
                if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
                    point.x<scene_project_x(float(bounds.left-1)) ||
                    point.x>scene_project_x(float(bounds.right+1)) ||
                    point.y<float(bounds.top-1) || point.y>float(bounds.bottom+1) ||
                    (point.si&0x3fffffffu)!=si) return {};
                xlo=std::min(xlo,point.x);
                xhi=std::max(xhi,point.x);
            }
            if (has_snapshot) {
                const auto &copy=LV.ops[snapshot];
                const auto original=at1::ui_coordinates::source::HorizontalPlacement{SC.chart().width,ticket.x_scale,0}.snapshot(xlo,xhi);
                const auto moved=at1::ui_coordinates::source::HorizontalPlacement{SC.chart().width,ticket.x_scale,shift}.snapshot(xlo,xhi);
                if (run.shapes!=1 || !original || !moved || copy.rect[0]!=original->left || copy.rect[2]!=original->width)
                    return {};
                copies[copy_count++]={snapshot,{moved->left,moved->width,0}};
                snapshot=LV.ops.size();
            }
            next_vertex+=run.vertices;
            has_draw=true;
        } else if (op.kind==LOp::SceneCanvas) {
            if (has_snapshot || count==canvases.size() || op.param%sizeof(ScenePartyParam) ||
                op.param/sizeof(ScenePartyParam)>=params.size()) return {};
            const auto &p=params[op.param/sizeof(ScenePartyParam)];
            if (p[11]!=SC.target().gen->surface_layout.color_format ||
                (p[13]!=0 && p[13]!=2 && p[13]!=4 && p[13]!=6 && p[13]!=8 && p[13]!=9) || p[7]!=0 ||
                p[8]<width-1 || p[17]!=width || p[18]!=height ||
                p[23]!=scene_x_projection(ticket.x_scale) || p[24]!=0 || p[27]!=1 ||
                p[19]!=op.rect[0] || p[20]!=op.rect[1] || p[21]!=op.rect[2] || p[22]!=op.rect[3] ||
                p[25]<unsigned(bounds.left) || p[25]+p[4]>unsigned(bounds.right) ||
                p[26]<unsigned(bounds.top) || p[26]+p[5]>unsigned(bounds.bottom) ||
                p[26]<p[9] || p[26]+p[5]>p[10]+1) return {};
            const auto edit=placement.canvas(int(p[25]),p[4]);
            if (!edit)return {};
            canvases[count++]={i,*edit};
        } else return {}; // feedback, DMA, copies or another owner interrupt the group
    }
    // The source glyph journal can complete without emitting body ink.
    // Any name Canvas still belongs to the validated chrome scope above.
    if (!has_draw || (!empty_body && !count) || snapshot!=LV.ops.size() ||
        next_run!=LV.runs.size() || next_vertex!=LV.vertices.size())return {};

    if (ticket.portrait && (ticket.portrait.source!=ticket.source ||
        !scene_portrait_for_dialogue(ticket.portrait,captured.first)))return {};

    // Only native draw space changes. Canonical raster vertices and
    // parameters [0..16] remain at the original source coordinate and clip.
    for (auto i=captured.first_vertex;i<next_vertex;++i) {
        const bool tip=actor_tip && i>=captured.actor_tip_first && i<captured.actor_tip_first+6;
        LV.vertices[i].x+=tip ? ticket.x_scale*ticket.tip_dx : projected;
    }
    for (unsigned i=0;i<copy_count;++i) {
        const auto &edit=copies[i];
        auto &rect=LV.ops[edit.op].rect;
        rect[0]=edit.x.left; rect[2]=edit.x.width;
    }
    for (unsigned i=0;i<phase_count;++i) {
        const auto [field,shift]=phases[i];
        const auto phase=at1::ui_coordinates::source::HorizontalPlacement{SC.chart().width,ticket.x_scale,shift}.phase();
        LV.setups[field]=phase.offset;
        LV.setups[field+3]=phase.projection;
    }
    for (unsigned i=0;i<count;++i) {
        const auto &edit=canvases[i];
        auto &op=LV.ops[edit.op];
        auto &p=params[op.param/sizeof(ScenePartyParam)];
        scene_canvas_apply_x(op,p,edit.x);
    }
    SC.target().gen->dialogue_paint={ticket.source,ticket.serial,ticket.slot,dx,ticket.x_scale,SC.target().gen->id};
    return SC.target().gen->dialogue_paint;
}
} // namespace ps2::renderer::gpu::hw
