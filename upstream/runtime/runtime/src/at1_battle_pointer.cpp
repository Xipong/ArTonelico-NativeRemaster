#include "at1_battle_pointer.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace ps2::at1_battle_pointer {
std::span<const std::uint8_t> sprite_packet_memory(std::span<const std::uint8_t> ram,
        std::span<const std::uint8_t> scratch, std::uint32_t p, unsigned n) {
    if(n!=112 && n!=176)return {};
    const auto end=std::uint64_t(p)+n;
    if(p && end<=kRamSize && end<=ram.size())return ram.subspan(p,n);
    if(p>=kScratchpadBase){const auto off=std::uint64_t(p)-kScratchpadBase;
        if(off<=kScratchpadSize && n<=kScratchpadSize-off && off+n<=scratch.size())
            return scratch.subspan(static_cast<std::size_t>(off),n);}
    return {};
}
namespace {
using Ram = std::span<const std::uint8_t>;
bool range(Ram r, std::uint64_t a, unsigned n) { return a && a+n<=r.size() && a+n<=32u*1024u*1024u; }
std::uint32_t u32(Ram r, std::uint32_t a) {
    if (!range(r,a,4)) return 0xffffffffu;
    return r[a] | (std::uint32_t(r[a+1])<<8) | (std::uint32_t(r[a+2])<<16) | (std::uint32_t(r[a+3])<<24);
}
unsigned u16(Ram r, std::uint32_t a) { return range(r,a,2) ? r[a] | (unsigned(r[a+1])<<8) : 65535; }
int s16(Ram r, std::uint32_t a) { return static_cast<std::int16_t>(u16(r,a)); }
int s32(Ram r, std::uint32_t a) { return static_cast<std::int32_t>(u32(r,a)); }
bool viewport(Viewport v) { return ::at1::ui_coordinates::source::valid(v); }
bool same_view(Viewport a, Viewport b) {
    return a.left==b.left && a.top==b.top && a.width==b.width && a.height==b.height && a.revision==b.revision;
}
bool list_equal(const Snapshot &a, const Snapshot &b) {
    return a.binding==b.binding && a.count==b.count && a.attack_ordinal==b.attack_ordinal &&
        a.turn_id==b.turn_id && a.ids==b.ids && a.sources==b.sources && a.flags==b.flags &&
        a.targets==b.targets && a.horizontal_ids==b.horizontal_ids && a.target_kind==b.target_kind;
}
bool state(Ram r, Binding b, Snapshot &s) {
    s={};
    if (!b.active || !b.generation || (b.stage!=Stage::command && b.stage!=Stage::target) || !range(r,b.owner,0x1b2ba0) ||
        u32(r,0x863dd0)!=b.owner || !range(r,b.actor,35904) || b.actor<b.owner+0xdfee0 ||
        (b.actor-b.owner-0xdfee0)%35904 || (b.actor-b.owner-0xdfee0)/35904>=23 ||
        !r[b.actor+35817] || s32(r,b.actor+32)!=0 ||
        u32(r,b.actor+36)!=u32(r,b.owner+0xcd224)) return false;
    s.binding=b; s.turn_id=s32(r,b.actor+36);
    if (b.stage==Stage::target) {
        const auto t=b.owner+target_offset, params=b.owner+0x1a8000;
        // Kind0: native normal single living enemy. Group/self/dead/special
        // selection remains entirely native, never coerced into this contract.
        if (s16(r,b.actor+598)!=0 || s16(r,b.actor+606)!=0 ||
            s16(r,params+6340)!=0 || s16(r,params+6342)!=0 || s16(r,t+104)!=0) return false;
        const int n=s16(r,t+84);
        if (n<1 || n>8 || s16(r,t+86)!=n) return false;
        s.count=n; s.selected=s16(r,t); s.horizontal_selected=s16(r,t+2); s.target_kind=0;
        if (s.selected<0 || s.selected>=n || s.horizontal_selected<0 || s.horizontal_selected>=n) return false;
        for (int i=0;i<n;++i) {
            const int id=s16(r,t+4+2*i);
            if (id<0) return false;
            unsigned actor=0;
            for (unsigned slot=0;slot<23;++slot) {
                const auto a=b.owner+0xdfee0+35904*slot;
                if (r[a+35817] && s32(r,a+36)==id) { if (actor) return false; actor=a; }
            }
            if (!actor || s32(r,actor+32)!=1 || !r[actor+8] ||
                !r[actor+35792] || !r[actor+35793] || r[actor+35815]) return false;
            s.targets[i]={id,actor}; s.horizontal_ids[i]=s16(r,t+44+2*i);
            for (int j=0;j<i;++j) if (s.targets[j].id==id || s.horizontal_ids[j]==s.horizontal_ids[i]) return false;
        }
        for (int i=0;i<n;++i) {
            bool found=false;
            for (int j=0;j<n;++j) found|=s.horizontal_ids[i]==s.targets[j].id;
            if (!found) return false;
        }
        return s.horizontal_ids[s.horizontal_selected]==s.targets[s.selected].id;
    }
    const auto w=b.owner+ring_offset;
    // 13ce60 consumes the original opening countdown (12 -> 0) and phase
    // (1 -> 0). Do not mistake the setup values for the settled input state.
    if (u16(r,w)!=0 || u16(r,w+2)!=0 || u16(r,w+8)!=100 ||
        u16(r,w+10)!=100 || r[w+12]!=128 || r[w+13]!=1 ||
        u16(r,w+1064)!=1 || u16(r,w+1070)!=0 ||
        (u16(r,w+1076)&0x300)!=0x300 || u32(r,w+1464)!=u32(r,w+1468) ||
        u32(r,w+1516)!=128) return false;
    const int n=s32(r,w+1440), selected=s16(r,w+1068);
    if (n<1 || n>10 || u16(r,w+1066)!=unsigned(n) || selected<0 || selected>=n) return false;
    s.binding=b; s.count=n; s.selected=selected; s.turn_id=s32(r,b.actor+36);
    s.origin_x=s32(r,w+1104); s.origin_y=s32(r,w+1108); s.phase=u32(r,w+1464);
    if (s.origin_x<0 || s.origin_x>640 || s.origin_y<0 || s.origin_y>448 ||
        !std::isfinite(std::bit_cast<float>(s.phase))) return false;
    int previous=-1;
    for (int i=0;i<n;++i) {
        const int id=s16(r,w+1444+2*i);
        if (id<=previous || id>9 || !r[b.actor+588+id]) return false;
        const auto source=u32(r,w+1136+32*i);
        const unsigned flags=r[w+40+i];
        const unsigned expected=r[b.actor+578+id] ? 3 : 1;
        if (source!=0x4a3468u+unsigned(id)*96 || u32(r,0x8909b0+4*id)!=source ||
            u32(r,0x88e590+4*id)!=unsigned(id) || flags!=expected || r[w+1144+32*i]!=flags) return false;
        s.ids[i]=id; s.sources[i]=source; s.flags[i]=static_cast<std::uint8_t>(flags);
        if (id==0) s.attack_ordinal=i;
        previous=id;
    }
    return s.attack_ordinal>=0 && s.flags[s.attack_ordinal]==3;
}
bool fresh(const Snapshot &s, Environment e) {
    return e.focused && e.exclusive && e.viewport_revision==s.viewport.revision &&
        viewport(s.viewport) && s.frame && e.now>=s.frame && e.now-s.frame<=2;
}
bool triangle(Point p, Point a, Point b, Point c) {
    const auto cross=[](Point x,Point y,Point z){return (y.x-x.x)*(z.y-x.y)-(y.y-x.y)*(z.x-x.x);};
    const double area=cross(a,b,c);
    if (std::abs(area)<0.01) return false;
    const double x=cross(a,b,p),y=cross(b,c,p),z=cross(c,a,p);
    return area>0 ? x>=0 && y>=0 && z>=0 : x<=0 && y<=0 && z<=0;
}
int target_hit(const Snapshot &s, Point p) {
    int ordinal=-1;
    for (int i=0;i<s.body_count;++i) {
        const auto &body=s.bodies[i]; const auto &q=body.quad.strip;
        if (body.quad.valid && (triangle(p,q[0],q[1],q[2]) || triangle(p,q[1],q[2],q[3]))) {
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
bool hit(const Snapshot &s, Event e) {
    if (!std::isfinite(e.x) || !std::isfinite(e.y)) return false;
    const Point p=local(s,e);
    if (p.x<0 || p.x>=640 || p.y<0 || p.y>=448) return false;
    if (s.binding.stage==Stage::target) return target_hit(s,p)>=0;
    const auto &q=s.sword.strip;
    return (s.sword.valid && (triangle(p,q[0],q[1],q[2]) || triangle(p,q[1],q[2],q[3]))) ||
        (s.label_valid && p.x>=s.label.left && p.x<s.label.right && p.y>=s.label.top && p.y<s.label.bottom);
}
Hooks hooks;
}
bool same_identity_surface(const Snapshot &a, const Snapshot &b) {
    return list_equal(a,b) && same_view(a.viewport,b.viewport);
}
bool same_surface(const Snapshot &a, const Snapshot &b) {
    return same_identity_surface(a,b) && a.origin_x==b.origin_x &&
        a.origin_y==b.origin_y && a.phase==b.phase && a.sword.valid==b.sword.valid &&
        a.sword.strip==b.sword.strip && a.label_valid==b.label_valid &&
        a.label.left==b.label.left && a.label.top==b.label.top &&
        a.label.right==b.label.right && a.label.bottom==b.label.bottom &&
        a.body_count==b.body_count && a.bodies==b.bodies;
}
Bridge::Bridge(std::string_view hash) : supported_(hash==retail_sha256) {}
void Bridge::cancel() { armed_valid_=pending_valid_=false; update_stack_=0; }
void Bridge::reset() { cancel(); drawing_=false; icon_stack_=body_actor_=body_stack_=sprite_stack_=0; staged_={}; }
bool Bridge::begin_draw(Ram r, Binding b, std::uint64_t frame, Viewport v) {
    drawing_=false; icon_stack_=body_actor_=body_stack_=sprite_stack_=0; staged_={};
    if (!supported_ || !frame || !viewport(v) || !state(r,b,staged_)) return false;
    staged_.frame=frame; staged_.viewport=v; drawing_=true; return true;
}
bool Bridge::icon_enter(Ram r, IconCall d) {
    icon_stack_=0;
    const auto w=staged_.binding.owner+ring_offset;
    if (!drawing_ || d.pc!=0x2ba288 || d.ring!=w || d.stack<640 ||
        d.item!=w+1120+32*unsigned(staged_.attack_ordinal) || !range(r,d.stack-640,640)) return false;
    icon_stack_=d.stack-640; return true;
}
bool Bridge::primitive_draw(Ram r, PrimitiveDraw d) {
    if (!drawing_ || !icon_stack_ || d.pc!=0x12d134 || d.stack+144!=icon_stack_ ||
        d.primitive!=icon_stack_ || !range(r,d.stack,784) ||
        u32(r,d.stack+64)!=0x12de68 || u32(r,d.stack+104)!=0x12ddec ||
        u32(r,d.stack+128)!=0x2ba488) return false;
    const bool colored=u32(r,0xc26aa0)!=0 || u32(r,d.primitive+224)!=0;
    // The original uncolored packet writer clobbers r13. Its authenticated
    // completed strip is stronger than the legacy projection counter.
    if (d.completed_uncolored_strip ? colored : (colored ? d.counter10 : d.counter13)!=4) return false;
    Quad q{};
    for (int i=0;i<4;++i) {
        q.strip[i]={s32(r,d.primitive+144+16*i)/16.0-1728,
                    s32(r,d.primitive+148+16*i)/16.0-1824};
        if (q.strip[i].x<0 || q.strip[i].x>640 || q.strip[i].y<0 || q.strip[i].y>448) return false;
    }
    if (!triangle(q.strip[0],q.strip[0],q.strip[1],q.strip[2]) ||
        !triangle(q.strip[3],q.strip[1],q.strip[2],q.strip[3])) return false;
    q.valid=true; staged_.sword=q; icon_stack_=0; return true;
}
bool Bridge::label_draw(Ram r, LabelDraw d) {
    const auto w=staged_.binding.owner+ring_offset;
    if (!drawing_ || d.pc!=0x2ba510 || d.ring!=w || !range(r,d.stack,32) ||
        u32(r,d.stack+24)!=0x1cf1d0 ||
        staged_.ids[staged_.selected]!=0 || u16(r,0x4a39b0)!=0 ||
        u32(r,0x4a3978)!=0x49df10 || u32(r,0x4a3984)!=25 ||
        u32(r,0x4a3988)!=135 || u32(r,0x4a398c)!=29 ||
        u32(r,0x4a39a8)!=0x49de30 || u32(r,0x4a39d8)!=0 ||
        s16(r,0x49df20)!=0 || s16(r,0x49df22)!=0) return false;
    // Completed native 119060 call, type25 frame: x=W.origin-196,y=origin-26.
    // Width135 and height29 are native frame extents, NOT measured screenshot text.
    const int x=staged_.origin_x-196,y=staged_.origin_y-26;
    if (x<0 || y<0 || x>640-135 || y>448-29) return false;
    staged_.label={x,y,x+135,y+29}; staged_.label_valid=true; return true;
}
bool Bridge::body_enter(Ram r, BodyEnter d) {
    if (d.pc==0x1d573c) {
        body_actor_=body_stack_=sprite_stack_=0;
        if (!drawing_ || staged_.binding.stage!=Stage::target || d.stack<496) return false;
        for (int i=0;i<staged_.count;++i) if (staged_.targets[i].actor==d.actor) {
            body_actor_=d.actor; body_stack_=d.stack-96; return true;
        }
    } else if (d.pc==0x1db800) {
        sprite_stack_=0;
        if (body_actor_ && d.actor==body_actor_+28064 && d.stack==body_stack_ &&
            range(r,d.stack,96) && r[body_actor_+8] && r[body_actor_+35817]) {
            sprite_stack_=d.stack-400; return true;
        }
    }
    return false;
}
bool Bridge::body_draw(Ram r, BodyDraw d, Ram scratch) {
    if (!drawing_ || !sprite_stack_ || d.pc!=0x128728 || d.stack!=sprite_stack_ ||
        d.sprite!=body_actor_+28080 || !range(r,d.stack,496) || !range(r,d.writer,4) ||
        u32(r,d.stack+296)!=0x127ab0 || u32(r,d.stack+352)!=0x1db93c ||
        u32(r,d.stack+384)!=0x1d582c) return false;
    // Cull paths reach the same loop tail WITHOUT emitting: require the actual
    // advanced packet writer, nonzero emitted alpha, and copied projected XYZ.
    const auto end=u32(r,d.writer);
    const bool four=std::uint64_t(end)==std::uint64_t(d.packet)+176;
    const bool two=std::uint64_t(end)==std::uint64_t(d.packet)+112;
    if(!four && !two)return false;
    const auto packet=sprite_packet_memory(r,scratch,d.packet,four?176:112);
    if(packet.empty())return false;
    const auto word=[&](unsigned p){return std::uint32_t(packet[p])|
        (std::uint32_t(packet[p+1])<<8)|(std::uint32_t(packet[p+2])<<16)|
        (std::uint32_t(packet[p+3])<<24);};
    if(!word(44))return false;
    const unsigned vertices=four ? 4 : 2;
    Quad q{};
    for (unsigned i=0;i<vertices;++i) {
        const auto xyz=64+32*i, projected=d.stack+128+16*i;
        if (word(xyz)!=u32(r,projected) || word(xyz+4)!=u32(r,projected+4)) return false;
        q.strip[i]={std::bit_cast<std::int32_t>(word(xyz))/16.0-1728,
                    std::bit_cast<std::int32_t>(word(xyz+4))/16.0-1824};
        if (q.strip[i].x<0 || q.strip[i].x>640 || q.strip[i].y<0 || q.strip[i].y>448) return false;
    }
    if (two) {
        const auto a=q.strip[0], b=q.strip[1];
        if (a.x>=b.x || a.y>=b.y) return false;
        q.strip={a,Point{b.x,a.y},Point{a.x,b.y},b};
    }
    if (!triangle(q.strip[0],q.strip[0],q.strip[1],q.strip[2]) ||
        !triangle(q.strip[3],q.strip[1],q.strip[2],q.strip[3])) return false;
    int ordinal=-1;
    for (int i=0;i<staged_.count;++i) if (staged_.targets[i].actor==body_actor_) ordinal=i;
    if (ordinal<0) return false;
    if (staged_.body_count==int(staged_.bodies.size())) { drawing_=false; return false; }
    q.valid=true; staged_.bodies[staged_.body_count++]={ordinal,q}; return true;
}
bool Bridge::finish_draw(Ram r, Binding b, Snapshot &out) {
    out={}; Snapshot current{};
    const bool ok=drawing_ && state(r,b,current) && list_equal(staged_,current) &&
        staged_.selected==current.selected && staged_.origin_x==current.origin_x &&
        staged_.origin_y==current.origin_y && staged_.phase==current.phase &&
        (b.stage==Stage::target ? staged_.body_count>0 : (staged_.sword.valid || staged_.label_valid));
    drawing_=false; icon_stack_=0;
    if (ok) out=staged_;
    return ok;
}
Action Bridge::handle(Event e, const Snapshot &s, Binding live, Ram r, Update u, Environment env) {
    if (e.kind==EventKind::cancel) { cancel(); return {}; }
    Snapshot current{};
    if (!supported_ || u32(r,0xadea30) || u32(r,0xadea28) ||
        !fresh(s,env) || e.frame!=s.frame || e.viewport_revision!=s.viewport.revision ||
        !state(r,live,current) || !list_equal(s,current) || s.origin_x!=current.origin_x ||
        s.origin_y!=current.origin_y || s.phase!=current.phase ||
        !range(r,u.stack,48) || !hit(s,e)) { cancel(); return {}; }
    const bool target=live.stage==Stage::target;
    if (target ? (u.pc!=0x1e2704 || u.ring!=live.owner+target_offset || u32(r,u.stack+40)!=0x1cf874) :
                 (u.pc!=0x2b9df4 || u.ring!=live.owner+ring_offset || u32(r,u.stack+16)!=0x1d0704)) { cancel(); return {}; }
    const int ordinal=target ? target_hit(s,local(s,e)) : s.attack_ordinal;
    if (e.kind==EventKind::primary_up) {
        const bool ok=armed_valid_ && same_surface(armed_,s) && armed_target_==ordinal;
        armed_valid_=false;
        if (!ok) return {};
        pending_=s; pending_valid_=true; update_stack_=u.stack; pending_target_=ordinal;
        return {ActionKind::confirm,ordinal,0,target ? 0x1e268cu : 0x2baa74u,u.ring,
                target ? s.targets[ordinal].id : -1};
    }
    pending_valid_=false;
    if (e.kind==EventKind::primary_down) { armed_=s; armed_valid_=true; armed_target_=ordinal; }
    return {ActionKind::focus,ordinal,0,0,u.ring,target ? s.targets[ordinal].id : -1};
}
bool Bridge::cancel_input(const Snapshot &s, Binding live, Ram r, Update u, Environment env) {
    cancel(); Snapshot current{};
    if(!supported_ || live.stage!=Stage::target || u32(r,0xadea30) || u32(r,0xadea28) ||
       !fresh(s,env) || !state(r,live,current) || !list_equal(s,current) ||
       s.selected!=current.selected || s.horizontal_selected!=current.horizontal_selected ||
       s.phase!=current.phase || u.pc!=0x1e2704 || u.ring!=live.owner+target_offset ||
       (u.stack&15) || !range(r,u.stack,96) || u32(r,u.stack+40)!=0x1cf874 ||
       u32(r,u.stack+88)!=0x1d12d8) return false;
    pending_=s; pending_valid_=true; pending_target_=-2; update_stack_=u.stack; return true;
}
bool Bridge::wheel_input(const Snapshot&s,Binding live,Ram r,Update u,Environment env,int direction){
    if(!cancel_input(s,live,r,u,env))return false;
    if((direction!=-1&&direction!=1)||s.count<2){cancel();return false;}
    pending_target_=direction<0?-3:-4;return true;
}
namespace {
bool ring_navigation_state(Ram r,const Snapshot&s,const Snapshot&current) {
    const auto w=s.binding.owner+ring_offset;
    // Original ring constructor uses horizontal edge and held-repeat modes. Refuse alternate
    // selector modes and an in-progress repeat counter rather than guessing.
    return s.binding.stage==Stage::command && s.count>=2 && list_equal(s,current) &&
        s.selected==current.selected && s.phase==current.phase &&
        s.origin_x==current.origin_x && s.origin_y==current.origin_y &&
        r[w+1076]==0 && (u16(r,w+1076)&0x6000)==0x6000 &&
        (u16(r,w+1078)&0x30)==0 &&
        u32(r,w+1480)==0x3dfa35d9u && u32(r,0xa79390)==0x3dfa35d9u;
}
}
bool Bridge::ring_wheel_input(Event e,const Snapshot&s,Binding live,Ram r,Update u,Environment env,int direction) {
    cancel();Snapshot current{};
    if((direction!=-1&&direction!=1)||!supported_||!fresh(s,env)||
       e.frame!=s.frame||e.viewport_revision!=s.viewport.revision||!hit(s,e)||
       !state(r,live,current)||!ring_navigation_state(r,s,current)||
       u.pc!=0x2b9da8 || u.ring!=live.owner+ring_offset || (u.stack&15)||
       !range(r,u.stack,32)||u32(r,u.stack+16)!=0x1d0704 ||
       u32(r,0xadea28)||u32(r,0xadea30))return false;
    pending_=s;pending_valid_=true;pending_target_=direction<0?-3:-4;update_stack_=u.stack;return true;
}
std::uint32_t Bridge::ring_navigation_read(Ram r,Binding live,Read d,Environment env,std::uint32_t original) {
    if(!pending_valid_||!wheel_pending()||pending_.binding.stage!=Stage::command)return original;
    if(original||u32(r,0xadea28)||u32(r,0xadea30)){cancel();return original;}
    Snapshot current{};const auto stack=update_stack_,w=live.owner+ring_offset;
    const bool held=d.pc==0x2b9dc0||d.pc==0x2b9ddc;
    const bool selector=d.pc==0x11edf4||d.pc==0x11ee34;
    if(!supported_||!fresh(pending_,env)||!state(r,live,current)||
       !ring_navigation_state(r,pending_,current)||!range(r,stack,32)||
       u32(r,stack+16)!=0x1d0704||
       (held ? (d.selector!=w||d.stack!=stack||d.return_pc!=0x1d0704) :
          (!selector||d.selector!=w+40||std::uint64_t(d.stack)+16!=stack||d.return_pc!=0x2b9dfc))) {
        cancel();return original;
    }
    const bool left=pending_target_==-3;
    if(d.pc!=(held?(left?0x2b9dc0u:0x2b9ddcu):(left?0x11ee34u:0x11edf4u)))return original;
    if(selector)cancel();
    return left?0x80u:0x20u;
}
std::uint32_t Bridge::pressed_read(Ram r, Binding live, Read d, Environment env, std::uint32_t original) {
    if (!pending_valid_) return original;
    // Native input wins even when its confirm read would return before cancel.
    if(original || u32(r,0xadea30) || u32(r,0xadea28)){cancel();return original;}
    const bool cancelling=pending_target_==-2,navigation=wheel_pending();
    const std::uint32_t navigation_pc=pending_target_==-3?0x1e2754u:0x1e27d4u;
    if((cancelling && d.pc!=0x1e2730)||(navigation&&d.pc!=navigation_pc))return original;
    const auto s=pending_; const auto stack=update_stack_; const int ordinal=pending_target_;
    cancel(); Snapshot current{};
    if (!supported_ || original || u32(r,0xadea30) || u32(r,0xadea28) ||
        !fresh(s,env) || !state(r,live,current) || !list_equal(s,current) ||
        (live.stage==Stage::target ?
            (d.pc!=(navigation?navigation_pc:(cancelling?0x1e2730u:0x1e2710u)) || d.selector!=live.owner+target_offset ||
             std::uint64_t(d.stack)+16!=stack || d.return_pc!=0x1d14f8 ||
             u32(r,stack+40)!=0x1cf874 || ((cancelling||navigation) ?
                (u32(r,stack+88)!=0x1d12d8 || current.selected!=s.selected ||
                 current.horizontal_selected!=s.horizontal_selected || current.phase!=s.phase) :
                (ordinal<0 || ordinal>=s.count || current.selected!=ordinal))) :
            (d.pc!=0x11e870 || d.selector!=live.owner+ring_offset+40 ||
        std::uint64_t(d.stack)+16!=stack || d.return_pc!=0x2b9dfc ||
        current.selected!=s.attack_ordinal || current.ids[current.selected]!=0 ||
        u32(r,stack+16)!=0x1d0704))) return original;
    return navigation?(ordinal==-3?0x10u:0x40u):(cancelling?0x4000u:0x2000u);
}
std::uint32_t scoped_ring_read(Cpu&c,std::uint32_t original,std::uint32_t pc){return hooks.ring_navigation?hooks.ring_navigation(c,original,pc):original;}
void set_hooks(Hooks h) { hooks=h; }
bool focus_target(Cpu &c, std::uint32_t continuation, std::uint32_t target, int id) {
    return hooks.target_focus && hooks.target_focus(c,continuation,target,id);
}
void notify(Cpu &c, Seam seam) { if (hooks.observe) hooks.observe(c,seam); }
std::uint32_t scoped_read(Cpu &c, std::uint32_t original) { return hooks.pressed ? hooks.pressed(c,original) : original; }
std::uint32_t scoped_cancel_read(Cpu &c, std::uint32_t original) { return hooks.cancelled ? hooks.cancelled(c,original) : original; }
std::uint32_t scoped_navigation_read(Cpu &c,std::uint32_t original,bool down){return hooks.navigation?hooks.navigation(c,original,down):original;}
} // namespace ps2::at1_battle_pointer

