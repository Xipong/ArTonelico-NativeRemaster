
namespace ps2 {void dispatch(Cpu&c,unsigned,unsigned d){check(c.pc==0x11efbc,"only original target mover");category_move_native(c,0,d);}}
void setup_cpu(){using namespace ps2::kernel;stopped=false;g_text_call=g_recipe_call=g_battle_call=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();g_threads.clear();Thread t;t.id=1;t.status=kRun;t.stack=T-0x1000;t.stack_size=0x20000;g_threads[1]=t;g_current=1;g_ee_thread=std::this_thread::get_id();g_cpu={};g_cpu.r[28].sd[0]=0xa7ea70;g_cpu.cop0[12]=0x70010c01;g_cpu.budget=100000;st32(T-16,0x328620);}
void prepare(){fixture();setup_cpu();Cpu c{};c.r[29].w[0]=P;co.items_observe(c,0x2c54a4,ram());c.r[29].w[0]=T;co.items_target_observe(c,0x3285d8,ram());check(co.owner()==dp::Owner::items_target,"target modal ownership");}
void show(bool ok=true){draw();++tick;co.on_frame_submitted(ram(),tick);check(co.on_frame_presented(tick,ok),"target ACK accepted");co.frame_boundary(ram());}
void click(int card){transport.click(tick,((250+190*(card/4))*65536+639)/640,((30+95*(card%4))*65536+447)/448,false);}
void run_target(){g_cpu.r[4].sd[0]=T;g_cpu.r[29].sd[0]=T-48;g_cpu.r[31].sd[0]=0x13cd18;g_cpu.budget=10000;consumer(g_cpu,0,0);}
