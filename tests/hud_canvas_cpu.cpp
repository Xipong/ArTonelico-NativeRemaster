#include "at1_hud_canvas.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace hud=at1::hud_canvas;
namespace ui=at1::window_ui;
namespace packets=at1::hud_packets;
namespace coord=at1::ui_coordinates;
static unsigned checks;
static void check(bool ok,const char *message) {++checks;if(!ok)throw std::runtime_error(message);}
static bool near(double a,double b) {return std::abs(a-b)<1e-8;}
static int rational_floor(long long numerator,long long denominator) {
    if(denominator<0){numerator=-numerator;denominator=-denominator;}
    return int(numerator/denominator-(numerator%denominator<0));
}
static int layout_floor(double value) {
    // Test the exact rational contract, without mistaking a double rounding
    // residue at an exact integer for a different source texel.
    if(std::abs(value-std::round(value))<1e-10)value=std::round(value);
    return int(std::floor(value));
}
static bool same(const ui::ImageQuad &a,const ui::ImageQuad &b) {
    return a.bounds==b.bounds && a.width==b.width && a.height==b.height && a.pixels==b.pixels &&
        a.rgba==b.rgba && a.source_uv==b.source_uv && a.sampling==b.sampling;
}
static bool same(const ui::Canvas &a,const ui::Canvas &b) {
    if(a.space!=b.space || a.frame!=b.frame || a.owner_epoch!=b.owner_epoch || a.layer!=b.layer || a.images.size()!=b.images.size())return false;
    for(unsigned i=0;i<a.images.size();++i)if(!same(a.images[i],b.images[i]))return false;
    return true;
}
static std::uint64_t xyz(double x,double y,unsigned z=37) {
    const auto px=unsigned(std::lround(x*16))+1728*16;
    const auto py=unsigned(std::lround(y*16))+1824*16;
    return (px&65535u)|(std::uint64_t(py&65535u)<<16)|(std::uint64_t(z)<<32);
}
static packets::Pair pair(const coord::CanvasSpace &space,double x0=400.125,double y0=20.25,double x1=420.875,double y1=40.75) {
    packets::Pair p;
    p.first.original=xyz(x0,y0);p.second.original=xyz(x1,y1);
    // Deliberately different written endpoints: geometry must use pre-wide
    // provenance, never measure the compensated original raster packet.
    p.first.actual=xyz(500,35);p.second.actual=xyz(515,53);
    for(auto *v:{&p.first,&p.second}) {
        v->owner=0x4711;v->family=packets::Family::party;v->frame=61;v->epoch=7;v->display=space.display;
    }
    return p;
}
static coord::CanvasSpace space(unsigned width,unsigned height=1080) {
    return coord::make_canvas({int(width),int(height),int(width),int(height),29});
}
static bool allow=true;
static unsigned submits;
static ui::Canvas admitted;
static bool submit(const ui::Canvas &candidate) {
    ++submits;
    if(!allow)return false;
    admitted=candidate;return true;
}

