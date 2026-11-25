#include "crash.hpp"
#include "ps2/crash.hpp"
#include "ps2/disc.hpp"
#include "game_data_boot.hpp"
#include "ps2/os.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "ps2/ee_live.hpp"
#include "ps2/vu_live.hpp"
#include "at1_text_overlay.hpp"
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
#include "at1_desktop_pointer.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_scene_capture.hpp"

// Private diagnostic close; no AOT/public header dependency.
namespace ps2::at1_desktop_pointer {void finish_diagnostics();}
#ifdef PS2_GPU
namespace ps2::gs::at1_fmv {void prepare_subtitle_source() noexcept;}
#endif

#include "big_stack_thread.hpp"
#ifdef PS2_WINDOW
#include "window.hpp"
#endif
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
#include <fstream>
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
#ifdef PS2_WINDOW
#include <deque>
#include <mutex>
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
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
#ifdef PS2_WINDOW
#include <fcntl.h>
#endif
#endif

void register_generated_code();
void register_generated_vu();

namespace {

// The game folder port.sh made (games/<name>): --game-dir when given, else the first of the program's folder, its parent and the
// disc image's folder that holds vu1/ or entries.txt. Empty when none does. The log starts before the arguments are read in full
// and needs the answer too, so this is one function used in both places.
std::filesystem::path find_game_dir(const std::string &program_location, const std::string &disc_path, const std::string &explicit_dir) {
    std::error_code error;
    if (!explicit_dir.empty()) return std::filesystem::absolute(ps2::os::path(explicit_dir), error);
    const std::filesystem::path program_file = std::filesystem::absolute(ps2::os::path(program_location), error);
    std::vector<std::filesystem::path> places{program_file.parent_path(), program_file.parent_path().parent_path()};
    if (!disc_path.empty()) {
        const std::filesystem::path disc = std::filesystem::absolute(ps2::os::path(disc_path), error);
        if (!error) places.push_back(disc.parent_path());
    }
    for (const auto &place : places)
        if (std::filesystem::is_directory(place / "vu1", error) || std::filesystem::is_regular_file(place / "entries.txt", error)) return place;
    return {};
}

// --language: a two-letter code or the console's own number (1 to 7); 0 for anything else
unsigned language_number(const std::string &text) {
    static const char *const kCodes[] = {"ja", "en", "fr", "es", "de", "it", "nl", "pt"};
    for (unsigned n = 1; n < 8; ++n)
        if (text == kCodes[n]) return n;
    const unsigned n = static_cast<unsigned>(std::strtoul(text.c_str(), nullptr, 10));
    return n >= 1 && n <= 7 ? n : 0;
}

// The disc's serial from the name of its boot program (SCES_536.88 -> SCES-53688), or "" when the name is not one.
std::string disc_serial(const std::string &path) {
    std::string name = path.substr(path.find_last_of("/\\:") + 1);
    name = name.substr(0, name.find(';'));
    if (name.size() != 11 || name[4] != '_' || name[8] != '.') return {};
    for (int i : {0, 1, 2, 3})
        if (name[i] < 'A' || name[i] > 'Z') return {};
    for (int i : {5, 6, 7, 9, 10})
        if (name[i] < '0' || name[i] > '9') return {};
    return name.substr(0, 4) + "-" + name.substr(5, 3) + name.substr(9, 2);
}

int usage() {
    std::fprintf(stderr,
                 "audio outputs: ArTonelico.exe --list-audio-devices\n"
                 "pack check: ArTonelico.exe --check-music-pack[-deep] manifest.txt\n"
                 "usage: ps2run boot.elf [--arg text]... [--frames n] [--ntsc] [--misses file]\n"
                 "              [--disc disc.at1layout] [--memcard card.ps2] [--pal | --ntsc] [--trace-syscalls] [--trace-io] [--trace-threads]\n"
                 "              [--trace-iop] [--trace-iop-hle] [--frames-dir dir] [--frame-every n] [--frame-at n]...\n"
                 "              [--press frame:button[+button][:frames]]... [--window] [--fullscreen]\n"
                 "              [--save-state frame:file] [--load-state file|newest] [--quick-dir dir] [--widescreen] [--skip-title-opening] [--patches file]\n"
                 "              [--record file] [--no-record] [--replay file [--replay-continue]] [--rtc seconds] [--game-dir dir]\n");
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
    // the C stream (printf, std::cerr) and the Windows handle (code that writes to it directly, like wgpu-native) both move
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

#ifdef PS2_WINDOW
// While a window is open the runner's log (stderr) is kept in two more places: in memory (the last lines go into an F9 report) and
// in a file, logs\ps2run_<date>_<time>.log next to the memory card (the newest 10 are kept). A program started by a double-click or a
// shortcut has no console, so without the file nobody could read what it said before it crashed. The log still reaches the
// original stderr (the console, a pipe, a file the parent passed, or nothing) as before and in the same order: stderr is pointed at
// a pipe, and a thread passes what comes out of it on.
class LogTee {
public:
    ~LogTee() { stop(); }

    // The log goes into `folder`; if no file can be made there (a folder that cannot be created or written), into a folder of the
    // system's temporary files instead, and the first lines say so. The pipe and the thread start either way.
    bool start(const std::filesystem::path &folder) {
        if (active_) return true;
        std::error_code error;
        std::filesystem::path place = folder;
        for (int attempt = 0; attempt < 2 && !file_; ++attempt) {
            if (attempt) {
                place = std::filesystem::temp_directory_path(error) / "ps2run-logs";
                if (error) break;
            }
            std::filesystem::create_directories(place, error);
            std::vector<std::filesystem::path> old;
            for (std::filesystem::directory_iterator it(place, error), end; !error && it != end; it.increment(error)) {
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
            std::filesystem::path file = place / (std::string("ps2run_") + stamp + ".log");
            for (int n = 2; std::filesystem::exists(file, error) && n < 100; ++n) file = place / (std::string("ps2run_") + stamp + "_" + std::to_string(n) + ".log");
            path_ = ps2::os::utf8(file);
            // "ab": every write goes to the end of the file, so a line written beside the copy thread (write_direct) is never written over
            file_ = ps2::os::open(path_, "ab");
        }
        int fds[2];
#ifdef _WIN32
        // The descriptor the stderr stream really writes to. It is 2 when the parent passed a stderr, but not when the program
        // started with no standard handles: connect_output() then reopened the stream onto NUL, and the C runtime gave it a new
        // descriptor (4, 5, ...) while 2 stayed unusable. Pointing only 2 at the pipe left fprintf(stderr) writing to NUL, so
        // the log file stayed empty for every shortcut, app and double-click start.
        err_fd_ = _fileno(stderr);
        if (err_fd_ < 0) {
            std::freopen("NUL", "wb", stderr);
            err_fd_ = _fileno(stderr);
        }
        if (err_fd_ < 0) err_fd_ = 2;
        if (_pipe(fds, 1 << 20, _O_BINARY) != 0) return false;
        saved_ = _dup(err_fd_);
        if (saved_ < 0) saved_ = _open("NUL", _O_WRONLY | _O_BINARY);
        if (_dup2(fds[1], err_fd_) != 0) return false;
        _setmode(err_fd_, _O_BINARY);
        SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(err_fd_)));  // code that writes to the handle (wgpu-native) too
#else
        if (pipe(fds) != 0) return false;
        saved_ = dup(2);
        if (saved_ < 0) saved_ = open("/dev/null", O_WRONLY);
        if (dup2(fds[1], 2) < 0) return false;
#endif
        read_fd_ = fds[0];
        write_fd_ = fds[1];
        active_ = true;
        thread_ = std::thread([this] { pump(); });
        if (!file_) std::fprintf(stderr, "[log] no log file could be made in %s or in the temporary folder: this log is not written to disk\n", ps2::os::utf8(folder).c_str());
        else if (place != folder) std::fprintf(stderr, "[log] %s cannot be written to; this log is written to %s instead\n", ps2::os::utf8(folder).c_str(), path_.c_str());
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
        put(write_fd_, kMarker, sizeof kMarker - 1);
        for (int waited = 0; seen_.load() < want && waited < wait_ms; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return seen_.load() >= want;
    }

    // stderr goes straight to where it went before; the file is closed. Safe to call twice.
    void stop() {
        if (!active_) return;
        flush(500);
        active_ = false;
#ifdef _WIN32
        _dup2(saved_, err_fd_);
        _setmode(err_fd_, _O_BINARY);
        SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(err_fd_)));
        _close(write_fd_);
#else
        dup2(saved_, 2);
        close(write_fd_);
#endif
        if (thread_.joinable()) thread_.join();
#ifdef _WIN32
        _close(read_fd_);
        _close(saved_);
#else
        close(read_fd_);
        close(saved_);
#endif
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
    // a line of its own that the reader takes out of the stream: it tells flush() that everything before it was handled
    static constexpr char kMarker[] = "\x1e<ps2run-log-flush>\x1e\n";
    static constexpr std::size_t kRingLines = 600, kHeadLines = 100;
    static constexpr std::size_t kFileLimit = 64u << 20;

    static void put(int fd, const char *data, std::size_t size) {
        while (size) {
#ifdef _WIN32
            const int n = _write(fd, data, static_cast<unsigned>(std::min<std::size_t>(size, 1u << 20)));
#else
            const ssize_t n = write(fd, data, size);
#endif
            if (n <= 0) return;
            data += n;
            size -= static_cast<std::size_t>(n);
        }
    }

    void pump() {
        ps2::crash::enter_thread(ps2::crash::Thread::Log);
        char buffer[8192];
        ps2::crash::test_here("tee");
        for (;;) {
#ifdef _WIN32
            const int n = _read(read_fd_, buffer, sizeof buffer);
#else
            const ssize_t n = read(read_fd_, buffer, sizeof buffer);
#endif
            if (n <= 0) return;
            std::string_view chunk(buffer, static_cast<std::size_t>(n));
            for (;;) {
                const std::size_t at = chunk.find(kMarker);
                const std::string_view part = at == std::string_view::npos ? chunk : chunk.substr(0, at);
                if (!part.empty()) record(part);
                if (at == std::string_view::npos) break;
                chunk.remove_prefix(at + sizeof kMarker - 1);
                ++seen_;
            }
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
#endif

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
#ifdef PS2_WINDOW
    length = std::min(size, sizeof all - 640);
    std::memcpy(all, report, length);
    if (card_length > 0) {
        std::memcpy(all + length, card, static_cast<std::size_t>(card_length));
        length += static_cast<std::size_t>(card_length);
    }
    g_log.flush_or_write(1500, all, length);
#else
    (void)all, (void)length, (void)card;
#endif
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

// The window run's threads without a window (PS2_THREADS=1): this thread draws, one runs the vector units, one is the emulation.
// The emulation waits for the drawing as in a window (post_present lets it run two pictures ahead), nothing is shown.
// --frames-dir works too: the pictures are read back here, on the drawing side, at the same frames as in a run with one thread, under the
// same names (a picture that cannot be shown, such as one while the display is off, is skipped).
static int run_threads_headless(const std::function<int()> &emulate) {
    ps2::init_graphics();
    ps2::g_options.on_vblank = [] { ps2::post_present(); };
    const std::string pictures = ps2::g_options.frames_dir;
    ps2::g_options.frames_dir.clear();  // the emulation thread must not read the picture back itself
    ps2::g_options.sync_pictures = true;
    ps2::start_render_thread();
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        std::thread(ps2::run_vu_thread).detach();
    }
    std::atomic<bool> done{false};
    int result = 0;
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> none, save = [&](const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height) {
        if (!ps2::frame_capture_requested(ps2::picture_frame())) return;
        char name[48];
        std::snprintf(name, sizeof name, "/frame_%05u.ppm", ps2::picture_frame());
        if (std::FILE *f = ps2::os::open(pictures + name, "wb")) {
            std::fprintf(f, "P6\n%u %u\n255\n", width, height);
            for (std::uint32_t i = 0; i < width * height; ++i) {
                const std::uint8_t px[3] = {static_cast<std::uint8_t>(rgba[i]), static_cast<std::uint8_t>(rgba[i] >> 8), static_cast<std::uint8_t>(rgba[i] >> 16)};
                std::fwrite(px, 1, 3, f);
            }
            std::fclose(f);
        }
    };
    while (!done.load())
        if (ps2::render_pending(false, pictures.empty() ? none : save, nullptr, 8.0) == ps2::Rendered::idle) ps2::wait_render_work(4);
    emulation.join();
    std::fflush(nullptr);
    std::_Exit(result);
}

static int run_game(int argc, char **argv) {
    using BootClock = std::chrono::steady_clock;
    const bool boot_profile = ps2::os::env("AT1_BOOT_PROFILE") == "1";
    const auto boot_mark = [boot_profile](const char *stage) {
        if (boot_profile) std::fprintf(stderr, "[boot-profile] stage=%s ns=%lld\n", stage,
            static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                BootClock::now().time_since_epoch()).count()));
    };
    boot_mark("host-enter");
    // first: what can go wrong from here on is reported (crash::install), and this thread keeps stack for the report
#ifdef _WIN32
    ps2::host::reserve_crash_stack();
#endif
    crash::install(after_crash);
#ifndef _WIN32
    start_card_helper();
#endif
    ps2::crash::enter_thread(ps2::crash::Thread::Main);
    // PS2_CRASH_TEST=<thread>:<kind>[:<frame>]: a failure on purpose to look at the crash lines, off unless set (ps2/crash.hpp)
    ps2::crash::test_parse(ps2::os::env("PS2_CRASH_TEST").c_str());
#ifdef _WIN32
    // The runtime uses short SDL/condition-variable waits; request 1 ms timer granularity for Windows pacing.
    timeBeginPeriod(1);
    connect_output();
#endif
    if (argc >= 2 && std::string_view(argv[1]) == "--list-audio-devices") {
        if(argc!=2){std::fputs("usage: ArTonelico.exe --list-audio-devices\n",stderr);return 2;}
#ifdef PS2_WINDOW
        return list_audio_outputs(std::cout);
#else
        std::fputs("audio output inventory requires the window/audio build\n",stderr);return 2;
#endif
    }
    // Pack diagnostics need no disc, translated game, SDL or audio device.
    if (argc >= 2 && (std::string_view(argv[1]) == "--check-music-pack" || std::string_view(argv[1]) == "--check-music-pack-deep")) {
        if (argc != 3) { std::fputs("usage: ArTonelico.exe --check-music-pack[-deep] manifest.txt\n", stderr); return 2; }
        return ps2::iop::native_music::inspect_game_lossless_pack(ps2::os::path(argv[2]), std::cout, std::string_view(argv[1]) == "--check-music-pack-deep");
    }
    if (argc < 2 || argv[1][0] == '-') return usage();
    const std::string program = argv[1];
#ifdef PS2_WINDOW
    // The log copy starts before anything else that can fail (the arguments, the window, the translation set-up, the disc), so
    // whatever ends the run later leaves a log file behind: the app points a player at it ("Logs are not being created", public
    // issue 42). Only the arguments that say where it goes are read here; main reads them all again below.
    {
        // PS2_LOG_COPY=1 (a test aid): a headless run keeps the log copy too, so the log file can be tested without a window
        bool window_run = ps2::os::env("PS2_LOG_COPY") == "1";
        std::string early_disc, early_game_dir;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--window" || a == "--fullscreen") window_run = true;
            else if (a == "--memcard" && i + 1 < argc) ps2::g_options.memcard_path = argv[++i];
            else if (a == "--quick-dir" && i + 1 < argc) ps2::g_options.quick_dir = argv[++i];
            else if (a == "--disc" && i + 1 < argc) early_disc = argv[++i];
            else if (a == "--game-dir" && i + 1 < argc) early_game_dir = argv[++i];
        }
        ps2::g_options.program_path = program;
        // The log goes where quick saves go, so the game folder must already be known.
        ps2::g_options.game_dir = ps2::os::utf8(find_game_dir(program, early_disc, early_game_dir).lexically_normal());
        // PS2_NO_LOG_COPY=1 leaves the log alone (no memory copy, no file): the way back if the pipe is ever in the way
        if (window_run && ps2::os::env("PS2_NO_LOG_COPY").empty() && g_log.start(ps2::os::path(ps2::quick_folder("logs")))) {
            ps2::g_options.recent_log = [](std::size_t lines) { return g_log.tail(lines); };
            ps2::g_options.first_log = [](std::size_t lines) { return g_log.head(lines); };
            ps2::g_options.on_exit = [] { g_log.stop(); };
            std::atexit([] { g_log.stop(); });  // the window run that returns from main
        }
    }
#endif
    ps2::crash::test_here("main");
#ifdef _WIN32
    SetConsoleCtrlHandler(on_console_event, TRUE);
#endif
#ifdef _WIN32
    std::atexit([] { timeEndPeriod(1); ps2::flush_memory_card(); });
#else
    std::atexit([] { ps2::flush_memory_card(); });
#endif
    std::vector<std::string> args{argv[1]};
    [[maybe_unused]] bool window = false, fullscreen = false;
    std::string load_path, given_game_dir;
    bool no_record = false, skip_title_opening = false;
    for (int i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        ps2::g_options.command_line += (i ? " " : "") + (a.find_first_of(" \t") == std::string::npos ? a : "\"" + a + "\"");
    }
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--arg" && i + 1 < argc) args.push_back(argv[++i]);
        else if (a == "--frames" && i + 1 < argc) ps2::g_options.max_frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--ntsc" || a == "--pal") {
            ps2::g_options.pal = a == "--pal";
            ps2::g_options.rate_forced = true;
        }
        else if (a == "--misses" && i + 1 < argc) ps2::g_options.misses_path = argv[++i];
        else if (a == "--trace-syscalls") ps2::g_options.trace_syscalls = true;
        else if (a == "--widescreen") ps2::g_options.widescreen = true;
        else if (a == "--skip-title-opening") skip_title_opening = true;
        else if (a == "--language" && i + 1 < argc) {
            // the language the console is set to, which multi-language discs (Urban Reign PAL: en fr de es it) show their text in
            ps2::g_options.language = language_number(argv[++i]);
            if (!ps2::g_options.language) return usage();
        }
        else if (a == "--patches" && i + 1 < argc) {
            if (!ps2::load_patches(argv[++i])) return usage();
        }
        else if (a == "--trace-io") ps2::g_options.trace_io = true;
        else if (a == "--trace-threads") ps2::g_options.trace_threads = true;
        else if (a == "--disc" && i + 1 < argc) {
            ps2::g_options.disc_path = argv[++i];
            if (ps2::g_options.disc_path.empty()) return usage();
        }
        else if (a == "--game-dir" && i + 1 < argc) given_game_dir = argv[++i];
        else if (a == "--memcard" && i + 1 < argc) ps2::g_options.memcard_path = argv[++i];
        else if (a == "--trace-iop") ps2::g_options.trace_iop_modules = true;
        else if (a == "--trace-iop-hle") ps2::g_options.trace_iop_hle = true;
        else if (a == "--frames-dir" && i + 1 < argc) ps2::g_options.frames_dir = argv[++i];
        else if (a == "--frame-at" && i + 1 < argc) ps2::g_options.frame_capture_frames.push_back(std::strtoull(argv[++i], nullptr, 10));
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
#ifdef PS2_WINDOW
        else if (a == "--window") window = true;
        else if (a == "--fullscreen") window = fullscreen = true;
