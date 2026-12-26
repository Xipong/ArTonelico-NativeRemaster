// Native HUD ownership observers receive completed source draws. Controlled
// caller/list RAM exercises ownership and retained input geometry; actual retail
// author arithmetic and ordering are checked by the UI/font source fixtures.
#include "at1_widescreen.hpp"
#include "at1_battle_hud.hpp"
#include "at1_hud_source.hpp"
#include "at1_ui_owner.hpp"
#include "at1_window_ui.hpp"
#include "ps2/memory.hpp"
#include <cassert>
#include <cstring>
#include <future>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <vector>

#include "../fixtures/ee_ram_only.hpp"
namespace {
using namespace ps2;
namespace hud=at1::hud_source;
namespace window_ui=at1::window_ui;
constexpr unsigned listsp=0x180000,encounter_sp=0x160000,atlas=0x49d7c8;
constexpr unsigned advance_sp=0x140000,advance_descriptor=0x417990,advance_atlas=0x410f90;
constexpr unsigned hp=0x4a2d78,hpmp=0x4a2f28;
struct Row {unsigned source,type;};
constexpr std::array rows{Row{atlas,11},Row{0x49d970,0},Row{0x49da10,0},Row{0x49da60,20},
    Row{0x49db28,0},Row{0x49da60,20},Row{0x49d87c,0},Row{0xc265b0,42},
    Row{0x49da24,0},Row{0x49da60,20},Row{0x49db28,0},Row{0x49da60,20},
    Row{0x49d87c,0},Row{0xc265b0,42}};
unsigned checks{},primitives{},rejections{};
void check(bool value,const std::source_location where=std::source_location::current()) {
    ++checks;if(!value)throw std::runtime_error("HUD source check "+std::to_string(checks)+" line "+std::to_string(where.line()));
}
std::uint64_t frame42(){return 42;}
std::vector<std::uint8_t> ram_before(kRamSize);
struct Guest {
    Cpu cpu;
    std::array<std::uint8_t,kScratchpadSize> scratch;
    explicit Guest(const Cpu &c):cpu(c) {
        std::memcpy(ram_before.data(),g_ram,kRamSize);std::memcpy(scratch.data(),g_spr,scratch.size());
    }
    void unchanged(const Cpu &c)const {
        check(std::memcmp(&c,&cpu,sizeof c)==0);
        check(std::memcmp(ram_before.data(),g_ram,kRamSize)==0);
        check(std::memcmp(scratch.data(),g_spr,scratch.size())==0);
    }
};
enum class Kind {panel,number,bar,frame};
struct Source {Cpu cpu;Kind kind=Kind::panel;unsigned sprite=0;};
Cpu registers(unsigned sp) {
    Cpu c{};c.budget=98765;c.pc=0x12345678;c.sa=7;c.fcr31=0x00800001;c.facc=0x3f123456;
    for(unsigned i=0;i<32;++i){c.r[i].d[0]=0x1234567800000000ull+i;c.r[i].d[1]=0xabcdef9000000000ull+i;c.f[i]=0x3f000000+i;}
    c.hi.d[0]=0xffaabb;c.hi.d[1]=0xccdd;c.lo.d[0]=0x112233;c.lo.d[1]=0x4455;
    c.r[29].d[0]=sp;return c;
}
void lists() {
    for(unsigned base:{hp,hpmp}) {
        const unsigned count=base==hp?8:14;
        std::memset(g_ram+base,0,(count+1)*48);
        for(unsigned i=0;i<count;++i){st32(base+i*48,rows[i].source);st16(base+i*48+12,rows[i].type);}
        st32(base+16,124);st32(base+20,base==hp?52:76);
    }
}
void party_parent() {
    std::memset(g_ram+listsp-4352,0,4352+2400);
    st64(listsp+2216,0x1163f4);st64(listsp+2256,0x11907c);st64(listsp+2272,0x2b8d70);
    st64(listsp+2296,0x2b9264);st64(listsp+2368,0x1cf4a0);
}
Source panel(unsigned base,unsigned row,unsigned index=0) {
    party_parent();const auto sp=listsp-96,desc=base+row*48;
    st64(sp+48,0x114a70);st64(sp+80,0x118b90);st32(sp+40,desc);st16(desc+8,index);
    return {registers(sp),Kind::panel,ld32(desc)+20*index};
}
Source frame_piece(unsigned base,unsigned piece,bool stretched) {
    party_parent();const unsigned parent=listsp-224;
    st64(parent+216,0x11715c);st32(parent+36,listsp+272);st32(parent+184,base);
    st32(listsp+272,atlas);st8(listsp+272+35,stretched);
    constexpr std::array corners{0u,2u,6u,8u};
    constexpr std::array returns{0x120e94u,0x120eb4u,0x120ed4u,0x120ef4u};
    for(unsigned i=0;i<corners.size();++i)if(piece==corners[i]) {
        const unsigned sp=parent-96;st64(sp+48,0x114a70);st64(sp+80,returns[i]);
        return {registers(sp),Kind::panel,atlas+20*piece};
    }
    if(stretched) {
        constexpr std::array pieces{4u,1u,7u,3u,5u};
        constexpr std::array stretch_returns{0x120d88u,0x120db8u,0x120de8u,0x120e18u,0x120e48u};
        for(unsigned i=0;i<pieces.size();++i)if(piece==pieces[i]) {
            const unsigned sp=parent-112;st64(sp+64,0x115928);st64(sp+96,stretch_returns[i]);
            return {registers(sp),Kind::panel,atlas+20*piece};
        }
    }
    return {registers(parent),Kind::frame,atlas};
}
Source number(unsigned base,unsigned row) {
    party_parent();const unsigned sp=listsp-4352;
    st64(sp+4216,0x119a88);st64(sp+4224,0x11a8f4);st32(sp+4280,base+row*48);
    st64(sp+4296,0x11ba08);st64(sp+4336,0x118248);
    return {registers(sp),Kind::number,0};
}
Source bar(unsigned base,unsigned row,unsigned route) {
    party_parent();const unsigned sp=listsp-256;
    st64(sp+32,route);st32(sp+168,base+row*48);st64(sp+200,0x124458);st64(sp+240,0x118f84);
    return {registers(sp),Kind::bar,0};
}
Source encounter(unsigned row) {
    constexpr unsigned base=0x42d470;
    constexpr std::array sprites{0x415c4cu,0x415c60u,0x415c38u};
    std::memset(g_ram+base,0,4*48);
    std::memset(g_ram+encounter_sp,0,2384+48+48);
    for(unsigned i=0;i<3;++i)st32(base+48*i,sprites[i]);
    st64(encounter_sp+48,0x114a70);st64(encounter_sp+80,0x118b90);st32(encounter_sp+40,base+row*48);
    st32(encounter_sp+2312,0x1163f4);st32(encounter_sp+2352,0x11907c);st32(encounter_sp+2368,0x1cae58);
    return {registers(encounter_sp),Kind::panel,sprites[row]};
}
Source dialogue_advance(unsigned phase) {
    std::memset(g_ram+advance_sp,0,2560);std::memset(g_ram+advance_descriptor,0,48);
    st32(advance_descriptor,advance_atlas);st16(advance_descriptor+12,30);st32(advance_descriptor+32,phase);
    st32(advance_sp+40,advance_descriptor);st32(advance_sp+48,0x114a70);st32(advance_sp+80,0x118290);
    st32(advance_sp+2312,0x1163f4);st32(advance_sp+2352,0x11907c);
    st32(advance_sp+2368,0x143110);st32(advance_sp+2384,0x13e940);
    return {registers(advance_sp),Kind::panel,advance_atlas+20*phase};
}
void dialogue_card_caller(unsigned site,unsigned delay) {
    st64(advance_sp+2400,0x13e904);
    st64(advance_sp+2480,0x13e9c0);
    st64(advance_sp+2544,site);
    st32(site-8,0x0c04fa55);
    st32(site-4,delay);
}
screen_source::Draw draw_values(bool textured=true) {
    screen_source::Draw draw;draw.frame=42;draw.count=2;draw.textured=textured;
    draw.topology=scene_source::WorldTopology::rectangle;draw.blend=draw.fixed_uv=true;
    if(textured)draw.texture.image={at1_tim2_transfer::kNativeSourceBit|7,0,0};
    draw.vertices[0].x=(1728+10)*16+3;draw.vertices[0].y=(1824+20)*16+5;
    draw.vertices[1].x=(1728+110)*16+3;draw.vertices[1].y=(1824+70)*16+5;
    draw.vertices[0].z=draw.vertices[1].z=123;
    draw.vertices[0].rgba=draw.vertices[1].rgba=0x80808080;
    return draw;
}
screen_source::Draw observe(Source &s) {
    auto draw=draw_values(s.kind!=Kind::bar);
    auto &patch=at1_widescreen::session();
    if(s.kind==Kind::number)patch.hud_number_draw(s.cpu,draw);
    else if(s.kind==Kind::bar)patch.hud_bar_draw(s.cpu,draw);
    else patch.screen_draw(s.cpu,s.sprite,0,draw);
    return draw;
}
void begin(bool wide=false) {
    hud::reset();hud::enabled=true;hud::frame_provider=frame42;
    at1::camera::publish_x_scale(wide?at1::camera::wide_x_scale:at1::camera::classic_x_scale);
    window_ui::publish_display(wide?at1::ui_coordinates::DisplayMetrics{1280,720,2560,1440,7}:
                                  at1::ui_coordinates::DisplayMetrics{1440,1080,1440,1080,8});
    std::memset(g_spr,0xa5,kScratchpadSize);lists();
}
void pair(Source s,hud::Family family=hud::Family::party) {
    Guest before(s.cpu);auto draw=observe(s);before.unchanged(s.cpu);
    check(draw.hud && hud::current(*draw.hud));const auto &p=*draw.hud;
    check(p.first.family==family && p.second.family==family);
    check(p.first.owner==s.cpu.r[29].w[0] && p.second.owner==p.first.owner);
    for(unsigned i=0;i<2;++i) {
        const auto &v=i?p.second:p.first;const auto &source=draw.vertices[i];
        const auto xyz=std::uint64_t(source.x)|(std::uint64_t(source.y)<<16)|(std::uint64_t(source.z)<<32);
        check(v.original==xyz && v.actual==xyz && v.frame==42 && v.epoch==hud::epoch.load());
        check(v.display==window_ui::display());
    }
    const auto copy=p;
    st64(listsp+2216,0);std::memset(g_spr,0,kScratchpadSize);
    check(hud::current(p) && p.first.actual==copy.first.actual && p.second.actual==copy.second.actual);
    {hud::Scope scope(&p);
        const bool window_layer=family==hud::Family::encounter || family==hud::Family::dialogue_advance;
        check((hud::window_pair()!=nullptr)==window_layer);}
    check(!hud::window_pair());hud::reset();check(!hud::current(p));++primitives;
}
void reject(Source s,hud::Family family=hud::Family::party) {
    Guest before(s.cpu);const auto draw=observe(s);before.unchanged(s.cpu);
    check(!draw.hud || !hud::current(*draw.hud) || draw.hud->first.family!=family);++rejections;
}
void inventory_page_key_roster() {
    namespace pg=at1::presented_geometry;
    using at1_desktop_pointer::Owner;
    constexpr unsigned sp=0x120000,owner=0x1500064,sprite=0x4134a8;
    for(bool wide:{false,true})for(unsigned list:{0x421920u,0x423b70u}) {
        begin(wide);pg::cancel();pg::begin({42,90,7,0,unsigned(Owner::items)},hud::epoch.load());
        const auto widget=list+8*48;
        st64(sp+48,0x114a70);st64(sp+80,0x118b90);st64(sp+40,widget);
        st64(sp+2312,0x1163f4);st64(sp+2320,owner);st64(sp+2352,0x11907c);
        st64(sp+2368,0x11e4e8);st64(sp+2384,owner);st64(sp+2400,0x11e430);
        st64(sp+2432,0x2c6368);st32(0x2c6360,0x0c0478f5);
        st32(owner,list);st32(list,0x4111e0);st32(widget,sprite);
        st16(widget+4,247);st16(widget+6,list==0x423b70 ? 153:10);
        st32(widget+8,0);st32(widget+12,0);
        const auto emit=[](unsigned art) {
            auto c=registers(sp);auto draw=draw_values();
            at1_widescreen::session().screen_draw(c,art,0,draw);
            return draw.hud;
        };
        // The middle image may be redrawn by a native keyboard canvas.
        // No real list or tab primitive may disappear from the receipt.
        const auto list_part=emit(0x411480);
        check(!emit(sprite));
        const auto tab_part=emit(0x413318);
        check(list_part && tab_part && pg::parts==2 && !pg::refused);
        pg::Source authored;authored.ticket=pg::active;authored.parts=pg::parts;
        pg::Roster shown;
        const auto accept=[&](const hud::Vertex &v){
            check(v.family==hud::Family::pointer_group);
            shown.accept(v.frame,v.scene_invocation,v.epoch,v.reserved);
        };
        accept(list_part->first);check(!shown.complete(authored));
        accept(tab_part->first);check(shown.complete(authored));
        st64(sp+2432,0x2c636c);check(emit(sprite).has_value());
        st64(sp+2432,0x2c6368);st64(sp+40,widget+48);check(emit(sprite).has_value());
        pg::cancel();
    }
}
void pointer_group_source() {
    namespace pg=at1::presented_geometry;
    begin(true);pg::cancel();pg::begin({42,90,7,0,13},hud::epoch.load());
    Cpu c=registers(0x120000);auto draw=draw_values();
    at1_widescreen::session().screen_draw(c,0x411480,0,draw);
    check(draw.hud && hud::current(*draw.hud));check(pg::parts==1 && !pg::refused);
    pg::Source authored;authored.ticket=pg::active;authored.actions=std::make_shared<const int>(1234);
    authored.actions_revision=pg::active.identity.serial;pg::add(authored,{10,20,110,70});
    check(pg::publish(authored));
    const hud::ScenePartyTicket party{111,42,hud::epoch.load(),window_ui::display()};
    check(hud::begin_party(party));hud::publish_party(party,1);
    const auto roster=hud::seal_roster(42);
    const auto source=roster.pointer;
    check(roster.party.count==1 && source && source->parts==1);
    pg::Roster admitted;
    {hud::Scope scope(&*draw.hud);check(hud::active_pair && !hud::window_pair());const auto &p=hud::active_pair->first;
        admitted.accept(p.frame,p.scene_invocation,p.epoch,p.reserved);}
    check(!hud::active_pair && admitted.complete(*source));
    auto duplicate=admitted;const auto &t=source->ticket;
    duplicate.accept(t.identity.source,t.identity.serial,t.packet_epoch,0);check(!duplicate.complete(*source));
    auto foreign=*source;++foreign.ticket.identity.serial;check(!admitted.complete(foreign));
    for(const float scale:{1.f,0.75f,0.8333333f,0.5714286f}) {
        const auto image=pg::project(source,700,scale);check(bool(image));
        check(image->identity==source->ticket.identity && image->actions==source->actions && image->count==1);
        const auto &r=image->bounds[0];check(r.contains((r.left+r.right)/2,(r.top+r.bottom)/2) && r.contains(r.left,r.top));
        check(!r.contains(r.right,(r.top+r.bottom)/2) && !r.contains((r.left+r.right)/2,r.bottom));
    }
    const auto held=pg::project(source,701,0.75f);
    check(!hud::begin_party(party) && !hud::seal_roster(42).party.count);
    check(pg::publish(authored) && hud::seal_roster(42).pointer); // repeated marker, current pointer proof
    for(unsigned frame=43;frame<49;++frame) {
        pg::begin({frame,90,7,0,13},hud::epoch.load());auto next=authored;next.ticket=pg::active;check(pg::publish(next));
    }
    check(hud::seal_roster(48).pointer && *std::static_pointer_cast<const int>(held->actions)==1234);
    hud::reset();check(!hud::seal_roster(48).pointer && held->identity.source==42);check(!hud::current(*draw.hud));pg::cancel();
}
void party_with_hidden_burst() {
    namespace party=ps2::at1_battle_hud;
    constexpr unsigned battle=0x1000000,context=0x120000,owner=context+0x1000;
    constexpr unsigned list=listsp+2224,parent=list+160,group=battle+party::party_offset;
    for (const bool visible:{false,true}) {
        begin(true);
        const auto first=frame_piece(hp,4,true);
        st64(parent+184,0x1ce8a8);
        st32(battle,owner);st32(owner,context);st32(0x863dd0,battle);
        st32(battle+party::burst_offset,0); // created, but optionally hidden
        st8(battle+0x1260e0+28199,visible);
        st64(group+448,0x10000);
        for(unsigned i=0;i<4;++i) {
            st16(group+64+96*i+56,i ? 0xffffu : 0u);
            st32(group+64+96*i+80,0);
        }
        st64(list,group+64);st64(list+64,0);st64(list+128,context);st64(list+136,battle);
        auto c=registers(parent);
        c.r[16].d[0]=battle+party::burst_offset;
        c.r[22].d[0]=context;c.r[23].d[0]=battle;c.r[30].d[0]=owner;
        party::begin_burst_fills(c);
        party::end_burst_fills(c);
        party::begin_party_cards(c);

        c=first.cpu;c.r[16].d[0]=context;c.r[17].d[0]=first.sprite;
        auto draw=draw_values();
        party::record_party_sprite(c,true,draw);
        // A hidden Burst owns no draws. A visible Burst lacking its five
        // authored pieces may not authorize the subsequent party card.
        check(bool(draw.hud)==!visible);
        if(draw.hud)check(hud::current(*draw.hud) && draw.hud->first.family==hud::Family::party_card);
    }
}
void viewport_during_present_ack() {
    const at1::ui_coordinates::DisplayMetrics initial{640,448,1280,896,29};
    auto resized=initial;
    resized.drawable_width=1920;
    window_ui::publish_display(initial);
    check(window_ui::display()==initial);
    window_ui::publish_display(resized);
    window_ui::commit_presented({window_ui::PresentTicket{10,29,17,window_ui::Layer::hud},{}},true);
    // Pause the writer of actual Present/resize. A fresh reader must obtain
    // both the complete layout and its most recently committed layer receipt.
    std::unique_lock pending(window_ui::display_mutex);
    auto reader=std::async(std::launch::async,[&] {
        return window_ui::display()==resized && window_ui::presented(10,29,17,window_ui::Layer::hud);
    });
    const auto status=reader.wait_for(std::chrono::seconds(3));
    pending.unlock();
    check(reader.get() && status==std::future_status::ready);
    // All four dimensions and the revision come from one publication, even
    // when the writer laps a reader. The values deliberately share no field.
    const at1::ui_coordinates::DisplayMetrics other{1200,900,2400,1800,31};
    std::atomic<bool> done{};
    auto sampling=std::async(std::launch::async,[&] {
        do {
            const auto view=window_ui::display();
            if(view!=resized && view!=other)return false;
        } while(!done.load());
        return true;
    });
    for(unsigned i=0;i<10000;++i)window_ui::publish_display(i%2 ? resized : other);
    done.store(true);
    check(sampling.get());
    check(window_ui::display()==resized && !window_ui::presented(10,29,17,window_ui::Layer::hud));
}
void sliding_result_numbers() {
    // The lower pane's first Type 20 value ends at pane x + 312. During
    // entry its digits can lie wholly in the extra 16:9 area.
    constexpr unsigned sp=listsp-4352;
    for(bool wide:{false,true}) {
        begin(wide);
        std::memset(g_ram+sp,0,4352+2400);
        const auto cpu=registers(sp);
        st64(listsp+2216,0x1163f4);st64(listsp+2256,0x323098);
        st32(0x323090,0x0c0458ec);
        auto projection=[&] {
            auto draw=draw_values();
            draw.vertices[0].x=(1728+700)*16;draw.vertices[1].x=(1728+718)*16;
            at1_widescreen::session().hud_number_draw(cpu,draw);
            check(!draw.hud && draw.vertices[0].x==(1728+700)*16 && draw.vertices[1].x==(1728+718)*16);
            return draw.projection;
        };
        check(projection()==screen_source::Projection::source_right_edge);
        st32(0x323090,0);
        check(projection()==screen_source::Projection::scene);
        st32(0x323090,0x0c0458ec);st64(listsp+2256,0x32309c);
        check(projection()==screen_source::Projection::scene);
    }
}
void native_resource_identity() {
    auto texture=draw_values().texture;check(hud::valid(texture));
    texture.palette.image={at1_tim2_transfer::kNativeSourceBit|8,1,3};texture.palette.count=16;
    check(hud::valid(texture));texture.palette.count=17;check(!hud::valid(texture));
    texture=draw_values().texture;texture.image.part=1;check(!hud::valid(texture));
    texture={};texture.surface=91;check(hud::valid(texture));
    texture.image=draw_values().texture.image;check(!hud::valid(texture));
    texture={};check(!hud::valid(texture));
}
}
int main() try {
    inventory_page_key_roster();
    sliding_result_numbers();
    for(bool wide:{false,true})for(bool mp:{false,true})for(bool stretch:{false,true}) {
        const auto base=mp?hpmp:hp;
        for(unsigned piece=0;piece<9;++piece){begin(wide);pair(frame_piece(base,piece,stretch));}
        begin(wide);pair(panel(base,1,mp?10:7));
        for(unsigned row:{2u,4u,6u}){begin(wide);pair(panel(base,row));}
        if(mp)for(unsigned row:{8u,10u,12u}){begin(wide);pair(panel(base,row));}
        for(unsigned row:{3u,5u,9u,11u})if(mp||row<8)for(unsigned digit=0;digit<10;++digit) {
            begin(wide);st32(base+row*48+20,digit*1111);pair(number(base,row));
        }
        for(unsigned row:{7u,13u})if(mp||row<8)for(unsigned route:{0x1246d8u,0x12487cu}) {
            begin(wide);pair(bar(base,row,route));
        }
    }
    for(unsigned name:{0u,1u,2u,3u,4u,5u,6u,7u,10u}){begin();pair(panel(hp,1,name));}
    // Camp and exploration share the wide gauge. Classic camp keeps
    // the gauge in the ordered source scene with its footer.
    constexpr std::array field_menu_call{0x0c06657bu,0x0220202du,0x0220202du,
        0x3405ae84u,0x0c0b155cu,0x02452821u};
    constexpr unsigned field_return=encounter_sp+2384+48+32;
    namespace pg=at1::presented_geometry;
    for(unsigned i=0;i<field_menu_call.size();++i)st32(0x2bf62c+i*4,field_menu_call[i]);
    for(bool wide:{false,true})for(unsigned row=0;row<3;++row) {
        begin(wide);pair(encounter(row),hud::Family::encounter);
        begin(wide);auto menu=encounter(row);
        pg::begin({42,90,7,0,13},hud::epoch.load());
        st64(field_return,0x2bf634);
        if(wide)pair(menu,hud::Family::encounter);
        else check(!observe(menu).hud);
        check(pg::active && pg::parts==0);
        pg::cancel();
        begin(wide);pg::begin({42,91,7,0,13},hud::epoch.load());
        pair(encounter(row),hud::Family::encounter);
        check(pg::active && pg::parts==0);
        pg::cancel();
    }
    begin(true);auto foreign=encounter(1);
    st64(field_return,0x1002bf634ull);
    pair(foreign,hud::Family::encounter);
    begin(true);auto changed=encounter(1);
    st64(field_return,0x2bf634);st32(0x2bf63c,0);
    pair(changed,hud::Family::encounter);
    for(bool wide:{false,true})for(unsigned phase=0;phase<6;++phase) {
        begin(wide);pair(dialogue_advance(phase),hud::Family::dialogue_advance);
    }
    // The memory-card dialog is composed with the original 4:3 slot list.
    // Its continuation sprite follows that source rather than the window.
    constexpr std::array card_calls{
        std::pair{0x30c334u,0x0240202du}, std::pair{0x30c3b8u,0x0200202du},
        std::pair{0x30c76cu,0x02e0202du}, std::pair{0x30c900u,0x0220202du},
        std::pair{0x30c990u,0x0200202du},
    };
    for(bool wide:{false,true})for(auto [site,delay]:card_calls) {
        begin(wide);auto card=dialogue_advance(3);
        dialogue_card_caller(site,delay);
        check(!observe(card).hud);
    }
    begin(true);auto unrelated=dialogue_advance(1);
    dialogue_card_caller(0x30dc90,0x0240202d);
    pair(unrelated,hud::Family::dialogue_advance);
    begin(true);auto changed_card=dialogue_advance(2);
    dialogue_card_caller(0x30c334,0);
    pair(changed_card,hud::Family::dialogue_advance);
    for(unsigned offset:{2216u,2256u,2272u,2296u,2368u}) {
        begin();auto s=panel(hp,2);st64(listsp+offset,ld64(listsp+offset)^0x100000000ull);reject(s);
    }
    for(unsigned bad=0;bad<8;++bad) {
        begin();auto s=panel(hpmp,2);
        if(bad==0)st32(hpmp+14*48,1);
        if(bad==1)st32(hpmp+16,123);
        if(bad==2)st32(hpmp+20,52);
        if(bad==3)st32(hpmp+13*48,0x49da60);
        if(bad==4)st16(hpmp+13*48+12,20);
        if(bad==5){std::memcpy(g_ram+0x190000,g_ram+hpmp+2*48,48);st32(s.cpu.r[29].w[0]+40,0x190000);}
        if(bad==6)s.sprite=0x49da24;
        if(bad==7)st32(s.cpu.r[29].w[0]+40,hpmp+2*48+1);
        reject(s);
    }
    for(unsigned index:{8u,9u,11u,65535u}){begin();reject(panel(hp,1,index));}
    for(unsigned bad=0;bad<6;++bad) {
        begin();auto s=frame_piece(hp,4,true);const unsigned sp=s.cpu.r[29].w[0];
        if(bad==0)st64(sp+96,0x120db8);
        if(bad==1)st64(sp+64,0x11592c);
        if(bad==2)st8(listsp+272+35,0);
        if(bad==3)st32(listsp-224+36,listsp+288);
        if(bad==4)st32(listsp+272,0x411020);
        if(bad==5)st64(listsp-224+216,0x117140);
        reject(s);
    }
    for(unsigned offset:{4216u,4224u,4296u,4336u,4280u}) {
        begin();auto s=number(hpmp,9);st64(s.cpu.r[29].w[0]+offset,0);reject(s);
    }
    begin();reject(number(hp,2));
    for(unsigned offset:{32u,168u,200u,240u}) {
        begin();auto s=bar(hp,7,0x1246d8);st64(s.cpu.r[29].w[0]+offset,0);reject(s);
    }
    for(unsigned offset:{48u,80u,2312u,2352u,2368u,40u}) {
        begin();auto s=encounter(1);st32(encounter_sp+offset,0);reject(s,hud::Family::encounter);
    }
    for(unsigned phase=0;phase<6;++phase)for(unsigned offset:{48u,80u,2312u,2352u,2368u,2384u}) {
        begin();auto s=dialogue_advance(phase);st32(advance_sp+offset,0);reject(s,hud::Family::dialogue_advance);
    }
    begin();auto s=panel(hp,2);hud::enabled=false;reject(s);
    begin();s=panel(hp,2);window_ui::publish_display({});reject(s);
    viewport_during_present_ack();pointer_group_source();native_resource_identity();party_with_hidden_burst();
    std::cout<<"NATIVE_HUD_SOURCE PASS primitives="<<primitives<<" owner_refusals="<<rejections<<" checks="<<checks
        <<" source_values=immutable pointer_roster=complete CPU_RAM=unchanged\n";
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
