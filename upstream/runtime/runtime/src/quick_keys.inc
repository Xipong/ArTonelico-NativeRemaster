// The quick keys of a window run: F5 saves a state, F8 loads the newest one, F9 writes a problem report (docs/play-keys.md).
//
// This is not a header of its own. system.cpp includes it once, inside namespace ps2, after the machine state code it uses
// (machine_state, g_frames, g_options); it is kept in a file apart only because system.cpp is long. Everything here that is not
// in namespace quick is the small public interface declared at the end of ps2/system.hpp.
//
// Who does what. The window thread only sets a request (quick_request) and shows the answer (quick_notice). The emulation thread
// does the work at the first frame boundary after the request, the same safe point `--save-state` uses (a request makes vblank
// ask for it, run() serves it): it serializes the machine into memory, which is the only part that must stand still. The files
// are written by a worker after serialization. The graphics thread reads back a report picture at a source seal or an explicit
// FIFO boundary.

namespace quick {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kKeepQuick = 20;           // quick saves kept in the states folder
constexpr std::size_t kReportLines = 300;        // lines of the log in a report
constexpr unsigned kSave = 1, kLoad = 2, kReport = 4;
constexpr std::int64_t kGiveUpMs = 4000;         // a request the emulation has not answered in this time is dropped (the game hangs)

std::atomic<unsigned> g_requests{0};
std::atomic<std::int64_t> g_asked_at{0};         // when the oldest unanswered request was made
const Clock::time_point g_started = Clock::now();


std::int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }

// ---- messages for the player ----

std::mutex g_notice_lock;
QuickNotice g_notice;
bool g_notice_fresh = false;

void notice(QuickKey key, int kind, const std::string &text, std::string_view russian_text = {}) {
    {
        std::lock_guard<std::mutex> hold(g_notice_lock);
        g_notice = {text, kind, key, russian_text};
        g_notice_fresh = true;
    }
    std::fprintf(stderr, "[keys] %s\n", text.c_str());
}

// ---- frame times, for the speed line of a report ----

constexpr std::size_t kRing = 1024;
std::atomic<std::int64_t> g_frame_ns[kRing];
std::atomic<std::uint64_t> g_frame_n{0};

void note_frame() {
    const std::uint64_t n = g_frame_n.load(std::memory_order_relaxed);
    g_frame_ns[n % kRing].store(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(), std::memory_order_relaxed);
    g_frame_n.store(n + 1, std::memory_order_release);
}

// frames a second over the last `seconds` seconds up to now (less when the game has run for a shorter time); also how long ago the
// last frame was, which is long when the game hangs
double recent_fps(double seconds, double &last_frame_ago) {
    const std::int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
    const std::uint64_t n = g_frame_n.load(std::memory_order_acquire);
    last_frame_ago = 0.0;
    if (!n) return 0.0;
    last_frame_ago = static_cast<double>(now - g_frame_ns[(n - 1) % kRing].load(std::memory_order_relaxed)) / 1e9;
    std::uint64_t count = 0;
    while (count < n && count < kRing && static_cast<double>(now - g_frame_ns[(n - 1 - count) % kRing].load(std::memory_order_relaxed)) < seconds * 1e9) ++count;
    const double span = std::min(seconds, std::chrono::duration<double>(Clock::now() - g_started).count());
    return span > 0.0 ? static_cast<double>(count) / span : 0.0;
}

// ---- where things go ----

fs::path base_dir() { return os::path(g_options.user_data_dir); }

fs::path states_dir(const WideQuickProfile *profile=nullptr) {
    auto root=base_dir() / "states";
    if(!profile)return root;
    // Keep rolling slots independent of bootable states and other catalogs.
    // The short directory key only selects a bucket. The full identities are
    // compared again inside the file before a rollback image is even taken.
    ::at1::identity::Sha256 key;
    key.update(profile->text);
    key.update(profile->labels);
    return root / ("wide-ru-" + ::at1::identity::hex(key.finish()).substr(0,24));
}
fs::path reports_dir() { return base_dir() / "reports"; }

std::string frame_text(std::uint64_t frame) {
    char text[32];
    std::snprintf(text, sizeof text, "f%06llu", static_cast<unsigned long long>(frame));
    return text;
}

fs::path with_suffix(fs::path p, const char *suffix) {
    p += suffix;
    return p;
}

// ---- files ----

// The finished file appears in one step (os::replace_file in ps2/os.hpp): the bytes go to "<file>.tmp", are forced to the disk, and
// the finished file then replaces the target, with a few retries when a virus scanner holds it for a moment. A reader (F8, another
// program) never sees half a file, and a crash in the middle leaves no broken state behind.
bool write_whole(const fs::path &target, const void *data, std::size_t size, std::string &why) {
    return os::replace_file(os::utf8(target), data, size, &why);
}

template<class Buffer> bool read_whole(const fs::path &file, Buffer &out, std::size_t extra) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = in.tellg();
    if (size < 0 || static_cast<std::uintmax_t>(size) > out.max_size() - extra ||
        size > std::numeric_limits<std::streamsize>::max() || !in.seekg(0)) return false;
    if (extra) out.reserve(static_cast<std::size_t>(size) + extra);
    out.resize(static_cast<std::size_t>(size));
    if (size && !in.read(reinterpret_cast<char *>(out.data()), size)) return false;
    return in.peek() == std::char_traits<char>::eof() && !in.bad();
}

std::string megabytes(std::size_t bytes) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f MB", static_cast<double>(bytes) / 1048576.0);
    return text;
}

// One bounded file writer; only the process owner may terminate on timeout.
std::atomic<bool> g_file_shutdown_failed{false};

Worker &worker() {
    static Worker w;
    return w;
}

// Only the EE thread captures checkpoints. Each key owns its request bit
// and its 60-frame budget, including F8's rollback capture. Emergency F9
// runs on the window thread and never touches this state.
enum class Serialized { done, requeued, failed };

class CheckpointRequest {
public:
    explicit constexpr CheckpointRequest(unsigned bit) : bit_(bit) {}

    void reset() { attempts_ = 0; }

    Serialized capture(state::Writer &w, std::string &why, const WideQuickProfile *profile = nullptr) {
        try {
            capture_checkpoint(w, profile);
            reset();
            return Serialized::done;
        } catch (const kernel::CheckpointBusy &e) {
            if (++attempts_ < kTries) {
                g_requests.fetch_or(bit_);
                return Serialized::requeued;
            }
            why = e.what();
        } catch (const std::exception &e) {
            why = e.what();
        }
        reset();
        return Serialized::failed;
    }

private:
    static constexpr int kTries = 60;
    const unsigned bit_;
    int attempts_ = 0;
};

