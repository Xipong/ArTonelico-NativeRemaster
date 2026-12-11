#pragma once

#include "native_image_binding.hpp"

namespace ps2::renderer::gpu::hw::native_image {

struct PaletteSelection {
    SourceKey image{};
    std::uint32_t first{},count{},column{},row{};
    PaletteOrder order{PaletteOrder::linear};
    bool operator==(const PaletteSelection &) const =default;
    PalettePatch patch() const noexcept {
        // Every sampled view starts at its own zero entry. The source bank
        // and CSM2 origin have already been selected by the author.
        return first<512 ? PalettePatch{0,count,column,row,order} : PalettePatch{};
    }
};

struct TextureSelection {
    SourceKey image{};
    PaletteSelection palette{};
    std::array<SourceKey,6> mips{};
    std::uint32_t width{},height{},format{},palette_format{},levels{1},texa{};
    bool aem{};
    bool operator==(const TextureSelection &) const =default;
};

// One source owner admits image views. A hot selection checks only the
// publications it actually read, never the global image generation. Retained
// scenes own the result; neither selection receipts nor the weak view index
// keep an unloaded image or an old Texture publication alive.
class TextureViews {
public:
    struct Work {
        std::uint64_t requests{},reused{},resolved{},source_reads{},palette_builds{};
    };
private:
    Registry &registry_;
    struct Dependencies {
        std::array<SourceReceipt,8> sources;
        unsigned count{};
        bool current() const noexcept {
            return count && std::all_of(sources.begin(),sources.begin()+count,
                [](const auto &receipt){return receipt.current();});
        }
    };
    struct Entry {
        TextureSelection selection;
        Dependencies dependencies;
        std::weak_ptr<const Texture> lease;
    };
    // Keep the original 128-selection bound, but let competing palette banks
    // share a set instead of repeatedly displacing one direct-mapped slot.
    struct Set { std::array<Entry,4> ways; unsigned next{}; };
    std::array<Set,32> selections_{};
    std::map<Texture::Key,std::weak_ptr<const Texture>> images_;
    using PaletteKey=std::array<std::uint64_t,7>;
    struct PaletteView {
        std::weak_ptr<const Image> source;
        std::shared_ptr<const Palette> palette;
    };
    std::map<PaletteKey,PaletteView> palettes_;
    Work work_;
    unsigned admissions_{};

    Set &set_for(const TextureSelection &selection) noexcept {
        const auto id=selection.image.object^(selection.palette.image.object<<1);
        const auto hash=(id^(id>>16)^(id>>32))*0x9e3779b97f4a7c15ull;
        const auto variant=selection.image.bank+17u*selection.palette.first+5u*selection.palette.image.bank;
        return selections_[((hash>>32)^variant)&(selections_.size()-1)];
    }
    std::shared_ptr<const Image> observe(SourceKey key,Dependencies &dependencies) {
        ++work_.source_reads;
        auto value=registry_.observe(key);
        if(value.image)dependencies.sources[dependencies.count++]=std::move(value.receipt);
        return std::move(value.image);
    }
    void admit(Set &set,const TextureSelection &selection,Dependencies dependencies,const TextureLease &lease) {
        Entry *slot=nullptr;
        for(auto &entry:set.ways) {
            if(entry.selection==selection) {slot=&entry;break;}
            if(!slot && (!entry.dependencies.current() || entry.lease.expired()))slot=&entry;
        }
        if(!slot) {
            slot=&set.ways[set.next];
            set.next=(set.next+1)%set.ways.size();
        }
        *slot={selection,std::move(dependencies),lease};
        if(++admissions_==64) {prune();admissions_=0;}
    }
public:
    explicit TextureViews(Registry &registry) :registry_(registry) {}
    TextureViews(const TextureViews &)=delete;
    TextureViews &operator=(const TextureViews &)=delete;

    void clear() {
        selections_={};images_.clear();palettes_.clear();admissions_=0;
    }
    void prune() {
        std::erase_if(images_,[](const auto &entry){return entry.second.expired();});
        std::erase_if(palettes_,[](const auto &entry){return entry.second.source.expired();});
    }
    const Work &work() const noexcept { return work_; }

    std::shared_ptr<const Palette> palette(const std::shared_ptr<const Image> &image,
                                          const PaletteSelection &selection) {
        if(!image)return {};
        const PaletteKey key{image->id,image->revision,selection.first,selection.count,
                             selection.row,selection.column,std::uint32_t(selection.order)};
        if(const auto found=palettes_.find(key);found!=palettes_.end())return found->second.palette;
        ++work_.palette_builds;
        auto value=registry_.load_palette({},*image,selection.patch());
        if(value)palettes_.emplace(key,PaletteView{image,value});
        return value;
    }

    TextureLease resolve(const TextureSelection &selection) {
        ++work_.requests;
        auto &set=set_for(selection);
        for(const auto &entry:set.ways) {
            if(entry.selection!=selection || !entry.dependencies.current())continue;
            if(auto lease=entry.lease.lock()) {++work_.reused;return lease;}
        }
        ++work_.resolved;
        if(!selection.image.object || !selection.width || !selection.height ||
           !selection.levels || selection.levels>7)return {};
        const auto format=selection.format;
        const bool four=format==0x14 || format==0x24 || format==0x2c;
        const bool indexed=four || format==0x13 || format==0x1b;
        const unsigned colors=four ? 16 : 256;
        Texture texture;
        texture.width=selection.width;texture.height=selection.height;
        texture.levels=selection.levels;texture.texa=selection.texa;texture.aem=selection.aem;
        Dependencies dependencies;
        if(indexed) {
            const auto &source=selection.palette;
            if(!source.image.object || source.count<colors)return {};
            auto image=observe(source.image,dependencies);
            if(!image || image->format!=selection.palette_format)return {};
            texture.palette_format=selection.palette_format;
            texture.palette=palette(image,source);
            if(!texture.palette)return {};
        }
        for(unsigned level=0;level<texture.levels;++level) {
            const auto width=1u+((texture.width-1)>>level);
            const auto height=1u+((texture.height-1)>>level);
            const auto source=level ? selection.mips[level-1] : selection.image;
            if(!source.object)return {};
            auto image=observe(source,dependencies);
            if(!image || image->format!=format || image->width<width || image->height<height)return {};
            texture.images[level]=std::move(image);
        }
        const auto key=texture.key();
        if(const auto found=images_.find(key);found!=images_.end())if(auto value=found->second.lock()) {
            admit(set,selection,std::move(dependencies),value);
            return value;
        }
        if(indexed)for(unsigned color=0;color<colors;++color)
            if(!texture.palette->valid[color])return {};
        auto value=std::make_shared<const Texture>(std::move(texture));
        images_[key]=value;
        admit(set,selection,std::move(dependencies),value);
        return value;
    }
};

} // namespace ps2::renderer::gpu::hw::native_image
