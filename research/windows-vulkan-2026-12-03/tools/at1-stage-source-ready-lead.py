"""Apply the source-ready Vulkan timing experiment to its isolated checkout."""

from pathlib import Path
import sys


root = Path(sys.argv[1])


def edit(relative, changes):
    path = root / relative
    source = path.read_text(encoding='utf-8')
    for before, after in changes:
        if source.count(before) != 1:
            raise ValueError(f'Expected one anchor in {relative}: {before!r}')
        source = source.replace(before, after)
    path.write_text(source, encoding='utf-8')


edit('upstream/runtime/host/presentation.hpp', [(
'''    Clock::time_point original_deadline(Clock::time_point stamp,Clock::duration nominal,std::uint64_t epoch) const {
        std::lock_guard lock(mutex_);
        return original_deadline_locked(stamp,nominal,epoch);
    }
    bool begin_original(Clock::time_point stamp,Clock::duration nominal,std::uint64_t epoch,
                        Clock::time_point now=Clock::now()) {
        std::lock_guard lock(mutex_);
        const auto due=original_deadline_locked(stamp,nominal,epoch);''',
'''    Clock::time_point original_deadline(Clock::time_point stamp,Clock::duration nominal,std::uint64_t epoch,
                                        Clock::duration lead={}) const {
        std::lock_guard lock(mutex_);
        return original_deadline_locked(stamp,nominal,epoch,lead);
    }
    bool begin_original(Clock::time_point stamp,Clock::duration nominal,std::uint64_t epoch,
                        Clock::time_point now=Clock::now(),Clock::duration lead={}) {
        std::lock_guard lock(mutex_);
        const auto due=original_deadline_locked(stamp,nominal,epoch,lead);'''), (
'''                                                std::uint64_t epoch) const {
        if (matches_original_rate(nominal,epoch)) return stamp;''',
'''                                                std::uint64_t epoch,Clock::duration lead) const {
        if (matches_original_rate(nominal,epoch)) {
            if (lead>Clock::duration{} && lead<nominal && lead<stamp.time_since_epoch()) return stamp-lead;
            return stamp;
        }'''), (
'''        unsigned playout_ticks{};
    };
    void defer''',
'''        unsigned playout_ticks{};
        bool clock_only_wait{};
    };
    void defer'''), (
'''                            Clock::duration nominal_source_period,Clock::time_point observed={}) {''',
'''                            Clock::duration nominal_source_period,Clock::time_point observed={},
                            bool clock_only_wait=false) {'''), (
'''            source,{natural+nominal_source_period*delay_ticks,nominal_source_period,natural,epoch,delay_ticks}};''',
'''            source,{natural+nominal_source_period*delay_ticks,nominal_source_period,natural,epoch,delay_ticks,
                    clock_only_wait && !delay_ticks && (config&original_clock)!=0}};''')])


edit('upstream/runtime/host/window.cpp', [(
'''    void post(std::uint64_t target = 0, std::uint64_t frequency = 0) const {''',
'''    void post(std::uint64_t target = 0, std::uint64_t frequency = 0, bool clock_only_wait = false) const {'''), (
'''            host_presentation::source_edge.time_motion_source(epoch, source, natural, nominal, observed);''',
'''            host_presentation::source_edge.time_motion_source(epoch, source, natural, nominal, observed, clock_only_wait);'''), (
'''    const auto wait_clock = [&](std::uint64_t period, std::uint64_t frequency) {
        const auto target = g_simulation_clock.deadline(SDL_GetPerformanceCounter(), period);
        if (staged) staged->post(target, frequency);''',
'''    const auto wait_clock = [&](std::uint64_t period, std::uint64_t frequency, bool clock_only_wait) {
        const auto target = g_simulation_clock.deadline(SDL_GetPerformanceCounter(), period);
        if (staged) staged->post(target, frequency, clock_only_wait);'''), (
'''        const auto period = host_simulation::Clock::steered_period(frequency, ps2::g_options.pal, g_pipe->queued_ms());
        wait_clock(period, frequency);''',
'''        const auto queued = g_pipe->queued_ms();
        const auto period = host_simulation::Clock::steered_period(frequency, ps2::g_options.pal, queued);
        // The producer cannot add more audio while it waits on this clock.
        wait_clock(period, frequency, queued <= host_simulation::Clock::audio_ceiling_ms);'''), (
'''    wait_clock(period, frequency);
}''',
'''    wait_clock(period, frequency, !g_audio.id());
}''')])


