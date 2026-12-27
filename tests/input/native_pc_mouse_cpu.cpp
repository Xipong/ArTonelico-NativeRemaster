// Actual native PC-page producer, with controlled admitted RAM/font/sink.
// No generated AOT, GDI, game or GPU is exercised by this component fixture.
#include "../../native/at1_system_menu.cpp"
#include "../fixtures/system_value_font_boundary.hpp"
#include <iostream>
#include "input/desktop/coordinator.hpp"
#include "desktop_pointer.hpp"
#include <thread>
#include <tuple>
#include <source_location>
#include "sdl_mouse_route.hpp"

#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t pc_frame=10;
std::uint64_t frame_count(){return pc_frame;}
std::uint64_t frames_run(){return pc_frame;}
bool native_input_replaying(){return false;}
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
    b.pc_skin[at1::pc_settings::arrow_art].width=16;
    b.pc_skin[at1::pc_settings::arrow_art].height=20;
    b.selected_offset=1100;b.rows_offset=1102;b.input=0x32000;b.update_caller=0xabcd;b.update_continuation=0xdef0;
    const unsigned h = owner + b.owner_bytes, list = h + page::child_offset;
    page::write(h, page::magic); page::write(h + 4, owner);
    page::write(h + 8, h + page::extra_bytes); page::write(h + 12, 2u);
    page::write(h + 16, page::view().epoch);
    page::write<std::uint64_t>(h+40,b.wrapper_caller); // admitted in-game origin
    page::write<std::uint64_t>(owner + b.wrapper_return_offset, b.wrapper_caller);
    page::write(owner, h+page::child_offset); page::write<std::uint64_t>(sp + 32, b.native_list_caller);
    page::write(context, ps2::kScratchpadBase); page::write(context + 4, ps2::kScratchpadBase + 0x2000);
    page::write<std::uint8_t>(b.fade, 128);
    // The settled original renderer supplies these global EE scale words.
    // Opacity alone does not make the painted plate full-size.
    page::write<std::uint32_t>(0x56e288,0x3f800000u);
    page::write<std::uint32_t>(0x56e28c,0x3f800000u);
    page::native_slot(h+page::child_offset);
    ps2::Cpu c{}; c.budget = 1000;
    c.r[16].d[0] = list; c.r[19].d[0] = context; c.r[29].d[0] = sp; c.r[28].d[0] = b.global_pointer;
    c.r[18].sd[0] = (1728 + 179) * 16; c.r[17].sd[0] = (1824 + 52) * 16;
    page::HostView host;host.available=true;host.width=1920;host.height=1080;host.section=ps2::at1_system_menu::Section::display;page::host_publish(host);
    auto &transport=desktop_input::pointer_bridge();
    transport.publish_environment({true,true,false,1});
    auto &co=ps2::at1_desktop_pointer::session();
    check(co.bind_cold_boot("2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15"));
    co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    ui::install(submit,raster);
    page::chrome_submitter=+[](ps2::Cpu &,std::span<const at1::pc_settings::ChromeSprite>){};
    const auto write_page=[&]{
        ps2::Cpu preparation{};preparation.r[17].d[0]=owner;preparation.r[29].d[0]=owner-32;
        preparation.r[31].d[0]=b.prepare_continuation;preparation.r[28].d[0]=b.global_pointer;
        page::decorate_page(preparation,b);
    };
    auto draw=[&]{write_page();check(page::draw_native_list(c,b)==2);};
    const auto edits=at1::pc_settings_text::Catalog::parse(
        "AT1-PC-SETTINGS-LANG 1\nmenu.screen = Lab options\n",
        at1::pc_settings::text_fields);
    check(edits && !edits->empty());
    page::host_set_pc_settings_text(*edits);
    write_page();
    const auto title_address=h;
    const std::vector title_before(ps2::g_ram+title_address, ps2::g_ram+title_address+61);
    draw();
    check(captured.glyphs.front().glyph.alpha4[0]=='L'); // localized title from the prepared face
    check(std::equal(title_before.begin(),title_before.end(),ps2::g_ram+title_address));
    page::host_set_pc_settings_text({});
    // Host outcomes may arrive after preparation. Every rendered caption,
    // layout and eventual action must still belong to that one source page.
    write_page();check(page::draw_native_list(c,b)==2);
    const auto prepared=page::prepared_page;
    const auto drawn=captured.glyphs;
    auto late=host;late.width=800;late.height=600;late.fps=117;
    late.section=page::Section::controls;late.key_capture=true;late.japanese=true;
    late.note=at1::settings::StatusCode::binding_cancelled;
    page::host_publish(late);
    check(page::draw_native_list(c,b)==2 && page::pointer_draw.page==prepared);
    check(captured.glyphs.size()==drawn.size());
    for(unsigned i=0;i<drawn.size();++i)
        check(captured.glyphs[i].x==drawn[i].x && captured.glyphs[i].y==drawn[i].y &&
              captured.glyphs[i].glyph.alpha4==drawn[i].glyph.alpha4);
    check(!page::pointer_live()); // a changed host action scope cannot consume it
    write_page();
    check(page::prepared_page!=prepared && page::prepared_page->model.view==late);
    check(prepared->model.view==host); // a retained displayed page stays immutable
    for(const auto status:{at1::settings::StatusCode::preview,at1::settings::StatusCode::saved,
                          at1::settings::StatusCode::focus_reverted,at1::settings::StatusCode::timeout_reverted}) {
        late=host;late.note=status;late.preview=status==at1::settings::StatusCode::preview;late.preview_seconds=7;
        page::host_publish(late);write_page();
        check(page::prepared_page->model.view.note.code==status);
        check(page::prepared_page->model.note==at1::pc_settings::build(late,0).note);
    }
    page::host_publish(host);write_page();
    page::write<std::uint64_t>(h+24,123);
    check(page::draw_native_list(c,b)==0); // pending changed since preparation
    write_page();check(page::draw_native_list(c,b)==2);
    check(page::pointer_draw.page->model.waiting && page::pointer_draw.arrow_row==at1::pc_settings::row_count);
    page::write<std::uint64_t>(h+24,0);write_page();
    const auto across_vblank=page::prepared_page;
    ++ps2::pc_frame;
    check(page::draw_native_list(c,b)==2 && page::pointer_draw.page==across_vblank);
    check(page::pointer_draw.frame==ps2::pc_frame+1); // frame belongs to the resumed draw
    --ps2::pc_frame;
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
    draw();check(!transport.click(10,20000,20000,false).owned); // draw is not presentation
    seal();check(co.owner()==ps2::at1_desktop_pointer::Owner::pc_page);
    ps2::at1_input_prompts::accepted_input(ps2::at1_input_prompts::Device::playstation);
    page::HostRequest request;
    const auto hover=[&](unsigned row){
        const auto &r=page::pointer_shown.bounds[row];
        transport.hover_window(ps2::pc_frame,(r[0]+r[2])/(2*pu),(r[1]+r[3])/(2*pu),
            {0,0,640,448},transport.environment().viewport_revision);
    };
    // A fully opaque but still shrinking plate does not own its settled
    // bounds. Use the actual submitted/presented page and the previous
    // full-size target, not a direct check of the internal scale helper.
    const auto apply_box=page::pointer_shown.bounds[4];
    const unsigned selected=page::read<std::uint16_t>(owner+b.selected_offset);
    const int apply_x=(apply_box[0]+apply_box[2])/(2*pu);
    const int apply_y=(apply_box[1]+apply_box[3])/(2*pu);
    page::write<std::uint32_t>(0x56e288,0x3f400000u); // .75, fully opaque
    draw();seal();
    check((page::pointer_shown.bounds[4]==std::array<int,4>{}));
    check(page::pointer_shown.arrow_row==at1::pc_settings::row_count);
    transport.hover_window(ps2::pc_frame,apply_x,apply_y,{0,0,640,448},transport.environment().viewport_revision);
    const auto withheld=transport.click(ps2::pc_frame,apply_x*65536/640,apply_y*65536/448,false);
    check(!withheld.buttons);update();
    check(page::read<std::uint16_t>(owner+b.selected_offset)==selected && !page::host_take(request));
    page::write<std::uint32_t>(0x56e288,0x3f800000u);
    draw();seal();
    hover(4);update(); // Apply is focusable without submitting the display transaction.
    check(page::read<std::uint16_t>(owner+b.selected_offset)==4 && !page::host_take(request));
    check(ps2::at1_input_prompts::snapshot().device==ps2::at1_input_prompts::Device::keyboard_mouse);
    hover(1);update();
    check(page::read<std::uint16_t>(owner+b.selected_offset)==1 && !page::host_take(request));
    hover(3);click(0);update(); // the click can arrive before the next Present
    check(page::read<std::uint16_t>(owner+b.selected_offset)==0);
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
    using C=page::Command;
    const auto request_row=[&](unsigned row,C command) {
        draw();seal();click(row);update();
        check(page::host_take(request)&&request.command==command&&request.step==1);
    };
    const auto wheel_row=[&](unsigned row,int step,C command) {
        draw();seal();const auto &hit=page::pointer_shown.bounds[row];
        const int x=int(std::int64_t(hit[0]+hit[2])*65536/(2*pu*640));
        const int y=int(std::int64_t(hit[1]+hit[3])*65536/(2*pu*448));
        check(transport.wheel(ps2::pc_frame,x,y,step).owned);update();
        check(page::host_take(request)&&request.command==command&&request.step==step);
    };
    const auto reply=[&]{check(page::host_complete(request,host,true));update();write_page();};
    for(auto [row,command]:std::array<std::pair<unsigned,C>,3>{{{1,C::fullscreen},{2,C::render_percent},{3,C::fps}}}){
        request_row(row,command);reply();
    }
    // A semantic page change invalidates the shown surface. Its pending reply
    // must not replay the click or grant the new page keyboard ownership.
    request_row(5,C::basic);
    host.section=ps2::at1_system_menu::Section::main;host.packs_available=true;
    page::host_publish(host);check(!page::pointer_live());reply();
    check(page::read<std::uint16_t>(owner+b.selected_offset)==0);
    check(!desktop_input::keyboard_navigation().active(ps2::pc_frame,transport.environment()));
    request_row(3,C::advanced);host.section=ps2::at1_system_menu::Section::game;reply();
    for(auto [row,command]:std::array<std::pair<unsigned,C>,3>{{{0,C::aspect},{1,C::language},{2,C::cursor}}}) {
        request_row(row,command);reply();
    }
    request_row(4,C::basic);host.section=ps2::at1_system_menu::Section::main;reply();
    request_row(4,C::packs);host.section=ps2::at1_system_menu::Section::packs;reply();
    draw();seal();host.walls_available=true;page::host_publish(host);check(!page::pointer_live());write_page();
    request_row(4,C::wall_textures);reply();wheel_row(4,-1,C::wall_textures);reply();
    request_row(6,C::packs_back);host.section=ps2::at1_system_menu::Section::main;reply();
    request_row(1,C::audio);host.section=ps2::at1_system_menu::Section::audio;reply();
    request_row(0,C::audio_output);reply();
    request_row(1,C::background_audio);reply();
    draw();seal();host.soundtrack_available=true;page::host_publish(host);check(!page::pointer_live());write_page();
    request_row(2,C::soundtrack);reply();wheel_row(2,-1,C::soundtrack);reply();
    request_row(4,C::basic);host.section=ps2::at1_system_menu::Section::main;reply();
    request_row(0,C::display);host.section=ps2::at1_system_menu::Section::display;reply();
    // Real Apply and Back follow the same native host transaction, not raw pad RAM.
    draw();seal();click(4);update();check(page::host_take(request)&&request.command==page::Command::apply);
    check(page::host_complete(request,host,true));update();
    // Wheel steps use the same displayed settings row, never Apply or Back.
    for(unsigned row=0;row<at1::pc_settings::layout(host).count;++row)for(int step:{-1,1}){
        draw();seal();const auto &r=page::pointer_shown.bounds[row];
        const int x=int(std::int64_t(r[0]+r[2])*65536/(2*pu*640));
        const int y=int(std::int64_t(r[1]+r[3])*65536/(2*pu*448));
        check(transport.wheel(ps2::pc_frame,x,y,step).owned);
        check(transport.wheel(ps2::pc_frame,x,y,step).owned); // queue duplicate, consume one
        update();const bool changed=page::host_take(request);check(changed==(row<4));
        if(changed){check(request.step==step);check(page::host_complete(request,host,true));update();}
        update();check(!page::host_take(request));
    }
    // Code-driven route: the actual SDL queue and host dispatcher deliver
    // events to the same coordinator and native page consumer as the game.
    // These are authored client positions, not centers read from a hit map.
    {
        mouse_route::Driver mouse(ps2::pc_frame,1280,960);
        const auto boundary=[&]{co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));};
        const auto fresh=[&]{boundary();draw();seal();};
        const auto y=[](int source){return source*960/448;};
        constexpr int x=792;
        fresh();
        mouse.motion(x,y(130));update();
        check(page::read<std::uint16_t>(owner+b.selected_offset)==1 && !page::host_take(request));
        mouse.button(x,y(92),true);mouse.button(x,y(92),true);
        mouse.button(x,y(92),false);mouse.poll();update();
        check(page::host_take(request)&&request.command==C::resolution&&request.step==1);
        reply();update();check(!page::host_take(request));
        check(mouse.game_events.empty()); // mapped Square/Back cannot leak

        for(auto convention:{SDL_MOUSEWHEEL_NORMAL,SDL_MOUSEWHEEL_FLIPPED})for(int sign:{-1,1}){
            fresh();mouse.wheel(x,y(92),sign,convention);update();
            check(page::host_take(request)&&request.command==C::resolution);
            check(request.step==(convention==SDL_MOUSEWHEEL_FLIPPED?-sign:sign));
            reply();update();check(!page::host_take(request));
        }
        check(mouse.game_events.empty()); // mapped wheel buttons cannot leak

        fresh();mouse.button(x,y(92),true,SDL_BUTTON_LEFT,mouse.id()+1);
        mouse.button(x,y(92),false,SDL_BUTTON_LEFT,mouse.id()+1);mouse.poll();update();
        check(!page::host_take(request));
        // Focus loss after SDL delivery but before the game consumes it.
        mouse.click(x,y(92));mouse.focus(false);mouse.focus(true);boundary();update();
        check(!page::host_take(request));
        fresh();mouse.click(x,y(92));update();
        check(page::host_take(request)&&request.command==C::resolution);reply();

        // Resize retires the queued old-frame click. A new picture restores
        // actual clicking, with client pixels outside the 4:3 fit rejected.
        fresh();mouse.click(x,y(92));mouse.resize(1280,720);boundary();update();
        check(!page::host_take(request));
        fresh();mouse.click(20,148);update();check(!page::host_take(request));
        mouse.click(754,148);update();
        check(page::host_take(request)&&request.command==C::resolution);reply();

        host.widescreen=true;page::host_publish(host);mouse.publish(true);
        fresh();mouse.click(780,148);update();
        check(page::host_take(request)&&request.command==C::resolution);reply();
        check(mouse.game_events.empty());
        host.widescreen=false;page::host_publish(host);
        std::cout<<"SDL mouse route PASS: hover, click, wheel, focus, resize, classic and wide native settings\n";
    }
    transport.publish_environment({true,true,false,1});
    co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));

    // A failed replacement leaves the displayed page and its action usable.
    // Source changes are checked separately below, before any guest action.
    draw();seal();
    draw();seal(false);
    click(0);update();
    check(page::host_take(request)&&request.command==page::Command::resolution);
    check(page::host_complete(request,host,true));update();
    draw();seal();
    page::write(list,0u);click(0);update();check(!page::host_take(request));page::native_slot(list);
    write_page();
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
    write_page();
    try{(void)page::draw_native_list(c,b);}catch(const std::runtime_error &){refused=true;}
    check(refused);accept=true;seal();
    check(!transport.click(ps2::pc_frame,20000,20000,false).owned);
    // Both aspects use the visible plate including padding outside glyphs.
    draw();seal();const auto classic=page::pointer_shown.bounds[0];
    constexpr std::array first_row{277,77,539,107};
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
    page::native_slot(h+page::child_offset);page::write<std::uint16_t>(owner+b.selected_offset,0);
    draw();seal();check(co.owner()==ps2::at1_desktop_pointer::Owner::pc_page);
    // The visible native plate and arrow edges share the source projection.
    const auto box=[&](int x,int y,int width,int height) {
        return std::array{80*pu+72*(179+x),pu*(52+y),80*pu+72*(179+x+width),pu*(52+y+height)};
    };
    const auto row_box=box(98,25,262,30),next_row_box=box(105,63,262,30);
    const auto left_arrow_box=box(78,30,16,20),right_arrow_box=box(364,30,16,20);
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
    draw();seal();page::write(owner,h+page::child_offset+16);
    tap(row_padding_x,row_y);check(!page::host_take(request));
    page::write(owner,h+page::child_offset);draw();seal();
    const auto bounds=page::pointer_shown.bounds[2];
    const int midy=int(std::int64_t(bounds[1]+bounds[3])*65536/(2*pu*448));
    for(int edge:{bounds[0]-pu,bounds[2]+pu}){
        transport.click(ps2::pc_frame,int(std::int64_t(edge)*65536/(pu*640)),midy,false);
        update();check(!page::host_take(request));
    }
    click(3);update();check(page::host_take(request)&&request.command==page::Command::fps);
    check(page::host_complete(request,host,true));update();
    // Header/note and between-row pixels cannot invent a command.
    draw();seal();transport.click(ps2::pc_frame,30000,9000,false);update();check(!page::host_take(request));
    click(5,true);update();check(page::host_take(request)&&request.command==page::Command::basic);
    host.section=ps2::at1_system_menu::Section::main;reply();
    draw();seal();click(at1::pc_settings::layout(host).count-1,true);update();
    check(page::host_take(request)&&request.command==page::Command::cancel);
    check(page::host_complete(request,host,true));update();
    check(page::read<std::uint32_t>(h+12)==1 && !page::pointer_live());
    co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    check(!transport.click(ps2::pc_frame,20000,20000,false).owned);
    // One native marker owns the six original rows and both host actions.
    b.widget_bytes=47*48;
    const unsigned rootlabel=h+page::root_offset;
    page::native_slot(rootlabel);
    page::write<std::uint32_t>(rootlabel+48,0);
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
        check(rendered_label==U"Настройки ПКВыйти на рабочий стол");
        const auto root_x=[&](int x){return wide?80*pu+72*x:pu*x;};
        check(page::pointer_shown.bounds[0]==std::array{root_x(277),371*pu,root_x(395),401*pu});
        check(page::pointer_shown.bounds[1]==std::array{root_x(401),371*pu,root_x(583),401*pu});
        // Root right-click is deliberately not advertised as Back.
        const auto &r=page::pointer_shown.bounds[0];
        const auto right=transport.click(ps2::pc_frame,int(std::int64_t(r[0]+r[2])*65536/(2*pu*640)),
            int(std::int64_t(r[1]+r[3])*65536/(2*pu*448)),true);
        check(right.owned && !right.buttons);
        check(!page::pointer_take());
        // Original keyboard/controller selection wins, preserving its handler.
        click(0);
        ps2::Cpu original{};original.r[16].w[0]=owner;original.r[29].w[0]=owner-32;
        original.r[31].w[0]=b.update_continuation;original.r[28].w[0]=b.global_pointer;
        original.r[2].d[0]=1;page::write<std::uint64_t>(owner-16,b.update_caller);
        check(!page::update_page(original,b) && original.r[2].d[0]==1);
        check(page::read<std::uint16_t>(owner+b.selected_offset)==2 && !page::host_take(request));
        draw();seal();
        // Changing the root label after ACK cannot replay a click later.
        click(0);page::write(rootlabel,0u);
        check(!page::pointer_take());
        page::native_slot(rootlabel);draw();seal();
        // A non-null suffix refuses the complete native marker atomically.
        page::write<std::uint32_t>(rootlabel+48,15);
        const auto before_sentinel=submissions;
        write_page();check(page::draw_native_list(c,b)==0 && submissions==before_sentinel);
        page::write<std::uint32_t>(rootlabel+48,0);
        seal();check(!transport.click(ps2::pc_frame,30000,40000,false).owned);
        draw();seal();
        click(1);update();
        check(page::read<std::uint16_t>(owner+b.selected_offset)==7 && !page::host_take(request));
        draw();seal();
        const auto warning=page::pointer_shown.page->model.exit;
        check(warning==U"  Выйти без сохранения?");
        click(1);update();
        check(page::host_take(request)&&request.command==page::Command::quit_to_desktop);
        check(page::host_complete(request,host,false));update();
        draw();seal();
        click(0);update();check(page::host_take(request)&&request.command==page::Command::begin);
        check(page::read<std::uint32_t>(h+12)==2 && page::read<std::uint32_t>(owner)==h+page::child_offset);
        check(page::host_complete(request,host,true));update();
        page::root(owner,h,b);co.frame_boundary(std::span<const std::uint8_t>(ps2::g_ram,ps2::kRamSize));
    }
    std::cout<<"PASS PC mouse production draw -> submit -> render ACK -> row hit -> native update -> host command; checks="<<checks<<"; NO game launch\n";
  }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
