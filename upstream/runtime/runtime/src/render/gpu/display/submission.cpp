#include "state.hpp"

namespace ps2::renderer::gpu::detail::wt {

#if defined(_WIN32) && defined(__x86_64__)
extern "C" __declspec(dllimport) int __stdcall QueryThreadCycleTime(void *thread, unsigned long long *cycles);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
std::uint64_t cpu_ticks() {
    unsigned long long c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return c;
}
double ticks_per_ns() {  // the time-stamp counter against the wall clock, measured once over 50 ms
    static const double rate = [] {
        const auto t0 = std::chrono::steady_clock::now();
        const std::uint64_t c0 = __builtin_ia32_rdtsc();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const std::uint64_t c1 = __builtin_ia32_rdtsc();
        return static_cast<double>(c1 - c0) / static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    }();
    return rate;
}
#elif defined(CLOCK_THREAD_CPUTIME_ID)
std::uint64_t cpu_ticks() {
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return static_cast<std::uint64_t>(t.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(t.tv_nsec);
}
double ticks_per_ns() { return 1.0; }
#else
std::uint64_t cpu_ticks() { return 0; }
double ticks_per_ns() { return 1.0; }
#endif

} // namespace ps2::renderer::gpu::detail::wt

namespace ps2::renderer::gpu::detail::post {

#ifdef _WIN32
extern "C" __declspec(dllimport) void *__stdcall GetModuleHandleW(const wchar_t *name);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) void *__stdcall GetProcAddress(void *module, const char *name);
#endif
#ifdef _WIN32
// Same synchronization import used by the native render and VU queues.
extern "C" __declspec(dllimport) int __stdcall WaitOnAddress(volatile void *, void *, std::size_t, unsigned long);
extern "C" __declspec(dllimport) void __stdcall WakeByAddressSingle(void *);
#endif

} // namespace ps2::renderer::gpu::detail::post

