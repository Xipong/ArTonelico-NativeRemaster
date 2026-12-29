#include "window.hpp"
#include "window/session.hpp"
#include "window/desktop.inl"
#include "presentation.hpp"
#include "ps2/native_video.hpp"
#include <cstdlib>

using namespace host_window;

static bool prepare_settings_font(const char *base_path) {
    if (!base_path) {
        std::fprintf(stderr, "[settings] Cannot resolve the executable directory: %s\n", SDL_GetError());
        return false;
    }
    try {
        ps2::at1_system_menu::prepare_pc_font(ps2::os::path(base_path));
        quickmenu::use_font(ps2::at1_system_menu::bundled_pc_glyph, russian_text_active());
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[settings] Cannot prepare the bundled settings font: %s\n", error.what());
        return false;
    }
    return true;
}

void host_window::sync_present_mode(int mode) {
    if (g_settings.sync_present_mode(g_live_video,mode))
        ps2::at1_system_menu::host_publish(system_settings_view());
}

bool open_window(bool fullscreen) {
    int cursor_scale=0, present_fps=at1_player_settings::Video{}.fps;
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
    g_settings.current.audio_buffer=configured_audio_buffer();
    g_settings.current.frame_latency=at1_player_settings::frame_latency(ps2::os::env("PS2_FRAME_LATENCY")).value_or(0);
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

    if (!initialize_desktop(prepare_settings_font, initialize_input)) return false;
    // Resolution is expressed in physical output pixels for every launch.
    if (ps2::os::env("PS2_RENDER_PERCENT").empty()) ps2::os::set_env("PS2_RENDER_PERCENT", "100");
    if (!ps2::native_video::render_percent(std::getenv("PS2_RENDER_PERCENT"),g_settings.current.render_percent) ||
        !g_settings.current.render_percent) {
        std::fprintf(stderr,"[video] PS2_RENDER_PERCENT must be 50, 75, 100, 125, 150 or 200\n");
        SDL_Quit();
        return false;
    }
    g_settings.draft=g_settings.current;g_live_video=g_settings.current;
    WindowSize size;
    if (!create_window(video.width, video.height, fullscreen, size)) return false;
    const auto [actual_w, actual_h, pixels_w, pixels_h] = size;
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
    show_window(g_settings.current.audio_buffer, g_live_video.audio_background == 1);
    if (!g_cursor.initialize())
        std::fprintf(stderr, "[cursor] Color cursor unavailable for some sizes; using the system pointer for those sizes\n");
    g_cursor.update(g_window); // keyboard-only startup creates no mouse intent
    show_start_notice();
    refresh_cursor();
    reset_system_settings();
    ps2::at1_system_menu::host_publish(system_settings_view());
    return true;
}
