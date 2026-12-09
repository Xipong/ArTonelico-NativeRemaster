int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"boot");transport.publish_environment({true,true,false,1});
 prepare();show();{Cpu unrelated{};unrelated.r[29].w[0]=T-16;co.items_target_observe(unrelated,0x3285d8,ram());check(co.owner()==dp::Owner::items_target,"unrelated ctor exposed hidden parent");}click(4);{auto before=effects;run_target();check(effects==before+1&&last_actor==104,"unrelated ctor erased target lease");}
 for(int fault=0;fault<5;++fault){prepare();show();transport.click(tick,20000,20000,true);
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)transport.publish_environment({true,true,false,2});if(fault==4)st16(S+1036,ld16(S+1036)&~0x400u);
  auto before=effects;run_target();check(g_cpu.r[2].sd[0]!=1&&effects==before,"stale modal target cancel");transport.publish_environment({true,true,false,1});}
 for(int fault=0;fault<4;++fault){prepare();show();transport.click(tick,20000,20000,true);
  g_cpu.r[4].sd[0]=G;g_cpu.r[16].sd[0]=G;g_cpu.r[17].sd[0]=T;g_cpu.r[29].sd[0]=T-80;g_cpu.r[31].sd[0]=0x328070;st32(T-64,0x13cd18);co.items_target_observe(g_cpu,0x2c20cc,ram());
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)transport.publish_environment({true,true,false,2});
  auto before=effects;run_target();check(g_cpu.r[2].sd[0]!=1&&effects==before,"post-staged modal target cancel");transport.publish_environment({true,true,false,1});}
 prepare();show();{const auto before=effects;const auto x=ld16(S+1028),y=ld16(S+1030);check(transport.click(tick,20000,20000,true).owned,"target right-click surface");run_target();check(g_cpu.r[2].sd[0]==1&&effects==before,"original target cancel return/no effect");check(!(ld32(G+51456)&1),"original target disable");check(ld16(S+1028)==x&&ld16(S+1030)==y&&!ld32(0xadea30),"cancel moved focus/global pad");}
 for(unsigned pad_address:{0xadea30u,0xadea28u}){ prepare();show();click(4);{const auto before=effects;
  st32(pad_address,pad_address==0xadea28u?0xffff1000u:0x1000u);run_target();check(effects==before,"native input lost to queued target click");
  st32(pad_address,0);run_target();check(effects==before,"target click replayed after competing native input");}}

 for(int card=0;card<8;++card){prepare();show();click(card);auto before=effects;st32(0xadea28,0xffff0000u);run_target();check(effects==before+1&&last_actor==100+card,"one original correct actor effect under neutral pad");check(ld32(0xadea30)==0&&ld32(0xadea28)==0xffff0000u,"global pad changed");st32(0xadea28,0);}
 for(int fault=0;fault<8;++fault){prepare();show(fault!=7);click(4);if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)st32(T+1032,2);if(fault==4)st16(T,2);if(fault==5)st16(G+128+4*5360,999);if(fault==6)transport.publish_environment({true,true,false,2});auto before=effects;run_target();check(effects==before,"stale target effect");transport.publish_environment({true,true,false,1});}
 for(int fault=0;fault<8;++fault){prepare();show();click(4);
  g_cpu.r[4].sd[0]=G;g_cpu.r[16].sd[0]=G;g_cpu.r[17].sd[0]=T;g_cpu.r[29].sd[0]=T-80;g_cpu.r[31].sd[0]=0x328070;st32(T-64,0x13cd18);co.items_target_observe(g_cpu,0x2c20cc,ram());check(ld16(S+1028)==1,"pending target focus");
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)st32(T+1032,2);if(fault==4)st16(T,2);if(fault==5)st16(G+128+4*5360,999);if(fault==6)transport.publish_environment({true,true,false,2});if(fault==7)st16(S+1028,0);
  g_cpu.r[4].sd[0]=S;g_cpu.r[29].sd[0]=T-112;g_cpu.r[31].sd[0]=0x2c21ac;st32(T-96,0x328070);input_native(g_cpu,0,0);check(g_cpu.r[2].w[0]!=1,"post-focus stale original selector confirmed");transport.publish_environment({true,true,false,1});}
 std::cout<<"target actual ACK/original selector/actor consumer PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
