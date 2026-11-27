#include "../native/at1_text_renderer.hpp"
#include "at1_window_ui.hpp"
#include <cassert>
#include <iostream>
#include <limits>
namespace ui=at1::window_ui;
struct Image {ui::Packet packet;};
static bool caption_font(char32_t ch,at1::native_ui::LabelGlyph &out) {
    using namespace at1::native_ui;
    static const auto tile=[] {
        auto value=std::make_shared<HighGlyph>();
        for(int y=16;y<48;++y)for(int x=8;x<28;++x)(*value)[y*48+x]=0xff;
        return value;
    }();
    if(ch!=U'Л' && ch!=U' ')return false;
    out={tile,ch==U' '?HighInkBounds{}:high_ink_bounds(*tile),48,64};
    return true;
}
static void title_label_layout() {
    using namespace at1::native_ui;
    const at1::ui_coordinates::source::Rect slot{30,20,180,80};
    constexpr int pen=80*16+4, y=35*16+8;
    LabelLayout centered;
    assert(at1::text_renderer::layout_label(U"Л Л",LabelRole::setting_value,pen,y,slot,caption_font,centered));
    assert(centered.count==2 && centered.cell==16);
    assert(centered.glyphs[1].x-centered.glyphs[0].x==2*48*16);
    assert(centered.bounds.left==68 && centered.bounds.right==92);
    Canvas freshly_painted;
    assert(at1::text_renderer::paint_label(U"Л Л",LabelRole::setting_value,pen,y,slot,0x203040,128,caption_font,freshly_painted));
    assert(freshly_painted.x==centered.bounds.left && freshly_painted.y==centered.bounds.top);
    assert(freshly_painted.width==unsigned(centered.bounds.right-centered.bounds.left));
    assert(freshly_painted.raster_scale==4 &&
           std::count(freshly_painted.rgba.begin(),freshly_painted.rgba.end(),0x80203040u)>0);
    const auto pixels=freshly_painted.rgba;
    assert(!at1::text_renderer::paint_label(U"Л ?",LabelRole::setting_value,pen,y,slot,0x203040,128,caption_font,freshly_painted));
    assert(freshly_painted.rgba==pixels); // a refused translation doesn't claim the old draw
    assert(!at1::text_renderer::layout_label(U"Л Л",LabelRole::setting_value,pen,y,{70,20,180,80},caption_font,centered));
    assert(centered.count==2 && centered.bounds.left==68);
    assert(at1::text_renderer::paint_label(U"Л",LabelRole::speaker_name,pen,y,slot,0x203040,128,caption_font,freshly_painted,24*16));
    assert(freshly_painted.x==75 && freshly_painted.width==11 && freshly_painted.y==39);
    assert(at1::text_renderer::paint_label(U" ",LabelRole::setting_value,pen,y,slot,0x203040,128,caption_font,freshly_painted));
    assert(freshly_painted.rgba.empty());
}
int main() {
    title_label_layout();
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
    // A different immutable glyph allocation with the same bytes shares
    // one tile; a change outside the hint must still allocate a new tile.
    auto extras=c;
    auto duplicate=std::make_shared<at1::native_ui::HighGlyph>(*high);
    auto collision=std::make_shared<at1::native_ui::HighGlyph>(*high);
    (*collision)[16]=0x4b;
    assert(at1::native_ui::high_glyph_hint(*collision)==at1::native_ui::high_glyph_hint(*duplicate));
    q.glyph.high=duplicate; extras.glyphs.push_back(q);
    q.glyph.high=collision; extras.glyphs.push_back(q);
    ui::Packet glyph_packet;assert(ui::encode(extras,glyph_packet));
    assert(glyph_packet.draws[4].offset==glyph_packet.draws[5].offset);
    assert(glyph_packet.draws[4].offset!=glyph_packet.draws[6].offset);
    assert(glyph_packet.atlas[glyph_packet.draws[6].offset+4]==0x3a3a3a4bu);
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
    // Reset the compositor under the same display revision (e.g. a surface
    // format change). The previously presented modal can no longer take input.
    pictures.reset();
    assert(!pictures.shown(metrics)[1] && !ui::presented(1,10,7));
    // The EE's next field HUD can retire into the back bank before the
    // display flips away from the menu. Real RGB-bank proof must select
    // the layer, without treating all 4:3 scanout as non-field.
    const auto a=ui::ColorBank::from_frame(0x010a0000u);
    const auto b=ui::ColorBank::from_frame(0x010a008cu);
    assert(a.valid() && b.valid() && a.bp==0 && b.bp==0x1180 && !a.same_rgb(b));
    assert(a.same_rgb({0,10,0}) && !a.same_rgb({0,11,1}) && !a.same_rgb({0,10,2}));
    const auto authored=[&](std::uint64_t f,std::uint64_t epoch=7){
        auto layer=std::make_shared<Image>();
        layer->packet=packet;layer->packet.space=ui::space();
        layer->packet.frame=f;layer->packet.owner_epoch=epoch;
        layer->packet.layer=ui::Layer::hud;layer->packet.authored_hud_base=true;
        return layer;
    };
    const auto f10=authored(10);
    assert(pictures.stage(f10));
    pictures.observe_authored_hud_bank(10,7,metrics,b);
    pictures.seal(10,a);assert(!pictures.shown(metrics)[0]); // old menu A, already-authored field B
    pictures.seal(10,a);assert(!pictures.shown(metrics)[0]); // a timer repeat cannot consume B
    const auto f11=authored(11);
    assert(pictures.stage(f11));
    pictures.observe_authored_hud_bank(11,7,metrics,a);
    pictures.seal(11,b);assert(pictures.shown(metrics)[0]==f10); // flip to matching field B
    const auto f12=authored(12);
    assert(pictures.stage(f12));pictures.observe_authored_hud_bank(12,7,metrics,b);
    auto expanded=std::make_shared<Image>(*f12);assert(pictures.stage(expanded));
    pictures.seal(12,a);assert(pictures.shown(metrics)[0]==f11); // another normal double-buffered field picture
    pictures.seal(13,b);assert(!pictures.shown(metrics)[0]); // no fresh field author, never replay onto a new menu
    auto f14=authored(14);
    assert(pictures.stage(f14));pictures.observe_authored_hud_bank(14,7,metrics,a);
    pictures.seal(14,a);assert(pictures.shown(metrics)[0]==f14); // immediate present, including classic 4:3
    auto f15=authored(15);
    assert(pictures.stage(f15));pictures.observe_authored_hud_bank(15,8,metrics,b); // foreign owner cannot attest
    pictures.seal(15,a);assert(pictures.shown(metrics)[0]==f15); // unknown metadata preserves established behavior
    const auto f16=authored(16);
    assert(pictures.stage(f16));pictures.observe_authored_hud_bank(16,7,metrics,b);
    pictures.seal(16,a);
    const auto f17=authored(17,8);
    assert(pictures.stage(f17));pictures.observe_authored_hud_bank(17,8,metrics,a);
    pictures.seal(17,b);assert(!pictures.shown(metrics)[0]); // epoch change revokes adjacent candidate
    pictures.reset();
    const auto f18=authored(18);
    assert(pictures.stage(f18));pictures.observe_authored_hud_bank(18,7,metrics,b);
    pictures.observe_authored_hud_bank(18,7,metrics,a); // conflicting receipts cannot authorize deferral
    pictures.seal(18,a);assert(pictures.shown(metrics)[0]==f18);
    // Alternate between authored and ordinary field draws in two banks.
    // The fallback is on the next bank; the scanned bank's old XYZs were
    // retired, so without its deferred canvas the meter vanishes.
    for(unsigned variant=0;variant<6;++variant) {
        pictures.reset();
        const auto first=authored(20);
        assert(pictures.stage(first));
        pictures.observe_authored_hud_bank(20,7,metrics,b);
        pictures.seal(20,a);assert(!pictures.shown(metrics)[0]);
        if(variant==0 || variant==1 || variant==3 || variant==4)
            assert(pictures.keep_encounter_fallback_ordered(21,7,metrics,variant==1?b:a));
        if(variant==2)
            assert(!pictures.keep_encounter_fallback_ordered(21,8,metrics,a));
        if(variant==3)
            assert(pictures.keep_encounter_fallback_ordered(21,7,metrics,b));
        if(variant==5)
            assert(!pictures.keep_encounter_fallback_ordered(22,7,metrics,a));
        const auto scanout=variant==4?a:b;
        pictures.seal(21,scanout);
        assert(pictures.shown(metrics)[0]==(variant==0?first:nullptr));
        pictures.seal(22,b);
        assert(!pictures.shown(metrics)[0]);
    }
    // A source seal may hold the same older HUD while the other bank is
    // rebuilt repeatedly. Age of that HUD is not age of the source witness.
    pictures.reset();
    auto keep=authored(100);
    assert(pictures.stage(keep));pictures.observe_authored_hud_bank(100,7,metrics,a);
    pictures.seal(100,a);
    for(std::uint64_t frame=101;frame<=104;++frame) {
        auto other=authored(frame);
        assert(pictures.stage(other));pictures.observe_authored_hud_bank(frame,7,metrics,b);
        pictures.seal(frame,a);assert(pictures.shown(metrics)[0]==keep);
    }
    assert(!pictures.keep_encounter_fallback_ordered(106,7,metrics,b)); // future receipt
    assert(!pictures.keep_encounter_fallback_ordered(104,7,metrics,b)); // already sealed
    assert(!pictures.keep_encounter_fallback_ordered(105,8,metrics,b)); // foreign epoch
    auto changed=metrics;++changed.revision;
    assert(!pictures.keep_encounter_fallback_ordered(105,7,changed,b)); // stale dimensions
    assert(pictures.keep_encounter_fallback_ordered(105,7,metrics,b));
    pictures.seal(105,a);assert(pictures.shown(metrics)[0]==keep);
    assert(pictures.keep_encounter_fallback_ordered(106,7,metrics,a)); // real same-bank overwrite
    pictures.seal(106,a);assert(!pictures.shown(metrics)[0]);
    assert(pictures.keep_encounter_fallback_ordered(107,7,metrics,b)); // field survives without canvases
    pictures.seal(107,a);assert(!pictures.shown(metrics)[0]);
    pictures.seal(108,a); // no fresh field evidence retires even owner-only state
    assert(!pictures.keep_encounter_fallback_ordered(109,7,metrics,b));

    // Missing, conflicting, or unsupported target receipts must not turn
    // an already accepted/suppressed native canvas into a new omission.
    for(unsigned variant=0;variant<4;++variant) {
        pictures.reset();auto accepted=authored(200);
        assert(pictures.stage(accepted));
        if(variant==1)pictures.observe_authored_hud_bank(200,7,metrics,{0,0,0});
        if(variant==2)pictures.observe_authored_hud_bank(200,7,metrics,{0,10,2});
        if(variant==3) {
            pictures.observe_authored_hud_bank(200,7,metrics,a);
            pictures.observe_authored_hud_bank(200,7,metrics,b);
        }
        pictures.seal(200,a);assert(pictures.shown(metrics)[0]==accepted);
        assert(!pictures.keep_encounter_fallback_ordered(201,7,metrics,b));
    }
    // A skipped source, new epoch, or generic HUD is never evidence that
    // the displayed field bank from the previous owner is still alive.
    for(unsigned variant=0;variant<5;++variant) {
        pictures.reset();auto old=authored(300);
        assert(pictures.stage(old));pictures.observe_authored_hud_bank(300,7,metrics,a);
        pictures.seal(300,a);
        if(variant<2) {
            const auto frame=variant==0?302u:301u;
            auto next=authored(frame,variant==1?8:7);
            assert(pictures.stage(next));pictures.observe_authored_hud_bank(frame,next->packet.owner_epoch,metrics,b);
            pictures.seal(frame,a);assert(!pictures.shown(metrics)[0]);
        } else if(variant==2) {
            auto generic=authored(301);generic->packet.authored_hud_base=false;
            assert(pictures.stage(generic));pictures.seal(301,a);
            assert(pictures.shown(metrics)[0]==generic);
            assert(!pictures.keep_encounter_fallback_ordered(302,7,metrics,b));
        } else {
            assert(pictures.keep_encounter_fallback_ordered(301,7,metrics,b));
            assert(pictures.keep_encounter_fallback_ordered(301,7,metrics,variant==3?a:ui::ColorBank{}));
            pictures.seal(301,a);assert(!pictures.shown(metrics)[0]);
        }
    }
    std::cout<<"window UI owned atlas, images, geometry, source-frame sealing and exact present receipts PASS\n";
}
