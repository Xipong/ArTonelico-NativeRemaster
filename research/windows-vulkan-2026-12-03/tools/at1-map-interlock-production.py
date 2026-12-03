
from pathlib import Path
hal=Path("native/hal/src/interlock.rs")
s=hal.read_text()
a=s.index('    if std::env::var_os("AT1_VULKAN_MAP_INTERLOCK_QA")')
b=s.index('    adapter\n',a)
s=s[:a]+'''    if let Some(vulkan) = adapter.raw.as_any().downcast_ref::<hal::vulkan::Adapter>() {
        if supports_ordered_images(adapter, vulkan) {
            let mut feature = vk::PhysicalDeviceFragmentShaderInterlockFeaturesEXT::default()
                .fragment_shader_pixel_interlock(true);
            let feature = &mut feature;
            let opened = vulkan.open_with_callback(
                required,
                limits,
                hints,
                Some(Box::new(move |args| {
                    args.extensions.push(fragment_shader_interlock::NAME);
                    *args.create_info = args.create_info.push_next(feature);
                })),
            )?;
            return Ok((opened.into(), true));
        }
    }
'''+s[b:]
hal.write_text(s)
paths=[
    hal,
    Path("native/hal/include/at1/hal.h"),
    Path("upstream/runtime/runtime/src/render/gpu/hwdraw.cpp"),
]
for path in paths:
    s=path.read_text().replace('map_interlock_begin','ordered_fragment_begin').replace('map_interlock_end','ordered_fragment_end')
    path.write_text(s)
cpp=paths[2]
s=cpp.read_text()
a=s.index('static bool prepare_map_ordered_pipeline(Context &ctx)')
b=s.index('\nbool scene_init(',a)
fn=s[a:b].replace('static bool prepare_map_ordered_pipeline', 'static void prepare_map_ordered_pipeline')
fn=fn.replace('return false;','return;').replace('    return true;\n','')
s=s[:a]+fn+s[b:]
a=s.index('    if (os::env("AT1_VULKAN_MAP_INTERLOCK_QA")')
b=s.index('    if (field_capture_enabled()',a)
s=s[:a]+'    prepare_map_ordered_pipeline(ctx);\n'+s[b:]
a=s.index('    At1HalBuffer view_buf = nullptr;',s.index('struct Gen {'))
s=s[:a]+s[a:].replace('    At1HalBuffer view_buf = nullptr;', '''    At1HalBuffer view_buf = nullptr;
    At1HalBindGroup ordered_feedback{};
    std::array<At1HalTextureView,2> ordered_feedback_views{};
    At1HalBindGroup bind_ordered_feedback() {
        const auto &z=*depth_owner;
        const std::array views{color_view,z.integer_view};
        if (ordered_feedback && ordered_feedback_views==views) return ordered_feedback;
        if (ordered_feedback) memlog::del_group(std::exchange(ordered_feedback,nullptr));
        if (at1HalTextureGetFormat(color)!=At1HalTextureFormat_RGBA8Unorm ||
            at1HalTextureGetFormat(z.integer)!=At1HalTextureFormat_R32Uint ||
            at1HalTextureGetFormat(z.texture)!=At1HalTextureFormat_Depth32Float ||
            !(at1HalTextureGetUsage(color)&At1HalTextureUsage_StorageBinding) ||
            !(at1HalTextureGetUsage(z.integer)&At1HalTextureUsage_StorageBinding)) return nullptr;
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        entries[0].textureView=views[0];
        entries[1].binding=1; entries[1].textureView=views[1];
        auto group=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        group.layout=g_gpu.map_ordered_target_layout;
        group.entryCount=std::size(entries); group.entries=entries;
        ordered_feedback=memlog::new_group(g_gpu.ctx->device,&group);
        ordered_feedback_views=views;
        return ordered_feedback;
    }''',1)
s=s.replace('    ~Gen() {\n        release_source_snapshot();','    ~Gen() {\n        if (ordered_feedback) memlog::del_group(ordered_feedback);\n        release_source_snapshot();',1)
s=s.replace('unsigned depth_snapshot_reuses{},map_ordered_draws{},map_ordered_triangles{};', 'unsigned depth_snapshot_reuses{};')
s=s.replace('    bool record_map_ordered(At1HalEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {',
'''    bool record_map_ordered(At1HalEncoder encoder,At1HalTextureView depth_view,At1HalBindGroup targets,
                            const WorldPaint &run) {''')
