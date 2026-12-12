#pragma once

#include "includes.hpp"

namespace ps2::renderer::gpu::hw {
namespace internal {}
using namespace internal;

extern std::uint64_t g_memlog_every;
extern bool g_memlog;
namespace memlog {

struct Interval {
    std::uint64_t upload_bytes{}, sub_upload{}, max_upload{};
    std::uint64_t sub_passes{}, max_passes{}, max_inflight{};
};
extern Interval interval;

inline At1VkRenderPass begin_render(At1VkEncoder encoder, const At1VkRenderPassDescriptor *desc) {
    if (g_memlog) ++interval.sub_passes;
    return at1VkEncoderBeginRenderPass(encoder, desc);
}

// The process's resident memory in MB (the title bar's number, host/window.cpp resident_mb) and the memory it has committed (Windows: the private bytes, Linux: VmData).
double resident_mb();

// Linux only (zeros elsewhere): where the resident memory sits. anon = memory the process and the driver allocated, file = mapped files (the program, libraries), shmem = shared mappings.
struct Split {
    double anon = 0, file = 0, shmem = 0, commit = 0;
    long threads = 0;
};
Split split_mb();

}  // namespace memlog

namespace internal {
inline constexpr std::uint32_t kSetupWords = kSceneRasterWords, kHwSetup = 60;
inline constexpr std::uint32_t kHwReplacement = 53;

inline float f(std::uint32_t u) {
    float v;
    std::memcpy(&v, &u, 4);
    return v;
}

inline At1VkStringView sv(const char *s) { return At1VkStringView{s, AT1_VK_STRLEN}; }

struct Vtx {
    float x, y, z, r, g, b, a, s, t, q, fog;
    std::uint32_t si;
};
static_assert(sizeof(Vtx) == 48);

// Two exact quantized XY and color keys, followed by the immutable raster
// attributes. Integer shader interpolation needs neither FP64 nor a new
// descriptor set. A page is uploaded once per admitted source interval.
struct EffectMorphVertex {
    std::array<std::uint32_t,4> endpoints;
    float z;
    std::array<std::uint32_t,4> chart;
    float s,t,q,fog;
    std::uint32_t si;
};
static_assert(sizeof(EffectMorphVertex)==56);

struct EffectPerspectiveVertex {
    std::array<std::uint32_t,4> numerator;
    float z;
    std::array<std::uint32_t,4> chart;
    float s,t,q,fog;
    std::uint32_t si;
    std::array<std::uint32_t,2> colors;
    std::uint32_t weights;
};
static_assert(sizeof(EffectPerspectiveVertex)==68);

struct EffectCameraVertex {
    scene_source::Vector from,to;
    std::array<std::uint32_t,4> chart;
    std::array<std::uint32_t,2> colors;
    std::array<float,3> st0,st1;
    std::uint32_t fog_keys,si,mode;
};
static_assert(sizeof(EffectCameraVertex)==92);
struct EffectCameraUniform {
    scene_source::Matrix projector;
    std::array<float,4> sample;
};
static_assert(sizeof(EffectCameraUniform)==80);

// How one setup (one state of the chip's registers) is drawn by the card.
enum Factor { kZero, kOne, kInvSrcA = 3 };
extern bool g_native_color_state;
enum class SurfaceSampling { none, level_zero, fixed_point };

struct Look {
    bool ok = false, skip = false, two_pass = false, zwrite = false;
    const char *why = "";
    std::uint32_t src = kOne, dst = kZero, op = 0;  // blend: factors and operation (0 add, 1 subtract, 2 reverse subtract)
    bool blend = false;
    std::uint32_t premul = 0;  // 1 the shader outputs floor(Cs * C) itself and the card only adds it, 2 the same with the next integer up (the subtract form)
    std::uint32_t ztest = 0;  // 0 always, 1 greater or equal, 2 greater
    std::uint32_t mask = 15;  // colour write mask: 1 red, 2 green, 4 blue, 8 alpha
    bool scene_rgba8 = false;
    bool stock_level_zero = false; // Screen samples only its ordinary decoded level-zero image
    SurfaceSampling surface_sampling = SurfaceSampling::none;
    bool native_compose = false;
    bool direct_color = false; // byte attachment writes without destination preparation
    bool sloped_depth = false;
    bool fused_afail = false; // pipeline variant selected only while encoding a proven snapshot pair
    bool hardware_z = false; // exact Z32 compare via the certified Depth32Float view
    bool live_exact_depth = false; // integer Z sampled without an integer render attachment
    bool captured_band = false; // fixed UVs into a sealed display band
    bool surface_rgb = false;
    bool solid_screen = false; // constant RGBA and raw Z, with no fragment-side operations
    bool ct24_pair = false; // render-time fusion of a covering source and its same-chart blend
    bool ct24_sprite = false; // textured Screen color with no depth or coverage side effects
    bool ct24_depth_sprite = false; // writes sampled RGB and both flat depth representations
    bool reads_fork_alpha = false; // first CT24 draw reads alpha from the preceding generation
    bool translated_effect = false; // selected direct draw, firstInstance carries a certified XY shift
    bool morphed_effect = false; // selected direct draw, firstInstance carries a certified Q16 phase
    bool perspective_effect = false; // rational homogeneous interpolation of the same Q16 phase
    bool camera_effect = false; // resident local geometry and one sampled camera table index
    bool operator==(const Look &o) const {
        return ok == o.ok && skip == o.skip && two_pass == o.two_pass && zwrite == o.zwrite && src == o.src && dst == o.dst && op == o.op && blend == o.blend && premul == o.premul && ztest == o.ztest && mask == o.mask && scene_rgba8 == o.scene_rgba8 && native_compose == o.native_compose && direct_color == o.direct_color && sloped_depth == o.sloped_depth && solid_screen == o.solid_screen && ct24_sprite == o.ct24_sprite && ct24_depth_sprite == o.ct24_depth_sprite && surface_rgb == o.surface_rgb && stock_level_zero == o.stock_level_zero && captured_band == o.captured_band && ct24_pair == o.ct24_pair && surface_sampling == o.surface_sampling && translated_effect == o.translated_effect && morphed_effect == o.morphed_effect && perspective_effect == o.perspective_effect && camera_effect == o.camera_effect;
    }
};

// One pipeline for the proven opaque, flat, untextured Screen replacement.
Look fork_alpha_look();

// On byte color targets, only integer coefficients in {-1,0,1}
// can go through UNORM blending without approximating GS division or
// clamping an intermediate. Destination alpha on CT24 is exactly 0x80.
// A=B and FIX=0 cancel even when the source alpha exceeds 0x80.
bool exact_unit_blend(const std::uint32_t *s, Look &l);

// The ordinary byte source has RGB/alpha in [0,255]. For unit coefficients,
// or a source-only product followed by +/- destination, native UNORM blend
// can exactly do the final ordered operation. Preclamping a nonnegative
// product at 255 is equivalent to clamping Cs*C+Cd or Cd-Cs*C at the end.
// Other GS equations (including fractional destination factors) still need
// their exact integer destination read.
enum class BlendSource { screen, world, world_byte_fog };
unsigned native_attachment_blend(const std::uint32_t *s,Look &l,BlendSource source=BlendSource::screen);

// All valid material states have one native owner. The fixed-function path
// remains a specialization; states requiring destination bits use the same
// geometry and native attachments with an ordered integer composition pass.
Look classify(const std::uint32_t *s, bool decodable);

// The untextured Screen shader compares the interpolated vertex alpha before
// FBA. A sprite has one color, and a triangle with equal vertex alphas has
// the same byte at every covered sample. Select the existing ALWAYS/NEVER
// material so color and depth writes use the ordinary single-pass masks.
bool resolve_screen_alpha(const ScenePrimitive &r,const SceneRasterState &source,
                         std::array<std::uint32_t,kSetupWords> &resolved);

struct Rect {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    bool empty() const { return x1 < x0 || y1 < y0; }
    void add(int ax0, int ay0, int ax1, int ay1) {
        x0 = std::min(x0, ax0), y0 = std::min(y0, ay0), x1 = std::max(x1, ax1), y1 = std::max(y1, ay1);
    }
};

struct Run {
    std::uint32_t first_vertex = 0, vertices = 0, shapes = 0;
    Look look;
    unsigned snapshot_afail = 0; // one shape and both previous planes copied at its raster frontier
    unsigned flat_z_compare_mask = 0; // maximum certified raw destination for the D32 comparison
    bool flat_zero_depth = false; // ordinary flat zero with GEQUAL
    std::uint32_t scissor[4] = {};
    // Split fixed-shape draws use vertices / shapes. Only the general
    // recorder needs a list because it can mix triangles and quads.
    std::vector<std::uint8_t> counts;
    std::shared_ptr<const struct EffectRaster> effect;

