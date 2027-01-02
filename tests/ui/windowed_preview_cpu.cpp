// Run the host command and preview transaction without a window or renderer.
#include "at1_system_menu.hpp"
#include "settings.hpp"
#include "window/display_mode.hpp"
#include <cassert>
#include <cstdio>

namespace preview {
using at1::settings::StatusCode;
host_settings::Session g_settings;
host_settings::Video g_live_video;
struct Window { int width, height; bool fullscreen; } window;
Window *g_window=&window;
unsigned SDL_GetWindowFlags(Window *w){return w->fullscreen ? SDL_WINDOW_FULLSCREEN : 0;}
void SDL_GetWindowSize(Window *w,int *width,int *height){*width=w->width;*height=w->height;}
int SDL_GetWindowDisplayIndex(Window *){return -1;}
unsigned SDL_GetTicks(){return 10;}
host_window::DisplayModes display_modes(Window *){return {};}
bool set_player_video(const host_settings::Video &target,std::string &error){
    try { at1_player_settings::validate_video(target); }
    catch(const std::exception &e){error=e.what();return false;}
    g_live_video=target;
    return true;
}
#include "edit_player_setting.inc"
}

int main(int argc,char **argv){
    using namespace preview;
    using C=ps2::at1_system_menu::Command;
    assert(argc==2);
    g_settings.path=std::filesystem::path(argv[1])/"preview.ini";
    // Remember a manual resize, then lose one or both client dimensions.
    for(auto observation:{Window{1301,731,false},Window{0,240,false},Window{320,0,false},
                          Window{0,0,false},Window{3840,2160,true}})
    for(auto rollback:{StatusCode::none,StatusCode::timeout_reverted,StatusCode::focus_reverted}){
        preview::window=observation;
        assert(edit_player_setting(C::begin,1));
        assert(g_settings.current.fullscreen==observation.fullscreen);
        if(!observation.fullscreen)assert(edit_player_setting(C::resolution,1));
        else assert(edit_player_setting(C::fullscreen,1));
        assert(edit_player_setting(C::apply,1) && g_settings.preview);
        if(rollback!=StatusCode::none){
            assert(!g_settings.tick(15009,true,set_player_video));
            const bool timeout=rollback==StatusCode::timeout_reverted;
            assert(g_settings.tick(timeout?15010:15009,timeout,set_player_video));
            assert(g_settings.note.code==rollback);
        } else if(!edit_player_setting(C::cancel,1)){
            std::fprintf(stderr,"rollback after %dx%d: %s\n",observation.width,observation.height,
                         g_settings.note.detail.c_str());
            return 1;
        }
        assert(!g_settings.preview && !g_settings.recovery);
        assert(g_live_video.width==1301 && g_live_video.height==731);
        assert(g_live_video.fullscreen==observation.fullscreen);
        assert(!std::filesystem::exists(g_settings.path));
    }
}