#include "at1_items_categories.hpp"
#include <algorithm>
#include <cmath>
namespace ps2::at1_items_categories {
namespace {
using Ram=std::span<const std::uint8_t>;
bool fits(Ram r,unsigned p,unsigned n){return p<=r.size()&&n<=r.size()-p;}
unsigned h(Ram r,unsigned p){return r[p]|unsigned(r[p+1])<<8;}
int sh(Ram r,unsigned p){return static_cast<std::int16_t>(h(r,p));}
unsigned w(Ram r,unsigned p){return h(r,p)|h(r,p+2)<<16;}
constexpr unsigned table=0x421260,atlas=0x413318;
constexpr unsigned record(unsigned i){return table+48*(i<4?3+5*i:22+3*(i-4));}
bool state(Ram r,Binding b,Snapshot &out){
 if(!b.active||!b.generation||!b.owner||(b.owner&15)||!fits(r,b.owner,29472)||!fits(r,table,59*48)||!fits(r,atlas,60))return false;
 const auto o=b.owner,c=o+1524,s=c+4,v=c+1048;
 if(h(r,o)||h(r,o+2)||w(r,o+1032)!=1||w(r,o+8)!=o||w(r,o+20)!=0x2c48ec||w(r,o+24)!=0x2c492c||w(r,o+432)!=0x2c4aa4)return false;
 const int selected=sh(r,c+1032);
 if(selected<0||selected>7||w(r,o+29432)!=unsigned(selected)||w(r,c)!=0||sh(r,s+1024)!=1||sh(r,s+1026)!=8||sh(r,s+1030)!=0||!(h(r,s+1036)&0x100))return false;
 if(w(r,v)!=table||!r[v+17]||r[v+44]!=128||w(r,v+96)>1||sh(r,atlas+12)!=46||sh(r,atlas+16)||sh(r,atlas+18))return false;
 out.binding=b;out.selected=selected;out.selector_flags=h(r,s+1036);
 out.layout={w(r,v),h(r,v+8),h(r,v+10),h(r,v+72),h(r,v+76)};
 for(unsigned i=0;i<8;++i){const auto a=record(i);const unsigned x=i<4?42*i:168+13*(i-4),width=i<4?42:14;
  if(w(r,a)!=atlas||sh(r,a+4)!=int(x)||sh(r,a+6)!=0||sh(r,a+8)!=0||h(r,a+12)!=25||w(r,a+16)!=width||w(r,a+20)!=46)return false;
  out.enabled[i]=r[s+i];
 }
 return true;
}
bool identity(const Snapshot&a,const Snapshot&b){return a.binding==b.binding&&a.selected==b.selected&&a.selector_flags==b.selector_flags&&a.enabled==b.enabled&&a.layout==b.layout;}
bool view(Viewport v) { return ::at1::ui_coordinates::source::valid(v); }
}
bool active(Ram r,Binding b){Snapshot s{};return state(r,b,s);}
bool matches(Ram r,const Snapshot&p){Snapshot now{};return state(r,p.binding,now)&&identity(p,now);}
bool same_surface(const Snapshot&a,const Snapshot&b){
 if(!identity(a,b)||a.viewport.left!=b.viewport.left||a.viewport.top!=b.viewport.top||a.viewport.width!=b.viewport.width||a.viewport.height!=b.viewport.height||a.viewport.revision!=b.viewport.revision)return false;
 for(unsigned i=0;i<8;++i){const auto &x=a.tabs[i],&y=b.tabs[i];if(x.left!=y.left||x.top!=y.top||x.right!=y.right||x.bottom!=y.bottom)return false;}return true;
}
void Bridge::cancel(){drawing_=failed_=false;staged_={};seen_.fill(false);}
bool Bridge::begin(Ram r,Binding b,std::uint64_t frame,Viewport viewport,unsigned object,unsigned caller){
 cancel();if(!supported_||!frame||!view(viewport)||object!=b.owner+1524||caller!=0x2c4970||!state(r,b,staged_))return false;
 staged_.frame=frame;staged_.viewport=viewport;drawing_=true;return true;
}
bool Bridge::row(Ram r,unsigned sp,unsigned descriptor){
 if(!drawing_||failed_)return false;
 auto fail=[&]{failed_=true;return false;};Snapshot now{};
 if(!fits(r,sp,2480)||!state(r,staged_.binding,now)||!identity(now,staged_))return fail();
 const auto c=staged_.binding.owner+1524;
 // 11E444 dispatches either through the animated widget or straight to
 // the descriptor list. Both paths finish the same category draw.
 const bool direct=w(r,c+1048+96)==1;
 const unsigned widget_stack=sp+(direct?2288:2352);
 if(w(r,sp+2216)!=0x1163f4||w(r,sp+2256)!=0x11907c||
    w(r,sp+2272)!=(direct?0x11e4e8u:0x13d0d0u)||
    w(r,widget_stack)!=c+1048||w(r,widget_stack+16)!=0x11e430||
    w(r,widget_stack+48)!=0x2c479c||w(r,widget_stack+120)!=0x2c4970)return fail();
 if(!direct&&(w(r,sp+2336)!=0x11e4c4||w(r,sp+2312)!=c))return fail();
 unsigned i=0;while(i<8&&descriptor!=record(i))++i;if(i==8||seen_[i])return fail();
 const auto p=sp+1696;const unsigned width=i<4?42:14;
 if(w(r,p+24)!=atlas||w(r,p+8)!=width*16||(w(r,p+28)&7)!=5||sh(r,p+20)!=0)return fail();
 const int x=static_cast<std::int32_t>(w(r,p)),y=static_cast<std::int32_t>(w(r,p+4));
 const int origin_x=(1728+static_cast<std::int16_t>(staged_.layout[1]))*16;
 const int origin_y=(1824+static_cast<std::int16_t>(staged_.layout[2]))*16;
 if(x!=origin_x+sh(r,descriptor+4)*16||y!=origin_y)return fail();
 const int left=x/16-1728,top=y/16-1824;
 if(left<0||top<0||left+int(width)>640||top+46>448)return fail();
 staged_.tabs[i]={left,top,left+int(width),top+46};seen_[i]=true;return true;
}
bool Bridge::finish(Ram r,unsigned sp,unsigned object,Snapshot &out){
 out={};const bool was=drawing_;drawing_=false;Snapshot now{};
 if(!was||failed_||object!=staged_.binding.owner+1524||!fits(r,sp,64)||w(r,sp+56)!=0x2c4970||!std::all_of(seen_.begin(),seen_.end(),[](bool v){return v;})||!state(r,staged_.binding,now)||!identity(now,staged_))return false;
 out=staged_;return true;
}
int Bridge::hit(Ram r,Binding b,const Snapshot&p,double x,double y,std::uint64_t revision)const{
 Snapshot now{};if(!supported_||b!=p.binding||revision!=p.viewport.revision||!view(p.viewport)||!std::isfinite(x)||!std::isfinite(y)||!state(r,b,now)||!identity(p,now))return -1;
 const auto point=::at1::ui_coordinates::source::to_logical(p.viewport,{x,y});x=point.x;y=point.y;
 int hit=-1;for(int i=0;i<8;++i){const auto &a=p.tabs[i];if(x>=a.left&&x<a.right&&y>=a.top&&y<a.bottom){if(hit>=0)return -1;hit=i;}}
 return hit>=0&&(p.enabled[hit]&1)?hit:-1;
}
}
