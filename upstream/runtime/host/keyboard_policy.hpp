#pragma once
#include "keymap.hpp"
#include "at1_input_events.hpp"
#include <SDL.h>
#include <algorithm>
#include <string>

// A single semantic keyboard owner for PC menus. Gameplay still receives held
// bindings through desktop_input; do not synthesize OS repeats into the game.
namespace keyboard_policy {
using Command = at1::input::Action;
inline bool bound(const keymap::Config &c,int action,int key) {
    const auto &v=c.inputs[action];
    return std::find(v.begin(),v.end(),key)!=v.end();
}
inline Command command(const keymap::Config &c,int key,bool repeat=false) {
    if(key<=0||key>=SDL_NUM_SCANCODES)return Command::count;
    // Escape is the non-remappable PC escape hatch, including mouse-only maps.
    if(key==SDL_SCANCODE_ESCAPE)return repeat?Command::count:Command::cancel;
    if(keymap::is_reserved(key))return Command::count;
    Command result=Command::count;
    for(int a=0;a<keymap::ActionCount;++a)if(bound(c,a,key)) {
        Command next;
        switch(a) {
        case keymap::DpadUp:case keymap::LeftUp:next=Command::up;break;
        case keymap::DpadDown:case keymap::LeftDown:next=Command::down;break;
        case keymap::DpadLeft:case keymap::LeftLeft:next=Command::left;break;
        case keymap::DpadRight:case keymap::LeftRight:next=Command::right;break;
        case keymap::Circle:next=Command::confirm;break;
        case keymap::Cross:next=Command::cancel;break;
        default:return Command::count;
        }
        // An ambiguous hand-edited map must never select an arbitrary action.
        if(result!=Command::count && result!=next)return Command::count;
        result=next;
    }
    if(result==Command::count)switch(key) {
    case SDL_SCANCODE_UP:result=Command::up;break;
    case SDL_SCANCODE_DOWN:result=Command::down;break;
    case SDL_SCANCODE_LEFT:result=Command::left;break;
    case SDL_SCANCODE_RIGHT:result=Command::right;break;
    case SDL_SCANCODE_RETURN:case SDL_SCANCODE_KP_ENTER:case SDL_SCANCODE_SPACE:result=Command::confirm;break;
    default:break;
    }
    if(repeat&&(result==Command::confirm||result==Command::cancel))return Command::count;
    return result;
}
inline std::string confirm_label(const keymap::Config &c) {
    for(int key:c.inputs[keymap::Circle])
        if(command(c,key)==Command::confirm)return keymap::input_name(key);
    for(int key:{SDL_SCANCODE_RETURN,SDL_SCANCODE_KP_ENTER,SDL_SCANCODE_SPACE})
        if(command(c,key)==Command::confirm)return keymap::input_name(key);
    return "none";
}
inline bool host_keydown(const SDL_Event &e,Uint32 window,bool focused) {
    return focused && e.type==SDL_KEYDOWN && e.key.windowID==window && !e.key.repeat;
}
}
