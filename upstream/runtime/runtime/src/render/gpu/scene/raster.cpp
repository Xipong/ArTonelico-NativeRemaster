// Raster classification, material programs and descriptor layouts.
#include "raster.hpp"
#include <charconv>
#include <numeric>

namespace ps2::renderer::gpu::hw {
namespace internal {

Look fork_alpha_look() {
    Look look;
    look.ok=true;
    look.zwrite=true;
    look.reads_fork_alpha=true;
    look.mask=At1VkColorWriteMask_All;
    return look;
}

// On byte color targets, only integer coefficients in {-1,0,1}
// can go through UNORM blending without approximating GS division or
// clamping an intermediate. Destination alpha on CT24 is exactly 0x80.
// A=B and FIX=0 cancel even when the source alpha exceeds 0x80.
static bool exact_unit_blend(const std::uint32_t *s, Look &l) {
    const auto modes=s[7], a=(modes>>12)&3u, b=(modes>>14)&3u;
    const auto c=(modes>>16)&3u, d=(modes>>18)&3u, fix=s[9]&255u;
    if (!(s[0]&2048u) || (s[0]&(128u|1024u)) || s[3]>1 || a==3 || b==3 || c==3 || d==3)
        return false;
    const bool zero=a==b || (c==2 && fix==0);
    if (!zero && !(c==1 && s[3]==1) && !(c==2 && fix==128)) return false;
    const auto coeff=[&](unsigned x) {
        return int(d==x)+(zero ? 0 : int(a==x)-int(b==x));
    };
    const int src=coeff(0),dst=coeff(1);
    if (src>1 || dst>1 || (src<0 && dst<0)) return false;
    l.src=src ? kOne : kZero;
    l.dst=dst ? kOne : kZero;
    l.op=src<0 ? 2 : dst<0 ? 1 : 0;
    l.blend=src!=1 || dst!=0;
    return true;
}

unsigned native_attachment_blend(const std::uint32_t *s,Look &l,BlendSource source) {
    constexpr unsigned excluded=128u|1024u; // DATE/PABE
    if (!g_native_color_state || !l.native_compose || !l.blend || !l.mask || s[3]>1 ||
        !(s[0]&2048u) || (s[0]&excluded) || ((s[0]&4u) && source!=BlendSource::world_byte_fog))
        return 0;
    const bool world=source!=BlendSource::screen;
    const auto alpha_test=(s[0]&64u) ? s[7]&7u : 1u;
    const auto alpha_fail=(s[7]>>4)&3u;
    // Screen shading already evaluates the alpha test before blending.
    // With masked Z and CT24 there is neither a conditional depth output
    // nor a writable alpha byte that a failed test could need to preserve.
    const bool screen_alpha_test=s[3]==PSMCT24 && !l.zwrite && !l.two_pass;
    const bool preserve_alpha=alpha_test!=1u && alpha_fail==3u && !s[3] && (l.mask&8u);
    if ((s[0]&64u) && ((!world && !screen_alpha_test) || preserve_alpha))
        return 0;
    unsigned channels=0;
    for (unsigned i=0;i<(s[3] ? 3u : 4u);++i) {
        const auto mask=(s[4]>>(8*i))&255u;
        if (mask!=0 && mask!=255) return 0;
        if (!mask) channels|=1u<<i;
    }
    Look unit;
    if (exact_unit_blend(s,unit)) {
        // World tint can lift an untextured vertex channel above 255.
        // Clamping before positive-minus-destination then differs from
        // clamping the final answer. Textured TFX already produces bytes.
        if (world && !(s[0]&2u) && unit.op==1u && unit.src==kOne && unit.dst==kOne) return 0;
        l.src=unit.src;l.dst=unit.dst;l.op=unit.op;l.blend=unit.blend;
        l.mask&=channels;
        return 2; // shader emits unblended source
    }
    const auto a=(s[7]>>12)&3u,b=(s[7]>>14)&3u,c=(s[7]>>16)&3u,d=(s[7]>>18)&3u;
    if (d!=1 || (c!=0 && c!=2) || !((a==0 && b==2) || (a==2 && b==0))) return 0;
    const bool reverse=a==2;
    l.src=l.dst=kOne;l.op=reverse ? 2u : 0u;l.premul=reverse ? 2u : 1u;
    l.mask&=channels;
    return reverse ? 4u : 3u; // floor(+product) / ceil(-product magnitude)
}

Look classify(const std::uint32_t *s, bool decodable) {
    const auto flags = s[0], modes = s[7], frame = s[3], depth = s[6];
    const bool depth_test = flags & 512u;
    Look result;
    if ((frame != 0 && frame != 1 && frame != 2 && frame != 10 &&
         frame != 48 && frame != 49 && frame != 50 && frame != 58) ||
        (depth_test && depth != 0x30 && depth != 0x31 && depth != 0x32 && depth != 0x3a)) {
        result.why = "invalid native attachment format";
        return result;
    }
    result.ok = true;
    const auto depth_compare = (modes >> 8) & 3u;
    const auto alpha_test = flags & 64u ? modes & 7u : 1u;
    const auto alpha_fail = (modes >> 4) & 3u;
    if (((flags & 128u) && (frame & 15u) == 1) || (depth_test && !depth_compare) ||
        (!alpha_test && !alpha_fail)) {
        result.skip = true;
        return result;
    }

    result.ztest = depth_test ? depth_compare - 1 : 0;
    result.zwrite = depth_test && !(flags & 32u);
    if (!alpha_test && (alpha_fail == 1 || alpha_fail == 3)) result.zwrite = false;
    result.two_pass = alpha_test > 1 && alpha_fail && result.zwrite;

    // Ordinary byte attachments can apply a whole-channel write mask and
    // exact unit blending directly. All other states use integer composition.
    unsigned byte_mask = 0;
    bool fixed = g_native_color_state && frame <= 1 && !(flags & (128u | 1024u)) &&
        (!depth_test || depth != 0x30) && (!(flags & 2u) || decodable);
    if (fixed) {
        for (unsigned i = 0; i < 4; ++i) {
            const unsigned mask = (s[4] >> (8 * i)) & 255u;
            if (!mask) byte_mask |= 1u << i;
            else if (mask != 255u) fixed = false;
        }
        if (frame == 1 || (!alpha_test && alpha_fail == 3)) byte_mask &= 7u;
        if (!alpha_test && alpha_fail == 2) byte_mask = 0;
        if (alpha_test > 1 && alpha_fail == 3 && (byte_mask & 8u)) fixed = false;
        if (fixed && (flags & 8u)) {
            fixed = !result.ztest && !result.zwrite && exact_unit_blend(s, result);
        }
    }
    if (fixed) {
        result.mask = byte_mask;
    } else {
        result.native_compose = true;
        result.blend = flags & 8u;
        result.mask = (frame & 15u) == 1 ? 7u : 15u;
        const unsigned color_bits = frame == 1 ? 0xffffffu : ~0u;
        if ((frame <= 1 && (s[4] & color_bits) == color_bits) || (!alpha_test && alpha_fail == 2))
            result.mask = 0;
    }
    return result;
}

bool resolve_screen_alpha(const ScenePrimitive &r,const SceneRasterState &source,
                         std::array<std::uint32_t,kSceneRasterWords> &resolved) {
    const auto *s=source.data();
    const auto primitive=unsigned(r.kind()), comparison=s[7]&7u;
    if ((s[0]&(64u|2u))!=64u || comparison<=1 || primitive>1) return false;
    const auto alpha=r.rgba[1]>>24;
    if (primitive==0 && ((r.rgba[0]>>24)!=alpha || (r.rgba[2]>>24)!=alpha)) return false;
    const bool pass=pc_material::passes_alpha(pc_material::AlphaCompare(comparison),alpha,s[8]&255u);
    resolved=source.words;
    resolved[7]=(s[7]&~7u)|unsigned(pass);
    return true;
}

bool snapshot_census_enabled() {
    static const bool on=[] {
        const auto *v=std::getenv("AT1_RENDER_SNAPSHOT_CENSUS");
        const auto &r=tail_trace::range();
        return v && std::string_view(v)=="1" && r.first && r.last-r.first<8;
    }();
    return on;
}

void corner(std::vector<Vtx> &out, float x, float y, double z, std::uint32_t colour, float s, float t, float q, float fog, std::uint32_t si) {
    Vtx v;
    v.x = x, v.y = y;
    v.z = static_cast<float>(std::clamp(z, 0.0, 16777215.0) / 16777216.0);
    v.r = static_cast<float>(colour & 0xFFu), v.g = static_cast<float>((colour >> 8) & 0xFFu), v.b = static_cast<float>((colour >> 16) & 0xFFu), v.a = static_cast<float>(colour >> 24);
    v.s = s, v.t = t, v.q = q, v.fog = fog;
    v.si = si;
    out.push_back(v);
}

At1VkBuffer make_buffer(Context &c, std::uint64_t size, At1VkBufferUsage usage) {
    At1VkBufferDescriptor d = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    d.size = std::max<std::uint64_t>(size, 16);
    d.usage = usage;
    return at1VkDeviceCreateBuffer(c.device, &d);
}

static At1VkBlendFactor factor_of(std::uint32_t f) {
    switch (f) {
    case kZero: return At1VkBlendFactor_Zero;
    case kOne: return At1VkBlendFactor_One;
    default: return At1VkBlendFactor_OneMinusSrcAlpha;
    }
}

static const char *stock_fragment(std::string_view entry) {
    if(entry=="fs") return "fs_stock";
    if(entry=="fs_color") return "fs_color_stock";
    if(entry=="fs_color_depth") return "fs_color_depth_stock";
    if(entry=="fs_depth") return "fs_depth_stock";
    if(entry=="fs_pc_material") return "fs_pc_material_stock";
    if(entry=="fs_pc_color_only") return "fs_pc_color_only_stock";
    if(entry=="fs_pc_dual") return "fs_pc_dual_stock";
    if(entry=="fs_pc_dual_color_only") return "fs_pc_dual_color_only_stock";
    if(entry=="fs_screen_local") return "fs_screen_local_stock";
    if(entry=="fs_screen_pair") return "fs_screen_pair_stock";
    if(entry=="fs_screen_pair_d32") return "fs_screen_pair_d32_stock";
    if(entry=="fs_covered_field") return "fs_covered_field_stock";
    throw std::logic_error("unregistered stock raster fragment");
}

bool optional_interlock_program(std::string_view fragment) {
    return fragment=="fs_map_coverage" || fragment=="fs_map_coverage_repeat" ||
        fragment=="fs_map_ordered" || fragment=="fs_map_ordered_stock" ||
        fragment=="fs_map_ordered_repeat_over" || fragment=="fs_map_ordered_read_only" ||
        fragment=="fs_field_ordered" || fragment=="fs_ct24_ordered";
}

// Effect vertex specializations are optional. A driver that cannot compile
// one must keep the original sampled Screen pipeline available.
bool optional_raster_program(const RasterProgramKey &key) {
    return optional_interlock_program(key.fragment_entry) ||
        key.vertex_entry=="vs_translated" || key.vertex_entry=="vs_depth_translated" ||
        key.vertex_entry=="vs_morphed" || key.vertex_entry=="vs_depth_morphed" ||
        key.vertex_entry=="vs_perspective" || key.vertex_entry=="vs_depth_perspective" ||
        key.vertex_entry=="vs_effect_camera";
}

At1VkRenderPipeline raster_material(At1VkRenderPipelineDescriptor &desc,
        const RasterParameters &parameters,PipelineUse use) {
    desc.nativeRaster=true;
    RasterProgramKey key{.layout=desc.layout,.vertex=desc.vertex.module,
        .fragment=desc.fragment->module,.vertex_entry=desc.vertex.entryPoint.data,
        .fragment_entry=desc.fragment->entryPoint.data,
        .depth=desc.depthStencil ? desc.depthStencil->format : At1VkTextureFormat_Undefined,
        .colors=std::uint32_t(desc.fragment->targetCount),.streams=std::uint32_t(desc.vertex.bufferCount)};
    for(unsigned i=0;i<key.colors;++i) {
        key.formats[i]=desc.fragment->targets[i].format;
        key.masks[i]=g_native_color_state ? 0u : desc.fragment->targets[i].writeMask;
    }
    auto found=std::ranges::find(raster_programs,key,&RasterProgram::key);
    if(found==raster_programs.end()) {
        if(use==PipelineUse::Collect) {
            raster_programs.push_back({key,nullptr,std::make_unique<RasterProgramSource>(desc)});
            return nullptr;
        }
        if(optional_raster_program(key))return nullptr;
        throw std::logic_error("native material has an unprepared program signature");
    }
    if(use==PipelineUse::Collect)return nullptr;
    if(!found->pipeline) {
        if(optional_raster_program(key))return nullptr;
        throw std::logic_error("native material program was not completed before publication");
    }
    At1VkRasterMaterialState state{};
    std::ranges::copy(parameters,state.parameters);
    state.parameters[0]=live::native_texture_decoder.mip_filtering();
    if(desc.depthStencil) {
        state.depthTestEnabled=desc.depthStencil->depthCompare!=At1VkCompareFunction_Undefined;
        state.depthWriteEnabled=desc.depthStencil->depthWriteEnabled!=0;
        state.depthCompare=desc.depthStencil->depthCompare;
    } else state.depthCompare=At1VkCompareFunction_Always;
    state.colorCount=desc.fragment->targetCount;state.colors=desc.fragment->targets;
    const auto material=at1VkCreateRasterMaterial(found->pipeline,&state);
    if(!material && !optional_raster_program(key))
        throw std::runtime_error("Cannot create required native raster material");
    return material;
}

unsigned raster_compiler_lanes(unsigned hardware,const char *override_lanes) {
    hardware=std::max(1u,hardware);
    if(override_lanes && *override_lanes) {
        const std::string_view value(override_lanes);
        unsigned requested{};
        const auto result=std::from_chars(value.data(),value.data()+value.size(),requested);
        if(result.ec!=std::errc{} || result.ptr!=value.data()+value.size() ||
           requested<1 || requested>16)
            throw std::invalid_argument("AT1_NATIVE_PROGRAM_LANES must be 1..16");
        return requested;
    }
    // No gameplay or presentation worker is active during scene admission.
    // Leave one logical CPU for the host and concurrent asset checks on
    // larger machines. Keep the four-lane floor and the eight-lane ceiling.
    return std::min(hardware,std::clamp(hardware-1,4u,8u));
}

std::vector<RasterProgram *> raster_compile_order(std::span<RasterProgram> programs) {
    // Adjacent material variants often share a fragment-stage library. Do
    // not fill every compiler lane with siblings waiting on that same
    // driver's library compilation. Interleave independent shader families.
    std::vector<std::vector<RasterProgram *>> families;
    std::size_t count=0,max_family=0;
    for(auto &program:programs)if(program.source) {
        const auto family=std::ranges::find_if(families,[&](const auto &group) {
            const auto &key=group.front()->key;
            return key.fragment==program.key.fragment && key.fragment_entry==program.key.fragment_entry;
        });
        auto &group=family==families.end() ? families.emplace_back() : *family;
        group.push_back(&program);
        max_family=std::max(max_family,group.size());
        ++count;
    }
    std::vector<RasterProgram *> jobs;
    jobs.reserve(count);
    for(std::size_t round=0;round<max_family;++round)
        for(auto &family:families)
            if(round<family.size())jobs.push_back(family[round]);
    return jobs;
}

bool compile_scene_programs() {
    const auto jobs=raster_compile_order(raster_programs);
    if(jobs.empty())return false;
    using Clock=std::chrono::steady_clock;
    const auto start=Clock::now();
    std::atomic_size_t next{};
    std::vector<double> durations(jobs.size());
    const auto compile=[&] {
        for(auto index=next.fetch_add(1,std::memory_order_relaxed);index<jobs.size();
            index=next.fetch_add(1,std::memory_order_relaxed)) {
            auto &job=*jobs[index];
            const auto begin=Clock::now();
            job.pipeline=optional_raster_program(job.key) ?
                at1VkDeviceTryCreateRenderPipeline(g_gpu.ctx->device,&job.source->descriptor) :
                at1VkDeviceCreateRenderPipeline(g_gpu.ctx->device,&job.source->descriptor);
            durations[index]=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
        }
    };
    const auto requested=std::min(jobs.size(),std::size_t(raster_compiler_lanes(
        std::thread::hardware_concurrency(),std::getenv("AT1_NATIVE_PROGRAM_LANES"))));
    std::size_t lanes=1;
    double utility_ms{};
    {
        std::vector<std::jthread> workers;
        workers.reserve(requested-1);
        for(std::size_t i=1;i<requested;++i) {
            try {workers.emplace_back(compile);++lanes;}
            catch(const std::system_error &) {break;} // existing lanes and caller finish the roster
        }
        // The owner prepares compute and surface programs while workers
        // consume the immutable raster descriptors. It then helps drain
        // that same queue. Even on failure all workers join here, before
        // their borrowed layouts and shader modules can be released.
        const auto begin=Clock::now();
        if(!prepare_scene_utilities(*g_gpu.ctx))return false;
        utility_ms=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
        compile();
    }
    for(auto *job:jobs) {
        if(!job->pipeline) {
            if(!optional_raster_program(job->key))
                throw std::runtime_error("Cannot create required native raster program");
            std::fprintf(stderr,"[native-programs] optional raster program %.*s unavailable; using ordinary material passes\n",
                int(job->key.fragment_entry.size()),job->key.fragment_entry.data());
        }
        job->source.reset();
    }
    const double elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    std::fprintf(stderr,"[native-programs] programs=%zu lanes=%zu ms=%.2f driver_call_sum_ms=%.2f driver_call_max_ms=%.2f utility_ms=%.2f\n",
        jobs.size(),lanes,elapsed,std::accumulate(durations.begin(),durations.end(),0.),
        *std::max_element(durations.begin(),durations.end()),utility_ms);
    return true;
}

At1VkRenderPipelineDescriptor raster_descriptor(At1VkPipelineLayout layout,const char *vertex,
        std::span<const At1VkVertexBufferLayout> streams,const At1VkFragmentState &fragment,
        const At1VkDepthStencilState *depth) {
    auto desc=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.layout=layout;
    desc.vertex.module=g_gpu.raster_utility_module;
    desc.vertex.entryPoint=sv(vertex);
    desc.vertex.bufferCount=streams.size();
    desc.vertex.buffers=streams.data();
    desc.primitive.topology=At1VkPrimitiveTopology_TriangleList;
    desc.primitive.cullMode=At1VkCullMode_None;
    desc.primitive.frontFace=At1VkFrontFace_CCW;
    desc.depthStencil=depth;
    desc.fragment=&fragment;
    return desc;
}

At1VkRenderPipeline build_pipeline(const Look &l,bool depth_only,PipelineUse use,
                                  WorldPath path,bool local_color) {
    const bool world=path!=WorldPath::none;
    At1VkBlendState bs = AT1_VK_BLEND_STATE_INIT;
    bs.color.operation = l.op == 0 ? At1VkBlendOperation_Add : l.op == 1 ? At1VkBlendOperation_Subtract : At1VkBlendOperation_ReverseSubtract;
    bs.color.srcFactor = factor_of(l.src);
    bs.color.dstFactor = factor_of(l.dst);
    bs.alpha.operation = At1VkBlendOperation_Add;
    bs.alpha.srcFactor = At1VkBlendFactor_One;
    bs.alpha.dstFactor = At1VkBlendFactor_Zero;
    At1VkColorTargetState ct = AT1_VK_COLOR_TARGET_STATE_INIT;
    ct.format = At1VkTextureFormat_RGBA8Unorm;
    // Native integer-Z shaders can emit an exact source contribution and
    // use the ordinary attachment blend. Software composition retains its
    // default (One,Zero,Add) factors and never enables a second blend.
    // CT24 local depth reads the attachment for both source-over and
    // additive contributions. Keep one replace state; do not add Cd twice.
    const bool attachment_blend=!(local_color && l.ct24_depth_sprite) &&
        (!l.native_compose || l.src!=kOne || l.dst!=kZero || l.op!=0);
    ct.blend = (l.blend && attachment_blend && !depth_only) ? &bs : nullptr;
    ct.writeMask = depth_only ? 0 : l.mask;
    At1VkColorTargetState integer_depth = AT1_VK_COLOR_TARGET_STATE_INIT;
    integer_depth.format = At1VkTextureFormat_R32Uint;
    const bool write_depth=writes_depth(l,depth_only);
    integer_depth.writeMask=write_depth ? At1VkColorWriteMask_Red : At1VkColorWriteMask_None;
    const At1VkColorTargetState targets[]{ct,integer_depth};
    At1VkDepthStencilState ds = AT1_VK_DEPTH_STENCIL_STATE_INIT;
    ds.format = At1VkTextureFormat_Depth32Float;
    ds.depthWriteEnabled = write_depth ? AT1_VK_TRUE : AT1_VK_FALSE;
    ds.depthCompare = (l.native_compose && !l.hardware_z) || l.ztest == 0 ? At1VkCompareFunction_Always : l.ztest == 1 ? At1VkCompareFunction_GreaterEqual : At1VkCompareFunction_Greater;
    RasterParameters parameters{};
    parameters[2]=l.scene_rgba8;
    parameters[3]=l.direct_color ? 6u : l.native_compose ? 5u : 0u;
    parameters[7]=depth_only;
    parameters[8]=l.fused_afail;parameters[9]=l.hardware_z;
    parameters[15]=shader_world_path(path);
    At1VkFragmentState fs = AT1_VK_FRAGMENT_STATE_INIT;
    fs.module = g_gpu.render_module;
    // Color-only passes must not export an integer-depth value. In particular,
    // the color half of split alpha testing preserves authored exact Z even
    // when the material compares a narrower source depth range.
    const bool fragment_depth=l.sloped_depth || l.hardware_z;
    const bool write_integer_depth=write_depth && !l.live_exact_depth;
    const char *raw_fragment = write_integer_depth ? (fragment_depth ? "fs_depth" : "fs") :
        (fragment_depth ? "fs_color_depth" : "fs_color");
    const char *fragment=raw_fragment;
    const bool solid_screen=l.solid_screen && (l.hardware_z || !l.ztest);
    // ALWAYS writers still need the paired shader's integer-depth export.
    const bool paired=local_color && l.native_compose && l.zwrite && !l.ct24_depth_sprite;
    if (paired) {
        fs.module=g_gpu.screen_pair_module;
        fragment=fragment_depth ? "fs_screen_pair_d32" :
            l.surface_sampling==SurfaceSampling::fixed_point ? "fs_screen_pair_surface_point" :
            l.surface_sampling==SurfaceSampling::level_zero ? "fs_screen_pair_surface" : "fs_screen_pair";
    } else if (l.reads_fork_alpha) fragment="fs_ct24_fork";
    else if (local_color) {
        const bool sprite=l.ct24_sprite || l.ct24_depth_sprite;
        fs.module=sprite ? g_gpu.local_color_module : g_gpu.local_screen_module;
        // The color-only sprite keeps the paired depth attachment for the pass,
        // but need not fetch or export a value for its masked integer lane.
        if (!sprite) fragment=l.captured_band ? "fs_screen_local_band" : "fs_screen_local";
        else if (!write_integer_depth) fragment="fs_ct24_local";
        else fragment=l.surface_sampling==SurfaceSampling::fixed_point ? "fs_ct24_local_depth_point" : "fs_ct24_local_depth";
    } else if (l.surface_rgb) fragment="fs_surface_rgb";
    else if (l.ct24_depth_sprite) fragment="fs_ct24_depth_sprite";
    else if (l.ct24_sprite) fragment=l.ct24_pair ? "fs_ct24_pair" : "fs_ct24_sprite";
    else if (solid_screen) fragment=write_integer_depth ? "fs_solid_screen" : "fs_solid_screen_color";
    if (fragment!=raw_fragment && (!local_color || l.reads_fork_alpha)) fs.module=g_gpu.raster_utility_module;
    fs.entryPoint=sv(fragment);
    fs.targetCount=l.live_exact_depth ? 1u : std::size(targets);
    fs.targets=targets;

    // Fragment-depth programs use fixed in-range clip Z and carry the delta in v.z.
    const auto world_vertex=l.stock_world_projection && path==WorldPath::particle ? "vs_world_particle" :
        l.stock_world_projection && path==WorldPath::field ? "vs_world_field" : "vs_world";
    const auto vertex=world ? world_vertex :
        l.ct24_sprite || l.ct24_depth_sprite || l.surface_rgb ? "vs_ct24_sprite" :
        solid_screen ? "vs_solid_screen" : l.reads_fork_alpha ? "vs_ct24_fork" :
        l.camera_effect ? "vs_effect_camera" :
        l.perspective_effect ? (fragment_depth ? "vs_depth_perspective" : "vs_perspective") :
        l.morphed_effect ? (fragment_depth ? "vs_depth_morphed" : "vs_morphed") :
        l.translated_effect ? (fragment_depth ? "vs_depth_translated" : "vs_translated") :
        fragment_depth ? "vs_depth" : "vs";
    const auto layout=paired ? g_gpu.screen_pair_layout : local_color ? g_gpu.local_color_pl : world ? g_gpu.world_pl :
        l.reads_fork_alpha ? g_gpu.fork_alpha_pl : g_gpu.render_pl;
    auto d=raster_descriptor(layout,vertex,{world ? &world_stream : l.camera_effect ? &effect_camera_stream : l.perspective_effect ? &effect_perspective_stream : l.morphed_effect ? &effect_morph_stream : &screen_stream,1},fs,&ds);
    if(l.camera_effect)d.vertex.module=g_gpu.effect_projection_module;
    const bool stock=l.stock_level_zero && (fragment==raw_fragment ||
        (local_color && !l.ct24_sprite && !l.ct24_depth_sprite));
    if (stock) fs.entryPoint=sv(stock_fragment(fragment));
    if (!world && fragment==raw_fragment) {
        if (l.surface_sampling==SurfaceSampling::fixed_point) {
            fs.entryPoint=sv(write_integer_depth ? (fragment_depth ? "fs_depth_surface_point" : "fs_surface_point") :
                (fragment_depth ? "fs_color_depth_surface_point" : "fs_color_surface_point"));
        } else if (l.surface_sampling==SurfaceSampling::level_zero) {
            fs.entryPoint=sv(write_integer_depth ? (fragment_depth ? "fs_depth_surface" : "fs_surface") :
                (fragment_depth ? "fs_color_depth_surface" : "fs_color_surface"));
        }
    }
    if (l.captured_band && !world && std::string_view(fragment)=="fs_color") {
        fs.entryPoint=sv("fs_color_band");
    }
    return raster_material(d,parameters,use);
}

static At1VkRenderPipeline build_field_pipeline(FieldPipeline field,PipelineUse use,At1VkShaderModule shader=nullptr) {
    const bool stock=field==FieldPipeline::gather_world_stock;
    const bool world=stock || field==FieldPipeline::gather_world;
    const bool gather=world || field==FieldPipeline::gather || field==FieldPipeline::gather_d32;
    const bool ordered=field==FieldPipeline::ordered;
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
    fragment.entryPoint=sv(stock ? "fs_world_feedback_capture_stock" : world ? "fs_world_feedback_capture" : ordered ? "fs_field_ordered" :
                           gather ? "fs_field_capture" : "fs_field_fold");
    fragment.module=ordered ? shader : g_gpu.raster_utility_module;
    auto depth=AT1_VK_DEPTH_STENCIL_STATE_INIT;
    depth.format=At1VkTextureFormat_Depth32Float;
    depth.depthWriteEnabled=ordered ? AT1_VK_FALSE : AT1_VK_TRUE;
    depth.depthCompare=ordered ? At1VkCompareFunction_GreaterEqual : At1VkCompareFunction_Always;
    const auto vertex=world ? "vs_world_feedback_capture" : ordered ? "vs_field_interlock" :
        gather ? "vs_field" : "vs_field_write";
    const auto layout=world ? g_gpu.world_feedback_pl : gather || ordered ? g_gpu.field_pl : g_gpu.field_fold_pl;
    const auto streams=gather || ordered ? std::span{world ? &world_stream : &screen_stream,1} :
        std::span<const At1VkVertexBufferLayout>{};
    auto desc=raster_descriptor(layout,vertex,streams,fragment,gather ? nullptr : &depth);
    RasterParameters parameters{};
    parameters[9]=field==FieldPipeline::gather_d32 || field==FieldPipeline::fold_d32;
    parameters[15]=shader_world_path(world ? WorldPath::model : WorldPath::none);
    return raster_material(desc,parameters,use);
}

At1VkRenderPipeline pipeline_for(const Look &l, bool depth_only,
                                WorldPath path,bool local_color) {
    const auto key=pipe_key(l,depth_only,local_color);
    auto &pipelines = pipeline_cache(path);
    if (const auto it = pipelines.find(key); it != pipelines.end()) return it->second;
    const auto pipeline = build_pipeline(l, depth_only, PipelineUse::Draw, path,local_color);
    if (pipeline) pipelines.emplace(key, pipeline);
    return pipeline;
}

static At1VkBlendFactor pc_factor(pc_material::Factor factor,bool dual) {
    using F=pc_material::Factor;
    switch(factor) {
    case F::zero:return At1VkBlendFactor_Zero;
    case F::one:return At1VkBlendFactor_One;
    case F::source_alpha:return dual ? At1VkBlendFactor_Src1Alpha : At1VkBlendFactor_SrcAlpha;
    case F::inverse_source_alpha:return dual ? At1VkBlendFactor_OneMinusSrc1Alpha : At1VkBlendFactor_OneMinusSrcAlpha;
    case F::constant:return At1VkBlendFactor_Constant;
    case F::inverse_constant:return At1VkBlendFactor_OneMinusConstant;
    }
    return At1VkBlendFactor_Zero;
}

// Every key describes a PC pipeline, independently of the source register
// encoding. References and fixed fade values remain material parameters.
static std::uint64_t pc_pipeline_key(const pc_material::Material &material,
        const pc_material::CoveragePass &pass,WorldPath path,bool replacement) {
    // The alpha-only pass has no attachment blend and returns raw opacity.
    // Its RGB factors and premultiplication are not pipeline inputs. Retaining
    // them here would allocate identical materials whenever an actor changes
    // blend mode without changing the opacity contract.
    const auto source=pass.alpha_only ? pc_material::Factor::one : material.source;
    const auto destination=pass.alpha_only ? pc_material::Factor::zero : material.destination;
    const auto operation=pass.alpha_only ? pc_material::Operation::add : material.operation;
    const auto premultiply=pass.alpha_only ? pc_material::Premultiply::none : material.premultiply;
    const bool factor_alpha=material.uses_alpha_factor() && !pass.alpha_only && !pass.dual_source;
    return std::uint64_t(source) | (std::uint64_t(destination)<<3) |
        (std::uint64_t(operation)<<6) | (std::uint64_t(material.depth)<<8) |
        (std::uint64_t(pass.gate)<<10) | (std::uint64_t(pass.color_mask)<<13) |
        (std::uint64_t(pass.depth_write)<<17) | (std::uint64_t(pass.alpha_only)<<18) |
        (std::uint64_t(pass.dual_source)<<19) |
        (std::uint64_t(factor_alpha)<<22) | (std::uint64_t(replacement)<<23) |
        (std::uint64_t(path)<<24) | (std::uint64_t(material.exact_texel_filter)<<28) |
        (std::uint64_t(premultiply)<<30);
}

At1VkRenderPipeline pc_pipeline_for(const pc_material::Material &material,
        const pc_material::CoveragePass &pass,WorldPath path,bool replacement,PipelineUse use,
        bool indirect,bool covered_field,bool stock_level_zero,bool floating_input,bool repeat_modulate,
        bool covered_modulate,PairedMaterial paired,bool literal) {
    const bool paired_depth=paired!=PairedMaterial::none;
    const auto key=pc_pipeline_key(material,pass,path,replacement)|(std::uint64_t(indirect)<<20)|
        (std::uint64_t(covered_field)<<33)|(std::uint64_t(stock_level_zero)<<34)|(std::uint64_t(floating_input)<<35)|
        (std::uint64_t(repeat_modulate)<<36)|(std::uint64_t(covered_modulate)<<37)|(std::uint64_t(paired)<<38)|(std::uint64_t(literal)<<40);
    if(const auto found=g_gpu.pc_pipelines.find(key))return found;

    // An unused secondary blend source leaves the first output untouched.
    // Keep a single fragment interface per device; the actual blend factors
    // and choice of stored/factor alpha still belong to each material.
    if(!g_gpu.render_module)throw std::logic_error("native material shader interface was not initialized");
    auto blend=AT1_VK_BLEND_STATE_INIT;
    using Op=pc_material::Operation;
    blend.color.operation=material.operation==Op::subtract ? At1VkBlendOperation_Subtract :
        material.operation==Op::reverse_subtract ? At1VkBlendOperation_ReverseSubtract : At1VkBlendOperation_Add;
    blend.color.srcFactor=pc_factor(material.source,pass.dual_source);
    blend.color.dstFactor=pc_factor(material.destination,pass.dual_source);
    blend.alpha.srcFactor=At1VkBlendFactor_One;
    blend.alpha.dstFactor=At1VkBlendFactor_Zero;
    auto color=AT1_VK_COLOR_TARGET_STATE_INIT;
    color.format=At1VkTextureFormat_RGBA8Unorm;
    color.writeMask=pass.color_mask;
    // Opaque replacements and signed composition already supply the final
    // RGB value. Only source-over asks the attachment to mix the old color.
    const bool ordered_paired=paired_depth && paired!=PairedMaterial::ordinary;
    color.blend=paired!=PairedMaterial::signed_over && material.blended() &&
        !pass.alpha_only && (pass.color_mask&7u) ? &blend : nullptr;
    // Depth independence is a material-pass property, not a geometric
    // specialization. Keep the same batch key for every compatible object.
    const bool color_only=!paired_depth && !pass.depth_write && material.depth==pc_material::DepthCompare::always;
    auto depth=AT1_VK_DEPTH_STENCIL_STATE_INIT;
    depth.format=At1VkTextureFormat_Depth32Float;
    depth.depthWriteEnabled=pass.depth_write ? AT1_VK_TRUE : AT1_VK_FALSE;
    depth.depthCompare=color_only ? At1VkCompareFunction_Undefined :
        material.depth==pc_material::DepthCompare::greater ? At1VkCompareFunction_Greater :
        material.depth==pc_material::DepthCompare::greater_equal ? At1VkCompareFunction_GreaterEqual : At1VkCompareFunction_Always;
    RasterParameters parameters{};
    parameters[2]=replacement;parameters[9]=floating_input;
    parameters[10]=repeat_modulate ? 3u : !covered_field && !color_only ? 2u : 1u;
    parameters[11]=unsigned(pass.gate);
    parameters[12]=material.exact_texel_filter;
    parameters[13]=pass.alpha_only ? 0u : unsigned(material.premultiply);
    parameters[14]=material.uses_alpha_factor() && !pass.alpha_only && !pass.dual_source;
    if(ordered_paired) {
        parameters[1]=static_cast<unsigned>(paired)-1; // coverage or signed source-over
        // Both attachments hold the same exact Z16. Read-only fragments emit
        // min(source, previous), allowing D32 to reject a source behind it.
        depth.depthWriteEnabled=AT1_VK_TRUE;
        depth.depthCompare=At1VkCompareFunction_GreaterEqual;
    }
    parameters[15]=shader_world_path(path);
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module=g_gpu.render_module;
    fragment.entryPoint=sv(color_only ? g_gpu.pc_color_entry : g_gpu.pc_depth_entry);
    fragment.targetCount=1;fragment.targets=&color;
    std::array<At1VkColorTargetState,2> covered_targets{AT1_VK_COLOR_TARGET_STATE_INIT,color};
    if (paired_depth) {
        covered_targets[0]=color;
        covered_targets[1]=AT1_VK_COLOR_TARGET_STATE_INIT;
        covered_targets[1].format=At1VkTextureFormat_R32Uint;
        // The ordinary shader compares against D32 without sampling R32.
        // Only a writer may replace either depth plane.
        covered_targets[1].writeMask=ordered_paired || pass.depth_write ? 1u : 0u;
        fragment.targets=covered_targets.data();fragment.targetCount=2;
    }
    if (covered_field) {
        covered_targets[0].format=At1VkTextureFormat_R32Uint;
        covered_targets[0].writeMask=1;
        fragment.module=g_gpu.covered_field_module;
        fragment.entryPoint=sv("fs_covered_field");
        fragment.targets=covered_targets.data();fragment.targetCount=covered_targets.size();
        // A failed alpha test re-emits the current Z. It passes equality
        // here, while the shader still applies the material's exact Z test.
        depth.depthCompare=At1VkCompareFunction_GreaterEqual;
        depth.depthWriteEnabled=AT1_VK_TRUE;
    }

    if (stock_level_zero) {
        const char *entry=stock_fragment(fragment.entryPoint.data);
        if (path==WorldPath::field && covered_field && covered_modulate) entry="fs_covered_billboard";
        if (path==WorldPath::unlit_model) {
            if (covered_field) entry=covered_modulate ? "fs_covered_unlit_repeat" : "fs_covered_unlit_stock";
            else if (repeat_modulate) {
                if (ordered_paired) fragment.module=g_gpu.map_local_module;
                entry=ordered_paired ? "fs_pc_repeat_paired" :
                    paired_depth ? "fs_pc_repeat_attachment" : "fs_pc_repeat_modulate";
            }
            else if (!color_only && g_gpu.pc_dual_source) entry="fs_pc_unlit_dual_stock";
        }
        fragment.entryPoint=sv(entry);
    }

    const bool local_roster=ordered_paired || (paired_depth && g_gpu.map_ordered_local);
    const auto layout=literal ? g_gpu.paired_vertex_layout : local_roster ? g_gpu.paired_roster_layout :
        covered_field ? g_gpu.covered_field_pl : indirect ? g_gpu.world_indirect_pl : g_gpu.world_pl;
    constexpr At1VkVertexBufferLayout vertices[]{world_stream,
        {At1VkVertexStepMode_Instance,sizeof(std::uint32_t),1,&world_candidate}};
    auto streams=std::span{vertices}.first(indirect ? 2 : 1);
    // The material owns the geometry path. Select a finite prepared vertex
    // profile instead of processing shader overrides at runtime.
    constexpr std::array direct_paths{"vs_world_field","vs_world_model","vs_world_particle","vs_world",
        "vs_world_unlit_model","vs_world_field","vs_world_field","vs_world_field","vs_world"};
    constexpr std::array indirect_paths{"vs_world_indirect_field","vs_world_indirect_model","vs_world_indirect_particle",
        "vs_world_indirect","vs_world_indirect_unlit_model","vs_world_indirect_field_surface",
        "vs_world_indirect_field_panorama","vs_world_indirect_field_floor","vs_world_indirect"};
    const auto vertex=covered_field && path==WorldPath::field ? "vs_covered_field" :
        (indirect ? indirect_paths : direct_paths)[static_cast<unsigned>(path)];
    std::array<At1VkVertexAttribute,4> literal_attributes;
    auto literal_stream=AT1_VK_VERTEX_BUFFER_LAYOUT_INIT;
    if (literal) {
        for (unsigned i=0;i<literal_attributes.size();++i)
            literal_attributes[i]={At1VkTextureFormat_RGBA32Uint,16u*i,i};
        literal_stream={At1VkVertexStepMode_Vertex,sizeof(PairedWorldVertex),
                        literal_attributes.size(),literal_attributes.data()};
        streams={&literal_stream,1};
    }
    auto desc=raster_descriptor(layout,literal ? "vs_paired_world" : vertex,streams,fragment,&depth);
    desc.label=sv(indirect ? "native indirect world material" : "native world material");
    const auto result=raster_material(desc,parameters,use);
    if(result && use==PipelineUse::Draw)g_gpu.pc_pipelines.emplace(key,result);

    return result;
}

At1VkDescriptorSetLayout make_layout(Context &c, std::initializer_list<At1VkDescriptorSetLayoutEntry> entries) {
    return descriptors::layout(c.device,entries);
}

At1VkDescriptorSet make_group(At1VkDevice device,At1VkDescriptorSetLayout layout,
        std::span<const At1VkDescriptorSetEntry> entries,At1VkStringView label) {
    auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    desc.label=label;desc.layout=layout;
    desc.entryCount=entries.size();desc.entries=entries.data();
    return at1VkDeviceCreateDescriptorSet(device,&desc);
}

At1VkPipelineLayout make_raster_layout(Context &c, std::initializer_list<At1VkDescriptorSetLayout> groups) {
    auto desc=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    desc.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t);
    desc.descriptorSetLayoutCount=groups.size();desc.descriptorSetLayouts=groups.begin();
    return at1VkDeviceCreatePipelineLayout(c.device,&desc);
}

bool prepare_field_inputs(FixedRasterInputs &inputs,bool interlock) {
    auto &g=g_gpu;
    auto &c=*g.ctx;
    auto l=AT1_VK_LIMITS_INIT;
    if (at1VkDeviceGetLimits(c.device,&l)!=At1VkStatus_Success ||
        l.maxStorageBufferBindingSize<field_sample_bytes || l.maxBufferSize<field_sample_bytes ||
        l.maxStorageBuffersPerShaderStage<3) return false;
    g.field_storage_alignment=l.minStorageBufferOffsetAlignment;
    g.field_dynamic_meta=l.maxDynamicStorageBuffersPerPipelineLayout>=1;
    const auto meta=g.field_dynamic_meta ? At1VkDescriptor_DynamicStorageBuffer : At1VkDescriptor_StorageBuffer;
    g.field_layout=make_layout(c,{
        {0,At1VkShaderStage_Fragment|At1VkShaderStage_Vertex,meta},
        {1,At1VkShaderStage_Fragment,At1VkDescriptor_StorageBuffer},
    });
    g.field_inputs_layout=make_layout(c,{
        {9,At1VkShaderStage_Fragment,At1VkDescriptor_StorageImage},
        {10,At1VkShaderStage_Fragment,At1VkDescriptor_StorageImage},
        {11,At1VkShaderStage_Fragment,At1VkDescriptor_SampledImage},
    });
    if (!g.field_layout || !g.field_inputs_layout)return false;
    g.field_pl=make_raster_layout(c,{g.render_layout,g.field_layout,g.field_inputs_layout});
    if (!g.field_pl)return false;
    if (interlock) {
        inputs.ordered=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterMapOrdered);
        if(inputs.ordered)return true;
    }
    g.field_fold_pl=make_raster_layout(c,{g.field_inputs_layout,g.field_layout});
    g.world_feedback_pl=make_raster_layout(c,{g.world_layout,g.world_camera_layout,g.field_layout});
    if (!g.field_fold_pl || !g.world_feedback_pl)return false;
    g.field_samples=make_buffer(c,field_sample_bytes,At1VkBufferUsage_Storage|At1VkBufferUsage_CopyDst);
    return g.field_samples!=nullptr;
}

