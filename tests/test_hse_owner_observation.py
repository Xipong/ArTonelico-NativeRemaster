from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_observation(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_owner_observation.hpp"
#include <cassert>
namespace o=ps2::at1_hse_owner_hooks;
namespace v=ps2::at1_hse_owner_observation;
int main(){
 assert(!v::enabled());auto t=o::session.begin_reset(0x1000);assert(o::session.complete_reset(t));
 for(unsigned i=0;i<7;++i)assert(o::session.publish({t,0xff0,{},{{1,2,3}},0}));o::session.discard_receipt();
 auto d=v::draw();assert(!d.actor.epoch&&!d.owner_address&&d.completed_sequence==7&&!d.admitted);
 d.actor=t;d.owner_address=0xff0;d.admitted=true;assert(!v::draw().admitted&&!v::draw().actor.epoch);
 assert(v::owns(t)&&v::current(0x1000)==t);
 o::Receipt result;result.owner_address=123;assert(!v::receipt(result)&&result.owner_address==123);
 assert(o::session.publish({t,0xff0,{},{{1,2,3}},0}));
 assert(v::receipt(result)&&o::session.has_receipt()&&result.draw_sequence==8);
 o::Receipt again;assert(v::receipt(again)&&again.actor==result.actor);
 o::session.discard_receipt();o::session.retire(0x1000);
 assert(d.admitted&&d.actor==t&&result.output_xyz[1]==2);assert(!v::owns(t));
 // The copied ticket survives as data, not as a lifetime pin or authorization.
 assert(!v::current(0x1000).epoch);o::session.discard_receipt();
 auto before=result;assert(!v::receipt(result)&&result.actor==before.actor&&result.draw_sequence==before.draw_sequence);
}
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

def test_inventory_and_encapsulation():
    name='at1_hse_owner_observation.hpp'
    assert (ROOT/'tools/build_windows.py').read_text().count("SLICE_NATIVE_SOURCES['native/"+name+"'] = 'runtime/include/"+name+"'")==1
    assert (ROOT/'tools/resource_profile.py').read_text().count("'native/"+name+"'")==1
    assert (ROOT/'tools/package_port.py').read_text().count("'"+name+"'")==2
    dma=(ROOT/'native/at1_hse_dma_hooks.hpp').read_text()
    for direct in ('owner::draw.', 'owner::draw_sequence', 'owner::retained', 'owner::have_receipt', 'owner::ledger.', 'owner::enabled'):
        assert direct not in dma
    assert 'owner::take(receipt)' in dma
