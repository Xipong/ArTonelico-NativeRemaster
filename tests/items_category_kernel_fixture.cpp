void category_move_native(ps2::Cpu&,unsigned,unsigned);
// Production kernel included by Python; only HW/clock/renderer endpoints are
// controlled. Native setter/clamp/mapping/selector and coordinator are real.
namespace ps2 {
Cpu g_cpu{}; Options g_options{};
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("watch");}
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
// ORIGINAL FIXTURE HERE
namespace dp=ps2::at1_desktop_pointer;
auto &co=dp::session();auto &transport=desktop_input::pointer_bridge();
namespace ps2 {
void dispatch(Cpu &c,std::uint32_t,unsigned depth){
 ++dispatch_count;
 if(dispatch_mode==1){c.pc|=kUnwind;return;}
 if(dispatch_mode==2){++kernel::current()->wait_id;}
 if(dispatch_mode==3){c.budget-=193;c.pc=c.r[31].w[0];return;}
 if(dispatch_mode==4){throw std::runtime_error("controlled partial dispatch");}
 if(c.pc==0x11efbc){category_move_native(c,0,depth);return;}
 check(c.pc==0x142f00,"only original Items setter dispatched");setter_native(c,0,depth);
}
}
void setup_cpu(){
 using namespace ps2::kernel;
 stopped=false;pending_hw=dispatch_mode=0;
 g_text_call=g_recipe_call=g_battle_call=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();
 g_threads.clear();Thread t;t.id=1;t.status=kRun;t.stack=R-0x10000;t.stack_size=0x20000;
 g_threads[1]=t;g_current=1;g_ee_thread=std::this_thread::get_id();
 std::memset(&g_cpu,0x5a,sizeof g_cpu);
 g_cpu.r[17].sd[0]=R;g_cpu.r[16].sd[0]=R+1524;g_cpu.r[28].sd[0]=0xa7ea70;g_cpu.r[29].sd[0]=R-96;
 g_cpu.r[31].sd[0]=0x2c4ad0;g_cpu.r[15].sd[0]=static_cast<std::int16_t>(ld16(G+1088));
 g_cpu.pc=0x2c4ad0;g_cpu.cop0[12]=0x70010c01;g_cpu.budget=192;
 st32(R-96+32,0x13cd18);st32(R-96+80,0x2c54b0);
}
void birth_items(int mode=4,int scroll=0){
 fixture(mode,16,scroll);setup_cpu();auto c=g_cpu;c.r[29].w[0]=R;co.items_observe(c,0x2c54a4,ram());
 check(co.owner()==dp::Owner::items,"registered Items owner");
}
void render_items(){
 Cpu c{};c.budget=1000000;c.r[4].w[0]=0x100;c.r[5].w[0]=G;c.r[29].w[0]=SP;c.r[31].w[0]=0x14278c;
 st32(SP+16,0x31ae04);st32(SP+32,0x2c497c);mapped_rows=0;draw_native(c,0,0);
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

void category_setup(int selected=0){
 fixture();setup_cpu();const auto C=R+1524,S=C+4;
 st32(R+29432,selected);st16(C+1032,selected);st16(S+1024,1);st16(S+1026,8);st16(S+1030,0);st16(S+1036,0x2100);
 for(unsigned i=0;i<8;++i)st8(S+i,3);
 g_cpu.r[4].sd[0]=C;g_cpu.r[2].sd[0]=selected;
}
int main(int argc,char **argv){try{
 check(argc==2,"ELF");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 for(int selected=0;selected<8;++selected)for(int target=0;target<8;++target){
  if(selected==target)continue;category_setup(selected);auto before=g_cpu;const auto count=dispatch_count;
  check(kernel::select_items_category(g_cpu,R,target),"category original setter refused");
  check(dispatch_count==count+1&&g_cpu.budget<before.budget&&ld16(R+2556)==target,"original selector focus");
  before.budget=g_cpu.budget;before.r[2].sd[0]=target;
  check(!std::memcmp(&before,&g_cpu,sizeof before),"category full ABI/getter continuation");
  check(ld32(R+29432)==unsigned(selected)&&ld32(R+29436)==104,"category setter manufactured filtered list or Item ID");
 }
 for(int fault=0;fault<15;++fault){
  category_setup();unsigned owner=R;int target=1;auto *c=&g_cpu;Cpu copy=g_cpu;
  switch(fault){case 0:c=&copy;break;case 1:g_cpu.budget=191;break;case 2:g_cpu.r[31].w[0]=0x2c4ae4;break;
   case 3:g_cpu.r[2].sd[0]=1;break;case 4:g_cpu.r[4].w[0]+=4;break;case 5:st16(R,1);break;
   case 6:st32(R+1032,2);break;case 7:st8(R+1528+1,0);break;case 8:target=8;break;
   case 9:target=0;break;case 10:kernel::g_in_handler=true;break;case 11:pending_hw=1;break;
   case 12:g_cpu.r[28].w[0]=0;break;case 13:st32(0x11efbc,0);break;case 14:kernel::g_ee_thread={};break;}
  const auto saved=*c;auto memory=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);auto count=dispatch_count;
  check(!kernel::select_items_category(*c,owner,target),"unsafe category setter admitted");
  check(count==dispatch_count&&!std::memcmp(&saved,c,sizeof saved)&&std::equal(memory.begin(),memory.end(),g_ram),"category refusal mutated state");
  if(fault==13)std::memcpy(g_ram+0x11efbc,elf.data()+0x11efbc-0xff000,4);
 }
 for(unsigned mode=1;mode<=4;++mode){category_setup();dispatch_mode=mode;bool fatal=false;try{kernel::select_items_category(g_cpu,R,1);}catch(...){fatal=true;}check(fatal&&stopped&&kernel::g_recipe_call,"category partial call not fatal");}
 std::cout<<"Items category original setter:56ABI+15refusal+4fatal PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
