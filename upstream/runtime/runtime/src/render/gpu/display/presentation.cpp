#include "presentation.hpp"

namespace ps2::renderer::gpu::detail {

std::atomic<std::uint64_t> g_pending_present_source{0};

std::atomic<std::uint64_t> g_inflight_present_source{0};

std::atomic<bool> g_present_inflight{false};

void retire_pending_picture(std::uint64_t replacing ) {
    if (const auto source = g_pending_present_source.exchange(0)) {
        if (tail_trace::defer_slow_steps()) {
            const auto now=tail_trace::Clock::now();
            tail_trace::slow_journal().add("source-retire","retained",native_pointer_source_frame(source),replacing,0,now,now);
        }
        native_pointer_presented(source, false);
    }
}

// All metadata belongs to the submitted image. Ingest may replace g_picture
// several times before WSI returns the result of this particular submission.

void acknowledge_present(const DisplayReceipt &image, bool success, const SurfaceWorker::Completion &completion) {
    if (!g_present_inflight.exchange(false)) return; // terminal loss and completion cannot both retire it
    const auto source=g_inflight_present_source.exchange(0);
    const bool shown=success && !completion.retired;
    if (const auto visible=image.visible; shown && visible) {
        desktop_input::pointer_bridge().shown_scene(
            native_pointer_source_timeline(visible),native_pointer_source_frame(visible),
            image.camera,image.viewport_matches ? image.geometry : desktop_input::GeometryReceipt{},1);
        // A tracked source publishes its image together with its ACK below.
        if (!image.ack_source) session_timing::session.image_visible(image.timing,completion.returned);
    }
    const auto scanout=native_pointer_source_frame(source);
    // A successful native Present still counts after suspension. Its revoked
    // source cannot produce a second ACK or publish stale image provenance.
    host_presentation::completed(success,shown ? scanout : 0,completion.returned);
    at1::window_ui::commit_presented(image.window,shown);
    auto side=image.side;
    if (!side.shown_at(scanout)) side={};
    if (source) native_pointer_presented(source,shown,image.viewport_matches,image.geometry);
    if (image.ack_source) session_timing::session.acknowledged(image.timing,shown,completion.returned);
    if (shown && source) hitch_history::observe(hitch_history::Counter::original_ack, scanout);
    if (shown && source && image.viewport_matches && side && tail_trace::includes(scanout)) {
        std::fprintf(stderr,"[dialogue-side-present] timeline=%llu source=%llu paint=%llu generation=%llu slot=%x serial=%llu dx=%d x_scale=%.8f\n",
            static_cast<unsigned long long>(native_pointer_source_timeline(source)),
            static_cast<unsigned long long>(scanout),static_cast<unsigned long long>(side.source),
            static_cast<unsigned long long>(side.generation),unsigned(side.slot),
            static_cast<unsigned long long>(side.serial),side.dx,double(side.x_scale));
    }
}

void fail_lost_presentation() {
    desktop_input::pointer_bridge().forget_scene();
    if (g_present_inflight.exchange(false)) {
        const auto source = g_inflight_present_source.exchange(0);
        host_presentation::completed(false);
        if (source) native_pointer_presented(source, false);
    }
    retire_pending_picture();
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu::detail::visual {

host_presentation::VisualClock clock;

ps2::visual_state::SceneSampler scene_sampler;

std::optional<std::int64_t> fixed_scene_time;

std::uint64_t rendered{};

std::uint64_t shown{};

std::uint64_t reused_scene{};

Fence completed() {
    return {g_live_submissions.epoch,at1VkDeviceGetCompletedSubmissionIndex(g_device)};
}

void reset() {
    if (output) output->reset();
    fixed_scene_time.reset();
    clock.reset();
    scene_sampler.reset();
}

void publish(std::optional<hw::VisualPublication> publication) {
    auto &source=g_scene_texture.texture;
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::source_scene,
            {scene_trace::ns(g_picture.publication.time_ns),g_picture.scanout_color,
             publication ? publication->picture : 0,publication ? publication->layout : 0,
             publication ? publication->continuity : 0,publication && publication->target ? publication->target->generation() : 0,
             scene_trace::ns(publication ? publication->fixed_sample_ns.value_or(-1) : -1),
             publication && publication->source_pixels_current});
    const bool physical_only=!publication || !publication->scene;
    if (!physical_only) {
        if (!output) output=std::make_unique<VisualSceneOutput>(g_device,LiveSubmissions::limit);
        fixed_scene_time=publication->fixed_sample_ns;
        g_scene_texture.content=publication->source_content;
        const bool present_source=publication->can_present_source();
        output->publish(std::move(publication->scene),publication->target);
        // Continuous output may borrow physical pixels only if the retained
        // recording matches the same requested visual sample.
        if (!present_source)
            g_scene_texture.source_recording=std::move(publication->source_recording);
        if ((!present_source && !g_scene_texture.source_recording) ||
            publication->target->color()!=source.color || publication->target->generation()!=source.generation) {
            g_scene_texture.source_recording.reset();
            source.owner.reset();
            g_scene_texture.group.reset();
            return;
        }
    } else {
        if (publication) {
            if (!publication->source_pixels_current || !publication->target || !source.owner ||
                publication->target->color()!=source.color ||
                publication->target->generation()!=source.generation)
                throw std::runtime_error("Native physical surface publication does not match the selected image");
        } else if (source.requires_visual_scene) {
            throw std::runtime_error("native world surface has no visual owner publication");
        }
        fixed_scene_time.reset();
        if (output) output->reset();
    }
    // Only the discrete/materialized path needs this binding. The previous
    // complete publication may have handed its compatible group to us.
    if (!g_scene_texture.group) {
        g_scene_texture.group.reset(make_blit_group(source.color));
        if (!g_scene_texture.group) throw std::runtime_error("cannot sample sealed native surface");
    }
    if (physical_only && source.owner && source.color && source.generation)
        hw::scene_close_visual_roster(g_picture.publication.time_ns);
}

} // namespace ps2::renderer::gpu::detail::visual

namespace ps2::renderer::gpu::detail {

void collect_display() {
    if (!surface_worker) return;
    const auto result=surface_worker->take_completion();
    // No other visual turn can reuse this output or acquire another drawable
    // until its WSI receipt is collected. FIFO may replace the selected scene.
    if (!display_receipt.index && g_present_inflight.load(std::memory_order_acquire)) {
        if (const auto index=surface_worker->admission()) {
            display_receipt.index=index;
            g_window_payload_pool.submitted(index);
            if (display_receipt.recording.slot)
                visual::output->submitted(display_receipt.recording,{g_live_submissions.epoch,index});
            display_receipt.recording={};
        }
    }
    if (!result) return;
    auto image=std::exchange(display_receipt,{});
    image.submitted=result->submitted;
    const auto frame=native_pointer_source_frame(image.visible);
    const bool shown=require_presented(result->status,"visual",frame);
    const scene_trace::Scope trace_scope(frame,image.epoch,image.output);
    if(scene_trace::observing()) {
        const auto ns=[](auto value) {
            return scene_trace::ns(std::chrono::duration_cast<std::chrono::nanoseconds>(value.time_since_epoch()).count());
        };
        scene_trace::graphics(scene_trace::Stage::present,
            {image.index,ns(image.submitted),ns(result->returned),unsigned(result->status),shown,result->retired});
    }
    if(auto *journal=host_presentation::visual_journal()) {
        const auto ns=[](auto value) {return std::chrono::duration_cast<std::chrono::nanoseconds>(value.time_since_epoch()).count();};
        host_presentation::VisualSample sample{image.output,frame,image.epoch,image.content,image.index,image.game_ns,
            ns(image.begin),ns(image.submitted),ns(result->returned),shown,image.thread_cpu_ns,result->native_record_cpu_ns};
        sample.shown_source(result->retired, native_pointer_source_timeline(image.visible),
                            image.timing.frame, image.timing.epoch, ns(image.timing.ready));
        journal->push(sample);
    }
    acknowledge_present(image,shown,*result);
    if (shown) {
        ++visual::shown;
        session_timing::session.visual_presented(image.output,image.epoch,image.content,image.submitted,result->returned);
    }
    if (g_present_capture.pending()) g_present_capture.complete(g_device,image.index,shown);
}

void drain_surface() {
    if (!surface_worker) return;
    surface_worker->wait();
    collect_display();
    surface_worker->discard_acquisition();
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void suspend_presentation() {
    submission_turns.cancel(SubmissionTurns::Work::visual);
    if (surface_worker) surface_worker->retire_receipt();
    if (const auto source=g_inflight_present_source.exchange(0)) native_pointer_presented(source,false);
    desktop_input::pointer_bridge().forget_scene();
    at1::window_ui::reset_presented();
    g_present_capture.discard(g_picture.capture_frame,"presentation suspended");
    g_picture.capture_deadline={};
    retire_pending_picture();
    visual::clock.running(false);
    collect_display();
}

void reset_presentation() {
    submission_turns={};
    if(source_stage!=SourceStage::unprepared)submit();
    suspend_presentation();
    post::drain();
    collect_display();
    visual::reset();
    g_picture={};
    g_scene_texture={};
    prepared_source.reset();
    g_window_pictures.reset();
    g_window_payload_pool.clear();
    g_hud_builder.reset();
    g_pending_encounter_base={};
    encounter::retirements={};
    if (g_pc_scene) hw::scene_reset();
}

void start_presentation(void (*wake_render)(), void (*dispatch_sent_messages)()) {
    if (surface_worker) stop_presentation();
    reset_presentation();
    hw::scene_visual_reset();
    visual_uploads=std::make_unique<::at1::vulkan::UploadStream>(g_device);
    post::render_wake=wake_render;
    surface_worker=std::make_unique<SurfaceWorker>(wake_render,dispatch_sent_messages);
}

void stop_presentation() {
    drain_surface();
    collect_surface_replacement();
    post::drain();
    surface_worker.reset();
    visual_uploads.reset();
    post::render_wake=nullptr;
    g_present_capture.discard_all("presentation stopped");
}

void set_visual_running(bool running) { visual::clock.running(running); }

bool scheduled_picture_available() {
    return surface_worker && g_picture.available && has_surface() && g_surface_width && g_surface_height &&
        !g_device_lost.load(std::memory_order_acquire);
}

bool waiting_for_surface() { return surface_worker && surface_worker->busy(); }

bool capture_source_pending() {
    // No work, waits or clock reads in ordinary play. A selected source owns
    // its immutable display fields until its normal deadline succeeds, or the
    // bounded diagnostic hold is cancelled. The host continues polling while
    // the native queue pauses; this is never a wait inside source ingest.
    if (!surface_worker || !g_picture.available ||
        g_picture.capture_deadline == host_presentation::Clock::time_point{} ||
        g_device_lost.load(std::memory_order_acquire)) return false;
    collect_display();
    if (!has_surface() || !g_surface_width || !g_surface_height)
        g_present_capture.discard(g_picture.capture_frame, "drawable unavailable");
    else if (host_presentation::Clock::now() >= g_picture.capture_deadline)
        g_present_capture.discard(g_picture.capture_frame, "presentation deadline timed out");
    if (g_present_capture.requested(g_picture.capture_frame)) return true;
    g_picture.capture_deadline = {};
    return false;
}

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

native_video::BlitParams retained_blit_params(const RetainedPicture &picture,At1VkTexture drawable) {
    const auto rect=native_video::fit(int(at1VkTextureGetWidth(drawable)),int(at1VkTextureGetHeight(drawable)),picture.aspect);
    auto params=picture.blit;
    params.target_width=static_cast<std::uint32_t>(rect.width);
    params.target_height=static_cast<std::uint32_t>(rect.height);
    params.options=native_video::presentation_options(ps2::video_options(),g_render_percent!=0);
    return params;
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

PictureAdmission present_scheduled_picture() {
    require_live_device();
    collect_display();
    collect_surface_replacement();
    if (surface_worker && surface_recovery_pending()) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        configure_surface();
        return PictureAdmission::pending;
    }
    if (!scheduled_picture_available()) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        return PictureAdmission::no_work;
    }
    if (g_present_inflight.load(std::memory_order_acquire)) return PictureAdmission::pending;
    surface_worker->acquire(g_surface);
    if (!host_presentation::boundary.ready()) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        return PictureAdmission::deferred;
    }
    if (surface_worker->busy() || !can_record(SubmissionTurns::Work::visual))
        return PictureAdmission::pending;
    const bool exact_time=g_present_capture.requested(g_picture.capture_frame);
    auto scene=visual::output ? visual::output->scene() : nullptr;
    VisualSceneOutput::Slot *slot=nullptr;
    // A static scene whose source reader already forced the raster keeps its
    // color lease. Present those exact pixels with the ordinary window layers.
    if (scene && (!g_scene_texture.texture.owner || g_scene_texture.source_recording)) {
        if (!visual::clock.available()) return PictureAdmission::pending;
        slot=visual::output->prepare(visual::completed(),make_blit_group);
        if (!slot) {
            const auto submitted=post::try_idle() ? g_live_submissions.last :
                post::g_state->previous_fence.load(std::memory_order_acquire);
            const auto complete=at1VkDeviceObserveCompletedPrefix(g_device,submitted);
            require_live_device();
            slot=visual::output->prepare({g_live_submissions.epoch,complete},make_blit_group);
            if (!slot) return PictureAdmission::pending;
        }
    }
    const auto acquisition=surface_worker->take_image();
    if (!acquisition) return PictureAdmission::pending;
    const auto drawable=acquisition->image;
    require_live_device();
    note_acquire(drawable.status,
        std::chrono::duration<double,std::milli>(acquisition->elapsed).count());
    if (!drawable.texture || (drawable.status!=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal &&
                              drawable.status!=At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal)) {
        if (drawable.texture) surface_worker->discard(drawable.texture);
        host_presentation::completed(false);
        return PictureAdmission::rejected;
    }
    if (!host_presentation::boundary.begin()) {
        surface_worker->discard(drawable.texture);
        return PictureAdmission::deferred;
    }
    // Sample after drawable acquisition so a blocking FIFO wait never makes
    // the camera/pose older before recording starts. There is one sampled
    // game time for the complete image, including all skeleton joints.
    const scene_trace::Scope trace_scope(g_picture.frame,g_picture.publication.epoch,visual::rendered+1);
    const auto previous_sample=visual::clock.last_sample_ns();
    const auto sample_host=PresentationClock::now();
    const auto sample=visual::clock.sample(sample_host,!exact_time);
    const auto scene_time=visual::fixed_scene_time.value_or(sample.time_ns);
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::clock,{scene_trace::ns(previous_sample),scene_trace::ns(sample.time_ns),
            scene_trace::ns(scene_time),scene_trace::ns(g_picture.publication.time_ns),
            scene_trace::ns(std::chrono::duration_cast<std::chrono::nanoseconds>(sample_host.time_since_epoch()).count()),
            bool(visual::fixed_scene_time),exact_time});
    // The reuse check and final recording observe the same sealed owners.
    // A fixed physical surface supplies its own authored camera bindings.
    ps2::visual_state::SceneSampleScope sample_scope(&visual::scene_sampler,true,
        visual::fixed_scene_time ? std::span<const visual_state::CameraBinding>{} : g_picture.cameras.view(),
        {},scene_time,visual::fixed_scene_time ? visual_state::SceneHistory::authored :
                                              visual_state::SceneHistory::visual);
    const auto encode_begin=PresentationClock::now();
    const double cpu_begin_ms=host_presentation::visual_journal() ? hitch::thread_cpu_ms() : 0.;
    const bool allow_reuse=!exact_time && !g_present_capture.armed() && !tail_trace::range().first;
    const auto source_sample=allow_reuse && scene && g_scene_texture.source_recording
        ? scene->reuse_recording(*scene,*g_scene_texture.source_recording,scene_time) : std::nullopt;
    if (source_sample) slot=nullptr;
    const auto reused=slot && allow_reuse ? visual::output->reuse(visual::completed(),scene_time) : std::nullopt;
    if (reused) slot=reused->slot;
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1VkEncoder>,void(*)(At1VkEncoder)>;
    Encoder image_encoder(at1VkBeginDeferredEncoding(g_device),draw_trace::release);
    if (!image_encoder || !at1VkEncoderSealPendingUploads(image_encoder.get()))
        throw std::runtime_error("cannot capture visual recording dependencies");
    if (pass_timing_enabled())
        at1VkEncoderInsertDebugMarker(image_encoder.get(),view("at1-timing:visual-picture"));
    auto uploads=visual_uploads->record(image_encoder.get());
    const auto group=slot ? slot->group : g_scene_texture.group.get();
    if (!group) throw std::runtime_error("visual presentation has no sampled image");
    if (slot && !reused)
        visual::output->record(*slot,visual::completed(),scene_time,image_encoder.get(),
            allow_reuse);
    const auto params=retained_blit_params(g_picture,drawable.texture);
    post::write_picture_uniform(params);
    const auto painted=source_sample ? *source_sample : reused ? reused->sample : slot ? scene->recorded_sample(*slot->target,scene_time) :
        ::at1::vulkan_scene::VisualReuse{g_scene_texture.content,{}};
    auto content=painted.content;
    const auto bounds=slot ? visual::output->black_content_bounds(*slot,bool(reused),params.source_width,params.source_height) : std::nullopt;
    if(slot && !reused) {
        slot->base_paint_serial=slot->paint_serial;
        slot->paint_serial=visual::rendered+1;
        slot->changed_pixels=scene->changed_bounds(*slot->target);
    }
    const auto receipts=encode_picture(image_encoder.get(),drawable.texture,g_picture,params,group,content,bounds,slot);
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::output,
            {scene_trace::ns(slot || source_sample || visual::fixed_scene_time ? scene_time : -1),g_picture.scanout_color,
             slot ? slot->target->generation() : g_scene_texture.texture.generation,slot ? slot->paint_serial : 0,
             slot ? slot->base_paint_serial : 0,painted.content,content,bool(reused || source_sample),bool(source_sample),
             g_scene_texture.texture.color_serial});
    uploads.seal();
    const auto pending=g_pending_present_source.exchange(0);
    desktop_input::VisualCamera camera;
    if (const auto &sampled=painted.camera)
        camera={sampled->identity,sampled->generation,sampled->source_sample,sampled->world_to_screen,sampled->x_scale};
    g_inflight_present_source.store(pending);
    g_present_inflight.store(true);
    surface_worker->begin_submission(g_surface,drawable.texture);
    post::submit_visual(image_encoder.release(),g_picture.frame,
        {visual::rendered+1,sample.epoch,sample.time_ns,encode_begin,bool(reused || source_sample),surface_worker.get()});
    const double cpu_end_ms=cpu_begin_ms > 0. ? hitch::thread_cpu_ms() : 0.;
    ++visual::rendered;
    visual::reused_scene+=bool(reused || source_sample);
    ++g_submits;
    display_receipt={g_picture.pointer_source,pending,visual::rendered,sample.epoch,content,0,sample.time_ns,
        camera,receipts,g_picture.source_viewport_matches,g_picture.side_balloon,g_picture.pointer_geometry,
        encode_begin,{}, cpu_begin_ms > 0. && cpu_end_ms >= cpu_begin_ms
            ? static_cast<std::int64_t>((cpu_end_ms-cpu_begin_ms)*1e6) : -1, g_picture.timing,
        slot ? visual::output->submission(*slot,bool(reused)) : VisualSceneOutput::Submission{}};
    return PictureAdmission::admitted;
}

void finish_visual_output() {
    host_presentation::finish_visual_journal();
    scene_trace::finish(stderr);
    std::fprintf(stderr,"[visual-output] evaluated=%llu presented=%llu owner_history_ns=%lld scene_reused=%llu\n",
        static_cast<unsigned long long>(visual::rendered),static_cast<unsigned long long>(visual::shown),
        static_cast<long long>(visual::clock.history_ns()),static_cast<unsigned long long>(visual::reused_scene));
}

} // namespace ps2::renderer::gpu
