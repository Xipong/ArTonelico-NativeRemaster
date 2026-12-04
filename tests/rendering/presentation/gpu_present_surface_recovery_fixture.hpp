// Real presentation ownership and recovery with controlled native WSI results.
// Included after gpu_present_slow_fixture.hpp and the fake C ABI.
void verify_surface_recovery(const ps2::renderer::gpu::DisplaySource &src,
                             At1HalStatus failure,int mode) {
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    namespace ui=at1::window_ui;
    check(failure==At1HalStatus_Outdated || failure==At1HalStatus_SurfaceLost,
          "fixture requires a recoverable native present status");
    check(bool(mode)==post::enabled(),"fixture submission mode mismatch");
    fake::surface_owner=std::this_thread::get_id();
    fake::time_ns=0;
    hp::set_interpolation_hz(0);
    hp::source_edge.configure_motion(0,0);
    hp::boundary.configure(0);
    g_instance=reinterpret_cast<At1HalInstance>(31);
    g_device=reinterpret_cast<At1HalDevice>(33);
    g_surface_format=At1HalTextureFormat_BGRA8Unorm;
    fake::offered_surface_format=g_surface_format;
    g_present_mode=At1HalPresentMode_Fifo;
    g_frame_latency=3;
    g_surface_target={SurfaceTarget::X11,reinterpret_cast<void *>(34),35,nullptr,1280,720};
    g_blit_layout=fake::overlay_resource<At1HalDescriptorSetLayout>();
    g_window_layout=fake::overlay_resource<At1HalDescriptorSetLayout>();
    g_overlay.layout=fake::overlay_resource<At1HalDescriptorSetLayout>();
    const std::array canonical_layouts{g_blit_layout,g_window_layout,g_overlay.layout};
    for (const auto format:{At1HalTextureFormat_BGRA8Unorm,At1HalTextureFormat_RGBA8Unorm})
        g_surface_programs.push_back({format,
            fake::overlay_resource<At1HalRenderPipeline>(),
            fake::overlay_resource<At1HalRenderPipeline>(),
            fake::overlay_resource<At1HalRenderPipeline>()});
    check(select_surface_programs(),"fixture startup did not select its prepared surface programs");
    const auto pipeline_creations=fake::overlay_pipeline_creations;
    ui::publish_display({1280,720,1280,720,17});
    g_live_submissions.bind_queue();

    // Both the immediate source path and the retained source path must retire
    // a failed attempt once. A third Lost case changes attachment format while
    // retaining the exact HUD snapshot for its successful retry.
    const unsigned routes=failure==At1HalStatus_SurfaceLost ? 3u : 2u;
    for (unsigned route=0;route<routes;++route) {
        const bool scheduled=route!=0;
        const bool format_change=route==2;
        const std::uint64_t frame=1600+route;
        set_scheduled_presentation(scheduled);
        set_scheduled_surface_visible(true);
        check(!surface_recovery_pending(),"prior recovery was left pending");
        fake::acquire=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
        fake::present_status=failure;
        if (format_change) fake::offered_surface_format=At1HalTextureFormat_RGBA8Unorm;
        const auto configurations=fake::surface_configures;
        const auto creations=fake::surface_creates;
        const auto releases=fake::surface_releases;
        const auto acks=fake::events().size();
        const auto acquisitions=fake::acquisitions;
        const auto texture_releases=fake::texture_releases;
        const auto view_releases=fake::view_releases;
        const auto presents=fake::presents;
        auto layer=std::make_shared<WindowLayer>();
        layer->packet.space=ui::space();
        layer->packet.frame=frame;
        layer->packet.owner_epoch=77;
        layer->packet.layer=ui::Layer::modal;
        layer->packet.draws.resize(1);
        auto payload=std::make_shared<WindowLayer::Payload>();
        payload->group=reinterpret_cast<At1HalDescriptorSet>(83);
        layer->gpu=std::move(payload);
        check(g_window_pictures.stage(layer),"recovery HUD snapshot was not staged");
        hp::source_edge.defer(frame);
        check(hp::source_edge.release(frame),"recovery source was not eligible");
        fake::expected_window_frame=frame;
        fake::expected_window_receipt=false;
        fake::latest_ee_frame=frame+100; // completion must retain the submitted source

        if (scheduled) {
            check(present(src,published_frame(frame)),"scheduled recovery source was rejected");
            post::drain();
            check(fake::acquisitions==acquisitions && fake::events().size()==acks,
                  "scene submission acknowledged or acquired its source early");
        }
        {
            fake::PresentGate gate(post::enabled());
            if (scheduled) {
                const auto result=present_scheduled_picture(false,false);
                check(result==(post::enabled() ? PictureAdmission::pending : PictureAdmission::rejected),
                      "recoverable retained present returned a successful receipt");
            } else {
                check(present(src,published_frame(frame)),"recoverable source failure changed handled contract");
            }
            gate.inspect_and_release("recovery submit worker never reached present",[&] {
                check(fake::events().size()==acks && !ui::presented(frame,17,77),
                      "worker acknowledged source/HUD before its present completed");
                check(fake::surface_configures==configurations && fake::surface_creates==creations,
                      "submit worker started surface recovery while it owned the job");
            });
        }
        post::drain();
        fake::expect_ack(acks+1,frame,false);
        check(fake::window_ack_valid && !ui::presented(frame,17,77),
              "failed native present certified the source HUD");
        check(!g_present_inflight.load() && !fake::outstanding_image,
              "recoverable present retained acquisition or ACK ownership");
        check(fake::presents==presents+1 && fake::texture_releases==texture_releases+1 &&
              fake::view_releases==view_releases+1,
              "failed present did not release its exact image and view once");
        check(surface_recovery_pending() && fake::surface_configures==configurations &&
              fake::surface_creates==creations && fake::surface_releases==releases,
              "recovery was not deferred to the render owner");
        if (failure==At1HalStatus_SurfaceLost) {
            // A cancelled suboptimal acquisition must not downgrade an already
            // observed surface loss to swapchain-only reconfiguration.
            note_surface_acquire(At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal);
            check(g_surface_recovery.load()==SurfaceRecovery::surface,
                  "weaker recovery request erased a native surface loss");
        }
        const auto retained_hud=g_picture.window.layers[1];
        check(retained_hud==layer,"failed present replaced the exact retained HUD");
        fake::present_status=At1HalStatus_Success;
        fake::expected_window_frame=0;
        (void)present_again();
        post::drain();
        check(!surface_recovery_pending() && fake::surface_configures==configurations+1 &&
              fake::last_surface_configure_thread==fake::surface_owner,
              "retry did not configure the surface exactly once on the render owner");
        const auto recreated=unsigned(failure==At1HalStatus_SurfaceLost);
        check(fake::surface_creates==creations+recreated && fake::surface_releases==releases+recreated,
              "Lost/Outdated used the wrong native surface lifecycle");
        check(fake::events().size()==acks+1 && fake::events().back().frame==frame &&
              !fake::events().back().success,
              "successful retained retry revived an already failed source ACK");
        check(fake::presents==presents+2 && ui::presented(frame,17,77) &&
              g_picture.window.layers[1]==retained_hud,
              "retained retry did not display the same source and HUD snapshot");
        check(g_present_mode==At1HalPresentMode_Fifo && g_frame_latency==3,
              "surface recovery lost compatible live presentation settings");
        const auto &prepared=g_surface_programs[format_change ? 1u : 0u];
        check(g_surface_format==prepared.format && g_blit==prepared.blit &&
              g_window_pipeline==prepared.window && g_overlay.pipeline==prepared.overlay,
              "surface recovery did not select its prepared blit, HUD and overlay programs");
        check(std::array{g_blit_layout,g_window_layout,g_overlay.layout}==canonical_layouts &&
              fake::overlay_pipeline_creations==pipeline_creations,
              "surface recovery replaced descriptor owners or compiled a new program");
    }
    fake::surface_owner={};
    fake::expected_window_frame=0;
    set_scheduled_presentation(false);
    post::drain();
    std::printf("Vulkan surface recovery: PASS (status=%u mode=%d routes=%u; negative ACK, retained retry, owner-only recovery)\n",
                unsigned(failure),mode,routes);
}
