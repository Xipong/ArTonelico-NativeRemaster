#include "at1_battle_numbers.hpp"
#include "at1_battle_glyphs.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

using namespace at1::battle_numbers;

namespace {
Row stat(int current,int maximum,int step=16) {
    const auto a=format(current), b=format(maximum);
    assert(a && b);
    constexpr int right=120*16, y=40*16;
    const auto row=pair({*a,right-int(a->size*9)*step,y,step},
                        {*b,right+(45-int(b->size*9))*step,y,step});
    assert(row);
    return *row;
}
std::string text(const Row &row) {
    std::string out;
    for (unsigned i=0;i<row.glyphs();++i) out.push_back(row.scalar(i));
    return out;
}
}
int main(int argc,char **argv) {
    assert(format(0)->text()=="0");
    assert(format(7)->text()=="7");
    assert(format(999999)->text()=="999999");
    assert(!format(-1) && !format(1000000) && !format(INT32_MAX));
    assert(text(stat(1926,1926))=="1926/1926");
    assert(text(stat(514,576,12))=="514/576");
    const auto a=stat(2083,2617);
    const auto b=stat(2077,2617);
    assert(a.width()==b.width() && a.height()==14 && a.delimiter_x()==a.current.x+37*16);
    assert(a.maximum.x==a.delimiter_x()+8*16);
    auto far=a.maximum;far.x-=9*16;far.number=*format(26170);
    assert(!pair(a.current,far)); // no collapsing an overlapping fifth max glyph
    far=a.maximum;++far.y;
    assert(!pair(a.current,far));

    const auto burst=percentage({*format(999999),50*16,40*16,16});
    assert(burst && text(*burst)=="999999%" && burst->width()==136 && burst->height()==22);
    assert(burst->scalar(burst->storage_position(0))=='%');
    assert(text(*percentage({*format(500),50*16,40*16,16}))=="500%");
    assert(text(*percentage({*format(2130),50*16,40*16,16}))=="2130%");
    assert(!percentage({*format(2130),600*16,40*16,16}));

    Pending local;
    local.publish(a);local.publish(b);
    auto claims=local.snapshot();
    assert(text(claims[1])=="2083/2617" && text(claims[2])=="2077/2617");
    local.reset();
    for (const auto &claim:local.snapshot()) assert(!claim.serial);

    if (argc==2) {
        std::ifstream input(argv[1],std::ios::binary);
        assert(input);
        at1::resources::SourceAsset asset{"fixture","fpack/battle.fp","res/TIM/battle/AT_BATTLE.tm2.lzr",
            0,0,0,{std::istreambuf_iterator<char>(input),{}}};
        at1::resources::SourceCatalog catalog{};
        catalog.assets.push_back(std::move(asset));
        const auto atlas=at1::battle_glyphs::find_atlas(catalog);
        assert(atlas);
        const auto raster=[&](const Row &row) {
            std::vector<std::uint32_t> pixels(row.width()*row.height());
            assert(paint(row,[&](unsigned x,unsigned y){return atlas->pixel(x,y);},pixels));
            assert(std::any_of(pixels.begin(),pixels.end(),[](auto c){return c>>24;}));
            assert(std::none_of(pixels.begin(),pixels.end(),[](auto c){return (c>>24)>128;}));
            return pixels;
        };
        const auto first=raster(a), second=raster(b);
        bool changed=false;
        for (unsigned y=0;y<a.height();++y) for (unsigned x=0;x<a.width();++x) {
            if (first[y*a.width()+x]==second[y*a.width()+x]) continue;
            changed=true;
            assert(x<36); // current value only
        }
        assert(changed);
        for (int max:{1000,2000,3000,4000,5000,6000,7000,8000,9000})
            raster(stat(1,max,12));
        raster(stat(1926,1926));
        raster(*burst);
    }
    std::cout<<"PASS live-value formatting, right alignment, scope, overflow and original numeric glyph masks\n";
}
