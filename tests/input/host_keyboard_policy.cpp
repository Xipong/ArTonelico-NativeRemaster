#include "keyboard_policy.hpp"
#include "at1_host_input.hpp"
#include <cassert>
#include <iostream>
using keyboard_policy::Command;
keymap::Config g_keys;
#include "host_menu_keys.inc"
int main() {
 auto c=keymap::defaults();
 const auto pad_key=[&](int key){
     desktop_input::Snapshot down;down.set(key);
     return desktop_input::buttons(c,down);
 };
 assert(pad_key(SDL_SCANCODE_LCTRL)==0x4000 && pad_key(SDL_SCANCODE_RCTRL)==0x4000);
 assert(pad_key(SDL_SCANCODE_ESCAPE)==0 && pad_key(SDL_SCANCODE_BACKSPACE)==0x4000);
 assert(pad_key(SDL_SCANCODE_M)==0x0200 && pad_key(SDL_SCANCODE_R)==0);
 assert(pad_key(SDL_SCANCODE_TAB)==0x1000);
 assert(pad_key(SDL_SCANCODE_RETURN)==0x2000 && pad_key(SDL_SCANCODE_SPACE)==0x2000);
 assert(keymap::card_text(c).find("Area map (show / hide):  M")!=std::string::npos);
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
 assert(keyboard_policy::label(c,Command::cancel)==keymap::input_name(SDL_SCANCODE_ESCAPE));
 assert(!keymap::assign_input(c,keymap::Square,SDL_SCANCODE_ESCAPE,changed,message));
 auto text=keymap::default_file_text();
 for(int a=0;a<keymap::ActionCount;++a)text=keymap::with_inputs(text,a,c.inputs[a]);
 auto parsed=keymap::defaults();std::vector<std::string> errors;keymap::parse(text,parsed,errors);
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
 assert(keyboard_policy::command(empty,SDL_SCANCODE_SPACE)==Command::confirm);
 assert(keyboard_policy::command(empty,SDL_SCANCODE_ESCAPE)==Command::cancel);
 empty.inputs[keymap::Circle]={keymap::kMouseLeft};
 assert(keyboard_policy::label(empty,Command::confirm)==keymap::input_name(SDL_SCANCODE_RETURN));
 for(int reserved:{SDL_SCANCODE_F1,SDL_SCANCODE_F2,SDL_SCANCODE_F5,SDL_SCANCODE_F8,SDL_SCANCODE_F9,SDL_SCANCODE_F11}) {
  empty.inputs[keymap::Circle]={reserved};
  assert(keyboard_policy::command(empty,reserved)==Command::none);
 }
 // Custom files are not wholesale rewritten; an external unrelated edit wins.
 auto custom=keymap::defaults();custom.inputs[keymap::Triangle]={SDL_SCANCODE_V};
 auto custom_text=keymap::default_file_text();
 custom_text=keymap::with_inputs(custom_text,keymap::Triangle,custom.inputs[keymap::Triangle]);
 auto live=keymap::defaults();assert(keymap::assign_input(live,keymap::Square,SDL_SCANCODE_N,changed,message));
 auto saved=at1_host_input::edited_file_text(custom_text,live,changed);
 auto reloaded=keymap::defaults();errors.clear();keymap::parse(saved,reloaded,errors);
 assert(errors.empty());assert(reloaded.inputs[keymap::Square]==live.inputs[keymap::Square]);
 assert(reloaded.inputs[keymap::Triangle]==custom.inputs[keymap::Triangle]);
 // Explicit H/M host bindings must reach the real window consumers. They
 // remain host-only, survive saving, and can be disabled without a migration.
 g_keys=keymap::defaults();errors.clear();
 keymap::parse("help = H\nmenu = M\nr2 = R\n",g_keys,errors);assert(errors.empty());
 assert(is_help_key(SDL_SCANCODE_H)&&is_menu_key(SDL_SCANCODE_M));
 assert(is_menu_key(SDL_SCANCODE_F1)&&!is_help_key(SDL_SCANCODE_M));
 desktop_input::Snapshot host_keys;host_keys.set(SDL_SCANCODE_H);host_keys.set(SDL_SCANCODE_M);
 assert(desktop_input::buttons(g_keys,host_keys)==0);
 auto host_text=keymap::with_inputs(keymap::with_inputs("; user controls\n",keymap::Help,g_keys.inputs[keymap::Help]),keymap::Menu,g_keys.inputs[keymap::Menu]);
 g_keys=keymap::defaults();keymap::parse(host_text,g_keys,errors);
 assert(errors.empty()&&is_help_key(SDL_SCANCODE_H)&&is_menu_key(SDL_SCANCODE_M));
 keymap::parse("help = none\nmenu = none\n",g_keys,errors);
 assert(!is_help_key(SDL_SCANCODE_H)&&!is_menu_key(SDL_SCANCODE_M)&&is_menu_key(SDL_SCANCODE_F1));
 // Authenticated source lease survives pointer-only redraws, never focus,
 // stale/future clocks, viewport changes or explicit revoke.
 desktop_input::KeyboardNavigation navigation;
 desktop_input::HostEnvironment env{true,true,false,7};
 assert(!navigation.active(100,env));navigation.publish(100,7);
 assert(navigation.active(100,env)&&navigation.active(102,env));
 assert(!navigation.active(99,env)&&!navigation.active(103,env));
 auto changed_env=env;changed_env.focused=false;assert(!navigation.active(100,changed_env));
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
 auto controls=keymap::defaults();desktop_input::Snapshot held;
 held.set(SDL_SCANCODE_W);
 assert(!(desktop_input::buttons(controls,held)&(1u<<4))); // gameplay remains stick
 assert(at1_host_input::menu_keyboard_buttons(desktop_input::resolve_actions(controls,held))&(1u<<4));
 for(int frame=0;frame<120;++frame)assert(at1_host_input::menu_keyboard_buttons(desktop_input::resolve_actions(controls,held))&(1u<<4));
 held.set(SDL_SCANCODE_DOWN);assert(!(at1_host_input::menu_keyboard_buttons(desktop_input::resolve_actions(controls,held))&((1u<<4)|(1u<<6))));
 held={};assert(keymap::assign_input(controls,keymap::LeftUp,SDL_SCANCODE_U,changed,message));
 held.set(SDL_SCANCODE_W);assert(!(at1_host_input::menu_keyboard_buttons(desktop_input::resolve_actions(controls,held))&(1u<<4)));
 held={};held.set(SDL_SCANCODE_U);held.set(SDL_SCANCODE_RETURN);
 const auto menu_mask=at1_host_input::menu_keyboard_buttons(desktop_input::resolve_actions(controls,held));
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
