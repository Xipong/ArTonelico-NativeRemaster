#include "quickmenu.hpp"
#include "../runtime/include/at1_utf8.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <limits>

namespace quickmenu {
namespace {

// The font: 5 x 8 pixels per letter, printable ASCII (32 to 126), drawn for this project (no font file, no licence to carry). One letter a
// line, its 8 rows from the top separated by spaces, '#' a lit pixel. Capitals and digits use rows 0 to 6; row 7 is for the tails of
// g, j, p, q, y and the comma.
constexpr const char *kFont[95] = {
    "..... ..... ..... ..... ..... ..... ..... .....",  // space
    "..#.. ..#.. ..#.. ..#.. ..#.. ..... ..#.. .....",  // !
    ".#.#. .#.#. ..... ..... ..... ..... ..... .....",  // "
    ".#.#. .#.#. ##### .#.#. ##### .#.#. .#.#. .....",  // #
    "..#.. .#### #.#.. .###. ..#.# ####. ..#.. .....",  // $
    "##... ##..# ...#. ..#.. .#... #..## ...## .....",  // %
    ".##.. #..#. #.#.. .#... #.#.# #..#. .##.# .....",  // &
    "..#.. ..#.. ..... ..... ..... ..... ..... .....",  // '
    "...#. ..#.. .#... .#... .#... ..#.. ...#. .....",  // (
    ".#... ..#.. ...#. ...#. ...#. ..#.. .#... .....",  // )
    "..... ..#.. #.#.# .###. #.#.# ..#.. ..... .....",  // *
    "..... ..#.. ..#.. ##### ..#.. ..#.. ..... .....",  // +
    "..... ..... ..... ..... ..... .##.. ..#.. .#...",  // ,
    "..... ..... ..... ##### ..... ..... ..... .....",  // -
    "..... ..... ..... ..... ..... .##.. .##.. .....",  // .
    "..... ....# ...#. ..#.. .#... #.... ..... .....",  // /
    ".###. #...# #..## #.#.# ##..# #...# .###. .....",  // 0
    "..#.. .##.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // 1
    ".###. #...# ....# ...#. ..#.. .#... ##### .....",  // 2
    "##### ...#. ..#.. ...#. ....# #...# .###. .....",  // 3
    "...#. ..##. .#.#. #..#. ##### ...#. ...#. .....",  // 4
    "##### #.... ####. ....# ....# #...# .###. .....",  // 5
    "..##. .#... #.... ####. #...# #...# .###. .....",  // 6
    "##### ....# ...#. ..#.. .#... .#... .#... .....",  // 7
    ".###. #...# #...# .###. #...# #...# .###. .....",  // 8
    ".###. #...# #...# .#### ....# ...#. .##.. .....",  // 9
    "..... .##.. .##.. ..... .##.. .##.. ..... .....",  // :
    "..... .##.. .##.. ..... .##.. ..#.. .#... .....",  // ;
    "...#. ..#.. .#... #.... .#... ..#.. ...#. .....",  // <
    "..... ..... ##### ..... ##### ..... ..... .....",  // =
    ".#... ..#.. ...#. ....# ...#. ..#.. .#... .....",  // >
    ".###. #...# ....# ...#. ..#.. ..... ..#.. .....",  // ?
    ".###. #...# ....# .##.# #.#.# #.#.# .###. .....",  // @
    ".###. #...# #...# ##### #...# #...# #...# .....",  // A
    "####. #...# #...# ####. #...# #...# ####. .....",  // B
    ".###. #...# #.... #.... #.... #...# .###. .....",  // C
    "####. #...# #...# #...# #...# #...# ####. .....",  // D
    "##### #.... #.... ####. #.... #.... ##### .....",  // E
    "##### #.... #.... ####. #.... #.... #.... .....",  // F
    ".###. #...# #.... #.### #...# #...# .#### .....",  // G
    "#...# #...# #...# ##### #...# #...# #...# .....",  // H
    ".###. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // I
    "..### ...#. ...#. ...#. ...#. #..#. .##.. .....",  // J
    "#...# #..#. #.#.. ##... #.#.. #..#. #...# .....",  // K
    "#.... #.... #.... #.... #.... #.... ##### .....",  // L
    "#...# ##.## #.#.# #.#.# #...# #...# #...# .....",  // M
    "#...# #...# ##..# #.#.# #..## #...# #...# .....",  // N
    ".###. #...# #...# #...# #...# #...# .###. .....",  // O
    "####. #...# #...# ####. #.... #.... #.... .....",  // P
    ".###. #...# #...# #...# #.#.# #..#. .##.# .....",  // Q
    "####. #...# #...# ####. #.#.. #..#. #...# .....",  // R
    ".#### #.... #.... .###. ....# ....# ####. .....",  // S
    "##### ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // T
    "#...# #...# #...# #...# #...# #...# .###. .....",  // U
    "#...# #...# #...# #...# #...# .#.#. ..#.. .....",  // V
    "#...# #...# #...# #.#.# #.#.# #.#.# .#.#. .....",  // W
    "#...# #...# .#.#. ..#.. .#.#. #...# #...# .....",  // X
    "#...# #...# .#.#. ..#.. ..#.. ..#.. ..#.. .....",  // Y
    "##### ....# ...#. ..#.. .#... #.... ##### .....",  // Z
    ".###. .#... .#... .#... .#... .#... .###. .....",  // [
    "..... #.... .#... ..#.. ...#. ....# ..... .....",  // backslash
    ".###. ...#. ...#. ...#. ...#. ...#. .###. .....",  // ]
    "..#.. .#.#. #...# ..... ..... ..... ..... .....",  // ^
    "..... ..... ..... ..... ..... ..... ##### .....",  // _
    ".#... ..#.. ..... ..... ..... ..... ..... .....",  // `
    "..... ..... .###. ....# .#### #...# .#### .....",  // a
    "#.... #.... #.##. ##..# #...# #...# ####. .....",  // b
    "..... ..... .###. #.... #.... #...# .###. .....",  // c
    "....# ....# .##.# #..## #...# #...# .#### .....",  // d
    "..... ..... .###. #...# ##### #.... .###. .....",  // e
    "..##. .#..# .#... ###.. .#... .#... .#... .....",  // f
    "..... ..... .#### #...# #...# .#### ....# .###.",  // g
    "#.... #.... #.##. ##..# #...# #...# #...# .....",  // h
    "..#.. ..... .##.. ..#.. ..#.. ..#.. .###. .....",  // i
    "...#. ..... ..##. ...#. ...#. ...#. #..#. .##..",  // j
    "#.... #.... #..#. #.#.. ##... #.#.. #..#. .....",  // k
    ".##.. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // l
    "..... ..... ##.#. #.#.# #.#.# #.#.# #.#.# .....",  // m
    "..... ..... #.##. ##..# #...# #...# #...# .....",  // n
    "..... ..... .###. #...# #...# #...# .###. .....",  // o
    "..... ..... ####. #...# #...# ####. #.... #....",  // p
    "..... ..... .#### #...# #...# .#### ....# ....#",  // q
    "..... ..... #.##. ##..# #.... #.... #.... .....",  // r
    "..... ..... .###. #.... .###. ....# ####. .....",  // s
    ".#... .#... ###.. .#... .#... .#..# ..##. .....",  // t
    "..... ..... #...# #...# #...# #..## .##.# .....",  // u
    "..... ..... #...# #...# #...# .#.#. ..#.. .....",  // v
    "..... ..... #...# #...# #.#.# #.#.# .#.#. .....",  // w
    "..... ..... #...# .#.#. ..#.. .#.#. #...# .....",  // x
    "..... ..... #...# #...# #...# .#### ....# .###.",  // y
    "..... ..... ##### ...#. ..#.. .#... ##### .....",  // z
    "...#. ..#.. ..#.. .#... ..#.. ..#.. ...#. .....",  // {
    "..#.. ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // |
    ".#... ..#.. ..#.. ...#. ..#.. ..#.. .#... .....",  // }
    "..... ..... .#... #.#.# ...#. ..... ..... .....",  // ~
};

constexpr int kEntries = 9;
constexpr Command kCommands[kEntries] = {Command::resume, Command::settings, Command::save, Command::load, Command::look,
                                       Command::sharp_2d, Command::keys, Command::change_keys, Command::quit};
constexpr Command kRoot[] = {Command::resume,Command::settings,Command::change_keys,Command::quit};
constexpr Command kSettings[] = {Command::resolution,Command::fullscreen,Command::fps,Command::cursor,Command::aspect,Command::render_percent,Command::apply,Command::cancel};
constexpr const char *kKeys[kEntries] = {"F1", "", "F5", "F8", "F2", "", "", "", ""};
std::map<char32_t,Glyph> g_glyphs;
bool g_russian = false;
std::u32string unicode(const std::string &s) {
    std::u32string result;
    for(std::size_t at=0;at<s.size();) {
        const auto scalar=at1::utf8::next(s,at);
        result+=scalar.valid?scalar.value:U'?';at+=scalar.bytes;
    }
    return result;
}
int ui_width(const std::string &s) {
    int width=0;
    for(auto ch:unicode(s)) {
        const auto it=g_glyphs.find(ch);const int advance=it==g_glyphs.end()?12:it->second.advance;
        if(advance>std::numeric_limits<int>::max()-width)return std::numeric_limits<int>::max();
        width+=advance;
    }
    return width;
}
const char *ui(const char *ru,const char *en){return g_russian?ru:en;}
std::string settings_action_label(const Values &v) {
    if(v.recovery)return ui("Повторить восстановление","Retry restore");
    if(v.preview)return std::string(ui("Сохранить изменения (","Keep changes ("))+std::to_string(v.preview_seconds)+ui(" с)"," s)");
    if(v.save_for_restart)return ui("Сохранить для перезапуска","Save for restart");
    if(v.unchanged)return ui("Нет изменений","No changes to save");
    return ui("Применить и проверить","Apply and preview");
}
std::string settings_action_hint(const Values &v) {
    if(v.recovery)return v.confirm_key+ui(": повторить откат; Esc: повторить отмену.",": retry restore; Esc: retry cancel.");
    if(v.preview)return v.confirm_key+ui(": сохранить. Esc / потеря фокуса: откат.",": keep. Esc / focus loss: revert.");
    if(v.save_for_restart)return v.confirm_key+ui(": сохранить для перезапуска. Esc: отмена.",": save for next launch. Esc: cancel.");
    if(v.unchanged)return ui("Сначала измените настройку.","Edit a setting first.");
    return v.navigation_keys+ui(": выбор; ",": select; ")+v.confirm_key+ui(": проверить; Esc: отмена.",": preview; Esc: cancel.");
}
// Fit complete UTF-8 characters by the real glyph advances. Reserve one tile
// at the right edge because glyph ink can extend past its advance.
std::string fit_control_text(std::string text,int pixels) {
    const int limit=pixels<=24?0:pixels-24;
    // Diagnostics may contain malformed bytes. Keep surrounding characters and
    // make the measured/truncated string use the same valid byte boundaries.
    if(!at1::utf8::valid(text))text=at1::utf8::sanitize(text);
    if(ui_width(text)<=limit)return text;
    const std::string suffix="...";
    if(ui_width(suffix)>limit)return {};
    const int budget=limit-ui_width(suffix);
    int used=0;std::size_t end=0;
    // Linear in input length: long diagnostic paths must not repeatedly decode
    // the entire string once per removed character.
    while(end<text.size()){
        const auto scalar=at1::utf8::next(text,end);
        const auto glyph=g_glyphs.find(scalar.value);
        const int advance=glyph==g_glyphs.end()?12:glyph->second.advance;
        if(advance>budget-used)break;
        used+=advance;end+=scalar.bytes;
    }
    text.resize(end);
    return text+suffix;
}
constexpr int kVisibleRows = 11;  // lines of the keys page shown at once; the page scrolls
constexpr int kKeysPageChars = 58;

constexpr std::uint32_t rgba(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
}
constexpr std::uint32_t kPanel = rgba(12, 14, 20, 215), kFrame = rgba(96, 104, 124, 255), kTitle = rgba(240, 200, 110, 255),
                        kText = rgba(226, 229, 236, 255), kBar = rgba(236, 190, 88, 248), kBarText = rgba(16, 16, 20, 255),
                        kDim = rgba(140, 146, 162, 255), kBarDim = rgba(84, 62, 24, 255);

struct Canvas {
    Picture &p;
    void ui_text(int x,int y,int s,const std::string &line,std::uint32_t color) {
        for(const auto ch:unicode(line)) {
            const auto it=g_glyphs.find(ch);
            if(it==g_glyphs.end()) { text(x,y+4*s,s*2,std::string(1,ch>=32&&ch<=126?char(ch):'?'),color);x+=12*s;continue; }
            const auto &g=it->second;
            for(int row=0;row<24;++row)for(int col=0;col<24;++col){
                const int byte=g.tile[row*12+col/2];const int alpha=((col&1)?byte>>4:byte&15)*17;
                if(!alpha)continue;
                for(int dy=0;dy<s;++dy)for(int dx=0;dx<s;++dx){
                    const int px=x+col*s+dx,py=y+row*s+dy;if(px<0||px>=p.width||py<0||py>=p.height)continue;
                    auto &dest=p.rgba[py*p.width+px];
                    const unsigned a=unsigned(alpha)*(color>>24)/255,da=dest>>24,outa=a+da*(255-a)/255;
                    std::uint32_t out=outa<<24;
                    for(int shift:{0,8,16}){const unsigned src=(color>>shift)&255,dst=(dest>>shift)&255;
                        out|=(outa?(src*a+dst*da*(255-a)/255)/outa:0)<<shift;}
                    dest=out;
                }
            }
            x+=g.advance*s;
        }
    }

