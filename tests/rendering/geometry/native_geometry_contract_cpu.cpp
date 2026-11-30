#include "at1_geometry.hpp"
#include <cassert>
#include "hip_index_fixture.hpp"
using namespace ps2::at1_geometry;
namespace {
unsigned retired_ranges{};
void derived_identities() {
    struct Value {unsigned context{},value{};};
    struct Other {std::uint64_t value{};};
    WorldResources resources;
    constexpr unsigned source=0x18000;
    std::array<std::uint8_t,16> bytes{};bytes[0]=11;bytes[8]=22;
    bool available=true;
    const auto load=[&](unsigned context) {
        return resources.get_object<Value>(source,bytes.size(),
            [&]{return available?std::span<const std::uint8_t>(bytes):std::span<const std::uint8_t>{};},
            [&](Value &out,std::span<const std::uint8_t> input) {
                out={context,input[context==1?0:8]};return true;
            },context);
    };
    const auto first=load(1),second=load(2);
    assert(first&&second&&first->context==1&&second->context==2&&first->value==11&&second->value==22);
    for(unsigned i=0;i<100;++i)assert(load(1)->value==11&&load(2)->value==22);
    const auto other=resources.get_object<Other>(source,bytes.size(),
        [&]{return std::span<const std::uint8_t>(bytes);},
        [](Other &out,std::span<const std::uint8_t>){out.value=0x123456789abcdef0ull;return true;},1);
    assert(other&&other->value==0x123456789abcdef0ull&&load(1)->value==11);
    resources.geometry_ranges<Value>(source,{{source,1}},1);
    resources.geometry_ranges<Value>(source,{{source+8,1}},2);
    bytes[8]=7;resources.written(source+8,1);
    assert(load(1)->value==11&&load(2)->value==7);
    assert(first->value==11&&second->value==22);
    resources.written(source,16);
    assert(load(1)->value==11&&load(2)->value==7);
    const auto lifetime=resources.lifetime(source);
    resources.release(source,16);available=false;
    assert(!load(1)&&!load(2)); // a freed source cannot return a stale derived value
    available=true;bytes[0]=19;bytes[8]=29;
    assert(load(1)->value==19&&load(2)->value==29&&resources.lifetime(source)!=lifetime);
    assert(first->value==11&&second->value==22);
}
void texture_index_modes() {
    namespace hip=ps2::hip_scene;
    constexpr unsigned chunk=0x1000;
    const auto put=[](unsigned at,std::uint32_t value){std::memcpy(hip::PS2_RAM+at,&value,4);};
    // Same bytes/extent, distinct valid record walks: 32+48 versus 48+32.
    put(chunk+16,1);put(chunk+32,4);put(chunk+48,2);
    assert(hip::indexed_texture(chunk,1,true)==chunk+48);
    assert(hip::indexed_texture(chunk,1,false)==chunk+64);
    assert(hip::indexed_texture(chunk,1,true)==chunk+48);
    world_resources.written(chunk,96); // equal bytes retain each own view
    assert(hip::indexed_texture(chunk,1,false)==chunk+64);
    world_resources.clear();
}
void persistent_resources() {
    namespace source=ps2::scene_source;
    WorldResources resources;
    std::array<std::uint8_t,16> bytes{};
    static float prepared_x=-1;
    world_mesh_prepare.store(+[](const source::WorldMeshResource &resource) {
        assert(resource.resource==0x12000&&resource.lifetime&&resource.geometry);
        prepared_x=resource.geometry->vertices[0].local[0];return true;
    });
    const auto load=[&] {
        return resources.get(0x12000,unsigned(bytes.size()),
            [&] {return std::span<const std::uint8_t>(bytes);},
            [&](source::WorldGeometry &mesh,std::span<const std::uint8_t> input) {
                mesh.count=3;mesh.topology=source::WorldTopology::strip;
                mesh.vertices[0].local={float(input[0]),0,0,1};
                mesh.vertices[1].local={1,0,0,1};mesh.vertices[2].local={0,1,0,1};return true;
            },0x12000);
    };
    const auto first=load();assert(first&&prepared_x==0);
    const auto lifetime=resources.lifetime(0x12000);
    for(unsigned frame=0;frame<240;++frame)assert(load()->vertices[0].local[0]==0);
    resources.written(0x22000,16);assert(load()->vertices[0].local[0]==0);
    bytes[0]=3;resources.written(0x80012000,16);
    const auto changed=load();assert(changed&&changed->vertices[0].local[0]==3&&prepared_x==3);
    assert(first->vertices[0].local[0]==0);
    world_retire.store(+[](std::uint32_t begin,unsigned size) {
        assert((begin==0x11ff8||begin==0x22000)&&size==32);++retired_ranges;
    });
    resources.release(0x22000,32);resources.release(0x11ff8,32);
    assert(retired_ranges==2); // both public retire actions reach the downstream owner
    bytes[0]=5;const auto reused=load();
    assert(reused&&reused->vertices[0].local[0]==5&&prepared_x==5&&resources.lifetime(0x12000)!=lifetime);
    assert(changed->vertices[0].local[0]==3);
    const auto before_restore=resources.lifetime(0x12000);
    source::world_epoch.fetch_add(1);bytes[0]=8;
    assert(load()->vertices[0].local[0]==8&&prepared_x==8&&resources.lifetime(0x12000)!=before_restore);
    assert(reused->vertices[0].local[0]==5);
    world_retire.store(nullptr);world_mesh_prepare.store(nullptr);
}
void observed_ranges() {
    namespace registry=ps2::scene_registry_revision;
    constexpr unsigned part=0x49ff0,child=0x4a004,neighbor=0x4a020,next=0x4c000;
    std::array<std::uint8_t,32> data{};
    auto &resources=world_resources;
    const auto load=[&](unsigned address,unsigned offset=0,unsigned size=32) {
        return resources.get_object<unsigned>(address,size,
            [&]{return std::span<const std::uint8_t>(data).subspan(offset,size);},
            [&](unsigned &value,std::span<const std::uint8_t> bytes) {
                value=bytes.front()+(bytes.size()>20?bytes[20]:0);return true;
            });
    };
    const auto original=load(part),child_original=load(child,20,4),neighbor_original=load(neighbor,0,4);
    resources.geometry_ranges<unsigned>(part,{{child,4},{part,4}});
    data[12]=9;registry::written_ram(part+12,1);
    assert(*load(part)==0&&*load(neighbor,0,4)==0);
    registry::written(0x80000000u|part,1);
    assert(*load(part)==0);
    data[20]=7;registry::written_ram(0x49ffc,12);
    assert(*load(part)==7&&*load(child,20,4)==7);
    assert(*original==0&&*child_original==0&&*neighbor_original==0);
    resources.release(child,4);
    assert(!resources.lifetime(part)&&!resources.lifetime(child));
    assert(*load(neighbor,0,4)==0);
    assert(*load(part)==7);
    const auto lifetime=resources.lifetime(part);
    const auto shrunk=load(part,0,8);
    assert(*shrunk==0&&resources.lifetime(part)==lifetime);
    resources.release(child,4);
    assert(*load(part,0,8)==0&&*load(neighbor,0,4)==0);
    const auto old=load(next,0,4);
    data[0]=13;registry::written_ram(next-1,2);
    assert(*load(next,0,4)==13&&*old==0);
    resources.clear();
    assert(!resources.lifetime(part)&&!resources.lifetime(neighbor));
}


}
int main(){
    derived_identities();
    texture_index_modes();
    persistent_resources();
    observed_ranges();
}
