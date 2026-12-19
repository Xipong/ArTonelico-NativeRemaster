#include "crash.hpp"
#include "build_identity.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_scene_trace.hpp"
#include "ps2/crash.hpp"
#include "ps2/terminal_log.hpp"
#include "ps2/disc.hpp"
#include "game_data_boot.hpp"
#include "ps2/os.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "at1_text_overlay.hpp"
#include "at1_retail_elf.hpp"
#include "at1_text_bootstrap.hpp"
#include "at1_ui_text.hpp"
#include "at1_texture_labels.hpp"
#include "at1_widescreen.hpp"
#include "at1_fastboot.hpp"
#include "at1_native_resources.hpp"
#include "at1_native_music.hpp"
#include "ps2/native_lossless_game.hpp"
#include "ps2/audio_clock.hpp"
#include <iostream>
#include "music_capture_file.hpp"
#include "input/desktop/coordinator.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_scene_capture.hpp"

namespace ps2::renderer::at1_fmv {void prepare_subtitle_source() noexcept;}

#include "big_stack_thread.hpp"
#include "window.hpp"
#include "../runtime/src/render/gpu/gpu.hpp"
#ifdef PS2_PROFILE
#include "profile.hpp"
#endif

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <stdexcept>
#include <string_view>
#include <sstream>
#include <system_error>
#include <vector>
#include <atomic>
#include <chrono>
#include <thread>
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif
#include <deque>
#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <timeapi.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <unistd.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#include <fcntl.h>
#endif

void register_generated_code();

namespace {

template <class Number>
bool read_decimal(std::string_view text, Number &value) {
    const auto end = text.data() + text.size();
    const auto [next, error] = std::from_chars(text.data(), end, value);
    return error == std::errc{} && next == end;
}

unsigned language_number(std::string_view text) {
    static constexpr std::string_view codes[] = {"", "en", "fr", "es", "de", "it", "nl", "pt"};
    for (unsigned n = 1; n < std::size(codes); ++n)
        if (text == codes[n]) return n;
    unsigned n = 0;
    return read_decimal(text, n) && n >= 1 && n < std::size(codes) ? n : 0;
}

int usage() {
    std::fprintf(stderr,
                 "audio outputs: ArTonelico.exe --list-audio-devices\n"
                 "pack check: ArTonelico.exe --check-music-pack[-deep] manifest.txt\n"
                 "usage: ps2run GAME_DATA_DIR [--arg text]... [--frames n] [--ntsc] [--misses file]\n"
                 "              [--memcard card.ps2] [--pal | --ntsc] [--trace-syscalls] [--trace-io] [--trace-threads]\n"
                 "              [--trace-iop] [--trace-iop-hle] [--frames-dir dir] [--frame-every n] [--frame-at n]...\n"
                 "              [--press frame:button[+button][:frames]]... [--window] [--fullscreen]\n"
                 "              [--save-state frame:file] [--load-state file|newest] [--widescreen] [--skip-title-opening]\n"
                 "              [--record file] [--no-record] [--replay file [--replay-continue]] [--rtc seconds] [--user-data dir]\n");
    return 2;
}

#ifdef _WIN32
// On Windows ps2run is a window (GUI) program, so a double-click or a shortcut opens no console window. Such a program starts
// with no stdout or stderr unless its parent handed it a pipe or a file. This gives the output back where there is one:
//   - a stream the parent passed (a pipe, a file, NUL: port.sh, report.py, autotests.py, `> log.txt`) is used as it is;
//   - otherwise the program joins the console of its parent (cmd, PowerShell, Windows Terminal), so the log shows there;
//   - with no console either (double-click, shortcut, the app) the stream goes to NUL, so a write is harmless.
bool has_std_handle(DWORD which) {
    const HANDLE h = GetStdHandle(which);
    return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
}

void connect_stream(std::FILE *stream, DWORD which, bool console) {
    // the C stream (printf, std::cerr) and the Windows handle (code that writes to it directly, like the Vulkan backend) both move
    const char *target = console ? "CONOUT$" : "NUL";
    if (!std::freopen(target, "wb", stream)) std::freopen("NUL", "wb", stream);
    const wchar_t *wide_target = console ? L"CONOUT$" : L"NUL";
    HANDLE h = CreateFileW(wide_target, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) SetStdHandle(which, h);
}

void connect_output() {
    const bool need_out = !has_std_handle(STD_OUTPUT_HANDLE), need_err = !has_std_handle(STD_ERROR_HANDLE);
    if (need_out || need_err) {
        // joins the console of the parent; "access denied" means this process has a console already. No console at all
        // (double-click, shortcut, a program without a window) fails here, and the missing streams go to NUL.
        const bool console = AttachConsole(ATTACH_PARENT_PROCESS) || GetLastError() == ERROR_ACCESS_DENIED;
        if (need_out) connect_stream(stdout, STD_OUTPUT_HANDLE, console);
        if (need_err) connect_stream(stderr, STD_ERROR_HANDLE, console);
    }
    // binary, so a log line ends in LF like on Linux (a stream without a descriptor has none to set)
    for (std::FILE *stream : {stdout, stderr}) {
        const int fd = _fileno(stream);
        if (fd >= 0) _setmode(fd, _O_BINARY);
    }
}
#endif

// While a window is open the runner's log (stderr) is kept in two more places: in memory (the last lines go into an F9 report) and
// in a file, logs\ps2run_<date>_<time>.log in the user data directory (the newest 10 are kept). A program started by a double-click or a
// shortcut has no console, so without the file nobody could read what it said before it crashed. The log still reaches the
// original stderr (the console, a pipe, a file the parent passed, or nothing) as before and in the same order: stderr is pointed at
// a pipe, and a thread passes what comes out of it on.
class LogTee {
public:
    ~LogTee() { stop(); }

