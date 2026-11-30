#include "at1_geometry.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <new>
#include "hip_index_fixture.hpp"
using namespace ps2::at1_geometry;
namespace {
bool count_allocations{};
std::size_t allocations{};
}
[[gnu::noinline]] void *operator new(std::size_t size) {
    if(count_allocations)++allocations;
    if(auto *p=std::malloc(size ? size : 1))return p;
    throw std::bad_alloc();
}
[[gnu::noinline]] void *operator new[](std::size_t size) {return ::operator new(size);}
[[gnu::noinline]] void operator delete(void *p) noexcept {std::free(p);}
[[gnu::noinline]] void operator delete[](void *p) noexcept {std::free(p);}
[[gnu::noinline]] void operator delete(void *p,std::size_t) noexcept {std::free(p);}
[[gnu::noinline]] void operator delete[](void *p,std::size_t) noexcept {std::free(p);}

namespace {
unsigned retired_ranges{};
unsigned prepared_meshes{};
void uv_history_intervals() {
    namespace hip=ps2::hip_scene;
    using Words=hip::UvWords;
    hip::UvHistory history;
    history.reset(true);
    std::array<hip::UvWord,1024> expected{};
    unsigned sequence{};
    const auto write=[&](unsigned at,unsigned count) {
        auto values=std::make_shared<Words>();
        for(unsigned i=0;i<count;++i)values->push_back({++sequence,sequence^0xa5a5a5a5u});
        history.words(at,values);
        for(unsigned i=0;i<count;++i)expected[(at+i)&1023u]=values->at(i);
        // The flat saved representation is independent of the interval
        // implementation and checks every untouched value after each write.
        ps2::state::Writer saved;history.state(saved);
        assert(saved.out.size()==sizeof expected);
        assert(std::memcmp(saved.out.data(),expected.data(),sizeof expected)==0);
    };
    // Disjoint insertion in both directions, exact replacement, middle
    // splits, overlap of several owners, both wrap sides and repeated wraps.
    for(const auto [at,count]:std::array<std::array<unsigned,2>,12>{{
            {300,40},{100,20},{700,100},{310,8},{300,40},{90,230},
            {400,10},{390,400},{1020,16},{1015,11},{0,4},{1018,2070}}})write(at,count);
    std::uint32_t random=0x7f4a7c15u;
    for(unsigned i=0;i<512;++i) {
        random=random*1664525u+1013904223u;
        const auto at=(random>>10)&2047u;
        random=random*1664525u+1013904223u;
        write(at,1+(random>>14)%257);
    }
    ps2::state::Writer saved;history.state(saved);
    hip::UvHistory restored;restored.reset(false);
    ps2::state::Reader reader(saved.out.data(),saved.out.size());restored.state(reader);
    for(unsigned at=0;at<expected.size();++at)
        assert(restored.sample(at,17)->source->literal==expected[at]);

    history.reset(false);
    bool rejected=false;
    try {history.sample(37,1);}catch(const std::runtime_error &){rejected=true;}
    assert(rejected);
    history.literal(37,{12,34},true,0x1234);
    const auto retained=history.sample(37,1);
    assert(retained->source->literal==(hip::UvWord{12,34}) &&
           retained->source->interpolate_literal && retained->source->resource==0x1234);
    history.literal(37,{56,78});
    assert(history.sample(37,2)->source->literal==(hip::UvWord{56,78}) &&
           retained->source->literal==(hip::UvWord{12,34}));
}
void uv_history_outputs() {
    namespace hip=ps2::hip_scene;
    namespace source=ps2::scene_source;
    hip::UvHistory history;history.reset(true);
    auto geometry=std::make_shared<source::WorldGeometry>();
    std::weak_ptr<const source::WorldGeometry> geometry_lifetime=geometry;
    auto output=std::make_shared<hip::UvOutput>();
    output->vertex.geometry=geometry;output->vertex.resource=77;output->vertex.instance=88;
    for(unsigned i=0;i<4;++i)output->headers[i]={i+1,i+5};
    std::weak_ptr<const hip::UvOutput> output_lifetime=output;
    history.output(1018,output,4);
    history.anchor(output);
    assert(history.sample(1019,1)->source->literal==output->headers[1]);
    const auto earlier=history.sample(0,1);
    assert(earlier->source->kind==source::WorldUvExpression::Kind::position && earlier->source->vertex==0);
    auto overwrite=std::make_shared<const hip::UvWords>(5,hip::UvWord{123,456});
    history.words(1021,overwrite); // splits both ranges of the wrapped output
    const auto later=history.sample(2,2);
    assert(later->source->kind==source::WorldUvExpression::Kind::color && later->source->vertex==1 &&
           later->source->geometry==geometry && later->source->resource==77 && later->source->instance==88);
    auto anchor=history.sample(119,2);
    assert(anchor->source->kind==source::WorldUvExpression::Kind::anchor && anchor->source->vertex==0);
    output.reset();geometry.reset();
    assert(!output_lifetime.expired() && !geometry_lifetime.expired());
    history.words(0,std::make_shared<const hip::UvWords>(1024,hip::UvWord{}));
    assert(output_lifetime.expired() && !geometry_lifetime.expired());
    assert(earlier->source->kind==source::WorldUvExpression::Kind::position && earlier->source->geometry);
}
void uv_history_reuses_storage() {
    namespace hip=ps2::hip_scene;
    hip::UvHistory history;history.reset(true);
    const auto first=std::make_shared<const hip::UvWords>(8,hip::UvWord{1,2});
    const auto second=std::make_shared<const hip::UvWords>(8,hip::UvWord{3,4});
    const auto update=[&](unsigned frame) {
        history.words(80,frame&1 ? first : second);
        history.words(200,frame&1 ? second : first);
        history.words(1018,first);
    };
    update(0);update(1);
    allocations=0;count_allocations=true;
    for(unsigned frame=0;frame<1024;++frame)update(frame);
    count_allocations=false;
    std::printf("HiP UV history: %zu allocations for 4096 warmed interval replacements\n",allocations);
    assert(allocations==0);
    assert(history.sample(80,1024)->source->literal==(hip::UvWord{1,2}));
    assert(history.sample(200,1024)->source->literal==(hip::UvWord{3,4}));
    assert(history.sample(0,1024)->source->literal==(hip::UvWord{1,2}));
}
void derived_identities() {
    struct Value {unsigned context{},value{};};
    struct Other {std::uint64_t value{};};
    WorldResources resources;
    constexpr unsigned source=0x18000;
    std::array<std::uint8_t,16> bytes{};
    unsigned decodes=0;
    const auto load=[&](unsigned context) {
        return resources.get_object<Value>(source,bytes.size(),
            [&]{return std::span<const std::uint8_t>(bytes);},
            [&](Value &out,std::span<const std::uint8_t> input) {
                ++decodes;out={context,input[context==1 ? 0 : 8]};return true;
            },context);
    };
    const auto first=load(1),second=load(2);
    assert(first!=second && first->context==1 && second->context==2 && decodes==2);
    assert(load(1)==first && load(2)==second && decodes==2);
    const auto other=resources.get_object<Other>(source,bytes.size(),
        [&]{return std::span<const std::uint8_t>(bytes);},
        [](Other &out,std::span<const std::uint8_t>){out.value=0x123456789abcdef0ull;return true;},1);
    assert(other->value==0x123456789abcdef0ull && load(1)==first);
    resources.geometry_ranges<Value>(source,{{source,1}},1);
    resources.geometry_ranges<Value>(source,{{source+8,1}},2);
    bytes[8]=7;resources.written(source+8,1);
    assert(resources.find_object<Value>(source,1)==first);
    assert(!resources.find_object<Value>(source,2));
    assert(!resources.find_object<Other>(source,1));
    const auto changed=load(2);
    assert(changed!=second && changed->value==7 && first->value==0 && second->value==0);
    assert(load(1)==first && decodes==3);
    resources.written(source,16);
    assert(load(2)==changed && decodes==3);
    const auto lifetime=resources.lifetime(source);
    resources.release(source,16);
    assert(!resources.find_object<Value>(source,1) && !resources.find_object<Other>(source,1));
    assert(load(1)!=first && resources.lifetime(source)!=lifetime && first->context==1);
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
void observed_ranges() {
    namespace registry=ps2::scene_registry_revision;
    using Bytes=std::array<std::uint8_t,32>;
    constexpr unsigned part=0x49ff0, child=0x4a004, neighbor=0x4a020, next=0x4c000;
    Bytes data{};
    auto &resources=world_resources;
    unsigned decodes=0;
    const auto load=[&](unsigned address,unsigned offset=0,unsigned size=32) {
        return resources.get_object<unsigned>(address,size,
            [&] { return std::span<const std::uint8_t>(data).subspan(offset,size); },
            [&](unsigned &value,std::span<const std::uint8_t> bytes) {
                ++decodes;value=bytes.front();return true;
            });
    };
    const auto original=load(part);
    resources.geometry_ranges<unsigned>(part,{{child,4},{part,4}});
    const auto child_original=load(child,20,4);
    const auto neighbor_original=load(neighbor,0,4);

    // A material edit excluded from the enclosing part is not a geometry edit.
    data[12]=9;
    registry::written_ram(part+12,1);
    assert(resources.find_object<unsigned>(part)==original);
    registry::written(0x80000000u|part,1); // same-value write in a tracked range
    assert(!resources.find_object<unsigned>(part));
    assert(load(part)==original && decodes==3);

    // One cross-page write invalidates both the enclosing part and its mesh,
    // including the overlap of that write with the second page.
    data[20]=7;
    registry::written_ram(0x49ffc,12);
    assert(!resources.find_object<unsigned>(part) && !resources.find_object<unsigned>(child));
    assert(load(part)!=original && load(child,20,4)!=child_original && decodes==5);
    resources.release(child,4);
    assert(!resources.lifetime(part) && !resources.lifetime(child));
    assert(resources.find_object<unsigned>(neighbor)==neighbor_original);

    // Shrinking removes the old range, preserving the same-address lifetime.
    const auto wide=load(part);
    const auto lifetime=resources.lifetime(part);
    const auto shrunk=load(part,0,8);
    assert(wide!=shrunk && resources.lifetime(part)==lifetime);
    resources.release(child,4);
    assert(resources.find_object<unsigned>(part)==shrunk);
    assert(resources.find_object<unsigned>(neighbor)==neighbor_original);

    const auto after_page_boundary=load(next,0,4);
    registry::written_ram(next-1,2); // Only the second page is watched.
    assert(!resources.find_object<unsigned>(next));
    assert(load(next,0,4)==after_page_boundary);
    resources.clear();
    assert(!resources.lifetime(part) && !resources.lifetime(neighbor));
}

// An enclosing model part, its child meshes and alternate decoded views may
// overlap in either address order. Compare invalidation with a direct range
// oracle while the ownership index grows, shrinks and loses allocations.
void interval_ownership() {
    WorldResources resources;
    constexpr unsigned base=0x70000;
    std::vector<std::uint8_t> bytes(0x10000);
    struct Lease {
        unsigned at,size,context;
        std::shared_ptr<const unsigned> object;
    };
    std::vector<Lease> leases;
    const auto load=[&](Lease &lease) {
        return resources.get_object<unsigned>(lease.at,lease.size,
            [&] {return std::span<const std::uint8_t>(bytes).first(lease.size);},
            [](unsigned &value,std::span<const std::uint8_t> input) {
                value=input.front();return true;
            },lease.context);
    };
    const auto add=[&](unsigned at,unsigned size,unsigned context=0) {
        leases.push_back({at,size,context,{}});
        auto &lease=leases.back();lease.object=load(lease);
    };
    // Add densely packed children before their long parent. The parent starts
    // on an earlier page and ends after several pages occupied by the children.
    for(unsigned i=0;i<256;++i)add(base+16*i,16*(1+i%5));
    add(base-0x100,0x5000);
    add(base+0x80,0x3800,1);
    add(base+0x3000,32);
    add(base+0x5100,16);

    const auto write=[&](unsigned at,unsigned size,bool alias=false) {
        resources.written(at|(alias ? 0x80000000u : 0u),size);
        for(const auto &lease:leases) {
            const bool overlap=size && at<lease.at+lease.size && lease.at<at+size;
            assert(bool(resources.find_object<unsigned>(lease.at,lease.context))==!overlap);
        }
        // Unchanged bytes keep the same immutable resource after a real write.
        for(auto &lease:leases)assert(load(lease)==lease.object);
    };
    write(base-0x101,1); // exclusive interval end
    write(base-0x100,1,true);
    write(base+0x47ff,0x900);
    write(base+0xfff,2);
    write(base+0x4f00,1); // immediately after the enclosing parent's end
    write(base+0x80,0);
    unsigned random=0x71c9u;
    for(unsigned i=0;i<400;++i) {
        random=random*1664525u+1013904223u;
        const auto at=base-0x200+(random%0x6000);
        random=random*1664525u+1013904223u;
        const auto size=std::array{1u,4u,16u,256u,4096u,8192u}[random%6];
        write(at,size,i%2);
    }

    const auto resize=[&](unsigned at,unsigned context,unsigned size) {
        auto it=std::find_if(leases.begin(),leases.end(),[&](const auto &lease) {
            return lease.at==at && lease.context==context;
        });
        assert(it!=leases.end());
        const auto lifetime=resources.lifetime(at);
        it->size=size;it->object=load(*it);
        assert(resources.lifetime(at)==lifetime);
    };
    // Both same-page growth and a long parent's shrink must refresh later
    // cell membership. The second view still retains the source's union extent.
    resize(base+16*210,0,0x80);
    write(base+16*210+0x70,1);
    resize(base-0x100,0,0x20);
    resize(base+0x80,1,0x10);
    write(base+0x3000,1);
    resize(base+0x80,0,0x5000);
    write(base+0x4fff,1,true);
    resize(base+0x80,0,0x10);
    write(base+0x4fff,1);

    const auto release=[&](unsigned at,unsigned size) {
        std::vector<unsigned> retired;
        for(const auto &lease:leases)
            if(at<lease.at+lease.size && lease.at<at+size)retired.push_back(lease.at);
        resources.release(at,size);
        std::erase_if(leases,[&](const auto &lease) {
            if(std::find(retired.begin(),retired.end(),lease.at)==retired.end())return false;
            assert(!resources.lifetime(lease.at));return true;
        });
    };
    release(base+0x800,0x800);
    write(base+0x700,0x1500);
    release(base+0x80,1);
    add(base+0x80,0x3800);
    write(base+0x3000,32);
    resources.clear();
    add(base+0x90,32);
    resources.written(base+0x90,1);
    assert(!resources.find_object<unsigned>(base+0x90));
}

}
int main(){
    uv_history_intervals();
    uv_history_outputs();
    uv_history_reuses_storage();
    derived_identities();
    texture_index_modes();
    persistent_resources();
    observed_ranges();
    interval_ownership();
}
