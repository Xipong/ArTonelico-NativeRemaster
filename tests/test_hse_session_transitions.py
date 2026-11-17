from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_transitions(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_actor_session.hpp"
#include <cassert>
#include <array>
struct Receipt{at1::hse_owner_epoch::Ticket actor{};std::uint64_t draw_sequence{};unsigned payload{};friend bool operator==(const Receipt&,const Receipt&)=default;};
struct Legacy{at1::hse_owner_epoch::Ledger<> ledger;Receipt retained{};std::uint64_t sequence{};bool have{};
 bool take(Receipt&out){if(!have)return false;have=false;if(!ledger.owns(retained.actor))return false;out=retained;return true;}};
template<class T> concept MutableFields=requires(T&t){t.ledger_;t.retained_;t.sequence_;t.available_;};
static_assert(!MutableFields<at1::hse_actor_session::Session<Receipt>>);
int main(){at1::hse_actor_session::Session<Receipt> s;Legacy old;std::array<at1::hse_owner_epoch::Ticket,4> tickets{};unsigned seed=17;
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
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

def test_source_order():
    source=(ROOT/'native/at1_hse_owner_hooks.hpp').read_text()
    assert 'enabled=false;session.clear_ownership();reset={};draw={};session.discard_receipt();' in source
    body=source.split('inline void draw_complete',1)[1].split('inline void draw_abort',1)[0]
    assert body.index('if(!session.can_publish())')<body.index('read_output(')
    assert '++draw_sequence' not in source
