// Device preparation and complete scene pipeline publication.
#include "source.hpp"

namespace ps2::renderer::gpu::hw {

void make_scene_canvas_pipeline(Context &ctx) {
    constexpr auto compute=At1VkShaderStage_Compute;
    g_gpu.scene_canvas_layout=make_layout(ctx,{{0,compute,At1VkDescriptor_StorageImage}});
    if (!g_gpu.scene_canvas_layout) return;

    descriptors::Shader module(at1VkLoadShaderProgram(ctx.device,At1VkShaderProgram_Canvas),at1VkShaderModuleRelease);
    if (!module) return;
    const auto make=[&](std::initializer_list<At1VkDescriptorSetLayout> groups,const char *entry) {
        descriptors::PipelineLayout layout(make_raster_layout(ctx,groups),at1VkPipelineLayoutRelease);
        return layout ? descriptors::compute(ctx.device,layout.get(),module.get(),sv(entry)) : nullptr;
    };
    const auto output=g_gpu.scene_canvas_layout;
    g_gpu.scene_canvas=make({ctx.layout,output},"pc_scene_canvas");
    if (!g_gpu.scene_canvas)return;

    // The target and captured ink each bind their own storage image at
    // binding zero. They share the layout, never the descriptor set.
    const auto replay=make_layout(ctx,{
        {7,compute,At1VkDescriptor_StorageImage},
        {8,compute,At1VkDescriptor_SampledImage},
        {10,compute,At1VkDescriptor_UniformBuffer},
    });
    if(!replay)return;
    const auto capture=make({ctx.layout,output,output},"pc_scene_canvas_capture");
    const auto playback=make({replay},"pc_scene_canvas_replay");
    if(capture && playback) {
        g_gpu.canvas_replay_layout=replay;
        g_gpu.canvas_capture=capture;
        g_gpu.canvas_replay=playback;
    } else {
        if(capture)at1VkComputePipelineRelease(capture);
        if(playback)at1VkComputePipelineRelease(playback);
        at1VkDescriptorSetLayoutRelease(replay);
    }
}

void prepare_scene_pipelines() {
    raster_programs.reserve(40);
    const auto collect_raster=[](Look look,bool depth,WorldPath path) {
        build_pipeline(look,depth,PipelineUse::Collect,path);
        look.stock_level_zero=true;
        build_pipeline(look,depth,PipelineUse::Collect,path);
        if (path==WorldPath::field) {
            look.stock_world_projection=true;
            build_pipeline(look,depth,PipelineUse::Collect,WorldPath::field);
            build_pipeline(look,depth,PipelineUse::Collect,WorldPath::particle);
        }
        if (path!=WorldPath::none) return;
        look.stock_level_zero=false;
        for(auto sampling:{SurfaceSampling::level_zero,SurfaceSampling::fixed_point}) {
            look.surface_sampling=sampling;
            build_pipeline(look,depth,PipelineUse::Collect);
        }
    };
    for(const auto path:{WorldPath::none,WorldPath::field})
    for(const bool sloped:{false,true})for(const bool hardware:{false,true})
    for(const bool exact:{false,true})for(const bool write:{false,true})
    for(const bool depth:{false,true})
    for(const unsigned mask:{0u,7u,15u}) {
        // World always produces projected fragment depth. Read-only exact
        // tests sample R32 directly while a single color target is attached.
        if(path!=WorldPath::none && (!sloped || (exact && (write || depth))))continue;
        if(exact && hardware)continue;
        Look look;look.ok=true;look.native_compose=true;
        look.sloped_depth=sloped;look.hardware_z=hardware;
        look.live_exact_depth=exact;look.zwrite=write;look.mask=mask;
        collect_raster(look,depth,path);
    }
    // A selected effect program changes the vertex input signature. Register
    // these signatures before raster compilation, not at the first visual
    // sample. Only direct color-only Screen draws can select them.
    if(g_native_color_state) for(unsigned mode:{1u,2u,3u,4u})
    for(bool sloped:{false,true}) {
        if(mode==4 && (sloped || !g_gpu.effect_projection_module))continue;
        Look effect;effect.ok=true;effect.native_compose=true;
        effect.sloped_depth=sloped;
        effect.translated_effect=mode==1;
        effect.morphed_effect=mode==2;
        effect.perspective_effect=mode==3;
        effect.camera_effect=mode==4;
        collect_raster(effect,false,WorldPath::none);
    }
    if (g_native_color_state) for (const bool write:{false,true}) {
        Look solid;
        solid.solid_screen=true;
        solid.zwrite=write;
        build_pipeline(solid,false,PipelineUse::Collect);
    }
    if (g_native_color_state) {
        Look band;
        band.native_compose=band.captured_band=true;
        build_pipeline(band,false,PipelineUse::Collect);
        Look depth_sprite;
        depth_sprite.zwrite=depth_sprite.ct24_depth_sprite=depth_sprite.direct_color=true;
        build_pipeline(depth_sprite,false,PipelineUse::Collect);
        Look sprite;
        Look rgb;rgb.surface_rgb=true;rgb.mask=7;
        build_pipeline(rgb,false,PipelineUse::Collect);
        sprite.ct24_sprite=true;
        build_pipeline(sprite,false,PipelineUse::Collect);
        auto pair=sprite;pair.ct24_pair=true;
        build_pipeline(pair,false,PipelineUse::Collect);
        if (g_gpu.local_color_pl) {
            build_pipeline(sprite,false,PipelineUse::Collect,WorldPath::none,true);
            build_pipeline(depth_sprite,false,PipelineUse::Collect,WorldPath::none,true);
            depth_sprite.surface_sampling=SurfaceSampling::fixed_point;
            build_pipeline(depth_sprite,false,PipelineUse::Collect,WorldPath::none,true);
            build_pipeline(band,false,PipelineUse::Collect,WorldPath::none,true);
            Look screen;screen.native_compose=true;
            build_pipeline(screen,false,PipelineUse::Collect,WorldPath::none,true);
            screen.stock_level_zero=true;
            build_pipeline(screen,false,PipelineUse::Collect,WorldPath::none,true);
        }
        sprite.zwrite=true;
        build_pipeline(sprite,false,PipelineUse::Collect);
    }
    build_pipeline(fork_alpha_look(),false,PipelineUse::Collect);
}

void prepare_native_scene_pipelines() {
    if(!g_native_color_state)return;
    // Particle models use the generic World stages with the PC fragment layout.
    for(const auto path:{WorldPath::field,WorldPath::model,WorldPath::particle,WorldPath::particle_model,
                         WorldPath::unlit_model,WorldPath::field_surface,WorldPath::field_panorama,WorldPath::field_floor})
    for(const bool indirect:{false,true}) {
        if(indirect && !g_gpu.world_indirect)continue;
        const bool cold_depth_field=path==WorldPath::field_panorama || path==WorldPath::field_floor;
        if(!indirect && (path==WorldPath::field_surface || cold_depth_field))continue;
        for(const bool stock:{false,true}) {
            if(cold_depth_field && !stock)continue;
            pc_material::Material material;
            pc_material::CoveragePass pass;pass.color_mask=15;
            // A depth-independent pass needs neither a depth test nor an export.
            // Depth-dependent passes share the ordinary exact fragment-depth path.
            if(!cold_depth_field)pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,indirect,false,stock);
            pass.depth_write=true;
            pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,indirect,false,stock);
            if (path==WorldPath::unlit_model && indirect && stock && g_gpu.pc_dual_source) {
                pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,true);
                if (g_gpu.paired_roster_layout || g_gpu.map_interlock_mrt)
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,
                        true,false,PairedMaterial::ordinary);
                if (g_gpu.paired_roster_layout) {
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,
                        true,false,PairedMaterial::coverage);
                }
                if (g_gpu.paired_vertex_layout) {
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,
                        true,false,PairedMaterial::ordinary,true);
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,true,false,true,false,
                        true,false,PairedMaterial::coverage,true);
                }
            }
            if ((path==WorldPath::field || path==WorldPath::model || path==WorldPath::unlit_model) && !indirect && g_gpu.covered_field_module) {
                pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,false,true,stock);
                if (stock && (path==WorldPath::unlit_model || path==WorldPath::field))
                    pc_pipeline_for(material,pass,path,false,PipelineUse::Collect,false,true,true,false,false,true);
            }
        }
    }
}

