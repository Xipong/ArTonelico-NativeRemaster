#include "native_display_fixture.hpp"
#include "render/gpu/scene/internal.hpp"
#include "at1_effect_geometry.hpp"
#include "vulkan_offscreen.hpp"
#include <iostream>
#include <numeric>
#include "native_effect_raster_checks.inc"

namespace ps2::renderer {
std::uint64_t render_source_frame() noexcept {return 1;}
std::uint64_t input_source_frame() noexcept {return 1;}
}
namespace ps2::renderer::gpu {
namespace {
using namespace hw;
using namespace hw::live;
using namespace ps2::screen_source;
constexpr unsigned w=64,h=48;
constexpr std::int64_t tick=scene_source::nominal_tick_ns;
constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
void need(bool value,const char *why) {if(!value)throw std::runtime_error(why);}

Draw source(std::uint64_t frame,float left,std::uint64_t owner=0x77,float top=8,float stretch=0,std::uint32_t tint=0x806040c0u,unsigned depth_offset=0,std::int64_t period=tick,float homogeneous_w=1.f,bool zero_depth=false) {
    Draw draw;draw.frame=frame;draw.topology=scene_source::WorldTopology::triangles;draw.count=3;draw.smooth=true;
    const std::array<std::array<float,2>,3> points{{{left,top},{left+12+stretch,top},{left,top+16}}};
    EffectGeometry geometry;geometry.owner=owner;geometry.lifetime=1;geometry.time={1,std::int64_t(frame-1)*period};geometry.projector=identity;
    for(unsigned i=0;i<3;++i) {
        draw.vertices[i]={unsigned(points[i][0]*16),unsigned(points[i][1]*16),zero_depth ? 0u : 400u+100u*i+depth_offset,tint};
        geometry.positions[i]={points[i][0]*homogeneous_w,points[i][1]*homogeneous_w,
            float(draw.vertices[i].z)*homogeneous_w,homogeneous_w};
    }
    publish_effect_geometry(draw,std::move(geometry));return draw;
}

std::shared_ptr<OwnedScene> admit_many(std::span<const Draw> draws,bool motion,bool keep_scene=false,bool background=false,
                                 unsigned material=0,unsigned origin_x=0) {
    if(!keep_scene)scene_reset(true);
    scene_extent(w,h,w,h);
    const auto first_run=LV.runs.size();
    State state{};state.colclamp=1;state.prim=3|8;
    auto &c=state.ctx[0];c.frame=1ull<<16;c.zbuf=0x01000080u;
    c.xyoffset=origin_x;
    c.test=0x30000;c.scissor=(std::uint64_t(w-1)<<16)|(std::uint64_t(h-1)<<48);
    if(material==1) {state.prim|=64;c.alpha=0x44;}
    if(material==2)c.test|=1u|(5u<<1)|(64u<<4)|(3u<<12); // GREATER, RGB_ONLY
    if(material==3)c.test|=1u|(2u<<1)|(64u<<4)|(2u<<12); // LESS, ZB_ONLY
    if(material==4) {c.frame|=std::uint64_t(PSMCT24)<<24;c.zbuf|=1ull<<32;c.test=0;}
    if(material==5) {
        c.frame|=std::uint64_t(PSMCT24)<<24;c.zbuf=0x0a000080u;
        state.prim=3|64;c.alpha=0x44u|(128ull<<32);
        c.test=0x50000u|(1u<<12)|(64u<<4)|(5u<<1)|1u;
    }
    if(material==6) {c.zbuf|=1ull<<32;c.test=0;}
    c.native_width=w;c.native_height=h;c.native_color=0xf501;c.native_depth=0xf502;
    const unsigned depth_format=material==5 ? PSMZ16S : PSMZ24;
    const unsigned color_format=(material==4 || material==5) ? PSMCT24 : PSMCT32;
    scene_surface_bindings({SceneSurfaceBinding{c.native_color,c.native_depth,color_format,depth_format,w,h},{}});
    SceneBatch target{};target.width=w;target.height=h;target.color_format=color_format;target.depth_format=depth_format;
    target.color_resource=c.native_color;target.depth_resource=c.native_depth;target.initialize_surfaces=true;
    scene_display_target(target);
    const auto convert=[](const Draw &draw) {
        std::array<renderer::Vertex,3> vertices{};
        for(unsigned i=0;i<3;++i) {
            const auto &v=draw.vertices[i];auto &out=vertices[i];
            out.x=v.x;out.y=v.y;out.z=v.z;out.r=v.rgba;out.g=v.rgba>>8;out.b=v.rgba>>16;out.a=v.rgba>>24;
            out.s=v.s;out.t=v.t;out.q=v.q;out.u=v.u;out.v=v.v;out.f=v.fog;
        }
        return vertices;
    };
    ++renderer::g_setup_generation;
    if(background) {
        auto fixed=convert(draws.front());
        for(unsigned i=0;i<3;++i) {
            fixed[i].x=16*(45+(i==1 ? 12 : 0));fixed[i].y=16*(28+(i==2 ? 12 : 0));
            fixed[i].r=30;fixed[i].g=180;fixed[i].b=60;fixed[i].a=128;
            if(material && material!=4) {fixed[i].x=i==1 ? 16*w : 0;fixed[i].y=i==2 ? 16*h : 0;fixed[i].z=100;}
        }
        gpu::draw(state,fixed.data(),3,{},0,nullptr,Projection::scene);
    }
    for(const auto &draw:draws) {
        auto vertices=convert(draw);
        gpu::draw(state,vertices.data(),3,{},0,nullptr,Projection::scene,motion ? draw.effect_geometry : nullptr);
    }
    flush_all();
    auto scene=std::make_shared<OwnedScene>();scene->device=g_device;scene->continuity=1;
    scene->width=scene->logical_w=w;scene->height=scene->logical_h=h;scene->projection=1;scene->scale=1;
    for(const auto &run:std::span(LV.runs).subspan(first_run)) {
        const auto si=LV.vertices[run.first_vertex].si&0x3fffffffu;
        const auto *setup=LV.setups.data()+std::size_t(si)*kHwSetup;
        OwnedScene::Draw captured{run,si,{},false,run.look.native_compose && !setup[35]};
        scene->hold_draw(captured,setup,std::span(LV.vertices).subspan(run.first_vertex,run.vertices));
    }
    if(motion || draws.size()==1)
        need(scene->actions.size()==draws.size()+unsigned(background),"owned effect draws from production source admission");
    return scene;
}

std::shared_ptr<OwnedScene> admit(const Draw &draw,bool motion,bool keep_scene=false,bool background=false,
                                 unsigned material=0,unsigned origin_x=0) {
    return admit_many(std::span(&draw,1),motion,keep_scene,background,material,origin_x);
}

struct Rendered {
    std::vector<std::uint32_t> pixels;
    std::shared_ptr<Gen> bank;
    ::at1::vulkan_scene::VisualTarget::Lease target;
};
Rendered render(const std::shared_ptr<OwnedScene> &scene,std::int64_t time,OwnedScene::RasterStats *stats=nullptr,
                const ::at1::vulkan_scene::VisualScene::Sample *observation=nullptr);
void record_into(Rendered &result,const std::shared_ptr<OwnedScene> &scene,std::int64_t time,
                 const OwnedScene *prior,OwnedScene::RasterStats *stats=nullptr,
                 const ::at1::vulkan_scene::VisualScene::Sample *observation=nullptr);

scene_source::Camera camera(std::int64_t time,unsigned sample,float eye_x) {
    scene_source::Camera c;c.identity=11;c.generation=12;c.sample=sample;c.time={1,time};
    c.axes={scene_source::Vector{1,0,0,0},scene_source::Vector{0,1,0,0},scene_source::Vector{0,0,1,0}};
    c.eye={eye_x,0,0,1};c.bias_zoom={0,0,1,0};
    c.view=scene_camera::view_from_pose(c.axes,c.eye,c.bias_zoom);c.projection=identity;
    return c;
}

void camera_pixels() {
    auto draw=source(1,28,0x88);
    const auto first=camera(0,1,0),last=camera(tick,2,12);
    auto visual=std::make_shared<scene_source::VisualWorldState>();visual->time=last.time;
    visual->camera=std::make_shared<const visual_state::CameraCurve>(first,last,false);
    EffectGeometry key=*draw.effect_geometry;key.owner=key.lifetime=0;key.curve.reset();key.updates.reset();
    key.camera=visual;key.source_camera=first;
    publish_effect_geometry(draw,std::move(key));
    const auto scene=admit(draw,true);
    std::array<Rendered,3> samples;
    for(unsigned i=0;i<3;++i)samples[i]=render(scene,i*tick/2);
    const auto recorded=scene->recorded_sample(*samples[1].target,tick/2);
    need(recorded.camera && recorded.camera->identity==first.identity &&
         std::abs(recorded.camera->world_to_screen[12]+6.f)<.001f,
         "effect-only scene reports the same sampled camera that produced its pixels");
    for(unsigned i=0;i<3;++i) {
        auto reference=draw;
        for(auto &v:reference.vertices)v.x-=16*6*i;
        need(samples[i].pixels==render(admit(reference,false),0).pixels,"shared camera produces independently projected effect RGBA and depth");
    }
}

void projection_cut_holds_flash_pixels() {
    // The effect author stays registered across the shot and retains all
    // of its resources. Only the camera's clip chart changes at tick.
    const std::uint64_t owner=0x791u;
    const auto lifetime=effect_lifetime::begin(owner);
    auto previous=camera(0,1,0),next=camera(tick,2,0);
    next.projection[3][0]=16;
    auto visual=std::make_shared<scene_source::VisualWorldState>();
    visual->time=next.time;
    visual->camera=std::make_shared<const visual_state::CameraCurve>(previous,next,false);
    auto first=source(1,10,0,8,0,0x40202020u),last=source(2,30,0,8,0,0x80808080u);
    const auto publish=[&](Draw &draw,const scene_source::Camera &shot) {
        auto key=*draw.effect_geometry;
        key.owner=owner;key.lifetime=lifetime;
        key.camera=visual;key.source_camera=shot;key.projector=shot.projection;
        publish_effect_geometry(draw,std::move(key));
    };
    publish(first,previous);
    // Keep an immutable first recording around while the next camera and
    // effect key become visible to its live channels.
    auto tape=admit(first,true,false,true);
    const auto expected=render(tape,0).pixels;
    for(unsigned i=0;i<last.count;++i)last.vertices[i].x+=16*16;
    publish(last,next);
    const auto middle=render(tape,tick/2).pixels;
    const auto changed=std::inner_product(expected.begin(),expected.end(),middle.begin(),std::size_t(0),
        std::plus<>{},std::not_equal_to<>{});
    std::cout << "Projection cut midpoint differing RGBA/D32 words: " << changed << '\n';
    need(middle==expected && render(tape,tick-1).pixels==expected,
        "an upcoming shot changes neither the current flash coverage nor its tint");
    const auto step=render(admit(last,true,false,true),tick).pixels;
    need(step!=expected && step==render(admit(last,false,false,true),tick).pixels,
        "the new shot appears at the authored sample with exact pixels and depth");
}

void changing_attributes_and_static_buffers() {
    auto first=source(1,8,0x99),last=source(2,32,0x99);
    const auto a=admit(first,true,false,true);a->prepare_source();
    const auto b=admit(last,true,true,true);b->prepare_source();
    need(a->held_vertices.size()==3 && a->geometry->source_vertices.size()==3 && a->geometry->vertices,
        "only the background triangle occupies static storage in a mixed scene");
    need(a->geometry==b->geometry,"effect motion shares the complete static geometry and setup plan across source frames");
    need(a->geometry->vertices==b->geometry->vertices && a->geometry->setups==b->geometry->setups,
        "no static vertex/setup upload for a changed effect endpoint");
    const auto actual=render(b,tick/2);
    auto reference=first;for(auto &v:reference.vertices)v.x+=16*12;
    need(actual.pixels==render(admit(reference,false,false,true),0).pixels,"compact effect buffer preserves neighboring static geometry");

    auto fixed=std::make_shared<OwnedScene>();fixed->capture_fixed(*a);
    const auto fixed_pixels=render(fixed,tick/2).pixels;
    need(fixed_pixels==render(admit(first,false,false,true),0).pixels,
        "fixed physical scene retains its exact authored effect endpoint");

    first=source(1,16,0xaa);last=source(2,16,0xaa);
    auto from=*first.effect_geometry,to=*last.effect_geometry;
    for(unsigned i=0;i<3;++i) {
        first.vertices[i].rgba=0x20202020;last.vertices[i].rgba=0x60606060;
    }
    publish_effect_geometry(first,std::move(from));publish_effect_geometry(last,std::move(to));
    const auto middle=render(admit(first,true),tick/2);
    reference=first;for(auto &v:reference.vertices)v.rgba=0x40404040;
    need(middle.pixels==render(admit(reference,false),0).pixels,"stationary fading effect preserves exact geometry and samples its color");
}

void retained_screen_geometry() {
    // Keep distinct publications alive, as a delayed output/source reader
    // does. All have the same topology and setup but different vertex bytes.
    const auto make=[](unsigned i) {
        auto draw=source(1,8,0xcac4);
        for(auto &vertex:draw.vertices)vertex.rgba=0x80000000u|((i+1)*0x10201u&0xffffffu);
        return draw;
    };
    std::vector<std::shared_ptr<OwnedScene>> retained;
    retained.reserve(1056);
    for(unsigned i=0;i<1056;++i) {
        auto scene=admit(make(i),false,i!=0,true);
        scene->prepare_source();
        retained.push_back(std::move(scene));
    }
    need(LV.visual_geometry.size()<=1024,"optional geometry lookup is bounded independently of live source readers");
    const auto oldest=render(retained.front(),0).pixels;
    const auto recent=render(retained.back(),0).pixels;
    need(oldest!=recent,"retained Screen publications have distinct visible operands");
    auto returning=admit(make(128),false,true,true);
    returning->prepare_source();
    need(returning->geometry==retained[128]->geometry,"a returning nonrecent Screen tape reuses its exact immutable storage");
    need(render(returning,0).pixels==render(retained[128],0).pixels,
        "indexed Screen admission preserves old and new RGBA/D32");

    auto changed=make(128);
    ++changed.vertices[0].rgba;
    auto replacement=admit(changed,false,true,true);
    replacement->prepare_source();
    need(replacement->geometry!=returning->geometry,"one changed vertex cannot alias the retained geometry");
    // Expiration and lookup eviction release only weak entries. Readers
    // still own their original ranges after history reset and new admission.
    scene_reset(true);
    auto cold=admit(make(128),false,true,true);cold->prepare_source();
    need(cold->geometry!=returning->geometry,"a new history does not inherit stale admission entries");
    need(render(retained.front(),0).pixels==oldest && render(retained.back(),0).pixels==recent &&
         render(cold,0).pixels==render(returning,0).pixels,
         "history eviction and reset preserve every delayed Screen reader");
}

void unchanged_effect_upload() {
    const auto first=source(1,8,0x901),last=source(2,8,0x901);
    const auto scene=admit(first,true,false,true);
    const auto before=render(scene,0);
    need(scene->effect_upload && scene->effect_upload->pages.front().buffer,"retain the compiled effect vertex allocation");
    const auto buffer=scene->effect_upload->pages.front().buffer;
    // A different output target forces real raster recording. A different
    // visual time does not imply different vertices of this stationary effect.
    const auto middle=render(scene,tick/2);
    need(scene->effect_upload->pages.front().buffer==buffer && middle.pixels==before.pixels,
        "an unchanged sampled effect records RGBA/D32 without another vertex upload");
    const auto next=source(3,32,0x901);
    const auto changed=render(scene,3*tick/2);
    need(scene->effect_upload->pages.front().buffer!=buffer && changed.pixels!=middle.pixels,
        "new effect coefficients invalidate the upload even for an old retained scene");
    const auto replacement=scene->effect_upload->pages.front().buffer;
    need(render(scene,3*tick/2).pixels==changed.pixels && scene->effect_upload->pages.front().buffer==replacement,
        "changed effect upload is immutable and reusable on the next output");
}

void compatible_effect_batch() {
    // Overlap the primitives so merging must preserve primitive order and
    // cannot get away with a spatial sort. The ordinary source compiler is
    // the independent reference, with no dynamic upload page.
    std::vector<Draw> first,last;
    for(unsigned i=0;i<6;++i) {
        auto a=source(1,8.f+float(i),0x1100+i);
        auto b=source(2,20.f+float(i),0x1100+i);
        auto from=*a.effect_geometry,to=*b.effect_geometry;
        for(auto &v:a.vertices)v.rgba=0x80000000u|((30u+i*31u)<<8)|120u;
        for(auto &v:b.vertices)v.rgba=0x80000000u|((30u+i*31u)<<8)|120u;
        publish_effect_geometry(a,std::move(from));publish_effect_geometry(b,std::move(to));
        first.push_back(std::move(a));last.push_back(std::move(b));
    }
    const auto scene=admit_many(first,true,false,false,6);
    OwnedScene::RasterStats stats{};
    const auto actual=render(scene,tick/2,&stats);
    need(stats.joined==first.size()-1 && stats.draws==1,
        "compatible ordered native effects use one ordinary Screen draw");
    for(auto &draw:first)for(auto &v:draw.vertices)v.x+=16*6;
    need(actual.pixels==render(admit_many(first,false,false,false,6),0).pixels,
        "batched native effect pages preserve overlapping RGBA and depth");
}

void gpu_translation_reuses_endpoint() {
    // Translation in both axes, including a negative component. A new
    // output time changes actual pixels but must not upload another page.
    constexpr std::int64_t interval=4000000; // exact quarter phases, not rounded nominal tick
    const auto first=source(1,32,0x1300,8,0,0x806040c0u,0,interval),
        last=source(2,8,0x1300,20,0,0x806040c0u,0,interval);
    const auto scene=admit(first,true,false,false,6);
    OwnedScene::RasterStats initial{};
    const auto a=render(scene,0,&initial);
    need(initial.effect_translated_shapes==1 && scene->effect_upload->pages.front().buffer,
        "eligible direct native triangle selects the certified GPU translation");
    const auto page=scene->effect_upload->pages.front();
    for(unsigned i=1;i<=4;++i) {
        OwnedScene::RasterStats stats{};
        const auto actual=render(scene,interval*i/4,&stats);
        need(scene->effect_upload->pages.front()==page && stats.effect_upload_bytes==0 &&
             stats.effect_translated_shapes==1,"visual motion reuses endpoint vertices with zero new vertex bytes");
        auto reference=first;
        for(auto &v:reference.vertices) {v.x-=16*6*i;v.y+=16*3*i;}
        need(actual.pixels!=a.pixels && actual.pixels==render(admit(reference,false,false,false,6),0).pixels,
            "translated GPU sample matches independently authored RGBA/D32");
    }
    // A deformation is not a common shift. It must take the general path.
    const auto changed=source(3,8,0x1300,20,4,0x806040c0u,20,interval);
    OwnedScene::RasterStats fallback{};
    const auto deformed=render(scene,2*interval,&fallback);
    need(fallback.effect_translated_shapes==0 && fallback.effect_morphed_shapes==0 && fallback.effect_upload_bytes>0 &&
         deformed.pixels==render(admit(changed,false,false,false,6),0).pixels,
         "deforming triangle keeps the full numerical sampling path");
}

void gpu_morph_reuses_key_pair() {
    constexpr std::int64_t interval=4000000;
    const auto first=source(1,8,0x1301,8,0,0x20202020u,0,interval);
    const auto last=source(2,20,0x1301,12,8,0x60606060u,0,interval);
    const auto scene=admit(first,true,false,false,6);
    OwnedScene::RasterStats initial{};
    const auto start=render(scene,0,&initial);
    need(initial.effect_morphed_shapes==1 && initial.effect_upload_bytes==3*sizeof(EffectMorphVertex),
        "deforming and fading triangle uploads its exact key pair once");
    const auto page=scene->effect_upload->pages.front();
    for(unsigned i=1;i<=4;++i) {
        OwnedScene::RasterStats stats{};
        const auto actual=render(scene,interval*i/4,&stats);
        need(scene->effect_upload->pages.front()==page && stats.effect_morphed_shapes==1 &&
             stats.effect_upload_bytes==0,"deformation and color changes update only the draw phase");
        auto reference=first;
        for(unsigned j=0;j<3;++j) {
            auto &vertex=reference.vertices[j];
            vertex.x+=16*(3*i+(j==1 ? 2*i : 0));
            vertex.y+=16*i;
            vertex.rgba=0x20202020u+0x10101010u*i;
        }
        need(actual.pixels!=start.pixels && actual.pixels==render(admit(reference,false,false,false,6),0).pixels,
            "GPU morph preserves independent exact RGBA and depth at each selected time");
    }
}

void gpu_perspective_reuses_homogeneous_keys() {
    constexpr std::int64_t interval=4000000;
    const auto first=source(1,8,0x1302,8,0,0x806040c0u,0,interval,1.f,true);
    const auto last=source(2,22,0x1302,11,8,0x806040c0u,0,interval,2.f,true);
    const auto scene=admit(first,true,false,false,6);
    OwnedScene::RasterStats initial{};
    const auto start=render(scene,0,&initial);
    need(initial.effect_perspective_shapes==1 && initial.effect_upload_bytes==3*sizeof(EffectPerspectiveVertex),
        "changing W selects one resident rational key pair");
    const auto page=scene->effect_upload->pages.front();
    for(unsigned i=1;i<=4;++i) {
        OwnedScene::RasterStats stats{};
        const auto actual=render(scene,interval*i/4,&stats);
        need(scene->effect_upload->pages.front()==page && stats.effect_perspective_shapes==1 &&
             !stats.effect_upload_bytes,"perspective motion changes phase without a new vertex upload");
        auto reference=first;
        const double t=double(i)/4.,q=1./(1.+t);
        for(unsigned j=0;j<3;++j) {
            reference.vertices[j].x=std::uint32_t(std::trunc((double(first.vertices[j].x)*(1.-t)+double(last.vertices[j].x)*2.*t)*q));
            reference.vertices[j].y=std::uint32_t(std::trunc((double(first.vertices[j].y)*(1.-t)+double(last.vertices[j].y)*2.*t)*q));
        }
        need(actual.pixels!=start.pixels && actual.pixels==render(admit(reference,false,false,false,6),0).pixels,
            "rational GPU sample agrees with independently projected RGBA/D32");
    }
}

void gpu_camera_uploads_only_visible_pages() {
    constexpr std::int64_t duration=4000000;
    const auto a=camera(0,1,0),b=camera(duration,2,64);
    auto state=std::make_shared<scene_source::VisualWorldState>();
    state->time=b.time;state->camera=std::make_shared<const visual_state::CameraCurve>(a,b,false);
    std::vector<Draw> draws;
    for(unsigned i=0;i<2;++i) {
        auto draw=source(1,96.f+float(i),0,8,0,0x806040c0u+i*0x00102000u);
        auto key=*draw.effect_geometry;
        key.camera=state;key.source_camera=a;key.owner=key.lifetime=0;
        publish_effect_geometry(draw,std::move(key));draws.push_back(std::move(draw));
    }
    const auto scene=admit_many(draws,true,false,false,6);
    const bool resident=g_gpu.effect_projection_module!=nullptr;
    const auto reference=[&](unsigned shift) {
        auto expected=draws;
        for(auto &draw:expected)for(auto &vertex:draw.vertices)vertex.x-=16*shift;
        return render(admit_many(expected,false,false,false,6),0).pixels;
    };
    OwnedScene::RasterStats hidden_stats{};
    const auto hidden=render(scene,duration/4,&hidden_stats);
    const auto empty_page=scene->effect_upload->pages.front();
    need(hidden.pixels==reference(16),"offscreen effect camera agrees with independent source geometry");
    need(!hidden_stats.effect_upload_bytes && !hidden_stats.effect_upload_pages &&
         !empty_page.buffer && hidden_stats.effect_culled==draws.size(),
         "a first offscreen effect page retains receipts without vertex upload");
    need(std::ranges::all_of(*scene->effect_upload->inputs,[](const auto &entry){return !entry.vertices;}),
         "the deferred camera page explicitly has no resident vertex ranges");
    if(resident)need(hidden_stats.effect_camera_shapes==draws.size(),"offscreen camera keeps its admitted numerical receipt");

    OwnedScene::RasterStats visible_stats{};
    const auto visible=render(scene,3*duration/4,&visible_stats);
    const auto full_page=scene->effect_upload->pages.front();
    const auto visible_reference=reference(48);
    need(visible.pixels!=hidden.pixels && visible.pixels==visible_reference,
         "a later visible camera cannot reuse an empty vertex page");
    need(full_page!=empty_page && full_page.buffer && visible_stats.effect_upload_pages==1 &&
         visible_stats.effect_upload_bytes==draws.size()*3*(resident ? sizeof(EffectCameraVertex) : sizeof(Vtx)) &&
         visible_stats.draws==1 && visible_stats.joined==draws.size()-1,
         "first visibility publishes one complete ordered effect page");

    OwnedScene::RasterStats hidden_again_stats{};
    need(render(scene,duration/4,&hidden_again_stats).pixels==hidden.pixels &&
         !hidden_again_stats.effect_upload_bytes && !hidden_again_stats.draws,
         "returning offscreen performs no effect vertex upload or raster draw");
    if(resident)need(scene->effect_upload->pages.front()==full_page,
         "an already resident camera page remains reusable outside the viewport");
    OwnedScene::RasterStats returned_stats{};
    need(render(scene,3*duration/4,&returned_stats).pixels==visible_reference,
         "the retained source can return to visibility after an offscreen output");
    if(resident)need(!returned_stats.effect_upload_bytes && scene->effect_upload->pages.front()==full_page,
         "visible camera reentry consumes the same resident vertex ranges");
    const auto read_retained=[](const Rendered &image) {
        const auto encoder=at1VkBeginEncoding(g_device);
        const vulkan_test::Readback output(g_device,w*h*8);
        vulkan_test::copy_to_buffer(encoder,image.bank->color,output.get(),{w,h,1},{0,w*4,h});
        vulkan_test::copy_to_buffer(encoder,image.bank->depth,output.get(),{w,h,1},{w*h*4,w*4,h},At1VkTextureAspect_DepthOnly);
        const auto submission=vulkan_test::submit_commands(g_device,encoder);
        at1VkEncoderRelease(encoder);hw::scene_submitted();
        std::vector<std::uint32_t> pixels(w*h*2);
        need(output.read(pixels.size()*4,pixels.data(),submission),"read an older offscreen/visible effect target");
        return pixels;
    };
    need(read_retained(hidden)==hidden.pixels && read_retained(visible)==visible.pixels && !empty_page.buffer,
         "later visibility never mutates old targets or their empty page receipt");
}

void gpu_camera_retains_local_vertices() {
    // Camera motion and perspective W vary independently from the authored
    // local points. The draw group should use one shared projector, not
    // repeated host projection or three new vertices per presentation.
    const auto a=camera(0,1,0),b=camera(4000000,2,8);
    auto state=std::make_shared<scene_source::VisualWorldState>();
    state->time=b.time;
    state->camera=std::make_shared<const visual_state::CameraCurve>(a,b,false);
    std::vector<Draw> draws;
    for(unsigned i=0;i<4;++i) {
        auto draw=source(1,20.f+float(i),0);
        auto key=*draw.effect_geometry;
        key.camera=state;key.source_camera=a;key.owner=key.lifetime=0;
        publish_effect_geometry(draw,std::move(key));
        draws.push_back(std::move(draw));
    }
    const auto scene=admit_many(draws,true,false,false,6);
    OwnedScene::RasterStats first_stats{};
    const auto first=render(scene,1000000,&first_stats);
    const bool resident=g_gpu.effect_projection_module!=nullptr;
    if(resident)need(first_stats.effect_camera_shapes==draws.size() && first_stats.effect_camera_groups==1 &&
         first_stats.effect_camera_bytes==sizeof(EffectCameraUniform),
         "moving camera admits a compatible group with one shared matrix");
    else need(first_stats.effect_camera_shapes==0,"portable camera retains the host projection route");
    const auto page=scene->effect_upload->pages.front();
    need(scene->reuse_recording(*scene,*first.target,1000000).has_value(),
        "resident camera recording reuses identical shader inputs");
    for(std::int64_t time:{2000000,3000000,4000000}) {
        OwnedScene::RasterStats stats{};
        const auto actual=render(scene,time,&stats);
        if(resident)need(scene->effect_upload->pages.front()==page && !stats.effect_upload_bytes &&
             stats.effect_camera_shapes==draws.size() && stats.effect_camera_bytes==sizeof(EffectCameraUniform),
             "a new camera sample retains local vertices and uploads only the shared matrix");
        else need(stats.effect_camera_shapes==0,"portable camera continues through the host projection route");
        auto expected=draws;
        for(auto &draw:expected) {
            const auto sample=sample_effect(*draw.effect_geometry,time);
            draw.vertices=sample.vertices;
        }
        need(actual.pixels!=first.pixels && actual.pixels==render(admit_many(expected,false,false,false,6),0).pixels,
            "resident camera projection agrees with canonical host projection in RGBA/D32");
    }
}

void gpu_camera_retains_moving_keys() {
    constexpr std::int64_t duration=4000000;
    const auto a=camera(0,1,0),b=camera(duration,2,6);
    auto state=std::make_shared<scene_source::VisualWorldState>();
    state->time=b.time;state->camera=std::make_shared<const visual_state::CameraCurve>(a,b,false);
    std::vector<Draw> first,last;
    for(unsigned i=0;i<4;++i) {
        auto x=source(1,20.f+float(i),0x1400+i,8,0,0x40506070u,0,duration,1.f,true);
        auto y=source(2,26.f+float(i),0x1400+i,12,4,0x90a0b0c0u,0,duration,2.f,true);
        // Publish the actual camera-bound key pair once, with its source
        // lifetime and matching authored local points.
        auto from=*x.effect_geometry,to=*y.effect_geometry;
        from.owner=to.owner=0x1500+i;
        from.camera=to.camera=state;from.source_camera=to.source_camera=a;
        publish_effect_geometry(x,std::move(from));publish_effect_geometry(y,std::move(to));
        first.push_back(std::move(x));last.push_back(std::move(y));
    }
    const auto scene=admit_many(first,true,false,false,6);
    OwnedScene::RasterStats initial{};
    const auto start=render(scene,1234567,&initial);
    const bool resident=g_gpu.effect_projection_module!=nullptr;
    if(resident)need(initial.effect_camera_shapes==first.size() && initial.effect_camera_groups==1,
        "moving local key pairs share a resident camera projection group");
    else need(initial.effect_camera_shapes==0,"portable moving keys retain the host projection route");
    const auto page=scene->effect_upload->pages.front();
    for(std::int64_t time:{2345678,3456789,4000000}) {
        OwnedScene::RasterStats stats{};
        const auto actual=render(scene,time,&stats);
        if(resident)need(scene->effect_upload->pages.front()==page && !stats.effect_upload_bytes &&
             stats.effect_camera_shapes==first.size() && stats.effect_camera_bytes==sizeof(EffectCameraUniform),
             "non-dyadic local motion and a moving camera retain both source keys");
        else need(stats.effect_camera_shapes==0,"portable moving keys continue through the host projection route");
        auto expected=first;
        for(auto &draw:expected)draw.vertices=sample_effect(*draw.effect_geometry,time).vertices;
        need(actual.pixels!=start.pixels && actual.pixels==render(admit_many(expected,false,false,false,6),0).pixels,
            "resident moving geometry and camera match the canonical host sample");
    }
}

void gpu_camera_retains_mixed_keys() {
    constexpr std::int64_t duration=4000000;
    const auto a=camera(0,1,0),b=camera(duration,2,6);
    auto state=std::make_shared<scene_source::VisualWorldState>();
    state->time=b.time;state->camera=std::make_shared<const visual_state::CameraCurve>(a,b,false);
    for(bool paired_first:{false,true}) {
        std::vector<Draw> first;
        const auto append=[&](unsigned i,bool moving,std::int64_t key_duration) {
            const auto owner=0x1600u+unsigned(paired_first)*4u+i;
            const auto x=20.f+float(i);
            auto from=source(1,x,0,8,0,0x40506070u,0,key_duration,1.f,true);
            auto to=source(2,x+(moving ? 6.f : 0.f),0,moving ? 12.f : 8.f,
                moving ? 4.f : 0.f,moving ? 0x90a0b0c0u : 0x40506070u,0,key_duration,moving ? 2.f : 1.f,true);
            auto before=*from.effect_geometry,after=*to.effect_geometry;
            before.owner=after.owner=owner;
            before.camera=after.camera=state;before.source_camera=after.source_camera=a;
            publish_effect_geometry(from,std::move(before));publish_effect_geometry(to,std::move(after));
            first.push_back(std::move(from));
        };
        for(unsigned i=0;i<2;++i)append(i,(i==0)==paired_first,duration);
        const auto scene=admit_many(first,true,false,false,6);
        std::optional<OwnedScene::EffectUpload::Page> page;
        for(std::int64_t time:{0,1234567,2345678,4000000}) {
            OwnedScene::RasterStats stats{};
            const auto actual=render(scene,time,&stats);
            if(g_gpu.effect_projection_module && time) {
                need(stats.effect_camera_shapes==first.size() && stats.effect_camera_groups==1 &&
                     stats.effect_camera_bytes==sizeof(EffectCameraUniform) && stats.draws==1,
                    "stationary and moving keys share one resident camera group in either order");
                if(page)need(scene->effect_upload->pages.front()==page && !stats.effect_upload_bytes,
                    "mixed camera group keeps both local keys through the closing endpoint");
                else {
                    page=scene->effect_upload->pages.front();
                    need(stats.effect_upload_bytes==first.size()*3*sizeof(EffectCameraVertex),
                        "mixed camera group uploads its resident keys once");
                }
            } else need(stats.effect_camera_shapes==0,"mixed keys preserve authored or portable projection");
            need(scene->reuse_recording(*scene,*actual.target,time).has_value(),
                "mixed camera group reuses the exact selected output");
            auto expected=first;
            for(auto &draw:expected)draw.vertices=sample_effect(*draw.effect_geometry,time).vertices;
            need(actual.pixels==render(admit_many(expected,false,false,false,6),0).pixels,
                "mixed resident camera keys match independently host-projected RGBA/D32");
        }
        // Two moving intervals with different phases still need distinct
        // parameters. Preserve the whole-run fallback for that case.
        append(2,true,2*duration);
        const auto different=admit_many(first,true,false,false,6);
        OwnedScene::RasterStats fallback{};
        constexpr std::int64_t time=1234567;
        const auto actual=render(different,time,&fallback);
        need(fallback.effect_camera_shapes==0,"different moving phases reject one shared camera parameter");
        auto expected=first;
        for(auto &draw:expected)draw.vertices=sample_effect(*draw.effect_geometry,time).vertices;
        need(actual.pixels==render(admit_many(expected,false,false,false,6),0).pixels,
            "different moving phases retain exact host-projected RGBA/D32");
    }
}

void segmented_effect_upload() {
    // All but the last effect keep the same selected vertices at the next
    // source publication. The last effect moves outside the first page.
    constexpr auto count=OwnedScene::EffectUpload::page_shapes+1;
    std::vector<Draw> first,last;
    for(unsigned i=0;i<count;++i) {
        first.push_back(source(1,8,0x1000+i));
        last.push_back(source(2,i+1==count ? 32.f : 8.f,0x1000+i));
    }
    const auto a=admit_many(first,true);
    OwnedScene::RasterStats initial{};
    const auto before=render(a,0,&initial);
    need(a->effect_upload && a->effect_upload->pages.size()==2 && initial.effect_upload_pages==2,
        "a long effect roster occupies two immutable pages");
    const auto first_page=a->effect_upload->pages[0];
    const auto last_page=a->effect_upload->pages[1];

    const auto b=admit_many(last,true,true);
    OwnedScene::RasterStats changed{};
    const auto after=render(b,tick,&changed);
    need(a->geometry==b->geometry,"source publication shares the unchanged static raster plan");
    need(b->effect_upload->pages[0]==first_page && b->effect_upload->pages[1]!=last_page &&
        changed.effect_upload_pages==1 && changed.effect_reused_pages==1 &&
        changed.effect_upload_bytes==3*sizeof(Vtx),
        "only the page containing changed effect vertices is compiled and uploaded on the next source tick");
    need(before.pixels!=after.pixels && after.pixels==render(admit_many(last,false),0).pixels,
        "page reuse across different native effect owners preserves ordered RGBA and depth");
    need(render(a,0).pixels==before.pixels,"older retained scenes still own their exact effect pages");
}

void sampled_effect_footprints() {
    const auto first=source(1,8,0x902),last=source(2,32,0x902);
    // Material 1 reads destination color. Other renderer routes may choose
    // a local attachment instead of copying; neither needs a full scissor.
    const auto scene=admit(first,true,false,false,1);
    OwnedScene::RasterStats stats{};
    const auto actual=render(scene,tick/2,&stats);
    need(scene->effect_upload && scene->effect_upload->inputs->size()==1,"selected effect footprint exists");
    const auto box=scene->effect_upload->inputs->front().bounds;
    need(box.x==19 && box.y==7 && box.w==14 && box.h==18,
        "moving triangle uses its sampled physical bounds plus raster apron");
    need(stats.copy_bytes[1]<std::uint64_t(w)*h*4 &&
         stats.copy_bytes[2]<std::uint64_t(w)*h*4,
         "small moving effect never forces a whole-chart destination copy");
    auto reference=first;for(auto &v:reference.vertices)v.x+=16*12;
    need(actual.pixels==render(admit(reference,false,false,false,1),0).pixels,
        "sampled copy footprint preserves exact RGBA and depth");

    const auto outside=source(1,96,0x903);
    const auto hidden=admit(outside,true);
    OwnedScene::RasterStats hidden_stats{};
    const auto absent=render(hidden,0,&hidden_stats);
    need(hidden->effect_upload && !hidden->effect_upload->inputs->front().bounds.area() &&
         hidden_stats.draws==0,"fully outside sampled effect emits no raster draw");
    const auto visible=source(2,16,0x903);
    const auto enters=render(hidden,tick);
    need(enters.pixels!=absent.pixels && enters.pixels==render(admit(visible,false),0).pixels,
        "culling the current sample never discards the effect's later publication");
}

void sampled_effect_ordered_field() {
    // Use the exact CT24 / Z16S / GEQUAL / FB_ONLY family implemented by
    // Field, with alpha below and above its reference and overlapping
    // triangles. Compare against independently authored ordinary Screen
    // recording, not another call to the dynamic sampler.
    std::vector<Draw> first,last;
    for(unsigned i=0;i<4;++i) {
        auto a=source(1,8.f+float(i),0x1200+i);
        auto b=source(2,20.f+float(i),0x1200+i);
        auto from=*a.effect_geometry,to=*b.effect_geometry;
        for(unsigned v=0;v<3;++v) {
            const auto rgba=((i%2 ? 96u : 32u)<<24)|((20u+i*40u)<<8)|100u;
            a.vertices[v].rgba=b.vertices[v].rgba=rgba;
            a.vertices[v].z=b.vertices[v].z=400u+100u*v+30u*i;
            from.positions[v][2]=to.positions[v][2]=float(a.vertices[v].z);
        }
        publish_effect_geometry(a,std::move(from));publish_effect_geometry(b,std::move(to));
        first.push_back(std::move(a));last.push_back(std::move(b));
    }
    const auto scene=admit_many(first,true,false,false,5);
    OwnedScene::RasterStats actual_stats{};
    const auto actual=render(scene,tick/2,&actual_stats);
    for(auto &draw:first)for(auto &v:draw.vertices)v.x+=16*6;
    // Keep the portable snapshot control available even on a device with
    // ordered Interlock. Restore pipeline handles before other fixtures.
    struct RestoreField {
        At1VkRenderPipeline ordered=g_gpu.field_ordered,gather=g_gpu.field_gather;
        ~RestoreField(){g_gpu.field_ordered=ordered;g_gpu.field_gather=gather;}
    } restore;
    g_gpu.field_ordered=nullptr;g_gpu.field_gather=nullptr;
    const auto expected=render(admit_many(first,false,false,false,5),0);
    need(actual.pixels==expected.pixels,"sampled Field material matches ordered Screen RGBA/D32");
    if(restore.ordered && (at1VkTextureGetUsage(actual.bank->color)&At1VkTextureUsage_StorageBinding))
        need(actual_stats.effect_ordered_shapes==first.size(),"native effect triangles use the active ordered Field route");
    else std::cout<<"SKIP native effect Interlock route: no active ordered pipeline/storage target\n";
}

void sampled_effect_damage() {
    // Record a timestamp for which no next coefficient is published yet.
    // The later coefficient can change that *same* timestamp; the previous
    // image must be repaired from its actual receipt, not sampled again.
    const auto first=source(1,8,0x904);
    const auto scene=admit(first,true,false,true,4);
    auto output=render(scene,tick/2);
    need(scene->geometry->pixel_local_screen,"ordinary CT24 effect participates in pixel-local repair");
    const auto original=output.pixels;
    const auto last=source(2,32,0x904);
    OwnedScene::RasterStats repair{};
    record_into(output,scene,tick/2,scene.get(),&repair);
    need(repair.damage_pixels>0 && repair.damage_pixels<std::uint64_t(w)*h/2 &&
         output.pixels!=original,"new coefficients at the previous timestamp repair only old and new footprints");
    const auto changed=scene->changed_bounds(*output.target);
    need(changed && (*changed)[0]==7 && (*changed)[1]==7 && (*changed)[2]==26 && (*changed)[3]==18,
        "damage receipt includes the pixels of the actual previous effect and the selected midpoint");
    const auto repaired=output.pixels;
    need(repaired==render(scene,tick/2).pixels,"partial effect repair matches full RGBA/D32 recording");
    auto reference=first;for(auto &v:reference.vertices)v.x+=16*12;
    need(repaired==render(admit(reference,false,false,true,4),0).pixels,
        "partial effect repair agrees with independently authored geometry");
}

void clipped_endpoint() {
    const auto first=source(1,72,0xbb),last=source(2,24,0xbb);
    const auto scene=admit(first,true);
    const auto at_source=render(scene,0),middle=render(scene,tick/2),at_end=render(scene,tick);
    need(at_source.pixels!=middle.pixels && middle.pixels!=at_end.pixels,"an offscreen endpoint retains later visible camera-space geometry");
    auto reference=last;for(auto &v:reference.vertices)v.x+=16*24;
    need(middle.pixels==render(admit(reference,false),0).pixels,"scissor rejection does not discard an intermediate visible effect");
}

void changing_alpha_materials() {
    for(unsigned material=1;material<=3;++material) {
        auto first=source(1,8,0xcc+material),last=source(2,32,0xcc+material);
        auto from=*first.effect_geometry,to=*last.effect_geometry;
        for(unsigned i=0;i<3;++i) {
            first.vertices[i].rgba=0x806040c0;last.vertices[i].rgba=0x006040c0;
        }
        publish_effect_geometry(first,std::move(from));publish_effect_geometry(last,std::move(to));
        const auto scene=admit(first,true,false,true,material);
        std::array<Rendered,3> samples;
        for(unsigned i=0;i<3;++i)samples[i]=render(scene,i*tick/2);
        for(unsigned i=0;i<3;++i) {
            auto reference=first;
            for(auto &v:reference.vertices) {v.x+=16*12*i;v.rgba=(v.rgba&0xffffffu)|((128u-64u*i)<<24);}
            need(samples[i].pixels==render(admit(reference,false,false,true,material),0).pixels,
                "moving alpha preserves original blending, conditional color and conditional depth pixels");
        }
    }
}

void effect_recipe_identity() {
    const auto first=source(1,8,0xdd),last=source(2,32,0xdd);
    const auto a=admit(first,true);a->prepare_source();
    const auto b=admit(first,true,true,false,0,16);b->prepare_source();
    need(a->geometry!=b->geometry && a->static_content_key!=b->static_content_key,
        "effect compiler origin remains a content operand without static vertices");
    for (const auto &scene:{a,b})
        need(scene->held_vertices.empty() && scene->geometry->source_vertices.empty() &&
            !scene->geometry->vertices && scene->geometry->setups && scene->geometry->view,
            "effect-only scenes keep setup and view without a static vertex allocation");
    const auto left=render(a,tick/2),right=render(b,tick/2);
    need(left.pixels!=right.pixels,"different effect coordinate origins produce different pixels");
    const auto left_key=a->recorded_sample(*left.target,tick/2).content;
    const auto right_key=b->recorded_sample(*right.target,tick/2).content;
    need(left_key!=right_key,"different effect compilers cannot publish an identical content stamp");
}

void shared_effect_observation() {
    auto first=source(1,8,0xee),last=source(2,32,0xee);
    auto reference=first;
    for(auto &vertex:reference.vertices)vertex.x+=16*12;
    const auto expected=render(admit(reference,false,false,true),0).pixels;
    for(auto &vertex:reference.vertices)vertex.x+=16*8;
    const auto replaced=render(admit(reference,false,false,true),0).pixels;

    auto before=*first.effect_geometry,after=*last.effect_geometry;
    // The nominal tick has an odd nanosecond duration. Use an exactly
    // representable half phase for this independently authored pixel oracle.
    after.time.time_ns=2*(tick/2);
    auto channel=std::make_shared<EffectChannel>();
    before.curve.reset();before.updates=channel;
    channel->publish(std::make_shared<const EffectCurve>(before,after,nullptr));
    first.effect_geometry=std::make_shared<const EffectGeometry>(before);
    const auto scene=admit(first,true,false,true);
    const auto old=render(scene,0),other=render(scene,0);
    need(scene->reuse_recording(*scene,*old.target,0).has_value(),
        "sparse effect reuse keeps its raster ordinal after a static Screen prefix");
    const auto sample=scene->sample_at(tick/2);
    need(!sample->reuse_recording(*scene,*old.target) && !sample->reuse_recording(*scene,*other.target),
        "both old images reject the moving effect sample");
    need(sample->work().effect_requests==2 && sample->work().effect_evaluations==1,
        "two output probes share one numerical effect observation");
    // Publish a replacement curve at the same timestamp between the output
    // probes and recording. This decision keeps its observed geometry; the
    // next independent output must see the replacement.
    for(unsigned i=0;i<after.count;++i) {
        after.positions[i][0]+=16;
        after.endpoint[i].x+=16*16;
    }
    channel->publish(std::make_shared<const EffectCurve>(before,after,nullptr));
    need(render(scene,tick/2,nullptr,sample.get()).pixels==expected,
        "recording consumes the probed effect's RGBA and depth after same-time publication");
    need(sample->work().effect_requests==3 && sample->work().effect_evaluations==1,
        "recording does not project the probed effect again");
    need(render(scene,tick/2).pixels==replaced,
        "an independent output at the same time observes the replacement effect curve");
}

void record_into(Rendered &result,const std::shared_ptr<OwnedScene> &scene,std::int64_t time,
                 const OwnedScene *prior,OwnedScene::RasterStats *stats,
                 const ::at1::vulkan_scene::VisualScene::Sample *observation) {
    auto encoder=at1VkBeginEncoding(g_device);
    need(observation ? observation->record_at(encoder,*result.target) :
        scene->record(time,encoder,*result.target,nullptr,{},prior,nullptr,stats),"record native effect sample");
    const vulkan_test::Readback output(g_device,w*h*8);
    vulkan_test::copy_to_buffer(encoder,result.bank->color,output.get(),{w,h,1},{0,w*4,h});
    vulkan_test::copy_to_buffer(encoder,result.bank->depth,output.get(),{w,h,1},{w*h*4,w*4,h},At1VkTextureAspect_DepthOnly);
    const auto submission=vulkan_test::submit_commands(g_device,encoder);
    at1VkEncoderRelease(encoder);hw::scene_submitted();scene->recording_submitted(*result.target);
    result.pixels.resize(w*h*2);
    need(output.read(result.pixels.size()*4,result.pixels.data(),submission),"read RGBA and depth sample");
}

Rendered render(const std::shared_ptr<OwnedScene> &scene,std::int64_t time,OwnedScene::RasterStats *stats,
                const ::at1::vulkan_scene::VisualScene::Sample *observation) {
    Rendered result;result.bank=make_gen(w,h,w,h);
    need(bool(result.bank),"allocate effect target");
    result.target=::at1::vulkan_scene::VisualTarget::retain({1,w,h},result.bank->id,result.bank->color,result.bank->depth,0xffffffu);
    record_into(result,scene,time,nullptr,stats,observation);
    return result;
}

void exercise() {
    scene_source::visual_epoch=1;
    auto first=source(1,8),last=source(2,32);
    // Both endpoints are held while the geometry channel publishes its next
    // key. Use the same old scene to show all intermediate presentations.
    auto native=admit(first,true);
    std::array<Rendered,3> actual;
    for(unsigned i=0;i<3;++i)actual[i]=render(native,i*tick/2);
    need(actual[0].pixels!=actual[1].pixels && actual[1].pixels!=actual[2].pixels,"moving effect changes RGBA/depth between presentations");
    for(unsigned i=0;i<3;++i) {
        auto expected=first;
        for(auto &v:expected.vertices)v.x+=unsigned(16*12*i);
        const auto reference=render(admit(expected,false),0);
        need(actual[i].pixels==reference.pixels,"native sampled effect matches independently authored midpoint RGBA and depth");
    }
    // Rebuild a live retained tape after the reference reset. The last painted
    // inputs, including effect coordinates, must gate image reuse.
    native=admit(first,true);
    const auto middle=render(native,tick/2);
    need(bool(native->reuse_recording(*native,*middle.target,tick/2)),"identical effect sample reuses its image");
    need(!native->reuse_recording(*native,*middle.target,tick),"moving effect invalidates the image reuse proof");
    effect_lifetime::begin(0x77);
    first.effect_geometry.reset();last.effect_geometry.reset();
    need(render(native,tick/2).pixels==middle.pixels,"old native effect keeps its geometry after source lifetime retirement");
    projection_cut_holds_flash_pixels();
    camera_pixels();changing_attributes_and_static_buffers();unchanged_effect_upload();compatible_effect_batch();gpu_translation_reuses_endpoint();gpu_morph_reuses_key_pair();gpu_perspective_reuses_homogeneous_keys();gpu_camera_uploads_only_visible_pages();gpu_camera_retains_local_vertices();gpu_camera_retains_moving_keys();gpu_camera_retains_mixed_keys();segmented_effect_upload();sampled_effect_footprints();sampled_effect_ordered_field();sampled_effect_damage();clipped_endpoint();changing_alpha_materials();effect_recipe_identity();
    shared_effect_observation();retained_screen_geometry();
    std::cout<<"PASS effect GPU: independently authored RGBA/D32 for motion, camera, fade and clipped endpoints; image reuse, static GPU buffer sharing and lifetime retention\n";
}
} // namespace
} // namespace ps2::renderer::gpu

int main() try {
    struct Lifetime {~Lifetime(){ps2::renderer::gpu::shutdown();}} lifetime;
    using namespace ps2::renderer::gpu;
    need(init(nullptr),"headless Vulkan initialization");effect_raster_checks();exercise();return 0;
} catch(const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