#endif
        else if (a == "--frame-every" && i + 1 < argc) ps2::g_options.frame_every = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--save-state" && i + 1 < argc) {
            const std::string spec = argv[++i];
            const auto colon = spec.find(':');
            if (colon == std::string::npos) return usage();
            ps2::g_options.save_state_frame = std::strtoull(spec.substr(0, colon).c_str(), nullptr, 10);
            ps2::g_options.save_state_path = spec.substr(colon + 1);
        }
        else if (a == "--load-state" && i + 1 < argc) load_path = argv[++i];
        else if (a == "--record" && i + 1 < argc) ps2::g_options.record_path = argv[++i];
        else if (a == "--no-record") no_record = true;
        else if (a == "--replay" && i + 1 < argc) ps2::g_options.replay_path = argv[++i];
        else if (a == "--replay-continue") ps2::g_options.replay_continue = true;
        else if (a == "--rtc" && i + 1 < argc) ps2::g_options.rtc_epoch = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--quick-dir" && i + 1 < argc) ps2::g_options.quick_dir = argv[++i];
        else return usage();
    }
    std::sort(ps2::g_options.frame_capture_frames.begin(), ps2::g_options.frame_capture_frames.end());
    ps2::g_options.frame_capture_frames.erase(
        std::unique(ps2::g_options.frame_capture_frames.begin(), ps2::g_options.frame_capture_frames.end()),
        ps2::g_options.frame_capture_frames.end());

    boot_mark("mount-begin");
    std::string why;
    if (!ps2::host::prepare_direct_disc(program, ps2::g_options.disc_path, args[0], why)) {
        std::fprintf(stderr, "[game-data] %s\n", why.c_str());
        return 1;
    }
    ps2::g_options.program_path = program;

    boot_mark("mount-ready");
