#include "../retail_ee_ram.hpp"
#include "at1_widescreen.hpp"
#include "at1_battle_numbers_source.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {

bool preempt(Cpu &) { throw std::runtime_error("unexpected EE preemption"); }
void breakpoint(Cpu&,std::uint32_t) { throw std::runtime_error("unexpected EE breakpoint"); }

}
using namespace ps2;
void battle_charge_list(Cpu&, unsigned);
void check(bool ok,const char *why) { if (!ok) throw std::runtime_error(why); }
constexpr unsigned listsp=0x1d00000;

std::vector<std::array<unsigned,3>> charge_rows;
std::vector<std::array<unsigned,4>> charge_geometry;
std::vector<std::array<unsigned,4>> authored_geometry;
bool reset_before_consume{};
void record_charge_row(Cpu &c) {
    namespace charge=ps2::at1_battle_numbers_source;
    const auto d=c.r[5].w[0],x=c.r[6].w[0],y=c.r[7].w[0];
    charge_rows.push_back({d,x,y});
    const auto x0=x+std::int16_t(ld16(d+4))*16,y0=y+std::int16_t(ld16(d+6))*16;
    const auto saved=c.r[29];
    if(reset_before_consume)at1_widescreen::session().reset_presentation_timeline();
    const bool digits=ld32(d+12)==22;
    const auto width=ld16(ld32(d)+10), height=ld16(ld32(d)+12);
    const auto advance=digits ? charge::numbers::format(std::int32_t(ld32(d+16)))->size*30u*16u : 0u;
    const auto width16=digits ? width*16u : width*16u*ld32(d+16)/100u;
    const auto height16=digits ? height*16u : height*16u*ld32(d+20)/100u;
    const auto left=digits ? x0-advance : x0+(width/2u)*16u-width16/2u;
    const auto top=digits ? y0 : y0+(height/2u)*16u-height16/2u;
    const auto sp=saved.w[0]-(digits ? 6576u : 2336u);
    set32(c.r[29],sp);
    const auto sample=[&](unsigned left,unsigned right) {
        screen_source::Draw draw;
        draw.count=2;
        draw.vertices[0]={left,top,14,0x80607080};
        draw.vertices[1]={right,top+height16,14,0x80607080};
        authored_geometry.push_back({left,top,right,top+height16});
        if(digits)charge::place_charge_digit(c,draw);
        else {
            st64(sp+40,d);
            st64(sp+2328,0x1163f4);
            if(const auto *owner=charge::charge_caption_owner(c,ld32(d)))
                charge::detail::paint_charge_placement(*owner,draw);
        }
        const auto &a=draw.vertices[0],&b=draw.vertices[1];
        check(a.z==14 && b.z==14 && a.rgba==0x80607080 && b.rgba==0x80607080,
              "charge placement preserves tint and Z");
        charge_geometry.push_back({a.x,a.y,b.x,b.y});
    };
    if(digits)for(auto start=left;start<x0;start+=width16)sample(start,start+width16);
    else sample(left,left+width16);
    c.r[29]=saved;
}

