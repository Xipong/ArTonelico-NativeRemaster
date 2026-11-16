#include "../native/at1_texture_labels.cpp"
#include <cassert>
#include <iostream>
namespace labels=ps2::at1_texture_labels;
bool font(char32_t c, at1::native_ui::Glyph &g) {
 g={};g.advance=c==U'b'?12:6;
 if(c==U'!')return false;
 // Narrow full-height ink: 1 output column at em14, easy to read positions.
 for(int y=0;y<24;++y)g.alpha4[y*12]=0x0f;
 return true;
}
int main(){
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
