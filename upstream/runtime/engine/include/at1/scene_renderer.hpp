#pragma once

#include "at1/effect_author.hpp"
#include "at1/vulkan_hse.hpp"
#include <map>

namespace at1::vulkan_scene {

// All views/materials remain owned by the session or the scene generation.
// The main scene (index 0) is already populated; effect surfaces must be
// explicitly cleared by their author before the first draw or sample.
struct EffectTarget {
    At1VkTexture color{}, depth{};
    At1VkDescriptorSet sampled{};
    std::uint32_t width{}, height{};
    std::uint32_t depth_max{};
    // Horizontal camera aperture. A wider view keeps the original pixel
    // aspect and vertical framing; the original design interval is centered.
    float x_scale{1};
};
struct EffectImage {
    std::uint16_t ordinal{};
    At1VkDescriptorSet sampled{};
};
struct EffectSnapshot {
    At1VkTexture color{}, depth{};
    At1VkDescriptorSet sampled{}, original{};
    bool local_color{}; // this target's coverage needs no snapshot backing
};
struct EffectPlan {
    struct Batch {
        Pass target;
        std::vector<Draw> draws;
    };
    struct Sprite {
        SpriteState state;
        std::uint64_t owner{},lifetime{};
        std::uint32_t author{};
        std::uint64_t part{};
        bool authored_clip{};
        std::uint64_t incarnation{}; // witnessed primitive reset, within the world generation
        bool operator==(const Sprite &) const = default;
    };
    std::vector<Vertex> vertices;
    std::vector<Sprite> sprites;
    std::vector<Batch> batches;

    // Call before publishing the output. The caller supplies a uniquely
    // owned vertex upload range/buffer and the ordered scene encoder.
    bool record(const Painter &painter, At1VkEncoder encoder, At1VkBuffer buffer) const;
};

// Owns geometry validation, homogeneous projection, scissor conversion,
// triangulation, immutable vertex residency and ordered render-pass construction
// for every native scene author. Source adapters supply values; they neither upload vertices nor
// interpret device materials. Resource and material owners supply their
// already validated bindings and policies here.
class SceneRenderer {
public:
    // The device is borrowed for this generation. Resetting the outer
    // render session destroys this owner; published recordings keep their own
    // references to the immutable ranges they already received.
    explicit SceneRenderer(At1VkDevice device) noexcept;
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer &) = delete;
    SceneRenderer &operator=(const SceneRenderer &) = delete;

    // Upload a compiled vertex stream, returning one owned GPU buffer reference
    // and its immutable byte offset.
    // Exact repeat streams reuse their original range; small new streams append
    // to a bounded page, otherwise an independent mapped buffer is uploaded.
    // A successful cache insertion may take the vector's storage. This method
    // never chooses materials, targets, ordering or motion identities.
    At1VkBuffer upload(std::vector<Vertex> &vertices,std::uint64_t max_buffer_size,
                      std::uint64_t &offset);

    bool prepare_instances(EffectPlan &,const MaterialPipeline &);

    // Preparation has no device side effects. A refused group cannot publish
    // partial geometry, retire an original author or mutate a render target.
    static std::optional<EffectPlan> compile(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        hse_geometry::Trig trig = {}, std::span<const EffectSnapshot> snapshots = {},
        std::optional<std::span<const EffectPlan::Sprite>> previous_sprites = {});

    // A complete direct scene begins with its own clear and contains only
    // mesh/quad authors. Retain each emitted author's exact index for motion
    // tracking instead of inferring identities from material coincidences.
    static bool accepts_direct(const effect_author::Group &source);
    // Any surviving primitive covers each pixel at most once per logical draw.
    static bool rectangular_coverage(const effect_author::SurfaceDraw &) noexcept;
    static std::optional<EffectPlan> compile_direct(const effect_author::Group &source,
        std::span<const EffectTarget> targets, std::span<const EffectImage> images,
        std::span<std::size_t> author_indices, hse_geometry::Trig trig = {});

private:
    friend class EffectRenderer;
    // One prepare operation owns the append ranges until this batch ends.
    // Flush before publishing or recording its leases; old ranges are never
    // rewritten, including when a batch rolls over to another page.
    class SpriteBatch {
    public:
        SpriteBatch(SceneRenderer &,const MaterialPipeline &);
        ~SpriteBatch();
        SpriteBatch(const SpriteBatch &)=delete;
        SpriteBatch &operator=(const SpriteBatch &)=delete;
        std::shared_ptr<const SpriteParameters> prepare(const EffectPlan::Sprite &,bool sampled=false);
    private:
        friend class SceneRenderer;
        void write(std::uint32_t offset,const SpriteState &);
        void flush();
        SceneRenderer &owner_;
        const MaterialPipeline &materials_;
        std::uint32_t first_{},bytes_{};
    };
    SpriteBatch sprite_batch(const MaterialPipeline &materials) { return {*this,materials}; }
    std::shared_ptr<const SpriteParameters> sprite(const MaterialPipeline &,const EffectPlan::Sprite &,
                                                 bool sampled,SpriteBatch &);
    static constexpr std::uint32_t sprite_page_bytes=256*1024;
    static constexpr std::size_t vertex_cache_slots=8;
    struct CachedVertices {
        std::vector<Vertex> data;
        At1VkBuffer buffer{};
        std::uint64_t offset{}, last{};
        std::size_t hash{};
    };
    static bool cacheable(const std::vector<Vertex> &) noexcept;
    bool probe_vertices(const std::vector<Vertex> &) noexcept;
    static std::size_t vertex_hash(std::span<const Vertex>) noexcept;
    At1VkBuffer reuse(std::span<const Vertex>,std::size_t &hash,std::uint64_t &offset) noexcept;
    void remember(std::vector<Vertex> &,std::size_t hash,At1VkBuffer,std::uint64_t offset) noexcept;
    At1VkBuffer stream(std::span<const Vertex>,std::uint64_t max_buffer_size,std::uint64_t &offset);

    struct SpriteKey {
        std::uint64_t owner{};std::uint32_t author{};std::uint64_t part{};
        auto operator<=>(const SpriteKey &) const=default;
    };
    struct ResidentSprite {
        SpriteState state;
        std::uint64_t lifetime{};
        bool authored_clip{};
        std::shared_ptr<const SpriteParameters> parameters;
        std::uint64_t incarnation{};
    };
    std::map<SpriteKey,ResidentSprite> sprites_;
    At1VkBuffer unit_quad_{},sprite_page_{};
    At1VkDescriptorSet sprite_group_{};
    std::uint32_t sprite_tail_{};
    std::uint64_t sprite_epoch_{};
    At1VkDevice device_{};
    std::uint64_t upload_alignment_{4};
    std::uint32_t sprite_stride_{};
    At1VkBuffer vertex_page{};
    std::uint64_t vertex_tail{};
    std::array<CachedVertices,vertex_cache_slots> vertex_cache;
    CachedVertices *recent_vertices{};
    std::uint64_t vertex_age{};
    unsigned vertex_misses{}, vertex_skip{};
};

} // namespace at1::vulkan_scene
