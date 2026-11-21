#include "at1_desktop_pointer.hpp"
#include "at1_host_input.hpp"
#include "ps2/generated.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace ps2;
using ps2::at1_desktop_pointer::Owner;
namespace {
void check(bool ok, const char *what) { if (!ok) throw std::runtime_error(what); }
std::uint64_t frame = 10;
constexpr unsigned D=0x1200000, M=D+0x53f0, SP=0x1d00000, T=0x73b2e0;
constexpr unsigned pressed_word=0xadea30, held_word=0xadea28, continuation=0x100000;
std::span<std::uint8_t> ram(g_ram,kRamSize);
void w16(unsigned a,unsigned v) { st16(a,v); }
void w32(unsigned a,unsigned v) { st32(a,v); }
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("watch"); }
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("slow ld8"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("slow ld16"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("slow ld32"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("slow ld64"); }
void slow_ld128(std::uint32_t,Reg128&) { throw std::runtime_error("slow ld128"); }
void slow_st8(std::uint32_t,std::uint8_t) { throw std::runtime_error("slow st8"); }
void slow_st16(std::uint32_t,std::uint16_t) { throw std::runtime_error("slow st16"); }
void slow_st32(std::uint32_t,std::uint32_t) { throw std::runtime_error("slow st32"); }
void slow_st64(std::uint32_t,std::uint64_t) { throw std::runtime_error("slow st64"); }
bool preempt(Cpu&) { throw std::runtime_error("preempt"); }
std::uint64_t frame_count() { return frame; }
std::uint64_t frames_run() { return frame; }
void unit_0007(Cpu &,unsigned,unsigned);
void unit_006F(Cpu &,unsigned,unsigned);
void unit_0011(Cpu &c,unsigned entry,unsigned) {
    check(entry==309 && (c.r[4].w[0]==16 || c.r[4].w[0]==17),"unexpected sound call");
    c.pc=c.r[31].w[0];
}
}

#include "wide_evd_slices.inc"

namespace ps2 {
void unit_0007(Cpu &c,unsigned entry,unsigned depth) {
    switch (entry) {
    case 135: return selector(c,0,depth);
    case 148: return move(c,0,depth);
    case 153: return page(c,0,depth);
    case 157: return scroll(c,0,depth);
    case 158: return clear_cells(c,0,depth);
    default: throw std::runtime_error("unexpected selector entry");
    }
}
void unit_006F(Cpu &c,unsigned entry,unsigned depth) {
    check(entry==274,"unexpected menu update entry");
    menu_update(c,0,depth);
}
// Foreign UI owners are not executed in this fixture.
namespace kernel {
bool set_battle_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int) { throw std::runtime_error("battle setter"); }
bool set_recipe_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int,int) { throw std::runtime_error("recipe setter"); }
bool scroll_recipe_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int,int) { throw std::runtime_error("recipe scroll"); }
bool set_items_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int,int) { throw std::runtime_error("items setter"); }
bool scroll_items_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,int,int) { throw std::runtime_error("items scroll"); }
bool select_items_category(Cpu&,std::uint32_t,int) { throw std::runtime_error("items category"); }
bool select_items_confirmation(Cpu&,std::uint32_t,int) { throw std::runtime_error("items confirm"); }
bool select_items_target(Cpu&,std::uint32_t,std::uint32_t,int) { throw std::runtime_error("items target"); }
bool set_shop_pointer_focus(Cpu&,std::uint32_t,std::uint32_t,std::uint32_t,int,int,bool) { throw std::runtime_error("shop setter"); }
bool select_shop_confirmation(Cpu&,std::uint32_t,std::uint32_t,int) { throw std::runtime_error("shop confirm"); }
}
}

