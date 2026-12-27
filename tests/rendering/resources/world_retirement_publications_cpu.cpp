#include "render/gpu/scene/state.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>

using ps2::renderer::WorldRetirements;
using ps2::renderer::WorldRetirementLookup;
using ps2::renderer::gpu::hw::live::SceneWork;

// Sanitizer metadata may retain unused upload deleters from world_source.cpp.
// This CPU fixture must not call into Vulkan.
extern "C" void at1VkBufferRelease(At1VkBuffer) {std::abort();}

int main() {
    SceneWork::WorldPublications world;
    const auto publish=[&](unsigned instance,unsigned resource) {
        const SceneWork::WorldKey key{1,instance};
        world.publish_resource(world.admit(key,world.find(key)),resource);
    };
    publish(20,102);  // retired by resource
    publish(31,150);  // retired by instance
    publish(32,150);  // first unretired instance after a merged pair of ranges
    publish(21,104);  // exclusive resource end
    publish(34,UINT32_MAX); // wide interval at the upper end
    publish(40,200);  // interior gap
    assert(world.last && world.entries.size()==6);

    WorldRetirements batch{100,4,{1,9}};
    assert(batch.append(UINT32_MAX-1,4,{1,8}));
    assert(batch.append(31,1,{2,7}));
    assert(batch.append(30,1,{1,6}));
    assert(batch.append(329,0,{1,5}));
    assert(batch.append(300,12,{1,4}));
    const WorldRetirementLookup lookup(batch);
    world.retire(lookup);

    assert(!world.last && world.entries.size()==3);
    assert(!world.find({1,20}) && !world.find({1,31}) && !world.find({1,34}));
    for(unsigned key:{32,21,40}) {
        const auto *entry=world.find({1,key});
        assert(entry && !entry->second.following);
    }
    publish(20,199);
    assert(world.find({1,20})->second.resource==199);
    world.clear();
    // A failed acquisition can leave just the default resource. It must
    // retire at zero even if the instance belongs to a distant page.
    world.admit({1,0x00100010u},nullptr);
    const WorldRetirements zero{0,1};
    world.retire(WorldRetirementLookup{zero});
    assert(world.entries.empty() && !world.last);

    publish(0x00100010u,0x0020000fu);
    publish(0x00101010u,0x00201000u);
    // Disjoint page and aliased page both preserve these live entries.
    {
        WorldRetirements miss{0x00300000u,8};
        world.retire(WorldRetirementLookup(miss));
        assert(world.find({1,0x00100010u}) && world.find({1,0x00101010u}));
        WorldRetirements aliased{0x0220000fu,1};
        world.retire(WorldRetirementLookup(aliased));
        assert(world.find({1,0x00100010u}));
    }
    publish(0x00100010u,0x00400000u);
    WorldRetirements old{0x0020000fu,1};
    assert(world.retirement_pages.may_touch(WorldRetirementLookup(old)));
    world.retire(WorldRetirementLookup(old));
    assert(world.find({1,0x00100010u})->second.resource==0x00400000u);
    // A range crosses a page boundary and hits only its actual owner.
    WorldRetirements cross{0x00200fffu,2};
    world.retire(WorldRetirementLookup(cross));
    assert(!world.find({1,0x00101010u}) && world.find({1,0x00100010u}));
    world.clear();
    publish(0x00101010u,UINT32_MAX);
    WorldRetirements upper{UINT32_MAX,4};
    world.retire(WorldRetirementLookup(upper));
    assert(!world.find({1,0x00101010u}));
    std::puts("PASS world publication retirement");
}
