// Production kernel included by Python; only HW/clock/renderer endpoints are
// controlled. Native setter/clamp/mapping/selector and coordinator are real.
namespace ps2 {
Cpu g_cpu{}; Options g_options{};
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t){throw std::runtime_error("IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T){throw std::runtime_error("IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
static bool stopped=false;static unsigned pending_hw=0, dispatch_mode=0, dispatch_count=0;
static std::uint64_t tick=10;
std::uint64_t frame_count(){return tick;} std::uint64_t frames_run(){return tick;}
bool halted(){return stopped;}void halt(const std::string&){stopped=true;}
bool has_code(std::uint32_t){return true;}
bool preempt(Cpu&){throw std::runtime_error("bounded setter attempted preemption");}
namespace hw {std::uint32_t intc_pending(){return pending_hw;}std::uint32_t dmac_pending(){return 0;}}
}
#ifdef AT1_TEST_WIDE_PACKETS
namespace ps2 { void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("EE breakpoint");} }
using namespace ps2;
bool packet_mode=false;
void caps(Cpu&,unsigned);void fill(Cpu&,unsigned);void strip(Cpu&,unsigned);
void unit_0003(Cpu &c,unsigned e,unsigned){if(e==251)throw std::runtime_error("admitted row emitted local scissor");c.pc=c.r[31].w[0];}
void unit_0004(Cpu &c,unsigned,unsigned){c.pc=c.r[31].w[0];}
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected DMA flush");}
#endif
// REUSED FIXTURE HERE
namespace dp=ps2::at1_desktop_pointer;
auto &co=dp::session();auto &transport=desktop_input::pointer_bridge();
namespace ps2 {
void dispatch(Cpu &c,std::uint32_t,unsigned depth){
 ++dispatch_count;
 if(dispatch_mode==1){c.pc|=kUnwind;return;}
 if(dispatch_mode==2){++kernel::current()->wait_id;}
 if(dispatch_mode==3){c.budget-=193;c.pc=c.r[31].w[0];return;}
 if(dispatch_mode==4){throw std::runtime_error("controlled partial dispatch");}
 check(c.pc==0x142f00,"only original recipe setter dispatched");setter_native(c,0,depth);
}
}
void setup_cpu(){
 using namespace ps2::kernel;
 stopped=false;pending_hw=dispatch_mode=0;
 g_text_call=g_recipe_call=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();
 g_threads.clear();Thread t;t.id=1;t.status=kRun;t.stack=SP-0x10000;t.stack_size=0x20000;
 g_threads[1]=t;g_current=1;g_ee_thread=std::this_thread::get_id();
 std::memset(&g_cpu,0x5a,sizeof g_cpu);
 g_cpu.r[19].sd[0]=R;g_cpu.r[17].sd[0]=F;g_cpu.r[28].sd[0]=0xa7ea70;g_cpu.r[29].sd[0]=SP;
 g_cpu.r[31].sd[0]=0x313154;g_cpu.r[15].sd[0]=static_cast<std::int16_t>(ld16(G+1088));
 g_cpu.pc=0x313154;g_cpu.cop0[12]=0x70010c01;g_cpu.budget=192;
}
void birth_recipe(int mode=4,int scroll=0,bool admitted=true){
 fixture(mode,16,scroll);setup_cpu();g_cpu.r[16].w[0]=R;seam_317488(g_cpu);
 check(!co.recipe_binding().active,"allocation activated recipe");g_cpu.r[4].w[0]=R;seam_312ec8(g_cpu);
 check((co.owner()==dp::Owner::recipe)==admitted,"registered recipe owner");
}
void render_recipe(){
#ifdef AT1_TEST_WIDE_PACKETS
 if(packet_mode){st32(0x100,0x1c01000);st32(0x130,1);std::memset(g_ram+0x1c01000,0,1024);}
#endif
 Cpu c{};c.budget=1000000;c.r[4].w[0]=0x100;c.r[5].w[0]=G;c.r[29].w[0]=SP;c.r[31].w[0]=0x14278c;
 st32(SP+16,0x31ae04);st32(SP+32,0x312cb8);mapped_rows=0;draw_native(c,0,0);
}
void present_recipe(bool success=true,bool aspect=true){
 render_recipe();++tick;co.on_frame_submitted(ram(),tick,aspect);
 bool ack=false;std::thread render([&]{ack=co.on_frame_presented(tick,success);});render.join();check(ack,"exact submitted ACK");co.frame_boundary(ram());
}
void click_recipe(int x=40,int y=147){auto result=transport.click(tick,(x*65536+639)/640,(y*65536+447)/448,false);check(result.buttons==0,"global LMB confirm");}
void run_mapping(){setup_cpu();g_cpu.budget=10000;mapping_native(g_cpu,0,0);}
unsigned run_input(int mutation=0){
 auto &c=g_cpu;c.budget=1000000;c.r[19].w[0]=R;c.r[4].w[0]=SEL;c.r[29].w[0]=SP-48;c.r[31].w[0]=0x1422b0;
 st32(SP-32,0x31ade8);st32(SP-16,0x313424);
 if(mutation==1)c.r[31].w[0]=0x12345678;
 if(mutation==2)st32(SP-32,0x11111110);
 if(mutation==3)c.r[29].w[0]-=16;
 if(mutation==4)c.r[4].w[0]+=1;
 if(mutation==5)st32(SP-16,0x11111110);
 input_native(c,0,0);return c.r[2].w[0];
}
int main(int argc,char **argv){try{
 check(argc==2||argc==3,"ELF and optional source fault");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"cold boot binding");
 transport.publish_environment({true,true,false,1}); // no manual set_environment
 if(argc==3) {
  struct SourceCase {rp::Seam seam;unsigned pc;};
  const SourceCase cases[]{
   {rp::Seam::allocation_ready,0x317488},{rp::Seam::recipe_enter,0x312ec8},
   {rp::Seam::recipe_return,0x313558},{rp::Seam::allocation_retire,0x317490},
   {rp::Seam::list_begin,0x142338},{rp::Seam::row_rendered,0x117e68},
   {rp::Seam::list_rendered,0x142704},{rp::Seam::before_mapping,0x3132e8},
  };
  const auto index=std::stoul(argv[2]);check(index<std::size(cases),"source case");
  birth_recipe();present_recipe();click_recipe();
  const auto site=cases[index];const auto instruction=ld32(site.pc);st32(site.pc,instruction^1u);
  const auto cpu=g_cpu;const auto memory=std::vector<unsigned char>(g_ram,g_ram+kRamSize);
  const auto dispatches=dispatch_count;
  co.recipe_observe(g_cpu,site.seam,ram());
  check(!std::memcmp(&g_cpu,&cpu,sizeof cpu)&&std::equal(memory.begin(),memory.end(),g_ram),"invalid recipe source mutated game state");
  check(dispatch_count==dispatches&&!co.recipe_binding().active,"invalid recipe source dispatched or retained owner");
  check(!transport.click(tick,5000,5000,false).owned,"invalid recipe source retained clickable pixels");
  st32(site.pc,instruction);birth_recipe(4,0,false);
  check(!co.recipe_binding().active,"repair silently restored cancelled recipe source");
  return 0;
 }

 // Exact native bounded call: all clicked slots, both modes, both getter routes.
 // Every success compares the ENTIRE CPU and charged native budget, including
 // vector/FPU/COP0/hi/lo/upper lanes, PC/RA and the previously latched r15.
 for(int mode:{3,4})for(int count:{1,9,16,566})for(int scroll:{0,count>10?count-10:-1})for(int row=0;row<std::min(10,count);++row)for(unsigned caller:{0x313154u,0x3132e4u}){
  if(scroll<0)continue;
  fixture(mode,count,scroll);setup_cpu();g_cpu.r[31].sd[0]=caller;auto saved=g_cpu;auto before=dispatch_count;
  int id=static_cast<std::int16_t>(ld16(L+20416+(scroll+row)*2));
  check(kernel::set_recipe_pointer_focus(g_cpu,0x3132e8,R,scroll+row,id),"bounded original setter refused");
  check(dispatch_count==before+1&&g_cpu.budget>=0&&g_cpu.budget<saved.budget,"original native budget charge");
  saved.budget=g_cpu.budget;saved.r[15].sd[0]=scroll+row;
  check(!std::memcmp(&saved,&g_cpu,sizeof saved),"full native ABI/continuation restoration");
  check(ld16(G+1088)==scroll+row&&ld32(G+2144)==unsigned(scroll),"original focus/cache");
 }
 // Guards are pre-mutation. Includes depleted/native-unwind, wrong thread/CPU,
 // semantic owner/caller/row, code-body drift, GP, interrupt and stack identities.
 for(int guard=0;guard<21;++guard){
  fixture();setup_cpu();auto *c=&g_cpu;Cpu copy=g_cpu;unsigned cont=0x3132e8,owner=R;int ord=1,id=10;
  switch(guard){case 0:c=&copy;break;case 1:g_cpu.budget=191;break;case 2:g_cpu.r[31].w[0]=0x313424;break;
   case 3:g_cpu.r[19].w[0]+=16;break;case 4:g_cpu.r[17].w[0]+=16;break;case 5:g_cpu.r[15].sd[0]=5;break;
   case 6:cont=0x13f2e8;break;case 7:owner+=16;break;case 8:ord=12;break;case 9:id=104;break;
   case 10:kernel::g_in_handler=true;break;case 11:kernel::g_ee_thread={};break;case 12:kernel::current()->wait=kernel::kWaitSleep;break;
   case 13:pending_hw=1;break;case 14:kernel::g_recipe_call=true;break;case 15:kernel::g_reschedule=true;break;
   case 16:g_cpu.cop0[12]|=2;break;case 17:g_cpu.r[29].w[0]=R;break;case 18:st32(0x142f44,0);break;
   case 19:g_cpu.r[28].w[0]=0;break;case 20:st8(SEL+1,0);break;}
  auto saved=*c;auto bytes=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);auto before=dispatch_count;
  check(!kernel::set_recipe_pointer_focus(*c,cont,owner,ord,id),"unsafe setter guard admitted");
  check(!std::memcmp(&saved,c,sizeof saved)&&std::equal(bytes.begin(),bytes.end(),g_ram)&&before==dispatch_count,"refusal mutated CPU/RAM/dispatched");
  if(guard==18)std::memcpy(g_ram+0x142f44,elf.data()+0x142f44-0xff000,4);
 }
 // Partial/wrong continuation, changed scheduler identity, budget violation and
 // exceptions are fatal, never ABI rollback after potentially changed guest RAM.
 for(unsigned mode=1;mode<=4;++mode){fixture();setup_cpu();dispatch_mode=mode;bool fatal=false;
  try{kernel::set_recipe_pointer_focus(g_cpu,0x3132e8,R,1,10);}catch(...){fatal=true;}
  check(fatal&&stopped&&kernel::g_recipe_call,"partial setter was not fatal");}
 for(unsigned held:{0u,0xffff0000u})for(int mode:{3,4})for(int scroll:{0,4}){
  birth_recipe(mode,scroll);present_recipe();click_recipe();st32(0xadea28,held);auto before=dispatch_count;run_mapping();
  check(dispatch_count==before+1&&ld16(G+1088)==scroll+1&&ld16(F+28810)==10,"presented cell->ORIGINAL setter->ORIGINAL recipe mapping");
  check(run_input()==1,"ORIGINAL native selector did not accept recipe");
  stages.clear();g_cpu.r[19].w[0]=R;accept_native(g_cpu,0,0);check(stages==std::vector<int>{1},"ORIGINAL accepted stage consumer");
  check(run_input()!=1&&ld32(0xadea30)==0,"duplicate/global confirm");
  check(ld32(0xadea28)==held,"Recipe changed the native held word");st32(0xadea28,0);
 }
 for(int failure=0;failure<24;++failure){
  birth_recipe();present_recipe(failure!=0);click_recipe(failure==1?301:40,failure==2?139:147);
  if(failure==3)transport.publish_environment({true,false,false,1});
  if(failure==4)transport.publish_environment({true,true,false,2});
  if(failure==5){g_cpu.r[19].w[0]=R;g_cpu.r[14].sw[0]=0;seam_313558(g_cpu);}
  if(failure==6){g_cpu.r[16].w[0]=R;seam_317490(g_cpu);}
  if(failure==7)st16(L+21554,0),st8(SEL+1,1);
  if(failure==8)st32(0xadea30,0x20);
  if(failure==9){++tick;co.on_frame_submitted(ram(),tick);check(co.on_frame_presented(tick,true),"empty ACK");co.frame_boundary(ram());}
  if(failure==10){tick+=3;co.frame_boundary(ram());}
  if(failure==11)st16(L+20418,104);
  if(failure>=22)st32(0xadea28,failure==22?0xffff0020u:0x20u);
  if(failure==20){setup_cpu();g_cpu.budget=191;mapping_native(g_cpu,0,0);}else run_mapping();
  if(failure>=22){check(ld16(G+1088)==0,"held controller navigation lost arbitration");st32(0xadea28,0);}
  if(failure==21){g_cpu.r[19].w[0]=R;g_cpu.r[14].sw[0]=-1;seam_313558(g_cpu);}
  if(failure==12)transport.publish_environment({false,true,false,1});
  if(failure==13)transport.publish_environment({true,true,true,1});
  if(failure==14)st16(F+28810,104);
  const auto result=run_input(failure==15?1:failure==16?2:failure==17?3:failure==18?4:failure==19?5:0);
  if(result==1)throw std::runtime_error("failed/foreign/stale recipe input confirmed (case "+std::to_string(failure)+")");
  check(ld32(0xadea30)==unsigned(failure==8?0x20:0),"global pad changed");st32(0xadea30,0);
  transport.publish_environment({true,true,false,1});co.frame_boundary(ram());
 }
 // Exact ACK snapshot: a later draw with a disjoint x origin cannot replace
 // the earlier immutable submitted geometry. Restore live geometry to that
 // earlier frame before accepting its ACK and clicking its original cell.
 birth_recipe();render_recipe();++tick;const auto earlier=tick;co.on_frame_submitted(ram(),tick);
 st32(G+2228,(1728+134)*16);render_recipe();++tick;const auto later=tick;co.on_frame_submitted(ram(),tick);
 st32(G+2228,(1728+34)*16);check(co.on_frame_presented(earlier,true),"earlier recipe ACK");co.frame_boundary(ram());
 click_recipe();run_mapping();check(run_input()==1,"latest draw replaced exact ACK recipe snapshot");
 check(!co.on_frame_presented(later,false),"retired later recipe ACK survived consumed evaluation");co.frame_boundary(ram());
 // A failed future Present leaves the exact displayed author and its still
 // fresh staged action in place. The existing failure=10 case above still
 // refuses a physical input event after three source ticks.
 birth_recipe();present_recipe();click_recipe();run_mapping();++tick;co.on_frame_submitted(ram(),tick);co.on_frame_presented(tick,false);
 check(run_input()==1,"failed Present revoked the displayed recipe action");
 birth_recipe();present_recipe();
 for(unsigned i=0;i<5;++i)present_recipe(false);
 click_recipe();run_mapping();check(run_input()==1,"held recipe image lost a fresh click after source registry turnover");
 birth_recipe();fixture_render::renderer_geometry=false;present_recipe();fixture_render::renderer_geometry=true;
 click_recipe();run_mapping();check(run_input()!=1,"bare classic recipe ACK invented displayed geometry");
 // Held native input and advancing source ticks must not pulse the keyboard
 // lease. Exercise the real mapping with ordinary pad state still intact.
 for(bool wide:{false,true}){
 transport.publish_environment({true,true,wide,1});
 birth_recipe();check(!desktop_input::keyboard_navigation().active(tick,transport.environment()),"recipe birth inherited lease");
 present_recipe();check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"recipe ACK lacks keyboard lease");
 if(wide)check(!transport.click(tick,5000,20000,false).owned,"wide recipe leaked pointer geometry");
 for(unsigned frame=0;frame<120;++frame){++tick;co.frame_boundary(ram());st32(0xadea28,0x1000);run_mapping();
 check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"recipe held navigation lost lifetime");
 check(ld32(0xadea28)==0x1000,"recipe mapping changed native held pad");}
 st32(0xadea28,0);transport.publish_environment({true,false,wide,1});co.frame_boundary(ram());
 check(!desktop_input::keyboard_navigation().active(tick,transport.environment()),"recipe focus retained lease");
 transport.publish_environment({true,true,wide,1});co.frame_boundary(ram());
 check(!desktop_input::keyboard_navigation().active(tick,transport.environment()),"recipe focus regain invented ACK");
 present_recipe();check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"recipe new ACK missing");
 g_cpu.r[19].w[0]=R;g_cpu.r[14].sw[0]=0;seam_313558(g_cpu);
 check(!desktop_input::keyboard_navigation().active(tick,transport.environment()),"recipe native exit retained lease");
 }
 transport.publish_environment({true,true,false,1});