bool init_scene(Context &ctx) {
    using namespace live;
    auto limits=AT1_VK_LIMITS_INIT;
    if (at1VkDeviceGetLimits(ctx.device,&limits)!=At1VkStatus_Success ||
        !limits.minUniformBufferOffsetAlignment)
        return false;
    g_gpu.raster_view_alignment=std::max(4u,limits.minUniformBufferOffsetAlignment);
    LV.last_shadow=nullptr;
    LV.shadows.clear();
    release_idle_source_snapshots();
    LV.replay_scratch={}; LV.source_replay.reset();
    LV.world_sample_pose_pages={};LV.world_indirect_input_pages={};LV.world_vertex_pages={};LV.effect_camera_pages={};
    LV.world_images.clear();LV.world_image_cursor={};
    LV.ctx = ctx;
    g_gpu.ctx = &LV.ctx;
    g_native_color_state=at1VkDeviceHasFeature(ctx.device,At1VkFeatureName_DynamicColorState);
    g_gpu.pc_dual_source=g_native_color_state && at1VkDeviceHasFeature(ctx.device,At1VkFeatureName_DualSourceBlending);
    // The indirect layout adds candidates, poses and cameras to the four
    // vertex storage buffers used by direct World draws. Keep the direct
    // route when those optional descriptors or their dynamic offset do not fit.
    g_gpu.world_indirect=limits.maxStorageBuffersPerShaderStage>=7 &&
        limits.maxDynamicStorageBuffersPerPipelineLayout>=1 &&
        at1VkDeviceHasFeature(ctx.device,At1VkFeatureName_IndirectFirstInstance);
    g_gpu.world_indirect_count=g_gpu.world_indirect &&
        at1VkDeviceHasFeature(ctx.device,At1VkFeatureName_MultiDrawIndirectCount);
    // Integer materials retain their own attachment layout; native materials use D32.
    if (!build_layouts(ctx)) return false;
    if (!native_depth_sync.initialize(ctx.device)) return false;
    if (!native_texture_decoder.init(ctx.device,ctx.discrete_adapter)) return false;
    LV.dummy_buf = make_buffer(ctx, 256, At1VkBufferUsage_Storage);
    At1VkTextureDescriptor td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size = {1, 1, 1};
    td.mipLevelCount = 1;
    td.format = At1VkTextureFormat_RGBA8Unorm;
    td.usage = At1VkTextureUsage_TextureBinding | At1VkTextureUsage_StorageBinding;
    LV.dummy_tex = at1VkDeviceCreateTexture(ctx.device, &td);
    td.format = At1VkTextureFormat_R32Uint;
    td.usage = At1VkTextureUsage_TextureBinding;
    LV.dummy_depth = at1VkDeviceCreateTexture(ctx.device, &td);
    return LV.dummy_buf && LV.dummy_tex && LV.dummy_depth;
}

