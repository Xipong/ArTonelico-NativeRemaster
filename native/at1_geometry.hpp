#ifndef PS2_AT1_GEOMETRY_HPP
#define PS2_AT1_GEOMETRY_HPP
#include <array>
#include <algorithm>
#include <atomic>
#include "at1_scene_source.hpp"
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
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
        std::uint64_t lifetime{};
        bool dirty{true};
        std::vector<std::uint8_t> source;
        std::shared_ptr<const scene_source::WorldGeometry> geometry;
        std::shared_ptr<const scene_source::WorldMaterial> material;
        std::shared_ptr<const void> object;
        std::vector<std::pair<std::uint32_t,unsigned>> geometry_ranges;
        using MaterialParent=std::weak_ptr<const scene_source::WorldMaterial>;
        std::map<MaterialParent,std::shared_ptr<const scene_source::WorldMaterial>,
                 std::owner_less<MaterialParent>> material_variants;
    };
    std::map<std::uint32_t,Entry> entries_;
    // Page-local addresses index the same leases, including a prepared model
    // part that encloses its individual mesh/material resources.
    std::array<std::vector<std::uint32_t>,scene_source::world_page_count> pages_;
    std::uint64_t epoch_{}, revision_{}, lifetime_{};
    std::uint32_t first_{UINT32_MAX};
    std::uint64_t last_{};
