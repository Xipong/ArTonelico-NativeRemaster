from pathlib import Path
import sys


path = Path(sys.argv[1]) / 'upstream/runtime/runtime/src/render/gpu/hwdraw.cpp'
contents = path.read_text(encoding='utf-8')


def edit(before, after):
    global contents
    if contents.count(before) != 1:
        raise RuntimeError(f'Expected one occurrence of {before!r}')
    contents = contents.replace(before, after)


edit('    At1HalBuffer view_buf = nullptr;\n', '''    std::array<float,4> raster_view{};
    std::uint64_t raster_view_offset{}; // byte offset in the current prepared scene upload
''')
edit('        if (view_buf) memlog::del_buffer(view_buf);\n', '')
edit('    std::uint32_t field_storage_alignment{};\n', '''    std::uint32_t field_storage_alignment{};
    std::uint32_t raster_view_alignment{};
''')
edit('''    g->logical_w = logical_w; g->logical_h = logical_h; g->scale = c.scale;
    // The pool contains only generations''', '''    g->logical_w = logical_w; g->logical_h = logical_h; g->scale = c.scale;
    g->raster_view={static_cast<float>(logical_w ? logical_w : w), static_cast<float>(logical_h ? logical_h : h),
                    logical_w ? static_cast<float>(h) : 0.0f, logical_w ? static_cast<float>(c.scale * c.scale) : 0.0f};
    // The pool contains only generations''')
edit('        g->view_buf = std::exchange(spare->view_buf, nullptr);\n', '')
edit('''        const unsigned recycled=unsigned(bool(g->color)) | (unsigned(bool(g->depth_owner))<<1) |
                                (unsigned(bool(g->view_buf))<<2);''', '''        const unsigned recycled=unsigned(bool(g->color)) | (unsigned(bool(g->depth_owner))<<1);''')
start = contents.index('        if (!g->view_buf) {')
end = contents.index('        return g->view_buf != nullptr;', start) + len('        return g->view_buf != nullptr;')
contents = contents[:start] + '        return true;' + contents[end:]
edit('    if (!next || !next->color || !next->color_view || !next->view_buf) return nullptr;',
     '    if (!next || !next->color || !next->color_view) return nullptr;')
edit('''    std::vector<std::uint32_t> setups;
    using MaterialSource''', '''    std::vector<std::uint32_t> setups;
    std::uint64_t raster_setup_bytes{};
    struct RasterView { std::array<float,4> values;std::uint64_t offset; };
    std::vector<RasterView> raster_views;
    using MaterialSource''')
edit('''static bool init_scene(Context &ctx) {
    using namespace live;
    if (SC.on) return LV.ctx.device == ctx.device;''', '''static bool init_scene(Context &ctx) {
    using namespace live;
    if (SC.on) return LV.ctx.device == ctx.device;
    auto limits=AT1_HAL_LIMITS_INIT;
    if (at1HalDeviceGetLimits(ctx.device,&limits)!=At1HalStatus_Success ||
        !limits.minUniformBufferOffsetAlignment || limits.minUniformBufferOffsetAlignment==AT1_HAL_LIMIT_U32_UNDEFINED)
        return false;
    g_gpu.raster_view_alignment=std::max(4u,limits.minUniformBufferOffsetAlignment);''')
