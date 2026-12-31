// Production dense font provider consumes completed native source values.
// Parent frames are explicit fixtures; actual AOT execution has its own oracle.
#include "../retail_ee_ram.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include "ps2/os.hpp"
#include "at1_texture_labels.hpp"
#include "at1_map_captions.hpp"
#include "at1_input_prompts.hpp"
#include "at1_sha256.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_texture_manager.hpp"
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unordered_map>
#include <vector>
#include "../fixtures/ee_ram_only.hpp"
#include "caption_source_binding.hpp"
namespace {
using namespace ps2;
constexpr unsigned context=0x1600000, stack=0x1f00000, owner=0x1500064;
unsigned original=0, submitted=0, index=19;
bool ordinary=false;

std::uint32_t tint=0x80808080;
at1::native_ui::Canvas last;
void check(bool ok,const char *message) { if (!ok) throw std::runtime_error(message); }
struct CaptionImage {
    unsigned width{},height{};
    std::vector<std::uint32_t> pixels;
};
std::unordered_map<std::uint64_t,CaptionImage> caption_images;
void check_ink_bounds(const CaptionImage &image,unsigned width,unsigned height) {
    // Measure the uploaded dense pixels, not just the preflight font size.
    unsigned left=width*4,top=height*4,right=0,bottom=0;
    for(unsigned y=0;y<image.height;++y)for(unsigned x=0;x<image.width;++x) {
        if(!(image.pixels[y*image.width+x]>>24))continue;
        left=std::min(left,x);top=std::min(top,y);
        right=std::max(right,x+1);bottom=std::max(bottom,y+1);
    }
    check(left>0 && top>0 && right<width*4 && bottom<height*4 && right>left && bottom>top+24,
          "empty, undersized or clipped caption ink");
}
bool upload_caption(Cpu &,unsigned context,const at1_tim2_transfer::Upload &value) {
    check(context==0 && value.valid() && value.source.native() && value.format==0,"caption image upload");
    CaptionImage image{value.width,value.height,{}};
    image.pixels.reserve(std::size_t(value.width)*value.height);
    for(std::size_t i=0;i<value.pixels.size();i+=4)
        image.pixels.push_back(ps2::load<std::uint32_t>(value.pixels.data()+i));
    check(caption_images.emplace(value.source.object,std::move(image)).second,"duplicate caption upload");
    return true;
}
const CaptionImage &caption_image(const screen_source::Draw &draw,unsigned width,unsigned height) {
    check(draw.paint.has_value() && !draw.canvas,"caption did not use authored sprite paint");
    check(draw.paint->uv==std::array<unsigned,4>{32,32,width*64+32,height*64+32},"caption texture rectangle changed");
    const auto &image=caption_images.at(draw.paint->texture.image.object);
    check(image.width>width*4 && image.height>height*4 &&
        std::any_of(image.pixels.begin(),image.pixels.end(),[](auto p){return p>>24;}),"empty caption image");
    return image;
}
bool sink(at1::native_ui::Canvas canvas) {
    check(at1::native_ui::valid(canvas),"dense canvas bounds");
    if(canvas.caption) {
        for(auto pixel:canvas.caption->blocks)canvas.rgba.push_back(at1::native_ui::tint_pixel(pixel,canvas.tint));
        canvas.caption.reset();
        canvas.tint=at1::native_ui::neutral_tint;
    }
    constexpr std::array<unsigned,3> secondary_widths{92,91,128};
    const unsigned width=ordinary ? secondary_widths.at(index-2) : 154, height=ordinary ? 24 : 32;
    check(canvas.raster_scale==4 && canvas.rgba.size()==width*height*16,"not real dense glyph output");
    check(canvas.x==(ordinary ? 130 : 53) && canvas.y==19 &&
          canvas.width==width && canvas.height==height,"caption source geometry");
    check(ld32(context+48)==123,"native caption changed unrelated source state");
    for (auto p:canvas.rgba) check((p>>24)<=128,"raw opacity exceeded128");
    last=canvas;
    ++submitted;
    const auto destination=os::env("AT1_CAPTION_CAPTURE_DIR");
    if (!destination.empty()) {
        std::ofstream file(os::path(destination)/(std::to_string(index)+".rgba"),std::ios::binary);
        file.write(reinterpret_cast<const char*>(canvas.rgba.data()),std::streamsize(canvas.rgba.size()*4));
        check(bool(file),"capture write");
    }
    return true;
}
void run(unsigned selected,const std::string &variant={}) {
    index=selected;
    unsigned widget=0x419760;
    if (variant=="copy" || ordinary) { widget=0x1510000; std::memcpy(g_ram+widget,g_ram+0x419760,48); }
    if (ordinary) st32(widget,0x411a98);
    st16(widget+8,std::uint16_t(selected));
    const bool type0=variant=="kind0" || ordinary;
    st32(widget+12,type0 ? 0 : 1);
    st32(owner-100,0x418170); st32(owner,widget); st32(owner+8,0); st32(owner+96,1);
    st32(owner+100,0x426c90); st32(owner+108,(20u<<16)|209u);
    st64(stack,owner); st64(stack+32,0x11907c); st64(stack+48,0x11e4e8);
    st64(stack+64,owner); st64(stack+80,variant=="wrapper" ? 0x2bfb88 : 0x11e430);
    st64(stack+96,variant=="owner" ? owner+100 : owner);
    st64(stack+112,variant=="caller" ? 0x2bfb60 : 0x2bfb88);
    if(!ordinary && (selected==6 || selected==7)) {
        st32(at1_texture_label_binding.global_pointer-20544,owner-100);
        st16(owner-100+63078,selected==6?3:2);
        st64(stack+96,0xade9c0);st64(stack+112,0x30bfe8);st64(stack+136,0x30c31c);
    }
    st32(context+48,123);st32(context+100,0);
    st64(0xa7a778,std::uint64_t(tint)|(std::uint64_t(0x3f800000)<<32));st32(0xc265dc,tint>>24);
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    constexpr unsigned source_stack=stack-2320;
    const auto sprite=ld32(widget)+selected*20;
    st64(source_stack+40,widget);st64(source_stack+48,0x114a70);st64(source_stack+80,0x118b90);
    st64(source_stack+96+2216,0x1163f4);
    Cpu c{};c.budget=100000;
    c.r[16].d[0]=context;c.r[17].d[0]=sprite;c.r[23].d[0]=context;
    c.r[22].d[0]=1728*16;c.r[30].d[0]=1824*16;
    c.r[28].d[0]=variant=="gp"?0xa7ea60:0xa7ea70;
    c.r[29].d[0]=source_stack;c.r[31].d[0]=0x114a70;
    screen_source::Draw draw;draw.count=2;draw.textured=draw.blend=true;
    draw.texture.image={0xadeae0u+unsigned(ld16(sprite))*320u,0,0};
    const auto width=ld16(sprite+10),height=ld16(sprite+12);
    const auto x=(1728+130-(type0?0:width/2))*16u,y=(1824+19)*16u;
    draw.vertices[0]={x,y,1,tint,unsigned(ld16(sprite+2))*16u+8u,unsigned(ld16(sprite+4))*16u+8u};
    draw.vertices[1]={x+width*16u,y+height*16u,1,tint,unsigned(ld16(sprite+6)+1)*16u+8u,unsigned(ld16(sprite+8)+1)*16u+8u};
    if(selected==20 || selected==11) {
        const bool equip=selected==11;
        constexpr unsigned root=owner-1316;
        const unsigned name=root+(equip?0xf950:0x150a0);
        c.r[18].d[0]=equip?62:121;
        st64(source_stack+(equip?2456:2448),variant=="wrong-root"?root+4:root);
        st64(source_stack+2464,variant=="foreign"?0x2c2828:equip?0x30db58:0x2c2824);
        st32(name,variant.empty() || variant=="unowned" ? 0u : 0x419820);
        st32(name+200,variant.empty()?~0u:0u);
        st8(name+17,variant=="back"?0:128);st8(name+44,variant=="faded"?0:128);
    }
    if (variant=="secondary") st32(owner+108,(20u<<16)|208u);
    if (variant=="texels") ++draw.vertices[0].u;
    if (variant=="source") g_ram[0x411d94]^=1;
    if (variant=="resident") g_ram[0x2bfb44]^=1;
    const auto table=std::vector<std::uint8_t>(g_ram+0x411c18,g_ram+0x411c18+400);
    const auto before=c;
    if(at1_texture_labels::draw_source(c,at1_texture_label_binding,draw)) {
        if(selected==20) {
            check((variant=="detail" && draw.material_only && !draw.canvas) ||
                  ((variant.empty() || variant=="back" || variant=="faded") && draw.canvas && draw.canvas->caption && draw.canvas->x>=53 &&
                   draw.canvas->x+draw.canvas->width<209),"status title collision or missing picker ink");
            if(draw.canvas)sink(*draw.canvas);
            else ++submitted;
        } else if(selected==11 && variant=="detail") {
            check(draw.material_only && !draw.canvas && !draw.paint,"Equip title protrudes from the actor name");
            ++submitted;
        } else if (ordinary) {
            check(draw.canvas.has_value(),"caption lost prepared native canvas");
            sink(*draw.canvas);
        } else {
            check(draw.paint && !draw.canvas && !draw.material_only,"title did not retain authored sprite state");
            check(draw.paint->bounds==std::array<unsigned,4>{(1728+53)*16,(1824+19)*16,
                  (1728+207)*16,(1824+51)*16},"title rectangle overlaps the secondary label");
            check(draw.paint->uv==std::array<unsigned,4>{0,0,154*64,32*64},"title ink mapping");
            check(draw.vertices[0].rgba==tint && draw.vertices[1].rgba==tint,"title changed source tint or opacity");
            const auto &image=caption_images.at(draw.paint->texture.image.object);
            at1::native_ui::Canvas ink{53,19,154,32,{},4};
            for (unsigned y=0;y<ink.height*4;++y) {
                const auto row=image.pixels.begin()+y*image.width;
                ink.rgba.insert(ink.rgba.end(),row,row+ink.width*4);
            }
            sink(std::move(ink));
        }
    } else ++original;
    check(!std::memcmp(&before,&c,sizeof c),"native caption changed source continuation");
    check(std::equal(table.begin(),table.end(),g_ram+0x411c18),"sprite table mutated");
    check(ld32(0xa7a778)==tint,"fade/tint mutated");
    if (variant=="source") g_ram[0x411d94]^=1;
    if (variant=="resident") g_ram[0x2bfb44]^=1;
    st32(widget+12,1);
}

void config_save_captions(bool enabled) {
    constexpr unsigned sp=stack-2320;
    constexpr unsigned bgm=0x42cf60;
    at1_texture_labels::startup_binding=&at1_texture_label_binding;
    constexpr unsigned widgets[]{0x42cb70,0x42ccc0,0x42ce10,bgm,0x42d110,0x42d2c0,0x42b2b0,0x42b880};
    st32(0x56e288,0x3f800000);
    st32(0x56e28c,0x3f800000);
    st64(0xa7a778,0x3f80000080808080ull);
    st64(sp+48,0x114a70);
    st64(sp+80,0x118b90);
    unsigned translated=0;
    for (const auto widget:widgets) {
        const auto sprite=ld32(widget);
        const unsigned width=ld16(sprite+10), height=ld16(sprite+12), texture=ld16(sprite);
        const unsigned x=ld16(widget+4), y=ld16(widget+6), u=ld16(sprite+2), v=ld16(sprite+4);
        check((texture==107 || texture==18) && ld32(widget+8)==0 && ld32(widget+12)==0,
              "retail config/save widget drift");
        st64(sp+40,widget);
        Cpu c{};
        c.r[16].d[0]=context; c.r[17].d[0]=sprite; c.r[18].d[0]=texture; c.r[23].d[0]=context;
        c.r[22].d[0]=1728*16; c.r[30].d[0]=1824*16;
        c.r[28].d[0]=at1_texture_label_binding.global_pointer; c.r[29].d[0]=sp;
        screen_source::Draw draw;
        draw.count=2; draw.textured=draw.blend=true; draw.texture.image={0xadeae0u+texture*320u,0,0};
        const unsigned fx=(1728+x)*16, fy=(1824+y)*16;
        draw.vertices[0]={fx,fy,1,0x80808080u,u*16+8,v*16+8};
        draw.vertices[1]={fx+width*16,fy+height*16,1,0x80808080u,(u+width)*16+8,(v+height)*16+8};
        const auto before=c;
        auto caption=draw;
        // The Save notice is drawn by its projected caption owner, separately
        // from the six captions carried by the System sprite draw.
        const bool expected=enabled && texture==107;
        const bool admitted=at1_texture_labels::draw_source(c,at1_texture_label_binding,caption);
        if(admitted!=expected) std::cerr<<"config/save widget 0x"<<std::hex<<widget<<" sprite 0x"<<sprite<<'\n';
        check(admitted==expected,"config/save admission");
        check(!std::memcmp(&before,&c,sizeof c),"config/save changed CPU state");
        if (!expected) {
            check(!caption.canvas && !caption.paint,"original config/save sprite changed");
            continue;
        }
        ++translated;
        constexpr unsigned lane=74;
        check(at1_texture_labels::system_caption &&
              at1_texture_labels::system_caption(sprite).width==lane,"System label hit/paint width drift");
        const auto bounds=std::array<unsigned,4>{fx,fy,fx+lane*16,fy+height*16};
        const auto uv=std::array<unsigned,4>{0,0,lane*64,height*64};
        check(caption.paint && !caption.canvas && caption.paint->bounds==bounds && caption.paint->uv==uv,
              "System label did not fit the reserved selector lane");
        auto root=draw;
        check(at1_texture_labels::draw_system_source(c,sprite,root) && root.paint &&
              root.paint->bounds==bounds && root.paint->uv==uv &&
              root.paint->texture.image==caption.paint->texture.image,"native System and widget paths disagree");
        const auto &image=caption_images.at(caption.paint->texture.image.object);
        check(caption.vertices[0].x==fx && caption.vertices[0].y==fy &&
              caption.vertices[1].x==fx+width*16 && caption.vertices[1].y==fy+height*16 &&
              caption.vertices[0].z==1 && caption.vertices[0].rgba==0x80808080u,
              "config/save changed authored geometry, depth or tint");
        const auto has=[&](auto rgba){return std::find(image.pixels.begin(),image.pixels.end(),rgba)!=image.pixels.end();};
        check(has(0x806b4241u) && has(0x80ffffffu) && has(0x5f010101u),
              "System option slate ink, white outline or cast silhouette missing");
        const auto destination=os::env("AT1_CAPTION_CAPTURE_DIR");
        if (!destination.empty()) {
            std::ofstream file(os::path(destination)/(std::to_string(sprite)+".rgba"),std::ios::binary);
            for(unsigned row=0;row<height*4;++row) {
                const auto *pixels=image.pixels.data()+std::size_t(row)*image.width;
                file.write(reinterpret_cast<const char*>(pixels),std::streamsize(lane*4*sizeof(*pixels)));
            }
            check(bool(file),"config/save capture write");
        }
        auto wrong_atlas=draw;
        wrong_atlas.texture.image.object+=320;
        check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,wrong_atlas) && !wrong_atlas.canvas && !wrong_atlas.paint,
              "foreign config/save atlas admitted");
        auto wrong_uv=draw;
        ++wrong_uv.vertices[1].u;
        check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,wrong_uv) && !wrong_uv.canvas,
              "foreign config/save UV admitted");
    }
    check(translated==(enabled ? 6u : 0u) && at1_texture_labels::counters().submitted==2*translated,
          "config/save caption count");
    constexpr unsigned stereo=0x415a58, x=(1728+152)*16+3, y=(1824+200)*16+7;
    check(ld32(0x42d3b0)==stereo && ld16(stereo)==109 && ld16(stereo+10)==127 && ld16(stereo+12)==62,
          "combined System mode sprite drift");
    if(enabled) {
        const auto band=at1_texture_labels::system_caption(stereo);
        check(band.width==127 && band.preserve_top==36,"System mode logo would be cropped");
    }
    Cpu cpu{};
    // The field menu can use the original widget path instead of the
    // native System page. It must submit the logo and keep only the band
    // in the translated draw, with the original tint and 12.4 positions.
    static std::vector<screen_source::Draw> artwork;
    const auto previous=screen_source::submit.exchange(+[](Cpu &,const screen_source::Draw &draw){
        artwork.push_back(draw);return true;
    });
    st64(sp+40,0x42d3b0);st64(0xa7a778,0x3f80000040808080ull);
    cpu.r[16].d[0]=context;cpu.r[17].d[0]=stereo;cpu.r[18].d[0]=109;cpu.r[23].d[0]=context;
    cpu.r[22].d[0]=1728*16+3;cpu.r[30].d[0]=1824*16+7;
    cpu.r[28].d[0]=at1_texture_label_binding.global_pointer;cpu.r[29].d[0]=sp;
    for(unsigned top:{0u,35u,36u,37u}) {
        screen_source::Draw draw;
        draw.count=2;draw.textured=draw.blend=true;draw.texture.image={0xadeae0u+109u*320u,0,0};
        draw.vertices[0]={x,y+top*16,1,0x40808080u,8,top*16+8};
        draw.vertices[1]={x+127*16,y+62*16,1,0x40808080u,127*16+8,62*16+8};
        auto retail=draw;
        const bool split=enabled && top==0;
        check(at1_texture_labels::draw_source(cpu,at1_texture_label_binding,retail)==split &&
              bool(retail.paint)==split && artwork.size()==unsigned(split),"field System mode caption missing");
        if(split) {
            const auto &logo=artwork.front();
            check(!logo.paint && logo.texture==draw.texture && logo.vertices[0]==draw.vertices[0] &&
                  logo.vertices[1].y==y+36*16 && logo.vertices[1].v==36*16+8 &&
                  logo.vertices[1].rgba==0x40808080u,"field System logo changed");
            check(retail.vertices[0].y==logo.vertices[1].y && retail.vertices[0].v==logo.vertices[1].v &&
                  retail.vertices[1]==draw.vertices[1] && retail.paint->bounds==std::array<unsigned,4>{x,y+36*16,x+127*16,y+62*16},
                  "field System mode label geometry drift");
            artwork.clear();
        }
        const bool ok=enabled && top==36;
        check(at1_texture_labels::draw_system_source(cpu,stereo,draw)==ok && bool(draw.paint)==ok,
              "System mode caption must only own the lower band");
        if(ok) {
            check(draw.paint->bounds==std::array<unsigned,4>{x,y+36*16,x+127*16,y+62*16} &&
                  draw.paint->uv==std::array<unsigned,4>{0,0,127*64,26*64},"System mode caption covered logo");
            const auto &image=caption_images.at(draw.paint->texture.image.object);
            check_ink_bounds(image,127,26);
            const auto &pixels=image.pixels;
            check(std::find(pixels.begin(),pixels.end(),0x80ffffffu)!=pixels.end(),"missing System mode text");
        }
    }
    screen_source::submit=previous;
    submitted=translated;
    original=std::size(widgets)-translated;
}

