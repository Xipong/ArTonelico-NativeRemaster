"""Unbound caption calls must preserve the original guest and host behavior."""
import os
from pathlib import Path
import subprocess
import tempfile

from ui_native_ownership import assert_exported_native_sources

ROOT = Path(__file__).resolve().parents[2]

def test_unbound_caption_calls_preserve_native_source():
    source = r'''
#include "at1_texture_labels.hpp"
#include <cstring>
#include <iostream>
#include <vector>
namespace ps2 { unsigned char g_ram[kRamSize]{}; unsigned char g_spr[kScratchpadSize]{};
bool g_watch_on=false;unsigned g_watch_base=0,g_watch_end=0;
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
std::uint64_t slow_ld64(std::uint32_t){std::abort();}
}
unsigned submits=0;
bool submit(const at1::native_ui::Canvas&){++submits;return true;}
int main(){
 using namespace ps2;using namespace at1_texture_labels;
 at1::native_ui::install(submit,nullptr);Binding binding{};Cpu c{};
 std::fill_n(reinterpret_cast<unsigned char*>(&c),sizeof c,0xff);std::memset(g_ram,0xa5,kRamSize);
 const Cpu saved=c;std::vector<unsigned char> before(g_ram,g_ram+kRamSize);
 for(int budget:{-1,0,100000}){
  c=saved;c.budget=budget;const Cpu original=c;
  screen_source::Draw draw;draw.count=2;
  if(draw_source(c,binding,draw) || draw.canvas || std::memcmp(&c,&original,sizeof c) ||
     std::memcmp(g_ram,before.data(),kRamSize) || submits)return 1;
 }
 std::cout<<"PASS unbound caption calls: source retained, zero submit/CPU/RAM changes\n";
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
    assert_exported_native_sources('at1_texture_labels.cpp', 'at1_texture_labels.hpp')
