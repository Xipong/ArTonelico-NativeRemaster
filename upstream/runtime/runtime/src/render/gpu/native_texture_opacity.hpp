#pragma once

#include "native_texture_program.hpp"
#include "qmap_alpha_support.hpp"

namespace ps2::renderer::gpu::hw {

// Color animation frequently leaves the exact same zero-alpha indices. Keep
// one bilinear support plane for that source arrangement and occupancy set;
// there is no RGBA expansion or rescan merely because RGB or TA1 changed.
class TextureSupportCache {
    struct Key {
        std::weak_ptr<const texture_program::Pixels> pixels;
        texture_program::IndexSet occupied;
        bool operator<(const Key &other) const noexcept {
            if(pixels.owner_before(other.pixels))return true;
            if(other.pixels.owner_before(pixels))return false;
            return occupied<other.occupied;
        }
    };
    std::map<Key,std::weak_ptr<const qmap_alpha_support::Image>> entries_;
    Key cursor_{};
    std::uint64_t scanned_texels_{},builds_{},hits_{};
public:
    struct Work {std::uint64_t scanned_texels,planes,hits;};
    Work work() const noexcept {return {scanned_texels_,builds_,hits_};}
    std::shared_ptr<const qmap_alpha_support::Image> acquire(
            const std::shared_ptr<const texture_program::Pixels> &pixels,
            const texture_program::Mapping &mapping) {
        texture_program::IndexSet occupied;
        pixels->used().each([&](unsigned i){if(mapping.palette->rgba[i]>>24)occupied.add(i);});
        const Key key{pixels,occupied};
        if(const auto prior=entries_.find(key);prior!=entries_.end())
            if(auto plane=prior->second.lock()) {++hits_;return plane;}
        texture_program::prune_expired(entries_,cursor_,[](const auto &plane){return plane.expired();});
        auto plane=std::make_shared<qmap_alpha_support::Image>();
        if(!plane->allocate(pixels->width(),pixels->height()))return {};
        for(unsigned y=0;y<pixels->height();++y)for(unsigned x=0;x<pixels->width();++x)
            if(occupied.contains(pixels->index(x,y)))plane->set_nonzero(std::size_t(y)*pixels->width()+x);
        scanned_texels_+=std::uint64_t(pixels->width())*pixels->height();++builds_;
        entries_.insert_or_assign(key,plane);
        return plane;
    }
};

// Tile alpha bounds and bilinear support have their own demand boundary.
// A material can consume the whole-image proof without building either one.
class AtlasOpacity {
    static constexpr unsigned tile=texture_program::Pixels::tile;
    unsigned width_{},height_{},columns_{};
    std::uint32_t whole_bounds_{}; // same packed min/max/proved bit as tile limits
    // Bit 16 marks a proved tile; all 65536 packed min/max values remain legal.
    mutable std::vector<std::uint32_t> limits_;
    std::shared_ptr<const texture_program::Pixels> program_;
    texture_program::Mapping mapping_;
    std::shared_ptr<TextureSupportCache> cache_;
    mutable std::shared_ptr<const qmap_alpha_support::Image> support_;
    mutable bool attempted_support_{};
    struct Margin { unsigned left,top,right,bottom; bool from_right; unsigned columns; };
    mutable std::optional<Margin> margin_;

    std::uint32_t tile_bounds(unsigned column,unsigned row) const {
        if(limits_.empty())limits_.resize(std::size_t(columns_)*((height_+tile-1)/tile));
        auto &bounds=limits_[std::size_t(row)*columns_+column];
        if(!(bounds&65536u)) {
            unsigned low=255,high=0;
            program_->tile_indices(column,row).each([&](unsigned i) {
                const auto alpha=mapping_.palette->rgba[i]>>24;
                low=std::min(low,alpha);high=std::max(high,alpha);
            });
            bounds=low|(high<<8)|65536u;
        }
        return bounds;
    }
public:
    std::size_t retention_charge() const noexcept {
        if(!program_)return 0;
        return std::size_t(program_->tile_count())*sizeof(std::uint32_t)+
            qmap_alpha_support::Image::retention_limit(width_,height_);
    }
    void bind(const std::shared_ptr<const texture_program::Pixels> &program,
              texture_program::Mapping mapping,pc_material::AlphaRange alpha,
              const std::shared_ptr<TextureSupportCache> &cache) {
        *this={};
        // Uniform alpha is already exact at the material boundary, as in the
        // original analyzer. No spatial metadata can improve that proof.
        if(alpha.minimum==alpha.maximum)return;
        program_=program;mapping_=std::move(mapping);cache_=cache;
        if(alpha.known && alpha.minimum<=255 && alpha.maximum<=255)
            whole_bounds_=alpha.minimum|(alpha.maximum<<8)|65536u;
        width_=program->width();height_=program->height();columns_=program->columns();
    }

