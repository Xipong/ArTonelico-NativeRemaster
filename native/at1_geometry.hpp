#ifndef PS2_AT1_GEOMETRY_HPP
#define PS2_AT1_GEOMETRY_HPP
#include <array>
#include <algorithm>
#include <atomic>
#include "at1_scene_source.hpp"
#include "ps2/ram_address.hpp"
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
    // A source allocation can have several typed interpretations. Byte equality
    // only preserves one interpretation with the same decoding inputs.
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
    struct Entry {
        unsigned bytes{}; // union of the views, for the page-local source index
        std::uint64_t lifetime{};
        std::map<ViewKey,View> views;
    };
    std::map<std::uint32_t,Entry> entries_;
    std::array<std::vector<std::uint32_t>,scene_source::world_page_count> pages_;
    std::uint64_t epoch_{}, revision_{}, lifetime_{};
    std::uint32_t first_{UINT32_MAX};
    std::uint64_t last_{};
    static std::uint32_t address(std::uint32_t value) noexcept {
        return ram_address::offset(value);
    }
    static bool valid_range(std::uint32_t begin,unsigned bytes) noexcept {
        return begin<ram_address::kSize && bytes && bytes<=ram_address::kSize-begin;
    }
public:
    std::uint64_t lifetime(std::uint32_t source) const noexcept {
        const auto it=entries_.find(address(source));
        return it==entries_.end() ? 0 : it->second.lifetime;
    }
    void clear() noexcept {
        entries_.clear();first_=UINT32_MAX;last_=0;
        for(auto &page:pages_)page.clear();
        scene_source::world_source_pages.fill(false);
        epoch_=world_epoch.load(std::memory_order_acquire);
    }
    void written(std::uint32_t source,unsigned bytes) noexcept {
        const auto begin=address(source);
        if(begin>=ram_address::kSize)return;
        const std::uint64_t end=std::min<std::uint64_t>(std::uint64_t(begin)+bytes,ram_address::kSize);
        if(!bytes || begin>=last_ || end<=first_)return;
        const auto first=begin>>scene_source::world_page_shift;
        const auto last=(end-1)>>scene_source::world_page_shift;
        for(auto page=first;page<=last && page<pages_.size();++page)
            for(const auto source:pages_[page]) {
                const auto it=entries_.find(source);
                if(it==entries_.end() || source>=end ||
                   std::uint64_t(source)+it->second.bytes<=begin)continue;
                for(auto &[_,view]:it->second.views) {
                    if(std::uint64_t(source)+view.bytes<=begin)continue;
                    if(view.geometry_ranges.empty())view.dirty=true;
                    else for(const auto &[at,size]:view.geometry_ranges)
                        if(at<end && std::uint64_t(at)+size>begin){view.dirty=true;break;}
                }
            }
    }
    template<class T> void geometry_ranges(std::uint32_t source,
            std::vector<std::pair<std::uint32_t,unsigned>> ranges,std::uint64_t context=0) {
        const auto it=entries_.find(address(source));
        if(it==entries_.end())return;
        const auto view=it->second.views.find(key<T>(context));
        if(view!=it->second.views.end())view->second.geometry_ranges=std::move(ranges);
    }
    void release(std::uint32_t source,unsigned bytes) noexcept {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto begin=address(source);
        if(begin>=ram_address::kSize || !bytes)return;
        bytes=std::min(bytes,ram_address::kSize-begin);
        const std::uint64_t end=std::uint64_t(begin)+bytes;
        if(const auto retire=world_retire.load(std::memory_order_acquire))retire(begin,bytes);
        if(begin>=last_ || end<=first_)return;
        bool retired=false;
        // Free retires all interpretations and enclosing source-part leases.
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
    template<class T> std::shared_ptr<const T> find_object(std::uint32_t source,std::uint64_t context=0) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto it=entries_.find(address(source));
        if(it==entries_.end())return {};
        const auto view=it->second.views.find(key<T>(context));
        return view!=it->second.views.end() && !view->second.dirty ?
            std::static_pointer_cast<const T>(view->second.object) : std::shared_ptr<const T>{};
    }
    template<class T,class Read,class Decode>
    std::shared_ptr<const T> get_object(std::uint32_t source,unsigned bytes,Read &&read,Decode &&decode,
                                      std::uint64_t context=0) {
        const auto begin=address(source);
        if(!valid_range(begin,bytes))return {};
        auto &view=source_view(begin,bytes,key<T>(context));
        if(!view.dirty && view.object)return std::static_pointer_cast<const T>(view.object);
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(view.object && std::equal(input.begin(),input.end(),view.source.begin(),view.source.end())) {
            view.dirty=false;return std::static_pointer_cast<const T>(view.object);
        }
        auto value=std::make_shared<T>();
        const auto previous=std::static_pointer_cast<const T>(view.object);
        if constexpr(requires {decode(*value,input,previous);}) {
            if(!decode(*value,input,previous))return {};
        } else if(!decode(*value,input))return {};
        view.source.assign(input.begin(),input.end());view.object=value;view.dirty=false;
        return value;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldMaterial> get_material(
            std::uint32_t source,unsigned bytes,Read &&read,Decode &&decode,
            std::shared_ptr<const scene_source::WorldMaterial> parent={},std::uint64_t context=0) {
        const auto begin=address(source);
        if(!valid_range(begin,bytes))return {};
        auto &view=source_view(begin,bytes,key<MaterialView>(context));
        if(view.dirty || !view.material) {
            const std::span<const std::uint8_t> input=read();
            if(input.size()!=bytes)return {};
            if(!view.material || !std::equal(input.begin(),input.end(),view.source.begin(),view.source.end())) {
                auto material=std::make_shared<scene_source::WorldMaterial>();
                if(!decode(*material,input))return {};
                material->revision=++revision_;
                view.source.assign(input.begin(),input.end());
                view.material=std::move(material);view.material_variants.clear();
            }
            view.dirty=false;
        }
        if(!parent || parent->registers.empty())return view.material;
        const typename View::MaterialParent parent_key=parent;
        if(const auto it=view.material_variants.find(parent_key);it!=view.material_variants.end())return it->second;
        for(auto it=view.material_variants.begin();it!=view.material_variants.end();)
            if(it->first.expired())it=view.material_variants.erase(it);else ++it;
        auto merged=std::make_shared<scene_source::WorldMaterial>();
        merged->registers=parent->registers;
        merged->registers.insert(merged->registers.end(),view.material->registers.begin(),view.material->registers.end());
        merged->revision=++revision_;
        view.material_variants.emplace(parent_key,merged);
        return merged;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldGeometry> get(
            std::uint32_t source,unsigned bytes,Read &&read,Decode &&decode,
            std::uint64_t resource=0) {
        const auto begin=address(source);
        if(!valid_range(begin,bytes))return {};
        auto &view=source_view(begin,bytes,key<GeometryView>());
        if(!view.dirty && view.geometry)return view.geometry;
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(view.geometry && std::equal(input.begin(),input.end(),view.source.begin(),view.source.end())) {
            view.dirty=false;return view.geometry;
        }
        auto geometry=std::make_shared<scene_source::WorldGeometry>();
        if(!decode(*geometry,input))return {};
        geometry->revision=++revision_;
        if(!scene_source::valid(*geometry))return {};
        if(resource)if(const auto prepare=world_mesh_prepare.load(std::memory_order_acquire))
            if(!prepare({resource,entries_.find(begin)->second.lifetime,geometry}))return {};
        view.source.assign(input.begin(),input.end());
        view.geometry=std::move(geometry);view.dirty=false;
        return view.geometry;
    }
private:
    View &source_view(std::uint32_t source,unsigned bytes,ViewKey key) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        auto &entry=entries_.try_emplace(source).first->second;
        if(!entry.lifetime)entry.lifetime=++lifetime_;
        if(entry.bytes<bytes) {
            entry.bytes=bytes;
            const auto first=source>>scene_source::world_page_shift;
            const auto end=(std::uint64_t(source)+bytes-1)>>scene_source::world_page_shift;
            for(auto page=first;page<=end && page<scene_source::world_page_count;++page) {
                scene_source::world_source_pages[page]=true;
                auto &addresses=pages_[page];
                if(std::find(addresses.begin(),addresses.end(),source)==addresses.end())addresses.push_back(source);
            }
        }
        first_=std::min(first_,source);last_=std::max(last_,std::uint64_t(source)+bytes);
        auto &view=entry.views[key];
        if(view.bytes!=bytes){view.bytes=bytes;view.dirty=true;}
        return view;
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
    const auto address=ram_address::offset(allocation);
    if(address<8 || address>ram.size() || ram.size()-address<4)return;
    std::uint32_t bytes;std::memcpy(&bytes,ram.data()+address-4,4);bytes&=~1u;
    if(bytes<8 || bytes>ram.size()-(address-8))return;
    world_resources.release(address-8,bytes);
}
} // namespace ps2::at1_geometry
#endif // PS2_AT1_GEOMETRY_HPP
