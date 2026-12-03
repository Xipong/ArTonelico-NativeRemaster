#pragma once
#include "keymap.hpp"
#include <SDL.h>
#include <algorithm>
#include <string>

// A single semantic keyboard owner for PC menus. Gameplay still receives held
// bindings through desktop_input; do not synthesize OS repeats into the game.
namespace keyboard_policy {
enum class Command { none, up, down, left, right, confirm, cancel };
inline bool bound(const keymap::Config &c,int action,int key) {
    const auto &v=c.inputs[action];
    return std::find(v.begin(),v.end(),key)!=v.end();
}
inline Command command(const keymap::Config &c,int key,bool repeat=false) {
    if(key<=0||key>=SDL_NUM_SCANCODES)return Command::none;
    // Escape is the non-remappable PC escape hatch, including mouse-only maps.
    if(key==SDL_SCANCODE_ESCAPE)return repeat?Command::none:Command::cancel;
    if(keymap::is_reserved(key))return Command::none;
    Command result=Command::none;
    bool assigned=false;
    for(int a=0;a<keymap::ActionCount;++a)if(bound(c,a,key)) {
        assigned=true;Command next=Command::none;
        switch(a) {
        case keymap::DpadUp:case keymap::LeftUp:next=Command::up;break;
        case keymap::DpadDown:case keymap::LeftDown:next=Command::down;break;
        case keymap::DpadLeft:case keymap::LeftLeft:next=Command::left;break;
        case keymap::DpadRight:case keymap::LeftRight:next=Command::right;break;
        case keymap::Circle:next=Command::confirm;break;
        case keymap::Cross:next=Command::cancel;break;
        default:break;
        }
        // An ambiguous hand-edited map must never select an arbitrary action.
        if(next==Command::none || (result!=Command::none&&result!=next))return Command::none;
        result=next;
    }
    if(!assigned)switch(key) {
    case SDL_SCANCODE_UP:result=Command::up;break;
    case SDL_SCANCODE_DOWN:result=Command::down;break;
    case SDL_SCANCODE_LEFT:result=Command::left;break;
    case SDL_SCANCODE_RIGHT:result=Command::right;break;
    case SDL_SCANCODE_RETURN:case SDL_SCANCODE_KP_ENTER:case SDL_SCANCODE_SPACE:result=Command::confirm;break;
    default:break;
    }
    if(repeat&&(result==Command::confirm||result==Command::cancel))return Command::none;
    return result;
}
inline std::string label(const keymap::Config &c,Command wanted) {
    if(wanted==Command::cancel)return keymap::input_name(SDL_SCANCODE_ESCAPE);
    const int preferred = wanted==Command::confirm?keymap::Circle:
        wanted==Command::up?keymap::DpadUp:wanted==Command::down?keymap::DpadDown:
        wanted==Command::left?keymap::DpadLeft:keymap::DpadRight;
    for(int key:c.inputs[preferred])if(command(c,key)==wanted)return keymap::input_name(key);
    for(int a=0;a<keymap::ActionCount;++a)
        for(int key:c.inputs[a])if(command(c,key)==wanted)return keymap::input_name(key);
    for(int key:{SDL_SCANCODE_UP,SDL_SCANCODE_DOWN,SDL_SCANCODE_LEFT,SDL_SCANCODE_RIGHT,SDL_SCANCODE_RETURN,SDL_SCANCODE_ESCAPE})
        if(command(c,key)==wanted)return keymap::input_name(key);
    return "none";
}
inline bool host_keydown(const SDL_Event &e,Uint32 window,bool focused) {
    return focused && e.type==SDL_KEYDOWN && e.key.windowID==window && !e.key.repeat;
}
}
