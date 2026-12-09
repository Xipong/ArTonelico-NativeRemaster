#pragma once

#include "ordered_job_inbox.hpp"
#include "payload_spool.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>


namespace ps2 {

// The journal retains the immutable raster until either the consumer takes it
// or an independent storage owner has committed its bytes. No file operation
// and no storage-owner lock runs on the publishing thread.
class AsyncRasterSpool {
    using Pixels=std::vector<std::uint32_t>;
    struct Counters {
        std::atomic<std::size_t> resident{},pending{},peak_pending{},written{},failures{};
    };
public:
    using Write=std::function<void(std::size_t,const std::function<void()> &)>;
private:
    struct Memory {
        std::shared_ptr<Counters> counters;
        Pixels pixels;
        std::size_t charged{};
        explicit Memory(std::shared_ptr<Counters> value):counters(std::move(value)) {}
        void take(Pixels &source) noexcept {
            pixels.swap(source);
            charged=pixels.capacity()*sizeof(Pixels::value_type);
            const auto total=counters->pending.fetch_add(charged,std::memory_order_relaxed)+charged;
            auto peak=counters->peak_pending.load(std::memory_order_relaxed);
            while(total>peak && !counters->peak_pending.compare_exchange_weak(peak,total,std::memory_order_relaxed)) {}
        }
        ~Memory() {counters->pending.fetch_sub(charged,std::memory_order_relaxed);}
    };
    using Range=payload::SegmentWriter::Range;
    struct Pending {
        // Only the storage and graphics owners lock this state. Neither
        // holds this mutex during a file operation or a raster copy.
        std::mutex mutex;
        std::shared_ptr<Memory> memory;
        Range range;
        std::exception_ptr error;
    };
    struct Job {
        Job *next{};
        std::weak_ptr<Pending> pending;
        Write trace;
    };
    const std::size_t resident_limit_;
    payload::SegmentWriter writer_;
    std::shared_ptr<Counters> counters_=std::make_shared<Counters>();
    OrderedJobInbox<Job> inbox_;
    std::thread worker_;

    void spill(Job &job) noexcept {
        const auto pending=job.pending.lock();
        if(!pending)return;
        std::shared_ptr<Memory> memory;
        {
            std::lock_guard lock(pending->mutex);
            memory=pending->memory;
        }
        if(!memory)return; // already consumed or discarded
        try {
            Range range;
            const auto bytes=memory->pixels.size()*sizeof(Pixels::value_type);
            const auto write=[&] {
                range=writer_.store(memory->pixels.data(),bytes);
                counters_->written.fetch_add(bytes,std::memory_order_relaxed);
            };
            if(job.trace)job.trace(bytes,write);
            else write();
            if(!range)throw std::logic_error("queued payload storage callback did not write");
            std::lock_guard lock(pending->mutex);
            if(pending->memory) {
                pending->range=std::move(range);
                pending->memory.reset();
            }
        } catch(...) {
            std::lock_guard lock(pending->mutex);
            if(pending->memory) {
                pending->error=std::current_exception();
                counters_->failures.fetch_add(1,std::memory_order_release);
            }
        }
    }
public:
    class Snapshot {
        friend class AsyncRasterSpool;
        std::shared_ptr<Counters> resident_;
        std::shared_ptr<Pending> pending_;
        std::size_t bytes_{};
    public:
        Snapshot()=default;
        Snapshot(const Snapshot &)=delete;
        Snapshot &operator=(const Snapshot &)=delete;
        Snapshot(Snapshot &&)=default;
        Snapshot &operator=(Snapshot &&other) noexcept {
            Snapshot next(std::move(other));
            resident_.swap(next.resident_);
            pending_.swap(next.pending_);
            std::swap(bytes_,next.bytes_);
            return *this;
        }
        ~Snapshot() {
            if(resident_)resident_->resident.fetch_sub(bytes_,std::memory_order_relaxed);
        }
        std::size_t size() const noexcept {return bytes_;}
        bool deferred() const noexcept {return bool(pending_);}
        // Consume once at the original ordered draw. A disk write in progress
        // cannot delay the draw: take the still-immutable source allocation.
        // Only a fully committed range may require a read from storage.
        void restore(Pixels &values) {
            restore(values,[](std::size_t,const auto &read){read();});
        }
        // Trace only real storage reads, not restores from the pending raster.
        template<class TraceRead>
        void restore(Pixels &values,TraceRead trace_read) {
            if(!pending_)return;
            auto pending=std::move(pending_);
            std::shared_ptr<Memory> memory;
            Range range;
            std::exception_ptr error;
            {
                std::lock_guard lock(pending->mutex);
                memory=std::move(pending->memory);
                range=std::move(pending->range);
                error=pending->error;
            }
            if(error)std::rethrow_exception(error);
            if(memory) {
                // No other owner can acquire the allocation after the move.
                if(memory.use_count()==1)values=std::move(memory->pixels);
                else values=memory->pixels;
            } else if(range) {
                trace_read(bytes_,[&] {range.restore(values);});
            }
            else throw std::logic_error("queued raster lost its storage owner");
        }
    };

    AsyncRasterSpool(std::size_t resident_limit,long segment_bytes)
        :resident_limit_(resident_limit),writer_(segment_bytes) {
        if(!resident_limit)throw std::invalid_argument("invalid payload resident limit");
        worker_=std::thread([this] {
            inbox_.consume([this](Job &job) {if(!inbox_.closing())spill(job);});
        });
    }
    AsyncRasterSpool(const AsyncRasterSpool &)=delete;
    AsyncRasterSpool &operator=(const AsyncRasterSpool &)=delete;
    ~AsyncRasterSpool() {
        inbox_.close();
        worker_.join();
    }
    std::size_t resident_bytes() const noexcept {return counters_->resident.load(std::memory_order_relaxed);}
    std::size_t pending_bytes() const noexcept {return counters_->pending.load(std::memory_order_relaxed);}
    std::size_t peak_pending_bytes() const noexcept {return counters_->peak_pending.load(std::memory_order_relaxed);}
    std::size_t written_bytes() const noexcept {return counters_->written.load(std::memory_order_relaxed);}
    std::size_t failed_writes() const noexcept {return counters_->failures.load(std::memory_order_acquire);}

    Snapshot capture(Pixels &values,Write trace_write={}) {
        Snapshot result;
        if(values.empty())return result;
        const auto capacity=values.capacity()*sizeof(Pixels::value_type);
        if(capacity<=resident_limit_-std::min(resident_limit_,resident_bytes())) {
            counters_->resident.fetch_add(capacity,std::memory_order_relaxed);
            result.resident_=counters_;
            result.bytes_=capacity;
            return result;
        }
        const auto bytes=values.size()*sizeof(Pixels::value_type);
        if(bytes>std::numeric_limits<long>::max())throw std::length_error("payload exceeds segment offset range");
        if(failed_writes())throw std::runtime_error("queued raster storage failed");
        // Complete all fallible metadata allocations before transferring the
        // source. The queued job is a weak observer, not a second raster owner.
        auto pending=std::make_shared<Pending>();
        auto memory=std::make_shared<Memory>(counters_);
        auto job=std::make_unique<Job>();
        job->pending=pending;job->trace=std::move(trace_write);
        memory->take(values);
        pending->memory=std::move(memory);
        result.pending_=std::move(pending);
        result.bytes_=bytes;
        inbox_.post(std::move(job));
        return result;
    }
};

} // namespace ps2
