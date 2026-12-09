// Native scene lifecycle and source/visual publication API.
#include "scene/internal.hpp"

namespace ps2::renderer::gpu::hw {

bool scene_init(Context &ctx) {
    live::world_uv_releases.reopen();
    if (!init_scene(ctx)) return false;
    live::surface_resampler.prepare(ctx.device);
    FixedRasterInputs fixed;
    if (!prepare_field_inputs(fixed)) return false;
    prepare_map_inputs(ctx,fixed);
    // Field and ordered-map programs used to occupy a serial tail after
    // the compiler lanes had joined. Submit their signatures to those same
    // bounded lanes, then publish only cheap immutable material instances.
    field_materials(fixed,PipelineUse::Collect);
    map_materials(fixed,PipelineUse::Collect);
    prepare_scene_pipelines();
    prepare_native_scene_pipelines();
    compile_raster_programs();
    field_materials(fixed,PipelineUse::Draw);
    map_materials(fixed,PipelineUse::Draw);
    return true;
}

void scene_reset_work() {
    using namespace live;
    scene_refuse("no full clear");
    SC.triangles = SC.rgba8_draws = SC.sprites = SC.canvases = 0;
    SC.non_movie_source = false;
    std::fill_n(SC.culprit, 6, 0u);
    SC.boundary = 0;
    SC.scanning_current = false;
    SC.selecting_waiting_bank = false;
    SC.wide_scanout = false;
    SC.classic_scanout = false;
    SC.prepared_back_bank = false;
    SC.selection = nullptr;
}

void scene_reset(bool source_replaced) {
    live::saved_colors.clear();live::saved_depths.clear();
    if (source_replaced) live::reset_scene_binding_caches();
    scene_dialogue_retire();
    authored_scene::invalidate_layout();
    scene_visual_reset();
    if(source_replaced) {
        live::LV.world_resources.clear();live::LV.world_states.clear();
        live::world_geometry_pages.reset();live::world_index_streams={};
        live::LV.world_images.clear();live::LV.world_image_cursor={};
        live::world_material_buffers.clear();live::world_material_cursor={};live::world_material_device=nullptr;
        live::world_materials.reset();
        live::LV.world_sample_pose_pages={};live::LV.world_indirect_input_pages={};live::LV.world_vertex_pages={};
        live::world_parameters.reset();
        live::world_floor_polygons.reset();live::world_floor_indices.reset();live::world_identity_roster.reset();live::world_single_pose_roster.reset();
        live::world_camera_leases={};live::next_world_camera=live::last_world_camera=0;live::world_cameras.reset();
        live::world_models.reset();live::field_model_parameters={};
        for(auto &arena:live::world_uv_values)arena.reset();
        live::world_uv_operations.reset();live::world_uv_constants.reset();
        live::world_uv_literals.clear();live::world_uv_literal_cursor={};
    }
    live::scene_party.discard();
    live::scene_portrait_discard(live::PortraitDiscard::All);
    for (auto &scene : live::retained_scenes()) scene.invalidate();
    live::SC.last_wide_source = 0;
    scene_reset_work();
}

void scene_retain_work(bool reusable, bool awaiting_source ) {
    using namespace live;
    auto *slot = &native_targets.at(SC.gen->color_resource);
    // The evicted slot's texture may immediately become SC.gen again. Its
    // old retained proof cannot follow it into that new use of the storage.
    scene_portrait_forget_retained(*slot);
    for(auto &g:scene_party.groups) if(g.count && !g.attachment) {
        if(g.retained && slot->gen && g.gen==slot->gen->id) g.discard();
        else if(!g.retained && reusable && awaiting_source && SC.widescreen && SC.gen &&
                g.gen==SC.gen->id && g.target==portrait_target()) g.retained=true;
    }
    if (reusable && SC.widescreen && SC.logical_w == 640 && SC.gen &&
        (awaiting_source || (SC.non_movie_source && SC.boundary))) {
        for (auto &g : scene_portraits.groups)
            if (g.count && g.count == g.source.reserved / 2 && !g.retained &&
                g.seal == kNoPortraitField && g.gen == SC.gen->id && g.target == portrait_target())
                g.retained = true;
    }
    // Earlier SceneSeal ops retain the same texture address. Future
    // clears/writes are encoded after those copies, in command order.
    SC.gen.swap(slot->gen);
    slot->depth = SC.depth;
    slot->boundary = SC.boundary;
    slot->awaiting_source = awaiting_source || (reusable && !SC.boundary);
    slot->color_format=SC.color_format;slot->depth_format=SC.depth_format;
    slot->triangles = SC.triangles; slot->rgba8_draws = SC.rgba8_draws;
    slot->sprites = SC.sprites; slot->canvases = SC.canvases;
    slot->non_movie_source = SC.non_movie_source;
    slot->prepared_color = SC.prepared_color();
    slot->wide_clear = SC.wide_clear;
}

live::DeferredScene *scene_retained_target(std::uint64_t resource,std::uint64_t depth_resource,
                                                   bool needs_depth) {
    using namespace live;
    if(!resource || SC.selection || LV.prepared || LV.cursor)return nullptr;
    if(!saved_colors.empty())admit_saved_color(resource);
    auto *bank=retained_color(resource);
    if(!bank || (bank->gen->admitted_layout==authored_scene::layout.load(std::memory_order_relaxed) &&
       !bank->gen->chart_pending && bank->gen->scale!=LV.ctx.scale))return nullptr;
    if(needs_depth && (!depth_resource || !bank->depth || !bank->gen->depth_owner ||
       !bank->gen->depth || bank->gen->depth_owner->resource!=depth_resource))return nullptr;
    return bank;
}

bool scene_resume_retained(live::DeferredScene *target) {
    using namespace live;
    if (!target) return false;
    // Both the invalid current Gen and the Gen evicted by a bank swap can
    // still be named by a pending SceneFork or draw. Keep them on the tape
    // until scene_submitted, rather than destroying them on assignment.
    if (SC.gen) LV.retired.reserve(LV.retired.size()+1);
    auto next=std::move(*target);
    target->invalidate();
    if (SC.valid && SC.gen) {
        scene_retain_work(true,true);
        scene_portrait_discard(PortraitDiscard::Current);
        scene_party.discard_unfinished_picture();
    }
    if (SC.gen) LV.retired.push_back(std::move(SC.gen));
    SC.gen=std::move(next.gen);
    SC.gen->dialogue_paint={}; // this retained color is entering a new write lifetime
    SC.gen->portrait_paint={};
    SC.width=SC.gen->w;SC.height=SC.gen->h;
    SC.logical_w=SC.gen->logical_w;SC.logical_h=SC.gen->logical_h;
    SC.widescreen=SC.gen->widescreen;
    SC.x_scale=SC.gen->x_scale;
    SC.color_format=next.color_format;SC.depth_format=next.depth_format;
    SC.depth=next.depth; SC.valid=true;
    SC.triangles=next.triangles; SC.sprites=next.sprites; SC.canvases=next.canvases;
    SC.rgba8_draws=next.rgba8_draws;
    SC.non_movie_source=next.non_movie_source; SC.boundary=next.boundary;
    SC.wide_clear=next.wide_clear; SC.prepared_back_bank=true;
    for (auto &group:scene_portraits.groups)
        if (group.count && group.retained && group.gen==SC.gen->id &&
            group.target==portrait_target()) group.retained=false;
    for (auto &group:scene_party.groups)
        if (group.count && group.retained && group.gen==SC.gen->id &&
            group.target==portrait_target()) group.retained=false;
    return true;
}

void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen, float x_scale) {
    using namespace live;
    const SceneOutput next{width,height,logical_w,logical_h,widescreen,x_scale};
    SC.selection=nullptr;
    if(scene_output==next) return;
    scene_dialogue_cancel();
    authored_scene::invalidate_layout();
    scene_portrait_discard(PortraitDiscard::Unsealed);
    scene_party.discard_unfinished_picture(true);
    scene_output=next;
    if(!SC.valid) {
        SC.width=width;SC.height=height;SC.logical_w=logical_w;SC.logical_h=logical_h;
        SC.widescreen=widescreen;SC.x_scale=x_scale;
    }
    SC.last_wide_source=0;
}

