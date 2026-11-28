#include "native_lossless_music.hpp"
#include <array>
#include <cassert>
#include <iostream>
using namespace ps2::iop::native_music;
int main(int argc,char**argv){
 assert(argc==2);const std::filesystem::path root=argv[1];
 for(const char*name:{"valid.wav","extra.wav"}){
  LosslessMusicCatalog c;assert(c.add({0,17},root/name,{},SourceWindow{3,260}));
  assert(c.describe({0,17})->frame_count==257);
  std::array<std::int16_t,257> left{},right{};assert(c.replace({0,17},0,left,right));
  for(unsigned i=0;i<left.size();++i){assert(left[i]==(static_cast<int>(i+3)*79-20000));assert(right[i]==(20000-static_cast<int>(i+3)*79));}
  // Rewind is still sample-exact after contiguous native reads.
  assert(c.replace({0,17},0,left,right));assert(left[0]==-19763&&right[0]==19763);
 }
 for(const auto&entry:std::filesystem::directory_iterator(root/"reject")){
  LosslessMusicCatalog c;assert(!c.add({0,17},entry.path()));
 }
 std::cout<<"native extensible PCM16 stereo windows, parity and format refusals PASS\n";
}
