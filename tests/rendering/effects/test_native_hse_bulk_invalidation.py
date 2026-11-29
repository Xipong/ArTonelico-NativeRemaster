"""Actual HSE receipt rejects observed same-value CDVD write; isolated glue only."""
import os,subprocess
from pathlib import Path
from test_native_hse_dma_hooks import test_hse_dma_hooks as prepare,ROOT,hooks

def test_hse_bulk_invalidation(tmp_path):
    prepare(tmp_path)
    expected=[(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]
    once=hooks.replace_once
    header=(ROOT/'native/at1_hse_dma_hooks.hpp').read_text()
    header='#include <memory>\n#include "at1_bulk_write_epoch.hpp"\n'+header
    header=once(header,'inline ranges::Pending pending;','inline ranges::Pending pending;\ninline std::uint64_t bulk_stamp=0;')
    header=once(header,'pending.cancel();identity={};','pending.cancel();bulk_stamp=0;identity={};')
    header=once(header,'if(!observation::enabled()){cancel();return false;}','if(!observation::enabled()||!at1_bulk_write_epoch::unchanged(bulk_stamp)){cancel();return false;}')
    header=once(header,'active=pending.begin(identity);if(active)valid();','active=pending.begin(identity);bulk_stamp=at1_bulk_write_epoch::snapshot();if(active)valid();')
    (tmp_path/'at1_hse_dma_hooks.hpp').write_text(header)
    s=(tmp_path/'dma-hooks.cpp').read_text()
    s=once(s,'assert(at1_hse_owner_hooks::configure(ram.data(),ram.size(),hook_on));','''assert(at1_hse_owner_hooks::configure(ram.data(),ram.size(),hook_on));
 const char*bulk_mode=std::getenv("AT1_PRIVATE_HSE_DENY");
 at1_bulk_write_epoch::configure_at_quiescent_boundary(!(bulk_mode&&std::string(bulk_mode)=="epoch-off"));''')
    # Keep the actual read_to_ee body, adapting only the fixture's vector RAM symbol.
    source=(ROOT/'upstream/runtime/runtime/src/iop/cdvdfsv.cpp').read_text()
    signature='void read_to_ee(';assert source.count(signature)==1
    start=source.index(signature);end=source.index('{',start)+1;depth=1
    while depth:
        depth+=(source[end]=='{')-(source[end]=='}');end+=1
    body=source[start:end];assert body.count('ps2::g_ram')==1
    body=body.replace('ps2::g_ram','ps2::ram.data()')
    fixture=r'''
namespace ps2 {inline constexpr unsigned kRamSize=32u<<20;inline void watch_span(unsigned,unsigned,const char*){}}
namespace fixture_bulk {
struct Job {unsigned a,b,c;};
std::unique_ptr<std::uint8_t[]> await_disc_read(const Job &) { return {}; }
namespace disc {constexpr unsigned kSector=2048;inline unsigned destination=0;
template<class Sink>bool read_native_movie(unsigned,unsigned,Sink){return false;}
template<class Sink>bool read_native_bytes(std::uint64_t,std::size_t bytes,Sink sink){assert(!ps2::at1_bulk_write_epoch::snapshot());std::vector<std::uint8_t> same(ps2::ram.begin()+destination,ps2::ram.begin()+destination+bytes);sink(0,same.data(),same.size());return true;}
void read(unsigned,unsigned,void*){throw std::runtime_error("unexpected buffered fixture path");}}
'''+body+r'''
void same_value_transfer(){disc::destination=0x1e00000;const std::vector<std::uint8_t> before(ps2::ram.begin()+disc::destination,ps2::ram.begin()+disc::destination+2048);read_to_ee({0,1,disc::destination});assert(!std::memcmp(before.data(),ps2::ram.data()+disc::destination,2048));}
}
'''
    s=once(s,'namespace gen {using namespace ps2;',fixture+'\nnamespace gen {using namespace ps2;')
    marker='gen::unit_0001(c,259,0);assert(c.pc==saved_ra);'
    s=once(s,marker,'''if(bulk_mode&&std::string(bulk_mode)=="bulk")fixture_bulk::same_value_transfer();
 if(bulk_mode&&std::string(bulk_mode)=="epoch-change")at1_bulk_write_epoch::configure_at_quiescent_boundary(true);
 '''+marker)
    cpp=tmp_path/'bulk-linked.cpp';cpp.write_text(s);exe=tmp_path/'bulk-linked'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    for denied in (None,'bulk','epoch-off','epoch-change'):
        env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','AT1_PRIVATE_HSE_HOOKS':'1'};env.pop('AT1_PRIVATE_HSE_DENY',None)
        if denied:env['AT1_PRIVATE_HSE_DENY']=denied
        subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env=env)
        if denied is None:assert [(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]==expected
