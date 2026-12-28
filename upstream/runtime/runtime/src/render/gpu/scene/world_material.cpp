// World coverage, material proofs and sampled draw parameters.
#include "world_material.hpp"
#include "source.hpp"
#include "../texture_coverage.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

scene_snapshot_batch::Rect clamp_world_sample_bounds(scene_snapshot_batch::Rect box,const WorldUniform &state,
        const std::array<float,2> &lo,const std::array<float,2> &hi) {
    auto values=std::array{box.x,box.y,box.w,box.h};
    for (unsigned axis=0;axis<2;++axis) {
        const auto density=axis ? double(state.rect[2])/state.rect[1] : double(state.parameters[1])/state.rect[0];
        const auto first=std::max(double(values[axis]),std::floor(double(lo[axis])*density)-3);
        const auto last=std::min(double(values[axis])+values[axis+2],std::ceil(double(hi[axis])*density)+3);
        if (last<=first) return {};
        values[axis]=static_cast<std::uint32_t>(first);
        values[axis+2]=static_cast<std::uint32_t>(last-first);
    }
    return {values[0],values[1],values[2],values[3]};
}

scene_snapshot_batch::Rect particle_sample_bounds(scene_snapshot_batch::Rect box,const WorldUniform &packed) {
    std::array<float,2> lo{INFINITY,INFINITY},hi{-INFINITY,-INFINITY};
    for(const auto &corner:packed.billboard) {
        if(!scene_source::finite(corner)) return box;
        for(unsigned axis=0;axis<2;++axis) {
            const auto fixed=fp::to_fixed(std::bit_cast<std::uint32_t>(corner[axis]),4)&65535u;
            float value=(float(fixed)-packed.xy_kind[axis])/16.f;
            if(axis==0 && packed.rect[3]!=1.f) {
                const float center=packed.rect[0]*0.5f;
                value=std::fma(value-center,packed.rect[3],center);
            }
            lo[axis]=std::min(lo[axis],value);hi[axis]=std::max(hi[axis],value);
        }
    }
    return clamp_world_sample_bounds(box,packed,lo,hi);
}

void WorldDrawPreparation::republish(unsigned changes) {
    if(!changes)return;
    if((changes&pose_inputs) || ((changes&material_inputs) && state.parameters[2])) {
        held_local.reset();panorama.reset();pending_source_pose=true;
    }
    if(changes&(pose_inputs|material_inputs))source_pc_proof.reset();
    if(prepared_native && (changes&(native_inputs|material_inputs|pose_inputs)))prepared_native->reset();
    // Preserve the immutable slice until the new chart has been evaluated.
}

void reset_world_preparation(WorldInstance &node) {
    node.preparations.visual.republish();
    if(node.preparations.physical)node.preparations.physical->republish();
}

