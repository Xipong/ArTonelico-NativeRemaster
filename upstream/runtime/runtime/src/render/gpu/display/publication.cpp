#include "state.hpp"
#include "scene_raster.hpp"
#include "at1_world_map_timing.hpp"

namespace ps2::renderer::gpu::detail {

bool authored_map_selection{};

static std::uint32_t g_scene_logical_w{};

static std::uint32_t g_scene_logical_h{};

static bool g_hardware_scene_wide=false;

static ::at1::camera::AspectRatio g_hardware_scene_aspect=::at1::camera::classic_aspect;

void native_scene_extent(std::uint32_t width,std::uint32_t height,
                         std::uint32_t logical_w,std::uint32_t logical_h,bool wide,
                         std::optional<::at1::camera::AspectRatio> aspect) {
    g_scene_logical_w=logical_w;
    g_scene_logical_h=logical_h;
    g_hardware_scene_wide=wide;
    g_hardware_scene_aspect=aspect.value_or(wide ? ::at1::camera::wide_aspect : ::at1::camera::classic_aspect);
    hw::scene_extent(width,height,logical_w,logical_h,wide,::at1::camera::x_scale(g_hardware_scene_aspect));
}

void stage_visual_publication() {
    if (!prepared_source || !prepared_source->layout) return;
    auto &source=*prepared_source;
    source.visual=hw::take_visual_scene(source.picture.frame,std::exchange(source.layout,0),
                                       source.picture.publication.time_ns,
                                       source.authored_only && !world_map_timing::interpolate_camera(world_map_timing::native_fields));
}

bool scene_audit_includes(std::uint64_t frame) {
    static const auto range = diagnostics::SourceFrameRange<4096>::parse(os::env("PS2_GPU_SCENE_AUDIT"), ',', 20);
    return range.includes(frame);
}

bool capture_scene_audit(std::uint64_t frame) {
    static std::uint64_t previous = 0;
    if (!scene_audit_includes(frame) || frame <= previous) return false;
    previous = frame;
    return true;
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void audit_scene(std::uint64_t frame,bool non_movie_source,
                        const native_video::BlitParams &blit,const hw::ScenePicture &scene,const native_video::Rect &rect) {
    const auto &d=scene.detail;
    std::fprintf(stderr, "[at1-scene-audit] frame=%llu route=native raster=%ux%u viewport=%ux%u fitted=%dx%d+%d,%d wide_source=%u detail=%x,%x,%x,%x,%x,%x reason=%s\n",
                 static_cast<unsigned long long>(frame),blit.source_width,blit.source_height,blit.target_width,blit.target_height,
                 rect.width,rect.height,rect.x,rect.y,unsigned(non_movie_source),d[0],d[1],d[2],d[3],d[4],d[5],scene.reason());
}

void finish_source_hud(const at1::hud_source::FrameRoster &hud,bool wide) {
    if (!initialized) return;
    // Admit the last pending native batch before matching its source proof.
    flush_all();
    hw::scene_finish_hud(hud,wide);
}

void update_scene_chart(::at1::camera::AspectRatio aspect,std::uint32_t logical_w,std::uint32_t logical_h) {
    const auto rect=native_video::fit(int(g_surface_width),int(g_surface_height),aspect);
    const auto extent=scene_raster_limits().bounded(native_video::scene_extent(rect.width,rect.height,g_render_percent));
    native_scene_extent(extent.width,extent.height,logical_w,logical_h,g_options.widescreen,aspect);
}

// Advance discrete UI and projection state even when there will be no
// scanout. Never acquire a color, seal a texture or publish a visual clock here.
bool advance_unshown_source(scene_source::Frame source,::at1::camera::AspectRatio next_aspect) {
    // An authenticated encounter base is an input to the next picture.
    // Let the normal seal own its lease, including across asynchronous retries.
    const auto &base=encounter::retirements;
    if(prepared_source || (base.frame==source.token && base.count>=2 && base.count<=3))return false;
    if(!initialized)return true;
    g_window_pictures.seal(source.token);
    encounter::retirements.take(source.token);
    g_pending_encounter_base={};
    if(g_hardware_scene_aspect!=next_aspect) {
        flush_all();
        update_scene_chart(next_aspect,g_scene_logical_w,g_scene_logical_h);
    }
    return true;
}

bool can_defer_writer(scene_source::Frame source,::at1::camera::AspectRatio next_aspect) {
    // A changed projection or an encounter transition can consume work from
    // both banks while preparing the source. Keep its original boundary.
    const auto &base=encounter::retirements;
    return initialized && !prepared_source && g_hardware_scene_aspect==next_aspect &&
        g_scene_logical_w==640 && g_scene_logical_h==448 && base.frame!=source.token;
}

void advance_blank_source(::at1::camera::AspectRatio next_aspect) {
    // No source image exists for this marker. Retire the older pending receipt
    // before acknowledging the blank source; it cannot re-admit stale UI.
    if (g_picture.available) {
        suspend_presentation();
        if (visual::output) visual::output->discard_selection();
        g_picture.available=false;
    }
    if (!initialized || g_hardware_scene_aspect == next_aspect) return;
    // Finish preceding work in its old chart even if a blank scanout has no
    // picture to seal. The next source must agree with the EE producer.
    flush_all();
    update_scene_chart(next_aspect,g_scene_logical_w,g_scene_logical_h);
}

void seal_pc_scene(PreparedSource &next,const DisplaySource &src,native_video::Rect rect,
                   native_video::BlitParams &blit,std::uint64_t source_frame,bool non_movie_source,
                   ::at1::camera::AspectRatio next_aspect) {
    const bool audit=capture_scene_audit(source_frame);
    const auto fail=[&](const char *reason,const hw::ScenePicture &scene={}) {
        char detail[448];
        std::snprintf(detail,sizeof detail,
            "Native source publication: %s (frame=%llu color=%llu source=%ux%u owner=%llu logical=%ux%u "
            "scene=%ux%u drawable=%ux%u image_limit=%u buffer_limit=%llu)",
            reason,static_cast<unsigned long long>(source_frame),static_cast<unsigned long long>(src.native_color),src.width,src.height,
            static_cast<unsigned long long>(scene.generation),scene.owner_width,scene.owner_height,scene.width,scene.height,
            g_surface_width,g_surface_height,g_video_limits.maxTextureDimension2D,
            static_cast<unsigned long long>(std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize)));
        throw std::logic_error(detail);
    };
    if (!initialized) fail("native scene recorder is unavailable");
    if (!src.native_color) fail("scanout has no source color identity");
    // The wide aspect classifier is inactive in classic mode. A non-movie
    // classic scanout can still display a fully witnessed menu roster.
    const bool classic=!g_options.widescreen;
    const auto scene=hw::scene_picture({src.native_color,src.width,src.height,source_frame,
        classic && src.projected_scene,classic && !src.movie_observed},non_movie_source,audit);
    if (!scene.selected()) fail(scene.reason(),scene);
    if (const auto error=scene_extent_error({scene.width,scene.height})) fail(error,scene);
    if (!g_blit_layout) fail("presentation descriptor layout is unavailable",scene);
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    auto owned=hw::scene_seal_texture();
    next.picture.side_balloon=owned.dialogue;
    next.picture.pointer_geometry=owned.geometry;
    next.texture=std::move(owned);
    // The sealed bank keeps the chart in which it was produced.
    next.layout=ps2::renderer::authored_scene::layout.load(std::memory_order_acquire);
    blit.source_width=scene.width;blit.source_height=scene.height;
    if (audit) audit_scene(source_frame,non_movie_source,blit,scene,rect);
    update_scene_chart(next_aspect,src.width,src.height);
}

void prepare_source(PreparedSource &next,const DisplaySource &src,scene_source::Frame publication,
                    int aspect_override,::at1::camera::AspectRatio next_scene_aspect,
                    const visual_state::CameraFrame &cameras) {
    next.authored_only=src.authored_only;
    auto &picture=next.picture;
    const auto frame=std::uint64_t(publication.token);
    const auto source=native_pointer_source(publication.epoch,publication.token);
    const bool same_picture=g_picture.available && source && g_picture.pointer_source==source;
    flush_all();
    const auto encounter_retired=same_picture ? encounter::Retirement{} : encounter::retirements.take(frame);
    const auto encounter_field=encounter_retired.count>=2 && encounter_retired.count<=3
        ? hw::scene_encounter_field(encounter_retired.target.color_resource) : 0;
    const bool requested_wide = aspect_override < 0 ? g_options.widescreen : aspect_override != 0;
    // The current scene was already recorded in this chart. Resizes fit it
    // without changing its projection; only the next scene takes the new chart.
    const auto world_aspect = g_hardware_scene_wide ? g_hardware_scene_aspect : ::at1::camera::wide_aspect;
    const auto source_aspect = requested_wide ? world_aspect : ::at1::camera::classic_aspect;
    auto rect = native_video::fit(int(g_surface_width), int(g_surface_height), source_aspect);
    native_video::BlitParams blit{src.width * g_scale, src.height * g_scale,
                                  static_cast<std::uint32_t>(rect.width), static_cast<std::uint32_t>(rect.height),
                                  native_video::presentation_options(ps2::video_options(), g_render_percent != 0)};
    picture.aspect=source_aspect;
    seal_pc_scene(next,src,rect,blit,frame,aspect_override==1,next_scene_aspect);
    const bool widescreen=requested_wide;
    picture.source_viewport_matches=!widescreen || picture.aspect==::at1::camera::requested_aspect();
    picture.available=true;
    picture.frame=frame;
    picture.scanout_color=src.native_color;
    picture.pointer_source=source;
    picture.battle=src.battle;
    picture.publication=publication;
    picture.cameras=cameras;
    if (same_picture) picture.window=g_picture.window;
    g_window_pictures.seal(frame);
    if (!same_picture) {
        const auto display=at1::window_ui::display();
        picture.window={display,g_window_pictures.shown(display),{}};
        if (picture.source_viewport_matches && !src.movie_observed && !picture.side_balloon && !picture.window.layers[1])
            picture.window.marker=src.marker;
        const auto &hud=picture.window.layers[0];
        const auto epoch=at1::hud_source::epoch.load(std::memory_order_acquire);
        const encounter::Source field{
            frame,native_pointer_source_timeline(source),epoch,next.texture.encounter_field,
            display,{rect.x,rect.y,int(blit.target_width),int(blit.target_height)},{src.native_color},
            picture.source_viewport_matches && !src.movie_observed &&
                g_overlay.visible_rect({g_surface_width,g_surface_height}).empty() &&
                !picture.window.layers[1] && !picture.side_balloon};
        auto preceding=std::exchange(g_pending_encounter_base,{});
        if (preceding.source.applies(field,hud && hud->packet.encounter_base_draws) &&
            (!hud || hud->packet.owner_epoch==epoch))
            picture.window.encounter_base=std::move(preceding.layer);
        if (hud && encounter_field && encounter_field==field.field)
            if (const auto lease=encounter::issue(field,encounter_retired,hud->packet); lease.valid())
                g_pending_encounter_base={lease,hud};
    }
    if (!same_picture && scene_audit_includes(frame)) {
        const auto &hud=picture.window.layers[0];
        std::fprintf(stderr,"[at1-native-hud-seal] frame=%llu scanout=%llu scene=%u wide=%u hud_frame=%llu hud_epoch=%llu encounter_frame=%llu\n",
            static_cast<unsigned long long>(frame),static_cast<unsigned long long>(src.native_color),
            1u,unsigned(widescreen),
            static_cast<unsigned long long>(hud?hud->packet.frame:0),
            static_cast<unsigned long long>(hud?hud->packet.owner_epoch:0),
            static_cast<unsigned long long>(picture.window.encounter_base?picture.window.encounter_base->packet.frame:0));
    }
    picture.widescreen=widescreen;
    picture.blit=blit;
}

SourceProgress publish_source_until(const DisplaySource &src,scene_source::Frame publication,int aspect_override,
                          ::at1::camera::AspectRatio next_scene_aspect,const visual_state::CameraFrame &cameras,
                          const session_timing::SourceReceipt &timing, PresentationClock::time_point deadline) {
    require_live_device();
    if (!prepared_source) {
        // Build the next source-owned tape while the previous command list
        // finishes on the submit worker. This private seal becomes visible
        // only after submit_until admits its ordered resource dependencies.
        prepare_source(prepared_source.emplace(),src,publication,aspect_override,next_scene_aspect,cameras);
        prepared_source->picture.timing=timing;
    }
    if (auto progress=submit_until(deadline); progress!=SourceProgress::complete)return progress;
    auto &next=*prepared_source;
    const auto source=next.picture.pointer_source;
    const bool same_picture=g_picture.available && source && g_picture.pointer_source==source;
    if (!same_picture) {
        g_present_capture.discard(g_picture.capture_frame,"source replaced before capture");
        retire_pending_picture(publication.token);
    }
    authored_map_selection=next.authored_only;
    g_picture=std::move(next.picture);
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::source_scene,
            {scene_trace::ns(publication.time_ns),g_picture.scanout_color,
             next.visual ? next.visual->picture : 0,next.visual ? next.visual->layout : 0,
             next.visual ? next.visual->continuity : 0,next.visual && next.visual->target ? next.visual->target->generation() : 0,
             scene_trace::ns(next.visual ? next.visual->fixed_sample_ns.value_or(-1) : -1),
             next.visual && next.visual->source_pixels_current});
    auto &source_image=next.texture;
    if (!visual::output)visual::output=std::make_unique<VisualSceneOutput>(g_device,LiveSubmissions::limit);
    visual::output->publish({source_image.color,std::move(source_image.owner),source_image.generation,
        source_image.color_serial,source_image.requires_visual_scene},std::move(next.visual));
    if (!visual::output->scene() && visual::output->has_source())hw::scene_close_visual_roster(publication.time_ns);
    prepared_source.reset();
    g_picture.capture_frame=g_present_capture.armed() ? publication.token : 0;
    if (g_picture.capture_frame) g_present_capture.observe_source(g_picture.capture_frame);
    if (g_present_capture.requested(g_picture.capture_frame))
        g_picture.capture_deadline=host_presentation::Clock::now()+std::chrono::seconds(2);
    visual::clock.publish(publication.epoch,publication.time_ns,publication.host_time_ns,publication.period_ns);
    if(scene_trace::observing()) {
        const auto &output=*visual::output;
        scene_trace::graphics(scene_trace::Stage::published,
            {scene_trace::ns(publication.time_ns),src.native_color,output.source_generation(),output.source_color_serial(),
             scene_trace::ns(output.fixed_time().value_or(-1)),output.has_source(),bool(output.scene())});
    }
    if (!same_picture) g_pending_present_source.store(source);
    return SourceProgress::complete;
}

} // namespace ps2::renderer::gpu
