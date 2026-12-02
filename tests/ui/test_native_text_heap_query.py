"""Canonical PLAYER kernel regressions, controlled boundaries; never boot a game.
Run through agent-storage with fresh raw AT1_GENERATED, as produced by the
portable AOT runner. Slices, executables and receipts are owned output.
"""
from __future__ import annotations

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))


import hashlib
import json
import os
import re
import shlex
import shutil
import struct
import subprocess
import unittest

from test_native_text_overlay import PROJECT, comp

RUNTIME = PROJECT / 'upstream/runtime/runtime'
WORDS = {
    0x13f2e8: 0xae300040, 0x18bdd0: 0x27bdffb0,
    0x132af0: 0x27bdf780, 0x13233c: 0x27bdf790,
    0x12d638: 0x0c04b0a9,
    0x3430c0: 0x2403003e, 0x3430c4: 0x0000000c,
    0x3430c8: 0x03e00008, 0x3430cc: 0,
    0x343830: 0x0c0d0c30, 0x343834: 0x00448021,
}


def run(args, *, check=True):
    result = subprocess.run([str(a) for a in args], text=True, capture_output=True, timeout=240)
    if check and result.returncode:
        raise AssertionError(f'exit={result.returncode} {args}\n{result.stdout}\n{result.stderr}')
    return result


def source_word(data, pc):
    # Reject a malformed address BEFORE subtracting: negative Python offsets are valid.
    if not 0xff000 <= pc or pc + 4 > 0xff000 + len(data) or pc & 3:
        raise ValueError('ELF instruction slice bound')
    return struct.unpack_from('<I', data, pc - 0xff000)[0]


def allocator_slices(generated, output):
    """Same allocator spans as native_slices(), plus unchanged _sbrk/EndOfHeap.

    No text-measure/draw bodies or presentation instrumentation belong in this lane.
    Unknown edges trap exactly as in the existing source-bound slice fixture.
    """
    ranges = {
        '0000': ((0x100388, 0x1003a4),),
        '00B5': ((0x3d4ec8, 0x3d50b8), (0x3d5350, 0x3d5a38),
                 (0x3d5c40, 0x3d5cf0), (0x3d7064, 0x3d71a0), (0x3d7350, 0x3d7508)),
        '0090': ((0x3430c0, 0x3430e0), (0x3437e0, 0x343890), (0x343bb0, 0x343bc0)),
        '0093': ((0x34c108, 0x34c170),),
    }
    parts = ['#include "units.hpp"\nnamespace gen {\nusing namespace ps2;\n']
    refs, receipt, bases = set(), {}, {}
    for unit, spans in ranges.items():
        source = (generated / f'unit_{unit}.cpp').read_text()
        bodies = []
        for lo, hi in spans:
            body = source[source.index(f'L_{lo:08X}:'):source.index(f'L_{hi:08X}:')]
            receipt[f'{unit}:{lo:08x}-{hi:08x}'] = hashlib.sha256(body.encode()).hexdigest()
            bodies.append(body)
        body = ''.join(bodies)
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        cases = [(i, label) for i, label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', source)
                 if label in labels]
        table = re.search(r'const std::uint16_t entries_' + unit + r'\[4096\] = \{.*?\n\};', source, re.S)[0]
        switch = ''.join(f'case {i}u: goto {label};\n' for i, label in cases)
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,', body))
        parts.extend([table, f'\nvoid unit_{unit}(Cpu &c,std::uint32_t entry,std::uint32_t depth) {{\n',
                      'dispatch_entry:\nswitch(entry){\n', switch,
                      'default: throw std::runtime_error("unexecuted native slice boundary");\n}\n', body, '}\n'])
        bases[unit] = int(re.search(r'^L_([0-9A-F]+):', source, re.M)[1], 16) & ~0x3fff
    for unit in sorted(refs - ranges.keys()):
        parts.append(f'void unit_{unit}(Cpu &,std::uint32_t,std::uint32_t){{throw std::runtime_error("unexecuted external native slice {unit}");}}\n')
    parts.append('}\nvoid sliced_dispatch(ps2::Cpu &c,std::uint32_t depth){switch(c.pc & ~0x3fffu){\n')
    for unit, base in bases.items():
        parts.append(f'case 0x{base:x}: gen::unit_{unit}(c,gen::entries_{unit}[(c.pc-0x{base:x})>>2],depth);return;\n')
    parts.append('default: throw std::runtime_error("unexecuted sliced PC");}}\n')
    output.write_text(''.join(parts))
    return receipt


class NativeTextHeapQueryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        generated = os.environ.get('AT1_GENERATED')
        if not generated:
            raise unittest.SkipTest('requires fresh raw AT1_GENERATED (tests/run_portable.py --aot)')
        cls.generated = Path(generated).resolve(strict=True)
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run through agent-storage')
        cls.out = Path(os.environ['AGENT_OUT_DIR']) / 'native-text-heap-query'
        cls.out.mkdir()
        elf = Path(os.environ.get('AT1_ELF', PROJECT / 'game-data/boot.elf'))
        data = elf.read_bytes()
        if hashlib.sha256(data).hexdigest() != comp.BINDING['elf_sha256']:
            raise ValueError('unsupported actual retail ELF')
        for pc, expected in WORDS.items():
            if source_word(data, pc) != expected:
                raise ValueError(f'retail instruction drift at {pc:x}')
        # Bind the whole retail source before any address-derived extraction.
        slices = cls.out / 'generated_text_slices.hpp'
        receipt = allocator_slices(cls.generated, slices)
        fixture = (PROJECT / 'tests/native_text_guest_heap_test.cpp').read_text()
        prefix = fixture[:fixture.index('int main(){try{')]
        include = '#include "../native/at1_text_overlay.cpp"\n'
        if prefix.count(include) != 1:
            raise ValueError('controlled fixture include drift')
        # Reuse the CPU/clock/dispatch setup, not the unrelated layout main.
        # The canonical general syscall handler also links EE cache maintenance.
        # None of these heap cases may invalidate code windows.
        (cls.out / 'heap_kernel_fixture.hpp').write_text(prefix.replace(include, '') + '''
namespace ps2 {
void invalidate_window_instances() {
    throw std::runtime_error("unexpected EE code-window invalidation in heap query fixture");
}
}
''')
        seed = ['inline void seed_heap_query_words(){\n']
        for pc in WORDS:
            seed.append(f'ps2::st32(0x{pc:x},0x{source_word(data, pc):x});\n')
        seed.append('}\n')
        (cls.out / 'heap_query_source_words.hpp').write_text(''.join(seed))
        cls.kernel = RUNTIME / 'src/kernel.cpp'
        cls.cxx = shlex.split(os.environ.get('CXX') or shutil.which('clang++') or '')
        if not cls.cxx:
            raise RuntimeError('requires existing clang++ or CXX')
        cls.exe = cls.out / 'heap-query'
        cls.build(cls.kernel, cls.exe)
        cls.receipt = {
            'scope': 'canonical PLAYER kernel + unchanged retail AOT slices; controlled clock/dispatch, NOT game boot',
            'kernel_sha256': hashlib.sha256(cls.kernel.read_bytes()).hexdigest(),
            'elf_sha256': hashlib.sha256(data).hexdigest(), 'slices_sha256': receipt,
            'fixture_sha256': {path.name: hashlib.sha256(path.read_bytes()).hexdigest()
                               for path in (Path(__file__).with_name('native_text_heap_query_test.cpp'),
                                            PROJECT / 'tests/native_text_guest_heap_test.cpp')},
            'cases': {},
        }

    @classmethod
    def build(cls, kernel, exe):
        run([*cls.cxx, '-std=c++20', '-O1', '-g0', '-ffunction-sections', '-fdata-sections',
             '-Wno-unused-label', '-Wno-unused-variable',
             '-I' + str(PROJECT / 'native'),
             '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
             '-I' + str(cls.generated), '-I' + str(cls.out),
             '-DAT1_KERNEL_CPP="' + str(kernel) + '"',
             PROJECT / 'tests/ui/native_text_heap_query_test.cpp',
             '-Wl,--gc-sections', '-o', exe])

    def case(self, mode, expected):
        result = run([self.exe, mode])
        self.assertIn(expected, result.stdout)
        self.receipt['cases'][mode] = result.stdout.strip()
        (self.out / 'receipt.json').write_text(json.dumps(self.receipt, indent=2) + '\n')

    def test_exact_safe_point_whitelist(self):
        self.case('safe-points', 'exact five safe-points + opcode/neighbor refusals PASS')

    def test_read_only_query_and_fatal_unknown_syscalls(self):
        self.case('query', 'EndOfHeap v0-only + fatal narrow guards PASS')

    def test_original_aot_sbrk(self):
        self.case('sbrk', 'actual original AOT _sbrk -> EndOfHeap PASS')

    def test_existing_allocator_fatal_and_blob_guards(self):
        self.case('allocator-guards', 'allocator timeout/span/alias/wait fatal + large-blob/NULL/size guards PASS')

    def test_regression_control_without_query_admission(self):
        # Private, disposable old-behavior control; never edit the production kernel.
        text = self.kernel.read_text()
        needle = 'if(pc==0x3430c4 && c.pc==0x3430c8'
        self.assertEqual(text.count(needle), 1)
        old = self.out / 'kernel-without-query.cpp'
        old.write_text(text.replace(needle, 'if(false && pc==0x3430c4 && c.pc==0x3430c8'))
        exe = self.out / 'without-query'
        self.build(old, exe)
        result = run([exe, 'query'], check=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('AT1 heap syscall/partial state', result.stderr)
        self.receipt['cases']['without-query-red-control'] = {
            'exit': result.returncode, 'stderr': result.stderr.strip(),
        }
        (self.out / 'receipt.json').write_text(json.dumps(self.receipt, indent=2) + '\n')


if __name__ == '__main__':
    unittest.main(verbosity=2)
