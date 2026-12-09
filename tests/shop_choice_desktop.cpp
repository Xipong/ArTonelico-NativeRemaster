namespace dp=ps2::at1_desktop_pointer;
auto&co=dp::session();auto&transport=desktop_input::pointer_bridge();
constexpr unsigned O=R,V=O+1048,S=V+28;
namespace ps2 {void dispatch(Cpu&c,unsigned,unsigned d){++dispatch_count;if(dispatch_mode==1){c.pc|=kUnwind;return;}if(dispatch_mode==2)++kernel::current()->wait_id;if(dispatch_mode==3){c.budget-=193;c.pc=c.r[31].w[0];return;}if(dispatch_mode==4)throw std::runtime_error("controlled partial confirmation");check(c.pc==0x11efbc,"only original selector movement");category_move_native(c,0,d);}}
#include "shop_pointer_presentation.hpp"

void cpu(){using namespace ps2::kernel;stopped=false;dispatch_mode=0;g_text_call=g_recipe_call=g_battle_call=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();g_threads.clear();Thread t;t.id=1;t.status=kRun;t.stack=O-0x10000;t.stack_size=0x40000;g_threads[1]=t;g_current=1;g_ee_thread=std::this_thread::get_id();g_cpu={};g_cpu.r[28].w[0]=0xa7ea70;g_cpu.cop0[12]=0x70010c01;g_cpu.budget=100000;}
void prepare(unsigned phase,int selected){
 shop_wide::classic();
 static bool born=false;
 if(born){Cpu c{};c.r[16].w[0]=O;c.r[29].w[0]=O-48;co.menu_keyboard_observe(c,0x13cd68,ram());c.r[16].w[0]=0x1700000;c.r[29].w[0]=O+73584+16;co.menu_keyboard_observe(c,0x13cd68,ram());c.r[29].w[0]=O;co.menu_keyboard_observe(c,0x2dd6c0,ram());}
 born=true;transport.publish_environment({true,true,false,1});co.frame_boundary(ram());fixture();std::memset(g_ram+O,0,73584);st32(0xadea30,0);st32(0xadea28,0);cpu();
 constexpr unsigned PARENT=0x1700000,SS=O+73584,PSTACK=SS+64;
 st16(PARENT,0);st32(PARENT+432,0x2e4bd4);st16(PARENT+2288,7);
 Cpu c{};c.r[4].w[0]=PARENT;c.r[29].w[0]=PSTACK;co.menu_keyboard_observe(c,0x13cc38,ram());
 c.r[16].w[0]=PARENT;c.r[4].w[0]=7;c.r[29].w[0]=SS;c.r[31].w[0]=0x2e4bfc;st32(SS+8,0x13cd18);co.menu_keyboard_observe(c,0x2dd488,ram());st32(SS-8,0x2e4bfc);
 constexpr unsigned init[]={0x2dbd78,0x2dbeb4,0x2dc058,0x2dc1b0,0x2dc290,0x2dc2bc,0x2dc5a8,0x2dc650,0x2dc810,0x2dc9f8,0x2dcc7c,0x2dcd3c,0x2dcd68,0x2dcf5c,0x2dd004,0x2dd1c4,0x2dd340};
 constexpr unsigned update[]={0x2dbe68,0x2dbfd0,0x2dc184,0x2dc1f0,0x2dc298,0x2dc534,0x2dc5e8,0x2dc770,0x2dc908,0x2dcc08,0x2dcc9c,0x2dcd44,0x2dcee8,0x2dcf9c,0x2dd124,0x2dd2bc,0x2dd460};
 for(unsigned i=0;i<17;++i){st32(O+32+i*4,init[i]);st32(O+432+i*4,update[i]);}
 st16(O,phase);st16(O+2,phase);st16(O+1038,7);st32(O+8,O);st32(O+12,0x2dbaf0);st32(O+16,0x2dbb7c);st32(O+20,0x2dbba0);st32(O+24,0x2dbba8);st32(O+28,17);
 st16(O+1044,119);st16(O+3312,0);st16(O+70750,16);st16(O+63376,119);st16(O+73360+80,5);st32(O+73360+76,25);
 st32(V,0x417c30);st32(V+4,400);st32(V+8,224);st32(V+12,2);st32(V+16,1);st32(V+20,0);st32(V+24,O+2128);st8(V+1070,128);st32(V+1076,0x3f800000);
 st16(S+1024,2);st16(S+1026,1);st16(S+1028,0);st16(S+1030,selected);st16(S+1036,0x2700);st8(S,3);st8(S+1,3);st16(O+2192,0);st16(O+2194,1);st16(O+2208,2);
 c.r[29].w[0]=O;co.menu_keyboard_observe(c,0x2dd4f8,ram());c.r[4].w[0]=O;c.r[29].w[0]=O;co.menu_keyboard_observe(c,0x13cc38,ram());st32(O+1032,1);co.frame_boundary(ram());check(co.owner()==dp::Owner::shop,"Shop confirmation owner");
}
void show(bool success=true,bool aspect=true){
 Cpu c{};c.budget=1000000;c.r[5].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd50;co.menu_keyboard_observe(c,0x2dbba8,ram());
 c.r[4].w[0]=0x100;c.r[5].w[0]=V;c.r[29].w[0]=O-80;c.r[31].w[0]=0x2dbd1c;confirm_draw(c,0,0);check(c.pc==0x2dbd1c,"original confirmation draw return");
 c.r[17].w[0]=0xade9c0;c.r[29].w[0]=O-80;st32(O-64,0x13cd50);co.menu_keyboard_observe(c,0x2dbd68,ram());
 shop_wide::marker();++tick;co.on_frame_submitted(ram(),tick,aspect);check(shop_wide::acknowledge(tick,success,aspect),"Shop confirm ACK");co.frame_boundary(ram());
}
void click(int target){check(transport.click(tick,(405*65536+639)/640,((229+25*target)*65536+447)/448,false).owned,"confirmation pointer missing");}
void update(unsigned phase){g_cpu.r[4].w[0]=O;g_cpu.r[29].w[0]=O-48;g_cpu.r[31].w[0]=0x13cd18;g_cpu.budget=10000;(phase==1?shop_root_input:phase==7?shop_buy_confirm:shop_sell_confirm)(g_cpu,0,0);check(g_cpu.pc==0x13cd18,"Shop confirm return");}

