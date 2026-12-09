// Native screen draws and original System actions with controlled RAM/font/sink.
// No live game, GDI or GPU.
#include "../../native/at1_system_menu.cpp"
#include "../fixtures/system_value_font_boundary.hpp"
#include <iostream>
#include "input/desktop/coordinator.hpp"
#include "desktop_pointer.hpp"
#include <source_location>
#include <fstream>
#include "ps2/mmi.hpp"
#include "ps2/fpu.hpp"
#include "native_image_source_fixture.hpp"
#include "at1_pc_settings_render.hpp"
#ifdef AT1_SYSTEM_KEYBOARD_SDL
#include "at1_host_input.hpp"
#endif

#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t pc_frame=10;
std::uint64_t frame_count(){return pc_frame;}
std::uint64_t frames_run(){return pc_frame;}
void breakpoint(Cpu &, std::uint32_t) { throw std::runtime_error("unexpected division trap"); }
void dispatch(Cpu &, std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected dispatch"); }
}
namespace {
unsigned checks = 0, submissions = 0;
std::vector<ps2::screen_source::Draw> screen_draws;
void check(bool ok, const std::source_location where=std::source_location::current()) { ++checks; if (!ok) throw std::runtime_error("PC mouse check " + std::to_string(checks)+" line "+std::to_string(where.line())); }
bool raster(char32_t scalar, at1::native_ui::Glyph &glyph) {
    glyph.advance = 12;
    if (scalar != U' ') for (unsigned y = 0; y < 24; ++y) glyph.alpha4[y * 12 + 1] = 15;
    return true;
}
bool submit(at1::native_ui::Canvas) {
    ++submissions; return true;
}
bool submit_screen(ps2::Cpu &, const ps2::screen_source::Draw &draw) {
    screen_draws.push_back(draw); return true;
}
}
#include "at1_widescreen.hpp"
#include "system_mouse_consumers.hpp"
namespace ps2 {   bool preempt(Cpu&){return true;} }
namespace gen {
unsigned feedback=0;
void fixture_external(Cpu &c,unsigned unit,unsigned entry,unsigned){
    if(unit==0xe && entry==89)++feedback;
    else if(unit==3 && entry==108) {
        const auto descriptor=ps2::at1_texture_manager::indexed_descriptor(c.r[5].w[0]);
        // The upload itself is controlled; its source completion state is not.
        ps2::st32(descriptor+4,ps2::ld32(descriptor+4)&0x7fffffffu);
        ps2::st16(descriptor+306,ps2::ld16(descriptor+304));
    }
    else if(unit!=3)throw std::runtime_error("unexpected source endpoint "+std::to_string(unit)+":"+std::to_string(entry));
    c.pc=c.r[31].w[0];
}
}
int main(int argc,char **argv){try{
    check(argc==3);
    const std::string_view scenario=argv[2];
    const bool volume=scenario=="volume", arrows=scenario=="arrows";
    check(volume || arrows || scenario=="mouse");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
    check(elf.size()>0x1000+9938616);std::memcpy(ps2::g_ram+0x100000,elf.data()+0x1000,9938616);
    ps2::source_memory_revision::replace_ram(ps2::g_ram);
    namespace page=ps2::at1_system_menu;namespace ui=at1::native_ui;
    std::string wide_error;check(ps2::at1_widescreen::session().bind_cold_boot(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(elf.data()),elf.size()),wide_error));
    const auto &b=at1_system_page_binding;
    constexpr unsigned owner=0x17f0000,stack=0x16f0000,context=0x1700000;
    const unsigned h=owner+b.owner_bytes,root=0x1710000,entry=h+page::root_offset;
    page::write(h,page::magic);page::write(h+4,owner);page::write(h+8,h+page::extra_bytes);
    page::write(h+12,1u);page::write(h+16,page::view().epoch);
    page::write<std::uint64_t>(h+40,b.wrapper_caller); // admitted in-game origin
    page::write<std::uint64_t>(owner+b.wrapper_return_offset,b.wrapper_caller);page::write(owner,entry);
    std::memcpy(ps2::g_ram+root,ps2::g_ram+b.widgets,b.widget_bytes);
    page::native_slot(entry);page::write(entry+48,0u);
    page::write<std::uint8_t>(b.fade,128);page::write<std::uint64_t>(stack+32,b.native_list_caller);
    page::write<std::uint64_t>(0xa80000-22664,0x80808080);page::write(0xa80000-22632,0u);
    auto published_widgets=std::vector<unsigned>(root_labels.begin(),root_labels.end());
    published_widgets.insert(published_widgets.end(),root_arrows.begin(),root_arrows.end());
    published_widgets.insert(published_widgets.end(),root_meters.begin(),root_meters.end());
    for (unsigned index : published_widgets) {
        const auto sprite=page::read<std::uint32_t>(root+index*48);
        const bool meter=std::find(root_meters.begin(),root_meters.end(),index)!=root_meters.end();
        for(unsigned part=0;part<(meter?9u:1u);++part) {
            const auto image=ps2::at1_texture_manager::indexed_descriptor(page::read<std::uint16_t>(sprite+20*part));
            page::write<std::uint16_t>(image+16,1);
            page::write<std::uint16_t>(image+304,7);page::write<std::uint16_t>(image+306,7);
            page::write<std::uint64_t>(image+32,0x1001ull);
            native_image_fixture::publish(image,0);
            native_image_fixture::publish(image,1,7);
        }
    }
    page::HostView host;host.available=true;page::host_publish(host);ui::install(submit,raster);
    page::chrome_submitter=+[](ps2::Cpu &,std::span<const at1::pc_settings::ChromeSprite>){};
    ps2::screen_source::submit=submit_screen;
    auto &transport=desktop_input::pointer_bridge();transport.publish_environment({true,true,false,1});
    auto &co=ps2::at1_desktop_pointer::session();
    check(co.bind_cold_boot("2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15"));
    co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    auto draw=[&](bool labels=true,int shift=0,bool alpha=true,bool present=true){
        if(host.widescreen)check(ps2::at1_widescreen::session().begin_frame(ps2::pc_frame+1));
        ps2::Cpu preparation{};preparation.r[17].d[0]=owner;preparation.r[29].d[0]=owner-32;
        preparation.r[31].d[0]=b.prepare_continuation;preparation.r[28].d[0]=b.global_pointer;
        auto selected_binding=b;
        if(!labels)selected_binding.root_skin={}; // isolated empty paint program, no admitted root controls
        page::decorate_page(preparation,selected_binding);
        page::write<std::uint64_t>(0xa80000-22664,alpha?0x80808080:0x00808080);
        ps2::Cpu c{};c.budget=100000;c.r[16].d[0]=root;c.r[19].d[0]=context;c.r[29].d[0]=stack;
        c.r[28].d[0]=b.global_pointer;c.r[18].sd[0]=(1728+179+shift)*16;c.r[17].sd[0]=(1824+52)*16;

        page::write(context,ps2::kScratchpadBase);page::write(context+4,ps2::kScratchpadBase+0x2000);
        page::write(context+48,0u);page::write(context+100,0u);
        screen_draws.clear();
        std::array<page::RootTarget,24> source_targets{};
        const auto capture=[&](unsigned slot,const ps2::screen_source::Draw &draw) {
            auto &target=source_targets[slot];target.shown=alpha;
            if(!alpha)return;
            target.bounds16={int(draw.vertices[0].x)-1728*16,int(draw.vertices[0].y)-1824*16,
                             int(draw.vertices[1].x)-1728*16,int(draw.vertices[1].y)-1824*16};
        };
        check(page::draw_native_list(c,b)==0);
        if(labels)for(unsigned row=0;row<6;++row){
            c.r[16].d[0]=root+root_labels[row]*48;check(page::draw_native_list(c,b)==0);
            const auto widget=c.r[16].w[0],sprite=page::read<std::uint32_t>(widget);
            ps2::Cpu p{};p.budget=100000;p.r[29].d[0]=stack-2256;p.r[28].d[0]=b.global_pointer;
            p.r[31].d[0]=0x114a70;p.r[4].d[0]=context;p.r[5].d[0]=sprite;
            const auto x=c.r[18].d[0]+16*(page::read<std::int16_t>(widget+4)+page::read<std::int16_t>(sprite+16));
            const auto y=c.r[17].d[0]+16*(page::read<std::int16_t>(widget+6)+page::read<std::int16_t>(sprite+18));
            p.r[6].d[0]=x;p.r[7].d[0]=y;
            gen::unit_0005(p,gen::entries_0005[(0x1147e8-0x114000)/4],0);
            check(p.pc==0x114a70 && screen_draws.size()==row+1);
            const auto &emission=screen_draws.back();
            check(emission.count==2 && emission.vertices[0].x==x && emission.vertices[0].y==y);
            check(emission.vertices[1].x==x+16u*page::read<std::uint16_t>(sprite+10) &&
                  emission.vertices[1].y==y+16u*page::read<std::uint16_t>(sprite+12));
            check((emission.vertices[0].rgba>>24)==(alpha?128u:0u));
            capture(row,screen_draws.back());
        }
        check(screen_draws.size()==(labels?6u:0u));
        if(labels && !arrows && !volume)for(unsigned n=0;n<4;++n) {
            const unsigned row=n==3?5:n,widget=root+(root_labels[row]+1)*48;
            c.r[16].d[0]=widget;check(page::draw_native_list(c,b)==0);
            const auto sprite=page::read<std::uint32_t>(widget);
            ps2::Cpu packet{};packet.budget=100000;packet.r[28].d[0]=b.global_pointer;
            packet.r[29].d[0]=stack-2480;packet.r[31].d[0]=0x115928;
            page::write<std::uint64_t>(stack-2560+96,0x120d88);
            page::write<std::uint64_t>(stack-2560+328,0x11715c);
            const auto border_x=page::read<std::uint16_t>(sprite+10),border_y=page::read<std::uint16_t>(sprite+12);
            packet.r[4].d[0]=context;packet.r[5].d[0]=sprite+80;
            packet.r[6].d[0]=c.r[18].d[0]+16*(page::read<std::uint16_t>(widget+4)+border_x);
            packet.r[7].d[0]=c.r[17].d[0]+16*(page::read<std::uint16_t>(widget+6)+border_y);
            packet.r[8].d[0]=16*(page::read<std::uint32_t>(widget+16)-border_x-page::read<std::uint16_t>(sprite+50));
            packet.r[9].d[0]=16*(page::read<std::uint32_t>(widget+20)-border_y-page::read<std::uint16_t>(sprite+132));
            gen::unit_0005(packet,gen::entries_0005[(0x114ccc-0x114000)/4],0);
            check(packet.pc==0x115928 && screen_draws.size()==7+n);capture(20+n,screen_draws.back());
        }
        if(labels && (volume || arrows))for(unsigned row=6;row<18;++row){
            const auto index=root_arrows[row-6];
            page::write<std::uint16_t>(root+index*48+8,(row-6)/2==page::read<std::uint16_t>(owner+b.selected_offset)?0:65535);
            c.r[16].d[0]=root+index*48;check(page::draw_native_list(c,b)==0);
            const auto widget=c.r[16].w[0],sprite=page::read<std::uint32_t>(widget);
            if(page::read<std::int16_t>(widget+8)<0)continue;
            ps2::Cpu p{};p.budget=100000;p.r[29].d[0]=stack-2256;p.r[28].d[0]=b.global_pointer;
            p.r[31].d[0]=0x114a70;p.r[4].d[0]=context;p.r[5].d[0]=sprite;
            p.r[6].d[0]=c.r[18].d[0]+16*(page::read<std::int16_t>(widget+4)+page::read<std::int16_t>(sprite+16));
            p.r[7].d[0]=c.r[17].d[0]+16*(page::read<std::int16_t>(widget+6)+page::read<std::int16_t>(sprite+18));
            if(row%2){
                p.r[29].d[0]=stack-2224;p.r[31].d[0]=0x1167ec;p.r[6].d[0]=0;
                p.r[7].d[0]=179+shift+page::read<std::int16_t>(widget+4);p.r[8].d[0]=52+page::read<std::int16_t>(widget+6);
                page::write(0xa80000-22652,1u);page::write(0xa80000-22644,0u);
                page::write(0x570000-7544,0x3f800000u);page::write(0x570000-7540,0x3f800000u);
                gen::unit_0005(p,gen::entries_0005[(0x114788-0x114000)/4],0);check(p.pc==0x1167ec);
            }else{gen::unit_0005(p,gen::entries_0005[(0x1147e8-0x114000)/4],0);check(p.pc==0x114a70);}capture(row,screen_draws.back());
        }
        if(labels && volume)for(unsigned meter=0;meter<2;++meter) {
            const auto widget=root+root_meters[meter]*48;
            c.r[16].d[0]=widget;check(page::draw_native_list(c,b)==0);
            page::write(0x570000-7544,0x3f800000u);page::write(0x570000-7540,0x3f800000u);
            ps2::Cpu m{};m.budget=100000;m.r[29].d[0]=stack-2224;m.r[28].d[0]=b.global_pointer;
            m.r[21].d[0]=widget;m.r[22].d[0]=c.r[18].d[0];m.r[30].d[0]=c.r[17].d[0];m.r[23].d[0]=context;
            page::write<std::uint64_t>(stack-8,0x1167ec);
            gen::unit_0005(m,gen::entries_0005[(0x116d20-0x114000)/4],0);check(m.pc==0x1167ec);
            capture(18+meter,screen_draws[screen_draws.size()-9]);
            if(alpha) {
                auto &hit=source_targets[18+meter].bounds16;
                const auto fill=root+(root_meters[meter]+2)*48;
                const auto offset=page::read<std::uint16_t>(fill+4)-page::read<std::uint16_t>(widget+4)-
                    page::read<std::uint16_t>(page::read<std::uint32_t>(widget)+10);
                hit[0]+=offset*16;hit[2]=hit[0]+250*16;
            }
        }
        const auto before=submissions;
        c.r[16].d[0]=entry;check(page::draw_native_list(c,selected_binding)==2 && submissions==before+(labels?4u:1u));
        for(unsigned slot=0;slot<source_targets.size();++slot)if(source_targets[slot].shown) {
            const auto &target=page::pointer_draw.original[slot];
            check(target.shown && target.bounds16==source_targets[slot].bounds16);
        }
        if(host.widescreen)ps2::at1_widescreen::session().finish_frame(ps2::pc_frame+1);
        ++ps2::pc_frame;co.on_frame_submitted(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize),ps2::pc_frame);
        if (present) check(co.on_frame_presented(ps2::pc_frame,true));
        co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    };
    auto update=[&](unsigned selector_result=0){
        ps2::Cpu u{};u.budget=100000;u.r[2].d[0]=selector_result;u.r[16].d[0]=owner;u.r[29].d[0]=owner-32;
        u.r[28].d[0]=b.global_pointer;u.r[31].d[0]=b.update_continuation;
        page::write<std::uint64_t>(owner-16,b.update_caller);
        gen::unit_0073(u,gen::entries_0073[(0x2cd458-0x2cc000)/4],0);check(u.pc==b.update_caller);
    };
    constexpr unsigned settings=0xa80000-22616;
    const std::array<unsigned,6> offsets{0,1,2,4,3,5};
    check(!desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
    unsigned actions=0,positions=0;
    if (!arrows && !volume) {
        // A software renderer can show an immutable settings page long after
        // the per-frame queue has filled. Scanout displays the preceding bank.
        const auto before_lag=ps2::pc_frame;
        for (unsigned i=0;i<30;++i) draw(true,0,true,false);
        const auto visible=before_lag+6;
        transport.shown_scene(0,visible);
        check(co.on_frame_presented(visible+1,true));
        co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
        check(page::pointer_shown.frame==visible && page::pointer_surface);
        const auto rect=page::pointer_shown.original[2].bounds64;
        const auto px=(rect[0]+rect[2])*65536ll/(128*640);
        const auto py=(rect[1]+rect[3])*65536ll/(128*448);
        transport.hover_window(ps2::pc_frame,int(px),int(py),{0,0,65536,65536},1);
        update(5);
        check(page::read<std::uint16_t>(owner+b.selected_offset)==2);
        draw(true,0,true,false);
        page::PointerSnapshot retired;
        check(page::recover_pointer_source(visible+1,visible,1,retired) && retired.original[2].shown);
        for (unsigned i=6;i<18;++i) check(!retired.original[i].shown);
        page::write<std::uint16_t>(owner+b.selected_offset,1);
        draw(true,0,true,false);
        check(!page::recover_pointer_source(visible+1,visible,1,retired));
        transport.reset_scene_timeline(0);
        for(bool wide:{false,true}) {
        host.widescreen=wide;page::host_publish(host);transport.publish_environment({true,true,wide,wide?2u:1u});
        co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
        for(unsigned row=0;row<6;++row)for(int step:{-1,0,1})for(unsigned edge:{0u,1u,2u}){
            std::memset(ps2::g_ram+b.input,0,40);
            const unsigned value=row<3?edge%2:row<5?(edge==2?100:edge):edge;
            page::write<std::uint8_t>(settings+offsets[row],std::uint8_t(value));
            page::write<std::uint16_t>(owner+b.selected_offset,std::uint16_t(row));
            page::write(b.input+8,step<0?128u:step>0?32u:0u);
            const auto f0=gen::feedback;update();const auto expected=page::read<std::uint8_t>(settings+offsets[row]);
            const auto feedback=gen::feedback-f0;
            page::write<std::uint8_t>(settings+offsets[row],std::uint8_t(value));page::write(b.input+8,0u);
            page::write<std::uint16_t>(owner+b.selected_offset,std::uint16_t((row+1)%6));
            draw();check(desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
            // Hit the value itself with the arrows still on a different row.
            const unsigned target=row<3?20+row:row==5?23:row;
            const auto &r=page::pointer_shown.original[target].bounds64;
            const int x=int(std::int64_t(r[0]+r[2])*65536/(128*640));
            const int y=int(std::int64_t(r[1]+r[3])*65536/(128*448));
            // Also exercise a direct click while the previous row still owns the arrows.
            if(!step && edge!=1){
                transport.hover_window(ps2::pc_frame,x,y,{0,0,65536,65536},transport.environment().viewport_revision);
                const auto before_hover=gen::feedback;
                update();
                check(page::read<std::uint16_t>(owner+b.selected_offset)==row);
                check(page::read<std::uint8_t>(settings+offsets[row])==value && gen::feedback==before_hover);
                draw();
            }
            if(step)check(transport.wheel(ps2::pc_frame,x,y,step).owned);
            else check(transport.click(ps2::pc_frame,x,y,false).owned);
            const auto f1=gen::feedback;update();
            check(page::read<std::uint16_t>(owner+b.selected_offset)==row);
            check(page::read<std::uint8_t>(settings+offsets[row])==expected);check(gen::feedback-f1==feedback);
            check(desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
            update();check(page::read<std::uint8_t>(settings+offsets[row])==expected);++actions;
        }
        }
    } else {
        for(bool wide:{false,true}) {
            host.widescreen=wide;page::host_publish(host);transport.publish_environment({true,true,wide,wide?2u:1u});
            co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
            for(unsigned row=0;row<6;++row)for(int step:{-1,1})for(unsigned edge:{0u,1u,2u}) {
                std::memset(ps2::g_ram+b.input,0,40);
                const unsigned value=row<3?edge%2:row<5?(edge==2?100:edge):edge;
                page::write<std::uint8_t>(settings+offsets[row],std::uint8_t(value));
                page::write<std::uint16_t>(owner+b.selected_offset,std::uint16_t(row));
                page::write(b.input+8,step<0?128u:32u);const auto f0=gen::feedback;
                update();const auto expected=page::read<std::uint8_t>(settings+offsets[row]);const auto feedback=gen::feedback-f0;
                page::write<std::uint8_t>(settings+offsets[row],std::uint8_t(value));page::write(b.input+8,0u);
                draw();const auto target=6+2*row+(step>0);const auto &r=page::pointer_shown.original[target].bounds64;
                check(page::pointer_shown.original[target].shown);
                for(unsigned i=6;i<18;++i)check(page::pointer_shown.original[i].shown==((i-6)/2==row));
                const int x=int(std::int64_t(r[0]+r[2])*65536/(128*640)),y=int(std::int64_t(r[1]+r[3])*65536/(128*448));
                check(transport.click(ps2::pc_frame,x,y,false).owned);const auto f1=gen::feedback;update();
                check(page::read<std::uint8_t>(settings+offsets[row])==expected && gen::feedback-f1==feedback);
                update();check(page::read<std::uint8_t>(settings+offsets[row])==expected);++actions;
            }
        }
        if(volume) {
            for(bool wide:{false,true})for(unsigned meter=0;meter<2;++meter)for(unsigned value:{0u,1u,37u,50u,99u,100u}) {
                host.widescreen=wide;page::host_publish(host);transport.publish_environment({true,true,wide,wide?4u:3u});
                co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
                const auto offset=offsets[3+meter];
                // Expected state/feedback from the actual original one-step pad path.
                page::write<std::uint16_t>(owner+b.selected_offset,3+meter);
                page::write<std::uint8_t>(settings+offset,value?value-1:1);
                page::write(b.input+8,value?32u:128u);const auto original_feedback=gen::feedback;
                update();check(page::read<std::uint8_t>(settings+offset)==value);
                const auto feedback_count=gen::feedback-original_feedback;page::write(b.input+8,0u);
                page::write<std::uint16_t>(owner+b.selected_offset,5);
                page::write<std::uint8_t>(settings+offset,51);draw();
                const auto r=page::pointer_shown.original[18+meter].bounds64;
                const int y=int(std::int64_t(r[1]+r[3])*65536/(128*448));
                const auto px=[&](unsigned percent){return int((std::int64_t(r[0])*100+std::int64_t(r[2]-r[0])*percent)*65536/(100*640*64));};
                // Start within the middle; held motion, not another button DOWN, sets requested value.
                check(transport.click(ps2::pc_frame,px(50),y,false).owned);update();
                check(page::read<std::uint8_t>(settings+offset)==50);
                draw();check(transport.drag(ps2::pc_frame,px(value),y,true).owned);const auto feedback=gen::feedback;
                update();check(page::read<std::uint8_t>(settings+offset)==value);check(gen::feedback==feedback+feedback_count);
                update();check(page::read<std::uint8_t>(settings+offset)==value);check(!transport.drag(ps2::pc_frame,px(1),y).owned);
                ++positions;
            }
            // Capture keeps the source target across rows; clamp at viewport extremes.
            draw();{
                const auto r=page::pointer_shown.original[18].bounds64;
                const int x=int(std::int64_t(r[0]+r[2])*65536/(128*640)),y=int(std::int64_t(r[1]+r[3])*65536/(128*448));
                const auto other=page::read<std::uint8_t>(settings+3);
                check(transport.click(ps2::pc_frame,x,y,false).owned);update();draw();
                check(transport.drag(ps2::pc_frame,65535,y+7000).owned);update();check(page::read<std::uint8_t>(settings+4)==100);check(page::read<std::uint8_t>(settings+3)==other);
                draw();check(transport.drag(ps2::pc_frame,0,y).owned);update();check(page::read<std::uint8_t>(settings+4)==0);
                draw();check(transport.drag(ps2::pc_frame,x,y).owned);
                page::write(entry,entry+4);
                update();check(page::read<std::uint8_t>(settings+4)==0);page::write(entry,entry);
                draw();check(!transport.drag(ps2::pc_frame,x,y).owned);update();check(page::read<std::uint8_t>(settings+4)==0);
                check(transport.click(ps2::pc_frame,x,y,false).owned);update();draw();
                check(transport.drag(ps2::pc_frame,0,y).owned);page::write(b.input+8,32u);update();
                check(page::read<std::uint8_t>(settings+4)==51);page::write(b.input+8,0u);draw();
                check(!transport.drag(ps2::pc_frame,x,y).owned); // native keyboard/pad wins and cancels capture
                check(transport.click(ps2::pc_frame,x,y,false).owned);update();
                // Release between take and new ACK must be retained rather than lost.
                check(transport.drag(ps2::pc_frame,0,y,true).owned);draw();update();check(page::read<std::uint8_t>(settings+4)==0);
            }
        }
        // A visible arrow becoming hidden after ACK invalidates its queued click.
        // Restoring visibility must not resurrect the old input.
        draw();
        {
            const auto row=page::read<std::uint16_t>(owner+b.selected_offset);
            const auto slot=6+2*row+1;
            const auto &r=page::pointer_shown.original[slot].bounds64;
            const int x=int(std::int64_t(r[0]+r[2])*65536/(128*640)),y=int(std::int64_t(r[1]+r[3])*65536/(128*448));
            check(transport.click(ps2::pc_frame,x,y,false).owned);
            const auto address=owner+b.selected_offset;
            const auto before=page::read<std::uint8_t>(settings+offsets[row]);
            page::write<std::uint16_t>(address,(row+1)%6);update();
            check(page::read<std::uint8_t>(settings+offsets[row])==before);
            page::write<std::uint16_t>(address,row);update();
            check(page::read<std::uint8_t>(settings+offsets[row])==before);
        }
    }
    draw(false);for(const auto &t:page::pointer_shown.original)check(!t.shown);
    draw(true,0,false);for(const auto &t:page::pointer_shown.original)check(!t.shown);
    // Losing the owned marker after ACK consumes the queued input. Restoring
    // ownership does not replay an action from the earlier picture.
    draw();const auto original=page::pointer_shown.original[0];
    const auto x=int(std::int64_t(original.bounds64[0]+original.bounds64[2])*65536/(128*640));
    const auto y=int(std::int64_t(original.bounds64[1]+original.bounds64[3])*65536/(128*448));
    check(transport.wheel(ps2::pc_frame,x,y,1).owned);
    page::write(entry,entry+4);
    const auto before=page::read<std::uint8_t>(settings);update();check(page::read<std::uint8_t>(settings)==before);
    page::write(entry,entry);update();check(page::read<std::uint8_t>(settings)==before);
    // Draw/hit rectangles can remain identical while a visible setting
    // changes. The captured values still define that picture's action scope.
    for(unsigned setting=0;setting<6;++setting) {
        draw();check(transport.wheel(ps2::pc_frame,x,y,1).owned);
        const auto saved=page::read<std::uint8_t>(settings+setting);
        page::write<std::uint8_t>(settings+setting,(saved+1)%(setting<3?2:setting==5?3:101));
        const auto changed=page::read<std::uint8_t>(settings);
        update();check(page::read<std::uint8_t>(settings)==changed);
        page::write<std::uint8_t>(settings+setting,saved);update();
        check(page::read<std::uint8_t>(settings)==before);
    }
    draw(true,7);check(page::pointer_shown.original[0].bounds16[0]==original.bounds16[0]+7*16);
    // Consuming a pointer image does not pulse a held keyboard navigation lease.
    page::pointer_revoke();transport.clear();
    for(unsigned tick=0;tick<120;++tick){++ps2::pc_frame;update();
        co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
        check(desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));}
    // UI-thread revoke while EE is paused must not be resurrected by renew.
    desktop_input::keyboard_navigation().revoke();update();
    check(!desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
    draw();check(desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
#ifdef AT1_SYSTEM_KEYBOARD_SDL
    // Real SDL event owner -> actual remapped held mask -> original 2CD458
    // settings handler. The fixture supplies the pressed-input edge; original
    // global repeat synthesis is not substituted or claimed by this test.
    check(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("NO GAME keyboard source",0,0,640,448,SDL_WINDOW_HIDDEN);check(window);
    desktop_input::State desktop;desktop.bind(window);desktop.set_focus(true);
    host.widescreen=false;page::host_publish(host);desktop.publish_environment(false, true);
    co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    auto keys=keymap::defaults();std::vector<int> changed;std::string message;
    check(keymap::assign_input(keys,keymap::LeftLeft,SDL_SCANCODE_H,changed,message));
    check(keymap::assign_input(keys,keymap::LeftRight,SDL_SCANCODE_L,changed,message));
    unsigned keyboard_actions=0;
    for(unsigned row=0;row<6;++row)for(int step:{-1,1}) {
        const unsigned initial=row<3?0:row<5?50:1;
        std::memset(ps2::g_ram+b.input,0,40);page::write<std::uint16_t>(owner+b.selected_offset,row);
        page::write<std::uint8_t>(settings+offsets[row],initial);
        page::write(b.input+8,step<0?128u:32u);update();
        const auto expected=page::read<std::uint8_t>(settings+offsets[row]);
        page::write<std::uint8_t>(settings+offsets[row],initial);page::write(b.input+8,0u);
        draw();check(desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
        SDL_Event key{};key.type=SDL_KEYDOWN;key.key.windowID=SDL_GetWindowID(window);
        key.key.keysym.scancode=step<0?SDL_SCANCODE_H:SDL_SCANCODE_L;
        desktop.handle(key,true,false,ps2::pc_frame);
        const auto mask=at1_host_input::menu_keyboard_buttons(desktop_input::resolve_actions(keys,desktop.sample(ps2::pc_frame)));
        check((mask&(128u|32u))==(step<0?128u:32u));
        page::write(b.input+8,std::uint32_t(mask));update();
        check(page::read<std::uint8_t>(settings+offsets[row])==expected);++keyboard_actions;
        key.type=SDL_KEYUP;desktop.handle(key,true,false,ps2::pc_frame);
        desktop.sample(ps2::pc_frame+1);page::write(b.input+8,0u);
    }
    desktop.suppress();
    SDL_DestroyWindow(window);SDL_Quit();
    desktop_input::keyboard_navigation().revoke();
    std::cout<<"SDL remapped H/L -> original System handlers actions="<<keyboard_actions<<"\n";
#endif
    co.cancel();check(!desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
    update();check(!desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
    // Exercise both original sprite leaves against the actual child widget
    // descriptors. Aspect projection scales the full glyph with the original UVs.
    if(arrows) {
        host.section=page::Section::display;
        host.fullscreen=false;
        const auto compare_native=[&](ps2::Cpu &cpu,const at1::pc_settings::ChromeSprite &sprite,
                                      const ps2::screen_source::Draw &reference) {
            screen_draws.clear();page::submit_chrome(cpu,std::span(&sprite,1));
            check(screen_draws.size()==2 && screen_draws.back().material_only);
            const auto &native=screen_draws.front();
            check(native.texture.image==reference.texture.image && native.texture.palette==reference.texture.palette);
            for(unsigned endpoint=0;endpoint<2;++endpoint) {
                const auto &a=native.vertices[endpoint],&e=reference.vertices[endpoint];
                check(a.x==e.x && a.y==e.y && a.z==e.z && a.u==e.u && a.v==e.v && a.rgba==e.rgba && a.q==e.q);
            }
            check(native.material.contexts[0].blend_value==(ps2::ld32(sprite.additive?0x94b1ec:0x94b1e4)|(128ull<<32)));
            check(screen_draws.back().material.contexts[0].blend_value==(ps2::ld32(0x94b1e4)|(128ull<<32)));
        };
        std::array<std::array<unsigned,4>,2> classic_uv{};
        for(bool wide:{false,true})for(unsigned right:{0u,1u}) {
            host.widescreen=wide;
            const auto shape=page::child_arrow(page::child_plate(0,wide),right,wide);
            const auto s=page::read<std::uint32_t>(root+root_arrows[right]*48);
            page::write(context,ps2::kScratchpadBase);page::write(context+48,0u);
            page::write<std::uint64_t>(0xa80000-22664,0x80808080);
            const auto x=179+shape.x,y=52+shape.y;
            ps2::Cpu p{};p.budget=100000;p.r[29].d[0]=stack;p.r[28].d[0]=b.global_pointer;
            p.r[31].d[0]=0x180000;p.r[4].d[0]=context;p.r[5].d[0]=s;
            p.r[6].d[0]=0;
            p.r[7].d[0]=right?x:(1728+x)*16;
            p.r[8].d[0]=right?y:(1824+y)*16;
            screen_draws.clear();
            gen::unit_0005(p,gen::entries_0005[((right?0x114788:0x114a28)-0x114000)/4],0);
            check(p.pc==0x180000 && screen_draws.size()==1 && screen_draws[0].count==2);
            const auto &v0=screen_draws[0].vertices[0], &v1=screen_draws[0].vertices[1];
            const auto uv=std::array{v0.u,v0.v,v1.u,v1.v};
            check(v0.x==unsigned(1728+x)*16 && v1.x==unsigned(1728+x+16)*16);
            const auto edge0=page::presented_x24(24*(int(v0.x)/16-1728),wide);
            const auto edge1=page::presented_x24(24*(int(v1.x)/16-1728),wide);
            check(edge1-edge0==(wide?12:16)*page::pointer_units);
            check(v0.y==unsigned(1824+y)*16 && v1.y==unsigned(1824+y+20)*16);
            if(wide)check(uv==classic_uv[right]);else classic_uv[right]=uv;
            // The new native page bypasses both guest widget and sprite
            // consumers. Compare its final vertices/UVs with this real leaf.
            const auto reference=screen_draws.front();
            at1::pc_settings::ChromeSprite direct{b.pc_skin[at1::pc_settings::arrow_art],
                {(1728+x)*16,(1824+y)*16,16*16,20*16},
                right?at1::pc_settings::SpriteMode::mirrored:at1::pc_settings::SpriteMode::ordinary,true};
            compare_native(p,direct,reference);
        }
        // Every immutable skin cell must reach the same final source pixels,
        // palette, depth and UV edges as the original ordinary/stretched leaves.
        for(const auto &sprite:b.pc_skin)for(bool stretched:{false,true}) {
            constexpr unsigned address=0x1710000;
            std::memcpy(ps2::g_ram+address,&sprite,sizeof sprite);
            const auto descriptor=ps2::at1_texture_manager::indexed_descriptor(unsigned(sprite.texture));
            page::write<std::uint16_t>(descriptor+8,0x13);page::write<std::uint16_t>(descriptor+10,0);
            page::write<std::uint16_t>(descriptor+16,8);
            page::write<std::uint64_t>(descriptor+32,0x1001ull|(0x13ull<<20));
            page::write<std::uint16_t>(descriptor+304,7);page::write<std::uint16_t>(descriptor+306,7);
            native_image_fixture::publish(descriptor,0);
            native_image_fixture::publish(descriptor,1,unsigned(sprite.flags&255));
            native_image_fixture::publish(descriptor,1,7);
            const at1::pc_settings::ChromeSprite direct{sprite,{1800*16,1900*16,
                (stretched?317:sprite.width)*16,(stretched?31:sprite.height)*16},
                stretched?at1::pc_settings::SpriteMode::stretched:at1::pc_settings::SpriteMode::ordinary,
                bool(sprite.flags&256)};
            ps2::Cpu p{};p.budget=100000;p.r[29].d[0]=stack;p.r[28].d[0]=b.global_pointer;
            p.r[31].d[0]=0x180000;p.r[4].d[0]=context;p.r[5].d[0]=address;
            p.r[6].d[0]=direct.fixed16.x;p.r[7].d[0]=direct.fixed16.y;
            p.r[8].d[0]=direct.fixed16.width;p.r[9].d[0]=direct.fixed16.height;
            screen_draws.clear();
            gen::unit_0005(p,gen::entries_0005[((stretched?0x114ccc:0x1147e8)-0x114000)/4],0);
            check(p.pc==0x180000 && screen_draws.size()==1);
            const auto reference=screen_draws.front();
            // Restart palette selection from the same inherited bank.
            page::write<std::uint16_t>(descriptor+304,7);page::write<std::uint16_t>(descriptor+306,7);
            compare_native(p,direct,reference);
        }
    }
    std::cout<<"PASS native System sprite draw -> presentation ACK -> label/wheel -> original six handlers; actions="<<actions<<" positions="<<positions<<" checks="<<checks<<"; NO GAME\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

