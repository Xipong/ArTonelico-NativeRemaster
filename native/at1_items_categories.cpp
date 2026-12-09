#include "at1_items_categories.hpp"
#include <algorithm>
#include <cmath>
namespace ps2::at1_items_categories {
namespace {
using Ram=SourceRamView;
constexpr unsigned table=0x421260,atlas=0x413318;
constexpr unsigned record(unsigned i){return table+48*(i<4?3+5*i:22+3*(i-4));}
bool state(Ram r,Binding b,Snapshot &out){
 if(!b.active||!b.generation||!b.owner||(b.owner&15)||!r.range(b.owner,29472)||!r.range(table,59*48)||!r.range(atlas,60))return false;
 const auto o=b.owner,c=o+1524,s=c+4,v=c+1048;
 if(r.u16(o)||r.u16(o+2)||r.u32(o+1032)!=1||r.u32(o+8)!=o||r.u32(o+20)!=0x2c48ec||r.u32(o+24)!=0x2c492c||r.u32(o+432)!=0x2c4aa4)return false;
 const int selected=r.s16(c+1032);
 if(selected<0||selected>7||r.u32(o+29432)!=unsigned(selected)||r.u32(c)!=0||r.s16(s+1024)!=1||r.s16(s+1026)!=8||r.s16(s+1030)!=0||!(r.u16(s+1036)&0x100))return false;
 if(r.u32(v)!=table||!r[v+17]||r[v+44]!=128||r.u32(v+96)>1||r.s16(atlas+12)!=46||r.s16(atlas+16)||r.s16(atlas+18))return false;
 out.binding=b;out.selected=selected;out.selector_flags=r.u16(s+1036);
 out.layout={r.u32(v),r.u16(v+8),r.u16(v+10),r.u16(v+72),r.u16(v+76)};
 for(unsigned i=0;i<8;++i){const auto a=record(i);const unsigned x=i<4?42*i:168+13*(i-4),width=i<4?42:14;
  if(r.u32(a)!=atlas||r.s16(a+4)!=int(x)||r.s16(a+6)!=0||r.s16(a+8)!=0||r.u16(a+12)!=25||r.u32(a+16)!=width||r.u32(a+20)!=46)return false;
  out.enabled[i]=r[s+i];
 }
 return true;
}
bool identity(const Snapshot&a,const Snapshot&b){return a.binding==b.binding&&a.selected==b.selected&&a.selector_flags==b.selector_flags&&a.enabled==b.enabled&&a.layout==b.layout;}
}
bool active(Ram r,Binding b){Snapshot s{};return state(r,b,s);}
bool matches(Ram r,const Snapshot&p){Snapshot now{};return state(r,p.binding,now)&&identity(p,now);}
bool same_surface(const Snapshot&a,const Snapshot&b){
 if(!identity(a,b)||a.viewport.left!=b.viewport.left||a.viewport.top!=b.viewport.top||a.viewport.width!=b.viewport.width||a.viewport.height!=b.viewport.height||a.viewport.revision!=b.viewport.revision)return false;
 for(unsigned i=0;i<8;++i){const auto &x=a.tabs[i],&y=b.tabs[i];if(x.left!=y.left||x.top!=y.top||x.right!=y.right||x.bottom!=y.bottom)return false;}return true;
}
void Bridge::cancel(){drawing_=failed_=false;staged_={};seen_.fill(false);}
bool Bridge::begin(Ram r,Binding b,std::uint64_t frame,Viewport viewport,unsigned object,unsigned caller){
 cancel();if(!supported_||!frame||!::at1::ui_coordinates::source::valid(viewport)||object!=b.owner+1524||caller!=0x2c4970||!state(r,b,staged_))return false;
 staged_.frame=frame;staged_.viewport=viewport;drawing_=true;return true;
}
bool Bridge::row(Ram r,unsigned sp,unsigned descriptor){
 if(!drawing_||failed_)return false;
 auto fail=[&]{failed_=true;return false;};Snapshot now{};
 if(!r.range(sp,2480)||!state(r,staged_.binding,now)||!identity(now,staged_))return fail();
 const auto c=staged_.binding.owner+1524;
 // 11E444 dispatches either through the animated widget or straight to
 // the descriptor list. Both paths finish the same category draw.
 const bool direct=r.u32(c+1048+96)==1;
 const unsigned widget_stack=sp+(direct?2288:2352);
 if(r.u32(sp+2216)!=0x1163f4||r.u32(sp+2256)!=0x11907c||
    r.u32(sp+2272)!=(direct?0x11e4e8u:0x13d0d0u)||
    r.u32(widget_stack)!=c+1048||r.u32(widget_stack+16)!=0x11e430||
    r.u32(widget_stack+48)!=0x2c479c||r.u32(widget_stack+120)!=0x2c4970)return fail();
 if(!direct&&(r.u32(sp+2336)!=0x11e4c4||r.u32(sp+2312)!=c))return fail();
 unsigned i=0;while(i<8&&descriptor!=record(i))++i;if(i==8||seen_[i])return fail();
 const auto p=sp+1696;const unsigned width=i<4?42:14;
 if(r.u32(p+24)!=atlas||r.u32(p+8)!=width*16||(r.u32(p+28)&7)!=5||r.s16(p+20)!=0)return fail();
 const int x=static_cast<std::int32_t>(r.u32(p)),y=static_cast<std::int32_t>(r.u32(p+4));
 const int origin_x=(1728+static_cast<std::int16_t>(staged_.layout[1]))*16;
 const int origin_y=(1824+static_cast<std::int16_t>(staged_.layout[2]))*16;
 if(x!=origin_x+r.s16(descriptor+4)*16||y!=origin_y)return fail();
 const int left=x/16-1728,top=y/16-1824;
 if(left<0||top<0||left+int(width)>640||top+46>448)return fail();
 staged_.tabs[i]={left,top,left+int(width),top+46};seen_[i]=true;return true;
}
bool Bridge::finish(Ram r,unsigned sp,unsigned object,Snapshot &out){
 out={};const bool was=drawing_;drawing_=false;Snapshot now{};
 if(!was||failed_||object!=staged_.binding.owner+1524||!r.range(sp,64)||r.u32(sp+56)!=0x2c4970||!std::all_of(seen_.begin(),seen_.end(),[](bool v){return v;})||!state(r,staged_.binding,now)||!identity(now,staged_))return false;
 out=staged_;return true;
}
int Bridge::hit(Ram r,Binding b,const Snapshot&p,double x,double y,std::uint64_t revision)const{
 Snapshot now{};if(!supported_||b!=p.binding||revision!=p.viewport.revision||!::at1::ui_coordinates::source::valid(p.viewport)||!std::isfinite(x)||!std::isfinite(y)||!state(r,b,now)||!identity(p,now))return -1;
 const auto point=::at1::ui_coordinates::source::to_logical(p.viewport,{x,y});x=point.x;y=point.y;
 int hit=-1;for(int i=0;i<8;++i){const auto &a=p.tabs[i];if(x>=a.left&&x<a.right&&y>=a.top&&y<a.bottom){if(hit>=0)return -1;hit=i;}}
 return hit>=0&&(p.enabled[hit]&1)?hit:-1;
}
}
