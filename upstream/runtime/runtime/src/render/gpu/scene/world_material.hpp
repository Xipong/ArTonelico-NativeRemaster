#pragma once

#include "world_pass.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

// The first surviving raster consumer chooses the output's attachment
// requirements before its deferred clear is recorded.
using WorldTargetInitialization=std::function<void(bool raw_depth)>;

pc_material::Proof world_pc_proof(const WorldInstance &node,
        const SampledWorld &sample,const WorldDrawParameters &state,const WorldModelUniform &program,
        WorldDrawPreparation &preparation);

const WorldMaterialPlan &world_pc_material(const WorldInstance &node,
        const SampledWorld &sample,const WorldDrawParameters &state,const WorldModelUniform &program,bool physical=false);

bool world_uses_pc_material(const pc_material::Material &material,const SceneDepth &depth,
        std::uint32_t mask);

bool field_rectangle_chart(const WorldDrawParameters &state,const scene_source::Camera &camera);

const WorldParameters &world_source_parameters(const WorldInstance &node,WorldDrawPreparation &preparation,
        const scene_source::Matrix *chart=nullptr,const WorldUniform *panel=nullptr,bool field_chart=false);

struct WorldCoverage {
    // One CPU decision, shared by resource admission and raster execution.
    // A prepared draw resamples from the source scissor, never its prior crop.
    std::array<unsigned,4> scissor;
    qmap_alpha_support::RasterCoverage regions;
    unsigned count{};
    bool paired{};

    void apply(WorldPaint &paint) const noexcept {
        paint.scissor=scissor;
        paint.count=count;
        paint.paired_coverage=paired;
    }
};

std::optional<WorldCoverage> world_coverage(const WorldInstance &node,const pc_material::Material &material,
        const SampledWorld &draw,const WorldDrawParameters &state,
        const scene_source::Camera &camera,unsigned vertices) noexcept;

bool record_model_coverage(At1VkEncoder encoder,SceneRenderPass &pass,const WorldAttachments &target,
        WorldPaint paint,const WorldUniform &state,const WorldModelUniform &model,
        const scene_source::WorldGeometry &mesh);

void mark_world_depth(SceneDepth &depth,const WorldInstance &node,const WorldPaint &paint,
                      const auto &write_bounds) {
    const auto &sc=paint.scissor;
    scene_snapshot_batch::Rect bounds{sc[0],sc[1],sc[2],sc[3]};
    if (!bounds.area()) return;
    // Only spend CPU projection work on a depth owner with real integer
    // demand. Reduced authored scissors already bound the hardware writes.
    // Visibility may stop at the first covered corner and return the entire
    // scissor. Export needs the conservative write footprint, including
    // every projected corner and the same rounding proof as slot repair.
    if (sc==node.scissor && depth.needs_depth_bounds(bounds)) {
        bounds=write_bounds();
        if (!bounds.area()) return;
    }
    depth.mark_native_depth_write(node.material->setup[23],true,bounds);
}

// Material contract behind WorldMaterial::routes.stock_level_zero. Draws read
// the resolved route; this evaluates the setup, image and replacement inputs.
bool can_use_stock_level_zero(const WorldMaterial &material);

At1VkDescriptorSet covered_depth_input(At1VkTexture texture,At1VkDescriptorSet &input);

inline bool can_share_paired_roster(const SceneDepth &depth) {
    return g_gpu.world_indirect && g_gpu.pc_dual_source && g_gpu.covered_field_module &&
        g_gpu.paired_roster_layout && g_gpu.map_ordered_local &&
        depth.exact_float_view && depth.z16_range && !depth.integer_pending();
}

// Coverage mode draws the plan's first pass. Signed source-over replaces the
// material color with the decoded texel and keeps only ordered depth.
bool prepare_local_roster(WorldPaint &paint,const WorldInstance &node,const NativeBufferSlice &pose,
        SceneBindings &bindings,const WorldMaterialPlan &plan,PairedMaterial mode);

