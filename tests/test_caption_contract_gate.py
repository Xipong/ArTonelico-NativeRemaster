"""Unsafe published caption seam must fall back before any guest/host effects."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

def test_caption_contract_gate():
    source = r'''
#include "at1_texture_labels.hpp"
#include <cstring>
#include <iostream>
#include <vector>
namespace ps2 { unsigned char g_ram[kRamSize]{}; unsigned char g_spr[kScratchpadSize]{};
bool g_watch_on=false;unsigned g_watch_base=0,g_watch_end=0; }
unsigned submits=0;
bool submit(const at1::native_ui::Canvas&){++submits;return true;}
int main(){
 using namespace ps2;using namespace at1_texture_labels;
 static_assert(!draw_contract_verified);
 at1::native_ui::install(submit,nullptr);Binding binding{};Cpu c{};
 std::fill_n(reinterpret_cast<unsigned char*>(&c),sizeof c,0xff);std::memset(g_ram,0xa5,kRamSize);
 const Cpu saved=c;std::vector<unsigned char> before(g_ram,g_ram+kRamSize);
 for(unsigned pc:{0x118b58u,0x116690u,0u})for(int budget:{-1,0,100000}){
  c=saved;c.budget=budget;const Cpu original=c;
  if(draw(c,binding,pc)!=0 || std::memcmp(&c,&original,sizeof c) ||
     std::memcmp(g_ram,before.data(),kRamSize) || submits)return 1;
 }
 if(counters().loaded || counters().submitted || counters().matched)return 2;
 std::cout<<"PASS 9 quarantined caption calls: original fallback, zero submit/CPU/RAM changes\n";
}
'''
    source = '#include "ps2/memory.hpp"\n' + source
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp);(p/'test.cpp').write_text(source)
        command=['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-ffunction-sections','-fdata-sections',
                 '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-Wl,--gc-sections',
                 '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
                 str(p/'test.cpp'),str(ROOT/'native/at1_texture_labels.cpp'),'-o',str(p/'test')]
        built=subprocess.run(command,capture_output=True,text=True,timeout=90)
        assert built.returncode==0,built.stdout+built.stderr
        env=dict(os.environ,PS2_AT1_NATIVE_LABELS='intentionally-nonexistent.at1labels',
                 PS2_AT1_NATIVE_BATTLE_COMMANDS='1',PS2_AT1_NATIVE_BATTLE_NAMES='1',
                 ASAN_OPTIONS='detect_leaks=0:halt_on_error=1')
        result=subprocess.run([str(p/'test')],capture_output=True,text=True,env=env,timeout=30)
        assert result.returncode==0,result.stdout+result.stderr
        print(result.stdout)
    for ext,folder in (('cpp','src'),('hpp','include')):
        assert (ROOT/f'native/at1_texture_labels.{ext}').read_bytes()==(ROOT/f'upstream/runtime/runtime/{folder}/at1_texture_labels.{ext}').read_bytes()