CheckpointRequest g_save{kSave}, g_load{kLoad}, g_report{kReport};

// ---- recording and replaying the controller ports (docs/replay.md) ----
//
// A window run writes down, for every frame in which the pad state the game gets changes, the state of the port (buttons, the four
// stick values, the pressure of L2 and R2, plugged in or not), and every kCheckEvery frames a checkpoint: a hash of what the game has
// done so far. The file is text, one line each, next to the quick save it began from (<state>.inputs). A replay (--replay) gives the
// game the same pad states at the same frames, and compares each checkpoint; the first one that differs says where the game went
// another way. Only the emulation thread captures input and RAM; a separate owner writes the recording. Host keys reach the EE through latch_pads in system.cpp, which is what makes
// a window run the same as a headless one (the game gets the host's state at the frame boundary, not at some moment inside a frame).
//
// What a checkpoint covers: kSlices slices of the EE memory, one slice per frame in turn (the whole memory within kSlices frames, at
// about 0.1 ms a frame: measured 90 us for a slice of 512 KB), the scratchpad, the main registers of the CPU, the frame number and the emulated time. Everything chains: a
// checkpoint also holds all the ones before it.

const std::string kCheckHeader = "check-every " + std::to_string(kCheckEvery) + " slices " + std::to_string(kSlices);
constexpr int kFlushEvery = 60;        // frames between requested flushes; a stalled writer can increase the crash-loss window
constexpr std::size_t kKeepRuns = 10;  // run_*.inputs files kept

struct Recorder {
    std::unique_ptr<AsyncReplayRecord> sink;
    fs::path path;
    fs::path state;  // the quick save it began from, empty for the power-on
    PadSample last[2];
    bool first = true;
    std::string pad_lines;
    std::string error;
    std::uint64_t began = 0;
    int unflushed = 0;
    std::uint64_t last_frame = 0;  // the newest frame in the file (a quick load changes g_frames before the recording ends)
    std::uint64_t read_poll{}, first_miss{};

    // Store consecutive cold polls as a range, even if a read spans many
    // scheduler slices. Split at frame boundaries for partial recordings.
    void flush_misses() {
        if (!first_miss) return;
        pad_lines += "io-wait " + std::to_string(first_miss) + " " + std::to_string(read_poll) + "\n";
        first_miss = 0;
    }
    bool observe_read(bool ready) {
        if (ready) flush_misses();
        else if (!first_miss) first_miss = read_poll + 1;
        ++read_poll;
        return ready;
    }
};
Recorder g_rec;
// Any failed recording in this session must reach the process exit status,
// including one rotated away by a later quick save or load.
bool g_record_failed = false;

void recording_error(const char *operation, std::error_code error) {
    g_record_failed = true;
    g_rec.error = std::string("cannot ") + operation + " recording " + os::utf8(g_rec.path) + ": " +
                  error.message();
    std::fprintf(stderr, "[replay] %s\n", g_rec.error.c_str());
}

void recording_error(const char *operation,int code) {
    recording_error(operation,std::error_code(code ? code : EIO,std::generic_category()));
}

bool recording_active() {
    if(!g_rec.sink)return false;
    if(const auto failure=g_rec.sink->failure();failure && g_rec.error.empty())
        recording_error(failure->operation,failure->code);
    return g_rec.error.empty();
}

void close_recording() {
    if(g_rec.sink) {
        g_rec.sink->close();
        (void)recording_active();
        g_rec.sink.reset();
    }
    disc::observe_read_poll = nullptr;
    g_rec.read_poll = g_rec.first_miss = 0;
    g_rec.pad_lines.clear();
    g_rec.unflushed=0;
}

bool rec_flush(bool final,std::string_view trailer={}) {
    if(!recording_active())return false;
    // Explicit header/report/finalization boundary only. The periodic
    // recording flush is carried by the frame's async packet instead.
    try {
        if(!g_rec.sink->flush(final,std::string(trailer)))return recording_active();
    } catch(const std::system_error &error) {
        recording_error("flush checkpoints for",error.code());
        return false;
    }
    g_rec.unflushed=0;
    return recording_active();
}

void record_stop() {
    if(!g_rec.sink)return;
    g_rec.flush_misses();
    if(recording_active())
        (void)rec_flush(true,g_rec.pad_lines+"e "+std::to_string(g_rec.last_frame)+"\n");
    close_recording();
}

// Where the memory card of a recording is. The card is part of what the game sees (it reads it at the start and at every save), so a
// replay needs the card as it was when the recording began: `state` is the copy beside the quick save that the recording began with
// (F5 writes it, <state>.ps2); `own` is a copy of the card at this moment, written beside the recording (<recording>.ps2) - the start of a
// run, and a quick load, which leaves the card as it is and so does not go back to the copy beside the state.
enum class CardAt { own, state };

void record_start(const fs::path &file, const fs::path &state, CardAt card_at) {
    record_stop();
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    g_rec.path = file;
    g_rec.error.clear();
    auto *opened=os::open(os::utf8(file),"wb");
    if(!opened) {
        recording_error("open",errno);
        return;
    }
    std::fpos_t start{};
    const bool seekable=std::fgetpos(opened,&start)==0;
    try {
        g_rec.sink=std::make_unique<AsyncReplayRecord>(opened,seekable);
    } catch(const std::system_error &error) {
        std::fclose(opened);
        recording_error("start writer for",error.code());
        return;
    } catch(...) {
        std::fclose(opened);
        recording_error("start writer for",ENOMEM);
        return;
    }
    g_rec.state = state;
    g_rec.first = true;
    g_rec.began = g_frames;
    g_rec.last_frame = g_frames;
    std::string header = "ps2-inputs 1\n" + kCheckHeader + "\n";
    header += std::string("pal ") + (g_options.pal ? "1" : "0") + "\n";
    header += "game-data " + g_options.game_data_dir + "\n";
    if (state.empty()) header += "start power-on frame 0\n";
    else header += "start state " + os::utf8(state.filename()) + " frame " + std::to_string(g_frames) + "\n";
    header += "recorded " + os::local_file_stamp() + "\n";
    if (g_options.rtc_epoch) header += "rtc " + std::to_string(g_options.rtc_epoch) + "\n";
    const char *card_line = "card none\n";
    if (!g_options.memcard_path.empty()) {
        if (card_at == CardAt::state) {
            card_line = "card state\n";
        } else {
            std::vector<std::uint8_t> card;
            if (memory_card_image(card, true)) {
                if (worker().post([copy = with_suffix(file, ".ps2"), card = std::move(card)]() {
                    std::string why;
                    if (!write_whole(copy, card.data(), card.size(), why)) std::fprintf(stderr, "[replay] the card copy of the recording was not written: %s\n", why.c_str());
                })) card_line = "card file\n";
                else std::fprintf(stderr,"[replay] file writer busy; recording has no card copy\n");
            }
        }
    }
    header += card_line;
    if(!rec_flush(false,header)) {close_recording();return;}
    disc::observe_read_poll = [](bool ready) { return !g_rec.error.empty() ? ready : g_rec.observe_read(ready); };
    std::fprintf(stderr, "[replay] recording the pad from frame %llu into %s\n", static_cast<unsigned long long>(g_frames), os::utf8(file).c_str());
}

