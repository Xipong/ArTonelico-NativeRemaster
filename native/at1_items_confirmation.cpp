#include "at1_items_confirmation.hpp"
#include <algorithm>
#include <cmath>
namespace ps2::at1_items_confirmation {
namespace {
using Ram=SourceRamView;
constexpr unsigned table=0x417c30,record=table+96;
bool state(Ram r,Binding b,Snapshot &out){
 if(!b.active||!b.generation||!b.owner||(b.owner&15)||!r.range(b.owner,29472)||!r.range(table,240))return false;
 const auto o=b.owner,v=o+28224,s=v+28;
 if(r.u16(o)!=1||r.u16(o+2)!=1||r.u32(o+1032)!=2||r.u16(o+834)!=0||r.u32(o+8)!=o||r.u32(o+20)!=0x2c48ec||r.u32(o+24)!=0x2c492c||r.u32(o+36)!=0x2c514c||r.u32(o+436)!=0x2c5204)return false;
 const int selected=r.s16(s+1030);
 if(selected<0||selected>1||r.s16(s+1024)!=2||r.s16(s+1026)!=1||r.s16(s+1028)!=0||!(r.u16(s+1036)&0x100))return false;
 if(r.u32(v)!=table||r.u32(v+12)!=2||r.u32(v+16)!=1||r.u32(v+20)!=0||r.u32(v+24)!=o+29304||r[v+1070]!=128||r.u32(v+1076)!=0x3f800000)return false;
 if(r.u32(record)!=0x412220||r.s16(record+4)||r.s16(record+6)||r.s16(record+8)||r.u16(record+12)!=25||r.u32(record+16)!=190||r.u32(record+20)!=23)return false;
 out.binding=b;out.selected=selected;out.selector_flags=r.u16(s+1036);out.item=r.u32(o+29436);
 out.layout={r.u32(v+4),r.u32(v+8),r.u32(v+12),r.u32(v+24),r.u32(o+29308),r.u32(o+29316)};
 for(unsigned i=0;i<2;++i)out.enabled[i]=r[s+i];
 return true;
}
// Focus can change while the same choices are on screen. A commit checks
// its selected row separately, after the original setter has run.
bool identity(const Snapshot&a,const Snapshot&b){return a.binding==b.binding&&a.selector_flags==b.selector_flags&&a.enabled==b.enabled&&a.layout==b.layout&&a.item==b.item;}
}
bool active(Ram r,Binding b){Snapshot s{};return state(r,b,s);}
bool matches_after_focus(Ram ram, const Snapshot &image, int selected) {
    Snapshot now{};
    return state(ram, image.binding, now) && now.selected == selected && identity(now, image);
}
bool same_surface(const Snapshot&a,const Snapshot&b){
 if(!identity(a,b)||a.viewport.left!=b.viewport.left||a.viewport.top!=b.viewport.top||a.viewport.width!=b.viewport.width||a.viewport.height!=b.viewport.height||a.viewport.revision!=b.viewport.revision)return false;
 for(unsigned i=0;i<2;++i){const auto &x=a.tabs[i],&y=b.tabs[i];if(x.left!=y.left||x.top!=y.top||x.right!=y.right||x.bottom!=y.bottom)return false;}return true;
}
void Bridge::cancel(){drawing_=failed_=false;staged_={};seen_.fill(false);}
bool Bridge::begin(Ram r,Binding b,std::uint64_t frame,Viewport viewport,unsigned object,unsigned caller){
 cancel();if(!supported_||!frame||!::at1::ui_coordinates::source::valid(viewport)||object!=b.owner+28224||caller!=0x2c49a0||!state(r,b,staged_))return false;
 staged_.frame=frame;staged_.viewport=viewport;drawing_=true;return true;
}
bool Bridge::row(Ram r,unsigned sp,unsigned descriptor){
 if(!drawing_||failed_)return false;
 auto fail=[&]{failed_=true;return false;};Snapshot now{};
 if(!r.range(sp,2480)||!state(r,staged_.binding,now)||now.selected!=staged_.selected||!identity(now,staged_))return fail();
 const auto v=staged_.binding.owner+28224;
 // Exact original two-option widget -> template loop -> packet producer.
 if(r.u32(sp+2216)!=0x1163f4||r.u32(sp+2256)!=0x11907c||r.u32(sp+2272)!=0x2bedf4||r.u32(sp+2376)!=0x2c49a0||r.u32(sp+2224)!=v)return fail();
 const unsigned i=r.u32(sp+2232);if(i>1||descriptor!=record||seen_[i])return fail();
 const auto p=sp+1696;const unsigned width=190;
 if(r.u32(p+24)!=0x412220||r.u32(p+8)!=width*16||(r.u32(p+28)&7)!=5||r.s16(p+20)!=0)return fail();
 const int x=static_cast<std::int32_t>(r.u32(p)),y=static_cast<std::int32_t>(r.u32(p+4));
 const int left=x/16-1728,top=y/16-1824;
 if((x&15)||(y&15)||left!=int(staged_.layout[0])||top<0||left<0||left+190>640||top+23>448)return fail();
 staged_.tabs[i]={left,top,left+int(width),top+23};seen_[i]=true;return true;
}
bool Bridge::finish(Ram r,unsigned sp,unsigned object,Snapshot &out){
 out={};const bool was=drawing_;drawing_=false;Snapshot now{};
 if(!was||failed_||object!=staged_.binding.owner+28224||!r.range(sp,96)||r.u32(sp+88)!=0x2c49a0||!std::all_of(seen_.begin(),seen_.end(),[](bool v){return v;})||!state(r,staged_.binding,now)||now.selected!=staged_.selected||!identity(now,staged_))return false;
 if(staged_.tabs[0].bottom>staged_.tabs[1].top)return false;out=staged_;return true;
}
int Bridge::hit(Ram r,Binding b,const Snapshot&p,double x,double y,std::uint64_t revision)const{
 Snapshot now{};if(!supported_||b!=p.binding||revision!=p.viewport.revision||!::at1::ui_coordinates::source::valid(p.viewport)||!std::isfinite(x)||!std::isfinite(y)||!state(r,b,now)||!identity(p,now))return -1;
 const auto point=::at1::ui_coordinates::source::to_logical(p.viewport,{x,y});x=point.x;y=point.y;
 int hit=-1;for(int i=0;i<2;++i){const auto &a=p.tabs[i];if(x>=a.left&&x<a.right&&y>=a.top&&y<a.bottom){if(hit>=0)return -1;hit=i;}}
 return hit>=0&&(p.enabled[hit]&1)?hit:-1;
}
}
