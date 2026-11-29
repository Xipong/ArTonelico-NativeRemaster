"""Observed EE-store lifetime from actual completed append to immutable delivery."""
import os,subprocess
from pathlib import Path
from test_native_hse_dma_hooks import test_hse_dma_hooks as prepare,ROOT,hooks

def test_hse_ee_revisions(tmp_path):
    prepare(tmp_path)
    expected=[(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]
    once=hooks.replace_once
    h=(ROOT/'native/at1_hse_dma_hooks.hpp').read_text()
    h='#include "at1_hse_write_revisions.hpp"\n'+h
    h=once(h,'inline ranges::Pending pending;',r'''
inline at1::hse_write_revisions::Ledger writes;
struct Observed {unsigned address{};at1::hse_write_revisions::Stamp stamp{};bool sent{};};
inline std::array<Observed,64> observed{};inline unsigned observed_count=0;
inline bool observe_append(unsigned at){if(observed_count==observed.size())return false;auto&r=observed[observed_count];r={};r.address=at;if(!writes.watch(at,112,r.stamp))return false;++observed_count;return true;}
inline bool observe_submit(unsigned at,std::size_t size){
 for(unsigned i=0;i<observed_count;++i){auto&r=observed[i];if(!r.sent&&r.address<at+size&&at<r.address+112&&!writes.unchanged(r.stamp))return false;}
 for(unsigned i=0;i<observed_count;++i){auto&r=observed[i];if(!r.sent&&r.address>=at&&r.address+112<=at+size)r.sent=true;}return true;
}
inline ranges::Pending pending;''')
    h=once(h,'pending.cancel();identity={};','pending.cancel();writes.cancel();observed_count=0;identity={};')
    h=once(h,'active=pending.begin(identity);if(active)valid();','active=pending.begin(identity);if(active&&!writes.begin())cancel();if(active)valid();')
    h=once(h,' append_address=append_sp=0;\n',' if(!observe_append(at)){cancel();return;}\n append_address=append_sp=0;\n')
    h=once(h,'if(!normal||live_libraries||append_address||!pending.submit(', 'if(!normal||live_libraries||append_address||!observe_submit(address,bytes.size())||!pending.submit(')
    (tmp_path/'at1_hse_dma_hooks.hpp').write_text(h)
    s=(tmp_path/'dma-hooks.cpp').read_text()
    s=once(s,'template<class T>void store(unsigned a,T v){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);std::memcpy(&ram[a],&v,sizeof v);}', 'template<class T>void store(unsigned a,T v){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);at1_hse_dma_hooks::writes.written(a,sizeof v);std::memcpy(&ram[a],&v,sizeof v);}')
    s=once(s,'const bool hook_on=std::getenv("AT1_PRIVATE_HSE_HOOKS")!=nullptr;','const bool hook_on=std::getenv("AT1_PRIVATE_HSE_HOOKS")!=nullptr;const char*write_mode=std::getenv("AT1_PRIVATE_HSE_WRITE");')
    marker='gen::unit_0001(c,259,0);assert(c.pc==saved_ra);'
    s=once(s,marker,r'''
  assert(at1_hse_dma_hooks::observed_count==13);
  const auto last_address=at1_hse_dma_hooks::observed[12].address;
  if(write_mode&&std::string(write_mode)=="before")st32(last_address,ld32(last_address));
  if(write_mode&&std::string(write_mode)=="raw-before"){const auto same=ld32(last_address);std::memcpy(ram.data()+last_address,&same,4);}
 '''+marker+r'''
  if(write_mode&&std::string(write_mode)=="after")st32(last_address,ld32(last_address));
''')
    cpp=tmp_path/'ee-linked.cpp';cpp.write_text(s);exe=tmp_path/'ee-linked'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    for mode in (None,'before','after','raw-before'):
        env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','AT1_PRIVATE_HSE_HOOKS':'1'};env.pop('AT1_PRIVATE_HSE_DENY',None);env.pop('AT1_PRIVATE_HSE_WRITE',None)
        if mode:env['AT1_PRIVATE_HSE_WRITE']=mode
        if mode=='before':env['AT1_PRIVATE_HSE_DENY']='ee-before'
        subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env=env)
        if mode!='before':assert [(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]==expected
