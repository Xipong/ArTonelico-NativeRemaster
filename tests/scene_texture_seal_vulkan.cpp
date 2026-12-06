// Real scene recorder and production final blit. No retail or window needed.
#include "native_scene_consumer_vulkan.cpp"

namespace {
bool count_seal_work{}, fail_color_allocation{}, fail_fork_allocation{};
unsigned seal_buffer_copies{}, seal_texture_copies{}, seal_color_allocations{}, seal_depth_allocations{};
constexpr unsigned preview_base_w=320, preview_base_h=180;
std::vector<At1VkTexture> preview_old_planes;
std::array<bool,4> preview_released{};
bool observe_preview_allocations{};
std::uint64_t seal_buffer_bytes{}, seal_texture_copy_bytes{};
std::array<unsigned,2> seal_copy_planes{}; // RGBA8, exact R32Uint Z
std::array<std::uint64_t,2> seal_copy_plane_bytes{};
}
extern "C" void __real_at1VkEncoderCopyTextureToBuffer(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyBufferInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureToBuffer(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,const At1VkTexelCopyBufferInfo *b,const At1VkExtent3D *n) {
    if (count_seal_work) { ++seal_buffer_copies; seal_buffer_bytes+=std::uint64_t(n->width)*n->height*4; }
    __real_at1VkEncoderCopyTextureToBuffer(e,a,b,n);
}
static void count_seal_copy(const At1VkTexelCopyTextureInfo *a,const At1VkExtent3D *n) {
    if (count_seal_work) {
        ++seal_texture_copies;
        const auto bytes=std::uint64_t(n->width)*n->height*4;
        seal_texture_copy_bytes+=bytes;
        const auto format=at1VkTextureGetFormat(a->texture);
        if (format==At1VkTextureFormat_RGBA8Unorm || format==At1VkTextureFormat_R32Uint) {
            const auto plane=unsigned(format==At1VkTextureFormat_R32Uint);
            ++seal_copy_planes[plane];
            seal_copy_plane_bytes[plane]+=bytes;
        }
    }
}
extern "C" void __real_at1VkEncoderCopyTextureToTexture(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureToTexture(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    count_seal_copy(a,n);
    __real_at1VkEncoderCopyTextureToTexture(e,a,b,n);
}
extern "C" void __real_at1VkEncoderCopyTexturePair(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTexturePair(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    count_seal_copy(&a[0],n);
    count_seal_copy(&a[1],n);
    __real_at1VkEncoderCopyTexturePair(e,a,b,n);
}
extern "C" void __real_at1VkEncoderCopyTextureTriple(At1VkEncoder,const At1VkTexelCopyTextureInfo *,const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureTriple(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    for(unsigned i=0;i<3;++i)count_seal_copy(&a[i],n);
    __real_at1VkEncoderCopyTextureTriple(e,a,b,n);
}
extern "C" At1VkTexture __real_at1VkDeviceCreateTexture(At1VkDevice,const At1VkTextureDescriptor *);
extern "C" At1VkTexture __wrap_at1VkDeviceCreateTexture(At1VkDevice d,const At1VkTextureDescriptor *desc) {
    const bool rgba=desc->format==At1VkTextureFormat_RGBA8Unorm;
    const bool color=rgba && (desc->usage&At1VkTextureUsage_ColorAttachment);

    if (count_seal_work && (desc->format==At1VkTextureFormat_Depth32Float || desc->format==At1VkTextureFormat_R32Uint))
        ++seal_depth_allocations;
    if (count_seal_work && color) {
        ++seal_color_allocations;
        if (std::exchange(fail_color_allocation,false)) return nullptr;
    }
    if (color && std::exchange(fail_fork_allocation,false)) return nullptr;
    const auto texture=__real_at1VkDeviceCreateTexture(d,desc);
    if (observe_preview_allocations && texture &&
        desc->size.width==preview_base_w && desc->size.height==preview_base_h)
        preview_old_planes.push_back(texture);
    return texture;
}
extern "C" void __real_at1VkTextureRelease(At1VkTexture);
extern "C" void __wrap_at1VkTextureRelease(At1VkTexture t) {
    for (std::size_t i=0;i<std::min(preview_old_planes.size(),preview_released.size());++i)
        if (t==preview_old_planes[i]) preview_released[i]=true;
    __real_at1VkTextureRelease(t);
}

namespace ps2::renderer::gpu {
namespace {
constexpr unsigned red=0x1734e7, blue=0xe96521, green=0x39d45b;
void seal_reset() { hw::scene_surface_bindings({});hw::scene_reset(true); }
owned_image::TextureLease seal_texture_source(std::uint64_t object,unsigned rgba) {
    object|=at1_tim2_transfer::kNativeSourceBit;
    gpu::publish_image({{object,0,0},1,1,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(&rgba),sizeof rgba}});
    auto s=state(0,PSMCT32);s.ctx[0].tex0=(1ull<<14)|(1ull<<34)|(1ull<<35);
    std::array<unsigned,kSetupWords> setup{};make_setup(s,0x116,setup.data());
    return bind_native_image(setup.data(),nullptr,{object,0,0});
}
std::vector<unsigned> seal_depth_read(std::uint64_t resource=fixture_color,bool floating=false) {
    const auto source=hw::scene_read_surface(resource);need(bool(source),"read native exact depth");
    const auto row=(source.color.width*4+255u)&~255u,bytes=row*source.color.height;
    auto output=make_buffer(bytes,At1VkBufferUsage_CopyDst|At1VkBufferUsage_CopySrc);
    const auto encoder=at1VkBeginEncoding(g_device);
    if (!floating) hw::scene_export_depth(encoder,resource);
    auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=floating ? source.depth : hw::scene_read_surface(resource).integer;
    if (floating) from.aspect=At1VkTextureAspect_DepthOnly;
    auto to=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=output;to.layout={0,row,source.color.height};
    const At1VkExtent3D size{source.color.width,source.color.height,1};
    at1VkEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
    const auto command=at1VkEncoderFinish(encoder);
    need(command && at1VkSubmit(g_device,1,&command),"copy native exact depth");
    at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
    std::vector<unsigned> padded(bytes/4),result(std::size_t(size.width)*size.height);
    need(read_replay_buffer(output,bytes,padded.data()),"read native exact depth");
    at1VkBufferRelease(output);
    for(unsigned y=0;y<size.height;++y)std::copy_n(padded.data()+y*row/4,size.width,result.data()+y*size.width);
    return result;
}
unsigned seal_sample(unsigned x,unsigned y,unsigned w,unsigned h,float projection=1.f) {
    const auto px=unsigned(at1::camera::project_x(x+.5f,width,projection)*w/width);
    const auto py=(2*y+1)*h/(2*height);
    return py*w+px;
}
void seal_solid(unsigned x,unsigned y,unsigned w,unsigned h,unsigned z,unsigned color,bool clear=false,unsigned bank=0) {
    auto s=state(0,PSMCT24);s.ctx[0].native_color=fixture_color+bank;
    s.ctx[0].zbuf=0x01000180; // separate Z24 plane, writes enabled
    s.ctx[0].test=clear?0x30000:0x50000;
    auto vertices=make_sprite({double(x),double(y),double(w),double(h),0,0,0,0},color);
    for (auto &v:vertices) v.z=z;
    queue_state(s,vertices,0);
    if (clear) seal_solid(0,0,1,1,z,color,false,bank);
}
// A seal retains the selected image. A pixel read also requests evaluation
// of its visual scene while that exact bank is still the current producer.
hw::SceneTexture seal_pixels(std::uint64_t resource=fixture_color) {
    const auto sealed=hw::scene_seal_texture();
    need(bool(sealed),"seal selected image for readback");
    const auto observed=hw::scene_read_color(resource);
    need(observed.color==sealed.color && observed.generation==sealed.generation,
         "readback must observe the sealed color generation");
    return sealed;
}
hw::SceneTexture seal_selected(unsigned frame) {
    const auto pic=hw::scene_picture({fixture_color,width,height,frame},true,true);
    need(pic.width==pw && pic.height==ph,"complete source selection");
    auto result=seal_pixels();
    need(bool(result),"immutable native seal");
    return result;
}
void seal_submit() {
    hw::scene_prepare();
    auto encoder=at1VkBeginEncoding(g_device);
    hw::scene_encode(encoder,UINT32_MAX);
    auto commands=at1VkEncoderFinish(encoder);
    at1VkSubmit(g_device,1,&commands);
    at1VkCommandBufferRelease(commands); at1VkEncoderRelease(encoder);
    hw::scene_submitted();
}
std::vector<unsigned> seal_read(const hw::SceneTexture &image) {
    const auto row=(image.width*4+255)&~255u;
    const auto bytes=std::uint64_t(row)*image.height;
    auto output=make_buffer(bytes,At1VkBufferUsage_CopyDst|At1VkBufferUsage_CopySrc);
    auto encoder=at1VkBeginEncoding(g_device);
    auto source=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT; source.texture=image.color;
    auto target=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT; target.buffer=output;
    target.layout.bytesPerRow=row; target.layout.rowsPerImage=image.height;
    const At1VkExtent3D size{image.width,image.height,1};
    at1VkEncoderCopyTextureToBuffer(encoder,&source,&target,&size);
    auto commands=at1VkEncoderFinish(encoder);
    at1VkSubmit(g_device,1,&commands);
    at1VkCommandBufferRelease(commands); at1VkEncoderRelease(encoder);
    std::vector<unsigned> result(std::size_t(row/4)*image.height);
    need(read_replay_buffer(output,bytes,result.data()),"pinned image readback");
    at1VkBufferRelease(output); return result;
}
void seal_expect(const hw::SceneTexture &image,unsigned expected) {
    const auto actual=seal_read(image); const auto stride=(image.width+63)&~63u;
    for (unsigned y=0;y<image.height;++y) for (unsigned x=0;x<image.width;++x)
        need((actual[y*stride+x]&0xffffffu)==expected,"immutable source pixels changed");
}
}
}
#include "native_source_over_materials_vulkan.inc"
#include "native_draw_join_vulkan.inc"
#include "native_backdrop_vulkan.inc"
#include "native_z_snapshot_planes_vulkan.inc"
#include "native_snapshot_batch_vulkan.inc"
namespace ps2::renderer::gpu {
namespace {
void shared_depth_allocations() {
    seal_reset();
    // Choose a fresh extent so a prior standalone depth allocation cannot
    // enter from the recycling pool and hide a redundant allocation.
    hw::scene_extent(pw+43,ph+47,width,height);
    seal_solid(0,0,width,height,0,red,true);

    seal_color_allocations=seal_depth_allocations=0;
    count_seal_work=true;
    seal_solid(0,0,width,height,0,blue,true,1);
    count_seal_work=false;
    seal_submit();
    const auto selected=hw::scene_picture({fixture_color+1,width,height,300},true);
    need(selected.width==pw+43 && selected.height==ph+47,"shared-depth bank did not seal");
    const auto image=seal_pixels(fixture_color+1);
    need(bool(image),"shared-depth bank produced no image");
    seal_submit();
    seal_expect(image,blue);
    std::cout<<"PASS distinct color banks preserve selected pixels\n";
}
void scale_preview_retires_attachments() {
    seal_reset();
    hw::scene_extent(preview_base_w,preview_base_h,width,height);
    observe_preview_allocations=true;
    seal_solid(0,0,width,height,0,red,true);
    observe_preview_allocations=false;
    need(!preview_old_planes.empty(),"preview fixture could not observe any prior attachments");
    need(hw::scene_picture({fixture_color,width,height,301},true).width==preview_base_w,
         "preview did not select the old picture");
    const auto held=seal_pixels();
    need(bool(held),"preview could not seal the old picture");
    // The source seal is still on the tape when the preview changes size.
    hw::scene_extent(preview_base_w*5/4,preview_base_h*5/4,width,height);
    seal_submit();
    preview_old_planes.clear();
    seal_expect(held,red);
    seal_solid(0,0,width,height,0,blue,true);
    const auto next=hw::scene_picture({fixture_color,width,height,302},true);
    need(next.width==preview_base_w*5/4 && next.height==preview_base_h*5/4,"preview did not render the new extent");
    const auto image=seal_pixels();
    need(bool(image),"preview did not seal the new picture");
    seal_submit();
    seal_expect(image,blue);
    std::cout<<"PASS scale preview publishes the new extent and preserves held pixels\n";
}
void dense_scene_order() {
    constexpr unsigned draws=583;
    const auto run=[&](bool multiple_frontiers) {
        seal_reset();hw::scene_extent(pw,ph,width,height);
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
        hw::scene_prepare();
        const auto finish=[](At1VkEncoder encoder) {
            const auto commands=at1VkEncoderFinish(encoder);
            at1VkSubmit(g_device,1,&commands);
            at1VkCommandBufferRelease(commands);at1VkEncoderRelease(encoder);
        };
        auto encoder=at1VkBeginEncoding(g_device);
        if(multiple_frontiers) {
            hw::scene_encode(encoder,0);
            hw::scene_encode(encoder,1);
            hw::scene_encode(encoder,~0u);
        } else {
            hw::scene_encode(encoder,~0u);
        }
        finish(encoder);hw::scene_submitted();
        return seal_read(output);
    };
    const auto plain=run(false),ordered=run(true);
    need(plain==ordered,"ordered frontiers changed native color, depth, or order");
    constexpr auto stride=(pw+63)&~63u;
    for(unsigned i=0;i<draws;++i) {
        const auto x=(i%32*2+1)*pw/width,y=(i/32*2+1)*ph/height;
        need((ordered[y*stride+x]&0xffffffu)==(0x200000u+i),"ordered native draw pixel missing");
    }
    std::cout<<"PASS 583 ordered draws preserve color and depth across scene frontiers\n";
}
void cached_texture_pixels() {
    seal_reset();hw::scene_extent(pw,ph,width,height);
    constexpr unsigned count=100,texel=0x8039d45b;
    const auto image=seal_texture_source(0xf40100u,texel);
    seal_solid(0,0,width,height,0,red,true);
    auto s=state(0,PSMCT24);
    s.prim=0x116;
    s.ctx[0].tex0=(1ull<<14)|(1ull<<34)|(1ull<<35); // 1x1 CT32, DECAL
    for (unsigned i=0;i<count;++i)
        queue_state(s,make_sprite({double(i%10*2),double(i/10*2),2,2},0),i+1,image);
    const auto output=seal_selected(211);
    hw::scene_prepare();
    const auto finish=[](At1VkEncoder enc) {
        const auto cmd=at1VkEncoderFinish(enc);
        at1VkSubmit(g_device,1,&cmd);
        at1VkCommandBufferRelease(cmd);at1VkEncoderRelease(enc);
    };
    auto enc=at1VkBeginEncoding(g_device);
    hw::scene_encode(enc,~0u);
    finish(enc);hw::scene_submitted();
    const auto pixels=seal_read(output);
    constexpr auto stride=(pw+63)&~63u;
    for (unsigned i=0;i<count;++i) {
        const auto x=(i%10*2+1)*pw/width,y=(i/10*2+1)*ph/height;
        need((pixels[y*stride+x]&0xffffffu)==(texel&0xffffffu),"cached texture did not reach the draw");
    }
    std::cout<<"PASS 100 ordered textured draws preserve their texture pixels\n";
}
// A discrete display samples the sealed physical color without requesting
// a materialized visual scene. The discarded masked ink must never leak out.
void masked_clear_after_canvas(bool paint_ink) {
    seal_reset();
    hw::scene_extent(width,height,width,height);
    auto source=state(0,PSMCT24);
    source.ctx[0].test=0x30000;
    source.ctx[0].zbuf=0x01000180;
    initialize_fixture_target(source);
    hw::SceneSurfaceValue seed;
    seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
    seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=1;
    seed.color.assign(width*height,0x57010203u);
    seed.integer.assign(width*height,0x4800u);
    seed.depth.assign(width*height,std::bit_cast<std::uint32_t>(0.3f));
    hw::scene_restore_surface_values({std::move(seed)});
    // Restored banks acquire their GPU planes on the first target binding.
    // Submit that restore before measuring passes belonging to the later clear.
    initialize_fixture_target(source);
    submit();
    if (paint_ink) {
        at1::native_ui::Canvas ink;
        ink.x=8;ink.y=8;ink.width=32;ink.height=24;
        ink.rgba.assign(ink.width*ink.height,0x80784a1bu);
        auto chart=canvas_target(source.ctx[0]);chart.preserve_alpha=true;
        const char *why{};
        need(draw_native_ui(chart,ink,&why),"masked canvas");
        submit();
    }
    // seal_submit queues directly on Vulkan. Submit the restore and canvas first.
    post::drain();
    const auto vertices=make_sprite({0,0,width,height},0x203050);
    ++g_setup_generation;
    draw(source,vertices.data(),vertices.size(),{});
    emit_all();
    need(hw::scene_picture({fixture_color,width,height,1},!paint_ink,true).width==width,"select masked clear");
    const auto image=hw::scene_seal_texture();
    need(bool(image),"seal masked clear");
    const auto prior_passes=render_passes;
    seal_submit();
    if (!paint_ink) {
        need(render_passes==prior_passes,"an unobserved visual clear needs no source raster pass");
        need(bool(hw::scene_read_color(fixture_color)),"observe the previously deferred clear");
        seal_submit();
    }
    const auto color=seal_read(image);
    need(std::ranges::all_of(color,[](unsigned p){return p==0x57203050u;}),"masked scanout RGBA");
    for (const bool floating:{false,true}) {
        const auto depth=seal_depth_read(fixture_color,floating);
        need(std::ranges::all_of(depth,[](unsigned p){return p==0;}),"masked scanout depth");
    }
    seal_reset();
}
int seal_run() {
    need(init(Mode::primary)&&g_scale==1,"headless initialization");
    need(g_pc_scene,"production headless scene initialization");
    masked_clear_after_canvas(false);
    masked_clear_after_canvas(true);
    std::cout<<"PASS masked source clear: immediate and deferred RGBA, R32, and D32\n";
    hw::scene_extent(pw,ph,width,height);
    seal_solid(0,0,width,height,0,red,true);
    auto first=seal_selected(1);
    count_seal_work=true; seal_submit(); count_seal_work=false;
    seal_expect(first,red);

    // A destination can refuse after the source has already been selected.
    // It must not pin the selected bank or cause a later writer to detach.
    seal_reset(); hw::scene_extent(pw,ph,width,height);
    seal_solid(0,0,width,height,0,red,true);
    const auto preview=hw::scene_picture({fixture_color,width,height,1},true,true);
    unsigned destination_attempts=0;
    const auto refused_destination=hw::scene_seal_texture([](At1VkTexture view,void *count) {
        need(view!=nullptr,"destination did not receive the selected view");
        ++*static_cast<unsigned *>(count);
        return false;
    }, &destination_attempts);
    need(!refused_destination && destination_attempts==1 && preview.generation,
         "refused destination must leave a reversible source selection");
    // A refused consumer leaves the native working color available to the
    // next producer. Its partial write must preserve the untouched half.
    seal_solid(0,0,width/2,height,200,blue);
    auto continued=seal_selected(2);seal_submit();
    const auto retained=seal_read(continued);
    for(unsigned y=0;y<ph;++y)for(unsigned x=0;x<pw;++x)
        need((retained[y*pitch/4+x]&0xffffffu)==(x<pw/2?blue:red),"refused destination disturbed the next source");
    seal_reset(); hw::scene_extent(pw,ph,width,height);
    seal_buffer_copies=seal_texture_copies=seal_color_allocations=0;
    seal_solid(0,0,width,height,0,red,true);
    first=seal_selected(1); seal_submit();

    // A partial write after selection must preserve the immutable source and
    // previous working color/depth, even before either source is presented.
    count_seal_work=true;
    seal_solid(0,0,width/2,height,200,blue);
    auto second=seal_selected(2);
    seal_submit(); count_seal_work=false;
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
    seal_reset(); hw::scene_extent(pw,ph,width,height);
    seal_buffer_copies=seal_texture_copies=seal_color_allocations=0;
    hw::SceneTexture latest;
    count_seal_work=true;
    for (unsigned i=0;i<120;++i) {
        seal_reset();
        seal_solid(0,0,width,height,0,i&1?blue:red,true);
        latest=seal_selected(10+i); seal_submit();
    }
    count_seal_work=false;
    seal_expect(latest,blue);
    const auto warm_allocations=seal_color_allocations;

    // First and next source can both remain unsubmitted during recording.
    seal_reset();
    seal_solid(0,0,width,height,0,red,true);
    auto queued=seal_selected(200);
    seal_solid(0,0,width,height,0,green,true);
    auto following=seal_selected(201);
    seal_submit();
    seal_expect(queued,red); seal_expect(following,green); seal_expect(latest,blue);

    // Refusing a new allocation must preserve the held source and must not
    // pass a null texture into Vulkan's view creation. A later clear recovers.
    seal_reset();hw::scene_extent(pw+29,ph+23,width,height);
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
    const auto refused=hw::scene_picture({fixture_color,width,height,202},true);
    need(!refused.selected() && !refused.width,"failed allocation published a source");
    try {
        (void)hw::scene_seal_texture();
        throw std::runtime_error("missing selected target accepted");
    } catch(const std::logic_error &error) {
        const std::string_view message=error.what();
        need(message.find("no selected target")!=message.npos && message.find("frame=202")!=message.npos,
             "missing target diagnostic omitted the selection or frame");
    }
    seal_submit(); seal_expect(latest,blue);
    seal_reset();hw::scene_extent(pw,ph,width,height);
    seal_solid(0,0,width,height,0,red,true);
    auto recovered=seal_selected(203); seal_submit(); seal_expect(recovered,red);
    const auto wrong=hw::scene_picture({fixture_color,width+1,height,203},true);
    need(wrong.selection==hw::ScenePicture::Selection::logical_extent && wrong.generation==recovered.generation &&
         wrong.owner_width==width && wrong.owner_height==height,"wrong scanout extent lost its actual color owner");


    // A fresh retained-color fork may get an error handle, not nullptr.
    // Use an extent with no recyclable color and fail only the next create.
    hw::scene_extent(pw+37,ph+41,width,height);
    seal_solid(0,0,width,height,0,red,true);
    const auto pinned=hw::scene_picture({fixture_color,width,height,204},true);
    need(pinned.width==pw+37,"fresh extent for fork fault");
    const auto held_fork=seal_pixels();
    need(bool(held_fork),"pinned color for fork fault");
    seal_submit();
    fail_fork_allocation=true;
    bool fork_refused=false;
    try { seal_solid(0,0,width/2,height,200,blue); }
    catch (const std::runtime_error &e) {
        if (std::string_view(e.what()).find("sealed color allocation")==std::string_view::npos) throw;
        reset_batch();
        fork_refused=true;
    }
    need(!fail_fork_allocation && fork_refused && !hw::scene_picture({fixture_color,width,height,205},true).width,
         "failed native fork published a scene");
    seal_submit(); seal_expect(held_fork,red);

    // The full RGB producer detaches a held color and preserves alpha/depth.
    // It changes only the named resource while a second bank stays intact.
    seal_reset(); hw::scene_extent(pw,ph,width,height,true);
    seal_solid(0,0,width,height,0,red,true);
    const auto held=seal_selected(206);
    hw::scene_extent(pw,ph,width,height,true);
    seal_solid(0,0,width,height,0,blue,true,1);
    seal_submit();
    need(hw::scene_picture({fixture_color,width,height,207},true).width==pw,
         "deferred bank is eligible before native RGB edit");
    std::vector<std::uint8_t> rgb(width*height*3);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto color=x<width/2?green:red;
        for(unsigned lane=0;lane<3;++lane)rgb[(y*width+x)*3+lane]=std::uint8_t(color>>(lane*8));
    }
    gpu::upload_surface_rgb24(fixture_color,width,height,rgb);gpu::wait_idle();
    const auto edited=seal_selected(208);
    const auto untouched=hw::scene_picture({fixture_color+1,width,height,209},true);
    need(untouched.width==pw,"disjoint bank not available after native RGB edit");
    const auto other=seal_pixels(fixture_color+1);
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
            need(false,"retained native RGB update lost modified or untouched pixels");
        }
    }
    seal_expect(other,blue);
    std::cout<<"PASS immutable native color: partial writes, depth, resize, delayed capture; 120 clears / "
             <<warm_allocations<<" color allocations; queued sources, refused destination, allocation refusal and ordered native RGB update\n";
    native_source_over_materials();
    native_destination_materials();
    dense_scene_order();
    cached_texture_pixels();
    native_draw_join_order();
    shared_depth_allocations();
    scale_preview_retires_attachments();
    native_backdrop_no_copies();
    native_z_only_snapshot_order();
    screen_source_color_dependencies();
    native_live_exact_depth();
    native_alpha_tested_reverse_subtract();
    native_mixed_party_attachment_blend();
    native_compose_without_snapshot_order();
    native_snapshot_batch_order();
    return 0;
}
}
}
int main() {
    struct RendererLifetime {
        ~RendererLifetime() { ps2::renderer::gpu::shutdown(); }
    } renderer;
    try {
        return ps2::renderer::gpu::seal_run();
    }
    catch (const std::exception &e) { std::cerr<<"FAIL "<<e.what()<<'\n'; return 1; }
}
