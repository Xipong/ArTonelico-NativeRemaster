// Visual pose sampling, reuse and physical-prefix identity.
#include "sampling.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

const SceneWorldDraw &OwnedScene::sample_world(WorldPose &sample,const World &world,const WorldInstance &node,
        std::int64_t time,bool physical) {
    auto &preparation=node.preparation(physical);
    const auto &source=node.source.object;
    if (world.object.get()==&node && !preparation.held_local.has_value() && source.program &&
        !source.animation && !source.visual && !source.placement_visual && !source.visual_updates &&
        !source.placement_updates && source.space!=scene_source::WorldSpace::particle &&
        (!source.program->skin || !source.program->skin->animated()))
        preparation.held_local=true;
    if(world.object.get()==&node && preparation.held_local.value_or(false)) {
        // The authored mesh-local state was checked against its only held
        // coefficient value. Camera leases can still advance independently.
        const auto &o=node.source.object;
        sample.view=&o.source.camera;
        for(const auto *state:{o.visual.get(),o.placement_visual.get()})
            if(state && visual_state::evaluate_camera(sample.camera,*state,time)) {
                sample.view=&sample.camera;break;
            }
        return node.source;
    }
    auto &pose=sample.sampled;
    pose=node.source;
    if(&world.object->source!=&node.source) {
        const auto &current=world.object->source.object;
        if(node.source.object.actor_local_revision &&
           node.source.object.actor_local_revision!=current.actor_local_revision) {
            // The selected HSE event owns its model chart, UV, opacity and
            // texture together. Only the actor parent and camera may advance
            // independently of this discrete cel.
            pose.object.placement_visual=current.placement_visual;
            pose.object.placement_updates=current.placement_updates;
            pose.object.source.camera=current.source.camera;
        } else pose.object=current;
    }
    visual_state::evaluate_into(pose.object,{0,time});
    // Numeric channels use the selected compatible trajectory while the
    // mesh, atlas and material obey their own activation event.
    pose.object.geometry=node.source.object.geometry;
    pose.object.prim=node.source.object.prim;pose.object.space=node.source.object.space;
    pose.object.source.local=node.source.object.source.local;
    if(bool(pose.object.program)!=bool(node.source.object.program) ||
       (pose.object.program && pose.object.program->program!=node.source.object.program->program))
        pose.object.program=node.source.object.program;
    sample.view=&pose.object.source.camera;
    if(world.object.get()==&node && !preparation.held_local.has_value()) {
        const auto &a=node.source.object,&b=pose.object;
        const auto held=[](const auto &state) {
            return !state || ((!state->object || state->object->held()) && (!state->actor || state->actor->held()));
        };
        // A skin, particle camera, live object channel or a retained segment
        // with two different times must keep using the full sampler.
        preparation.held_local=!a.animation && !a.program && a.space!=scene_source::WorldSpace::particle &&
            !a.visual_updates && !a.placement_updates && held(a.visual) && held(a.placement_visual) &&
            equal_raster_bytes(LocalInputs(a),LocalInputs(b));
    }
    return pose;
}

void OwnedScene::WorldSamples::append(const WorldInstance &node,const scene_source::WorldDraw &object,
        const scene_source::Camera &view,const WorldModelUniform &program,bool source_program) {
    const CameraInputs camera(view);
    if(cameras.empty() || !equal_raster_bytes(cameras.back(),camera))cameras.push_back(camera);
    Entry entry{&node,cameras.size()-1};
    if(&object!=&node.source.object) {
        const LocalInputs local(object);
        if (!equal_raster_bytes(local,LocalInputs(node.source.object))) {
            entry.local=locals.size();
            locals.push_back(local);
        }
    }
    if(object.program && !source_program) {
        if(programs.empty() || programs.back()!=program)programs.push_back(program);
        entry.program=programs.size()-1;
    }
    entries.push_back(entry);
}

bool OwnedScene::WorldSamples::matches(const Entry &entry,const scene_source::WorldDraw &o,
        const scene_source::Camera &view) const {
    if(!equal_raster_bytes(cameras[entry.camera],CameraInputs(view)))return false;
    if(entry.local!=source)return equal_raster_bytes(locals[entry.local],LocalInputs(o));
    return &o==&entry.node->source.object || equal_raster_bytes(LocalInputs(entry.node->source.object),LocalInputs(o));
}

bool same_rigid_world_draw(const WorldInstance &a,const WorldInstance &b) {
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
        x.source.local==y.source.local && x.source.anchor==y.source.anchor &&
        s.room_visibility==t.room_visibility && s.room_member==t.room_member &&
        s.width==t.width && s.height==t.height && s.xy_offset==t.xy_offset && a.scissor==b.scissor &&
        !x.floor_plane_count && !y.floor_plane_count && s.replacement==t.replacement &&
        s.setup==t.setup && s.mipmaps==t.mipmaps;
}

