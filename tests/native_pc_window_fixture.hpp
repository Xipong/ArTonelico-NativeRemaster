#pragma once
// Actual authenticated PC child producer and pointer consumer. RAM/font/render
// endpoints are synthetic; no original assets, generated game or GUI required.
#include "../native/at1_system_menu.cpp"
#include <cassert>
#include <cmath>
#include <iostream>

namespace ps2 {
std::uint64_t pc_frame=10;
std::uint64_t frame_count(){return pc_frame;}
std::uint64_t frames_run(){return pc_frame;}
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base{},g_watch_end{};
std::uint8_t slow_ld8(std::uint32_t){std::abort();}
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
std::uint64_t slow_ld64(std::uint32_t){std::abort();}
void watch_hit(std::uint32_t,std::uint32_t,const char*){std::abort();}
void slow_st8(std::uint32_t,std::uint8_t){std::abort();}
void slow_st16(std::uint32_t,std::uint16_t){std::abort();}
void slow_st32(std::uint32_t,std::uint32_t){std::abort();}
void slow_st64(std::uint32_t,std::uint64_t){std::abort();}
}

namespace {
namespace page=ps2::at1_system_menu;
namespace ui=at1::window_ui;
namespace coords=at1::ui_coordinates;
bool accept=true,font_ok=true;
unsigned calls{},legacy_calls{};
ui::Canvas captured;
bool raster(char32_t scalar,at1::native_ui::Glyph &glyph) {
    if(!font_ok)return false;
    glyph.advance=11; // deliberately fractional at the native 40-unit size
    if(scalar!=U' ')glyph.alpha4.fill(0xff);
    return true;
}
bool submit(const ui::Canvas &canvas){++calls;captured=canvas;return accept;}
bool legacy_submit(const at1::native_ui::Canvas &){++legacy_calls;return true;}
struct Fixture {
    static constexpr unsigned owner=0x10000,sp=0x20000,context=0x21000;
    page::PageBinding binding{};
    page::HostView host;
    ps2::Cpu cpu{};
    coords::DisplayMetrics display;
    unsigned header{},list{};
    explicit Fixture(coords::DisplayMetrics metrics,bool wide=false):display(metrics) {
        page::host_reset();page::pointer_reset();
        desktop_input::pointer_bridge().clear();ui::reset_presented();
        std::memset(ps2::g_ram,0,0x40000);ps2::pc_frame=10;
        accept=font_ok=true;calls=legacy_calls=0;
        binding.owner_bytes=1600;binding.wrapper_return_offset=24;binding.wrapper_caller=0x1230;
        binding.global_pointer=0x30000;binding.native_list_caller=0x4560;
        binding.native_list_resume=0x7890;binding.fade=0x31000;binding.pc_origin_x=179;
        binding.selected_offset=1100;binding.input=0x32000;
        binding.update_caller=0xabcd;binding.update_continuation=0xdef0;
        constexpr unsigned arrow=0x33000;
        ps2::store(binding.pc_chrome.data()+3*48,arrow);ps2::store(binding.pc_chrome.data()+4*48,arrow);
        ps2::st16(arrow+10,16);ps2::st16(arrow+12,20);
        header=owner+binding.owner_bytes;list=header+page::child_text_offset;
        page::write(header,page::magic);page::write(header+4,owner);
        page::write(header+8,header+page::extra_bytes);page::write(header+12,2u);
        page::write(header+16,page::view().epoch);
        page::write<std::uint64_t>(header+40,binding.wrapper_caller);
        page::write<std::uint64_t>(owner+binding.wrapper_return_offset,binding.wrapper_caller);
        page::write(owner,header+page::child_offset);
        page::write<std::uint64_t>(sp+32,binding.native_list_caller);
        page::write(context,ps2::kScratchpadBase);page::write(context+4,ps2::kScratchpadBase+0x2000);
        page::write<std::uint8_t>(binding.fade,128);
        host.available=true;host.widescreen=wide;
        host.width=320;host.height=240; // draft settings must never size the live UI
        page::host_publish(host);page::create_child(header,binding);
        page::decorate_child_chrome(header,binding,host,0,false);
        const char *lines[]{"PC SETTINGS","> Resolution: 1920 x 1080","  Fullscreen: OFF",
            "  Present FPS: 60","  Display settings","  Audio settings","  Apply / preview","  Back / cancel",
            "Raster follows window size"};
        for(unsigned i=0;i<9;++i) {
            const auto record=page::text_record(header,i,binding,wide);
            page::copy(list+i*48,record.data(),record.size());page::string(header,i,lines[i]);
        }
        cpu.budget=1000;cpu.r[16].d[0]=list;cpu.r[19].d[0]=context;cpu.r[29].d[0]=sp;
        cpu.r[28].d[0]=binding.global_pointer;cpu.r[31].d[0]=binding.native_list_resume;
        cpu.r[18].sd[0]=(1728+179)*16;cpu.r[17].sd[0]=(1824+52)*16;
        at1::native_ui::install(legacy_submit,raster);ui::install(submit);
        publish(metrics);
    }
    void publish(coords::DisplayMetrics d) {
        display=d;ui::publish_display(d);
        desktop_input::pointer_bridge().publish_environment({true,true,host.widescreen,d.revision,
            d.client_width,d.client_height,d.drawable_width,d.drawable_height});
    }
    void draw(){assert(page::draw_native_list(cpu,binding)==2);assert(calls>0&&!legacy_calls);}
    page::PointerSnapshot collect() {
        ++ps2::pc_frame;page::PointerSnapshot p;
        assert(page::pointer_collect(ps2::pc_frame,display.revision,p));return p;
    }
    void present(const page::PointerSnapshot &p,std::uint64_t surface=777) {
        ui::record_presented({p.frame,p.viewport,p.epoch},true);
        assert(page::pointer_present(p,surface));
        desktop_input::Surface s{desktop_input::SurfaceKind::menu,surface,ps2::pc_frame,true,true};
        s.space=desktop_input::PointerSpace::native_canvas;
        desktop_input::pointer_bridge().publish(s);
    }
    std::pair<int,int> center(const page::PointerSnapshot &p,unsigned row) {
        const auto r=p.logical_bounds[row];
        return {int((r.left+r.right)*32768/p.canvas_space.width),
                int((r.top+r.bottom)*32768/p.canvas_space.height)};
    }
    void update() {
        ps2::Cpu c;c.r[16].w[0]=owner;c.r[29].w[0]=owner-32;
        c.r[31].w[0]=binding.update_continuation;c.r[28].w[0]=binding.global_pointer;
        page::write<std::uint64_t>(owner-16,binding.update_caller);
        assert(page::update_page(c,binding));
    }
};
}

