"""Production-instrumented retail memset versus original AOT, no game run."""
import json
from hashlib import sha256
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from native_compilation_fixture import compilation, assert_raw_mutations_rejected
from aot_slices import block

OWNER = 'unit_00B5.cpp'
MEMSET_ELF_SHA256 = '09c7829fb0e061976495f53e07fa77cde5f74607c3657deb18319097cf4a51be'


def test_native_memset_actual_aot_and_production_binding(tmp_path):
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not raw or not elf.is_file():
        import pytest
        pytest.skip('AT1_GENERATED and original AT1_ELF required; run_portable.py --aot supplies both')
    raw = Path(raw)
    product = compilation('resource', raw=raw, elf=elf)
    original = product.original[OWNER].decode()
    native = product.files[OWNER].decode()
    # The executable differential below checks the whole CPU/RAM result,
    # continuation, ordered accesses and rejects changed source input.
    # Original body/cost changes and instrumented code cannot enter as raw translation.
    files = product.original
    bad = dict(files)
    bad[OWNER] = original.replace('L_003D5BB8:\n', 'L_003D5BB8:\n    c.budget -= 1;\n', 1).encode()
    wrong_entry = dict(files)
    wrong_entry[OWNER] = original.replace(
        'case 160u: goto L_003D5BDC;', 'case 160u: goto L_003D5BB8;', 1).encode()
    assert_raw_mutations_rejected(tmp_path,
        [(OWNER, candidate[OWNER]) for candidate in (bad, wrong_entry, product.files)], raw=raw, elf=elf)
    declarations = 'using namespace ps2;\nvoid run(Cpu &c) { switch(c.pc) {'
    declarations += ''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in
                            (0x3d5b7c, 0x3d5bb8, 0x3d5bdc, 0x3d5c18))
    declarations += 'default:throw std::runtime_error("unexpected memset continuation");}\n'
    header = ''
    for name, text in (('original_aot', original), ('native_aot', native)):
        body = block(text, 0x3d5b7c, 0x3d5c40)
        body = body.replace('ps2::at1_native_memory::fill(c,', 'ps2::fill(c,')
        header += 'namespace ' + name + '{' + declarations + body + '}}\n'
    (tmp_path / 'native_memory_aot.inc').write_text(header)
    binary = tmp_path / 'native-memory'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
               '-I' + str(ROOT / 'native'), '-I' + str(tmp_path),
               '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
               str(ROOT / 'tests/runtime/native_memory_cpu.cpp'), str(ROOT / 'native/at1_native_memory.cpp'),
               '-o', str(binary)]
    if os.environ.get('AT1_MEMORY_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build_result = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build_result.returncode == 0, build_result.stdout + build_result.stderr
    run = subprocess.run([str(binary), str(elf)], text=True, capture_output=True, timeout=90)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['cases'] >= 289 and result['native_entries'] >= result['cases']
    assert result['routed_cases'] >= 40 and result['ordered_effects_equal']
    assert result['serialized_continuations_equal']
    result['aot_sha256'] = sha256(block(original, 0x3d5b7c, 0x3d5c40).encode()).hexdigest()
    result['elf_leaf_sha256'] = MEMSET_ELF_SHA256
    if output_dir := os.environ.get('AGENT_OUT_DIR'):
        Path(output_dir, 'native-memory.json').write_text(json.dumps(result) + '\n')
