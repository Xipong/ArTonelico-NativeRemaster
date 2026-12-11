// Retained visual history and source raster preparation.
#include "history.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {
namespace local {

bool held_field_material(const OwnedScene::Draw &draw,std::span<const Vtx> vertices,
        const OwnedScene &tape,scene_snapshot_batch::Rect box) {
    // Optional Interlock compilation can fail after layout preparation. The
    // ordinary snapshot recorder remains available without Field scratch.
    if(!g_gpu.field_ordered && !g_gpu.field_gather)return false;
    const auto &words=tape.setup_for(draw);
    if (!draw.destination || draw.self_source || draw.source || draw.material || ((words[0]&2u) && !draw.texture) || draw.run.shapes!=1 ||
        words[51] || !std::ranges::all_of(vertices,[](const Vtx &v) {
            return std::isfinite(v.x) && std::isfinite(v.y);
        })) return false;
    // Held source actions sample the exact material. Only
    // plain materials enter the shared field gather; special charts keep
    // their ordinary ordered painter path.
    if(words[41])return false;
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
    std::vector<HeldFieldWave::Box> run;
    for (std::size_t i=0,n=0;i<actions.size();) {
        const auto *draw=std::get_if<OwnedScene::Draw>(&actions[i]);
        if (!draw) {
            ++i;
            continue;
        }
        run.clear();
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
                auto next=publication;
                next.include(box);
                // Including a ninth separate cluster can collapse the bounded
                // region set. Split before that collapse expands depth work
                // beyond the admitted raster area. Every accepted prefix is
                // usable, including a single draw, so no suffix is rescanned.
                if (next.area()>pixels+box.area()) break;
                publication=next;
            }
            run.push_back(box);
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
        dest.batches.push_back({i,dest.shapes.size(),members,accepted,{}});
        for (auto box:std::span(run).first(members)) {
            dest.shapes.push_back({box.x,box.y,box.w,box.h,ordered ? 0u : static_cast<std::uint32_t>(dest.pixels)});
            dest.pixels+=box.area();
        }
        i+=members; n+=members;
    }
    return waves;
}
} // namespace local

OwnedScene::Buffer upload_scene_range(At1VkDevice device,std::span<const std::byte> data,At1VkBufferUsage usage) {
    auto d=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    d.usage=usage|At1VkBufferUsage_CopyDst;
    d.size=data.size_bytes();
    const auto buffer=OwnedScene::Buffer(at1VkDeviceCreateBuffer(device,&d),at1VkBufferRelease);
    // Published geometry can be drawn by a different encoder even if its
    // first recorder is abandoned. The queued upload owns its immutable bytes.
    if (!buffer || !at1VkUploadBuffer(device,buffer.get(),0,data.data(),data.size_bytes()))return {};
    return buffer;
}

