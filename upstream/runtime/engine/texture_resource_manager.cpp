#include "at1/texture_resource_manager.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <vector>

namespace at1::vulkan_scene {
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
    if (group_) at1VkDescriptorSetRelease(group_);
    if (texture_) at1VkTextureRelease(texture_);
}

bool ImageMaterial::reuse_texture(const MaterialPipeline &materials,At1VkDevice device,
                                 const ImageMaterial &source,bool linear) {
    if (texture_ || !device || !source.texture_) return false;
    const auto group=materials.create_material(device,source.texture_,linear);
    if (!group) return false;
    texture_=at1VkTextureAddRef(source.texture_);
    group_=group;
    encoding_=source.encoding_;
    return true;
}

bool ImageMaterial::upload(const MaterialPipeline &materials, At1VkDevice device,
                           std::uint32_t width, std::uint32_t height,
                           std::span<const std::byte> rgba, bool linear,Encoding encoding,unsigned repeat_axes,unsigned mip_count) {
    if (texture_ || !device) return false;
    auto limits=AT1_VK_LIMITS_INIT;
    if (at1VkDeviceGetLimits(device,&limits)!=At1VkStatus_Success) return false;
    std::vector<std::byte> scratch;
    return upload_reusing(materials,device,width,height,rgba,linear,encoding,
                          limits.maxTextureDimension2D,scratch,repeat_axes,mip_count);
}

bool ImageMaterial::upload_reusing(const MaterialPipeline &materials,At1VkDevice device,
        std::uint32_t width,std::uint32_t height,std::span<const std::byte> rgba,
        bool linear,Encoding encoding,std::uint32_t max_extent,std::vector<std::byte> &prepared,unsigned repeat_axes,unsigned mip_count) {
    if (texture_ || !device || !width || !height ||
        (encoding!=Encoding::premultiply && encoding!=Encoding::preserve_straight &&
         encoding!=Encoding::already_premultiplied)) return false;
    if (width>max_extent || height>max_extent || width>UINT32_MAX/4 ||
        !mip_count || mip_count>unsigned(std::bit_width(std::max(width,height)))) return false;
    std::array<At1VkRgba8MipData,32> levels{};
    std::size_t remaining=rgba.size();
    for (unsigned i=0;i<mip_count;++i) {
        const auto count=std::uint64_t(std::max(1u,width>>i))*std::max(1u,height>>i);
        if (count>remaining/4) return false;
        levels[i].wordCount=count;
        remaining-=count*4;
    }
    if (remaining) return false;

    prepared.clear();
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

    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.mipLevelCount=mip_count;
    desc.format=MaterialPipeline::color_format;
    desc.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
    const auto texture=at1VkDeviceCreateTexture(device,&desc);
    if (!texture) return false;
    const auto group=materials.create_material(device,texture,linear,repeat_axes);
    if (!group) {
        at1VkTextureRelease(texture);
        return false;
    }

    auto dst=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture=texture;
    auto layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow=width*4;
    layout.rowsPerImage=height;
    const auto upload=[&] {
        if (mip_count==1) return at1VkUploadTexture(device,&dst,rgba.data(),rgba.size(),&layout,&desc.size);
        // Vulkan's typed upload takes uint32_t words. A byte span may be unaligned.
        std::vector<std::uint32_t> aligned;
        auto bytes=rgba.data();
        if(reinterpret_cast<std::uintptr_t>(bytes)%alignof(std::uint32_t)) {
            aligned.resize(rgba.size()/4);std::memcpy(aligned.data(),bytes,rgba.size());
            bytes=reinterpret_cast<const std::byte *>(aligned.data());
        }
        for (unsigned i=0;i<mip_count;++i) {
            levels[i].pixels=reinterpret_cast<const std::uint32_t *>(bytes);
            bytes+=4*levels[i].wordCount;
        }
        return at1VkUploadRgba8MipChain(device,texture,mip_count,levels.data());
    };
    if (!upload()) {
        at1VkDescriptorSetRelease(group);
        at1VkTextureRelease(texture);
        return false;
    }
    texture_=texture;
    group_=group;
    encoding_=encoding;
    return true;
}

TextureResourceManager::TextureResourceManager(const MaterialPipeline &materials,
        At1VkDevice device)
    : materials_(materials), device_(device) {
    auto limits = AT1_VK_LIMITS_INIT;
    if (materials.ready() && device && at1VkDeviceGetLimits(device, &limits) == At1VkStatus_Success)
        max_extent_ = limits.maxTextureDimension2D;
}

void TextureResourceManager::reset() noexcept {
    image_index_.clear();
    cache_.clear();
    std::vector<hse_source::Pixel>().swap(expanded_scratch_);
    std::vector<std::byte>().swap(premultiply_scratch_);
    for (auto &surface : surfaces_) surface.reset();
    for (auto &snapshot : snapshots_) snapshot.reset();
    cached_bytes_ = 0;
}

