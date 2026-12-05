from pathlib import Path
import sys


root = Path(sys.argv[1])


def edit(path, replacements):
    file = root / path
    contents = file.read_text()
    for before, after in replacements:
        if contents.count(before) != 1:
            raise RuntimeError(f'{path}: {before!r}')
        contents = contents.replace(before, after)
    file.write_text(contents)


gpu = 'upstream/runtime/runtime/src/render/gpu/'
edit(gpu + 'gpu.cpp', [
    ('    PresentationClock::time_point source_cap() const { return original_due; }\n', ''),
    ('bool start(Key key,void (*wake)(),PresentationClock::time_point source_due)',
     'bool start(Key key,void (*wake)())'),
    ('        original_due=source_due;\n', ''),
    ('    PresentationClock::time_point original_due{};\n', ''),
    ('''    return {g_surface,pending_original_token(),picture.revision,picture.frame,
            original ? picture.original_timing.epoch : 0};
}
}''', '''    return {g_surface,pending_original_token(),picture.revision,picture.frame,
            original ? picture.original_timing.epoch : 0};
}

bool can_start_retained_acquire(const RetainedAcquire::Key &key) {
    static const bool plain_acquire=!std::getenv("PS2_PRESENT_FAKE") && !std::getenv("PS2_PRESENT_LOG");
    return g_scheduled_presentation && g_scheduled_window_visible && post::render_wake &&
           key.token && native_pointer_source_frame(key.token)==key.frame &&
           g_surface_target.kind==SurfaceTarget::Win32 && g_present_mode==At1HalPresentMode_Fifo &&
           std::strcmp(g_shader_backend,"vulkan")==0 && !g_present_capture.armed() &&
           !g_overlay.on && !ps2::hitch::on() && plain_acquire;
}

constexpr auto source_acquire_lead=std::chrono::milliseconds(4);
}

PresentationClock::time_point scheduled_source_acquire_wake() {
    static const bool early=[] {
        const auto *value=std::getenv("AT1_VULKAN_EARLY_ACQUIRE_QA");
        return value && std::strcmp(value,"1")==0;
    }();
    if (!early || retained_acquire.active() || retained_acquire.needs_configuration() ||
        !g_picture.available || !g_surface || !g_surface_width || !g_surface_height || g_delayed_count ||
        g_present_inflight.load(std::memory_order_acquire) || g_device_lost.load(std::memory_order_acquire) ||
        !clocked_original(g_picture) || !can_start_retained_acquire(retained_acquire_key(g_picture,true)))
        return {};
    const auto due=original_surface_deadline(g_picture);
    return due.time_since_epoch()>source_acquire_lead ? due-source_acquire_lead : PresentationClock::time_point{};
}

bool prepare_scheduled_source_drawable() {
    const auto wake=scheduled_source_acquire_wake();
    const auto now=PresentationClock::now();
    // The picture was sealed on the render owner and its scene submission
    // has reached the queue once the submit owner is idle.
    if (wake==PresentationClock::time_point{} || now<wake || now>=wake+source_acquire_lead || !post::try_idle())
        return false;
    if (g_live_submissions.size>=g_live_submissions.limit()) g_live_submissions.poll();
    if (g_live_submissions.size>=g_live_submissions.limit()) return false;
    if (!retained_acquire.start(retained_acquire_key(g_picture,true),post::render_wake)) return false;
    source_ledger.record("retained-acquire-early",g_picture.frame,0,g_picture.original_timing.deadline);
    return true;
}'''),
    ('''    if (retained_acquire.active()) {
        require_live_device();
        return retained_acquire.ready();
    }''', '''    if (retained_acquire.active()) {
        require_live_device();
        if (!retained_acquire.ready()) return false;
        const auto &picture=scheduled_picture();
        const bool original=pending_original_frame()==picture.frame && clocked_original(picture);
        // Wake the owner to retire a stale drawable. A matching original
        // still needs its simulation edge even if the driver finished early.
        return retained_acquire.key()!=retained_acquire_key(picture,original) ||
               !original || scheduled_picture_turn_available();
    }'''),
    ('''    const auto source_cap=original ? (waiting_drawable ? retained_acquire.source_cap() :
        original_surface_deadline(picture)) : host_presentation::boundary.deadline();''', '''    const auto source_cap=original ? original_surface_deadline(picture) : host_presentation::boundary.deadline();'''),
    ('''    // A clocked original advances the cadence at admission, before the
    // driver wait. A matching worker already owns this turn.
    if (original && !waiting_drawable && !admit_surface()) return PictureAdmission::deferred;
    static const bool plain_acquire=!std::getenv("PS2_PRESENT_FAKE") && !std::getenv("PS2_PRESENT_LOG");
    if (!waiting_drawable && !acquired && g_scheduled_presentation && g_scheduled_window_visible &&
               post::render_wake && key.token &&
               native_pointer_source_frame(key.token)==key.frame &&
               g_surface_target.kind==SurfaceTarget::Win32 && g_present_mode==At1HalPresentMode_Fifo &&
               std::strcmp(g_shader_backend,"vulkan")==0 &&
               !g_present_capture.armed() && !g_overlay.on && !ps2::hitch::on() &&
               plain_acquire &&
               PresentationClock::now()>=source_cap) {''', '''    if (!waiting_drawable && !acquired && can_start_retained_acquire(key) && PresentationClock::now()>=source_cap) {'''),
    ('''            if (retained_acquire.start(key,post::render_wake,source_cap)) {''', '''            if (retained_acquire.start(key,post::render_wake)) {'''),
    ('''    if (!original && !admit_surface()) return PictureAdmission::deferred;
    // A timer may arrive between native draws.''', '''    if (!admit_surface()) return PictureAdmission::deferred;
    // A timer may arrive between native draws.'''),
    ('''    if (pending_original_frame()==picture.frame && clocked_original(picture)) {
        // The global cadence now belongs to the next admission. Keep the
        // current drawable eligible at the deadline it already claimed.
        if (retained_acquire.active() && retained_acquire.key()==retained_acquire_key(picture,true))
            return retained_acquire.source_cap();
        return original_surface_deadline(picture);
    }
    if (!motion::enabled()''', '''    if (pending_original_frame()==picture.frame && clocked_original(picture))
        return original_surface_deadline(picture);
    if (!motion::enabled()'''),
])
edit(gpu + 'gpu.hpp', [
    ('''PresentationClock::time_point scheduled_source_deadline();''', '''PresentationClock::time_point scheduled_source_deadline();
PresentationClock::time_point scheduled_source_acquire_wake();
bool prepare_scheduled_source_drawable();'''),
])
edit('upstream/runtime/host/window.cpp', [
    ('''        const bool available = ps2::renderer::gpu::scheduled_picture_available();
        if (available && (g_menu_redraw || ps2::renderer::gpu::scheduled_picture_needs_present())) {
            // A prepared original owns first refusal''', '''        if (!g_menu_redraw && ps2::renderer::gpu::prepare_scheduled_source_drawable()) {
            observe(WindowDecision::pending);
            return;
        }
        const bool available = ps2::renderer::gpu::scheduled_picture_available();
        if (available && (g_menu_redraw || ps2::renderer::gpu::scheduled_picture_needs_present())) {
            // A prepared original owns first refusal'''),
    ('''    const auto deadline=held_motion ? gpu::prepared_original().deadline : gpu::scheduled_source_deadline();
    const auto now=hp::Clock::now();
    const auto remaining=deadline-now;''', '''    auto deadline=held_motion ? gpu::prepared_original().deadline : gpu::scheduled_source_deadline();
    const auto now=hp::Clock::now();
    if (clocked) {
        const auto acquire=gpu::scheduled_source_acquire_wake();
        if (acquire>now && acquire<deadline) deadline=acquire;
    }
    const auto remaining=deadline-now;'''),
    ('''        if (g_scheduled_gpu && !drain_diagnostic_sources && !g_menu_redraw &&
            ps2::renderer::gpu::scheduled_picture_available() &&
            ps2::renderer::gpu::scheduled_picture_needs_present())
            service_gpu_presentation(false,trace_slow || trace_prior ? present_trace.get() : nullptr,true);''', '''        if (g_scheduled_gpu && !drain_diagnostic_sources && !g_menu_redraw) {
            ps2::renderer::gpu::prepare_scheduled_source_drawable();
            if (ps2::renderer::gpu::scheduled_picture_available() && ps2::renderer::gpu::scheduled_picture_needs_present())
                service_gpu_presentation(false,trace_slow || trace_prior ? present_trace.get() : nullptr,true);
        }'''),
    ('''        }
#endif
        const bool capture_held = capture_holds_source();''', '''        }
        if (g_scheduled_gpu && !g_menu_redraw && !drain_diagnostic_sources) {
            const auto acquire=ps2::renderer::gpu::scheduled_source_acquire_wake();
            const auto now=host_presentation::Clock::now();
            if (acquire>now) budget=std::clamp(std::chrono::duration<double,std::milli>(acquire-now).count(),0.25,budget);
        }
#endif
        const bool capture_held = capture_holds_source();'''),
])
edit('upstream/runtime/runtime/src/render/renderer.cpp', [
    ('''        if (h.type == queue::kPresent && gpu::hold_for_canonical_present()) return Rendered::busy;''', '''        if (h.type == queue::kPresent && gpu::hold_for_canonical_present()) {
            if (host_presentation::source_edge.original_clocked() &&
                gpu::scheduled_source_deadline()>std::chrono::steady_clock::now())
                return Rendered::source_turn;
            return Rendered::busy;
        }'''),
])
