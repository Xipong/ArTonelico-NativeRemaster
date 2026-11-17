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

void setup_confirmation(int selected){
 fixture();setup_cpu();const auto W=R+28224,S=W+28;
 st16(R,1);st16(R+2,1);st32(R+1032,2);st16(R+834,0);st32(R+36,0x2c514c);st32(R+436,0x2c5204);
 st32(W,0x417c30);st32(W+12,2);st8(W+1070,128);st32(W+1076,0x3f800000);
 st16(S+1024,2);st16(S+1026,1);st16(S+1028,0);st16(S+1030,selected);st16(S+1036,0x2700);st8(S,3);st8(S+1,3);
 g_cpu.r[4].sd[0]=W;g_cpu.r[16].sd[0]=R;g_cpu.r[29].sd[0]=R-176;g_cpu.r[31].sd[0]=0x2c5224;g_cpu.pc=0x2bec40;
 st32(R-176+16,0x13cd18);st32(R-176+64,0x2c4f90);st32(R-176+112,0x13cd18);st32(R-176+160,0x2c54b0);
}
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 for(int selected=0;selected<2;++selected)for(int target=0;target<2;++target){
  setup_confirmation(selected);auto saved=g_cpu;const auto count=dispatch_count;
  check(kernel::select_items_confirmation(g_cpu,R,target),"confirmation setter refused");
  check(dispatch_count==count+unsigned(selected!=target)&&ld16(R+28224+28+1030)==target,"original confirmation focus");
  saved.budget=g_cpu.budget;check(!std::memcmp(&saved,&g_cpu,sizeof saved),"confirmation full ABI");check(ld32(R+29436)==104,"confirmation mutated ItemID");
 }
 for(int fault=0;fault<12;++fault){
  setup_confirmation(0);switch(fault){case 0:st32(R+1032,1);break;case 1:st16(R,0);break;case 2:st16(R+834,1);break;case 3:st32(R-112,0);break;
   case 4:g_cpu.r[29].w[0]+=16;break;case 5:g_cpu.r[31].w[0]=0;break;case 6:g_cpu.budget=191;break;case 7:st32(R+29300,0);break;case 8:st8(R+29294,0);break;
   case 9:g_cpu.r[16].w[0]=0;break;case 10:g_cpu.cop0[12]|=2;break;case 11:st8(R+28253,0);break;}
  auto saved=g_cpu;const auto count=dispatch_count;auto bytes=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
  check(!kernel::select_items_confirmation(g_cpu,R,1),"unsafe confirmation setter accepted");check(!std::memcmp(&saved,&g_cpu,sizeof saved)&&count==dispatch_count&&std::equal(bytes.begin(),bytes.end(),g_ram),"refusal mutated state");
 }
 for(unsigned mode=1;mode<=4;++mode){setup_confirmation(0);dispatch_mode=mode;bool fatal=false;try{kernel::select_items_confirmation(g_cpu,R,1);}catch(...){fatal=true;}check(fatal&&stopped&&kernel::g_recipe_call,"partial confirmation setter not fatal");}
 std::cout<<"Items confirmation original vertical setter ABI+12guards+4fatal PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
