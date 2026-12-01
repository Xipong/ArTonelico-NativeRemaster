// Authenticated original retail writer is the geometry/accounting oracle.
// A synthetic embedded font is a controlled asset boundary, not a visual gate.
#include "at1_widescreen.hpp"
#include "at1_system_menu.hpp"
#include "at1_text_overlay.hpp"
#include "at1_ui_screen.hpp"
#include "at1_texture_labels.hpp"
#include "at1_map_captions.hpp"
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
bool g_watch_on{};std::uint32_t g_watch_base{},g_watch_end{};
std::uint64_t frame_count(){return 42;}
bool preempt(Cpu&){throw std::runtime_error("unexpected caption timeslice");}
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected caption division breakpoint");}
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("unexpected watch");}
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
}
int main(int argc,char **argv)try {
    check(argc==3);std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    std::memcpy(g_ram+0x100000,elf.data()+4096,elf.size()-4096);
    source_memory_revision::replace_ram(g_ram);std::string error;
    check(at1_texture_labels::load_catalog(argv[2],at1_texture_label_binding,error));
    at1::hud_source::frame_provider=frame;screen_source::submit=capture;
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
        auto c=prepare(widget,10,128);c.budget=tight?64:100000;
        st32(owner-100,0x418170);st32(owner,widget);st32(owner+8,0);
        st32(owner+96,1);st32(owner+100,0x426c90);st32(owner+108,(20u<<16)|209u);
        st64(outer+2224,owner);st64(outer+2272,0x11e4e8);st64(outer+2288,owner);
        st64(outer+2304,0x11e430);st64(outer+2320,owner);st64(outer+2336,0x2bfb88);
        c.r[22].d[0]=1728*16;c.r[30].d[0]=1824*16;
        c.r[6].d[0]=(1728+130-84/2)*16;c.r[7].d[0]=(1824+19)*16;
        std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail(original);
        std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
        std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
        caption_aot::native(c);check(draws.size()==1 && draws[0].canvas);
        const auto &canvas=*draws[0].canvas;
        check(canvas.x==53 && canvas.y==19 && canvas.width==154 && canvas.height==32);
        check(canvas.source_paint && canvas.source_paint->x0==88*16 && canvas.source_paint->x1==172*16);
        check(at1_ui_screen::xyz(draws[0].vertices[0])==words[6] && at1_ui_screen::xyz(draws[0].vertices[1])==words[8]);
        check(c.budget==original.budget && (c.budget<0)==tight);
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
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
        check(draws.size()==1 && draws[0].canvas);
        const auto &draw=draws[0];const auto &canvas=*draw.canvas;
        const auto row=at1::map_captions::caption(widget,index);
        check(canvas.x==100+widget.x && canvas.y==100+widget.y && canvas.width==row.width && canvas.height==row.height);
        check(canvas.source_paint && canvas.source_paint->opacity==95);
        check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
        check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
        check(c.budget==original.budget && c.pc==original.pc);
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
    }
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