    bool start(const std::filesystem::path &folder) {
        if (active_) return true;
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        std::vector<std::filesystem::path> old;
        for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            const std::string name = ps2::os::utf8(it->path().filename());
            if (name.rfind("ps2run_", 0) == 0 && name.size() > 4 && name.compare(name.size() - 4, 4, ".log") == 0) old.push_back(it->path());
        }
        std::sort(old.begin(), old.end());
        for (std::size_t i = 0; i + 9 < old.size(); ++i) std::filesystem::remove(old[i], error);
        const std::time_t t = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &t);
#else
        localtime_r(&t, &local);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", &local);
        // two runs that start in the same second must not share a file
        std::filesystem::path file = folder / (std::string("ps2run_") + stamp + ".log");
        for (int n = 2; std::filesystem::exists(file, error) && n < 100; ++n) file = folder / (std::string("ps2run_") + stamp + "_" + std::to_string(n) + ".log");
        path_ = ps2::os::utf8(file);
        int fds[2];
#ifdef _WIN32
        // connect_output() can reopen stderr on a descriptor other than 2.
        err_fd_ = _fileno(stderr);
        saved_ = err_fd_ < 0 ? -1 : _dup(err_fd_);
        const bool pipe_ready = saved_ >= 0 && _pipe(fds, 1 << 20, _O_BINARY | _O_NOINHERIT) == 0;
#else
        err_fd_ = fileno(stderr);
        saved_ = err_fd_ < 0 ? -1 : dup(err_fd_);
        const bool pipe_ready = saved_ >= 0 && pipe(fds) == 0;
#endif
        if (!pipe_ready) {
            if (saved_ >= 0) close_fd(saved_);
            return false;
        }
        if (!redirect_stderr(fds[1])) {
            for (const int fd : {fds[0], fds[1], saved_}) close_fd(fd);
            return false;
        }
        read_fd_ = fds[0];
        write_fd_ = fds[1];
        active_ = true;
        file_ = ps2::os::open(path_, "ab");
        try {
            thread_ = std::thread([this] { pump(); });
        } catch (const std::system_error &) {
            stop();
            return false;
        }
        if (!file_) std::fprintf(stderr, "[log] cannot write to %s\n", ps2::os::utf8(folder).c_str());
        else std::fprintf(stderr, "[log] this log is also written to %s\n", path_.c_str());
        return true;
    }

    // Like flush(), and when the copy thread has not got to the line in time (it is slow or stuck, for example while a virus scanner
    // holds the file), `last` is appended to the log file from here, so a crash line is in the file even then. Used by the crash handlers.
    void flush_or_write(int wait_ms, const char *last, std::size_t size) {
        if (!active_) return;
        if (flush(wait_ms)) return;
        if (path_.empty() || !size) return;
#ifdef _WIN32
        const HANDLE h = CreateFileW(ps2::os::path(path_).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        WriteFile(h, last, static_cast<DWORD>(size), &written, nullptr);
        CloseHandle(h);
#else
        const int fd = open(path_.c_str(), O_WRONLY | O_APPEND);
        if (fd < 0) return;
        const ssize_t ignored = write(fd, last, size);
        (void)ignored;
        close(fd);
#endif
    }

    // Everything written so far has been passed on and recorded when this returns (or wait_ms has passed). It takes no lock, so it
    // is safe in a crash handler even when the thread that crashed was holding one.
    bool flush(int wait_ms) {
        if (!active_) return true;
        const std::uint64_t want = ++sent_;
        put(write_fd_, kMarker.data(), kMarker.size());
        for (int waited = 0; seen_.load() < want && waited < wait_ms; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return seen_.load() >= want;
    }

    // stderr goes straight to where it went before; the file is closed. Safe to call twice.
    void stop() {
        if (!active_) return;
        if (thread_.joinable()) flush(500);
        active_ = false;
        if (!redirect_stderr(saved_)) close_fd(err_fd_);
        close_fd(write_fd_);
        if (thread_.joinable()) thread_.join();
        close_fd(read_fd_);
        close_fd(saved_);
        if (file_) std::fclose(file_);
        file_ = nullptr;
    }

    std::string tail(std::size_t lines) {
        std::lock_guard<std::mutex> hold(m_);
        std::string out;
        for (std::size_t i = ring_.size() > lines ? ring_.size() - lines : 0; i < ring_.size(); ++i) out += ring_[i] + "\n";
        return out + partial_;
    }

    std::string head(std::size_t lines) {
        std::lock_guard<std::mutex> hold(m_);
        std::string out;
        for (std::size_t i = 0; i < head_.size() && i < lines; ++i) out += head_[i] + "\n";
        return out;
    }

private:
    // The marker acknowledges all preceding bytes and stays out of log output.
    static constexpr std::string_view kMarker = "\x1e<ps2run-log-flush>\x1e\n";
    static constexpr std::size_t kRingLines = 600, kHeadLines = 100;
    static constexpr std::size_t kFileLimit = 64u << 20;

    static void close_fd(int fd) {
#ifdef _WIN32
        _close(fd);
#else
        close(fd);
#endif
    }

    bool redirect_stderr(int fd) const {
#ifdef _WIN32
        if (_dup2(fd, err_fd_) != 0) return false;
        _setmode(err_fd_, _O_BINARY);
        SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(err_fd_)));
#else
        while (dup2(fd, err_fd_) < 0)
            if (errno != EINTR) return false;
#endif
        return true;
    }

    static void put(int fd, const char *data, std::size_t size) {
        while (size) {
#ifdef _WIN32
            const int n = _write(fd, data, static_cast<unsigned>(std::min<std::size_t>(size, 1u << 20)));
#else
            const ssize_t n = write(fd, data, size);
            if (n < 0 && errno == EINTR) continue;
#endif
            if (n <= 0) return;
            data += n;
            size -= static_cast<std::size_t>(n);
        }
    }

    void pump() {
        ps2::crash::enter_thread(ps2::crash::Thread::Log);
        char buffer[8192];
        std::size_t pending = 0;
        for (;;) {
#ifdef _WIN32
            const int n = _read(read_fd_, buffer + pending, sizeof buffer - pending);
#else
            const ssize_t n = read(read_fd_, buffer + pending, sizeof buffer - pending);
            if (n < 0 && errno == EINTR) continue;
#endif
            if (n <= 0) {
                if (pending) record({buffer, pending});
                return;
            }
            std::string_view chunk(buffer, pending + static_cast<std::size_t>(n));
            for (auto at = chunk.find(kMarker); at != std::string_view::npos; at = chunk.find(kMarker)) {
                if (at) record(chunk.substr(0, at));
                chunk.remove_prefix(at + kMarker.size());
                ++seen_;
            }
            // Pipe reads can split a marker. Retain only a matching suffix.
            pending = std::min(chunk.size(), kMarker.size() - 1);
            while (pending && !kMarker.starts_with(chunk.substr(chunk.size() - pending))) --pending;
            const auto used = chunk.size() - pending;
            if (used) record(chunk.substr(0, used));
            if (pending) std::memmove(buffer, chunk.data() + used, pending);
        }
    }

    void record(std::string_view part) {
        put(saved_, part.data(), part.size());
        std::lock_guard<std::mutex> hold(m_);
        if (file_ && written_ < kFileLimit) {
            std::fwrite(part.data(), 1, part.size(), file_);
            std::fflush(file_);
            written_ += part.size();
            if (written_ >= kFileLimit) std::fputs("\n[log] this file reached 64 MB and stops here\n", file_);
        }
        for (const char c : part) {
            if (c != '\n') {
                if (partial_.size() < 4000) partial_ += c;
                continue;
            }
            if (!partial_.empty() && partial_.back() == '\r') partial_.pop_back();
            if (head_.size() < kHeadLines) head_.push_back(partial_);
            ring_.push_back(std::move(partial_));
            partial_.clear();
            if (ring_.size() > kRingLines) ring_.pop_front();
        }
    }

    bool active_ = false;
    int read_fd_ = -1, write_fd_ = -1, saved_ = -1, err_fd_ = 2;
    std::FILE *file_ = nullptr;
    std::string path_;
    std::thread thread_;
    std::mutex m_;
    std::atomic<std::uint64_t> sent_{0}, seen_{0};
    std::uint64_t written_ = 0;
    std::deque<std::string> ring_;
    std::vector<std::string> head_;
    std::string partial_;
};

