#include "at1_tim1_owned.hpp"
int main(int argc,char**argv){using namespace ps2;assert(argc==3);
 std::ifstream ef(argv[2],std::ios::binary);std::vector<unsigned char> elf{std::istreambuf_iterator<char>(ef),{}};assert(elf.size()==9974324);std::memcpy(ram.data()+0x100000,elf.data()+0x1000,9938616);
 std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(f),{}};
 at1::tim1_owned::Texture native;assert(at1::tim1_owned::prepare_b01(data,native));
 assert(native.indices.size()==65536&&std::equal(native.indices.begin(),native.indices.end(),data.begin()+544));
 std::memcpy(ram.data()+0x200000,data.data()+20,512);
 Cpu c{};set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);set32(c.r[4],0x200000);set32(c.r[5],1);c.budget=1000000;
 gen::unit_0002(c,167,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);
 const auto destination=c.r[2].w[0];assert(destination>=0x500000&&destination<=ram.size()-512);
 for(unsigned i=0;i<256;++i)assert(ld16(destination+i*2)==native.gs_palette[i]);
 for(unsigned dbp:{0u,32u,512u,0x3fffu}){
  constexpr unsigned descriptor=0x14000;std::fill(ram.begin()+descriptor,ram.begin()+descriptor+96,0);
  set32(c.r[4],descriptor);set32(c.r[5],dbp);set32(c.r[6],1);set32(c.r[7],2);set32(c.r[8],0);set32(c.r[9],0);set32(c.r[10],16);set32(c.r[11],16);set32(c.r[31],0xdeadbeef);c.budget=100000;
  gen::unit_008F(c,149,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);
  std::vector<std::uint8_t> upload;assert(at1::tim1_owned::palette_transfer(native,dbp,upload)&&upload.size()==608);
  assert(std::equal(upload.begin(),upload.begin()+96,ram.begin()+descriptor));
  assert(std::equal(upload.begin()+96,upload.end(),ram.begin()+destination));
  const auto keep=upload;assert(!at1::tim1_owned::palette_transfer(native,0x4000,upload)&&upload==keep);
 }
 const auto saved=native;std::fill(data.begin()+20,data.begin()+532,0);std::fill(ram.begin()+destination,ram.begin()+destination+512,0);
 assert(native.palette==saved.palette&&native.gs_palette==saved.gs_palette&&native.indices==saved.indices);
 for(unsigned offset:{0u,4u,8u,12u,16u,18u,532u,536u,540u,542u}){
  auto invalid=data;invalid[offset]^=1;assert(!at1::tim1_owned::prepare_b01(invalid,native));assert(native.gs_palette==saved.gs_palette&&native.indices==saved.indices);
 }
 data.pop_back();assert(!at1::tim1_owned::prepare_b01(data,native));
 std::cout<<"native owned TIM1: exact original 256-entry CLUT permutation, raw indices/STP preserved PASS\n";
}