    void fill(int x, int y, int w, int h, std::uint32_t color) {
        const int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(p.width, x + w), y1 = std::min(p.height, y + h);
        for (int j = y0; j < y1; ++j) std::fill(p.rgba.begin() + j * p.width + x0, p.rgba.begin() + j * p.width + x1, color);
    }
    // one letter is 5 x 8 pixels of the font, each `s` x `s` screen pixels; a letter is 6 font pixels wide with its gap
    void text(int x, int y, int s, const std::string &line, std::uint32_t color) {
        for (unsigned char c : line) {
            const char *glyph = kFont[(c >= 32 && c <= 126 ? c : '?') - 32];
            for (int row = 0; row < 8; ++row)
                for (int col = 0; col < 5; ++col)
                    if (glyph[row * 6 + col] == '#') fill(x + col * s, y + row * s, s, s, color);
            x += 6 * s;
        }
    }
};

std::string entry_text(int i, const Values &v, bool quit_armed) {
    switch (kCommands[i]) {
    case Command::resume: return "Resume";
    case Command::settings: return "PC settings";
    case Command::save: return "Quick save";
    case Command::load: return "Quick load";
    case Command::look: return "Picture look:  < " + v.look + " >";

    case Command::sharp_2d: {
        static const char *const kNames[] = {"soft", "sharp", "sharpest"};
        const auto name = [](int n) { return kNames[n >= 0 && n <= 2 ? n : 1]; };
        if (v.sharp_locked) return std::string("Text and menus: ") + name(v.sharp_now) + " (set by PS2_SHARP_2D)";
        return std::string("Text and menus:  < ") + name(v.sharp_next) + " >" + (v.sharp_next != v.sharp_now ? "  at the next start" : "");
    }
    case Command::fullscreen: return std::string("Full screen: ") + (v.fullscreen ? "on" : "off");
    case Command::keys: return "Show keys";
    case Command::change_keys: return "Change keys";
    case Command::quit: return quit_armed ? "Really quit?  " + v.confirm_key + " / pad confirm again" : "Quit the game";
    default: return "";
    }
}

}  // namespace

bool bitmap_glyph(char32_t scalar, Glyph &out) {
    if (scalar < 32 || scalar >= 127) return false;
    out = {};
    const auto *pattern = kFont[scalar - 32];
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 5; ++x)
            if (pattern[y * 6 + x] == '#') {
                const auto row = (4 + 2 * y) * 12 + x;
                out.tile[row] = out.tile[row + 12] = 0xff;
            }
    return true;
}

