from pathlib import Path
from textwrap import dedent, indent
import sys


root = Path(sys.argv[1])


def patch(path, old, new):
    file = root / path
    data = file.read_text(encoding="utf-8")
    if data.count(old) != 1:
        raise ValueError(f"{path}: expected one anchor {old!r}, got {data.count(old)}")
    file.write_text(data.replace(old, new), encoding="utf-8", newline="\n")


wgsl = "upstream/runtime/runtime/src/render/gpu/hwdraw.wgsl"
source = (root / wgsl).read_text(encoding="utf-8")
section_begin = source.index("    if (BMODE >= 5u) {\n        let dst=vec3i(previous.rgb);")
section_end = source.index("    } else if (BMODE == 4u) {", section_begin)
body = source[section_begin:section_end].split("\n", 1)[1]
section = source[section_begin:section_end]
patch(wgsl, section, "    if (BMODE >= 5u) {\n        return native_shaded(in,b,rgba,previous,keep_alpha,keep_depth);\n")
patch(wgsl, "fn shade(in: VOut) -> Shaded {", """fn native_shaded(in: VOut,b: u32,rgba: vec4i,previous: vec4u,keep_alpha: bool,keep_depth: bool) -> Shaded {
    let flags=setups[b];
    let modes=setups[b+7u];
    let native_color=setups[b+51u];
    let native_color_mode=native_color&7u;
    let native_alpha_fail_depth=(native_color&8u)!=0u;
    let r=rgba.r; let g=rgba.g; let bl=rgba.b; let a=rgba.a;
    var s: Shaded;
    s.keep_depth=keep_depth;
    s.factor=f32(min(a,128))/128.0;
""" + indent(dedent(body), "    ") + "}\n\nfn shade(in: VOut) -> Shaded {")
ordered_entry = """@group(2) @binding(0) var map_live_color: texture_storage_2d<rgba8unorm,read_write>;
@group(2) @binding(1) var map_live_depth: texture_storage_2d<r32uint,read_write>;

// Only the ordered Vulkan module lowers these markers to interlock operations.
fn map_interlock_begin() {}
fn map_interlock_end() {}

@fragment
fn fs_map_ordered(raw: VOut) -> @builtin(frag_depth) f32 {
    let in=discrete_fragment(raw);
    let dsx=dpdxFine(in.st);
    let dsy=dpdyFine(in.st);
    let b=setup_base(in.si);
    let at=vec2i(in.pos.xy);
    let rgba=shade_source(in,b,dsx,dsy);
    let z=source_depth(in);
    var write_depth=false;
    map_interlock_begin();
    if (z>=(textureLoad(map_live_depth,at).r&65535u)) {
        let previous=vec4u(round(clamp(textureLoad(map_live_color,at),vec4f(0.0),vec4f(1.0))*255.0));
        let value=color(in,native_shaded(in,b,rgba,previous,false,false));
        let ct24=(setups[b+3u]&15u)==1u;
        textureStore(map_live_color,at,vec4f(value.rgb,select(value.a,f32(previous.a)/255.0,ct24)));
        // FB_ONLY commits the framebuffer on both alpha outcomes. Its
        // failed-alpha fragment can leave storage writes and discard D32.
        if (u32(rgba.a)>=(setups[b+8u]&255u)) {
            textureStore(map_live_depth,at,vec4u(z,0u,0u,0u));
            write_depth=true;
        }
    }
    map_interlock_end();
    if (!write_depth) { discard; }
    return sample_depth(z);
}

"""

