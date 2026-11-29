"""Provisional packet copies require the actual enclosing wrapper receipt."""
import os,subprocess
from test_native_hse_owner_hooks import test_hse_owner_hooks as prepare,ROOT,hooks

def test_provisional_wrapper(tmp_path):
    prepare(tmp_path)
    s=(tmp_path/'owner-hooks.cpp').read_text();once=hooks.replace_once
    s='#include "at1_hse_provisional_ranges.hpp"\n'+s
    s=once(s,'namespace gen {using namespace ps2;', '''namespace ps2 {
using Pending=at1::hse_provisional_ranges::Pending;using Batch=at1::hse_provisional_ranges::Batch;using Identity=at1::hse_provisional_ranges::Identity;
std::uint64_t submission_sequence=0;Pending pending;bool track=false;unsigned append_at=0;Batch completed;
void range_begin(Cpu&c){if(!track)return;assert(!append_at&&c.r[18].w[0]==0x13000);append_at=c.r[13].w[0];assert(append_at<=ram.size()&&112<=ram.size()-append_at);}
void range_end(Cpu&c){if(!track)return;assert(append_at&&c.r[18].w[0]==0x13000&&ld32(0xae0000-5696)==append_at+112);assert(pending.append(append_at,{ram.data()+append_at,112}));append_at=0;}
}
namespace gen {using namespace ps2;''')
    s=once(s,'L_00126790:\n','L_00126790:\n    range_begin(c);\n')
    s=once(s,'L_00126ABC:\n','L_00126ABC:\n    if(track)throw std::runtime_error("unsupported rotated provisional range");\n')
    s=once(s,'L_00126EA0:\n','L_00126EA0:\n    range_end(c);\n')
    s=once(s,'captured.insert(captured.end(),ram.begin()+at,ram.begin()+end);', '''if(track&&end!=at){assert(!append_at);assert(pending.submit(at1::hse_provisional_ranges::SourceKind::hse_path3_packet,at,{ram.data()+at,end-at},++submission_sequence));assert(!pending.take(at1_hse_owner_hooks::session.current(0x13000),completed));}
 captured.insert(captured.end(),ram.begin()+at,ram.begin()+end);''')
    # The last take inside submit above must still fail until all ranges are
    # present; the final flush occurs after wrapper confirmation, so check only
    # pre-completion submissions here, and assert success explicitly afterward.
    s=once(s,'bool track=false;unsigned append_at=0;', 'bool track=false,wrapper_done=false;unsigned append_at=0;')
    s=once(s,'assert(!pending.take(at1_hse_owner_hooks::session.current(0x13000),completed));','if(!wrapper_done)assert(!pending.take(at1_hse_owner_hooks::session.current(0x13000),completed));')
    s=once(s,'configure(x,x!=320);wrapper();', '''configure(x,x!=320);track=hook_on;wrapper_done=false;
  if(track)assert(pending.begin({at1_hse_owner_hooks::session.current(object),owner,at1_hse_owner_hooks::session.completed_sequence()+1}));wrapper();''')
    marker='assert(at1_hse_owner_hooks::take(receipt)==hook_on);'
    s=once(s,marker,marker+'''
  if(track){assert(!pending.take(at1_hse_owner_hooks::session.current(object),completed));assert(pending.confirm({receipt.actor,receipt.owner_address,receipt.draw_sequence}));wrapper_done=true;assert(!pending.take(at1_hse_owner_hooks::session.current(object),completed));}
''')
    marker='gen::unit_0001(c,259,0);assert(c.pc==saved_ra);'
    s=once(s,marker,marker+'''
  if(track){assert(pending.take(at1_hse_owner_hooks::session.current(object),completed)&&completed.count==13);
   std::size_t cursor=0,index=0;const auto&stream=gen::captured;while(cursor<stream.size()){
    assert(stream.size()-cursor>=16);std::uint64_t lo,hi;std::memcpy(&lo,stream.data()+cursor,8);std::memcpy(&hi,stream.data()+cursor+8,8);
    const auto loops=lo&32767,flg=(lo>>58)&3,nreg=((lo>>60)&15)?((lo>>60)&15):16;assert(flg!=3);const auto words=flg==0?loops*nreg:flg==1?(loops*nreg+1)/2:loops;
    assert(words<=65536&&16+words*16<=stream.size()-cursor);if(lo==0x60bb400000008001ull){assert(hi==0xffffffffff434316ull&&words==6&&index<completed.count);assert(!std::memcmp(completed.sprites[index++].bytes.data(),stream.data()+cursor,112));}cursor+=16+words*16;}
   assert(index==13);assert(!pending.take(at1_hse_owner_hooks::session.current(object),completed));}track=false;
''')
    cpp=tmp_path/'provisional.cpp';cpp.write_text(s);exe=tmp_path/'provisional'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    for active in (False,True):
        env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'};env.pop('AT1_PRIVATE_HSE_HOOKS',None)
        if active:env['AT1_PRIVATE_HSE_HOOKS']='1'
        subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env=env)