bool internal::prepare_scene_utilities(Context &ctx) {
    if (g_gpu.world_indirect) {
        g_gpu.world_indirect_compute=descriptors::compute(ctx.device,g_gpu.world_indirect_compute_pl,
            g_gpu.raster_utility_module,sv("generate_world_indirect"),sv("native world GPU visibility"));
        g_gpu.world_indirect_commands=make_buffer(ctx,world_indirect_storage_bytes,
            At1VkBufferUsage_Storage|At1VkBufferUsage_Indirect|At1VkBufferUsage_Vertex|
            At1VkBufferUsage_CopySrc);
        if (!g_gpu.world_indirect_compute || !g_gpu.world_indirect_commands) return false;
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entry.binding=12;entry.buffer=g_gpu.world_indirect_commands;entry.size=world_indirect_storage_bytes;
        g_gpu.world_indirect_output_group=make_group(ctx.device,g_gpu.world_indirect_output,{&entry,1});
        if (!g_gpu.world_indirect_output_group) return false;
    }
    g_gpu.world_uv_pipeline=descriptors::compute(ctx.device,g_gpu.world_uv_pl,
        g_gpu.raster_utility_module,sv("resolve_world_uv"),sv("native source UV value"));
    if(!g_gpu.world_uv_pipeline)throw std::runtime_error("Cannot create native UV value pipeline");
    make_scene_canvas_pipeline(ctx);
    if (!g_gpu.scene_canvas_layout || !g_gpu.scene_canvas) return false;
    live::surface_resampler.prepare(ctx.device);
    return true;
}