bool configure_font(GlyphProvider provider) {
    std::map<char32_t,Glyph> next;
    for(char32_t ch=32;ch<=0x451;++ch) {
        if(ch>126 && ch!=0x401 && ch<0x410)continue;
        if(ch>0x44f && ch!=0x451)continue;
        Glyph glyph;if(!provider(ch,glyph)||glyph.advance<1||glyph.advance>24){g_glyphs.clear();g_russian=false;return false;}
        next[ch]=glyph;
    }
    g_glyphs=std::move(next);g_russian=true;return true;
}
int Menu::count() const {
    return page_ == Page::keys ? key_rows_ + 3 : page_==Page::root ? int(std::size(kRoot)) : page_==Page::settings ? int(std::size(kSettings)) : kEntries;
}
void Menu::leave_settings() { if(page_==Page::settings){page_=settings_parent_;selected_=1;quit_armed_=false;} }


void Menu::fit() {
    const int visible=public_controls()&&keys_shown_>0?keys_shown_:kVisibleRows;
    const int shown = std::min(key_rows_, visible);
    if (selected_ < key_rows_) {
        if (selected_ < top_) top_ = selected_;
        if (selected_ >= top_ + shown) top_ = selected_ - shown + 1;
    }
    top_ = std::clamp(top_, 0, std::max(0, key_rows_ - shown));
}

