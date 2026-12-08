#include "at1_items_target.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace ps2::at1_items_target {
namespace {
using Ram=std::span<const std::uint8_t>;
bool fits(Ram r,unsigned p,unsigned n){return p<=r.size()&&n<=r.size()-p;}
unsigned h(Ram r,unsigned p){return r[p]|unsigned(r[p+1])<<8;}
int sh(Ram r,unsigned p){return static_cast<std::int16_t>(h(r,p));}
unsigned w(Ram r,unsigned p){return h(r,p)|h(r,p+2)<<16;}
bool owner(Ram r,Binding b){
 const auto p=b.parent.owner,t=b.owner;
 return b.parent.active&&b.parent.generation&&b.generation&&p>=55072&&t==p-55072&&!(t&15)&&fits(r,t,54976)&&fits(r,p,29472)
  &&w(r,t+54960)==0x2c4f80&&w(r,t+8)==t&&w(r,t+20)==0x327cdc&&w(r,t+24)==0x327cfc
  &&w(r,t+32)==0x327f84&&w(r,t+432)==0x328050&&w(r,p+8)==p&&w(r,p+20)==0x2c48ec&&w(r,p+24)==0x2c492c
  &&h(r,p)==0&&h(r,p+2)==0&&w(r,p+1032)==1&&w(r,t+54924)==w(r,p+29436);
}
bool state(Ram r,Binding b,Snapshot&out){
 if(!owner(r,b))return false;
 const auto t=b.owner,g=t+1584,s=g+42912;
 // Stage 2 is an input-free animation wait, not a target selection surface.
 const auto phase=h(r,t);
 if(phase>1||h(r,t+2)!=0||w(r,t+1032)!=1||sh(r,g)!=0||sh(r,g+16)!=0||sh(r,g+42896)!=8||!(r[g+51456]&1))return false;
 const int x=sh(r,s+1028),y=sh(r,s+1030);
 if(sh(r,s+1024)!=4||sh(r,s+1026)!=2||x<0||x>=2||y<0||y>=4||!(h(r,s+1036)&0x100))return false;
 if(phase==1&&(w(r,t+36)!=0x328370||w(r,t+436)!=0x3283f4||(r[g+51456]&3)!=3||(h(r,s+1036)&0x3800)||(h(r,s+1038)&0xc040)))return false;
 if(phase==0&&(r[g+51456]&2))return false;
 out.phase=phase;out.binding=b;out.selected=y*2+x;out.flags=h(r,s+1036);out.item=w(r,t+54924);
 for(unsigned i=0;i<8;++i){
  auto &v=out.cards[i];const auto c=g+16+i*5360;
  v.actor=sh(r,c+112);v.visible=r[c+13];v.enabled=r[s+selector_ordinal(i)];v.opacity=r[c+40];v.x=w(r,c+52);v.y=w(r,c+56);
  std::copy_n(r.begin()+c+212,48,v.descriptor.begin());
  if(v.visible&&v.actor>=0&&(sh(r,c+104)!=0||w(r,c+212)!=0x411020||h(r,c+224)!=14||w(r,c+228)!=192||w(r,c+232)!=94))return false;
 }
 return true;
}
// Focus can change while the same choices are on screen. A commit checks
// its selected row separately, after the original setter has run.
bool identity(const Snapshot&a,const Snapshot&b){
 if(a.binding!=b.binding||a.phase!=b.phase||a.item!=b.item||a.flags!=b.flags)return false;
 for(unsigned i=0;i<8;++i){auto&x=a.cards[i];auto&y=b.cards[i];if(x.actor!=y.actor||x.visible!=y.visible||x.enabled!=y.enabled||x.opacity!=y.opacity||x.x!=y.x||x.y!=y.y||x.descriptor!=y.descriptor)return false;}
 return true;
}
bool view(Viewport v) { return ::at1::ui_coordinates::source::valid(v); }
}
bool active(Ram r,Binding b){Snapshot s{};return state(r,b,s);}
bool matches_after_focus(Ram ram, const Snapshot &image, int ordinal) {
    if (ordinal < 0 || ordinal >= 8) return false;
    Snapshot now{};
    const int selected = image.phase ? image.selected : ordinal;
    return state(ram, image.binding, now) && now.selected == selected && identity(now, image);
}
bool same_surface(const Snapshot&a,const Snapshot&b){
 if(!identity(a,b)||a.viewport.left!=b.viewport.left||a.viewport.top!=b.viewport.top||a.viewport.width!=b.viewport.width||a.viewport.height!=b.viewport.height||a.viewport.revision!=b.viewport.revision)return false;
 for(unsigned i=0;i<8;++i){auto&x=a.cards[i].rect;auto&y=b.cards[i].rect;if(x.left!=y.left||x.top!=y.top||x.right!=y.right||x.bottom!=y.bottom)return false;}return true;
}
void Bridge::cancel(){drawing_=failed_=false;staged_={};seen_.fill(false);}
void Bridge::reset(){cancel();live_={};}
bool Bridge::lifetime(Ram r,Parent parent,unsigned pc,unsigned t){
 if(pc==0x328628){if(t!=live_.owner)return false;reset();return true;}
 if(pc!=0x3285d8||!supported_)return false;
 if(serial_==std::numeric_limits<std::uint64_t>::max())return false;
 Binding next{parent,t,serial_+1};if(!owner(r,next))return false;
 // A different invocation of the generic native constructor cannot clear an
 // allocated modal blocker. Replace state only after authenticating its owner.
 reset();++serial_;live_=next;return true;
}
bool Bridge::begin(Ram r,std::uint64_t frame,Viewport viewport,unsigned object,unsigned caller){
 cancel();if(!supported_||!frame||!view(viewport)||object!=live_.owner+1584||caller!=0x327d34||!state(r,live_,staged_))return false;
 staged_.frame=frame;staged_.viewport=viewport;drawing_=true;return true;
}
bool Bridge::row(Ram r,unsigned sp,unsigned descriptor){
 if(!drawing_||failed_)return false;auto fail=[&]{failed_=true;return false;};Snapshot now{};
 if(!fits(r,sp,2560)||!state(r,live_,now)||now.selected!=staged_.selected||!identity(now,staged_))return fail();
 const auto g=live_.owner+1584,base=g+16+212;
 if(descriptor<base||(descriptor-base)%5360)return fail();const unsigned i=(descriptor-base)/5360;
 if(i>=8||seen_[i]||!staged_.cards[i].visible||staged_.cards[i].actor<0)return fail();
 // Original template -> card -> loop -> grid draw; unrelated Formation cards cannot qualify.
 if(w(r,sp+2232)!=descriptor-212||w(r,sp+2216)!=0x1163f4||w(r,sp+2256)!=0x2c09b8||w(r,sp+2464)!=0x2c18f4||w(r,sp+2520)!=0x2c22d4||w(r,sp+2544)!=0x327d34)return fail();
 const auto p=sp+416;int x=static_cast<std::int32_t>(w(r,p+4)),y=static_cast<std::int32_t>(w(r,p+8));
 if(w(r,p)!=0x411020||w(r,p+12)!=192*16||w(r,p+16)!=94*16||(x&15)||(y&15))return fail();
 x=x/16-1728;y=y/16-1824;if(x<0||y<0||x+192>640||y+94>448)return fail();
 staged_.cards[i].rect={x,y,x+192,y+94};seen_[i]=true;return true;
}
bool Bridge::finish(Ram r,unsigned sp,unsigned object,Snapshot&out){
 out={};const bool was=drawing_;drawing_=false;Snapshot now{};
 if(!was||failed_||object!=live_.owner+1584||!fits(r,sp,32)||w(r,sp+16)!=0x327d34||!state(r,live_,now)||now.selected!=staged_.selected||!identity(now,staged_))return false;
 bool any=false;for(unsigned i=0;i<8;++i){const auto&v=staged_.cards[i];if(v.visible&&v.actor>=0){if(!seen_[i])return false;any=true;}}
 if(!any)return false;out=staged_;return true;
}
int Bridge::hit(Ram r,const Snapshot&p,double x,double y,std::uint64_t revision)const{
 Snapshot now{};if(!supported_||live_!=p.binding||revision!=p.viewport.revision||!view(p.viewport)||!std::isfinite(x)||!std::isfinite(y)||!state(r,live_,now)||!identity(p,now))return -1;
 const auto point=::at1::ui_coordinates::source::to_logical(p.viewport,{x,y});x=point.x;y=point.y;
 int found=-1;for(unsigned i=0;i<8;++i){auto&v=p.cards[i];auto&a=v.rect;if(!v.visible||v.actor<0||!v.opacity)continue;if(x>=a.left&&x<a.right&&y>=a.top&&y<a.bottom){if(found>=0)return -1;found=i;}}
 return found>=0&&(p.cards[found].enabled&1)&&(!p.phase||p.cards[found].opacity==128)?selector_ordinal(found):-1;
}
}

