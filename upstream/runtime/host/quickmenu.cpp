#include "quickmenu.hpp"
#include "at1_utf8.hpp"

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

constexpr int kEntries = 8;
constexpr Command kCommands[kEntries] = {Command::resume, Command::save, Command::load, Command::look,
                                       Command::sharp_2d, Command::keys, Command::change_keys, Command::quit};
constexpr const char *kKeys[kEntries] = {"F1", "F5", "F8", "F2", "", "", "", ""};
std::map<char32_t,Glyph> g_glyphs;
bool g_russian = false;
template<class Visit> void visit_text(std::string_view text,Visit &&visit) {
    for(std::size_t at=0;at<text.size();) {
        const auto scalar=at1::utf8::next(text,at);
        visit(scalar.valid?scalar.value:U'?');
        at+=scalar.bytes;
    }
}
int ui_width(std::string_view text) {
    int width=0;
    visit_text(text,[&](char32_t ch) {
        const auto it=g_glyphs.find(ch);
        const int advance=it==g_glyphs.end()?12:it->second.advance;
        width+=std::min(advance,std::numeric_limits<int>::max()-width);
    });
    return width;
}
int bitmap_width(std::string_view text) {
    int width=0;
    visit_text(text,[&](char32_t) { width+=std::min(6,std::numeric_limits<int>::max()-width); });
    return width;
}
const char *ui(const char *ru,const char *en){return g_russian?ru:en;}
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

constexpr std::uint32_t rgba(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
}
constexpr std::uint32_t kPanel = rgba(12, 14, 20, 215), kFrame = rgba(96, 104, 124, 255), kTitle = rgba(240, 200, 110, 255),
                        kText = rgba(226, 229, 236, 255), kBar = rgba(236, 190, 88, 248), kBarText = rgba(16, 16, 20, 255),
                        kDim = rgba(140, 146, 162, 255), kBarDim = rgba(84, 62, 24, 255);

struct Canvas {
    Picture &p;
    void ui_text(int x,int y,int s,const std::string &line,std::uint32_t color) {
        visit_text(line,[&](char32_t ch) {
            const auto it=g_glyphs.find(ch);
            if(it==g_glyphs.end()) { bitmap_letter(x,y+4*s,s*2,ch,color);x+=12*s;return; }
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
        });
    }

    void fill(int x, int y, int w, int h, std::uint32_t color) {
        const int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(p.width, x + w), y1 = std::min(p.height, y + h);
        for (int j = y0; j < y1; ++j) std::fill(p.rgba.begin() + j * p.width + x0, p.rgba.begin() + j * p.width + x1, color);
    }
    // one letter is 5 x 8 pixels of the font, each `s` x `s` screen pixels; a letter is 6 font pixels wide with its gap
    void bitmap_letter(int x,int y,int s,char32_t ch,std::uint32_t color) {
        const char *glyph=kFont[(ch>=32 && ch<=126 ? ch : U'?')-32];
        for (int row=0;row<8;++row)
            for (int col=0;col<5;++col)
                if (glyph[row*6+col]=='#') fill(x+col*s,y+row*s,s,s,color);
    }
    void text(int x,int y,int s,std::string_view line,std::uint32_t color) {
        visit_text(line,[&](char32_t ch) {bitmap_letter(x,y,s,ch,color);x+=6*s;});
    }
    void menu_text(bool configured,int x,int y,int s,const std::string &line,std::uint32_t color) {
        if (configured) ui_text(x,y,s,line,color);
        else text(x,y,s,line,color);
    }
};

