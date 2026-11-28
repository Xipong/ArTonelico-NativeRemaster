"""Real retail ADX sample-pair AOT differential; no playback device required."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_audio_units as hooks
sys.path.insert(0,str(ROOT/'tests'))
from audio_adapter_source import adapter_source, mutate_adapter


def test_native_adx_stereo_block_production_binding_and_cpu(tmp_path):
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not raw or not elf.is_file():
        import pytest
        pytest.skip('AT1_GENERATED and AT1_ELF required for actual retail AOT differential')
    raw = Path(raw)
    binding = hooks.snapshot(raw, elf)
    output = tmp_path / 'instrumented'
    receipt = hooks.instrument(raw, output, elf, binding)
    assert receipt['hooks']['003C0418']['name'] == 'native_adx_stereo_block'
    original = (raw / 'unit_00B0.cpp').read_text()
    native = (output / 'unit_00B0.cpp').read_text()
    line = '    if (ps2::at1_native_music::decode_adx_stereo_block(c)) goto AT1_ADX_STEREO_BLOCK_DONE;\n'
    assert native.count(line) == 1
    restored=native.replace(line,'').replace('AT1_ADX_STEREO_BLOCK_DONE:\n','').replace('    if (ps2::at1_native_music::decode_adx_stereo_pair(c)) goto L_003C0658;\n','')
    assert restored.removeprefix('#include "at1_native_music.hpp"\n') == original
    for ext,folder in [('cpp','src'),('hpp','include')]:
        assert (ROOT/f'native/at1_native_music.{ext}').read_bytes() == (ROOT/f'upstream/runtime/runtime/{folder}/at1_native_music.{ext}').read_bytes()
    start = 'L_003C0418:\n'
    end = '    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));'
    inc = ''
    for name,source in [('original_block',original),('native_block',native)]:
        body = source[source.index(start):source.index(end,source.index(start))]
        body = body.replace('ps2::at1_native_music::decode_adx_stereo_block(c)','ps2::pair(c)')
        inc += 'namespace '+name+' {using namespace ps2;void run(Cpu &c){'+body+'L_003C06AC: return;}}\n'
    (tmp_path/'native_adx_stereo_block_aot.inc').write_text(inc)
    binary = tmp_path/'pair'
    cmd = [*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-unused-label',
           '-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
           str(ROOT/'tests/audio/native_adx_stereo_block_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(binary)]
    if os.environ.get('AT1_ADX_SANITIZE') == '1':
        cmd += ['-fsanitize=undefined','-fno-sanitize-recover=all']
    built = subprocess.run(cmd,capture_output=True,text=True,timeout=90)
    assert built.returncode == 0,built.stdout+built.stderr
    run = subprocess.run([str(binary),str(elf)],capture_output=True,text=True,timeout=180)
    assert run.returncode == 0,run.stdout+run.stderr
    import json
    result = json.loads(run.stdout)
    assert result['cases']==549 and result['native_blocks']==536 and result['preemptions']>0
    # A wrong cycle charge MUST be caught by the entire-CPU differential.
    mutant = tmp_path/'wrong-cost.cpp'
    mutant.write_text(mutate_adapter(ROOT,'c.budget-=52+16*87+3*int(l.clipped_samples+r.clipped_samples);',
                                    'c.budget-=51+16*87+3*int(l.clipped_samples+r.clipped_samples);'))
    wrong = [str(mutant) if x==str(ROOT/'native/at1_native_music.cpp') else str(tmp_path/'wrong') if x==str(binary) else x for x in cmd]
    built = subprocess.run(wrong,capture_output=True,text=True,timeout=90)
    assert built.returncode == 0,built.stdout+built.stderr
    red = subprocess.run([str(tmp_path/'wrong'),str(elf)],capture_output=True,text=True,timeout=30)
    assert red.returncode==1 and 'stereo block check' in red.stderr,red.stdout+red.stderr
    # Do not accept a generated source mutation, even with its own fresh inventory.
    broken=tmp_path/'broken';broken.mkdir()
    for name in binding['files']:
        if name=='unit_00B0.cpp':
            (broken/name).write_text(original.replace('L_003C0418:\n','L_003C0418:\n    c.budget -= 1;\n'))
        else:
            os.symlink((raw/name).resolve(),broken/name)
    try:
        hooks.instrument(broken,tmp_path/'refused',elf,hooks.snapshot(broken,elf))
    except ValueError:
        pass
    else:
        raise AssertionError('drifted decoder source was admitted')
    result.update(elf_leaf_sha256=hooks.STEREO_BLOCK_ELF_SHA256,aot_sha256=hooks.STEREO_BLOCK_AOT_SHA256,red_wrong_cost_exit=red.returncode)
    if os.environ.get('AGENT_OUT_DIR'):
        Path(os.environ['AGENT_OUT_DIR'],'native-adx-stereo-block.json').write_text(json.dumps(result)+'\n')

