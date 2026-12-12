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
    static IndexSet bank(std::bitset<512> valid,unsigned first) noexcept {
        // A bank can start at any CLUT entry. Shifting zero-fills the tail.
        valid>>=first;
        IndexSet result;
        for(auto &word:result.words) {
            word=(valid&std::bitset<512>{UINT64_MAX}).to_ullong();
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
    unsigned available{};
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

inline Mapping mapping(const native_image::Palette *palette,unsigned format,unsigned first,
                       unsigned texa,bool aem,std::shared_ptr<const native_image::Palette> contents={}) {
    Mapping result{{},texa&255u,(texa>>8)&255u,aem};
    if(!palette)return result;
    if(!native_image::palette_format(format) || first>=512)
        throw std::runtime_error("Invalid native palette mapping");
    auto colors=std::make_shared<PaletteColors>();
    colors->contents=std::move(contents);
    colors->available=std::min(256u,512u-first);
    colors->valid=IndexSet::bank(palette->valid,first);
    const auto *entries=palette->entries.data()+first;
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
    struct Key {
        std::weak_ptr<const native_image::Palette> contents;
        const native_image::Palette *address{};
        unsigned first{},alpha{};
        bool narrow{};
        bool same(const std::shared_ptr<const native_image::Palette> &owner,unsigned bank,
                  unsigned interpretation,bool short_colors) const noexcept {
            return address==owner.get() && first==bank && alpha==interpretation && narrow==short_colors &&
                !contents.owner_before(owner) && !owner.owner_before(contents);
        }
        static std::size_t hash(const void *owner,unsigned bank,unsigned interpretation,bool short_colors) noexcept {
            auto value=std::uintptr_t(owner)>>4;
            value^=std::size_t(bank)*0x9e3779b9u;
            value^=std::size_t(interpretation)*0x85ebca6bu;
            value^=std::size_t(short_colors)*0xc2b2ae35u;
            value^=value>>16;value*=0x7feb352du;value^=value>>15;
            return value;
        }
    };
    struct Entry {Key key;std::shared_ptr<const PaletteColors> colors;std::size_t charge{};};
    struct Set {std::array<Entry,2> ways;unsigned victim{};};
    // Include both cached data and its fixed index. Charging a shared interned
    // palette once per color program conservatively bounds multi-bank users.
    static constexpr std::size_t budget=256u<<10;
    static constexpr auto set_count=std::bit_floor(budget/(sizeof(Set)+
        2*(sizeof(PaletteColors)+sizeof(native_image::Palette))));
    std::array<Set,set_count> sets_{};
    Entry *last_{};
    std::size_t retained_bytes_{};
    std::uint64_t entries_resolved_{},builds_{},hits_{};
public:
    struct Work {std::uint64_t entries,programs,hits;std::size_t retained_bytes;};
    Work work() const noexcept {return {entries_resolved_,builds_,hits_,retained_bytes_};}
    PaletteCache()=default;
    PaletteCache(const PaletteCache &)=delete;
    PaletteCache &operator=(const PaletteCache &)=delete;
    void clear() {
        for(auto &set:sets_)set={};
        last_=nullptr;retained_bytes_=0;entries_resolved_=builds_=hits_=0;
    }
    Mapping acquire(const std::shared_ptr<const native_image::Palette> &palette,
                    unsigned format,unsigned first,unsigned texa,bool aem,bool *reused=nullptr) {
        if(reused)*reused=false;
        if(!palette) {
            if(reused)*reused=true;
            return mapping(nullptr,format,first,texa,aem);
        }
        if(!native_image::palette_format(format) || first>=512)
            throw std::runtime_error("Invalid native palette mapping");
        auto contents=palette->contents.lock();
        const auto &owner=contents ? contents : palette;
        const bool narrow=format==2 || format==0x0a;
        const auto alpha=narrow ? (texa&65535u)|(unsigned(aem)<<16) : 0u;
        if(last_ && last_->key.same(owner,first,alpha,narrow)) {
            ++hits_;
            if(reused)*reused=true;
            return {last_->colors,texa&255u,(texa>>8)&255u,aem};
        }
        auto &set=sets_[Key::hash(owner.get(),first,alpha,narrow)&(set_count-1)];
        for(unsigned i=0;i<set.ways.size();++i) {
            auto &entry=set.ways[i];
            if(entry.colors && entry.key.same(owner,first,alpha,narrow)) {
                ++hits_;set.victim=i^1u;last_=&entry;
                if(reused)*reused=true;
                return {entry.colors,texa&255u,(texa>>8)&255u,aem};
            }
        }
        // Construct before replacing a resident. Allocation failure preserves
        // the prior exact colors and leaves this admission retryable.
        Key key{owner,owner.get(),first,alpha,narrow};
        auto result=mapping(palette.get(),format,first,texa,aem,std::move(contents));
        entries_resolved_+=result.palette->available;++builds_;
        for(unsigned i=0;i<set.ways.size();++i)
            if(!set.ways[i].colors || set.ways[i].key.contents.expired()) {set.victim=i;break;}
        auto &entry=set.ways[set.victim];set.victim^=1u;
        retained_bytes_-=entry.charge;
        entry={std::move(key),result.palette,
            sizeof(PaletteColors)+(result.palette->contents ? sizeof(native_image::Palette) : 0)};
        retained_bytes_+=entry.charge;last_=&entry;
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

    unsigned rgb(std::uint32_t sample) const noexcept {
        return sample&(native_image::bits_per_sample(source_.format)==16 ? 0x7fffu : 0xffffffu);
    }

public:
    Pixels(const native_image::Image &source,unsigned width,unsigned height)
        :source_{source.id,source.revision,source.width,source.height,source.format,source.pixels,{}},
         width_(width),height_(height),columns_((width+tile-1)/tile) {
        if(!width || !height || width>source.width || height>source.height || !source.complete())
            throw std::runtime_error("Incomplete native image program");
        first_=source.sample(0);
        const auto bits=native_image::bits_per_sample(source.format);
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const auto value=source.sample(std::size_t(y)*source.width+x);
            if(indexed()) {used_.add(value);continue;}
            uniform_rgb_&=rgb(value)==rgb(first_);
            if(bits==16)alpha_classes_|=1u<<((value&0x8000u) ? 2 : (value&0x7fffu) ? 1 : 0);
            else if(bits==24)alpha_classes_|=1u<<(value ? 1 : 0);
            else {
                const auto alpha=value>>24;
                direct_alpha_.minimum=std::min(direct_alpha_.minimum,alpha);
                direct_alpha_.maximum=std::max(direct_alpha_.maximum,alpha);
                alpha_bits_|=alpha;
            }
        }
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
            const auto count=native_image::bits_per_sample(source_.format)==4 ? 16u : 256u;
            if(!map.palette || map.palette->available<count)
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
            } else {
                for(unsigned x=0;x<width_;++x)out[x]=color(source_.sample(row+x),map);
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
        auto program=std::make_shared<Pixels>(image,width,height);
        scanned_texels_+=std::uint64_t(width)*height;++builds_;
        auto &entry=entries_.try_emplace(key).first->second;
        entry.live=program;entry.charge=program->retention_charge();
        touch(entry,program);
        return program;
    }
};

} // namespace ps2::renderer::gpu::hw::texture_program
