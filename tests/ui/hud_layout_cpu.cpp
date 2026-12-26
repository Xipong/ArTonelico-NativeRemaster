// Production authored sprites and packet HUD geometry consume edited profiles.
// Synthetic source records exercise layout/sampling, not retail authentication.
#include "at1_authored_hud.hpp"
#include "at1_hud_canvas.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace coords=at1::ui_coordinates;
namespace authored=at1::authored_hud;
namespace layout=at1::hud_layout;
namespace hud=at1::hud_canvas;
namespace packets=at1::hud_source;
namespace ui=at1::window_ui;
using at1::ui_layout::Anchor;
using at1::ui_layout::Placement;
static unsigned checks;
static void check(bool ok,const char *why) {++checks;if(!ok)throw std::runtime_error(why);}
static bool near(double a,double b) {return std::abs(a-b)<1e-8;}
static void same_rect(coords::RectD a,coords::RectD b,const char *why) {
    check(near(a.left,b.left)&&near(a.top,b.top)&&near(a.right,b.right)&&near(a.bottom,b.bottom),why);
}
static double anchor(Placement p) {
    return p.anchor==Anchor::left?0.0:p.anchor==Anchor::center?0.5:1.0;
}
static coords::RectD expected(coords::CanvasSpace s,coords::RectD r,Placement p) {
    const double x=(s.width-1440)*anchor(p)+p.offset_x;
    return {x+r.left*2.25,p.offset_y+r.top*1080/448,
            x+r.right*2.25,p.offset_y+r.bottom*1080/448};
}
static std::uint64_t xyz(double x,double y) {
    return std::uint64_t(std::llround((1728+x)*16))|
        (std::uint64_t(std::llround((1824+y)*16))<<16)|(37ull<<32);
}
static packets::Pair pair(coords::CanvasSpace s,coords::RectD r,packets::Family family) {
    packets::Pair result;
    result.first.original=result.first.actual=xyz(r.left,r.top);
    result.second.original=result.second.actual=xyz(r.right,r.bottom);
    for(auto *v:{&result.first,&result.second}) {
        v->owner=123;v->frame=8;v->epoch=9;v->display=s.display;v->family=family;
    }
    return result;
}
static void put16(auto &bytes,unsigned at,int value) {
    bytes[at]=std::uint8_t(value);bytes[at+1]=std::uint8_t(unsigned(value)>>8);
}
static void tim2_palette_expansion() {
    // All palette entries appear exactly once, including indices on both
    // sides of CSM1's swapped eight-entry groups. Keep authored alpha raw.
    std::array<std::uint8_t,64+256+1024> tim2{};
    const auto put32=[&](unsigned offset,std::uint32_t value) {
        put16(tim2,offset,value&65535u);
        put16(tim2,offset+2,value>>16);
    };
    put32(0,0x324d4954);tim2[4]=4;tim2[6]=1;
    put32(16,48+256+1024);put32(20,1024);put32(24,256);
    put16(tim2,28,48);put16(tim2,30,256);
    tim2[33]=1;tim2[34]=3;tim2[35]=5;
    put16(tim2,36,16);put16(tim2,38,16);
    put32(40,(19u<<20)|(4u<<26));put32(44,1); // height exponent 4 spans the 32-bit boundary
    for(unsigned i=0;i<256;++i) {
        tim2[64+i]=static_cast<std::uint8_t>(i^85u);
        put32(64+256+4*i,i*0x010101u|((i%129u)<<24));
    }
    const auto image=authored::decode_tim2(24,tim2);
    check(image && image->bank==24 && image->width==16 && image->height==16 &&
          image->rgba128.size()==256,"native TIM2 extent or atlas metadata changed");
    constexpr unsigned csm1[4]{0,16,8,24};
    for(unsigned i=0;i<256;++i) {
        const auto index=i^85u;
        const auto slot=(index/32u)*32u+csm1[(index/8u)%4u]+index%8u;
        check(image->rgba128[i]==(slot*0x010101u|((slot%129u)<<24)),
              "native TIM2 changed channel/alpha or source palette order");
    }
    check(!authored::decode_tim2(24,std::span(tim2).first(tim2.size()-1)),
          "native TIM2 accepted truncated palette");
    tim2.back()=129;
    check(!authored::decode_tim2(24,tim2),"native TIM2 accepted invalid authored alpha");
}
struct Source {
    std::array<std::uint8_t,48> descriptor{};
    std::array<std::uint8_t,20> sprite{};
    authored::Image atlas;
    Source(int x,int y) {
        descriptor[0]=1;put16(descriptor,4,x);put16(descriptor,6,y);
        put16(sprite,0,24);put16(sprite,2,4);put16(sprite,4,3);
        put16(sprite,6,19);put16(sprite,8,16);put16(sprite,10,16);put16(sprite,12,14);
        auto image=std::make_shared<authored::Atlas>();
        image->bank=24;image->width=32;image->height=32;
        for(unsigned v=0;v<32;++v)for(unsigned u=0;u<32;++u)
            image->rgba128.push_back(0x80000000u|(v<<8)|u);
        atlas=std::move(image);
    }
    authored::Type0 row() const {return {descriptor,sprite,{1,{4,3,20,17}},atlas};}
};
static std::uint32_t sample(const ui::ImageQuad &q,coords::Point point) {
    const auto uv=*q.source_uv;
    auto x=uv.left+(uv.right-uv.left)*(point.x-q.bounds.left)/(q.bounds.right-q.bounds.left);
    auto y=uv.top+(uv.bottom-uv.top)*(point.y-q.bounds.top)/(q.bounds.bottom-q.bounds.top);
    if(near(x,std::round(x)))x=std::round(x);
    if(near(y,std::round(y)))y=std::round(y);
    return q.pixels[std::size_t(std::floor(y))*q.width+std::size_t(std::floor(x))];
}