void item_sheet_parent(unsigned sp,unsigned list) {
    st64(sp+48,0x114a70);st64(sp+80,0x118b90);st64(sp+2312,0x1163f4);st64(sp+2320,owner);
    st64(sp+2352,0x11907c);st64(sp+2368,0x11e4e8);st64(sp+2384,owner);
    st64(sp+2400,0x11e430);st64(sp+2432,0x2c6368);
    st32(owner,list);
}

void page_key(bool enabled) {
    namespace ip=at1_input_prompts;
    constexpr unsigned sp=stack-2320;
    st64(0xa7a778,0x3f80000040808080ull);
    Cpu c{};c.r[16].d[0]=context;c.r[17].d[0]=0x4134a8;c.r[18].d[0]=53;
    c.r[23].d[0]=context;c.r[28].d[0]=at1_texture_label_binding.global_pointer;c.r[29].d[0]=sp;
    auto icon=std::make_shared<const at1::native_ui::CaptionRaster>(
        std::vector<std::uint32_t>(440,0x80ffffffu),20,22,at1::image::ArtProfile::original_filter);
    for(const unsigned list:{0x421920u,0x422340u,0x423b70u}) {
        const auto widget=list+8*48;
        item_sheet_parent(sp,list);st16(owner+8,324);st16(owner+10,27);st64(sp+40,widget);
        const auto x=(1728u+324+ld16(widget+4))*16,y=(1824u+27+ld16(widget+6))*16;
        screen_source::Draw draw;
        draw.count=2;draw.textured=draw.blend=true;draw.texture.image={0xadeae0+53*320,0,0};
        draw.vertices[0]={x,y,4,0x40808080u,8,1064};
        draw.vertices[1]={x+320,y+352,4,0x40808080u,328,1416};
        const auto submit=[&](bool accepted) {
            auto attempt=draw;
            check(at1_texture_labels::draw_source(c,at1_texture_label_binding,attempt)==accepted &&
                  bool(attempt.canvas)==accepted,"item page key owner");
            if(accepted)check(attempt.canvas->caption==icon && attempt.canvas->source_paint &&
                attempt.canvas->source_paint->depth==4 && attempt.canvas->source_paint->opacity==64 &&
                attempt.canvas->x==571 && attempt.canvas->y==27+ld16(widget+6),"item key lost paint or bounds");
        };
        ip::publish_keyboard_page_icon(icon);
        ip::title_device.store(ip::Device::xbox);submit(false);
        ip::title_device.store(ip::Device::keyboard_mouse);submit(enabled);
        st32(owner,list+48);submit(false);st32(owner,list);
        st64(sp+2432,0x2c636c);submit(false);st64(sp+2432,0x2c6368);
        ++draw.vertices[0].u;submit(false);--draw.vertices[0].u;
        ip::publish_keyboard_page_icon({});submit(false);
    }
}

