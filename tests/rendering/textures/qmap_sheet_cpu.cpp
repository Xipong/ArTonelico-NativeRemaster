#include "native_image_binding.hpp"
#include "display/qmap_sheet.hpp"
#include <iostream>

namespace gpu=ps2::renderer::gpu;
namespace image=gpu::hw::native_image;
namespace scene=ps2::scene_source;

void check(bool value,const char *reason) {
    if(!value)throw std::runtime_error(reason);
}

gpu::hw::SceneWorldDraw tile(image::Registry &registry,unsigned id,unsigned w,unsigned h,
                             float x,float y,float right,float bottom,unsigned base) {
    gpu::hw::SceneWorldDraw draw;
    auto &source=draw.object;
    source.instance=id;source.lifetime=1;source.frame=1;
    source.resource=scene::field_qmap_resource|id;
    source.source.version=scene::qmap_version;source.source.kind=scene::qmap_rectangle;
    source.space=scene::WorldSpace::billboard;
    source.atlas_cell=std::array{0,0,int(w)-1,int(h)-1};
    source.image_source={id*2u,0,0};
    source.palette_source={{id*2u+1,0,0},0,256,0,0,scene::PaletteSource::Order::linear};

    std::vector<std::uint8_t> indices(w*h);
    for(unsigned i=0;i<indices.size();++i) indices[i]=i+1;
    std::array<std::uint32_t,256> entries{};
    for(unsigned i=0;i<indices.size();++i)entries[i+1]=0x80000000u+base+i;
    registry.upload(source.image_source,{w,h,0x13},indices);
    registry.upload(source.palette_source.image,{256,1,0},
                    {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries});
    auto texture=std::make_shared<image::Texture>();
    texture->width=w;texture->height=h;
    texture->images[0]=registry.find(source.image_source);
    texture->palette=registry.load_palette(*registry.find(source.palette_source.image),source.palette_source);
    draw.native_image=texture;

    auto mesh=std::make_shared<scene::WorldGeometry>();
    mesh->topology=scene::WorldTopology::rectangle;mesh->count=2;
    mesh->vertices[0].local={x,y,1};
    mesh->vertices[1].local={right,bottom,1};
    mesh->vertices[1].uv={float(w),float(h)};
    source.geometry=mesh;
    draw.setup[0]=2u|16u|16384u;
    draw.setup[7]=5u<<24;
    return draw;
}
unsigned sample(const gpu::hw::SceneWorldDraw &d,unsigned x,unsigned y) {
    const auto &t=*d.native_image;
    check(t.images[0]->raw_rgba(),"expected a direct-color apron");
    return t.images[0]->sample(y*t.width+x);
}

int main() try {
    image::Registry registry;
    gpu::detail::QmapSheets sheets;
    const auto a=tile(registry,10,2,2,0,0,2,2,10);
    const auto b=tile(registry,11,4,2,2,0,6,2,40);
    const auto c=tile(registry,12,2,3,0,2,2,5,80);
    const auto d=tile(registry,13,4,3,2,2,6,5,120);
    auto first=a;sheets.bind(first,registry);
    check(first.native_image==a.native_image,"cold publication read ahead");
    for(auto q:{b,c,d})sheets.bind(q,registry);
    auto center=a;sheets.bind(center,registry);
    check(center.native_image->width==4 && center.native_image->height==4,"mixed dimensions left an uncorrected 2D sheet joint");
    check(sample(center,3,2)==0x8000002cu && sample(center,2,3)==0x80000051u &&
          sample(center,3,3)==0x80000078u && sample(center,2,2)==0x8000000du,"neighbor apron sampled the wrong corner or changed interior");
    auto diagonal=d;sheets.bind(diagonal,registry);
    check(sample(diagonal,0,0)==0x8000000du && sample(diagonal,3,0)==0x8000002eu &&
          sample(diagonal,0,3)==0x80000055u,"negative-side apron ignored the neighbor's own dimensions");

    gpu::detail::QmapSheets rejected;
    auto bad=tile(registry,14,4,2,2,0,4,2,170);
    rejected.bind(bad,registry);
    auto fresh=a;rejected.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"different texel pitch joined a sheet");
    gpu::detail::QmapSheets partial;
    auto half=tile(registry,15,4,2,2,1,6,3,200);
    partial.bind(half,registry);
    fresh=a;partial.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"partially overlapping edge joined a sheet");
    gpu::detail::QmapSheets lonely_corner;
    auto corner=d;lonely_corner.bind(corner,registry);
    fresh=a;lonely_corner.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"a diagonal alone joined a sheet");
    gpu::detail::QmapSheets separate;
    auto other=b;other.object.anchor[2]=1;separate.bind(other,registry);
    fresh=a;separate.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"foreign layer joined a sheet");
    registry.release_object(b.object.image_source.object);
    center=a;sheets.bind(center,registry);
    check(sample(center,3,2)==0x8000000du,"retired neighbor RGB was reused");
    std::cout<<"PASS mixed QMap source dimensions, both axes, corner, guards and lifetime\n";
} catch(const std::exception &e) {
    std::cerr<<e.what()<<'\n';return 1;
}
