#include "../native_ink_reference.hpp"
// Production dialogue painter with controlled guest RAM and font/output boundaries.
// No game, GDI or GPU is executed: this checks real canvas admission and RAM continuation.
#include "../../native/at1_ui_text.cpp"
#include "../../native/at1_name_text.cpp"
#include <chrono>
#include <iostream>
#include <tuple>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("MMIO ld8"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("MMIO ld16"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("MMIO ld32"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("MMIO ld64"); }
void slow_st8(std::uint32_t,std::uint8_t) { throw std::runtime_error("MMIO st8"); }
void slow_st16(std::uint32_t,std::uint16_t) { throw std::runtime_error("MMIO st16"); }
void slow_st32(std::uint32_t,std::uint32_t) { throw std::runtime_error("MMIO st32"); }
void slow_st64(std::uint32_t,std::uint64_t) { throw std::runtime_error("MMIO st64"); }
namespace at1_text {
unsigned translated_scalar_lookups{};
bool layout_live=true;
char32_t translated_glyph_scalar(std::uint16_t pair) { ++translated_scalar_lookups;return pair==0x8446 ? U'Ё' : 0; }
bool owns_dialogue_layout(std::uint32_t slot,std::uint32_t ptr) { return layout_live && slot==0xc3fb98 && ptr==0x1740000; }
}
}