cpp = "upstream/runtime/runtime/src/render/gpu/hwdraw.cpp"
patch(cpp, """    At1HalPipelineLayout world_pl = nullptr;
""", """    At1HalPipelineLayout world_pl = nullptr;
    At1HalBindGroupLayout map_ordered_target_layout{};
    At1HalRenderPipeline map_ordered_pipeline{};
""")
patch(cpp, """bool scene_init(Context &ctx) {
""", """bool prepare_map_ordered_pipeline(Context &ctx) {
    if (!at1HalDeviceHasOrderedFragmentInterlock(ctx.device)) return false;
    auto color=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    color.visibility=At1HalShaderStage_Fragment;
    color.storageTexture.access=At1HalStorageTextureAccess_ReadWrite;
    color.storageTexture.format=At1HalTextureFormat_RGBA8Unorm;
    color.storageTexture.viewDimension=At1HalTextureViewDimension_2D;
    auto depth=color;
    depth.binding=1;
    depth.storageTexture.format=At1HalTextureFormat_R32Uint;
    const auto target=make_layout(ctx,{color,depth});
    if (!target) return false;

    const At1HalBindGroupLayout groups[]{g_gpu.world_layout,g_gpu.world_camera_layout,target};
    auto layout_desc=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.bindGroupLayoutCount=std::size(groups);
    layout_desc.bindGroupLayouts=groups;
    const auto layout=at1HalDeviceCreatePipelineLayout(ctx.device,&layout_desc);
    auto shader=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    shader.label=sv("native HiP ordered feedback");
    std::string source=kHwShader;
    source+=R"WGSL(
""" + ordered_entry + """)WGSL";
    shader.code=sv(source);
    const auto entry=sv("fs_map_ordered");
    const auto module=layout ? at1HalCompileOrderedFragmentShader(ctx.device,&shader,entry) : nullptr;
    if (module) {
        const At1HalConstantEntry world_path{sv("WORLD_PATH"),double(WorldPath::model)};
        const At1HalConstantEntry compose{sv("BMODE"),5.0};
        auto attribute=AT1_HAL_VERTEX_ATTRIBUTE_INIT;
        attribute.format=At1HalVertexFormat_Uint32;
        auto vertex=AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT;
        vertex.arrayStride=sizeof(std::uint32_t);
        vertex.stepMode=At1HalVertexStepMode_Vertex;
        vertex.attributeCount=1;
        vertex.attributes=&attribute;
        auto fragment=AT1_HAL_FRAGMENT_STATE_INIT;
        fragment.module=module;
        fragment.entryPoint=entry;
        fragment.constantCount=1;
        fragment.constants=&compose;
        auto z=AT1_HAL_DEPTH_STENCIL_STATE_INIT;
        z.format=At1HalTextureFormat_Depth32Float;
        z.depthWriteEnabled=At1HalOptionalBool_True;
        z.depthCompare=At1HalCompareFunction_Always;
        auto desc=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.label=shader.label;
        desc.layout=layout;
        desc.vertex.module=g_gpu.render_module;
        desc.vertex.entryPoint=sv("vs_world");
        desc.vertex.bufferCount=1;
        desc.vertex.buffers=&vertex;
        desc.vertex.constantCount=1;
        desc.vertex.constants=&world_path;
        desc.primitive.topology=At1HalPrimitiveTopology_TriangleList;
        desc.primitive.cullMode=At1HalCullMode_None;
        desc.primitive.frontFace=At1HalFrontFace_CCW;
        desc.depthStencil=&z;
        desc.multisample.count=1;
        desc.multisample.mask=0xffffffffu;
        desc.fragment=&fragment;
        g_gpu.map_ordered_pipeline=memlog::new_rpipe(ctx.device,&desc);
        at1HalShaderModuleRelease(module);
    }
    if (layout) at1HalPipelineLayoutRelease(layout);
    if (!g_gpu.map_ordered_pipeline) {
        at1HalBindGroupLayoutRelease(target);
        return false;
    }
    g_gpu.map_ordered_target_layout=target;
    return true;
}

bool scene_init(Context &ctx) {
""")
patch(cpp, """    prepare_native_scene_pipelines();
    if (field_capture_enabled()) {""",
      """    prepare_native_scene_pipelines();
    if (os::env("AT1_VULKAN_MAP_INTERLOCK_QA")=="1") {
        const bool available=prepare_map_ordered_pipeline(ctx);
        std::fprintf(stderr,"[world-map-interlock] enabled=%u\\n",unsigned(available));
    }
    if (field_capture_enabled()) {""")
