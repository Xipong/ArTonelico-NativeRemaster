#include "session.hpp"
#include "window/audio.hpp"
#include "controls_internal.hpp"
#include "ps2/system.hpp"
#include "ps2/hitch.hpp"
#include <string>

namespace host_window {

std::string g_speed_title = "ps2-native-recomp";
quickmenu::Picture g_note_picture;
static constexpr const char *kGameTitle = "Ar Tonelico";
static constexpr const char *kBindingHint = "\nTo change keys: PC Settings > Controls, or edit this file (the game reads it again when you come back):\n";
static std::string_view notice_text(const ps2::QuickNotice &notice) {
    return quickmenu::player_text(notice.text, notice.localized_text);
}
static const char *card_close_message() {
    return quickmenu::player_text(
        "Memory card could not be saved. The game is still running. Free disk space or restore write access, then try closing again.",
        "Не удалось записать карту памяти. Игра продолжает работать. Освободите место или восстановите доступ к файлу, затем повторите выход.").data();
}
static const char *card_write_message() {
    return quickmenu::player_text(
        "Memory card write failed. Your latest progress is still in memory; restore write access or free disk space.",
        "Ошибка записи карты памяти. Последний прогресс пока в памяти; восстановите доступ или освободите место.").data();
}

void request_quick(ps2::QuickKey key) {
    // A load may restore guest page bytes but cannot replay an old host request.
    if (key == ps2::QuickKey::load && !reset_system_settings()) return;
    ps2::quick_request(key);
}

void paint_notice() {
    if (g_note_text.empty()) {
        publish_overlay(nullptr);
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    quickmenu::draw_note(w, h, g_note_text, g_note_picture);
    publish_overlay(&g_note_picture);
}

bool window_overlay_visible() { return !g_note_text.empty(); }
void set_speed_title(const std::string &title) { g_speed_title=title; refresh_title(); }

} // namespace host_window

#include "window/key_card.inl"
