// Real WebGPU prefix copies and the renderer's retained endpoint leases.
#define AT1_NATIVE_AFAIL_HELPERS
#define __wrap_wgpuDeviceCreateTexture source_field_create_texture
#define __wrap_wgpuCommandEncoderBeginRenderPass source_field_begin_pass
#include "../../native_afail_wgpu.cpp"
#undef __wrap_wgpuDeviceCreateTexture
#undef __wrap_wgpuCommandEncoderBeginRenderPass
#include "gs/gpu/hwdraw.cpp"

namespace {
bool measure_seed{};
unsigned seed_allocations{},seed_copies{};
bool measure_seed_init{};
unsigned seed_init_copies{},seed_init_clears{};
bool measure_world{};
unsigned world_color_copies{},world_depth_copies{},world_passes{},world_field_passes{},world_material_groups{};
std::uint64_t world_color_copy_bytes{},world_depth_copy_bytes{};
WGPUBindGroupLayout watched_world_layout{};
WGPUBuffer watched_field_buffer{};
unsigned field_clear_calls{},field_compute_clears{},world_compute_dispatches{};
std::uint64_t field_clear_bytes{};
WGPUBuffer field_parameter_page{},captured_field_page{};
bool capture_field_page{};
unsigned field_parameter_copies{},queued_field_metadata{};
unsigned pose_page_allocations{},queued_pose_writes{};
unsigned wide_field_uploads{},wide_field_page_starts{},world_direct_resolves{},world_texture_imports{};
std::uint64_t field_parameter_copy_bytes{};
}

extern "C" void __real_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,
    const WGPUTexelCopyTextureInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder e,const WGPUTexelCopyTextureInfo *a,
    const WGPUTexelCopyTextureInfo *b,const WGPUExtent3D *n) {
    seed_copies+=measure_seed && wgpuTextureGetUsage(b->texture)==(WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst);
    seed_init_copies+=measure_seed_init;
    if (measure_world && wgpuTextureGetUsage(b->texture)==(WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst)) {
        const auto format=wgpuTextureGetFormat(b->texture);
        const auto bytes=std::uint64_t(n->width)*n->height*4;
        if (format==WGPUTextureFormat_RGBA8Unorm) { ++world_color_copies; world_color_copy_bytes+=bytes; }
        if (format==WGPUTextureFormat_R32Uint) { ++world_depth_copies; world_depth_copy_bytes+=bytes; }
    }
    __real_wgpuCommandEncoderCopyTextureToTexture(e,a,b,n);
}
extern "C" WGPURenderPassEncoder __wrap_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder encoder,
        const WGPURenderPassDescriptor *desc) {
    if (measure_world && desc && desc->label.data) {
        const auto &label=desc->label;
        const auto name=label.length==WGPU_STRLEN ? std::string_view(label.data) : std::string_view(label.data,label.length);
        world_passes+=name=="native resident world";
        world_field_passes+=name=="native field gather" || name=="native ordered field resolve";
    }
    if (measure_seed_init && desc && desc->colorAttachmentCount==1 &&
        desc->colorAttachments[0].loadOp==WGPULoadOp_Clear) ++seed_init_clears;
    return source_field_begin_pass(encoder,desc);
}
extern "C" WGPUBindGroup __real_wgpuDeviceCreateBindGroup(WGPUDevice,const WGPUBindGroupDescriptor *);
extern "C" WGPUBindGroup __wrap_wgpuDeviceCreateBindGroup(WGPUDevice device,const WGPUBindGroupDescriptor *desc) {
    world_material_groups+=measure_world && desc && desc->layout==watched_world_layout;
    return __real_wgpuDeviceCreateBindGroup(device,desc);
}
extern "C" void __real_wgpuCommandEncoderClearBuffer(WGPUCommandEncoder,WGPUBuffer,std::uint64_t,std::uint64_t);
extern "C" void __wrap_wgpuCommandEncoderClearBuffer(WGPUCommandEncoder encoder,WGPUBuffer buffer,
        std::uint64_t offset,std::uint64_t bytes) {
    if (measure_world && buffer==watched_field_buffer) { ++field_clear_calls; field_clear_bytes+=bytes; }
    __real_wgpuCommandEncoderClearBuffer(encoder,buffer,offset,bytes);
}
extern "C" WGPUComputePassEncoder __real_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder,const WGPUComputePassDescriptor *);
extern "C" WGPUComputePassEncoder __wrap_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder enc,
        const WGPUComputePassDescriptor *desc) {
    if (measure_world && desc && desc->label.data &&
        std::string_view(desc->label.data,desc->label.length==WGPU_STRLEN ? std::strlen(desc->label.data) : desc->label.length)=="native field direct resolve")
        ++world_direct_resolves;
    return __real_wgpuCommandEncoderBeginComputePass(enc,desc);
}
extern "C" void __real_wgpuComputePassEncoderDispatchWorkgroups(WGPUComputePassEncoder,
        std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_wgpuComputePassEncoderDispatchWorkgroups(WGPUComputePassEncoder pass,
        std::uint32_t x,std::uint32_t y,std::uint32_t z) {
    world_compute_dispatches+=measure_world;
    if (measure_world && x==ps2::gs::gpu::hw::world_field_clear_workgroups && y==1 && z==1) {
        ++field_clear_calls;
        ++field_compute_clears;
        field_clear_bytes+=ps2::gs::gpu::hw::field_sample_bytes;
    }
    __real_wgpuComputePassEncoderDispatchWorkgroups(pass,x,y,z);
}
extern "C" WGPUBuffer __real_wgpuDeviceCreateBuffer(WGPUDevice,const WGPUBufferDescriptor *);
extern "C" WGPUBuffer __wrap_wgpuDeviceCreateBuffer(WGPUDevice device,const WGPUBufferDescriptor *desc) {
    auto allocation=*desc;
    if (desc->size==ps2::gs::gpu::hw::field_sample_bytes &&
        desc->usage==(WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst)) allocation.usage|=WGPUBufferUsage_CopySrc;
    const auto &label=desc->label;
    const auto name=label.data ? std::string_view(label.data,label.length==WGPU_STRLEN ?
        std::strlen(label.data) : label.length) : std::string_view{};
    world_texture_imports+=measure_world && name=="native decoded texture" &&
        desc->usage==(WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc);
    if (measure_world && name=="replay world field metadata") {
        if (capture_field_page) allocation.usage|=WGPUBufferUsage_CopySrc;
        field_parameter_page=__real_wgpuDeviceCreateBuffer(device,&allocation);
        if (capture_field_page && field_parameter_page) {
            wgpuBufferAddRef(field_parameter_page);
            captured_field_page=field_parameter_page;
        }
        return field_parameter_page;
    }
    if (measure_world && name=="replay world uniform") {
        ++pose_page_allocations;
        allocation.usage|=WGPUBufferUsage_CopySrc;
    }
    return __real_wgpuDeviceCreateBuffer(device,&allocation);
}
extern "C" void __real_wgpuQueueWriteBuffer(WGPUQueue,WGPUBuffer,std::uint64_t,const void *,std::size_t);
extern "C" void __wrap_wgpuQueueWriteBuffer(WGPUQueue queue,WGPUBuffer buffer,std::uint64_t offset,
        const void *data,std::size_t bytes) {
    if (measure_world && bytes==136*sizeof(unsigned)) ++queued_field_metadata;
    if (measure_world && bytes==sizeof(ps2::gs::gpu::hw::WideWorldFieldMetadata)) {
        ++wide_field_uploads;
        wide_field_page_starts+=offset==0;
    }
    if (measure_world && bytes==sizeof(ps2::gs::gpu::hw::live::WorldUniform)) ++queued_pose_writes;
    __real_wgpuQueueWriteBuffer(queue,buffer,offset,data,bytes);
}
extern "C" void __real_wgpuCommandEncoderCopyBufferToBuffer(WGPUCommandEncoder,WGPUBuffer,std::uint64_t,
    WGPUBuffer,std::uint64_t,std::uint64_t);
extern "C" void __wrap_wgpuCommandEncoderCopyBufferToBuffer(WGPUCommandEncoder encoder,WGPUBuffer from,
        std::uint64_t src_offset,WGPUBuffer to,std::uint64_t dst_offset,std::uint64_t size) {
    if (measure_world && to==field_parameter_page) {
        ++field_parameter_copies;
        field_parameter_copy_bytes+=size;
    }
    __real_wgpuCommandEncoderCopyBufferToBuffer(encoder,from,src_offset,to,dst_offset,size);
}
extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice d,const WGPUTextureDescriptor *desc) {
    seed_allocations+=measure_seed && desc->usage==(WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst);
    return source_field_create_texture(d,desc);
}

