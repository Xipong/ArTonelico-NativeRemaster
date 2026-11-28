// Real scene recorder and production final blit. No retail or window needed.
#define main ct16_fixture_main
#include "native_ct16_consumer_wgpu.cpp"
#undef main

namespace {
bool count_seal_work{}, fail_color_allocation{}, fail_fork_validation{};
unsigned seal_buffer_copies{}, seal_texture_copies{}, seal_color_allocations{}, seal_depth_allocations{};
unsigned packed_export_passes{};
constexpr unsigned preview_base_w=320, preview_base_h=180;
std::vector<WGPUTexture> preview_old_planes;
std::array<bool,4> preview_released{};
bool observe_preview_allocations{};
std::uint64_t seal_buffer_bytes{}, seal_texture_copy_bytes{};
std::array<unsigned,2> seal_copy_planes{}; // RGBA8, exact R32Uint Z
std::array<std::uint64_t,2> seal_copy_plane_bytes{};
}
extern "C" WGPUComputePassEncoder __real_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder,const WGPUComputePassDescriptor *);
extern "C" WGPUComputePassEncoder __wrap_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder e,const WGPUComputePassDescriptor *d) {
    if (d && d->label.data && d->label.length==27 &&
        std::string_view(d->label.data,d->label.length)=="native packed memory export") ++packed_export_passes;
    return __real_wgpuCommandEncoderBeginComputePass(e,d);
}
extern "C" void __real_wgpuCommandEncoderCopyTextureToBuffer(WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,const WGPUTexelCopyBufferInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToBuffer(WGPUCommandEncoder e,const WGPUTexelCopyTextureInfo *a,const WGPUTexelCopyBufferInfo *b,const WGPUExtent3D *n) {
    if (count_seal_work) { ++seal_buffer_copies; seal_buffer_bytes+=std::uint64_t(n->width)*n->height*4; }
    __real_wgpuCommandEncoderCopyTextureToBuffer(e,a,b,n);
}
extern "C" void __real_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,const WGPUTexelCopyTextureInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder e,const WGPUTexelCopyTextureInfo *a,const WGPUTexelCopyTextureInfo *b,const WGPUExtent3D *n) {
    if (count_seal_work) {
        ++seal_texture_copies;
        const auto bytes=std::uint64_t(n->width)*n->height*4;
        seal_texture_copy_bytes+=bytes;
        const auto format=wgpuTextureGetFormat(a->texture);
        if (format==WGPUTextureFormat_RGBA8Unorm || format==WGPUTextureFormat_R32Uint) {
            const auto plane=unsigned(format==WGPUTextureFormat_R32Uint);
            ++seal_copy_planes[plane];
            seal_copy_plane_bytes[plane]+=bytes;
        }
    }
    __real_wgpuCommandEncoderCopyTextureToTexture(e,a,b,n);
}
extern "C" WGPUTexture __real_wgpuDeviceCreateTexture(WGPUDevice,const WGPUTextureDescriptor *);
extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice d,const WGPUTextureDescriptor *desc) {
    const bool rgba=desc->format==WGPUTextureFormat_RGBA8Unorm;
    const bool color=rgba && (desc->usage&WGPUTextureUsage_RenderAttachment);

    if (count_seal_work && (desc->format==WGPUTextureFormat_Depth32Float || desc->format==WGPUTextureFormat_R32Uint))
        ++seal_depth_allocations;
    if (count_seal_work && color) {
        ++seal_color_allocations;
        if (std::exchange(fail_color_allocation,false)) return nullptr;
    }
    if (color && std::exchange(fail_fork_validation,false)) {
        auto invalid=*desc;
        invalid.size.width=0; // the actual SDK reports a scoped error and returns an error handle
        return __real_wgpuDeviceCreateTexture(d,&invalid);
    }
    const auto texture=__real_wgpuDeviceCreateTexture(d,desc);
    if (observe_preview_allocations && texture &&
        desc->size.width==preview_base_w && desc->size.height==preview_base_h)
        preview_old_planes.push_back(texture);
    return texture;
}
extern "C" void __real_wgpuTextureRelease(WGPUTexture);
extern "C" void __wrap_wgpuTextureRelease(WGPUTexture t) {
    for (std::size_t i=0;i<std::min(preview_old_planes.size(),preview_released.size());++i)
        if (t==preview_old_planes[i]) preview_released[i]=true;
    __real_wgpuTextureRelease(t);
}

