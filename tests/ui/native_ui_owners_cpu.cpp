// Exercise native text/HUD owners without CPU, guest RAM, GIF or GS inputs.
#include "at1_text_renderer.hpp"
#include "at1_ui_canvas.hpp"
#include <iostream>
#include <stdexcept>

namespace {
namespace text=at1::text_renderer;
namespace canvas=at1::ui_canvas;
namespace ui=at1::window_ui;
void check(bool value,const char *why){if(!value)throw std::runtime_error(why);}
unsigned outlines{};
bool missing=false;
bool outline(char32_t ch,at1::native_ui::HighGlyph &tile,int &advance) {
    ++outlines;
    if(missing || ch==U'?' )return false;
    tile.fill(0xff);advance=88;return true;
}
unsigned selected_outlines{};
bool selected_outline(char32_t,at1::native_ui::HighGlyph &tile,int &advance) {
    ++selected_outlines;
    tile.fill(0);
    for(unsigned y=24;y<72;++y)
        for(unsigned x=12;x<36;++x)tile[y*48+x]=0xff;
    advance=52;return true;
}
ui::Canvas accepted;
bool reject=false;
bool receive(const ui::Canvas &value) {
    check(ui::valid(value),"invalid candidate reached renderer");
    if(reject)return false;
    accepted=value;return true;
}
bool no_storage(const ui::Canvas &){throw std::bad_alloc();}
void font_lifetime() {
    text::GlyphCache renderer;
    at1::native_ui::LabelGlyph first,again,unavailable;
    check(!renderer.glyph(U'A',first),"unbound face emitted ink");
    check(renderer.bind(outline,80) && renderer.glyph(U'A',first) &&
          renderer.glyph(U'A',again) && first.tile==again.tile && outlines==1,
          "same face rerasterized or did not retain immutable glyph");
    check(first.advance==88 && first.baseline==80 && first.ink.x1==96,
          "font metrics or outline bounds changed");
    check(!renderer.glyph(U'?',unavailable) && !renderer.glyph(U'?',unavailable) && outlines==2,
          "missing outline did not retain one refusal");
    check(!renderer.bind(nullptr,80) && !renderer.ready() && !renderer.glyph(U'A',again),
          "failed rebind revived the previous font");
    missing=true;
    check(renderer.bind(outline,72) && !renderer.glyph(U'A',again) && outlines==3,
          "old positive tile escaped into the new face");
    missing=false;
    check(renderer.bind(outline,72) && renderer.glyph(U'A',again) && again.baseline==72 &&
          again.tile!=first.tile && outlines==4,"rebind retained stale refusal or metrics");
    check((*first.tile)[0]==0xff,"rebinding invalidated an already owned glyph");
}
void independent_font_owners() {
    text::GlyphCache menu,dialogue;
    check(menu.bind(outline,80) && dialogue.bind(selected_outline,64),"independent font bind");
    at1::native_ui::LabelGlyph stock,selected,again;
    check(menu.glyph(U'A',stock) && dialogue.glyph(U'A',selected) &&
          stock.tile!=selected.tile && stock.advance==88 && selected.advance==52 &&
          stock.baseline==80 && selected.baseline==64,"same scalar shared different face metrics/ink");
    const auto render=[](const at1::native_ui::LabelGlyph &glyph,at1::native_ui::Canvas &out) {
        const std::array<text::PlacedGlyph,1> ink{{{glyph,10*16,20*16,0x80ffffff}}};
        return text::paint_placed(ink,24*16,24*16,{0,0,640,448},out);
    };
    at1::native_ui::Canvas menu_canvas,dialogue_canvas,retained;
    check(render(stock,menu_canvas) && render(selected,dialogue_canvas) &&
          menu_canvas.x==10 && menu_canvas.width==24 && dialogue_canvas.x==16 && dialogue_canvas.width==12,
          "selected face did not reach the native painter independently");
    const auto menu_calls=outlines;
    check(!dialogue.bind(nullptr,64) && !dialogue.glyph(U'A',again) &&
          menu.glyph(U'A',again) && again.tile==stock.tile && outlines==menu_calls && selected_outlines==1,
          "selected-face refusal invalidated or rerasterized the menu face");
    check(render(selected,retained) && retained.rgba==dialogue_canvas.rgba,
          "face retirement changed already published native ink");
}
void native_glyph_draw() {
    text::GlyphCache renderer;check(renderer.bind(outline,80),"font bind");
    at1::native_ui::LabelGlyph glyph;check(renderer.glyph(U'A',glyph),"glyph");
    const std::array<text::PlacedGlyph,2> ink{{{glyph,3*16,4*16,0x80ffffff},
                                           {glyph,620*16,430*16,0x40887766}}};
    at1::native_ui::Canvas result;
    check(text::paint_placed(ink,352,352,{0,0,640,448},result) &&
          result.x==3 && result.y==4 && result.width==637 && result.height==444 &&
          result.raster_scale==4,"source-independent fixed16 placement/clip changed");
    check(result.rgba.front()==0x80ffffff && result.rgba.back()==0x40887766,
          "native text lost opacity or clipped visible edge ink");
    const auto prior=result;
    auto invalid=ink;invalid[1].glyph.tile.reset();
    check(!text::paint_placed(invalid,352,352,{0,0,640,448},result) && result.rgba==prior.rgba,
          "late missing glyph replaced an accepted canvas");
    check(!text::paint_placed(ink,0,352,{0,0,640,448},result) && result.rgba==prior.rgba,
          "invalid cell replaced an accepted canvas");
    check(text::paint_placed(std::span(ink).first(1),352,352,{100,100,200,200},result) && !result.width && result.rgba.empty(),
          "fully clipped native text did not retire to an empty result");
}
void native_hud_draw() {
    ui::publish_display({1280,720,1920,1080,7});
    const canvas::Frame frame{ui::space(),20,91};
    canvas::Hud owner;
    ui::ImageQuad overlay;overlay.bounds={1,2,3,4};overlay.width=overlay.height=1;overlay.pixels={0x11223344};
    check(owner.append(frame,overlay,receive) && accepted.images.size()==1,"native HUD producer refused");
    ui::Canvas base;base.space=frame.space;base.frame=frame.number;base.owner_epoch=frame.epoch;
    base.layer=ui::Layer::hud;base.authored_hud_base=true;
    auto image=overlay;image.pixels={0xaabbccdd};base.images.push_back(image);
    reject=true;
    check(!owner.prepend_authored(base,receive) && owner.pending().images.size()==1 &&
          owner.pending().images.front().pixels==overlay.pixels,"refused native base discarded accepted overlay");
    reject=false;
    check(owner.prepend_authored(base,receive) && accepted.images.size()==2 &&
          accepted.images[0].pixels==image.pixels && accepted.images[1].pixels==overlay.pixels,
          "late native base did not precede the existing overlay");
    check(!owner.prepend_authored(base,receive),"one frame accepted two native bases");
    check(!owner.append(frame,overlay,no_storage) && owner.pending().images.size()==2,
          "throwing render receipt retained an unaccepted overlay");
    auto stale=frame;--stale.number;
    check(!owner.append(stale,overlay,receive) && owner.pending().frame==20,
          "stale producer replaced the live native frame");
    auto restart=frame;restart.number=1;++restart.epoch;
    check(owner.append(restart,overlay,receive) && owner.pending().frame==1 &&
          owner.pending().images.size()==1,"new UI lifetime retained the prior composition");
    owner.reset();check(owner.pending().images.empty(),"reset retained native images");
}
}
int main() try {
    font_lifetime();independent_font_owners();native_glyph_draw();native_hud_draw();
    std::cout<<"native text and UI canvas ownership PASS\n";
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
