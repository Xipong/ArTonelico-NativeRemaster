"""Add identical, opt-in instrumentation to an isolated historical game source tree.

Check every anchor before writing either file. An unsupported renderer version
fails here instead of silently omitting a clock, a drain, or a drawable.
"""
from pathlib import Path

from gpu_overlay import DISPLAY_OWNERS, transform_display

GPU = Path('upstream/runtime/runtime/src/render/gpu/gpu.cpp')
WORKER = GPU.with_name("surface_worker.hpp")
WINDOW = Path('upstream/runtime/host/window.cpp')
HEADER = Path('upstream/runtime/host/retail_workload_clock.hpp')
WINDOW_MODULES = tuple(WINDOW.parent / 'window' / (name + '.cpp')
                       for name in ('pacing', 'audio', 'presentation'))


def window_owners(tree):
    return list(WINDOW_MODULES) if (tree / WINDOW_MODULES[0]).is_file() else [WINDOW]



def transform(which, source, software):
    prefix = ('#include "../../../../host/retail_workload_clock.hpp"\n' if which in ('gpu', 'worker')
              else '#include "../retail_workload_clock.hpp"\n' if which.startswith('window-')
              else '#include "retail_workload_clock.hpp"\n')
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
        # The ordinary scheduler keeps the selected source available until its
        # last recorded output returns from WSI. Ingest never drives Present.
        edit('bool scheduled_picture_available() {', """bool scheduled_picture_available() {
    const auto &clock=::at1::workload_clock::images();
    if (clock.active && !clock.due(g_picture.frame)) return false;""")
        split_surface = 'void collect_display() {' in source
        before_hold = '        collect_display();\n' if split_surface else ''
        edit('bool capture_source_pending() {', """bool capture_source_pending() {
    const auto &clock=::at1::workload_clock::images();
    if (clock.active) {
""" + before_hold + """        if (g_picture.available && clock.due(g_picture.frame)) return true;
    }""")
        # The historical benchmark arm may return its WSI receipt on the
        # window thread. Both arms consume a recorded row at real completion.
        index = 'image.index' if split_surface else 'index'
        frame = 'frame' if split_surface else 'g_picture.frame'
        capture = f'    if (g_present_capture.pending()) g_present_capture.complete(g_device,{index},shown);'
        edit(capture, capture + f"""
    if (g_replay_output_capture.pending()) g_replay_output_capture.complete(g_device,{index},shown);
    auto &clock=::at1::workload_clock::images();
    if (clock.active) {{
        if (!shown || !clock.due({frame})) ::at1::workload_clock::fail("recorded present failed");
        ++clock.i;
    }}""")
        if not split_surface:
            acquire = '        at1VkSurfaceGetCurrentTexture(g_surface,true,&drawable);'
            edit(acquire, acquire + '\n        if (drawable.texture) ++::at1::workload_clock::wsi_acquired;')
            present = '        result=at1VkSurfacePresent(g_surface);'
            edit(present, present + '\n        if (result == At1VkStatus_Success) ++::at1::workload_clock::wsi_presented;')
        # The newer trace records the post-acquire host sample instant as well.
        # Preserve that same instant for both the trace and the native clock.
        instant = 'sample_host' if 'const auto sample_host=PresentationClock::now();' in source else 'PresentationClock::now()'
        sample = f'const auto sample=visual::clock.sample({instant},!exact_time);'
        edit(sample, 'const auto &test_clock=::at1::workload_clock::images();\n    ' + sample.removeprefix('const ') + '''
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
std::uint64_t workload_visual_completed{};
bool workload_queue_timing() {
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_VK_QUEUE_TIMING");
        return value && std::strcmp(value,"1")==0;
    }();
    return enabled;
}
}''')
        edit('void finish_visual_output() {','''void finish_visual_output() {
    ::at1::workload_clock::images().finish();
    if (g_device && workload_queue_timing()) {
        if (!at1VkDevicePoll(g_device,true,nullptr)) ::at1::workload_clock::fail("visual queue retirement failed");
        workload_visual_completed=at1VkDeviceGetCompletedSubmissionIndex(g_device);
    }''')
        edit(finish + '\n' + release, finish + r'''
    if (workload_queue_timing()) {
        std::fprintf(stderr,"[workload-queue-retired] visual=%llu final=%llu acquired=%llu presented=%llu returned=%llu\n",
            static_cast<unsigned long long>(workload_visual_completed),
            static_cast<unsigned long long>(at1VkDeviceGetCompletedSubmissionIndex(g_device)),
            ::at1::workload_clock::wsi_acquired.load(), ::at1::workload_clock::wsi_presented.load(),
            ::at1::workload_clock::wsi_returned.load());
    }
    std::fprintf(stderr,"[workload-wsi-retired] acquired=%llu presented=%llu returned=%llu\n",
        ::at1::workload_clock::wsi_acquired.load(), ::at1::workload_clock::wsi_presented.load(),
        ::at1::workload_clock::wsi_returned.load());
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
        capture_usage = ('config.usage = At1VkTextureUsage_ColorAttachment | g_present_capture.extra_usage();'
                         if 'config.usage = At1VkTextureUsage_ColorAttachment |' in source
                         else 'config.usage |= g_present_capture.extra_usage();')
        edit(capture_usage, capture_usage + '''
        if(g_replay_output_directory) {
            config.usage |= At1VkTextureUsage_CopySrc;
        }''')
        # The overlay also runs against the original eight-word presentation ABI.
        if ('const auto params=retained_blit_params(g_picture,drawable.texture);' in source or
                'const auto params=retained_blit_params(g_picture);' in source):
            blit_args = 'params'
        elif 'retained_blit_words(g_picture,words);' in source:
            blit_args = 'words'
        else:
            raise ValueError('Unsupported presentation parameter owner')
        edit('    const auto pending=g_pending_present_source.exchange(0);','''    if(g_replay_output_directory) {
            const auto ordinal=test_clock.i+1;
            if(g_replay_every_output || std::find(g_replay_output_indices.begin(),g_replay_output_indices.end(),ordinal)!=g_replay_output_indices.end()) {
                if(!test_clock.active) ::at1::workload_clock::fail("display ordinal requires a verified sample plan");
                const auto directory=std::string(g_replay_output_directory)+"/"+std::to_string(ordinal);
                g_replay_output_capture.select_scene_texture(directory,g_picture.frame,nullptr);
                g_replay_output_capture.encode(g_device,image_encoder.get(),drawable.texture,g_picture.frame,''' + blit_args + ''',g_video_limits.maxBufferSize);
            }
        }
        const auto pending=g_pending_present_source.exchange(0);''')
    elif which == 'worker':
        acquire = '                at1VkSurfaceGetCurrentTexture(surface_, true, &acquisition_.image);'
        edit(acquire, acquire + '\n                workload_acquisition_.acquired(acquisition_.image.texture);')
        present = '                completion_.status = at1VkSurfacePresent(surface_);'
        edit(present, present + '\n                workload_acquisition_.presented(submitted_, completion_.status == At1VkStatus_Success);')
        edit('    bool receipt_retired_{};', '''    bool receipt_retired_{};
    bool workload_shutdown_{};
    ::at1::workload_clock::WsiAcquisition workload_acquisition_;''')
        edit('    ~SurfaceWorker() {\n        wait();', '''    ~SurfaceWorker() {
        wait();
        workload_shutdown_ = true;''')
        edit('    void begin_submission(At1VkSurface surface, At1VkTexture image) {', '''    void begin_submission(At1VkSurface surface, At1VkTexture image) {
        workload_acquisition_.require(image);''')
        edit('    void discard(At1VkTexture drawable) {', '''    void discard(At1VkTexture drawable) {
        workload_acquisition_.require(drawable);''')
        edit('                if (stale.image.texture) at1VkTextureRelease(stale.image.texture);', '''                if (stale.image.texture) {
                    workload_acquisition_.require(stale.image.texture);
                    at1VkTextureRelease(stale.image.texture);
                    workload_acquisition_.returned(stale.image.texture,
                        phase == Phase::configuring ? "configuring" : phase == Phase::replacing ? "replacing" : "discarding",
                        workload_shutdown_ ? "shutdown" : phase == Phase::configuring ? "configure" :
                        phase == Phase::replacing ? "replace" : "cancelled");
                }''')
    elif which in ('window', 'window-pacing', 'window-audio', 'window-presentation'):
        if which in ('window', 'window-pacing'):
            measured_deadline = 'void wait_until(std::uint64_t target, std::uint64_t frequency) {'
            single_source_clock = measured_deadline in source
            if not single_source_clock:
                measured_deadline = 'void wait_until(std::uint64_t target) {'
            edit(measured_deadline, measured_deadline + '\n    ::at1::workload_clock::LimiterWait measured_wait;')
            frame_time, frame_sites = ('started', 1) if single_source_clock else ('audio_seconds()', 2)
            edit(f'g_pipe->frame({frame_time});',
                 f"::at1::workload_clock::audio().event('F',0,{frame_time},nullptr,"
                 "[](double stamp){g_pipe->frame(stamp);});", frame_sites)
            pacing_wait = ('finished - started', 1) if single_source_clock else ('waited', 2)
            menu_sites = 2 if 'void on_vblank() {' in source else 1
            for elapsed, count in (pacing_wait, ('audio_seconds() - since', menu_sites)):
                original = f'g_pipe->note_wait({elapsed});'
                edit(original, f"::at1::workload_clock::audio().event('W', 0, {elapsed}, nullptr, "
                               "[](double duration){g_pipe->note_wait(duration);});", count)
        if which in ('window', 'window-audio'):
            edit('g_pipe->push(samples, frames, now);',"::at1::workload_clock::audio().event('P',unsigned(frames),now,nullptr,[&](double stamp){g_pipe->push(samples, frames, stamp);},samples);")
            edit('g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), mix_beep);',
                 """::at1::workload_clock::audio().event('C',unsigned(length),audio_seconds(),stream,[&](double stamp){
        g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, stamp, mix_beep);
    });""")
            edit('void finish_audio() {\n    stop_audio_output();','void finish_audio() {\n    ::at1::workload_clock::audio().before_close();\n    stop_audio_output();\n    ::at1::workload_clock::audio().finish();')
        if which in ('window', 'window-presentation'):
            # The render owner can still replay paced images after the EE exits.
            close = '    // Read the native display while the scene still owns its selected surface.'
            edit(close, '    std::fprintf(stderr, "[workload-cost] limiter_cpu_ns=%llu\\n",\n'
                 '                 ::at1::workload_clock::limiter_cpu_ns.load());\n' + close)
            edit('const bool drain_diagnostic_sources = want_native_snapshot || want_present_capture ||','const bool drain_diagnostic_sources = ::at1::workload_clock::images().active || want_native_snapshot || want_present_capture ||')
    else:
        raise ValueError(which)
    return s


def gpu_owners(tree):
    return (GPU,) if (tree / GPU).is_file() else DISPLAY_OWNERS


def install(tree, software):
    owners = gpu_owners(tree)
    gpu = ({GPU: transform("gpu", (tree / GPU).read_text(), software)} if owners == (GPU,) else
           transform_display({path: (tree / path).read_text() for path in owners}, software, transform))
    worker = transform("worker", (tree / WORKER).read_text(), software) if (tree / WORKER).exists() else None
    windows = {path: transform("window" if path == WINDOW else "window-" + path.stem,
                               (tree / path).read_text(), software)
               for path in window_owners(tree)}
    with (tree / HEADER).open("xb") as target:
        target.write(Path(__file__).with_name("clock.hpp").read_bytes())
    if worker is not None:
        (tree / WORKER).write_text(worker)
    for path, content in gpu.items():
        (tree / path).write_text(content)
    for path, content in windows.items():
        (tree / path).write_text(content)
