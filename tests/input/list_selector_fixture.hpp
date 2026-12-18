#pragma once

// Items and Recipe share the list at 142338. The caller supplies its
// owner layout, bridge namespace and the return address above 31adf4.
constexpr unsigned F=R+0x28000;
rp::Bridge bridge(rp::retail_sha256);
rp::Snapshot snapshot;
auto ram() {return std::span<const std::uint8_t>(g_ram,kRamSize);}
void draw_native(Cpu&,unsigned,unsigned);
void setter_native(Cpu&,unsigned,unsigned);
void mapping_native(Cpu&,unsigned,unsigned);
void input_native(Cpu&,unsigned,unsigned);
void accept_native(Cpu&,unsigned,unsigned);
void ingredient_native(Cpu&,unsigned,unsigned);
void stage_native(Cpu&,unsigned,unsigned);
void type_native(Cpu&,unsigned,unsigned);
extern int mapped_rows,validity_gate;
extern std::vector<int> stages;
void seed_list(int mode,int count,int scroll) {
 unsigned t=mode==3?0x4207b0:0x41f070,stride=mode==3?4:5,hi=mode==3?46:56;
 st16(L,0x810);st16(L+2,4);st16(L+4,mode);st16(L+6,4);st16(L+21550,count);
 const unsigned descriptor=0x58f058+24*mode; // source mode table used by 142CA8
 st32(G,t);st32(G+12,10);st32(G+16,ld32(descriptor+16));st32(G+20,stride);st32(G+24,count);
 st32(G+28,4);st32(G+32,mode);st32(G+36,L+2304);st32(G+40,ld32(descriptor+8));st32(G+44,hi);
 st16(G+1082,count);st16(G+1084,1);st16(G+1088,scroll);st16(G+1090,std::min(10,count));
 st16(G+1092,scroll);st16(G+1094,0x700);st32(G+2144,scroll);
 st8(G+2185,1);st8(G+2212,128);st32(G+2228,(1728+34)*16);st32(G+2232,(1824+100)*16);
 for(int i=0;i<count;++i) {st16(L+20416+i*2,(i==scroll+1)?10:104);st16(L+21552+i*2,1);st8(SEL+i,3);}
 for(int i=0;i<10;++i) {st8(G+48+i,i==0?0:255);st16(t+(hi+i)*48+8,0);}
 st16(F+28810,104);st16(F+29984,0xffff);st16(F+29968,0);
}
void draw() {
 check(bridge.begin_draw(bridge.binding(),10,{0,0,640,448,1}),"begin draw");
 Cpu c{};c.budget=1000000;c.r[4].w[0]=0x100;c.r[5].w[0]=G;c.r[29].w[0]=SP;c.r[31].w[0]=0x14278c;
 // Surrounding original 142730->31adf4 stack chain, outside draw slice.
 st32(SP+16,0x31ae04);st32(SP+32,list_return);
 mapped_rows=0;draw_native(c,0,0);
 check(snapshot.visible==std::min(10,int(ld16(G+24)-ld16(G+1092))),"captured all visible row frames");
 check(mapped_rows==snapshot.visible,"original draw used scrolled customization ordinals");
 check(snapshot.rows[1].rect.left==27&&snapshot.rows[1].rect.top==142&&snapshot.rows[1].rect.right==300&&snapshot.rows[1].rect.bottom==162,"actual post-offset native273x20 row frame");
}
rp::Event event(rp::EventKind k,int row=1) {return {k,40.0,123.0+24*row,10,1};}
void setter(rp::Action a) {
 check(a.setter_pc==0x142f00&&a.widget==G,"real setter request");
 Cpu c{};c.budget=1000000;c.r[4].w[0]=G;c.r[5].w[0]=a.ordinal;c.r[29].w[0]=SP;c.r[31].w[0]=0x12345678;
 setter_native(c,0,0);check(c.pc==0x12345678,"original setter returned");
}
