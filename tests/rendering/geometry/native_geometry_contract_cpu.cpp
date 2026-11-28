#include "at1_geometry.hpp"
#include <cassert>
using namespace ps2::at1_geometry;
namespace {
unsigned retired_ranges{};
unsigned prepared_meshes{};
void persistent_resources() {
    namespace source=ps2::scene_source;
    WorldResources resources;
    std::array<std::uint8_t,16> bytes{};
    unsigned reads=0,decodes=0;
    world_mesh_prepare.store(+[](const source::WorldMeshResource &resource) {
        assert(resource.resource==0x12000 && resource.lifetime && resource.geometry);
        ++prepared_meshes;return true;
    });
    const auto load=[&] {
        return resources.get(0x12000,unsigned(bytes.size()),
            [&] { ++reads;return std::span<const std::uint8_t>(bytes); },
            [&](source::WorldGeometry &mesh,std::span<const std::uint8_t> input) {
                ++decodes;mesh.count=3;mesh.topology=source::WorldTopology::strip;
                mesh.vertices[0].local={float(input[0]),0,0,1};
                mesh.vertices[1].local={1,0,0,1};mesh.vertices[2].local={0,1,0,1};
                return true;
            },0x12000);
    };
    auto first=load();
    assert(first && reads==1 && decodes==1 && prepared_meshes==1);
    const auto lifetime=resources.lifetime(0x12000);
    for(unsigned frame=0;frame<240;++frame)assert(load()==first);
    assert(reads==1 && decodes==1 && prepared_meshes==1);
    resources.written(0x22000,16);assert(load()==first && reads==1);
    resources.written(0x80012000,16); // uncached/cached aliases share dirty history
    assert(load()==first && reads==2 && decodes==1 && prepared_meshes==1);
    bytes[0]=3;resources.written(0x12000,1);
    auto changed=load();
    assert(changed!=first && changed->revision!=first->revision && reads==3 && decodes==2);
    assert(prepared_meshes==2);
    assert(first->vertices[0].local[0]==0 && changed->vertices[0].local[0]==3);
    assert(resources.lifetime(0x12000)==lifetime);
    world_retire.store(+[](std::uint32_t begin,unsigned size) {
        assert((begin==0x11ff8 || begin==0x22000) && size==32);++retired_ranges;
    });
    resources.release(0x22000,32);assert(retired_ranges==1);
    resources.release(0x11ff8,32);assert(retired_ranges==2);
    auto reused=load();
    assert(reused!=changed && resources.lifetime(0x12000)!=lifetime);
    assert(changed->vertices[0].local[0]==3); // retained frame lease survives unload
    const auto before_restore=resources.lifetime(0x12000);
    source::world_epoch.fetch_add(1);
    assert(load()!=reused && resources.lifetime(0x12000)!=before_restore);
    assert(prepared_meshes==4);
    world_retire.store(nullptr);
    world_mesh_prepare.store(nullptr);
}
}
int main(){
    persistent_resources();
}
