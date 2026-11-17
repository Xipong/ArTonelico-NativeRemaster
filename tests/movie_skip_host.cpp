// Real SDL events and production host policies; original skip tail prepended.
#include "at1_host_input.hpp"
static unsigned checks=0;
static unsigned consume(std::uint16_t edge,unsigned counter=31,std::uint8_t inhibit=0){
 constexpr std::uint32_t object=0x100000,stack=0x200000,gp=0x300000;
 Cpu c;c.r[16].d[0]=object;c.r[29].d[0]=stack;c.r[28].d[0]=gp;
 write(object+200,counter);write<std::uint32_t>(0xadea30,edge);write(gp-28676,inhibit);
 write<std::uint64_t>(stack,0xabc);write<std::uint64_t>(stack+8,0xdef);write<std::uint64_t>(stack+16,0x14d034);
 original_gate(c);assert(c.pc==0x14d034&&c.r[29].w[0]==stack+32);++checks;return c.r[2].w[0];
}
int main(){
 SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");assert(SDL_Init(SDL_INIT_VIDEO)==0);
 auto* window=SDL_CreateWindow("Movie input qualification",0,0,960,720,0);assert(window);
 auto config=at1_host_input::defaults();assert(config.inputs[keymap::Start]==std::vector<int>{SDL_SCANCODE_P});
 std::string message;std::vector<int> changed;auto remapped=config;
 assert(keymap::assign_input(remapped,keymap::Start,SDL_SCANCODE_H,changed,message));
 auto text=at1_host_input::edited_file_text(at1_host_input::default_file_text(),remapped,changed);
 auto restored=at1_host_input::defaults();std::vector<std::string> errors;keymap::parse(text,restored,errors);
 assert(errors.empty()&&restored.inputs[keymap::Start]==remapped.inputs[keymap::Start]);
 for(auto controls:{config,restored})for(bool wide:{false,true}){
  desktop_input::State state;state.bind(window);state.set_focus(true);desktop_input::keyboard_navigation().revoke();
  const int key=controls.inputs[keymap::Start].front();
  auto event=[&](Uint32 type,int code,bool allowed=true,bool repeat=false,Uint32 id=0){
   SDL_Event e{};e.type=type;e.key.windowID=id?id:SDL_GetWindowID(window);e.key.keysym.scancode=SDL_Scancode(code);e.key.repeat=repeat;
   state.handle(e,allowed,wide,10);
  };
  auto held=[&](unsigned frame){return desktop_input::buttons(controls,state.sample(frame));};
  // Short DOWN/UP survives host polls before EE frame advance.
  event(SDL_KEYDOWN,key);event(SDL_KEYUP,key);auto first=held(10);assert(first&8);assert(consume(first)==2);
  assert(held(10)==first);assert(held(11)==0);
  // Explicit rising-edge handoff model, not an original pad-driver execution.
  event(SDL_KEYDOWN,key);std::uint16_t previous=0;unsigned skipped=0;
  for(unsigned frame=12;frame<20;++frame){auto now=held(frame);skipped+=consume(now&~previous)==2;previous=now;}
  assert(skipped==1);event(SDL_KEYUP,key);assert(held(20)==0);
  event(SDL_KEYDOWN,key,true,true);assert(held(21)==0);
  event(SDL_KEYDOWN,key,true,false,SDL_GetWindowID(window)+100);assert(held(22)==0);
  event(SDL_KEYDOWN,key);state.set_focus(false);assert(held(23)==0);state.set_focus(true);assert(held(24)==0);event(SDL_KEYUP,key);
  event(SDL_KEYDOWN,key);state.suppress();assert(held(25)==0);event(SDL_KEYDOWN,key);assert(held(26)==0);event(SDL_KEYUP,key);
  event(SDL_KEYDOWN,key,false);assert(held(27)==0);event(SDL_KEYUP,key,false);
  event(SDL_KEYDOWN,key);event(SDL_KEYUP,key);assert(consume(held(28))==2);assert(held(29)==0);
  event(SDL_KEYDOWN,SDL_SCANCODE_ESCAPE);event(SDL_KEYUP,SDL_SCANCODE_ESCAPE);assert(consume(held(30))==0);assert(held(31)==0);
  if(key!=SDL_SCANCODE_P){event(SDL_KEYDOWN,SDL_SCANCODE_P);event(SDL_KEYUP,SDL_SCANCODE_P);assert(consume(held(32))==0);}
  assert(consume(8,30)==0);assert(consume(8,31,1)==0);assert(consume(8,31,255)==0);
  assert(!desktop_input::keyboard_navigation().active(10,desktop_input::pointer_bridge().environment()));
 }
 // Even a hand-edited reserved binding must not leak a host command to skip.
 for(int reserved:{SDL_SCANCODE_F1,SDL_SCANCODE_F2,SDL_SCANCODE_F5,SDL_SCANCODE_F8,SDL_SCANCODE_F9,SDL_SCANCODE_F11}) {
  auto controls=config;controls.inputs[keymap::Start]={reserved};
  desktop_input::State state;state.bind(window);state.set_focus(true);
  SDL_Event e{};e.type=SDL_KEYDOWN;e.key.windowID=SDL_GetWindowID(window);e.key.keysym.scancode=SDL_Scancode(reserved);
  state.handle(e,true,false,40);assert(consume(desktop_input::buttons(controls,state.sample(40)))==0);
 }
 assert(at1_host_input::pad_mask(SDL_CONTROLLER_BUTTON_START)==8);
 assert(consume(at1_host_input::pad_mask(SDL_CONTROLLER_BUTTON_START))==2);
 assert(consume(at1_host_input::pad_mask(SDL_CONTROLLER_BUTTON_A))==0);
 SDL_DestroyWindow(window);SDL_Quit();std::cout<<"SDL movie skip PASS: "<<checks<<" original consumer checks\n";
}