#ifdef PS2_GPU
    // Verify optional subtitle sources against the held mount before the first EE dispatch.
    ps2::gs::at1_fmv::prepare_subtitle_source();
#endif
    // The image can be on another drive, and a portable runner need not be in the build tree. --game-dir names the folder
    // port.sh made independently of both paths. Otherwise keep looking around the ELF, then beside the image, as before.
    std::error_code error;
    const std::filesystem::path program_file = std::filesystem::absolute(ps2::os::path(program), error);
    std::filesystem::path game_dir;
    if (!given_game_dir.empty()) {
        game_dir = std::filesystem::absolute(ps2::os::path(given_game_dir), error);
        if (error || !std::filesystem::is_directory(game_dir, error)) {
            std::fprintf(stderr, "[game] not a directory: %s\n", given_game_dir.c_str());
            return 1;
        }
    } else {
        game_dir = find_game_dir(program, ps2::g_options.disc_path, {});
    }
    game_dir = game_dir.lexically_normal();
    ps2::g_options.game_dir = ps2::os::utf8(game_dir);
    const std::filesystem::path data_dir = game_dir.empty() ? program_file.parent_path() : game_dir;

    struct BootRead {
        std::vector<std::uint8_t> bytes;
        const char *error = nullptr;
    };
    const auto read_boot = [path = ps2::os::path(program), boot_mark]() -> BootRead {
        boot_mark("elf-read-begin");
        std::ifstream file;
#ifdef _WIN32
        // Limit small UNC refills for the ~10 MB installed ELF on Windows.
        file.rdbuf()->pubsetbuf(nullptr, 256 * 1024);
#endif
        file.open(path, std::ios::binary | std::ios::ate);
        const auto size = file ? file.tellg() : std::streampos(-1);
        if (size <= 0 || std::uint64_t(size) > (64u << 20))
            return {{}, "cannot read bounded actual ELF"};
        BootRead result;
        result.bytes.resize(std::size_t(size));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char *>(result.bytes.data()), size))
            return {{}, "actual ELF read failed"};
        boot_mark("elf-read-ready");
        return result;
    };
    std::future<BootRead> boot_read;
    std::optional<BootRead> early_elf;
    std::optional<std::uint32_t> early_entry;
    // Joining on early exit happens before early_elf (the worker's input) dies.
    std::future<std::pair<bool, std::string>> text_prepare;
