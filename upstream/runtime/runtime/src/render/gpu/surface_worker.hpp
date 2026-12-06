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
    std::optional<Acquisition> take_image() {
        if (phase_.load(std::memory_order_acquire) != Phase::acquired) return {};
        auto result = std::exchange(acquisition_, {});
        phase_.store(Phase::idle, std::memory_order_release);
        return result;
    }
    // There is exactly one acquired drawable. Its recorder can release the
    // source FIFO after admission, while WSI waits for native acceptance.
    void begin_submission() {
        std::lock_guard lock(mutex_);
        admitted_.reset();
        accepted_={};
    }
    static void admitted(At1VkSubmissionIndex index,void *userdata) {
        auto &worker=*static_cast<SurfaceWorker *>(userdata);
        {
            std::lock_guard lock(worker.mutex_);
            worker.admitted_=index;
        }
        worker.changed_.notify_all();
    }
    At1VkSubmissionIndex wait_for_admission() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock,[this] {return admitted_.has_value();});
        return *admitted_;
    }
    void accepted(Clock::time_point time) {
        {
            std::lock_guard lock(mutex_);
            accepted_=time;
        }
        changed_.notify_all();
    }
    void present(At1VkSurface surface, At1VkTexture image) {
        surface_ = surface;
        submitted_ = image;
        receipt_retired_ = false;
        dispatch(Phase::presenting);
    }
    // Configuration can retire an unused image through QueuePresent. Its
    // public texture and the old native handle stay on the WSI owner.
    bool can_update() const {
        const auto phase = phase_.load(std::memory_order_acquire);
        return phase == Phase::idle || phase == Phase::acquired;
    }
    std::optional<At1VkSurfaceGetCurrentTextureStatus> acquired_status() const {
        if (phase_.load(std::memory_order_acquire) == Phase::acquired) return acquisition_.image.status;
        return {};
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
        return working(phase);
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
        if (auto result = take_image(); result && result->image.texture)
            discard(result->image.texture);
    }
    // The owner may release a taken image before recording (e.g. a cancelled
    // admission). On core WSI even this release can submit and wait a fence.
    void discard(At1VkTexture drawable) {
        acquisition_.image.texture = drawable;
        dispatch(Phase::discarding);
    }
private:
    enum class Phase { idle, acquiring, acquired, presenting, presented, configuring, replacing, replaced, discarding, stop };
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
                dispatch(Phase::acquired);
            } else if (phase == Phase::presenting) {
                {
                    std::unique_lock lock(mutex_);
                    changed_.wait(lock,[this] {return accepted_!=Clock::time_point{};});
                    completion_.submitted=accepted_;
                }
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
    std::optional<At1VkSubmissionIndex> admitted_;
    Clock::time_point accepted_{};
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