void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen) {
    scene_extent(width,height,logical_w,logical_h,widescreen,
                 widescreen ? ::at1::camera::wide_x_scale : ::at1::camera::classic_x_scale);
}

ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source, bool audit) {
    using namespace live;
    const Gen *color_owner=nullptr;
    const auto compatible=[&](const Gen *g) {
        if (!g || !d.color_resource || g->color_resource!=d.color_resource) return false;
        color_owner=g;
        return g->color && d.width==g->logical_w && d.height==g->logical_h;
    };
    if(!saved_colors.empty())admit_saved_color(d.color_resource);
    const bool current=SC.valid && compatible(SC.gen.get());
    auto *bank=current ? nullptr : retained_color(d.color_resource);
    if(bank && !compatible(bank->gen.get()))bank=nullptr;
    SC.selection=current ? demand_chart(*SC.gen) : bank ? demand_chart(*bank->gen) : nullptr;
    SC.scanning_current=current;
    SC.selecting_waiting_bank=bank && bank->awaiting_source;
    SC.non_movie_source=non_movie_source;
    SC.selection_allows_motion=non_movie_source || d.classic_projected_scene;
    SC.boundary=d.source_frame;
    SC.wide_scanout=SC.selection && SC.selection->widescreen;
    SC.classic_scanout=SC.selection && !SC.selection->widescreen;
    SC.selection_allows_pointer=non_movie_source || (SC.classic_scanout && d.classic_ui_source);
    if(bank) {bank->boundary=d.source_frame;bank->awaiting_source=false;bank->non_movie_source=non_movie_source;}
    ScenePicture picture{};
    if(SC.selection) {
        picture={static_cast<std::uint32_t>(SC.selection->w),static_cast<std::uint32_t>(SC.selection->h),
            current ? SC.triangles : bank->triangles,current ? SC.rgba8_draws : bank->rgba8_draws,
            current ? SC.sprites : bank->sprites,current ? SC.canvases : bank->canvases};
    }
    const auto *owner=SC.selection ? SC.selection : color_owner;
    if(owner) {
        picture.generation=owner->id;
        picture.owner_width=owner->logical_w;picture.owner_height=owner->logical_h;
    }
    using Selection=ScenePicture::Selection;
    if(SC.selection) picture.selection=current ? Selection::current : Selection::retained;
    else if(owner) {
        if(!owner->color) picture.selection=Selection::no_image;
        else if(owner->logical_w!=d.width || owner->logical_h!=d.height) picture.selection=Selection::logical_extent;
        else picture.selection=Selection::no_chart;
    }
    if(audit && !SC.selection) std::copy_n(SC.culprit,6,picture.detail);
    return picture;
}

