#pragma once

#include <memory>
#include <unordered_map>
#include <utility>

namespace ps2::renderer::gpu::hw {

// Keys retire independently, but publications of the same immutable geometry
// can share a GPU mesh. The identity index only references cache-owned leases:
// a captured frame may keep the mesh alive after its last key has retired,
// but that must not resurrect it as a newly published resource.
template<class Key, class Geometry, class Mesh, class Hash = std::hash<Key>>
class WorldMeshCache {
    struct Lease {
        std::shared_ptr<const Geometry> geometry;
        std::shared_ptr<const Mesh> mesh;
    };
    std::unordered_map<Key, std::shared_ptr<Lease>, Hash> entries_;
    std::unordered_map<const Geometry *, std::weak_ptr<Lease>> by_geometry_;

    void release(const std::shared_ptr<Lease> &lease) {
        if (lease && lease.use_count() == 1) by_geometry_.erase(lease->geometry.get());
    }

public:
    template<class Create>
    std::shared_ptr<const Mesh> get(const Key &key, const std::shared_ptr<const Geometry> &geometry, Create create) {
        return get(key,geometry,std::move(create),[](const Geometry &,const Geometry &){return false;});
    }
    template<class Create,class Equivalent>
    std::shared_ptr<const Mesh> get(const Key &key,const std::shared_ptr<const Geometry> &geometry,Create create,Equivalent equivalent) {
        auto [entry, inserted] = entries_.try_emplace(key);
        (void)inserted;
        if (entry->second && entry->second->geometry == geometry) return entry->second->mesh;
        std::shared_ptr<Lease> next;
        const auto found = by_geometry_.find(geometry.get());
        if (found != by_geometry_.end()) next = found->second.lock();
        if (!next) {
            // Different lazy projection snapshots can resolve to exactly the
            // same authored rows. Keep the resident allocation, but register
            // the new immutable source identity as its own cache lease.
            auto mesh = entry->second && equivalent(*entry->second->geometry,*geometry) ?
                entry->second->mesh : create();
            next = std::make_shared<Lease>(Lease{geometry, std::move(mesh)});
            by_geometry_.insert_or_assign(geometry.get(), next);
        }
        release(entry->second);
        entry->second = std::move(next);
        return entry->second->mesh;
    }

    template<class Predicate>
    void erase_if(Predicate predicate) {
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (predicate(it->first)) {
                release(it->second);
                it = entries_.erase(it);
            } else ++it;
        }
    }

    void clear() {
        entries_.clear();
        by_geometry_.clear();
    }
};
} // namespace ps2::renderer::gpu::hw
