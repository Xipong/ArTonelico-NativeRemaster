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
        world.admit(key,world.find(key)).resource=resource;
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
    std::puts("PASS world publication retirement");
}