int main() {
    try {
        for(unsigned width:{1440u,1920u,2580u}) {
            const auto s=space(width);const auto p=pair(s);
            ui::ImageQuad q;
            check(hud::solid(p,s,0x80456321,q),"fractional source solid admitted");
            check(near(q.bounds.left,width-1440+400.125*2.25) && near(q.bounds.right,width-1440+420.875*2.25),"responsive right anchor keeps source fractions");
            check(near(q.bounds.top,20.25*1080/448) && near(q.bounds.bottom,40.75*1080/448),"source Y uses authored448 height");
            check(q.width==1 && q.height==1 && q.pixels==std::vector<std::uint32_t>{0xff456321} && q.sampling==ui::ImageSampling::nearest,"solid bar is an ordered owned texel");
            auto encounter=p;encounter.first.family=encounter.second.family=packets::Family::encounter;
            ui::ImageQuad r;check(hud::solid(encounter,s,0x80456321,r) && same(q,r),"encounter uses same established right anchor");
            auto advance=p;advance.first.family=advance.second.family=packets::Family::dialogue_advance;
            check(hud::solid(advance,s,0x80456321,r) && same(q,r),"dialogue advance preserves its proven right anchor at every aspect");
            auto reversed=pair(s,420.875,40.75,400.125,20.25);
            check(hud::solid(reversed,s,0x80456321,r) && same(q,r),"reversed source geometry retains bounds");
        }
        const auto s=space(1920);const auto p=pair(s);
        const ui::ImageQuad sentinel{{1,2,3,4},1,1,{0x12345678},0xffabcdef};
        ui::ImageQuad out=sentinel;
        auto bad=p;bad.second.owner++;check(!hud::solid(bad,s,0x80000000,out) && same(out,sentinel),"different owners rejected by solid before mutation");
        bad=p;bad.first.family=bad.second.family=packets::Family::burst;check(!hud::solid(bad,s,0x80000000,out),"unauthored HUD family rejected");
        bad=p;bad.second.frame++;check(!hud::solid(bad,s,0x80000000,out),"mixed source frames rejected");
        bad=p;bad.second.epoch++;check(!hud::solid(bad,s,0x80000000,out),"mixed source epochs rejected");
        bad=p;bad.first.display.revision++;bad.second.display=bad.first.display;check(!hud::solid(bad,s,0x80000000,out),"captured display must match requested geometry");
        bad=p;bad.second.original=xyz(420,40,38);check(!hud::solid(bad,s,0x80000000,out),"unequal original depth rejected");
        bad=p;bad.second.original=bad.first.original;check(!hud::solid(bad,s,0x80000000,out),"collapsed geometry rejected");
        check(!hud::solid(p,s,0x81010203,out) && same(out,sentinel),"super-unity GS alpha cannot silently clamp");
        check(!hud::solid(p,s,0x80000000,out,coord::RectD{0,0,std::numeric_limits<double>::quiet_NaN(),448}),"nonfinite clip rejected");
        check(!hud::solid(p,s,0x80000000,out,coord::RectD{0,0,10,10}),"fully clipped original retained");

        // Source UV normalization is derived from the production GS integer
        // sample convention. Compare every covered original pixel with an
        // independent fixed16 rational selector, including reversed axes,
        // fractional XYZ and non-unit UV/screen ratios. Output coordinates are
        // the corresponding source pixel centres, before the modern transform.
        unsigned missing_shift_errors=0,constant_shift_errors=0;
        for(int fraction:{0,1,2,4,8,15})for(int span16:{128,276,512,1024})
        for(int xsign:{-1,1})for(int usign:{-1,1})for(int uv_span16:{80,128,512})
        for(int ysign:{-1,1})for(int vsign:{-1,1}) {
            const double x0=400+fraction/16.0,x1=x0+xsign*span16/16.0;
            const double y0=100.25,y1=y0+ysign*7.5;
            const auto source=pair(s,x0,y0,x1,y1);
            const coord::RectD raw{128.5,200.5,128.5+usign*uv_span16/16.0,200.5+vsign*7.0};
            coord::RectD normalized;
            check(hud::gs_uv_to_window(source,raw,normalized),"fixed16 GS UV normalization admitted");
            const long long screen0=std::lround(x0*16),screen_delta=xsign*span16;
            const long long uv0=std::lround(raw.left*16),uv_delta=usign*uv_span16;
            for(int x=int(std::ceil(std::min(x0,x1)));x<int(std::ceil(std::max(x0,x1)));++x) {
                const int expected=rational_floor(uv0*screen_delta+uv_delta*(x*16-screen0),16*screen_delta);
                const double at=std::lerp(normalized.left,normalized.right,(x+.5-x0)/(x1-x0));
                check(layout_floor(at)==expected,"normalization preserves exact GS nearest selector at source pixel centre");
                const double unchanged=std::lerp(raw.left,raw.right,(x+.5-x0)/(x1-x0));
                missing_shift_errors+=layout_floor(unchanged)!=expected;
                constant_shift_errors+=layout_floor(unchanged-.5)!=expected;
            }
            for(int y=int(std::ceil(std::min(y0,y1)));y<int(std::ceil(std::max(y0,y1)));++y) {
                const int expected=rational_floor(3208*ysign*120+vsign*112*(y*16-1604),16*ysign*120);
                const double at=std::lerp(normalized.top,normalized.bottom,(y+.5-y0)/(y1-y0));
                check(layout_floor(at)==expected,"vertical non-unit GS slope preserves source selector");
            }
        }
        check(missing_shift_errors>1000 && constant_shift_errors>1000,"no-shift and blanket-minus-half regressions detected");
        coord::RectD normalized,raw_caption{54.5,22.5,118.5,40.5};
        auto caption_pair=pair(s,400.25,100.75,464.25,118.75);
        check(hud::gs_uv_to_window(caption_pair,raw_caption,normalized) && normalized==coord::RectD{54,22,118,40},"authored caption+half UV becomes exact owned slot");
        auto changed_actual=caption_pair;changed_actual.first.actual=xyz(590,1);changed_actual.second.actual=xyz(600,2);
        coord::RectD another;
        check(hud::gs_uv_to_window(changed_actual,raw_caption,another) && another==normalized,"normalization uses original slope, never written wide endpoints");
        auto mirrored_caption=pair(s,400,100,464,118);
        check(hud::gs_uv_to_window(mirrored_caption,{117.5,39.5,53.5,21.5},normalized) && normalized==coord::RectD{118,40,54,22},"mirrored texel-centre endpoints recover mirrored owned slot");
        auto invalid_uv=coord::RectD{1,2,3,4};
        check(!hud::gs_uv_to_window(caption_pair,{.1,0,64,18},invalid_uv) && invalid_uv==coord::RectD{1,2,3,4},"nonfixed16 UV refused atomically");
        check(!hud::gs_uv_to_window(caption_pair,{0,0,1024,18},invalid_uv),"UV register range bounded");
        bad=caption_pair;bad.second.owner++;
        check(!hud::gs_uv_to_window(bad,raw_caption,invalid_uv),"UV normalization requires matching authenticated endpoints");

        // Independent GS material arithmetic, including channels that saturate.
        // TCC=false ignores source alpha; source alpha>128 is rejected when used.
        for(unsigned tfx:{0u,1u})for(bool tcc:{false,true})for(unsigned va:{0u,1u,32u,64u,127u,128u})
        for(unsigned ta:{0u,1u,63u,64u,127u,128u}) {
            const unsigned vertex=(va<<24)|0xc84080,texel=(ta<<24)|0xf0c032;
            std::uint32_t pixel=0;check(hud::material_pixel(texel,{vertex,tfx,tcc},pixel),"supported GS material admitted");
            const unsigned alpha=tcc?(tfx?ta:ta*va/128):va;
            unsigned expected=((alpha*255+64)/128)<<24;
            for(unsigned shift:{0u,8u,16u}) {
                const unsigned value=tfx?((texel>>shift)&255):std::min(255u,((vertex>>shift)&255)*((texel>>shift)&255)/128);
                expected|=value<<shift;
            }
            check(pixel==expected,"TFX TCC and conventional alpha follow exact admitted GS arithmetic");
        }
        for(unsigned tfx:{0u,1u}) {
            std::uint32_t pixel=0x12345678;
            check(!hud::material_pixel(0x81010203,{0x80808080,tfx,true},pixel) && pixel==0x12345678,"used over-unity texture alpha refused atomically");
            check(hud::material_pixel(0xff010203,{0x40808080,tfx,false},pixel) && (pixel>>24)==128,"TCC off keeps vertex coverage and ignores texture alpha");
            check(!hud::material_pixel(0x80010203,{0x81808080,tfx,false},pixel),"over-unity vertex alpha refused");
        }
        std::uint32_t pixel=0x12345678;
        check(!hud::material_pixel(0x80010203,{0x80808080,2,true},pixel) && pixel==0x12345678,"highlight unsupported without approximation");

        std::vector<std::uint32_t> texels;
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<16;++x)texels.push_back(0x80000000|(x+16*y)|(y*29)<<8|(x*13)<<16);
        // HD2x:16x8 pixels cover an8x4 original source rectangle at nonzero UV.
        const hud::TextureView texture{texels,16,8,{10,20,18,24}};
        const auto sample_pair=pair(s,400,100,420,120);
        const coord::RectD uv{11.25,20.5,14.75,22.75};
        check(hud::image(sample_pair,s,texture,uv,{},out),"HD region image admitted");
        check(out.width==8 && out.height==5 && out.pixels.size()==40,"minimal floor ceil crop of HD texel rectangle");
        check(out.source_uv==coord::RectD{.5,0,7.5,4.5},"HD UV endpoints translated into crop without resampling");
        check(out.pixels.front()==(0xff000000|(texels[18]&0xffffff)) && out.pixels.back()==(0xff000000|(texels[89]&0xffffff)),"crop preserves exact selected source pixels");
        check(out.sampling==ui::ImageSampling::nearest && out.rgba==0xffffffff,"precomputed GS material uses no second tint");
        const auto cropped=out;
        check(hud::image(sample_pair,s,texture,{14.75,22.75,11.25,20.5},{},out),"mirrored source UV admitted");
        check(out.width==cropped.width && out.height==cropped.height && out.pixels==cropped.pixels && out.source_uv==coord::RectD{7.5,4.5,.5,0},"mirror changes UV direction only, not owned pixels");
        const auto reverse_pair=pair(s,420,120,400,100);
        check(hud::image(reverse_pair,s,texture,uv,{},out) && out.source_uv==coord::RectD{7.5,4.5,.5,0},"negative source endpoint direction reverses texture axes");

        // An independent source scissor removes half of each axis. UVs follow
        // the original source interpolation, not a newly stretched full image.
        check(hud::image(sample_pair,s,texture,{10,20,18,24},{},out,coord::RectD{405,105,415,115}),"source clip admitted");
        check(out.width==8 && out.height==4 && out.source_uv==coord::RectD{0,0,8,4},"source scissor crops UV interval exactly");
        check(near(out.bounds.left,480+405*2.25) && near(out.bounds.top,105*1080.0/448),"source clip modern position retained");
        const auto narrow=space(1080);const auto partial=pair(narrow,120,-10,200,10);
        check(hud::image(partial,narrow,texture,{10,20,18,24},{},out),"partly outside full window clipped");
        check(out.bounds.left==0 && out.bounds.top==0 && near(out.bounds.right,90) && near(out.bounds.bottom,10*1080.0/448),"window clip adjusts bounds using same right anchor");
        check(out.source_uv==coord::RectD{0,0,8,4} && out.width==8 && out.height==4,"window clip interpolates and crops UV");

        out=sentinel;bad=sample_pair;bad.second.owner++;
        check(!hud::image(bad,s,texture,uv,{},out) && same(out,sentinel),"different owners rejected by textured composer");
        check(!hud::image(sample_pair,s,texture,{9.5,20,12,23},{},out) && same(out,sentinel),"unknown wrap outside source view refused");
        check(!hud::image(sample_pair,s,texture,{11,21,11,22},{},out),"constant UV axis refused explicitly");
        check(!hud::image(sample_pair,s,texture,{11,21,12,std::numeric_limits<double>::infinity()},{},out),"nonfinite UV refused");
        check(!hud::image(sample_pair,s,{std::span(texels).first(3),16,8,{10,20,18,24}},uv,{},out),"incomplete immutable texture refused");
        check(!hud::image(sample_pair,s,texture,uv,{0x80808080,3,true},out),"unsupported material never emits crop");
        texels[18]|=0xff000000;
        check(!hud::image(sample_pair,s,texture,uv,{},out) && same(out,sentinel),"bad texel alpha inside crop preserves output");
        check(hud::image(sample_pair,s,texture,uv,{0x40808080,1,false},out) && (out.pixels.front()>>24)==128,"TCC ignored source alpha survives crop");
        texels[18]&=0x80ffffff;
        texels[0]|=0xff000000;
        check(hud::image(sample_pair,s,texture,uv,{},out),"unreferenced atlas alpha does not taint owned crop");
        const auto owned=out.pixels;texels[18]=0;check(out.pixels==owned,"owned image survives source buffer mutation");

        // Real caption ownership shape: source slot64x18, native material at
        // density4. The raw right+half endpoint must neither reject the slot
        // nor be silently clamped and stretched onto it.
        std::vector<std::uint32_t> caption_pixels(256*72,0x80402010);
        for(unsigned y=0;y<72;++y){caption_pixels[y*256]=0x8000007f;caption_pixels[y*256+255]=0x80007f00;}
        hud::TextureView caption_texture{caption_pixels,256,72,{54,22,118,40}};
        check(!hud::image(caption_pair,s,caption_texture,raw_caption,{},out),"raw half-texel endpoints exceed owned caption slot explicitly");
        check(hud::gs_uv_to_window(caption_pair,raw_caption,normalized) &&
              hud::image(caption_pair,s,caption_texture,normalized,{},out),"normalized caption binds full density4 material");
        check(out.width==256 && out.height==72 && out.source_uv==coord::RectD{0,0,256,72} &&
              out.pixels.front()==0xff00007f && out.pixels[255]==0xff007f00,"first and last caption columns preserved without clamp or resample");

        // Renderer admission commits complete candidates, never individual
        // speculative pixels. Failed attempts leave both source order and old
        // builder state unchanged, including failure at a new source frame.
        packets::enabled.store(true);packets::epoch.store(7);ui::publish_display(s.display);
        hud::Builder builder;ui::ImageQuad one,two;
        check(hud::solid(p,s,0x80010203,one) && hud::solid(p,s,0x40040506,two),"builder source images constructed");
        check(builder.append(p,s,one,submit),"first accepted candidate");
        check(admitted.layer==ui::Layer::hud && admitted.frame==61 && admitted.owner_epoch==7 && admitted.space==s && admitted.images.size()==1,"exact layer frame epoch display captured");
        auto other=p;other.first.owner=other.second.owner=0x9999;other.first.family=other.second.family=packets::Family::encounter;
        check(builder.append(other,s,two,submit) && admitted.images.size()==2 && same(admitted.images[0],one) && same(admitted.images[1],two),"different HUD owners keep original source order in one frame");
        const auto retained=builder.pending();const auto previous_submit=submits;
        allow=false;check(!builder.append(p,s,one,submit) && same(builder.pending(),retained) && same(admitted,retained) && submits==previous_submit+1,"rejected same-frame GPU candidate is atomic");
        auto next=p;next.first.frame=next.second.frame=62;
        check(!builder.append(next,s,one,submit) && same(builder.pending(),retained),"rejected next frame retains previous builder state");
        allow=true;check(builder.append(next,s,two,submit) && builder.pending().images.size()==1 && builder.pending().frame==62,"new source starts complete new canvas");
        check(!builder.append(p,s,one,submit),"older source of same epoch cannot supersede pending");
        auto invalid=one;invalid.pixels.clear();const auto before_invalid=builder.pending();const auto before_calls=submits;
        check(!builder.append(next,s,invalid,submit) && same(builder.pending(),before_invalid) && submits==before_calls,"invalid image never reaches renderer");
        check(!builder.append(next,s,one,nullptr),"missing submitter does not authorize source suppression");
        auto changed=s.display;++changed.revision;ui::publish_display(changed);
        check(!builder.append(next,s,one,submit),"stale display rejected even if source pair matches old space");
        ui::publish_display(s.display);packets::enabled.store(false);
        check(!builder.append(next,s,one,submit),"disabled provenance rejected");packets::enabled.store(true);
        packets::epoch.store(8);check(!builder.append(next,s,one,submit),"stale source lifetime epoch rejected");
        next.first.epoch=next.second.epoch=8;next.first.frame=next.second.frame=1;
        check(builder.append(next,s,one,submit) && builder.pending().frame==1 && builder.pending().owner_epoch==8,"new lifetime allows restarted source counter");
        ui::record_presented({1,s.display.revision,8,ui::Layer::hud},true);
        builder.reset();check(builder.pending().frame==0 && builder.pending().images.empty(),"builder reset clears only its accumulator");
        check(ui::presented(1,s.display.revision,8,ui::Layer::hud),"builder reset cannot forge or clear renderer receipts");
        for(unsigned i=0;i<256;++i)check(builder.append(next,s,one,submit),"bounded complete HUD candidate admitted");
        const auto at_limit=builder.pending();const auto calls_at_limit=submits;
        check(!builder.append(next,s,two,submit) && submits==calls_at_limit && same(builder.pending(),at_limit),"257th image refused before submit and without mutation");
        std::cout<<"HUD canvas CPU PASS: "<<checks<<" checks\n";
    } catch(const std::exception &error) {std::cerr<<"HUD canvas CPU FAIL: "<<error.what()<<'\n';return 1;}
}
