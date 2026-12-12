// Geometry and authored effects use the same source receiver as the material
// oracle. Expected coverage and D32 depth are computed from the input scene.
namespace pc_geometry_test {
using namespace pc_material_test;

template<class Expected>
void check(const Pixels &pixels,Expected expected,const char *label) {
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto [rgba,z]=expected(x+.5f,y+.5f);
        const auto at=y*width+x;
        bool matches=std::abs(pixels.depth[at]-z/16777216.f)<=1.f/16777216.f;
        for(unsigned c=0;c<4;++c)
            matches &= std::abs(int((pixels.color[at]>>(8*c))&255u)-int((rgba>>(8*c))&255u))<=int(c!=3);
        if(!matches) {
            std::cerr<<label<<" pixel "<<x<<','<<y<<" got="<<std::hex<<pixels.color[at]
                <<" expected="<<rgba<<std::dec<<" depth="<<pixels.depth[at]<<" expected="<<z/16777216.f<<'\n';
            throw std::runtime_error("native geometry differs from independent coverage and depth");
        }
    }
}

auto motion_target() {
    auto staging=make_gen(width,height,width,height);
    LOp opening{};opening.picture_layout=0x504347;
    opening.motion_clear=std::array<std::uint8_t,4>{
        background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
    motion_begin_native(*staging,opening);
    staging->motion->native->picture=1;
    return staging;
}

void floor_clips() {
    initialize(PSMCT32);
    Layer layer;layer.x=4;layer.y=4;layer.w=48;layer.h=24;layer.z=400;
    auto source=recipe(layer,PSMCT32,0x5101);
    source.source.tint=layer.color; // floor color belongs to the source instance
    const auto fan=[&](Recipe &item) {
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        mesh->count=4;mesh->topology=scene_source::WorldTopology::fan;
        constexpr std::array<std::array<float,2>,4> corners{{{0,0},{1,0},{1,1},{0,1}}};
        for(unsigned i=0;i<corners.size();++i) {
            const auto [u,v]=corners[i];auto &vertex=mesh->vertices[i];
            vertex.local={item.layer.x+u*item.layer.w,item.layer.y+v*item.layer.h,item.layer.z,1};
            vertex.uv={u,v};vertex.rgba=0x80808080u;
        }
        item.source.geometry=std::move(mesh);
    };
    fan(source);
    source.source.floor_plane_count=2;
    source.source.floor_planes[0]={1,0,0,-24};
    source.source.floor_planes[1]={0,1,0,-12};
    std::vector<Recipe> recipes{source};
    Layer clipped=layer;clipped.x=24;clipped.w=28;clipped.y=12;clipped.h=16;
    oracle(render(recipes),std::span(&clipped,1),PSMCT32,"two-plane floor clip");

    // The diagonal plane passes through two existing corners. Neither
    // endpoint should be emitted a second time as an interpolated crossing.
    initialize(PSMCT32);
    source.source.floor_plane_count=1;
    source.source.floor_planes[0]={1,2,0,-60};
    {
        const auto diagonal=queue(source);
        const auto encoder=encode();
        const auto triangle=read(encoder,SC.target().gen->color,SC.target().gen->depth);
        need(diagonal->mesh->floor_clip && diagonal->mesh->floor_clip->count==3,
             "floor plane through authored corners must emit one triangle");
        check(triangle,[&](float x,float y) {
            const bool inside=x>=4 && x<52 && y>=4 && y<28 && x+2*y>=60;
            return std::pair{inside ? layer.color : background,inside ? layer.z : 0.f};
        },"floor crossing through both authored endpoints");
    }

    initialize(PSMCT32);
    layer.x=4;layer.w=32;layer.image=at1_tim2_transfer::kNativeSourceBit|0x5043471000ull;
    layer.texels={0x80472513u,0x80245983u,0x80624125u,0x80172d51u};
    auto moving=recipe(layer,PSMCT32,0x5102);fan(moving);
    moving.source.model[3][0]=4;
    moving.source.floor_plane_count=1;
    moving.source.floor_planes[0]={1,1,0,31.5f};
    const auto left=queue(moving);submit(encode());
    moving.source.frame=2;moving.source.source.camera.sample=2;
    moving.source.floor_planes[0][3]=-80;
    const auto right=queue(moving);submit(encode());
    auto staging=motion_target();
    auto &frame=*staging->motion->native;
    frame.actions={OwnedScene::World{left}};
    auto next=frame;next.picture=2;next.actions={OwnedScene::World{right}};
    const auto output=::at1::vulkan_scene::VisualTarget::retain({0x504347,width,height},0x504347,
        staging->color,staging->depth,0xffffffu);
    need(bool(output),"retain clipped floor motion target");
    const auto sample=[&](VisualFixturePhase phase,float distance) {
        const auto encoder=at1VkBeginEncoding(g_device);
        need(fixture_record(frame,next,phase,encoder,*output),"sample authored floor clipping channels");
        const auto pixels=read(encoder,output->color(),output->depth());
        check(pixels,[&](float x,float y) {
            const bool inside=x>=8 && x<40 && y>=4 && y<28 && x+y>=distance;
            return std::pair{inside?shade(layer,x-4,y):background,inside?layer.z:0.f};
        },"interpolated textured floor clip");
    };
    sample({1,2},24.25f); // transformed quad becomes a pentagon
    sample({1,1},80); // no corner survives
    sample({1,2},24.25f); // empty intermediate output must not poison reuse
    std::puts("PASS native floor: two source planes, transformed textured pentagon, sampled empty endpoint and midpoint reuse preserve RGBA/D32.");
}

void authored_depth() {
    namespace author=::at1::effect_author;
    for(auto blend:{author::Material::Blend::source_over,author::Material::Blend::source_over_replace_alpha}) {
        initialize(PSMCT32);
        Layer bottom;bottom.z=100;bottom.color=0x80472513u;
        Layer top=bottom;top.z=150;top.color=0x80952d17u;
        auto source0=recipe(bottom,PSMCT32,0x5201),source1=recipe(top,PSMCT32,0x5202);
        const auto base=queue(source0);const auto probe=queue(source1);submit(encode());
        auto staging=motion_target();auto &frame=*staging->motion->native;
        const auto append=[&](const std::shared_ptr<const WorldInstance> &node) {

            frame.actions.emplace_back(node);
        };
        append(base);
        const auto white=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{255,255,255,255}}});
        author::Group effect;effect.surfaces={{{0,0,width,height}}};
        effect.images={{1,author::Image::Rgba{white},1,false}};
        const auto quad=[&](int left,int right,std::optional<author::Scissor> clip={}) {
            const auto vertex=[](int x,int y,int u,int v) {return author::SpriteVertex{16*x,16*y,200,u,v};};
            effect.passes.emplace_back(author::ImageQuad{0,1,
                {vertex(left,8,0,0),vertex(right,8,16,0),vertex(left,40,0,16),vertex(right,40,16,16)},
                {{1,0,0,1},blend,{},true},clip});
        };
        quad(16,44,author::Scissor{16,8,31,39});
        quad(32,44); // resumes full scissor after the clipped batch
        auto authored=visual_effect_renderer().prepare(effect,
            {staging->color,staging->depth,nullptr,width,height,0xffffffu},{0,255,255});
        need(bool(authored),"prepare authored depth writer");
        frame.actions.emplace_back(OwnedScene::Authored{{},std::move(authored)});
        append(probe);
        const auto output=::at1::vulkan_scene::VisualTarget::retain({0x504347,width,height},0x504347,
            staging->color,staging->depth,0xffffffu);
        need(bool(output),"retain mixed authored and World target");
        const auto encoder=at1VkBeginEncoding(g_device);
        need(frame.record_at(0,encoder,*output),"sample mixed authored and World scene");
        check(read(encoder,output->color(),output->depth()),[&](float x,float y) {
            if(x>=16 && x<44 && y>=8 && y<40)return std::pair{0xff0000ffu,200.f};
            if(x>=top.x && x<top.x+top.w && y>=top.y && y<top.y+top.h)return std::pair{top.color,top.z};
            return std::pair{background,0.f};
        },"authored depth precedes World consumer");
    }
    std::puts("PASS native depth: authored quads preserve scissor transitions and occlude the subsequent World layer using attachment depth.");
}
} // namespace pc_geometry_test