LogTee g_log;

// After a crash the card is never written over the card file (the card in memory may be half of a save, or damaged): the newest
// card, if it changed since the file was last written, goes to "<card>.crash.ps2" beside it. This saves it and puts the line about
// it into `line` (snprintf only: no allocation, no stream lock), returning the line's length, 0 for none.
int crash_card_line(char *line, std::size_t size) {
    const char *where = nullptr;
    int length = 0;
    switch (ps2::save_memory_card_after_crash(&where)) {
    case 1:
        length = std::snprintf(line, size, "[mc] the card changed less than a second before the crash; that newest card is kept in %s (the card file keeps the last card written normally)\n", where);
        break;
    case 2: length = std::snprintf(line, size, "[mc] the card was being changed when the program crashed; the card file keeps the last card written normally\n"); break;
    case 3: length = std::snprintf(line, size, "[mc] the card changed before the crash, but no copy could be written; the card file keeps the last card written normally\n"); break;
    default: break;
    }
    return length < 0 ? 0 : std::min<int>(length, static_cast<int>(size) - 1);
}

#ifdef _WIN32
// The memory card file is written when the game saves (50 frames after its last write) and again whenever the game ends. These
// two cover the ways a Windows program can be ended from outside while it is running:
//   - Ctrl+C, Ctrl+Break or closing the console window the program was started from (it is told, then given a few seconds):
//     the card file is written, as when the window is closed (unless a card command is in the middle of a page right then);
//   - a crash (an unhandled exception in the program itself): the newest card goes beside the card file, never over it
//     (crash_card_line, from after_crash).
// Both then let the system do what it would have done anyway: the program ends.
BOOL WINAPI on_console_event(DWORD) {
    ps2::flush_memory_card(true);
    return FALSE;
}
#else
// Linux and macOS: the memory card is not written inside the signal handler: almost nothing is safe there (an abort from a damaged heap
// comes while the allocator's lock is held, and the first allocation would hang the program instead of ending it). A helper thread,
// started with the handlers, waits on a pipe; after_crash wakes it with one byte (write() is safe in a handler) and waits up to two
// seconds for it. After SIGHUP (the terminal was closed, as Ctrl+C) the helper writes the card file as usual; after a crash or an abort
// it puts the newest card beside the card file, never over it (crash_card_line). SIGINT and SIGTERM are SDL's: it turns them into
// "window closed". SIGKILL (the compositor's "not responding" window, `hyprctl kill`) cannot be caught; a run that ends with neither
// "[ee] stopped after ..." nor a [crash] line has had one.
int g_card_wake[2] = {-1, -1};
std::atomic<int> g_card_done{0};  // lock-free, so the handler may read it

void card_helper() {
    char what = 0;
    for (;;) {
        const ssize_t got = read(g_card_wake[0], &what, 1);
        if (got == 1) break;
        if (got < 0 && errno == EINTR) continue;
        return;
    }
    if (what == 'h') ps2::flush_memory_card(true);
    else {
        char line[640];
        const int length = crash_card_line(line, sizeof line);
        if (length > 0) {
            ssize_t ignored = write(2, line, static_cast<std::size_t>(length));
            (void)ignored;
        }
    }
    g_card_done.store(1);
}

void start_card_helper() {
    if (pipe(g_card_wake) == 0) std::thread(card_helper).detach();
    else g_card_wake[0] = g_card_wake[1] = -1;
}
#endif

// What a crash does after host/crash.cpp has written its lines: the newest memory card is kept beside the card file
// (a closed terminal writes the card file as usual), and the log copy gets everything; if the copy thread is stuck (or is the thread
// that crashed), the report's lines go into the log file from here. Only file handles and fixed buffers: another thread may hold a lock.
void after_crash([[maybe_unused]] bool crashed, [[maybe_unused]] const char *report, [[maybe_unused]] std::size_t size) {
    static char all[8192 + 640];
    std::size_t length = 0;
#ifdef _WIN32
    char card[640];
    const int card_length = crash_card_line(card, sizeof card);
    if (card_length > 0) {
        DWORD written = 0;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), card, static_cast<DWORD>(card_length), &written, nullptr);
    }
#else
    const char what = crashed ? 'c' : 'h';
    if (g_card_wake[1] >= 0 && write(g_card_wake[1], &what, 1) == 1)
        for (int i = 0; i < 200 && !g_card_done.load(); ++i) {
            struct timespec pause = {0, 10 * 1000 * 1000};
            nanosleep(&pause, nullptr);
        }
    const int card_length = 0;  // the helper wrote its line itself
    const char *card = "";
#endif
    length = std::min(size, sizeof all - 640);
    std::memcpy(all, report, length);
    if (card_length > 0) {
        std::memcpy(all + length, card, static_cast<std::size_t>(card_length));
        length += static_cast<std::size_t>(card_length);
    }
    g_log.flush_or_write(1500, all, length);
}

}

// One line about the machine for the log, next to the [gpu] lines: a tester's log then says which processor (and how many cores) the speed
// was seen on. The name comes from CPUID on x86 (any system); the core count and the split into fast and small cores (an "efficiency
// class" of Windows) from Windows' own list; elsewhere only the number of logical processors is known.
static void log_machine() {
    std::string name = "unknown processor";
#if defined(__x86_64__) || defined(__i386__)
    unsigned int regs[12] = {};
    if (__get_cpuid_max(0x80000000u, nullptr) >= 0x80000004u) {
        for (unsigned int i = 0; i < 3; ++i) __cpuid(0x80000002u + i, regs[i * 4], regs[i * 4 + 1], regs[i * 4 + 2], regs[i * 4 + 3]);
        name.assign(reinterpret_cast<const char *>(regs), 48);
        name.resize(std::strlen(name.c_str()));
        const auto first = name.find_first_not_of(' ');
        name = first == std::string::npos ? std::string("unknown processor") : name.substr(first);
    }
#endif
    char detail[160] = "";
    const unsigned int logical = std::thread::hardware_concurrency();
#ifdef _WIN32
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    std::vector<unsigned char> buffer(bytes);
    int cores = 0, best = -1, fast = 0;
    std::vector<int> classes;
    if (bytes && GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &bytes)) {
        for (DWORD at = 0; at < bytes;) {
            const auto *info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *>(buffer.data() + at);
            if (info->Size == 0) break;
            ++cores;
            classes.push_back(info->Processor.EfficiencyClass);
            best = std::max<int>(best, info->Processor.EfficiencyClass);
            at += info->Size;
        }
        for (const int c : classes) fast += c == best;
    }
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    const double gigabytes = GlobalMemoryStatusEx(&memory) ? static_cast<double>(memory.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0) : 0.0;
    if (cores > 0 && fast < cores) std::snprintf(detail, sizeof detail, "%d cores (%d fast, %d small), %u logical processors", cores, fast, cores - fast, logical);
    else if (cores > 0) std::snprintf(detail, sizeof detail, "%d cores, %u logical processors", cores, logical);
    else std::snprintf(detail, sizeof detail, "%u logical processors", logical);
    if (gigabytes > 0.0) std::snprintf(detail + std::strlen(detail), sizeof detail - std::strlen(detail), ", %.0f GB RAM", gigabytes);
