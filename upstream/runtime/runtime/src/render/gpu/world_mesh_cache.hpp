#pragma once

#include <map>
#include <memory>
#include <unordered_map>
#include <utility>

namespace ps2::renderer::gpu::hw {

// Keys retire independently, but publications of the same immutable geometry
// can share a GPU mesh. The identity index only references cache-owned leases:
// a captured frame may keep the mesh alive after its last key has retired,
// but that must not resurrect it as a newly published resource.
template<class Key, class Geometry, class Mesh>
class WorldMeshCache {
    struct Lease {
        std::shared_ptr<const Geometry> geometry;
        std::shared_ptr<const Mesh> mesh;
    };
    std::map<Key, std::shared_ptr<Lease>> entries_;
    std::unordered_map<const Geometry *, std::weak_ptr<Lease>> by_geometry_;

    void release(const std::shared_ptr<Lease> &lease) {
        if (lease && lease.use_count() == 1) by_geometry_.erase(lease->geometry.get());
    }

public:
    bool contains_geometry(const Geometry &geometry) const {
        const auto found=by_geometry_.find(&geometry);
        return found!=by_geometry_.end() && !found->second.expired();
    }

    template<class Create>
    std::shared_ptr<const Mesh> get(const Key &key, const std::shared_ptr<const Geometry> &geometry, Create create) {
        auto [entry, inserted] = entries_.try_emplace(key);
        (void)inserted;
        if (entry->second && entry->second->geometry == geometry) return entry->second->mesh;
        std::shared_ptr<Lease> next;
        const auto found = by_geometry_.find(geometry.get());
        if (found != by_geometry_.end()) next = found->second.lock();
        if (!next) {
            auto mesh = create();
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
