#include "at1/texture_resource_manager.hpp"

#include <algorithm>
#include <vector>

namespace at1::wgpu_scene {
namespace {
using effect_author::Image;
}

std::optional<TextureExtent> texture_extent(const Image &image) noexcept {
    if (const auto *indexed = std::get_if<Image::Indexed>(&image.pixels)) {
        if (image.sampling != Image::Sampling::premultiplied) return {};
        constexpr auto w = hse_source::IndexedImage::width, h = hse_source::IndexedImage::height;
        return *indexed && (*indexed)->indices.size() == w*h ?
            std::optional{TextureExtent{w,h}} : std::nullopt;
    }
    if (image.sampling != Image::Sampling::premultiplied &&
        image.sampling != Image::Sampling::straight_alpha128) return {};
    const auto &p = std::get<Image::Rgba>(image.pixels);
    if (!p || !p->width || !p->height || std::uint64_t(p->width)*p->height != p->pixels.size())
        return {};
    return TextureExtent{p->width,p->height};
}

ImageMaterial::~ImageMaterial() {
    if (group_) wgpuBindGroupRelease(group_);
    if (texture_) wgpuTextureRelease(texture_);
}

bool ImageMaterial::upload(const MaterialPipeline &materials, WGPUDevice device, WGPUQueue queue,
                           std::uint32_t width, std::uint32_t height,
                           std::span<const std::byte> rgba, bool linear,Encoding encoding) {
    if (texture_ || !device || !queue || !width || !height ||
        (encoding!=Encoding::premultiply && encoding!=Encoding::preserve_straight &&
         encoding!=Encoding::already_premultiplied)) return false;
    auto limits=WGPU_LIMITS_INIT;
    if (wgpuDeviceGetLimits(device,&limits)!=WGPUStatus_Success ||
        width>limits.maxTextureDimension2D || height>limits.maxTextureDimension2D ||
        width>UINT32_MAX/4 || rgba.size()!=std::uint64_t(width)*4*height) return false;

    std::vector<std::byte> prepared;
    for (std::size_t i=0;encoding==Encoding::premultiply && i<rgba.size();i+=4) {
        const unsigned alpha=std::to_integer<unsigned>(rgba[i+3]);
        if (alpha==255 || (rgba[i]|rgba[i+1]|rgba[i+2])==std::byte{}) continue;
        if (prepared.empty()) prepared.assign(rgba.begin(),rgba.end());
        for (unsigned channel=0;channel<3;++channel) {
            const unsigned v=std::to_integer<unsigned>(rgba[i+channel]);
            prepared[i+channel]=static_cast<std::byte>((v*alpha+127)/255);
        }
    }
    if (!prepared.empty()) rgba=prepared;

    auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.format=MaterialPipeline::color_format;
    desc.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    const auto texture=wgpuDeviceCreateTexture(device,&desc);
    if (!texture) return false;
    const auto view=wgpuTextureCreateView(texture,nullptr);
    const auto group=materials.create_material(device,view,linear);
    if (view) wgpuTextureViewRelease(view);
    if (!group) { wgpuTextureRelease(texture); return false; }

    auto dst=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture=texture;
    auto layout=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow=width*4;
    layout.rowsPerImage=height;
    wgpuQueueWriteTexture(queue,&dst,rgba.data(),rgba.size(),&layout,&desc.size);
    texture_=texture;
    group_=group;
    encoding_=encoding;
    return true;
}

TextureResourceManager::TextureResourceManager(const MaterialPipeline &materials,
        WGPUDevice device, WGPUQueue queue)
    : materials_(materials), device_(device), queue_(queue) {
    auto limits = WGPU_LIMITS_INIT;
    if (materials.ready() && device && queue && wgpuDeviceGetLimits(device, &limits) == WGPUStatus_Success)
        max_extent_ = limits.maxTextureDimension2D;
}

void TextureResourceManager::reset() noexcept {
    for (auto &entry : cache_) entry = {};
    for (auto &surface : surfaces_) surface.reset();
    for (auto &snapshot : snapshots_) snapshot.reset();
    cached_bytes_ = age_ = 0;
}

TextureSurface::~TextureSurface() {
    if (sampled) wgpuBindGroupRelease(sampled);
    if (color) wgpuTextureViewRelease(color);
    if (depth) wgpuTextureViewRelease(depth);
    if (image_) wgpuTextureRelease(image_);
    if (depth_image_) wgpuTextureRelease(depth_image_);
}

std::unique_ptr<TextureSurface> TextureResourceManager::make_surface(TextureExtent size) const {
    auto surface = std::make_unique<TextureSurface>();
    auto desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.size = {size.width,size.height,1};
    desc.format = MaterialPipeline::color_format;
    desc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    surface->image_ = wgpuDeviceCreateTexture(device_, &desc);
    if (!surface->image_) return {};
    surface->color = wgpuTextureCreateView(surface->image_, nullptr);
    if (!surface->color) return {};
    surface->sampled = materials_.create_material(device_, surface->color, false);
    if (!surface->sampled) return {};
    desc.format = MaterialPipeline::depth_format;
    desc.usage = WGPUTextureUsage_RenderAttachment;
    surface->depth_image_ = wgpuDeviceCreateTexture(device_, &desc);
    if (!surface->depth_image_) return {};
    surface->depth = wgpuTextureCreateView(surface->depth_image_, nullptr);
    if (!surface->depth) return {};
    surface->extent = size;
    return surface;
}

std::optional<std::uint64_t> TextureResourceManager::surface_bytes(
        std::span<const TextureExtent> sizes,std::span<const TextureExtent> snapshots) const noexcept {
    if (!ready() || sizes.size()>max_surfaces || snapshots.size()>max_surfaces+1) return {};
    std::uint64_t bytes=0;
    const auto reserve=[&](TextureExtent size) {
        const auto pixels=std::uint64_t(size.width)*size.height;
        if (!size.width || !size.height || size.width>max_extent_ || size.height>max_extent_ ||
            pixels>(surface_budget-bytes)/8) return false;
        bytes+=8*pixels;
        return true;
    };
    for (const auto size:sizes) if (!reserve(size)) return {};
    for (const auto size:snapshots)
        if ((size.width || size.height) && !reserve(size)) return {};
    return bytes;
}

bool TextureResourceManager::prepare_surfaces(std::span<const TextureExtent> sizes,
                                               std::span<const TextureExtent> snapshots) {
    const auto bytes=surface_bytes(sizes,snapshots);
    if (!bytes) return false;
    auto spare_bytes=surface_budget-*bytes;
    const auto trim=[&](auto &cache,std::span<const TextureExtent> active) {
        for (std::size_t i=0;i<cache.size();++i) {
            auto &surface=cache[i];
            if (!surface || (i<active.size() && active[i].width)) continue;
            const auto footprint=8ull*surface->extent.width*surface->extent.height;
            if (footprint>spare_bytes) surface.reset();
            else spare_bytes-=footprint;
        }
    };
    trim(surfaces_,sizes);
    trim(snapshots_,snapshots);
    const auto prepare=[&](auto &cache,std::span<const TextureExtent> active) {
        for (std::size_t i=0;i<active.size();++i) {
            const auto size=active[i];
            if (!size.width) continue;
            auto &surface=cache[i];
            if (!surface || surface->extent.width!=size.width || surface->extent.height!=size.height)
                surface=make_surface(size);
            if (!surface) return false;
        }
        return true;
    };
    return prepare(surfaces_,sizes) && prepare(snapshots_,snapshots);
}

std::shared_ptr<ImageMaterial> TextureResourceManager::material(const Image &image,
        TextureExtent size, hse_source::Opacity alpha) {
    const auto indexed = std::get_if<Image::Indexed>(&image.pixels);
    // RGBA already owns its alpha; only indexed TIM decoding uses opacity.
    if (!indexed) alpha = {};
    for (auto &entry : cache_) {
        if (entry.gpu && entry.source.pixels == image.pixels && entry.source.generation == image.generation &&
            entry.source.linear == image.linear && entry.source.sampling == image.sampling &&
            entry.opacity.zero == alpha.zero && entry.opacity.unflagged == alpha.unflagged &&
            entry.opacity.flagged == alpha.flagged) {
            entry.last = ++age_;
            return entry.gpu;
        }
    }
    auto replacement = std::make_shared<ImageMaterial>();
    std::vector<hse_source::Pixel> expanded;
    std::span<const hse_source::Pixel> rgba;
    if (indexed) {
        expanded.resize(std::size_t(size.width)*size.height);
        // The palette has 256 colors; expanding straight pixels and then
        // premultiplying in upload repeats that work for all 65536 pixels.
        if (!hse_source::expand(**indexed, alpha, expanded,hse_source::AlphaEncoding::premultiplied)) return {};
        rgba = expanded;
    } else rgba = std::get<Image::Rgba>(image.pixels)->pixels;
    const auto encoding = indexed ? ImageMaterial::Encoding::already_premultiplied :
        image.sampling == Image::Sampling::straight_alpha128 ?
        ImageMaterial::Encoding::preserve_straight : ImageMaterial::Encoding::premultiply;
    if (!replacement->upload(materials_, device_, queue_, size.width, size.height,
                             std::as_bytes(rgba), image.linear, encoding)) return {};
    const auto bytes = rgba.size_bytes();
    while (cached_bytes_ + bytes > image_budget) {
        auto entry = std::ranges::min_element(cache_, {}, [](const CachedImage &candidate) {
            return candidate.gpu ? candidate.last : UINT64_MAX;
        });
        cached_bytes_ -= entry->bytes;
        *entry = {};
    }
    auto &slot = *std::ranges::min_element(cache_, {}, &CachedImage::last);
    cached_bytes_ = cached_bytes_ - slot.bytes + bytes;
    slot = {image, replacement, alpha, bytes, ++age_};
    return replacement;
}

bool TextureResourceManager::acquire(std::span<const Image> images, hse_source::Opacity opacity,
                                    std::span<std::shared_ptr<ImageMaterial>> output) {
    if (!ready() || images.size() > max_images || output.size() < images.size()) return false;
    std::uint64_t bytes = 0;
    std::array<TextureExtent,max_images> sizes{};
    for (std::size_t i = 0; i < images.size(); ++i) {
        const auto size = texture_extent(images[i]);
        if (!size || size->width > max_extent_ || size->height > max_extent_ ||
            std::uint64_t(size->width)*size->height > (image_budget-bytes)/4) return false;
        for (std::size_t j = 0; j < i; ++j) if (images[i].ordinal == images[j].ordinal) return false;
        bytes += 4ull*size->width*size->height;
        sizes[i] = *size;
    }
    std::array<std::shared_ptr<ImageMaterial>,max_images> acquired;
    for (std::size_t i = 0; i < images.size(); ++i) {
        acquired[i] = material(images[i], sizes[i], opacity);
        if (!acquired[i]) return false;
    }
    std::copy_n(acquired.begin(), images.size(), output.begin());
    return true;
}

} // namespace at1::wgpu_scene