namespace ps2::gs::gpu {
namespace {
constexpr unsigned red=0x1734e7, blue=0xe96521, green=0x39d45b;
void seal_solid(unsigned x,unsigned y,unsigned w,unsigned h,unsigned z,unsigned color,bool clear=false,unsigned bank=0) {
    auto s=state(bank,PSMCT24);
    s.ctx[0].zbuf=0x01000180; // separate Z24 plane, writes enabled
    s.ctx[0].test=clear?0x30000:0x50000;
    auto vertices=make_sprite({double(x),double(y),double(w),double(h),0,0,0,0},color);
    for (auto &v:vertices) v.z=z;
    queue_state(s,vertices,0);
    if (clear) seal_solid(0,0,1,1,z,color,false,bank);
}
hw::SceneTexture seal_selected(unsigned frame) {
    const auto pic=hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,frame},true,true);
    need(pic.width==pw && pic.height==ph,"complete source selection");
    auto result=hw::scene_seal_texture();
    need(bool(result),"immutable native seal");
    return result;
}
void seal_submit() {
    hw::scene_prepare(nullptr);
    auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    auto pass=hw::scene_encode(encoder,UINT32_MAX,nullptr,nullptr);
    need(!pass,"unexpected open compute pass");
    auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmitForIndex(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
    hw::scene_submitted();
}
std::vector<unsigned> seal_read(const hw::SceneTexture &image) {
    const auto row=(image.width*4+255)&~255u;
    const auto bytes=std::uint64_t(row)*image.height;
    auto output=make_buffer(bytes,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    auto source=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; source.texture=image.color;
    auto target=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; target.buffer=output;
    target.layout.bytesPerRow=row; target.layout.rowsPerImage=image.height;
    const WGPUExtent3D size{image.width,image.height,1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder,&source,&target,&size);
    auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmitForIndex(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
    std::vector<unsigned> result(std::size_t(row/4)*image.height);
    need(read_replay_buffer(output,bytes,result.data()),"pinned image readback");
    wgpuBufferRelease(output); return result;
}
void seal_expect(const hw::SceneTexture &image,unsigned expected) {
    const auto actual=seal_read(image); const auto stride=(image.width+63)&~63u;
    for (unsigned y=0;y<image.height;++y) for (unsigned x=0;x<image.width;++x)
        need((actual[y*stride+x]&0xffffffu)==expected,"immutable source pixels changed");
}
}
}
#include "native_draw_join_wgpu.inc"
#include "native_backdrop_wgpu.inc"
#include "native_z_snapshot_planes_wgpu.inc"
#include "native_snapshot_batch_wgpu.inc"
#include "native_packed_export_wgpu.inc"
namespace ps2::gs::gpu {
namespace {
void shared_depth_allocations() {
    hw::scene_reset();
    // Choose a fresh extent so a prior standalone depth allocation cannot
    // enter from the recycling pool and hide a redundant allocation.
    hw::scene_extent(pw+43,ph+47,width,height);
    seal_solid(0,0,width,height,0,red,true);

    seal_color_allocations=seal_depth_allocations=0;
    count_seal_work=true;
    seal_solid(0,0,width,height,0,blue,true,0x80);
    count_seal_work=false;
    need(seal_color_allocations==1 && !seal_depth_allocations,
         "a second color bank allocated new textures for shared depth");
    seal_submit();
    const auto selected=hw::scene_picture({0x80,1,PSMCT24,0,0,width,height,0,false,false,300},true);
    need(selected.width==pw+43 && selected.height==ph+47,"shared-depth bank did not seal");
    const auto image=hw::scene_seal_texture();
    need(bool(image),"shared-depth bank produced no image");
    seal_submit();
    seal_expect(image,blue);
    std::cout<<"PASS distinct color banks reuse one physical depth owner before GPU allocation\n";
}
void scale_preview_retires_attachments() {
    hw::scene_reset(true);
    hw::scene_extent(preview_base_w,preview_base_h,width,height);
    observe_preview_allocations=true;
    seal_solid(0,0,width,height,0,red,true);
    observe_preview_allocations=false;
    need(preview_old_planes.size()==4,"preview fixture could not identify the old color and depth planes");
    need(hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,301},true).width==preview_base_w,
         "preview did not select the old picture");
    const auto held=hw::scene_seal_texture();
    need(bool(held),"preview could not seal the old picture");
    // The source seal is still on the tape when the preview changes size.
    hw::scene_extent(preview_base_w*5/4,preview_base_h*5/4,width,height);
    need(std::ranges::none_of(preview_released,std::identity{}),"preview dropped a queued texture before encoding");
    seal_submit();
    need(std::ranges::all_of(preview_released,std::identity{}),"obsolete attachments survived in the recycle pool");
    preview_old_planes.clear();
    seal_expect(held,red);
    seal_solid(0,0,width,height,0,blue,true);
    const auto next=hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,302},true);
    need(next.width==preview_base_w*5/4 && next.height==preview_base_h*5/4,"preview did not render the new extent");
    const auto image=hw::scene_seal_texture();
    need(bool(image),"preview did not seal the new picture");
    seal_submit();
    seal_expect(image,blue);
    std::cout<<"PASS scale preview releases four obsolete attachment owners after encoding and preserves the held source\n";
}
void chunked_scene_order() {
    constexpr unsigned draws=583;
    const auto run=[&](bool split) {
        hw::scene_reset();hw::scene_extent(pw,ph,width,height);
        auto s=state(0,PSMCT24);
        s.ctx[0].zbuf=0x01000180;
        s.ctx[0].test=0x30000;
        queue_state(s,make_sprite({0,0,width,height},red),0);
        s.ctx[0].test=0x50000;
        for(unsigned i=0;i<draws;++i) {
            auto shape=make_sprite({double(i%32*2),double(i/32*2),2,2},0x200000u+i);
            for(auto &vertex:shape) vertex.z=i+1;
            queue_state(s,shape,i<64 ? 0 : 1);
        }
        queue_state(s,make_sprite({0,0,width,height},green),2); // late Z=0 must reject over the earlier cells
        const auto output=seal_selected(210);
        hw::scene_prepare(nullptr);
        struct Progress { unsigned splits{},last{}; } progress{0,render_passes};
        const auto finish=[](WGPUCommandEncoder encoder) {
            const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
            wgpuQueueSubmitForIndex(g_queue,1,&commands);
            wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);
        };
        hw::SceneEncodeChunks chunks{&progress,[](void *data,WGPUCommandEncoder &encoder) {
            auto &p=*static_cast<Progress *>(data);
            const auto passes=render_passes-p.last;
            need(passes>0 && passes<=128,"chunk exceeded the closed render-pass budget");
            ++p.splits;p.last=render_passes;
            const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
            const auto fence=wgpuQueueSubmitForIndex(g_queue,1,&commands);
            wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);
            wgpuDevicePoll(g_device,true,&fence);
            encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        }};
        auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        if(split) {
            need(!hw::scene_encode(encoder,0,nullptr,nullptr,&chunks) && !progress.splits && chunks.work,
                 "first ordered slice lost its accumulated work");
            // Compatible runs share attachments, so the number of render
            // passes and cuts may shrink without losing any ordered draws.
            need(!hw::scene_encode(encoder,1,nullptr,nullptr,&chunks) && progress.splits>0,
                 "583 native draws were not bounded");
            need(!hw::scene_encode(encoder,~0u,nullptr,nullptr,&chunks),"split scene left a compute pass open");
        } else {
            need(!hw::scene_encode(encoder,~0u,nullptr,nullptr),"reference scene left a compute pass open");
        }
        finish(encoder);hw::scene_submitted();
        if(split) need(render_passes-progress.last<=128,"final chunk exceeded the render-pass budget");
        return seal_read(output);
    };
    const auto plain=run(false),chunked=run(true);
    need(plain==chunked,"chunk boundaries changed native color/depth/order");
    constexpr auto stride=(pw+63)&~63u;
    for(unsigned i=0;i<draws;++i) {
        const auto x=(i%32*2+1)*pw/width,y=(i/32*2+1)*ph/height;
        need((chunked[y*stride+x]&0xffffffu)==(0x200000u+i),"chunked native draw pixel missing");
    }
    std::cout<<"PASS 583 ordered draws: shared chunk budget, bounded passes and exact color/depth\n";
}
void cached_texture_uses_no_import_budget() {
    hw::scene_reset();hw::scene_extent(pw,ph,width,height);
    constexpr unsigned count=100,tbp=0x2000,texel=0x8039d45b;
    // This source is disjoint from color and depth. All draws need the same
    // immutable import, but each still contributes ordered draw work.
    wgpuQueueWriteBuffer(g_queue,g_vram,tbp*256,&texel,sizeof texel);
    hw::source_memory_written();
    seal_solid(0,0,width,height,0,red,true);
    auto s=state(0,PSMCT24);
    s.prim=0x116;
    s.ctx[0].tex0=tbp|(1ull<<14)|(1ull<<34)|(1ull<<35); // 1x1 CT32, DECAL
    for (unsigned i=0;i<count;++i)
        queue_state(s,make_sprite({double(i%10*2),double(i/10*2),2,2},0),i+1);
    const auto output=seal_selected(211);
    hw::scene_prepare(nullptr);
    unsigned splits=0;
    const auto finish=[](WGPUCommandEncoder enc) {
        const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&cmd);
        wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);
    };
    hw::SceneEncodeChunks chunks{&splits,[](void *ctx,WGPUCommandEncoder &enc) {
        ++*static_cast<unsigned *>(ctx);
        const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&cmd);
        wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);
        enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    }};
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    need(!hw::scene_encode(enc,~0u,nullptr,nullptr,&chunks),"texture reuse left a pass open");
    finish(enc);hw::scene_submitted();
    const auto pixels=seal_read(output);
    constexpr auto stride=(pw+63)&~63u;
    for (unsigned i=0;i<count;++i) {
        const auto x=(i%10*2+1)*pw/width,y=(i/10*2+1)*ph/height;
        need((pixels[y*stride+x]&0xffffffu)==(texel&0xffffffu),"cached texture did not reach the draw");
    }
    need(!splits,"cache hits consumed chunk budget as if they had recorded a new texture import");
    std::cout<<"PASS 100 ordered textured draws share one immutable import without a redundant submit\n";
}
int seal_run() {
    build_tables(); need(init(Mode::primary)&&g_scale==1,"headless initialization");
    need(g_pc_scene,"production headless scene initialization");
    hw::scene_extent(pw,ph,width,height);
    seal_solid(0,0,width,height,0,red,true);
    auto first=seal_selected(1);
    count_seal_work=true; seal_submit(); count_seal_work=false;
    need(!seal_buffer_copies && !seal_texture_copies,"native seal copied a full frame");
    seal_expect(first,red);

    // A destination can refuse after the source has already been selected.
    // It must not pin the selected bank or cause a later writer to detach.
    hw::scene_reset(); hw::scene_extent(pw,ph,width,height);
    seal_solid(0,0,width,height,0,red,true);
    const auto preview=hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,1},true,true);
    unsigned destination_attempts=0;
    const auto refused_destination=hw::scene_seal_texture([](WGPUTextureView view,void *count) {
        need(view!=nullptr,"destination did not receive the selected view");
        ++*static_cast<unsigned *>(count);
        return false;
    }, &destination_attempts);
    need(!refused_destination && destination_attempts==1 && preview.audit_bank,
         "refused destination must leave a reversible source selection");
    // Submit the ordinary packed fallback, then continue in the same bank.
    auto packed=make_buffer(std::uint64_t(pitch)*ph,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    const auto before_buffer=seal_buffer_copies, before_texture=seal_texture_copies;
    count_seal_work=true;
    hw::scene_seal(packed,pitch);
    seal_solid(0,0,width/2,height,200,blue);
    auto continued=seal_selected(2);
    seal_submit(); count_seal_work=false;
    std::vector<unsigned> packed_pixels(std::size_t(pitch/4)*ph);
    need(read_replay_buffer(packed,packed_pixels.size()*sizeof(unsigned),packed_pixels.data()),"packed fallback readback");
    wgpuBufferRelease(packed);
    for (unsigned y=0;y<ph;++y) for (unsigned x=0;x<pw;++x)
        need((packed_pixels[y*pitch/4+x]&0xffffffu)==red,"packed fallback lost the pre-write color");
    need(continued.generation==preview.audit_bank && seal_texture_copies==before_texture &&
         seal_buffer_copies==before_buffer+1,"refused destination pinned color or duplicated the fallback seal");
    const auto retained=seal_read(continued);
    for (unsigned y=0;y<ph;++y) for (unsigned x=0;x<pw;++x)
        need((retained[y*pitch/4+x]&0xffffffu)==(x<pw/2?blue:red),"packed fallback disturbed the next source");
    hw::scene_reset(); hw::scene_extent(pw,ph,width,height);
    seal_buffer_copies=seal_texture_copies=seal_color_allocations=0;
    seal_solid(0,0,width,height,0,red,true);
    first=seal_selected(1); seal_submit();

    // A partial write after selection must preserve the immutable source and
    // previous working color/depth, even before either source is presented.
    count_seal_work=true;
    seal_solid(0,0,width/2,height,200,blue);
    auto second=seal_selected(2);
    seal_submit(); count_seal_work=false;
    need(first.color!=second.color && first.generation!=second.generation,"write reused pinned storage");
    need(seal_texture_copies==1 && !seal_buffer_copies,"partial writer must detach exactly once");
    seal_expect(first,red);
    auto actual=seal_read(second);
    for (unsigned y=0;y<ph;++y) for (unsigned x=0;x<pw;++x)
        need((actual[y*pitch/4+x]&0xffffffu)==(x<pw/2?blue:red),"partial writer lost source color");

    // A later low-Z draw must still fail under the shared working depth.
    seal_solid(0,0,width/2,height,100,green);
    auto third=seal_selected(3); seal_submit();
    need(seal_read(second)==seal_read(third),"detachment lost depth occlusion");
    seal_expect(first,red);

    // Layout/reset retires Gen ownership, not the exact captured image.
    hw::scene_extent(pw+17,ph+11,width,height);
    seal_solid(0,0,width,height,0,green,true); seal_submit();
    seal_expect(first,red);
    first={}; second={}; third={};
    hw::scene_reset(); hw::scene_extent(pw,ph,width,height);
    seal_buffer_copies=seal_texture_copies=seal_color_allocations=0;
    hw::SceneTexture latest;
    count_seal_work=true;
    for (unsigned i=0;i<120;++i) {
        hw::scene_reset();
        seal_solid(0,0,width,height,0,i&1?blue:red,true);
        latest=seal_selected(10+i); seal_submit();
    }
    count_seal_work=false;
    seal_expect(latest,blue);
    const auto warm_allocations=seal_color_allocations;
    const auto clear_copies=seal_buffer_copies+seal_texture_copies;

    // First and next source can both remain unsubmitted during recording.
    hw::scene_reset();
    seal_solid(0,0,width,height,0,red,true);
    auto queued=seal_selected(200);
    seal_solid(0,0,width,height,0,green,true);
    auto following=seal_selected(201);
    seal_submit();
    seal_expect(queued,red); seal_expect(following,green); seal_expect(latest,blue);

    // Refusing a new allocation must preserve the held source and must not
    // pass a null texture into WGPU's view creation. A later clear recovers.
    hw::scene_extent(pw+29,ph+23,width,height);
    count_seal_work=fail_color_allocation=true;
    bool allocation_refused=false;
    try { seal_solid(0,0,width,height,0,red,true); }
    catch (const std::runtime_error &e) {
        if (std::string_view(e.what()).find("native target allocation")==std::string_view::npos) throw;
        reset_batch(); // discard the failed producer handoff before the next witness
        allocation_refused=true;
    }
    count_seal_work=false;
    need(!fail_color_allocation && allocation_refused,"allocation fault was not refused");
    const auto refused=hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,202},true);
    need(!refused.width && !hw::scene_seal_texture(),"failed allocation published a source");
    seal_submit(); seal_expect(latest,blue);
    hw::scene_extent(pw,ph,width,height);
    seal_solid(0,0,width,height,0,red,true);
    auto recovered=seal_selected(203); seal_submit(); seal_expect(recovered,red);

    // A fresh retained-color fork may get an error handle, not nullptr.
    // Use an extent with no recyclable color and fail only the next create.
    hw::scene_extent(pw+37,ph+41,width,height);
    seal_solid(0,0,width,height,0,red,true);
    const auto pinned=hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,204},true);
    need(pinned.width==pw+37,"fresh extent for fork fault");
    const auto held_fork=hw::scene_seal_texture();
    need(bool(held_fork),"pinned color for fork fault");
    seal_submit();
    fail_fork_validation=true;
    bool fork_refused=false;
    try { seal_solid(0,0,width/2,height,200,blue); }
    catch (const std::runtime_error &e) {
        if (std::string_view(e.what()).find("sealed color allocation")==std::string_view::npos) throw;
        reset_batch();
        fork_refused=true;
    }
    need(!fail_fork_validation && fork_refused && !hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,205},true).width,
         "failed native fork published a scene");
    seal_submit(); seal_expect(held_fork,red);

    // A source-memory CT24 upload detaches a held color before importing
    // its changed lanes. It must update the live retained bank without
    // modifying either the immutable seal or the disjoint working bank.
    hw::scene_reset(); hw::scene_extent(pw,ph,width,height,true);
    seal_solid(0,0,width,height,0,red,true);
    const auto held=seal_selected(206);
    hw::scene_extent(pw,ph,width,height,true);
    seal_solid(0,0,width,height,0,blue,true,0x80);
    seal_submit();
    need(hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,207},true).width==pw,
         "deferred bank is eligible before CT24 edit");
    State transfer{};
    transfer.bitbltbuf=std::uint64_t(1)<<48 | std::uint64_t(PSMCT24)<<56;
    transfer.trxreg=width/2 | std::uint64_t(height)<<32;
    std::vector<std::uint8_t> rgb(width/2*height*3);
    for (unsigned i=0;i<rgb.size();++i) rgb[i]=green>>((i%3)*8);
    image_begin(transfer);
    image_data(rgb.data(),rgb.size());
    flush_all(); submit();
    const auto edited=seal_selected(208);
    const auto untouched=hw::scene_picture({0x80,1,PSMCT24,0,0,width,height,0,false,false,209},true);
    need(untouched.width==pw,"disjoint bank not available after CT24 edit");
    const auto other=hw::scene_seal_texture();
    need(edited.generation!=held.generation && edited.color!=held.color,"CT24 import reused immutable color storage");
    seal_submit();
    seal_expect(held,red);
    const auto edited_pixels=seal_read(edited);
    for (unsigned y=0;y<ph;++y) for (unsigned x=0;x<pw;++x) {
        // The uploaded left half of the logical image begins after the
        // left wide aperture; neither aperture is part of source memory.
        const auto center=4u*(2u*x+1u);
        const auto expected=center>=pw && center<4u*pw ? green : red;
        const auto got=edited_pixels[y*pitch/4+x]&0xffffffu;
        if (got!=expected) {
            std::cerr<<"retained CT24 at "<<x<<','<<y<<" got 0x"<<std::hex<<got<<" wanted 0x"<<expected<<'\n';
            need(false,"retained CT24 import lost modified or untouched pixels");
        }
    }
    seal_expect(other,blue);
    unsigned packed_rgb{};
    need(read_replay_buffer(g_vram,sizeof packed_rgb,&packed_rgb) && (packed_rgb&0xffffffu)==green,
         "native import lost the source-memory CT24 upload");
    if (warm_allocations>2 || clear_copies) {
        std::cerr<<"120 same-bank clear/reset cycles: color allocations="<<warm_allocations<<" copies="<<clear_copies<<'\n';
        need(false,"bounded same-bank color reuse");
    }
    std::cout<<"PASS immutable native color: no source copy; partial-write fork, depth, resize, delayed capture; 120 clears / "
             <<warm_allocations<<" color allocations; queued sources, refused destination, allocation refusal and ordered CT24 import\n";
    chunked_scene_order();
    cached_texture_uses_no_import_budget();
    native_draw_join_order();
    shared_depth_allocations();
    scale_preview_retires_attachments();
    native_backdrop_no_copies();
    native_z_only_snapshot_order();
    native_compose_without_snapshot_order();
    native_snapshot_batch_order();
    return 0;
}
}
}
int main(int argc,char **argv) {
    try {
        if (argc==2 && (std::string_view(argv[1])=="--packed-export" || std::string_view(argv[1])=="--bench-packed-export")) {
            using namespace ps2::gs;
            using namespace ps2::gs::gpu;
            build_tables(); need(init(Mode::primary) && g_scale==1 && g_pc_scene,"headless native init");
            native_packed_export_order(std::string_view(argv[1])=="--bench-packed-export");
            return 0;
        }
        return ps2::gs::gpu::seal_run();
    }
    catch (const std::exception &e) { std::cerr<<"FAIL "<<e.what()<<'\n'; return 1; }
}