TextureSurface::~TextureSurface() {
    if (sampled) at1VkDescriptorSetRelease(sampled);
    if (color) at1VkTextureRelease(color);
    if (depth) at1VkTextureRelease(depth);
}

std::unique_ptr<TextureSurface> TextureResourceManager::make_surface(
        TextureExtent size,bool snapshot,bool needs_depth) const {
    auto surface = std::make_unique<TextureSurface>();
    auto desc = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size = {size.width,size.height,1};
    desc.format = MaterialPipeline::color_format;
    desc.usage = At1VkTextureUsage_TextureBinding | (snapshot ? At1VkTextureUsage_CopyDst : At1VkTextureUsage_CopySrc);
    if (needs_depth) desc.usage |= At1VkTextureUsage_ColorAttachment;
    if (!snapshot && materials_.supports_local_color()) desc.usage |= At1VkTextureUsage_InputAttachment;
    surface->color = at1VkDeviceCreateTexture(device_, &desc);
    if (!surface->color) return {};
    surface->sampled = materials_.create_material(device_, surface->color, false);
    if (!surface->sampled) return {};
    if (needs_depth) {
        desc.format = MaterialPipeline::depth_format;
        desc.usage = At1VkTextureUsage_DepthStencilAttachment;
        surface->depth = at1VkDeviceCreateTexture(device_, &desc);
        if (!surface->depth) return {};
    }
    surface->extent = size;
    return surface;
}

std::optional<std::uint64_t> TextureResourceManager::surface_bytes(
        std::span<const TextureExtent> sizes,std::span<const TextureExtent> snapshots) const noexcept {
    if (!ready() || sizes.size()>max_surfaces || snapshots.size()>max_surfaces+1) return {};
    std::uint64_t bytes=0;
    const auto reserve=[&](TextureExtent size,unsigned bytes_per_texel) {
        const auto pixels=std::uint64_t(size.width)*size.height;
        if (!size.width || !size.height || size.width>max_extent_ || size.height>max_extent_ ||
            pixels>(surface_budget-bytes)/bytes_per_texel) return false;
        bytes+=bytes_per_texel*pixels;
        return true;
    };
    for (const auto size:sizes) if (!reserve(size,8)) return {};
    for (std::size_t i=0;i<snapshots.size();++i) {
        const auto size=snapshots[i];
        if ((size.width || size.height) && !reserve(size,i==0 ? 8 : 4)) return {};
    }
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
            if (!surface) continue;
            if (i<active.size() && active[i].width) {
                // The admitted budget accounts for the new active extents,
                // not both sizes. Release every superseded cache lease before
                // allocating any replacement, across both kinds of targets.
                // Published work retains its own Vulkan references.
                if (surface->extent.width!=active[i].width || surface->extent.height!=active[i].height)
                    surface.reset();
                continue;
            }
            const auto footprint=(surface->depth ? 8ull : 4ull)*surface->extent.width*surface->extent.height;
            if (footprint>spare_bytes) surface.reset();
            else spare_bytes-=footprint;
        }
    };
    trim(surfaces_,sizes);
    trim(snapshots_,snapshots);
    const auto prepare=[&](auto &cache,std::span<const TextureExtent> active,bool snapshot) {
        for (std::size_t i=0;i<active.size();++i) {
            const auto size=active[i];
            if (!size.width) continue;
            auto &surface=cache[i];
            if (!surface) surface=make_surface(size,snapshot,!snapshot || i==0);
            if (!surface) return false;
        }
        return true;
    };
    return prepare(surfaces_,sizes,false) && prepare(snapshots_,snapshots,true);
}

TextureResourceManager::ImageKey TextureResourceManager::image_key(const Image &image,
        hse_source::Opacity alpha) noexcept {
    // RGBA already owns its alpha; only indexed TIM decoding uses opacity.
    if (!std::holds_alternative<Image::Indexed>(image.pixels)) alpha = {};
    const auto id=std::visit([](const auto &p)->const void * { return p.get(); },image.pixels);
    return {id,image.generation,
        unsigned(image.pixels.index())|(image.linear?linear_sampler_bit:0u)|unsigned(image.sampling)<<3,
        unsigned(alpha.zero)|(unsigned(alpha.unflagged)<<8)|(unsigned(alpha.flagged)<<16)};
}

std::shared_ptr<ImageMaterial> TextureResourceManager::cached_material(const ImageKey &key) {
    if (const auto found=image_index_.find(key);found!=image_index_.end()) {
        cache_.splice(cache_.begin(),cache_,found->second);
        return found->second->gpu;
    }
    return {};
}

