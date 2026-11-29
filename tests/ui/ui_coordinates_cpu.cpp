#include "at1_ui_coordinates.hpp"
#include "at1_native_ui.hpp"
#include "at1_battle_hud.hpp"
#include "at1_encounter_gauge.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

namespace ui = at1::ui_coordinates::source;
int main() {
    unsigned checks = 0;
    const auto check = [&](bool ok) { ++checks; assert(ok); };
    using at1::ui_coordinates::Edge;
    using at1::ui_coordinates::dock_offset;
    // The same group placement works for fixed16 or native logical units.
    check(dock_offset(607,681,0,1280,Edge::end,18)==581);
    check(dock_offset(607,681,40,1280,Edge::start,18)==-549);
    check(dock_offset(607,681,0,1280,Edge::center)==-4);
    constexpr ui::Rect card{505*16,310*16,629*16,386*16}, scene{0,0,736*16,448*16};
    const auto group=ui::dock_group(card,scene,ui::AxisDock{Edge::end,11*16});
    check(group && group->dx16==96*16 && group->dy16==0);
    const auto vertical=ui::dock_group(card,scene,{},ui::AxisDock{Edge::end,4*16});
    check(vertical && vertical->dx16==0 && vertical->dy16==58*16);
    check(!ui::dock_group(card,scene,ui::AxisDock{Edge::end,700*16}));
    // Scratch storage is a property of the moved span, independent of the
    // dialogue/portrait/HUD author which will commit that group later.
    const ui::HorizontalPlacement original{3200,.75f,0},moved{3200,.75f,-107};
    check(original.canvas(244,8)->width==30 && moved.canvas(244,8)->width==31);
    check(original.canvas_capacity(8)>=moved.canvas(244,8)->width);
    for(const auto scale:{1.f,.75f,at1::camera::x_scale({16,10}),at1::camera::x_scale({21,9})})
    for(unsigned physical:{640u,1601u,2560u,3200u})for(int dx:{-107,-32,-2,0,2,32,107}) {
        const ui::HorizontalPlacement placement{physical,scale,dx};
        const auto phase=placement.phase();
        for(int x=0;x<=600;x+=3) {
            const auto span=placement.canvas(x,8);
            if(span) {
                check(span->width<=placement.canvas_capacity(8));
                const auto copy=placement.snapshot(at1::camera::project_x(x,640,scale),
                                                   at1::camera::project_x(x+8,640,scale));
                check(copy && copy->left<=span->left && copy->left+copy->width>=span->left+span->width);
            }
        }
        // Independent inverse of the displayed displacement, compared with
        // the actual legacy/float shader ABI. The old 3*dx+1 packing doubled
        // even shifts and cleared the wide bit for odd source displacements.
        for(unsigned x=0;x<physical;x+=7) {
            const double center=(double(x)+.5)*640/physical;
            const auto exact=at1::camera::unproject_x(center,640,scale)-dx;
            if(std::abs(exact-std::round(exact))<.0001)continue;
            double decoded;
            if(phase.projection==1) {
                const auto shift=std::bit_cast<std::int32_t>(phase.offset)>>1;
                decoded=((4.0*(2*x+1)-physical)*640-8.0*shift*physical)/(6.0*physical);
                check(phase.offset&1u);
            } else {
                decoded=((center-320)-std::bit_cast<float>(phase.offset))/std::bit_cast<float>(phase.projection)+320;
            }
            check(std::floor(decoded)==std::floor(exact));
        }
    }
    for (const auto size : {std::array{1280,720}, std::array{1920,1080},
                           std::array{2560,1440}, std::array{3840,2160}, std::array{2561,1441}}) {
        for (const bool wide : {false,true}) for (double dpi : {1.0,1.25,1.5,2.0}) {
            const double physical_width = wide ? size[0] : size[1]*4.0/3.0;
            const ui::Viewport host{(size[0]-physical_width)/2.0/dpi,0,
                                    physical_width/dpi,size[1]/dpi,7};
            check(ui::valid(host));
            for (const ui::Point point : {ui::Point{0,0},ui::Point{34.125,50.0625},
                    ui::Point{123.5,291.9375},ui::Point{639.75,447.75}}) {
                const auto mapped = ui::to_host(host,point);
                ui::Point decoded{-9,-9};
                check(ui::pick(host,mapped,decoded));
                check(std::abs(decoded.x-point.x)<1e-10 && std::abs(decoded.y-point.y)<1e-10);
                // A native row uses logical bounds, independent of viewport or DPI.
                check(ui::contains({100,266,291,292},decoded)==ui::contains({100,266,291,292},point));
            }
            ui::Point untouched{12,13};
            check(!ui::pick(host,{host.left-1e-5,host.top},untouched));
            check(!ui::pick(host,{host.left+host.width,host.top},untouched));
            check(!ui::pick(host,{host.left,host.top+host.height},untouched));
            check(untouched.x==12 && untouched.y==13);
        }
    }
    for (double bad : {0.0,-1.0,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        check(!ui::valid({0,0,bad,448,1}));
        check(!ui::valid({0,0,640,bad,1}));
    }
    check(!ui::valid({1e100,0,1,1,1})); // collapsed double endpoint
    check(!ui::valid({0,0,640,448,0}));
    for (int x = 0; x < 65536; ++x) {
        const std::uint64_t packed = 0x9123ffffa3210000ull | unsigned(x);
        check(ui::wide_gs_xyz(packed)==((packed & ~0xffffull)|((3u*unsigned(x)+32768u)/4u)));
        check(ps2::at1_battle_hud::right_xyz(packed)==((packed & ~0xffffull)|((3u*unsigned(x)+37888u)/4u)));
    }
    for (const bool wide : {false,true}) {
        const auto viewport=ui::normalized_viewport(wide,19);
        for (double x : {0.0,0.0625,100.25,320.0,639.9375}) {
            const auto displayed=wide?ui::wide_x(x):x;
            const auto host=ui::to_host(viewport,{x,123.5});
            check(std::abs(host.x/65536*640-displayed)<1e-12);
            check(std::abs(ui::to_logical(viewport,host).x-x)<1e-12);
            if(wide) check(std::abs(ui::original_x(displayed)-x)<1e-12);
        }
    }
    // The right edge is fixed for battle and encounter; the centre is
    // fixed for text. Input and both 12.4 store producers follow the same
    // live chart without changing Y/Z, including when the chart returns to 4:3.
    constexpr std::uint64_t upper = 0x9123ffffa3210000ull;
    constexpr std::uint64_t x = (1728+160)*16+1;
    at1::camera::publish_x_scale(.5f);
    check(ui::wide_gs_xyz(upper|x)==(upper|((1728+240)*16)));
    check(ps2::at1_battle_hud::right_xyz(upper|x)==(upper|((1728+400)*16)));
    check(ps2::at1_encounter_gauge::wide_x(x)==(1728+400)*16);
    check(ui::wide_x(640,ui::Anchor::right)==640 && ui::wide_x(320)==320);
    check(ui::original_x(ui::wide_x(80.125,ui::Anchor::right),ui::Anchor::right)==80.125);
    const auto viewport=ui::normalized_viewport(true,21);
    check(viewport.left==16384 && viewport.width==32768 && viewport.revision==21);
    check(ui::to_host(viewport,{160,123}).x / 65536 * 640 == ui::wide_x(160));
    check(ui::wide_numerator(160*24+1,320*24)==240*96+2);
    // A queued render can continue to use its frozen projection after publication.
    at1::camera::publish_x_scale(1.f);
    check(ui::wide_x(160,ui::Anchor::center,.5f)==240 && ui::wide_x(160)==160);
    check(ui::wide_gs_xyz(upper|x)==(upper|x));
    check(ps2::at1_battle_hud::right_xyz(upper|x)==(upper|x));
    check(ps2::at1_encounter_gauge::wide_x(x)==x);
    at1::camera::publish_x_scale(.75f);
    // Exhaustively compare the integer transport rectangle to the exact
    // half-open logical hit. Fractional right edges used to lose one sample.
    for (int units : {16,64,96})
    for (const auto r : {std::array{161,161,321,337},std::array{1600,3201,4399,5927},
                        std::array{0,0,640*units,448*units},std::array{640*units-1,448*units-1,640*units,448*units}}) {
        const auto n=ui::normalized_bounds(r,units);
        const int cx=(n[0]+n[2]-1)/2,cy=(n[1]+n[3]-1)/2;
        for (int x=0;x<65536;++x)
            check(ui::normalized_hit(x,cy,r,units)==(x>=n[0]&&x<n[2]));
        for (int y=0;y<65536;++y)
            check(ui::normalized_hit(cx,y,r,units)==(y>=n[1]&&y<n[3]));
    }
    check(!ui::normalized_hit(65536,0,{0,0,640,448}));
    check(ui::normalized_hit(65535,65535,{0,0,640,448}));
    check(!ui::normalized_hit(-1,0,{0,0,640,448}));
    check(ui::normalized_bounds({0,0,1,1})==std::array<int,4>{0,0,103,147});
    // Native presentation must not alter the canonical source write rectangle.
    for (int x=0;x<640;++x) {
        at1::native_ui::Canvas canvas{x,0,17,14,{}};
        const int first=at1::native_ui::target_x(canvas);
        const int last=first+int(at1::native_ui::target_width(canvas));
        check(first==x && last==x+17);
    }
    std::cout << "{\"checks\":" << checks << ",\"game_launched\":false}\n";
}
