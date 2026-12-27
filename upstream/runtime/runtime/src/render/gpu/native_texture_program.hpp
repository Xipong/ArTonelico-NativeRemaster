#pragma once

#include "native_image_resources.hpp"
#include "native_pc_material.hpp"
#include <map>

namespace ps2::renderer::gpu::hw::texture_program {

// Only the key can survive between admissions because lookups may erase a
// stale entry. Within this bounded sweep, erasing a node preserves its successor.
template<class Map,class Retire>
void prune_expired(Map &entries,typename Map::key_type &cursor,Retire retire) {
    if(entries.empty())return;
    auto it=entries.upper_bound(cursor);
    for(auto left=std::min<std::size_t>(8,entries.size());left;--left) {
        if(it==entries.end())it=entries.begin();
        if(left==1)cursor=it->first;
        if(retire(it->second))it=entries.erase(it);
        else ++it;
    }
}

// These sets describe source indices, independently of the colors selected by
// a material. Recoloring a TIM does not change its crop or texel arrangement.
struct IndexSet {
    std::array<std::uint64_t,4> words{};
    static IndexSet covered(native_image::Palette::Coverage valid) noexcept {
        IndexSet result;
        for(auto &word:result.words) {
            word=(valid&native_image::Palette::Coverage{UINT64_MAX}).to_ullong();
            valid>>=64;
        }
        return result;
    }
    void add(unsigned index) noexcept {words[index/64]|=std::uint64_t(1)<<(index%64);}
    bool contains(unsigned index) const noexcept {return (words[index/64]>>(index%64))&1u;}
    bool includes(const IndexSet &other) const noexcept {
        for(unsigned i=0;i<words.size();++i)if(other.words[i]&~words[i])return false;
        return true;
    }
    bool full() const noexcept {
        return std::ranges::all_of(words,[](auto word){return word==UINT64_MAX;});
    }
    template<class Visitor> void each(Visitor visit) const {
        for(unsigned i=0;i<words.size();++i)
            for(auto bits=words[i];bits;bits&=bits-1)
                visit(i*64+std::countr_zero(bits));
    }
    auto operator<=>(const IndexSet &) const = default;
};

inline std::uint32_t expand16(std::uint32_t value,unsigned alpha0,unsigned alpha1,bool aem) noexcept {
    const auto alpha=(value&0x8000u) ? alpha1 : aem && !(value&0x7fffu) ? 0u : alpha0;
    return ((value&31u)<<3)|(((value>>5)&31u)<<11)|(((value>>10)&31u)<<19)|(alpha<<24);
}

struct Summary {
    pc_material::AlphaRange alpha;
    std::optional<std::uint32_t> uniform_rgb_texel;
    bool binary{};
};

struct PaletteColors {
    struct Coverage {
        std::uint8_t minimum,maximum;
        bool binary,uniform_rgb;
    };
    std::array<std::uint32_t,256> rgba{};
    IndexSet valid;
    Coverage coverage{};
    // Keep an interned value reusable without holding the separate logical
    // CLUT publication whose expiry permits sampled storage retirement.
    std::shared_ptr<const native_image::Palette> contents;

    static Coverage analyze(const IndexSet &indices,auto color_at) noexcept {
        unsigned low=255,high=0,all_bits=UINT32_MAX,any_bits=0;
        const auto include=[&](unsigned i) {
            const auto color=color_at(i),alpha=color>>24;
            low=std::min(low,alpha);
            high=std::max(high,alpha);
            all_bits&=color;
            any_bits|=color;
        };
        if(indices.full()) {
            for(unsigned i=0;i<256;++i)include(i);
        } else indices.each(include);
        const bool binary=((any_bits>>24)&127u)==0;
        const bool uniform_rgb=((any_bits^all_bits)&0xffffffu)==0;
        return {std::uint8_t(low),std::uint8_t(high),binary,uniform_rgb};
    }

