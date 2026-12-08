#include "at1_shop_pointer.hpp"
#include <algorithm>
#include <cmath>

namespace ps2::at1_shop_pointer {
namespace {
using Ram = std::span<const std::uint8_t>;
bool fits(Ram r, std::uint32_t p, std::uint32_t n) { return p <= r.size() && n <= r.size()-p; }
unsigned u16(Ram r, unsigned p) { return r[p] | (unsigned(r[p+1])<<8); }
int s16(Ram r, unsigned p) { return static_cast<std::int16_t>(u16(r,p)); }
unsigned u32(Ram r, unsigned p) { return u16(r,p) | (u16(r,p+2)<<16); }
bool viewport(Viewport v) { return ::at1::ui_coordinates::source::valid(v); }
bool same_view(Viewport a, Viewport b) {
    return a.revision==b.revision && a.left==b.left && a.top==b.top && a.width==b.width && a.height==b.height;
}
struct LiveList : ListState {
    ::at1::source_ui::ListRecordView records;
};
bool state(Ram ram, Binding b, LiveList &s) {
    if (!b.active || !b.generation || !b.scope || !b.stack || (b.stack&15) ||
        (b.owner&15) || !b.owner || b.owner>0x2000000-73584 || !fits(ram,b.owner,73584) || (b.phase!=3 && b.phase!=10)) return false;
    const unsigned o=b.owner,g=o+2224;
    if(u16(ram,o)!=b.phase || u16(ram,o+2)!=b.phase || (u32(ram,o+4)&1) || u32(ram,o+8)!=o ||
       u16(ram,o+1038)!=b.shop_id || u32(ram,o+28)!=17 ||
       u32(ram,o+12)!=0x2dbaf0 || u32(ram,o+16)!=0x2dbb7c ||
       u32(ram,o+20)!=0x2dbba0 || u32(ram,o+24)!=0x2dbba8 ||
       u32(ram,o+32+b.phase*4)!=(b.phase==3?0x2dc1b0u:0x2dcc7cu) ||
       u32(ram,o+432+b.phase*4)!=(b.phase==3?0x2dc1f0u:0x2dcc9cu)) return false;
    s.binding=b;s.count=s16(ram,g+68526);
    if(s.count<1 || s.count>566 || u32(ram,g)!=0x429510 || u32(ram,g+12)!=5 ||
       u32(ram,g+16)!=6 || u32(ram,g+20)!=13 || u32(ram,g+24)!=unsigned(s.count) ||
       u32(ram,g+28)!=13 || u32(ram,g+32)!=5 || u32(ram,g+36)!=g+2288 ||
       u32(ram,g+40)!=4 || u32(ram,g+44)!=72 || s16(ram,g+1082)!=s.count ||
       s16(ram,g+1084)!=1 || s16(ram,g+1086)!=0 || s16(ram,g+1090)!=std::min(s.count,5))return false;
    s.scroll=s16(ram,g+1092);s.selected=s16(ram,g+1088);
    if(s.scroll<0 || s.scroll>std::max(0,s.count-5) || u32(ram,g+2144)!=unsigned(s.scroll) ||
       s.selected<s.scroll || s.selected>=std::min(s.count,s.scroll+5))return false;
    s.visible=std::min(5,s.count-s.scroll);s.selector_flags=u16(ram,g+1094);
    if(!(s.selector_flags&0x100) || s16(ram,g+2172)!=0 || ram[g+2185]!=1 ||
       ram[g+2212]!=128 || ram[g+2214]!=0 || s16(ram,g+2252)!=0 ||
       s16(ram,g+2260)!=0 || s16(ram,g+2262)!=0)return false;
    const unsigned x=u32(ram,g+2228),y=u32(ram,g+2232);
    if((x&15)||(y&15)||x<1728*16||x>(1728+640)*16||y<1824*16||y>(1824+448)*16)return false;
    s.layout={x,y};
    if(!fits(ram,0x429510+72*48,5*48))return false;
    for(int i=0;i<5;++i){const auto a=0x429510+(72+i)*48;
      if(s16(ram,a+12)!=11 || s16(ram,a+4)!=0 || s16(ram,a+6)!=24+54*i ||
         u32(ram,a)!=0x411570 || u32(ram,a+16)!=271 || u32(ram,a+20)!=44)return false;}
    const auto count = static_cast<unsigned>(s.count);
    s.records = {ram.subspan(o + 63376, 2 * count), ram.subspan(g + 58, count), {},
                 ram.subspan(g + 2288, 104 * count)};
    return true;
}
bool same_header(const ListState &a,const ListState &b) {
    return a.binding==b.binding && a.count==b.count && a.scroll==b.scroll &&
        a.visible==b.visible && a.selector_flags==b.selector_flags && a.layout==b.layout;
}
bool matches(const Snapshot &snapshot, const LiveList &live) {
    return same_header(snapshot, live) && snapshot.records.matches(live.records);
}
bool same_rows(const Snapshot &a,const Snapshot &b) {
    for (int i=0;i<a.visible;++i) {
        const auto &x=a.rows[i],&y=b.rows[i];
        if (x.ordinal!=y.ordinal || x.item_id!=y.item_id || x.rect.left!=y.rect.left ||
            x.rect.top!=y.rect.top || x.rect.right!=y.rect.right || x.rect.bottom!=y.rect.bottom) return false;
    }
    return true;
}
} // namespace
bool same_surface(const Snapshot &a,const Snapshot &b) {
    return same_header(a,b) && a.records==b.records && same_rows(a,b) && same_view(a.viewport,b.viewport);
}
Bridge::Bridge(std::string_view sha):supported_(sha==retail_sha256) {}
void Bridge::cancel_actions() {
    armed_row_=pending_row_=-1;
    armed_.records={};
    pending_.records={};
}
void Bridge::cancel() { cancel_actions(); drawing_=false; }
void Bridge::bind(Binding b) {if(live_!=b){cancel();staged_.records={};live_=b;}}
bool Bridge::active(Ram ram) const {LiveList s{};return supported_ && state(ram,live_,s) && s.records.valid();}
bool Bridge::begin_draw(Binding b,std::uint64_t frame,Viewport v) {
    drawing_=false;seen_.fill(false);draw_failed_=false;staged_.rows={};
    if (!supported_ || b!=live_ || !b.active || !frame || !viewport(v)) return false;
    staged_.binding=b;staged_.frame=frame;staged_.viewport=v;drawing_=true;return true;
}
bool Bridge::row_draw(Ram ram,RowDraw d) {
 if(!drawing_ || draw_failed_)return false;
 auto fail=[&]{draw_failed_=true;return false;};LiveList s{};
 if(d.pc!=0x11715c || !fits(ram,d.stack,2288) || !state(ram,live_,s))return fail();
 const auto g=live_.owner+2224;
 if(u32(ram,d.stack+2216)!=0x1163f4 || u32(ram,d.stack+2232)!=g ||
    u32(ram,d.stack+2256)!=0x1425fc)return fail();
 constexpr unsigned first=0x429510+72*48;
 if(d.sprite<first || (d.sprite-first)%48)return fail();
 const unsigned i=(d.sprite-first)/48;
 if(i>=unsigned(s.visible) || seen_[i] || s16(ram,d.sprite+12)!=11)return fail();
 // Type 11 uses params+272, not type 14's +416 and not Items type25.
 const auto p=d.stack+272;
 if(u32(ram,p)!=0x411570 || u32(ram,p+4)!=s.layout[0] ||
    u32(ram,p+8)!=s.layout[1]+(24+54*i)*16 || u32(ram,p+12)!=271*16 ||
    u32(ram,p+16)!=44*16 || s16(ram,d.sprite+8)!=0)return fail();
 if(std::any_of(seen_.begin(),seen_.end(),[](bool v){return v;})){
    if(!matches(staged_,s))return fail();
 }else{
    if (!staged_.records.retain(s.records)) return fail();
    static_cast<ListState &>(staged_) = s;
 }
 seen_[i]=true;return true;
}
bool Bridge::finish_draw(Ram ram,FinishDraw d,Snapshot&out) {
 out={};LiveList s{};const bool was=drawing_;drawing_=false;
 if(!was||draw_failed_||d.pc!=0x142704||d.widget!=live_.owner+2224||
    !fits(ram,d.stack,116)||u32(ram,d.stack+64)!=0x14278c||
    u32(ram,d.stack+96)!=0x2e62e4 ||
    u32(ram,d.stack+112)!=(live_.phase==3?0x2dbc14u:0x2dbc58u)||
    !state(ram,live_,s)||!matches(staged_,s)||!seen_[s.selected-s.scroll])return false;
 for(int i=0;i<s.visible;++i){
   const int x=int(s.layout[0]/16)-1728,y=int(s.layout[1]/16)-1824+24+54*i;
   if(x<0||y<0||x+271>640||y+44>448)return false;
   staged_.rows[i]={{x,y,x+271,y+44},s.scroll+i,s.records.id(s.scroll+i)};
 }
 out=staged_;return true;
}
Action Bridge::handle(Event e,const Snapshot &p,Binding live,Ram ram,Update c) {
    pending_row_=-1;
    auto refuse=[&] { cancel();return Action{}; };
    LiveList now{};
    if (!supported_ || live!=live_ || p.binding!=live || !live.active || c.pc!=(live.phase==3?0x2dc1f0u:0x2dcc9cu) ||
        c.owner!=live.owner || c.return_pc!=0x13cd18 || std::uint64_t(c.stack)+48!=live.stack || !viewport(p.viewport) || e.frame!=p.frame ||
        e.viewport_revision!=p.viewport.revision || !std::isfinite(e.x) || !std::isfinite(e.y) ||
        !state(ram,live,now) || !matches(p,now)) return refuse();
    if (e.kind==EventKind::cancel) return refuse();
    const auto point = ::at1::ui_coordinates::source::to_logical(p.viewport, {e.x,e.y});
    const auto x=point.x, y=point.y;
    int row=-1;
    for (int i=0;i<p.visible;++i) {
        const auto &r=p.rows[i];
        if (x>=r.rect.left && x<r.rect.right && y>=r.rect.top && y<r.rect.bottom) {
            if (row!=-1) return refuse();row=i;
        }
    }
    if (row<0) return refuse();
    const auto &r=p.rows[row];
    if (r.ordinal!=p.scroll+row || r.item_id!=now.records.id(r.ordinal) || !(now.records.flags[r.ordinal]&1)) return refuse();
    Action a{ActionKind::focus,r.ordinal,r.item_id,0x142f00,live.owner+2224};
    if (e.kind==EventKind::primary_up) {
        if (armed_row_!=row || !same_surface(armed_,p) || !(now.records.flags[r.ordinal]&2) ||
            !(p.selector_flags&0x200)) return refuse();
        cancel();pending_=p;pending_row_=row;a.kind=ActionKind::confirm;return a;
    }
    if (e.kind==EventKind::primary_down) {
        if (armed_row_!=-1) return refuse();armed_=p;armed_row_=row;
    } else if (e.kind!=EventKind::move) return refuse();
    return a;
}
Action Bridge::scroll(Event e,int direction,const Snapshot &p,Binding live,Ram ram,Update c,int from) {
    cancel();
    LiveList now{};
    if((direction!=-1 && direction!=1) || !supported_ || live!=live_ || p.binding!=live || !live.active ||
       c.pc!=(live.phase==3?0x2dc1f0u:0x2dcc9cu) ||
        c.owner!=live.owner || c.return_pc!=0x13cd18 || std::uint64_t(c.stack)+48!=live.stack ||
       !viewport(p.viewport) || !p.frame || e.frame!=p.frame || e.viewport_revision!=p.viewport.revision ||
       !state(ram,live,now) || !matches(p,now) || !at1_pointer::list_scroll_hit(p,e))return {};
    const int selected=from<0 ? now.selected : from;
    if(selected<0 || selected>=now.count)return {};
    const int ordinal=selected+direction;
    if(ordinal<0 || ordinal>=now.count || !(now.records.flags[ordinal]&1))return {};
    return {ActionKind::focus,ordinal,now.records.id(ordinal),0x142f00,live.owner+2224};
}
bool Bridge::cancel_input(Event e,const Snapshot&p,Binding live,Ram ram,Update c) {
 cancel();LiveList now{};
 if(!supported_||live!=live_||p.binding!=live||!live.active||!viewport(p.viewport)||
    e.frame!=p.frame||e.viewport_revision!=p.viewport.revision||
    c.pc!=(live.phase==3?0x2dc1f0u:0x2dcc9cu)||c.owner!=live.owner||
    c.return_pc!=0x13cd18||std::uint64_t(c.stack)+48!=live.stack||
    !state(ram,live,now)||!matches(p,now)||p.selected!=now.selected||!(now.selector_flags&0x400))return false;
 pending_=p;pending_row_=-2;return true;
}
std::uint32_t Bridge::pressed_read(Ram ram,Binding live,Read read,std::uint32_t original) {
 const int row=pending_row_;pending_row_=-1;
 if(row==-1 || original || live!=live_ || pending_.binding!=live || !live.active ||
    read.pc!=(row==-2?0x11e900u:0x11e870u) || read.selector!=live.owner+2282 || read.return_pc!=0x1422b0 ||
    !fits(ram,read.stack,80) || std::uint64_t(read.stack)+128!=live.stack ||
    u32(ram,read.stack+32)!=0x2e62c0 ||
    u32(ram,read.stack+48)!=(live.phase==3?0x2dc208u:0x2dccb4u) ||
    u32(ram,read.stack+72)!=0x13cd18)return original;
 LiveList now{};
 if(!state(ram,live,now)||!matches(pending_,now))return original;
 if(row==-2)return now.selected==pending_.selected?0x4000u:original;
 if(row<0||row>=pending_.visible)return original;
 const auto&r=pending_.rows[row];
 if(now.selected!=r.ordinal||
    !(now.records.flags[r.ordinal]&2)||!(now.selector_flags&0x200))return original;
 return 0x2000;
}
} // namespace ps2::at1_shop_pointer