void status_captions(bool enabled) {
    constexpr unsigned sp=stack-2320;
    constexpr unsigned texture=67, image=0xadeae0+texture*320;
    constexpr unsigned copied_widget=0x1510000;
    st32(0x56e288,0x3f800000); st32(0x56e28c,0x3f800000);
    st64(0xa7a778,0x3f80000080808080ull);
    st64(sp+48,0x114a70); st64(sp+80,0x118b90);
    for (const unsigned widget:{0x41a540u,0x4235a0u,0x424140u,0x423a20u}) {
        const auto sprite=ld32(widget);
        const unsigned width=ld16(sprite+10), height=ld16(sprite+12);
        const unsigned x=ld16(widget+4), y=ld16(widget+6);
        check(ld16(sprite)==texture && ld32(widget+8)==0 && ld32(widget+12)==0,"retail status widget drift");
        Cpu c{};
        c.r[16].d[0]=context; c.r[17].d[0]=sprite; c.r[18].d[0]=texture;
        c.r[22].d[0]=1728*16; c.r[30].d[0]=1824*16;
        c.r[23].d[0]=context; c.r[28].d[0]=at1_texture_label_binding.global_pointer; c.r[29].d[0]=sp;
        const auto source_x=(1728+x)*16, source_y=(1824+y)*16;
        screen_source::Draw draw;
        draw.count=2; draw.textured=draw.blend=true; draw.texture.image={image,0,0};
        draw.vertices[0]={source_x,source_y,1,0x80808080u,unsigned(ld16(sprite+2))*16+8,unsigned(ld16(sprite+4))*16+8};
        draw.vertices[1]={source_x+width*16,source_y+height*16,1,0x80808080u,
                          unsigned(ld16(sprite+6))*16+24,unsigned(ld16(sprite+8))*16+24};
        const auto before=c;
        st64(sp+40,widget);
        auto caption=draw;
        check(at1_texture_labels::draw_source(c,at1_texture_label_binding,caption)==enabled,"status caption admission");
        check(!std::memcmp(&before,&c,sizeof c),"status caption changed CPU state");
        if (!enabled) {
            check(!caption.canvas,"unselected status catalog drew translated text");
            continue;
        }
        check(caption.canvas && caption.canvas->source_paint && at1::native_ui::valid(*caption.canvas),"status caption canvas");
        const auto &canvas=*caption.canvas;
        check(canvas.width==width && canvas.height==height && canvas.raster_scale==4 &&
              canvas.x==int(x) && canvas.y==int(y),"status caption changed authored geometry");
        const auto mask=canvas.pixels();
        check(std::find(mask.begin(),mask.end(),0x80ffffffu)!=mask.end() &&
              std::any_of(mask.begin(),mask.end(),[](auto p){return (p>>24)>0 && (p>>24)<128;}) &&
              std::all_of(mask.begin(),mask.end(),[](auto p){return !(p>>24) || (p&0xffffffu)==0xffffffu;}),
              "AT_MOJI must be glyph coverage only, not a tinted silhouette");
        for (const auto tint:{0x801e0f0fu,0x40808080u}) {
            auto tinted=draw;
            tinted.vertices[0].rgba=tinted.vertices[1].rgba=tint;
            st32(0xa7a778,tint);
            check(at1_texture_labels::draw_source(c,at1_texture_label_binding,tinted) && tinted.canvas &&
                  tinted.canvas->caption==canvas.caption && tinted.canvas->tint==tint &&
                  tinted.canvas->source_paint->opacity==tint>>24,
                  "dark or faded source must reuse the white mask with its original tint");
        }
        st32(0xa7a778,0x80808080u);
        std::memcpy(g_ram+copied_widget,g_ram+widget,48);
        st64(sp+40,copied_widget);
        auto copy=draw;
        check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,copy) && !copy.canvas,"copied status widget");
        if(widget==0x41a540) {
            const unsigned panel=copied_widget-212-29*48;
            std::memcpy(g_ram+panel+212,g_ram+0x419fd0,30*48);
            st32(panel+52,1728*16);st32(panel+56,1824*16);
            st64(sp+2312,0x1163f4);st64(sp+2328,panel);st64(sp+2352,0x2c09b8);
            st64(sp+2480,0x2c18f4);st64(sp+2496,panel);
            auto live=draw;
            check(at1_texture_labels::draw_source(c,at1_texture_label_binding,live) && live.canvas &&
                  live.canvas->caption==caption.canvas->caption,"live status panel retained Japanese critical stat");
            st64(sp+2480,0x2c18f8);
            auto foreign=draw;
            check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,foreign),"unrelated copied stat");
        }
        st64(sp+40,widget);
        auto wrong_atlas=draw;
        wrong_atlas.texture.image.object+=320;
        check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,wrong_atlas) && !wrong_atlas.canvas,"foreign status atlas");
        auto wrong_uv=draw;
        ++wrong_uv.vertices[1].u;
        check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,wrong_uv) && !wrong_uv.canvas,"foreign status UV");
    }
    check(at1_texture_labels::counters().submitted==(enabled ? 13u : 0u),"status caption count");
    run(20);run(20,"detail");run(20,"back");run(20,"faded");run(20,"foreign");run(20,"unowned");
    check(submitted==(enabled?4u:0u) && original==(enabled?2u:6u),"status parent or actor guard");
    for(auto variant:{"detail","back","faded","","foreign","wrong-root","unowned"})run(11,variant);
    check(submitted==(enabled?11u:0u) && original==(enabled?2u:13u),"Equip title lost its picker or parent");
    page_key(enabled);
}

