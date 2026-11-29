#include "at1_window_ui.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

namespace ui=at1::window_ui;
namespace coordinates=at1::ui_coordinates;

// Dump both the real shipping encoder ABI and a source-level description.
// The GPU oracle reads the latter; it never decodes Packet.draws/atlas.
int main(int argc,char **argv) {
    if(argc!=6)return 2;
    const std::string out=argv[1];
    const int width=std::stoi(argv[2]),height=std::stoi(argv[3]);
    const int client_width=std::stoi(argv[4]),client_height=std::stoi(argv[5]);
    ui::Canvas c;c.space=coordinates::make_canvas({client_width,client_height,width,height,19});
    c.frame=81;c.owner_epoch=37;
    const double right=c.space.width;
    c.fills={
        {{0,0,right,1080},0xff372b19},
        {{8.125,30.375,286.875,242.625},0xb0a14e27},
        {{right-288.375,37.125,right-7.25,238.875},0xc067a54f},
        {{0,1053.625,right,1054.0},0xeec98a55},
        {{right-1.375,0,right,1080},0xffb5d399},
    };
    const auto glyph=[&](double x,double y,double size,bool high,unsigned seed,unsigned rgba) {
        ui::GlyphQuad q;q.x=x;q.y=y;q.tile_size=size;q.rgba=rgba;
        const unsigned side=high?96:24;
        auto storage=std::make_shared<at1::native_ui::HighGlyph>();storage->fill(0);
        auto *bytes=high?storage->data():q.glyph.alpha4.data();
        for(unsigned py=0;py<side;++py)for(unsigned px=0;px<side;++px) {
            const unsigned i=py*side+px;
            const unsigned ink=(px>side/5 && px<side*4/5 && py>side/8 && py<side*7/8)
                ?((px*3+py*5+seed)%16):0;
            bytes[i/2]|=ink<<((i%2)*4);
        }
        if(high)q.glyph.high=storage;
        c.glyphs.push_back(std::move(q));
    };
    glyph(37.125,61.25,39.5,true,1,0xf0f7d7b3);
    glyph(81.875,63.375,29.25,false,7,0xc7a3eff9);
    glyph(right-121.375,62.875,48,true,11,0xffd5b3f7);
    glyph(right-66.625,71.125,20.5,false,3,0xa0fffef9);
    const auto image=[&](coordinates::RectD bounds,ui::ImageSampling sampling,
                         std::optional<coordinates::RectD> uv,unsigned rgba) {
        ui::ImageQuad q;q.bounds=bounds;q.width=8;q.height=4;q.rgba=rgba;q.sampling=sampling;q.source_uv=uv;
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<8;++x) {
            const unsigned alpha[4]={0,67,151,255};
            q.pixels.push_back((17+x*29)|(31+y*61)<<8|(241-x*17-y*9)<<16|alpha[(x+3*y)%4]<<24);
        }
        c.images.push_back(std::move(q));
    };
    image({37.375,126.625,102.25,161.875},ui::ImageSampling::area,{},0xffffffff);
    image({111.125,127.375,178.625,164.25},ui::ImageSampling::nearest,coordinates::RectD{7.5,.5,.5,3.5},0xe7c4e1fb);
    image({185.875,129.125,249.375,165.625},ui::ImageSampling::nearest,coordinates::RectD{0,4,8,0},0xffffffff);
    image({right-198.125,128.375,right-128.75,166.125},ui::ImageSampling::area,coordinates::RectD{6.75,3.75,1.25,.25},0xc3d7c9f1);
    ui::Packet packet;if(!ui::encode(c,packet))return 3;
    std::ofstream draws(out+"/draws.bin",std::ios::binary);
    draws.write(reinterpret_cast<const char *>(packet.draws.data()),packet.draws.size()*sizeof(ui::Draw));
    std::ofstream atlas(out+"/atlas.bin",std::ios::binary);
    const auto atlas_words=packet.atlas.flatten();
    atlas.write(reinterpret_cast<const char *>(atlas_words.data()),atlas_words.size()*sizeof(std::uint32_t));
    std::ofstream ref(out+"/reference.json");ref<<std::setprecision(17);
    ref<<"{\"logical\":["<<c.space.width<<","<<c.space.height<<"],\"draws\":[";
    bool first=true;
    const auto begin=[&](coordinates::RectD r,unsigned rgba) {
        if(!first)ref<<',';first=false;
        ref<<"{\"bounds\":["<<r.left<<','<<r.top<<','<<r.right<<','<<r.bottom<<"],\"rgba\":"<<rgba;
    };
    for(const auto &f:c.fills){begin(f.bounds,f.rgba);ref<<",\"kind\":\"fill\"}";}
    for(const auto &q:c.images) {
        begin(q.bounds,q.rgba);const auto uv=q.source_uv.value_or(coordinates::RectD{0,0,double(q.width),double(q.height)});
        ref<<",\"kind\":\"image\",\"size\":["<<q.width<<','<<q.height<<"],\"nearest\":"<<(q.sampling==ui::ImageSampling::nearest?"true":"false")
           <<",\"uv\":["<<uv.left<<','<<uv.top<<','<<uv.right<<','<<uv.bottom<<"],\"pixels\":[";
        for(unsigned i=0;i<q.pixels.size();++i){if(i)ref<<',';ref<<q.pixels[i];}ref<<"]}";
    }
    for(const auto &q:c.glyphs) {
        begin({q.x,q.y,q.x+q.tile_size,q.y+q.tile_size},q.rgba);
        const unsigned side=q.glyph.high?96:24;const auto *bytes=q.glyph.high?q.glyph.high->data():q.glyph.alpha4.data();
        ref<<",\"kind\":\"glyph\",\"size\":["<<side<<','<<side<<"],\"alpha\":[";
        for(unsigned i=0;i<side*side;++i){if(i)ref<<',';ref<<((bytes[i/2]>>((i%2)*4))&15);}ref<<"]}";
    }
    ref<<"]}\n";
    if(!draws || !atlas || !ref)return 4;
    std::cout<<packet.draws.size()<<" window draws, "<<packet.atlas.size()<<" owned atlas words\n";
}
