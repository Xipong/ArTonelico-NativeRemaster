#ifndef PS2_AT1_GEOMETRY_HPP
#define PS2_AT1_GEOMETRY_HPP
#include <array>
#include <algorithm>
#include <atomic>
#include "at1_scene_source.hpp"
#include "ps2/ram_address.hpp"
#include "scene_registry_revision.hpp"
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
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
    // A source allocation can have distinct decoded types and input contexts.
    template<class T> inline static const unsigned char type_id_{};
    struct GeometryView {};
    struct MaterialView {};
    struct ViewKey {
        const void *type{};
        std::uint64_t context{};
        bool operator<(const ViewKey &other) const noexcept {
            return type!=other.type ? std::less<const void *>{}(type,other.type) : context<other.context;
        }
    };
    template<class T> static ViewKey key(std::uint64_t context=0) noexcept {
        return {&type_id_<T>,context};
    }
    struct View {
        unsigned bytes{};
        unsigned dirty_first{},dirty_last{};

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
    struct Entry {
        unsigned bytes{}; // union of the live views
        std::uint64_t lifetime{};
        std::vector<std::pair<ViewKey,std::unique_ptr<View>>> views;

        auto position(ViewKey key) const noexcept {
            return std::lower_bound(views.begin(),views.end(),key,
                [](const auto &item,ViewKey target){return item.first<target;});
        }
        View *find(ViewKey key) const noexcept {
            const auto it=position(key);
            return it!=views.end() && !(key<it->first) ? it->second.get() : nullptr;
        }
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
    std::uint64_t lifetime(std::uint32_t source) const noexcept {
        const auto entry=find(ram_address::offset(source));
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
        const auto begin=ram_address::offset(address);
        const auto end=std::min(std::uint64_t(begin)+bytes,std::uint64_t(ram_address::kSize));
        if(!bytes || begin>=end)return;
        const auto first=page_at(begin),last=page_at(unsigned(end-1));
        for(auto page=first;page<=last;++page)
            for(const auto &[source,ptr]:pages_[page]) {
                if(source>=end)break;
                auto &entry=*ptr;
                // A bulk write meets each lease at most once.
                if(source+entry.bytes<=begin || (page!=first && page_at(source)!=page))continue;
                for(const auto &[_,value]:entry.views) {
                    auto &view=*value;
                    const auto lo=std::max(begin,source);
                    const auto hi=std::min(end,std::uint64_t(source)+view.bytes);
                    if(lo>=hi)continue;
                    if(view.geometry_ranges.empty()) {
                        view.mark_dirty(lo-source,unsigned(hi-source));
                    } else for(const auto &[at,size]:view.geometry_ranges) {
                        const auto from=std::max(lo,at);
                        const auto to=std::min(hi,std::uint64_t(at)+size);
                        if(from<to)view.mark_dirty(from-source,unsigned(to-source));
                    }
                }
            }
    }
    template<class T> void geometry_ranges(std::uint32_t source,
            std::vector<std::pair<std::uint32_t,unsigned>> ranges,std::uint64_t context=0) {
        if(auto *entry=find(ram_address::offset(source)))
            if(auto *view=entry->find(key<T>(context)))view->geometry_ranges=std::move(ranges);
    }
    void release(std::uint32_t address,unsigned bytes) noexcept {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto begin=ram_address::offset(address);
        if(!bytes || begin==ram_address::kSize)return;
        bytes=std::min(bytes,ram_address::kSize-begin);
        if(const auto retire=world_retire.load(std::memory_order_acquire))retire(begin,bytes);
        const auto end=begin+bytes;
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
    template<class T> std::shared_ptr<const T> find_object(std::uint32_t source,std::uint64_t context=0) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto *entry=find(ram_address::offset(source));
        const auto *view=entry ? entry->find(key<T>(context)) : nullptr;
        return view && !view->dirty() ?
            std::static_pointer_cast<const T>(view->object) : std::shared_ptr<const T>{};
    }
    template<class T,class Read,class Decode>
    std::shared_ptr<const T> get_object(std::uint32_t source,unsigned bytes,Read &&read,Decode &&decode,
                                      std::uint64_t context=0) {
        const auto [lease,_]=source_view(source,bytes,key<T>(context));
        if(!lease)return {};
        auto &view=*lease;
        if(!view.dirty() && view.object)return std::static_pointer_cast<const T>(view.object);
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(view.object && view.matches(input)) {
            view.mark_clean();return std::static_pointer_cast<const T>(view.object);
        }
        auto value=std::make_shared<T>();
        const auto previous=std::static_pointer_cast<const T>(view.object);
        if constexpr(requires {decode(*value,input,previous);}) {
            if(!decode(*value,input,previous))return {};
        } else if(!decode(*value,input))return {};
        view.source.assign(input.begin(),input.end());view.object=value;view.mark_clean();
        return value;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldMaterial> get_material(
            std::uint32_t source,unsigned bytes,Read &&read,Decode &&decode,
            std::shared_ptr<const scene_source::WorldMaterial> parent={},std::uint64_t context=0) {
        const auto [lease,_]=source_view(source,bytes,key<MaterialView>(context));
        if(!lease)return {};
        auto &view=*lease;
        if(view.dirty() || !view.material) {
            const std::span<const std::uint8_t> input=read();
            if(input.size()!=bytes)return {};
            if(!view.material || !view.matches(input)) {
                auto material=std::make_shared<scene_source::WorldMaterial>();
                if(!decode(*material,input))return {};
                material->revision=++revision_;
                view.source.assign(input.begin(),input.end());
                view.material=std::move(material);view.material_variants.clear();
            }
            view.mark_clean();
        }
        if(!parent || parent->registers.empty())return view.material;
        for(const auto &[key,value]:view.material_variants)
            if(!key.owner_before(parent) && !parent.owner_before(key))return value;
        std::erase_if(view.material_variants,[](const auto &variant){return variant.first.expired();});
        auto merged=std::make_shared<scene_source::WorldMaterial>();
        merged->registers=parent->registers;
        merged->registers.insert(merged->registers.end(),view.material->registers.begin(),view.material->registers.end());
        merged->revision=++revision_;
        view.material_variants.emplace_back(parent,merged);
        return merged;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldGeometry> get(
            std::uint32_t source,unsigned bytes,Read &&read,Decode &&decode,
            std::uint64_t resource=0) {
        const auto [lease,lifetime]=source_view(source,bytes,key<GeometryView>());
        if(!lease)return {};
        auto &view=*lease;
        if(!view.dirty() && view.geometry)return view.geometry;
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(view.geometry && view.matches(input)) {
            view.mark_clean();return view.geometry;
        }
        auto geometry=std::make_shared<scene_source::WorldGeometry>();
        if(!decode(*geometry,input))return {};
        geometry->revision=++revision_;
        if(!scene_source::valid(*geometry))return {};
        if(resource)if(const auto prepare=world_mesh_prepare.load(std::memory_order_acquire))
            if(!prepare({resource,lifetime,geometry}))return {};
        view.source.assign(input.begin(),input.end());
        view.geometry=std::move(geometry);view.mark_clean();
        return view.geometry;
    }
private:
    std::pair<View *,std::uint64_t> source_view(std::uint32_t source,unsigned bytes,ViewKey id) {
        const auto address=ram_address::offset(source);
        if(!bytes || address==ram_address::kSize || bytes>ram_address::kSize-address)return {};
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto first=page_at(address);
        auto &page=pages_[first];
        const auto it=position(page,address);
        const bool known=it!=page.end() && it->first==address;
        auto *view=known ? it->second->find(id) : nullptr;
        if(view && view->bytes==bytes)return {view,it->second->lifetime};

        const auto entry=known ? it->second : std::make_shared<Entry>();
        auto extent=std::max(bytes,entry->bytes);
        if(view && view->bytes==entry->bytes && bytes<entry->bytes) {
            extent=bytes;
            for(const auto &[_,other]:entry->views)
                if(other.get()!=view)extent=std::max(extent,other->bytes);
        }
        const auto prior_last=known ? page_at(address+entry->bytes-1) : first;
        const auto last=page_at(address+extent-1);

        // Reserve before changing membership so allocation failure retains the
        // old extent. Heap-owned views remain stable across nested decoders.
        for(auto page_index=known ? prior_last+1 : first;page_index<=last;++page_index) {
            auto &leases=pages_[page_index];
            if(leases.size()==leases.capacity())leases.reserve(2*leases.capacity()+1);
        }
        if(!view) {
            auto value=std::make_unique<View>();
            view=value.get();
            entry->views.emplace(entry->position(id),id,std::move(value));
        }
        const auto insert=[&](unsigned page_index) {
            auto &leases=pages_[page_index];
            const bool untracked=leases.empty();
            leases.emplace(position(leases,address),address,entry);
            if(observer_ && untracked)scene_registry_revision::watch_world_page(page_index,true);
        };
        if(!known) {
            entry->lifetime=++lifetime_;
            if(observer_)scene_source::world_write_observer.store(observer_,std::memory_order_relaxed);
            insert(first);
        }
        for(auto page_index=prior_last+1;page_index<=last;++page_index)insert(page_index);
        for(auto page_index=last+1;page_index<=prior_last;++page_index)remove_page(page_index,address);
        entry->bytes=extent;
        view->bytes=bytes;
        view->dirty_first=0;
        view->dirty_last=bytes;
        return {view,entry->lifetime};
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
    const auto address=ram_address::offset(allocation);
    if(address==ram_address::kSize || address<8 || address>ram.size() || ram.size()-address<4)return;
    std::uint32_t bytes;std::memcpy(&bytes,ram.data()+address-4,4);bytes&=~1u;
    if(bytes<8 || bytes>ram.size()-(address-8))return;
    world_resources.release(address-8,bytes);
}
} // namespace ps2::at1_geometry
#endif // PS2_AT1_GEOMETRY_HPP
