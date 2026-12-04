#include "at1/visual_scene.hpp"
#include <cmath>
#include <new>

namespace at1::vulkan_scene {
namespace {
bool texture_matches(At1HalTexture texture,VisualLayout layout,At1HalTextureFormat format) {
    return texture && at1HalTextureGetFormat(texture)==format &&
        at1HalTextureGetWidth(texture)==layout.width && at1HalTextureGetHeight(texture)==layout.height &&
        at1HalTextureGetDepthOrArrayLayers(texture)==1 && at1HalTextureGetMipLevelCount(texture)==1 &&
        at1HalTextureGetSampleCount(texture)==1 && (at1HalTextureGetUsage(texture)&At1HalTextureUsage_RenderAttachment);
}

bool valid_target(VisualLayout layout,std::uint64_t generation,At1HalTexture color,
                  std::uint32_t depth_max,float x_scale) {
    return layout.generation && layout.width && layout.height && generation && depth_max &&
        std::isfinite(x_scale) && x_scale>0 && texture_matches(color,layout,Painter::color_format);
}

} // namespace

VisualTarget::VisualTarget(VisualLayout layout, std::uint64_t generation, At1HalTexture color,
        At1HalTexture depth, std::uint32_t depth_max, float x_scale)
    : layout_(layout), generation_(generation), color_(color), depth_(depth), views_{
        nullptr,nullptr,nullptr,layout.width,layout.height,depth_max,x_scale} {
    at1HalTextureAddRef(color_);
    if (depth_) {
        at1HalTextureAddRef(depth_);
        views_.color=at1HalTextureCreateView(color_,nullptr);
        views_.depth=at1HalTextureCreateView(depth_,nullptr);
    }
}

VisualTarget::~VisualTarget() {
    if (views_.color) at1HalTextureViewRelease(views_.color);
    if (views_.depth) at1HalTextureViewRelease(views_.depth);
    at1HalTextureRelease(color_);
    if (depth_) at1HalTextureRelease(depth_);
}

VisualTarget::Lease VisualTarget::retain(VisualLayout layout, std::uint64_t generation,
        At1HalTexture color, At1HalTexture depth, std::uint32_t depth_max, float x_scale) try {
    if (!valid_target(layout,generation,color,depth_max,x_scale) ||
        !texture_matches(depth,layout,Painter::depth_format)) return {};
    auto lease=Lease(new VisualTarget(layout,generation,color,depth,depth_max,x_scale));
    return lease->views_.color && lease->views_.depth ? lease : Lease{};
} catch (const std::bad_alloc &) { return {}; }

VisualTarget::Lease VisualTarget::retain_source(VisualLayout layout,std::uint64_t generation,
        At1HalTexture color,std::uint32_t depth_max,float x_scale) try {
    if (!valid_target(layout,generation,color,depth_max,x_scale)) return {};
    return Lease(new VisualTarget(layout,generation,color,nullptr,depth_max,x_scale));
} catch (const std::bad_alloc &) { return {}; }

bool VisualTarget::disjoint(const VisualTarget &other) const noexcept {
    // Formats differ, so there is no possible color↔depth alias.
    return color_!=other.color_ && (!depth_ || !other.depth_ || depth_!=other.depth_) &&
        generation_!=other.generation_;
}

} // namespace at1::vulkan_scene