namespace ps2::gs::gpu::hw {
namespace {
// Fixture executor. Production workers must be prewarmed and the single
// optional slot remains occupied until every worker has dropped its encoder.
template<class Output,class Finish>
bool finish_sealed(std::span<Output> ordered,Finish finish) {
    need(!ordered.empty() && ordered.size()<=4,"finite replay Finish worker count");
    std::array<std::jthread,4> workers;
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
    const auto cached=[](const Look &l,bool depth,unsigned key) {
        need(l.ok && pipe_key(l,depth,false)==key,"observed sloped GS pipeline identity");
        const auto found=g_gpu.pipelines.find(key);
        need(found!=g_gpu.pipelines.end() && found->second,"sloped descriptor already validated on startup");
        need(pipeline_for(l,depth,false)==found->second,"live sloped descriptor reuses startup handle");
    };
    cached(look,false,0x30007003);
    setup[0]=(setup[0]&~32u)|64u; // unmasked Z with alpha test
    setup[7]=(0x44u<<12)|(2u<<8)|(2u<<4)|5u; // GEQUAL Z, AFAIL=ZB_ONLY
    look=classify(setup,true);
    look.sloped_depth=true;
    need(look.two_pass,"sloped AFAIL retains both passes");
    cached(look,false,0x30017a03);
    cached(look,true,0x30037a03);

    const auto capture=g_gpu.field_pipelines;
    const auto commit=g_gpu.field_write;
    const auto resolve=g_gpu.field_resolve;
    need(g_gpu.world_field_gather && g_gpu.world_field_clear &&
        g_gpu.world_field_clear_group,"resident gather and compute clear ready at startup");
    need(resolve && std::ranges::all_of(capture,[](auto p) { return bool(p); }) &&
         std::ranges::all_of(commit,[](auto p) { return bool(p); }),"ordinary direct field PSOs ready at startup");
    need(field_pipelines_ok() && field_direct_ok() && capture==g_gpu.field_pipelines &&
         commit==g_gpu.field_write && resolve==g_gpu.field_resolve,"first field uses the prepared PSOs");
}

void world_field_clear_fixture() {
    const auto samples=g_gpu.field_samples;
    constexpr std::array sample{0x7f85e1c2u,0xb0025bacu};
    constexpr std::array<std::uint64_t,3> offsets{0,field_sample_bytes/2,field_sample_bytes-sizeof sample};
    for (const auto offset:offsets) wgpuQueueWriteBuffer(g_queue,samples,offset,sample.data(),sizeof sample);

    // Queue writes stay visible when a recorded clear is discarded.
    auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    need(record_world_field_clear(encoder),"encode an abandoned field clear");
    wgpuCommandEncoderRelease(encoder);

    const auto read=[&](bool clear) {
        auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        if (clear) need(record_world_field_clear(enc),"encode the submitted field clear");
        std::array<std::array<unsigned,2>,offsets.size()> actual{};
        auto output=gpu::make_buffer(sizeof actual,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        for (unsigned i=0;i<offsets.size();++i)
            wgpuCommandEncoderCopyBufferToBuffer(enc,samples,offsets[i],output,i*sizeof sample,sizeof sample);
        const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
        need(cmd,"finish field clear check");
        wgpuQueueSubmit(g_queue,1,&cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        need(read_replay_buffer(output,sizeof actual,actual.data()),"read field range sentinels");
        wgpuBufferRelease(output);
        return actual;
    };
    need(read(false)==std::array{sample,sample,sample},"canceled encoder leaves all nonzero field words");
    need(read(true)==std::array<std::array<unsigned,2>,offsets.size()>{},
         "one ordered dispatch zeros both words at the start, middle and end of the sample arena");
}

template<unsigned width,unsigned height>
void canonical_world_fixture(const auto &stamp,const auto &submit,WGPURenderPassColorAttachment (&colors)[2],
        WGPURenderPassDepthStencilAttachment &depth,WGPURenderPassDescriptor &pass,bool import_only);

void world_z16_replay_fixture(bool camera_fixture=false,bool fused_wave_fixture=false,bool snapshot_reuse_fixture=false,
        bool storage_fixture=false,bool shared_import_fixture=false,bool floor_fixture=false) {
    constexpr unsigned width=64,height=32;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    auto g=live::make_gen(width,height,width,height);
    const auto submit=[](WGPUCommandEncoder encoder) {
        const auto work=wgpuCommandEncoderFinish(encoder,nullptr);
        need(work,"finish world depth fixture");
        wgpuQueueSubmit(g_queue,1,&work);
        wgpuCommandBufferRelease(work);
        wgpuCommandEncoderRelease(encoder);
    };
    // One immutable decoded indexed material. Its modulate texel leaves
    // authored alpha intact and the retail fog stage still affects RGB.
    const auto field_texture=std::make_shared<DecodedTexture>();
    const std::array field_texel{0x80808080u};
    const std::array field_level{0u,1u,1u,0u};
    field_texture->pixels=gpu::make_buffer(4,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
    field_texture->levels=gpu::make_buffer(sizeof field_level,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue,field_texture->pixels,0,field_texel.data(),sizeof field_texel);
    wgpuQueueWriteBuffer(g_queue,field_texture->levels,0,field_level.data(),sizeof field_level);
    auto sprite_texture=std::make_shared<DecodedTexture>();
    const std::array samples{0x00101080u,0x20401080u,0x40804010u,0x80902040u,
                             0x20008090u,0x60001070u,0x80206010u,0x80607080u};
    const std::array sprite_level{0u,4u,2u,0u};
    sprite_texture->pixels=gpu::make_buffer(sizeof samples,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
    sprite_texture->levels=gpu::make_buffer(sizeof sprite_level,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue,sprite_texture->pixels,0,samples.data(),sizeof samples);
    wgpuQueueWriteBuffer(g_queue,sprite_texture->levels,0,sprite_level.data(),sizeof sprite_level);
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
            draw.setup[7]=0x05044215u;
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
        material->buffer=resident_buffer(std::span<const unsigned>(material->setup),WGPUBufferUsage_Storage);
        node->material=std::move(material);
        node->mesh=resident_mesh(source);
        node->state=world_uniform(draw,*g,*node->mesh);
        node->uniform=upload_world_parameters(node->state);
        node->program_uniform=upload_world_model({});
        node->scissor={0,0,width,height};
        return node;
    };
    const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    live::LOp draw{};
    draw.picture_layout=77; draw.motion_clear=std::array<std::uint8_t,4>{2,3,7,154};
    live::motion_begin_native(*g,draw);
    auto &frame=*g->motion->native;

    // Freeze the real paired seed at the last two distinct Z16 codes.
    WGPURenderPassColorAttachment colors[]{WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT,WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view=g->color_view; colors[0].clearValue={2./255,3./255,7./255,154./255};
    colors[1].view=g->depth_owner->integer_view; colors[1].clearValue={65534,0,0,0};
    for (auto &color:colors) { color.loadOp=WGPULoadOp_Clear; color.storeOp=WGPUStoreOp_Store; }
    auto depth=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view=g->depth_view; depth.depthLoadOp=WGPULoadOp_Clear; depth.depthStoreOp=WGPUStoreOp_Store;
    depth.depthClearValue=65534.f/16777216.f;
    auto pass=WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    pass.colorAttachmentCount=2; pass.colorAttachments=colors; pass.depthStencilAttachment=&depth;
    auto clear=wgpuCommandEncoderBeginRenderPass(encoder,&pass);
    wgpuRenderPassEncoderEnd(clear); wgpuRenderPassEncoderRelease(clear);
    g->depth_owner->exact_float_view=g->depth_owner->z16_range=true;
    need(live::motion_snapshot_seed(encoder,*g) && frame.seed->exact_z16,"seed owns certified R32 and float Z16");
    submit(encoder);

    if (shared_import_fixture) {
        canonical_world_fixture<width,height>(stamp,submit,colors,depth,pass,true);
        return;
    }

    auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst;
    desc.format=WGPUTextureFormat_RGBA8Unorm;
    const auto out_color=wgpuDeviceCreateTexture(g_device,&desc);
    desc.format=WGPUTextureFormat_Depth32Float;
    const auto out_depth=wgpuDeviceCreateTexture(g_device,&desc);
    const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({77,width,height},77,out_color,out_depth,0xffffffu);
    wgpuTextureRelease(out_color); wgpuTextureRelease(out_depth);
    need(bool(output),"exclusive world replay sample output");
    const auto add=[&](auto node) {
        frame.world_nodes.emplace(OrderedSceneFrame::WorldKey{1,node->source.object.instance},node);
        frame.actions.emplace_back(OrderedSceneFrame::World(node));
    };
    struct Encoders {
        std::array<WGPUCommandEncoder,4> values{};
        ~Encoders() { for (auto encoder:values) if (encoder) wgpuCommandEncoderRelease(encoder); }
    };
    struct SealedCommands {
        std::array<WGPUCommandBuffer,4> values{};
        ~SealedCommands() { for (auto command:values) if (command) wgpuCommandBufferRelease(command); }
    };
    const auto run=[&](unsigned expected_color_copies,unsigned expected_depth_copies,unsigned expected_passes=0,
            unsigned expected_field_passes=0,unsigned pieces=1,bool concurrent=false,
            const OrderedSceneFrame *other=nullptr,::at1::scene_motion::Sample time={1,2}) {
        Encoders encoders;
        for (auto &encoder:std::span(encoders.values).first(pieces))
            encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        const auto enc=encoders.values[0];
        const auto &right=other ? *other : frame;
        need(frame.prepare_pair(right,enc),"prepare world depth replay");
        world_color_copies=world_depth_copies=world_passes=world_field_passes=world_material_groups=0;
        world_color_copy_bytes=world_depth_copy_bytes=0;
        watched_world_layout=g_gpu.world_layout;
        watched_field_buffer=g_gpu.field_samples;
        field_clear_calls=field_compute_clears=0; field_clear_bytes=0;
        field_parameter_page=nullptr;
        field_parameter_copies=queued_field_metadata=0;
        field_parameter_copy_bytes=0;
        measure_world=true;
        const auto used=pieces>1 ? frame.record_ordered(right,time,std::span(encoders.values).first(pieces),*output) :
            unsigned(frame.record_sample(right,time,enc,*output));
        need(used==pieces,"record found every required balanced frontier");
        measure_world=false;
        need(world_color_copies==expected_color_copies && world_depth_copies==expected_depth_copies,
            "world replay copies only the unproved planes");
        need(!expected_passes || world_passes==expected_passes,"resident world render passes");
        need(world_field_passes==expected_field_passes,"resident ordered field passes");
        need(!queued_field_metadata && field_parameter_copies==unsigned(expected_field_passes!=0) &&
            field_parameter_copy_bytes>=expected_field_passes/2*sizeof(FieldMetadata),
            "field metadata coalesces into one command-owned copy");
        std::array<unsigned,width*height*3> pixels{};
        const auto read=gpu::make_buffer(sizeof pixels,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const WGPUExtent3D extent{width,height,1};
        unsigned plane=0;
        for (auto tex:{output->color(),live::native_replay_scratch(width,height)->depth_owner->integer,output->depth()}) {
            auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=tex;
            if (plane==2) src.aspect=WGPUTextureAspect_DepthOnly;
            auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=read;
            dst.layout={width*height*4ull*plane++,width*4,height};
            wgpuCommandEncoderCopyTextureToBuffer(encoders.values[used-1],&src,&dst,&extent);
        }
        const auto before=queue_submits;
        SealedCommands commands;
        const auto ordered=std::span(commands.values).first(pieces);
        const auto finish=[&](unsigned i) { return wgpuCommandEncoderFinish(encoders.values[i],nullptr); };
        const auto started=std::chrono::steady_clock::now();
        if (concurrent) need(finish_sealed(ordered,finish),"every chunk finished on the bounded workers");
        else for (unsigned i=0;i<ordered.size();++i) need(ordered[i]=finish(i),"finish ordered replay");
        need(queue_submits==before,"no Finish worker submits a partial pose");
        const auto fence=wgpuQueueSubmitForIndex(g_queue,ordered.size(),ordered.data());
        need(fence && queue_submits==before+1,"all chunks consume one queue index");
        if (pieces>1)
            std::cout<<(concurrent ? "Parallel" : "Serial")<<" Finish of "<<pieces<<" chunks: "
                     <<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count()<<" ms including submit.\n";
        need(read_replay_buffer(read,sizeof pixels,pixels.data()),"read all three replay attachments");
        wgpuBufferRelease(read);
        return pixels;
    };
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
            need(node->state.floor_info[0]==(clipped ? 2u : 0u),"floor half-plane qualification");
            return node;
        };
        add(polygon(true));
        const auto actual=run(0,0);
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(actual==run(0,0),"authored floor matches serial composition");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        frame.actions.clear();frame.world_nodes.clear();frame.geometry.reset();
        add(polygon(false));
        const auto expected=run(0,0);
        constexpr unsigned inside=18*width+32, outside=8*width+12,plane=width*height;
        need(actual==expected && actual[inside]!=actual[outside] &&
             actual[inside+plane]==65535u && actual[outside+plane]==65534u,
             "authored floor clipping preserves coverage, RGBA and both Z planes");
        std::puts("Authored floor clip matches independent geometry and ordered composition.");
        return;
    }
    if (snapshot_reuse_fixture) {
        constexpr unsigned spot=6*width+6,plane=width*height;
        const auto reader=[&](unsigned id,unsigned z,unsigned color) {
            auto n=stamp(id,z,color,2,0x30);
            n->material->look.storage_depth=true;
            n->material->look.sloped_depth=false;
            n->material->look.zwrite=false;
            return n;
        };
        add(reader(1,65534,0x80112233u));
        add(reader(2,65535,0x80445566u));
        const auto read_only=run(0,1,1);
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(read_only==run(0,1,2),"grouping retains serial exact Z reuse");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        need(read_only[spot]==0x9a445566u && read_only[spot+plane]==65534u &&
            read_only[spot+2*plane]==std::bit_cast<unsigned>(65534.f/16777216.f),
            "overlapping read-only World draws reuse one exact Z snapshot");
        add(stamp(3,65536,0x80778899u,1,0x30));
        add(reader(4,65535,0x80ffffffu)); // Must see Z = 65536, not the stale seed.
        const auto after_write=run(0,2,3);
        need(after_write[spot]==0x9a778899u && after_write[spot+plane]==65536u &&
            after_write[spot+2*plane]==std::bit_cast<unsigned>(65536.f/16777216.f),
            "depth writer invalidates the snapshot before the next reader");
        std::cout<<"World depth snapshots: overlapping readers 2 -> 1 exact copies, "
                    "with post-write recopy and expected color/raw/float pixels.\n";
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
        const auto grouped=run(2,2,2);
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        const auto serial=run(3,3,3);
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
        const auto planes=run(1,2,2);
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        const auto serial_planes=run(1,2,3);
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
        const auto split=run(0,0,1,4);
        need(world_direct_resolves-first==2,"two separate full field waves must each resolve");
        const auto second=world_direct_resolves;
        unsetenv("AT1_WORLD_FIELD_FUSED_WAVES_QA");
        const auto joined=run(0,0,1,2);
        need(world_direct_resolves-second==1,"fused full waves must share one ordered resolve");
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(joined==split && joined==run(32,32,33),"fused overlap differs in RGBA, raw or float Z");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        constexpr unsigned plane=width*height;
        need(joined[plane+5*width+5]==32 && joined[plane+5*width+12]==23 &&
             joined[plane+20*width+5]==32 && joined[plane+20*width+12]==65543 &&
             joined[5*width+5]!=joined[5*width+12],
             "fused readback must cover overlap, first-only, second-only and untouched samples");
        prepare(true);
        const auto refused=run(1,1,2,4);
        setenv("AT1_WORLD_FIELD_FUSED_WAVES_QA","0",1);
        need(refused==run(1,1,2,4),"unsupported World material must close the fused frontier");
        std::cout<<"Fused adjacent 16+16 World waves: 4 -> 2 field render passes, 2 -> 1 resolves, "
                   "exact RGBA/raw Z16S/float Z and an ineligible ordered boundary.\n";
        unsetenv("AT1_WORLD_FIELD_FUSED_WAVES_QA");
        prepare(false,3);
        setenv("AT1_WORLD_FIELD_RESIDUAL_QA","0",1);
        const auto baseline=run(3,3,4,2);
        const auto before_residual=world_direct_resolves;
        unsetenv("AT1_WORLD_FIELD_RESIDUAL_QA");
        const auto residual=run(0,0,1,2);
        need(world_direct_resolves-before_residual==1,"residual snapshots must share the existing field resolve");
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(residual==baseline && residual==run(19,19,20),"adopting residual snapshots changed RGBA, raw or float Z");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        need(residual[plane+5*width+5]==26 && residual[plane+5*width+12]==23 &&
             residual[plane+20*width+5]==26 && residual[plane+20*width+12]==65543,
             "residual readback must cover overlap, first-only, second-only and untouched depths");
        prepare(true,3);
        const auto blocked=run(4,4,5,2);
        setenv("AT1_WORLD_FIELD_RESIDUAL_QA","0",1);
        need(blocked==run(4,4,5,2),"ineligible material blocks short residual adoption");
        std::cout<<"Three overlapping residual World draws: 3 -> 0 copies per plane, 5 -> 2 World passes "
                   "after the Z32 prefix, one resolve retained; exact RGBA/raw Z16S/float Z.\n";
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
        owner.values[0]=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        need(frame.prepare_pair(incoming,owner.values[0]),"prepare shared camera pair");
        const auto endpoints=frame.world_endpoints;
        const auto limit=OrderedSceneFrame::camera_pair_limit;
        need(endpoints.size()==5 && endpoints[0].camera_pair==0 && endpoints[1].camera_pair==0 &&
            endpoints[2].camera_pair==1 && endpoints[3].camera_pair==limit && endpoints[4].camera_pair==limit,
            "exact pair shares a lease; different bits and changing object data keep their own paths");
        const auto sample_exact=[&](::at1::scene_motion::Sample phase) {
            frame.world_endpoints=endpoints;
            const auto shared=run(0,0,0,0,1,false,&incoming,phase);
            for(auto &endpoint:frame.world_endpoints) endpoint.camera_pair=limit;
            need(shared==run(0,0,0,0,1,false,&incoming,phase),"shared phase equals original RGBA, raw and float bytes");
            return shared;
        };
        const auto early=sample_exact({1,4});
        const auto later=sample_exact({3,4});
        need(early!=later,"moving exact camera changes real raster samples");
        std::puts("camera phase PASS: 3 draws share 2 exact camera pairs, changed tint and signed-zero controls refuse; whole RGBA/raw/float match at two poses");
        return;
    }
    constexpr unsigned spot=6*width+6,plane=width*height;
    add(stamp(1,65535,0x801020f0,2,0x3a)); // GreaterEqual passes.
    add(stamp(2,65535,0x80ffffff,3,0x32)); // Greater at equal depth fails.
    add(stamp(3,65534,0x8000ff00,2,0x3a)); // One code below fails.
    add(stamp(4,65535,0x40405010,2,0x3a,true)); // Actual destination blend is still captured.
    const auto paired=run(1,0);
    frame.seed->exact_z16=false;
    need(paired==run(1,4),"hardware and integer replay agree in every color, raw Z and float Z pixel");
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
        const auto enc=encoders.values[0]=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        need(frame.prepare_pair(next,enc), "publish matching native endpoints in source order");
        const auto &ends=frame.world_endpoints;
        need(ends.size()==4 && ends[0].right==moved.get() && ends[0].model_changes && ends[0].tint_changes &&
             !ends[1].right && !ends[2].right && ends[3].right==next.world_nodes.at({1,4}).get() &&
             !ends[3].model_changes && !ends[3].tint_changes,
             "moved, cut, missing and static source identities keep their exact pairing");
        const auto *prepared=ends.data();
        need(frame.prepare_pair(next,enc) && ends.data()==prepared,"the same successor reuses its ordered matching");
        need(frame.prepare_pair(frame,enc) && !frame.record_sample(next,{1,2},enc,*output),
             "a replaced successor cannot sample identities from the prior pair");
    }

    // The next replay starts with a clear. A Z32 write can leave high bits
    // that the following Z16 compare must ignore even though float Z sees them.
    frame.actions.clear(); frame.world_nodes.clear(); frame.seed.reset();
    add(stamp(5,65543,0x80ffffff,1,0x30));
    add(stamp(6,8,0x80706050,2,0x3a));
    const auto mixed=run(0,1);
    need(mixed[spot]==0x9a706050u && mixed[spot+plane]==8u &&
         mixed[spot+2*plane]==std::bit_cast<unsigned>(8.f/16777216.f),
         "wide raw Z write revokes the paired Z16 comparison for later masked reads");
    // The first pair only touches at a scissor edge, so it can share the
    // actual snapshot and render pass. The third primitive blends into the
    // first and must therefore sample a fresh copy of its rectangle.
    frame.actions.clear(); frame.world_nodes.clear();
    auto left=stamp(7,11,0x80202080,2,0x30,true);
    auto right=stamp(8,20,0x80008020,2,0x30,true);
    auto over=stamp(9,12,0x40804020,2,0x30,true);
    left->scissor=over->scissor={0,0,16,height};
    right->scissor={16,0,16,height};
    add(left); add(right); add(over);
    const auto grouped=run(2,2,2);
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    const auto serial=run(3,3,3);
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    need(grouped==serial,"ordered disjoint frontier matches every serial RGBA, raw Z and float Z pixel");
    need(grouped[spot]==0x9a503050 && grouped[spot+plane]==12u &&
         grouped[6*width+20]==0x9a008020 && grouped[6*width+20+plane]==20u,
         "both disjoint and overlapping passes produce their ordered colors and Z");

    // Copy the small gap once per plane without changing either frontier.
    left->scissor=over->scissor={4,4,12,10};
    right->scissor={17,4,12,10};
    const auto near_union=run(2,2,2);
    const auto near_color_bytes=world_color_copy_bytes,near_depth_bytes=world_depth_copy_bytes;
    setenv("AT1_WORLD_COPY_SEPARATE_QA","1",1);
    const auto near_separate=run(3,3,2);
    unsetenv("AT1_WORLD_COPY_SEPARATE_QA");
    constexpr unsigned near_gap_bytes=1*10*4;
    need(near_union==near_separate && near_color_bytes==world_color_copy_bytes+near_gap_bytes &&
         near_depth_bytes==world_depth_copy_bytes+near_gap_bytes,
         "bounded union saves one command per plane and copies exactly the gap");
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(near_union==run(3,3,3),"bounded gap union preserves every ordered RGBA, raw and float Z pixel");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");

    // A sparse group shares the pass but exceeds the byte allowance.
    left->scissor=over->scissor={4,4,6,10};
    right->scissor={32,4,6,10};
    const auto sparse_union=run(3,3,2);
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(sparse_union==run(3,3,3),"over-budget sparse group keeps local copies and exact output");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    // Only the absolute cap refuses this larger union.
    const std::array separated_large{scene_snapshot_batch::Rect{0,0,512,1024},
        scene_snapshot_batch::Rect{517,0,512,1024}};
    unsigned large_copies=0;
    scene_snapshot_batch::emit_copy_regions(separated_large,[&](auto){++large_copies;},4096);
    need(large_copies==2,"the absolute gap cap also limits relatively dense frontiers");
    std::cout<<"Resident World bounded union: 3 to 2 copies per plane with 40 extra bytes per plane and exact RGBA/raw Z/float Z; sparse gaps kept local.\n";

    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    add(stamp(399,65543,0x80704020u,1,0x30));
    for(unsigned i=0;i<4;++i)
        add(stamp(400+i,100+i,0x40406080u+i,2,0x3a,true,i%2?64u:65u,false,i%2?3:4));
    const auto &quad=*frame.world_nodes.at({1,400});
    const auto &quad_camera=quad.source.object.source.camera;
    need(live::certify_world_strip(*quad.mesh,quad.state,quad_camera)==live::WorldStripProof::accepted,
         "varying-Z Cartesian strip passes the decoupled affine certificate");
    auto z_projection=quad_camera;
    z_projection.projection[2][0]=1.f;
    need(live::certify_world_strip(*quad.mesh,quad.state,z_projection)==live::WorldStripProof::chart,
         "depth affecting clip X is refused");
    auto z_billboard=quad.state;
    z_billboard.billboard[2][1]=1.f;
    need(live::certify_world_strip(*quad.mesh,z_billboard,quad_camera)==live::WorldStripProof::chart,
         "depth affecting clip Y is refused");
    auto cut=quad_camera;
    cut.projection[2][3]=1;
    need(live::certify_world_strip(*quad.mesh,quad.state,cut)==live::WorldStripProof::chart,"near-crossing chart refused");
    auto reflected=quad.state;reflected.parameters[2]=1.f;
    need(live::certify_world_strip(*quad.mesh,reflected,quad_camera)==live::WorldStripProof::chart,"reflected route refused");
    auto edge=quad.state;edge.billboard[3][0]-=4;
    need(live::certify_world_strip(*quad.mesh,edge,quad_camera)==live::WorldStripProof::raster,"viewport edge refused");
    auto tiny=*quad.mesh;tiny.bounds[1][0]=tiny.bounds[0][0]+.0001f;
    need(live::certify_world_strip(tiny,quad.state,quad_camera)==live::WorldStripProof::raster,"quantization uncertainty refused");
    setenv("AT1_WORLD_FIELD_CLEAR_QA","1",1);
    const auto one_slot=run(0,0,1,2);
    const auto one_slot_bytes=field_clear_bytes;
    need(one_slot[plane+6*width+6]>=100u && one_slot[plane+20*width+20]>one_slot[plane+6*width+6],
         "the two original triangle interiors retain distinct interpolated Z");
    setenv("AT1_WORLD_FIELD_STRIP_PAIR_QA","0",1);
    const auto two_slots=run(0,0,1,2);
    unsetenv("AT1_WORLD_FIELD_STRIP_PAIR_QA");
    need(one_slot==two_slots && one_slot_bytes && field_clear_bytes==2*one_slot_bytes,
         "four varying-Z native strips preserve all RGBA/Z pixels and use half the sample storage");
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(one_slot==run(8,8,9),"affine strip gather matches the original ordered triangle painter");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    const auto overlap=stamp(404,120,0x40602050u,2,0x3a,true,64u,false,2);
    need(live::certify_world_strip(*overlap->mesh,overlap->state,overlap->source.object.source.camera)==live::WorldStripProof::shape,
         "overlapping authored rectangle lookalike refused");
    add(overlap);
    const auto mixed_slots=run(0,0,1,2);
    const auto mixed_bytes=field_clear_bytes;
    setenv("AT1_WORLD_FIELD_STRIP_PAIR_QA","0",1);
    const auto unmerged_overlap=run(0,0,1,2);
    unsetenv("AT1_WORLD_FIELD_STRIP_PAIR_QA");
    unsetenv("AT1_WORLD_FIELD_CLEAR_QA");
    need(mixed_slots==unmerged_overlap && mixed_bytes>one_slot_bytes && field_clear_bytes-mixed_bytes==one_slot_bytes,
         "overlapping strip retains both ordered samples next to shared affine lanes");
    std::cout<<"Native Z-decoupled field strip: 4 shared lanes, half samples and exact RGBA/raw Z/float Z; coupled and overlapping strips refused\n";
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
        const auto draws_before=draw_calls;
        const auto bounded=run(0,0,1,4);
        const auto old_draws=draw_calls-draws_before;
        const auto old_dispatches=world_compute_dispatches;
        setenv("AT1_WORLD_FIELD_WIDE_QA","1",1);
        world_compute_dispatches=0;
        const auto new_draws_begin=draw_calls;
        need(bounded==run(0,0,1,distant ? 4 : 2),"wider stock strip group preserves every color and both depths");
        need(old_draws-(draw_calls-new_draws_begin)==(distant ? 0u : 2u) &&
             old_dispatches-world_compute_dispatches==(distant ? 0u : 1u),
             "wider group erases two commit draws and one resolve dispatch only inside its density bound");
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(bounded==run(64,64,65),"wider strip result matches serial overlap and depth order");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        unsetenv("AT1_WORLD_FIELD_WIDE_QA");
    }
    std::cout<<"Native Qmap field width: 32 overlapping strips remove two render passes, a resolve dispatch and two draws; sparse union keeps both groups.\n";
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
        const auto draws_before=draw_calls;
        const auto bounded=run(3,3,4,12,3,true);
        const auto old_draws=draw_calls-draws_before;
        const auto old_dispatches=world_compute_dispatches;
        setenv("AT1_WORLD_FIELD_WIDE_QA","1",1);
        world_compute_dispatches=0;
        const auto new_draws_begin=draw_calls;
        need(bounded==run(3,3,4,6,3,true) &&
             old_draws==draw_calls-new_draws_begin+6 &&
             old_dispatches==world_compute_dispatches+3,
             "three widened chunks preserve serial tails and remove six render passes, three resolves and six draws");
        setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(bounded==run(198,198,199,0,3,true),"three widened chunks match every fully serial Z and color plane");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        const auto before=queue_submits;
        {
            Encoders abandoned;
            const auto encoders=std::span(abandoned.values).first(3);
            for (auto &enc:encoders) enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
            capture_field_page=measure_world=true;
            need(frame.record_ordered(frame,{1,2},encoders,*output)==3,"record a disposable widened span");
            capture_field_page=measure_world=false;
            SealedCommands commands;
            need(finish_sealed(std::span(commands.values).first(3),[&](unsigned i) {
                return wgpuCommandEncoderFinish(encoders[i],nullptr);
            }),"fully finish the unsubmitted widened span");
        }
        std::array<unsigned,4> metadata{};
        need(queue_submits==before && captured_field_page &&
             read_replay_buffer(captured_field_page,sizeof metadata,metadata.data()) &&
             std::ranges::all_of(metadata,[](auto word) { return word==0; }),
             "discarding a widened span cannot publish its field metadata");
        wgpuBufferRelease(std::exchange(captured_field_page,nullptr));
        unsetenv("AT1_WORLD_FIELD_WIDE_QA");
    }
    std::cout<<"Three widened World chunks: six fewer render passes, three fewer compute dispatches, six fewer draws, unchanged exact snapshots and RGBA/raw Z/float Z.\n";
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
    const auto rolling=run(0,0,1,4);
    constexpr unsigned far=23*width+41;
    need(rolling[plane+3*width+3]==21u && rolling[plane+far]==25u,
         "both field groups retain the last ordered raw depth at their interiors");

    // The explicit compatible-tape fence reproduces draining the whole
    // sixteen-entry window. It changes no attachment data of its own.
    const auto boundary=frame.actions.begin()+1+field_batch_max;
    frame.actions.insert(boundary,OrderedSceneFrame::Copy::depth);
    frame.geometry.reset();
    need(rolling==run(4,4,5,2),"rolling suffix avoids four copies per plane and two render passes");
    frame.actions.erase(frame.actions.begin()+1+field_batch_max);
    frame.geometry.reset();
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(rolling==run(18,18,19),"rolling cap preserves exact RGBA, raw depth and float depth in source order");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    frame.geometry.reset();

    // The overlapping run uses the retail field equation. A wide first
    // write leaves low Z=7. The zero-alpha, zero-AREF shape must update Z,
    // FB_ONLY must keep that Z, and GEQUAL must accept the final tie.
    frame.actions.clear(); frame.world_nodes.clear();
    add(stamp(10,65543,0x80ffffff,1,0x30));
    add(stamp(11,8,0x00102030,2,0x3a,true,0u));
    add(stamp(12,12,0x3f102030,2,0x3a,true,64u));
    add(stamp(13,9,0x80b03824,2,0x3a,true,64u));
    add(stamp(14,9,0x4154a618,2,0x3a,true,64u));
    add(stamp(15,8,0xc0f0f0f0,2,0x3a,true,64u));
    const auto direct_field=run(0,0,1,2);
    need(world_material_groups==6,"five cold field materials plus the serial prefix material");
    need(direct_field==run(0,0,1,2) && world_material_groups==0,
         "warm field bindings reuse all material groups and every pixel");
    setenv("AT1_WORLD_FIELD_UNCACHED_QA","1",1);
    const auto uncached_field=run(0,0,1,2);
    unsetenv("AT1_WORLD_FIELD_UNCACHED_QA");
    need(direct_field==uncached_field && world_material_groups==5,
         "uncached field creates five material groups with byte-identical output");
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    const auto serial_field=run(5,5,6);
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    need(direct_field==serial_field,"resident gather and direct resolve match all serial color and depth pixels");

    const auto discarded=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    capture_field_page=measure_world=true;
    field_parameter_page=nullptr;
    field_parameter_copies=queued_field_metadata=0;
    need(frame.record_sample(frame,{1,2},discarded,*output),"record a field replay for cancellation");
    capture_field_page=measure_world=false;
    need(captured_field_page && field_parameter_copies==1 && !queued_field_metadata,
         "abandoned field replay owns exactly one copy");
    wgpuCommandEncoderRelease(discarded);
    std::array<unsigned,4> metadata{};
    need(read_replay_buffer(captured_field_page,sizeof(metadata),metadata.data()) &&
        std::ranges::all_of(metadata,[](auto word) {return word==0;}),
        "abandoned field replay cannot upload metadata on the next queue submission");
    wgpuBufferRelease(std::exchange(captured_field_page,nullptr));

    capture_field_page=true;
    need(direct_field==run(0,0,1,2),"field color and depth survive cancellation");
    capture_field_page=false;
    need(captured_field_page && read_replay_buffer(captured_field_page,sizeof(metadata),metadata.data()) &&
        metadata[0]==5 && metadata[1]==2,"submitted field copies the exact shape count and first tag");
    wgpuBufferRelease(std::exchange(captured_field_page,nullptr));
    std::cout<<"Resident World field staging: zero queue writes, one copy; canceled page untouched.\n";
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
        const auto tagged=run(0,0,2,2*groups);
        const auto expected_clears=groups>254 ? 2u : 1u;
        need(field_clear_calls==expected_clears && field_compute_clears==expected_clears &&
             field_clear_bytes==expected_clears*field_sample_bytes,
             "one compute dispatch clears the complete world range at domain entry and tag wrap");
        setenv("AT1_WORLD_FIELD_COPY_CLEAR_QA","1",1);
        const auto full_copy=run(0,0,2,2*groups);
        unsetenv("AT1_WORLD_FIELD_COPY_CLEAR_QA");
        need(tagged==full_copy && !field_compute_clears && field_clear_calls==expected_clears &&
             field_clear_bytes==expected_clears*field_sample_bytes,"compute and copy full clears give exact RGBA and both depths");
        setenv("AT1_WORLD_FIELD_CLEAR_QA","1",1);
        const auto cleared=run(0,0,2,2*groups);
        unsetenv("AT1_WORLD_FIELD_CLEAR_QA");
        need(!field_compute_clears && field_clear_calls==groups,"reference clears every field rectangle");
        need(tagged==cleared && tagged[spot]==0x9a00ffaau && tagged[spot+plane]==65543u,
             "field holes reject stale samples before and across tag wrap");
    };
    check_tags(2);
    check_tags(255);
    frame.actions=prior_actions; frame.world_nodes=prior_nodes; frame.geometry.reset();
    // A field-qualified tail below the four-run admission minimum binds
    // its real saved planes on demand through the exact serial path.
    frame.actions.erase(frame.actions.begin()+3,frame.actions.end());
    const auto fallback=run(2,2,3);
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(fallback==run(2,2,3),"unadmitted field tail lazily binds exact serial snapshots");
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
    const auto eviction_reference=run(field_batch_max+4,field_batch_max+4,field_batch_max+5);
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    setenv("AT1_WORLD_FIELD_UNCACHED_QA","1",1);
    const auto eviction_replay=run(field_batch_max,field_batch_max,2,2);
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
    add(sprite(803,30,112,64,false));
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
    const auto sprite_gather=run(0,0,1,2);
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    const auto sprite_serial=run(4,4,5);
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    need(sprite_gather==sprite_serial && sprite_gather[spot]!=sprite_gather[6*width+40] &&
         sprite_gather[spot+plane]>=20 && sprite_gather[spot+plane]<=30,
         "resident rectangle blend, texel chart and both Z planes match the exact ordered painter");
    std::cout<<"Native textured rectangles: exact RGBA and both Z planes in two shared passes; four copies per plane removed.\n";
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
    const auto reference_a=run(0,0,1,2,1,false,&moved,{1,4});
    const auto reference_b=run(0,0,1,2,1,false,&moved,{3,4});
    need(reference_a!=reference_b,"the two poses have distinct rendered values");
    const auto transient_groups=world_material_groups;
    setenv("AT1_WORLD_POSE_REUSE_QA","1",1);
    pose_page_allocations=queued_pose_writes=0;
    need(run(0,0,1,2,1,false,&moved,{1,4})==reference_a &&
         pose_page_allocations==1 && world_material_groups==transient_groups && !queued_pose_writes,
         "the first sample allocates a bounded pose page and warms the exact material keys");
    const auto reused_page=live::LV.world_sample_pose_page;
    const auto copy_page=[&] {
        std::array<unsigned,52> data{};
        need(read_replay_buffer(reused_page.get(),sizeof data,data.data()),"read back the first pose slot");
        return data;
    };
    const auto first_slot=copy_page();
    const auto abandoned_pose=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    measure_world=true;
    need(frame.record_sample(moved,{1,2},abandoned_pose,*output),"record a distinct pose before abandoning it");
    measure_world=false;
    const auto abandoned_work=wgpuCommandEncoderFinish(abandoned_pose,nullptr);
    need(abandoned_work,"finish abandoned pose without submit");
    wgpuCommandBufferRelease(abandoned_work);
    wgpuCommandEncoderRelease(abandoned_pose);
    need(copy_page()==first_slot,"an abandoned pose does not change the shared page");
    need(run(0,0,1,2,1,false,&moved,{3,4})==reference_b &&
         live::LV.world_sample_pose_page==reused_page && pose_page_allocations==1 &&
         !world_material_groups && !queued_pose_writes,
         "another time sample reuses every warm group with exact packed color and both depth planes");
    need(copy_page()!=first_slot,"the submitted later pose changed the sample data");
    unsetenv("AT1_WORLD_POSE_REUSE_QA");
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    need(reference_b==run(4,4,5,0,1,false,&moved,{3,4}),
         "warm shared pose matches serial raw Z and blend oracle");
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    std::cout<<"Native World pose bindings: warm moving rectangles create zero material groups; canceled copy leaves the page unchanged.\n";
    // Interleaved compatibility and World field gathers share one arena.
    // The small ordinary footprints put both batches under the World clear.
    frame.actions.clear(); frame.world_nodes.clear(); frame.geometry.reset();
    add(stamp(16,65543,0x80ffffff,1,0x30));
    const auto add_ordinary=[&](unsigned z,unsigned color) {
        const auto material=stamp(100+z,z,color,2,0x3a,true,64u)->material;
        OrderedSceneFrame::Draw draw;
        draw.destination=true;
        draw.texture=field_texture; draw.setup=material->setup;
        draw.setup[48]=z;
        draw.run.look=material->look;
        draw.run.snapshot_afail=1; draw.run.shapes=1; draw.run.vertices=3;
        draw.run.counts={3};
        draw.run.scissor[2]=width; draw.run.scissor[3]=height;
        for (unsigned i=0;i<3;++i) {
            draw.vertices.push_back({i==1 ? 14.f : 2.f,i==2 ? 14.f : 2.f,0.f,
                float(color&255u),float((color>>8)&255u),float((color>>16)&255u),float(color>>24),
                0.f,0.f,1.f,255.f,0u});
        }
        frame.actions.emplace_back(std::move(draw));
    };
    for (unsigned z=8;z<=11;++z) add_ordinary(z,0x80707070);
    for (unsigned z=12;z<=15;++z) add(stamp(100+z,z,0x80909090,2,0x3a,true,64u));
    for (unsigned z=16;z<=19;++z) add_ordinary(z,0x804080c0);
    const auto mixed_waves=run(2,2,1,2);
    need(mixed_waves==run(2,2,1,2,3) && mixed_waves==run(2,2,1,2,3,true),
         "three balanced serial and parallel Finish chunks match unsplit RGBA and both depth planes");
    {
        Encoders abandoned;
        for (auto &encoder:std::span(abandoned.values).first(3))
            encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        OrderedSceneFrame::ChunkProof chunks{std::span(abandoned.values).subspan(1,2)};
        const auto before=queue_submits;
        capture_field_page=measure_world=true;
        need(frame.record_sample(frame,{1,2},abandoned.values[0],*output,&chunks) && chunks.used==2,
             "record three closed disposable chunks");
        capture_field_page=measure_world=false;
        {
            SealedCommands discarded;
            const auto finish=[&](unsigned i) { return wgpuCommandEncoderFinish(abandoned.values[i],nullptr); };
            need(finish_sealed(std::span(discarded.values).first(3),finish),"finish abandoned chunks in parallel");
        }
        need(queue_submits==before,"discarding a fully finished batch submits no prefix");
        std::array<unsigned,4> words{};
        need(captured_field_page && read_replay_buffer(captured_field_page,sizeof(words),words.data()) &&
             std::ranges::all_of(words,[](auto word){return word==0;}),
             "later queue work cannot flush metadata from the canceled pose");
        wgpuBufferRelease(std::exchange(captured_field_page,nullptr));
    }
    need(frame.geometry->fields.size()==2 && frame.geometry->fields[0].batches.size()==1 &&
         frame.geometry->fields[1].batches.size()==1,"retained field arena ownership ends at World");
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
    const auto private_a=run(2,2,1,4,1,false,&mixed_right,{1,4});
    const auto private_b=run(2,2,1,4,1,false,&mixed_right,{3,4});
    need(private_a!=private_b,"both dirty World waves evaluate changed authored state");
    setenv("AT1_WORLD_POSE_REUSE_QA","1",1);
    const auto extra_pose_allocations=pose_page_allocations;
    need(run(2,2,1,4,3,true,&mixed_right,{1,4})==private_a &&
         live::LV.world_sample_pose_page==reused_page && pose_page_allocations==extra_pose_allocations,
         "three queue-ordered chunks match the private page oracle on the existing pose page");
    auto limits=WGPU_LIMITS_INIT;
    need(wgpuDeviceGetLimits(g_device,&limits)==WGPUStatus_Success,"pose page alignment");
    const auto alignment=limits.minUniformBufferOffsetAlignment;
    const auto stride=(sizeof(live::WorldUniform)+alignment-1)/alignment*alignment;
    const auto read_mixed_page=[&] {
        std::vector<unsigned> words(8*stride/sizeof(unsigned));
        need(read_replay_buffer(reused_page.get(),words.size()*sizeof(unsigned),words.data()),"read both World waves' pose slots");
        return words;
    };
    const auto mixed_pose_a=read_mixed_page();
    {
        Encoders abandoned;
        const auto encoders=std::span(abandoned.values).first(3);
        for (auto &enc:encoders) enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        const auto before=queue_submits;
        need(frame.record_ordered(mixed_right,{1,2},encoders,*output)==3,"record disposable dirty World chunks");
        SealedCommands commands;
        need(finish_sealed(std::span(commands.values).first(3),[&](unsigned i) {
            return wgpuCommandEncoderFinish(encoders[i],nullptr);
        }),"finish all disposable dirty World chunks in parallel");
        need(queue_submits==before,"abandoned dirty chunks never submit a prefix");
    }
    need(read_mixed_page()==mixed_pose_a,"canceled chunks leave all eight shared pose slots byte-exact");
    need(run(2,2,1,4,3,true,&mixed_right,{3,4})==private_b && !world_material_groups &&
         pose_page_allocations==extra_pose_allocations && !queued_pose_writes,
         "warm three-chunk pose creates zero groups and matches private-page color, raw Z and float Z");
    need(read_mixed_page()!=mixed_pose_a,"later submitted chunks publish new parameters");
    unsetenv("AT1_WORLD_POSE_REUSE_QA");
    for (unsigned z=20;z<=23;++z) frame.world_nodes.erase({1,100+z});
    frame.actions.resize(frame.actions.size()-4);
    std::cout<<"Three-chunk World pose page: exact RGBA and both depth planes with zero warm material groups; abandoned batch leaves both World waves unchanged.\n";
    frame.geometry.reset();
    for (auto &action:frame.actions)
        if (auto *draw=std::get_if<OrderedSceneFrame::Draw>(&action)) draw->run.snapshot_afail=0;
    setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
    const auto mixed_serial=run(12,12,5);
    unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
    need(mixed_waves==mixed_serial && mixed_waves[spot]==0x9a3f7fbfu && mixed_waves[spot+plane]==19u,
         "later ordinary batch retains color and depth across intervening resident field gather");
    std::cout<<"resident Z16 replay: byte-exact color and both Z planes; one color and zero Z snapshots vs four Z snapshots\n"
             <<"resident world frontier: two passes and two snapshots per plane vs three; all pixels identical\n"
             <<"resident world field: two shared passes, zero copies per plane vs five; all pixels identical\n"
             <<"resident field material: zero warm group creations vs five uncached; all pixels identical\n";