static pc_material::Proof world_pc_proof(const WorldInstance &node,
        const SampledWorld &sample,const WorldDrawParameters &state,const WorldModelUniform &program,
        WorldDrawPreparation &preparation) {
    // A held pose owns immutable opacity inputs, including the decoded view.
    const bool source=&sample.pose==&node.source.object && &state==&preparation.state && &program==&node.program_state();
    if (source && preparation.source_pc_proof) return *preparation.source_pc_proof;
    const auto &material=*node.material;
    const auto &raster=material.authored;
    pc_material::Inputs inputs{.dual_source=g_gpu.pc_dual_source};
    bool exact_texel_filter=false;
    bool only_zero_can_fail=false;
    pc_material::AlphaRange point_ink;
    if (raster.needs_opacity()) {
        auto vertices=pc_material::AlphaRange{node.mesh->alpha_min,node.mesh->alpha_max,true};
        if (state.floor_info[0]) vertices=pc_material::AlphaRange::constant(128);
        else if (program.info[1]) {
            if (program.info[0]==3 || program.info[0]==4)
                vertices=pc_material::model_alpha(program.coefficients[0][3],program.coefficients[0][3]);
            else vertices=pc_material::model_alpha(node.mesh->model_alpha_min,node.mesh->model_alpha_max,
                program.info[0]==9 || program.info[0]==10 ? program.color[3] : 1.f);
        }
        const auto &texture=node.resolved_texture();
        const auto tint=sample.pose.tint>>24;
        inputs.source_alpha=pc_material::shaded_alpha(raster,
            texture ? texture->alpha : pc_material::AlphaRange{},vertices,tint);
        // With unfiltered level-zero stock texels the sampled opacity is
        // exactly 0 or 128. A failed FB_ONLY/RGB_ONLY sample can disappear
        // when its source weight is zero. Check the nonzero texel against
        // the sampled pose's full vertex/tint range before dropping a gate.
        constexpr unsigned point_bounds=4u|32u|262144u; // clamp UV or texel address, preserve the fetched value
        if (raster.tests_opacity() && texture && texture->binary_level_zero && !material.replacement && !node.sampled_surface &&
            !(material.setup[raster_word::source_flags]&~point_bounds) && !material.setup[raster_word::mip_policy] && !(raster.flags&16384u) &&
            (raster.texture_opacity==pc_material::TextureOpacity::modulate ||
             raster.texture_opacity==pc_material::TextureOpacity::replace)) {
            const auto opaque=pc_material::shaded_alpha(raster,pc_material::AlphaRange::constant(128),vertices,tint);
            only_zero_can_fail=(raster.alpha_fail==1 || raster.alpha_fail==3) &&
                !pc_material::passes_alpha(raster.alpha,0,raster.reference) &&
                pc_material::coverage(raster.alpha,raster.reference,opaque)==1;
            if(node.source.native_image && !material.setup[raster_word::source_flags])point_ink=opaque;
        }
        // The source chart already includes every addressed bilinear neighbor.
        // Use that same opacity interval for blending and coverage: unrelated
        // overbright cells cannot make this cell inspect the destination.
        // A moved UV chart or a different image must use its whole-view bound.
        if (material.atlas_alpha.known && !sample.program && !state.floor_info[0] &&
            sample.pose.uv_transform==std::array{1.f,1.f,0.f,0.f} &&
            texture==material.texture && node.source.native_image==material.native_image &&
            !node.sampled_surface && !node.source.replacement) {
            inputs.source_alpha=pc_material::shaded_alpha(raster,material.atlas_alpha,vertices,tint);
            // Removing a now-uniform alpha gate must retain the original
            // discrete filter, including its rounding of color and opacity.
            exact_texel_filter=true;
        }
    }
    if (raster.needs_rgb()) {
        const bool bounded_fog=(state.floor_info[0] || sample.program || node.mesh->byte_fog) &&
            sample.pose.fog>=0.f && sample.pose.fog<=255.f;
        inputs.source_rgb=pc_material::shaded_rgb(raster,state.floor_info[0] ? 128u : 255u,
            sample.pose.tint,bounded_fog);
    }
    auto proof=pc_material::prove(raster,inputs);
    proof.exact_texel_filter=exact_texel_filter;
    proof.zero_only_failure=only_zero_can_fail;
    if (proof.coverage_outcome==-1 && point_ink.known) {
        const int transparent=pc_material::passes_alpha(raster.alpha,0,raster.reference);
        const int ink=pc_material::coverage(raster.alpha,raster.reference,point_ink);
        if (ink==transparent) proof.coverage_outcome=ink;
        else if (!transparent && ink==1) {
            proof.zero_only_failure=true;
            proof.unit_only_pass=point_ink==pc_material::AlphaRange::constant(128);
        }
    }
    if (source) preparation.source_pc_proof=proof;
    return proof;
}

const WorldMaterialPlan &world_pc_material(const WorldInstance &node,
        const SampledWorld &sample,const WorldDrawParameters &state,const WorldModelUniform &program,bool physical) {
    auto &owner=*node.material;
    auto &plans=owner.plans(physical);
    if (!owner.authored.pose_dependent()) return plans.variants[0];
    const auto proof=world_pc_proof(node,sample,state,program,node.preparation(physical));
    auto &current=plans.variants[plans.current];
    if (current.proof==proof) return current;
    const auto alternate=1u-plans.current;
    auto &other=plans.variants[alternate];
    if (other.proof!=proof) {
        const auto compiled=pc_material::compile_proven(owner.authored,proof);
        if (current.material==compiled) {
            current.proof=proof;
            return current;
        }
        if (other.material!=compiled) other=WorldMaterialPlan{compiled,{}};
        other.proof=proof;
    }
    plans.current=alternate;
    return other;
}