patch(cpp, """    unsigned depth_snapshot_reuses{};
    std::uint64_t copied_bytes{};
""",
      """    unsigned depth_snapshot_reuses{},map_ordered_draws{},map_ordered_triangles{};
    std::uint64_t copied_bytes{};
""")
patch(cpp, """    bool record(At1HalEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
""", """    bool record_map_ordered(At1HalEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        // End the normal attachment pass before using the same two images
        // as storage. A prior integer export and every subsequent attachment
        // user get the ordinary HAL barriers at this pass boundary.
        if (!close(world_split_order | world_split_depth)) return false;
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        entries[0].textureView=target.color_view;
        entries[1].binding=1; entries[1].textureView=target.exact_view;
        auto group=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        group.layout=g_gpu.map_ordered_target_layout;
        group.entryCount=std::size(entries); group.entries=entries;
        const auto targets=memlog::new_group(LV.ctx.device,&group);
        if (!targets) return false;
        auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=target.depth_view;
        depth.depthLoadOp=At1HalLoadOp_Load;
        depth.depthStoreOp=At1HalStoreOp_Store;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.label=sv("native HiP ordered feedback");
        desc.depthStencilAttachment=&depth;
        const auto pass=memlog::begin_render(encoder,&desc);
        if (!pass) { memlog::del_group(targets); return false; }
        NativePassCommands commands(pass);
        commands.pipeline(g_gpu.map_ordered_pipeline);
        commands.binding(0,run.material,run.material_offsets.data(),run.material_offsets.size());
        commands.binding(1,run.camera,&run.camera_offset);
        commands.binding(2,targets);
        commands.vertices(0,run.vertices);
        commands.scissor(run.scissor.data());
        commands.draw(run.count,run.first);
        at1HalRenderPassEnd(pass);
        at1HalRenderPassRelease(pass);
        memlog::del_group(targets);
        ++pass_count;
        ++draw_count;
        ++effect_draws;
        ++map_ordered_draws;
        map_ordered_triangles+=run.count/3;
        if (auto *frame=draw_trace::current) ++frame->visible_on_cpu;
        if (draw_audit_) draw_audit_->direct(run,draw_count-1,1);
        return true;
    }
    bool record(At1HalEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
""")
patch(cpp, """    const bool exact=!native && scene_copy_exact_depth(look) && !look.hardware_z;
    const auto &sc=node.scissor;
""", """    const bool exact=!native && scene_copy_exact_depth(look) && !look.hardware_z;
    const auto *setup=node.material->setup.data();
    const auto &raster=node.material->authored;
    const bool map_ordered=g_gpu.map_ordered_pipeline && !replay && !LV.motion_capture &&
        path==WorldPath::model && !state.parameters[2] && !state.floor_info[0] &&
        node.mesh->arity==3 && pc.effect==pc_material::Effect::extrapolated_blend &&
        destination && exact && look.native_compose && look.sloped_depth && !look.storage_depth &&
        look.two_pass && !look.alpha_two && !look.pabe_pass && !look.scene_rgba8 &&
        (raster.color_format==0 ? look.mask==15 : raster.color_format==1 && look.mask==7) &&
        raster.depth_test==2 && (raster.flags&512u) && !(raster.flags&32u) &&
        raster.alpha==pc_material::AlphaTest::at_least && raster.reference==64 && raster.alpha_fail==1 &&
        depth_mask==0xffffu && (setup[41]&~1048576u)==0 && !setup[51] &&
        color && color_view && depth.integer && depth.integer_view && depth_view &&
        (at1HalTextureGetUsage(color)&At1HalTextureUsage_StorageBinding) &&
        (at1HalTextureGetUsage(depth.integer)&At1HalTextureUsage_StorageBinding);
    const bool snapshot_color=destination && !map_ordered;
    const bool snapshot_depth=exact && !map_ordered;
    const auto &sc=node.scissor;
""")
patch(cpp, """    const auto *shadow=replay ? LV.replay_scratch.shadow.get() : scene_shadow(target,destination);
    if (destination && !shadow) return false;""",
      """    const auto *shadow=replay ? LV.replay_scratch.shadow.get() : scene_shadow(target,snapshot_color);
    if (snapshot_color && !shadow) return false;""")
patch(cpp, """        destination ? shadow->view : LV.dummy_view,
        exact ? target.depth_owner->snapshot_view : LV.dummy_depth_view,true,program_uniform.buffer,""",
      """        snapshot_color ? shadow->view : LV.dummy_view,
        snapshot_depth ? target.depth_owner->snapshot_view : LV.dummy_depth_view,true,program_uniform.buffer,""")
patch(cpp, """    paint.copy_color=destination; paint.copy_depth=exact;
    paint.blend=look.blend""",
      """    paint.copy_color=snapshot_color; paint.copy_depth=snapshot_depth;
    paint.blend=look.blend""")
patch(cpp, """    // A source rectangle has one depth/sample owner across both triangles.
""", """    if (map_ordered) {
        bool hit=false;
        paint.material=transient_bindings.get(key,[&]{return create_scene_material_group(key);},hit);
        world_pass.binding_audit.record(hit);
        if (!paint.material) return false;
        paint.count=draw_count;
        paint.pipelines[0]=g_gpu.map_ordered_pipeline;
        paint.writes=scene_snapshot_batch::color | scene_snapshot_batch::depth;
        world_pass.audit_object(node,depth,pc,&paint,draw_count,1,"map_ordered_interlock");
        if (!world_pass.record_map_ordered(encoder,attachments,paint)) return false;
        depth.native_write(true,depth_mask);
        return true;
    }
    // A source rectangle has one depth/sample owner across both triangles.
""")
patch(cpp, """    const auto *setup=node.material->setup.data();
    // A destination effect can preserve its incoming Z on FB_ONLY failure""",
      """    // A destination effect can preserve its incoming Z on FB_ONLY failure""")
patch(cpp, """        std::fprintf(stderr,"[world-materials] route=source frame=%llu""",
      """        if (world_pass.map_ordered_draws)
            std::fprintf(stderr,"[world-map-interlock] source=%llu draws=%u triangles=%u\\n",
                static_cast<unsigned long long>(trace_frame),world_pass.map_ordered_draws,world_pass.map_ordered_triangles);
        std::fprintf(stderr,"[world-materials] route=source frame=%llu""")
