
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os,subprocess
ROOT=Path(__file__).resolve().parents[3]
def test_epochs_sessions_and_transitions(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_owner_epoch.hpp"
#include <cassert>
#include "at1_hse_actor_session.hpp"
#include <array>

namespace epochs {
using namespace at1::hse_owner_epoch;
void run(){Ledger<2> ledger;assert(!ledger.current(16).epoch);
auto a=ledger.begin_reset(16);assert(a.epoch&&!ledger.owns(a));assert(ledger.complete_reset(a)&&ledger.owns(a));assert(!ledger.complete_reset(a));
auto b=ledger.begin_reset(16);assert(b.epoch>a.epoch&&!ledger.owns(a)&&!ledger.owns(b));assert(!ledger.complete_reset(a));assert(ledger.complete_reset(b));
auto c=ledger.begin_reset(32);assert(ledger.complete_reset(c));assert(!ledger.begin_reset(48).epoch&&ledger.owns(b)&&ledger.owns(c));
ledger.retire(16);assert(!ledger.owns(b));assert(!ledger.complete_reset(a)&&!ledger.complete_reset(b));
ledger.clear();assert(!ledger.owns(c));auto d=ledger.begin_reset(32);assert(d.epoch>c.epoch&&ledger.complete_reset(d));assert(!ledger.owns(c));
assert(!ledger.begin_reset(0).epoch&&!ledger.complete_reset({})&&!ledger.owns({}));
}
} // namespace epochs

namespace sessions {
struct Receipt{at1::hse_owner_epoch::Ticket actor{};unsigned value{};std::uint64_t draw_sequence{};};
using Session=at1::hse_actor_session::Session<Receipt>;
void run(){Session a,b;auto ta=a.begin_reset(16);assert(a.complete_reset(ta));
 auto tb=b.begin_reset(16);assert(b.complete_reset(tb));
 for(unsigned i=0;i<8;++i)assert(a.publish({ta,7,0}));
 for(unsigned i=0;i<10;++i)assert(b.publish({tb,9,0}));
 Receipt out{{123,456},55,0};assert(a.take(out)&&out.value==7&&!a.has_receipt());
 out.value=55;assert(!a.take(out)&&out.value==55);assert(b.has_receipt()&&b.completed_sequence()==10);
 assert(a.publish({ta,7,0}));auto replacement=a.begin_reset(16);assert(!a.take(out)&&out.value==55&&!a.has_receipt());
 assert(a.complete_reset(replacement));assert(!a.owns(ta));
 assert(a.publish({replacement,11,0}));const auto sequence=a.completed_sequence();a.invalidate();
 assert(!a.take(out)&&out.value==55&&a.completed_sequence()==sequence);
 auto newer=a.begin_reset(16);assert(newer.epoch>replacement.epoch);
 assert(b.owns(tb)&&b.take(out)&&out.value==9);
 // Source adapter still has one singleton instance, checked by actual fixture.
}
} // namespace sessions

namespace transitions {
struct Receipt{at1::hse_owner_epoch::Ticket actor{};std::uint64_t draw_sequence{};unsigned payload{};friend bool operator==(const Receipt&,const Receipt&)=default;};
struct Legacy{at1::hse_owner_epoch::Ledger<> ledger;Receipt retained{};std::uint64_t sequence{};bool have{};
 bool take(Receipt&out){if(!have)return false;have=false;if(!ledger.owns(retained.actor))return false;out=retained;return true;}};
template<class T> concept MutableFields=requires(T&t){t.ledger_;t.retained_;t.sequence_;t.available_;};
static_assert(!MutableFields<at1::hse_actor_session::Session<Receipt>>);
void run(){at1::hse_actor_session::Session<Receipt> s;Legacy old;std::array<at1::hse_owner_epoch::Ticket,4> tickets{};unsigned seed=17;
 for(unsigned n=0;n<10000;++n){seed=1664525u*seed+1013904223u;unsigned slot=(seed>>16)%4,address=16*(slot+1);switch(seed%9){
 case 0:{auto a=s.begin_reset(address),b=old.ledger.begin_reset(address);assert(a==b);tickets[slot]=a;break;}
 case 1:assert(s.complete_reset(tickets[slot])==old.ledger.complete_reset(tickets[slot]));break;
 case 2:s.retire(address);old.ledger.retire(address);break;
 case 3:s.clear_ownership();old.ledger.clear();break;
 case 4:s.discard_receipt();old.have=false;break;
 case 5:{Receipt value{tickets[slot],123,n};bool expected=old.sequence!=UINT64_MAX;if(expected){value.draw_sequence=++old.sequence;old.retained=value;old.have=true;}assert(s.publish({tickets[slot],123,n})==expected);break;}
 case 6:{Receipt a{{123,456},99,55},b=a;bool expected=old.have;if(expected)b=old.retained;assert(s.peek(a)==expected&&a==b);break;}
 case 7:{Receipt a{{123,456},99,55},b=a;assert(s.take(a)==old.take(b)&&a==b);break;}
 case 8:s.invalidate();old.ledger.clear();old.have=false;break;
 }
 const auto state=s.observe();assert(state.available==old.have&&state.retained==old.retained&&state.completed_sequence==old.sequence);
 for(unsigned i=0;i<4;++i){assert(s.current(16*(i+1))==old.ledger.current(16*(i+1)));assert(s.owns(tickets[i])==old.ledger.owns(tickets[i]));}
 }
 auto snapshot=s.observe();snapshot.retained.payload^=123;
 assert(snapshot.retained!=s.observe().retained); // value copy, no writable reference
 std::uint64_t full=UINT64_MAX;assert(!at1::hse_actor_session::detail::advance(full)&&full==UINT64_MAX);
 std::uint8_t small=0;for(unsigned i=1;i<=255;++i){assert(at1::hse_actor_session::detail::advance(small)&&small==i);}assert(!at1::hse_actor_session::detail::advance(small)&&small==255);
 static_assert(sizeof(decltype(s))==sizeof(Legacy));static_assert(alignof(decltype(s))==alignof(Legacy));
 static_assert(std::is_standard_layout_v<decltype(s)>);
}
} // namespace transitions

int main(){epochs::run();sessions::run();transitions::run();}
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

def test_owner_hook_singleton(tmp_path):
    cpp=tmp_path/'test.cpp';exe=tmp_path/'test'
    cpp.write_text(r'''
#include "at1_hse_owner_hooks.hpp"
#include <cassert>
int main(){namespace o=ps2::at1_hse_owner_hooks;
struct LegacyStorage{at1::hse_owner_epoch::Ledger<> ledger;o::Receipt retained{};std::uint64_t sequence{};bool available{};};
static_assert(sizeof(decltype(o::session))==sizeof(LegacyStorage));
static_assert(alignof(decltype(o::session))==alignof(LegacyStorage));
static_assert(std::is_standard_layout_v<decltype(o::session)>);
auto* singleton=&o::session;
assert(!o::is_enabled()&&!o::session.has_receipt()&&o::session.completed_sequence()==0);
auto ticket=o::session.begin_reset(16);assert(o::session.complete_reset(ticket));
assert(&o::session==singleton&&o::session.owns(ticket));
o::invalidate();assert(&o::session==singleton&&!o::session.owns(ticket));}
''')
    subprocess.run(['g++','-std=c++20','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

def test_inventory():
    name='at1_hse_actor_session.hpp'
    from native_header_delivery import check_resource_header
    check_resource_header(name)
    source=(ROOT/'native/at1_hse_owner_hooks.hpp').read_text()
    for field in ('ledger','retained','have_receipt','draw_sequence'):
        assert 'inline auto& '+field+'=' not in source

def test_source_order():
    source=(ROOT/'native/at1_hse_source_adapter.hpp').read_text()
    assert 'enabled_=false;session_.clear_ownership();reset_={};draw_={};session_.discard_receipt();' in source
    body=source.split('void draw_complete',1)[1].split('void draw_abort',1)[0]
    assert body.index('if(!session_.can_publish())')<body.index('read_output(')
    assert '++draw_sequence' not in source
