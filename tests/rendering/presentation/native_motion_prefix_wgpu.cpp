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

namespace {
bool measure_seed{};
unsigned seed_allocations{},seed_copies{};
At1HalTexture watched_fork_source{};
unsigned watched_fork_copies{};
bool measure_scene_shadow{};
unsigned scene_shadow_allocations{};
bool measure_seed_init{};
unsigned seed_init_copies{},seed_init_clears{};
bool measure_world{};
bool pc_track_materials{};
unsigned pc_material_draws{};
std::unordered_set<At1HalRenderPipeline> pc_material_pipelines;
unsigned world_color_copies{},world_depth_copies{},world_passes{},world_field_passes{},world_material_groups{};
unsigned world_raster_draws{},world_pipeline_creates{};
std::uint64_t world_color_copy_bytes{},world_depth_copy_bytes{};
At1HalBindGroupLayout watched_world_layout{};
At1HalBuffer watched_field_buffer{};
unsigned field_clear_calls{},field_compute_clears{},world_compute_dispatches{};
std::uint64_t field_clear_bytes{};
At1HalBuffer captured_field_page{};
bool capture_field_page{};
unsigned pose_page_allocations{},pose_uploads{};
unsigned wide_field_uploads{},wide_field_page_starts{},world_direct_resolves{},world_texture_imports{};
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
        world_field_passes+=name=="native field gather" || name=="native ordered field resolve";
    }
    if (measure_seed_init && desc && desc->colorAttachmentCount==1 &&
        desc->colorAttachments[0].loadOp==At1HalLoadOp_Clear) ++seed_init_clears;
    return source_field_begin_pass(encoder,desc);
}
extern "C" void __real_at1HalRenderPassDrawWithState(At1HalRenderPass,const At1HalRenderDrawState *,
        std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_at1HalRenderPassDrawWithState(At1HalRenderPass pass,const At1HalRenderDrawState *state,
        std::uint32_t vertices,std::uint32_t instances,std::uint32_t first,std::uint32_t base_instance) {
    world_raster_draws+=measure_world;
    pc_material_draws+=pc_track_materials && state && pc_material_pipelines.contains(state->pipeline);
    __real_at1HalRenderPassDrawWithState(pass,state,vertices,instances,first,base_instance);
}
extern "C" At1HalRenderPipeline __real_at1HalDeviceCreateRenderPipeline(
    At1HalDevice,const At1HalRenderPipelineDescriptor *);
extern "C" At1HalRenderPipeline __wrap_at1HalDeviceCreateRenderPipeline(At1HalDevice device,
        const At1HalRenderPipelineDescriptor *desc) {
    world_pipeline_creates+=measure_world;
    const auto pipeline=__real_at1HalDeviceCreateRenderPipeline(device,desc);
    if(pipeline && desc && desc->fragment) {
        const auto &entry=desc->fragment->entryPoint;
        const auto name=entry.data ? std::string_view(entry.data,entry.length==AT1_HAL_STRLEN ?
            std::strlen(entry.data) : entry.length) : std::string_view{};
        if(name.starts_with("fs_pc_"))pc_material_pipelines.insert(pipeline);
        else pc_material_pipelines.erase(pipeline);
    }
    return pipeline;
}
extern "C" At1HalBindGroup __real_at1HalDeviceCreateBindGroup(At1HalDevice,const At1HalBindGroupDescriptor *);
extern "C" At1HalBindGroup __wrap_at1HalDeviceCreateBindGroup(At1HalDevice device,const At1HalBindGroupDescriptor *desc) {
    world_material_groups+=measure_world && desc && desc->layout==watched_world_layout;
    return __real_at1HalDeviceCreateBindGroup(device,desc);
}
extern "C" void __real_at1HalEncoderClearBuffer(At1HalEncoder,At1HalBuffer,std::uint64_t,std::uint64_t);
extern "C" void __wrap_at1HalEncoderClearBuffer(At1HalEncoder encoder,At1HalBuffer buffer,
        std::uint64_t offset,std::uint64_t bytes) {
    if (measure_world && buffer==watched_field_buffer) { ++field_clear_calls; field_clear_bytes+=bytes; }
    __real_at1HalEncoderClearBuffer(encoder,buffer,offset,bytes);
}
static At1HalComputePass measured_clear_pass{};
extern "C" At1HalComputePass __real_at1HalEncoderBeginComputePass(At1HalEncoder,const At1HalComputePassDescriptor *);
extern "C" At1HalComputePass __wrap_at1HalEncoderBeginComputePass(At1HalEncoder enc,
        const At1HalComputePassDescriptor *desc) {
    auto pass=__real_at1HalEncoderBeginComputePass(enc,desc);
    measured_clear_pass=nullptr;
    if (measure_world && desc && desc->label.data) {
        const auto label=std::string_view(desc->label.data,desc->label.length==AT1_HAL_STRLEN ?
            std::strlen(desc->label.data) : desc->label.length);
        if (label=="native field direct resolve") ++world_direct_resolves;
        if (label=="native world field clear") measured_clear_pass=pass;
    }
    return pass;
}
extern "C" void __real_at1HalComputePassDispatchWorkgroups(At1HalComputePass,
        std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_at1HalComputePassDispatchWorkgroups(At1HalComputePass pass,
        std::uint32_t x,std::uint32_t y,std::uint32_t z) {
    world_compute_dispatches+=measure_world;
#ifndef AT1_NATIVE_PC_ONLY
    if (measure_world && pass==measured_clear_pass) {
        ++field_clear_calls;
        ++field_compute_clears;
        field_clear_bytes+=std::uint64_t(x)*ps2::renderer::gpu::hw::world_field_clear_group_bytes;
    }
#endif
    __real_at1HalComputePassDispatchWorkgroups(pass,x,y,z);
}
extern "C" At1HalBuffer __real_at1HalDeviceCreateBuffer(At1HalDevice,const At1HalBufferDescriptor *);
extern "C" At1HalBuffer __wrap_at1HalDeviceCreateBuffer(At1HalDevice device,const At1HalBufferDescriptor *desc) {
    auto allocation=*desc;
    if (desc->size==ps2::renderer::gpu::hw::field_sample_bytes &&
        desc->usage==(At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst)) allocation.usage|=At1HalBufferUsage_CopySrc;
    const auto &label=desc->label;
    const auto name=label.data ? std::string_view(label.data,label.length==AT1_HAL_STRLEN ?
        std::strlen(label.data) : label.length) : std::string_view{};
    if (name=="replay world field metadata") allocation.usage|=At1HalBufferUsage_CopySrc;
    pose_page_allocations+=measure_world && name=="replay world uniform";
    return __real_at1HalDeviceCreateBuffer(device,&allocation);
}
extern "C" void __real_at1HalQueueWriteBuffer(At1HalQueue,At1HalBuffer,std::uint64_t,const void *,std::size_t);
extern "C" void __wrap_at1HalQueueWriteBuffer(At1HalQueue queue,At1HalBuffer buffer,std::uint64_t offset,
        const void *data,std::size_t bytes) {
#ifndef AT1_NATIVE_PC_ONLY
    if (measure_world && bytes==sizeof(ps2::renderer::gpu::hw::WideWorldFieldMetadata)) {
        ++wide_field_uploads;
        wide_field_page_starts+=offset==0;
    }
#endif
    __real_at1HalQueueWriteBuffer(queue,buffer,offset,data,bytes);
}
extern "C" At1HalBool __real_at1HalQueueWriteRgba8MipChain(At1HalQueue,At1HalTexture,std::uint32_t,const At1HalRgba8MipData *);
extern "C" At1HalBool __wrap_at1HalQueueWriteRgba8MipChain(At1HalQueue queue,At1HalTexture texture,
        std::uint32_t levels,const At1HalRgba8MipData *mips) {
    const auto uploaded=__real_at1HalQueueWriteRgba8MipChain(queue,texture,levels,mips);
    if (measure_world && uploaded) ++world_texture_imports;
    return uploaded;
}
extern "C" At1HalBool __real_at1HalEncoderSealBufferPrefix(At1HalEncoder,At1HalBuffer,std::uint64_t);
extern "C" At1HalBool __wrap_at1HalEncoderSealBufferPrefix(At1HalEncoder encoder,At1HalBuffer buffer,std::uint64_t bytes) {
    const auto sealed=__real_at1HalEncoderSealBufferPrefix(encoder,buffer,bytes);
    pose_uploads+=measure_world && sealed && bytes && (at1HalBufferGetUsage(buffer)&At1HalBufferUsage_Uniform);
    if (sealed && bytes && capture_field_page && buffer!=captured_field_page &&
        (at1HalBufferGetUsage(buffer)&At1HalBufferUsage_Storage)) {
        if (captured_field_page) at1HalBufferRelease(captured_field_page);
        captured_field_page=buffer;
        at1HalBufferAddRef(buffer);
    }
    return sealed;
}
extern "C" At1HalTexture __real_at1HalDeviceCreateTexture(At1HalDevice,const At1HalTextureDescriptor *);
extern "C" At1HalTexture __wrap_at1HalDeviceCreateTexture(At1HalDevice d,const At1HalTextureDescriptor *desc) {
    seed_allocations+=measure_seed && desc->usage==(At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst);
    scene_shadow_allocations+=measure_scene_shadow && desc->format==At1HalTextureFormat_RGBA8Unorm &&
        desc->usage==(At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst);
    return __real_at1HalDeviceCreateTexture(d,desc);
}

namespace ps2::renderer::gpu::hw {
namespace {
#ifndef AT1_NATIVE_PC_ONLY
// Fixture executor. Production workers must be prewarmed and the single
// optional slot remains occupied until every worker has dropped its encoder.
template<class Output,class Finish>
bool finish_sealed(std::span<Output> ordered,Finish finish) {
    need(!ordered.empty(),"cannot finish an empty replay batch");
    std::vector<std::jthread> workers(ordered.size());
    for (unsigned i=0;i<ordered.size();++i)
        workers[i]=std::jthread([&,i] { ordered[i]=finish(i); });
    for (auto &worker:std::span(workers).first(ordered.size())) worker.join();
    return std::ranges::all_of(ordered,[](const auto &item){return bool(item);});
}

void finish_order_fixture() {
    for (bool fail:{false,true}) {
        std::array<unsigned,4> finished{},completed_in{};
        std::mutex mutex;
        std::condition_variable ready;
        unsigned turn=finished.size();
        const auto complete=finish_sealed(std::span<unsigned>(finished),[&](unsigned i) {
            std::unique_lock lock(mutex);
            ready.wait(lock,[&] {return turn==i+1;});
            completed_in[finished.size()-turn]=i;
            --turn;
            ready.notify_all();
            return fail && i==1 ? 0u : i+1;
        });
        need(completed_in==std::array{3u,2u,1u,0u} && complete==!fail,
             "out-of-order Finish waits for every slot and rejects a missing chunk");
        if (complete) need(finished==std::array{1u,2u,3u,4u},"ready commands retain recording order");
    }
}
using live::OrderedSceneFrame;
constexpr unsigned pw=2560,ph=1792;

void sloped_startup_fixture() {
    // Reconstruct the two effective CT24 states observed at first admit,
    // independently of the startup profile. Z32 selects the sloped path.
    unsigned setup[40]{};
    setup[0]=512u|2048u|8u|32u; // ZTE, COLCLAMP, ABE, masked Z
    setup[3]=1; setup[6]=0x30; // CT24, Z32
    setup[7]=(0x44u<<12)|(1u<<8); // source-over, always
    auto look=classify(setup,true);
    look.sloped_depth=true;
    need(look.ok && pipeline_for(look,false,false),"sloped source-over pipeline refused");
    setup[0]=(setup[0]&~32u)|64u;
    setup[7]=(0x44u<<12)|(2u<<8)|(2u<<4)|5u;
    look=classify(setup,true);look.sloped_depth=true;
    need(look.ok && pipeline_for(look,false,false) && pipeline_for(look,true,false),
         "sloped alpha-failure pipeline refused");
    need(field_pipelines_ok() && field_direct_ok(),"field rendering pipelines unavailable");

}

void world_field_clear_fixture() {
    const auto samples=g_gpu.field_samples;
    constexpr std::array sample{0x7f85e1c2u,0xb0025bacu};
    constexpr std::array<std::uint64_t,3> offsets{0,field_sample_bytes/2,field_sample_bytes-sizeof sample};
    for (const auto offset:offsets) at1HalQueueWriteBuffer(g_queue,samples,offset,sample.data(),sizeof sample);

    // Queue writes stay visible when a recorded clear is discarded.
    auto encoder=at1HalBeginEncoding(g_device,nullptr);
    need(record_world_field_clear(encoder,field_sample_bytes),"encode an abandoned field clear");
    at1HalEncoderRelease(encoder);

    const auto read=[&](std::uint64_t bytes) {
        auto enc=at1HalBeginEncoding(g_device,nullptr);
        if (bytes) need(record_world_field_clear(enc,bytes),"encode the submitted field clear");
        std::array<std::array<unsigned,2>,offsets.size()> actual{};
        auto output=gpu::make_buffer(sizeof actual,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        for (unsigned i=0;i<offsets.size();++i)
            at1HalEncoderCopyBufferToBuffer(enc,samples,offsets[i],output,i*sizeof sample,sizeof sample);
        const auto cmd=at1HalEncoderFinish(enc,nullptr);
        need(cmd,"finish field clear check");
        at1HalSubmit(g_queue,1,&cmd);
        at1HalCommandBufferRelease(cmd);
        at1HalEncoderRelease(enc);
        need(read_replay_buffer(output,sizeof actual,actual.data()),"read field range sentinels");
        at1HalBufferRelease(output);
        return actual;
    };
    need(read(0)==std::array{sample,sample,sample},"canceled encoder leaves all nonzero field words");
    need(read(world_field_clear_group_bytes)==std::array{std::array<unsigned,2>{},sample,sample},
         "bounded dispatch clears only the admitted prefix");
    need(read(field_sample_bytes)==std::array<std::array<unsigned,2>,offsets.size()>{},
         "one ordered dispatch zeros both words at the start, middle and end of the sample arena");
}

template<unsigned width,unsigned height>
void canonical_world_fixture(const auto &stamp,const auto &submit,At1HalRenderPassColorAttachment (&colors)[2],
        At1HalRenderPassDepthStencilAttachment &depth,At1HalRenderPassDescriptor &pass,bool import_only);

void native_depth_owner_fixture() {
    using namespace live;
    constexpr unsigned width=64,height=4,pixels=width*height;
    auto target=make_gen(width,height,width,height);
    auto scratch=make_gen(width,height,width,height);
    const auto submit=[](At1HalEncoder encoder) {
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        need(command,"finish canonical depth fixture");
        at1HalSubmit(g_queue,1,&command);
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
    surface_resampler.restore(g_device,g_queue,encoder,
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
    surface_resampler.restore(g_device,g_queue,encoder,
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
    surface_resampler.restore(g_device,g_queue,encoder,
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

void world_z16_replay_fixture(bool camera_fixture=false,bool fused_wave_fixture=false,bool snapshot_reuse_fixture=false,
        bool storage_fixture=false,bool shared_import_fixture=false,bool floor_fixture=false,
        bool authored_depth_fixture=false,bool motion_pipeline_fixture=false) {
    constexpr unsigned width=64,height=32;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    auto g=live::make_gen(width,height,width,height);
    const auto submit=[](At1HalEncoder encoder) {
        const auto work=at1HalEncoderFinish(encoder,nullptr);
        need(work,"finish world depth fixture");
        at1HalSubmit(g_queue,1,&work);
        at1HalCommandBufferRelease(work);
        at1HalEncoderRelease(encoder);
    };
    // One immutable decoded indexed material. Its modulate texel leaves
    // authored alpha intact and the retail fog stage still affects RGB.
    const auto field_texture=make_sampled_texture(g_device,At1HalTextureFormat_RGBA8Unorm,1,1,1);
    const std::array field_texel{0x80808080u};
    upload_sampled_texture(g_queue,field_texture->texture,0,1,1,field_texel);
    const auto sprite_texture=make_sampled_texture(g_device,At1HalTextureFormat_RGBA8Unorm,4,2,1);
    const std::array samples{0x00101080u,0x20401080u,0x40804010u,0x80902040u,
                             0x20008090u,0x60001070u,0x80206010u,0x80607080u};
    upload_sampled_texture(g_queue,sprite_texture->texture,0,4,2,samples);
    const auto stamp=[&](unsigned id,unsigned depth,unsigned color,unsigned compare,unsigned format,
            bool blend=false,std::optional<unsigned> field_ref=std::nullopt,bool opposite=false,unsigned strips=0,bool sprite=false) {
        auto node=std::make_shared<live::WorldInstance>();
        auto &draw=node->source;
        auto &source=draw.object;
        source.instance=source.resource=id; source.lifetime=1;
        source.source.camera.view=source.source.camera.projection=identity;
        source.space=scene_source::WorldSpace::world;
        auto mesh=std::make_shared<scene_source::WorldGeometry>();
        mesh->revision=1; mesh->count=3; mesh->topology=scene_source::WorldTopology::triangles;
        for (unsigned i=0;i<3;++i) {
            mesh->vertices[i].local={(i==1)!=opposite ? 48.f : 2.f,(i==2)!=opposite ? 28.f : 2.f,float(depth),1.f};
            mesh->vertices[i].rgba=color;
        }
        if (strips) {
            source.space=scene_source::WorldSpace::billboard;
            source.resource=(strips==3 ? 0x5103000000000000ull : 0x5101000000000000ull)|id;
            source.source.anchor={0,0,0,1};
            source.source.billboard={identity[0],identity[1],identity[2]};
            source.source.camera.projection={scene_source::Vector{1024,0,0,0},scene_source::Vector{0,1024,0,0},
                scene_source::Vector{0,0,-1024,0},scene_source::Vector{2097152,2097152,4194304,1024}};
            draw.xy_offset={32768,32768};
            mesh->count=4;mesh->topology=scene_source::WorldTopology::strip;
            constexpr std::array depths{0,13,21,41};
            for(unsigned i=0;i<4;++i) {
                const unsigned corner=strips==2 && i==3 ? 0 : i;
                const int slope=strips==3 ? depths[i] : (strips==4 && (corner&2u) ? 41 : 0);
                mesh->vertices[i].local={corner&1u ? 28.f : 4.f,corner&2u ? 28.f : 4.f,
                    float(4096-int(depth)-slope),1};
                mesh->vertices[i].rgba=i==3 ? color^0x007050a0u : color;
            }
        }
        if (sprite) {
            mesh->count=2;
            mesh->topology=scene_source::WorldTopology::rectangle;
            mesh->vertices[0].local={4,4,3,1};
            mesh->vertices[1].local={52,28,float(depth),1};
            mesh->vertices[0].rgba=0xffffffff;
            mesh->vertices[1].rgba=color;
            mesh->vertices[0].uv={opposite ? 3.75f : .25f,0.f};
            mesh->vertices[1].uv={opposite ? .25f : 3.75f,2.f};
            mesh->vertices[0].fog=0.f;
            mesh->vertices[1].fog=191.f;
        }
        source.geometry=std::move(mesh);
        draw.setup[0]=512u|2048u|8u|1u; // ZTE, COLCLAMP, ABE, IIP
        draw.setup[3]=1; draw.setup[6]=format;
        draw.setup[7]=(compare<<8)|(blend ? 0x44u<<12 : 0u);
        if (field_ref) {
            draw.setup[0]=0xea5eu;
            draw.setup[7]=format==PSMZ16 ? 0x06044215u : 0x05044215u;
            draw.setup[8]=*field_ref;
            draw.setup[14]=0x13u;
            node->texture=sprite ? sprite_texture : field_texture;
            if (sprite) draw.setup[15]=2u|(1u<<8);
        }
        draw.setup[23]=format==0x30u ? ~0u : 0xffffu;
        auto material=std::make_shared<live::WorldMaterial>();
        material->texture=node->texture;
        material->look=classify(draw.setup.data(),true);
        need(material->look.native_compose,"exact integer scene material");
        material->look.sloped_depth=true;
        std::ranges::copy(draw.setup,material->setup.begin());
        if (sprite) material->setup[41]=4u|262144u;
        material->setup[49]=1;
        material->setup[51]=!blend; // CT24 whole-byte source write if (A-B)=0.
        material->buffer=resident_buffer(std::span<const unsigned>(material->setup),At1HalBufferUsage_Storage);
        node->material=std::move(material);
        node->mesh=resident_mesh(source);
        node->state=world_uniform(draw,*g,*node->mesh);
        node->uniform=upload_world_parameters(node->state);
        node->program_uniform=upload_world_model({});
        node->scissor={0,0,width,height};
        return node;
    };
    const auto encoder=at1HalBeginEncoding(g_device,nullptr);
    live::LOp draw{};
    draw.picture_layout=77; draw.motion_clear=std::array<std::uint8_t,4>{2,3,7,154};
    live::motion_begin_native(*g,draw);
    auto &frame=*g->motion->native;

    // Freeze the real paired seed at the last two distinct Z16 codes.
    At1HalRenderPassColorAttachment colors[]{AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view=g->color_view; colors[0].clearValue={2./255,3./255,7./255,154./255};
    colors[1].view=g->depth_owner->integer_view; colors[1].clearValue={65534,0,0,0};
    for (auto &color:colors) { color.loadOp=At1HalLoadOp_Clear; color.storeOp=At1HalStoreOp_Store; }
    auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view=g->depth_view; depth.depthLoadOp=At1HalLoadOp_Clear; depth.depthStoreOp=At1HalStoreOp_Store;
    depth.depthClearValue=65534.f/16777216.f;
    auto pass=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    pass.colorAttachmentCount=2; pass.colorAttachments=colors; pass.depthStencilAttachment=&depth;
    auto clear=at1HalEncoderBeginRenderPass(encoder,&pass);
    at1HalRenderPassEnd(clear); at1HalRenderPassRelease(clear);
    g->depth_owner->exact_float_view=g->depth_owner->z16_range=true;
    need(live::motion_snapshot_seed(encoder,*g),"seed owns certified R32 and float Z16");
    submit(encoder);

    if (shared_import_fixture) {
        canonical_world_fixture<width,height>(stamp,submit,colors,depth,pass,true);
        return;
    }

    auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst;
    desc.format=At1HalTextureFormat_RGBA8Unorm;
    const auto out_color=at1HalDeviceCreateTexture(g_device,&desc);
    desc.format=At1HalTextureFormat_Depth32Float;
    const auto out_depth=at1HalDeviceCreateTexture(g_device,&desc);
    const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({77,width,height},77,out_color,out_depth,0xffffffu);
    at1HalTextureRelease(out_color); at1HalTextureRelease(out_depth);
    need(bool(output),"exclusive world replay sample output");
    const auto add=[&](auto node) {
        frame.world_nodes.emplace(OrderedSceneFrame::WorldKey{1,node->source.object.instance},node);
        frame.actions.emplace_back(OrderedSceneFrame::World(node));
    };
    struct Encoders {
        std::array<At1HalEncoder,4> values{};
        ~Encoders() { for (auto encoder:values) if (encoder) at1HalEncoderRelease(encoder); }
    };
    struct SealedCommands {
        std::array<At1HalCommandBuffer,4> values{};
        ~SealedCommands() { for (auto command:values) if (command) at1HalCommandBufferRelease(command); }
    };
    const auto run=[&](unsigned pieces=1,bool concurrent=false,
            const OrderedSceneFrame *other=nullptr,::at1::scene_motion::Sample time={1,2},bool window_motion=false) {
        Encoders encoders;
        for (auto &encoder:std::span(encoders.values).first(pieces))
            encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto enc=encoders.values[0];
        const auto &right=other ? *other : frame;
        need(frame.prepare_pair(right,enc),"prepare world depth replay");
        world_color_copies=world_depth_copies=world_passes=world_field_passes=world_material_groups=0;
        world_color_copy_bytes=world_depth_copy_bytes=0;
        world_pipeline_creates=0;
        watched_world_layout=g_gpu.world_layout;
        watched_field_buffer=g_gpu.field_samples;
        field_clear_calls=field_compute_clears=0; field_clear_bytes=0;
        measure_world=true;
        const auto used=pieces>1 || window_motion ?
            frame.record_ordered(right,time,std::span(encoders.values).first(pieces),*output) :
            unsigned(frame.record_sample(right,time,enc,*output));
        need(used>0 && used<=pieces,"recorded work exceeds available encoders or lost the frame");
        measure_world=false;




        std::array<unsigned,width*height*3> pixels{};
        // Raw Z is an explicit test readback, not a required output of the
        // normal PC frame. Materialize it at this consumer frontier.
        live::native_replay_scratch(width,height)->depth_owner->ensure_integer(
            encoders.values[used-1],width,height,output->views().depth);
        const auto read=gpu::make_buffer(sizeof pixels,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const At1HalExtent3D extent{width,height,1};
        unsigned plane=0;
        for (auto tex:{output->color(),live::native_replay_scratch(width,height)->depth_owner->integer,output->depth()}) {
            auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=tex;
            if (plane==2) src.aspect=At1HalTextureAspect_DepthOnly;
            auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=read;
            dst.layout={width*height*4ull*plane++,width*4,height};
            at1HalEncoderCopyTextureToBuffer(encoders.values[used-1],&src,&dst,&extent);
        }
        const auto before=queue_submits;
        SealedCommands commands;
        const auto ordered=std::span(commands.values).first(used);
        const auto finish=[&](unsigned i) { return at1HalEncoderFinish(encoders.values[i],nullptr); };
        const auto started=std::chrono::steady_clock::now();
        if (concurrent) need(finish_sealed(ordered,finish),"every chunk finished on the bounded workers");
        else for (unsigned i=0;i<ordered.size();++i) need(ordered[i]=finish(i),"finish ordered replay");
        need(queue_submits==before,"no Finish worker submits a partial pose");
        const auto fence=at1HalSubmit(g_queue,ordered.size(),ordered.data());
        need(fence && queue_submits==before+1,"all chunks consume one queue index");
        if (pieces>1)
            std::cout<<(concurrent ? "Parallel" : "Serial")<<" Finish of "<<pieces<<" chunks: "
                     <<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count()<<" ms including submit.\n";
        need(read_replay_buffer(read,sizeof pixels,pixels.data()),"read all three replay attachments");
        at1HalBufferRelease(read);
        return pixels;
    };
    if (motion_pipeline_fixture) {
        constexpr unsigned witness=8*width+8, plane=width*height;
        const auto window_sample=[&] { return run(1,false,nullptr,{1,2},true); };
        add(stamp(730,65535,0x80685432u,2,0x3a,true,1u));
        const auto warm=window_sample();
        need(!world_pipeline_creates && !world_depth_copies && warm[witness+plane]==65535u,
             "window replay uses startup FB_ONLY Z16S pipelines and keeps the passing depth");
        frame.actions.clear();frame.world_nodes.clear();frame.geometry.reset();

        // Strict greater compares the same inputs here and requires an
        // unprofiled pair of split pipeline states.
        auto node=stamp(731,65535,0x80685432u,2,0x3a,true,1u);
        auto &material=*node->material;
        material.setup[7]=(material.setup[7]&~(3u<<8))|(3u<<8);
        material.look=classify(material.setup.data(),true);
        material.look.sloped_depth=true;
        material.buffer=resident_buffer(std::span<const unsigned>(material.setup),At1HalBufferUsage_Storage);
        add(node);

        const auto cold=at1HalBeginEncoding(g_device,nullptr);
        need(frame.prepare_pair(frame,cold),"prepare the cold World pair");
        const auto before=queue_submits;
        measure_world=true;world_pipeline_creates=0;
        const auto used=frame.record_ordered(frame,{1,2},std::span(&cold,1),*output);
        measure_world=false;
        at1HalEncoderRelease(cold);
        need(!used && !world_pipeline_creates && queue_submits==before,
             "window replay refuses an unprepared World PSO without blocking on the driver or submitting");

        // The same material can still compile on the mandatory source.
        auto source=at1HalBeginEncoding(g_device,nullptr);
        live::SceneBindings source_bindings;
        live::SceneRenderPass source_pass;
        need(live::record_world_instance(source,source_pass,source_bindings,*node,node->source,*g,
                                         g->color,g->color_view,g->depth_view,false) && source_pass.close(),
             "canonical World draw prepares the exact snapshot shaders");
        submit(source);
        const auto snapshot=window_sample();
        need(!world_pipeline_creates && world_depth_copies && snapshot==warm,
             "window replay stays available through the resident exact snapshot and preserves all pixel planes");
        const auto attachment=run();
        need(world_pipeline_creates && !world_depth_copies && attachment==snapshot,
             "explicit offscreen replay can prepare the equivalent attachment specialization");
        std::cout<<"World window samples use resident PSOs and preserve exact color and depth.\n";
        return;
    }
    if (authored_depth_fixture) {
        namespace author=::at1::effect_author;
        constexpr unsigned plane=width*height,inside=4*width+10,outside=4*width+6,terminal_only=4*width+42;
        const auto white=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{255,255,255,255}}});
        auto &renderer=scene_motion_renderer();
        const auto append=[&](author::Material::Blend blend) {
            author::Group effect;
            effect.surfaces={{{0,0,width,height}}};
            effect.images={{1,author::Image::Rgba{white},1,false}};
            const auto quad=[&](int left,int right,std::optional<author::Scissor> clip={}) {
                const auto v=[](int x,int y,int u,int v) { return author::SpriteVertex{16*x,16*y,65537,u,v}; };
                effect.passes.emplace_back(author::ImageQuad{0,1,
                    {v(left,0,0,0),v(right,0,16,0),v(left,height,0,16),v(right,height,16,16)},
                    {{1,0,0,1},blend,{},true},clip});
            };
            quad(8,44,author::Scissor{8,0,31,height-1});
            quad(32,44); // resumes the full chart after a clipped batch
            std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording> work=renderer.prepare(effect,
                {g->color_view,g->depth_view,nullptr,width,height,0xffffffu},{0,255,255});
            need(bool(work),"prepare resident authored effect");
            frame.actions.emplace_back(OrderedSceneFrame::Authored{{},std::move(work)});
        };
        frame.picture=1;
        frame.trace=true;
        const auto replay=[&](author::Material::Blend blend,bool read_exact) {
            frame.actions.clear();frame.world_nodes.clear();frame.geometry.reset();
            const auto probe=stamp(712,65535,0x80685432u,2,0x30);
            if (read_exact) add(stamp(711,65534,0x80685432u,1,0x3a));
            else add(probe);
            append(blend);
            if (read_exact) add(probe);
            return run();
        };
        const auto paired=replay(author::Material::Blend::source_over,true);
        const auto synced=replay(author::Material::Blend::source_over_replace_alpha,true);
        need(paired==synced && (paired[inside]&0xffffffu)==0xffu && (paired[outside]&0xffffffu)==0x685432u &&
             paired[inside+plane]==65537u && paired[outside+plane]==65535u &&
             (paired[terminal_only]&0xffffffu)==0xffu && paired[terminal_only+plane]==65537u,
             "replayed World reads the exact authored depth in order after the scissor transition");
        const auto dead=replay(author::Material::Blend::source_over_replace_alpha,false);
        need((dead[inside]&0xffffffu)==0xffu && (dead[outside]&0xffffffu)==0x685432u &&
             (dead[terminal_only]&0xffffffu)==0xffu &&
             dead[terminal_only+2*plane]==std::bit_cast<unsigned>(65537.f/16777216.f),
             "terminal authored effect retains its visible output and float depth");
        std::cout<<"Replay effects preserve color and float depth, and publish exact Z to the ordered World consumer.\n";
        return;
    }
    if (floor_fixture) {
        // Compare an authored rectangle cut by two source planes against
        // independently constructed, already-clipped geometry. All three
        // attachments must agree, not merely the covered color pixels.
        const auto polygon=[&](bool clipped) {
            auto node=stamp(712,65535,0x80808080u,1,0x3a);
            auto &object=node->source.object;
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*object.geometry);
            mesh->count=4;mesh->topology=scene_source::WorldTopology::fan;
            const float x=clipped ? 4.f : 24.f,y=clipped ? 4.f : 12.f;
            const std::array<scene_source::Vector,4> corners{{
                {x,y,65535.f,1.f},{52.f,y,65535.f,1.f},
                {52.f,28.f,65535.f,1.f},{x,28.f,65535.f,1.f}}};
            for(unsigned i=0;i<4;++i) {
                mesh->vertices[i].local=corners[i];
                mesh->vertices[i].rgba=0x80808080u;
            }
            object.geometry=mesh;
            if(clipped) {
                object.floor_plane_count=2;
                object.floor_planes[0]={1,0,0,-24};
                object.floor_planes[1]={0,1,0,-12};
            }
            node->mesh=resident_mesh(object);
            node->state=world_uniform(node->source,*g,*node->mesh);
            node->uniform=upload_world_parameters(node->state);
            return node;
        };
        add(polygon(true));
        const auto actual=run();
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(actual==run(),"authored floor matches serial composition");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        frame.actions.clear();frame.world_nodes.clear();frame.geometry.reset();
        add(polygon(false));
        const auto expected=run();
        constexpr unsigned inside=18*width+32, outside=8*width+12,plane=width*height;
        need(actual==expected && actual[inside]!=actual[outside] &&
             actual[inside+plane]==65535u && actual[outside+plane]==65534u,
             "authored floor clipping preserves coverage, RGBA and both Z planes");
        // Sampling two plane poses should grow a four-corner input into
        // the independently authored pentagon at the midpoint. Exercise a
        // wholly outside endpoint too, and revisit the midpoint after it.
        const auto oblique=[&](float distance,bool reference) {
            auto node=stamp(712,65535,0x80808080u,1,0x3a);
            auto &object=node->source.object;
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*object.geometry);
            mesh->topology=scene_source::WorldTopology::fan;
            mesh->count=reference ? 5 : 4;
            constexpr std::array<scene_source::Vector,4> quad{{
                {4,4,65535,1},{36,4,65535,1},{36,28,65535,1},{4,28,65535,1}}};
            constexpr std::array<scene_source::Vector,5> pentagon{{
                {8,16,65535,1},{20,4,65535,1},{40,4,65535,1},{40,28,65535,1},{8,28,65535,1}}};
            for(unsigned i=0;i<mesh->count;++i) {
                auto &vertex=mesh->vertices[i];
                vertex.local=reference ? pentagon[i] : quad[i];
                vertex.uv={(vertex.local[0]-(reference ? 8.f : 4.f))/8.f,(vertex.local[1]-4.f)/12.f};
                vertex.rgba=0x80808080u;
            }
            node->texture=node->material->texture=sprite_texture;
            auto &setup=node->material->setup;
            setup[0]|=2u|16u|8192u; // TME, FST, TCC
            setup[15]=2u|(1u<<8); // 4 x 2 distinct texels
            node->material->buffer=resident_world_material(setup);
            object.geometry=mesh;
            if(!reference) {
                object.model[3][0]=4.f;
                object.floor_plane_count=1;
                object.floor_planes[0]={1,1,0,-distance};
            }
            node->mesh=resident_mesh(object);
            node->state=world_uniform(node->source,*g,*node->mesh);
            node->uniform=upload_world_parameters(node->state);
            return node;
        };
        frame.actions.clear();frame.world_nodes.clear();frame.geometry.reset();
        add(oblique(-32.f,false));
        auto next=frame;
        next.identity=std::make_shared<const unsigned>(0);
        next.world_nodes.at({1,712})=oblique(80.f,false);
        const auto middle=run(1,false,&next,{1,2});
        const auto outside_all=run(1,false,&next,{1,1});
        need(middle==run(1,false,&next,{1,2}),"sampled floor clipping survives an intervening empty pose");
        frame.actions.clear();frame.world_nodes.clear();frame.geometry.reset();
        add(oblique(0.f,true));
        need(middle==run() && middle[inside]!=middle[inside-8] &&
             middle[inside+plane]==65535u && std::ranges::all_of(
                 std::span(outside_all).subspan(plane,plane),[](auto z){return z==65534u;}),
             "interpolated oblique floor preserves the textured pentagon and emits no rejected fan");
        std::puts("Authored and interpolated floor clips match independent geometry and ordered composition.");
        return;
    }
    if (snapshot_reuse_fixture) {
        constexpr unsigned spot=6*width+6,right=6*width+20,plane=width*height;
        const auto reader=[&](unsigned id,unsigned z,unsigned color) {
            auto n=stamp(id,z,color,2,0x30);
            n->material->look.storage_depth=true;
            n->material->look.sloped_depth=false;
            n->material->look.zwrite=false;
            n->scissor={0,0,16,height};
            return n;
        };
        add(reader(1,65534,0x80112233u));
        auto disjoint=stamp(5,65537,0x80332211u,1,0x30);
        disjoint->scissor={16,0,width-16,height};
        add(disjoint);
        add(reader(2,65535,0x80445566u));
        const auto read_only=run();
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(read_only==run(),"grouping retains serial exact Z reuse");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        need(read_only[spot]==0x9a445566u && read_only[spot+plane]==65534u &&
            read_only[spot+2*plane]==std::bit_cast<unsigned>(65534.f/16777216.f),
            "read-only World draws preserve exact Z across a disjoint writer");
        need(read_only[right+plane]==65537u &&
            read_only[right+2*plane]==std::bit_cast<unsigned>(65537.f/16777216.f),
            "disjoint writer must still update both of its depth planes");
        auto overlapping=stamp(3,65536,0x80778899u,1,0x30);
        overlapping->scissor={0,0,16,height};
        add(overlapping);
        add(reader(4,65535,0x80ffffffu)); // Must see Z = 65536, not the stale seed.
        const auto after_write=run();
        need(after_write[spot]==0x9a778899u && after_write[spot+plane]==65536u &&
            after_write[spot+2*plane]==std::bit_cast<unsigned>(65536.f/16777216.f),
            "depth writer invalidates the snapshot before the next reader");
        frame.actions.clear();frame.world_nodes.clear();frame.geometry.reset();
        add(reader(7,65534,0x80665544u)); // Populate the old depth snapshot on the left.
        auto nearer=stamp(8,65536,0x80778899u,1,0x30);
        nearer->scissor={0,0,16,height};
        add(nearer);
        auto projected=reader(9,65535,0x80abcdefu);
        auto local=std::make_shared<scene_source::WorldGeometry>(*projected->source.object.geometry);
        // Authored homogeneous coordinates cover X=10..16. An AABB made
        // with W=1 would copy X=17..35 and leave old Z under the triangle.
        local->vertices[0].local={20.f,4.f,131070.f,2.f};
        local->vertices[1].local={32.f,4.f,131070.f,2.f};
        local->vertices[2].local={20.f,28.f,131070.f,2.f};
        projected->source.object.geometry=std::move(local);
        projected->mesh=resident_mesh(projected->source.object);
        projected->state=world_uniform(projected->source,*g,*projected->mesh);
        projected->uniform=upload_world_parameters(projected->state);
        projected->scissor={0,0,width,height};
        add(projected);
        const auto homogeneous=run();
        constexpr auto covered=4*width+11;
        need(homogeneous[covered]==0x9a778899u && homogeneous[covered+plane]==65536u &&
            homogeneous[covered+2*plane]==std::bit_cast<unsigned>(65536.f/16777216.f),
            "homogeneous World snapshot uses new raw Z at the actual projected pixel");
        std::cout<<"World depth snapshots: disjoint writers, overlapping readers and "
                    "homogeneous vertices preserve expected color/raw/float pixels.\n";
        return;
    }
    if (storage_fixture) {
        frame.seed.reset();
        // Two storage-depth draws have disjoint scissored coverage. The
        // third overlaps the first and must observe both of its writes.
        for (unsigned i=0;i<3;++i) {
            auto node=stamp(1100+i,11+i,0x60303020u+i*0x00100408u,2,0x30,true);
            node->material->look.storage_depth=true;
            node->material->look.sloped_depth=false;
            node->scissor={16u*(i==1),0,16,height};
            add(node);
        }
        const auto grouped=run();
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        const auto serial=run();
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        need(grouped==serial,"grouped storage World preserves RGBA, integer Z and float Z");
        constexpr unsigned spot=6*width+6, right=6*width+20, plane=width*height;
        need(grouped[spot]!=grouped[right] && grouped[spot+plane]==13 && grouped[right+plane]==12,
            "both disjoint areas are painted and the overlap sees its latest raw depth");
        frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
        auto color=stamp(1103,21,0x60602030u,1,0x30,true);
        auto depth=stamp(1104,22,0x60903060u,2,0x30);
        auto newer=stamp(1105,23,0x60903060u,2,0x30);
        color->material->look.zwrite=false;
        depth->material->look.mask=0;
        newer->material->look.mask=0;
        for (const auto &node:{color,depth,newer}) { node->scissor={0,0,16,height}; add(node); }
        const auto planes=run();
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        const auto serial_planes=run();
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        need(planes==serial_planes && planes[spot]!=planes[right] && planes[spot+plane]==23 &&
            planes[right+plane]==0, "overlapping color-only and Z-only operations share one pass, but the next Z reader waits");
        std::puts("ordered World storage and cross-plane frontiers: two passes vs three, identical RGBA and both Z planes");
        return;
    }
    if (fused_wave_fixture) {
        const auto prepare=[&](bool barrier,unsigned tail=16) {
            frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
            add(stamp(900,65543,0x80704020u,1,0x30));
            for (unsigned i=0;i<16;++i) {
                auto n=stamp(901+i,8+i,0x60406090u+i*0x00050303u,2,0x3a,true,i==2 ? 145u : 50u);
                n->scissor={4,4,42,3};
                add(n);
            }
            if (barrier) {
                auto n=stamp(932,23,0x60603357u,2,0x3a,true);
                n->scissor={4,5,3,3};
                add(n);
            }
            for (unsigned i=0;i<tail;++i) {
                // GEQUAL must see preceding-wave depth. The last zero-alpha
                // write still changes Z at reference zero, with no RGB change.
                const bool last=i+1==tail;
                const auto color=last ? 0x0042815au : 0x6042815au-i*0x00010103u;
                const auto z=tail==16 ? 17+i : 22+2*i;
                auto n=stamp(940+i,z,color,2,0x3a,true,last ? 0u : (i==11 ? 150u : 60u));
                n->scissor={4,5,3,20};
                add(n);
            }
        };
        prepare(false);
        setenv("AT1_WORLD_FIELD_FUSED_WAVES_QA","0",1);
        const auto first=world_direct_resolves;
        const auto split=run();

        const auto second=world_direct_resolves;
        unsetenv("AT1_WORLD_FIELD_FUSED_WAVES_QA");
        const auto joined=run();

        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(joined==split && joined==run(),"fused overlap differs in RGBA, raw or float Z");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        constexpr unsigned plane=width*height;
        need(joined[plane+5*width+5]==32 && joined[plane+5*width+12]==23 &&
             joined[plane+20*width+5]==32 && joined[plane+20*width+12]==65543 &&
             joined[5*width+5]!=joined[5*width+12],
             "fused readback must cover overlap, first-only, second-only and untouched samples");
        prepare(true);
        const auto refused=run();
        setenv("AT1_WORLD_FIELD_FUSED_WAVES_QA","0",1);
        need(refused==run(),"unsupported World material must close the fused frontier");
        std::cout<<"Adjacent World waves across fusion options: "
                   "exact RGBA/raw Z16S/float Z and an ineligible ordered boundary.\n";
        unsetenv("AT1_WORLD_FIELD_FUSED_WAVES_QA");
        prepare(false,3);
        setenv("AT1_WORLD_FIELD_RESIDUAL_QA","0",1);
        const auto baseline=run();
        const auto before_residual=world_direct_resolves;
        unsetenv("AT1_WORLD_FIELD_RESIDUAL_QA");
        const auto residual=run();

        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(residual==baseline && residual==run(),"adopting residual snapshots changed RGBA, raw or float Z");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        need(residual[plane+5*width+5]==26 && residual[plane+5*width+12]==23 &&
             residual[plane+20*width+5]==26 && residual[plane+20*width+12]==65543,
             "residual readback must cover overlap, first-only, second-only and untouched depths");
        prepare(true,3);
        const auto blocked=run();
        setenv("AT1_WORLD_FIELD_RESIDUAL_QA","0",1);
        need(blocked==run(),"ineligible material blocks short residual adoption");
        std::cout<<"Overlapping residual World draws: "
                   "exact RGBA/raw Z16S/float Z after the Z32 prefix.\n";
        return;
    }
    if (camera_fixture) {
        using namespace live;
        const auto pose=[&](auto &source,unsigned sample,float x,float y) {
            auto &q=source.source;
            q.version=scene_source::qmap_version;q.kind=scene_source::qmap_quad;
            q.anchor={0,0,0,1};q.billboard={identity[0],identity[1],identity[2]};
            auto &camera=q.camera;
            camera.identity=99;camera.generation=1;camera.sample=sample;
            camera.axes=q.billboard;camera.eye={x,y,0,1};camera.bias_zoom={0,0,1,0};
            camera.view=scene_camera::view_from_pose(camera.axes,camera.eye,camera.bias_zoom);
        };
        auto incoming=frame;
        incoming.identity=std::make_shared<const unsigned>(0);
        for(unsigned i=0;i<5;++i) {
            auto left=stamp(i+1,65535,0x801120f0u+i*0x00002a08u,2,0x3a);
            pose(left->source.object,1,0,0);
            left->state=world_uniform(left->source,*g,*left->mesh);
            left->uniform=upload_world_parameters(left->state);
            auto right=std::make_shared<WorldInstance>(*left);
            pose(right->source.object,2,6,i==2 ? 3.f : 0.f);
            if(i==3) right->source.object.tint^=16;
            if(i==4) right->source.object.source.anchor[0]=-0.f;
            add(left);
            incoming.world_nodes.emplace(OrderedSceneFrame::WorldKey{1,i+1},std::move(right));
        }
        Encoders owner;
        owner.values[0]=at1HalBeginEncoding(g_device,nullptr);
        need(frame.prepare_pair(incoming,owner.values[0]),"prepare shared camera pair");
        const auto endpoints=frame.world_endpoints;
        const auto limit=OrderedSceneFrame::camera_pair_limit;
        need(endpoints.size()==5 && endpoints[0].camera_pair==0 && endpoints[1].camera_pair==0 &&
            endpoints[2].camera_pair==1 && endpoints[3].camera_pair==limit && endpoints[4].camera_pair==limit,
            "exact pair shares a lease; different bits and changing object data keep their own paths");
        const auto sample_exact=[&](::at1::scene_motion::Sample phase) {
            frame.world_endpoints=endpoints;
            const auto shared=run(1,false,&incoming,phase);
            for(auto &endpoint:frame.world_endpoints) endpoint.camera_pair=limit;
            need(shared==run(1,false,&incoming,phase),"shared phase equals original RGBA, raw and float bytes");
            return shared;
        };
        const auto early=sample_exact({1,4});
        const auto later=sample_exact({3,4});
        need(early!=later,"moving exact camera changes real raster samples");
        std::puts("camera phase PASS: 3 draws share 2 exact camera pairs, changed tint and signed-zero controls refuse; whole RGBA/raw/float match at two poses");

        frame.actions.clear();frame.world_nodes.clear();frame.geometry.reset();
        incoming.world_nodes.clear();
        incoming.identity=std::make_shared<const unsigned>(0);
        for (unsigned i=0;i<2;++i) {
            auto left=stamp(i+20,65535,0x801120f0u+i*0x00134307u,2,0x3a);
            auto &draw=left->source;
            auto &source=draw.object;
            pose(source,1,0,0);
            if (i) source.space=scene_source::WorldSpace::billboard;
            draw.setup[0]=512u|2048u|1u; // opaque attachment draw
            draw.setup[7]=1u<<8;
            auto material=std::make_shared<WorldMaterial>(*left->material);
            material->look=classify(draw.setup.data(),true);
            material->look.sloped_depth=true;
            material->setup[0]=draw.setup[0];
            material->setup[7]=draw.setup[7];
            material->setup[51]=0;
            material->buffer=resident_buffer(std::span<const unsigned>(material->setup),At1HalBufferUsage_Storage);
            left->material=std::move(material);
            left->state=world_uniform(draw,*g,*left->mesh);
            left->uniform=upload_world_parameters(left->state);
            auto right=std::make_shared<WorldInstance>(*left);
            auto &end=right->source.object;
            pose(end,2,0,0);
            if (i) end.source.anchor[1]=12.f;
            else end.model[3][0]=16.f;
            add(left);
            incoming.world_nodes.emplace(OrderedSceneFrame::WorldKey{1,i+20},std::move(right));
        }
        need(frame.prepare_pair(incoming,owner.values[0]),"prepare retained translation endpoints");
        const auto gpu_endpoints=frame.world_endpoints;
        const auto sample_translation=[&](::at1::scene_motion::Sample phase) {
            frame.world_endpoints=gpu_endpoints;
            const auto before=pose_uploads;
            const auto gpu_pose=run(1,false,&incoming,phase);
            need(pose_uploads==before,"GPU translations use the already retained endpoint parameters");
            for (auto &endpoint:frame.world_endpoints) endpoint.camera_pair=limit;
            need(gpu_pose==run(1,false,&incoming,phase),"GPU world and billboard translations match CPU pose pixels");
            if (phase.offset_ns>0)
                need(pose_uploads>before,"CPU pose reference uploads the moved instance parameters");
            return gpu_pose;
        };
        const auto at_start=sample_translation({0,1});
        const auto at_middle=sample_translation({1,2});
        const auto at_end=sample_translation({1,1});
        need(at_start!=at_middle && at_middle!=at_end,"retained translations must move the raster");
        std::puts("GPU translation PASS: world and billboard motion matches all three CPU reference planes with no sample-pose upload");
        return;
    }
    constexpr unsigned spot=6*width+6,plane=width*height;
    add(stamp(1,65535,0x801020f0,2,0x3a)); // GreaterEqual passes.
    add(stamp(2,65535,0x80ffffff,3,0x32)); // Greater at equal depth fails.
    add(stamp(3,65534,0x8000ff00,2,0x3a)); // One code below fails.
    add(stamp(4,65535,0x40405010,2,0x3a,true)); // Actual destination blend is still captured.
    const auto paired=run();
    frame.seed->exact_z16=false;
    need(paired==run(),"hardware and integer replay agree in every color, raw Z and float Z pixel");
    need(paired[spot]==0x9a283880u && paired[spot+plane]==65535u &&
         paired[spot+2*plane]==std::bit_cast<unsigned>(65535.f/16777216.f) && paired[0]==0x9a070302u,
         "overlap, strict ties and signed fractional blend match the independent byte oracle");

    {
        auto next=frame;
        next.identity=std::make_shared<const unsigned>(0);
        auto moved=stamp(1,65535,0x801020f0,2,0x3a);
        moved->source.object.model[3][0]+=6.f;
        moved->source.object.tint^=0x10u;
        next.world_nodes.at({1,1})=moved;
        auto cut=stamp(2,65535,0x80ffffff,3,0x32);
        ++cut->source.object.source.camera.generation;
        next.world_nodes.at({1,2})=cut;
        next.world_nodes.erase({1,3});
        Encoders encoders;
        const auto enc=encoders.values[0]=at1HalBeginEncoding(g_device,nullptr);
        need(frame.prepare_pair(next,enc), "publish matching native endpoints in source order");
        const auto held=run(1,false,&next,{0,1});
        need(held==paired,"successor matching changed the left endpoint pixels");
        const auto sampled=run(1,false,&next,{1,2});
        need(sampled==run(1,false,&next,{1,2}),"repeated successor sampling changed attachment pixels");
        need(frame.prepare_pair(frame,enc) && !frame.record_sample(next,{1,2},enc,*output),
             "a replaced successor cannot sample identities from the prior pair");
    }

    // The next replay starts with a clear. A Z32 write can leave high bits
    // that the following Z16 compare must ignore even though float Z sees them.
    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset(); frame.seed.reset();
    add(stamp(5,65543,0x80ffffff,1,0x30));
    add(stamp(6,8,0x80706050,2,0x3a));
    const auto mixed=run();
    need(mixed[spot]==0x9a706050u && mixed[spot+plane]==8u &&
         mixed[spot+2*plane]==std::bit_cast<unsigned>(8.f/16777216.f),
         "wide raw Z write revokes the paired Z16 comparison for later masked reads");
    // The first pair only touches at a scissor edge, so it can share the
    // actual snapshot and render pass. The third primitive blends into the
    // first and must therefore sample a fresh copy of its rectangle.
    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    auto left=stamp(7,11,0x80202080,2,0x30,true);
    auto right=stamp(8,20,0x80008020,2,0x30,true);
    auto over=stamp(9,12,0x40804020,2,0x30,true);
    left->scissor=over->scissor={0,0,16,height};
    right->scissor={16,0,16,height};
    add(left); add(right); add(over);
    const auto grouped=run();
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    const auto serial=run();
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    need(grouped==serial,"ordered disjoint frontier matches every serial RGBA, raw Z and float Z pixel");
    need(grouped[spot]==0x9a503050 && grouped[spot+plane]==12u &&
         grouped[6*width+20]==0x9a008020 && grouped[6*width+20+plane]==20u,
         "both disjoint and overlapping passes produce their ordered colors and Z");

    // Copy the small gap once per plane without changing either frontier.
    left->scissor=over->scissor={4,4,12,10};
    right->scissor={17,4,12,10};
    const auto near_union=run();
    const auto near_color_bytes=world_color_copy_bytes,near_depth_bytes=world_depth_copy_bytes;
    setenv("AT1_WORLD_COPY_SEPARATE_QA","1",1);
    const auto near_separate=run();
    unsetenv("AT1_WORLD_COPY_SEPARATE_QA");
    constexpr unsigned near_gap_bytes=1*10*4;
    need(near_union==near_separate,
         "bounded union saves one command per plane and copies exactly the gap");
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(near_union==run(),"bounded gap union preserves every ordered RGBA, raw and float Z pixel");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");

    // A sparse group shares the pass but exceeds the byte allowance.
    left->scissor=over->scissor={4,4,6,10};
    right->scissor={32,4,6,10};
    const auto sparse_union=run();
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(sparse_union==run(),"sparse group preserves exact output across recording options");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    // Only the absolute cap refuses this larger union.
    const std::array separated_large{scene_snapshot_batch::Rect{0,0,512,1024},
        scene_snapshot_batch::Rect{517,0,512,1024}};
    unsigned large_copies=0;
    scene_snapshot_batch::emit_copy_regions(separated_large,[&](auto){++large_copies;},4096);

    std::cout<<"Resident World unions and sparse gaps preserve exact RGBA/raw Z/float Z.\n";

    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    add(stamp(399,65543,0x80704020u,1,0x30));
    for(unsigned i=0;i<4;++i)
        add(stamp(400+i,100+i,0x40406080u+i,2,0x3a,true,i%2?64u:65u,false,i%2?3:4));
    setenv("AT1_WORLD_FIELD_CLEAR_QA","1",1);
    const auto one_slot=run();
    const auto one_slot_bytes=field_clear_bytes;
    need(one_slot[plane+6*width+6]>=100u && one_slot[plane+20*width+20]>one_slot[plane+6*width+6],
         "the two original triangle interiors retain distinct interpolated Z");
    setenv("AT1_WORLD_FIELD_STRIP_PAIR_QA","0",1);
    const auto two_slots=run();
    unsetenv("AT1_WORLD_FIELD_STRIP_PAIR_QA");
    need(one_slot==two_slots,
         "varying-Z native strips preserve all RGBA and Z pixels across recording options");
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(one_slot==run(),"affine strip gather matches the original ordered triangle painter");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    const auto overlap=stamp(404,120,0x40602050u,2,0x3a,true,64u,false,2);
    add(overlap);
    const auto mixed_slots=run();
    const auto mixed_bytes=field_clear_bytes;
    setenv("AT1_WORLD_FIELD_STRIP_PAIR_QA","0",1);
    const auto unmerged_overlap=run();
    unsetenv("AT1_WORLD_FIELD_STRIP_PAIR_QA");
    unsetenv("AT1_WORLD_FIELD_CLEAR_QA");
    need(mixed_slots==unmerged_overlap,
         "overlapping strip retains both ordered samples next to shared affine lanes");
    std::cout<<"Native varying-Z field strips: exact RGBA/raw Z/float Z across recording options and overlapping strips\n";
    // Stock-shaped Z-varying Qmap strips retain their six original
    // indices through the same affine chart and ordered Z16S field resolve.
    // Widening the lookahead changes only queue command grouping.
    for (bool distant:{false,true}) {
        frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
        add(stamp(440,65543,0x80806040u,1,0x30));
        for (unsigned i=0;i<32;++i) {
            const auto alpha=i%3==0 ? 0x30000000u : 0x64000000u;
            const auto near=(i%5==0 ? 21u : 19u);
            auto node=stamp(441+i,near,alpha|(0x00103050u+i*565u),2,0x3a,true,i%3==1 ? 0u : 64u,false,3);
            if (distant) {
                if (i>=16) node->source.object.source.anchor[0]=30.f;
                node->scissor={i>=16 ? 44u : 6u,6,4,4};
                node->state=world_uniform(node->source,*g,*node->mesh);
                node->uniform=upload_world_parameters(node->state);
            }
            add(node);
        }
        world_compute_dispatches=0;
        const auto bounded=run();
        setenv("AT1_WORLD_FIELD_WIDE_QA","1",1);
        world_compute_dispatches=0;
        need(bounded==run(),"wider stock strip group preserves every color and both depths");

        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(bounded==run(),"wider strip result matches serial overlap and depth order");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        unsetenv("AT1_WORLD_FIELD_WIDE_QA");
    }
    std::cout<<"Native Qmap field width: overlapping and sparse strips preserve every attachment pixel.\n";
    // Three closed command chunks with a short retained suffix after
    // every full widest field group. An explicit depth boundary keeps
    // each physical cut at the same position for both limits.
    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    add(stamp(950,65543,0x80806040u,1,0x30));
    for (unsigned group=0;group<3;++group) {
        for (unsigned i=0;i<33;++i) {
            const auto shade=(i%3==0 ? 0x30000000u : 0x64000000u)|
                             (0x00103050u+(33*group+i)*565u);
            add(stamp(951+33*group+i,19+group,shade,2,0x3a,true,i%3==1 ? 0u : 64u,false,3));
        }
        if (group!=2) frame.actions.emplace_back(OrderedSceneFrame::Copy::depth);
    }
    {
        world_compute_dispatches=0;
        const auto bounded=run(3,true);
        setenv("AT1_WORLD_FIELD_WIDE_QA","1",1);
        world_compute_dispatches=0;
        capture_field_page=true;
        need(bounded==run(3,true),
             "three widened chunks preserve every retained tail color and both depth planes");
        capture_field_page=false;
        std::array<unsigned,4> submitted{};
        need(captured_field_page && read_replay_buffer(captured_field_page,sizeof submitted,submitted.data()),
             "read widened field metadata after submission");
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(bounded==run(3,true),"three widened chunks match every fully serial Z and color plane");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        const auto before=queue_submits;
        {
            Encoders abandoned;
            const auto encoders=std::span(abandoned.values).first(3);
            for (auto &enc:encoders) enc=at1HalBeginEncoding(g_device,nullptr);
            capture_field_page=measure_world=true;
            const auto used=frame.record_ordered(frame,{1,2},encoders,*output);
            need(used>0 && used<=encoders.size(),"record disposable widened work");
            capture_field_page=measure_world=false;
            SealedCommands commands;
            need(finish_sealed(std::span(commands.values).first(used),[&](unsigned i) {
                return at1HalEncoderFinish(encoders[i],nullptr);
            }),"fully finish the unsubmitted widened span");
        }
        std::array<unsigned,4> metadata{};
        need(queue_submits==before && captured_field_page &&
             read_replay_buffer(captured_field_page,sizeof metadata,metadata.data()) &&
             metadata==submitted,"discarding a widened span preserves the prior field metadata");
        at1HalBufferRelease(std::exchange(captured_field_page,nullptr));
        unsetenv("AT1_WORLD_FIELD_WIDE_QA");
    }
    std::cout<<"Widened World chunks preserve exact snapshots and RGBA/raw Z/float Z.\n";
    // Four distant draws straddle the sixteen-entry lookahead. The first
    // fourteen can resolve together, but extending their rectangle to either
    // of the other draws exceeds the same field density limit.
    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    add(stamp(500,65543,0x80806040u,1,0x30));
    for (unsigned i=0;i<18;++i) {
        const bool tail=i>=14;
        auto node=stamp(501+i,8+i,0x80406090u+i,2,0x3a,true,i%2 ? 0u : 65u,tail);
        node->scissor=tail ? std::array<std::uint32_t,4>{40,22,4,4}
                           : std::array<std::uint32_t,4>{2,2,4,4};
        add(node);
    }
    const auto rolling=run();
    constexpr unsigned far=23*width+41;
    need(rolling[plane+3*width+3]==21u && rolling[plane+far]==25u,
         "both field groups retain the last ordered raw depth at their interiors");

    // The explicit compatible-tape fence reproduces draining the whole
    // sixteen-entry window. It changes no attachment data of its own.
    const auto boundary=frame.actions.begin()+1+field_batch_max;
    frame.actions.insert(boundary,OrderedSceneFrame::Copy::depth);
    frame.geometry.reset();
    need(rolling==run(),"rolling suffix preserves every color and depth pixel");
    frame.actions.erase(frame.actions.begin()+1+field_batch_max);
    frame.geometry.reset();
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(rolling==run(),"rolling cap preserves exact RGBA, raw depth and float depth in source order");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    frame.geometry.reset();

    // The overlapping run uses the retail field equation. A wide first
    // write leaves low Z=7. The zero-alpha, zero-AREF shape must update Z,
    // FB_ONLY must keep that Z, and GEQUAL must accept the final tie.
    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    add(stamp(10,65543,0x80ffffff,1,0x30));
    add(stamp(11,8,0x00102030,2,0x3a,true,0u));
    add(stamp(12,12,0x3f102030,2,0x3a,true,64u));
    add(stamp(13,9,0x80b03824,2,0x3a,true,64u));
    add(stamp(14,9,0x4154a618,2,0x3a,true,64u));
    add(stamp(15,8,0xc0f0f0f0,2,0x3a,true,64u));
    capture_field_page=true;
    const auto direct_field=run();
    capture_field_page=false;
    std::array<unsigned,4> field_prior{};
    need(captured_field_page && read_replay_buffer(captured_field_page,sizeof(field_prior),field_prior.data()) &&
        field_prior[0]!=0,"submitted field copied its shape count");

    need(direct_field==run(),
         "warm field bindings reuse all material groups and every pixel");
    setenv("AT1_WORLD_FIELD_UNCACHED_QA","1",1);
    const auto uncached_field=run();
    unsetenv("AT1_WORLD_FIELD_UNCACHED_QA");
    need(direct_field==uncached_field,
         "uncached field creates five material groups with byte-identical output");
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    const auto serial_field=run();
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    need(direct_field==serial_field,"resident gather and direct resolve match all serial color and depth pixels");

    const auto discarded=at1HalBeginEncoding(g_device,nullptr);
    capture_field_page=measure_world=true;
    need(frame.record_sample(frame,{1,2},discarded,*output),"record a field replay for cancellation");
    capture_field_page=measure_world=false;
    at1HalEncoderRelease(discarded);
    std::array<unsigned,4> metadata{};
    need(captured_field_page && read_replay_buffer(captured_field_page,sizeof(metadata),metadata.data()) &&
        metadata==field_prior,"abandoned field replay cannot upload metadata on the next queue submission");
    at1HalBufferRelease(std::exchange(captured_field_page,nullptr));
    need(direct_field==run(),"field color and depth survive cancellation");
    std::cout<<"Resident World field staging: submitted parameters visible, canceled parameters untouched.\n";
    need(direct_field[spot]==0x9a806e1cu && direct_field[spot+plane]==9u &&
         direct_field[spot+2*plane]==std::bit_cast<unsigned>(9.f/16777216.f),
         "resident field preserves exact masked Z, GEQUAL ties, FB_ONLY and signed fractional blending");
    const auto stamp_left=stamp(19,9,0x80503010,2,0x3a,true,64u);
    const auto stamp_right=stamp(20,10,0x80708090,2,0x3a,true,64u,true);
    const auto wide=stamp(21,65543,0x8000ffaa,1,0x30);
    const auto prior_actions=frame.actions;
    const auto prior_nodes=frame.world_nodes;
    const auto check_tags=[&](unsigned groups) {
        frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
        add(wide);
        for (unsigned j=0;j<groups;++j) {
            // Draw a known color immediately before the final group's holes.
            // A stale first tag would overwrite it.
            if (j==groups-1) add(wide);
            for (unsigned shape=0;shape<4;++shape) add(j ? stamp_right : stamp_left);
            frame.actions.emplace_back(OrderedSceneFrame::Copy::source);
        }
        const auto tagged=run();
        need(field_compute_clears && field_clear_bytes<field_sample_bytes,
             "small field groups clear less than one full arena, including tag wrap");

        setenv("AT1_WORLD_FIELD_COPY_CLEAR_QA","1",1);
        const auto copy_clear=run();
        unsetenv("AT1_WORLD_FIELD_COPY_CLEAR_QA");
        need(tagged==copy_clear,"compute and copy clears give exact RGBA and both depths");
        setenv("AT1_WORLD_FIELD_CLEAR_QA","1",1);
        const auto cleared=run();
        unsetenv("AT1_WORLD_FIELD_CLEAR_QA");

        need(tagged==cleared && tagged[spot]==0x9a00ffaau && tagged[spot+plane]==65543u,
             "field holes reject stale samples before and across tag wrap");
    };
    // The second group exposes lanes beyond the tiny first group's prefix.
    // Seed those holes with its upcoming tag and a passing depth.
    stamp_left->scissor={4,4,4,4};
    std::vector<std::array<unsigned,2>> stale(4*width*height,{0x80775533u,0x0003ffffu});
    at1HalQueueWriteBuffer(g_queue,g_gpu.field_samples,0,stale.data(),stale.size()*sizeof(stale[0]));
    check_tags(2);
    stamp_left->scissor={0,0,width,height};
    check_tags(255);
    frame.actions=prior_actions; frame.world_nodes=prior_nodes; frame.geometry.reset();
    // A field-qualified tail below the four-run admission minimum binds
    // its real saved planes on demand through the exact serial path.
    frame.actions.erase(frame.actions.begin()+3,frame.actions.end());
    frame.geometry.reset();
    const auto fallback=run();
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(fallback==run(),"unadmitted field tail lazily binds exact serial snapshots");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    // A sparse full frontier needs one different serial group per draw.
    // It closes after the next draw has borrowed its transient gather group.
    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    add(wide);
    for (unsigned i=0;i<field_batch_max;++i) {
        auto sparse=stamp(500+i,8+i,0x40507090u+i,2,0x3a,true,64u);
        sparse->scissor={4+3*(i%8),4+4*(i/8),1,1};
        add(sparse);
    }
    for (unsigned i=0;i<4;++i) {
        auto dense=stamp(600+i,35-i,0x80604020u+i,2,0x3a,true,64u);
        dense->scissor={4,4,14,12};
        add(dense);
    }
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    const auto eviction_reference=run();
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    setenv("AT1_WORLD_FIELD_UNCACHED_QA","1",1);
    const auto eviction_replay=run();
    unsetenv("AT1_WORLD_FIELD_UNCACHED_QA");
    need(eviction_reference==eviction_replay && eviction_replay[spot+plane]==35u,
         "closing a full sparse frontier preserves the incoming gather binding and all attachment pixels");
    std::cout<<"Resident World transient binding survives 16 distinct lazy serial groups, exact RGBA and both Z planes.\n";
    // Both rectangle triangles share exact raster corners and one field
    // slot. Vary the decoded texture's color and alpha on both sides of
    // that diagonal, reverse its UV, and vary the two corners' source Z.
    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    add(wide);
    const auto sprite=[&](unsigned id,unsigned depth,unsigned alpha,unsigned aref,bool reversed) {
        return stamp(id,depth,(alpha<<24)|0x00808080u,2,0x3a,true,aref,reversed,0,true);
    };
    auto first_sprite=sprite(800,20,128,0,false);
    add(first_sprite);
    add(sprite(801,30,96,64,true));
    add(sprite(802,25,64,64,false));
    auto ordinary_sprite=sprite(803,30,112,64,false);
    ordinary_sprite->material->setup[41]=0u;
    ordinary_sprite->material->buffer=resident_world_material(ordinary_sprite->material->setup);
    add(ordinary_sprite);
    auto rect_state=first_sprite->state;
    auto rect_camera=first_sprite->source.object.source.camera;
    const auto qualified=[&]{
        return bool(live::world_sprite_field_bounds(*first_sprite->mesh,rect_state,
            rect_camera,first_sprite->scissor));
    };
    need(qualified(),"native two-corner sprite has one certified gather lane");
    rect_camera.projection[0][3]=1;
    need(!qualified(),"perspective sprite stays in the ordered painter");
    rect_camera=first_sprite->source.object.source.camera;
    rect_state.model[3][0]=-8;
    need(!qualified(),"viewport-clipping sprite stays in the ordered painter");
    const auto sprite_gather=run();
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    const auto sprite_serial=run();
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    need(sprite_gather==sprite_serial && sprite_gather[spot]!=sprite_gather[6*width+40] &&
         sprite_gather[spot+plane]>=20 && sprite_gather[spot+plane]<=30,
         "resident rectangle blend, texel chart and both Z planes match the exact ordered painter");
    std::cout<<"Native textured rectangles: exact RGBA and both Z planes across recording options.\n";
    // Different authored tints and depths through one optional uniform
    // page. The textured rectangles keep their original materials and
    // ordered field path in the sampled draw.
    auto moved=frame;
    moved.identity=std::make_shared<const unsigned>(0);
    for (unsigned i=0;i<4;++i) {
        auto &node=moved.world_nodes.at({1,800+i});
        auto next=std::make_shared<live::WorldInstance>(*node);
        next->source.object.tint=0x68a46677u;
        next->source.object.model[3][2]+=8.f;
        node=std::move(next);
    }
    const auto reference_a=run(1,false,&moved,{1,4});
    const auto reference_b=run(1,false,&moved,{3,4});
    need(reference_a!=reference_b,"the two poses have distinct rendered values");
    const auto warm_pose_allocations=pose_page_allocations;
    need(run(1,false,&moved,{1,4})==reference_a,"warm world pose preserves both depth planes and color");
    const auto abandoned_pose=at1HalBeginEncoding(g_device,nullptr);
    const auto before_cancel=queue_submits;
    measure_world=true;
    need(frame.record_sample(moved,{1,2},abandoned_pose,*output),"record a distinct pose before abandoning it");
    measure_world=false;
    const auto abandoned_work=at1HalEncoderFinish(abandoned_pose,nullptr);
    need(abandoned_work,"finish abandoned pose without submit");
    at1HalCommandBufferRelease(abandoned_work);
    at1HalEncoderRelease(abandoned_pose);
    need(queue_submits==before_cancel,"abandoning a pose does not submit its uploads");
    need(run(1,false,&moved,{3,4})==reference_b && pose_page_allocations==warm_pose_allocations,
         "later world poses match the original draw on existing parameter allocations");
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(reference_b==run(1,false,&moved,{3,4}),
         "warm shared pose matches serial raw Z and blend oracle");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    std::cout<<"Native World poses: warm moving rectangles preserve output; cancellation leaves parameters unchanged.\n";
    // Interleaved compatibility and World field gathers share one arena.
    // The small ordinary footprints put both batches under the World clear.
    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    add(stamp(16,65543,0x80ffffff,1,0x30));
    const auto add_ordinary=[&](unsigned z,unsigned color) {
        const auto material=stamp(100+z,z,color,2,0x3a,true,64u)->material;
        OrderedSceneFrame::Draw draw;
        draw.destination=true;
        draw.texture=field_texture;
        auto setup=material->setup;
        setup[48]=z;
        draw.run.look=material->look;
        draw.run.snapshot_afail=1; draw.run.shapes=1; draw.run.vertices=3;
        draw.run.counts={3};
        draw.run.scissor[2]=width; draw.run.scissor[3]=height;
        std::array<Vtx,3> vertices;
        for (unsigned i=0;i<vertices.size();++i) {
            vertices[i]={i==1 ? 14.f : 2.f,i==2 ? 14.f : 2.f,0.f,
                float(color&255u),float((color>>8)&255u),float((color>>16)&255u),float(color>>24),
                0.f,0.f,1.f,255.f,0u};
        }
        frame.hold_draw(std::move(draw),setup.data(),vertices);
    };
    for (unsigned z=8;z<=11;++z) add_ordinary(z,0x80707070);
    for (unsigned z=12;z<=15;++z) add(stamp(100+z,z,0x80909090,2,0x3a,true,64u));
    for (unsigned z=16;z<=19;++z) add_ordinary(z,0x804080c0);
    const auto mixed_waves=run();
    need(mixed_waves==run(3),"three serial Finish chunks match unsplit RGBA and both depth planes");
    capture_field_page=true;
    need(mixed_waves==run(3,true),"parallel Finish chunks match unsplit RGBA and both depth planes");
    capture_field_page=false;
    std::array<unsigned,4> mixed_metadata{};
    need(captured_field_page && read_replay_buffer(captured_field_page,sizeof(mixed_metadata),mixed_metadata.data()),
         "read ordered field metadata after the parallel submission");
    {
        Encoders abandoned;
        for (auto &encoder:std::span(abandoned.values).first(3))
            encoder=at1HalBeginEncoding(g_device,nullptr);
        OrderedSceneFrame::ChunkProof chunks{std::span(abandoned.values).subspan(1,2)};
        const auto before=queue_submits;
        capture_field_page=measure_world=true;
        need(frame.record_sample(frame,{1,2},abandoned.values[0],*output,&chunks),
             "record three closed disposable chunks");
        capture_field_page=measure_world=false;
        {
            SealedCommands discarded;
            const auto finish=[&](unsigned i) { return at1HalEncoderFinish(abandoned.values[i],nullptr); };
            need(finish_sealed(std::span(discarded.values).first(chunks.used+1),finish),"finish abandoned chunks in parallel");
        }
        need(queue_submits==before,"discarding a fully finished batch submits no prefix");
        std::array<unsigned,4> words{};
        need(captured_field_page && read_replay_buffer(captured_field_page,sizeof(words),words.data()) &&
             words==mixed_metadata,"later queue work cannot flush metadata from the canceled pose");
        at1HalBufferRelease(std::exchange(captured_field_page,nullptr));
    }
    need(frame.geometry->fields[0].batches.size()==1 && frame.geometry->fields[1].batches.size()==1,"retained field arena ownership ends at World");
    // Put programless World consumers on both sides of the second
    // physical encoder cut. Their pose slices use one queue-ordered copy.
    for (unsigned z=20;z<=23;++z) add(stamp(100+z,z,0x80c08060,2,0x3a,true,64u));
    frame.geometry.reset();
    auto mixed_right=frame;
    mixed_right.identity=std::make_shared<const unsigned>(0);
    for (const auto &[key,left]:frame.world_nodes) {
        const auto id=key.second;
        if (id==16) continue;
        auto right=std::make_shared<live::WorldInstance>(*left);
        right->source.object.tint=0x8090c070u;
        right->source.object.model[3][2]+=8.f;
        mixed_right.world_nodes.at(key)=std::move(right);
    }
    const auto private_a=run(1,false,&mixed_right,{1,4});
    const auto private_b=run(1,false,&mixed_right,{3,4});
    need(private_a!=private_b,"both dirty World waves evaluate changed authored state");
    const auto extra_pose_allocations=pose_page_allocations;
    need(run(3,true,&mixed_right,{1,4})==private_a,
         "three queue-ordered chunks match the unsplit pose");
    {
        Encoders abandoned;
        const auto encoders=std::span(abandoned.values).first(3);
        for (auto &enc:encoders) enc=at1HalBeginEncoding(g_device,nullptr);
        const auto before=queue_submits;
        const auto used=frame.record_ordered(mixed_right,{1,2},encoders,*output);
        need(used>0 && used<=encoders.size(),"record disposable dirty World chunks");
        SealedCommands commands;
        need(finish_sealed(std::span(commands.values).first(used),[&](unsigned i) {
            return at1HalEncoderFinish(encoders[i],nullptr);
        }),"finish all disposable dirty World chunks in parallel");
        need(queue_submits==before,"abandoned dirty chunks never submit a prefix");
    }
    need(run(3,true,&mixed_right,{3,4})==private_b && pose_page_allocations==extra_pose_allocations,
         "warm chunked poses match unsplit color, raw Z and float Z on existing allocations");
    for (unsigned z=20;z<=23;++z) frame.world_nodes.erase({1,100+z});
    frame.actions.resize(frame.actions.size()-4);
    std::cout<<"Chunked World pose: exact RGBA and both depth planes; abandoned batches leave both World waves unchanged.\n";
    frame.geometry.reset();
    for (auto &action:frame.actions)
        if (auto *draw=std::get_if<OrderedSceneFrame::Draw>(&action)) draw->run.snapshot_afail=0;
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    const auto mixed_serial=run();
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    need(mixed_waves==mixed_serial && mixed_waves[spot]==0x9a3f7fbfu && mixed_waves[spot+plane]==19u,
         "later ordinary batch retains color and depth across intervening resident field gather");
    std::cout<<"resident Z16 replay: byte-exact color and both Z planes across snapshot options\n"
             <<"resident world frontier: all pixels identical across recording options\n"
             <<"resident world field: all pixels identical across field options\n"
             <<"resident field material: cached and uncached output pixels match\n";

    canonical_world_fixture<width,height>(stamp,submit,colors,depth,pass,false);
}

template<unsigned width,unsigned height>
void canonical_world_fixture(const auto &stamp,const auto &submit,At1HalRenderPassColorAttachment (&colors)[2],
        At1HalRenderPassDepthStencilAttachment &depth,At1HalRenderPassDescriptor &pass,bool import_only) {
    constexpr std::uint64_t image_id=at1_tim2_transfer::kNativeSourceBit|0xf20001u,
        palette_id=at1_tim2_transfer::kNativeSourceBit|0xf20002u;
    const std::array<std::uint8_t,64> indexed{};
    gpu::publish_image({{image_id,0,0},8,8,PSMT8,indexed});
    for(unsigned bank=0;bank<2;++bank) {
        std::array<unsigned,256> entries;entries.fill(bank?0x8000ff00u:0x800000ffu);
        gpu::publish_image({{palette_id,1,bank},16,16,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
    }
    struct SourceResult {
        std::array<unsigned,width*height*3> pixels{};
        unsigned passes{},draws{},dispatches{},color_copies{},depth_copies{},uploads{},pages{};
        unsigned clears{},compute_clears{},imports{};
        std::uint64_t clear_bytes{};
    };
    enum class Domain { single_call, carried, isolated, wrap, shared_import, palette_import, paired_import, fb_only };
    const auto source_run=[&](bool wide,bool wrap,bool serial=false,Domain domain=Domain::single_call,
                              bool exact_float=false,unsigned format=PSMZ16S) -> SourceResult {
        if (wide) setenv("AT1_WORLD_SOURCE_FIELD_WIDE_QA","1",1);
        if (serial) setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(live::LV.ops.empty(),"source fixture begins a fresh tape");
        auto target=live::make_gen(width,height,width,height);
        const auto init=at1HalBeginEncoding(g_device,nullptr);
        colors[0].view=target->color_view;
        colors[1].view=target->depth_owner->integer_view;
        const bool paired=domain==Domain::paired_import;
        const unsigned initial_z=paired ? 7u : 65543u;
        colors[1].clearValue.r=initial_z;
        depth.view=target->depth_view;
        depth.depthClearValue=float(initial_z)/16777216.f;
        target->depth_owner->exact_float_view=exact_float;
        if (paired) target->depth_owner->native_clear();
        auto initialize=at1HalEncoderBeginRenderPass(init,&pass);
        at1HalRenderPassEnd(initialize);at1HalRenderPassRelease(initialize);
        submit(init);
        // Distinct immutable parameter pages stay leased by native WGPU
        // commands even when the source arena rolls or explicitly resets.
        const auto on_tape=[&](const std::shared_ptr<live::WorldInstance> &node) {
            auto &op=live::push_op(live::LOp::World,target.get());
            op.world=node;
        };
        const auto bind_indexed_source=[&](const auto &node,unsigned bank) {
            node->material=std::make_shared<live::WorldMaterial>(*node->material);
            auto &words=node->material->setup;
            words[12]=0;words[13]=1;words[15]=3u|(3u<<8);
            node->material->native_image=bind_native_image(words.data(),nullptr,{image_id,0,0},
                {{palette_id,1,bank},0,256,0,0,scene_source::PaletteSource::Order::index8});
            node->material->texture.reset();node->texture.reset();
            node->material->buffer=resident_buffer(std::span<const unsigned>(words),At1HalBufferUsage_Storage);
        };
        auto a=stamp(4000,19,0x80808080,2,format,true,64u,false,3);
        auto b=std::make_shared<live::WorldInstance>(*a);
        bind_indexed_source(a,0);bind_indexed_source(b,1);
        b->source.object.source.anchor[0]=30.f;
        b->state=world_uniform(b->source,*target,*b->mesh);
        b->uniform=upload_world_parameters(b->state);
        const bool palette_change=paired || domain==Domain::palette_import;
        const bool separate_materials=palette_change || domain==Domain::shared_import;
        const bool multi_call=domain!=Domain::single_call && domain!=Domain::fb_only && !separate_materials;
        if (domain==Domain::fb_only) {
            auto failed=stamp(4030,19,0x20808080u,2,format,true,64u);
            bind_indexed_source(failed,0);
            on_tape(failed);
        } else if (separate_materials) {
            // Start with a real import followed by three independent World
            // materials that resolve to its immutable texture.
            live::native_texture_decoder.reset();live::native_texture_decoder.init(g_device,g_queue);
            for (unsigned i=0;i<(palette_change ? 8u : 4u);++i) {
                const auto slot=i/4;
                auto node=stamp(4010+i,19+i,0x80808080u-(i%4)*0x00070707u,2,format,true,64u,false,3);
                node->material->texture.reset();
                if (slot) node->source.object.source.anchor[0]=30.f;
                bind_indexed_source(node,slot);
                on_tape(node);
            }
        } else if (multi_call) {
            const std::array nodes{a,b,b,a};
            for (unsigned j=0;j<nodes.size();++j) {
                hw::scene_position(j+1);
                for (unsigned i=0;i<4;++i) on_tape(nodes[j]);
            }
            hw::scene_position(0);
        } else if (wrap) {
            for (unsigned j=0;j<134;++j) {
                const auto &node=j<65 ? a : b;
                for (unsigned i=0;i<4;++i) on_tape(node);
                live::push_op(live::LOp::Absorbed,nullptr);
            }
        } else {
            for (const auto &node:{a,b}) for (unsigned i=0;i<32;++i) on_tape(node);
        }
        auto enc=at1HalBeginEncoding(g_device,nullptr);
        world_color_copies=world_depth_copies=world_passes=world_field_passes=world_compute_dispatches=0;
        wide_field_uploads=wide_field_page_starts=world_direct_resolves=world_texture_imports=0;
        field_clear_calls=field_compute_clears=0;
        field_clear_bytes=0;
        watched_field_buffer=g_gpu.field_samples;
        hw::WorldFieldDomain field_domain;
        world_raster_draws=0;
        measure_world=true;
        if (multi_call) {
            need(!hw::scene_encode(enc,1,nullptr,nullptr,&field_domain),
                 "fresh canonical domain starts with tag 2");
            // Give another writer the same arena and actual tag-1 shader on
            // the same encoder. Its partial clear cannot resurrect tag 2.
            setenv("AT1_WORLD_FIELD_CLEAR_QA","1",1);
            need(!hw::scene_encode(enc,2,nullptr,nullptr),"independent tag 1 writer");
            unsetenv("AT1_WORLD_FIELD_CLEAR_QA");

            if (domain==Domain::isolated) field_domain={};
            if (domain==Domain::wrap) field_domain.next_tag=255;
            need(!hw::scene_encode(enc,3,nullptr,nullptr,&field_domain),"third ordered scene frontier");
            if (domain==Domain::isolated) field_domain={};
        }
        need(!hw::scene_encode(enc,~0u,nullptr,nullptr,&field_domain),"canonical World source closes all passes");
        measure_world=false;
        SourceResult result;
        result.passes=world_field_passes; result.draws=world_raster_draws; result.dispatches=world_direct_resolves;
        result.color_copies=world_color_copies; result.depth_copies=world_depth_copies;
        result.uploads=wide_field_uploads;result.pages=wide_field_page_starts;
        result.imports=world_texture_imports;
        result.clears=field_clear_calls; result.compute_clears=field_compute_clears; result.clear_bytes=field_clear_bytes;
        const auto read=gpu::make_buffer(sizeof result.pixels,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const At1HalExtent3D area{width,height,1};
        unsigned lane=0;
        for (auto texture:{target->color,target->depth_owner->integer,target->depth}) {
            auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=texture;
            if (lane==2) src.aspect=At1HalTextureAspect_DepthOnly;
            auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=read;
            dst.layout={width*height*4ull*lane++,width*4,height};
            at1HalEncoderCopyTextureToBuffer(enc,&src,&dst,&area);
        }
        const auto commands=at1HalEncoderFinish(enc,nullptr);
        at1HalEncoderRelease(enc);
        need(commands,"finish canonical World source");
        hw::scene_submitted();
        if (wrap) hw::scene_reset(true);
        need(at1HalSubmit(g_queue,1,&commands)!=0,"submit exact canonical World source");
        at1HalCommandBufferRelease(commands);
        need(read_replay_buffer(read,sizeof result.pixels,result.pixels.data()),"read canonical exact color and both depth planes");
        at1HalBufferRelease(read);
        unsetenv("AT1_WORLD_SOURCE_FIELD_WIDE_QA");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        return result;
    };
    const auto verify_import=[&] {
        constexpr auto shared_pixel=8*width+8;
        for (const auto format:{PSMZ16,PSMZ16S}) {
            const auto shared=source_run(false,false,false,Domain::shared_import,false,format);
            const auto serial=source_run(false,false,true,Domain::shared_import,false,format);
            need(shared.pixels==serial.pixels && shared.pixels[shared_pixel]!=shared.pixels[0] &&
                 shared.pixels[width*height+shared_pixel]!=65543u,
                 "shared-import World gather preserves ordered RGBA, raw Z and float depth");
            std::cout<<"Canonical World "<<(format==PSMZ16 ? "Z16" : "Z16S")
                     <<": exact RGBA/raw/float, gather passes "<<shared.passes
                     <<", resolve dispatches "<<shared.dispatches
                     <<", color/depth copies "<<serial.color_copies<<'/'<<serial.depth_copies
                     <<" -> "<<shared.color_copies<<'/'<<shared.depth_copies<<'\n';
            need(shared.passes && shared.dispatches && !serial.dispatches &&
                 shared.color_copies<serial.color_copies && shared.depth_copies<serial.depth_copies,
                 "native World gather replaces per-draw color and depth snapshots");
            need(shared.imports==1,"independent materials share one sampled import");
        }
        const auto palette_groups=source_run(false,false,false,Domain::palette_import);
        const auto palette_serial=source_run(false,false,true,Domain::palette_import);
        need(palette_groups.pixels==palette_serial.pixels,
             "queued World samples retain both indexed palettes");
        const auto z16=source_run(false,false,false,Domain::palette_import,false,PSMZ16);
        const auto z16_serial=source_run(false,false,true,Domain::palette_import,false,PSMZ16);
        need(z16.pixels==palette_groups.pixels && z16.pixels==z16_serial.pixels &&
             z16.color_copies+z16.depth_copies<z16_serial.color_copies+z16_serial.depth_copies,
             "native Z16 and Z16S compose the same samples with fewer attachment copies");
        std::cout<<"Canonical Viola Z16: uploads="<<z16.imports<<" copies="<<z16.color_copies<<'/'<<z16.depth_copies
                 <<" resolves="<<z16.dispatches<<" clear_bytes="<<z16.clear_bytes<<" serial copies="<<z16_serial.color_copies<<'/'<<z16_serial.depth_copies<<'\n';
        for (const auto format:{PSMZ16,PSMZ16S}) {
            const auto paired=source_run(false,false,false,Domain::paired_import,false,format);
            const auto paired_serial=source_run(false,false,true,Domain::paired_import,false,format);
            need(paired.pixels==paired_serial.pixels && paired.pixels[shared_pixel]!=paired.pixels[0] &&
                 paired.pixels[width*height+shared_pixel]!=7u,
                 "batched field composition matches hardware GEQUAL with changing palettes");
            need(paired.imports==2 && paired_serial.imports==paired.imports,
                 "one sampled upload per distinct indexed texture across independent materials");
            need(paired.color_copies+paired.depth_copies<paired_serial.color_copies+paired_serial.depth_copies,
                 "compatible field materials reduce total attachment copies at identical pixel output");
            std::cout<<"Canonical paired World "<<(format==PSMZ16 ? "Z16" : "Z16S")<<": uploads="<<paired.imports<<" color copies="<<paired.color_copies<<" depth copies="<<paired.depth_copies
                     <<" resolves="<<paired.dispatches<<" serial color copies="<<paired_serial.color_copies<<'\n';
        }
    };
    for (const auto format:{PSMZ16,PSMZ16S}) {
        const auto split=source_run(false,false,true,Domain::fb_only,false,format);
        const auto fused=source_run(false,false,true,Domain::fb_only,true,format);
        constexpr auto center=8*width+8,plane=width*height;
        need(split.draws==2 && fused.draws==1,"FB_ONLY uses one draw on the paired depth route");
        need(fused.pixels==split.pixels && fused.pixels[center]!=fused.pixels[0] &&
             fused.pixels[plane+center]==65543u &&
             fused.pixels[2*plane+center]==std::bit_cast<unsigned>(65543.f/16777216.f),
             "FB_ONLY modifies RGB and preserves old raw Z32 and paired Float32 Z");
    }
    if (import_only) {
        verify_import();
        return;
    }
    const auto prior=source_run(false,false);
    const auto wide_source=source_run(true,false);
    const auto serial_source=source_run(false,false,true);
    need(prior.pixels==wide_source.pixels && prior.pixels==serial_source.pixels,
         "canonical palette boundary preserves exact planes with two wider groups");
    const auto red=wide_source.pixels[8*width+8],green=wide_source.pixels[8*width+40];
    need((red&0xffu)>((red>>8)&0xffu) && (green&0xffu)<((green>>8)&0xffu),
         "real indexed source palette changes distinguish both retained material groups");
    const auto bounded_wrap=source_run(false,true);
    const auto wide_wrap=source_run(true,true);
    need(bounded_wrap.pixels==wide_wrap.pixels,
         "canonical wide metadata rolls 128 slots and survives source reset before closed prefixes submit");
    std::cout<<"Canonical Qmap recording options preserve real CLUT changes; retained prefixes survive metadata rollover and reset.\n";
    const auto carried=source_run(false,false,false,Domain::carried);
    const auto isolated=source_run(false,false,false,Domain::isolated);
    const auto forced_wrap=source_run(false,false,false,Domain::wrap);
    const auto restarted=source_run(false,false,false,Domain::carried);
    need(carried.pixels==isolated.pixels &&
         carried.pixels==forced_wrap.pixels && carried.pixels==restarted.pixels,
         "same-encoder tags, tag 1 writer, wrap and fresh submit preserve all pixels and both Z planes");


    std::cout<<"Canonical field domain: repeated calls, partial writers and wrapped recordings preserve exact color/raw/float depth.\n";
    verify_import();
}

void persistent_world_source_fixture(bool native_images=false) {
    using namespace live;
    constexpr unsigned width=64,height=32,plane=width*height;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    hw::scene_reset(true);
    hw::scene_motion_capture(false);
    hw::scene_extent(width,height,width,height);
    // A replacement may be held by an old frame without a current WorldState.
    // Two charts on that immutable image use the same sampled GPU texture.
    {
        auto source=std::make_shared<::at1::hd::Image>();
        source->width=4;source->height=2;source->format=4;
        source->blocks=std::vector<std::uint32_t>(8,0x80808080u);
        const auto chart=[&](unsigned x) {
            return SceneReplacement{source,{source->width,source->height,x,0,2,2,
                ::at1::hd::art_descriptor_format(source->art_profile,source->format)}};
        };
        SceneWorldDraw draw;
        draw.replacement=chart(0);
        auto held=resident_world_image(draw);
        need(held && held->texture && resident_world_image(draw)==held,"held HD chart shares GPU storage");
        draw.replacement=chart(2);
        auto newer=resident_world_image(draw);
        need(newer && newer->texture==held->texture && newer!=held,"another chart shares the immutable sampled texture");
        draw.replacement=chart(0);
        need(resident_world_image(draw)==held,"old HD chart stays resident while leased");
        std::weak_ptr<const WorldImage> weak=held;
        held.reset();
        need(weak.expired(),"HD index does not keep a retired chart alive");
    }
    auto state=gpu::state(0,PSMCT32,width,height);
    state.prim=3;
    state.ctx[0].zbuf=0x80;
    state.ctx[0].test=0x50000; // Always Z; no blend, alpha test or texture.
    state.ctx[0].scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
    initialize_fixture_target(state);
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
    for(unsigned i=0;i<3;++i) {
        geometry->vertices[i].local={i==1 ? 20.f : 2.f,i==2 ? 20.f : 2.f,32.f,1.f};
        geometry->vertices[i].rgba=0x80808080u;
    }
    scene_source::WorldDraw source;
    source.instance=source.resource=77;source.lifetime=55;source.frame=1;
    source.geometry=geometry;source.prim=3;source.space=scene_source::WorldSpace::world;
    source.source.version=scene_source::qmap_version;source.source.kind=scene_source::actor_strip;
    source.source.camera.identity=source.source.camera.generation=source.source.camera.sample=1;
    source.source.camera.view=source.source.camera.projection=identity;
    source.tint=0x80000080u;

    const auto read=[&](At1HalEncoder encoder,const Gen &target) {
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
        at1HalSubmit(g_queue,1,&commands);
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
        auto pass=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount=2;pass.colorAttachments=colors;pass.depthStencilAttachment=&depth;
        const auto clear=at1HalEncoderBeginRenderPass(encoder,&pass);
        at1HalRenderPassEnd(clear);at1HalRenderPassRelease(clear);
        SceneRenderPass world;
        SceneBindings bindings;
        need(record_world_instance(encoder,world,bindings,node,node.source,*target,
                target->color,target->color_view,target->depth_view,false),"render a retained source pose");
        need(world.close(),"finish retained source draw");
        return read(encoder,*target);
    };
    if(native_images) {
        // Exercise the source-resource receiver and WorldMaterial encoder.
        // Each source ID supplies its immutable pixel and palette versions.
        constexpr unsigned image_bp=320u*32u,palette_bp=328u*32u;
        constexpr unsigned original=0x80315273u,updated=0x806b2517u;
        constexpr unsigned left=6*width+6,right=6*width+30;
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
            std::vector<std::array<unsigned,plane*3>> expected;
            for(unsigned frame=0;frame<4;++frame) {
                source.source.camera.view[3][0]=frame%2?24.f:0.f;
                ++source.source.camera.sample;++source.frame;
                const auto imports=world_texture_imports;
                gpu::draw_world_geometry(state,source);
                held.push_back(LV.ops.back().world);
                submitted();
                expected.push_back(replayed(*held.back()));
                const auto at=frame%2?right:left,away=frame%2?left:right;
                need(expected.back()[at]==original && expected.back()[away]==0 &&
                     expected.back()[at+plane]==32,"native world image follows its camera and exact Z");
                if(frame)need(world_texture_imports==imports,
                              "camera-only World update reimported an unchanged native image");
                for(unsigned prior=0;prior+1<held.size();++prior)
                    need(replayed(*held[prior])==expected[prior],"camera update changed a retained native World pose");
            }
            replace(updated,1);
            ++source.frame;++source.source.camera.sample;
            gpu::draw_world_geometry(state,source);
            const auto changed=LV.ops.back().world;
            submitted();
            const auto current=replayed(*changed);
            need(current[right]==updated && current[left]==0 && current[right+plane]==32,
                 "WorldMaterial did not consume the new native image or palette revision");
            ps2::state::Writer saved_images;
            gpu::image_state(saved_images);
            const auto saved_source=source;
            gpu::retire_images(source.image_source.object);
            hw::scene_world_retire_range(std::uint32_t(source.resource),1);
            for(unsigned prior=0;prior<held.size();++prior)
                need(replayed(*held[prior])==expected[prior],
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
    source.model[3][0]=24;source.tint=0x80008000u;++source.frame;
    gpu::draw_world_geometry(state,source);
    const auto first=submitted();
    constexpr unsigned left=6*width+6,right=6*width+30;
    need(first[left]==0x80000080u && first[right]==0x80008000u &&
         first[left+plane]==32 && first[right+plane]==32,
         "two queued poses of one instance preserve both colors and depths");
    source.tint=0x80800000u;++source.frame;
    gpu::draw_world_geometry(state,source);
    const auto changed=submitted();
    need(changed[left]==first[left] && changed[right]==0x80800000u,
         "a later instance update changes only its current pose");
    for(unsigned frame=0;frame<3;++frame) {
        ++source.frame;
        gpu::draw_world_geometry(state,source);
        need(submitted()==changed,"unchanged resident source preserves every attachment pixel");
    }
    source.tint=0x80808080u;++source.frame;
    state.ctx[0].frame|=0xffull<<32; // New material preserves the previous red channel.
    gpu::draw_world_geometry(state,source);
    const auto material_changed=submitted();
    need(material_changed[right]==0x80808000u && material_changed[left]==first[left],
         "resident material revision preserves its channel mask and unrelated pixels");

    // The presenter retains both endpoints while the next source is
    // admitted. Keep that overlap through several retirements, plus the
    // independently held first pose above, and replay every old endpoint.
    hw::scene_motion_capture(true);
    std::array<std::shared_ptr<const OrderedSceneFrame>,2> endpoints;
    std::array<std::array<unsigned,plane*3>,2> endpoint_pixels{};
    const OrderedSceneFrame::WorldKey key{source.lifetime,source.instance};
    constexpr std::array tints{0x80000080u,0x80008000u,0x80800000u,0x80808080u};
    for(unsigned frame=0;frame<12;++frame) {
        source.resource=frame<6 ? 177 : 178;
        source.model[3][0]=frame%2 ? 24 : 0;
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
        const auto current=replayed(*next->world_nodes.at(key));
        const auto at=frame%2 ? right : left,away=frame%2 ? left : right;
        need(current[at]==(source.tint&~mask) && current[away]==0 &&
             current[at+plane]==32 && current[at+2*plane]==first[left+2*plane],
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
    const auto old=replayed(*held);
    need(old[left]==first[left] && old[left+plane]==first[left+plane] &&
         old[left+2*plane]==first[left+2*plane] && old[right]==0,
         "held pose keeps its original pixels and GPU resources after later draws and retirement");
    std::puts("Persistent World source: queued poses, cycling captured endpoints and an older held pose preserve exact color/raw/float depth.");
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
        at1HalQueueWriteTexture(g_queue,&write,colors.data(),sizeof colors,&row,&row_size);
        write.texture=target.depth_owner->integer;
        row.bytesPerRow=sizeof depth;
        at1HalQueueWriteTexture(g_queue,&write,&depth,sizeof depth,&row,&pixel_size);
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
        at1HalSubmit(g_queue,1,&commands);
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
        at1HalSubmit(g_queue,1,&cmd);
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
            at1HalQueueWriteTexture(g_queue,&to,data.data(),sizeof data,&rows,&extent);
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
    const auto before_overflow=seed_allocations;
    const auto overflow=capture(4,SeedDepthValue{63,true},true,false);
    need(!overflow.seed && seed_allocations==before_overflow,
         "leased seeds exhaust the pool without overflow allocations");
    replay(unknown); replay(endpoint);
    // This endpoint had no reader before the pool filled. Its first reader
    // still sees the original raw and independently copied float Z.
    replay(unused);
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

void seed_pool_fixture(bool recycled_motion_only=false) {
    hw::scene_motion_capture(true);
    const auto submit=[](At1HalEncoder encoder) {
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        at1HalSubmit(g_queue,1,&command);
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
        measure_seed=true;
        live::motion_prefix_before_draw(encoder,op,true);
        measure_seed=false;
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
        live::seal_motion(encoder,op,true);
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
        motion_track_depth(*abandoned);
        auto &history=*abandoned->motion;
        need(bool(history.depth_claim),"abandoned prefix owns a depth claim");
        history.depth_claim->frozen=motion_copy_depth(encoder,*abandoned);
        need(bool(history.depth_claim->frozen),"abandoned exact frozen depth");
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
    if (recycled_motion_only) {
        hw::scene_motion_capture(false);
        return;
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
        std::optional fourth=capture(enc,*a,20,53);

        fourth.reset();
        // This capture has not reached scene_submitted: even without a CPU
        // lease its encoder may still need this storage. All slots are busy.
        const auto refused=begin_prefix(enc,*a,21,53,false);
        live::seal_motion(enc,refused,true);
        need(!hw::take_scene_motion(21,53),"pending and leased seeds refuse another capture");
        submit(enc);
        std::array<unsigned,64*8*3> pixels{};
        need(read_replay_buffer(read,sizeof pixels,pixels.data()),"read exact old prefix");
        need(pixels[0]==0xff000011 && pixels[64*8]==17 && pixels[64*8*2]==std::bit_cast<unsigned>(1.f/16),
             "old RGBA, integer Z and float Z remain exact across reuse");
        at1HalBufferRelease(read);
        third.reset();
        enc=at1HalBeginEncoding(g_device,nullptr);
        capture(enc,*c,22,54);
        submit(enc);
    }

    std::array<std::unique_ptr<live::Gen>,3> banks;
    for (auto &bank:banks) bank=live::make_gen(pw,ph,640,448);
    for (bool pool:{false,true}) {
        seed_allocations=seed_copies=0;
        std::array<std::optional<SceneMotionFrame>,2> pair;
        const auto begin=std::chrono::steady_clock::now();
        double encode_ms=0;
        for (unsigned i=0;i<12;++i) {
            if (!pool) live::LV.motion_seeds={}; // old path's allocate-per-source control
            const auto start=std::chrono::steady_clock::now();
            auto enc=at1HalBeginEncoding(g_device,nullptr);
            auto next=capture(enc,*banks[i%3],64+i,55);
            encode_ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            submit(enc);
            pair[i%2]=std::move(next);
        }
        for(unsigned slot=0;slot<pair.size();++slot) {
            const unsigned token=74u+slot;
            const auto &held=seed(*pair[slot]);
            constexpr std::uint64_t plane_bytes=std::uint64_t(pw)*ph*sizeof(unsigned);
            const auto read=gpu::make_buffer(3*plane_bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
            const auto encoder=at1HalBeginEncoding(g_device,nullptr);
            unsigned index=0;
            for(const auto texture:{held.color,held.exact,held.depth}) {
                auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=texture;
                if(index==2)from.aspect=At1HalTextureAspect_DepthOnly;
                auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=read;to.layout={plane_bytes*index++,pw*4,ph};
                const At1HalExtent3D extent{pw,ph,1};
                at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
            }
            submit(encoder);
            std::vector<unsigned> pixels(3*pw*ph);
            need(read_replay_buffer(read,3*plane_bytes,pixels.data()),"read the newest retained seed");
            const std::array expected{0xff000000u|token,token,std::bit_cast<unsigned>(float(token&15)/16.f)};
            for(unsigned plane=0;plane<expected.size();++plane)
                need(std::ranges::all_of(std::span(pixels).subspan(plane*pw*ph,pw*ph),
                     [&](unsigned pixel){return pixel==expected[plane];}),
                     "repeated captures lost the newest retained color or depth");
            at1HalBufferRelease(read);
        }
        at1HalDevicePoll(g_device,true,nullptr);
        const auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        std::cout<<"2560 prefix "<<(pool ? "reuse" : "allocate")<<": textures="<<seed_allocations
                 <<" copies="<<seed_copies<<" encode_ms="<<encode_ms<<" through_fence_ms="<<elapsed<<'\n';
        live::LV.motion_seeds={};
    }
    hw::scene_motion_capture(false);
}

void scene_fork_liveness_fixture() {
    enum class Case { opaque, rebound, prefix, rgb24, depth };
    constexpr unsigned width=64,height=32,plane=width*height;
    constexpr unsigned old_color=0x9a32170du,next_color=0x3e456789u,old_z=123,rect_z=234,world_z=345;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const auto finish=[](At1HalEncoder encoder) {
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        need(command && at1HalSubmit(g_queue,1,&command),"submit fork fixture");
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
            emit(depth,{4,4,8,8},next_color,rect_z,1);
            auto world_geometry=std::make_shared<scene_source::WorldGeometry>();
            world_geometry->revision=1;world_geometry->count=3;
            world_geometry->topology=scene_source::WorldTopology::triangles;
            world_geometry->vertices[0].local={24,4,world_z,1};
            world_geometry->vertices[1].local={42,4,world_z,1};
            world_geometry->vertices[2].local={24,16,world_z,1};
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
        need(bool(current) && (selected.color==held.color)==(mode==Case::depth && !capture),
             "a depth-only source detaches color only for a disjoint motion endpoint");
        scene_prepare({});
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto output=gpu::make_buffer(5*plane*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        const auto copy=[&](At1HalTexture texture,unsigned slot,bool depth=false) {
            auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=texture;
            if(depth)src.aspect=At1HalTextureAspect_DepthOnly;
            auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=output;
            dst.layout={slot*plane*4ull,width*4,height};
            const At1HalExtent3D size{width,height,1};
            at1HalEncoderCopyTextureToBuffer(encoder,&src,&dst,&size);
        };
        watched_fork_source=held.color;watched_fork_copies=0;
        const auto previous_trace=std::exchange(tail_trace::source_frame,22);
        if(mode==Case::prefix) {
            encode(encoder,1);
            copy(selected.color,4);
        }
        encode(encoder);
        tail_trace::source_frame=previous_trace;
        watched_fork_source=nullptr;
        need(watched_fork_copies==unsigned(mode==Case::prefix || mode==Case::rgb24 || (mode==Case::depth && capture)),
             "only observable old-color forks should copy");
        copy(held.color,0);copy(selected.color,1);copy(current.integer,2);copy(current.depth,3,true);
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
            for(const auto [point,z]:std::array{std::pair{0u,old_z},std::pair{6*width+6,rect_z},std::pair{6*width+26,world_z}})
                need(pixels[2*plane+point]==z && pixels[3*plane+point]==std::bit_cast<unsigned>(float(z)/16777216.f),
                     "depth-only raster and World retain exact depth after a held present");
        } else {
            const auto z=mode==Case::rebound ? 0u : old_z;
            check(2,z);check(3,std::bit_cast<unsigned>(float(z)/16777216.f));
        }
    }
    scene_motion_capture(false);
    std::puts("PASS SceneFork: dead RGBA forks removed; prefix readers, RGB24 alpha, disjoint motion color, old presents, and both depth planes preserved");
}

#include "portrait_dialogue_wgpu.inc"
#include "native_display_resource_pixels.inc"
#include "native_surface_feedback_pixels.inc"
#include "native_source_image_pixels.inc"
#include "native_source_sprite_pixels.inc"
#include "native_surface_capture_pixels.inc"
#endif // AT1_NATIVE_PC_ONLY
#include "../materials/native_pc_materials_pixels.inc"

} // namespace
} // namespace ps2::renderer::gpu::hw

#ifndef AT1_NATIVE_PC_ONLY
#include "../textures/resident_texture_alias_wgpu.cpp"
#endif

int main(int argc,char **argv) try {
    using namespace ps2::renderer::gpu;
    need(init(Mode::primary) && g_pc_scene,"headless renderer initialization");
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-materials") {
        hw::pc_material_test::pixels();
        hw::pc_material_test::overbright();
        hw::pc_material_test::texture_motion();
        return 0;
    }
    if (argc >= 2 && std::string_view(argv[1]) == "native-pc-world-bench") {
        const auto warmup=argc>2 ? unsigned(std::stoul(argv[2])) : 1u;
        const auto samples=argc>3 ? unsigned(std::stoul(argv[3])) : 3u;
        need(warmup && warmup<=20 && samples && samples<=100,"bounded World benchmark sample counts");
        hw::pc_material_test::benchmark(warmup,samples);
        return 0;
    }
#ifndef AT1_NATIVE_PC_ONLY
    if (argc == 2 && std::string_view(argv[1]) == "resident-materials") {
        resident_material_pixels();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="native-cold-states") return cold_states();
    if(argc==2 && std::string_view(argv[1])=="authored-batch") return authored_batch();
    if(argc==2 && std::string_view(argv[1])=="authored-capacity") return authored_capacity(32);
    if (argc == 2 && std::string_view(argv[1]) == "qhd-portrait-dialogue") {
        hw::qhd_portrait_dialogue_pixels();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "retained-pointer-geometry") {
        hw::retained_pointer_geometry_pixels();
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
        hw::persistent_world_source_fixture(true);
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
    if(argc==2 && std::string_view(argv[1])=="authored-depth") {
        hw::world_z16_replay_fixture(false,false,false,false,false,false,true);
        return 0;
    }
    if(argc==2 && (std::string_view(argv[1])=="native-depth-owner" ||
                  std::string_view(argv[1])=="native-depth-owner-snapshot")) {
        hw::native_depth_owner_fixture();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-floor-clip") {
        hw::world_z16_replay_fixture(false,false,false,false,false,true);
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-motion-resident-pso") {
        hw::world_z16_replay_fixture(false,false,false,false,false,false,false,true);
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-depth-snapshot-reuse") {
        hw::world_z16_replay_fixture(false,false,true);
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-storage-frontier") {
        hw::world_z16_replay_fixture(false,false,false,true);
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-source-import") {
        hw::world_z16_replay_fixture(false,false,false,false,true);
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="fused-world-field-waves") {
        hw::world_z16_replay_fixture(false,true);
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="camera-phase") {
        hw::world_z16_replay_fixture(true);
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="recycled-motion-history") {
        hw::seed_pool_fixture(true);
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="split-z16s-seed") {
        hw::split_z16s_seed_fixture();
        return 0;
    }
    hw::split_z16s_seed_fixture();
    hw::recycled_color_scratch_fixture(2400,1350,true);
    hw::recycled_color_scratch_fixture(3200,1800,false);
    if(argc==2 && std::string_view(argv[1])=="recycled-color-scratch") return 0;
    hw::sloped_startup_fixture();
    hw::finish_order_fixture();
    hw::world_field_clear_fixture();
    hw::world_z16_replay_fixture();
    hw::world_z16_replay_fixture(false,false,false,false,false,false,true);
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
