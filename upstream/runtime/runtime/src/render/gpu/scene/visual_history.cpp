// Retained visual history and source raster preparation.
#include "history.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {
namespace local {

static bool held_field_material(const OwnedScene::Draw &draw,std::span<const Vtx> vertices,
        const OwnedScene &tape,scene_snapshot_batch::Rect box) {
    // Optional Interlock compilation can fail after layout preparation. The
    // ordinary snapshot recorder remains available without Field scratch.
    if(!g_gpu.field_ordered && !g_gpu.field_gather)return false;
    const auto &words=tape.setup_for(draw);
    if (!draw.destination || draw.self_source || draw.source || draw.material || ((words[0]&2u) && !draw.texture) || draw.run.shapes!=1 ||
        words[raster_word::attachment] || !std::ranges::all_of(vertices,[](const Vtx &v) {
            return std::isfinite(v.x) && std::isfinite(v.y);
        })) return false;
    // Held source actions sample the exact material. Only
    // plain materials enter the shared field gather; special charts keep
    // their ordinary ordered painter path.
    if(words[raster_word::source_flags])return false;
    if (!field_capture_material(draw.run,words.data())) return false;
    if (vertices.size()==3) return true;
    if (vertices.size()!=6) return false;
    // One scratch lane per shape: two triangles may share a lane only on
    // a proven rectangle with a common, exclusively owned raster edge.
    const auto same=[](const Vtx &a,const Vtx &b) { return a.x==b.x && a.y==b.y; };
    const auto &a=vertices[0], &b=vertices[1], &c=vertices[2], &d=vertices[4];
    if (!(a.x<b.x && a.y<c.y && a.y==b.y && a.x==c.x && d.x==b.x && d.y==c.y &&
        same(b,vertices[3]) && same(c,vertices[5]))) return false;
    const auto physical=[&](const Vtx &v) {
        return scene_snapshot_batch::Point{double(v.x)*tape.width/tape.logical_w,double(v.y)*tape.height/tape.logical_h};
    };
    const auto tl=physical(a), tr=physical(b), bl=physical(c), br=physical(d);
    const bool inside=tl.x>1 && tl.y>1 && br.x<double(tape.width)-1 && br.y<double(tape.height)-1;
    return scene_snapshot_batch::disjoint({box,{tl,tr,bl},inside},{box,{tr,br,bl},inside});
}

std::vector<HeldFieldWave> plan_held_fields(std::span<const OwnedScene::Action> actions,
        std::span<const HeldFieldWave::Box> sampled,std::span<const std::uint8_t> admitted,
        bool transient,bool ordered,std::size_t split) {
    // Interlock never allocates per-shape samples or loops over a fold stack.
    // One contiguous run can share its read-only D32 and publish depth once.
    // Keep a bounded set of publication regions instead of a fold rectangle.
    // Intervening scene commands still end the run.
    const unsigned max_stack=ordered ? std::numeric_limits<unsigned>::max() : transient ? field_batch_max : 128;
    const auto max_samples=ordered ? std::numeric_limits<std::uint64_t>::max() : field_sample_bytes/8;
    std::vector<HeldFieldWave> waves;
    for (std::size_t i=0,n=0;i<actions.size();) {
        const auto *draw=std::get_if<OwnedScene::Draw>(&actions[i]);
        if (!draw) {
            ++i;
            continue;
        }
        HeldFieldWave::Box bounds{}, accepted{};
        scene_snapshot_batch::DisjointRects publication;
        std::uint64_t pixels=0, accepted_pixels=0;
        unsigned members=0;
        for (unsigned j=0;j<max_stack && i+j<actions.size();++j) {
            if(j && i+j==split)break;
            const auto *next=std::get_if<OwnedScene::Draw>(&actions[i+j]);
            if (!next) break;
            const auto box=sampled[n+j];
            if (!box.area() || box.area()>max_samples-pixels || !admitted[n+j]) break;
            if (ordered) {
                // A ninth isolated region requires extra pixels. Only
                // search for a padded pair if earlier draws overlap enough
                // to leave room in the admitted raster area.
                // A failed admission ends this run. The accepted prefix
                // already owns its bounds and size, so there is no rollback.
                if (!publication.try_include(box)) {
                    if (publication.area()>=pixels) break;
                    publication.include(box);
                }
                if (publication.area()>pixels+box.area()) break;
            }
            pixels+=box.area(); bounds=scene_snapshot_batch::unite(bounds,box);
            // Do not make a large resolve pass for a sparse union or scan
            // substantially more shape entries than the gather rasterizes.
            if (ordered || (j>=3 && bounds.area()<=pixels && bounds.area()*(j+1)<=pixels*8)) {
                members=j+1; accepted_pixels=pixels; accepted=bounds;
            }
        }
        if (!members) { ++i; ++n; continue; }
        auto &dest=ordered || transient || waves.empty() || accepted_pixels>max_samples-waves.back().pixels
            ? waves.emplace_back() : waves.back();
        dest.batches.push_back({i,n,dest.size(),members,dest.pixels,accepted,{}});
        dest.pixels+=accepted_pixels;
        i+=members; n+=members;
    }
    return waves;
}
} // namespace local

OwnedScene::Buffer upload_scene_range(At1VkDevice device,std::span<const std::byte> data,At1VkBufferUsage usage) {
    auto d=At1VkBufferDescriptor{};
    d.usage=usage|At1VkBufferUsage_TransferDst;
    d.size=data.size_bytes();
    const auto buffer=OwnedScene::Buffer(at1VkDeviceCreateBuffer(device,&d),at1VkBufferRelease);
    // Published geometry can be drawn by a different encoder even if its
    // first recorder is abandoned. The queued upload owns its immutable bytes.
    if (!buffer || !at1VkUploadBuffer(device,buffer.get(),0,data.data(),data.size_bytes()))return {};
    return buffer;
}

// The roster owns each surviving entry throughout the merge. Sort only
// references, then acquire the scene's leases once at their final positions.
struct RetiredAction {
    std::size_t ordinal;
    std::variant<const OwnedScene::World *,const OwnedScene::Canvas *> source;

    OwnedScene::Action copy() const {
        return std::visit([](const auto *value) -> OwnedScene::Action {
            auto result=*value;
            result.authored=false;
            return result;
        },source);
    }
};

