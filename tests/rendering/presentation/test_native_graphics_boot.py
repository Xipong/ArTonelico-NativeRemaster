"""Retail boot/material authors and final native display call sites, without transport."""
import importlib.util
import os
from pathlib import Path
import re
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]


def load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT/'tools'/f'{name}.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def extract(raw, elf, out):
    boot = load('instrument_graphics_boot_units')
    display = load('instrument_display_units')
    cadence = load('instrument_frame_finish_units')
    data = elf.read_bytes()
    sources = {name: (raw/name).read_text() for name in set(boot.SPANS)|{display.OWNER,'unit_0002.cpp'}}
    transformed = {name: boot.instrument_unit(name, source, data) for name, source in sources.items()}
    transformed[boot.OWNER] = cadence.instrument_unit(boot.OWNER, transformed[boot.OWNER], data)
    sdk = sources[display.OWNER]
    material = sources['unit_008D.cpp']
    parts = {
        'main': boot.block(transformed[boot.OWNER], 0x106320, 0x10694c),
        'publish': display.block(display.instrument_unit(sdk, data), 0x33ef60, 0x33efc0),
        'crt': display.block(sdk, 0x33cff0, 0x33d190),
        'allocation': boot.block(transformed['unit_0000.cpp'], 0x10063c, 0x100940),
        'release': boot.block(transformed['unit_0014.cpp'], 0x1509d0, 0x150a08),
        'descriptors': boot.block(transformed['unit_0003.cpp'], 0x10d1ec, 0x10d3b4),
        'dimensions': boot.block(sources['unit_0002.cpp'], 0x109f70, 0x10a064),
        'defaults': boot.block(sources[boot.OWNER], 0x10642c, 0x1064f0)+'    return;\n',
        'setters': ''.join(boot.block(material,a,b) for a,b,*_ in boot.SPANS['unit_008D.cpp']),
    }
    # Actual final-stage labels retain no transport work, including a direct
    # entry into an old continuation. Execute those entries in the guard case.
    for unit in ('008B','008C','008D','008F'):
        name=f'unit_{unit}.cpp'
        parts['retired_'+unit] = ''.join(boot.block(transformed[name],a,b) for a,b,*_ in boot.SPANS[name])
    callees = sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,', ''.join(parts.values()))))
    lines = [boot.prefix(data), display.prefix(data), 'namespace proof {']
    lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in callees]
    lines += ['}', 'namespace oracle { using namespace ps2;using namespace proof;']
    for name,body in parts.items():
        labels = re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
        dispatch = 'switch(pc){'+''.join(f'case 0x{pc}u:goto L_{pc};' for pc in labels)
        dispatch += 'default:throw std::runtime_error("unexpected boot oracle entry");}'
        lines += [f'void {name}([[maybe_unused]]Cpu&c,unsigned pc,[[maybe_unused]]unsigned depth=0){{',dispatch,body,'}']
    lines += ['}', 'namespace proof {']
    for unit in ('008D','008F'):
        lines += [f'unsigned pc_{unit}(unsigned entry){{switch(entry){{']
        for entry,pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',sources[f'unit_{unit}.cpp']):
            lines += [f'case {entry}u:return 0x{pc}u;']
        lines += ['default:throw std::runtime_error("unexpected source unit entry");}}']
    lines += ['}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def graphics_boot(tmp_path_factory):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires pinned retail AT1_ELF and raw AT1_GENERATED')
    directory=tmp_path_factory.mktemp('graphics-boot')
    extract(Path(raw),Path(elf),directory/'native_graphics_boot_oracle.inc')
    binary=directory/'graphics-boot'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
             '-Wno-unused-label','-Wno-attributes','-I'+str(directory),'-I'+str(ROOT/'native'),
             '-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(Path(__file__).with_name('native_graphics_boot_cpu.cpp')),'-o',str(binary)]
    if os.environ.get('AT1_UI_SANITIZE')=='1':
        command += ['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    build=subprocess.run(command,capture_output=True,text=True,timeout=90)
    assert build.returncode==0,build.stdout+build.stderr
    return binary,elf


@pytest.mark.parametrize('case',['boot','frame','material','guards'])
def test_native_graphics_boot(graphics_boot,case):
    binary,elf=graphics_boot
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=30)
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
