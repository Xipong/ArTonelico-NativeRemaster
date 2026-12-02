// Authenticated original retail writer is the geometry/accounting oracle.
// A synthetic embedded font is a controlled asset boundary, not a visual gate.
#include "at1_widescreen.hpp"
#include "at1_system_menu.hpp"
#include "at1_text_overlay.hpp"
#include "at1_ui_screen.hpp"
#include "at1_texture_labels.hpp"
#include "at1_map_captions.hpp"
#include "at1_result_captions.hpp"
#include "at1_tim2_transfer.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <source_location>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};

std::uint64_t frame_count(){return 42;}
bool preempt(Cpu&){throw std::runtime_error("unexpected caption timeslice");}
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected caption division breakpoint");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t){throw std::runtime_error("unexpected slow load");}
#define STORE(N,T) void slow_st##N(std::uint32_t,T){throw std::runtime_error("unexpected slow store");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
}
const ps2::at1_system_menu::PageBinding at1_system_page_binding{};
#include "caption_source_aot.inc"
namespace {
using namespace ps2;
unsigned checks{},cases{};
void check(bool value,std::source_location at=std::source_location::current()) {
    ++checks;if(!value)throw std::runtime_error("caption source case "+std::to_string(cases)+" line "+std::to_string(at.line()));
}
std::uint64_t frame(){return 42;}
std::vector<screen_source::Draw> draws;
bool capture(Cpu &,const screen_source::Draw &draw){draws.push_back(draw);return true;}
unsigned result_uploads{}, charge_uploads{}, title_uploads{}, save_empty_uploads{}, map_uploads{}, panel_uploads{};
bool capture_caption_image(Cpu &,unsigned context,const at1_tim2_transfer::Upload &image) {
    namespace result=at1::result_captions;
    check(context==0 && image.valid() && image.source.native() && image.format==0);
    if ((image.source.object>>48)==0xca14) {
        check(image.width==1024 && (image.height==128 || image.height==256));
        unsigned ink=0;
        for(std::size_t i=3;i<image.pixels.size();i+=4) {
            check(image.pixels[i]<=128);
            if(image.pixels[i])++ink;
        }
        check(ink>0);
        ++map_uploads;return true;
    }
    if ((image.source.object>>48)==0xca13) {
        if (image.source.object==0xca13000000411ce0ull) {
            check(image.width==1024 && image.height==256);
            check(std::any_of(image.pixels.begin(),image.pixels.end(),[](auto value){return value!=0;}));
            ++title_uploads;
            return true;
        }
        const auto sprite=std::uint32_t(image.source.object);
        if (sprite==0x411a98 || sprite==0x411aac || sprite==0x4119e4) {
            check(image.width==(sprite==0x411aac ? 512u : 256u));
            check(image.height==(sprite==0x4119e4 ? 64u : 128u));
            unsigned ink=0;
            bool outline=false, body=false;
            for (std::size_t i=0;i<image.pixels.size();i+=4) {
                const auto color=ps2::load<std::uint32_t>(image.pixels.data()+i);
                check((color>>24)<=128);
                if (color>>24) ++ink;
                outline|=color==(sprite==0x4119e4 ? 0x80323232u : 0x80f2dbd4u);
                body|=sprite==0x4119e4 ? color==0x80ffffffu :
                    (color>>24)==128 && (color&0xff)<106 && ((color>>16)&0xff)>90;
            }
            check(ink>0 && outline && body);
            ++panel_uploads;
            return true;
        }
        check(image.width==1024 && image.height==128);
        unsigned ink=0;
        for(std::size_t i=0;i<image.pixels.size();i+=4) {
            const auto *color=image.pixels.data()+i;
            if(!color[3])continue;
            check(color[3]<=128 && color[0]==240 && color[1]==240 && color[2]==240);
            ++ink;
        }
        check(ink>0);
        ++save_empty_uploads;return true;
    }
    if ((image.source.object>>48)==0xca12) {
        const auto row=image.source.object&0xffff;
        check(row>=1 && row<=3);
        const std::array<std::array<unsigned,3>,3> edges{{{220,0,133},{106,0,148},{123,10,5}}};
        unsigned matched=0;
        for (std::size_t i=0;i<image.pixels.size();i+=4) {
            const auto *color=image.pixels.data()+i;
            check(color[3]<=128);
            if (color[3] && color[0]==edges[row-1][0] && color[1]==edges[row-1][1] && color[2]==edges[row-1][2]) ++matched;
        }
        check(matched>0);++charge_uploads;return true;
    }
    const bool green=image.source.object==result::native_image+result::name_slots.size()+1;
    unsigned ink=0;
    for(unsigned i=0;i<image.pixels.size();i+=4) {
        const auto *color=image.pixels.data()+i;
        if(!color[3])continue;
        check(color[3]<=128 && color[0]==(green?52:255) && color[1]==(green?229:255) && color[2]==(green?180:255));
        ++ink;
    }
    check(ink>0);
    ++result_uploads;
    return true;
}
constexpr unsigned outer=0x1800000,context=0x1700000;
Cpu prepare(unsigned widget,unsigned index,unsigned alpha,unsigned bad=0) {
    const bool command=widget==0x4a39a8,heading=widget==0x4a3a38;
    st64(outer+2216,0x1163f4);st64(outer+2256,0x11907c);
    st64(outer+2272,heading?0x1e6eb0:command?0x2ba510:0x2b8d70);
    st64(outer+(command?2312:2296),command?0x1cf1d0:0x2b9264);
    st64(outer+2368,0x1cf4a0);st32(0x4a2d78+16,124);st32(0x4a2d78+20,52);
    st32(0x4a2f28+16,124);st32(0x4a2f28+20,76);
    st16(widget+8,index);
    const auto sprite=ld32(widget)+20*index,slot=0xadeae0+unsigned(ld16(sprite))*320;
    st32(slot,64);st16(slot+16,0);st16(slot+26,64);st64(slot+32,0x2000050000000000ull);
    st32(context,kScratchpadBase);st32(context+4,kScratchpadBase);st32(context+48,0);st32(context+64,0);st32(context+100,0);
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    st64(0xa7a778,0x3f80000000808080ull|(std::uint64_t(alpha)<<24));st32(0xa7a798,0x1234);
    st64(outer-16,0x118b90);st32(at1_texture_label_binding.global_pointer-17172,100);
    if(bad==1)st64(outer-16,0x118b94);
    if(bad==2)st64(outer+2272,ld64(outer+2272)+4);
    Cpu c{};c.budget=100000;c.r[28].d[0]=at1_texture_label_binding.global_pointer;
    c.r[29].d[0]=outer-32;c.r[31].d[0]=0x114a70;c.r[21].d[0]=widget;c.r[23].d[0]=context;
    c.r[22].d[0]=(1728+100)*16;c.r[30].d[0]=(1824+100)*16;
    c.r[4].d[0]=context;c.r[5].d[0]=sprite;
    c.r[6].d[0]=c.r[22].d[0]+std::int16_t(ld16(widget+4))*16;
    c.r[7].d[0]=c.r[30].d[0]+std::int16_t(ld16(widget+6))*16;
    if(bad==3)++c.r[6].d[0];
    std::memset(g_spr,0xa5,kScratchpadSize);draws.clear();return c;
}

Cpu prepare_map(const at1::map_captions::Widget &widget,unsigned index) {
    auto c=prepare(widget.address,index,95);
    constexpr unsigned owner=0x1600100;
    st32(owner,widget.list);st16(owner+8,100);st16(owner+10,100);
    st64(outer+2224,owner);st64(outer+2272,0x11e4e8);st64(outer+2288,owner);
    st64(outer+2304,0x11e430);st64(outer+2320,unsigned(widget.loop_index));
    st64(outer+2336,widget.caller);
    const auto row=at1::map_captions::caption(widget,index);
    const auto descriptor=0xadeae0+row.texture*320;
    st64(descriptor+32,0x2000050000000000ull|(std::uint64_t(row.exponent)<<26)|(std::uint64_t(row.exponent)<<30));
    return c;
}

enum class ResultPath { names, settled, animated, stretched };
Cpu prepare_result(ResultPath path,unsigned index,bool foreign=false) {
    namespace result=at1::result_captions;
    const bool names=path==ResultPath::names,stretched=path==ResultPath::stretched;
    const auto &w=names?result::names:result::recovery;
    auto c=prepare(w.widget,index,95);
    const auto texture=0xadeae0+w.texture*320;
    st64(texture+32,0x2000050000000000ull|(std::uint64_t(w.tw)<<26)|(std::uint64_t(w.th)<<30));
    constexpr unsigned owner=0x1600100, item=13;
    st32(w.widget+12,0);
    const unsigned x=1728+100,y=1824+100;
    if(names) {
        st16(owner+0x3ee0,2);st16(owner+0x108,std::uint16_t(index));
        st32(owner+0xd4,x*16);st32(owner+0xd8,y*16);
        st64(outer+2256,foreign?0x322ef4:0x322ef8);st64(outer+2240,owner);st64(outer+2248,1);
    } else if(path==ResultPath::settled) {
        st16(owner+4,25);st16(owner+6,10);st64(owner+0x38+item*0x6e0,1ull<<33);
        st64(outer+2240,owner);st64(outer+2248,item);st64(outer+2256,0x11907c);
        st64(outer+2272,0x324950);
        c.r[6].d[0]=(1728+25+228+278)*16;c.r[7].d[0]=(1824+10+38+26)*16;
    } else {
        const unsigned effect=owner+0x30+item*0x6e0;
        st32(w.widget+12,39);
        st32(effect,w.widget);st64(effect+8,0);st8(effect+4,3);st8(effect+13,foreign?0x38:0x39);
        st64(outer+2216,0x180aac);st64(outer+2264,effect);st64(outer+2312,stretched?0x180050:0x180434);
        st64(outer+2400,owner);st64(outer+2408,item);st64(outer+2456,0x3249b4);
        if(stretched) {
            st64(outer-16,0x118c4c);c.r[31].d[0]=0x115980;
            c.r[8].d[0]=122*16;c.r[9].d[0]=45*16;
        }
    }
    return c;
}

Cpu prepare_charge(unsigned widget,unsigned caller,unsigned scale) {
    auto c=prepare(widget,0,95);
    constexpr unsigned texture=0xadeae0+815*320;
    st64(texture+32,0x2000050000000000ull|(8ull<<26)|(8ull<<30));
    st64(outer-16,0x118880);st64(outer+2272,caller);c.r[31].d[0]=0x115928;
    const auto sprite=ld32(widget);
    c.r[8].d[0]=ld16(sprite+10)*scale;c.r[9].d[0]=ld16(sprite+12)*scale;
    return c;
}
}
int main(int argc,char **argv)try {
    check(argc==3 || (argc==4 && std::string_view(argv[3])=="menu-panels"));
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    std::memcpy(g_ram+0x100000,elf.data()+4096,elf.size()-4096);
    source_memory_revision::replace_ram(g_ram);std::string error;
    if (!at1_texture_labels::load_catalog(argv[2],at1_texture_label_binding,error))
        throw std::runtime_error(error);
    at1::hud_source::frame_provider=frame;screen_source::submit=capture;at1_tim2_transfer::submit=capture_caption_image;
    std::vector<std::uint8_t> before(kRamSize),expected(kRamSize);
    std::vector<at1::native_ui::Canvas> canvases;
    for(const unsigned widget:{0x4a39a8u,0x4a2da8u,0x4a2f58u,0x4a3a38u,0x4a2dd8u,0x4a2f88u,0x4a30a8u}) {
        const unsigned count=widget==0x4a39a8?10:widget==0x4a2da8||widget==0x4a2f58?8:1;
        for(unsigned index=0;index<count;++index)for(unsigned opacity:{128u,64u}) {
            ++cases;const auto initial=prepare(widget,index,opacity);
            std::memcpy(before.data(),g_ram,kRamSize);auto original=initial;caption_aot::retail(original);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);
            std::memset(g_spr,0xa5,kScratchpadSize);auto translated=initial;caption_aot::native(translated);
            check(draws.size()==1 && draws[0].canvas.has_value());const auto &draw=draws[0];const auto &canvas=*draw.canvas;
            check(at1::native_ui::valid(canvas) && canvas.source_paint.has_value());
            check(draw.count==2 && draw.texture.image.object==0xadeae0+unsigned(ld16(initial.r[5].w[0]))*320);
            check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
            check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[1].rgba==draw.vertices[0].rgba);
            check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
            const auto &paint=*canvas.source_paint;
            check(paint.x0==int(words[6]&65535)-1728*16 && paint.y0==int((words[6]>>16)&65535)-1824*16);
            check(paint.x1==int(words[8]&65535)-1728*16 && paint.y1==int((words[8]>>16)&65535)-1824*16);
            check(paint.depth==0x1234 && paint.opacity==opacity);
            check(canvas.x==paint.x0/16 && canvas.y==paint.y0/16);
            check(std::memcmp(expected.data(),g_ram,context)==0 &&
                  std::memcmp(expected.data()+context+104,g_ram+context+104,kRamSize-context-104)==0);
            check(translated.r[29].d[0]==original.r[29].d[0] && translated.pc==original.pc && translated.budget==original.budget);
            check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
            check(std::any_of(canvas.rgba.begin(),canvas.rgba.end(),[](auto p){return p>>24;}));
            if(opacity==128)canvases.push_back(canvas);
            else {const auto &opaque=canvases.back();check(canvas.rgba.size()==opaque.rgba.size());
                for(unsigned i=0;i<canvas.rgba.size();++i)
                    check((canvas.rgba[i]&0xffffff)==(opaque.rgba[i]&0xffffff) && (canvas.rgba[i]>>24)==(opaque.rgba[i]>>24)/2);}
        }
    }
    for(bool tight:{false,true}) {
        ++cases;constexpr unsigned widget=0x419760,owner=0x1600100;
        const unsigned opacity=tight?64:128;
        auto c=prepare(widget,10,opacity);c.budget=tight?64:100000;
        st32(owner-100,0x418170);st32(owner,widget);st32(owner+8,0);
        st32(owner+96,1);st32(owner+100,0x426c90);st32(owner+108,(20u<<16)|209u);
        st64(outer+2224,owner);st64(outer+2272,0x11e4e8);st64(outer+2288,owner);
        st64(outer+2304,0x11e430);st64(outer+2320,owner);st64(outer+2336,0x2bfb88);
        c.r[22].d[0]=1728*16;c.r[30].d[0]=1824*16;
        c.r[6].d[0]=(1728+130-84/2)*16;c.r[7].d[0]=(1824+19)*16;
        std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail(original);
        std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
        std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
        caption_aot::native(c);check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
        const auto &draw=draws[0];
        check(draw.paint->bounds==std::array<unsigned,4>{(1728+53)*16,(1824+19)*16,(1728+207)*16,(1824+51)*16});
        check(draw.paint->uv==std::array<unsigned,4>{0,0,154*64,32*64});
        check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
        check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[0].rgba>>24==opacity);
        check(c.budget==original.budget && (c.budget<0)==tight);
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
    }
    check(title_uploads==1);
    // Both empty-slot widgets keep their source rectangle, tint and Z. The
    // translated ink must use that sprite's raster state during the fade.
    for(const unsigned widget:{0x42b2b0u,0x42b880u}) {
        for(const unsigned opacity:{48u,128u}) {
            ++cases;
            auto c=prepare(widget,0,opacity);
            const auto initial=c;
            std::memcpy(before.data(),g_ram,kRamSize);auto original=c;
            caption_aot::retail(original);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
            caption_aot::native(c);
            check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
            const auto &draw=draws[0];
            check(draw.count==2 && draw.context==0 &&
                  draw.texture.image.object==0xadeae0+unsigned(ld16(initial.r[5].w[0]))*320);
            check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
            check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
            check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[0].z==0x1234);
            check((draw.paint->uv==std::array<unsigned,4>{32,32,163*64+32,16*64+32}));
            check(c.budget==original.budget && c.pc==original.pc);
            check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
        }
    }
    check(save_empty_uploads==1);
    if (argc==4) {
        struct Row {unsigned widget,sprite,texture,u,v,width,height,tex_w,tex_h;};
        constexpr Row panels[]{
            {0x417fc0,0x411a98,60,208,21,48,18,8,7},
            {0x417d80,0x411aac,60,185,0,71,21,8,7},
            {0x435ae0,0x411aac,60,185,0,71,21,8,7},
            {0x418440,0x4119e4,57,26,8,47,14,7,7},
            {0x42c990,0x4119e4,57,26,8,47,14,7,7},
        };
        for (const auto &row:panels) {
            check(ld32(row.widget)==row.sprite && ld32(row.widget+8)==0 && ld32(row.widget+12)==0);
            for (unsigned opacity:{128u,64u}) {
                ++cases;
                auto c=prepare(row.widget,0,opacity);
                const auto slot=0xadeae0+row.texture*320;
                const auto tex0=0x2000050000000000ull|(std::uint64_t(row.tex_w)<<26)|(std::uint64_t(row.tex_h)<<30);
                st64(slot+32,tex0);
                std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail(original);
                std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
                std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
                caption_aot::native(c);
                check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
                const auto &draw=draws[0];
                check(draw.count==2 && draw.texture.image.object==slot && !draw.paint->bounds);
                check(draw.paint->texture.image.object==(0xca13000000000000ull|row.sprite));
                check(draw.paint->uv==std::array<unsigned,4>{32,32,row.width*64+32,row.height*64+32});
                check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
                check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
                check(draw.vertices[0].u==row.u*16+8 && draw.vertices[0].v==row.v*16+8);
                check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[0].rgba>>24==opacity);
                check(c.budget==original.budget && c.pc==original.pc);
                check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
            }
        }
        check(panel_uploads==3);
    }
    for(unsigned i=0;i<at1::map_captions::widgets.size();++i) {
        ++cases;
        const auto &widget=at1::map_captions::widgets[i];
        const auto index=i==0?27u:i==5?2u:24u;
        auto c=prepare_map(widget,index);
        std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail(original);
        std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
        std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
        caption_aot::native(c);
        check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
        const auto &draw=draws[0];
        const auto row=at1::map_captions::caption(widget,index);
        check((draw.paint->uv==std::array<unsigned,4>{32,32,row.width*64+32,row.height*64+32}));
        check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[0].rgba>>24==95);
        check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
        check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
        check(c.budget==original.budget && c.pc==original.pc);
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
    }
    check(map_uploads==3);
    for(const auto path:{ResultPath::names,ResultPath::settled,ResultPath::animated,ResultPath::stretched}) {
        const bool stretched=path==ResultPath::stretched,name=path==ResultPath::names;
        for(unsigned i=0;i<(name?8u:1u);++i) {
            ++cases;
            auto c=prepare_result(path,i);
            std::memcpy(before.data(),g_ram,kRamSize);auto original=c;
            (stretched?caption_aot::retail_stretched:caption_aot::retail)(original);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
            (stretched?caption_aot::native_stretched:caption_aot::native)(c);
            check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
            const auto &draw=draws[0];
            check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
            check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
            check(draw.vertices[0].rgba==std::uint32_t(words[4]) && c.budget==original.budget && c.pc==original.pc);
            const auto slot=name?at1::result_captions::name_slots[i]:at1::result_captions::recovery_slot;
            const std::array<unsigned,4> expected_uv{32,32,slot.width*64+(stretched?0u:32u),
                                                         slot.height*64+(stretched?0u:32u)};
            check(draw.paint->uv==expected_uv);
            check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
        }
    }
    check(result_uploads==9);
    auto foreign_name=prepare_result(ResultPath::names,0,true);caption_aot::native(foreign_name);
    check(draws.size()==1 && !draws[0].paint);
    auto foreign_animation=prepare_result(ResultPath::stretched,0,true);caption_aot::native_stretched(foreign_animation);
    check(draws.size()==1 && !draws[0].paint);
    const unsigned owner_call=ld32(0x322ef0);
    st32(0x322ef0,owner_call^1u);
    auto changed_call=prepare_result(ResultPath::names,0);caption_aot::native(changed_call);
    check(draws.size()==1 && !draws[0].paint);
    st32(0x322ef0,owner_call);
    auto restored_call=prepare_result(ResultPath::names,0);caption_aot::native(restored_call);
    check(draws.size()==1 && draws[0].paint && result_uploads==9);
    constexpr std::array charge_owners{
        std::pair{0x4a7f98u,0x307a28u},std::pair{0x4a7ff8u,0x307a40u},std::pair{0x4a80e8u,0x307b28u}
    };
    for (const auto &[widget,caller]:charge_owners) for (const unsigned scale:{16u,22u}) {
        auto c=prepare_charge(widget,caller,scale);
        std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail_stretched(original);
        std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
        std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
        caption_aot::native_stretched(c);
        check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
        const auto &draw=draws[0];
        check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
        check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
        check(draw.vertices[0].rgba==std::uint32_t(words[4]) && c.budget==original.budget && c.pc==original.pc);
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
        ++cases;
    }
    check(charge_uploads==3);
    auto wrong_charge=prepare_charge(0x4a80e8,0x307a28,16);caption_aot::native_stretched(wrong_charge);
    check(draws.size()==1 && !draws[0].paint);
    for(unsigned bad:{1u,2u,3u}) {
        ++cases;auto c=prepare(0x4a39a8,0,128,bad);caption_aot::native(c);
        check(draws.size()==1 && !draws[0].canvas);
    }
    const auto retained=canvases.front();std::memset(g_spr,0,kScratchpadSize);st32(0x4a39a8,0);
    check(retained.rgba==canvases.front().rgba && retained.source_paint==canvases.front().source_paint);
    auto invalid=retained;invalid.source_paint->x1=invalid.source_paint->x0;check(!at1::native_ui::valid(invalid));
    invalid=retained;invalid.source_paint->opacity=129;check(!at1::native_ui::valid(invalid));
    std::printf("NATIVE_CAPTION_SOURCE PASS cases=%u checks=%u native_source=retail_oracle scratch_writes=0 font_pixels=controlled_fixture\n",cases,checks);
}catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
