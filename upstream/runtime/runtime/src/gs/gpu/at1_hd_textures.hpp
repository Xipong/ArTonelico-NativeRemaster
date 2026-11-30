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

namespace ps2::gs::gpu::hw::native_image { struct Image; struct Palette; struct Texture; }

namespace at1::hd {
struct Location { std::uint32_t word, shift, mask; };
using Locate = std::function<Location(std::uint32_t, std::uint32_t, std::uint32_t,
                                      std::uint32_t, std::uint32_t)>;
struct Request {
    std::uint64_t tex0 = 0, texa = 0, clamp = 0;
    std::uint32_t slot = 0;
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
};
class OverrideResolver {
    static constexpr std::size_t signature_count = 1u << 14;
public:
    struct Counts { std::size_t user_hd = 0, native_fix = 0, localization = 0; };
    // Exact-key precedence: localization > native correction > user HD.
    // An absent key returns to the original compatibility renderer. A selected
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
    std::shared_ptr<const std::vector<std::uint32_t>> words_;
    std::span<const std::uint32_t> view() const { return words_ ? std::span(*words_) : std::span<const std::uint32_t>(); }
public:
    BlockPayload() = default;
    explicit BlockPayload(std::vector<std::uint32_t> words)
        : words_(std::make_shared<const std::vector<std::uint32_t>>(std::move(words))) {}
    BlockPayload &operator=(std::vector<std::uint32_t> words) { return *this=BlockPayload(std::move(words)); }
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
    bool operator==(const BlockPayload &other) const { return words_==other.words_ || *this==other.view(); }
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
// TEXA/AEM and the latched CLUT have been applied exactly as by gs.wgsl;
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
    ready, tracking_disabled, unsupported_format, unsupported_mipmap,
    invalid_dimensions, invalid_region, invalid_palette, unknown_texel,
    unknown_palette, replacement_unavailable, allocation_failure
};
// Word 7 of the native HD descriptor keeps format in its low byte. Sampling
// policy belongs to this replacement descriptor, NOT the original GS setup.
inline constexpr std::uint32_t art_nearest_bit = 0x100u;
inline std::uint32_t art_descriptor_format(ArtProfile profile, std::uint32_t format) {
    return format | (profile == ArtProfile::painted2d ? art_nearest_bit : 0u);
}
// This proves exact uploaded image/latched-CLUT content equivalence inside the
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
    std::uint64_t streamed = 0, queue_full = 0;
    std::size_t cachebytes = 0; // resident payload bytes, not the sum over logical keys
};
std::string normalize_name(const std::string &name); // empty for unsupported/malformed base names
Image parse_dds(std::span<const std::uint8_t> bytes); // throws on corrupt/unsupported input
std::uint32_t decode_texel(const Image &, std::uint32_t x, std::uint32_t y); // CPU oracle

