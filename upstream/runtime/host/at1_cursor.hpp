#pragma once
#include "at1_input_prompts.hpp"
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace at1_host_input {
// SDL cursors are process-local resources. Restore the SDL default outside OUR
// focused mouse window; no Win32 SetSystemCursor, settings write or mouse warp.
class Cursor {
public:
    ~Cursor(){release();}
    static bool parse_scale(const char *text,int &scale) {
        scale=0; // auto, independently of the game's internal rendering scale
        if(!text || std::string(text)=="auto")return true;
        for(int n:{100,150,200})if(std::string(text)==std::to_string(n)){scale=n;return true;}
        return false;
    }
    static int selected_size(float dpi,int logical_height,int scale=0) {
        if(!std::isfinite(dpi) || dpi<=0)dpi=96;
        const double base=scale ? 32.0*scale/100.0 : (logical_height>0 && logical_height<=900?48.0:32.0);
        const double requested=base*dpi/96.0;
        // Nearest ORIGINAL asset, bounded at 64; do not resample/repaint artwork.
        return requested<40?32:(requested<56?48:64);
    }
    static int dpi_size(float dpi) {return selected_size(dpi,1080);}
    static int hotspot(int size) {return (3*size+24)/48;}
    void set_scale(int scale) {scale_=scale;}
    static float effective_dpi(SDL_Window *window) {
#ifdef _WIN32
        SDL_SysWMinfo info{};SDL_VERSION(&info.version);
        if(SDL_GetWindowWMInfo(window,&info) && info.subsystem==SDL_SYSWM_WINDOWS) {
            using GetDpi=UINT(WINAPI*)(HWND);
            const auto get_dpi=reinterpret_cast<GetDpi>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetDpiForWindow"));
            if(get_dpi)if(const auto dpi=get_dpi(info.info.win.window))return float(dpi);
        }
#endif
        float dpi=96;const int display=SDL_GetWindowDisplayIndex(window);
        if(display<0 || SDL_GetDisplayDPI(display,&dpi,nullptr,nullptr)!=0 || !std::isfinite(dpi) || dpi<=0)dpi=96;
        return dpi;
    }
    static int window_size(SDL_Window *window,int scale=0) {
        int w=0,h=0;SDL_GetWindowSize(window,&w,&h);
        const float dpi=effective_dpi(window);
#ifdef _WIN32
        // SDL2's per-monitor-aware Win32 client coordinates are pixels, not DIPs.
        h=int(std::lround(h*96.0/dpi));
#endif
        return selected_size(dpi,h,scale);
    }
    // Separate from action/prompt activity: even an unsupported click or a
    // pointer move is real mouse intent, but must NOT create a game action.
    void event(const SDL_Event &e,Uint32 window_id,bool focused,SDL_JoystickID port0=-1) {
        if(e.type==SDL_WINDOWEVENT && e.window.windowID==window_id &&
           (e.window.event==SDL_WINDOWEVENT_FOCUS_LOST || e.window.event==SDL_WINDOWEVENT_LEAVE || e.window.event==SDL_WINDOWEVENT_MINIMIZED))mouse_active_=false;
        if(!focused)return;
        if((e.type==SDL_MOUSEMOTION && e.motion.windowID==window_id && (e.motion.xrel||e.motion.yrel)) ||
           ((e.type==SDL_MOUSEBUTTONDOWN || e.type==SDL_MOUSEBUTTONUP) && e.button.windowID==window_id) ||
           (e.type==SDL_MOUSEWHEEL && e.wheel.windowID==window_id && (e.wheel.x||e.wheel.y)))mouse_active_=true;
        if(port0<0)return;
        if(e.type==SDL_CONTROLLERBUTTONDOWN && e.cbutton.which==port0)mouse_active_=false;
        if(e.type==SDL_CONTROLLERAXISMOTION && e.caxis.which==port0 && e.caxis.axis<SDL_CONTROLLER_AXIS_MAX) {
            const auto a=e.caxis.axis;const int value=e.caxis.value;
            const int side=value>16000?1:(a<SDL_CONTROLLER_AXIS_TRIGGERLEFT && value<-16000?-1:0);
            if(!side && std::abs(value)<8000)axis_side_[a]=0;
            if(side && side!=axis_side_[a]){axis_side_[a]=side;mouse_active_=false;}
        }
    }
    bool load(const std::string &directory) {
        release();bool all=true;
        for(unsigned i=0;i<sizes.size();++i){
            const int n=sizes[i];const auto path=directory+"/at1-crystal-"+std::to_string(n)+".rgba";
            SDL_RWops *rw=SDL_RWFromFile(path.c_str(),"rb");if(!rw){all=false;continue;}
            std::vector<Uint8> bytes(20+n*n*4);const auto got=SDL_RWread(rw,bytes.data(),1,bytes.size());
            const auto extra=SDL_RWread(rw,&scratch_,1,1);SDL_RWclose(rw);
            auto word=[&](int at){return Uint32(bytes[at])|(Uint32(bytes[at+1])<<8)|(Uint32(bytes[at+2])<<16)|(Uint32(bytes[at+3])<<24);};
            if(got!=bytes.size() || extra || std::string(reinterpret_cast<char*>(bytes.data()),8)!="AT1CUR01" || word(8)!=unsigned(n) || word(12)!=unsigned(hotspot(n)) || word(16)!=unsigned(hotspot(n))){all=false;continue;}
            auto *surface=SDL_CreateRGBSurfaceWithFormatFrom(bytes.data()+20,n,n,32,n*4,SDL_PIXELFORMAT_RGBA32);
            if(surface){cursors_[i]=SDL_CreateColorCursor(surface,hotspot(n),hotspot(n));SDL_FreeSurface(surface);}
            if(!cursors_[i])all=false;
        }
        return all;
    }
    bool ready(int size) const {for(unsigned i=0;i<sizes.size();++i)if(sizes[i]==size)return cursors_[i]!=nullptr;return false;}
    // `inside` and `focused` are actual SDL ownership checks in the overload.
    void update_owned(bool inside,bool focused,int size,bool relative=false) {
        const bool own=inside&&focused;
        const bool show=!own || (mouse_active_ && !relative);
        SDL_Cursor *desired=SDL_GetDefaultCursor();
        if(own&&show)for(unsigned i=0;i<sizes.size();++i)if(sizes[i]==size && cursors_[i])desired=cursors_[i];
        if(SDL_GetCursor()!=desired)SDL_SetCursor(desired);
        if(SDL_ShowCursor(SDL_QUERY)!=int(show))SDL_ShowCursor(show?SDL_ENABLE:SDL_DISABLE);
    }
    void update(SDL_Window *window) {
        update_owned(SDL_GetMouseFocus()==window,SDL_GetKeyboardFocus()==window,
                     window_size(window,scale_),SDL_GetRelativeMouseMode()==SDL_TRUE);
    }
    void release() {
        for(auto *&cursor:cursors_)if(cursor){if(SDL_GetCursor()==cursor)SDL_SetCursor(SDL_GetDefaultCursor());SDL_FreeCursor(cursor);cursor=nullptr;}
        if(SDL_WasInit(SDL_INIT_VIDEO))SDL_ShowCursor(SDL_ENABLE);
    }
private:
    inline static constexpr std::array<int,3> sizes{32,48,64};
    std::array<SDL_Cursor*,3> cursors_{};Uint8 scratch_{};
    int scale_{};
    bool mouse_active_{}; // no idle timeout: keyboard+mouse remains usable
    std::array<int,SDL_CONTROLLER_AXIS_MAX> axis_side_{};
};
}
