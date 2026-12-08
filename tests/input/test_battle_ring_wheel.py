"""Production immutable ACK -> wheel -> original ring update without confirmation."""
import test_battle_ring_navigation_source as source

def test_actual_ack_ring_wheel(tmp_path):
 old=source.MAIN
 old_harness=source.base.HARNESS
 prefix=old_harness.split('int main(int argc,char **argv)')[0]
 source.base.HARNESS=prefix+r'''unsigned ring_fault=0;
void fault_after_observe(Cpu &c,bp::Seam seam){
 if(seam!=bp::Seam::before_ring_navigation||!ring_fault)return;
 switch(ring_fault){
 case 1:transport.publish_environment({true,false,false,7});break;
 case 2:transport.publish_environment({true,true,false,8});break;
 case 3:tick+=3;break;
 case 4:st16(W+1068,1);break;
 case 5:st32(A+36,999);break;
 case 6:st8(W+40,1);st8(W+1144,1);st8(A+578,0);break;
 case 7:st32(W+1480,0);break;
 case 8:st32(0xadea28,1);break;
 case 9:{auto saved=ld32(c.r[29].w[0]+16);st32(c.r[29].w[0]+16,0);check(co.battle_ring_read(c,{g_ram,kRamSize},0,0x2b9dc0)==0,"bad ring stack operand");st32(c.r[29].w[0]+16,saved);break;}
 case 10:st32(W+1464,0x3f800000);break;
 case 11:st32(W+1136,0);break;
 case 12:st8(W+1076,1);break;
 case 13:st32(0xadea30,0x2000);break;
 case 14:st32(W+1480,0x3f800000);st32(0xa79390,0x3f800000);break;
 }ring_fault=0;}
'''+old_harness[len(prefix):]
 main=old
 replacements=[
 ('bp::set_hooks({observe,pressed,kernel::set_battle_target_pointer_focus});', '''after_observe=fault_after_observe;
 bp::set_hooks({observe,pressed,kernel::set_battle_target_pointer_focus,
 [](Cpu&c,unsigned p){return co.selector_cancel_pressed(c,{g_ram,kRamSize},p);},
 [](Cpu&c,unsigned p,bool d){return co.battle_navigation_pressed(c,{g_ram,kRamSize},p,d);},
 [](Cpu&c,unsigned p,unsigned pc){return co.battle_ring_read(c,dp::Coordinator::SourceRam{g_ram,kRamSize,+[](std::uint32_t at,std::size_t count){
       check(at!=0 || count!=kRamSize,"battle navigation observed the entire guest RAM");
   }},p,pc);},nullptr,primitive_drawn});'''),
 ('for(bool pressed_edge:{false,true})for(unsigned pad:', 'for(bool pressed_edge:{true})for(unsigned pad:'),
 ('st32(0xadea28,pad);const auto before=dispatch_count;accept(pressed_edge?pad:0);', '''present();const auto before=dispatch_count;
 st32(0xadea28,0xffff0000u);
 check(transport.wheel(tick,300*65536/640,190*65536/448,pad==0x80?1:-1).owned,"wheel queue");accept();'''),
 ('check(dispatch_count==before,"ring dispatched checked setter");','check(dispatch_count==before,"ring dispatched checked setter");check(ld32(0xadea28)==0xffff0000u&&ld32(0xadea30)==0,"wheel mutated global pad");check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"wheel lost keyboard lease");'),
 ('++cases;', '''for(int i=0;i<64;++i)accept();check(ld32(W+1464)==ld32(W+1468),"original ring animation did not settle");
  present();check(transport.wheel(tick,300*65536/640,190*65536/448,pad==0x80?-1:1).owned,"reverse wheel queue");accept();check(ld16(W+1068)==unsigned(initial),"reverse native wheel");++cases;''')]
 for a,b in replacements:
  assert main.count(a)==1,a
  main=main.replace(a,b)
 setup=main.split('  birth();',1)[1].split('present();const auto before=dispatch_count;',1)[0]
 negatives='''
 for(unsigned fault=1;fault<=14;++fault){
  if(fault==13)continue;transport.publish_environment({true,true,false,7});unsigned initial=0;
  birth();SETUP
  present();transport.wheel(tick,300*65536/640,190*65536/448,1);ring_fault=fault;const auto before=dispatch_count;accept();
  check(ld16(W+1068)==(fault==4?1:0),"stale ring wheel moved selector");check(dispatch_count==before,"stale wheel invoked setter");st32(0xa79390,0x3dfa35d9);
 }
 transport.publish_environment({true,true,false,7});
'''.replace('SETUP',setup)
 extra=r'''
 {unsigned initial=1;birth();SETUP
  st8(W+41,1);st8(W+1176,1);st8(A+581,0);present();
  transport.wheel(tick,300*65536/640,190*65536/448,1);ring_fault=13;
  setup_cpu();g_cpu.budget=1000000;g_cpu.r[4].w[0]=B;g_cpu.r[29].w[0]=SP+48;g_cpu.r[31].w[0]=0x1cf874;
  accepted_native(g_cpu,0,0);check(g_cpu.pc==0x1cf874&&g_cpu.r[2].sw[0]==-1&&ld16(W+1068)==1,"native disabled confirm arbitration");
  st32(0xadea30,0);accept();check(ld16(W+1068)==1,"native confirm left pending wheel");
 }
 for(unsigned mode=0;mode<2;++mode){unsigned initial=0;birth();SETUP
  transport.publish_environment({true,true,false,7});
  if(mode==1){render_sword();submit(false);}else present();
  auto result=transport.wheel(tick,mode==0?1:300*65536/640,mode==0?1:190*65536/448,1);
  if(mode)check(!result.owned,"failed ACK admitted ring wheel");accept();check(ld16(W+1068)==0,"unproven ring wheel moved");
 }
 transport.publish_environment({true,true,true,7});
 {unsigned initial=0;birth();SETUP
  // Source x=[410,470] appears at [387.5,432.5] on the wide display.
  present(130);const auto before=dispatch_count;
  const auto wheel_wide=[](int x){return transport.wheel_window(tick,2*x,305,{0,0,1280,720},7,-1);};
  wheel_wide(455);accept();check(ld16(W+1068)==0,"wide wheel navigated at untransformed icon coordinates");
  check(wheel_wide(400).generation!=0,"wide wheel did not acquire the shown ring");
  accept();check(ld16(W+1068)==1&&dispatch_count==before&&g_cpu.r[2].sw[0]==-1,
                 "wide wheel did not select the next command in the original ring");
 }
 transport.publish_environment({true,true,false,7});
'''.replace('SETUP',setup)
 negatives+=extra
 marker=' std::cout<<"battle desktop kernel/coordinator immutable ACK + original setter/command/target PASS'
 assert main.count(marker)==1;main=main.replace(marker,negatives+marker)
 source.MAIN=main
 try:source.test_original_ring_navigation(tmp_path)
 finally:source.MAIN=old;source.base.HARNESS=old_harness
