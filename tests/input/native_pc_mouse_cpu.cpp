// Actual native PC-page producer, with controlled admitted RAM/font/sink.
// No generated AOT, GDI, game or GPU is exercised by this component fixture.
#include "../../native/at1_system_menu.cpp"
#include <iostream>
#include "../../native/at1_desktop_pointer.cpp"
#include <thread>
#include <tuple>
#include <source_location>
#ifdef AT1_PC_WHEEL_SDL
#include "desktop_input.hpp"
#endif

namespace ps2 {
std::uint64_t pc_frame=10;
std::uint64_t frame_count(){return pc_frame;}
std::uint64_t frames_run(){return pc_frame;}
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("slow load");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("slow load");}
std::uint8_t g_ram[kRamSize] = {}, g_spr[kScratchpadSize] = {};
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("unexpected slow store"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("unexpected slow store"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected slow store"); }
void slow_st64(std::uint32_t, std::uint64_t) { throw std::runtime_error("unexpected slow store"); }
}
namespace {
unsigned checks = 0, submissions = 0;
bool accept = true;
at1::native_ui::Canvas captured;
void check(bool ok, const std::source_location where=std::source_location::current()) { ++checks; if (!ok) throw std::runtime_error("PC mouse check " + std::to_string(checks)+" line "+std::to_string(where.line())); }
bool raster(char32_t scalar, at1::native_ui::Glyph &glyph) {
    glyph.advance = 12;
    glyph.alpha4[0] = std::uint8_t(scalar);
    glyph.alpha4[12] = std::uint8_t(scalar >> 8);
    // Column 2 exists in the actual 24px glyph ABI but is skipped by the
    // old floor(x*24/14) sampling. A 28px target must retain it.
    if (scalar != U' ') for (unsigned y = 0; y < 24; ++y) glyph.alpha4[y * 12 + 1] = 15;
    return true;
}
bool submit(at1::native_ui::Canvas canvas) {
    ++submissions; captured = canvas; return accept;
}
}
int main() {
  try {
    namespace page = ps2::at1_system_menu;
    namespace ui = at1::native_ui;
    constexpr int pu=page::pointer_units;
    constexpr unsigned owner = 0x10000, sp = 0x20000, context = 0x21000;
    page::PageBinding b{};
    b.owner_bytes = 1600; b.wrapper_return_offset = 24; b.wrapper_caller = 0x1230;
    b.global_pointer = 0x30000; b.native_list_caller = 0x4560;
    b.fade = 0x31000;
    b.pc_origin_x=179;
    constexpr unsigned arrow_art=0x33000;
    ps2::store(b.pc_chrome.data()+3*48,arrow_art);
    ps2::store(b.pc_chrome.data()+4*48,arrow_art);
    ps2::st16(arrow_art+10,16);ps2::st16(arrow_art+12,20);
    b.selected_offset=1100;b.input=0x32000;b.update_caller=0xabcd;b.update_continuation=0xdef0;
    const unsigned h = owner + b.owner_bytes, list = h + page::child_text_offset;
    page::write(h, page::magic); page::write(h + 4, owner);
    page::write(h + 8, h + page::extra_bytes); page::write(h + 12, 2u);
    page::write(h + 16, page::view().epoch);
    page::write<std::uint64_t>(h+40,b.wrapper_caller); // admitted in-game origin
    page::write<std::uint64_t>(owner + b.wrapper_return_offset, b.wrapper_caller);
    page::write(owner, h+page::child_offset); page::write<std::uint64_t>(sp + 32, b.native_list_caller);
    page::write(context, ps2::kScratchpadBase); page::write(context + 4, ps2::kScratchpadBase + 0x2000);
    page::write<std::uint8_t>(b.fade, 128);
    const auto source_page=at1::pc_settings::build({.width=1920,.height=1080},0);
    std::array<std::string,9> lines;
    lines[0]="PC SETTINGS";std::copy(source_page.rows.begin(),source_page.rows.end(),lines.begin()+1);
    lines[8]=source_page.note;
    page::create_child(h,b);
    for (unsigned i = 0; i < 9; ++i) page::string(h, i, lines[i]);
    ps2::Cpu c{}; c.budget = 1000;
    c.r[16].d[0] = list; c.r[19].d[0] = context; c.r[29].d[0] = sp; c.r[28].d[0] = b.global_pointer;
    c.r[18].sd[0] = (1728 + 179) * 16; c.r[17].sd[0] = (1824 + 52) * 16;
    page::HostView host;host.available=true;host.width=1920;host.height=1080;page::host_publish(host);
    auto &transport=desktop_input::pointer_bridge();
    transport.publish_environment({true,true,false,1});
    auto &co=ps2::at1_desktop_pointer::session();
    check(co.bind_cold_boot("2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15"));
    co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    ui::install(submit,raster);
    auto draw=[&]{check(page::draw_native_list(c,b)==2);};
    const auto edits=at1::pc_settings_text::Catalog::parse(
        "AT1-PC-SETTINGS-LANG 1\nsettings.title = Lab options\n",
        at1::pc_settings::text_fields);
    check(edits && !edits->empty());
    page::host_set_pc_settings_text(*edits, +[](char32_t scalar, ui::Glyph &glyph) {
        if(scalar<32 || scalar>=127)return false;
        glyph.advance=12;
        glyph.alpha4[0]=0xff; // distinguish the optional bitmap at the synthetic sink
        return true;
    });
    const auto title_address=h+page::strings_offset;
    const std::vector title_before(ps2::g_ram+title_address, ps2::g_ram+title_address+61);
    draw();
    check(captured.glyphs.front().glyph.alpha4[0]=='L'); // localized title from the prepared face
    check(std::equal(title_before.begin(),title_before.end(),ps2::g_ram+title_address));
    page::host_set_pc_settings_text({}, nullptr);
    auto seal=[&](bool success=true){
        ++ps2::pc_frame;
        co.on_frame_submitted(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize),ps2::pc_frame);
        bool ack=false;std::thread render([&]{ack=co.on_frame_presented(ps2::pc_frame,success);});render.join();check(ack);
        co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    };
    auto click=[&](unsigned row,bool right=false){
        const auto &r=page::pointer_shown.bounds[row];
        const int x=int((std::int64_t(r[0]+r[2])*65536)/(2*pu*640));
        const int y=int((std::int64_t(r[1]+r[3])*65536)/(2*pu*448));
        const auto result=transport.click(ps2::pc_frame,x,y,right);check(result.owned&&!result.buttons);
    };
    auto update=[&]{
        ps2::Cpu u{};u.r[16].w[0]=owner;u.r[29].w[0]=owner-32;u.r[31].w[0]=b.update_continuation;u.r[28].w[0]=b.global_pointer;
        page::write<std::uint64_t>(owner-16,b.update_caller);
        check(page::update_page(u,b));check(u.r[2].d[0]==0);
    };
    const auto write_page=[&]{
        const auto model=at1::pc_settings::build(host,0);
        for(unsigned i=0;i<model.rows.size();++i)page::string(h,i+1,model.rows[i].c_str());
    };
    draw();check(!transport.click(10,20000,20000,false).owned); // draw is not presentation
    seal();check(co.owner()==ps2::at1_desktop_pointer::Owner::pc_page);
    ps2::at1_input_prompts::accepted_input(ps2::at1_input_prompts::Device::playstation);
    click(0);click(0);update();page::HostRequest request;
    check(ps2::at1_input_prompts::snapshot().device==ps2::at1_input_prompts::Device::keyboard_mouse);
    check(page::host_take(request)&&request.command==page::Command::resolution&&request.step==1);
    update();page::HostRequest duplicate;check(!page::host_take(duplicate));
    check(page::host_complete(request,host,true));update();
    // A displayed desktop size is readable but not adjustable. A wheel
    // action must not move selection to it; a click may focus its help.
    host.fullscreen=true;host.desktop_width=2560;host.desktop_height=1440;
    page::host_publish(host);check(!page::pointer_live());write_page();
    page::write<std::uint16_t>(owner+b.selected_offset,1);draw();seal();
    const auto desktop_row=page::pointer_shown.bounds[0];
    const int dx=int(std::int64_t(desktop_row[0]+desktop_row[2])*65536/(2*pu*640));
    const int dy=int(std::int64_t(desktop_row[1]+desktop_row[3])*65536/(2*pu*448));
    check(transport.wheel(ps2::pc_frame,dx,dy,-1).owned);update();
    check(!page::host_take(request) && page::read<std::uint16_t>(owner+b.selected_offset)==1);
    draw();seal();click(0);update();
    check(!page::host_take(request) && page::read<std::uint16_t>(owner+b.selected_offset)==0);
    host.fullscreen=false;page::host_publish(host);check(!page::pointer_live());write_page();
    for(auto [row,command]:std::array<std::pair<unsigned,page::Command>,3>{{{1,page::Command::fullscreen},{3,page::Command::display},{4,page::Command::audio}}}){
        draw();seal();click(row);update();check(page::host_take(request)&&request.command==command);
        check(page::host_complete(request,host,true));update();
    }
    // A semantic view change invalidates the old shown surface, even before
    // another draw; the pending reply cannot replay its preceding mouse click.
    draw();seal();click(3);update();check(page::host_take(request)&&request.command==page::Command::display);
    host.advanced=true;host.audio=true;page::host_publish(host);check(!page::pointer_live());
    check(page::host_complete(request,host,true));update();
    check(page::read<std::uint16_t>(owner+b.selected_offset)==0);
    check(!desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
    write_page();
    for(auto [row,command]:std::array<std::pair<unsigned,page::Command>,3>{{{0,page::Command::aspect},{1,page::Command::render_percent},{3,page::Command::language}}}) {
        draw();seal();click(row);update();check(page::host_take(request)&&request.command==command&&request.step==1);
        check(page::host_complete(request,host,true));update();
    }
    draw();seal();click(2);update();check(page::host_take(request)&&request.command==page::Command::advanced);
    host.audio=false;page::host_publish(host);check(!page::pointer_live());
    check(page::host_complete(request,host,true));update();
    write_page();
    for(auto [row,command]:std::array<std::pair<unsigned,page::Command>,4>{{{0,page::Command::cursor},{1,page::Command::interpolation_hz},{2,page::Command::present_mode},{3,page::Command::frame_latency}}}){
        draw();seal();click(row);update();check(page::host_take(request)&&request.command==command);
        check(page::host_complete(request,host,true));update();
    }
    draw();seal();click(6);update();check(page::host_take(request)&&request.command==page::Command::display);
    host.audio=true;page::host_publish(host);check(!page::pointer_live());
    check(page::host_complete(request,host,true));update();write_page();
    draw();seal();click(6);update();check(page::host_take(request)&&request.command==page::Command::basic);
    host.advanced=false;host.audio=false;page::host_publish(host);check(!page::pointer_live());
    check(page::host_complete(request,host,true));update();check(page::read<std::uint16_t>(owner+b.selected_offset)==0);
    write_page();
    // Wall textures belong to Content packs, not Advanced display.
    draw();seal();click(3);update();check(page::host_take(request)&&request.command==page::Command::display);
    host.advanced=true;host.audio=true;host.packs_available=true;
    check(page::host_complete(request,host,true));update();write_page();
    draw();seal();click(4);update();check(page::host_take(request)&&request.command==page::Command::packs);
    host.packs=true;
    check(page::host_complete(request,host,true));update();write_page();
    draw();seal();
    host.walls_available=true;page::host_publish(host);check(!page::pointer_live());
    write_page();
    draw();seal();click(4);update();
    check(page::host_take(request)&&request.command==page::Command::wall_textures);
    check(page::host_complete(request,host,true));update();
    draw();seal();
    const auto &wall_row=page::pointer_shown.bounds[4];
    const int wx=int(std::int64_t(wall_row[0]+wall_row[2])*65536/(2*pu*640));
    const int wy=int(std::int64_t(wall_row[1]+wall_row[3])*65536/(2*pu*448));
    check(transport.wheel(ps2::pc_frame,wx,wy,-1).owned);update();
    check(page::host_take(request)&&request.command==page::Command::wall_textures&&request.step==-1);
    check(page::host_complete(request,host,true));update();
    draw();seal();click(6);update();check(page::host_take(request)&&request.command==page::Command::packs_back);
    host.packs=false;
    check(page::host_complete(request,host,true));update();write_page();
    draw();seal();click(6);update();check(page::host_take(request)&&request.command==page::Command::basic);
    host.advanced=false;host.audio=false;page::host_publish(host);check(!page::pointer_live());
    check(page::host_complete(request,host,true));update();check(page::read<std::uint16_t>(owner+b.selected_offset)==0);
    for(unsigned i=0;i<9;++i)page::string(h,i,lines[i]);
    // Audio is a third semantic view, with its own stale-surface/keyboard lease.
    draw();seal();click(4);update();check(page::host_take(request)&&request.command==page::Command::audio);
    host.audio=true;page::host_publish(host);check(!page::pointer_live());
    check(page::host_complete(request,host,true));update();check(page::read<std::uint16_t>(owner+b.selected_offset)==0);
    check(!desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
    const char* audio[]{"  Basic settings","  Audio: Direct","  Background: Mute","  Output (restart): Named","  More audio settings"};
    for(unsigned i=0;i<5;++i)page::string(h,i+1,audio[i]);
    for(auto [row,command]:std::array<std::pair<unsigned,page::Command>,3>{{{1,page::Command::audio_mode},{2,page::Command::background_audio},{3,page::Command::audio_output}}}){
        draw();seal();click(row);update();check(page::host_take(request)&&request.command==command);
        check(page::host_complete(request,host,true));update();
    }
    const std::array editable{page::Command::audio_mode,page::Command::background_audio,page::Command::audio_output};
    for(unsigned row=0;row<7;++row)for(int step:{-1,1}){
        draw();seal();const auto &r=page::pointer_shown.bounds[row];
        const int x=int(std::int64_t(r[0]+r[2])*65536/(2*pu*640)),y=int(std::int64_t(r[1]+r[3])*65536/(2*pu*448));
        check(transport.wheel(ps2::pc_frame,x,y,step).owned);update();
        const bool changed=page::host_take(request);check(changed==(row>0&&row<4));
        if(changed){
            check(request.command==editable[row-1]&&request.step==step);
            check(page::host_complete(request,host,true));update();
        }
    }
    const auto write_audio_page=[&]{
        const auto model=at1::pc_settings::build(host,0);
        for(unsigned i=0;i<5;++i)page::string(h,i+1,model.rows[i].c_str());
    };
    draw();seal();click(4);update();
    check(page::host_take(request)&&request.command==page::Command::audio_levels);
    host.audio_levels=true;page::host_publish(host);check(!page::pointer_live());
    check(page::host_complete(request,host,true));update();write_audio_page();
    check(page::read<std::uint16_t>(owner+b.selected_offset)==0);
    draw();seal();click(0);update();
    check(page::host_take(request)&&request.command==page::Command::audio_buffer);
    check(page::host_complete(request,host,true));update();
    draw();seal();
    host.soundtrack_available=true;page::host_publish(host);check(!page::pointer_live());
    write_audio_page();draw();seal();click(1);update();
    check(page::host_take(request)&&request.command==page::Command::soundtrack);
    check(page::host_complete(request,host,true));update();
    draw();seal();
    const auto &soundtrack_row=page::pointer_shown.bounds[1];
    const int sx=int(std::int64_t(soundtrack_row[0]+soundtrack_row[2])*65536/(2*pu*640));
    const int sy=int(std::int64_t(soundtrack_row[1]+soundtrack_row[3])*65536/(2*pu*448));
    check(transport.wheel(ps2::pc_frame,sx,sy,-1).owned);update();
    check(page::host_take(request)&&request.command==page::Command::soundtrack&&request.step==-1);
    check(page::host_complete(request,host,true));update();
    draw();seal();click(4);update();
    check(page::host_take(request)&&request.command==page::Command::audio);
    host.audio_levels=false;page::host_publish(host);check(!page::pointer_live());
    check(page::host_complete(request,host,true));update();write_audio_page();
    draw();seal();click(4);update();
    check(page::host_take(request)&&request.command==page::Command::audio_levels);
    host.audio_levels=true;host.soundtrack_available=false;
    check(page::host_complete(request,host,true));update();write_audio_page();
    draw();seal();click(1);update();check(page::host_take(request)&&request.command==page::Command::basic);
    host.audio=false;host.audio_levels=false;page::host_publish(host);check(!page::pointer_live());
    check(page::host_complete(request,host,true));update();check(page::read<std::uint16_t>(owner+b.selected_offset)==0);
    for(unsigned i=0;i<9;++i)page::string(h,i,lines[i]);
    // Real Apply and Back follow the same native host transaction, not raw pad RAM.
    draw();seal();click(5);update();check(page::host_take(request)&&request.command==page::Command::apply);
    check(page::host_complete(request,host,true));update();
    // Wheel steps use the same displayed settings row, never Apply or Back.
    for(unsigned row=0;row<7;++row)for(int step:{-1,1}){
        draw();seal();const auto &r=page::pointer_shown.bounds[row];
        const int x=int(std::int64_t(r[0]+r[2])*65536/(2*pu*640));
        const int y=int(std::int64_t(r[1]+r[3])*65536/(2*pu*448));
        check(transport.wheel(ps2::pc_frame,x,y,step).owned);
        check(transport.wheel(ps2::pc_frame,x,y,step).owned); // queue duplicate, consume one
        update();const bool changed=page::host_take(request);check(changed==(row<3));
        if(changed){check(request.step==step);check(page::host_complete(request,host,true));update();}
        update();check(!page::host_take(request));
    }
#ifdef AT1_PC_WHEEL_SDL
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");check(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("PC wheel test, no game",0,0,1280,896,0);check(window!=nullptr);
    desktop_input::State state;state.bind(window);state.set_focus(true);
    for(auto convention:{SDL_MOUSEWHEEL_NORMAL,SDL_MOUSEWHEEL_FLIPPED})for(int sign:{-1,1}){
        state.publish_environment(false, true);
        co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
        draw();seal();const auto &r=page::pointer_shown.bounds[0];
        SDL_Event e{};e.type=SDL_MOUSEWHEEL;e.wheel.windowID=SDL_GetWindowID(window);
        e.wheel.mouseX=(r[0]+r[2])/pu;e.wheel.mouseY=(r[1]+r[3])/pu;
        e.wheel.y=sign;e.wheel.direction=convention;
        state.handle(e,true,false,ps2::pc_frame);state.handle(e,true,false,ps2::pc_frame);
        const auto sample=state.sample(ps2::pc_frame);
        check(!sample.test(keymap::kWheelUp) && !sample.test(keymap::kWheelDown));
        update();check(page::host_take(request)&&request.command==page::Command::resolution);
        check(request.step==(convention==SDL_MOUSEWHEEL_FLIPPED?-sign:sign));
        check(page::host_complete(request,host,true));update();update();check(!page::host_take(request));
    }
    // No native owner: existing user wheel bindings remain intact.
    transport.clear();SDL_Event fallback{};fallback.type=SDL_MOUSEWHEEL;
    fallback.wheel.windowID=SDL_GetWindowID(window);fallback.wheel.mouseX=500;fallback.wheel.mouseY=300;
    fallback.wheel.y=1;state.handle(fallback,true,false,ps2::pc_frame);
    check(state.sample(ps2::pc_frame).test(keymap::kWheelUp));
    SDL_DestroyWindow(window);SDL_Quit();
#endif
    // A failed replacement leaves the displayed page and its action usable.
    // Source changes are checked separately below, before any guest action.
    draw();seal();
    draw();seal(false);
    click(0);update();
    check(page::host_take(request)&&request.command==page::Command::resolution);
    check(page::host_complete(request,host,true));update();
    draw();seal();
    page::string(h,1,"> Resolution: 800 x 600");click(0);update();check(!page::host_take(request));
    page::string(h,1,lines[1]);
    // Changed viewport revokes the acknowledged hit surface before accepting a click.
    transport.publish_environment({true,true,false,2});co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    check(!transport.click(ps2::pc_frame,20000,20000,false).owned);
    draw();seal();
    // Refused snapshots never replay after the invalid condition goes away.
    for(unsigned fault=0;fault<4;++fault){
        draw();seal();click(0);
        if(fault==0)page::write<std::uint8_t>(b.fade,127);
        if(fault==1)page::write<std::uint64_t>(h+24,9999);
        if(fault==2)transport.publish_environment({true,false,false,2});
        if(fault==3){c.r[18].sd[0]+=16;draw();c.r[18].sd[0]-=16;}
        update();check(!page::host_take(request));
        page::write<std::uint8_t>(b.fade,128);page::write<std::uint64_t>(h+24,0);
        transport.publish_environment({true,true,false,2});
        update();check(!page::host_take(request));
    }
    // An owned render failure terminates the draw and cannot publish a new hit surface.
    accept=false;bool refused=false;
    try{(void)page::draw_native_list(c,b);}catch(const std::runtime_error &){refused=true;}
    check(refused);accept=true;seal();
    check(!transport.click(ps2::pc_frame,20000,20000,false).owned);
    // The wide page uses the actual visible plates for hit areas, including
    // padding outside the glyph quads; classic remains glyph-only.
    draw();seal();const auto classic=page::pointer_shown.bounds[0];
    // Classic centers the 14px glyphs inside the 26px plate starting at y=79.
    constexpr std::array first_row{245,85,547,99};
    check(classic==std::array{pu*first_row[0],pu*first_row[1],pu*first_row[2],pu*first_row[3]});
    // In normalized coordinates test the first/last accepted sample and the
    // adjacent rejected sample on each edge, not just the published rectangle.
    const auto edge=[](int p,int extent){return (p*65536+extent-1)/extent;};
    const auto [left,top,right,bottom]=std::array{edge(first_row[0],640),edge(first_row[1],448),
                                                 edge(first_row[2],640),edge(first_row[3],448)};
    for(const auto &[x,y,hit]:std::array<std::tuple<int,int,bool>,6>{{
        {left,top,true},{right-1,bottom-1,true},{left-1,top,false},{left,top-1,false},
        {right,bottom-1,false},{right-1,bottom,false}}}) {
        draw();seal();const auto result=transport.click(ps2::pc_frame,x,y,false);
        check(result.owned&&!result.buttons);update();check(page::host_take(request)==hit);
        if(hit){check(request.command==page::Command::resolution&&request.step==1);
            check(page::host_complete(request,host,true));update();}
    }
    host.widescreen=true;page::host_publish(host);transport.publish_environment({true,true,true,3});
    co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    page::create_child(h,b);page::write<std::uint16_t>(owner+b.selected_offset,0);
    page::decorate_child_chrome(h,b,host,0,false);
    draw();seal();check(co.owner()==ps2::at1_desktop_pointer::Owner::pc_page);
    // Use the visible guest sprite records as the geometry oracle. Map their
    // edges through the fixture's source origin and default 3/4 X scale.
    const auto widget_box=[&](unsigned widget,bool wide,bool arrow=false) {
        check(page::read<std::uint16_t>(widget+8)==0);
        const auto x=179+page::read<std::uint16_t>(widget+4);
        const auto y=52+page::read<std::uint16_t>(widget+6);
        const auto sprite=page::read<std::uint32_t>(widget);
        const int width=arrow ? page::read<std::uint16_t>(sprite+10) : page::read<std::uint32_t>(widget+16);
        const int height=arrow ? page::read<std::uint16_t>(sprite+12) : page::read<std::uint32_t>(widget+20);
        const auto project_x=[=](int source){return wide ? (80*pu+72*source) : pu*source;};
        return std::array{project_x(x),pu*y,project_x(x+width),pu*(y+height)};
    };
    const auto first_plate=h+page::child_offset;
    const auto row_box=widget_box(first_plate,true);
    const auto next_row_box=widget_box(first_plate+48,true);
    const auto left_arrow_box=widget_box(first_plate+page::arrow_slot*48,true,true);
    const auto right_arrow_box=widget_box(first_plate+(page::arrow_slot+1)*48,true,true);
    check(page::read<std::uint32_t>(first_plate+16)==384);
    check(page::pointer_shown.bounds[0]==row_box);
    check(page::pointer_shown.arrow_row==0);
    check(page::pointer_shown.arrows==std::array{left_arrow_box,right_arrow_box});
    const auto tap=[&](int x,int y) {
        const int nx=int(std::int64_t(x)*65536/(pu*640));
        const int ny=int(std::int64_t(y)*65536/(pu*448));
        const auto result=transport.click(ps2::pc_frame,nx,ny,false);
        check(result.owned&&!result.buttons);update();
    };
    const int row_y=(row_box[1]+row_box[3])/2;
    const int left_arrow_x=(left_arrow_box[0]+left_arrow_box[2])/2;
    const int right_arrow_x=(right_arrow_box[0]+right_arrow_box[2])/2;
    const int row_padding_x=row_box[0]+2*pu;
    for(const auto &[x,step]:std::array<std::pair<int,int>,3>{{{left_arrow_x,-1},{right_arrow_x,1},{row_padding_x,1}}}) {
        draw();seal();tap(x,row_y);
        check(page::host_take(request)&&request.command==page::Command::resolution&&request.step==step);
        check(page::host_complete(request,host,true));update();
    }
    draw();seal();page::write(b.input+8,128u); // original pad Left beats mouse increment
    tap(right_arrow_x,row_y);check(page::host_take(request)&&request.command==page::Command::resolution&&request.step==-1);
    page::write(b.input+8,0u);
    check(page::host_complete(request,host,true));update();
    // Arrow gaps and row gutter cannot trigger adjacent controls. Drift after
    // ACK also invalidates the target, even with unchanged row text.
    draw();seal();tap((left_arrow_box[2]+row_box[0])/2,row_y);check(!page::host_take(request));
    tap((row_box[2]+right_arrow_box[0])/2,row_y);check(!page::host_take(request));
    tap((row_box[0]+row_box[2])/2,(row_box[3]+next_row_box[1])/2);check(!page::host_take(request));
    draw();seal();const auto plate_x=page::read<std::uint16_t>(first_plate+4);
    page::write<std::uint16_t>(first_plate+4,plate_x+1);tap(row_padding_x,row_y);check(!page::host_take(request));
    page::write(first_plate+4,plate_x);draw();seal();
    const auto bounds=page::pointer_shown.bounds[2];
    const int midy=int(std::int64_t(bounds[1]+bounds[3])*65536/(2*pu*448));
    for(int edge:{bounds[0]-pu,bounds[2]+pu}){
        transport.click(ps2::pc_frame,int(std::int64_t(edge)*65536/(pu*640)),midy,false);
        update();check(!page::host_take(request));
    }
    click(2);update();check(page::host_take(request)&&request.command==page::Command::fps);
    check(page::host_complete(request,host,true));update();
    // Header/note and between-row pixels cannot invent a command.
    draw();seal();transport.click(ps2::pc_frame,30000,9000,false);update();check(!page::host_take(request));
    click(6,true);update();check(page::host_take(request)&&request.command==page::Command::cancel);
    check(page::host_complete(request,host,true));update();
    check(page::read<std::uint32_t>(h+12)==1 && !page::pointer_live());
    co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    check(!transport.click(ps2::pc_frame,20000,20000,false).owned);
    // The original list reaches the final appended label after rendering all
    // original rows. Only that suffix is replaced; the sentinel ends the list.
    b.widget_bytes=47*48;
    const unsigned rootplate=h+page::root_offset+b.widget_bytes;
    const unsigned rootlabel=rootplate+48;
    page::prepare_root_entry(h,b,false);
    page::text_widget(rootlabel,h,9,b);
    page::write<std::uint32_t>(rootlabel+48,0);
    page::string(h,9,"  PC settings");
    c.r[16].d[0]=rootlabel;
    for(bool wide:{false,true}){
        host.widescreen=wide;page::host_publish(host);
        transport.publish_environment({true,true,wide,wide?5u:4u});
        co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
        page::write(owner,h+page::root_offset);page::write(h+12,1u);
        page::write<std::uint16_t>(owner+b.selected_offset,2);
        c.r[31].d[0]=b.native_list_caller;
        const auto before=submissions;
        draw();
        check(submissions==before+1);
        check(!transport.click(ps2::pc_frame,30000,40000,false).owned);
        seal();
        check(page::pointer_shown.root);
        std::u32string rendered_label;
        for(const auto &quad:captured.glyphs)
            rendered_label.push_back(char32_t(quad.glyph.alpha4[0]) | (char32_t(quad.glyph.alpha4[12]) << 8));
        check(rendered_label==U"Настройки ПК");
        check(page::pointer_shown.bounds[0]==widget_box(rootplate,wide));
        // Root right-click is deliberately not advertised as Back.
        const auto &r=page::pointer_shown.bounds[0];
        const auto right=transport.click(ps2::pc_frame,int(std::int64_t(r[0]+r[2])*65536/(2*pu*640)),
            int(std::int64_t(r[1]+r[3])*65536/(2*pu*448)),true);
        check(right.owned && !right.buttons);
        unsigned refused_row=99;bool refused_cancel=false;
        check(!page::pointer_take(refused_row,refused_cancel));
        // Original keyboard/controller selection wins, preserving its handler.
        click(0);
        ps2::Cpu original{};original.r[16].w[0]=owner;original.r[29].w[0]=owner-32;
        original.r[31].w[0]=b.update_continuation;original.r[28].w[0]=b.global_pointer;
        original.r[2].d[0]=1;page::write<std::uint64_t>(owner-16,b.update_caller);
        check(!page::update_page(original,b) && original.r[2].d[0]==1);
        check(page::read<std::uint16_t>(owner+b.selected_offset)==2 && !page::host_take(request));
        draw();seal();
        // Changing the root label after ACK cannot replay a click later.
        click(0);page::string(h,9,"> PC settings");
        check(!page::pointer_take(refused_row,refused_cancel));
        page::string(h,9,"  PC settings");
        check(!page::pointer_take(refused_row,refused_cancel));
        draw();seal();
        // A non-null suffix must preserve the complete original list.
        page::write<std::uint32_t>(rootlabel+48,15);
        const auto before_sentinel=submissions;
        check(page::draw_native_list(c,b)==0 && submissions==before_sentinel);
        page::write<std::uint32_t>(rootlabel+48,0);
        seal();check(!transport.click(ps2::pc_frame,30000,40000,false).owned);
        draw();seal();
        click(0);update();check(page::host_take(request)&&request.command==page::Command::begin);
        check(page::read<std::uint32_t>(h+12)==2 && page::read<std::uint32_t>(owner)==h+page::child_offset);
        check(page::host_complete(request,host,true));update();
        page::root(owner,h,b);co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    }
    std::cout<<"PASS PC mouse production draw -> submit -> render ACK -> row hit -> native update -> host command; checks="<<checks<<"; NO game launch\n";
  }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
