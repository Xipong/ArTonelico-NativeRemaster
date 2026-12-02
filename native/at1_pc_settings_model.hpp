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
// Value 34 was the retired PC volume command; never reinterpret it on restore.
enum class Command : std::uint32_t {
    begin, resolution, fullscreen, fps, cursor, render_percent, apply, cancel, advanced, basic, present_mode, frame_latency, audio_mode, audio, background_audio, audio_buffer, audio_output, display, aspect, language, wall_textures, soundtrack, controls, key_edit, key_page, key_save, controls_back, packs, packs_back, choose_textures, clear_textures, choose_music, clear_music, audio_levels, interpolation_hz=35
};
struct HostView {
    bool available = false, preview = false, recovery = false;
    // These compare the draft to the last kept selection, not to the boot raster.
    bool save_for_restart = false, unchanged = false;
    int width = 0, height = 0, fps = 60, cursor = 100;
    // Actual fullscreen drawable, not the saved windowed restore size.
    int desktop_width = 0, desktop_height = 0;
    int render_percent = 100, interpolation_hz = 0;
    bool next_widescreen = false, aspect_pending = false;
    bool language_managed = false, next_russian = false, language_pending = false, russian_available = false;
    // Display locale is a cold-start property, not the pending Language choice.
    bool japanese = false;
    bool walls_available = false, next_installed_walls = false, walls_pending = false;
    bool packs=false, packs_available=false, texture_pack_set=false, music_pack_set=false, texture_pack_pending=false, music_pack_pending=false;
    bool soundtrack_available = false, next_installed_soundtrack = false, soundtrack_pending = false;
    bool fullscreen = false;
    bool advanced = false, audio = false, audio_levels = false, controls = false, key_capture = false;
    unsigned controls_page = 0;
    std::array<std::array<char,61>,4> key_rows{};
    int present_mode = 0, frame_latency = 0;
    int audio_mode = -1; // 0 adaptive, 1 direct, -1 unknown
    int audio_background = -1, audio_buffer = 1024;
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
// Keep the existing host transport's name/layout; this alias adds no ABI layer.
using View=::ps2::at1_system_menu::HostView;
inline constexpr unsigned row_count=7,source_line_glyphs=30;
struct Page {
    std::array<std::string,row_count> rows;
    std::string note;
};
template<std::size_t N> inline std::string bounded(const std::array<char,N> &text) {
    return {text.begin(),std::find(text.begin(),text.end(),'\0')};
}
// Both the footer and every Back input use this decision. Traversing the
// page tree must not cancel the transaction that owns an unapplied draft.
struct BackAction {
    ::ps2::at1_system_menu::Command command;
    const char *label, *hint;
};
inline constexpr BackAction back_action(const View &view) {
    using ::ps2::at1_system_menu::Command;
    if(view.recovery)return {Command::cancel,"Back / retry restore","Retry restore; back on success"};
    if(view.preview)return {Command::cancel,"Cancel / restore","Restore previous settings"};
    if(view.controls)return {Command::controls_back,"Back to display","Return to display settings"};
    if(view.packs)return {Command::packs_back,"Back to display","Return to display settings"};
    if(view.audio_levels)return {Command::audio,"Back to audio","Return to Audio settings"};
    if(view.advanced&&!view.audio)return {Command::display,"Back to display","Return to display settings"};
    if(view.advanced||view.audio)return {Command::basic,"Back to basic","Return to basic settings"};
    return {Command::cancel,"Back / cancel","Back; discard unapplied edits"};
}
// These are explanations of the requested values, not a claim that a surface
// supports a mode or that a queued restart-only change is already active.
inline std::string context_note(const View &view,unsigned selected) {
    if(selected==6 && !view.key_capture)return back_action(view).hint;
    if(view.controls)return view.key_capture?"Press a key; Esc cancels":selected==4?"Left/right: next key page":selected==5?"Retry saving bindings":"Select a binding to change";
    if(view.recovery)return "Restore failed: retry restore";
    if(view.preview)return "Keep saves; cancel restores";
    if(view.packs&&selected<5) {
        if(selected==0)return view.texture_pack_pending?"Texture change: next launch":view.texture_pack_set?"Custom texture folder saved":"Choose a texture pack folder";
        if(selected==1)return "Use original textures";
        if(selected==2)return view.music_pack_pending?"Music change: next launch":view.music_pack_set?"Custom music manifest saved":"Choose a V3 music manifest";
        if(selected==3)return "Use original soundtrack";
        return view.walls_available?"Wall textures: next launch":"Return to display settings";
    }
    if(selected==5)return view.save_for_restart?"Applies on next launch":
                          view.unchanged?"Edit a setting first":"15 s to keep; else restore";
    if(view.audio_levels) {
        if(selected==0)return "Buffer: smaller may underrun";
        if(selected==1)return view.soundtrack_available?"Soundtrack: next launch":"Return to basic settings";
        if(selected==2)return view.audio_mode==1?"Direct: no stretch, may gap":"Adaptive: smooth slowdowns";
        if(selected==3)return view.audio_background==1?"Mute: source keeps running":"Play: sound while unfocused";
        return "Return to Audio settings";
    }
    if(view.advanced&&view.audio) {
        if(selected==0)return view.next_widescreen?"Match window; restart only":"Original 4:3; restart only";
        if(selected==1) {
            if(view.render_percent>100)return "Larger image, scaled down";
            if(view.render_percent<100)return "Smaller image, scaled up";
            return "Matches the game view";
        }
        if(selected==2)return "Cursor, present mode and queue";
        if(selected==3)return !view.language_managed?"Language unavailable":
                              (view.next_russian||view.russian_available)?"Language: next launch":"Russian package unavailable";
        if(selected==4)return view.packs_available?"Choose external graphics/music":"Return to basic settings";
    } else if(view.audio) {
        if(selected==0)return "Return to basic settings";
        if(selected==1)return view.audio_mode==1?"Direct: no stretch, may gap":"Adaptive: smooth slowdowns";
        if(selected==2)return view.audio_background==1?"Mute: source keeps running":"Play: sound while unfocused";
        if(selected==3)return view.audio_output_default?"System default on next launch":bounded(view.audio_output_name);
        if(selected==4)return "Buffer and soundtrack";
    } else if(view.advanced) {
        if(selected==0)return view.cursor?"Size also follows display DPI":"Auto: window size and DPI";
        if(selected==1)return "Where motion data is available";
        if(selected==2) {
            constexpr const char *modes[]{"Auto: choose a supported mode","FIFO: wait for display sync",
                "Mailbox: keep the latest frame","Immediate: tearing possible","Relaxed: late frames may tear"};
            return view.present_mode>=0&&view.present_mode<5?modes[view.present_mode]:"Unknown mode; review settings";
        }
        if(selected==3)return view.frame_latency?"Lower may reduce input delay":"Auto: backend queue depth";
        if(selected==4)return "Return to display settings";
    } else {
        if(selected==0)return view.fullscreen?"Turn off fullscreen to resize":"Sets the window size";
        if(selected==1)return view.fullscreen?"Borderless desktop fullscreen":"Windowed; size is adjustable";
        if(selected==2)return view.fps?"Output cap; game speed fixed":"No cap; game speed unchanged";
        if(selected==3)return "Display and language";
        if(selected==4)return "Playback and output settings";
    }
    return {};
}
inline Page build(const View &view,unsigned selected,bool waiting=false) {
    Page page;
    std::array<std::array<char, 128>, 7> rows{};
    if (!view.fullscreen)
        std::snprintf(rows[0].data(), 128, "Resolution: %d x %d", view.width, view.height);
    else if (view.desktop_width > 0 && view.desktop_height > 0)
        std::snprintf(rows[0].data(), 128, "Desktop: %d x %d", view.desktop_width, view.desktop_height);
    else std::snprintf(rows[0].data(), 128, "Desktop: Auto");
    std::snprintf(rows[1].data(), 128, "Fullscreen: %s", view.fullscreen ? "ON" : "OFF");
    if(view.fps)std::snprintf(rows[2].data(),128,"Present cap: %d FPS",view.fps);
    else std::snprintf(rows[2].data(),128,"Present cap: Unlimited");
    std::snprintf(rows[3].data(), 128, "Game & display settings");
    std::snprintf(rows[4].data(), 128, "Audio settings");
    if(view.advanced) {
        if(view.cursor)std::snprintf(rows[0].data(),128,"Cursor size: %d%%",view.cursor);
        else std::snprintf(rows[0].data(),128,"Cursor size: Auto");
        if(view.interpolation_hz)std::snprintf(rows[1].data(),128,"Interpolation: %d Hz",view.interpolation_hz);
        else std::snprintf(rows[1].data(),128,"Interpolation: OFF");
        constexpr const char* modes[]{"Auto","FIFO","Mailbox","Immediate","Relaxed"};
        const auto mode=view.present_mode;
        std::snprintf(rows[2].data(),128,"Mode: %s",mode>=0&&mode<5?modes[mode]:"INVALID");
        if(view.frame_latency)std::snprintf(rows[3].data(),128,"Queue: %d frames",view.frame_latency);
        else std::snprintf(rows[3].data(),128,"Queue: Auto");
        std::snprintf(rows[4].data(),128,"Controls");
    }
    if(view.audio) {
        std::snprintf(rows[0].data(),128,"Basic settings");
        std::snprintf(rows[1].data(),128,"Audio: %s",view.audio_mode==0?"Adaptive":view.audio_mode==1?"Direct":"Unknown");
        std::snprintf(rows[2].data(),128,"Background: %s",view.audio_background==1?"Mute":"Play");
        std::snprintf(rows[3].data(),128,"Output (restart): %s",view.audio_output_default?"Default":"Named");
        std::snprintf(rows[4].data(),128,"More audio settings");
        if(view.audio_levels) {
            rows[3]=rows[2];rows[2]=rows[1];
            std::snprintf(rows[0].data(),128,"Buffer (restart): %d",view.audio_buffer);
            std::snprintf(rows[1].data(),128,"Basic settings");
            if(view.soundtrack_available)std::snprintf(rows[1].data(),128,"Soundtrack: %s%s",view.next_installed_soundtrack?"Installed":"Original",view.soundtrack_pending?" *":"");
            std::snprintf(rows[4].data(),128,"Audio settings");
        }
    }
    if(view.advanced&&view.audio) {
        std::snprintf(rows[0].data(),128,"Aspect: %s%s",view.next_widescreen?"Match window":"4:3 (classic)",view.aspect_pending?" *":"");
        std::snprintf(rows[1].data(),128,"Render: %d%% (%s)",view.render_percent,
            view.render_percent>100?"SS target":view.render_percent<100?"upscale":"output");
        std::snprintf(rows[2].data(),128,"Advanced display");
        std::snprintf(rows[3].data(),128,"Language: %s%s",
            !view.language_managed?"unavailable":view.next_russian?"Russian opening":"Japanese",
            view.language_pending?" *":"");
        std::snprintf(rows[4].data(),128,"%s",view.packs_available?"Content packs":"Basic settings");
    }
    if(view.packs) {
        std::snprintf(rows[0].data(),128,"Choose textures...%s",view.texture_pack_pending?" *":"");
        std::snprintf(rows[1].data(),128,"Use original textures");
        std::snprintf(rows[2].data(),128,"Choose soundtrack...%s",view.music_pack_pending?" *":"");
        std::snprintf(rows[3].data(),128,"Use original soundtrack");
        if(view.walls_available)
            std::snprintf(rows[4].data(),128,"Wall textures: %s%s",view.next_installed_walls?"Installed":"Original",
                          view.walls_pending?" *":"");
        else std::snprintf(rows[4].data(),128,"Game & display settings");
    }
    std::snprintf(rows[5].data(),128,"%s",view.recovery?"Retry restore":view.preview?"Keep / save changes":
        view.save_for_restart?"Save for restart":view.unchanged?"No changes to save":"Preview for 15 s");
    std::snprintf(rows[6].data(),128,"%s",back_action(view).label);
    if(view.controls) {
        for(unsigned i=0;i<4;++i)std::snprintf(rows[i].data(),128,"%s",bounded(view.key_rows[i]).c_str());
        std::snprintf(rows[4].data(),128,"Keys page: %u / 6",view.controls_page+1);
        std::snprintf(rows[5].data(),128,"Save bindings");
    }
    for(unsigned i=0;i<rows.size();++i) {
        std::array<char,128> line{};
        std::snprintf(line.data(),line.size(),"%c %.124s",selected==i?'>':' ',rows[i].data());
        page.rows[i]=line.data();
    }
    std::string note=bounded(view.note);
    // Preserve host errors, persistence results and the live auto-revert
    // countdown. Selection help must never turn a failed operation into success.
    // The guest widget truncates at 30 glyphs before native localization. Match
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
    {"Open More audio settings.","audio.levels.open",U"Откройте другие настройки", U"詳細な音声設定を開きます"},
    {"Buffer and soundtrack","audio.levels.hint",U"Буфер и музыка", U"バッファと曲の設定"},
    {"Return to Audio settings","audio.levels.back",U"Назад к настройкам звука", U"音声設定へ戻ります"},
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
    {"Edit a setting first", "save.edit_first", U"Сначала измените настройку", U"先に設定を変更してください"},
    {"Back; discard unapplied edits", "cancel.discard", U"Назад без применения правок", U"変更を適用せずに戻ります"},
    {"Mute: source keeps running", "audio.background.hint_mute", U"Без звука, игра не на паузе", U"無音でもゲームは進みます"},
    {"Play: sound while unfocused", "audio.background.hint_play", U"Звук и в фоновом режиме", U"他の画面を操作中も再生"},
    {"Buffer: smaller may underrun", "audio.buffer.hint", U"Меньше буфер: риск прерываний", U"小さくすると音が途切れやすくなります"},
    {"Direct: no stretch, may gap", "audio.mode.hint_direct", U"Без растяжения, возможны паузы", U"時間補正なし。音が途切れることがあります"},
    {"Adaptive: smooth slowdowns", "audio.mode.hint_adaptive", U"Сглаживание замедлений", U"処理が遅い時の音を補正"},
    {"System default on next launch", "audio.output.hint_default", U"Системный выход при запуске", U"次回起動時に標準出力を使用"},
    {"Device name is shortened", "audio.output.hint_name", U"Имя устройства сокращено", U"機器名を一部省略"},
    {"Return to display settings", "menu.return_to_display", U"К параметрам изображения", U"画面設定へ戻ります"},
    {"Return to basic settings", "menu.return_to_basic", U"К основным настройкам", U"基本設定へ戻ります"},
    {"Match window; restart only", "display.aspect.hint_wide", U"По окну; перезапуск", U"ウィンドウに合わせる。再起動が必要"},
    {"Original 4:3; restart only", "display.aspect.hint_classic", U"Исходное 4:3; перезапуск", U"元の4:3。再起動が必要"},
    {"Larger image, scaled down", "display.render.hint_supersample", U"Кадр крупнее, затем уменьшение", U"大きく描画してから縮小"},
    {"Smaller image, scaled up", "display.render.hint_upscale", U"Кадр мельче, затем увеличение", U"小さく描画してから拡大"},
    {"Matches the game view", "display.render.hint_target", U"По размеру области игры", U"ゲーム画面と同じ大きさ"},
    {"Cursor, present mode and queue", "menu.advanced_hint", U"Курсор, режим и очередь", U"カーソルと画面出力の設定"},
    {"Aspect and render target", "display.aspect_and_render", U"Формат и масштаб рендера", U"画面比率と描画サイズ"},
    {"Display and language", "menu.game_display_hint", U"Настройки экрана и языка", U"画面と言語の設定"},
    {"Language unavailable", "language.unavailable_hint", U"Выбор языка недоступен", U"言語を変更できません"},
    {"Open game and display first.", "language.open_display", U"Откройте настройки игры", U"ゲームと画面の設定を先に開きます"},
    {"Language: next launch", "language.next_launch", U"Язык меняется при запуске", U"次回起動時に言語を変更"},
    {"Where motion data is available", "display.interpolation.hint", U"Где есть данные о движении", U"動きデータがある場面のみ"},
    {"Open Content packs first.", "walls.open_packs", U"Откройте пакеты ресурсов", U"追加データ設定を開く"},
    {"Wall textures: next launch", "walls.next_launch", U"Стены меняются при запуске", U"次回起動時に壁の絵柄を変更"},
    {"Soundtrack: next launch", "soundtrack.next_launch", U"Музыка меняется при запуске", U"次回起動時に曲を変更"},
    {"Soundtrack pack unavailable", "soundtrack.unavailable", U"Музыкальный пакет недоступен", U"追加曲を使用できません"},
    {"Open Audio settings first.", "soundtrack.open_audio", U"Откройте настройки звука", U"先に音声設定を開きます"},
    {"Wall textures unavailable", "walls.unavailable", U"Текстуры стен недоступны", U"追加画像を使用できません"},
    {"Open Advanced display first.", "walls.open_advanced", U"Откройте расширенные настройки", U"先に画面の詳細設定を開きます"},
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
    {"Picture detail; needs restart", "display.detail_hint", U"Четкость; после перезапуска", U"描画の細かさ。再起動が必要"},
    {"Auto: choose a supported mode", "display.mode.hint_auto", U"Авто: доступный режим вывода", U"使用できる出力方式を自動選択"},
    {"FIFO: wait for display sync", "display.mode.hint_fifo", U"FIFO: синхронизация с экраном", U"画面と同期します"},
    {"Mailbox: keep the latest frame", "display.mode.hint_mailbox", U"Mailbox: самый свежий кадр", U"最新の画像を表示"},
    {"Immediate: tearing possible", "display.mode.hint_immediate", U"Immediate: возможны разрывы", U"同期なし。画像がずれる場合あり"},
    {"Relaxed: late frames may tear", "display.mode.hint_relaxed", U"Relaxed: риск разрывов", U"遅い時は画像がずれる場合あり"},
    {"Unknown mode; review settings", "display.mode.hint_unknown", U"Неизвестный режим вывода", U"出力方式を確認してください"},
    {"Lower may reduce input delay", "display.queue.hint_lower", U"Меньше: короче задержка ввода", U"少ないほど操作の遅れを軽減"},
    {"Auto: backend queue depth", "display.queue.hint_auto", U"Авто: глубина очереди вывода", U"出力側の標準値を使用"},
    {"Turn off fullscreen to resize", "display.resolution.fullscreen_hint", U"Выключите полный экран", U"サイズ変更はウィンドウで"},
    {"Client size; aspect preserved", "display.resolution.client_hint", U"Размер окна; без искажений", U"ウィンドウの大きさ。比率は維持"},
    {"Borderless desktop fullscreen", "display.fullscreen.hint_borderless", U"Полный экран без рамки окна", U"枠なしの全画面表示"},
    {"Windowed; size is adjustable", "display.fullscreen.hint_windowed", U"Размер окна можно менять", U"大きさを変えられるウィンドウ"},
    {"Output cap; game speed fixed", "display.fps.hint_capped", U"Скорость игры не меняется", U"ゲームの速さは変わりません"},
    {"No cap; game speed unchanged", "display.fps.hint_unlimited", U"Вывод без лимита; темп прежний", U"表示上限なし。ゲームの速さは同じ"},
    {"Cursor, detail, mode and queue", "menu.cursor_detail_hint", U"Курсор, четкость, вывод кадров", U"カーソル、描画、画面出力の設定"},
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
    {"Output (restart): Default", "audio.output.default", U"Выход (рестарт): системный", U"出力（要再起動）: 標準"},
    {"Output (restart): Named", "audio.output.named", U"Выход (рестарт): выбранный", U"出力（要再起動）: 指定機器"},
    {"More audio settings","audio.levels",U"Другие настройки звука", U"音声の詳細設定"},
    {"Back to audio", "menu.back_to_audio", U"Назад к звуку", U"音声設定へ戻る"},
    {"Audio settings", "menu.audio", U"Настройки звука", U"音声設定"},
    {"Background: Mute", "audio.background.mute", U"В фоне: без звука", U"非操作時: 無音"},
    {"Background: Play", "audio.background.play", U"В фоне: со звуком", U"非操作時: 再生"},
    {"Audio: Adaptive", "audio.mode.adaptive", U"Звук: адаптивный", U"音声方式: 自動補正"},
    {"Audio: Direct", "audio.mode.direct", U"Звук: прямой", U"音声方式: 補正なし"},
    {"Audio: Unknown", "audio.mode.unknown", U"Звук: неизвестно", U"音声方式: 不明"},
    {"Content packs","packs.entry",U"Пакеты ресурсов", U"追加データ"},
    {"Use original textures","packs.texture_reset",U"Исходные текстуры", U"元の絵柄に戻す"},
    {"Use original soundtrack","packs.music_reset",U"Исходная музыка", U"元の曲に戻す"},
    {"Game & display settings", "menu.game_display", U"Настройки игры и экрана", U"ゲームと画面の設定"},
    {"Advanced display", "menu.advanced_display", U"Расширенные параметры", U"画面の詳細設定"},
    {"Basic settings", "menu.basic", U"Основные настройки", U"基本設定"},
    {"Cursor size: Auto", "cursor.size.auto", U"Размер курсора: авто", U"カーソルの大きさ: 自動"},
    {"Mode: Auto", "display.mode.auto", U"Вывод: авто", U"画面出力: 自動"},
    {"Mode: FIFO", "display.mode.fifo", U"Вывод: FIFO", U"画面出力: FIFO"},
    {"Mode: Mailbox", "display.mode.mailbox", U"Вывод: Mailbox", U"画面出力: Mailbox"},
    {"Mode: Immediate", "display.mode.immediate", U"Вывод: Immediate", U"画面出力: Immediate"},
    {"Mode: Relaxed", "display.mode.relaxed", U"Вывод: Relaxed", U"画面出力: Relaxed"},
    {"Mode: INVALID", "display.mode.invalid", U"Вывод: INVALID", U"画面出力: 無効"},
    {"Interpolation: OFF", "display.interpolation.off", U"Интерполяция: выкл.", U"動き補間: オフ"},
    {"Queue: Auto", "display.queue.auto", U"Очередь: авто", U"待ち画像数: 自動"},
    {"Desktop: Auto", "display.resolution.desktop_auto", U"Экран: авто", U"画面: 自動"},
    {"Fullscreen: ON", "display.fullscreen.on", U"Полный экран: вкл.", U"全画面: ON"},
    {"Fullscreen: OFF", "display.fullscreen.off", U"Полный экран: выкл.", U"全画面: OFF"},
    {"Present cap: Unlimited", "display.fps.unlimited", U"Лимит вывода: без лимита", U"表示上限: なし"},
    {"Retry restore", "action.retry_restore", U"Повторить восстановление", U"復元を再試行"},
    {"Keep / save changes", "action.keep", U"Сохранить изменения", U"変更を保存"},
    {"Keep changes", "action.keep", U"Сохранить изменения", U"変更を保存"},
    {"Preview for 15 s", "action.preview", U"Проверить на 15 секунд", U"15秒間試す"},
    {"Save for restart", "action.save_restart", U"Сохранить для перезапуска", U"保存して次回適用"},
    {"No changes to save", "action.unchanged", U"Нет изменений", U"変更なし"},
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
inline constexpr std::array hz_fields{"hz"sv};
inline constexpr std::array frames_fields{"frames"sv};
inline constexpr std::array seconds_fields{"seconds"sv};
inline constexpr std::array value_fields{"value"sv};

inline std::optional<at1::pc_settings_text::Fields> text_fields(std::string_view key) {
    using at1::pc_settings_text::Fields;
    if(key=="controls.page")return Fields(value_fields);
    if(key=="controls.title"||key=="controls.save"||key=="controls.back"||key=="controls.basic")return Fields{};
    if (key == "display.resolution" || key == "display.resolution.desktop") return Fields(resolution_fields);
    if (key == "display.render.supersample" || key == "display.render.upscale" ||
        key == "display.render.output") return Fields(render_fields);
    if (key == "display.aspect.wide" || key == "display.aspect.classic" ||
        key == "language.japanese" || key == "language.russian" || key == "language.no_package" ||
        key == "walls.original" || key == "walls.installed" ||
        key == "soundtrack.original" || key == "soundtrack.installed" || key == "packs.texture_choose" || key == "packs.music_choose") return Fields(pending_fields);
    if (key == "display.fps.cap") return Fields(fps_fields);
    if (key == "display.interpolation.hz") return Fields(hz_fields);
    if (key == "audio.buffer.frames" || key == "display.queue.frames") return Fields(frames_fields);
    if (key == "cursor.size.percent") return Fields(percent_fields);
    if (key == "preview.countdown") return Fields(seconds_fields);
    if (key == "display.mode.value" || key == "display.queue.value")
        return Fields(value_fields);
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
    if (index == 0)
        return source == "PC SETTINGS" && append("settings.title", U"Настройки ПК", U"PC設定");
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

    if(body=="Back to basic")return append("controls.basic",U"Назад к основным",U"基本設定へ戻る");
    if(body=="Controls")return append("controls.title",U"Управление",U"操作設定");
    if(body=="Save bindings")return append("controls.save",U"Сохранить кнопки",U"キー設定を保存");
    if(body=="Back to display")return append("controls.back",U"Назад к экрану",U"画面設定へ戻る");
    if(body.starts_with("Keys page: "))return append("controls.page",U"Кнопки: "+ascii(body.substr(11)),U"キーページ: "+ascii(body.substr(11)),{ascii(body.substr(11))});
    // Action labels are bounded host identifiers; SDL key names remain physical
    // keyboard labels, not strings interpreted as resource/control syntax.
    constexpr std::array<std::string_view,24> names{"Up","Down","Left","Right","LS Up","LS Down","LS Left","LS Right","RS Up","RS Down","RS Left","RS Right","Jump/Back","Talk/OK","Square","Game menu","L1","R1","L2","Area map","L3","R3","Start","Select"};
    constexpr std::array<std::u32string_view,24> ru{U"Вверх",U"Вниз",U"Влево",U"Вправо",U"ЛС вверх",U"ЛС вниз",U"ЛС влево",U"ЛС вправо",U"ПС вверх",U"ПС вниз",U"ПС влево",U"ПС вправо",U"Прыжок/назад",U"Действие/ОК",U"Квадрат",U"Меню игры",U"L1",U"R1",U"L2",U"Карта",U"L3",U"R3",U"Start",U"Select"};
    constexpr std::array<std::u32string_view,24> jp{U"上",U"下",U"左",U"右",U"左スティック上",U"左スティック下",U"左スティック左",U"左スティック右",U"右スティック上",U"右スティック下",U"右スティック左",U"右スティック右",U"ジャンプ/戻る",U"話す/決定",U"□",U"メニュー",U"L1",U"R1",U"L2",U"マップ",U"L3",U"R3",U"Start",U"Select"};
    for(unsigned i=0;i<names.size();++i)if(body.starts_with(std::string(names[i])+": ")) {
        out+=japanese?jp[i]:ru[i];out+=U": ";out+=ascii(body.substr(names[i].size()+2));return true;
    }
    const auto value = [&](std::string_view prefix, std::string_view key, std::u32string_view label, std::u32string_view jp_label) {
        if (!body.starts_with(prefix)) return false;
        const auto translated = ascii(body.substr(prefix.size()));
        return append(key, std::u32string(label) + translated, std::u32string(jp_label) + translated, {translated});
    };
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
        std::string_view key;
        std::u32string_view label, jp_label;
        if (kind == "(SS target)") { key = "display.render.supersample"; label = U" (суперсэмпл.)"; jp_label = U"（縮小表示）"; }
        else if (kind == "(upscale)") { key = "display.render.upscale"; label = U" (апскейл)"; jp_label = U"（拡大表示）"; }
        else if (kind == "(output)") { key = "display.render.output"; label = U" (вывод)"; jp_label = U"（等倍）"; }
        else return false;
        const auto original = ascii(number);
        const auto magnitude = ascii(number.substr(0, number.size() - 1));
        return append(key, U"Рендер: " + original + std::u32string(label) + std::u32string(pending),
                      U"描画サイズ: " + original + std::u32string(jp_label) + std::u32string(pending),
                      {magnitude, pending});
    }
    const bool desktop = body.starts_with("Desktop: ");
    const auto resolution_prefix = desktop ? "Desktop: "sv : "Resolution: "sv;
    if (index == 1 && body.starts_with(resolution_prefix)) {
        const auto resolution = body.substr(resolution_prefix.size());
        const auto split = resolution.find(" x ");
        const auto fallback = (desktop ? U"Экран: " : U"Разрешение: ") + ascii(resolution);
        const auto jp_label = (desktop ? U"画面: " : U"解像度: ") + ascii(resolution);
        if (split == resolution.npos) { out += japanese ? jp_label : fallback; return true; }
        return append(desktop ? "display.resolution.desktop" : "display.resolution", fallback, jp_label,
                      {ascii(resolution.substr(0, split)), ascii(resolution.substr(split + 3))});
    }
    if (index == 3 && body.size() > 17 && body.starts_with("Present cap: ") && body.ends_with(" FPS")) {
        const auto fps = ascii(body.substr(13, body.size() - 17));
        return append("display.fps.cap", U"Лимит вывода: " + fps + U" FPS", U"表示上限: " + fps + U" FPS", {fps});
    }
    constexpr auto interpolation_prefix = "Interpolation: "sv, interpolation_units = " Hz"sv;
    if (body.starts_with(interpolation_prefix) && body.ends_with(interpolation_units) &&
        body.size() > interpolation_prefix.size() + interpolation_units.size()) {
        const auto hz = ascii(body.substr(interpolation_prefix.size(), body.size()-interpolation_prefix.size()-interpolation_units.size()));
        return append("display.interpolation.hz", U"Интерполяция: " + hz + U" Гц", U"動き補間: " + hz + U" Hz", {hz});
    }
    constexpr auto queue_prefix = "Queue: "sv, queue_units = " frames"sv;
    if (body.starts_with(queue_prefix) && body.ends_with(queue_units) && body.size() > queue_prefix.size() + queue_units.size()) {
        const auto frames = ascii(body.substr(queue_prefix.size(), body.size() - queue_prefix.size() - queue_units.size()));
        return append("display.queue.frames", U"Очередь: " + frames + U" кадр.", U"待ち画像数: " + frames + U"枚", {frames});
    }
    constexpr auto cursor_prefix = "Cursor size: "sv;
    const auto cursor_value = [&](std::string_view prefix, std::string_view key, std::u32string_view label, std::u32string_view jp_label) {
        if (!body.starts_with(prefix)) return false;
        const auto suffix = body.substr(prefix.size());
        const auto original = ascii(suffix);
        const auto percent = ascii(suffix.ends_with('%') ? suffix.substr(0, suffix.size() - 1) : suffix);
        return append(key, std::u32string(label) + original, std::u32string(jp_label) + original, {percent});
    };
    return cursor_value(cursor_prefix, "cursor.size.percent", U"Размер курсора: ", U"カーソルの大きさ: ") ||
           value("Buffer (restart): ", "audio.buffer.frames", U"Буфер (перезапуск): ", U"バッファ（要再起動）: ") ||
           value("Mode: ", "display.mode.value", U"Вывод: ", U"画面出力: ") ||
           value("Queue: ", "display.queue.value", U"Очередь: ", U"待ち画像数: ");
}
inline bool russian_line(unsigned index, std::string_view source, std::u32string &out,
                         const at1::pc_settings_text::Catalog *catalog = nullptr) {
    return localized_line(index, source, out, catalog, false);
}
}
