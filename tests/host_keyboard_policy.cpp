#include "keyboard_policy.hpp"
#include "at1_host_input.hpp"
#include <cassert>
#include <iostream>
using keyboard_policy::Command;
int main() {
 auto c=at1_host_input::defaults();
 assert(keyboard_policy::command(c,SDL_SCANCODE_RETURN)==Command::confirm);
 assert(keyboard_policy::command(c,SDL_SCANCODE_ESCAPE)==Command::cancel);
 assert(keyboard_policy::command(c,SDL_SCANCODE_W)==Command::up);
 assert(keyboard_policy::command(c,SDL_SCANCODE_UP,true)==Command::up);
 assert(keyboard_policy::command(c,SDL_SCANCODE_RETURN,true)==Command::none);
 assert(keyboard_policy::command(c,SDL_SCANCODE_ESCAPE,true)==Command::none);
 std::string message;std::vector<int> changed;
 assert(keymap::assign_input(c,keymap::Circle,SDL_SCANCODE_H,changed,message));
 assert(keymap::assign_input(c,keymap::Cross,SDL_SCANCODE_J,changed,message));
 assert(keymap::assign_input(c,keymap::DpadUp,SDL_SCANCODE_U,changed,message));
 assert(keyboard_policy::command(c,SDL_SCANCODE_H)==Command::confirm);
 assert(keyboard_policy::command(c,SDL_SCANCODE_J)==Command::cancel);
 assert(keyboard_policy::command(c,SDL_SCANCODE_U,true)==Command::up);
 assert(keyboard_policy::label(c,Command::confirm)==keymap::input_name(SDL_SCANCODE_H));
 assert(keyboard_policy::label(c,Command::cancel)==keymap::input_name(SDL_SCANCODE_J));
 auto text=at1_host_input::default_file_text();
 for(int a=0;a<keymap::ActionCount;++a)text=keymap::with_inputs(text,a,c.inputs[a]);
 auto parsed=at1_host_input::defaults();std::vector<std::string> errors;keymap::parse(text,parsed,errors);
 assert(errors.empty());
 for(int a=0;a<keymap::ActionCount;++a)assert(parsed.inputs[a]==c.inputs[a]);
 assert(keyboard_policy::command(parsed,SDL_SCANCODE_H)==Command::confirm);
 // Never turn a reassigned Enter or arrow into two unrelated actions.
 c.inputs[keymap::Square]={SDL_SCANCODE_RETURN};
 assert(keyboard_policy::command(c,SDL_SCANCODE_RETURN)==Command::none);
 c.inputs[keymap::Square].push_back(SDL_SCANCODE_H);
 assert(keyboard_policy::command(c,SDL_SCANCODE_H)==Command::none);
 c.inputs[keymap::Square]={SDL_SCANCODE_UP};
 assert(keyboard_policy::command(c,SDL_SCANCODE_UP)==Command::none);
 keymap::Config empty;
 assert(keyboard_policy::command(empty,SDL_SCANCODE_RETURN)==Command::confirm);
 assert(keyboard_policy::command(empty,SDL_SCANCODE_ESCAPE)==Command::cancel);
 empty.inputs[keymap::Circle]={keymap::kMouseLeft};
 assert(keyboard_policy::label(empty,Command::confirm)==keymap::input_name(SDL_SCANCODE_RETURN));
 for(int reserved:{SDL_SCANCODE_F1,SDL_SCANCODE_F2,SDL_SCANCODE_F5,SDL_SCANCODE_F8,SDL_SCANCODE_F9,SDL_SCANCODE_F11}) {
  empty.inputs[keymap::Circle]={reserved};
  assert(keyboard_policy::command(empty,reserved)==Command::none);
 }
 SDL_Event e{};e.type=SDL_KEYDOWN;e.key.windowID=7;
 assert(keyboard_policy::host_keydown(e,7,true));
 assert(!keyboard_policy::host_keydown(e,7,false));
 assert(!keyboard_policy::host_keydown(e,8,true));
 e.key.repeat=1;assert(!keyboard_policy::host_keydown(e,7,true));
 e.key.repeat=0;e.type=SDL_KEYUP;assert(!keyboard_policy::host_keydown(e,7,true));
 std::cout<<"keyboard policy: remap/persistence/repeat/focus/reserved/fallback PASS\n";
}