// ---- the replay ----

struct Replay {
    bool active = false;
    bool first = true;
    bool finished = false;
    int status = 4;  // see replay_status()
    std::uint64_t began = 0;
    std::uint64_t end = 0;
    std::uint64_t checked = 0;
    std::uint64_t last_good = 0;
    std::uint64_t first_bad = 0;  // --replay-continue: the checkpoint where the game first went another way, 0 until then
    DigestSequence digests;
    std::map<std::uint64_t, std::vector<std::pair<int, PadSample>>> pads;
    std::map<std::uint64_t, std::uint32_t> checks;
    std::uint64_t read_poll{};
    std::deque<std::pair<std::uint64_t, std::uint64_t>> misses;
    bool read_ready() {
        ++read_poll;
        if (misses.empty() || read_poll < misses.front().first) return true;
        if (read_poll == misses.front().second) misses.pop_front();
        return false;
    }
};
Replay g_rep;

void replay_end(int status, const std::string &why) {
    g_rep.status = status;
    g_rep.finished = true;
    halt(why);
}

// the pad states of this frame (system.cpp, latch_pads)
void pads_hook(PadSample (&pads)[2], unsigned &apply) {
    if (g_rep.active) {
        if (g_rep.finished) return;
        if (g_rep.first) {
            g_rep.first = false;
            if (g_rep.began + 1 != g_frames) {
                std::fprintf(stderr, "[replay] the recording began at frame %llu, but this run is at frame %llu: wrong state for this recording?\n",
                             static_cast<unsigned long long>(g_rep.began), static_cast<unsigned long long>(g_frames - 1));
                replay_end(5, "wrong start for the recording");
                return;
            }
        }
        apply = 0;
        const auto it = g_rep.pads.find(g_frames);
        if (it != g_rep.pads.end())
            for (const auto &entry : it->second) {
                pads[entry.first] = entry.second;
                apply |= 1u << entry.first;
            }
        return;
    }
    if (!recording_active()) return;
    if (g_rec.first) apply = 3;  // the first frame gives the game the whole state, whatever the state it was loaded from held
    char line[96];
    for (int p = 0; p < 2; ++p) {
        if (!g_rec.first && pads[p] == g_rec.last[p]) continue;
        g_rec.last[p] = pads[p];
        const PadSample &s = pads[p];
        std::snprintf(line, sizeof line, "p%d %llu %04X %u %u %u %u %u %u %d\n", p + 1, static_cast<unsigned long long>(g_frames), s.buttons, s.axes[0], s.axes[1],
                      s.axes[2], s.axes[3], s.l2, s.r2, s.connected ? 1 : 0);
        g_rec.pad_lines += line;
    }
    g_rec.first = false;
}

void frame_check() {
    if (g_rep.active) {
        if (g_rep.finished) return;
        // A v1 input stream can contain only pads, a sparse set of checks,
        // or a playable suffix after the last completed recording checkpoint.
        // Capture every chained term through the last requested comparison.
        if (!g_rep.first_bad && !g_rep.checks.empty() && g_frames <= g_rep.checks.rbegin()->first) {
            constexpr auto checked = [](std::uint64_t, std::uint64_t) {};
            g_rep.digests.sample(g_frames, checked);
            const auto it = g_rep.checks.find(g_frames);
            if (it != g_rep.checks.end()) {
                g_rep.digests.drain(true, checked);
                ++g_rep.checked;
                const auto chain = g_rep.digests.chain();
                if (static_cast<std::uint32_t>(chain ^ (chain >> 32)) != it->second) {
                    std::fprintf(stderr, "[replay] DIFFERENT: the game went another way between frame %llu and frame %llu (the checkpoint at %llu differs)\n",
                                 static_cast<unsigned long long>(g_rep.last_good), static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(g_frames));
                    if (!g_options.replay_continue) {
                        replay_end(3, "the replay went another way");
                        return;
                    }
                    g_rep.first_bad = g_frames;
                } else {
                    g_rep.last_good = g_frames;
                }
            }
        }
        if (g_frames >= g_rep.end && g_rep.first_bad) {
            std::fprintf(stderr, "[replay] played on to frame %llu as asked (--replay-continue); the game went another way at the checkpoint of frame %llu\n",
                         static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(g_rep.first_bad));
            replay_end(3, "the replay is over, another way");
        } else if (g_frames >= g_rep.end) {
            std::fprintf(stderr, "[replay] same to the end: frames %llu to %llu, %llu checkpoints all equal\n", static_cast<unsigned long long>(g_rep.began),
                         static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(g_rep.checked));
            replay_end(0, "the replay is over");
        }
        return;
    }
    if (!recording_active()) return;
    g_rec.last_frame=g_frames;
    try {
        g_rec.flush_misses();
        auto sample=capture_frame_digest(g_frames);
        const bool flush=++g_rec.unflushed>=kFlushEvery;
        if(!g_rec.sink->post(std::move(sample),std::exchange(g_rec.pad_lines,{}),flush))
            (void)recording_active();
        if(flush)g_rec.unflushed=0;
    } catch(const std::system_error &error) {
        recording_error("store checkpoint for",error.code());
    }
}

// run_*.inputs: only the newest few are kept
void prune_runs() {
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    std::error_code error;
    for (fs::directory_iterator it(states_dir(), error), end; !error && it != end; it.increment(error)) {
        const std::string name = os::utf8(it->path().filename());
        if (name.size() > 14 && name.compare(0, 4, "run_") == 0 && name.compare(name.size() - 7, 7, ".inputs") == 0) {
            std::error_code time_error;
            found.emplace_back(fs::last_write_time(it->path(), time_error), it->path());
        }
    }
    std::sort(found.begin(), found.end());
    for (std::size_t i = 0; i + kKeepRuns < found.size(); ++i) {
        fs::remove(found[i].second, error);
        fs::remove(with_suffix(found[i].second, ".ps2"), error);
    }
}

