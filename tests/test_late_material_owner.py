"""Private runtime real GIF/queue + an operand slice from the exact retail AOT."""
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

import pytest

from test_pipe_material_census import ROOT, TOOLS, authored, pipe, predecessor_bytes
import instrument_late_material_owner as late


def test_late_material_owner(tmp_path):
    private = Path(os.getenv('AT1_PRIVATE_ROOT') or ROOT.parents[1]/'builds/ArTonelicoNative/private')
    elf = Path(os.getenv('AT1_EFFECT_DATA') or private/'game-data/retail-2f0a3fe2-components')/'boot.elf'
    aot = Path(os.getenv('AT1_PIPE_AOT_PREDECESSOR') or private/'generated/native-pc-retail-r3-20261118-v2')
    required = set(authored.SITES)|set(authored.SCOPES)|set(pipe.PINS)|{f'unit_{n}.cpp' for n in late.SITES}
    if not all(p.is_file() for p in (elf, *(aot/n for n in required))):
        pytest.skip('requires exact retail ELF and authored-effect AOT predecessor')
    root, prior = tmp_path/'private', tmp_path/'prior'
    prior.mkdir()
    edits = pipe.inputs(ROOT,late_reader=True)
    for directory in (late.RT+'include',late.RT+'src','upstream/runtime/engine/include'):
        shutil.copytree(ROOT/directory,root/directory)
    for name, (before, _) in edits.items():
        target=root/name
        target.parent.mkdir(parents=True,exist_ok=True)
        target.write_text(before)
    patch=subprocess.check_output([sys.executable,TOOLS/'instrument_pipe_material_census.py',ROOT,'--late-reader'])
    subprocess.run(['git','apply','--check'],cwd=root,input=patch,check=True)
    subprocess.run(['git','apply'],cwd=root,input=patch,check=True)
    assert all((root/path).read_text()==after for path,(_,after) in edits.items())
    original_labels = aot/'at1-texture-label-instrumentation.json'
    binding = json.loads(original_labels.read_text()) if original_labels.is_file() else None
    for name in required:
        (prior/name).write_bytes(predecessor_bytes(aot,name,binding))
    legacy = aot/'unit_0009.cpp'
    raw = elf.read_bytes()
    text = legacy.read_text()
    image = pipe.authenticate_elf(raw)
    m = late.unit_sites(text,image,late.SITES['0009'])[0x126af0]
    with pytest.raises(ValueError,match='(?:operand|inventory) drift'):
        late.unit_sites(text[:m.start()] + m[0].replace(' + 16u',' + 20u') + text[m.end():],
                        image,late.SITES['0009'])
    receipt, output = tmp_path/'binding.json', tmp_path/'aot-out'
    command=[sys.executable,root/pipe.COMPOSER]
    options=['--qualification','--elf',elf,'--input',prior,'--binding',receipt]
    env = {**os.environ,'PYTHONPATH':str(TOOLS)}
    subprocess.run([*command,'snapshot',*options],env=env,check=True,timeout=120)
    subprocess.run([*command,'apply',*options,'--output',output],env=env,check=True,timeout=120)
    bound=json.loads(receipt.read_text())
    assert bound['late_material_instrumenter_sha256']==sha256((TOOLS/'instrument_late_material_owner.py').read_bytes()).hexdigest()
    assert sum((output/f'unit_{n}.cpp').read_text().count('::observe_material(c,') for n in late.SITES)==59
    assert not ({'unit_0005.cpp','unit_0006.cpp','unit_0007.cpp'} & bound['units'].keys())
    scoped=(output/'unit_0009.cpp').read_text()
    actual = re.findall(r'    \{ const auto at1_bound_desc[^}]+0x126AF4u[^}]+\}', scoped)
    assert len(actual)==1 and 'ld64' in actual[0] and 'st64' in actual[0]
    (tmp_path/'late_owner_writer.inc').write_text(actual[0])
    gif=(root/late.GIF).read_text()
    (tmp_path/'late_owner_walk.inc').write_text(gif[gif.index('struct Path {'):gif.index('// In the path argument')])
    rt=root/late.RT
    exe=tmp_path/'late-owner'
    cc=[*shlex.split(os.getenv('CXX','clang++')),'-std=c++20','-mavx2','-O1',
        '-I'+str(rt/'include'),'-I'+str(rt/'include/ps2'),'-I'+str(rt/'src'),'-I'+str(rt/'src/gs'),'-I'+str(tmp_path)]
    # Compile both edited real translation units, not only the extracted walker.
    for file in (late.GIF,late.DMAC):
        subprocess.run([*cc,'-fsyntax-only',root/file],check=True,timeout=120)
    subprocess.run([*cc,'-pthread','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    ROOT/'tests/late_material_owner_cpu.cpp',root/late.QUEUE,'-o',exe],check=True,timeout=120)
    on, off = [subprocess.run([exe],env={**env,'AT1_LATE_MATERIAL_OWNER':w},check=True,
                               text=True,capture_output=True,timeout=20) for w in ('31426:31433,33149:33152','')]
    assert on.stdout==off.stdout and not off.stderr
    records = [dict(x.split('=',1) for x in line.split()[1:]) for line in on.stderr.splitlines()]
    assert [r['owner'] for r in records]==['aot','unknown','unknown','aot','aot']
    for r in (records[0],records[3]):
        assert (r['id'],r['pc'],r['generation'],r['ready_ee'],r['ready_caller'])==('263','126af4','9','31443','123ab8')
    assert records[0]['pos']==records[1]['pos'] and (records[0]['off'],records[1]['off'])==('16','48')
    assert (records[4]['id'],records[4]['generation'])==('267','0') and records[4]['tex0']==records[3]['tex0']