edit('''    bool changed = grow(LV.vbuf, LV.vcap, LV.vertices.size() * sizeof(Vtx), At1HalBufferUsage_Vertex | At1HalBufferUsage_CopyDst);
    changed |= grow(LV.sbuf, LV.scap, LV.setups.size() * 4, At1HalBufferUsage_Storage | At1HalBufferUsage_CopyDst);
    if (changed) ++LV.render_gen;
    const std::uint64_t vb = LV.vertices.size() * sizeof(Vtx), sb = LV.setups.size() * 4;
    if (vb || sb || scene_pending()) scene_portrait_close(true);
    if (vb || sb || scene_pending()) scene_commit_party(true,params);
    if (g_memlog) memlog::S.upload_bytes += vb + sb, memlog::S.sub_upload += vb + sb;
    if (vb) at1HalQueueWriteBuffer(c.queue, LV.vbuf, 0, LV.vertices.data(), vb);
    if (sb) at1HalQueueWriteBuffer(c.queue, LV.sbuf, 0, LV.setups.data(), sb);''', '''    const auto setup_words=LV.setups.size();
    const std::uint64_t vb=LV.vertices.size()*sizeof(Vtx);
    bool changed=grow(LV.vbuf,LV.vcap,vb,At1HalBufferUsage_Vertex | At1HalBufferUsage_CopyDst);
    LV.raster_setup_bytes=setup_words*sizeof(std::uint32_t);
    if (vb || setup_words || scene_pending()) {
        scene_portrait_close(true);
        scene_commit_party(true,params);
    }
    // Setup rows and the exact immutable viewport share one upload. A bank
    // made for clears/copies without raster runs owns no viewport buffer.
    struct RestoreSetupRows {
        std::size_t count;
        ~RestoreSetupRows() { LV.setups.resize(count); }
    } restore{setup_words};
    LV.raster_views.clear();
    const auto alignment=g_gpu.raster_view_alignment;
    for (const auto &op:LV.ops) {
        if (op.kind!=LOp::Draw || !op.run_count) continue;
        auto &gen=*op.g;
        const auto existing=std::ranges::find(LV.raster_views,gen.raster_view,&SceneWork::RasterView::values);
        if (existing!=LV.raster_views.end()) {
            gen.raster_view_offset=existing->offset;
            continue;
        }
        const auto bytes=LV.setups.size()*sizeof(std::uint32_t);
        const auto offset=(bytes+alignment-1)/alignment*alignment;
        const auto words=std::bit_cast<std::array<std::uint32_t,4>>(gen.raster_view);
        LV.setups.resize(offset/sizeof(std::uint32_t));
        LV.setups.insert(LV.setups.end(),words.begin(),words.end());
        LV.raster_views.push_back({gen.raster_view,offset});
        gen.raster_view_offset=offset;
    }
    const std::uint64_t sb=LV.setups.size()*sizeof(std::uint32_t);
    changed|=grow(LV.sbuf,LV.scap,sb,At1HalBufferUsage_Storage | At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst);
    if (changed) ++LV.render_gen;
    if (g_memlog) memlog::S.upload_bytes += vb + sb, memlog::S.sub_upload += vb + sb;
    if (vb) at1HalQueueWriteBuffer(c.queue,LV.vbuf,0,LV.vertices.data(),vb);
    if (sb) at1HalQueueWriteBuffer(c.queue,LV.sbuf,0,LV.setups.data(),sb);''')
edit('''    std::uint64_t setup_offset{},setup_size{AT1_HAL_WHOLE_SIZE};
    bool operator==(const SceneBindingKey &) const = default;''', '''    std::uint64_t setup_offset{},setup_size{AT1_HAL_WHOLE_SIZE};
    std::uint64_t view_offset{};
    bool operator==(const SceneBindingKey &) const = default;''')
edit('''        h = mix(h,k.setup_size);
        return h;''', '''        h = mix(h,k.setup_size);
        h = mix(h,k.view_offset);
        return h;''')
edit('''    if(key.world) entries[2].size=sizeof(WorldUniform);''', '''    entries[2].offset=key.view_offset;
    entries[2].size=key.world ? sizeof(WorldUniform) : 4*sizeof(float);''')
edit('''At1HalBindGroup create_fork_alpha_group(At1HalBuffer view,At1HalTextureView retained) {
    auto setup=AT1_HAL_BIND_GROUP_ENTRY_INIT;
    setup.binding=0;setup.buffer=LV.sbuf;setup.size=AT1_HAL_WHOLE_SIZE;
    auto viewport=AT1_HAL_BIND_GROUP_ENTRY_INIT;
    viewport.binding=2;viewport.buffer=view;viewport.size=AT1_HAL_WHOLE_SIZE;''', '''At1HalBindGroup create_fork_alpha_group(std::uint64_t view_offset,At1HalTextureView retained) {
    auto setup=AT1_HAL_BIND_GROUP_ENTRY_INIT;
    setup.binding=0;setup.buffer=LV.sbuf;setup.size=LV.raster_setup_bytes;
    auto viewport=AT1_HAL_BIND_GROUP_ENTRY_INIT;
    viewport.binding=2;viewport.buffer=LV.sbuf;viewport.offset=view_offset;viewport.size=4*sizeof(float);''')
edit('create_fork_alpha_group(op.g->view_buf,op.src->color_view)',
     'create_fork_alpha_group(op.g->raster_view_offset,op.src->color_view)')
edit('''                    const SceneBindingKey key{LV.sbuf,LV.dummy_buf,g.view_buf,
                        texture ? texture->view : LV.dummy_view,
                        native_texture_decoder.sampler(texture ? setup : nullptr),source ? source : LV.dummy_view,shadow ? shadow->view : LV.dummy_view,
                        live_exact_depth ? g.depth_owner->integer_view : g.depth_owner->snapshot_view};''', '''                    SceneBindingKey key{LV.sbuf,LV.dummy_buf,LV.sbuf,
                        texture ? texture->view : LV.dummy_view,
                        native_texture_decoder.sampler(texture ? setup : nullptr),source ? source : LV.dummy_view,shadow ? shadow->view : LV.dummy_view,
                        live_exact_depth ? g.depth_owner->integer_view : g.depth_owner->snapshot_view};
                    key.setup_size=LV.raster_setup_bytes;
                    key.view_offset=g.raster_view_offset;''')
edit('            // Only color, view parameters and eligible depth are reused.',
     '            // Only color and eligible depth backing storage are reused.')
path.write_text(contents, encoding='utf-8', newline='\n')
