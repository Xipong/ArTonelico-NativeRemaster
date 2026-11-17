from pathlib import Path
import hashlib, os, subprocess
import pytest
ROOT=Path(__file__).resolve().parents[1]
SOURCE=r'''
#include "at1_hse_source_adapter.hpp"
#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>
namespace o=ps2::at1_hse_owner_hooks;
namespace c=at1::hse_hook_contexts;
using S=at1::hse_actor_session::Session<o::Receipt>;
template<class T> void store(std::vector<std::uint8_t>&ram,std::uint32_t at,T value){assert(at+sizeof(T)<=ram.size());std::memcpy(ram.data()+at,&value,sizeof(value));}
int main(int argc,char**argv){
 S session;o::SourceAdapter adapter(session);unsigned reads=0;
 auto reset=[&]()noexcept{++reads;return c::ResetCall{};};
 auto entry=[&]()noexcept{++reads;return c::OwnerEntry{};};
 auto phase=[&]()noexcept{++reads;return c::OwnerPhase{};};
 adapter.reset_begin(reset);adapter.reset_complete(reset);adapter.draw_begin(entry);adapter.draw_admit(phase);adapter.draw_complete(phase);adapter.draw_abort();
 assert(reads==0&&!adapter.is_enabled()&&!adapter.memory().data);
 if(argc==1)return 0;
 assert(argc==2);std::ifstream file(argv[1],std::ios::binary);assert(file);
 const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(file)),{});
 assert(elf.size()==9974324&&0x1000+9938616<=elf.size());
 std::vector<std::uint8_t> ram(32u<<20);std::memcpy(ram.data()+0x100000,elf.data()+0x1000,9938616);
 constexpr std::uint32_t owner=0x10000,actor=owner+16,sp=0x1f00000;
 constexpr std::uint64_t ra=0x100000005ULL;
 store(ram,owner+o::OwnerLayout::flags,o::OwnerLayout::drawable_flag);
 store<std::uint8_t>(ram,owner+o::OwnerLayout::alpha,128);
 store<std::uint32_t>(ram,owner+o::OwnerLayout::resource,0x20000);
 store<std::uint16_t>(ram,owner+o::OwnerLayout::output_x,321);
 store<std::uint16_t>(ram,owner+o::OwnerLayout::output_y,224);
 store<std::uint32_t>(ram,owner+o::OwnerLayout::output_z,100);
 store(ram,sp-8,ra);
 assert(adapter.configure(ram.data(),ram.size(),true));
 auto old=session.begin_reset(actor);assert(session.complete_reset(old));assert(session.publish({old,owner,{},{},0}));
 auto begin_reset=[&]()noexcept{++reads;assert(!session.has_receipt()&&!adapter.pending_draw().owner);return c::ResetCall{actor,sp,ra};};
 adapter.reset_begin(begin_reset);assert(reads==1&&!session.owns(old));
 auto complete_reset=[&]()noexcept{++reads;assert(!session.current(actor).epoch);return c::ResetCall{actor,sp,ra};};
 adapter.reset_complete(complete_reset);assert(reads==2&&session.current(actor).epoch);
 const auto ticket=session.current(actor);assert(session.publish({ticket,owner,{},{},0}));
 auto begin_draw=[&]()noexcept{++reads;assert(!session.has_receipt()&&!adapter.pending_draw().owner);return c::OwnerEntry{owner,sp,ra};};
 adapter.draw_begin(begin_draw);assert(reads==3&&adapter.pending_draw().owner==owner&&!adapter.pending_draw().admitted);
 auto admit=[&]()noexcept{++reads;assert(adapter.pending_draw().owner==owner&&!adapter.pending_draw().admitted);return c::OwnerPhase{owner,sp-32,0};};
 adapter.draw_admit(admit);assert(reads==4&&adapter.pending_draw().admitted);
 auto complete=[&]()noexcept{++reads;assert(!session.has_receipt()&&!adapter.pending_draw().owner);return c::OwnerPhase{owner,sp-32,at1::hse_source_calls::draw_return_site};};
 adapter.draw_complete(complete);assert(reads==5&&session.has_receipt());
 o::Receipt receipt;assert(adapter.take(receipt)&&receipt.actor==ticket&&receipt.owner_address==owner);
 assert((receipt.output_xyz==std::array<std::uint32_t,3>{321,224,100}));
 // An empty pending scope still reads the phase at the old point, then refuses.
 adapter.draw_admit(phase);assert(reads==6&&!adapter.pending_draw().admitted);
 adapter.draw_complete(phase);assert(reads==7&&!session.has_receipt());
 // Reentrant reset invalidates BEFORE evaluating the second context getter.
 adapter.reset_begin(begin_reset);const auto before=reads;
 adapter.reset_begin(reset);assert(reads==before&&!adapter.is_enabled()&&!session.current(actor).epoch);
 assert(adapter.configure(ram.data(),ram.size(),true));
 adapter.reset_begin(begin_reset);adapter.reset_complete(complete_reset);
 adapter.draw_begin(begin_draw);const auto before_draw=reads;
 adapter.draw_begin(entry);assert(reads==before_draw&&!adapter.is_enabled()&&!adapter.pending_draw().owner);
 // Live code drift invalidates before any lazy context read, and is not rearmed.
 assert(adapter.configure(ram.data(),ram.size(),true));ram[0x125c00]^=1;
 const auto before_drift=reads;adapter.reset_begin(reset);assert(reads==before_drift&&!adapter.is_enabled());
 ram[0x125c00]^=1;adapter.reset_begin(reset);assert(reads==before_drift&&!adapter.is_enabled());
}
'''
@pytest.fixture(scope='module')
def binary(tmp_path_factory):
    tmp=tmp_path_factory.mktemp('cpu-free-adapter');cpp=tmp/'test.cpp';cpp.write_text(SOURCE);exe=tmp/'test'
    # Deliberately no runtime/host include directories or CPU stub.
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    return exe

def test_cpu_free_disabled(binary):
    subprocess.run([str(binary)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    core=(ROOT/'native/at1_hse_source_adapter.hpp').read_text()
    assert 'const Cpu' not in core and 'registers::' not in core and 'at1_hse_register_bridge' not in core

def test_private_read_order(binary):
    path=os.environ.get('AT1_ELF')
    if not path:pytest.skip('private pinned ELF required for enabled source-signature gate')
    data=Path(path).read_bytes();assert hashlib.sha256(data).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    subprocess.run([str(binary),path],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

def test_delivery():
    name='at1_hse_source_adapter.hpp'
    assert (ROOT/'tools/build_windows.py').read_text().count("SLICE_NATIVE_SOURCES['native/"+name+"'] = 'runtime/include/"+name+"'")==1
    assert (ROOT/'tools/resource_profile.py').read_text().count("'native/"+name+"'")==1
    assert (ROOT/'tools/package_port.py').read_text().count("'"+name+"'")==2
    hooks=(ROOT/'native/at1_hse_owner_hooks.hpp').read_text()
    assert '#include "'+name+'"' in hooks
    assert hooks.count('[&c]()noexcept{return registers::')==5