std::uint64_t scene_encounter_field(std::uint64_t resource) {
    if(const auto *g=surface_generation(resource,false))return g->encounter_field;
    return 0;
}

void scene_position(std::uint32_t commands) { live::LV.at = commands; }

SceneAttachment scene_attachment(std::uint32_t logical_w,std::uint32_t logical_h,std::uint64_t color,std::uint64_t depth) {
    using namespace live;
    if (!SC.on || !SC.valid || !SC.gen || SC.selection || LV.prepared || LV.cursor)return {};
    // The logical chart does not change during native chart demand. Reject
    // an incompatible writer without touching the old color/depth owners.
    if ((color || depth) && (SC.gen->color_resource!=color || !SC.gen->depth_owner || SC.gen->depth_owner->resource!=depth))return {};
    if ((logical_w || logical_h) && (logical_w!=SC.logical_w || logical_h!=SC.logical_h))return {};
    demand_chart(*SC.gen);
    if (!SC.depth || !SC.gen->color || !SC.gen->depth)return {};
    if (!writable_scene(SC.gen.get(),SceneForkReason::authored)) return {};
    return {SC.gen->color, SC.gen->depth, SC.gen->id,
            SC.width, SC.height, SC.logical_w, SC.logical_h, SC.x_scale};
}

SceneAttachment scene_attachment_for_color(std::uint64_t resource) {
    if(!resource || !live::SC.gen || live::SC.gen->color_resource!=resource)return {};
    return scene_attachment();
}

void scene_visual_audit(std::uint64_t picture) noexcept { live::LV.motion_audit=picture; }

void scene_close_visual_roster(std::int64_t game_ns) {
    using namespace live;
    if (!LV.visual_roster_revision || LV.visual_roster_end) return;
    // A complete physical-only source replaces the independent composition
    // at its authored time. Keep both histories for earlier sample requests.
    LV.visual_roster_end=game_ns;
    LV.closed_roster_revision=LV.visual_roster_revision;
    for (auto &[key,entry]:LV.visual_roster)
        entry.world.lifetime->retire(game_ns,false);
    for (auto &[key,entry]:LV.canvas_roster)
        entry.canvas.events=OwnedScene::canvas_event(entry.canvas.events,{},{},game_ns);
}