a=s.index('        At1HalBindGroupEntry entries[]',s.index('    bool record_map_ordered('))
b=s.index('        auto depth=',a)
s=s[:a]+s[b:]
a=s.index('    bool record_map_ordered(')
b=s.index('    bool record(At1HalEncoder',a)
fn=s[a:b].replace('depth.view=target.depth_view;', 'depth.view=depth_view;')
fn=fn.replace('if (!pass) { memlog::del_group(targets); return false; }','if (!pass) return false;')
fn=fn.replace('        memlog::del_group(targets);\n','').replace('        ++map_ordered_draws;\n        map_ordered_triangles+=run.count/3;\n','')
s=s[:a]+fn+s[b:]
s=s.replace('    const bool map_ordered=g_gpu.map_ordered_pipeline', '    const bool ordered_material=g_gpu.map_ordered_pipeline',1)
old='''        depth_mask==0xffffu && (setup[41]&~1048576u)==0 && !setup[51] &&
        color && color_view && depth.integer && depth.integer_view && depth_view &&
        (at1HalTextureGetUsage(color)&At1HalTextureUsage_StorageBinding) &&
        (at1HalTextureGetUsage(depth.integer)&At1HalTextureUsage_StorageBinding);
    const bool snapshot_color=destination && !map_ordered;
    const bool snapshot_depth=exact && !map_ordered;'''
new='''        depth_mask==0xffffu && (raster.depth_format==PSMZ16 || raster.depth_format==PSMZ16S) &&
        (setup[41]&~1048576u)==0 && !setup[51] &&
        color && color==target.color && color_view && color_view==target.color_view &&
        depth.integer && depth.integer_view && depth.texture && depth_view && depth_view==depth.view;
    const auto ordered_targets=ordered_material ? target.bind_ordered_feedback() : nullptr;
    const bool snapshot_color=destination && !ordered_targets;
    const bool snapshot_depth=exact && !ordered_targets;'''
assert old in s
s=s.replace(old,new,1)
s=s.replace('    if (map_ordered) {','    if (ordered_targets) {',1)
s=s.replace('if (!world_pass.record_map_ordered(encoder,attachments,paint)) return false;',
            'if (!world_pass.record_map_ordered(encoder,depth_view,ordered_targets,paint)) return false;')
a=s.index('        if (world_pass.map_ordered_draws)')
b=s.index(';\n',a)+2
s=s[:a]+s[b:]
cpp.write_text(s)
fixture=Path("tests/rendering/materials/native_pc_materials_pixels.inc")
s=fixture.read_text()
a=s.index('void map_ordered_feedback()')
b=s.index('\nvoid overlapping_coverage_pixels()',a)
t=s[a:b]
old='''    const bool requested=ps2::os::env("AT1_VULKAN_MAP_INTERLOCK_QA")=="1";
    const auto interlock=g_gpu.map_ordered_pipeline;
    need(bool(interlock)==requested,"isolated fixture must engage requested interlock");'''
new='''    const auto interlock=g_gpu.map_ordered_pipeline;
    need(at1HalDeviceHasOrderedFragmentInterlock(g_device) && interlock,
         "map feedback fixture requires Vulkan ordered fragment support");'''
assert old in t
t=t.replace(old,new)
a1=t.index('            const unsigned expected_copies=')
b1=t.index('            return read(',a1)
t=t[:a1]+'''            if (ordered) need(!world_color_copies && !world_depth_copies,
                "modeled ordered feedback requires no pre-draw snapshots");
            else need(world_color_copies && world_depth_copies,
                "reference exercises color and raw depth snapshot composition");
'''+t[b1:]
a1=t.index('        if (requested) {')
b1=t.index('    }\n    g_gpu.map_ordered_pipeline=interlock;',a1)
t=t[:a1]+'''        const auto actual=render_map(true);
        need(actual.color==baseline.color && actual.exact==baseline.exact,
             "map interlock preserves every RGBA8 and raw integer depth bit");
        need(std::ranges::equal(actual.depth,baseline.depth,[](float a,float b) {
            return std::bit_cast<unsigned>(a)==std::bit_cast<unsigned>(b);
        }),"map interlock preserves every D32 bit");
        std::cout<<"PASS modeled map signed overlap/FB_ONLY RGBA8 D32 R32, format="<<format
            <<" z="<<zfmt<<" psmt4="<<paletted<<" without feedback copies\\n";
'''+t[b1:]
fixture.write_text(s[:a]+t+s[b:])
