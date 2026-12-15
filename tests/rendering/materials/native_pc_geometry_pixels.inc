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
    staging->motion->picture=1;
    return staging;
}

void widescreen_floor() {
    SceneWorldDraw draw;
    auto &source=draw.object;
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    source.geometry=geometry;
    source.space=scene_source::WorldSpace::world;
    source.floor_plane_count=1;
    source.floor_planes[0]={1,0,0,1200};
    geometry->count=4;
    geometry->topology=scene_source::WorldTopology::fan;
    constexpr float tiles=2046.f/254.f;
    for(unsigned i=0;i<4;++i) {
        auto &v=geometry->vertices[i];
        const bool right=i==1 || i==2;
        v.local={right ? 1024.f : -1024.f,i<2 ? 0.f : 0.00009f,i<2 ? 768.f : 512.f,1.f};
        v.uv={right ? tiles : 0.f,i<2 ? 0.f : 1.f};
        v.q=1.f;
    }
    draw.setup[SceneRasterState::draw_flags]=SceneRasterState::texturing;
    live::WorldMesh mesh;
    mesh.source=geometry;
    mesh.unit_w=true;
    mesh.bounds[0][0]=-1024;
    mesh.bounds[1][0]=1024;
    mesh.bounds[0][2]=512;mesh.bounds[1][2]=768;
    live::Gen target;
    target.logical_w=640;target.logical_h=448;target.w=2560;target.h=1440;
    const auto sample=[&](float scale) {
        target.widescreen=scale<1.f;target.x_scale=scale;
        return internal::world_uniform(draw,{source,source,source.source.camera},target,mesh);
    };
    for(float scale:{1.f,.75f,4.f/7.f,1.f}) {
        const auto state=sample(scale);
        need(std::abs(state.model[0][0]*scale-1.f)<1e-6f,"tiled floor stops inside the wide viewport");
        need(state.floor_info[0]==unsigned(scale<1.f),"floor clipping used the unextended bounds");
        for(float x:{-1024.f,0.f,512.f,1024.f}) {
            const float u=(x/state.model[0][0]+1024.f)*tiles/2048.f;
            need(std::abs(u*state.uv_transform[0]+state.uv_transform[2]-(x+1024.f)*tiles/2048.f)<2e-6f,
                 "extending the floor shifted the original texture");
        }
    }
    // Subdivision must not change the surface or make adjacent bands
    // disagree about the width. Keep both original endpoints intact.
    const auto corners=geometry->vertices;
    for(unsigned n=5;n<=scene_source::floor_corner_capacity;++n) {
        geometry->count=n;
        for(unsigned i=0;i<=n-3;++i) {
            const float t=float(i)/float(n-3);
            auto &v=geometry->vertices[i];
            v=corners[0];
            v.local[0]=std::lerp(-1024.f,1024.f,t);
            v.uv[0]=tiles*t;
        }
        geometry->vertices[n-2]=corners[2];
        geometry->vertices[n-1]=corners[3];
        const auto band=sample(.75f);
        need(band.model[0][0]>1.f && band.floor_info[0]==1,"subdivision shortened the tiled floor");
        geometry->vertices[1].uv[0]+=.25f;
        need(sample(.75f).model==source.model,"nonlinear floor UVs extended");
    }
    geometry->vertices=corners;geometry->count=4;
    draw.setup[SceneRasterState::test_blend_sample_modes]=1u<<24;
    need(sample(.75f).model==source.model,"clamped floor extended");
    draw.setup[SceneRasterState::test_blend_sample_modes]=0;
    geometry->vertices[1].uv[0]=geometry->vertices[2].uv[0]=1.f;
    need(sample(.75f).model==source.model,"single tile extended");
    // Rotated texture, mirrored V, shifted origin and a different fan start.
    for(unsigned i=0;i<4;++i) {
        auto &v=geometry->vertices[i];
        v.local[0]+=128.f;
        v.uv={v.uv[1],5.f-4.f*v.uv[0]};
    }
    std::rotate(geometry->vertices.begin(),geometry->vertices.begin()+1,geometry->vertices.begin()+4);
    mesh.bounds[0][0]+=128.f;mesh.bounds[1][0]+=128.f;
    draw.setup[SceneRasterState::test_blend_sample_modes]=1u<<24;
    const auto rotated=sample(.75f);
    need(std::abs(rotated.model[0][0]*128.f+rotated.model[3][0]-128.f)<1e-4f &&
         std::abs(rotated.uv_transform[1]*3.f+rotated.uv_transform[3]-3.f)<1e-6f &&
         rotated.uv_transform[1]>1.f && rotated.uv_transform[0]==1.f,"rotated floor phase");
    draw.setup[SceneRasterState::test_blend_sample_modes]=1u<<26;
    need(sample(.75f).model==source.model,"clamped vertical coordinate extended");
    std::cout<<"PASS tiled floor retains texture phase and clips against expanded bounds\n";
}

