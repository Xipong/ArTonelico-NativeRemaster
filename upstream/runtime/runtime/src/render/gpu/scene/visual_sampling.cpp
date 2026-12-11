// Visual pose sampling, reuse and physical-prefix identity.
#include "sampling.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

namespace {
bool same_rigid_world_chart(const WorldInstance &,const WorldInstance &);

// Interpolate a single compatible HSE local chart during the last known
// source interval before its resource event. The old cell remains bound
// until the seal, and an incompatible/ambiguous part stays discrete.
void sample_hse_bridge(scene_source::WorldSample &pose,const OwnedScene::World &world,
                       const WorldInstance &node,std::int64_t time) {
    if(world.lifetime && !visual_state::world_visible(world.lifetime,time))return;
    for(auto at=world.resources.get();at && at->previous;at=at->previous.get()) {
        const auto &previous=*at->previous->value;
        const bool morphed=at->morph && std::ranges::any_of(*at->morph,
            [&](const auto &frame){return frame.get()==&node;});
        if(&previous!=&node && !morphed)continue;
        const auto &old=previous.source.object;
        const auto &next=*at->value;
        const auto &target=next.source.object;
        const auto begin=std::max(at->previous->activation_ns,at->activation_ns-visual_state::tick_ns);
        if(time<=begin || time>=at->activation_ns ||
           target.actor_previous_revision!=old.actor_local_revision ||
           target.actor_local_revision==old.actor_local_revision ||
           target.instance!=old.instance || target.lifetime!=old.lifetime ||
           target.actor_opacity!=old.actor_opacity ||
           (target.uv_transform!=old.uv_transform && !at->morph) ||
           target.tex0!=old.tex0 || target.image_source!=old.image_source ||
           target.palette_source!=old.palette_source ||
           !same_rigid_world_chart(previous,next))return;
        const auto phase=float(double(time-begin)/double(at->activation_ns-begin));
        // Pure translation does not need transform decomposition.
        if(pose.model[0]==target.model[0] && pose.model[1]==target.model[1] && pose.model[2]==target.model[2]) {
            pose.model[3]=visual_state::mix(pose.model[3],target.model[3],phase);
        } else {
            const visual_state::TransformKey from(pose.model),to(target.model);
            pose.model=visual_state::transform(from,to,phase);
        }
        return;
    }
}
} // namespace

SampledWorld OwnedScene::sample_world(WorldPose &sample,const World &world,const WorldInstance &node,
        std::int64_t time,bool physical) {
    auto &preparation=node.preparation(physical);
    const auto &source=node.source.object;
    if (world.object.get()==&node && !preparation.held_local.has_value() && source.program &&
        !source.animation && !source.visual && !source.placement_visual && !source.visual_updates &&
        !source.placement_updates && source.space!=scene_source::WorldSpace::particle &&
        (!source.program->skin || !source.program->skin->animated()))
        preparation.held_local=true;
    if(world.object.get()==&node && preparation.held_local.value_or(false)) {
        // A held local pose is borrowed from its immutable author. Camera
        // sampling remains independent and owns no replacement source draw.
        const scene_source::Camera *view=&source.source.camera;
        for(const auto *state:{source.visual.get(),source.placement_visual.get()})
            if(state && visual_state::evaluate_camera(sample.camera,*state,time)) {
                view=&sample.camera;break;
            }
        return {source,source,*view};
    }
    const auto &current=world.object->source.object;
    const bool discrete_part=&current!=&source && source.actor_local_revision &&
        source.actor_local_revision!=current.actor_local_revision;
    // A selected HSE cel owns its local chart and motion. The current actor
    // supplies only the parent/camera; ordinary compatible trajectories use
    // the current numerical author while the instance keeps its resources.
    const auto &author=discrete_part ? source : current;
    const auto *parent=discrete_part ? &current : nullptr;
    auto &pose=sample.sampled;
    pose=scene_source::WorldSample(author,discrete_part ? current.source.camera : author.source.camera);
    visual_state::evaluate_into(pose,author,{0,time},parent);
    // A parent motion channel can never replace the generated atlas chart.
    if(node.visual_morph_id)pose.uv_transform=source.uv_transform;
    if(discrete_part && !physical && visual_state::smooth_animation_transitions())
        sample_hse_bridge(pose,world,node,time);
    SampledWorld result(author,pose,pose.camera,&pose,parent);
    if(bool(result.program)!=bool(source.program) ||
       (result.program && result.program->program!=source.program->program))
        result.program=source.program.get();
    if(world.object.get()==&node && !preparation.held_local.has_value()) {
        const auto held=[](const auto &state) {
            return !state || ((!state->object || state->object->held()) && (!state->actor || state->actor->held()));
        };
        preparation.held_local=!source.animation && !source.program && source.space!=scene_source::WorldSpace::particle &&
            !source.visual_updates && !source.placement_updates && held(source.visual) && held(source.placement_visual) &&
            equal_raster_bytes(static_cast<const scene_source::WorldPose &>(source),result.pose);
    }
    return result;
}

