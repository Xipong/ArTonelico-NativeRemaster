#pragma once

#include <charconv>
#include <cstdint>
#include <string_view>

namespace at1::ee_cpu_trace {
// Inclusive *upcoming source* IDs, not scene IDs. For source N sample
// after the callback for N-1 returns, and stop before the callback for N.
struct Range {
    static constexpr std::uint64_t max_width = 8;
    std::uint64_t first{}, last{};
    explicit operator bool() const { return first != 0; }
    bool includes(std::uint64_t source) const { return first && first <= source && source <= last; }
};

inline Range parse(std::string_view value) {
    const auto colon = value.find(':');
    const auto number = [](std::string_view s, std::uint64_t &n) {
        if (s.empty()) return false;
        const auto end = s.data() + s.size();
        const auto parsed = std::from_chars(s.data(), end, n);
        return parsed.ec == std::errc{} && parsed.ptr == end;
    };
    Range r;
    if (colon == value.npos || !number(value.substr(0, colon), r.first) ||
        !number(value.substr(colon + 1), r.last) || r.first < 2 ||
        r.last < r.first || r.last - r.first >= Range::max_width) return {};
    return r;
}
} // namespace at1::ee_cpu_trace

#ifdef _WIN32
// Included by profile_win.cpp after the Windows SDK headers. Resolve symbols
// only after joining the worker; no renderer hooks or probes in AOT hot paths.
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <limits>
#include <thread>

namespace at1::ee_cpu_trace {
using Clock = std::chrono::steady_clock;
inline long long ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

class Trace {
    static constexpr std::size_t max_samples = 256, max_stack = 12;
    struct Interval { long long begin{}, end{}; };
    struct Sample {
        std::uint64_t source{};
        long long at{}, pause_ns{};
        std::uint32_t guest_pc{}, guest_ra{};
        bool guest_context_read{};
        std::array<std::uintptr_t, max_stack> ip{};
    };

    Range range_;
    HANDLE target_ = nullptr, wake_ = nullptr;
    const char *label_ = "at1-ee-cpu";
    const std::uint32_t *guest_pc_ = nullptr, *guest_ra_ = nullptr;
    std::uintptr_t stack_base_{};
    std::thread worker_;
    std::atomic<bool> stop_{false};
    std::atomic<std::uint64_t> source_{0};
    std::array<Interval, Range::max_width> intervals_{};
    std::array<Sample, max_samples> samples_{};
    unsigned attempted_{}, used_{}, failed_{};
    bool timer_1ms_{}, window_timeout_{};

    static bool read(std::uintptr_t address, void *dst, SIZE_T size) {
        SIZE_T bytes = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), dst, size, &bytes) && bytes == size;
    }

    bool unwind(CONTEXT &c) const {
        if (!c.Rsp || c.Rsp > stack_base_ - sizeof c.Rip) return false;
        const auto old_rsp = c.Rsp;
        DWORD64 base = 0;
        if (const auto fn = RtlLookupFunctionEntry(c.Rip, &base, nullptr)) {
            void *handler_data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, fn, &c, &handler_data, &frame, nullptr);
        } else {
            if (!read(c.Rsp, &c.Rip, sizeof c.Rip)) return false;
            c.Rsp += sizeof c.Rip;
        }
        return c.Rip && c.Rsp > old_rsp;
    }

    void sample() {
        if (SuspendThread(target_) == static_cast<DWORD>(-1)) { ++attempted_; ++failed_; return; }
        Sample s;
        s.at = ns();
        // Read the source only while EE is suspended: it can cross the
        // callback between the worker's outer check and SuspendThread.
        s.source = source_.load(std::memory_order_relaxed);
        if (s.source) {
            CONTEXT c{};
            c.ContextFlags = CONTEXT_FULL;
            if (GetThreadContext(target_, &c)) {
                s.ip[0] = c.Rip;
                for (std::size_t i = 1; i < s.ip.size() && unwind(c); ++i)
                    s.ip[i] = c.Rip;
                // Generated direct jumps/calls need not write Cpu.pc; this
                // is the last published guest context, NOT the sampled RIP.
                s.guest_context_read = guest_pc_ && read(reinterpret_cast<std::uintptr_t>(guest_pc_), &s.guest_pc, sizeof s.guest_pc) &&
                                       read(reinterpret_cast<std::uintptr_t>(guest_ra_), &s.guest_ra, sizeof s.guest_ra);
            }
        }
        ResumeThread(target_);
        s.pause_ns = ns() - s.at;
        if (!s.source) return;
        ++attempted_;
        if (s.ip[0]) samples_[used_++] = s;
        else ++failed_;
    }

    void run_worker() {
        WaitForSingleObject(wake_, INFINITE);  // constructed before the selected frame, no pre-window samples
        if (stop_.load(std::memory_order_acquire)) return;
        const auto deadline = Clock::now() + std::chrono::seconds(1);
        timer_1ms_ = timeBeginPeriod(1) == TIMERR_NOERROR;
        while (!stop_.load(std::memory_order_acquire) && attempted_ < samples_.size()) {
            if (Clock::now() >= deadline) { window_timeout_ = true; break; }
            if (source_.load(std::memory_order_acquire)) sample();
            Sleep(1);
        }
        if (timer_1ms_) timeEndPeriod(1);
    }