edit('upstream/runtime/runtime/src/render/gpu/gpu.cpp', [(
'''PresentationClock::time_point original_surface_deadline(const RetainedPicture &picture) {
    const auto &timing=picture.original_timing;
    return host_presentation::boundary.original_deadline(timing.deadline,timing.nominal_period,timing.epoch);
}
bool begin_source_surface(const RetainedPicture &picture,bool original) {
    if (!original) return host_presentation::begin();
    const auto &timing=picture.original_timing;
    return host_presentation::boundary.begin_original(timing.deadline,timing.nominal_period,timing.epoch);
}''',
'''PresentationClock::duration original_surface_lead(const RetainedPicture &picture);
PresentationClock::time_point original_surface_deadline(const RetainedPicture &picture) {
    const auto &timing=picture.original_timing;
    return host_presentation::boundary.original_deadline(timing.deadline,timing.nominal_period,timing.epoch,
                                                          original_surface_lead(picture));
}
bool begin_source_surface(const RetainedPicture &picture,bool original) {
    if (!original) return host_presentation::begin();
    const auto &timing=picture.original_timing;
    return host_presentation::boundary.begin_original(timing.deadline,timing.nominal_period,timing.epoch,
                                                       PresentationClock::now(),original_surface_lead(picture));
}'''), (
'''constexpr auto source_acquire_lead=std::chrono::milliseconds(4);''',
'''PresentationClock::duration original_surface_lead(const RetainedPicture &picture) {
    using namespace std::chrono;
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_VULKAN_SOURCE_LEAD_QA");
        return value && std::strcmp(value,"1")==0;
    }();
    const auto &timing=picture.original_timing;
    constexpr auto ntsc_period=duration_cast<PresentationClock::duration>(nanoseconds(16'666'666));
    if (!enabled || !timing.clock_only_wait || timing.nominal_period!=ntsc_period ||
        host_presentation::interpolation_hz() || !g_surface_width || !g_surface_height ||
        !picture.source_viewport_matches || !picture.texture_scene || retained_acquire.needs_configuration()) return {};
    const auto key=retained_acquire_key(picture,true);
    if (key.token!=picture.pointer_source || !can_start_retained_acquire(key)) return {};
    return ceil<PresentationClock::duration>(nanoseconds(4'166'667));
}

constexpr auto source_acquire_lead=std::chrono::milliseconds(4);'''), (
'''    if (pending==picture.frame && clocked_original(picture) && now<picture.original_timing.deadline)
        return false;
    const bool eligible=host_presentation::source_edge.eligible(picture.frame);''',
'''    bool eligible=host_presentation::source_edge.eligible(picture.frame);
    if (pending==picture.frame && clocked_original(picture) && (!eligible || now<picture.original_timing.deadline)) {
        const auto stamp=picture.original_timing.deadline;
        const auto lead=original_surface_lead(picture);
        const auto &timing=picture.original_timing;
        const auto due=lead==PresentationClock::duration{} ? stamp :
            host_presentation::boundary.original_deadline(stamp,timing.nominal_period,timing.epoch,lead);
        if (now<due) return false;
        if (!eligible && due<stamp) {
            // The input snapshot already belongs to this immutable source.
            // The early turn is optional while the submit owner or GPU credit is busy.
            if (!post::try_idle()) {
                post::request_idle_wake();
                return false;
            }
            if (g_live_submissions.size>=g_live_submissions.limit()) return false;
            eligible=true;
        }
    }'''), (
'''        // Wake the owner to retire a stale drawable. A matching original
        // still needs its simulation edge even if the driver finished early.''',
'''        // Wake the owner to retire a stale drawable. A matching original
        // still needs an eligible source turn even if the driver finished early.''')])


edit('tools/windows_private_launch.ps1', [(
'''"AT1_GPU_SUBMISSION_DEPTH_QA","AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA"''',
'''"AT1_GPU_SUBMISSION_DEPTH_QA","AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA","AT1_VULKAN_SOURCE_LEAD_QA"''')])