void OwnedScene::WorldSamples::append(const WorldInstance &node,const SampledWorld &sample,
        const WorldModelUniform &program,bool source_program) {
    const CameraInputs camera(sample.camera);
    if(cameras.empty() || !equal_raster_bytes(cameras.back(),camera))cameras.push_back(camera);
    Entry entry{&node,sample.author.resource,sample.author.lifetime,sample.author.instance,cameras.size()-1};
    entry.programmed=bool(sample.program);
    const auto &authored=static_cast<const scene_source::WorldPose &>(node.source.object);
    if(&sample.pose!=&authored && !equal_raster_bytes(sample.pose,authored)) {
        entry.local=locals.size();locals.push_back(sample.pose);
    }
    if(sample.program && !source_program) {
        if(programs.empty() || programs.back()!=program)programs.push_back(program);
        entry.program=programs.size()-1;
    }
    entries.push_back(entry);
}

bool OwnedScene::WorldSamples::matches(const Entry &entry,const SampledWorld &sample) const {
    if(!equal_raster_bytes(cameras[entry.camera],CameraInputs(sample.camera)))return false;
    const auto &author=sample.author;
    if(entry.resource!=author.resource || entry.lifetime!=author.lifetime || entry.instance!=author.instance ||
       entry.programmed!=bool(sample.program))return false;
    const auto &local=entry.local!=source ? locals[entry.local] :
        static_cast<const scene_source::WorldPose &>(entry.node->source.object);
    return &local==&sample.pose || equal_raster_bytes(local,sample.pose);
}

namespace {
bool same_rigid_world_chart(const WorldInstance &a,const WorldInstance &b) {
    const auto &s=a.source, &t=b.source;
    const auto &x=s.object, &y=t.object;
    // Source leases and any explicit decoded view describe the sampled
    // texture even before the material has allocated its GPU representation.
    return !x.program && !y.program && !x.animation && !y.animation &&
        !a.sampled_surface && !b.sampled_surface &&
        x.space!=scene_source::WorldSpace::particle && x.space==y.space &&
        x.panorama_edge==scene_source::PanoramaEdge::none && x.panorama_edge==y.panorama_edge &&
        a.mesh==b.mesh && a.material==b.material && a.texture==b.texture &&
        s.native_image==t.native_image && x.geometry==y.geometry && x.atlas_cell==y.atlas_cell &&
        x.prim==y.prim && x.source.kind==y.source.kind && x.source.version==y.source.version &&
        x.source.local==y.source.local &&
        s.room_visibility==t.room_visibility && s.room_member==t.room_member &&
        s.width==t.width && s.height==t.height && s.xy_offset==t.xy_offset && a.scissor==b.scissor &&
        !x.floor_plane_count && !y.floor_plane_count && s.replacement==t.replacement &&
        s.setup==t.setup && s.mipmaps==t.mipmaps;
}
} // namespace

