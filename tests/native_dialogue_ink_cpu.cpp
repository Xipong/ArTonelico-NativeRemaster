// Production dialogue painter with controlled guest RAM and font/output boundaries.
// No game, GDI or GPU is executed: this checks real canvas admission and RAM continuation.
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
constexpr labels::MenuCodepoint codec[]{{0x8341,U'ア'},{0x8343,U'イ'}};
unsigned submitted{};
ui::Canvas captured;
void check(bool ok,const char *why) { if(!ok) throw std::runtime_error(why); }
bool submit(const ui::Canvas &canvas) {
    check(ui::valid(canvas),"invalid submitted dialogue");
    ++submitted;captured=canvas;return true;
}
bool refuse(const ui::Canvas &canvas) {
    check(ui::valid(canvas),"invalid rejected dialogue");
    ++submitted;return false;
}
bool submit_allocation_refusal(const ui::Canvas &canvas) {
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
bool allocation_refusal(char32_t,ui::LabelGlyph &) { throw std::bad_alloc(); }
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
    st32(frame+16,(1728+x)*16);st32(frame+20,(1824+y)*16);st32(frame+36,source+index*2);
    check(labels::dialogue_glyph(leaf) && leaf.pc==0x13214c &&
          ld32(frame+labels::dialogue_count)==index+1,"admitted glyph did not retire into the journal");
}
}
int main(int argc,char **argv) { try {
    check(argc==2,"one scenario required");
    const std::string_view scenario=argv[1];
    ui::install(submit,nullptr);labels::label_font=glyph;
    auto cpu=prepare();
    if(scenario=="wide" || scenario=="tall" || scenario=="full-source") {
        unsigned x=590,y=0;
        if(scenario=="tall") { x=0;y=300; }
        if(scenario=="full-source") { x=618;y=426; }
        check(labels::begin_dialogue(cpu,codec),"font-ready dialogue not admitted");
        record(0,0,0);record(1,x,y);
        check(labels::finish_dialogue(cpu,false,codec)==2,"dialogue lost its finish continuation");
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
            check(labels::finish_dialogue(cpu,false,codec)==2,"fine glyph was not submitted");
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
    } else if(scenario=="saved-continuation") {
        check(labels::begin_dialogue(cpu,codec),"font-ready dialogue not admitted");
        record(0,0,0);
        const std::vector<std::uint8_t> saved(g_ram+frame,g_ram+frame+2240);
        record(1,30,0);
        check(labels::finish_dialogue(cpu,false,codec)==2 && submitted==1,
              "first admitted dialogue did not finish");
        const auto first=captured;
        // JP 4:3 machine states can restore an arbitrary AOT budget boundary.
        // Only the RAM journal survives; no host draw lease may be required.
        std::copy(saved.begin(),saved.end(),g_ram+frame);
        record(1,30,0);
        st32(ctx+48,4);
        check(labels::finish_dialogue(cpu,false,codec)==1 && submitted==1,
              "dialogue lost its original pending chrome flush");
        st32(ctx+48,0);
        check(labels::finish_dialogue(cpu,true,codec)==2 && submitted==2 &&
              captured.x==first.x && captured.y==first.y && captured.width==first.width &&
              captured.height==first.height && captured.rgba==first.rgba,
              "restored dialogue journal lost its glyphs, placement or continuation");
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
        check(labels::finish_dialogue(cpu,false,codec)==3 && submitted==expected_submissions &&
              ld8(text+19)==64 && ld16(text+20)==3 && cpu.r[4].w[0]==source,
              "rejected full-size canvas failed to restore the original writer's inputs");
        check(!labels::begin_dialogue(cpu,codec) && ld32(frame+labels::dialogue_mark)==0 &&
              !labels::finish_dialogue(cpu,false,codec) && submitted==expected_submissions,
              "replay did not bypass native capture exactly once");
    } else throw std::runtime_error("unknown scenario");
    std::cout<<"native dialogue ink "<<scenario<<" PASS\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<"\n";return 1; } }
