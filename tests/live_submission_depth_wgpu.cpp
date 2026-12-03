// Production submission policy against real headless Vulkan/Vulkan. No surface,
// scanout, game, or timing threshold; changing backlog does not change payload.
#include <at1/hal.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>

namespace ps2::terminal_log {
template<class... Args> void report(const char *, Args...) {}
}

namespace {
At1HalDevice g_device;
At1HalQueue g_queue;
std::atomic<unsigned> errors{};
namespace host_presentation { using Clock = std::chrono::steady_clock; }
struct CaptureGate { bool active{}; bool armed() const { return active; } } g_present_capture;
namespace tail_trace {
using Clock = std::chrono::steady_clock;
std::pair<unsigned,unsigned> range() { return {}; }
template<class... Args> void event(Args...) {}
}
namespace draw_trace {
struct SubmissionAudit {
    void submit(std::span<const At1HalCommandBuffer>) {}
};
SubmissionAudit pending() { return {}; }
}
namespace hitch_history {
template<class... Args> void mark(Args...) {}
}
struct LiveStep {
    enum Phase { fence, queue };
    struct Tail { tail_trace::Clock::time_point begin{}; } tail;
    LiveStep(Phase, const char *, std::uint64_t, std::uint64_t, unsigned) {}
};
struct PayloadPool {
    void clear() {}
    void submitted(At1HalSubmissionIndex) {}
} g_window_payload_pool;
[[noreturn]] void exit_failed_presentation() { std::abort(); }

void require(bool ok, const char *reason) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", reason);
        std::abort();
    }
}
void require_live_device() { require(!errors.load(), "Vulkan error/device loss"); }

#include "live_submission_policy.hpp"


void check_prefix_retirement() {
    LiveSubmissions state;
    state.bind_queue();
    state.last = LiveSubmissions::limit();
    state.size = LiveSubmissions::limit();
    state.next = state.size % state.fences.size();
    for (unsigned i=0; i<state.size; ++i) state.fences[i] = i+1;

    state.retire_through(0);
    state.retire_through(state.last+1);
    require(state.completed == 0 && state.size == state.last, "out-of-range fence retired live capacity");
    state.retire_through(1);
    require(state.completed == 1 && state.size == state.last-1, "completed fence did not retire its exact prefix");
    state.retire_through(1);
    require(state.completed == 1 && state.size == state.last-1, "duplicate fence freed another credit");
}

}

