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
        std::size_t bytes;
        explicit Job(std::size_t count) : bytes(count) {}
    };
    struct Entry {
        Lease resident;
        std::shared_ptr<Job> pending;
        std::uint64_t used{};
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
        std::shared_ptr<Job> job;
        bool producer = false;
        {
            const std::lock_guard lock(mutex_);
            auto &entry = entries_[ordinal];
            entry.used = ++clock_;
            if (entry.resident) {
                if (entry.resident->size() != bytes)
                    throw std::runtime_error("resident archive extent changed");
                return entry.resident;
            }
            job = entry.pending;
            if (job && job->bytes != bytes)
                throw std::runtime_error("pending archive extent changed");
            if (!job) {
                job = std::make_shared<Job>(bytes);
                entry.pending = job;
                producer = true;
            }
        }
        if (producer) {
            try {
                auto result = std::make_shared<Bytes>(bytes);
                read(result->data());
                validate();
                {
                    const std::lock_guard lock(mutex_);
                    auto &entry = entries_[ordinal];
                    entry.pending.reset();
                    if (bytes <= budget_) {
                        make_room(bytes);
                        entry.resident = result;
                        entry.used = ++clock_;
                        resident_bytes_ += bytes;
                    }
                }
                job->result.set_value(std::move(result));
            } catch (...) {
                {
                    const std::lock_guard lock(mutex_);
                    entries_[ordinal].pending.reset();
                }
                job->result.set_exception(std::current_exception());
            }
        }
        return job->ready.get();
    }

    std::size_t resident_bytes() const {
        const std::lock_guard lock(mutex_);
        return resident_bytes_;
    }

private:
    void invalidate(std::size_t ordinal) {
        const std::lock_guard lock(mutex_);
        auto &entry = entries_[ordinal];
        if (entry.resident) resident_bytes_ -= entry.resident->size();
        entry.resident.reset();
    }

    void make_room(std::size_t bytes) {
        while (resident_bytes_ > budget_ - bytes) {
            Entry *oldest = nullptr;
            for (auto &entry : entries_)
                if (entry.resident && (!oldest || entry.used < oldest->used)) oldest = &entry;
            if (!oldest) throw std::logic_error("invalid archive residency accounting");
            resident_bytes_ -= oldest->resident->size();
            oldest->resident.reset();
        }
    }

    std::vector<Entry> entries_;
    const std::size_t budget_;
    std::size_t resident_bytes_{};
    std::uint64_t clock_{};
    mutable std::mutex mutex_;
};

} // namespace ps2::at1::archive_residency
