#include "at1_hud_canvas.hpp"
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace hud=at1::hud_canvas;
namespace coord=at1::ui_coordinates;
int main(int argc,char **argv) {
    if(argc!=3)return 2;
    const std::string output=argv[1];const unsigned scale=std::stoul(argv[2]);
    if(!scale || scale>6)return 3;
    const auto display=coord::DisplayMetrics{1920,1080,1920,1080,17};
    const auto xyz=[](double x,double y){return std::uint64_t(std::llround(x*16)+1728*16)|
        std::uint64_t(std::llround(y*16)+1824*16)<<16;};
    const auto word=[](double value){return std::bit_cast<std::uint32_t>(float(value));};
    std::vector<std::uint32_t> records;std::vector<double> expected;
    for(double fraction:{0.0,.25,.5,.9375})for(double extent:{8.0,17.25,64.0})
    for(int xsign:{-1,1})for(double du:{-32.0,-5.0,5.0,32.0})
    for(int ysign:{-1,1})for(int vsign:{-1,1}) {
        const double x0=100+fraction,x1=x0+xsign*extent,y0=100.25,y1=y0+ysign*7.5;
        at1::hud_packets::Pair pair;
        pair.first.original=xyz(x0,y0);pair.second.original=xyz(x1,y1);
        for(auto *vertex:{&pair.first,&pair.second}) {
            vertex->owner=1;vertex->epoch=1;vertex->frame=1;vertex->display=display;
        }
        const coord::RectD raw{128.5,200.5,128.5+du,200.5+vsign*7.0};
        coord::RectD normalized;if(!hud::gs_uv_to_window(pair,raw,normalized))return 4;
        const int low_x=int(std::ceil(std::min(x0,x1))),high_x=int(std::ceil(std::max(x0,x1)))-1;
        const int low_y=int(std::ceil(std::min(y0,y1))),high_y=int(std::ceil(std::max(y0,y1)))-1;
        for(int y:{low_y,(low_y+high_y)/2,high_y})for(int x:{low_x,(low_x+high_x)/2,high_x})
        for(unsigned k=0;k<scale*scale;++k) {
            std::array<std::uint32_t,32> rec{};rec[1]=1;
            rec[4]=word(x0);rec[5]=word(y0);rec[6]=word(x1-x0);rec[7]=word(y1-y0);
            rec[12]=rec[13]=0x80808080;rec[15]=word(raw.left*16);rec[16]=word(raw.top*16);rec[17]=word(1);
            rec[18]=word(raw.right*16);rec[19]=word(raw.bottom*16);rec[20]=word(1);
            rec[28]=x;rec[29]=y;rec[30]=k;rec[31]=scale>1;
            records.insert(records.end(),rec.begin(),rec.end());
            // The actual new helper supplies the UV mapping. The GPU witness
            // independently runs production shade_at to recover its source UV.
            const double px=x+(double(k%scale)+.5)/scale,py=y+(double(k/scale)+.5)/scale;
            expected.push_back(std::lerp(normalized.left,normalized.right,(px-x0)/(x1-x0)));
            expected.push_back(std::lerp(normalized.top,normalized.bottom,(py-y0)/(y1-y0)));
        }
    }
    std::ofstream r(output+"/records.bin",std::ios::binary),e(output+"/expected.bin",std::ios::binary);
    r.write(reinterpret_cast<const char *>(records.data()),records.size()*4);
    e.write(reinterpret_cast<const char *>(expected.data()),expected.size()*sizeof(double));
    if(!r || !e)return 5;
    std::cout<<expected.size()/2<<" sampling probes\n";
}
