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
    static constexpr std::uint64_t prime=1099511628211ull;
    std::uint64_t value_=14695981039346656037ull;
public:
    void bytes(std::span<const std::byte> data) noexcept {
        for (auto byte:data) { value_^=std::to_integer<unsigned char>(byte);value_*=prime; }
    }
    template<std::size_t Size> void zero_bytes() noexcept {
        // A zero byte leaves the FNV xor unchanged. Fold the entire absent
        // parameter block into the same fingerprint in one multiplication.
        static constexpr auto multiplier=[] {
            std::uint64_t factor=1;
            for(std::size_t i=0;i<Size;++i)factor*=prime;
            return factor;
        }();
        value_*=multiplier;
    }
    template<class T> void add(const T &value) noexcept requires std::is_trivially_copyable_v<T> {
        bytes(std::as_bytes(std::span(&value,1)));
    }
    std::uint64_t key() const noexcept { return value_ ? value_ : 1; }
};
}
