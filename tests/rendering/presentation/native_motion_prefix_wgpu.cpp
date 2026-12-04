#include "../../native_pipeline_layout.hpp"
// Real WebGPU prefix copies and the renderer's retained endpoint leases.
#include "at1_display_resources.hpp"
#include "at1_native_capture.hpp"
#define __wrap_at1HalEncoderBeginRenderPass source_field_begin_pass
#ifdef AT1_NATIVE_PC_ONLY
#include "../../native_scene_consumer_wgpu.cpp"
#else
#define AT1_NATIVE_AFAIL_HELPERS
#include "../../native_afail_wgpu.cpp"
#endif
#undef __wrap_at1HalEncoderBeginRenderPass
#include "render/gpu/hwdraw.cpp"
#include "../materials/world_pso_warmup_wgpu.inc"

namespace {
bool measure_seed{};
unsigned seed_allocations{},seed_copies{};
At1HalTexture watched_fork_source{};
unsigned watched_fork_copies{};
bool measure_scene_shadow{};
unsigned scene_shadow_allocations{};
unsigned scene_fork_allocations{};
bool measure_scene_fork_allocations{};
bool measure_seed_init{};
unsigned seed_init_copies{},seed_init_clears{};
bool measure_world{};
bool pc_track_materials{};
unsigned pc_material_draws{},pc_material_creations{};
std::unordered_set<At1HalRenderPipeline> pc_material_pipelines,pc_qmap_raster_pipelines;
unsigned pc_qmap_raster_draws{};
unsigned world_color_copies{},world_depth_copies{},world_passes{},world_field_passes{},world_map_passes{};
unsigned world_raster_draws{};
unsigned world_indirect_calls{},world_indirect_capacity{};
struct IndirectCall {
    At1HalEncoder encoder{};
    At1HalBuffer arguments{},counts{};
    std::uint64_t offset{},count_offset{};
    std::uint32_t capacity{};
};
std::vector<IndirectCall> *capture_indirect_calls{};
At1HalEncoder captured_pass_encoder{};
std::uint64_t world_color_copy_bytes{},world_depth_copy_bytes{};
unsigned world_compute_dispatches{};
unsigned world_texture_imports{};
enum class LimitedWorldCaps { none, storage_buffers, dynamic_storage, indirect_feature, indirect_minimum };
LimitedWorldCaps limited_world_caps{};
bool measure_capture_readbacks{};
std::uint64_t capture_readback_bytes{};
unsigned capture_staging_allocations{};
}

extern "C" At1HalStatus __real_at1HalDeviceGetLimits(At1HalDevice,At1HalLimits *);
extern "C" At1HalStatus __wrap_at1HalDeviceGetLimits(At1HalDevice device,At1HalLimits *limits) {
    const auto status=__real_at1HalDeviceGetLimits(device,limits);
    if(status==At1HalStatus_Success) {
        if(limited_world_caps==LimitedWorldCaps::storage_buffers)
            limits->maxStorageBuffersPerShaderStage=std::min(limits->maxStorageBuffersPerShaderStage,4u);
        if(limited_world_caps==LimitedWorldCaps::dynamic_storage)
            limits->maxDynamicStorageBuffersPerPipelineLayout=0;
        if(limited_world_caps==LimitedWorldCaps::indirect_minimum) {
            limits->maxStorageBuffersPerShaderStage=std::min(limits->maxStorageBuffersPerShaderStage,7u);
            limits->maxDynamicStorageBuffersPerPipelineLayout=std::min(limits->maxDynamicStorageBuffersPerPipelineLayout,1u);
        }
    }
    return status;
}
extern "C" At1HalBool __real_at1HalDeviceHasFeature(At1HalDevice,At1HalFeatureName);
extern "C" At1HalBool __wrap_at1HalDeviceHasFeature(At1HalDevice device,At1HalFeatureName feature) {
    if(ps2::renderer::gpu::hw::world_pso_test::immutable_color && feature==At1HalFeatureName_DynamicColorState)return false;
    if(limited_world_caps==LimitedWorldCaps::indirect_feature && feature==At1HalFeatureName_IndirectFirstInstance)
        return false;
    return __real_at1HalDeviceHasFeature(device,feature);
}

extern "C" At1HalBuffer __real_at1HalDeviceCreateBuffer(At1HalDevice,const At1HalBufferDescriptor *);
extern "C" At1HalBuffer __wrap_at1HalDeviceCreateBuffer(At1HalDevice device,const At1HalBufferDescriptor *desc) {
    if(measure_capture_readbacks && desc && (desc->usage&At1HalBufferUsage_MapRead))
        ++capture_staging_allocations;
    return __real_at1HalDeviceCreateBuffer(device,desc);
}
extern "C" void __real_at1HalEncoderCopyBufferToBuffer(At1HalEncoder,At1HalBuffer,std::uint64_t,
    At1HalBuffer,std::uint64_t,std::uint64_t);
extern "C" void __wrap_at1HalEncoderCopyBufferToBuffer(At1HalEncoder encoder,At1HalBuffer source,std::uint64_t from,
    At1HalBuffer destination,std::uint64_t to,std::uint64_t bytes) {
    if(measure_capture_readbacks && (at1HalBufferGetUsage(destination)&At1HalBufferUsage_MapRead))
        capture_readback_bytes+=bytes;
    __real_at1HalEncoderCopyBufferToBuffer(encoder,source,from,destination,to,bytes);
}
extern "C" void __real_at1HalEncoderCopyTextureToBuffer(At1HalEncoder,const At1HalTexelCopyTextureInfo *,
    const At1HalTexelCopyBufferInfo *,const At1HalExtent3D *);
extern "C" void __wrap_at1HalEncoderCopyTextureToBuffer(At1HalEncoder encoder,const At1HalTexelCopyTextureInfo *source,
    const At1HalTexelCopyBufferInfo *destination,const At1HalExtent3D *extent) {
    if(measure_capture_readbacks && (at1HalBufferGetUsage(destination->buffer)&At1HalBufferUsage_MapRead))
        capture_readback_bytes+=std::uint64_t(destination->layout.bytesPerRow)*extent->height;
    __real_at1HalEncoderCopyTextureToBuffer(encoder,source,destination,extent);
}

extern "C" void __real_at1HalEncoderCopyTextureToTexture(At1HalEncoder,const At1HalTexelCopyTextureInfo *,
    const At1HalTexelCopyTextureInfo *,const At1HalExtent3D *);
