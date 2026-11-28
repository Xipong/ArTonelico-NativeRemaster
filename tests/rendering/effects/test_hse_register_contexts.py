from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[3]
def test_contexts(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_register_bridge.hpp"
#include <array>
#include <cstring>
#include <cassert>
#include <type_traits>
int main(){ps2::Cpu c{};for(unsigned i=0;i<32;++i)c.r[i].d[0]=0xfeed000000000000ull+0x100*i+17;c.r[31].d[0]=0xaabbccdd001db7f0ull;
std::array<unsigned char,sizeof(c)>before{};std::memcpy(before.data(),&c,sizeof c);
namespace r=ps2::at1_hse_register_bridge;
auto reset=r::reset(c);assert(reset.actor==c.r[4].w[0]&&reset.stack_pointer==c.r[29].w[0]&&reset.return_address==c.r[31].d[0]);
auto entry=r::owner_entry(c);assert(entry.owner==c.r[4].w[0]&&entry.stack_pointer==c.r[29].w[0]&&entry.return_address==0xaabbccdd001db7f0ull);
auto phase=r::owner_phase(c);assert(phase.owner==c.r[16].w[0]&&phase.stack_pointer==c.r[29].w[0]&&phase.return_site==0x1db7f0);
auto append=r::append(c);assert(append.cursor==c.r[13].w[0]&&append.display==c.r[16].w[0]&&append.actor==c.r[18].w[0]&&append.stack_pointer==c.r[29].w[0]);
auto flush=r::flush(c);assert(flush.display==c.r[4].w[0]&&flush.stack_pointer==c.r[29].w[0]&&flush.return_address==c.r[31].d[0]);
assert(!std::memcmp(before.data(),&c,sizeof c));static_assert(std::is_trivially_copyable_v<at1::hse_hook_contexts::AppendCall>);
}
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    # Native event values compile with no source CPU/runtime headers available.
    cpp.write_text('#include "at1_hse_hook_contexts.hpp"\nint main(){at1::hse_hook_contexts::AppendCall c{1,2,3,4};return c.actor!=3;}')
    subprocess.run(['g++','-std=c++20','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
