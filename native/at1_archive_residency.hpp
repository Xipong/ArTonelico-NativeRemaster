#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ps2::at1::archive_residency {

using Bytes = std::vector<std::uint8_t>;
using Lease = std::shared_ptr<const Bytes>;

// One owner per mounted archive. Guest cache allocations borrow immutable
// bytes; releasing a guest allocation does not discard the installed asset.
// Resident ownership is bounded. An in-flight consumer keeps its lease valid
// even if a later request evicts it, and no bytes survive a mount replacement.
class Cache {
    using Counter = std::atomic<std::uint64_t>;
    struct Demand {
        Counter *active;
        explicit Demand(Counter *counter) : active(counter) {
            if (active) active->fetch_add(1,std::memory_order_relaxed);
        }
        ~Demand() {
            if (active) active->fetch_sub(1,std::memory_order_relaxed);
        }
        Demand(const Demand &) = delete;
        Demand &operator=(const Demand &) = delete;
    };
    struct Timing {
        Counter &total;
        std::chrono::steady_clock::time_point begin=std::chrono::steady_clock::now();
        ~Timing() {
            total.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now()-begin).count(),std::memory_order_relaxed);
        }
    };
    struct Job {
        std::promise<Lease> result;
        std::shared_future<Lease> ready;

        Job() : ready(result.get_future().share()) {}
    };
    // Owned by the synchronous reader until it removes this request from
    // the entry. Only the loader touches waiters after publishing ready.
    struct Load {
        std::size_t bytes;
        const Lease *ready{};
        std::optional<Job> waiters;
        void notify(const Lease &result, const std::exception_ptr &failure) {
            if (!waiters) return;
            if (failure) waiters->result.set_exception(failure);
            else waiters->result.set_value(result);
            waiters.reset();
        }
    };
    struct Entry {
        Lease resident;
        Load *loading{};
        Entry *older{}, *newer{};
    };
public:
    static constexpr std::size_t default_budget = 64u << 20;
    struct Stats {
        std::uint64_t requests{}, hits{}, joined{}, loads{}, evictions{}, validation_failures{}, load_failures{},
                      read_bytes{}, validate_ns{}, read_ns{}, revalidate_ns{}, join_ns{};
        std::size_t resident_bytes{}, budget{};
    };

    explicit Cache(std::size_t members, std::size_t budget = default_budget)
        : entries_(members), budget_(budget) {}

    // Speculation must not evict a demand working set, join existing IO or
    // start another read while this mount is serving an authoritative request.
    bool can_warm(std::size_t ordinal, std::size_t bytes) const {
        const std::lock_guard lock(mutex_);
        return can_warm_locked(ordinal, bytes);
    }

    // Validation runs on every demand, including hits, against the admitted
    // backing file. Loading and validation never hold the cache lock. Requests
    // for the same cold member share one result; unrelated members can load
    // concurrently and failed loads are never installed as successful assets.
    template<class Validate, class Read>
    Lease acquire(std::size_t ordinal, std::size_t bytes, Validate validate, Read read, bool speculative = false) {
        if (ordinal >= entries_.size() || !bytes)
            throw std::runtime_error("invalid resident archive member");
        const Demand demand(speculative ? nullptr : &active_demands_);
        if (speculative && !can_warm(ordinal, bytes)) return {};
        requests_.fetch_add(1,std::memory_order_relaxed);
        try {
            const Timing phase{validate_ns_};
            validate();
        } catch (...) {
            validation_failures_.fetch_add(1,std::memory_order_relaxed);
            invalidate(ordinal);
            throw;
        }
        Load load{bytes, nullptr, {}};
        std::shared_future<Lease> pending;
        {
            const std::lock_guard lock(mutex_);
            if (speculative && !can_warm_locked(ordinal, bytes)) return {};
            auto &entry = entries_[ordinal];
            if (entry.resident) {
                if (entry.resident->size() != bytes)
                    throw std::runtime_error("resident archive extent changed");
                if (&entry != newest_) {
                    unlink(entry);
                    append(entry);
                }
                hits_.fetch_add(1,std::memory_order_relaxed);
                return entry.resident;
            }
            if (auto *active = entry.loading) {
                if (active->bytes != bytes)
                    throw std::runtime_error("pending archive extent changed");
                // A cold request runs synchronously. Allocate a shared result
                // only when another caller really joins this particular load.
                joined_.fetch_add(1,std::memory_order_relaxed);
                if (active->ready) return *active->ready;
                if (!active->waiters) active->waiters.emplace();
                pending = active->waiters->ready;
            } else {
                entry.loading = &load;
                loads_.fetch_add(1,std::memory_order_relaxed);
            }
        }
        if (pending.valid()) {
            const Timing phase{join_ns_};
            return pending.get();
        }

        Lease result;
        std::exception_ptr failure;
        try {
            auto staging = std::make_shared<Bytes>(bytes);
            {
                const Timing phase{read_ns_};
                read(staging->data());
            }
            read_bytes_.fetch_add(bytes,std::memory_order_relaxed);
            {
                const Timing phase{revalidate_ns_};
                validate();
            }
            result = std::move(staging);
        } catch (...) {
            load_failures_.fetch_add(1,std::memory_order_relaxed);
            failure = std::current_exception();
        }

        Lease retired;
        {
            std::unique_lock lock(mutex_);
            auto &entry = entries_[ordinal];
            // The bytes passed final source validation. Other requesters can
            // consume them as soon as the mutex opens, even while this owner
            // still retires unrelated allocations to admit them to the LRU.
            if (result && bytes <= budget_ && (!speculative || resident_bytes_ <= budget_ - bytes)) {
                load.ready = &result;
                while (entry.loading == &load && resident_bytes_ > budget_ - bytes) {
                    retired = remove(*oldest_);
                    evictions_.fetch_add(1,std::memory_order_relaxed);
                    if (resident_bytes_ <= budget_ - bytes) break;
                    lock.unlock();
                    load.notify(result, failure);
                    retired.reset();
                    lock.lock();  // recheck the current budget and LRU
                }
                if (entry.loading == &load) {
                    entry.resident = result;
                    append(entry);
                    resident_bytes_ += bytes;
                }
            }
            if (entry.loading == &load) entry.loading = nullptr;
        }
        load.notify(result, failure);
        if (failure) std::rethrow_exception(failure);
        return result;
    }

    std::size_t resident_bytes() const {
        const std::lock_guard lock(mutex_);
        return resident_bytes_;
    }

    // Snapshot counters independently; in-flight requests may not have
    // finished all phases. Timings are accumulated wall time, not elapsed
    // session duration (unrelated I/O may overlap).
    Stats stats() const {
        const auto get=[](const Counter &c) {return c.load(std::memory_order_relaxed);};
        return {get(requests_),get(hits_),get(joined_),get(loads_),get(evictions_),
                get(validation_failures_),get(load_failures_),get(read_bytes_),
                get(validate_ns_),get(read_ns_),get(revalidate_ns_),get(join_ns_),
                resident_bytes(),budget_};
    }