public:
    std::uint64_t lifetime(std::uint32_t address) const noexcept {
        const auto it=entries_.find(address);
        return it==entries_.end() ? 0 : it->second.lifetime;
    }
    void clear() noexcept {
        entries_.clear();first_=UINT32_MAX;last_=0;
        for(auto &page:pages_)page.clear();
        scene_source::world_source_pages.fill(false);
        epoch_=world_epoch.load(std::memory_order_acquire);
    }
    void written(std::uint32_t address,unsigned bytes) noexcept {
        const auto begin=address&0x1fffffffu;
        const std::uint64_t end=std::uint64_t(begin)+bytes;
        if(!bytes || begin>=last_ || end<=first_)return;
        const auto first=begin>>scene_source::world_page_shift;
        const auto last=(end-1)>>scene_source::world_page_shift;
        for(auto page=first;page<=last && page<pages_.size();++page)
            for(const auto source:pages_[page]) {
                const auto it=entries_.find(source);
                if(it==entries_.end() || source>=end ||
                   std::uint64_t(source)+it->second.bytes<=begin)continue;
                auto &entry=it->second;
                if(entry.geometry_ranges.empty())entry.dirty=true;
                else for(const auto &[at,size]:entry.geometry_ranges)
                    if(at<end && std::uint64_t(at)+size>begin){entry.dirty=true;break;}
            }
    }
    void geometry_ranges(std::uint32_t address,
            std::vector<std::pair<std::uint32_t,unsigned>> ranges) {
        const auto it=entries_.find(address);
        if(it!=entries_.end())it->second.geometry_ranges=std::move(ranges);
    }
    void release(std::uint32_t address,unsigned bytes) noexcept {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto begin=address&0x1fffffffu;
        const std::uint64_t end=std::uint64_t(begin)+bytes;
        if(!bytes)return;
        if(const auto retire=world_retire.load(std::memory_order_acquire))retire(begin,bytes);
        if(begin>=last_ || end<=first_)return;
        bool retired=false;
        // Free is cold. Include enclosing source-part leases, whose start
        // precedes the released individual geometry/material allocation.
        auto it=entries_.begin();
        while(it!=entries_.end() && it->first<end) {
            if(std::uint64_t(it->first)+it->second.bytes>begin) {
                it=entries_.erase(it);retired=true;
            } else ++it;
        }
        if(!retired)return;
        first_=UINT32_MAX;last_=0;
        for(auto &page:pages_)page.clear();
        scene_source::world_source_pages.fill(false);
        for(const auto &[source,entry]:entries_) {
            first_=std::min(first_,source);
            last_=std::max(last_,std::uint64_t(source)+entry.bytes);
            const auto last=(std::uint64_t(source)+entry.bytes-1)>>scene_source::world_page_shift;
            for(auto page=source>>scene_source::world_page_shift;
                page<=last && page<scene_source::world_page_count;++page)
                {scene_source::world_source_pages[page]=true;pages_[page].push_back(source);}
        }
    }
    std::uint64_t next_revision() noexcept {return ++revision_;}
    template<class T> std::shared_ptr<const T> find_object(std::uint32_t address) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto it=entries_.find(address);
        return it!=entries_.end() && !it->second.dirty ?
            std::static_pointer_cast<const T>(it->second.object) : std::shared_ptr<const T>{};
    }
    template<class T,class Read,class Decode>
    std::shared_ptr<const T> get_object(std::uint32_t address,unsigned bytes,Read &&read,Decode &&decode) {
        auto &entry=source_entry(address,bytes);
        if(!entry.dirty && entry.object)return std::static_pointer_cast<const T>(entry.object);
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(entry.object && std::equal(input.begin(),input.end(),entry.source.begin(),entry.source.end())) {
            entry.dirty=false;return std::static_pointer_cast<const T>(entry.object);
        }
        auto value=std::make_shared<T>();
        const auto previous=std::static_pointer_cast<const T>(entry.object);
        if constexpr(requires {decode(*value,input,previous);}) {
            if(!decode(*value,input,previous))return {};
        } else if(!decode(*value,input))return {};
        entry.source.assign(input.begin(),input.end());entry.object=value;entry.dirty=false;
        return value;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldMaterial> get_material(
            std::uint32_t address,unsigned bytes,Read &&read,Decode &&decode,
            std::shared_ptr<const scene_source::WorldMaterial> parent={}) {
        auto &entry=source_entry(address,bytes);
        if(entry.dirty || !entry.material) {
            const std::span<const std::uint8_t> input=read();
            if(input.size()!=bytes)return {};
            if(!entry.material || !std::equal(input.begin(),input.end(),entry.source.begin(),entry.source.end())) {
                auto material=std::make_shared<scene_source::WorldMaterial>();
                if(!decode(*material,input))return {};
                material->revision=++revision_;
                entry.source.assign(input.begin(),input.end());
                entry.material=std::move(material);entry.material_variants.clear();
            }
            entry.dirty=false;
        }
        if(!parent || parent->registers.empty())return entry.material;
        const typename Entry::MaterialParent key=parent;
        if(const auto it=entry.material_variants.find(key);it!=entry.material_variants.end())return it->second;
        for(auto it=entry.material_variants.begin();it!=entry.material_variants.end();)
            if(it->first.expired())it=entry.material_variants.erase(it);else ++it;
        auto merged=std::make_shared<scene_source::WorldMaterial>();
        merged->registers=parent->registers;
        merged->registers.insert(merged->registers.end(),entry.material->registers.begin(),entry.material->registers.end());
        merged->revision=++revision_;
        entry.material_variants.emplace(key,merged);
        return merged;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldGeometry> get(
            std::uint32_t address,unsigned bytes,Read &&read,Decode &&decode,
            std::uint64_t resource=0) {
        auto &entry=source_entry(address,bytes);
        if(!entry.dirty && entry.geometry)return entry.geometry;
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(entry.geometry && std::equal(input.begin(),input.end(),entry.source.begin(),entry.source.end())) {
            entry.dirty=false;return entry.geometry;
        }
        auto geometry=std::make_shared<scene_source::WorldGeometry>();
        if(!decode(*geometry,input))return {};
        geometry->revision=++revision_;
        if(!scene_source::valid(*geometry))return {};
        if(resource)if(const auto prepare=world_mesh_prepare.load(std::memory_order_acquire))
            if(!prepare({resource,entry.lifetime,geometry}))return {};
        entry.source.assign(input.begin(),input.end());
        entry.geometry=std::move(geometry);entry.dirty=false;
        return entry.geometry;
    }
private:
    Entry &source_entry(std::uint32_t address,unsigned bytes) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        auto &entry=entries_.try_emplace(address).first->second;
        if(!entry.lifetime)entry.lifetime=++lifetime_;
        if(entry.bytes!=bytes) {
            entry.bytes=bytes;entry.dirty=true;
            const auto first=address>>scene_source::world_page_shift;
            const auto end=(std::uint64_t(address)+bytes-1)>>scene_source::world_page_shift;
            for(auto page=first;page<=end && page<scene_source::world_page_count;++page) {
                scene_source::world_source_pages[page]=true;
                auto &addresses=pages_[page];
                if(std::find(addresses.begin(),addresses.end(),address)==addresses.end())addresses.push_back(address);
            }
        }
        first_=std::min(first_,address);last_=std::max(last_,std::uint64_t(address)+bytes);
        return entry;
    }
};
inline WorldResources world_resources;
inline void world_resource_written(std::uint32_t address,unsigned bytes) {
    world_resources.written(address,bytes);
}
inline void observe_world_resources() noexcept {
    scene_source::world_write_observer.store(world_resource_written,std::memory_order_release);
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
