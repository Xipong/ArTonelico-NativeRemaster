#pragma once

#include "at1_image_source.hpp"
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

inline constexpr unsigned battle_atlas_descriptor=0xadeae0+785*320;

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
    scene_source::ImageSource source{};
    std::uint32_t width{},height{},format{};
    std::span<const std::uint8_t> pixels;
    bool valid(std::size_t extent) const {
        const auto bits=transfer_bits(format);
        const auto bytes=(std::uint64_t(width)*height*bits+7u)/8u;
        return source && valid_image_source(source) && width && height && width<=4095 && height<=4095 &&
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
enum class BattleAtlasOverlap { none, require_outline };
struct BattleAtlasProof {
    struct Payload {
        struct Slice { unsigned offset; OwnedRamSnapshot value; };
        std::vector<std::uint8_t> bytes;
        std::vector<Slice> pending;

        std::span<const std::uint8_t> resolve() {
            for(const auto &slice:pending)
                slice.value.copy_to(std::span(bytes).subspan(slice.offset,slice.value.size()));
            pending.clear();
            return bytes;
        }
    };
    struct Palette {
        std::optional<Payload> source;
        std::bitset<256> covered,non_outline;
        std::optional<bool> compatible;

        bool decode() {
            if(!source)return true;
            const auto pixels=source->resolve();
            for(unsigned index=0;index<256;++index) {
                // Texture manager uploads a 16x16 physical CSM1 CLUT bank.
                const auto phys=(index&~0x18u)|((index&8u)<<1u)|((index&16u)>>1u);
                const auto *sample=pixels.data()+4*phys;
                if(sample[3]>128)return false;
                covered.set(index,sample[3]!=0);
                non_outline.set(index,sample[0]!=50 || sample[1]!=50 || sample[2]!=50);
            }
            source.reset();
            return true;
        }
    };
    std::optional<Payload> columns;
    std::unordered_map<unsigned,Palette> palettes;

    // Keep precisely the blend inputs, in formatter order. A device-backed
    // slice retains its publication revision until the first matching draw.
    template<class Retain> static std::optional<Payload> capture(const Upload &value,Retain retain) {
        Payload result;
        if(value.source.part) {
            if(value.width!=16 || value.height!=16 || value.format!=0)return {};
            result.bytes.resize(1024);
            retain(result,0,0,1024);
        } else {
            if(value.width!=256 || value.height!=128 || (value.format!=0x13 && value.format!=0x1b))return {};
            result.bytes.resize(13*11);
            for(unsigned y=0;y<13;++y) {
                retain(result,y*11,(battle_stats_slash_v+y)*256+battle_stats_slash_u+8,1);
                for(unsigned digit=0;digit<10;++digit) {
                    const auto [u,v]=battle_stats_digit_uv(digit);
                    retain(result,y*11+digit+1,(v+y)*256+u,1);
                }
            }
        }
        return result;
    }
    void publish(scene_source::ImageSource source,std::optional<Payload> payload) {
        if(!source.part) {
            columns=std::move(payload);
            for(auto &[bank,palette]:palettes)palette.compatible.reset();
        } else if(payload) {
            Palette palette;
            palette.source=std::move(payload);
            palettes.insert_or_assign(source.bank,std::move(palette));
        } else palettes.erase(source.bank);
    }
    bool ready(unsigned bank,BattleAtlasOverlap overlap) {
        const auto found=palettes.find(bank);
        if(!columns || found==palettes.end())return false;
        auto &palette=found->second;
        if(!palette.decode()) {
            palettes.erase(found);
            return false;
        }
        // A disjoint run still requires an admitted image and a decoded
        // CLUT with valid alpha. The rejected slash composition cached
        // for another row says nothing about these non-overlapping cells.
        if(overlap==BattleAtlasOverlap::none)return true;
        if(palette.compatible)return *palette.compatible;
        const auto samples=columns->resolve();
        for(unsigned row=0;row<samples.size();row+=11) {
            const unsigned slash=samples[row];
            if(!palette.covered.test(slash))continue;
            for(unsigned index:samples.subspan(row+1,10))
                if(palette.covered.test(index) &&
                   (palette.non_outline.test(slash) || palette.non_outline.test(index))) {
                    palette.compatible=false;
                    return false;
                }
        }
        palette.compatible=true;
        return true;
    }
};
// Successful publications identify exact immutable source payloads. RAM
// replacement discards producer receipts, while already ordered draws keep
// their render-owner leases.
struct Publications {
    struct Object {
        bool image{};
        // Ordinary CLUTs fit in a word in the object receipt. Keep arbitrary
        // higher banks sparse rather than allocating through their index.
        std::uint32_t palette_mask{};
        std::unordered_set<unsigned> other_palettes;
        bool has_palette(unsigned bank) const {
            return bank<32 ? (palette_mask >> bank) & 1u : other_palettes.contains(bank);
        }
        void remember_palette(unsigned bank) {
            if(bank<32)palette_mask|=std::uint32_t{1} << bank;
            else other_palettes.insert(bank);
        }
        bool has_palettes() const { return palette_mask || !other_palettes.empty(); }
        bool invalidate(unsigned part) {
            const bool changed=(part!=1 && image) || (part!=0 && has_palettes());
            if (part!=1) image=false;
            if (part!=0) { palette_mask=0;other_palettes.clear(); }
            return changed;
        }
    };
    std::unordered_map<std::uint64_t,Object> objects;
    BattleAtlasProof battle_atlas;
    bool contains(scene_source::ImageSource source) const {
        const auto found=objects.find(source.object);
        return found!=objects.end() && (source.part==0 ? !source.bank && found->second.image :
            source.part==1 && found->second.has_palette(source.bank));
    }
    void remember(scene_source::ImageSource source,std::optional<BattleAtlasProof::Payload> proof) {
        auto &entry=objects[source.object];
        if(source.part)entry.remember_palette(source.bank);
        else entry.image=true;
        if(source.object==battle_atlas_descriptor)battle_atlas.publish(source,std::move(proof));
    }
    void remember(const Upload &value) {
        std::optional<BattleAtlasProof::Payload> proof;
        if(value.source.object==battle_atlas_descriptor)
            proof=BattleAtlasProof::capture(value,[&](auto &payload,unsigned to,unsigned at,unsigned size) {
                std::copy_n(value.pixels.data()+at,size,payload.bytes.data()+to);
            });
        remember(value.source,std::move(proof));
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
inline bool published(scene_source::ImageSource source) {
    if (!source_memory_revision::ram_generation || !publication_epoch.load(std::memory_order_acquire)) return false;
    return publications().contains(source);
}
inline bool battle_atlas_ready(scene_source::ImageSource image,scene_source::ImageSource palette,
                               BattleAtlasOverlap overlap=BattleAtlasOverlap::require_outline) {
    const auto epoch=publication_epoch.load(std::memory_order_acquire);
    if (image!=scene_source::ImageSource{battle_atlas_descriptor,0,0} ||
        palette.object!=image.object || palette.part!=1 || !source_memory_revision::ram_generation || !epoch)
        return false;
    return publications().battle_atlas.ready(palette.bank,overlap) && epoch==publication_epoch.load(std::memory_order_acquire);
}
template<class Sink,class Remember>
inline bool accept(Cpu &c,unsigned display,const Upload &value,std::size_t bytes,Sink consume,Remember remember) {
    const auto epoch=publication_epoch.load(std::memory_order_acquire);
    if(!value.valid(bytes) || !consume(c,display,value))return false;
    auto &values=publications();
    if(source_memory_revision::ram_generation && epoch && epoch==publication_epoch.load(std::memory_order_acquire))
        remember(values);
    return true;
}
template<class Sink>
inline bool publish_with(Cpu &c,unsigned display,const Upload &value,Sink consume) {
    return accept(c,display,value,value.pixels.size(),consume,[&](Publications &values){values.remember(value);});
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
        if(address) {
            if(const auto consume=submit_snapshot.load(std::memory_order_acquire)) {
                if(auto snapshot=snapshot_deferred_ram_region(address,bytes)) {
                    std::optional<BattleAtlasProof::Payload> proof;
                    if(value.source.object==battle_atlas_descriptor && value.valid(bytes))
                        proof=BattleAtlasProof::capture(value,[&](auto &payload,unsigned to,unsigned at,unsigned size) {
                            if(auto slice=snapshot_deferred_ram_region(address+at,size))
                                payload.pending.push_back({to,std::move(*slice)});
                            else
                                std::copy_n(ram_access_range(address+at,size),size,payload.bytes.data()+to);
                        });
                    return accept(cpu,display,value,bytes,[&](auto &c,auto d,const auto &layout) {
                        return consume(c,d,layout,std::move(*snapshot));
                    },[&](Publications &values){values.remember(value.source,std::move(proof));});
                }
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
        if (!entry.image && !entry.has_palettes()) return values.objects.erase(it);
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
        if (part!=1) values.battle_atlas.columns.reset();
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