namespace ps2::at1_shop_pointer {
namespace {
bool quantity_state(Ram r,Binding b,QuantitySnapshot &s) {
 if(!b.active||!b.generation||!b.scope||!b.stack||(b.stack&15)||!b.owner||(b.owner&15)||
    b.owner>0x2000000-73584||!fits(r,b.owner,73584)||(b.phase!=6&&b.phase!=13)||!fits(r,0x428490,480)||!fits(r,0x56e288,8)||!fits(r,0x412454,20)||!fits(r,0xa7a78c,4))return false;
 const auto o=b.owner,q=o+73360,n=q+48;
 if(u16(r,o)!=b.phase||u16(r,o+2)!=b.phase||(u32(r,o+4)&1)||u32(r,o+8)!=o||
    u16(r,o+1038)!=b.shop_id||u32(r,o+28)!=17||u32(r,o+24)!=0x2dbba8||
    u32(r,o+432+b.phase*4)!=(b.phase==6?0x2dc5e8u:0x2dcf9cu))return false;
 const int count=int(u32(r,n+4)),low=int(u32(r,n+8)),high=int(u32(r,n+12));
 if((u32(r,n)&5)!=5||!(u32(r,q+84)&0x10000)||!(u32(r,q+84)&0x20000)||
    low<1||high>99||low>count||count>high||u32(r,n+16)!=1||s16(r,q+80)!=count||
    r[q+40]!=128||s16(r,q+4)<0||s16(r,q+6)<0||s16(r,q+4)+286>640||s16(r,q+6)+55>448)return false;
 if((u32(r,0xa7a78c)&0x7fffffff)||u32(r,0x56e288)!=0x3f800000||u32(r,0x56e28c)!=0x3f800000||s16(r,0x412454+10)!=15||s16(r,0x412454+12)!=22||s16(r,0x412454+16)||s16(r,0x412454+18))return false;
 // Exact retail arrows and numeric highlight, not a fabricated full-screen hit area.
 for(unsigned i:{1u,4u,5u}) {
  const auto a=0x428490+i*48;
  if(s16(r,a+8)||s16(r,a+4)!=(i==1?6:i==4?13:87)||s16(r,a+6)!=(i==1?11:18)||
     u16(r,a+12)!=(i==1?11:i==4?0:3)||u32(r,a)!=(i==1?0x411570u:0x412454u))return false;
 }
 if(u32(r,0x4284c0+16)!=103||u32(r,0x4284c0+20)!=34||u32(r,0x428640))return false;
 s.binding=b;std::copy_n(r.begin()+q,88,s.widget.begin());
 s.item={u16(r,o+1044),u16(r,o+3312),u16(r,o+70750)};
 if(s.item[0]>=566||s.item[2]<1||s.item[2]>566||s.item[1]>=s.item[2]||u16(r,o+63376+s.item[1]*2)!=s.item[0])return false;
 const int x=s16(r,q+4),y=s16(r,q+6);
 s.panel={x+6,y+11,x+109,y+45};s.decrement={x+13,y+18,x+28,y+40};s.increment={x+87,y+18,x+102,y+40};
 return true;
}
bool quantity_identity(const QuantitySnapshot&a,const QuantitySnapshot&b){return a.binding==b.binding&&a.widget==b.widget&&a.item==b.item;}
}
bool quantity_matches(Ram r,const QuantitySnapshot&p){QuantitySnapshot s{};return quantity_state(r,p.binding,s)&&quantity_identity(p,s);}
bool same_quantity(const QuantitySnapshot&a,const QuantitySnapshot&b){return quantity_identity(a,b)&&same_view(a.viewport,b.viewport);}
void QuantityBridge::cancel(){drawing_=seen_=failed_=false;staged_={};}
bool QuantityBridge::begin(Ram r,Binding b,std::uint64_t f,Viewport v,unsigned object,unsigned caller){
 cancel();if(!supported_||!f||!viewport(v)||object!=b.owner+73360||caller!=0x2dbce0||!quantity_state(r,b,staged_))return false;
 staged_.frame=f;staged_.viewport=v;drawing_=true;return true;
}
bool QuantityBridge::row(Ram r,unsigned sp,unsigned descriptor){
 if(!drawing_||failed_)return false;
 auto fail=[&]{failed_=true;return false;};
 if(seen_||descriptor!=0x4284c0||!fits(r,sp,2320)||!quantity_matches(r,staged_)||
    u32(r,sp+2216)!=0x1163f4||u32(r,sp+2256)!=0x11907c||u32(r,sp+2272)!=0x309578||
    u32(r,sp+2232)!=staged_.binding.owner+73360||u32(r,sp+2312)!=0x2dbce0)return fail();
 const auto p=sp+272;const int x=staged_.panel.left,y=staged_.panel.top;
 if(u32(r,p)!=0x411570||u32(r,p+4)!=unsigned((x+1728)*16)||u32(r,p+8)!=unsigned((y+1824)*16)||
    u32(r,p+12)!=103*16||u32(r,p+16)!=34*16)return fail();
 seen_=true;return true;
}
bool QuantityBridge::finish(Ram r,unsigned sp,unsigned object,QuantitySnapshot&out){
 out={};const bool was=drawing_;drawing_=false;
 if(!was||failed_||!seen_||object!=staged_.binding.owner+73360||!fits(r,sp,32)||u32(r,sp+24)!=0x2dbce0||!quantity_matches(r,staged_))return false;
 out=staged_;return true;
}
unsigned QuantityBridge::direction(Ram r,const QuantitySnapshot&p,double x,double y,int action,std::uint64_t revision)const{
 if(!supported_||revision!=p.viewport.revision||!viewport(p.viewport)||!std::isfinite(x)||!std::isfinite(y)||!quantity_matches(r,p))return 0;
 const auto point=::at1::ui_coordinates::source::to_logical(p.viewport,{x,y});x=point.x;y=point.y;
 const auto hit=[&](Rect a){return x>=a.left&&x<a.right&&y>=a.top&&y<a.bottom;};
 if(action)return hit(p.panel)?(action>0?0x20:0x80):0;
 return hit(p.decrement)?0x80:hit(p.increment)?0x20:0;
}
}

