"""Observe the native display owners and the real WSI worker in place."""
from pathlib import Path

DISPLAY = Path('upstream/runtime/runtime/src/render/gpu/display')
DEVICE = DISPLAY / 'device.cpp'
SURFACE = DISPLAY / 'surface.cpp'
PRESENTATION = DISPLAY / 'presentation.cpp'
STATE = DISPLAY / 'state.cpp'
STATE_HEADER = DISPLAY / 'state.hpp'
WORKER = Path('upstream/runtime/core/runtime/src/render/gpu/surface_worker.hpp')
GPU_OWNERS = (DEVICE, SURFACE, PRESENTATION, STATE, STATE_HEADER, WORKER)


def observe_worker(edit):
    edit(WORKER, '#pragma once', '#pragma once\n#include "retail_workload_clock.hpp"')
    acquire = ('                at1VkSurfaceGetCurrentTexture(surface_, true, &acquisition_.image);\n'
               '                acquisition_.elapsed = Clock::now() - start;')
    edit(WORKER, acquire, acquire + '\n                workload_acquisition_.acquired(acquisition_.image.texture);')
    present = ('                completion_.status = at1VkSurfacePresent(surface_);\n'
               '                completion_.returned = Clock::now();')
    edit(WORKER, present, present + '\n                workload_acquisition_.presented(submitted_, completion_.status == At1VkStatus_Success);')
    edit(WORKER, '    bool receipt_retired_{};', '''    bool receipt_retired_{};
    bool workload_shutdown_{};
    ::at1::workload_clock::WsiAcquisition workload_acquisition_;''')
    edit(WORKER, '    ~SurfaceWorker() {\n        wait();', '''    ~SurfaceWorker() {
        wait();
        workload_shutdown_ = true;''')
    edit(WORKER, '    void begin_submission(At1VkSurface surface, At1VkTexture image) {', '''    void begin_submission(At1VkSurface surface, At1VkTexture image) {
        workload_acquisition_.require(image);''')
    edit(WORKER, '    void discard(At1VkTexture drawable) {', '''    void discard(At1VkTexture drawable) {
        workload_acquisition_.require(drawable);''')
    edit(WORKER, '                if (stale.image.texture) at1VkTextureRelease(stale.image.texture);', '''                if (stale.image.texture) {
                    workload_acquisition_.require(stale.image.texture);
                    at1VkTextureRelease(stale.image.texture);
                    workload_acquisition_.returned(stale.image.texture,
                        phase == Phase::configuring ? "configuring" : phase == Phase::replacing ? "replacing" : "discarding",
                        workload_shutdown_ ? "shutdown" : phase == Phase::configuring ? "configure" :
                        phase == Phase::replacing ? "replace" : "cancelled");
                }''')


