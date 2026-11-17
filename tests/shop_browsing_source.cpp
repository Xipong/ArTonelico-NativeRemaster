// Test-owned Shop memory. Original code owns selection, scroll and phase writes.
constexpr unsigned O=0x1900000,G=O+2224,SP=0x1e00000,RET=0xf00d;
int previews=0,preview_id=-1;
void unit_0079(Cpu& c,unsigned e,unsigned d) {
 check(e==249,"Shop input wrapper only");original_2e62b0(c,0,d);
}
void unit_0010(Cpu& c,unsigned e,unsigned d) {
 if(e==221)return original_142294(c,0,d);
 if(e==289)return original_14302c(c,0,d);
 throw std::runtime_error("unexpected generic list endpoint");
}
void unit_0007(Cpu& c,unsigned e,unsigned d) {
 if(e==135)return original_11e830(c,0,d);
 if(e==157)return original_11f31c(c,0,d);
 throw std::runtime_error("unexpected selector movement endpoint");
}
void unit_0011(Cpu& c,unsigned e,unsigned) {
 check(e==309,"sound boundary only");c.pc=c.r[31].w[0];
}
void unit_0087(Cpu& c,unsigned e,unsigned) {
 check(e==164 && c.r[4].w[0]==O+70768,"item preview boundary");
 ++previews;preview_id=int(c.r[5].sw[0]);c.pc=c.r[31].w[0];
}
void run(void(*f)(Cpu&,unsigned,unsigned),unsigned a,unsigned b=0) {
 Cpu c{};c.budget=100000;c.r[4].w[0]=a;c.r[5].w[0]=b;c.r[29].w[0]=SP;c.r[31].w[0]=RET;
 f(c,0,0);check(c.pc==RET && c.r[29].w[0]==SP,"original return and stack");
}
void prepare(int phase,int count) {
 std::memset(g_ram+O,0,73584);previews=0;preview_id=-1;
 st16(O,phase);st16(O+1044,0xffff);
 st32(G,0x429510);st32(G+12,5);st32(G+16,6);st32(G+20,13);
 st32(G+24,count);st32(G+28,13);st32(G+32,5);st32(G+36,G+2288);st32(G+40,4);st32(G+44,72);
 st16(G+1082,count);st16(G+1084,1);st16(G+1090,std::min(5,count));st16(G+1094,0x700);
 for(int i=0;i<count;++i){st8(G+58+i,3);st16(O+63376+2*i,119+i);}
 st32(0xadea30,0);st32(0xadea28,0);
}
int main(int argc,char**argv) {
 try {
 check(argc==2,"private ELF argument");std::ifstream in(argv[1],std::ios::binary);
 std::vector<char>b((std::istreambuf_iterator<char>(in)),{});
 check(b.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 // Real template table, not a coordinate approximation copied from Items.
 const unsigned spec=0x58f058+5*24;
 check(ld32(spec)==0x429510 && ld32(spec+4)==5 && ld32(spec+8)==4 &&
       ld32(spec+12)==13 && ld32(spec+16)==6 && ld32(spec+20)==72,"Shop mode-5 source descriptor");
 for(int i=0;i<5;++i){auto p=0x429510+(72+i)*48;
  check(ld32(p)==0x411570 && ld16(p+12)==11 && ld16(p+4)==0 && ld16(p+6)==24+54*i &&
        ld32(p+16)==271 && ld32(p+20)==44,"five original Shop row records");}
 unsigned cases=0;
 for(int phase:{3,10})for(int count:{1,5,16,566})for(int selected=0;selected<count;++selected)
 for(unsigned input:{0u,0x2000u,0x4000u})for(bool enabled:{false,true}) {
  prepare(phase,count);run(original_142f00,G,selected);
  check(ld16(G+1088)==selected,"original setter selection");
  const int scroll=ld16(G+1092);
  check(scroll<=selected && selected<scroll+std::min(5,count) && ld32(G+2144)==unsigned(scroll),"source scroll/cache");
  if(!enabled)st8(G+58+selected,1);
  // A fixture native input word, NOT a host mouse implementation.
  st32(0xadea30,input);
  std::vector<unsigned char> inventory(g_ram+0xd26fb0,g_ram+0xd26fb0+1698);
  run(phase==3?original_2dc1f0:original_2dcc9c,O);
  const int next=input==0x4000?1:input==0x2000&&enabled?(phase==3?4:11):phase;
  check(ld16(O)==next,"original browse phase transition");
  check(bool(ld32(O+4)&1)==(next!=phase),"original stage initializer flag");
  check(ld16(O+1044)==119+selected && preview_id==119+selected && previews==1,"original selected-ID mapping");
  check(std::equal(inventory.begin(),inventory.end(),g_ram+0xd26fb0),"browsing must not transact inventory");
  check(bool(ld16(G+1094)&0x100)==(next==phase),"accepted action disables list");
  ++cases;
 }
 std::cout<<"Shop original browsing: "<<cases<<" cases, selection/scroll/mapping/phase PASS\n";
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
