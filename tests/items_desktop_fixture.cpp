namespace dp=ps2::at1_desktop_pointer;
auto &co=dp::session();auto &transport=desktop_input::pointer_bridge();
namespace ps2 {
void dispatch(Cpu &c,std::uint32_t,unsigned depth){
 if(selector_fixture::apply_dispatch_fault(c))return;
 check(c.pc==0x142f00,"only original Items setter dispatched");setter_native(c,0,depth);
}
}
void setup_cpu(){selector_fixture::setup_items_cpu(R,G);}
void birth_items(int mode=4,int scroll=0){
 fixture(mode,16,scroll);setup_cpu();auto c=g_cpu;c.r[29].w[0]=R;co.items_observe(c,0x2c54a4,ram());
 check(co.owner()==dp::Owner::items,"registered Items owner");
}
void render_items(){
#ifdef AT1_TEST_WIDE_PACKETS
 if(packet_mode){st32(0x100,0x1c01000);st32(0x130,1);std::memset(g_ram+0x1c01000,0,1024);}
#endif
 auto c=selector_fixture::draw_cpu(G,SP,0x2c497c);mapped_rows=0;draw_native(c,0,0);
}
void present_items(bool success=true,bool viewport_matches=true){
 render_items();++tick;co.on_frame_submitted(ram(),tick,viewport_matches);
 bool ack=false;std::thread render([&]{ack=co.on_frame_presented(tick,success);});render.join();check(ack,"exact submitted ACK");co.frame_boundary(ram());
}
void click_items(int x=40,int y=147){auto result=transport.click(tick,(x*65536+639)/640,(y*65536+447)/448,false);check(result.buttons==0,"global LMB confirm");}
void run_mapping(){setup_cpu();g_cpu.budget=10000;mapping_native(g_cpu,0,0);}
unsigned run_input(){
 auto &c=g_cpu;c.budget=1000000;c.r[4].w[0]=SEL;c.r[29].w[0]=R-112;c.r[31].w[0]=0x1422b0;
 st32(R-96,0x31ade8);st32(R-80,0x2c490c);st32(R-56,0x13ccf8);
 input_native(c,0,0);return c.r[2].w[0];
}
// A checkpoint at Items owns a suspended Tab frame, the recursive
// dispatcher and one framework entry. No pending click is checkpoint data.
void menu_checkpoints() {
 co.reset_timeline(0);
 transport.publish_environment({true,true,false,5});
 constexpr unsigned child=R+29472+32,root=child+44848;
 Cpu c{};
 auto step=[&](unsigned pc,unsigned sp) {c.r[29].w[0]=sp;co.before_instruction(c,pc,ram());};
 st32(root,0x417c30);st16(root+1080,4);st16(root+1058,0);st32(root+44840,0x2bf744);
 st32(root+12,7);st32(root+24,root+1120);st32(root+1116,7);st16(root+1052,7);
 step(0x2bf4ec,root+44848);
 c.r[4].w[0]=root;c.r[5].w[0]=0;c.r[31].w[0]=0x2bf544;
 step(0x2bf064,root);step(0x2bf544,root);
 const auto original=co.main_menu_binding().generation;
 dp::Coordinator::MenuCheckpoint menu,list;
 check(!co.capture_menu_checkpoint(ram(),0x2bf008,root-16,menu),"shutter accepted as Tab");
 check(co.capture_menu_checkpoint(ram(),0x2bf69c,root-16,menu)&&menu.root==root&&!menu.items,"Tab not captured");
 co.reset_timeline(0);
 check(!co.restore_menu_checkpoint(ram(),0x2bf69c,root-32,menu),"wrong finish stack restored");
 st16(root+1058,7);
 check(!co.restore_menu_checkpoint(ram(),0x2bf69c,root-16,menu),"out-of-range Tab row restored");
 st16(root+1058,0);
 check(co.restore_menu_checkpoint(ram(),0x2bf69c,root-16,menu),"Tab restore");
 co.frame_boundary(ram());
 check(co.owner()==dp::Owner::main_menu && co.main_menu_binding().generation>original,"Tab lifetime not renewed");
 c.r[2].w[0]=1;step(0x2bf5b0,root);step(0x2bf4ec,root);
 birth_items();
 st32(root-8,0x2bf5dc);st32(child-16,0x2bf568);st32(R+29464,0x2bf38c);st32(R-16,0x2c54b0);
 check(!co.capture_menu_checkpoint(ram(),0x13cd58,R-64,list),"absent framework accepted as Items");
 c.r[4].w[0]=R;c.r[5].w[0]=0;c.r[29].w[0]=R;c.r[31].w[0]=0x2c54b0;
 co.menu_keyboard_observe(c,0x13cc38,ram());
 check(co.capture_menu_checkpoint(ram(),0x13cd58,R-64,list)&&list.root==root&&list.items==R,"Items not captured");
 st16(R,1);
 check(!co.capture_menu_checkpoint(ram(),0x13cd58,R-64,list),"Items modal captured as a list");
 st16(R,0);
 const auto entry_word=ld32(0x2c54a4);st32(0x2c54a4,0);
 check(!co.capture_menu_checkpoint(ram(),0x13cd58,R-64,list),"unrestorable Items accepted for rollback");
 st32(0x2c54a4,entry_word);
 present_items();click_items();
 co.reset_timeline(0);
 st32(R+29464,0);
 check(!co.restore_menu_checkpoint(ram(),0x13cd58,R-64,list),"unrelated framework restored as Items");
 st32(R+29464,0x2bf38c);st16(R,1);
 check(!co.restore_menu_checkpoint(ram(),0x13cd58,R-64,list),"modal restored as Items");
 st16(R,0);
 st32(0x2c54a4,0);
 check(!co.restore_menu_checkpoint(ram(),0x13cd58,R-64,list),"untrusted Items owner restored");
 st32(0x2c54a4,entry_word);
 check(co.restore_menu_checkpoint(ram(),0x13cd58,R-64,list),"Items restore");
 co.frame_boundary(ram());
 check(co.owner()==dp::Owner::items,"Items lifetime not renewed");
 const auto before=dispatch_count;
 run_mapping();check(dispatch_count==before,"click crossed restored timeline");
 present_items();click_items();run_mapping();
 check(dispatch_count==before+1 && run_input()==1,"fresh Items click missing after restore");
 c.r[16].w[0]=R;c.r[29].w[0]=R-48;co.menu_keyboard_observe(c,0x13cd68,ram());
 c.r[29].w[0]=R;co.items_observe(c,0x2c54bc,ram());
 step(0x2bf6cc,child);c.r[18].w[0]=root;step(0x2bf5dc,root);
 check(co.owner()==dp::Owner::main_menu && co.main_menu_binding().active,"Items lost its suspended Tab parent");
}
int main(int argc,char **argv){try{
 check(argc==2,"ELF");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"cold boot binding");
 transport.publish_environment({true,true,false,1});
 for(int mode:{3,4})for(int count:{1,9,16,566})for(int scroll:{0,count>10?count-10:-1})for(int row=0;row<std::min(10,count);++row){
  if(scroll<0)continue;
  fixture(mode,count,scroll);setup_cpu();auto saved=g_cpu;auto before=dispatch_count;
  int id=static_cast<std::int16_t>(ld16(L+20416+(scroll+row)*2));
  check(kernel::set_list_pointer_focus(g_cpu,{0x2c4ca8,R,scroll+row,id}),"bounded original setter refused");
  check(dispatch_count==before+1&&g_cpu.budget>=0&&g_cpu.budget<saved.budget,"original native budget charge");
  saved.budget=g_cpu.budget;saved.r[15].sd[0]=scroll+row;
  check(!std::memcmp(&saved,&g_cpu,sizeof saved),"full native ABI/continuation restoration");
 }
 for(int guard=0;guard<23;++guard){
  fixture();setup_cpu();auto *c=&g_cpu;Cpu copy=g_cpu;unsigned cont=0x2c4ca8,owner=R;int ord=1,id=10;
  switch(guard){case 0:c=&copy;break;case 1:g_cpu.budget=191;break;case 2:g_cpu.r[31].w[0]=0x2c490c;break;
   case 3:g_cpu.r[17].w[0]+=16;break;case 4:g_cpu.r[16].w[0]+=16;break;case 5:g_cpu.r[15].sd[0]=5;break;
   case 6:cont=0x13f2e8;break;case 7:owner+=16;break;case 8:ord=12;break;case 9:id=104;break;
   case 10:kernel::g_in_handler=true;break;case 11:kernel::g_ee_thread={};break;case 12:kernel::current()->wait=kernel::kWaitSleep;break;
   case 13:pending_hw=1;break;case 14:kernel::g_recipe_call=true;break;case 15:kernel::g_reschedule=true;break;
   case 16:g_cpu.cop0[12]|=2;break;case 17:g_cpu.r[29].w[0]=R;break;case 18:st32(0x142f44,0);break;
   case 19:g_cpu.r[28].w[0]=0;break;case 20:st8(SEL+1,0);break;case 21:st16(R,1);break;case 22:st32(R+1032,2);break;}
  auto saved=*c;auto bytes=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);auto before=dispatch_count;
  check(!kernel::set_list_pointer_focus(*c,{cont,owner,ord,id}),"unsafe setter guard admitted");
  check(!std::memcmp(&saved,c,sizeof saved)&&std::equal(bytes.begin(),bytes.end(),g_ram)&&before==dispatch_count,"refusal mutated CPU/RAM/dispatched");
  if(guard==18)std::memcpy(g_ram+0x142f44,elf.data()+0x142f44-0xff000,4);
 }
 for(unsigned mode=1;mode<=4;++mode){fixture();setup_cpu();dispatch_mode=mode;bool fatal=false;
  try{kernel::set_list_pointer_focus(g_cpu,{0x2c4ca8,R,1,10});}catch(...){fatal=true;}
  check(fatal&&stopped&&kernel::g_recipe_call,"partial setter was not fatal");}
 for(unsigned held:{0u,0xffff0000u})for(int mode:{3,4})for(int scroll:{0,4}){
  birth_items(mode,scroll);present_items();click_items();st32(0xadea28,held);auto before=dispatch_count;run_mapping();
  check(dispatch_count==before+1&&ld16(G+1088)==scroll+1&&ld32(R+29436)==10,"ACK cell -> original setter -> original Item mapping");
  { auto category=g_cpu;category.r[4].w[0]=R+1528;category.r[31].w[0]=0x2c44c0;category.r[29].w[0]=R-96;
    check(co.selector_pressed(category,std::span<std::uint8_t>(g_ram,kRamSize),0)==0,"category selector stole Items pulse"); }
  check(run_input()==1,"ORIGINAL native selector did not accept Items");
  check(co.selector_pressed(g_cpu,std::span<std::uint8_t>(g_ram,kRamSize),0)==0&&ld32(0xadea30)==0,"duplicate/global confirm");
  check(ld32(0xadea28)==held,"Items changed the native held word");st32(0xadea28,0);
 }
 birth_items();present_items();
 transport.hover_window(tick,40,147,{0,0,640,448},1);run_mapping();
 check(ld16(G+1088)==1&&ld32(R+29436)==10&&run_input()!=1,"hover must focus the item without using it");
 click_items();run_mapping();check(run_input()==1,"click on the hovered inventory row must confirm");
 // Independently exercise invalidation AFTER focus setter staged a confirm.
 birth_items();present_items();click_items();tick+=2;run_mapping();++tick;
 check(run_input()!=1,"Items staging renewed the original click's event age");
 birth_items();present_items();click_items();run_mapping();transport.shown_scene(0,tick,{},{});
 check(run_input()!=1,"Items staged action survived loss of its displayed geometry");
 for(int fault=0;fault<9;++fault){
  birth_items();present_items();click_items();run_mapping();
  if(fault==0)transport.publish_environment({true,false,false,1});
  if(fault==1)transport.publish_environment({true,true,false,2});
  if(fault==2)tick+=3;
  if(fault==3)st16(R,1);
  if(fault==4)st32(R+1032,2);
  if(fault==5)st32(R+29432,1);
  if(fault==6){st32(0xadea30,0x1000);check(co.selector_pressed(g_cpu,std::span<std::uint8_t>(g_ram,kRamSize),0)==0,"native pad cancellation changed operand");st32(0xadea30,0);}
  if(fault==7) {auto category=g_cpu;category.r[4].w[0]=R+1528;
   category.r[31].w[0]=0x2c44c0;category.r[29].w[0]=R-96;
   check(co.selector_pressed(category,std::span<std::uint8_t>(g_ram,kRamSize),0x1000)==0x1000,"category native input changed");}
  if(fault==8)st32(0xadea28,0xffff2000u);
  check(run_input()!=1,"retired pending Items click confirmed");
  if(fault==8){check(ld32(0xadea28)==0xffff2000u,"Items changed a real held button");st32(0xadea28,0);check(run_input()!=1,"Items replayed a click after release");}
  st32(0xadea30,0);transport.publish_environment({true,true,false,1});
 }
 // Wheel moves focus through the actual setter/clamp and can cross the
 // visible-row boundary. No confirm or global pad word is manufactured.
 for(int mode:{3,4})for(int dir:{-1,1}) {
  birth_items(mode,dir<0?4:0);
  if(dir>0){st16(G+1088,9);for(int i=0;i<10;++i)st8(G+48+i,i==9?0:255);}
  present_items();const int selected=static_cast<std::int16_t>(ld16(G+1088));
  auto result=transport.wheel(tick,(40*65536+639)/640,(147*65536+447)/448,-dir);
  check(result.buttons==0,"wheel wrote pad buttons");auto before=dispatch_count;run_mapping();
  const int expected=dir<0?3:1;
  check(dispatch_count==before+1&&ld16(G+1088)==selected+dir&&ld16(G+1092)==expected&&ld32(G+2144)==unsigned(expected),"original wheel scroll/cache");
  check(co.selector_pressed(g_cpu,std::span<std::uint8_t>(g_ram,kRamSize),0)==0&&ld32(0xadea30)==0,"wheel armed item use");
  click_items();before=dispatch_count;run_mapping();check(before==dispatch_count,"old rows reused after scroll");
 }
 for(int dir:{-1,1}) {
  birth_items(4,dir<0?0:6);if(dir>0){st16(G+1088,15);for(int i=0;i<10;++i)st8(G+48+i,i==9?0:255);}
  present_items();transport.wheel(tick,(40*65536+639)/640,(147*65536+447)/448,-dir);auto before=dispatch_count;run_mapping();
  check(before==dispatch_count,"wheel wrapped list boundary");
 }
 for(int failure=0;failure<10;++failure){
  birth_items();present_items(failure!=0);click_items(failure==1?301:40,failure==2?139:147);
  if(failure==3) transport.publish_environment({true,false,false,1});
  if(failure==4) transport.publish_environment({true,true,false,2});
  if(failure==5) { auto c=g_cpu;c.r[29].w[0]=R;co.items_observe(c,0x2c54bc,ram()); }
  if(failure==6) st16(R,1);
  if(failure==7) st32(R+1032,2);
  if(failure==8) st32(R+29432,1);
  if(failure==9) st32(0xadea30,1);
  auto before=dispatch_count;run_mapping();
  check(before==dispatch_count,"stale/inactive/foreign geometry dispatched");
  st32(0xadea30,0);transport.publish_environment({true,true,false,1});
 }
 // Nested native dialog blocks pointer and can reacquire a new ACK on return.
 birth_items();present_items();st16(R,1);co.frame_boundary(ram());check(co.owner()==dp::Owner::none,"hidden parent owns input");
 st16(R,0);co.frame_boundary(ram());present_items();click_items();auto before=dispatch_count;run_mapping();
 check(dispatch_count==before+1&&run_input()==1,"returned Items cannot reacquire source ownership");
 // Source-bound keyboard admission survives viewport mismatch; pointer
 // never borrows that permission for unproved screen coordinates.
 transport.publish_environment({true,true,true,2});birth_items();present_items(true,false);
 check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"Items wide source keyboard lease missing");
 click_items();before=dispatch_count;run_mapping();check(before==dispatch_count,"wide Items pointer admitted");
 st16(R,1);co.frame_boundary(ram());check(!desktop_input::keyboard_navigation().active(tick,transport.environment()),"nested Items retained keyboard lease");
