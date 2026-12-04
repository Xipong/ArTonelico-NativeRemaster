namespace shop=ps2::at1_shop_pointer;
shop::Bridge bridge(shop::retail_sha256);
shop::Binding binding;
shop::Snapshot presented;
bool capture_ok=false;
auto ram(){return std::span<const std::uint8_t>(g_ram,kRamSize);}
void geometry_native(Cpu&,unsigned,unsigned);
void params_native(Cpu&,unsigned,unsigned);
void return_native(Cpu&,unsigned,unsigned);
void unit_0006(Cpu&c,unsigned e,unsigned d){check(e==73||e==76,"geometry return");return_native(c,e,d);}
void unit_0005(Cpu&c,unsigned e,unsigned){check(e==144,"geometry state restore");c.pc=c.r[31].w[0];}
// SOURCE FIXTURE
constexpr unsigned DS=0x1c00000,FS=0x1d00000;
void setup(int phase,int count=16,int selected=0,unsigned char tail=0) {
 prepare(phase,count);binding={O,SP+48,unsigned(phase),7,1,2,true};bridge.bind(binding);bridge.cancel();
 st32(O+8,O);st32(O+12,0x2dbaf0);st32(O+16,0x2dbb7c);st32(O+20,0x2dbba0);st32(O+24,0x2dbba8);st32(O+28,17);
 st8(G+2288+104*count-1,tail);
 st16(O+2,phase);st16(O+1038,7);st32(O+32+phase*4,phase==3?0x2dc1b0:0x2dcc7c);st32(O+432+phase*4,phase==3?0x2dc1f0:0x2dcc9c);
 st16(G+68526,count);st8(G+2185,1);st8(G+2212,128);st32(G+2228,(1728+20)*16);st32(G+2232,(1824+80)*16);
 st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
 run(original_142f00,G,selected);check(bridge.active(ram()),"source-bound settled Shop list");
 check(bridge.begin_draw(binding,10,{0,0,640,448,1}),"begin Shop draw");
 st32(DS+2232,G);st32(DS+2256,0x1425fc);
 Cpu c{};c.budget=100000;c.r[29].w[0]=DS+2224;c.r[31].w[0]=0x1163f4;
 c.r[5].w[0]=0x429510+(72+selected-ld16(G+1092))*48;
 c.r[6].w[0]=ld32(G+2228);c.r[7].w[0]=ld32(G+2232);
 geometry_native(c,0,0);check(capture_ok,"actual type11 capture");
 st32(FS+64,0x14278c);st32(FS+96,0x2e62e4);st32(FS+112,phase==3?0x2dbc14:0x2dbc58);
 check(bridge.finish_draw(ram(),{0x142704,G,FS},presented),"source-specific draw finish");
}
shop::Action event(shop::EventKind kind,int row,const shop::Snapshot &shown=presented) {
 auto&r=shown.rows[row];
 shop::Event e{kind,double(r.rect.left+2),double(r.rect.top+2),10,1};
 return bridge.handle(e,shown,binding,ram(),{binding.phase==3?0x2dc1f0u:0x2dcc9cu,O,SP,0x13cd18});
}
int main(int argc,char**argv) {
 try {
 check(argc==2,"private ELF argument");std::ifstream in(argv[1],std::ios::binary);
 std::vector<char>b((std::istreambuf_iterator<char>(in)),{});check(b.size()==9974324,"ELF size");
 std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 for(int phase:{3,10})for(int scroll:{0,7,11})for(int row=0;row<5;++row){
  setup(phase,16,scroll+4);
  auto down=event(shop::EventKind::primary_down,row);check(down.kind==shop::ActionKind::focus,"pointer down");
  run(original_142f00,G,down.ordinal);
  auto up=event(shop::EventKind::primary_up,row);check(up.kind==shop::ActionKind::confirm,"pointer up");
  run(original_142f00,G,up.ordinal);
  Cpu c{};c.budget=100000;c.r[4].w[0]=O;c.r[29].w[0]=SP;c.r[31].w[0]=0x13cd18;
  (phase==3?original_2dc1f0:original_2dcc9c)(c,0,0);
  check(c.pc==0x13cd18 && ld16(O)==(phase==3?4:11),"coordinate action through original Shop stage");
  check(ld16(O+1044)==119+up.ordinal,"pointer original preview mapping");
 }
 // Keep the first presentation while the same Shop owner publishes another list.
 setup(3);const auto first=presented;
 setup(3,16,0,1);const auto second=presented;
 check(event(shop::EventKind::move,0,first).kind==shop::ActionKind::none,"old presentation rejected after off-screen customization changed");
 check(event(shop::EventKind::move,0,second).kind==shop::ActionKind::focus,"updated presentation accepted");
 setup(3);check(shop::same_surface(first,presented),"restored Shop surface agrees with retained presentation");
 check(event(shop::EventKind::move,0,second).kind==shop::ActionKind::none,"intervening presentation retains its own records");
 check(event(shop::EventKind::move,0,first).kind==shop::ActionKind::focus,"restored original list accepts its own presentation");
 for(int fault=0;fault<11;++fault){
  setup(3);auto down=event(shop::EventKind::primary_down,1);run(original_142f00,G,down.ordinal);
  check(event(shop::EventKind::primary_up,1).kind==shop::ActionKind::confirm,"stage pending action");
  if(fault==0)st16(O,10);if(fault==1)st16(O+1038,8);if(fault==2)st8(G+58+1,1);
  if(fault==3)st16(O+63376+2,42);if(fault==4)st8(G+2288,1);if(fault==5)st8(G+2212,64);
  if(fault==6)st16(G+1094,0);if(fault==7)st32(G+2144,4);
  if(fault==8){++binding.scope;bridge.bind(binding);}if(fault==9)bridge.cancel();
  if(fault==10)st8(G+2288+16*104-1,1);
  st32(SP-80+32,0x2e62c0);st32(SP-80+48,0x2dc208);st32(SP-80+72,0x13cd18);
  check(bridge.pressed_read(ram(),binding,{0x11e870,G+58,SP-80,0x1422b0},0)==0,"post-staging stale action rejected");
 }
 setup(3);std::vector<std::uint8_t> small(0x100000);
 std::copy_n(g_ram+O,73584,small.begin()+0x10000);
 auto put=[&](unsigned p,unsigned v){std::memcpy(small.data()+p,&v,4);};
 put(0x10000+8,0x10000);put(0x10000+2224+36,0x10000+2224+2288);
 auto low=binding;low.owner=0x10000;shop::Bridge bounded(shop::retail_sha256);bounded.bind(low);
 check(!bounded.active(small),"short RAM excludes fixed Shop template span");
 std::cout<<"Shop bridge: 30 original consumers and 11 stale-state guards PASS\n";
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
 return 0;
}