// Retired owners keep their old insertion ordinal in the new composition.
// Equal ordinals insert before earlier entries at the same position. Merge
// in source order so replacing a room never shifts the live tape per owner.
static void insert_retired_actions(std::vector<OwnedScene::Action> &actions,
        std::vector<RetiredAction> &retired) {
    if(retired.empty())return;
    if(retired.size()==1) {
        const auto &item=retired.front();
        actions.insert(actions.begin()+std::min(item.ordinal,actions.size()),item.copy());
        return;
    }
    std::ranges::stable_sort(retired,{},&RetiredAction::ordinal);
    using Action=OwnedScene::Action;
    std::vector<Action> merged;
    const auto total=actions.size()+retired.size();
    merged.reserve(total);
    auto live=actions.begin();
    std::vector<const RetiredAction *> pending;
    const auto emit_until=[&](std::size_t ordinal) {
        while(!pending.empty() && merged.size()<ordinal) {
            merged.push_back(pending.back()->copy());
            pending.pop_back();
        }
        const auto count=std::min(std::size_t(actions.end()-live),ordinal-merged.size());
        merged.insert(merged.end(),std::make_move_iterator(live),std::make_move_iterator(live+count));
        live+=count;
    };
    for(const auto &action:retired) {
        emit_until(action.ordinal);
        pending.push_back(&action);
    }
    emit_until(total);
    actions=std::move(merged);
}

std::shared_ptr<const OwnedScene::CanvasEvents> OwnedScene::canvas_event(
        const std::shared_ptr<const CanvasEvents> &prior,std::shared_ptr<const HeldCanvasInk> ink,
        scene_snapshot_batch::Rect bounds,std::int64_t game_ns) {
    const auto same=[](const CanvasEvent &a,const CanvasEvent &b) {
        if(bool(a.ink)!=bool(b.ink))return false;
        return !a.ink || (a.ink->content_key==b.ink->content_key &&
            a.bounds.x==b.bounds.x && a.bounds.y==b.bounds.y && a.bounds.w==b.bounds.w && a.bounds.h==b.bounds.h);
    };
    const CanvasEvent next{game_ns,std::move(ink),bounds};
    std::size_t first=0;
    if(prior)while(first+1<prior->size() && (*prior)[first+1].activation_ns<=game_ns-visual_history_ns)++first;
    const bool changed=!prior || prior->empty() || !same(prior->back(),next);
    if(!changed && !first)return prior;
    auto events=std::make_shared<CanvasEvents>();
    if(prior)events->assign(prior->begin()+first,prior->end());
    if(changed) {
        if(!events->empty() && events->back().activation_ns==game_ns)events->back()=next;
        else events->push_back(next);
    }
    return std::shared_ptr<const CanvasEvents>(std::move(events));
}