int main() {
    check_prefix_retirement();
    const auto *flag = std::getenv("AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA");
    const bool late_admission = !flag || !*flag || std::strcmp(flag, "1") == 0;
    auto descriptor = AT1_HAL_CONTEXT_DESCRIPTOR_INIT;
    descriptor.backends = At1HalInstanceBackend_Vulkan;
    descriptor.flags = At1HalInstanceFlag_Validation;
    const auto instance = at1HalCreateContext(&descriptor);
    require(instance, "Vulkan instance");
    auto opts = AT1_HAL_ADAPTER_OPTIONS_INIT;
    opts.backendType = At1HalBackendType_Vulkan;
    const auto adapter = at1HalSelectAdapter(instance, &opts);
    require(adapter, "Vulkan adapter");
    auto dd = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    dd.uncapturedErrorCallbackInfo.callback = [](At1HalDevice const *, At1HalErrorType, At1HalStringView, void *) {
        ++errors;
    };
    g_device = at1HalOpenDevice(adapter, &dd);
    require(g_device, "Vulkan device");
    g_queue = at1HalDeviceGetQueue(g_device);
    g_live_submissions.bind_queue();

    constexpr unsigned frames = 48, bytes = 128*1024;
    auto bd = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    bd.size = bytes;
    bd.usage = At1HalBufferUsage_CopySrc | At1HalBufferUsage_CopyDst;
    auto src = at1HalDeviceCreateBuffer(g_device, &bd);
    auto pattern = [](unsigned frame, unsigned word) { return (frame*65537u) ^ (word*2246822519u); };
    std::array<std::uint32_t, bytes/4> data;
    bd.size = frames*bytes;
    bd.usage = At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead;
    auto dst = at1HalDeviceCreateBuffer(g_device, &bd);
    auto submit = [&](unsigned frame, unsigned copies, bool admit_after_encode = false) {
        auto enc = at1HalBeginEncoding(g_device, nullptr);
        // A fixed transfer burst, repeated identically at each depth, gives
        // the backend a chance to keep multiple submissions outstanding.
        for (unsigned copy=0; copy<copies; ++copy)
            at1HalEncoderCopyBufferToBuffer(enc, src, 0, dst, frame*bytes, bytes);
        auto cmd = at1HalEncoderFinish(enc, nullptr);
        if (admit_after_encode) g_live_submissions.admit();
        const auto expected = g_live_submissions.last + 1;
        require(g_live_submissions.submit(cmd) == expected, "staging or recording emitted a separate submission");
        at1HalCommandBufferRelease(cmd);
        at1HalEncoderRelease(enc);
    };
    unsigned peak = 0, spare = 0;
    for (unsigned frame=0; frame<frames; ++frame) {
        const bool capture = frame % 8 == 7;
        g_present_capture.active = capture;
        // Reuse the same range while older submissions may still read it.
        for (unsigned word=0; word<bytes/4; ++word) data[word]=pattern(frame, word);
        at1HalQueueWriteBuffer(g_queue, src, 0, data.data(), bytes);
        if (frame % 8 == 0) {
            // Fixed optional workload, after the prior capture retired.
            // Optional submit must itself leave room for the canonical one.
            require(g_live_submissions.try_spare(), "idle optional credit unavailable");
            submit(frame, 1);
            require(g_live_submissions.size < LiveSubmissions::limit(), "optional work consumed canonical reserve");
            ++spare;
        }
        const bool overlap = !capture && late_admission;
        if (!overlap) g_live_submissions.admit();
        submit(frame, 64, overlap);
        const auto pending = g_live_submissions.size;
        require(pending <= (capture ? LiveSubmissions::capture_limit : LiveSubmissions::limit()),
                "capacity or exact-capture admission exceeded budget");
        peak = std::max(peak, pending);
        if (capture) {
            require(!g_live_submissions.try_spare(), "optional work admitted during capture");
            // Complete the captured source's exact physical submission, not
            // a later credit. The actual MapAsync readback uses the same queue.
            const auto fence = g_live_submissions.last;
            at1HalDevicePoll(g_device, true, &fence);
            require_live_device();
            g_live_submissions.poll();
            require(g_live_submissions.completed == fence, "capture fence not retired exactly");
        }
    }
    bool mapped = false;
    auto mc = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    mc.userdata1 = &mapped;
    mc.callback = [](At1HalMapAsyncStatus status, At1HalStringView, void *p) {
        require(status == At1HalMapAsyncStatus_Success, "readback mapping");
        *static_cast<bool *>(p) = true;
    };
    at1HalBufferMapAsync(dst, At1HalMapMode_Read, 0, bd.size, mc);
    while (!mapped) at1HalDevicePoll(g_device, true, nullptr);
    g_live_submissions.poll();
    require(!g_live_submissions.size && spare == frames/8, "no spare observed, or queue not drained");
    auto actual = static_cast<const std::uint32_t *>(at1HalBufferGetConstMappedRange(dst, 0, bd.size));
    require(actual, "missing mapped readback");
    std::uint64_t digest = 14695981039346656037ull;
    for (unsigned frame=0; frame<frames; ++frame) {
        for (unsigned word=0; word<bytes/4; ++word) {
            const auto value = *actual++;
            require(value == pattern(frame, word), "wrong payload/readback order");
            digest = (digest ^ value) * 1099511628211ull;
        }
    }
    at1HalBufferUnmap(dst);
    at1HalBufferRelease(dst);
    at1HalBufferRelease(src);
    at1HalQueueRelease(g_queue);
    at1HalDeviceRelease(g_device);
    at1HalAdapterRelease(adapter);
    at1HalContextRelease(instance);
    require_live_device();
    std::printf("PASS depth=%u digest=%llx peak=%u waits=%llu partial=%llu optional=%u overlap=%u\n",
                LiveSubmissions::limit(), static_cast<unsigned long long>(digest), peak,
                static_cast<unsigned long long>(g_live_submissions.waits.load()),
                static_cast<unsigned long long>(g_live_submissions.partial_retirements.load()),
                spare, unsigned(late_admission));
}
