import os
from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[1]

def test_bounded_gpu_readback(tmp_path):
    source=r'''
#include "bounded_readback.hpp"
#include <cassert>
#include <vector>
#include <array>
#include <cstring>
int main(){using ps2::gs::bounded_readback::copy;
 { // Execute the actual production comparison loop with a failed first read.
  struct Replay{unsigned working(unsigned i){return 100+i;}unsigned bytes(unsigned){return 8;}} replay;
  auto*g_replay=&replay;std::array<unsigned,8> live{};std::array<std::vector<std::uint32_t>,8> expected;
  for(auto&v:expected)v={1,2};bool ok=true;unsigned reads=0;
  auto read_replay_buffer=[&](unsigned,unsigned,void*out){++reads;static_cast<std::uint32_t*>(out)[0]=99;return false;};
  // PRODUCTION_COMPARISON_LOOP
  assert(!ok&&reads==1&&mismatched==0&&mutated==0);
 }

 constexpr unsigned staging=4u<<20;
 std::vector<unsigned char> src(3*staging+12),dst(src.size()+16,0xa5);
 for(unsigned i=0;i<src.size();++i)src[i]=i*17u;
 unsigned calls=0;auto read=[&](auto at,auto n,void*out){assert(at%4==0&&n%4==0&&n<=staging&&at+n<=src.size());++calls;std::memcpy(out,src.data()+at,n);return true;};
 assert(copy(src.size(),staging,src.size(),dst.data(),read)&&calls==4);assert(std::equal(src.begin(),src.end(),dst.begin()));for(unsigned i=src.size();i<dst.size();++i)assert(dst[i]==0xa5);
 calls=0;assert(copy(src.size(),staging,staging,dst.data(),read)&&calls==1);
 calls=0;assert(!copy(3,staging,4,dst.data(),read)&&!calls);
 assert(!copy(src.size(),staging,5,dst.data(),read)&&!calls);
 assert(!copy(src.size(),3,4,dst.data(),read)&&!calls);
 assert(!copy(src.size(),staging,4,nullptr,read)&&!calls);
 assert(!copy(src.size(),staging,0,dst.data(),read)&&!calls);
 calls=0;assert(copy(src.size(),7,12,dst.data(),[&](auto at,auto n,void*out){assert(n==4&&at==calls*4);++calls;return true;})&&calls==3);
 calls=0;assert(!copy(src.size(),staging,src.size(),dst.data(),[&](auto,auto,void*){return ++calls<2;})&&calls==2);
}
'''
    gpu=(ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    verifier=gpu.split('void verify_isolated_replay_impl()',1)[1].split('void verify_isolated_replay()',1)[0]
    loop=verifier[verifier.index('    unsigned mismatched=0,mutated=0;'):verifier.index('    std::fprintf(stderr,"[gpu-replay] fixed-command')]
    source=source.replace('// PRODUCTION_COMPARISON_LOOP',loop)
    cpp=tmp_path/'test.cpp';cpp.write_text(source);exe=tmp_path/'test'
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/runtime/src/gs/gpu'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    # The motion reraster deliberately checks the live buffers a second time.
    fixed, motion=verifier.split('unsigned motion_mutated=0;',1)
    assert fixed.count('read_replay_buffer(')==3 and motion.count('read_replay_buffer(')==1
    assert 'read_replay_buffer(live[i],g_replay->bytes(i),unchanged.data())' in motion
    assert 'read_back(' not in verifier
    helper=gpu.split('bool read_replay_buffer(',1)[1].split('bool wait_gpu()',1)[0]
    assert 'wgpuBufferGetSize(source)' in helper and 'wgpuBufferGetSize(g_readback)' in helper and 'read_back(source,count,destination,offset)' in helper
