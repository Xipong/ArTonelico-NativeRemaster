// Visual pose sampling, reuse and physical-prefix identity.
#include "sampling.hpp"
#include "at1_motion_accent.hpp"
#include "ps2/at1_scene_trace.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

namespace {
bool same_rigid_world_chart(const WorldInstance &,const WorldInstance &);

// Only the local part chart is reconstructed. The camera, root placement,
// resource seal, alpha, lifetime and simulation retain their own authors.
void sample_hse_bridge(scene_source::WorldSample &pose,const OwnedScene::World &world,
                       const WorldInstance &node,std::int64_t time) {
    if(world.lifetime && !visual_state::world_visible(world.lifetime,time))return;
    const auto *past=world.resources.get();
    if(!past || past->empty() || !world.object || time>=past->back().until_ns)return;
    const auto event=std::ranges::upper_bound(*past,time,{},&OwnedScene::PastResource::until_ns);
    if(event==past->end() || event->value.get()!=&node)return;
    const auto next=std::next(event);
    const auto &target_node=next==past->end() ? *world.object : *next->value;
    const auto &old=node.source.object;
    const auto &target=target_node.source.object;
    const auto end=event->until_ns;
    auto begin=end-visual_state::tick_ns;
    if(event!=past->begin())begin=std::max(begin,std::prev(event)->until_ns);
    if(world.lifetime)begin=std::max(begin,world.lifetime->born_ns);
    if(time<=begin || time>=end || !old.actor_local_revision ||
       target.actor_previous_revision!=old.actor_local_revision ||
       target.actor_local_revision==old.actor_local_revision ||
       target.instance!=old.instance || target.lifetime!=old.lifetime ||
       target.actor_opacity!=old.actor_opacity || target.tint!=old.tint ||
       target.uv_transform!=old.uv_transform ||
       target.tex0!=old.tex0 || target.image_source!=old.image_source ||
       target.palette_source!=old.palette_source || target.geometry!=old.geometry ||
       !same_rigid_world_chart(node,target_node))return;
    const auto phase=motion_accent::cel_phase(begin,end,time);
    if(phase==0.f)return;
    if(pose.model[0]==target.model[0] && pose.model[1]==target.model[1] && pose.model[2]==target.model[2]) {
        pose.model[3]=visual_state::mix(pose.model[3],target.model[3],phase);
    } else {
        const visual_state::TransformMotion motion;
        pose.model=motion.at(pose.model,target.model,phase);
    }
}
// Completed executions return capacity only. Two bounded workspaces cover an
// output and a nested physical reader; larger transition tapes are released.
thread_local std::array<std::unique_ptr<OwnedScene::Execution::Storage>,2> sample_storage;
thread_local std::array<std::unique_ptr<visual_state::SceneSampler>,2> sample_samplers;

// Select immutable authors before asking for numerical storage. A held
// author needs no local pose, while a live evaluation is born in its final
// owner instead of being copied out of a recorder-wide scratch object.
SampledWorld sample_world_into(const OwnedScene::World &world,OwnedScene::Execution::WorldValue &selected,
                              std::int64_t time,bool physical,bool authored) {
    const auto &node=*selected.node;
    const auto &source=node.source.object;
    // Animated parts cannot hold a local pose. A rejected one needs no draw storage.
    auto *preparation=selected.author==&node && !source.animation && !source.cel_motion ? &node.preparation(physical) : nullptr;
    if (preparation && !preparation->held_local.has_value() && source.program &&
        !source.visual && !source.placement_visual && !source.visual_updates &&
        !source.placement_updates && source.space!=scene_source::WorldSpace::particle &&
        (!source.program->skin || !source.program->skin->animated()))
        preparation->held_local=true;
    if(preparation && preparation->held_local.value_or(false)) {
        const scene_source::Camera *view=&source.source.camera;
        for(const auto *state:{source.visual.get(),source.placement_visual.get()})if(state) {
            auto &camera=selected.value.emplace<scene_source::Camera>();
            if(visual_state::evaluate_camera(camera,*state,time)) {view=&camera;break;}
        }
        return {source,source,*view};
    }
    const auto &current=selected.author->source.object;
    const bool discrete_part=&current!=&source && source.actor_local_revision &&
        source.actor_local_revision!=current.actor_local_revision;
    // A selected HSE cel owns its local chart and motion. The current actor
    // supplies only the parent/camera; ordinary compatible trajectories use
    // the current numerical author while the instance keeps its resources.
    const auto &author=discrete_part ? source : current;
    const auto *parent=discrete_part ? &current : nullptr;
    auto &pose=selected.value.emplace<scene_source::WorldSample>(author,discrete_part ? current.source.camera : author.source.camera);
    visual_state::evaluate_into(pose,author,{0,time},parent);
    unsigned cel_phase=0;
    if(!authored && visual_state::smooth_animation_transitions()) {
        // The battle model is authored in view space before the display
        // bank is sealed. Sample its existing trajectory at the same age
        // as the displayed chart. The camera and local animation retain
        // their own clocks. Never borrow motion across a membership gap.
        const auto &placement=current.placement_visual;
        if(selected.author==world.object.get() && current.actor_local_revision &&
           placement && placement->actor && world.placement_seal>=0) {
            const auto &curve=*placement->actor;
            const auto &last=*curve.last_segment();
            using Curve=visual_state::ActorCurve;
            const auto lead=world.placement_seal-last.end.time_ns;
            if(last.fields==(Curve::placement|Curve::orientation) && last.continuous &&
               lead>0 && lead<=scene_source::visual_history_ns+visual_state::tick_ns &&
               time<world.placement_seal && curve.covers(time-lead))
                curve.sample(pose,time-lead);
        }
        if(const auto &motion=author.cel_motion;motion) {
            const auto &a=motion->from,&b=motion->to;
            const auto &image=node.material->native_image;
            if(a==b || (image && !node.sampled_surface && !node.material->replacement && !node.texture &&
               a.x+a.w<=image->width && a.y+a.h<=image->height && b.x+b.w<=image->width &&
               b.y+b.h<=image->height && image->width<=256 && image->height<=256 && a.w*a.h<=16384)) {
                // A sealed local chart may reach the visual clock after
                // its EE author. Start at its first visible sample, so
                // buffering cannot silently skip the first part of a step.
                auto since=&node==world.object.get() ? world.chart_since : motion->start;
                if(&node!=world.object.get() && world.resources) {
                    const auto &past=*world.resources;
                    const auto it=std::ranges::upper_bound(past,time,{},&OwnedScene::PastResource::until_ns);
                    if(it!=past.end() && it->value.get()==&node)since=it->since_ns;
                }
                const auto delay=since-motion->start;
                const auto sample_time=time-(delay>0 && delay<motion->duration ? delay : 0);
                const auto step=cel_phase=motion->step(sample_time);
                const auto phase=float(step)/scene_source::CelMotion::steps;
                if(step) {
                    if(pose.model[0][1] || pose.model[1][0] || motion->target[0][1] || motion->target[1][0]) {
                        const visual_state::TransformMotion transform;
                        pose.model=transform.at(pose.model,motion->target,phase);
                    } else for(unsigned i:{0u,1u,3u})
                        pose.model[i]=visual_state::mix(pose.model[i],motion->target[i],phase);
                }
                const auto shift=motion->offset(sample_time-motion->start,visual_state::tick_ns);
                pose.model[3][0]+=shift[0];pose.model[3][1]+=shift[1];
                if(step && a!=b) {
                    pose.cel_step=step;
                    pose.cel_target=b.x|(b.y<<8)|((b.w-1)<<16)|((b.h-1)<<24);
                }
            }
        } else if(discrete_part)sample_hse_bridge(pose,world,node,time);
    }
    if(scene_trace::observing() && author.actor_local_revision) {
        scene_trace::graphics(scene_trace::Stage::cel_sample,
            {author.resource,scene_trace::ns(time),cel_phase,pose.cel_step,authored,
             visual_state::smooth_animation_transitions(),bool(node.material->native_image),bool(node.texture),
             bool(node.material->replacement),bool(node.sampled_surface)},nullptr,&pose.model);
    }
    SampledWorld result(author,pose,pose.camera,&pose,parent);
    if(bool(result.program)!=bool(source.program) ||
       (result.program && result.program->program!=source.program->program))
        result.program=source.program.get();
    if(preparation && !preparation->held_local.has_value()) {
        const auto held=[](const auto &state) {
            return !state || ((!state->object || state->object->held()) && (!state->actor || state->actor->held()));
        };
        preparation->held_local=source.space!=scene_source::WorldSpace::particle &&
            (!source.program || !source.program->skin || !source.program->skin->animated()) &&
            !source.visual_updates && !source.placement_updates && held(source.visual) && held(source.placement_visual) &&
            equal_raster_bytes(static_cast<const scene_source::WorldPose &>(source),result.pose);
    }
    return result;
}
}

