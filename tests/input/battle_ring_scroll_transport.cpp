#include "desktop_pointer.hpp"
#include <cassert>
int main(){
 desktop_input::PointerBridge p;
 p.publish_environment({true,true,false,7});
 p.publish({desktop_input::SurfaceKind::menu,11,100,true,true,true});
 desktop_input::PointerCommand c{};
 assert(p.click(100,100,100,false).owned);
 assert(p.wheel(100,100,100,1).owned);
 assert(!p.take(100,11,c,true)); // cannot steal the existing click
 assert(p.take(100,11,c)&&c.action==desktop_input::PointerAction::activate);
 assert(p.take(100,11,c,true)&&c.action==desktop_input::PointerAction::increment);
 assert(!p.take(100,11,c,true));
 assert(p.wheel(100,100,100,3).owned);
 for(int n=0;n<3;++n)assert(p.take(100,11,c,true)&&c.action==desktop_input::PointerAction::increment);
 assert(!p.take(100,11,c,true));
 assert(p.wheel(100,100,100,-4).owned);
 for(int n=0;n<4;++n)assert(p.take(100,11,c,true)&&c.action==desktop_input::PointerAction::decrement);
 assert(!p.take(100,11,c,true));
 p.click(100,100,100,true);assert(!p.take(100,11,c,true));
 assert(p.take(100,11,c)&&c.action==desktop_input::PointerAction::cancel);
 p.wheel(100,100,100,-1);assert(!p.take(103,11,c,true));
 p.publish({desktop_input::SurfaceKind::menu,12,103,true,true,true});
 assert(!p.take(103,12,c));
 assert(p.wheel(103,100,100,4).owned);
 for(int i=0;i<4;++i)assert(p.take(103,12,c,true)&&c.action==desktop_input::PointerAction::increment);
 assert(!p.take(103,12,c,true));
 assert(p.wheel(103,100,100,-3).owned);
 for(int i=0;i<3;++i)assert(p.take(103,12,c,true)&&c.action==desktop_input::PointerAction::decrement);
 assert(!p.take(103,12,c,true));
}
