#pragma once
// Immutable source images own their decoded texture storage. No source address,
// packed memory, page revision or GPU palette slot enters this cache.
#include <at1/vulkan.h>
#include <at1/texture_sampling.hpp>
#include <at1/vulkan_upload_stream.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>
#include "at1_hd_textures.hpp"
#include "at1_dds.hpp"
#include "native_image_binding.hpp"
#include "native_pc_material.hpp"
#include "native_rgb_binding.hpp"
#include "native_texture_opacity.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_tail_trace.hpp"

namespace ps2::renderer::gpu::hw {

using native_image::source_texture_extent;

inline bool replacement_requires_exact_alpha(const std::uint32_t *setup) {
    const auto raster=pc_material::decode(setup);
    constexpr unsigned alpha_blend=8u,pabe=1024u;
    const bool per_pixel_blend=(raster.flags&(pabe|alpha_blend))==(pabe|alpha_blend);
    return raster.texture_opacity!=pc_material::TextureOpacity::vertex &&
        (raster.tests_opacity() || per_pixel_blend);
}

struct SampledStorageLayout {
    At1VkTextureFormat format{};
    unsigned width{},height{},levels{};
    auto operator<=>(const SampledStorageLayout &) const = default;
};

struct TextureReplacementKey {
    std::weak_ptr<const void> payload;
    // An immutable owner can supply several nonoverlapping views.
    const void *origin{};
    std::array<unsigned,4> layout;
    bool operator<(const TextureReplacementKey &other) const {
        if(payload.owner_before(other.payload))return true;
        if(other.payload.owner_before(payload))return false;
        if(origin!=other.origin)return std::less<const void *>{}(origin,other.origin);
        return layout<other.layout;
    }
};

struct SampledUpload {
    struct Level {
        std::shared_ptr<const void> borrowed;
        std::vector<std::uint32_t> decoded;
        std::span<const std::uint32_t> words;
        std::shared_ptr<const texture_program::Pixels> program;
    };
    using Key=std::variant<native_image::Texture::Key,TextureReplacementKey>;
    SampledStorageLayout layout;
    Key key;
    std::array<Level,7> levels; // authored GS levels
    std::vector<std::vector<std::uint32_t>> generated;
    bool generate_mips{};
    texture_program::Mapping mapping;
    std::uint64_t revision{};
    unsigned pending_bc_format{};
    bool sampling_started{};
};

struct DecodedTexture {
    const std::uint64_t content_id=[] {
        static std::atomic_uint64_t next{1};
        return next.fetch_add(1,std::memory_order_relaxed);
    }();
    At1VkTexture texture{};
    // Every recorder that can sample these immutable pixels keeps the same
    // one-shot initialization. Cancelling its first consumer leaves it ready
    // for a later source or visual recorder, independently of upload streams.
    ::at1::vulkan::UploadReceipt initialization;
    // Texture identity and opacity belong to the immutable pixels. A retained
    // command can classify or discard them before a recorder needs an image.
    std::unique_ptr<SampledUpload> upload;
    // RGB-only draws can sample these immutable host-visible words directly.
    // A material requiring an image promotes the same publication once.
    At1VkBuffer rgb_words{};
    NativeRgbBinding rgb_binding;
    std::shared_ptr<const native_image::Palette> palette_contents;
    // Immutable sample-domain bound, including all uploaded mip levels.
    // A material can prove ordinary opacity without rereading the image or
    // palette on every source or interpolated draw.
    pc_material::AlphaRange alpha=pc_material::AlphaRange::bytes();
    AtlasOpacity atlas_opacity;
    std::optional<std::uint32_t> uniform_rgb_texel; // first decoded texel when all RGB bytes agree
    bool binary_level_zero{}; // decoded alpha is always 0 or GS unit (128)
    std::uint64_t bytes{};
    void use(At1VkEncoder encoder) {
        initialization.use(encoder);
    }
    ~DecodedTexture() {
        if(rgb_words)at1VkBufferRelease(rgb_words);
        if(texture)at1VkTextureRelease(texture);
    }
};

inline At1VkTexture allocate_sampled_texture(At1VkDevice device,
        At1VkTextureFormat format,unsigned width,unsigned height,unsigned levels) {
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.mipLevelCount=levels;
    desc.format=format;
    desc.usage=At1VkTextureUsage_CopyDst|At1VkTextureUsage_TextureBinding;
    const hitch_history::Scope allocate("sampled-image-allocation","graphics",tail_trace::source_frame,width,height);
    auto texture=at1VkDeviceCreateTexture(device,&desc);
    if(!texture)throw std::runtime_error("Cannot allocate native sampled texture");
    return texture;
}

inline std::shared_ptr<DecodedTexture> make_sampled_texture(At1VkDevice device,
        At1VkTextureFormat format,unsigned width,unsigned height,unsigned levels) {
    auto value=std::make_shared<DecodedTexture>();
    value->texture=allocate_sampled_texture(device,format,width,height,levels);
    return value;
}

inline void upload_sampled_texture(At1VkDevice device,At1VkTexture texture,unsigned level,
        unsigned width,unsigned height,std::span<const std::uint32_t> words) {
    auto copy=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    copy.texture=texture;
    copy.mipLevel=level;
    auto layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    const At1VkExtent3D extent{width,height,1};
    if(!at1VkUploadTexture(device,&copy,words.data(),words.size_bytes(),&layout,&extent))
        throw std::runtime_error("Cannot upload native replacement texture");
}

class TextureDecoder {
    using ReleaseBindings=void (*)(const std::shared_ptr<DecodedTexture> &);
    ReleaseBindings release_cached_bindings_{};
    At1VkDevice device_{};
    // One graphics-owned staging stream serves all immutable image recipes.
    // Its reusable pages are independent of any cancellable output recording.
    std::unique_ptr<::at1::vulkan::UploadStream> initialization_;
    std::array<At1VkSampler,4> linear_samplers_{},mip_samplers_{};
    static void release_samplers(std::array<At1VkSampler,4> &samplers) {
        for(auto &sampler:samplers)if(sampler)at1VkSamplerRelease(std::exchange(sampler,nullptr));
    }
    unsigned sampled_levels(unsigned width,unsigned height) const {
        return mip_filtering() ? std::min(14u,::at1::texture_sampling::full_levels(width,height)) : 1u;
    }
    bool supports_bc_{};
    texture_program::Cache programs_;
    texture_program::PaletteCache palettes_;
    std::shared_ptr<TextureSupportCache> opacity_cache_;
    std::uint64_t expanded_texels_{};
    std::uint64_t recipe_builds_{},recipe_hits_{},recipe_evictions_{},recipe_retirements_{};
    using StorageLayout=SampledStorageLayout;
    using ReplacementKey=TextureReplacementKey;
    struct OwnedEntry;
    using StorageIndex=std::multimap<StorageLayout,OwnedEntry *>;
    StorageIndex storage_;
    struct OwnedEntry {
        // The scene owns live results even after the cache gives up its
        // retention. Forgetting that identity would upload a second copy.
        std::weak_ptr<const void> source;
        std::vector<std::weak_ptr<const native_image::Image>> lower_mips;
        std::optional<std::weak_ptr<const native_image::Palette>> palette_publication;
        std::weak_ptr<DecodedTexture> resident;
        // Sampling releases the recipe before it can retain GPU storage.
        // The entry can therefore occupy only one of the two queues.
        std::shared_ptr<DecodedTexture> retained;
        std::uint64_t prepared_charge{};
        StorageLayout layout;
        StorageIndex::iterator storage;
        OwnedEntry *previous{},*next{};
        void observe(const std::weak_ptr<const void> &payload) {
            if(source.expired())source=payload;
        }
        void observe(const native_image::Texture &input) {
            const auto published=[](const auto &image) -> const auto & {
                return image->pixel_source ? image->pixel_source : image;
            };
            if(source.expired())source=published(input.images[0]);
            if (input.palette && (!palette_publication || palette_publication->expired()))
                palette_publication=input.palette;
            if(input.levels==1)return;
            lower_mips.resize(input.levels-1);
            for(unsigned i=1;i<input.levels;++i)
                if(lower_mips[i-1].expired())lower_mips[i-1]=published(input.images[i]);
        }
        bool has_live_source() const {
            // A mip or CLUT change can retire an entire sampled revision
            // while the base-level image continues to be used by the game.
            if(source.expired() || (palette_publication && palette_publication->expired()))return false;
            return std::ranges::none_of(lower_mips,[](const auto &mip){return mip.expired();});
        }
    };
    std::map<native_image::Texture::Key,OwnedEntry> owned_;
    native_image::Texture::Key owned_cursor_{};
    using HdImage=std::shared_ptr<const ::at1::image::Data>;
    std::map<ReplacementKey,OwnedEntry> replacements_;
    ReplacementKey replacement_cursor_{};
    struct Recency {
        OwnedEntry *oldest{},*newest{};
        void unlink(OwnedEntry &entry) noexcept {
            if(entry.previous)entry.previous->next=entry.next;
            else oldest=entry.next;
            if(entry.next)entry.next->previous=entry.previous;
            else newest=entry.previous;
            entry.previous=entry.next=nullptr;
        }
        void append(OwnedEntry &entry) noexcept {
            entry.previous=newest;
            if(newest)newest->next=&entry;
            else oldest=&entry;
            newest=&entry;
        }
        void touch(OwnedEntry &entry) noexcept {
            if(newest==&entry)return;
            unlink(entry);
            append(entry);
        }
    };
    Recency prepared_,sampled_;
    std::uint64_t prepared_bytes_{};
    static constexpr std::uint64_t prepared_budget=8ull<<20;
    std::uint64_t retained_bytes_{},budget_evictions_{};
    std::uint64_t budget_=96ull<<20;
    void release_prepared(OwnedEntry &entry) noexcept {
        prepared_.unlink(entry);
        prepared_bytes_-=std::exchange(entry.prepared_charge,0);
        entry.retained.reset();
    }
    static std::uint64_t preparation_charge(const OwnedEntry &entry,const DecodedTexture &value) noexcept {
        auto bytes=std::uint64_t(sizeof(OwnedEntry)+sizeof(native_image::Texture::Key)+4*sizeof(void *)+
            sizeof(DecodedTexture)+sizeof(SampledUpload));
        bytes+=entry.lower_mips.capacity()*sizeof(entry.lower_mips.front());
        bytes+=value.atlas_opacity.retention_charge();
        const auto &upload=*value.upload;
        if(upload.mapping.palette) {
            bytes+=sizeof(texture_program::PaletteColors);
            if(upload.mapping.palette->contents)bytes+=sizeof(native_image::Palette);
        }
        for(const auto &level:upload.levels) {
            if(level.program)bytes+=level.program->retention_charge()+sizeof(native_image::ImagePixels);
            else if(level.borrowed)bytes+=level.words.size_bytes();
            bytes+=level.decoded.capacity()*sizeof(std::uint32_t);
        }
        // Shared backing data is charged per recipe conservatively. Thus a
        // recipe cannot extend a separate pixel/palette owner's byte budget.
        return bytes;
    }
    void retain_prepared(OwnedEntry &entry,const std::shared_ptr<DecodedTexture> &value) noexcept {
        if(value->texture || value->rgb_words || !value->upload || value->upload->sampling_started)return;
        // Native sources have a distinct logical publication. Replacement
        // keys currently observe their borrowed payload itself, so retaining
        // that recipe would make its retirement observation self-owning.
        if(!std::holds_alternative<native_image::Texture::Key>(value->upload->key))return;
        const auto charge=preparation_charge(entry,*value);
        if(charge>prepared_budget)return;
        while(prepared_.oldest && prepared_bytes_+charge>prepared_budget) {
            release_prepared(*prepared_.oldest);++recipe_evictions_;
        }
        entry.retained=value;entry.prepared_charge=charge;
        prepared_bytes_+=charge;prepared_.append(entry);
    }
    void unretain(OwnedEntry &entry) {
        storage_.erase(entry.storage);
        sampled_.unlink(entry);
        retained_bytes_-=entry.retained->bytes;
        entry.retained.reset();
    }
    void make_room(std::uint64_t incoming) {
        if(incoming>budget_)return; // required oversized leases do not replace the cache
        while(sampled_.oldest && retained_bytes_+incoming>budget_) {
            auto &old=*sampled_.oldest;
            unretain(old);
            ++budget_evictions_;
        }
    }
    void retain(OwnedEntry &entry,const std::shared_ptr<DecodedTexture> &value) {
        if(entry.retained) {
            sampled_.touch(entry);
        } else if(value->bytes<=budget_) {
            make_room(value->bytes);
            entry.storage=storage_.emplace(entry.layout,&entry);
            entry.retained=value;
            sampled_.append(entry);
            retained_bytes_+=value->bytes;
        }
    }
    template<class Map,class SourceOwner>
    std::shared_ptr<DecodedTexture> reuse(Map &entries,const typename Map::key_type &key,
                                          const SourceOwner &source,bool sample) {
        const auto found=entries.find(key);
        if(found==entries.end())return {};
        auto &entry=found->second;
        // A retained result is already owned. Only a genuinely weak lease
        // needs the atomic promotion and expiry check.
        if(auto value=entry.retained ? entry.retained : entry.resident.lock()) {
            // A history hit can republish identical bytes after their previous
            // logical lifetime ended, while the decoded allocation is still warm.
            entry.observe(source);
            if(entry.prepared_charge) {
                ++recipe_hits_;
                if(sample)release_prepared(entry);
                else prepared_.touch(entry);
            } else if(entry.retained)sampled_.touch(entry);
            // Preparing a frame may touch sampled storage but never evict it.
            else if(!sample)retain_prepared(entry,value);
            else if(value->texture || value->rgb_words)retain(entry,value);
            return value;
        }
        entries.erase(found);
        return {};
    }
    template<class Map,class SourceOwner>
    void remember(Map &entries,const typename Map::key_type &key,const std::shared_ptr<DecodedTexture> &value,
                  const SourceOwner &source,StorageLayout layout,bool keep_recipe=true) {
        auto &entry=entries.try_emplace(key).first->second;
        entry.layout=layout;entry.observe(source);
        entry.resident=value;
        if(value->texture || value->rgb_words)retain(entry,value);
        else if(keep_recipe)retain_prepared(entry,value);
    }
    template<class Map>
    void prune(Map &entries,typename Map::key_type &cursor,bool retire_unused_rgb=true) {
        // Bounded cold-admission cleanup also retires weak oversized entries.
        texture_program::prune_expired(entries,cursor,[&](OwnedEntry &entry) {
            if(entry.prepared_charge && !entry.has_live_source()) {release_prepared(entry);++recipe_retirements_;}
            if(retire_unused_rgb && entry.retained && entry.retained->rgb_words && !entry.has_live_source())
                unretain(entry);
            return entry.resident.expired();
        });
    }
    At1VkTexture take_retired(const StorageLayout &layout) {
        prune(owned_,owned_cursor_);
        prune(replacements_,replacement_cursor_);
        // Identity cleanup is incremental. Physical allocation is decided by
        // every compatible retained image, including entries in the other cache.
        const auto [begin,end]=storage_.equal_range(layout);
        for(auto candidate=begin;candidate!=end;++candidate) {
            auto &entry=*candidate->second;
            if(!entry.retained->texture || entry.has_live_source())continue;
            if(entry.retained.use_count()!=1 && release_cached_bindings_)
                release_cached_bindings_(entry.retained);
            if(entry.retained.use_count()!=1)continue;
            // The cache may drop its own descriptor. A still-recorded draw
            // retains the native image independently and prevents recycling.
            entry.retained->rgb_binding.reset();
            if(auto texture=at1VkTakeRetiredSampledTexture(&entry.retained->texture,
                    layout.format,layout.width,layout.height,layout.levels)) {
                unretain(entry);
                return texture;
            }
        }
        return {};
    }
public:
    struct PreparationWork {
        std::uint64_t scanned_texels,expanded_texels,programs,program_hits,support_texels,support_planes,support_hits;
        std::size_t retained_program_bytes;
        std::uint64_t palette_entries,palette_programs,palette_hits;
        std::size_t retained_palette_bytes;
        std::uint64_t recipes,recipe_hits,retained_recipe_bytes,recipe_evictions,recipe_retirements;
    };
    PreparationWork preparation_work() const noexcept {
        const auto p=programs_.work();
        const auto c=palettes_.work();
        const auto s=opacity_cache_ ? opacity_cache_->work() : TextureSupportCache::Work{};
        return {p.scanned_texels,expanded_texels_,p.programs,p.hits,s.scanned_texels,s.planes,s.hits,p.retained_bytes,
            c.entries,c.programs,c.hits,c.retained_bytes,
            recipe_builds_,recipe_hits_,prepared_bytes_,recipe_evictions_,recipe_retirements_};
    }
    struct CacheUsage { std::uint64_t bytes,budget_evictions;std::size_t entries; };
    CacheUsage cache_usage() const noexcept {
        // Evicting cache retention does not free an in-flight scene's lease.
        std::uint64_t live=0;
        const auto bytes=[](const auto &entries) {
            std::uint64_t sum=0;
            for(const auto &[key,entry]:entries)if(const auto value=entry.resident.lock())
                if(value->texture || value->rgb_words)sum+=value->bytes;
            return sum;
        };
        live=bytes(owned_)+bytes(replacements_);
        return {live,budget_evictions_,owned_.size()+replacements_.size()};
    }
    explicit TextureDecoder(ReleaseBindings release_cached_bindings=nullptr)
        :release_cached_bindings_(release_cached_bindings) {}
    TextureDecoder(const TextureDecoder &)=delete;
    TextureDecoder &operator=(const TextureDecoder &)=delete;
    ~TextureDecoder() {reset();}
    void reset() {
        prepared_={};sampled_={};prepared_bytes_=0;
        storage_.clear();owned_.clear();replacements_.clear();
        initialization_.reset();
        owned_cursor_={};replacement_cursor_={};
        retained_bytes_=0;device_=nullptr;supports_bc_=false;
        programs_.clear();palettes_.clear();opacity_cache_.reset();expanded_texels_=0;
        recipe_builds_=recipe_hits_=recipe_evictions_=recipe_retirements_=0;
        release_samplers(linear_samplers_);
        release_samplers(mip_samplers_);
    }
    bool init(At1VkDevice device,bool discrete_adapter=false) {
        if(device_!=device) {
            reset();device_=device;
            supports_bc_=at1VkDeviceHasFeature(device_,At1VkFeatureName_TextureCompressionBC);
            using ::at1::texture_sampling::create_sampler;
            for(unsigned address=0;address<linear_samplers_.size();++address) {
                linear_samplers_[address]=create_sampler(device_,3u^address,true);
                if(!linear_samplers_[address]) {reset();return false;}
            }
            for(unsigned address=0;address<mip_samplers_.size();++address) {
                mip_samplers_[address]=create_sampler(device_,3u^address,true,8);
                if(!mip_samplers_[address]) {
                    release_samplers(mip_samplers_);
                    break;
                }
            }
        }
        budget_=(discrete_adapter ? 256ull : 96ull)<<20;
        return device_;
    }
    bool mip_filtering() const {return mip_samplers_[0]!=nullptr;}
    At1VkSampler sampler(const std::uint32_t *setup,bool allow_mips=true) const {
        const auto address=setup ? ((setup[7]>>24)&1u)|((setup[7]>>25)&2u) : 0u;
        return setup && allow_mips && mip_filtering() ? mip_samplers_[address] : linear_samplers_[address];
    }
    // Admit the immutable sampling program and its color/coverage proof. The
    // program owns source facts independently of palette and TEXA revisions;
    // only a recorder requesting image() materializes final physical mip rows.
    std::shared_ptr<DecodedTexture> prepare(const native_image::Texture &source,bool sample=false) {
        if(!source.width || !source.height || !source.levels || source.levels>source.images.size())
            throw std::runtime_error("Invalid native sampled image extent");
        for(unsigned i=0;i<source.levels;++i)
            if(!source.images[i] || !source.images[i]->complete())
                throw std::runtime_error("Missing native sampled image level");
        const auto key=source.key(native_image::Texture::Identity::pixels);
        if(auto value=reuse(owned_,key,source,sample))return value;
        if(!sample)prune(owned_,owned_cursor_,false);
        const hitch_history::Scope prepare("texture-prepare","graphics",tail_trace::source_frame,
            source.images[0]->revision,std::uint64_t(source.width)*source.height);
        const auto mip_extent=1u<<(source.levels-1);
        auto width=source.width,height=source.height;
        if(source.levels>1) {
            width=std::bit_ceil(width);
            height=std::bit_ceil(height);
            if(std::max(width,height)<mip_extent)width=mip_extent;
        }
        auto value=std::make_shared<DecodedTexture>();
        auto &upload=*(value->upload=std::make_unique<SampledUpload>());
        ++recipe_builds_;
        upload.layout={At1VkTextureFormat_RGBA8Unorm,width,height,source.levels};
        upload.key=key;
        upload.revision=source.images[0]->pixels->revision;
        bool reused_palette=false,reused_pixels=true;
        upload.mapping=palettes_.acquire(source.palette,source.palette_format,
            source.texa,source.aem,&reused_palette);
        pc_material::AlphaRange alpha;
        const bool atlas=source.levels==1 && source.palette;
        for(unsigned i=0;i<source.levels;++i) {
            const auto w=std::max(1u,(source.width+(1u<<i)-1)>>i);
            const auto h=std::max(1u,(source.height+(1u<<i)-1)>>i);
            const auto physical_w=std::max(1u,width>>i);
            const auto physical_h=std::max(1u,height>>i);
            auto &level=upload.levels[i];
            bool reused=false;
            level.program=programs_.acquire(*source.images[i],w,h,&reused);
            reused_pixels&=reused;
            const auto proof=level.program->classify(upload.mapping);
            alpha=i ? pc_material::unite(alpha,proof.alpha) : proof.alpha;
            if(!i)value->binary_level_zero=proof.binary;
            if(source.levels==1)value->uniform_rgb_texel=proof.uniform_rgb_texel;
            if(atlas && level.program->indexed()) {
                if(!opacity_cache_)opacity_cache_=std::make_shared<TextureSupportCache>();
                value->atlas_opacity.bind(level.program,upload.mapping,proof.alpha,opacity_cache_);
            }
            // Direct RGBA prefixes already are the upload representation.
            // Everything else remains a program until its first real sample.
            level.words=level.program->borrow(physical_w,physical_h);
            if(!level.words.empty())level.borrowed=level.program->storage();
        }
        // Never overwrite or extend authored guest mip chains.
        if(source.levels==1) {
            upload.layout.levels=sampled_levels(width,height);
            upload.generate_mips=upload.layout.levels>1;
        }
        value->bytes=::at1::texture_sampling::RgbaMips(width,height,upload.layout.levels).bytes();
        value->alpha=alpha;
        if(source.palette)value->palette_contents=source.palette->contents.lock();
        // A one-shot source stream keeps only weak recipes. Existing source
        // and palette owners already prove reuse without another history table.
        remember(owned_,key,value,source,upload.layout,!sample && reused_pixels && reused_palette);
        return value;
    }

