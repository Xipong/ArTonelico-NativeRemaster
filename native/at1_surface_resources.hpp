#pragma once
#include "at1_display_resources.hpp"
#include <map>
#include <span>
#include <vector>

namespace at1::surface_resources {
struct Resources {
    std::uint64_t object{},epoch{},lifetime{};
    display_resources::SurfaceId color{},depth{};
    display_resources::SurfaceSpec spec{};
};
using Lease=std::shared_ptr<const Resources>;
struct Turn {
    Lease resources;
    unsigned context_mask=3;
    display_resources::Viewport viewport{};
    display_resources::Clear clear{};
    bool initializing{};
    bool restore_display{};
    std::uint64_t effect_serial{}; // optional authenticated scratch turn in a source batch
};
inline bool valid(const Resources &r) noexcept {
    return r.object && r.epoch && r.lifetime && r.color && r.depth && r.color!=r.depth &&
        r.spec.width && r.spec.height && r.spec.width<=4096 && r.spec.height<=4096 &&
        r.spec.color<=display_resources::ColorFormat::rgb8_alpha1 &&
        r.spec.depth<=display_resources::DepthFormat::unsigned16;
}
// A pre-upgrade checkpoint can finish its in-flight author with the exact
// saved pixels. The next clear/allocation selects the new spec.
inline bool matches_spec(display_resources::SurfaceSpec actual,display_resources::SurfaceSpec expected) noexcept {
    if(actual==expected)return true;
    if(actual.color!=display_resources::ColorFormat::rgba5551 ||
       expected.color!=display_resources::ColorFormat::rgb8_alpha1)return false;
    actual.color=expected.color;
    return actual==expected;
}
inline bool valid(const Turn &t) noexcept {
    if(t.restore_display)return !t.resources && !t.clear.enabled && t.context_mask && !(t.context_mask&~3u);
    if(!t.resources || !valid(*t.resources) || !t.context_mask || (t.context_mask&~3u))return false;
    const auto &v=t.viewport;const auto &s=t.resources->spec;
    return v.left>=0 && v.top>=0 && v.width && v.height &&
        std::uint64_t(v.left)+v.width<=s.width && std::uint64_t(v.top)+v.height<=s.height;
}
// Only the source thread mutates this object table. A completed command owns
// its immutable lease; reusing the game's allocation cannot redirect it.
inline std::map<std::uint64_t,Lease> owners;
inline Lease create(std::uint64_t object,std::uint64_t epoch,display_resources::SurfaceSpec spec) {
    if(const auto found=owners.find(object);found!=owners.end() &&
        found->second->epoch==epoch && found->second->spec==spec)return found->second;
    const auto first=display_resources::detail::take(display_resources::detail::next_surface,2);
    auto resource=std::make_shared<const Resources>(Resources{object,epoch,
        display_resources::detail::take(display_resources::detail::next_lifetime,1),{first},{first+1},spec});
    if(!valid(*resource))throw std::invalid_argument("invalid native offscreen owner");
    owners[object]=resource;
    return resource;
}
inline void retire(std::uint64_t object) {owners.erase(object);}
inline void reset() {owners.clear();}
inline std::vector<Resources> snapshot() {
    std::vector<Resources> result;result.reserve(owners.size());
    for(const auto &[object,lease]:owners)result.push_back(*lease);
    return result;
}
inline void restore(std::span<const Resources> values,std::uint64_t epoch) {
    std::map<std::uint64_t,Lease> next;
    for(auto r:values) {
        r.epoch=epoch;
        if(!valid(r) || next.contains(r.object))throw std::invalid_argument("invalid native offscreen snapshot");
        display_resources::detail::reserve(display_resources::detail::next_surface,r.color.value);
        display_resources::detail::reserve(display_resources::detail::next_surface,r.depth.value);
        display_resources::detail::reserve(display_resources::detail::next_lifetime,r.lifetime);
        next.emplace(r.object,std::make_shared<const Resources>(r));
    }
    owners=std::move(next);
}
using Consumer=bool (*)(const Turn &);
inline std::atomic<Consumer> consumer{};
}
