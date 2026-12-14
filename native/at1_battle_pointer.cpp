#include "at1_battle_pointer.hpp"
#include "at1_battle_targets.hpp"
#include "at1_battle_initiative.hpp"
#include <algorithm>
#include <bit>
#include <cmath>

namespace ps2::at1_battle_pointer {
namespace {
using Ram = Bridge::SourceRam;
bool list_equal(const SelectorState &a, const SelectorState &b) {
    return a.binding==b.binding && a.count==b.count &&
        a.turn_id==b.turn_id && a.ids==b.ids && a.sources==b.sources && a.flags==b.flags &&
        a.targets==b.targets && a.horizontal_ids==b.horizontal_ids && a.target_kind==b.target_kind;
}
bool state(Ram r, Binding b, SelectorState &s) {
    if (!b.active || !b.generation || (b.stage!=Stage::command && b.stage!=Stage::target) || !r.range(b.owner,0x1b2ba0) ||
        r.u32(0x863dd0)!=b.owner || !r.range(b.actor,35904) || b.actor<b.owner+0xdfee0 ||
        (b.actor-b.owner-0xdfee0)%35904 || (b.actor-b.owner-0xdfee0)/35904>=23 ||
        !r[b.actor+35817] || r.s32(b.actor+32)!=0 ||
        r.s32(b.actor+36)!=at1_battle_initiative::encounter.acting(b.owner)) return false;
    s.binding=b; s.turn_id=r.s32(b.actor+36);
    if (b.stage==Stage::target) {
        const auto *plan=at1_battle_targets::encounter.find(b.owner+target_offset);
        const auto params=b.owner+0x1a8000;
        if (!plan || plan->actor()!=s.turn_id || !plan->committed().empty()) return false;
        // The presented body binding covers normal single living enemies.
        if (r.s16(b.actor+598)!=0 || r.s16(b.actor+606)!=0 ||
            r.s16(params+6340)!=0 || r.s16(params+6342)!=0) return false;
        using at1_battle_targets::Order;
        const auto x=plan->ordered(Order::ascending_x), z=plan->ordered(Order::descending_z);
        const int n=int(x.size());
        if (n<1 || n>8 || z.size()!=x.size()) return false;
        s.count=n; s.selected=plan->ordinal(Order::ascending_x);
        s.horizontal_selected=plan->ordinal(Order::descending_z); s.target_kind=0;
        if (s.selected<0 || s.selected>=n || s.horizontal_selected<0 || s.horizontal_selected>=n) return false;
        // Observe each actor slot once, even when all eight targets are live.
        // Each order must name exactly the same distinct actors.
        unsigned matched=0;
        for (unsigned slot=0;slot<23;++slot) {
            const auto actor=b.owner+0xdfee0+35904*slot;
            if (!r[actor+35817]) continue;
            const auto id=r.s32(actor+36);
            const auto it=std::find(x.begin(),x.end(),id);
            if (it==x.end()) continue;
            const auto ordinal=it-x.begin();
            if (id<0 || (matched&(1u<<ordinal)) || r.s32(actor+32)!=1 || !r[actor+8] ||
                !r[actor+35792] || !r[actor+35793] || r[actor+35815]) return false;
            matched|=1u<<ordinal;
            s.targets[ordinal]={id,actor};
        }
        for (int i=0;i<n;++i) {
            const auto it=std::find(x.begin(),x.end(),z[i]);
            if (it==x.end()) return false;
            const unsigned bit=1u<<(it-x.begin());
            if (!(matched&bit)) return false;
            matched^=bit;
            s.horizontal_ids[i]=z[i];
        }
        return s.horizontal_ids[s.horizontal_selected]==s.targets[s.selected].id;
    }
    const auto w=b.owner+ring_offset;
    // 13ce60 consumes the original opening countdown (12 -> 0) and phase
    // (1 -> 0). Do not mistake the setup values for the settled input state.
    if (r.u16(w)!=0 || r.u16(w+2)!=0 || r.u16(w+8)!=100 ||
        r.u16(w+10)!=100 || r[w+12]!=128 || r[w+13]!=1 ||
        r.u16(w+1064)!=1 || r.u16(w+1070)!=0 ||
        (r.u16(w+1076)&0x300)!=0x300 || r.u32(w+1464)!=r.u32(w+1468) ||
        r.u32(w+1516)!=128) return false;
    const int n=r.s32(w+1440), selected=r.s16(w+1068);
    if (n<1 || n>10 || r.u16(w+1066)!=unsigned(n) || selected<0 || selected>=n) return false;
    s.count=n; s.selected=selected;
    s.origin_x=r.s32(w+1104); s.origin_y=r.s32(w+1108); s.phase=r.u32(w+1464);
    if (!std::isfinite(std::bit_cast<float>(s.phase))) return false;
    int present=0;
    for (int id=0;id<10;++id) present+=r[b.actor+588+id]!=0;
    if (present!=n) return false;
    int previous=-1;
    for (int i=0;i<n;++i) {
        const int id=r.s16(w+1444+2*i);
        if (id<=previous || id>9 || !r[b.actor+588+id]) return false;
        const auto source=r.u32(w+1136+32*i);
        const unsigned flags=r[w+40+i];
        const unsigned expected=r[b.actor+578+id] ? 3 : 1;
        if (source!=0x4a3468u+unsigned(id)*96 || r.u32(0x8909b0+4*id)!=source ||
            r.u32(0x88e590+4*id)!=unsigned(id) || flags!=expected || r[w+1144+32*i]!=flags) return false;
        s.ids[i]=id; s.sources[i]=source; s.flags[i]=static_cast<std::uint8_t>(flags);
        previous=id;
    }
    return true;
}
bool fresh(const SelectorState &s, Environment e) {
    const auto event=e.input_frame ? e.input_frame : s.frame;
    return e.focused && e.exclusive && e.viewport_revision==s.viewport.revision &&
        ::at1::ui_coordinates::source::valid(s.viewport) && s.frame && event>=s.frame && e.now>=event && e.now-event<=2;
}
bool triangle(Point p, Point a, Point b, Point c) {
    const auto cross=[](Point x,Point y,Point z){return (y.x-x.x)*(z.y-x.y)-(y.y-x.y)*(z.x-x.x);};
    const double area=cross(a,b,c);
    if (std::abs(area)<0.01) return false;
    const double x=cross(a,b,p),y=cross(b,c,p),z=cross(c,a,p);
    return area>0 ? x>=0 && y>=0 && z>=0 : x<=0 && y<=0 && z<=0;
}
bool quad_hit(const Quad &q,Point p,unsigned triangles=3) {
    const auto &v=q.strip;
    return q.valid && (((triangles&1) && triangle(p,v[0],v[1],v[2])) ||
                      ((triangles&2) && triangle(p,v[1],v[2],v[3])));
}
int target_hit(const Snapshot &s, Point p) {
    int ordinal=-1;
    for (int i=0;i<s.body_count;++i) {
        const auto &body=s.bodies[i];
        if (quad_hit(body.quad,p,body.triangles)) {
            if (ordinal>=0 && ordinal!=body.ordinal) return -1; // ambiguous overlap
            ordinal=body.ordinal;
        }
    }
    return ordinal;
}
Point local(const Snapshot &s, Event e) {
    const auto point=::at1::ui_coordinates::source::to_logical(s.viewport,{e.x,e.y});
    return {point.x,point.y};
}
int hit(const Snapshot &s, Event e) {
    if (!std::isfinite(e.x) || !std::isfinite(e.y)) return -1;
    const Point p=local(s,e);
    // The centered source chart occupies only the middle of the wide
    // fitted viewport. Clip in the displayed raster, then use source XY.
    const auto raster_width=s.viewport.width+2*s.viewport.left;
    if (e.x<0 || e.x>=raster_width || p.y<0 || p.y>=448) return -1;
    if (s.binding.stage==Stage::target) return target_hit(s,p);
    int ordinal=s.label_valid && p.x>=s.label.left && p.x<s.label.right &&
        p.y>=s.label.top && p.y<s.label.bottom ? s.selected : -1;
    for (int i=0;i<s.count;++i) if (quad_hit(s.icons[i],p)) {
        if (ordinal>=0 && ordinal!=i) return -1; // no guessed stacking priority
        ordinal=i;
    }
    return ordinal>=0 && s.flags[ordinal]==3 ? ordinal : -1;
}
Hooks hooks;
}
bool same_identity_surface(const SelectorState &a, const SelectorState &b) {
    return list_equal(a,b) && a.viewport == b.viewport;
}
Bridge::Bridge(std::string_view hash) : supported_(hash==retail_sha256) {}
void Bridge::cancel() { pending_valid_=false; update_stack_=0; }
void Bridge::reset() { cancel(); drawing_=false; icon_stack_=body_actor_=body_stack_=sprite_stack_=0; staged_={}; body_ordinal_=-1; }
bool Bridge::begin_draw(Ram r, Binding b, std::uint64_t frame, Viewport v) {
    drawing_=false; icon_stack_=body_actor_=body_stack_=sprite_stack_=0; staged_={}; body_ordinal_=-1;
    if (!supported_ || !frame || !::at1::ui_coordinates::source::valid(v) || !state(r,b,staged_)) return false;
    staged_.frame=frame; staged_.viewport=v; drawing_=true; return true;
}
bool Bridge::icon_enter(Ram r, IconCall d) {
    icon_stack_=0;
    const auto w=staged_.binding.owner+ring_offset, base=w+1120;
    if (!drawing_ || staged_.binding.stage!=Stage::command || d.pc!=0x2ba288 || d.ring!=w ||
        d.item<base || (d.item-base)%32 || (d.item-base)/32>=unsigned(staged_.count) ||
        (d.stack&15) || d.stack<640 || !r.range(d.stack-640,640)) return false;
    const int ordinal=(d.item-base)/32;
    if (d.return_pc!=(ordinal==staged_.selected ? 0x2ba88cu : 0x2ba814u) ||
        r.u32(d.item+16)!=staged_.sources[ordinal] || r[d.item+24]!=staged_.flags[ordinal]) return false;
    icon_ordinal_=ordinal; icon_stack_=d.stack-640; return true;
}
bool Bridge::matches_icon(Ram r, unsigned stack, unsigned primitive) const {
    return drawing_ && icon_stack_ && std::uint64_t(stack)+144==icon_stack_ &&
        primitive==icon_stack_ && r.range(stack,784) &&
        r.u32(stack+64)==0x12de68 && r.u32(stack+104)==0x12ddec && r.u32(stack+128)==0x2ba488;
}
bool Bridge::highlights(Ram r, unsigned stack, unsigned primitive, int command) const {
    return icon_stack_ && staged_.ids[icon_ordinal_]==command && staged_.flags[icon_ordinal_]==3 &&
        matches_icon(r,stack,primitive);
}
bool Bridge::primitive_draw(Ram r, const PrimitiveDraw &d) {
    if (!matches_icon(r,d.stack,d.primitive)) return false;
    Quad q{};
    for (int i=0;i<4;++i) {
        q.strip[i]={double(d.vertices[i][0])/16.0-1728,
                    double(d.vertices[i][1])/16.0-1824};
        if (d.vertices[i][0]>65535 || d.vertices[i][1]>65535) return false;
    }
    if (!triangle(q.strip[0],q.strip[0],q.strip[1],q.strip[2]) ||
        !triangle(q.strip[3],q.strip[1],q.strip[2],q.strip[3])) return false;
    q.valid=true; staged_.icons[icon_ordinal_]=q; icon_stack_=0; return true;
}
bool Bridge::label_draw(Ram r, LabelDraw d) {
    const auto w=staged_.binding.owner+ring_offset;
    if (!drawing_ || staged_.binding.stage!=Stage::command || d.pc!=0x2ba510 || d.ring!=w ||
        d.return_pc!=0x2ba510 || d.list!=0x4a3978 || !r.range(d.stack,32) ||
        r.u32(d.stack+24)!=0x1cf1d0 || r.u16(0x4a39b0)!=unsigned(staged_.ids[staged_.selected]) ||
        r.u32(0x56e288)!=0x3f800000 || r.u32(0x56e28c)!=0x3f800000) return false;
    // Authenticate the whole frame/label list, its three slices and all ten
    // caption descriptors. Only the source-written selector row is mutable.
    const auto fingerprint=[&](unsigned addr,unsigned n,unsigned skip) {
        std::uint64_t h=14695981039346656037ull;
        const auto bytes=r.read(addr,n);
        if (bytes.size()!=n) return std::uint64_t{};
        for (unsigned i=0;i<n;++i) if (i!=skip && i!=skip+1) h=(h^bytes[i])*1099511628211ull;
        return h;
    };
    if (fingerprint(0x4a3978,100,56)!=0x9bf0c89bbdd57408ull ||
        fingerprint(0x49df10,60,60)!=0x08f44d41bd50ea60ull ||
        fingerprint(0x49de30,200,200)!=0xd4af7c5986db2105ull) return false;
    // Completed native 119060 call, type25 frame: x=W.origin-196,y=origin-26.
    // Width135 and height29 are native frame extents, NOT measured screenshot text.
    const auto x=std::int64_t(r.s32(w+1104))-196,y=std::int64_t(r.s32(w+1108))-26;
    if (x<0 || y<0 || x>640-135 || y>448-29) return false;
    staged_.label={int(x),int(y),int(x+135),int(y+29)}; staged_.label_valid=true; return true;
}
bool Bridge::body_enter(Ram r, BodyEnter d) {
    if (d.pc==0x1d573c) {
        body_actor_=body_stack_=sprite_stack_=0;
        body_ordinal_=-1;
        if (!drawing_ || staged_.binding.stage!=Stage::target || d.stack<496) return false;
        for (int i=0;i<staged_.count;++i) if (staged_.targets[i].actor==d.actor) {
            body_actor_=d.actor;
            body_stack_=d.stack-96;
            body_ordinal_=i;
            return true;
        }
    } else if (d.pc==0x1db800) {
        sprite_stack_=0;
        if (body_actor_ && d.actor==body_actor_+28064 && d.stack==body_stack_ &&
            r.range(d.stack,96) && r[body_actor_+8] && r[body_actor_+35817]) {
            sprite_stack_=d.stack-400;
            return true;
        }
    }
    return false;
}
bool Bridge::body_draw(Ram r, BodyDraw draw) {
    if (!drawing_ || body_ordinal_<0 || draw.stack!=sprite_stack_ || draw.sprite!=body_actor_+28080 ||
        !r.range(draw.stack,496) || !r.range(draw.sprite,160) || !r.range(draw.part,28) ||
        r.u32(draw.stack+296)!=0x127ab0 || r.u32(draw.stack+352)!=0x1db93c ||
        r.u32(draw.stack+384)!=0x1d582c ||
        (draw.vertices!=2 && draw.vertices!=4) || draw.triangles==0 || draw.triangles>3 ||
        (draw.vertices==2 && draw.triangles!=3)) return false;
    if (!draw.alpha) return false;

    Quad quad{};
    for (unsigned i=0;i<draw.vertices;++i) {
        const auto [x,y]=draw.points[i];
        quad.strip[i]={double(x)/16.0-1728,double(y)/16.0-1824};
    }
    if (draw.vertices==2) {
        const auto a=quad.strip[0],b=quad.strip[1];
        if (a.x>=b.x || a.y>=b.y) return false;
        quad.strip={a,Point{b.x,a.y},Point{a.x,b.y},b};
    }
    const auto &v=quad.strip;
    if (!triangle(v[0],v[0],v[1],v[2])) draw.triangles&=~1u;
    if (!triangle(v[3],v[1],v[2],v[3])) draw.triangles&=~2u;
    if (!draw.triangles) return false;
    if (staged_.body_count==int(staged_.bodies.size())) { drawing_=false; return false; }
    quad.valid=true;
    staged_.bodies[staged_.body_count++]={body_ordinal_,quad,draw.triangles};
    return true;
}
bool Bridge::finish_draw(Ram r, Binding b, Snapshot &out) {
    SelectorState current{};
    const bool ok=drawing_ && state(r,b,current) && list_equal(staged_,current) &&
        staged_.selected==current.selected && staged_.phase==current.phase &&
        (b.stage==Stage::target ? staged_.body_count>0 : (staged_.label_valid ||
            std::any_of(staged_.icons.begin(),staged_.icons.end(),[](const Quad &q){return q.valid;})));
    drawing_=false; icon_stack_=0;
    if (ok) {
        // 2ba528 recomputes the projected origin after entry. Keep the
        // completed origin for legacy ring-wheel settling, not for LMB hits.
        staged_.origin_x=current.origin_x; staged_.origin_y=current.origin_y;
        out=staged_;
    } else {
        out={};
    }
    return ok;
}
Action Bridge::activate(Event e, const Snapshot &s, Binding live, Ram r, Update u, Environment env) {
    cancel();
    SelectorState current{};
    if ((e.kind!=EventKind::primary_down && e.kind!=EventKind::move) || !supported_ || pad_activity(r.u32(0xadea30),r.u32(0xadea28)) ||
        !fresh(s,env) || e.frame!=s.frame || e.viewport_revision!=s.viewport.revision ||
        !state(r,live,current) || !list_equal(s,current) || !r.range(u.stack,48)) return {};
    const int ordinal=hit(s,e);
    if (ordinal<0) return {};
    const bool target=live.stage==Stage::target;
    if (target ? (u.pc!=0x1e2704 || u.ring!=live.owner+target_offset || r.u32(u.stack+40)!=0x1cf874) :
                 (u.pc!=0x2b9df4 || u.ring!=live.owner+ring_offset || r.u32(u.stack+16)!=0x1d0704)) return {};
    const int command_id=target ? 0 : s.ids[ordinal];
    const bool confirm = e.kind == EventKind::primary_down;
    if (!confirm && target && current.selected==ordinal) return {};
    if (confirm) {
        pending_=s; pending_valid_=true; update_stack_=u.stack; pending_target_=ordinal;
    }
    return {confirm ? ActionKind::confirm : ActionKind::focus,ordinal,command_id,target ? 0x1e268cu : 0x2baa74u,u.ring,
            target ? s.targets[ordinal].id : -1};
}
bool Bridge::cancel_input(const SelectorState &s, Binding live, Ram r, Update u, Environment env) {
    cancel(); SelectorState current{};
    if(!supported_ || live.stage!=Stage::target || pad_activity(r.u32(0xadea30),r.u32(0xadea28)) ||
       !fresh(s,env) || !state(r,live,current) || !list_equal(s,current) ||
       s.selected!=current.selected || s.horizontal_selected!=current.horizontal_selected ||
       s.phase!=current.phase || u.pc!=0x1e2704 || u.ring!=live.owner+target_offset ||
       (u.stack&15) || !r.range(u.stack,96) || r.u32(u.stack+40)!=0x1cf874 ||
       r.u32(u.stack+88)!=0x1d12d8) return false;
    pending_=s; pending_valid_=true; pending_target_=-2; update_stack_=u.stack; return true;
}
bool Bridge::wheel_input(const SelectorState&s,Binding live,Ram r,Update u,Environment env,int direction){
    if(!cancel_input(s,live,r,u,env))return false;
    if((direction!=-1&&direction!=1)||s.count<2){cancel();return false;}
    pending_target_=direction<0?-3:-4;return true;
}
namespace {
bool ring_navigation_state(Ram r,const SelectorState&s,const SelectorState&current) {
    const auto w=s.binding.owner+ring_offset;
    // Original ring constructor uses horizontal edge and held-repeat modes. Refuse alternate
    // selector modes and an in-progress repeat counter rather than guessing.
    return s.binding.stage==Stage::command && s.count>=2 && list_equal(s,current) &&
        s.selected==current.selected && s.phase==current.phase &&
        s.origin_x==current.origin_x && s.origin_y==current.origin_y &&
        r[w+1076]==0 && (r.u16(w+1076)&0x6000)==0x6000 &&
        (r.u16(w+1078)&0x30)==0 &&
        r.u32(w+1480)==0x3dfa35d9u && r.u32(0xa79390)==0x3dfa35d9u;
}
}
bool Bridge::ring_wheel_input(Event e,const Snapshot&s,Binding live,Ram r,Update u,Environment env,int direction) {
    cancel();SelectorState current{};
    if((direction!=-1&&direction!=1)||!supported_||!fresh(s,env)||
       e.frame!=s.frame||e.viewport_revision!=s.viewport.revision||hit(s,e)<0||
       !state(r,live,current)||!ring_navigation_state(r,s,current)||
       u.pc!=0x2b9da8 || u.ring!=live.owner+ring_offset || (u.stack&15)||
       !r.range(u.stack,32)||r.u32(u.stack+16)!=0x1d0704 ||
       pad_activity(r.u32(0xadea30),r.u32(0xadea28)))return false;
    pending_=s;pending_valid_=true;pending_target_=direction<0?-3:-4;update_stack_=u.stack;return true;
}
std::uint32_t Bridge::ring_navigation_read(Ram r,Binding live,Read d,Environment env,std::uint32_t original) {
    if(!pending_valid_||!wheel_pending()||pending_.binding.stage!=Stage::command)return original;
    const bool held=d.pc==0x2b9dc0||d.pc==0x2b9ddc;
    if ((held ? pad_activity(0,original) : original != 0) ||
        pad_activity(r.u32(0xadea30),r.u32(0xadea28))) { cancel(); return original; }
    SelectorState current{};const auto stack=update_stack_,w=live.owner+ring_offset;
    const bool selector=d.pc==0x11edf4||d.pc==0x11ee34;
    if(!supported_||!fresh(pending_,env)||!state(r,live,current)||
       !ring_navigation_state(r,pending_,current)||!r.range(stack,32)||
       r.u32(stack+16)!=0x1d0704||
       (held ? (d.selector!=w||d.stack!=stack||d.return_pc!=0x1d0704) :
          (!selector||d.selector!=w+40||std::uint64_t(d.stack)+16!=stack||d.return_pc!=0x2b9dfc))) {
        cancel();return original;
    }
    const bool left=pending_target_==-3;
    if(d.pc!=(held?(left?0x2b9dc0u:0x2b9ddcu):(left?0x11ee34u:0x11edf4u)))return original;
    if(selector)cancel();
    return original | (left?0x80u:0x20u);
}
std::uint32_t Bridge::pressed_read(Ram r, Binding live, Read d, Environment env, std::uint32_t original) {
    if (!pending_valid_) return original;
    // Native input wins even when its confirm read would return before cancel.
    if(original || pad_activity(r.u32(0xadea30),r.u32(0xadea28))){cancel();return original;}
    const bool cancelling=pending_target_==-2,navigation=wheel_pending();
    const std::uint32_t navigation_pc=pending_target_==-3?0x1e2754u:0x1e27d4u;
    if((cancelling && d.pc!=0x1e2730)||(navigation&&d.pc!=navigation_pc))return original;
    const auto &s=pending_; const auto stack=update_stack_; const int ordinal=pending_target_;
    SelectorState current{};
    const bool rejected=!supported_ || !fresh(s,env) || !state(r,live,current) || !list_equal(s,current) ||
        (live.stage==Stage::target ?
            (d.pc!=(navigation?navigation_pc:(cancelling?0x1e2730u:0x1e2710u)) || d.selector!=live.owner+target_offset ||
             std::uint64_t(d.stack)+16!=stack || d.return_pc!=0x1d14f8 ||
             r.u32(stack+40)!=0x1cf874 || ((cancelling||navigation) ?
                (r.u32(stack+88)!=0x1d12d8 || current.selected!=s.selected ||
                 current.horizontal_selected!=s.horizontal_selected || current.phase!=s.phase) :
                (ordinal<0 || ordinal>=s.count || current.selected!=ordinal))) :
            (d.pc!=0x11e870 || d.selector!=live.owner+ring_offset+40 ||
        std::uint64_t(d.stack)+16!=stack || d.return_pc!=0x2b9dfc ||
        ordinal<0 || ordinal>=s.count || current.selected!=ordinal || current.flags[ordinal]!=3 ||
        r.u32(stack+16)!=0x1d0704));
    cancel();
    if (rejected) return original;
    return navigation?(ordinal==-3?0x10u:0x40u):(cancelling?0x4000u:0x2000u);
}
std::uint32_t scoped_ring_read(Cpu&c,std::uint32_t original,std::uint32_t pc){return hooks.ring_navigation?hooks.ring_navigation(c,original,pc):original;}
void set_hooks(Hooks h) {
    hooks=h;
    body_draw_observer=h.body_drawn;
    primitive_draw_observer=h.primitive_drawn;
    highlight_icon=h.highlight_icon;
}
bool focus_target(Cpu &c, std::uint32_t continuation, std::uint32_t target, int id) {
    return hooks.target_focus && hooks.target_focus(c,continuation,target,id);
}
void notify(Cpu &c, Seam seam) { if (hooks.observe) hooks.observe(c,seam); }
std::uint32_t scoped_read(Cpu &c, std::uint32_t original) { return hooks.pressed ? hooks.pressed(c,original) : original; }
std::uint32_t scoped_cancel_read(Cpu &c, std::uint32_t original) { return hooks.cancelled ? hooks.cancelled(c,original) : original; }
std::uint32_t scoped_navigation_read(Cpu &c,std::uint32_t original,bool down){return hooks.navigation?hooks.navigation(c,original,down):original;}
} // namespace ps2::at1_battle_pointer