namespace ps2::at1_shop_pointer {
namespace {
bool confirmation_state(Ram r,Binding b,ConfirmationSnapshot&s){
 if(!b.active||!b.generation||!b.scope||!b.stack||(b.stack&15)||!b.owner||(b.owner&15)||
    b.owner>0x2000000-73584||!fits(r,b.owner,73584)||(b.phase!=1&&b.phase!=7&&b.phase!=14)||!fits(r,0x417c30,240))return false;
 const auto o=b.owner,v=o+1048,sel=v+28;
 if(b.phase!=1&&(s16(r,o+73360+80)<1||s16(r,o+73360+80)>99))return false;
 if(u16(r,o)!=b.phase||u16(r,o+2)!=b.phase||(u32(r,o+4)&1)||u32(r,o+8)!=o||
    u16(r,o+1038)!=b.shop_id||u32(r,o+28)!=17||u32(r,o+24)!=0x2dbba8||
    u32(r,o+432+b.phase*4)!=(b.phase==1?0x2dbfd0u:b.phase==7?0x2dc770u:0x2dd124u))return false;
 const int selected=s16(r,sel+1030);
 if(selected<0||selected>1||s16(r,sel+1024)!=2||s16(r,sel+1026)!=1||s16(r,sel+1028)||!(u16(r,sel+1036)&0x100)||
    u32(r,v)!=0x417c30||u32(r,v+12)!=2||u32(r,v+16)!=1||u32(r,v+20)!=0||u32(r,v+24)!=o+2128||
    r[v+1070]!=128||u32(r,v+1076)!=0x3f800000||s16(r,o+2208)!=2)return false;
 constexpr unsigned a=0x417c90;
 if(u32(r,a)!=0x412220||s16(r,a+4)||s16(r,a+6)||s16(r,a+8)||u16(r,a+12)!=25||u32(r,a+16)!=190||u32(r,a+20)!=23)return false;
 s.binding=b;s.selected=selected;s.selector_flags=u16(r,sel+1036);s.selector_status=u16(r,sel+1038)&0xfff3;s.layout={u32(r,v+4),u32(r,v+8)};
 if(b.phase!=1){s.item={u16(r,o+1044),u16(r,o+3312),u16(r,o+70750)};
 if(s.item[0]>=566||s.item[2]<1||s.item[2]>566||s.item[1]>=s.item[2]||u16(r,o+63376+2*s.item[1])!=s.item[0])return false;}
 for(unsigned i=0;i<2;++i){s.enabled[i]=r[sel+i];s.results[i]=u16(r,o+2192+2*i);if((s.enabled[i]&~3)||s.results[i]>1)return false;}
 if(s.results[0]==s.results[1])return false;
 std::copy_n(r.begin()+o+2128,16,s.labels.begin());if(b.phase!=1)std::copy_n(r.begin()+o+73360,88,s.quantity.begin());
 return true;
}
bool confirmation_identity(const ConfirmationSnapshot&a,const ConfirmationSnapshot&b){
 return a.binding==b.binding&&a.selector_flags==b.selector_flags&&a.selector_status==b.selector_status&&a.enabled==b.enabled&&a.results==b.results&&a.quantity==b.quantity&&a.labels==b.labels&&a.item==b.item&&a.layout==b.layout;
}
}
bool confirmation_matches(Ram ram, const ConfirmationSnapshot &image, int selected) {
    ConfirmationSnapshot now{};
    return confirmation_state(ram, image.binding, now) && now.selected == selected && confirmation_identity(image, now);
}
bool confirmation_rows_match(Ram ram, const ConfirmationSnapshot &image) {
    ConfirmationSnapshot now{};
    return confirmation_state(ram, image.binding, now) && confirmation_identity(image, now);
}
bool same_confirmation(const ConfirmationSnapshot&a,const ConfirmationSnapshot&b){
 if(!confirmation_identity(a,b)||!same_view(a.viewport,b.viewport))return false;
 for(unsigned i=0;i<2;++i){auto&x=a.rows[i];auto&y=b.rows[i];if(x.left!=y.left||x.right!=y.right||x.top!=y.top||x.bottom!=y.bottom)return false;}return true;
}
void ConfirmationBridge::cancel(){drawing_=failed_=false;seen_.fill(false);staged_={};}
bool ConfirmationBridge::begin(Ram r,Binding b,std::uint64_t frame,Viewport view,unsigned object,unsigned caller){
 cancel();if(!supported_||!frame||!viewport(view)||object!=b.owner+1048||caller!=0x2dbd1c||!confirmation_state(r,b,staged_))return false;
 staged_.frame=frame;staged_.viewport=view;drawing_=true;return true;
}
bool ConfirmationBridge::row(Ram r,unsigned sp,unsigned descriptor){
 if(!drawing_||failed_)return false;auto fail=[&]{failed_=true;return false;};
 if(descriptor!=0x417c90||!fits(r,sp,2480)||!confirmation_matches(r,staged_,staged_.selected)||
    u32(r,sp+2216)!=0x1163f4||u32(r,sp+2256)!=0x11907c||u32(r,sp+2272)!=0x2bedf4||
    u32(r,sp+2376)!=0x2dbd1c||u32(r,sp+2224)!=staged_.binding.owner+1048)return fail();
 const unsigned i=u32(r,sp+2232);if(i>1||seen_[i])return fail();
 const auto p=sp+1696;
 if(u32(r,p+24)!=0x412220||u32(r,p+8)!=190*16||(u32(r,p+28)&7)!=5||s16(r,p+20))return fail();
 const int x=int(u32(r,p)),y=int(u32(r,p+4)),left=x/16-1728,top=y/16-1824;
 if((x&15)||(y&15)||left!=int(staged_.layout[0])||left<0||top<0||left+190>640||top+23>448)return fail();
 staged_.rows[i]={left,top,left+190,top+23};seen_[i]=true;return true;
}
bool ConfirmationBridge::finish(Ram r,unsigned sp,unsigned object,ConfirmationSnapshot&out){
 out={};const bool was=drawing_;drawing_=false;
 if(!was||failed_||!seen_[0]||!seen_[1]||object!=staged_.binding.owner+1048||!fits(r,sp,96)||u32(r,sp+88)!=0x2dbd1c||
    !confirmation_matches(r,staged_,staged_.selected)||staged_.rows[0].bottom>staged_.rows[1].top)return false;
 out=staged_;return true;
}
int ConfirmationBridge::hit(Ram r,const ConfirmationSnapshot&p,double x,double y,std::uint64_t revision)const{
 if(!supported_||revision!=p.viewport.revision||!viewport(p.viewport)||!std::isfinite(x)||!std::isfinite(y)||!confirmation_rows_match(r,p))return -1;
 const auto point=::at1::ui_coordinates::source::to_logical(p.viewport,{x,y});x=point.x;y=point.y;
 int hit=-1;for(int i=0;i<2;++i){auto a=p.rows[i];if(x>=a.left&&x<a.right&&y>=a.top&&y<a.bottom){if(hit>=0)return -1;hit=i;}}
 return hit>=0&&(p.enabled[hit]&1)?hit:-1;
}
}
