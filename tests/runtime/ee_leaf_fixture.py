"""Run a native EE leaf against its raw and instrumented AOT continuations."""
from hashlib import sha256
import json
import os
from pathlib import Path
import sys

import pytest

from native_fixture_build import NativeProgram, ROOT, WARNINGS, run_native

sys.path.insert(0, str(ROOT / 'tools'))
from aot_slices import block
from native_compilation_fixture import compilation, assert_raw_mutations_rejected

OWNER = 'unit_00B5.cpp'


def compare_leaf(tmp_path, name, operation, handler, pcs, end, mutations, elf_sha):
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not raw or not elf.is_file():
        pytest.skip('AT1_GENERATED and original AT1_ELF required; run_portable.py --aot supplies both')
    raw = Path(raw)
    product = compilation('resource', raw=raw, elf=elf)
    original = product.original[OWNER].decode()
    native = product.files[OWNER].decode()
    # Modified cost, wrong entry and an already-instrumented translation
    # must each be rejected at the original-source boundary.
    rejected = [(OWNER, original.replace(old, new, 1).encode()) for old, new in mutations]
    rejected.append((OWNER, product.files[OWNER]))
    assert_raw_mutations_rejected(tmp_path, rejected, raw=raw, elf=elf)

    dispatch = 'using namespace ps2;\nvoid run(Cpu &c) { switch(c.pc) {'
    dispatch += ''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in pcs)
    dispatch += 'default:throw std::runtime_error("unexpected ' + operation + ' continuation");}\n'
    baseline = block(original, pcs[0], end)
    header = ''
    for namespace, body in (('original_aot', baseline), ('native_aot', block(native, pcs[0], end))):
        body = body.replace(f'ps2::at1_native_{name}::{handler}(c,', f'ps2::{handler}(c,')
        header += 'namespace ' + namespace + '{' + dispatch + body + '}}\n'
    (tmp_path / f'native_{name}_aot.inc').write_text(header)
    binary = NativeProgram(
        sources=(f'tests/runtime/native_{name}_cpu.cpp', f'native/at1_native_{name}.cpp'),
        includes=('native', tmp_path, 'upstream/runtime/runtime/include'),
        flags=('-O1', '-g', *WARNINGS, '-Wno-unused-label'), compiler='g++',
        sanitize_env=f'AT1_{name.upper()}_SANITIZE', timeout=90,
    ).build(tmp_path / f'native-{name}')
    result = json.loads(run_native(binary, elf, timeout=90).stdout)
    assert result['native_entries'] >= result['cases'] and result['serialized_continuations_equal']
    result['aot_sha256'] = sha256(baseline.encode()).hexdigest()
    result['elf_leaf_sha256'] = elf_sha
    return result


def publish_report(name, result):
    if output_dir := os.environ.get('AGENT_OUT_DIR'):
        Path(output_dir, f'native-{name}.json').write_text(json.dumps(result) + '\n')
