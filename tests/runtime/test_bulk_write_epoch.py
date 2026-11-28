from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[2]
def test_epoch(tmp_path):
    source=r'''
#include "at1_bulk_write_epoch.hpp"
#include <cassert>
#include <thread>
#include <semaphore>
using namespace ps2::at1_bulk_write_epoch;
int main(){auto before=detail::epoch.load();{Write w;}assert(detail::epoch==before&&detail::writers==0&&snapshot()==0);
 configure_at_quiescent_boundary(true);auto s=snapshot();assert(s&&unchanged(s));{Write empty(false);assert(unchanged(s));}{Write w;assert(!snapshot()&&!unchanged(s));{Write nested;assert(detail::writers==2);}assert(detail::writers==1);}assert(!unchanged(s)&&snapshot());
 s=snapshot();try{Write w;throw 1;}catch(int){}assert(detail::writers==0&&!unchanged(s));
 std::binary_semaphore entered(0),release(0);std::thread worker([&]{Write w;entered.release();release.acquire();});entered.acquire();assert(snapshot()==0);release.release();worker.join();assert(snapshot());
 s=snapshot();configure_at_quiescent_boundary(false);assert(!unchanged(s));before=detail::epoch.load();{Write w;}assert(detail::epoch==before);configure_at_quiescent_boundary(true);assert(!unchanged(s));
 // Counterexample explaining the configuration precondition: an off-born
// scope is deliberately invisible. Enabling before it ends is INVALID usage,
// and a nonzero stamp cannot be interpreted as writer quiescence.
configure_at_quiescent_boundary(false);
{Write off_born;assert(detail::writers==0);configure_at_quiescent_boundary(true);assert(snapshot()!=0);}
configure_at_quiescent_boundary(false);configure_at_quiescent_boundary(true);
// Saturation never wraps into a valid old stamp or silently re-enables.
 detail::epoch.store(UINT64_MAX);{Write w;assert(!snapshot());}assert(detail::writers==0);configure_at_quiescent_boundary(true);assert(!snapshot()&&!detail::enabled.load());
}
'''
    cpp=tmp_path/'test.cpp';cpp.write_text(source);exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-pthread','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
