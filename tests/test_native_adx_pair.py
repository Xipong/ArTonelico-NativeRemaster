"""Real retail ADX sample-pair AOT differential; no playback device required."""
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_audio_units as hooks
sys.path.insert(0,str(ROOT/'tests'))
from audio_adapter_source import adapter_source, mutate_adapter


def test_native_adx_pair_production_binding_and_cpu(tmp_path):
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not raw or not elf.is_file():
        import pytest
        pytest.skip('AT1_GENERATED and AT1_ELF required for actual retail AOT differential')
    raw = Path(raw)
    binding = hooks.snapshot(raw, elf)
    output = tmp_path / 'instrumented'
    receipt = hooks.instrument(raw, output, elf, binding)
    assert receipt['hooks']['003BFEB8']['name'] == 'native_adx_pair'
    for pc,(unit,*_) in hooks.LOOP_HOOKS.items():
        assert (output/unit).read_text().count(f'ps2::at1_native_music::replacement_observe(c, 0x{pc:08X}u);')==1
    original = (raw / 'unit_00AF.cpp').read_text()
    native = (output / 'unit_00AF.cpp').read_text()
    line = '    if (ps2::at1_native_music::decode_adx_pair(c)) goto L_003BFF68;\n'
    assert native.count(line) == 1
    restored=native.replace('    if (ps2::at1_native_music::decode_adx_mono_block(c)) goto AT1_ADX_MONO_BLOCK_DONE;\n','').replace('AT1_ADX_MONO_BLOCK_DONE:\n','')
    assert restored.removeprefix('#include "at1_native_music.hpp"\n').replace(line, '') == original
    for ext,folder in [('cpp','src'),('hpp','include')]:
        assert (ROOT/f'native/at1_native_music.{ext}').read_bytes() == (ROOT/f'upstream/runtime/runtime/{folder}/at1_native_music.{ext}').read_bytes()
    a, b = original.index('L_003BFEB8:\n'), original.index('L_003BFF68:\n')
    end = original.index('    set32(c.r[10], c.r[10].w[0] + 1u);', b)
    # Extract only actual generated code; do not hand-author a reference decoder.
    inc = ''
    for name,body in [('original_pair',original[a:b]+'L_003BFF68: return;\n'),
                      ('original_loop',original[a:end]),
                      ('native_loop',native[native.index('L_003BFEB8:\n'):native.index('    set32(c.r[10], c.r[10].w[0] + 1u);',native.index('L_003BFF68:\n'))])]:
        inc += 'namespace '+name+' {using namespace ps2;void run(Cpu &c){'+body.replace('ps2::at1_native_music::decode_adx_pair(c)','ps2::pair(c)').replace('AT1_ADX_MONO_BLOCK_DONE:\n','')+'}}\n'
    (tmp_path/'native_adx_pair_aot.inc').write_text(inc)
    binary = tmp_path/'pair'
    cmd = [*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-unused-label',
           '-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
           str(ROOT/'tests/native_adx_pair_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(binary)]
    if os.environ.get('AT1_ADX_SANITIZE') == '1':
        cmd += ['-fsanitize=undefined','-fno-sanitize-recover=all']
    built = subprocess.run(cmd,capture_output=True,text=True,timeout=90)
    assert built.returncode == 0,built.stdout+built.stderr
    run = subprocess.run([str(binary),str(elf)],capture_output=True,text=True,timeout=180)
    assert run.returncode == 0,run.stdout+run.stderr
    import json
    result = json.loads(run.stdout)
    assert result['cases']==1307 and result['native_pairs']>1307 and result['preemptions']==30
    # A wrong cycle charge MUST be caught by the entire-CPU differential.
    mutant = tmp_path/'wrong-cost.cpp'
    mutant.write_text(mutate_adapter(ROOT,'c.budget-=38+','c.budget-=37+'))
    wrong = [str(mutant) if x==str(ROOT/'native/at1_native_music.cpp') else str(tmp_path/'wrong') if x==str(binary) else x for x in cmd]
    built = subprocess.run(wrong,capture_output=True,text=True,timeout=90)
    assert built.returncode == 0,built.stdout+built.stderr
    red = subprocess.run([str(tmp_path/'wrong'),str(elf)],capture_output=True,text=True,timeout=30)
    assert red.returncode==1 and 'ADX pair check' in red.stderr,red.stdout+red.stderr
    # Do not accept a generated source mutation, even with its own fresh inventory.
    broken=tmp_path/'broken';broken.mkdir()
    for name in binding['files']:
        if name=='unit_00AF.cpp':
            (broken/name).write_text(original.replace('L_003BFEB8:\n','L_003BFEB8:\n    c.budget -= 1;\n'))
        else:
            os.symlink((raw/name).resolve(),broken/name)
    try:
        hooks.instrument(broken,tmp_path/'refused',elf,hooks.snapshot(broken,elf))
    except ValueError:
        pass
    else:
        raise AssertionError('drifted decoder source was admitted')
    result.update(elf_leaf_sha256=hooks.ADX_PAIR_ELF_SHA256,aot_sha256=hooks.ADX_PAIR_AOT_SHA256,red_wrong_cost_exit=red.returncode)
    if os.environ.get('AGENT_OUT_DIR'):
        Path(os.environ['AGENT_OUT_DIR'],'native-adx-pair.json').write_text(json.dumps(result)+'\n')


def test_native_adx_pair_receipt_consumers():
    """Keep exporter and build receipt versions aligned with the producer."""
    import ast
    version = 'at1-audio-native-block-v8'
    for name in ('instrument_audio_units.py', 'build_windows.py', 'package_port.py'):
        source = (ROOT/'tools'/name).read_text()
        values = {node.value for node in ast.walk(ast.parse(source))
                  if isinstance(node, ast.Constant) and isinstance(node.value, str)}
        assert version in values
        assert 'at1-audio-passive-v1' not in values
    package = (ROOT/'tools/package_port.py').read_text()
    import re
    assert re.search(r"len\(transform.get\('hooks',\{\}\)\)!?=+\(\d+ if mode=='resource' else 37\)", package)
