// Real WGPU midpoint of an asset-free 2560-wide ordered native field tape.
#define AT1_NATIVE_AFAIL_HELPERS
#define __wrap_wgpuDeviceCreateTexture source_field_create_texture
#include "native_afail_wgpu.cpp"
#undef __wrap_wgpuDeviceCreateTexture
#include "gs/gpu/hwdraw.cpp"

namespace {
bool measure_replay{};
bool stress_replay{};
unsigned scratch_textures{};
unsigned replay_bindings{}, color_copies{}, depth_copies{}, direct_passes{}, gather_clears{}, staged_copies{}, implicit_uploads{};
unsigned vertex_buffers{},limit_queries{};
std::uint64_t upload_bytes{},color_copy_pixels{},depth_copy_pixels{};
unsigned state_scissors{},state_pipelines{},state_bindings{},state_vertices{},state_blends{};
WGPUTexture replay_z{};
}

extern "C" void __real_wgpuRenderPassEncoderSetScissorRect(WGPURenderPassEncoder,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_wgpuRenderPassEncoderSetScissorRect(WGPURenderPassEncoder p,std::uint32_t x,std::uint32_t y,std::uint32_t w,std::uint32_t h) {
    state_scissors+=measure_replay;
    __real_wgpuRenderPassEncoderSetScissorRect(p,x,y,w,h);
}
extern "C" void __real_wgpuRenderPassEncoderSetPipeline(WGPURenderPassEncoder,WGPURenderPipeline);
extern "C" void __wrap_wgpuRenderPassEncoderSetPipeline(WGPURenderPassEncoder p,WGPURenderPipeline pipeline) {
    state_pipelines+=measure_replay;
    __real_wgpuRenderPassEncoderSetPipeline(p,pipeline);
}
extern "C" void __real_wgpuRenderPassEncoderSetBindGroup(WGPURenderPassEncoder,std::uint32_t,WGPUBindGroup,std::size_t,const std::uint32_t *);
extern "C" void __wrap_wgpuRenderPassEncoderSetBindGroup(WGPURenderPassEncoder p,std::uint32_t slot,WGPUBindGroup group,std::size_t n,const std::uint32_t *offsets) {
    state_bindings+=measure_replay;
    __real_wgpuRenderPassEncoderSetBindGroup(p,slot,group,n,offsets);
}
extern "C" void __real_wgpuRenderPassEncoderSetVertexBuffer(WGPURenderPassEncoder,std::uint32_t,WGPUBuffer,std::uint64_t,std::uint64_t);
extern "C" void __wrap_wgpuRenderPassEncoderSetVertexBuffer(WGPURenderPassEncoder p,std::uint32_t slot,WGPUBuffer buffer,std::uint64_t offset,std::uint64_t size) {
    state_vertices+=measure_replay;
    __real_wgpuRenderPassEncoderSetVertexBuffer(p,slot,buffer,offset,size);
}
extern "C" void __real_wgpuRenderPassEncoderSetBlendConstant(WGPURenderPassEncoder,const WGPUColor *);
extern "C" void __wrap_wgpuRenderPassEncoderSetBlendConstant(WGPURenderPassEncoder p,const WGPUColor *color) {
    state_blends+=measure_replay;
    __real_wgpuRenderPassEncoderSetBlendConstant(p,color);
}

extern "C" WGPUStatus __real_wgpuDeviceGetLimits(WGPUDevice,WGPULimits *);
extern "C" WGPUStatus __wrap_wgpuDeviceGetLimits(WGPUDevice d,WGPULimits *limits) {
    limit_queries+=measure_replay;
    return __real_wgpuDeviceGetLimits(d,limits);
}

extern "C" void __real_wgpuCommandEncoderClearBuffer(WGPUCommandEncoder,WGPUBuffer,std::uint64_t,std::uint64_t);
extern "C" void __wrap_wgpuCommandEncoderClearBuffer(WGPUCommandEncoder e,WGPUBuffer b,std::uint64_t o,std::uint64_t n) {
    gather_clears+=measure_replay;
    __real_wgpuCommandEncoderClearBuffer(e,b,o,n);
}

extern "C" WGPUBuffer __real_wgpuDeviceCreateBuffer(WGPUDevice,const WGPUBufferDescriptor *);
extern "C" WGPUBuffer __wrap_wgpuDeviceCreateBuffer(WGPUDevice d,const WGPUBufferDescriptor *desc) {
    vertex_buffers+=measure_replay && (desc->usage&WGPUBufferUsage_Vertex)!=0;
    implicit_uploads+=measure_replay && desc->mappedAtCreation && !(desc->usage&WGPUBufferUsage_MapWrite);
    return __real_wgpuDeviceCreateBuffer(d,desc);
}

extern "C" void __real_wgpuCommandEncoderCopyBufferToBuffer(WGPUCommandEncoder,WGPUBuffer,std::uint64_t,
    WGPUBuffer,std::uint64_t,std::uint64_t);
extern "C" void __wrap_wgpuCommandEncoderCopyBufferToBuffer(WGPUCommandEncoder e,WGPUBuffer a,std::uint64_t o,
        WGPUBuffer b,std::uint64_t p,std::uint64_t n) {
    staged_copies+=measure_replay;
    if (measure_replay) upload_bytes+=n;
    __real_wgpuCommandEncoderCopyBufferToBuffer(e,a,o,b,p,n);
}

extern "C" void __real_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,
    const WGPUTexelCopyTextureInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder e,const WGPUTexelCopyTextureInfo *a,
    const WGPUTexelCopyTextureInfo *b,const WGPUExtent3D *n) {
    const auto pixels=std::uint64_t(n->width)*n->height;
    if (a->texture==planes[0]) { ++color_copies; color_copy_pixels+=pixels; }
    if (a->texture==planes[1]) { ++depth_copies; depth_copy_pixels+=pixels; }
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

void replay_fixture(const char *path,bool serial,bool actor,unsigned quarter,float projection,bool authored_case,bool tiled_case,bool mixed_case,bool actor_wave,bool reuse_case,bool varied_aref) {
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
                const bool owned_actor=series==31 && (j==17 || (actor_wave && j==0));
                const bool translate=t==&r && (!actor || owned_actor) && (!mixed_case || j%2==0);
                const unsigned x=ox+(field ? j%2 : reuse_case ? 0u : (tiled_case ? 4u : 6u)*(j-12))+(translate ? 3u : 0u);
                // The first fallback draw sometimes overlaps its preceding
                // field. Grouping snapshots across this boundary is illegal.
                const unsigned y=oy+(field ? 0 : series==1 && j==12 ? 2 : 11)+(translate ? 1u : 0u);
                auto &s=draw.setup;
                s[0]=qmap ? 0xaa5e : 0xea5e; s[3]=1; s[6]=0x3a; s[7]=0x05044215;
                constexpr unsigned refs[]{0,15,31,63,64,96,128,255};
                s[8]=varied_aref ? refs[j%8] : 64u; s[9]=128; s[14]=qmap ? 0x13 : 0x1b; s[15]=0x0303;
                s[23]=0xffff; s[48]=j%5==0 ? 58 : 64+j%4; s[49]=1;
                if (!field) s[4]=0xf; // unsupported partial CT24 mask
                if (reuse_case && !field) {
                    if (j==15) s[48]=80; // a real exact-Z write must revoke the cached snapshot
                    else s[0]|=32u;       // RGB still blends, but ZMSK preserves exact depth
                }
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
                    s[46]=pw; s[50]=scene_x_projection(projection); s[47]=unsigned(s[50]!=0);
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
                if (reuse_case && series==17 && j==12) {
                    // Read from series 16, drawn between the two freezes.
                    // Only the later freeze can supply its pixels.
                    draw.self_source=true;
                    draw.cell_quad.reset();
                    s[15]=0x0909u;
                    s[41]=4096u; s[44]=logical_w; s[45]=logical_h;
                    s[46]=scene_x_projection(projection); s[47]=1;
                    for (auto &v:draw.vertices) { v.s=58.f*16; v.t=86.f*16; }
                }
                draw.run.vertices=draw.vertices.size();
                draw.mark.part=owned_actor ? (j==17 ? 0x4143545200000001ull : 0x4143545200000002ull) : 1u+series*18+j;
                draw.mark.lifetime=1;
                t->moving.emplace(NativeMotionReplay::PartKey{draw.mark.part,0},t->actions.size());
                t->actions.emplace_back(std::move(draw));
            }
        }
        // A feedback-copy boundary must neither join nor share a pass.
        if (series==15 || (reuse_case && series==16))
            for (auto *t:{&l,&r}) t->actions.emplace_back(NativeMotionReplay::Copy::source);
    }
    need(l.moves_to(r),"actual fractional translation admitted");
    // The real frame already exercised these source pipelines. Keep shader
    // creation out of the host record interval in both arms of this fixture.
    need(field_pipelines_ok() && field_direct_ok(),"native field pipelines");
    for (const auto &action:l.actions) if (const auto *draw=std::get_if<NativeMotionReplay::Draw>(&action)) {
        need(pipeline_for(draw->run.look,false,false) && pipeline_for(draw->run.look,true,false),"native source writer pipelines");
    }
    const auto rgba=replay_plane(WGPUTextureFormat_RGBA8Unorm,WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst);
    const auto depth=replay_plane(WGPUTextureFormat_Depth32Float,WGPUTextureUsage_CopyDst|WGPUTextureUsage_TextureBinding);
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

    if (actor) {
        // Independently produce the already-rendered left prefix through the
        // same native raster path, before the ACTR draw is allowed to touch it.
        auto prefix=l;
        const auto cut=l.actions.size()-(actor_wave ? 18u : 1u);
        prefix.actions.resize(cut);
        prefix.moving.clear();
        need(prefix.prepare_source(enc) && prefix.prepare_pair(prefix,enc),"seal exact pre-actor geometry");
        need(prefix.record_to(prefix,{1,2},enc,*target),"render exact pre-actor prefix");
        replay_z=live::LV.replay_scratch.planes->depth_owner->integer;
        wgpuTextureAddRef(replay_z);
        scene_motion_capture(true);
        live::Gen g;
        g.color=rgba; wgpuTextureAddRef(rgba);
        g.depth=depth; g.depth_owner=live::LV.replay_scratch.planes->depth_owner;
        g.motion=live::Gen::MotionHistory{};
        auto &history=*g.motion;
        history.layout=live::LV.motion_layout=1;
        history.epoch=live::LV.motion_epoch;
        for (const auto &[key,index]:l.moving) if (index<prefix.actions.size()) prefix.moving.emplace(key,index);
        const auto preceding=std::make_shared<const NativeMotionReplay>(prefix);
        live::LV.motion_picture=preceding->picture;
        live::LV.previous_native_motion=preceding;
        history.native=std::make_unique<NativeMotionReplay>(std::move(prefix));
        auto &tail=std::get<NativeMotionReplay::Draw>(l.actions[cut]);
        live::LV.runs={tail.run};
        live::LV.motion_runs.emplace(tail.run.first_vertex,live::MotionRunMark{tail.mark,tail.cell_quad});
        live::LOp actor_op{};
        actor_op.g=&g; actor_op.motion_marked=true; actor_op.run_count=1; actor_op.motion_epoch=history.epoch;
        live::motion_actor_checkpoint(enc,actor_op,true);
        l.actor_seed=std::move(history.native->actor_seed);
        l.actor_frontier=history.native->actor_frontier;
        need(l.actor_seed && l.actor_frontier==cut,"live checkpoint at original ACTR boundary");
        const auto checkpoint=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&checkpoint);
        wgpuCommandBufferRelease(checkpoint); wgpuCommandEncoderRelease(enc);
        enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        need(l.replay_frontier(r)==l.actor_frontier,"stationary prefix can be skipped");
        auto camera=r;
        for (auto &v:std::get<NativeMotionReplay::Draw>(camera.actions[1]).vertices) v.x+=0.25f;
        need(!l.replay_frontier(camera),"changed camera before checkpoint cannot be skipped");
        tail.self_source=true;
        need(!l.replay_frontier(r),"tail requiring earlier copy cannot be skipped");
        tail.self_source=false;
        scene_motion_capture(false);
    }

    if (authored_case) {
        need(authored_scene_init(g_device,g_queue),"authored replay owner ready");
        namespace author=::at1::effect_author;
        auto authored=std::make_shared<author::Group>();
        authored->surfaces={{{0,0,logical_w,logical_h}}};
        const auto pixels=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{255,0,0,255}}});
        authored->images.push_back({7,author::Image::Rgba{pixels},1,false});
        constexpr auto x0=10*16,y0=10*16,x1=30*16,y1=20*16;
        const std::array<author::SpriteVertex,4> corners{{{x0,y0,1024,0,0},{x1,y0,1024,16,0},
            {x0,y1,1024,0,16},{x1,y1,1024,16,16}}};
        author::Material material;
        material.depth_write=true;
        authored->passes.emplace_back(author::ImageQuad{0,7,corners,material,{}});
        l.actions.emplace_back(NativeMotionReplay::Authored{authored,true});
        r.actions.emplace_back(NativeMotionReplay::Authored{authored,true});
    }
    if (mixed_case) {
        auto stationary=l;
        stationary.identity=std::make_shared<const unsigned>(0);
        measure_replay=true;
        const auto before=staged_copies;
        need(!l.prepare_pair(stationary,enc) && !l.moves_to(stationary),"stationary seals have no optional pair");
        need(!l.geometry && !l.prepared_pair && staged_copies==before,"stationary seals stage no geometry");
        measure_replay=false;
    }
    need(l.prepare_pair(r,enc) && !r.geometry,"stage immutable left geometry only on a moving pair");
    const auto endpoint_bytes=wgpuBufferGetSize(l.prepared_pair->endpoints.get());
    std::size_t suffix_draws=0,suffix_vertices=0;
    for (const auto &action:std::span(l.actions).subspan(l.prepared_pair->frontier))
        if (const auto *draw=std::get_if<NativeMotionReplay::Draw>(&action)) {
            ++suffix_draws;
            suffix_vertices+=draw->vertices.size();
        }
    std::cout<<"retained endpoint bytes: "<<endpoint_bytes<<" for "<<suffix_draws<<" draws / "<<suffix_vertices<<" vertices"<<std::endl;
    need(endpoint_bytes==(1+8*suffix_draws+2*suffix_vertices)*sizeof(std::uint32_t) &&
         endpoint_bytes<suffix_vertices*10*sizeof(float),"one cell descriptor per draw, not per vertex");
    if (mixed_case) {
        const auto &bounds=l.prepared_pair->bounds;
        using Box=NativeMotionReplay::PreparedPair::Box;
        const auto fixed=std::ranges::count_if(bounds,[](const auto &b) { return std::holds_alternative<Box>(b); });
        need(fixed==288 && bounds.size()==576,"immutable guarded bounds for every held draw");
        std::cout<<"mixed replay: "<<fixed<<" fixed and "<<bounds.size()-fixed<<" moving copy bounds"<<std::endl;
    }
    const auto required=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&required);
    wgpuCommandBufferRelease(required); wgpuCommandEncoderRelease(enc);
    need(wgpuDevicePoll(g_device,true,nullptr)!=WGPUStatus_Error,"required source pair completed");
    enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    render_passes=draw_calls=direct_passes=replay_bindings=color_copies=depth_copies=0;
    color_copy_pixels=depth_copy_pixels=0;
    limit_queries=0;
    planes[0]=rgba; planes[1]=replay_z;
    measure_replay=true;
    const auto before=std::chrono::steady_clock::now();
    const ::at1::scene_motion::Sample sample{quarter,4};
    need(l.record_sample(r,sample,enc,*target),"GPU geometry sample from immutable source pair");
    if (!quarter || quarter==4) need(!l.record_to(r,sample,enc,*target),"endpoint is never a motion presentation");
    const auto encoded=std::chrono::steady_clock::now();
    measure_replay=false;
    const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
    const auto finished=std::chrono::steady_clock::now();
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(enc);
    need(replay_z,"exact replay attachment retained by observer");
    std::cout<<"2560 sample="<<quarter<<"/4 projection="<<projection<<": RGBA copies="<<color_copies<<" exact Z copies="<<depth_copies
        <<" render passes="<<render_passes<<" draws="<<draw_calls<<" direct="<<direct_passes
        <<" gathers="<<gather_clears<<" bindings="<<replay_bindings<<" owned_uploads="<<staged_copies
        <<" implicit_uploads="<<implicit_uploads<<" upload_bytes="<<upload_bytes<<" vertex_buffers="<<vertex_buffers
        <<" scissor_sets="<<state_scissors
        <<" pipeline_sets="<<state_pipelines<<" binding_sets="<<state_bindings
        <<" vertex_sets="<<state_vertices<<" blend_sets="<<state_blends<<" record_ms="
        <<std::chrono::duration<double,std::milli>(encoded-before).count()<<" finish_ms="
        <<std::chrono::duration<double,std::milli>(finished-encoded).count()<<'\n';
    if (reuse_case) {
        const auto full=std::uint64_t(pw)*ph;
        std::cout<<"reused snapshots: RGBA="<<color_copies<<" Z="<<depth_copies
                 <<" RGBA pixels="<<color_copy_pixels<<" exact Z pixels="<<depth_copy_pixels<<std::endl;
        need(color_copy_pixels/full==(serial ? 2u : 1u),"only the observed full feedback copy is needed");
        if (!serial) need(depth_copies<=127,"unchanged exact-Z ranges must reuse the copy");
    } else if (actor_wave && !serial) {
        need(gather_clears==1 && render_passes>1 && render_passes<18 && draw_calls<36,
            "checkpoint suffix must exercise ordered field gather and ordinary replay");
    } else if (mixed_case) {
        std::cout<<"mixed replay: "<<limit_queries<<" optional device limit queries"<<std::endl;
        need(limit_queries==0,"optional render must reuse immutable field alignment");
    } else if (tiled_case && !serial) {
        std::cout<<"tiled replay copied pixels: RGBA="<<color_copy_pixels<<" exact Z="<<depth_copy_pixels<<std::endl;
        need(color_copies<=66 && depth_copies==color_copies,"tiled replay snapshots are coalesced");
    } else if (authored_case) {
        const auto *snapshot=std::getenv("AT1_AUTHORED_DEPTH_SNAPSHOT_QA");
        const bool snapshot_qa=snapshot && std::string_view(snapshot)=="1";
        need(color_copies==224 && depth_copies==224+unsigned(snapshot_qa),"authored replay exact-Z copy control");
    }
    else need(serial ? direct_passes==0 && gather_clears==0 && draw_calls==1152 && render_passes==576 && replay_bindings==576 &&
                  color_copies==577 && depth_copies==576 :
                  actor ? direct_passes==0 && gather_clears==0 && draw_calls==2 && render_passes==1 && replay_bindings==1 &&
                  color_copies==1 && depth_copies==1 :
                  direct_passes==0 && gather_clears==1 && draw_calls<900 && render_passes<=7 && replay_bindings<=37 &&
                  color_copies<=224 && depth_copies==color_copies,
        "expected one field gather, ordered resolution and disjoint-copy savings");
    // The 32 field batches share their gather clip. Resolving each batch and
    // resuming its following draws needs at most two more clip changes.
    if (!serial && !actor && !mixed_case && !reuse_case) need(state_scissors<=1+2*32,
        "native pass commands reuse the effective scissor across field members");
    need(vertex_buffers==unsigned(serial)+unsigned(authored_case),"visual samples never allocate a vertex stream");
    need(!implicit_uploads && (mixed_case || reuse_case || staged_copies==unsigned(serial ? 3 : actor && !actor_wave ? 1 : 2)),
        "only view and moving field metadata upload in optional encoders");
    enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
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
    const auto readback=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&readback);
    std::vector<unsigned> frame(bytes*3/4);
    need(read_replay_buffer(read,bytes*3,frame.data()),"all native replay planes");
    need(frame[0]==0x9f604020u && frame[pw*ph]==64 && frame[2*pw*ph]==std::bit_cast<unsigned>(authored_z),
        "off-grid seed survives pixel outside sampled tape");
    if (authored_case) {
        constexpr unsigned y=15*4;
        unsigned authored_pixels=0;
        for (unsigned x=0;x<pw;++x) {
            const auto at=y*pw+x;
            if(frame[at]==0xff0000ffu && frame[pw*ph+at]==1024u) ++authored_pixels;
        }
        need(authored_pixels!=0,"author really wrote color and exact depth");
    }
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char *>(frame.data()),bytes*3);out.close();
    need(bool(out),"write raw midpoint planes");

    wgpuCommandBufferRelease(readback);wgpuCommandEncoderRelease(enc);wgpuBufferRelease(read);
    for (const auto t:{rgba,depth,replay_z}) wgpuTextureRelease(t);
}

