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
    int width = 0, height = 0, fps = 60, cursor = 100, scale = 1;
    bool fullscreen = false;
    bool advanced = false, audio = false;
    int present_mode = 0, frame_latency = 0;
    int audio_mode = -1; // 0 adaptive, 1 direct, -1 unknown
    int audio_background = -1, audio_buffer = 1024;
    bool audio_output_default=true;
    std::array<char,31> audio_output_name{}; // printable ASCII preview, exact UTF-8 stays host-owned
    // Original game text owns its horizontal compensation in widescreen.
    // Native glyph pages use that same affine transform and exact coverage.
    bool widescreen = false;
    // Host status protocol is printable ASCII. The page lowers it to verified
    // original fullwidth bank-0 glyph pairs; raw ASCII is native control syntax.
    // UTF-8/Russian needs an authenticated translated-font lifetime, not a cast.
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
inline Page build(const View &view,unsigned selected,bool waiting=false) {
    Page page;
    std::array<std::array<char, 128>, 7> rows{};
    std::snprintf(rows[0].data(), 128, "Resolution: %d x %d", view.width, view.height);
    std::snprintf(rows[1].data(), 128, "Fullscreen: %s", view.fullscreen ? "ON" : "OFF");
    std::snprintf(rows[2].data(), 128, "Present FPS: %d", view.fps);
    std::snprintf(rows[3].data(), 128, "More settings");
    std::snprintf(rows[4].data(), 128, "Audio settings");
    if(view.advanced) {
        if(view.cursor)std::snprintf(rows[0].data(),128,"Cursor: %d%%",view.cursor);
        else std::snprintf(rows[0].data(),128,"Cursor: Auto");
        std::snprintf(rows[1].data(),128,"Scale (restart): %d",view.scale);
        constexpr const char* modes[]{"Auto","FIFO","Mailbox","Immediate","Relaxed"};
        const auto mode=view.present_mode;
        std::snprintf(rows[2].data(),128,"Mode (restart): %s",mode>=0&&mode<5?modes[mode]:"INVALID");
        if(view.frame_latency)std::snprintf(rows[3].data(),128,"Queue (restart): %d",view.frame_latency);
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
    std::snprintf(rows[5].data(), 128, "%s", view.recovery ? "Retry restore" : view.preview ? "Keep changes" : "Apply / preview");
    std::snprintf(rows[6].data(), 128, "Back / cancel");
    for(unsigned i=0;i<rows.size();++i) {
        std::array<char,128> line{};
        std::snprintf(line.data(),line.size(),"%c %.124s",selected==i?'>':' ',rows[i].data());
        page.rows[i]=line.data();
    }
    std::string note=bounded(view.note);
    if(note.empty()&&view.audio) {
        if(selected==0)note=view.audio_mode==1?"Direct: no stretch, may gap":"Adaptive: smooth slowdowns";
        else if(selected==1)note=view.audio_background==1?"Mute: source keeps running":"Play: sound while unfocused";
        else if(selected==2)note="Buffer: smaller may underrun";
        else if(selected==3)note=view.audio_output_default?"System default on next launch":bounded(view.audio_output_name);
    }
    page.note=waiting?"Waiting for host...":note;
    return page;
}

inline bool russian_line(unsigned index, std::string_view source, std::u32string &out) {
    const auto ascii = [](std::string_view s) { return std::u32string(s.begin(), s.end()); };
    if (index == 0) { if (source != "PC SETTINGS") return false; out = U"Настройки ПК"; return true; }
    if (index == 8) {
        if(source=="Mute: source keeps running")out=U"Без звука, игра не на паузе";
        else if(source=="Play: sound while unfocused")out=U"Звук и в фоновом режиме";
        else if(source=="Buffer: smaller may underrun")out=U"Меньше буфер: риск прерываний";
        else if(source=="Direct: no stretch, may gap")out=U"Без растяжения, возможны паузы";
        else if(source=="Adaptive: smooth slowdowns")out=U"Сглаживание замедлений";
        else if (source == "Waiting for host...") out = U"Ожидание ответа...";
        else if (source.starts_with("Revert in ") && source.ends_with(" s: keep / cancel")) {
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
    if(body=="Basic settings"){out+=U"Основные настройки";return true;}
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
    case 3: return value("Present FPS: ", U"Частота показа: ");
    case 4:
        if (body == "Cursor: Auto") { out += U"Курсор: авто"; return true; }
        return value("Cursor: ", U"Курсор: ");
    case 5: return value("Scale (restart): ", U"Масштаб (перезапуск): ");
    case 6:
        if (body == "Retry restore") out += U"Повторить восстановление";
        else if (body == "Keep changes") out += U"Сохранить изменения";
        else if (body == "Apply / preview") out += U"Применить / проверить";
        else return false;
        return true;
    case 9:
        if(body != "PC settings") return false;
        out += U"Настройки ПК"; return true;
    case 7:
        if (body != "Back / cancel") return false;
        out += U"Назад / отмена"; return true;
    default: return false;
    }
}
}
