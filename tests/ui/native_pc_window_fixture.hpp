#pragma once
// Actual authenticated PC child producer and pointer consumer. RAM/font/render
// endpoints are synthetic; no original assets, generated game or GUI required.
#include "../../native/at1_system_menu.cpp"
#include "../fixtures/system_value_font_boundary.hpp"
#include "../../native/at1_window_ui.hpp"
#include <cassert>
#include <iostream>

#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t pc_frame=10;
std::uint64_t frame_count(){return pc_frame;}
std::uint64_t frames_run(){return pc_frame;}

}

namespace {
namespace page=ps2::at1_system_menu;
namespace window_ui=at1::window_ui;
namespace ui=at1::native_ui;
namespace coords=at1::ui_coordinates;
bool accept=true,font_ok=true;
unsigned calls{};
ui::Canvas captured;
bool raster(char32_t scalar,ui::Glyph &glyph) {
    if(!font_ok)return false;
    glyph.advance=11;
    if(scalar!=U' ')glyph.alpha4.fill(0xff);
    return true;
}
bool submit(ui::Canvas canvas) {
    assert(ui::valid(canvas)&&canvas.glyph_mode&&!canvas.glyphs.empty()&&canvas.rgba.empty());
    ++calls;captured=canvas;return accept;
}
bool unexpected_window_canvas(window_ui::Canvas) {
    std::cerr<<"System submitted a window-space canvas instead of preserving the original scene\n";
    std::abort();
}
struct Fixture {
    static constexpr unsigned owner=0x10000,sp=0x20000,context=0x21000;
    page::PageBinding binding{};
    page::HostView host;
    ps2::Cpu cpu{};
    coords::DisplayMetrics display;
    unsigned header{},list{};
    explicit Fixture(coords::DisplayMetrics metrics,bool wide=false):display(metrics) {
        page::host_reset();page::pointer_reset();
        desktop_input::pointer_bridge().clear();window_ui::reset_presented();
        std::memset(ps2::g_ram,0,0x40000);ps2::pc_frame=10;
        accept=font_ok=true;calls=0;captured={};
        binding.owner_bytes=1600;binding.wrapper_return_offset=24;binding.wrapper_caller=0x1230;
        binding.global_pointer=0x30000;binding.native_list_caller=0x4560;
        binding.fade=0x31000;binding.pc_origin_x=179;
        binding.selected_offset=1100;binding.rows_offset=1102;binding.input=0x32000;
        binding.update_caller=0xabcd;binding.update_continuation=0xdef0;
        for(unsigned i=0;i<21;++i) {
            auto &sprite=binding.pc_skin[i];sprite.texture=i<9?108:i<18?55:57;
            sprite.width=i<18?4:8;sprite.height=i<18?4:30;
        }
        binding.pc_skin[21]={108,16,0,31,19,16,20,256,0,0};
        page::write(0x56e288,0x3f800000u);page::write(0x56e28c,0x3f800000u);
        header=owner+binding.owner_bytes;list=header+page::child_offset;
        page::write(header,page::magic);page::write(header+4,owner);
        page::write(header+8,header+page::extra_bytes);page::write(header+12,2u);
        page::write(header+16,page::view().epoch);
        page::write<std::uint64_t>(header+40,binding.wrapper_caller);
        page::write<std::uint64_t>(owner+binding.wrapper_return_offset,binding.wrapper_caller);
        page::write(owner,header+page::child_offset);
        page::write<std::uint64_t>(sp+32,binding.native_list_caller);
        page::write(context,ps2::kScratchpadBase);page::write(context+4,ps2::kScratchpadBase+0x2000);
        page::write<std::uint8_t>(binding.fade,128);
        host.available=true;host.widescreen=wide;host.section=ps2::at1_system_menu::Section::display;
        host.width=320;host.height=240; // draft settings must never size the live UI
        page::host_publish(host);page::native_slot(header+page::child_offset);decorate();
        cpu.budget=1000;cpu.r[16].d[0]=list;cpu.r[19].d[0]=context;cpu.r[29].d[0]=sp;
        cpu.r[28].d[0]=binding.global_pointer;
        cpu.r[18].sd[0]=(1728+179)*16;cpu.r[17].sd[0]=(1824+52)*16;
        ui::install(submit,raster);
    page::chrome_submitter=+[](ps2::Cpu &,std::span<const at1::pc_settings::ChromeSprite>){};window_ui::install(unexpected_window_canvas);
        publish(metrics);
    }
    void publish(coords::DisplayMetrics d) {
        display=d;window_ui::publish_display(d);
        desktop_input::pointer_bridge().publish_environment({true,true,host.widescreen,d.revision,
            d.client_width,d.client_height,d.drawable_width,d.drawable_height});
    }
    void decorate() {
        ps2::Cpu preparation{};preparation.r[17].d[0]=owner;preparation.r[29].d[0]=owner-32;
        preparation.r[31].d[0]=binding.prepare_continuation;preparation.r[28].d[0]=binding.global_pointer;
        page::decorate_page(preparation,binding);
    }
    void draw() {
        decorate();
        const auto before=calls;
        assert(page::draw_native_list(cpu,binding)==2&&calls==before+1);
    }

    page::PointerSnapshot collect() {
        ++ps2::pc_frame;page::PointerSnapshot p;
        assert(page::pointer_collect(ps2::pc_frame,display.revision,p));return p;
    }
    void present(const page::PointerSnapshot &p,std::uint64_t surface=777) {
        assert(page::pointer_present(p,surface));
        desktop_input::Surface s{desktop_input::SurfaceKind::menu,surface,ps2::pc_frame,true,true};
        s.space=desktop_input::PointerSpace::source_scene;
        desktop_input::pointer_bridge().publish(s);
    }
    static std::pair<int,int> center(const std::array<int,4> &r,unsigned units=page::pointer_units) {
        const auto n=coords::source::normalized_bounds(r,units);
        return {(n[0]+n[2])/2,(n[1]+n[3])/2};
    }
    void update() {
        ps2::Cpu c{};c.r[16].d[0]=owner;c.r[29].d[0]=owner-32;
        c.r[31].d[0]=binding.update_continuation;c.r[28].d[0]=binding.global_pointer;
        page::write<std::uint64_t>(owner-16,binding.update_caller);
        assert(page::update_page(c,binding));
    }
};
}

