namespace ps2 {void dispatch(Cpu&c,unsigned,unsigned d){if(dispatch_mode==1){c.pc|=kUnwind;return;}if(dispatch_mode==2)++kernel::current()->wait_id;if(dispatch_mode==3){c.budget-=193;c.pc=c.r[31].w[0];return;}if(dispatch_mode==4)throw std::runtime_error("controlled partial setter");check(c.pc==0x142f00,"only original list setter");original_142f00(c,0,d);}}
// SHARED SHOP PRESENTATION BEGIN
// These original-source witnesses stop at the existing template/renderer
// boundary. One controlled completed draw marker represents that endpoint;
// source actions and hit rectangles always come from Coordinator's actual
// submitted snapshot. HUD packet authentication and native color retention
// are exercised separately by the portable transport and Vulkan fixtures.
namespace shop_wide {
namespace pg=at1::presented_geometry;
float scale{1.f};
unsigned fault{};
desktop_input::GeometryReceipt shown;
void classic() {
 scale=1.f;fault=0;shown.reset();
 desktop_input::pointer_bridge().reset_scene_timeline(0);
}
void select(float x_scale) {
 scale=x_scale;fault=0;shown.reset();
 auto &transport=desktop_input::pointer_bridge();
 transport.reset_scene_timeline(0);
 transport.publish_environment({true,true,true,1});
 ps2::at1_desktop_pointer::session().frame_boundary(ram());
}
void marker() {
 check(pg::active && pg::issue()==0,"controlled source draw marker");
}
bool acknowledge(std::uint64_t frame,bool success,bool matches) {
 auto &co=ps2::at1_desktop_pointer::session();
 const auto source=at1::hud_source::seal_roster(frame).pointer;
 check(source && source->actions && source->count && source->parts==1 &&
       source->ticket.identity.source==frame && source->ticket.identity.owner==std::uint32_t(dp::Owner::shop),
       "Shop must use the real submitted source/actions");
 pg::Roster roster;
 const auto &t=source->ticket;
 if(fault!=1)roster.accept(t.identity.source,t.identity.serial+(fault==3),t.packet_epoch,0);
 if(fault==2)roster.accept(t.identity.source,t.identity.serial,t.packet_epoch,0);
 auto geometry=roster.complete(*source)?pg::project(source,1000+frame,scale):desktop_input::GeometryReceipt{};
 if(fault==4 && geometry) {
  auto mismatch=std::make_shared<desktop_input::PresentedGeometry>(*geometry);
  ++mismatch->identity.viewport;geometry=std::move(mismatch);
 }
 if(fault==5)geometry.reset(); // successful color ACK alone carries no pointer geometry
 if(!fault)check(geometry && geometry->actions==source->actions,"source action owner lost during projection");
 if(success) {
  desktop_input::pointer_bridge().shown_scene(0,frame,{},geometry);
  shown=geometry;
 }
 return co.on_frame_presented(frame,success,matches,0,geometry);
}
void click(int x,int y) {
 // Independent affine oracle: source centre is fixed; horizontal extent is
 // 4:3 / output aspect. Hit testing must use this displayed coordinate.
 const int nx=int(std::ceil((1.-scale)*32768.+x*65536.*scale/640.));
 const int ny=(y*65536+447)/448;
 desktop_input::pointer_bridge().click(ps2::tick,nx,ny,false);
}
}
// SHARED SHOP PRESENTATION END
void cpu(){using namespace ps2::kernel;stopped=false;dispatch_mode=0;g_text_call=g_recipe_call=g_battle_call=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();g_threads.clear();Thread t;t.id=1;t.status=kRun;t.stack=O-0x10000;t.stack_size=0x40000;g_threads[1]=t;g_current=1;g_ee_thread=std::this_thread::get_id();g_cpu={};g_cpu.r[28].w[0]=0xa7ea70;g_cpu.cop0[12]=0x70010c01;g_cpu.budget=100000;}
void birth(int phase){
 shop_wide::classic();
 static bool born=false;
 if(born){Cpu c{};c.r[16].w[0]=O;c.r[29].w[0]=O-48;co.menu_keyboard_observe(c,0x13cd68,ram());
 c.r[16].w[0]=0x1700000;c.r[29].w[0]=O+73584+16;co.menu_keyboard_observe(c,0x13cd68,ram());
 c.r[29].w[0]=O;co.menu_keyboard_observe(c,0x2dd6c0,ram());}
 born=true;transport.publish_environment({true,true,false,1});co.frame_boundary(ram());
 setup(phase);cpu();
 constexpr unsigned PARENT=0x1700000,SS=O+73584,PSTACK=SS+64;
 st16(PARENT,0);st32(PARENT+432,0x2e4bd4);st16(PARENT+2288,7);
 Cpu c{};c.r[4].w[0]=PARENT;c.r[29].w[0]=PSTACK;co.menu_keyboard_observe(c,0x13cc38,ram());
 c.r[16].w[0]=PARENT;c.r[4].w[0]=7;c.r[29].w[0]=SS;c.r[31].w[0]=0x2e4bfc;st32(SS+8,0x13cd18);co.menu_keyboard_observe(c,0x2dd488,ram());
 st32(SS-8,0x2e4bfc);
 constexpr unsigned init[]={0x2dbd78,0x2dbeb4,0x2dc058,0x2dc1b0,0x2dc290,0x2dc2bc,0x2dc5a8,0x2dc650,0x2dc810,0x2dc9f8,0x2dcc7c,0x2dcd3c,0x2dcd68,0x2dcf5c,0x2dd004,0x2dd1c4,0x2dd340};
 constexpr unsigned update[]={0x2dbe68,0x2dbfd0,0x2dc184,0x2dc1f0,0x2dc298,0x2dc534,0x2dc5e8,0x2dc770,0x2dc908,0x2dcc08,0x2dcc9c,0x2dcd44,0x2dcee8,0x2dcf9c,0x2dd124,0x2dd2bc,0x2dd460};
 for(unsigned i=0;i<17;++i){st32(O+32+i*4,init[i]);st32(O+432+i*4,update[i]);}
 c.r[29].w[0]=O;co.menu_keyboard_observe(c,0x2dd4f8,ram());
 c.r[4].w[0]=O;c.r[29].w[0]=O;co.menu_keyboard_observe(c,0x13cc38,ram());st32(O+1032,1);co.frame_boundary(ram());
 check(co.owner()==dp::Owner::shop,"Shop source ownership");
 for(int i=0;i<5;++i)st8(G+48+i,i==0?0:255);
}
void show(bool ok=true,bool aspect=true){
 Cpu c{};c.budget=1000000;c.r[5].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd50;co.menu_keyboard_observe(c,0x2dbba8,ram());
 c.r[4].w[0]=0xade9c0;c.r[5].w[0]=G;c.r[29].w[0]=O-128;c.r[31].w[0]=0x14278c;
 st32(O-112,0x2e62e4);st32(O-96,ld16(O)==3?0x2dbc14:0x2dbc58);draw_native(c,0,0);
 c.r[17].w[0]=0xade9c0;c.r[29].w[0]=O-80;st32(O-64,0x13cd50);co.menu_keyboard_observe(c,0x2dbd68,ram());
 shop_wide::marker();++tick;co.on_frame_submitted(ram(),tick,aspect);check(shop_wide::acknowledge(tick,ok,aspect),"matching Shop ACK");co.frame_boundary(ram());
}
void clickrow(int row){transport.click(tick,(30*65536+639)/640,((110+54*row)*65536+447)/448,false);}
void input(int phase){g_cpu.r[4].w[0]=O;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-48;g_cpu.r[31].w[0]=0x13cd18;g_cpu.budget=100000;(phase==3?original_2dc1f0:original_2dcc9c)(g_cpu,0,0);}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(shop::retail_sha256),"cold boot");
 for(unsigned phase:{3u,10u}){birth(phase);show();check(transport.click(tick,20000,20000,true).owned,"browse right-click surface");input(phase);check(ld16(O)==1,"original browse cancel phase");check(!ld32(0xadea30),"cancel global pad mutation");}
 for(int fault=0;fault<6;++fault){birth(3);show();transport.click(tick,20000,20000,true);
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)tick+=3;if(fault==2)st16(O+63376,55);if(fault==3)transport.publish_environment({true,true,false,2});if(fault==4)st16(G+1094,ld16(G+1094)&~0x400u);if(fault==5)st32(0xadea30,0x2000);
  input(3);check(ld16(O)==(fault==5?4:3),"stale browse cancel/native arbitration");}
 for(int fault=0;fault<4;++fault){birth(3);show();transport.click(tick,20000,20000,true);g_cpu.r[4].w[0]=O;g_cpu.r[29].w[0]=O-48;g_cpu.r[31].w[0]=0x13cd18;co.shop_observe(g_cpu,0x2dc1f0,ram());
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st16(O+63376,55);if(fault==2)tick+=3;if(fault==3)st32(0xadea30,0x2000);
  input(3);check(ld16(O)==(fault==3?4:3),"post-staged browse cancel stale/native priority");}
 for(int phase:{3,10})for(int row=0;row<5;++row){birth(phase);show();clickrow(row);input(phase);check(ld16(O)==(phase==3?4:11),"mouse original Shop transition");check(ld16(O+1044)==119+row,"mouse selected ID mapping");}
 for(int fault=0;fault<6;++fault){birth(3);show(fault!=0,fault!=1);clickrow(2);if(fault==2)transport.publish_environment({true,false,false,1});if(fault==3)st16(O,6);if(fault==4)st16(O+63376+4,55);if(fault==5)st8(G+2212,64);input(3);check(ld16(O)!=(4),"stale Shop mouse accepted");}

 birth(3);show();clickrow(4);show();input(3);check(ld16(O)==4&&ld16(O+1044)==123,"identical fresh ACK dropped queued Shop click");
 birth(3);show();transport.wheel(tick,(30*65536+639)/640,(110*65536+447)/448,-1);clickrow(3);input(3);
 check(ld16(O)==3&&ld16(G+1088)==1,"wheel must move once without queued confirm");input(3);check(ld16(O)==3,"wheel replay confirmed");
 birth(3);show();clickrow(2);st32(0xadea30,0x4000);input(3);check(ld16(O)==1,"native cancel must beat mouse");
 birth(3);show();clickrow(2);tick+=3;input(3);check(ld16(O)==3,"expired click confirmed");
 for(bool replacing:{false,true})for(bool cancelling:{false,true}) {
  birth(3);show();if(cancelling)transport.click(tick,20000,20000,true);else clickrow(2);
  if(!replacing)tick+=2;g_cpu.r[4].w[0]=g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-48;g_cpu.r[31].w[0]=0x13cd18;
  co.shop_observe(g_cpu,0x2dc1f0,ram());
  if(replacing)transport.shown_scene(0,tick,{},{});else ++tick;
  input(3);check(ld16(O)==3,"Shop staged action outlived its event or displayed geometry");
 }
 birth(3);show();clickrow(2);transport.publish_environment({true,true,false,2});input(3);check(ld16(O)==3,"changed viewport confirmed");
 birth(3);show();clickrow(2);transport.publish_environment({true,true,true,2});input(3);check(ld16(O)==3,"unproven wide Shop accepted click");
 birth(3);show();clickrow(2);{Cpu c{};c.r[4].w[0]=0x1600000;c.r[29].w[0]=O-1024;co.menu_keyboard_observe(c,0x13cc38,ram());input(3);check(ld16(O)==3,"unknown nested modal borrowed Shop");c.r[16].w[0]=0x1600000;c.r[29].w[0]=O-1072;co.menu_keyboard_observe(c,0x13cd68,ram());}
 for(int phase:{3,10})for(int from=0;from<5;++from)for(int to=0;to<5;++to){
  birth(phase);run(original_142f00,G,from);cpu();g_cpu.r[4].w[0]=O;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-48;g_cpu.r[31].w[0]=0x13cd18;
  auto saved=g_cpu;check(kernel::set_shop_pointer_focus(g_cpu,phase==3?0x2dc1f0:0x2dcc9c,O,O,to,119+to,false),"Shop checked setter refused");
  saved.budget=g_cpu.budget;check(!std::memcmp(&saved,&g_cpu,sizeof saved),"Shop setter changed CPU ABI");check(ld16(G+1088)==to,"Shop setter selection");
 }
 for(int fault=0;fault<10;++fault){birth(3);cpu();g_cpu.r[4].w[0]=O;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-48;g_cpu.r[31].w[0]=0x13cd18;
  if(fault==0)g_cpu.budget=191;if(fault==1)g_cpu.r[31].w[0]=0;if(fault==2)g_cpu.r[16].w[0]=0;
  if(fault==3)st16(O,6);if(fault==4)st16(O+2,10);if(fault==5)st16(G+1090,10);
  if(fault==6)st32(G,0x4207b0);if(fault==7)st8(G+59,0);if(fault==8)st16(O+63378,42);if(fault==9)kernel::g_reschedule=true;
  const auto saved=g_cpu;std::vector<std::uint8_t>before(g_ram,g_ram+kRamSize);
  check(!kernel::set_shop_pointer_focus(g_cpu,0x2dc1f0,O,O,1,120,false),"unsafe Shop setter accepted");
  check(!std::memcmp(&saved,&g_cpu,sizeof saved)&&std::equal(before.begin(),before.end(),g_ram),"rejected Shop setter mutated state");
 }
 for(unsigned mode=1;mode<=4;++mode){birth(3);cpu();g_cpu.r[4].w[0]=O;g_cpu.r[16].w[0]=O;g_cpu.r[29].w[0]=O-48;g_cpu.r[31].w[0]=0x13cd18;dispatch_mode=mode;
  bool fatal=false;try{kernel::set_shop_pointer_focus(g_cpu,0x2dc1f0,O,O,1,120,false);}catch(...){fatal=true;}
  check(fatal&&stopped&&kernel::g_recipe_call,"partial Shop setter was not fatal");
 }
 for(float scale:{.75f,5.f/6.f,4.f/7.f}) {
  birth(3);shop_wide::select(scale);show();shop_wide::click(30,110+54*2);input(3);
  check(ld16(O)==4 && ld16(O+1044)==121,"wide displayed Shop row selected wrong source item");
 }
 birth(3);shop_wide::select(.75f);show();const auto retained=shop_wide::shown;
 for(unsigned i=0;i<5;++i)show(false);
 check(transport.image_current(retained),"failed Shop Present replaced retained image");
 shop_wide::click(30,110+54*4);input(3);
 check(ld16(O)==4 && ld16(O+1044)==123,"retained Shop action lost after source registry turnover");
 for(unsigned fault=1;fault<=4;++fault) {
  birth(3);shop_wide::select(.75f);shop_wide::fault=fault;show();shop_wide::click(30,218);input(3);
  check(ld16(O)==3,"missing/duplicate/foreign/unmatched Shop image admitted input");
 }
 birth(3);shop_wide::fault=5;show();clickrow(2);input(3);
 check(ld16(O)==3,"classic bare Shop ACK admitted input without displayed geometry");
 birth(3);shop_wide::select(.75f);show();transport.publish_environment({true,true,true,2});
 shop_wide::click(30,218);input(3);check(ld16(O)==3,"old Shop image survived viewport turnover");
 birth(3);shop_wide::select(.75f);show();st16(O+63376+4,55);
 shop_wide::click(30,218);input(3);check(ld16(O)==3,"retained Shop image bypassed current item binding");
 std::cout<<"Shop production draw/ACK/checked setter/original consumer PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