namespace ps2::renderer::gpu::detail::wt {

inline constexpr const char *const kName[4] = {"create encoder", "present pass encode", "write buffer",
                                  "waiting for the submit thread"};

static_assert(std::size(kName)==kKinds);

std::uint64_t g_post_ns = 0;

std::uint64_t g_post_jobs = 0;

bool post_totals(std::uint64_t &ns, std::uint64_t &jobs);

const unsigned int g_every = [] {
    const char *v = std::getenv("AT1_VULKAN_CPU_TRACE_FRAMES");
    return v ? std::max(1u, static_cast<unsigned>(std::strtoul(v, nullptr, 10) ? std::strtoul(v, nullptr, 10) : 300)) : 0u;
}();

const bool g_on = g_every != 0;

std::uint64_t g_ns[kKinds] = {};

std::uint64_t g_cpu[kKinds] = {};

std::uint64_t g_calls[kKinds] = {};

std::uint64_t g_bytes = 0;

std::uint64_t g_frames = 0;

std::uint64_t g_submits = 0;

std::chrono::steady_clock::time_point g_since;

double g_cpu_since = 0;

void restart() {
    for (int k = 0; k < kKinds; ++k) g_ns[k] = g_cpu[k] = g_calls[k] = 0;
    g_bytes = g_submits = 0;
    g_since = std::chrono::steady_clock::now();
    g_cpu_since = ps2::hitch::thread_cpu_ms();
    post_totals(g_post_ns, g_post_jobs);
}

// One line per block: wall ms a vblank, the thread's processor ms a vblank (GetThreadTimes / CLOCK_THREAD_CPUTIME_ID), and per kind of call
// "wall/processor ms (calls)" a vblank; the processor part only for the calls that may wait. Own work = thread processor ms - the calls' processor ms.

void frame(std::uint64_t intervals) {
    if (!g_on) return;
    static bool warmed=false;
    g_frames+=intervals;
    if (g_frames < g_every) return;
    const auto count=std::exchange(g_frames,0);
    if (!warmed) {
        warmed=true;
        ticks_per_ns();
        restart();
        return;
    }
    const double f = static_cast<double>(count), wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_since).count() / f;
    const double thread = (ps2::hitch::thread_cpu_ms() - g_cpu_since) / f, rate = ticks_per_ns();
    double sum = 0, sum_cpu = 0;
    for (int k = 0; k < kKinds; ++k) {
        sum += static_cast<double>(g_ns[k]) / 1e6 / f;
        sum_cpu += k!=kEncoder ? static_cast<double>(g_cpu[k]) / rate / 1e6 / f : static_cast<double>(g_ns[k]) / 1e6 / f;
    }
    std::fprintf(stderr, "[vulkan-time] %llu vblanks: %.2f ms a vblank, thread processor %.2f ms, in vulkan %.3f ms (processor %.3f), own work %.2f ms, %.1f submits, %.0f KiB written;",
                 static_cast<unsigned long long>(count), wall, thread, sum, sum_cpu, thread - sum_cpu, static_cast<double>(g_submits) / f, static_cast<double>(g_bytes) / 1024.0 / f);
    for (int k = 0; k < kKinds; ++k) {
        if (!g_calls[k]) continue;
        if (k!=kEncoder) std::fprintf(stderr, " %s %.3f/%.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_cpu[k]) / rate / 1e6 / f, static_cast<double>(g_calls[k]) / f);
        else std::fprintf(stderr, " %s %.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_calls[k]) / f);
    }
    std::uint64_t post_ns = 0, post_jobs = 0;
    if (post_totals(post_ns, post_jobs))
        std::fprintf(stderr, " on the submit thread %.3f ms (%.1f jobs: writes, finish, submit, poll, present)", static_cast<double>(post_ns - g_post_ns) / 1e6 / f,
                     static_cast<double>(post_jobs - g_post_jobs) / f);
    std::fprintf(stderr, "\n");
    restart();
}

void write(At1VkDevice device, At1VkBuffer buffer, std::uint64_t offset, const void *data, std::size_t size) {
    Scope s(kWrite);
    if (size && !at1VkUploadBuffer(device, buffer, offset, data, size))
        throw std::runtime_error("native display buffer upload failed");
    if (g_on) g_bytes += size;
}

} // namespace ps2::renderer::gpu::detail::wt

namespace ps2::renderer::gpu::detail::post {

State * g_state = nullptr;

void (*render_wake)(){};

native_video::BlitParams g_blit_written{};

bool g_blit_valid = false;

} // namespace ps2::renderer::gpu::detail::post

namespace ps2::renderer::gpu::detail {

void wait_for_readback(At1VkSubmissionIndex producing) {
    if (!producing)throw std::logic_error("Native readback has no producing submission");
    if (at1VkDeviceGetCompletedSubmissionIndex(g_device)>=producing)return;
    at1VkDevicePoll(g_device,true,&producing);
    require_live_device();
    if (at1VkDeviceGetCompletedSubmissionIndex(g_device)<producing)
        throw std::runtime_error("Native readback fence did not reach its producing submission");
}

SubmissionTurns submission_turns;

bool can_record(SubmissionTurns::Work work) {
    unsigned free=0;
    const auto limit=g_present_capture.armed() ? LiveSubmissions::capture_limit : LiveSubmissions::limit;
    const auto queued=post::g_state ? post::g_state->outstanding() : 0;
    if (!queued) {
        if (g_live_submissions.available()) free=limit-g_live_submissions.size;
    } else if (queued<limit) {
        // The active command owns one credit. The preceding native fence
        // is the only other possible owner, even if recording has stalled.
        const auto previous=post::g_state->previous_fence.load(std::memory_order_acquire);
        if (at1VkDeviceObserveCompletedPrefix(g_device,previous)==previous)
            free=limit-queued;
    }
    return submission_turns.admit(work,free);
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu::detail::post {

// The render owner publishes picture parameters before recording the reader.
// Reuse the exact queued uniform; compute-only submissions never consume it.

void write_picture_uniform(const native_video::BlitParams &params) {
    if (g_blit_valid && g_blit_written == params) return;
    const auto uniform = native_video::blit_uniform(params);
    wt::write(g_device, g_blit_params, 0, &uniform, sizeof uniform);
    g_blit_written = params;
    g_blit_valid = true;
}

void run(Job &j) {
    const hitch_history::Scope job("submit-owner", j.trace_route, j.trace_frame, j.trace_commands);
    require_live_device();
    const auto from = wt::g_on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

    const auto frontier_begin = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    const bool measure_recording=j.visual && host_presentation::visual_journal();
    const auto cpu_begin=measure_recording ? hitch::thread_cpu_ms() : -1.;
    At1VkCommandBuffer cmd;
    {
        const LiveStep step{LiveStep::finish, j.trace_route, j.trace_frame, j.trace_commands, g_live_submissions.size};
        cmd=draw_trace::finish(j.enc);
    }
    const auto cpu_end=measure_recording ? hitch::thread_cpu_ms() : -1.;
    require_live_device();
    const auto frontier_queue = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    g_live_submissions.collect();
    const auto index=g_live_submissions.submit(cmd,j.trace_route,j.trace_frame,j.trace_commands,
        j.visual ? j.visual->surface : nullptr);
    if(j.capture)g_live_submissions.capture_submitted(index,std::exchange(j.capture,{}));
    if (const auto visual=std::exchange(j.visual,std::nullopt)) {
        const auto submitted=SurfaceWorker::Clock::now();
        visual->surface->accepted(submitted,cpu_begin>0. && cpu_end>=cpu_begin
            ? static_cast<std::int64_t>((cpu_end-cpu_begin)*1e6) : -1);
        session_timing::session.rendered(visual->output,visual->epoch,visual->begin,submitted);
        session_timing::session.phase({"visual-record-submit","graphics",j.trace_frame,visual->epoch,
            std::uint64_t(std::max<std::int64_t>(0,visual->game_ns)),visual->begin,submitted});
        static const bool queue_timing=[] {
            const auto *v=std::getenv("AT1_VK_QUEUE_TIMING");return v && std::strcmp(v,"1")==0;
        }();
        if(queue_timing)std::fprintf(stderr,"[visual-gpu-submit] output=%llu submit=%llu game_ns=%lld epoch=%llu scene_reused=%u\n",
            static_cast<unsigned long long>(visual->output),static_cast<unsigned long long>(index),
            static_cast<long long>(visual->game_ns),static_cast<unsigned long long>(visual->epoch),unsigned(visual->reused));
    }
    if (j.scene_prefix) {
        j.scene_prefix->store(true,std::memory_order_release);
        j.scene_prefix.reset();
    }
    const auto frontier_end = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};

    at1VkCommandBufferRelease(cmd);
    if (j.enc) at1VkEncoderRelease(j.enc);

    g_live_submissions.poll();
    j.enc = nullptr;
    if (j.frontier_frame) {
        const auto ns=[](auto d) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()); };
        std::fprintf(stderr,"[at1-gpu-frontier-post] frame=%llu serial=%llu begin=%lld end=%lld finish_ns=%lld queue_ns=%lld\n",
            static_cast<unsigned long long>(j.frontier_frame),static_cast<unsigned long long>(j.frontier_serial),
            ns(frontier_begin.time_since_epoch()),ns(frontier_end.time_since_epoch()),
            ns(frontier_queue-frontier_begin),ns(frontier_end-frontier_queue));
        j.frontier_frame=j.frontier_serial=0;
    }
    if (wt::g_on) {
        const auto elapsed=std::chrono::steady_clock::now()-from;
        g_state->ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count(),
                              std::memory_order_relaxed);
        g_state->jobs.fetch_add(1,std::memory_order_relaxed);
    }
}