void OwnedScene::publish_events(std::int64_t game_ns) {
    if(game_ns<0)throw std::runtime_error("Visual owner publication has no game time");
    // The marker schedules the visual roster. The ordered source tape
    // retains its own authored time for fixed output and later readbacks.
    events_published=true;
    // A captured Screen opening starts with the moving list. Its endpoint
    // belongs to this display-bank publication, not the earlier EE draw time.
    if(!actions.empty())if(const auto *first=std::get_if<Draw>(&actions.front());
        first && first->run.effect && first->run.effect->geometry->slide)source_time_ns=game_ns;
    // Chart changes retire the roster. Resource changes within a chart are
    // exact-time owner events and retain the resources needed by the clock.
    const auto next_chart=chart();
    const bool resumes=bool(std::exchange(LV.visual_roster_end,std::nullopt));
    const bool continuing=LV.visual_roster_chart==next_chart && LV.visual_roster_revision;
    if (LV.visual_roster_chart!=next_chart) {
        LV.clear_visual_roster();LV.canvas_roster.clear();LV.visual_roster_chart=next_chart;
    }
    const auto revision=roster_revision=++LV.visual_roster_revision;
    const auto same_resource=[](const WorldInstance &a,const WorldInstance &b) {
        const auto &x=a.source.object;const auto &y=b.source.object;
        // Ordered vertex equivalence shares the base mesh independently of
        // the immutable normal-history stream selected by this publication.
        return a.mesh==b.mesh && a.skin_prefix==b.skin_prefix && a.material==b.material &&
            // The selected draw supplies raster placement independently
            // of interpolated pose. A new origin can reuse every material.
            a.texture==b.texture && a.source.xy_offset==b.source.xy_offset && a.scissor==b.scissor &&
            a.source.width==b.source.width && a.source.height==b.source.height &&
            a.source.room_visibility==b.source.room_visibility && a.source.room_member==b.source.room_member &&
            x.actor_local_revision==y.actor_local_revision &&
            a.sampled_surface.resource==b.sampled_surface.resource &&
            a.sampled_surface.generation==b.sampled_surface.generation && x.prim==y.prim && x.space==y.space &&
            ((!x.program && !y.program) || (x.program && y.program && x.program->program==y.program->program));
    };
    std::size_t seen_worlds=0;
    auto &next_order=LV.visual_order_next;
    next_order.clear();
    for(std::size_t i=0;i<actions.size();++i) if(auto *world=std::get_if<World>(&actions[i])) {
        const auto &object=world->object->source.object;
        const decltype(LV.visual_roster)::key_type key{object.lifetime,object.instance};
        auto *prior=next_order.size()<LV.visual_order.size() ? LV.visual_order[next_order.size()] : nullptr;
        if(!prior || prior->first!=key) {
            const auto found=LV.visual_roster.find(key);
            prior=found==LV.visual_roster.end() ? nullptr : &*found;
        }
        const bool known=prior!=nullptr;
        if(!known || prior->second.seen!=revision)++seen_worlds;
        const bool new_birth=known && object.birth_time.epoch &&
            object.birth_time.time_ns>=0 &&
            (object.birth_time.epoch!=prior->second.world.lifetime->epoch ||
             object.birth_time.time_ns>prior->second.world.lifetime->born_ns);
        const bool same_lifetime=!resumes && known && !new_birth &&
            (prior->second.world.lifetime->retirement()>game_ns ||
             prior->second.world.lifetime->explicit_retirement);
        auto since=game_ns;
        if(!same_lifetime) {
            world->initialize_lifetime();
            // A local part or a freshly resumed roster joins at this
            // publication, even when its guest registration predates it.
            if((resumes || (object.actor_local_revision && continuing)) && world->lifetime->born_ns<game_ns) {
                const auto &life=*world->lifetime;
                world->lifetime=std::make_shared<WorldLifetime>(life.epoch,game_ns,
                    life.retirement(),false,life.explicit_retirement);
            }
            world->resources.reset();
            world->prior_memberships.reset();
            // An owner can return within the clock's history.
            // Retain its earlier non-overlapping interval and chart, rather
            // than rewriting the previous birth/death into the new one.
            if((resumes || object.actor_local_revision) && known) {
                const auto &previous=prior->second.world;
                const auto &life=*previous.lifetime;
                if(!life.explicit_retirement && life.epoch==world->lifetime->epoch &&
                   life.retirement()<=world->lifetime->born_ns && life.retirement()>=game_ns-visual_history_ns) {
                    auto history=std::make_shared<std::vector<World::Membership>>();
                    if(previous.prior_memberships)for(const auto &entry:*previous.prior_memberships)
                        if(entry.life->retirement()>=game_ns-visual_history_ns)history->push_back(entry);
                    history->push_back({previous.lifetime,previous.resources,previous.object});
                    world->prior_memberships=std::move(history);
                }
            }
        } else {
            const auto &previous=prior->second.world;
            world->lifetime=previous.lifetime;
            const auto cutoff=game_ns-visual_history_ns;
            world->prior_memberships=previous.prior_memberships;
            if(world->prior_memberships && world->prior_memberships->back().life->retirement()<cutoff)
                world->prior_memberships.reset();

            // Repeated seals at one timestamp replace the current value.
            // Earlier readers retain their immutable scene. Never extend the
            // history for an empty interval or pin expired rows on stable draws.
            const bool changed=!same_resource(*world->object,*previous.object);
            if(!changed)since=prior->second.resource_since;
            const bool append=changed && prior->second.resource_since<game_ns;
            const auto &past=previous.resources;
            if(!append && (!past || past->front().until_ns>cutoff))world->resources=past;
            else {
                std::span<const PastResource> kept;
                if(past)kept={std::ranges::upper_bound(*past,cutoff,{},&PastResource::until_ns),past->end()};
                if(kept.empty() && !append)world->resources.reset();
                else {
                    auto history=std::make_shared<PastResources>();
                    history->reserve(kept.size()+append);
                    history->assign(kept.begin(),kept.end());
                    if(append)history->push_back({previous.object,game_ns,prior->second.resource_since});
                    world->resources=std::move(history);
                }
            }
        }
        world->chart_since=since;
        world->placement_seal=game_ns;
        if(known)prior->second={*world,i,revision,since};
        else prior=&*LV.visual_roster.emplace(key,SceneWork::VisualRosterEntry{*world,i,revision,since}).first;
        next_order.push_back(prior);
    }
    else if(auto *canvas=std::get_if<Canvas>(&actions[i])) {
        if(!canvas->owner)throw std::runtime_error("native visual canvas has no author identity");
        // Preserve the producer's draw order rather than collapsing repeated
        // parts or treating a legitimate repeated paint as a fatal invariant.
        // A widget can emit many interleaved pieces. The first occurrence
        // tracks this publication's ordinal without rescanning earlier pieces.
        auto &first=LV.canvas_roster[{canvas->owner,0}];
        if(first.seen!=revision)first.occurrences=0;
        const auto ordinal=first.occurrences++;
        auto &entry=ordinal ? LV.canvas_roster[{canvas->owner,ordinal}] : first;
        canvas->events=canvas_event(entry.canvas.events,canvas->ink,canvas->bounds,game_ns);
        entry.canvas=*canvas;
        entry.ordinal=i;
        entry.seen=revision;
    }
    // Only current occurrences survive into the next order. Older
    // pointers must not be used by or after the absence sweep.
    LV.visual_order.swap(next_order);
    next_order.clear();
    std::vector<RetiredAction> retiring;
    // A moving camera normally republishes every object. Count distinct
    // owners above so a repeated paint cannot hide a missing owner.
    if(seen_worlds!=LV.visual_roster.size()) {
        using Entry=decltype(LV.visual_roster)::value_type;
        std::vector<const Entry *> absent;
        absent.reserve(LV.visual_roster.size()-seen_worlds);
        for(auto at=LV.visual_roster.begin();at!=LV.visual_roster.end();) {
            auto &entry=at->second;
            if(entry.seen!=revision) {
                auto &life=*entry.world.lifetime;
                life.retire(game_ns,false);
                if(life.retirement()<game_ns-visual_history_ns) {at=LV.visual_roster.erase(at);continue;}
                absent.push_back(&*at);
            }
            ++at;
        }
        // Preserve the original identity order for camera updates and
        // equal insertion ordinals. Only surviving retirements need it.
        std::ranges::sort(absent,{},&Entry::first);
        retiring.reserve(absent.size());
        for(const auto *item:absent) {
            const auto &entry=item->second;
            const auto &object=entry.world.object->source.object;
            for(const auto *state:{object.visual.get(),object.placement_visual.get()})
                if(state)visual_state::remember_camera(camera_sources,*state);
            retiring.push_back({entry.ordinal,&entry.world});
        }
    }
    for(auto at=LV.canvas_roster.begin();at!=LV.canvas_roster.end();) {
        auto &entry=at->second;
        if(entry.seen!=revision) {
            entry.canvas.events=canvas_event(entry.canvas.events,{},{},game_ns);
            if(entry.canvas.events->back().activation_ns<game_ns-visual_history_ns) {
                at=LV.canvas_roster.erase(at);continue;
            }
            retiring.push_back({entry.ordinal,&entry.canvas});
        }
        ++at;
    }
    // Updating lifetime/camera channels leaves the prepared geometry intact.
    // Only inserting retired actions changes the topology of this tape.
    if (!retiring.empty()) actions_changed();
    insert_retired_actions(actions,retiring);
}

std::optional<ScreenSpriteRect> screen_quad_rect(const OwnedScene &scene,const OwnedScene::Draw &draw) {
    const auto &run=draw.run;
    if (run.shapes!=1 || run.vertices!=6 || draw.self_source) return {};
    const auto *v=scene.raster_vertices().data()+run.first_vertex;
    const auto x0=v[0].x,y0=v[0].y,x1=v[4].x,y1=v[4].y;
    if (!(x0<x1 && y0<y1) || v[1].x!=x1 || v[1].y!=y0 || v[2].x!=x0 || v[2].y!=y1 ||
        v[3].x!=x1 || v[3].y!=y0 || v[5].x!=x0 || v[5].y!=y1) return {};
    return ScreenSpriteRect{x0,y0,x1,y1,run.scissor};
}

static std::optional<ScreenSpriteRect> screen_sprite_rect(const OwnedScene &scene,const OwnedScene::Draw &draw) {
    if (!draw.run.look.ct24_sprite && !draw.run.look.ct24_depth_sprite) return {};
    return screen_quad_rect(scene,draw);
}

bool adjacent_screen_quads(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b) {
    if (a.run.effect || b.run.effect) return false;
    const auto x=screen_quad_rect(scene,a),y=screen_quad_rect(scene,b);
    if (!x || !y) return false;
    const bool vertical=x->top==y->top && x->bottom==y->bottom && (x->right==y->left || y->right==x->left);
    const bool horizontal=x->left==y->left && x->right==y->right && (x->bottom==y->top || y->bottom==x->top);
    if (!vertical && !horizontal) return false;
    const auto unclipped=[&](const OwnedScene::Draw &draw,const ScreenSpriteRect &rect) {
        return rect.left>=0 && rect.top>=0 && rect.right<=scene.logical_w && rect.bottom<=scene.logical_h &&
            std::ranges::all_of(std::span(scene.raster_vertices()).subspan(draw.run.first_vertex,draw.run.vertices),
                [](const Vtx &v){return v.z>=0 && v.z<=1;});
    };
    return unclipped(a,*x) && unclipped(b,*y);
}

