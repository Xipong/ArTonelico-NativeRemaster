// Production submission policy against real headless WGPU/Vulkan. No surface,
// scanout, game, or timing threshold; changing backlog does not change payload.
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {
WGPUDevice g_device;
WGPUQueue g_queue;
std::atomic<unsigned> errors{};
namespace host_presentation { using Clock = std::chrono::steady_clock; }
struct CaptureGate { bool active{}; bool armed() const { return active; } } g_present_capture;
struct LiveStep {
    enum Phase { fence, queue };
    LiveStep(Phase, const char *, std::uint64_t, std::uint64_t, unsigned) {}
};

void require(bool ok, const char *reason) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", reason);
        std::abort();
    }
}
void require_live_device() { require(!errors.load(), "WGPU error/device loss"); }

#include "live_submission_policy.hpp"

template<class T> struct Reply { T handle{}; bool done{}; };

void check_receipts() {
    using Verdict = LiveSubmissions::Verdict;
    LiveSubmissions state;
    // Mirror a backend with undispatched receipts: use exact fence IDs and
    // deliberately withhold delivery. No fake poll, indexed wait, or submit.
    state.bind_queue();
    auto &stale = state.receipts[0];
    stale.epoch = state.epoch;
    stale.fence = 1;
    stale.verdict.store(Verdict::waiting);
    state.bind_queue();
    state.last = LiveSubmissions::limit;
    state.next = 0;
    state.size = LiveSubmissions::limit;
    for (unsigned i=0; i<state.size; ++i) state.fences[i] = i+1;
    auto &now = state.receipts[1];
    now.epoch = state.epoch;
    now.fence = state.last;
    stale.verdict.store(Verdict::success);
    now.verdict.store(Verdict::failed);
    state.collect();
    require(state.completed == 0 && state.size == state.last, "stale/failed receipt retired live capacity");
    now.fence = 1;
    now.verdict.store(Verdict::success);
    state.collect();
    require(state.completed == 1 && state.size == state.last-1 &&
            state.partial_retirements.load() == 1, "exact prefix retirement failed");
}
}

