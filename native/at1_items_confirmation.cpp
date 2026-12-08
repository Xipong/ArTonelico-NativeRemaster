#include "at1_items_confirmation.hpp"
#include <algorithm>
#include <cmath>
namespace ps2::at1_items_confirmation {
namespace {
using Ram=std::span<const std::uint8_t>;
bool fits(Ram r,unsigned p,unsigned n){return p<=r.size()&&n<=r.size()-p;}
unsigned h(Ram r,unsigned p){return r[p]|unsigned(r[p+1])<<8;}
int sh(Ram r,unsigned p){return static_cast<std::int16_t>(h(r,p));}
unsigned w(Ram r,unsigned p){return h(r,p)|h(r,p+2)<<16;}
constexpr unsigned table=0x417c30,record=table+96;
bool state(Ram r,Binding b,Snapshot &out){
 if(!b.active||!b.generation||!b.owner||(b.owner&15)||!fits(r,b.owner,29472)||!fits(r,table,240))return false;
 const auto o=b.owner,v=o+28224,s=v+28;
 if(h(r,o)!=1||h(r,o+2)!=1||w(r,o+1032)!=2||h(r,o+834)!=0||w(r,o+8)!=o||w(r,o+20)!=0x2c48ec||w(r,o+24)!=0x2c492c||w(r,o+36)!=0x2c514c||w(r,o+436)!=0x2c5204)return false;
 const int selected=sh(r,s+1030);
 if(selected<0||selected>1||sh(r,s+1024)!=2||sh(r,s+1026)!=1||sh(r,s+1028)!=0||!(h(r,s+1036)&0x100))return false;
 if(w(r,v)!=table||w(r,v+12)!=2||w(r,v+16)!=1||w(r,v+20)!=0||w(r,v+24)!=o+29304||r[v+1070]!=128||w(r,v+1076)!=0x3f800000)return false;
 if(w(r,record)!=0x412220||sh(r,record+4)||sh(r,record+6)||sh(r,record+8)||h(r,record+12)!=25||w(r,record+16)!=190||w(r,record+20)!=23)return false;
 out.binding=b;out.selected=selected;out.selector_flags=h(r,s+1036);out.item=w(r,o+29436);
 out.layout={w(r,v+4),w(r,v+8),w(r,v+12),w(r,v+24),w(r,o+29308),w(r,o+29316)};
 for(unsigned i=0;i<2;++i)out.enabled[i]=r[s+i];
 return true;
}
// Focus can change while the same choices are on screen. A commit checks
// its selected row separately, after the original setter has run.
bool identity(const Snapshot&a,const Snapshot&b){return a.binding==b.binding&&a.selector_flags==b.selector_flags&&a.enabled==b.enabled&&a.layout==b.layout&&a.item==b.item;}
bool view(Viewport v) { return ::at1::ui_coordinates::source::valid(v); }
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
 cancel();if(!supported_||!frame||!view(viewport)||object!=b.owner+28224||caller!=0x2c49a0||!state(r,b,staged_))return false;
 staged_.frame=frame;staged_.viewport=viewport;drawing_=true;return true;
}
bool Bridge::row(Ram r,unsigned sp,unsigned descriptor){
 if(!drawing_||failed_)return false;
 auto fail=[&]{failed_=true;return false;};Snapshot now{};
 if(!fits(r,sp,2480)||!state(r,staged_.binding,now)||now.selected!=staged_.selected||!identity(now,staged_))return fail();
 const auto v=staged_.binding.owner+28224;
 // Exact original two-option widget -> template loop -> packet producer.
 if(w(r,sp+2216)!=0x1163f4||w(r,sp+2256)!=0x11907c||w(r,sp+2272)!=0x2bedf4||w(r,sp+2376)!=0x2c49a0||w(r,sp+2224)!=v)return fail();
 const unsigned i=w(r,sp+2232);if(i>1||descriptor!=record||seen_[i])return fail();
 const auto p=sp+1696;const unsigned width=190;
 if(w(r,p+24)!=0x412220||w(r,p+8)!=width*16||(w(r,p+28)&7)!=5||sh(r,p+20)!=0)return fail();
 const int x=static_cast<std::int32_t>(w(r,p)),y=static_cast<std::int32_t>(w(r,p+4));
 const int left=x/16-1728,top=y/16-1824;
 if((x&15)||(y&15)||left!=int(staged_.layout[0])||top<0||left<0||left+190>640||top+23>448)return fail();
 staged_.tabs[i]={left,top,left+int(width),top+23};seen_[i]=true;return true;
}
bool Bridge::finish(Ram r,unsigned sp,unsigned object,Snapshot &out){
 out={};const bool was=drawing_;drawing_=false;Snapshot now{};
 if(!was||failed_||object!=staged_.binding.owner+28224||!fits(r,sp,96)||w(r,sp+88)!=0x2c49a0||!std::all_of(seen_.begin(),seen_.end(),[](bool v){return v;})||!state(r,staged_.binding,now)||now.selected!=staged_.selected||!identity(now,staged_))return false;
 if(staged_.tabs[0].bottom>staged_.tabs[1].top)return false;out=staged_;return true;
}
int Bridge::hit(Ram r,Binding b,const Snapshot&p,double x,double y,std::uint64_t revision)const{
 Snapshot now{};if(!supported_||b!=p.binding||revision!=p.viewport.revision||!view(p.viewport)||!std::isfinite(x)||!std::isfinite(y)||!state(r,b,now)||!identity(p,now))return -1;
 const auto point=::at1::ui_coordinates::source::to_logical(p.viewport,{x,y});x=point.x;y=point.y;
 int hit=-1;for(int i=0;i<2;++i){const auto &a=p.tabs[i];if(x>=a.left&&x<a.right&&y>=a.top&&y<a.bottom){if(hit>=0)return -1;hit=i;}}
 return hit>=0&&(p.enabled[hit]&1)?hit:-1;
}
}
