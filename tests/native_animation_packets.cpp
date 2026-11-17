// Authored isolated fixture main. Original renderer is extracted at test time.
using Bytes=std::vector<unsigned char>;
// Research-only owned-packet candidate: refuse ALL changes except integral XYZ.
// Caller must additionally own source/cel/resource identity; not a live API.
bool midpoint(const Bytes&a,const Bytes&b,Bytes&out){
 if(a.empty()||a.size()!=b.size()||a.size()%112||a.size()>65536)return false;
 Bytes candidate=a,restored=b;
 for(unsigned p=0;p<a.size();p+=112)for(unsigned off:{64u,68u,96u,100u}){
  unsigned x,y;std::memcpy(&x,a.data()+p+off,4);std::memcpy(&y,b.data()+p+off,4);
  if(x>65535||y>65535||std::abs(int(x)-int(y))>64)return false;
  const unsigned v=(x+y)/2;std::memcpy(candidate.data()+p+off,&v,4);std::memcpy(restored.data()+p+off,&x,4);
 }
 if(restored!=a)return false;
 out=std::move(candidate);return true;
}
int main(int argc,char**argv){using namespace ps2;assert(argc==3);
 std::ifstream ef(argv[2],std::ios::binary);Bytes elf{std::istreambuf_iterator<char>(ef),{}};assert(elf.size()==9974324);
 // Pinned ELF PT_LOAD used by this source revision; preserve real draw constants.
 std::memcpy(ram.data()+0x100000,elf.data()+0x1000,9938616);
 std::ifstream f(argv[1],std::ios::binary);Bytes h{std::istreambuf_iterator<char>(f),{}};
 assert(h.size()==3168);gen::data_size=h.size();std::memcpy(&ram[0x200000],h.data(),h.size());
 Cpu c{};set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);set32(c.r[4],0x10000);set32(c.r[5],0x11000);set32(c.r[6],0);set32(c.r[7],0x12000);c.budget=10000000;gen::unit_000A(c,225,0);assert(c.pc==0xdeadbeef);
 constexpr unsigned object=0x13000,display=0xae0000-5696,packets=0x1800000;
 st32(object+8,0x10000);st32(object+48,0x3f800000);set32(c.r[4],object);set32(c.r[5],0);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,141,0);
 // Exact subject0 slot IDs independently validated against ELF image names.
 for(unsigned i=0;i<32;++i)st16(object+52+i*2,i<5?2662+i:65535);
 for(unsigned i=116;i<=119;++i)st8(object+i,128);
 st32(object+140,0x3f800000);st32(object+144,0x3f800000);st16(object+14,224);st32(object+16,100);st32(object+136,0x3f800000);
 auto render=[&](unsigned x){
  st16(object+12,x);st32(display,packets);st32(display+48,7);std::fill(ram.begin()+packets,ram.begin()+packets+65536,0);
  set32(c.r[4],object);set32(c.r[31],0xdeadbeef);c.budget=10000000;gen::draw(c,146,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);
  const auto n=ld32(display)-packets;assert(n==13*112);assert(ld16(object+126)==0&&ld16(object+128)==0);
  return Bytes(ram.begin()+packets,ram.begin()+packets+n);
 };
 const auto a=render(320),b=render(322),reference=render(321);Bytes mid;
 assert(midpoint(a,b,mid)&&mid==reference); // original middle position, byte exact
 const auto owned=mid;std::fill(ram.begin()+packets,ram.begin()+packets+a.size(),0);assert(mid==owned);
 for(unsigned off:{0u,8u,16u,32u,44u,48u,52u,72u,80u,84u,104u}){
  auto changed=b;changed[off]^=1;assert(!midpoint(a,changed,mid)&&mid==owned);
 }
 auto changed=b;changed.pop_back();assert(!midpoint(a,changed,mid)&&mid==owned);
 changed=b;unsigned teleport=60000;std::memcpy(changed.data()+64,&teleport,4);assert(!midpoint(a,changed,mid)&&mid==owned);
 // No live invocation, GPU upload, resource lifetime, camera or cel-transition proof.
 std::cout<<"actual B01 cel0: 13 packets, owned midpoint equals original draw at middle X; changed state/UV/layout refused PASS\n";
}
