import os
from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[3]

def test_bounded_gpu_readback(tmp_path):
    source=r'''
#include "bounded_readback.hpp"
#include <cassert>
#include <vector>
#include <array>
#include <cstring>
int main(){using ps2::renderer::bounded_readback::copy;
 constexpr unsigned staging=4u<<20;
 std::vector<unsigned char> src(3*staging+12),dst(src.size()+16,0xa5);
 for(unsigned i=0;i<src.size();++i)src[i]=i*17u;
 unsigned calls=0;auto read=[&](auto at,auto n,void*out){assert(at%4==0&&n%4==0&&n<=staging&&at+n<=src.size());++calls;std::memcpy(out,src.data()+at,n);return true;};
 assert(copy(src.size(),staging,src.size(),dst.data(),read));assert(std::equal(src.begin(),src.end(),dst.begin()));for(unsigned i=src.size();i<dst.size();++i)assert(dst[i]==0xa5);
 // The result must not depend on how reads are split to fit staging.
 // A future backend may use smaller chunks or a different traversal.
 for(unsigned capacity:{4u,7u,16u,64u}){
  std::array<unsigned char,44> output;output.fill(0xa5);
  assert(copy(src.size(),capacity,36,output.data(),[&](auto at,auto n,void*out){
   assert(at%4==0&&n%4==0&&n>0&&n<=capacity&&at+n<=36);
   std::memcpy(out,src.data()+at,n);return true;
  }));
  assert(std::equal(src.begin(),src.begin()+36,output.begin()));
  for(unsigned i=36;i<output.size();++i)assert(output[i]==0xa5);
 }
 calls=0;assert(!copy(3,staging,4,dst.data(),read)&&!calls);
 assert(!copy(src.size(),staging,5,dst.data(),read)&&!calls);
 assert(!copy(src.size(),3,4,dst.data(),read)&&!calls);
 assert(!copy(src.size(),staging,4,nullptr,read)&&!calls);
 assert(!copy(src.size(),staging,0,dst.data(),read)&&!calls);
 calls=0;assert(!copy(src.size(),staging,src.size(),dst.data(),[&](auto,auto,void*){return ++calls<2;})&&calls==2);
 calls=0;assert(!copy(src.size(),staging,src.size(),dst.data(),[&](auto,auto,void*){++calls;return false;})&&calls==1);
}
'''
    cpp=tmp_path/'test.cpp';cpp.write_text(source);exe=tmp_path/'test'
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/runtime/src/render/gpu'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
