#pragma once
// Pure model for the native PC settings page. No guest memory, CPU, graphics or
// host transaction calls. One immutable native presentation feeds text and
// action identity; there is no intermediate guest/ASCII display model.
#include "at1_pc_settings_text.hpp"
#include "at1_settings_types.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>
#include <string>
#include <string_view>
#include <stdexcept>

namespace at1::pc_settings {
using ::ps2::at1_system_menu::Section;
using View=::ps2::at1_system_menu::HostView;
inline constexpr unsigned source_line_glyphs=30;
template<std::size_t N> inline std::string bounded(const std::array<char,N> &text) {
    return {text.begin(),std::find(text.begin(),text.end(),'\0')};
}
// A page is a compact sequence of actions. The selector, translated captions,
// pointer bounds and keyboard handler all consume this same order. Optional
// content and inactive Apply do not occupy a row.
using Command = ::ps2::at1_system_menu::Command;
struct Layout {
    std::array<Command,row_count> actions{};
    unsigned count{};
    constexpr bool operator==(const Layout &) const = default;
    constexpr void add(Command c) { actions[count++]=c; }
};
struct BackAction { Command command; std::string_view label, hint; };
inline constexpr BackAction back_action(const View &v) {
    if(v.recovery)return {Command::cancel,"action.back_retry","recovery.retry_then_back"};
    if(v.preview)return {Command::cancel,"action.cancel_restore","restore.previous"};
    if(v.section == Section::controls)return {Command::controls_back,"controls.basic","menu.return_to_basic"};
    if(v.section == Section::packs)return {Command::packs_back,"controls.basic","menu.return_to_basic"};
    if(v.section != Section::main)return {Command::basic,"controls.basic","menu.return_to_basic"};
    return {Command::cancel,"action.back_cancel","cancel.discard"};
}
inline constexpr Layout layout(const View &v) {
    Layout p;
    if(v.section == Section::controls) {
        for(int i=0;i<4;++i)p.add(Command::key_edit);
        p.add(Command::key_page);p.add(Command::key_save);
    } else {
        if(v.section == Section::packs) {
            for(auto c:{Command::choose_textures,Command::clear_textures,Command::choose_music,Command::clear_music})p.add(c);
            if(v.walls_available)p.add(Command::wall_textures);
        } else if(v.section == Section::display) {
            for(auto c:{Command::resolution,Command::fullscreen,Command::render_percent,Command::fps})p.add(c);
        } else if(v.section == Section::audio) {
            p.add(Command::audio_output);p.add(Command::background_audio);
            if(v.soundtrack_available)p.add(Command::soundtrack);
        } else if(v.section == Section::game) {
            for(auto c:{Command::aspect,Command::language,Command::cursor})p.add(c);
        } else {
            for(auto c:{Command::display,Command::audio,Command::controls,Command::advanced})p.add(c);
            if(v.packs_available)p.add(Command::packs);
        }
        if(!v.unchanged||v.preview||v.recovery||v.save_for_restart)p.add(Command::apply);
    }
    p.add(back_action(v).command);
    return p;
}
struct Page {
    View view;
    unsigned selected{};
    bool waiting{},root{};
    std::array<std::u32string,row_count> rows;
    std::u32string title,note,entry,exit;
    Layout controls=layout(view);
    bool exit_available{},exit_armed{};
};
struct Message {
    std::string_view source, key;
    std::u32string_view default_text, japanese_text;
};
inline constexpr Message note_translations[]{
    {"Resolution, scale and motion","menu.screen_hint",U"Разрешение, масштаб и движение",U"画面の大きさと動きの設定"},
    {"Aspect, language and cursor","menu.game_hint",U"Формат экрана, язык и курсор",U"画面比率と言語とカーソル"},
    {"Texture change: next launch","packs.texture_pending",U"Текстуры: после перезапуска", U"次回起動時に絵柄を変更"},
    {"Music change: next launch","packs.music_pending",U"Музыка: после перезапуска", U"次回起動時に曲を変更"},
    {"Custom texture folder saved","packs.texture_saved",U"Папка текстур сохранена", U"画像フォルダを保存しました"},
    {"Custom music manifest saved","packs.music_saved",U"Манифест музыки сохранён", U"曲の追加設定を保存しました"},
    {"Choose a texture pack folder","packs.texture_hint",U"Выберите папку текстур", U"追加画像のフォルダを選択"},
    {"Choose a V3 music manifest","packs.music_hint",U"Выберите манифест музыки V3", U"追加曲のV3設定を選択"},
    {"Use original textures","packs.texture_original",U"Исходные текстуры", U"元の絵柄を使用"},
    {"Use original soundtrack","packs.music_original",U"Исходная музыка", U"元の曲を使用"},
    {"Choose external graphics/music","packs.entry_hint",U"Сторонние текстуры и музыка", U"画像や曲を追加できます"},
    {"Invalid or unsupported pack","packs.invalid",U"Пакет недействителен", U"未対応または無効なデータ"},
    {"Cannot open the file picker","packs.picker_error",U"Не удалось открыть диалог", U"選択画面を開けません"},
    {"Press a key; Esc cancels","controls.capture",U"Нажмите кнопку. Esc: отмена", U"キーを押す。Escで取消"},
    {"Left/right: next key page","controls.page_hint",U"Влево/вправо: страница", U"左右でページ切替"},
    {"Retry saving bindings","controls.save_hint",U"Сохранить назначения ещё раз", U"キー設定を再保存"},
    {"Select a binding to change","controls.edit_hint",U"Выберите кнопку для замены", U"変更するキーを選択"},
    {"Binding cancelled","controls.cancelled",U"Назначение отменено", U"キーの変更を取消"},
    {"Binding saved","controls.saved",U"Назначение сохранено", U"キー設定を保存しました"},
    {"Reserved key; try another","controls.reserved",U"Кнопка занята. Выберите другую", U"使用済みです。別のキーを選択"},
    {"Not saved: session only","controls.unsaved",U"Не сохранено: только до выхода", U"未保存。終了まで有効"},

    {"Retry restore; back on success", "recovery.retry_then_back", U"Вернуть настройки и выйти", U"元に戻してから前へ"},
    {"Restore failed: retry restore", "recovery.failed", U"Не удалось вернуть настройки", U"復元できません。再試行"},
    {"Restore previous settings", "restore.previous", U"Вернуть прежние настройки", U"以前の設定に戻します"},
    {"Keep saves; cancel restores", "preview.keep_or_cancel", U"Сохранить или вернуть прежнее", U"保存するか、元に戻します"},
    {"15 s to keep; else restore", "preview.timeout", U"Автоотмена через 15 секунд", U"15秒以内に保存しないと元に戻ります"},
    {"Applies on next launch", "save.next_launch", U"Применится после перезапуска", U"次回起動時に適用"},
    {"Back; discard unapplied edits", "cancel.discard", U"Назад без сохранения", U"変更を適用せずに戻ります"},
    {"Mute: source keeps running", "audio.background.hint_mute", U"Игра продолжится без звука", U"無音でもゲームは進みます"},
    {"Play: sound while unfocused", "audio.background.hint_play", U"Звук останется при смене окна", U"他の画面を操作中も再生"},
    {"System default on next launch", "audio.output.hint_default", U"Системный выход при запуске", U"次回起動時に標準出力を使用"},
    {"Return to basic settings", "menu.return_to_basic", U"К основным настройкам", U"基本設定へ戻ります"},
    {"Match window; restart only", "display.aspect.hint_wide", U"По окну после перезапуска", U"ウィンドウに合わせる。再起動が必要"},
    {"Original 4:3; restart only", "display.aspect.hint_classic", U"Формат 4:3 после перезапуска", U"元の4:3。再起動が必要"},
    {"Larger image, scaled down", "display.render.hint_supersample", U"Уменьшение до нужного размера", U"大きく描画してから縮小"},
    {"Smaller image, scaled up", "display.render.hint_upscale", U"Увеличение до нужного размера", U"小さく描画してから拡大"},
    {"Matches the game view", "display.render.hint_target", U"По размеру области игры", U"ゲーム画面と同じ大きさ"},
    {"Language unavailable", "language.unavailable_hint", U"Выбор языка недоступен", U"言語を変更できません"},
    {"Language: next launch", "language.next_launch", U"Язык: после перезапуска", U"次回起動時に言語を変更"},
    {"Open Content packs first.", "walls.open_packs", U"Откройте пакеты ресурсов", U"追加データ設定を開く"},
    {"Wall textures: next launch", "walls.next_launch", U"Текстуры стен: при перезапуске", U"次回起動時に壁の絵柄を変更"},
    {"Soundtrack: next launch", "soundtrack.next_launch", U"Музыка: после перезапуска", U"次回起動時に曲を変更"},
    {"Soundtrack pack unavailable", "soundtrack.unavailable", U"Музыкальный пакет недоступен", U"追加曲を使用できません"},
    {"Open game settings first.", "menu.open_game", U"Откройте настройки игры", U"先にゲーム設定を開きます"},
    {"Open Display settings first.", "menu.open_display", U"Откройте настройки экрана", U"先に画面設定を開きます"},
    {"Open Audio settings first.", "soundtrack.open_audio", U"Откройте настройки звука", U"先に音声設定を開きます"},
    {"Wall textures unavailable", "walls.unavailable", U"Текстуры стен недоступны", U"追加画像を使用できません"},
    {"Russian package unavailable", "language.package_unavailable", U"Русский пакет недоступен", U"ロシア語データを使用できません"},
    {"Sets the window size", "display.resolution.window_hint", U"Задаёт размер окна", U"ウィンドウの大きさを変更"},
    {"Saved. Restart to apply.", "save.restart_done", U"Сохранено. Нужен перезапуск.", U"保存しました。再起動で適用"},
    {"Settings saved.", "save.done", U"Настройки сохранены.", U"設定を保存しました"},
    {"Not saved; reopen PC settings", "save.conflict", U"Не сохранено. Откройте заново", U"未保存。設定画面を開き直してください"},
    {"Focus lost: changes reverted", "preview.focus_reverted", U"Смена окна. Изменения отменены", U"他の画面に移動したため取消"},
    {"Time expired: changes reverted", "preview.time_reverted", U"Время вышло. Настройки прежние", U"時間切れのため取消"},
    {"Previous settings restored", "restore.done", U"Прежние настройки возвращены", U"以前の設定に戻しました"},
    {"Size also follows display DPI", "cursor.dpi", U"Размер с поправкой на DPI", U"画面のDPIにも合わせます"},
    {"Auto: window size and DPI", "cursor.auto_hint", U"Авто: размер окна и DPI", U"ウィンドウの大きさとDPIに合わせます"},
    {"Turn off fullscreen to resize", "display.resolution.fullscreen_hint", U"Выключите полный экран", U"サイズ変更はウィンドウで"},
    {"Borderless desktop fullscreen", "display.fullscreen.hint_borderless", U"Во весь экран без рамки", U"枠なしの全画面表示"},
    {"Windowed; size is adjustable", "display.fullscreen.hint_windowed", U"Размер окна можно менять", U"大きさを変えられるウィンドウ"},
    {"Output cap; game speed fixed", "display.fps.hint_capped", U"Скорость игры не меняется", U"ゲームの速さは変わりません"},
    {"No cap; game speed unchanged", "display.fps.hint_unlimited", U"Без лимита FPS. Темп прежний", U"表示上限なし。ゲームの速さは同じ"},
    {"Playback and output settings", "menu.audio_hint", U"Воспроизведение и вывод звука", U"音声の再生と出力"},
    {"Waiting for host...", "host.waiting", U"Ожидание ответа...", U"処理中…"},
};
static_assert([] {
    for (const auto &note : note_translations)
        if (note.source.size() > source_line_glyphs || note.default_text.size() > source_line_glyphs ||
            note.japanese_text.size() > source_line_glyphs)
            return false;
    return true;
}(), "Settings help must fit the source line and text canvas");

inline constexpr Message settings_labels[]{
    {"Controls","controls.title",U"Управление",U"操作設定"},
    {"Save bindings","controls.save",U"Сохранить назначения",U"キー設定を保存"},
    {"Back to basic","controls.basic",U"Назад",U"基本設定へ戻る"},
    {"Screen","menu.screen",U"Экран",U"画面設定"},
    {"Game","menu.game",U"Игра",U"ゲーム設定"},
    {"Output (restart): Default", "audio.output.default", U"Выход (рестарт): системный", U"出力（要再起動）: 標準"},
    {"Output (restart): Named", "audio.output.named", U"Выход (рестарт): выбранный", U"出力（要再起動）: 指定機器"},
    {"Audio settings", "menu.audio", U"Настройки звука", U"音声設定"},
    {"Background: Mute", "audio.background.mute", U"Фоновый звук: выкл.", U"非操作時: 無音"},
    {"Background: Play", "audio.background.play", U"Фоновый звук: вкл.", U"非操作時: 再生"},
    {"Content packs","packs.entry",U"Пакеты ресурсов", U"追加データ"},
    {"Use original textures","packs.texture_reset",U"Исходные текстуры", U"元の絵柄に戻す"},
    {"Use original soundtrack","packs.music_reset",U"Исходная музыка", U"元の曲に戻す"},
    {"Cursor size: Auto", "cursor.size.auto", U"Размер курсора: авто", U"カーソルの大きさ: 自動"},
    {"Desktop: Auto", "display.resolution.desktop_auto", U"Экран: авто", U"画面: 自動"},
    {"Fullscreen: ON", "display.fullscreen.on", U"Полный экран: вкл.", U"全画面: ON"},
    {"Fullscreen: OFF", "display.fullscreen.off", U"Полный экран: выкл.", U"全画面: OFF"},
    {"Present cap: Unlimited", "display.fps.unlimited", U"Лимит FPS: выкл.", U"表示上限: なし"},
    {"Retry restore", "action.retry_restore", U"Повторить восстановление", U"復元を再試行"},
    {"Keep / save changes", "action.keep", U"Сохранить изменения", U"変更を保存"},
    {"Preview for 15 s", "action.preview", U"Пробный режим на 15 с", U"15秒間試す"},
    {"Save for restart", "action.save_restart", U"Сохранить для перезапуска", U"保存して次回適用"},
    {"Back / retry restore", "action.back_retry", U"Назад / повторить отмену", U"元に戻して終了"},
    {"Cancel / restore", "action.cancel_restore", U"Отменить / восстановить", U"取消して元に戻す"},
    {"Back / cancel", "action.back_cancel", U"Назад / отмена", U"戻る／取消"},
    {"PC settings", "settings.entry", U"Настройки ПК", U"PC設定"},
    {"Quit to desktop", "settings.exit", U"Выйти на рабочий стол", U"ゲームを終了"},
    {"Quit without saving?", "settings.exit_confirm", U"Выйти без сохранения?", U"もう一度押すと終了"},
    {"PC SETTINGS", "settings.title", U"Настройки ПК", U"PC設定"},
};

using namespace std::string_view_literals;
inline constexpr std::array resolution_fields{"width"sv, "height"sv};
inline constexpr std::array percent_fields{"percent"sv};
inline constexpr std::array render_fields{"percent"sv, "pending"sv};
inline constexpr std::array pending_fields{"pending"sv};
inline constexpr std::array fps_fields{"fps"sv};
inline constexpr std::array seconds_fields{"seconds"sv};
inline constexpr std::array value_fields{"value"sv};

inline std::optional<at1::pc_settings_text::Fields> text_fields(std::string_view key) {
    using at1::pc_settings_text::Fields;
    if(key=="controls.page")return Fields(value_fields);
    if (key == "display.resolution" || key == "display.resolution.desktop") return Fields(resolution_fields);
    if (key == "display.render.supersample" || key == "display.render.upscale" ||
        key == "display.render.output") return Fields(render_fields);
    if (key == "display.aspect.wide" || key == "display.aspect.classic" ||
        key == "language.japanese" || key == "language.russian" || key == "language.no_package" ||
        key == "walls.original" || key == "walls.installed" ||
        key == "soundtrack.original" || key == "soundtrack.installed" || key == "packs.texture_choose" || key == "packs.music_choose") return Fields(pending_fields);
    if (key == "display.fps.cap") return Fields(fps_fields);
    if (key == "cursor.size.percent") return Fields(percent_fields);
    if (key == "preview.countdown") return Fields(seconds_fields);
    for (const auto &message : note_translations) if (message.key == key) return Fields{};
    for (const auto &message : settings_labels) if (message.key == key) return Fields{};
    return std::nullopt;
}


enum class Locale { source, russian, japanese };
inline std::u32string ascii(std::string_view text) {
    std::u32string out;
    for(const unsigned char c:text)out.push_back(c>=32&&c<127?char32_t(c):U'?');
    return out;
}

// The host and the localized row have different budgets. Keep whole SDL
// names at both boundaries. Only the display copy ever gets an ellipsis.
static_assert(View::KeyRow{}.keys.size()==2*source_line_glyphs+1);
inline std::size_t key_prefix(std::string_view keys,std::size_t limit) {
    if(keys.size()<=limit)return keys.size();
    if(limit<4)return 0;
    const auto end=keys.rfind(", ",limit-4);
    return end==keys.npos?0:end;
}
inline std::string key_preview(std::string_view keys,std::size_t limit) {
    const auto end=key_prefix(keys,limit);
    if(end==keys.size())return std::string(keys);
    if(!end)return std::string(std::min<std::size_t>(limit,3),'.');
    return std::string(keys.substr(0,end))+" ...";
}
inline std::u32string_view key_action_name(unsigned action, Locale locale) {
    constexpr std::array<std::u32string_view,24> names{U"Up",U"Down",U"Left",U"Right",U"LS Up",U"LS Down",U"LS Left",U"LS Right",U"RS Up",U"RS Down",U"RS Left",U"RS Right",U"Jump/Back",U"Talk/OK",U"Square",U"Game menu",U"L1",U"R1",U"L2",U"Area map",U"L3",U"R3",U"Start",U"Select"};
    constexpr std::array<std::u32string_view,24> ru{U"Вверх",U"Вниз",U"Влево",U"Вправо",U"ЛС вверх",U"ЛС вниз",U"ЛС влево",U"ЛС вправо",U"ПС вверх",U"ПС вниз",U"ПС влево",U"ПС вправо",U"Прыжок/назад",U"Действие/ОК",U"Квадрат",U"Меню игры",U"L1",U"R1",U"L2",U"Карта",U"L3",U"R3",U"Start",U"Select"};
    constexpr std::array<std::u32string_view,24> jp{U"上",U"下",U"左",U"右",U"左スティック上",U"左スティック下",U"左スティック左",U"左スティック右",U"右スティック上",U"右スティック下",U"右スティック左",U"右スティック右",U"ジャンプ/戻る",U"話す/決定",U"□",U"メニュー",U"L1",U"R1",U"L2",U"マップ",U"L3",U"R3",U"Start",U"Select"};
    if(action>=names.size())return {};
    return locale==Locale::source?names[action]:locale==Locale::japanese?jp[action]:ru[action];
}
// Status, capture and preview instructions retain the footer. The complete
// list is a separate two-line layout input, never a longer source caption.
inline std::u32string key_details(const Page &page, bool pixel_overflow=false) {
    const auto &v=page.view;
    if(v.section!=Section::controls || page.selected>=v.key_rows.size() || page.waiting ||
       v.key_capture || !v.note.empty() || v.preview || v.recovery)return {};
    const auto &binding=v.key_rows[page.selected];
    const auto keys=bounded(binding.keys);
    const auto name=key_action_name(binding.action,v.japanese?Locale::japanese:Locale::russian);
    if(!pixel_overflow && keys.size()+name.size()+4<=source_line_glyphs)return {};
    return ascii(keys);
}

inline std::string_view heading_key(const View &v) {
    switch(v.section) {
    case Section::controls:return "controls.title";
    case Section::packs:return "packs.entry";
    case Section::display:return "menu.screen";
    case Section::audio:return "menu.audio";
    case Section::game:return "menu.game";
    default:return "settings.title";
    }
}
inline std::string_view status_key(::at1::settings::StatusCode code) {
    using Code=::at1::settings::StatusCode;
    switch(code) {
    case Code::preview:return "preview.keep_or_cancel";
    case Code::restored:return "restore.done";
    case Code::saved:return "save.done";
    case Code::saved_restart:return "save.restart_done";
    case Code::focus_reverted:return "preview.focus_reverted";
    case Code::timeout_reverted:return "preview.time_reverted";
    case Code::save_conflict:return "save.conflict";
    case Code::capture:return "controls.capture";
    case Code::binding_cancelled:return "controls.cancelled";
    case Code::binding_saved:return "controls.saved";
    case Code::binding_reserved:return "controls.reserved";
    case Code::binding_unsaved:return "controls.unsaved";
    case Code::picker_error:return "packs.picker_error";
    case Code::invalid_pack:return "packs.invalid";
    case Code::open_audio:return "soundtrack.open_audio";
    case Code::open_game:return "menu.open_game";
    case Code::open_display:return "menu.open_display";
    case Code::unavailable_soundtrack:return "soundtrack.unavailable";
    case Code::open_packs:return "walls.open_packs";
    case Code::unavailable_walls:return "walls.unavailable";
    case Code::unavailable_language:return "language.unavailable_hint";
    case Code::unavailable_russian:return "language.package_unavailable";
    default:return {};
    }
}
inline std::string_view context_key(const Page &page) {
    const auto &v=page.view;
    const auto &p=page.controls;
    const auto selected=page.selected;
    if(selected>=p.count)return {};
    if(selected==p.count-1 && !v.key_capture)return back_action(v).hint;
    if(v.recovery)return "recovery.failed";
    if(v.preview)return "preview.keep_or_cancel";
    switch(p.actions[selected]) {
    case Command::display:return "menu.screen_hint";
    case Command::advanced:return "menu.game_hint";
    case Command::resolution:return v.fullscreen?"display.resolution.fullscreen_hint":"display.resolution.window_hint";
    case Command::fullscreen:return v.fullscreen?"display.fullscreen.hint_borderless":"display.fullscreen.hint_windowed";
    case Command::render_percent:return v.render_percent>100?"display.render.hint_supersample":v.render_percent<100?"display.render.hint_upscale":"display.render.hint_target";
    case Command::fps:return v.fps?"display.fps.hint_capped":"display.fps.hint_unlimited";
    case Command::audio:return "menu.audio_hint";
    case Command::controls: case Command::key_edit:return v.key_capture?"controls.capture":"controls.edit_hint";
    case Command::key_page:return "controls.page_hint";
    case Command::key_save:return "controls.save_hint";
    case Command::packs:return "packs.entry_hint";
    case Command::choose_textures:return v.texture_pack_pending?"packs.texture_pending":v.texture_pack_set?"packs.texture_saved":"packs.texture_hint";
    case Command::clear_textures:return "packs.texture_original";
    case Command::choose_music:return v.music_pack_pending?"packs.music_pending":v.music_pack_set?"packs.music_saved":"packs.music_hint";
    case Command::clear_music:return "packs.music_original";
    case Command::wall_textures:return "walls.next_launch";
    case Command::aspect:return v.next_widescreen?"display.aspect.hint_wide":"display.aspect.hint_classic";
    case Command::language:return !v.language_managed?"language.unavailable_hint":(v.next_russian||v.russian_available)?"language.next_launch":"language.package_unavailable";
    case Command::cursor:return v.cursor?"cursor.dpi":"cursor.auto_hint";
    case Command::audio_output:return v.audio_output_default?"audio.output.hint_default":std::string_view{};
    case Command::background_audio:return v.audio_background==1?"audio.background.hint_mute":"audio.background.hint_play";
    case Command::soundtrack:return "soundtrack.next_launch";
    case Command::apply:return v.save_for_restart?"save.next_launch":"preview.timeout";
    default:return {};
    }
}
inline bool visible_audio_output_label(const Page &page) {
    return !page.waiting && page.view.note.empty() && page.selected<page.controls.count &&
        page.controls.actions[page.selected]==Command::audio_output && !page.view.audio_output_default &&
        context_key(page).empty();
}
inline bool caption(unsigned index,const Page &page,std::u32string &out,Locale locale,
                    const at1::pc_settings_text::Catalog *catalog=nullptr) {
    const auto &v=page.view;
    const auto &p=page.controls;
    out.clear();
    const bool row=index>=1&&index<=row_count;
    const auto pick=[&](std::u32string_view source,std::u32string_view ru,std::u32string_view jp) {
        return locale==Locale::source?source:locale==Locale::japanese?jp:ru;
    };
    const auto emit=[&](std::string_view key,std::u32string text,
                        std::initializer_list<std::u32string_view> values={}) {
        if(locale!=Locale::source&&catalog)
            if(auto translated=catalog->format(key,text,values,source_line_glyphs-out.size(),row)) {
                out+=*translated;return true;
            }
        out+=text;return true;
    };
    const auto label=[&](std::string_view key) {
        const Message *m=nullptr;
        for(const auto &candidate:settings_labels)if(candidate.key==key){m=&candidate;break;}
        if(!m)for(const auto &candidate:note_translations)if(candidate.key==key){m=&candidate;break;}
        if(!m)return false;
        return emit(key,locale==Locale::source?ascii(m->source):std::u32string(locale==Locale::japanese?m->japanese_text:m->default_text));
    };
    if(index==row_count+3) {
        if(!page.exit_available)return false;
        out=U"  ";
        return label(page.exit_armed?"settings.exit_confirm":"settings.exit");
    }
    if(index==0)return label(heading_key(v));
    if(index==row_count+1) {
        using Code=::at1::settings::StatusCode;
        if(page.waiting)return label("host.waiting");
        if(v.note.code==Code::preview&&v.preview_seconds>=0&&v.preview_seconds<=15) {
            const auto number=ascii(std::to_string(v.preview_seconds));
            return emit("preview.countdown",std::u32string(pick(U"Revert in ",U"До отмены: ",U"あと"))+number+
                std::u32string(pick(U" s: keep / cancel",U" с. Сохранить?",U"秒で元に戻ります")),{number});
        }
        if(v.note.code==Code::diagnostic) {out=ascii(v.note.detail.substr(0,source_line_glyphs));return true;}
        if(const auto key=status_key(v.note.code);!key.empty())return label(key);
        if(const auto key=context_key(page);!key.empty())return label(key);
        if(visible_audio_output_label(page)) {
            const auto &device=v.audio_output_label;
            if(device.index)
                out=ascii("#"+std::to_string(device.index)+"/"+std::to_string(device.count)+": ");
            else
                out=pick(U"Missing: ",U"Недоступно: ",U"使用不可: ");
            const auto end=std::find(device.name.begin(),device.name.end(),U'\0');
            out.append(device.name.begin(),end);
            if(out.size()>source_line_glyphs) {
                out.resize(source_line_glyphs-3);
                out+=U"...";
            }
        }
        return true;
    }
    if(index==row_count+2) {out=U"  ";return label("settings.entry");}
    if(!row)return false;
    const unsigned i=index-1;
    if(i>=p.count)return true;
    out=page.selected==i?U"> ":U"  ";
    if(i==p.count-1)return label(back_action(v).label);
    const auto pending=[&](std::string_view key,std::u32string_view source,std::u32string_view ru,std::u32string_view jp,bool changed) {
        const std::u32string_view suffix=changed?U" *":U"";
        return emit(key,std::u32string(pick(source,ru,jp))+std::u32string(suffix),{suffix});
    };
    switch(p.actions[i]) {
    case Command::display:return label("menu.screen");
    case Command::audio:return label("menu.audio");
    case Command::advanced:return label("menu.game");
    case Command::controls:return label("controls.title");
    case Command::packs:return label("packs.entry");
    case Command::resolution: {
        if(v.fullscreen&&(v.desktop_width<=0||v.desktop_height<=0))return label("display.resolution.desktop_auto");
        const auto w=ascii(std::to_string(v.fullscreen?v.desktop_width:v.width));
        const auto h=ascii(std::to_string(v.fullscreen?v.desktop_height:v.height));
        return emit(v.fullscreen?"display.resolution.desktop":"display.resolution",
            std::u32string(v.fullscreen?pick(U"Desktop: ",U"Экран: ",U"画面: "):pick(U"Resolution: ",U"Разрешение: ",U"解像度: "))+w+U" x "+h,{w,h});
    }
    case Command::fullscreen:return label(v.fullscreen?"display.fullscreen.on":"display.fullscreen.off");
    case Command::fps: {
        if(!v.fps)return label("display.fps.unlimited");
        const auto number=ascii(std::to_string(v.fps));
        return emit("display.fps.cap",std::u32string(pick(U"Present cap: ",U"Лимит FPS: ",U"表示上限: "))+number+
            std::u32string(locale==Locale::russian?U"":U" FPS"),{number});
    }
    case Command::render_percent: {
        const auto number=ascii(std::to_string(v.render_percent));
        auto text=std::u32string(pick(U"Render: ",U"Масштаб рендера: ",U"描画サイズ: "))+number+U"%";
        if(locale==Locale::source)text+=v.render_percent>100?U" (SS target)":v.render_percent<100?U" (upscale)":U" (output)";
        return emit(v.render_percent>100?"display.render.supersample":v.render_percent<100?"display.render.upscale":"display.render.output",std::move(text),{number,U""});
    }
    case Command::aspect:return v.next_widescreen?
        pending("display.aspect.wide",U"Aspect: Match window",U"Формат: по окну",U"画面比率: ウィンドウに合わせる",v.aspect_pending):
        pending("display.aspect.classic",U"Aspect: 4:3 (classic)",U"Формат: 4:3 (классика)",U"画面比率: 4:3（原寸比）",v.aspect_pending);
    case Command::language:
        if(!v.language_managed)return pending("language.no_package",U"Language: unavailable",U"Язык: недоступен",U"言語: 変更不可",v.language_pending);
        return v.next_russian?
            pending("language.russian",U"Language: Russian",U"Язык: русский",U"言語: ロシア語",v.language_pending):
            pending("language.japanese",U"Language: Japanese",U"Язык: японский",U"言語: 日本語",v.language_pending);
    case Command::cursor: {
        if(!v.cursor)return label("cursor.size.auto");
        const auto number=ascii(std::to_string(v.cursor));
        return emit("cursor.size.percent",std::u32string(pick(U"Cursor size: ",U"Размер курсора: ",U"カーソルの大きさ: "))+number+U"%",{number});
    }
    case Command::audio_output:return label(v.audio_output_default?"audio.output.default":"audio.output.named");
    case Command::background_audio:return label(v.audio_background==1?"audio.background.mute":"audio.background.play");
    case Command::soundtrack:return v.next_installed_soundtrack?
        pending("soundtrack.installed",U"Soundtrack: Installed",U"Музыка: из пакета",U"曲: 追加データ",v.soundtrack_pending):
        pending("soundtrack.original",U"Soundtrack: Original",U"Музыка: оригинальная",U"曲: オリジナル",v.soundtrack_pending);
    case Command::choose_textures:return pending("packs.texture_choose",U"Choose textures...",U"Выбрать текстуры...",U"画像を選択…",v.texture_pack_pending);
    case Command::clear_textures:return label("packs.texture_reset");
    case Command::choose_music:return pending("packs.music_choose",U"Choose soundtrack...",U"Выбрать музыку...",U"曲を選択…",v.music_pack_pending);
    case Command::clear_music:return label("packs.music_reset");
    case Command::wall_textures:return v.next_installed_walls?
        pending("walls.installed",U"Wall textures: Installed",U"Стены: из пакета",U"壁の絵柄: 追加データ",v.walls_pending):
        pending("walls.original",U"Wall textures: Original",U"Стены: оригинальные",U"壁の絵柄: オリジナル",v.walls_pending);
    case Command::key_edit: {
        if(i>=v.key_rows.size())return false;
        const auto &binding=v.key_rows[i];
        const auto name=key_action_name(binding.action,locale);
        if(name.empty())return false;
        out+=name;
        out+=U": ";
        out+=ascii(key_preview(bounded(binding.keys),source_line_glyphs-out.size()));
        return true;
    }
    case Command::key_page: {
        auto value=ascii(std::to_string(v.controls_page+1)+" / 6");
        if(v.controls_parts>1)
            value+=ascii(" ("+std::to_string(v.controls_part+1)+"/"+std::to_string(v.controls_parts)+")");
        return emit("controls.page",std::u32string(pick(U"Keys page: ",U"Кнопки: ",U"キーページ: "))+value,{value});
    }
    case Command::key_save:return label("controls.save");
    case Command::apply:return label(v.recovery?"action.retry_restore":v.preview?"action.keep":v.save_for_restart?"action.save_restart":"action.preview");
    default:return false;
    }
}
inline Page build(const View &view,unsigned selected,bool waiting=false,bool root=false,
                  const at1::pc_settings_text::Catalog *catalog=nullptr,
                  bool exit_available=false,bool exit_armed=false) {
    Page page{view,selected,waiting,root,{},{},{},{},{}};
    // A previous edit's confirmation must not obscure the newly selected
    // action's bindings. Errors and active capture still own the footer.
    if(view.section==Section::controls && selected!=view.binding_status_row &&
       (view.note.code==settings::StatusCode::binding_saved || view.note.code==settings::StatusCode::binding_cancelled))
        page.view.note.clear();
    page.exit_available=root && exit_available;
    page.exit_armed=page.exit_available && exit_armed;
    const auto line=[&](unsigned index,std::u32string &out) {
        if(!caption(index,page,out,view.japanese?Locale::japanese:Locale::russian,catalog))
            throw std::runtime_error("invalid PC settings display model");
    };
    line(row_count+2,page.entry);
    if(page.exit_available)line(row_count+3,page.exit);
    if(!root) {
        line(0,page.title);
        for(unsigned i=0;i<row_count;++i)line(i+1,page.rows[i]);
        line(row_count+1,page.note);
    }
    return page;
}
inline const std::u32string &line(const Page &page,unsigned index) {
    if(index==0)return page.title;
    if(index==row_count+1)return page.note;
    if(index==row_count+2)return page.entry;
    if(index==row_count+3)return page.exit;
    return page.rows.at(index-1);
}
// Apply, Keep and Retry can occupy the same row with the same command ID.
// Check the transaction and page identity even before another draw is ready.
inline bool same_control_scope(const View &a,const View &b) {
    return a.section==b.section && a.packs_available==b.packs_available &&
        a.controls_page==b.controls_page && a.controls_part==b.controls_part &&
        a.controls_parts==b.controls_parts && a.key_capture==b.key_capture &&
        (a.section!=Section::controls || a.key_rows==b.key_rows) &&
        a.walls_available==b.walls_available && a.soundtrack_available==b.soundtrack_available &&
        a.fullscreen==b.fullscreen && a.preview==b.preview && a.recovery==b.recovery &&
        a.unchanged==b.unchanged && a.save_for_restart==b.save_for_restart;
}
// Focus is painted by the native chrome; row layout discards the two focus
// prefix characters. Moving that marker does not change a shown row's action
// or value. Help/status are independent of the retained row targets too.
inline bool same_controls(const Page &left,const Page &right) {
    if(left.root!=right.root)return false;
    if(left.root)return left.entry==right.entry && left.exit_available==right.exit_available &&
        left.exit_armed==right.exit_armed && left.exit==right.exit;
    if(!same_control_scope(left.view,right.view) || left.controls!=right.controls)return false;
    const auto body=[](std::u32string_view row){return row.substr(std::min(std::size_t(2),row.size()));};
    return std::equal(left.rows.begin(),left.rows.end(),right.rows.begin(),
        [&](const auto &x,const auto &y){return body(x)==body(y);});
}
inline bool localized_line(unsigned index,const Page &page,std::u32string &out,
                           const at1::pc_settings_text::Catalog *catalog,bool japanese) {
    return caption(index,page,out,japanese?Locale::japanese:Locale::russian,catalog);
}
inline bool russian_line(unsigned index,const Page &page,std::u32string &out,
                         const at1::pc_settings_text::Catalog *catalog=nullptr) {
    return localized_line(index,page,out,catalog,false);
}
}