bool world_uses_pc_material(const pc_material::Material &material,const SceneDepth &depth,
        std::uint32_t mask) {
    // An empty pass layout cannot observe the incoming depth. It stays empty
    // even after a writer changed the target's raw depth comparison domain.
    return g_native_color_state && material.hardware() && (!material.pass_count || !material.uses_depth() ||
        (mask<=0xffffffu && depth.supports_native_compare(mask)));
}

bool world_coverage(WorldPaint &paint,qmap_alpha_support::RasterCoverage &regions,
        const WorldInstance &node,const pc_material::Material &material,
        const SampledWorld &draw,const WorldDrawParameters &state,unsigned vertices) noexcept {
    const auto &camera=draw.camera;
    constexpr auto &identity=world_chart_identity;
    constexpr scene_source::Basis billboard{identity[0],identity[1],identity[2]};
    paint.scissor=node.scissor;
    using Gate=pc_material::Gate;
    paint.paired_coverage=node.mesh->arity==3 && vertices>3 && material.pass_count==2 &&
        material.passes[0].gate==Gate::passed && material.passes[1].gate==Gate::failed &&
        !material.passes[0].alpha_only && !material.passes[1].alpha_only &&
        material.passes[0].dual_source==material.passes[1].dual_source;
    // Independent color masks with read-only depth preserve primitive order
    // on each component even when a gate consumes the complete mesh.
    const bool independent=material.pass_count==2 && !material.passes[0].depth_write &&
        !material.passes[1].depth_write && !(material.passes[0].color_mask&material.passes[1].color_mask);
    paint.count=material.pass_count==1 || paint.paired_coverage || independent ? vertices : node.mesh->arity;
    // The scissor trims raster work on the two native opacity outcomes. It
    // leaves their order, original mesh, sample interpolants and depth tests
    // intact. A sampled projection outside this affine billboard chart uses
    // its full asset bounds.
    const auto &sample=draw.pose;
    const auto &source=node.source.object;
    // The two triangles of a certified rectangle own disjoint samples. Each
    // gate can draw the complete mesh without interleaving per triangle.
    // Recheck the camera on every sampled pose, including a prepared mesh.
    if (paint.paired_coverage && node.mesh->rectangle_pair && !draw.program &&
        source.space!=scene_source::WorldSpace::particle && !state.parameters[2] &&
        !state.floor_info[0] && !state.floor_info[1] && field_rectangle_chart(state,camera))
        paint.paired_coverage=false;
    const auto &owner=*node.material;
    if(!owner.qmap_support || node.source.native_image!=owner.native_image || node.source.replacement ||
       material.intent!=pc_material::Intent::source_over || material.pass_count!=2 ||
       node.mesh->source!=owner.qmap_geometry || sample.uv_transform!=std::array{1.f,1.f,0.f,0.f} ||
       source.space!=scene_source::WorldSpace::billboard || sample.model!=identity ||
       sample.billboard!=billboard || draw.program || sample.floor_plane_count || state.parameters[2]!=0.f)return true;
    const auto &asset=*owner.qmap_support;
    if(!asset.count)return false;
    const auto crop=[&](const auto &bounds) {
        return qmap_alpha_support::project({bounds,asset.outer.original},state.billboard[3],camera,state.rect,
                                           state.parameters[1],state.xy_kind,paint.scissor);
    };
    paint.scissor=crop(asset.outer.support);
    if(asset.count==2) {
        regions=qmap_alpha_support::raster_coverage(crop(asset.regions[0]),crop(asset.regions[1]),paint.scissor);
        if(!regions.count)return false;
        if(regions.count==1)paint.scissor=regions.strips[0];
    }
    return paint.scissor[2] && paint.scissor[3];
}

