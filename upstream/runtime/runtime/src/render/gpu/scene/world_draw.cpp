// Native world draw recording, batching and depth authority.
#include "world_material.hpp"
#include "../texture_coverage.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

bool record_world_instance(At1VkEncoder encoder,SceneRenderPass &world_pass,SceneBindings &transient_bindings,
        const WorldInstance &node,
        const SampledWorld &sample,Gen &target,At1VkTexture color,
        At1VkTexture depth_view,bool exact_attachment_compare,const WorldModelUniform &sampled_program,
        VisualWorldUploads &uploads,
        std::optional<scene_snapshot_batch::Rect> *content_bounds,bool room_visible,
        scene_snapshot_batch::Rect *suffix,bool physical,std::uint64_t field_samples_in_use,
        const WorldTargetInitialization *initialize,scene_snapshot_batch::Rect repair) {
    const auto &sample_camera=sample.camera;
    auto &preparation=node.preparation(physical);
    if (draw_trace::current) [[unlikely]] {
        ++draw_trace::current->source_objects;
        world_pass.begin_object();
    }
    std::optional<WorldDrawParameters> evaluated;
    auto &depth=*target.depth_owner;
    const auto id=sampled_program.info[0];
    const bool rigid_unlit=sampled_program.info[1] && (id==6 || id==7 || id==9 || id==10);
    const auto &source=node.source.object;
    const bool particle=source.space==scene_source::WorldSpace::particle;
    const WorldDrawParameters *resolved=nullptr;
    const auto parameters=[&]() -> const WorldDrawParameters & {
        if(!resolved)resolved=&sampled_world_uniform(evaluated,node,sample,target,physical);
        return *resolved;
    };
    using Box=scene_snapshot_batch::Rect;
    const auto &clip=node.scissor;
    const Box full{clip[0],clip[1],clip[2],clip[3]};
    std::optional<Box> rigid_footprint;
    const scene_source::Matrix *triangle_chart=nullptr;
    if (rigid_unlit && !particle) {
        // Test the current sample, never the previously uploaded pose. A
        // rejected mesh leaves the source dirty until a real reader arrives.
        // Floors and panoramas need the full parameter evaluation to know
        // whether they deform the mesh. Keep already-held poses by reference.
        const bool position_only=node.mesh->arity==3 && !node.skin_prefix &&
            !sample.pose.floor_plane_count && sample.author.panorama_edge==scene_source::PanoramaEdge::none &&
            (preparation.pending_source_pose || &sample.pose!=&source || &sample.author!=&source);
        WorldUniform position;
        if(position_only)internal::world_position_uniform(position,node.source,sample.pose,target);
        const WorldUniform &state=position_only ? position : static_cast<const WorldUniform &>(parameters());
        if (!state.parameters[2] && !state.floor_info[0] && (state.xy_kind[3]==0.f || state.xy_kind[3]==2.f)) {
            // Both raster routes apply HiP clipping before material or sampled
            // UV evaluation. Keep draw diagnostics available for rejected owners.
            const char *reason=nullptr;
            // A GPU may flush subnormal positions to zero. With an unbounded
            // matrix that can move a corner across the scissor, even when an
            // identity local pose permits the same chart on the vertex shader.
            const bool bounded_model=WorldSnapshotProjection::supports(state,sampled_program);
            if (node.mesh->arity==3 && !node.mesh->rigid_triangles && state.xy_kind[3]==0.f) {
                reason="degenerate_rigid_mesh";
            } else if (bounded_model && WorldSnapshotProjection::outside_bounded_model_clip(*node.mesh,state,sampled_program,clip)) {
                reason="outside_model_clip";
            } else if (node.mesh->arity==3 && state.xy_kind[3]==0.f) {
                triangle_chart=uploads.triangle_chart.sample(sampled_program.camera,state.model);
                if (bounded_model && triangle_chart && WorldSnapshotProjection::supports(state)) {
                    rigid_footprint=WorldSnapshotProjection(*triangle_chart).rigid_bounds(full,state,*node.mesh);
                    const auto &bounds=*rigid_footprint;
                    if (!bounds.area() || WorldSnapshotProjection::outside_clipped_scissor(
                            *triangle_chart,sampled_program.clip,full,state,*node.mesh)) reason="outside_triangle_scissor";
                }
            }
            if (reason) {
                if (world_pass.audits_draws()) {
                    resolve_world_texture(node);
                    const auto &plan=world_pc_material(node,sample,parameters(),sampled_program,physical);
                    world_pass.audit_object(node,depth,plan.material,nullptr,0,0,reason);
                }
                return true;
            }
        }
    }
    const auto &state=parameters();
    const bool held=&state==&preparation.state;
    const bool unlit_model=triangle_chart!=nullptr;
    resolve_world_texture(node);
    const auto depth_mask=node.material->setup[23];
    const bool prepared=held && !sample.program && !state.floor_info[0] &&
        preparation.prepared_native && preparation.prepared_native->ready &&
        world_uses_pc_material(preparation.prepared_native->material,depth,depth_mask);
    const auto *plan=prepared ? nullptr : &world_pc_material(node,sample,state,sampled_program,physical);
    // Raw-domain effects can still need original integer depth; a hardware
    // material with a zero-pass plan observes neither the target nor its depth.
    const bool native=prepared || world_uses_pc_material(plan->material,depth,depth_mask);
    // A material with no raster passes cannot disturb the retained background
    // or expand the rectangle composited to the drawable.
    if(!prepared && native && !plan->material.pass_count) {
        world_pass.audit_object(node,depth,plan->material,nullptr,0,0,"empty_output");
        return true;
    }
    // Only the route that admits real raster writes owns a footprint.
    // In particular, a clipped floor or empty prepared coverage must not
    // evict a reusable Field background before the next sampled output.
    std::optional<WorldUniform> packed_particle;
    const auto pose=[&]() -> const WorldUniform & {
        if (!particle) return state;
        if (!packed_particle) packed_particle=pack_world_particle_parameters(state);
        return *packed_particle;
    };
    // The rigid vertex path consumes this exact precomposed chart. Its
    // conservative box already covers depth export, suffix and color damage.
    // Avoid projecting the same mesh again for each of those consumers.
    std::optional<Box> write_footprint=native ? rigid_footprint : std::nullopt;
    const auto write_bounds=[&] {
        if (!write_footprint) {
            if (sampled_program.info[1]) {
                write_footprint=projected_triangle_writes(node,sample_camera,state,sampled_program).value_or(full);
            } else if (!state.floor_info[0] && !state.parameters[2] && state.xy_kind[3]<2.f && particle) {
                write_footprint=particle_sample_bounds(full,pose());
            } else if (!state.floor_info[0] && !state.parameters[2] && state.xy_kind[3]<2.f && node.mesh->unit_w) {
                write_footprint=world_sample_bounds(node,state,sample_camera);
            } else write_footprint=full;
        }
        return *write_footprint;
    };
    const auto own_raster=[&](const WorldPaint &paint) {
        if(!paint.writes || ((!content_bounds || !*content_bounds) && !suffix))return;
        const auto &s=paint.scissor;
        const Box scissor{s[0],s[1],s[2],s[3]};
        const bool content=content_bounds && *content_bounds;
        if(content && (paint.writes&scene_snapshot_batch::color)) {
            const auto footprint=particle || (native && rigid_footprint) ? std::optional{write_bounds()} :
                projected_triangle_writes(node,sample_camera,state,sampled_program);
            if(footprint)write_footprint=*footprint;
            if (!footprint)content_bounds->reset();
            else if (const auto bounds=scene_snapshot_batch::intersection(*footprint,scissor); bounds.area()) {
                auto &area=**content_bounds;
                area=scene_snapshot_batch::unite(area,bounds);
                const auto pixels=std::uint64_t(target.w)*target.h;
                if(area.area()>=pixels-pixels/4)content_bounds->reset();
            }
        }
        if(suffix) {
            const auto bounds=scene_snapshot_batch::intersection(write_bounds(),scissor);
            if(bounds.area())*suffix=scene_snapshot_batch::unite(*suffix,bounds);
        }
    };
#ifdef _WIN32
    const auto observe_player=[&](bool writes_rgb) {
        // The ordinary field player has entered RGB recording for this color.
        const auto &object=sample.author;
        if (writes_rgb && node.player_qa_source) {
            const auto &pos=sample.pose.anchor;
            at1_input_response::add(at1_input_response::world,{node.player_qa_source,object.instance,object.lifetime,
                std::bit_cast<std::uint32_t>(pos[0]),std::bit_cast<std::uint32_t>(pos[2]),target.id,object.frame});
        }
    };
#endif
    std::optional<WorldUniform> moving_panel;
    const WorldUniform *panel=nullptr;
    if(state.parameters[2]) {
        if(held) {
            auto &cache=preparation.panorama;
            if(!cache || cache->view!=sample_camera.view || cache->projection!=sample_camera.projection) {
                if(!cache)cache=std::make_unique<WorldPanoramaSample>();
                cache->panel=project_panorama(state,node.source.object,sample_camera,*node.mesh);
                cache->view=sample_camera.view;
                cache->projection=sample_camera.projection;
            }
            if(cache->panel)panel=&*cache->panel;
        } else {
            moving_panel=project_panorama(state,node.source.object,sample_camera,*node.mesh);
            if(moving_panel)panel=&*moving_panel;
        }
    }
    // The camera and object chart use the same binary32 admission for an
    // identity model. If the camera proof fails, the object proof would too.
    const bool shared_identity=uploads.precompose_camera &&
        (unsigned(state.xy_kind[2])&world_model_identity_bit);
    // Do not upload a per-object chart when the camera already holds the
    // entire identity-model projection. Smaller held objects also use the
    // shared camera axes without rewriting their local poses.
    const auto *field_chart=uploads.precompose_field && !shared_identity && !sample.program && !sampled_program.info[1] &&
        !particle && !state.parameters[2] && !state.floor_info[0] && !state.floor_info[1] &&
        state.xy_kind[3]<2.f && (node.mesh->count>=12 || (!held && node.mesh->count>=6)) ?
        uploads.field_chart.sample(state,sample_camera) : nullptr;
    // The model block already carries the camera. When the shader's full
    // camera × local product is bit-identical (including signed zero), keep
    // the local pose resident across camera changes. Visibility and prepared
    // rows still consume the sampled product, not the held pose.
    const auto *packed_chart=triangle_chart &&
        std::memcmp(triangle_chart,&sampled_program.camera,sizeof(*triangle_chart)) ? triangle_chart : field_chart;
    const auto instances=1u+unsigned(state.parameters[2]!=0.f && (!panel || panel->parameters[2]!=-3.f));
    if(prepared) {
        ++uploads.prepared_worlds;
        const auto recorded=record_prepared_world(encoder,world_pass,transient_bindings,node,preparation,*preparation.prepared_native,target,
            color,depth_view,sample_camera,instances,uploads.precompose_camera,room_visible,physical,
            packed_chart,panel,write_bounds,own_raster,initialize,repair);
#ifdef _WIN32
        if(recorded)observe_player(preparation.prepared_native->paint.writes&scene_snapshot_batch::color);
#endif
        return recorded;
    }
    auto look=node.material->look;
    const auto &pc_plan=*plan;
    const auto &pc=pc_plan.material;
    // UV evaluation can record compute and split a World pass. A fully
    // faded HiP part has no color or depth consumer for that sampled value.
    std::optional<WorldModelUniform> bound_program;
    const auto uv=sampled_program.reads_uv_buffer() ?
        sample_world_uv_value(encoder,sample.program->uv,uploads.time_ns,uploads.uv_samples,
            [&] {world_pass.interrupt_for_independent_input();}) : nullptr;
    if(uv) {
        auto &bound=bound_program.emplace(sampled_program);
        bound.info[2]=unsigned(uv->value.slice.offset/16);
        bound.info[3]=0x80000000u|bound.info[2];bound.eye[3]=0;
    }
    const auto &program=bound_program ? *bound_program : sampled_program;
    const auto path=particle ? (program.info[1] ? WorldPath::particle_model : WorldPath::particle) :
                   (program.info[1] ? WorldPath::model : WorldPath::field);
    // The depth owner certifies when D32 gives the same comparison as exact
    // integer Z. Source and sampled frames use that same material contract.
    if (!native && look.native_compose && look.ztest && exact_attachment_compare)
        look.hardware_z=true;
    const bool destination=!native && look.native_compose && !node.material->setup[raster_word::attachment];
    const bool exact=!native && scene_copy_exact_depth(look) && !look.hardware_z;
    look.live_exact_depth=exact && !look.zwrite && !look.two_pass;
    const auto *setup=node.material->setup.data();
    const auto &raster=node.material->authored;
    const bool feedback_triangle=destination && !state.parameters[2] && !state.floor_info[0] &&
        node.mesh->arity==3 && pc.effect==pc_material::Effect::extrapolated_blend &&
        !look.scene_rgba8 && raster.depth_test==2 && depth_mask==0xffffu &&
        (raster.depth_format==PSMZ16 || raster.depth_format==PSMZ16S) &&
        (setup[raster_word::source_flags]&~1048576u)==0 && color && depth_view;
    const bool feedback_material=feedback_triangle && look.sloped_depth && look.two_pass &&
        (raster.color_format==0 ? look.mask==15 : raster.color_format==1 && look.mask==7) &&
        (raster.flags&512u) && !(raster.flags&(32u|128u)) && !raster.scanline_mask &&
        raster.alpha==pc_material::AlphaCompare::greater_equal && raster.alpha_fail==1;
    // The gather vertex is specialized for HiP. Direct ordered composition
    // also accepts Field triangles through their own projection program.
    const bool map_feedback_material=feedback_material && path==WorldPath::model;
    const bool field_feedback_material=feedback_material && path==WorldPath::field &&
        state.xy_kind[3]<2.f && node.mesh->unit_w;
    // Both ordered paths require a certified pair: local read re-emits raw Z,
    // while Interlock publishes it to D32 only at the end of the combined run.
    // An independent fractional D32 import keeps its ordinary snapshot route.
    const bool ordered_depth=depth.exact_float_view && depth.z16_range;
    const bool field_color_feedback=feedback_triangle && path==WorldPath::field &&
        (g_gpu.field_ordered_read_only || (g_gpu.field_color_interlock && ordered_depth)) &&
        !look.two_pass && !look.zwrite && look.mask==7 &&
        raster.color_format==1 && !raster.partial_mask && !raster.scanline_mask &&
        (raster.flags&(512u|32u|128u))==(512u|32u) && raster.alpha==pc_material::AlphaCompare::always &&
        look.hardware_z && node.material->routes.stock_level_zero;
    const auto feedback_pipeline=field_feedback_material ? g_gpu.field_feedback_ordered :
        !map_feedback_material ? nullptr : unlit_model ? g_gpu.unlit_ordered_pipeline : g_gpu.map_ordered_pipeline;
    const bool interlock_color_only=field_color_feedback && !g_gpu.field_ordered_read_only;
    const bool ordered_feedback=((feedback_pipeline && ordered_depth) || interlock_color_only) &&
        target.supports_ordered_feedback(color,depth_view);
    const auto field_input=field_color_feedback && !interlock_color_only ? target.bind_field_color(color) : nullptr;
    const bool snapshot_color=destination && !ordered_feedback && !field_input;
    const bool snapshot_depth=exact && !ordered_feedback && !look.live_exact_depth;
    const auto &sc=node.scissor;
    scene_snapshot_batch::Rect bounds{sc[0],sc[1],sc[2],sc[3]};
    const bool clipped=state.floor_info[0]!=0;
    // Snapshot reads must cover the same shader positions as later repairs.
    // Reuse the conservative footprint, including matrix cancellation and
    // the fixed-point snap. Homogeneous and clipped draws keep the scissor.
    if ((snapshot_color || snapshot_depth) && !program.info[1])bounds=write_bounds();
    // Mixed native coverage is recorded directly, outside the single-pass
    // indirect culler. Reject the entire source draw only when its affine
    // projection cannot reach the scissor in either coverage pass.
    if (native && pc.pass_count>1 && path==WorldPath::field && !clipped &&
        node.mesh->unit_w && !state.parameters[2] && state.xy_kind[3]<2.f &&
        !world_sample_bounds<WorldBoundsUse::visibility_test>(node,state,sample_camera).area()) {
        world_pass.audit_object(node,depth,pc,nullptr,0,0,"outside_scissor");
        return true;
    }
    if (!bounds.area()) {
        world_pass.audit_object(node,depth,pc,nullptr,0,0,"empty_bounds");
        return true;
    }
    const NativeBufferSlice *floor_corners=nullptr;
    WorldFloorClip *floor=nullptr;
    NativeBufferSlice uniform{};
    const bool indirect=native && g_gpu.world_indirect && pc.pass_count==1;
    // Multi-pass recorders address original primitive ranges. The single-pass
    // rigid shader restores those ordinals from the packed mesh before shading.
    auto draw_count=indirect && unlit_model ? 3u*node.mesh->rigid_triangles : node.mesh->count;
    if (clipped) {
        floor=&world_floor_clip(*node.mesh,state);
        if(floor->count<3) {
            world_pass.audit_object(node,depth,pc,nullptr,0,0,"floor_clip");
            return true;
        }
        draw_count=(floor->count-2)*3;
        floor_corners=&floor->polygon.slice;
    }
    // Exact coverage is a CPU observation of the selected material and pose.
    // An empty support never admits images, uniforms, bindings or pipelines.
    WorldPaint paint;
    qmap_alpha_support::RasterCoverage regions;
    if(native && !world_coverage(paint,regions,node,pc,sample,state,draw_count)) {
        world_pass.audit_object(node,depth,pc,nullptr,0,0,"empty_bounds");
        return true;
    }
    admit_world_geometry(node,encoder);
    if(floor) {
        auto packed=bind_world_geometry(state,node);
        packed.floor_info[2]=static_cast<std::uint32_t>(floor_corners->offset/16);
        if(!floor->raster_uniform || floor->raster_state!=packed) {
            floor->raster_uniform=upload_world_parameters(packed);
            floor->raster_state=packed;
        }
        uniform=floor->raster_uniform.slice;
        if(!world_floor_indices) {
            // The common world vertex entry consumes only vertex_index here.
            constexpr std::array<std::uint32_t,(floor_polygon_capacity-2)*3> vertices{};
            world_floor_indices=resident_buffer(std::span<const std::uint32_t>(vertices),At1VkBufferUsage_Vertex,"world floor fan");
        }
    } else if(held) {
        // A moving HiP camera changes the packed chart of every rigid part.
        // Stream those slices in the encoder's shared page until a chart
        // repeats. A later draw may retain only its own immutable allocation.
        if(triangle_chart && packed_chart && preparation.uploaded_chart &&
           std::memcmp(&*preparation.uploaded_chart,triangle_chart,sizeof(*triangle_chart))) {
            preparation.uniform={};
            preparation.uploaded_chart=*triangle_chart;
        } else uniform=world_source_parameters(node,preparation,packed_chart,panel).slice;
    }
    auto program_uniform=world_source_program(node,program);
    const bool dirty_state=!uniform.buffer;
    const bool dirty_program=!program_uniform.buffer;
    const bool dynamic_parameters=dirty_state || dirty_program;
    if(dynamic_parameters) {
        if(dirty_state && packed_chart) {
            WorldUniform packed=bind_world_geometry(state,node);
            packed.billboard=*packed_chart;
            packed.xy_kind[2]+=float(world_packed_chart_bit);
            uniform=uploads.poses.append(packed);
        } else if(dirty_state)uniform=uploads.poses.append(bind_world_geometry(panel ? *panel : pose(),node));
        if(dirty_program)program_uniform=uploads.sampled_program(program);
        if(!uniform.buffer || !program_uniform.buffer) throw std::runtime_error("World instance has no pose or program uniform");
    }
    const auto *camera=world_camera_parameters(sample_camera,state,uploads.precompose_camera);
    if(!camera) throw std::runtime_error("Cannot acquire sampled World camera parameters");
    const auto camera_offset=static_cast<std::uint32_t>(camera->slice.offset);
    auto &material=*node.material;
    const bool resident=node.resident_material();
    const bool uniform_texel=resident &&
        material.texture && material.texture->uniform_rgb_texel && (material.setup[0]&2u) && material.routes.repeat_texture;
    // ABE and Z testing alone do not determine the texture footprint.
    // Only accept a conditional ATE when this pose and decoded publication
    // prove one outcome for every tap. Keep the original GS comparison.
    const bool coverage_fixed=!raster.tests_opacity() ||
        (pc_plan.proof && pc_plan.proof->coverage_outcome>=0 && !pc_plan.proof->exact_texel_filter);
    const bool filtered=native && resident && material.routes.whole_image && coverage_fixed &&
        !uniform_texel && !particle && !source.atlas_cell && node.mesh->arity==3 &&
        pc.pass_count==1 && pc.passes[0].gate==pc_material::Gate::all && !pc.exact_texel_filter;
    const bool material_af=filtered || setup[raster_word::source_flags]==1048576u;
    auto &setup_buffer=filtered ? material.mip_buffer : uniform_texel ? material.uniform_texel_buffer : material.buffer;
    auto &setup_words=filtered ? material.mip_words : uniform_texel ? material.uniform_texel_words : material.setup_words;
    if (!setup_buffer) {
        auto words=material.setup;
        // Keep the original ST/Q sampler for fully occupied or empty images.
        // Specialize the uploaded descriptor, preserving the source identity.
        if (!(words[0]&16u) && material.texture && !texture_coverage::may_have_fringe(material.texture->alpha))
            words[0]&=~texture_coverage::filter_padding;
        if (uniform_texel) {
            const auto alpha=material.texture->alpha;
            words[raster_word::uniform_mode]=alpha.known && alpha.minimum==alpha.maximum ? 3u : 1u;
            words[raster_word::uniform_texel]=*material.texture->uniform_rgb_texel;
        } else if (filtered) {
            words[raster_word::source_flags]=1048576u;
            words[0]&=~texture_coverage::filter_padding;
            if(raster.tests_opacity())words[0]|=1u<<18; // F_RESOLVED_COVERAGE
        }
        std::tie(setup_buffer,setup_words)=resident_world_material(words);
    }
    // Classification and output reuse may inspect an image without painting
    // it. Materialize texels after the exact material and geometry have
    // admitted a consumer, preserving the selected publication's lease.
    const auto &sampled_texture=node.resolved_texture();
    // This selected program consumes a constant RGBA value from its setup.
    // Other programs and RGB-only constants can still read texture alpha.
    const bool constant_image=uniform_texel && material.texture->alpha.known &&
        material.texture->alpha.minimum==material.texture->alpha.maximum && native &&
        uses_repeat_modulate_program(material,pc,unlit_model ? WorldPath::unlit_model : path);
    const auto sampled_image=sampled_texture && !constant_image ? native_texture_decoder.image(sampled_texture,encoder) : LV.dummy_tex;
    // The chosen fallback/ordered ABI either preserves R32 as an attachment
    // or reads it explicitly. Native D32 materials and the color-only field
    // route do not create this representation. Test route eligibility before
    // availability so a cold output keeps every optimized raw path.
    if(!native && initialize)(*initialize)(!field_input);
    if(!native && !field_input && !depth.integer) {
        if(!world_pass.close(world_split_depth))throw std::runtime_error("Cannot close World pass before raw allocation");
        depth.materialize_integer(encoder,target.w,target.h,depth_view);
    }
    const auto ordered_targets=ordered_feedback ? target.bind_ordered_feedback(color,depth_view) : nullptr;
    if(ordered_feedback && !ordered_targets)throw std::runtime_error("Cannot bind demanded ordered depth");
    SceneBindingKey key{setup_buffer.get(),
        node.mesh->storage.get(),uniform.buffer,sampled_image,
        native_texture_decoder.sampler((node.material->replacement || node.sampled_texture()) ? node.material->setup.data() : nullptr,
            material_af),
        node.sampled_surface ? node.sampled_surface.color : LV.dummy_tex,
        LV.dummy_tex,look.live_exact_depth ? depth.integer : LV.dummy_depth,true,program_uniform.buffer,
        uv ? uv->value.slice.buffer : LV.dummy_buf,
        // A clipped floor exits through its fan before the skin stage.
        floor_corners ? floor_corners->buffer : node.skin_prefix && node.skin_prefix->storage ?
            node.skin_prefix->storage.get() : LV.dummy_buf};
    if (!indirect) {
        key.setup_offset=std::uint64_t(setup_words)*sizeof(std::uint32_t);
        key.setup_size=sizeof(node.material->setup);
    }
    const auto &z=depth;
    WorldAttachments attachments{color,native || look.live_exact_depth ? nullptr : z.integer,depth_view};
    paint.vertices=clipped ? world_floor_indices.get() : node.mesh->indices.get();
    paint.material_offsets={static_cast<std::uint32_t>(uniform.offset),static_cast<std::uint32_t>(program_uniform.offset)};
    paint.camera=camera->group.get();
    paint.camera_offset=camera_offset;
    if(!native)paint.scissor=sc;
    paint.bounds=bounds;paint.native=native;
    paint.copy_color=snapshot_color; paint.copy_depth=snapshot_depth;
    if (world_pass.audits_draws()) paint.indirect_key=key;
    if (unlit_model && g_gpu.map_ordered_local && g_gpu.paired_roster_layout && !indirect) {
        paint.indirect_key=key;
        paint.pose_page=uniform.buffer;
        paint.camera_page=camera->slice.buffer;
        paint.setup_words=setup_words;
    }
    using MaterialLease=std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&at1VkDescriptorSetRelease)>;
    MaterialLease material_lease(nullptr,at1VkDescriptorSetRelease);
    const auto bind_material=[&](const SceneBindingKey &binding) {
        bool hit=false;
        const auto create=[&]{return create_scene_material_group(binding);};
        auto &bindings=dynamic_parameters ? uploads.materials : transient_bindings;
        const auto group=resident && !destination && !exact ?
            world_scene_bindings().get(binding,sampled_texture,create,hit) : bindings.get(binding,create,hit);
        world_pass.binding_audit.record(hit);
        if(!group)throw std::runtime_error("Cannot bind World material");
        // Later snapshot and gather lookups can evict this descriptor.
        at1VkDescriptorSetAddRef(group);
        return group;
    };
    const auto prepare_vertices=[&] {
        if (!g_gpu.paired_vertex_layout) return;
        paint.literal=uploads.prepare_vertices(node,*triangle_chart,program,setup_words,setup,uniform_texel,filtered);
        if (!paint.literal) return;
        uploads.bind_vertices(paint,key,state,*triangle_chart,program,resident ? &sampled_texture : nullptr);
    };