// Evaluate both opacity outcomes in primitive order. A failed gate preserves
// the previous D32, including fractional values imported by a render surface.
std::optional<bool> record_ordered_coverage(WorldPath path,At1VkEncoder encoder,SceneRenderPass &pass,Gen &target,
        const WorldInstance &node,const WorldDrawParameters &state,const pc_material::Material &material,WorldPaint &paint,
        At1VkTexture color,At1VkTexture floating,unsigned vertices,unsigned instances,
        bool physical,const auto &write_bounds,const NativeBufferSlice &pose,SceneBindings &bindings,
        const qmap_alpha_support::RasterCoverage &coverage,const auto &prepare_vertices,const auto &plan_for,
        const WorldTargetInitialization *initialize=nullptr) {
    using Gate=pc_material::Gate;
    auto &depth=*target.depth_owner;
    const auto &a=material.passes[0],&b=material.passes[1];
    const auto &object=node.source.object;
    const bool billboard=path==WorldPath::field && object.source.version==scene_source::qmap_version &&
        !object.program && object.space==scene_source::WorldSpace::billboard && node.mesh->unit_w &&
        state.xy_kind[3]<2.f && vertices==6;
    const bool triangles=(path==WorldPath::model || path==WorldPath::unlit_model) &&
        paint.paired_coverage && node.mesh->arity==3 && state.xy_kind[3]==0.f;
    if (!g_gpu.covered_field_module || (!billboard && !triangles) || instances!=1 ||
        node.material->replacement || node.sampled_surface ||
        !depth.z16_range ||
        !(depth.integer ? (at1VkTextureGetUsage(depth.integer)&At1VkTextureUsage_InputAttachment) : bool(g_gpu.covered_field_pl)) ||
        node.material->setup[23]!=0xffffu || material.pass_count!=2 || paint.indirect ||
        material.depth==pc_material::DepthCompare::always || a.gate!=Gate::passed || b.gate!=Gate::failed ||
        a.color_mask!=7 || b.color_mask!=a.color_mask || !a.depth_write || b.depth_write ||
        a.alpha_only || b.alpha_only || a.dual_source || b.dual_source) return {};
    if (!depth.exact_float_view && !(at1VkTextureGetUsage(floating)&At1VkTextureUsage_TextureBinding))return {};
    if(initialize)(*initialize)(true);
    if(!depth.integer) {
        if(!pass.close(world_split_depth))return false;
        depth.materialize_integer(encoder,target.w,target.h,floating);
    }
    // A fractional import may still own independent raw samples. Its local
    // raster reads must not repurpose that canonical raw attachment.
    auto *scratch=!depth.exact_float_view && !depth.raster_supplies_integer() ?
        &replay_feedback(physical,target.w,target.h) : nullptr;
    const auto local_depth=scratch ? scratch->raster_input(encoder) : depth.integer;
    const auto input=covered_depth_input(local_depth,scratch ? scratch->qmap_input : depth.local_input);
    const WorldAttachments target_views{color,local_depth,floating};
    if (!input)return false;
    if (!depth.exact_float_view) {
        if (!pass.continues_covered_field(encoder,target_views,input)) {
            if (!pass.close(world_split_depth))return false;
            NativeDepthSync::CachedGroup transient;
            native_depth_sync.sync_authored_depth(encoder,floating,local_depth,{0,0,unsigned(target.w),unsigned(target.h)},
                true,scratch ? transient : depth.export_binding,true);
            if (!scratch)depth.mark_native_depth_write(0xffffu,true);
        }
    } else if (depth.integer_pending()) {
        if (!depth.raster_supplies_integer())return {};
        if (!pass.close(world_split_depth))return false;
        depth.ensure_integer(encoder,target.w,target.h,floating);
    }
    const auto &owner=*node.material;
    using namespace pc_material;
    const bool repeat=owner.routes.covered_repeat && path==WorldPath::unlit_model && node.sampled_texture()==owner.texture &&
        material.depth==DepthCompare::greater_equal && material.premultiply==Premultiply::weight &&
        material.source==pc_material::Factor::one && material.destination==pc_material::Factor::inverse_source_alpha;
    const WorldMaterialPlan &plan=plan_for();
    if (repeat && material.operation==Operation::add && can_share_paired_roster(depth)) {
        if (const auto targets=target.bind_ordered_feedback(color,floating)) {
            prepare_vertices();
            if (!prepare_local_roster(paint,node,pose,bindings,plan,PairedMaterial::coverage)) return false;
            pass.audit_object(node,depth,material,&paint,paint.count,instances,"ordered_coverage_paired");
            if (!pass.record_map_ordered(encoder,floating,color,depth.integer,targets,paint,true)) return false;
            depth.native_write(true,0xffffu);
            return true;
        }
    }
    const bool floating_input=!depth.exact_float_view;
    auto &pipeline=plan.covered[static_cast<unsigned>(path)][floating_input][repeat];
    if (!pipeline) pipeline=pc_pipeline_for(material,a,path,false,PipelineUse::Draw,false,true,
        owner.routes.stock_level_zero,floating_input,false,repeat);
    if (!pipeline)return false;
    pass.audit_object(node,depth,material,&paint,vertices,instances,"ordered_coverage");
    if(coverage.count>1) {
        const auto outer=paint.scissor;
        for(const auto &strip:std::span(coverage.strips).first(coverage.count)) {
            paint.scissor=strip;
            if(!pass.record_covered_field(encoder,target_views,input,pipeline,paint,vertices))return false;
        }
        paint.scissor=outer;
    } else if(!pass.record_covered_field(encoder,target_views,input,pipeline,paint,vertices))return false;
    if (scratch)mark_world_depth(depth,node,paint,write_bounds);
    return true;
}

