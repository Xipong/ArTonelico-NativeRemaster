#pragma once
// Pure model for the native PC settings page. No guest memory, CPU, graphics or
// host transaction calls; strings can also feed a separate native UI renderer.
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <string_view>

namespace ps2::at1_system_menu {
struct HostView {
    bool available = false, preview = false, recovery = false;
    // These compare the draft to the last kept selection, not to the boot raster.
    bool save_for_restart = false, unchanged = false;
    int width = 0, height = 0, fps = 60, cursor = 100, scale = 1;
    int render_percent = 0;
    bool next_widescreen = false, aspect_pending = false, render_pending = false;
    bool fullscreen = false;
    bool advanced = false, audio = false;
    int present_mode = 0, frame_latency = 0;
    int audio_mode = -1; // 0 adaptive, 1 direct, -1 unknown
    int audio_background = -1, audio_buffer = 1024;
    bool audio_output_default=true;
    std::array<char,31> audio_output_name{}; // printable ASCII preview, exact UTF-8 stays host-owned
    // Active game aspect, independent of the next-boot request above. The
    // PC child composes wide columns and keeps the affine for glyph shape.
    bool widescreen = false;
    // Host status protocol is printable ASCII. The page lowers it to verified
    // original fullwidth bank-0 glyph pairs; raw ASCII is native control syntax.
    // UTF-8/Russian needs an authenticated translated-font lifetime, not a cast.
    // Native display is bounded to 30 glyphs; longer diagnostics are truncated.
    std::array<char, 96> note{};
    // The host opts in only after its private bundled faces are available.
    // The runtime-only/legacy presentation route keeps its original child.
    bool output_page = false;
    bool operator==(const HostView &) const = default;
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
// These are explanations of the requested values, not a claim that a surface
// supports a mode or that a queued restart-only change is already active.
inline std::string context_note(const View &view,unsigned selected) {
    if(view.recovery)return selected==6?"Retry restore; back on success":"Restore failed: retry restore";
    if(view.preview)return selected==6?"Restore previous settings":"Keep saves; cancel restores";
    if(selected==5)return view.save_for_restart?"Applies on next launch":
                          view.unchanged?"Edit a setting first":"15 s to keep; else restore";
    if(selected==6)return "Back; discard unapplied edits";
    if(view.advanced&&view.audio) {
        if(selected==0)return view.next_widescreen?"Partial 16:9; restart only":"Original 4:3; restart only";
        if(selected==1) {
            if(!view.render_percent)return "Choose % to replace legacy";
            if(view.render_percent>100)return "Supersample target; restart";
            return "Target vs fit; restart";
        }
        if(selected==2)return "Cursor, present mode and queue";
        if(selected==3)return "Playback and output settings";
        if(selected==4)return "Return to basic settings";
    } else if(view.audio) {
        if(selected==0)return view.audio_mode==1?"Direct: no stretch, may gap":"Adaptive: smooth slowdowns";
        if(selected==1)return view.audio_background==1?"Mute: source keeps running":"Play: sound while unfocused";
        if(selected==2)return "Buffer: smaller may underrun";
        if(selected==3)return view.audio_output_default?"System default on next launch":bounded(view.audio_output_name);
        if(selected==4)return "Return to display settings";
    } else if(view.advanced) {
        if(selected==0)return view.cursor?"Size also follows display DPI":"Auto: window size and DPI";
        if(selected==1)return "Aspect and render target";
        if(selected==2) {
            constexpr const char *modes[]{"Auto: choose a supported mode","FIFO: wait for display sync",
                "Mailbox: keep the latest frame","Immediate: tearing possible","Relaxed: late frames may tear"};
            return view.present_mode>=0&&view.present_mode<5?modes[view.present_mode]:"Unknown mode; review settings";
        }
        if(selected==3)return view.frame_latency?"Lower may reduce input delay":"Auto: backend queue depth";
        if(selected==4)return "Return to display settings";
    } else {
        if(selected==0)return view.fullscreen?"Fullscreen uses desktop size":"Window live; raster at boot";
        if(selected==1)return view.fullscreen?"Borderless desktop fullscreen":"Windowed; size is adjustable";
        if(selected==2)return view.fps?"Output cap; game speed fixed":"No cap; game speed unchanged";
        if(selected==3)return "Aspect and render target";
        if(selected==4)return "Playback and output settings";
    }
    return {};
}
inline Page build(const View &view,unsigned selected,bool waiting=false) {
    Page page;
    std::array<std::array<char, 128>, 7> rows{};
    std::snprintf(rows[0].data(), 128, "Resolution: %d x %d", view.width, view.height);
    std::snprintf(rows[1].data(), 128, "Fullscreen: %s", view.fullscreen ? "ON" : "OFF");
    if(view.fps)std::snprintf(rows[2].data(),128,"Present cap: %d FPS",view.fps);
    else std::snprintf(rows[2].data(),128,"Present cap: Unlimited");
    std::snprintf(rows[3].data(), 128, "Display settings");
    std::snprintf(rows[4].data(), 128, "Audio settings");
    if(view.advanced) {
        if(view.cursor)std::snprintf(rows[0].data(),128,"Cursor size: %d%%",view.cursor);
        else std::snprintf(rows[0].data(),128,"Cursor size: Auto");
        std::snprintf(rows[1].data(),128,"Display settings");
        constexpr const char* modes[]{"Auto","FIFO","Mailbox","Immediate","Relaxed"};
        const auto mode=view.present_mode;
        std::snprintf(rows[2].data(),128,"Mode (restart): %s",mode>=0&&mode<5?modes[mode]:"INVALID");
        if(view.frame_latency)std::snprintf(rows[3].data(),128,"Queue (restart): %d frames",view.frame_latency);
        else std::snprintf(rows[3].data(),128,"Queue (restart): Auto");
        std::snprintf(rows[4].data(),128,"Basic settings");
    }
    if(view.audio) {
        std::snprintf(rows[0].data(),128,"Audio: %s",view.audio_mode==0?"Adaptive":view.audio_mode==1?"Direct":"Unknown");
        std::snprintf(rows[1].data(),128,"Background: %s",view.audio_background==1?"Mute":"Play");
        std::snprintf(rows[2].data(),128,"Buffer (restart): %d",view.audio_buffer);
        std::snprintf(rows[3].data(),128,"Output (restart): %s",view.audio_output_default?"Default":"Named");
        std::snprintf(rows[4].data(),128,"Basic settings");
    }
    if(view.advanced&&view.audio) {
        std::snprintf(rows[0].data(),128,"Aspect: %s%s",view.next_widescreen?"16:9 (partial)":"4:3 (classic)",view.aspect_pending?" *":"");
        if(view.render_percent)std::snprintf(rows[1].data(),128,"Render: %d%% (%s)%s",view.render_percent,
            view.render_percent>100?"SS target":view.render_percent<100?"upscale":"output",view.render_pending?" *":"");
        else std::snprintf(rows[1].data(),128,"Render: %dx (legacy)%s",view.scale,view.render_pending?" *":"");
        std::snprintf(rows[2].data(),128,"Advanced display");
        std::snprintf(rows[3].data(),128,"Audio settings");
    }
    std::snprintf(rows[5].data(),128,"%s",view.recovery?"Retry restore":view.preview?"Keep / save changes":
        view.save_for_restart?"Save for restart":view.unchanged?"No changes to save":"Preview for 15 s");
    std::snprintf(rows[6].data(),128,"%s",view.recovery?"Back / retry restore":view.preview?"Cancel / restore":"Back / cancel");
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

struct LocalizedNote { std::string_view source;std::u32string_view russian; };
inline constexpr LocalizedNote note_translations[]{
    {"Retry restore; back on success",U"Восстановить, затем назад"},
    {"Restore failed: retry restore",U"Сбой отмены: повторите возврат"},
    {"Restore previous settings",U"Вернуть прежние настройки"},
    {"Keep saves; cancel restores",U"Сохранить или вернуть прежнее"},
    {"15 s to keep; else restore",U"Сохраните за 15 с, иначе откат"},
    {"Applies on next launch",U"Применится при новом запуске"},
    {"Edit a setting first",U"Сначала измените настройку"},
    {"Back; discard unapplied edits",U"Назад без применения правок"},
    {"Mute: source keeps running",U"Без звука, игра не на паузе"},
    {"Play: sound while unfocused",U"Звук и в фоновом режиме"},
    {"Buffer: smaller may underrun",U"Меньше буфер: риск прерываний"},
    {"Direct: no stretch, may gap",U"Без растяжения, возможны паузы"},
    {"Adaptive: smooth slowdowns",U"Сглаживание замедлений"},
    {"System default on next launch",U"Системный выход при запуске"},
    {"Full name: launcher frontend",U"Полное имя: в окне запуска"},
    {"Return to display settings",U"К параметрам изображения"},
    {"Return to basic settings",U"К основным настройкам"},
    {"Partial 16:9; restart only",U"16:9 не везде; перезапуск"},
    {"Original 4:3; restart only",U"Исходное 4:3; перезапуск"},
    {"Choose % to replace legacy",U"Выбор % заменит старый режим"},
    {"Supersample target; restart",U"Цель: суперсэмпл.; перезапуск"},
    {"Target vs fit; restart",U"Доля области; перезапуск"},
    {"Cursor, present mode and queue",U"Курсор, режим и очередь"},
    {"Aspect and render target",U"Формат и масштаб рендера"},
    {"Window live; raster at boot",U"Окно сразу; рендер при запуске"},
    {"Saved. Restart to apply.",U"Сохранено. Нужен перезапуск."},
    {"Settings saved.",U"Настройки сохранены."},
    {"Not saved; reopen PC settings",U"Не сохранено. Откройте заново"},
    {"Focus lost: changes reverted",U"Потеря фокуса: отменено"},
    {"Time expired: changes reverted",U"Время вышло: отменено"},
    {"Previous settings restored",U"Прежние настройки возвращены"},
    {"Size also follows display DPI",U"Размер с поправкой на DPI"},
    {"Auto: window size and DPI",U"Авто: размер окна и DPI"},
    {"Picture detail; needs restart",U"Четкость; после перезапуска"},
    {"Auto: choose a supported mode",U"Авто: доступный режим вывода"},
    {"FIFO: wait for display sync",U"FIFO: синхронизация с экраном"},
    {"Mailbox: keep the latest frame",U"Mailbox: самый свежий кадр"},
    {"Immediate: tearing possible",U"Immediate: возможны разрывы"},
    {"Relaxed: late frames may tear",U"Relaxed: риск разрывов"},
    {"Unknown mode; review settings",U"Неизвестный режим вывода"},
    {"Lower may reduce input delay",U"Меньше: короче задержка ввода"},
    {"Auto: backend queue depth",U"Авто: глубина очереди вывода"},
    {"Fullscreen uses desktop size",U"Полный экран: размер монитора"},
    {"Client size; aspect preserved",U"Размер окна; без искажений"},
    {"Borderless desktop fullscreen",U"Полный экран без рамки окна"},
    {"Windowed; size is adjustable",U"Размер окна можно менять"},
    {"Output cap; game speed fixed",U"Скорость игры не меняется"},
    {"No cap; game speed unchanged",U"Вывод без лимита; темп прежний"},
    {"Cursor, detail, mode and queue",U"Курсор, четкость, вывод кадров"},
    {"Playback and output settings",U"Воспроизведение и вывод звука"},
    {"Waiting for host...",U"Ожидание ответа..."},
};
static_assert([] {
    for(const auto &note:note_translations)
        if(note.source.size()>source_line_glyphs || note.russian.size()>source_line_glyphs)return false;
    return true;
}(),"Settings help must fit the original source line and native glyph canvas");

inline bool russian_line(unsigned index, std::string_view source, std::u32string &out) {
    const auto ascii = [](std::string_view s) { return std::u32string(s.begin(), s.end()); };
    if (index == 0) { if (source != "PC SETTINGS") return false; out = U"Настройки ПК"; return true; }
    if (index == 8) {
        for(const auto &note:note_translations)if(source==note.source){out=note.russian;return true;}
        if (source.starts_with("Revert in ") && source.ends_with(" s: keep / cancel")) {
            const auto seconds = std::string_view(source).substr(10, source.size() - 27);
            // Only the bounded host countdown protocol is translated. Do not
            // reinterpret unrelated error text as a successful preview.
            unsigned value = 0;
            if (seconds.empty() || seconds.size() > 2) return false;
            for (const char ch : seconds) {
                if (ch < '0' || ch > '9') return false;
                value = value * 10 + unsigned(ch - '0');
            }
            if (value > 15) return false;
            out = U"До отмены: " + ascii(seconds) + U" с. Сохранить?";
        } else out = ascii(source);
        return true;
    }
    if (source.size() < 2 || (source[0] != ' ' && source[0] != '>') || source[1] != ' ') return false;
    const std::string_view body(source.data() + 2, source.size() - 2);
    out = ascii(std::string_view(source.data(), 2));
    const auto value = [&](std::string_view prefix, std::u32string_view ru) {
        if (!body.starts_with(prefix)) return false;
        out += ru; out += ascii(body.substr(prefix.size())); return true;
    };
    if(body=="Output (restart): Default"){out+=U"Выход (рестарт): системный";return true;}
    if(body=="Output (restart): Named"){out+=U"Выход (рестарт): выбранный";return true;}
    if(body=="Audio settings"){out+=U"Настройки звука";return true;}
    if(body=="Background: Mute"){out+=U"В фоне: без звука";return true;}
    if(body=="Background: Play"){out+=U"В фоне: со звуком";return true;}
    if(value("Buffer (restart): ",U"Буфер (перезапуск): "))return true;
    if(body=="Audio: Adaptive"){out+=U"Звук: адаптивный";return true;}
    if(body=="Audio: Direct"){out+=U"Звук: прямой";return true;}
    if(body=="Audio: Unknown"){out+=U"Звук: неизвестно";return true;}
    if(body=="More settings"){out+=U"Дополнительные настройки";return true;}
    if(body=="Display settings"){out+=U"Настройки изображения";return true;}
    if(body=="Advanced display"){out+=U"Расширенные параметры";return true;}
    if(body.starts_with("Aspect: ")) {
        const bool pending=body.ends_with(" *");
        const auto aspect=body.substr(8,body.size()-8-(pending?2:0));
        if(aspect=="16:9 (partial)")out+=U"Формат: 16:9 (частично)";
        else if(aspect=="4:3 (classic)")out+=U"Формат: 4:3 (классика)";
        else return false;
        if(pending)out+=U" *";
        return true;
    }
    if(body.starts_with("Render: ")) {
        const bool pending=body.ends_with(" *");
        const auto render=body.substr(8,body.size()-8-(pending?2:0));
        const auto space=render.find(' ');
        if(space==std::string_view::npos)return false;
        const auto kind=render.substr(space+1);
        out+=U"Рендер: ";out+=ascii(render.substr(0,space));
        if(kind=="(SS target)")out+=U" (суперсэмпл.)";
        else if(kind=="(upscale)")out+=U" (апскейл)";
        else if(kind=="(output)")out+=U" (вывод)";
        else if(kind=="(legacy)")out+=U" (старый режим)";
        else return false;
        if(pending)out+=U" *";
        return true;
    }
    if(body=="Basic settings"){out+=U"Основные настройки";return true;}
    if(body=="Cursor size: Auto"){out+=U"Размер курсора: авто";return true;}
    if(value("Cursor size: ",U"Размер курсора: "))return true;
    if(body=="Mode (restart): Auto"){out+=U"Вывод (рестарт): авто";return true;}
    if(body=="Queue (restart): Auto"){out+=U"Очередь (рестарт): авто";return true;}
    constexpr std::string_view queue_prefix="Queue (restart): ",queue_units=" frames";
    if(body.starts_with(queue_prefix)&&body.ends_with(queue_units)&&body.size()>queue_prefix.size()+queue_units.size()) {
        out+=U"Очередь (рестарт): ";out+=ascii(body.substr(queue_prefix.size(),body.size()-queue_prefix.size()-queue_units.size()));
        out+=U" кадр.";return true;
    }
    if(body=="Cursor: Auto"){out+=U"Курсор: авто";return true;}
    if(value("Cursor: ",U"Курсор: ")||value("Scale (restart): ",U"Масштаб (перезапуск): ")||
       value("Mode (restart): ",U"Вывод (рестарт): ")||value("Queue (restart): ",U"Очередь (перезапуск): "))return true;
    switch (index) {
    case 1: return value("Resolution: ", U"Разрешение: ");
    case 2:
        if (body == "Fullscreen: ON") out += U"Полный экран: вкл.";
        else if (body == "Fullscreen: OFF") out += U"Полный экран: выкл.";
        else return false;
        return true;
    case 3:
        if(body=="Present cap: Unlimited"){out+=U"Лимит вывода: без лимита";return true;}
        return value("Present cap: ",U"Лимит вывода: ")||value("Present FPS: ", U"Частота показа: ");
    case 4:
        if (body == "Cursor: Auto") { out += U"Курсор: авто"; return true; }
        return value("Cursor: ", U"Курсор: ");
    case 5: return value("Scale (restart): ", U"Масштаб (перезапуск): ");
    case 6:
        if (body == "Retry restore") out += U"Повторить восстановление";
        else if (body == "Keep / save changes" || body == "Keep changes") out += U"Сохранить изменения";
        else if (body == "Preview for 15 s") out += U"Проверить на 15 секунд";
        else if (body == "Save for restart") out += U"Сохранить для перезапуска";
        else if (body == "No changes to save") out += U"Нет изменений";
        else if (body == "Apply / preview") out += U"Применить / проверить";
        else return false;
        return true;
    case 9:
        if(body != "PC settings") return false;
        out += U"Настройки ПК"; return true;
    case 7:
        if(body=="Back / retry restore")out+=U"Назад / повторить отмену";
        else if(body=="Cancel / restore")out+=U"Отменить / восстановить";
        else if(body=="Back / cancel")out+=U"Назад / отмена";
        else return false;
        return true;
    default: return false;
    }
}

// Layout is in the PC page's normalized viewport, not guest draw positions.
// Both the EE ticket and the host painter use these half-open edges (quarter
// pixels of the existing 640x448 pointer normalization domain).
using Box = std::array<int, 4>;
struct OutputLayout {
    Box panel;
    std::array<Box, row_count> rows;
    std::array<Box, 2> arrows(unsigned i) const {
        const auto &r = rows[i];
        return {Box{r[2]-4*156, r[1], r[2]-4*130, r[3]}, Box{r[2]-4*30, r[1], r[2], r[3]}};
    }
};
inline constexpr OutputLayout output_layout(bool wide) {
    const int left = wide ? 214 : 197, right = wide ? 598 : 617;
    OutputLayout layout{};
    layout.panel = {left*4, 43*4, right*4, 408*4};
    for (unsigned i=0; i<row_count; ++i) {
        const int y = 114 + int(i)*33 + (i>=5 ? 8 : 0);
        layout.rows[i] = {(left+12)*4, y*4, (right-12)*4, (y+32)*4};
    }
    return layout;
}

struct OutputRow { std::u32string label, value; bool restart{}, pending{}; };
struct OutputContent {
    std::u32string title, section, status, hint;
    std::array<OutputRow, row_count> rows;
};
inline OutputContent output_content(const View &v, unsigned selected, bool waiting, bool title_origin, bool ru) {
    const auto tr = [ru](const char32_t *en, const char32_t *r) { return ru ? r : en; };
    const auto ascii = [](std::string_view s){return std::u32string(s.begin(),s.end());};
    const auto num = [&](int n){return ascii(std::to_string(n));};
    OutputContent p;
    p.title = tr(U"PC Settings",U"Настройки ПК");
    p.section = title_origin ? tr(U"Options",U"Параметры") : tr(U"System",U"Система");
    p.section += U"  /  ";
    const auto basic = tr(U"General",U"Основные");
    const auto display = tr(U"Display",U"Изображение");
    const auto advanced = tr(U"Advanced display",U"Доп. параметры");
    const auto audio = tr(U"Audio",U"Звук");
    p.section += v.advanced && v.audio ? display : v.advanced ? advanced : v.audio ? audio : basic;
    p.hint = tr(U"↑↓ Select     ←→ Adjust     Confirm / Back", U"↑↓ Выбор     ←→ Изменить     Подтвердить / Назад");
    const auto follow = tr(U"Open",U"Открыть");
    const auto auto_value = tr(U"Auto",U"Авто");
    if (v.advanced && v.audio) {
        p.rows[0] = {tr(U"Aspect ratio",U"Формат экрана"),v.next_widescreen ? tr(U"16:9 (partial)",U"16:9 (частично)") : U"4:3",true,v.aspect_pending};
        p.rows[1] = {tr(U"Render target",U"Масштаб рендера"),v.render_percent ? num(v.render_percent)+U"%" : num(v.scale)+U"×",true,v.render_pending};
        p.rows[2] = {advanced,follow}; p.rows[3] = {audio,follow}; p.rows[4] = {basic,follow};
    } else if (v.advanced) {
        p.rows[0] = {tr(U"Cursor size",U"Размер курсора"),v.cursor ? num(v.cursor)+U"%" : auto_value};
        p.rows[1] = {display,follow};
        constexpr const char32_t *mode[]{U"",U"FIFO",U"Mailbox",U"Immediate",U"Relaxed"};
        p.rows[2] = {tr(U"Present mode",U"Режим вывода"),v.present_mode==0 ? auto_value :
            v.present_mode>0 && v.present_mode<5 ? mode[v.present_mode] : tr(U"Unknown",U"Неизвестно"),true};
        p.rows[3] = {tr(U"Frame queue",U"Очередь кадров"),v.frame_latency ? num(v.frame_latency) : auto_value,true};
        p.rows[4] = {basic,follow};
    } else if (v.audio) {
        p.rows[0] = {tr(U"Playback mode",U"Режим звука"),v.audio_mode==0 ? tr(U"Adaptive",U"Адаптивный") :
            v.audio_mode==1 ? tr(U"Direct",U"Прямой") : tr(U"Unknown",U"Неизвестно")};
        p.rows[1] = {tr(U"In background",U"В фоновом режиме"),v.audio_background==1 ? tr(U"Mute",U"Без звука") : tr(U"Play",U"Со звуком")};
        p.rows[2] = {tr(U"Audio buffer",U"Буфер звука"),num(v.audio_buffer),true};
        p.rows[3] = {tr(U"Audio output",U"Устройство вывода"),v.audio_output_default ? tr(U"Default",U"Системное") : tr(U"Named",U"Выбранное"),true};
        p.rows[4] = {basic,follow};
    } else {
        p.rows[0] = {tr(U"Window size",U"Размер окна"),num(v.width)+U" × "+num(v.height)};
        p.rows[1] = {tr(U"Window mode",U"Режим окна"),v.fullscreen ? tr(U"Borderless",U"Без рамки") : tr(U"Windowed",U"Оконный")};
        p.rows[2] = {tr(U"Present cap",U"Лимит вывода"),v.fps ? num(v.fps)+U" FPS" : tr(U"Unlimited",U"Без лимита")};
        p.rows[3] = {display,follow}; p.rows[4] = {audio,follow};
    }
    const auto guest = build(v,selected,waiting);
    for (unsigned i=5;i<row_count;++i) {
        std::u32string line;
        p.rows[i].label = ru && russian_line(i+1,guest.rows[i],line) ? line.substr(2) : ascii(guest.rows[i].substr(2));
    }
    if (!ru || !russian_line(8,guest.note,p.status)) p.status=ascii(guest.note);
    return p;
}
}
