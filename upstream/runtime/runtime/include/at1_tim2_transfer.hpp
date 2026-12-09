#pragma once

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <array>
#include <bitset>
#include <atomic>
#include <cstring>
#include <iterator>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace ps2::at1_tim2_transfer {

inline constexpr std::uint64_t kNativeSourceBit=std::uint64_t{1}<<63;
inline constexpr unsigned battle_atlas_descriptor=0xadeae0+785*320;

// The authenticated descriptor is the source object's handle, independent of
// render-side texture placement. A descriptor can be reused by the game:
// this identifies the owner, never certifies unchanged bytes or their lifetime.
// The render owner must retain the queued payload and publish a new immutable
// image revision whenever its contents change.
struct SourceIdentity {
    std::uint64_t object{};
    std::uint32_t part{}, bank{}; // image=0, palette=1; selected palette bank
    bool operator==(const SourceIdentity &) const = default;
    bool native() const { return (object&kNativeSourceBit)!=0; }
    bool valid() const {
        if (!object) return !part && !bank;
        const bool owner=native() ? (object&~kNativeSourceBit)!=0 :
            !(object&15u) && object<=kRamSize-320u;
        return owner && part<=1u && bank<=0xffffu && (part || !bank);
    }
    explicit operator bool() const { return object != 0; }
};

inline unsigned transfer_bits(unsigned format) {
    switch (format) {
    case 0x00: return 32; // CT32
    case 0x01: return 24; // CT24
    case 0x02: case 0x0a: return 16; // CT16 / CT16S
    case 0x13: case 0x1b: return 8; // T8 / T8H
    case 0x14: case 0x24: case 0x2c: return 4; // T4 / T4HL / T4HH
    default: return 0;
    }
}

// A source upload is an image value, not a graphics command. The receiver
// copies pixels before returning; a guest pointer cannot retain a revision.
struct Upload {
    SourceIdentity source{};
    std::uint32_t width{},height{},format{};
    std::span<const std::uint8_t> pixels;
    bool valid(std::size_t extent) const {
        const auto bits=transfer_bits(format);
        const auto bytes=(std::uint64_t(width)*height*bits+7u)/8u;
        return source && source.valid() && width && height && width<=4095 && height<=4095 &&
            bits &&
            bytes==extent && (!source.part || format==0 || format==1 || format==2 || format==0x0a);
    }
    bool valid() const {return valid(pixels.size());}
};
using Submit=bool (*)(Cpu &,unsigned,const Upload &);
inline std::atomic<Submit> submit{};
using SubmitSnapshot=bool (*)(Cpu &,unsigned,const Upload &,OwnedRamSnapshot &&);
inline std::atomic<SubmitSnapshot> submit_snapshot{};

inline std::atomic<std::uint64_t> publication_epoch{1};
// Descriptor retirements leave the renderer epoch intact. The EE owner
// uses this revision to revoke retained asset schedules before their next draw.
inline std::uint64_t descriptor_revision=1;
// Authored room materials subscribe to the actual texture lifetime event.
// The revision still serves the separately scoped local-list transport.
using DescriptorChanged=void (*)(std::uint64_t);
inline std::atomic<DescriptorChanged> descriptor_changed{};
inline void changed_descriptor(std::uint64_t object) {
    if(const auto notify=descriptor_changed.load(std::memory_order_acquire))notify(object);
}
// GPU initialization can revoke all resources on another thread. Only the
// epoch crosses that boundary; the producer remains the sole cache writer.
inline void reset_publications() noexcept {
    auto epoch=publication_epoch.load(std::memory_order_relaxed);
    while(epoch && !publication_epoch.compare_exchange_weak(epoch,epoch+1,
        std::memory_order_release,std::memory_order_relaxed)) {}
}
// The stock stats formatter allows the final slash column to overlap the
// first column of the maximum. Its one-pass native blend can combine them
// only where both contributing samples share the neutral outline.
inline constexpr unsigned battle_stats_slash_u=210, battle_stats_slash_v=71;
inline constexpr std::array<unsigned,2> battle_stats_digit_uv(unsigned index) {
    return {183+9*(index%7),58+13*(index/7)};
}
struct BattleAtlasProof {
    struct Palette {
        std::bitset<256> covered, non_outline;
        bool compatible{};
    };
    std::array<std::array<std::uint8_t,11>,13> columns{};
    bool image_ready{};
    std::unordered_map<unsigned,Palette> palettes;