OwnedScene::Execution::Storage &OwnedScene::Execution::workspace() const {
    if(!storage) {
        for(auto &available:sample_storage)if(available) {
            storage=std::move(available);break;
        }
        if(!storage)storage=std::make_unique<Storage>();
    }
    return *storage;
}

OwnedScene::Execution::~Execution() {
    if(local_sampler) {
        local_sampler->cameras.reset();
        for(auto &available:sample_samplers)if(!available) {
            available=std::move(local_sampler);break;
        }
    }
    if(!storage)return;
    storage->clear(); // release every sampled palette and borrowed pointer
    constexpr std::size_t capacity_limit=8u<<20;
    if(storage->capacity_bytes()>capacity_limit)return;
    for(auto &available:sample_storage)if(!available) {
        available=std::move(storage);break;
    }
}

OwnedScene::Execution::Execution(const OwnedScene &owner,std::int64_t time,bool source)
    :Sample(time),scene(owner),physical(source),authored_samples(source || owner.authored_only()) {
    if(!physical && (!authored_samples || !visual_state::smooth_animation_transitions()))
        sampler=visual_state::active_scene_sampler;
    if(!sampler) {
        for(auto &available:sample_samplers)if(available) {
            local_sampler=std::move(available);break;
        }
        if(!local_sampler)local_sampler=std::make_unique<visual_state::SceneSampler>();
        sampler=local_sampler.get();
        // Reuse storage/readers only. Every physical or standalone output
        // starts a fresh observation, including at the same game time.
        sampler->begin({},time,authored_samples ? visual_state::SceneHistory::authored : visual_state::SceneHistory::visual);
    }
    sampler->cameras.bind_recording(scene.camera_sources,time);
}