    void append_shapes(unsigned added,unsigned count) {
        assert((count==3 || count==6) && added%count==0);
        // A whole line has the same six-vertex stride. Store individual
        // boundaries only when a two-pass run mixes triangles and quads.
        if(look.two_pass && shapes) {
            if(counts.empty() && vertices!=shapes*count)
                counts.assign(shapes,static_cast<std::uint8_t>(vertices/shapes));
            if(!counts.empty())counts.insert(counts.end(),added/count,static_cast<std::uint8_t>(count));
        }
        vertices+=added;
        shapes+=added/count;
    }
};

// Fixed-function Z uses the depth attachment, not the R32Uint shadow.
inline bool scene_copy_exact_depth(const Look &look) {
    return look.native_compose && look.ztest != 0;
}

inline bool flat_attachment_compare(const Run &run,bool exact_float,std::uint32_t destination_bound) {
    return exact_float && run.shapes==1 && run.flat_z_compare_mask>=destination_bound;
}

bool snapshot_census_enabled();

void corner(std::vector<Vtx> &out, float x, float y, double z, std::uint32_t colour, float s, float t, float q, float fog, std::uint32_t si);

// GPU command buckets are bounded so their storage and dispatch sizes never
// depend on an untrusted source count. Matches the native WorldIndirectBlock layout.
inline constexpr unsigned world_indirect_limit=128;
// Original corner addresses refer to the immutable resident geometry page.
// Ambiguous quantization still executes the same device arithmetic without
// uploading all three object-space positions again at each emitted vertex.
struct PairedWorldVertex {
    std::array<std::uint32_t,4> sources; // three local addresses, conservative Z16 ceiling
    std::array<std::uint32_t,4> color;
    std::array<float,4> stq;
    std::array<std::uint32_t,4> data;
};
static_assert(sizeof(PairedWorldVertex)==64);
struct WorldVisibilityInput {
    std::array<float,4> low{},high{};
    std::array<std::uint32_t,4> scissor{},geometry{};
};
struct WorldIndirectBlock {
    std::array<std::uint32_t,4> header{};
    // One raster record per instance, followed by optional visibility inputs and bucket ranges.
    std::array<std::array<std::uint32_t,4>,6*world_indirect_limit> records{};
};
static_assert(sizeof(WorldVisibilityInput)==64);
static_assert(sizeof(WorldIndirectBlock)==16+world_indirect_limit*96);
inline constexpr std::uint64_t world_indirect_roster_offset=world_indirect_limit*32;
inline constexpr std::uint64_t world_indirect_roster_bytes=world_indirect_limit*sizeof(std::uint32_t);
inline constexpr std::uint64_t world_indirect_bytes=world_indirect_roster_offset+world_indirect_roster_bytes;
// Independent command windows let visibility for a whole ordered World
// section finish before rasterization consumes any of its chunks.
inline constexpr unsigned world_indirect_block_limit=64;
inline constexpr std::uint64_t world_indirect_storage_bytes=world_indirect_bytes*world_indirect_block_limit;

// The first four values mirror the shader World paths. Unlit models share
// the ordinary model parameters and use their own prepared vertex program.
enum class WorldPath : unsigned { field, model, particle, particle_model, unlit_model, none };
inline constexpr auto world_path_count=static_cast<unsigned>(WorldPath::none);
constexpr unsigned shader_world_path(WorldPath path) {
    if (path==WorldPath::unlit_model) return unsigned(WorldPath::model);
    return path==WorldPath::none ? 4u : unsigned(path);
}

// Draw-time PC pipeline index. Encoders alternate between few materials, so a
// direct-mapped front answers repeated selections without a bucket division or
// chain walk. The map owns every pipeline; clear() drops both views together.
class PcPipelineCache {
    struct Slot { std::uint64_t key{}; At1VkRenderPipeline pipeline{}; };
    std::unordered_map<std::uint64_t,At1VkRenderPipeline> pipelines_;
    std::array<Slot,64> recent_{};
    static unsigned slot(std::uint64_t key) noexcept {
        return unsigned((key*0x9e3779b97f4a7c15ull)>>58);
    }
public:
    At1VkRenderPipeline find(std::uint64_t key) {
        auto &recent=recent_[slot(key)];
        if (recent.pipeline && recent.key==key) return recent.pipeline;
        const auto found=pipelines_.find(key);
        if (found==pipelines_.end() || !found->second) return nullptr;
        recent={key,found->second};
        return found->second;
    }
    void emplace(std::uint64_t key,At1VkRenderPipeline pipeline) {
        if (pipelines_.emplace(key,pipeline).second) recent_[slot(key)]={key,pipeline};
    }
    auto begin() {return pipelines_.begin();}
    auto end() {return pipelines_.end();}
    void clear() {pipelines_.clear();recent_={};}
};

struct Gpu {
    Context *ctx = nullptr;
    At1VkDescriptorSetLayout render_layout = nullptr;
    At1VkPipelineLayout render_pl = nullptr;
    At1VkDescriptorSetLayout local_color_layout{};
    At1VkPipelineLayout local_color_pl{},covered_field_pl{};
    At1VkShaderModule covered_field_module{};
    At1VkShaderModule local_color_module{},local_screen_module{};
    At1VkDescriptorSetLayout sprite_ordered_layout{};
    At1VkRenderPipeline sprite_ordered_pipeline{};
    At1VkShaderModule map_local_module{};
    At1VkDescriptorSetLayout fork_alpha_layout = nullptr;
    At1VkPipelineLayout fork_alpha_pl = nullptr;
    At1VkDescriptorSetLayout world_layout = nullptr;
    At1VkDescriptorSetLayout world_camera_layout = nullptr;
    At1VkPipelineLayout world_pl = nullptr;
    At1VkDescriptorSetLayout map_ordered_target_layout{},paired_roster_inputs{};
    At1VkRenderPipeline map_ordered_pipeline{},map_ordered_stock{},unlit_ordered_pipeline{},unlit_ordered_stock{};
    At1VkRenderPipeline field_feedback_ordered{},field_feedback_stock{},field_color_interlock{};
    At1VkRenderPipeline unlit_ordered_repeat_over{},field_ordered_read_only{};
    bool map_ordered_local{};
    At1VkDescriptorSetLayout world_indirect_input{},world_indirect_output{};
    At1VkPipelineLayout world_indirect_pl{},world_indirect_compute_pl{},paired_roster_layout{},paired_vertex_layout{};
    At1VkComputePipeline world_indirect_compute{};
    At1VkBuffer world_indirect_commands{};
    At1VkDescriptorSet world_indirect_output_group{};
    bool world_indirect{},world_indirect_count{};
    At1VkDescriptorSetLayout world_uv_inputs{},world_uv_outputs{};
    At1VkPipelineLayout world_uv_pl{};
    At1VkComputePipeline world_uv_pipeline{};
    At1VkShaderModule render_module = nullptr;
    At1VkShaderModule raster_utility_module{},effect_projection_module{};
    At1VkDescriptorSetLayout scene_canvas_layout = nullptr;
    At1VkComputePipeline scene_canvas = nullptr;
    At1VkDescriptorSetLayout canvas_capture_layout{},canvas_replay_layout{};
    At1VkComputePipeline canvas_capture{},canvas_replay{};
    At1VkDescriptorSetLayout field_layout{};
    At1VkPipelineLayout field_pl{},world_feedback_pl{};
    At1VkBuffer field_samples{};
    At1VkRenderPipeline field_gather{},field_gather_d32{},field_ordered{},world_feedback_gather{},world_feedback_gather_stock{};
    bool field_dynamic_meta{};
    std::uint32_t field_storage_alignment{};
    std::uint32_t raster_view_alignment{};
    At1VkDescriptorSetLayout field_inputs_layout{};
    At1VkPipelineLayout field_fold_pl{};
    At1VkRenderPipeline field_fold{},field_fold_d32{};
    std::unordered_map<std::uint64_t,At1VkRenderPipeline> pipelines;
    std::array<std::unordered_map<std::uint64_t,At1VkRenderPipeline>,world_path_count> world_pipelines;
    const char *pc_color_entry{};
    const char *pc_depth_entry{};
    PcPipelineCache pc_pipelines;
    bool pc_dual_source{};
};
extern Gpu g_gpu;

At1VkBuffer make_buffer(Context &c, std::uint64_t size, At1VkBufferUsage usage);

At1VkBlendFactor factor_of(std::uint32_t f);

inline std::uint64_t pipe_key(const Look &l, bool depth_only,bool local_color=false) {
    return (l.blend ? 1u : 0u) | (l.src << 1) | (l.dst << 4) | (l.op << 7) | (l.ztest << 9) | ((l.zwrite ? 1u : 0u) << 11) | (l.mask << 12) | ((l.two_pass ? 1u : 0u) << 16) | ((depth_only ? 1u : 0u) << 17) | (std::uint32_t(l.direct_color)<<19) | (l.premul << 20) | ((l.scene_rgba8 ? 1u : 0u) << 23) | (std::uint32_t(l.sloped_depth) << 28) | (std::uint32_t(l.native_compose)<<29) | (std::uint32_t(l.fused_afail)<<30) | (std::uint32_t(l.hardware_z)<<31) | (std::uint64_t(l.live_exact_depth)<<32) |
        (std::uint64_t(l.reads_fork_alpha)<<33) | (std::uint64_t(l.solid_screen)<<34) | (std::uint64_t(l.ct24_sprite)<<35) | (std::uint64_t(local_color)<<36) | (std::uint64_t(l.ct24_depth_sprite)<<37) | (std::uint64_t(l.surface_rgb)<<38) | (std::uint64_t(l.stock_level_zero)<<39) | (std::uint64_t(l.captured_band)<<40) | (std::uint64_t(l.ct24_pair)<<41) | (std::uint64_t(l.surface_sampling)<<42) | (std::uint64_t(l.translated_effect)<<44) | (std::uint64_t(l.morphed_effect)<<45) | (std::uint64_t(l.perspective_effect)<<46) | (std::uint64_t(l.camera_effect)<<47);
}

inline bool writes_depth(const Look &l, bool depth_only) {
    return depth_only || (l.zwrite && !l.two_pass);
}

enum class PipelineUse { Draw, Collect };

inline auto &pipeline_cache(WorldPath path) {
    return path==WorldPath::none ? g_gpu.pipelines : g_gpu.world_pipelines[static_cast<unsigned>(path)];
}

inline constexpr At1VkVertexAttribute screen_attributes[]{
    {At1VkTextureFormat_RG32Float,   offsetof(Vtx,x),   0},
    {At1VkTextureFormat_R32Float,    offsetof(Vtx,z),   1},
    {At1VkTextureFormat_RGBA32Float, offsetof(Vtx,r),   2},
    {At1VkTextureFormat_RGB32Float,  offsetof(Vtx,s),   3},
    {At1VkTextureFormat_R32Float,    offsetof(Vtx,fog), 4},
    {At1VkTextureFormat_R32Uint,     offsetof(Vtx,si),  5},
};
inline constexpr At1VkVertexAttribute world_index{At1VkTextureFormat_R32Uint,0,0};
inline constexpr At1VkVertexAttribute world_candidate{At1VkTextureFormat_R32Uint,0,1};
inline constexpr At1VkVertexBufferLayout screen_stream{
    At1VkVertexStepMode_Vertex,sizeof(Vtx),std::size(screen_attributes),screen_attributes};
inline constexpr At1VkVertexAttribute effect_morph_attributes[]{
    {At1VkTextureFormat_RGBA32Uint, offsetof(EffectMorphVertex,endpoints),0},
    {At1VkTextureFormat_R32Float, offsetof(EffectMorphVertex,z),1},
    {At1VkTextureFormat_RGBA32Uint, offsetof(EffectMorphVertex,chart),2},
    {At1VkTextureFormat_RGB32Float, offsetof(EffectMorphVertex,s),3},
    {At1VkTextureFormat_R32Float, offsetof(EffectMorphVertex,fog),4},
    {At1VkTextureFormat_R32Uint, offsetof(EffectMorphVertex,si),5},
};
inline constexpr At1VkVertexBufferLayout effect_morph_stream{
    At1VkVertexStepMode_Vertex,sizeof(EffectMorphVertex),std::size(effect_morph_attributes),effect_morph_attributes};
inline constexpr At1VkVertexAttribute effect_perspective_attributes[]{
    {At1VkTextureFormat_RGBA32Uint, offsetof(EffectPerspectiveVertex,numerator),0},
    {At1VkTextureFormat_R32Float, offsetof(EffectPerspectiveVertex,z),1},
    {At1VkTextureFormat_RGBA32Uint, offsetof(EffectPerspectiveVertex,chart),2},
    {At1VkTextureFormat_RGB32Float, offsetof(EffectPerspectiveVertex,s),3},
    {At1VkTextureFormat_R32Float, offsetof(EffectPerspectiveVertex,fog),4},
    {At1VkTextureFormat_R32Uint, offsetof(EffectPerspectiveVertex,si),5},
    {At1VkTextureFormat_RG32Uint, offsetof(EffectPerspectiveVertex,colors),6},
    {At1VkTextureFormat_R32Uint, offsetof(EffectPerspectiveVertex,weights),7},
};
inline constexpr At1VkVertexBufferLayout effect_perspective_stream{
    At1VkVertexStepMode_Vertex,sizeof(EffectPerspectiveVertex),std::size(effect_perspective_attributes),effect_perspective_attributes};
inline constexpr At1VkVertexAttribute effect_camera_attributes[]{
    {At1VkTextureFormat_RGBA32Float,offsetof(EffectCameraVertex,from),0},
    {At1VkTextureFormat_RGBA32Uint,offsetof(EffectCameraVertex,chart),1},
    {At1VkTextureFormat_RG32Uint,offsetof(EffectCameraVertex,colors),2},
    {At1VkTextureFormat_RGB32Float,offsetof(EffectCameraVertex,st0),3},
    {At1VkTextureFormat_R32Uint,offsetof(EffectCameraVertex,fog_keys),4},
    {At1VkTextureFormat_R32Uint,offsetof(EffectCameraVertex,si),5},
    {At1VkTextureFormat_R32Uint,offsetof(EffectCameraVertex,mode),6},
    {At1VkTextureFormat_RGBA32Float,offsetof(EffectCameraVertex,to),7},
    {At1VkTextureFormat_RGB32Float,offsetof(EffectCameraVertex,st1),8},
};
inline constexpr At1VkVertexBufferLayout effect_camera_stream{
    At1VkVertexStepMode_Vertex,sizeof(EffectCameraVertex),std::size(effect_camera_attributes),effect_camera_attributes};
inline constexpr At1VkVertexBufferLayout world_stream{
    At1VkVertexStepMode_Vertex,sizeof(std::uint32_t),1,&world_index};

struct RasterProgramKey {
    At1VkPipelineLayout layout{};
    At1VkShaderModule vertex{},fragment{};
    std::string_view vertex_entry,fragment_entry;
    std::array<At1VkTextureFormat,2> formats{};
    std::array<std::uint32_t,2> masks{};
    At1VkTextureFormat depth{};
    std::uint32_t colors{},streams{};
    bool operator==(const RasterProgramKey &) const = default;
};
// Vulkan consumes descriptors synchronously. A startup request owns every
// pointed-to value until its compiler lane joins; shader/layout owners remain
// retained by the scene initialization scope.
struct RasterProgramSource {
    At1VkRenderPipelineDescriptor descriptor;
    At1VkFragmentState fragment;
    At1VkDepthStencilState depth{};
    std::array<At1VkColorTargetState,2> colors{};
    std::array<At1VkBlendState,2> blends{};
    std::array<At1VkVertexBufferLayout,2> streams{};
    static constexpr auto attribute_capacity=std::max({screen_stream.attributeCount,world_stream.attributeCount,
        effect_morph_stream.attributeCount,effect_perspective_stream.attributeCount,effect_camera_stream.attributeCount});
    std::array<std::array<At1VkVertexAttribute,attribute_capacity>,2> attributes{};
    explicit RasterProgramSource(const At1VkRenderPipelineDescriptor &source)
        : descriptor(source),fragment(*source.fragment) {
        assert(fragment.targetCount<=colors.size() && source.vertex.bufferCount<=streams.size());
        descriptor.fragment=&fragment;fragment.targets=colors.data();
        for(unsigned i=0;i<fragment.targetCount;++i) {
            colors[i]=source.fragment->targets[i];
            if(colors[i].blend) {blends[i]=*colors[i].blend;colors[i].blend=&blends[i];}
        }
        if(source.depthStencil) {depth=*source.depthStencil;descriptor.depthStencil=&depth;}
        descriptor.vertex.buffers=streams.data();
        for(unsigned i=0;i<source.vertex.bufferCount;++i) {
            streams[i]=source.vertex.buffers[i];
            assert(streams[i].attributeCount<=attributes[i].size());
            std::copy_n(streams[i].attributes,streams[i].attributeCount,attributes[i].begin());
            streams[i].attributes=attributes[i].data();
        }
    }
};
struct RasterProgram {
    RasterProgramKey key;
    At1VkRenderPipeline pipeline{};
    std::unique_ptr<RasterProgramSource> source;
};
extern std::vector<RasterProgram> raster_programs;
using RasterParameters=std::array<std::uint32_t,AT1_VK_RASTER_PARAMETER_WORDS>;
const char *stock_fragment(std::string_view entry);

// A source material is a small immutable value. Only initialization creates
// Vulkan programs; recording selects a precompiled signature and copies values.
At1VkRenderPipeline raster_material(At1VkRenderPipelineDescriptor &desc,
        const RasterParameters &parameters,PipelineUse use);

// This executor exists only during initialization. Bounded compiler lanes
// interleave shader families; publication waits for every required program.
unsigned raster_compiler_lanes(unsigned hardware,const char *override_lanes=nullptr);
std::vector<RasterProgram *> raster_compile_order(std::span<RasterProgram> programs);
void compile_raster_programs();

At1VkRenderPipelineDescriptor raster_descriptor(At1VkPipelineLayout layout,const char *vertex,
        std::span<const At1VkVertexBufferLayout> streams,const At1VkFragmentState &fragment,
        const At1VkDepthStencilState *depth);

At1VkRenderPipeline build_pipeline(const Look &l,bool depth_only,PipelineUse use,
                                  WorldPath path=WorldPath::none,bool local_color=false);

enum class FieldPipeline { gather, gather_d32, gather_world, gather_world_stock, fold, fold_d32, ordered };

At1VkRenderPipeline build_field_pipeline(FieldPipeline field,PipelineUse use,At1VkShaderModule shader=nullptr);

At1VkRenderPipeline pipeline_for(const Look &l, bool depth_only,
                                WorldPath path=WorldPath::none,bool local_color=false);

At1VkBlendFactor pc_factor(pc_material::Factor factor,bool dual);

// Every key describes a PC pipeline, independently of the source register
// encoding. References and fixed fade values remain material parameters.
std::uint64_t pc_pipeline_key(const pc_material::Material &material,
        const pc_material::CoveragePass &pass,WorldPath path,bool replacement);

enum class PairedMaterial : unsigned { none, ordinary, coverage, signed_over };

At1VkRenderPipeline pc_pipeline_for(const pc_material::Material &material,
        const pc_material::CoveragePass &pass,WorldPath path,bool replacement,PipelineUse use,
        bool indirect=false,bool covered_field=false,bool stock_level_zero=false,bool floating_input=false,bool repeat_modulate=false,
        bool covered_repeat=false,PairedMaterial paired=PairedMaterial::none,bool literal=false);

At1VkDescriptorSetLayout make_layout(Context &c, std::initializer_list<At1VkDescriptorSetLayoutEntry> entries);

At1VkDescriptorSet make_group(At1VkDevice device,At1VkDescriptorSetLayout layout,
        std::span<const At1VkDescriptorSetEntry> entries,At1VkStringView label=AT1_VK_STRING_VIEW_INIT);

At1VkPipelineLayout make_raster_layout(Context &c, std::initializer_list<At1VkDescriptorSetLayout> groups);

inline constexpr unsigned field_batch_max=16;
inline constexpr std::uint64_t field_sample_bytes=32u<<20;
using FieldMetadata=std::array<std::uint32_t,8+8*field_batch_max>;
// The surviving Screen field resolver reads immutable CPU metadata.
extern NativeParameterArena<std::tuple_size_v<FieldMetadata>, At1VkBufferUsage_Storage> field_params;
extern NativeParameterArena<8, At1VkBufferUsage_Uniform> canvas_replay_params;

struct FieldMetadataBinding {
    At1VkDescriptorSet group{};
    std::uint32_t offset{};
    explicit operator bool() const {return group!=nullptr;}
    void reset() {
        at1VkDescriptorSetRelease(group);
        *this={};
    }
};

class FieldMetadataGroups {
    At1VkBuffer page_{},samples_{};
    At1VkDescriptorSetLayout layout_{};
    std::uint64_t page_range_{};
    At1VkDescriptorSet page_group_{};
public:
    FieldMetadataGroups()=default;
    FieldMetadataGroups(const FieldMetadataGroups &)=delete;
    ~FieldMetadataGroups() { reset(); }
    void reset() {
        if (page_group_) at1VkDescriptorSetRelease(std::exchange(page_group_,nullptr));
        page_=samples_=nullptr;
        layout_=nullptr;
        page_range_=0;
    }

