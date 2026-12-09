#include "party_panels_fixture.hpp"
#include "at1_ui_screen.hpp"
#include "party_layout_capture.hpp"
void category_observe(unsigned address,std::uint64_t original,std::uint64_t projected){
 party_layout::observe(address, original, projected);
}
static unsigned quad_packet;
void observe_quad_vertex(unsigned index, std::uint64_t original, std::uint64_t projected) {
 category_observe(quad_packet+64+index*32, original, projected);
}
void observe_quad(Cpu &c) {
 quad_packet = c.r[18].w[0];
 screen_source::Draw draw;
 draw.count = 4;
 for (unsigned i=0; i<draw.count; ++i)
  at1_ui_screen::vertex(draw.vertices[i],ld64(quad_packet+64+i*32),0,0);
 at1_widescreen::session().screen_draw(c,c.r[16].w[0],4,draw);
}
// PRODUCERS
std::vector<std::uint64_t> render(unsigned record,unsigned mode,bool scoped=true){
 at1_widescreen::session().begin_category_capture();
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,params=0x1c10000,sp=0x1d00000;
 st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,16384);std::memset(g_ram+params,0,64);
 st32(0xa7a78c,0);st32(0xa7a778,0x3f800000);st32(0xa7a780,0);st32(0xa7a79c,0);st32(0xa7a794,0);
 unsigned d=0x421260+record*48,type=ld16(d+12),ret=0;
 Cpu c{};c.budget=1000000;c.r[4].w[0]=ctx;c.r[21].w[0]=d;c.r[29].w[0]=sp;
 if(type==11){
  st32(params,ld32(d));st32(params+4,(1728+20)*16);st32(params+8,(1824+30)*16);st32(params+12,42*16);st32(params+16,46*16);st8(params+35,mode);
  c.r[5].w[0]=params;ret=scoped?0x11715c:0x117158;c.r[31].w[0]=ret;frame(c,0);
 } else if(type==25){
  st32(params,(1728+20)*16);st32(params+4,(1824+30)*16);st32(params+8,ld32(d+16)*16);st32(params+24,ld32(d));st32(params+28,5);
  c.r[5].w[0]=params;ret=scoped?0x117e68:0x117e64;c.r[31].w[0]=ret;strip(c,0);
 } else if(type==0){
  c.r[5].w[0]=ld32(d);c.r[6].w[0]=ld16(d+8);c.r[7].w[0]=(1728+20)*16;c.r[8].w[0]=(1824+30)*16;
  ret=scoped?0x118b90:0x118b8c;c.r[31].w[0]=ret;sprite_wrapper(c,0);
 } else {
  check(type==3,"unexpected descriptor type");
  st32(0xa7a78c,mode==2?0x3f800000:0); // rotation flag, source affine helpers below
  st32(0xa7a778,mode==2?0:0x3f800000);st32(0xa7a780,mode==2?0x3f800000:0);
  st32(0xa7a79c,0);st32(0xa7a794,0);
  st32(sp,0x1147c8);st32(sp+32,scoped?0x1167ec:0x1167e8);
  c.r[5].w[0]=ld32(d);c.r[6].w[0]=230;c.r[7].w[0]=14;c.r[8].w[0]=100;c.r[9].w[0]=100+(mode==1);
  ret=0x11477c;c.r[31].w[0]=ret;arrow(c,0);
 }
 check(c.pc==ret&&c.r[29].w[0]==sp,"original producer ABI");
 auto size=ld32(ctx)-buffer;check(size&&size<16384,"packet bounds");
 std::vector<std::uint64_t> result(size/8);party_layout::read(result,buffer,size,record,mode);return result;
}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
 check(elf.size()==9974324,"retail size");std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
 struct Case{unsigned record,mode;std::vector<std::uint64_t> original;};std::vector<Case> cases;
 for(unsigned r=0;r<35;++r){const auto type=ld16(0x421260+r*48+12);for(unsigned m=0;m<(type==11?2u:type==3?3u:1u);++m)cases.push_back({r,m,render(r,m)});}
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());check(p.begin_frame(1),"begin");
 for(const auto&test:cases){
  const auto &old=test.original;auto now=render(test.record,test.mode);check(now.size()==old.size(),"packet size");unsigned changes=0;
  const auto type=ld16(0x421260+test.record*48+12);
  if(type==25) {
   const auto width=ld32(0x421260+test.record*48+16)*16;
   check(p.consume_category_row((1728+20)*16,(1824+30)*16,width),"actual category witness");
   check(!p.consume_category_row((1728+20)*16,(1824+30)*16,width),"duplicate category witness");
  }
  for(unsigned i=0;i<old.size();++i)if(now[i]!=old[i]){auto want=(old[i]&~65535ull)|((3*(old[i]&65535)+32768)/4);if(now[i]!=want){std::cerr<<"record="<<test.record<<" mode="<<test.mode<<" word="<<i<<" old="<<old[i]<<" new="<<now[i]<<" want="<<want<<'\n';throw std::runtime_error("non-X packet mutation");}++changes;}
  auto expected=type==11?(test.mode?18u:32u):type==25?6u:type==3&&test.mode?4u:2u;
  if(changes!=expected){std::cerr<<"record "<<test.record<<" mode "<<test.mode<<" changes "<<changes<<" expected "<<expected<<'\n';throw std::runtime_error("incomplete category transform");}
  check(render(test.record,test.mode,false)==old,"unrelated caller changed");
 }
 render(3,0);check(!p.consume_category_row((1728+21)*16,(1824+30)*16,42*16),"wrong row witness");
 check(!p.consume_category_row((1728+20)*16,(1824+30)*16,42*16),"reused rejected witness");
 render(3,0);render(22,0);check(!p.consume_category_row((1728+20)*16,(1824+30)*16,42*16),"overlap reused earlier witness");
 render(3,0);Cpu extra{};extra.r[29].w[0]=0x1d20000;
 st32(0x1d20000+104,0x421260+3*48);st32(0x1d20000+136,0x117e68);
 const auto x=(1728+20)*16,y=(1824+30)*16,left=ld16(0x413318+10)*16;
 p.category_panel_xyz(extra,0x413318,(std::uint64_t(y)<<16)|x);
 p.category_panel_xyz(extra,0x413318,(std::uint64_t(y+46*16)<<16)|(x+left));
 check(!p.consume_category_row(x,y,42*16),"duplicate pair accepted as last two");
 p.begin_category_capture();Cpu missing{};p.panel_xyz(missing,0x413318,0);
 check(!p.consume_category_row((1728+20)*16,(1824+30)*16,42*16),"legacy producer witness");
 render(3,0);p.finish_frame(1);
 check(!p.consume_category_row((1728+20)*16,(1824+30)*16,42*16),"sealed witness");for(const auto&t:cases)check(render(t.record,t.mode)==t.original,"inactive transform");
 check(p.begin_frame(2),"second frame");p.movie_packet();for(const auto&t:cases)check(render(t.record,t.mode)==t.original,"movie transform");
 std::cout<<"PASS: all35 category descriptors, both ninepatch paths, sprite/quad/rotated arrow, full packet preservation and caller guards\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
