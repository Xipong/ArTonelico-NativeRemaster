"""Execute pinned original sync control flow, with explicit MMIO boundaries."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import subprocess
import pytest
from native_fixture_build import core_includes
from test_native_animation_timing import ROOT, source_unit


def test_viewer_wait_consumers(tmp_path):
    generated = os.environ.get('AT1_SYSTEM_MENU_GENERATED')
    if not generated:
        pytest.skip('requires private original AT1_SYSTEM_MENU_GENERATED')
    generated = Path(generated)
    source = (ROOT/'tests/native_animation_timing.cpp').read_text().split('namespace gen {')[0]
    source = source.replace('bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}', 'bool preempt(Cpu&){return true;}\nvoid breakpoint(Cpu&,unsigned){throw std::runtime_error("breakpoint");}\nunsigned scan=0,polls=0,acks=0; bool event=false;')
    source = source.replace('auto ld32(unsigned a){return load<std::uint32_t>(a);}', 'auto ld32(unsigned a){if(a==0x10000000)return scan;if(a==0x1000f000){++polls;return event?4u:0u;}return load<std::uint32_t>(a);}')
    source = source.replace('void st32(unsigned a,std::uint32_t v){store(a,v);}', 'void st32(unsigned a,std::uint32_t v){if(a==0x1000f000){assert(v==4);++acks;return;}store(a,v);}')
    source += '''namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192;unsigned waits=0;
void original_wait(Cpu&,unsigned,unsigned);
void unit_0001(Cpu&c,unsigned e,unsigned d){assert(e==285);++waits;c.pc=c.r[31].w[0];}
void unit_008F(Cpu&c,unsigned e,unsigned){assert(e==132);c.pc=c.r[31].w[0];}
void unit_0093(Cpu&c,unsigned e,unsigned){assert(e==9||e==11);set32(c.r[2],0);c.pc=c.r[31].w[0];}
'''
    body = source_unit(generated/'unit_0001.cpp','0001',0x106aa8,0x106b50,'5f4c35c74d301fa1bcff07597cf0f92f113c2a9adbe44ebd94943347f2058027')
    source += body.replace('void unit_0001(', 'void original_wait(', 1)
    source += source_unit(generated/'unit_0090.cpp','0090',0x343570,0x343600,'4e60247d337259e8f59e3a12aabe5517aab5e0fe134d90e1db6e8aefdb7b0fbf')
    source += '''}
int main(){using namespace ps2;
 for(unsigned target:{0u,1u,2u,3u})for(unsigned elapsed:{0u,1u,261u,262u,263u,524u,1024u}){
  Cpu c{};scan=elapsed;gen::waits=0;set32(c.r[29],0x1f00000);set32(c.r[28],0x20000);set32(c.r[16],0x10000);st64(0x1f00010,0xdeadbeef);st32(0x10048,target);st32(0x10024,10);c.budget=100000;
  gen::original_wait(c,271,0);unsigned accounted=(elapsed+261)/262;unsigned padded=std::max(accounted,target);
  assert(gen::waits==(target>accounted?target-accounted:0)+(target?1:0));
  assert(ld32(0x10044)==padded&&ld32(0x10024)==10+padded&&ld32(0x20000-32392)==0);assert(c.pc==0xdeadbeef);
 }
 Cpu c{};set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);c.budget=-1;event=false;gen::unit_0090(c,347,0);
 assert((c.pc&~kUnwind)==0x3435b0&&polls==1&&acks==1); // blocked, not returned to viewer
 event=true;c.budget=100000;gen::unit_0090(c,350,0);
 assert(c.pc==0xdeadbeef&&polls==2&&acks==2&&c.r[29].w[0]==0x1f00000);
 std::cout<<"actual viewer wait arithmetic and blocked/resumed VBlank poll PASS; MMIO event supplied by fixture\\n";
}
'''
    path=tmp_path/'wait.cpp';path.write_text(source);binary=tmp_path/'wait'
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'tests'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),*('-I'+str(path) for path in core_includes()),str(path),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
