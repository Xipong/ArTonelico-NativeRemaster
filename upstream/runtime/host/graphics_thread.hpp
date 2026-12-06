#pragma once

#include <atomic>
#include <cstdint>
#include <exception>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <thread>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#endif

namespace host_presentation {

// SDL exclusively owns the native event loop. Once started, the graphics
// thread exclusively owns the FIFO consumer, scene recorder and visual output.
// A UI transaction borrows its caller's data until completion. It never
// occupies a source slot or asks the graphics owner to wait for the window.
class GraphicsThread {
    std::thread thread_;
    void (*wake_)(){};
    std::atomic<bool> stopping_{false}, stopped_{false};
    std::atomic<std::function<void()> *> pending_{};
#ifdef _WIN32
    HANDLE completion_{};
#endif

    void report_completion() {
#ifdef _WIN32
        if (!SetEvent(completion_)) {
            std::fprintf(stderr,"[graphics] cannot signal owner completion: Win32 error %lu\n",GetLastError());
            std::terminate();
        }
#else
        pending_.notify_one();
        stopped_.notify_one();
#endif
    }
    template<class Value>
    void wait_change(std::atomic<Value> &signal,Value old) {
        while (signal.load(std::memory_order_acquire)==old) {
#ifdef _WIN32
            // A display driver can synchronously send an HWND message while
            // a control or the last graphics turn is executing.
            const auto result=MsgWaitForMultipleObjectsEx(1,&completion_,INFINITE,QS_SENDMESSAGE,MWMO_INPUTAVAILABLE);
            if (result==WAIT_OBJECT_0+1) {
                MSG message;
                PeekMessageW(&message,nullptr,0,0,PM_NOREMOVE|PM_QS_SENDMESSAGE);
            } else if (result!=WAIT_OBJECT_0) {
                // The borrowed command can still be executing.
                std::fprintf(stderr,"[graphics] owner wait failed: status %lu, Win32 error %lu\n",result,GetLastError());
                std::terminate();
            }
#else
            signal.wait(old,std::memory_order_acquire);
#endif
        }
    }
public:
    template<class Initialize,class Ticket,class Turn>
    void start(void (*wake)(),Initialize initialize,Ticket observe,Turn turn) {
#ifdef _WIN32
        completion_=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if (!completion_)throw std::runtime_error("Cannot create the graphics completion event");
#endif
        wake_=wake;
        stopping_.store(false,std::memory_order_relaxed);
        stopped_.store(false,std::memory_order_relaxed);
        thread_=std::thread([this,initialize,observe,turn=std::move(turn)]() mutable {
            initialize();
            for (;;) {
                const auto ticket=observe();
                if (stopping_.load(std::memory_order_acquire))break;
                if (auto *update=pending_.load(std::memory_order_acquire)) {
                    (*update)();
                    pending_.store(nullptr,std::memory_order_release);
                    report_completion();
                }
                turn(ticket);
            }
            stopped_.store(true,std::memory_order_release);
            report_completion();
        });
    }

    // Called only by SDL. Before startup and after joining, SDL owns graphics.
    template<class F> void invoke(F &&update) {
        if (!thread_.joinable()) {update();return;}
        if (stopping_.load(std::memory_order_acquire))
            throw std::logic_error("SDL graphics transaction during shutdown");
        std::exception_ptr error;
        std::function<void()> work=[&] {
            try {update();} catch (...) {error=std::current_exception();}
        };
        std::function<void()> *empty=nullptr;
        if (!pending_.compare_exchange_strong(empty,&work,std::memory_order_release))
            throw std::logic_error("Nested SDL graphics transaction");
        wake_();
        wait_change(pending_,&work);
        if (error)std::rethrow_exception(error);
    }
    void stop() {
        if (!thread_.joinable())return;
        stopping_.store(true,std::memory_order_release);
        wake_();
        wait_change(stopped_,false);
        thread_.join();
#ifdef _WIN32
        CloseHandle(completion_);
        completion_=nullptr;
#endif
    }
};
}