static void consumers(coords::CanvasSpace space,Placement encounter,Placement dialogue) {
    Source source(100,60);const auto before=source.descriptor;
    const std::array rows{source.row()};
    ui::Canvas canvas;
    check(authored::canvas(rows,0,0,{},space,8,9,canvas,at1::ui_layout::field_encounter),
          "authored HUD refuses valid edited layout");
    const coords::RectD original{100,60,116,74};
    same_rect(canvas.images.front().bounds,expected(space,original,encounter),"authored HUD did not consume generated placement");
    check(canvas.images.front().hud_anchor==encounter.anchor,"authored HUD lost fitted-aperture anchor");
    check(source.descriptor==before,"layout edited the authenticated source descriptor");
    auto p=pair(space,original,packets::Family::encounter);
    ui::ImageQuad image;
    check(hud::image(p,space,{source.atlas->rgba128,32,32,{0,0,32,32}},{4,3,20,17},{},image),
          "packet HUD refuses valid edited layout");
    same_rect(image.bounds,canvas.images.front().bounds,"authored owner and packet fallback split their placement");
    check(image.source_uv==canvas.images.front().source_uv && image.pixels==canvas.images.front().pixels &&
          image.hud_anchor==canvas.images.front().hud_anchor,"placement changed atlas cells or fitted anchor");
    p.first.family=p.second.family=packets::Family::dialogue_advance;
    check(hud::solid(p,space,0x80808080,image),"dialogue advance edit not admitted");
    same_rect(image.bounds,expected(space,original,dialogue),"dialogue advance used another owner's profile");
    check(image.hud_anchor==dialogue.anchor,"dialogue advance lost fitted-aperture anchor");
    // Pure party geometry retains its prior adapter default. No new profile
    // claims ownership of the live party's ordered scene rendering.
    p.first.family=p.second.family=packets::Family::party;
    check(hud::solid(p,space,0x80808080,image),"unchanged party source adapter refused");
    same_rect(image.bounds,expected(space,original,{Anchor::right,0,0}),"unowned party geometry inherited field edits");
}