class Consumer {
    static constexpr std::uint32_t page_words = 2048;
public:
    static constexpr std::uint32_t memory_words = 1u << 20, slots = 2048;
    static constexpr std::size_t default_budget = 64u << 20;
    enum class UserHdLoading { immediate, background };
    explicit Consumer(Locate locate);
    Consumer(Locate locate, std::size_t budget, std::size_t locale_cap = 0);
    ~Consumer();
    // Independent roots: locale > native corrections > user HD, by exact key.
    // A corrupt locale hit falls back to native, never a differently worded HD label.
    // All empty disables replacements; original/source tracking can continue.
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
    void publish_ready();
    bool enabled() const { return enabled_; }
    bool source_keys() const { return overrides_.source_keys(); }
    bool tracking() const { return !memory_.empty(); }
    // Independent of an installed HD pack or source catalogue. Enabling keeps
    // an existing shadow; configure/bind_sources preserve it while this is on.
    // Disabling releases it only when neither of the other consumers needs it.
    void enable_original_tracking(bool);
    // Render owner binds an immutable boot snapshot. Failure leaves GS intact.
    void bind_sources(std::shared_ptr<const at1::resources::SourceCatalog>);
    // Pointer valid until bind_sources; never cached in a replacement Image.
    SourceMatch source_match(const Request &);
    SourceMatch source_match_native(const Request &, const ps2::gs::gpu::hw::native_image::Texture &);
    // Read-only comparison for a typed native owner with an already validated
    // T8 atlas. CLD=1 observes the prospective CSM1/CT32 load from shadow VRAM;
    // CLD=0 observes the current latched slot. No binding, palette load, memo,
    // GPU flush or statistics change is allowed during native admission.
    bool matches_indexed_source(const Request &, std::span<const std::uint8_t> indices,
                                std::span<const std::uint8_t> palette) const;
    std::uint64_t generation() const { return generation_; }
    void reset(); // unknown VRAM/CLUT after state load; uploads re-establish validity
    void upload(const std::uint32_t *rec, std::span<const std::uint8_t> bytes);
    void palette_load(const std::uint32_t *rec);
    struct PaletteObservation {
        std::uint64_t revision, generation, source_binding;
        bool tracking, original_tracking;
        bool operator==(const PaletteObservation &) const = default;
    };
    // Read-only certificate taken immediately after the real palette_load.
    // Same slot/record and unchanged stamp imply identical reloaded raw values
    // AND known bits: every change to memory, validity or slots bumps revision_.
    PaletteObservation palette_observation() const {
        return {revision_, generation_, source_binding_, tracking(), original_tracking_};
    }
    // Unlike the global observer, these stamps do not advance when another
    // palette is loaded. Callers must also prove the inherited slot entries.
    std::uint64_t palette_lifetime() const { return palette_lifetime_; }
    std::uint64_t palette_source_revision(std::uint16_t page) const { return source_revision(page, ~0u); }
    // CPU shadow only, not GPU readiness, upload ownership or command order.
    // A value means every requested 4HL nibble and all 16 raw CT32 entries
    // at TEX0's own CSM1/CSA0 CBP were known. No latched CLUT or HD lookup.
    // Caller supplies all normalized taps (including the bilinear/CLAMP halo)
    // and owns mip/format use, pending or unsupported writers (including
    // aliasing/copy limits), exact prefix overlap and renderer/resource epochs.
    // Owner thread, same live Consumer and bounded draw-recording scope only;
    // do not retain across renderer reset/replacement or reuse of the owner.
    static constexpr std::uint32_t fringe_shadow_texel_limit = 64u << 10;
    class FringeShadowObservation {
        friend class Consumer;
        using Pages = std::array<std::uint64_t, memory_words / page_words / 64>;
        const Consumer *owner_;
        std::uint64_t tex0_, stamp_ = 0;
        TextureRect rect_;
        Pages index_pages_{}, clut_pages_{};
        std::array<std::uint32_t, 16> palette_{};
        std::uint8_t alpha_max_ = 0;
        FringeShadowObservation(const Consumer *owner, std::uint64_t tex0, TextureRect rect)
            : owner_(owner), tex0_(tex0), rect_(rect) {}
    public:
        std::uint64_t stamp() const { return stamp_; } // only comparable within this owner and scope
        const std::array<std::uint32_t, 16> &palette() const { return palette_; }
        std::uint8_t alpha_max() const { return alpha_max_; }
    };
    std::optional<FringeShadowObservation> observe_fringe_shadow(std::uint64_t tex0, TextureRect required) const;
    // Checks the same TEX0/region and observed physical page bitplanes, without
    // re-reading texels. Changes to other words in those planes may also refuse.
    bool fringe_shadow_unchanged(const FringeShadowObservation &, std::uint64_t tex0, TextureRect required) const;
    bool locale_only_palette_tracking() const {
        const auto &n = overrides_.counts();
        return enabled_ && tracking() && n.localization && !n.user_hd && !n.native_fix;
    }
    // Unknown writes default to every bit; masks are physical word bitplanes.
    void invalidate(std::uint64_t lo_byte, std::uint64_t hi_byte, std::uint32_t mask = ~0u);
    void local_copy(const std::uint32_t *from, const std::uint32_t *to);
    // Copies preserve only uploaded, fully known source pixels; unknown bits remain invalid.
    // computed_key is the legacy GS key, possibly empty even on a source-named
    // success. The selected file's stable key is returned in Image::key.
    std::shared_ptr<const Image> lookup(const Request &, std::string *computed_key = nullptr);
    // Source-owned materials carry their own immutable pixels and selected
    // palette. Their replacement lookup never reads the address shadow or a
    // mutable CLUT slot; Request supplies only sampling/format interpretation.
    std::shared_ptr<const Image> lookup_native(const Request &,
        const ps2::gs::gpu::hw::native_image::Texture &, std::string *computed_key = nullptr);
    // Draw planning consumes both the evidence and its selected replacement.
    std::shared_ptr<const Image> lookup_observed(const Request &, SourceMatch &);
    // Owner-thread operation, like upload/lookup. No readback and no snapshot
    // cache: every call revalidates source bits/latched entries. A selected DDS
    // is decoded by the existing codec; failed selection never falls through to
    // original pixels or another replacement layer. nullptr leaves the GS draw
    // responsible for fallback. Returned pixels survive subsequent reset/write.
    static constexpr std::size_t snapshot_pixel_limit = 4u << 20;
    std::shared_ptr<const TextureSnapshot> snapshot(const Request &, SnapshotStatus * = nullptr);
    // required is a nonempty rectangle of already-normalized source texels,
    // inside TEX0. The caller owns CLAMP/wrap and sampling-footprint decisions.
    // Original pixels contain exactly this rectangle. A DDS is cropped to the
    // enclosing integral GS/DDS grid, preserving its exact texel density;
    // source_rect may therefore be wider than required at fractional scales.
    // Only required source texels/CLUT entries need to be known. The existing
    // replacement-key resolver may independently require a wider known region.
    std::shared_ptr<const TextureSnapshot> snapshot(const Request &, TextureRect required, SnapshotStatus * = nullptr);
    // The source lease supplies all pixels, palette selection and TEXA. This
    // route works without a shadow allocation and retains the same DDS crop,
    // raw-alpha and explicit replacement-refusal contract as snapshot().
    std::shared_ptr<const TextureSnapshot> snapshot_native(const Request &,
        const ps2::gs::gpu::hw::native_image::Texture &, SnapshotStatus * = nullptr);
    std::shared_ptr<const TextureSnapshot> snapshot_native(const Request &,
        const ps2::gs::gpu::hw::native_image::Texture &, TextureRect required, SnapshotStatus * = nullptr);
    void count_draw(std::uint64_t n) { stats_.draw += n; }
    void refuse() { ++stats_.reject; }
    const Stats &stats() const { return stats_; }
    std::size_t indexed() const { return overrides_.indexed(); }
    // Valid until configure. This identifies an override, never a guessed game asset.
    const OverrideSource *override_source(const std::string &key) const { return overrides_.resolve(key); }
    void report() const;
private:
    struct Palette {
        std::array<std::uint32_t,512> value{}, valid{};
        std::uint64_t revision{}; // actual latched values and validity, not live VRAM
    };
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
        ~Cached() { if (payload) std::erase(payload->users,this); }
    };
    struct Intake;
    class Worker;
    struct Memo { std::string key; std::uint64_t revision = 0; };
    struct RequestHash { std::size_t operator()(const Request &) const noexcept; };
    struct MatchPage { std::uint32_t page, mask; std::uint64_t revision; };
    struct MatchMemo {
        std::uint64_t revision{};
        SourceMatch match;
        std::uint64_t palette_revision{};
        std::vector<MatchPage> pages;
    };
    struct SourceKey {
        std::uint64_t layout;
        std::uint32_t x, y, width, height;
        bool operator==(const SourceKey &) const = default;
    };
    struct SourceHash { std::size_t operator()(const SourceKey &) const noexcept; };
    struct SourcePage { std::uint32_t page; std::uint64_t revision; };
    struct SourceMemo { std::uint64_t digest = 0; std::vector<SourcePage> pages; };
    using NativeKey = std::array<std::uint64_t,23>;
    using NativeSourceKey = std::array<std::uint64_t,4>;
    struct NativeHash {
        std::size_t operator()(const NativeKey &) const noexcept;
        std::size_t operator()(const NativeSourceKey &) const noexcept;
    };
    struct NativeMemo {
        std::weak_ptr<const ps2::gs::gpu::hw::native_image::Image> image;
        std::weak_ptr<const ps2::gs::gpu::hw::native_image::Palette> palette;
        std::string key, source_key;
        SourceMatch match;
        bool compatible_ready{}, source_ready{};
    };
    struct NativeSourceMemo {
        std::weak_ptr<const ps2::gs::gpu::hw::native_image::Image> image;
        std::uint64_t digest{};
    };
    Locate locate_;
    bool enabled_ = false, original_tracking_ = false;
    const std::size_t budget_, locale_cap_;
    std::size_t locale_extra_ = 0; // charged only after atomic startup admission
    std::uint64_t revision_ = 1, clock_ = 0, generation_ = 0;
    // Lookup retries protect the completed frame too: their draw order must
    // not repeatedly queue an image before a visible resident is requested.
    std::uint64_t frame_clock_ = 0, previous_frame_clock_ = 0;
    bool frame_requested_ = false; // empty Vblanks keep the last visible set
    std::uint64_t source_binding_ = 0; // bind_sources may change matches without bumping revision_
    std::uint64_t palette_lifetime_ = 0;
    bool shadow_revision_exhausted_ = false;
    std::vector<std::uint32_t> memory_, valid_;
    // Exact count of nonzero word masks in each physical 8 KiB page. Zero
    // skips an already-unknown write; texture/CLUT admission still uses valid_.
    std::array<std::uint16_t, memory_words/page_words> known_words_{};
    // Conservative OR of valid masks: repeated disjoint-plane writes skip pages
    // without walking their words. Full-page clears refresh the exact OR.
    std::array<std::uint32_t, memory_words/page_words> known_bits_{};
    // Physical low24 / high-low-nibble / high-high-nibble content AND validity.
    // Each changed plane gets the operation's globally increasing revision;
    // the max of a source's planes detects any change without scanning words.
    std::array<std::array<std::uint64_t,3>, memory_words/page_words> page_revisions_{};
    std::vector<Palette> palettes_;
    OverrideResolver overrides_;
    std::unordered_map<std::string,Cached> cache_;
    PayloadIndex payloads_;
    std::uint64_t payload_revision_ = 0;
    std::unique_ptr<Worker> worker_;
    std::unordered_map<Request,Memo,RequestHash> memo_;
    std::shared_ptr<const at1::resources::SourceCatalog> source_catalog_;
    struct Tim2Candidate {
        const at1::resources::SourceAsset *asset;
        std::span<const std::uint8_t> image, clut;
    };
    using Tim2Shortlist=std::unordered_map<std::uint64_t,std::vector<Tim2Candidate>>;
    std::unordered_map<std::uint32_t,Tim2Shortlist> source_shapes_;
    std::unordered_map<Request,MatchMemo,RequestHash> matches_;
    // At most 2048 source descriptors, each with at most 512 physical pages.
    // Palette/TEXA/TCC/slot/file availability do not own source byte lifetime.
    std::unordered_map<SourceKey,SourceMemo,SourceHash> sources_;
    // No strong image/CLUT references: queued draws own their lifetimes.
    // Pixel digests survive palette changes; complete selections also cache
    // negative and ambiguous source-catalogue evidence for the same leases.
    std::unordered_map<NativeKey,NativeMemo,NativeHash> native_memo_;
    std::unordered_map<NativeSourceKey,NativeSourceMemo,NativeHash> native_sources_;
    Stats stats_;
    void advance_revision();
    void touch_page(std::uint32_t page, std::uint32_t changed_bits);
    std::uint64_t source_revision(std::uint32_t page, std::uint32_t mask) const;
    std::uint64_t fringe_shadow_stamp(const FringeShadowObservation &) const;
    std::uint32_t read(Location l, bool &ok) const;
    std::string hash(const Request &);
    const std::string &compatible_key(const Request &);
    std::string native_hash(const Request &, const ps2::gs::gpu::hw::native_image::Texture &);
    SourceMatch native_source_match(const Request &, const ps2::gs::gpu::hw::native_image::Texture &) const;
    NativeMemo &native_memo(const Request &, const ps2::gs::gpu::hw::native_image::Texture &);
    bool ensure_tracking();
    void clear_tracking();
    std::shared_ptr<const Image> lookup_selected(const Request &, std::string *, bool *refused, const SourceMatch *observed = nullptr);
    std::shared_ptr<const Image> lookup_native_selected(const Request &,
        const ps2::gs::gpu::hw::native_image::Texture &, std::string *, bool *refused);
    std::shared_ptr<const Image> lookup_resolved(const std::string &, const std::string &, bool *refused);
    std::shared_ptr<const TextureSnapshot> snapshot_region(const Request &, const TextureRect *, SnapshotStatus *);
    std::shared_ptr<const TextureSnapshot> snapshot_native_region(const Request &,
        const ps2::gs::gpu::hw::native_image::Texture &, const TextureRect *, SnapshotStatus *);
    static std::shared_ptr<Payload> matching_payload(const PayloadIndex &, const BlockPayload &, std::uint64_t digest);
    static std::shared_ptr<Payload> retain_payload(PayloadIndex &, const BlockPayload &, std::uint64_t digest);
    static void attach_payload(Cached &, std::shared_ptr<Payload>, std::shared_ptr<Image>);
    bool can_fit(std::size_t bytes, std::uint64_t used_through = ~std::uint64_t{}) const;
    bool finish_intake(Cached &, const OverrideSource &, Intake);
};
} // namespace at1::hd
