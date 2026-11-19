#include "at1_window_ui.hpp"
#include <cassert>
#include <iostream>
#include <limits>
namespace ui=at1::window_ui;
struct Image {ui::Packet packet;};
int main() {
    auto metrics=at1::ui_coordinates::DisplayMetrics{1280,720,2560,1440,9};
    ui::publish_display(metrics);
    ui::Canvas c;c.space=ui::space();c.frame=11;c.owner_epoch=7;
    c.fills.push_back({{0,0,1920,1080},0xff332211});
    ui::GlyphQuad q;q.x=100.125;q.y=40.25;q.tile_size=39.5;q.glyph.alpha4.fill(0xf0);
    c.glyphs={q,q};c.glyphs[1].x+=45.25;
    auto high=std::make_shared<at1::native_ui::HighGlyph>();high->fill(0x3a);
    q.glyph.high=high;q.x=300.875;c.glyphs.push_back(q);
    c.images.push_back({{800.25,60.5,830.75,100.125},2,2,{0xff0000ff,0xff00ff00,0xffff0000,0},0xffffffff});
    assert(ui::valid(c));ui::Packet packet;assert(ui::encode(c,packet));
    assert(packet.draws.size()==5 && packet.atlas.size()==4+72+1152);
    assert(packet.draws[2].offset==packet.draws[3].offset && packet.draws[4].side==96);
    assert(packet.draws[2].left==100.125f && packet.draws[2].right==139.625f);
    const auto owned=packet.atlas;high->fill(0);c.images[0].pixels[0]=0;c.glyphs[0].glyph.alpha4.fill(0);
    assert(packet.atlas==owned);
    const auto original=c;
    c.glyphs[0].tile_size=std::numeric_limits<double>::quiet_NaN();assert(!ui::encode(c,packet) && packet.atlas==owned);
    c=original;c.fills[0].bounds.right=1920.1;assert(!ui::valid(c));
    c=original;c.images[0].pixels.pop_back();assert(!ui::valid(c));
    c=original;c.images[0].source_uv=at1::ui_coordinates::RectD{2,1.5,0,.5};
    c.images[0].sampling=ui::ImageSampling::nearest;
    ui::Packet cropped;assert(ui::encode(c,cropped));
    assert(cropped.draws[1].side==0xc0000002u && cropped.draws[1].u0==2 && cropped.draws[1].u1==0);
    c.images[0].source_uv->top=2.01;assert(!ui::valid(c));
    c=original;c.images[0].source_uv=at1::ui_coordinates::RectD{0,0,0,1};assert(!ui::valid(c));
    c=original;c.images[0].source_uv=at1::ui_coordinates::RectD{0,0,std::numeric_limits<double>::infinity(),1};assert(!ui::valid(c));
    c=original;c.owner_epoch=0;assert(!ui::valid(c));
    c=original;c.frame=0;assert(!ui::valid(c));
    ui::Pictures<Image> pictures;
    auto modal=std::make_shared<Image>();modal->packet=packet;
    auto hud=std::make_shared<Image>();hud->packet=packet;hud->packet.layer=ui::Layer::hud;hud->packet.owner_epoch=8;
    assert(pictures.stage(modal) && pictures.stage(hud));
    assert(!pictures.shown(metrics)[0] && !pictures.shown(metrics)[1]);
    assert(!ui::presented(11,9,7));
    ui::record_presented({11,9,7,ui::Layer::hud},true);
    assert(!ui::presented(11,9,7) && ui::presented(11,9,7,ui::Layer::hud));
    pictures.seal(11);auto shown=pictures.shown(metrics);
    assert(shown[0]==hud && shown[1]==modal);
    assert(!pictures.stage(modal)); // late draw cannot rewrite a retained frame
    ui::record_presented({11,9,7},false);assert(!ui::presented(11,9,7));
    ui::record_presented({11,9,7},true);assert(ui::presented(11,9,7));
    assert(!ui::presented(12,9,7) && !ui::presented(11,9,8));
    pictures.seal(11);assert(pictures.shown(metrics)[1]==modal); // repeat
    pictures.seal(12);assert(!pictures.shown(metrics)[0] && !pictures.shown(metrics)[1]);
    assert(!ui::presented(11,9,7)); // next source with no layer retires proof
    // Changed DPI at identical drawable size still invalidates the layer/ACK.
    ++metrics.revision;metrics.client_width=1707;metrics.client_height=960;
    ui::publish_display(metrics);assert(!ui::presented(11,9,7));
    ui::record_presented({11,9,7},true);assert(!ui::presented(11,9,7));
    pictures.reset();modal->packet.frame=1;modal->packet.space=ui::space();
    assert(pictures.stage(modal));pictures.seal(1);assert(pictures.shown(metrics)[1]==modal);
    ui::record_presented({1,10,7},true);assert(ui::presented(1,10,7));
    ui::reset_presented();assert(!ui::presented(1,10,7));
    std::cout<<"window UI owned atlas, images, geometry, source-frame sealing and exact present receipts PASS\n";
}
