#include "window.hpp"
#include "window/session.hpp"
#include "window/controls_internal.hpp"
#include "window/audio.hpp"
#include "presentation.hpp"
#include "ps2/native_video.hpp"
#include "ps2/os.hpp"
#include <SDL_syswm.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

namespace host_window { SDL_Window *g_window = nullptr; }
using namespace host_window;

bool open_window(bool fullscreen) {
    int cursor_scale=0, present_fps=60;
    if (!at1_host_input::Cursor::parse_scale(std::getenv("PS2_CURSOR_SCALE"),cursor_scale)) {
        std::fprintf(stderr,"[cursor] PS2_CURSOR_SCALE must be auto, 100, 150 or 200\n");
        return false;
    }
    if (!host_presentation::parse_limit(std::getenv("PS2_PRESENT_FPS"),present_fps)) {
        std::fprintf(stderr,"[present] PS2_PRESENT_FPS must be a decimal integer in 0..2147483647 (0 = unlimited presentation)\n");
        return false;
    }
    g_cursor.set_scale(cursor_scale);
    host_presentation::boundary.configure(present_fps);
    std::fprintf(stderr,"[present] maximum %d FPS (0 = unlimited); independent of EE/audio pacing and PS2_NO_LIMIT\n",present_fps);
    ps2::native_video::Initial video;
    if (const char *error = ps2::native_video::initial(std::getenv("PS2_WINDOW_WIDTH"), std::getenv("PS2_WINDOW_HEIGHT"),
            std::getenv("PS2_FULLSCREEN"), ps2::g_options.widescreen, fullscreen, video)) {
        std::fprintf(stderr, "[video] %s\n", error);
        return false;
    }
    fullscreen = video.fullscreen;
    g_settings.current.width=video.width;g_settings.current.height=video.height;g_settings.current.fullscreen=fullscreen;
    g_settings.current.widescreen=ps2::g_options.widescreen;
    g_settings.current.language=at1_player_settings::language(ps2::os::env("PS2_PLAYER_LANGUAGE"));
    g_settings.russian_available=ps2::os::env("PS2_PLAYER_RU_AVAILABLE")=="1";
    g_settings.current.wall_textures = at1_player_settings::wall_textures(ps2::os::env("PS2_PLAYER_WALL_TEXTURES"));
    g_settings.current.soundtrack = at1_player_settings::soundtrack(ps2::os::env("PS2_PLAYER_SOUNDTRACK"));
    g_settings.current.fps=present_fps;g_settings.current.cursor=cursor_scale;
    g_settings.current.audio_mode=ps2::os::env("PS2_AUDIO_STRETCH")=="0"?1:0;
    g_settings.current.audio_device=ps2::os::env("PS2_AUDIO_DEVICE");
    try{at1_player_settings::valid_audio_device(g_settings.current.audio_device);g_settings.current.audio_device_known=true;}catch(...){g_settings.current.audio_device_known=false;}
    g_settings.current.audio_background=ps2::os::env("PS2_AUDIO_BACKGROUND")=="mute"?1:0;
    g_settings.current.audio_buffer=1024;
    for(const int frames:at1_player_settings::audio_buffers)
        if(ps2::os::env("PS2_AUDIO_BUFFER")==std::to_string(frames))g_settings.current.audio_buffer=frames;
    const auto mode=ps2::os::env("PS2_PRESENT_MODE");
    const auto found_mode=std::find(at1_player_settings::presentation_modes.begin(),at1_player_settings::presentation_modes.end(),mode);
    g_settings.current.present_mode=found_mode==at1_player_settings::presentation_modes.end()?0:int(found_mode-at1_player_settings::presentation_modes.begin());
    int latency=0;
    if(const char* value=std::getenv("PS2_FRAME_LATENCY"))if(!host_presentation::parse_limit(value,latency)||latency>8)latency=0;
    g_settings.current.frame_latency=latency;
    try {
        const auto handoff=ps2::os::env("PS2_PLAYER_SETTINGS");
        if(!handoff.empty()) {
            const auto path=ps2::os::path(handoff).lexically_normal();
            const auto expected=(ps2::os::path(ps2::g_options.user_data_dir)/"player-settings.ini").lexically_normal();
            at1_player_settings::require(path.is_absolute()&&path==expected,"settings handoff must be game-dir/player-settings.ini");
            at1_player_settings::no_reparse(path);g_settings.path=path;
            g_settings.expected=at1_player_settings::read_player(path);
            // Show what is persisted, not an ephemeral CLI override from this run.
            if(const auto i=g_settings.expected.find("textures");i!=g_settings.expected.end())g_settings.current.texture_pack=i->second;
            if(const auto i=g_settings.expected.find("music_pack");i!=g_settings.expected.end())g_settings.current.music_pack=i->second;
        }
    }catch(const std::exception &e){std::fprintf(stderr,"[settings] %s\n",e.what());return false;}
    if (!g_settings.path.empty()) load_pc_settings_text(g_settings.path);

    const std::string script = ps2::os::env("PS2_PAD_SCRIPT"), pad_log = ps2::os::env("PS2_PAD_LOG");
    configure_audio_notices();
    g_pad_log = !pad_log.empty() && pad_log != "0";
    if (!script.empty()) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    const std::unique_ptr<char, decltype(&SDL_free)> base_path(SDL_GetBasePath(), SDL_free);
    if (!base_path) {
        std::fprintf(stderr, "[settings] Cannot resolve the executable directory: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }
    try {
        ps2::at1_system_menu::prepare_pc_font(ps2::os::path(base_path.get()));
        quickmenu::use_font(ps2::at1_system_menu::bundled_pc_glyph, russian_text_active());
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[settings] Cannot prepare the bundled settings font: %s\n", error.what());
        SDL_Quit();
        return false;
    }
    // button layouts for pads SDL does not know by itself: a gamecontrollerdb.txt next to ps2run (SDL_GAMECONTROLLERCONFIG_FILE
    // and SDL_GAMECONTROLLERCONFIG work too)
    {
        const std::string db = std::string(base_path.get()) + "gamecontrollerdb.txt";
        if (SDL_RWops *file = SDL_RWFromFile(db.c_str(), "rb")) std::fprintf(stderr, "[pad] %d button layouts from %s\n", SDL_GameControllerAddMappingsFromRW(file, 1), db.c_str());
    }
    if (!script.empty()) load_pad_script(script);
    g_keys_path = ps2::os::env("PS2_KEYS");
    if (g_keys_path.empty()) g_keys_path = ps2::quick_folder("keys.ini");
    if (const std::string word = ps2::os::env("PS2_LOOK"); !word.empty()) {
        for (int i = 0; i < keymap::kLookCount; ++i)
            if (word == keymap::look_word(i) || word == std::to_string(i)) g_look = i, g_look_forced = true;
        if (!g_look_forced) std::fprintf(stderr, "[video] PS2_LOOK=%s is not crisp, crisp_edges, soft, soft_edges, sharp, sharp_edges or 0 to 5, ignored\n", word.c_str());
    }
    initialize_input();
    load_keys();
    // Resolution is expressed in physical output pixels for every launch.
    if (ps2::os::env("PS2_RENDER_PERCENT").empty()) ps2::os::set_env("PS2_RENDER_PERCENT", "100");
    if (!ps2::native_video::render_percent(std::getenv("PS2_RENDER_PERCENT"),g_settings.current.render_percent) ||
        !g_settings.current.render_percent) {
        std::fprintf(stderr,"[video] PS2_RENDER_PERCENT must be 50, 75, 100, 125, 150 or 200\n");return false;
    }
    g_settings.draft=g_settings.current;g_live_video=g_settings.current;
    // the 2D art filter the same way: PS2_SHARP_2D, else the 'sharp_2d' line of keys.ini, else sharp (gpu.cpp reads it at its start)
    g_sharp_locked = !ps2::os::env("PS2_SHARP_2D").empty();
    if (!g_sharp_locked && g_keys.sharp_2d >= 0) ps2::os::set_env("PS2_SHARP_2D", std::to_string(g_keys.sharp_2d));
    g_sharp_now = ps2::os::env("PS2_SHARP_2D").empty() ? 1 : std::clamp(std::atoi(ps2::os::env("PS2_SHARP_2D").c_str()), 0, 2);
    g_sharp_next = g_sharp_locked ? g_sharp_now : (g_keys.sharp_2d >= 0 ? g_keys.sharp_2d : g_sharp_now);
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
#ifdef __APPLE__
    flags |= SDL_WINDOW_METAL;
#endif
    g_game_title = ps2::os::env("PS2_WINDOW_TITLE");
    const std::string initial_title = g_game_title.empty() ? g_speed_title : g_game_title + "   |   " + g_speed_title;
    g_window = SDL_CreateWindow(initial_title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, video.width, video.height, flags);
    if (!g_window) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    int actual_w = 0, actual_h = 0, pixels_w = 0, pixels_h = 0;
    SDL_GetWindowSize(g_window, &actual_w, &actual_h);
    SDL_GetWindowSizeInPixels(g_window, &pixels_w, &pixels_h);
    const auto raster=std::to_string(g_settings.current.render_percent)+"% of fitted output";
    std::fprintf(stderr, "[video] requested SDL client %dx%d; actual client %dx%d, drawable %dx%d; %s; raster request %s\n",
                 video.width, video.height, actual_w, actual_h, pixels_w, pixels_h,
                 fullscreen ? "borderless desktop fullscreen (desktop mode, not a mode switch)" : "windowed", raster.c_str());
    if (!fullscreen && (actual_w != video.width || actual_h != video.height)) {
        std::fprintf(stderr, "[video] WARNING: OS/SDL changed requested client size; use actual drawable dimensions, not the preset label\n");
        g_settings.current.width=actual_w;g_settings.current.height=actual_h;
        g_settings.draft=g_settings.current;g_live_video=g_settings.current;
    }
    g_settings.boot=g_settings.current;
    SDL_ShowWindow(g_window);
    SDL_RaiseWindow(g_window);
    g_desktop.bind(g_window);
#ifdef _WIN32
    SDL_SysWMinfo wm_info;
    SDL_VERSION(&wm_info.version);
    if (SDL_GetWindowWMInfo(g_window, &wm_info) && wm_info.subsystem == SDL_SYSWM_WINDOWS) {
        ShowWindow(static_cast<HWND>(wm_info.info.win.window), SW_SHOWNORMAL);
        SetForegroundWindow(static_cast<HWND>(wm_info.info.win.window));
    }
#endif
    initialize_audio(g_settings.current.audio_buffer, g_live_video.audio_background==1&&!g_desktop.focused());
    open_available_pads();
    if (!g_cursor.initialize())
        std::fprintf(stderr, "[cursor] Color cursor unavailable for some sizes; using the system pointer for those sizes\n");
    g_cursor.update(g_window); // keyboard-only startup creates no mouse intent
    g_notice_text = kStartNotice;
    std::fprintf(stderr, "[menu] the quick menu: F1%s on the keyboard, hold Select then press Start (or Guide) on a controller\n",
                 g_keys.inputs[keymap::Menu].empty() ? "" : (" or " + keymap::input_name(g_keys.inputs[keymap::Menu][0])).c_str());
    g_notice_until = SDL_GetTicks() + 30000;
    refresh_title();
    refresh_cursor();
    reset_system_settings();
    ps2::at1_system_menu::host_publish(system_settings_view());
    return true;
}
