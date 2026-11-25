// Production dialogue painter with controlled guest RAM and font/output boundaries.
// No game, GDI or GPU is substituted: this checks the real canvas admission.
#include "../upstream/runtime/runtime/src/at1_ui_text.cpp"
#include <iostream>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("memory watch"); }
void watch_span(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("memory watch"); }
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("MMIO ld8"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("MMIO ld16"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("MMIO ld32"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("MMIO ld64"); }
void slow_st8(std::uint32_t,std::uint8_t) { throw std::runtime_error("MMIO st8"); }
void slow_st16(std::uint32_t,std::uint16_t) { throw std::runtime_error("MMIO st16"); }
void slow_st32(std::uint32_t,std::uint32_t) { throw std::runtime_error("MMIO st32"); }
void slow_st64(std::uint32_t,std::uint64_t) { throw std::runtime_error("MMIO st64"); }
namespace at1_text {
char32_t translated_glyph_scalar(std::uint16_t) { return 0; }
bool owns_dialogue_layout(std::uint32_t,std::uint32_t) { return false; }
}
}

using namespace ps2;
namespace labels=ps2::at1_ui_text;
namespace ui=at1::native_ui;
namespace {
constexpr unsigned frame=0x1700000,slot=0xc3fb98,text=slot+64,ctx=0x1720000,source=slot+244;
constexpr labels::MenuCodepoint codec[]{{0x8341,U'ア'}};
unsigned submitted{};
ui::Canvas captured;
void check(bool ok,const char *why) { if(!ok) throw std::runtime_error(why); }
bool submit(const ui::Canvas &canvas) {
    check(ui::valid(canvas),"invalid submitted dialogue");
    ++submitted;captured=canvas;return true;
}
bool glyph(char32_t,ui::LabelGlyph &out) {
    auto tile=std::make_shared<ui::HighGlyph>();tile->fill(255);
    out={tile,ui::high_ink_bounds(*tile),96,96};return true;
}
void record(unsigned index,unsigned x,unsigned y) {
    const auto entry=frame+64+index*10;
    st16(entry,65535);st16(entry+2,0x80ff);
    st16(entry+4,(1728+x)*16);st16(entry+6,(1824+y)*16);st16(entry+8,0x8341);
}
}
int main(int argc,char **argv) { try {
    check(argc==2,"one scenario required");
    const std::string_view scenario=argv[1];
    ui::install(submit,nullptr);labels::label_font=glyph;
    st16(text+22,352);st16(text+24,352);
    if(scenario=="wide" || scenario=="tall" || scenario=="full-source") {
        unsigned x=590,y=0;
        if(scenario=="tall") { x=0;y=300; }
        if(scenario=="full-source") { x=618;y=426; }
        record(0,0,0);record(1,x,y);st32(frame+labels::dialogue_count,2);
        check(labels::paint_dialogue(frame,text,codec),"visible dialogue refused the source canvas extent");
        check(submitted==1 && captured.x==0 && captured.y==0 &&
              captured.width==x+22 && captured.height==y+22 && captured.raster_scale==4,
              "dialogue origin/extent/density changed");
        const auto stride=captured.width*4;
        check(captured.rgba.front()==0x80ffffff && captured.rgba.back()==0x80ffffff &&
              captured.rgba[(y*4)*stride+x*4]==0x80ffffff,
              "dialogue ink cropped or moved at the canvas edge");
    } else throw std::runtime_error("unknown scenario");
    std::cout<<"native dialogue ink "<<scenario<<" PASS\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<"\n";return 1; } }
