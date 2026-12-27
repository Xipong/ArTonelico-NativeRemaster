// This fixture binary creates its Vulkan device headless. Only the platform
// surface is synthetic. The actual compositor renders into Vulkan images.
struct At1VkSurfaceImpl {
    unsigned width{},height{};
};
namespace {
At1VkTexture scheduled_drawable{};
std::atomic<bool> hold_scheduled_acquire{};
std::atomic<At1VkSurfaceGetCurrentTextureStatus> scheduled_acquire_status{At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal};
unsigned scheduled_surfaces{};
At1VkTexture retained_drawable{};
std::uint64_t retained_tag{},pending_tag{};
std::vector<unsigned> retained_pass_pixels;
constexpr At1VkTextureFormat scheduled_format=At1VkTextureFormat_RGBA8Unorm;
}
extern "C" At1VkSurface at1VkCreateSurface(At1VkInstance,const At1VkSurfaceDescriptor *) {
    ++scheduled_surfaces;
    return new At1VkSurfaceImpl;
}
extern "C" void at1VkSurfaceRelease(At1VkSurface surface) { delete surface; }
extern "C" void at1VkSurfaceUnconfigure(At1VkSurface) {}
extern "C" At1VkStatus at1VkSurfaceGetCapabilities(At1VkSurface,At1VkDevice,At1VkTextureFormat,At1VkSurfaceCapabilities *out) {
    *out={At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc,scheduled_format,1,
          {At1VkPresentMode_Fifo},At1VkCompositeAlphaMode_Opaque};
    return At1VkStatus_Success;
}
extern "C" void at1VkSurfaceConfigurePreservingContents(At1VkSurface surface,const At1VkSurfaceConfiguration *config) {
    surface->width=config->width;
    surface->height=config->height;
}
extern "C" void at1VkSurfaceGetCurrentTexture(At1VkSurface surface,At1VkBool,At1VkSurfaceTexture *out) {
    hold_scheduled_acquire.wait(true);
    const auto status=scheduled_acquire_status.load();
    if (status!=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal) {
        *out={nullptr,status};
        return;
    }
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={surface->width,surface->height,1};
    desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc;
    desc.format=scheduled_format;
    auto texture=at1VkDeviceCreateTexture(ps2::renderer::gpu::g_device,&desc);
    if (scheduled_drawable) at1VkTextureRelease(scheduled_drawable);
    scheduled_drawable=at1VkTextureAddRef(texture);
    out->texture=texture;
    out->status=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal;
}
// Offscreen images have no WSI content history. Expose the prior paint of the
// one explicitly retained image; normal scheduled acquisitions remain unknown.
extern "C" std::uint64_t at1VkTextureSetPresentationContent(At1VkTexture texture,std::uint64_t tag) {
    if (!retained_drawable || texture!=retained_drawable) return 0;
    pending_tag=tag;
    return retained_tag;
}
extern "C" At1VkStatus at1VkSurfacePresent(At1VkSurface) { return At1VkStatus_Success; }