void wait_for_owner(std::atomic<std::uint32_t> &signal,std::uint32_t old) {
#ifdef _WIN32
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free && sizeof(signal)==sizeof(old));
    WaitOnAddress(&signal,&old,sizeof(old),0xfffffffful);
#else
    signal.wait(old,std::memory_order_acquire);
#endif
}

void wake_owner(std::atomic<std::uint32_t> &signal) {
#ifdef _WIN32
    WakeByAddressSingle(&signal);
#else
    signal.notify_one();
#endif
}

void loop() {
#ifdef _WIN32  // the name shows in profilers and speedcheck (SetThreadDescription, Windows 10 1607 on, looked up so older systems still start)
    using SetDescription = long(__stdcall *)(void *, const wchar_t *);
    if (void *kernel = GetModuleHandleW(L"kernel32.dll"))
        if (const auto set = reinterpret_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription"))) set(GetCurrentThread(), L"ps2 submit");
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), "ps2 submit");
#endif
    std::uint32_t cursor=0;
    for (;;) {
        while (cursor==g_state->issued.load(std::memory_order_acquire))
            wait_for_owner(g_state->issued,cursor);
        auto &job=g_state->handoffs[cursor%State::capacity];
        run(job);
        const auto notify=job.render_wake;
        g_state->previous_fence.store(g_live_submissions.last,std::memory_order_release);
        g_state->returned.store(++cursor,std::memory_order_release);
        wake_owner(g_state->returned);
        if (notify) notify();
    }
}