#if defined(_WIN32) && defined(PS2_WINDOW)
    if (window) {
        try { boot_read = std::async(std::launch::async, read_boot); }
        catch (const std::system_error &) {} // use the normal synchronous read
    }
#endif

#ifdef PS2_WINDOW
    // Playing records the vector programs that are not compiled into this build into the vu1 and vu0 folders of the game that
    // port.sh made, games/<name>/{vu1,vu0}, so `port.sh <name> <image> --no-explore` can compile them afterwards (docs/gow2.md,
    // docs/vu0-native.md). Without that, a game is slow wherever the exploring runs did not go: unknown programs run in the
    // interpreter. A PS2_VU_RECORD or PS2_VU0_RECORD the user set wins, each on its own. This runs before anything reads the
    // variables (the vector unit code reads them on its first program, long after main).
    if (window) {
        for (int unit : {1, 0}) {
            const char *setting = unit ? "PS2_VU_RECORD" : "PS2_VU0_RECORD";
            if (!ps2::os::env(setting).empty()) continue;
            const std::filesystem::path directory = (data_dir / (unit ? "vu1" : "vu0")).lexically_normal();
            if (std::filesystem::is_directory(directory, error) && ps2::os::set_env(setting, ps2::os::utf8(directory)))
                std::fprintf(stderr, "[vu%d] recording vector programs that are not compiled yet into %s\n", unit, ps2::os::env(setting).c_str());
        }
    }
    // The window says which game runs: PS2_WINDOW_TITLE when a launcher sets it, else the disc's serial.
    if (window && ps2::os::env("PS2_WINDOW_TITLE").empty())
        if (const std::string serial = disc_serial(program); !serial.empty()) ps2::os::set_env("PS2_WINDOW_TITLE", serial);
    if (window && !open_window(fullscreen)) return 1;
    if (window) boot_mark("window-ready");
    if (window) ps2::crash::enter_thread(ps2::crash::Thread::Gpu);  // this thread shows the pictures from now on