    FieldMetadataBinding bind(const FieldMetadata &words) {
        auto &c=*g_gpu.ctx;
        return bind(field_params.upload(c.device,words));
    }

    FieldMetadataBinding bind(NativeBufferSlice meta) {
        if (!meta.buffer) return {};
        auto &c=*g_gpu.ctx;
        const bool use_page=g_gpu.field_dynamic_meta && meta.offset<=UINT32_MAX;
        if (use_page && page_group_ && page_==meta.buffer && page_range_==meta.size &&
            samples_==g_gpu.field_samples && layout_==g_gpu.field_layout) {
            at1VkDescriptorSetAddRef(page_group_);
            return {page_group_,static_cast<std::uint32_t>(meta.offset)};
        }
        At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        meta.bind(entries[0]);
        if (use_page) entries[0].offset=0; // actual slice selected at bind time
        entries[1].binding=1; entries[1].buffer=g_gpu.field_samples; entries[1].size=field_sample_bytes;
        const auto group=make_group(c.device,g_gpu.field_layout,entries,sv("native field metadata"));
        if (!group || !use_page) return {group,0};
        // Cache holds the page's exact buffer reference. An older group is
        // still pinned by an admitted or encoded batch across rollover.
        if (page_group_) at1VkDescriptorSetRelease(page_group_);
        page_=meta.buffer; page_range_=meta.size; page_group_=group;
        samples_=g_gpu.field_samples;layout_=g_gpu.field_layout;
        at1VkDescriptorSetAddRef(group);
        return {group,static_cast<std::uint32_t>(meta.offset)};
    }
};

// Keep temporary pipeline inputs alive from signature collection through the
// compiler join. No startup handles or callable work escape into a game frame.
struct FixedRasterInputs {
    At1VkShaderModule ordered{}, signed_color{};
    At1VkPipelineLayout map_layout{},sprite_layout{};
    At1VkShaderModule map_shader{}; // borrowed from ordered or g_gpu.map_local_module
    ~FixedRasterInputs() {
        if (sprite_layout) at1VkPipelineLayoutRelease(sprite_layout);
        if (map_layout) at1VkPipelineLayoutRelease(map_layout);
        if (signed_color) at1VkShaderModuleRelease(signed_color);
        if (ordered) at1VkShaderModuleRelease(ordered);
    }
    FixedRasterInputs() = default;
    FixedRasterInputs(const FixedRasterInputs &) = delete;
    FixedRasterInputs &operator=(const FixedRasterInputs &) = delete;
};

bool prepare_field_inputs(FixedRasterInputs &inputs,bool interlock);

void field_materials(const FixedRasterInputs &inputs,PipelineUse use);

At1VkDescriptorSet create_field_inputs(At1VkTexture color,At1VkTexture raw,At1VkTexture raster);

bool build_layouts(Context &c);

} // namespace

} // namespace ps2::renderer::gpu::hw
