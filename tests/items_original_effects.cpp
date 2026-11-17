namespace ps2 {void breakpoint(Cpu&,unsigned){throw std::runtime_error("original breakpoint");}}
unsigned success_sound=0,fail_sound=0,animation_requests=0;
void unit_0007(Cpu&c,unsigned e,unsigned){check(e==41,"message clear boundary");check(c.r[4].w[0]==0x8bc130,"original effect message buffer");c.pc=c.r[31].w[0];}
void unit_0011(Cpu&c,unsigned e,unsigned){check(e==309,"sound boundary");if(c.r[4].w[0]==68)++success_sound;else if(c.r[4].w[0]==20)++fail_sound;else throw std::runtime_error("unexpected effect sound");c.pc=c.r[31].w[0];}
void unit_001F(Cpu&c,unsigned e,unsigned){check(e==206&&c.r[5].w[0]==3&&c.r[6].w[0]==62,"effect animation boundary");++animation_requests;c.pc=c.r[31].w[0];}
void unit_0022(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected positive item grant");}
// GENERATED BODIES
constexpr unsigned T=0x1900000,SP=0x1e00000,ACTORS=0xd03c70,PARTY=0xd04390,INVENTORY=0xd26fb0;
void setup(unsigned item,int hp,unsigned count=8){
 std::memset(g_ram+T,0,55000);st32(T+54924,item);st32(T+54928,0);
 st16(PARTY+32,count);for(unsigned i=0;i<8;++i){st16(PARTY+i*2,i);std::memset(g_ram+ACTORS+i*228,0,228);st16(ACTORS+i*228+2,hp);st16(ACTORS+i*228+44,1000);}
 st8(INVENTORY+item*3,5);st32(0x8fb7f8,0x1d00000);st64(0x1d00000+168,1);
 success_sound=fail_sound=animation_requests=0;
}
unsigned run(bool all){Cpu c{};c.budget=1000000;c.r[4].w[0]=T;c.r[29].w[0]=SP;c.r[31].w[0]=0x765432;if(all)original_32818c(c,0,0);else original_327dfc(c,0,0);check(c.pc==0x765432&&c.r[29].w[0]==SP,"effect ABI return");return c.r[2].w[0];}
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"retail ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 for(unsigned item:{119u,120u,121u,122u})for(bool all:{false,true}){
  setup(item,50);auto status=run(all);unsigned healed=0;for(unsigned i=0;i<8;++i){auto hp=ld16(ACTORS+i*228+2);if(all||i==0){check(hp>50&&hp<=1000,"original healing applied");++healed;}else check(hp==50,"single heal changed other actor");}
  check(ld8(INVENTORY+item*3)==4&&success_sound==1&&fail_sound==0&&animation_requests==1,"exactly one item consumed after original effect");check(status==1,"still-injured party status");
  setup(item,1000);status=run(all);check(ld8(INVENTORY+item*3)==5&&success_sound==0&&fail_sound==1&&animation_requests==0,"full HP consumed item or animated");check(status==0,"full party status");
  setup(item,990);status=run(all);check(ld16(ACTORS+2)==1000,"original HP clamp");check(ld8(INVENTORY+item*3)==4,"clamped heal consumed once");
 }
 std::cout<<"original retail item definitions -> RNG -> HP clamp -> one inventory decrement PASS; isolated RAM, no saves or live-game claim\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