void root_cases(){
 for(unsigned phase:{1u,7u,14u})for(int selected=0;selected<2;++selected){
  prepare(phase,selected);show();check(transport.click(tick,20000,20000,true).owned,"choice cancel surface");update(phase);
  check(ld16(O)==(phase==1?16:phase==7?5:12),"original choice cancel phase");check(ld16(S+1030)==selected&&!ld32(0xadea30),"cancel changed focus or global pad");
 }
 for(int fault=0;fault<5;++fault){prepare(1,0);show();transport.click(tick,20000,20000,true);
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)tick+=3;if(fault==2)st32(O+2132,123);if(fault==3)transport.publish_environment({true,true,false,2});if(fault==4)st16(O,7);
  update(1);check(ld16(O)==(fault==4?7:1),"stale right-click accepted");}
 for(int fault=0;fault<5;++fault){prepare(1,0);show();transport.click(tick,20000,20000,true);
  g_cpu.r[4].w[0]=V;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-64;g_cpu.r[31].w[0]=0x2dbfe8;st32(O-56,0x13cd18);co.items_observe(g_cpu,0x2bec40,ram());
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(O+2132,123);if(fault==2)st16(S+1030,1);if(fault==3)tick+=3;if(fault==4)st32(0xadea30,0x2000);
  update(1);check(ld16(O)==(fault==4?2:1),"post-staged cancel stale/native priority");}
 // Disabled original confirm returns without changing phase and never reaches
 // the cancel read. It must still discard the already-staged right-click.
 prepare(1,0);show();transport.click(tick,20000,20000,true);
 g_cpu.r[4].w[0]=V;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-64;g_cpu.r[31].w[0]=0x2dbfe8;st32(O-56,0x13cd18);co.items_observe(g_cpu,0x2bec40,ram());
 st8(S,1);st32(0xadea30,0x2000);update(1);check(ld16(O)==1,"disabled native confirm phase");
 st32(0xadea30,0);st8(S,3);update(1);check(ld16(O)==1,"native confirm left stale cancel for next neutral callback");
 for(int selected=0;selected<2;++selected)for(int target=0;target<2;++target){
  prepare(1,selected);st16(O+1044,65535);st16(O+70750,0);st16(O+73360+80,0);show();click(target);update(1);
  check(ld16(O)==(target==0?2:9),"original Buy/Sell destination");check(ld32(O+4)&1,"root initializer pending");check(!ld32(0xadea30),"global pad unchanged");
 }
 for(int fault=0;fault<10;++fault){
  prepare(1,0);show(fault!=0,fault!=1);transport.click(tick,(405*65536+639)/640,(254*65536+447)/448,false);
  if(fault==2)transport.publish_environment({true,false,false,1});if(fault==3)tick+=3;if(fault==4)st16(O+2194,0);if(fault==5)st32(O+2132,123);
  if(fault==6)st8(V+1070,64);if(fault==7)st16(O,7);if(fault==8)st32(0xadea30,0x4000);if(fault==9)transport.publish_environment({true,true,true,2});
  update(1);check(ld16(O)==(fault==7?7:fault==8?16:1),"stale root click accepted");
 }
 for(int fault=0;fault<8;++fault){
  prepare(1,0);show();click(1);g_cpu.r[4].w[0]=V;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-64;g_cpu.r[31].w[0]=0x2dbfe8;st32(O-56,0x13cd18);co.items_observe(g_cpu,0x2bec40,ram());check(ld16(S+1030)==1,"root focused original setter");
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(O+2132,123);if(fault==2)st16(O+2194,0);if(fault==3)tick+=3;
  if(fault==4)st32(0xadea30,0x4000);if(fault==5)st16(O,7);if(fault==6)st16(S+1038,0x4000);if(fault==7)transport.publish_environment({true,true,false,2});
  update(1);check(ld16(O)==(fault==4?16:fault==5?7:1),"post-focus root stale accepted");
 }
 for(int selected=0;selected<2;++selected)for(int target=0;target<2;++target){
  prepare(1,selected);g_cpu.r[4].w[0]=V;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-64;g_cpu.r[31].w[0]=0x2dbfe8;st32(O-56,0x13cd18);
  const auto before=g_cpu;check(kernel::select_shop_confirmation(g_cpu,O,O,target),"root checked setter");auto expected=before;expected.budget=g_cpu.budget;check(!std::memcmp(&expected,&g_cpu,sizeof expected),"root setter CPU ABI");check(ld16(S+1030)==target,"root setter focus");
 }
 prepare(1,0);show();click(1);show();update(1);check(ld16(O)==9,"same ACK root queue");
 for(float scale:{.75f,5.f/6.f,4.f/7.f})for(int target=0;target<2;++target) {
  prepare(1,0);shop_wide::select(scale);show();shop_wide::click(405,229+25*target);update(1);
  check(ld16(O)==(target?9:2),"wide displayed Buy/Sell root selected wrong action");
 }
 prepare(1,0);shop_wide::select(.75f);show();const auto retained=shop_wide::shown;
 for(unsigned i=0;i<5;++i)show(false);
 check(transport.image_current(retained),"failed root Present replaced retained image");
 shop_wide::click(405,254);update(1);check(ld16(O)==9,"retained root action expired with source registry");
 for(unsigned fault=1;fault<=4;++fault) {
  prepare(1,0);shop_wide::select(.75f);shop_wide::fault=fault;show();shop_wide::click(405,254);update(1);
  check(ld16(O)==1,"incomplete or mismatched root image admitted Buy/Sell action");
 }
 prepare(1,0);shop_wide::fault=5;show();shop_wide::click(405,254);update(1);
 check(ld16(O)==1,"classic bare root ACK admitted input without displayed geometry");
 prepare(1,0);shop_wide::select(.75f);show();transport.publish_environment({true,true,true,2});
 shop_wide::click(405,254);update(1);check(ld16(O)==1,"old root image survived viewport turnover");
 prepare(1,0);shop_wide::select(.75f);show();st32(O+2132,123);
 shop_wide::click(405,254);update(1);check(ld16(O)==1,"retained root image bypassed current action binding");
 std::cout<<"Shop Buy/Sell root original draw/ACK/setter/consumer PASS; no transaction initializers\n";
}