bool same_rigid_world_draw(const WorldInstance &a,const WorldInstance &b) {
    return same_rigid_world_chart(a,b) && a.source.object.anchor==b.source.object.anchor;
}

bool same_raster_state(const OwnedScene::Draw &left,const OwnedScene::Draw &right) {
    const auto &a=left.run, &b=right.run;
    const auto &l=a.look, &r=b.look;
    return left.texture==right.texture && left.source==right.source && left.material==right.material &&
        left.self_source==right.self_source && left.destination==right.destination &&
        a.vertices==b.vertices && a.shapes==b.shapes &&
        a.snapshot_afail==b.snapshot_afail && a.flat_z_compare_mask==b.flat_z_compare_mask &&
        a.flat_zero_depth==b.flat_zero_depth && a.counts==b.counts && equal_raster_bytes(a.scissor,b.scissor) &&
        bool(a.effect)==bool(b.effect) && (!a.effect || (a.effect->indices==b.effect->indices &&
            a.effect->origin==b.effect->origin && a.effect->kind==b.effect->kind &&
            a.effect->depth_origin==b.effect->depth_origin && a.effect->raw_depth==b.effect->raw_depth &&
            a.effect->smooth==b.effect->smooth && a.effect->fixed_uv==b.effect->fixed_uv &&
            a.effect->source_scissor==b.effect->source_scissor && a.effect->width==b.effect->width &&
            a.effect->height==b.effect->height && a.effect->logical_w==b.effect->logical_w &&
            a.effect->logical_h==b.effect->logical_h && a.effect->x_scale==b.effect->x_scale &&
            a.effect->cell_centers==b.effect->cell_centers && a.effect->feedback_edges==b.effect->feedback_edges)) &&
        l==r && l.fused_afail==r.fused_afail &&
        l.hardware_z==r.hardware_z && l.live_exact_depth==r.live_exact_depth &&
        l.reads_fork_alpha==r.reads_fork_alpha;
}

std::optional<::at1::vulkan_scene::VisualReuse> OwnedScene::reuse_recording(
        const ::at1::vulkan_scene::VisualScene &recording,
        const ::at1::vulkan_scene::VisualTarget &target,std::int64_t time) const {
    const auto *old=dynamic_cast<const OwnedScene *>(&recording);
    return old ? match_paint(*old,target,time,false) : std::nullopt;
}