const SampledWorld &OwnedScene::Execution::WorldValue::sample() const {
    if(!sampled)throw std::logic_error("Sampling an unobserved World action");
    return *sampled;
}

const OwnedScene::Execution::WorldValue &OwnedScene::Execution::world(std::size_t action,bool sample_pose,bool retain) const {
    if(sample_pose)++sampled_work.world_requests;
    auto &work=workspace();
    const auto &world=std::get<World>(scene.actions[action]);
    auto *selected=action<work.world_indices.size() && work.world_indices[action].observation==work.observation
        ? work.world_indices[action].value : nullptr;
    if(!selected) {
        if(retain) {
            if(work.world_indices.size()<scene.actions.size())work.world_indices.resize(scene.actions.size());
            selected=&work.worlds.emplace_back();
            work.world_indices[action]={work.observation,selected};
            ++sampled_work.retained_worlds;
        } else {
            work.transient.clear();selected=&work.transient;
        }
        static_cast<World::Selection &>(*selected)=world.select(time_ns,authored_samples);
    }
    auto &value=*selected;
    if(!sample_pose || !value.node || value.sampled)return value;
    value.sampled.emplace(sample_world_into(world,value,time_ns,physical,authored_samples));
    ++sampled_work.world_evaluations;
    const auto &sampled=*value.sampled;
    // A held local pose can still receive a new camera product or gloss eye.
    value.source_program=sampled.program && !sampled.program->uv && !sampled.camera_driven &&
        &sampled.pose==&value.node->source.object;
    return value;
}

const WorldModelUniform &OwnedScene::Execution::model(const WorldValue &value) const {
    ++sampled_work.model_requests;
    // Held poses and unprogrammed fields use the source's canonical
    // constants; pointer identity admits the cached material proof.
    if(!value.sample().program || value.source_program)return value.node->program_state();
    auto &work=workspace();
    if(!value.model) {
        const auto inputs=value.sample().model();
        const auto *program=inputs.program;
        // A sampled camera does not change model constants shared by
        // parts of the same rigid model. Compare the resolved normal rather
        // than restricting reuse to exact authored-time pictures.
        const bool compare_normal=scene.authored_frame_ns || inputs.camera;
        const bool shared=!program->uv && !program->skin && !inputs.skin &&
            (compare_normal || (!program->joint && !inputs.normal));
        const bool transient=&value==&work.transient;
        const auto *last=work.last_model;
        // A retained observation must never borrow the overwriteable suffix.
        if(shared && work.last_program==program && (transient || last!=&work.transient_model) &&
           equal_raster_bytes(last->camera,inputs.camera ? work.model_camera.get(*inputs.camera) : program->camera) &&
           equal_raster_bytes(last->normal,inputs.normal ? *inputs.normal : program->normal_matrix()) &&
           equal_raster_bytes(last->eye,inputs.camera && (program->program==3 || program->program==4) ?
                inputs.camera->eye : program->eye)) {
            value.model=last;
        } else {
            ++sampled_work.model_evaluations;
            auto &model=transient ? work.transient_model : work.models.emplace_back();
            model=world_model_uniform(inputs,time_ns,&work.model_camera);
            value.model=&model;
            work.last_program=shared ? program : nullptr;
            work.last_model=&model;work.last_model_key.reset();
        }
    }
    return *value.model;
}

