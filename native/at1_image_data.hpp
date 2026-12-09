#pragma once
// Immutable sampled artwork shared by authored captions and file overrides.
// This value owns pixels and their sampling policy; it has no renderer, lookup,
// package-publication or language-selection dependency.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace at1::image {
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
struct Data {
    std::string key; // optional stable artwork identity for diagnostics
    std::uint32_t width = 0, height = 0, format = 0; // 1=BC1, 2=BC2, 3=BC3, 4=RGBA8, 5=BGRA8
    BlockPayload blocks; // exact immutable base level, little endian
    ArtProfile art_profile = ArtProfile::original_filter;
};

inline constexpr std::uint32_t art_nearest_bit = 0x100u;
inline std::uint32_t descriptor_format(ArtProfile profile, std::uint32_t format) {
    return format | (profile == ArtProfile::painted2d ? art_nearest_bit : 0u);
}
}
