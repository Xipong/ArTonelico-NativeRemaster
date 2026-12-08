#pragma once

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

#ifdef _WIN32
#include <fcntl.h>
#include <filesystem>
#include <io.h>
#include <process.h>
#include <share.h>
#include <sys/stat.h>
#endif

namespace ps2 {

// The journal retains the immutable raster until either the consumer takes it
// or an independent storage owner has committed its bytes. No file operation
// and no storage-owner lock runs on the publishing thread.
class PayloadSpool {
    using Pixels=std::vector<std::uint32_t>;
    struct Counters {
        std::atomic<std::size_t> resident{},pending{},peak_pending{},written{},failures{};
    };
public:
    using Write=std::function<void(std::size_t,const std::function<void()> &)>;
    static std::FILE *open_segment() {
#ifdef _WIN32
        // The Windows CRT tmpfile() creates its file at the drive root.
        static std::atomic<unsigned long long> serial{};
        const auto directory=std::filesystem::temp_directory_path();
        for(;;) {
            const auto name=directory/(L"at1-payload-"+std::to_wstring(_getpid())+L"-"+
                std::to_wstring(serial.fetch_add(1,std::memory_order_relaxed))+L".tmp");
            int fd=-1;
            const auto error=_wsopen_s(&fd,name.c_str(),_O_CREAT|_O_EXCL|_O_BINARY|_O_RDWR|_O_TEMPORARY|
                _O_NOINHERIT,_SH_DENYRW,_S_IREAD|_S_IWRITE);
            if(error==EEXIST)continue;
            if(error)throw std::system_error(error,std::generic_category(),"create queued payload");
            auto *file=_fdopen(fd,"w+b");
            if(!file)_close(fd);
            return file;
        }
#else
        return std::tmpfile();
#endif
    }
private:
    struct Segment {
        std::unique_ptr<std::FILE,int(*)(std::FILE*)> file{open_segment(),std::fclose};
        std::mutex cursor;
        long end{}; // storage owner only
    };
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
    struct Range {
        std::shared_ptr<Segment> segment;
        long offset{};
        void read(Pixels &values,std::size_t bytes) const {
            values.resize(bytes/sizeof(Pixels::value_type));
            std::lock_guard lock(segment->cursor);
            std::clearerr(segment->file.get());
            if(std::fseek(segment->file.get(),offset,SEEK_SET) ||
               std::fread(values.data(),1,bytes,segment->file.get())!=bytes)
                throw std::system_error(errno ? errno : EIO,std::generic_category(),"read queued payload");
        }
    };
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
    static_assert(std::atomic<Job *>::is_always_lock_free);
    const std::size_t resident_limit_;
    const long segment_bytes_;
    std::shared_ptr<Counters> counters_=std::make_shared<Counters>();
    std::weak_ptr<Segment> writing_; // storage owner only
    std::atomic<Job *> inbox_{};
    std::atomic<unsigned> wake_{};
    std::atomic<bool> stopping_{};
    std::thread worker_;

    Range store(const Pixels &pixels) {
        const auto bytes=pixels.size()*sizeof(Pixels::value_type);
        auto segment=writing_.lock();
        std::unique_lock<std::mutex> lock;
        if(segment && bytes<=std::size_t(segment_bytes_-std::min(segment_bytes_,segment->end)))
            lock=std::unique_lock(segment->cursor,std::try_to_lock);
        if(!lock.owns_lock()) {
            segment=std::make_shared<Segment>();
            if(!segment->file)throw std::system_error(errno ? errno : EIO,std::generic_category(),"create queued payload");
            lock=std::unique_lock(segment->cursor);
            writing_=segment;
        }
        auto *file=segment->file.get();
        std::clearerr(file);
        if(std::fseek(file,segment->end,SEEK_SET) || std::fwrite(pixels.data(),1,bytes,file)!=bytes ||
           std::fflush(file))throw std::system_error(errno ? errno : EIO,std::generic_category(),"store queued payload");
        const auto offset=segment->end;
        segment->end+=static_cast<long>(bytes);
        counters_->written.fetch_add(bytes,std::memory_order_relaxed);
        return {std::move(segment),offset};
    }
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
            const auto write=[&] {range=store(memory->pixels);};
            if(job.trace)job.trace(memory->pixels.size()*sizeof(Pixels::value_type),write);
            else write();
            if(!range.segment)throw std::logic_error("queued payload storage callback did not write");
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
    void work() noexcept {
        for(;;) {
            const auto ticket=wake_.load(std::memory_order_acquire);
            auto *batch=inbox_.exchange(nullptr,std::memory_order_acquire);
            if(!batch) {
                if(stopping_.load(std::memory_order_acquire))return;
                wake_.wait(ticket,std::memory_order_acquire);
                continue;
            }
            // Publication is a lock-free push; the worker restores FIFO order.
            Job *ordered=nullptr;
            while(batch) {
                auto *next=batch->next;
                batch->next=ordered;ordered=batch;batch=next;
            }
            while(ordered) {
                std::unique_ptr<Job> job(ordered);
                ordered=job->next;
                if(!stopping_.load(std::memory_order_acquire))spill(*job);
            }
        }
    }
    void enqueue(std::unique_ptr<Job> job) noexcept {
        auto *node=job.release();
        auto *prior=inbox_.load(std::memory_order_relaxed);
        do {node->next=prior;}
        while(!inbox_.compare_exchange_weak(prior,node,std::memory_order_release,std::memory_order_relaxed));
        wake_.fetch_add(1,std::memory_order_release);
        wake_.notify_one();
    }
public:
    class Snapshot {
        friend class PayloadSpool;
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
            } else if(range.segment)range.read(values,bytes_);
            else throw std::logic_error("queued raster lost its storage owner");
        }
    };

    PayloadSpool(std::size_t resident_limit,long segment_bytes)
        :resident_limit_(resident_limit),segment_bytes_(segment_bytes) {
        if(!resident_limit || segment_bytes<=0)throw std::invalid_argument("invalid payload storage size");
        worker_=std::thread([this] {work();});
    }
    PayloadSpool(const PayloadSpool &)=delete;
    PayloadSpool &operator=(const PayloadSpool &)=delete;
    ~PayloadSpool() {
        stopping_.store(true,std::memory_order_release);
        wake_.fetch_add(1,std::memory_order_release);
        wake_.notify_one();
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
        enqueue(std::move(job));
        return result;
    }
};

} // namespace ps2
