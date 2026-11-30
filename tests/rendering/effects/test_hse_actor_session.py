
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
}
} // namespace sessions

namespace transitions {
struct Receipt{at1::hse_owner_epoch::Ticket actor{};std::uint64_t draw_sequence{};unsigned payload{};friend bool operator==(const Receipt&,const Receipt&)=default;};
void run(){
 at1::hse_actor_session::Session<Receipt> session;
 Receipt out{{123,456},99,55};
 unsigned seed=17;
 std::uint64_t previous_sequence=0;
 for(unsigned cycle=0;cycle<10000;++cycle){
  seed=1664525u*seed+1013904223u;
  const auto owner=16*((seed>>16)%4+1);
  auto ticket=session.begin_reset(owner);
  assert(ticket.epoch&&!session.owns(ticket));
  assert(session.complete_reset(ticket)&&session.owns(ticket));
  assert(session.publish({ticket,0,cycle}));
  Receipt preview{};assert(session.peek(preview));
  assert(preview.actor==ticket&&preview.payload==cycle&&preview.draw_sequence>previous_sequence);
  previous_sequence=preview.draw_sequence;
  // Observation cannot consume the receipt or modify the eventual payload.
  preview.payload^=123;
  if(seed&1){
   assert(session.take(out)&&out.actor==ticket&&out.payload==cycle);
   const auto before=out;assert(!session.take(out)&&out==before);
  }else{
   auto replacement=session.begin_reset(owner);
   assert(!session.owns(ticket));
   const auto before=out;assert(!session.take(out)&&out==before);
   assert(session.complete_reset(replacement));
   assert(session.publish({replacement,0,cycle+1}));
   assert(session.take(out)&&out.actor==replacement&&out.payload==cycle+1);
   previous_sequence=out.draw_sequence;
  }
  session.invalidate();
  assert(!session.owns(ticket)&&!session.has_receipt());
 }
}
} // namespace transitions

int main(){epochs::run();sessions::run();transitions::run();}
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

def test_owner_hook_invalidation_revokes_receipts(tmp_path):
    cpp=tmp_path/'test.cpp';exe=tmp_path/'test'
    cpp.write_text(r'''
#include "at1_hse_owner_hooks.hpp"
#include <cassert>
int main(){namespace o=ps2::at1_hse_owner_hooks;
assert(!o::is_enabled()&&!o::session.has_receipt()&&o::session.completed_sequence()==0);
auto ticket=o::session.begin_reset(16);assert(o::session.complete_reset(ticket));
assert(o::session.owns(ticket));
assert(o::session.publish({ticket,16,{},{{4,5,6}},0}));
o::invalidate();assert(!o::session.owns(ticket));
o::Receipt out;out.owner_address=99;assert(!o::take(out)&&out.owner_address==99);
}
''')
    subprocess.run(['g++','-std=c++20','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

def test_inventory():
    name='at1_hse_actor_session.hpp'
    from native_header_delivery import check_resource_header
    check_resource_header(name)