bool record_model_coverage(At1VkEncoder encoder,SceneRenderPass &pass,const WorldAttachments &target,
        WorldPaint paint,const WorldUniform &state,const WorldModelUniform &model,
        const scene_source::WorldGeometry &mesh) {
    constexpr unsigned batch_limit=8;
    constexpr unsigned triangle=3;
    const auto vertices=paint.count;
    const auto &sc=paint.scissor;
    const scene_snapshot_batch::Rect full{sc[0],sc[1],sc[2],sc[3]};
    WorldSnapshotProjection projection(state,model);
    std::array<WorldSnapshotProjection::Primitive,batch_limit> primitives;
    unsigned first=0, size=0, ordered=0;
    const auto record=[&](unsigned begin,unsigned end,bool paired) {
        paint.paired_coverage=paired;
        paint.first=begin*triangle;paint.count=(end-begin)*triangle;
        return pass.record(encoder,target,paint);
    };
    const auto flush=[&] {
        // Two whole-gate draws beat alternating gates only when a span of
        // several triangles is independent. Coalesce uncertain spans into
        // the original paired range rather than introducing a new split.
        if (size<3)return true;
        if (ordered<first && !record(ordered,first,true))return false;
        ordered=first+size;
        return record(first,ordered,false);
    };
    for (unsigned at=0;at<vertices/triangle;++at) {
        auto primitive=projection.primitive(full,state,mesh,at);
        if (size && (size==batch_limit || !std::ranges::all_of(std::span(primitives).first(size),
                [&](const auto &prior) { return WorldSnapshotProjection::disjoint(prior,primitive,mesh); }))) {
            if (!flush())return false;
            size=0;
        }
        if (!size)first=at;
        primitives[size++]=std::move(primitive);
    }
    return flush() && (ordered==vertices/triangle || record(ordered,vertices/triangle,true));
}

bool can_use_stock_level_zero(const WorldMaterial &material) {
    const auto &words=material.setup;
    if (!(words[0]&2u)) return true; // untextured color never enters the sampler
    if (!material.native_image || material.replacement || words[raster_word::mip_policy] ||
        (words[raster_word::source_flags]&surface_sampling_charts)) return false;
    // Unmarked decoded views can use the stock address program. The
    // draw may still admit a full-image footprint after its opacity proof.
    const auto format=words[14];
    const bool direct=format==PSMCT32 || format==PSMCT24 || format==PSMCT16 || format==PSMCT16S;
    return !direct || words[raster_word::source_flags]!=1048576u || !(words[0]&16384u);
}

At1VkDescriptorSet covered_depth_input(At1VkTexture texture,At1VkDescriptorSet &input) {
    if (!input && texture) {
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entry.binding=6;entry.textureView=texture;
        input=make_group(LV.ctx.device,g_gpu.local_color_layout,{&entry,1});
    }
    return input;
}

// Both the attachment blend and the signed ordered blend can address this
// complete decoded view by repeating normalized ST/Q across the two axes.
static bool decoded_repeat_modulate_texture(const WorldMaterial &owner) {
    const auto &w=owner.setup;
    const unsigned flags=16u|8192u|16384u; // ST/Q, TCC, linear
    if (!owner.native_image || owner.native_image->levels!=1 || (w[0]&flags)!=(8192u|16384u) ||
        (w[7]&0x0f300000u) || (w[raster_word::source_flags]&~1048576u)) return false;
    return owner.native_image->width==(1u<<(w[15]&15u)) &&
           owner.native_image->height==(1u<<((w[15]>>8)&15u));
}

static WorldMaterial::Routes world_material_routes(const WorldMaterial &owner) {
    const auto &w=owner.setup;
    const auto &raster=owner.authored;
    WorldMaterial::Routes routes;
    routes.resolved=true;
    routes.stock_level_zero=can_use_stock_level_zero(owner);
    if (!routes.stock_level_zero) return routes;
    routes.repeat_texture=decoded_repeat_modulate_texture(owner);
    routes.repeat_modulate=!(w[0]&(4u|4096u)) && ((w[7]>>16)&3u)==0 && (!(w[0]&2u) || routes.repeat_texture);
    if (!routes.repeat_texture) return routes;
    const bool modulate=(raster.flags&(2u|4u))==2u;
    routes.repeat_over=modulate && raster.color_format==1 && !w[4] &&
        raster.blend_a==0 && raster.blend_b==1 && raster.blend_c==0 && raster.blend_d==1;
    routes.repeat_roster=routes.repeat_over && owner.look.mask==7;
    routes.covered_repeat=modulate && raster.alpha==pc_material::AlphaCompare::greater_equal && !raster.blend_c;
    return routes;
}

