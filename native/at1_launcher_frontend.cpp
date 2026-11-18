// Native Win32 frontend. No browser, WebView, console menu, network or game QA hooks.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "at1_launcher_frontend.hpp"
#include "at1_player_settings.hpp"
#include <commdlg.h>
#include <shobjidl.h>
#include <algorithm>
#include <stdexcept>
#include <thread>
#include <vector>

namespace port {
namespace {
constexpr wchar_t main_class[] = L"AT1RemasterMain";
constexpr wchar_t settings_class[] = L"AT1RemasterSettings";
constexpr UINT game_finished = WM_APP + 1;
enum Id { play_id = 100, settings_id, exit_id, main_status,
    profile_id = 200, width_id, height_id, scale_id, fullscreen_id, language_id,
    fps_id, cursor_id, speed_id,
    data_id = 212, data_browse_id, textures_id, textures_browse_id, settings_status,
    music_id, music_browse_id, music_original_id, audio_mode_id, audio_device_id, audio_default_id, present_mode_id, frame_latency_id,
    save_id = IDOK, cancel_id = IDCANCEL };
enum Resolution { automatic, full_hd, qhd, ultra_hd, deck, custom };
const std::vector<W> profiles{L"auto", L"desktop-fhd", L"desktop-qhd", L"desktop-4k", L"steam-deck", L"custom"};
constexpr int aspect_id=299;
const std::vector<W> present_modes{L"auto",L"fifo",L"mailbox",L"immediate",L"relaxed"};
const std::vector<W> cursors{L"auto", L"100", L"150", L"200"};
const std::vector<W> presentation_labels = [] {
    std::vector<W> labels;
    for (int rate : at1_player_settings::presentation_rates) labels.push_back(std::to_wstring(rate));
    return labels;
}();
const COLORREF background = RGB(18, 28, 41), foreground = RGB(232, 238, 244), muted = RGB(171, 191, 207);
W from_utf8(const char *text) {
    int n = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (n <= 0) return L"Ошибка запуска";
    W out(size_t(n), L'\0'); MultiByteToWideChar(CP_UTF8, 0, text, -1, out.data(), n); out.resize(size_t(n - 1)); return out;
}
W value(const Settings &s, const W &key, const W &fallback = L"") { auto at = s.find(key); return at == s.end() ? fallback : at->second; }
int selected(HWND owner, int id) { return int(SendDlgItemMessageW(owner, id, CB_GETCURSEL, 0, 0)); }
W text(HWND owner, int id) {
    HWND control = GetDlgItem(owner, id); int n = GetWindowTextLengthW(control);
    W out(size_t(n + 1), L'\0'); GetWindowTextW(control, out.data(), n + 1); out.resize(size_t(n)); return out;
}
void set(HWND owner, int id, const W &s) { SetDlgItemTextW(owner, id, s.c_str()); }
void choose(HWND owner, int id, int index) { SendDlgItemMessageW(owner, id, CB_SETCURSEL, WPARAM(index), 0); }
int index_of(const std::vector<W> &items, const W &s, int fallback = 0) {
    auto at = std::find(items.begin(), items.end(), s); return at == items.end() ? fallback : int(at - items.begin());
}
struct App {
    Settings current;
    FrontendServices services;
    HWND main = nullptr, settings = nullptr;
    HFONT font = nullptr, title_font = nullptr;
    HBRUSH brush = nullptr;
    UINT dpi = 96;
    bool populating = false, busy = false, music_changed = false;
    bool native_renderer = true;
    W active_legacy_scale;
    int scroll_y = 0;
    void scroll_settings(int target) {
        if (!settings) return;
        RECT r{}; GetClientRect(settings, &r);
        int extent = px(1272), limit = std::max(0, extent - int(r.bottom));
        target = std::clamp(target, 0, limit);
        int delta = scroll_y - target; scroll_y = target;
        if (delta) ScrollWindowEx(settings, 0, delta, nullptr, nullptr, nullptr, nullptr, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
        SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS, 0, extent - 1, UINT(r.bottom), scroll_y, 0};
        SetScrollInfo(settings, SB_VERT, &info, TRUE);
    }
    void reveal_focus() {
        HWND focus = GetFocus();
        if (!settings || !IsChild(settings, focus)) return;
        RECT child{}, client{}; GetWindowRect(focus, &child); MapWindowPoints(nullptr, settings, reinterpret_cast<POINT *>(&child), 2); GetClientRect(settings, &client);
        if (child.top < px(8)) scroll_settings(scroll_y + child.top - px(8));
        else if (child.bottom > client.bottom - px(8)) scroll_settings(scroll_y + child.bottom - client.bottom + px(8));
    }
    std::thread worker;
    DWORD child_code = 0;
    W child_error;
    ~App() { if (worker.joinable()) worker.join(); if (font) DeleteObject(font); if (title_font) DeleteObject(title_font); if (brush) DeleteObject(brush); }
    int px(int n) const { return MulDiv(n, int(dpi), 96); }
    void fonts() {
        if (font) DeleteObject(font); if (title_font) DeleteObject(title_font);
        font = CreateFontW(-px(16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        title_font = CreateFontW(-px(32), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    }
    HWND control(HWND owner, const wchar_t *type, const W &caption, DWORD style, int id, int x, int y, int w, int h, bool title = false) {
        HWND result = CreateWindowExW(type == W(L"EDIT") ? WS_EX_CLIENTEDGE : 0, type, caption.c_str(), WS_CHILD | WS_VISIBLE | style,
            px(x), px(y), px(w), px(h), owner, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
        if (!result) throw std::runtime_error("cannot create native frontend control");
        SendMessageW(result, WM_SETFONT, WPARAM(title ? title_font : font), TRUE); return result;
    }
    void label(HWND w, const W &s, int x, int y, int width = 380, int height = 26, bool title = false) { control(w, L"STATIC", s, SS_LEFT, 0, x, y, width, height, title); }
    void button(HWND w, const W &s, int id, int x, int y, int width = 148, bool primary = false) { control(w, L"BUTTON", s, WS_TABSTOP | (primary ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), id, x, y, width, 38); }
    void edit(HWND w, const W &s, int id, int x, int y, int width, int limit = 240) {
        HWND c = control(w, L"EDIT", s, WS_TABSTOP | ES_AUTOHSCROLL, id, x, y, width, 28);
        SendMessageW(c, EM_SETLIMITTEXT, WPARAM(limit), 0);
    }
    void combo(HWND w, const std::vector<W> &items, int id, int x, int y, int width, bool editable = false) {
        HWND c = control(w, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | (editable ? CBS_DROPDOWN : CBS_DROPDOWNLIST), id, x, y, width, 310);
        for (const auto &item : items) SendMessageW(c, CB_ADDSTRING, 0, LPARAM(item.c_str()));
        if (editable) SendMessageW(c, CB_LIMITTEXT, 10, 0);
    }
    void size(HWND w, int width, int height) {
        RECT r{0, 0, px(width), px(height)};
        AdjustWindowRectExForDpi(&r, DWORD(GetWindowLongPtrW(w, GWL_STYLE)), FALSE, DWORD(GetWindowLongPtrW(w, GWL_EXSTYLE)), dpi);
        MONITORINFO monitor{}; monitor.cbSize = sizeof(monitor); GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &monitor);
        RECT work = monitor.rcWork, at{}; GetWindowRect(w, &at);
        int actual_width = std::min(int(r.right - r.left), int(work.right - work.left));
        int actual_height = std::min(int(r.bottom - r.top), int(work.bottom - work.top));
        int x = std::clamp(int(at.left), int(work.left), int(work.right) - actual_width);
        int y = std::clamp(int(at.top), int(work.top), int(work.bottom) - actual_height);
        SetWindowPos(w, nullptr, x, y, actual_width, actual_height, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void main_controls() {
        label(main, L"Ar tonelico", 38, 30, 620, 48, true);
        label(main, L"NATIVE REMASTER  /  Мелодия Элемии", 40, 82, 650);
        label(main, L"Продолжите оригинальную японскую кампанию.", 40, 134, 690);
        label(main, L"Enter — подтвердить   ·   Esc — отменить   ·   геймпад и мышь в игре", 40, 166, 700);
        control(main, L"STATIC", L"", SS_LEFT, main_status, 40, 222, 690, 146);
        button(main, L"&Играть", play_id, 40, 398, 224, true);
        button(main, L"&Настройки", settings_id, 280, 398, 224);
        button(main, L"&Выйти", exit_id, 520, 398, 210);
        label(main, L"RU-opening переводит только пролог и базовый UI, не всю игру.", 40, 468, 700);
        label(main, L"Сохранения и настройки: отдельная папка игрока. Исходные данные — только чтение.", 40, 500, 690, 52);
        size(main, 770, 570); refresh();
    }
    void refresh() {
        try {
            Settings s = services.effective(current);
            W fps = value(s, L"fps_limit", L"60");
            const W raster=s.count(L"render_percent")?value(s,L"render_percent")+L"%":value(s,L"scale")+L"× (старый режим)";
            W status = value(s, L"width") + L" × " + value(s, L"height") + (value(s, L"fullscreen") == L"1" ? L"  •  полный экран" : L"  •  окно") + L"  •  рендер " + raster + L"\r\n";
            status += L"Максимум вывода: " + (fps == L"0" ? W(L"без лимита") : fps + L" FPS") + L"  •  " + (value(s, L"no_limit") == L"1" ? W(L"ускорение игры (без pacing)") : W(L"обычная скорость ~60 Гц"));
            status += L"\r\nЯзык игры: " + (value(s, L"language", L"japanese") == L"japanese" ? W(L"日本語 / японский") : W(L"RU-opening / частичный"));
            status += L"\r\nМузыка: " + (s.count(L"music_pack") ? (value(s, L"music_pack").empty() ? W(L"оригинальная") : W(L"выбран WAV/FLAC-пак")) : W(L"оригинал / наследуемый пак"));
            status += L"\r\nДанные: " + value(s, L"user_data"); set(main, main_status, status);
        } catch (const std::exception &e) { set(main, main_status, L"Проверьте источник данных и настройки:\r\n" + from_utf8(e.what())); }
    }
    void preset() {
        const int i = selected(settings, profile_id);
        if (i < 0 || i >= custom) return;
        const auto desktop = desktop_display();
        const DesktopDisplay sizes[]{
            desktop, {}, {2560, 1440, false}, {3840, 2160, false}, {1280, 800, true},
        };
        const auto mode = sizes[i];
        populating = true;
        set(settings, width_id, std::to_wstring(mode.width));
        set(settings, height_id, std::to_wstring(mode.height));
        choose(settings, fullscreen_id, mode.fullscreen);
        populating = false;
    }
    void settings_controls() {
        populating = true; music_changed = false; scroll_y = 0;
        Settings s = current;
        try { s = services.effective(current); } catch (const std::exception &) { /* allow repairing invalid paths */ }
        label(settings, L"Настройки игрока", 28, 20, 750, 44, true);
        label(settings, L"Экран и качество", 28, 78, 750);
        const auto desktop = desktop_display();
        const W desktop_label = (desktop.steam_deck ? L"Авто · Steam Deck · " : L"Авто · рабочий стол · ") +
            std::to_wstring(desktop.width) + L" × " + std::to_wstring(desktop.height);
        label(settings, L"Разрешение", 28, 116, 180);
        combo(settings, {desktop_label, L"Full HD · 1920 × 1080", L"QHD · 2560 × 1440",
            L"4K · 3840 × 2160", L"Steam Deck · 1280 × 800", L"Своё разрешение"},
            profile_id, 228, 112, 310);
        label(settings, L"Ширина × высота", 28, 155, 185); edit(settings, value(s, L"width", L"1920"), width_id, 228, 151, 138, 10); label(settings, L"×", 376, 154, 22); edit(settings, value(s, L"height", L"1080"), height_id, 400, 151, 138, 10);
        label(settings, L"Режим окна", 562, 116, 230); combo(settings, {L"Окно", L"Полный экран"}, fullscreen_id, 562, 151, 250);
        native_renderer = value(s, L"renderer", L"native") == L"native";
        active_legacy_scale = value(s, L"scale");
        label(settings, native_renderer ? L"Рендер, % от вывода" : L"Масштаб рендера", 28, 194, 195);
        std::vector<W> raster_choices;
        if (native_renderer) {
            for (const int percent : at1_player_settings::render_percentages)
                raster_choices.push_back(std::to_wstring(percent) + L"%");
        }
        if (!active_legacy_scale.empty()) raster_choices.push_back(active_legacy_scale + L"× (старый)");
        if (raster_choices.empty()) raster_choices.push_back(L"Авто");
        combo(settings, raster_choices, scale_id, 228, 190, 166);
        EnableWindow(GetDlgItem(settings, scale_id), native_renderer);
        label(settings, L"Курсор", 400, 194, 130); combo(settings, {L"Авто / DPI",L"100%",L"150%",L"200%"}, cursor_id, 562, 190, 250);
        label(settings, L"Макс. вывода FPS", 28, 233, 195); combo(settings, presentation_labels, fps_id, 228, 229, 138, true);
        label(settings, L"Формат", 400, 233, 130); combo(settings,{L"4:3 (классика)",L"16:9 (частично)"},aspect_id,562,229,250);
        label(settings, L"Скорость игры", 28, 278, 195); combo(settings, {L"Обычная · ~60 Гц игры",L"Без pacing · ускорение игры/звука"}, speed_id, 228, 274, 584);
        label(settings, L"Язык игры", 28, 317, 195); combo(settings, {L"日本語 · японский (оригинал)",L"RU-opening · русский пролог и базовый UI"}, language_id, 228, 313, 584);
        label(settings, L"RU-opening — НЕ полный перевод. Японский выбран по умолчанию.", 228, 350, 584);
        label(settings, L"Игровые данные и сохранения", 28, 394, 780);
        label(settings, L"Игровой комплект: boot.elf и disc.at1layout в папке game-data рядом с EXE.\nДля другой папки запустите с параметром --game-data DIR.", 28, 430, 784, 62);
        label(settings, L"Папка игрока / карты памяти (без переноса старых карт)", 28, 512, 780);
        edit(settings, value(s, L"user_data", L"user-data"), data_id, 28, 541, 654); button(settings, L"Обзор…", data_browse_id, 696, 536, 116);
        label(settings, L"HD-пак · необязательно, пустое поле отключает; пакет не включён", 28, 583, 780);
        edit(settings, value(s, L"textures"), textures_id, 28, 612, 654); button(settings, L"Обзор…", textures_browse_id, 696, 607, 116);
        label(settings, L"Звук и музыка", 28, 654, 780);
        label(settings, L"WAV/FLAC-пак · выберите manifest.txt; музыка в комплект не входит", 28, 690, 780);
        edit(settings, value(s, L"music_pack"), music_id, 28, 719, 654); button(settings, L"Обзор…", music_browse_id, 696, 714, 116);
        button(settings, L"Оригинальная музыка", music_original_id, 28, 762, 224);
        label(settings, L"Вывод звука", 278, 770, 160);
        combo(settings, {L"Adaptive · коррекция темпа", L"Direct · без host time-stretch"}, audio_mode_id, 440, 764, 372);
        label(settings, L"Direct сохраняет эффекты игры; это не Hi-Res/Dolby bypass.\nПрименяется при следующем запуске. Экспериментальные loops здесь не включаются.", 28, 815, 784, 48);
        label(settings, L"Подача кадров · native GPU", 28, 876, 474);
        combo(settings, {L"Авто · режим backend", L"VSync · FIFO", L"Mailbox · если поддерживается", L"Immediate · возможно tearing", L"Relaxed FIFO · если поддерживается"}, present_mode_id, 28, 912, 474);
        label(settings, L"Очередь кадров", 528, 881, 284);
        combo(settings, {L"Авто",L"1",L"2",L"3",L"4",L"5",L"6",L"7",L"8"}, frame_latency_id, 528, 912, 284);
        label(settings, L"При следующем запуске. Неподдерживаемый режим использует fallback backend.\nЭто не гарантия задержки, VRR или новых кадров анимации.", 28, 958, 784, 48);
        label(settings, L"Аудиовыход · точное имя; пусто = системный по умолчанию", 28, 1020, 780);
        edit(settings, value(s,L"audio_device"), audio_device_id, 28, 1049, 654);
        button(settings,L"Системный",audio_default_id,696,1044,116);
        label(settings,L"Имена: ArTonelico.exe --list-audio-devices. Применится при следующем запуске.\nЕсли выбранный выход исчез, звук не перенаправляется на другой автоматически.",28,1088,784,48);
        control(settings, L"STATIC", L"Изменения применяются только после «Сохранить». Отмена ничего не записывает.", SS_LEFT, settings_status, 28, 1150, 784, 50);
        button(settings, L"&Сохранить", save_id, 472, 1210, 164, true); button(settings, L"&Отмена", cancel_id, 650, 1210, 162);
        choose(settings, present_mode_id, index_of(present_modes,value(s,L"present_mode",L"auto")));
        choose(settings, frame_latency_id, index_of({L"0",L"1",L"2",L"3",L"4",L"5",L"6",L"7",L"8"},value(s,L"frame_latency",L"0")));
        choose(settings, audio_mode_id, value(s, L"audio_mode", L"adaptive") == L"direct");
        choose(settings, profile_id, index_of(profiles, value(s, L"profile", L"auto")));
        int raster_index = 0;
        if (native_renderer) {
            const auto &choices = at1_player_settings::render_percentages;
            if (!active_legacy_scale.empty()) raster_index = int(choices.size());
            else {
                const int percent = at1_player_settings::parse_render_percent(
                    std::wstring_view(value(s, L"render_percent")));
                const auto item = std::find(choices.begin(), choices.end(),
                    percent ? percent : at1_player_settings::default_render_percent);
                raster_index = int(item - choices.begin());
            }
        }
        choose(settings, scale_id, raster_index);
        choose(settings,aspect_id,value(s,L"widescreen")==L"1");
        choose(settings, fullscreen_id, value(s, L"fullscreen", L"0") == L"1"); choose(settings, language_id, value(s, L"language", L"japanese") == L"ru-opening");
        choose(settings, cursor_id, index_of(cursors, value(s, L"cursor_scale", L"auto"))); choose(settings, speed_id, value(s, L"no_limit", L"0") == L"1");
        set(settings, fps_id, value(s, L"fps_limit", L"60"));
        populating = false; size(settings, 840, 1272);
    }
    Settings candidate() {
        Settings next = current; // preserve advanced packages/custom paths not represented by this screen
        int profile = selected(settings, profile_id);
        if (profile < 0 || profile >= int(profiles.size())) throw std::runtime_error("select a resolution profile");
        next[L"profile"] = profiles[size_t(profile)];
        next.erase(L"width");
        next.erase(L"height");
        if (profile == custom) {
            next[L"width"] = text(settings, width_id);
            next[L"height"] = text(settings, height_id);
        }
        if (native_renderer) {
            const int raster = selected(settings, scale_id);
            const auto &choices = at1_player_settings::render_percentages;
            const int count = int(choices.size());
            next.erase(L"render_percent");
            if (raster == count && !active_legacy_scale.empty()) next[L"scale"] = active_legacy_scale;
            else if (raster >= 0 && raster < count) {
                next.erase(L"scale");
                next[L"render_percent"] = std::to_wstring(choices[size_t(raster)]);
            } else throw std::runtime_error("select render percentage");
        }
        next[L"widescreen"]=selected(settings,aspect_id)==1?L"1":L"0";
        next[L"fullscreen"] = selected(settings, fullscreen_id) == 1 ? L"1" : L"0";
        next[L"language"] = selected(settings, language_id) == 1 ? L"ru-opening" : L"japanese";
        next[L"fps_limit"] = text(settings, fps_id);
        const int present=selected(settings,present_mode_id),latency=selected(settings,frame_latency_id);
        if(present<0||present>=int(present_modes.size())||latency<0||latency>8)throw std::runtime_error("select presentation mode and frame queue");
        next[L"present_mode"]=present_modes[size_t(present)];next[L"frame_latency"]=std::to_wstring(latency);
        next[L"no_limit"] = selected(settings, speed_id) == 1 ? L"1" : L"0";
        int cursor = selected(settings, cursor_id); if (cursor < 0 || cursor >= int(cursors.size())) throw std::runtime_error("select cursor scale");
        next[L"cursor_scale"] = cursors[size_t(cursor)];
        next[L"audio_device"]=text(settings,audio_device_id);
        (void)at1_player_settings::audio_environment(next);
        at1_player_settings::apply_audio_selection(next, music_changed, text(settings, music_id), selected(settings, audio_mode_id) == 1);
        next[L"textures"] = text(settings, textures_id); next[L"user_data"] = text(settings, data_id);

        return next;
    }
    W browse_music() {
        W buffer(32768, L'\0'); OPENFILENAMEW d{}; d.lStructSize = sizeof(d); d.hwndOwner = settings;
        d.lpstrTitle = L"Манифест WAV/FLAC-пака";
        d.lpstrFilter = L"Манифест музыкального пака\0*.txt;*.manifest\0Все файлы\0*.*\0\0";
        d.lpstrFile = buffer.data(); d.nMaxFile = DWORD(buffer.size()); d.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
        if (!GetOpenFileNameW(&d)) return L"";
        buffer.resize(wcslen(buffer.c_str())); return buffer;
    }
    W browse_folder() {
        IFileDialog *d = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) throw std::runtime_error("folder chooser unavailable");
        DWORD options = 0; d->GetOptions(&options); d->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT);
        W path; HRESULT result = d->Show(settings);
        if (SUCCEEDED(result)) {
            IShellItem *item = nullptr;
            if (SUCCEEDED(d->GetResult(&item))) { PWSTR p = nullptr; if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) { path = p; CoTaskMemFree(p); } item->Release(); }
        }
        d->Release(); return path;
    }
    void open_settings() {
        if (settings || busy) return;
        settings = CreateWindowExW(WS_EX_CONTROLPARENT, settings_class, L"Ar tonelico — настройки игрока", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VSCROLL,
            CW_USEDEFAULT, CW_USEDEFAULT, 840, 1142, main, nullptr, GetModuleHandleW(nullptr), this);
        if (!settings) throw std::runtime_error("cannot open settings window");
        EnableWindow(main, FALSE); ShowWindow(settings, SW_SHOWNORMAL); SetFocus(GetDlgItem(settings, profile_id));
    }
    void close_settings() { HWND old = settings; settings = nullptr; DestroyWindow(old); EnableWindow(main, TRUE); SetFocus(GetDlgItem(main, settings_id)); }
    void play() {
        if (busy) return;
        busy = true;
        for (int id : {play_id, settings_id, exit_id}) EnableWindow(GetDlgItem(main, id), FALSE);
        set(main, main_status, L"Проверка источника / игра запущена…\r\nЗакройте игровое окно, чтобы вернуться в меню.");
        Settings launch_settings = current;
        worker = std::thread([this, launch_settings] {
            try { child_code = services.play(launch_settings); } catch (const std::exception &e) { child_code = 2; child_error = from_utf8(e.what()); }
            PostMessageW(main, game_finished, 0, 0);
        });
    }
};
LRESULT CALLBACK window_proc(HWND w, UINT message, WPARAM wp, LPARAM lp) {
    App *app = reinterpret_cast<App *>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (message == WM_NCCREATE) { app = static_cast<App *>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams); SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(app)); }
    if (!app) return DefWindowProcW(w, message, wp, lp);
    wchar_t cls[64]{}; GetClassNameW(w, cls, 64); bool settings = W(cls) == settings_class;
    try {
        switch (message) {
        case WM_CREATE:
            if (settings) { app->settings = w; app->settings_controls(); } else { app->main = w; app->dpi = GetDpiForWindow(w); app->fonts(); app->main_controls(); }
            return 0;
        case WM_SIZE: if (settings) app->scroll_settings(app->scroll_y); return 0;
        case WM_MOUSEWHEEL: if (settings) { app->scroll_settings(app->scroll_y - GET_WHEEL_DELTA_WPARAM(wp) * app->px(60) / WHEEL_DELTA); return 0; } break;
        case WM_VSCROLL: if (settings) {
            int target = app->scroll_y; RECT r{}; GetClientRect(w, &r);
            switch (LOWORD(wp)) {
            case SB_LINEUP: target -= app->px(36); break;
            case SB_LINEDOWN: target += app->px(36); break;
            case SB_PAGEUP: target -= int(r.bottom) - app->px(36); break;
            case SB_PAGEDOWN: target += int(r.bottom) - app->px(36); break;
            case SB_THUMBTRACK: { SCROLLINFO info{}; info.cbSize=sizeof(info); info.fMask=SIF_TRACKPOS; GetScrollInfo(w, SB_VERT, &info); target=info.nTrackPos; break; }
            }
            app->scroll_settings(target); return 0;
        } break;
        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wp); SetTextColor(dc, GetDlgCtrlID(reinterpret_cast<HWND>(lp)) == 0 ? muted : foreground);
            SetBkColor(dc, background); return LRESULT(app->brush);
        }
        case WM_ERASEBKGND: { RECT r{}; GetClientRect(w, &r); FillRect(reinterpret_cast<HDC>(wp), &r, app->brush); return 1; }
        case WM_COMMAND: {
            int id = LOWORD(wp), notification = HIWORD(wp);
            if (!settings) {
                if (id == play_id) app->play();
                else if (id == settings_id) app->open_settings();
                else if (id == exit_id || id == IDCANCEL) SendMessageW(w, WM_CLOSE, 0, 0);
                return 0;
            }
            if (id == save_id) {
                Settings next = app->candidate(); app->services.save(next); app->current = std::move(next); app->close_settings(); app->refresh();
            } else if (id == cancel_id) app->close_settings();
            else if (id == profile_id && notification == CBN_SELCHANGE) app->preset();
            else if (!app->populating && notification == EN_CHANGE && (id == width_id || id == height_id)) choose(w, profile_id, custom);
            else if (id == music_id && notification == EN_CHANGE && !app->populating) app->music_changed = true;
            else if (id == audio_default_id) { set(w,audio_device_id,L""); }
            else if (id == music_original_id) { app->music_changed = true; set(w, music_id, L""); }
            else if (id == music_browse_id) {
                W path = app->browse_music();
                if (!path.empty()) { app->music_changed = true; set(w, music_id, path); }
            }
            else if (id == data_browse_id || id == textures_browse_id) {
                W path = app->browse_folder();
                if (!path.empty()) set(w, id == data_browse_id ? data_id : textures_id, path);
            }
            return 0;
        }
        case game_finished:
            if (app->worker.joinable()) app->worker.join(); app->busy = false;
            for (int id : {play_id, settings_id, exit_id}) EnableWindow(GetDlgItem(w, id), TRUE);
            if (!app->child_error.empty()) { set(w, main_status, L"Запуск не выполнен:\r\n" + app->child_error); app->child_error.clear(); }
            else if (app->child_code != 0) set(w, main_status, L"Игра завершилась с кодом " + std::to_wstring(app->child_code) + L". Подробности — logs в папке игрока.");
            else app->refresh();
            return 0;
        case WM_CLOSE:
            if (settings) app->close_settings();
            else if (app->busy) set(w, main_status, L"Сначала закройте игровое окно. Игра и карта памяти остаются защищены.");
            else DestroyWindow(w);
            return 0;
        case WM_DESTROY: if (!settings) PostQuitMessage(0); return 0;
        case WM_DPICHANGED: {
            // Recreate controls at the new DPI without changing committed values.
            if (app->settings) { if (settings) set(w, settings_status, L"Для нового DPI закройте и снова откройте настройки."); return 0; }
            app->dpi = HIWORD(wp); app->fonts();
            while (HWND child = GetWindow(w, GW_CHILD)) DestroyWindow(child);
            app->main_controls(); auto r = reinterpret_cast<RECT *>(lp); SetWindowPos(w, nullptr, r->left, r->top, r->right-r->left, r->bottom-r->top, SWP_NOZORDER | SWP_NOACTIVATE); return 0;
        }
        }
    } catch (const std::exception &e) {
        set(w, settings ? settings_status : main_status, L"Не удалось применить: " + from_utf8(e.what()));
    }
    return DefWindowProcW(w, message, wp, lp);
}
}
DWORD frontend(Settings initial, const FrontendServices &services) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    App app; app.current = std::move(initial); app.services = services; app.brush = CreateSolidBrush(background);
    for (const wchar_t *name : {main_class, settings_class}) {
        WNDCLASSEXW c{}; c.cbSize = sizeof(c); c.lpfnWndProc = window_proc; c.hInstance = GetModuleHandleW(nullptr); c.lpszClassName = name;
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW); c.hIcon = LoadIconW(nullptr, IDI_APPLICATION); c.hbrBackground = app.brush;
        if (!RegisterClassExW(&c) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) throw std::runtime_error("cannot register frontend window");
    }
    HWND w = CreateWindowExW(WS_EX_CONTROLPARENT, main_class, L"Ar tonelico Native Remaster", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 770, 570, nullptr, nullptr, GetModuleHandleW(nullptr), &app);
    if (!w) throw std::runtime_error("cannot create native main window");
    ShowWindow(w, SW_SHOWNORMAL); SetFocus(GetDlgItem(w, play_id));
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        HWND target = app.settings ? app.settings : app.main;
        if (m.message == WM_KEYDOWN && (m.wParam == VK_ESCAPE || m.wParam == VK_RETURN)) {
            HWND focused = GetFocus(); wchar_t type[64]{}; GetClassNameW(focused, type, 64);
            if (W(type) == L"ComboBox" && SendMessageW(focused, CB_GETDROPPEDSTATE, 0, 0)) { TranslateMessage(&m); DispatchMessageW(&m); continue; }
            if (m.wParam == VK_ESCAPE) SendMessageW(target, WM_COMMAND, IDCANCEL, 0);
            else if (W(type) == L"Button") SendMessageW(focused, BM_CLICK, 0, 0);
            else SendMessageW(target, WM_COMMAND, app.settings ? save_id : play_id, 0);
            continue;
        }
        const HWND previous_focus = GetFocus();
        if (!IsDialogMessageW(target, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
        if (GetFocus() != previous_focus || (m.message == WM_KEYDOWN && m.wParam == VK_TAB)) app.reveal_focus();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}
}