def observe_gpu(edit, software):
    observe_worker(edit)
    edit(STATE_HEADER, '#pragma once', '#pragma once\n#include "../../../../../host/retail_workload_clock.hpp"')
    declaration = 'extern present_capture::Capture g_present_capture;'
    edit(STATE_HEADER, declaration, declaration + '''
extern present_capture::Capture g_replay_output_capture;
extern const char *g_replay_output_directory;
inline std::uint64_t workload_visual_completed{};
inline bool workload_queue_timing() {
    const auto *value=std::getenv("AT1_VK_QUEUE_TIMING");
    return value && std::strcmp(value,"1")==0;
}''')
    edit(STATE, 'present_capture::Capture g_present_capture;', '''present_capture::Capture g_present_capture;
present_capture::Capture g_replay_output_capture;
const char *g_replay_output_directory=std::getenv("AT1_TEST_OUTPUT_CAPTURE_DIR");''')
    usage = 'config.usage = At1VkTextureUsage_ColorAttachment | g_present_capture.extra_usage();'
    edit(SURFACE, usage, usage + '''
    if (g_replay_output_directory) config.usage |= At1VkTextureUsage_TransferSrc;''')
    # Only the disposable workload tree may opt a window into the offscreen
    # device policy. This keeps the production surface and its WSI path intact.
    restricted = 'descriptor.preference = device_preference(descriptor.surface);'
    edit(DEVICE, restricted, restricted.replace('descriptor.surface', 'nullptr') if software else restricted)
    finish = '    at1VkFinishQueueTiming(g_device);'
    release = '    release(g_device,at1VkDeviceRelease);'
    edit(DEVICE, finish + '\n' + release, finish + r'''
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
    observe_presentation(edit)


def observe_presentation(edit):
    # Hold a source through its last recorded output. Advance only at WSI completion.
    edit(PRESENTATION, 'bool scheduled_picture_available() {', '''bool scheduled_picture_available() {
    const auto &clock=::at1::workload_clock::images();
    if (clock.active && !clock.due(g_picture.frame)) return false;''')
    edit(PRESENTATION, 'bool capture_source_pending() {', '''bool capture_source_pending() {
    const auto &clock=::at1::workload_clock::images();
    if (clock.active) {
        collect_display();
        if (g_picture.available && clock.due(g_picture.frame)) return true;
    }''')
    capture = '    if (g_present_capture.pending()) g_present_capture.complete(g_device,image.index,shown);'
    edit(PRESENTATION, capture, capture + '''
    if (g_replay_output_capture.pending()) g_replay_output_capture.complete(g_device,image.index,shown);
    auto &clock=::at1::workload_clock::images();
    if (clock.active) {
        if (!shown || !clock.due(frame)) ::at1::workload_clock::fail("recorded present failed");
        ++clock.i;
    }''')
    instant = 'const auto sample_host=PresentationClock::now();\n    '
    sample = 'const auto sample=visual::clock.sample(sample_host,!exact_time);'
    edit(PRESENTATION, instant + sample, instant + sample.removeprefix('const ') + '''
    const auto &test_clock=::at1::workload_clock::images();
    if (test_clock.active) {
        const auto recorded = test_clock.schedule.at(test_clock.i);
        if (recorded.source != g_picture.frame || recorded.epoch != sample.epoch)
            ::at1::workload_clock::fail("recorded picture provenance differs");
        sample.time_ns = recorded.game_ns;
    }''')
    edit(PRESENTATION, 'void finish_visual_output() {', '''void finish_visual_output() {
    ::at1::workload_clock::images().finish();
    if (g_device && workload_queue_timing()) {
        if (!at1VkDevicePoll(g_device,true,nullptr)) ::at1::workload_clock::fail("visual queue retirement failed");
        workload_visual_completed=at1VkDeviceGetCompletedSubmissionIndex(g_device);
    }''')
    params = '    const auto params=retained_blit_params(g_picture,drawable.texture());'
    edit(PRESENTATION, params, params)
    pending = '    const auto pending=g_pending_present_source.exchange(0);'
    edit(PRESENTATION, pending, '''    if (g_replay_output_directory) {
        static const bool every=std::getenv("AT1_TEST_EVERY_OUTPUT")!=nullptr;
        static const auto indices=[] {
            std::vector<unsigned long long> values;
            if (const char *s=std::getenv("AT1_TEST_OUTPUT_CAPTURES")) {
                while (*s) {
                    char *end=nullptr;
                    const auto value=std::strtoull(s,&end,10);
                    if (end==s || (*end && *end!=',')) ::at1::workload_clock::fail("malformed display ordinals");
                    values.push_back(value);
                    s=*end ? end+1 : end;
                }
            }
            return values;
        }();
        const auto ordinal=test_clock.i+1;
        if (every || std::find(indices.begin(),indices.end(),ordinal)!=indices.end()) {
            if (!test_clock.active) ::at1::workload_clock::fail("display ordinal requires a verified sample plan");
            const auto directory=std::string(g_replay_output_directory)+"/"+std::to_string(ordinal);
            g_replay_output_capture.select_scene_texture(directory,g_picture.frame,nullptr);
            g_replay_output_capture.encode(g_device,image_encoder.get(),drawable.texture(),g_picture.frame,params,g_video_limits.maxBufferSize);
        }
    }
''' + pending)
