"""Execute Japanese retail unit 0075 menu routines with isolated EE memory."""
import hashlib
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
from unittest import SkipTest

from retail_test_inputs import private_path

TESTS = Path(__file__).resolve().parent
UNIT_SHA = '864668269284fe1ff103b2bfacbf6dcb7b8511442f4fd1400062add87e5547a6'
ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'


def original_functions(source, ranges):
    functions = []
    for name, first, last in ranges:
        start, end = f'L_{first:08X}:', f'L_{last:08X}:'
        assert source.count(start) == source.count(end) == 1, name
        body = source.split(start, 1)[1].split(end, 1)[0]
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        exits = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
        traps = ''.join(f'{label}:throw std::runtime_error("unselected edge {label}");\n'
                        for label in sorted(exits))
        functions.append(f'void {name}(Cpu&c,std::uint32_t entry,std::uint32_t depth)'
                         f'{{{body}\nreturn;\n{traps}}}\n')
    return ''.join(functions)


def run_menu_source(name, ranges, expected, *, table=None, require_elf=False):
    stage = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')
    if not stage or not (stage / 'unit_0075.cpp').is_file():
        raise SkipTest('requires retail AOT unit 0075')
    unit = (stage / 'unit_0075.cpp').read_text()
    assert hashlib.sha256(unit.encode()).hexdigest() == UNIT_SHA, 'retail menu unit drift'
    if table or require_elf:
        elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
        if not elf or not elf.is_file():
            raise SkipTest('requires Japanese retail ELF')
        image = elf.read_bytes()
        assert hashlib.sha256(image).hexdigest() == ELF_SHA, 'retail ELF drift'

    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not shutil.which(compiler[0]):
        raise SkipTest('requires C++20 compiler')
    fixture = (TESTS / f'{name}.cpp').read_text()
    marker = '/* ORIGINAL_FUNCTIONS */'
    assert fixture.count(marker) == 1
    with tempfile.TemporaryDirectory() as temporary:
        work = Path(temporary)
        source = work / 'menu.cpp'
        source.write_text(fixture.replace(marker, original_functions(unit, ranges)))
        executable = work / 'menu'
        subprocess.run([*compiler, '-std=c++20', '-O1', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-no-pie', '-I', TESTS,
                        '-I', TESTS.parent / 'upstream/runtime/runtime/include',
                        source, '-o', executable], check=True, timeout=90)
        command = [executable]
        if table:
            address, length = table
            offset = address - 0xff000
            (work / 'table').write_bytes(image[offset:offset + length])
            command.append(work / 'table')
        env = dict(os.environ, ASAN_OPTIONS=os.environ.get('ASAN_OPTIONS', '') + ':detect_leaks=0')
        result = subprocess.run(command, env=env, check=True, stdout=subprocess.PIPE,
                                text=True, timeout=30)
        assert expected in result.stdout, result.stdout