    std::shared_ptr<DecodedTexture> acquire(const native_image::Texture &source,At1VkEncoder encoder) {
        if(!encoder)throw std::invalid_argument("Sampled image requires a recording consumer");
        auto value=prepare(source,true);
        image(value,encoder);
        return value;
    }

    std::shared_ptr<DecodedTexture> acquire_rgb_surface(unsigned width,unsigned height,const ::at1::hd::BlockPayload &pixels,
            At1VkEncoder encoder) {
        if(!encoder)throw std::invalid_argument("RGB image requires a recording consumer");
        if(!width || !height || std::uint64_t(width)*height!=pixels.size())
            throw std::invalid_argument("Invalid native RGB dimensions");
        const ReplacementKey key{pixels.storage_identity(),pixels.data(),{width,height,4,false}};
        auto value=reuse(replacements_,key,key.payload,true);
        if(value && (value->rgb_words || value->texture)) {
            value->use(encoder);
            return value;
        }
        prune(replacements_,replacement_cursor_);
        const auto bytes=std::uint64_t(pixels.size())*sizeof(std::uint32_t);
        make_room(bytes);
        if(!value) {
            value=std::make_shared<DecodedTexture>();
            value->alpha={};
        }
        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.label={"native RGB surface image",24};desc.size=bytes;
        desc.usage=At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc;
        desc.memory=At1VkMemory_Upload;
        using Buffer=std::unique_ptr<std::remove_pointer_t<At1VkBuffer>,decltype(&at1VkBufferRelease)>;
        Buffer buffer(at1VkDeviceCreateBuffer(device_,&desc),at1VkBufferRelease);
        auto *mapped=buffer ? at1VkBufferHostPointer(buffer.get()) : nullptr;
        if(!mapped)throw std::runtime_error("Cannot map immutable RGB pixels");
        std::memcpy(mapped,pixels.data(),bytes);
        if(!at1VkBufferFlush(buffer.get(),0,bytes))
            throw std::runtime_error("Cannot publish immutable RGB pixels");
        value->rgb_words=buffer.release();
        if(value->upload)value->upload->levels[0]={};
        value->bytes=bytes;
        remember(replacements_,key,value,key.payload,{At1VkTextureFormat_RGBA8Unorm,width,height,1});
        return value;
    }