const OwnedScene::Execution::EffectValue &OwnedScene::Execution::effect(
        const std::shared_ptr<const screen_source::EffectGeometry> &geometry) const {
    ++sampled_work.effect_requests;
    // The scene sampler is the sole owner across all output reuse probes,
    // GPU admission and recording. Keep the immutable interval too, so a
    // later consumer can select a resident morph without projecting again.
    return sampler->effect(geometry,time_ns,[&] {
        EffectValue value;
        if(geometry->slide && !authored_samples)
            value.geometry=geometry->slide.sample({geometry->endpoint,geometry->count},scene.source_time_ns,time_ns);
        else value.geometry=screen_source::sample_effect(*geometry,time_ns,authored_samples,&value.camera,&value.interval);
        ++sampled_work.effect_evaluations;
        return value;
    },authored_samples);
}

std::unique_ptr<::at1::vulkan_scene::VisualScene::Sample> OwnedScene::sample_at(std::int64_t time) const {
    return std::make_unique<Execution>(*this,time);
}

std::optional<::at1::vulkan_scene::VisualReuse> OwnedScene::Execution::reuse_recording(
        const ::at1::vulkan_scene::VisualScene &recording,const ::at1::vulkan_scene::VisualTarget &target) const {
    const auto *old=dynamic_cast<const OwnedScene *>(&recording);
    return old ? scene.match_paint(*old,target,time_ns,physical,this) : std::nullopt;
}

bool OwnedScene::Execution::record_at(At1VkEncoder encoder,const ::at1::vulkan_scene::VisualTarget &target) const {
    return scene.record(time_ns,encoder,target,nullptr,{},nullptr,nullptr,nullptr,false,this);
}

bool OwnedScene::Execution::record_over(const ::at1::vulkan_scene::VisualScene &prior,
        At1VkEncoder encoder,const ::at1::vulkan_scene::VisualTarget &target) const {
    return scene.record(time_ns,encoder,target,nullptr,{},dynamic_cast<const OwnedScene *>(&prior),nullptr,nullptr,false,this);
}

void OwnedScene::WorldSamples::append(const WorldInstance &node,const SampledWorld &sample,
        const WorldModelUniform &program,bool source_program,bool shared_pose) {
    Entry entry{&node,sample.author.resource,sample.author.lifetime,sample.author.instance};
    entry.programmed=bool(sample.program);
    if(shared_pose) {
        // The adjacent part has the same sampled and authored pose. Reuse
        // numerical indices, never its resource identity or mesh owner.
        const auto &prior=entries.back();
        entry.camera=prior.camera;entry.local=prior.local;entry.program=prior.program;
        entries.push_back(entry);
        return;
    }
    if(cameras.empty() || !cameras.back().matches(sample.camera))cameras.emplace_back(sample.camera);
    entry.camera=cameras.size()-1;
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
    if(!cameras[entry.camera].matches(sample.camera))return false;
    const auto &author=sample.author;
    if(entry.resource!=author.resource || entry.lifetime!=author.lifetime || entry.instance!=author.instance ||
       entry.programmed!=bool(sample.program))return false;
    const auto &local=entry.local!=source ? locals[entry.local] :
        static_cast<const scene_source::WorldPose &>(entry.node->source.object);
    return &local==&sample.pose || equal_raster_bytes(local,sample.pose);
}