bool adjacent_screen_strips(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b) {
    if (a.run.look.ct24_depth_sprite!=b.run.look.ct24_depth_sprite ||
        (!a.run.look.ct24_sprite && !a.run.look.ct24_depth_sprite) ||
        (!b.run.look.ct24_sprite && !b.run.look.ct24_depth_sprite)) return false;
    return adjacent_screen_quads(scene,a,b);
}

bool adjacent_screen_triangles(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b) {
    const auto raw=[&](const OwnedScene::Draw &draw) {
        const auto &r=draw.run;const auto &l=r.look;
        return r.vertices==3 && r.shapes==1 && l.native_compose && !draw.self_source && !l.reads_fork_alpha &&
            !l.solid_screen && !l.ct24_sprite && !l.ct24_depth_sprite && !l.surface_rgb && !l.scene_rgba8 &&
            scene.setup_for(draw)[3]==PSMCT24;
    };
    if (a.run.effect || b.run.effect || !raw(a) || !raw(b))return false;
    namespace snap=scene_snapshot_batch;
    const auto triangle=[&](const OwnedScene::Draw &draw) {
        snap::Footprint shape{{0,0,scene.width,scene.height},{},true};
        unsigned k=0;
        for (const auto &v:std::span(scene.raster_vertices()).subspan(draw.run.first_vertex,3)) {
            shape.inside&=v.x>=0 && v.x<=scene.logical_w && v.y>=0 && v.y<=scene.logical_h &&
                v.z>=0 && v.z<=1;
            shape.xy[k++]={double(v.x)*scene.width/scene.logical_w,double(v.y)*scene.height/scene.logical_h};
        }
        return shape;
    };
    const auto first=triangle(a),second=triangle(b);
    if (!first.inside || !second.inside) return false;
    // The guard bands around projected coordinates can touch even for
    // disjoint triangles. Identical Screen axes map monotonically through
    // the viewport. Top-left ownership excludes a common boundary sample.
    for (auto axis:{&snap::Point::x,&snap::Point::y}) {
        const auto [u,v]=std::ranges::minmax(first.xy,{},axis);
        const auto [s,t]=std::ranges::minmax(second.xy,{},axis);
        if (v.*axis<=s.*axis || t.*axis<=u.*axis) return true;
    }
    const auto corners=[&](const snap::Triangle &tri) {
        const auto [left,right]=std::ranges::minmax(first.xy,{},&snap::Point::x);
        const auto [top,bottom]=std::ranges::minmax(first.xy,{},&snap::Point::y);
        unsigned mask=0;
        for(const auto &p:tri) {
            if ((p.x!=left.x && p.x!=right.x) || (p.y!=top.y && p.y!=bottom.y))return 0u;
            mask|=1u<<(unsigned(p.x==right.x)+2u*unsigned(p.y==bottom.y));
        }
        return mask;
    };
    const auto x=corners(first.xy),y=corners(second.xy),edge=x&y;
    if ((x|y)==15 && (edge==0b1001 || edge==0b0110)) return true;
    for (const auto &shape:{first,second})for (const auto &p:shape.xy)
        if (!(p.x>1 && p.x+1<scene.width && p.y>1 && p.y+1<scene.height))return false;
    return snap::disjoint(first,second);
}

// Between observations, later full-color writes at greater Z cover all the
// samples admitted by an earlier write with the same geometry. Keep the
// last depth writer as well when the last color writer has Z masked.
static void cull_covered_screen_draws(const OwnedScene &scene,std::span<scene_snapshot_batch::Rect> bounds) {
    const OwnedScene::Draw *next=nullptr;
    bool later_writes_depth=false;
    std::optional<ScreenSpriteRect> opaque;
    auto n=bounds.size();
    for (auto at=scene.actions.rbegin();at!=scene.actions.rend();++at) {
        const auto &action=*at;
        const auto *draw=std::get_if<OwnedScene::Draw>(&action);
        if (!draw) { next=nullptr; opaque.reset(); continue; }
        auto &area=bounds[--n];
        const auto &run=draw->run;
        const auto &look=run.look;
        const auto &setup=scene.setup_for(*draw);
        if (look.ct24_sprite && !draw->self_source) {
            if (const auto rect=screen_sprite_rect(scene,*draw)) {
                if (opaque && opaque->covers(*rect)) area={};
                else if (look.direct_color && setup[raster_word::attachment]==2) opaque=rect;
            }
            next=nullptr;
            continue;
        }
        opaque.reset();
        // solid_screen proves fixed coverage without a per-pixel alpha or
        // scanline test. The flat Z32 proof excludes slopes and saturation.
        if (!look.solid_screen || look.mask!=15 || run.flat_z_compare_mask!=~0u ||
            run.shapes!=1 || draw->self_source || draw->destination || !area.area()) {
            next=nullptr;
            continue;
        }
        const auto same_coverage=[&] {
            if (!next || run.vertices!=next->run.vertices) return false;
            const auto next_z=scene.setup_for(*next)[raster_word::depth];
            if (setup[raster_word::depth]>next_z || (setup[raster_word::depth]==next_z && next->run.look.ztest!=1)) return false;
            for (unsigned axis=0;axis<2;++axis) {
                const auto *later=next->run.scissor;
                if (later[axis]>run.scissor[axis] ||
                    later[axis]+later[axis+2]<run.scissor[axis]+run.scissor[axis+2]) return false;
            }
            const auto vertices=std::span(scene.raster_vertices());
            return std::ranges::equal(vertices.subspan(run.first_vertex,run.vertices),
                vertices.subspan(next->run.first_vertex,run.vertices),
                [](const Vtx &a,const Vtx &b){return a.x==b.x && a.y==b.y;});
        }();
        if (!same_coverage) later_writes_depth=false;
        else if (!look.zwrite || later_writes_depth) area={};
        later_writes_depth |= look.zwrite;
        next=draw;
    }
}

// Both retail opening materials write RGB black and positive zero Z. The
// source-over form has unit weight. CT24 preserves destination alpha even
// when it varies per sample. On a fresh black clear coverage is immaterial.
static bool preserves_black_clear(const OwnedScene::Draw &draw,std::span<const Vtx> vertices,
                           std::span<const std::uint32_t,kHwSetup> setup) {
    const auto &look=draw.run.look;
    const bool opaque=setup[0]==0x0a00u && setup[7]==0x100u;
    const bool over=setup[0]==0xaa08u && setup[7]==0x44100u;
    if ((!opaque && !over) || !look.zwrite || look.ztest || look.two_pass || look.mask!=7 ||
        look.reads_fork_alpha || draw.texture || draw.self_source || setup[3]!=PSMCT24 || setup[4] ||
        setup[6]!=PSMZ16S || setup[23]!=0xffffu || setup[raster_word::attachment]>1 ||
        vertices.size()!=6 || !screen_writes_zero_depth(draw.run,setup.data())) return false;
    return std::ranges::all_of(vertices,[](const Vtx &v) {
        return v.z==0.f && v.r==0.f && v.g==0.f && v.b==0.f && v.a==128.f;
    });
}

