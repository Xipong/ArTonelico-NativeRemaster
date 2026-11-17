#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace ps2::iop::native_memory {

// Host byte algorithms over a mirrored RAM image. Address admission belongs to
// the caller: these functions never resolve registers, ROM or memory-mapped IO.
// Every libc call receives a contiguous bounded span, including a wrap at the
// end of the image. No guest string is copied to an intermediate allocation.
inline std::size_t find(std::span<const std::uint8_t> ram, std::size_t offset,
                        std::size_t count, std::uint8_t value) {
    if (ram.empty()) return count;
    offset %= ram.size();
    std::size_t done = 0;
    while (done < count) {
        const auto n = std::min(count - done, ram.size() - offset);
        const auto *begin = ram.data() + offset;
        if (const auto *found = static_cast<const std::uint8_t *>(std::memchr(begin, value, n)))
            return done + static_cast<std::size_t>(found - begin);
        done += n;
        offset = 0;
    }
    return count;
}

inline std::size_t find_last(std::span<const std::uint8_t> ram, std::size_t offset,
                             std::size_t count, std::uint8_t value) {
    if (ram.empty()) return count;
    offset %= ram.size();
    std::size_t done = 0, result = count;
    while (done < count) {
        const auto n = std::min(count - done, ram.size() - offset);
        for (auto i = n; i-- > 0;) {
            if (ram[offset + i] == value) { result = done + i; break; }
        }
        done += n;
        offset = 0;
    }
    return result;
}

inline int compare(std::span<const std::uint8_t> ram, std::size_t left,
                   std::size_t right, std::size_t count) {
    if (ram.empty()) return 0;
    left %= ram.size(); right %= ram.size();
    while (count) {
        const auto n = std::min({count, ram.size() - left, ram.size() - right});
        const auto *a = ram.data() + left, *b = ram.data() + right;
        if (std::memcmp(a, b, n) != 0) {
            // C only specifies memcmp's sign. The IOP ABI returns the exact
            // unsigned-byte difference, so recover the first unequal pair.
            const auto mismatch = std::mismatch(a, a + n, b);
            return int(*mismatch.first) - int(*mismatch.second);
        }
        count -= n;
        left = (left + n) % ram.size();
        right = (right + n) % ram.size();
    }
    return 0;
}

// Returns haystack_size when absent, or zero for an empty needle. The owning
// string handler supplies the already-bounded lengths, excluding terminators.
inline std::size_t find_sequence(std::span<const std::uint8_t> ram,
                                 std::size_t haystack, std::size_t haystack_size,
                                 std::size_t needle, std::size_t needle_size) {
    if (!needle_size) return 0;
    if (ram.empty() || needle_size > haystack_size) return haystack_size;
    haystack %= ram.size(); needle %= ram.size();
    std::size_t position = 0;
    while (position <= haystack_size - needle_size) {
        const auto candidates = haystack_size - needle_size - position + 1;
        const auto skipped = find(ram, haystack, candidates, ram[needle]);
        if (skipped == candidates) return haystack_size;
        position += skipped;
        // Add modulo the RAM extent without overflowing for large spans.
        const auto step = skipped % ram.size();
        haystack = haystack >= ram.size() - step ? haystack - (ram.size() - step) : haystack + step;
        if (!compare(ram, haystack, needle, needle_size)) return position;
        ++position;
        haystack = haystack == ram.size() - 1 ? 0 : haystack + 1;
    }
    return haystack_size;
}

inline int compare_strings(std::span<const std::uint8_t> ram, std::size_t left,
                           std::size_t right, std::size_t limit) {
    if (ram.empty()) return 0;
    left %= ram.size(); right %= ram.size();
    while (limit) {
        const auto n = std::min({limit, ram.size() - left, ram.size() - right});
        const auto *a = ram.data() + left, *b = ram.data() + right;
        const int result = std::strncmp(reinterpret_cast<const char *>(a),
                                        reinterpret_cast<const char *>(b), n);
        if (result) return result < 0 ? -1 : 1;
        if (std::memchr(a, 0, n)) return 0;
        limit -= n;
        left = (left + n) % ram.size();
        right = (right + n) % ram.size();
    }
    return 0;
}

}
