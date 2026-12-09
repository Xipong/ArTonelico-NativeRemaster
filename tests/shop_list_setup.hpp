#pragma once

namespace ps2 {void dispatch(Cpu&c,unsigned,unsigned d){if(dispatch_mode==1){c.pc|=kUnwind;return;}if(dispatch_mode==2)++kernel::current()->wait_id;if(dispatch_mode==3){c.budget-=193;c.pc=c.r[31].w[0];return;}if(dispatch_mode==4)throw std::runtime_error("controlled partial setter");check(c.pc==0x142f00,"only original list setter");original_142f00(c,0,d);}}
#include "shop_pointer_presentation.hpp"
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