#else
    std::snprintf(detail, sizeof detail, "%u logical processors", logical);
#endif
    std::fprintf(stderr, "[cpu] %s: %s\n", name.c_str(), detail);
}

// Headless capture uses the same published source marker as the window.
static int run_threads_headless(const std::function<int()> &emulate) {
    ps2::init_graphics();
    ps2::g_options.on_vblank = [] { ps2::post_present(); };
    ps2::start_render_thread();
    std::atomic<bool> done{false};
    int result = 0;
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        ps2::publish_render_work();
        done.store(true);
        ps2::wake_render_thread();
    });
    const bool drain=!ps2::g_options.frames_dir.empty();
    for (;;) {
        const auto ticket=ps2::render_wake_ticket();
        const bool finished=done.load();
        const bool finishing_profile=finished && !drain;
        if(finishing_profile && !ps2::renderer::profile_report_pending())break;
        // A profile alone only needs its last requested marker. A zero
        // budget consumes one ordered unit and returns before later work.
        const auto state=ps2::render_pending(false,{},finishing_profile ? 0.0 : 8.0);
        if (ps2::render_waiting(state)) {
            const auto interval=state==ps2::Rendered::waiting_gpu ? ps2::gpu_fence_poll_interval : std::chrono::milliseconds(4);
            const auto deadline=std::chrono::steady_clock::now()+interval;
            if (!ps2::wait_render_deadline(deadline,ticket,true))
                std::this_thread::sleep_until(deadline);
        } else if (state==ps2::Rendered::idle) {
            if (finished) break;
            ps2::wait_render_work(4,ticket);
        }
    }
    emulation.join();
    ps2::disc::report_archive_stats();
    ps2::report_render_statistics();
    ps2::renderer::gpu::shutdown();
    ps2::tail_trace::finish_events(stderr);
    std::fflush(nullptr);
    std::_Exit(result);
}

static int run_game(int argc, char **argv) {
    const ps2::tail_trace::DeferEvents tail_events;
    // Vblank advances the EE tick just before kPresent seals the open source.
    ps2::scene_trace::start([] { return ps2::frame_count()+1; });
    using BootClock = std::chrono::steady_clock;
    const bool boot_profile = ps2::os::env("AT1_BOOT_PROFILE") == "1";
    const auto host_entry = BootClock::now();
    const auto boot_mark = [boot_profile](const char *stage, BootClock::time_point at = BootClock::now()) {
        if (boot_profile) std::fprintf(stderr, "[boot-profile] stage=%s ns=%lld\n", stage,
            static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                at.time_since_epoch()).count()));
    };
    // first: what can go wrong from here on is reported (crash::install), and this thread keeps stack for the report
#ifdef _WIN32
    ps2::host::reserve_crash_stack();
#endif
    crash::install(after_crash);
#ifndef _WIN32
    start_card_helper();
#endif
    ps2::crash::enter_thread(ps2::crash::Thread::Main);
#ifdef _WIN32
    // The runtime uses short SDL/condition-variable waits; request 1 ms timer granularity for Windows pacing.
    timeBeginPeriod(1);
    connect_output();
#endif
    if (argc >= 2 && std::string_view(argv[1]) == "--list-audio-devices") {
        if(argc!=2){std::fputs("usage: ArTonelico.exe --list-audio-devices\n",stderr);return 2;}
        return list_audio_outputs(std::cout);
    }
    // Pack diagnostics need no disc, translated game, SDL or audio device.
    if (argc >= 2 && (std::string_view(argv[1]) == "--check-music-pack" || std::string_view(argv[1]) == "--check-music-pack-deep")) {
        if (argc != 3) { std::fputs("usage: ArTonelico.exe --check-music-pack[-deep] manifest.txt\n", stderr); return 2; }
        return ps2::iop::native_music::inspect_game_lossless_pack(ps2::os::path(argv[2]), std::cout, std::string_view(argv[1]) == "--check-music-pack-deep");
    }
    if (argc < 2 || argv[1][0] == '-') return usage();
    const auto install_dir = ps2::os::path(argv[1]);
#ifdef _WIN32
    SetConsoleCtrlHandler(on_console_event, TRUE);
#endif
#ifdef _WIN32
    std::atexit([] { timeEndPeriod(1); ps2::flush_memory_card(); });
#else
    std::atexit([] { ps2::flush_memory_card(); });