void verify_charge_source(bool placed) {
    namespace hud = ps2::at1_battle_hud;
    constexpr unsigned battle=0x1700000;
    Cpu c{};
    c.budget=10000;
    set32(c.r[6],570);
    set32(c.r[7],125);
    set32(c.r[23],battle);
    set32(c.r[18],0x7777); // enclosing call's saved origin is not modified
    set32(c.r[29],listsp);
    set32(c.r[31],0x307a58);
    st64(listsp,battle+hud::charge_offset);
    st64(listsp+8,0x2f41c4);
    st64(listsp+32,0x1cf4b4);
    const unsigned numeric=0x4a8088, initial=ld32(numeric+16);
    check(ld32(0x8aee94)==0x8ae748 && ld32(0x8ae83c)==0x4a8058 && ld32(0x8ae8b4)==numeric,
          "effect 7 binds sign and multiplier as distinct source rows");
    check(ld32(0x307a50)==0x0c046418 && ld32(0x2f41bc)==0x0c0c1e7b && ld32(0x1cf4ac)==0x0c0bd05b,
          "exact battle effect caller identity");
    check(ld32(0x4a8058)==0x4a18dc && ld16(0x4a8058+12)==7 && ld32(numeric)==0x4a1940 &&
          ld16(numeric+12)==22, "purple effect descriptor sources/types");
    const auto x_scale=::at1::camera::active_x_scale();
    const auto wide=x_scale<::at1::camera::classic_x_scale;
    const auto verify=[&](unsigned d,unsigned count,unsigned caller,unsigned authored_x,
                          unsigned y,unsigned top,double height) {
        auto run=c;
        set32(run.r[5],d);
        set32(run.r[6],authored_x);
        set32(run.r[7],y);
        set32(run.r[31],caller);
        charge_rows.clear();
        charge_geometry.clear();
        authored_geometry.clear();
        battle_charge_list(run,0);
        check(run.pc==caller && run.r[29].w[0]==listsp && run.r[18].w[0]==0x7777,
              "charge effect continuation and callee-saved registers");
        check(charge_rows.size()==count,"complete charge list");
        for (unsigned i=0;i<count;++i) {
            const std::array expected{d+48*i,(1728u+authored_x)*16,(1824u+y)*16};
            check(charge_rows[i]==expected,"charge rail leaves authored list positions intact");
        }
        if(top) {
            const auto stage_x=[](unsigned x) {
                return ::at1::ui_coordinates::source::wide_x(double(x)/16-1728);
            };
            for(const auto &q:charge_geometry) {
                const auto rail_left=wide ? 632.0-306.0*.52*x_scale : 438.0;
                check(stage_x(q[0])>=rail_left-.1 && stage_x(q[2])<=632.01 &&
                      q[1]==(1824+top)*16 && q[3]==unsigned((1824+top+height)*16) && q[0]<q[2] && q[1]<q[3],
                      "owned charge ink preserves the full shaped row above the action title");
            }
            if(wide) {
                const auto min_x=std::ranges::min(charge_geometry,{},[](const auto &q){return q[0];})[0];
                const auto max_x=std::ranges::max(charge_geometry,{},[](const auto &q){return q[2];})[2];
                const auto authored_min=std::ranges::min(authored_geometry,{},[](const auto &q){return q[0];})[0];
                const auto authored_max=std::ranges::max(authored_geometry,{},[](const auto &q){return q[2];})[2];
                const auto width=std::min((authored_max-authored_min)/16.0,306.0);
                const auto width_px=stage_x(max_x)-stage_x(min_x);
                const auto center=(stage_x(max_x)+stage_x(min_x))*.5;
                check(std::abs(width_px-width*.52*x_scale)<.09 && std::abs(center-(632.0-306.0*.52*x_scale*.5))<.09,
                      "wide charge uses one optical scale and shared center independent of digit count");
            }
        } else check(charge_geometry==authored_geometry,"unowned charge leaves authored placement intact");
        if(charge_geometry.size()>1) {
            const auto &sign=charge_geometry.front(), &last=charge_geometry.back();
            check(last[2]<sign[0] && sign[0]-last[2]<=2u*16u,
                  "digits end at the authored gap before the percent sign");
            for(std::size_t i=1;i<charge_geometry.size();++i) {
                const auto &digit=charge_geometry[i];
                check(digit[1]==sign[1] && digit[3]==sign[3],"digits share the percent sign baseline and height");
                if(i>1)check(charge_geometry[i-1][2]==digit[0],"percent digits share one fixed-point transform");
            }
        }
        return charge_geometry;
    };
    st32(numeric+16,190);
    verify(0x4a7f98,1,0x307a28,357,27,placed?(wide?7:8):0,wide?54*.52:19);
    // Effect 7's setup gives the boost rectangle a live 120% horizontal scale.
    check(ld32(0x8ae7c4)==0x4a7ff8 && ld32(0x8ae7cc)==120,"retail boost scale");
    st32(0x4a7ff8+16,ld32(0x8ae7cc));
    verify(0x4a7ff8,1,0x307a40,336,79,placed?(wide?36:30):0,wide?45*.52:19);
    st32(0x4a7ff8+16,100);
    const auto stable=verify(0x4a8058,2,0x307a58,570,125,placed?(wide?60:52):0,wide?36*.52:22);
    st32(numeric+16,9);
    verify(0x4a8058,2,0x307a58,570,125,placed?(wide?60:52):0,wide?36*.52:22);
    st32(numeric+16,2500);
    verify(0x4a8058,2,0x307a58,570,125,placed?(wide?60:52):0,wide?36*.52:22);
    // The white Burst widget can move or disappear without moving the message.
    st16(battle+hud::burst_offset+40+100,500);
    st16(battle+hud::burst_offset+40+102,160);
    st32(numeric+16,190);
    check(verify(0x4a8058,2,0x307a58,570,125,placed?(wide?60:52):0,wide?36*.52:22)==stable,
          "other headings and the white gauge cannot reposition the multiplier");
    verify(0x4a8058,2,0x307a40,570,125,0,0);
    st64(listsp+32,0x1cf414);
    verify(0x4a8058,2,0x307a58,570,125,0,0);
    st32(numeric+16,initial);
}

int main(int argc,char **argv) try {
    check(argc==2,"retail ELF required");
    const auto elf = fixture::load_retail_ram(argv[1]);
    verify_charge_source(false);
    auto &wide=at1_widescreen::session();
    check(!wide.enabled(),"classic witness runs with widescreen disabled");
    ::at1::hud_source::frame_provider.store(+[]() -> std::uint64_t {return 1;});
    ::at1::camera::publish_x_scale(::at1::camera::classic_x_scale);
    verify_charge_source(true);
    std::string error;
    check(wide.bind_cold_boot(elf,error),error.c_str());
    check(wide.begin_frame(2),"wide source frame");
    for (const auto aspect:{::at1::camera::wide_aspect,::at1::camera::AspectRatio{16,10}}) {
        ::at1::camera::publish_x_scale(::at1::camera::x_scale(aspect));
        verify_charge_source(true);
    }
    reset_before_consume=true;
    verify_charge_source(false);
    std::cout<<"NATIVE_BATTLE_CHARGE_SOURCE PASS: real source list, placement, continuation and publication lifetime; NO GAME\n";
} catch(const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