bool try_idle() { return !g_state || !g_state->outstanding(); }

void drain() {
    if (try_idle()) return;
    wt::Scope s(wt::kDrain);
    const auto target=g_state->issued.load(std::memory_order_relaxed);
    const auto &last=g_state->handoffs[(target-1)%State::capacity];
    const tail_trace::Scope tail("worker-drain",tail_trace::source_frame,last.trace_frame,last.trace_commands);
    const LiveStep step{LiveStep::drain,last.trace_route,last.trace_frame,last.trace_commands,0};
    auto returned=g_state->returned.load(std::memory_order_acquire);
    while (returned!=target) {
        wait_for_owner(g_state->returned,returned);
        returned=g_state->returned.load(std::memory_order_acquire);
    }
}

// The sole producer has already admitted a credit for this encoder.

Job &slot() {
    if (!g_state) {
        g_state = new State;
        std::thread(loop).detach();
        std::atexit([] { drain(); });
    }
    if (g_state->outstanding()>=State::capacity)
        throw std::logic_error("native submit handoff exceeded its admitted GPU credits");
    return g_state->handoffs[g_state->issued.load(std::memory_order_relaxed)%State::capacity];
}

void go(Job &job) {
    if (!at1VkEncoderSealPendingUploads(job.enc)) {
        ::ps2::terminal_log::report("[gpu] Cannot seal Vulkan uploads: route=%s frame=%llu\n",
            job.trace_route,static_cast<unsigned long long>(job.trace_frame));
        exit_failed_presentation();
    }
    job.render_wake=render_wake;
    if (try_idle()) g_state->previous_fence.store(g_live_submissions.last,std::memory_order_release);
    g_state->issued.fetch_add(1,std::memory_order_release);
    wake_owner(g_state->issued);
}

void submit_visual(Job &job,At1VkEncoder encoder,std::uint64_t frame,VisualTurn visual) {
    job.visual=visual;
    job.enc=encoder;
    job.trace_route="visual";
    job.trace_frame=frame;
    job.trace_commands=0;
    go(job);
}

} // namespace ps2::renderer::gpu::detail::post

namespace ps2::renderer::gpu::detail {

bool wt::post_totals(std::uint64_t &ns, std::uint64_t &jobs) {
    if (!post::g_state) return false;
    ns = post::g_state->ns.load(std::memory_order_relaxed);
    jobs = post::g_state->jobs.load(std::memory_order_relaxed);
    return true;
}

// Opt-in CPU wall-clock census for at most three adjacent native source markers.
// Keep AT1_RENDER_TAIL_TRACE off for an uncontaminated scene span: its
// per-call stderr writes are outside the existing scene-render-passes timer.

struct EncodeFrontierTrace {
    using Clock = tail_trace::Clock;
    static bool admit(std::uint64_t frame) {
        static const auto range = diagnostics::SourceFrameRange<3>::from_environment("AT1_GPU_FRONTIER_TRACE");
        if (!range.includes(frame)) return false;
        // The last source marker can remain current during idle or transfer
        // flushes. Bound samples per marker, not just the marker range.
        static std::array<unsigned,3> admitted{}; // render owner
        auto &count = admitted[frame-range.first];
        if (count==8) return false;
        ++count;
        return true;
    }
    static long long ns(Clock::duration span) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(span).count();
    }
    std::uint64_t frame, serial;
    Clock::time_point begin{}, scene_end{}, end{};
    SourceCommands records{};
    EncodeFrontierTrace(std::uint64_t frame_, std::uint64_t serial_) : frame(frame_), serial(serial_) {}
    ~EncodeFrontierTrace() {
        // This runs after the final encoder was handed off/submitted. The
        // measured phases never write diagnostic output themselves.
        if (end==Clock::time_point{}) return;
        std::fprintf(stderr,
            "[at1-gpu-frontier] frame=%llu serial=%llu begin=%lld end=%lld "
            "scene_ns=%lld suffix_ns=%lld draws=%u canvases=%u\n",
            static_cast<unsigned long long>(frame),static_cast<unsigned long long>(serial),
            ns(begin.time_since_epoch()),ns(end.time_since_epoch()),
            ns(scene_end-begin),ns(end-scene_end),records.draws,records.canvases);
    }
};

