#include "at1_geometry.hpp"
#include "native_viewport_clip.hpp"
#include "native_shape_record.hpp"
#include <cassert>
#include <limits>
#include <vector>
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
    Draw d{};d.header={0x0c,0x12345000000999ull,.75f,world|atlas_cell,4,unsigned(Family::qmap),{0,0,15,15}};
    d.vertices[0]={-2000,-1900,100,0x80604020,0,0,1,255};
    d.vertices[1]={1000,-1900,101,0x80604020,256,0,1,255};
    d.vertices[2]={-2000,900,102,0x80604020,0,256,1,63};
    d.vertices[3]={1000,900,103,0x80604020,256,256,1,63};
    Wire wire{};const auto n=encode(d,wire);assert(n==qwords(4));
    assert(envelope(std::uint64_t(get(wire,0))|(std::uint64_t(get(wire,1))<<32),
        std::uint64_t(get(wire,2))|(std::uint64_t(get(wire,3))<<32)));
    assert(!envelope(tag_base|4,tag_regs));assert(!envelope(tag_base|5,tag_regs^16));
    Pending p{};
    for(unsigned i=0;i<n-1;++i){
        assert(append(p,i,n-1,std::span(wire).subspan((i+1)*16,16))==(i==n-2));
        if(i==2){Pending saved=p;p={};p=saved;} // owned fragment state survives a copy
    }
    assert(p.draw.vertices[0].x==-2000 && p.draw.vertices[3].z==103);
    assert(p.draw.header.cell.right==15 && p.draw.header.tex0==d.header.tex0);
    std::vector<Shape> list;assert(shapes(p.draw,[&](Shape s){list.push_back(s);}));
    assert(list.size()==2 && list[1].vertices[0].z==102 && list[1].vertices[1].z==101 && list[1].vertices[2].z==103);
    assert(!append(p,1,n-1,std::span(wire).subspan(32,16)) && !p.complete);
    // Invalid count and non-finite attributes must not publish partial work.
    put(wire,4+5,max_vertices+1);
    for(unsigned i=0;i<n-1;++i)assert(!append(p,i,n-1,std::span(wire).subspan((i+1)*16,16)));
    d.vertices[0].x=std::numeric_limits<float>::infinity();assert(!encode(d,wire));
    for(double scale:{1.,5./6,.75,4./7}){
        auto r=viewport::aperture(640,448,scale);
        Shape s{3,3,{{{-3.8e11f,440,12345,0x800000ff,0,0,1,255},
            {5.4e9f,440,12345,0x800000ff,1,0,1,255},{320,421,12345,0x800000ff,0,1,1,255}}}};
        auto poly=viewport::triangle(s,r);assert(poly.count>=3);
        double lo=1e20,hi=-1e20;
        for(unsigned i=0;i<poly.count;++i){
            auto v=poly.vertices[i];assert(v.x>=r.left && v.x<=r.right && v.y>=r.top && v.y<=r.bottom);
            assert(v.z==12345 && v.r==255);lo=std::min(lo,v.x);hi=std::max(hi,v.x);
        }
        assert(lo==r.left && hi==r.right);
    }
    Shape s{3,3,{{{-1,1,1,0,0,0,1,0},{1,1,3,0,2,0,3,2},{1,3,5,0xff123456,2,2,5,4}}}};
    // The raster ABI receives signed fractional positions and UV/STQ
    // directly, without 16-bit wrapping or subpixel integer conversion.
    Shape signed_tri{0x0b,3,{{{-106.125f,20.25f,900,0x80604020,1.25f,2.5f,.5f,63},
        {25.0625f,20.25f,1200,0x80706050,3.75f,5.25f,.75f,127},
        {0.25f,80.5f,500,0x80908070,7.5f,9.25f,1.25f,255}}}};
    std::uint32_t rec[28]{};int box[4]{};
    assert(raster::make_record(signed_tri,rec,box,1,639u<<16,447u<<16,false,true));
    assert(std::bit_cast<float>(rec[4])==-106.125f && std::bit_cast<float>(rec[5])==20.25f);
    assert(std::bit_cast<float>(rec[15])==1.25f && std::bit_cast<float>(rec[17])==.5f);
    assert(rec[12]==0x80604020 && rec[11]==0xff7f3f && rec[24]==900);
    assert(std::bit_cast<float>(rec[25])==300 && std::bit_cast<float>(rec[26])==-400);
    assert(box[0]==0 && box[1]==21 && box[2]==25 && box[3]==80);
    signed_tri.vertices[0].x=-3.8e11f;
    assert(!raster::make_record(signed_tri,rec,box,1,639u<<16,447u<<16,false,true));
    auto p2=viewport::triangle(s,{0,0,2,4});assert(p2.count==4);
    for(unsigned i=0;i<p2.count;++i)assert(p2.vertices[i].r==0x56 && p2.vertices[i].a==255);
}