bool record_prepared_world(At1VkEncoder encoder,SceneRenderPass &world_pass,
        SceneBindings &transient_bindings,const WorldInstance &node,WorldDrawPreparation &preparation,WorldPreparedNative &prepared,Gen &target,
        At1VkTexture color,At1VkTexture depth_view,
        const scene_source::Camera &sample_camera,bool share_charts,bool room_visible,bool physical,
        const scene_source::Matrix *chart,const WorldUniform *panel,bool field_chart,
        const auto &write_bounds,const auto &own_raster,const WorldTargetInitialization *initialize) {
    auto paint=prepared.paint;
    if (room_visible && prepared.vertices<=6) paint.cull=false;
    const auto coverage=world_coverage(node,prepared.material,SampledWorld{node.source.object,node.source.object,sample_camera},
        preparation.state,sample_camera,prepared.vertices);
    if(!coverage) {
        world_pass.audit_object(node,*target.depth_owner,prepared.material,nullptr,0,0,"empty_bounds");
        return true;
    }
    coverage->apply(paint);
    admit_world_geometry(node,encoder);
    const auto &texture=node.material->replacement ? node.material->replacement->texture : node.sampled_texture();
    if(texture && prepared.key.image==texture->texture)texture->use(encoder);
    const auto &uniform=world_source_parameters(node,preparation,chart,panel,field_chart).slice;
    paint.material_offsets[0]=static_cast<std::uint32_t>(uniform.offset);
    if(paint.indirect) paint.pose_page=uniform.buffer;
    if(paint.indirect || world_pass.audits_draws()) {
        paint.indirect_key.view=uniform.buffer;
    }
    bool hit=true;
    if(uniform.buffer!=prepared.key.view) {
        if(!prepared.sample_group || prepared.sample_pose_page!=uniform.buffer) {
            auto key=prepared.key;key.view=uniform.buffer;
            const auto create=[&]{return create_scene_material_group(key);};
            const auto group=node.sampled_surface || node.sampled_texture()!=node.material->texture ?
                transient_bindings.get(key,create,hit) : world_scene_bindings().get(key,texture,create,hit);
            if(!group)return false;
            at1VkDescriptorSetAddRef(group);
            if(prepared.sample_group)at1VkDescriptorSetRelease(prepared.sample_group);
            prepared.sample_group=group;prepared.sample_pose_page=uniform.buffer;
        }
        paint.material=prepared.sample_group;
    }
    world_pass.binding_audit.record(hit);
    const auto *camera=world_camera_parameters(sample_camera,preparation.state,share_charts);
    if(!camera)return false;
    paint.camera=camera->group.get();
    paint.camera_offset=static_cast<std::uint32_t>(camera->slice.offset);
    if(paint.indirect)paint.camera_page=camera->slice.buffer;
    // The prepared contract is the compiled material of a resident plan. Later
    // proofs of another instance may have replaced both variants; the contract
    // then becomes the alternate plan again, without a proof of its own.
    const auto prepared_plan=[&]() -> const WorldMaterialPlan & {
        auto &owner=*node.material;
        auto &plans=owner.plans(physical);
        if (!owner.authored.pose_dependent()) return plans.variants[0];
        for (const unsigned i:{plans.current,1u-plans.current})
            if (plans.variants[i].material==prepared.material) return plans.variants[i];
        auto &alternate=plans.variants[1u-plans.current];
        alternate=WorldMaterialPlan{prepared.material,{}};
        return alternate;
    };
    if (const auto folded=record_ordered_coverage(WorldPath::field,encoder,world_pass,target,node,preparation.state,prepared.material,paint,
            color,depth_view,prepared.vertices,prepared.instances,physical,write_bounds,uniform,transient_bindings,coverage->regions,[]{},prepared_plan,initialize)) {
        if(*folded)own_raster(paint);
        return *folded;
    }
    world_pass.audit_object(node,*target.depth_owner,prepared.material,&paint,prepared.vertices,prepared.instances,"prepared");
    if(initialize)(*initialize)(false);
    const WorldAttachments attachments{color,nullptr,depth_view,nullptr,nullptr};
    const auto first=paint.first;
    for(paint.instance=0;paint.instance<prepared.instances;++paint.instance)
        for(paint.first=first;paint.first<first+prepared.vertices;paint.first+=paint.count)
            if(!world_pass.record(encoder,attachments,paint))return false;
    own_raster(paint);
    if(paint.writes&scene_snapshot_batch::depth)
        mark_world_depth(*target.depth_owner,node,paint,write_bounds);
    return true;
}