void prepare_map_inputs(Context &ctx,FixedRasterInputs &inputs) {
    // Field interlock and World attachment reads are independent. Prefer the
    // live color/raw attachments whenever that backend is available; loading
    // the Field program must not hide the local and paired World pipelines.
    const bool local=g_gpu.covered_field_pl && g_gpu.map_local_module;
    if (!local && !inputs.ordered) return;
    const auto type=local ? At1VkDescriptor_InputAttachment : At1VkDescriptor_StorageImage;
    const At1VkDescriptorSetLayoutEntry color{0,At1VkShaderStage_Fragment,type};
    const At1VkDescriptorSetLayoutEntry depth{1,At1VkShaderStage_Fragment,type};
    const At1VkDescriptorSetLayoutEntry raster{2,At1VkShaderStage_Fragment,At1VkDescriptor_SampledImage};
    // Ordered and roster pipelines bind the very same live color/raw descriptor.
    // Transfer this handle from roster initialization when local reads are active.
    const auto target=local && g_gpu.paired_roster_inputs ?
        std::exchange(g_gpu.paired_roster_inputs,nullptr) :
        local ? make_layout(ctx,{color,depth}) : make_layout(ctx,{color,depth,raster});
    if (!target) return;

    inputs.map_layout=make_raster_layout(ctx,{g_gpu.world_layout,g_gpu.world_camera_layout,target});
    inputs.map_shader=local ? g_gpu.map_local_module : inputs.ordered;
    if (!inputs.map_layout || !inputs.map_shader) {
        at1VkDescriptorSetLayoutRelease(target);
        return;
    }
    g_gpu.map_ordered_target_layout=target;
    g_gpu.map_ordered_local=local;
    // The ordinary repeat shader writes two attachments without reading
    // either one. Only the RGB attachment may have blending enabled.
    g_gpu.map_interlock_mrt=!local && at1VkDeviceHasFeature(ctx.device,At1VkFeatureName_IndependentBlend);
    if (g_gpu.covered_field_pl)
        inputs.signed_color=at1VkLoadShaderProgram(ctx.device,At1VkShaderProgram_FieldSignedColor);
}

void prepare_sprite_inputs(Context &ctx,FixedRasterInputs &inputs) {
    if (!g_native_color_state || !inputs.ordered) return;
    // CT24 Screen spans only need their live color; they neither sample nor
    // publish integer depth and do not inherit the World target layout.
    const auto target=make_layout(ctx,{{6,At1VkShaderStage_Fragment,At1VkDescriptor_StorageImage}});
    if (!target) return;
    inputs.sprite_layout=make_raster_layout(ctx,{g_gpu.render_layout,target});
    if (!inputs.sprite_layout) {
        at1VkDescriptorSetLayoutRelease(target);
        return;
    }
    g_gpu.sprite_ordered_layout=target;
}

void sprite_materials(const FixedRasterInputs &inputs, PipelineUse use) {
    if (!inputs.sprite_layout) return;
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module=inputs.ordered;fragment.entryPoint=sv("fs_ct24_ordered");
    auto desc=raster_descriptor(inputs.sprite_layout,"vs_ct24_sprite",{&screen_stream,1},fragment,nullptr);
    desc.label=sv("native CT24 ordered sprite span");
    g_gpu.sprite_ordered_pipeline=raster_material(desc,{},use);
}