std::optional<::at1::vulkan_scene::VisualReuse> OwnedScene::match_paint(const OwnedScene &previous,
        const ::at1::vulkan_scene::VisualTarget &target,std::int64_t time,bool physical) const {
    const bool authored_samples=physical || authored_only();
    const auto scene_history=authored_samples ? visual_state::SceneHistory::authored : visual_state::SceneHistory::visual;
    ps2::visual_state::SceneSampleScope sample_scope(nullptr,!physical,{},camera_sources,time,scene_history);
    const auto *old=&previous;
    const auto *paint=old->paint_for(target);
    if(!paint || !paint->submitted || !paint->reusable || time<0 || trace || seed!=paint->seed || device!=old->device ||
       chart()!=old->chart() || clear!=old->clear ||
       actions.size()!=old->actions.size())return {};
#ifdef _WIN32
    if(at1_input_response::enabled())return {};
#endif
    // Compare the ordered action stream. For raw draws the previous scene
    // lease keeps the vertex/setup bytes and decoded texture generation live.
    const bool shared_geometry=geometry_current && old->geometry_current && geometry && geometry==old->geometry;
    if (shared_geometry && geometry->raster_only) {
        // Geometry admission already compared every raster operand and copy
        // rectangle. Texture generations belong to each publication separately.
        if (this!=old) {
            for (std::size_t i=0;i<actions.size();++i) {
                const auto *draw=std::get_if<Draw>(&actions[i]);
                if (draw && draw->texture!=std::get<Draw>(old->actions[i]).texture) return {};
            }
        }
        if(scene_trace::observing())
            scene_trace::graphics(scene_trace::Stage::reuse,
                {scene_trace::ns(time),scene_trace::ns(paint->time),picture,old->picture,target.generation(),paint->sample.content});
        return ::at1::vulkan_scene::VisualReuse{paint->sample.content,paint->sample.camera};
    }
    if(this!=old && !shared_geometry) {
        const auto &vertices=raster_vertices(), &previous=old->raster_vertices();
        if (raster_setups()!=old->raster_setups() || vertices.size()!=previous.size() ||
            (!vertices.empty() && std::memcmp(vertices.data(),previous.data(),vertices.size()*sizeof(Vtx))))return {};
    }
    SampledCamera camera;
    std::size_t canvas_index=0,world_index=0,effect_index=0,raster_index=0;
    WorldPose pose;
    for(std::size_t i=0;i<actions.size();++i) {
        const auto &action=actions[i], &prior=old->actions[i];
        if(action.index()!=prior.index())return {};
        if(const auto *world=std::get_if<World>(&action)) {
            const auto &painted=paint->worlds.entries[world_index++];
            if(!world->visible(time,authored_samples)) { if(painted.node)return {}; continue; }
            const auto &node=world->resource_at(time,authored_samples);
            if(!painted.node || (&node!=painted.node && !same_rigid_world_draw(node,*painted.node)))return {};
            const auto sample=sample_world(pose,*world,node,time,physical);
            if(!paint->worlds.matches(painted,sample))return {};
            if(sample.program) {
                const auto &before=painted.program==WorldSamples::source
                    ? painted.node->program_state : paint->worlds.programs[painted.program];
                if(&sample.pose==&node.source.object && !sample.program->uv) {
                    if(&before!=&node.program_state && before!=node.program_state)return {};
                } else {
                    const auto program=world_model_uniform(sample.model(),time,&pose.model_camera);
                    if(program.reads_uv_buffer() || program!=before)return {};
                }
            }
            camera.observe(sample.camera,projection);
        } else if(const auto *canvas=std::get_if<Canvas>(&action)) {
            const auto now=canvas->sample(time,authored_samples);
            const auto &before=paint->canvases[canvas_index++];
            if(bool(now)!=bool(before) || (now && (now.ink!=before.ink ||
                canvas->owner!=std::get<Canvas>(prior).owner ||
                !equal_raster_bytes(now.bounds,before.bounds))))return {};
        } else if(const auto *draw=std::get_if<Draw>(&action)) {
            if(draw->run.effect) {
                if(effect_index>=paint->effects.size())return {};
                const auto &before=paint->effects[effect_index++];
                if(before.camera) {
                    if(authored_samples || !draw->run.effect->camera_recipe())return {};
                    auto selected=screen_source::select_effect_camera(*draw->run.effect->geometry,time);
                    if(!selected)return {};
                    const auto now=EffectUpload::Entry::select_camera(i,raster_index,*draw,std::move(*selected));
                    if(!now.matches(before))return {};
                    camera.observe(now.camera->camera,projection);
                } else {
                    const auto sample=screen_source::sample_effect_for_output(draw->run.effect->geometry,time,authored_samples);
                    if(!EffectUpload::Entry::select(i,raster_index,*draw,sample.geometry).matches(before))return {};
                    if(sample.camera)camera.observe(*sample.camera,projection);
                }
            }
            ++raster_index;
            if(this==old)continue;
            if (!same_raster_draw(*draw,std::get<Draw>(prior)))return {};
        } else if(const auto *copy=std::get_if<Copy>(&action)) {
            if(*copy!=std::get<Copy>(prior))return {};
        } else if(const auto *authored=std::get_if<Authored>(&action)) {
            const auto &previous=std::get<Authored>(prior);
            if(!authored->resident || !previous.resident ||
               !authored->resident->same_scene_sample(time,*previous.resident,paint->time))return {};
        }
    }
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::reuse,
            {scene_trace::ns(time),scene_trace::ns(paint->time),picture,old->picture,target.generation(),paint->sample.content});
    return ::at1::vulkan_scene::VisualReuse{paint->sample.content,camera.result()};
}