// The recording of a run begins when the run begins (power-on, or the state --load-state gave); with every quick save and quick load a
// new one begins (record_for_state). --record names one file and keeps to it.
// The game reads the console's clock (sceCdReadClock) and keeps what it reads in memory (Shadow of the Colossus does it in every frame
// of the shrine), so two runs that read the host's clock go another way within 15 frames, and a recording would never replay. A run
// that records therefore lets the clock run with the emulated time from here on, and the recording says where it started (`rtc`).
void pin_rtc() {
    if (g_options.rtc_epoch) return;
    const std::uint64_t wall = static_cast<std::uint64_t>(std::time(nullptr)), played = now() / kEeClock;
    g_options.rtc_epoch = wall > played ? wall - played : wall;
}

void record_run_start() {
    if (!g_options.record_path.empty() || g_options.auto_record) pin_rtc();
    if (!g_options.record_path.empty()) {
        record_start(os::path(g_options.record_path), os::path(g_options.load_state_path), CardAt::own);
        return;
    }
    if (!g_options.auto_record) return;
    prune_runs();
    record_start(states_dir() / ("run_" + os::local_file_stamp() + "_" + frame_text(g_frames) + ".inputs"), os::path(g_options.load_state_path), CardAt::own);
}

// A recording belongs to a state: <state>.inputs. The one before it (the attempt that ended with a quick load) is kept as <state>.prev.inputs.
void record_for_state(const fs::path &state_file, CardAt card_at) {
    if (!g_options.auto_record || !g_options.record_path.empty()) return;
    record_stop();
    std::error_code error;
    const fs::path file = with_suffix(state_file, ".inputs");
    if (fs::exists(file, error)) {
        fs::rename(file, with_suffix(state_file, ".prev.inputs"), error);
        worker().drain(10000);  // the card copy of that recording may still be on its way
        fs::rename(with_suffix(file, ".ps2"), with_suffix(state_file, ".prev.inputs.ps2"), error);
    }
    record_start(file, state_file, card_at);
}

// ---- the quick saves ----

// quick_<date>_<time>_f<frame>.state, oldest first. By the time the file was written, not by its name: the clock of the PC goes back
// an hour once a year, and the names of that hour would sort before the ones of the hour before.
std::vector<fs::path> quick_states(const fs::path &dir) {
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    std::error_code error;
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
        const std::string name = os::utf8(it->path().filename());
        if (name.size() <= 12 || name.compare(0, 6, "quick_") != 0 || name.compare(name.size() - 6, 6, ".state") != 0) continue;
        // F8 selection and F5 retention must agree on real save files.
        // Unknown timestamps must not sort first and evict a valid save.
        std::error_code file_error;
        if (!it->is_regular_file(file_error)) continue;
        const auto written = it->last_write_time(file_error);
        if (!file_error) found.emplace_back(written, it->path());
    }
    std::sort(found.begin(), found.end());
    std::vector<fs::path> paths;
    for (auto &entry : found) paths.push_back(std::move(entry.second));
    return paths;
}

// keeps the newest kKeepQuick quick saves; each one's card copy goes with it. Also clears the half-written files that a run which
// was ended in the middle of a write left behind (this runs on the writing thread, so none of them is being written now).
void prune(const fs::path &dir) {
    std::vector<fs::path> all = quick_states(dir);
    std::error_code error;
    for (std::size_t i = 0; i + kKeepQuick < all.size(); ++i) {
        fs::remove(all[i], error);
        fs::remove(with_suffix(all[i], ".ps2"), error);
        fs::remove(with_suffix(all[i], ".inputs"), error);
        fs::remove(with_suffix(all[i], ".prev.inputs"), error);
        fs::remove(with_suffix(all[i], ".inputs.ps2"), error);
        fs::remove(with_suffix(all[i], ".prev.inputs.ps2"), error);
    }
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
        const std::string name = os::utf8(it->path().filename());
        std::error_code remove_error;
        if (name.starts_with("quick_") && name.ends_with(".tmp") && it->is_regular_file(remove_error))
            fs::remove(it->path(), remove_error);
    }
}

std::string unique_name(const fs::path &dir, const std::string &name) {
    std::error_code error;
    std::string candidate = name;
    for (int n = 2; fs::exists(dir / (candidate + ".state"), error) && n < 100; ++n) candidate = name + "_" + std::to_string(n);
    return candidate;
}

// A state does not hold the memory card, so a quick save has a copy of the card beside it (<state>.ps2). Loading a state never
// changes the card: a player who goes back to an older state must keep the saves made since. This says so in the log when the
// card in use differs from the copy, and returns a short text for the window (empty when they are the same or there is no copy).
std::string card_note(const fs::path &state_file) {
    if (g_options.memcard_path.empty()) return {};
    const fs::path copy = with_suffix(state_file, ".ps2");
    std::vector<std::uint8_t> saved;
    if (!read_whole(copy, saved) || !iop::sio2::card_differs(saved)) return {};
    std::fprintf(stderr, "[state] note: the memory card is not the one that was in use when %s was saved.\n", os::utf8(state_file.filename()).c_str());
    std::fprintf(stderr, "[state]       The card was not changed, so saves made since then stay on it. To go back to the card of that\n");
    std::fprintf(stderr, "[state]       moment, close the game and copy %s over %s.\n", os::utf8(copy).c_str(), g_options.memcard_path.c_str());
    return "memory card left as it is";
}

void save(const WideQuickProfile *profile) {
    // At most one quick save is active. Reject before allocating a full
    // checkpoint; never build a backlog of snapshots behind a stalled disk.
    if (!worker().drain(0) || !worker().available()) {
        notice(QuickKey::save,4,"Previous file write still pending; retry F5",
               "Предыдущая запись ещё выполняется. Повторите F5");
        return;
    }
    const fs::path dir = states_dir(profile);
    std::error_code error;
    fs::create_directories(dir, error);
    if (error) {
        notice(QuickKey::save, 4, "Could not save: no folder " + os::utf8(dir),
               "Не удалось создать папку для сохранения");
        return;
    }
    state::Writer w;
    std::string why;
    switch (g_save.capture(w, why, profile)) {
    case Serialized::requeued: return;
    case Serialized::failed:
        notice(QuickKey::save, 4, "Could not save (F5): " + why, "Не удалось сохранить игру (F5)");
        return;
    case Serialized::done: break;
    }
    const std::string name = unique_name(dir, "quick_" + os::local_file_stamp() + "_" + frame_text(g_frames));
    std::vector<std::uint8_t> card;
    const bool has_card = memory_card_image(card, true);
    const fs::path file = dir / (name + ".state");
    if (!worker().post([file, bytes = std::move(w.out), card = std::move(card), has_card]() {
        std::string why;
        if (!write_whole(file, bytes.data(), bytes.size(), why)) {
            notice(QuickKey::save, 4, "Could not save (F5): " + why, "Не удалось сохранить игру (F5)");
            return;
        }
        if (has_card && !write_whole(with_suffix(file, ".ps2"), card.data(), card.size(), why)) std::fprintf(stderr, "[keys] the card copy was not written: %s\n", why.c_str());
        prune(file.parent_path());
        std::fprintf(stderr, "[state] quick save %s (%s)\n", os::utf8(file).c_str(), megabytes(bytes.size()).c_str());
        notice(QuickKey::save, 1, "Saved (F5)", "Игра сохранена (F5)");
    })) {
        notice(QuickKey::save,4,"File writer busy; retry F5","Очередь записи занята. Повторите F5");
        return;
    }
    record_for_state(file, CardAt::state);
}