// Check the emitted CT24 rectangle: its projection must cover the actual
// drawable, and its RGB must be independent of the preserved alpha and Z.
static std::optional<std::array<std::uint8_t,3>> opening_screen_rgb(const OwnedScene::Draw &draw,
        std::span<const Vtx> vertices,std::span<const std::uint32_t,kHwSetup> setup,
        unsigned width,unsigned height,unsigned logical_w,unsigned logical_h) {
    const auto &run=draw.run;
    const auto &look=run.look;
    if (!look.native_compose || look.mask!=7 || look.ztest || look.zwrite || look.two_pass ||
        draw.texture || draw.self_source || draw.destination || run.shapes!=1 || vertices.size()!=6 ||
        setup[3]!=PSMCT24 || setup[4] || setup[raster_word::attachment]!=1 || setup[7]!=0x44100u ||
        (setup[0]&(2u|4u|64u|128u|1024u)) || !(setup[0]&2048u) ||
        look.src!=kOne || look.dst!=kZero || look.op || look.reads_fork_alpha || look.solid_screen || look.ct24_sprite ||
        run.scissor[0] || run.scissor[1] || run.scissor[2]!=width || run.scissor[3]!=height) return {};
    const auto &a=vertices[0],&d=vertices[4];
    if (!(a.x<=0.f && a.y<=0.f && d.x>=float(logical_w) && d.y>=float(logical_h))) return {};
    const std::array<float,6> x{a.x,d.x,a.x,d.x,d.x,a.x},y{a.y,a.y,d.y,a.y,d.y,d.y};
    for (unsigned i=0;i<6;++i) {
        const auto &v=vertices[i];
        if (v.x!=x[i] || v.y!=y[i] || !std::isfinite(v.x) || !std::isfinite(v.y) || !(v.z>=0.f && v.z<=1.f) ||
            v.r!=a.r || v.g!=a.g || v.b!=a.b || v.a!=a.a || v.si!=a.si) return {};
    }
    for (float value:{a.r,a.g,a.b,a.a})
        if (!(value>=0.f && value<=255.f) || std::trunc(value)!=value) return {};
    // Mode 1 supplies zero destination to native_shaded. In its source-over
    // equation only the source scaled by its byte alpha survives.
    const auto factor=(setup[0]&8u) && !look.direct_color ? unsigned(a.a) : 128u;
    const auto channel=[&](float v) { return std::uint8_t(std::min(255u,unsigned(v)*factor/128u)); };
    return std::array{channel(a.r),channel(a.g),channel(a.b)};
}