// A new EE publication may acquire a fresh instance for the same rigid draw
// while its preceding image is in flight. Compare the retained raster inputs
// separately from the local pose and camera sampled at presentation time.
namespace {
bool same_rigid_world_chart(const WorldInstance &a,const WorldInstance &b) {
    const auto &s=a.source, &t=b.source;
    const auto &x=s.object, &y=t.object;
    // Source leases and any explicit decoded view describe the sampled
    // texture even before the material has allocated its GPU representation.
    // Animation and model owners select numerical operands; they are not
    // raster resources. The output's Execution compares the exact sampled
    // pose, camera, normal, skin and program below, including later authors
    // at the same timestamp. A normal-prefix stream has its own immutable
    // resource identity and must agree independently of those coefficients.
    // The mesh owner already proves ordered vertex and guard equivalence
    // across lazy source snapshots. A different snapshot address does not
    // invalidate those pixels once mesh and selected prefix still agree.
    return bool(x.program)==bool(y.program) && a.skin_prefix==b.skin_prefix &&
        !a.sampled_surface && !b.sampled_surface &&
        x.space!=scene_source::WorldSpace::particle && x.space==y.space &&
        x.panorama_edge==scene_source::PanoramaEdge::none && x.panorama_edge==y.panorama_edge &&
        a.mesh==b.mesh && a.material==b.material && a.texture==b.texture &&
        s.native_image==t.native_image && x.atlas_cell==y.atlas_cell &&
        x.prim==y.prim && x.source.kind==y.source.kind && x.source.version==y.source.version &&
        x.source.local==y.source.local &&
        s.room_visibility==t.room_visibility && s.room_member==t.room_member &&
        s.width==t.width && s.height==t.height && s.xy_offset==t.xy_offset && a.scissor==b.scissor &&
        !x.floor_plane_count && !y.floor_plane_count && s.replacement==t.replacement &&
        s.setup==t.setup && s.mip_policy==t.mip_policy;
}
} // namespace