std::optional<VisualPublication> take_visual_scene(std::uint64_t picture,std::uint64_t layout,std::int64_t game_ns) {
    if(game_ns<0)throw std::invalid_argument("Visual publication requires authored game time");
    auto &sealed=live::LV.sealed_motion;
    if (!sealed || !picture || !layout || sealed->picture!=picture || sealed->layout!=layout) return {};
    // A physical receipt has no deferred events or scene to mutate.
    if (!sealed->scene) return std::exchange(sealed,std::nullopt);
    // Admission has sole mutation authority until this first publication.
    // Repeated selection of an already published owner never rewrites it.
    auto &scene=const_cast<live::OwnedScene &>(static_cast<const live::OwnedScene &>(*sealed->scene));
    if (!scene.picture) scene.picture=picture;
    if(!scene.events_published) {
        if(!sealed->fixed_sample_ns)scene.publish_events(game_ns);
        else if(!scene.fixed_lifetimes) {
            // Bind even unregistered physical actions before a reader gets the
            // tape. A later range retirement updates only their atomic boundary.
            for(auto &action:scene.actions)
                if(auto *world=std::get_if<live::OwnedScene::World>(&action))world->initialize_lifetime(true);
            scene.fixed_lifetimes=true;
        }
    }
    // Retirements may insert time-dependent owners in a newly sealed Screen.
    sealed->source_pixels_current &= scene.geometry_current;
    if (!scene.geometry_current) sealed->source_recording.reset();
    // Geometry, pipelines and immutable uploads belong to this source seal.
    // A physical reader and a visual sample may now inspect it simultaneously.
    scene.prepare_source();
    // Frozen Screen operations can prove equivalence across sample times
    // only when the complete tape starts at its own clear. A materialized
    // seed can contain pixels from an independently authored scene time.
    sealed->source_pixels_sample_invariant=scene.geometry->raster_only && !scene.seed;
    if (sealed->fixed_sample_ns) {
        if (!scene.fixed_publication) {
            auto snapshot=live::acquire_composition();
            snapshot->capture_fixed(scene);
            scene.fixed_publication=std::move(snapshot);
        }
        sealed->scene=scene.fixed_publication;
    }
    return std::exchange(sealed,std::nullopt);
}

bool scene_accepts_authored(std::uint64_t generation) noexcept {
    using namespace live;
    // The writer must already hold an attachment from scene_attachment().
    // Checking a stale generation or an invalid frontier must not acquire a
    // different chart, fork its color, or invalidate another writer's seal.
    return generation && SC.on && SC.valid && SC.gen && !SC.selection &&
        !LV.prepared && !LV.cursor && SC.depth && SC.gen->color && SC.gen->depth &&
        SC.gen->id==generation && SC.gen->sealed_color.expired() &&
        SC.gen->admitted_layout==authored_scene::layout.load(std::memory_order_relaxed) &&
        (LV.ops.empty() || LV.ops.back().after<=LV.at);
}