static void clipping(Placement encounter) {
    const auto space=coords::make_canvas({1440,1080,1440,1080,24});
    Source source(4,0);const std::array rows{source.row()};ui::Canvas canvas;
    check(authored::canvas(rows,0,0,{},space,8,9,canvas,at1::ui_layout::field_encounter),"clipped authored group refused");
    const auto p=pair(space,{4,0,20,14},packets::Family::encounter);
    ui::ImageQuad image;
    check(hud::image(p,space,{source.atlas->rgba128,32,32,{0,0,32,32}},{4,3,20,17},{},image),"clipped packet sprite refused");
    auto full=expected(space,{4,0,20,14},encounter);
    const coords::RectD visible{std::max(0.0,full.left),std::max(0.0,full.top),
                               std::min(space.width,full.right),std::min(space.height,full.bottom)};
    same_rect(image.bounds,full,"packet cropped before the fitted aperture was known");
    same_rect(canvas.images.front().bounds,full,"authored group cropped before the fitted aperture was known");
    check(image.aperture_clip && canvas.images.front().aperture_clip,"edited owners lost final-aperture clipping");
    // Both owners retain their source interpolation outside the pre-fit
    // window. Visible samples stay identical when the final scissor clips it.
    for(double fy:{.1,.5,.9})for(double fx:{.1,.5,.9}) {
        const coords::Point point{std::lerp(visible.left,visible.right,fx),std::lerp(visible.top,visible.bottom,fy)};
        check(sample(image,point)==sample(canvas.images.front(),point),"clipping moved a source texel or stretched UVs");
    }
    ui::ImageQuad scissored;
    check(hud::image(p,space,{source.atlas->rgba128,32,32,{0,0,32,32}},{4,3,20,17},{},scissored,
                     coords::RectD{8,2,16,10}),"source scissor could not retain a partially offscreen group");
    same_rect(scissored.bounds,expected(space,{8,2,16,10},encounter),"source scissor moved relative to its owner");
    for(double fy:{.1,.5,.9})for(double fx:{.1,.5,.9}) {
        const auto r=scissored.bounds;
        const coords::Point point{std::lerp(r.left,r.right,fx),std::lerp(r.top,r.bottom,fy)};
        check(sample(scissored,point)==sample(canvas.images.front(),point),"source scissor stretched UV after placement");
    }
    // A late invalid record cannot publish a prefix of the authored group.
    auto bad=source;put16(bad.sprite,14,1);const std::array broken{source.row(),bad.row()};
    const auto previous=canvas.images.front().pixels;
    check(!authored::canvas(broken,0,0,{},space,8,9,canvas,at1::ui_layout::field_encounter) &&
          canvas.images.size()==1 && canvas.images.front().pixels==previous,"invalid late member partially moved the HUD");
}

