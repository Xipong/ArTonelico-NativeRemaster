#pragma once
// Pure model for the native PC settings page. No guest memory, CPU, graphics or
// host transaction calls; strings can also feed a separate native UI renderer.
#include "at1_pc_settings_text.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>
#include <string>
#include <string_view>

namespace ps2::at1_system_menu {
enum class Section { main, display, game, audio, controls, packs };
enum class Command : std::uint32_t {
    begin, resolution, fullscreen, fps, cursor, render_percent, apply, cancel,
    advanced, basic, audio, background_audio, audio_output, display, aspect,
    language, wall_textures, soundtrack, controls, key_edit, key_page, key_save,
    controls_back, packs, packs_back, choose_textures, clear_textures, choose_music,
    clear_music, finish
};
struct HostView {
    bool available = false, preview = false, recovery = false;
    // These compare the draft to the last kept selection, not to the boot raster.
    bool save_for_restart = false, unchanged = false;
    int width = 0, height = 0, fps = 60, cursor = 100;
    // Actual fullscreen drawable, not the saved windowed restore size.
    int desktop_width = 0, desktop_height = 0;
    int render_percent = 100;
    bool next_widescreen = false, aspect_pending = false;
    bool language_managed = false, next_russian = false, language_pending = false, russian_available = false;
    // Display locale is a cold-start property, not the pending Language choice.
    bool japanese = false;
    bool walls_available = false, next_installed_walls = false, walls_pending = false;
    bool packs_available=false, texture_pack_set=false, music_pack_set=false, texture_pack_pending=false, music_pack_pending=false;
    bool soundtrack_available = false, next_installed_soundtrack = false, soundtrack_pending = false;
    bool fullscreen = false;
    Section section = Section::main;
    bool key_capture = false;
    unsigned controls_page = 0;
    std::array<std::array<char,61>,4> key_rows{};
    int audio_background = -1;
    bool audio_output_default=true;
    std::array<char,31> audio_output_name{}; // printable ASCII preview, exact UTF-8 stays host-owned
    // Active game aspect, independent of the next-boot request above. The
    // PC child composes wide columns and keeps the affine for glyph shape.
    bool widescreen = false;
    // Host status protocol is printable ASCII; only the native page text
    // compositor translates and shapes it for the active language.
    // Native display is bounded to 30 glyphs; longer diagnostics are truncated.
    std::array<char, 96> note{};
};
}

