from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[3]
def test_ordered(tmp_path):
    cpp=tmp_path/'ordered.cpp';cpp.write_text(r'''
#include "at1_owned_hse_ordered_replay.hpp"
#include <cassert>
#include <cstdlib>
static bool fail_allocation=false;void*operator new(std::size_t n){if(fail_allocation)throw std::bad_alloc();if(auto*p=std::malloc(n))return p;throw std::bad_alloc();}void operator delete(void*p)noexcept{std::free(p);}void operator delete(void*p,std::size_t)noexcept{std::free(p);}
using namespace at1;using namespace owned_hse_ordered_replay;
int main(){hse_provisional_ranges::Batch b;b.identity={{0x13000,1},0x12ff0,1};b.count=13;Bytes packet(112);std::uint64_t tag=0x60bb400000008001ull,regs=0xffffffffff434316ull;std::memcpy(packet.data(),&tag,8);std::memcpy(packet.data()+8,&regs,8);
 Bytes replacement;std::vector<Bytes> input;for(unsigned i=0;i<13;++i){Bytes payload=packet;payload.insert(payload.end(),packet.begin(),packet.end());payload.insert(payload.end(),packet.begin(),packet.end());input.push_back(payload);auto&s=b.sprites[i];s.address=0x1800000;s.submission_sequence=i+1;s.submission_offset=112;s.submission_bytes=336;std::copy(packet.begin(),packet.end(),s.bytes.begin());auto moved=packet;for(auto off:{64,96}){unsigned x=16;std::memcpy(moved.data()+off,&x,4);}replacement.insert(replacement.end(),moved.begin(),moved.end());}
 std::vector<Submission> view;for(auto&v:input)view.emplace_back(v);std::vector<Bytes> out{{9}};assert(replace(b,b.identity,view,replacement,out));assert(input.size()==out.size());
 for(unsigned i=0;i<13;++i){assert(!std::memcmp(out[i].data(),packet.data(),112));assert(!std::memcmp(out[i].data()+224,packet.data(),112));assert(!std::memcmp(out[i].data()+112,replacement.data()+112*i,112));assert(input[i][176]==0);}
 auto good=out;auto original=b;auto fail=[&]{assert(!replace(b,b.identity,view,replacement,out)&&out==good);};
 b.sprites[0].submission_offset=16;fail();b=original;b.sprites[1].submission_sequence=1;fail();b=original;b.sprites[0].submission_sequence=0;fail();b=original;b.sprites[0].submission_bytes=352;fail();b=original;
 replacement[32]^=1;fail();replacement[32]^=1;replacement[112+64]=32;fail();replacement[112+64]=16;
 auto wrong=b.identity;++wrong.draw_sequence;assert(!replace(b,wrong,view,replacement,out)&&out==good);
 fail_allocation=true;assert(!replace(b,b.identity,view,replacement,out));fail_allocation=false;assert(out==good);
 std::vector<Submission> changed;for(auto&v:good)changed.emplace_back(v);assert(!replace(b,b.identity,changed,replacement,out)&&out==good);
}
''');exe=tmp_path/'ordered';subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),str(cpp),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
