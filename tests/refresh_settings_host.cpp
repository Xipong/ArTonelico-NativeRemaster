#include "settings.hpp"
#include "presentation.hpp"
#include "at1_system_menu.hpp"
#include <cassert>
#include <set>

struct Window { bool fullscreen=false; int width=1920,height=1080,display=1; } window;
Window *g_window=&window;
constexpr unsigned SDL_WINDOW_FULLSCREEN=1;
struct SDL_DisplayMode { int w=0,h=0,refresh_rate=0; };
std::vector<SDL_DisplayMode> modes{{1366,768,75},{1366,768,75},{2560,1080,75},{-1,768,75}};
bool display_available=true,set_ok=true,g_system_settings=false,reset_ok=true;
host_settings::Session g_settings;
host_settings::Video g_live_video;
unsigned applied=0;
int SDL_GetWindowDisplayIndex(Window *w){return w->display;}
int SDL_GetDesktopDisplayMode(int display,SDL_DisplayMode *out){
    if(!display_available)return -1;
    *out=display==1?SDL_DisplayMode{3440,1440,170}:SDL_DisplayMode{1920,1200,75};return 0;
}
int SDL_GetCurrentDisplayMode(int display,SDL_DisplayMode *out){return SDL_GetDesktopDisplayMode(display,out);}
int SDL_GetNumDisplayModes(int){return int(modes.size());}
int SDL_GetDisplayMode(int,int index,SDL_DisplayMode *out){*out=modes.at(index);return 0;}
unsigned SDL_GetWindowFlags(Window *w){return w->fullscreen?SDL_WINDOW_FULLSCREEN:0;}
void SDL_GetWindowSize(Window *w,int *width,int *height){*width=w->width;*height=w->height;}
std::uint32_t SDL_GetTicks(){return 1000;}
bool reset_system_settings(){return reset_ok;}
bool set_player_video(const host_settings::Video &target,std::string &error){
    ++applied;
    if(!set_ok){error="display unavailable";return false;}
    g_live_video=target;window.fullscreen=target.fullscreen;
    window.width=target.fullscreen?3440:target.width;
    window.height=target.fullscreen?1440:target.height;
    return true;
}
/* HOST_ACTIONS */

int main(int argc,char **argv){
    assert(argc==2);
    using Command=ps2::at1_system_menu::Command;
    g_settings.path=argv[1];at1_player_settings::atomic_ini(g_settings.path,{{"fps_limit","60"}});
    g_live_video=g_settings.current;
    assert(edit_player_setting(Command::begin,1));
    const auto live=g_live_video,current=g_settings.current;
    const auto original=std::pair{g_settings.draft.width,g_settings.draft.height};
    std::set<std::pair<int,int>> seen;
    for(unsigned i=0;i<100;++i){
        assert(edit_player_setting(Command::resolution,1));
        auto size=std::pair{g_settings.draft.width,g_settings.draft.height};
        assert(size.first>0&&size.second>0);
        if(!seen.insert(size).second)break;
    }
    assert(seen.contains({1366,768})&&seen.contains({2560,1080})&&seen.contains({3440,1440})&&seen.contains(original));
    assert(applied==0&&g_live_video==live&&g_settings.current==current);
    const auto selected=g_settings.draft;
    assert(edit_player_setting(Command::resolution,-1)&&edit_player_setting(Command::resolution,1));
    assert(g_settings.draft==selected);
    // The display's unusual refresh rate is selectable without changing the clock.
    std::set<int> rates;
    for(unsigned i=0;i<100;++i){assert(edit_player_setting(Command::fps,1));if(!rates.insert(g_settings.draft.fps).second)break;}
    assert(rates.contains(170)&&applied==0&&g_live_video==live);
    window.display=2;rates.clear();
    for(unsigned i=0;i<100;++i){assert(edit_player_setting(Command::fps,1));if(!rates.insert(g_settings.draft.fps).second)break;}
    assert(rates.contains(75)&&g_settings.current==current);
    display_available=false;assert(edit_player_setting(Command::resolution,1));
    assert(g_settings.draft.width>0&&g_settings.draft.height>0&&applied==0);
    display_available=true;

    // F11 remembers a manual resize, then restores it after desktop fullscreen.
    assert(edit_player_setting(Command::cancel,1));
    window.width=1600;window.height=1000;
    toggle_fullscreen();assert(window.fullscreen&&g_settings.current.fullscreen);
    toggle_fullscreen();assert(!window.fullscreen&&window.width==1600&&window.height==1000);
    assert(!g_settings.current.fullscreen&&g_live_video.width==1600&&g_live_video.height==1000);
    const auto kept=g_settings.current;
    set_ok=false;toggle_fullscreen();assert(!window.fullscreen&&g_settings.current==kept);
    set_ok=true;g_window=nullptr;const auto calls=applied;
    toggle_fullscreen();assert(applied==calls&&g_settings.current==kept);g_window=&window;

    // A failed preview rollback must not enter a second fullscreen transaction.
    assert(edit_player_setting(Command::begin,1));g_settings.draft.width=1280;
    assert(edit_player_setting(Command::apply,1)&&g_settings.preview);
    set_ok=false;const auto preview=g_live_video;
    toggle_fullscreen();assert(g_live_video==preview&&!window.fullscreen&&g_settings.preview);
    set_ok=true;toggle_fullscreen();assert(!g_settings.preview&&window.fullscreen);
    toggle_fullscreen();assert(!window.fullscreen&&window.width==1600&&window.height==1000);
    assert(at1_player_settings::read_player(g_settings.path).at("fps_limit")=="60");
}
