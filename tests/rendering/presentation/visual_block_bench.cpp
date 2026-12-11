// One ordered scene with a CT24/Z16S field, moving World geometry, a
// framebuffer-reading material and an integer-depth consumer. No swapchain.
#include "native_scene_consumer_vulkan.cpp"
#include "render/gpu/scene/internal.hpp"
#include "render/gpu/visual_scene_output.hpp"

#include <fstream>
#include <set>
#include <type_traits>
#include <time.h>

namespace {
std::set<At1VkComputePipeline> export_pipelines,legacy_field_resolvers;
struct Counts {
    unsigned depth{},world_color_copies{};
    unsigned gathers{},raster_folds{},ordered_passes{},compute_folds{},depth_commits{};
    unsigned resolved_batches() const {return raster_folds+ordered_passes+compute_folds;}
};
Counts *counting{};
struct FrameGpuWork {
    std::uint64_t copied_texels{},compute_groups{};
};
FrameGpuWork *frame_work{};
enum class Outlier { none, hidden, visible, floor_hidden, floor_visible, feedback_floor_hidden, feedback_floor_visible };
Outlier outlier{};
bool battle_actors{},wide_camera{};
bool feedback_outlier() { return outlier==Outlier::feedback_floor_hidden || outlier==Outlier::feedback_floor_visible; }
bool floor_outlier() { return feedback_outlier() || outlier==Outlier::floor_hidden || outlier==Outlier::floor_visible; }
bool visible_outlier() { return outlier==Outlier::feedback_floor_visible || outlier==Outlier::visible || outlier==Outlier::floor_visible; }
}

extern "C" At1VkComputePipeline __real_at1VkDeviceCreateComputePipeline(At1VkDevice,const At1VkComputePipelineDescriptor *);
extern "C" At1VkComputePipeline __wrap_at1VkDeviceCreateComputePipeline(At1VkDevice dev,const At1VkComputePipelineDescriptor *desc) {
    auto pipeline=__real_at1VkDeviceCreateComputePipeline(dev,desc);
    if(pipeline && desc && desc->compute.entryPoint.data) {
        auto entry=desc->compute.entryPoint;
        std::string_view name(entry.data,entry.length==AT1_VK_STRLEN ? std::strlen(entry.data) : entry.length);
        if(name.starts_with("cs_field_resolve"))legacy_field_resolvers.insert(pipeline);
    }
    if(pipeline && desc && desc->label.data) {
        const auto label=desc->label;
        const std::string_view name(label.data,label.length==AT1_VK_STRLEN ? std::strlen(label.data) : label.length);
        if(name=="native depth export" || name=="native authored depth")export_pipelines.insert(pipeline);
    }
    return pipeline;
}

