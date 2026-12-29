#pragma once

#include "world_pass.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

// The first surviving raster consumer chooses the output's attachment
// requirements before its deferred clear is recorded.
using WorldTargetInitialization=std::function<void(bool raw_depth)>;

const WorldMaterialPlan &world_pc_material(const WorldInstance &node,
        const SampledWorld &sample,const WorldDrawParameters &state,const WorldModelUniform &program,bool physical=false);

bool world_uses_pc_material(const pc_material::Material &material,const SceneDepth &depth,
        std::uint32_t mask);

const WorldParameters &world_source_parameters(const WorldInstance &node,WorldDrawPreparation &preparation,
        const scene_source::Matrix *chart=nullptr,const WorldUniform *panel=nullptr);

// Start with the authored scissor even on a previously cropped, prepared
// draw. Empty support stops admission before any GPU resource is acquired.
bool world_coverage(WorldPaint &paint,qmap_alpha_support::RasterCoverage &regions,
        const WorldInstance &node,const pc_material::Material &material,
        const SampledWorld &draw,const WorldDrawParameters &state,unsigned vertices) noexcept;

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
bool prepare_local_roster(WorldPaint &paint,const WorldInstance &node,
        SceneBindings &bindings,const WorldMaterialPlan &plan,PairedMaterial mode);

// Evaluate both opacity outcomes in primitive order. A failed gate preserves
// the previous D32, including fractional values imported by a render surface.
std::optional<bool> record_ordered_coverage(WorldPath path,At1VkEncoder encoder,SceneRenderPass &pass,Gen &target,
        const WorldInstance &node,const WorldDrawParameters &state,const pc_material::Material &material,WorldPaint &paint,
        At1VkTexture color,At1VkTexture floating,unsigned vertices,unsigned instances,
        bool physical,const auto &write_bounds,const auto &bind_direct,SceneBindings &bindings,
        const qmap_alpha_support::RasterCoverage &coverage,const auto &prepare_vertices,const auto &plan_for,
        const WorldTargetInitialization *initialize=nullptr) {
    auto &depth=*target.depth_owner;
    const auto &a=material.passes[0];
    const auto &object=node.source.object;
    const bool billboard=path==WorldPath::field && object.source.version==scene_source::qmap_version &&
        !object.program && object.space==scene_source::WorldSpace::billboard && node.mesh->unit_w &&
        state.xy_kind[3]<2.f && vertices==6;
    const bool triangles=(path==WorldPath::model || path==WorldPath::unlit_model) &&
        paint.paired_coverage && node.mesh->arity==3 && state.xy_kind[3]==0.f;
    if ((!billboard && !triangles) || instances!=1 || node.material->replacement || node.sampled_surface ||
        !depth.z16_range || node.material->setup[23]!=0xffffu || paint.indirect ||
        !material.framebuffer_coverage()) return {};
    const bool interlock=g_gpu.unlit_coverage_interlock && path==WorldPath::unlit_model &&
        depth.exact_float_view && node.material->routes.stock_level_zero && material.interlock_source_over() &&
        target.supports_ordered_feedback(color,floating);
    if (!interlock && (!g_gpu.covered_field_module ||
        !(depth.integer ? (at1VkTextureGetUsage(depth.integer)&At1VkTextureUsage_InputAttachment) :
            bool(g_gpu.covered_field_pl))))return {};
    if (!depth.exact_float_view && !(at1VkTextureGetUsage(floating)&At1VkTextureUsage_Sampled))return {};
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
    if (depth.exact_float_view && depth.integer_pending()) {
        if (!depth.raster_supplies_integer())return {};
        if (!pass.close(world_split_depth))return false;
        depth.ensure_integer(encoder,target.w,target.h,floating);
    }
    const auto &owner=*node.material;
    using namespace pc_material;
    const bool repeat=owner.routes.covered_repeat && path==WorldPath::unlit_model && node.sampled_texture()==owner.texture &&
        material.depth==DepthCompare::greater_equal && material.premultiply==Premultiply::weight &&
        material.source==pc_material::Factor::one && material.destination==pc_material::Factor::inverse_source_alpha;
    if (interlock) {
        const auto targets=target.bind_ordered_feedback(color,floating);
        if (!targets)return false;
        bind_direct();
        paint.pipelines={repeat && g_gpu.unlit_coverage_repeat ?
            g_gpu.unlit_coverage_repeat : g_gpu.unlit_coverage_interlock};
        // A single ordered draw consumes the compact rigid triangle list.
        // Multi-pass snapshot ranges below still need the authored ordinals.
        paint.count=3u*node.mesh->rigid_triangles;
        pass.audit_object(node,depth,material,&paint,paint.count,instances,"interlock_coverage");
        if (!pass.record_map_ordered(encoder,floating,color,depth.integer,targets,paint))return false;
        depth.native_write(true,0xffffu);
        return true;
    }
    const WorldMaterialPlan &plan=plan_for();
    if (repeat && material.operation==Operation::add && can_share_paired_roster(depth)) {
        if (const auto targets=target.bind_ordered_feedback(color,floating)) {
            prepare_vertices();
            if (!prepare_local_roster(paint,node,bindings,plan,PairedMaterial::coverage)) return false;
            pass.audit_object(node,depth,material,&paint,paint.count,instances,"ordered_coverage_paired");
            if (!pass.record_map_ordered(encoder,floating,color,depth.integer,targets,paint)) return false;
            depth.native_write(true,0xffffu);
            return true;
        }
    }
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
    }
    bind_direct();
    const bool floating_input=!depth.exact_float_view;
    // The setup and texture belong to this plan. A billboard's fixed-UV
    // linear filter shares one exact level-zero footprint across actor and
    // cutout art. Keep all other texture functions, gates and charts general.
    const auto &w=owner.setup;
    constexpr unsigned textured_linear=2u|16u|64u|8192u|16384u; // TME, FST, ATE, TCC, bilinear
    const bool fixed=billboard && owner.routes.stock_level_zero && material.interlock_source_over() &&
        material.alpha==AlphaCompare::greater_equal && (w[0]&textured_linear)==textured_linear &&
        !(w[7]&0x330000u) && !(w[raster_word::source_flags]&~(4u|262144u));
    const bool modulate=repeat || fixed;
    auto &pipeline=plan.covered[static_cast<unsigned>(path)][floating_input][modulate];
    if (!pipeline) pipeline=pc_pipeline_for(material,a,path,false,PipelineUse::Draw,false,true,
        owner.routes.stock_level_zero,floating_input,false,modulate);
    if (!pipeline)return false;
    pass.audit_object(node,depth,material,&paint,vertices,instances,"ordered_coverage");
    if(!pass.begin_covered_field(encoder,target_views,input))return false;
    if(coverage.count>1) {
        const auto outer=paint.scissor;
        for(const auto &strip:std::span(coverage.strips).first(coverage.count)) {
            paint.scissor=strip;
            pass.draw_ordered(paint,pipeline,vertices);
        }
        paint.scissor=outer;
    } else pass.draw_ordered(paint,pipeline,vertices);
    if (scratch)mark_world_depth(depth,node,paint,write_bounds);
    return true;
}