std::shared_ptr<ImageMaterial> TextureResourceManager::material(const Image &image,
        TextureExtent size, hse_source::Opacity alpha, const ImageKey &key) {
    const auto indexed = std::get_if<Image::Indexed>(&image.pixels);
    if (auto cached=cached_material(key)) return cached;
    auto replacement = std::make_shared<ImageMaterial>();
    const auto peer=sampling_peer(key);
    const auto sibling=image_index_.find(peer);
    bool shares_resident=sibling!=image_index_.end();
    if (shares_resident) {
        // Do not promote this unrequested binding over the admitted working
        // set. It may be the next eviction victim once its texture is shared.
        if (!replacement->reuse_texture(materials_,device_,*sibling->second->gpu,image.linear)) return {};
    } else {
        auto &expanded=expanded_scratch_;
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
        if (!replacement->upload_reusing(materials_, device_, size.width, size.height,
                                 std::as_bytes(rgba), image.linear, encoding,max_extent_,premultiply_scratch_)) return {};
    }
    // Sampler variants share one immutable texture. The last cached
    // binding owns its byte charge; the binding-count cap is unchanged.
    const auto bytes = std::uint64_t(size.width)*size.height*sizeof(hse_source::Pixel);
    while (cached_bytes_+(shares_resident?0:bytes)>image_budget || cache_.size()>=max_images) {
        const auto &oldest=cache_.back();
        if (oldest.key==peer) shares_resident=false;
        if (!image_index_.contains(sampling_peer(oldest.key))) cached_bytes_-=oldest.bytes;
        image_index_.erase(oldest.key);
        cache_.pop_back();
    }
    cache_.push_front({key,image,replacement,bytes});
    try { image_index_.emplace(key,cache_.begin()); }
    catch (...) { cache_.pop_front(); throw; }
    if (!shares_resident) cached_bytes_+=bytes;
    return replacement;
}

bool TextureResourceManager::acquire(std::span<const Image> images, hse_source::Opacity opacity,
                                    std::span<std::shared_ptr<ImageMaterial>> output) {
    if (!ready() || images.size() > max_images || output.size() < images.size()) return false;
    std::uint64_t bytes = 0;
    std::array<TextureExtent,max_images> sizes{};
    std::array<ImageKey,max_images> keys{};
    // Admission is local to the request. The texture index ignores the
    // sampler, while ordinals must stay unique even for shared texels.
    // Slots store input index + 1; at most half can be occupied.
    static_assert(max_images < UINT8_MAX && (max_images & (max_images-1))==0);
    constexpr std::size_t mask=2*max_images-1;
    const bool indexed=images.size()>24;
    std::array<std::uint8_t,mask+1> ordinals, textures;
    if (indexed) { ordinals.fill(0); textures.fill(0); }
    const auto texels=[](ImageKey key) {
        key.mode &= ~linear_sampler_bit;
        return key;
    };
    for (std::size_t i = 0; i < images.size(); ++i) {
        const auto size = texture_extent(images[i]);
        if (!size || size->width > max_extent_ || size->height > max_extent_) return false;
        keys[i]=image_key(images[i],opacity);
        bool repeated=false;
        if (indexed) {
            const auto id=images[i].ordinal;
            auto ordinal_slot=(id^(id>>7))&mask;
            while (const auto o=ordinals[ordinal_slot]) {
                if (images[o-1].ordinal==id) return false;
                ordinal_slot=(ordinal_slot+1)&mask;
            }
            ordinals[ordinal_slot]=static_cast<std::uint8_t>(i+1);
            const auto image=texels(keys[i]);
            auto texture_slot=ImageHash{}(image)&mask;
            while (const auto t=textures[texture_slot]) {
                if (texels(keys[t-1])==image) { repeated=true; break; }
                texture_slot=(texture_slot+1)&mask;
            }
            if (!repeated) textures[texture_slot]=static_cast<std::uint8_t>(i+1);
        } else {
            const auto peer=sampling_peer(keys[i]);
            for (std::size_t j = 0; j < i; ++j) {
                if (images[i].ordinal == images[j].ordinal) return false;
                repeated |= keys[j]==keys[i] || keys[j]==peer;
            }
        }
        if (!repeated) {
            const auto pixels=std::uint64_t(size->width)*size->height;
            if (pixels>(image_budget-bytes)/4) return false;
            bytes+=4*pixels;
        }
        sizes[i] = *size;
    }
    std::array<std::shared_ptr<ImageMaterial>,max_images> acquired;
    // Protect the whole admitted working set before the first miss can evict
    // an older entry. Uploading in request order can otherwise evict a warm
    // image requested later, causing a full reload after one image changes.
    // The validated set fits both limits, so misses can retire inactive LRU
    // entries without displacing any of these retained materials.
    for (std::size_t i = 0; i < images.size(); ++i)
        acquired[i] = cached_material(keys[i]);
    for (std::size_t i = 0; i < images.size(); ++i) {
        if (!acquired[i]) acquired[i] = material(images[i], sizes[i], opacity,keys[i]);
        if (!acquired[i]) return false;
    }
    std::copy_n(acquired.begin(), images.size(), output.begin());
    return true;
}

} // namespace at1::vulkan_scene
