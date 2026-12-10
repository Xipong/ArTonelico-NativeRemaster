#pragma once

#include <atomic>
#include <cassert>
#include <memory>
#include <utility>

namespace ps2::renderer::gpu {

// A source-visible graphics lease may lose its final reference on EE or
// the replay writer. That release must not enter the
// Vulkan allocator. Allocate the retirement node with the resource, not
// with the deleter, then hand it to the graphics owner without a mutex.
class GraphicsReleaseQueue {
    struct Node {
        Node *next{};
        virtual ~Node()=default;
    };
    template<class T,class D> struct Owned final : Node {
        std::unique_ptr<T,D> value;
        explicit Owned(std::unique_ptr<T,D> resource):value(std::move(resource)) {}
    };
    struct State {
        Node closed;
        std::atomic<Node *> inbox{};
        static_assert(std::atomic<Node *>::is_always_lock_free);
        void retire(Node *node) noexcept {
            auto *prior=inbox.load(std::memory_order_acquire);
            do {
                // Only explicit graphics shutdown closes this owner. An
                // external lease surviving shutdown can still release its
                // independently reference-counted device resource safely.
                if(prior==&closed) {delete node;return;}
                node->next=prior;
            } while(!inbox.compare_exchange_weak(prior,node,std::memory_order_acq_rel,std::memory_order_acquire));
        }
        static void release(Node *nodes) noexcept {
            while(nodes) {
                auto *next=nodes->next;
                delete nodes;nodes=next;
            }
        }
        void drain() noexcept {
            // The graphics owner alone removes entries and serializes drain
            // with close. Producers only add, so a nonempty inbox stays
            // nonempty until the exchange. Empty polls need no atomic write.
            while (const auto *head=inbox.load(std::memory_order_acquire)) {
                if (head==&closed) return;
                release(inbox.exchange(nullptr,std::memory_order_acq_rel));
            }
        }
        void close() noexcept {
            auto *batch=inbox.exchange(&closed,std::memory_order_acq_rel);
            if(batch!=&closed)release(batch);
        }
        bool stopped() const noexcept {return inbox.load(std::memory_order_acquire)==&closed;}
        ~State() {assert(stopped());}
    };
    std::shared_ptr<State> state_=std::make_shared<State>();
public:
    GraphicsReleaseQueue()=default;
    GraphicsReleaseQueue(const GraphicsReleaseQueue &)=delete;
    GraphicsReleaseQueue &operator=(const GraphicsReleaseQueue &)=delete;
    ~GraphicsReleaseQueue() {close();}
    // Called only by the owner at device startup/shutdown or a render turn.
    void reopen() {if(state_->stopped())state_=std::make_shared<State>();}
    void drain() noexcept {state_->drain();}
    void close() noexcept {state_->close();}
    template<class T,class D> std::shared_ptr<T> adopt(std::unique_ptr<T,D> resource) {
        if(!resource)return {};
        auto node=std::make_unique<Owned<T,D>>(std::move(resource));
        auto *value=node->value.get();
        auto *retirement=node.release();
        // If allocation of the shared control block fails, the standard
        // invokes this same deleter; the already owned resource is safe.
        return std::shared_ptr<T>(value,[owner=state_,retirement](T *) noexcept {owner->retire(retirement);});
    }
    template<class T,class... Args> std::shared_ptr<T> make(Args &&...args) {
        return adopt(std::make_unique<T>(std::forward<Args>(args)...));
    }
};

} // namespace ps2::renderer::gpu
