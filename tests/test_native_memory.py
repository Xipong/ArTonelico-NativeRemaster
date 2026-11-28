"""Production-instrumented retail memset versus original AOT, no game run."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_resource_units as hooks


def test_native_memset_actual_aot_and_production_binding(tmp_path):
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not raw or not elf.is_file():
        import pytest
        pytest.skip('AT1_GENERATED and original AT1_ELF required; run_portable.py --aot supplies both')
    raw = Path(raw)
    output = tmp_path / 'instrumented'
    receipt = hooks.instrument(raw, output, elf)
    original = (raw / hooks.STRINGS_OWNER).read_text()
    native = (output / hooks.STRINGS_OWNER).read_text()
    inverse = native.removeprefix('#include "at1_native_strings.hpp"\n#include "at1_native_memory.hpp"\n')
    owned = hooks.block(inverse, 0x3d5b7c, 0x3d5c40)
    assert owned.count('ps2::at1_native_memory::fill(c,') == len(hooks.MEMSET_CONTINUATIONS)
    assert 'st128(' not in owned and 'st64(' not in owned and 'st8(' not in owned
    for pc, (_, name) in hooks.MEMSET_CONTINUATIONS.items():
        assert owned.count(f'L_{pc:08X}:\n') == 1
        assert f'Continuation::{name}' in owned
        assert f'{pc:08X}' in receipt['hooks']
    inverse = inverse.replace(owned, hooks.block(original, 0x3d5b7c, 0x3d5c40))
    # The string leaf has its own independent native-owner differential.
    inverse = inverse.replace(hooks.block(inverse, 0x3d7064, 0x3d71a0),
                              hooks.block(original, 0x3d7064, 0x3d71a0))
    assert inverse == original
    # The unchanged production owners pin this leaf and the staged sources.
    import build_windows as build
    import package_port as package
    for ext in ('.cpp', '.hpp'):
        name = 'at1_native_memory' + ext
        canonical = ROOT / 'native' / name
        public = 'native/' + name
        staged = build.SLICE_NATIVE_SOURCES[public]
        if ext == '.cpp':
            assert staged == public
            assert not (ROOT / 'upstream/runtime/runtime/src' / name).exists()
        else:
            assert canonical.read_bytes() == (ROOT / 'upstream/runtime' / staged).read_bytes()
        assert name in package.SLICE_NATIVE_FILES
        assert receipt['adapter_sources']['native/' + name] == hashlib.sha256(canonical.read_bytes()).hexdigest()
    assert '${AT1_NATIVE_SOURCE_DIR}/at1_native_memory.cpp' in (ROOT / 'upstream/runtime/CMakeLists.txt').read_text()
    # Changed original body/cost and repeated installation are refused.
    files = hooks.read_inputs(raw)
    bad = dict(files)
    bad[hooks.STRINGS_OWNER] = original.replace('L_003D5BB8:\n', 'L_003D5BB8:\n    c.budget -= 1;\n', 1).encode()
    wrong_entry = dict(files)
    wrong_entry[hooks.STRINGS_OWNER] = original.replace(
        'case 160u: goto L_003D5BDC;', 'case 160u: goto L_003D5BB8;', 1).encode()
    for candidate in (bad, wrong_entry, hooks.read_inputs(output)):
        try:
            hooks.validate(candidate, elf)
        except ValueError:
            pass
        else:
            raise AssertionError('changed or already-instrumented memset admitted')
    declarations = 'using namespace ps2;\nvoid run(Cpu &c) { switch(c.pc) {'
    declarations += ''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in
                            (0x3d5b7c, 0x3d5bb8, 0x3d5bdc, 0x3d5c18))
    declarations += 'default:throw std::runtime_error("unexpected memset continuation");}\n'
    header = ''
    for name, text in (('original_aot', original), ('native_aot', native)):
        body = hooks.block(text, 0x3d5b7c, 0x3d5c40)
        body = body.replace('ps2::at1_native_memory::fill(c,', 'ps2::fill(c,')
        header += 'namespace ' + name + '{' + declarations + body + '}}\n'
    (tmp_path / 'native_memory_aot.inc').write_text(header)
    binary = tmp_path / 'native-memory'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
               '-I' + str(ROOT / 'native'), '-I' + str(tmp_path),
               '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
               str(ROOT / 'tests/native_memory_cpu.cpp'), str(ROOT / 'native/at1_native_memory.cpp'),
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
    # A wrong instruction charge must fail the full CPU differential, not build.
    mutant = tmp_path / 'wrong-cost.cpp'
    mutant.write_text((ROOT / 'native/at1_native_memory.cpp').read_text().replace('chunks*7', 'chunks*6'))
    wrong = list(command)
    wrong[wrong.index(str(ROOT / 'native/at1_native_memory.cpp'))] = str(mutant)
    wrong[wrong.index(str(binary))] = str(tmp_path / 'wrong-cost')
    compiled = subprocess.run(wrong, text=True, capture_output=True, timeout=90)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    red = subprocess.run([str(tmp_path / 'wrong-cost'), str(elf)], text=True, capture_output=True, timeout=90)
    assert red.returncode == 1 and 'memory check' in red.stderr, red.stdout + red.stderr
    result.update(aot_sha256=hooks.MEMSET_AOT_SHA256, elf_leaf_sha256=hooks.MEMSET_ELF_SHA256,
                  production_hook_count=len(receipt['hooks']), red_wrong_cost_exit=red.returncode)
    if output_dir := os.environ.get('AGENT_OUT_DIR'):
        Path(output_dir, 'native-memory.json').write_text(json.dumps(result) + '\n')
