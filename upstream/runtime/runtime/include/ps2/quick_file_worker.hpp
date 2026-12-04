#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace ps2::quick {
// Limit outstanding payloads, including the active write. Never detach a
// writer that still owns process state. A timed-out process shutdown must
// exit without running static destructors until that writer has stopped.
class Worker {
public:
    static constexpr unsigned capacity=3;
    ~Worker() { request_stop(); if (thread_.joinable()) thread_.join(); }
    bool available() {
        std::lock_guard hold(m_);
        return !stop_ && jobs_.size()+unsigned(busy_)<capacity;
    }
    bool post(std::function<void()> job) {
        std::lock_guard hold(m_);
        if (stop_ || jobs_.size()+unsigned(busy_)>=capacity) return false;
        if (!thread_.joinable()) thread_=std::thread([this] { loop(); });
        jobs_.push_back(std::move(job));
        wake_.notify_one();
        return true;
    }
    bool drain(int ms) {
        std::unique_lock hold(m_);
        return idle_.wait_for(hold,std::chrono::milliseconds(ms),[this] {
            return jobs_.empty() && !busy_;
        });
    }
    bool stop_for(int ms) {
        request_stop();
        if (!drain(ms)) return false;
        if (thread_.joinable()) thread_.join();
        return true;
    }
private:
    void request_stop() {
        std::lock_guard hold(m_);
        stop_=true;
        wake_.notify_all();
    }
    void loop() {
        std::unique_lock hold(m_);
        for (;;) {
            wake_.wait(hold,[this] { return stop_ || !jobs_.empty(); });
            if (jobs_.empty()) return;
            auto job=std::move(jobs_.front());
            jobs_.pop_front();
            busy_=true;
            hold.unlock();
            try { job(); }
            catch (const std::exception &error) {
                std::fprintf(stderr,"[keys] a file could not be written: %s\n",error.what());
            }
            // Destroy the retained checkpoint before advertising capacity.
            job={};
            hold.lock();
            busy_=false;
            idle_.notify_all();
        }
    }
    std::mutex m_;
    std::condition_variable wake_,idle_;
    std::deque<std::function<void()>> jobs_;
    std::thread thread_;
    bool busy_{},stop_{};
};
}
