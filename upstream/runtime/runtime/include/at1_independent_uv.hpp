#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace ps2::scene_source {

// Exact CPU endpoint and immutable source have independent lifetimes. A
// reader may take the source while the render owner retires it. Retirement
// never waits: the last reader releases the original reference. An endpoint
// is published by a single CAS; a stopped calculator cannot own the value.
template<class Source> class IndependentUv {
public:
    using Words=std::array<std::uint32_t,2>;
private:
    static constexpr std::uint32_t retired=std::uint32_t{1}<<31;
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    static_assert(std::atomic<const Words*>::is_always_lock_free);
    mutable std::atomic<std::uint32_t> readers_{};
    mutable std::shared_ptr<const Source> source_;
    std::atomic<const Words*> endpoint_{};

    void release_reader() const noexcept {
        if(readers_.fetch_sub(1,std::memory_order_acq_rel)==(retired|1u))source_.reset();
    }
public:
    explicit IndependentUv(std::shared_ptr<const Source> source={}) noexcept:source_(std::move(source)) {}
    IndependentUv(const IndependentUv&)=delete;
    IndependentUv &operator=(const IndependentUv&)=delete;
    ~IndependentUv() {delete endpoint_.load(std::memory_order_relaxed);}

    std::optional<Words> endpoint() const noexcept {
        const auto *ready=endpoint_.load(std::memory_order_acquire);
        return ready ? std::optional<Words>(*ready) : std::nullopt;
    }
    Words publish_endpoint(Words words) {
        if(const auto ready=endpoint())return *ready;
        auto candidate=std::make_unique<const Words>(words);
        const Words *expected=nullptr;
        if(endpoint_.compare_exchange_strong(expected,candidate.get(),std::memory_order_acq_rel,std::memory_order_acquire)) {
            candidate.release();
            return words;
        }
        return *expected;
    }
    template<class Pinned> std::shared_ptr<const Source> source_snapshot(Pinned pinned) const {
        auto current=readers_.load(std::memory_order_acquire);
        for(;;) {
            if(current&retired)return {};
            if(current==retired-1)throw std::overflow_error("UV reader count exceeded");
            if(readers_.compare_exchange_weak(current,current+1,std::memory_order_acq_rel,std::memory_order_acquire))break;
        }
        struct Guard {
            const IndependentUv &owner;
            ~Guard(){owner.release_reader();}
        } guard{*this};
        pinned();
        return source_;
    }
    std::shared_ptr<const Source> source_snapshot() const {
        return source_snapshot([]{});
    }
    void retire_source() {
        if(!endpoint())throw std::logic_error("UV source retired without exact endpoint");
        // If a reader has already pinned the old source, it is the only
        // possible remaining cleanup owner. No new reader can acquire it.
        if(readers_.fetch_or(retired,std::memory_order_acq_rel)==0)source_.reset();
    }
};

} // namespace ps2::scene_source