    bool accepts(const Palette &palette) const {
        if (!image_ready) return false;
        for (const auto &row:columns) {
            const unsigned slash=row[0];
            if (!palette.covered.test(slash)) continue;
            for (unsigned index:std::span(row).subspan(1))
                if (palette.covered.test(index) &&
                    (palette.non_outline.test(slash) || palette.non_outline.test(index))) return false;
        }
        return true;
    }
    void publish(const Upload &value,std::uint32_t guest_address=0) {
        const auto read=[&](unsigned at,unsigned bytes) -> const std::uint8_t * {
            return guest_address ? ram_access_range(guest_address+at,bytes) : value.pixels.data()+at;
        };
        if (!value.source.part) {
            image_ready=value.width==256 && value.height==128 &&
                (value.format==0x13 || value.format==0x1b);
            if (image_ready)
                for (unsigned y=0;y<columns.size();++y) {
                    auto &row=columns[y];
                    row[0]=*read((battle_stats_slash_v+y)*256+battle_stats_slash_u+8,1);
                    for (unsigned digit=0;digit<10;++digit) {
                        const auto [u,v]=battle_stats_digit_uv(digit);
                        row[digit+1]=*read((v+y)*256+u,1);
                    }
                }
            for (auto &[bank,palette]:palettes) palette.compatible=accepts(palette);
            return;
        }
        palettes.erase(value.source.bank);
        if (value.width!=16 || value.height!=16 || value.format!=0) return;
        Palette palette;
        for (unsigned index=0;index<256;++index) {
            // Texture manager uploads a 16x16 physical CSM1 CLUT bank.
            const auto phys=(index&~0x18u)|((index&8u)<<1u)|((index&16u)>>1u);
            const auto sample=read(4*phys,4);
            if (sample[3]>128) return;
            palette.covered.set(index,sample[3]!=0);
            palette.non_outline.set(index,sample[0]!=50 || sample[1]!=50 || sample[2]!=50);
        }
        palette.compatible=accepts(palette);
        palettes.emplace(value.source.bank,palette);
    }
};
// Successful publications identify exact immutable source payloads. RAM
// replacement discards producer receipts, while already ordered draws keep
// their render-owner leases.
struct Publications {
    struct Object {
        bool image{};
        std::unordered_set<unsigned> palettes;
        bool invalidate(unsigned part) {
            const bool changed=(part!=1 && image) || (part!=0 && !palettes.empty());
            if (part!=1) image=false;
            if (part!=0) palettes.clear();
            return changed;
        }
    };
    std::unordered_map<std::uint64_t,Object> objects;
    BattleAtlasProof battle_atlas;
    bool contains(SourceIdentity source) const {
        const auto found=objects.find(source.object);
        return found!=objects.end() && (source.part==0 ? !source.bank && found->second.image :
            source.part==1 && found->second.palettes.contains(source.bank));
    }
    void remember(const Upload &value,std::uint32_t guest_address=0) {
        auto &entry=objects[value.source.object];
        if(value.source.part)entry.palettes.insert(value.source.bank);
        else entry.image=true;
        if(value.source.object==battle_atlas_descriptor)battle_atlas.publish(value,guest_address);
    }
};
inline auto &publications() {
    static Publications values;
    static const void *ram{};
    static std::uint64_t generation{},renderer_epoch{};
    const auto epoch=publication_epoch.load(std::memory_order_acquire);
    const auto identity=ram_identity();
    if(ram!=identity || generation!=source_memory_revision::ram_generation || renderer_epoch!=epoch) {
        values={};ram=identity;generation=source_memory_revision::ram_generation;
        renderer_epoch=epoch;
    }
    return values;
}
inline bool published(SourceIdentity source) {
    if (!source_memory_revision::ram_generation || !publication_epoch.load(std::memory_order_acquire)) return false;
    return publications().contains(source);
}
inline bool battle_atlas_ready(SourceIdentity image,SourceIdentity palette) {
    if (image!=SourceIdentity{battle_atlas_descriptor,0,0} ||
        palette.object!=image.object || palette.part!=1 || !source_memory_revision::ram_generation ||
        !publication_epoch.load(std::memory_order_acquire)) return false;
    const auto &palettes=publications().battle_atlas.palettes;
    const auto proof=palettes.find(palette.bank);
    return proof!=palettes.end() && proof->second.compatible;
}
template<class Sink>
inline bool accept(Cpu &c,unsigned display,const Upload &value,std::size_t bytes,Sink consume,std::uint32_t guest_address=0) {
    const auto epoch=publication_epoch.load(std::memory_order_acquire);
    if(!value.valid(bytes) || !consume(c,display,value))return false;
    auto &values=publications();
    if(source_memory_revision::ram_generation && epoch && epoch==publication_epoch.load(std::memory_order_acquire))
        values.remember(value,guest_address);
    return true;
}
template<class Sink>
inline bool publish_with(Cpu &c,unsigned display,const Upload &value,Sink consume) {
    return accept(c,display,value,value.pixels.size(),consume);
}
inline bool publish(Cpu &c,unsigned display,const Upload &value) {
    const auto consume=submit.load(std::memory_order_acquire);
    return consume && publish_with(c,display,value,consume);
}

