#pragma once

// The quick menu (F1, or Select then Start / Guide on a controller): a panel drawn over the game picture in the window, while the game
// waits. This file only knows the entries, the highlight and how the panel looks; host/window.cpp opens it, holds the game, feeds it the
// keys and does what an entry asks for. The panel is a picture made here on the CPU (a built-in 5 x 8 pixel font, our own), which the
// window lays over the game's picture: the WebGPU present pass (runtime/src/gs/gpu/overlay.hpp) or the SDL renderer. The game itself,
// its saved pictures and its save states never see it.

#include <cstdint>
#include <array>
#include <functional>
#include "at1_player_settings.hpp"
#include <string>
#include <vector>

namespace quickmenu {

enum class Command {
    none, resume, save, load, look, scale, sharp_2d, fullscreen, keys, quit,
    settings, resolution, fps, cursor, apply, cancel,
    change_keys,   // the main menu's entry that opens the keys page (the menu switches page by itself)
    key_edit,      // keys page: the highlighted line waits for a key (capturing() is true from now on)
    key_defaults,  // keys page: put back the default keys (asked once, like Quit)
    key_save       // explicitly retry saving the displayed in-memory bindings
};

// What the entries show; the window fills it in before each drawing.
// The existing private native font supplies 24x24 nibble-alpha tiles; no GUI runtime.
struct Glyph { std::array<std::uint8_t, 288> tile{}; int advance=12; };
using GlyphProvider = std::function<bool(char32_t, Glyph &)>;
bool configure_font(GlyphProvider provider); // prewarms ASCII + RU, false => honest English bitmap fallback

struct Values {
    at1_player_settings::Video video;
    bool preview = false, persistent = false, recovery = false;
    int preview_seconds = 0;
    std::string settings_note;
    std::string language = "japanese", hd;

    std::string look;       // "Sharp + smooth edges"
    int scale_now = 1;      // the inner resolution the game runs at
    int scale_next = 1;     // the one written in keys.ini for the next start
    bool scale_locked = false;  // PS2_SCALE is set: keys.ini does not count
    int sharp_now = 1, sharp_next = 1;  // the 2D art filter (0 soft, 1 sharp, 2 sharpest): this run's, and keys.ini's for the next start
    bool sharp_locked = false;  // PS2_SHARP_2D is set
    bool fullscreen = false;
    // the keys page: one row per button (label and its keys, in the order of keys.ini) and a message line (what the last change did)
    struct KeyRow {
        std::string label, keys;
    };
    std::vector<KeyRow> key_rows;
    std::string key_note;
    std::string confirm_key="Enter",cancel_key="Esc",navigation_keys="Arrows";
};

// The panel: straight (not premultiplied) RGBA, one std::uint32_t per pixel with red in the low byte, placed at x, y in window pixels.
struct Picture {
    std::vector<std::uint32_t> rgba;
    int width = 0, height = 0, x = 0, y = 0;
};

class Menu {
public:
    bool is_open() const { return open_; }
    void open(bool root = false);
    void close() { open_ = false; entry_h_ = 0; }
    void move(int delta);                      // up (-1) and down (+1), round at the ends
    Command choose();                          // Enter, Cross, a click: what the highlighted entry does (Quit asks once: the first time it only arms itself)
    Command side() const;                      // left and right: the entries that go through values (look, resolution), else none
    bool quit_armed() const { return quit_armed_; }
    bool select_at(int x, int y);
    // --- the keys page (Change keys): the same panel, one line per button ---
    bool on_keys_page() const { return page_ == Page::keys; }
    bool on_settings_page() const { return page_ == Page::settings; }
    bool on_root_page() const { return page_ == Page::root; }
    bool public_controls() const { return page_ == Page::keys && keys_parent_ == Page::root; }
    void leave_settings();
    static void draw_access(int window_width, int window_height, Picture &out);

    void set_key_rows(int count) { key_rows_ = count; }  // how many lines the page has (the window knows)
    bool capturing() const { return capturing_; }        // a line waits for the next key or mouse button
    int key_row() const { return selected_; }            // the highlighted line (a button of the controller, in the order of keys.ini)
    void stop_capture() { capturing_ = false; }
    bool back();                                         // from the keys page to the main page; false when already there              // the mouse: highlight the entry under the pointer (window pixels); false when none is
    void draw(int window_width, int window_height, const Values &values, Picture &out);
    // A small panel with one line of text at the top of the window (for a few seconds after the menu is closed: "Saved", "Loaded")
    static void draw_note(int window_width, int window_height, const std::string &text, Picture &out);

private:
    bool open_ = false;
    int selected_ = 0;
    bool quit_armed_ = false;  // Quit was chosen once; the next Enter ends the game, anything else takes it back
    enum class Page { main, keys, root, settings } page_ = Page::main, settings_parent_ = Page::main, keys_parent_ = Page::main;
    int keys_parent_selected_ = 0; // restore the originating public/debug entry
    int key_rows_ = 0, top_ = 0;  // keys page: number of lines, first line shown
    int keys_shown_ = 0;       // lines the last drawing showed
    bool capturing_ = false;
    bool defaults_armed_ = false;  // "Put back the default keys" was chosen once
    void fit();                // scrolls the keys page so that the highlighted line is shown
    int count() const;         // lines that can be highlighted on the current page
    void draw_keys(int window_width, int window_height, const Values &values, Picture &out);
    void draw_public_keys(int window_width,int window_height,const Values &values,Picture &out);
    void draw_player(int window_width, int window_height, const Values &values, Picture &out);
    int rows_y_ = 0, footer_y_ = 0;
    int player_top_=0,player_shown_=0;
    // where the last drawing put the entries, for the mouse
    int entry_x_ = 0, entry_y_ = 0, entry_w_ = 0, entry_h_ = 0;
};

}  // namespace quickmenu