std::optional<std::uint64_t> map_caption(const at1::map_captions::Widget &widget,
        unsigned index,int x,int y,unsigned color,std::string_view variant={},bool enabled=true) {
    namespace map=at1::map_captions;
    constexpr unsigned sp=stack-2448;
    const auto row=map::caption(widget,index);
    st16(widget.address+8,std::uint16_t(index));
    st32(owner,widget.list);
    st16(owner+8,std::uint16_t(x-widget.x));
    st16(owner+10,std::uint16_t(y-widget.y));
    st64(sp+40,widget.address);st64(sp+48,0x114a70);st64(sp+80,0x118b90);
    st64(sp+2312,0x1163f4);st64(sp+2320,owner);st64(sp+2352,0x11907c);
    st64(sp+2368,0x11e4e8);st64(sp+2384,owner);st64(sp+2400,0x11e430);
    st64(sp+2416,unsigned(widget.loop_index));st64(sp+2432,widget.caller);
    st64(0xa7a778,std::uint64_t(color)|(std::uint64_t(0x3f800000)<<32));
    Cpu c{};
    c.r[16].d[0]=context;c.r[17].d[0]=row.sprite;c.r[18].d[0]=row.texture;
    c.r[23].d[0]=context;c.r[28].d[0]=at1_texture_label_binding.global_pointer;c.r[29].d[0]=sp;
    screen_source::Draw draw;draw.count=2;draw.textured=draw.blend=true;draw.texture.image={1,0,0};
    draw.texture.tex0=(std::uint64_t(row.exponent)<<26)|(std::uint64_t(row.exponent)<<30);
    const unsigned fx=(1728+x)*16, fy=(1824+y)*16;
    draw.vertices[0]={fx,fy,1,color,row.u*16+8,row.v*16+8};
    draw.vertices[1]={fx+row.width*16,fy+row.height*16,1,color,(row.u+row.width)*16+8,(row.v+row.height)*16+8};
    if(variant=="caller") st64(sp+2432,widget.caller+4);
    if(variant=="other-list") st32(owner,widget.list+48);
    if(variant=="scroll") st16(owner+8,std::uint16_t(x-widget.x+1));
    if(variant=="uv") ++draw.vertices[0].u;
    if(variant=="scale") draw.texture.tex0^=1u<<26;
    if(variant=="texture") ++c.r[18].d[0];
    if(variant=="loop") ++ps2::g_ram[sp+2416];
    const auto before=c;
    const bool native=at1_texture_labels::draw_source(c,at1_texture_label_binding,draw);
    check(native==(enabled && variant.empty()),"map source ownership");
    check(!std::memcmp(&before,&c,sizeof c),"map caption changed source continuation");
    if(!native) return {};
    if(!(color>>24) || x+int(row.width)<=0 || y+int(row.height)<=0 ||
        x>=640 || y>=448) {
        check(draw.material_only && !draw.paint && !draw.canvas,"invisible map caption produced a draw");
        return {};
    }
    caption_image(draw,row.width,row.height);
    check(!draw.paint->bounds,"map translation overrode the authored sprite rectangle");
    check(draw.vertices[0].x==fx && draw.vertices[0].y==fy &&
          draw.vertices[1].x==fx+row.width*16 && draw.vertices[1].y==fy+row.height*16,
          "map source position or native clipping changed");
    check(draw.vertices[0].rgba==color && draw.vertices[1].rgba==color && draw.vertices[0].z==1,
          "map tint, fade or depth was not retained");
    return draw.paint->texture.image.object;
}

