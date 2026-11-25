#include "at1_ui_coordinates.hpp"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>

namespace ui=at1::ui_coordinates;
int main() {
    unsigned checks=0;
    const auto check=[&](bool pass){++checks;assert(pass);};
    const auto near=[](double a,double b){return std::abs(a-b)<1e-9;};
    const std::array displays={
        ui::DisplayMetrics{1920,1080,1920,1080,1},
        ui::DisplayMetrics{1440,1080,1440,1080,2},
        ui::DisplayMetrics{2520,1080,2520,1080,3},
        ui::DisplayMetrics{3440,1440,3440,1440,4},
        ui::DisplayMetrics{1920,1080,3840,2160,5},
        ui::DisplayMetrics{1536,864,1920,1080,6},
        ui::DisplayMetrics{1280,720,1920,1080,7},
        ui::DisplayMetrics{1281,721,1922,1082,8},
        ui::DisplayMetrics{800,1200,1200,1800,9}};
    for(const auto display:displays) {
        const auto s=ui::make_canvas(display);
        check(ui::valid(s));check(s.height==1080);
        check(near(s.width,static_cast<double>(1080.L*display.drawable_width/display.drawable_height)));
        for(const auto point: {ui::Point{0,0},ui::Point{s.width/2,540},
             ui::Point{s.width*.37,129.125},ui::Point{s.width-.125,1079.875}}) {
            const auto window=ui::logical_to_window(s,point);
            ui::Point roundtrip{-1,-1};
            check(ui::pick_window(s,window,roundtrip));
            check(near(roundtrip.x,point.x)&&near(roundtrip.y,point.y));
            const auto pixel=ui::logical_to_drawable(s,point);
            check(near(pixel.x,window.x*display.drawable_width/display.client_width));
            check(near(pixel.y,window.y*display.drawable_height/display.client_height));
        }
        // A logical square stays square on physical samples, including
        // fractional/unequal client-to-drawable ratios at odd DPI sizes.
        const auto a=ui::logical_to_drawable(s,{0,0});
        const auto b=ui::logical_to_drawable(s,{73.125,73.125});
        check(near(b.x-a.x,b.y-a.y));
        ui::Point untouched{11,13};
        for(const auto point: {ui::Point{-1,0},ui::Point{0,-1},
             ui::Point{double(display.client_width),0},ui::Point{0,double(display.client_height)}})
            check(!ui::pick_window(s,point,untouched));
        check(untouched.x==11&&untouched.y==13);
        const ui::RectD full{0,0,s.width,s.height};
        check(ui::normalized_bounds(s,full)==std::array<int,4>{0,0,65536,65536});
        check(ui::normalized_hit(s,65535,65535,full));
        check(!ui::normalized_hit(s,65536,0,full));
        const ui::RectD r{13.125,19.0625,s.width*.73,973.9375};
        const auto n=ui::normalized_bounds(s,r);
        const auto cx=(n[0]+n[2]-1)/2,cy=(n[1]+n[3]-1)/2;
        for(int x=0;x<65536;++x)
            check(ui::normalized_hit(s,x,cy,r)==(x>=n[0]&&x<n[2]));
        for(int y=0;y<65536;++y)
            check(ui::normalized_hit(s,cx,y,r)==(y>=n[1]&&y<n[3]));
        // At an exact normalized lattice edge, division can round the
        // quotient to the wrong side. Exercise both adjacent doubles too.
        for(const int edge : {3,11,21,137,34917,64541}) {
            const double x=double(edge)*s.width/ui::normalized_extent;
            const double y=double(edge)*s.height/ui::normalized_extent;
            for(const auto p : {ui::Point{x,y},ui::Point{std::nextafter(x,0.0),std::nextafter(y,0.0)},
                                ui::Point{std::nextafter(x,s.width),std::nextafter(y,s.height)}}) {
                const ui::RectD after{p.x,p.y,s.width,s.height}, before{0,0,p.x,p.y};
                const auto n=ui::normalized_bounds(s,after), m=ui::normalized_bounds(s,before);
                for(int i=edge-1;i<=edge+1;++i) {
                    check(ui::normalized_hit(s,i,65535,after)==(i>=n[0]));
                    check(ui::normalized_hit(s,65535,i,after)==(i>=n[1]));
                    check(ui::normalized_hit(s,i,0,before)==(i<m[2]));
                    check(ui::normalized_hit(s,0,i,before)==(i<m[3]));
                }
            }
        }
        auto corrupt=s;corrupt.width+=1;check(!ui::valid(corrupt));
        corrupt=s;corrupt.height=448;check(!ui::valid(corrupt));
    }
    // Retail artwork keeps the same right margin and height at every aspect.
    // Window logical coordinates contain neither the GS origin nor DPI.
    for(const auto display:displays) {
        const auto s=ui::make_canvas(display);
        const ui::source::HudBoard board{s};
        const auto original=ui::source::gs_point(0xc0ffee0000000000ull |
            (std::uint64_t(1824*16+322) << 16) | (1728*16+9331));
        check(original.x==583.1875 && original.y==20.125);
        const auto panel=board.project({original.x,original.y,615,52});
        check(near(s.width-panel.right,56.25));
        check(near(panel.top,original.y*1080/448));
        const auto clipped=ui::intersect(board.project(board.visible_source()),ui::canvas_bounds(s));
        check(near(clipped.left,0)&&near(clipped.right,s.width)&&near(clipped.bottom,s.height));
    }
    check(ui::make_canvas(displays[0]).width==1920);
    check(ui::make_canvas(displays[1]).width==1440);
    check(ui::make_canvas(displays[2]).width==2520);
    check(ui::make_canvas(displays[3]).width==2580);
    for(auto d: {ui::DisplayMetrics{},ui::DisplayMetrics{1920,1080,1920,1080,0},
                ui::DisplayMetrics{0,1080,1920,1080,1},ui::DisplayMetrics{1920,1080,-1,1080,1},
                ui::DisplayMetrics{32769,1080,1920,1080,1}})
        check(!ui::valid(ui::make_canvas(d)));
    auto s=ui::make_canvas(displays[0]);
    check(!ui::valid(ui::RectD{0,0,std::numeric_limits<double>::infinity(),1080}));
    check(!ui::normalized_hit(s,1,1,{0,0,0,1080}));
    check(ui::source::width==640&&ui::source::height==448);
    std::cout<<"window canvas checks="<<checks<<"\n";
}
