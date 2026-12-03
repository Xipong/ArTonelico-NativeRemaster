"""Live actor registry queries against source-pinned actual AOT and lifecycle."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
ROOT=Path(__file__).resolve().parents[3]

def test_native_scene_registry_actual_aot(tmp_path):
    generated=os.environ.get('AT1_GENERATED')
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not generated or not elf.is_file():
        import pytest
        pytest.skip('original AT1_GENERATED and AT1_ELF required')
    sys.path.insert(0,str(ROOT/'tools'))
    import instrument_resource_units as hooks
    from game_source_bindings import ElfImage
    caller = hooks.ACTOR_INDEX_CALLER[0]
    files = {name: (Path(generated)/name).read_bytes() for name in (hooks.SCENE_OWNER, hooks.ACTOR_DEBUG_OWNER, caller)}
    image = ElfImage(elf.read_bytes())
    hooks.validate_actor_membership(files, image)
    bad_caller = files[caller].replace(b'L_001C7BC8:\n', b'L_001C7BC8:\n    c.budget -= 1;\n', 1)
    import pytest
    with pytest.raises(ValueError, match='indexed lookup caller drift'):
        hooks.validate_actor_membership({**files, caller: bad_caller}, image)
    source = files[hooks.SCENE_OWNER].decode()
    transformed=hooks.instrument_scene_registry(source)
    for bad in (transformed,source.replace('L_001AF104:\n','L_001AF104:\n    c.budget -= 1;\n')):
        try:hooks.instrument_scene_registry(bad)
        except ValueError:pass
        else:raise AssertionError('changed/duplicate scene instrumentation admitted')
    header = ''
    for name,text in [('original_aot',source),('native_aot',transformed)]:
        # Compare actual source registrars and consumers. Guest functions beyond
        # their interface are controlled to expose callback order and yields.
        spans = ((0x1aed48,0x1aed8c),(0x1aee1c,0x1aef68),(0x1af0a8,0x1af444),
                 (0x1afa44,0x1afae0))
        body = '\n'.join(hooks.block(text, a, b) for a,b in spans)
        body = re.sub(
            r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
            r'call(c, \1);', body)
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
    binary=tmp_path/'test'
    cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-label',
         '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
         '-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
         '-I'+str(ROOT/'upstream/runtime/engine/include'),
         str(ROOT/'tests/rendering/geometry/native_scene_registry_cpu.cpp'),'-o',str(binary)]
    build=subprocess.run(cmd,text=True,capture_output=True,timeout=90)
    assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([str(binary)],text=True,capture_output=True,timeout=180,
                       env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode==0,run.stdout+run.stderr
    result=json.loads(run.stdout);assert result['queries']>=400 and result['callbacks']>=15
    print(run.stdout)
    if out:=os.environ.get('AGENT_OUT_DIR'):Path(out,'native-scene-registry.json').write_text(json.dumps(result)+'\n')


def test_scene_registry_header_delivery():
    from native_header_delivery import check_resource_header
    check_resource_header('at1_scene_registry.hpp')