bool prepare_local_roster(WorldPaint &paint,const WorldInstance &node,
        SceneBindings &bindings,const WorldMaterialPlan &plan,PairedMaterial mode) {
    if (!paint.literal) {
        assert(paint.pose_page && paint.camera_page);
        // The instance roster supplies this draw's real pose and setup offsets.
        // Its material descriptor covers their full immutable setup page.
        auto &key=paint.indirect_key;
        key.setup_offset=0;key.setup_size=AT1_VK_WHOLE_SIZE;
        bool hit=false;
        paint.material=bindings.get(key,[&]{return create_scene_material_group(key);},hit);
        if(!paint.material)return false;
        paint.indirect=true;paint.native=true;paint.cull=false;
        paint.copy_color=paint.copy_depth=false;
    }
    paint.count=3u*node.mesh->rigid_triangles;
    const bool literal=bool(paint.literal);
    const bool signed_over=mode==PairedMaterial::signed_over;
    auto &pipeline=plan.paired_roster[signed_over][literal];
    if (!pipeline) {
        // Signed source-over composes the complete color in the shader and
        // keeps only the ordered depth contract of the replaced material.
        pc_material::Material copy;
        copy.depth=pc_material::DepthCompare::greater_equal;
        const pc_material::CoveragePass signed_pass{pc_material::Gate::all,7,true};
        pipeline=pc_pipeline_for(signed_over ? copy : plan.material,signed_over ? signed_pass : plan.material.passes[0],
            WorldPath::unlit_model,false,PipelineUse::Draw,true,false,true,false,true,false,mode,literal);
    }
    paint.pipelines[0]=pipeline;
    return paint.camera && paint.pipelines[0];
}

bool repeat_modulate_material(const WorldMaterial &owner,const pc_material::Material &material) {
    using namespace pc_material;
    return owner.routes.repeat_modulate && material.pass_count==1 && material.passes[0].gate==Gate::all &&
        !material.passes[0].alpha_only && material.uses_depth() && !material.exact_texel_filter &&
        (material.premultiply==Premultiply::none || material.premultiply==Premultiply::weight);
}

bool uses_repeat_modulate_program(const WorldMaterial &owner,const pc_material::Material &material,WorldPath path) {
    return g_gpu.world_indirect && g_gpu.pc_dual_source && path==WorldPath::unlit_model &&
        repeat_modulate_material(owner,material);
}

bool world_pc_pipelines(const WorldInstance &node,const WorldMaterialPlan &plan,
        WorldPath path,std::array<At1VkRenderPipeline,4> &out,bool paired_depth) {
    const auto &material=plan.material;
    auto &resident=paired_depth ? plan.paired_repeat : plan.pipelines[static_cast<unsigned>(path)];
    if (!resident[0] && material.pass_count) {
        std::array<At1VkRenderPipeline,4> pipelines{};
        const bool indirect=g_gpu.world_indirect && material.pass_count==1;
        const bool stock=node.material->routes.stock_level_zero;
        const bool repeat_modulate=uses_repeat_modulate_program(*node.material,material,path);
        for(unsigned i=0;i<material.pass_count;++i) {
            pipelines[i]=pc_pipeline_for(material,material.passes[i],path,bool(node.material->replacement),PipelineUse::Draw,
                indirect,false,stock,false,repeat_modulate,false,
                paired_depth ? PairedMaterial::ordinary : PairedMaterial::none);
            if(!pipelines[i])return false;
        }
        resident=pipelines;
    }
    out=resident;
    return true;
}

bool field_rectangle_chart(const WorldDrawParameters &state,const scene_source::Camera &camera) {
    // These bounds keep every shader product/sum and its 12.4 scaling finite.
    const auto bounded=[](const scene_source::Matrix &m) {
        for (const auto &col:m) for (float value:col)
            if (!(value>=-65536.f && value<=65536.f)) return false;
        return true;
    };
    const auto affine=[&](const scene_source::Matrix &m) {
        return bounded(m) && m[0][1]==0 && m[0][2]==0 && m[0][3]==0 &&
               m[1][0]==0 && m[1][2]==0 && m[1][3]==0 && m[2][3]==0 && m[3][3]==1;
    };
    if (!affine(state.model) || !affine(camera.projection)) return false;
    if ((unsigned(state.xy_kind[2])&1u)!=0) return affine(camera.view);
    // Billboard X and Y come from the independent authored axes. The view
    // transforms only the constant anchor in this shader path.
    return affine(state.billboard) && bounded(camera.view) && camera.view[0][3]==0 && camera.view[1][3]==0 &&
           camera.view[2][3]==0 && camera.view[3][3]==1;
}

