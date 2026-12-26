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

void panorama_camera_switch() {
    initialize(PSMCT32);
    need(g_gpu.world_indirect,"panorama fixture requires the indirect field vertex route");
    Layer layer;layer.x=0;layer.y=64;layer.w=400;layer.h=224;layer.z=400;
    auto item=recipe(layer,PSMCT32,0x5103);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
    mesh->count=4;mesh->topology=scene_source::WorldTopology::fan;
    constexpr std::array<std::array<float,2>,4> corners{{{0,0},{1,0},{1,1},{0,1}}};
    for(unsigned i=0;i<corners.size();++i) {
        const auto [u,v]=corners[i];
        mesh->vertices[i].local={layer.x+u*layer.w,layer.y+v*layer.h,layer.z,1};
        mesh->vertices[i].uv={u,v};
    }
    item.source.geometry=mesh;
    item.source.space=scene_source::WorldSpace::billboard;
    item.source.panorama_edge=scene_source::PanoramaEdge::left;
    WorldInstance node=*queue(item);
    // Use the normal logical aperture and a small physical target.
    node.source.setup[2]=640;node.source.setup[10]=639u<<16;
    node.scissor={0,0,width,height};
    auto target=make_gen(width,height,640,448);
    target->widescreen=true;target->x_scale=.75f;
    const auto &author=node.source.object;
    const auto initial=author.source.camera;
    auto rotated=initial;rotated.sample++;
    // A shear keeps the picture visible but breaks the exact axis-aligned
    // preprojection proof for this same immutable billboard.
    rotated.projection[1][0]=.125f;
    const SampledWorld original{author,author,initial},sheared{author,author,rotated};
    const auto base=internal::world_uniform(node.source,original,*target,*node.mesh);
    need(project_panorama(base,author,initial,*node.mesh).has_value() &&
         !project_panorama(base,author,rotated,*node.mesh).has_value(),"camera enters and leaves the panel proof");
    const auto paint=[&](const WorldInstance &draw,const SampledWorld &sample) {
        const auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*target);
        SceneRenderPass pass;SceneBindings bindings;VisualWorldUploads uploads(g_device,encoder,0);
        need(record_world_instance(encoder,pass,bindings,draw,sample,*target,target->color,target->depth,
              false,draw.program_state(),uploads),"record billboard without replacing the authored instance");
        need(pass.finish() && uploads.finish(),"finish camera-switch regression");
        return read(encoder,target->color,target->depth);
    };
    const auto visible=[](const Pixels &pixels) {
        return std::ranges::count(pixels.color,background)<std::ptrdiff_t(width*height-16);
    };
    const auto first=paint(node,original);
    need(visible(first),"initial projected billboard visibly paints the target");
    const auto &slot=node.preparation(false).prepared_native;
    need(slot && slot->ready && slot->paint.indirect,"first camera retains an indirect material");
    const auto &plan=node.material->plans(false).variants[0];
    std::array<At1VkRenderPipeline,4> panorama{},generic{};
    need(world_pc_pipelines(node,plan,WorldPath::field_panorama,panorama) &&
         world_pc_pipelines(node,plan,WorldPath::field,generic) &&
         slot->paint.pipelines[0]==panorama[0] && generic[0]!=panorama[0],
         "admitted panel actually uses a narrower vertex entry");
    const WorldInstance unprepared=node;
    const auto expected=paint(unprepared,sheared);
    need(visible(expected) && expected!=first,"fresh sheared billboard visibly changes coverage");
    const auto same=[](const Pixels &a,const Pixels &b) {
        return a.color==b.color &&
            std::ranges::equal(std::as_bytes(std::span(a.depth)),std::as_bytes(std::span(b.depth)));
    };
    // Keep the physical scissor open to isolate the panel's own coverage.
    // At 16:9 this fan starts at x=8 on the 64px target. Only a reflected
    // instance can cover x=0, whereas x=16 always belongs to the source.
    const auto scissored=[&](unsigned left,unsigned right,bool opposite=false) {
        WorldInstance draw=node;
        draw.source.setup[SceneRasterState::scissor_x]=(right<<16)|left;
        auto &object=draw.source.object;
        if(opposite) {
            object.panorama_edge=scene_source::PanoramaEdge::right;
            object.anchor[0]=640.f-layer.w;
        }
        return paint(draw,{object,object,object.source.camera});
    };
    constexpr unsigned edge=width*(height/3),body=edge+16;
    need(first.color[edge]!=background && first.color[edge]==first.color[body] &&
         first.depth[edge]>0 && first.depth[edge]==first.depth[body],
         "left panorama must reach the first pixel with its source color and depth");
    need(same(scissored(0,640),first) && same(scissored(0,2047),first),
         "a full scissor beyond the last logical pixel must preserve the panorama");
    for(const auto &partial:{scissored(1,639),scissored(0,638)}) {
        need(partial.color[edge]==background && partial.depth[edge]==0 &&
             partial.color[body]==first.color[body] && partial.depth[body]==first.depth[body],
             "a partial scissor must keep the authored panel without its extension");
    }
    need(same(paint(node,sheared),expected),"retained material falls back when camera no longer proves a panel");
    need(same(paint(node,original),first),"retained material restores the exact projected RGBA and depth");
    // At the other edge the original panel ends at x=56. A clipped
    // aperture must suppress the reflection without losing its source.
    constexpr unsigned end=edge+width-1;
    const auto right=scissored(0,2047,true),clipped=scissored(0,638,true);
    need(right.color[end]==first.color[body] && right.depth[end]==first.depth[body] &&
         clipped.color[end]==background && clipped.depth[end]==0 &&
         clipped.color[end-16]==first.color[body] && clipped.depth[end-16]==first.depth[body],
         "right panorama extends only for a full aperture");
    target->widescreen=false;target->x_scale=1.f;
    const auto classic=scissored(0,639);
    need(classic.color[edge]==first.color[body] && classic.color[edge+39]==first.color[body] &&
         classic.color[edge+40]==background && classic.depth[edge+40]==0,
         "4:3 keeps the authored 400 of 640 logical pixels");
    std::puts("PASS panorama camera changes: indicated vertex entry and exact RGBA8/D32 survive hot/cold switches.");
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