bool same_raster_state(const OwnedScene::Draw &left,const OwnedScene::Draw &right) {
    const auto &a=left.run, &b=right.run;
    const auto &l=a.look, &r=b.look;
    return left.texture==right.texture &&
        left.self_source==right.self_source && left.destination==right.destination &&
        a.vertices==b.vertices && a.shapes==b.shapes &&
        a.snapshot_afail==b.snapshot_afail && a.flat_z_compare_mask==b.flat_z_compare_mask &&
        a.flat_zero_depth==b.flat_zero_depth && a.counts==b.counts && equal_raster_bytes(a.scissor,b.scissor) &&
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
    std::size_t canvas_index=0,world_index=0;
    WorldPose pose;
    for(std::size_t i=0;i<actions.size();++i) {
        const auto &action=actions[i], &prior=old->actions[i];
        if(action.index()!=prior.index())return {};
        if(const auto *world=std::get_if<World>(&action)) {
            const auto &painted=paint->worlds.entries[world_index++];
            if(!world->visible(time,authored_samples)) { if(painted.node)return {}; continue; }
            const auto &node=world->resource_at(time,authored_samples);
            if(!painted.node || (&node!=painted.node && !same_rigid_world_draw(node,*painted.node)))return {};
            const auto &object=sample_world(pose,*world,node,time,physical).object;
            if(!paint->worlds.matches(painted,object,*pose.view))return {};
            if(object.program) {
                const auto &before=painted.program==WorldSamples::source
                    ? painted.node->program_state : paint->worlds.programs[painted.program];
                if(&object==&node.source.object && !object.program->uv) {
                    if(&before!=&node.program_state && before!=node.program_state)return {};
                } else {
                    const auto program=world_model_uniform(object,time,&pose.model_camera);
                    if(program.reads_uv_buffer() || program!=before)return {};
                }
            }
            camera.observe(*pose.view,projection);
        } else if(const auto *canvas=std::get_if<Canvas>(&action)) {
            const auto now=canvas->sample(time,authored_samples);
            const auto &before=paint->canvases[canvas_index++];
            if(bool(now)!=bool(before) || (now && (now.ink!=before.ink ||
                canvas->owner!=std::get<Canvas>(prior).owner ||
                !equal_raster_bytes(now.bounds,before.bounds))))return {};
        } else if(const auto *draw=std::get_if<Draw>(&action)) {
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

std::uint64_t world_visual_key(const WorldInstance &node,const scene_source::WorldDraw &o,
        const scene_source::Camera &camera,const WorldModelUniform *program) noexcept {
    struct Inputs {
        std::array<std::uint64_t,7> resources;
        scene_source::Matrix local,model,view,projection;
        scene_source::Vector anchor,uv;
        scene_source::Basis billboard;
        scene_source::WorldParticleState particle;
        std::array<scene_source::Vector,scene_source::floor_clip_capacity> planes;
        std::uint32_t tint,floor_count;
        float fog;
        std::uint32_t sampled_surface;
    };
    static_assert(sizeof(Inputs)==7*8+4*64+2*16+48+96+scene_source::floor_clip_capacity*16+4*4);
    const Inputs inputs{
        {o.resource,o.lifetime,o.instance,o.geometry->revision,o.geometry->variant,
         node.sampled_surface ? node.sampled_surface.generation : 0,program ? XXH3_64bits(program,sizeof(*program)) : 0},
        o.source.local,o.model,camera.view,camera.projection,o.source.anchor,
        o.uv_transform,o.source.billboard,o.particle,o.floor_planes,o.tint,o.floor_plane_count,
        o.fog,std::uint32_t(bool(node.sampled_surface))};
    return XXH3_64bits(&inputs,sizeof(inputs));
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

scene_snapshot_batch::DisjointRects OwnedScene::screen_damage(const OwnedScene &prior,std::int64_t prior_time,std::int64_t time) const {
    using scene_snapshot_batch::Rect;
    scene_snapshot_batch::DisjointRects damage;
    const auto matches=[&](const Draw &a,const Draw &b) {
        if (!same_raster_state(a,b) || setup_for(a)!=prior.setup_for(b)) return false;
        const auto left=std::span(raster_vertices()).subspan(a.run.first_vertex,a.run.vertices);
        const auto right=std::span(prior.raster_vertices()).subspan(b.run.first_vertex,b.run.vertices);
        return std::ranges::equal(left,right,[](const Vtx &x,const Vtx &y) {
            return !std::memcmp(&x,&y,offsetof(Vtx,si)) && !((x.si^y.si)&0xc0000000u);
        });
    };
    auto end=geometry->bounds.size(),old_end=prior.geometry->bounds.size();
    // If neither frame interleaves a canvas, a proven identical tail did not
    // change just because a glyph shifted its position in the draw list.
    if (actions.size()==end && prior.actions.size()==old_end && end!=old_end)
        while (end && old_end && matches(std::get<Draw>(actions[end-1]),std::get<Draw>(prior.actions[old_end-1]))) {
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
        if (matches(a,b))continue;
        damage.include(geometry->bounds[n]);damage.include(prior.geometry->bounds[n]);
    }
    for (const auto box:std::span(geometry->bounds).subspan(shared,end-shared))damage.include(box);
    for (const auto box:std::span(prior.geometry->bounds).subspan(shared,old_end-shared))damage.include(box);
    const auto &canvases=geometry->canvas_actions, &old_canvases=prior.geometry->canvas_actions;
    if (canvases.empty() && old_canvases.empty())return damage;
    const auto event_at=[](const OwnedScene &scene,std::size_t i,std::int64_t t) {
        return std::get<Canvas>(scene.actions[i]).sample(t,scene.authored_only());
    };
    // An insertion or removal can move identical ink across a Draw. If its
    // ordering changed, restore every old and new visible canvas footprint.
    if (canvases==old_canvases) {
        for (auto i:canvases) {
            const auto a=event_at(*this,i,time),b=event_at(prior,i,prior_time);
            if (a && b && a.ink==b.ink && a.bounds==b.bounds)continue;
            if (a)damage.include(a.bounds);
            if (b)damage.include(b.bounds);
        }
    } else {
        for (auto i:old_canvases)if (auto event=event_at(prior,i,prior_time))damage.include(event.bounds);
        for (auto i:canvases)if (auto event=event_at(*this,i,time))damage.include(event.bounds);
    }
    return damage;
}
} // namespace live
} // namespace ps2::renderer::gpu::hw
