#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace ps2::session_timing {

// Timing producers never wait for the collector. Without contention a sample
// runs inline without allocating. Otherwise the producer links its immutable
// observation in publication order. A caller services at most two queued
// observations, even after a collector has been suspended for many frames.
class TimingInbox {
    struct Node {
        std::atomic<Node *> next{};
        virtual void apply() {}
        virtual ~Node() = default;
    };
    template<class Action> struct Observation final : Node {
        explicit Observation(Action &&action) : action(std::move(action)) {}
        void apply() override { action(); }
        Action action;
    };

    Node stub_;
    Node *read_ = &stub_;
    std::atomic<Node *> tail_{&stub_};
    static_assert(std::atomic<Node *>::is_always_lock_free);
    std::mutex collector_;

    bool consume() {
        auto *next = read_->next.load(std::memory_order_acquire);
        if (!next) return false;
        if (read_ != &stub_) delete read_;
        read_ = next;
        next->apply();
        return true;
    }

public:
    template<class Action> void post(Action action) {
        std::unique_lock owner(collector_, std::try_to_lock);
        if (owner && read_ == tail_.load(std::memory_order_acquire)) {
            action();
            return;
        }
        auto *node = new Observation<Action>(std::move(action));
        auto *previous = tail_.exchange(node, std::memory_order_acq_rel);
        previous->next.store(node, std::memory_order_release);
        if (owner && consume()) consume();
    }

    // Only explicit snapshots join the prefix they requested. New events
    // cannot extend this wait. File output takes place after the snapshot.
    template<class Action> auto snapshot(Action action) {
        std::lock_guard owner(collector_);
        auto *through = tail_.load(std::memory_order_acquire);
        while (read_ != through) {
            if (!consume()) std::this_thread::yield();
        }
        return action();
    }

    ~TimingInbox() {
        // Producers have stopped. Their closures can be discarded at shutdown.
        while (read_) {
            auto *next = read_->next.load(std::memory_order_relaxed);
            if (read_ != &stub_) delete read_;
            read_ = next;
        }
    }
};

} // namespace ps2::session_timing
