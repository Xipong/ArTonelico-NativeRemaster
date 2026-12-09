// Ordered source command recording and attachment passes.
#include "internal.hpp"

namespace ps2::renderer::gpu::hw {

void ensure_source_raster_upload() {
    using namespace live;
    if(LV.source_raster_uploaded)return;
    LV.source_raster_uploaded=true;
    Context &c = *g_gpu.ctx;
    const auto grow = [&](At1VkBuffer &buf, std::uint64_t &cap, std::uint64_t need, At1VkBufferUsage usage) {
        if (need <= cap && buf) return false;
        if (buf) at1VkBufferRelease(buf);
        cap = std::max<std::uint64_t>(std::max<std::uint64_t>(cap * 2, 1u << 16), need);
        buf = make_buffer(c, cap, usage);
        return true;
    };
    const auto setup_words=LV.setups.size();
    const std::uint64_t vb=LV.vertices.size()*sizeof(Vtx);
    grow(LV.vbuf,LV.vcap,vb,At1VkBufferUsage_Vertex | At1VkBufferUsage_CopyDst);
    LV.raster_setup_bytes=setup_words*sizeof(std::uint32_t);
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
    const bool changed=grow(LV.sbuf,LV.scap,sb,At1VkBufferUsage_Storage | At1VkBufferUsage_Uniform | At1VkBufferUsage_CopyDst);
    if (changed) ++LV.render_gen;
    if (g_memlog) memlog::interval.upload_bytes += vb + sb, memlog::interval.sub_upload += vb + sb;
    if (vb) at1VkUploadBuffer(c.device,LV.vbuf,0,LV.vertices.data(),vb);
    if (sb) at1VkUploadBuffer(c.device,LV.sbuf,0,LV.setups.data(),sb);
}
namespace internal {

bool field_capture_material(const Look &look,const std::uint32_t *s) {
    // Shading flags (texture, coordinates, filtering, texture alpha, fog)
    // are evaluated by the ordinary shader during gather. The fold is an
    // explicit CT24 source-over equation with GEQUAL 16-bit Z and
    // GEQUAL/FB_ONLY alpha. The gather stores the per-shape alpha reference.
    constexpr unsigned required=0x0a48u, source_flags=0xe016u;
    return look.native_compose && look.sloped_depth && look.two_pass &&
        !look.scene_rgba8 && (s[0]&~source_flags)==required &&
        s[4]==0u && field_capture_family(s) &&
        s[8]<=255u && s[23]==0xffffu;
}

void record_field_resolve(At1VkEncoder enc,At1VkRenderPassDescriptor rd,At1VkDescriptorSet metadata,
                          std::uint32_t metadata_offset,At1VkDescriptorSet inputs,bool raster_depth,
                          At1VkTexture color,At1VkTexture raw,scene_snapshot_batch::Rect box) {
    const auto *offset=g_gpu.field_dynamic_meta ? &metadata_offset : nullptr;
    rd.label=sv("native ordered field fold");
    rd.colorAttachmentCount=0;
    rd.orderedColor=color;
    rd.orderedDepth=raw;
    rd.fieldSamples=g_gpu.field_samples;
    const auto pass=memlog::begin_render(enc,&rd);
    NativePassCommands commands(pass);
    commands.binding(0,inputs);
    commands.binding(1,metadata,offset);
    commands.scissor(box.x,box.y,box.w,box.h);
    commands.pipeline(raster_depth ? g_gpu.field_fold_d32 : g_gpu.field_fold);
    commands.draw(3,0);
    at1VkRenderPassEnd(pass);
}
} // namespace internal

std::shared_ptr<DecodedTexture> guest_band_texture(At1VkEncoder encoder,
        const ::at1::display_resources::RasterBand &band,const std::uint32_t *setup) {
    const auto &raster=*band.raster;
    const auto [width,height]=source_texture_extent(setup);
    if(height!=::at1::backdrop::band_height || width<::at1::backdrop::width || width>2048)
        throw std::runtime_error("Invalid logical capture band extent");
    const auto texa=(setup[20]&255u)|((setup[0]&32768u) ? 256u : 0u);
    auto &entry=raster.bands.at(band.top/height);
    if(entry.width==width && entry.padding==band.padding && entry.texa==texa && entry.image &&
       (entry.receipt==live::LV.capture_receipt || entry.receipt->load(std::memory_order_acquire)))return entry.image;
    auto texture=std::make_shared<DecodedTexture>();
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.label=sv("logical RGB24 capture band");
    desc.format=At1VkTextureFormat_RGBA8Unorm;desc.size={width,height,1};
    desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TextureBinding;
    texture->texture=at1VkDeviceCreateTexture(live::LV.ctx.device,&desc);
    if(!texture->texture)throw std::runtime_error("Cannot allocate logical capture band");
    texture->bytes=std::uint64_t(width)*height*4;
    live::surface_resampler.band(live::LV.ctx.device,encoder,texture->texture,
        {raster.logical_w,raster.logical_h,nullptr,raster.color,raster.rgb_binding},
        {raster.width,raster.height,raster.scale,raster.x_scale},width,band.top,band.padding,texa);
    entry={width,band.padding,texa,live::LV.pending_capture(),texture};
    return texture;
}

bool source_needs_decode(const std::uint32_t *setup,bool replacement) {
    if(!(setup[0]&2u) || replacement) return false;
    return !(setup[41]&(8u|4096u|4194304u));
}
namespace internal {

struct SnapshotCensus {
    struct Key {
        std::uint64_t color_resource,depth_resource;
        unsigned width,height,color_format,depth_format,zmask,fbmask,flags,modes,aref,fix;
        unsigned texture_format,texture_extent,texture,source,state,flat,shape,gate,color_mode,span_x,span_y,planes;
        auto operator<=>(const Key &) const = default;
    };
    struct Row {
        unsigned count{}, z_min=~0u, z_max{}, width{}, height{};
        std::uint64_t rgb{}, depth{};
    };
    static constexpr std::size_t max_rows=512;
    std::map<Key,Row> rows;
    std::uint64_t frame{}, dropped{}, unpaired{}, rgb{}, depth{};