#ifdef AT1_TEST_WIDE_PACKETS
 // Actual wide producer + immutable submit/ACK + original setter and confirm.
 std::string wide_error;auto &wide=at1_widescreen::session();
 check(wide.bind_cold_boot(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(elf.data()),elf.size()),wide_error),wide_error.c_str());
 packet_mode=true;
 for(int mode:{3,4})for(int scroll:{0,4}) {
  transport.publish_environment({true,true,true,3});birth_items(mode,scroll);
  check(wide.begin_frame(tick+1),"wide packet frame");present_items();
  auto prior=dispatch_count;click_items(40,147);run_mapping();
  check(dispatch_count==prior,"uncompressed old X hit wide list");
  click_items(110,147);run_mapping();
  check(dispatch_count==prior+1&&ld16(G+1088)==scroll+1,"wide actual packet -> ACK -> original Items mapping");
  check(run_input()==1,"wide original Items confirm");wide.finish_frame(tick);
 }
 for(int failure=0;failure<4;++failure){
  birth_items();check(wide.begin_frame(tick+1),"wide refusal frame");
  packet_mode=failure!=0;
  present_items(failure!=1,failure!=2);
  if(failure==3)transport.publish_environment({true,true,true,4});
  auto prior=dispatch_count;click_items(40,147);run_mapping();
  check(dispatch_count==prior,"uncompressed old X hit wide list");
  click_items(110,147);run_mapping();
  check(dispatch_count==prior,"unproven/failed ACK/wrong aspect/stale viewport admitted");
  wide.finish_frame(tick);transport.publish_environment({true,true,true,3});
 }
 for(int mode:{3,4})for(int scroll:{0,4}) {
  birth_items(mode,scroll);packet_mode=true;
  check(wide.begin_frame(tick+1),"wide cancel frame");present_items();
  const auto prior=dispatch_count;
  transport.click(tick,20000,20000,true);run_mapping();
  check(dispatch_count==prior,"wide cancel setter");
  check(run_input()==2,"wide original cancellation");
  check(run_input()!=2&&!ld32(0xadea30),"wide cancellation replay/global pad");
  wide.finish_frame(tick);
 }
 for(int fault=0;fault<4;++fault) {
  birth_items();packet_mode=fault!=0;
  check(wide.begin_frame(tick+1),"wide cancel negative");present_items(fault!=1,fault!=2);
  if(fault==3)transport.publish_environment({true,true,true,4});
  transport.click(tick,20000,20000,true);run_mapping();
  check(run_input()!=2,"unproven wide cancellation");wide.finish_frame(tick);
  transport.publish_environment({true,true,true,3});
 }
#else
 menu_checkpoints();
#endif
 std::cout<<"Items desktop kernel/coordinator PASS: CPU only, no game/GPU\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