std::optional<scene_snapshot_batch::Rect> projected_triangle_writes(const WorldInstance &node,
        const scene_source::Camera &camera,const WorldDrawParameters &state,
        const WorldModelUniform &model) {
    using Box=scene_snapshot_batch::Rect;
    using Topology=scene_source::WorldTopology;
    const auto &mesh=*node.mesh->source;
    if(node.source.object.space==scene_source::WorldSpace::particle || (node.mesh->count>24 && !model.info[1]) ||
       !WorldSnapshotProjection::supports(state) ||
       (mesh.topology!=Topology::triangles && mesh.topology!=Topology::strip && mesh.topology!=Topology::fan))return {};
    std::optional<WorldSnapshotProjection> projection;
    if (model.info[1]) {
        if (!WorldSnapshotProjection::supports(state,model))return {};
        projection.emplace(state,model);
    } else {
        if (node.source.object.space!=scene_source::WorldSpace::world || !node.mesh->unit_w ||
            !WorldSnapshotProjection::supports_field(state,camera))return {};
        projection.emplace(state,camera);
    }
    const auto &s=node.scissor;
    const Box scissor{s[0],s[1],s[2],s[3]};
    if (node.mesh->count>24)return projection->rigid_bounds(scissor,state,*node.mesh);
    Box area{};
    for(unsigned i=0;i<node.mesh->count/3;++i) {
        const auto part=projection->primitive<true>(scissor,state,mesh,i).footprint.bounds;
        if(part.area()) area=scene_snapshot_batch::unite(area,part);
    }
    return area;
}

// Some painted panels include transparent packing columns. Place the
// reflection at the last painted texel, not at the far side of the gap.
static void trim_panorama(WorldDrawParameters &state,const WorldInstance &node) {
    const auto &draw=node.source.object;
    if(!state.parameters[2] || draw.space!=scene_source::WorldSpace::world || draw.program || state.floor_info[0] ||
       state.model!=world_chart_identity || state.uv_transform!=scene_source::Vector{1,1,0,0} ||
       !node.material->native_image || node.material->replacement || !node.resident_material())return;
    resolve_world_texture(node);
    if(!node.material->texture)return;
    const auto &image=*node.material->native_image;
    const auto &g=*draw.geometry;
    const auto a=g.vertex(0),b=g.vertex(1),c=g.vertex(2),d=g.vertex(3);
    if(a.local[0]!=d.local[0] || b.local[0]!=c.local[0] || a.local[0]>=b.local[0] ||
       a.q!=1 || b.q!=1 || c.q!=1 || d.q!=1 || a.uv[0]!=d.uv[0] || b.uv[0]!=c.uv[0] ||
       a.uv[1]!=b.uv[1] || c.uv[1]!=d.uv[1] || !(a.uv[0]>=0 && a.uv[0]<c.uv[0] && c.uv[0]<=1 &&
       a.uv[1]>=0 && a.uv[1]<c.uv[1] && c.uv[1]<=1))return;
    const bool right=state.parameters[2]==float(scene_source::PanoramaEdge::right);
    const auto lo=a.uv[0]*image.width,hi=c.uv[0]*image.width;
    const auto left=unsigned(std::floor(lo)),end=unsigned(std::ceil(hi));
    const auto count=node.material->texture->atlas_opacity.transparent_margin(left,unsigned(a.uv[1]*image.height),
        end,unsigned(std::ceil(c.uv[1]*image.height)),right);
    if(!count)return;
    const auto extent=right ? end-count-.5f-lo : hi-(left+count+.5f);
    const auto scale=extent/(hi-lo);
    if(!(scale>0.f && scale<1.f))return;
    // Shorten the position and UV spans around the same fixed endpoint so
    // the painting keeps its original scale, including during camera pans.
    const auto &anchor=right ? a : c;
    state.model[0][0]=state.uv_transform[0]=scale;
    state.model[3][0]=anchor.local[0]*(1.f-scale);
    state.uv_transform[2]=anchor.uv[0]*(1.f-scale);
}