    static SnapshotCensus *for_frame(std::uint64_t frame) {
        if (!tail_trace::includes(frame) || !snapshot_census_enabled()) return nullptr;
        static thread_local SnapshotCensus census;
        if (census.frame!=frame) { census.finish(); census.frame=frame; }
        return &census;
    }
    void add(const live::LOp &copy,const live::LOp &draw,const Run &run,const unsigned *s,
             bool flat,unsigned planes,unsigned compare) {
        const auto w=copy.rect[2],h=copy.rect[3];
        const auto bytes=std::uint64_t(w)*h*4;
        const auto color_bytes=planes&1u ? bytes : 0u, z_bytes=planes&2u ? bytes : 0u;
        rgb+=color_bytes; depth+=z_bytes;
        const unsigned source=(draw.src ? (draw.src_frozen ? 2u : 1u) : 0u) |
            (unsigned(run.look.scene_rgba8)<<2);
        const unsigned state=run.look.mask | (unsigned(run.look.zwrite)<<4) | (unsigned(run.look.two_pass)<<5) |
            (unsigned(run.look.sloped_depth)<<6) | (unsigned(run.look.native_compose)<<7) |
            (run.snapshot_afail<<8) | (compare<<10) | (unsigned(draw.g->depth_owner->exact_float_view)<<12) |
            (unsigned(draw.g->depth_owner->z16_range)<<13);
        const Key key{draw.surface_layout.color_resource,draw.surface_layout.depth_resource,
            draw.surface_layout.logical_w,draw.surface_layout.logical_h,s[3],s[6],s[23],s[4],s[0],s[7],s[8]&255u,s[9]&255u,
            s[14],s[15],s[41],source,state,flat,copy.snapshot_probe&3u,unsigned(copy.snapshot_probe>>2),s[51],
            unsigned(std::bit_width(w)),unsigned(std::bit_width(h)),planes};
        auto at=rows.lower_bound(key);
        if (at==rows.end() || at->first!=key) {
            if (rows.size()>=max_rows) { ++dropped; return; }
            // The observer may be refused under pressure without refusing a draw.
            try { at=rows.emplace_hint(at,key,Row{}); } catch (const std::bad_alloc &) { ++dropped; return; }
        }
        auto &row=at->second;
        ++row.count;
        row.z_min=std::min(row.z_min,s[48]); row.z_max=std::max(row.z_max,s[48]);
        row.width=std::max(row.width,w); row.height=std::max(row.height,h);
        row.rgb+=color_bytes; row.depth+=z_bytes;
    }
    void finish() {
        if (rows.empty() && !dropped && !unpaired) return;
        const auto u64=[](auto v) { return static_cast<unsigned long long>(v); };
        for (const auto &[k,r]:rows) std::fprintf(stderr,
            "[at1-snapshot-census] frame=%llu color=%llu depth=%llu size=%ux%u format=%02x/%02x zmask=%08x fbmask=%08x "
            "flags=%08x modes=%08x aref=%u fix=%u texture_format=%02x texture_extent=%x texmode=%x source=%x state=%x flat=%u "
            "shape=%u gate=%03x color_mode=%u zorigin=%08x:%08x spanclass=%ux%u span=%ux%u planes=%u draws=%u rgb_rect_bytes=%llu z_rect_bytes=%llu\n",
            u64(frame),u64(k.color_resource),u64(k.depth_resource),k.width,k.height,k.color_format,k.depth_format,k.zmask,k.fbmask,k.flags,k.modes,k.aref,k.fix,
            k.texture_format,k.texture_extent,k.texture,k.source,k.state,k.flat,k.shape,k.gate,k.color_mode,
            r.z_min,r.z_max,k.span_x,k.span_y,r.width,r.height,
            k.planes,r.count,u64(r.rgb),u64(r.depth));
        std::fprintf(stderr,"[at1-snapshot-census-summary] frame=%llu rows=%zu dropped=%llu unpaired=%llu "
            "rgb_rect_bytes=%llu z_rect_bytes=%llu\n",u64(frame),rows.size(),u64(dropped),u64(unpaired),u64(rgb),u64(depth));
        rows.clear(); dropped=unpaired=rgb=depth=0;
    }
};

class SceneEncodeTime {
    using Clock=tail_trace::Clock;
public:
    enum Phase { texture_proof, texture_cache, texture_import, material_bind, raster,
                 memory_import, snapshot, publish, phase_count };
private:
    struct Measure {
        Clock::duration total{}, longest{};
        Clock::time_point begin{}, end{};
        unsigned calls{};
    };
    std::array<Measure,phase_count> phases_{};
public:
    static Clock::time_point now(const SceneEncodeTime *owner) { return owner ? Clock::now() : Clock::time_point{}; }
    void add(Phase phase,Clock::time_point begin,Clock::time_point end) {
        auto &m=phases_[phase];
        const auto elapsed=end-begin;
        ++m.calls;
        m.total+=elapsed;
        if (m.calls==1 || elapsed>m.longest) {
            m.longest=elapsed;
            m.begin=begin;
            m.end=end;
        }
    }
    class Scope {
        SceneEncodeTime *const owner_;
        const Phase phase_;
        const Clock::time_point begin_;
    public:
        Scope(SceneEncodeTime *owner,Phase phase) : owner_(owner),phase_(phase),begin_(now(owner)) {}
        ~Scope() {
            if (owner_) owner_->add(phase_,begin_,Clock::now());
        }
        Scope(const Scope &)=delete;
    };
    void report(std::uint64_t frame) const {
        constexpr const char *names[]{"scene-host-texture-proof","scene-host-texture-cache","scene-host-texture-import",
            "scene-host-material-bind","scene-host-raster","scene-host-memory-import","scene-host-snapshot","scene-host-publish"};
        static_assert(std::size(names)==phase_count);
        for (unsigned i=0;i<phase_count;++i) {
            const auto &m=phases_[i];
            if (m.calls) tail_trace::event(names[i],frame,m.calls,
                std::chrono::duration_cast<std::chrono::nanoseconds>(m.total).count(),m.begin,m.end);
        }
    }
};
} // namespace internal

void resolve_uniform_clears(std::span<live::LOp> ops,std::uint32_t upto,
                                   std::span<const ScenePartyParam> params) {
    using namespace live;
    for(auto &op:ops) {
        if(op.after>upto)break;
        if(!op.g)continue;
        auto &alpha=op.g->uniform_alpha;
        auto &ink=op.g->masked_canvas_ink;
        switch(op.kind) {
        case LOp::SceneFork:
        case LOp::SurfaceResize: // nearest projection clamps to an existing source pixel
            if(!op.src)break;
            alpha=op.src->uniform_alpha;
            ink=op.src->masked_canvas_ink;
            break;
        case LOp::SurfaceRestore: {
            if(!op.surface_layout.color)break;
            const auto &color=op.surface->color;
            ink=false;alpha.reset();
            if (!color.empty()) {
                const auto first=color.front()>>24;
                if (std::ranges::all_of(color,[first](auto pixel) {return (pixel>>24)==first;}))
                    alpha=std::uint8_t(first);
            }
            break;
        }
        case LOp::World: {
            // A CT24 color mask leaves the previously stored alpha intact.
            const auto &material=*op.world->material;
            if (material.setup[3]!=1 || (material.look.mask&8u))
                alpha.reset();
            break;
        }
        case LOp::Draw: {
            if(op.motion_clear) { alpha=(*op.motion_clear)[3];ink=false;break; }
            if(op.clear || op.clear_color) { alpha=std::uint8_t(op.clear_rgba>>24);ink=false; }
            if(op.motion_seed && op.full_rgb_overwrite && op.motion_epoch==LV.motion_epoch &&
               op.picture_layout && op.run_count==1 && alpha) {
                const auto &run=LV.runs[op.run_first];
                const auto &v=LV.vertices[run.first_vertex];
                const auto *setup=LV.setups.data()+std::size_t(v.si&0x3fffffffu)*kHwSetup;
                if(!setup[48]) {
                    op.motion_clear={{std::uint8_t(v.r),std::uint8_t(v.g),std::uint8_t(v.b),*alpha}};
                    op.overwrite_canvas_bank=ink;
                    break;
                }
            }
            if (alpha) {
                const auto runs=std::span(LV.runs).subspan(op.run_first,op.run_count);
                if(std::ranges::any_of(runs,[](const Run &r) { return (r.look.mask&8u); }))
                    alpha.reset();
            }
            break;
        }
        case LOp::SceneCanvas: {
            // Direct and retained ink share the same source-over shader and
            // preserve the destination alpha byte when its uniform is set.
            const auto row=op.param/sizeof(ScenePartyParam);
            if (row>=params.size() || !params[row][11]) alpha.reset();
            else ink=alpha.has_value();
            break;
        }
        case LOp::SurfaceRgb24: // Both RGB24 import programs mask attachment alpha.
        case LOp::Copy:
        case LOp::SourceCopy:
        case LOp::VisualResolve:
        case LOp::LayoutCut:
        case LOp::SceneSeal:
        case LOp::WorldUv:
        case LOp::Absorbed:
            break;
        default:
            alpha.reset();
        }
    }
}

bool scene_plan_until(std::uint32_t upto,std::span<const ScenePartyParam> params,
                      std::chrono::steady_clock::time_point deadline) {
    using namespace live;
    using Clock=std::chrono::steady_clock;
    const bool bounded=deadline!=Clock::time_point::max();
    // Lookahead during recording uses the ordered alpha/clear facts. Run
    // this pass once per operation, including when the source spans turns.
    while(LV.planned_clears<LV.ops.size() && LV.ops[LV.planned_clears].after<=upto) {
        const auto start=LV.planned_clears;
        const auto limit=std::min(LV.ops.size(),start+64);
        do {
            const auto &op=LV.ops[LV.planned_clears++];
            // Seals, layout cuts and authored UV endpoints only publish or release host-owned values.
            // An absorbed draw can still name a source requiring an ordered resolve.
            if (op.src || (op.kind!=LOp::SceneSeal && op.kind!=LOp::LayoutCut &&
                           op.kind!=LOp::WorldUv && op.kind!=LOp::Absorbed))
                LV.device_work_end=LV.planned_clears;
        } while(LV.planned_clears<limit && LV.ops[LV.planned_clears].after<=upto);
        resolve_uniform_clears(std::span(LV.ops).subspan(start,LV.planned_clears-start),upto,params);
        if(bounded && Clock::now()>=deadline)return false;
    }
    return true;
}

bool scene_encode(At1VkEncoder enc,std::uint32_t upto,const SceneCanvasData &scene_data,
                  std::chrono::steady_clock::time_point deadline) {
    using namespace live;
    using Clock=std::chrono::steady_clock;
    const bool bounded=deadline!=Clock::time_point::max();
    LV.encoded_work=false;
    SceneRenderPass world_pass;
    bool world_ok=true;
    const auto close_world=[&] { world_ok=world_pass.close() && world_ok; };
    const auto check_world=[&] {
        if (!world_ok) throw std::runtime_error("Resident world snapshot frontier failed");
    };
    if (scene_before(upto)) scene_portrait_close(false); // direct encode cannot admit an unprepared edit
    if (scene_before(upto)) scene_commit_party(false);
    if (!scene_plan_until(upto,scene_data.rows,deadline))return false;
    // Immutable native-density/decoded operands live through all writers
    // of the source primitive batch, including command-buffer boundaries.
    auto &frozen_sources=LV.frozen_sources;
    if (enc) draw_trace::watch(enc);
    const auto trace_frame = tail_trace::source_frame;
    const bool trace_copies = tail_trace::includes(trace_frame);
    std::optional<SceneEncodeTime> timings;
    auto *const scene_time=trace_copies ? &timings.emplace() : nullptr;
    auto *snapshot_census=trace_copies ? SnapshotCensus::for_frame(trace_frame) : nullptr;
    const auto trace_start = trace_copies ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    std::uint64_t copy_count[6]{}, copy_bytes[6]{};
    constexpr const char *fork_event_names[]{"scene-fork-target-rebind","scene-fork-world-color","scene-fork-world-motion-depth",
        "scene-fork-raster-color","scene-fork-raster-auxiliary","scene-fork-raster-motion-depth","scene-fork-canvas",
        "scene-fork-rgb24","scene-fork-authored","scene-fork-dead-color","scene-fork-ct24-elided"};
    constexpr auto dead_color_event=static_cast<unsigned>(SceneForkReason::count);
    constexpr auto ct24_elided_event=dead_color_event+1;
    static_assert(std::size(fork_event_names)==ct24_elided_event+1);
    std::array<std::uint64_t,std::size(fork_event_names)> fork_calls{},fork_bytes{};
    constexpr const char *fork_barrier_names[]{"scene-fork-before-encode-end","scene-fork-before-encode-boundary",
        "scene-fork-before-reader","scene-fork-before-snapshot","scene-fork-before-raster-rgb24",
        "scene-fork-before-raster","scene-fork-before-world","scene-fork-before-other"};
    static_assert(std::size(fork_barrier_names)==static_cast<unsigned>(SceneForkBarrier::count));
    std::array<std::uint64_t,std::size(fork_barrier_names)> fork_barriers{},fork_barrier_bytes{};
    constexpr const char *depth_event_names[]{"scene-authored-depth-deferred"};
    std::array<std::uint64_t,std::size(depth_event_names)> depth_calls{},depth_pixels{};
    std::uint64_t binding_creates=0, binding_hits=0, render_passes=0, batched_ops=0, draw_calls=0, joined_runs=0;
    std::uint64_t backdrop_copies=0, backdrop_bytes=0;
    std::uint64_t depth_only_copies=0, skipped_color_bytes=0;
    std::uint64_t snapshot_groups=0, snapshot_shapes=0;
    std::uint64_t field_groups=0,field_shapes=0,field_elided_bytes=0;
    SceneBindings bindings;
    // The proven writer is the next color operation within this encode.
    // Hold its group until then, even if an intervening operation aborts.
    std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&at1VkDescriptorSetRelease)>
        fork_alpha_group(nullptr,&at1VkDescriptorSetRelease);
    auto &source_bindings=source_scene_bindings();
    source_bindings.begin_source(LV.render_gen);
    const auto prepare_raster=[&] {
        ensure_source_raster_upload();source_bindings.begin_source(LV.render_gen);
    };
    FieldBatch field;
    const auto image_source=[&](const std::uint32_t *setup) -> const native_image::Texture & {
        const auto address=reinterpret_cast<std::uintptr_t>(setup);
        const auto begin=reinterpret_cast<std::uintptr_t>(LV.setups.data());
        if(address>=begin && address<begin+LV.setups.size()*4) {
            const auto index=(address-begin)/(kHwSetup*4);
            if(index<LV.material_sources.size())
                if(const auto *image=std::get_if<native_image::TextureLease>(&LV.material_sources[index]))
                    return **image;
        }
        throw std::runtime_error("Textured native draw has no owned image or surface");
    };
    const auto texture_setup=[](const Run &run) {
        if (run.first_vertex>=LV.vertices.size())
            throw std::runtime_error("Native draw has no resource source");
        const auto si=LV.vertices[run.first_vertex].si&0x3fffffffu;
        if (std::size_t(si)*kHwSetup+kHwSetup>LV.setups.size())
            throw std::runtime_error("Native material descriptor is out of range");
        return std::pair{si,LV.setups.data()+std::size_t(si)*kHwSetup};
    };
    const auto same_planes=[](const auto &x,const auto &y) {
        return x.key()==y.key() && x.color_format==y.color_format && x.depth_format==y.depth_format && x.logical_w==y.logical_w && x.logical_h==y.logical_h &&
            x.width==y.width && x.height==y.height && x.scale==y.scale && x.x_projection==y.x_projection &&
            x.color==y.color && x.depth==y.depth;
    };
    constexpr unsigned max_group_ops=32;
    std::size_t snapshot_group_end=0;
    enum class ZCompare { snapshot, attachment, attachment_fused, live_integer };
    const auto comparison_look=[](Look look,ZCompare compare) {
        look.live_exact_depth=compare==ZCompare::live_integer;
        look.hardware_z=compare==ZCompare::attachment || compare==ZCompare::attachment_fused;
        return look;
    };
    const LOp *compare_group=nullptr;
    std::array<ZCompare,max_group_ops> z_compare{};
    // Only entries in the selected live comparison group are read.
    std::array<RasterPipelines,max_group_ops> live_depth_pipelines{};
    const auto first=LV.cursor;
    std::size_t required_end{};
    while (LV.cursor < LV.ops.size() && LV.ops[LV.cursor].after <= upto) {
        const auto *next=&LV.ops[LV.cursor];
        // A copy and its prepared consumer share transient depth/field
        // operands. A COW replacement may still own the preceding alpha.
        // Submit these groups intact before an independent output can draw.
        if(bounded && LV.cursor!=first && LV.cursor>=required_end && LV.cursor>=snapshot_group_end &&
           (!compare_group || compare_group<next) && (!field.first || field.first<next) &&
           !fork_alpha_group && Clock::now()>=deadline)break;
        if (!enc && !scene_has_logical_prefix(upto)) break;
        const LOp &op = LV.ops[LV.cursor++];
        if (op.after!=LV.frozen_frontier) {
            // Frozen decodes belong to the original primitive batch even
            // when neighboring scene markers share a command encoder.
            frozen_sources.clear();
            LV.frozen_frontier=op.after;
        }
        if (op.kind!=LOp::World && op.kind!=LOp::Authored && op.kind!=LOp::WorldUv && op.kind!=LOp::LayoutCut && op.kind!=LOp::Absorbed &&
            op.kind!=LOp::VisualResolve) {
            close_world(); check_world();
        }
        if (op.g) switch (op.kind) {
        case LOp::SceneFork:
            // Color COW transfers the recipe only if its physical depth
            // owner is unchanged. Equal revision numbers alone prove nothing.
            if (op.g->depth_owner!=op.src->depth_owner) break;
            op.g->motion=std::move(op.src->motion);
            op.g->pending_visual=op.src->pending_visual;
            op.g->published_scene=op.src->published_scene;
            if ((op.g->visual_dirty=std::exchange(op.src->visual_dirty,false))) {
                // Ordered source reads of the old generation precede its fork.
                // Subsequent reads name this new color at the same Z frontier.
                auto &banks=op.g->depth_owner->pending_banks;
                std::replace(banks.begin(),banks.end(),op.src,op.g);
            }
            op.g->motion_clean_color=op.src->motion_clean_color;
            op.g->motion_alpha_from_mover=op.src->motion_alpha_from_mover;
            op.g->motion_refusal=op.src->motion_refusal;
            op.g->motion_reseeded=std::exchange(op.src->motion_reseeded,0u);
            op.g->motion_no_history=std::exchange(op.src->motion_no_history,0u);
            op.g->motion_prefix_audit=std::exchange(op.src->motion_prefix_audit,{});
            op.src->motion.reset();
            break;
        default: break;
        }
        if (op.g && op.g->motion && op.g->depth_owner &&
            op.g->motion->depth_revision!=op.g->depth_owner->motion_revision &&
            (op.kind==LOp::World || op.kind==LOp::Authored || op.kind==LOp::Draw || op.kind==LOp::SceneCanvas)) {
            op.g->motion_refusal="shared-depth-intervening-write";
            op.g->motion.reset();
        }
        if (op.snapshot_consumer_distance) {
            required_end=std::max(required_end,LV.cursor+op.snapshot_consumer_distance);
            const auto &consumer=LV.ops[LV.cursor-1+op.snapshot_consumer_distance];
            if (retains_raster_draw(consumer)) {
                // The retained draw takes its destination snapshot against
                // the target it actually paints. Materializing the growing
                // prefix here would replay it once per feedback primitive.
                if (op.kind==LOp::SourceCopy) retain_source_copy(*op.g->motion->native,op);
                continue;
            }
        }
        if (op.g && (op.kind==LOp::World ||
            op.kind==LOp::Authored || op.kind==LOp::SurfaceResize ||
            op.kind==LOp::SurfaceRestore)) {
            op.g->backdrop_pixels={};
            if(op.g->depth_owner && (op.kind!=LOp::SurfaceResize || op.resize_depth) &&
               (op.kind!=LOp::SurfaceRestore || op.surface_layout.depth))
                op.g->depth_owner->backdrop_depth_clear=false;
        }
        if (LV.applied_raster.surface && op.kind!=LOp::VisualResolve && op.kind!=LOp::Absorbed) {
            const bool logical_clear=op.kind==LOp::Draw && op.motion_clear && !LV.applied_raster.scene;
            if (op.g!=LV.applied_raster.surface || (!logical_clear && !retains_raster_draw(op)))
                LV.applied_raster={};
        }
        const auto resolve=[&](Gen *surface) {
            if(surface && surface->visual_dirty) {
                close_world();check_world();materialize_visual_surface(enc,*surface,op.kind==LOp::VisualResolve);
            }
        };
        const auto resolve_depth=[&](Gen *surface) {
            if (surface && surface->depth_owner && !surface->depth_owner->pending_banks.empty()) {
                close_world();check_world();materialize_shared_depth(enc,*surface->depth_owner);
            }
        };
        if(op.src && op.src!=op.g && op.kind!=LOp::SceneFork && op.kind!=LOp::SurfaceResize)resolve(op.src);
        if(op.g && (op.kind==LOp::Copy || op.kind==LOp::SourceCopy || op.kind==LOp::VisualResolve))resolve(op.g);
        bool authored_depth=op.surface_layout.depth;
        switch (op.kind) {
        case LOp::LayoutCut:
            op.g->motion.reset();
            op.g->published_scene.reset();
            op.g->motion_clean_color={};
            break;
        case LOp::VisualResolve:
            if (op.read_shared_depth) resolve_depth(op.g);
            break;
        case LOp::Absorbed: break;
        case LOp::WorldUv:
            resolve_world_uv_value(op.world_uv);
            break;
        case LOp::Authored: {
            const auto &work=LV.authored[op.param];
            if (work.resident && work.motion) {
                auto &surface=*op.g;
                surface.requires_visual_scene=true;
                if (!surface.motion) {
                    close_world();check_world();
                    motion_begin_native(surface,op);
                    if (!motion_snapshot_seed(enc,surface)) throw std::runtime_error("Cannot retain authored surface dependency");
                }
                record_motion_authored(op,work);
                if (!surface.motion || !surface.motion->native) throw std::runtime_error("Authored visual owner unavailable");
                auto &scene=*surface.motion->native;
                scene.source_time_ns=std::max(scene.source_time_ns,work.motion->time_ns);
                surface.defer_visual(surface.motion->native);
                break;
            }
            resolve(op.g);
            resolve_depth(op.g);
            const auto record=work.record;
            using Recording=::at1::vulkan_scene::EffectRenderer::Recording;
            static_assert(kSceneAuthoredLimit<=::at1::vulkan_scene::EffectRenderer::max_recordings);
            std::array<const void *,kSceneAuthoredLimit> callbacks;
            std::array<const Recording *,kSceneAuthoredLimit> recordings;
            bool shares_scene_pass=bool(work.resident);
            const auto collect=[&](const SceneWork::AuthoredWork &entry,std::size_t i) {
                if (record) callbacks[i]=entry.owned.get();
                else {
                    recordings[i]=entry.resident.get();
                    shares_scene_pass &= entry.resident->shares_scene_pass();
                }
            };
            collect(work,0);
            std::size_t count=1;
            while (count<kSceneAuthoredLimit && LV.cursor<LV.ops.size()) {
                const auto &next=LV.ops[LV.cursor];
                if (next.kind!=LOp::Authored || next.after!=op.after || next.g!=op.g) break;
                if(next.motion_marked && !op.motion_marked)break;
                const auto &next_work=LV.authored[next.param];
                if (next_work.record!=record) break;
                authored_depth|=next.surface_layout.depth;
                collect(next_work,count++);
                ++LV.cursor;
            }
            auto &owner=*op.g->depth_owner;
            const SceneAuthoredDepth depth(owner,op.g->depth,unsigned(op.g->w),unsigned(op.g->h),authored_depth);
            const bool share=shares_scene_pass && (depth.exact_attachment() ||
                (depth.write==SceneAuthoredDepth::Write::none &&
                 world_pass.has_pass(enc,op.g->color,owner.integer,op.g->depth)));
            if (!share) close_world();
            if (op.motion_marked) motion_prefix_before_draw(enc,op,true,close_world);
            check_world();
            LV.encoded_work=true;
            depth.before(enc);
            const auto shared=share ? world_pass.open_effects(enc,op.g->color,owner.integer,op.g->depth,authored_depth) : nullptr;
            if (share && !shared) throw std::runtime_error("Cannot open shared native scene pass");
            const auto exact=share ? owner.integer : depth.exact_attachment();
            if (record) record(enc,std::span(callbacks).first(count));
            else if (!visual_effect_renderer().record_batch(enc,std::span(recordings).first(count),exact,shared))
                throw std::runtime_error("Resident authored draw failed");
            depth.after(enc);
            if (trace_copies && depth.write==SceneAuthoredDepth::Write::deferred) {
                ++depth_calls[0];
                depth_pixels[0]+=std::uint64_t(depth.width)*depth.height;
            }
            for (auto i=LV.cursor-count;i<LV.cursor;++i) {
                const auto &active=LV.ops[i];
                record_motion_authored(active,LV.authored[active.param]);
            }
            break;
        }
        case LOp::SourceCopy:
        case LOp::Copy: {  // source and destination reads own independent ordered snapshots
            if (!op.rect[2] || !op.rect[3]) break;
            if (op.copy_exact_depth) resolve_depth(op.g);
            LV.encoded_work=true;

            if (op.kind==LOp::SourceCopy && op.g->motion && op.g->motion->native) {
                retain_source_copy(*op.g->motion->native,op);
            }
            namespace batch = scene_snapshot_batch;
            const auto rect=[](const LOp &copy) {
                return batch::Rect{copy.rect[0],copy.rect[1],copy.rect[2],copy.rect[3]};
            };
            const auto emit_copy=[&](batch::Rect r, unsigned plane,bool with_depth=false) {
                const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::snapshot);
                const auto &depth=op.g->depth_owner;
                if (with_depth || plane==2) {
                    // A later member of a grouped color copy can also request Z.
                    resolve_depth(op.g);
                    depth->ensure_integer(enc,unsigned(op.g->w),unsigned(op.g->h),op.g->depth,r);
                }
                const auto from=plane==2 ? depth->integer : op.g->color;
                At1VkTexture to;
                if (plane==1) {
                    const char *failure=nullptr;
                    const auto *shadow=scene_shadow(*op.g,true,&failure);
                    if (!shadow) throw std::runtime_error(failure);
                    to=shadow->texture;
                } else if (plane==2) {
                    to=depth->snapshot_destination();
                } else {
                    // Retained Screen draws capture against their eventual
                    // output. Only a physical source read needs this image.
                    make_source_snapshot(*op.g);
                    to=op.g->source_snapshot;
                    if (!to) throw std::runtime_error("Native source snapshot allocation failed");
                }
                copy_snapshot_box(enc,r,from,to,with_depth ? depth->integer : nullptr,with_depth ? depth->snapshot_destination() : nullptr);
                if (trace_copies) {
                    ++copy_count[plane]; copy_bytes[plane]+=r.area()*4;
                    if (with_depth) { ++copy_count[2]; copy_bytes[2]+=r.area()*4; }
                }
            };
            // Only adjacent (Copy, Draw) pairs at the same native command
            // frontier. Destination taps use frag coord. A later snapshot
            // may precede earlier draws if they cannot change its sampled
            // pixels on that plane. Draw order stays the same.
            const auto begin=LV.cursor-1;
            unsigned count=1;
            field.reset();
            const auto &g=*op.g;
            const auto shape=[&](std::size_t at,bool composed_only=true,const Gen *source=nullptr) -> const Run* {
                const auto &copy=LV.ops[at], &draw=LV.ops[at+1];
                if (draw.src!=source) return nullptr;
                // Within a run of read-only Z tests only the destination color changes.
                // A different physical bank can supply the same source for every draw.
                if (source && (source->visual_dirty || !source->color || source->color==g.color ||
                    source->color_resource==g.color_resource || draw.src_frozen ||
                    draw.initialize_replaced_color || draw.reads_fork_alpha)) return nullptr;
                if (copy.kind!=LOp::Copy || (composed_only && !source && !copy.snapshot_shape) || copy.g!=op.g || copy.after!=op.after ||
                    draw.kind!=LOp::Draw || draw.g!=op.g || draw.after!=op.after || draw.run_count!=1 ||
                    !draw.destination_snapshot || draw.clear || draw.clear_color || draw.clear_depth ||
                    draw.motion_seed || draw.motion_reset_color || draw.motion_reset_z || draw.sampled_color ||
                    !same_planes(draw.surface_layout,op.surface_layout)) return nullptr;
                if (at!=begin && draw.motion_marked && !LV.ops[begin+1].motion_marked &&
                    (!g.motion || !g.motion->native || g.motion->depth_revision!=g.depth_owner->motion_revision)) return nullptr;
                const auto &run=LV.runs[draw.run_first];
                const bool one_shape=run.shapes==1 && (run.vertices==3 || (composed_only && run.vertices==6));
                return run.look.native_compose && one_shape ? &run : nullptr;
            };
            // A read-only integer depth owner can serve multiple ordered
            // draws directly, including overlapping attachment blends.
            // With no destination texture taps, overlap cannot require a
            // copy or a render-pass break.
            const auto reads_live_depth=[&](std::size_t at) {
                const auto *run=shape(at,true,LV.ops[begin+1].src);
                const auto &copy=LV.ops[at];
                return run && !run->look.zwrite && !run->look.two_pass &&
                    copy.copy_exact_depth && !copy.copy_color;
            };
            if (op.kind==LOp::Copy && LV.ops.size()-begin>=4 &&
                op.surface_layout.valid() && reads_live_depth(begin)) {
                for (auto at=begin+2; count<max_group_ops && at+1<LV.ops.size() && reads_live_depth(at); at+=2)
                    ++count;
            }
            const bool shared_live_depth=count>1;
            if (!shared_live_depth && op.kind==LOp::Copy && LV.ops.size()-begin>=4) {
                const auto footprint=[&](const LOp &copy,const Run &run) {
                    batch::Footprint f{rect(copy),{},run.vertices==3 && g.w<=16384 && g.h<=16384};
                    if (!f.inside) return f; // Rectangles use their conservative copy rectangle.
                    for (unsigned i=0;i<3;++i) {
                        const auto &v=LV.vertices[run.first_vertex+i];
                        const double x=double(v.x)*g.w/g.logical_w, y=double(v.y)*g.h/g.logical_h;
                        f.xy[i]={x,y};
                        f.inside &= x>batch::raster_pad && x<g.w-batch::raster_pad &&
                            y>batch::raster_pad && y<g.h-batch::raster_pad &&
                            (run.look.sloped_depth || (v.z>=0.0f && v.z<=1.0f));
                    }
                    return f;
                };
                if (const auto *first=shape(begin); first && op.surface_layout.valid()) {
                    struct Writer {
                        batch::Footprint footprint;
                        unsigned planes;
                    };
                    const auto writer=[&](const LOp &copy,const Run &run) {
                        const auto &look=run.look;
                        return Writer{footprint(copy,run),
                            (look.mask ? batch::color : 0u) |
                            (look.zwrite ? batch::depth : 0u)};
                    };
                    std::array<Writer,max_group_ops> writers{};
                    writers[0]=writer(op,*first);
                    for (auto at=begin+2; count<max_group_ops && at+1<LV.ops.size(); at+=2) {
                        const auto *run=shape(at);
                        if (!run) break;
                        const auto &copy=LV.ops[at];
                        const auto next=writer(copy,*run);
                        const unsigned reads=(copy.copy_color ? batch::color : 0u) |
                            (copy.copy_exact_depth ? batch::depth : 0u);
                        if (!std::all_of(writers.begin(),writers.begin()+count,[&](const auto &prior) {
                            return !(prior.planes & reads) || batch::disjoint(prior.footprint,next.footprint);
                        })) break;
                        (void)texture_setup(*run);
                        writers[count++]=next;
                    }
                }
                // Dependent triangles still need the old frontiers. Capture
                // their source fragments first, then resolve them in order.
                if (count<field_batch_max-1 && op.surface_layout.valid()) {
                    FieldMetadata meta{};
                    batch::Rect bounds{};
                    unsigned members=0,admitted=0;
                    std::uint64_t pixels=0,admitted_pixels=0;
                    batch::Rect admitted_bounds{};
                    for (auto at=begin; members<field_batch_max && at+1<LV.ops.size();at+=2) {
                        const auto *run=shape(at,false);
                        if (!run || LV.ops[at+1].initialize_replaced_color) break;
                        const auto &copy=LV.ops[at];
                        const auto *s=texture_setup(*run).second;
                        if (!copy.copy_color || !copy.copy_exact_depth || !field_capture_material(*run,s)) break;
                        const auto r=rect(copy);
                        if (!r.area() || r.area()>field_sample_bytes/8-pixels) break;
                        auto *words=meta.data()+8+8*members;
                        words[0]=r.x; words[1]=r.y; words[2]=r.w; words[3]=r.h;
                        words[4]=static_cast<std::uint32_t>(pixels);
                        ++members;
                        pixels+=r.area(); bounds=batch::unite(bounds,r);
                        // Bound resolve scan work and never inflate traffic.
                        if (members>=std::max(4u,count+2u) && bounds.area()<=pixels && bounds.area()*members<=pixels*8u) {
                            admitted=members; admitted_pixels=pixels; admitted_bounds=bounds;
                        }
                    }
                    if (admitted) {
                        meta[0]=admitted;
                        meta[4]=admitted_bounds.x; meta[5]=admitted_bounds.y;
                        meta[6]=admitted_bounds.w; meta[7]=admitted_bounds.h;
                        if (!g_gpu.field_ordered) {
                            field.metadata=source_field_metadata_groups().bind(meta);
                            if (!field.metadata)throw std::runtime_error("Cannot bind native field metadata");
                        }
                        field.first=&LV.ops[begin+1];
                        field.bounds=admitted_bounds; field.sample_count=admitted_pixels;
                        count=admitted;
                    }
                }
            }
            compare_group=nullptr;
            z_compare.fill(ZCompare::snapshot);
            // Prepare the pipeline before omitting the Z copy. The draw must
            // use this same pipeline with the one-color attachment layout.
            const auto prepare_live_depth=[&](unsigned index,const Run &run) {
                const auto look=comparison_look(run.look,ZCompare::live_integer);
                const auto pipelines=prepare_raster_pipelines(look);
                if (!pipelines.complete(look)) throw std::runtime_error("Native live integer depth pipeline unavailable (frame="+
                    std::to_string(tail_trace::source_frame)+", command="+std::to_string(op.after)+
                    ", color="+std::to_string(op.surface_layout.color_resource)+")");
                live_depth_pipelines[index]=pipelines;
                z_compare[index]=ZCompare::live_integer;
            };
            if (shared_live_depth) {
                const Run *previous=nullptr;
                scene_snapshot_batch::Rect region{};
                for (unsigned i=0;i<count;++i) {
                    const auto &run=LV.runs[LV.ops[begin+2*i+1].run_first];
                    region=scene_snapshot_batch::unite(region,rect(LV.ops[begin+2*i]));
                    if (previous && previous->look==run.look) {
                        live_depth_pipelines[i]=live_depth_pipelines[i-1];
                        z_compare[i]=ZCompare::live_integer;
                    } else {
                        prepare_live_depth(i,run);
                    }
                    previous=&run;
                }
                auto &owner=*g.depth_owner;
                owner.ensure_integer(enc,unsigned(g.w),unsigned(g.h),g.depth,
                    owner.authority==DepthAuthority::raster ? region : scene_snapshot_batch::Rect{});
                compare_group=&LV.ops[begin+1];
            } else if (!field.first && op.kind==LOp::Copy && op.copy_exact_depth && op.g->depth_owner->exact_float_view) {
                auto destination_bound=op.g->depth_owner->raw_upper_bound();
                for (unsigned i=0;i<count && begin+2*i+1<LV.ops.size();++i) {
                    const auto &copy=LV.ops[begin+2*i], &draw=LV.ops[begin+2*i+1];
                    if (draw.kind!=LOp::Draw || draw.g!=op.g || draw.after!=op.after ||
                        !draw.destination_snapshot || draw.clear || draw.clear_color || draw.clear_depth ||
                        draw.run_count!=1) break;
                    const auto &run=LV.runs[draw.run_first];
                    if (copy.copy_exact_depth && flat_attachment_compare(run,true,destination_bound)) {
                        // The canonical D32 value orders every integer up to
                        // 0xffffff exactly. Narrow targets fit their mask;
                        // wide targets need a candidate below the ceiling.
                        auto candidate=comparison_look(run.look,ZCompare::attachment);
                        if (run.snapshot_afail==2) {
                            candidate.fused_afail=true;
                            candidate.two_pass=false;
                            pipeline_for(candidate,false);
                            z_compare[i]=ZCompare::attachment_fused;
                        } else {
                            pipeline_for(candidate,false);
                            if (candidate.two_pass) pipeline_for(candidate,true);
                            z_compare[i]=ZCompare::attachment;
                        }
                        compare_group=&LV.ops[begin+1];
                    }
                    // A preceding grouped member may revoke the proof. Do
                    // not elide later copies in that group in that case.
                    if (run.look.zwrite && !run.look.sloped_depth) break;
                    if (run.look.zwrite || run.look.two_pass)
                        destination_bound=std::max(destination_bound,screen_depth_upper_bound(texture_setup(run).second));
                }
            }
            if (count==1 && !field.first && op.kind==LOp::Copy && op.copy_exact_depth &&
                z_compare[0]==ZCompare::snapshot && begin+1<LV.ops.size()) {
                const auto &draw=LV.ops[begin+1];
                if (draw.kind==LOp::Draw && draw.g==op.g && draw.after==op.after && draw.run_count==1 &&
                    draw.destination_snapshot && !draw.clear && !draw.clear_color && !draw.clear_depth) {
                    const auto &run=LV.runs[draw.run_first];
                    auto &owner=*draw.g->depth_owner;
                    // The RGB snapshot remains ordered independently of the read-only Z comparison.
                    const bool read_only=!run.look.zwrite && !run.look.two_pass;
                    // GEQUAL with a zero candidate accepts only raw zero if
                    // the owner certifies the compared range. An identical
                    // integer write may still have to reset fractional D32.
                    if (run.shapes==1 && (read_only ||
                        (!op.copy_color && run.flat_zero_depth && owner.raw_fits_mask(texture_setup(run).second[23])))) {
                        prepare_live_depth(0,run);
                        owner.ensure_integer(enc,unsigned(draw.g->w),unsigned(draw.g->h),draw.g->depth,
                            read_only && owner.authority==DepthAuthority::raster ? rect(op) : scene_snapshot_batch::Rect{});
                        compare_group=&draw;
                    }
                }
            }
            const auto needed=[&](std::size_t at,unsigned plane) {
                const auto &copy=LV.ops[at];
                return plane==1 ? copy.copy_color : copy.copy_exact_depth && z_compare[(at-begin)/2]==ZCompare::snapshot;
            };
            if (snapshot_census && op.kind==LOp::Copy) for (unsigned i=0;i<count;++i) {
                const auto at=begin+2*i;
                const auto &copy=LV.ops[at];
                const unsigned planes=unsigned(needed(at,1)) | (unsigned(needed(at,2))<<1);
                if (at+1==LV.ops.size()) { ++snapshot_census->unpaired; continue; }
                const auto &draw=LV.ops[at+1];
                if (draw.kind!=LOp::Draw || draw.g!=copy.g || draw.after!=copy.after || draw.run_count!=1) {
                    ++snapshot_census->unpaired; continue;
                }
                const auto &run=LV.runs[draw.run_first];
                const auto *s=texture_setup(run).second;
                const auto vertices=std::span(LV.vertices).subspan(run.first_vertex,run.vertices);
                const bool flat=!vertices.empty() && std::ranges::all_of(vertices,
                    [&](const auto &v) { return v.z==vertices.front().z; });
                snapshot_census->add(copy,draw,run,s,flat,planes,unsigned(z_compare[i]));
            }
            // A frozen Screen chart samples its own earlier color plane.
            // Hoist reads only while no preceding draw could have written
            // the requested texels. The draws retain their original order.
            if(op.kind==LOp::SourceCopy && !op.g->motion && LV.ops.size()-begin>=4) {
                std::array<batch::Rect,max_group_ops> reads,writes;
                unsigned members=0;
                for(auto at=begin;members<max_group_ops && at+1<LV.ops.size();at+=2) {
                    const auto &copy=LV.ops[at], &draw=LV.ops[at+1];
                    if(copy.kind!=LOp::SourceCopy || copy.snapshot_consumer_distance!=1 ||
                       copy.g!=op.g || copy.after!=op.after || draw.kind!=LOp::Draw || draw.after!=op.after ||
                       draw.g!=op.g || draw.src!=op.g || !draw.src_frozen || draw.run_count!=1 ||
                       draw.clear || draw.clear_color || draw.clear_depth || draw.motion_marked ||
                       draw.motion_clear || draw.motion_seed || draw.motion_reset_color || draw.motion_reset_z ||
                       draw.destination_snapshot || draw.initialize_replaced_color || !rect(draw).area() ||
                       !same_planes(draw.surface_layout,op.surface_layout))break;
                    const auto read=rect(copy);
                    if(std::ranges::any_of(std::span(writes).first(members),[&](batch::Rect write) {
                        return batch::snapshot_conflict(write,batch::color,read,batch::color);
                    }))break;
                    reads[members]=read;
                    writes[members++]=rect(draw);
                }
                // An additional consumer without its own source event can
                // require a decoded continuation of the last frozen image.
                for(auto at=begin+2*members;members>1 && at<LV.ops.size() && LV.ops[at].after==op.after;++at) {
                    const auto &next=LV.ops[at];
                    if(next.kind==LOp::SourceCopy && next.g==op.g)break;
                    if(next.kind==LOp::Draw && next.src==op.g && next.src_frozen)members=0;
                }
                if(members>1) {
                    snapshot_group_end=begin+2*members;
                    batch::emit_copy_regions(std::span(reads).first(members),[&](batch::Rect read){emit_copy(read,0);});
                    if(trace_copies){++snapshot_groups;snapshot_shapes+=members;}
                    // Every admitted chart samples the frozen surface directly.
                    frozen_sources.erase(op.g->id);
                    break;
                }
            }
            if (field.first) {
                snapshot_group_end=begin+2*count;
                if (!g_gpu.field_ordered)
                    at1VkEncoderClearBuffer(enc,g_gpu.field_samples,0,field.sample_count*sizeof(std::uint32_t));
                if (trace_copies) {
                    ++field_groups; field_shapes+=count;
                    field_elided_bytes+=field.sample_count*8;
                }
            } else if (shared_live_depth) {
                snapshot_group_end=begin+2*count;
            } else if (count>1) {
                if (trace_copies) { ++snapshot_groups; snapshot_shapes+=count; }
                snapshot_group_end=begin+2*count;
                for (unsigned plane=1;plane<=2;++plane) {
                    std::array<batch::Rect,max_group_ops> regions;
                    unsigned region_count=0;
                    for (auto at=begin;at<snapshot_group_end;at+=2)
                        if (needed(at,plane)) regions[region_count++]=rect(LV.ops[at]);
                    batch::emit_copy_regions(std::span(regions).first(region_count),[&](batch::Rect box) {
                        emit_copy(box,plane);
                    });
                }
            } else {
                const bool color=op.kind==LOp::SourceCopy || op.copy_color;
                const bool exact=needed(begin,2);
                if (color) emit_copy(rect(op),op.kind==LOp::SourceCopy ? 0u : 1u,exact);
                else if (exact) emit_copy(rect(op),2u);
            }
            if (trace_copies) for (unsigned i=0;i<count;++i) {
                const auto &copy=LV.ops[begin+2*i];
                if (copy.kind==LOp::Copy && !copy.copy_color) {
                    ++depth_only_copies;
                    skipped_color_bytes+=rect(copy).area()*4;
                }
            }
            if (op.kind==LOp::SourceCopy) {
                auto &frozen=frozen_sources[op.g->id];
                frozen.clear();
                for(auto at=LV.cursor;at<LV.ops.size() && LV.ops[at].after==op.after;++at) {
                    const auto &next=LV.ops[at];
                    if(next.kind==LOp::SourceCopy && next.g==op.g) break;
                    if(next.kind!=LOp::Draw || next.src!=op.g || !next.src_frozen) continue;
                    for(unsigned ri=0;ri<next.run_count;++ri) {
                        const auto &run=LV.runs[next.run_first+ri];
                        const auto si=LV.vertices.at(run.first_vertex).si&0x3fffffffu;
                        if(std::size_t(si)*kHwSetup+kHwSetup>LV.setups.size())
                            throw std::runtime_error("Frozen native source descriptor is out of range");
                        const auto *setup=LV.setups.data()+std::size_t(si)*kHwSetup;
                        if(!source_needs_decode(setup,run.look.scene_rgba8) || frozen.contains(si)) continue;
                        frozen.emplace(si,native_texture_decoder.acquire(image_source(setup)));
                    }
                }
            }
            break;
        }
        case LOp::SceneCanvas: {

            auto &surface=*op.g;
            // A native label can precede every world draw. Its visibility
            // event still belongs to the persistent display composition.
            // Color-only offscreen producers keep their direct resource write.
            if(op.canvas_owner && surface.depth_owner && surface.depth) {
                surface.requires_visual_scene=true;
                if(!surface.motion) {
                    motion_begin_native(surface,op);
                    if(!motion_snapshot_seed(enc,surface,SeedRole::color_continuation))
                        throw std::runtime_error("cannot retain native canvas surface dependency");
                }
            }
            bool reuse=false;
            const auto capture=retain_scene_canvas(op,scene_data,reuse);
            if (capture) {
                surface.defer_visual(surface.motion->native);
                if (reuse)break;
            } else {
                // Only direct ink writes this physical color bank. Capturing
                // or appending retained ink leaves the backdrop and shared Z
                // intact until an actual reader materializes the composition.
                resolve(&surface);
                surface.backdrop_pixels={};
            }

            At1VkComputeDispatch dispatch{};
            dispatch.pipeline=capture ? g_gpu.canvas_capture : g_gpu.scene_canvas;
            dispatch.sets[0]={scene_data.descriptors,1,&op.param};
            dispatch.sets[1]={op.canvas_group,0,nullptr};
            if(capture) dispatch.sets[2]={capture->capture,0,nullptr};
            dispatch.workgroups[0]=(op.rect[2]+7)/8;
            dispatch.workgroups[1]=(op.rect[3]+7)/8;
            dispatch.workgroups[2]=1;
            LV.encoded_work=true;
            const At1VkComputeUse uses[]{
                {.buffer=scene_data.params}, {.buffer=scene_data.data}, {.buffer=scene_data.cache},
                {.image=capture ? nullptr : surface.color,.writable=true},
                {.image=capture ? capture->texture : nullptr,.writable=true}};
            at1VkEncoderDispatch(enc,&dispatch,1,uses,std::size(uses));
            break;
        }
        case LOp::SurfaceResize: {
            const auto replaced=resize_replacement(std::span(LV.ops).subspan(LV.cursor),upto,op);
            if (replaced.writer && ((replaced.color && op.src) || (replaced.depth && op.resize_depth)))
                required_end=std::max(required_end,std::size_t(replaced.writer-LV.ops.data())+1);
            const bool retained=op.src && op.src->color==op.g->color;
            auto *color=replaced.color || retained ? nullptr : op.src;
            auto *source=replaced.depth ? nullptr : op.resize_depth;
            // Keep a deferred producer if either remaining transfer needs it
            // or an independent immutable color/shared-depth reader owns it.
            const auto consume=[&](Gen *old,bool required) {
                if(old && (required || !old->sealed_color.expired() || old->depth_owner.use_count()>1))
                    resolve(old);
            };
            consume(op.src,color || (retained && !replaced.color) || (source && source==op.src));
            if(op.resize_depth!=op.src)consume(op.resize_depth,source!=nullptr);
            resolve_depth(source);
            if(!color && !source)break;
            LV.encoded_work=true;
            const auto chart=[](const Gen &g) {
                return SurfaceResampler::Chart{std::uint32_t(g.w),std::uint32_t(g.h),g.x_scale};
            };
            if (source && !source->depth_owner->independent_writes.empty())
                source->depth_owner->ensure_integer(enc,source->w,source->h,source->depth);
            surface_resampler.draw(LV.ctx.device,enc,
                {color ? color->color : nullptr,source ? source->depth_owner->integer : nullptr,source ? source->depth : nullptr},
                chart(color ? *color : *source),
                {color ? op.g->color : nullptr,source ? op.g->depth_owner->integer : nullptr,source ? op.g->depth : nullptr},
                chart(*op.g),source ? chart(*source) : chart(*color));
            if(source) {
                auto &z=*op.g->depth_owner;
                const auto &from=*source->depth_owner;
                z.adopt_copied_depth(from);
                z.reset_dirty_integer(); // The resampled extent has different coordinates.
            }
            break;
        }
        case LOp::SurfaceRgb24: {
            auto &g=*op.g;
            auto &prior=g.backdrop_pixels;
            const auto &words=op.rgb24;
            const auto clear=has_clear_only(g) ? std::optional{g.pending_visual->clear} : std::nullopt;
            const bool depth_ready=clear && g.depth_owner->backdrop_depth_clear &&
                g.depth_owner->pending_banks.size()==unsigned(g.pending_visual->uses_shared_source_depth());
            // The import replaces the ordered color owner, not just its pixels.
            // Earlier queued commands can have created a new tape after the
            // admission-time reset in scene_surface_rgb24(). A later Canvas
            // must seed from the imported image, never append to that stale tape.
            const auto replace_owner=[&] {
                g.motion.reset();
                g.pending_visual.reset();
                g.published_scene.reset();
                g.discard_deferred();
                g.requires_visual_scene=false;
                g.motion_clean_color={};
                g.motion_refusal="native-rgb24-write";
            };
            if (words && depth_ready && prior.words.lock()==words && prior.x_scale==g.x_scale &&
                prior.surround==op.rgb24_surround && prior.clear==*clear) {
                replace_owner();
                break;
            }
            // A raw RGB image can discard fragments outside its chart and both
            // import programs mask alpha. The attachment clear supplies those
            // lanes directly when the shared depth already contains its clear.
            if (depth_ready) g.discard_deferred();
            else resolve(&g);
            prior={};
            if(words && clear)prior={words,g.x_scale,op.rgb24_surround,*clear};
            const auto color_clear=depth_ready ? clear : std::nullopt;
            LV.encoded_work=true;
            const SurfaceResampler::Chart target{std::uint32_t(op.g->w),std::uint32_t(op.g->h),op.g->x_scale};
            if(const auto &raster=op.rgb24_raster) {
                if(raster->color==op.g->color)throw std::logic_error("Captured color aliases the menu target");
                if(op.rgb24_grid==::at1::display_resources::RasterGrid::guest) {
                    const ::at1::backdrop::CaptureChart chart{raster->width,raster->height,raster->scale,raster->x_scale};
                    surface_resampler.rgb24(LV.ctx.device,enc,op.g->color,target,
                        {raster->logical_w,raster->logical_h,nullptr,raster->color,raster->rgb_binding},
                        op.rgb24_surround,color_clear,chart);
                } else {
                    surface_resampler.copy_rgb(LV.ctx.device,enc,raster->color,
                        raster->x_scale,raster->rgb_binding,op.g->color,target,color_clear);
                }
            } else {
                const auto width=op.surface_layout.logical_w,height=op.surface_layout.logical_h;
                const auto source=native_texture_decoder.acquire_rgb_surface(width,height,::at1::hd::BlockPayload(words));
                surface_resampler.rgb24(LV.ctx.device,enc,op.g->color,target,
                    {width,height,source->rgb_words,source->texture,source->rgb_binding},op.rgb24_surround,color_clear);
            }
            replace_owner();
            break;
        }
        case LOp::SurfaceRestore:
            restore_saved_planes(enc,*op.g,op.surface_layout.color,op.surface_layout.depth);
            break;
        case LOp::SceneFork: {

            // A deferred image is an owned composition, so its color COW
            // transfers that owner without painting or copying source pixels.
            if(op.g->visual_dirty && op.g->pending_visual)break;
            auto [initialize,barrier,inherit_alpha]=fork_replacement(std::span(LV.ops).subspan(LV.cursor),upto,*op.g);
            if(!initialize || inherit_alpha)resolve(op.src);
            if (inherit_alpha) {
                prepare_raster();
                const auto look=fork_alpha_look();
                if (op.src->color!=op.g->color && pipeline_for(look,false)) {
                    const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::material_bind);
                    fork_alpha_group.reset(create_fork_alpha_group(op.g->raster_view_offset,op.src->color));
                }
                if (fork_alpha_group) initialize->reads_fork_alpha=true;
                else initialize=nullptr;
            }
            const auto pixels=std::uint64_t(op.g->w)*op.g->h;
            if (trace_copies) {
                const auto reason=initialize ? (inherit_alpha ? ct24_elided_event : dead_color_event) :
                    static_cast<unsigned>(op.fork_reason);
                ++fork_calls[reason];fork_bytes[reason]+=pixels*4;
                if (!initialize) {
                    const auto stop=static_cast<unsigned>(scene_fork_barrier(barrier,upto,*op.g));
                    ++fork_barriers[stop];fork_barrier_bytes[stop]+=pixels*4;
                }
            }
            if (initialize) {
                required_end=std::max(required_end,std::size_t(initialize-LV.ops.data())+1);
                initialize->initialize_replaced_color=true;
                break;
            }
            op.g->backdrop_pixels={};
            auto from = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
            auto to = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = op.src->color;
            to.texture = op.g->color;
            const At1VkExtent3D size = {static_cast<std::uint32_t>(op.g->w),static_cast<std::uint32_t>(op.g->h),1};
            LV.encoded_work=true;
            at1VkEncoderCopyTextureToTexture(enc,&from,&to,&size);
            op.g->discard_deferred();
            if (trace_copies) {
                ++copy_count[5];
                copy_bytes[5] += pixels*4;
            }
            break;
        }
        case LOp::SceneSeal: {

            publish_visual_scene(op);
            break;
        }
        case LOp::World: {
            auto &g=*op.g;
            g.requires_visual_scene=true;
            auto &node=*op.world;
            auto &material=*node.material;
            if(!material.native_image && !material.replacement && source_needs_decode(material.setup.data(),false)) {
                throw std::runtime_error("World material has no owned image");
            }
            {
                motion_prefix_before_draw(enc,op,true,close_world);
                check_world();
            }
            if (!g.motion) {
                close_world();check_world();
                motion_begin_native(g,op);
                if (!motion_snapshot_seed(enc,g)) throw std::runtime_error("Cannot retain native surface resource");
            }
            if (!g.motion || !g.motion->native) {
                throw std::runtime_error("World visual owner unavailable");
            }
            if (!motion_write(op,op.surface_layout.depth) || !g.motion || !g.motion->native)
                throw std::runtime_error("World owner lost its ordered resource dependency");
            motion_mark_written(op);
            auto &frame=*g.motion->native;
            frame.authored_depth_actions=true;
            frame.actions.emplace_back(std::shared_ptr<const WorldInstance>(op.world));frame.actions_changed();
            for (const auto &state:{node.source.object.visual,node.source.object.placement_visual}) {
                if(!state)continue;
                frame.source_time_ns=std::max(frame.source_time_ns,state->time.time_ns);
                visual_state::remember_camera(frame.camera_sources,*state);
            }
            frame.source_time_ns=std::max(frame.source_time_ns,node.source.object.source.camera.time.time_ns);
            g.defer_visual(g.motion->native);
            break;
        }
        case LOp::Draw: {
            Gen &g = *op.g;
            if (op.motion_clear) {
                g.discard_deferred();g.pending_visual.reset();
                if(!motion_write(op,op.surface_layout.depth))throw std::runtime_error("Stale visual clear");
                motion_mark_written(op);
                motion_begin_native(g,op);
                if (op.overwrite_canvas_bank) {
                    resolve_depth(&g);
                    // The CT24 writer covers the physical bank and both depth planes.
                    // A discrete scanout can retain that bank after the tape is replaced.
                    const auto &rgba=*op.motion_clear;
                    std::array<At1VkRenderPassColorAttachment,2> colors{
                        AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
                    auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                    const WorldAttachments target{g.color,g.depth_owner->integer,g.depth};
                    auto desc=target.pass(colors,z);
                    desc.label=sv("masked source clear");
                    colors[0].clearValue={rgba[0]/255.,rgba[1]/255.,rgba[2]/255.,rgba[3]/255.};
                    colors[0].loadOp=colors[1].loadOp=z.depthLoadOp=At1VkLoadOp_Clear;
                    z.depthClearValue=0;
                    const auto pass=at1VkEncoderBeginRenderPass(enc,&desc);
                    if (!pass) throw std::runtime_error("Cannot store uniform masked source clear");
                    at1VkRenderPassEnd(pass);
                    g.depth_owner->native_clear();
                    g.motion->native->source_depth_initialized=true;
                    g.backdrop_pixels={};
                    g.depth_owner->backdrop_depth_clear=true;
                    LV.encoded_work=true;
                    LV.applied_raster={enc,g,g.motion->native.get(),0};
                }
                g.defer_visual(g.motion->native);
                const ResourcePrefixStamp prefix{op.motion_epoch,op.picture_layout};
                g.motion_clean_color=prefix;g.depth_owner->motion_clean_z=prefix;g.motion_alpha_from_mover=false;
                break;
            } else if (retains_raster_draw(op)) {
                auto &scene=*g.motion->native;
                if (op.src && !scene.has_source_copy) throw std::runtime_error("Missing scene feedback dependency");
                if (!motion_write(op,op.surface_layout.depth)) throw std::runtime_error("Stale visual surface write");
                motion_mark_written(op);
                for (unsigned index=0;index<op.run_count;++index) {
                    const auto &run=LV.runs[op.run_first+index];
                    const auto [si,setup]=texture_setup(run);
                    // This op publishes a recipe. Only a physical or visual
                    // recorder that samples it needs the Vulkan image.
                    std::shared_ptr<DecodedTexture> texture;
                    if (run.look.scene_rgba8) {
                        const auto &image=std::get<std::shared_ptr<const ::at1::image::Data>>(LV.material_sources[si]);
                        texture=native_texture_decoder.prepare_replacement(image,replacement_requires_exact_alpha(setup));
                    } else if (source_needs_decode(setup,false)) texture=native_texture_decoder.prepare(image_source(setup));
                    const auto vertices=std::span(LV.vertices).subspan(run.first_vertex,run.vertices);
                    const bool destination=run.look.native_compose && !setup[51];
                    scene.hold_draw({run,0,std::move(texture),op.src!=nullptr,destination},setup,vertices);
                }
                g.defer_visual(g.motion->native);
                break;
            } else resolve(&g);
            g.backdrop_pixels={};
            // A physical resource writer replaces the previous publication.
            // Only a newly owned composition may be selected after this write.
            g.published_scene.reset();g.pending_visual.reset();g.discard_deferred();
            LV.encoded_work=true;
            prepare_raster();
            // Plan a bounded group of adjacent draws before beginning the
            // render pass. Copies, restores, clears and resource boundaries
            // stop the group. A following reader observes each earlier write
            // to its explicit color or depth resource.
            std::array<const LOp*,max_group_ops> ordered{&op};
            unsigned op_count=1,run_count=op.run_count;
            const auto shares_source=[&](const LOp &draw) {
                if (draw.destination_snapshot || draw.src!=op.src) return false;
                // The first draw resolved this external color before opening the
                // pass. Consecutive readers leave it untouched while writing g.
                return !draw.src || (!draw.src_frozen && !draw.reads_fork_alpha && !draw.initialize_replaced_color &&
                    !draw.sampled_color && !draw.src->visual_dirty && draw.src->color &&
                    draw.src->color!=g.color && draw.src->color_resource!=g.color_resource);
            };
            if (LV.cursor<snapshot_group_end) {
                // The Copy case already hoisted these proven snapshots.
                for (;LV.cursor<snapshot_group_end;LV.cursor+=2)
                    ordered[op_count++]=&LV.ops[LV.cursor+1];
                run_count=op_count; // one run per admitted pair
            } else if (!op.motion_seed && !op.motion_reset_color && !op.motion_reset_z && shares_source(op) &&
                       op.surface_layout.valid()) {
                // Compute target pages lazily; untextured/replacement runs do
                // not need a page walk at all.
                while (op_count<ordered.size() && LV.cursor<LV.ops.size()) {
                    const auto &next=LV.ops[LV.cursor];
                    if (next.kind!=LOp::Draw || next.after!=op.after || next.g!=op.g ||
                        next.clear || next.clear_color || next.clear_depth || next.initialize_replaced_color ||
                        next.motion_seed || next.motion_reset_color || next.motion_reset_z ||
                        !shares_source(next) ||
                        !same_planes(next.surface_layout,op.surface_layout) || run_count>=max_group_ops || next.run_count>max_group_ops-run_count)
                        break;
                    if (next.motion_marked && !op.motion_marked &&
                        (!g.motion || !g.motion->native || g.motion->depth_revision!=g.depth_owner->motion_revision)) break;
                    for (unsigned n=0;n<next.run_count;++n)
                        (void)texture_setup(LV.runs[next.run_first+n]);
                    ordered[op_count++]=&next;
                    run_count+=next.run_count;
                    ++LV.cursor;
                }
            }
            // A drawless color clear has no depth consumer. Binding either
            // depth plane would add a load/store and synchronize unrelated Z.
            const bool color_only_clear=!run_count && op.clear_color && !op.clear && !op.clear_depth;
            if (g.depth_owner && !color_only_clear)g.depth_owner->backdrop_depth_clear=false;
            if (g.depth_owner && !g.depth_owner->pending_banks.empty()) {
                const auto uses_depth=[&](const LOp *draw) {
                    if (draw->clear || draw->clear_depth || draw->surface_layout.depth) return true;
                    const auto runs=std::span(LV.runs).subspan(draw->run_first,draw->run_count);
                    return std::ranges::any_of(runs,[&](const Run &run) {
                        return scene_attachment_writes(texture_setup(run).second).needs_depth;
                    });
                };
                if (std::ranges::any_of(std::span(ordered).first(op_count),uses_depth))
                    resolve_depth(&g);
            }
            const bool live_exact_depth=compare_group==&op && z_compare[0]==ZCompare::live_integer;
            struct DrawItem {
                const LOp *op{};
                const Run *run{};
                At1VkDescriptorSet group{};
                ZCompare compare=ZCompare::snapshot;
                unsigned depth_write_bound{};
                bool zero_depth{},seed_z_write{},seed_fragment_z{};
                std::shared_ptr<DecodedTexture> motion_texture;
                bool owns_group{};
                ~DrawItem() {
                    if (owns_group) at1VkDescriptorSetRelease(group);
                }
            };
            std::array<DrawItem,max_group_ops> inline_items{};
            std::vector<DrawItem> extra_items;
            auto *items=inline_items.data();
            if (run_count>inline_items.size()) {
                extra_items=std::vector<DrawItem>(run_count);
                items=extra_items.data();
            }
            unsigned prepared=0;
            std::optional<SceneBindingKey> previous;
            // Every prepared item already owns or borrows a pin to its Vulkan
            // group through this pass. Use those exact descriptors again when
            // the list cycles through more than the inter-pass LRU can hold.
            // The fixed index never extends the group's lifetime.
            static_assert(max_group_ops<UINT8_MAX && std::has_single_bit(max_group_ops));
            std::array<SceneBindingKey,max_group_ops> batch_keys;
            std::array<std::uint8_t,2*max_group_ops> batch_slots{};
            const auto batch_slot=[&](const SceneBindingKey &key) -> std::uint8_t * {
                if (run_count<=1 || run_count>batch_keys.size()) return nullptr;
                const auto addr=[](auto p) {return reinterpret_cast<std::uintptr_t>(p)>>4;};
                auto h=addr(key.image)^std::rotl(addr(key.source),11)^std::rotl(addr(key.destination),21);
                h^=h>>7; h^=h>>15;
                for (;;) {
                    auto &slot=batch_slots[h&(batch_slots.size()-1)];
                    if (!slot || batch_keys[slot-1]==key) return &slot;
                    ++h;
                }
            };
            for (unsigned oi=0;oi<op_count;++oi) {
                const auto &draw=*ordered[oi];
                for (unsigned n=0;n<draw.run_count;++n) {
                    const auto &run=LV.runs[draw.run_first+n];
                    const auto [si,setup]=texture_setup(run);
                    auto &binding=items[prepared++];
                    binding.op=&draw;
                    binding.run=&run;
                    binding.depth_write_bound=screen_depth_upper_bound(setup);
                    binding.zero_depth=screen_writes_zero_depth(run,setup);
                    if (draw.reads_fork_alpha) {
                        binding.group=fork_alpha_group.release();
                        binding.owns_group=true;
                        previous.reset();
                        if (trace_copies) ++binding_creates;
                        continue;
                    }
                    if (compare_group==&op) binding.compare=z_compare[oi];
                    std::shared_ptr<DecodedTexture> texture;
                    const bool guest_band=draw.sampled_color && draw.sampled_color.grid==::at1::display_resources::RasterGrid::guest;
                    if(guest_band)texture=guest_band_texture(enc,draw.sampled_color,setup);
                    else if (run.look.scene_rgba8) {
                        const auto &replacement=std::get<std::shared_ptr<const ::at1::image::Data>>(LV.material_sources[si]);
                        texture=native_texture_decoder.acquire_replacement(replacement,replacement_requires_exact_alpha(setup));
                    } else if (source_needs_decode(setup,run.look.scene_rgba8)) {
                        if (draw.src && draw.src_frozen) {
                            const auto source=frozen_sources.find(draw.src->id);
                            if (source==frozen_sources.end() || !source->second.contains(si))
                                throw std::runtime_error("Native feedback has no frozen decoded source");
                            texture=source->second.at(si);
                        } else {
                            texture=native_texture_decoder.acquire(image_source(setup));
                        }
                    }
                    const auto source=draw.sampled_color && !guest_band ? draw.sampled_color.raster->color :
                        draw.src ? (draw.src_frozen ? draw.src->source_snapshot : draw.src->color) : nullptr;
                    const bool destination_read=run.look.native_compose && !setup[51];
                    const auto *shadow=destination_read ? scene_shadow(g) : nullptr;
                    if (destination_read && !shadow) throw std::runtime_error("Native destination snapshot unavailable");
                    binding.motion_texture=texture;
                    bool hit=false;
                    // Fixed-function comparisons and depth-independent materials
                    // consume no snapshot. Their bindings survive a bank switch.
                    const auto look=comparison_look(run.look,binding.compare);
                    const auto depth_input=live_exact_depth ? g.depth_owner->integer :
                        scene_copy_exact_depth(look) && !look.hardware_z ? g.depth_owner->snapshot : LV.dummy_depth;
                    SceneBindingKey key{LV.sbuf,LV.dummy_buf,LV.sbuf,
                        texture ? texture->texture : LV.dummy_tex,
                        native_texture_decoder.sampler(texture ? setup : nullptr),source ? source : LV.dummy_tex,shadow ? shadow->texture : LV.dummy_tex,
                        depth_input};
                    key.setup_size=LV.raster_setup_bytes;
                    key.view_offset=g.raster_view_offset;
                    const auto create=[&] {
                        const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::material_bind);
                        return create_scene_material_group(key);
                    };
                    auto *slot=previous && *previous==key ? nullptr : batch_slot(key);
                    if (previous && *previous==key && items[prepared-2].group) {
                        // The preceding item chain pins this group until the
                        // whole pass has been recorded, even for large images.
                        binding.group=items[prepared-2].group;
                        hit=true;
                    } else if (slot && *slot) {
                        binding.group=items[*slot-1].group;
                        hit=true;
                    } else if (guest_band || (texture && texture->bytes>(1ull<<20))) {
                        // Capture generations and oversized textures remain caller-owned.
                        binding.group=create();
                        binding.owns_group=true;
                    } else {
                        binding.group=(!source && !shadow)
                            ? source_bindings.get(key,texture,create,hit,depth_input!=LV.dummy_depth)
                            : bindings.get(key,create,hit);
                        // A later material may evict this cache entry before
                        // encoding this draw. Pin the exact bound handles.
                        if (binding.group) {
                            at1VkDescriptorSetAddRef(binding.group);
                            binding.owns_group=true;
                        }
                    }
                    if (slot && !*slot && binding.group) {
                        batch_keys[prepared-1]=key;
                        *slot=static_cast<std::uint8_t>(prepared);
                    }
                    previous=key;
                    if (trace_copies) { binding_hits+=hit; binding_creates+=!hit; }
                }
            }
            if (op.motion_marked) motion_prefix_before_draw(enc,op,true);
            if (field.first!=&op && !(op.clear || op.clear_depth) && g.depth_owner->integer_pending() &&
                std::any_of(items,items+run_count,[](const DrawItem &item) {
                    const auto &look=item.run->look;
                    return look.zwrite || look.two_pass;
                }))
                g.depth_owner->ensure_integer(enc,unsigned(g.w),unsigned(g.h));
            At1VkRenderPassColorAttachment colors[2] = {
                AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            colors[0].view = g.color;
            colors[1].view = g.depth_owner->integer;
            for (auto &attachment:colors) {
                attachment.loadOp = op.clear ? At1VkLoadOp_Clear : At1VkLoadOp_Load;
                attachment.storeOp = At1VkStoreOp_Store;
            }
            if (op.clear_color || op.initialize_replaced_color) colors[0].loadOp=At1VkLoadOp_Clear;
            if (const auto rgba=op.clear_rgba) {
                colors[0].clearValue={double(rgba&255u)/255.,double((rgba>>8)&255u)/255.,
                    double((rgba>>16)&255u)/255.,double(rgba>>24)/255.};
            }
            if (op.clear_depth) colors[1].loadOp=At1VkLoadOp_Clear;
            At1VkRenderPassDepthStencilAttachment depth = AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view = g.depth;
            depth.depthLoadOp = op.clear || op.clear_depth ? At1VkLoadOp_Clear : At1VkLoadOp_Load;
            depth.depthClearValue = 0.0f;
            depth.depthStoreOp = At1VkStoreOp_Store;
            At1VkRenderPassDescriptor rd = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
            rd.colorAttachmentCount = live_exact_depth || color_only_clear ? 1u : 2u;
            rd.colorAttachments = colors;
            rd.depthStencilAttachment = color_only_clear ? nullptr : &depth;
            // Self-sampling Screen sprites with a certified footprint read the
            // frozen image. Only their destination rectangles need attachment
            // loads/stores, even when several independent sources were hoisted.
            const bool frozen_sprites=op.src_frozen && op.rect[2] && op.rect[3] &&
                !op.clear && !op.clear_color && !op.clear_depth && !op.initialize_replaced_color;
            if (frozen_sprites) {
                scene_snapshot_batch::Rect area{op.rect[0],op.rect[1],op.rect[2],op.rect[3]};
                for (auto member:std::span(ordered).subspan(1,op_count-1))
                    area=scene_snapshot_batch::unite(area,{member->rect[0],member->rect[1],member->rect[2],member->rect[3]});
                rd.renderArea[0]=area.x;rd.renderArea[1]=area.y;rd.renderArea[2]=area.w;rd.renderArea[3]=area.h;
            }
            if (op.clear || op.clear_depth) g.depth_owner->native_clear();
            if (field.first==&op) {
                const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::raster);
                const bool direct=g_gpu.field_ordered!=nullptr;
                const bool raster_depth=g.depth_owner->field_reads_raster(enc,unsigned(g.w),unsigned(g.h),g.depth,field.bounds,!direct);
                if (!field.bind_live(g.color,g.depth_owner->integer,raster_depth ? g.depth : LV.dummy_tex))
                    throw std::runtime_error("Cannot bind native field inputs");
                const auto draw_at=[&](unsigned i) {
                    const auto &item=items[i];
                    const auto &run=*item.run;
                    return OrderedFieldDraw{run.scissor,run.vertices,run.first_vertex,item.group};
                };
                if (direct) {
                    record_field_ordered(enc,rd,field.live_inputs,g.color,g.depth_owner->integer,LV.vbuf,run_count,draw_at);
                } else {
                    record_field_gather(enc,g.w,g.h,field.metadata.group,field.metadata.offset,field.live_inputs,
                                        raster_depth,LV.vbuf,run_count,draw_at);
                    record_field_resolve(enc,rd,field.metadata.group,field.metadata.offset,field.live_inputs,
                                         raster_depth,field.input_color,field.input_depth,field.bounds);
                }
                field.reset();
                if (trace_copies) { render_passes+=direct ? 1 : 2; batched_ops+=op_count; draw_calls+=run_count+!direct; }
            } else {
            const SceneEncodeTime::Scope timed(scene_time,SceneEncodeTime::raster);
            At1VkRenderPass rp = memlog::begin_render(enc, &rd);
            NativePassCommands commands(rp);
            commands.vertices(0,LV.vbuf);
            if (trace_copies) { ++render_passes; batched_ops+=op_count; }
            if (trace_copies && op.backdrop) {
                const auto saved=1u+unsigned(op.clear_color); // destination snapshot, and optional lease fork
                backdrop_copies+=saved;
                backdrop_bytes+=std::uint64_t(g.w)*g.h*4*saved;
            }
            for (unsigned i=0;i<run_count;++i) {
                auto &item=items[i];
                const auto &r=*item.run;
                const auto group=item.group;
                commands.binding(0,group);
                commands.scissor(r.scissor);
                const auto draw = [&](At1VkRenderPipeline p,const Look &look, bool depth_only,
                                      std::uint32_t first, std::uint32_t vertices) -> bool {
                    if (p) {
                        commands.pipeline(p);
                        commands.draw(vertices,first);
                        if (trace_copies) ++draw_calls;

                        if (writes_depth(look,depth_only)) {
                            if(item.op->motion_reset_z && item.op->motion_full_solid) {
                                item.seed_z_write=true;
                                item.seed_fragment_z=look.sloped_depth || look.hardware_z;
                            }
                            g.depth_owner->native_write(look.sloped_depth || item.zero_depth,item.depth_write_bound);
                        }
                        return true;
                    }
                    return false;
                };
                if (item.op->reads_fork_alpha) {
                    const auto look=fork_alpha_look();
                    draw(pipeline_for(look,false),look,false,r.first_vertex,r.vertices);
                    continue;
                }
                const auto look=comparison_look(r.look,item.compare);
                if (item.compare==ZCompare::attachment_fused ||
                    (!live_exact_depth && !look.hardware_z && r.snapshot_afail && r.shapes==1 && !item.op->clear && !item.op->clear_color && !item.op->clear_depth &&
                     (r.snapshot_afail==2u || (look.sloped_depth && g.depth_owner->exact_float_view)))) {
                    Look fused=look;
                    fused.fused_afail=true;
                    fused.two_pass=false;
                    draw(pipeline_for(fused,false),fused,false,r.first_vertex,r.vertices);
                    continue;
                }
                const auto *prepared=live_exact_depth ? &live_depth_pipelines[i] : nullptr;
                if (look.two_pass) {
                    record_split_shapes(r,look,r.first_vertex,draw,WorldPath::none,prepared);
                    continue;
                }
                // A unique, flat setup index belongs to each triangle, not
                // to the draw call. Consecutive triangles with identical GPU
                // state keep their raster order in one draw. Legal render-pass
                // groups already protect texture reads against earlier writes.
                auto vertices=r.vertices;
                const bool join_draws=live_exact_depth || frozen_sprites ||
                    (shares_source(*item.op) && !r.look.native_compose);
                while (group && join_draws && i+1<run_count) {
                    const auto &next=items[i+1];
                    const auto &s=*next.run;
                    if ((!live_exact_depth && !frozen_sprites && item.op!=next.op && !shares_source(*next.op)) || next.group!=group ||
                        !(s.look==r.look) ||
                        s.first_vertex!=r.first_vertex+vertices || std::memcmp(s.scissor,r.scissor,sizeof r.scissor)) break;
                    item.depth_write_bound=std::max(item.depth_write_bound,next.depth_write_bound);
                    item.zero_depth &= next.zero_depth;
                    vertices+=s.vertices;
                    ++i;
                    if (trace_copies) ++joined_runs;
                }
                const auto pipeline=prepared ? prepared->color : pipeline_for(look,false);
                draw(pipeline,look,false,r.first_vertex,vertices);
            }
            at1VkRenderPassEnd(rp);
            if (op_count==1 && !run_count && op.clear_color && op.clear_depth && !live_exact_depth)
                LV.applied_raster={enc,g,nullptr,0};
            }
            {
                unsigned slot=0;
                for (unsigned i=0;i<op_count;++i) {
                    const auto &draw=*ordered[i];
                    const auto start=std::exchange(slot,slot+draw.run_count);
                    if (!motion_write(draw,draw.surface_layout.depth || draw.clear)) continue;
                    const ResourcePrefixStamp prefix{draw.motion_epoch,draw.picture_layout};
                    if (LV.motion_audit) {
                        auto &a=g.motion_prefix_audit;
                        a.color_reset+=unsigned(draw.motion_reset_color);
                        a.depth_reset+=unsigned(draw.motion_reset_z);
                        if (draw.motion_full_solid && !a.frontier && draw.run_count) {
                            ++a.full_solid;
                            const auto *s=texture_setup(*items[start].run).second;
                            a.solid_flags=s[0]; a.solid_modes=s[7];
                            a.solid_alpha=unsigned(LV.vertices[items[start].run->first_vertex].a);
                        }
                    }
                    if (draw.motion_reset_color) {
                        if (draw.surface_layout.color_format==0) g.motion_alpha_from_mover=false;
                        g.motion_clean_color=g.motion_alpha_from_mover ? ResourcePrefixStamp{} : prefix;
                    }
                    if (draw.motion_reset_z) g.depth_owner->motion_clean_z=prefix;
                    if(draw.motion_reset_z && draw.motion_full_solid && draw.run_count==1) {
                        const auto &item=items[start];
                        const auto &run=*item.run;
                        if(item.seed_z_write && run.shapes==1) {
                            const auto *s=texture_setup(run).second;
                            g.depth_owner->seed_depth_prefix={prefix,g.depth_owner->motion_revision,
                                full_z16s_seed(std::span(LV.vertices).subspan(run.first_vertex,run.vertices),
                                    run.scissor,g.w,g.h,g.logical_w,g.logical_h,s[6],s[23],s[48],
                                    s[49]!=0,item.seed_fragment_z)};
                        }
                    }
                    if (draw.src && draw.src!=&g && draw.src->motion_clean_color.epoch!=draw.motion_epoch) {
                        // A foreign frozen bank may still contain an earlier
                        // pose. Its pixels cannot certify the next prefix.
                        if (draw.surface_layout.color) g.motion_clean_color={};
                        if (draw.surface_layout.depth) g.depth_owner->motion_clean_z={};
                    }
                    motion_mark_written(draw);
                    {
                        if (draw.motion_clear) { motion_begin_native(g,draw); continue; }
                        if (draw.motion_seed && op_count==1) {
                            motion_begin_native(g,draw);
                            if(!motion_snapshot_seed(enc,g))throw std::runtime_error("Cannot own a raster feedback prefix");
                            continue;
                        }
                        if (!g.motion || !g.motion->native || draw.clear || draw.clear_color || draw.clear_depth ||
                            draw.sampled_color || (draw.src && (draw.src!=draw.g || !draw.src_frozen))) {
                            if (draw.motion_marked && !g.motion && g.motion_no_history!=UINT32_MAX) ++g.motion_no_history;
                            if (g.motion) g.motion_refusal="unretained-draw-source-or-load";
                            g.motion.reset(); continue;
                        }
                        auto &t=*g.motion->native;
                        if (draw.src && !t.has_source_copy) {
                            g.motion.reset(); g.motion_refusal="feedback-before-ordered-prefix"; continue;
                        }
                        for (auto j=start;j<slot;++j) {
                            const auto &item=items[j];
                            const auto &run=*item.run;
                            const auto [si,setup]=texture_setup(run);
                            auto vertices=std::span(LV.vertices).subspan(run.first_vertex,run.vertices);
                            if (!item.group ||
                                (draw.src && item.motion_texture) ||
                                !std::ranges::all_of(vertices,[si](const Vtx &v) { return (v.si&0x3fffffffu)==si; })) {
                                throw std::runtime_error("Native raster resource has no complete scene binding");
                            }
                            const bool destination=run.look.native_compose && !setup[51];
                            t.hold_draw({run,0,item.motion_texture,draw.src!=nullptr,destination},setup,vertices);
                        }
                    }
                }
            }
            break;
        }
        }

    }
    world_ok=world_pass.finish() && world_ok;
    check_world();
    if (trace_copies && world_pass.draw_count) {
        std::fprintf(stderr,"[world-materials] route=source frame=%llu native_direct_draws=%u effect_direct_draws=%u color_copies=%u depth_copies=%u copy_bytes=%llu\n",
            static_cast<unsigned long long>(trace_frame),world_pass.native_draws,world_pass.effect_draws,
            world_pass.color_copies,world_pass.depth_copies,static_cast<unsigned long long>(world_pass.copied_bytes));
        std::fprintf(stderr,"[world-indirect] route=source frame=%llu candidates=%u buckets=%u dispatches=%u count=%u\n",
            static_cast<unsigned long long>(trace_frame),world_pass.indirect_candidates,world_pass.indirect_buckets,
            world_pass.indirect_dispatches,unsigned(g_gpu.world_indirect_count));
        world_pass.binding_audit.trace("source",trace_frame);
    }

    // The caller resets its GS pipeline/bindings before dispatching again,
    // and ends any pass still open at the end of the source command stream.
    if (trace_copies) {
        const auto end=tail_trace::Clock::now();
        scene_time->report(trace_frame);
        constexpr const char *names[]{"scene-source-copy","scene-destination-copy","scene-exact-z-copy",
                                      "scene-masked-import-copy","scene-authored-z-copy","scene-fork-copy"};
        for (unsigned i=0;i<std::size(names);++i)
            if (copy_count[i]) tail_trace::event(names[i],trace_frame,copy_count[i],copy_bytes[i],trace_start,end);
        for (unsigned i=0;i<fork_calls.size();++i)
            if (fork_calls[i]) tail_trace::event(fork_event_names[i],trace_frame,fork_calls[i],fork_bytes[i],trace_start,end);
        for (unsigned i=0;i<fork_barriers.size();++i)
            if (fork_barriers[i]) tail_trace::event(fork_barrier_names[i],trace_frame,fork_barriers[i],fork_barrier_bytes[i],trace_start,end);
        for (unsigned i=0;i<depth_calls.size();++i)
            if (depth_calls[i]) tail_trace::event(depth_event_names[i],trace_frame,depth_calls[i],depth_pixels[i],trace_start,end);
        if (render_passes)
            tail_trace::event("scene-render-passes",trace_frame,render_passes,batched_ops,trace_start,end);
        if (world_pass.pass_count) {
            tail_trace::event("scene-world-render-passes",trace_frame,world_pass.pass_count,world_pass.draw_count,trace_start,end);
            if (world_pass.mixed_passes)
                tail_trace::event("scene-world-effect-pass-share",trace_frame,world_pass.mixed_passes,0,trace_start,end);
            tail_trace::event("scene-world-material-direct-draws",trace_frame,world_pass.native_draws,world_pass.effect_draws,trace_start,end);
            tail_trace::event("scene-world-effect-copy",trace_frame,world_pass.color_copies+world_pass.depth_copies,world_pass.copied_bytes,trace_start,end);
            tail_trace::event("scene-world-depth-snapshot",trace_frame,world_pass.depth_copies,world_pass.depth_snapshot_reuses,trace_start,end);
        }
        if (draw_calls)
            tail_trace::event("scene-draw-calls",trace_frame,draw_calls,joined_runs,trace_start,end);
        if (backdrop_copies)
            tail_trace::event("scene-backdrop-copies-skipped",trace_frame,backdrop_copies,backdrop_bytes,trace_start,end);
        if (depth_only_copies)
            tail_trace::event("scene-destination-rgb-skipped",trace_frame,depth_only_copies,skipped_color_bytes,trace_start,end);
        if (snapshot_groups)
            tail_trace::event("scene-snapshot-groups",trace_frame,snapshot_groups,snapshot_shapes,trace_start,end);
        if (field_groups) {
            tail_trace::event("scene-ordered-field-groups",trace_frame,field_groups,field_shapes,trace_start,end);
            tail_trace::event("scene-ordered-field-snapshot-bytes-elided",trace_frame,field_groups,field_elided_bytes,trace_start,end);
        }
        if (binding_creates || binding_hits)
            tail_trace::event("scene-bind-groups",trace_frame,binding_creates,binding_hits,trace_start,end);

    }
    const bool finished=!scene_before(upto);
    if (snapshot_census && upto==~0u && finished) snapshot_census->finish();
    canvas_replay_params.flush();
    field_params.flush();
    flush_world_parameters();
    // The optimization applies only within one command buffer. A later
    // allocator can return the same encoder address for unrelated work.
    if(!finished)LV.applied_raster={};
    return finished;
}
} // namespace ps2::renderer::gpu::hw