#ifdef _WIN32
    bool observe_rgb=false;
#endif
    if(native) {
        // Interlock adapters lack input attachments, but a normal Z16
        // draw can still write identical R32 and D32 in a single pass.
        // Never allocate or reconcile raw depth merely to enable this.
        const bool keep_pair=indirect && unlit_model && g_gpu.map_interlock_mrt && g_gpu.pc_dual_source &&
            z.exact_float_view && z.z16_range && !z.integer_pending() && !z.deferred_integer_clear &&
            world_pass.continues_map_depth(encoder,color,z.integer,depth_view);
        const bool paired_depth=indirect && unlit_model && (keep_pair || can_share_paired_roster(z)) &&
            depth_mask==0xffffu && !pc.passes[0].dual_source &&
            !pc.passes[0].alpha_only && pc.passes[0].color_mask==7u && pc.depth==pc_material::DepthCompare::greater_equal &&
            (pc.blended() ? pc.source==pc_material::Factor::one && pc.destination==pc_material::Factor::inverse_source_alpha &&
                pc.premultiply==pc_material::Premultiply::weight && pc.operation==pc_material::Operation::add
                : pc.premultiply==pc_material::Premultiply::none) &&
            repeat_modulate_material(*node.material,pc) && target.supports_ordered_feedback(color,depth_view);
        // The ordered model route consumes neither standalone gate pipeline.
        const bool defer_gates=unlit_model && paint.paired_coverage;
        // This shape cannot enter the floor, panorama, reflection or
        // discrete-primitive branches. Keep both ordinary triangles and
        // rectangles on the same transform/material code as the full path.
        const bool simple_field=indirect && path==WorldPath::field && !clipped &&
            !state.parameters[2] && state.xy_kind[3]<2.f && instances==1;
        // The panel owns already-projected corners and the negative selector
        // consumed by the generic vertex shader's panorama early return.
        // The alternative chart upload must not override that selector.
        const bool cold_depth_field=indirect && pc.uses_depth() && material.routes.stock_level_zero;
        const bool panorama_field=cold_depth_field && path==WorldPath::field && !clipped && panel &&
            panel->parameters[2]<0.f && !packed_chart;
        // The generic program returns the clipped floor fan before any
        // reflection work once its earlier panorama branch is ruled out.
        const bool floor_field=cold_depth_field && path==WorldPath::field && clipped && state.parameters[2]>=0.f;
        const auto vertex_path=unlit_model ? WorldPath::unlit_model : simple_field ? WorldPath::field_surface :
            panorama_field ? WorldPath::field_panorama : floor_field ? WorldPath::field_floor : path;
        const auto prepare_pipelines=[&] {
            if(!world_pc_pipelines(node,pc_plan,vertex_path,paint.pipelines,paired_depth))
                throw std::runtime_error("Cannot prepare World material pipelines");
        };
        if(!defer_gates)prepare_pipelines();
        using Factor=pc_material::Factor;
        paint.blend=pc.source==Factor::constant || pc.source==Factor::inverse_constant ||
            pc.destination==Factor::constant || pc.destination==Factor::inverse_constant;
        paint.blend_constant=double(pc.fixed)/128.0;
        for(unsigned i=0;i<pc.pass_count;++i) {
            if(pc.passes[i].color_mask)paint.writes|=scene_snapshot_batch::color;
#ifdef _WIN32
            observe_rgb |= node.player_qa_source && (pc.passes[i].color_mask&7u)!=0;
#endif
            if(pc.passes[i].depth_write)paint.writes|=scene_snapshot_batch::depth;
        }
        paint.indirect=indirect;
        if (paint.indirect) {
            paint.setup_words=setup_words;
            paint.pose_page=uniform.buffer;paint.camera_page=camera->slice.buffer;
            paint.indirect_key=key;paint.mesh_bounds=node.mesh->bounds;
            // The authored single quads have at most two triangles. Their
            // raster scissor already owns clipping; do not dispatch the
            // general World AABB shader just to prepare an instance range.
            const auto &object=node.source.object;
            const auto &mesh=*node.mesh->source;
            const auto &author=sample.author.source;
            const bool field_fan=object.space==scene_source::WorldSpace::world &&
                mesh.topology==scene_source::WorldTopology::fan && mesh.count==4 && !object.floor_plane_count;
            const bool qmap_quad=author.kind==scene_source::qmap_quad && node.mesh->arity==3 &&
                (object.space==scene_source::WorldSpace::billboard || field_fan);
            const bool actor_rect=author.kind==scene_source::actor_sprite &&
                object.space==scene_source::WorldSpace::billboard &&
                mesh.topology==scene_source::WorldTopology::rectangle && mesh.count==2;
            const bool raster_clips_quad=!node.source.room_visibility && draw_count==6 &&
                author.version==scene_source::qmap_version && (qmap_quad || actor_rect);
            // Rejecting a whole projected AABB is proven only for the
            // ordinary affine field chart. All other candidates remain
            // GPU-generated but conservatively visible.
            paint.cull=!raster_clips_quad && node.mesh->unit_w && !clipped && !state.parameters[2] &&
                state.xy_kind[3]<2.f && path==WorldPath::field;
        }
        // A paired roster reads the whole setup page. Build a single-draw
        // descriptor only if we actually record the ordinary material path.
        const auto bind_direct=[&] {
            if(!paint.material) {
                material_lease.reset(bind_material(key));
                paint.material=material_lease.get();
            }
        };
        if(held && !sample.program && !clipped) {
            bind_direct();
            if(!preparation.prepared_native)preparation.prepared_native=std::make_shared<WorldPreparedNative>();
            preparation.prepared_native->prepare(paint,pc,key,draw_count,vertex_path);
        }
        if (!clip_field_repair(paint,repair))return true;
        // The room hierarchy already tested this member at the sampled
        // camera. Its one or two surviving triangles can use the hardware
        // scissor without constructing a second GPU visibility roster.
        if (room_visible && draw_count<=6) paint.cull=false;
        if (paired_depth) {
            if(initialize)(*initialize)(true);
            if(!depth.integer) {
                if(!world_pass.close(world_split_depth))throw std::runtime_error("Cannot close World pass before paired depth");
                depth.ensure_integer(encoder,target.w,target.h,depth_view);
            }
            attachments.exact=z.integer;
            if (!keep_pair) {
                attachments.local_inputs=target.bind_ordered_feedback(color,depth_view);
                if(!attachments.local_inputs)throw std::runtime_error("Cannot bind paired depth");
                prepare_vertices();
            }
        }
        if (paired_depth && paint.literal) {
            auto &literal=pc_plan.paired_literal;
            if (!literal) literal=pc_pipeline_for(pc,pc.passes[0],WorldPath::unlit_model,false,PipelineUse::Draw,
                true,false,true,false,true,false,PairedMaterial::ordinary,true);
            paint.pipelines[0]=literal;
            if(!paint.pipelines[0] || !world_pass.record_map_ordered(encoder,depth_view,color,depth.integer,
                    attachments.local_inputs,paint))throw std::runtime_error("Cannot draw prepared World vertices");
            own_raster(paint);
            if(paint.writes&scene_snapshot_batch::depth) depth.native_write(true,depth_mask);
#ifdef _WIN32
            observe_player(observe_rgb);
#endif
            return true;
        }
        if ((path==WorldPath::field || path==WorldPath::model) && !clipped) {
            // Interlock publishes only the region reached by this mesh.
            if (paint.paired_coverage && rigid_footprint)paint.bounds=*rigid_footprint;
            const auto coverage_path=unlit_model ? WorldPath::unlit_model : path;
            if (const auto folded=record_ordered_coverage(coverage_path,encoder,world_pass,target,node,state,pc,paint,
                    color,depth_view,draw_count,instances,physical,write_bounds,bind_direct,uploads.materials,regions,prepare_vertices,
                    [&]() -> const WorldMaterialPlan & {return pc_plan;},initialize)) {
                if(*folded)own_raster(paint);
#ifdef _WIN32
                if (*folded)observe_player(observe_rgb);
#endif
                return *folded;
            }
        }
        if(defer_gates)prepare_pipelines();
        bind_direct();
        world_pass.audit_object(node,depth,pc,&paint,draw_count,instances,
            indirect ? "indirect" : "native_direct");
        if(initialize)(*initialize)(paired_depth);
        const auto &mesh=*node.mesh->source;
        if (path==WorldPath::model && paint.paired_coverage && draw_count>=9 && instances==1 &&
            (mesh.topology==scene_source::WorldTopology::triangles || mesh.topology==scene_source::WorldTopology::strip ||
             mesh.topology==scene_source::WorldTopology::fan) &&
            WorldSnapshotProjection::supports(state) && WorldSnapshotProjection::supports(state,program)) {
            if (!record_model_coverage(encoder,world_pass,attachments,paint,state,program,mesh))
                throw std::runtime_error("Cannot record model coverage");
        } else if (!world_pass.record_ranges(encoder,attachments,paint,draw_count,instances))
            throw std::runtime_error("Cannot record World attachment or indirect batch");
        own_raster(paint);
        if(paint.writes&scene_snapshot_batch::depth) {
            if (paired_depth) depth.native_write(true,depth_mask);
            else mark_world_depth(depth,node,paint,write_bounds);
        }
#ifdef _WIN32
        observe_player(observe_rgb);
#endif
        return true;
    }
    // A material can require raw depth yet have no surviving primitives.
    // Materialize the previous D32 writes at the first actual consumer,
    // not when selecting pipelines or clipping the source geometry.
    const auto acquire_raw_depth=[&] {
        // The live integer shader fetches only the current fragment's pixel.
        // A read-only pass cannot alter the exact plane outside that raster area.
        const auto region=look.live_exact_depth && depth.authority==DepthAuthority::raster ?
            bounds : scene_snapshot_batch::Rect{};
        if(depth.integer_pending_in(region) && (exact || look.zwrite || look.two_pass || ordered_targets)) {
            if(!world_pass.close(world_split_depth)) throw std::runtime_error("Cannot close World pass before native depth export");
            depth.ensure_integer(encoder,target.w,target.h,depth_view,region);
        }
    };
    if (ordered_targets || field_input) {
        // The visibility proof already projected rigid HiP bounds. Reuse it
        // for R32 publication; other paths use their conservative write chart.
        // The authored scissor and fragment derivatives stay unchanged.
        if(ordered_targets && !g_gpu.map_ordered_local && !interlock_color_only)
            paint.bounds=rigid_footprint ? *rigid_footprint : write_bounds();
        const auto bind_ordered=[&] {
            bool hit=false;
            paint.material=transient_bindings.get(key,[&]{return create_scene_material_group(key);},hit);
            world_pass.binding_audit.record(hit);
            if (!paint.material) throw std::runtime_error("Cannot bind World material");
        };
        paint.count=draw_count;
        if (field_input) {
            bind_ordered();
            paint.pipelines[0]=g_gpu.field_ordered_read_only;
            paint.writes=scene_snapshot_batch::color;
            world_pass.audit_object(node,depth,pc,&paint,paint.count,1,"ordered_field_color");
            if (!world_pass.record(encoder,{color,nullptr,depth_view,nullptr,nullptr,field_input},paint))
                throw std::runtime_error("Cannot record ordered field color");
            own_raster(paint);
            return true;
        }
        if(interlock_color_only) {
            bind_ordered();
            acquire_raw_depth();
            paint.pipelines[0]=g_gpu.field_color_interlock;
            paint.writes=scene_snapshot_batch::color;
            world_pass.audit_object(node,depth,pc,&paint,paint.count,1,"field_ordered_color_interlock");
            if(!world_pass.record_map_ordered(encoder,depth_view,color,depth.integer,ordered_targets,paint,false))
                throw std::runtime_error("Cannot record Interlock field color");
            own_raster(paint);
            return true;
        }
        const auto &routes=node.material->routes;
        const auto stock_pipeline=field_feedback_material ? g_gpu.field_feedback_stock :
            unlit_model ? g_gpu.unlit_ordered_stock : g_gpu.map_ordered_stock;
        const bool stock=stock_pipeline && routes.stock_level_zero;
        const bool repeat_over=g_gpu.unlit_ordered_repeat_over && stock && routes.repeat_over && unlit_model && !node.sampled_surface &&
            node.sampled_texture()==node.material->texture;
        acquire_raw_depth();
        const bool roster=g_gpu.map_ordered_local && repeat_over && routes.repeat_roster && can_share_paired_roster(depth);
        if (roster) {
            prepare_vertices();
            if (!prepare_local_roster(paint,node,uploads.materials,pc_plan,PairedMaterial::signed_over))
                throw std::runtime_error("Cannot bind paired World composition");
        } else {
            bind_ordered();
            paint.pipelines[0]=repeat_over ? g_gpu.unlit_ordered_repeat_over : stock ? stock_pipeline : feedback_pipeline;
        }
        paint.writes=scene_snapshot_batch::color | scene_snapshot_batch::depth;
        world_pass.audit_object(node,depth,pc,&paint,paint.count,1,
            field_feedback_material ? "field_ordered_feedback" : roster ? "map_ordered_paired" : repeat_over ?
                (g_gpu.map_ordered_local ? "map_ordered_local_repeat_over" : "map_ordered_interlock_repeat_over") : stock ?
                "map_ordered_local_stock" : g_gpu.map_ordered_local ? "map_ordered_local" : "map_ordered_interlock");
        if (!world_pass.record_map_ordered(encoder,depth_view,color,depth.integer,ordered_targets,paint)) throw std::runtime_error("Cannot record World ordered map attachment pass");
        own_raster(paint);
        depth.native_write(true,depth_mask);
        return true;
    }
    // A source rectangle has one depth/sample owner across both triangles.
    // General strips/fans retain original triangle order for composition.
    const bool split=snapshot_color || snapshot_depth || look.two_pass;
    const bool disjoint=split && path==WorldPath::field && !clipped && !state.floor_info[1] &&
        !state.parameters[2] && node.mesh->rectangle_pair && field_rectangle_chart(state,sample_camera);
    const auto step=split && !disjoint ? node.mesh->arity : draw_count;
    paint.count=step;
    // A destination effect can preserve its incoming Z on FB_ONLY failure
    // in the same pass when the shared float attachment is certified.
    auto mode=look;
    if (destination && exact && node.mesh->arity==3 &&
        z.exact_float_view && field_capture_material(look,setup)) {
        mode.fused_afail=true;
        mode.two_pass=false;
    }
    // The ordered and PC routes already use this sampler proof. Carry it
    // through composition only while the material still owns the sampled image.
    mode.stock_level_zero=node.material->routes.stock_level_zero && !node.sampled_surface &&
        node.sampled_texture()==node.material->texture;
    // These ordinary stock shapes need integer destination composition,
    // not the generic vertex program's other projection families. Keep the
    // same fragment program and snapshot/Z ordering. Panorama, clipped
    // floors and model-backed particles stay on the existing path.
    mode.stock_world_projection=mode.stock_level_zero &&
        pc.effect==pc_material::Effect::extrapolated_blend &&
        (path==WorldPath::field || path==WorldPath::particle) &&
        state.parameters[2]==0.f && !state.floor_info[0] && !state.floor_info[1];
    const auto [color_pass,depth_pass]=prepare_raster_pipelines(mode,path);
    if (!color_pass || (mode.two_pass && !depth_pass))
        throw std::runtime_error("Cannot resolve World raster pipeline");
    paint.pipelines[0]=color_pass;
    paint.pipelines[1]=depth_pass;
    // Include both passes even if coverage may discard their pixels.
    if (mode.mask) paint.writes|=scene_snapshot_batch::color;
    if (writes_depth(mode,false) || (mode.two_pass && writes_depth(mode,true)))
        paint.writes|=scene_snapshot_batch::depth;