void insert_retired_actions(std::vector<OwnedScene::Action> &actions,
        std::vector<std::pair<std::size_t,OwnedScene::Action>> &retired) {
    if(retired.empty())return;
    if(retired.size()==1) {
        auto &[ordinal,action]=retired.front();
        actions.insert(actions.begin()+std::min(ordinal,actions.size()),std::move(action));
        return;
    }
    std::ranges::stable_sort(retired,{},[](const auto &entry){return entry.first;});
    using Action=OwnedScene::Action;
    std::vector<Action> merged;
    const auto total=actions.size()+retired.size();
    merged.reserve(total);
    auto live=actions.begin();
    std::vector<Action *> pending;
    const auto emit_until=[&](std::size_t ordinal) {
        while(!pending.empty() && merged.size()<ordinal) {
            merged.push_back(std::move(*pending.back()));
            pending.pop_back();
        }
        const auto count=std::min(std::size_t(actions.end()-live),ordinal-merged.size());
        merged.insert(merged.end(),std::make_move_iterator(live),std::make_move_iterator(live+count));
        live+=count;
    };
    for(auto &[ordinal,action]:retired) {
        emit_until(ordinal);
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

namespace {
std::shared_ptr<const OwnedScene::HseMorphFrames> prepare_hse_morph(
        const std::shared_ptr<const WorldInstance> &old,const std::shared_ptr<const WorldInstance> &next) try {
    if(!LV.ctx.device || !old || !next ||
       !old->material || old->material!=next->material || old->mesh!=next->mesh ||
       old->sampled_surface || next->sampled_surface || old->texture || next->texture)return {};
    const auto &a=old->source.object,&b=next->source.object;
    const auto &material=*old->material;
    if(!a.actor_local_revision || b.actor_previous_revision!=a.actor_local_revision ||
       a.actor_local_revision==b.actor_local_revision || a.instance!=b.instance ||
       a.lifetime!=b.lifetime || a.actor_opacity!=b.actor_opacity || a.tex0!=b.tex0 ||
       a.image_source!=b.image_source || a.palette_source!=b.palette_source ||
       a.uv_transform==b.uv_transform || a.program || b.program || a.animation || b.animation ||
       material.replacement || material.atlas_taps || material.qmap_chart ||
       old->source.native_image!=next->source.native_image || !material.native_image)return {};
    const auto &image=*material.native_image;
    const auto &words=material.setup;
    const auto &raster=material.authored;
    // The synthesized atlas has the original sampling dimensions and GS
    // alpha domain. Keep special address modes, HD overrides, mip chains,
    // alpha/depth side effects and surface readers on their original path.
    if(!image.palette || image.levels!=1 || !image.images[0] || image.width>256 || image.height>256 ||
       (words[0]&(2u|16u))!=(2u|16u) || words[52] ||
       (words[41]&~(4u|32u|262144u|1048576u)) ||
       ((words[7]>>24)&3u)>1 || ((words[7]>>26)&3u)>1 ||
       !qmap_alpha_support::zero_opacity_is_inert(raster))return {};
    const auto cell=[](const scene_source::Vector &uv)->std::optional<::at1::hse_morph::Cell> {
        for(float value:uv)if(!(value>=0.f && value<=256.f) || std::floor(value)!=value)return {};
        return ::at1::hse_morph::Cell{unsigned(uv[2]),unsigned(uv[3]),unsigned(uv[0]),unsigned(uv[1])};
    };
    const auto ca=cell(a.uv_transform),cb=cell(b.uv_transform);
    if(!ca || !cb)return {};
    const SceneWork::HseMorphKey key{image.decoded_key(),*ca,*cb};
    auto &cache=LV.hse_morph_atlases;
    auto found=std::ranges::find(cache,key,&SceneWork::HseMorphEntry::key);
    if(found!=cache.end()) {
        // Bounded LRU, including rejected pairs. Repeated loops never
        // decode, compare, warp or upload the same resident pair again.
        std::rotate(found,found+1,cache.end());
    } else {
        SceneWork::HseMorphEntry entry{key,{},{}};
        const auto decoded=native_image::decode(*image.images[0],image.palette.get(),
            std::uint64_t(image.texa&255u)|(std::uint64_t((image.texa>>8)&255u)<<32),
            image.aem,image.width,image.height,image.palette_format,image.palette_first);
        if(decoded)if(auto atlas=::at1::hse_morph::prepare(*decoded,image.width,image.height,*ca,*cb)) {
            auto texture=make_sampled_texture(LV.ctx.device,At1VkTextureFormat_RGBA8Unorm,image.width,image.height,1);
            upload_sampled_texture(LV.ctx.device,texture->texture,0,image.width,image.height,atlas->words);
            texture->alpha=pc_material::alpha_range(atlas->words,&texture->binary_level_zero);
            texture->bytes=atlas->words.size()*sizeof(std::uint32_t);
            entry.texture=std::move(texture);entry.origin=atlas->origin;
        }
        if(cache.size()>=32)cache.erase(cache.begin());
        cache.push_back(std::move(entry));
    }
    const auto &atlas=cache.back();
    if(!atlas.texture)return {};
    auto frames=std::make_shared<OwnedScene::HseMorphFrames>();
    for(unsigned phase=0;phase<3;++phase) {
        auto frame=std::make_shared<WorldInstance>(*old);
        frame->texture=atlas.texture;
        frame->visual_morph_id=atlas.texture->content_id;
        frame->source.object.uv_transform[2]=float(atlas.origin[phase][0]);
        frame->source.object.uv_transform[3]=float(atlas.origin[phase][1]);
        (*frames)[phase]=std::move(frame);
    }
    return frames;
} catch(const std::exception &) {
    // Optional derived art must not abort the original publication when a
    // texture, upload, cache entry or frame wrapper cannot be allocated.
    // Resource failure does not certify incompatible art: no empty entry is
    // inserted, while an already completed atlas remains reusable on retry.
    return {};
}
} // namespace

void OwnedScene::publish_events(std::int64_t game_ns,bool reconstruct_hse) {
    if(game_ns<0)throw std::runtime_error("Visual owner publication has no game time");
    // The marker schedules the visual roster. The ordered source tape
    // retains its own authored time for fixed output and later readbacks.
    events_published=true;
    // Chart changes retire the roster. Resource changes within a chart are
    // exact-time owner events and retain the resources needed by the clock.
    const auto next_chart=chart();
    const bool resumes=bool(std::exchange(LV.visual_roster_end,std::nullopt));
    const bool continuing=LV.visual_roster_chart==next_chart && LV.visual_roster_revision;
    if (LV.visual_roster_chart!=next_chart) {
        LV.visual_roster.clear();LV.canvas_roster.clear();LV.visual_roster_chart=next_chart;
    }
    const auto revision=roster_revision=++LV.visual_roster_revision;
    const auto same_resource=[](const WorldInstance &a,const WorldInstance &b) {
        const auto &x=a.source.object;const auto &y=b.source.object;
        return a.mesh==b.mesh && a.material==b.material &&
            x.actor_local_revision==y.actor_local_revision &&
            a.sampled_surface.resource==b.sampled_surface.resource &&
            a.sampled_surface.generation==b.sampled_surface.generation && x.prim==y.prim && x.space==y.space &&
            ((!x.program && !y.program) || (x.program && y.program && x.program->program==y.program->program));
    };
    for(std::size_t i=0;i<actions.size();++i) if(auto *world=std::get_if<World>(&actions[i])) {
        const auto &object=world->object->source.object;
        const std::pair key{object.lifetime,object.instance};
        const auto prior=LV.visual_roster.find(key);
        const bool new_birth=prior!=LV.visual_roster.end() && object.birth_time.epoch &&
            object.birth_time.time_ns>=0 &&
            (object.birth_time.epoch!=prior->second.world.lifetime->epoch ||
             object.birth_time.time_ns>prior->second.world.lifetime->born_ns);
        const bool same_lifetime=!resumes && prior!=LV.visual_roster.end() && !new_birth &&
            (prior->second.world.lifetime->retirement()>game_ns ||
             prior->second.world.lifetime->explicit_retirement);
        if(!same_lifetime) {
            world->initialize_lifetime();
            // A local part or a freshly resumed roster joins at this
            // publication, even when its guest registration predates it.
            if((resumes || (object.actor_local_revision && continuing)) && world->lifetime->born_ns<game_ns) {
                const auto &life=*world->lifetime;
                world->lifetime=std::make_shared<WorldLifetime>(life.epoch,game_ns,
                    life.retirement(),false,life.explicit_retirement);
            }
            world->resources=std::make_shared<const WorldResourceEvent>(WorldResourceEvent{world->object,game_ns,{}});
            // An owner can return within the clock's history.
            // Retain its earlier non-overlapping interval and chart, rather
            // than rewriting the previous birth/death into the new one.
            if((resumes || object.actor_local_revision) && prior!=LV.visual_roster.end()) {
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
            world->resources=previous.resources;
            world->prior_memberships=previous.prior_memberships;
            if(!world->resources || !same_resource(*world->object,*world->resources->value)) {
                // Copy only the short resource event chain. Each event owns
                // immutable mesh/material allocations, not an earlier scene.
                std::vector<const WorldResourceEvent *> retained;
                for(auto event=world->resources.get();event;event=event->previous.get()) {
                    retained.push_back(event);
                    if(event->activation_ns<=game_ns-visual_history_ns)break;
                }
                std::shared_ptr<const WorldResourceEvent> history;
                for(auto it=retained.rbegin();it!=retained.rend();++it)
                    history=std::make_shared<const WorldResourceEvent>(WorldResourceEvent{
                        (*it)->value,(*it)->activation_ns,std::move(history),(*it)->morph});
                const auto morph=reconstruct_hse && history && history->activation_ns<game_ns ?
                    prepare_hse_morph(history->value,world->object) : nullptr;
                world->resources=std::make_shared<const WorldResourceEvent>(WorldResourceEvent{
                    world->object,game_ns,std::move(history),morph});
            }
        }
        LV.visual_roster.insert_or_assign(key,SceneWork::VisualRosterEntry{*world,i,revision});
    }
    for(std::size_t i=0;i<actions.size();++i) if(auto *canvas=std::get_if<Canvas>(&actions[i])) {
        if(!canvas->owner)throw std::runtime_error("native visual canvas has no author identity");
        // Preserve the producer's draw order rather than collapsing repeated
        // parts or treating a legitimate repeated paint as a fatal invariant.
        auto key=std::pair{canvas->owner,std::size_t{0}};
        auto prior=LV.canvas_roster.find(key);
        while(prior!=LV.canvas_roster.end() && prior->second.seen==revision) {
            ++key.second;
            prior=LV.canvas_roster.find(key);
        }
        canvas->events=canvas_event(prior==LV.canvas_roster.end() ? nullptr : prior->second.canvas.events,
            canvas->ink,canvas->bounds,game_ns);
        LV.canvas_roster.insert_or_assign(key,SceneWork::CanvasRosterEntry{*canvas,i,revision});
    }
    std::vector<std::pair<std::size_t,Action>> retiring;
    for(auto at=LV.visual_roster.begin();at!=LV.visual_roster.end();) {
        auto &entry=at->second;
        if(entry.seen!=revision) {
            auto &life=*entry.world.lifetime;
            life.retire(game_ns,false);
            if(life.retirement()<game_ns-visual_history_ns) {at=LV.visual_roster.erase(at);continue;}
            // A retired draw can still be visible at a delayed display time.
            // Its camera owner may no longer be present in the EE seal.
            const auto &object=entry.world.object->source.object;
            for(const auto &state:{object.visual,object.placement_visual})
                if(state)visual_state::remember_camera(camera_sources,*state);
            retiring.emplace_back(entry.ordinal,entry.world);
            std::get<World>(retiring.back().second).authored=false;
        }
        ++at;
    }
    for(auto at=LV.canvas_roster.begin();at!=LV.canvas_roster.end();) {
        auto &entry=at->second;
        if(entry.seen!=revision) {
            entry.canvas.events=canvas_event(entry.canvas.events,{},{},game_ns);
            if(entry.canvas.events->back().activation_ns<game_ns-visual_history_ns) {
                at=LV.canvas_roster.erase(at);continue;
            }
            retiring.emplace_back(entry.ordinal,entry.canvas);
            std::get<Canvas>(retiring.back().second).authored=false;
        }
        ++at;
    }
    // Updating lifetime/camera channels leaves the prepared geometry intact.
    // Only inserting retired actions changes the topology of this tape.
    if (!retiring.empty()) actions_changed();
    insert_retired_actions(actions,retiring);
}

std::optional<ScreenSpriteRect> screen_sprite_rect(const OwnedScene &scene,const OwnedScene::Draw &draw) {
    const auto &run=draw.run;
    if (!(run.look.ct24_sprite || run.look.ct24_depth_sprite) || run.shapes!=1 || run.vertices!=6 || draw.self_source) return {};
    const auto *v=scene.raster_vertices().data()+run.first_vertex;
    const auto x0=v[0].x,y0=v[0].y,x1=v[4].x,y1=v[4].y;
    if (!(x0<x1 && y0<y1) || v[1].x!=x1 || v[1].y!=y0 || v[2].x!=x0 || v[2].y!=y1 ||
        v[3].x!=x1 || v[3].y!=y0 || v[5].x!=x0 || v[5].y!=y1) return {};
    return ScreenSpriteRect{x0,y0,x1,y1,run.scissor};
}

bool adjacent_screen_strips(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b) {
    if (a.run.effect || b.run.effect || a.run.look.ct24_depth_sprite!=b.run.look.ct24_depth_sprite) return false;
    const auto x=screen_sprite_rect(scene,a),y=screen_sprite_rect(scene,b);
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

bool adjacent_screen_triangles(const OwnedScene &scene,const OwnedScene::Draw &a,const OwnedScene::Draw &b) {
    const auto raw=[&](const OwnedScene::Draw &draw) {
        const auto &r=draw.run;const auto &l=r.look;
        return r.vertices==3 && r.shapes==1 && l.native_compose && !draw.self_source && !l.reads_fork_alpha &&
            !l.solid_screen && !l.ct24_sprite && !l.ct24_depth_sprite && !l.surface_rgb && !l.scene_rgba8 &&
            scene.setup_for(draw)[3]==PSMCT24;
    };
    if (a.run.effect || b.run.effect || !raw(a) || !raw(b))return false;
    const auto *v=scene.raster_vertices().data()+a.run.first_vertex;
    const float left=std::min({v[0].x,v[1].x,v[2].x}),right=std::max({v[0].x,v[1].x,v[2].x});
    const float top=std::min({v[0].y,v[1].y,v[2].y}),bottom=std::max({v[0].y,v[1].y,v[2].y});
    if (!(0<=left && left<right && right<=scene.logical_w && 0<=top && top<bottom && bottom<=scene.logical_h))return false;
    const auto corners=[&](const OwnedScene::Draw &draw) {
        unsigned mask=0;
        for(const auto &p:std::span(scene.raster_vertices()).subspan(draw.run.first_vertex,3)) {
            if ((p.x!=left && p.x!=right) || (p.y!=top && p.y!=bottom) || !(p.z>=0 && p.z<=1))return 0u;
            mask|=1u<<(unsigned(p.x==right)+2u*unsigned(p.y==bottom));
        }
        return mask;
    };
    const auto first=corners(a),second=corners(b),edge=first&second;
    return (first|second)==15 && (edge==0b1001 || edge==0b0110);
}

void cull_covered_screen_draws(const OwnedScene &scene,std::span<scene_snapshot_batch::Rect> bounds) {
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
                else if (look.direct_color && setup[51]==2) opaque=rect;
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
            const auto next_z=scene.setup_for(*next)[48];
            if (setup[48]>next_z || (setup[48]==next_z && next->run.look.ztest!=1)) return false;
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

bool preserves_black_clear(const OwnedScene::Draw &draw,std::span<const Vtx> vertices,
                           std::span<const std::uint32_t,kHwSetup> setup) {
    const auto &look=draw.run.look;
    const bool opaque=setup[0]==0x0a00u && setup[7]==0x100u;
    const bool over=setup[0]==0xaa08u && setup[7]==0x44100u;
    if ((!opaque && !over) || !look.zwrite || look.ztest || look.two_pass || look.mask!=7 ||
        look.reads_fork_alpha || draw.texture || draw.self_source || setup[3]!=PSMCT24 || setup[4] ||
        setup[6]!=PSMZ16S || setup[23]!=0xffffu || setup[51]>1 ||
        vertices.size()!=6 || !screen_writes_zero_depth(draw.run,setup.data())) return false;
    return std::ranges::all_of(vertices,[](const Vtx &v) {
        return v.z==0.f && v.r==0.f && v.g==0.f && v.b==0.f && v.a==128.f;
    });
}

std::optional<std::array<std::uint8_t,3>> opening_screen_rgb(const OwnedScene::Draw &draw,
        std::span<const Vtx> vertices,std::span<const std::uint32_t,kHwSetup> setup,
        unsigned width,unsigned height,unsigned logical_w,unsigned logical_h) {
    const auto &run=draw.run;
    const auto &look=run.look;
    if (!look.native_compose || look.mask!=7 || look.ztest || look.zwrite || look.two_pass ||
        draw.texture || draw.self_source || draw.destination || run.shapes!=1 || vertices.size()!=6 ||
        setup[3]!=PSMCT24 || setup[4] || setup[51]!=1 || setup[7]!=0x44100u ||
        (setup[0]&(2u|4u|64u|128u|1024u|65536u)) || !(setup[0]&2048u) ||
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
    for(std::size_t i=0,n=0;i<actions.size();++i)
        if(const auto *draw=std::get_if<Draw>(&actions[i])) {
            if(draw->run.effect)effect_ordinals.push_back({i,n});
            ++n;
        }
    effect_actions=effect_ordinals.size();
    // Effects own their exact endpoint vertices separately. Their changing
    // coordinates must not invalidate or reupload the entire static Screen
    // buffer at every game tick. Keep stable slots in the shared chart; the
    // recorder binds one compact effect buffer for those draws.
    std::vector<Vtx> static_vertices;
    std::span<const Vtx> immutable_vertices=input_vertices;
    if(!source_raster && effect_actions) {
        static_vertices.assign(input_vertices.begin(),input_vertices.end());
        for(const auto &action:actions)if(const auto *draw=std::get_if<Draw>(&action);draw && draw->run.effect)
            std::fill_n(static_vertices.begin()+draw->run.first_vertex,draw->run.vertices,Vtx{});
        immutable_vertices=static_vertices;
    }
    ::at1::VisualContent content;
    std::size_t leading_actions=source_raster ? actions.size() : 0,leading_topology_words=0;
    const auto publish=[&](std::shared_ptr<const Geometry> prepared) {
        if (prepared->raster_content) content.add(prepared->raster_content);
        static_content_key=content.key();
        geometry=std::move(prepared);
        geometry_current=true;
    };
    // An ordered source group is consumed once. It uses the same dependency
    // plan, without constructing retained identity or history-cache operands.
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
        const auto suffix_index=std::size_t(suffix-actions.begin());
        world_actions=0;
        for(std::size_t i=0;i<actions.size();++i) {
            const auto &action=actions[i];
            if(std::holds_alternative<World>(action)) {
                ++world_actions;
                if(i>suffix_index)continue;
            }
            topology.push_back(static_cast<std::uint32_t>(action.index()));
            // Time-dependent owners contribute only their selected state below.
            if(std::holds_alternative<Draw>(action) || std::holds_alternative<Copy>(action))content.add(action.index());
            if(const auto *draw=std::get_if<Draw>(&action)) {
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
                    const auto recipe=r.effect->recipe();
                    topology.insert(topology.end(),recipe.begin(),recipe.end());
                    content.add(recipe);
                }
                content.add(draw->texture ? draw->texture->content_id : 0);
                content.add(draw->self_source);content.add(draw->destination);
            } else if(const auto *copy=std::get_if<Copy>(&action)) {
                const auto &r=copy->source;
                topology.insert(topology.end(),{r.x,r.y,r.w,r.h});content.add(r);
            }
            if (&action==actions.data()+leading_actions &&
                (std::holds_alternative<Copy>(action) ||
                 (std::holds_alternative<Draw>(action) && !std::get<Draw>(action).run.effect))) {
                ++leading_actions;
                leading_topology_words=topology.size();
            }
        }
        const auto matches=[&](const Geometry &cached) {
            return cached.topology==topology && std::ranges::equal(cached.source_setups,input_setups) &&
                cached.source_vertices.size()==immutable_vertices.size() &&
                (immutable_vertices.empty() || !std::memcmp(cached.source_vertices.data(),immutable_vertices.data(),immutable_vertices.size()*sizeof(Vtx)));
        };
        if(geometry && matches(*geometry)) {publish(geometry);return;}
        for(auto at=LV.visual_geometry.begin();at!=LV.visual_geometry.end();) {
            const auto cached=at->lock();
            if(!cached) {at=LV.visual_geometry.erase(at);continue;}
            ++at;
            if(cached!=geometry && matches(*cached)) {publish(cached);return;}
        }
    }
    auto candidate=source_raster ? source_raster->plan : std::make_shared<Geometry>();
    if (source_raster) {
        candidate->bounds.clear();candidate->local_sprite_spans.clear();candidate->ordered_sprite_spans.clear();
        candidate->screen_writes={};candidate->bounded_writers=true;
        candidate->metadata.reset();candidate->metadata_words.reset();
    }
    if (!source_raster) {
        candidate->topology=topology;
        candidate->source_vertices.assign(immutable_vertices.begin(),immutable_vertices.end());
        candidate->source_setups.assign(input_setups.begin(),input_setups.end());
    }
    candidate->raster_only=!effect_actions && leading_actions==actions.size();
    if (!source_raster && (!input_vertices.empty() || !input_setups.empty())) {
        // These immutable bytes have already been compared on a cache hit.
        // Only new raster geometry needs a fresh content fingerprint.
        ::at1::VisualContent raster;
        raster.bytes(std::as_bytes(immutable_vertices));
        raster.bytes(std::as_bytes(std::span(input_setups)));
        candidate->raster_content=raster.key();
    }
    const auto draw_capacity=std::min(actions.size(),input_vertices.size());
    std::array<std::uint8_t,32> source_admission;
    std::vector<std::uint8_t> held_admission;
    if (!source_raster || actions.size()>source_admission.size()) held_admission.resize(actions.size());
    const auto admission=held_admission.empty() ? std::span(source_admission) : std::span(held_admission);
    std::size_t admitted=0;
    candidate->bounds.reserve(draw_capacity);
    // Only the most recent source snapshot can supply a self-sampling draw.
    std::size_t source_copy=actions.size();
    for (std::size_t i=0;i<actions.size();++i) {
        const auto &action=actions[i];
        if (std::holds_alternative<World>(action)) continue;
        const auto *draw=std::get_if<Draw>(&action);
        if (!draw) {
            const auto *copy=std::get_if<Copy>(&action);
            if (copy)source_copy=i;
            else if (std::holds_alternative<Canvas>(action))candidate->canvas_actions.push_back(i);
            else candidate->bounded_writers=false;
            continue;
        }
        if (draw->self_source && source_copy<actions.size()) {
            candidate->sampled_source_copies.push_back(source_copy);
            source_copy=actions.size();
        }
        const bool snapshots=draw->destination || scene_copy_exact_depth(draw->run.look);
        const auto vertices=std::span(input_vertices).subspan(draw->run.first_vertex,draw->run.vertices);
        const auto *sc=draw->run.scissor;
        std::array box{sc[0],sc[1],sc[2],sc[3]};
        if (vertices.empty()) throw std::logic_error("Screen draw has no retained vertices");
        if (!source_raster && !draw->run.effect && !i)candidate->opening_rgb=opening_screen_rgb(*draw,vertices,setup_for(*draw),width,height,logical_w,logical_h);
        if (!source_raster && !draw->run.effect && i==candidate->black_clear_prefix && preserves_black_clear(*draw,vertices,setup_for(*draw)))
            ++candidate->black_clear_prefix;
        const auto &look=draw->run.look;
        // Source admission already clipped ordinary writers. Only a snapshot
        // needs a new footprint; retained damage/culling needs every footprint.
        const bool sampled_bounds=!draw->run.effect && (snapshots || (!source_raster && (look.ct24_sprite || look.ct24_depth_sprite)));
        const bool pixel_local=!draw->run.effect && !source_raster && !sampled_bounds && setup_for(*draw)[3]==PSMCT24 &&
            !draw->self_source && !look.reads_fork_alpha &&
            std::ranges::all_of(vertices,[](const Vtx &v) { return v.z>=0.f && v.z<=1.f; });
        if (sampled_bounds || pixel_local) {
            const auto scissor=box;
            const double logical[]{double(logical_w),double(logical_h)};
            const double ratio[]{double(width)/logical[0],double(height)/logical[1]};
            for(unsigned axis=0;axis<2;++axis) {
                const auto at=[&](const Vtx &v){return double(axis ? v.y : v.x);};
                auto lo=at(vertices.front()),hi=lo;
                for(const auto &v:vertices) {
                    const auto value=at(v);
                    if(!std::isfinite(value))candidate->bounded_writers=false;
                    lo=std::min(lo,value);hi=std::max(hi,value);
                }
                // Ordinary CT24 writes have the same unit-W Screen projection.
                // Use raster coverage rather than the hardware scissor as their
                // retained damage bound. Uncertain clip edges keep the scissor.
                if (!sampled_bounds && (!candidate->bounded_writers || !logical[axis] || lo<0 || hi>logical[axis])) {
                    box=scissor;
                    break;
                }
                if(!std::isfinite(lo) || !std::isfinite(hi))continue;
                const auto pad=scene_snapshot_batch::raster_pad;
                const auto first=std::max(double(box[axis]),std::floor(lo*ratio[axis])-pad);
                const auto end=std::min(double(box[axis])+box[axis+2],std::ceil(hi*ratio[axis])+pad);
                if(end<=first) {box[axis+2]=0;break;}
                box[axis]=static_cast<std::uint32_t>(first);box[axis+2]=static_cast<std::uint32_t>(end-first);
            }
        }
        candidate->bounds.push_back({box[0],box[1],box[2],box[3]});
        if(candidate->bounds.back().area())candidate->screen_writes=scene_snapshot_batch::unite(
            candidate->screen_writes,candidate->bounds.back());
        admission[admitted++]=!draw->run.effect && held_field_material(*draw,vertices,*this,candidate->bounds.back());
        if (!source_raster) {
            bool ready=true;
            const auto pipeline=[&](At1VkRenderPipeline p,const Look &,bool,std::uint32_t,std::uint32_t){ready &= p!=nullptr;};
            if(draw->run.look.two_pass)record_split_shapes(draw->run,draw->run.look,0,pipeline);
            else ready=pipeline_for(draw->run.look,false)!=nullptr;
            if (!ready) throw std::runtime_error("Cannot prepare retained Screen raster pipeline");
        }
    }
    if(!input_vertices.empty()) {
        if (!source_raster && !effect_actions) cull_covered_screen_draws(*this,candidate->bounds);
        candidate->view_words={float(logical_w),float(logical_h),float(height),0};
        // A roster edit invalidates the action plan, not the immutable GPU
        // inputs. Retain the previous owner's exact ranges where possible;
        // consult only the same recent live geometry window as Field.
        if (!source_raster) {
            const auto adopt_screen=[&](const Geometry &prior) {
                if (!candidate->vertices && prior.vertices &&
                    prior.source_vertices.size()==immutable_vertices.size() &&
                    !std::memcmp(prior.source_vertices.data(),immutable_vertices.data(),immutable_vertices.size()*sizeof(Vtx)))
                    candidate->vertices=prior.vertices;
                if (!candidate->setups && prior.setups && std::ranges::equal(prior.source_setups,input_setups))
                    candidate->setups=prior.setups;
                if (!candidate->view && prior.view && prior.view_words==candidate->view_words)
                    candidate->view=prior.view;
            };
            if (geometry) adopt_screen(*geometry);
            for (const auto &weak:LV.visual_geometry | std::views::reverse | std::views::take(4)) {
                if (candidate->vertices && candidate->setups && candidate->view) break;
                if (auto prior=weak.lock(); prior && prior!=geometry) adopt_screen(*prior);
            }
            if (!candidate->vertices)
                candidate->vertices=upload_scene_range(device,std::as_bytes(immutable_vertices),At1VkBufferUsage_Vertex);
            if (!candidate->setups)
                candidate->setups=upload_scene_range(device,std::as_bytes(std::span(input_setups)),At1VkBufferUsage_Storage);
            if (!candidate->view)
                candidate->view=upload_scene_range(device,std::as_bytes(std::span(candidate->view_words)),At1VkBufferUsage_Uniform);
            if (!candidate->vertices || !candidate->setups || !candidate->view)
                throw std::runtime_error("Cannot upload retained Screen vertices, setups or view");
        }
        if(!source_raster && effect_actions && g_gpu.field_ordered)
            candidate->field_admission.assign(admission.begin(),admission.begin()+admitted);
        candidate->fields=plan_held_fields(actions,candidate->bounds,admission.first(admitted),
            bool(source_raster),g_gpu.field_ordered!=nullptr);
        const auto first_other=std::ranges::find_if_not(actions,[&](const Action &action) {
            const auto *draw=std::get_if<Draw>(&action);
            if (!draw || draw->run.effect || draw->self_source || !draw->texture) return false;
            const auto &run=draw->run;
            if (run.look.ct24_sprite) return true;
            // These writers leave both cleared depth planes at exactly +0,
            // including seams and clipped samples. A seed or a continued
            // physical recording still needs their authored depth writes.
            if (!run.look.ct24_depth_sprite || setup_for(*draw)[48]!=0) return false;
            return std::ranges::all_of(std::span(input_vertices).subspan(run.first_vertex,run.vertices),
                [](const Vtx &v){return std::bit_cast<std::uint32_t>(v.z)==0;});
        });
        candidate->zero_depth_sprite_end=std::size_t(first_other-actions.begin());
        // A mixed scene can have a complete HUD sprite stack after World.
        // Opaque, cutout and additive sprites keep their place among the
        // fractional readers. Both in-place routes use the same source and
        // per-draw destination admission; storage owns only RGB, never Z.
        const auto plan_sprites=[&](auto &spans,bool storage) {
            for (std::size_t i=0,n=0;i<actions.size();) {
                const auto first=i;
                scene_snapshot_batch::Rect area{};
                bool reads=false;
                for (;i<actions.size();++i,++n) {
                    const auto *draw=std::get_if<Draw>(&actions[i]);
                    if (!draw || draw->run.effect || !(draw->run.look.ct24_sprite || draw->run.look.ct24_depth_sprite) || draw->self_source || !draw->texture ||
                        (draw->destination && (draw->run.vertices!=6 || setup_for(*draw)[51]))) break;
                    if (storage) {
                        const auto &look=draw->run.look;
                        const auto mode=setup_for(*draw)[51];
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
                    }
                }
                if (reads)spans.push_back({first,i,area});
                if (i<actions.size()) { n+=std::holds_alternative<Draw>(actions[i]);++i; }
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
                    // Four geometries cover the cache's maximum number of
                    // resident prefixes without scanning older publications.
                    for (const auto &weak:LV.visual_geometry | std::views::reverse | std::views::take(4)) {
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
            const auto append=[&](std::span<const std::array<std::uint32_t,8>> shapes,scene_snapshot_batch::Rect bounds={}) {
                const auto offset=(words.size()*4+alignment-1)/alignment*alignment;
                words.resize(offset/4);
                words.insert(words.end(),{static_cast<std::uint32_t>(shapes.size()),0,0,0,bounds.x,bounds.y,bounds.w,bounds.h});
                for(const auto &shape:shapes)words.insert(words.end(),shape.begin(),shape.end());
                return HeldFieldWave::Binding{offset,words.size()*4-offset,binding_index++};
            };
            for(auto &wave:candidate->fields) {
                wave.binding=append(wave.shapes,source_raster ? wave.batches.front().bounds : scene_snapshot_batch::Rect{});
                for(auto &batch:wave.batches)
                    batch.binding=source_raster ? wave.binding :
                        append(std::span(wave.shapes).subspan(batch.first,batch.count),batch.bounds);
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
                for (const auto &weak:LV.visual_geometry | std::views::reverse | std::views::take(4)) {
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
    // Both a held canvas and CT24 Screen feedback read only the destination
    // at the pixel they write. Other action types can observe a wider region.
    candidate->pixel_local_screen=!source_raster && candidate->bounded_writers && candidate->fields.empty() &&
        std::ranges::all_of(actions,[&](const Action &action) {
            if (std::holds_alternative<Canvas>(action))return true;
            const auto *draw=std::get_if<Draw>(&action);
            if(!draw || draw->self_source || draw->run.look.reads_fork_alpha || setup_for(*draw)[3]!=PSMCT24)return false;
            // The moving geometry is now bounded at output time. Only
            // pixel-local, ordinary Screen effects enter damage repair.
            if(draw->run.effect) {
                const auto &look=draw->run.look;
                return !draw->source && !draw->material && !look.surface_rgb && !look.captured_band &&
                    !look.zwrite && !look.ztest && !look.two_pass && !look.sloped_depth && !look.live_exact_depth;
            }
            return true;
        });
    if (!source_raster) LV.visual_geometry.push_back(candidate);
    publish(std::move(candidate));
}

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
    world_actions=source.world_actions;effect_actions=source.effect_actions;
    effect_ordinals=source.effect_ordinals;effect_upload.reset();
    held_vertices.clear(); held_setups.clear(); topology.clear();
    roster_revision=0;
    events_published=false; fixed_lifetimes=true; fixed_publication.reset();
    paint_owner.lifetime=source.paint_owner.lifetime;
    paint_owner.submitted_output.reset();
}
} // namespace live
} // namespace ps2::renderer::gpu::hw