void OwnedScene::prepare_source() const {
    if (device!=LV.ctx.device) throw std::logic_error("Preparing scene geometry on a different device");
    if(geometry_current)return;
    const auto input_vertices=raster_vertices();
    const auto &input_setups=raster_setups();
    effect_ordinals.clear();
    ::at1::VisualContent content;
    std::uint64_t geometry_key{},raster_key{};
    std::size_t leading_actions=source_raster ? actions.size() : 0,leading_topology_words=0;
    const auto publish=[&](std::shared_ptr<const Geometry> prepared) {
        if (prepared->raster_content) content.add(prepared->raster_content);
        static_content_key=content.key();
        if(!source_raster)LV.visual_geometry.touch(prepared);
        geometry=std::move(prepared);
        geometry_current=true;
    };
    // An ordered source group is consumed once. It uses the same dependency
    // plan, without constructing retained identity or history-cache operands.
    sample_actions.clear();
    auto screen_end=actions.size();
    if (!source_raster) {
        topology.clear();
        topology.insert(topology.end(),{width,height,logical_w,logical_h,scale,std::bit_cast<std::uint32_t>(projection)});
        content.add(width);content.add(height);content.add(logical_w);content.add(logical_h);content.add(projection);content.add(clear);
        // Screen/Field plans name the actual action ordinals of their consumers.
        // A World action is a separator, not a Screen geometry operand. Beyond
        // the last non-World action there are no further ordinals to preserve;
        // one separator represents the entire nonempty terminal World range.
        const auto suffix=std::find_if_not(actions.rbegin(),actions.rend(),
            [](const Action &action){return std::holds_alternative<World>(action);}).base();
        screen_end=std::size_t(suffix-actions.begin());
        world_actions=actions.size()-screen_end;
        if(world_actions)sample_actions.reserve(actions.size());
        std::size_t raster=0;
        for(std::size_t i=0;i<screen_end;++i) {
            const auto &action=actions[i];
            const auto *draw=std::get_if<Draw>(&action);
            if(draw ? bool(draw->run.effect) : !std::holds_alternative<Copy>(action))
                sample_actions.push_back(i);
            if(std::holds_alternative<World>(action))++world_actions;
            topology.push_back(static_cast<std::uint32_t>(action.index()));
            // Time-dependent owners contribute only their selected state below.
            if(std::holds_alternative<Draw>(action) || std::holds_alternative<Copy>(action))content.add(action.index());
            if(draw) {
                const auto &r=draw->run;const auto &l=r.look;
                topology.insert(topology.end(),{draw->setup_index,r.first_vertex,r.vertices,r.shapes,r.snapshot_afail,r.flat_z_compare_mask,
                    std::uint32_t(r.flat_zero_depth),std::uint32_t(draw->self_source),std::uint32_t(draw->destination),
                    std::uint32_t(bool(draw->texture)),
                    std::uint32_t(bool(r.effect)),
                    std::uint32_t(l.ok)|(std::uint32_t(l.skip)<<1)|(std::uint32_t(l.two_pass)<<2)|
                    (std::uint32_t(l.zwrite)<<4)|(std::uint32_t(l.blend)<<6)|
                    (std::uint32_t(l.scene_rgba8)<<8)|
                    (std::uint32_t(l.native_compose)<<10)|(std::uint32_t(l.direct_color)<<11)|
                    (std::uint32_t(l.sloped_depth)<<13)|(std::uint32_t(l.fused_afail)<<14)|(std::uint32_t(l.hardware_z)<<15)|
                    (std::uint32_t(l.live_exact_depth)<<16)|(std::uint32_t(l.reads_fork_alpha)<<17)|(std::uint32_t(l.solid_screen)<<18)|(std::uint32_t(l.ct24_sprite)<<19)|(std::uint32_t(l.ct24_depth_sprite)<<20)|(std::uint32_t(l.surface_rgb)<<21)|(std::uint32_t(l.stock_level_zero)<<22)|(std::uint32_t(l.captured_band)<<23)|(std::uint32_t(l.surface_sampling)<<24),
                    l.src,l.dst,l.op,l.premul,l.ztest,l.mask,
                    r.scissor[0],r.scissor[1],r.scissor[2],r.scissor[3],static_cast<std::uint32_t>(r.counts.size())});
                for(const auto count:r.counts)topology.push_back(count);
                if(r.effect) {
                    draw->effect_slot=static_cast<std::uint32_t>(effect_ordinals.size());
                    effect_ordinals.push_back({i,raster});
                    const auto recipe=r.effect->recipe();
                    topology.insert(topology.end(),recipe.begin(),recipe.end());
                    content.add(recipe);
                }
                content.add(draw->texture ? draw->texture->content_id : 0);
                ++raster;
                content.add(draw->self_source);content.add(draw->destination);
            } else if(const auto *copy=std::get_if<Copy>(&action)) {
                const auto &r=copy->source;
                topology.insert(topology.end(),{r.x,r.y,r.w,r.h});content.add(r);
            }
            if (i==leading_actions && (draw ? !draw->run.effect : std::holds_alternative<Copy>(action))) {
                ++leading_actions;
                leading_topology_words=topology.size();
            }
        }
        if(screen_end<actions.size()) {
            topology.push_back(static_cast<std::uint32_t>(actions[screen_end].index()));
            for(auto i=screen_end;i<actions.size();++i)sample_actions.push_back(i);
        }
        const auto matches=[&](const Geometry &cached) {
            return cached.topology==topology && std::ranges::equal(cached.source_setups,input_setups) &&
                cached.source_vertices.size()==input_vertices.size() &&
                (input_vertices.empty() || !std::memcmp(cached.source_vertices.data(),input_vertices.data(),input_vertices.size()*sizeof(Vtx)));
        };
        if(geometry && matches(*geometry)) {publish(geometry);return;}
        // The usual consecutive publication needs no hash or history walk.
        if(auto cached=LV.visual_geometry.latest();cached && cached!=geometry && matches(*cached))
            {publish(std::move(cached));return;}
        if(!input_vertices.empty() || !input_setups.empty()) {
            ::at1::VisualContent raster;
            raster.bytes(std::as_bytes(input_vertices));
            raster.bytes(std::as_bytes(std::span(input_setups)));
            raster_key=raster.key();
        }
        ::at1::VisualContent lookup;
        lookup.add(raster_key);lookup.add(input_vertices.size());lookup.add(input_setups.size());
        lookup.bytes(std::as_bytes(std::span(topology)));
        geometry_key=lookup.key();
        if(auto cached=LV.visual_geometry.find(geometry_key,matches)) {publish(std::move(cached));return;}
    }
    auto candidate=source_raster ? source_raster->plan : std::make_shared<Geometry>();
    if (source_raster) {
        candidate->bounds.clear();candidate->local_sprite_spans.clear();candidate->ordered_sprite_spans.clear();
        candidate->raw_screen_end={};
        candidate->screen_writes={};candidate->bounded_writers=true;
        candidate->metadata.reset();candidate->metadata_words.reset();
    }
    if (!source_raster) {
        candidate->topology=topology;
        candidate->source_vertices.assign(input_vertices.begin(),input_vertices.end());
        candidate->source_setups.assign(input_setups.begin(),input_setups.end());
        candidate->raster_content=raster_key;
    }
    const auto draw_capacity=std::min(screen_end,input_vertices.size()+effect_ordinals.size());
    std::array<std::uint8_t,32> source_admission;
    std::vector<std::uint8_t> held_admission;
    if (screen_end>source_admission.size()) held_admission.resize(screen_end);
    const auto admission=held_admission.empty() ? std::span(source_admission) : std::span(held_admission);
    std::size_t admitted=0;
    bool raster_only=effect_ordinals.empty() && leading_actions==actions.size();
    candidate->bounds.reserve(draw_capacity);
    candidate->zero_depth_sprite_end=0;
    bool pixel_local_screen=!source_raster && !world_actions;
    // Only the most recent source snapshot can supply a self-sampling draw.
    std::size_t source_copy=actions.size();
    for (std::size_t i=0;i<screen_end;++i) {
        const auto &action=actions[i];
        if (std::holds_alternative<World>(action)) continue;
        const auto *draw=std::get_if<Draw>(&action);
        if (!draw) {
            const auto *copy=std::get_if<Copy>(&action);
            if (copy) {
                source_copy=i;
                pixel_local_screen=false;
            }
            else if (std::holds_alternative<Canvas>(action))candidate->canvas_actions.push_back(i);
            else candidate->bounded_writers=false;
            continue;
        }
        if(source_raster && draw->run.effect)raster_only=false;
        if (draw->self_source && source_copy<actions.size()) {
            candidate->sampled_source_copies.push_back(source_copy);
            source_copy=actions.size();
        }
        const bool snapshots=draw->destination || scene_copy_exact_depth(draw->run.look);
        const auto vertices=draw->run.effect && !source_raster ? std::span<const Vtx>(draw->run.effect->authored_vertices) :
            input_vertices.subspan(draw->run.first_vertex,draw->run.vertices);
        const auto *sc=draw->run.scissor;
        scene_snapshot_batch::Rect box{sc[0],sc[1],sc[2],sc[3]};
        if (vertices.empty()) throw std::logic_error("Screen draw has no retained vertices");
        if (!source_raster && !draw->run.effect && !i)candidate->opening_rgb=opening_screen_rgb(*draw,vertices,setup_for(*draw),width,height,logical_w,logical_h);
        if (!source_raster && !draw->run.effect && i==candidate->black_clear_prefix && preserves_black_clear(*draw,vertices,setup_for(*draw)))
            ++candidate->black_clear_prefix;
        const auto &look=draw->run.look;
        // Source admission already clipped ordinary writers. Only a snapshot
        // needs a new footprint; retained damage/culling needs every footprint.
        const bool sampled_bounds=!draw->run.effect && (snapshots || (!source_raster && (look.ct24_sprite || look.ct24_depth_sprite)));
        // Only a pixel-local CT24 writer can participate in damage repair.
        const bool local=!source_raster && !draw->self_source && !look.reads_fork_alpha && setup_for(*draw)[3]==PSMCT24;
        pixel_local_screen &= local && (!draw->run.effect ||
            (!draw->source && !draw->material && !look.surface_rgb && !look.captured_band &&
             !look.zwrite && !look.ztest && !look.two_pass && !look.sloped_depth && !look.live_exact_depth));
        const bool pixel_local=local && !draw->run.effect && !sampled_bounds &&
            std::ranges::all_of(vertices,[](const Vtx &v) { return v.z>=0.f && v.z<=1.f; });
        if (sampled_bounds || pixel_local) {
            const ScreenExtent extent(vertices);
            candidate->bounded_writers &= extent.finite;
            // Keep the entire scissor for uncertain CT24 clip edges.
            if (logical_w && logical_h &&
                (sampled_bounds || (candidate->bounded_writers && extent.inside(logical_w,logical_h))))
                box=extent.clip(box,{double(width)/logical_w,double(height)/logical_h});
        }
        // Leading sprites may leave cleared depth at exactly +0. Continued
        // physical recordings and seeds still need their authored Z writes.
        if (i==candidate->zero_depth_sprite_end && !draw->run.effect && !draw->self_source && draw->texture &&
            (look.ct24_sprite || (look.ct24_depth_sprite && setup_for(*draw)[raster_word::depth]==0 &&
                std::ranges::all_of(vertices,[](const Vtx &v){return std::bit_cast<std::uint32_t>(v.z)==0;}))))
            ++candidate->zero_depth_sprite_end;
        candidate->bounds.push_back(box);
        // Retained effects contribute their selected bounds during recording.
        if(box.area() && (source_raster || !draw->run.effect))
            candidate->screen_writes=scene_snapshot_batch::unite(candidate->screen_writes,box);
        admission[admitted++]=!draw->run.effect && held_field_material(*draw,vertices,*this,box);
        if (!source_raster) {
            // All shapes in a run share the same two pipeline variants.
            const auto [color,depth]=prepare_raster_pipelines(look);
            if (!color || (look.two_pass && !depth))
                throw std::runtime_error("Cannot prepare retained Screen raster pipeline");
        }
    }
    candidate->raster_only=raster_only;
    if(admitted) {
        if (!source_raster && effect_ordinals.empty()) cull_covered_screen_draws(*this,candidate->bounds);
        candidate->view_words={float(logical_w),float(logical_h),float(height),0};
        // A roster edit invalidates the action plan, not the immutable GPU
        // inputs. Retain the previous owner's exact ranges where possible;
        // consult only the same recent live geometry window as Field.
        if (!source_raster) {
            const auto adopt_screen=[&](const Geometry &prior) {
                if (!candidate->vertices && !input_vertices.empty() && prior.vertices &&
                    prior.source_vertices.size()==input_vertices.size() &&
                    !std::memcmp(prior.source_vertices.data(),input_vertices.data(),input_vertices.size()*sizeof(Vtx)))
                    candidate->vertices=prior.vertices;
                if (!candidate->setups && prior.setups && std::ranges::equal(prior.source_setups,input_setups))
                    candidate->setups=prior.setups;
                if (!candidate->view && prior.view && prior.view_words==candidate->view_words)
                    candidate->view=prior.view;
            };
            if (geometry) adopt_screen(*geometry);
            for (const auto &weak:LV.visual_geometry.recent()) {
                if ((input_vertices.empty() || candidate->vertices) && candidate->setups && candidate->view) break;
                if (auto prior=weak.lock(); prior && prior!=geometry) adopt_screen(*prior);
            }
            if (!candidate->vertices && !input_vertices.empty())
                candidate->vertices=upload_scene_range(device,std::as_bytes(input_vertices),At1VkBufferUsage_Vertex);
            if (!candidate->setups)
                candidate->setups=upload_scene_range(device,std::as_bytes(std::span(input_setups)),At1VkBufferUsage_Storage);
            if (!candidate->view)
                candidate->view=upload_scene_range(device,std::as_bytes(std::span(candidate->view_words)),At1VkBufferUsage_Uniform);
            if ((!input_vertices.empty() && !candidate->vertices) || !candidate->setups || !candidate->view)
                throw std::runtime_error("Cannot upload retained Screen vertices, setups or view");
        }
        if(!source_raster && !effect_ordinals.empty() && g_gpu.field_ordered)
            candidate->field_admission.assign(admission.begin(),admission.begin()+admitted);
        candidate->fields=plan_held_fields(std::span(actions).first(screen_end),candidate->bounds,admission.first(admitted),
            bool(source_raster),g_gpu.field_ordered!=nullptr);
        // A mixed scene can have a complete HUD sprite stack after World.
        // Opaque, cutout and additive sprites keep their place among the
        // fractional readers. Both in-place routes use the same source and
        // per-draw destination admission; storage owns only RGB, never Z.
        const auto plan_sprites=[&](auto &spans,bool storage) {
            for (std::size_t i=0,n=0;i<screen_end;) {
                const auto first=i;
                std::size_t last_draw=0;
                scene_snapshot_batch::Rect area{};
                bool reads=false;
                for (;i<screen_end;++i,++n) {
                    const auto *draw=std::get_if<Draw>(&actions[i]);
                    if (!draw || draw->run.effect || !(draw->run.look.ct24_sprite || draw->run.look.ct24_depth_sprite) || draw->self_source || !draw->texture ||
                        (draw->destination && (draw->run.vertices!=6 || setup_for(*draw)[raster_word::attachment]))) break;
                    if (storage) {
                        const auto &look=draw->run.look;
                        const auto mode=setup_for(*draw)[raster_word::attachment];
                        if (!look.ct24_sprite || look.ct24_depth_sprite || look.zwrite || look.ztest || look.two_pass ||
                            look.sloped_depth || look.hardware_z || look.live_exact_depth || look.reads_fork_alpha ||
                            !look.native_compose || look.mask!=7) break;
                        if (mode==3) {
                            if (!look.blend || look.src!=kOne || look.dst!=kOne || look.op) break;
                        } else if ((mode!=0 && mode!=2 && mode!=5) ||
                                   (look.blend && (look.src!=kOne || look.dst!=kZero || look.op))) break;
                    }
                    if (const auto box=candidate->bounds[n];box.area()) {
                        area=scene_snapshot_batch::unite(area,box);
                        reads|=draw->destination;
                        last_draw=i+1;
                    }
                }
                if (reads)spans.push_back({first,i,area});
                // Only a complete storage span omits the raw attachment.
                // Bounds already include covered-draw culling. Retain the
                // last real consumer so folded clear draws need no R32.
                if((!storage || !reads) && last_draw)candidate->raw_screen_end[storage]=last_draw;
                if (i<screen_end) {
                    if(std::holds_alternative<Draw>(actions[i])) {
                        if(candidate->bounds[n].area())candidate->raw_screen_end[storage]=i+1;
                        ++n;
                    }
                    ++i;
                }
            }
        };
        plan_sprites(candidate->local_sprite_spans,false);
        plan_sprites(candidate->ordered_sprite_spans,true);
        if(!source_raster && !candidate->fields.empty()) {
            // Only a frozen Screen prefix can precede a later pose. A field
            // wave spanning that frontier still needs its gathered fragments
            // for subsequent resolves, so it cannot be skipped as a unit.
            std::size_t prefix=0,draws=0,vertices=0,setups=0;
            for(;prefix<actions.size();++prefix) {
                if(const auto *draw=std::get_if<Draw>(&actions[prefix])) {
                    if(draw->run.effect || draw->self_source)break;
                    ++draws;
                    vertices=std::max(vertices,std::size_t(draw->run.first_vertex)+draw->run.vertices);
                    setups=std::max(setups,std::size_t(draw->setup_index)+1);
                } else if(std::holds_alternative<Copy>(actions[prefix])) {
                    // Unobserved copies have no output. A sampled source
                    // snapshot must still exist for its later consumer.
                    if(std::ranges::binary_search(candidate->sampled_source_copies,prefix))break;
                } else break;
            }
            std::uint64_t pixels=0;
            std::size_t waves=0;
            for(const auto &wave:candidate->fields) {
                if(wave.batches.front().action>=prefix)break;
                if(wave.batches.back().action>=prefix) {pixels=0;break;}
                pixels+=wave.pixels;++waves;
            }
            // Restoring three full planes is worthwhile only for a dense
            // prefix. A complete still image has its own presentation lease.
            if(prefix<actions.size() && pixels>=std::uint64_t(width)*height) {
                candidate->field_prefix=prefix;
                candidate->prefix_waves=waves;candidate->prefix_draws=draws;
                scene_snapshot_batch::Rect covered{};
                for(const auto &box:std::span(candidate->bounds).first(draws))
                    if(box.area())covered=scene_snapshot_batch::unite(covered,box);
                // A full clear writes each sample once. A transfer reads
                // and writes it. Clear plus patch moves fewer bytes when
                // the certified footprint covers less than half the target.
                if(covered.area()<std::uint64_t(width)*height/2)candidate->prefix_patch=covered;
                if (prefix==leading_actions) {
                    candidate->prefix_words=leading_topology_words;
                    candidate->prefix_vertices=vertices;
                    candidate->prefix_setups=setups;
                    // A returning scene can still own its original prefix
                    // after unrelated geometry has filled the recent index.
                    // Check that exact parent before the bounded cold lookup.
                    if (geometry && candidate->same_field_prefix(*geometry))
                        candidate->prefix_identity=geometry->prefix_identity;
                    else for (const auto &weak:LV.visual_geometry.recent()) {
                        auto prior=weak.lock();
                        if (prior && candidate->same_field_prefix(*prior)) {
                            candidate->prefix_identity=prior->prefix_identity;
                            break;
                        }
                    }
                }
                if (!candidate->prefix_identity) candidate->prefix_identity=std::make_shared<const char>(0);
            }
        }
        if (!candidate->fields.empty() && !g_gpu.field_ordered) {
            std::vector<std::uint32_t> words;
            const auto alignment=std::max<std::size_t>(4,g_gpu.field_storage_alignment);
            unsigned binding_index=0;
            const auto append=[&](std::span<const HeldFieldWave::Batch> batches,std::size_t count) {
                const auto offset=(words.size()*4+alignment-1)/alignment*alignment;
                words.resize(offset/4);
                const auto box=batches.size()==1 ? batches.front().bounds : scene_snapshot_batch::Rect{};
                words.insert(words.end(),{static_cast<std::uint32_t>(count),0,0,0,box.x,box.y,box.w,box.h});
                for(const auto &batch:batches) {
                    auto pixel=static_cast<std::uint32_t>(batch.pixel_offset);
                    for(auto r:std::span(candidate->bounds).subspan(batch.raster,batch.count)) {
                        words.insert(words.end(),{r.x,r.y,r.w,r.h,pixel,0,0,0});
                        pixel+=static_cast<std::uint32_t>(r.area());
                    }
                }
                return HeldFieldWave::Binding{offset,words.size()*4-offset,binding_index++};
            };
            for(auto &wave:candidate->fields) {
                wave.binding=append(wave.batches,wave.size());
                for(auto &batch:wave.batches)
                    batch.binding=wave.batches.size()==1 ? wave.binding : append({&batch,1},batch.count);
            }
            // Batch offsets and the action plan above are still calculated
            // for this roster. The serialized storage range can be shared
            // only if every word, including its padding and bounds, matches.
            const auto adopt_metadata=[&](const Geometry &prior) {
                if (prior.metadata && prior.metadata_words && *prior.metadata_words==words) {
                    candidate->metadata=prior.metadata;
                    candidate->metadata_words=prior.metadata_words;
                }
            };
            if (!source_raster) {
                if (geometry) adopt_metadata(*geometry);
                for (const auto &weak:LV.visual_geometry.recent()) {
                    if (candidate->metadata) break;
                    if (auto prior=weak.lock(); prior && prior!=geometry) adopt_metadata(*prior);
                }
            }
            if (!candidate->metadata) {
                if (!source_raster) {
                    candidate->metadata=upload_scene_range(device,std::as_bytes(std::span(words)),At1VkBufferUsage_Storage);
                    if (!candidate->metadata) throw std::runtime_error("Cannot upload retained Field metadata");
                }
                candidate->metadata_words=std::make_shared<const std::vector<std::uint32_t>>(std::move(words));
            }
        }
    }
    candidate->pixel_local_screen=pixel_local_screen && candidate->bounded_writers && candidate->fields.empty();
    if (!source_raster) LV.visual_geometry.remember(geometry_key,candidate);
    publish(std::move(candidate));
}