bool scene_append(std::uint64_t generation, std::shared_ptr<const void> owned, RecordSceneWork record,
                  SceneDepthAccess depth,const ::at1::effect_author::Group *recipe,
                  std::shared_ptr<const ::at1::vulkan_scene::EffectRenderer::Recording> resident) {
    using namespace live;
    const bool typed=bool(resident) && !owned && !record;
    const bool callback=!resident && bool(owned) && record;
    if ((!typed && !callback) || !scene_accepts_authored(generation)) return false;
    // Let the tape grow geometrically; reserving just one extra slot on
    // every append can repeatedly copy the full tape. Commit both entries
    // or undo the owned entry if tape insertion fails.
    const auto index=LV.authored.size();
    SceneWork::AuthoredWork entry{std::move(owned),record,{},0,{}};
    entry.resident=std::move(resident);
    // Typed effects retain the group consumed by their visual owner. There
    // is no optional capture that may disappear under allocation pressure.
    bool motion_draw=false;
    if(typed && (!recipe || recipe->surfaces.empty() || recipe->passes.empty()))
        throw std::invalid_argument("Authored visual work has no owner group");
    if (recipe && !recipe->surfaces.empty() && !recipe->passes.empty()) {
        namespace author=::at1::effect_author;
        const auto clear=std::holds_alternative<author::Clear>(recipe->passes.front());
        const auto draws=std::span(recipe->passes).subspan(clear ? 1 : 0);
        motion_draw=!draws.empty() && std::ranges::all_of(draws,[](const auto &p) {
            if (const auto *mesh=std::get_if<author::MeshDraw>(&p)) return motion_draw_identity(*mesh);
            if (const auto *quad=std::get_if<author::ImageQuad>(&p)) return motion_draw_identity(*quad);
            return false;
        });
        motion_draw |= entry.resident && entry.resident->source_owner() && entry.resident->source_lifetime();
        entry.motion=entry.resident ? entry.resident->authored_group() : nullptr;
        if(!entry.motion)entry.motion=std::make_shared<const author::Group>(*recipe);
        entry.motion_layout=authored_scene::layout.load(std::memory_order_acquire);
    }
    try {
        LV.authored.push_back(std::move(entry));
        auto &op=push_op(LOp::Authored,SC.gen.get());
        // A temporary read between acquire and append may issue a new seal
        // serial even after its lease is released. Only the committed write
        // invalidates that exact version.
        op.g->sealed_color_serial=0;
        op.g->requires_visual_scene |= typed;
        op.param=static_cast<std::uint32_t>(index);
        op.surface_layout.depth=depth==SceneDepthAccess::may_write;
        invalidate_surface_versions(true,op.surface_layout.depth);
        pointer_color_write(*op.g,ps2::renderer::input_source_frame());
        op.motion_marked=motion_draw && bool(LV.authored.back().motion);
        op.motion_owner_written=op.motion_marked || (recipe && std::ranges::any_of(recipe->passes,[](const auto &pass) {
            if (const auto *m=std::get_if<::at1::effect_author::MeshDraw>(&pass)) return motion_draw_identity(*m);
            if (const auto *q=std::get_if<::at1::effect_author::ImageQuad>(&pass)) return motion_draw_identity(*q);
            return false;
        }));
        if (op.motion_marked) {
            op.g->last_motion_op=LV.ops.size();
            op.picture_layout=LV.authored.back().motion_layout;
        }
    } catch (const std::bad_alloc &) {
        if (LV.authored.size()!=index) LV.authored.pop_back();
        throw;
    }
    return true;
}

bool scene_pending() { return live::SC.on && live::LV.cursor < live::LV.ops.size(); }

bool scene_needs_encoder() noexcept { return live::LV.cursor<live::LV.device_work_end; }

bool scene_has_logical_prefix(std::uint32_t upto) noexcept {
    using namespace live;
    return scene_before(upto) && logical_source_step(std::span(LV.ops).subspan(LV.cursor),upto);
}

bool scene_encoded_work() noexcept { return live::LV.encoded_work; }

bool scene_before(std::uint32_t command) { return live::LV.cursor < live::LV.ops.size() && live::LV.ops[live::LV.cursor].after <= command; }

std::shared_ptr<std::atomic_bool> take_scene_prefix_receipt() {
    return std::exchange(live::LV.capture_receipt,{});
}