extern "C" void __wrap_at1HalEncoderCopyTextureToTexture(At1HalEncoder e,const At1HalTexelCopyTextureInfo *a,
    const At1HalTexelCopyTextureInfo *b,const At1HalExtent3D *n) {
    seed_copies+=measure_seed && at1HalTextureGetUsage(b->texture)==(At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst);
    seed_init_copies+=measure_seed_init;
    watched_fork_copies+=watched_fork_source && a->texture==watched_fork_source &&
        (at1HalTextureGetUsage(b->texture)&At1HalTextureUsage_RenderAttachment);
    if (measure_world && at1HalTextureGetUsage(b->texture)==(At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst)) {
        const auto format=at1HalTextureGetFormat(b->texture);
        const auto bytes=std::uint64_t(n->width)*n->height*4;
        if (format==At1HalTextureFormat_RGBA8Unorm) { ++world_color_copies; world_color_copy_bytes+=bytes; }
        if (format==At1HalTextureFormat_R32Uint) { ++world_depth_copies; world_depth_copy_bytes+=bytes; }
    }
    __real_at1HalEncoderCopyTextureToTexture(e,a,b,n);
}
extern "C" At1HalRenderPass __wrap_at1HalEncoderBeginRenderPass(At1HalEncoder encoder,
        const At1HalRenderPassDescriptor *desc) {
    if (measure_world && desc && desc->label.data) {
        const auto &label=desc->label;
        const auto name=label.length==AT1_HAL_STRLEN ? std::string_view(label.data) : std::string_view(label.data,label.length);
        world_passes+=name=="native resident world";
        world_map_passes+=name=="native HiP ordered feedback";
        world_field_passes+=name=="native field gather" || name=="native ordered field resolve";
    }
    if (measure_seed_init && desc && desc->colorAttachmentCount==1 &&
        desc->colorAttachments[0].loadOp==At1HalLoadOp_Clear) ++seed_init_clears;
    if(capture_indirect_calls)captured_pass_encoder=encoder;
    return source_field_begin_pass(encoder,desc);
}
extern "C" void __real_at1HalRenderPassDrawWithState(At1HalRenderPass,const At1HalRenderDrawState *,
        std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_at1HalRenderPassDrawWithState(At1HalRenderPass pass,const At1HalRenderDrawState *state,
        std::uint32_t vertices,std::uint32_t instances,std::uint32_t first,std::uint32_t base_instance) {
    world_raster_draws+=measure_world;
    pc_material_draws+=pc_track_materials && state && pc_material_pipelines.contains(state->pipeline);
    pc_qmap_raster_draws+=pc_track_materials && state && pc_qmap_raster_pipelines.contains(state->pipeline);
    __real_at1HalRenderPassDrawWithState(pass,state,vertices,instances,first,base_instance);
}
extern "C" void __real_at1HalRenderPassDrawIndirectWithState(At1HalRenderPass,const At1HalRenderDrawState *,At1HalBuffer,std::uint64_t,std::uint32_t);
extern "C" void __wrap_at1HalRenderPassDrawIndirectWithState(At1HalRenderPass pass,const At1HalRenderDrawState *state,
        At1HalBuffer arguments,std::uint64_t offset,std::uint32_t count) {
    world_indirect_calls+=measure_world;
    if(measure_world)world_indirect_capacity+=count;
    if(capture_indirect_calls)capture_indirect_calls->push_back({captured_pass_encoder,arguments,{},offset,0,count});
    world_raster_draws+=measure_world;
    pc_material_draws+=pc_track_materials && state && pc_material_pipelines.contains(state->pipeline);
    __real_at1HalRenderPassDrawIndirectWithState(pass,state,arguments,offset,count);
}
extern "C" void __real_at1HalRenderPassDrawIndirectCountWithState(At1HalRenderPass,const At1HalRenderDrawState *,
        At1HalBuffer,std::uint64_t,At1HalBuffer,std::uint64_t,std::uint32_t);
extern "C" void __wrap_at1HalRenderPassDrawIndirectCountWithState(At1HalRenderPass pass,const At1HalRenderDrawState *state,
        At1HalBuffer arguments,std::uint64_t offset,At1HalBuffer counts,std::uint64_t count_offset,std::uint32_t capacity) {
    world_indirect_calls+=measure_world;
    if(measure_world)world_indirect_capacity+=capacity;
    if(capture_indirect_calls)capture_indirect_calls->push_back({captured_pass_encoder,arguments,counts,offset,count_offset,capacity});
    world_raster_draws+=measure_world;
    pc_material_draws+=pc_track_materials && state && pc_material_pipelines.contains(state->pipeline);
    __real_at1HalRenderPassDrawIndirectCountWithState(pass,state,arguments,offset,counts,count_offset,capacity);
}
extern "C" At1HalRenderPipeline __real_at1HalDeviceCreateRenderPipeline(
    At1HalDevice,const At1HalRenderPipelineDescriptor *);
extern "C" At1HalRenderPipeline __wrap_at1HalDeviceCreateRenderPipeline(At1HalDevice device,
        const At1HalRenderPipelineDescriptor *desc) {
    if (ps2::renderer::gpu::hw::world_pso_test::refuse_creation(desc)) return nullptr;
    const auto pipeline=__real_at1HalDeviceCreateRenderPipeline(device,desc);
    if(pipeline && desc && desc->fragment) {
        const auto &entry=desc->fragment->entryPoint;
        const auto name=entry.data ? std::string_view(entry.data,entry.length==AT1_HAL_STRLEN ?
            std::strlen(entry.data) : entry.length) : std::string_view{};
        static std::mutex pipeline_tracker;
        const std::lock_guard lock(pipeline_tracker);
        if(name.starts_with("fs_pc_")) {
            pc_material_pipelines.insert(pipeline);
            ++pc_material_creations;
        }
        else pc_material_pipelines.erase(pipeline);
        if(name.ends_with("_raster_depth"))pc_qmap_raster_pipelines.insert(pipeline);
        else pc_qmap_raster_pipelines.erase(pipeline);
    }
    return pipeline;
}
extern "C" At1HalRenderPipeline __real_at1HalCreateRasterMaterial(At1HalRenderPipeline,const At1HalRasterMaterialState *);
extern "C" At1HalRenderPipeline __wrap_at1HalCreateRasterMaterial(At1HalRenderPipeline program,
        const At1HalRasterMaterialState *state) {
    const auto material=__real_at1HalCreateRasterMaterial(program,state);
    if(pc_material_pipelines.contains(program))pc_material_pipelines.insert(material);
    else pc_material_pipelines.erase(material);
    if(pc_qmap_raster_pipelines.contains(program))pc_qmap_raster_pipelines.insert(material);
    else pc_qmap_raster_pipelines.erase(material);
    return material;
}
extern "C" void __real_at1HalComputePassDispatchWorkgroups(At1HalComputePass,
        std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_at1HalComputePassDispatchWorkgroups(At1HalComputePass pass,
        std::uint32_t x,std::uint32_t y,std::uint32_t z) {
    world_compute_dispatches+=measure_world;
    __real_at1HalComputePassDispatchWorkgroups(pass,x,y,z);
}
extern "C" At1HalBool __real_at1HalQueueWriteRgba8MipChain(At1HalDevice,At1HalTexture,std::uint32_t,const At1HalRgba8MipData *);
extern "C" At1HalBool __wrap_at1HalQueueWriteRgba8MipChain(At1HalDevice queue,At1HalTexture texture,
        std::uint32_t levels,const At1HalRgba8MipData *mips) {
    const auto uploaded=__real_at1HalQueueWriteRgba8MipChain(queue,texture,levels,mips);
    if (measure_world && uploaded) ++world_texture_imports;
    return uploaded;
}
extern "C" At1HalTexture __real_at1HalDeviceCreateTexture(At1HalDevice,const At1HalTextureDescriptor *);
extern "C" At1HalTexture __wrap_at1HalDeviceCreateTexture(At1HalDevice d,const At1HalTextureDescriptor *desc) {
    seed_allocations+=measure_seed && desc->usage==(At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst);
    scene_shadow_allocations+=measure_scene_shadow && desc->format==At1HalTextureFormat_RGBA8Unorm &&
        desc->usage==(At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst);
    scene_fork_allocations+=measure_scene_fork_allocations && desc->format==At1HalTextureFormat_RGBA8Unorm &&
        (desc->usage&At1HalTextureUsage_RenderAttachment);
    return __real_at1HalDeviceCreateTexture(d,desc);
}

namespace ps2::renderer::gpu::hw {
namespace {
#ifndef AT1_NATIVE_PC_ONLY
using live::OrderedSceneFrame;

void native_depth_owner_fixture() {
    using namespace live;
    constexpr unsigned width=64,height=4,pixels=width*height;
    auto target=make_gen(width,height,width,height);
    auto scratch=make_gen(width,height,width,height);
    const auto submit=[](At1HalEncoder encoder) {
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        need(command,"finish canonical depth fixture");
        at1HalSubmit(g_device,1,&command);
        at1HalCommandBufferRelease(command);at1HalEncoderRelease(encoder);
    };
    const auto depth_clear=[](At1HalEncoder encoder,At1HalTextureView view,float value) {
        auto attachment=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        attachment.view=view;attachment.depthLoadOp=At1HalLoadOp_Clear;
        attachment.depthStoreOp=At1HalStoreOp_Store;attachment.depthClearValue=value;
        auto descriptor=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.depthStencilAttachment=&attachment;
        const auto pass=at1HalEncoderBeginRenderPass(encoder,&descriptor);
        need(pass,"clear canonical D32 without integer attachment");
        at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    };
    const auto read=[&](At1HalEncoder encoder,SceneDepth &owner,At1HalTextureView floating) {
        owner.ensure_integer(encoder,width,height,floating);
        const auto buffer=gpu::make_buffer(pixels*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        auto source=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;source.texture=owner.integer;
        auto destination=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        destination.buffer=buffer;destination.layout={0,width*4,height};
        const At1HalExtent3D extent{width,height,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&source,&destination,&extent);
        submit(encoder);
        std::array<unsigned,pixels> actual{};
        need(read_replay_buffer(buffer,sizeof actual,actual.data()),"read demanded integer depth export");
        at1HalBufferRelease(buffer);
        return actual;
    };
    std::array<unsigned,pixels> color,raw,floating;
    color.fill(0xff563412u);raw.fill(7u);floating.fill(std::bit_cast<unsigned>(7.f/16777216.f));
    auto encoder=at1HalBeginEncoding(g_device,nullptr);
    surface_resampler.restore(g_device,g_device,encoder,
        {target->color_view,target->depth_owner->integer_view,target->depth_view},width,height,color,raw,floating);
    target->depth_owner->native_clear();
    depth_clear(encoder,target->depth_view,1234.f/16777216.f);
    target->depth_owner->mark_native_depth_write(0xffffu,true);
    LOp draw{};draw.picture_layout=77;
    motion_begin_native(*target,draw);
    need(motion_snapshot_seed(encoder,*target),"retain native D32 prefix");
    submit(encoder);

    // Poison the reusable raw backing. A replay whose integer value is
    // derived from its native seed must not observe this older allocation.
    raw.fill(0xfedcba98u);floating.fill(std::bit_cast<unsigned>(0xffffffu/16777216.f));
    encoder=at1HalBeginEncoding(g_device,nullptr);
    surface_resampler.restore(g_device,g_device,encoder,
        {scratch->color_view,scratch->depth_owner->integer_view,scratch->depth_view},width,height,color,raw,floating);
    const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({77,width,height},77,
        target->color,target->depth,0xffffffu);
    need(bool(output) && record_motion_seed(encoder,*target->motion->native->seed,*output,*scratch->depth_owner),
         "restore canonical native prefix into reused raw storage");
    const auto restored=read(encoder,*scratch->depth_owner,output->views().depth);
    need(std::ranges::all_of(restored,[](unsigned value){return value==1234u;}),
         "canonical D32 prefix reconstructs every integer value independently of stale storage");

    // Outside native <=24-bit domains, unchanged saturated cells retain
    // their high raw bits. Changed cells must publish the new depth.
    raw.fill(0xfedcba98u);
    for(unsigned i=0;i<pixels;++i)
        floating[i]=std::bit_cast<unsigned>((i&1u ? 9.f : float(0xffffffu))/16777216.f);
    encoder=at1HalBeginEncoding(g_device,nullptr);
    surface_resampler.restore(g_device,g_device,encoder,
        {target->color_view,target->depth_owner->integer_view,target->depth_view},width,height,color,raw,floating);
    target->depth_owner->native_clear();
    target->depth_owner->exact_float_view=true;
    target->depth_owner->z24_range=target->depth_owner->z16_range=false;
    target->depth_owner->mark_native_depth_write();
    const auto mixed=read(encoder,*target->depth_owner,target->depth_view);
    for(unsigned i=0;i<pixels;++i)
        need(mixed[i]==(i&1u ? 9u : 0xfedcba98u),"raw export preserves untouched saturated cells only");

    // An intervening authored group cannot erase the history of a changed
    // high-bit cell by returning its D32 value to the original saturation.
    encoder=at1HalBeginEncoding(g_device,nullptr);
    depth_clear(encoder,target->depth_view,11.f/16777216.f);
    target->depth_owner->mark_native_depth_write();
    SceneAuthoredDepth next(*target->depth_owner,target->depth_view,width,height,true);
    next.before(encoder);
    depth_clear(encoder,target->depth_view,float(0xffffffu)/16777216.f);
    next.after(encoder);
    const auto changed=read(encoder,*target->depth_owner,target->depth_view);
    need(std::ranges::all_of(changed,[](unsigned value){return value==0xffffffu;}),
         "authored high-bit transition does not resurrect older integer values");
    std::cout<<"Native D32 owner: retained prefix, poisoned raw reuse, saturated history and explicit integer reads preserve depth.\n";
}

void persistent_world_source_fixture(bool native_images=false,unsigned depth_format=0x30u) {
    using namespace live;
    constexpr unsigned width=64,height=32,plane=width*height;
    constexpr unsigned depth=32;
    constexpr Quad shape{2,2,18,17};
    constexpr float shift=24.f;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    hw::scene_reset(true);
    hw::scene_motion_capture(false);
    hw::scene_extent(width,height,width,height);
    auto state=gpu::state(0,PSMCT32,width,height);
    state.prim=3;
    state.ctx[0].zbuf=0x80|(std::uint64_t(depth_format&15u)<<24);
    state.ctx[0].test=0x50000; // Always Z; no blend, alpha test or texture.
    state.ctx[0].scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
    initialize_fixture_target(state);
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
    for(unsigned i=0;i<3;++i) {
        geometry->vertices[i].local={float(shape.x+(i==1 ? shape.w : 0)),
            float(shape.y+(i==2 ? shape.h : 0)),float(depth),1.f};
        geometry->vertices[i].rgba=0x80808080u;
    }
    // The odd and even leg lengths keep pixel centers off the diagonal.
    // Derive every pixel directly from the authored triangle and color.
    using Pixels=std::array<unsigned,plane*3>;
    const auto paint_expected=[shape](Pixels &pixels,unsigned color,float offset,unsigned mask=0) {
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto dx=x+.5-shape.x-offset,dy=y+.5-shape.y;
            if (dx<0 || dy<0 || dx*shape.h+dy*shape.w>=shape.w*shape.h) continue;
            const auto at=y*width+x;
            pixels[at]=(pixels[at]&mask)|(color&~mask);
            pixels[at+plane]=depth;
            pixels[at+2*plane]=std::bit_cast<unsigned>(float(depth)/16777216.f);
        }
    };
    const auto expected_pose=[&](unsigned color,float offset,unsigned mask=0) {
        Pixels result{};
        paint_expected(result,color,offset,mask);
        return result;
    };
    const auto expect_pixels=[](const Pixels &actual,const Pixels &expected,const char *label) {
        const auto [pixel,reference]=std::mismatch(actual.begin(),actual.end(),expected.begin());
        if(pixel==actual.end())return;
        const auto at=unsigned(pixel-actual.begin());
        std::cerr<<label<<": plane="<<at/plane<<" x="<<at%width<<" y="<<(at%plane)/width
                 <<" actual=0x"<<std::hex<<*pixel<<" expected=0x"<<*reference<<std::dec<<'\n';
        need(false,label);
    };
    scene_source::WorldDraw source;
    source.instance=source.resource=77;source.lifetime=55;source.frame=1;
    source.geometry=geometry;source.prim=3;source.space=scene_source::WorldSpace::world;
    source.source.version=scene_source::qmap_version;source.source.kind=scene_source::actor_strip;
    source.source.camera.identity=source.source.camera.generation=source.source.camera.sample=1;
    source.source.camera.view=source.source.camera.projection=identity;
    source.tint=0x80000080u;

    const auto read=[&](At1HalEncoder encoder,const Gen &target) {
        target.depth_owner->ensure_integer(encoder,width,height,target.depth_view);
        std::array<unsigned,plane*3> pixels{};
        const auto output=gpu::make_buffer(sizeof pixels,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        unsigned lane=0;
        for(const auto texture:{target.color,target.depth_owner->integer,target.depth}) {
            auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=texture;
            if(lane==2)from.aspect=At1HalTextureAspect_DepthOnly;
            auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=output;
            to.layout={plane*4ull*lane++,width*4,height};
            const At1HalExtent3D size{width,height,1};
            at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        }
        flush_world_parameters();
        const auto commands=at1HalEncoderFinish(encoder,nullptr);
        need(commands,"finish persistent source pixels");
        at1HalSubmit(g_device,1,&commands);
        at1HalCommandBufferRelease(commands);at1HalEncoderRelease(encoder);
        hw::scene_submitted();
        need(read_replay_buffer(output,sizeof pixels,pixels.data()),"read persistent source color and both Z planes");
        at1HalBufferRelease(output);
        return pixels;
    };
    const auto submitted=[&] {
        hw::scene_prepare();
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        if(const auto compute=hw::scene_encode(encoder,~0u,nullptr,nullptr)) {
            at1HalComputePassEnd(compute);at1HalComputePassRelease(compute);
        }
        return read(encoder,*SC.gen);
    };
    const auto replayed=[&](const WorldInstance &node) {
        auto target=make_gen(width,height,width,height);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        At1HalRenderPassColorAttachment colors[]{AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        colors[0].view=target->color_view;colors[1].view=target->depth_owner->integer_view;
        for(auto &color:colors) {color.loadOp=At1HalLoadOp_Clear;color.storeOp=At1HalStoreOp_Store;}
        auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=target->depth_view;depth.depthLoadOp=At1HalLoadOp_Clear;depth.depthStoreOp=At1HalStoreOp_Store;
        depth.depthClearValue=0.f;
        auto pass=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount=2;pass.colorAttachments=colors;pass.depthStencilAttachment=&depth;
        const auto clear=at1HalEncoderBeginRenderPass(encoder,&pass);
        at1HalRenderPassEnd(clear);at1HalRenderPassRelease(clear);
        if(depth_format==0x32u || depth_format==0x3au)target->depth_owner->native_clear();
        SceneRenderPass world;
        SceneBindings bindings;
        need(record_world_instance(encoder,world,bindings,node,node.source,*target,
                target->color,target->color_view,target->depth_view,false),"render a retained source pose");
        need(world.finish(),"finish retained source draw");
        return read(encoder,*target);
    };
    if(native_images) {
        // Exercise the source-resource receiver and WorldMaterial encoder.
        // Each source ID supplies its immutable pixel and palette versions.
        constexpr unsigned image_bp=320u*32u,palette_bp=328u*32u;
        constexpr unsigned original=0x80315273u,updated=0x806b2517u;
        const auto upload=[&](unsigned bp,unsigned format,unsigned w,unsigned h,
                              const void *bytes,std::size_t count,unsigned part,unsigned bank=0) {
            gpu::publish_image({{0xadeae0,part,bank},w,h,format,
                {static_cast<const std::uint8_t *>(bytes),count}});
        };
        for(bool indexed:{false,true}) {
            gpu::wait_idle();hw::scene_reset(true);reset_native_images();
            hw::scene_extent(width,height,width,height);initialize_fixture_target(state);
            state.ctx[0].tex0=(image_bp+32u)|(1ull<<14)|(std::uint64_t(indexed?PSMT8:PSMCT32)<<20)|
                (1ull<<26)|(1ull<<30)|(1ull<<34)|(std::uint64_t(palette_bp+32u)<<37);
            state.prim=source.prim=3u|16u;
            source.image_source={0xadeae0,0,0};
            source.palette_source={};
            source.frame=1;source.model=identity;source.tint=0x80808080u;
            source.source.camera.view=source.source.camera.projection=identity;
            source.source.camera.sample=1;
            const auto replace=[&](unsigned color,unsigned bank) {
                if(indexed) {
                    const std::array<std::uint8_t,4> indices{};
                    upload(image_bp,PSMT8,2,2,indices.data(),indices.size(),0);
                    const std::array<unsigned,256> entries=[&] {
                        std::array<unsigned,256> value{};value.fill(color);return value;
                    }();
                    upload(palette_bp,PSMCT32,16,16,entries.data(),sizeof entries,1,bank);
                    source.palette_source={{0xadeae0,1,bank},0,256,0,0,
                        scene_source::PaletteSource::Order::index8};
                } else {
                    const std::array<unsigned,4> texels{color,color,color,color};
                    upload(image_bp,PSMCT32,2,2,texels.data(),sizeof texels,0);
                }
            };
            replace(original,0);
            if(indexed) {
                // An independent inherited palette cannot replace the
                // explicit palette bank selected by this World material.
                std::array<unsigned,256> decoy;decoy.fill(0x80e11ab7u);
                gpu::publish_image({{0xadeae0+320u,1,0},16,16,PSMCT32,
                    {reinterpret_cast<const std::uint8_t *>(decoy.data()),sizeof decoy}});
                need(gpu::select_palette({{0xadeae0+320u,1,0},0,256,0,0,scene_source::PaletteSource::Order::index8}),"select independent palette");
            }
            measure_world=true;
            std::vector<std::shared_ptr<const WorldInstance>> held;
            std::vector<Pixels> previous_poses;
            for(unsigned frame=0;frame<4;++frame) {
                const auto offset=frame%2 ? shift : 0.f;
                source.source.camera.view[3][0]=offset;
                ++source.source.camera.sample;++source.frame;
                const auto imports=world_texture_imports;
                gpu::draw_world_geometry(state,source);
                held.push_back(LV.ops.back().world);
                submitted();
                previous_poses.push_back(expected_pose(original,offset));
                expect_pixels(replayed(*held.back()),previous_poses.back(),
                              "native World image follows its camera and exact Z on the covered samples");
                if(frame)need(world_texture_imports==imports,
                              "camera-only World update reimported an unchanged native image");
                for(unsigned prior=0;prior+1<held.size();++prior)
                    need(replayed(*held[prior])==previous_poses[prior],"camera update changed a retained native World pose");
            }
            replace(updated,1);
            ++source.frame;++source.source.camera.sample;
            gpu::draw_world_geometry(state,source);
            const auto changed=LV.ops.back().world;
            submitted();
            const auto current=expected_pose(updated,source.source.camera.view[3][0]);
            need(replayed(*changed)==current,
                 "WorldMaterial did not consume the new native image or palette revision");
            ps2::state::Writer saved_images;
            gpu::image_state(saved_images);
            const auto saved_source=source;
            gpu::retire_images(source.image_source.object);
            hw::scene_world_retire_range(std::uint32_t(source.resource),1);
            for(unsigned prior=0;prior<held.size();++prior)
                need(replayed(*held[prior])==previous_poses[prior],
                     "retired World pose lost its original image, palette, raw Z or float Z");
            replace(0x80edcba9u,2);
            // A new World instance after state replacement resolves the
            // restored resource values independently of retired GPU materials.
            gpu::wait_idle();hw::scene_reset(true);reset_native_images();
            hw::scene_reset(true);hw::scene_extent(width,height,width,height);initialize_fixture_target(state);
            ps2::state::Reader restore_images(saved_images.out.data(),saved_images.out.size());
            gpu::image_state(restore_images);
            source=saved_source;source.instance+=1000;++source.frame;++source.source.camera.sample;
            gpu::draw_world_geometry(state,source);
            const auto restored=LV.ops.back().world;
            submitted();
            need(replayed(*restored)==current,"native registry restore lost the image or selected palette bank");
            measure_world=false;
        }
        std::puts("Native World images: camera-only reuse, explicit palette banks, held poses and native registry restore preserve RGBA/raw/float Z.");
        return;
    }
    gpu::draw_world_geometry(state,source);
    const auto held=LV.ops.back().world; // An older source endpoint remains in use.
    need(bool(held),"published world draw");
    const auto original_pose=expected_pose(source.tint,0);
    auto latest=original_pose;
    source.model[3][0]=shift;source.tint=0x80008000u;++source.frame;
    gpu::draw_world_geometry(state,source);
    paint_expected(latest,source.tint,shift);
    need(submitted()==latest,"two queued poses of one instance preserve both colors and depths");
    source.tint=0x80800000u;++source.frame;
    gpu::draw_world_geometry(state,source);
    paint_expected(latest,source.tint,shift);
    need(submitted()==latest,"a later instance update changes only its current pose");
    for(unsigned frame=0;frame<3;++frame) {
        ++source.frame;
        gpu::draw_world_geometry(state,source);
        need(submitted()==latest,"unchanged resident source preserves every attachment pixel");
    }
    source.tint=0x80808080u;++source.frame;
    state.ctx[0].frame|=0xffull<<32; // New material preserves the previous red channel.
    gpu::draw_world_geometry(state,source);
    paint_expected(latest,source.tint,shift,0xffu);
    need(submitted()==latest,
         "resident material revision preserves its channel mask and unrelated pixels");

    // The presenter retains both endpoints while the next source is
    // admitted. Keep that overlap through several retirements, plus the
    // independently held first pose above, and replay every old endpoint.
    hw::scene_motion_capture(true);
    std::array<std::shared_ptr<const OrderedSceneFrame>,2> endpoints;
    std::array<Pixels,2> endpoint_pixels{};
    const OrderedSceneFrame::WorldKey key{source.lifetime,source.instance};
    constexpr std::array tints{0x80000080u,0x80008000u,0x80800000u,0x80808080u};
    for(unsigned frame=0;frame<12;++frame) {
        source.resource=frame<6 ? 177 : 178;
        source.model[3][0]=frame%2 ? shift : 0.f;
        source.tint=tints[frame%tints.size()];
        ++source.frame;
        const auto mask=frame%3==1 ? 0xffu : 0u;
        state.ctx[0].frame=(state.ctx[0].frame&0xffffffffull)|(std::uint64_t(mask)<<32);
        gpu::draw_world_geometry(state,source);
        // Establish the same ordered native tape that a source-owned clear
        // starts. The real encoder captures this admitted World action.
        auto &draw=LV.ops.back();
        draw.picture_layout=77;
        motion_begin_native(*draw.g,draw);
        submitted();
        need(SC.gen->motion && SC.gen->motion->native,"source captured its native motion tape");
        std::shared_ptr<const OrderedSceneFrame> next=std::move(SC.gen->motion->native);
        SC.gen->motion.reset();
        const auto current=expected_pose(source.tint,source.model[3][0],mask);
        expect_pixels(replayed(*next->world_nodes.at(key)),current,
                      "captured pose uses its current transform, material and both depths");
        if(frame==6) hw::scene_world_retire_range(177,1);
        for(unsigned endpoint=0;endpoint<endpoints.size();++endpoint) if(endpoints[endpoint])
            need(replayed(*endpoints[endpoint]->world_nodes.at(key))==endpoint_pixels[endpoint],
                 "both retained endpoints stay pixel exact across reuse, material replacement and resource retirement");
        endpoints[frame%endpoints.size()]=std::move(next);
        endpoint_pixels[frame%endpoints.size()]=current;
    }
    hw::scene_motion_capture(false);
    hw::scene_world_retire_range(77,1);
    hw::scene_world_retire_range(177,2);
    need(replayed(*held)==original_pose,
         "held pose keeps its original pixels and GPU resources after later draws and retirement");
    std::puts("Persistent World source: queued poses, cycling captured endpoints and an older held pose preserve exact color/raw/float depth.");
}

void partial_replay_snapshot_pixels() {
    using namespace live;
    constexpr unsigned width=3200,height=1800;
    constexpr unsigned rgba=0x76543210u,raw_z=0xfedcba98u;
    hw::scene_extent(width,height,width,height);
    auto source=make_gen(width,height,width,height);
    const auto scratch=native_replay_scratch(width,height);
    need(source && scratch,"allocate the replay fixture");

    constexpr std::string_view code=R"WGSL(
@group(0) @binding(0) var color: texture_2d<f32>;
@group(0) @binding(1) var depth: texture_2d<u32>;
@group(0) @binding(2) var<storage,read_write> result: array<vec2u>;
@compute @workgroup_size(1) fn sample() {
    let points=array(vec2i(17,11),vec2i(23,37),vec2i(18,11),vec2i(3199,1799));
    for (var i=0u;i<4u;i++) {
        let c=vec4u(round(textureLoad(color,points[i],0)*255.0));
        result[i]=vec2u(c.r|(c.g<<8u)|(c.b<<16u)|(c.a<<24u),textureLoad(depth,points[i],0).x);
    }
}
)WGSL";
    auto shader=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    shader.code={code.data(),code.size()};
    const auto module=at1HalCompileShader(g_device,&shader);
    auto desc=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    desc.compute.module=module;desc.compute.entryPoint={"sample",6};
    const hal_test::NativePipelineLayout owner(g_device,{{
        hal_test::image_binding(0,At1HalTextureSampleType_UnfilterableFloat),
        hal_test::image_binding(1,At1HalTextureSampleType_Uint),
        hal_test::buffer_binding(2,At1HalBufferBindingType_Storage)}});
    desc.layout=owner.value;
    const auto pipeline=at1HalDeviceCreateComputePipeline(g_device,&desc);
    need(module && pipeline,"compile the replay pixel reader");
    const auto layout=at1HalComputePipelineGetBindGroupLayout(pipeline,0);
    using Pixel=std::array<unsigned,2>;
    using Readback=std::array<Pixel,4>;
    const auto result=gpu::make_buffer(sizeof(Readback),At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc);
    At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
    for(unsigned i=0;i<std::size(entries);i++) entries[i].binding=i;
    const auto &shadow=*LV.replay_scratch.shadow;
    entries[0].textureView=shadow.view;
    entries[1].textureView=scratch->depth_owner->snapshot_view;
    entries[2].buffer=result;entries[2].size=sizeof(Readback);
    auto binds=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    binds.layout=layout;binds.entryCount=std::size(entries);binds.entries=entries;
    const auto group=at1HalDeviceCreateBindGroup(g_device,&binds);
    need(group,"bind the real private replay snapshots");

    const auto run=[&](unsigned x,unsigned y,bool first) {
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        if(first) {
            At1HalRenderPassColorAttachment planes[]{
                AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            planes[0].view=source->color_view;
            planes[0].clearValue={16./255,50./255,84./255,118./255};
            planes[1].view=source->depth_owner->integer_view;
            planes[1].clearValue={double(raw_z),0,0,0};
            for(auto &plane:planes) {
                plane.loadOp=At1HalLoadOp_Clear;plane.storeOp=At1HalStoreOp_Store;
            }
            auto pass_desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
            pass_desc.colorAttachmentCount=2;pass_desc.colorAttachments=planes;
            const auto pass=at1HalEncoderBeginRenderPass(encoder,&pass_desc);
            need(pass,"write the reference color and exact Z planes");
            at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
        }
        const auto copy=[&](At1HalTexture src,At1HalTexture dst) {
            auto a=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,b=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            a.texture=src;b.texture=dst;a.origin=b.origin={x,y,0};
            const At1HalExtent3D pixel{1,1,1};
            at1HalEncoderCopyTextureToTexture(encoder,&a,&b,&pixel);
        };
        copy(source->color,shadow.texture);
        copy(source->depth_owner->integer,scratch->depth_owner->snapshot);
        const auto pass=at1HalEncoderBeginComputePass(encoder,nullptr);
        at1HalComputePassSetPipeline(pass,pipeline);
        at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,1,1,1);
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        const auto commands=at1HalEncoderFinish(encoder,nullptr);
        need(commands && at1HalSubmit(g_device,1,&commands),"submit partial replay and readback");
        at1HalCommandBufferRelease(commands);at1HalEncoderRelease(encoder);
        Readback pixels{};
        need(read_replay_buffer(result,sizeof pixels,pixels.data()),"map the replay pixel results");
        return pixels;
    };

    const Pixel copied{rgba,raw_z},untouched{0,0};
    need(run(17,11,true)==Readback{copied,untouched,untouched,untouched},
         "first partial replay copy did not preserve payload and zero untouched RGBA/Z");
    need(run(23,37,false)==Readback{copied,copied,untouched,untouched},
         "next partial replay copy lost prior coverage or changed untouched RGBA/Z");
    at1HalBindGroupRelease(group);at1HalBufferRelease(result);at1HalBindGroupLayoutRelease(layout);
    at1HalComputePipelineRelease(pipeline);at1HalShaderModuleRelease(module);
    std::puts("PASS 3200x1800 private replay snapshots: first partial RGBA/R32Uint copy, zero outside, and preservation across submissions.");
}

void recycled_color_scratch_fixture(unsigned width,unsigned height,bool two_snapshots) {
    using namespace live;
    constexpr unsigned rgb0=0x4f32a175, rgb1=0xc84d12e9, rgb2=0x8276df13;
    constexpr unsigned raw_z=0x9ab34121;
    constexpr unsigned logical_w=640,logical_h=448;
    hw::scene_reset(true);
    hw::scene_extent(width,height,logical_w,logical_h,true);
    auto gen=make_gen(width,height,logical_w,logical_h);
    auto other=make_gen(width,height,logical_w,logical_h);
    need(gen && gen->depth_owner && other && other->depth_owner,"native backing for recycle fixture");
    if(two_snapshots) make_source_snapshot(*gen);
    need(!two_snapshots || gen->source_snapshot_view,"frozen source allocation");
    const auto seed=[](Gen &target,std::array<unsigned,2> colors,unsigned depth) {
        auto write=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        auto row=AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        const At1HalExtent3D row_size{2,1,1},pixel_size{1,1,1};
        write.texture=target.color;
        row.bytesPerRow=sizeof colors;row.rowsPerImage=1;
        at1HalQueueWriteTexture(g_device,&write,colors.data(),sizeof colors,&row,&row_size);
        write.texture=target.depth_owner->integer;
        row.bytesPerRow=sizeof depth;
        at1HalQueueWriteTexture(g_device,&write,&depth,sizeof depth,&row,&pixel_size);
    };

    constexpr std::string_view shader=R"WGSL(
@group(0) @binding(0) var before: texture_2d<f32>;
@group(0) @binding(1) var source: texture_2d<f32>;
@group(0) @binding(2) var depth: texture_2d<u32>;
@group(0) @binding(3) var<storage,read_write> words: array<u32>;
fn pack(x: vec4f) -> u32 {
    let b=vec4u(round(x*255.0));
    return b.x|(b.y<<8u)|(b.z<<16u)|(b.w<<24u);
}
@compute @workgroup_size(1) fn recycle_check() {
    words[0]=pack(textureLoad(before,vec2i(0,0),0));
    words[1]=pack(textureLoad(source,vec2i(1,0),0));
    words[2]=textureLoad(depth,vec2i(0,0),0).x;
}
)WGSL";
    auto module_desc=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    module_desc.code = {shader.data(),shader.size()};
    const auto module=at1HalCompileShader(g_device,&module_desc);
    auto pipeline_desc=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.compute.module=module;pipeline_desc.compute.entryPoint={"recycle_check",13};
    const hal_test::NativePipelineLayout owner(g_device,{{
        hal_test::image_binding(0,At1HalTextureSampleType_UnfilterableFloat),
        hal_test::image_binding(1,At1HalTextureSampleType_UnfilterableFloat),
        hal_test::image_binding(2,At1HalTextureSampleType_Uint),
        hal_test::buffer_binding(3,At1HalBufferBindingType_Storage)}});
    pipeline_desc.layout=owner.value;
    const auto pipeline=at1HalDeviceCreateComputePipeline(g_device,&pipeline_desc);
    const auto layout=at1HalComputePipelineGetBindGroupLayout(pipeline,0);
    const auto record=[&](At1HalEncoder encoder,Gen &target,At1HalTextureView frozen) {
        auto &copy=push_op(LOp::Copy,&target);
        copy.rect[2]=2;copy.rect[3]=1;
        if (const auto pass=scene_encode(encoder,~0u,nullptr,nullptr)) {
            at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        }
        const auto *shadow=scene_shadow(target,false);
        need(shadow,"destination copied by scene recording");
        const auto read=gpu::make_buffer(3*sizeof(unsigned),At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc);
        At1HalBindGroupEntry entries[4];
        for(unsigned i=0;i<4;++i) {entries[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;}
        entries[0].textureView=shadow->view;
        entries[1].textureView=frozen ? frozen : shadow->view;
        entries[2].textureView=target.depth_owner->integer_view;
        entries[3].buffer=read;entries[3].size=AT1_HAL_WHOLE_SIZE;
        auto group_desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        group_desc.layout=layout;group_desc.entryCount=4;group_desc.entries=entries;
        const auto group=at1HalDeviceCreateBindGroup(g_device,&group_desc);
        const auto pass=at1HalEncoderBeginComputePass(encoder,nullptr);
        at1HalComputePassSetPipeline(pass,pipeline);
        at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,1,1,1);
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        at1HalBindGroupRelease(group);
        return read;
    };
    const auto submit=[](At1HalEncoder encoder) {
        const auto commands=at1HalEncoderFinish(encoder,nullptr);
        need(commands,"finish destination shadow commands");
        at1HalEncoderRelease(encoder);
        scene_submitted();
        at1HalSubmit(g_device,1,&commands);
        at1HalCommandBufferRelease(commands);
    };

    seed(*gen,{rgb0,rgb1},raw_z);
    seed(*other,{rgb1,rgb2},raw_z+1);
    auto encoder=at1HalBeginEncoding(g_device,nullptr);
    if (two_snapshots) {
        auto &copy=push_op(LOp::SourceCopy,gen.get());
        copy.rect[0]=1;copy.rect[2]=copy.rect[3]=1;
    }
    scene_shadow_allocations=0;
    measure_scene_shadow=true;
    const auto a=record(encoder,*gen,gen->source_snapshot_view);
    const auto b=record(encoder,*other,gen->source_snapshot_view);
    LV.retired.push_back(std::move(gen));
    submit(encoder);

    // Queue the next publication before waiting for the previous GPU reads.
    auto next=make_gen(width,height,logical_w,logical_h);
    need(bool(next),"native color target admitted after retirement");
    seed(*next,{rgb2,rgb0},raw_z+2);
    encoder=at1HalBeginEncoding(g_device,nullptr);
    if(two_snapshots) {
        make_source_snapshot(*next);
        need(next->source_snapshot_view,"new frozen source uses handed-off storage");
        auto &copy=push_op(LOp::SourceCopy,next.get());
        copy.rect[0]=1;copy.rect[2]=copy.rect[3]=1;
    }
    const auto c=record(encoder,*next,next->source_snapshot_view);
    submit(encoder);
    measure_scene_shadow=false;
    need(scene_shadow_allocations==1,"only the first destination shadow needs allocation; the next frozen source reuses its storage");

    at1HalBindGroupLayoutRelease(layout);
    at1HalComputePipelineRelease(pipeline);at1HalShaderModuleRelease(module);
    const std::array buffers{a,b,c};
    const std::array expected{std::array{rgb0,rgb1,raw_z},std::array{rgb1,two_snapshots ? rgb1 : rgb2,raw_z+1},
                              std::array{rgb2,rgb0,raw_z+2}};
    for (unsigned i=0;i<buffers.size();++i) {
        std::array<unsigned,3> words{};
        need(read_replay_buffer(buffers[i],sizeof words,words.data()) && words==expected[i],
             "alternating targets changed destination color, frozen source color or Z");
        at1HalBufferRelease(buffers[i]);
    }
    std::cout<<"recycled "<<width<<"x"<<height<<" destination_shadow_allocations="<<scene_shadow_allocations
             <<" old_color_and_depth_reads_exact=9"<<std::endl;
}

void split_z16s_seed_fixture() {
    using namespace live;
    constexpr unsigned w=64,h=8,layout=411;
    constexpr unsigned pixels=w*h,color_bytes=pixels*4;
    using Target=::at1::wgpu_scene::HeldSceneTarget;
    const At1HalExtent3D extent{w,h,1};
    hw::scene_reset(true);
    hw::scene_extent(w,h,w,h);
    hw::scene_motion_capture(true);
    auto source=make_gen(w,h,w,h);
    auto &z=*source->depth_owner;
    const auto texture=[&](At1HalTextureFormat format,At1HalTextureUsage usage) {
        auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        desc.size=extent;desc.format=format;desc.usage=usage;
        return std::shared_ptr<std::remove_pointer_t<At1HalTexture>>(at1HalDeviceCreateTexture(g_device,&desc),at1HalTextureRelease);
    };
    const auto output_color=texture(At1HalTextureFormat_RGBA8Unorm,
        At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst|At1HalTextureUsage_TextureBinding);
    const auto output_depth=texture(At1HalTextureFormat_Depth32Float,
        At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst);
    const auto output=Target::retain({layout,w,h},991,output_color.get(),output_depth.get(),0xffffff,source->x_scale);
    const auto scratch=native_replay_scratch(w,h);
    need(bool(output) && scratch,"exclusive replay target");
    const auto submit=[&](At1HalEncoder enc,bool handoff=true) {
        const auto cmd=at1HalEncoderFinish(enc,nullptr);
        at1HalSubmit(g_device,1,&cmd);
        at1HalCommandBufferRelease(cmd);at1HalEncoderRelease(enc);
        if(handoff) scene_submitted();
    };
    using Image=std::array<unsigned,pixels>;
    struct Captured {
        std::shared_ptr<OrderedSceneFrame::Seed> seed;
        Image rgba,raw,depth;
    };
    const auto capture=[&](unsigned tag,std::optional<SeedDepthValue> known,bool stale=false,bool admitted=true) {
        Captured c;
        const auto raw=known ? known->raw : 342u;
        // Deliberately keep independent fixed-function float Z in raw-only
        // mode. A wrong attempt to derive both planes changes this value.
        const auto float_z=known && known->float_known ? float(raw)/16777216.f : 0.375f;
        for(unsigned i=0;i<pixels;++i) {
            // Distinct stored alpha survives the CT24 RGB overwrite and
            // must travel in the prefix RGBA copy even for known Z.
            c.rgba[i]=(tag*0x1e2c31u&0xffffffu)|((17u+53u*i)&255u)<<24;
            c.raw[i]=known ? raw : raw+i;
            c.depth[i]=std::bit_cast<unsigned>(float_z);
        }
        const auto write=[&](At1HalTexture dst,const Image &data) {
            auto to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;to.texture=dst;
            auto rows=AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;rows.bytesPerRow=w*4;rows.rowsPerImage=h;
            at1HalQueueWriteTexture(g_device,&to,data.data(),sizeof data,&rows,&extent);
        };
        write(source->color,c.rgba);write(z.integer,c.raw);
        const auto enc=at1HalBeginEncoding(g_device,nullptr);
        auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=z.view;depth.depthLoadOp=At1HalLoadOp_Clear;depth.depthStoreOp=At1HalStoreOp_Store;
        depth.depthClearValue=float_z;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;desc.depthStencilAttachment=&depth;
        const auto pass=at1HalEncoderBeginRenderPass(enc,&desc);
        at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);

        LOp draw{};draw.picture_layout=layout;draw.motion_epoch=LV.motion_epoch;
        ++z.motion_revision;
        z.seed_depth_prefix={{LV.motion_epoch,layout},z.motion_revision-unsigned(stale),known};
        motion_begin_native(*source,draw);
        const auto before=seed_copies;
        measure_seed=true;
        const bool captured=motion_snapshot_seed(enc,*source);
        measure_seed=false;
        need(captured==admitted,"bounded seed capture");
        if (!captured) {
            need(seed_copies==before,"refused seed cannot copy");
            submit(enc);
            return c;
        }
        c.seed=std::exchange(source->motion->native->seed,{});
        need(c.seed->color,
            "default/known seed planes follow current revision");
        submit(enc);
        return c;
    };
    const auto replay=[&](const Captured &c) {
        const auto enc=at1HalBeginEncoding(g_device,nullptr);
        seed_init_copies=seed_init_clears=0;
        measure_seed_init=true;
        need(record_motion_seed(enc,*c.seed,*output,*scratch->depth_owner),"record exact split seed");
        measure_seed_init=false;
        scratch->depth_owner->ensure_integer(enc,w,h,output->views().depth);
        const auto values=gpu::make_buffer(3ull*color_bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const std::array planes{output->color(),scratch->depth_owner->integer,output->depth()};
        for(unsigned i=0;i<planes.size();++i) {
            auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=planes[i];
            if(i==2) from.aspect=At1HalTextureAspect_DepthOnly;
            auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=values;to.layout={std::uint64_t(i)*color_bytes,w*4,h};
            at1HalEncoderCopyTextureToBuffer(enc,&from,&to,&extent);
        }
        submit(enc,false);
        std::array<Image,3> result{};
        need(read_replay_buffer(values,sizeof result,result.data()) &&
             result==std::array{c.rgba,c.raw,c.depth},"every replayed seed RGBA/raw/float bit exact");
        at1HalBufferRelease(values);
    };
    auto unknown=capture(1,{});
    const auto endpoint=capture(2,SeedDepthValue{517,true});
    const auto unused=capture(3,SeedDepthValue{109,false});
    std::vector<Captured> future;
    for (unsigned i=1;i<host_presentation::retained_source_capacity;++i)
        future.push_back(capture(10+i,SeedDepthValue{std::uint16_t(200+i),true}));
    const auto before_overflow=seed_allocations;
    const auto overflow=capture(4,SeedDepthValue{63,true},true,false);
    need(!overflow.seed && seed_allocations==before_overflow,
         "leased seeds exhaust the pool without overflow allocations");
    replay(unknown); replay(endpoint);
    // This endpoint had no reader before the pool filled. Its first reader
    // still sees the original raw and independently copied float Z.
    replay(unused);
    replay(future.back());
    unknown.seed.reset();
    auto pair=capture(5,SeedDepthValue{0,true});

    replay(pair); pair.seed.reset();
    auto raw=capture(6,SeedDepthValue{51,false});
    replay(raw);
    raw.seed.reset();
    const auto full=capture(7,{});
    replay(full);
    replay(endpoint); replay(unused);
    hw::scene_motion_capture(false);
    std::puts("split Z16S seed: exact unknown/pair/raw transitions, unclaimed old endpoints and CT24 alpha");
}

void seed_pool_fixture() {
    hw::scene_motion_capture(true);
    const auto submit=[](At1HalEncoder encoder) {
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        at1HalSubmit(g_device,1,&command);
        at1HalCommandBufferRelease(command);
        at1HalEncoderRelease(encoder);
        hw::scene_submitted();
    };
    const auto begin_prefix=[&](At1HalEncoder encoder,live::Gen &g,unsigned token,std::uint64_t layout,bool admitted=true) {
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        At1HalRenderPassColorAttachment cs[]{AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        cs[0].view=g.color_view; cs[0].clearValue={double(token&255)/255,0,0,1};
        cs[1].view=g.depth_owner->integer_view; cs[1].clearValue={double(token),0,0,0};
        for (auto &c:cs) { c.loadOp=At1HalLoadOp_Clear; c.storeOp=At1HalStoreOp_Store; }
        auto z=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        z.view=g.depth_view; z.depthLoadOp=At1HalLoadOp_Clear; z.depthStoreOp=At1HalStoreOp_Store;
        z.depthClearValue=float(token&15)/16.f;
        desc.colorAttachments=cs; desc.colorAttachmentCount=2; desc.depthStencilAttachment=&z;
        const auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);
        at1HalRenderPassEnd(pass); at1HalRenderPassRelease(pass);
        live::LOp op{};
        op.g=&g; op.after=1; op.picture=token; op.picture_layout=layout;
        op.motion_epoch=live::LV.motion_epoch;
        g.motion_clean_color=g.depth_owner->motion_clean_z={op.motion_epoch,layout};
        live::motion_prefix_before_draw(encoder,op,true);
        const bool captured=g.motion && g.motion->native && g.motion->native->seed;
        need(captured==admitted,"bounded production prefix");
        if (!captured) return op;
        auto &t=*g.motion->native;
        // Prefix ownership is independent of the legacy raster command
        // stream. A stable world instance admits the source; this fixture
        // verifies the retained planes, so it does not draw that instance.
        auto instance=std::make_shared<live::WorldInstance>();
        instance->source.object.instance=1;
        instance->source.object.lifetime=1;
        instance->source.object.source.camera.identity=1;
        t.world_nodes.emplace(OrderedSceneFrame::WorldKey{1,1},std::move(instance));
        return op;
    };
    const auto capture=[&](At1HalEncoder encoder,live::Gen &g,unsigned token,std::uint64_t layout) {
        const auto lease=std::make_shared<int>();
        g.sealed_color=lease;
        const auto op=begin_prefix(encoder,g,token,layout);
        live::seal_motion(encoder,op);
        auto frame=hw::take_scene_motion(token,layout);
        need(frame && frame->scene && frame->target,"real sealed native endpoint");
        return std::move(*frame);
    };
    const auto seed=[](const auto &frame) -> const OrderedSceneFrame::Seed & {
        return *static_cast<const OrderedSceneFrame &>(*frame.scene).seed;
    };
    {
        using namespace live;
        constexpr unsigned w=64,h=8,words=w*h;
        hw::scene_extent(w,h,w,h);
        auto abandoned=make_gen(w,h,w,h), retained=make_gen(w,h,w,h);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        begin_prefix(encoder,*abandoned,17,51);
        auto &history=*abandoned->motion;
        const auto sealed=capture(encoder,*retained,18,52); // move the seed pool to the next chart

        constexpr unsigned plane_bytes=words*sizeof(unsigned);
        const auto read=gpu::make_buffer(6ull*plane_bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        unsigned plane=0;
        const auto read_plane=[&](At1HalTexture texture,At1HalTextureAspect aspect=At1HalTextureAspect_All) {
            auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            src.texture=texture; src.aspect=aspect;
            auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
            dst.buffer=read; dst.layout={std::uint64_t(plane_bytes)*plane++,w*4,h};
            const At1HalExtent3D extent{w,h,1};
            at1HalEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        };
        const auto read_seed=[&](const OrderedSceneFrame::Seed &value) {
            read_plane(value.color);
            read_plane(value.exact);
            read_plane(value.depth,At1HalTextureAspect_DepthOnly);
        };
        read_seed(*history.native->seed);
        LV.retired.push_back(std::move(abandoned));
        // Match async source handoff: end the host tape before finishing the
        // queued encoder. Its commands have already bound the old planes.
        hw::scene_submitted();
        const auto reused=make_gen(w,h,w,h);
        need(bool(reused),
             "motion retirement preserves recycled color and depth backing");
        // The presentation consumer can take or record the independently
        // sealed recipe after recycling the abandoned generation.
        read_seed(seed(sealed));
        submit(encoder);

        std::array<unsigned,6*words> pixels{};
        need(read_replay_buffer(read,sizeof pixels,pixels.data()),"read motion planes across recycle handoff");
        const std::array expected{0xff000011u,17u,std::bit_cast<unsigned>(1.f/16),
                                  0xff000012u,18u,std::bit_cast<unsigned>(2.f/16)};
        for (unsigned i=0;i<expected.size();++i)
            need(std::ranges::all_of(std::span(pixels).subspan(i*words,words),
                [&](unsigned value) { return value==expected[i]; }),"recycled motion planes changed pixels");
        at1HalBufferRelease(read);
        std::cout<<"recycled motion history covered "<<4*plane_bytes
                 <<" logical bytes; all old and independently sealed RGBA/raw/float Z pixels exact\n";
    }
    {
        auto a=live::make_gen(64,8,64,8), b=live::make_gen(64,8,64,8), c=live::make_gen(64,8,64,8);
        auto enc=at1HalBeginEncoding(g_device,nullptr);
        std::optional left=capture(enc,*a,17,53);
        const auto right=capture(enc,*b,18,53);
        need(left->target->disjoint(*right.target),"live ends do not alias");
        submit(enc);
        // Hold the old left while a third endpoint captures, then enqueue a
        // reader of every old plane. Drop it and overwrite on the next submit
        // without waiting for GPU completion of that reader.
        enc=at1HalBeginEncoding(g_device,nullptr);
        std::optional third=capture(enc,*c,19,53);
        const auto read=gpu::make_buffer(64*8*4*3,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        unsigned plane=0;
        const At1HalExtent3D extent{64,8,1};
        for (auto t:{seed(*left).color,seed(*left).exact,seed(*left).depth}) {
            auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=t;
            if (plane==2) src.aspect=At1HalTextureAspect_DepthOnly;
            auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=read;
            dst.layout={64*8*4ull*plane++,64*4,8};
            at1HalEncoderCopyTextureToBuffer(enc,&src,&dst,&extent);
        }
        submit(enc);
        left.reset();
        enc=at1HalBeginEncoding(g_device,nullptr);
        // Fill the transport lookahead alongside the two visible endpoints.
        std::vector<SceneMotionFrame> queued;
        unsigned next=20;
        for (unsigned i=3;i<host_presentation::retained_source_capacity+2;++i)
            queued.push_back(capture(enc,*a,next++,53));
        std::optional pending=capture(enc,*a,next++,53);

        pending.reset();
        // This capture has not reached scene_submitted: even without a CPU
        // lease its encoder may still need this storage.
        const auto refused=begin_prefix(enc,*a,next,53,false);
        live::seal_motion(enc,refused);
        need(!hw::take_scene_motion(next++,53),"pending and leased seeds refuse another capture");
        submit(enc);
        std::array<unsigned,64*8*3> pixels{};
        need(read_replay_buffer(read,sizeof pixels,pixels.data()),"read exact old prefix");
        need(pixels[0]==0xff000011 && pixels[64*8]==17 && pixels[64*8*2]==std::bit_cast<unsigned>(1.f/16),
             "old RGBA, integer Z and float Z remain exact across reuse");
        at1HalBufferRelease(read);
        third.reset();
        queued.clear();
        enc=at1HalBeginEncoding(g_device,nullptr);
        capture(enc,*c,next,54);
        submit(enc);
    }

    hw::scene_motion_capture(false);
}

void scene_fork_liveness_fixture() {
    enum class Case { opaque, rebound, prefix, rgb24, depth };
    constexpr unsigned width=64,height=32,plane=width*height;
    constexpr unsigned old_color=0x9a32170du,next_color=0x3e456789u,old_z=123,rect_z=234,world_z=345;
    constexpr Quad depth_rect{4,4,8,8};
    constexpr std::array<scene_source::Vector,3> depth_triangle{{
        {24,4,world_z,1}, {42,4,world_z,1}, {24,16,world_z,1}
    }};
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const auto finish=[](At1HalEncoder encoder) {
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        need(command && at1HalSubmit(g_device,1,&command),"submit fork fixture");
        at1HalCommandBufferRelease(command);at1HalEncoderRelease(encoder);
        scene_submitted();
    };
    const auto encode=[](At1HalEncoder encoder,unsigned upto=~0u) {
        if(auto pass=scene_encode(encoder,upto,nullptr,nullptr)) {
            at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        }
    };
    const auto select=[](unsigned picture) {
        need(scene_picture({fixture_color,width,height,picture},true).width==width,"select fork source");
        auto picture_texture=scene_seal_texture();
        need(bool(picture_texture),"retain fork source");
        return picture_texture;
    };
    const auto emit=[](const State &state,const Quad &quad,unsigned color,unsigned z,unsigned at) {
        auto sprite=make_sprite(quad,color);
        for(auto &vertex:sprite) {vertex.a=color>>24;vertex.z=z;}
        scene_position(at);queue_state(state,sprite,at);
    };
    const auto copy_plane=[](At1HalEncoder encoder,At1HalBuffer output,At1HalTexture texture,
                             unsigned slot,bool depth=false) {
        auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=texture;
        if(depth)src.aspect=At1HalTextureAspect_DepthOnly;
        auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=output;
        dst.layout={slot*plane*4ull,width*4,height};
        const At1HalExtent3D size{width,height,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&src,&dst,&size);
    };
    for(bool capture:{false,true}) for(const auto mode:{Case::opaque,Case::rebound,Case::prefix,Case::rgb24,Case::depth}) {
        scene_reset(true);
        scene_surface_bindings({});
        scene_extent(width,height,width,height);
        scene_motion_capture(capture);
        auto seed=gpu::state(0,PSMCT32,width,height);
        seed.ctx[0].zbuf=0x80u;seed.ctx[0].test=0x30000u;
        emit(seed,{0,0,width,height},old_color,old_z,0);
        const auto held=select(21);
        scene_prepare({});
        const auto initial=at1HalBeginEncoding(g_device,nullptr);
        encode(initial);finish(initial);
        scene_extent(width,height,width,height);
        scene_position(1);

        auto next=seed;
        next.ctx[0].zbuf|=1ull<<32;next.ctx[0].test=0;
        if(mode==Case::rebound)next.ctx[0].native_depth+=32;
        if(mode==Case::prefix)
            need(bool(scene_attachment_for_color(fixture_color).color),"open a distinct preserving prefix");
        if(mode==Case::rgb24) {
            auto image=std::make_shared<at1::hd::Image>();
            image->width=width;image->height=height;image->format=4;
            image->blocks=std::vector<std::uint32_t>(plane,next_color&0xffffffu);
            scene_surface_rgb24(fixture_color,width,height,std::move(image));
        } else if(mode==Case::depth) {
            auto depth=seed;
            depth.ctx[0].frame|=0xffffffffull<<32;
            emit(depth,depth_rect,next_color,rect_z,1);
            auto world_geometry=std::make_shared<scene_source::WorldGeometry>();
            world_geometry->revision=1;world_geometry->count=depth_triangle.size();
            world_geometry->topology=scene_source::WorldTopology::triangles;
            for (unsigned i=0;i<depth_triangle.size();++i)
                world_geometry->vertices[i].local=depth_triangle[i];
            scene_source::WorldDraw world;
            world.lifetime=1;world.resource=2;world.instance=3;world.frame=22;
            world.prim=3;world.geometry=std::move(world_geometry);world.space=scene_source::WorldSpace::world;
            world.source.version=scene_source::qmap_version;world.source.kind=scene_source::qmap_quad;
            auto &camera=world.source.camera;
            camera.identity=camera.generation=camera.sample=1;
            camera.view=camera.projection=identity;
            std::array<unsigned,kSetupWords> setup{};
            make_setup(depth,3,setup.data());
            SceneWorldDraw draw;
            draw.object=std::move(world);draw.setup=setup;
            draw.color_resource=fixture_color;draw.depth_resource=fixture_depth;
            draw.width=width;draw.height=height;
            scene_world_draw(draw);
        } else {
            emit(next,{0,0,width,height},next_color,0,mode==Case::prefix ? 2 : 1);
        }
        const auto selected=select(22);
        const auto current=scene_read_surface(fixture_color);
        need(bool(current),"select the updated source for color and depth readback");
        scene_prepare({});
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto output=gpu::make_buffer(5*plane*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        watched_fork_source=held.color;watched_fork_copies=0;
        if(mode==Case::prefix) {
            encode(encoder,1);
            copy_plane(encoder,output,selected.color,4);
        }
        encode(encoder);
        watched_fork_source=nullptr;
        if (mode==Case::opaque || mode==Case::rebound || (mode==Case::depth && !capture))
            need(watched_fork_copies==0,"a source update without an old-color dependency copied retained color");
        scene_export_depth(encoder,fixture_color);
        copy_plane(encoder,output,held.color,0);
        copy_plane(encoder,output,selected.color,1);
        copy_plane(encoder,output,scene_read_surface(fixture_color).integer,2);
        copy_plane(encoder,output,current.depth,3,true);
        finish(encoder);
        std::array<unsigned,5*plane> pixels{};
        need(read_replay_buffer(output,sizeof pixels,pixels.data()),"read held and overwritten images and exact depth");
        at1HalBufferRelease(output);
        const auto check=[&](unsigned slot,unsigned expected) {
            need(std::ranges::all_of(std::span(pixels).subspan(slot*plane,plane),
                 [&](unsigned word){return word==expected;}),"scene fork corrupted a complete plane");
        };
        check(0,old_color);
        check(1,mode==Case::depth ? old_color : mode==Case::rgb24 ?
            (old_color&0xff000000u)|(next_color&0xffffffu) : next_color);
        if(mode==Case::prefix)check(4,old_color);
        if(mode==Case::depth) {
            const auto &origin=depth_triangle[0];
            const auto dx=depth_triangle[1][0]-origin[0],dy=depth_triangle[2][1]-origin[1];
            for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
                const double cx=x+.5,cy=y+.5;
                const auto tx=cx-origin[0],ty=cy-origin[1];
                const bool triangle=tx>=0 && ty>=0 && tx*dy+ty*dx<dx*dy;
                const bool rectangle=cx>=depth_rect.x && cx<depth_rect.x+depth_rect.w &&
                    cy>=depth_rect.y && cy<depth_rect.y+depth_rect.h;
                const auto z=triangle ? world_z : rectangle ? rect_z : old_z;
                const auto point=y*width+x;
                need(pixels[2*plane+point]==z && pixels[3*plane+point]==std::bit_cast<unsigned>(float(z)/16777216.f),
                     "depth-only raster and World must change only their covered pixels");
            }
        } else {
            const auto z=mode==Case::rebound ? 0u : old_z;
            check(2,z);check(3,std::bit_cast<unsigned>(float(z)/16777216.f));
        }
    }
    enum class ScreenCase { full, clipped, prefix, following };
    constexpr unsigned clip_left=9,clip_top=7,clip_right=width-5,clip_bottom=height-6;
    constexpr unsigned follow_color=0x1101feffu,follow_z=0u;
    const auto color_at=[](unsigned x,unsigned y) {
        const auto alpha=(73*x+91*y+17)&255u;
        return (alpha<<24)|(0x291e00u+(y<<8)+x);
    };
    const auto z_at=[](unsigned x,unsigned y) { return old_z+3*x+17*y; };
    const auto z_bits=[](unsigned z) { return std::bit_cast<unsigned>(float(z)/16777216.f); };
    struct PrefixRead {
        decltype(copy_plane) copy;
        At1HalBuffer output;
        std::array<At1HalTexture,3> planes;
    };
    for(bool capture:{false,true}) for(auto mode:{ScreenCase::full,ScreenCase::clipped,ScreenCase::prefix,ScreenCase::following}) {
        // Use the entire Z16 and byte RGB range in the consecutive-writer
        // case. Its second sprite must use the ordinary material layout.
        const unsigned screen_color=mode==ScreenCase::following ? 0x7f00ff80u : next_color;
        const unsigned screen_z=mode==ScreenCase::following ? 0xffffu : 0x345u;
        scene_reset(true);
        scene_extent(width,height,width,height);
        scene_surface_bindings({SceneSurfaceBinding{fixture_color,fixture_depth,PSMCT24,PSMZ16S,width,height},{}});
        SceneSurfaceValue seed;
        seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
        seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=seed.exact_float=1;
        for(unsigned y=0;y<height;++y) for(unsigned x=0;x<width;++x) {
            seed.color.push_back(color_at(x,y));
            seed.integer.push_back(z_at(x,y));
            seed.depth.push_back(z_bits(z_at(x,y)));
        }
        scene_restore_surface_values({std::move(seed)});
        scene_motion_capture(capture);
        auto draw=gpu::state(0,PSMCT24,width,height);
        draw.ctx[0].zbuf=0x80u|(std::uint64_t(PSMZ16S&15u)<<24);
        draw.ctx[0].test=0x30000u; // depth test always passes and writes
        initialize_fixture_target(draw);
        const auto held=select(21);
        scene_prepare({});
        const auto initial=at1HalBeginEncoding(g_device,nullptr);
        encode(initial);finish(initial);
        scene_extent(width,height,width,height);

        constexpr unsigned planes=7;
        const auto output=gpu::make_buffer(planes*plane*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        if(mode==ScreenCase::clipped) {
            draw.ctx[0].scissor=clip_left|(std::uint64_t(clip_right-1)<<16)|
                (std::uint64_t(clip_top)<<32)|(std::uint64_t(clip_bottom-1)<<48);
        }
        if(mode==ScreenCase::prefix) {
            scene_position(1);
            const auto attachment=scene_attachment_for_color(fixture_color);
            need(bool(attachment.color),"open the CT24 prefix for an ordered reader");
            std::shared_ptr<PrefixRead> read;
            {
                const auto source=scene_read_surface(fixture_color);
                need(bool(source),"borrow the prefix planes");
                // The authored operation uses the active generation at its
                // position. Release the temporary present lease before the draw.
                read=std::make_shared<PrefixRead>(PrefixRead{copy_plane,output,
                    {source.color.color,source.integer,source.depth}});
            }
            need(scene_append(attachment.generation,std::move(read),
                +[](At1HalEncoder encoder,std::span<const void *const> work) noexcept {
                    for(auto entry:work) {
                        const auto &read=*static_cast<const PrefixRead *>(entry);
                        for(unsigned i=0;i<read.planes.size();++i)
                            read.copy(encoder,read.output,read.planes[i],4+i,i==2);
                    }
                },SceneDepthAccess::read_only),"record the ordered CT24 prefix read");
        }

        emit(draw,{0,0,width,height},screen_color,screen_z,mode==ScreenCase::prefix ? 2 : 1);
        if(mode==ScreenCase::following)
            emit(draw,{clip_left,clip_top,clip_right-clip_left,clip_bottom-clip_top},follow_color,follow_z,1);
        const auto selected=select(22);
        const auto current=scene_read_surface(fixture_color);
        need(bool(current),"select CT24 Screen color and depth");
        scene_prepare({});
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto previous_trace=std::exchange(tail_trace::source_frame,mode==ScreenCase::following ? 23u : 22u);
        watched_fork_source=held.color;watched_fork_copies=0;
        encode(encoder);
        watched_fork_source=nullptr;
        tail_trace::source_frame=previous_trace;
        // A correct image alone can hide a regression to the preserving copy.
        if(!capture && (mode==ScreenCase::full || mode==ScreenCase::following))
            need(watched_fork_copies==0,"a proven full CT24 write copied the retained RGBA image");
        scene_export_depth(encoder,fixture_color);
        copy_plane(encoder,output,held.color,0);
        copy_plane(encoder,output,selected.color,1);
        copy_plane(encoder,output,current.integer,2);
        copy_plane(encoder,output,current.depth,3,true);
        finish(encoder);

        std::array<unsigned,planes*plane> pixels{};
        need(read_replay_buffer(output,sizeof pixels,pixels.data()),"read CT24 Screen, retained source and prefix checkpoints");
        at1HalBufferRelease(output);
        for(unsigned y=0;y<height;++y) for(unsigned x=0;x<width;++x) {
            const unsigned i=y*width+x;
            const auto original=color_at(x,y);
            const bool inside=x>=clip_left && x<clip_right && y>=clip_top && y<clip_bottom;
            const bool covered=mode!=ScreenCase::clipped || inside;
            const bool following=mode==ScreenCase::following && inside;
            const auto rgb=following ? follow_color : screen_color;
            const auto expected=covered ? (original&0xff000000u)|(rgb&0xffffffu) : original;
            const auto z=following ? follow_z : covered ? screen_z : z_at(x,y);
            need(pixels[i]==original,"later present changed the held CT24 source");
            need(pixels[plane+i]==expected,"CT24 Screen coverage changed RGB or stored alpha");
            need(pixels[2*plane+i]==z && pixels[3*plane+i]==z_bits(z),"CT24 Screen changed either Z plane");
            if(mode==ScreenCase::prefix)
                need(pixels[4*plane+i]==original && pixels[5*plane+i]==z_at(x,y) &&
                     pixels[6*plane+i]==z_bits(z_at(x,y)),"earlier CT24 reader did not see the original planes");
        }
    }
    scene_motion_capture(false);
    std::puts("PASS SceneFork: full and clipped CT24 Screen preserve stored alpha, both Z planes, ordered readers, and held color");
}

void scene_fork_recycled_color_fixture() {
    using namespace live;
    constexpr unsigned width=3200,height=1800,logical_w=640,logical_h=448;
    constexpr std::array<unsigned,4> colors{0x4f32a175,0xc84d12e9,0x8276df13,0x71abcde0};
    scene_reset(true);
    scene_extent(width,height,logical_w,logical_h);
    SC.gen=make_gen(width,height,logical_w,logical_h);
    need(SC.gen && SC.gen->depth_owner,"allocate QHD125 source attachments");
    SC.gen->color_resource=fixture_color;
    SC.valid=true;
    const auto *const depth=SC.gen->depth_owner.get();
    const auto write=[](At1HalTexture texture,unsigned color) {
        auto dst=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        dst.texture=texture;
        const At1HalTexelCopyBufferLayout layout{0,4,1};
        const At1HalExtent3D pixel{1,1,1};
        at1HalQueueWriteTexture(g_device,&dst,&color,sizeof color,&layout,&pixel);
    };
    const auto submit=[](At1HalEncoder encoder) {
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        need(command && at1HalSubmit(g_device,1,&command),"submit recycled color fixture");
        at1HalCommandBufferRelease(command);
        at1HalEncoderRelease(encoder);
        scene_submitted();
    };
    const auto fork=[&] {
        const auto next=writable_scene(SC.gen.get(),SceneForkReason::world_color);
        need(next && next->depth_owner.get()==depth,"fork shares the working depth owner");
        return next->color;
    };
    const auto finish=[&] {
        scene_prepare({});
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        if (const auto pass=scene_encode(encoder,~0u,nullptr,nullptr)) {
            at1HalComputePassEnd(pass);
            at1HalComputePassRelease(pass);
        }
        submit(encoder);
    };

    write(SC.gen->color,colors[0]);
    const auto present=scene_read_color(fixture_color);
    need(bool(present),"hold the first published color");
    const auto second=fork();
    need(second!=present.color,"preserve the first published color on fork");
    finish();
    write(second,colors[1]);
    auto alias=scene_read_color(fixture_color);
    need(bool(alias),"hold the second color as a readback alias");
    const auto third=fork();
    need(third!=present.color && third!=alias.color,"both leased colors stay independent");
    finish();
    write(third,colors[2]);
    const auto delayed=scene_read_color(fixture_color);
    alias={};
    scene_fork_allocations=0;
    measure_scene_fork_allocations=true;
    const auto fourth=fork();
    measure_scene_fork_allocations=false;
    need(fourth==second && scene_fork_allocations==0,
        "reuse only the released QHD125 color while the other lease is alive");
    finish();
    write(fourth,colors[3]);

    const auto output=gpu::make_buffer(3*sizeof(unsigned),At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    const auto encoder=at1HalBeginEncoding(g_device,nullptr);
    const At1HalExtent3D pixel{1,1,1};
    const std::array images{present.color,delayed.color,fourth};
    for (unsigned i=0;i<images.size();++i) {
        auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        src.texture=images[i];
        auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer=output;
        dst.layout={i*sizeof(unsigned),256,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&src,&dst,&pixel);
    }
    submit(encoder);
    std::array<unsigned,3> result{};
    need(read_replay_buffer(output,sizeof result,result.data()),"read retired and reused color bytes");
    at1HalBufferRelease(output);
    need(result==std::array{colors[0],colors[2],colors[3]},"reuse changed a still-leased color");
    std::puts("PASS QHD125 SceneFork color recycle: released two-submit backing reused, both retained pictures exact.");
}

#include "portrait_dialogue_wgpu.inc"
#include "native_display_resource_pixels.inc"
#include "native_surface_feedback_pixels.inc"
#include "native_source_image_pixels.inc"
#include "native_source_sprite_pixels.inc"
#include "native_surface_capture_pixels.inc"
#endif // AT1_NATIVE_PC_ONLY
#include "../materials/native_pc_materials_pixels.inc"
#ifndef AT1_NATIVE_PC_ONLY
#include "../materials/native_pc_batching_pixels.inc"
#include "../materials/native_pc_geometry_pixels.inc"
#include "../materials/native_pc_depth_domain_pixels.inc"
#include "../materials/native_pc_transition_pixels.inc"
#include "../materials/native_pc_translation_pixels.inc"
#endif

} // namespace
} // namespace ps2::renderer::gpu::hw

#ifndef AT1_NATIVE_PC_ONLY
#include "../textures/resident_texture_alias_wgpu.cpp"
#endif

int main(int argc,char **argv) try {
    // Match the production host's explicit GPU lifetime, including early
    // returns and exceptions. Lazy Vulkan-layer globals can be destroyed
    // before an atexit callback, so GPU teardown must precede process exit.
    struct RendererLifetime {
        ~RendererLifetime() { ps2::renderer::gpu::shutdown(); }
    } renderer_lifetime;
    using namespace ps2::renderer::gpu;
    if (argc==2) {
        const std::string_view fixture=argv[1];
        if(fixture=="native-pc-limited-storage")limited_world_caps=LimitedWorldCaps::storage_buffers;
        if(fixture=="native-pc-no-dynamic-storage")limited_world_caps=LimitedWorldCaps::dynamic_storage;
        if(fixture=="native-pc-no-indirect")limited_world_caps=LimitedWorldCaps::indirect_feature;
        if(fixture=="native-pc-indirect-minimum")limited_world_caps=LimitedWorldCaps::indirect_minimum;
        namespace pso=hw::world_pso_test;
        if(fixture=="native-program-closure")return pso::exercise(false);
        if(fixture=="native-program-immutable-color")return pso::exercise(true);
        if(fixture=="native-program-init-failure")return pso::required_failure();
    }
    need(init(Mode::primary) && g_pc_scene,"headless renderer initialization");
    if(limited_world_caps!=LimitedWorldCaps::none) {
        need(__real_at1HalDeviceHasFeature(g_device,At1HalFeatureName_IndirectFirstInstance),
             "limited-device fixture requires an indirect-capable backing device");
        hw::pc_material_test::limited_device_pixels(limited_world_caps==LimitedWorldCaps::indirect_minimum);
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-atlas-coverage") {
        hw::pc_material_test::atlas_framebuffer_only_coverage();
        hw::pc_material_test::clipped_direct_field_coverage();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-map-interlock") {
        hw::pc_material_test::map_ordered_feedback();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-hip-snapshot-bounds") {
        hw::pc_material_test::hip_snapshot_bounds();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-qmap-raster-depth") {
        hw::pc_material_test::qmap_raster_depth();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-materials") {
        hw::pc_material_test::pixels();
        hw::pc_material_test::overbright();
        hw::pc_material_test::texture_motion();
        return 0;
    }
    if (argc >= 2 && argc <= 4 && std::string_view(argv[1]) == "native-pc-world-bench") {
        const auto warmup=argc>2 ? unsigned(std::stoul(argv[2])) : 1u;
        const auto samples=argc>3 ? unsigned(std::stoul(argv[3])) : 3u;
        need(warmup && warmup<=20 && samples && samples<=100,"bounded World benchmark sample counts");
        hw::pc_material_test::benchmark(warmup,samples);
        return 0;
    }
#ifndef AT1_NATIVE_PC_ONLY
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-batching") {
        hw::pc_batching_test::pixels();
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "native-draw-sample") {
        hw::pc_material_test::draw_sample_telemetry(std::stoul(argv[2]));
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "native-draw-frame") {
        hw::pc_material_test::draw_frame_telemetry(std::stoul(argv[2]));
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-indirect") {
        hw::pc_material_test::indirect_pixels();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-sections") {
        hw::pc_material_test::indirect_sections_pixels();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-depth-domain") {
        hw::pc_material_test::depth_domain();
        hw::pc_material_test::flat_screen_depth_before_world();
        hw::pc_material_test::narrow_depth_pixels();
        hw::pc_material_test::filtered_coverage_pixels();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-transitions") {
        hw::pc_transition_test::coverage_motion();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-translation") {
        hw::pc_translation_test::instance_motion();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "resident-materials") {
        resident_material_pixels();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="native-cold-states") return cold_states();
    if(argc==2 && std::string_view(argv[1])=="authored-batch") return authored_batch();
    if(argc==2 && std::string_view(argv[1])=="authored-capacity") return authored_capacity(32);
    if (argc == 2 && std::string_view(argv[1]) == "battle-party-layout") {
        hw::battle_party_pixels();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "qhd-portrait-dialogue") {
        hw::qhd_portrait_dialogue_pixels();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "retained-pointer-geometry") {
        hw::retained_pointer_geometry_pixels();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="scene-fork-recycled-color") {
        hw::scene_fork_recycled_color_fixture();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="scene-fork-liveness") {
        hw::scene_fork_liveness_fixture();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-persistent-source") {
        hw::persistent_world_source_fixture();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-native-images") {
        for(unsigned format:{0x30u,0x32u,0x3au})hw::persistent_world_source_fixture(true,format);
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="native-surface-feedback") {
        hw::native_surface_feedback_pixels();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="native-display-surfaces") {
        hw::native_display_resource_pixels();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-source-images") {
        hw::native_source_image_pixels();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="native-source-sprites") {
        hw::native_source_sprite_pixels();
        return 0;
    }
    if(argc==2 && (std::string_view(argv[1])=="native-surface-capture" ||
                  std::string_view(argv[1])=="native-surface-capture-2x")) {
        hw::native_surface_capture_pixels();
        return 0;
    }
    if(argc==2 && (std::string_view(argv[1])=="native-depth-owner" ||
                  std::string_view(argv[1])=="native-depth-owner-snapshot")) {
        hw::native_depth_owner_fixture();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="authored-depth") {
        hw::pc_geometry_test::authored_depth();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-floor-clip") {
        hw::pc_geometry_test::floor_clips();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="recycled-motion-history") {
        hw::seed_pool_fixture();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="partial-replay-snapshots") {
        hw::partial_replay_snapshot_pixels();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="split-z16s-seed") {
        hw::split_z16s_seed_fixture();
        return 0;
    }
    const bool color_scratch=argc==2 && std::string_view(argv[1])=="recycled-color-scratch";
    if (argc!=1 && !color_scratch)
        throw std::invalid_argument(std::string("unknown fixture or invalid arguments: ")+argv[1]);
    if (!color_scratch) hw::split_z16s_seed_fixture();
    hw::recycled_color_scratch_fixture(2400,1350,true);
    hw::recycled_color_scratch_fixture(3200,1800,false);
    if (color_scratch) return 0;
    hw::pc_material_test::pixels();
    hw::pc_material_test::overbright();
    hw::pc_material_test::texture_motion();
    hw::pc_geometry_test::floor_clips();
    hw::pc_geometry_test::authored_depth();
    hw::pc_material_test::depth_domain();
    hw::pc_material_test::flat_screen_depth_before_world();
    hw::pc_transition_test::coverage_motion();
    hw::pc_translation_test::instance_motion();
    hw::persistent_world_source_fixture(true);
    hw::persistent_world_source_fixture();
    hw::native_display_resource_pixels();
    hw::native_surface_feedback_pixels();
    hw::native_source_image_pixels();
    hw::native_surface_capture_pixels();
    hw::seed_pool_fixture();
    return 0;
#else
    throw std::runtime_error("expected native-pc-materials or native-pc-world-bench");
#endif
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