private:
    bool can_warm_locked(std::size_t ordinal, std::size_t bytes) const {
        return !active_demands_.load(std::memory_order_relaxed) &&
               ordinal < entries_.size() && bytes && bytes <= budget_ - resident_bytes_ &&
               !entries_[ordinal].resident && !entries_[ordinal].loading;
    }

    void invalidate(std::size_t ordinal) {
        Lease retired;
        {
            const std::lock_guard lock(mutex_);
            auto &entry = entries_[ordinal];
            // A retry validated against the backing after this failure must
            // start a fresh load. The old reader keeps its own immutable
            // result but can neither install it nor erase its successor.
            entry.loading = nullptr;
            if (entry.resident) retired = remove(entry);
        }
    }

    // entries_ has its final capacity at construction. Linking the occupied
    // slots directly avoids allocations and catalog scans under the lock.
    void append(Entry &entry) {
        entry.older = newest_;
        entry.newer = nullptr;
        if (newest_) newest_->newer = &entry;
        else oldest_ = &entry;
        newest_ = &entry;
    }

    void unlink(Entry &entry) {
        if (entry.older) entry.older->newer = entry.newer;
        else oldest_ = entry.newer;
        if (entry.newer) entry.newer->older = entry.older;
        else newest_ = entry.older;
    }

    // Detach ownership under the lock; the caller releases the backing
    // allocation after other validation, hits and publications can proceed.
    Lease remove(Entry &entry) {
        unlink(entry);
        resident_bytes_ -= entry.resident->size();
        return std::move(entry.resident);
    }

    Counter requests_{}, hits_{}, joined_{}, loads_{}, evictions_{}, validation_failures_{}, load_failures_{},
            read_bytes_{}, validate_ns_{}, read_ns_{}, revalidate_ns_{}, join_ns_{};
    Counter active_demands_{};
    std::vector<Entry> entries_;
    const std::size_t budget_;
    std::size_t resident_bytes_{};
    Entry *oldest_{}, *newest_{};
    mutable std::mutex mutex_;
};

} // namespace ps2::at1::archive_residency
