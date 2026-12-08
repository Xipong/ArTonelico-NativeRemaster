#pragma once

#include "replay_digest.hpp"
#include "replay_journal.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

namespace ps2::quick {

// Normal recording frames transfer immutable observations to this owner.
// Only explicit flush/close boundaries join it. A storage failure stops the
// recording, not the EE; a full inbox reports failure instead of dropping
// an input or allocating without limit while the filesystem is stopped.
class AsyncReplayRecord {
public:
    struct Failure {
        const char *operation{};
        std::error_code code;
    };
private:
    struct Receipt {std::atomic<bool> done{};};
    struct Job {
        Job *next{};
        std::optional<FrameDigest> sample;
        std::string text;
        bool flush{},required{};
        std::shared_ptr<Receipt> receipt;
        std::size_t charge{};
    };
    static_assert(std::atomic<Job *>::is_always_lock_free);
    static constexpr std::size_t default_budget=128u<<20;
    static constexpr std::size_t job_limit=4096;
    std::FILE *file_; // transferred to the worker before any publication
    const bool seekable_;
    const unsigned check_every_;
    const std::size_t budget_;
    ReplayJournal journal_;
    DigestSequence digests_;
    std::atomic<Job *> inbox_{};
    std::atomic<unsigned> wake_{};
    std::atomic<bool> stopping_{},failed_{};
    std::atomic<std::size_t> pending_bytes_{},pending_jobs_{};
    Failure failure_; // published once, before failed_ release
    std::thread worker_;

    void fail(const char *operation,std::error_code error) noexcept {
        if(failed_.load(std::memory_order_relaxed))return;
        failure_={operation,error ? error : std::error_code(EIO,std::generic_category())};
        failed_.store(true,std::memory_order_release);
    }
    void process(Job &job) noexcept {
        if(!failed())try {
            const auto emit=[&](std::uint64_t frame,std::uint64_t chain) {
                if (frame % check_every_ == 0 && !failed() &&
                    !journal_.complete(file_, frame, static_cast<std::uint32_t>(chain ^ (chain >> 32))))
                    fail("update checkpoint in", std::error_code(errno, std::generic_category()));
            };
            if(job.sample) {
                journal_.buffer+=job.text;
                if(job.sample->frame%check_every_==0)journal_.checkpoint(job.sample->frame);
                digests_.accept(std::move(*job.sample),emit);
            }
            if(job.flush && !failed()) {
                digests_.drain(job.required,emit);
                if(!job.sample)journal_.buffer+=job.text;
                if (!failed() && !journal_.flush(file_, seekable_))
                    fail("write", std::error_code(errno, std::generic_category()));
            }
        } catch(const std::system_error &error) {
            fail("write checkpoints for",error.code());
        } catch(...) {
            fail("process",std::make_error_code(std::errc::io_error));
        }
        pending_bytes_.fetch_sub(job.charge,std::memory_order_relaxed);
        pending_jobs_.fetch_sub(1,std::memory_order_relaxed);
        if(job.receipt) {
            job.receipt->done.store(true,std::memory_order_release);
            job.receipt->done.notify_one();
        }
    }
    void work() noexcept {
        for(;;) {
            const auto ticket=wake_.load(std::memory_order_acquire);
            auto *batch=inbox_.exchange(nullptr,std::memory_order_acquire);
            if(!batch) {
                if(stopping_.load(std::memory_order_acquire)) {
                    // close follows the producer's last publication. Recheck
                    // after acquiring the stop flag so that final job is seen.
                    batch=inbox_.exchange(nullptr,std::memory_order_acquire);
                    if(!batch)break;
                } else {
                    wake_.wait(ticket,std::memory_order_acquire);
                    continue;
                }
            }
            Job *ordered=nullptr;
            while(batch) {
                auto *next=batch->next;
                batch->next=ordered;ordered=batch;batch=next;
            }
            while(ordered) {
                std::unique_ptr<Job> job(ordered);
                ordered=job->next;process(*job);
            }
        }
        if(std::fclose(file_))fail("close",std::error_code(errno ? errno : EIO,std::generic_category()));
        file_=nullptr;
    }
    void enqueue(std::unique_ptr<Job> job) noexcept {
        pending_bytes_.fetch_add(job->charge,std::memory_order_relaxed);
        pending_jobs_.fetch_add(1,std::memory_order_relaxed);
        auto *node=job.release();
        auto *prior=inbox_.load(std::memory_order_relaxed);
        do {node->next=prior;}
        while(!inbox_.compare_exchange_weak(prior,node,std::memory_order_release,std::memory_order_relaxed));
        wake_.fetch_add(1,std::memory_order_release);
        wake_.notify_one();
    }
public:
    // The caller retains file ownership if construction throws.
    AsyncReplayRecord(std::FILE *file,bool seekable,unsigned check_every,std::size_t budget=default_budget)
        :file_(file),seekable_(seekable),check_every_(check_every),budget_(budget) {
        if(!file || !check_every || !budget)throw std::invalid_argument("invalid async replay recorder");
        worker_=std::thread([this]{work();});
    }
    AsyncReplayRecord(const AsyncReplayRecord&)=delete;
    AsyncReplayRecord &operator=(const AsyncReplayRecord&)=delete;
    ~AsyncReplayRecord() {close();}
    bool failed() const noexcept {return failed_.load(std::memory_order_acquire);}
    std::optional<Failure> failure() const noexcept {return failed() ? std::optional<Failure>(failure_) : std::nullopt;}
    std::size_t pending_bytes() const noexcept {return pending_bytes_.load(std::memory_order_relaxed);}
    bool post(FrameDigest sample,std::string text,bool flush) {
        if(failed())return false;
        const auto charge=sizeof(Job)+text.capacity()+(sample.snapshot ? sample.snapshot->retained_bytes() : 0);
        if(pending_jobs_.load(std::memory_order_relaxed)>=job_limit ||
           charge>budget_-std::min(budget_,pending_bytes()))
            throw std::system_error(std::make_error_code(std::errc::no_buffer_space),"replay writer backlog");
        auto job=std::make_unique<Job>();
        job->sample.emplace(std::move(sample));job->text=std::move(text);job->flush=flush;job->charge=charge;
        enqueue(std::move(job));
        return true;
    }
    bool flush(bool required,std::string text={}) {
        if(failed())return false;
        auto job=std::make_unique<Job>();
        const auto receipt=std::make_shared<Receipt>();
        job->text=std::move(text);job->flush=true;job->required=required;job->receipt=receipt;
        job->charge=sizeof(Job)+job->text.capacity();
        enqueue(std::move(job));
        receipt->done.wait(false,std::memory_order_acquire);
        return !failed();
    }
    void close() noexcept {
        if(!worker_.joinable())return;
        stopping_.store(true,std::memory_order_release);
        wake_.fetch_add(1,std::memory_order_release);
        wake_.notify_one();
        worker_.join();
    }
};

} // namespace ps2::quick
