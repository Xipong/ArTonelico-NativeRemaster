// Private-input source-state fixture; descriptor residency/allocation is explicit.
#include "at1_tim1_owned.hpp"
#include <filesystem>
using Bytes=std::vector<unsigned char>;
int main(int argc,char**argv){using namespace ps2;assert(argc==5);
 std::ifstream ef(argv[2],std::ios::binary);Bytes elf{std::istreambuf_iterator<char>(ef),{}};assert(elf.size()==9974324);std::memcpy(ram.data()+0x100000,elf.data()+0x1000,9938616);
 std::ifstream f(argv[1],std::ios::binary);Bytes h{std::istreambuf_iterator<char>(f),{}};assert(h.size()==3168);gen::data_size=h.size();std::memcpy(ram.data()+0x200000,h.data(),h.size());
 Bytes uploads;
 st32(0xa7a748,2048); // explicit isolated CLUT allocation region origin
 for(unsigned i=0;i<5;++i){
  auto path=std::filesystem::path(argv[3])/("b01_0"+std::to_string(i+1)+".tim");std::ifstream in(path,std::ios::binary);Bytes bytes{std::istreambuf_iterator<char>(in),{}};
  at1::tim1_owned::Texture t;assert(at1::tim1_owned::prepare_b01(bytes,t));Bytes image,palette;
  const unsigned image_bp=i*256,clut_bp=2048+i*32,descriptor=0xae0000-5408+(2662+i)*320,payload=0x1600000+i*1024;
  assert(at1::tim1_owned::image_transfer(t,image_bp,image)&&at1::tim1_owned::palette_transfer(t,clut_bp,palette));
  uploads.insert(uploads.end(),image.begin(),image.end());
  st32(descriptor,image_bp);st32(descriptor+4,clut_bp);st16(descriptor+8,19);st16(descriptor+10,2);st16(descriptor+14,4);st16(descriptor+16,256);st16(descriptor+26,256);st16(descriptor+28,2);st16(descriptor+82,1);
  st64(descriptor+32,0x2010000621310000ull|image_bp);st32(descriptor+100,payload);
  std::memcpy(ram.data()+descriptor+208,palette.data(),96);std::memcpy(ram.data()+payload,palette.data()+96,512);
 }
 Cpu c{};c.vu0.vf[0].w[3]=0x3f800000;set32(c.r[28],0xa7ea70);set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);set32(c.r[4],0x10000);set32(c.r[5],0x11000);set32(c.r[6],0);set32(c.r[7],0x12000);c.budget=10000000;gen::unit_000A(c,225,0);assert(c.pc==0xdeadbeef);
 constexpr unsigned object=0x13000,display=0xae0000-5696,packets=0x1800000;
 set32(c.r[4],object);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,119,0);assert(c.pc==0xdeadbeef);
 set32(c.r[4],object);set32(c.r[5],0);set32(c.r[6],0);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,123,0);assert(c.pc==0xdeadbeef);
 st16(object+14,224);st32(object+16,100);

 const unsigned count=ld8(0x10000);assert(count==9&&h[3]==count);unsigned total=0;
 std::vector<unsigned> durations;for(unsigned i=0;i<count;++i){const unsigned d=h[14+i*10]|(unsigned(h[15+i*10])<<8);assert(d>0&&d<600);durations.push_back(d);total+=d;}
 assert(total<3600);st16(object+12,320);
 std::ofstream manifest(std::filesystem::path(argv[4])/"sequence.json");manifest<<"{\"format\":\"at1-private-sequence-v1\",\"source_hz\":60,\"width\":640,\"height\":448,\"durations\":[";
 for(unsigned i=0;i<count;++i){if(i)manifest<<',';manifest<<durations[i];}manifest<<"]}";manifest.close();assert(manifest.good());
 unsigned previous=65535,rendered=0;
 for(unsigned tick=0;tick<total+32;++tick){
  unsigned expected=0,rem=tick;while(expected+1<count&&rem>=durations[expected])rem-=durations[expected++];if(expected+1==count&&rem>=durations[expected])rem=durations[expected]-1;
  const auto cel=ld16(object+126),timer=ld16(object+128);assert(cel==expected&&timer==rem);
  if(cel!=previous){
   for(unsigned i=0;i<5;++i)st16(0xae0000-5408+(2662+i)*320+306,65535);
   gen::captured=uploads;gen::uploads=0;gen::flushes=0;st32(display,packets);st32(display+48,0);std::fill(ram.begin()+packets,ram.begin()+packets+8192,0);
   set32(c.r[4],object);set32(c.r[31],0xdeadbeef);c.budget=10000000;gen::draw(c,146,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);
   set32(c.r[4],display);gen::unit_0001(c,259,0);assert(ld16(object+126)==cel&&ld16(object+128)==timer);
   assert(gen::uploads>0&&gen::uploads<=5&&gen::captured.size()<(1u<<20));
   std::ofstream out(std::filesystem::path(argv[4])/("sequence-"+std::to_string(cel)+".gif"),std::ios::binary);out.write(reinterpret_cast<const char*>(gen::captured.data()),gen::captured.size());assert(out.good());
   previous=cel;++rendered;
  }
  set32(c.r[4],object);set32(c.r[31],0xdeadbeef);c.budget=1000000;gen::unit_0009(c,129,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);
 }
 assert(rendered==count);std::cout<<"actual sequence source update/draw: "<<rendered<<" cels, "<<total<<" ticks, terminal clamp32 PASS\n";
}
