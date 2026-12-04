#pragma once
// Value-only image receipt shared by source adapters, native rendering and
// desktop transport. No guest reads, event queue or modal input policy here.
#include <array>
#include <cstdint>
#include <memory>
#include <cmath>

namespace desktop_input {
struct VisualCamera {
    std::uint64_t identity{},generation{},source_sample{};
    std::array<float,16> matrix{};
    float x_scale{1.f};
    explicit operator bool() const noexcept {
        if(!identity || !generation || !source_sample || !std::isfinite(x_scale) || x_scale<=0)return false;
        for(const auto value:matrix)if(!std::isfinite(value))return false;
        return true;
    }
    bool operator==(const VisualCamera &) const=default;
};
struct GeometryIdentity {
    std::uint64_t source{}, epoch{}, viewport{}, serial{};
    std::uint32_t owner{};
    bool operator==(const GeometryIdentity &) const = default;
};
struct GeometryBounds {
    double left{}, top{}, right{}, bottom{};
    bool operator==(const GeometryBounds &) const = default;
    bool contains(double x,double y) const noexcept {
        return x>=left && x<right && y>=top && y<bottom;
    }
};
inline constexpr unsigned geometry_capacity=64;
struct PresentedGeometry {
    GeometryIdentity identity;
    std::uint64_t image{}, actions_revision{};
    // Normalized fitted-image coordinates, authored by the native renderer.
    double left{}, top{}, width{}, height{};
    std::array<GeometryBounds,geometry_capacity> bounds{};
    unsigned count{};
    std::shared_ptr<const void> actions;
};
using GeometryReceipt=std::shared_ptr<const PresentedGeometry>;
// A newly rendered world may keep exactly the same source-owned UI. This
// certifies only its unchanged action map and projection, never a source ACK.
inline bool same_visible_ui(const GeometryReceipt &a,const GeometryReceipt &b) noexcept {
    return a && b && a->actions_revision && a->actions_revision==b->actions_revision &&
        a->identity.epoch==b->identity.epoch && a->identity.owner==b->identity.owner &&
        a->identity.viewport==b->identity.viewport && a->count==b->count &&
        a->left==b->left && a->top==b->top && a->width==b->width && a->height==b->height && a->bounds==b->bounds;
}
} // namespace desktop_input
