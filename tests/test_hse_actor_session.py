from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_sessions(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_actor_session.hpp"
#include <cassert>
struct Receipt{at1::hse_owner_epoch::Ticket actor{};unsigned value{};};
using Session=at1::hse_actor_session::Session<Receipt>;
int main(){Session a,b;auto ta=a.ledger.begin_reset(16);assert(a.ledger.complete_reset(ta));
 auto tb=b.ledger.begin_reset(16);assert(b.ledger.complete_reset(tb));
 a.retained={ta,7};a.have_receipt=true;a.draw_sequence=8;
 b.retained={tb,9};b.have_receipt=true;b.draw_sequence=10;
 Receipt out{{123,456},55};assert(a.take(out)&&out.value==7&&!a.have_receipt);
 out.value=55;assert(!a.take(out)&&out.value==55);assert(b.have_receipt&&b.draw_sequence==10);
 // Reused address and interrupted reset must not revive an old receipt.
 a.have_receipt=true;auto replacement=a.ledger.begin_reset(16);assert(!a.take(out)&&out.value==55&&!a.have_receipt);
 assert(a.ledger.complete_reset(replacement));assert(!a.ledger.owns(ta));
 a.retained={replacement,11};a.have_receipt=true;a.invalidate();
 assert(!a.take(out)&&out.value==55&&a.draw_sequence==8);
 auto newer=a.ledger.begin_reset(16);assert(newer.epoch>replacement.epoch);
 assert(b.ledger.owns(tb)&&b.take(out)&&out.value==9);
 // Source adapter still has one singleton instance, checked by actual fixture.
}
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    cpp.write_text(r'''
#include "at1_hse_owner_hooks.hpp"
#include <cassert>
int main(){namespace o=ps2::at1_hse_owner_hooks;
auto* singleton=&o::session;
assert(!o::enabled&&!o::session.has_receipt()&&o::session.completed_sequence()==0);
auto ticket=o::session.begin_reset(16);assert(o::session.complete_reset(ticket));
assert(&o::session==singleton&&o::session.owns(ticket));
o::invalidate();assert(&o::session==singleton&&!o::session.owns(ticket));}
''')
    subprocess.run(['g++','-std=c++20','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

def test_inventory():
    name='at1_hse_actor_session.hpp'
    assert (ROOT/'tools/build_windows.py').read_text().count("SLICE_NATIVE_SOURCES['native/"+name+"'] = 'runtime/include/"+name+"'")==1
    assert (ROOT/'tools/resource_profile.py').read_text().count("'native/"+name+"'")==1
    assert (ROOT/'tools/package_port.py').read_text().count("'"+name+"'")==2
    source=(ROOT/'native/at1_hse_owner_hooks.hpp').read_text()
    for field in ('ledger','retained','have_receipt','draw_sequence'):
        assert 'inline auto& '+field+'=' not in source
