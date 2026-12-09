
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
