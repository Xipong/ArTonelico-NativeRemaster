from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_source_state(tmp_path):
    source = tmp_path / 'source_state.cpp'
    source.write_text(r'''
#include "at1_hse_owner_hooks.hpp"
#include <cassert>
#include <type_traits>
namespace o=ps2::at1_hse_owner_hooks;
int main() {
 static_assert(std::is_same_v<decltype(o::SourceState{}.reset),o::Reset>);
 static_assert(std::is_same_v<decltype(o::SourceState{}.draw),o::Draw>);
 o::SourceState a,b;
 assert(!a.ram&&!a.ram_bytes&&!a.enabled&&!a.reset.ticket.address&&!a.draw.owner);
 const std::uint8_t bytes[]{1,2,3,4};
 a.ram=bytes;a.ram_bytes=sizeof(bytes);a.enabled=true;
 a.reset={{16,7},32,0x100000005ULL};
 a.draw={64,128,0x200000009ULL,{80,11},{},true};
 const auto copied=a;
 a={};
 assert(!a.ram&&!a.enabled&&!a.reset.ticket.epoch&&!a.draw.admitted);
 assert(!b.ram&&!b.ram_bytes&&!b.enabled&&!b.reset.ticket.address&&!b.draw.owner);
 assert(copied.ram==bytes&&copied.ram_bytes==4&&copied.enabled);
 assert(copied.reset.ticket.epoch==7&&copied.reset.ra==0x100000005ULL);
 assert(copied.draw.actor.epoch==11&&copied.draw.ra==0x200000009ULL);
 assert(bytes[0]==1&&bytes[3]==4); // Borrowing does not own/reset RAM.
 assert(&o::ram==&o::source_state.ram&&&o::ram_bytes==&o::source_state.ram_bytes);
 assert(&o::enabled==&o::source_state.enabled&&&o::reset==&o::source_state.reset&&&o::draw==&o::source_state.draw);
 assert(!o::enabled&&!o::ram&&!o::ram_bytes&&!o::draw.owner&&!o::reset.ticket.address);
 auto* adapter=&o::source_state;auto* session=&o::session;
 o::source_state=copied;
 auto ticket=o::session.begin_reset(16);assert(o::session.complete_reset(ticket));
 assert(o::session.publish({ticket,0,{},{},0}));
 o::invalidate();
 assert(&o::source_state==adapter&&&o::session==session);
 assert(o::ram==bytes&&o::ram_bytes==4); // Existing invalidate retains borrowed mapping.
 assert(!o::enabled&&!o::reset.ticket.address&&!o::draw.owner);
 assert(!o::session.owns(ticket)&&!o::session.has_receipt()&&o::session.completed_sequence()==1);
 assert(o::configure(nullptr,0,false));
 assert(!o::ram&&!o::ram_bytes&&!o::enabled);
 assert(o::session.completed_sequence()==1);
}
''')
    exe=tmp_path/'source_state'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
