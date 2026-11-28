// Real WebGPU prefix copies and the renderer's retained endpoint leases.
#define AT1_NATIVE_AFAIL_HELPERS
#define __wrap_wgpuDeviceCreateTexture source_field_create_texture
#include "../../native_afail_wgpu.cpp"
#undef __wrap_wgpuDeviceCreateTexture
#include "gs/gpu/hwdraw.cpp"

namespace {
bool measure_seed{};
unsigned seed_allocations{},seed_copies{};
}

extern "C" void __real_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,
    const WGPUTexelCopyTextureInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder e,const WGPUTexelCopyTextureInfo *a,
    const WGPUTexelCopyTextureInfo *b,const WGPUExtent3D *n) {
    seed_copies+=measure_seed && wgpuTextureGetUsage(b->texture)==(WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst);
    __real_wgpuCommandEncoderCopyTextureToTexture(e,a,b,n);
}
extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice d,const WGPUTextureDescriptor *desc) {
    seed_allocations+=measure_seed && desc->usage==(WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst);
    return source_field_create_texture(d,desc);
}

namespace ps2::gs::gpu::hw {
namespace {
using live::NativeMotionReplay;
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
    need(resolve && std::ranges::all_of(capture,[](auto p) { return bool(p); }) &&
         std::ranges::all_of(commit,[](auto p) { return bool(p); }),"ordinary direct field PSOs ready at startup");
    need(field_pipelines_ok() && field_direct_ok() && capture==g_gpu.field_pipelines &&
         commit==g_gpu.field_write && resolve==g_gpu.field_resolve,"first field uses the prepared PSOs");
}

void seed_pool_fixture() {
    hw::scene_motion_capture(true);
    const auto submit=[](WGPUCommandEncoder encoder) {
        const auto command=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&command);
        wgpuCommandBufferRelease(command);
        wgpuCommandEncoderRelease(encoder);
        hw::scene_submitted();
    };
    const auto capture=[&](WGPUCommandEncoder encoder,live::Gen &g,unsigned token,std::uint64_t layout) {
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
        const auto lease=std::make_shared<int>();
        g.sealed_color=lease;
        measure_seed=true;
        live::motion_prefix_before_draw(encoder,op,true);
        measure_seed=false;
        need(g.motion && g.motion->native && g.motion->native->seed,"retained production prefix");
        auto &t=*g.motion->native;
        t.moving.emplace(NativeMotionReplay::PartKey{1,0},0);
        NativeMotionReplay::Draw retained{};
        retained.setup[0]=2048; retained.setup[3]=1; retained.setup[6]=0x30; retained.setup[7]=1u<<8;
        retained.run.look=classify(retained.setup.data(),true);
        retained.run.vertices=3; retained.run.shapes=1;
        retained.run.scissor[2]=g.w; retained.run.scissor[3]=g.h;
        retained.vertices={{2,2,0,255,128,64,128,0,0,1,255,0},
                           {6,2,0,255,128,64,128,0,0,1,255,0},
                           {2,6,0,255,128,64,128,0,0,1,255,0}};
        retained.mark={0,0,1,1};
        t.actions.emplace_back(std::move(retained));
        live::seal_motion(encoder,op,true);
        auto frame=hw::take_scene_motion(token,layout);
        need(frame && frame->replay && frame->target,"real sealed native endpoint");
        return std::move(*frame);
    };
    const auto seed=[](const auto &frame) -> const NativeMotionReplay::Seed & {
        return *static_cast<const NativeMotionReplay &>(*frame.replay).seed;
    };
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
        const auto overflow=capture(enc,*a,21,53);
        need(seed(overflow).color!=pending && seed(overflow).color!=seed(right).color &&
             seed(overflow).color!=seed(*third).color,"pending and leased seeds never reused");
        submit(enc);
        std::array<unsigned,64*8*3> pixels{};
        need(read_replay_buffer(read,sizeof pixels,pixels.data()),"read exact old prefix");
        need(pixels[0]==0xff000011 && pixels[64*8]==17 && pixels[64*8*2]==std::bit_cast<unsigned>(1.f/16),
             "old RGBA, integer Z and float Z remain exact across reuse");
        wgpuBufferRelease(read);
        third.reset();
        enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        const auto other_layout=capture(enc,*c,22,54);
        need(seed(other_layout).color!=pending && seed(other_layout).color!=seed(right).color,
             "other chart does not borrow free or live old-chart storage");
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

} // namespace
} // namespace ps2::gs::gpu::hw

int main() try {
    using namespace ps2::gs::gpu;
    ps2::gs::build_tables();
    need(init(Mode::primary) && g_pc_scene,"headless renderer initialization");
    hw::sloped_startup_fixture();
    hw::seed_pool_fixture();
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