SourceStage source_stage=SourceStage::unprepared;
SourceRecordingStats source_recording_stats;

SourceProgress submit_until(PresentationClock::time_point deadline,CaptureWork *capture) {
    require_live_device();
    const bool bounded=deadline!=PresentationClock::time_point::max();
    const bool source_work=!g_commands.empty() || hw::scene_pending();
    if (!source_work && !capture) {
        submission_turns.cancel(SubmissionTurns::Work::source);
        stage_visual_publication();
        return SourceProgress::complete;
    }
    std::optional<draw_trace::Current> draw_scope;
    if (draw_trace::source_frame && !draw_trace::current) [[unlikely]]
        draw_scope.emplace(draw_trace::source_frame);
    const auto trace_frame = tail_trace::range().first || hitch_history::enabled() ? tail_trace::source_frame :
        LiveStep::threshold_ms() ? render_source_frame() : 0;
    const tail_trace::Scope source_submit("host-submit",trace_frame,g_commands.size());

    const bool card_work=hw::scene_pending();
    if(card_work && source_stage!=SourceStage::uploaded) {
        const tail_trace::Scope plan("source-plan",trace_frame,g_commands.size());
        const hitch_history::Scope cpu("source-plan","graphics",trace_frame,g_commands.size());
        if(source_stage==SourceStage::unprepared) {
            hw::scene_prepare(g_param_records);
            source_stage=SourceStage::prepared;
        }
        if(!hw::scene_plan_until(~0u,g_param_records,deadline))return SourceProgress::more;
    }
    bool device_work=capture || (card_work && hw::scene_needs_encoder());
    // The conservative device frontier includes World/Draw commands whose
    // actual ordered attachment owner may already retain their recipe. Do
    // not allocate an encoder or compete for a GPU credit for that prefix.
    // The null recorder stops at the first physical reader/writer, and the
    // next bounded turn resumes exactly there. Unbounded flushes still
    // finish the complete tape in one call.
    if (bounded && device_work && !capture && hw::scene_has_logical_prefix())
        device_work=false;
    if (!device_work) {
        submission_turns.cancel(SubmissionTurns::Work::source);
    } else if (bounded) {
        if (!can_record(SubmissionTurns::Work::source)) {
            if (!hw::scene_has_logical_prefix())
                return post::try_idle() ? SourceProgress::waiting_gpu : SourceProgress::waiting_worker;
            // A retained World/Screen prefix mutates the owned composition,
            // not the Vulkan queue. Continue consuming the same ordered head
            // while prior work holds the recording credits.
            submission_turns.cancel(SubmissionTurns::Work::source);
            device_work=false;
        }
    } else {
        submission_turns.cancel(SubmissionTurns::Work::source);
        post::drain();
        g_live_submissions.admit(capture ? "capture-readback" : "resource",trace_frame);
    }
    const auto report_source_memory=[] {
        if (!hw::g_memlog) return;
        const auto last=post::try_idle() ? g_live_submissions.last : post::g_state->previous_fence.load(std::memory_order_relaxed);
        hw::memlog_tick(g_device,last,render_source_frame());
    };
    if(source_work && source_stage!=SourceStage::uploaded && device_work) {
        report_source_memory();
        g_outline_atlas.upload(g_device,g_cache);
        ensure_capacity();
        if (!g_arena.empty()) wt::write(g_device,g_data,0,g_arena.data(),g_arena.size()*4);
        // Rows and arena remain in host ownership until a physical recording
        // actually needs them. A CPU-only prefix cannot read these buffers.
        if(!g_param_records.empty())
            wt::write(g_device,g_params,0,g_param_records.data(),g_param_records.size()*kParamStride);
        source_recording_stats.canvas_upload_bytes+=g_arena.size()*4+g_param_records.size()*kParamStride;
        source_stage=SourceStage::uploaded;
    }
    std::optional<EncodeFrontierTrace> frontier;
    const auto source = tail_trace::source_frame;
    if (EncodeFrontierTrace::admit(source)) frontier.emplace(source,g_serial);
    auto *const trace = frontier ? &*frontier : nullptr;
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1VkEncoder>,decltype(&at1VkEncoderRelease)>;
    Encoder encoder(nullptr,at1VkEncoderRelease);
    if (device_work) {
        wt::Scope s(wt::kEncoder);
        encoder.reset(at1VkBeginEncoding(g_device));
        if (!encoder) throw std::runtime_error("cannot begin source scene encoding");
        if (pass_timing_enabled())
            at1VkEncoderInsertDebugMarker(encoder.get(),view("at1-timing:source-scene"));
    }
    const auto enc=encoder.get();
    const auto tail_encode_from = tail_trace::includes(trace_frame) ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    if (trace) trace->begin=EncodeFrontierTrace::Clock::now();
    const bool finished=!card_work || hw::scene_encode(enc,~0u,{g_group,g_params,g_data,g_cache,g_param_records},deadline);
    if (trace) trace->scene_end=EncodeFrontierTrace::Clock::now();
    if(finished) {
        g_dispatches[kSceneDraw]+=g_commands.draws;
        g_dispatches[kNativeUi]+=g_commands.canvases;
        if(trace) trace->records=g_commands;
        if(source_work)stage_visual_publication();
    }
    if(trace)trace->end=EncodeFrontierTrace::Clock::now();
    if (tail_encode_from != tail_trace::Clock::time_point{}) {
        const auto end=tail_trace::Clock::now();
        tail_trace::event("host-encode",trace_frame,g_commands.size(),card_work,tail_encode_from,end);
    }
    // Publishing owner channels and the ordered composition can be CPU-only.
    // QueueWriteBuffer stages immutable copies for the next real submission;
    // no empty command buffer, GPU credit or fence is needed for an EE tick.
    std::shared_ptr<CaptureReadback::Result> pixels;
    if(finished && capture && enc) {
        const auto &image=capture->image;
        pixels=g_capture_readback.encode(enc,image.color,image.width,image.height,
            image.scale,image.x_scale,render_source_frame(),capture->cached.first_tile);
    }
    const bool gpu_work=pixels || (card_work && hw::scene_encoded_work());
    if (card_work && !enc) ++source_recording_stats.logical_turns;
    if (enc && !gpu_work) ++source_recording_stats.empty_encoders;
    post::Job job;
    if (gpu_work) {
        job.scene_prefix=card_work ? hw::take_scene_prefix_receipt() : nullptr;
        job.capture=pixels;
        job.trace_route=capture ? "capture" : "source-scene-post";
        job.trace_frame=trace_frame;
        job.trace_commands=finished ? g_commands.size() : 0;
        job.frontier_frame=trace ? trace->frame : 0;
        job.frontier_serial=trace ? trace->serial : 0;
    } else encoder.reset();
    if(finished && source_work) {
        // Even a refused/unreferenced canvas can have assigned atlas slots.
        // Retire dirty slot data before advancing the source serial, so a
        // later glyph hit never observes an uninitialized or overwritten tile.
        if(source_stage!=SourceStage::uploaded) {
            report_source_memory();
            g_outline_atlas.upload(g_device,g_cache);
        }
        if(card_work)hw::scene_submitted();
        g_commands={};
        ++g_serial;
        g_param_records.clear();
        g_arena.clear();
        source_stage=SourceStage::unprepared;
    }
    if(gpu_work) {
        // Recording/publication can throw before a worker owns the encoder.
        // Keep its receipt local too, so no unissued slot retains stale work.
        auto &slot=post::slot();
        slot=std::move(job);
        slot.enc=encoder.release();
        ++source_recording_stats.device_turns;
        ++g_submits;
        if(wt::g_on)++wt::g_submits;
        post::go(slot);
    }
    // Publish the mapping only after its promise has a submission owner.
    if(pixels)capture->cached.rgb=std::move(pixels);
    // A logical-only prefix can finish while recording credits are occupied.
    // Keep the capture at the head until its pack has an encoder and receipt.
    if(capture && !capture->cached.rgb)return SourceProgress::more;
    return finished ? SourceProgress::complete : SourceProgress::more;
}

