#pragma once

#include <atomic>
#include <cstdint>

namespace ps2::crash {

// The threads of the program, named where each one starts. The names are what the crash lines and a debugger show.
enum class Thread : std::uint8_t { Main, Game, Gpu, Sound, Log, Watchdog, Count };

// Names the calling thread (kept for the crash report, and given to the system for debuggers and profilers) and, when the crash report
// is installed, gives it what a crash needs on its own thread (a second stack for a stack overflow).
void enter_thread(Thread thread);

// The name of the calling thread for the report, null when it was never named (the report then asks the system).
const char *thread_name();

// Where the game was: the number of the frame the emulation thread had reached, the main processor's registers as the last translated
// function left them (pc is only as fresh as that function's last write; ra and sp are the game's own), the game's own thread and the
// last system call the game made (number and the pc it came from; 0 and 0 before the first). Read without any lock: a crash report must
// not wait for a thread that may be the one that crashed.
struct Where {
    std::uint64_t frame;
    std::uint32_t pc, ra, sp;
    int ee_thread;
    std::uint32_t syscall, syscall_pc;
    bool syscall_known;
};
Where where();

// The last system call of the game, noted where the kernel takes it (one relaxed store; the report reads it).
extern std::atomic<std::uint64_t> g_last_syscall;
inline void note_syscall(std::uint32_t number, std::uint32_t pc) {
    g_last_syscall.store((static_cast<std::uint64_t>(number) << 32) | pc, std::memory_order_relaxed);
}

// The crash report installs a function here that is called by enter_thread() for each thread.
void set_thread_hook(void (*hook)());

} // namespace ps2::crash
