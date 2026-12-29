// Included by system.cpp inside ps2. Game-specific checkpoint policy,
// profile identity, UI localization and frame observations live here.
namespace quick {
namespace fs = std::filesystem;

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

struct QuickSlot {
    std::optional<WideQuickProfile> wide;

    QuickRefusal admit() {
        if (!timeline_admission_error(TimelineOperation::state)) return {};
        const auto refusal = wide_quick_error(wide.emplace());
        if (refusal.reason) wide.reset();
        return refusal;
    }

    const WideQuickProfile *profile() const { return wide ? &*wide : nullptr; }
    fs::path directory() const { return states_dir(profile()); }
    MachineCheckpoint layout() const { return {profile()}; }
    const char *description() const {
        return wide ? "AT1WQR01 (live F8 only, matching widescreen RU profile required)"
                    : "the machine at that moment (ps2run <program> --load-state report.state)";
    }
};

constexpr const char *report_label = "game-data:";
const std::string &report_source() { return g_options.game_data_dir; }

constexpr QuickMessages messages{
    .saving = "Сохранение игры (F5)...",
    .loading = "Загрузка игры (F8)...",
    .saved = "Игра сохранена (F5)",
    .save_failed = "Не удалось сохранить игру (F5)",
    .writer_busy = "Очередь записи занята. Повторите F5",
    .write_pending = "Предыдущая запись ещё выполняется. Повторите F5",
    .no_folder = "Не удалось создать папку для сохранения",
    .load_pending = "Игра ещё сохраняется. Повторите загрузку (F8)",
    .no_save = "Нет быстрого сохранения. Нажмите F5",
    .read_failed = "Не удалось прочитать быстрое сохранение (F8)",
    .load_failed = "Не удалось загрузить игру (F8)",
    .rolled_back = "Не удалось загрузить сохранение. Игра продолжится",
    .halted = "Ошибка загрузки. Игра остановлена",
    .loaded = "Игра загружена (F8)",
    .card_unchanged = "Игра загружена (F8). Карта памяти не изменена",
    .timed_out = "Игра не отвечает. Сохранение и загрузка отменены"
};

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

} // namespace quick

#include "quick_controls.inl"
