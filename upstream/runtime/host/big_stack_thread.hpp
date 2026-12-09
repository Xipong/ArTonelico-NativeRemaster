#pragma once
// AOT game calls use the native stack. Reserve the same 64 MiB for the EE on
// every host. _beginthreadex avoids an extra Windows threading DLL.
#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <utility>

namespace ps2::host {

// Windows: after a stack overflow the system runs the program's crash handler on the stack that is left, which is about one page; a
// handler that needs more (formatting a line, a write) makes the process end without a word. This keeps 128 KB of the calling thread's
// stack free for it. It works per thread, so every thread that may run deep calls it first. Elsewhere it does nothing.
inline void reserve_crash_stack() {
#ifdef _WIN32
    ULONG bytes = 128 * 1024;
    SetThreadStackGuarantee(&bytes);
#endif
}

constexpr std::size_t kEmulationStackBytes = std::size_t{64} << 20;  // address space, not memory: pages are used when touched

class BigStackThread {
public:
    explicit BigStackThread(std::function<void()> body) : body_(std::move(body)) {
#ifdef _WIN32
        thread_ = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, kEmulationStackBytes, enter_win, this,
                                                          STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
        if (!thread_) {
            std::perror("[thread] cannot start the emulation thread");
            std::abort();
        }
#else
        pthread_attr_t attr;
        int error = pthread_attr_init(&attr);
        if (!error) {
            error = pthread_attr_setstacksize(&attr, kEmulationStackBytes);
            if (!error) error = pthread_create(&thread_, &attr, enter, this);
            pthread_attr_destroy(&attr);
        }
        if (error) {
            std::fprintf(stderr, "[thread] cannot start the emulation thread: %s\n", std::strerror(error));
            std::abort();
        }
#endif
    }
    BigStackThread(const BigStackThread &) = delete;
    BigStackThread &operator=(const BigStackThread &) = delete;
    void join() {
        if (!joinable_) return;
#ifdef _WIN32
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
#else
        pthread_join(thread_, nullptr);
#endif
        joinable_ = false;
    }
    ~BigStackThread() { join(); }

private:
#ifdef _WIN32
    static unsigned __stdcall enter_win(void *self) {
        enter(self);
        return 0;
    }
#endif
    static void *enter(void *self) {
        reserve_crash_stack();
        auto *me = static_cast<BigStackThread *>(self);
        me->body_();
#if defined(__linux__) || defined(_WIN32)
        if (std::getenv("PS2_STACK_REPORT")) report();
#endif
        return nullptr;
    }
#ifdef _WIN32
    // PS2_STACK_REPORT=1 (Windows, also under Wine): Windows commits a thread's stack as it grows and never takes pages back, so the
    // distance from the top of the stack to the lowest committed page (the thread's StackLimit) is the deepest point it reached.
    static void report() {
        const NT_TIB *tib = reinterpret_cast<const NT_TIB *>(NtCurrentTeb());
        const auto used = static_cast<std::size_t>(static_cast<const char *>(tib->StackBase) - static_cast<const char *>(tib->StackLimit));
        std::fprintf(stderr, "[stack] the emulation thread used at most %zu KB of its stack (committed)\n", used >> 10);
    }
#endif
#ifdef __linux__
    // PS2_STACK_REPORT=1 (Linux): when the thread ends, say how much of its stack it used at most. A new stack is all zero bytes, so
    // the lowest word that is not zero is the deepest point the thread reached.
    static void report() {
        pthread_attr_t attr;
        void *low = nullptr;
        std::size_t size = 0;
        if (pthread_getattr_np(pthread_self(), &attr) != 0) return;
        pthread_attr_getstack(&attr, &low, &size);
        pthread_attr_destroy(&attr);
        const auto *words = static_cast<const unsigned long *>(low);
        std::size_t zero = 0;
        while (zero < size / sizeof(unsigned long) && words[zero] == 0) ++zero;
        std::fprintf(stderr, "[stack] the emulation thread used at most %zu KB of its %zu KB\n", (size - zero * sizeof(unsigned long)) >> 10, size >> 10);
    }
#endif
    std::function<void()> body_;
#ifdef _WIN32
    HANDLE thread_ = nullptr;
#else
    pthread_t thread_{};
#endif
    bool joinable_ = true;
};

}  // namespace ps2::host
