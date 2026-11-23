#pragma once

// Opt-in private diagnostic. This observes authenticated source payloads and
// ordered readers; it is never an admission rule or a renderer.
#include "at1_model_sha256.hpp"
#include "ps2/os.hpp"
#include <charconv>
#include <cstdio>
#include <string_view>

namespace ps2::at1_material_origin_census {
struct Window {
    std::uint64_t first{}, last{};
    bool includes(std::uint64_t f) const noexcept { return first && first <= f && f <= last; }
};
inline Window parse(std::string_view text) noexcept {
    const auto n = [](std::string_view s, std::uint64_t &out) {
        if (s.empty()) return false;
        const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), out);
        return end == s.data() + s.size() && error == std::errc{};
    };
    const auto colon = text.find(':');
    Window w;
    if (colon == text.npos || !n(text.substr(0, colon), w.first) || !n(text.substr(colon + 1), w.last) ||
        !w.first || w.last < w.first || w.last - w.first > 63) return {};
    return w;
}
inline Window window() noexcept {
    static const auto w = []() noexcept {
        try { return parse(os::env("AT1_MATERIAL_CENSUS")); }
        catch (...) { return Window{}; }
    }();
    return w;
}
inline unsigned long long number(std::uint64_t n) noexcept { return n; }
using ::at1::model_resource::detail::sha256;
using ::at1::model_resource::detail::Hash;
inline std::array<char, 65> hex(const Hash &h) noexcept {
    constexpr char digits[] = "0123456789abcdef";
    std::array<char,65> out{};
    for (std::size_t i = 0; i < h.size(); ++i) {
        out[2*i] = digits[h[i] >> 4]; out[2*i+1] = digits[h[i] & 15];
    }
    return out;
}

// EE-thread-owned journal: immutable payload copied before the parser owns or
// frees its decompression buffer. Keep a prefix since late materials can have
// loaded far earlier. Offsets in the log name exact, independently hashable
// byte extents; identical bytes need be written only once per descriptor.
inline constexpr std::size_t payload_limit = 2u << 20, file_limit = 96u << 20;
class AssetJournal {
    static constexpr std::size_t descriptors = 0x1055;
    struct Seen { Hash hash{}; std::size_t size{}; };
    std::array<Seen, descriptors> last_{};
    std::FILE *file_{};
    std::size_t bytes_{}, hashed_{}, rows_{};
    bool warned_{};
public:
    explicit AssetJournal(std::FILE *file) noexcept : file_(file) {
        if (!file_) std::fputs("[material-census] gap=asset-file-not-open\n", stderr);
    }
    AssetJournal(const AssetJournal &) = delete;
    AssetJournal &operator=(const AssetJournal &) = delete;
    ~AssetJournal() { if (file_) std::fclose(file_); }
    void remember(std::uint64_t ee, unsigned id, unsigned ra, bool tim2, std::span<const std::uint8_t> data) noexcept {
        if (id >= descriptors || data.size() < 8 || data.size() > payload_limit) return;
        constexpr std::size_t limit = 4096, hash_limit = 4 * file_limit;
        if (rows_ == limit || data.size() > hash_limit - hashed_) {
            if (!warned_) std::fputs("[material-census] gap=asset-journal-limit\n", stderr);
            warned_ = true;
            return;
        }
        hashed_ += data.size();
        const auto h = sha256(data);
        auto &last = last_[id];
        if (data.size() == last.size && h == last.hash) return;
        last = {h, data.size()};
        ++rows_;
        const auto offset = bytes_;
        const bool fits = data.size() <= file_limit - offset;
        const bool wrote = file_ && fits && std::fwrite(data.data(), 1, data.size(), file_) == data.size() && std::fflush(file_) == 0;
        if (wrote) bytes_ += data.size();
        else if (file_ && fits) {
            std::fputs("[material-census] gap=asset-file-write\n", stderr);
            std::fclose(file_); file_ = nullptr;
        }
        std::fprintf(stderr, "[material-census] kind=asset ee=%llu id=%u ra=%x format=%s bytes=%zu sha256=%s stored=%u offset=%zu\n",
                     number(ee), id, ra, tim2 ? "TIM2" : "TIM", data.size(), hex(h).data(), unsigned(wrote), wrote ? offset : 0);
    }
};
inline void capture_asset(std::uint64_t ee, unsigned id, unsigned ra, bool tim2, std::span<const std::uint8_t> data) noexcept {
    if (const auto w = window(); !w.first || ee > w.last) return;
    static AssetJournal journal([]() noexcept -> std::FILE * {
        try {
            const auto path = os::env("AT1_MATERIAL_CENSUS_FILE");
            return path.empty() ? nullptr : os::open(path, "wbx");
        } catch (...) { return nullptr; }
    }());
    journal.remember(ee, id, ra, tim2, data);
}

// Called only on the render owner. No added synchronization/readback, and no
// unbounded output even if the scoped renderer falls behind EE.
inline bool render_row() noexcept {
    static unsigned count{};
    constexpr unsigned limit = 16384;
    if (count == limit + 1) return false;
    if (count++ < limit) return true;
    std::fputs("[material-census] gap=render-row-limit\n", stderr);
    return false;
}
} // namespace ps2::at1_material_origin_census