void map_captions(bool enabled) {
    namespace map=at1::map_captions;
    constexpr auto normal=map::widgets[0], selected=map::widgets[1], town=map::widgets.back();
    constexpr unsigned neutral=0x80808080u;
    if(!enabled) {
        map_caption(normal,0,8,8,neutral,{},false);
        map_caption(town,1,8,8,neutral,{},false);
        return;
    }
    const auto before=at1_texture_labels::counters();
    for(unsigned i=0;i<map::world_names.size();++i) {
        map_caption(normal,i,8,8,neutral);
        map_caption(map::widgets[1+i%4],i,8,8,neutral);
    }
    for(unsigned i=0;i<map::town_names.size();++i) map_caption(town,i,8,8,neutral);
    for(const auto variant:{"caller","other-list","scroll","uv","scale","texture","loop"})
        map_caption(selected,0,8,8,neutral,variant);
    const auto opaque=map_caption(selected,24,8,8,neutral);
    const auto half=map_caption(selected,24,8,8,0x40808080);
    const auto clipped=map_caption(selected,24,-15,-2,neutral);
    check(opaque && opaque==half && opaque==clipped,"map fade or clip changed the resident image");
    map_caption(selected,24,-128,-2,neutral);
    map_caption(selected,24,8,8,0);
    check(at1_texture_labels::counters().submitted-before.submitted==66,"map submissions duplicated or missing");
    // A translated town uses the exact same visibility edges as the original.
    const auto row=map::caption(town,1);
    const auto title=map_caption(town,1,8,8,neutral);
    check(title && title==map_caption(town,1,1-int(row.width),1-int(row.height),0x40808080),
          "clipped town title lost its resident image");
    map_caption(town,1,-int(row.width),8,neutral);
    map_caption(town,1,8,-int(row.height),neutral);
    map_caption(town,1,640,8,neutral);
    map_caption(town,1,8,448,neutral);
    map_caption(town,1,8,8,0);
    // Load/rollback changes the whole RAM image, including source witnesses.
    // Prime the positive result above, then replace the reference image twice.
    constexpr unsigned call=0x2cfa14;
    const auto original=ps2::ld32(call);
    const auto replace_call_image=[&](std::uint32_t value) {
        ps2::store(ps2::g_ram+call,value);
        source_memory_revision::replace_ram(g_ram);
        caption_images.clear(); // fixture sink only owns uploads for the active RAM generation
    };
    replace_call_image(0);
    map_caption(normal,0,8,8,neutral,{},false);
    replace_call_image(original);
    map_caption(normal,0,8,8,neutral);
}

