#include "at1_battle_pointer.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace ps2::at1_battle_pointer {
namespace {
std::span<const std::uint8_t> packet_memory(std::span<const std::uint8_t> ram,
        std::span<const std::uint8_t> scratch, std::uint32_t p, unsigned n) {
    const auto end=std::uint64_t(p)+n;
    if(p && end<=kRamSize && end<=ram.size())return ram.subspan(p,n);
    if(p>=kScratchpadBase){const auto off=std::uint64_t(p)-kScratchpadBase;
        if(off<=kScratchpadSize && n<=kScratchpadSize-off && off+n<=scratch.size()) {
            scratch_revision::before_access(scratch.data(),static_cast<unsigned>(off),n);
            return scratch.subspan(static_cast<std::size_t>(off),n);
        }}
    return {};
}
}
std::span<const std::uint8_t> sprite_packet_memory(std::span<const std::uint8_t> ram,
        std::span<const std::uint8_t> scratch, std::uint32_t p, unsigned n) {
    return n==112 || n==176 ? packet_memory(ram,scratch,p,n) : std::span<const std::uint8_t>{};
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
    return a.binding==b.binding && a.count==b.count &&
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
    if (!std::isfinite(std::bit_cast<float>(s.phase))) return false;
    int present=0;
    for (int id=0;id<10;++id) present+=r[b.actor+588+id]!=0;
    if (present!=n) return false;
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
        previous=id;
    }
    return true;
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
bool quad_hit(const Quad &q,Point p) {
    const auto &v=q.strip;
    return q.valid && (triangle(p,v[0],v[1],v[2]) || triangle(p,v[1],v[2],v[3]));
}
int target_hit(const Snapshot &s, Point p) {
    int ordinal=-1;
    for (int i=0;i<s.body_count;++i) {
        const auto &body=s.bodies[i];
        if (quad_hit(body.quad,p)) {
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
    if (p.x<0 || p.x>=640 || p.y<0 || p.y>=448) return -1;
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
bool same_identity_surface(const Snapshot &a, const Snapshot &b) {
    return list_equal(a,b) && same_view(a.viewport,b.viewport);
}
Bridge::Bridge(std::string_view hash) : supported_(hash==retail_sha256) {}
void Bridge::cancel() { pending_valid_=false; update_stack_=0; }
void Bridge::reset() { cancel(); drawing_=false; icon_stack_=body_actor_=body_stack_=sprite_stack_=0; staged_={}; body_={}; }
bool Bridge::begin_draw(Ram r, Binding b, std::uint64_t frame, Viewport v) {
    drawing_=false; icon_stack_=body_actor_=body_stack_=sprite_stack_=0; staged_={}; body_={};
    if (!supported_ || !frame || !viewport(v) || !state(r,b,staged_)) return false;
    staged_.frame=frame; staged_.viewport=v; drawing_=true; return true;
}
bool Bridge::icon_enter(Ram r, IconCall d) {
    icon_stack_=0;
    const auto w=staged_.binding.owner+ring_offset, base=w+1120;
    if (!drawing_ || staged_.binding.stage!=Stage::command || d.pc!=0x2ba288 || d.ring!=w ||
        d.item<base || (d.item-base)%32 || (d.item-base)/32>=unsigned(staged_.count) ||
        (d.stack&15) || d.stack<640 || !range(r,d.stack-640,640)) return false;
    const int ordinal=(d.item-base)/32;
    if (d.return_pc!=(ordinal==staged_.selected ? 0x2ba88cu : 0x2ba814u) ||
        u32(r,d.item+16)!=staged_.sources[ordinal] || r[d.item+24]!=staged_.flags[ordinal]) return false;
    icon_ordinal_=ordinal; icon_stack_=d.stack-640; return true;
}
bool Bridge::primitive_draw(Ram r, PrimitiveDraw d, Ram scratch) {
    if (!drawing_ || !icon_stack_ || std::uint64_t(d.stack)+144!=icon_stack_ ||
        d.primitive!=icon_stack_ || !range(r,d.stack,784) ||
        u32(r,d.stack+64)!=0x12de68 || u32(r,d.stack+104)!=0x12ddec ||
        u32(r,d.stack+128)!=0x2ba488) return false;
    const bool colored=u32(r,0xc26aa0)!=0 || u32(r,d.primitive+224)!=0;
    if (colored) {
        // The fourth XYZ of the inline writer has already been copied. Its
        // remaining instructions store fog and finish without another call.
        if (d.pc!=0x12d08c || d.vertex!=3 || d.packet_xyz<208 || (d.packet_xyz&15)) return false;
        const auto packet=packet_memory(r,scratch,d.packet_xyz-208,224);
        if (packet.empty()) return false;
        for (unsigned i=0;i<4;++i)
            if (!std::equal(packet.begin()+64+48*i,packet.begin()+72+48*i,
                            r.begin()+d.primitive+144+16*i)) return false;
    } else if (d.pc!=0x12d134 || d.return_pc!=0x12d134) return false; // real 1120b8 return, not cull
    Quad q{};
    for (int i=0;i<4;++i) {
        q.strip[i]={s32(r,d.primitive+144+16*i)/16.0-1728,
                    s32(r,d.primitive+148+16*i)/16.0-1824};
        if (q.strip[i].x<0 || q.strip[i].x>640 || q.strip[i].y<0 || q.strip[i].y>448) return false;
    }
    if (!triangle(q.strip[0],q.strip[0],q.strip[1],q.strip[2]) ||
        !triangle(q.strip[3],q.strip[1],q.strip[2],q.strip[3])) return false;
    q.valid=true; staged_.icons[icon_ordinal_]=q; icon_stack_=0; return true;
}
bool Bridge::label_draw(Ram r, LabelDraw d) {
    const auto w=staged_.binding.owner+ring_offset;
    if (!drawing_ || staged_.binding.stage!=Stage::command || d.pc!=0x2ba510 || d.ring!=w ||
        d.return_pc!=0x2ba510 || d.list!=0x4a3978 || !range(r,d.stack,32) ||
        u32(r,d.stack+24)!=0x1cf1d0 || u16(r,0x4a39b0)!=unsigned(staged_.ids[staged_.selected]) ||
        u32(r,0x56e288)!=0x3f800000 || u32(r,0x56e28c)!=0x3f800000) return false;
    // Authenticate the whole frame/label list, its three slices and all ten
    // caption descriptors. Only the source-written selector row is mutable.
    const auto fingerprint=[&](unsigned addr,unsigned n,unsigned skip) {
        std::uint64_t h=14695981039346656037ull;
        if (!range(r,addr,n)) return std::uint64_t{};
        for (unsigned i=0;i<n;++i) if (i!=skip && i!=skip+1) h=(h^r[addr+i])*1099511628211ull;
        return h;
    };
    if (fingerprint(0x4a3978,100,56)!=0x9bf0c89bbdd57408ull ||
        fingerprint(0x49df10,60,60)!=0x08f44d41bd50ea60ull ||
        fingerprint(0x49de30,200,200)!=0xd4af7c5986db2105ull) return false;
    // Completed native 119060 call, type25 frame: x=W.origin-196,y=origin-26.
    // Width135 and height29 are native frame extents, NOT measured screenshot text.
    const auto x=std::int64_t(s32(r,w+1104))-196,y=std::int64_t(s32(r,w+1108))-26;
    if (x<0 || y<0 || x>640-135 || y>448-29) return false;
    staged_.label={int(x),int(y),int(x+135),int(y+29)}; staged_.label_valid=true; return true;
}
bool Bridge::body_enter(Ram r, BodyEnter d) {
    body_={};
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
bool Bridge::body_projected(Ram r, const Cpu &cpu) {
    if (!drawing_ || !sprite_stack_) return false;
    const auto &regs=cpu.r;
    const BodyDraw source{regs[29].w[0],regs[20].w[0],regs[19].w[0]};
    if (source.stack!=sprite_stack_ || source.sprite!=body_actor_+28080 ||
        !range(r,source.stack,496) || u32(r,source.stack+296)!=0x127ab0 ||
        u32(r,source.stack+352)!=0x1db93c || u32(r,source.stack+384)!=0x1d582c)
        return false;
    body_={};
    const auto continuation=regs[31].d[0];
    const unsigned vertices=continuation==0x127e40 ? 2u :
        (continuation==0x128144 || continuation==0x1284f8 ? 4u : 0u);
    if (!vertices || regs[2].d[0] || regs[6].d[0]!=vertices || regs[12].d[0]!=vertices ||
        regs[4].w[0]!=source.stack+128 || regs[5].w[0]!=source.stack+64 ||
        !range(r,source.part,28)) return false;

    Quad quad{};
    for (unsigned i=0;i<vertices;++i) {
        const auto p=source.stack+128+16*i;
        quad.strip[i]={s32(r,p)/16.0-1728,s32(r,p+4)/16.0-1824};
        if (quad.strip[i].x<0 || quad.strip[i].x>640 || quad.strip[i].y<0 || quad.strip[i].y>448) return false;
    }
    if (vertices==2) {
        const auto a=quad.strip[0],b=quad.strip[1];
        if (a.x>=b.x || a.y>=b.y) return false;
        quad.strip={a,Point{b.x,a.y},Point{a.x,b.y},b};
    }
    if (!triangle(quad.strip[0],quad.strip[0],quad.strip[1],quad.strip[2]) ||
        !triangle(quad.strip[3],quad.strip[1],quad.strip[2],quad.strip[3])) return false;
    quad.valid=true;
    body_={source,quad};
    return true;
}
bool Bridge::body_draw(Ram r, BodyDraw draw) {
    // The retail part loop visits this seam after both an emitted draw and a
    // cull. Consume only the matching, completed projection once.
    const auto body=std::exchange(body_,{});
    if (!drawing_ || !body.quad.valid || draw.stack!=body.source.stack ||
        draw.sprite!=body.source.sprite || draw.part!=body.source.part ||
        !range(r,draw.sprite,160) || !range(r,draw.part,28)) return false;
    const auto opacity=128u-((u32(r,draw.part+20)&1023u)>>3);
    if ((r[draw.sprite+119]*opacity)/128u==0) return false;
    int ordinal=-1;
    for (int i=0;i<staged_.count;++i) if (staged_.targets[i].actor==body_actor_) ordinal=i;
    if (ordinal<0) return false;
    if (staged_.body_count==int(staged_.bodies.size())) { drawing_=false; return false; }
    staged_.bodies[staged_.body_count++]={ordinal,body.quad};
    return true;
}
bool Bridge::finish_draw(Ram r, Binding b, Snapshot &out) {
    out={}; Snapshot current{};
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
    }
    return ok;
}
Action Bridge::activate(Event e, const Snapshot &s, Binding live, Ram r, Update u, Environment env) {
    cancel();
    Snapshot current{};
    if (e.kind!=EventKind::primary_down || !supported_ || pad_activity(u32(r,0xadea30),u32(r,0xadea28)) ||
        !fresh(s,env) || e.frame!=s.frame || e.viewport_revision!=s.viewport.revision ||
        !state(r,live,current) || !list_equal(s,current) || !range(r,u.stack,48)) return {};
    const int ordinal=hit(s,e);
    if (ordinal<0) return {};
    const bool target=live.stage==Stage::target;
    if (target ? (u.pc!=0x1e2704 || u.ring!=live.owner+target_offset || u32(r,u.stack+40)!=0x1cf874) :
                 (u.pc!=0x2b9df4 || u.ring!=live.owner+ring_offset || u32(r,u.stack+16)!=0x1d0704)) return {};
    const int command_id=target ? 0 : s.ids[ordinal];
    pending_=s; pending_valid_=true; update_stack_=u.stack; pending_target_=ordinal;
    return {ActionKind::confirm,ordinal,command_id,target ? 0x1e268cu : 0x2baa74u,u.ring,
            target ? s.targets[ordinal].id : -1};
}
bool Bridge::cancel_input(const Snapshot &s, Binding live, Ram r, Update u, Environment env) {
    cancel(); Snapshot current{};
    if(!supported_ || live.stage!=Stage::target || pad_activity(u32(r,0xadea30),u32(r,0xadea28)) ||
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
       e.frame!=s.frame||e.viewport_revision!=s.viewport.revision||hit(s,e)<0||
       !state(r,live,current)||!ring_navigation_state(r,s,current)||
       u.pc!=0x2b9da8 || u.ring!=live.owner+ring_offset || (u.stack&15)||
       !range(r,u.stack,32)||u32(r,u.stack+16)!=0x1d0704 ||
       pad_activity(u32(r,0xadea30),u32(r,0xadea28)))return false;
    pending_=s;pending_valid_=true;pending_target_=direction<0?-3:-4;update_stack_=u.stack;return true;
}
std::uint32_t Bridge::ring_navigation_read(Ram r,Binding live,Read d,Environment env,std::uint32_t original) {
    if(!pending_valid_||!wheel_pending()||pending_.binding.stage!=Stage::command)return original;
    const bool held=d.pc==0x2b9dc0||d.pc==0x2b9ddc;
    if ((held ? pad_activity(0,original) : original != 0) ||
        pad_activity(u32(r,0xadea30),u32(r,0xadea28))) { cancel(); return original; }
    Snapshot current{};const auto stack=update_stack_,w=live.owner+ring_offset;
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
    return original | (left?0x80u:0x20u);
}
std::uint32_t Bridge::pressed_read(Ram r, Binding live, Read d, Environment env, std::uint32_t original) {
    if (!pending_valid_) return original;
    // Native input wins even when its confirm read would return before cancel.
    if(original || pad_activity(u32(r,0xadea30),u32(r,0xadea28))){cancel();return original;}
    const bool cancelling=pending_target_==-2,navigation=wheel_pending();
    const std::uint32_t navigation_pc=pending_target_==-3?0x1e2754u:0x1e27d4u;
    if((cancelling && d.pc!=0x1e2730)||(navigation&&d.pc!=navigation_pc))return original;
    const auto s=pending_; const auto stack=update_stack_; const int ordinal=pending_target_;
    cancel(); Snapshot current{};
    if (!supported_ || original || pad_activity(u32(r,0xadea30),u32(r,0xadea28)) ||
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
        ordinal<0 || ordinal>=s.count || current.selected!=ordinal || current.flags[ordinal]!=3 ||
        u32(r,stack+16)!=0x1d0704))) return original;
    return navigation?(ordinal==-3?0x10u:0x40u):(cancelling?0x4000u:0x2000u);
}
std::uint32_t scoped_ring_read(Cpu&c,std::uint32_t original,std::uint32_t pc){return hooks.ring_navigation?hooks.ring_navigation(c,original,pc):original;}
void set_hooks(Hooks h) { hooks=h;body_projection_observer=h.body_projected; }
bool focus_target(Cpu &c, std::uint32_t continuation, std::uint32_t target, int id) {
    return hooks.target_focus && hooks.target_focus(c,continuation,target,id);
}
void notify(Cpu &c, Seam seam) { if (hooks.observe) hooks.observe(c,seam); }
std::uint32_t scoped_read(Cpu &c, std::uint32_t original) { return hooks.pressed ? hooks.pressed(c,original) : original; }
std::uint32_t scoped_cancel_read(Cpu &c, std::uint32_t original) { return hooks.cancelled ? hooks.cancelled(c,original) : original; }
std::uint32_t scoped_navigation_read(Cpu &c,std::uint32_t original,bool down){return hooks.navigation?hooks.navigation(c,original,down):original;}
} // namespace ps2::at1_battle_pointer