    Summary classify(const IndexSet &used,unsigned first) const {
        if(!valid.includes(used))throw std::runtime_error("Incomplete native image palette");
        // A shared palette proves all crops using its entire set of valid colors.
        // Even when RGB is uniform the first texel's alpha belongs to the crop.
        const auto facts=used==valid ? coverage : analyze(used,[&](unsigned i){return rgba[i];});
        Summary result{{facts.minimum,facts.maximum,true},{},facts.binary};
        if(facts.uniform_rgb)result.uniform_rgb_texel=rgba[first];
        return result;
    }
};

// A publication retains resolved colors, not the logical CLUT publication.
// Retiring that CLUT must still allow its unused GPU storage to be recycled.
struct Mapping {
    std::shared_ptr<const PaletteColors> palette;
    unsigned alpha0{},alpha1{};
    bool aem{};
};

inline Mapping mapping(const native_image::Palette *palette,unsigned format,
                       unsigned texa,bool aem,std::shared_ptr<const native_image::Palette> contents={}) {
    Mapping result{{},texa&255u,(texa>>8)&255u,aem};
    if(!palette)return result;
    if(!native_image::palette_format(format))
        throw std::runtime_error("Invalid native palette mapping");
    auto colors=std::make_shared<PaletteColors>();
    colors->contents=std::move(contents);
    colors->valid=IndexSet::covered(palette->valid);
    const auto *entries=palette->entries.data();
    auto *rgba=colors->rgba.data();
    const bool narrow=format==2 || format==0x0a;
    colors->coverage=PaletteColors::analyze(colors->valid,[=,alpha0=result.alpha0,alpha1=result.alpha1](unsigned i) {
        const auto color=narrow ? expand16(entries[i],alpha0,alpha1,aem) : entries[i];
        rgba[i]=color;
        return color;
    });
    result.palette=std::move(colors);
    return result;
}

// Color conversion belongs to the immutable palette and its interpretation,
// not to each texture crop that uses it. Retention is independently bounded;
// live materials keep their exact colors after eviction or a decoder reset.
class PaletteCache {
    struct Entry {
        std::uint64_t revision{};
        unsigned interpretation{};
        std::shared_ptr<const PaletteColors> colors;
    };
    // Budget the largest entry, including retained interned colors. A miss
    // replaces only its slot. Existing draws still own the previous colors.
    static constexpr std::size_t capacity=std::bit_floor((256u<<10)/
        (sizeof(Entry)+sizeof(PaletteColors)+sizeof(native_image::Palette)));
    std::array<Entry,capacity> entries_{};
    std::uint64_t entries_resolved_{},builds_{},hits_{};
public:
    struct Work {std::uint64_t entries,programs,hits;std::size_t retained_bytes;};
    Work work() const noexcept {
        std::size_t bytes=0;
        for(const auto &entry:entries_)if(entry.colors)
            bytes+=sizeof(PaletteColors)+(entry.colors->contents ? sizeof(native_image::Palette) : 0);
        return {entries_resolved_,builds_,hits_,bytes};
    }
    void clear() {
        entries_={};
        entries_resolved_=builds_=hits_=0;
    }
    Mapping acquire(const std::shared_ptr<const native_image::Palette> &palette,
                    unsigned format,unsigned texa,bool aem,bool *reused=nullptr) {
        if(reused)*reused=false;
        if(!palette) {
            if(reused)*reused=true;
            return mapping(nullptr,format,texa,aem);
        }
        if(!native_image::palette_format(format))
            throw std::runtime_error("Invalid native palette mapping");
        // A palette revision is unique across registries and survives a
        // new publication of interned colors. Only CT16 reads TEXA and AEM.
        const bool narrow=format==2 || format==0x0a;
        const unsigned interpretation=narrow ? (1u<<17)|(unsigned(aem)<<16)|(texa&65535u) : 0u;
        const auto key=palette->revision^(std::uint64_t(interpretation)<<24);
        auto &entry=entries_[(key*0x9e3779b97f4a7c15ull)>>(64-std::countr_zero(capacity))];
        if(entry.revision==palette->revision && entry.interpretation==interpretation) {
            ++hits_;
            if(reused)*reused=true;
            return {entry.colors,texa&255u,(texa>>8)&255u,aem};
        }
        auto result=mapping(palette.get(),format,texa,aem,palette->contents.lock());
        entries_resolved_+=palette->valid.count();
        ++builds_;
        entry={palette->revision,interpretation,result.palette};
        return result;
    }
};

// The program retains only immutable pixel storage. It never keeps an Image
// publication alive or observes a source address, palette bank or GPU handle.
// Global facts are proved once per crop. Tile sets are created only when an
// atlas consumer asks for local coverage; most textures never need them.
class Pixels {
public:
    static constexpr unsigned tile=4;
private:
    native_image::Image source_;
    unsigned width_{},height_{},columns_{};
    IndexSet used_;
    unsigned alpha_classes_{},alpha_bits_{};
    pc_material::AlphaRange direct_alpha_{255,0,true};
    std::uint32_t first_{};
    bool uniform_rgb_{true};
    mutable std::vector<IndexSet> tiles_;
    mutable std::vector<std::uint8_t> tile_ready_;