void floor_clips() {
    widescreen_floor();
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
    auto &frame=*staging->motion;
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

void fogged_additive_depth() {
    // The control sets FBA, which can affect the unused physical alpha
    // channel only. This forces destination composition without changing RGB.
    const auto render=[](bool control) {
        initialize(PSMCT24);
        std::array<std::uint32_t,4> texels{0xa0f9d37bu,0xefec9c31u,0xfeff8049u,0x20c3f89cu};
        constexpr std::uint64_t source_image=at1_tim2_transfer::kNativeSourceBit|0x53464f47ull;
        gpu::publish_image({{source_image,0,0},2,2,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(texels.data()),sizeof(texels)}});
        auto material=gpu::state(0,PSMCT24,width,height);
        material.prim=3u|8u|16u|32u|64u;
        material.texa=(1u<<15)|128u;
        material.fogcol=0xda815bu;
        auto &z=material.ctx[0];
        z.zbuf=1u<<24;z.test=(1u<<16)|(1u<<17);
        z.tex0=(1ull<<14)|(1ull<<26)|(1ull<<30)|(1ull<<34);
        z.tex1=(1u<<5)|(1u<<6);
        z.alpha=0x48;z.fba=unsigned(control);
        const auto source_setup=gpu::compiled_material(material,material.prim).setup;
        auto image=gpu::bind_native_image(source_setup.data(),0,{source_image,0,0});
        need(bool(image),"bind decoded gradient-fog source");
        const auto origin=gpu::make_sprite({4,5,47,35},0x00efffcdu);
        std::array<Vertex,3> vertices{origin[0],origin[1],origin[1]};
        vertices[1].y=vertices[0].y;vertices[2].x=vertices[0].x;
        for(unsigned i=0;i<vertices.size();++i) {
            auto &v=vertices[i];v.s=i==1 ? .9f : .1f;v.t=i==2 ? .9f : .1f;
            v.q=1.f+i*.125f;v.z=260u+i*90u;v.a=220u+i*7u;v.f=161u+i*43u;
        }
        gpu::queue_vertices(material,vertices,0,std::move(image));
        const auto draw=std::ranges::find_if(LV.ops|std::ranges::views::reverse,[](const LOp &op) {
            return op.kind==LOp::Draw && op.run.has_value();
        });
        need(draw!=(LV.ops|std::ranges::views::reverse).end(),"authored Screen triangle reached native admission");
        const auto &run=LV.runs[*draw->run];
        const auto &v=LV.vertices[run.first_vertex];
        const auto *setup=LV.setups.data()+std::size_t(v.si&0x3fffffffu)*kHwSetup;
        need(run.look.zwrite && run.look.sloped_depth && setup[raster_word::attachment]==(control?0u:3u),
             "control takes destination composition; eligible depth triangle uses attachment add");
        const bool copy=std::ranges::any_of(LV.ops,[](const LOp &op) {
            return op.destination_snapshot && op.copy_color;
        });
        need(copy==control,"only the old destination route records an RGB snapshot");
        const auto encoder=encode();
        return read_exact_planes(encoder,*SC.target().gen);
    };
    const auto old=render(true),optimized=render(false);
    need(old==optimized,"byte-fog attachment add preserves RGBA8/R32/D32 bit for bit");
    need(std::ranges::any_of(optimized.color,[](unsigned rgb) {return (rgb&255u)==255u ||
            ((rgb>>8)&255u)==255u || ((rgb>>16)&255u)==255u;}) &&
         std::ranges::any_of(optimized.depth,[](float z){return z>0.f;}),"fixture covers saturation and depth writes");
    std::puts("PASS fogged CT24 addition: remove RGB copy and preserve exact color and both depth planes.");
}

void authored_depth() {
    namespace author=::at1::effect_author;
    for(auto blend:{author::Material::Blend::source_over,author::Material::Blend::source_over_replace_alpha}) {
        initialize(PSMCT32);
        Layer bottom;bottom.z=100;bottom.color=0x80472513u;
        Layer top=bottom;top.z=150;top.color=0x80952d17u;
        auto source0=recipe(bottom,PSMCT32,0x5201),source1=recipe(top,PSMCT32,0x5202);
        const auto base=queue(source0);const auto probe=queue(source1);submit(encode());
        auto staging=motion_target();auto &frame=*staging->motion;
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
        frame.actions.emplace_back(OwnedScene::Authored{std::move(authored)});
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