void scene_submitted() {
    live::LV.capture_receipt.reset();
    live::LV.canvas_storage.outlines.clear();
    using namespace live;
    LV.applied_raster={};
    // The tape and its bank-specific inputs can retire together. The exact
    // setup range, sampler and immutable texture still identify a reusable set.
    source_scene_bindings().release_surface_inputs(LV.dummy_depth);
    scene_dialogue_cancel();
    // The async source owner drains this handoff before encoding the next
    // source. Visual evaluation submits or discards its encoder while its
    // scene is still leased. Once the pool is sole owner, a later overwrite
    // is therefore ordered after all earlier GPU uses, without a GPU wait.
    for (auto &slot:LV.feedback_resources.slots) if (slot.storage) slot.handed_off=true;
    for (auto &slot:LV.canvas_storage.slots) if (slot.ink) slot.handed_off=true;
    LV.prepared = false;
    scene_portrait_discard(PortraitDiscard::All);
    ++scene_portraits.recording;
    scene_portraits.closed = false;
    scene_party.discard();
    scene_party.closed=false;
    for (const auto &op : LV.ops) {
        if (op.kind != LOp::SceneCanvas) continue;
        at1VkDescriptorSetRelease(op.canvas_group);
    }
    // All recorded SourceCopy/Draw pairs are complete. Scratch is not part
    // of a sealed color lease; keep its allocation even if that Gen retires.
    recycle_source_snapshot(SC.gen.get());
    for (auto &bank:retained_scenes()) recycle_source_snapshot(bank.gen.get());
    for (auto &old:LV.retired) recycle_source_snapshot(old.get());
    LV.ops.clear();
    LV.planned_clears=LV.device_work_end=0;LV.frozen_sources.clear();LV.frozen_frontier=~0u;
    LV.authored.clear();
    LV.sealed_colors.clear();
    LV.cursor = 0;
    LV.vertices.clear();
    LV.setups.clear();
    LV.material_sources.clear();
    LV.runs.clear();
    // Keep repeated extents warm across idle frames. A resize or budget
    // pressure reclaims idle slots, and encoded commands retain those views.
    ++LV.shadow_recording;
    // Invalid targets have no remaining draw or scanout proof. Encoded work
    // and the alias bridge retain their own references.
    const auto registered=surface_owners.size();
    decltype(saved_depths) orphaned_depths;
    for(auto it=surface_owners.begin();it!=surface_owners.end();) {
        if(!it->second.expired() || (SC.gen && SC.gen->color_resource==it->first) ||
           (SC.selection && SC.selection->color_resource==it->first)) {++it;continue;}
        const auto color=it->first;
        if(auto bank=native_targets.find(color);bank!=native_targets.end()) {
            if(bank->second.gen)LV.retired.push_back(std::move(bank->second.gen));
            native_targets.erase(bank);
        }
        if(auto saved=saved_colors.find(color);saved!=saved_colors.end()) {
            orphaned_depths.insert(saved_depths.extract(saved->second->depth_resource));
            saved_colors.erase(saved);
        }
        it=surface_owners.erase(it);
    }
    if(surface_owners.size()!=registered) {
        // Compact the published order once for the whole retirement. An
        // untouched sibling still owns its checkpoint Z, even if another
        // color just expired. Move its existing map node back without copying
        // or reallocating the plane; only unclaimed nodes are destroyed.
        std::erase_if(source_surfaces,[&](const auto &surface) {
            if(surface.color && !native_targets.contains(surface.color))return true;
            if(!orphaned_depths.empty())saved_depths.insert(orphaned_depths.extract(surface.depth));
            return false;
        });
    }
    std::erase_if(withdrawn_targets,[](std::uint64_t color) {
        const auto it=native_targets.find(color);
        if(it==native_targets.end())return true;
        auto &bank=it->second;
        if(bank.owned() || (bank.gen && bank.gen.get()==SC.selection))return false;
        if(bank.gen)LV.retired.push_back(std::move(bank.gen));
        native_targets.erase(it);
        return true;
    });
    // After handoff, retired generations can supply spare backing. Earlier
    // commands own their views and run before any use by the next source.
    // make_gen still requires the separate presentation/alias lease to expire.
    constexpr std::uint64_t pool_limit = 128ull<<20;
    const auto bytes = [](const Gen &g) {
        return std::uint64_t(g.w)*g.h*(4u+(g.depth_owner?12u:0u))+g.source_snapshot_bytes;
    };
    // A recycled backing never reuses a prior author recipe, captured
    // paint, checkpoint value or input geometry. Keeping these owners in
    // the pool pins textures, descriptors and old scene seeds outside the
    // backing budget. Selected generations and live shared-Z writers are
    // excluded; actual queued/display readers own their independent leases.
    const auto release_history=[](Gen &g) {
        g.motion.reset();
        g.published_scene.reset();
        g.pending_visual.reset();
        g.source_paint={};
        g.saved_color.reset();
        g.pointer_author.reset();
        g.pointer_geometry.reset();
        g.pointer_roster={};
    };
    std::uint64_t pooled_bytes=0;
    for (const auto &spare:LV.recycled) if (spare) {
        if (spare.get()!=SC.selection) release_history(*spare);
        pooled_bytes+=bytes(*spare);
    }
    std::vector<std::unique_ptr<Gen>> depth_writers;
    for (auto &retired:LV.retired) {
        if (!retired) continue;
        // The last writer can outlive its color registration while another
        // bank still owns this Z. Its recipe alone can reconstruct that Z.
        if (retired->visual_dirty && retired->pending_visual->uses_shared_source_depth() &&
            retired->depth_owner.use_count()>1 &&
            retired->depth_owner->pending_banks.back()==retired.get()) {
            retired->color_retired=true;
            depth_writers.push_back(std::move(retired));
            continue;
        }
        if (retired->obsolete_extent) continue;
        // A spare allocation is not the former checkpoint owner.
        retired->discard_deferred();
        if (retired.get()!=SC.selection) release_history(*retired);
        retired->checkpoint_color={};
        if(retired->depth_owner && retired->depth_owner.use_count()==1)
            retired->depth_owner->checkpoint_z={};
        // Ordered feedback groups pin both images. Commands retain their own
        // references after handoff; spare backing must not retain old groups.
        if (retired->ordered_feedback) at1VkDescriptorSetRelease(std::exchange(retired->ordered_feedback,nullptr));
        retired->ordered_feedback_views={};
        if (retired->field_color_input) at1VkDescriptorSetRelease(std::exchange(retired->field_color_input,nullptr));
        retired->field_input_view=nullptr;
        // A color fork shares the working Z plane. Keep only the detached
        // color backing so each retired color does not consume another Z
        // plane's worth of the spare budget.
        if (retired->depth_owner.use_count()>1) {
            retired->depth_owner.reset();
            retired->depth=nullptr;
        }
        const auto retired_bytes=bytes(*retired);
        if (retired_bytes>pool_limit) continue;
        auto slot=std::ranges::find_if(LV.recycled,[](const auto &spare){ return !spare; });
        // Replace older spares under pressure even when a slot is empty.
        // Leases own their own references if their spare is evicted.
        while (slot==LV.recycled.end() || pooled_bytes+retired_bytes>pool_limit) {
            slot=std::ranges::min_element(LV.recycled,[](const auto &a,const auto &b){
                return a && (!b || a->id<b->id);
            });
            pooled_bytes-=bytes(**slot);
            slot->reset();
        }
        retired->motion.reset();
        *slot=std::move(retired);
        pooled_bytes+=retired_bytes;
    }
    if (depth_writers.empty()) LV.retired.clear();
    else LV.retired=std::move(depth_writers);
}