void status_chart(bool enabled) {
    constexpr auto addr=at1_texture_manager::heroine_status_descriptor;
    constexpr unsigned src=0x1700000,bytes=256*256;
    const auto root=os::path(os::env("AT1_CAPTION_CAPTURE_DIR"));
    std::ifstream input(root/"status.raw",std::ios::binary);
    check(bool(input.read(reinterpret_cast<char*>(g_ram+src),bytes)),"read retail chart");
    st16(addr+8,0x13);st16(addr+22,256);st16(addr+24,256);st32(addr+96,src);
    std::string error;
    check(at1_texture_labels::load_catalog(os::path(os::env("PS2_AT1_NATIVE_LABELS")),
        at1_texture_label_binding,error),"chart catalog");
    static std::vector<std::uint8_t> pixels;
    at1_tim2_transfer::submit=+[](Cpu &,unsigned,const at1_tim2_transfer::Upload &value){
        check(value.valid() && value.source==scene_source::ImageSource{addr,0,0} && value.format==0x13,
              "indexed chart material changed");
        pixels.assign(value.pixels.begin(),value.pixels.end());return true;
    };
    Cpu cpu{};
    const auto before=at1::identity::sha256({g_ram+src,bytes});
    at1_texture_manager::ensure(cpu,addr,false,0);
    check(pixels.size()==bytes && at1::identity::sha256({g_ram+src,bytes})==before,"chart changed RAM");
    if(!enabled) {
        check(std::equal(pixels.begin(),pixels.end(),g_ram+src),"unselected chart changed");
        return;
    }
    std::ofstream output(root/"chart.raw",std::ios::binary);
    check(bool(output.write(reinterpret_cast<const char*>(pixels.data()),bytes)),"chart capture");
    // Even a cached result requires a matching plane and both descriptors.
    const auto paint=at1_texture_manager::annotation_paint.load();
    auto payload=at1_texture_manager::image_payload(addr,false,0);
    check(paint && std::ranges::equal(paint(payload),pixels),"chart cache");
    g_ram[src]^=1;check(paint(payload).empty(),"changed chart accepted");g_ram[src]^=1;
    st16(0x412824,57);check(paint(payload).empty(),"changed chart descriptor accepted");
}

