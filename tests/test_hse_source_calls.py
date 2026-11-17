from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_calls(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_source_calls.hpp"
#include <array>
#include <cassert>
#include <cstring>
namespace s=at1::hse_source_calls;namespace e=at1::hse_hook_contexts;
bool old_reset(s::Memory m,e::ResetCall c){return c.actor&&!(c.actor&15)&&m.contains(c.actor,160);}
bool old_entry(s::Memory m,e::OwnerEntry c){return c.owner&&!(c.owner&15)&&m.contains(c.owner,1916)&&c.stack_pointer>=32&&!(c.stack_pointer&15)&&m.contains(c.stack_pointer-32,32);}
bool old_return(s::Memory m,e::OwnerPhase c,unsigned owner,unsigned sp,std::uint64_t ra){return c.owner==owner&&c.stack_pointer==sp-32&&c.return_site==0x1db7f0&&m.read<std::uint64_t>(sp-8)==ra;}
int main(){std::array<std::uint8_t,4096> bytes{};std::uint64_t saved=0x12345678abcdef01ull;std::memcpy(bytes.data()+4088,&saved,8);s::Memory memory{bytes.data(),bytes.size()};
 assert(s::draw_entry(memory,{16,4096,7}));assert(s::reset_entry(memory,{16,0,0}));
 assert(s::draw_return(memory,{16,4064,0x1db7f0},16,4096,saved));
 assert(!s::draw_return(memory,{16,4064,0x1db7f0},16,4096,std::uint32_t(saved)));
 for(unsigned sp:{0u,16u,31u,32u,48u,4096u,4112u,0xfffffff0u})for(unsigned owner:{0u,1u,16u,2176u,2192u,4096u,0xfffffff0u}){
  e::OwnerEntry call{owner,sp,saved};assert(s::draw_entry(memory,call)==old_entry(memory,call));
  e::OwnerPhase ret{owner,sp-32,0x1db7f0};assert(s::draw_return(memory,ret,owner,sp,saved)==old_return(memory,ret,owner,sp,saved));
 }
 unsigned seed=7;for(unsigned i=0;i<10000;++i){seed=1664525u*seed+1013904223u;unsigned owner=seed%5000,sp=(seed>>8)%5000;auto m=s::Memory{i%9?bytes.data():nullptr,i%4097};
  assert(s::reset_entry(m,{owner,sp,saved})==old_reset(m,{owner,sp,saved}));assert(s::draw_entry(m,{owner,sp,saved})==old_entry(m,{owner,sp,saved}));
  e::OwnerPhase ret{owner,sp-32,i%2?0x1db7f0u:0};auto ra=i%3?saved:0;
  assert(s::draw_return(m,ret,owner,sp,ra)==old_return(m,ret,owner,sp,ra));
  assert(s::reset_return({owner,sp,saved},owner,sp,saved));assert(!s::reset_return({owner,sp,saved},owner,sp,saved^1));
 }
 // Preserve zero-on-invalid-read legacy semantics, not new validation authority.
 assert(s::draw_return({}, {16,0xffffffe0u,0x1db7f0},16,0,0));
}
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

def test_inventory():
    name='at1_hse_source_calls.hpp'
    assert (ROOT/'tools/build_windows.py').read_text().count("SLICE_NATIVE_SOURCES['native/"+name+"'] = 'runtime/include/"+name+"'")==1
    assert (ROOT/'tools/resource_profile.py').read_text().count("'native/"+name+"'")==1
    assert (ROOT/'tools/package_port.py').read_text().count("'"+name+"'")==2