void retire_world_uv_releases() noexcept {live::world_uv_releases.drain();}

void scene_shutdown(bool descriptor_caches_alive) noexcept {
    using namespace live;
    // Function-local descriptor caches are constructed after Vulkan startup;
    // their exit destructors run first. Do not enter those caches here. Only
    // namespace-owned scenes and allocations need this earlier retirement.
    // The host's explicit shutdown still owns the live descriptor caches.
    if (descriptor_caches_alive) reset_scene_binding_caches();
    else world_uv_output_bindings.reset();
    const auto release=[](auto &handle,auto destroy) {
        if (handle) destroy(std::exchange(handle,nullptr));
    };
    for (auto &op:LV.ops) if (op.kind==LOp::SceneCanvas) {
        release(op.canvas_group,at1VkDescriptorSetRelease);
    }
    LV.ops.clear(); LV.authored.clear(); LV.sealed_colors.clear();
    LV.planned_clears=LV.device_work_end=0;LV.frozen_sources.clear();LV.frozen_frontier=~0u;
    LV.sealed_motion.reset();
    LV.world_states.clear(); LV.world_resources.clear(); LV.world_images.clear();
    LV.world_sample_pose_pages={}; LV.world_indirect_input_pages={};LV.world_vertex_pages={};
    reset_physical_prefix();
    LV.capture_receipt.reset();
    LV.feedback_resources={}; LV.canvas_storage={}; LV.replay_scratch={}; LV.source_replay.reset();
    LV.retired.clear(); LV.recycled={}; LV.material_sources.clear();
    LV.shadows.clear();
    for (auto &slot:LV.free_sources) slot.storage.reset();
    LV.last_shadow=nullptr;
    native_targets.clear();withdrawn_targets.clear();
    registered_display.reset();source_surfaces.clear(); surface_owners.clear(); saved_colors.clear(); saved_depths.clear();
    SC.gen.reset(); SC.selection=nullptr; SC.on=SC.valid=false;
    for (auto *buffer:{&LV.vbuf,&LV.sbuf,&LV.dummy_buf}) release(*buffer,at1VkBufferRelease);
    for (auto *texture:{&LV.dummy_tex,&LV.dummy_depth}) release(*texture,at1VkTextureRelease);
    native_texture_decoder.reset(); native_depth_sync.reset(); surface_resampler.reset();
    world_geometry_pages.reset(); world_index_streams={}; world_material_buffers.clear(); world_materials.reset();
    world_parameters.reset(); world_models.reset(); field_model_parameters={};
    world_camera_leases={}; next_world_camera=last_world_camera=0; world_cameras.reset();
    world_floor_polygons.reset(); world_floor_indices.reset(); world_identity_roster.reset(); world_single_pose_roster.reset();
    for (auto &arena:world_uv_values) arena.reset();
    world_uv_operations.reset(); world_uv_constants.reset(); world_uv_literals.clear(); field_params.reset(); canvas_replay_params.reset();
    world_uv_releases.close();

    const auto pipelines=[&](auto &cache) {
        for (auto &[key,pipeline]:cache) release(pipeline,at1VkRenderPipelineRelease);
        cache.clear();
    };
    pipelines(g_gpu.pipelines); pipelines(g_gpu.pc_pipelines);
    for(auto &program:raster_programs)release(program.pipeline,at1VkRenderPipelineRelease);
    raster_programs.clear();
    for (auto &cache:g_gpu.world_pipelines) pipelines(cache);
    release(g_gpu.field_gather,at1VkRenderPipelineRelease);
    release(g_gpu.world_feedback_gather,at1VkRenderPipelineRelease);
    release(g_gpu.field_gather_d32,at1VkRenderPipelineRelease);
    release(g_gpu.field_fold_d32,at1VkRenderPipelineRelease);
    release(g_gpu.field_fold,at1VkRenderPipelineRelease);
    release(g_gpu.field_ordered,at1VkRenderPipelineRelease);
    release(g_gpu.map_ordered_pipeline,at1VkRenderPipelineRelease);
    release(g_gpu.unlit_ordered_pipeline,at1VkRenderPipelineRelease);
    release(g_gpu.map_ordered_stock,at1VkRenderPipelineRelease);
    release(g_gpu.field_ordered_read_only,at1VkRenderPipelineRelease);
    release(g_gpu.unlit_ordered_repeat_over,at1VkRenderPipelineRelease);
    release(g_gpu.unlit_ordered_stock,at1VkRenderPipelineRelease);
    for (auto *pipeline:{&g_gpu.world_indirect_compute,&g_gpu.world_indirect_compact,&g_gpu.world_uv_pipeline,
                        &g_gpu.scene_canvas,&g_gpu.canvas_capture,&g_gpu.canvas_replay})
        release(*pipeline,at1VkComputePipelineRelease);
    release(g_gpu.world_indirect_output_group,at1VkDescriptorSetRelease);
    for (auto *buffer:{&g_gpu.world_indirect_commands,&g_gpu.field_samples})
        release(*buffer,at1VkBufferRelease);
    for (auto *layout:{&g_gpu.render_pl,&g_gpu.fork_alpha_pl,&g_gpu.world_pl,&g_gpu.paired_roster_layout,&g_gpu.paired_vertex_layout,&g_gpu.world_indirect_pl,
                      &g_gpu.world_indirect_compute_pl,&g_gpu.world_uv_pl,&g_gpu.field_pl,&g_gpu.world_feedback_pl,&g_gpu.field_fold_pl})
        release(*layout,at1VkPipelineLayoutRelease);
    for (auto *layout:{&g_gpu.render_layout,&g_gpu.fork_alpha_layout,&g_gpu.world_layout,&g_gpu.world_camera_layout,
                      &g_gpu.map_ordered_target_layout,&g_gpu.paired_roster_inputs,&g_gpu.world_indirect_input,&g_gpu.world_indirect_output,
                      &g_gpu.world_uv_inputs,&g_gpu.world_uv_outputs,&g_gpu.scene_canvas_layout,
                      &g_gpu.canvas_capture_layout,&g_gpu.canvas_replay_layout,&g_gpu.field_layout,&g_gpu.field_inputs_layout})
        release(*layout,at1VkDescriptorSetLayoutRelease);
    release(g_gpu.covered_field_module,at1VkShaderModuleRelease);
    release(g_gpu.map_local_module,at1VkShaderModuleRelease);
    release(g_gpu.covered_field_pl,at1VkPipelineLayoutRelease);
    release(g_gpu.local_color_pl,at1VkPipelineLayoutRelease);
    release(g_gpu.local_color_layout,at1VkDescriptorSetLayoutRelease);
    release(g_gpu.local_color_module,at1VkShaderModuleRelease);
    release(g_gpu.local_screen_module,at1VkShaderModuleRelease);
    release(g_gpu.raster_utility_module,at1VkShaderModuleRelease);
    release(g_gpu.render_module,at1VkShaderModuleRelease);
    g_gpu.ctx=nullptr;
    LV.ctx={};
}
} // namespace ps2::renderer::gpu::hw