std::string entry_text(int i,const Values &v,bool quit_armed,bool localized) {
    const auto label=[localized](const char *ru,const char *en){ return localized ? ru : en; };
    switch (kCommands[i]) {
    case Command::resume: return label("Продолжить","Resume");
    case Command::save: return label("Быстрое сохранение","Quick save");
    case Command::load: return label("Быстрая загрузка","Quick load");
    case Command::look: return std::string(label("Вид изображения:  < ","Picture look:  < ")) + v.look + " >";

    case Command::sharp_2d: {
        const char *const kNames[] = {label("мягко","soft"),label("чётко","sharp"),label("очень чётко","sharpest")};
        const auto name = [&](int n) { return kNames[n >= 0 && n <= 2 ? n : 1]; };
        if (v.sharp_locked) return std::string(label("Текст и меню: ","Text and menus: ")) + name(v.sharp_now) + label(" (PS2_SHARP_2D)"," (set by PS2_SHARP_2D)");
        return std::string(label("Текст и меню:  < ","Text and menus:  < ")) + name(v.sharp_next) + " >" + (v.sharp_next != v.sharp_now ? label("  после перезапуска","  at the next start") : "");
    }
    case Command::keys: return label("Показать кнопки","Show keys");
    case Command::change_keys: return label("Настроить кнопки","Change keys");
    case Command::quit: return quit_armed ? std::string(label("Выйти?  ","Really quit?  ")) + v.confirm_key + label(" / кнопка подтверждения ещё раз"," / pad confirm again") : label("Выйти из игры","Quit the game");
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
std::string_view player_text(std::string_view english, std::string_view russian) {
    return g_russian && !russian.empty() ? russian : english;
}
int Menu::count() const {
    return page_ == Page::keys ? key_rows_ + 3 : kEntries;
}
void Menu::fit() {
    const int visible=keys_shown_>0?keys_shown_:kVisibleRows;
    const int shown = std::min(key_rows_, visible);
    if (selected_ < key_rows_) {
        if (selected_ < top_) top_ = selected_;
        if (selected_ >= top_ + shown) top_ = selected_ - shown + 1;
    }
    top_ = std::clamp(top_, 0, std::max(0, key_rows_ - shown));
}

bool Menu::back() {
    if (page_ != Page::keys) return false;
    page_ = Page::main;
    selected_ = keys_parent_selected_;
    capturing_ = false;
    defaults_armed_ = false;
    return true;
}

void Menu::open() {
    open_ = true;
    quit_armed_ = false;
    page_ = Page::main;
    capturing_ = false;
    defaults_armed_ = false;
    top_ = 0;keys_shown_=0;entry_h_=0;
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
    const Command c = kCommands[selected_];
    if (c == Command::change_keys) {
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
    if (page_ == Page::keys) return Command::none;
    const Command c = kCommands[selected_];
    return c == Command::look || c == Command::sharp_2d ? c : Command::none;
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
    const int visible=count();
    if (entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_ || y < entry_y_ || y >= entry_y_ + visible * entry_h_) return false;
    const int now = (y - entry_y_) / entry_h_;
    if (now != selected_) quit_armed_ = false;
    selected_ = now;
    return true;
}

namespace {
int fit_panel(int width,int height,int units_w,int units_h,int max_scale) noexcept {
    if (width <= 0 || height <= 0 || units_w <= 0 || units_h <= 0) return 0;
    return std::min({width / units_w,height / units_h,max_scale});
}
} // namespace

void Menu::draw_keys(int window_width,int window_height,const Values &v,Picture &out) {
    if(window_width<=0||window_height<=0){out={};entry_h_=0;return;}
    key_rows_=int(v.key_rows.size());
    constexpr int pad=8,row=30,preferred_width=720;
    const int available_w=int(std::int64_t(window_width)*94/100),available_h=int(std::int64_t(window_height)*94/100);
    const int scale=std::clamp(std::min(available_w/preferred_width,available_h/560),1,4);
    const int width=std::min(preferred_width,available_w/scale),height=available_h/scale;
    const bool hint=height>=260,reserved=height>=350;
    const int fixed=2*pad+34+3*row+row+(hint?row:0)+(reserved?row:0);
    keys_shown_=std::min(key_rows_,std::clamp((height-fixed)/row,1,kVisibleRows));
    fit();
    const int units_h=fixed+keys_shown_*row;
    // Tiny/minimized surfaces must never leave stale interactive geometry.
    if(width<160 || !fit_panel(available_w,available_h,width,units_h,scale) || units_h>height){out={};entry_h_=0;return;}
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

void Menu::draw(int window_width, int window_height, const Values &values, Picture &out) {
    entry_x_=entry_y_=entry_w_=entry_h_=rows_y_=footer_y_=0;
    if (window_width <= 0 || window_height <= 0) { out={}; return; }
    if (page_ == Page::keys) {
        draw_keys(window_width, window_height, values, out);
        return;
    }
    const int pad=8,bar_pad=5;
    bool configured=g_russian;
    auto width=configured ? ui_width : bitmap_width;
    int ink_height=8,overhang=0,bar_h=14,units_w=0,units_h=0;
    std::string lines[kEntries],title,hint;
    const auto layout=[&] {
        const auto label=[&](const char *ru,const char *en){return configured ? ru : en;};
        width=configured ? ui_width : bitmap_width;
        ink_height=configured ? 24 : 8;
        overhang=configured ? 24 : 0;
        bar_h=ink_height+6;
        title=label("Быстрое меню: игра на паузе","Quick menu - the game waits");
        hint=values.confirm_key+": OK    F1 / Esc / "+values.cancel_key+label(": назад",": back");
        std::int64_t line_width=std::max(width(title),width(hint));
        for (int i=0;i<kEntries;++i) {
            lines[i]=entry_text(i,values,quit_armed_,configured);
            const int key_width=width(kKeys[i]);
            line_width=std::max(line_width,std::int64_t(width(lines[i]))+
                (configured ? (key_width ? key_width+24+overhang : 0) : 30));
        }
        if (line_width>std::numeric_limits<int>::max()-2*pad-2*bar_pad-overhang) return false;
        units_w=2*pad+2*bar_pad+static_cast<int>(line_width)+overhang;
        units_h=pad+ink_height+12+kEntries*bar_h+11+ink_height+pad;
        return fit_panel(window_width,window_height,units_w,units_h,6)>0;
    };
    // Keep the original compact menu available if the larger font cannot fit.
    if (!layout()) {
        if (!configured) {out={};return;}
        configured=false;
        if (!layout()) {out={};return;}
    }
    const int s = std::max(1,fit_panel(int(std::int64_t(window_width)*23/25),
                                      int(std::int64_t(window_height)*4/5),units_w,units_h,6));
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
    c.menu_text(configured,(pad+bar_pad)*s,y,s,title,kTitle);
    y += (ink_height+6)*s;
    c.fill(pad * s, y, out.width - 2 * pad * s, std::max(1, s / 2), kFrame);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_y_ = out.y + y;
    entry_w_ = out.width - 2 * pad * s;
    entry_h_ = bar_h * s;
    for (int i = 0; i < kEntries; ++i) {
        const bool lit = i == selected_;
        if (lit) c.fill(pad * s, y, out.width - 2 * pad * s, bar_h * s, kBar);
        c.menu_text(configured,(pad+bar_pad)*s,y+3*s,s,lines[i],lit?kBarText:kText);
        const std::string key = kKeys[i];
        c.menu_text(configured,out.width-(pad+bar_pad+width(key)+overhang-1)*s,y+3*s,s,key,lit?kBarDim:kDim);
        y += bar_h * s;
    }
    y += 5 * s;
    c.fill(pad * s, y, out.width - 2 * pad * s, std::max(1, s / 2), kFrame);
    y += 6 * s;
    c.menu_text(configured,(pad+bar_pad)*s,y,s,hint,kDim);
}

void Menu::draw_note(int window_width, int window_height, const std::string &text, Picture &out) {
    const int pad = 5;
    const bool configured=g_russian && std::any_of(text.begin(),text.end(),[](unsigned char c){return c>=128;});
    const int ink_height=configured ? 24 : 8;
    const int overhang=configured ? 24 : 0;
    const int width=configured ? ui_width(text) : bitmap_width(text);
    if (window_width<=0 || window_height<=0 ||
        width>std::numeric_limits<int>::max()-2*pad-overhang) {out={};return;}
    const int units_w=2*pad+width+overhang,units_h=2*pad+ink_height;
    const int y=window_height/20;
    if (!fit_panel(window_width,window_height-y,units_w,units_h,6)) {out={};return;}
    const int s = std::max(1,std::min(window_height/240,
        fit_panel(int(std::int64_t(window_width)*9/10),window_height-y,units_w,units_h,6)));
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
    c.menu_text(configured,pad*s,pad*s,s,text,kTitle);
}

}  // namespace quickmenu
