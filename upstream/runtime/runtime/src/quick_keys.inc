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

ReportFrames g_report_frames;


std::int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }

using ReportPicture = renderer::DisplayPicture;
bool valid_picture(const ReportPicture &picture) { return bool(picture); }
bool read_report_picture(const ReportPicture &picture, auto &pixels, auto &w, auto &h) {
    return renderer::display(picture, pixels, w, h);
}
bool queue_picture(auto read) {
    if (!renderer::queue::active()) return false;
    renderer::request_report_picture(std::move(read));
    return true;
}
bool current_picture(auto &pixels, auto &w, auto &h) {
    return renderer::display(renderer::display_picture(), pixels, w, h);
}

#include "quick_capture.inl"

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

// The v1 journal can reserve unresolved checkpoints in a seekable file.
constexpr unsigned kRecordingVersion = 1;

auto open_recorder(std::FILE *file) {
    std::fpos_t start{};
    return std::make_unique<AsyncReplayRecord>(file, std::fgetpos(file, &start) == 0);
}

void append_recording_source(std::string &header) {
    header += "game-data " + g_options.game_data_dir + "\n";
}

void observe_recording_reads(bool (*observer)(bool)) { disc::observe_read_poll = observer; }

struct ReplaySource {
    DigestSequence digests;

    std::uint64_t sample(std::uint64_t frame, bool compare) {
        constexpr auto checked = [](std::uint64_t, std::uint64_t) {};
        digests.sample(frame, checked);
        if (compare) digests.drain(true, checked);
        return digests.chain();
    }
};

#include "quick_replay.inl"

void save_notice(SaveResult result, const std::string &why = {}) {
    switch (result) {
    case SaveResult::saved: notice(QuickKey::save, 1, "Saved (F5)", "Игра сохранена (F5)"); break;
    case SaveResult::failed: notice(QuickKey::save, 4, "Could not save (F5): " + why, "Не удалось сохранить игру (F5)"); break;
    case SaveResult::busy: notice(QuickKey::save,4,"File writer busy; retry F5","Очередь записи занята. Повторите F5"); break;
    }
}

#include "quick_saves.inl"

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
    write_quick_save(dir, std::move(w.out));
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

void report_notice(int kind, const std::string &text) { notice(QuickKey::report, kind, text); }
#include "quick_report_write.inl"

// ---- the problem report (F9) ----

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
    const auto description = profile ? "AT1WQR01 (live F8 only, matching widescreen RU profile required)"
                                     : "the machine at that moment (ps2run <program> --load-state report.state)";
    write_report(shot, emergency, std::move(state), state_error, description, "game-data:", g_options.game_data_dir);
}

// ---- called by the rest of system.cpp ----

// every frame, on the emulation thread: true when a key is waiting to be served
bool vblank_tick() {
    g_report_frames.note();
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

#include "quick_playback.inl"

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
    quick::post_request(bit);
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
    const auto [dropped, shot] = quick::claim_expired(quick::now_ms());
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