void load(const WideQuickProfile *profile) {
    // A just-requested save must finish before choosing the newest file.
    if (!worker().drain(10000)) {
        g_load.reset();
        notice(QuickKey::load, 4, "Could not load (F8): a save is still being written",
               "Игра ещё сохраняется. Повторите загрузку (F8)");
        return;
    }
    const std::vector<fs::path> all = quick_states(states_dir(profile));
    if (all.empty()) {
        g_load.reset();
        notice(QuickKey::load, 4, "No quick save yet. Press F5 to make one.",
               "Нет быстрого сохранения. Нажмите F5");
        return;
    }
    const fs::path file = all.back();
    std::vector<std::uint8_t> data;
    std::string error;
    if (!read_whole(file, data)) error = "cannot read the file";
    else {
        try { preflight_state_load(data.data(), data.size(), profile); }
        catch (const std::exception &e) { error = e.what(); }
    }
    if (!error.empty()) {
        g_load.reset();
        notice(QuickKey::load, 4, "Could not load " + os::utf8(file.filename()) + ": " + error,
               "Не удалось прочитать быстрое сохранение (F8)");
        return;
    }
    // Admission is read-only. Only an admitted load needs a rollback image;
    // failures in the later subsystem payload can still partly restore RAM.
    state::Writer before;
    std::string why;
    const Serialized snapshot = g_load.capture(before, why, profile);
    if (snapshot == Serialized::requeued) return;
    if (snapshot != Serialized::done) {
        notice(QuickKey::load, 4, "Could not load (F8): " + why, "Не удалось загрузить игру (F8)");
        return;
    }
    const bool was_resumed = g_resumed;
    if (!restore_checkpoint(data.data(), data.size(), profile)) {
        // Restore the just-serialized live image under the *same* admission,
        // not under a partially replaced scene's permissions.
        if (restore_checkpoint(before.out.data(), before.out.size(), profile)) {
            g_resumed = was_resumed;
            notice(QuickKey::load, 4, "Could not load the quick save; the game goes on where it was",
                   "Не удалось загрузить сохранение. Игра продолжится");
        } else {
            halt("a quick load failed and could not be undone");
            notice(QuickKey::load, 4, "The quick load failed and the game cannot go on",
                   "Ошибка загрузки. Игра остановлена");
        }
        return;
    }
    record_for_state(file, CardAt::own);  // a new recording from this state; the card is the one in use now, not the copy beside the state
    std::fprintf(stderr, "[state] quick load %s (frame %llu)\n", os::utf8(file).c_str(), static_cast<unsigned long long>(g_frames));
    const std::string note = card_note(file);
    notice(QuickKey::load, 2, note.empty() ? "Loaded (F8)" : "Loaded (F8) - " + note,
           note.empty() ? "Игра загружена (F8)" : "Игра загружена (F8). Карта памяти не изменена");
}

// ---- the picture of a report ----

// A timed-out read can finish after the next keypress. Keep pixels and
// completion together so a late result can only reach its own report.
struct ReportShot {
    bool pending = true; // guarded by g_shot_lock until the graphics owner starts the read
    std::vector<std::uint32_t> pixels;
    std::uint32_t width{}, height{};
    std::promise<bool> done;

    void read(const renderer::DisplayPicture &picture) {
        bool ok = false;
        try { ok = renderer::display(picture, pixels, width, height); }
        catch (const std::exception &error) {
            std::fprintf(stderr, "[keys] report picture unavailable: %s\n", error.what());
        }
        done.set_value(ok);
    }
};

std::atomic<bool> g_shot_wanted{false};
std::mutex g_shot_lock;
std::shared_ptr<ReportShot> g_shot;

// Claim the key and its picture together, before serializing RAM. Keep the
// current slot available for on_present and for a busy checkpoint's retry.
std::pair<unsigned, std::shared_ptr<ReportShot>> claim_requests() {
    std::lock_guard hold(g_shot_lock);
    const unsigned bits = g_requests.exchange(0);
    return {bits, bits & kReport ? g_shot : nullptr};
}

// The graphics owner can capture the next selected picture while EE is
// still working, even when only the window watchdog can finish the report.
void on_present(const renderer::DisplayPicture &picture) {
    if (!g_shot_wanted.load(std::memory_order_relaxed) || !picture) return;
    std::shared_ptr<ReportShot> shot;
    {
        std::lock_guard hold(g_shot_lock);
        if (!g_shot_wanted.exchange(false)) return;
        shot = g_shot;
        shot->pending = false;
    }
    shot->read(picture);
}

bool take_picture(const std::shared_ptr<ReportShot> &shot, std::vector<std::uint32_t> &pixels,
                  std::uint32_t &w, std::uint32_t &h, bool emergency) {
    if (!shot) return false;
    bool pending;
    {
        std::lock_guard hold(g_shot_lock);
        pending = shot->pending;
        if (shot == g_shot) {
            g_shot.reset();
            g_shot_wanted = false;
        }
    }
    if (pending) {
        // SDL owns neither the EE producer nor the GPU. Never wait for
        // another emulated frame while the EE is here writing its report.
        if (emergency) return false;
        if (!renderer::queue::active()) return renderer::display(renderer::display_picture(), pixels, w, h);
        renderer::request_report_picture([weak = std::weak_ptr(shot)](const auto &picture) {
            if (auto request = weak.lock()) request->read(picture);
        });
    }
    auto done = shot->done.get_future();
    if (done.wait_for(std::chrono::milliseconds(500)) != std::future_status::ready || !done.get()) return false;
    pixels = std::move(shot->pixels);
    w = shot->width;
    h = shot->height;
    return true;
}