static bool same_rigid_world_draw(const WorldInstance &a,const WorldInstance &b) {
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
        (a.effect==b.effect || (a.effect && b.effect && a.effect->recipe()==b.effect->recipe())) &&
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
        const ::at1::vulkan_scene::VisualTarget &target,std::int64_t time,bool physical,const Execution *execution) const {
    const bool authored_samples=physical || authored_only();
    const auto *old=&previous;
    const auto *paint=old->paint_for(target);
    if(!paint || !paint->submitted || !paint->reusable || time<0 || trace || seed!=paint->seed || device!=old->device ||
       chart()!=old->chart() || clear!=old->clear ||
       actions.size()!=old->actions.size())return {};
#ifdef _WIN32
    if(at1_input_response::enabled())return {};
#endif
    // A repeat at the exact authored endpoint has no live memberships,
    // cameras or resource history to re-evaluate. paint_for proved the
    // tape's write generation; reusable excludes external draw operands.
    if(!physical && this==old && authored_frame_ns==time && paint->time==time && geometry_current && !source_raster) {
        if(scene_trace::observing())
            scene_trace::graphics(scene_trace::Stage::reuse,
                {scene_trace::ns(time),scene_trace::ns(paint->time),picture,old->picture,target.generation(),paint->sample.content});
        return paint->sample;
    }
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
    // Structural rejection and raster-only reuse need no numerical sample.
    std::optional<Execution> standalone;
    if(!execution)execution=&standalone.emplace(*this,time,physical);
    ps2::visual_state::SceneSampleScope sample_scope(*execution->sampler);
    SampledCamera camera;
    const auto effects=paint->sampled_effects();
    std::size_t canvas_index=0,world_index=0,effect_index=0,raster_index=0;
    // A paint lease proves the same owner's immutable tape. Check only
    // its dynamic operands on repeated visual samples; across publications
    // retain the full structural/material comparison in authored order.
    const bool dynamic_only=this==old && geometry_current && !source_raster;
    const auto count=dynamic_only ? sample_actions.size() : actions.size();
    for(std::size_t ordinal=0;ordinal<count;++ordinal) {
        const auto i=dynamic_only ? sample_actions[ordinal] : ordinal;
        const auto &action=actions[i], &prior=old->actions[i];
        if(action.index()!=prior.index())return {};
        if(std::holds_alternative<World>(action)) {
            const auto &painted=paint->worlds.entries[world_index++];
            const auto &observed=execution->world(i,false);
            if(!observed.node) { if(painted.node)return {}; continue; }
            const auto &node=*observed.node;
            if(!painted.node || (&node!=painted.node && !same_rigid_world_draw(node,*painted.node)))return {};
            const auto &sample=execution->world(i).sample();
            if(!paint->worlds.matches(painted,sample))return {};
            if(sample.program) {
                const auto &before=painted.program==WorldSamples::source
                    ? painted.node->program_state() : paint->worlds.programs[painted.program];
                const auto &program=execution->model(observed);
                if(program.reads_uv_buffer() || (&program!=&before && program!=before))return {};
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
                if(effect_index>=effects.size())return {};
                const auto raster=dynamic_only ? effect_ordinals[effect_index].raster : raster_index;
                const auto &before=effects[effect_index++];
                if(before.camera) {
                    if(authored_samples || !draw->run.effect->camera_recipe())return {};
                    auto selected=screen_source::select_effect_camera(*draw->run.effect->geometry,time);
                    if(!selected)return {};
                    const auto now=EffectUpload::Entry::select_camera(i,raster,*draw,std::move(*selected));
                    if(!now.matches(before))return {};
                    camera.observe(now.camera->camera,projection);
                } else {
                    const auto &sample=execution->effect(draw->run.effect->geometry);
                    if(!EffectUpload::Entry::select(i,raster,*draw,sample.geometry).matches(before))return {};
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
            if(!(*authored)->same_scene_sample(time,*previous,paint->time))return {};
        }
    }
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::reuse,
            {scene_trace::ns(time),scene_trace::ns(paint->time),picture,old->picture,target.generation(),paint->sample.content});
    return ::at1::vulkan_scene::VisualReuse{paint->sample.content,camera.result()};
}

std::uint64_t OwnedScene::Execution::world_visual_key(const WorldValue &value,const WorldModelUniform &model) const noexcept {
    const auto &node=*value.node;
    const auto &sample=*value.sampled;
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
    // Only numeric inputs enter the content key. A transient block can be
    // overwritten at the same address, so model() resets its digest on fill.
    std::uint64_t program_key{};
    if(sample.program) {
        if(node.program && &model==&node.program->state)program_key=node.program->content;
        else if(&model==storage->last_model) {
            auto &key=storage->last_model_key;
            if(!key)key=XXH3_64bits(&model,sizeof(model));
            program_key=*key;
        } else program_key=XXH3_64bits(&model,sizeof(model));
    }
    const Inputs inputs{
        {author.resource,author.lifetime,author.instance,geometry.revision,geometry.variant,
         node.sampled_surface ? node.sampled_surface.generation : 0,program_key},
        node.source.object.source.local,sample.pose,sample.camera.view,sample.camera.projection,
        std::uint32_t(bool(node.sampled_surface))};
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
    const At1VkImageSize extent{target.layout().width,target.layout().height,1};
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

void reset_physical_prefix() noexcept {
    physical_prefix.reset();visual_model_prefix.reset();
    // Recycled readers must not pin authors across a source epoch reset.
    for(auto &sampler:sample_samplers)if(sampler)sampler->reset();
}

scene_snapshot_batch::DisjointRects OwnedScene::screen_damage(const OwnedScene &prior,const TargetPaint &paint,
        std::span<const scene_snapshot_batch::Rect> selected_bounds,std::span<const EffectUpload::Entry> effects,
        std::int64_t time) const {
    using scene_snapshot_batch::Rect;
    scene_snapshot_batch::DisjointRects damage;
    // The old displayed time is not a receipt: a live channel may have
    // published a covering interval since that image was actually recorded.
    // Compare the values and bounds that reached that particular target.
    const auto before=paint.sampled_effects();
    if(effects.size()!=effect_ordinals.size() || before.size()!=prior.effect_ordinals.size() ||
       paint.canvases.size()!=prior.geometry->canvas_actions.size()) {
        damage.include({0,0,width,height});
        return damage;
    }
    const auto prior_bounds=[&](const Draw &draw,std::size_t n) {
        return draw.run.effect ? before[draw.effect_slot].bounds : prior.geometry->bounds[n];
    };
    const auto matches=[&](const Draw &a,const Draw &b) {
        if (!same_raster_state(a,b) || !std::ranges::equal(setup_for(a),prior.setup_for(b))) return false;
        if (a.run.effect) return effects[a.effect_slot].matches(before[b.effect_slot]);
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
        damage.include(selected_bounds[n]);damage.include(prior_bounds(b,n));
    }
    for (const auto box:selected_bounds.subspan(shared,end-shared))damage.include(box);
    for (auto n=shared;n<old_end;++n)damage.include(prior_bounds(*next_draw(old),n));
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