void submit() {
    submit_until(PresentationClock::time_point::max());
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void service_capture_readbacks() {
    // The returned handoff receipt transfers the submission registry back to
    // the render owner. Never visit it concurrently with post::run.
    if(g_device && post::try_idle())g_live_submissions.service_captures();
}

void wait_idle() {
    flush_all();
    submit();
    post::drain();
    const auto submission=g_live_submissions.last;
    if (submission) at1VkDevicePoll(g_device,true,&submission);
    require_live_device();
    g_live_submissions.collect();
}

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail::wt {

Scope::Scope(Kind k) : kind(k) {
        if (!g_on) return;
        from = std::chrono::steady_clock::now();
        if (k!=kEncoder) cpu_from = cpu_ticks();
    }

Scope::~Scope() {
        if (!g_on) return;
        if (kind!=kEncoder) g_cpu[kind] += cpu_ticks() - cpu_from;
        g_ns[kind] += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
        ++g_calls[kind];
    }

} // namespace ps2::renderer::gpu::detail::wt

namespace ps2::renderer::gpu::detail {

unsigned LiveStep::threshold_ms() {
        static const unsigned value = [] {
            const char *s = std::getenv("AT1_GPU_LIVE_TRACE_MS");
            if (!s || !*s) return 0u;
            char *end = nullptr;
            const auto ms = std::strtoul(s, &end, 10);
            return end == s || *end || ms > 60000 ? 0u : static_cast<unsigned>(ms);
        }();
        return value;
    }

LiveStep::~LiveStep() {
        if (!threshold_ms()) return;
        const auto end=Clock::now();
        const double ms = std::chrono::duration<double, std::milli>(end - start).count();
        if (ms < threshold_ms()) return;
        if (tail_trace::defer_slow_steps()) {
            tail_trace::slow_journal().add(names[phase],route,frame,commands,queued,start,end);
            return;
        }

        static std::array<std::atomic<unsigned>, count> slow{}, stall{};
        const auto n = slow[phase].fetch_add(1, std::memory_order_relaxed) + 1;
        // A severe stall after many ordinary paced presents must not be
        // hidden by the sampling rate. Cap these extra records per phase.
        if (n > 20 && n % 100 &&
            (ms < 50.0 || stall[phase].fetch_add(1, std::memory_order_relaxed) >= 32)) return;
        std::fprintf(stderr, "[gpu-live] phase=%s route=%s context_frame=%llu commands=%llu indexed_before=%u ms=%.3f slow=%u\n",
                     names[phase], route, static_cast<unsigned long long>(frame),
                     static_cast<unsigned long long>(commands), queued, ms, n);
    }

void LiveSubmissions::service_captures() {
        g_capture_readback.retire_released();
        hw::retire_world_uv_releases();
        captures.service([](std::uint64_t target) {
            const auto completed=at1VkDeviceObserveCompletedPrefix(g_device,target);
            require_live_device();
            return completed;
        });
    }

void LiveSubmissions::capture_submitted(At1VkSubmissionIndex fence,const std::shared_ptr<CaptureReadback::Result> &capture) {
        capture->submitted.set_value(fence);
        captures.track(fence,capture);
    }

void LiveSubmissions::bind_queue() {
        g_window_payload_pool.clear();
        captures.clear();
        ++epoch;
        size=next=0;
        last=completed=0;
    }

void LiveSubmissions::retire_through(At1VkSubmissionIndex index) {
        // A successful completion for this queue also completes its prefix.
        if (index<=completed || index>last) return;
        completed=index;
        while (size && fences[(next+limit-size)%limit]<=completed) --size;
    }

void LiveSubmissions::collect() {
        // Vulkan already owns the fence and observes it during the existing
        // polls. Reuse that completed prefix without another callback ring,
        // callback allocation or GPU query for every renderer submission.
        const auto done=std::min(last,at1VkDeviceGetCompletedSubmissionIndex(g_device));
        if (done>completed && done<last) partial_retirements.fetch_add(1,std::memory_order_relaxed);
        retire_through(done);
        service_captures();
    }

bool LiveSubmissions::available() {
        require_live_device();
        const auto budget = g_present_capture.armed() ? capture_limit : limit;
        if (size >= budget) {
            collect();
            if (size >= budget) poll();
        }
        return size < budget;
    }

void LiveSubmissions::admit(const char *route, std::uint64_t frame) {
        if (available()) return;
        const auto budget = g_present_capture.armed() ? capture_limit : limit;
        while (size >= budget) {
            const LiveStep step{LiveStep::fence, route, frame, 0, size};
            const auto oldest = fences[(next + limit - size) % limit];
            hitch_history::mark("wait-for-submission", route, frame, oldest, epoch);
            at1VkDevicePoll(g_device, true, &oldest);
            require_live_device();
            collect();
            waits.fetch_add(1, std::memory_order_relaxed);
            if (step.tail.begin != tail_trace::Clock::time_point{})
                tail_trace::event("oldest-fence-index",frame,oldest,epoch,step.tail.begin,tail_trace::Clock::now());
        }
    }

At1VkSubmissionIndex LiveSubmissions::submit(At1VkCommandBuffer cmd, const char *route, std::uint64_t frame,
                              std::uint64_t commands, SurfaceWorker *surface) {
        if (!cmd) {
            ::ps2::terminal_log::report("[gpu] Vulkan renderer recording failed: route=%s frame=%llu\n", route,
                static_cast<unsigned long long>(frame));
            exit_failed_presentation();
        }
        return submit(std::span(&cmd,1),route,frame,commands,surface);
    }

At1VkSubmissionIndex LiveSubmissions::submit(std::span<const At1VkCommandBuffer> batch, const char *route, std::uint64_t frame,
                              std::uint64_t commands, SurfaceWorker *surface) {
        // Vulkan owns the submission fence. An error may have executed part of
        // the batch, so it cannot be retried or acknowledged as a picture.
        const LiveStep step{LiveStep::queue, route, frame, commands, size};
        const auto fence = surface ? at1VkSubmitWithAdmission(g_device,batch.size(),batch.data(),SurfaceWorker::admitted,surface) :
            at1VkSubmit(g_device,batch.size(),batch.data());
        hitch_history::mark("submission-index", route, frame, fence, epoch);
        require_live_device(); // a returned submit may have reported terminal loss via its callback
        if (!fence) {
            ::ps2::terminal_log::report("[gpu] Vulkan renderer submission failed: route=%s frame=%llu\n", route,
                static_cast<unsigned long long>(frame));
            exit_failed_presentation();
        }
        if (step.tail.begin != tail_trace::Clock::time_point{})
            tail_trace::event("submission-index",frame,fence,epoch,step.tail.begin,tail_trace::Clock::now());
        if (tail_trace::range().first) [[unlikely]] draw_trace::pending().submit(g_device,fence,batch);
        last=fence;
        fences[next] = fence;
        next = (next + 1) % limit;
        ++size;
        collect();
        return fence;
    }

void LiveSubmissions::poll() {
        at1VkDevicePoll(g_device, false, nullptr);
        require_live_device();
        collect();
    }

} // namespace ps2::renderer::gpu::detail
