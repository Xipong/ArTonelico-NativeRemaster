#pragma once

#include "at1/material_pipeline.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace at1::vulkan_scene {

struct TextureExtent { std::uint32_t width{}, height{}; };

// Validate immutable authored pixels and their sampling contract before
// allocating or compiling geometry that may retire the original producer.
std::optional<TextureExtent> texture_extent(const effect_author::Image &) noexcept;

// Owns one decoded, immutable image on the device. Upload normally takes
// straight RGBA8; already-premultiplied sources explicitly skip conversion.
// The encoding determines what the fragment shader samples.
// Share group() between passes and poses. A new image revision gets a new
// object, never a write to a texture referenced by prior queued work.
class ImageMaterial {
public:
    enum class Encoding { premultiply, preserve_straight, already_premultiplied };
    ImageMaterial() = default;
    ~ImageMaterial();
    ImageMaterial(const ImageMaterial &) = delete;
    ImageMaterial &operator=(const ImageMaterial &) = delete;
    // Tightly packed RGBA8 levels, largest first.
    bool upload(const MaterialPipeline &materials, At1VkDevice device,
                std::uint32_t width, std::uint32_t height,
                std::span<const std::byte> rgba, bool linear,Encoding encoding=Encoding::premultiply,
                unsigned repeat_axes=0, unsigned mip_count=1);
    At1VkDescriptorSet group() const noexcept { return group_; }
    bool supports(Paint paint) const noexcept {
        return group_ && paint<Paint::count &&
            (encoding_==Encoding::preserve_straight)==samples_straight(paint);
    }

private:
    friend class TextureResourceManager;
    bool reuse_texture(const MaterialPipeline &, At1VkDevice, const ImageMaterial &, bool linear);
    bool upload_reusing(const MaterialPipeline &, At1VkDevice,
                        std::uint32_t, std::uint32_t, std::span<const std::byte>,
                        bool, Encoding, std::uint32_t max_extent, std::vector<std::byte> &scratch,
                        unsigned repeat_axes=0, unsigned mip_count=1);
    At1VkTexture texture_{};
    At1VkDescriptorSet group_{};
    Encoding encoding_=Encoding::premultiply;
};

// A sampled color/depth attachment pair, owned by the resource manager.
// The scene owner supplies clear/order/depth interpretation separately.
struct TextureSurface {
    At1VkTexture color{}, depth{};
    At1VkDescriptorSet sampled{};
    TextureExtent extent{};
    TextureSurface() = default;
    ~TextureSurface();
    TextureSurface(const TextureSurface &) = delete;
    TextureSurface &operator=(const TextureSurface &) = delete;
};

// Owns immutable image upload, decoding, cache identity and eviction for a
// device/material generation. Render plans retain returned images (or Vulkan
// bindings), so eviction never rewrites a texture referenced by queued work.
// The device and material pipeline must outlive this owner.
class TextureResourceManager {
public:
    static constexpr std::size_t max_images = 64;
    static constexpr std::uint64_t image_budget = 32ull << 20;
    static constexpr std::size_t max_surfaces = 8;
    static constexpr std::uint64_t surface_budget = 96ull << 20;

    TextureResourceManager(const MaterialPipeline &, At1VkDevice);
    TextureResourceManager(const TextureResourceManager &) = delete;
    TextureResourceManager &operator=(const TextureResourceManager &) = delete;
    bool ready() const noexcept { return max_extent_ != 0; }
    // Validate the whole active set first. Failure leaves caller output
    // untouched, while any completed uploads remain reusable cache entries.
    bool acquire(std::span<const effect_author::Image>, hse_source::Opacity,
                 std::span<std::shared_ptr<ImageMaterial>>);
    // Reserve the whole active attachment set and retire superseded cached
    // extents before allocation. Inactive surfaces stay warm only within the
    // remaining budget. Callers retain Vulkan views when publishing work
    // beyond the next resource transaction.
    bool accepts_surfaces(std::span<const TextureExtent> sizes,
                          std::span<const TextureExtent> snapshots = {}) const noexcept {
        return surface_bytes(sizes,snapshots).has_value();
    }
    bool prepare_surfaces(std::span<const TextureExtent>, std::span<const TextureExtent> snapshots = {});
    const TextureSurface *surface(std::size_t slot) const noexcept {
        return slot < surfaces_.size() ? surfaces_[slot].get() : nullptr;
    }
    // A zero extent reserves no snapshot for that destination slot.
    const TextureSurface *snapshot(std::size_t slot) const noexcept {
        return slot < snapshots_.size() ? snapshots_[slot].get() : nullptr;
    }
    void reset() noexcept;

private:
    struct ImageKey {
        const void *pixels{};
        std::uint64_t generation{};
        std::uint32_t mode{}, alpha{};
        bool operator==(const ImageKey &) const = default;
    };
    struct ImageHash {
        std::size_t operator()(const ImageKey &key) const noexcept {
            auto hash=std::hash<const void *>{}(key.pixels);
            const auto mix=[&](auto part) {
                hash ^= std::hash<decltype(part)>{}(part)+0x9e3779b9u+(hash<<6)+(hash>>2);
            };
            mix(key.generation);mix(key.mode);mix(key.alpha);
            return hash;
        }
    };
    struct CachedImage {
        ImageKey key;
        effect_author::Image source; // pins pointer identity until eviction
        std::shared_ptr<ImageMaterial> gpu;
        std::uint64_t bytes{};
    };
    static constexpr unsigned linear_sampler_bit=1u<<2;
    static ImageKey image_key(const effect_author::Image &, hse_source::Opacity) noexcept;
    static ImageKey sampling_peer(ImageKey key) noexcept {
        key.mode^=linear_sampler_bit;
        return key;
    }
    std::shared_ptr<ImageMaterial> cached_material(const ImageKey &);
    std::shared_ptr<ImageMaterial> material(const effect_author::Image &, TextureExtent,
                                           hse_source::Opacity, const ImageKey &);
    std::optional<std::uint64_t> surface_bytes(std::span<const TextureExtent>,
                                               std::span<const TextureExtent>) const noexcept;
    std::unique_ptr<TextureSurface> make_surface(TextureExtent, bool snapshot, bool needs_depth) const;
    const MaterialPipeline &materials_;
    At1VkDevice device_{};
    std::uint32_t max_extent_{};
    std::list<CachedImage> cache_; // newest first
    std::unordered_map<ImageKey,decltype(cache_)::iterator,ImageHash> image_index_;
    std::vector<hse_source::Pixel> expanded_scratch_;
    std::vector<std::byte> premultiply_scratch_;
    std::array<std::unique_ptr<TextureSurface>,max_surfaces> surfaces_;
    std::array<std::unique_ptr<TextureSurface>,max_surfaces+1> snapshots_;
    std::uint64_t cached_bytes_{};
};

} // namespace at1::vulkan_scene
