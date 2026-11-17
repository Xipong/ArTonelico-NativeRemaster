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
 // A first explicit edit must settle every in-memory legacy migration.
 for(auto old_profile:{keymap::defaults(),keymap::desktop_defaults()}) {
  std::string old_text="# retained comment\nlook = soft\n";
  for(int a=0;a<keymap::ActionCount;++a)old_text=keymap::with_inputs(old_text,a,old_profile.inputs[a]);
  auto live=old_profile;assert(at1_host_input::upgrade_stock(live));
  assert(keymap::assign_input(live,keymap::Square,SDL_SCANCODE_N,changed,message));
  auto saved=at1_host_input::edited_file_text(old_text,live,changed);
  auto reloaded=at1_host_input::defaults();errors.clear();keymap::parse(saved,reloaded,errors);
  assert(errors.empty());assert(at1_host_input::same_inputs(reloaded,live));
  assert(saved.find("# retained comment")!=std::string::npos);
  assert(saved.find("look = soft")!=std::string::npos);
 }
 // Custom files are not wholesale rewritten; an external unrelated edit wins.
 auto custom=at1_host_input::defaults();custom.inputs[keymap::Triangle]={SDL_SCANCODE_V};
 auto custom_text=at1_host_input::default_file_text();
 custom_text=keymap::with_inputs(custom_text,keymap::Triangle,custom.inputs[keymap::Triangle]);
 auto live=at1_host_input::defaults();assert(keymap::assign_input(live,keymap::Square,SDL_SCANCODE_N,changed,message));
 auto saved=at1_host_input::edited_file_text(custom_text,live,changed);
 auto reloaded=at1_host_input::defaults();errors.clear();keymap::parse(saved,reloaded,errors);
 assert(errors.empty());assert(reloaded.inputs[keymap::Square]==live.inputs[keymap::Square]);
 assert(reloaded.inputs[keymap::Triangle]==custom.inputs[keymap::Triangle]);
 // Authenticated source lease survives pointer-only redraws, never focus,
 // stale/future clocks, viewport changes, external renderer or explicit revoke.
 desktop_input::KeyboardNavigation navigation;
 desktop_input::HostEnvironment env{true,true,false,false,7};
 assert(!navigation.active(100,env));navigation.publish(100,7);
 assert(navigation.active(100,env)&&navigation.active(102,env));
 assert(!navigation.active(99,env)&&!navigation.active(103,env));
 auto changed_env=env;changed_env.focused=false;assert(!navigation.active(100,changed_env));
 changed_env=env;changed_env.external=true;assert(!navigation.active(100,changed_env));
 changed_env=env;changed_env.viewport_revision=8;assert(!navigation.active(100,changed_env));
 navigation.publish(102,7);assert(navigation.active(104,env));
 navigation.revoke();assert(!navigation.active(104,env));
 auto &transport=desktop_input::pointer_bridge();auto &lease=desktop_input::keyboard_navigation();
 transport.publish_environment(env);lease.publish(100,7);transport.clear();
 assert(lease.active(100,env)); // pointer redraw cannot oscillate a held D-pad
 auto lost=env;lost.focused=false;transport.publish_environment(lost);
 transport.publish_environment(env);assert(!lease.active(100,env));
 lease.publish(100,7);desktop_input::State state_owner;state_owner.suppress();
 assert(!lease.active(100,env));
 auto controls=at1_host_input::defaults();desktop_input::Snapshot held;
 held.set(SDL_SCANCODE_W);
 assert(!(desktop_input::buttons(controls,held)&(1u<<4))); // gameplay remains stick
 assert(at1_host_input::menu_keyboard_buttons(controls,held)&(1u<<4));
 for(int frame=0;frame<120;++frame)assert(at1_host_input::menu_keyboard_buttons(controls,held)&(1u<<4));
 held.set(SDL_SCANCODE_DOWN);assert(!(at1_host_input::menu_keyboard_buttons(controls,held)&((1u<<4)|(1u<<6))));
 held={};assert(keymap::assign_input(controls,keymap::LeftUp,SDL_SCANCODE_U,changed,message));
 held.set(SDL_SCANCODE_W);assert(!(at1_host_input::menu_keyboard_buttons(controls,held)&(1u<<4)));
 held={};held.set(SDL_SCANCODE_U);held.set(SDL_SCANCODE_RETURN);
 const auto menu_mask=at1_host_input::menu_keyboard_buttons(controls,held);
 assert((menu_mask&((1u<<4)|(1u<<13)))==((1u<<4)|(1u<<13)));
 assert(at1_host_input::pad_mask(SDL_CONTROLLER_BUTTON_A)==(1u<<13));
 SDL_Event e{};e.type=SDL_KEYDOWN;e.key.windowID=7;
 assert(keyboard_policy::host_keydown(e,7,true));
 assert(!keyboard_policy::host_keydown(e,7,false));
 assert(!keyboard_policy::host_keydown(e,8,true));
 e.key.repeat=1;assert(!keyboard_policy::host_keydown(e,7,true));
 e.key.repeat=0;e.type=SDL_KEYUP;assert(!keyboard_policy::host_keydown(e,7,true));
 std::cout<<"keyboard policy: remap/persistence/repeat/focus/reserved/fallback PASS\n";
}
