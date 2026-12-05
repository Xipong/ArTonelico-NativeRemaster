#pragma once

#include <at1/vulkan.h>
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
        Clock::time_point returned{};
        bool retired{};
    };

    explicit SurfaceWorker(void (*wake)(),void (*dispatch_sent_messages)()=nullptr)
        : wake_(wake), dispatch_sent_messages_(dispatch_sent_messages), thread_([this] { run(); }) {}
    SurfaceWorker(const SurfaceWorker &) = delete;
    ~SurfaceWorker() {
        wait();
        discard_acquisition();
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
    void present(At1VkSurface surface, At1VkTexture image) {
        surface_ = surface;
        submitted_ = image;
        receipt_retired_ = false;
        dispatch(Phase::presenting);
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
        return phase == Phase::acquiring || phase == Phase::presenting;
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
            at1VkTextureRelease(result->image.texture);
    }
private:
    enum class Phase { idle, acquiring, acquired, presenting, presented, stop };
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
                    return phase == Phase::acquiring || phase == Phase::presenting || phase == Phase::stop;
                });
            }
            if (phase == Phase::stop) return;
            if (phase == Phase::acquiring) {
                const auto start = Clock::now();
                at1VkSurfaceGetCurrentTexture(surface_, true, &acquisition_.image);
                acquisition_.elapsed = Clock::now() - start;
                dispatch(Phase::acquired);
            } else {
                completion_.status = at1VkSurfacePresent(surface_);
                completion_.returned = Clock::now();
                at1VkTextureRelease(std::exchange(submitted_, nullptr));
                dispatch(Phase::presented);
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
    Acquisition acquisition_;
    Completion completion_;
    bool receipt_retired_{};
    std::thread thread_;
};

} // namespace ps2::renderer::gpu