    canonical_world_fixture<width,height>(stamp,submit,colors,depth,pass,false);
}

template<unsigned width,unsigned height>
void canonical_world_fixture(const auto &stamp,const auto &submit,WGPURenderPassColorAttachment (&colors)[2],
        WGPURenderPassDepthStencilAttachment &depth,WGPURenderPassDescriptor &pass,bool import_only) {
    // Exercise actual IMAGE/CLUT source commands. Reuse a material across
    // its two captured latch positions in one canonical World tape.
    constexpr unsigned bp=0x3300,pal0=0x3340,pal1=0x3380;
    const auto upload=[](unsigned page,unsigned psm,unsigned w,unsigned h,const auto &data) {
        State image{};
        image.bitbltbuf=std::uint64_t(page)<<32 | 1ull<<48 | std::uint64_t(psm)<<56;
        image.trxreg=w | std::uint64_t(h)<<32;
        image_begin(image);
        image_data(reinterpret_cast<const std::uint8_t *>(data.data()),sizeof data);
    };
    std::array<unsigned char,64> indexed{};
    upload(bp,PSMT8,8,8,indexed);
    std::array<unsigned,256> clut{};
    std::array<unsigned,2> slots{};
    for (unsigned j=0;j<2;++j) {
        const auto pal=j ? pal1 : pal0;
        clut.fill(j ? 0x8000ff00 : 0x800000ff);
        upload(pal,PSMCT32,16,16,clut);
        const auto tex0=std::uint64_t(bp)|(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(3ull<<26)|(3ull<<30)|
                        (1ull<<34)|(std::uint64_t(pal)<<37);
        load_clut(tex0,0);
        slots[j]=g_clut_slot;
        g_clut_use[slots[j]]=clut_keep;
        flush_all();
        gpu::submit();
    }
    need(slots[0]!=slots[1],"distinct native indexed palette latches");
    {
        std::array<unsigned,2> first_entries{};
        const auto read=gpu::make_buffer(sizeof first_entries,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        for (unsigned i=0;i<2;++i)
            wgpuCommandEncoderCopyBufferToBuffer(enc,g_clut,slots[i]*kClutEntries*4ull,read,i*4,4);
        submit(enc);
        need(read_replay_buffer(read,sizeof first_entries,first_entries.data()),"read both actual source CLUTs");
        wgpuBufferRelease(read);
        need(first_entries==std::array{0x800000ffu,0x8000ff00u},"production palette loads preserve both source slots");
    }
    struct SourceResult {
        std::array<unsigned,width*height*3> pixels{};
        unsigned passes{},dispatches{},draws{},color_copies{},depth_copies{},prefixes{},uploads{},pages{};
        unsigned clears{},compute_clears{},imports{};
        std::uint64_t clear_bytes{};
    };
    enum class Domain { single_call, carried, isolated, split, wrap, shared_import, palette_import };
    const auto source_run=[&](bool wide,bool wrap,bool serial=false,Domain domain=Domain::single_call) -> SourceResult {
        if (wide) setenv("AT1_WORLD_SOURCE_FIELD_WIDE_QA","1",1);
        if (serial) setenv("AT1_WORLD_SERIAL_SNAPSHOT_QA","1",1);
        need(live::LV.ops.empty(),"source fixture begins a fresh tape");
        auto target=live::make_gen(width,height,width,height);
        const auto init=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        colors[0].view=target->color_view;
        colors[1].view=target->depth_owner->integer_view;
        colors[1].clearValue.r=65543;
        depth.view=target->depth_view;
        depth.depthClearValue=65543.f/16777216.f;
        auto initialize=wgpuCommandEncoderBeginRenderPass(init,&pass);
        wgpuRenderPassEncoderEnd(initialize);wgpuRenderPassEncoderRelease(initialize);
        submit(init);
        // Distinct immutable parameter pages stay leased by native WGPU
        // commands even when the source arena rolls or explicitly resets.
        const auto on_tape=[&](const std::shared_ptr<live::WorldInstance> &node) {
            auto &op=live::push_op(live::LOp::World,target.get());
            op.world=node;
        };
        const auto bind_indexed_source=[&](const auto &node) {
            auto &words=node->material->setup;
            words[12]=bp; words[13]=1; words[15]=3u|(3u<<8);
            fmt_words(PSMT8,bp,1,words.data()+25);
            node->material->buffer=resident_buffer(std::span<const unsigned>(words),WGPUBufferUsage_Storage);
        };
        auto a=stamp(4000,19,0x80808080,2,0x3a,true,64u,false,3);
        auto b=std::make_shared<live::WorldInstance>(*a);
        a->source.setup[22]=slots[0]; b->source.setup[22]=slots[1];
        bind_indexed_source(a);
        b->source.object.source.anchor[0]=30.f;
        b->state=world_uniform(b->source,*target,*b->mesh);
        b->uniform=upload_world_parameters(b->state);
        const bool palette_change=domain==Domain::palette_import;
        const bool separate_materials=palette_change || domain==Domain::shared_import;
        const bool multi_call=domain!=Domain::single_call && !separate_materials;
        if (separate_materials) {
            // Start with a real import followed by three independent World
            // materials that resolve to its immutable texture.
            texture_import::invalidate();
            for (unsigned i=0;i<(palette_change ? 8u : 4u);++i) {
                const auto slot=i/4;
                auto node=stamp(4010+i,19+i,0x80808080u-(i%4)*0x00070707u,2,0x3a,true,64u,false,3);
                node->source.setup[22]=slots[slot];
                node->material->texture.reset();
                if (slot) node->source.object.source.anchor[0]=30.f;
                bind_indexed_source(node);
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
        struct Closed {
            std::vector<WGPUCommandBuffer> commands;
            ~Closed() { for (const auto cmd:commands) wgpuCommandBufferRelease(cmd); }
            void finish(WGPUCommandEncoder enc) {
                const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
                need(cmd,"close required source prefix");
                commands.push_back(cmd);
                wgpuCommandEncoderRelease(enc);
            }
        } closed;
        hw::SceneEncodeChunks chunks{&closed,[](void *data,WGPUCommandEncoder &enc) {
            static_cast<Closed *>(data)->finish(enc);
            enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        }};
        auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        world_color_copies=world_depth_copies=world_passes=world_field_passes=world_compute_dispatches=0;
        wide_field_uploads=wide_field_page_starts=world_direct_resolves=world_texture_imports=0;
        field_clear_calls=field_compute_clears=0;
        field_clear_bytes=0;
        watched_field_buffer=g_gpu.field_samples;
        const auto initial_draws=draw_calls;
        measure_world=true;
        if (multi_call) {
            need(!hw::scene_encode(enc,1,nullptr,nullptr,&chunks) && chunks.world_field_tag==3,
                 "fresh canonical domain starts with tag 2");
            // Give another writer the same arena and actual tag-1 shader on
            // the same encoder. Its partial clear cannot resurrect tag 2.
            setenv("AT1_WORLD_FIELD_CLEAR_QA","1",1);
            need(!hw::scene_encode(enc,2,nullptr,nullptr),"independent tag 1 writer");
            unsetenv("AT1_WORLD_FIELD_CLEAR_QA");
            need(chunks.world_field_tag==3,"tag 1 writer does not change the canonical tag");
            if (domain==Domain::isolated) chunks.world_field_tag=0;
            if (domain==Domain::split) chunks.work=512;
            if (domain==Domain::wrap) chunks.world_field_tag=255;
            need(!hw::scene_encode(enc,3,nullptr,nullptr,&chunks),"third ordered scene frontier");
            const auto expected=domain==Domain::wrap ? 256u :
                domain==Domain::carried ? 4u : 3u;
            need(chunks.world_field_tag==expected,"canonical tag advances or restarts at the correct frontier");
            if (domain==Domain::isolated) chunks.world_field_tag=0;
        }
        need(!hw::scene_encode(enc,~0u,nullptr,nullptr,&chunks),"canonical World source closes all passes");
        measure_world=false;
        SourceResult result;
        result.passes=world_field_passes; result.dispatches=world_direct_resolves;
        result.draws=draw_calls-initial_draws; result.color_copies=world_color_copies; result.depth_copies=world_depth_copies;
        result.prefixes=static_cast<unsigned>(closed.commands.size());
        result.uploads=wide_field_uploads;result.pages=wide_field_page_starts;
        result.imports=world_texture_imports;
        result.clears=field_clear_calls; result.compute_clears=field_compute_clears; result.clear_bytes=field_clear_bytes;
        const auto read=gpu::make_buffer(sizeof result.pixels,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const WGPUExtent3D area{width,height,1};
        unsigned lane=0;
        for (auto texture:{target->color,target->depth_owner->integer,target->depth}) {
            auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=texture;
            if (lane==2) src.aspect=WGPUTextureAspect_DepthOnly;
            auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=read;
            dst.layout={width*height*4ull*lane++,width*4,height};
            wgpuCommandEncoderCopyTextureToBuffer(enc,&src,&dst,&area);
        }
        closed.finish(enc);
        hw::scene_submitted();
        if (wrap) hw::scene_reset(true);
        need(wgpuQueueSubmitForIndex(g_queue,closed.commands.size(),closed.commands.data())!=0,"submit exact source prefix span");
        need(read_replay_buffer(read,sizeof result.pixels,result.pixels.data()),"read canonical exact color and both depth planes");
        wgpuBufferRelease(read);
        unsetenv("AT1_WORLD_SOURCE_FIELD_WIDE_QA");
        unsetenv("AT1_WORLD_SERIAL_SNAPSHOT_QA");
        return result;
    };
    const auto verify_import=[&] {
        const auto shared=source_run(false,false,false,Domain::shared_import);
        const auto shared_serial=source_run(false,false,true,Domain::shared_import);
        need(shared.imports==1 && shared_serial.imports==1,"four separate World materials share one real texture import");
        std::cout<<"Canonical World textures: imports="<<shared.imports<<" field passes="<<shared.passes
                 <<" resolves="<<shared.dispatches<<" snapshot copies="<<shared.color_copies<<'/'<<shared.depth_copies
                 <<" serial snapshot copies="<<shared_serial.color_copies<<'/'<<shared_serial.depth_copies<<'\n';
        // The serial route snapshots both planes for each of the eight triangles.
        need(shared.passes==2 && shared.dispatches==1 && !shared.color_copies && !shared.depth_copies &&
             !shared_serial.passes && shared_serial.color_copies==8 && shared_serial.depth_copies==8,
             "World texture cache hits keep four overlapping strips in one canonical gather and resolve");
        constexpr auto shared_pixel=8*width+8;
        need(shared.pixels==shared_serial.pixels && shared.pixels[shared_pixel]!=shared.pixels[0] &&
             shared.pixels[width*height+shared_pixel]!=65543u,
             "shared-import World gather preserves ordered RGBA, raw Z16S and float depth");
        std::cout<<"Canonical World texture reuse: one real import and four overlapping materials in one gather and resolve. RGBA and both depth planes match serial snapshots.\n";
        const auto palette_groups=source_run(false,false,false,Domain::palette_import);
        const auto palette_serial=source_run(false,false,true,Domain::palette_import);
        need(palette_groups.imports==2 && palette_serial.imports==2 &&
             palette_groups.passes==4 && palette_groups.dispatches==2 &&
             !palette_groups.color_copies && !palette_groups.depth_copies &&
             palette_groups.pixels==palette_serial.pixels,
             "an indexed palette miss still closes the previous World group before importing");
    };
    if (import_only) {
        verify_import();
        return;
    }
    const auto prior=source_run(false,false);
    const auto wide_source=source_run(true,false);
    const auto serial_source=source_run(false,false,true);
    need(prior.pixels==wide_source.pixels && prior.pixels==serial_source.pixels &&
         prior.passes==wide_source.passes+4 && prior.dispatches==wide_source.dispatches+2 &&
         prior.draws==wide_source.draws+4 && !wide_source.color_copies && !wide_source.depth_copies &&
         !prior.color_copies && !prior.depth_copies,
         "canonical palette boundary preserves exact planes with two wider groups");
    const auto red=wide_source.pixels[8*width+8],green=wide_source.pixels[8*width+40];
    need((red&0xffu)>((red>>8)&0xffu) && (green&0xffu)<((green>>8)&0xffu),
         "real indexed source palette changes distinguish both retained material groups");
    const auto bounded_wrap=source_run(false,true);
    const auto wide_wrap=source_run(true,true);
    need(bounded_wrap.pixels==wide_wrap.pixels && wide_wrap.uploads>128 && wide_wrap.pages>=2 &&
         wide_wrap.prefixes>=3 && bounded_wrap.prefixes==wide_wrap.prefixes,
         "canonical wide metadata rolls 128 slots and survives source reset before closed prefixes submit");
    std::cout<<"Canonical Qmap width32: real CLUT change exact; four fewer render passes, two fewer dispatches and four fewer draws; retained prefixes survive metadata rollover/reset.\n";
    const auto carried=source_run(false,false,false,Domain::carried);
    const auto isolated=source_run(false,false,false,Domain::isolated);
    const auto split=source_run(false,false,false,Domain::split);
    const auto forced_wrap=source_run(false,false,false,Domain::wrap);
    const auto restarted=source_run(false,false,false,Domain::carried);
    need(carried.pixels==isolated.pixels && carried.pixels==split.pixels &&
         carried.pixels==forced_wrap.pixels && carried.pixels==restarted.pixels,
         "same-encoder tags, tag 1 writer, split, wrap and fresh submit preserve all pixels and both Z planes");
    need(carried.clears==2 && carried.compute_clears==1 && isolated.clears==4 &&
         isolated.compute_clears==3 && carried.clear_bytes+2*field_sample_bytes==isolated.clear_bytes &&
         !carried.prefixes && carried.passes==isolated.passes && carried.draws==isolated.draws,
         "two full clear dispatches removed without changing draws or physical prefixes");
    need(split.prefixes==1 && split.clears==3 && split.compute_clears==2 &&
         !forced_wrap.prefixes && forced_wrap.clears==3 && forced_wrap.compute_clears==2 &&
         restarted.clears==carried.clears && restarted.clear_bytes==carried.clear_bytes,
         "physical split and wrap clear, fresh logical submit keeps one initial clear");
    std::cout<<"Canonical field domain: four calls and one tag-1 writer use 1 full + 1 partial clear vs 3 full + 1 partial. Split and wrap each add one full clear, with exact color/raw/float depth.\n";
    verify_import();
}

void recycled_color_scratch_fixture(unsigned width,unsigned height,bool two_snapshots) {
    using namespace live;
    constexpr unsigned rgb0=0x4f32a175, rgb1=0xc84d12e9, raw_z=0x9ab34121;
    constexpr unsigned logical_w=640,logical_h=448;
    hw::scene_reset(true);
    hw::scene_extent(width,height,logical_w,logical_h,true);
    const auto starting_bytes=g_scene_shadow_bytes;
    auto gen=make_gen(width,height,logical_w,logical_h);
    need(gen && gen->depth_owner,"native backing for recycle fixture");
    make_shadow(*gen);
    if(two_snapshots) make_source_snapshot(*gen);
    need(gen->shadow_view && (!two_snapshots || gen->source_snapshot_view),"native color scratches");
    const auto scratch_bytes=std::uint64_t(width)*height*(two_snapshots ? 8 : 4);
    need(g_scene_shadow_bytes==starting_bytes+scratch_bytes,"charged precise scratch bytes");

    auto write=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    auto row=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    const std::array<unsigned,2> colors{rgb0,rgb1};
    const WGPUExtent3D row_size{2,1,1},pixel_size{1,1,1};
    write.texture=gen->color;
    row.bytesPerRow=sizeof colors;row.rowsPerImage=1;
    wgpuQueueWriteTexture(g_queue,&write,colors.data(),sizeof colors,&row,&row_size);
    write.texture=gen->depth_owner->integer;
    row.bytesPerRow=sizeof raw_z;
    wgpuQueueWriteTexture(g_queue,&write,&raw_z,sizeof raw_z,&row,&pixel_size);
    const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT,to=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=gen->color;to.texture=gen->shadow;
    wgpuCommandEncoderCopyTextureToTexture(encoder,&from,&to,two_snapshots ? &pixel_size : &row_size);
    if(two_snapshots) {
        from.origin.x=to.origin.x=1;to.texture=gen->source_snapshot;
        wgpuCommandEncoderCopyTextureToTexture(encoder,&from,&to,&pixel_size);
    }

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
    auto wgsl=WGPU_SHADER_SOURCE_WGSL_INIT;
    wgsl.code={shader.data(),shader.size()};
    auto module_desc=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    module_desc.nextInChain=&wgsl.chain;
    const auto module=wgpuDeviceCreateShaderModule(g_device,&module_desc);
    auto pipeline_desc=WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.compute.module=module;pipeline_desc.compute.entryPoint={"recycle_check",13};
    const auto pipeline=wgpuDeviceCreateComputePipeline(g_device,&pipeline_desc);
    const auto layout=wgpuComputePipelineGetBindGroupLayout(pipeline,0);
    const auto read=gpu::make_buffer(3*sizeof(unsigned),WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc);
    WGPUBindGroupEntry entries[4];
    for(unsigned i=0;i<4;++i) {entries[i]=WGPU_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;}
    entries[0].textureView=gen->shadow_view;
    entries[1].textureView=two_snapshots ? gen->source_snapshot_view : gen->shadow_view;
    entries[2].textureView=gen->depth_owner->integer_view;
    entries[3].buffer=read;entries[3].size=WGPU_WHOLE_SIZE;
    auto group_desc=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    group_desc.layout=layout;group_desc.entryCount=4;group_desc.entries=entries;
    const auto group=wgpuDeviceCreateBindGroup(g_device,&group_desc);
    const auto pass=wgpuCommandEncoderBeginComputePass(encoder,nullptr);
    wgpuComputePassEncoderSetPipeline(pass,pipeline);
    wgpuComputePassEncoderSetBindGroup(pass,0,group,0,nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass,1,1,1);
    wgpuComputePassEncoderEnd(pass);wgpuComputePassEncoderRelease(pass);
    wgpuBindGroupRelease(group);wgpuBindGroupLayoutRelease(layout);
    wgpuComputePipelineRelease(pipeline);wgpuShaderModuleRelease(module);
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuCommandEncoderRelease(encoder);

    const auto color=gen->color, float_depth=gen->depth, exact_depth=gen->depth_owner->integer;
    const auto depth_snapshot=gen->depth_owner->snapshot;
    LV.retired.push_back(std::move(gen));
    scene_submitted();
    const auto &spare=LV.recycled.front();
    need(spare && spare->color==color && spare->depth==float_depth,"same backing admitted to pool");
    need(!spare->shadow && !spare->shadow_view && !spare->source_snapshot && !spare->source_snapshot_view &&
         !spare->scene_shadow_bytes && g_scene_shadow_bytes==starting_bytes,
         "recycle pool retains retired color scratch");
    // The actual submission happens after removing the Gen's last scratch
    // refs. Previously recorded texture copies and sampled reads own them.
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);
    const auto next=make_gen(width,height,logical_w,logical_h);
    need(next && next->color==color && next->depth==float_depth &&
         next->depth_owner->integer==exact_depth && next->depth_owner->snapshot==depth_snapshot,
         "same color and depth planes reused after scratch retirement");
    std::array<unsigned,3> words{};
    need(read_replay_buffer(read,sizeof words,words.data()) && words==std::array{rgb0,rgb1,raw_z},
         "queued pre-retirement command changed exact color or Z");
    wgpuBufferRelease(read);
    std::cout<<"recycled "<<width<<"x"<<height<<" scratch_bytes_released="<<scratch_bytes
             <<" color_float_raw_depth_reused=1 old_reads_exact=3"<<std::endl;
}

void split_z16s_seed_fixture() {
    using namespace live;
    constexpr unsigned w=64,h=8,layout=411;
    constexpr unsigned pixels=w*h,color_bytes=pixels*4;
    using Target=::at1::wgpu_scene::HeldSceneTarget;
    const WGPUExtent3D extent{w,h,1};
    hw::scene_reset(true);
    hw::scene_extent(w,h,w,h);
    hw::scene_motion_capture(true);
    auto source=make_gen(w,h,w,h);
    auto &z=*source->depth_owner;
    const auto texture=[&](WGPUTextureFormat format,WGPUTextureUsage usage) {
        auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.dimension=WGPUTextureDimension_2D;desc.size=extent;desc.format=format;desc.usage=usage;
        return std::shared_ptr<std::remove_pointer_t<WGPUTexture>>(wgpuDeviceCreateTexture(g_device,&desc),wgpuTextureRelease);
    };
    const auto output_color=texture(WGPUTextureFormat_RGBA8Unorm,
        WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst|WGPUTextureUsage_TextureBinding);
    const auto output_depth=texture(WGPUTextureFormat_Depth32Float,
        WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst);
    const auto output=Target::retain({layout,w,h},991,output_color.get(),output_depth.get(),0xffffff,source->x_scale);
    const auto scratch=native_replay_scratch(w,h);
    need(bool(output) && scratch,"exclusive replay target");
    const auto submit=[&](WGPUCommandEncoder enc,bool handoff=true) {
        const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&cmd);
        wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);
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
        const auto write=[&](WGPUTexture dst,const Image &data) {
            auto to=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;to.texture=dst;
            auto rows=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;rows.bytesPerRow=w*4;rows.rowsPerImage=h;
            wgpuQueueWriteTexture(g_queue,&to,data.data(),sizeof data,&rows,&extent);
        };
        write(source->color,c.rgba);write(z.integer,c.raw);
        const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto depth=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=z.view;depth.depthLoadOp=WGPULoadOp_Clear;depth.depthStoreOp=WGPUStoreOp_Store;
        depth.depthClearValue=float_z;
        auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;desc.depthStencilAttachment=&depth;
        const auto pass=wgpuCommandEncoderBeginRenderPass(enc,&desc);
        wgpuRenderPassEncoderEnd(pass);wgpuRenderPassEncoderRelease(pass);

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
        const auto planes=known && !stale ? known->float_known ? 1u : 2u : 3u;
        need(seed_copies-before==planes && c.seed->color &&
            bool(c.seed->depth)==(planes>=2) && bool(c.seed->exact)==(planes==3),
            "default/known seed planes follow current revision");
        submit(enc);
        return c;
    };
    const auto replay=[&](const Captured &c,unsigned copies,unsigned clears) {
        const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        seed_init_copies=seed_init_clears=0;
        measure_seed_init=true;
        need(record_motion_seed(enc,*c.seed,*output,*scratch->depth_owner),"record exact split seed");
        measure_seed_init=false;
        need(seed_init_copies==copies && seed_init_clears==clears,"replay copy/clear count");
        const auto values=gpu::make_buffer(3ull*color_bytes,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const std::array planes{output->color(),scratch->depth_owner->integer,output->depth()};
        for(unsigned i=0;i<planes.size();++i) {
            auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=planes[i];
            if(i==2) from.aspect=WGPUTextureAspect_DepthOnly;
            auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=values;to.layout={std::uint64_t(i)*color_bytes,w*4,h};
            wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&extent);
        }
        submit(enc,false);
        std::array<Image,3> result{};
        need(read_replay_buffer(values,sizeof result,result.data()) &&
             result==std::array{c.rgba,c.raw,c.depth},"every replayed seed RGBA/raw/float bit exact");
        wgpuBufferRelease(values);
    };
    auto unknown=capture(1,{});
    const auto endpoint=capture(2,SeedDepthValue{517,true});
    const auto unused=capture(3,SeedDepthValue{109,false});
    const auto original=unknown.seed->color;
    const auto before_overflow=seed_allocations;
    const auto overflow=capture(4,SeedDepthValue{63,true},true,false);
    need(!overflow.seed && seed_allocations==before_overflow,
        "leased seeds exhaust the pool without overflow allocations");
    replay(unknown,3,0); replay(endpoint,1,1);
    // This endpoint had no reader before the pool filled; its first reader
    // still sees the original raw and independently copied float Z.
    replay(unused,2,1);
    unknown.seed.reset();
    auto pair=capture(5,SeedDepthValue{0,true});
    need(pair.seed->color==original,"unknown to pair reused only color");
    replay(pair,1,1); pair.seed.reset();
    auto raw=capture(6,SeedDepthValue{51,false});
    need(raw.seed->color==original && raw.seed->depth && !raw.seed->exact,"pair to raw restored only float");
    replay(raw,2,1);
    const auto float_backing=raw.seed->depth;
    raw.seed.reset();
    const auto full=capture(7,{});
    need(full.seed->color==original && full.seed->depth==float_backing && full.seed->exact,"raw to unknown restored raw backing");
    replay(full,3,0);
    replay(endpoint,1,1); replay(unused,2,1);
    hw::scene_motion_capture(false);
    std::puts("split Z16S seed: exact unknown/pair/raw transitions, unclaimed old endpoints and CT24 alpha");
}

void seed_pool_fixture(bool recycled_motion_only=false) {
    hw::scene_motion_capture(true);
    const auto submit=[](WGPUCommandEncoder encoder) {
        const auto command=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&command);
        wgpuCommandBufferRelease(command);
        wgpuCommandEncoderRelease(encoder);
        hw::scene_submitted();
    };
    const auto begin_prefix=[&](WGPUCommandEncoder encoder,live::Gen &g,unsigned token,std::uint64_t layout,bool admitted=true) {
        auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        WGPURenderPassColorAttachment cs[]{WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT,WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        cs[0].view=g.color_view; cs[0].clearValue={double(token&255)/255,0,0,1};
        cs[1].view=g.depth_owner->integer_view; cs[1].clearValue={double(token),0,0,0};
        for (auto &c:cs) { c.loadOp=WGPULoadOp_Clear; c.storeOp=WGPUStoreOp_Store; }
        auto z=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        z.view=g.depth_view; z.depthLoadOp=WGPULoadOp_Clear; z.depthStoreOp=WGPUStoreOp_Store;
        z.depthClearValue=float(token&15)/16.f;
        desc.colorAttachments=cs; desc.colorAttachmentCount=2; desc.depthStencilAttachment=&z;
        const auto pass=wgpuCommandEncoderBeginRenderPass(encoder,&desc);
        wgpuRenderPassEncoderEnd(pass); wgpuRenderPassEncoderRelease(pass);
        live::LOp op{};
        op.g=&g; op.after=1; op.picture=token; op.picture_layout=layout;
        op.motion_epoch=live::LV.motion_epoch; op.texture_seal=true;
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
    const auto capture=[&](WGPUCommandEncoder encoder,live::Gen &g,unsigned token,std::uint64_t layout) {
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
        const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        begin_prefix(encoder,*abandoned,17,51);
        motion_track_depth(*abandoned);
        auto &history=*abandoned->motion;
        need(bool(history.depth_claim),"abandoned prefix owns a depth claim");
        history.depth_claim->frozen=motion_copy_depth(encoder,*abandoned);
        need(bool(history.depth_claim->frozen),"abandoned exact frozen depth");
        const std::weak_ptr old_seed=history.native->seed;
        const std::weak_ptr old_claim=history.depth_claim;
        const auto sealed=capture(encoder,*retained,18,52); // move the seed pool to the next chart
        need(old_seed.use_count()==2 && old_claim.use_count()==1,"pool and retired history retain the old planes");

        constexpr unsigned plane_bytes=words*sizeof(unsigned);
        const auto read=gpu::make_buffer(6ull*plane_bytes,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        unsigned plane=0;
        const auto read_plane=[&](WGPUTexture texture,WGPUTextureAspect aspect=WGPUTextureAspect_All) {
            auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            src.texture=texture; src.aspect=aspect;
            auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
            dst.buffer=read; dst.layout={std::uint64_t(plane_bytes)*plane++,w*4,h};
            const WGPUExtent3D extent{w,h,1};
            wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        };
        const auto read_seed=[&](const OrderedSceneFrame::Seed &value) {
            read_plane(value.color);
            read_plane(value.exact);
            read_plane(value.depth,WGPUTextureAspect_DepthOnly);
        };
        read_seed(*history.native->seed);
        const auto color=abandoned->color;
        const auto depth=abandoned->depth_owner.get();
        LV.retired.push_back(std::move(abandoned));
        // Match async source handoff: end the host tape before finishing the
        // queued encoder. Its commands have already bound the old planes.
        hw::scene_submitted();
        need(old_seed.use_count()==1 && old_claim.expired(),"recycled generation releases motion history; only pool backing remains");
        const auto reused=make_gen(w,h,w,h);
        need(reused && reused->color==color && reused->depth_owner.get()==depth,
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
        wgpuBufferRelease(read);
        std::cout<<"recycled motion history released "<<4*plane_bytes
                 <<" logical bytes; all old and independently sealed RGBA/raw/float Z pixels exact\n";
    }
    if (recycled_motion_only) {
        hw::scene_motion_capture(false);
        return;
    }
    {
        auto a=live::make_gen(64,8,64,8), b=live::make_gen(64,8,64,8), c=live::make_gen(64,8,64,8);
        auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        std::optional left=capture(enc,*a,17,53);
        const auto right=capture(enc,*b,18,53);
        need(left->target->disjoint(*right.target) && seed(*left).color!=seed(right).color,"live ends do not alias");
        submit(enc);
        // Hold the old left while a third endpoint captures, then enqueue a
        // reader of every old plane. Drop it and overwrite on the next submit
        // without waiting for GPU completion of that reader.
        enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        std::optional third=capture(enc,*c,19,53);
        const auto a_color=seed(*left).color;
        const auto read=gpu::make_buffer(64*8*4*3,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        unsigned plane=0;
        const WGPUExtent3D extent{64,8,1};
        for (auto t:{seed(*left).color,seed(*left).exact,seed(*left).depth}) {
            auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=t;
            if (plane==2) src.aspect=WGPUTextureAspect_DepthOnly;
            auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=read;
            dst.layout={64*8*4ull*plane++,64*4,8};
            wgpuCommandEncoderCopyTextureToBuffer(enc,&src,&dst,&extent);
        }
        submit(enc);
        left.reset();
        enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        std::optional fourth=capture(enc,*a,20,53);
        need(seed(*fourth).color==a_color,"retired prefix reused after handoff");
        const auto pending=seed(*fourth).color;
        wgpuTextureAddRef(pending); // keep the raw identity distinguishable after the pool drops it
        fourth.reset();
        // This capture has not reached scene_submitted: even without a CPU
        // lease its encoder may still need this storage. All slots are busy.
        const auto before_alloc=seed_allocations,before_copy=seed_copies;
        const auto refused=begin_prefix(enc,*a,21,53,false);
        live::seal_motion(enc,refused,true);
        need(!hw::take_scene_motion(21,53) && seed_allocations==before_alloc &&
             seed_copies==before_copy,"pending and leased seeds refuse without allocation or copy");
        submit(enc);
        std::array<unsigned,64*8*3> pixels{};
        need(read_replay_buffer(read,sizeof pixels,pixels.data()),"read exact old prefix");
        need(pixels[0]==0xff000011 && pixels[64*8]==17 && pixels[64*8*2]==std::bit_cast<unsigned>(1.f/16),
             "old RGBA, integer Z and float Z remain exact across reuse");
        wgpuBufferRelease(read);
        const auto freed=seed(*third).color;
        third.reset();
        enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        const auto other_layout=capture(enc,*c,22,54);
        need((seed(other_layout).color==pending || seed(other_layout).color==freed) &&
             seed(other_layout).color!=seed(right).color,
             "same-extent chart change reuses only handed-off unleased backing");
        submit(enc);
        wgpuTextureRelease(pending);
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
            auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
            auto next=capture(enc,*banks[i%3],64+i,55);
            encode_ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            submit(enc);
            pair[i%2]=std::move(next);
        }
        wgpuDevicePoll(g_device,true,nullptr);
        const auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        need(seed_allocations==(pool ? 9u : 36u) && seed_copies==36,"three backing sets, unchanged exact copy stream");
        std::cout<<"2560 prefix "<<(pool ? "reuse" : "allocate")<<": textures="<<seed_allocations
                 <<" copies="<<seed_copies<<" encode_ms="<<encode_ms<<" through_fence_ms="<<elapsed<<'\n';
        live::LV.motion_seeds={};
    }
    hw::scene_motion_capture(false);
}

#include "portrait_dialogue_wgpu.inc"

} // namespace
} // namespace ps2::gs::gpu::hw

int main(int argc,char **argv) try {
    using namespace ps2::gs::gpu;
    ps2::gs::build_tables();
    need(init(Mode::primary) && g_pc_scene,"headless renderer initialization");
    if (argc == 2 && std::string_view(argv[1]) == "qhd-portrait-dialogue") {
        hw::qhd_portrait_dialogue_pixels();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "retained-pointer-geometry") {
        hw::retained_pointer_geometry_pixels();
        return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="world-floor-clip") {
        hw::world_z16_replay_fixture(false,false,false,false,false,true);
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
    hw::seed_pool_fixture();
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