#ifdef AT1_TEST_WIDE_PACKETS
 // Actual wide producer + immutable submit/ACK + original setter and confirm.
 std::string wide_error;auto &wide=at1_widescreen::session();
 check(wide.bind_cold_boot(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(elf.data()),elf.size()),wide_error),wide_error.c_str());
 packet_mode=true;
 for(int mode:{3,4})for(int scroll:{0,4}) {
  transport.publish_environment({true,true,true,3});birth_recipe(mode,scroll);
  check(wide.begin_frame(tick+1),"wide packet frame");present_recipe();
  auto prior=dispatch_count;click_recipe(40,147);run_mapping();
  check(dispatch_count==prior,"uncompressed old X hit wide list");
  click_recipe(110,147);run_mapping();
  check(dispatch_count==prior+1&&ld16(G+1088)==scroll+1,"wide actual packet -> ACK -> original Recipe mapping");
  check(run_input()==1,"wide original Recipe confirm");wide.finish_frame(tick);
 }
 for(int failure=0;failure<4;++failure){
  birth_recipe();check(wide.begin_frame(tick+1),"wide refusal frame");
  packet_mode=failure!=0;
  present_recipe(failure!=1,failure!=2);
  if(failure==3)transport.publish_environment({true,true,true,4});
  auto prior=dispatch_count;click_recipe(40,147);run_mapping();
  check(dispatch_count==prior,"uncompressed old X hit wide list");
  click_recipe(110,147);run_mapping();
  check(dispatch_count==prior,"unproven/failed ACK/wrong aspect/stale viewport admitted");
  wide.finish_frame(tick);transport.publish_environment({true,true,true,3});
 }
 transport.publish_environment({true,true,false,5});packet_mode=false;
#endif
 // No detached fallback is installed after reset/unwind/cancel.
 birth_recipe();present_recipe();click_recipe();co.cancel();run_mapping();check(run_input()!=1,"cancel kept recipe click");
 std::cout<<"recipe desktop kernel/coordinator PASS\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

