int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"boot");transport.publish_environment({true,true,false,1});
 for(int fault=0;fault<5;++fault){prepare();show();transport.click(tick,20000,20000,true);
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)transport.publish_environment({true,true,false,2});if(fault==4)st16(S+1036,ld16(S+1036)&~0x400u);
  auto before=effects;run_target();check(g_cpu.r[2].sd[0]!=1&&effects==before,"stale modal target cancel");transport.publish_environment({true,true,false,1});}
 for(int fault=0;fault<4;++fault){prepare();show();transport.click(tick,20000,20000,true);
  g_cpu.r[4].sd[0]=G;g_cpu.r[16].sd[0]=G;g_cpu.r[17].sd[0]=T;g_cpu.r[29].sd[0]=T-80;g_cpu.r[31].sd[0]=0x328414;st32(T-64,0x13cd18);co.items_target_observe(g_cpu,0x2c20cc,ram());
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)transport.publish_environment({true,true,false,2});
  auto before=effects;run_target();check(g_cpu.r[2].sd[0]!=1&&effects==before,"post-staged modal target cancel");transport.publish_environment({true,true,false,1});}
 prepare();show();{const auto before=effects;const auto x=ld16(S+1028),y=ld16(S+1030);check(transport.click(tick,20000,20000,true).owned,"target right-click surface");run_target();check(g_cpu.r[2].sd[0]==1&&effects==before,"original target cancel return/no effect");check(!(ld32(G+51456)&1),"original target disable");check(ld16(S+1028)==x&&ld16(S+1030)==y&&!ld32(0xadea30),"cancel moved focus/global pad");}
 for(int i=0;i<8;++i){prepare();show();click(i);int before=effects;run_target();check(effects==before+1,"one all-party original effect call");check(ld16(S+1028)==0&&ld16(S+1030)==0,"all-party click moved individual cursor");run_target();check(effects==before+1,"all-party confirm replay");}
 for(int fault=0;fault<12;++fault){prepare();show(fault!=9);click(4);if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)st32(T+1032,2);if(fault==4)st16(T,2);if(fault==5)st8(G+51456,1);if(fault==6)st32(T+436,0x328050);if(fault==7)st16(S+1036,0x2700);if(fault==8)st32(0xadea30,0x4000);if(fault==10)st8(G+16+4*5360+40,127);if(fault==11)st16(S+1038,0x40);auto before=effects;run_target();check(effects==before,"invalid all-party confirm");st32(0xadea30,0);transport.publish_environment({true,true,false,1});}
 for(int fault=0;fault<8;++fault){prepare();show();click(4);
  g_cpu.r[4].sd[0]=G;g_cpu.r[16].sd[0]=G;g_cpu.r[17].sd[0]=T;g_cpu.r[29].sd[0]=T-80;g_cpu.r[31].sd[0]=0x328414;st32(T-64,0x13cd18);co.items_target_observe(g_cpu,0x2c20cc,ram());
  if(fault==0)st16(T,0);if(fault==1)st8(G+51456,1);if(fault==2)st32(T+36,0);if(fault==3)tick+=3;if(fault==4)transport.publish_environment({true,false,false,1});if(fault==5)st16(G+128,999);if(fault==6)st32(T+54924,999);
  g_cpu.r[4].sd[0]=S;g_cpu.r[29].sd[0]=T-112;g_cpu.r[31].sd[0]=0x2c21ac;st32(T-96,fault==7?0x328070:0x328414);input_native(g_cpu,0,0);check(g_cpu.r[2].w[0]!=1,"post-stage all-party stale confirm");transport.publish_environment({true,true,false,1});}
 std::cout<<"all-target original selector/stage1 consumer and stale arbitration PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
