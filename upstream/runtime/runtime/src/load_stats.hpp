#pragma once
// PS2_IOP_LOAD=1 (porting work): how much real time the emulation thread spends in each part of the sound side of the console
// (the IOP processor and its modules, the sound chip, the disc), printed every 100 frames by report() in system.cpp. Nothing is
// timed and nothing is printed when the variable is not set; the checks cost one load of a bool.
#include <chrono>
#include <cstdint>
#include <cstdlib>

namespace ps2::cost {

enum Part { kSync, kIopRun, kIopExec, kIopJobs, kSpuTick, kSifPump, kDisc, kParts };

inline const bool g_on = std::getenv("PS2_IOP_LOAD") != nullptr;
inline std::uint64_t g_ns[kParts] = {}, g_count[kParts] = {}, g_exec_cycles = 0, g_disc_bytes = 0;

// Exclusive EE-side buckets. Unlike an elapsed-on-destruction timer, snapshots
// include a currently active dispatch/event/syscall scope: one dispatch can
// remain on the native stack across several vblanks. EE owner thread only.
enum EePart { kEeOutside, kEeDispatch, kEeEvents, kEeSyscall, kEeParts };
struct EeSample { std::uint64_t ns[kEeParts] = {}, count[kEeParts] = {}; };
class EeMeter {
public:
    EePart enter(EePart part, std::uint64_t at) {
        account(at); const auto previous = current_; current_ = part;
        ++sample_.count[part]; return previous;
    }
    void leave(EePart previous, std::uint64_t at) { account(at); current_ = previous; }
    EeSample snapshot(std::uint64_t at) { account(at); return sample_; }
private:
    void account(std::uint64_t at) {
        if (started_) sample_.ns[current_] += at - last_;
        last_ = at; started_ = true;
    }
    EeSample sample_{};
    EePart current_ = kEeOutside;
    std::uint64_t last_ = 0;
    bool started_ = false;
};
inline EeMeter g_ee;
inline std::uint64_t ee_now_ns() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline EeSample ee_snapshot() { return g_on ? g_ee.snapshot(ee_now_ns()) : EeSample{}; }
class EeScope {
public:
    explicit EeScope(EePart part) { if (g_on) previous_ = g_ee.enter(part, ee_now_ns()); }
    ~EeScope() { if (g_on) g_ee.leave(previous_, ee_now_ns()); }
    EeScope(const EeScope &) = delete;
    EeScope &operator=(const EeScope &) = delete;
private:
    EePart previous_ = kEeOutside;
};

class Timer {
public:
    explicit Timer(Part part) : part_(part) {
        if (g_on) start_ = std::chrono::steady_clock::now();
    }
    ~Timer() {
        if (!g_on) return;
        g_ns[part_] += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start_).count());
        ++g_count[part_];
    }

private:
    Part part_;
    std::chrono::steady_clock::time_point start_;
};

}