    // Explicit decoded inputs are used by standalone geometry probes and
    // consumers which already own RGBA. Production indexed inputs use bind().
    pc_material::AlphaRange analyze(std::span<const std::uint32_t> words,unsigned width,unsigned height,
                                   bool *binary=nullptr) {
        *this={};
        const auto image=words.first(std::size_t(width)*height);
        if(!image.empty()) {
            const auto alpha=image.front()>>24;
            if(std::ranges::all_of(image,[alpha](auto rgba){return (rgba>>24)==alpha;})) {
                if(binary)*binary=(alpha&127u)==0;
                return pc_material::AlphaRange::constant(alpha);
            }
        }
        width_=width;height_=height;columns_=(width+tile-1)/tile;
        limits_.assign(std::size_t(columns_)*((height+tile-1)/tile),65536u|255u);
        auto support=std::make_shared<qmap_alpha_support::Image>();
        const auto track_support=support->allocate(width,height);
        unsigned alpha_bits=0;
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            auto &limits=limits_[std::size_t(y/tile)*columns_+x/tile];
            const auto pixel=std::size_t(y)*width+x;
            const unsigned alpha=words[pixel]>>24;
            alpha_bits|=alpha;
            if(track_support && alpha)support->set_nonzero(pixel);
            const auto low=std::min(unsigned(limits&255u),alpha);
            const auto high=std::max(unsigned((limits>>8)&255u),alpha);
            limits=low|(high<<8)|65536u;
        }
        if(track_support)support_=std::move(support);
        attempted_support_=true;
        if(binary)*binary=!image.empty() && (alpha_bits&127u)==0;
        return range(0,0,width-1,height-1);
    }

    // Exclude only wholly transparent columns of the selected atlas cell.
    // Cache on the decoded palette lease, not on the moving camera pose.
    unsigned transparent_margin(unsigned left,unsigned top,unsigned right,unsigned bottom,bool from_right) const {
        if(!program_ || left>=right || top>=bottom || right>width_ || bottom>height_)return 0;
        if(margin_ && margin_->left==left && margin_->top==top && margin_->right==right &&
           margin_->bottom==bottom && margin_->from_right==from_right)return margin_->columns;
        margin_=Margin{left,top,right,bottom,from_right,0};
        for(unsigned n=0;n<right-left;++n) {
            const auto x=from_right ? right-1-n : left+n;
            for(unsigned y=top;y<bottom;++y)
                if(mapping_.palette->rgba[program_->index(x,y)]>>24)return margin_->columns=n;
        }
        return 0;
    }

    pc_material::AlphaRange range(unsigned left,unsigned top,unsigned right,unsigned bottom) const {
        if((!program_ && limits_.empty()) || left>right || top>bottom || right>=width_ || bottom>=height_)
            return {};
        // The range is conservative over all intersected tiles. When
        // those are every tile, the admitted whole-image proof is exact
        // for the same texel set; there is no need to classify the tiles.
        if (whole_bounds_ && left<tile && top<tile &&
            right/tile==(width_-1)/tile && bottom/tile==(height_-1)/tile)
            return {whole_bounds_&255u,(whole_bounds_>>8)&255u,true};
        pc_material::AlphaRange result{255,0,true};
        for(unsigned row=top/tile;row<=bottom/tile;++row)
            for(unsigned column=left/tile;column<=right/tile;++column) {
                const auto bounds=tile_bounds(column,row);
                result.minimum=std::min(result.minimum,unsigned(bounds&255u));
                result.maximum=std::max(result.maximum,unsigned((bounds>>8)&255u));
            }
        return result;
    }

    std::optional<qmap_alpha_support::AtlasFootprint> support(const qmap_alpha_support::Chart &chart) const {
        if(!attempted_support_ && program_) {
            support_=cache_->acquire(program_,mapping_);
            attempted_support_=true;
        }
        return support_ ? support_->support(chart) : std::nullopt;
    }
};

} // namespace ps2::renderer::gpu::hw