int main() {
    check_receipts();
    WGPUInstanceExtras extras{};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = WGPUInstanceBackend_Vulkan;
    extras.flags = WGPUInstanceFlag_Validation;
    auto descriptor = WGPU_INSTANCE_DESCRIPTOR_INIT;
    descriptor.nextInChain = &extras.chain;
    const auto instance = wgpuCreateInstance(&descriptor);
    require(instance, "WGPU instance");
    auto opts = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    opts.backendType = WGPUBackendType_Vulkan;
    Reply<WGPUAdapter> adapter;
    auto ac = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    ac.mode = WGPUCallbackMode_AllowProcessEvents;
    ac.userdata1 = &adapter;
    ac.callback = [](WGPURequestAdapterStatus status, WGPUAdapter handle, WGPUStringView, void *p, void *) {
        auto &reply = *static_cast<Reply<WGPUAdapter> *>(p);
        reply.handle = status == WGPURequestAdapterStatus_Success ? handle : nullptr;
        reply.done = true;
    };
    wgpuInstanceRequestAdapter(instance, &opts, ac);
    while (!adapter.done) wgpuInstanceProcessEvents(instance);
    require(adapter.handle, "Vulkan adapter");
    Reply<WGPUDevice> dev;
    auto dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType, WGPUStringView, void *, void *) {
        ++errors;
    };
    auto dc = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dc.mode = WGPUCallbackMode_AllowProcessEvents;
    dc.userdata1 = &dev;
    dc.callback = [](WGPURequestDeviceStatus status, WGPUDevice handle, WGPUStringView, void *p, void *) {
        auto &reply = *static_cast<Reply<WGPUDevice> *>(p);
        reply.handle = status == WGPURequestDeviceStatus_Success ? handle : nullptr;
        reply.done = true;
    };
    wgpuAdapterRequestDevice(adapter.handle, &dd, dc);
    while (!dev.done) wgpuInstanceProcessEvents(instance);
    g_device = dev.handle;
    require(g_device, "WGPU device");
    g_queue = wgpuDeviceGetQueue(g_device);
    g_live_submissions.bind_queue();

    constexpr unsigned frames = 48, bytes = 128*1024;
    auto bd = WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size = frames*bytes;
    bd.usage = WGPUBufferUsage_CopySrc;
    bd.mappedAtCreation = true;
    auto src = wgpuDeviceCreateBuffer(g_device, &bd);
    auto pattern = [](unsigned frame, unsigned word) { return (frame*65537u) ^ (word*2246822519u); };
    auto data = static_cast<std::uint32_t *>(wgpuBufferGetMappedRange(src, 0, bd.size));
    require(data, "input buffer mapping");
    for (unsigned frame=0; frame<frames; ++frame)
        for (unsigned word=0; word<bytes/4; ++word) *data++ = pattern(frame, word);
    wgpuBufferUnmap(src);
    bd.mappedAtCreation = false;
    bd.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    auto dst = wgpuDeviceCreateBuffer(g_device, &bd);
    auto submit = [&](unsigned frame, unsigned copies) {
        auto enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        // A fixed transfer burst, repeated identically at each depth, gives
        // the backend a chance to keep multiple submissions outstanding.
        for (unsigned copy=0; copy<copies; ++copy)
            wgpuCommandEncoderCopyBufferToBuffer(enc, src, frame*bytes, dst, frame*bytes, bytes);
        auto cmd = wgpuCommandEncoderFinish(enc, nullptr);
        g_live_submissions.submit(cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    };
    unsigned peak = 0, spare = 0;
    for (unsigned frame=0; frame<frames; ++frame) {
        const bool capture = frame % 8 == 7;
        g_present_capture.active = capture;
        if (frame % 8 == 0) {
            // Fixed optional workload, after the prior capture retired.
            // Optional submit must itself leave room for the canonical one.
            require(g_live_submissions.try_spare(), "idle optional credit unavailable");
            submit(frame, 1);
            require(g_live_submissions.size < LiveSubmissions::limit, "optional work consumed canonical reserve");
            ++spare;
        }
        g_live_submissions.admit();
        submit(frame, 64);
        const auto pending = g_live_submissions.size;
        require(pending <= (capture ? LiveSubmissions::capture_limit : LiveSubmissions::limit),
                "capacity or exact-capture admission exceeded budget");
        peak = std::max(peak, pending);
        if (capture) {
            require(!g_live_submissions.try_spare(), "optional work admitted during capture");
            // Complete the captured source's exact physical submission, not
            // a later credit. The actual MapAsync readback uses the same queue.
            const auto fence = g_live_submissions.last;
            wgpuDevicePoll(g_device, true, &fence);
            require_live_device();
            g_live_submissions.poll();
            require(g_live_submissions.completed == fence, "capture fence not retired exactly");
        }
    }
    bool mapped = false;
    auto mc = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    mc.mode = WGPUCallbackMode_AllowProcessEvents;
    mc.userdata1 = &mapped;
    mc.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *p, void *) {
        require(status == WGPUMapAsyncStatus_Success, "readback mapping");
        *static_cast<bool *>(p) = true;
    };
    wgpuBufferMapAsync(dst, WGPUMapMode_Read, 0, bd.size, mc);
    while (!mapped) wgpuDevicePoll(g_device, true, nullptr);
    g_live_submissions.poll();
    require(!g_live_submissions.size && spare == frames/8, "no spare observed, or queue not drained");
    auto actual = static_cast<const std::uint32_t *>(wgpuBufferGetConstMappedRange(dst, 0, bd.size));
    require(actual, "missing mapped readback");
    std::uint64_t digest = 14695981039346656037ull;
    for (unsigned frame=0; frame<frames; ++frame) {
        for (unsigned word=0; word<bytes/4; ++word) {
            const auto value = *actual++;
            require(value == pattern(frame, word), "wrong payload/readback order");
            digest = (digest ^ value) * 1099511628211ull;
        }
    }
    wgpuBufferUnmap(dst);
    wgpuBufferRelease(dst);
    wgpuBufferRelease(src);
    wgpuQueueRelease(g_queue);
    wgpuDeviceRelease(g_device);
    wgpuAdapterRelease(adapter.handle);
    wgpuInstanceRelease(instance);
    require_live_device();
    std::printf("PASS depth=%u digest=%llx peak=%u waits=%llu partial=%llu optional=%u\n",
                LiveSubmissions::limit, static_cast<unsigned long long>(digest), peak,
                static_cast<unsigned long long>(g_live_submissions.waits.load()),
                static_cast<unsigned long long>(g_live_submissions.partial_retirements.load()), spare);
}