void confirmation_cases(){
 for(unsigned phase:{7u,14u})for(int selected=0;selected<2;++selected)for(int target=0;target<2;++target){
  prepare(phase,selected);show();click(target);auto inventory=std::vector<std::uint8_t>(g_ram+0xd26fb0,g_ram+0xd26fb0+1698);update(phase);
  check(ld16(O)==(target==0?(phase==7?8:15):(phase==7?5:12)),"original Shop yes/no stage");check(ld32(O+4)&1,"original transition initializer flag");check(ld16(S+1030)==target,"original choice focus");check(!ld32(0xadea30),"host rewrote global pad");check(std::equal(inventory.begin(),inventory.end(),g_ram+0xd26fb0),"confirmation fixture transacted inventory");
 }
 prepare(7,0);show();
 transport.hover_window(tick,405,254,{0,0,640,448},1);update(7);
 check(ld16(O)==7&&ld16(S+1030)==1&&!ld32(0xadea30),"hover must highlight No without buying or cancelling");
 click(1);update(7);
 check(ld16(O)==5,"click No after hover on the same displayed popup");
 for(unsigned pad_address:{0xadea30u,0xadea28u}){ prepare(7,0);show();click(1);st32(pad_address,0x1000);update(7);
 check(ld16(O)==7,"native input lost to Shop confirmation click");
 st32(pad_address,0);update(7);check(ld16(O)==7,"Shop confirmation click replayed after native input");}

 for(int fault=0;fault<13;++fault){
  prepare(7,0);show(fault!=0,fault!=1);transport.click(tick,(405*65536+639)/640,(254*65536+447)/448,false);
  if(fault==2)transport.publish_environment({true,false,false,1});if(fault==3)st16(O+1044,120);if(fault==4)st16(O+73360+80,6);
  if(fault==5)st32(O+73360+76,26);if(fault==6)st16(O,14);if(fault==7)tick+=3;
  if(fault==8)transport.publish_environment({true,true,false,2});if(fault==9)transport.publish_environment({true,true,true,2});
  if(fault==10)st8(V+1070,64);if(fault==11)st16(O+2194,0);if(fault==12)st32(0xadea30,0x4000);
  update(7);check(ld16(O)==(fault==6?14:fault==12?5:7),"stale confirmation accepted");
 }
 for(int fault=0;fault<9;++fault){
  prepare(7,0);show();click(1);
  g_cpu.r[4].w[0]=V;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-64;g_cpu.r[31].w[0]=0x2dc788;st32(O-56,0x13cd18);
  co.items_observe(g_cpu,0x2bec40,ram());check(ld16(S+1030)==1,"original post-focus setup");
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(O+73360+76,26);if(fault==2)st16(O+1044,120);
  if(fault==3)tick+=3;if(fault==4)st16(O,14);if(fault==5)st16(S+1030,0);if(fault==6)st16(O+2194,0);
  if(fault==7)transport.publish_environment({true,true,false,2});if(fault==8)st16(S+1038,0x4000);
  update(7);check(ld16(O)==(fault==4?14:7),"post-focus stale confirmation accepted");
 }
 prepare(7,0);show();click(1);show();update(7);check(ld16(O)==5,"identical ACK dropped pending click");
 // Subsequent callback without a new event cannot accept another action.
 prepare(7,0);show();click(1);update(7);st16(O,7);st16(O+2,7);st32(O+4,0);update(7);check(ld16(O)==7,"confirmation replay");
 for(unsigned phase:{7u,14u})for(int selected=0;selected<2;++selected)for(int target=0;target<2;++target){
  prepare(phase,selected);g_cpu.r[4].w[0]=V;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-64;g_cpu.r[31].w[0]=phase==7?0x2dc788:0x2dd13c;st32(O-56,0x13cd18);
  const auto before=g_cpu;check(kernel::select_shop_confirmation(g_cpu,O,O,target),"checked original confirmation setter");auto expected=before;expected.budget=g_cpu.budget;check(!std::memcmp(&expected,&g_cpu,sizeof expected),"confirmation setter CPU ABI");check(ld16(S+1030)==target,"confirmation setter result");
 }
 for(int fault=0;fault<10;++fault){
  prepare(7,0);g_cpu.r[4].w[0]=V;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-64;g_cpu.r[31].w[0]=0x2dc788;st32(O-56,0x13cd18);
  if(fault==0)g_cpu.budget=191;if(fault==1)g_cpu.r[31].w[0]=0;if(fault==2)g_cpu.r[16].w[0]=0;if(fault==3)st16(O,6);if(fault==4)st16(O+2,14);
  if(fault==5)st32(V,0x4207b0);if(fault==6)st8(S+1,0);if(fault==7)st32(V+1076,0);if(fault==8)st32(O-56,0);if(fault==9)kernel::g_reschedule=true;
  const auto before=g_cpu;auto bytes=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);check(!kernel::select_shop_confirmation(g_cpu,O,O,1),"unsafe confirmation setter");check(!std::memcmp(&before,&g_cpu,sizeof before)&&std::equal(bytes.begin(),bytes.end(),g_ram),"refused confirmation mutated state");
 }
 for(unsigned mode=1;mode<=4;++mode){prepare(7,0);g_cpu.r[4].w[0]=V;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-64;g_cpu.r[31].w[0]=0x2dc788;st32(O-56,0x13cd18);dispatch_mode=mode;
  bool fatal=false;try{kernel::select_shop_confirmation(g_cpu,O,O,1);}catch(...){fatal=true;}check(fatal&&stopped&&kernel::g_recipe_call,"partial confirmation setter not fatal");}
 for(float scale:{.75f,5.f/6.f,4.f/7.f})for(unsigned phase:{7u,14u})for(int target=0;target<2;++target) {
  prepare(phase,0);shop_wide::select(scale);show();shop_wide::click(405,229+25*target);update(phase);
  check(ld16(O)==(target?(phase==7?5:12):(phase==7?8:15)),"wide displayed confirmation selected wrong action");
 }
 prepare(7,0);shop_wide::select(.75f);show();const auto retained=shop_wide::shown;
 for(unsigned i=0;i<5;++i)show(false);
 check(transport.image_current(retained),"failed confirmation Present replaced retained image");
 shop_wide::click(405,254);update(7);check(ld16(O)==5,"retained confirmation action expired with source registry");
 for(unsigned fault=1;fault<=4;++fault) {
  prepare(7,0);shop_wide::select(.75f);shop_wide::fault=fault;show();shop_wide::click(405,254);update(7);
  check(ld16(O)==7,"incomplete or mismatched confirmation image admitted input");
 }
 prepare(7,0);shop_wide::fault=5;show();shop_wide::click(405,254);update(7);
 check(ld16(O)==7,"classic bare confirmation ACK admitted input without displayed geometry");
 prepare(7,0);shop_wide::select(.75f);show();transport.publish_environment({true,true,true,2});
 shop_wide::click(405,254);update(7);check(ld16(O)==7,"old confirmation image survived viewport turnover");
 prepare(7,0);shop_wide::select(.75f);show();st16(O+1044,120);
 shop_wide::click(405,254);update(7);check(ld16(O)==7,"retained confirmation image bypassed selected item binding");
 std::cout<<"Shop confirmation production draw/ACK/focus/original Yes-No stage PASS (no transaction initializer)\n";
}

int main(int argc,char**argv){try{
 check(argc==3,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);check(co.bind_cold_boot(rp::retail_sha256),"boot");
 const std::string action=argv[2];
 if(action=="root")root_cases();
 else if(action=="confirmation")confirmation_cases();
 else throw std::runtime_error("unknown Shop choice phase");
 return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
