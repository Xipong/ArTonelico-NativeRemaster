"""Retail producer/flush + actual DMA delivery, with real catalog and SPR ABA oracle."""
from pathlib import Path
import os
import subprocess
import tempfile
import sys
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_texture_label_units as hook

def test_native_scratch_caption():
    from test_gpu_present_ack import scope
    raw=os.environ.get('AT1_GENERATED');elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'));catalog=os.environ.get('AT1_CAPTION_CATALOG')
    if not raw or not catalog or not elf.is_file():
        import pytest
        pytest.skip('retail ELF/AOT and exact caption catalog required')
    raw=Path(raw);source=(raw/'unit_0005.cpp').read_text()
    for off in (48,64):
        source=source.replace(f'st64((c.r[13].w[0] + {off}u), c.r[14].d[0]);',f'st64((c.r[13].w[0] + {off}u), ps2::at1_widescreen::session().panel_xyz(c.r[17].w[0], c.r[14].d[0]));')
    transformed=hook.instrument_packet(source)
    p,digest=hook.profile();header=hook.prefix(elf.read_bytes(),p,digest)
    def block(s,a,b):return s[s.index(f'L_{a:08X}:\n'):s.index(f'L_{b:08X}:\n')]
    header+='\nnamespace caption_aot { using namespace ps2; constexpr unsigned kMaxDepth=192;\n'
    header+='void unit_008F(Cpu &,unsigned,unsigned);\n'
    header+='void unit_008B(Cpu &c,unsigned e,unsigned){if(e!=123)throw std::runtime_error("unexpected syscall");c.pc=c.r[31].w[0];}\n'
    header+='void unit_0001(Cpu &c,unsigned e,unsigned depth){if(e!=259)throw std::runtime_error("unexpected flush");\n'+block(hook.instrument_flush((raw/'unit_0001.cpp').read_text()),0x10694c,0x106a0c)+'}\n'
    header+='void unit_008F(Cpu &c,unsigned e,unsigned depth){if(e==227){c.r[2]=c.r[4];c.pc=c.r[31].w[0];return;}if(e==219||e==253||e==132){c.pc=c.r[31].w[0];return;}if(e!=239)throw std::runtime_error("unexpected DMA helper");\n'+block((raw/'unit_008F.cpp').read_text(),0x33f840,0x33f8b8)+'}\n'
    header+='void unit_0003(Cpu &c,unsigned entry,unsigned depth){switch(entry){case173:goto L_0010D908;case175:goto L_0010D954;default:throw std::runtime_error("resource branch");}\n'.replace('case173','case 173').replace('case175','case 175')+block((raw/'unit_0003.cpp').read_text(),0x10d908,0x10d980)+'}\n'
    header+='void unit_0004(Cpu &,unsigned,unsigned){throw std::runtime_error("unexpected resource branch");}\n'
    for name,s in [('original',source),('native',transformed)]:header+='void run_'+name+'(Cpu&c){unsigned depth=0;\n'+block(s,0x1147e8,0x114a28)+'}\n'
    header+='}\n'
    dma=(ROOT/'upstream/runtime/runtime/src/dmac.cpp').read_text()
    with tempfile.TemporaryDirectory() as tmp:
        out=Path(tmp);(out/'caption_packet_aot.inc').write_text(header)
        (out/'actual_dma.inc').write_text(scope(dma,'void deliver(int ch,')+'\n')
        (out/'caption_impl.inc').write_text((ROOT/'native/at1_texture_labels.cpp').read_text())
        # Exercise the candidate while the released gate stays CLOSED. This is
        # the only deliberate test change, not a substituted producer body.
        h=(ROOT/'native/at1_texture_labels.hpp').read_text().replace('scratch_packet_contract_verified = false','scratch_packet_contract_verified = true')
        (out/'at1_texture_labels.hpp').write_text(h)
        cmd=['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-label','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(out),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/native_scratch_caption_cpu.cpp'),'-o',str(out/'test')]
        built=subprocess.run(cmd,capture_output=True,text=True,timeout=90);assert built.returncode==0,built.stdout+built.stderr
        env=dict(os.environ,PS2_AT1_NATIVE_BATTLE_COMMANDS='1',PS2_AT1_NATIVE_BATTLE_NAMES='1',ASAN_OPTIONS='detect_leaks=0:halt_on_error=1')
        args=[str(out/'test'),str(elf),catalog]
        if target:=os.environ.get('AT1_CAPTURE_CANVASES'):args.append(target)
        run=subprocess.run(args,capture_output=True,text=True,env=env,timeout=90);assert run.returncode==0,run.stdout+run.stderr
        print(run.stdout)
