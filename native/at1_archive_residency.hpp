#pragma once

#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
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
    struct Job {
        std::promise<Lease> result;
        std::shared_future<Lease> ready = result.get_future().share();
    };
    struct Entry {
        Lease resident;
        std::size_t loading_bytes{};
        std::shared_ptr<Job> waiters;
        Entry *older{}, *newer{};
    };
public:
    static constexpr std::size_t default_budget = 64u << 20;

    explicit Cache(std::size_t members, std::size_t budget = default_budget)
        : entries_(members), budget_(budget) {}

    // Validation runs on every request, including hits, against the admitted
    // backing file. Loading and validation never hold the cache lock. Requests
    // for the same cold member share one result; unrelated members can load
    // concurrently and failed loads are never installed as successful assets.
    template<class Validate, class Read>
    Lease acquire(std::size_t ordinal, std::size_t bytes, Validate validate, Read read) {
        if (ordinal >= entries_.size() || !bytes)
            throw std::runtime_error("invalid resident archive member");
        try { validate(); }
        catch (...) { invalidate(ordinal); throw; }
        std::shared_future<Lease> pending;
        {
            const std::lock_guard lock(mutex_);
            auto &entry = entries_[ordinal];
            if (entry.resident) {
                if (entry.resident->size() != bytes)
                    throw std::runtime_error("resident archive extent changed");
                if (&entry != newest_) {
                    unlink(entry);
                    append(entry);
                }
                return entry.resident;
            }
            if (entry.loading_bytes) {
                if (entry.loading_bytes != bytes)
                    throw std::runtime_error("pending archive extent changed");
                // A cold request runs synchronously. Allocate a shared result
                // only when another caller really joins this particular load.
                if (!entry.waiters) entry.waiters = std::make_shared<Job>();
                pending = entry.waiters->ready;
            } else {
                entry.loading_bytes = bytes;
            }
        }
        if (pending.valid()) return pending.get();

        Lease result;
        std::exception_ptr failure;
        try {
            auto staging = std::make_shared<Bytes>(bytes);
            read(staging->data());
            validate();
            result = std::move(staging);
        } catch (...) { failure = std::current_exception(); }

        Lease retired;
        std::shared_ptr<Job> waiters;
        {
            std::unique_lock lock(mutex_);
            auto &entry = entries_[ordinal];
            if (result && bytes <= budget_) {
                while (resident_bytes_ > budget_ - bytes) {
                    retired = remove(*oldest_);
                    if (resident_bytes_ <= budget_ - bytes) break;
                    lock.unlock();
                    retired.reset();
                    lock.lock();  // recheck the current budget and LRU
                }
                entry.resident = result;
                append(entry);
                resident_bytes_ += bytes;
            }
            entry.loading_bytes = 0;
            waiters = std::move(entry.waiters);
        }
        if (failure) {
            if (waiters) waiters->result.set_exception(failure);
            std::rethrow_exception(failure);
        }
        if (waiters) waiters->result.set_value(result);
        return result;
    }

    std::size_t resident_bytes() const {
        const std::lock_guard lock(mutex_);
        return resident_bytes_;
    }

private:
    void invalidate(std::size_t ordinal) {
        Lease retired;
        {
            const std::lock_guard lock(mutex_);
            auto &entry = entries_[ordinal];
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

    std::vector<Entry> entries_;
    const std::size_t budget_;
    std::size_t resident_bytes_{};
    Entry *oldest_{}, *newest_{};
    mutable std::mutex mutex_;
};

} // namespace ps2::at1::archive_residency
