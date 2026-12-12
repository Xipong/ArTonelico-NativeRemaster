"""Live actor registry queries against source-pinned actual AOT and lifecycle."""
import json
import os
from pathlib import Path
import re

from native_compilation_fixture import assert_raw_mutations_rejected, planned_sources
from native_fixture_build import NativeProgram, SANITIZERS, WARNINGS, run_native
from rendering.geometry.geometry_probe import ASAN, retarget_boundary, HERE, INCLUDES, original_inputs
from aot_stage import source_block as block


def test_native_scene_registry_actual_aot(tmp_path):
    generated, elf = original_inputs()
    caller, owner = 'unit_0031.cpp', 'unit_002B.cpp'
    files = {name: (generated / name).read_bytes() for name in (owner, caller)}
    bad_caller = files[caller].replace(b'L_001C7BC8:\n', b'L_001C7BC8:\n    c.budget -= 1;\n', 1)
    assert bad_caller != files[caller]
    mutations = [(caller, bad_caller)]
    source = files[owner].decode()
    transformed = planned_sources(generated, elf, ('resource',))[owner]
    for bad in (transformed,source.replace('L_001AF104:\n','L_001AF104:\n    c.budget -= 1;\n')):
        mutations.append((owner, bad.encode()))
    assert_raw_mutations_rejected(tmp_path, mutations, raw=generated, elf=elf)
    header = ''
    for name,text in [('original_aot',source),('native_aot',transformed)]:
        # Compare actual source registrars and consumers. Guest functions beyond
        # their interface are controlled to expose callback order and yields.
        spans = ((0x1aed48,0x1aed8c),(0x1aee1c,0x1aef68),(0x1af104,0x1af444),
                 (0x1afa44,0x1afae0))
        body = '\n'.join(block(text, a, b) for a,b in spans)
        body = retarget_boundary(body, 'call')
        # The following two reset loops belong to separate room owners.
        body = body.replace('L_001AEE1C:', 'L_001AED8C:\n'
                            'c.pc=ld32(c.r[29].w[0]); c.r[29].w[0]+=16; return;\nL_001AEE1C:')
        header += f'namespace {name} {{ using namespace ps2; void run(Cpu &c);\n'
        header += ('void call(Cpu &c, unsigned pc) { if (pc==0x1af194) { c.pc=pc; run(c); } '
                   'else fixture::callback(c, pc); }\n'
                   'void run(Cpu &c) { switch(c.pc) {\n')
        labels = set(re.findall(r'^L_([0-9A-F]{8}):', body, re.M))
        entries = set(re.findall(r'^    case \d+u: goto L_([0-9A-F]{8});', text, re.M))
        header += ''.join(f'case 0x{pc}:goto L_{pc};\n' for pc in sorted(entries & labels))
        header += 'default:throw std::runtime_error("unexpected actor continuation");}\n'+body+'}}\n'
    (tmp_path/'native_scene_registry_aot.inc').write_text(header)
    program = NativeProgram(
        (HERE / 'native_scene_registry_cpu.cpp',), (tmp_path, *INCLUDES),
        ('-O1', '-g', *WARNINGS, '-Wno-unused-label', *SANITIZERS), compiler='g++', timeout=90,
    )
    run = run_native(program.build(tmp_path / 'test'), environment=ASAN, timeout=180)
    result = json.loads(run.stdout)
    assert result['queries'] >= 400 and result['callbacks'] >= 15
    if out := os.environ.get('AGENT_OUT_DIR'):
        Path(out, 'native-scene-registry.json').write_text(json.dumps(result) + '\n')