// Guest descriptors name an exact RAM region. Keep render-only pixels as
// an immutable snapshot when their last writer is a pending device capture.
struct RamUpload {
    Upload value;
    std::uint32_t address{};
    std::size_t bytes{};
    Upload observe() const {
        auto result=value;
        if(address)result.pixels={ram_access_range(address,bytes),bytes};
        return result;
    }
    bool publish(Cpu &cpu,unsigned display) const {
        const auto sink=submit.load(std::memory_order_acquire);
        if(!sink)return false;
        // The EE battle-stat proof reads its selected bytes from the same
        // guest revision after the receiver accepts the complete image.
        if(address) {
            if(const auto consume=submit_snapshot.load(std::memory_order_acquire)) {
                if(auto snapshot=snapshot_deferred_ram_region(address,bytes))
                    return accept(cpu,display,value,bytes,[&](auto &c,auto d,const auto &layout) {
                        return consume(c,d,layout,std::move(*snapshot));
                    },address);
            }
        }
        return publish_with(cpu,display,observe(),sink);
    }
};
inline void invalidate(std::uint64_t object,unsigned part=2) {
    auto &values=publications();
    bool descriptors_retired=false;
    const auto revoke=[&](auto it) {
        auto &entry=it->second;
        if (entry.invalidate(part) && !(it->first&kNativeSourceBit)) descriptors_retired=true;
        if (!entry.image && entry.palettes.empty()) return values.objects.erase(it);
        return std::next(it);
    };
    if (object) {
        const auto it=values.objects.find(object);
        if (it!=values.objects.end()) revoke(it);
    } else {
        for (auto it=values.objects.begin();it!=values.objects.end();) it=revoke(it);
    }
    if(descriptors_retired) {
        ++descriptor_revision;
        changed_descriptor(object);
    }
    if (!object || object==battle_atlas_descriptor) {
        if (part!=1) {
            values.battle_atlas.image_ready=false;
            for (auto &[bank,palette]:values.battle_atlas.palettes) palette.compatible=false;
        }
        if (part!=0) values.battle_atlas.palettes.clear();
    }
}
// The texture-manager table owns descriptor sources only. A table reset must
// not revoke independently owned HiP images which the renderer keeps alive.
// RAM/device replacement still revokes all families through their epochs.
inline void invalidate_descriptors() {
    auto &values=publications();
    if(std::erase_if(values.objects,[](const auto &entry) {return !(entry.first&kNativeSourceBit);})) {
        ++descriptor_revision;
        changed_descriptor(0);
    }
    values.battle_atlas={};
}
// Retire every image/palette bank for an authored descriptor. Zero is the
// texture-manager table reset. Already recorded consumers retain their leases.
using Retire=void (*)(Cpu &,std::uint64_t);
inline std::atomic<Retire> retire{};

} // namespace ps2::at1_tim2_transfer