#endif
    // Vector programs the build does not know are compiled in the background while the game runs (docs/vu-live.md). On in a window,
    // off in headless runs unless PS2_VU_LIVE asks: PS2_VU_LIVE=1 (or a folder for the compiled libraries), PS2_VU_LIVE=0 switches it off.
    // The libraries go next to the game: the game folder that port.sh made (the one with the vu1 folder), else the program's own folder.
    {
        const std::string setting = ps2::os::env("PS2_VU_LIVE");
        if (setting != "0" && setting != "off" && (window || !setting.empty())) {
            std::string cache = setting == "1" || setting == "on" ? std::string() : setting;
            if (cache.empty()) cache = ps2::os::utf8(data_dir / "vu1-live");
            ps2::vu::live::start(cache);
        }
    }
    register_generated_code();
    register_generated_vu();
    // Main processor code the build does not know (code a game copies into a window while it runs) is translated and compiled on the
    // spot, the game waiting (docs/ee-live.md). On in a window, off in headless runs unless PS2_EE_LIVE asks (a headless run is how
    // port.sh explores, and it wants the stop): PS2_EE_LIVE=1 (or a folder for the compiled libraries), PS2_EE_LIVE=0 switches it off.
    // The libraries go next to the game like the vector programs'; entries.txt and overlays\ of the game folder get what was found.
    {
        const std::string setting = ps2::os::env("PS2_EE_LIVE");
        if (setting != "0" && setting != "off" && (window || !setting.empty())) {
            const std::string cache = setting.empty() || setting == "1" || setting == "on" ? ps2::os::utf8(data_dir / "ee-live") : setting;
            ps2::ee::live::start(program, cache, ps2::os::utf8(game_dir));
        }
    }
    const auto emulate = [&]() -> int {
        boot_mark("graphics-ready");
        ps2::crash::enter_thread(ps2::crash::Thread::Game);  // the emulation thread (named again in ps2::run, the same name)
        ps2::crash::test_here("emu");
        std::uint32_t entry = 0;
        // Load and bind the SAME byte buffer, not a second path read after
        // the image was loaded. Keep this bounded and Unicode-native.
        if (!early_elf) early_elf = boot_read.valid() ? boot_read.get() : read_boot();
        auto &elf_input = *early_elf;
        if (elf_input.error) {
            std::fprintf(stderr, "[at1-wide] %s\n", elf_input.error);
            return 2;
        }
        auto &direct_elf = elf_input.bytes;
        const std::span<const std::uint8_t> loaded_bytes = direct_elf;
        if (early_entry) entry = *early_entry;
        const bool loaded = early_entry || ps2::load_elf(loaded_bytes, entry);
        if (!loaded) {
            std::fprintf(stderr, "cannot load %s\n", program.c_str());
            return 1;
        }
        // Segments are in EE RAM and live analysis owns its ELF bytes; release the host boot buffer.
        std::string text_error;
        // supports_elf computes SHA-256 over THIS loaded byte buffer. Its true
        // result proves that the computed digest equals the pinned retail value;
        // a launcher/path/serial assertion alone is not used as the pointer bind.
        if (!ps2::at1_text::supports_elf(loaded_bytes) ||
            !ps2::at1_desktop_pointer::session().bind_cold_boot(ps2::at1_pointer::retail_sha256)) {
            std::fprintf(stderr, "[at1-pointer] actual boot ELF binding failed\n");
            return 2;
        }
        // The successful supports_elf check above computed the hash from the
        // SAME bytes just loaded into EE, not from a filename/launcher assertion.
        const auto verified_loaded_elf_sha256 = ps2::at1_pointer::retail_sha256;
        boot_mark("ee-elf-bound");
        // game_dir is USER DATA, not the imported assets directory. Native data
        // owns boot.elf/fonts siblings even when userdata is redirected.
        const auto resource_path = ps2::os::path(ps2::g_options.disc_path).parent_path() / "fonts.at1res";
        if (!ps2::at1_native_resources::session().configure(resource_path, verified_loaded_elf_sha256, text_error))
            std::fprintf(stderr, "[at1-resource] original fallback: %s\n", text_error.c_str());
        // Explicit replacement pack, not a second audio player. Original decoder,
        // queue/gain/pause/clock remain authoritative; unsupported tracks fall back.
        struct LosslessExit {
            ~LosslessExit() {
                const auto stats=ps2::at1_native_music::replacement_stats();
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
                    std::fprintf(stderr,"[at1-music-cue] native ADX blocks=%llu pairs=%llu; original control/transport retained\n",
                        static_cast<unsigned long long>(s.native_adx_blocks),
                        static_cast<unsigned long long>(s.native_adx_pairs));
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
        // Capture original loop state only. No PCM, network, or per-event disk I/O.
        struct MusicLoopExit {
            std::filesystem::path path;
            ~MusicLoopExit() {
                ps2::at1_native_music::disable_loop_capture();
                if(path.empty())return;
                try {
                    std::ostringstream json;
                    ps2::at1_native_music::write_loop_capture_json(json);
                    if(!json)throw std::runtime_error("cannot serialize loop capture");
                    ps2::host::write_music_capture_new(path,json.str());
                    std::fprintf(stderr,"[at1-music] loop metadata capture written: %s\n",path.string().c_str());
                } catch(const std::exception &e) {
                    std::fprintf(stderr,"[at1-music] loop capture export failed: %s\n",e.what());
                }
            }
        } music_loop;
        if(ps2::os::env("AT1_NATIVE_MUSIC_LOOP_CAPTURE")=="1") {
            const auto dir=data_dir/"diagnostics";
            const auto path=dir/"native-music-loop.json";
            if(std::filesystem::is_symlink(dir)||std::filesystem::exists(path)||std::filesystem::is_symlink(path)) {
                std::fprintf(stderr,"[at1-music] loop capture path exists/unsafe; move previous capture first\n");
                return 2;
            }
            std::filesystem::create_directories(dir);
            if(!ps2::at1_native_music::configure_loop_capture(verified_loaded_elf_sha256,true))return 2;
            music_loop.path=path;
            std::fprintf(stderr,"[at1-music] bounded loop metadata capture enabled; quit normally to export\n");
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
#ifdef PS2_WINDOW
                clock = music_trace_pipe_clock();
#endif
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
                if (!ps2::at1_scene_capture::dispatch_battle_hse(c, seam))
                    ps2::at1_desktop_pointer::session().battle_observe(c, seam, {ps2::g_ram, ps2::kRamSize});
            },
            [](ps2::Cpu &c, std::uint32_t original) {
                return ps2::at1_desktop_pointer::session().selector_pressed(c, {ps2::g_ram, ps2::kRamSize}, original);
            },
            ps2::kernel::set_battle_target_pointer_focus,
            [](ps2::Cpu &c, std::uint32_t original) {
                return ps2::at1_desktop_pointer::session().selector_cancel_pressed(c, {ps2::g_ram, ps2::kRamSize}, original);
            },
            [](ps2::Cpu &c,std::uint32_t original,bool down){
                return ps2::at1_desktop_pointer::session().battle_navigation_pressed(c,{ps2::g_ram,ps2::kRamSize},original,down);
            },
            [](ps2::Cpu &c,std::uint32_t original,std::uint32_t pc){
                return ps2::at1_desktop_pointer::session().battle_ring_read(c,{ps2::g_ram,ps2::kRamSize},original,pc);
            }
        });
        std::fprintf(stderr, "[at1-pointer] source-bound desktop coordinator enabled; Attack and single living enemy target click supported; other targets use keyboard/controller\n");
        const bool opening_cold = load_path.empty() && ps2::g_options.replay_path.empty();
        if (skip_title_opening && !opening_cold) {
            std::fprintf(stderr, "[at1-fastboot] startup refused: cold process without replay/state required\n");
            return 2;
        }
        if (opening_cold) {
            if (!ps2::at1_fastboot::session().bind_cold_boot(loaded_bytes, {ps2::g_ram, ps2::kRamSize},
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
            if (!ps2::at1_widescreen::session().bind_cold_boot(loaded_bytes, text_error)) {
                std::fprintf(stderr, "[at1-wide] startup refused: %s\n", text_error.c_str());
                return 2;
            }
            std::fprintf(stderr, "[at1-wide] native Hor+ view enabled; original camera matrices and source data remain unchanged\n");
        } else if (window && opening_cold && ps2::disc::is_native_data()) {
            // The authored field HUD is a window layer even in classic 4:3.
            // Binding does not activate Hor+, its frame owner, or GS edits.
            if (!ps2::at1_widescreen::session().bind_encounter_cold_boot(loaded_bytes, text_error))
                std::fprintf(stderr, "[at1-encounter-source] classic startup fallback: %s\n", text_error.c_str());
        }
        // Bundled direct-ELF boot still owns a real logical disc. Bind text/UI/
        // names to the SAME loaded ELF bytes and its open RPK, not an extracted
        // directory or a second ELF read.
        bool text_ok;
        if (text_prepare.valid()) {
            auto [ok, reason] = text_prepare.get();
            text_ok = ok;
            if (!ok) text_error = std::move(reason);
        } else {
            boot_mark("text-bind-begin");
            text_ok = ps2::at1_text::configure_from_environment(program, ps2::disc::is_native_data(), loaded_bytes, text_error);
            boot_mark("text-bind-end");
        }
        if (!text_ok) {
            std::fprintf(stderr, "[at1-text] startup refused: %s\n", text_error.c_str());
            return 2;
        }
        if (!load_path.empty() && (ps2::at1_text::state_requires_cold_boot() || ps2::at1_widescreen::session().enabled())) {
            std::fprintf(stderr, "[at1-text] startup state loading requires a new cold process; memory cards unchanged\n");
            return 2;
        }
        std::vector<std::uint8_t>().swap(direct_elf);
        boot_mark("ee-boot");
        ps2::boot(entry, args);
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
#ifdef _WIN32
        if (window && ps2::disc::is_native_data()) {
            ps2::at1_ui_text::prepare_label_font();
            ps2::at1_texture_labels::prepare_selected_catalog();
        }
#endif
        const auto run_session = [&]() -> int {
            struct DiagnosticExit {~DiagnosticExit(){ps2::at1_desktop_pointer::finish_diagnostics();}} diagnostic_exit;
            try {
                if (window && ps2::at1_widescreen::session().enabled() &&
                    !ps2::at1_widescreen::session().begin_frame(ps2::frame_count() + 1))
                    throw std::runtime_error("native widescreen frame ownership failed");
                const int status = ps2::run();
                if(strict_native_adx&&status==0&&!ps2::at1_native_music::original_cue_witness_stats().blocks)
                    throw std::runtime_error("no completed job from the chosen native ADX cue was observed");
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
                if (ps2::os::env("PS2_AT1_QA_NO_ENCOUNTER_GS_FALLBACK")=="1")
                    std::fprintf(stderr,"[at1-encounter-source] matched_prepared_vertices=%llu native_packet_tails=%llu; original material/queue retained\n",
                        static_cast<unsigned long long>(ps2::at1_widescreen::session().prepared_encounter_vertices()),
                        static_cast<unsigned long long>(ps2::at1_widescreen::session().native_encounter_packet_tails()));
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
        ps2::flush_memory_card();
        if (strict_native_adx&&result!=0) return result;
        if (ps2::replay_active()) return ps2::replay_status();
        return result;
#else
        // run() ends however the game ends: the window was closed, --frames was reached, the program quit or stopped (halt)
        const int result = run_session();
        ps2::flush_memory_card();  // a save in the last 50 frames is not written by the usual timer yet
        if (strict_native_adx&&result!=0) return result;
        if (ps2::replay_active()) return ps2::replay_status();  // 0 same to the end, 3 another way, 4 the game ended early, 5 wrong start
        return result;
#endif
    };
#ifdef PS2_WINDOW
    if (window) {
#ifdef _WIN32
        if (ps2::disc::is_native_data() && load_path.empty() && ps2::g_options.replay_path.empty() && ps2::at1_text::requested()) {
            early_elf = boot_read.valid() ? boot_read.get() : read_boot();
            if (early_elf->error) {
                std::fprintf(stderr, "[at1-wide] %s\n", early_elf->error);
                return 2;
            }
            // Complete the ordinary checked cold ELF load before preparing
            // text, not after it has armed the warm-reload refusal. There are
            // no guest/VU/render threads yet. No bypass of load_elf's guard.
            std::uint32_t entry;
            if (!ps2::load_elf(early_elf->bytes, entry)) {
                std::fprintf(stderr, "cannot load %s\n", program.c_str());
                return 1;
            }
            early_entry = entry;
            try {
                text_prepare = std::async(std::launch::async, [&early_elf, &program, boot_mark] {
                    boot_mark("text-bind-begin");
                    std::string why;
                    const bool ok = ps2::at1_text::configure_from_environment(program, true, early_elf->bytes, why);
                    boot_mark("text-bind-end");
                    return std::pair(ok, std::move(why));
                });
            } catch (const std::system_error &) {} // the game-thread bind remains required
        }
#endif
        log_machine();
        return run_window(emulate);
    }
#endif
    // PS2_THREADS=1: a headless run with the three threads of a window run (emulation, vector units, drawing) so that replays and
    // tests can cover the path a player's window takes (docs/sh2.md).
    if (ps2::os::env("PS2_THREADS") == "1") {
        log_machine();
        return run_threads_headless(emulate);
    }
    return emulate();
}




#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
namespace port {
int embedded_start(int (*run_game)(int, char **), bool (*check_music_pack)(const std::filesystem::path &));
}
int main() {
    return port::embedded_start(+[](int argc, char **argv) {
#ifdef PS2_WINDOW
        struct FlushLog { ~FlushLog() { g_log.stop(); } } flush_log;
#endif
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
