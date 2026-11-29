"""Actual production-seeded LZR AOT vs native tokens, allocation and resumes.

Set AT1_GENERATED (or AT1_LZR_GENERATED) to fresh output of the repository's
translator. tests/run_portable.py --aot supplies it. Only synthetic compressed
data is decoded; generated retail code is never committed as a fixture.
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_resource_units as hooks


def slices(folder, namespace):
    # Exact original allocator/free and their reached libc/interrupt bodies.
    # Unknown branches fail instead of substituting a guessed implementation.
    spans = {
        '0000': [(0x100388, 0x100404), (0x1037bc, 0x103ac4)],
        '00B5': [(0x3d4ec8, 0x3d50f8), (0x3d5350, 0x3d5a38),
                 (0x3d5c40, 0x3d5cf0), (0x3d6b50, 0x3d71a0), (0x3d7350, 0x3d7508)],
        '00B6': [(0x3dbf38, None)], '00B7': [(0x3dc000, 0x3dc218)],
        '0090': [(0x343bb0, 0x343bc0)], '0093': [(0x34c108, 0x34c170)],
    }
    declarations, bodies, bindings, bases, refs = [], [], {}, {}, set()
    for unit, ranges in spans.items():
        source = (folder / f'unit_{unit}.cpp').read_text()
        body = ''
        for lo, hi in ranges:
            start = source.index(f'L_{lo:08X}:\n')
            end = source.index(f'L_{hi:08X}:\n') if hi else source.index('\n}', start)
            part = source[start:end]
            bindings[f'{unit}:{lo:08x}-{hi or 0:08x}'] = hooks.sha(part.encode())
            body += part
        for pc in (0x100388, 0x1003c0):
            body = body.replace(f'L_{pc:08X}:\n', f'L_{pc:08X}:\n    witness(0x{pc:x});\n')
        body = body.replace('ps2::at1_native_lzr::decode(c,', 'observe_native_tokens(c,')
        # Keep the actual diagnostic-call instruction/frame boundary. The
        # fixture records that callback instead of running unrelated printf.
        body = body.replace('unit_00B5(c, 179u, depth + 1u)', 'report_diagnostic(c)')
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        missing = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
        body += ''.join(f'\n{label}: throw std::runtime_error("unexecuted slice {label}");\n'
                        for label in sorted(missing))
        table = re.search(r'const std::uint16_t entries_' + unit + r'\[4096\] = \{.*?\n\};', source, re.S)[0]
        cases = ''.join(f'case {entry}u: goto {label};\n' for entry, label in
                        re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', source) if label in labels)
        if unit == '00B5':
            cases += 'case 179u: report_diagnostic(c); return;\n'
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,', body))
        bodies += [table, f'\nvoid unit_{unit}(Cpu &c, unsigned entry, unsigned depth) {{\n'
                   'dispatch_entry:\nswitch(entry) {\n' + cases +
                   f'default: throw std::runtime_error("unexecuted unit_{unit} entry");\n}}\n' + body + '}\n']
        bases[unit] = int(re.search(r'^L_([0-9A-F]+):', source, re.M)[1], 16) & ~0x3fff
    for unit in sorted(refs | spans.keys()):
        declarations.append(f'void unit_{unit}(Cpu &, unsigned, unsigned);\n')
    for unit in sorted(refs - spans.keys()):
        bodies.append(f'void unit_{unit}(Cpu &, unsigned, unsigned) {{'
                      f'throw std::runtime_error("unexecuted unit_{unit}");}}\n')
    dispatch = 'void dispatch(Cpu &c, unsigned depth) { switch(c.pc & ~0x3fffu) {\n'
    for unit, base in bases.items():
        dispatch += f'case 0x{base:x}: unit_{unit}(c, entries_{unit}[(c.pc-0x{base:x})>>2], depth); return;\n'
    dispatch += 'default: throw std::runtime_error("unexecuted dispatch");\n}}\n'
    return f'namespace {namespace} {{\nusing namespace ps2;\n' + ''.join(declarations + bodies) + dispatch + '}\n', bindings


def test_real_lzr_aot_cpu_ram_allocation_and_continuations(tmp_path):
    generated = os.environ.get('AT1_LZR_GENERATED') or os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not generated or not elf.is_file():
        pytest.skip('exact ELF and AT1_GENERATED required; use tests/run_portable.py --aot')
    generated = Path(generated)
    files = hooks.read_inputs(generated)
    binding = hooks.validate(files, elf)
    transformed = tmp_path / 'instrumented'
    receipt = hooks.instrument(generated, transformed, elf, binding)
    actual, original_bindings = slices(generated, 'original')
    native, native_bindings = slices(transformed, 'native')
    assert actual != native and 'observe_native_tokens(c,' in native
    header = tmp_path / 'native_lzr_actual_aot.hpp'
    # These integer-only bodies need the original set32/depth and MMI helpers,
    # not the unrelated Clang-only VU arithmetic header pulled by generated.hpp.
    runtime_header = (ROOT / 'upstream/runtime/runtime/include/ps2/generated.hpp').read_text()
    helpers = re.search(r'^inline void set32\([^\n]+\n', runtime_header, re.M)[0]
    helpers += re.search(r'^inline constexpr std::uint32_t kMaxDepth = [^\n]+\n', runtime_header, re.M)[0]
    header.write_text('namespace ps2 {\n' + helpers + '}\n' + actual + native)
    binary = tmp_path / 'native-lzr'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-unused-variable',
               '-Wno-unused-parameter', '-Wno-attributes', '-I' + str(tmp_path), '-I' + str(ROOT / 'native'),
               '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
               str(ROOT / 'tests/runtime/native_lzr_fixture.cpp'), str(ROOT / 'native/at1_native_lzr.cpp'),
               str(ROOT / 'native/at1_native_strings.cpp'),
               '-o', str(binary)]
    if os.environ.get('AT1_LZR_SANITIZE') == '1':
        command[command.index('-O2')] = '-O1'
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-no-pie']
    sources = {name: hooks.sha((ROOT / name).read_bytes()) for name in (
        'native/at1_native_lzr.hpp', 'native/at1_native_lzr.cpp',
        'native/at1_native_strings.hpp', 'native/at1_native_strings.cpp',
        'native/at1_model_resource_hooks.hpp', 'native/at1_model_resource.hpp',
        'native/at1_model_sha256.hpp', 'native/at1_sha256.hpp',
        'native/at1_geometry.hpp',
        'upstream/runtime/runtime/include/at1_scene_source.hpp',
        'upstream/runtime/runtime/include/at1_scene_visibility.hpp',
        'native/at1_camera_projection.hpp',
        'tests/runtime/test_native_lzr.py', 'tests/runtime/native_lzr_fixture.cpp',
        'tools/instrument_resource_units.py', 'tools/resource_profile.py',
        *('upstream/runtime/runtime/include/ps2/' + name for name in
          ('cpu.hpp', 'generated.hpp', 'memory.hpp', 'mmi.hpp', 'ram_address.hpp')))}
    build = subprocess.run(command, capture_output=True, text=True, timeout=180)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(binary), str(elf)], capture_output=True, text=True, timeout=240)
    assert run.returncode == 0, run.stdout + run.stderr
    results = json.loads(run.stdout)
    assert all(hooks.sha((ROOT / name).read_bytes()) == value for name, value in sources.items())
    assert results['cases'] >= 200 and results['native_tokens'] >= 10000
    assert results['backreference_combinations'] == 4095 * 16
    assert results['preemption_checkpoints'] >= 100 and results['guard_cases'] >= 20
    assert results['full_cpu_and_ram_equal'] and results['original_allocator_and_free']
    assert results['routed_cases'] >= 50 and results['diagnostic_cases'] == 36
    assert results['ordered_memory_and_callbacks_equal'] and results['serialized_continuations_equal']
    assert not results['game_launched']
    # The production transform, not a hand-injected test hook, owns the seam.
    assert receipt['hooks']['001037F0'].startswith('native LZR token engine')
    assert receipt['adapter_sources']['native/at1_native_lzr.cpp'] == hooks.sha((ROOT / 'native/at1_native_lzr.cpp').read_bytes())
    assert receipt['files']['unit_0000.cpp'] == hooks.sha((transformed / 'unit_0000.cpp').read_bytes())
    for old, new in [('c.budget -= 7;', 'c.budget -= 8;'),
                     ('case 517u: goto L_001037F0;', 'case 518u: goto L_001037F0;')]:
        bad = dict(files)
        body = files['unit_0000.cpp'].decode()
        if old.startswith('c.budget'):
            start, end = body.index('L_001037BC:\n'), body.index('L_001039C4:\n')
            body = body[:start] + body[start:end].replace(old, new, 1) + body[end:]
        else:
            body = body.replace(old, new, 1)
        bad['unit_0000.cpp'] = body.encode()
        with pytest.raises(ValueError, match='drift'):
            hooks.validate(bad, elf)
    with pytest.raises(ValueError, match='already'):
        hooks.validate(hooks.read_inputs(transformed), elf)
    # Composition with the existing predecoded resource path remains complete.
    text = (transformed / 'unit_0000.cpp').read_text()
    assert text.count('at1_native_resources::session().prepare(c)') == 1
    assert text.count('at1_native_resources::session().finish(c)') == 1
    assert text.count('at1_native_lzr::decode(c,') == len(hooks.LZR_CONTINUATIONS)
    for pc in hooks.LZR_CONTINUATIONS:
        assert text.count(f'L_{pc:08X}:\n') == 1
    for retired in (0x10382c, 0x103844, 0x1038a4, 0x1038b4, 0x1038e8,
                    0x10391c, 0x103920, 0x10397c, 0x103990):
        assert f'L_{retired:08X}:\n' not in text
    original = files['unit_0000.cpp'].decode()
    diagnostic = original[original.index('L_0010396C:\n'):original.index('L_0010397C:\n')]
    assert diagnostic in text  # exact error callback and its post-call resume
    cmake = (ROOT / 'upstream/runtime/CMakeLists.txt').read_text()
    for ext, folder in (('.hpp', 'include'), ('.cpp', 'src')):
        name = 'at1_native_lzr' + ext
        assert (ROOT / 'native' / name).is_file()
        assert not (ROOT / 'upstream/runtime/runtime' / folder / name).exists()
        assert '${AT1_NATIVE_SOURCE_DIR}/' + name in cmake
    # The differential must reject replaying the fill's delay-slot store on
    # resume, and a wrong charge in the native phase dispatcher. A synthetic
    # output-only decoder would miss both of these campaign scheduling errors.
    adapter = ROOT / 'native/at1_native_lzr.cpp'
    source = adapter.read_text()
    for label, old, new in (
        ('fill-resume', 'suspend(c, Continuation::FillStored)', 'suspend(c, Continuation::FillRun)'),
        ('dispatch-cost', 'Kind::Fill,      12, 1,   1', 'Kind::Fill,      11, 1,   1'),
    ):
        assert source.count(old) == 1
        mutant = tmp_path / (label + '.cpp')
        mutant.write_text(source.replace(old, new, 1))
        wrong_binary = tmp_path / label
        wrong_command = [str(mutant) if item == str(adapter) else str(wrong_binary) if item == str(binary) else item
                         for item in command]
        red_build = subprocess.run(wrong_command, capture_output=True, text=True, timeout=180)
        assert red_build.returncode == 0, red_build.stdout + red_build.stderr
        red = subprocess.run([str(wrong_binary), str(elf)], capture_output=True, text=True, timeout=240)
        assert red.returncode == 1 and ('CPU pc=' in red.stderr or 'ordered memory/callback mismatch' in red.stderr), red.stdout + red.stderr
    if report_dir := os.environ.get('AGENT_OUT_DIR'):
        report = {'format': 'at1-native-lzr-checks-v1', 'status': 'passed',
                  'scope': 'Original AOT differential with controlled preempt/interrupt boundaries; no game or GPU',
                  'elf_sha256': hooks.sha(elf.read_bytes()), 'source_binding': binding,
                  'instrumentation': receipt, 'original_slices': original_bindings,
                  'native_slices': native_bindings, 'harness_sha256': hooks.sha(header.read_bytes()),
                  'sources': sources,
                  'binary_sha256': hooks.sha(binary.read_bytes()), 'compile_command': command,
                  'sanitized': os.environ.get('AT1_LZR_SANITIZE') == '1', 'results': results}
        target = Path(report_dir) / 'native-lzr-checks.json'
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(json.dumps(report, indent=2) + '\n')
    print(run.stdout.strip())