bool Menu::back() {
    if(page_==Page::settings){leave_settings();return true;}
    if (page_ != Page::keys) return false;
    page_ = keys_parent_;
    selected_ = keys_parent_selected_;
    capturing_ = false;
    defaults_armed_ = false;
    return true;
}

void Menu::open(bool root) {
    open_ = true;
    quit_armed_ = false;
    page_ = root ? Page::root : Page::main;
    capturing_ = false;
    defaults_armed_ = false;
    top_ = 0;keys_shown_=0;player_top_=0;player_shown_=0;entry_h_=0;
    selected_ = 0;  // always starts on Resume, so a second press of the key that opened it gives the game back
}

void Menu::move(int delta) {
    quit_armed_ = false;
    defaults_armed_ = false;
    const int n = count();
    selected_ = (selected_ + delta % n + n) % n;
    if (page_ == Page::keys) fit();
}

Command Menu::choose() {
    if (page_ == Page::keys) {
        if (selected_ < key_rows_) {
            capturing_ = true;
            return Command::key_edit;
        }
        if (selected_ == key_rows_) {
            if (!defaults_armed_) {
                defaults_armed_ = true;  // asks once
                return Command::none;
            }
            defaults_armed_ = false;
            return Command::key_defaults;
        }
        if(selected_==key_rows_+1)return Command::key_save;
        back();
        return Command::none;
    }
    const Command c = page_==Page::root ? kRoot[selected_] : page_==Page::settings ? kSettings[selected_] : kCommands[selected_];
    if(c==Command::settings){settings_parent_=page_;page_=Page::settings;selected_=0;quit_armed_=false;return c;}
    if (c == Command::change_keys) {
        keys_parent_ = page_;
        keys_parent_selected_ = selected_;
        page_ = Page::keys;
        selected_ = 0;
        top_ = 0;
        capturing_ = false;
        defaults_armed_ = false;
        return c;
    }
    if (c != Command::quit) return c;
    if (quit_armed_) return c;
    quit_armed_ = true;  // asks once
    return Command::none;
}

