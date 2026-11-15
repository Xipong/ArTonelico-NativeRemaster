#pragma once
// Native painter HD consumer. No emulator/device dependency and no GPU readback.
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace at1::hd {
struct Location { std::uint32_t word, shift, mask; };
using Locate = std::function<Location(std::uint32_t, std::uint32_t, std::uint32_t,
                                      std::uint32_t, std::uint32_t)>;
struct Request {
    std::uint64_t tex0 = 0, texa = 0, clamp = 0;
    std::uint32_t slot = 0;
    bool mipmapped = false;
};
struct Image {
    std::string key;
    std::uint32_t width = 0, height = 0, format = 0; // 1=BC1, 2=BC2, 3=BC3, unorm (not sRGB)
    std::vector<std::uint32_t> blocks; // exact compressed base level, little endian
};
struct Stats {
    std::uint64_t lookup = 0, hit = 0, load = 0, draw = 0, reject = 0,
                  incoherent = 0, unsupported = 0, bad_dds = 0, evict = 0;
    std::size_t cachebytes = 0;
};
std::string normalize_name(const std::string &name); // empty for unsupported/malformed base names
Image parse_dds(std::span<const std::uint8_t> bytes); // throws on corrupt/unsupported input
std::uint32_t decode_texel(const Image &, std::uint32_t x, std::uint32_t y); // CPU oracle

class Consumer {
public:
    static constexpr std::uint32_t memory_words = 1u << 20, slots = 2048;
    static constexpr std::size_t default_budget = 64u << 20;
    explicit Consumer(Locate locate, std::size_t budget = default_budget):locate_(std::move(locate)),budget_(budget) {}
    // Independent roots: locale exact-key wins; a missing locale key may use HD.
    // A corrupt locale hit falls back to native, never a differently worded HD label.
    // Both empty disables. Explicit invalid roots are errors, never silent no-pack.
    // Locale root is the DDS directory, NOT its parent/manifest (validated at export).
    void configure(const std::string &absolute_utf8_root, const std::string &locale_utf8_root = {});
    bool enabled() const { return enabled_; }
    std::uint64_t generation() const { return generation_; }
    void reset(); // unknown VRAM/CLUT after state load; uploads re-establish validity
    void upload(const std::uint32_t *rec, std::span<const std::uint8_t> bytes);
    void palette_load(const std::uint32_t *rec);
    // Unknown writes default to every bit; masks are physical word bitplanes.
    void invalidate(std::uint64_t lo_byte, std::uint64_t hi_byte, std::uint32_t mask = ~0u);
    void local_copy(const std::uint32_t *from, const std::uint32_t *to);
    // Copies preserve only uploaded, fully known source pixels; unknown bits remain invalid.
    std::shared_ptr<const Image> lookup(const Request &, std::string *computed_key = nullptr);
    void count_draw(std::uint64_t n) { stats_.draw += n; }
    void refuse() { ++stats_.reject; }
    const Stats &stats() const { return stats_; }
    std::size_t indexed() const { return paths_.size(); }
    void report() const;
private:
    struct Palette { std::array<std::uint32_t,512> value{}, valid{}; };
    struct Cached { std::shared_ptr<Image> image; std::uint64_t used = 0; bool failed = false; };
    struct Memo { std::string key; std::uint64_t revision = 0; };
    struct SourcePage { std::uint32_t page; std::uint64_t revision; };
    struct SourceMemo { std::uint64_t digest = 0; std::vector<SourcePage> pages; };
    Locate locate_;
    bool enabled_ = false;
    std::size_t budget_;
    std::uint64_t revision_ = 1, clock_ = 0, generation_ = 0;
    std::vector<std::uint32_t> memory_, valid_;
    // Exact count of nonzero word masks in each physical 8 KiB page. Zero
    // skips an already-unknown write; texture/CLUT admission still uses valid_.
    static constexpr std::uint32_t page_words = 2048;
    std::array<std::uint16_t, memory_words/page_words> known_words_{};
    // Conservative OR of valid masks: repeated disjoint-plane writes skip pages
    // without walking their words. Full-page clears refresh the exact OR.
    std::array<std::uint32_t, memory_words/page_words> known_bits_{};
    // Physical low24 / high-low-nibble / high-high-nibble content AND validity.
    // Each changed plane gets the operation's globally increasing revision;
    // the max of a source's planes detects any change without scanning words.
    std::array<std::array<std::uint64_t,3>, memory_words/page_words> page_revisions_{};
    std::vector<Palette> palettes_;
    std::unordered_map<std::string,std::filesystem::path> paths_;
    std::unordered_map<std::string,Cached> cache_;
    std::unordered_map<std::string,Memo> memo_;
    // At most 2048 source descriptors, each with at most 512 physical pages.
    // Palette/TEXA/TCC/slot/file availability do not own source byte lifetime.
    std::unordered_map<std::string,SourceMemo> sources_;
    Stats stats_;
    void touch_page(std::uint32_t page, std::uint32_t changed_bits);
    std::uint64_t source_revision(std::uint32_t page, std::uint32_t mask) const;
    std::uint32_t read(Location l, bool &ok) const;
    std::string hash(const Request &);
};
} // namespace at1::hd
