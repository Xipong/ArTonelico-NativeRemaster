"""Retail producer/flush + actual DMA delivery, with real catalog and SPR ABA oracle."""
from pathlib import Path
import os
import struct
import subprocess
import tempfile
import sys
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_texture_label_units as hook

def read_canvases(path):
    raw=Path(path).read_bytes()
    cursor=4
    rows=[]
    for _ in range(struct.unpack_from('<I',raw)[0]):
        geometry=struct.unpack_from('<iiIII',raw,cursor)
        _,_,width,height,scale=geometry
        cursor+=20
        size=width*height*scale*scale*4
        rows.append((geometry,raw[cursor:cursor+size]))
        cursor+=size
    assert cursor==len(raw)
    return rows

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
    flush = hook.instrument_flush((raw/'unit_0001.cpp').read_text())
    header+='void unit_000E(Cpu &c,unsigned e,unsigned){if(e!=163)throw std::runtime_error("unexpected finish");c.pc=c.r[31].w[0];}\n'
    header+='void unit_0001(Cpu &c,unsigned e,unsigned depth){if(e==0x106b6c)goto L_00106B6C;if(e!=259)throw std::runtime_error("unexpected flush");\n'
    header+=block(flush,0x10694c,0x106a0c)+block(flush,0x106b6c,0x106c68)+'}\n'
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
        # Exercise the released gate unchanged, never force-enable a test copy.
        h=(ROOT/'native/at1_texture_labels.hpp').read_text()
        assert 'scratch_packet_contract_verified = true' in h
        (out/'at1_texture_labels.hpp').write_text(h)
        cmd=['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-label','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(out),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/native_scratch_caption_cpu.cpp'),'-o',str(out/'test')]
        built=subprocess.run(cmd,capture_output=True,text=True,timeout=90);assert built.returncode==0,built.stdout+built.stderr
        env=dict(os.environ, PS2_AT1_NATIVE_BATTLE_COMMANDS='1', PS2_AT1_NATIVE_BATTLE_NAMES='1',
                 PS2_AT1_NATIVE_BATTLE_HEADINGS='1', PS2_AT1_NATIVE_BATTLE_STATS='1',
                 ASAN_OPTIONS='detect_leaks=0:halt_on_error=1')
        args=[str(out/'test'),str(elf),catalog]
        compare=os.environ.get('AT1_COMPARE_BATTLE_TEXT')=='1'
        target=os.environ.get('AT1_CAPTURE_CANVASES')
        # The actual packet fixture must request non-default stat strings.
        # Literal HP and MP are handled by the unchanged stock sprite.
        original = ROOT/'localization/ru-opening/battle.at1text'
        baseline_table = out/'baseline.at1text'
        baseline_table.write_text(original.read_text(encoding='utf-8')
            .replace('stat.hp\tHP','stat.hp\tОЗ').replace('stat.mp\tMP','stat.mp\tОМ'),encoding='utf-8')
        env['PS2_AT1_BATTLE_TEXT']=str(baseline_table)
        if compare:
            target=target or str(out/'baseline.bin')
        if target:args.append(target)
        run=subprocess.run(args,capture_output=True,text=True,env=env,timeout=90);assert run.returncode==0,run.stdout+run.stderr
        print(run.stdout)
        if compare:
            edited=out/'edited.at1text'
            edited.write_text('AT1BATTLE1\nbattle.command.attack\tУдар\nbattle.name.lyner\tЛайнёр\n'
                              'heading.commands\tВыбор\nstat.hp\tОЗ\nstat.mp\tМП\n',encoding='utf-8')
            env['PS2_AT1_BATTLE_TEXT']=str(edited)
            changed=out/'edited.bin'
            run=subprocess.run([*args[:3],str(changed)],capture_output=True,text=True,env=env,timeout=90)
            assert run.returncode==0,run.stdout+run.stderr
            baseline,override=map(read_canvases,(target,changed))
            assert len(baseline)==len(override)==63
            assert all(a[0]==b[0] for a,b in zip(baseline,override))
            changed_rows={i for i,(a,b) in enumerate(zip(baseline,override)) if a[1]!=b[1]}
            # Two SPR banks for ring Attack and both copies of the Lyner
            # sprite, plus heading, MP at both aspect paths and fractional names.
            assert changed_rows=={0,1,20,21,36,37,52,57,58,59,60,61,62}
            print('PASS typed attack, name, heading, and MP edits change only their real packet canvases')