static ui::Packet accepted;
static bool submit_allowed=true;
static bool accept(ui::Packet canvas) {
    if(!submit_allowed)return false;
    accepted=std::move(canvas);return true;
}
static void offscreen_authored() {
    const auto space=coords::make_canvas({1920,1080,1920,1080,25});
    Source source(100,60);const std::array rows{source.row()};
    ui::publish_display(space.display);packets::epoch=9;
    for(const auto placement:{Placement{Anchor::right,1920,0},Placement{Anchor::right,0,1080},
                              Placement{Anchor::left,-1920,0},Placement{Anchor::left,0,-1080}}) {
        ui::Canvas canvas;ui::Packet packet;
        check(authored::canvas(rows,0,0,{},space,8,9,canvas,placement) && canvas.images.size()==1 &&
              ui::encode(canvas,packet),"fully offscreen layout revived the original raster");
        const auto r=canvas.images.front().bounds;
        check(r.left>=space.width || r.right<=0 || r.top>=space.height || r.bottom<=0,
              "offscreen fixture still visible before fit");
        check(canvas.images.front().source_uv==coords::RectD{0,0,16,14},"invisible sprite lost its complete material proof");
        canvas.authored_hud_base=true;at1::ui_canvas::Hud builder;
        check(hud::prepend_authored(builder,canvas,accept) && accepted.draws.size()==1,
              "invisible authored group could not retire the source draw atomically");
        auto next=canvas;++next.frame;submit_allowed=false;
        check(!hud::prepend_authored(builder,next,accept) && builder.pending().frame==8,
              "rejected invisible next frame damaged accepted source ownership");
        submit_allowed=true;
        auto bad=source;put16(bad.sprite,14,1);const std::array broken{source.row(),bad.row()};
        check(!authored::canvas(broken,0,0,{},space,8,9,canvas,placement) && canvas.authored_hud_base,
              "offscreen visibility bypassed a late invalid source record");
        auto poisoned=std::make_shared<authored::Atlas>(*source.atlas);
        poisoned->rgba128[3*32+4]=0xff112233;bad=source;bad.atlas=poisoned;
        const std::array invalid_alpha{bad.row()};
        check(!authored::canvas(invalid_alpha,0,0,{},space,8,9,canvas,placement),
              "offscreen visibility bypassed invalid source alpha");
    }
    ui::Canvas canvas;check(authored::canvas(rows,0,0,{},space,8,9,canvas,{Anchor::left,-1920,0}),"bounds fixture refused");
    canvas.images.front().aperture_clip=false;check(!ui::valid(canvas),"legacy image silently gained offscreen admission");
    canvas.images.front().aperture_clip=true;canvas.layer=ui::Layer::modal;
    check(!ui::valid(canvas),"modal image silently gained HUD aperture admission");
    canvas.layer=ui::Layer::hud;canvas.images.front().bounds.left=-8193;
    check(!ui::valid(canvas),"unbounded offscreen image accepted");
}

// Decode the *shipping encoded* draw/firstInstance ABI. This is an independent
// CPU aperture oracle, not execution of SPIR-V or a graphics acceptance claim.
static coords::Point transported(const ui::Draw &draw,unsigned instance,coords::CanvasSpace space,coords::Point p) {
    const unsigned trim=(instance>>12u)&32767u;
    const double fraction=1.0-.5*((draw.side>>28u)&3u);
    const bool letterbox=bool(instance&(1u<<27u));
    const double scale=letterbox?(space.display.drawable_height-double(trim))/space.display.drawable_height:1.0;
    const double x=letterbox?fraction*space.display.drawable_width*(1-scale):double(trim/2u)-fraction*trim;
    const double y=letterbox?double(trim/2u):0.0;
    return {p.x*space.display.drawable_width/space.width*scale+x,
            p.y*space.display.drawable_height/space.height*scale+y};
}
static void aperture_transport() {
    const auto space=coords::make_canvas({1280,800,2560,1600,32});
    for(auto a:{Anchor::left,Anchor::center,Anchor::right}) {
        const Placement placement{a,-18,-12};
        Source source(100,60);const std::array rows{source.row()};ui::Canvas canvas;ui::Packet packet;
        check(authored::canvas(rows,0,0,{},space,8,9,canvas,placement) && ui::encode(canvas,packet),"edited image could not enter shipping packet ABI");
        const auto &draw=packet.draws.front();
        check((draw.side&ui::image_width_mask)==16 && draw.reserved==14 && (draw.side&0xc0000000u)==0xc0000000u,
              "anchor flags corrupted image width, sampling or height");
        check(((draw.side>>28u)&3u)==(a==Anchor::right?0u:a==Anchor::center?1u:2u),"anchor encoding incompatible with shader ABI");
        for(const auto fit:{ui::FittedViewport{0,80,2560,1440}, // 16:9 in 16:10
                            ui::FittedViewport{213,0,2133,1600}, // rounded 4:3 pillarbox
                            ui::FittedViewport{0,47,2560,1505}}) {
            const auto instances=ui::hud_fitted_instances(space.display,fit);
            check(bool(instances),"valid fitted viewport not encoded");
            const auto got=transported(draw,*instances,space,{draw.left,draw.top});
            const double density=fit.height/1080.0;
            const coords::Point want{fit.x+anchor(placement)*(fit.width-1440*density)+(100*2.25-18)*density,
                                     fit.y+(60*1080.0/448-12)*density};
            check(std::abs(got.x-want.x)<.0002 && std::abs(got.y-want.y)<.0002,
                  "fitted scene changed anchor or logical offset units");
        }
    }
    // Letterboxing reduces the 4:3 group width. With center/right anchoring,
    // some negative pre-fit X positions become visible in the fitted scene.
    // They must not have been lost at the earlier full-window canvas boundary.
    const ui::FittedViewport fit{0,80,2560,1440};
    const auto instances=ui::hud_fitted_instances(space.display,fit);
    for(const auto a:{Anchor::center,Anchor::right}) {
        const Placement placement{a,-12-(space.width-1440)*(a==Anchor::center?.5:1)-225,0};
        Source source(100,60);const std::array rows{source.row()};ui::Canvas canvas;ui::Packet packet;
        check(authored::canvas(rows,0,0,{},space,8,9,canvas,placement) && ui::encode(canvas,packet),
              "partly offscreen image could not be fitted");
        const auto &d=packet.draws.front();
        check(d.left==-12 && d.u0==0 && d.u1==16,"pre-aperture crop discarded visible source pixels");
        const auto lo=transported(d,*instances,space,{d.left,d.top});
        const auto hi=transported(d,*instances,space,{d.right,d.bottom});
        check(lo.x>=fit.x && hi.x<=fit.x+fit.width && lo.y>=fit.y && hi.y<=fit.y+fit.height,
              "restored portion does not belong to the actual fitted aperture");
        const auto point=transported(d,*instances,space,{-10,double(d.top)+(d.bottom-d.top)*.4});
        const double u=(point.x-lo.x)/(hi.x-lo.x)*16;
        check(std::abs(u-2/2.25)<1e-5,"fitted clipping changed the source sample phase");
    }
    ui::Canvas invalid;invalid.space=space;invalid.frame=1;invalid.owner_epoch=1;
    invalid.images.push_back({{0,0,1,1},1,1,{0xffffffff}});
    invalid.images.front().hud_anchor=static_cast<Anchor>(91);
    ui::Packet packet;check(!ui::encode(invalid,packet),"invalid anchor escaped into image dimension bits");
}

