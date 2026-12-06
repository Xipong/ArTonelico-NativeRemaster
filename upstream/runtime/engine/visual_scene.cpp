#include "at1/visual_scene.hpp"
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace at1::vulkan_scene {
namespace {
void require_attachment(VisualLayout layout,std::uint64_t generation,std::uint32_t depth_max,float x_scale,
                        At1VkTexture texture,const char *plane,At1VkTextureFormat format,At1VkTextureUsage usage) {
    const char *reason=nullptr;
    if (!layout.generation) reason="missing layout generation";
    else if (!generation) reason="missing target generation";
    else if (!layout.width || !layout.height) reason="empty layout extent";
    else if (!depth_max) reason="empty depth range";
    else if (!std::isfinite(x_scale) || x_scale<=0) reason="invalid projection scale";
    else if (!texture) reason="missing image";
    else if (at1VkTextureGetFormat(texture)!=format) reason="image format mismatch";
    else if (at1VkTextureGetWidth(texture)!=layout.width || at1VkTextureGetHeight(texture)!=layout.height)
        reason="image extent mismatch";
    else if (at1VkTextureGetDepthOrArrayLayers(texture)!=1) reason="image layer count mismatch";
    else if (at1VkTextureGetMipLevelCount(texture)!=1) reason="image mip count mismatch";
    else if ((at1VkTextureGetUsage(texture)&usage)!=usage) reason="missing attachment usage";
    if (!reason) return;
    char detail[512];
    std::snprintf(detail,sizeof detail,
        "Visual %s attachment: %s (layout=%llu target=%llu expected=%ux%u format=%u usage=%llu "
        "actual=%ux%u layers=%u mips=%u format=%u usage=%llu depth_max=%u x_scale=%g)",
        plane,reason,static_cast<unsigned long long>(layout.generation),static_cast<unsigned long long>(generation),
        layout.width,layout.height,unsigned(format),static_cast<unsigned long long>(usage),
        texture?at1VkTextureGetWidth(texture):0,texture?at1VkTextureGetHeight(texture):0,
        texture?at1VkTextureGetDepthOrArrayLayers(texture):0,texture?at1VkTextureGetMipLevelCount(texture):0,
        texture?unsigned(at1VkTextureGetFormat(texture)):0,texture?static_cast<unsigned long long>(at1VkTextureGetUsage(texture)):0,
        depth_max,double(x_scale));
    throw std::invalid_argument(detail);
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
        At1VkTexture color, At1VkTexture depth, std::uint32_t depth_max, float x_scale) {
    require_attachment(layout,generation,depth_max,x_scale,color,"color",Painter::color_format,At1VkTextureUsage_ColorAttachment);
    require_attachment(layout,generation,depth_max,x_scale,depth,"depth",Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    return Lease(new VisualTarget(layout,generation,color,depth,depth_max,x_scale));
}

VisualTarget::Lease VisualTarget::retain_source(VisualLayout layout,std::uint64_t generation,
        At1VkTexture color,std::uint32_t depth_max,float x_scale) {
    require_attachment(layout,generation,depth_max,x_scale,color,"color",Painter::color_format,At1VkTextureUsage_ColorAttachment);
    return Lease(new VisualTarget(layout,generation,color,nullptr,depth_max,x_scale));
}

bool VisualTarget::disjoint(const VisualTarget &other) const noexcept {
    // Formats differ, so there is no possible color↔depth alias.
    return color()!=other.color() && (!depth() || !other.depth() || depth()!=other.depth()) &&
        generation_!=other.generation_;
}

} // namespace at1::vulkan_scene
