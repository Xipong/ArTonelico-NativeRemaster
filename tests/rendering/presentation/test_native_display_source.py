"""Real source bank author, retired SDK publication and native surface lifetimes."""
import importlib.util
import os
from pathlib import Path
import re
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]


def instrumenter():
    spec = importlib.util.spec_from_file_location('display_author', ROOT / 'tools/instrument_display_units.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def extract(raw, elf, out):
    module = instrumenter()
    data = elf.read_bytes()
    sources = {name: (raw/name).read_bytes() for name in {row[0] for row in module.SPANS}}
    module.validate(sources, data)
    main = module.block(sources['unit_0001.cpp'].decode(), 0x106320, 0x10694c)
    sdk = sources[module.OWNER].decode()
    original = '\n'.join(module.block(sdk, first, last) for first, last in (
        (0x33cff0, 0x33d190), (0x33d2a8, 0x33d9d0), (0x33ec78, 0x33f350)))
    native = module.block(module.instrument_unit(sdk, data), 0x33ef60, 0x33efc0)
    descriptor_source = sources[module.TEXTURE_OWNER].decode()
    descriptor = module.block(descriptor_source, 0x10d1ec, 0x10d3b4)
    native_descriptor = module.block(module.instrument_texture_descriptors(descriptor_source), 0x10d1ec, 0x10d3b4)
    dimensions = module.block((raw/'unit_0002.cpp').read_text(), 0x109f70, 0x10a064)
    callees = sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,', main+original+descriptor+dimensions)))
    lines = [module.prefix(data), 'namespace proof {']
    lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in callees]
    lines += ['}', 'namespace oracle { using namespace ps2;using namespace proof;']
    for name, body in (('main_run', main), ('sdk_run', original), ('native_run', native),
                       ('descriptor_run', descriptor), ('native_descriptor_run', native_descriptor),
                       ('dimensions_run', dimensions)):
        entries = re.findall(r'^L_([0-9A-F]{8}):$', body, re.M)
        dispatch = 'switch(pc){'+''.join(f'case 0x{pc}u:goto L_{pc};' for pc in entries)
        dispatch += 'default:throw std::runtime_error("unexpected oracle entry");}'
        # Preserve the three-argument AOT ABI for the original musttail exits.
        # Clang rejects a tail call from a two-argument extraction wrapper to
        # an unchanged generated unit with (Cpu&, entry, depth).
        lines += [f'void {name}(Cpu&c,unsigned pc,[[maybe_unused]]unsigned depth=0){{', dispatch, body, '}']
    lines += ['}', 'namespace proof {', 'unsigned sdk_pc(unsigned entry) {switch(entry){']
    for entry, pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', sdk):
        if f'L_{pc}:\n' in original:
            lines += [f'case {entry}u:return 0x{pc}u;']
    lines += ['default:return 0;}}', '}']
    out.write_text('\n'.join(lines)+'\n')
    return module, sources, data


@pytest.fixture(scope='module')
def display_source(tmp_path_factory):
    raw, elf = os.environ.get('AT1_GENERATED'), os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires pinned retail AT1_ELF and raw AT1_GENERATED')
    directory = tmp_path_factory.mktemp('native-display-source')
    extract(Path(raw), Path(elf), directory/'native_display_source_oracle.inc')
    binary = directory/'native-display-source'
    command = [*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-attributes',
               '-I'+str(directory), '-I'+str(ROOT/'native'),
               '-I'+str(ROOT/'upstream/runtime/runtime/include'),
               str(Path(__file__).with_name('native_display_source_cpu.cpp')), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    subprocess.run(command, check=True, timeout=90)
    return binary, elf


@pytest.mark.parametrize('case', ['publisher', 'frame', 'restore', 'guards', 'lifetime', 'descriptors'])
def test_source_display_result(display_source, case):
    binary, elf = display_source
    result = subprocess.run([binary, elf, case], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0 and f'PASS {case}' in result.stdout, result.stdout+result.stderr


def test_changed_display_author_is_rejected(raw_aot):
    module = instrumenter()
    sources = {name: (raw_aot/name).read_bytes() for name in {row[0] for row in module.SPANS}}
    data = Path(os.environ['AT1_ELF']).read_bytes()
    module.validate(sources, data)
    for name, before, after in (
        ('unit_0001.cpp', b'c.r[15].w[0] + 2048u', b'c.r[15].w[0] + 2049u'),
        ('unit_0020.cpp', b'0u + 640u', b'0u + 641u'),
        ('unit_0003.cpp', b'c.r[16].d[0] ^ 3ull', b'c.r[16].d[0] ^ 2ull'),
        ('unit_008F.cpp', b'c.r[5].d[0] & 1ull', b'c.r[5].d[0] & 0ull'),
    ):
        changed = dict(sources)
        # Restrict the mutation to the authenticated author span, even when
        # another unrelated routine has an identical arithmetic expression.
        first, last = next((a,b) for n,a,b,*_ in module.SPANS if n == name and before in module.block(sources[n].decode(),a,b).encode())
        source = sources[name].decode()
        body = module.block(source, first, last)
        changed[name] = source.replace(body, body.replace(before.decode(),after.decode(),1),1).encode()
        with pytest.raises(ValueError):
            module.validate(changed, data)