#endif
    std::vector<std::string> args{ps2::host::game_program};
    [[maybe_unused]] bool window = false, fullscreen = false;
    std::string load_path, user_dir = ".";
    bool no_record = false, skip_title_opening = false;
    for (int i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        ps2::g_options.command_line += (i ? " " : "") + (a.find_first_of(" \t") == std::string::npos ? a : "\"" + a + "\"");
    }
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--arg" && i + 1 < argc) args.push_back(argv[++i]);
        else if (a == "--frames" && i + 1 < argc) {
            if (!read_decimal(argv[++i], ps2::g_options.max_frames)) return usage();
        }
        else if (a == "--ntsc" || a == "--pal") {
            ps2::g_options.pal = a == "--pal";
            ps2::g_options.rate_forced = true;
        }
        else if (a == "--misses" && i + 1 < argc) ps2::g_options.misses_path = argv[++i];
        else if (a == "--trace-syscalls") ps2::g_options.trace_syscalls = true;
        else if (a == "--widescreen") ps2::g_options.widescreen = true;
        else if (a == "--skip-title-opening") skip_title_opening = true;
        else if (a == "--language" && i + 1 < argc) {
            ps2::g_options.language = language_number(argv[++i]);
            if (!ps2::g_options.language) return usage();
        }
        else if (a == "--trace-io") ps2::g_options.trace_io = true;
        else if (a == "--trace-threads") ps2::g_options.trace_threads = true;
        else if (a == "--user-data" && i + 1 < argc) user_dir = argv[++i];
        else if (a == "--memcard" && i + 1 < argc) ps2::g_options.memcard_path = argv[++i];
        else if (a == "--trace-iop") ps2::g_options.trace_iop_modules = true;
        else if (a == "--trace-iop-hle") ps2::g_options.trace_iop_hle = true;
        else if (a == "--frames-dir" && i + 1 < argc) ps2::g_options.frames_dir = argv[++i];
        else if (a == "--frame-at" && i + 1 < argc) {
            std::uint64_t frame = 0;
            if (!read_decimal(argv[++i], frame)) return usage();
            ps2::g_options.frame_capture_frames.push_back(frame);
        }
        else if (a == "--press" && i + 1 < argc) {
            ps2::Press press;
            if (!ps2::parse_press(argv[++i], press)) return usage();
            ps2::g_options.presses.push_back(press);
        }
        else if (a == "--axis" && i + 1 < argc) {
            ps2::AxisPress press;
            if (!ps2::parse_axis(argv[++i], press)) return usage();
            ps2::g_options.axis_presses.push_back(press);
        }
        else if (a == "--window") window = true;
        else if (a == "--fullscreen") window = fullscreen = true;
        else if (a == "--frame-every" && i + 1 < argc) {
            if (!read_decimal(argv[++i], ps2::g_options.frame_every)) return usage();
        }
        else if (a == "--save-state" && i + 1 < argc) {
            const std::string spec = argv[++i];
            const auto colon = spec.find(':');
            if (colon == std::string::npos || colon + 1 == spec.size() ||
                !read_decimal(std::string_view(spec).substr(0, colon), ps2::g_options.save_state_frame)) return usage();
            ps2::g_options.save_state_path = spec.substr(colon + 1);
        }
        else if (a == "--load-state" && i + 1 < argc) load_path = argv[++i];
        else if (a == "--record" && i + 1 < argc) ps2::g_options.record_path = argv[++i];
        else if (a == "--no-record") no_record = true;
        else if (a == "--replay" && i + 1 < argc) ps2::g_options.replay_path = argv[++i];
        else if (a == "--replay-continue") ps2::g_options.replay_continue = true;
        else if (a == "--rtc" && i + 1 < argc) {
            if (!read_decimal(argv[++i], ps2::g_options.rtc_epoch)) return usage();
        }
        else return usage();
    }
    std::sort(ps2::g_options.frame_capture_frames.begin(), ps2::g_options.frame_capture_frames.end());
    ps2::g_options.frame_capture_frames.erase(
        std::unique(ps2::g_options.frame_capture_frames.begin(), ps2::g_options.frame_capture_frames.end()),
        ps2::g_options.frame_capture_frames.end());

    std::error_code error;
    const auto data_dir = std::filesystem::absolute(ps2::os::path(user_dir), error).lexically_normal();
    if (error || !std::filesystem::is_directory(data_dir, error)) {
        std::fprintf(stderr, "[user-data] not a directory: %s\n", user_dir.c_str());
        return 1;
    }
    ps2::g_options.user_data_dir = ps2::os::utf8(data_dir);
    ps2::g_options.game_data_dir = ps2::os::utf8(install_dir);
    if ((window || ps2::os::env("PS2_LOG_COPY") == "1") && ps2::os::env("PS2_NO_LOG_COPY").empty()
        && g_log.start(data_dir / "logs")) {
        ps2::terminal_log::preserve = [](const char *line, std::size_t n) { g_log.flush_or_write(300,line,n); };
        ps2::g_options.recent_log = [](std::size_t lines) { return g_log.tail(lines); };
        ps2::g_options.first_log = [](std::size_t lines) { return g_log.head(lines); };
        ps2::g_options.on_exit = [] { g_log.stop(); };
        std::atexit([] { g_log.stop(); });
    }
    // stderr can be redirected twice during startup (GUI and log copy).
    // Keep the entry timestamp, but emit it into the same log as Present.
    boot_mark("host-enter", host_entry);
    ps2::host::log_build_identity(stderr);

    // The expensive UNC/RPK admission and the native Vulkan compiler are
    // independent. Keep restored/diagnostic sessions on their existing
    // startup ordering; ordinary cold starts join before any game consumer.
    bool overlap_mount = window && load_path.empty() && ps2::g_options.replay_path.empty() &&
        ps2::g_options.frames_dir.empty() && ps2::os::env("PS2_NATIVE_SNAPSHOT").empty() &&
        ps2::os::env("PS2_PRESENT_CAPTURE_FRAMES").empty() && ps2::os::env("PS2_GPU_SCENE_AUDIT").empty();
    const auto mount_synchronously = [&] {
        boot_mark("mount-begin");
        if (!ps2::host::open_game_data(install_dir)) {
            std::fprintf(stderr, "[game-data] cannot mount %s\n", argv[1]);
            return false;
        }
        boot_mark("mount-ready");
        return true;
    };
    if (!overlap_mount && !mount_synchronously()) return 1;
    // Subtitle validation borrows the published mount, not the private candidate.
    std::future<void> subtitle_prepare;
    const auto prepare_subtitles = [&] {
        const auto *subtitle_pack=std::getenv("PS2_AT1_MOVIE_SUBTITLES");
        if (window && subtitle_pack && *subtitle_pack) {
            try {
                subtitle_prepare=std::async(std::launch::async, ps2::renderer::at1_fmv::prepare_subtitle_source);
                return;
            } catch (const std::system_error &) {}
        }
        ps2::renderer::at1_fmv::prepare_subtitle_source();
    };
    if (!overlap_mount) prepare_subtitles();

    const auto read_boot = [boot_mark](const ps2::disc::PreparedInstallation *source = nullptr) {
        boot_mark("elf-read-begin");
        auto bytes = ps2::host::read_boot(source ? source->program() :
            ps2::disc::open_native_file(ps2::host::game_program));
        boot_mark("elf-read-ready");
        return bytes;
    };
    std::future<std::vector<std::uint8_t>> boot_read;
    std::vector<std::uint8_t> boot_bytes;
    std::optional<ps2::RetailElf> retail_elf;
    std::optional<std::uint32_t> boot_entry;
    const auto load_boot = [&] {
        if (boot_entry) return 0;
        try {
            if (!retail_elf) {
                boot_bytes = boot_read.valid() ? boot_read.get() : read_boot();
                retail_elf.emplace(boot_bytes);
            }
        } catch (const std::exception &error) {
            std::fprintf(stderr, "[game-data] installed boot.elf read failed: %s\n", error.what());
            return 2;
        }
        std::uint32_t entry = 0;
        if (!ps2::load_elf(boot_bytes, entry)) {
            std::fputs("cannot load installed boot.elf\n", stderr);
            return 1;
        }
        boot_entry = entry;
        return 0;
    };
    // The text worker joins before its borrowed boot bytes are destroyed.
    std::optional<ps2::at1_text::PreparedText> prepared_text;
    const auto bind_text = [&retail_elf, &prepared_text, boot_mark] {
        boot_mark("text-bind-begin");
        std::string error;
        const ps2::at1_text::ColdTextElf source(*retail_elf);
        const bool ok = prepared_text ?
            ps2::at1_text::install_prepared(std::move(*prepared_text), source, error) :
            ps2::at1_text::configure_from_environment(source, error);
        boot_mark("text-bind-end");
        return std::pair(ok, std::move(error));
    };
    std::future<std::pair<bool, std::string>> text_prepare;
    const auto start_boot_read = [&] {
        try { boot_read = std::async(std::launch::async, read_boot, nullptr); }
        catch (const std::system_error &) {} // use the normal synchronous read
    };
