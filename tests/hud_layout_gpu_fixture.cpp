// Actual HUD encoder bytes plus an independent source-level oracle description.
#include "at1_window_ui.hpp"
#include "at1_hud_layout.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

namespace ui=at1::window_ui;
namespace coords=at1::ui_coordinates;
namespace layout=at1::hud_layout;
using at1::ui_layout::Anchor;

struct Source {
    coords::RectD bounds;
    at1::ui_layout::Placement placement;
};

int main(int argc,char **argv) {
    if(argc!=9)return 2;
    const std::string out=argv[1],mode=argv[8];
    const int width=std::stoi(argv[2]),height=std::stoi(argv[3]);
    const ui::FittedViewport fit{std::stoi(argv[4]),std::stoi(argv[5]),std::stoi(argv[6]),std::stoi(argv[7])};
    ui::Canvas canvas;canvas.space=coords::make_canvas({width,height,width,height,19});
    canvas.frame=81;canvas.owner_epoch=37;canvas.layer=ui::Layer::hud;
    const auto instance=ui::hud_fitted_instances(canvas.space.display,fit);
    if(!instance || (mode!="anchors" && mode!="prefit-negative" && mode!="offscreen"))return 3;
    std::vector<Source> sources;
    for(const auto anchor:{Anchor::left,Anchor::center,Anchor::right}) {
        if(mode=="prefit-negative" && anchor!=Anchor::right)continue;
        for(const bool nearest:{false,true}) {
            // Separate swatches remain independent even when the fitted 4:3
            // picture makes all three artwork anchors nearly coincide.
            const double source_x=anchor==Anchor::left?100:anchor==Anchor::center?250:400;
            Source source{{source_x,nearest?180.0:70.0,source_x+64,nearest?220.0:110.0},{anchor,12.25,-5.5}};
            if(mode=="offscreen")source.placement.offset_x=1920;
            if(mode=="prefit-negative") {
                source.bounds.left=0;source.bounds.right=64;
                source.placement.offset_x=-48-(canvas.space.width-1440);
            }
            ui::ImageQuad image;
            image.bounds=layout::resolve(canvas.space,source.placement).to_canvas(source.bounds);
            image.width=11;image.height=7;image.rgba=0xe7c4e1fb;
            image.hud_anchor=anchor;image.aperture_clip=true;
            image.sampling=nearest?ui::ImageSampling::nearest:ui::ImageSampling::area;
            image.source_uv=nearest?coords::RectD{10.375,6.375,.625,.625}:coords::RectD{.375,.625,10.625,6.375};
            for(unsigned y=0;y<image.height;++y)for(unsigned x=0;x<image.width;++x) {
                const unsigned alpha[4]={0,67,151,255};
                image.pixels.push_back((17+x*19)|((31+y*31)<<8)|((241-x*11-y*9)<<16)|(alpha[(x+3*y)%4]<<24));
            }
            canvas.images.push_back(std::move(image));sources.push_back(source);
        }
    }
    ui::Packet packet;if(!ui::encode(canvas,packet))return 4;
    std::ofstream draws(out+"/draws.bin",std::ios::binary),atlas(out+"/atlas.bin",std::ios::binary);
    draws.write(reinterpret_cast<const char *>(packet.draws.data()),packet.draws.size()*sizeof(ui::Draw));
    const auto atlas_words=packet.atlas.flatten();
    atlas.write(reinterpret_cast<const char *>(atlas_words.data()),atlas_words.size()*sizeof(std::uint32_t));
    std::ofstream ref(out+"/reference.json");ref<<std::setprecision(17);
    ref<<"{\"logical\":["<<canvas.space.width<<","<<canvas.space.height<<"],\"first_instance\":"<<*instance<<",\"draws\":[";
    const auto rect=[&](coords::RectD r){ref<<'['<<r.left<<','<<r.top<<','<<r.right<<','<<r.bottom<<']';};
    for(unsigned i=0;i<canvas.images.size();++i) {
        const auto &image=canvas.images[i];const auto &source=sources[i];
        if(i)ref<<',';
        const auto name=source.placement.anchor==Anchor::left?"left":source.placement.anchor==Anchor::center?"center":"right";
        ref<<"{\"kind\":\"image\",\"anchor\":\""<<name<<"\",\"source_bounds\":";rect(source.bounds);
        ref<<",\"offset\":["<<source.placement.offset_x<<','<<source.placement.offset_y<<"],\"bounds\":";rect(image.bounds);
        ref<<",\"rgba\":"<<image.rgba<<",\"size\":["<<image.width<<','<<image.height<<"],\"nearest\":"
           <<(image.sampling==ui::ImageSampling::nearest?"true":"false")<<",\"uv\":";rect(*image.source_uv);
        ref<<",\"pixels\":[";
        for(unsigned j=0;j<image.pixels.size();++j){if(j)ref<<',';ref<<image.pixels[j];}
        ref<<"]}";
    }
    ref<<"]}\n";
    if(!draws || !atlas || !ref)return 5;
    std::cout<<packet.draws.size()<<" encoded HUD images\n";
}
