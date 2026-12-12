"""Bounded retail line-metrics reducer against its actual original AOT loop."""
import hashlib
import json
import os
from pathlib import Path
from aot_slices import block
from native_fixture_build import NativeProgram, SANITIZERS, WARNINGS, run_native
from native_compilation_fixture import assert_raw_mutations_rejected, compilation
from ui_source_oracle import ui_features
ROOT=Path(__file__).resolve().parents[2]

def test_native_text_layout_actual_aot(tmp_path):
    generated=os.environ.get('AT1_GENERATED')
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not generated or not elf.is_file():
        import pytest
        pytest.skip('original AT1_GENERATED and AT1_ELF required')
    admitted=compilation('text',raw=generated,elf=elf)
    source=admitted.original['unit_000C.cpp'].decode()
    emitted,_=ui_features(raw=generated,elf=elf)
    transformed=emitted['unit_000C.cpp'].decode()
    changed=source.replace('L_00132D70:\n','L_00132D70:\n    c.budget -= 1;\n')
    assert_raw_mutations_rejected(tmp_path, [('unit_000C.cpp', changed.encode())], raw=generated, elf=elf)
    begin=source.index('L_00132D70:\n')
    end=source.index('    c.r[15].d[0] = ld8((c.r[29].w[0] + 28u));',begin)
    body=source[begin:end]
    assert hashlib.sha256(body.encode()).hexdigest() == '22a76667ea551e7020368817b2eacd9f36c8c54b70f7e228597938f21ede884e'
    native_body = block(transformed, 0x132d70, 0x132e24)
    # Count only successful actual production helper calls, not a parallel hook.
    native_body=native_body.replace('ps2::at1_text_layout::reduce(c)','ps2::reduce(c)')
    header=''
    for name,loop in [('original_aot',body),('native_aot',native_body)]:
        header+='namespace '+name+' { using namespace ps2; void run(Cpu &c) {\n'+loop+'L_00132E24:\n c.pc=0x132e24; return;\n}}\n'
    (tmp_path/'native_text_layout_aot.inc').write_text(header)
    binary = NativeProgram(
        ('tests/ui/native_text_layout_cpu.cpp',), includes=(tmp_path, 'native', 'upstream/runtime/runtime/include'),
        flags=('-O1', '-g', *WARNINGS, '-Wno-unused-label', *SANITIZERS),
        compiler='g++', compiler_env=None, timeout=90,
    ).build(tmp_path / 'test')
    run = run_native(binary, elf, timeout=180, environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
    result = json.loads(run.stdout)
    assert result['cases'] >= 880 and result['native_reductions'] > 100
    if out := os.environ.get('AGENT_OUT_DIR'):
        Path(out, 'native-text-layout.json').write_text(json.dumps(result) + '\n')
