#pragma once

#include <at1/vulkan.h>
#include "ps2/at1_hitch_history.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace ps2::renderer::gpu {

// One drawable in flight. Only the render owner records into it. The WSI
// thread can wait for the display without owning scene, queue or input state.
class SurfaceWorker {
public:
    using Clock = std::chrono::steady_clock;
    struct Acquisition {
        At1VkSurfaceTexture image = AT1_VK_SURFACE_TEXTURE_INIT;
        Clock::duration elapsed{};
    };
    struct Completion {
        At1VkStatus status{};
        Clock::time_point submitted{},returned{};
        bool retired{};
        std::int64_t native_record_cpu_ns{-1};
    };

    explicit SurfaceWorker(void (*wake)(),void (*dispatch_sent_messages)()=nullptr)
        : wake_(wake), dispatch_sent_messages_(dispatch_sent_messages), thread_([this] { run(); }) {}
    SurfaceWorker(const SurfaceWorker &) = delete;
    ~SurfaceWorker() {
        wait();
        if (auto surface = take_replacement(); surface && *surface) at1VkSurfaceRelease(*surface);
        discard_acquisition();
        wait();
        dispatch(Phase::stop);
        thread_.join();
    }

    void acquire(At1VkSurface surface) {
        if (phase_.load(std::memory_order_acquire) != Phase::idle) return;
        surface_ = surface;
        dispatch(Phase::acquiring);
    }
    bool drawable_ready() const {
        return phase_.load(std::memory_order_acquire)==Phase::acquired;
    }
    std::optional<Acquisition> take_image() { return take_acquisition(Phase::acquired); }
    std::optional<Acquisition> take_failed_acquisition() { return take_acquisition(Phase::failed); }
    // There is exactly one acquired drawable. Its recorder can release the
    // source FIFO while native command recording and admission are pending.
    void begin_submission(At1VkSurface surface, At1VkTexture image) {
        surface_ = surface;
        submitted_ = image;
        receipt_retired_ = false;
        admitted_.store(0, std::memory_order_relaxed);
        phase_.store(Phase::submitting, std::memory_order_release);
    }
    static void admitted(At1VkSubmissionIndex index,void *userdata) {
        static_cast<SurfaceWorker *>(userdata)->admitted_.store(index,std::memory_order_release);
    }
    At1VkSubmissionIndex admission() const {
        return admitted_.load(std::memory_order_acquire);
    }
    void accepted(Clock::time_point time,std::int64_t native_record_cpu_ns=-1) {
        // Queue submission is the last prerequisite for WSI. Publish the
        // ready drawable once, after the driver has accepted its commands.
        completion_.submitted = time;
        completion_.native_record_cpu_ns = native_record_cpu_ns;
        dispatch(Phase::presenting);
    }
    // Configuration can retire an unused image through QueuePresent. Its
    // public texture and the old native handle stay on the WSI owner.
    // A failed acquire must reach the render owner first, even when it
    // returns between a recovery poll and a concurrent resize.
    bool can_update() const {
        const auto phase = phase_.load(std::memory_order_acquire);
        return phase == Phase::idle || phase == Phase::acquired;
    }
    void configure(At1VkSurface surface, const At1VkSurfaceConfiguration &config, std::uint64_t frame = 0) {
        frame_ = frame;
        surface_ = surface;
        config_ = config;
        dispatch(Phase::configuring);
    }
    // Takes ownership of the old public surface. The native window and
    // instance outlive the worker, including final teardown.
    void replace(At1VkSurface old, At1VkInstance instance, At1VkSurfaceDescriptor descriptor, std::uint64_t frame = 0) {
        frame_ = frame;
        surface_ = old;
        instance_ = instance;
        descriptor_ = descriptor;
        dispatch(Phase::replacing);
    }
    std::optional<At1VkSurface> take_replacement() {
        if (phase_.load(std::memory_order_acquire) != Phase::replaced) return {};
        auto surface = std::exchange(surface_, nullptr);
        phase_.store(Phase::idle, std::memory_order_release);
        return surface;
    }
    bool replacing() const {
        const auto phase = phase_.load(std::memory_order_acquire);
        return phase == Phase::replacing || phase == Phase::replaced;
    }
    // Owner-only. Keep an acquisition for the next visible picture: releasing
    // an unused drawable can itself call QueuePresent on the current thread.
    void retire_receipt() { receipt_retired_ = true; }
    std::optional<Completion> take_completion() {
        if (phase_.load(std::memory_order_acquire) != Phase::presented) return {};
        auto result = completion_;
        result.retired = receipt_retired_;
        phase_.store(Phase::idle, std::memory_order_release);
        return result;
    }
    bool busy() const {
        const auto phase = phase_.load(std::memory_order_acquire);
        return phase == Phase::submitting || working(phase);
    }
    void wait() {
        std::unique_lock lock(mutex_);
        if (!dispatch_sent_messages_) {
            changed_.wait(lock, [this] { return !busy(); });
            return;
        }
        // A Windows driver can synchronously message the HWND during WSI.
        // The window owner must dispatch these messages even during teardown.
        while (busy()) {
            lock.unlock();
            dispatch_sent_messages_();
            lock.lock();
            changed_.wait_for(lock,std::chrono::milliseconds(1),[this] { return !busy(); });
        }
    }
    void discard_acquisition() {
        if (auto result = take_image()) discard(result->image.texture);
        else take_failed_acquisition();
    }
    // The owner may release a taken image before recording (e.g. a cancelled
    // admission). On core WSI even this release can submit and wait a fence.
    void discard(At1VkTexture drawable) {
        acquisition_.image.texture = drawable;
        dispatch(Phase::discarding);
    }
private:
    enum class Phase { idle, acquiring, acquired, failed, submitting, presenting, presented, configuring, replacing, replaced, discarding, stop };
    std::optional<Acquisition> take_acquisition(Phase expected) {
        if (phase_.load(std::memory_order_acquire)!=expected) return {};
        auto result=std::exchange(acquisition_, {});
        phase_.store(Phase::idle, std::memory_order_release);
        return result;
    }
    static bool working(Phase phase) {
        return phase == Phase::acquiring || phase == Phase::presenting ||
               phase == Phase::configuring || phase == Phase::replacing || phase == Phase::discarding;
    }
    void dispatch(Phase phase) {
        {
            std::lock_guard lock(mutex_);
            phase_.store(phase, std::memory_order_release);
        }
        changed_.notify_all();
    }
    void run() {
        for (;;) {
            Phase phase;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [&] {
                    phase = phase_.load(std::memory_order_acquire);
                    return working(phase) || phase == Phase::stop;
                });
            }
            if (phase == Phase::stop) return;
            if (phase == Phase::acquiring) {
                const auto start = Clock::now();
                at1VkSurfaceGetCurrentTexture(surface_, true, &acquisition_.image);
                acquisition_.elapsed = Clock::now() - start;
                auto &image=acquisition_.image;
                const bool success=image.status==At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                                   image.status==At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
                if (success && image.texture) {
                    dispatch(Phase::acquired);
                } else {
                    // Only publish a drawable when both parts of the native
                    // response agree. Release any stray lease on this owner.
                    if (success) image.status=At1VkSurfaceGetCurrentTextureStatus_Error;
                    if (image.texture) at1VkTextureRelease(std::exchange(image.texture,nullptr));
                    dispatch(Phase::failed);
                }
            } else if (phase == Phase::presenting) {
                completion_.status = at1VkSurfacePresent(surface_);
                completion_.returned = Clock::now();
                at1VkTextureRelease(std::exchange(submitted_, nullptr));
                dispatch(Phase::presented);
            } else {
                const char *operation = phase == Phase::replacing ? "surface-replace" :
                    phase == Phase::configuring ? "surface-configure" : "surface-discard";
                const hitch_history::Scope update(operation, "wsi", frame_, config_.width, config_.height);
                const auto stale = std::exchange(acquisition_, {});
                if (stale.image.texture) at1VkTextureRelease(stale.image.texture);
                if (phase == Phase::discarding) {
                    dispatch(Phase::idle);
                } else if (phase == Phase::configuring) {
                    at1VkSurfaceConfigurePreservingContents(surface_, &config_);
                    dispatch(Phase::idle);
                } else {
                    at1VkSurfaceRelease(surface_);
                    surface_ = at1VkCreateSurface(instance_, &descriptor_);
                    dispatch(Phase::replaced);
                }
            }
            if (wake_) wake_();
        }
    }

    void (*wake_)();
    void (*dispatch_sent_messages_)();
    std::mutex mutex_;
    std::condition_variable changed_;
    std::atomic<Phase> phase_{Phase::idle};
    At1VkSurface surface_{};
    At1VkTexture submitted_{};
    std::atomic<At1VkSubmissionIndex> admitted_{};
    std::uint64_t frame_{};
    At1VkInstance instance_{};
    At1VkSurfaceDescriptor descriptor_{};
    At1VkSurfaceConfiguration config_{};
    Acquisition acquisition_;
    Completion completion_;
    bool receipt_retired_{};
    std::thread thread_;
};

} // namespace ps2::renderer::gpu
