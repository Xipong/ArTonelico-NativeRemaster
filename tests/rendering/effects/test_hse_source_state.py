from pathlib import Path
import os
import subprocess
ROOT=Path(__file__).resolve().parents[3]

def test_source_state(tmp_path):
    source=tmp_path/'adapter.cpp'
    source.write_text(r'''
#include "at1_hse_owner_hooks.hpp"
#include <cassert>
#include <type_traits>
namespace o=ps2::at1_hse_owner_hooks;
using Session=at1::hse_actor_session::Session<o::Receipt>;
template<class T> concept ExposesState=requires(T t){t.ram_;t.enabled_;t.draw_;t.reset_;t.session_;};
static_assert(!ExposesState<o::SourceAdapter>);
static_assert(!std::is_copy_constructible_v<o::SourceAdapter>);
static_assert(!std::is_move_constructible_v<o::SourceAdapter>);
static_assert(!std::is_constructible_v<o::SourceAdapter,Session&&>);
int main(){
 Session first,second;o::SourceAdapter a(first),b(second);
 assert(!a.is_enabled()&&!a.memory().data&&!a.memory().size&&!a.pending_draw().owner);
 assert(!b.is_enabled()&&!b.memory().data);
 const std::uint8_t bytes[]{1,2,3,4};
 auto ta=first.begin_reset(16);assert(first.complete_reset(ta));assert(first.publish({ta,0,{},{},0}));
 auto tb=second.begin_reset(16);assert(second.complete_reset(tb));assert(second.publish({tb,0,{},{},0}));
 assert(a.configure(bytes,sizeof(bytes),false));
 assert(a.memory().data==bytes&&a.memory().size==4&&!a.is_enabled());
 assert(!first.owns(ta)&&!first.has_receipt()&&first.completed_sequence()==1);
 assert(second.owns(tb)&&second.has_receipt()&&second.completed_sequence()==1&&!b.memory().data);
 auto copied=a.pending_draw();copied.owner=123;copied.admitted=true;
 assert(!a.pending_draw().owner&&!a.pending_draw().admitted);
 auto borrowed=a.memory();borrowed.data=nullptr;assert(a.memory().data==bytes);
 unsigned reads=0;
 auto reset=[&]()noexcept{++reads;return at1::hse_hook_contexts::ResetCall{};};
 auto entry=[&]()noexcept{++reads;return at1::hse_hook_contexts::OwnerEntry{};};
 auto phase=[&]()noexcept{++reads;return at1::hse_hook_contexts::OwnerPhase{};};
 a.reset_begin(reset);a.reset_complete(reset);a.draw_begin(entry);a.draw_admit(phase);a.draw_complete(phase);a.draw_abort();assert(reads==0);
 assert(!a.pending_draw().owner&&first.completed_sequence()==1&&second.owns(tb));
 o::Receipt out;out.owner_address=55;assert(!a.take(out)&&out.owner_address==55);
 a.invalidate();assert(a.memory().data==bytes&&a.memory().size==4&&!a.is_enabled());
 assert(bytes[0]==1&&bytes[3]==4&&second.owns(tb));
 assert(!a.configure(bytes,sizeof(bytes),true));assert(!a.is_enabled());
 assert(!o::is_enabled()&&!o::memory().data&&!o::pending_draw().owner);
 auto* singleton=&o::source_adapter;auto* native=&o::session;
 assert(o::configure(bytes,sizeof(bytes),false));
 assert(o::memory().data==bytes&&o::source_adapter.memory().data==bytes);
 o::invalidate();assert(&o::source_adapter==singleton&&&o::session==native);
 assert(o::memory().data==bytes&&!o::is_enabled());
 assert(o::configure(nullptr,0,false)&&!o::memory().data);
}
''')
    exe=tmp_path/'adapter'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    hooks=(ROOT/'native/at1_hse_owner_hooks.hpp').read_text()
    for field in ('ram','ram_bytes','enabled','reset','draw'):
        assert 'inline auto& '+field+'=' not in hooks
    assert 'inline constinit SourceAdapter source_adapter{session};' in hooks