using namespace ps2;
namespace labels=ps2::at1_ui_text;
namespace speaker=ps2::at1_name_text;
namespace ui=at1::native_ui;
namespace {
constexpr unsigned frame=0x1700000,slot=0xc3fb98,text=slot+64,ctx=0x1720000,source=slot+244;
constexpr labels::MenuCodepoint codec[]{{0x8341,U'ア'},{0x8343,U'イ'}};
unsigned submitted{};
const ui::InkGeometry *last_pixels{};
ui::Canvas captured;
void check(bool ok,const char *why) { if(!ok) throw std::runtime_error(why); }
bool submit(ui::Canvas canvas) {
    check(ui::valid(canvas),"invalid submitted dialogue");
    ++submitted;last_pixels=canvas.ink.get();captured=ink_reference::raster(canvas);return true;
}
bool refuse(ui::Canvas canvas) {
    check(ui::valid(canvas),"invalid rejected dialogue");
    ++submitted;return false;
}
bool submit_allocation_refusal(ui::Canvas canvas) {
    check(ui::valid(canvas),"invalid allocation-refused dialogue");
    ++submitted;throw std::bad_alloc();
}
bool glyph(char32_t,ui::LabelGlyph &out) {
    auto tile=std::make_shared<ui::HighGlyph>();tile->fill(255);
    out={tile,ui::high_ink_bounds(*tile),96,96};return true;
}
bool fine_cross(char32_t,ui::LabelGlyph &out) {
    auto tile=std::make_shared<ui::HighGlyph>();
    for(unsigned i=0;i<96;++i) {
        (*tile)[i*48+3]|=0xf0; // column 7, skipped by 96→88 centre sampling in a 22px cell
        (*tile)[7*48+i/2]|=0xf<<(4*(i&1));
    }
    out={tile,ui::high_ink_bounds(*tile),96,96};return true;
}
bool dialogue_cached_outline(char32_t,ui::HighGlyph &tile,int &advance) {
    tile.fill(255);advance=96;return true;
}
bool speaker_outline(char32_t ch,ui::HighGlyph &tile,int &advance) {
    // Outline inside the original 116x24 box, with per-codepoint metrics and
    // partial coverage so that changed names, subpixels and fade change RGBA.
    advance=36+int(ch%8);
    const auto right=32+int(ch%6);
    for(int y=12;y<84;++y) for(int x=6;x<right;++x)
        tile[y*48+x/2]|=(x==6 || y==12 ? 8 : 15)<<(4*(x&1));
    return ch!=U'?';
}
bool uncached_speaker(char32_t ch,ui::LabelGlyph &glyph) {
    return labels::bundled_label_glyph(ch,glyph);
}
bool other_speaker_outline(char32_t ch,ui::HighGlyph &tile,int &advance) {
    if(!speaker_outline(ch,tile,advance)) return false;
    tile[40*48+10]=0;
    return true;
}
bool allocation_refusal(char32_t,ui::LabelGlyph &) { throw std::bad_alloc(); }
unsigned capacity_calls{};
bool capacity_support_all{},capacity_throw{};
bool capacity_outline(char32_t scalar,ui::HighGlyph &tile,int &advance) {
    ++capacity_calls;
    if(capacity_throw) {capacity_throw=false;throw std::bad_alloc();}
    if(!capacity_support_all && scalar!=U'A')return false;
    tile.fill(0x88);advance=48;return true;
}
unsigned menu_glyphs{}, translated_glyphs{};
bool menu_face(char32_t c, ui::LabelGlyph &out) {
    ++menu_glyphs;
    check(c==U'ア' || c==U'イ',"translated character used the menu face");
    return glyph(c,out);
}
bool selected_face(char32_t c, ui::LabelGlyph &out) {
    ++translated_glyphs;
    check(c==U'Ё',"original character used the Cyrillic face");
    return fine_cross(c,out);
}
Cpu prepare() {
    std::fill_n(g_ram+frame,2240,0);std::fill_n(g_ram+slot,480,0);
    st16(slot,1);st32(text,source);st8(text+4,16);st8(text+31,255);
    st16(text+22,352);st16(text+24,352);st16(text+174,100);st16(text+176,100);
    st8(source,0x83);st8(source+1,0x41);st8(source+2,0x83);st8(source+3,0x43);
    st64(frame+2144,0x13e8c0);st64(frame+2160+64,0x13e9c0);
    Cpu c{};c.r[29].w[0]=frame;c.r[16].w[0]=text;c.r[17].w[0]=ctx;c.r[28].w[0]=0xa7ea70;
    return c;
}
void record(unsigned index,unsigned x,unsigned y) {
    Cpu leaf{};leaf.r[6].w[0]=frame;leaf.r[5].w[0]=text;
    leaf.r[29].w[0]=frame-32;leaf.r[31].w[0]=0x13214c;
    for(unsigned at=0;at<16;at+=4) st32(frame+at,128);
    st32(frame+16,(1728+x)*16);st32(frame+20,(1824+y)*16);st32(frame+36,ld32(text)+index*2);
    check(labels::dialogue_glyph(leaf) && leaf.pc==0x13214c &&
          ld32(frame+labels::dialogue_count)==index+1,"admitted glyph did not retire into the journal");
}
}
int main(int argc,char **argv) { try {
    check(argc==2,"one scenario required");
    {
        constexpr unsigned at=0x1f00ffe;
        ram_revision::Proof proof;
        unsigned scans=0;
        const auto verify=[&]{++scans;return true;};
        check(proof.check(at,6,verify) && proof.check(at,6,verify) && scans==1,
              "stable source proof still scans");
        ram_revision::written(at+0x2000000,1);
        check(proof.check(at,6,verify) && scans==2,"EE mirror write missed source proof");
        ram_revision::written(at+3,1);
        check(proof.check(at,6,verify) && scans==3,"second-page write missed source proof");
        ram_revision::written(at+0x2000,1);
        check(proof.check(at,6,verify) && scans==3,"unrelated page invalidated source proof");
        check(proof.check(at,6,verify),"stable revision proof lost");
        ram_revision::written(at,1);
        check(!proof.check(at,6,[]{return false;}),"changed bytes accepted");
        check(proof.check(at,6,verify) && scans==4,"failed validation became a permanent proof");
    }
    const std::string_view scenario=argv[1];
    ui::install(submit,nullptr);labels::label_font=glyph;
    auto cpu=prepare();
    if(scenario=="empty-reveal") {
        namespace dialogue=at1::dialogue_scene;
        constexpr unsigned stack=frame+labels::dialogue_frame;
        struct Completion {dialogue::Edge edge;std::uint64_t serial;};
        static std::vector<Completion> completions;
        dialogue::source_now.store(+[]() -> std::uint64_t {return 41;});
        dialogue::enqueue.store(+[](dialogue::Edge edge,const dialogue::Ticket &ticket) {
            completions.push_back({edge,ticket.serial});return true;
        });
        ::at1::camera::publish_x_scale(::at1::camera::x_scale({16,9}));
        const dialogue::Placement moved{{8,40,226,150},-54,8};
        for (const auto outcome:{dialogue::Edge::finish_empty_body,dialogue::Edge::finish,dialogue::Edge::cancel}) {
            const unsigned canvas_before=submitted;
            const auto events_before=completions.size();
            cpu=prepare();
            dialogue::begin(slot,stack,ctx,moved);
            if (outcome!=dialogue::Edge::cancel) {
                check(labels::begin_dialogue(cpu,codec),"reveal owner refused its text");
                if (outcome==dialogue::Edge::finish) record(0,14,55);
                check(labels::finish_dialogue(cpu,codec)==2,"native reveal failed to finish");
            } else {
                st8(source,'Z');
                check(!labels::begin_dialogue(cpu,codec) && labels::finish_dialogue(cpu,codec)==0,
                      "unsupported body obtained an ink receipt");
            }
            dialogue::leave(stack,slot,ctx,true);
            check(completions.size()==events_before+2 && completions[events_before].edge==dialogue::Edge::begin &&
                  completions[events_before].serial==completions.back().serial && completions.back().edge==outcome &&
                  submitted==canvas_before+unsigned(outcome==dialogue::Edge::finish),
                  "empty reveal, visible ink and body refusal lost their distinct results");
        }
        ::at1::camera::publish_x_scale(::at1::camera::x_scale({4,3}));
        const auto events_before=completions.size();
        dialogue::begin(slot,stack,ctx,moved);
        check(completions.size()==events_before,"classic aperture received a widescreen placement");
        dialogue::enqueue.store(nullptr);
        dialogue::source_now.store(nullptr);
    } else if(scenario=="glyph-capacity") {
        for(auto *cache:{&labels::label_renderer,&labels::dialogue_renderer}) {
            check(cache->bind(capacity_outline,80),"capacity font bind");
            capacity_calls=0;capacity_support_all=false;
            ui::LabelGlyph held,glyph;
            check(cache->glyph(U'A',held),"cold supported glyph refused");
            const auto tile=held.tile;
            for(char32_t scalar=0x3400;scalar<0x3400+3000;++scalar)
                check(!cache->glyph(scalar,glyph),"absent outline accepted");
            const auto before=capacity_calls;
            check(cache->glyph(U'A',glyph) && capacity_calls==before+1,
                  "negative entries changed support after capacity");
            check(held.tile==tile && (*tile)[0]==0x88 && held.advance==48,
                  "eviction invalidated an earlier draw's glyph");
            check(!cache->glyph(0x3400+2999,glyph) && capacity_calls==before+1,
                  "recent negative lookup was not cached");
            capacity_support_all=true;
            check(cache->bind(capacity_outline,80),"positive font bind");
            for(char32_t scalar=0x3400;scalar<0x3400+3000;++scalar)
                check(cache->glyph(scalar,glyph),"positive cache capacity refused a supported scalar");
            capacity_throw=true;
            try {cache->glyph(U'B',glyph);check(false,"fixture allocation failure not reached");}
            catch(const std::bad_alloc &) {}
            check(cache->glyph(U'B',glyph),"failed optional insertion poisoned the glyph result");
            check(!cache->bind(nullptr,80) && !cache->glyph(U'B',glyph),"failed rebind retained the previous face");
            check(cache->bind(capacity_outline,80) && cache->glyph(U'A',glyph),"rebound face inherited old misses");
        }
    } else if(scenario=="coverage-parameters") {
        check(labels::label_renderer.bind(speaker_outline,80),"coverage outline binding");
        labels::label_font=labels::bundled_label_glyph;
        constexpr at1::ui_coordinates::source::Rect clip{0,0,640,448};
        unsigned draws=0;
        for(auto role:{ui::LabelRole::menu_item,ui::LabelRole::inventory_translation,ui::LabelRole::speaker_name}) {
            std::shared_ptr<const ui::InkGeometry> retained;
            for(unsigned opacity=1;opacity<=128;++opacity) {
                const int x=(160+int(opacity%3))*16+3,y=(100+int(opacity%2))*16+5;
                const unsigned rgb=(opacity*131u)|(0x42u<<8)|(0x91u<<16);
                ui::Canvas expected,scratch;
                check(at1::text_renderer::paint_label(U"アЁA",role,x,y,clip,rgb,
                      role==ui::LabelRole::speaker_name?128:opacity,labels::bundled_label_glyph,expected),"label oracle");
                if(role==ui::LabelRole::speaker_name)
                    check(at1::text_renderer::outline_name(expected,clip,opacity),"outline oracle");
                const auto *actual=labels::prepare_label(U"アЁA",role,x,y,clip,rgb,opacity,scratch);
                check(actual && actual->rgba.empty() && actual->ink,"label repainted dense ink");
                const auto resource=actual->ink;
                if(!retained)retained=resource;
                check(resource==retained,"tint/fade/integer position replaced immutable coverage");
                check(actual->x==expected.x && actual->y==expected.y && actual->width==expected.width &&
                      actual->height==expected.height,"label placement changed");
                const auto rendered=ink_reference::raster(*actual);
                for(unsigned y=0;y<actual->height*4;++y)for(unsigned x=0;x<actual->width*4;++x) {
                    const auto pixel=expected.rgba[y*expected.width*4+x];
                    check(rendered.rgba[y*actual->width*4+x]==(pixel>>24?pixel:0),"label/outline integer fade or tint changed");
                }
                ++draws;
            }
            ui::Canvas scratch;
            check(!labels::prepare_label(U"アЁA",role,160*16+3,100*16+5,{0,0,1,1},0xffffff,128,scratch),
                  "warm coverage bypassed the current clip");
            const auto *fractional=labels::prepare_label(U"アЁA",role,160*16+4,100*16+5,clip,0xffffff,128,scratch);
            check(fractional && fractional->ink!=retained,"fractional phase missing from coverage identity");
        }
        ui::LabelGlyph crossed,filled;
        check(fine_cross(U'A',crossed) && glyph(U'B',filled),"placed coverage fixtures");
        for(int phase:{0,1,7,15})for(unsigned opacity:{1u,7u,64u,127u,128u}) {
            const std::array<at1::text_renderer::PlacedGlyph,3> placed{{
                {crossed,20*16+phase,20*16+phase,0x00e03010u|(opacity<<24)},
                {filled,22*16+phase,21*16+phase,0x000fbe71u|(std::min(128u,opacity+1)<<24)},
                {crossed,22*16+phase,21*16+phase,0x00421ef1u|(opacity<<24)}}};
            ui::Canvas expected;
            check(at1::text_renderer::paint_placed(placed,352,336,clip,expected),"placed integer oracle");
            ui::Canvas actual;
            check(at1::text_renderer::make_dialogue_ink(placed,352,336,clip,actual,true) &&
                  ui::valid(actual) && actual.ink && actual.rgba.empty(),"positioned outline instances");
            const auto rendered=ink_reference::raster(actual);
            check(actual.x==expected.x && actual.y==expected.y && actual.width==expected.width &&
                  actual.height==expected.height && rendered.rgba==expected.rgba,
                  "overlapping per-glyph colour/opacity changed the winning ink");
            auto next=placed.front();next.x16+=16;next.rgba^=0x123456u;
            ui::Canvas advanced;
            check(at1::text_renderer::make_dialogue_ink(std::span(&next,1),352,336,clip,advanced,true) &&
                  advanced.ink->glyphs.front().tile==actual.ink->glyphs.front().tile,
                  "revealed/translated prefix lost the immutable outline");
            unsigned uploads=0;
            std::vector<std::uint32_t> stream;
            check(ui::make_ink_stream(actual,[&](const auto &,unsigned &offset){
                offset=uploads++*1152;return true;
            },stream) && uploads==2 && stream.size()<256,
                  "instance transport did not share identical glyphs or allocated dense data");
            ++draws;
        }
        check(labels::label_renderer.bind([](char32_t,ui::HighGlyph &,int &){return false;},80),"direct font rebind");
        ui::Canvas stale;
        check(!labels::prepare_label(U"アЁA",ui::LabelRole::menu_item,160*16+3,100*16+5,clip,
              0xffffff,128,stale),"rebound face inherited a prepared label from another generation");
        std::cout<<"immutable coverage draws="<<draws<<" label resources=3 dense draw samples=0\n";
    } else if(scenario=="centered-widget") {
        // A source-bound style-1 card title uses retail fixed-count centering
        // whereas the translated glyph hook uses measured proportional steps.
        constexpr unsigned widget=0x1760000,base=0x1770000,jp=0x1780000,ru=0x1790000;
        constexpr unsigned count=13,d=18*16,advance=d/2,origin=(1728+40)*16,anchor=origin+80*16;
        labels::state.proportional=true;
        labels::Target row;row.source=jp;row.pointer=ru;row.original={0x82,0xa0,0x82,0xa2,0};
        for(unsigned i=0;i<count;++i) {
            row.ordinary.push_back(unsigned(row.target.size()));row.target.insert(row.target.end(),{0x84,0x46});
        }
        row.target.push_back(0);labels::state.metrics.push_back({0x8446,{12,12}});
        std::copy(row.original.begin(),row.original.end(),g_ram+jp);
        std::copy(row.target.begin(),row.target.end(),g_ram+ru);
        labels::state.targets.push_back(row);labels::state.static_sources.emplace_back(jp,0);
        labels::state.base=ru;labels::state.static_blob_offsets.emplace_back(0,0);
        for(unsigned type:{15u,16u}) {
            const auto o=base+(type==15?464u:656u);
            std::fill_n(g_ram+o,180,0);
            st16(widget+4,80);st16(widget+12,type);st32(widget+24,jp);
            st32(o,jp);st32(o+8,anchor);st8(o+4,17);st8(o+30,100);st8(o+31,255);
            st16(o+22,d);st16(o+24,d);st16(o+174,100);st16(o+176,100);
            Cpu card{};card.r[29].w[0]=base;card.r[31].w[0]=0x117640;
            card.r[21].w[0]=widget;card.r[22].w[0]=origin;
            labels::Scope scope{base,o,jp,ru,2160,0};
            // At 1325d0 the fixed count would center an oversized cell run;
            // actual width is the last full quad plus previous advances.
            const unsigned measured=d+(count-1)*advance;
            const auto left_before=anchor-count*d/2;
            check(left_before+measured/2<anchor-3*16,"fixture did not reproduce left title drift");
            check(labels::fit_centered_widget(card,row,scope),"authenticated centered widget not fitted");
            const auto left=ld32(o+8)-count*d/2;
            check(left+measured/2==anchor && ld16(o+22)==d && scope.caption_anchor==anchor,
                  "translated title did not center its measured glyph span");
            st32(o,ru);labels::state.scopes.push_back(scope);
            card.r[29].w[0]=base-2160;card.r[16].w[0]=o;
            labels::end(card,0x1324fc);
            check(ld32(o)==jp && ld32(o+8)==anchor && ld16(o+22)==d && labels::state.scopes.empty(),
                  "centered title left a shifted anchor behind after draw");
            card.r[29].w[0]=base;scope={base,o,jp,ru,2160,0};
            // Measured widths and partial reveal already have separate
            // semantics. Never compensate twice or disturb a foreign object.
            st16(o+48,1);check(!labels::fit_centered_widget(card,row,scope),"measured layout compensated twice");st16(o+48,0);
            st8(o+31,4);check(!labels::fit_centered_widget(card,row,scope),"partial-reveal title compensated");st8(o+31,255);
            st32(widget+24,jp+2);check(!labels::fit_centered_widget(card,row,scope),"foreign source admitted");st32(widget+24,jp);
            check(ld32(o+8)==anchor && !scope.caption_cell,"refusal shifted source anchor");
        }
        check(submitted==0,"centered stock glyph path must not claim native canvas receipt");
    } else if(scenario=="wide" || scenario=="tall" || scenario=="full-source") {
        unsigned x=590,y=0;
        if(scenario=="tall") { x=0;y=300; }
        if(scenario=="full-source") { x=618;y=426; }
        check(labels::begin_dialogue(cpu,codec),"font-ready dialogue not admitted");
        record(0,0,0);record(1,x,y);
        check(labels::finish_dialogue(cpu,codec)==2,"dialogue lost its finish continuation");
        check(submitted==1 && captured.x==0 && captured.y==0 &&
              captured.width==x+22 && captured.height==y+22 && captured.raster_scale==4,
              "dialogue origin/extent/density changed");
        const auto stride=captured.width*4;
        check(captured.rgba.front()==0x80ffffff && captured.rgba.back()==0x80ffffff &&
              captured.rgba[(y*4)*stride+x*4]==0x80ffffff,
              "dialogue ink cropped or moved at the canvas edge");
    } else if(scenario=="fine-coverage") {
        labels::label_font=fine_cross;
        // Authored 22px body, four destination samples per logical pixel.
        // Run on the same fixed16 AOT journal as the real painter and compare
        // against an independent rectangle-union area oracle.
        for(const auto &[x16,y16,d,h]:std::array<std::array<int,4>,4>{{
            {0,0,352,352},{1,3,352,352},{7,11,336,368},{0,0,384,384}}}) {
            cpu=prepare();st16(text+22,d);st16(text+24,h);
            check(labels::begin_dialogue(cpu,codec),"fine glyph was not admitted");
            record(0,0,0);
            st16(frame+68,1728*16+x16);st16(frame+70,1824*16+y16);
            check(labels::finish_dialogue(cpu,codec)==2,"fine glyph was not submitted");
            const int stride=captured.width*4,rows=captured.height*4;
            for(int dy=0;dy<rows;++dy) for(int dx=0;dx<stride;++dx) {
                // Use a common denominator of 16*96 subdivisions per logical
                // pixel: a source texel is d×h, a destination sample 384².
                const int x=(captured.x*4+dx)*384-x16*96,y=(captured.y*4+dy)*384-y16*96;
                const auto overlap=[](int a,int b,int c,int d) {
                    return std::max(0,std::min(b,d)-std::max(a,c));
                };
                const int cx=overlap(x,x+384,7*d,8*d),cy=overlap(y,y+384,7*h,8*h);
                const int bx=overlap(x,x+384,0,96*d),by=overlap(y,y+384,0,96*h);
                const int area=cx*by+cy*bx-cx*cy;
                const unsigned opacity=(128*area+384*384/2)/(384*384);
                check(captured.rgba[dy*stride+dx]==(opacity ? (opacity<<24)|0xffffffu : 0u),
                      "22px dialogue lost/duplicated a fine stroke or changed its coverage phase");
            }
        }
        check(submitted==4,"one render receipt required for each admitted canvas");
    } else if(scenario=="speaker-ink") {
        constexpr auto name=U"Лайнер";
        constexpr int x=200*16+3,y=75*16+5;
        constexpr unsigned tint=0x4060c0;
        check(labels::label_renderer.bind(speaker_outline,80),"speaker outline bind");
        const auto draw=[&](unsigned id,std::u32string_view text,int x16,int y16,unsigned rgb,
                            unsigned opacity,ui::LabelRaster raster) {
            labels::label_font=raster;
            ui::Canvas scratch;
            const auto *canvas=labels::prepare_speaker_name(id,text,x16,y16,rgb,opacity,scratch);
            check(canvas && submit(*canvas),"speaker canvas refused or invalid");
        };
        const auto equal_pixels=[](const ui::Canvas &a,const ui::Canvas &b) {
            return a.x==b.x && a.y==b.y && a.width==b.width && a.height==b.height &&
                   a.raster_scale==b.raster_scale && a.rgba==b.rgba;
        };
        const auto reference=[&](unsigned id,std::u32string_view text,int x16,int y16,unsigned rgb,unsigned opacity) {
            draw(id,text,x16,y16,rgb,opacity,uncached_speaker);return captured;
        };
        const auto stock=reference(1,name,x,y,tint,128);
        draw(1,name,x,y,tint,128,labels::bundled_label_glyph);
        check(equal_pixels(captured,stock),"speaker cold ink differs from the painter");
        // Both caller scratch objects remain alive so repeated allocation or
        // copy cannot appear to be reuse of the same pixel buffer.
        ui::Canvas first,second;
        const auto *a=labels::prepare_speaker_name(1,name,x,y,tint,128,first);
        const auto *b=labels::prepare_speaker_name(1,name,x,y,tint,128,second);
        check(a && b && a->ink==b->ink && b->ink.get()==last_pixels && first.rgba.empty() && second.rgba.empty(),
              "steady speaker reallocated and repainted native ink");
        for(const auto &[text,x16,y16,rgb,opacity]:std::array<std::tuple<std::u32string_view,int,int,unsigned,unsigned>,4>{{
                {U"Лайнер",x,y,tint,64}, {U"Лайнер",x+21,y+2,tint,128},
                {U"Лайнер",x,y,0x112233u,128}, {U"Лаймар",x,y,tint,128}}}) {
            const auto expected=reference(1,text,x16,y16,rgb,opacity);
            check(!equal_pixels(expected,stock),"speaker control did not alter pixels or bounds");
            draw(1,text,x16,y16,rgb,opacity,labels::bundled_label_glyph);
            check(equal_pixels(captured,expected),"changed speaker reused stale ink");
        }
        for(const auto edit:{"Лаймар","???"}) {
            labels::parse_label_edits(std::string("AT1-NATIVE-LABELS-1\nspeaker.1=")+edit+"\n");
            const auto expected=reference(1,name,x,y,tint,128);
            check(equal_pixels(expected,stock)==(std::string_view(edit)=="???"),"speaker edit control did not distinguish fallback");
            draw(1,name,x,y,tint,128,labels::bundled_label_glyph);
            check(equal_pixels(captured,expected),"speaker edit or fallback differs from the painter");
        }
        labels::prepare_label_font();
        check(labels::label_renderer.bind(other_speaker_outline,80),"changed speaker outline bind");
        const auto rebound=reference(1,name,x,y,tint,128);
        check(!equal_pixels(rebound,stock),"speaker face control did not alter pixels");
        draw(1,name,x,y,tint,128,labels::bundled_label_glyph);
        check(equal_pixels(captured,rebound),"speaker retained pixels from the previous font");

        // Exercise the live producer/receipt with a controlled original
        // caller frame, name record, slot and resident source identities.
        speaker::state.configured=true;
        speaker::state.mode=at1_text::Mode::present;
        auto &row=speaker::state.rows.emplace_back();
        row.id=1;row.source=0x9b1ca0;row.text=name;
        row.fill=speaker::fills[0];row.original={0x83,0x41,0};row.image.resize(20);
        std::copy(row.original.begin(),row.original.end(),g_ram+row.source);
        for(const auto &word:speaker::words) st32(word[0],word[1]);
        st32(0x58efe0,speaker::panel);
        st32(speaker::panel+16,200);
        st32(speaker::record,speaker::sprite);st16(speaker::record+4,21);st16(speaker::record+6,7);
        st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
        st16(slot+28,100);st16(slot+42,1);st8(0xc265dc,128);
        st32(frame+8,slot+16);st32(frame+32,0x11907c);st32(frame+48,0x1401ec);
        Cpu caller{};
        caller.pc=0x116588;caller.r[29].w[0]=frame;caller.r[31].w[0]=0x1163f4;caller.r[28].w[0]=0xa7ea70;
        caller.r[4].d[0]=caller.r[19].d[0]=ctx;
        caller.r[5].d[0]=caller.r[16].d[0]=speaker::record;
        caller.r[6].d[0]=caller.r[18].d[0]=1728*16+x-21*16;
        caller.r[7].d[0]=caller.r[17].d[0]=1824*16+y;
        const auto before=submitted;
        auto active=caller;
        check(speaker::draw_high(active)==2 && active.pc==0x1163f4 && submitted==before+1,
              "speaker author did not wait for its native receipt");
        check(captured.visual_owner==ui::VisualOwner{ui::VisualProducer::speaker_name,slot,speaker::record},
              "speaker name did not publish its native slot identity");
        const auto *warm=last_pixels;
        active=caller;
        check(speaker::draw_high(active)==2 && submitted==before+2 && last_pixels==warm,
              "same authored speaker did not share ink and submit again");
        check(captured.visual_owner==ui::VisualOwner{ui::VisualProducer::speaker_name,slot,speaker::record},
              "cached speaker ink changed its native visual owner");
        ui::install(refuse,nullptr);
        active=caller;
        bool rejected=false;
        try{(void)speaker::draw_high(active);}catch(const std::runtime_error &){rejected=true;}
        check(rejected && active.pc==caller.pc && submitted==before+3,
              "owned speaker refusal replayed another writer");
        st8(0xc265dc,0);
        check(speaker::draw_high(active)==2 && submitted==before+3,"hidden speaker submitted stale ink");
    } else if(scenario=="speaker-bench") {
        constexpr auto name=U"Лайнер";
        check(labels::label_renderer.bind(speaker_outline,80),"speaker outline bind");
        labels::label_font=labels::bundled_label_glyph;
        constexpr unsigned count=600;
        unsigned sum=0;
        const auto prepare_name=[&] {
            ui::Canvas scratch;
            const auto *canvas=labels::prepare_speaker_name(1,name,200*16+3,75*16+5,0x4060c0,128,scratch);
            check(canvas,"benchmark ink refused");
            sum+=canvas->ink->glyphs.size();
        };
        prepare_name();
        const auto start=std::chrono::steady_clock::now();
        for(unsigned i=0;i<count;++i) prepare_name();
        const auto elapsed=std::chrono::steady_clock::now()-start;
        std::cout<<"speaker-ink count="<<count<<" samples="<<sum/(count+1)<<" ns/call="
                 <<std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()/count<<'\n';
    } else if(scenario=="stable-ink") {
        labels::label_font=labels::bundled_label_glyph;
        check(labels::label_renderer.bind(dialogue_cached_outline,96),"steady outline binding");
        const auto draw=[&](unsigned x,unsigned opacity,std::span<const labels::MenuCodepoint> pairs=codec) {
            cpu=prepare();
            check(labels::begin_dialogue(cpu,pairs),"steady dialogue not admitted");
            record(0,x,20);
            st8(frame+67,opacity);
            return labels::finish_dialogue(cpu,pairs);
        };
        check(draw(20,128)==2 && submitted==1,"initial ink did not submit");
        const auto first=labels::dialogue_cache.ink;
        check(first && first->canvas.ink.get()==last_pixels,"first ink buffer was copied instead of retained");
        check(draw(20,128)==2 && submitted==2 && last_pixels==first->canvas.ink.get() &&
              labels::dialogue_cache.ink==first,"identical dialogue did not resubmit the exact immutable canvas");
        ui::install(refuse,nullptr);
        bool rejected=false;try {(void)draw(20,128);}catch(const std::runtime_error &){rejected=true;}
        check(rejected && submitted==3 && labels::dialogue_cache.ink==first &&
              ld32(frame+labels::dialogue_mark)==0,
              "cached ink refusal did not fail the admitted owner explicitly");
        ui::install(submit,nullptr);
        check(draw(20,64)==2 && submitted==4 && last_pixels!=first->canvas.ink.get() &&
              labels::dialogue_cache.ink==first,"faded ink reused or evicted the opaque canvas");
        check(draw(21,128)==2 && submitted==5 && labels::dialogue_cache.ink!=first && captured.x==21,
              "changed geometry reused the stale canvas");
        const auto moved=labels::dialogue_cache.ink;
        constexpr labels::MenuCodepoint remapped[]{{0x8341,U'カ'},{0x8343,U'イ'}};
        check(draw(21,128,remapped)==2 && submitted==6 && labels::dialogue_cache.ink!=moved,
              "same guest bytes reused an unrelated Unicode mapping");
        labels::prepare_label_font();
        check(!labels::dialogue_cache.ink,"font reset left a stale dialogue lease");
    } else if(scenario=="translated-source-proof") {
        constexpr unsigned translated=0x1740000;
        labels::set_dialogue_font(at1_text::NativeFontConfig{});
        labels::dialogue_font_override=labels::bundled_label_glyph;
        check(labels::label_renderer.bind(dialogue_cached_outline,96),"translated source fixture font");
        st32(text,translated);
        st8(translated,0x84);st8(translated+1,0x46);st8(translated+2,0);
        auto &lookups=at1_text::translated_scalar_lookups;
        check(labels::begin_dialogue(cpu,codec) && lookups==1,"cold layout skipped glyph admission");
        record(0,20,20);
        check(labels::finish_dialogue(cpu,codec)==2 && submitted==1,"translated body not submitted");
        const auto initial=captured;
        const auto *ink=last_pixels;
        lookups=0;
        check(labels::begin_dialogue(cpu,codec) && lookups==0,"same live layout recomputed glyph admission");
        record(0,20,20);
        check(labels::finish_dialogue(cpu,codec)==2 && submitted==2 && last_pixels==ink &&
              captured.rgba==initial.rgba,"warm proof changed the body or cached the render receipt");

        st32(frame+2096,42);
        at1_text::layout_live=false;
        check(!labels::begin_dialogue(cpu,codec) && ld32(frame+2096)==42,"revoked slot consumed a warm proof");
        at1_text::layout_live=true;
        st8(slot+19,1);
        check(!labels::begin_dialogue(cpu,codec) && ld32(frame+2096)==42,"hidden slot consumed a warm proof");
        st8(slot+19,0);
        st8(translated+2,'I');st8(translated+3,'M'); // terminator changed in place
        check(!labels::begin_dialogue(cpu,codec) && ld32(frame+2096)==42,"new control inherited an old proof");
        st8(translated+2,0x84);st8(translated+3,0x46);st8(translated+4,0);
        lookups=0;
        check(labels::begin_dialogue(cpu,codec) && lookups==2,"changed body did not validate both glyphs");
        record(0,20,20);record(1,42,20);
        st8(frame+67,64); // opacity and reveal remain authored per invocation
        check(labels::finish_dialogue(cpu,codec)==2 && submitted==3 &&
              captured.width>initial.width && captured.rgba.front()==0x40ffffffu,
              "source proof reused ink across an authored glyph/fade change");

        labels::prepare_label_font();
        labels::dialogue_font_override=labels::bundled_label_glyph;
        check(labels::label_renderer.bind([](char32_t,ui::HighGlyph &,int &){return false;},96),
              "replacement fixture font");
        st32(frame+2096,42);lookups=0;
        check(!labels::begin_dialogue(cpu,codec) && lookups==1 && ld32(frame+2096)==42 && submitted==3,
              "rebound face inherited proof for a missing glyph");
    } else if(scenario=="saved-continuation") {
        check(labels::begin_dialogue(cpu,codec),"font-ready dialogue not admitted");
        record(0,0,0);
        const std::vector<std::uint8_t> saved(g_ram+frame,g_ram+frame+2240);
        record(1,30,0);
        check(labels::finish_dialogue(cpu,codec)==2 && submitted==1,
              "first admitted dialogue did not finish");
        const auto first=captured;
        // JP 4:3 machine states can restore an arbitrary AOT budget boundary.
        // Only the RAM journal survives; no host draw lease may be required.
        std::copy(saved.begin(),saved.end(),g_ram+frame);
        record(1,30,0);
        st32(ctx+48,4);
        check(labels::finish_dialogue(cpu,codec)==2 && submitted==2 &&
              captured.x==first.x && captured.y==first.y && captured.width==first.width &&
              captured.height==first.height && captured.rgba==first.rgba,
              "restored dialogue journal lost its glyphs, placement or continuation");
    } else if(scenario=="selected-dialogue-profile") {
        constexpr unsigned translated=0x1740000;
        labels::set_dialogue_font(at1_text::NativeFontConfig{});
        labels::label_font=menu_face;
        labels::dialogue_font_override=selected_face;
        check(labels::begin_dialogue(cpu,codec),"stock dialogue lost its existing face");
        record(0,0,0);
        check(labels::finish_dialogue(cpu,codec)==2 && translated_glyphs==0 && menu_glyphs==3,
              "stock body switched to the Cyrillic profile");
        const auto stock=captured.rgba;
        cpu=prepare();st32(text,translated);st8(translated,0x84);st8(translated+1,0x46);
        check(labels::begin_dialogue(cpu,codec),"bound translated dialogue did not use the selected face");
        record(0,0,0);
        check(labels::finish_dialogue(cpu,codec)==2 && translated_glyphs==2 && menu_glyphs==3 &&
              captured.rgba!=stock,"dialogue drew the menu's outline instead of the selected profile");
        // The selected face must not change the shape of any original glyph
        // that shares a line with localized text; no glyphs were retired yet.
        st8(translated,0x83);st8(translated+1,0x41);st8(translated+2,0x84);st8(translated+3,0x46);
        st32(frame+2096,42);
        check(!labels::begin_dialogue(cpu,codec) && ld32(frame+2096)==42 &&
              translated_glyphs==2 && menu_glyphs==3,"mixed line did not preserve the guest glyph path");
        st8(translated,0x84);st8(translated+1,0x46);st8(translated+2,0);
        labels::dialogue_font_override=nullptr;
        check(!labels::begin_dialogue(cpu,codec) && ld32(frame+2096)==42 && submitted==2,
              "an unavailable selected face substituted the default or retired the stock path");
        // Preparing the selected profile is independent of the menu face.
        // Its successful draw must survive an unavailable bundled renderer.
        labels::label_font=labels::bundled_label_glyph;
        labels::dialogue_font_override=selected_face;
        check(!labels::label_font_ready() && labels::begin_dialogue(cpu,codec),
              "selected dialogue depended on an unavailable menu face");
        record(0,0,0);
        check(labels::finish_dialogue(cpu,codec)==2 && submitted==3 &&
              translated_glyphs==4 && menu_glyphs==3,
              "independently selected dialogue did not reach the native painter");
    } else if(scenario=="refused-receipt" || scenario=="allocation-refusal" ||
              scenario=="submit-allocation-refusal") {
        const bool allocation=scenario=="allocation-refusal";
        if(!allocation) ui::install(scenario=="submit-allocation-refusal"?submit_allocation_refusal:refuse,nullptr);
        st8(text+19,64);st16(text+20,3);
        check(labels::begin_dialogue(cpu,codec),"font-ready dialogue not admitted");
        record(0,0,0);record(1,618,426);
        if(allocation) labels::label_font=allocation_refusal;
        st8(text+19,72);st16(text+20,2); // Original loop advanced fade before receipt.
        const auto expected_submissions=allocation?0u:1u;
        bool rejected=false;
        try {(void)labels::finish_dialogue(cpu,codec);}
        catch(const std::exception &){rejected=true;}
        check(rejected && submitted==expected_submissions && ld32(frame+labels::dialogue_mark)==0 &&
              ld8(text+19)==72 && ld16(text+20)==2,
              "admitted ink failure replayed the retired writer");

    } else throw std::runtime_error("unknown scenario");
    std::cout<<"native dialogue ink "<<scenario<<" PASS\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<"\n";return 1; } }