void map_materials(const FixedRasterInputs &inputs, PipelineUse use) {
    if (!g_gpu.map_ordered_target_layout) return;
    const bool local=g_gpu.map_ordered_local;
    const auto label=sv("native World ordered feedback");
    const auto entry=sv(local ? "fs_map_local" : "fs_map_ordered");
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module=inputs.map_shader;
    fragment.entryPoint=entry;
    std::array colors{AT1_VK_COLOR_TARGET_STATE_INIT,AT1_VK_COLOR_TARGET_STATE_INIT};
    if (local) {
        colors[0].format=At1VkTextureFormat_RGBA8Unorm;
        colors[0].writeMask=15;
        colors[1].format=At1VkTextureFormat_R32Uint;
        colors[1].writeMask=1;
        fragment.targetCount=colors.size();fragment.targets=colors.data();
    }
    auto z=AT1_VK_DEPTH_STENCIL_STATE_INIT;
    z.format=At1VkTextureFormat_Depth32Float;
    z.depthWriteEnabled=local ? AT1_VK_TRUE : AT1_VK_FALSE;
    z.depthCompare=local ? At1VkCompareFunction_Always : At1VkCompareFunction_GreaterEqual;
    auto desc=raster_descriptor(inputs.map_layout,"vs_world",{&world_stream,1},fragment,&z);
    desc.label=label;
    RasterParameters parameters{};parameters[3]=5;
    for (const auto path:{WorldPath::model,WorldPath::unlit_model,WorldPath::field}) {
        // All three routes use the same byte blend and Z16 comparison. Keep
        // each geometry owner's projection, interpolants and source program.
        const bool unlit=path==WorldPath::unlit_model,field=path==WorldPath::field;
        parameters[15]=unsigned(field ? WorldPath::field : WorldPath::model);
        desc.vertex.entryPoint=sv(local ?
            (field ? "vs_world_field" : unlit ? "vs_world_unlit_model" : "vs_world_map_model") :
            (field ? "vs_world_field_interlock" : unlit ? "vs_world_unlit_interlock" : "vs_world_map_interlock"));
        fragment.entryPoint=entry;
        auto &pipeline=field ? g_gpu.field_feedback_ordered : unlit ? g_gpu.unlit_ordered_pipeline : g_gpu.map_ordered_pipeline;
        pipeline=raster_material(desc,parameters,use);
        fragment.entryPoint=sv(local ? "fs_map_local_stock" : "fs_map_ordered_stock");
        auto &stock=field ? g_gpu.field_feedback_stock : unlit ? g_gpu.unlit_ordered_stock : g_gpu.map_ordered_stock;
        stock=raster_material(desc,parameters,use);
        if (unlit) {
            fragment.entryPoint=sv(local ? "fs_map_local_repeat_over" : "fs_map_ordered_repeat_over");
            g_gpu.unlit_ordered_repeat_over=raster_material(desc,parameters,use);
        }
        if(!local && field) {
            fragment.entryPoint=sv("fs_map_ordered_read_only");
            g_gpu.field_color_interlock=raster_material(desc,parameters,use);
        }
    }
    if (!local) {
        // Keep the ordinary source-over attachment blend, including its
        // UNORM rounding. The shader serializes only the live Z16 tests.
        auto blend=AT1_VK_BLEND_STATE_INIT;
        blend.color.srcFactor=At1VkBlendFactor_One;
        blend.color.dstFactor=At1VkBlendFactor_OneMinusSrcAlpha;
        auto rgb=AT1_VK_COLOR_TARGET_STATE_INIT;
        rgb.format=At1VkTextureFormat_RGBA8Unorm;rgb.writeMask=7;rgb.blend=&blend;
        auto coverage=fragment;
        coverage.entryPoint=sv("fs_map_coverage");
        coverage.targetCount=1;coverage.targets=&rgb;
        auto pipeline=raster_descriptor(inputs.map_layout,"vs_world_unlit_interlock",{&world_stream,1},coverage,&z);
        pipeline.label=sv("native World ordered coverage");
        RasterParameters pc{};
        pc[10]=2;pc[11]=unsigned(pc_material::Gate::passed); // exact alpha-tested filtering
        pc[13]=unsigned(pc_material::Premultiply::weight);pc[14]=1;
        pc[15]=unsigned(WorldPath::model);
        g_gpu.unlit_coverage_interlock=raster_material(pipeline,pc,use);
        coverage.entryPoint=sv("fs_map_coverage_repeat");
        g_gpu.unlit_coverage_repeat=raster_material(pipeline,pc,use);
    }
    if (inputs.signed_color) {
        // The color input belongs to set 2; Field keeps its resident camera in set 1.
        colors[0].format=At1VkTextureFormat_RGBA8Unorm;colors[0].writeMask=7;
        fragment.targetCount=1;fragment.targets=colors.data();
        fragment.module=inputs.signed_color;fragment.entryPoint=sv("fs_field_signed_color");
        z.depthWriteEnabled=AT1_VK_FALSE;z.depthCompare=At1VkCompareFunction_GreaterEqual;
        parameters[9]=1;
        parameters[15]=unsigned(WorldPath::field);
        desc.layout=g_gpu.covered_field_pl;desc.vertex.entryPoint=sv("vs_world");
        g_gpu.field_ordered_read_only=raster_material(desc,parameters,use);
    }
}
} // namespace ps2::renderer::gpu::hw
