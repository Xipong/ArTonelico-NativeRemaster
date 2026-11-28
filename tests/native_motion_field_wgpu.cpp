// Real WGPU midpoint of an asset-free 2560-wide ordered native field tape.
#define AT1_NATIVE_AFAIL_HELPERS
#define __wrap_wgpuDeviceCreateTexture source_field_create_texture
#include "native_afail_wgpu.cpp"
#undef __wrap_wgpuDeviceCreateTexture
#include "gs/gpu/hwdraw.cpp"

namespace {
bool measure_replay{};
unsigned replay_bindings{}, field_metadata_bindings{}, color_copies{}, depth_copies{}, direct_passes{};
WGPUTexture replay_z{};
}

extern "C" void __real_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,
    const WGPUTexelCopyTextureInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder e,const WGPUTexelCopyTextureInfo *a,
    const WGPUTexelCopyTextureInfo *b,const WGPUExtent3D *n) {
    color_copies+=a->texture==planes[0]; depth_copies+=a->texture==planes[1];
    __real_wgpuCommandEncoderCopyTextureToTexture(e,a,b,n);
}
extern "C" WGPUComputePassEncoder __real_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder,const WGPUComputePassDescriptor *);
extern "C" WGPUComputePassEncoder __wrap_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder e,const WGPUComputePassDescriptor *d) {
    if (measure_replay && d && d->label.data && d->label.length==WGPU_STRLEN &&
        std::string_view(d->label.data)=="native field direct resolve") ++direct_passes;
    return __real_wgpuCommandEncoderBeginComputePass(e,d);
}

extern "C" WGPUBindGroup __real_wgpuDeviceCreateBindGroup(WGPUDevice,const WGPUBindGroupDescriptor *);
extern "C" WGPUBindGroup __wrap_wgpuDeviceCreateBindGroup(WGPUDevice d,const WGPUBindGroupDescriptor *desc) {
    replay_bindings+=measure_replay;
    if (measure_replay && desc->label.data) {
        const auto name=desc->label.length==WGPU_STRLEN?std::string_view(desc->label.data):
            std::string_view(desc->label.data,desc->label.length);
        field_metadata_bindings+=name=="native field metadata";
    }
    return __real_wgpuDeviceCreateBindGroup(d,desc);
}

