#include "desktop_input.hpp"
#include <cassert>
#include <iostream>
int main(){
 using namespace desktop_input;
 SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");assert(SDL_Init(SDL_INIT_VIDEO)==0);
 auto *window=SDL_CreateWindow("NO GAME drag input",0,0,960,720,0);assert(window);
 State state;state.bind(window);state.set_focus(true);state.publish_environment(false,false,true);
 auto &bridge=pointer_bridge();PointerCommand command;
 Surface surface{SurfaceKind::menu,77,10,false,false,true,42,{{{4,{20000,20000,45000,45000}},{}}}};
 bridge.publish(surface);
 SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.windowID=SDL_GetWindowID(window);
 e.button.button=SDL_BUTTON_LEFT;e.button.x=480;e.button.y=360;
 state.handle(e,true,false,10);assert(bridge.take(10,77,command));assert(command.action==PointerAction::position);
 const auto gesture=command.gesture;assert(command.x==32768&&command.y==32768);
 assert(state.sample(10).none()); // no emulated Square/confirm leak
 state.handle(e,true,false,10);assert(!bridge.take(10,77,command));
 e={};e.type=SDL_MOUSEMOTION;e.motion.windowID=SDL_GetWindowID(window);e.motion.state=SDL_BUTTON_LMASK;e.motion.x=600;e.motion.y=400;
 state.handle(e,true,false,10);assert(bridge.take(10,77,command));assert(command.gesture==gesture&&command.x==40960);
 e.type=SDL_MOUSEBUTTONUP;e.button.windowID=SDL_GetWindowID(window);e.button.button=SDL_BUTTON_LEFT;e.button.x=620;e.button.y=420;
 state.handle(e,true,false,10);assert(bridge.take(10,77,command)&&command.x==42325);assert(state.sample(10).none());
 e={};e.type=SDL_MOUSEMOTION;e.motion.windowID=SDL_GetWindowID(window);e.motion.x=630;e.motion.y=420;
 state.handle(e,true,false,10);assert(!bridge.take(10,77,command));
 auto down=[&]{e={};e.type=SDL_MOUSEBUTTONDOWN;e.button.windowID=SDL_GetWindowID(window);e.button.button=SDL_BUTTON_LEFT;e.button.x=480;e.button.y=360;state.handle(e,true,false,10);};
 down();assert(bridge.take(10,77,command));
 e={};e.type=SDL_MOUSEMOTION;e.motion.windowID=SDL_GetWindowID(window)+1;e.motion.state=SDL_BUTTON_LMASK;e.motion.x=600;e.motion.y=400;
 state.handle(e,true,false,10);assert(!bridge.take(10,77,command)); // other window can't steer
 e.motion.windowID=SDL_GetWindowID(window);e.motion.x=-1;state.handle(e,true,false,10);assert(!bridge.take(10,77,command));
 e.motion.x=600;state.handle(e,true,false,10);assert(!bridge.take(10,77,command)); // outside cancels, no reacquire
 e={};e.type=SDL_MOUSEBUTTONUP;e.button.windowID=SDL_GetWindowID(window);e.button.button=SDL_BUTTON_LEFT;state.handle(e,true,false,10);
 down();assert(bridge.take(10,77,command));state.set_focus(false);assert(!bridge.drag(10,32000,32000).owned);assert(state.sample(10).none());
 SDL_DestroyWindow(window);SDL_Quit();std::cout<<"SDL drag PASS: normalized positions, held motion, release, duplicate, foreign window, outside, focus, no pad leak\n";
}
