from pathlib import Path
import sys


root = Path(sys.argv[1]) / 'upstream/runtime/runtime/src/render/gpu'


def edit(relative, replacements):
    file = root / relative
    contents = file.read_text(encoding='utf-8')
    for before, after in replacements:
        if contents.count(before) != 1:
            raise RuntimeError(f'{relative}: expected one occurrence of {before!r}')
        contents = contents.replace(before, after)
    file.write_text(contents, encoding='utf-8', newline='\n')


edit('gpu.cpp', [
    ('''                           const ::at1::display_resources::Clear &value,bool initializing,bool depth_write) {
    flush_all();''', '''                           const ::at1::display_resources::Clear &value,bool initializing,bool depth_write) {
    const bool trace_bank=target.display_chart && hitch_history::enabled();
    const auto source=ps2::renderer::input_source_frame();
    {
        const hitch_history::Scope flush(trace_bank ? "display-bank-flush-batch" : nullptr,"window",source,
                                        target.color,g_batch.prims.size()/kPrimWords,std::chrono::microseconds(250));
        flush_all();
    }'''),
    ('''    clear.frame=frame_count();clear.input_source=ps2::renderer::input_source_frame();
    clear.color_resource=target.color;clear.depth_resource=target.depth;
    clear.initialize_surfaces=initializing;
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_display_target(clear);
    if(value.enabled)hw::scene_batch(clear,false);''', '''    clear.frame=frame_count();clear.input_source=source;
    clear.color_resource=target.color;clear.depth_resource=target.depth;
    clear.initialize_surfaces=initializing;
    clear.trace_display_bank=trace_bank;
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    {
        const hitch_history::Scope bind(trace_bank ? "display-bank-bind-target" : nullptr,"window",source,
                                       target.color,target.depth,std::chrono::microseconds(250));
        hw::scene_display_target(clear);
    }
    if(value.enabled) {
        const hitch_history::Scope record(trace_bank ? "display-bank-record-clear" : nullptr,"window",source,
                                         target.color,target.depth,std::chrono::microseconds(250));
        hw::scene_batch(clear,false);
    }'''),
    ('''    std::array<hw::SceneSurfaceBinding,2> bindings{};
    for(unsigned bank=0;bank<2;++bank) {
        bindings[bank]={turn.resources->colors[bank].value,turn.resources->depth.value,
            PSMCT24,PSMZ16S,turn.resources->spec.width,turn.resources->spec.height};
        hw::scene_surface_binding(bindings[bank]);
        hw::scene_surface_owner(bindings[bank].color,turn.resources);
    }
    publish_target(bindings[turn.draw_bank],turn.viewport,turn.clear,turn.initializing,true);''', '''    std::array<hw::SceneSurfaceBinding,2> bindings{};
    const auto source=ps2::renderer::input_source_frame();
    const auto flags=turn.draw_bank | (unsigned(turn.initializing)<<1) | (unsigned(turn.clear.enabled)<<2);
    hitch_history::mark("display-bank-selection","window",source,turn.resources->colors[turn.draw_bank].value,flags);
    {
        const hitch_history::Scope bind("display-bank-bind-resources","window",source,
                                       turn.source_counter,turn.draw_bank,std::chrono::microseconds(250));
        for(unsigned bank=0;bank<2;++bank) {
            bindings[bank]={turn.resources->colors[bank].value,turn.resources->depth.value,
                PSMCT24,PSMZ16S,turn.resources->spec.width,turn.resources->spec.height};
            hw::scene_surface_binding(bindings[bank]);
            hw::scene_surface_owner(bindings[bank].color,turn.resources);
        }
    }
    publish_target(bindings[turn.draw_bank],turn.viewport,turn.clear,turn.initializing,true);'''),
])
edit('hwdraw.hpp', [
    ('    bool initialize_surfaces{};\n};', '    bool initialize_surfaces{};\n    bool trace_display_bank{};\n};'),
])
edit('hwdraw.cpp', [
    ('void make_depth(Gen &g,bool working_float=true) {',
     'void make_depth(Gen &g,bool working_float=true,std::uint64_t trace_source=0) {'),
    ('''    if (working_float) {
        owner->texture = memlog::new_texture(g_gpu.ctx->device,&td);''', '''    if (working_float) {
        const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-float-depth" : nullptr,
                                           "window",trace_source,g.w,g.h,std::chrono::microseconds(250));
        owner->texture = memlog::new_texture(g_gpu.ctx->device,&td);'''),
    ('''    exact.integer = memlog::new_texture(g_gpu.ctx->device,&td);
    if (exact.integer) exact.integer_view = at1HalTextureCreateView(exact.integer,nullptr);''', '''    {
        const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-integer-depth" : nullptr,
                                           "window",trace_source,g.w,g.h,std::chrono::microseconds(250));
        exact.integer = memlog::new_texture(g_gpu.ctx->device,&td);
        if (exact.integer) exact.integer_view = at1HalTextureCreateView(exact.integer,nullptr);
    }'''),
    ('''    exact.snapshot = memlog::new_texture(g_gpu.ctx->device,&td);''', '''    const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-depth-snapshot" : nullptr,
                                       "window",trace_source,g.w,g.h,std::chrono::microseconds(250));
    exact.snapshot = memlog::new_texture(g_gpu.ctx->device,&td);'''),
    ('''                              bool depth = true, bool optional_color = false) {''', '''                              bool depth = true, bool optional_color = false,std::uint64_t trace_source=0) {
    const hitch_history::Scope generation(trace_source ? "display-bank-make-gen" : nullptr,"window",trace_source,
                                         w,h,std::chrono::microseconds(250));'''),
    ('''        break;
    }
    At1HalTextureDescriptor td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1};''', '''        break;
    }
    if(trace_source) {
        const unsigned recycled=unsigned(bool(g->color)) | (unsigned(bool(g->depth_owner))<<1) |
                                (unsigned(bool(g->view_buf))<<2);
        hitch_history::mark("display-bank-recycle-mask","window",trace_source,g->id,recycled);
    }
    At1HalTextureDescriptor td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1};'''),
    ('''        if (!g->color) {
            g->color = memlog::new_texture(c.device, &td);''', '''        if (!g->color) {
            const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-color" : nullptr,
                                               "window",trace_source,w,h,std::chrono::microseconds(250));
            g->color = memlog::new_texture(c.device, &td);'''),
    ('''        if (depth && !g->depth_owner) make_depth(*g);
        if (depth && (!g->depth || !g->depth_view)) return false;
        if (!g->view_buf) {
            g->view_buf = make_buffer(c, 16, At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst);
            if (g->view_buf) {''', '''        if (depth && !g->depth_owner) make_depth(*g,true,trace_source);
        if (depth && (!g->depth || !g->depth_view)) return false;
        if (!g->view_buf) {
            {
                const hitch_history::Scope allocate(trace_source ? "display-bank-allocate-view-uniform" : nullptr,
                                                   "window",trace_source,w,h,std::chrono::microseconds(250));
                g->view_buf = make_buffer(c, 16, At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst);
            }
            if (g->view_buf) {
                const hitch_history::Scope upload(trace_source ? "display-bank-write-view-uniform" : nullptr,
                                                 "window",trace_source,w,h,std::chrono::microseconds(250));'''),
    ('''Gen *writable_scene(Gen *old, SceneForkReason reason) try {''',
     '''Gen *writable_scene(Gen *old, SceneForkReason reason,std::uint64_t trace_source=0) try {'''),
    ('''    if (!old || old->sealed_color.expired()) return old;
    std::unique_ptr<Gen> *owner''', '''    if (!old || old->sealed_color.expired()) return old;
    const hitch_history::Scope fork_trace(trace_source ? "display-bank-fork-sealed-color" : nullptr,"window",
                                         trace_source,old->color_resource,old->id,std::chrono::microseconds(250));
    std::unique_ptr<Gen> *owner'''),
    ('''    auto next = make_gen(old->w,old->h,old->logical_w,old->logical_h,false,true);''',
     '''    auto next = make_gen(old->w,old->h,old->logical_w,old->logical_h,false,true,trace_source);'''),
    ('''           retained->gen->widescreen==wide && retained->gen->x_scale==x_scale)
            same=scene_resume_retained(retained);
    }
    if(!same) {
        const auto density=scene_output.logical_h''', '''           retained->gen->widescreen==wide && retained->gen->x_scale==x_scale) {
            if(b.trace_display_bank)
                hitch_history::mark("display-bank-retained-target","window",b.input_source,color_resource,retained->gen->id);
            const hitch_history::Scope resume(b.trace_display_bank ? "display-bank-resume-retained" : nullptr,
                                             "window",b.input_source,color_resource,retained->gen->id,
                                             std::chrono::microseconds(250));
            same=scene_resume_retained(retained);
        }
    }
    if(!same) {
        const hitch_history::Scope rebind(b.trace_display_bank ? "display-bank-rebind" : nullptr,"window",
                                         b.input_source,color_resource,depth_resource,std::chrono::microseconds(250));
        const auto density=scene_output.logical_h'''),
    ('''        SC.gen->depth_owner->resource==depth_resource && SC.logical_w==logical_w && SC.logical_h>=logical_h &&
        SC.widescreen==wide && SC.x_scale==x_scale;
    if(!same) {''', '''        SC.gen->depth_owner->resource==depth_resource && SC.logical_w==logical_w && SC.logical_h>=logical_h &&
        SC.widescreen==wide && SC.x_scale==x_scale;
    if(same && b.trace_display_bank)
        hitch_history::mark("display-bank-current-target","window",b.input_source,color_resource,SC.gen->id);
    if(!same) {'''),
    ('''        SC.gen=make_gen(SC.width,SC.height,SC.logical_w,SC.logical_h,!shared_depth);''',
     '''        SC.gen=make_gen(SC.width,SC.height,SC.logical_w,SC.logical_h,!shared_depth,false,
                        b.trace_display_bank ? b.input_source : 0);'''),
    ('''    if(color_fork && !writable_scene(SC.gen.get(),fork_reason)) {refuse("sealed color allocation");return;}''',
     '''    if(color_fork && !writable_scene(SC.gen.get(),fork_reason,b.trace_display_bank ? b.input_source : 0)) {
        refuse("sealed color allocation");return;
    }'''),
])