bool world_pc_pipelines(const WorldInstance &node,const WorldMaterialPlan &plan,
        WorldPath path,std::array<At1VkRenderPipeline,4> &out,bool paired_depth=false);

// Apply the transient repair only to the local draw copy. The resident
// preparation must retain its authored scissor for later complete frames.
inline bool clip_field_repair(WorldPaint &paint,scene_snapshot_batch::Rect repair) {
    if (!repair.area())return true;
    auto &s=paint.scissor;
    const auto box=scene_snapshot_batch::intersection({s[0],s[1],s[2],s[3]},repair);
    s={box.x,box.y,box.w,box.h};
    return box.area()!=0;
}

bool record_prepared_world(At1VkEncoder encoder,SceneRenderPass &world_pass,
        SceneBindings &transient_bindings,const WorldInstance &node,WorldDrawPreparation &preparation,WorldPreparedNative &prepared,Gen &target,
        At1VkTexture color,At1VkTexture depth_view,
        const scene_source::Camera &sample_camera,unsigned instances,bool share_charts,bool room_visible,bool physical,
        const scene_source::Matrix *chart,const WorldUniform *panel,
        const auto &write_bounds,const auto &own_raster,const WorldTargetInitialization *initialize,
        scene_snapshot_batch::Rect repair) {
    auto paint=prepared.paint;
    if (room_visible && prepared.vertices<=6) paint.cull=false;
    qmap_alpha_support::RasterCoverage regions;
    const SampledWorld sample{node.source.object,node.source.object,sample_camera};
    if(!world_coverage(paint,regions,node,prepared.material,sample,preparation.state,prepared.vertices)) {
        world_pass.audit_object(node,*target.depth_owner,prepared.material,nullptr,0,0,"empty_bounds");
        return true;
    }
    if (!clip_field_repair(paint,repair))return true;
    admit_world_geometry(node,encoder);
    const auto &texture=node.resolved_texture();
    if(texture && paint.indirect_key.image==texture->texture)texture->use(encoder);
    const auto &uniform=world_source_parameters(node,preparation,chart,panel).slice;
    paint.material_offsets[0]=static_cast<std::uint32_t>(uniform.offset);
    if(paint.indirect) paint.pose_page=uniform.buffer;
    bool hit=true;
    auto &key=paint.indirect_key;
    if(uniform.buffer!=key.view) {
        key.view=uniform.buffer;
        if(!prepared.sample_group || prepared.sample_pose_page!=uniform.buffer) {
            const auto create=[&]{return create_scene_material_group(key);};
            const auto group=!node.resident_material() ?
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
            color,depth_view,prepared.vertices,instances,physical,write_bounds,[]{},transient_bindings,regions,[]{},prepared_plan,initialize)) {
        if(*folded)own_raster(paint);
        return *folded;
    }
    // A held panorama may lose (or regain) the projected panel when only
    // the camera changes. Its material stays resident, but the vertex entry
    // must follow the current uniform, not the first camera that drew it.
    if (paint.indirect && prepared.material.uses_depth() && node.material->routes.stock_level_zero &&
        preparation.state.parameters[2] && node.source.object.panorama_edge!=scene_source::PanoramaEdge::none) {
        const auto path=panel && panel->parameters[2]<0.f ? WorldPath::field_panorama : WorldPath::field;
        if (path!=prepared.vertex_path && !world_pc_pipelines(node,prepared_plan(),path,paint.pipelines)) return false;
    }
    world_pass.audit_object(node,*target.depth_owner,prepared.material,&paint,prepared.vertices,instances,"prepared");
    if(initialize)(*initialize)(false);
    const WorldAttachments attachments{color,nullptr,depth_view,nullptr,nullptr};
    if(!world_pass.record_ranges(encoder,attachments,paint,prepared.vertices,instances))return false;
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
        const WorldTargetInitialization *initialize=nullptr,scene_snapshot_batch::Rect repair={});

} // namespace live
} // namespace ps2::renderer::gpu::hw