    // Dispatch by storage once per crop. Row pitch still belongs to the source;
    // bytes outside the sampled rectangle must not influence material classification.
    template<unsigned Bytes>
    void scan_direct(unsigned *scanned_rows) noexcept {
        const auto bytes=source_.source_bytes();
        constexpr auto mask=Bytes==2 ? 0x7fffu : 0xffffffu;
        unsigned different=0,classes=0,low=255,high=0,alpha_bits=0;
        for(unsigned y=0;y<height_;++y) {
            const auto *row=bytes.data()+std::size_t(y)*source_.width*Bytes;
            for(unsigned x=0;x<width_;++x) {
                const auto value=native_image::read_texel<Bytes>(row+std::size_t(x)*Bytes);
                different|=(value^first_)&mask;
                if constexpr(Bytes==2)classes|=(value&0x8000u) ? 4u : value ? 2u : 1u;
                else if constexpr(Bytes==3)classes|=value ? 2u : 1u;
                else {
                    const auto alpha=value>>24;
                    low=std::min(low,alpha);high=std::max(high,alpha);alpha_bits|=alpha;
                }
            }
            // All classes and both endpoints are absorbing. Beyond this row,
            // no sample could change the result for any future TEXA/AEM.
            const bool saturated=Bytes==2 ? classes==7 : Bytes==3 ? classes==3 : low==0 && high==255;
            if(different && saturated) {
                if(scanned_rows)*scanned_rows=y+1;
                break;
            }
        }
        uniform_rgb_=!different;alpha_classes_=classes;alpha_bits_=alpha_bits;
        direct_alpha_={low,high,true};
    }

public:
    Pixels(const native_image::Image &source,unsigned width,unsigned height,unsigned *scanned_rows=nullptr)
        :source_{source.revision,source.width,source.height,source.format,source.pixels,{}},
         width_(width),height_(height),columns_((width+tile-1)/tile) {
        if(!width || !height || width>source.width || height>source.height || !source.complete())
            throw std::runtime_error("Incomplete native image program");
        first_=source.sample(0);
        if(scanned_rows)*scanned_rows=height;
        const auto bits=native_image::bits_per_sample(source.format);
        if(bits==8) {
            const auto *pixels=source.pixels->packed.data();
            for(unsigned y=0;y<height;++y) {
                const auto *row=pixels+std::size_t(y)*source.width;
                for(unsigned x=0;x<width;++x)used_.add(row[x]);
                // A saturated mask cannot gain another index. Avoid
                // scanning the rest of a large, already-proved atlas.
                if(used_.full()) {
                    if(scanned_rows)*scanned_rows=y+1;
                    break;
                }
            }
            return;
        }
        if(bits==4) {
            unsigned mask{};
            const auto *pixels=source.pixels->packed.data();
            for(unsigned y=0;y<height;++y) {
                const auto start=std::size_t(y)*source.width;
                const auto *row=pixels+start/2;
                unsigned x=0;
                if(start&1u) {mask|=1u<<(*row++>>4);++x;}
                for(;width-x>=2;x+=2) {
                    const auto pair=*row++;
                    mask|=(1u<<(pair&15u))|(1u<<(pair>>4));
                }
                if(x<width)mask|=1u<<(*row&15u);
                if(mask==0xffffu) {
                    if(scanned_rows)*scanned_rows=y+1;
                    break;
                }
            }
            used_.words[0]=mask;
            return;
        }
        if(bits==16)scan_direct<2>(scanned_rows);
        else if(bits==24)scan_direct<3>(scanned_rows);
        else scan_direct<4>(scanned_rows);
    }

    bool indexed() const noexcept {return native_image::bits_per_sample(source_.format)<=8;}
    unsigned width() const noexcept {return width_;}
    unsigned height() const noexcept {return height_;}
    unsigned columns() const noexcept {return columns_;}
    unsigned tile_count() const noexcept {return columns_*((height_+tile-1)/tile);}
    const IndexSet &used() const noexcept {return used_;}
    const auto &storage() const noexcept {return source_.pixels;}
    unsigned index(unsigned x,unsigned y) const noexcept {
        return source_.sample(std::size_t(y)*source_.width+x);
    }

    // Include future tile storage in admission, so demand-created metadata
    // cannot silently grow the warm cache beyond its declared host budget.
    std::size_t retention_charge() const noexcept {
        const auto &p=*source_.pixels;
        return sizeof(Pixels)+p.samples.capacity()*sizeof(std::uint32_t)+p.packed.capacity()+
            (indexed() ? std::size_t(tile_count())*(sizeof(IndexSet)+1) : 0);
    }

