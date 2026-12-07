#pragma once
// Native painter HD consumer. No emulator/device dependency and no GPU readback.
#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>
#include "at1_resource_identity.hpp"

namespace ps2::renderer::gpu::hw::native_image { struct ImagePixels; struct Palette; struct Texture; }

namespace at1::asset_input { class File; }
namespace at1::hd {
struct Request {
    std::uint64_t tex0 = 0, texa = 0, clamp = 0;
    bool mipmapped = false;
    bool operator==(const Request &) const = default;
};
// This describes the selected replacement, not the original game's AssetId.
// A PCSX2-compatible content key alone cannot certify a source asset identity.
enum class OverrideLayer : std::uint8_t { none, user_hd, native_fix, localization };
const char *override_layer_name(OverrideLayer);
struct OverrideSource {
    std::filesystem::path path;
    OverrideLayer layer = OverrideLayer::none;
    std::string key{}; // normalized identity of this selected file
    std::shared_ptr<asset_input::File> bank{};
    std::uint32_t offset{}, bytes{}, bank_bytes{}; // exact original DDS extent in the installed bank
};
class OverrideResolver {
    static constexpr std::size_t signature_count = 1u << 14;
public:
    struct Counts { std::size_t user_hd = 0, native_fix = 0, localization = 0; };
    // Exact-key precedence: localization > native correction > user HD.
    // An absent key selects the original owned image. A selected
    // corrupt file must NOT fall through to a lower-priority language/artwork.
    // Indexes names only; DDS data remains demand-loaded by Consumer.
    void configure(const std::string &user_hd, const std::string &localization = {},
                   const std::string &native_fixes = {});
    const OverrideSource *resolve(const std::string &key, const std::string &source_key = {}) const;
    // The compatible filename stores TEX0.PSM/TW/TH (bits 20..33) in its low 14 bits.
    bool may_have_compatible_key(std::uint64_t tex0) const {
        return compatible_keys_[(tex0 >> 20) & (signature_count-1)];
    }
    bool source_keys() const { return source_keys_; }
    std::size_t indexed() const { return paths_.size(); }
    const Counts &counts() const { return counts_; }
    std::vector<const OverrideSource *> localization_sources() const;
private:
    std::unordered_map<std::string,OverrideSource> paths_;
    Counts counts_;
    std::bitset<signature_count> compatible_keys_;
    bool source_keys_ = false;
};
// Per selected replacement, never inferred from dimensions, PSM or draw kind.
// Both profiles preserve exact DDS texels/alpha; only painted2d overrides taps.
enum class ArtProfile : std::uint8_t { original_filter, painted2d, model };
// Only the immutable words can be shared; the selected Image owns its own
// header/geometry, source and sampling policy even for byte-identical payloads.
class BlockPayload {
    std::shared_ptr<const std::uint32_t> words_;
    std::size_t count_{};
    std::span<const std::uint32_t> view() const { return {words_.get(),words_ ? count_ : 0}; }
public:
    BlockPayload() = default;
    explicit BlockPayload(std::vector<std::uint32_t> words)
        : BlockPayload(std::make_shared<const std::vector<std::uint32_t>>(std::move(words))) {}
    explicit BlockPayload(std::shared_ptr<const std::vector<std::uint32_t>> words)
        : words_(words,words ? words->data() : nullptr), count_(words ? words->size() : 0) {}
    BlockPayload(const std::shared_ptr<const std::uint32_t[]> &words,std::size_t count)
        : words_(words,words.get()), count_(count) {}
    BlockPayload &operator=(std::vector<std::uint32_t> words) { return *this=BlockPayload(std::move(words)); }
    std::weak_ptr<const void> storage_identity() const { return words_; }
    auto size() const { return view().size(); }
    auto data() const { return view().data(); }
    auto empty() const { return view().empty(); }
    auto begin() const { return view().begin(); }
    auto end() const { return view().end(); }
    auto operator[](std::size_t index) const { return view()[index]; }
    auto back() const { return view().back(); }
    auto front() const { return view().front(); }
    bool operator==(std::span<const std::uint32_t> other) const {
        return std::equal(begin(),end(),other.begin(),other.end());
    }
    bool operator==(const BlockPayload &other) const { return (words_==other.words_ && size()==other.size()) || *this==other.view(); }
};
struct Image {
    std::string key;
    std::uint32_t width = 0, height = 0, format = 0; // 1=BC1, 2=BC2, 3=BC3, 4=RGBA8, 5=BGRA8, unorm (not sRGB)
    BlockPayload blocks; // exact base level, little endian
    OverrideSource source; // assigned by lookup, unknown for a bare parse_dds
    ArtProfile art_profile = ArtProfile::original_filter;
};
struct TextureRect {
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    bool operator==(const TextureRect &) const = default;
};
// Immutable, owned material for native UI composition. Pixels are 0xAABBGGRR,
// with raw GS alpha: 0x80 is unity and values above it remain representable.
// TEXA/AEM and the selected palette have been applied exactly as by gs.wgsl;
// TCC/TFX, vertex colour, alpha testing and blending still belong to the draw.
struct TextureSnapshot {
    std::uint32_t width = 0, height = 0; // actual material resolution
    std::uint32_t source_width = 0, source_height = 0; // full TEX0 dimensions
    TextureRect source_rect; // nonempty GS texel rectangle covered by pixels
    std::vector<std::uint32_t> pixels;
    OverrideSource source; // layer==none for original uploaded pixels
    ArtProfile art_profile = ArtProfile::original_filter;
};
enum class SnapshotStatus : std::uint8_t {
    ready, unsupported_format, unsupported_mipmap,
    invalid_dimensions, invalid_region, invalid_palette, unknown_texel,
    unknown_palette, replacement_unavailable, allocation_failure
};
// Word 7 of the native HD descriptor keeps format in its low byte. Sampling
// policy belongs to this replacement descriptor, NOT the original GS setup.
inline constexpr std::uint32_t art_nearest_bit = 0x100u;
inline std::uint32_t art_descriptor_format(ArtProfile profile, std::uint32_t format) {
    return format | (profile == ArtProfile::painted2d ? art_nearest_bit : 0u);
}
// This proves exact owned image/palette content equivalence inside the
// selected package, NOT EE pointer lineage or uniqueness across the whole disc.
struct SourceMatch {
    enum class Status { unresolved, unique_package_content, ambiguous };
    Status status = Status::unresolved;
    const at1::resources::SourceAsset *asset = nullptr;
    std::uint32_t picture = 0;
};
struct Stats {
    // Filename-only misses are not refusals. Incoherent/unsupported count
    // attempted compatible hashes, not requests prefiltered by the names.
    // dds_read_bytes counts bytes returned to header/base-level consumers,
    // including partial failed reads; it is not an OS/physical disk I/O counter.
    std::uint64_t lookup = 0, hit = 0, load = 0, draw = 0, reject = 0,
                  incoherent = 0, unsupported = 0, bad_dds = 0, evict = 0,
                  cache_pressure = 0, over_budget = 0, dds_read_bytes = 0;
    // Completed serializations of an owned pixel region for an external filename.
    std::uint64_t streamed = 0, queue_full = 0, pixel_digest_scans = 0;
    std::size_t cachebytes = 0; // resident payload bytes, not the sum over logical keys
};
std::string normalize_name(const std::string &name); // empty for unsupported/malformed base names
Image parse_dds(std::span<const std::uint8_t> bytes); // throws on corrupt/unsupported input
std::uint32_t decode_texel(const Image &, std::uint32_t x, std::uint32_t y); // CPU oracle

class Consumer {
public:
    static constexpr std::size_t default_budget = 64u << 20;
    enum class UserHdLoading { immediate, background };
    Consumer();
    explicit Consumer(std::size_t budget, std::size_t locale_cap = 0);
    ~Consumer();
    // Independent roots: locale > native corrections > user HD, by exact key.
    // A selected corrupt file is refused; another artwork layer cannot replace it.
    // Empty roots select the original owned images.
    // Explicit invalid roots are errors, never silent no-pack.
    // Locale root is the DDS directory, NOT its parent/manifest (validated at export).
    void configure(const std::string &absolute_utf8_root, const std::string &locale_utf8_root = {},
                   const std::string &native_fixes_utf8_root = {},
                   UserHdLoading = UserHdLoading::immediate);
    // Startup only. Reserve a bounded immutable working set for localized UI
    // without deferring translation to a later frame or displacing live art.
    void prepare_localization();
    // Render owner calls once after the source frame, so a file that finishes
    // mid-frame cannot change later draws of the same image in that frame.
    // Background arrivals retain images used by that source frame even when
    // the GPU has copied their bytes and no longer holds a shared Image.
    void publish_ready(std::uint64_t intervals=1);
    bool enabled() const { return enabled_; }
    bool source_keys() const { return overrides_.source_keys(); }
    // A compatible filename must match the source format and dimensions.
    // AssetId filenames instead require a match against authored content.
    bool may_replace(std::uint64_t tex0) const {
        return enabled_ && (source_keys() || overrides_.may_have_compatible_key(tex0));
    }
    void bind_sources(std::shared_ptr<const at1::resources::SourceCatalog>);
    SourceMatch source_match_native(const Request &, const ps2::renderer::gpu::hw::native_image::Texture &);
    std::uint64_t generation() const { return generation_; }
    void reset(); // Drop selections tied to a previous source registry.
    // Source-owned materials carry their own immutable pixels and selected
    // palette. Their replacement lookup never reads the address shadow or a
    // mutable CLUT slot; Request supplies only sampling/format interpretation.
    std::shared_ptr<const Image> lookup_native(const Request &,
        const ps2::renderer::gpu::hw::native_image::Texture &, std::string *computed_key = nullptr);
    std::shared_ptr<const Image> lookup_native(const Request &,
        const std::shared_ptr<const ps2::renderer::gpu::hw::native_image::Texture> &);
    // The source lease supplies pixels, palette selection and TEXA.
    // DDS crops preserve exact texel density, raw alpha and replacement selection.
    static constexpr std::size_t snapshot_pixel_limit = 4u << 20;
    std::shared_ptr<const TextureSnapshot> snapshot_native(const Request &,
        const ps2::renderer::gpu::hw::native_image::Texture &, SnapshotStatus * = nullptr);
    std::shared_ptr<const TextureSnapshot> snapshot_native(const Request &,
        const ps2::renderer::gpu::hw::native_image::Texture &, TextureRect required, SnapshotStatus * = nullptr);
    void count_draw(std::uint64_t n) { stats_.draw += n; }
    void refuse() { ++stats_.reject; }
    const Stats &stats() const { return stats_; }
    std::size_t indexed() const { return overrides_.indexed(); }
    // Valid until configure. This identifies an override, never a guessed game asset.
    const OverrideSource *override_source(const std::string &key) const { return overrides_.resolve(key); }
    void report() const;
private:
    struct Cached;
    // Cache residency belongs to immutable bytes, not a filename or layer.
    // Entry addresses are stable in unordered_map; Cached removes its own
    // membership before destruction. This index never retains a GPU source.
    struct Payload {
        BlockPayload blocks;
        std::vector<Cached *> users;
        void reserve_user();
        bool evictable(std::uint64_t used_through) const;
        std::uint64_t last_used() const;
    };
    using PayloadIndex = std::unordered_multimap<std::uint64_t,std::weak_ptr<Payload>>;
    struct Cached {
        std::shared_ptr<Image> image;
        std::shared_ptr<Payload> payload;
        std::size_t user_index{}; // position in payload->users while attached
        const std::string *key = nullptr;
        std::uint64_t used = 0;
        bool pending = false;
        bool startup_resident = false;
        // Zero + no image is a persistent intake refusal; nonzero is transient
        // pin pressure, retried when ownership permits admission, without I/O
        // while pressure persists. Neither state certifies GPU residency.
        std::size_t waiting_for_bytes = 0;
        std::uint64_t waiting_payload_revision = 0;
        Cached() = default;
        Cached(const Cached &) = delete;
        Cached &operator=(const Cached &) = delete;
        Cached(Cached &&) = delete;
        Cached &operator=(Cached &&) = delete;
        ~Cached() {
            if (!payload) return;
            auto &users = payload->users;
            users[user_index] = users.back();
            users[user_index]->user_index = user_index;
            users.pop_back();
        }
    };
    struct Intake;
    class Worker;
    using NativeKey = std::array<std::uint64_t,7>;
    using NativeSourceKey = std::array<std::uint64_t,4>;
    struct NativeHash {
        std::size_t operator()(const NativeKey &) const noexcept;
        std::size_t operator()(const NativeSourceKey &) const noexcept;
    };
    // Stable unordered_map nodes also carry the recency links: no second
    // allocation, key copy, or retained texture lease. Admit before eviction
    // so an allocation failure cannot discard the current working set.
    template<class Key,class Value> class MemoTable {
        struct Node {
            Value value{};
            const Key *key{};
            Node *older{}, *newer{};
        };
        std::unordered_map<Key,Node,NativeHash> entries_;
        Node *oldest_{}, *newest_{};
        void touch(Node &n) noexcept {
            if (newest_==&n) return;
            if (n.older) n.older->newer=n.newer;
            else if (oldest_==&n) oldest_=n.newer;
            if (n.newer) n.newer->older=n.older;
            n.older=newest_; n.newer=nullptr;
            if (newest_) newest_->newer=&n;
            else oldest_=&n;
            newest_=&n;
        }
    public:
        MemoTable()=default;
        MemoTable(const MemoTable &)=delete;
        MemoTable &operator=(const MemoTable &)=delete;
        void clear() noexcept { entries_.clear(); oldest_=newest_=nullptr; }
        Value *find(const Key &key) {
            const auto it=entries_.find(key);
            if (it==entries_.end()) return nullptr;
            touch(it->second);
            return &it->second.value;
        }
        Value &get(const Key &key) {
            auto [it,inserted]=entries_.try_emplace(key);
            Node &n=it->second;
            if (inserted) n.key=&it->first;
            touch(n);
            if (inserted && entries_.size()>2048) {
                const auto old=entries_.find(*oldest_->key);
                oldest_=oldest_->newer; oldest_->older=nullptr;
                entries_.erase(old);
            }
            return n.value;
        }
    };
    struct NativeMemo {
        std::weak_ptr<const ps2::renderer::gpu::hw::native_image::ImagePixels> pixels;
        std::weak_ptr<const ps2::renderer::gpu::hw::native_image::Palette> palette;
        std::string key, source_key;
        SourceMatch match;
        bool compatible_ready{}, source_ready{};
    };
    struct SelectedOverride {
        const OverrideSource *source{};
        Request request;
        std::weak_ptr<const ps2::renderer::gpu::hw::native_image::Texture> texture;
    };
    std::array<SelectedOverride,64> selected_overrides_{};
    struct NativeSourceMemo {
        std::weak_ptr<const ps2::renderer::gpu::hw::native_image::ImagePixels> pixels;
        std::uint64_t digest{};
    };
    bool enabled_ = false;
    const std::size_t budget_, locale_cap_;
    std::size_t locale_extra_ = 0; // charged only after atomic startup admission
    std::uint64_t clock_ = 0, generation_ = 0;
    // Lookup retries protect the completed frame too: their draw order must
    // not repeatedly queue an image before a visible resident is requested.
    std::uint64_t frame_clock_ = 0, previous_frame_clock_ = 0;
    bool frame_requested_ = false; // empty Vblanks keep the last visible set
    OverrideResolver overrides_;
    std::unordered_map<std::string,Cached> cache_;
    PayloadIndex payloads_;
    std::uint64_t payload_revision_ = 0;
    std::unique_ptr<Worker> worker_;
    std::shared_ptr<const at1::resources::SourceCatalog> source_catalog_;
    struct Tim2Candidate {
        const at1::resources::SourceAsset *asset;
        std::span<const std::uint8_t> image, clut;
    };
    using Tim2Shortlist=std::unordered_map<std::uint64_t,std::vector<Tim2Candidate>>;
    std::unordered_map<std::uint32_t,Tim2Shortlist> source_shapes_;
    // No strong image/CLUT references: queued draws own their lifetimes.
    // Pixel digests survive palette changes; complete selections also cache
    // negative and ambiguous source-catalogue evidence for the same leases.
    MemoTable<NativeKey,NativeMemo> native_memo_;
    MemoTable<NativeSourceKey,NativeSourceMemo> native_sources_;
    Stats stats_;
    static NativeSourceKey native_source_key(const Request &, const ps2::renderer::gpu::hw::native_image::Texture &);
    std::string native_hash(const Request &, const ps2::renderer::gpu::hw::native_image::Texture &);
    SourceMatch native_source_match(const Request &, const ps2::renderer::gpu::hw::native_image::Texture &) const;
    NativeMemo &native_memo(const Request &, const ps2::renderer::gpu::hw::native_image::Texture &);
    std::shared_ptr<const Image> lookup_native_selected(const Request &,
        const ps2::renderer::gpu::hw::native_image::Texture &, std::string *, bool *refused, std::optional<const OverrideSource *> *selection=nullptr);
    std::shared_ptr<const Image> lookup_resolved(const OverrideSource &, bool *refused);
    std::shared_ptr<const TextureSnapshot> snapshot_native_region(const Request &,
        const ps2::renderer::gpu::hw::native_image::Texture &, const TextureRect *, SnapshotStatus *);
    static std::shared_ptr<Payload> matching_payload(const PayloadIndex &, const BlockPayload &, std::uint64_t digest);
    static std::shared_ptr<Payload> retain_payload(PayloadIndex &, const BlockPayload &, std::uint64_t digest);
    static void attach_payload(Cached &, std::shared_ptr<Payload>, std::shared_ptr<Image>);
    bool can_fit(std::size_t bytes, std::uint64_t used_through = ~std::uint64_t{}) const;
    bool finish_intake(Cached &, const OverrideSource &, Intake);
};
} // namespace at1::hd
