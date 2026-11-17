#pragma once
#include <cstdint>
namespace at1::input {
// Native interaction policy value. No guest/source/CPU/render implementation dependency.
// Compare effective availability, not raw focus/overlay flags: already unavailable
// transitions must not revoke an otherwise unchanged presentation epoch.
class InteractionEnvironment {
    bool available_{}, wide_{};
    std::uint64_t revision_{};
    constexpr InteractionEnvironment(bool available,bool wide,std::uint64_t revision) noexcept
        :available_(available),wide_(wide),revision_(revision){}
public:
    constexpr InteractionEnvironment() noexcept=default;
    static constexpr InteractionEnvironment capture(bool focused,bool external_overlay,bool wide_layout,std::uint64_t revision) noexcept {
        return {focused&&!external_overlay&&revision,wide_layout,revision};
    }
    constexpr bool available()const noexcept{return available_;}
    constexpr bool wide_layout()const noexcept{return wide_;}
    constexpr std::uint64_t revision()const noexcept{return revision_;}
    constexpr bool operator==(const InteractionEnvironment&)const noexcept=default;
};
}
