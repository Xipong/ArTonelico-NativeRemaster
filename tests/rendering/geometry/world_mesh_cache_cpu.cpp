#include "world_mesh_cache.hpp"

#include <cassert>
#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <stdexcept>
#include <vector>

using ps2::renderer::gpu::hw::WorldMeshCache;
struct Geometry { int id; };
struct Mesh { std::shared_ptr<const Geometry> geometry; int serial; };
using Cache = WorldMeshCache<int, Geometry, Mesh>;

int main() {
    Cache cache;
    std::map<int, std::shared_ptr<const Mesh>> reference;
    std::vector<std::shared_ptr<const Geometry>> geometry;
    for (int i=0;i<200;++i) geometry.push_back(std::make_shared<Geometry>(Geometry{i}));
    std::vector<std::shared_ptr<const Mesh>> held;
    std::mt19937 random(12345);
    int serial=0;
    auto get = [&](int key, const std::shared_ptr<const Geometry> &source) {
        auto &expected=reference[key];
        if (!expected || expected->geometry!=source) {
            std::shared_ptr<const Mesh> shared;
            for (const auto &[unused, value]:reference) {
                (void)unused;
                if (value && value->geometry==source) { shared=value; break; }
            }
            expected=shared ? shared : std::make_shared<Mesh>(Mesh{source,++serial});
        }
        auto actual=cache.get(key,source,[&] { return expected; });
        assert(actual==expected);
        return actual;
    };
    // Independent resource keys share a GPU allocation; replacing or
    // retiring one must not affect the other or already recorded frames.
    auto old=get(1,geometry[0]);
    assert(get(2,geometry[0])==old);
    assert(get(1,geometry[1])!=old);
    assert(get(2,geometry[0])==old);
    cache.erase_if([](int k){return k==2;}); reference.erase(2);
    assert(get(3,geometry[0])!=old); // retained frame is not a live cache key
    held.push_back(old);
    for (int i=0;i<20000;++i) {
        int key=random()%300;
        int operation=random()%10;
        if (operation<7) {
            auto result=get(key,geometry[random()%geometry.size()]);
            if (operation==0) held.push_back(result);
        } else if (operation<9) {
            int end=key+int(random()%20);
            cache.erase_if([=](int k){return k>=key && k<end;});
            std::erase_if(reference,[=](const auto &e){return e.first>=key && e.first<end;});
        } else {
            cache.clear(); reference.clear();
        }
    }
    // A failed allocation must not discard an existing publication.
    cache.clear(); reference.clear();
    auto before=get(4,geometry[0]);
    bool failed=false;
    try {
        cache.get(4,geometry[1],[]() -> std::shared_ptr<const Mesh> { throw std::runtime_error("allocation"); });
    } catch (const std::runtime_error &) { failed=true; }
    assert(failed && get(4,geometry[0])==before);
    assert(get(4,geometry[1])!=before);
}