// A PNG with the pixels as they are: the data is stored in the zlib stream without compression, which needs no library. About
// 0.9 MB for a normal picture.
std::vector<std::uint8_t> make_png(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
    const std::size_t stride = std::size_t(w) * 3 + 1;
    const std::size_t raw = stride * h;
    const std::size_t idat = 2 + raw + 5 * ((raw + 65534) / 65535) + 4;
    if (idat > 0x7fffffffu) throw std::length_error("screenshot exceeds one PNG chunk");
    std::vector<std::uint8_t> png;
    png.reserve(57 + idat); // signature, IHDR, IDAT framing and IEND
    png.insert(png.end(), {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A});
    const auto be32 = [&](std::uint32_t v) {
        for (int shift = 24; shift >= 0; shift -= 8) png.push_back(static_cast<std::uint8_t>(v >> shift));
    };
    const auto chunk = [&](const char *type, std::uint32_t length, auto emit) {
        be32(length);
        const auto start = png.size();
        png.insert(png.end(), type, type + 4);
        emit();
        be32(crc32(std::span(png).subspan(start)));
    };
    chunk("IHDR", 13, [&] {
        be32(w);
        be32(h);
        png.insert(png.end(), {8, 2, 0, 0, 0});
    });
    chunk("IDAT", static_cast<std::uint32_t>(idat), [&] {
        png.insert(png.end(), {0x78, 0x01});
        std::vector<std::uint8_t> row(stride); // byte zero selects no filter
        std::uint64_t a = 1, b = 0;
        std::size_t left = raw, block = 0;
        for (std::size_t y = 0; y < h; ++y) {
            pack_rgb(row.data() + 1, reinterpret_cast<const std::uint8_t *>(rgba + y * w), w);
            for (std::size_t x = 0; x < stride;) {
                if (!block) {
                    block = std::min<std::size_t>(65535, left);
                    png.push_back(block == left);
                    for (auto v : {block, ~block}) {
                        png.push_back(static_cast<std::uint8_t>(v));
                        png.push_back(static_cast<std::uint8_t>(v >> 8));
                    }
                }
                const auto n = std::min(block, stride - x);
                const auto *src = row.data() + x;
                png.insert(png.end(), src, src + n);
                // At most 65535 bytes between reductions, safe in 64 bits.
                for (std::size_t i = 0; i < n; ++i) { a += src[i]; b += a; }
                a %= 65521;
                b %= 65521;
                left -= n;
                block -= n;
                x += n;
            }
        }
        be32(static_cast<std::uint32_t>((b << 16) | a));
    });
    chunk("IEND", 0, [] {});
    return png;
}

// ---- the problem report (F9) ----

std::string minutes_text(double seconds) {
    char text[48];
    const long total = static_cast<long>(seconds);
    if (total >= 3600) std::snprintf(text, sizeof text, "%ld h %ld min %ld s", total / 3600, (total / 60) % 60, total % 60);
    else std::snprintf(text, sizeof text, "%ld min %ld s", total / 60, total % 60);
    return text;
}

// lines of `text` that start with one of the prefixes, one per line
std::string pick_lines(const std::string &text, std::initializer_list<const char *> prefixes) {
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        const std::string line = text.substr(at, end - at);
        for (const char *p : prefixes)
            if (line.rfind(p, 0) == 0) {
                out += "    " + line + "\n";
                break;
            }
        at = end + 1;
    }
    return out;
}

std::string report_info(std::uint64_t frame, bool emergency, const fs::path &dir, bool has_card, bool has_picture,
                        std::size_t state_bytes, bool wide, const std::string &state_error) {
    std::string t;
    const auto add = [&](const std::string &label, const std::string &value) {
        t += label;
        t.append(label.size() < 18 ? 18 - label.size() : 1, ' ');
        t += value + "\n";
    };
    t += "Problem report of ps2run (pressed F9 in the game window)\n\n";
    add("written:", os::local_file_stamp() + " (local time)");
    const double fps_target = g_options.pal ? 50.0 : 60.0;
    add("frame:", std::to_string(frame) + " (about " + minutes_text(static_cast<double>(frame) / fps_target) + " of game time)");
    add("time since start:", minutes_text(std::chrono::duration<double>(Clock::now() - g_started).count()));
    char speed[200];
    double ago = 0.0;
    const double fps = recent_fps(5.0, ago);
    std::snprintf(speed, sizeof speed, "%.1f frames a second over the last 5 seconds (the game runs at %.0f); the last frame was %.1f s ago", fps, fps_target, ago);
    add("speed:", speed);
    add("runner built:", std::string(__DATE__) + " " + __TIME__);
    add("game-data:", g_options.game_data_dir);
    add("command line:", g_options.command_line);
    add("memory card:", g_options.memcard_path.empty() ? "none" : g_options.memcard_path);
    add("report folder:", os::utf8(dir));
    t += "\nfiles:\n";
    if (!state_bytes) {
        t += "    (no save state)\n";
        if (!state_error.empty()) t += "    reason: " + state_error + "\n";
    } else if (wide) {
        t += "    report.state       AT1WQR01 (live F8 only, matching widescreen RU profile required)\n";
    } else {
        t += "    report.state       the machine at that moment (ps2run <program> --load-state report.state)\n";
    }
    t += has_card ? "    report.state.ps2   the memory card at that moment\n" : "    (no memory card copy)\n";
    t += has_picture ? "    picture.png        the picture on the screen\n" : "    (no picture)\n";
    t += "    log.txt            the last lines of the runner's log\n";
    if (state_bytes) t += "\nsave state size: " + megabytes(state_bytes) + "\n";
    if (emergency) t += "\nThe emulation did not answer F9 within " + std::to_string(kGiveUpMs / 1000) + " seconds, so this report was written by the window.\nThe game is probably hanging inside the runner.\n";
    const std::string first = g_options.first_log ? g_options.first_log(80) : std::string();
    const std::string startup = pick_lines(first, {"[gpu]", "[window]", "[audio] sound device", "[pad]"});
    t += "\nfrom the start of the log:\n" + (startup.empty() ? std::string("    (not captured)\n") : startup);
    return t;
}

