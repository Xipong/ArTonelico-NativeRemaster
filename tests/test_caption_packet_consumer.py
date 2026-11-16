"""Source-pinned downstream caption consumer with actual retail resource accounting."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_texture_label_units as hook

def test_actual_caption_packet_consumer():
    raw=os.environ.get('AT1_GENERATED');elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    catalog=os.environ.get('AT1_CAPTION_CATALOG')
    if not raw or not catalog or not elf.is_file():
        import pytest
        pytest.skip('original ELF/AOT and exact user caption catalog required')
    raw=Path(raw);source=(raw/'unit_0005.cpp').read_text()
    # Exact existing production widescreen store wrappers, authenticated by the
    # unchanged complete 1147e8 AOT hash inside instrument_packet.
    for offset in (48,64):
        source=source.replace(f'st64((c.r[13].w[0] + {offset}u), c.r[14].d[0]);',
            f'st64((c.r[13].w[0] + {offset}u), ps2::at1_widescreen::session().panel_xyz(c.r[17].w[0], c.r[14].d[0]));')
    transformed=hook.instrument_packet(source)
    assert transformed.replace(hook.PACKET_INSERTION,'')==source
    try:hook.instrument_packet(transformed)
    except ValueError:pass
    else:raise AssertionError('double packet hook admitted')
    p,digest=hook.profile();header=hook.prefix(elf.read_bytes(),p,digest)
    def block(s,a,b):return s[s.index(f'L_{a:08X}:\n'):s.index(f'L_{b:08X}:\n')]
    resource=block((raw/'unit_0003.cpp').read_text(),0x10d908,0x10d980)
    header+='\nnamespace caption_aot { using namespace ps2; constexpr unsigned kMaxDepth=192;\n'
    header+='void unit_0003(Cpu &c,unsigned entry,unsigned depth){switch(entry){case 173:goto L_0010D908;case 175:goto L_0010D954;default:throw std::runtime_error("unexpected resource branch");}\n'+resource+'}\n'
    for unit in ('0001','0004'):
        header+='void unit_'+unit+'(Cpu &,unsigned,unsigned){throw std::runtime_error("unexpected flush/resource branch");}\n'
    for name,s in [('original',source),('native',transformed)]:
        header+='void run_'+name+'(Cpu &c){unsigned depth=0;\n'+block(s,0x1147e8,0x114a28)+'}\n'
    header+='}\n'
    with tempfile.TemporaryDirectory() as tmp:
        out=Path(tmp);(out/'caption_packet_aot.inc').write_text(header)
        cmd=['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-label',
             '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
             '-I'+str(out),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(ROOT/'tests/native_caption_packet_cpu.cpp'),'-o',str(out/'test')]
        built=subprocess.run(cmd,capture_output=True,text=True,timeout=90)
        assert built.returncode==0,built.stdout+built.stderr
        env=dict(os.environ,PS2_AT1_NATIVE_BATTLE_COMMANDS='1',PS2_AT1_NATIVE_BATTLE_NAMES='1',ASAN_OPTIONS='detect_leaks=0:halt_on_error=1')
        run=subprocess.run([str(out/'test'),str(elf),catalog],capture_output=True,text=True,env=env,timeout=90)
        assert run.returncode==0,run.stdout+run.stderr
        result=json.loads(run.stdout);assert result['accepted']==26
        print(run.stdout)
        if dest:=os.environ.get('AGENT_OUT_DIR'):Path(dest,'caption-packet-consumer.json').write_text(json.dumps(result)+'\n')