int main(int argc,char **argv) try {
    check(argc==2,"retail ELF path required");
    std::ifstream elf(argv[1],std::ios::binary);
    elf.seekg(0x1000);
    elf.read(reinterpret_cast<char *>(g_ram+0x100000),9938616);
    check(bool(elf),"retail ELF image read");
    fixture();
    // The common menu initializer (2BEB6C -> 11F3FC -> 11F420) enables
    // a 1x3 grid and sets the native vertical-direction flag. The pointer
    // geometry fixture alone supplies confirm flags, not navigation state.
    Cpu init{}; init.budget=1000000;
    init.r[4].w[0]=M+28; init.r[5].w[0]=1; init.r[6].w[0]=3;
    init.r[29].w[0]=SP; init.r[31].w[0]=continuation;
    enable_cells(init,0,0);
    check(init.pc==continuation && ld16(M+1064)==0x1700,"native vertical selector initialization");
    auto &co=ps2::at1_desktop_pointer::session();
    auto &transport=desktop_input::pointer_bridge();
    check(co.bind_cold_boot(ps2::at1_pointer::retail_sha256),"retail cold boot");
    auto environment=[&](bool focused,bool wide,unsigned rev) {
        transport.publish_environment({true,focused,wide,rev});
        co.frame_boundary(ram);
    };
    auto lease=[&] { return desktop_input::keyboard_navigation().active(frame,transport.environment()); };
    auto enter=[&] {
        ram[D+1110]=0;
        Cpu c{}; c.r[4].w[0]=D;
        choice_enter(c);
        ram[D+1110]=1;
        co.frame_boundary(ram);
    };
    auto draw=[&] {
        Cpu c{}; c.r[16].w[0]=M; c.r[29].w[0]=SP;
        draw_complete(c,0,0);
    };
    auto submit=[&] { co.on_frame_submitted(ram,++frame); };
    auto acknowledge=[&](bool success=true,bool matching_aspect=true) {
        check(co.on_frame_presented(frame,success,matching_aspect),"matching present ACK");
        co.frame_boundary(ram);
    };
    auto present=[&] { draw(); submit(); acknowledge(); };
    auto click=[&] { return transport.click(frame,11300,43300,false).owned; };
    keymap::Config keys{};
    keys.inputs[keymap::LeftDown]={SDL_SCANCODE_J};
    keys.inputs[keymap::Circle]={SDL_SCANCODE_RETURN};
    auto update=[&](int scancode) {
        desktop_input::Snapshot state;
        if (scancode) state.set(scancode);
        const auto mask=lease()?at1_host_input::menu_keyboard_buttons(keys,state):desktop_input::buttons(keys,state);
        st32(pressed_word,mask); st32(held_word,mask);
        Cpu c{}; c.budget=1000000; c.r[17].w[0]=D; c.r[29].w[0]=SP;
        st64(SP+64,continuation);
        evd_update(c,0,0);
        check(c.pc==continuation && ld32(pressed_word)==mask && ld32(held_word)==mask,"original consumer return or pad changed");
        return c.r[2].w[0];
    };

    environment(true,false,1);
    enter(); present();
    check(lease() && click(),"classic control lost its existing pointer and keyboard routes");
    environment(true,true,2);
    check(!lease() && !click(),"classic lease or pointer crossed viewport revision");
    check(update(SDL_SCANCODE_J)==0xffffffffu && ld16(M+1058)==0,"unacknowledged key changed focus");
    draw(); submit();
    co.frame_boundary(ram);
    check(!lease(),"unacknowledged wide draw granted a lease");
    acknowledge();
    // Assert the real outcome first: on the old build J stays an analog-stick
    // binding here, so the original digital selector remains on row zero.
    check(update(SDL_SCANCODE_J)==0xffffffffu && ld16(M+1058)==1,"wide remapped direction did not move native focus");
    check(co.owner()==Owner::choice && lease() && !click(),"wide ACK should own keys, not guessed mouse coordinates");
    environment(false,true,2);
    check(!lease() && !click(),"focus loss retained the route");
    environment(true,true,2);
    check(!lease(),"focus regain reused old ACK");
    draw(); submit(); acknowledge(false);
    check(!lease(),"failed presentation granted a lease");
    draw(); submit(); acknowledge(true,false);
    check(lease() && !click(),"aspect fallback should own keys, not mouse coordinates");
    // Confirm the selected nonzero row through the original EVD result map,
    // then let the original deactivate/write + transformed lifetime hook retire it.
    check(update(SDL_SCANCODE_RETURN)==1 && ram[D+1110]==0,"native confirm did not return moved-to EVD result");
    co.frame_boundary(ram);
    check(!lease() && co.owner()==Owner::none,"native confirm kept stale choice ownership");
    enter(); present();
    Cpu parser{}; parser.r[5].w[0]=D; choice_parser(parser);
    check(!lease(),"descriptor parser kept stale choice ownership");
    std::cout<<"wide EVD original keyboard focus and result PASS\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