void report(const std::shared_ptr<ReportShot> &shot, bool emergency,
            const WideQuickProfile *profile = nullptr, const char *blocked = nullptr) {
    if (!worker().available()) {
        notice(QuickKey::report,4,"File writer busy; retry F9");
        return;
    }
    std::vector<std::uint8_t> state;
    std::string state_error;
    if (!emergency) {
        if (blocked) {
            g_report.reset();
            state_error = blocked;
        } else {
            state::Writer w;
            const Serialized result = g_report.capture(w, state_error, profile);
            if (result == Serialized::requeued) return;
            if (result == Serialized::done) state = std::move(w.out);
        }
        if (state.empty()) std::fprintf(stderr, "[keys] the report has no save state: %s\n", state_error.c_str());
    }
    const bool has_state = !state.empty();
    const auto report_frame = frames_run();
    // Two reports can share a frame and a wall-clock second. Reserve a
    // fresh directory so an old state never accompanies a refused report.
    const auto name = os::local_file_stamp() + "_" + frame_text(report_frame) + (emergency ? "_noanswer" : "");
    const auto root = reports_dir();
    std::error_code error;
    fs::create_directories(root, error);
    fs::path dir = root / name;
    for (unsigned n = 2; !error && !fs::create_directory(dir, error); ++n) {
        if (n > 100) {
            notice(QuickKey::report, 4, "Could not reserve a new report folder");
            return;
        }
        dir = root / (name + "_" + std::to_string(n));
    }
    if (error) {
        notice(QuickKey::report, 4, "Could not write the report: no folder " + os::utf8(dir));
        return;
    }
    std::vector<std::uint8_t> card;
    const bool has_card = memory_card_image(card, !emergency);
    std::vector<std::uint32_t> pixels;
    std::uint32_t w = 0, h = 0;
    const bool has_picture = take_picture(shot, pixels, w, h, emergency) && w && h && pixels.size() == std::uint64_t(w) * h;
    // the pad recording since the last quick save or load (or the start of the run), and the state it began from: with those the
    // report can be replayed (docs/replay.md)
    std::string inputs;
    fs::path inputs_state, inputs_card;
    std::string inputs_error;
    if (!emergency && rec_flush(true)) {
        if (read_whole(g_rec.path, inputs, 32)) {
            inputs += "e " + std::to_string(g_rec.last_frame) + "\n";
            inputs_state = g_rec.state;
            inputs_card = with_suffix(g_rec.path, ".ps2");  // the recording's own card copy, if it has one (header line "card file")
        } else {
            inputs.clear();
            inputs_error = "cannot read recording " + os::utf8(g_rec.path);
        }
    } else if (!emergency) {
        inputs_error = g_rec.error;
    }
    std::string log = g_options.recent_log ? g_options.recent_log(kReportLines) : std::string("(the log was not captured in this run)\n");
    std::string info = report_info(report_frame, emergency, dir, has_card, has_picture,
                                   state.size(), profile != nullptr, state_error);
    if (!inputs_error.empty()) info += "\nInput recording: " + inputs_error + "\n";
    if (!worker().post([dir, state = std::move(state), card = std::move(card), pixels = std::move(pixels), w, h,
                        log = std::move(log), info = std::move(info), has_state, has_card, has_picture,
                        inputs = std::move(inputs), inputs_state, inputs_card, inputs_error]() {
        std::string why;
        bool ok = write_whole(dir / "info.txt", info.data(), info.size(), why);
        ok = write_whole(dir / "log.txt", log.data(), log.size(), why) && ok;
        if (has_picture) {
            const std::vector<std::uint8_t> png = make_png(pixels.data(), w, h);
            ok = write_whole(dir / "picture.png", png.data(), png.size(), why) && ok;
        }
        if (has_card) ok = write_whole(dir / "report.state.ps2", card.data(), card.size(), why) && ok;
        if (has_state) ok = write_whole(dir / "report.state", state.data(), state.size(), why) && ok;
        if (!inputs.empty()) {
            // recording.state.inputs goes with recording.state (the quick save it began from); a recording from the power-on has no state
            std::error_code copy_error;
            const bool with_state = !inputs_state.empty() && fs::exists(inputs_state, copy_error);
            if (with_state) {
                fs::copy_file(inputs_state, dir / "recording.state", fs::copy_options::overwrite_existing, copy_error);
                if (copy_error) std::fprintf(stderr, "[keys] the state of the recording was not copied: %s\n", copy_error.message().c_str());
                fs::copy_file(with_suffix(inputs_state, ".ps2"), dir / "recording.state.ps2", fs::copy_options::overwrite_existing, copy_error);
            }
            const std::string recording_name = with_state ? "recording.state.inputs" : "recording.inputs";
            ok = write_whole(dir / recording_name, inputs.data(), inputs.size(), why) && ok;
            if (!inputs_card.empty() && fs::exists(inputs_card, copy_error)) fs::copy_file(inputs_card, dir / (recording_name + ".ps2"), fs::copy_options::overwrite_existing, copy_error);
        }
        if (!inputs_error.empty()) {
            if (ok) why = inputs_error;
            ok = false;
        }
        std::fprintf(stderr, "[keys] report written: %s%s\n", os::utf8(dir).c_str(), ok ? "" : (" (a file failed: " + why + ")").c_str());
        notice(QuickKey::report, ok ? 3 : 4, ok ? "Problem noted (F9), thank you" : "The report could not be written completely: " + why);
    })) notice(QuickKey::report,4,"File writer busy; retry F9");
}

// ---- called by the rest of system.cpp ----

// every frame, on the emulation thread: true when a key is waiting to be served
bool vblank_tick() {
    note_frame();
    return g_requests.load(std::memory_order_relaxed) != 0;
}

// on the emulation thread, at the safe point
void service() {
    const auto [want, shot] = claim_requests();
    if (!want) return;
    const auto start = Clock::now();
    // Decide on the EE thread, once for all keys. A refused checkpoint
    // still allows F9 to collect a picture, card and diagnostic context.
    WideQuickProfile wide;
    const bool restricted = timeline_admission_error(TimelineOperation::state) != nullptr;
    const auto blocked = restricted ? wide_quick_error(wide) : QuickRefusal{};
    const auto *why = blocked.reason;
    const auto *profile = restricted && !why ? &wide : nullptr;
    if (want & kReport) report(shot, false, profile, why);
    if (why && (want & (kSave | kLoad))) {
        g_save.reset();
        g_load.reset();
        notice(want & kLoad ? QuickKey::load : QuickKey::save, 4,
               std::string("F5/F8 unavailable: ") + why, blocked.russian);
        return;
    }
    if (want & kSave) save(profile);
    if (want & kLoad) load(profile);
    std::fprintf(stderr, "[keys] the game stood still for %.0f ms\n", std::chrono::duration<double, std::milli>(Clock::now() - start).count());
}

// the emulation is over: the files that are still being written are finished
bool finish() {
    record_stop();
    if (!worker().stop_for(20000)) {
        g_file_shutdown_failed.store(true,std::memory_order_release);
        std::fprintf(stderr,"[keys] file writer shutdown timed out; pending quick files may be incomplete\n");
        return false;
    }
    return !g_record_failed;
}

}  // namespace quick

bool quick_file_shutdown_failed() noexcept {
    return quick::g_file_shutdown_failed.load(std::memory_order_acquire);
}

bool replay_active() { return quick::g_rep.active; }
int replay_status() { return quick::g_rep.status; }
void record_begin_run() { quick::record_run_start(); }

