#include "../../native/at1_texture_labels.cpp"
#include <cassert>
#include <iostream>
#include <source_location>
#include <string_view>
#include <cstdio>
#include <string>
#include "at1_caption_geometry.hpp"
namespace labels=ps2::at1_texture_labels;
bool font(char32_t c, at1::native_ui::Glyph &g) {
 g={};g.advance=c==U'b'?12:6;
 if(c==U'!')return false;
 // Narrow full-height ink: 1 output column at em14, easy to read positions.
 for(int y=0;y<24;++y)g.alpha4[y*12]=0x0f;
 return true;
}
void fractional_pen(){
 labels::Label l{};l.preferred=l.minimum=14;l.width=80;l.height=20;l.fill=0x80ffffff;
 l.text=std::u32string(20,U'a');
 at1::native_ui::Canvas out;
 assert(labels::layout(l,font,24,out));
 for(unsigned i=0;i<20;++i){
   int expected=int((i*84+12)/24);
   assert(out.rgba[10*80+expected]);
 }
 // Row width is 68, not 77 from rounding all 19 steps to 4.
 int right=-1;for(int x=0;x<80;++x)if(out.rgba[10*80+x])right=x;
 assert(right==67);
 l.width=68;assert(labels::layout(l,font,24,out));
 // Same lines use identical anchors and reset fractional remainder.
 l.width=80;l.height=32;l.text=std::u32string(20,U'a')+U"\n"+std::u32string(20,U'a');
 assert(labels::layout(l,font,24,out));
 for(int x=0;x<80;++x)assert(out.rgba[3*80+x]==out.rgba[17*80+x]);
 // Existing align modes continue to align actual ink, not advance width.
 l.height=20;l.text=std::u32string(20,U'a');
 for(int align=0;align<3;++align){l.align=align;assert(labels::layout(l,font,24,out));
 int left=80,right=-1;for(int x=0;x<80;++x)if(out.rgba[10*80+x]){left=std::min(left,x);right=x;}
 assert(left==(align==0?0:align==1?6:12));assert(right-left==67);}
 // Exact integer advances remain unchanged; letter spacing stays in pixels.
 l.align=0;l.text=std::u32string(8,U'b');l.spacing=1;
 assert(labels::layout(l,font,24,out));
 for(int i=0;i<8;++i)assert(out.rgba[10*80+i*8]);
 l.text=std::u32string(10,U'a');l.spacing=-1;
 assert(labels::layout(l,font,24,out));
 for(int i=0;i<10;++i)assert(out.rgba[10*80+(i*60+12)/24]);
 // Nonpositive steps still refuse rather than reversing the pen.
 l.spacing=-4;assert(!labels::layout(l,font,24,out));l.spacing=0;
 auto saved=out.rgba;l.text=U"!";assert(!labels::layout(l,font,24,out));assert(saved==out.rgba);
 std::cout<<"PASS caption fractional pen, fit, line reset, alignment, atomic fallback\n";
}

void trace_geometry(){
    using namespace at1::caption_geometry;
    auto *f=std::tmpfile();assert(f);Trace trace;
    Record r{Source::battle_name,Result::packet_mismatch,0x4a2da8,0x49d970,0,64,18,
        1600,320,2624,608,2480,320,3248,608,1600,320};
    assert(trace.write(f,r));
    // Moving this same caption must not consume the bounded capture budget.
    for(int i=0;i<1000;++i){r.actual_x0++;assert(!trace.write(f,r));}
    r.result=Result::prepared;assert(trace.write(f,r));
    for(unsigned i=2;i<Trace::capacity;++i){r.sprite=i;assert(trace.write(f,r));}
    r.sprite=0xdead;assert(!trace.write(f,r));assert(trace.count==128);
    std::rewind(f);std::string text;char b[1024];while(auto n=std::fread(b,1,sizeof b,f))text.append(b,n);
    assert(text.find("source=battle-name result=packet-mismatch")!=std::string::npos);
    assert(text.find("expected16=1600,320,2624,608 actual16=2480,320,3248,608")!=std::string::npos);
    assert(text.find("scale=0.750000,1.000000")!=std::string::npos);
    unsigned lines=0;for(char c:text)lines+=c=='\n';assert(lines==128);std::fclose(f);
    Trace empty;assert(!empty.write(nullptr,r)&&empty.count==0);
    std::cout<<"PASS caption trace provenance, transform ratio, animation dedup, bounded output\n";
}

namespace {
unsigned checks=0;
void check(bool value,std::source_location at=std::source_location::current()) {
    ++checks;
    if(!value)throw std::runtime_error("source caption bounds at line "+std::to_string(at.line()));
}

}
void source_bounds() {
    using ps2::at1_texture_labels::source_bounds;
    for(int x:{(1728+519)*16,(1728+523)*16,(1728+530)*16})
    for(int width:{26,28,64})for(int height:{14,18}) {
        const int y=(1824+350)*16;
        ps2::screen_source::Draw draw;draw.count=2;
        draw.vertices[0].x=x;draw.vertices[0].y=y;
        draw.vertices[1].x=x+width*16;draw.vertices[1].y=y+height*16;
        check(source_bounds(draw,x,y,width,height));
        for(unsigned endpoint=0;endpoint<2;++endpoint)for(bool horizontal:{false,true}) {
            auto changed=draw;
            if(horizontal)++changed.vertices[endpoint].x;else ++changed.vertices[endpoint].y;
            check(!source_bounds(changed,x,y,width,height));
        }
        check(!source_bounds(draw,x,y,0,height));check(!source_bounds(draw,x,y,width,-1));
        check(!source_bounds(draw,x,y,width+1,height));check(!source_bounds(draw,-1,y,width,height));
        check(!source_bounds(draw,65536,y,width,height));
    }
    std::cout<<"PASS completed caption source coordinates are exact; "<<checks<<" checks; NO RETAIL OR GPU\n";

}

int main(int argc, char **argv) try {
    if (argc != 2) throw std::runtime_error("expected pen, geometry or bounds");
    const std::string_view mode = argv[1];
    if (mode == "pen") fractional_pen();
    else if (mode == "geometry") trace_geometry();
    else if (mode == "bounds") source_bounds();
    else throw std::runtime_error("unknown caption fixture");
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