namespace at1::pc_settings {
using ::ps2::at1_system_menu::Section;
using View=::ps2::at1_system_menu::HostView;
inline constexpr unsigned row_count=7,source_line_glyphs=30;
struct Page {
    std::array<std::string,row_count> rows;
    std::string note;
};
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
struct BackAction { Command command; const char *label, *hint; };
inline constexpr BackAction back_action(const View &v) {
    if(v.recovery)return {Command::cancel,"Back / retry restore","Retry restore; back on success"};
    if(v.preview)return {Command::cancel,"Cancel / restore","Restore previous settings"};
    if(v.section == Section::controls)return {Command::controls_back,"Back to basic","Return to basic settings"};
    if(v.section == Section::packs)return {Command::packs_back,"Back to basic","Return to basic settings"};
    if(v.section != Section::main)return {Command::basic,"Back to basic","Return to basic settings"};
    return {Command::cancel,"Back / cancel","Back; discard unapplied edits"};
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
inline constexpr const char *heading(const View &v) {
    return v.section == Section::controls?"Controls":v.section == Section::packs?"Content packs":v.section == Section::display?"Screen":
           v.section == Section::audio?"Audio settings":v.section == Section::game?"Game":"PC SETTINGS";
}
inline std::string context_note(const View &v,unsigned selected) {
    const auto p=layout(v);
    if(selected>=p.count)return {};
    if(selected==p.count-1 && !v.key_capture)return back_action(v).hint;
    if(v.recovery)return "Restore failed: retry restore";
    if(v.preview)return "Keep saves; cancel restores";
    switch(p.actions[selected]) {
    case Command::display:return "Resolution, scale and motion";
    case Command::advanced:return "Aspect, language and cursor";
    case Command::resolution:return v.fullscreen?"Turn off fullscreen to resize":"Sets the window size";
    case Command::fullscreen:return v.fullscreen?"Borderless desktop fullscreen":"Windowed; size is adjustable";
    case Command::render_percent:return v.render_percent>100?"Larger image, scaled down":v.render_percent<100?"Smaller image, scaled up":"Matches the game view";
    case Command::fps:return v.fps?"Output cap; game speed fixed":"No cap; game speed unchanged";
    case Command::audio:return "Playback and output settings";
    case Command::controls: case Command::key_edit:return v.key_capture?"Press a key; Esc cancels":"Select a binding to change";
    case Command::key_page:return "Left/right: next key page";
    case Command::key_save:return "Retry saving bindings";
    case Command::packs:return "Choose external graphics/music";
    case Command::choose_textures:return v.texture_pack_pending?"Texture change: next launch":v.texture_pack_set?"Custom texture folder saved":"Choose a texture pack folder";
    case Command::clear_textures:return "Use original textures";
    case Command::choose_music:return v.music_pack_pending?"Music change: next launch":v.music_pack_set?"Custom music manifest saved":"Choose a V3 music manifest";
    case Command::clear_music:return "Use original soundtrack";
    case Command::wall_textures:return "Wall textures: next launch";
    case Command::aspect:return v.next_widescreen?"Match window; restart only":"Original 4:3; restart only";
    case Command::language:return !v.language_managed?"Language unavailable":(v.next_russian||v.russian_available)?"Language: next launch":"Russian package unavailable";
    case Command::cursor:return v.cursor?"Size also follows display DPI":"Auto: window size and DPI";
    case Command::audio_output:return v.audio_output_default?"System default on next launch":bounded(v.audio_output_name);
    case Command::background_audio:return v.audio_background==1?"Mute: source keeps running":"Play: sound while unfocused";
    case Command::soundtrack:return "Soundtrack: next launch";
    case Command::apply:return v.save_for_restart?"Applies on next launch":"15 s to keep; else restore";
    default:return {};
    }
}
inline Page build(const View &view,unsigned selected,bool waiting=false) {
    Page page;
    const auto p=layout(view);
    for(unsigned i=0;i<p.count;++i) {
        std::array<char,128> row{};
        const auto label=[&](const char *v){std::snprintf(row.data(),row.size(),"%s",v);};
        const auto fmt=[&](const char *v,auto... args){std::snprintf(row.data(),row.size(),v,args...);};
        if(i==p.count-1)label(back_action(view).label);
        else switch(p.actions[i]) {
        case Command::display:label("Screen");break;
        case Command::audio:label("Audio settings");break;
        case Command::advanced:label("Game");break;
        case Command::controls:label("Controls");break;
        case Command::packs:label("Content packs");break;
        case Command::resolution:
            if(!view.fullscreen)fmt("Resolution: %d x %d",view.width,view.height);
            else if(view.desktop_width>0&&view.desktop_height>0)fmt("Desktop: %d x %d",view.desktop_width,view.desktop_height);
            else label("Desktop: Auto");
            break;
        case Command::fullscreen:fmt("Fullscreen: %s",view.fullscreen?"ON":"OFF");break;
        case Command::fps:if(view.fps)fmt("Present cap: %d FPS",view.fps);else label("Present cap: Unlimited");break;
        case Command::render_percent:fmt("Render: %d%% (%s)",view.render_percent,view.render_percent>100?"SS target":view.render_percent<100?"upscale":"output");break;
        case Command::aspect:fmt("Aspect: %s%s",view.next_widescreen?"Match window":"4:3 (classic)",view.aspect_pending?" *":"");break;
        case Command::language:fmt("Language: %s%s",!view.language_managed?"unavailable":view.next_russian?"Russian opening":"Japanese",view.language_pending?" *":"");break;
        case Command::cursor:if(view.cursor)fmt("Cursor size: %d%%",view.cursor);else label("Cursor size: Auto");break;
        case Command::audio_output:fmt("Output (restart): %s",view.audio_output_default?"Default":"Named");break;
        case Command::background_audio:fmt("Background: %s",view.audio_background==1?"Mute":"Play");break;
        case Command::soundtrack:fmt("Soundtrack: %s%s",view.next_installed_soundtrack?"Installed":"Original",view.soundtrack_pending?" *":"");break;
        case Command::choose_textures:fmt("Choose textures...%s",view.texture_pack_pending?" *":"");break;
        case Command::clear_textures:label("Use original textures");break;
        case Command::choose_music:fmt("Choose soundtrack...%s",view.music_pack_pending?" *":"");break;
        case Command::clear_music:label("Use original soundtrack");break;
        case Command::wall_textures:fmt("Wall textures: %s%s",view.next_installed_walls?"Installed":"Original",view.walls_pending?" *":"");break;
        case Command::key_edit:label(bounded(view.key_rows[i]).c_str());break;
        case Command::key_page:fmt("Keys page: %u / 6",view.controls_page+1);break;
        case Command::key_save:label("Save bindings");break;
        case Command::apply:label(view.recovery?"Retry restore":view.preview?"Keep / save changes":view.save_for_restart?"Save for restart":"Preview for 15 s");break;
        default:break;
        }
        page.rows[i]=(selected==i?"> ":"  ")+std::string(row.data());
    }
    std::string note=bounded(view.note);
    // Preserve host errors, persistence results and the live auto-revert
    // countdown. Selection help must never turn a failed operation into success.
    // The panel truncates at 30 glyphs before localization. Match
    // complete host outcomes here; never shorten an unknown restoration error.
    if(note=="Focus lost; previous settings restored.")note="Focus lost: changes reverted";
    else if(note=="Preview timed out; previous settings restored.")note="Time expired: changes reverted";
    else if(note=="Previous settings restored; edit again.")note="Previous settings restored";
    else if(note=="Not saved: player settings changed externally; reopen the menu")note="Not saved; reopen PC settings";
    if(note.empty())note=context_note(view,selected);
    page.note=waiting?"Waiting for host...":note;
    return page;
}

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
    {"Retry saving bindings","controls.save_hint",U"Повторить сохранение кнопок", U"キー設定を再保存"},
    {"Select a binding to change","controls.edit_hint",U"Выберите кнопку для замены", U"変更するキーを選択"},
    {"Binding cancelled","controls.cancelled",U"Назначение отменено", U"キーの変更を取消"},
    {"Binding saved","controls.saved",U"Кнопка сохранена", U"キー設定を保存しました"},
    {"Reserved key; try another","controls.reserved",U"Занято: нажмите другую кнопку", U"使用済みです。別のキーを選択"},
    {"Not saved: session only","controls.unsaved",U"Не сохранено: только до выхода", U"未保存。終了まで有効"},

    {"Retry restore; back on success", "recovery.retry_then_back", U"Восстановить, затем назад", U"元に戻してから前へ"},
    {"Restore failed: retry restore", "recovery.failed", U"Сбой отмены: повторите возврат", U"復元できません。再試行"},
    {"Restore previous settings", "restore.previous", U"Вернуть прежние настройки", U"以前の設定に戻します"},
    {"Keep saves; cancel restores", "preview.keep_or_cancel", U"Сохранить или вернуть прежнее", U"保存するか、元に戻します"},
    {"15 s to keep; else restore", "preview.timeout", U"Сохраните за 15 с, иначе откат", U"15秒以内に保存しないと元に戻ります"},
    {"Applies on next launch", "save.next_launch", U"Применится при новом запуске", U"次回起動時に適用"},
    {"Back; discard unapplied edits", "cancel.discard", U"Назад без применения правок", U"変更を適用せずに戻ります"},
    {"Mute: source keeps running", "audio.background.hint_mute", U"Без звука, игра не на паузе", U"無音でもゲームは進みます"},
    {"Play: sound while unfocused", "audio.background.hint_play", U"Звук и в фоновом режиме", U"他の画面を操作中も再生"},
    {"System default on next launch", "audio.output.hint_default", U"Системный выход при запуске", U"次回起動時に標準出力を使用"},
    {"Return to basic settings", "menu.return_to_basic", U"К основным настройкам", U"基本設定へ戻ります"},
    {"Match window; restart only", "display.aspect.hint_wide", U"По окну; перезапуск", U"ウィンドウに合わせる。再起動が必要"},
    {"Original 4:3; restart only", "display.aspect.hint_classic", U"Исходное 4:3; перезапуск", U"元の4:3。再起動が必要"},
    {"Larger image, scaled down", "display.render.hint_supersample", U"Кадр крупнее, затем уменьшение", U"大きく描画してから縮小"},
    {"Smaller image, scaled up", "display.render.hint_upscale", U"Кадр мельче, затем увеличение", U"小さく描画してから拡大"},
    {"Matches the game view", "display.render.hint_target", U"По размеру области игры", U"ゲーム画面と同じ大きさ"},
    {"Language unavailable", "language.unavailable_hint", U"Выбор языка недоступен", U"言語を変更できません"},
    {"Language: next launch", "language.next_launch", U"Язык меняется при запуске", U"次回起動時に言語を変更"},
    {"Open Content packs first.", "walls.open_packs", U"Откройте пакеты ресурсов", U"追加データ設定を開く"},
    {"Wall textures: next launch", "walls.next_launch", U"Стены меняются при запуске", U"次回起動時に壁の絵柄を変更"},
    {"Soundtrack: next launch", "soundtrack.next_launch", U"Музыка меняется при запуске", U"次回起動時に曲を変更"},
    {"Soundtrack pack unavailable", "soundtrack.unavailable", U"Музыкальный пакет недоступен", U"追加曲を使用できません"},
    {"Open Audio settings first.", "soundtrack.open_audio", U"Откройте настройки звука", U"先に音声設定を開きます"},
    {"Wall textures unavailable", "walls.unavailable", U"Текстуры стен недоступны", U"追加画像を使用できません"},
    {"Russian package unavailable", "language.package_unavailable", U"Русский пакет недоступен", U"ロシア語データを使用できません"},
    {"Sets the window size", "display.resolution.window_hint", U"Задаёт размер окна", U"ウィンドウの大きさを変更"},
    {"Saved. Restart to apply.", "save.restart_done", U"Сохранено. Нужен перезапуск.", U"保存しました。再起動で適用"},
    {"Settings saved.", "save.done", U"Настройки сохранены.", U"設定を保存しました"},
    {"Not saved; reopen PC settings", "save.conflict", U"Не сохранено. Откройте заново", U"未保存。設定画面を開き直してください"},
    {"Focus lost: changes reverted", "preview.focus_reverted", U"Потеря фокуса: отменено", U"他の画面に移動したため取消"},
    {"Time expired: changes reverted", "preview.time_reverted", U"Время вышло: отменено", U"時間切れのため取消"},
    {"Previous settings restored", "restore.done", U"Прежние настройки возвращены", U"以前の設定に戻しました"},
    {"Size also follows display DPI", "cursor.dpi", U"Размер с поправкой на DPI", U"画面のDPIにも合わせます"},
    {"Auto: window size and DPI", "cursor.auto_hint", U"Авто: размер окна и DPI", U"ウィンドウの大きさとDPIに合わせます"},
    {"Turn off fullscreen to resize", "display.resolution.fullscreen_hint", U"Выключите полный экран", U"サイズ変更はウィンドウで"},
    {"Borderless desktop fullscreen", "display.fullscreen.hint_borderless", U"Полный экран без рамки окна", U"枠なしの全画面表示"},
    {"Windowed; size is adjustable", "display.fullscreen.hint_windowed", U"Размер окна можно менять", U"大きさを変えられるウィンドウ"},
    {"Output cap; game speed fixed", "display.fps.hint_capped", U"Скорость игры не меняется", U"ゲームの速さは変わりません"},
    {"No cap; game speed unchanged", "display.fps.hint_unlimited", U"Вывод без лимита; темп прежний", U"表示上限なし。ゲームの速さは同じ"},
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
    {"Screen","menu.screen",U"Экран",U"画面設定"},
    {"Game","menu.game",U"Игра",U"ゲーム設定"},
    {"Output (restart): Default", "audio.output.default", U"Выход (рестарт): системный", U"出力（要再起動）: 標準"},
    {"Output (restart): Named", "audio.output.named", U"Выход (рестарт): выбранный", U"出力（要再起動）: 指定機器"},
    {"Audio settings", "menu.audio", U"Настройки звука", U"音声設定"},
    {"Background: Mute", "audio.background.mute", U"В фоне: без звука", U"非操作時: 無音"},
    {"Background: Play", "audio.background.play", U"В фоне: со звуком", U"非操作時: 再生"},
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
    {"Preview for 15 s", "action.preview", U"Проверить на 15 секунд", U"15秒間試す"},
    {"Save for restart", "action.save_restart", U"Сохранить для перезапуска", U"保存して次回適用"},
    {"Back / retry restore", "action.back_retry", U"Назад / повторить отмену", U"元に戻して終了"},
    {"Cancel / restore", "action.cancel_restore", U"Отменить / восстановить", U"取消して元に戻す"},
    {"Back / cancel", "action.back_cancel", U"Назад / отмена", U"戻る／取消"},
    {"PC settings", "settings.entry", U"Настройки ПК", U"PC設定"},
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
    if(key=="controls.title"||key=="controls.save"||key=="controls.basic")return Fields{};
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

inline bool localized_line(unsigned index, std::string_view source, std::u32string &out,
                           const at1::pc_settings_text::Catalog *catalog, bool japanese) {
    const auto ascii = [](std::string_view s) { return std::u32string(s.begin(), s.end()); };
    out.clear();
    const auto append = [&](std::string_view key, std::u32string_view fallback,
                            std::u32string_view jp, std::initializer_list<std::u32string_view> values = {}) {
        // Title and status are plain lines. An editable value row must keep
        // the delimiter that gives the renderer its two-column alignment.
        if (catalog) {
            if (const auto translated = catalog->format(key, fallback, values,
                    source_line_glyphs - out.size(), index >= 1 && index <= 7)) {
                out += *translated;
                return true;
            }
        }
        out += japanese ? jp : fallback;
        return true;
    };
    if (index == 0) {
        if(source=="Controls")return append("controls.title",U"Управление",U"操作設定");
        for(const auto &label:settings_labels)
            if(source==label.source)return append(label.key,label.default_text,label.japanese_text);
        return false;
    }
    if (index == 8) {
        for (const auto &note : note_translations)
            if (source == note.source) return append(note.key, note.default_text, note.japanese_text);
        constexpr auto prefix = "Revert in "sv, suffix = " s: keep / cancel"sv;
        if (source.size() >= prefix.size() + suffix.size() && source.starts_with(prefix) && source.ends_with(suffix)) {
            const auto seconds = source.substr(prefix.size(), source.size() - prefix.size() - suffix.size());
            // Keep unrelated host diagnostics separate from countdown state.
            unsigned value = 0;
            if (seconds.empty() || seconds.size() > 2) return false;
            for (const char ch : seconds) {
                if (ch < '0' || ch > '9') return false;
                value = value * 10 + unsigned(ch - '0');
            }
            if (value > 15) return false;
            const auto number = ascii(seconds);
            return append("preview.countdown", U"До отмены: " + number + U" с. Сохранить?",
                          U"あと" + number + U"秒で元に戻ります", {number});
        }
        out = ascii(source);
        return true;
    }
    if (source.size() < 2 || (source[0] != ' ' && source[0] != '>') || source[1] != ' ') return false;
    const auto body = source.substr(2);
    out = ascii(source.substr(0, 2));
    if (index == 9) return body == "PC settings" && append("settings.entry", U"Настройки ПК", U"PC設定");
    for (const auto &label : settings_labels)
        if (body == label.source && body != "PC SETTINGS" && body != "PC settings")
            return append(label.key, label.default_text, label.japanese_text);

    if(body=="Back to basic")return append("controls.basic",U"Назад",U"基本設定へ戻る");
    if(body=="Controls")return append("controls.title",U"Управление",U"操作設定");
    if(body=="Save bindings")return append("controls.save",U"Сохранить кнопки",U"キー設定を保存");
    if(body.starts_with("Keys page: "))return append("controls.page",U"Кнопки: "+ascii(body.substr(11)),U"キーページ: "+ascii(body.substr(11)),{ascii(body.substr(11))});
    // Action labels are bounded host identifiers; SDL key names remain physical
    // keyboard labels, not strings interpreted as resource/control syntax.
    constexpr std::array<std::string_view,24> names{"Up","Down","Left","Right","LS Up","LS Down","LS Left","LS Right","RS Up","RS Down","RS Left","RS Right","Jump/Back","Talk/OK","Square","Game menu","L1","R1","L2","Area map","L3","R3","Start","Select"};
    constexpr std::array<std::u32string_view,24> ru{U"Вверх",U"Вниз",U"Влево",U"Вправо",U"ЛС вверх",U"ЛС вниз",U"ЛС влево",U"ЛС вправо",U"ПС вверх",U"ПС вниз",U"ПС влево",U"ПС вправо",U"Прыжок/назад",U"Действие/ОК",U"Квадрат",U"Меню игры",U"L1",U"R1",U"L2",U"Карта",U"L3",U"R3",U"Start",U"Select"};
    constexpr std::array<std::u32string_view,24> jp{U"上",U"下",U"左",U"右",U"左スティック上",U"左スティック下",U"左スティック左",U"左スティック右",U"右スティック上",U"右スティック下",U"右スティック左",U"右スティック右",U"ジャンプ/戻る",U"話す/決定",U"□",U"メニュー",U"L1",U"R1",U"L2",U"マップ",U"L3",U"R3",U"Start",U"Select"};
    for(unsigned i=0;i<names.size();++i)if(body.starts_with(std::string(names[i])+": ")) {
        out+=japanese?jp[i]:ru[i];out+=U": ";out+=ascii(body.substr(names[i].size()+2));return true;
    }
    const auto pending = body.ends_with(" *") ? U" *"sv : U""sv;
    const auto displayed = pending.empty() ? body : body.substr(0, body.size() - 2);
    const auto pending_label = [&](std::string_view key, std::u32string_view label, std::u32string_view jp_label) {
        return append(key, std::u32string(label) + std::u32string(pending), std::u32string(jp_label) + std::u32string(pending), {pending});
    };
    if (displayed == "Choose textures...") return pending_label("packs.texture_choose",U"Выбрать текстуры...",U"画像を選択…");
    if (displayed == "Choose soundtrack...") return pending_label("packs.music_choose",U"Выбрать музыку...",U"曲を選択…");
    if (displayed == "Soundtrack: Installed") return pending_label("soundtrack.installed", U"Музыка: установленная",U"曲: 追加データ");
    if (displayed == "Soundtrack: Original") return pending_label("soundtrack.original", U"Музыка: оригинальная",U"曲: オリジナル");
    if (displayed == "Wall textures: Installed") return pending_label("walls.installed", U"Стены: установленные",U"壁の絵柄: 追加データ");
    if (displayed == "Wall textures: Original") return pending_label("walls.original", U"Стены: оригинальные",U"壁の絵柄: オリジナル");
    if (displayed == "Language: Japanese") return pending_label("language.japanese", U"Язык: японский",U"言語: 日本語");
    if (displayed == "Language: Russian opening") return pending_label("language.russian", U"Язык: русский пролог",U"言語: ロシア語（序章）");
    if (displayed == "Language: unavailable") return pending_label("language.no_package", U"Язык: недоступен",U"言語: 変更不可");
    if (displayed == "Aspect: Match window") return pending_label("display.aspect.wide", U"Формат: по окну",U"画面比率: ウィンドウに合わせる");
    if (displayed == "Aspect: 4:3 (classic)") return pending_label("display.aspect.classic", U"Формат: 4:3 (классика)",U"画面比率: 4:3（原寸比）");
    if (displayed.starts_with("Render: ")) {
        const auto render = displayed.substr(8);
        const auto space = render.find(' ');
        if (space == render.npos || !space) return false;
        const auto kind = render.substr(space + 1);
        const auto number = render.substr(0, space);
        // Preserve the editable keys without putting a second rendering glossary in each value.
        std::string_view key;
        if (kind == "(SS target)") key = "display.render.supersample";
        else if (kind == "(upscale)") key = "display.render.upscale";
        else if (kind == "(output)") key = "display.render.output";
        else return false;
        const auto original = ascii(number);
        const auto magnitude = ascii(number.substr(0, number.size() - 1));
        return append(key, U"Масштаб рендера: " + original + std::u32string(pending),
                      U"描画サイズ: " + original + std::u32string(pending),
                      {magnitude, pending});
    }
    const bool desktop = body.starts_with("Desktop: ");
    const auto resolution_prefix = desktop ? "Desktop: "sv : "Resolution: "sv;
    if (body.starts_with(resolution_prefix)) {
        const auto resolution = body.substr(resolution_prefix.size());
        const auto split = resolution.find(" x ");
        const auto fallback = (desktop ? U"Экран: " : U"Разрешение: ") + ascii(resolution);
        const auto jp_label = (desktop ? U"画面: " : U"解像度: ") + ascii(resolution);
        if (split == resolution.npos) { out += japanese ? jp_label : fallback; return true; }
        return append(desktop ? "display.resolution.desktop" : "display.resolution", fallback, jp_label,
                      {ascii(resolution.substr(0, split)), ascii(resolution.substr(split + 3))});
    }
    if (body.size() > 17 && body.starts_with("Present cap: ") && body.ends_with(" FPS")) {
        const auto fps = ascii(body.substr(13, body.size() - 17));
        return append("display.fps.cap", U"Лимит FPS: " + fps, U"表示上限: " + fps + U" FPS", {fps});
    }
    constexpr auto prefix = "Cursor size: "sv;
    if (!body.starts_with(prefix) || !body.ends_with('%')) return false;
    const auto percent = ascii(body.substr(prefix.size(), body.size() - prefix.size() - 1));
    return append("cursor.size.percent", U"Размер курсора: " + percent + U"%",
                  U"カーソルの大きさ: " + percent + U"%", {percent});
}
inline bool russian_line(unsigned index, std::string_view source, std::u32string &out,
                         const at1::pc_settings_text::Catalog *catalog = nullptr) {
    return localized_line(index, source, out, catalog, false);
}
}