int main(int argc,char **argv) {try {
    tim2_palette_expansion();
    const bool edited=argc==2 && std::string_view(argv[1])=="edited";
    check(argc==1 || edited,"unknown layout test mode");
    const Placement encounter=edited?Placement{Anchor::left,-18,-12}:Placement{Anchor::right,0,0};
    const Placement dialogue=edited?Placement{Anchor::center,27,-6}:Placement{Anchor::right,0,0};
    for(const auto metrics:{coords::DisplayMetrics{1440,1080,1440,1080,1},
                            coords::DisplayMetrics{1280,800,2560,1600,2},
                            coords::DisplayMetrics{1280,720,2560,1440,3},
                            coords::DisplayMetrics{960,540,1920,1080,4}}) {
        const auto space=coords::make_canvas(metrics);
        consumers(space,encounter,dialogue);
        const auto transform=layout::resolve(space,encounter);
        const coords::Point point{103.125,61.625};
        const auto back=transform.to_source(transform.to_canvas(point));
        check(near(back.x,point.x)&&near(back.y,point.y),"fractional coordinates lost their inverse after resize/DPI");
    }
    clipping(encounter);offscreen_authored();aperture_transport();
    const auto space=coords::make_canvas({1920,1080,1920,1080,1});
    check(!layout::resolve(space,{Anchor::left,std::numeric_limits<double>::infinity(),0}).valid(),"nonfinite edit accepted");
    check(!layout::resolve({},encounter).valid() && !layout::resolve(space,{static_cast<Anchor>(91),0,0}).valid(),"invalid space/anchor accepted");
    std::cout<<"HUD_LAYOUT PASS checks="<<checks<<" edited="<<edited<<" authored_and_packet_consumers=1 fitted_transport=1 gpu_raster=NOT_TESTED\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"HUD_LAYOUT FAIL "<<e.what()<<'\n';return 1;}}