edit('tests/rendering/presentation/native_host_pacing_cpu.cpp', [(
'''struct Post { std::uint64_t at, target, frequency; };''',
'''struct Post { std::uint64_t at, target, frequency; bool clock_only_wait; };'''), (
'''    void post(std::uint64_t target = 0, std::uint64_t hz = 0) const {
        posts.push_back({counter, target, hz});''',
'''    void post(std::uint64_t target = 0, std::uint64_t hz = 0, bool clock_only_wait = false) const {
        posts.push_back({counter, target, hz, clock_only_wait});'''), (
'''            assert(posts.back().at <= posts.back().target);''',
'''            assert(posts.back().at <= posts.back().target && posts.back().clock_only_wait);'''), (
'''    assert(!pipe.full() && posts.size() == 1 && posts[0].frequency == 0);''',
'''    assert(!pipe.full() && posts.size() == 1 && posts[0].frequency == 0 && !posts[0].clock_only_wait);'''), (
'''    assert(posts.back().frequency == frequency);
    std::puts''',
'''    assert(posts.back().frequency == frequency && !posts.back().clock_only_wait);

    g_simulation_clock = {};
    use_audio_clock = false;
    drains_audio = true;
    pipe.queued = host_simulation::Clock::audio_ceiling_ms + 2;
    pace(&post);
    assert(posts.back().frequency == frequency && !posts.back().clock_only_wait);
    std::puts''')])


edit('tests/rendering/presentation/gpu_present_slow_fixture.hpp', [(
'''enum class HeldPreparation {''',
'''void verify_vulkan_source_lead(const ps2::renderer::gpu::DisplaySource &src) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    constexpr std::uint64_t first=2510;
    constexpr auto period=16'666'666ns, lead=4'166'667ns;
    const auto first_stamp=PresentationClock::time_point(10s);
    const auto advance=[](PresentationClock::time_point t) {
        fake::time_ns=duration_cast<nanoseconds>(t.time_since_epoch()).count();
    };
    static std::atomic<unsigned> wakes{};
    const auto wait_for_worker=[](unsigned count) {
        const auto limit=system_clock::now()+3s;
        while (wakes<count && system_clock::now()<limit) std::this_thread::yield();
        check(wakes==count,"Vulkan source lead worker did not return its drawable");
    };
    fake::slow_fixture=true;
    g_shader_backend="vulkan";
    g_present_mode=At1HalPresentMode_Fifo;
    g_surface_target.kind=SurfaceTarget::Win32;
    hp::set_interpolation_hz(0);
    hp::boundary.configure(60);
    hp::source_edge.configure_motion(0,0,true);
    at1::window_ui::publish_display({1280,720,1280,720,5});
    set_scheduled_presentation(true,+[] { ++wakes; });
    set_scheduled_surface_visible(true);
    g_live_submissions.bind_queue();

    const auto stage=[&](std::uint64_t frame,PresentationClock::time_point stamp,bool clock_only_wait) {
        advance(stamp-8ms);
        hp::source_edge.defer(frame);
        hp::source_edge.time_motion_source(hp::source_edge.timing_epoch(),frame,stamp,period,{},clock_only_wait);
        check(present(src,published_frame(frame)),"timed source did not reach the native queue");
        post::drain();
    };
    for (unsigned i=0;i<2;++i) {
        const auto frame=first+i;
        const auto stamp=first_stamp+period*i;
        const auto due=stamp-lead;
        stage(frame,stamp,true);
        check(scheduled_source_deadline()==due && hp::source_edge.original_timing(frame).deadline==stamp,
              "source lead lost its bounded phase or rewrote the EE stamp");
        advance(due-1ns);
        check(present_scheduled_picture(false,false)==PictureAdmission::no_work && fake::events().size()==i,
              "Vulkan lead admitted a source before the shifted turn");
        advance(due);
        check(!hp::source_edge.eligible(frame) && present_scheduled_picture(false,false)==PictureAdmission::pending,
              "sealed original did not start its drawable on the shifted turn");
        wait_for_worker(i+1);
        check(present_scheduled_picture(false,false)==PictureAdmission::completed,
              "ready drawable could not show the exact source before its EE edge");
        fake::expect_ack(i+1,frame,true);
        advance(stamp);
        check(hp::source_edge.release(frame),"early Present changed the EE gate");
        check(present_scheduled_picture(false,false)==PictureAdmission::no_work && fake::presents==int(i+1),
              "EE release repeated an original already shown early");
    }

    const auto third_stamp=first_stamp+period*2;
    stage(first+2,third_stamp,false);
    advance(third_stamp-lead);
    check(scheduled_source_deadline()==third_stamp && present_scheduled_picture(false,false)==PictureAdmission::no_work,
          "source with an unproved EE wait began an early turn");
    advance(third_stamp);
    check(present_scheduled_picture(false,false)==PictureAdmission::no_work && hp::source_edge.release(first+2),
          "source without clock-only timing bypassed its EE gate");
    check(present_scheduled_picture(false,false)==PictureAdmission::pending,"nominal source did not acquire");
    wait_for_worker(3);
    check(present_scheduled_picture(false,false)==PictureAdmission::completed,"nominal source did not present");
    fake::expect_ack(3,first+2,true);

    const auto fourth_stamp=first_stamp+period*3;
    stage(first+3,fourth_stamp,true);
    advance(fourth_stamp-lead);
    check(present_scheduled_picture(false,false)==PictureAdmission::pending,"fourth source did not acquire");
    wait_for_worker(4);
    hp::source_edge.configure_motion(0);
    hp::source_edge.configure_motion(0,0,true);
    fake::discard_for_resize=true;
    check(present_scheduled_picture(false,false)==PictureAdmission::deferred && fake::presents==3 && !fake::outstanding_image,
          "drawable from the old presentation epoch was shown");
    fake::discard_for_resize=false;
    set_scheduled_presentation(false);
    fake::expect_ack(4,first+3,false);
    check(fake::acquisitions==4 && fake::texture_releases==4,"Vulkan source lead leaked an acquired image");
    std::puts("Vulkan source lead: exact early ACK, nominal wait and stale drawable PASS");
}

enum class HeldPreparation {''')])


