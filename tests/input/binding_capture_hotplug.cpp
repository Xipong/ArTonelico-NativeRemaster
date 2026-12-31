// Capture uses a physical release poll and individual SDL events. Model both
// without initializing SDL, enumerating real controllers or opening a window.
#include "at1_host_input.hpp"
#include "at1_settings_types.hpp"
#include <cassert>
#include <cstdio>

using at1::settings::StatusCode;
using ps2::at1_system_menu::Section;
keymap::Config g_keys;
desktop_input::State g_desktop;
at1_host_input::PortGate g_port_gate[2],g_connection_gate[2];
int g_controls_capture=-1;
Section g_settings_section=Section::controls;
bool g_system_settings=true,g_controls_wait_release=false;
at1::settings::StatusMessage g_controls_note;
namespace ps2::at1_system_menu { void host_publish(int){} }
int system_settings_view(){return 0;}
unsigned writes=0;
std::string saved;
bool write_key_lines(const std::vector<int> &changed){
    ++writes;
    saved=keymap::edited_file_text(saved,g_keys,changed);
    return true;
}

namespace capture {
struct Pad { SDL_JoystickID id; bool held; };
const Uint8 *SDL_GetKeyboardState(int *n){*n=0;return nullptr;}
Uint32 SDL_GetMouseState(int *,int *){return 0;}
Pad *SDL_GameControllerGetJoystick(Pad *pad){return pad;}
SDL_JoystickID SDL_JoystickInstanceID(Pad *pad){return pad->id;}
bool SDL_GameControllerGetButton(Pad *pad,SDL_GameControllerButton button){
    return button==SDL_CONTROLLER_BUTTON_A && pad->held;
}
using SDL_GameController=Pad;
Pad *g_pads[2]{};
#include "capture_event.inc"
}

int main(){
    g_desktop.set_focus(true);
    for(int port=0;port<2;++port){
        capture::Pad pad{13,true};
        capture::g_pads[port]=&pad;
        g_keys=keymap::defaults();
        saved.clear();
        g_controls_capture=keymap::R2;
        g_controls_wait_release=true;
        g_connection_gate[port].suspend();
        capture::poll_controllers();
        if(g_controls_wait_release){std::puts("unadmitted pad blocked capture");return 1;}
        SDL_Event button{};button.type=SDL_CONTROLLERBUTTONDOWN;
        button.cbutton.button=SDL_CONTROLLER_BUTTON_A;
        for(auto id:{13,12}) { // newly attached and already removed controllers
            button.cbutton.which=id;
            if(!capture::system_controls_event(button) || g_controls_capture!=keymap::R2){
                std::printf("controller %d cancelled capture\n",int(id));return 1;
            }
        }
        SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.scancode=SDL_SCANCODE_H;
        assert(capture::system_controls_event(key));
        assert(g_controls_capture<0 && g_keys.inputs[keymap::R2]==std::vector<int>{SDL_SCANCODE_H});
        assert(writes==unsigned(port+1));
        auto loaded=keymap::defaults();
        std::vector<std::string> problems;
        keymap::parse(saved,loaded,problems);
        assert(problems.empty() && loaded==g_keys);

        // An admitted controller still guards the opening press and cancels
        // on its next fresh button, never writing another binding.
        g_connection_gate[port].deliver(true,true);
        g_controls_capture=keymap::R2;g_controls_wait_release=true;
        capture::poll_controllers();
        assert(g_controls_wait_release);
        pad.held=false;capture::poll_controllers();
        assert(!g_controls_wait_release);
        button.cbutton.which=pad.id;
        assert(capture::system_controls_event(button) && g_controls_capture<0);
        assert(g_controls_note.code==StatusCode::binding_cancelled && writes==unsigned(port+1));
        capture::g_pads[port]=nullptr;
    }
}