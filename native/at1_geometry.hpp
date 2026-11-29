#ifndef PS2_AT1_GEOMETRY_HPP
#define PS2_AT1_GEOMETRY_HPP
#include <array>
#include <algorithm>
#include <atomic>
#include "at1_scene_source.hpp"
#include "scene_registry_revision.hpp"
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace ps2::gs { struct State; }
namespace ps2 { struct Cpu; }
namespace ps2::at1_geometry {
// Source-owned world resources use the same ordered renderer owner without
// producing a GIF envelope. The producer completes pending material writes
// before calling this boundary. The callee must retain an owned copy before
// returning; immutable geometry remains shared across source frames.
using WorldSubmit=bool (*)(Cpu &,unsigned,const scene_source::WorldDraw &);
inline std::atomic<WorldSubmit> world_submit{};
using WorldMaterial=bool (*)(Cpu &,unsigned,const scene_source::MaterialTail &);
inline std::atomic<WorldMaterial> world_material{};
using WorldRetire=void (*)(std::uint32_t,unsigned);
inline std::atomic<WorldRetire> world_retire{};
using WorldUvPrepare=bool (*)(Cpu &,unsigned,const std::shared_ptr<scene_source::WorldUvValue> &);
using WorldUvResolve=bool (*)(std::span<const std::shared_ptr<scene_source::WorldUvValue>>,
                             std::span<std::array<std::uint32_t,2>>);
inline std::atomic<WorldUvPrepare> world_uv_prepare{};
inline std::atomic<WorldUvResolve> world_uv_resolve{};
using WorldMeshPrepare=bool (*)(const scene_source::WorldMeshResource &);
inline std::atomic<WorldMeshPrepare> world_mesh_prepare{};
inline auto &world_epoch=scene_source::world_epoch;

// CPU ownership of immutable authored meshes. Revisions follow writes to the
// actual source resource, independently of camera, packet, and render frames.
// Ordinary lookups do not read or copy the vertex bytes again.
class WorldResources {
    struct Entry {
        unsigned bytes{};
        unsigned dirty_first{},dirty_last{};
        std::uint64_t lifetime{};

        bool dirty() const noexcept {return dirty_first<dirty_last;}
        void mark_dirty(unsigned first,unsigned last) noexcept {
            if(dirty())first=std::min(first,dirty_first);
            dirty_first=first;
            dirty_last=std::max(last,dirty_last);
        }
        void mark_clean() noexcept {dirty_first=dirty_last=0;}
        bool matches(std::span<const std::uint8_t> input) const noexcept {
            return source.size()==input.size() && (!dirty() ||
                std::memcmp(input.data()+dirty_first,source.data()+dirty_first,dirty_last-dirty_first)==0);
        }

        std::vector<std::uint8_t> source;
        std::shared_ptr<const scene_source::WorldGeometry> geometry;
        std::shared_ptr<const scene_source::WorldMaterial> material;
        std::shared_ptr<const void> object;
        std::vector<std::pair<std::uint32_t,unsigned>> geometry_ranges;
        using MaterialParent=std::weak_ptr<const scene_source::WorldMaterial>;
        std::vector<std::pair<MaterialParent,std::shared_ptr<const scene_source::WorldMaterial>>>
            material_variants;
    };
    using PageEntry=std::pair<std::uint32_t,std::shared_ptr<Entry>>;
    // Each sorted page indexes all overlapping leases. The source page also
    // serves exact address lookups. Stable entries survive nested decoders
    // that register mesh and material leases while preparing a model part.
    std::array<std::vector<PageEntry>,scene_source::world_page_count> pages_;
    const scene_source::WorldWriteObserver observer_;
    std::uint64_t epoch_{}, revision_{}, lifetime_{};

