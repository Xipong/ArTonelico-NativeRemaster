"""Production-instrumented retail strlen versus original AOT, no game run."""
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
STRLEN_CONTINUATIONS = (0x3d7064, 0x3d70dc, 0x3d7158, 0x3d7178)
STRLEN_ELF_SHA256 = '5caecea699c285ad369bb815bbfcaf3aab9fbc7fccd436b8c3fcaad270a7e97f'

def test_native_strlen_actual_aot_and_production_binding(tmp_path):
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
    bad[OWNER] = original.replace('L_003D7178:\n', 'L_003D7178:\n    c.budget -= 1;\n', 1).encode()
    wrong_entry = dict(files)
    wrong_entry[OWNER] = original.replace(
        'case 256u: goto L_003D7158;', 'case 256u: goto L_003D70DC;', 1).encode()
    assert_raw_mutations_rejected(tmp_path,
        [(OWNER, candidate[OWNER]) for candidate in (bad, wrong_entry, product.files)], raw=raw, elf=elf)
    declarations = 'using namespace ps2;\nvoid run(Cpu &c) { switch(c.pc) {'
    declarations += ''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in
                            STRLEN_CONTINUATIONS)
    declarations += 'default:throw std::runtime_error("unexpected strlen continuation");}\n'
    header = ''
    for name, text in (('original_aot', original), ('native_aot', native)):
        body = block(text, 0x3d7064, 0x3d71a0)
        body = body.replace('ps2::at1_native_strings::length(c,', 'ps2::length(c,')
        header += 'namespace ' + name + '{' + declarations + body + '}}\n'
    (tmp_path / 'native_strings_aot.inc').write_text(header)
    binary = tmp_path / 'native-strings'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
               '-I' + str(ROOT / 'native'), '-I' + str(tmp_path),
               '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
               str(ROOT / 'tests/runtime/native_strings_cpu.cpp'), str(ROOT / 'native/at1_native_strings.cpp'),
               '-o', str(binary)]
    if os.environ.get('AT1_STRINGS_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build_result = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build_result.returncode == 0, build_result.stdout + build_result.stderr
    run = subprocess.run([str(binary), str(elf)], text=True, capture_output=True, timeout=90)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['cases'] >= 480 and result['native_entries'] >= result['cases']
    assert result['routed_cases'] >= 36 and result['ordered_reads_equal']
    assert result['serialized_continuations_equal']
    result['aot_sha256'] = sha256(block(original, 0x3d7064, 0x3d71a0).encode()).hexdigest()
    result['elf_leaf_sha256'] = STRLEN_ELF_SHA256
    if output_dir := os.environ.get('AGENT_OUT_DIR'):
        Path(output_dir, 'native-strings.json').write_text(json.dumps(result) + '\n')