edit('tests/rendering/presentation/gpu_present_ack_cpu.cpp', [(
'''            if (argc==3 && std::string_view(argv[1])=="vulkan-early-acquire") {''',
'''            if (std::string_view(argv[1])=="vulkan-source-lead") { verify_vulkan_source_lead(src); return 0; }
            if (argc==3 && std::string_view(argv[1])=="vulkan-early-acquire") {''')])


edit('tests/rendering/presentation/test_gpu_present_ack.py', [(
'''    env.pop('AT1_VULKAN_EARLY_ACQUIRE_QA', None)
    if args and args[0] == 'vulkan-early-acquire':
        env['AT1_VULKAN_EARLY_ACQUIRE_QA'] = '1'
''',
'''    env.pop('AT1_VULKAN_EARLY_ACQUIRE_QA', None)
    env.pop('AT1_VULKAN_SOURCE_LEAD_QA', None)
    if args and args[0] == 'vulkan-early-acquire':
        env['AT1_VULKAN_EARLY_ACQUIRE_QA'] = '1'
    if args and args[0] == 'vulkan-source-lead':
        env['AT1_VULKAN_SOURCE_LEAD_QA'] = '1'
'''), (
'''    def test_worker_timing_is_opt_in(self):''',
'''    def test_vulkan_source_lead_shows_only_exact_sealed_originals(self):
        proc = self.run_case(self.binary, 0, 'vulkan-source-lead')
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('Vulkan source lead: exact early ACK, nominal wait and stale drawable PASS', proc.stdout)

    def test_worker_timing_is_opt_in(self):''')])


edit('docs/rendering/presentation/presentation-timing.md', [(
'''До завершения запроса обработчик читает задания из render-очереди до''',
'''При `AT1_VULKAN_SOURCE_LEAD_QA=1` готовый оригинал Windows Vulkan/FIFO
с точным снимком ввода может уйти в Present на 4,167 мс раньше игрового
дедлайна. Этот эксперимент применим к штатной частоте 60 Гц без интерполяции
при ожидании только игрового таймера. После публикации снимка EE не ждёт
изменения GPU-квитанции. Игровые часы, аудиопотолок, очередь исходных токенов
и условия завершения Present сохраняются. В `[source-clock]` `stamp_ns`
остаётся исходным сроком, а `cap_ns` показывает фактический допуск.

До завершения запроса обработчик читает задания из render-очереди до''')])
