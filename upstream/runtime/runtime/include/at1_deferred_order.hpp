#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace ps2::scene_source {

// A reader never waits for a writer of derived immutable data. If a reader
// pauses before publication, another may finish and publish the same result.
template<class T> class DeferredResult {
    using Pointer=const std::remove_extent_t<T> *;
    mutable std::atomic<Pointer> result_{};
    static_assert(std::atomic<Pointer>::is_always_lock_free);
public:
    DeferredResult()=default;
    DeferredResult(const DeferredResult&)=delete;
    DeferredResult &operator=(const DeferredResult&)=delete;
    ~DeferredResult() {std::default_delete<const T>{}(result_.load(std::memory_order_relaxed));}
    Pointer ready() const noexcept {return result_.load(std::memory_order_acquire);}
    template<class Build> const T &get(Build build) const {
        if(const auto *known=ready())return *known;
        return *publish(std::make_unique<const T>(build()));
    }
    template<class Build> Pointer acquire(Build build) const {
        if(const auto *known=ready())return known;
        return publish(build());
    }
private:
    Pointer publish(std::unique_ptr<const T> next) const {
        Pointer expected=nullptr;
        if(result_.compare_exchange_strong(expected,next.get(),std::memory_order_acq_rel,std::memory_order_acquire))
            return next.release();
        return expected;
    }
};

// The extent is part of the authored layout, independent of the selected
// camera. Publishing a window never evaluates this order.
class DeferredIndexOrder {
public:
    using Order=std::vector<std::uint32_t>;
private:
    const std::size_t extent_;
    const std::function<Order()> build_;
    DeferredResult<Order> result_;
public:
    DeferredIndexOrder(std::size_t extent,std::function<Order()> build)
        :extent_(extent),build_(std::move(build)) {
        if(!build_)throw std::logic_error("Missing deferred index order builder");
    }
    std::size_t size() const noexcept {return extent_;}
    const Order *ready() const noexcept {return result_.ready();}
    const Order &indices() const {
        return result_.get([&] {
            auto order=build_();
            if(order.size()!=extent_)throw std::logic_error("Deferred order changed its authored extent");
            return order;
        });
    }
};

} // namespace ps2::scene_source