Command Menu::side() const {
    if (page_ == Page::keys || page_ == Page::root) return Command::none;
    if(page_==Page::settings) return selected_<int(std::size(kSettings))-2 ? kSettings[selected_] : Command::none;
    const Command c = kCommands[selected_];
    return c == Command::look || c == Command::sharp_2d || c == Command::fullscreen ? c : Command::none;
}

bool Menu::select_at(int x, int y) {
    if (page_ == Page::keys) {
        if (capturing_ || entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_) return false;
        int now = -1;
        if (y >= rows_y_ && y < rows_y_ + keys_shown_ * entry_h_) now = top_ + (y - rows_y_) / entry_h_;
        else if (y >= footer_y_ && y < footer_y_ + 3 * entry_h_) now = key_rows_ + (y - footer_y_) / entry_h_;
        if (now < 0) return false;
        if (now != selected_) defaults_armed_ = false;
        selected_ = now;
        return true;
    }
    const bool player=page_==Page::root||page_==Page::settings;
    const int visible=player?player_shown_:count();
    if (entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_ || y < entry_y_ || y >= entry_y_ + visible * entry_h_) return false;
    const int now = (player?player_top_:0)+(y - entry_y_) / entry_h_;
    if (now != selected_) quit_armed_ = false;
    selected_ = now;
    return true;
}

