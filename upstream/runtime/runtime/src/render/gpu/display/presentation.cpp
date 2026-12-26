#include "presentation.hpp"
#include "at1_dialogue_review.hpp"
#include "at1_pointer_trace.hpp"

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
    if (::at1::pointer_trace::enabled()) {
        const auto *g=image.geometry.get();
        std::fprintf(stderr,"[at1-pointer-present] visible=%llu ack=%llu shown=%u viewport=%u geometry=%llu owner=%u epoch=%llu revision=%llu image=%llu camera=%u\n",
            static_cast<unsigned long long>(image.visible),static_cast<unsigned long long>(source),
            unsigned(shown),unsigned(image.viewport_matches),
            static_cast<unsigned long long>(g?g->identity.source:0),g?g->identity.owner:0,
            static_cast<unsigned long long>(g?g->identity.epoch:0),
            static_cast<unsigned long long>(g?g->identity.viewport:0),
            static_cast<unsigned long long>(g?g->image:0),unsigned(bool(image.camera)));
    }
    if (const auto visible=image.visible; shown && visible) {
        auto &pointer=desktop_input::pointer_bridge();
        if (image.viewport_matches)
            pointer.shown_scene(native_pointer_source_timeline(visible),native_pointer_source_frame(visible),
                                image.camera,image.geometry,1);
        else
            pointer.forget_scene(); // an incompatible successful image replaces both camera and UI hits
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
    if (source) native_pointer_presented(source,shown,image.viewport_matches,image.geometry,
        shown && image.visible==source ? image.battle : BattleReceipt{});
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

std::uint64_t rendered{};

std::uint64_t shown{};

std::uint64_t reused_scene{};
std::uint64_t superseded_selections{}, superseded_source_colors{};
::at1::vulkan_scene::VisualScene::Sample::Work sampled_work;

Fence completed() {
    return {g_live_submissions.epoch,at1VkDeviceGetCompletedSubmissionIndex(g_device)};
}

void reset() {
    if (output) output->reset();
    clock.reset();
    scene_sampler.reset();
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
            visual::output->submitted(display_receipt.recording,{g_live_submissions.epoch,index});
            display_receipt.recording={};
        }
    }
    if (!result) return;
    auto image=std::exchange(display_receipt,{});
    image.submitted=result->submitted;
    const auto frame=native_pointer_source_frame(image.visible);
    const bool shown=require_presented(result->status,"visual",frame);
    if(::at1::dialogue_review::range().includes(frame))
        std::fprintf(stderr,"[at1-dialogue-review] kind=present source=%u epoch=%u output=%llu shown=%u\n",
            frame,native_pointer_source_timeline(image.visible),static_cast<unsigned long long>(image.output),unsigned(shown && !result->retired));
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
    prepared_source.reset();
    g_window_pictures.reset();
    g_window_payload_pool.clear();
    g_hud_builder.reset();
    g_pending_encounter_base={};
    encounter::retirements={};
    if (initialized) hw::scene_reset();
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
    return surface_worker && g_picture.available && visual::output && visual::output->has_selection() &&
        has_surface() && g_surface_width && g_surface_height && !g_device_lost.load(std::memory_order_acquire);
}

namespace detail { extern bool authored_map_selection; }

