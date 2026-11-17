"""Production-instrumented retail strlen versus original AOT, no game run."""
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


def test_native_strlen_actual_aot_and_production_binding(tmp_path):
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
    inverse = native.removeprefix('#include "at1_native_strings.hpp"\n')
    inverse = inverse.removeprefix('#include "at1_native_memory.hpp"\n')
    inverse = inverse.replace('    ps2::at1_native_memory::fill_blocks(c);\n', '')
    for pc, stride in hooks.STRLEN_LOOPS.items():
        guard = f'    ps2::at1_native_strings::skip_nonzero(c, {stride}u);\n'
        assert inverse.count(guard) == 1
        inverse = inverse.replace(guard, '')
        assert f'{pc:08X}' in receipt['hooks']
    assert inverse == original
    # The unchanged production owners pin this leaf and the staged sources.
    import build_windows as build
    import package_port as package
    for ext in ('.cpp', '.hpp'):
        name = 'at1_native_strings' + ext
        canonical = ROOT / 'native' / name
        mirror = ROOT / 'upstream/runtime' / build.SLICE_NATIVE_SOURCES['native/' + name]
        assert canonical.read_bytes() == mirror.read_bytes()
        assert name in package.SLICE_NATIVE_FILES
        assert receipt['adapter_sources']['native/' + name] == hashlib.sha256(canonical.read_bytes()).hexdigest()
    assert 'runtime/src/at1_native_strings.cpp' in (ROOT / 'upstream/runtime/CMakeLists.txt').read_text()
    # Changed original body/cost and repeated installation are refused.
    files = hooks.read_inputs(raw)
    bad = dict(files)
    bad[hooks.STRINGS_OWNER] = original.replace('L_003D7178:\n', 'L_003D7178:\n    c.budget -= 1;\n', 1).encode()
    for candidate in (bad, hooks.read_inputs(output)):
        try:
            hooks.validate(candidate, elf)
        except ValueError:
            pass
        else:
            raise AssertionError('changed or already-instrumented strlen admitted')
    declarations = 'using namespace ps2;\nvoid run(Cpu &c) { switch(c.pc) {'
    declarations += ''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in
                            (0x3d7064, 0x3d70dc, 0x3d7108, 0x3d7158, 0x3d7178))
    declarations += 'default:throw std::runtime_error("unexpected strlen continuation");}\n'
    header = ''
    for name, text in (('original_aot', original), ('native_aot', native)):
        body = hooks.block(text, 0x3d7064, 0x3d71a0)
        body = body.replace('ps2::at1_native_strings::skip_nonzero(c,', 'ps2::skip(c,')
        header += 'namespace ' + name + '{' + declarations + body + '}}\n'
    (tmp_path / 'native_strings_aot.inc').write_text(header)
    binary = tmp_path / 'native-strings'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
               '-I' + str(ROOT / 'native'), '-I' + str(tmp_path),
               '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
               str(ROOT / 'tests/native_strings_cpu.cpp'), str(ROOT / 'native/at1_native_strings.cpp'),
               '-o', str(binary)]
    if os.environ.get('AT1_STRINGS_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build_result = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build_result.returncode == 0, build_result.stdout + build_result.stderr
    run = subprocess.run([str(binary), str(elf)], text=True, capture_output=True, timeout=90)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['cases'] == 480 and result['native_chunks'] > 1000
    # A wrong instruction charge must fail the full CPU differential, not build.
    mutant = tmp_path / 'wrong-cost.cpp'
    mutant.write_text((ROOT / 'native/at1_native_strings.cpp').read_text().replace('stride==16?9:7', 'stride==16?8:7'))
    wrong = list(command)
    wrong[wrong.index(str(ROOT / 'native/at1_native_strings.cpp'))] = str(mutant)
    wrong[wrong.index(str(binary))] = str(tmp_path / 'wrong-cost')
    compiled = subprocess.run(wrong, text=True, capture_output=True, timeout=90)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    red = subprocess.run([str(tmp_path / 'wrong-cost'), str(elf)], text=True, capture_output=True, timeout=90)
    assert red.returncode == 1 and 'strings check' in red.stderr, red.stdout + red.stderr
    result.update(aot_sha256=hooks.STRLEN_AOT_SHA256, elf_leaf_sha256=hooks.STRLEN_ELF_SHA256,
                  production_hook_count=len(receipt['hooks']), red_wrong_cost_exit=red.returncode)
    Path(os.environ['AGENT_OUT_DIR'], 'native-strings.json').write_text(json.dumps(result) + '\n')