    std::shared_ptr<DecodedTexture> prepare_replacement(const HdImage &source,bool exact_alpha,bool sample=false) {
        auto value=prepare_replacement(source->width,source->height,source->format,source->blocks,exact_alpha,sample);
        if(!value->alpha.known)
            value->alpha=pc_material::alpha_range({source->blocks.data(),source->blocks.size()});
        return value;
    }

    std::shared_ptr<DecodedTexture> acquire_replacement(const HdImage &source,bool exact_alpha,At1VkEncoder encoder) {
        if(!encoder)throw std::invalid_argument("Sampled image requires a recording consumer");
        auto value=prepare_replacement(source,exact_alpha,true);
        image(value,encoder);
        return value;
    }

    At1VkTexture image(const std::shared_ptr<DecodedTexture> &value,At1VkEncoder encoder) {
        if(!encoder)throw std::invalid_argument("Sampled image requires a recording consumer");
        if(value->texture) {
            value->use(encoder);
            return value->texture;
        }
        if(!value->upload)throw std::logic_error("Sampled image has no prepared upload");
        auto &upload=*value->upload;
        const auto *replacement=std::get_if<ReplacementKey>(&upload.key);
        auto &entry=replacement ? replacements_.at(*replacement) :
            owned_.at(std::get<native_image::Texture::Key>(upload.key));
        // Sampling, including a failed/cancelled upload, cannot leave GPU or
        // expanded mip storage pinned by the independent recipe cache.
        upload.sampling_started=true;
        if(entry.prepared_charge)release_prepared(entry);
        const auto [format,width,height,levels]=upload.layout;
        if(!replacement) {
            const auto authored=upload.generate_mips ? 1u : levels;
            for(unsigned i=0;i<authored;++i) {
                auto &level=upload.levels[i];
                if(!level.words.empty())continue;
                const auto w=std::max(1u,width>>i),h=std::max(1u,height>>i);
                const hitch_history::Scope decode("texture-decode","graphics",tail_trace::source_frame,
                    upload.revision,std::uint64_t(w)*h);
                level.decoded=level.program->expand(upload.mapping,w,h);
                level.words=level.decoded;
                expanded_texels_+=std::uint64_t(w)*h;
            }
        } else if(upload.pending_bc_format) {
            // Defer the full RGBA allocation until the first actual reader.
            // A failed upload keeps the completed RGBA words for retry.
            auto &level=upload.levels[0];
            const auto count=std::size_t(width)*height;
            const hitch_history::Scope decode("texture-replacement-decode","graphics",tail_trace::source_frame,
                level.words.size_bytes(),count);
            auto rgba=std::make_shared_for_overwrite<std::uint32_t[]>(count);
            ::at1::dds::decode_region({width,height,upload.pending_bc_format,level.words},
                                      0,0,width,height,{rgba.get(),count});
            level.words={rgba.get(),count};
            level.borrowed=std::move(rgba);
            upload.pending_bc_format=0;
        }
        using Image=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
        Image texture(nullptr,at1VkTextureRelease);
        if(!initialization_)initialization_=std::make_unique<::at1::vulkan::UploadStream>(device_);
        auto capture=initialization_->capture();
        texture.reset(take_retired(upload.layout));
        if(!value->rgb_words)make_room(value->bytes);
        // Fresh initial layouts and every uploaded level belong to one
        // receipt. Recycled allocations keep the same pixel dependency.
        if(!texture)texture.reset(allocate_sampled_texture(device_,format,width,height,levels));
        if(value->rgb_words) {
            auto to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
            to.texture=texture.get();
            const auto layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            const At1VkExtent3D extent{width,height,1};
            if(!at1VkUploadTextureFromBuffer(device_,&to,value->rgb_words,&layout,&extent))
                throw std::runtime_error("Cannot promote immutable RGB pixels to a sampled texture");
        } else if(!replacement || upload.generate_mips) {
            ::at1::texture_sampling::RgbaMips mips(width,height,levels);
            if(upload.generate_mips) {
                if(!mips.generate(upload.levels[0].words,upload.generated))
                    throw std::runtime_error("Invalid source for native mip chain");
            } else {
                for(unsigned i=0;i<levels;++i)
                    if(!mips.bind(i,upload.levels[i].words))
                        throw std::runtime_error("Invalid authored native mip level");
            }
            const hitch_history::Scope copy("texture-mip-upload","graphics",tail_trace::source_frame,
                upload.revision,value->bytes);
            if(!mips.upload(device_,texture.get()))
                throw std::runtime_error("Cannot upload native sampled texture");
        } else upload_sampled_texture(device_,texture.get(),0,width,height,upload.levels[0].words);
        // Publish the image and its dependency together. On failure the
        // immutable CPU words or RGB buffer still belong to this recipe.
        value->initialization=capture.seal();
        value->texture=texture.release();
        if(value->rgb_words) {
            value->rgb_binding.reset();
            at1VkBufferRelease(std::exchange(value->rgb_words,nullptr));
        }
        value->upload.reset();
        retain(entry,value);
        value->use(encoder);
        return value->texture;
    }

private:
    std::shared_ptr<DecodedTexture> prepare_replacement(unsigned width,unsigned height,unsigned source_format,
            const ::at1::hd::BlockPayload &pixels,bool exact_alpha,bool sample) {
        const bool compressed=source_format<=3;
        // BC3 hardware interpolation can move an integer alpha across a
        // coverage/PABE boundary. The first sampler needs integer RGBA.
        // BC and RGBA replacements use the same integer mip builder. A raw
        // RGB surface is still a single-level buffer and cannot back this view.
        const auto levels=source_format<=4 ? sampled_levels(width,height) : 1u;
        const bool transcode=compressed && (levels>1 || !supports_bc_ || (source_format==3 && exact_alpha));
        const ReplacementKey key{pixels.storage_identity(),pixels.data(),
            {width,height,source_format,unsigned(transcode)|(levels>1 ? 2u : 0u)}};
        if(auto value=reuse(replacements_,key,key.payload,sample)) {
            if(value->rgb_words && !value->upload) {
                value->upload=std::make_unique<SampledUpload>();
                value->upload->layout={At1VkTextureFormat_RGBA8Unorm,width,height,1};
                value->upload->key=key;
            }
            return value;
        }
        if(!sample)prune(replacements_,replacement_cursor_,false);
        const hitch_history::Scope prepare("texture-replacement-prepare","graphics",tail_trace::source_frame,
            pixels.size()*sizeof(std::uint32_t),std::uint64_t(width)*height);
        const At1VkTextureFormat formats[]{At1VkTextureFormat_BC1RGBAUnorm,At1VkTextureFormat_BC2RGBAUnorm,
            At1VkTextureFormat_BC3RGBAUnorm,At1VkTextureFormat_RGBA8Unorm,At1VkTextureFormat_BGRA8Unorm};
        if(source_format<1 || source_format>std::size(formats))
            throw std::runtime_error("Invalid native replacement texture format");
        auto format=formats[source_format-1];
        auto value=std::make_shared<DecodedTexture>();
        auto &upload=*(value->upload=std::make_unique<SampledUpload>());
        ++recipe_builds_;
        auto &level=upload.levels[0];
        level.borrowed=key.payload.lock();
        level.words={pixels.data(),pixels.size()};
        value->bytes=level.words.size_bytes();
        if(transcode) {
            format=At1VkTextureFormat_RGBA8Unorm;
            upload.pending_bc_format=source_format;
            const auto [low,high]=::at1::dds::block_alpha_bounds({width,height,source_format,level.words});
            value->alpha={low,high,true};
            value->bytes=std::uint64_t(width)*height*sizeof(std::uint32_t);
        } else if(compressed) {
            // The final DDS block owns the padded texels. Keep the authored
            // extent in its sampling chart, including odd edges.
            width=(width+3u)&~3u;
            height=(height+3u)&~3u;
        } else value->alpha={};
        if(levels>1) {
            upload.generate_mips=true;
            value->bytes=::at1::texture_sampling::RgbaMips(width,height,levels).bytes();
        }
        upload.layout={format,width,height,levels};
        upload.key=key;
        remember(replacements_,key,value,key.payload,upload.layout,!sample);
        return value;
    }

};
}