#ifdef _WIN32
    if (window && !overlap_mount) start_boot_read();
#endif

    if (window && !open_window(fullscreen)) return 1;
    if (window) boot_mark("window-ready");
    // SDL settings/environment are stable now. The private mount worker never
    // mutates EE, the current disc, UI state or a renderer object. It has
    // exclusive use of the immutable image and text candidate until get().
    // This future joins before those locals die, including attach failures.
    std::future<ps2::disc::PreparedInstallation> prepared_mount;
    if (overlap_mount) {
        boot_mark("mount-begin");
        try {
            prepared_mount = std::async(std::launch::async,
                [directory=ps2::os::utf8(install_dir), boot_mark, read_boot,
                 &boot_bytes, &retail_elf, &prepared_text] {
                    auto prepared=ps2::disc::prepare_installation(directory);
                    boot_mark("mount-prepared");
                    if (!prepared) return prepared;
                    // Authenticate exactly the bytes the owner will load. No
                    // second open or borrowed view of the current mount.
                    boot_bytes = read_boot(&prepared);
                    retail_elf.emplace(boot_bytes);
                    boot_mark("elf-checked");
                    if (!retail_elf->bytes().empty() && ps2::at1_text::requested()) {
                        boot_mark("story-prepare-begin");
                        prepared_text = ps2::at1_text::prepare_from_environment(
                            ps2::at1_text::ColdTextElf(*retail_elf),
                            [&prepared](std::string_view name, std::size_t limit) {
                                return prepared.named_resource(name, limit);
                            });
                        boot_mark("story-prepare-end");
                    }
                    return prepared;
                });
        } catch (const std::system_error &) {
            overlap_mount=false;
            if (!mount_synchronously()) return 1;
            prepare_subtitles();
            start_boot_read();
        }
    }
    // Called on the SDL/initialization owner after Vulkan is ready, before
    // creating the graphics or EE worker. No partial installation escapes.
    const auto finish_window_startup = [&]() -> int {
        if (!prepared_mount.valid()) return 0;
        boot_mark("graphics-attached");
        ps2::disc::PreparedInstallation installation;
        try {
            installation = prepared_mount.get();
        } catch (const std::exception &error) {
            std::fprintf(stderr, "[game-data] installed boot.elf read failed: %s\n", error.what());
            return 2;
        }
        if (!ps2::disc::publish_installation(std::move(installation))) {
            std::fprintf(stderr, "[game-data] cannot mount %s\n", argv[1]);
            return 1;
        }
        boot_mark("mount-ready");
        prepare_subtitles();
        return 0;
    };
    register_generated_code();
    const auto emulate = [&]() -> int {
        boot_mark("graphics-ready");
        if (subtitle_prepare.valid()) subtitle_prepare.get();
        ps2::crash::enter_thread(ps2::crash::Thread::Game);  // the emulation thread (named again in ps2::run, the same name)
        if (const int error = load_boot()) return error;
#ifdef _WIN32
        if (overlap_mount && ps2::at1_text::requested()) {
            // Install only after checked load_elf: publishing earlier would
            // arm the warm-reload refusal against our own first ELF.
            try { text_prepare = std::async(std::launch::async, bind_text); }
            catch (const std::system_error &) {}
        }
#endif
        std::string text_error;
        if (retail_elf->bytes().empty() ||
            !ps2::at1_desktop_pointer::session().bind_cold_boot(ps2::at1_pointer::retail_sha256)) {
            std::fprintf(stderr, "[at1-pointer] actual boot ELF binding failed\n");
            return 2;
        }
        const auto verified_loaded_elf_sha256 = ps2::at1_pointer::retail_sha256;
        boot_mark("ee-elf-bound");
        const auto resource_path = install_dir / "fonts.at1res";
        if (!ps2::at1_native_resources::session().configure(resource_path, verified_loaded_elf_sha256, text_error))
            std::fprintf(stderr, "[at1-resource] original fallback: %s\n", text_error.c_str());
        // The archive owner admits the source per cue and owns its clock and gain.
        struct LosslessExit {
            ~LosslessExit() {
                const auto stats=ps2::at1_native_music::archive_replacement;
                if(stats.enabled)std::fprintf(stderr, "[at1-music] replacement accepted headers=%llu blocks=%llu frames=%llu rejected=%llu\n",
                    static_cast<unsigned long long>(stats.headers),static_cast<unsigned long long>(stats.blocks),
                    static_cast<unsigned long long>(stats.frames),static_cast<unsigned long long>(stats.rejected));
                ps2::iop::native_music::disable_game_lossless();
            }
        } lossless_exit;
        if (const auto manifest = ps2::os::env("AT1_LOSSLESS_MUSIC"); !manifest.empty()) {
            try {
                const bool enabled = ps2::iop::native_music::configure_game_lossless(
                    verified_loaded_elf_sha256, ps2::os::path(manifest));
                std::fprintf(stderr, "[at1-music] lossless pack %s; source-bound loops use validated V3 metadata\n",
                    enabled ? "configured (per-track admission required)" : "rejected, original fallback");
            } catch (const std::exception &e) {
                ps2::iop::native_music::disable_game_lossless();
                std::fprintf(stderr, "[at1-music] lossless pack error, original fallback: %s\n", e.what());
            }
        }
        // The launcher supplies this only explicitly; inherited PS2_* is stripped.
        struct OriginalCueExit {
            bool active=false;
            ~OriginalCueExit() {
                if(!active)return;
                const auto s=ps2::at1_native_music::original_cue_witness_stats();
                ps2::at1_native_music::disable_original_cue_witness();
                if(s.require_native_adx)
                    std::fprintf(stderr,"[at1-music-cue] consumed native ADX blocks=%llu\n",
                        static_cast<unsigned long long>(s.native_adx_blocks));
                std::fprintf(stderr,
                    "[at1-music-cue] archive=0 member=%u starts=%llu headers=%llu blocks=%llu frames=%llu "
                    "nonzero_frames=%llu stops=%llu rejected=%llu invalidated=%llu; original PCM only\n",
                    unsigned(s.member),static_cast<unsigned long long>(s.starts),static_cast<unsigned long long>(s.headers),
                    static_cast<unsigned long long>(s.blocks),static_cast<unsigned long long>(s.frames),
                    static_cast<unsigned long long>(s.nonzero_frames),static_cast<unsigned long long>(s.stops),
                    static_cast<unsigned long long>(s.rejected),static_cast<unsigned long long>(s.invalidated));
            }
        } original_cue_exit;
        const bool strict_native_adx=ps2::os::env("PS2_AT1_QA_REQUIRE_NATIVE_ADX")=="1";
        const auto requested_cue=ps2::os::env("PS2_AT1_QA_ORIGINAL_MUSIC_CUE");
        if(strict_native_adx&&requested_cue.empty()) {
            std::fprintf(stderr,"[at1-music-cue] strict ADX requires an explicitly selected member\n");
            return 2;
        }
        if (const auto &requested=requested_cue; !requested.empty()) {
            std::uint32_t member{};
            const auto last=requested.data()+requested.size();
            const auto result=std::from_chars(requested.data(),last,member);
            if(result.ec!=std::errc{}||result.ptr!=last||member>0x7fffffffu||
               !ps2::os::env("AT1_LOSSLESS_MUSIC").empty()||
               !ps2::at1_native_music::configure_original_cue_witness(verified_loaded_elf_sha256,member,strict_native_adx)) {
                std::fprintf(stderr,"[at1-music-cue] invalid member, soundtrack override or source mismatch\n");
                return 2;
            }
            original_cue_exit.active=true;
        }
        // Diagnostic opt-in, fixed owned userdata destination, never PCM routing.
        // Configure/export execute on this EE owner, outside run(), including
        // --load/replay and exception exits. No producer-time I/O.
        struct MusicTraceExit {
            std::filesystem::path path;
            ~MusicTraceExit() {
                ps2::at1_native_music::disable_trace();
                if (path.empty()) return;
                try {
                    std::ostringstream out;
                    ps2::at1_native_music::write_trace_json(out);
                    if (!out) throw std::runtime_error("cannot serialize music trace");
                    ps2::host::write_music_capture_new(path,out.str());
                } catch (const std::exception &e) {
                    std::fprintf(stderr, "[at1-music] diagnostic export failed: %s\n", e.what());
                }
            }
        } music_trace;
        if (original_cue_exit.active || ps2::os::env("AT1_NATIVE_MUSIC_TRACE") == "1") {
            const auto dir = data_dir / "diagnostics";
            const auto path = dir / "native-music-trace.json";
            if (std::filesystem::is_symlink(dir) || std::filesystem::exists(path) || std::filesystem::is_symlink(path)) {
                std::fprintf(stderr, "[at1-music] diagnostic path exists/unsafe; move previous trace first\n");
                return 2;
            }
            std::filesystem::create_directories(dir);
            if (!ps2::at1_native_music::configure_trace(verified_loaded_elf_sha256, +[]() noexcept {
                ps2::at1_native_music::ClockSnapshot clock{};
                clock = music_trace_pipe_clock();
                const auto adma=ps2::audio_clock::snapshot();
                clock.adma_valid=adma.valid;clock.adma_epoch=adma.epoch;
                clock.adma_iop_cycles=adma.iop_cycles;
                clock.spu_output_frames=adma.output_frames;clock.spu_sink_frames=adma.sink_frames;
                clock.adma_accepted=adma.accepted;clock.adma_consumed=adma.consumed;clock.adma_queued=adma.queued;
                clock.adma_padding=adma.padding;clock.adma_discarded=adma.discarded;
                clock.timeline_valid = true;
                clock.ee_ticks = ps2::now();
                clock.video_frame = ps2::frame_count();
                return clock;
            })) return 2;
            ps2::audio_clock::configure(true);
            music_trace.path = path;
        }
        ps2::at1_battle_pointer::set_hooks({
            [](ps2::Cpu &c, ps2::at1_battle_pointer::Seam seam) {
                if (seam==ps2::at1_battle_pointer::Seam::actor_reset)
                    ps2::at1_scene_capture::battle_body::retire(c.r[4].w[0]);
                ps2::at1_desktop_pointer::session().battle_observe(c, seam, ps2::guest_source_ram());
            },
            [](ps2::Cpu &c, std::uint32_t original) {
                return ps2::at1_desktop_pointer::session().selector_pressed(c, ps2::writable_guest_source_ram(), original);
            },
            ps2::kernel::set_battle_target_pointer_focus,
            [](ps2::Cpu &c, std::uint32_t original) {
                return ps2::at1_desktop_pointer::session().selector_pressed(c, ps2::writable_guest_source_ram(), original, true);
            },
            [](ps2::Cpu &c,std::uint32_t original,bool down){
                return ps2::at1_desktop_pointer::session().battle_navigation_pressed(c,ps2::guest_source_ram(),original,down);
            },
            [](ps2::Cpu &c,std::uint32_t original,std::uint32_t pc){
                return ps2::at1_desktop_pointer::session().battle_ring_read(c,ps2::guest_source_ram(),original,pc);
            },
            [](const ps2::at1_battle_pointer::BodyDraw &draw) {
                ps2::at1_desktop_pointer::session().battle_body_draw(draw,ps2::guest_source_ram());
            },
            [](const ps2::at1_battle_pointer::PrimitiveDraw &draw) {
                ps2::at1_desktop_pointer::session().battle_primitive_draw(draw,ps2::guest_source_ram());
            },
            [](unsigned stack,unsigned primitive) {
                return ps2::at1_desktop_pointer::session().battle_icon_hovered(stack,primitive,ps2::guest_source_ram());
            }
        });
        std::fprintf(stderr, "[at1-pointer] source-bound desktop coordinator enabled; Attack and single living enemy target click supported; other targets use keyboard/controller\n");
        const bool opening_cold = load_path.empty() && ps2::g_options.replay_path.empty();
        if (skip_title_opening && !opening_cold) {
            std::fprintf(stderr, "[at1-fastboot] startup refused: cold process without replay/state required\n");
            return 2;
        }
        if (opening_cold) {
            if (!ps2::at1_fastboot::session().bind_cold_boot(*retail_elf, ps2::guest_source_ram(),
                                                         text_error, skip_title_opening)) {
                std::fprintf(stderr, "[at1-fastboot] startup binding refused: %s\n", text_error.c_str());
                return 2;
            }
            std::fprintf(stderr, "[at1-fastboot] source-bound title opening %s; normal speed and story movies unchanged\n",
                         skip_title_opening ? "automatic skip armed" : "confirm-to-Start alias enabled (no automatic skip)");
        }
        if (ps2::g_options.widescreen) {
            // Authenticate the original source producers before enabling the
            // native view. Binding and camera observations never patch EE data.
            if (!ps2::at1_widescreen::session().bind_cold_boot(*retail_elf, text_error)) {
                std::fprintf(stderr, "[at1-wide] startup refused: %s\n", text_error.c_str());
                return 2;
            }
            std::fprintf(stderr, "[at1-wide] native Hor+ view enabled; original camera matrices and source data remain unchanged\n");
        } else if (window && opening_cold) {
            // The authored field HUD is a window layer even in classic 4:3.
            // Binding does not activate Hor+, its frame owner, or GS edits.
            if (!ps2::at1_widescreen::session().bind_encounter_cold_boot(*retail_elf, text_error))
                std::fprintf(stderr, "[at1-encounter-source] classic startup fallback: %s\n", text_error.c_str());
        }
        // Bind text, UI and names to the already loaded ELF and the installed
        // RPK, never to a separately extracted directory or a second ELF read.
        const auto [text_ok, reason] = text_prepare.valid() ? text_prepare.get() : bind_text();
        if (!text_ok) {
            std::fprintf(stderr, "[at1-text] startup refused: %s\n", reason.c_str());
            return 2;
        }
        if (!load_path.empty() && (ps2::at1_text::state_requires_cold_boot() || ps2::at1_widescreen::session().enabled())) {
            std::fprintf(stderr, "[at1-text] startup state loading requires a new cold process; memory cards unchanged\n");
            return 2;
        }
        retail_elf.reset();
        if (!ps2::arm_installed_restart(std::move(boot_bytes), ps2::host::game_program)) {
            std::fputs("[ee] cannot bind the authenticated installed restart program\n", stderr);
            return 2;
        }
        boot_mark("ee-boot");
        ps2::boot(*boot_entry, args);
        if (load_path == "newest") {  // the newest quick save (F5) of this game
            load_path = ps2::quick_newest_state();
            if (load_path.empty()) std::fprintf(stderr, "[state] there is no quick save yet: starting from the beginning\n");
        }
        if (!load_path.empty() && !ps2::load_state(load_path)) return 1;
        ps2::g_options.load_state_path = load_path;
        // A window run records the pad (docs/replay.md) unless PS2_RECORD=0 or --no-record; a replay never records.
        const bool replaying = !ps2::g_options.replay_path.empty();
        ps2::g_options.auto_record = window && !no_record && !replaying && ps2::os::env("PS2_RECORD") != "0";
        if (replaying) {
            ps2::at1_fastboot::session().cancel();
            if (!ps2::replay_begin()) return 5;
        } else {
            ps2::record_begin_run();
        }
        // Headless capture shares the native label renderer with windowed play.
        ps2::at1_ui_text::prepare_label_font();
#ifdef _WIN32
        if (window) {
            ps2::at1_texture_labels::prepare_selected_catalog();
        }
#endif
        const auto run_session = [&]() -> int {
            try {
                const int status = ps2::run(ps2::SessionEnd::release_ram);
                if(strict_native_adx&&status==0&&(!ps2::at1_native_music::original_cue_witness.native_adx_blocks ||
                                                  ps2::at1_native_music::original_cue_witness.rejected))
                    throw std::runtime_error("the chosen archive cue did not qualify as native ADX playback");
                if (ps2::at1_text::requested()) ps2::at1_text::report();
                if (skip_title_opening) {
                    std::fprintf(stderr, "[at1-fastboot] skip_requests=%u cleanups_seen=%u\n",
                        ps2::at1_fastboot::session().skip_requests(), ps2::at1_fastboot::session().cleanups_seen());
                }
                ps2::at1_fastboot::session().cancel();
                if (ps2::at1_widescreen::session().enabled())
                    std::fprintf(stderr, "[at1-wide] scene_3d_observations=%llu scene_2d_observations=%llu\n",
                        static_cast<unsigned long long>(ps2::at1_widescreen::session().observation_3d_hits()),
                        static_cast<unsigned long long>(ps2::at1_widescreen::session().observation_2d_hits()));
                return status;
            } catch (const std::exception &error) {
                std::fprintf(stderr, "[ee] session aborted: %s\n", error.what());
                if (ps2::at1_text::requested()) ps2::at1_text::report();
                return 2;
            }
        };
#ifdef PS2_PROFILE
        const char *profile = std::getenv("PS2_PROFILE");
        const char *profile_from = std::getenv("PS2_PROFILE_FROM");
#ifdef _WIN32
        const bool ee_cpu_trace = start_at1_ee_cpu_trace();
        if (ee_cpu_trace) profile = nullptr;  // Never suspend the EE from two independent profilers.
#endif
        if (profile) start_profile(profile_from ? std::strtoull(profile_from, nullptr, 10) : 0);
        const int result = run_session();
#ifdef _WIN32
        if (ee_cpu_trace) write_at1_ee_cpu_trace();
#endif
        if (profile) write_profile(profile);
#else
        const int result = run_session();
#endif
        if (!window && !ps2::flush_memory_card()) return 2;
        if (ps2::quick_file_shutdown_failed()) return 2;
        if (strict_native_adx&&result!=0) return result;
        if (ps2::replay_active()) return ps2::replay_status();  // 0 same to the end, 3 another way, 4 the game ended early, 5 wrong start
        return result;
    };
    if (window) {
#ifdef _WIN32
        if (!overlap_mount && load_path.empty() && ps2::g_options.replay_path.empty() && ps2::at1_text::requested()) {
            // The checked load must complete before text can arm warm-reload refusal.
            if (const int error = load_boot()) return error;
            try {
                text_prepare = std::async(std::launch::async, bind_text);
            } catch (const std::system_error &) {} // the game-thread bind remains required
        }
#endif
        log_machine();
        return run_window(emulate, finish_window_startup);
    }
    // Headless consumers use the same FIFO, camera history and draw owners
    // as a window. The host thread drains while the EE produces work.
    log_machine();
    return run_threads_headless(emulate);
}

