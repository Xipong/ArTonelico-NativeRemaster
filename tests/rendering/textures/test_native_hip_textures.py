"""Execute both pinned HiP texture authors and their native replacements."""
import importlib.util
import os
from pathlib import Path
import re
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]


def instrumenter():
    spec = importlib.util.spec_from_file_location('hip_texture_author', ROOT/'tools/instrument_hip_texture_units.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def extract(raw, elf, out):
    module = instrumenter()
    data = elf.read_bytes()
    sources = {name: (raw/name).read_text() for name in module.OWNERS}
    module.validate(sources, data)
    scopes = {
        'unit_0013.cpp': ((0x14f1b0, 0x14f200), (0x14f364, 0x14f3f8)),
        'unit_008D.cpp': ((0x336480, 0x337098),),
        'unit_008E.cpp': ((0x33a060, 0x33b1f0), (0x33b238, 0x33b7a8), (0x33ba20, 0x33bb50), (0x33bb78, 0x33bba0)),
    }
    bodies = {}
    for name, spans in scopes.items():
        for variant, source in [('oracle', sources[name]), ('native', module.instrument_unit(sources[name], name, data))]:
            bodies[variant, name] = '\n'.join(module.block(source, lo, hi)+
                ('L_0014F200:\n    c.pc=0x14f200;return;\n' if hi==0x14f200 else '') for lo, hi in spans)
    calls = sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,', '\n'.join(bodies.values()))))
    lines = [module.prefix(data), 'namespace proof {']
    lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in calls]
    lines += ['}', 'namespace extracted {using namespace ps2;using namespace proof;']
    for (variant, name), body in bodies.items():
        # The original computed branch still reads its actual ELF table. Only
        # the generated dispatcher is replaced with this local PC dispatcher.
        body = re.sub(r'c\.pc = t; if \(t - 0x[0-9A-F]+u < 16384u\).*?return dispatch\(c, 0u, depth\);',
                      'pc=t;goto dispatch_pc;', body)
        labels = re.findall(r'^L_([0-9A-F]{8}):$', body, re.M)
        lines += [f'void {variant}_{name[:-4]}(Cpu&c,unsigned pc){{constexpr unsigned depth=0;',
                  'dispatch_pc:switch(pc){'+''.join(f'case 0x{pc}u:goto L_{pc};' for pc in labels)+
                  'default:throw std::runtime_error("unexpected HiP source PC");}', body, '}']
    lines += ['}', 'namespace proof {']
    for name in module.OWNERS:
        lines += [f'unsigned pc_{name[:-4]}(unsigned entry){{switch(entry){{']
        lines += [f'case {entry}u:return 0x{pc}u;' for entry, pc in
                  re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', sources[name])]
        lines += ['default:throw std::runtime_error("unexpected HiP source dispatch entry");}}']
    lines += ['}']
    out.write_text('\n'.join(lines)+'\n')
    return module, sources, data


@pytest.fixture(scope='module')
def hip_author():
    raw, elf = os.environ.get('AT1_GENERATED'), os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires pinned retail AT1_ELF and raw AT1_GENERATED')
    return Path(raw), Path(elf)


@pytest.fixture(scope='module')
def hip_source(hip_author, tmp_path_factory):
    raw, elf = hip_author
    directory = tmp_path_factory.mktemp('native-hip-textures')
    extract(raw, elf, directory/'native_hip_texture_oracle.inc')
    binary = directory/'native-hip-textures'
    command = [*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-attributes',
               '-I'+str(directory), '-I'+str(ROOT/'native'),
               '-I'+str(ROOT/'upstream/runtime/runtime/include'),
               '-I'+str(ROOT/'upstream/runtime/runtime/src/render/gpu'),
               str(Path(__file__).with_name('native_hip_textures_cpu.cpp')), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    subprocess.run(command, check=True, timeout=120)
    return binary, elf


@pytest.mark.parametrize('case', ['embedded', 'tim2', 'ordering', 'submission', 'section-material', 'lifetime', 'restore',
                                 'producers', 'continuations', 'guards', 'invalid'])
def test_source_hip_texture_result(hip_source, case):
    binary, elf = hip_source
    result = subprocess.run([binary, elf, case], capture_output=True, text=True, timeout=45)
    assert result.returncode == 0 and f'PASS {case}' in result.stdout, result.stdout+result.stderr


def test_changed_hip_texture_author_is_rejected(hip_author):
    raw, elf = hip_author
    module = instrumenter()
    data = elf.read_bytes()
    sources = {name: (raw/name).read_text() for name in module.OWNERS}
    module.validate(sources, data)
    for name, first, last, *_ in module.SPANS:
        changed = dict(sources)
        body = module.block(sources[name], first, last)
        changed[name] = sources[name].replace(body, body + '\n    c.budget -= 1;\n', 1)
        with pytest.raises(ValueError):
            module.validate(changed, data)
