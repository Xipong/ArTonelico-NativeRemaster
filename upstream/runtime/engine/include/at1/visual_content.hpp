#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace at1 {
// Describes evaluated visual inputs, not image delivery or physical scanout.
// Feed existing packed numeric state/resource identities while recording;
// source tokens, allocation addresses of scene packets and wall time are absent.
class VisualContent {
    std::uint64_t value_=14695981039346656037ull;
public:
    void bytes(std::span<const std::byte> data) noexcept {
        for (auto byte:data) { value_^=std::to_integer<unsigned char>(byte);value_*=1099511628211ull; }
    }
    template<class T> void add(const T &value) noexcept requires std::is_trivially_copyable_v<T> {
        bytes(std::as_bytes(std::span(&value,1)));
    }
    // FNV-1a with a zero byte only multiplies the accumulator. For a known
    // empty fixed-size field the compiler can combine every multiply exactly.
    template<std::size_t N> void zero_bytes() noexcept {
        constexpr auto multiplier=[] {
            std::uint64_t result=1;
            for(std::size_t i=0;i<N;++i)result*=1099511628211ull;
            return result;
        }();
        value_*=multiplier;
    }
    std::uint64_t key() const noexcept { return value_ ? value_ : 1; }
};
}