namespace ps2::gs::gpu::hw {
namespace {
using live::NativeMotionReplay;
using ::at1::wgpu_scene::HeldSceneTarget;
constexpr unsigned pw=2560, ph=1792;
constexpr float authored_z=std::bit_cast<float>(std::bit_cast<unsigned>(64/16777216.f)+1);

WGPUTexture replay_plane(WGPUTextureFormat format,WGPUTextureUsage usage) {
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension=WGPUTextureDimension_2D; td.size={pw,ph,1}; td.format=format;
    td.usage=usage|WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc;
    return wgpuDeviceCreateTexture(g_device,&td);
}

void replay_fixture(const char *path,bool serial) {
    build_tables();
    need(init(Mode::primary) && g_pc_scene,"replay renderer init");
    constexpr unsigned logical_w=640,logical_h=448;
    const auto texture=std::make_shared<DecodedTexture>();
    std::array<unsigned,64> texels{};
    for (unsigned i=0;i<texels.size();++i) texels[i]=((31u+i*23u)%256u<<24)|(0x152521u+i*0x010305u);
    const std::array<unsigned,4> levels{0,8,8,0};
    texture->pixels=gpu::make_buffer(sizeof texels,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
    texture->levels=gpu::make_buffer(sizeof levels,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue,texture->pixels,0,texels.data(),sizeof texels);
    wgpuQueueWriteBuffer(g_queue,texture->levels,0,levels.data(),sizeof levels);
    NativeMotionReplay l,r;
    constexpr float projection=0.75f;
    for (auto *t:{&l,&r}) {
        t->device=g_device; t->continuity=1; t->picture=t==&l ? 8504 : 8505;
        t->width=pw; t->height=ph; t->logical_w=logical_w; t->logical_h=logical_h;
        t->projection=projection; t->scale=4; t->trace=true;
    }
    for (unsigned series=0;series<32;++series) {
        const unsigned oy=35+24*(series/8);
        const unsigned ox=55+64*(series%8);
        for (unsigned j=0;j<18;++j) {
            const bool field=j<12;
            const bool qmap=j%3==0 || !field;
            const bool mirror=j%2;
            // Mixed native field triangles and certified moving point cells;
            // the last six unproved materials require destination reads and
            // are pairwise disjoint. All coordinates derive from each pose.
            for (auto *t:{&l,&r}) {
                NativeMotionReplay::Draw draw{};
                const unsigned x=ox+(field ? j%2 : 6*(j-12))+(t==&r ? 3u : 0u);
                const unsigned y=oy+(field ? 0 : 11)+(t==&r ? 1u : 0u);
                auto &s=draw.setup;
                s[0]=qmap ? 0xaa5e : 0xea5e; s[3]=1; s[6]=0x3a; s[7]=0x05044215;
                s[8]=64; s[9]=128; s[14]=qmap ? 0x13 : 0x1b; s[15]=0x0303;
                s[23]=0xffff; s[48]=j%5==0 ? 58 : 64+j%4; s[49]=1;
                if (!field) s[4]=0xf; // unsupported partial CT24 mask
                draw.run.look=classify(s.data(),true); draw.run.look.sloped_depth=true;
                draw.run.shapes=1; draw.run.snapshot_afail=1;
                draw.run.scissor[2]=pw; draw.run.scissor[3]=ph;
                draw.destination=true; draw.texture=texture;
                if (qmap) {
                    const auto span=field ? 6 : 3;
                    draw.cell_quad=live::MotionCellQuad{{float(x),float(y)},{float(span),float(span)}};
                    s[41]=68u|(mirror ? native_sprite_sampling::kSceneIndexedMirrorU : 0u);
                    s[42]=s[43]=7u<<16;
                    s[44]=std::bit_cast<unsigned>(mirror ? int(x)+span-1 : -int(x));
                    s[45]=std::bit_cast<unsigned>(-int(y));
                    s[46]=pw; s[47]=s[50]=1;
                    for (unsigned k=0;k<6;++k) {
                        const auto xy=live::motion_cell_corner(*draw.cell_quad,k,{float(x),float(y)},logical_w,projection);
                        draw.vertices.push_back({xy[0],xy[1],0.f,128,107,79,128,0,0,1,255,0});
                    }
                    need(live::motion_cell_quad_matches(draw,*draw.cell_quad,*t),"retained cell certificate");
                } else {
                    const auto x0=live::scene_project_x(float(x),logical_w,projection);
                    const auto x1=live::scene_project_x(float(x+9),logical_w,projection);
                    constexpr float alpha[]{31,63,64,98,128,170,0,255};
                    const float a=alpha[j%8];
                    draw.vertices={{x0,float(y),0,128,78,120,a,8,24,1,255,0},
                                   {x1,float(y),16,128,78,120,a,104,24,1,255,0},
                                   {x0,float(y+8),0,128,78,120,a,8,104,1,255,0}};
                }
                draw.run.vertices=draw.vertices.size();
                draw.mark.part=1u+series*18+j; draw.mark.lifetime=1;
                t->moving.emplace(NativeMotionReplay::PartKey{draw.mark.part,0},t->actions.size());
                t->actions.emplace_back(std::move(draw));
            }
        }
        // A feedback-copy boundary must neither join nor share a pass.
        if (series==15) for (auto *t:{&l,&r}) t->actions.emplace_back(NativeMotionReplay::Copy::source);
    }
    need(l.moves_to(r),"actual fractional translation admitted");
    // The real frame already exercised these source pipelines. Keep shader
    // creation out of the host record interval in both arms of this fixture.
    need(field_pipelines_ok() && field_direct_ok(),"native field pipelines");
    for (const auto &action:l.actions) if (const auto *draw=std::get_if<NativeMotionReplay::Draw>(&action)) {
        need(pipeline_for(draw->run.look,false,false) && pipeline_for(draw->run.look,true,false),"native source writer pipelines");
    }
    const auto rgba=replay_plane(WGPUTextureFormat_RGBA8Unorm,WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst);
    const auto depth=replay_plane(WGPUTextureFormat_Depth32Float,WGPUTextureUsage_CopyDst);
    const auto target=HeldSceneTarget::retain({1,pw,ph},2,rgba,depth,0xffffff,projection);
    need(bool(target),"actual 2560 midpoint target");
    l.seed=std::make_unique<NativeMotionReplay::Seed>();
    l.seed->color=replay_plane(WGPUTextureFormat_RGBA8Unorm,0);
    l.seed->exact=replay_plane(WGPUTextureFormat_R32Uint,0);
    l.seed->depth=replay_plane(WGPUTextureFormat_Depth32Float,0);
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    auto rd=WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    WGPURenderPassColorAttachment c[]{WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT,WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    c[0].view=wgpuTextureCreateView(l.seed->color,nullptr); c[0].clearValue={0.125,0.25,0.375,0.625};
    c[1].view=wgpuTextureCreateView(l.seed->exact,nullptr); c[1].clearValue={64,0,0,0};
    for (auto &a:c) { a.loadOp=WGPULoadOp_Clear; a.storeOp=WGPUStoreOp_Store; }
    auto z=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view=wgpuTextureCreateView(l.seed->depth,nullptr); z.depthLoadOp=WGPULoadOp_Clear;
    z.depthStoreOp=WGPUStoreOp_Store; z.depthClearValue=authored_z;
    rd.colorAttachments=c;rd.colorAttachmentCount=2;rd.depthStencilAttachment=&z;
    const auto seed_pass=wgpuCommandEncoderBeginRenderPass(enc,&rd);
    wgpuRenderPassEncoderEnd(seed_pass);wgpuRenderPassEncoderRelease(seed_pass);
    for (const auto v:{c[0].view,c[1].view,z.view}) wgpuTextureViewRelease(v);

    // Force the 32 admitted batches to straddle two pages before submit.
    // Exact readback catches aliasing/offset mistakes around that rollover.
    for (unsigned i=0;!serial && i<120;++i) {
        FieldMetadata pad{};
        pad.back()=i;
        field_params.upload(g_device,g_queue,pad);
    }
    render_passes=draw_calls=direct_passes=replay_bindings=field_metadata_bindings=color_copies=depth_copies=0;
    planes[0]=rgba;
    measure_replay=true;
    const auto before=std::chrono::steady_clock::now();
    need(l.record_to(r,{1,2},enc,*target),"production midpoint record");
    const auto encoded=std::chrono::steady_clock::now();
    measure_replay=false;
    need(replay_z,"exact replay attachment retained by observer");
    std::cout<<"2560 midpoint: RGBA copies="<<color_copies<<" exact Z copies="<<depth_copies
        <<" render passes="<<render_passes<<" draws="<<draw_calls<<" direct="<<direct_passes
        <<" bindings="<<replay_bindings<<" metadata bindings="<<field_metadata_bindings<<" record_ms="
        <<std::chrono::duration<double,std::milli>(encoded-before).count()<<'\n';
    need(serial ? direct_passes==0 && draw_calls==1152 && render_passes==576 && replay_bindings==2 &&
                  color_copies==577 && depth_copies==576 :
                  direct_passes==32 && draw_calls<900 && render_passes<=100 && replay_bindings<=37 &&
                  color_copies<=225 && depth_copies+1==color_copies,
        "expected measured direct, disjoint and binding savings");
    need(serial ? field_metadata_bindings==0 :
        field_metadata_bindings==(g_gpu.field_dynamic_meta ? 2u : direct_passes),
        "field metadata groups must be one per arena page, or one per batch on static fallback");
    constexpr std::size_t bytes=std::size_t(pw)*ph*4;
    const auto read=gpu::make_buffer(bytes*3,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    const WGPUExtent3D size{pw,ph,1};
    unsigned idx=0;
    for (auto image:{rgba,replay_z,depth}) {
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=image;
        if (idx==2) from.aspect=WGPUTextureAspect_DepthOnly;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        to.buffer=read; to.layout={bytes*idx++,pw*4,ph};
        wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&size);
    }
    const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    std::vector<unsigned> frame(bytes*3/4);
    need(read_replay_buffer(read,bytes*3,frame.data()),"all native replay planes");
    need(frame[0]==0x9f604020u && frame[pw*ph]==64 && frame[2*pw*ph]==std::bit_cast<unsigned>(authored_z),
        "off-grid seed survives pixel outside sampled tape");
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char *>(frame.data()),bytes*3);out.close();
    need(bool(out),"write raw midpoint planes");

    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);wgpuBufferRelease(read);
    for (const auto t:{rgba,depth,replay_z}) wgpuTextureRelease(t);
}
}
}

extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice device,const WGPUTextureDescriptor *desc) {
    const auto tex=source_field_create_texture(device,desc);
    if (measure_replay && desc->format==WGPUTextureFormat_R32Uint &&
        (desc->usage&WGPUTextureUsage_RenderAttachment)) {
        if (replay_z) std::terminate();
        wgpuTextureAddRef(tex);
        replay_z=planes[1]=tex;
    }
    return tex;
}

int main(int argc,char **argv) try {
    if (argc!=3) throw std::runtime_error("usage: native-motion-field PLANES serial|direct");
    ps2::gs::gpu::hw::replay_fixture(argv[1],std::string_view(argv[2])=="serial");
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