#ifdef _WIN32
    observe_rgb=node.player_qa_source && (mode.mask&7u)!=0;
#endif
    MaterialLease gather_material(nullptr,at1VkDescriptorSetRelease);
    const auto bind_snapshots=[&] {
        if (material_lease) return;
        auto binding=key;
        if (snapshot_color || snapshot_depth) {
            auto &pool=replay_feedback(physical,target.w,target.h);
            if (snapshot_color) binding.destination=attachments.shadow=pool.image(encoder,pool.color,At1VkTextureFormat_RGBA8Unorm);
            if (snapshot_depth) binding.depth=attachments.depth_snapshot=pool.image(encoder,pool.depth,At1VkTextureFormat_R32Uint);
        }
        material_lease.reset(bind_material(binding));
        paint.material=material_lease.get();
        if (world_pass.audits_draws()) paint.indirect_key=binding;
        world_pass.audit_object(node,depth,pc,&paint,draw_count,instances,pc.hardware() ? "depth_domain" : "material_effect");
    };
    const auto &geometry=*node.mesh->source;
    const auto topology=geometry.topology;
    using Topology=scene_source::WorldTopology;
    std::optional<WorldSnapshotProjection> projected;
    if ((snapshot_color || snapshot_depth) && paint.count==3 && instances==1 &&
        (topology==Topology::triangles || topology==Topology::strip || topology==Topology::fan) &&
        WorldSnapshotProjection::supports(state)) {
        if (path==WorldPath::model && WorldSnapshotProjection::supports(state,program))
            projected.emplace(state,program);
        else if (path==WorldPath::field && node.mesh->unit_w && draw_count>3 &&
                 WorldSnapshotProjection::supports_field(state,sample_camera))
            projected.emplace(state,sample_camera);
    }
    if (projected) {
        // One immutable frontier suffices for adjacent pixel-disjoint
        // primitives. The expanded triangle list can then be issued as a
        // contiguous draw per pipeline, including split FB_ONLY passes.
        // Bound both admission work and copy area; never bridge overlaps
        // or increase logical copy traffic to save a render pass.
        std::array<WorldSnapshotProjection::Primitive,8> batch;
        unsigned count=0,start=0;
        scene_snapshot_batch::Rect combined{};
        std::uint64_t pixels=0;
        bool recorded=false;
        const auto flush=[&] {
            if (!count) return true;
            bind_snapshots();
            paint.first=start;paint.count=count*3;paint.bounds=combined;
            count=0;combined={};pixels=0;
            if(!recorded)acquire_raw_depth();
            recorded=true;
            return world_pass.record(encoder,attachments,paint);
        };
        const auto append=[&](unsigned at,WorldSnapshotProjection::Primitive primitive) {
            const auto box=primitive.footprint.bounds;
            if (!box.area()) return flush();
            if (count && (count==batch.size() ||
                scene_snapshot_batch::unite(combined,box).area()>pixels+box.area() ||
                !std::ranges::all_of(std::span(batch).first(count),[&](const auto &prior) {
                    return WorldSnapshotProjection::disjoint(prior,primitive,geometry);
                }))) {
                if (!flush()) return false;
            }
            if (!count) start=at;
            batch[count++]=std::move(primitive);
            combined=scene_snapshot_batch::unite(combined,box);
            pixels+=box.area();
            return true;
        };
        // The ordered fold uses the same integer blend and alpha/depth
        // outcomes as the interlock path. The model's byte color and fog
        // inputs must remain in range through the extra source modulation.
        const bool foldable=g_gpu.world_feedback_gather && map_feedback_material && !node.sampled_surface &&
            (setup[7]&0xf00fffffu)==0x00044215u && !setup[4] && (setup[0]&2048u) && !(setup[0]&4096u) &&
            (at1VkTextureGetUsage(color)&At1VkTextureUsage_StorageBinding) &&
            state.parameters[0]>=0.f && state.parameters[0]<=1.f &&
            std::ranges::all_of(state.tint,[](float tint){return tint>=0.f && tint<=1.f;});
        paint.instance=0;
        if (foldable) {
            MaterialLease fold_inputs(nullptr,at1VkDescriptorSetRelease);
            // An interleaved Screen wave can still have readers for the
            // beginning of the shared scratch allocation.
            const auto available=field_sample_bytes/8-field_samples_in_use;
            for (unsigned first=0;first<draw_count/3;) {
                std::array<WorldSnapshotProjection::Primitive,field_batch_max> shapes;
                const auto size=std::min<unsigned>(shapes.size(),draw_count/3-first);
                scene_snapshot_batch::Rect area{};
                std::uint64_t total=0;
                unsigned frontiers=0;
                for (unsigned i=0;i<size;++i) {
                    auto &shape=shapes[i]=projected->primitive(bounds,state,geometry,first+i);
                    const auto box=shape.footprint.bounds;
                    if (i && box.area() && !WorldSnapshotProjection::disjoint(shapes[i-1],shape,geometry)) ++frontiers;
                    total+=box.area();area=scene_snapshot_batch::unite(area,box);
                }
                // At high raster scales even a single projected bound can
                // exceed the scratch page. Partition destination pixels: each
                // tile still sees the complete authored triangle sequence.
                // Bound recorder work when an interleaved Screen wave owns
                // most of the page. The regular path visits each frontier.
                const auto tile_pixels=available/size;
                const auto tile_width=std::min<std::uint64_t>(area.w,tile_pixels);
                const auto tile_height=tile_width ? std::min<std::uint64_t>(area.h,tile_pixels/tile_width) : 0;
                const auto tile_count=total<=available ? 1u : !tile_height ? UINT64_MAX :
                    ((area.w+tile_width-1)/tile_width)*((area.h+tile_height-1)/tile_height);
                if (frontiers>=2 && tile_count<=2*frontiers && area.area()*size<=total*8) {
                    if (!flush() || !world_pass.close()) throw std::runtime_error("Cannot close World feedback frontier");
                    if (!recorded) acquire_raw_depth();
                    recorded=true;
                    if (!gather_material) {
                        auto binding=key;
                        // The gather only writes scratch. Read the same live
                        // integer plane as the subsequent ordered fold.
                        if(setup[0]&2u) binding.depth=depth.integer;
                        gather_material.reset(bind_material(binding));
                        auto gather=paint;gather.material=gather_material.get();
                        world_pass.audit_object(node,depth,pc,&gather,draw_count,instances,"map_gather_fold");
                    }
                    using Tile=scene_snapshot_batch::FieldTile<field_batch_max>;
                    const auto plan_tile=[&](scene_snapshot_batch::Rect bounds) {
                        Tile tile;
                        for (unsigned i=0;i<size;++i) {
                            auto footprint=shapes[i].footprint;
                            // Preserve exact joins across consecutive grid
                            // bands. Tightening a clipped hull first can make
                            // their widths differ and create extra passes.
                            footprint.hull=false;
                            tile.include(i,scene_snapshot_batch::horizontal_slice(footprint,bounds));
                        }
                        return tile;
                    };
                    const auto record_tile=[&](const Tile &planned) {
                        Tile plan;
                        for (unsigned i=0;i<size;++i) {
                            auto box=planned.shapes[i];
                            const auto &footprint=shapes[i].footprint;
                            // Preserve derivative-quad boundaries for general
                            // mip/AF materials, as for tile joining below.
                            if (node.material->routes.stock_level_zero && footprint.hull && !footprint.inside)
                                box=scene_snapshot_batch::intersection(box,
                                    scene_snapshot_batch::horizontal_slice(footprint,planned.covered));
                            plan.include(i,box);
                        }
                        if (!plan.samples) return;
                        const auto tile=plan.covered;
                        FieldMetadata metadata{};
                        metadata[0]=size;metadata[1]=first;metadata[2]=raster.color_format==PSMCT32;
                        std::uint64_t samples=0;
                        for (unsigned i=0;i<size;++i) {
                            const auto box=plan.shapes[i];
                            auto *row=metadata.data()+8+8*i;
                            row[0]=box.x;row[1]=box.y;row[2]=box.w;row[3]=box.h;
                            row[4]=static_cast<std::uint32_t>(field_samples_in_use+samples);
                            samples+=box.area();
                        }
                        metadata[4]=tile.x;metadata[5]=tile.y;metadata[6]=tile.w;metadata[7]=tile.h;
                        metadata[3]=world_pass.prepare_world_field_samples(encoder,field_samples_in_use,samples);
                        const auto binding=source_field_metadata_groups().bind(metadata);
                        MaterialLease metadata_lease(binding.group,at1VkDescriptorSetRelease);
                        if(!fold_inputs)fold_inputs.reset(create_field_inputs(color,depth.integer,LV.dummy_tex));
                        if(!binding || !fold_inputs)throw std::runtime_error("Cannot bind World feedback fold");
                        auto gather=paint;gather.material=gather_material.get();
                        gather.scissor={tile.x,tile.y,tile.w,tile.h};
                        record_world_feedback_gather(encoder,target.w,target.h,binding,gather,first*3,size*3,
                            node.material->routes.stock_level_zero);
                        std::array<At1VkRenderPassColorAttachment,2> colors{
                            AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
                        auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                        auto desc=attachments.pass(colors,z);
                        desc.renderArea[0]=tile.x;desc.renderArea[1]=tile.y;desc.renderArea[2]=tile.w;desc.renderArea[3]=tile.h;
                        record_field_resolve(encoder,desc,binding.group,binding.offset,fold_inputs.get(),false,
                            color,depth.integer,tile);
                        world_pass.pass_count+=2;world_pass.effect_draws+=2;++world_pass.draw_count;
                    };
                    if (total<=available) record_tile(plan_tile(area));
                    else {
                        const auto w=static_cast<unsigned>(tile_width),h=static_cast<unsigned>(tile_height);
                        // Keep the original fragment-quad boundaries for
                        // materials that may observe texture derivatives.
                        const bool join_tiles=node.material->routes.stock_level_zero;
                        Tile pending;
                        // The fixed grid guarantees capacity but assumes that
                        // each primitive owns the full tile. Join original
                        // disjoint tiles only where their actual scratch and
                        // fold pixels still fit without any padding.
                        for (unsigned y=0;y<area.h;y+=h) for (unsigned x=0;x<area.w;x+=w) {
                            const auto next=plan_tile({area.x+x,area.y+y,std::min(w,area.w-x),std::min(h,area.h-y)});
                            if (!next.samples) continue;
                            if (!join_tiles) record_tile(next);
                            else if (!pending.samples) pending=next;
                            else if (!pending.join(next,size,available)) {
                                record_tile(pending);
                                pending=next;
                            }
                        }
                        record_tile(pending);
                    }
                } else for (unsigned i=0;i<size;++i)
                    if (!append((first+i)*3,std::move(shapes[i]))) throw std::runtime_error("Cannot close World snapshot batch");
                first+=size;
            }
        } else for (unsigned at=0;at<draw_count;at+=3) {
            if (!append(at,projected->primitive(bounds,state,geometry,at/3)))
                throw std::runtime_error("Cannot close World snapshot batch");
        }
        if (!flush()) throw std::runtime_error("Cannot close World snapshot batch");
        if(!recorded)return true;
    } else {
        bind_snapshots();
        acquire_raw_depth();
        if (!world_pass.record_ranges(encoder,attachments,paint,draw_count,instances))
            throw std::runtime_error("Cannot record World attachment or indirect batch");
    }
    own_raster(paint);
    if(paint.writes&scene_snapshot_batch::depth)
        depth.native_write(look.sloped_depth,depth_mask);
#ifdef _WIN32
    observe_player(observe_rgb);
#endif
    return true;
}
} // namespace live
} // namespace ps2::renderer::gpu::hw