// The ordinary stock sampler uses native filtered RGBA exactly when the
// decoded view matches TEX0, no discrete alpha decision remains and the
// material uses the two repeat axes. Keep other passes on their full ABI.
bool repeat_modulate_material(const WorldMaterial &owner,const pc_material::Material &material);
bool uses_repeat_modulate_program(const WorldMaterial &owner,const pc_material::Material &material,WorldPath path);

bool world_pc_pipelines(const WorldInstance &node,const WorldMaterialPlan &plan,
        WorldPath path,std::array<At1VkRenderPipeline,4> &out,bool paired_depth=false);

// A separable affine chart maps the four local corners to two raster X
// and two raster Y values, even after native subpixel quantization. Hardware
// rasterization owns the common diagonal once, including at viewport edges.
bool field_rectangle_chart(const WorldDrawParameters &state,const scene_source::Camera &camera);

// Bound rigid HiP meshes without walking all of their triangles. Small batches
// use per-triangle bounds; deformed or expanded positions need their scissor.
// Every admitted primitive uses the same mesh source and evaluated uniforms
// as the draw below, including a change of resource at the sampled time.
std::optional<scene_snapshot_batch::Rect> projected_triangle_writes(const WorldInstance &node,
        const scene_source::Camera &camera,const WorldDrawParameters &state,
        const WorldModelUniform &model);

// Only the non-particle, immutable local sampler returns the original draw.
// Panorama extension also depends on the output's widescreen mode.
const WorldDrawParameters &sampled_world_uniform(std::optional<WorldDrawParameters> &evaluated,
        const WorldInstance &node,const SampledWorld &sample,const Gen &target,bool physical=false);

void resolve_world_texture(const WorldInstance &node);

bool record_world_instance(At1VkEncoder encoder,SceneRenderPass &world_pass,SceneBindings &transient_bindings,
        const WorldInstance &node,
        const SampledWorld &sample,Gen &target,At1VkTexture color,
        At1VkTexture depth_view,bool exact_attachment_compare,const WorldModelUniform &sampled_program,
        VisualWorldUploads &uploads,
        std::optional<scene_snapshot_batch::Rect> *content_bounds=nullptr,bool room_visible=false,
        scene_snapshot_batch::Rect *suffix=nullptr,bool physical=false,std::uint64_t field_samples_in_use=0,
        const WorldTargetInitialization *initialize=nullptr);

} // namespace live
} // namespace ps2::renderer::gpu::hw