public:
    void stop() {
        stop_.store(true, std::memory_order_release);
        if (wake_) SetEvent(wake_);
        if (worker_.joinable()) worker_.join();
    }

    explicit Trace(Range range) : range_(range) {}
    Trace(const Trace &) = delete;
    ~Trace() {
        stop();
        if (target_) CloseHandle(target_);
        if (wake_) CloseHandle(wake_);
    }

    bool start(const std::uint32_t &guest_pc, const std::uint32_t &guest_ra) {
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &target_,
                             THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) return false;
        guest_pc_ = &guest_pc;
        guest_ra_ = &guest_ra;
        stack_base_ = reinterpret_cast<std::uintptr_t>(reinterpret_cast<const NT_TIB *>(NtCurrentTeb())->StackBase);
        return start_worker();
    }

    bool start_render(DWORD id, std::uintptr_t stack_base) {
        target_ = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
        if (!target_) return false;
        stack_base_ = stack_base;
        label_ = "at1-render-cpu"; // EE edges delimit the sample window, not the suspended thread
        return start_worker();
    }

private:
    bool start_worker() {
        wake_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!wake_) return false;
        try { worker_ = std::thread([this] { run_worker(); }); }
        catch (...) { return false; }
        return true;
    }

public:
    void before_callback(std::uint64_t frame) {
        if (!range_.includes(frame)) return;
        auto &span = intervals_[frame - range_.first];
        if (!span.begin || span.end) return;
        source_.store(0, std::memory_order_release);
        span.end = ns();
        if (frame == range_.last) stop_.store(true, std::memory_order_release);
    }

    void after_callback(std::uint64_t frame) {
        if (frame == std::numeric_limits<std::uint64_t>::max() || !range_.includes(frame + 1) ||
            stop_.load(std::memory_order_relaxed)) return;
        auto &span = intervals_[frame + 1 - range_.first];
        if (span.begin) return;
        span.begin = ns();
        source_.store(frame + 1, std::memory_order_release);
        if (frame + 1 == range_.first) SetEvent(wake_);
    }

    template <typename Describe>
    void finish(std::FILE *out, std::uintptr_t image_begin, std::uintptr_t image_end, Describe describe) {
        stop();
        std::fprintf(out, "[%s] begin first_source=%llu last_source=%llu attempts=%u samples=%u failed=%u budget_used=%d timeout=%d timer_1ms=%d\n", label_,
            static_cast<unsigned long long>(range_.first), static_cast<unsigned long long>(range_.last),
            attempted_, used_, failed_, int(attempted_ == samples_.size()), int(window_timeout_), int(timer_1ms_));
        for (auto source = range_.first;; ++source) {
            const auto &span = intervals_[source - range_.first];
            std::fprintf(out, "[%s] source=%llu begin_ns=%lld end_ns=%lld\n", label_,
                static_cast<unsigned long long>(source), span.begin, span.end);
            if (source == range_.last) break;
        }
        for (unsigned i = 0; i < used_; ++i) {
            const Sample &s = samples_[i];
            std::fprintf(out, "[%s] sample source=%llu ns=%lld pause_ns=%lld guest_context_read=%d guest_pc_hint=%08x guest_ra_hint=%08x stack=", label_,
                static_cast<unsigned long long>(s.source), s.at, s.pause_ns, int(s.guest_context_read), s.guest_pc, s.guest_ra);
            for (unsigned depth = 0; depth < s.ip.size() && s.ip[depth]; ++depth) {
                // Return addresses describe the caller at the call instruction,
                // not the next instruction (which can belong to another symbol).
                const auto ip = s.ip[depth] - (depth != 0);
                const bool main_image = image_begin <= ip && ip < image_end;
                const auto name = describe(ip);
                std::fprintf(out, "%s%s:%llx %s", depth ? " <- " : "", main_image ? "rva" : "va",
                    static_cast<unsigned long long>(main_image ? ip - image_begin : ip), name.c_str());
            }
            std::fputc('\n', out);
        }
        std::fprintf(out, "[%s] end\n", label_);
    }
};
} // namespace at1::ee_cpu_trace
#endif
