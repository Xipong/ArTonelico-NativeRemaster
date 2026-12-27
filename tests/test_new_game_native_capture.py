"""Pinned common capture/SDK path, including event and scene-transition callers."""
from pathlib import Path
import os
import re
import subprocess
import sys

import pytest
from retail_test_inputs import private_path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from aot_stage import sha, ELF_SHA256


@pytest.fixture
def raw_dir():
    path = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_TITLE_AOT', 'AT1_GENERATED')
    if path is None or not (path / 'unit_008F.cpp').is_file():
        pytest.skip('pinned retail AOT unavailable (AT1_TITLE_AOT, AT1_GENERATED or AT1_PRIVATE_ROOT)')
    return path


def test_retail_aot_native_surface_capture(raw_dir, tmp_path):
    elf_path = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    if elf_path is None or not elf_path.is_file():
        pytest.skip('requires authenticated retail AT1_ELF or AT1_PRIVATE_ROOT')
    def bounds(src, first, last):
        begin = src.index(f'\nL_{first}:\n')
        end = src.index(f'\nL_{last}:\n', begin + 1)
        return src[begin:end]

    def wrapper(name, src, spans, entries, edges='', peripheral=''):
        cases = []
        for label in entries:
            case = re.search(rf'^    case \d+u: goto L_{label};$', src, re.M)
            assert case, label
            cases.append(case[0])
        tail = f'check(false,"unexpected fallthrough in {name}");'
        body = '\n'.join(bounds(src, a, b) + tail for a, b in spans)
        return (f'void unit_{name}(Cpu &c, unsigned entry, unsigned depth) {{\n{edges}'
                f'switch(entry) {{ {" ".join(cases)} {peripheral} default: check(false,"unexpected entry in {name}"); }}\n{body}\n}}\n')

    from native_compilation_fixture import compilation, emit_features
    admitted = compilation('text', raw=raw_dir, elf=elf_path)
    all_units = {n: admitted.original[f'unit_{n}.cpp'].decode() for n in ('0074', '0073', '000D', '008F', '0024', '006F')}
    elf = elf_path.read_bytes()
    assert sha(elf) == ELF_SHA256
    assert int.from_bytes(elf[0xa63f64-0xff000:0xa63f68-0xff000], 'little') == 0x33e594

    files, _ = emit_features(admitted, elf_path, ('menu_keyboard',))
    binding = 'at1_native_capture_binding.hpp'
    (tmp_path / binding).write_bytes(files[binding])

    def compile_units(patched):
        source = dict(all_units)
        if patched:
            source['000D'] = files['unit_000D.cpp'].decode()
        src = source['0074']
        slices = ['void unit_0074(Cpu &c, unsigned, unsigned depth) {'
                  + bounds(src,'002D3C74','002D3C84').split('L_002D3C7C:')[0] + 'check(false,"title returned without forced yield");}']
        src = source['0073']
        slices += ['void unit_0073(Cpu &c, unsigned entry, unsigned depth) { check(entry==230,"entry");'
                   + bounds(src,'002CDCD4','002CDCF8') + 'check(false,"transition returned without forced yield");}']
        # Execute the two other original callsites into the same capture. We
        # stop at its deliberate scheduler yield; caller continuations are not
        # replaced or run by this component test.
        for n, first, last in [('0024', '001917D0', '001917D8'),
                               ('006F', '002BEF7C', '002BEF84')]:
            slices += [f'void unit_{n}(Cpu &c, unsigned, unsigned depth) {{'
                       + bounds(source[n], first, last)
                       + 'check(false,"capture returned without forced yield");}']
        slices += [wrapper('000D', source['000D'], [('00134420','00134590'), ('001348D0','001349F8')],
                           ('00134420','001344AC','001348D0')),
                   wrapper('008F', source['008F'], [('0033E200','0033E340'), ('0033E4C0','0033EB50')],
                           ('0033E200','0033E4C0','0033E594'), 'dispatch_entry:\n',
                           'case 132u: case 253u: c.pc=c.r[31].w[0]; return;')]
        (tmp_path / 'at1_new_game_readback_slice.inc').write_text('\n'.join(slices))
        exe = tmp_path/('marked' if patched else 'original')
        run = subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1',
                              '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie',
                              '-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'upstream/runtime/core/runtime/include'), '-I'+str(ROOT/'native'), '-I'+str(tmp_path),
                              str(ROOT/'tests/new_game_native_capture_cpu.cpp'), '-o', str(exe)],
                             capture_output=True, text=True)
        assert run.returncode == 0, run.stderr
        return exe

    original, marked = compile_units(False), compile_units(True)
    def run(exe, setup, mode='normal'):
        return subprocess.run([exe, str(setup), mode], text=True, capture_output=True, timeout=10,
                              env=os.environ | {'ASAN_OPTIONS': 'detect_leaks=0'})

    for mode in ('normal', 'hold', 'alternate', 'event', 'transition', 'refill'):
        control = run(original, 0, mode)
        assert control.returncode == 0, control.stderr
        accepted = run(marked, 1, mode)
        assert accepted.returncode == 0, accepted.stderr
        control_hash = re.search(r'RAM=([0-9a-f]{16})', control.stdout)
        native_hash = re.search(r'RAM=([0-9a-f]{16})', accepted.stdout)
        assert control_hash and native_hash and control_hash[1] == native_hash[1]
        requests = 3 if mode == 'refill' else 2
        assert f'0 setup; 1120 reads; 0 writes; {requests} requests;' in accepted.stdout

    copied = run(marked, 1, 'copy')
    assert copied.returncode == 0 and 'PASS stopped bank copy' in copied.stdout, copied.stderr

    changed_code = run(marked, 1, 'drift')
    assert changed_code.returncode == 0, changed_code.stderr

    from native_compilation_fixture import assert_raw_mutations_rejected
    assert_raw_mutations_rejected(tmp_path, [('unit_000D.cpp', all_units['000D'].replace(
        'L_00134538:', 'L_00134538: // changed').encode())], raw=raw_dir, elf=elf_path)
    changed = bytearray(elf)
    changed[0x1344ac-0xff000] ^= 1
    foreign = tmp_path / 'foreign.elf'
    foreign.write_bytes(changed)
    with pytest.raises(ValueError, match='ELF'):
        emit_features(admitted, foreign, ('menu_keyboard',))


def test_retained_raster_tracks_guest_edits(tmp_path):
    exe = tmp_path / 'capture-ram-edits'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-O2', '-pthread',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'), '-I' + str(ROOT / 'upstream/runtime/core/runtime/include'),
                    str(ROOT / 'tests/native_capture_ram_edits.cpp'), '-o', exe], check=True)
    subprocess.run([exe], check=True)