void Menu::draw_keys(int window_width, int window_height, const Values &values, Picture &out) {
    const std::string kTitleText = "Change keys - the game waits", kHint = values.confirm_key + " / click: change     " + values.cancel_key + " / Esc: back",
                             kFixed = "Not usable: F1 F2 F5 F8 F9 F11 (the program's)", kCapture = "Press a key or mouse button... (Esc: cancel)";
    key_rows_ = static_cast<int>(values.key_rows.size());
    fit();
    const int n = key_rows_, shown = std::min(n, kVisibleRows);
    keys_shown_ = shown;
    const int pad = 8, bar_h = 12, bar_pad = 5, label_chars = 18, keys_chars = 30;
    const int units_w = 2 * pad + 2 * bar_pad + kKeysPageChars * 6;
    const int units_h = pad + 8 + 12 + shown * bar_h + 3 + 3 * bar_h + 11 + 12 + 12 + 8 + pad;
    const int s = std::clamp(std::min(window_height * 4 / 5 / units_h, window_width * 23 / 25 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    const int frame = std::max(1, s / 2);
    c.fill(0, 0, out.width, frame, kFrame);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    c.fill(0, 0, frame, out.height, kFrame);
    c.fill(out.width - frame, 0, frame, out.height, kFrame);
    const auto fit_text = [](const std::string &t, std::size_t max) { return t.size() <= max ? t : t.substr(0, max - 3) + "..."; };
    const int text_x = (pad + bar_pad) * s, inner_w = out.width - 2 * pad * s;
    int y = pad * s;
    c.text(text_x, y, s, kTitleText, kTitle);
    if (n > shown) {
        const std::string where = std::to_string(top_ + 1) + "-" + std::to_string(top_ + shown) + " of " + std::to_string(n);
        c.text(out.width - text_x - static_cast<int>(where.size()) * 6 * s + s, y, s, where, kDim);
    }
    y += 8 * s + 6 * s;
    c.fill(pad * s, y, inner_w, std::max(1, s / 2), kFrame);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_w_ = inner_w;
    entry_h_ = bar_h * s;
    rows_y_ = out.y + y;
    const auto line = [&](int index, const std::string &left, const std::string &right) {
        const bool lit = index == selected_;
        if (lit) c.fill(pad * s, y, inner_w, bar_h * s, kBar);
        const std::uint32_t color = lit ? kBarText : kText;
        c.text(text_x, y + 2 * s, s, left, color);
        if (!right.empty()) c.text(text_x + (label_chars + 1) * 6 * s, y + 2 * s, s, fit_text(right, keys_chars), color);
        y += bar_h * s;
    };
    for (int r = 0; r < shown; ++r) {
        const int index = top_ + r;
        const Values::KeyRow &row = values.key_rows[index];
        if (index == selected_ && capturing_) line(index, kCapture, "");
        else line(index, row.label, row.keys);
    }
    y += 3 * s;
    footer_y_ = out.y + y;
    line(n, defaults_armed_ ? "Really put back default keys?  " + values.confirm_key + " again" : "Put back the default keys", "");
    line(n + 1, "Save displayed bindings", "");
    line(n + 2, "Back", "");
    y += 5 * s;
    c.fill(pad * s, y, inner_w, std::max(1, s / 2), kFrame);
    y += 6 * s;
    c.text(text_x, y, s, fit_text(values.key_note, kKeysPageChars), kTitle);
    y += 12 * s;
    c.text(text_x, y, s, kHint, kDim);
    y += 12 * s;
    c.text(text_x, y, s, kFixed, kDim);
}

void Menu::draw_public_keys(int window_width,int window_height,const Values &v,Picture &out) {
    if(window_width<=0||window_height<=0){out={};entry_h_=0;return;}
    key_rows_=int(v.key_rows.size());
    constexpr int pad=8,row=30,preferred_width=720;
    const int available_w=std::max(1,window_width*94/100),available_h=std::max(1,window_height*94/100);
    const int scale=std::clamp(std::min(available_w/preferred_width,available_h/560),1,4);
    const int width=std::min(preferred_width,available_w/scale),height=available_h/scale;
    const bool hint=height>=260,reserved=height>=350;
    const int fixed=2*pad+34+3*row+row+(hint?row:0)+(reserved?row:0);
    keys_shown_=std::min(key_rows_,std::clamp((height-fixed)/row,1,kVisibleRows));
    fit();
    const int units_h=fixed+keys_shown_*row;
    // Tiny/minimized surfaces must never leave stale interactive geometry.
    if(width<160||units_h>height){out={};entry_h_=0;return;}
    out.width=width*scale;out.height=units_h*scale;
    out.x=(window_width-out.width)/2;out.y=(window_height-out.height)/2;
    out.rgba.assign(std::size_t(out.width)*out.height,kPanel);Canvas c{out};
    c.fill(0,0,out.width,scale,kFrame);c.fill(0,out.height-scale,out.width,scale,kFrame);
    c.fill(0,0,scale,out.height,kFrame);c.fill(out.width-scale,0,scale,out.height,kFrame);
    const int inner=width-2*pad;
    const std::string position=key_rows_?std::to_string(top_+1)+"-"+std::to_string(top_+keys_shown_)+" / "+std::to_string(key_rows_):"0 / 0";
    const int position_width=ui_width(position)+24;
    const auto text=[&](int x,int y,int maximum,const std::string &line,std::uint32_t color){
        c.ui_text(x*scale,y*scale,scale,fit_control_text(line,maximum),color);
    };
    text(pad,pad,std::max(0,inner-position_width-8),ui("Управление","Controls"),kTitle);
    text(width-pad-position_width,pad,position_width,position,kDim);
    int y=pad+34;
    entry_x_=out.x+pad*scale;entry_w_=inner*scale;entry_h_=row*scale;rows_y_=out.y+y*scale;
    const int label_width=std::min(250,inner*45/100),gap=12;
    const auto line=[&](int index,const std::string &left,const std::string &right,bool columns){
        const bool selected=index==selected_;
        if(selected)c.fill(pad*scale,y*scale,entry_w_,entry_h_,kBar);
        const auto color=selected?kBarText:kText;
        text(pad,y+2,columns?label_width:inner,left,color);
        if(columns)text(pad+label_width+gap,y+2,inner-label_width-gap,right,color);
        y+=row;
    };
    for(int r=0;r<keys_shown_;++r){
        const int index=top_+r;
        if(index==selected_&&capturing_)
            line(index,ui("Нажмите клавишу или кнопку мыши","Press a key or mouse button"),"",false);
        else line(index,v.key_rows[index].label,v.key_rows[index].keys,true);
    }
    footer_y_=out.y+y*scale;
    line(key_rows_,defaults_armed_?v.confirm_key+ui(": подтвердить сброс",": confirm defaults"):ui("Вернуть стандартные кнопки","Restore default bindings"),"",false);
    line(key_rows_+1,ui("Сохранить показанные кнопки","Save displayed bindings"),"",false);
    line(key_rows_+2,ui("Назад","Back"),"",false);
    text(pad,y+2,inner,v.key_note,kTitle);y+=row;
    if(hint){text(pad,y+2,inner,capturing_?ui("Esc: отменить назначение","Esc: cancel binding capture"):v.confirm_key+ui(" / щелчок: изменить; Esc: назад"," / click: change; Esc: back"),kDim);y+=row;}
    if(reserved)text(pad,y+2,inner,ui("Заняты программой: F1 F2 F5 F8 F9 F11","Reserved: F1 F2 F5 F8 F9 F11"),kDim);
}

void Menu::draw_player(int window_width,int window_height,const Values &v,Picture &out) {
    const bool settings=page_==Page::settings;
    std::vector<std::string> rows,foot;
    const std::string title=settings?ui("Настройки PC - игра на паузе","PC settings - game paused"):"Ar tonelico - PC";
    if(!settings) {
        rows={ui("К игре","Continue to game"),ui("Настройки","Settings"),ui("Управление","Controls"),quit_armed_?ui("Выйти? Подтвердите ещё раз","Quit? Confirm again"):ui("Выход","Exit")};
        foot={ui("Это меню PC, не выбор New Game / Load.","This PC menu does not select New Game / Load."),
              ui("Далее используйте исходное меню игры.","Continue using the original game menu."),
              ui("Настройки доступны и во время игры.","Settings are also available during gameplay.")};
    } else {
        const auto &d=v.video;
        const std::string raster=d.render_percent?std::to_string(d.render_percent)+"%"+
            (d.render_percent>100?ui(" (цель суперсэмпл.)"," (supersample target)"):
             d.render_percent<100?ui(" (апскейл)"," (upscale)"):ui(" (по области вывода)"," (fitted output)")):
            std::to_string(d.scale)+ui("x (старый режим)","x (legacy)");
        rows={std::string(ui("Размер окна: < ","Window size: < "))+std::to_string(d.width)+" x "+std::to_string(d.height)+" >",
              std::string(ui("Режим: < ","Mode: < "))+(d.fullscreen?ui("Полный экран без рамки","Borderless desktop fullscreen"):ui("Оконный","Windowed"))+" >",
              std::string(ui("Лимит вывода FPS: < ","Output FPS cap: < "))+(d.fps?std::to_string(d.fps):ui("Без лимита","Unlimited"))+" >",
              std::string(ui("Масштаб курсора: < ","Cursor scale: < "))+(d.cursor?std::to_string(d.cursor)+"%":ui("Авто","Auto"))+" >",
              std::string(ui("Формат: < ","Aspect: < "))+(d.widescreen?ui("16:9 (частично)","16:9 (partial)"):ui("4:3 (классика)","4:3 (classic)"))+(v.aspect_pending?" > *":" >"),
              std::string(ui("Рендер: < ","Render: < "))+raster+(v.render_pending?" > *":" >"),
              settings_action_label(v),
              ui("Отмена / Назад","Cancel / Back")};
        foot={ui("Формат и рендер: при запуске. * Изменено.","Aspect and raster: restart. * Changed."),
              ui("Рендер: % ширины и высоты области игры при запуске.","Render % targets fitted width and height at startup."),
              ui("Полный экран = размер рабочего стола, не смена режима.","Fullscreen uses desktop size, not a display mode switch."),
              ui("FPS вывода не меняет скорость игры (~60 Hz).","Output cap does not change game speed (~60 Hz)."),
              ui("Язык: в настройках ПК игры.","Language: in the game's PC settings."),
              settings_action_hint(v),
              v.persistent?ui("Сохранение: user-data/player-settings.ini","Store: user-data/player-settings.ini"):
                           ui("Нет передачи настроек от штатного запуска.","No validated settings handoff from launcher.")};
        if(!v.settings_note.empty())foot.push_back(v.settings_note);
    }
    foot.push_back(v.confirm_key+": OK    "+v.cancel_key+ui(" / Esc: назад"," / Esc: back"));
    if(window_width<=0||window_height<=0){out={};entry_h_=0;player_shown_=0;return;}
    int width=ui_width(title);
    for(const auto &line:rows)width=std::max(width,ui_width(line));
    // A path/error must not change the entire panel's scale or push controls
    // offscreen. Fixed explanatory text still contributes to preferred width.
    for(const auto &line:foot)if(line!=v.settings_note)width=std::max(width,ui_width(line));
    constexpr int pad=16,row=30,header=2*pad+36;
    const int preferred=std::clamp(width+2*pad+24,320,960); // fit_control_text reserves one tile at the right edge
    const int full_height=header+int(rows.size()+foot.size())*row;
    const int available_w=std::max(1,window_width*94/100),available_h=std::max(1,window_height*94/100);
    const int s=std::clamp(std::min(available_w/preferred,available_h/full_height),1,4);
    const int units_w=std::min(preferred,available_w/s),height=available_h/s;
    const int reserve=foot.empty()?0:row;
    if(units_w<160||height<header+row+reserve){out={};entry_h_=0;player_shown_=0;return;}
    player_shown_=std::min(int(rows.size()),(height-header-reserve)/row);
    if(selected_<player_top_)player_top_=selected_;
    if(selected_>=player_top_+player_shown_)player_top_=selected_-player_shown_+1;
    player_top_=std::clamp(player_top_,0,std::max(0,int(rows.size())-player_shown_));
    const int foot_count=std::min(int(foot.size()),(height-header-player_shown_*row)/row);
    std::vector<std::string> visible_foot;
    if(foot_count==int(foot.size()))visible_foot=foot;
    else {
        // Keep the actual error/preview status and navigation hint before
        // lower-priority explanatory lines when the surface is short.
        const auto add=[&](const std::string &line){
            if(int(visible_foot.size())<foot_count&&std::find(visible_foot.begin(),visible_foot.end(),line)==visible_foot.end())visible_foot.push_back(line);
        };
        if(!v.settings_note.empty())add(v.settings_note);
        if(!foot.empty())add(foot.back());
        for(const auto &line:foot)add(line);
    }
    const int units_h=header+(player_shown_+int(visible_foot.size()))*row;
    out.width=units_w*s;out.height=units_h*s;out.x=(window_width-out.width)/2;out.y=(window_height-out.height)/2;
    out.rgba.assign(std::size_t(out.width)*out.height,kPanel);Canvas c{out};
    c.fill(0,0,out.width,s,kFrame);c.fill(0,out.height-s,out.width,s,kFrame);c.fill(0,0,s,out.height,kFrame);c.fill(out.width-s,0,s,out.height,kFrame);
    const int inner=units_w-2*pad;
    const std::string position=player_shown_<int(rows.size())?
        std::to_string(player_top_+1)+"-"+std::to_string(player_top_+player_shown_)+" / "+std::to_string(rows.size()):"";
    const int position_width=position.empty()?0:ui_width(position)+24;
    c.ui_text(pad*s,pad*s,s,fit_control_text(title,inner-(position.empty()?0:position_width+8)),kTitle);
    if(!position.empty())c.ui_text((units_w-pad-position_width)*s,pad*s,s,fit_control_text(position,position_width),kDim);
    int y=(pad+36)*s;
    entry_x_=out.x+pad*s;entry_y_=out.y+y;entry_w_=inner*s;entry_h_=row*s;
    for(int r=0;r<player_shown_;++r){const int i=player_top_+r;const bool lit=i==selected_;if(lit)c.fill(pad*s,y,entry_w_,entry_h_,kBar);c.ui_text(pad*s,y+2*s,s,fit_control_text(rows[i],inner),lit?kBarText:kText);y+=entry_h_;}
    for(const auto &line:visible_foot){c.ui_text(pad*s,y+2*s,s,fit_control_text(line,inner),!v.settings_note.empty()&&line==v.settings_note?kTitle:kDim);y+=row*s;}

}
void Menu::draw_access(int window_width,int window_height,Picture &out) {
    const std::string line=ui("Настройки PC: щелчок / F1 / Guide","PC settings: click / F1 / Guide");
    const int s=std::clamp(window_height/720,1,3);
    out.width=(ui_width(line)+16)*s;out.height=32*s;out.x=std::max(0,(window_width-out.width)/2);out.y=8*s;
    out.rgba.assign(std::size_t(out.width)*out.height,kPanel);Canvas c{out};c.ui_text(8*s,4*s,s,line,kTitle);
}

void Menu::draw(int window_width, int window_height, const Values &values, Picture &out) {
    if(page_==Page::root||page_==Page::settings){draw_player(window_width,window_height,values,out);return;}
    if (page_ == Page::keys) {
        if(public_controls())draw_public_keys(window_width,window_height,values,out);
        else draw_keys(window_width, window_height, values, out);
        return;
    }
    const std::string kTitleText = "Quick menu - the game waits", kHint = values.confirm_key+": OK    F1 / Esc / "+values.cancel_key+": back";
    std::string lines[kEntries];
    std::size_t chars = std::max(kTitleText.size(), kHint.size());
    for (int i = 0; i < kEntries; ++i) {
        lines[i] = entry_text(i, values, quit_armed_);
        chars = std::max(chars, lines[i].size() + 5);  // room for the dim key at the right end
    }
    // everything in font pixels first; one font pixel is `s` window pixels, as big as fits in about 80 % of the window
    const int pad = 8, bar_h = 14, bar_pad = 5;
    const int units_w = 2 * pad + 2 * bar_pad + static_cast<int>(chars) * 6;
    const int units_h = pad + 8 + 12 + kEntries * bar_h + 11 + 8 + pad;
    const int s = std::clamp(std::min(window_height * 4 / 5 / units_h, window_width * 23 / 25 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    const int frame = std::max(1, s / 2);
    c.fill(0, 0, out.width, frame, kFrame);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    c.fill(0, 0, frame, out.height, kFrame);
    c.fill(out.width - frame, 0, frame, out.height, kFrame);
    int y = pad * s;
    c.text((pad + bar_pad) * s, y, s, kTitleText, kTitle);
    y += 8 * s + 6 * s;
    c.fill(pad * s, y, out.width - 2 * pad * s, std::max(1, s / 2), kFrame);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_y_ = out.y + y;
    entry_w_ = out.width - 2 * pad * s;
    entry_h_ = bar_h * s;
    for (int i = 0; i < kEntries; ++i) {
        const bool lit = i == selected_;
        if (lit) c.fill(pad * s, y, out.width - 2 * pad * s, bar_h * s, kBar);
        c.text((pad + bar_pad) * s, y + 3 * s, s, lines[i], lit ? kBarText : kText);
        const std::string key = kKeys[i];
        c.text(out.width - (pad + bar_pad) * s - static_cast<int>(key.size()) * 6 * s + s, y + 3 * s, s, key, lit ? kBarDim : kDim);
        y += bar_h * s;
    }
    y += 5 * s;
    c.fill(pad * s, y, out.width - 2 * pad * s, std::max(1, s / 2), kFrame);
    y += 6 * s;
    c.text((pad + bar_pad) * s, y, s, kHint, kDim);
}

void Menu::draw_note(int window_width, int window_height, const std::string &text, Picture &out) {
    const int pad = 5;
    const int units_w = 2 * pad + static_cast<int>(text.size()) * 6, units_h = 2 * pad + 8;
    const int s = std::clamp(std::min(window_height / 240, window_width * 9 / 10 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, window_height / 20);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    const int frame = std::max(1, s / 2);
    c.fill(0, 0, out.width, frame, kFrame);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    c.fill(0, 0, frame, out.height, kFrame);
    c.fill(out.width - frame, 0, frame, out.height, kFrame);
    c.text(pad * s, pad * s, s, text, kTitle);
}

}  // namespace quickmenu
