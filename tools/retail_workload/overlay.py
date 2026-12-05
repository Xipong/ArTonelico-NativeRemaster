"""Add identical, opt-in instrumentation to an isolated historical game source tree.

Check every anchor before writing either file. An unsupported renderer version
fails here instead of silently omitting a clock, a drain, or a drawable.
"""
from pathlib import Path

GPU = Path('upstream/runtime/runtime/src/render/gpu/gpu.cpp')
WINDOW = Path('upstream/runtime/host/window.cpp')
HEADER = Path('upstream/runtime/host/retail_workload_clock.hpp')


def transform(which, source, software):
    prefix = '#include "../../../../host/retail_workload_clock.hpp"\n' if which == 'gpu' else '#include "retail_workload_clock.hpp"\n'
    s = prefix + source

    def edit(before, after, count=1):
        nonlocal s
        if s.count(before) != count:
            raise ValueError(f'Unsupported {which} owner at {before!r}: expected {count} matching anchors')
        s = s.replace(before, after)

    if which == 'gpu':
        if software:
            restricted = 'const bool software_probe = !target && std::getenv("AT1_TEST_SOFTWARE_ADAPTER") != nullptr;'
            edit(restricted, restricted.replace('!target && ', ''))
        edit('    if (!g_scheduled_presentation) {\n        post::drain();', '''    auto &test_clock = ::at1::workload_clock::images();
    if (test_clock.active) {
        if (!g_scheduled_presentation) ::at1::workload_clock::fail("requires production scheduled renderer");
        if (test_clock.i < test_clock.schedule.size() && test_clock.schedule[test_clock.i].source < frame)
            ::at1::workload_clock::fail("recorded source was missed");
        test_clock.presenting = true;
        while (test_clock.i < test_clock.schedule.size() && test_clock.schedule[test_clock.i].source == frame) {
            const auto result = present_visual(false);
            if (result == PictureAdmission::completed) ++test_clock.i;
            else if (result == PictureAdmission::deferred) {
                ::at1::workload_clock::LimiterWait measured_wait;
                std::this_thread::sleep_for(std::chrono::microseconds(250));
            } else if (result == PictureAdmission::pending)
                std::this_thread::sleep_for(std::chrono::microseconds(250));
            else ::at1::workload_clock::fail("recorded native present refused");
        }
        test_clock.presenting = false;
    } else if (!g_scheduled_presentation) {
        post::drain();''')
        edit('bool scheduled_picture_available() {', """bool scheduled_picture_available() {
    // The replay only owns displays directly admitted for a recorded source.
    // Report idle to the ordinary source/wake wait between those displays.
    if (::at1::workload_clock::images().active && !::at1::workload_clock::images().presenting) return false;""")
        edit('PictureAdmission present_visual(bool exact_time) {\n    require_live_device();', '''PictureAdmission present_visual(bool exact_time) {
    auto &test_clock = ::at1::workload_clock::images();
    if (test_clock.active && !test_clock.presenting) return PictureAdmission::no_work;
    require_live_device();''')
        edit('const auto sample=visual::clock.sample(PresentationClock::now(),!exact_time);', '''auto sample=visual::clock.sample(PresentationClock::now(),!exact_time);
    if (test_clock.active) {
        const auto recorded = test_clock.schedule[test_clock.i];
        if (recorded.source != g_picture.frame || recorded.epoch != sample.epoch)
            ::at1::workload_clock::fail("recorded picture provenance differs");
        sample.time_ns = recorded.game_ns;
    }''')
        # Historical builds finalized the query pools before renderer/surface teardown.
        finish = '    at1VkFinishQueueTiming(g_device);'
        release = '    release(g_device,at1VkDeviceRelease);'
        early = 'void finish_visual_output() {\n' + finish
        if early in s:
            edit(early, 'void finish_visual_output() {')
            edit(release, finish + '\n' + release)
        edit('namespace ps2::renderer::gpu {', '''namespace ps2::renderer::gpu {
namespace {
std::uint64_t workload_acquired{}, workload_presented{}, workload_visual_completed{};
bool workload_queue_timing() {
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_VK_QUEUE_TIMING");
        return value && std::strcmp(value,"1")==0;
    }();
    return enabled;
}
}''')
        # Every successful native acquisition produces a public texture. The runner
        # also requires one successful Present for each visual journal entry.
        acquire = '        at1VkSurfaceGetCurrentTexture(g_surface,true,&drawable);'
        edit(acquire, acquire + '\n        if (drawable.texture) ++workload_acquired;')
        present = '        result=at1VkSurfacePresent(g_surface);'
        edit(present, present + '\n        if (result==At1VkStatus_Success) ++workload_presented;')
        edit('void finish_visual_output() {','''void finish_visual_output() {
    ::at1::workload_clock::images().finish();
    if (g_device && workload_queue_timing()) {
        if (!at1VkDevicePoll(g_device,true,nullptr)) ::at1::workload_clock::fail("visual queue retirement failed");
        workload_visual_completed=at1VkDeviceGetCompletedSubmissionIndex(g_device);
    }''')
        edit(finish + '\n' + release, finish + r'''
    if (workload_queue_timing()) {
        std::fprintf(stderr,"[workload-queue-retired] visual=%llu final=%llu acquired=%llu presented=%llu\n",
            static_cast<unsigned long long>(workload_visual_completed),
            static_cast<unsigned long long>(at1VkDeviceGetCompletedSubmissionIndex(g_device)),
            static_cast<unsigned long long>(workload_acquired), static_cast<unsigned long long>(workload_presented));
    }
''' + release)

        edit('present_capture::Capture g_present_capture;', '''present_capture::Capture g_replay_output_capture;
    const bool g_replay_every_output=std::getenv("AT1_TEST_EVERY_OUTPUT")!=nullptr;
    const char *g_replay_output_directory=std::getenv("AT1_TEST_OUTPUT_CAPTURE_DIR");
    const auto g_replay_output_indices=[] {
        std::vector<unsigned long long> indices;
        if(const char *s=std::getenv("AT1_TEST_OUTPUT_CAPTURES")) {
            while(*s) {
                char *end=nullptr; const auto value=std::strtoull(s,&end,10);
                if(end==s || (*end && *end!=',')) ::at1::workload_clock::fail("malformed display ordinals");
                indices.push_back(value);
                s=*end ? end+1 : end;
            }
        }
        return indices;
    }();
    present_capture::Capture g_present_capture;''')
        edit('config.usage |= g_present_capture.extra_usage();','''config.usage |= g_present_capture.extra_usage();
        if(g_replay_output_directory) {
            config.usage |= At1VkTextureUsage_CopySrc;
        }''')
        edit('    const auto pending=g_pending_present_source.exchange(0);','''    if(g_replay_output_directory) {
            const auto ordinal=test_clock.i+1;
            if(g_replay_every_output || std::find(g_replay_output_indices.begin(),g_replay_output_indices.end(),ordinal)!=g_replay_output_indices.end()) {
                if(!test_clock.active) ::at1::workload_clock::fail("display ordinal requires a verified sample plan");
                const auto directory=std::string(g_replay_output_directory)+"/"+std::to_string(ordinal);
                g_replay_output_capture.select_scene_texture(directory,g_picture.frame,nullptr);
                g_replay_output_capture.encode(g_device,image_encoder.get(),drawable.texture,g_picture.frame,words,g_video_limits.maxBufferSize);
            }
        }
        const auto pending=g_pending_present_source.exchange(0);''')
        edit('    if (g_present_capture.pending()) g_present_capture.complete(g_device,index,shown);','''    if (g_present_capture.pending()) g_present_capture.complete(g_device,index,shown);
        if (g_replay_output_capture.pending()) g_replay_output_capture.complete(g_device,index,shown);''')
    elif which == 'window':
        edit('void wait_until(std::uint64_t target) {', '''void wait_until(std::uint64_t target) {
    ::at1::workload_clock::LimiterWait measured_wait;''')
        # The render owner can still replay paced images after the EE exits.
        close = '    // Read the native display while the scene still owns its selected surface.'
        edit(close, '''    std::fprintf(stderr, "[workload-cost] limiter_cpu_ns=%llu\\n",
                 ::at1::workload_clock::limiter_cpu_ns.load());
''' + close)
        edit('g_pipe->frame(audio_seconds());',"::at1::workload_clock::audio().event('F',0,audio_seconds(),nullptr,[](double stamp){g_pipe->frame(stamp);});",2)
        # Adaptive tempo subtracts time spent in host pacing and menus. These
        # durations affect the PCM even when push/render timestamps agree.
        for elapsed in ('waited', 'audio_seconds() - since'):
            original = f'g_pipe->note_wait({elapsed});'
            edit(original, f"::at1::workload_clock::audio().event('W', 0, {elapsed}, nullptr, "
                           "[](double duration){g_pipe->note_wait(duration);});", 2)
        edit('g_pipe->push(samples, frames, now);',"::at1::workload_clock::audio().event('P',unsigned(frames),now,nullptr,[&](double stamp){g_pipe->push(samples, frames, stamp);},samples);")
        edit('g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), mix_beep);',
             """::at1::workload_clock::audio().event('C',unsigned(length),audio_seconds(),stream,[&](double stamp){
        g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, stamp, mix_beep);
    });""")
        edit('void finish_audio() {\n    stop_audio_output();','void finish_audio() {\n    ::at1::workload_clock::audio().before_close();\n    stop_audio_output();\n    ::at1::workload_clock::audio().finish();')
        edit('const bool drain_diagnostic_sources = want_native_snapshot || want_present_capture ||','const bool drain_diagnostic_sources = ::at1::workload_clock::images().active || want_native_snapshot || want_present_capture ||')
    else:
        raise ValueError(which)
    return s


def install(tree, software):
    gpu = transform("gpu", (tree / GPU).read_text(), software)
    window = transform("window", (tree / WINDOW).read_text(), software)
    with (tree / HEADER).open("xb") as target:
        target.write(Path(__file__).with_name("clock.hpp").read_bytes())
    (tree / GPU).write_text(gpu)
    (tree / WINDOW).write_text(window)
