"""Bounded retail line-metrics reducer against its actual original AOT loop."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
ROOT=Path(__file__).resolve().parents[2]

def test_native_text_layout_actual_aot(tmp_path):
    generated=os.environ.get('AT1_GENERATED')
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not generated or not elf.is_file():
        import pytest
        pytest.skip('original AT1_GENERATED and AT1_ELF required')
    sys.path.insert(0,str(ROOT/'tools'))
    import instrument_ui_text_units as hooks
    source=(Path(generated)/'unit_000C.cpp').read_text()
    transformed=hooks.instrument_text_layout(source)
    assert hooks.inverse_text_layout(transformed)==source
    for bad in (transformed, source.replace('L_00132D70:\n','L_00132D70:\n    c.budget -= 1;\n')):
        try:hooks.instrument_text_layout(bad)
        except ValueError:pass
        else:raise AssertionError('changed/duplicate layout instrumenter admitted')
    begin=source.index('L_00132D70:\n')
    end=source.index('    c.r[15].d[0] = ld8((c.r[29].w[0] + 28u));',begin)
    body=source[begin:end]
    assert hashlib.sha256(body.encode()).hexdigest() == '22a76667ea551e7020368817b2eacd9f36c8c54b70f7e228597938f21ede884e'
    native_body=transformed[transformed.index('L_00132D70:\n'):transformed.index('L_00132E24:\n')]
    # Count only successful actual production helper calls, not a parallel hook.
    native_body=native_body.replace('ps2::at1_text_layout::reduce(c)','ps2::reduce(c)')
    header=''
    for name,loop in [('original_aot',body),('native_aot',native_body)]:
        header+='namespace '+name+' { using namespace ps2; void run(Cpu &c) {\n'+loop+'L_00132E24:\n c.pc=0x132e24; return;\n}}\n'
    (tmp_path/'native_text_layout_aot.inc').write_text(header)
    binary=tmp_path/'test'
    cmd=['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-label',
         '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
         '-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
         str(ROOT/'tests/ui/native_text_layout_cpu.cpp'),'-o',str(binary)]
    build=subprocess.run(cmd,text=True,capture_output=True,timeout=90)
    assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([str(binary),str(elf)],text=True,capture_output=True,timeout=180,
                       env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode==0,run.stdout+run.stderr
    result=json.loads(run.stdout);assert result['cases']>=880 and result['native_reductions']>100
    print(run.stdout)
    if out:=os.environ.get('AGENT_OUT_DIR'):Path(out,'native-text-layout.json').write_text(json.dumps(result)+'\n')


def test_native_text_layout_delivery_inventory():
    sys.path.insert(0,str(ROOT/'tools'))
    import build_windows as build
    import package_port as package
    public='native/at1_text_layout.hpp'
    assert build.RU_NATIVE_SOURCES[public]==public
    assert 'at1_text_layout.hpp' in package.RU_NATIVE_FILES
    runtime=ROOT/'upstream/runtime'
    assert not (runtime/'runtime/include/at1_text_layout.hpp').exists()
    assert build._NATIVE_SOURCES.direct_native_source(ROOT,runtime,
        (runtime/'CMakeLists.txt').read_text(),public)==ROOT/public