    const IndexSet &tile_indices(unsigned column,unsigned row) const {
        const auto slot=std::size_t(row)*columns_+column;
        if(tiles_.empty()) {
            // Both arrays form one admission. A failed readiness allocation
            // must leave the program empty so the same consumer can retry.
            std::vector<IndexSet> tiles(tile_count());
            std::vector<std::uint8_t> ready(tiles.size());
            tiles_.swap(tiles);
            tile_ready_.swap(ready);
        }
        if(!tile_ready_[slot]) {
            const auto end_x=std::min(width_,(column+1)*tile);
            const auto end_y=std::min(height_,(row+1)*tile);
            for(unsigned y=row*tile;y<end_y;++y)for(unsigned x=column*tile;x<end_x;++x)
                tiles_[slot].add(index(x,y));
            tile_ready_[slot]=1;
        }
        return tiles_[slot];
    }

    std::uint32_t color(std::uint32_t sample,const Mapping &map) const noexcept {
        switch(native_image::bits_per_sample(source_.format)) {
        case 4: case 8: return map.palette->rgba[sample];
        case 16: return expand16(sample,map.alpha0,map.alpha1,map.aem);
        case 24: return sample|((map.aem && !sample ? 0u : map.alpha0)<<24);
        default: return sample;
        }
    }

    Summary classify(const Mapping &map) const {
        if(indexed()) {
            if(!map.palette)
                throw std::runtime_error("Incomplete native image palette");
            return map.palette->classify(used_,first_);
        }
        Summary result;
        result.alpha=direct_alpha_;
        auto bits=alpha_bits_;
        if(alpha_classes_) {
            result.alpha={255,0,true};bits=0;
            const unsigned values[]{map.aem ? 0u : map.alpha0,map.alpha0,map.alpha1};
            for(unsigned i=0;i<3;++i)if(alpha_classes_&(1u<<i)) {
                result.alpha.minimum=std::min(result.alpha.minimum,values[i]);
                result.alpha.maximum=std::max(result.alpha.maximum,values[i]);
                bits|=values[i];
            }
        }
        result.binary=(bits&127u)==0;
        if(uniform_rgb_)result.uniform_rgb_texel=color(first_,map);
        return result;
    }

    std::span<const std::uint32_t> borrow(unsigned physical_width,unsigned physical_height) const noexcept {
        if(!source_.word_backed() || width_!=source_.width || physical_width!=width_ || physical_height!=height_)
            return {};
        return std::span(source_.pixels->samples).first(std::size_t(width_)*height_);
    }

