#include "at1/visual_scene.hpp"
#include <cmath>
#include <new>

namespace at1::vulkan_scene {
namespace {
bool texture_matches(At1VkTexture texture,VisualLayout layout,At1VkTextureFormat format, At1VkTextureUsage usage) {
    return texture && at1VkTextureGetFormat(texture)==format &&
        at1VkTextureGetWidth(texture)==layout.width && at1VkTextureGetHeight(texture)==layout.height &&
        at1VkTextureGetDepthOrArrayLayers(texture)==1 && at1VkTextureGetMipLevelCount(texture)==1 &&
        (at1VkTextureGetUsage(texture)&usage);
}

bool valid_target(VisualLayout layout,std::uint64_t generation,At1VkTexture color,
                  std::uint32_t depth_max,float x_scale) {
    return layout.generation && layout.width && layout.height && generation && depth_max &&
        std::isfinite(x_scale) && x_scale>0 && texture_matches(color,layout,Painter::color_format,At1VkTextureUsage_ColorAttachment);
}

} // namespace

VisualTarget::VisualTarget(VisualLayout layout, std::uint64_t generation, At1VkTexture color,
        At1VkTexture depth, std::uint32_t depth_max, float x_scale)
    : layout_(layout), generation_(generation), target_{at1VkTextureAddRef(color),
          at1VkTextureAddRef(depth),nullptr,layout.width,layout.height,depth_max,x_scale} {}

VisualTarget::~VisualTarget() {
    at1VkTextureRelease(target_.color);
    at1VkTextureRelease(target_.depth);
}

VisualTarget::Lease VisualTarget::retain(VisualLayout layout, std::uint64_t generation,
        At1VkTexture color, At1VkTexture depth, std::uint32_t depth_max, float x_scale) try {
    if (!valid_target(layout,generation,color,depth_max,x_scale) ||
        !texture_matches(depth,layout,Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment)) return {};
    return Lease(new VisualTarget(layout,generation,color,depth,depth_max,x_scale));
} catch (const std::bad_alloc &) { return {}; }

VisualTarget::Lease VisualTarget::retain_source(VisualLayout layout,std::uint64_t generation,
        At1VkTexture color,std::uint32_t depth_max,float x_scale) try {
    if (!valid_target(layout,generation,color,depth_max,x_scale)) return {};
    return Lease(new VisualTarget(layout,generation,color,nullptr,depth_max,x_scale));
} catch (const std::bad_alloc &) { return {}; }

bool VisualTarget::disjoint(const VisualTarget &other) const noexcept {
    // Formats differ, so there is no possible color↔depth alias.
    return color()!=other.color() && (!depth() || !other.depth() || depth()!=other.depth()) &&
        generation_!=other.generation_;
}

} // namespace at1::vulkan_scene