#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
namespace port {
int embedded_start(int (*run_game)(int, char **), bool (*check_music_pack)(const std::filesystem::path &));
}
int main() {
    return port::embedded_start(+[](int argc, char **argv) {
        struct FlushLog { ~FlushLog() { g_log.stop(); } } flush_log;
        return run_game(argc, argv);
    }, +[](const std::filesystem::path &manifest) {
        // Share the normal read-only catalog and candidate checks. Full PCM
        // verification remains opt-in; playback authenticates each live cue.
        std::ostringstream report;
        return ps2::iop::native_music::inspect_game_lossless_pack(manifest, report) == 0;
    });
}
#else
int main(int argc, char **argv) {
#ifdef _WIN32
    // argv is in the ANSI code page and loses every character outside it: take the UTF-16 command line and use it as UTF-8
    std::vector<std::string> utf8_args;
    std::vector<char *> utf8_argv;
    int wide_argc = 0;
    if (wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &wide_argc)) {
        for (int i = 0; i < wide_argc; ++i) utf8_args.push_back(ps2::os::utf8(wide[i]));
        LocalFree(wide);
        for (std::string &a : utf8_args) utf8_argv.push_back(a.data());
        utf8_argv.push_back(nullptr);
        argc = wide_argc;
        argv = utf8_argv.data();
    }
#endif
    return run_game(argc, argv);
}
#endif