void extra_captions(bool enabled,bool short_page=false) {
    struct Group { unsigned widget, rows, texture; };
    constexpr Group groups[]{
        {0x419850,8,66}, {0x41a030,1,66}, {0x419f70,1,66}, {0x41b4d0,1,66}, {0x41e920,3,66},
        {0x42c270,1,71}, {0x42c300,1,71},
        // Item detail templates share the caption with different counters and header heights.
        {0x4219e0,1,39}, {0x422400,1,39}, {0x422b20,1,39}, {0x423c30,1,39},
        {0x4246b0,1,39}, {0x424aa0,1,39}, {0x4257f0,1,39}, {0x425c40,1,39},
        {0x4264e0,1,39}, {0x426990,1,39},
        {0x423bd0,1,39}, {0x424650,1,39}, {0x424a40,1,39}, {0x425790,1,39},
        {0x425be0,1,39}, {0x426480,1,39}, {0x426930,1,39},
        {0x421320,1,30}, {0x421410,1,30}, {0x421500,1,30}, {0x4215f0,1,30}, {0x421860,1,30},
        {0x419a60,1,66}, {0x419940,1,67}, {0x4199a0,1,67}, {0x41bfe0,1,57},
        // The three palettes each have two lists sharing the same page, level and total art.
        {0x42f480,1,33}, {0x42fb40,1,33}, {0x430170,1,33}, {0x4319d0,1,33}, {0x432090,1,33}, {0x432300,1,33},
        {0x42e6d0,1,33}, {0x42ed90,1,33}, {0x42f3c0,1,33}, {0x430fe0,1,33}, {0x4316a0,1,33}, {0x431910,1,33},
        {0x430230,1,33}, {0x4308f0,1,33}, {0x430f20,1,33}, {0x4323c0,1,33}, {0x432a80,1,33}, {0x432cf0,1,33},
    };
    constexpr unsigned sp=stack-2320;
    constexpr unsigned rgba=0x80808080u;
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    st64(0xa7a778,0x3f80000080808080ull);
    st64(sp+48,0x114a70);st64(sp+80,0x118b90);
    unsigned matched=0,collection_pages=0;
    std::unordered_map<unsigned,std::vector<std::pair<int,int>>> capitals;
    for (const auto [widget,rows,texture]:groups) for (unsigned i=0;i<rows;++i) {
        const auto sprite=ld32(widget)+i*20;
        const unsigned width=ld16(sprite+10), height=ld16(sprite+12), u=ld16(sprite+2), v=ld16(sprite+4);
        check(ld16(sprite)==texture && ld16(widget+10)==0,"extra retail owner template");
        const bool full_page=sprite==0x41386c && !short_page;
        const auto list=widget-4*48;
        if(full_page) item_sheet_parent(sp,list);
        st16(widget+8,std::uint16_t(i));st64(sp+40,widget);
        const bool centered=ld32(widget+12)==1;
        const int x=80+std::int16_t(ld16(widget+4))-(centered ? int(width)/2 : 0);
        const int y=20+std::int16_t(ld16(widget+6));
        Cpu c{};
        c.r[16].d[0]=context;c.r[17].d[0]=sprite;c.r[18].d[0]=texture;c.r[23].d[0]=context;
        c.r[22].d[0]=(1728+80)*16;c.r[30].d[0]=(1824+20)*16;
        c.r[28].d[0]=at1_texture_label_binding.global_pointer;c.r[29].d[0]=sp;
        screen_source::Draw draw;
        draw.count=2;draw.textured=draw.blend=true;draw.texture.image={0xadeae0u+texture*320u,0,0};
        const unsigned fx=(1728+x)*16, fy=(1824+y)*16;
        draw.vertices[0]={fx,fy,1,rgba,u*16+8,v*16+8};
        draw.vertices[1]={fx+width*16,fy+height*16,1,rgba,(u+width)*16+8,(v+height)*16+8};
        const auto before=c;
        auto native=draw;
        check(at1_texture_labels::draw_source(c,at1_texture_label_binding,native)==enabled,"extra caption admission");
        check(!std::memcmp(&before,&c,sizeof c),"extra caption changed CPU state");
        if (!enabled) continue;
        ++matched;
        std::span<const std::uint32_t> ink;
        if (native.paint) {
            check(native.vertices[0].x==fx && native.vertices[0].y==fy &&
                  native.vertices[1].x==fx+width*16 && native.vertices[1].y==fy+height*16 &&
                  native.vertices[0].z==1 && native.vertices[0].rgba==rgba,
                  "extra caption changed authored geometry, depth or tint");
            if (full_page) {
                const auto right=fx+(width-3)*16;
                const auto expected=std::array<unsigned,4>{right-80*16,fy,right,fy+height*16};
                check(native.paint->bounds==expected,"full page caption exceeded the counter gutter");
                const auto &image=caption_images.at(native.paint->texture.image.object);
                ink=image.pixels;
                check(native.paint->uv==std::array<unsigned,4>{0,0,80*64,15*64},
                      "full page caption used the wrong ink width");
            } else {
                check(!native.paint->bounds,"ordinary caption moved its paint");
                const auto &image=caption_image(native,width,height);
                if(texture==33 || texture==57 || texture==67 || widget==0x419a60 || sprite==0x4137cc)
                    check_ink_bounds(image,width,height);
                ink=image.pixels;
            }
        } else {
            check(native.canvas && at1::native_ui::valid(*native.canvas) && native.canvas->x==x && native.canvas->y==y &&
                  native.canvas->width==width && native.canvas->height==height,"extra caption source geometry");
            check(native.canvas->tint==at1::native_ui::neutral_tint,"extra caption tint");
            ink=native.canvas->pixels();
        }
        if (sprite==0x4137cc)
            check(native.paint && width==28 && height==15 && ld16(widget+4)+width<ld16(widget+48+4),
                  "number sign reached the adjoining number");
        else if (texture==39)
            check(sprite==0x41386c && native.paint && width==44 && height==15 &&
                  ld16(widget+4)+width==ld16(widget+48+4),"page legend reached the adjoining number");
        unsigned color=texture==66 ? 0xf3dcd4 : texture==71 ? 0x987d7c : sprite==0x41386c ? 0x775451 :
                       texture==57 ? 0x400c0b : 0xffffff;
        if(texture==33) {
            constexpr unsigned page[]{0x906a64,0x7b6b84,0x847b6b},body[]{0x774c4d,0x5a526b,0x6b5a52};
            const auto bank=ld16(sprite+14);
            check(bank<3 && native.paint && !native.paint->bounds,"song card palette or extent changed");
            color=v==22 ? page[bank] : body[bank];
            st16(sprite+14,(bank+1)%3);
            auto foreign=draw;
            check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,foreign) && !foreign.paint,
                  "foreign song palette admitted");
            st16(sprite+14,bank);
        }
        check(std::any_of(ink.begin(),ink.end(),[color](unsigned value){
            return (value&0xffffff)==color && (value>>24)==128;
        }),"extra caption source palette");
        // Inspect the body of the first capital, excluding the rim and the
        // descenders in the rest of the word. All upgrades start with У.
        if (widget==0x41e920 || widget==0x419850 || texture==30) {
            const auto pitch=native.paint ? caption_images.at(native.paint->texture.image.object).width : width*4;
            int top=int(height*4),bottom=-1;
            for(unsigned col=0;col<width*4;++col) {
                bool body=false;
                for(int row=0;row<int(height*4);++row) {
                    const auto pixel=ink[row*pitch+col];
                    if((pixel>>24)<120 || (texture==30 ? (pixel&255)<240 : (pixel&255)>120))continue;
                    top=std::min(top,row);bottom=std::max(bottom,row);body=true;
                }
                if(!body && bottom>=0)break;
            }
            check(top>0 && bottom-top>=24 && bottom<int(height*4)-1,"missing or clipped menu capital");
            capitals[texture==30 ? texture : widget].emplace_back(top,bottom);
        }
        if (full_page) {
            const auto reject=[&] {
                auto candidate=draw;
                check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,candidate) &&
                      !candidate.paint && !candidate.canvas,"unproved full page caption expanded");
            };
            st32(owner,list+48);reject();st32(owner,list);
            st16(widget+48+4,208);reject();st16(widget+48+4,209);
            st64(sp+2432,0x2c636c);reject();st64(sp+2432,0x2c6368);
            // Collection reuses the inventory templates, but the live list
            // and page index are independently owned by its detail panel.
            st64(sp+2432,0x2c7dc8);st32(owner+0x70,list);
            for(unsigned category=0;category<3;++category)for(unsigned page=0;page<ld32(0x890f50+category*4);++page) {
                if(ld32(0x890f20+16*category+4*page)!=list)continue;
                st32(owner+0x64,category);st32(owner+0x6c,page);
                const auto digit=widget+48;
                const auto button=widget+4*48;
                // A single-page collection entry hides its Triangle but
                // leaves the Page 1/1 label and both digits on the sheet.
                if(ld32(0x890f50+category*4)==1)st16(button+8,0xffff);
                if(page==3)st16(digit+8,1);
                auto collection=draw;
                check(at1_texture_labels::draw_source(c,at1_texture_label_binding,collection) && collection.paint &&
                      collection.paint->bounds==native.paint->bounds,"collection page counter gutter");
                ++collection_pages;
                st32(owner+0x6c,4);reject();
                st32(owner+0x6c,page);st32(owner+0x70,list+48);reject();st32(owner+0x70,list);
                st16(digit+8,page==3 ? 0 : 1);reject();st16(digit+8,0);
                st16(button+8,2);reject();st16(button+8,0);
            }
            st64(sp+2432,0x2c6368);
        }
        auto foreign=draw;
        foreign.texture.image.object+=320;
        check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,foreign) && !foreign.canvas && !foreign.paint,
              "foreign extra atlas");
        ++draw.vertices[1].v;
        check(!at1_texture_labels::draw_source(c,at1_texture_label_binding,draw) && !draw.canvas && !draw.paint,
              "foreign extra UV");
    }
    check(matched==(enabled ? 60u : 0u),"missing extra caption fixtures");
    if(enabled) {
        for(const auto &[role,count]:std::array<std::pair<unsigned,unsigned>,3>{{{0x41e920,3},{0x419850,8},{30,5}}}) {
            const auto &bands=capitals.at(role);
            check(bands.size()==count,"incomplete typography group");
            const auto [low,high]=std::minmax_element(bands.begin(),bands.end());
            // Round letters overshoot the cap line slightly. Д has feet
            // below the baseline, so compare its cap, not its bottom.
            check(high->first-low->first<=(role==0x41e920 ? 0 : 2),"menu cap height or baseline changed within a role");
            if(role==0x41e920)check(*low==*high,"upgrade captions differ in size or baseline");
        }
    }
    check(collection_pages==(enabled && !short_page ? 7u : 0u),"missing collection page fixtures");
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3 || argc==4,"ELF/mode required");
        fixture::load_retail_ram(argv[1]);
        source_memory_revision::replace_ram(g_ram);
        at1_tim2_transfer::submit=upload_caption;
        at1::native_ui::install(sink,nullptr); // no GDI/System/font callback at all
        const std::string mode=argv[2];
        if (mode=="checkpoint-labels") {
            check(argc==4,"expected identity required");
            using ps2::at1_texture_labels::checkpoint_identity;
            const auto selected=os::env("PS2_AT1_NATIVE_LABELS");
            at1::identity::Hash digest{};
            digest.fill(0xff);
            if (selected.empty()) {
                check(checkpoint_identity(digest) && digest==at1::identity::Hash{},"no catalog must be reproducibly absent");
                return 0;
            }
            check(!checkpoint_identity(digest),"pending catalog admitted before authentication");
            ps2::at1_texture_labels::startup_binding=&at1_texture_label_binding;
            ps2::at1_texture_labels::prepare_selected_catalog();
            if (std::string_view(argv[3])=="invalid") {
                check(!checkpoint_identity(digest),"failed catalog identified as absent");
                return 0;
            }
            check(checkpoint_identity(digest) && at1::identity::hex(digest)==argv[3],"not the identity of the loaded catalog bytes");
            const auto identity=digest;
            source_memory_revision::replace_ram(g_ram);
            run(19);
            check(checkpoint_identity(digest) && identity==digest,"RAM replacement changed an immutable catalog identity");
            return 0;
        }
        if (mode=="chart" || mode=="chart-disabled") {
            status_chart(mode=="chart");
            std::cout<<'{';
        } else if (mode=="map" || mode=="map-disabled") {
            map_captions(mode=="map");
            std::cout<<'{';
        } else if (mode=="config-save" || mode=="config-save-disabled") {
            config_save_captions(mode=="config-save");
            std::cout<<'{';
        } else if (mode=="extra" || mode=="extra-short" || mode=="extra-disabled") {
            extra_captions(mode!="extra-disabled",mode=="extra-short");
            std::cout<<'{';
        } else if (mode=="status" || mode=="status-disabled") {
            status_captions(mode=="status");
            std::cout<<'{';
        } else if (mode=="secondary") {
            // These three names share a leading dash. Its body must land
            // on the same pixels even when only one name has no descender.
            ordinary=true;
            std::vector<std::pair<unsigned,unsigned>> reference;
            for(unsigned id:{2u,3u,4u}) {
                run(id);
                std::vector<std::pair<unsigned,unsigned>> dash;
                const auto pitch=last.width*last.raster_scale;
                for(unsigned x=0;x<pitch;++x) {
                    const auto before=dash.size();
                    for(unsigned y=0;y<last.height*last.raster_scale;++y) {
                        const auto pixel=last.rgba[y*pitch+x];
                        if((pixel>>24)>=120 && (pixel&255)<120)dash.emplace_back(x,y);
                    }
                    if(!dash.empty() && dash.size()==before)break;
                }
                check(!dash.empty() && (reference.empty() || reference==dash),"secondary name size or baseline drift");
                reference=std::move(dash);
            }
            check(submitted==3 && !original,"missing secondary name");
            std::cout<<'{';
        } else if (mode=="ordinary") {
            ordinary=true;
            run(2);
            run(2,"texels");
            check(submitted==1 && original==1,"ordinary caption accepted changed source texels");
            std::cout<<'{';
        } else if (mode=="all") {
            constexpr unsigned ids[]={0,1,2,4,6,7,8,9,10,11,12,19};
            std::cout<<"{\"rows\":[";
            bool comma=false;
            for (auto id:ids) {
                const auto before=submitted; run(id);
                if (comma) std::cout<<',';
                comma=true; std::cout<<"{\"index\":"<<id<<",\"submitted\":"<<(submitted-before)<<'}';
            }
            std::cout<<"],";
        } else {
            run(19);
            const bool enabled=(mode=="enabled" || mode=="edited");
            check(submitted==unsigned(enabled) && original==unsigned(!enabled),"provider/opt-in outcome");
            const auto prepared=ps2::at1_texture_labels::counters().prepared;
            if (enabled) {
                check(ps2::at1_texture_labels::state_requires_cold_boot(),"missing cold guard");
                run(19);
                check(submitted==2 && original==0,"repeated native source values");
                const auto opaque=last.rgba; tint=0x40808080; run(19); tint=0x80808080;
                check(last.rgba==opaque && caption_images.size()==1,"fading title repainted its immutable image");
                unsigned expected=0;
                for (const auto &v:{"copy","kind0","caller","wrapper","owner","secondary","source","resident"}) {
                    run(19,v); ++expected; check(original==expected && submitted==3,"foreign parent/source replaced");
                }
                run(13); ++expected;
                check(original==expected && submitted==3,"unknown caption ownership");
                check(prepared>0 && ps2::at1_texture_labels::counters().prepared==prepared,"draw rerasterized immutable effects");
                check(ps2::at1_texture_labels::counters().font_glyphs>=161,"embedded provider missing");
            } else check(!ps2::at1_texture_labels::state_requires_cold_boot() || mode=="overflow","corrupt cold state");
            std::cout<<'{';
        }
        std::cout<<"\"original_sprites\":"<<original<<",\"native_submissions\":"<<submitted<<",\"prepared_labels\":"<<ps2::at1_texture_labels::counters().prepared<<",\"font_glyphs\":"<<ps2::at1_texture_labels::counters().font_glyphs<<",\"game_launched\":false}\n";
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