namespace ps2::renderer::gpu {
void sparse_visual_presentation() {
    constexpr unsigned w=80,h=60;
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={w,h,1};
    desc.format=scheduled_format;
    desc.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
    const auto source=at1VkDeviceCreateTexture(g_device,&desc);
    const auto group=make_blit_group(source);
    desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc;
    retained_drawable=at1VkDeviceCreateTexture(g_device,&desc);
    need(source && group && retained_drawable,"allocate retained compositor inputs");
    const native_video::BlitParams params{w,h,w,h,native_video::kOutputDriven};
    post::write_picture_uniform(params);
    VisualSceneOutput::SampledImage slot;
    slot.group=group;slot.width=w;slot.height=h;
    slot.paint_serial=1ull<<34;
    const auto paint=[&](unsigned x,unsigned bg,bool bounded) {
        ++slot.paint_serial; // independent recordings with no shared paint ancestor
        const std::array box{x,11u,8u,6u};
        std::vector<unsigned> expected(w*h,bg);
        for (unsigned y=11;y<17;++y) std::fill_n(expected.begin()+y*w+x,8,0xffcca520u+unsigned(slot.paint_serial%16));
        auto dest=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        dest.texture=source;
        const At1VkTexelCopyBufferLayout rows{0,w*4,h};
        need(at1VkUploadTexture(g_device,&dest,expected.data(),expected.size()*4,&rows,&desc.size),"upload sparse image");
        auto encoder=at1VkBeginEncoding(g_device);
        std::uint64_t content=1;
        slot.black_bounds=bounded ? std::optional{box} : std::nullopt;
        encode_picture(encoder,retained_drawable,g_picture,params,slot,content);
        const auto command=at1VkEncoderFinish(encoder);
        need(command && at1VkSubmit(g_device,1,&command),"submit retained window paint");
        retained_tag=pending_tag;
        at1VkCommandBufferRelease(command);
        at1VkEncoderRelease(encoder);
        std::vector<unsigned> actual;
        need(read_native_surface_pixels(retained_drawable,w,h,At1VkTextureAspect_All,actual) && actual==expected,
            "retained image must match every RGB and alpha lane after independent scene movement");
    };
    paint(7,0xff000000u,true);
    paint(12,0xff000000u,true);
    paint(12,0xff000000u,true); // same coverage, different texels
    paint(19,0xff356617u,false);
    paint(15,0xff000000u,true);
    slot.width=w/2;slot.height=h/2;
    paint(11,0xff62482bu,true); // a proof in another sampling chart cannot crop this picture
    need(retained_pass_pixels.size()==6,"one window pass per acquired image");
    std::printf("Independent scene render area: %u / %u pixels, six outputs compared exactly.\n",
        retained_pass_pixels[1],w*h);
    need(retained_pass_pixels[0]==w*h && retained_pass_pixels[1]<w*h &&
         retained_pass_pixels[2]<w*h && retained_pass_pixels[3]==w*h && retained_pass_pixels[4]==w*h &&
         retained_pass_pixels[5]==w*h,
         "only two certified black backgrounds permit a bounded repaint without shared ancestry");
    retained_pass_pixels.clear();
    retained_tag=0;
    at1VkTextureRelease(std::exchange(retained_drawable,nullptr));
    at1VkDescriptorSetRelease(group);
    at1VkTextureRelease(source);
}
static void source_raster_upload_retry() {
    auto &source=hw::live::LV;
    need(source.ops.empty() && source.vertices.empty() && source.setups.empty(),"empty source before raster upload");
    source.vertices.resize(3);
    source.setups.resize(hw::internal::kHwSetup);
    const auto bytes=source.vertices.size()*sizeof(source.vertices.front())+source.setups.size()*sizeof(std::uint32_t);
    hw::ensure_source_raster_upload();
    need(source.vbuf && source.sbuf,"allocate source raster buffers");
    for (auto buffer:{source.vbuf,source.sbuf}) {
        source.source_raster_uploaded=false;
        rejected_upload=buffer;
        bool refused=false;
        try { hw::ensure_source_raster_upload(); }
        catch (const std::runtime_error &) { refused=true; }
        rejected_upload=nullptr;
        need(refused && !source.source_raster_uploaded && source.setups.size()==hw::internal::kHwSetup,
             "failed raster upload cannot publish a partial pair");
        AdmissionWork work;
        AdmissionMeasure measure(work);
        hw::ensure_source_raster_upload();
        need(source.source_raster_uploaded && work.buffer_upload_bytes()==bytes,
             "retry must upload both raster buffers");
        hw::ensure_source_raster_upload();
        need(work.buffer_upload_bytes()==bytes,"completed raster pair uploaded twice");
    }
    source.vertices.clear();
    source.setups.clear();
    source.raster_setup_bytes=0;
    source.source_raster_uploaded=false;
}

static WindowTarget scheduled_window_target(unsigned width,unsigned height) {
    // X11 needs both handles. Keep the opaque display identity across surface replacement.
    static unsigned char display;
    return {WindowTarget::X11,&display,1,nullptr,width,height};
}

void scheduled_picture_pixels() {
    using namespace ::at1::display_resources;
    const auto target=scheduled_window_target(80,60);
    ::ps2::os::set_env("PS2_PRESENT_MODE","mailbox");
    need(prepare_surface(target) && attach_surface(target),"attach synthetic WSI to the Vulkan renderer");
    need(::ps2::window_present_mode()==0,"FIFO-only startup must expose Auto");
    need(!::ps2::configure_window_video(80,60,100,1,0) && ::ps2::window_present_mode()==1,
         "accept explicit FIFO even if the physical mode stays unchanged");
    need(::ps2::configure_window_video(80,60,100,2,0) && ::ps2::window_present_mode()==1,
         "reject an unavailable boot preference on live Apply without overwriting FIFO");
    start_presentation(nullptr,nullptr);
    source_raster_upload_retry();
    const std::uint32_t white=0xffffffff;
    for (auto buffer:{g_overlay.pixels,g_overlay.rect}) {
        set_overlay(&white,1,1,0,0);
        need(g_overlay.on && buffer,"initialize overlay resources");
        rejected_upload=buffer;
        set_overlay(&white,1,1,1,1);
        rejected_upload=nullptr;
        need(!g_overlay.on,"failed overlay upload left stale content enabled");
        set_overlay(&white,1,1,1,1);
        need(g_overlay.on && g_overlay.x==1 && g_overlay.y==1,"overlay retry did not publish");
    }
    set_overlay(nullptr,0,0,0,0);
    host_presentation::boundary.configure(0);
    Owner owner;
    const auto pages=owner.initialize(0xaca000,1,{640,448,ColorFormat::rgb8,DepthFormat::unsigned16},{640,448,true,false});
    const auto picture=[&](unsigned color,std::int64_t time) {
        publish_display(owner.turn(0,{true,0x80000000u,0},true));
        auto pixels=std::make_shared<const std::vector<std::uint32_t>>(640*448,color);
        upload_surface_pixels(pages->colors[0].value,640,448,std::move(pixels),false,{});
        const auto limit=PresentationClock::now()+std::chrono::seconds(5);
        while (PresentationClock::now()<limit) {
            // A zero source token identifies an untracked redraw in the host.
            if (publish_source_until({pages->colors[0].value,640,448},{0,1,time},0,
                    ::at1::camera::classic_aspect,{},{},PresentationClock::now()+std::chrono::milliseconds(5))
                ==SourceProgress::complete) return;
            std::this_thread::yield();
        }
        throw std::runtime_error("source could not publish during the scheduled image recording");
    };
    const auto present=[] {
        const auto limit=PresentationClock::now()+std::chrono::seconds(5);
        while (PresentationClock::now()<limit) {
            if (present_scheduled_picture()==PictureAdmission::admitted) return;
            std::this_thread::yield();
        }
        throw std::runtime_error("no scheduled picture admitted");
    };
    const auto check=[](unsigned w,unsigned h,unsigned color) {
        surface_worker->wait();
        collect_display();
        std::vector<unsigned> rgba;
        need(at1VkTextureGetWidth(scheduled_drawable)==w && at1VkTextureGetHeight(scheduled_drawable)==h &&
             read_native_surface_pixels(scheduled_drawable,w,h,At1VkTextureAspect_All,rgba),"read the actual drawable");
        for (std::size_t i=0;i<rgba.size();++i) if ((rgba[i]&0xffffffu)!=color) {
            std::fprintf(stderr,"%ux%u pixel %zu,%zu expected %06x, got %08x (center %08x)\n",
                w,h,i%w,i/w,color,rgba[i],rgba[rgba.size()/2+w/2]);
            throw std::runtime_error("completed drawable changed across the handoff");
        }
    };
    picture(0x800000ff,0);
    // Keep the cap closed while WSI blocks. Only a ready drawable may
    // constrain the ordered source slice to the remaining cap budget.
    host_presentation::boundary.configure(1);
    need(host_presentation::boundary.begin(PresentationClock::now()+std::chrono::seconds(30)),
         "arm a future presentation deadline");
    hold_scheduled_acquire.store(true);
    const auto waiting=present_scheduled_picture();
    hold_scheduled_acquire.store(false);
    hold_scheduled_acquire.notify_one();
    surface_worker->wait();
    need(waiting==PictureAdmission::pending && present_scheduled_picture()==PictureAdmission::deferred,
         "report a cap-limited turn only after drawable acquisition");
    // A cap-closed or optional visual turn must consume a failed WSI
    // receipt immediately, without touching selection or submission work.
    surface_worker->discard_acquisition();
    surface_worker->wait();
    struct AcquireCase { At1VkSurfaceGetCurrentTextureStatus status; bool resize; };
    for (const auto [status,resize]:{
             AcquireCase{At1VkSurfaceGetCurrentTextureStatus_Timeout,false},
             AcquireCase{At1VkSurfaceGetCurrentTextureStatus_Occluded,false},
             AcquireCase{At1VkSurfaceGetCurrentTextureStatus_Outdated,false},
             AcquireCase{At1VkSurfaceGetCurrentTextureStatus_Outdated,true}}) {
        scheduled_acquire_status.store(status);
        need(present_scheduled_picture(false)==PictureAdmission::pending,"start a failed WSI acquisition on an optional turn");
        surface_worker->wait();
        const auto before=host_presentation::boundary.snapshot();
        const auto deadline=host_presentation::boundary.deadline();
        const auto generation=visual::output->source_generation();
        const auto renders=visual::rendered;
        const auto submits=g_submits;
        // A settings change can race the receipt. Recovery must not swallow
        // the failed acquisition or count it a second time on the next turn.
        if (resize) {
            ps2::resize_window(96,72);
            ps2::resize_window(80,60);
            need(surface_recovery_pending(),"resize did not queue swapchain recovery");
        }
        need(!surface_worker->drawable_ready() && !scene_requested(),"failure is not a drawable-ready source demand");
        need(present_scheduled_picture(false)==PictureAdmission::rejected,"consume returned failure before visual admission");
        const auto after=host_presentation::boundary.snapshot();
        need(after.failed==before.failed+1 && after.presents==before.presents && after.capped==before.capped &&
             host_presentation::boundary.deadline()==deadline && visual::rendered==renders && g_submits==submits &&
             visual::output->source_generation()==generation && !g_present_inflight.load() &&
             surface_worker->can_update() && !surface_worker->drawable_ready(),
             "failure spent no cap, credit, scene or drawable ownership");
        const bool outdated=status==At1VkSurfaceGetCurrentTextureStatus_Outdated;
        need(surface_recovery_pending()==outdated,"only an outdated generation requires recreation in this sample");
        if (outdated) {
            need(present_scheduled_picture(false)==PictureAdmission::pending,"service recovery before admission");
            surface_worker->wait();
            need(!surface_recovery_pending() && host_presentation::boundary.snapshot().failed==after.failed,
                 "scheduled recovery consumed while cap is closed");
        }
    }
    scheduled_acquire_status.store(At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal);
    host_presentation::boundary.configure(0);
    rejected_upload=g_blit_params;
    bool refused=false;
    try { present(); }
    catch (const std::runtime_error &error) {
        refused=std::string_view(error.what())=="native display buffer upload failed";
    }
    rejected_upload=nullptr;
    surface_worker->wait();
    need(refused && !post::g_blit_valid && !g_present_inflight.load() && surface_worker->can_update(),
         "failed uniform upload published a receipt or cached unwritten data");
    present();check(80,60,0xff);
    // The overlay begins exactly one pixel beyond the last valid column.
    // No corner pixel may survive on the actual drawable.
    set_overlay(&white,1,1,80,59);
    present();check(80,60,0xff);
    set_overlay(nullptr,0,0,0,0);
    sparse_visual_presentation();

    HeldVisualSubmit held;
    present();
    held.recording.acquire();
    ps2::resize_window(96,72);
    suspend_presentation();
    picture(0x8000ff00,16'666'667);
    held.release_recording.release();
    held.submitting.acquire();
    held.release_driver.release();
    surface_worker->wait();
    held.finish();
    check(80,60,0xff);

    set_visual_running(true);
    present();check(96,72,0xff00);
    // Hold the driver again at steady dimensions. A source upload fills the
    // other slot and the following publication selects its unchanged bank.
    HeldVisualSubmit full;
    present();
    full.recording.acquire();
    picture(0x8000ff00,25'000'000);
    need(post::g_state->outstanding()==2,"both existing submission slots are held");
    // Re-select the same pixels at a new EE time. A seal publishes the
    // original bank even when the driver cannot accept another submission.
    const scene_source::Frame next_source{0,1,33'333'334};
    const auto seal=publish_source_until({pages->colors[0].value,640,448},next_source,0,
        ::at1::camera::classic_aspect,{},{},PresentationClock::now()+std::chrono::milliseconds(30));
    need(seal==SourceProgress::complete && g_picture.publication.token==next_source.token &&
         g_picture.publication.time_ns==next_source.time_ns && post::g_state->outstanding()==2,
         "publish metadata with both credits held, without admitting a third GPU job");
    full.release_recording.release();
    full.submitting.acquire();
    full.release_driver.release();
    full.finish();
    check(96,72,0xff00);
    present();check(96,72,0xff00);
    reset_presentation();
    picture(0x80ff0000,50'000'001);present();check(96,72,0xff0000);
    request_surface_recovery(SurfaceRecovery::surface);
    present();check(96,72,0xff0000);
    need(scheduled_surfaces==2,"replace the retired native surface");
    // Suppressing optional visual recording must not suppress completion
    // collection or leave a stale claim on the last source recording credit.
    present();
    surface_worker->wait();
    need(present_scheduled_picture(false)==PictureAdmission::pending &&
         !g_present_inflight.load(std::memory_order_acquire),
         "deferred visual turn still collects the submitted picture");
    picture(0x8000ff00,66'666'668);
    submission_turns.cancel(SubmissionTurns::Work::source);
    submission_turns.cancel(SubmissionTurns::Work::visual);
    need(!submission_turns.admit(SubmissionTurns::Work::visual,0),"register denied visual waiter");
    need(present_scheduled_picture(false)==PictureAdmission::pending &&
         submission_turns.admit(SubmissionTurns::Work::source,1),
         "deferred visual turn releases the last recording credit");
    picture(0x800000ff,83'333'335);
    need(present_scheduled_picture(false)==PictureAdmission::pending,"defer another optional sample");
    present();check(96,72,0xff);
    // A deferred but already superseded output must not force a full-color
    // fork when the next authored writer touches its source bank.
    picture(0x8000ff00,100'000'002);
    wait_idle();
    const auto generation=visual::output->source_generation();
    need(generation && scheduled_picture_available(),"select an actual physical bank");
    const auto superseded=visual::superseded_source_colors;
    need(present_scheduled_picture(false,true)==PictureAdmission::pending &&
         g_picture.available && !scheduled_picture_available() &&
         visual::superseded_source_colors==superseded+1,
         "retire only the superseded visual selection, not its source identity");
    auto pixels=std::make_shared<const std::vector<std::uint32_t>>(640*448,0x80ff0000);
    upload_surface_pixels(pages->colors[0].value,640,448,std::move(pixels),false,{});
    need(hw::scene_read_color(pages->colors[0].value).generation==generation,
         "a bank with no remaining reader must not allocate a preserving color fork");
    need(publish_source_until({pages->colors[0].value,640,448},{0,1,116'666'669},0,
            ::at1::camera::classic_aspect,{},{},PresentationClock::time_point::max())==SourceProgress::complete,
         "publish the actual ordered successor after dropping the optional display selection");
    present();check(96,72,0xff0000);
    advance_blank_source(::at1::camera::classic_aspect);
    need(!g_picture.available && !visual::output->has_selection(),
         "a blank scanout retires its obsolete source color lease");
    stop_presentation();
    at1VkTextureRelease(std::exchange(scheduled_drawable,nullptr));
    std::puts("PASS scheduled source-to-drawable pixels across hold, resize, suspend, reset and surface replacement.");
}
}
