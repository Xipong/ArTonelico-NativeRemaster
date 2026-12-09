#include "shop_list_setup.hpp"

constexpr unsigned Q=O+73360,N=Q+48;
void quantity_setup(unsigned phase,unsigned count=5){
 birth(3);st16(O,phase);st16(O+2,phase);st16(O+1044,119);
 st16(Q+4,200);st16(Q+6,160);st8(Q+40,128);st8(Q+41,128);
 st32(Q+84,0x30000|9);st32(N,61);st32(N+4,count);st32(N+8,1);st32(N+12,9);st32(N+16,1);st32(N+20,0);st16(Q+80,count);st32(Q+76,25);
 co.frame_boundary(ram());
}
void quantity_show(bool ok=true,bool aspect=true){
 Cpu c{};c.budget=1000000;c.r[5].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd50;co.menu_keyboard_observe(c,0x2dbba8,ram());
 c.r[4].w[0]=0xade9c0;c.r[5].w[0]=Q;c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=O-80;c.r[31].w[0]=0x2dbce0;
 quantity_draw(c,0,0);check(c.pc==0x2dbce0,"original quantity drawing return");
 c.r[17].w[0]=0xade9c0;c.r[29].w[0]=O-80;st32(O-64,0x13cd50);co.menu_keyboard_observe(c,0x2dbd68,ram());
 shop_wide::marker();++tick;co.on_frame_submitted(ram(),tick,aspect);check(shop_wide::acknowledge(tick,ok,aspect),"quantity ACK");co.frame_boundary(ram());
}
void quantity_run(unsigned phase){
 g_cpu.r[4].w[0]=O;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-48;g_cpu.r[31].w[0]=0x13cd18;g_cpu.budget=100000;
 (phase==6?buy_qty:sell_qty)(g_cpu,0,0);check(g_cpu.pc==0x13cd18,"original quantity consumer return");
}
void quantity_click(bool inc){check(transport.click(tick,((inc?290:216)*65536+639)/640,(185*65536+447)/448,false).owned,"quantity surface missing");}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(shop::retail_sha256),"cold boot");
 for(unsigned phase:{6u,13u}){quantity_setup(phase);quantity_show();check(transport.click(tick,20000,20000,true).owned,"quantity right-click surface");quantity_run(phase);check(ld16(O)==(phase==6?3:10),"original quantity cancellation phase");check(ld32(N+4)==5&&!ld32(0xadea30),"cancel changed quantity/global pad");}
 for(int fault=0;fault<5;++fault){quantity_setup(6);quantity_show();transport.click(tick,20000,20000,true);
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)tick+=3;if(fault==2)st32(Q+76,99);if(fault==3)transport.publish_environment({true,true,false,2});if(fault==4)st32(N,ld32(N)&~16u);
  quantity_run(6);check(ld16(O)==6&&ld32(N+4)==5,"stale quantity cancel accepted");}
 for(unsigned phase:{6u,13u})for(unsigned count:{1u,5u,9u})for(bool inc:{false,true}){
  quantity_setup(phase,count);quantity_show();quantity_click(inc);quantity_run(phase);
  const unsigned expected=inc?std::min(9u,count+1):std::max(1u,count-1);
  check(ld32(N+4)==expected&&ld16(Q+80)==expected&&ld16(O)==phase,"original quantity arrow/clamp/cache");
  check(!ld32(0xadea30)&&!ld32(0xadea28),"mouse rewrote global pad");quantity_run(phase);check(ld32(N+4)==expected,"quantity command replay");
 }
 for(unsigned phase:{6u,13u})for(int delta:{-1,1}){
  quantity_setup(phase);quantity_show();transport.wheel(tick,(250*65536+639)/640,(185*65536+447)/448,delta);quantity_click(true);
  quantity_run(phase);const unsigned expected=delta>0?6:4;check(ld32(N+4)==expected&&ld16(O)==phase,"wheel numeric original direction");quantity_run(phase);check(ld32(N+4)==expected,"wheel or queued click replay");
 }
 for(int fault=0;fault<13;++fault){
  quantity_setup(6);quantity_show(fault!=0,fault!=1);
  transport.click(tick,(290*65536+639)/640,(185*65536+447)/448,false);
  if(fault==2)st32(Q+76,26);if(fault==3)st16(O+1044,120);if(fault==4)st32(N+12,8);
  if(fault==5)st16(O,13);if(fault==6)st8(Q+40,64);if(fault==7)tick+=3;
  if(fault==8)transport.publish_environment({true,false,false,1});
  if(fault==9)transport.publish_environment({true,true,false,2});
  if(fault==10)transport.publish_environment({true,true,true,2});
  if(fault==11)st32(0xadea30,0x4000);
  if(fault==12){Cpu c{};c.r[4].w[0]=0x1600000;c.r[29].w[0]=O-1024;co.menu_keyboard_observe(c,0x13cc38,ram());}
  quantity_run(6);check(ld32(N+4)==5,"stale quantity mutated");
  if(fault==11)check(ld16(O)==3&&ld32(0xadea30)==0x4000,"native cancel lost priority");
  if(fault==12){Cpu c{};c.r[16].w[0]=0x1600000;c.r[29].w[0]=O-1072;co.menu_keyboard_observe(c,0x13cd68,ram());}
 }
 quantity_setup(6);quantity_show();quantity_click(true);quantity_show();quantity_run(6);check(ld32(N+4)==6,"repeated identical ACK dropped quantity command");
 quantity_setup(6);quantity_show();quantity_click(true);auto before=std::vector<unsigned char>(g_ram+0xd26fb0,g_ram+0xd26fb0+1698);quantity_run(6);check(std::equal(before.begin(),before.end(),g_ram+0xd26fb0),"quantity adjustment transacted inventory");
 for(float scale:{.75f,5.f/6.f,4.f/7.f})for(unsigned phase:{6u,13u})for(bool inc:{false,true}) {
  quantity_setup(phase);shop_wide::select(scale);quantity_show();shop_wide::click(inc?290:216,185);quantity_run(phase);
  check(ld32(N+4)==(inc?6u:4u) && ld16(O)==phase,"wide displayed quantity arrow changed wrong value");
 }
 quantity_setup(6);shop_wide::select(.75f);quantity_show();const auto retained=shop_wide::shown;
 for(unsigned i=0;i<5;++i)quantity_show(false);
 check(transport.image_current(retained),"failed quantity Present replaced retained image");
 shop_wide::click(290,185);quantity_run(6);check(ld32(N+4)==6,"retained quantity action expired with source registry");
 for(unsigned fault=1;fault<=4;++fault) {
  quantity_setup(6);shop_wide::select(.75f);shop_wide::fault=fault;quantity_show();shop_wide::click(290,185);quantity_run(6);
  check(ld32(N+4)==5,"incomplete or mismatched quantity image admitted input");
 }
 quantity_setup(6);shop_wide::fault=5;quantity_show();shop_wide::click(290,185);quantity_run(6);
 check(ld32(N+4)==5,"classic bare quantity ACK admitted input without displayed geometry");
 quantity_setup(6);shop_wide::select(.75f);quantity_show();transport.publish_environment({true,true,true,2});
 shop_wide::click(290,185);quantity_run(6);check(ld32(N+4)==5,"old quantity image survived viewport turnover");
 quantity_setup(6);shop_wide::select(.75f);quantity_show();st32(Q+76,26);
 shop_wide::click(290,185);quantity_run(6);check(ld32(N+4)==5,"retained quantity image bypassed current price binding");
 std::cout<<"Shop quantity production draw/ACK/original arrow consumer PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