// A fixed selection owns its action roster and paint receipt. Its published
// Geometry already contains the exact raster vertices, setup words and
// topology. The admission writer alone needs another mutable copy of them.
void OwnedScene::capture_fixed(const OwnedScene &source) {
    device=source.device;
    continuity=source.continuity; layout_generation=source.layout_generation; picture=source.picture;
    source_time_ns=source.source_time_ns; camera_sources=source.camera_sources;
    width=source.width; height=source.height; logical_w=source.logical_w; logical_h=source.logical_h;
    scale=source.scale; projection=source.projection; clear=source.clear; trace=source.trace;
    seed=source.seed; has_source_copy=source.has_source_copy;
    source_depth_initialized=source.source_depth_initialized;
    authored_depth_actions=source.authored_depth_actions;
    actions=source.actions;
    geometry=source.geometry; geometry_current=true; static_content_key=source.static_content_key;
    world_actions=source.world_actions;
    sample_actions=source.sample_actions;
    effect_ordinals=source.effect_ordinals;effect_upload.reset();
    held_vertices.clear(); held_setups.clear(); topology.clear();
    roster_revision=0;
    events_published=false; fixed_lifetimes=true; authored_frame_ns.reset(); fixed_publication.reset();
    paint_owner.lifetime=source.paint_owner.lifetime;
    paint_owner.submitted_output.reset();
}
} // namespace live
} // namespace ps2::renderer::gpu::hw
