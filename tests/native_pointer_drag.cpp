#include "desktop_pointer.hpp"
#include <cassert>
int main(){
 using namespace desktop_input;PointerBridge b;PointerCommand c;
 b.publish_environment({true,true,false,false,1});
 Surface s{SurfaceKind::menu,1,10,false,false,true,37,{{{4,{100,200,300,400}},{5,{100,500,300,700}}}}};b.publish(s);
 assert(b.click(10,150,250,false).owned);assert(b.take(10,1,c));assert(c.action==PointerAction::position&&c.target==4&&c.gesture);
 const auto first=c.gesture;
 assert(b.drag(10,250,600).owned);assert(b.take(10,1,c)&&c.target==4); // cannot jump rows
 s.generation=2;s.frame=11;b.publish(s);
 assert(b.drag(11,299,350).owned);assert(b.take(11,2,c)&&c.gesture==first&&c.x==299);
 for(int x=100;x<280;++x)b.drag(11,x,350);
 b.drag(11,280,350,true);assert(b.take(11,2,c)&&c.x==280);assert(!b.take(11,2,c));assert(!b.drag(11,150,350).owned);
 // A new physical press gets a new gesture. Owner change cannot adopt it.
 b.click(11,150,250,false);assert(b.take(11,2,c)&&c.gesture!=first);
 s.drag_owner=38;b.publish(s);assert(!b.drag(11,250,350).owned);
 b.click(11,150,250,false);b.publish_environment({true,false,false,false,1});assert(!b.take(11,2,c));assert(!b.drag(11,150,250).owned);
 b.publish_environment({true,true,false,false,1});b.publish(s);b.click(11,150,250,false);b.drag(11,-1,250);assert(!b.take(11,2,c));assert(!b.drag(11,150,250).owned);
 b.click(11,150,250,false);b.publish_environment({true,true,false,false,2});assert(!b.take(11,2,c));assert(!b.drag(11,150,250).owned);
 b.click(11,150,250,false);b.drag(14,150,250);assert(!b.take(14,2,c));assert(!b.drag(14,150,250).owned);
 s.frame=14;b.publish(s);b.click(14,150,250,false);s.drag_regions[0].bounds[0]++;b.publish(s);assert(!b.drag(14,150,250).owned);
 b.click(14,150,250,false);b.clear();assert(!b.drag(14,150,250).owned);
 s.frame=15;b.publish(s);b.click(15,150,250,false);assert(b.take(15,2,c));
 b.drag(15,220,250,true);s.generation=3;s.frame=16;b.publish(s);
 assert(b.take(16,3,c)&&c.action==PointerAction::position&&c.x==220);assert(!b.drag(16,150,250).owned);
 s.generation=2;s.drag_owner=0;s.drag_regions={};s.frame=14;b.publish(s);b.click(14,150,250,false);assert(b.take(14,2,c)&&c.action==PointerAction::activate);
}