// Reads the file named by --replay: lines "p1|p2 <frame> <buttons hex> <rx> <ry> <lx> <ly> <l2> <r2> <connected>", "h <frame> <hash>",
// "start state <name> frame <n>" / "start power-on frame 0", "e <frame>"; other lines are the header or comments.
bool replay_begin() {
    std::FILE *f = os::open(g_options.replay_path, "rb");
    if (!f) {
        std::fprintf(stderr, "[replay] cannot open %s\n", g_options.replay_path.c_str());
        quick::g_rep.status = 5;
        return false;
    }
    quick::Replay &r = quick::g_rep;
    char line[256];
    const auto read_line = [&] {
        if (!std::fgets(line, sizeof line, f)) return false;
        line[std::strcspn(line, "\r\n")] = 0;
        return true;
    };
    bool valid = read_line() && std::string_view(line) == "ps2-inputs 1";
    bool checkpoints = false;
    while (valid && read_line()) {
        unsigned long long frame = 0, begin = 0;
        unsigned buttons, a0, a1, a2, a3, l2, r2, conn;
        char name[200];
        int port = 0;
        const std::string_view text(line);
        if (text.starts_with("check-every")) {
            valid = !checkpoints && text == quick::kCheckHeader;
            checkpoints = true;
        } else if (std::sscanf(line, "p%d %llu %x %u %u %u %u %u %u %u", &port, &frame, &buttons, &a0, &a1, &a2, &a3, &l2, &r2, &conn) == 10 && (port == 1 || port == 2)) {
            PadSample s;
            s.buttons = static_cast<std::uint16_t>(buttons);
            s.axes[0] = static_cast<std::uint8_t>(a0);
            s.axes[1] = static_cast<std::uint8_t>(a1);
            s.axes[2] = static_cast<std::uint8_t>(a2);
            s.axes[3] = static_cast<std::uint8_t>(a3);
            s.l2 = static_cast<std::uint8_t>(l2);
            s.r2 = static_cast<std::uint8_t>(r2);
            s.connected = conn != 0;
            r.pads[frame].emplace_back(port - 1, s);
            r.end = std::max<std::uint64_t>(r.end, frame);
        } else if (text.starts_with("io-wait")) {
            std::uint64_t first{}, last{};
            const auto number = [](std::string_view token, std::uint64_t &value) {
                const auto end = token.data() + token.size();
                const auto result = std::from_chars(token.data(), end, value);
                return result.ec == std::errc{} && result.ptr == end;
            };
            const auto split = text.find(' ', 8);
            valid = text.starts_with("io-wait ") && split != text.npos &&
                    number(text.substr(8, split - 8), first) && number(text.substr(split + 1), last) &&
                    first && first <= last && (r.misses.empty() || first > r.misses.back().second);
            if (valid) r.misses.emplace_back(first, last);
        } else if (std::sscanf(line, "h %llu %x", &frame, &a0) == 2) {
            valid = checkpoints;
            r.checks[frame] = a0;
            r.end = std::max<std::uint64_t>(r.end, frame);
        } else if (std::sscanf(line, "e %llu", &frame) == 1) {
            r.end = std::max<std::uint64_t>(r.end, frame);
        } else if (std::sscanf(line, "start state %199s frame %llu", name, &begin) == 2 || std::sscanf(line, "start power-on frame %llu", &begin) == 1) {
            r.began = begin;
        } else if (std::strncmp(line, "pace", 4) == 0 &&
                   (!line[4] || std::isspace(static_cast<unsigned char>(line[4])))) {
            valid = false;
        } else if (std::sscanf(line, "rtc %llu", &begin) == 1) {
            if (!g_options.rtc_epoch) g_options.rtc_epoch = begin;  // the clock the game read when this was recorded (--rtc wins)
        }
    }
    std::fclose(f);
    if (!valid || r.pads.empty()) {
        std::fprintf(stderr, "[replay] %s is not a recording of this program\n", g_options.replay_path.c_str());
        r.status = 5;
        return false;
    }
    // A v1 recording without misses used to join at the first eligible poll.
    disc::observe_read_poll = [](bool) { return quick::g_rep.read_ready(); };
    r.active = true;
    std::fprintf(stderr, "[replay] %s: frames %llu to %llu, %zu checkpoints\n", g_options.replay_path.c_str(), static_cast<unsigned long long>(r.began),
                 static_cast<unsigned long long>(r.end), r.checks.size());
    return true;
}

void quick_request(QuickKey key) {
    unsigned bit = quick::kSave;
    const char *text = "Saving (F5)...";
    std::string_view russian_text = "Сохранение игры (F5)...";
    if (key == QuickKey::load) {
        bit = quick::kLoad;
        text = "Loading (F8)...";
        russian_text = "Загрузка игры (F8)...";
    } else if (key == QuickKey::report) {
        bit = quick::kReport;
        text = "Writing a report (F9)...";
        russian_text = {};
    }
    // Publish progress before the EE can post a terminal result for this key.
    quick::notice(key, 0, text, russian_text);
    std::unique_lock hold(quick::g_shot_lock, std::defer_lock);
    if (bit == quick::kReport) {
        hold.lock();
        quick::g_shot = std::make_shared<quick::ReportShot>();
        quick::g_shot_wanted = true;
    }
    if (quick::g_requests.fetch_or(bit) == 0) quick::g_asked_at.store(quick::now_ms());
}

bool quick_notice(QuickNotice &out) {
    std::lock_guard<std::mutex> hold(quick::g_notice_lock);
    if (!quick::g_notice_fresh) return false;
    out = quick::g_notice;
    quick::g_notice_fresh = false;
    return true;
}

// The window thread calls this in its loop. A request that the emulation does not answer for a few seconds means the game hangs
// inside the runner: the report is then written from here (without a save state), which is the case F9 matters most in.
void quick_watchdog() {
    static std::int64_t last_call = 0;
    const std::int64_t now = quick::now_ms();
    // a window that was dragged or blocked stops the game as well; that is not a hang, so the time starts again
    const bool stalled = last_call && now - last_call > 1000;
    last_call = now;
    if (!quick::g_requests.load(std::memory_order_relaxed)) return;
    if (stalled) {
        quick::g_asked_at.store(now);
        return;
    }
    if (now - quick::g_asked_at.load() < quick::kGiveUpMs) return;
    const auto [dropped, shot] = quick::claim_requests();
    if (dropped & quick::kReport) quick::report(shot, true);
    if (dropped & (quick::kSave | quick::kLoad))
        quick::notice(dropped & quick::kLoad ? QuickKey::load : QuickKey::save, 4,
                      "The game does not answer; nothing was saved or loaded",
                      "Игра не отвечает. Сохранение и загрузка отменены");
}

std::string quick_newest_state() {
    const std::vector<std::filesystem::path> all = quick::quick_states(quick::states_dir());
    return all.empty() ? std::string() : os::utf8(all.back());
}

std::string quick_folder(const char *kind) { return os::utf8(quick::base_dir() / kind); }
