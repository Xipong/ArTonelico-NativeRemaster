"""Live actor registry queries against source-pinned actual AOT and lifecycle."""
import json
import os
from pathlib import Path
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
    source=(Path(generated)/'unit_002B.cpp').read_text()
    transformed=hooks.instrument_scene_registry(source)
    assert hooks.inverse_scene_registry(transformed)==source
    for bad in (transformed,source.replace('L_001AF104:\n','L_001AF104:\n    c.budget -= 1;\n')):
        try:hooks.instrument_scene_registry(bad)
        except ValueError:pass
        else:raise AssertionError('changed/duplicate scene instrumentation admitted')
    def block(text,a,b):return text[text.index(f'L_{a:08X}:\n'):text.index(f'L_{b:08X}:\n')]
    header=''
    for name,text in [('original_aot',source),('native_aot',transformed)]:
        body=block(text,0x1af104,0x1af194).replace('ps2::at1_scene_registry::query(c,','ps2::query(c,')
        header+='namespace '+name+' { using namespace ps2; void run(Cpu &c) {switch(c.pc){'
        header+=''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in (0x1af104,0x1af114,0x1af14c,0x1af15c))
        header+='default:throw std::runtime_error("unexpected scene continuation");}\n'+body+'}}\n'
    header+='namespace lifecycle { using namespace ps2; void register_actor(Cpu &c) { if (c.pc==0x1aee28) goto L_001AEE28;\n'+block(source,0x1aee1c,0x1aee6c)+'}\n}\n'
    (tmp_path/'native_scene_registry_aot.inc').write_text(header)
    binary=tmp_path/'test'
    cmd=['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-label',
         '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
         '-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
         str(ROOT/'tests/rendering/geometry/native_scene_registry_cpu.cpp'),'-o',str(binary)]
    build=subprocess.run(cmd,text=True,capture_output=True,timeout=90)
    assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([str(binary),str(elf)],text=True,capture_output=True,timeout=180,
                       env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode==0,run.stdout+run.stderr
    result=json.loads(run.stdout);assert result['cases']>=400 and result['native_queries']>100
    print(run.stdout)
    if out:=os.environ.get('AGENT_OUT_DIR'):Path(out,'native-scene-registry.json').write_text(json.dumps(result)+'\n')


def test_scene_registry_delivery_inventory():
    import hashlib
    sys.path.insert(0,str(ROOT/'tools'))
    import build_windows as build
    import package_port as package
    import resource_profile as profiles
    name='native/at1_scene_registry.hpp'
    assert build.SLICE_NATIVE_SOURCES[name]==name
    assert 'at1_scene_registry.hpp' in package.SLICE_NATIVE_FILES
    canonical=ROOT/name
    assert not (ROOT/'upstream/runtime/runtime/include'/canonical.name).exists()
    runtime=ROOT/'upstream/runtime'
    assert build._NATIVE_SOURCES.direct_native_source(ROOT,runtime,(runtime/'CMakeLists.txt').read_text(),name)==canonical
    assert profiles.adapter_sources(ROOT)[name]==hashlib.sha256(canonical.read_bytes()).hexdigest()