void abandoned_replays() {
    constexpr unsigned w=64,h=8;
    auto output=live::make_gen(w,h,w,h);
    need(bool(output),"small test target");
    // No seed copy in the cancellation workload: it clears its own planes.
    const auto target=HeldSceneTarget::retain({3,w,h},3,output->color,output->depth,0xffffff,1.f);
    need(bool(target),"small target retained");
    NativeMotionReplay tape;
    tape.device=g_device;tape.width=w;tape.height=h;tape.logical_w=w;tape.logical_h=h;tape.scale=1;tape.projection=1.f;
    NativeMotionReplay::Draw draw{};
    draw.setup[0]=2048;draw.setup[3]=1;draw.setup[6]=0x3a;draw.setup[7]=1u<<8;
    draw.run.look=classify(draw.setup.data(),true);
    need(draw.run.look.ok,"small test draw state");
    draw.run.scissor[2]=w;draw.run.scissor[3]=h;
    draw.run.shapes=1;draw.run.vertices=3;
    draw.vertices={{4,2,0,64,128,255,128,0,0,1,255,0},{15,2,0,64,128,255,128,0,0,1,255,0},
                   {4,6,0,64,128,255,128,0,0,1,255,0}};
    tape.actions.emplace_back(std::move(draw));
    const auto required=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    need(tape.prepare_source(required) && tape.prepare_pair(tape,required),"seal cancellation source geometry");
    const auto sealed=wgpuCommandEncoderFinish(required,nullptr);
    wgpuQueueSubmit(g_queue,1,&sealed);
    wgpuCommandBufferRelease(sealed); wgpuCommandEncoderRelease(required);
    wgpuDevicePoll(g_device,true,nullptr);
    const auto geometry=tape.geometry;
    const auto endpoints=tape.prepared_pair->endpoints;
    stress_replay=true;
    for (unsigned attempt=0;attempt<1024;++attempt) {
        const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        need(tape.record_to(tape,{1,2},enc,*target),"bounded repeated real native recordings");
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        if (attempt%257==0) {
            wgpuQueueSubmit(g_queue,1,&commands);
            scene_reset(true); // resealing invalidates recipes, not same-extent scratch.
        }
        wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(enc);
    }
    stress_replay=false;
    need(tape.geometry==geometry && tape.prepared_pair->endpoints==endpoints,
        "accepted and canceled encoders retain the same immutable source resources");
    need(scratch_textures==4,"only four textures over 1024 accepted and canceled attempts at one extent");
    need(!live::LV.replay_scratch.planes->depth,"scratch has no private float-depth allocation");
    need(!live::native_replay_scratch(8192,8192) && !live::LV.replay_scratch.planes,
        "extents above bound fail without retaining old scratch");
    wgpuDevicePoll(g_device,true,nullptr);
    std::cout<<"1024 replay attempts, 4 private scratch textures, no duplicate float depth\n";
}
}
}

extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice device,const WGPUTextureDescriptor *desc) {
    const auto tex=source_field_create_texture(device,desc);
    scratch_textures+=stress_replay;
    if (measure_replay && desc->format==WGPUTextureFormat_R32Uint &&
        (desc->usage&WGPUTextureUsage_RenderAttachment)) {
        if (replay_z) std::terminate();
        wgpuTextureAddRef(tex);
        replay_z=planes[1]=tex;
    }
    return tex;
}

int main(int argc,char **argv) try {
    if (argc<3 || argc>5) throw std::runtime_error("usage: native-motion-field PLANES serial|waves|actor-serial|actor-cut|actor-wave-serial|actor-wave-cut|authored|tiled-serial|tiled|mixed-serial|mixed|reuse-serial|reuse|aref-serial|aref [QUARTER] [ASPECT]");
    const std::string_view route=argv[2];
    const unsigned quarter=argc>3 ? std::stoul(argv[3]) : 2;
    if (quarter>4) throw std::runtime_error("quarter outside [0,4]");
    const float projection=argc>4 ? std::stof(argv[4]) : .75f;
    ps2::gs::gpu::hw::replay_fixture(argv[1],route.ends_with("serial"),route.starts_with("actor"),quarter,projection,route=="authored",route.starts_with("tiled"),route.starts_with("mixed"),route.starts_with("actor-wave"),route.starts_with("reuse"),route.starts_with("aref"));
    if (route=="waves" && argc==3) ps2::gs::gpu::hw::abandoned_replays();
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