    static unsigned page_at(std::uint32_t address) noexcept {
        return address>>scene_source::world_page_shift;
    }
    static auto position(auto &page,std::uint32_t address) {
        return std::lower_bound(page.begin(),page.end(),address,
            [](const PageEntry &item,std::uint32_t key){return item.first<key;});
    }
    Entry *find(std::uint32_t address) const noexcept {
        if(page_at(address)>=pages_.size())return nullptr;
        const auto &page=pages_[page_at(address)];
        const auto it=position(page,address);
        return it!=page.end() && it->first==address ? it->second.get() : nullptr;
    }
    void remove_page(unsigned page,std::uint32_t address) noexcept {
        auto &leases=pages_[page];
        const auto it=position(leases,address);
        if(it!=leases.end() && it->first==address)leases.erase(it);
        if(observer_ && leases.empty())scene_registry_revision::watch_world_page(page,false);
    }
public:
    explicit WorldResources(scene_source::WorldWriteObserver observer=nullptr) noexcept
        : observer_(observer) {}
    std::uint64_t lifetime(std::uint32_t address) const noexcept {
        const auto entry=find(address);
        return entry ? entry->lifetime : 0;
    }
    void clear() noexcept {
        for(unsigned page=0;page<pages_.size();++page) {
            if(pages_[page].empty())continue;
            pages_[page].clear();
            if(observer_)scene_registry_revision::watch_world_page(page,false);
        }
        epoch_=world_epoch.load(std::memory_order_acquire);
    }
    void written(std::uint32_t address,unsigned bytes) noexcept {
        const auto begin=address&0x1fffffffu;
        const auto end=std::min(std::uint64_t(begin)+bytes,std::uint64_t(scene_source::world_ram_bytes));
        if(!bytes || begin>=end)return;
        const auto first=page_at(begin),last=page_at(unsigned(end-1));
        for(auto page=first;page<=last;++page)
            for(const auto &[source,ptr]:pages_[page]) {
                if(source>=end)break;
                auto &entry=*ptr;
                const auto source_end=std::uint64_t(source)+entry.bytes;
                // Visit each overlapping lease once even for a multi-page write.
                if(source_end<=begin || (page!=first && page_at(source)!=page))continue;
                const auto mark=[&](std::uint64_t from,std::uint64_t to) {
                    const auto lo=std::max({std::uint64_t(begin),std::uint64_t(source),from});
                    const auto hi=std::min({end,source_end,to});
                    if(lo<hi)entry.mark_dirty(unsigned(lo-source),unsigned(hi-source));
                };
                if(entry.geometry_ranges.empty())mark(source,source_end);
                else for(const auto &[at,size]:entry.geometry_ranges)mark(at,std::uint64_t(at)+size);
            }
    }
    void geometry_ranges(std::uint32_t address,
            std::vector<std::pair<std::uint32_t,unsigned>> ranges) {
        if(auto *entry=find(address))entry->geometry_ranges=std::move(ranges);
    }
    void release(std::uint32_t address,unsigned bytes) noexcept {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto begin=address&0x1fffffffu;
        if(!bytes)return;
        if(const auto retire=world_retire.load(std::memory_order_acquire))retire(begin,bytes);
        const auto end=std::min(std::uint64_t(begin)+bytes,std::uint64_t(scene_source::world_ram_bytes));
        if(begin>=end)return;
        const auto first=page_at(begin),last=page_at(unsigned(end-1));
        for(auto page=first;page<=last;++page) {
            auto &leases=pages_[page];
            for(std::size_t i=0;i<leases.size();) {
                const auto source=leases[i].first;
                const auto source_end=source+leases[i].second->bytes;
                if(source>=end)break;
                if(source_end<=begin){++i;continue;}
                // Removing this lease also removes its references on other
                // pages, including any start page before the released block.
                for(auto owner=page_at(source);owner<=page_at(source_end-1);++owner)
                    remove_page(owner,source);
            }
        }
    }
    std::uint64_t next_revision() noexcept {return ++revision_;}
    template<class T> std::shared_ptr<const T> find_object(std::uint32_t address) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto *entry=find(address);
        return entry && !entry->dirty() ?
            std::static_pointer_cast<const T>(entry->object) : std::shared_ptr<const T>{};
    }
    template<class T,class Read,class Decode>
    std::shared_ptr<const T> get_object(std::uint32_t address,unsigned bytes,Read &&read,Decode &&decode) {
        auto *lease=source_entry(address,bytes);
        if(!lease)return {};
        auto &entry=*lease;
        if(!entry.dirty() && entry.object)return std::static_pointer_cast<const T>(entry.object);
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(entry.object && entry.matches(input)) {
            entry.mark_clean();return std::static_pointer_cast<const T>(entry.object);
        }
        auto value=std::make_shared<T>();
        const auto previous=std::static_pointer_cast<const T>(entry.object);
        if constexpr(requires {decode(*value,input,previous);}) {
            if(!decode(*value,input,previous))return {};
        } else if(!decode(*value,input))return {};
        entry.source.assign(input.begin(),input.end());entry.object=value;entry.mark_clean();
        return value;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldMaterial> get_material(
            std::uint32_t address,unsigned bytes,Read &&read,Decode &&decode,
            std::shared_ptr<const scene_source::WorldMaterial> parent={}) {
        auto *lease=source_entry(address,bytes);
        if(!lease)return {};
        auto &entry=*lease;
        if(entry.dirty() || !entry.material) {
            const std::span<const std::uint8_t> input=read();
            if(input.size()!=bytes)return {};
            if(!entry.material || !entry.matches(input)) {
                auto material=std::make_shared<scene_source::WorldMaterial>();
                if(!decode(*material,input))return {};
                material->revision=++revision_;
                entry.source.assign(input.begin(),input.end());
                entry.material=std::move(material);entry.material_variants.clear();
            }
            entry.mark_clean();
        }
        if(!parent || parent->registers.empty())return entry.material;
        for(const auto &[key,value]:entry.material_variants)
            if(!key.owner_before(parent) && !parent.owner_before(key))return value;
        std::erase_if(entry.material_variants,[](const auto &variant){return variant.first.expired();});
        auto merged=std::make_shared<scene_source::WorldMaterial>();
        merged->registers=parent->registers;
        merged->registers.insert(merged->registers.end(),entry.material->registers.begin(),entry.material->registers.end());
        merged->revision=++revision_;
        entry.material_variants.emplace_back(parent,merged);
        return merged;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldGeometry> get(
            std::uint32_t address,unsigned bytes,Read &&read,Decode &&decode,
            std::uint64_t resource=0) {
        auto *lease=source_entry(address,bytes);
        if(!lease)return {};
        auto &entry=*lease;
        if(!entry.dirty() && entry.geometry)return entry.geometry;
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(entry.geometry && entry.matches(input)) {
            entry.mark_clean();return entry.geometry;
        }
        auto geometry=std::make_shared<scene_source::WorldGeometry>();
        if(!decode(*geometry,input))return {};
        geometry->revision=++revision_;
        if(!scene_source::valid(*geometry))return {};
        if(resource)if(const auto prepare=world_mesh_prepare.load(std::memory_order_acquire))
            if(!prepare({resource,entry.lifetime,geometry}))return {};
        entry.source.assign(input.begin(),input.end());
        entry.geometry=std::move(geometry);entry.mark_clean();
        return entry.geometry;
    }
private:
    Entry *source_entry(std::uint32_t address,unsigned bytes) {
        if(!bytes || address>=scene_source::world_ram_bytes ||
            bytes>scene_source::world_ram_bytes-address)return nullptr;
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto first=page_at(address);
        auto &page=pages_[first];
        const auto it=position(page,address);
        const bool known=it!=page.end() && it->first==address;
        if(known && it->second->bytes==bytes)return it->second.get();
        const auto entry=known ? it->second : std::make_shared<Entry>();
        const auto prior_last=known ? page_at(address+entry->bytes-1) : first;
        const auto last=page_at(address+bytes-1);

        // Reserve before changing the page index. Allocation failure leaves
        // the old extent and every reference to it intact.
        for(auto page_index=known ? prior_last+1 : first;page_index<=last;++page_index) {
            auto &leases=pages_[page_index];
            if(leases.size()==leases.capacity())leases.reserve(2*leases.capacity()+1);
        }
        if(observer_)scene_source::world_write_observer=observer_;
        const auto insert=[&](unsigned page_index) {
            auto &leases=pages_[page_index];
            const bool untracked=leases.empty();
            leases.emplace(position(leases,address),address,entry);
            if(observer_ && untracked)scene_registry_revision::watch_world_page(page_index,true);
        };
        if(!known) {
            entry->lifetime=++lifetime_;
            insert(first);
        }
        for(auto page_index=prior_last+1;page_index<=last;++page_index)insert(page_index);
        for(auto page_index=last+1;page_index<=prior_last;++page_index)remove_page(page_index,address);
        entry->bytes=bytes;
        entry->dirty_first=0;
        entry->dirty_last=bytes;
        return entry.get();
    }
};
inline void world_resource_written(std::uint32_t address,unsigned bytes);
inline WorldResources world_resources{world_resource_written};
inline void world_resource_written(std::uint32_t address,unsigned bytes) {
    world_resources.written(address,bytes);
}
// The SDK free owner supplies the actual chunk extent before coalescing.
// Native meshes are retired with that allocation, including same-address
// reuse whose source bytes happen to be identical.
inline void world_allocation_freed(std::uint32_t allocation,std::span<const std::uint8_t> ram) noexcept {
    const auto address=allocation&0x1fffffffu;
    if(address<8 || address>ram.size() || ram.size()-address<4)return;
    std::uint32_t bytes;std::memcpy(&bytes,ram.data()+address-4,4);bytes&=~1u;
    if(bytes<8 || bytes>ram.size()-(address-8))return;
    world_resources.release(address-8,bytes);
}
} // namespace ps2::at1_geometry
#endif // PS2_AT1_GEOMETRY_HPP