const WorldDrawParameters &sampled_world_uniform(std::optional<WorldDrawParameters> &evaluated,
        const WorldInstance &node,const SampledWorld &sample,const Gen &target,bool physical) {
    auto &preparation=node.preparation(physical);
    const auto &source=node.source.object;
    // Camera motion alone leaves the local pose untouched. Particles bake
    // the camera into their pose, and a panorama depends on the aperture.
    if(preparation.pending_source_pose) {
        auto state=world_uniform(node.source,SampledWorld{source,source,source.source.camera},
            target,*node.mesh,node.skin_prefix.get());
        trim_panorama(state,node);
        if(preparation.uniform && preparation.state!=state)preparation.uniform={};
        preparation.state=state;
        preparation.pending_source_pose=false;
        if(&sample.pose==&source && &sample.camera==&source.source.camera && &sample.author==&source)
            return preparation.state;
    }
    const std::array rect{float(target.logical_w),float(target.logical_h),float(target.h),target.x_scale};
    if(&sample.author==&source && source.space!=scene_source::WorldSpace::particle &&
       source.panorama_edge==scene_source::PanoramaEdge::none && preparation.state.rect==rect &&
       preparation.state.parameters[1]==float(target.w) && (&sample.pose==&source ||
           !std::memcmp(&sample.pose,static_cast<const scene_source::WorldPose *>(&source),sizeof(sample.pose))))
        return preparation.state;
    evaluated=world_uniform(node.source,sample,target,*node.mesh,node.skin_prefix.get());
    trim_panorama(*evaluated,node);
    return *evaluated==preparation.state ? preparation.state : *evaluated;
}

void resolve_world_texture(const WorldInstance &node) {
    auto &material=*node.material;
    if (!material.routes.resolved) material.routes=world_material_routes(material);
    if (const auto &image=material.replacement) {
        if (!image->texture)
            image->texture=native_texture_decoder.prepare_replacement(image->source.image,image->exact_alpha);
        return;
    }
    if(node.texture || !material.native_image)return;
    if (!material.texture) {
        // Material and reuse proofs consume immutable opacity, not a GPU
        // image. Only an admitted raster reader promotes the prepared view.
        material.texture=native_texture_decoder.prepare(*material.native_image);
        material.routes.whole_image=native_texture_decoder.mip_filtering() &&
            !material.atlas_taps && !material.qmap_chart &&
            whole_image_filter(material.setup.data(),*material.native_image) &&
            (!(material.setup[0]&texture_coverage::filter_padding) ||
             !texture_coverage::may_have_fringe(material.texture->alpha));
        // The single-pass repeat program uses a hardware linear sample.
        // A mixed silhouette needs the exact four taps. Keep the ordered
        // repeat programs, which already read them for the alpha test.
        if((material.setup[0]&texture_coverage::filter_padding) &&
           !material.texture->uniform_rgb_texel && texture_coverage::may_have_fringe(material.texture->alpha))
            material.routes.repeat_modulate=false;
        if (material.atlas_taps) {
            const auto [left,top,right,bottom]=*material.atlas_taps;
            material.atlas_alpha=material.texture->atlas_opacity.range(left,top,right,bottom);
        }
        if(material.qmap_chart) {
            if(const auto support=material.texture->atlas_opacity.support(*material.qmap_chart)) {
                const auto &geometry=*material.qmap_geometry;
                if(auto shape=qmap_alpha_support::local_coverage(geometry,qmap_alpha_support::source_uv(geometry),*support))
                    material.qmap_support=std::make_unique<const qmap_alpha_support::LocalCoverage>(*shape);
            }
        }
    }
}

const WorldParameters &world_source_parameters(const WorldInstance &node,WorldDrawPreparation &preparation,
        const scene_source::Matrix *chart,const WorldUniform *panel) {
    if(panel)chart=&panel->billboard;
    if(chart) {
        const auto edge=panel ? panel->parameters[2] : 0.f;
        if(!preparation.uniform || !preparation.uploaded_chart || preparation.uploaded_edge!=edge ||
           std::memcmp(&*preparation.uploaded_chart,chart,sizeof(*chart))) {
            WorldUniform packed=bind_world_geometry(preparation.state,node);
            packed.billboard=*chart;
            packed.parameters[2]=edge;
            if(!panel)packed.xy_kind[2]+=float(world_packed_chart_bit);
            preparation.uniform=upload_world_parameters(packed);
            preparation.uploaded_chart=*chart;
            preparation.uploaded_edge=edge;
        }
    } else if(!preparation.uniform || preparation.uploaded_chart) {
        preparation.uniform=upload_world_parameters(bind_world_geometry(preparation.state,node));
        preparation.uploaded_chart.reset();
    }
    return preparation.uniform;
}
} // namespace live
} // namespace ps2::renderer::gpu::hw
