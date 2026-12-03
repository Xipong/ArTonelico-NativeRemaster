from pathlib import Path
p=Path("upstream/runtime/runtime/src/render/gpu/hwdraw.cpp")
s=p.read_text()
a=s.index("class SceneRenderPass {")
b=s.index("\nstruct WorldPhaseCamera",a)
t=s[a:b]
t=t.replace('    At1HalEncoder pass_encoder_{};', '    At1HalEncoder pass_encoder_{};\n    At1HalBindGroup ordered_targets_{};',1)
t=t.replace('        pass_encoder_=nullptr;\n        contains_world_', '        pass_encoder_=nullptr;\n        ordered_targets_=nullptr;\n        contains_world_',1)
t=t.replace('        if (pass_encoder_!=encoder || views_!=views)', '        if (ordered_targets_ || pass_encoder_!=encoder || views_!=views)',1)
t=t.replace('        return pass_ && pass_encoder_==encoder && views_==views;',
            '        return pass_ && !ordered_targets_ && pass_encoder_==encoder && views_==views;',1)
a1=t.index('    bool record_map_ordered(')
b1=t.index('    bool record(At1HalEncoder',a1)
t=t[:a1]+'''    bool record_map_ordered(At1HalEncoder encoder,At1HalTextureView depth_view,At1HalBindGroup targets,
                            const WorldPaint &run) {
        static const bool coalesce=os::env("AT1_VULKAN_MAP_PASS_COALESCE_QA")=="1";
        if (!coalesce || ordered_targets_!=targets || pass_encoder_!=encoder || views_[2]!=depth_view ||
            !pending_.empty()) {
            // The adjacent ordered draws share the same two storage images.
            // Close before a native attachment user or a different owner;
            // the HAL then supplies the required storage/attachment barriers.
            if (!close(world_split_order | world_split_depth)) return false;
            auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view=depth_view;
            depth.depthLoadOp=At1HalLoadOp_Load;
            depth.depthStoreOp=At1HalStoreOp_Store;
            auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
            desc.label=sv("native HiP ordered feedback");
            desc.depthStencilAttachment=&depth;
            pass_=memlog::begin_render(encoder,&desc);
            if (!pass_) return false;
            pass_encoder_=encoder;
            views_={nullptr,nullptr,depth_view};
            ordered_targets_=targets;
            commands_.reset(pass_);
            at1HalRenderPassSetBindGroup(pass_,2,targets,0,nullptr);
            ++pass_count;
        }
        commands_.pipeline(g_gpu.map_ordered_pipeline);
        commands_.binding(0,run.material,run.material_offsets.data(),run.material_offsets.size());
        commands_.binding(1,run.camera,&run.camera_offset);
        commands_.vertices(0,run.vertices);
        commands_.scissor(run.scissor.data());
        commands_.draw(run.count,run.first);
        if (!coalesce) end_pass();
        ++draw_count;
        ++effect_draws;
        if (auto *frame=draw_trace::current) ++frame->visible_on_cpu;
        if (draw_audit_) draw_audit_->direct(run,draw_count-1,1);
        return true;
    }
'''+t[b1:]
p.write_text(s[:a]+t+s[b:])
p=Path("tests/rendering/presentation/native_motion_prefix_wgpu.cpp")
s=p.read_text()
s=s.replace('unsigned world_color_copies{},world_depth_copies{},world_passes{},world_field_passes{};',
            'unsigned world_color_copies{},world_depth_copies{},world_passes{},world_field_passes{},world_map_passes{};',1)
s=s.replace('        world_passes+=name=="native resident world";',
            '        world_passes+=name=="native resident world";\n        world_map_passes+=name=="native HiP ordered feedback";',1)
p.write_text(s)
p=Path("tests/rendering/materials/native_pc_materials_pixels.inc")
s=p.read_text()
a=s.index("void map_ordered_feedback()")
b=s.index("\nvoid overlapping_coverage_pixels()",a)
t=s[a:b]
t=t.replace('    const auto interlock=g_gpu.map_ordered_pipeline;',
            '    const auto interlock=g_gpu.map_ordered_pipeline;\n    const bool coalesce=ps2::os::env("AT1_VULKAN_MAP_PASS_COALESCE_QA")=="1";',1)
t=t.replace('        const auto render_map=[&](bool ordered) {',
            '        const bool series=paletted && format==PSMCT32 && zfmt==PSMZ16S;\n        const unsigned meshes=series ? 4u : 1u;\n        const auto render_map=[&](bool ordered) {',1)
t=t.replace('            queue(item);','''            for (unsigned mesh=0;mesh<meshes;++mesh) {
                if (series && mesh==2) {
                    Layer middle;middle.x=55;middle.y=37;middle.w=5;middle.h=5;middle.z=900;
                    auto ordinary=recipe(middle,format,0x514c,zfmt);
                    queue(ordinary);
                }
                queue(item);
                ++item.source.resource;
                ++item.source.instance;
            }''',1)
t=t.replace('world_color_copies=world_depth_copies=world_raster_draws=0;',
            'world_color_copies=world_depth_copies=world_map_passes=0;',1)
t=t.replace('            if (ordered) need(!world_color_copies && !world_depth_copies,\n                "modeled ordered feedback requires no pre-draw snapshots");',
'''            if (ordered) {
                need(!world_color_copies && !world_depth_copies,
                     "modeled ordered feedback requires no pre-draw snapshots");
                need(world_map_passes==(series && coalesce ? 2u : meshes),
                     "only consecutive interlock meshes share the ordered pass");
            }''',1)
t=t.replace('        for (const auto layer:layers) {',
            '        for (unsigned mesh=0;mesh<meshes;++mesh) for (const auto layer:layers) {',1)
t=t.replace('<<" z="<<zfmt<<" psmt4="<<paletted<<" without feedback copies\\n";',
            '<<" z="<<zfmt<<" psmt4="<<paletted<<" meshes="<<meshes<<" passes="<<world_map_passes\n            <<" without feedback copies\\n";',1)
p.write_text(s[:a]+t+s[b:])
p=Path("tests/rendering/presentation/run_native_motion_prefix_wgpu.py")
s=p.read_text()
old="        configs = [(mode, {}) for mode in submit_modes]\n"
assert old in s
p.write_text(s.replace(old,old+'''        if fixture == 'native-map-interlock':
            configs.append(('0', {'AT1_VULKAN_MAP_PASS_COALESCE_QA': '1'}))
''',1))