std::uint64_t world_visual_key(const WorldInstance &node,const SampledWorld &sample,
        const WorldModelUniform *program) noexcept {
    struct Inputs {
        std::array<std::uint64_t,7> resources;
        scene_source::Matrix local;
        scene_source::WorldPose pose;
        scene_source::Matrix view,projection;
        std::uint32_t sampled_surface;
    };
    static_assert(sizeof(Inputs)==7*8+3*64+sizeof(scene_source::WorldPose)+4);
    const auto &author=sample.author;
    const auto &geometry=*node.source.object.geometry;
    const Inputs inputs{
        {author.resource,author.lifetime,author.instance,geometry.revision,geometry.variant,
         node.sampled_surface ? node.sampled_surface.generation : 0,program ? XXH3_64bits(program,sizeof(*program)) : 0},
        node.source.object.source.local,sample.pose,sample.camera.view,sample.camera.projection,
        std::uint32_t(bool(node.sampled_surface))};
    const auto digest=XXH3_64bits(&inputs,sizeof(inputs));
    if(!node.visual_morph_id)return digest;
    const std::array<std::uint64_t,2> derived{digest,node.visual_morph_id};
    return XXH3_64bits(derived.data(),sizeof(derived));
}

void OwnedScene::recording_submitted(const ::at1::vulkan_scene::VisualTarget &target) const {
    if(auto *paint=paint_for(target); paint && !paint->submitted) {
        LV.replay_scratch.prefixes.submit(*this,target);
        paint->submitted=true;
        if (paint->reusable) paint_owner.submitted_output=target.weak_from_this();
        if(paint->model_capture)paint->model_capture->store(true,std::memory_order_release);
    }
}

PhysicalPaintBase physical_paint_base(const OwnedScene &scene) {
    PhysicalPaintBase out;
    out.layout={scene.width,scene.height,scene.logical_w,scene.logical_h,scene.scale,
        std::bit_cast<std::uint32_t>(scene.projection)};
    out.clear=scene.clear;
    out.seed=scene.seed;
    out.seed_revision=scene.seed ? scene.seed->revision : 0;
    return out;
}

std::shared_ptr<const OwnedScene::Seed> capture_physical_planes(At1VkDevice device,At1VkEncoder encoder,
        const ::at1::vulkan_scene::VisualTarget &target,SceneDepth &depth) {
    const At1VkExtent3D extent{target.layout().width,target.layout().height,1};
    auto value=std::make_shared<OwnedScene::Seed>();
    const bool derive=depth.raster_supplies_integer();
    if (!value->prepare(device,extent,{{},derive}))return {};
    // D32 alone owns a derivable raw plane. A later integer reader exports
    // it on demand. A saturated history still needs its exact integer bytes.
    if (!derive)depth.ensure_integer(encoder,extent.width,extent.height,target.depth());
    copy_seed_attachments(encoder,extent,{{{target.color(),value->color},
        {value->exact ? depth.integer : nullptr,value->exact},{target.depth(),value->depth}}});
    value->exact_float_view=depth.exact_float_view;
    value->z16_range=depth.z16_range;
    value->z24_range=depth.z24_range;
    value->authority=derive ? DepthAuthority::raster : depth.authority;
    return value;
}

void reset_physical_prefix() noexcept {physical_prefix.reset();visual_model_prefix.reset();}