    // Write directly to the final physical mip. No temporary decoded crop,
    // row repack or second pass for extending an irregular mip is required.
    std::vector<std::uint32_t> expand(const Mapping &map,unsigned physical_width,unsigned physical_height) const {
        if(physical_width<width_ || physical_height<height_)
            throw std::runtime_error("Native image program exceeds its sampled mip");
        std::vector<std::uint32_t> result(std::size_t(physical_width)*physical_height);
        const auto bits=native_image::bits_per_sample(source_.format);
        for(unsigned y=0;y<height_;++y) {
            auto *out=result.data()+std::size_t(y)*physical_width;
            const auto row=std::size_t(y)*source_.width;
            if(bits==8) {
                const auto *indices=source_.pixels->packed.data()+row;
                std::transform(indices,indices+width_,out,[&](auto i){return map.palette->rgba[i];});
            } else if(bits==4) {
                const auto *indices=source_.pixels->packed.data()+row/2;
                unsigned x=0;
                if(row&1u)out[x++]=map.palette->rgba[*indices++>>4];
                for(;width_-x>=2;x+=2) {
                    const auto pair=*indices++;
                    out[x]=map.palette->rgba[pair&15u];out[x+1]=map.palette->rgba[pair>>4];
                }
                if(x<width_)out[x]=map.palette->rgba[*indices&15u];
            } else if(source_.word_backed()) {
                std::copy_n(source_.pixels->samples.data()+row,width_,out);
            } else if(bits==16) {
                const auto *pixels=source_.pixels->packed.data()+2*row;
                for(unsigned x=0;x<width_;++x)
                    out[x]=expand16(native_image::read_texel<2>(pixels+2*std::size_t(x)),map.alpha0,map.alpha1,map.aem);
            } else if(bits==24) {
                const auto *pixels=source_.pixels->packed.data()+3*row;
                for(unsigned x=0;x<width_;++x) {
                    const auto sample=native_image::read_texel<3>(pixels+3*std::size_t(x));
                    out[x]=sample|((map.aem && !sample ? 0u : map.alpha0)<<24);
                }
            } else {
                // A native 32-bit image on a big-endian host supplies
                // packed little-endian bytes rather than borrowable words.
                const auto *pixels=source_.pixels->packed.data()+4*row;
                for(unsigned x=0;x<width_;++x)
                    out[x]=native_image::read_texel<4>(pixels+4*std::size_t(x));
            }
            std::fill(out+width_,out+physical_width,out[width_-1]);
        }
        const auto *edge=result.data()+std::size_t(height_-1)*physical_width;
        for(unsigned y=height_;y<physical_height;++y)
            std::copy_n(edge,physical_width,result.data()+std::size_t(y)*physical_width);
        return result;
    }
};

// Separate retention of source facts from sampled allocations. A palette-only
// revision keeps the same program; a new crop or new immutable storage cannot
// inherit its coverage. Weak entries preserve identity while a live draw holds
// a program larger than the warm cache's budget.
class Cache {
    struct Key {
        std::weak_ptr<const native_image::ImagePixels> pixels;
        std::array<unsigned,5> layout;
        bool operator<(const Key &other) const noexcept {
            if(pixels.owner_before(other.pixels))return true;
            if(other.pixels.owner_before(pixels))return false;
            return layout<other.layout;
        }
    };
    struct Entry {
        std::weak_ptr<const Pixels> live;
        std::shared_ptr<const Pixels> retained;
        std::size_t charge{};
        Entry *previous{},*next{};
    };
    std::map<Key,Entry> entries_;
    Key cursor_{};
    Entry *oldest_{},*newest_{};
    std::size_t retained_bytes_{};
    static constexpr std::size_t budget=32u<<20;
    std::uint64_t scanned_texels_{},builds_{},hits_{};

    void unlink(Entry &entry) noexcept {
        if(entry.previous)entry.previous->next=entry.next;else oldest_=entry.next;
        if(entry.next)entry.next->previous=entry.previous;else newest_=entry.previous;
        entry.previous=entry.next=nullptr;
    }
    void append(Entry &entry) noexcept {
        entry.previous=newest_;
        if(newest_)newest_->next=&entry;else oldest_=&entry;
        newest_=&entry;
    }
    void touch(Entry &entry,const std::shared_ptr<const Pixels> &program) {
        if(entry.retained) {
            if(newest_!=&entry) {unlink(entry);append(entry);}
            return;
        }
        if(entry.charge>budget)return;
        while(oldest_ && retained_bytes_+entry.charge>budget) {
            auto &old=*oldest_;
            unlink(old);retained_bytes_-=old.charge;old.retained.reset();
        }
        entry.retained=program;retained_bytes_+=entry.charge;append(entry);
    }
public:
    struct Work {std::uint64_t scanned_texels,programs,hits;std::size_t retained_bytes;};
    Work work() const noexcept {return {scanned_texels_,builds_,hits_,retained_bytes_};}
    Cache()=default;
    Cache(const Cache &)=delete;
    Cache &operator=(const Cache &)=delete;
    void clear() {
        entries_.clear();cursor_={};oldest_=newest_=nullptr;retained_bytes_=0;
        scanned_texels_=builds_=hits_=0;
    }
    std::shared_ptr<const Pixels> acquire(const native_image::Image &image,unsigned width,unsigned height,bool *reused=nullptr) {
        if(reused)*reused=false;
        const Key key{image.pixels,{image.width,image.height,image.format,width,height}};
        if(const auto prior=entries_.find(key);prior!=entries_.end()) {
            if(auto program=prior->second.live.lock()) {
                ++hits_;if(reused)*reused=true;touch(prior->second,program);return program;
            }
            entries_.erase(prior);
        }
        prune_expired(entries_,cursor_,[](const Entry &entry){return entry.live.expired();});
        unsigned scanned_rows{};
        auto program=std::make_shared<Pixels>(image,width,height,&scanned_rows);
        scanned_texels_+=std::uint64_t(width)*scanned_rows;++builds_;
        auto &entry=entries_.try_emplace(key).first->second;
        entry.live=program;entry.charge=program->retention_charge();
        touch(entry,program);
        return program;
    }
};

} // namespace ps2::renderer::gpu::hw::texture_program