void field_materials(const FixedRasterInputs &inputs,PipelineUse use) {
    auto &g=g_gpu;
    if (inputs.ordered) {
        g.field_ordered=build_field_pipeline(FieldPipeline::ordered,use,inputs.ordered);
        return;
    }
    g.field_gather=build_field_pipeline(FieldPipeline::gather,use);
    g.field_gather_d32=build_field_pipeline(FieldPipeline::gather_d32,use);
    g.field_fold=build_field_pipeline(FieldPipeline::fold,use);
    g.field_fold_d32=build_field_pipeline(FieldPipeline::fold_d32,use);
    g.world_feedback_gather=build_field_pipeline(FieldPipeline::gather_world,use);
    g.world_feedback_gather_stock=build_field_pipeline(FieldPipeline::gather_world_stock,use);
}

At1VkDescriptorSet create_field_inputs(At1VkTexture color,At1VkTexture raw,At1VkTexture raster) {
    At1VkDescriptorSetEntry e[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    e[0].binding=9;e[0].textureView=color;
    e[1].binding=10;e[1].textureView=raw;
    e[2].binding=11;e[2].textureView=raster;
    return make_group(g_gpu.ctx->device,g_gpu.field_inputs_layout,e);
}

bool build_layouts(Context &c) {
    Gpu &G = g_gpu;
    constexpr auto vertex=At1VkShaderStage_Vertex,fragment=At1VkShaderStage_Fragment,compute=At1VkShaderStage_Compute;
    constexpr auto both=vertex|fragment;
    constexpr At1VkDescriptorSetLayoutEntry setup{0,both,At1VkDescriptor_StorageBuffer};
    constexpr At1VkDescriptorSetLayoutEntry geometry{1,vertex,At1VkDescriptor_StorageBuffer};
    constexpr At1VkDescriptorSetLayoutEntry image{4,fragment,At1VkDescriptor_SampledImage};
    constexpr At1VkDescriptorSetLayoutEntry sampler{5,fragment,At1VkDescriptor_Sampler};
    constexpr At1VkDescriptorSetLayoutEntry source{6,fragment,At1VkDescriptor_SampledImage};
    constexpr At1VkDescriptorSetLayoutEntry destination{7,fragment,At1VkDescriptor_SampledImage};
    constexpr At1VkDescriptorSetLayoutEntry depth{8,fragment,At1VkDescriptor_SampledImage};
    G.render_layout=make_layout(c,{setup,geometry,{2,both,At1VkDescriptor_UniformBuffer},
                                   image,sampler,source,destination,depth});
    G.render_pl = make_raster_layout(c,{G.render_layout});
    if (g_native_color_state && at1VkDeviceHasFeature(c.device,At1VkFeatureName_OrderedColorAttachmentRead)) {
        G.local_color_layout=make_layout(c,{{6,fragment,At1VkDescriptor_InputAttachment}});
        if (!G.local_color_layout) return false;
        G.local_color_pl=make_raster_layout(c,{G.render_layout,G.local_color_layout});
        if (!G.local_color_pl) return false;
    }
    // The full CT24 raster needs only its flat setup, view and retained
    // alpha. Do not expand the general Screen layout or bind unused images,
    // a sampler, geometry arena or destination-depth snapshot.
    G.fork_alpha_layout=make_layout(c,{
        {0,vertex,At1VkDescriptor_StorageBuffer},
        {2,vertex,At1VkDescriptor_UniformBuffer},
        destination,
    });
    if (!G.fork_alpha_layout) return false;
    G.fork_alpha_pl=make_raster_layout(c,{G.fork_alpha_layout});
    if (!G.fork_alpha_pl) {
        at1VkDescriptorSetLayoutRelease(std::exchange(G.fork_alpha_layout,nullptr));
        return false;
    }
    G.world_layout=make_layout(c,{
        setup,geometry,{2,both,At1VkDescriptor_DynamicUniformBuffer},
        image,sampler,source,destination,depth,
        {9,vertex,At1VkDescriptor_DynamicUniformBuffer},
        {10,vertex,At1VkDescriptor_StorageBuffer},
        {11,vertex,At1VkDescriptor_StorageBuffer},
    });
    G.world_camera_layout=make_layout(c,{{2,vertex,At1VkDescriptor_DynamicUniformBuffer}});
    G.world_pl=make_raster_layout(c,{G.world_layout,G.world_camera_layout});
    if (G.local_color_layout && at1VkDeviceHasFeature(c.device,At1VkFeatureName_IndependentBlend)) {
        G.covered_field_pl=make_raster_layout(c,{G.world_layout,G.world_camera_layout,G.local_color_layout});
        if (!G.covered_field_pl)return false;
    }
    if (G.world_indirect) {
        G.world_indirect_input=make_layout(c,{
            {3,vertex|compute,At1VkDescriptor_DynamicStorageBuffer},
            {4,vertex|compute,At1VkDescriptor_StorageBuffer},
            {5,vertex|compute,At1VkDescriptor_StorageBuffer},
        });
        G.world_indirect_output=make_layout(c,{{12,compute,At1VkDescriptor_StorageBuffer}});
        G.world_indirect_pl=make_raster_layout(c,{G.world_layout,G.world_indirect_input});
        if(G.covered_field_pl) {
            G.paired_roster_inputs=make_layout(c,{
                {0,fragment,At1VkDescriptor_InputAttachment},
                {1,fragment,At1VkDescriptor_InputAttachment},
            });
            if(G.paired_roster_inputs) {
                G.paired_roster_layout=make_raster_layout(c,{G.world_layout,G.world_indirect_input,G.paired_roster_inputs});
                G.paired_vertex_layout=make_raster_layout(c,{G.world_layout,G.world_camera_layout,G.paired_roster_inputs});
            }
        }
        G.world_indirect_compute_pl=make_raster_layout(c,{G.world_indirect_output,G.world_indirect_input});
        if (!G.world_indirect_input || !G.world_indirect_output || !G.world_indirect_pl || !G.world_indirect_compute_pl)
            return false;
    }
    G.world_uv_inputs=make_layout(c,{
        {1,compute,At1VkDescriptor_StorageBuffer},
        {2,compute,At1VkDescriptor_DynamicUniformBuffer},
        {9,compute,At1VkDescriptor_DynamicUniformBuffer},
        {10,compute,At1VkDescriptor_StorageBuffer},
        {11,compute,At1VkDescriptor_StorageBuffer},
    });
    G.world_uv_outputs=make_layout(c,{
        {0,compute,At1VkDescriptor_StorageBuffer},
        {1,compute,At1VkDescriptor_DynamicUniformBuffer},
    });
    G.world_uv_pl=make_raster_layout(c,{G.world_uv_inputs,G.world_uv_outputs});

    G.pc_color_entry = G.pc_dual_source ? "fs_pc_dual_color_only" : "fs_pc_color_only";
    G.pc_depth_entry = G.pc_dual_source ? "fs_pc_dual" : "fs_pc_material";
    G.render_module = at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterMaterial);
    if (!G.render_module) return false;
    G.raster_utility_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterUtility);
    if(!G.raster_utility_module) return false;
    if(const auto *disable=std::getenv("AT1_GPU_EFFECT_CAMERA");
       (!disable || std::string_view(disable)!="0") && g_native_color_state &&
       at1VkDeviceHasFeature(c.device,At1VkFeatureName_ExactEffectProjection))
        G.effect_projection_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_EffectProjection);
    if (G.local_color_pl) {
        G.local_color_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_Ct24Local);
        G.local_screen_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterScreenLocal);
        if (!G.local_color_module || !G.local_screen_module) return false;
    }
    if (G.covered_field_pl) {
        G.covered_field_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterCoveredField);
        G.map_local_module=at1VkLoadShaderProgram(c.device,At1VkShaderProgram_RasterMapLocal);
        if (!G.covered_field_module || !G.map_local_module) return false;
    }
    return true;
}
} // namespace internal
} // namespace ps2::renderer::gpu::hw