scene_snapshot_batch::DisjointRects OwnedScene::screen_damage(const OwnedScene &prior,const TargetPaint &paint,
        std::span<const scene_snapshot_batch::Rect> selected_bounds,std::span<const EffectUpload::Entry> effects,
        std::int64_t time) const {
    using scene_snapshot_batch::Rect;
    scene_snapshot_batch::DisjointRects damage;
    // The old displayed time is not a receipt: a live channel may have
    // published a covering interval since that image was actually recorded.
    // Compare the values and bounds that reached that particular target.
    const auto effect_at=[](std::span<const EffectUpload::Entry> inputs,std::size_t raster) -> const EffectUpload::Entry * {
        const auto at=std::lower_bound(inputs.begin(),inputs.end(),raster,
            [](const EffectUpload::Entry &input,std::size_t n){return input.raster<n;});
        return at!=inputs.end() && at->raster==raster ? &*at : nullptr;
    };
    if(effects.size()!=effect_actions || paint.effects.size()!=prior.effect_actions ||
       paint.canvases.size()!=prior.geometry->canvas_actions.size()) {
        damage.include({0,0,width,height});
        return damage;
    }
    const auto prior_bounds=[&](std::size_t n) {
        if(const auto *effect=effect_at(paint.effects,n))return effect->bounds;
        return prior.geometry->bounds[n];
    };
    const auto matches=[&](const Draw &a,const Draw &b,std::size_t n,std::size_t m) {
        if (!same_raster_state(a,b) || !std::ranges::equal(setup_for(a),prior.setup_for(b))) return false;
        if (a.run.effect || b.run.effect) {
            const auto *left=effect_at(effects,n),*right=effect_at(paint.effects,m);
            return left && right && left->matches(*right);
        }
        const auto left=std::span(raster_vertices()).subspan(a.run.first_vertex,a.run.vertices);
        const auto right=std::span(prior.raster_vertices()).subspan(b.run.first_vertex,b.run.vertices);
        return std::ranges::equal(left,right,[](const Vtx &x,const Vtx &y) {
            return !std::memcmp(&x,&y,offsetof(Vtx,si)) && !((x.si^y.si)&0xc0000000u);
        });
    };
    auto end=selected_bounds.size(),old_end=prior.geometry->bounds.size();
    // If neither frame interleaves a canvas, a proven identical tail did not
    // change just because a glyph shifted its position in the draw list.
    if (actions.size()==end && prior.actions.size()==old_end && end!=old_end)
        while (end && old_end && matches(std::get<Draw>(actions[end-1]),std::get<Draw>(prior.actions[old_end-1]),end-1,old_end-1)) {
            --end;--old_end;
        }
    const auto next_draw=[](std::span<const Action> &remaining) -> const Draw * {
        while (!remaining.empty()) {
            const auto *draw=std::get_if<Draw>(&remaining.front());
            remaining=remaining.subspan(1);
            if (draw)return draw;
        }
        return nullptr;
    };
    auto now=std::span<const Action>(actions),old=std::span<const Action>(prior.actions);
    const auto shared=std::min(end,old_end);
    for(std::size_t n=0;n<shared;++n) {
        const auto &a=*next_draw(now), &b=*next_draw(old);
        if (matches(a,b,n,n))continue;
        damage.include(selected_bounds[n]);damage.include(prior_bounds(n));
    }
    for (const auto box:selected_bounds.subspan(shared,end-shared))damage.include(box);
    for (auto n=shared;n<old_end;++n)damage.include(prior_bounds(n));
    const auto &canvases=geometry->canvas_actions, &old_canvases=prior.geometry->canvas_actions;
    if (canvases.empty() && old_canvases.empty())return damage;
    const auto event_at=[&](std::size_t i) {
        return std::get<Canvas>(actions[i]).sample(time,authored_only());
    };
    // An insertion or removal can move identical ink across a Draw. If its
    // ordering changed, restore every old and new visible canvas footprint.
    if (canvases==old_canvases) {
        for (std::size_t n=0;n<canvases.size();++n) {
            const auto a=event_at(canvases[n]);
            const auto &b=paint.canvases[n];
            if (a && b && a.ink==b.ink && a.bounds==b.bounds)continue;
            if (a)damage.include(a.bounds);
            if (b)damage.include(b.bounds);
        }
    } else {
        for (const auto &event:paint.canvases)if(event)damage.include(event.bounds);
        for (auto i:canvases)if (auto event=event_at(i))damage.include(event.bounds);
    }
    return damage;
}

} // namespace live
} // namespace ps2::renderer::gpu::hw
