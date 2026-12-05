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


tests = 'tests/rendering/presentation/'
edit(tests + 'gpu_present_ack_cpu.cpp', [
    ('''            if (const std::string_view scenario=argv[1]; scenario.starts_with("vulkan-fifo-acquire")) {''', '''            if (argc==3 && std::string_view(argv[1])=="vulkan-early-acquire") {
                verify_vulkan_early_acquire(src,argv[2]); return 0;
            }
            if (const std::string_view scenario=argv[1]; scenario.starts_with("vulkan-fifo-acquire")) {'''),
])
edit(tests + 'gpu_present_slow_fixture.hpp', [
    ('''enum class HeldPreparation {''', '''void verify_vulkan_early_acquire(const ps2::renderer::gpu::DisplaySource &src,std::string_view scenario) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    constexpr std::uint64_t frame=2501;
    constexpr auto period=16'666'666ns;
    const auto due=PresentationClock::time_point(10s);
    const auto advance=[](PresentationClock::time_point t) {
        fake::time_ns=duration_cast<nanoseconds>(t.time_since_epoch()).count();
    };
    static std::atomic<unsigned> wakes{};
    const auto wait_for_worker=[](unsigned count) {
        const auto limit=system_clock::now()+3s;
        while (wakes<count && system_clock::now()<limit) std::this_thread::yield();
        check(wakes==count,"acquire worker did not return the exact drawable");
    };
    fake::slow_fixture=true;
    g_shader_backend="vulkan";
    g_present_mode=At1HalPresentMode_Fifo;
    g_surface_target.kind=SurfaceTarget::Win32;
    hp::boundary.configure(60);
    hp::source_edge.configure_motion(0,0,true);
    at1::window_ui::publish_display({1280,720,1280,720,5});
    set_scheduled_presentation(true,+[] { ++wakes; });
    set_scheduled_surface_visible(true);
    g_live_submissions.bind_queue();
    advance(due-8ms);
    hp::source_edge.defer(frame);
    hp::source_edge.time_motion_source(hp::source_edge.timing_epoch(),frame,due,period);
    check(present(src,published_frame(frame)),"original did not reach the native queue");
    const auto wake=scheduled_source_acquire_wake();
    check(wake==due-4ms && !prepare_scheduled_source_drawable() && !fake::acquisitions,
          "acquire escaped its bounded lead");
    advance(wake);
    const auto prior_waits=fake::waited.size();
    const auto cmd=reinterpret_cast<At1HalCommandBuffer>(12);
    At1HalSubmissionIndex first=0;
    if (scenario=="credit") {
        fake::queue_empty=false;
        first=g_live_submissions.submit(cmd);
        g_live_submissions.submit(cmd);
        check(!prepare_scheduled_source_drawable() && fake::waited.size()==prior_waits,
              "speculative acquire waited on a saturated live submission budget");
        fake::complete_work(first);
    }
    auto &gate=fake::native_acquire;
    gate.block=scenario=="late";
    check(prepare_scheduled_source_drawable(),"ready exact original did not start pre-acquisition");
    if (scenario=="late") {
        {
            std::unique_lock lock(gate.mutex);
            check(gate.cv.wait_for(lock,3s,[&] { return gate.entered; }),"worker did not enter acquire");
        }
        advance(due);
        check(hp::source_edge.release(frame),"production gate was consumed prematurely");
        check(present_scheduled_picture(false,false)==PictureAdmission::no_work && fake::events().empty(),
              "nominal edge converted unresolved WSI work into a receipt");
        {
            std::lock_guard lock(gate.mutex);
            gate.release=true;
            gate.block=false;
            gate.cv.notify_all();
        }
    }
    wait_for_worker(1);
    if (scenario!="late") {
        check(scheduled_source_deadline()==due && !scheduled_picture_available() &&
              present_scheduled_picture(false,false)==PictureAdmission::no_work && fake::events().empty() &&
              hp::boundary.deadline()==PresentationClock::time_point{},
              "finished acquire spent a source turn or produced a receipt before nominal admission");
        if (scenario=="resize") {
            fake::discard_for_resize=true;
            resize_surface(1024,768);
            fake::discard_for_resize=false;
            check(fake::surface_configures==1 && fake::texture_releases==1 && !fake::outstanding_image,
                  "old swapchain retained the pre-acquired image after resize");
            check(prepare_scheduled_source_drawable(),"source could not acquire the replacement swapchain");
            wait_for_worker(2);
        }
        if (scenario=="epoch") {
            hp::source_edge.configure_motion(0);
            hp::source_edge.configure_motion(0,0,true);
            fake::discard_for_resize=true;
            check(present_scheduled_picture(false,false)==PictureAdmission::deferred &&
                  fake::events().empty() && fake::texture_releases==1 && !fake::outstanding_image,
                  "old timing epoch presented its prefetched image");
            fake::discard_for_resize=false;
            set_scheduled_presentation(false);
            fake::expect_ack(1,frame,false);
            std::puts("Vulkan early acquire: stale timing epoch discarded PASS");
            return;
        }
        advance(due);
        check(!scheduled_picture_available(),"finished acquire bypassed the EE source edge");
        check(hp::source_edge.release(frame),"production gate was consumed prematurely");
    }
    if (scenario=="credit") {
        g_live_submissions.submit(cmd);
        check(present_scheduled_picture(false,false)==PictureAdmission::pending &&
              fake::events().empty() && fake::waited.size()==prior_waits,
              "ready drawable submitted without a live credit");
        fake::queue_empty=true;
    }
    check(present_scheduled_picture(false,false)==PictureAdmission::completed,
          "a ready drawable missed the exact admitted source");
    fake::expect_ack(1,frame,true);
    check(fake::presents==1 && fake::acquisitions==1+int(scenario=="resize") &&
          fake::texture_releases==fake::acquisitions && fake::waited.size()==prior_waits,
          "early acquire lost a drawable, repeated a present, or blocked on credit");
    set_scheduled_presentation(false);
    std::puts("Vulkan early acquire: lead, exact admission and drawable lifetime PASS");
}

enum class HeldPreparation {'''),
])
edit(tests + 'test_gpu_present_ack.py', [
    ('''    env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
    if depth is not None:''', '''    env.pop('AT1_VULKAN_EARLY_ACQUIRE_QA', None)
    if args and args[0] == 'vulkan-early-acquire':
        env['AT1_VULKAN_EARLY_ACQUIRE_QA'] = '1'
    env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
    if depth is not None:'''),
    ('''    def test_device_loss_during_worker_acquire_fails_its_exact_source(self):''', '''    def test_early_win32_vulkan_acquire_preserves_admission_and_retirement(self):
        for scenario in ('due', 'late', 'resize', 'credit', 'epoch'):
            with self.subTest(scenario=scenario):
                proc = self.run_case(self.binary, 0, 'vulkan-early-acquire', scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('Vulkan early acquire:', proc.stdout)

    def test_device_loss_during_worker_acquire_fails_its_exact_source(self):'''),
])
edit('tests/test_host_presentation.py', [
    ('''hp::Clock::time_point deadline{}, original_due{};''', '''hp::Clock::time_point deadline{}, original_due{}, acquire_wake{};'''),
    ('''struct PreparedOriginal { hp::Clock::time_point deadline; };''', '''hp::Clock::time_point scheduled_source_acquire_wake() { return acquire_wake; }
struct PreparedOriginal { hp::Clock::time_point deadline; };'''),
    ('''    deadline=hp::Clock::now()+3500us;
    assert(wait_for_original_deadline(false,9) && target==103500us && !waited_for_marker && passive_wait);''', '''    deadline=hp::Clock::now()+3500us;
    acquire_wake=hp::Clock::now()+1500us;
    assert(wait_for_original_deadline(false,9) && target==101500us && !waited_for_marker && passive_wait);
    acquire_wake=hp::Clock::now()-500us;
    assert(wait_for_original_deadline(false,9) && target==103500us && !waited_for_marker && passive_wait);
    acquire_wake={};'''),
])
