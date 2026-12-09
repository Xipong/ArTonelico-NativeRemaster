#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace ps2::diagnostics {

// Inclusive source IDs. Zero denotes a disabled diagnostic.
template<std::uint64_t MaxWidth = UINT64_MAX,
         std::uint64_t MinFirst = 1>
struct SourceFrameRange {
    static constexpr auto max_width = MaxWidth;
    std::uint64_t first{}, last{};

    explicit operator bool() const noexcept { return first != 0; }
    bool includes(std::uint64_t frame) const noexcept {
        return first && first <= frame && frame <= last;
    }

    static SourceFrameRange parse(std::string_view text, char separator = ':',
                                  std::size_t max_digits = std::string_view::npos) noexcept {
        const auto split = text.find(separator);
        if (split == text.npos) return {};
        const auto number = [max_digits](std::string_view token, std::uint64_t &value) {
            if (token.empty() || token.size() > max_digits) return false;
            const auto end = token.data() + token.size();
            const auto result = std::from_chars(token.data(), end, value);
            return result.ec == std::errc{} && result.ptr == end;
        };
        SourceFrameRange range;
        if (!number(text.substr(0, split), range.first) ||
            !number(text.substr(split + 1), range.last) || range.first < MinFirst ||
            range.last < range.first || range.last - range.first >= MaxWidth) return {};
        return range;
    }

    static SourceFrameRange from_environment(const char *variable) noexcept {
        const auto value = std::getenv(variable);
        return value ? parse(value) : SourceFrameRange{};
    }
};

} // namespace ps2::diagnostics