bool scene_requested() {
    // Bootstrap without a previous selection. Afterwards the host requests
    // a new scene only once the presentation clock and WSI can use it.
    if(!scheduled_picture_available())return true;
    if (g_present_inflight.load(std::memory_order_acquire)) {
        // Only one next authored map state can be pinned. The active WSI
        // receipt owns its color, UI and source until Present returns.
        const auto shown=display_receipt.visible;
        return authored_map_selection && shown && g_picture.pointer_source==shown &&
            display_receipt.ack_source==shown && !g_present_capture.armed();
    }
    return surface_worker->drawable_ready() && host_presentation::boundary.ready();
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

PictureAdmission present_scheduled_picture(bool allow_record,bool successor_queued) {
    require_live_device();
    collect_display();
    collect_surface_replacement();
    if (surface_worker && surface_recovery_pending()) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        configure_surface();
        return PictureAdmission::pending;
    }
    // Recovery belongs to the WSI receipt, not to visual scene preparation.
    // Do this even if the picture owner has no sample ready or the cap is
    // closed: a failed acquisition cannot become renderable with another turn.
    if (surface_worker) {
        if (const auto failed=surface_worker->take_failed_acquisition()) {
            submission_turns.cancel(SubmissionTurns::Work::visual);
            if (failed->image.texture) surface_worker->discard(failed->image.texture);
            require_live_device();
            note_acquire(failed->image.status,std::chrono::duration<double,std::milli>(failed->elapsed).count());
            host_presentation::completed(false);
            return PictureAdmission::rejected;
        }
    }
    if (!scheduled_picture_available()) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        return PictureAdmission::no_work;
    }
    // A pending scene takes priority over resampling the previous one.
    // Never hold a visual waiter across a deliberate deferral. In-flight
    // receipts have already been collected above; exact captures still win.
    if (!allow_record && !capture_source_pending() && !g_present_capture.requested(g_picture.capture_frame)) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        // Release a physical selection only after the next request is
        // pinned. Its in-flight GPU reader and input receipt remain owned.
        if (successor_queued && visual::output->has_source() && !g_present_capture.armed()) {
            auto &output=*visual::output;
            ++visual::superseded_selections;
            visual::superseded_source_colors+=output.has_source();
            output.discard_selection();
        } else if (!g_present_inflight.load(std::memory_order_acquire)) {
            surface_worker->acquire(g_surface);
        }
        return PictureAdmission::pending;
    }
    if (g_present_inflight.load(std::memory_order_acquire)) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        return PictureAdmission::pending;
    }
    surface_worker->acquire(g_surface);
    auto &output=*visual::output;
    // Only the cap can shorten the source slice. Until WSI has delivered
    // a drawable and the scene clock is ready, keep the full source budget
    // and leave the last recording credit available to the ordered journal.
    if (!surface_worker->drawable_ready() || (output.needs_sample() && !visual::clock.available())) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        return PictureAdmission::pending;
    }
    if (!host_presentation::boundary.ready()) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        return PictureAdmission::deferred;
    }
    if (!can_record(SubmissionTurns::Work::visual)) return PictureAdmission::pending;
    const bool exact_time=g_present_capture.requested(g_picture.capture_frame);
    const bool allow_reuse=!exact_time && !g_present_capture.armed() && !tail_trace::range().first;
    auto reservation=output.reserve(visual::completed(),make_blit_group,allow_reuse);
    if (!reservation) {
        const auto submitted=post::try_idle() ? g_live_submissions.last :
            post::g_state->previous_fence.load(std::memory_order_acquire);
        const auto complete=at1VkDeviceObserveCompletedPrefix(g_device,submitted);
        require_live_device();
        reservation=output.reserve({g_live_submissions.epoch,complete},make_blit_group,allow_reuse);
        if (!reservation)return PictureAdmission::pending;
    }
    const auto acquisition=surface_worker->take_image();
    if (!acquisition) return PictureAdmission::pending;
    const auto drawable=acquisition->image;
    // The WSI owner must release a taken drawable even if recording throws.
    // Reserve the handoff before transferring ownership to the worker.
    const auto discard=[](At1VkTexture image) { surface_worker->discard(image); };
    std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(discard)> held(drawable.texture,discard);
    require_live_device();
    note_acquire(drawable.status,
        std::chrono::duration<double,std::milli>(acquisition->elapsed).count());
    if (!host_presentation::boundary.begin()) return PictureAdmission::deferred;
    // Sample after drawable acquisition so a blocking FIFO wait never makes
    // the camera/pose older before recording starts. There is one sampled
    // game time for the complete image, including all skeleton joints.
    const scene_trace::Scope trace_scope(g_picture.frame,g_picture.publication.epoch,visual::rendered+1);
    const auto previous_sample=visual::clock.last_sample_ns();
    const auto sample_host=PresentationClock::now();
    const auto sample=visual::clock.sample(sample_host,!exact_time);
    const auto scene_time=output.sample_time(sample.time_ns);
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::clock,{scene_trace::ns(previous_sample),scene_trace::ns(sample.time_ns),
            scene_trace::ns(scene_time),scene_trace::ns(g_picture.publication.time_ns),
            scene_trace::ns(std::chrono::duration_cast<std::chrono::nanoseconds>(sample_host.time_since_epoch()).count()),
            bool(output.fixed_time()),exact_time});
    // The reuse check and final recording observe the same sealed owners.
    // A fixed surface (including a reselected bank) can have been painted
    // before this field update. Keep its own camera policy even on a capture
    // that skipped the fixed-time reuse probe in reserve().
    const bool fixed=bool(output.fixed_time());
    ps2::visual_state::SceneSampleScope sample_scope(&visual::scene_sampler,true,
        fixed ? std::span<const visual_state::CameraBinding>{} : g_picture.cameras.view(),
        {},scene_time,fixed ? visual_state::SceneHistory::authored : visual_state::SceneHistory::visual,
        fixed ? scene_source::CameraKey{} : g_picture.cameras.field_camera,
        !exact_time && !fixed && visual_state::animation_transitions_enabled());
    const auto encode_begin=PresentationClock::now();
    const double cpu_begin_ms=host_presentation::visual_journal() ? hitch::thread_cpu_ms() : 0.;
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1VkEncoder>,void(*)(At1VkEncoder)>;
    Encoder image_encoder(at1VkBeginDeferredEncoding(g_device),draw_trace::release);
    if (!image_encoder || !at1VkEncoderSealPendingUploads(image_encoder.get()))
        throw std::runtime_error("cannot capture visual recording dependencies");
    if (pass_timing_enabled())
        at1VkEncoderInsertDebugMarker(image_encoder.get(),view("at1-timing:visual-picture"));
    auto uploads=visual_uploads->record(image_encoder.get());
    auto image=output.sample(std::move(*reservation),visual::completed(),scene_time,allow_reuse,image_encoder.get(),visual::rendered+1);
    const auto params=retained_blit_params(g_picture,drawable.texture);
    post::write_picture_uniform(params);
    auto content=image.sample.content;
    const auto receipts=encode_picture(image_encoder.get(),drawable.texture,g_picture,params,image,content);
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::output,
            {scene_trace::ns(image.time_ns.value_or(-1)),g_picture.scanout_color,image.generation,
             image.source_pixels ? 0 : image.paint_serial,image.base_paint_serial,image.sample.content,content,
             image.reused,image.reused && image.source_pixels,output.source_color_serial()});
    auto &job=post::slot();
    uploads.seal();
    const auto pending=g_pending_present_source.exchange(0);
    desktop_input::VisualCamera camera;
    if (const auto &sampled=image.sample.camera)
        camera={sampled->identity,sampled->generation,sampled->source_sample,sampled->world_to_screen,sampled->x_scale};
    g_inflight_present_source.store(pending);
    g_present_inflight.store(true);
    surface_worker->begin_submission(g_surface,held.release());
    post::submit_visual(job,image_encoder.release(),g_picture.frame,
        {visual::rendered+1,sample.epoch,sample.time_ns,encode_begin,image.reused,surface_worker.get()});
    const double cpu_end_ms=cpu_begin_ms > 0. ? hitch::thread_cpu_ms() : 0.;
    ++visual::rendered;
    visual::reused_scene+=image.reused;
    auto &work=visual::sampled_work;
    work.world_requests+=image.sampling.world_requests;
    work.world_evaluations+=image.sampling.world_evaluations;
    work.model_requests+=image.sampling.model_requests;
    work.model_evaluations+=image.sampling.model_evaluations;
    work.retained_worlds+=image.sampling.retained_worlds;
    ++g_submits;
    display_receipt={g_picture.pointer_source,pending,visual::rendered,sample.epoch,content,0,sample.time_ns,
        camera,receipts,g_picture.source_viewport_matches &&
            (!g_picture.widescreen || g_picture.aspect==::at1::camera::requested_aspect()),
        g_picture.side_balloon,g_picture.pointer_geometry,
        encode_begin,{}, cpu_begin_ms > 0. && cpu_end_ms >= cpu_begin_ms
            ? static_cast<std::int64_t>((cpu_end_ms-cpu_begin_ms)*1e6) : -1, g_picture.timing,
        std::move(image.recording),g_picture.battle};
    return PictureAdmission::admitted;
}

void finish_visual_output() {
    host_presentation::finish_visual_journal();
    scene_trace::finish(stderr);
    std::fprintf(stderr,"[visual-output] evaluated=%llu presented=%llu owner_history_ns=%lld scene_reused=%llu\n",
        static_cast<unsigned long long>(visual::rendered),static_cast<unsigned long long>(visual::shown),
        static_cast<long long>(visual::clock.history_ns()),static_cast<unsigned long long>(visual::reused_scene));
    std::fprintf(stderr,"[visual-superseded] selections=%llu source_colors=%llu\n",
        static_cast<unsigned long long>(visual::superseded_selections),
        static_cast<unsigned long long>(visual::superseded_source_colors));
    const auto &work=visual::sampled_work;
    std::fprintf(stderr,"[visual-sampling] world_requests=%llu world_evaluations=%llu model_requests=%llu model_evaluations=%llu retained_worlds=%llu\n",
        static_cast<unsigned long long>(work.world_requests),static_cast<unsigned long long>(work.world_evaluations),
        static_cast<unsigned long long>(work.model_requests),static_cast<unsigned long long>(work.model_evaluations),
        static_cast<unsigned long long>(work.retained_worlds));
}

} // namespace ps2::renderer::gpu