extern "C" void __real_at1VkRenderPassDrawWithState(At1VkRenderPass,const At1VkRenderDrawState *,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_at1VkRenderPassDrawWithState(At1VkRenderPass pass,const At1VkRenderDrawState *state,
        std::uint32_t vertices,std::uint32_t instances,std::uint32_t first,std::uint32_t instance) {
    // The same harness also builds against the earlier compute-only renderer.
    if(counting && state->setPipeline && state->pipeline) {
        [&](const auto &gpu) {
            if constexpr(requires {gpu.field_gather;})counting->gathers+=state->pipeline==gpu.field_gather;
            if constexpr(requires {gpu.field_gather_d32;})counting->gathers+=state->pipeline==gpu.field_gather_d32;
            if constexpr(requires {gpu.field_fold;})counting->raster_folds+=state->pipeline==gpu.field_fold;
            if constexpr(requires {gpu.field_fold_d32;})counting->raster_folds+=state->pipeline==gpu.field_fold_d32;
            if constexpr(requires {gpu.field_ordered;})counting->ordered_passes+=state->pipeline==gpu.field_ordered;
            if constexpr(requires {gpu.field_write;})counting->depth_commits+=state->pipeline==gpu.field_write;
        }(ps2::renderer::gpu::hw::g_gpu);
    }
    __real_at1VkRenderPassDrawWithState(pass,state,vertices,instances,first,instance);
}

extern "C" void __real_at1VkEncoderDispatch(At1VkEncoder,const At1VkComputeDispatch *,std::size_t,const At1VkComputeUse *,std::size_t);
extern "C" void __wrap_at1VkEncoderDispatch(At1VkEncoder enc,const At1VkComputeDispatch *work,std::size_t count,const At1VkComputeUse *uses,std::size_t n) {
    if(frame_work)for(std::size_t i=0;i<count;++i) {
        const auto &groups=work[i].workgroups;
        frame_work->compute_groups+=std::uint64_t(groups[0])*groups[1]*groups[2];
    }
    if(counting)for(std::size_t i=0;i<count;++i) {
        counting->depth+=export_pipelines.contains(work[i].pipeline);
        counting->compute_folds+=legacy_field_resolvers.contains(work[i].pipeline);
    }
    __real_at1VkEncoderDispatch(enc,work,count,uses,n);
}

namespace {
void observe_copy(At1VkTexture target,const At1VkExtent3D &extent) {
    if(frame_work)frame_work->copied_texels+=std::uint64_t(extent.width)*extent.height*extent.depthOrArrayLayers;
    if(counting && at1VkTextureGetFormat(target)==At1VkTextureFormat_RGBA8Unorm &&
       at1VkTextureGetUsage(target)==(At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst))
        ++counting->world_color_copies;
}
}

extern "C" void __real_at1VkEncoderCopyTextureToTexture(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureToTexture(At1VkEncoder enc,const At1VkTexelCopyTextureInfo *src,const At1VkTexelCopyTextureInfo *dst,const At1VkExtent3D *size) {
    observe_copy(dst->texture,*size);
    __real_at1VkEncoderCopyTextureToTexture(enc,src,dst,size);
}
extern "C" void __real_at1VkEncoderCopyTexturePair(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTexturePair(At1VkEncoder enc,const At1VkTexelCopyTextureInfo *src,const At1VkTexelCopyTextureInfo *dst,const At1VkExtent3D *size) {
    observe_copy(dst[0].texture,*size);observe_copy(dst[1].texture,*size);
    __real_at1VkEncoderCopyTexturePair(enc,src,dst,size);
}
#ifdef AT1_VK_HAS_TEXTURE_COPY_TRIPLE
extern "C" void __real_at1VkEncoderCopyTextureTriple(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureTriple(At1VkEncoder enc,const At1VkTexelCopyTextureInfo *src,const At1VkTexelCopyTextureInfo *dst,const At1VkExtent3D *size) {
    for(unsigned i=0;i<3;++i)observe_copy(dst[i].texture,*size);
    __real_at1VkEncoderCopyTextureTriple(enc,src,dst,size);
}
#endif

namespace ps2::renderer::gpu {
namespace {

using namespace hw::live;
namespace scene_api=::at1::vulkan_scene;
constexpr unsigned logical_w=640,logical_h=448,layers=24,objects=40;
constexpr unsigned layout_id=700;
constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};

At1VkSubmissionIndex finish(At1VkEncoder encoder) {
    flush_world_parameters();
    auto cmd=at1VkEncoderFinish(encoder);
    need(cmd,"finish mixed scene");
    auto submitted=at1VkSubmit(g_device,1,&cmd);
    need(submitted,"submit mixed scene");
    at1VkCommandBufferRelease(cmd);
    at1VkEncoderRelease(encoder);
    hw::scene_submitted();
    return submitted;
}

// Compile the identical scene and readback against both renderer interfaces.
At1VkEncoder begin_visual_recording(auto device) {
    if constexpr (requires { at1VkBeginDeferredEncoding(device); })
        return at1VkBeginDeferredEncoding(device);
    else
        return at1VkBeginEncoding(device);
}

void prepare_publication(auto &scene,At1VkEncoder encoder) {
    // The same workload is compiled against both sides of the comparison.
    if constexpr (requires {scene.prepare_source();})scene.prepare_source();
    else need(scene.prepare_source(encoder),"prepare mixed scene resources");
}

template<class Paint,class Work>
SceneDepth &recorded_depth(const scene_api::VisualTarget &target,Work &work) {
    // Both builds run the same scene and sample order. Only the location of
    // the exact depth owner differs: it follows the output in the new model.
    if constexpr(requires(const Paint &paint) { paint.planes; }) {
        const auto *paint=dynamic_cast<const Paint *>(target.recording.get());
        need(paint && paint->planes && paint->planes->depth_owner,
             "sampled image retains its exact depth owner");
        return *paint->planes->depth_owner;
    } else {
        need(bool(work.replay_scratch.planes),"shared replay depth is available");
        return *work.replay_scratch.planes->depth_owner;
    }
}

State field_state() {
    auto draw=state(0,PSMCT24,logical_w,logical_h);
    draw.prim=0x43u;
    draw.ctx[0].zbuf=0x0a000000u;
    draw.ctx[0].alpha=0x44u|(128ull<<32);
    draw.ctx[0].test=0x50000u|(1u<<12)|(64u<<4)|(5u<<1)|1u;
    return draw;
}

void queue_field(unsigned terrain_x_offset) {
    auto draw=field_state();
    draw.prim=0x173u;
    draw.texa=1u<<15;draw.fogcol=0x5f9182u;
    auto &context=draw.ctx[0];
    context.tex0=(1ull<<14)|(std::uint64_t(PSMT8H)<<20)|(1ull<<26)|(1ull<<30)|(1ull<<34);
    context.tex1=1u<<5;
    constexpr std::uint64_t image_id=at1_tim2_transfer::kNativeSourceBit|0xf51001u;
    constexpr std::uint64_t palette_id=at1_tim2_transfer::kNativeSourceBit|0xf51002u;
    const std::array<std::uint8_t,4> indices{1,1,1,1};
    std::array<std::uint32_t,256> colors{};colors[1]=0x808e471fu;
    publish_image({{image_id,0,0},2,2,PSMT8H,indices});
    publish_image({{palette_id,0,0},256,1,PSMCT32,{reinterpret_cast<const std::uint8_t *>(colors.data()),sizeof colors}});
    const scene_source::PaletteSource palette{{palette_id,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
    std::array<unsigned,kSetupWords> setup{};make_setup(draw,draw.prim,setup.data());
    const auto image=bind_native_image(setup.data(),nullptr,{image_id,0,0},palette);
    need(bool(image),"immutable indexed field image");
    for(unsigned i=0;i<layers;++i) {
        const unsigned x=70+terrain_x_offset+i%3,y=40+i%5;
        std::array<Vertex,3> triangle{};
        for(unsigned j=0;j<3;++j) {
            auto &p=triangle[j];
            p.x=16*(x+(j==1 ? 200 : 0));p.y=16*(y+(j==2 ? 180 : 0));
            p.z=30+i+(j==1 ? 32 : 0);p.q=1;p.r=20+i*8;p.g=140-i*4;p.b=244-i*3;
            p.a=(i%3==0 ? 32 : 96);p.f=255;
        }
        draw.ctx[0].test=0x50000u|(1u<<12)|((64u+i%4)<<4)|(5u<<1)|1u;
        queue_vertices(draw,triangle,2,image);
    }
}

void queue_actors() {
    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    mesh->revision=1;mesh->count=6;mesh->topology=scene_source::WorldTopology::triangles;
    constexpr std::array<std::array<unsigned,2>,6> corners{{{0,0},{22,0},{0,18},{22,0},{22,18},{0,18}}};
    for(unsigned i=0;i<corners.size();++i) {
        mesh->vertices[i].local={float(corners[i][0]),float(corners[i][1]),200.f,1.f};
        mesh->vertices[i].rgba=0x80808080u;
    }
    for(unsigned i=0;i<objects;++i) {
        // Leave a native depth writer between this optional raw-depth effect
        // and the mandatory final feedback reader.
        const bool distant=i+(feedback_outlier() ? 3u : 2u)==objects && outlier!=Outlier::none;
        const bool feedback=i+1==objects || (distant && feedback_outlier());
        auto draw=field_state();
        draw.prim=feedback ? 0x43u : 3u;
        // The arbitrary bit mask needs the exact destination RGB before this draw.
        if(feedback)draw.ctx[0].frame|=0x00000f00ull<<32;
        // The same mesh can write or produce no raster passes. The distant
        // source must still be admitted, irrespective of its sampled material.
        const auto reference=outlier==Outlier::hidden ? 193u : 64u;
        draw.ctx[0].test=distant && !floor_outlier() ? (0x50001u|(6u<<1)|(reference<<4)) : 0x50000u;
        scene_source::WorldDraw source;
        source.instance=100+i;source.resource=77;source.lifetime=55;source.frame=1;
        source.geometry=mesh;source.prim=draw.prim;source.space=scene_source::WorldSpace::world;
        source.source.version=scene_source::qmap_version;source.source.kind=scene_source::actor_strip;
        source.source.camera.identity=source.source.camera.generation=source.source.camera.sample=1;
        source.source.camera.view=source.source.camera.projection=identity;
        source.model=identity;source.tint=0x80324278u+i;
        source.model[3]={float(75+(i%10)*37),float(68+(i/10)*39),float(i),1.f};
        if (battle_actors && i<3) {
            auto effect=std::make_shared<scene_source::WorldGeometry>(*mesh);
            effect->variant=10+i;
            source.geometry=effect;
            if (i!=1) {
                if (i==2) {
                    // Five adjacent rigid quads: 12 source vertices become
                    // 30 raster vertices while the mesh silhouette stays small.
                    effect->topology=scene_source::WorldTopology::strip;
                    effect->count=12;
                    source.prim=draw.prim=4;
                    for (unsigned j=0;j<effect->count;++j) {
                        auto v=mesh->vertices[j%2 ? 2 : 0];
                        v.local[0]=float(j/2)*22.f/5.f;
                        effect->vertices[j]=v;
                    }
                }
                auto program=std::make_shared<scene_source::WorldModelState>();
                program->program=7;program->normal=program->camera=identity;program->clip={0,0,0,1000};
                if(i==2) {
                    source.model[0]={.9f,.4f,0,0};source.model[1]={-.4f,.9f,0,0};
                    program->camera[0][3]=.001f; // W varies across the strip
                }
                source.program=std::move(program);
                for (unsigned j=0;j<effect->count;++j)effect->vertices[j].extra={128,48,92,128};
            } else {
                source.space=scene_source::WorldSpace::particle;
                [&]<class Draw>(Draw &draw) {
                    if constexpr(requires {draw.anchor;})draw.anchor={0,0,200,1};
                    else draw.source.anchor={0,0,200,1};
                }(source);
                source.particle.extent_rotation={11,9,.8f,.6f};
                for (unsigned j=0;j<effect->count;++j)
                    effect->vertices[j].local={corners[j][0] ? 1.f : -1.f,corners[j][1] ? 1.f : -1.f,0,1};
            }
        }
        if(distant) {
            source.model[3]={550.f,414.f,float(i),1.f};
            if(floor_outlier()) {
                auto floor=std::make_shared<scene_source::WorldGeometry>(*mesh);
                floor->variant=1; floor->count=4; floor->topology=scene_source::WorldTopology::fan;
                floor->vertices[2]=mesh->vertices[4];floor->vertices[3]=mesh->vertices[5];
                source.geometry=std::move(floor);
                source.floor_plane_count=1;
                // This source is admitted in both cases. The later sampled
                // polygon is either empty or clipped by the same plane.
                source.floor_planes[0]={1,0,0,visible_outlier() ? -560.f : -600.f};
            }
        }
        visual_state::ObjectOwner owner;
        owner.publish(source,{1,0});
        source.model[3][0]+=16;
        source.visual=std::make_shared<const scene_source::VisualWorldState>(
            scene_source::VisualWorldState{{1,16'000'000},owner.publish(source,{1,16'000'000}),{},{}});
        draw_world_geometry(draw,source);
        need(!LV.ops.empty() && bool(LV.ops.back().world),"World draw missing");
    }
}

struct SamplerGroup {
    At1VkDescriptorSetLayout layout{};
    SamplerGroup() {
        auto entry=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        entry.visibility=At1VkShaderStage_Fragment;entry.type=At1VkDescriptor_SampledImage;
        auto desc=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
        desc.entries=&entry;desc.entryCount=1;
        layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&desc);
        need(layout,"create visual sampling layout");
    }
    At1VkDescriptorSet operator()(At1VkTexture image) const {
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.textureView=image;
        auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;desc.layout=layout;desc.entries=&entry;desc.entryCount=1;
        return at1VkDeviceCreateDescriptorSet(g_device,&desc);
    }
    ~SamplerGroup(){at1VkDescriptorSetLayoutRelease(layout);}
};

std::shared_ptr<OwnedScene> make_scene(unsigned w,unsigned h,unsigned terrain_x_offset,bool captured_field) {
    hw::scene_extent(w,h,logical_w,logical_h,wide_camera);
    initialize_fixture_target(field_state());
    hw::scene_prepare();
    auto encoder=at1VkBeginEncoding(g_device);hw::scene_encode(encoder,~0u);finish(encoder);
    auto &surface=*SC.target().gen;
    LOp opening{};opening.picture_layout=layout_id;
    opening.motion_clear=std::array<std::uint8_t,4>{0,0,0,128};
    motion_begin_native(surface,opening);
    queue_field(terrain_x_offset);
    // Seal the ordered Screen prefix before adding the downstream World
    // writers. Keep its captured geometry, material leases and action order.
    auto &z=*surface.depth_owner;
    surface.motion_clean_color=z.motion_clean_z={LV.motion_epoch,layout_id};
    for(auto &op:LV.ops) { op.picture=1;op.picture_layout=layout_id;op.motion_epoch=LV.motion_epoch; }
    hw::scene_prepare();
    encoder=at1VkBeginEncoding(g_device);hw::scene_encode(encoder,~0u);finish(encoder);
    need(surface.motion && surface.motion->native,"retain Field prefix");
    if (captured_field) {
        encoder=at1VkBeginEncoding(g_device);
        need(motion_snapshot_seed(encoder,surface),"capture the rasterized Field background");
        const auto receipt=finish(encoder);
        need(at1VkDevicePoll(g_device,true,&receipt),"retire the Field snapshot");
    }
    auto scene=std::make_shared<OwnedScene>(*surface.motion->native);
    if (captured_field) {
        // The captured color and depth already contain every Field action.
        // Only the moving World suffix remains to be sampled independently.
        scene->actions.clear();
        scene->held_vertices.clear();
        scene->held_setups.clear();
        need(scene->seed && scene->seed->color,"retain the captured Field surface");
    }
    queue_actors();
    for(const auto &op:LV.ops)if(op.world)scene->actions.emplace_back(OwnedScene::World{op.world});
    for(auto &op:LV.ops) {
        op.picture=1;op.picture_layout=layout_id;op.motion_epoch=LV.motion_epoch;
    }
    hw::scene_prepare();
    encoder=at1VkBeginEncoding(g_device);hw::scene_encode(encoder,~0u);
    scene->geometry_current=false;
    prepare_publication(*scene,encoder);
    auto submitted=finish(encoder);
    need(at1VkDevicePoll(g_device,true,&submitted),"complete mixed publication");
    need(std::ranges::count_if(scene->actions,[](const auto &action) {
        return std::holds_alternative<OwnedScene::World>(action);
    })==objects && (scene->geometry->fields.empty()==captured_field),
         "mixed scene must contain the World roster and selected Field representation");
    return scene;
}

// Read the scene planes and optional final drawable after the timed fence. Capture one
// copy of every sampled phase; compare whole files across revisions.
using PixelBounds=std::array<std::uint32_t,4>;
void capture(std::ostream &out,const scene_api::VisualTarget &target,SceneDepth &depth,At1VkTexture drawable,
             const std::optional<PixelBounds> &bounds) {
    const auto w=target.layout().width,h=target.layout().height;
    const std::uint64_t bytes=std::uint64_t(w)*h*4;
    const auto display_bytes=drawable ? std::uint64_t(g_surface_width)*g_surface_height*4 : 0;
    const vulkan_test::Readback buffer(g_device,bytes*3+display_bytes);
    auto enc=at1VkBeginEncoding(g_device);
    const auto floating=target.views().depth;
    // The baseline window depth supports sampling. Export at identical
    // texel centers into a transfer-capable target on both revisions.
    auto copy=make_gen(w,h,w,h);
    surface_resampler.draw(g_device,enc,{target.color(),depth.integer,floating},{w,h,1.f},
                           {copy->color,copy->depth_owner->integer,copy->depth},{w,h,1.f});
    copy_planes(enc,buffer.get(),std::array{copy->color,copy->depth_owner->integer,copy->depth},w,h,2);
    if (drawable) {
        copy_to_buffer(enc,drawable,buffer.get(),
            {g_surface_width,g_surface_height,1},{bytes*3,g_surface_width*4,g_surface_height});
    }
    const auto producing=finish(enc);
    std::vector<char> pixels(bytes*3+display_bytes);
    need(buffer.read(pixels.size(),pixels.data(),producing),"read all mixed-scene planes");
    if (outlier!=Outlier::none) {
        // Only the distant actor can paint here. Compare to the far corner,
        // not a hardcoded clear: some Field publications change its color.
        const auto *background=pixels.data()+bytes-4;
        bool ink=false;
        for(unsigned y=h*7/8;y<h && !ink;++y) for(unsigned x=w*3/4;x<w && !ink;++x)
            ink=std::memcmp(pixels.data()+(std::size_t(y)*w+x)*4,background,3)!=0;
        need(ink==visible_outlier(),"sampled World outlier visibility differs from the pixels");
    }
    if (bounds) {
        const auto [left,top,width,height]=*bounds;
        need(left<=w && top<=h && width<=w-left && height<=h-top,"valid certified source bounds");
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            if (y>=top && y-top<height && x>=left && x-left<width) continue;
            const auto *rgb=pixels.data()+(std::size_t(y)*w+x)*4;
            need(!rgb[0] && !rgb[1] && !rgb[2],"all pixels outside certified bounds must be black");
        }
        std::printf("SOURCE_BOUNDS %u %u %u %u\n",left,top,width,height);
    }
    out.write(pixels.data(),pixels.size());
}

// The paired benchmark builds this same workload against both renderer revisions.
template<class Surface>
bool start_headless(bool (*start)(const Surface *)) {
    return start(nullptr);
}

template<class Mode, class... Surface> requires std::is_enum_v<Mode>
bool start_headless(bool (*start)(Mode, Surface...)) {
    return start(Mode::primary, Surface{}...);
}

int bench(unsigned w,unsigned h,unsigned warmup,unsigned samples,const char *path,bool alternate_backdrop,bool moving_field,bool changing_roster,
          unsigned drawable_w,unsigned drawable_h,unsigned look,bool incremental,bool captured_field) {
    if (outlier!=Outlier::none && (w!=logical_w || h!=logical_h))
        throw std::runtime_error("outlier requires a 640x448 scene");
    need(start_headless(init),"initialize native renderer");
    const auto scene=make_scene(w,h,0,captured_field);
    // Successive EE publications can hold the same resource-backed field while
    // World samples move between them. Alternate two such owners at each tick.
    const auto next=std::make_shared<OwnedScene>(*scene);
    next->picture=scene->picture+1;
    if(alternate_backdrop) {
        next->clear={83,39,121,128};
        next->geometry_current=false;
        const auto encoder=at1VkBeginEncoding(g_device);
        prepare_publication(*next,encoder);
        const auto submitted=finish(encoder);
        need(at1VkDevicePoll(g_device,true,&submitted),"complete second backdrop publication");
    }
    using Texture=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
    Texture drawable(nullptr,at1VkTextureRelease);
    RetainedPicture picture{};
    decltype(picture.blit) params{};
    SamplerGroup scene_sampler;
    if (drawable_w && drawable_h) {
        g_surface_width=drawable_w;
        g_surface_height=drawable_h;
        g_surface_format=At1VkTextureFormat_BGRA8Unorm;
        need(select_surface_programs(),"prepare display compositor");
        auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        desc.size={drawable_w,drawable_h,1};
        desc.format=g_surface_format;
        desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc;
        drawable.reset(at1VkDeviceCreateTexture(g_device,&desc));
        need(bool(drawable),"create offscreen presentation target");
        const auto fit=native_video::fit(int(drawable_w),int(drawable_h),at1::camera::AspectRatio{int(w),int(h)});
        // This benchmark is also compiled against historical renderer checkouts.
        // Adapt only its input ABI, never the production sampling algorithm.
        [&]<class Params>(Params &p) {
            const auto flags=native_video::presentation_options(look,true);
            if constexpr(requires {p.source_width;p.target_width;})
                p={w,h,unsigned(fit.width),unsigned(fit.height),flags};
            else {
                p[0]=w;p[1]=h;p[5]=unsigned(fit.width);p[6]=unsigned(fit.height);p[7]=flags;
            }
        }(params);
        std::printf("DISPLAY scene=%ux%u viewport=%ux%u drawable=%ux%u format=BGRA8Unorm\n",
                    w,h,unsigned(fit.width),unsigned(fit.height),drawable_w,drawable_h);
    }
    auto group=[&](At1VkTexture color) { return drawable ? make_blit_group(color) : scene_sampler(color); };
    VisualSceneOutput display(g_device,2);
    const auto source=scene_api::VisualTarget::retain_source({layout_id,w,h},1,SC.target().gen->color,0xffffffu,SC.target().gen->x_scale);
    At1VkSubmissionIndex completed{};
    // A separate process-lifetime timing run can use '-' to omit the oracle
    // frames and readbacks. It still retires every requested frame and shuts
    // down the renderer before the process exits.
    const bool readback=std::string_view(path)!="-";
    std::ofstream oracle;
    if (readback) {
        oracle.open(path,std::ios::binary);
        need(bool(oracle),"open per-phase oracle");
    }
    std::shared_ptr<OwnedScene> published=scene;
    const unsigned captures=readback ? (changing_roster ? 16 : alternate_backdrop || moving_field ? 8 : 4) : 0;
    const auto wall_ms=[](auto from,auto to) {
        return std::chrono::duration<double,std::milli>(to-from).count();
    };
    const auto cpu_ms=[](clockid_t clock) {
        timespec now{};
        need(clock_gettime(clock,&now)==0,"read benchmark CPU clock");
        return double(now.tv_sec)*1000.+double(now.tv_nsec)/1e6;
    };
    for(unsigned frame=0;frame<warmup+samples+captures;++frame) {
        unsigned phase=frame%4;
        const auto time=std::int64_t(phase)*4'000'000;
        const auto process_start=cpu_ms(CLOCK_PROCESS_CPUTIME_ID);
        const auto cpu_start=cpu_ms(CLOCK_THREAD_CPUTIME_ID);
        FrameGpuWork whole_frame;
        frame_work=&whole_frame;
        const auto overall_start=std::chrono::steady_clock::now();
        if (moving_field && !phase) {
            published=make_scene(w,h,((frame/4)%2)*125,captured_field);
            published->picture=frame/4+1;
        }
        if (changing_roster) {
            // Eight live rosters exceed the terrain cache's four entries.
            // Remove visible actors while retaining the feedback writer.
            published=std::make_shared<OwnedScene>(*scene);
            published->geometry_current=false;
            published->picture=frame+1;
            const auto first=std::find_if(published->actions.begin(),published->actions.end(),
                [](const auto &a){return std::holds_alternative<OwnedScene::World>(a);});
            const auto remove=1+frame%8;
            need(first!=published->actions.end() && std::distance(first,published->actions.end())>remove,
                "changing roster needs the actors and final feedback draw");
            published->actions.erase(first,first+remove);
            // Repeat the same eight rosters and poses with changed Field
            // inputs. These extra readbacks follow every timed sample.
            if (frame>=warmup+samples+8) {
                switch ((frame-warmup-samples)%4) {
                case 0:
                    published->clear={91,17,63,128};
                    break;
                case 1:
                    for (auto &setup:published->held_setups) setup[8]=255;
                    break;
                case 2:
                    for (auto &vertex:published->held_vertices) vertex.x+=32;
                    break;
                case 3:
                    for (auto &action:published->actions)
                        if (auto *draw=std::get_if<OwnedScene::Draw>(&action))
                            draw->run.scissor[2]=std::min(draw->run.scissor[2],w/5);
                    break;
                }
            }
        }
        const auto &current=moving_field || changing_roster ? published : ((frame/4)%2 ? next : scene);
        if(!phase || changing_roster)[&]<class Output>(Output &output) {
            if constexpr(requires { typename Output::Publication; }) {
                const typename Output::Publication publication{.target=source,.scene=current};
                // The benchmark also builds against older revisions.
                if constexpr(requires { output.publish({},publication); }) output.publish({},publication);
                else output.publish({},publication,group);
            } else output.publish(current,source);
        }(display);
        Counts counts;counting=&counts;
        const auto start=std::chrono::steady_clock::now();
        At1VkEncoder encoder{};
        const auto image=[&]<class Output>(Output &output) {
            if constexpr(requires { typename Output::SampledImage; }) {
                const auto reservation=output.reserve({1,completed},group);
                need(bool(reservation),"reserve moving World output");
                encoder=begin_visual_recording(g_device);
                auto image=output.sample(*reservation,{1,completed},time,incremental,encoder,frame+1);
                need(image.recording.slot && !image.reused,"moving World requires a new raster");
                return image;
            } else {
                const auto reuse=incremental ? output.reuse({1,completed},time) : std::nullopt;
                auto *slot=reuse ? reuse->slot : output.prepare({1,completed},group);
                need(slot && !reuse,"moving World requires a new raster");
                encoder=begin_visual_recording(g_device);
                if (incremental) output.record(*slot,{1,completed},time,encoder,true);
                else need(current->record_at(time,encoder,*slot->target),"record complete mixed scene");
                const auto content=[&](const auto &owner) {
                    if constexpr(requires{owner.recorded_sample(*slot->target,time);})
                        return owner.recorded_sample(*slot->target,time).content;
                    else return owner.content_key();
                }(*current);
                std::optional<PixelBounds> bounds;
                if constexpr(requires { output.black_content_bounds(*slot,false,w,h); })
                    bounds=output.black_content_bounds(*slot,false,w,h);
                struct LegacyImage {
                    At1VkDescriptorSet group;
                    typename Output::Reuse sample;
                    typename Output::Submission recording;
                    std::optional<PixelBounds> black_bounds;
                };
                return LegacyImage{slot->group,{content,{}},output.submission(*slot,false),bounds};
            }
        }(display);
        auto *slot=image.recording.slot;
        auto &depth=recorded_depth<OwnedScene::TargetPaint>(*slot->target,LV);
        const bool needed_depth_export=depth.integer_pending();
        depth.ensure_integer(encoder,w,h,slot->target->views().depth);
        std::optional<PixelBounds> bounds;
        if (drawable) {
            post::write_picture_uniform(params);
            auto content=image.sample.content;
            // Build this same fixture against revisions before and after the
            // recorded scene could certify its untouched black background.
            [&](const auto &image) {
                if constexpr(requires { encode_picture(encoder,drawable.get(),picture,params,image,content); }) {
                    encode_picture(encoder,drawable.get(),picture,params,image,content);
                } else if constexpr(requires { encode_picture(encoder,drawable.get(),picture,params,image.group,content,image.black_bounds); })
                    encode_picture(encoder,drawable.get(),picture,params,image.group,content,image.black_bounds);
                else encode_picture(encoder,drawable.get(),picture,params,image.group,content);
            }(image);
            bounds=image.black_bounds;
        }
        const auto recorded=std::chrono::steady_clock::now();
        completed=finish(encoder);
        display.submitted(image.recording,{1,completed});
        const auto submitted=std::chrono::steady_clock::now();
        need(at1VkDevicePoll(g_device,true,&completed),"retire whole mixed scene");
        const auto retired=std::chrono::steady_clock::now();
        const auto cpu_end=cpu_ms(CLOCK_THREAD_CPUTIME_ID);
        const auto process_end=cpu_ms(CLOCK_PROCESS_CPUTIME_ID);
        const auto elapsed=wall_ms(start,retired);
        const auto total=wall_ms(overall_start,retired);
        counting=nullptr;
        frame_work=nullptr;
        if ((moving_field || changing_roster) && frame>=warmup && frame<warmup+samples)
            std::printf("FULL %u %.6f\n",phase,total);
        if(frame>=warmup && frame<warmup+samples) {
            std::printf("SAMPLE %u %.6f exports=%u folds=%u color_copies=%u gathers=%u raster_folds=%u ordered_passes=%u compute_folds=%u depth_commits=%u\n",
                        phase,elapsed,counts.depth,counts.resolved_batches(),counts.world_color_copies,
                        counts.gathers,counts.raster_folds,counts.ordered_passes,counts.compute_folds,counts.depth_commits);
            std::printf("WORK %u copied_texels=%llu compute_groups=%llu\n",phase,
                        static_cast<unsigned long long>(whole_frame.copied_texels),
                        static_cast<unsigned long long>(whole_frame.compute_groups));
            std::printf("RECEIPT %u %llu\n",phase,static_cast<unsigned long long>(completed));
            std::printf("STAGES %u %.6f %.6f %.6f %.6f %.6f %.6f\n",phase,
                wall_ms(overall_start,start),wall_ms(start,recorded),
                wall_ms(recorded,submitted),wall_ms(submitted,retired),cpu_end-cpu_start,process_end-process_start);
        }
        if(frame>=warmup+samples)capture(oracle,*slot->target,depth,drawable.get(),bounds);
        if(!frame)std::printf("SOURCE draws=%zu setup_rows=%zu setup_bytes=%zu\n",
            scene->geometry->bounds.size(),scene->held_setups.size(),
            scene->held_setups.size()*sizeof(OwnedScene::RasterSetup));
        if(!frame)std::printf("SCENE %ux%u field_layers=%u worlds=%u waves=%zu final_depth_pending=%d\n",
            w,h,layers,objects,scene->geometry->fields.size(),needed_depth_export);
    }
    need(bool(oracle),"write all pixel oracles");
    return 0;
}
}
}

int main(int argc,char **argv) try {
    if (argc<6) throw std::runtime_error("usage: visual-block WIDTH HEIGHT WARMUP SAMPLES PLANES_OR_DASH [--moving-field|--alternate-backdrop|--changing-roster] [--drawable WIDTH HEIGHT] [--look BITS] [--incremental] [--captured-field] [--battle-actors] [--wide-camera] [--outlier hidden|visible|floor-hidden|floor-visible|feedback-floor-hidden|feedback-floor-visible]");
    bool alternate_backdrop=false,moving_field=false,changing_roster=false,incremental=false,captured_field=false;
    unsigned drawable_w=0,drawable_h=0,look=0;
    for (int i=6;i<argc;++i) {
        const std::string_view option=argv[i];
        if (option=="--alternate-backdrop") alternate_backdrop=true;
        else if (option=="--moving-field") moving_field=true;
        else if (option=="--changing-roster") changing_roster=true;
        else if (option=="--captured-field") captured_field=true;
        else if (option=="--battle-actors") battle_actors=true;
        else if (option=="--wide-camera") wide_camera=true;
        else if (option=="--incremental") incremental=true;
        else if (option=="--outlier" && i+1<argc) {
            const std::string_view mode=argv[++i];
            if (mode=="hidden")outlier=Outlier::hidden;
            else if (mode=="visible")outlier=Outlier::visible;
            else if (mode=="floor-hidden")outlier=Outlier::floor_hidden;
            else if (mode=="floor-visible")outlier=Outlier::floor_visible;
            else if (mode=="feedback-floor-hidden")outlier=Outlier::feedback_floor_hidden;
            else if (mode=="feedback-floor-visible")outlier=Outlier::feedback_floor_visible;
            else throw std::runtime_error("outlier must be hidden, visible, floor-hidden, floor-visible, feedback-floor-hidden or feedback-floor-visible");
        }
        else if (option=="--drawable" && i+2<argc) {
            drawable_w=std::stoul(argv[++i]); drawable_h=std::stoul(argv[++i]);
            if (!drawable_w || !drawable_h) throw std::runtime_error("empty drawable");
        } else if (option=="--look" && i+1<argc) {
            look=std::stoul(argv[++i]);
            if(look>7)throw std::runtime_error("invalid presentation look");
        } else throw std::runtime_error("unknown or incomplete benchmark option");
    }
    if (captured_field && (alternate_backdrop || changing_roster))
        throw std::runtime_error("captured Field requires an unchanged or moving rasterized background");
    if (unsigned(moving_field)+unsigned(alternate_backdrop)+unsigned(changing_roster)>1) throw std::runtime_error("use one terrain workload");
    struct Lifetime {~Lifetime(){ps2::renderer::gpu::shutdown();}} lifetime;
    return ps2::renderer::gpu::bench(std::stoul(argv[1]),std::stoul(argv[2]),std::stoul(argv[3]),std::stoul(argv[4]),argv[5],alternate_backdrop,moving_field,changing_roster,drawable_w,drawable_h,look,incremental,captured_field);
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
