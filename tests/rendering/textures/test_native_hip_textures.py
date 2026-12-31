"""Execute both pinned HiP texture authors and their native replacements."""
from pathlib import Path
import re

import pytest

from aot_slices import entry_pc_function, pc_dispatch
from native_compilation_fixture import assert_raw_mutations_rejected, planned_sources
from aot_stage import source_block as block
from retail_render_probe import build_probe, check_case, retail_inputs

ROOT = Path(__file__).resolve().parents[3]


SPANS = (
    ('unit_0013.cpp', 0x14f1b0, 0x14f1f0),
    ('unit_0013.cpp', 0x14f380, 0x14f3c0),
    ('unit_008B.cpp', 0x32d5b8, 0x32d808),
    ('unit_008B.cpp', 0x32f710, 0x32fa58),
    ('unit_008D.cpp', 0x336480, 0x337098),
    ('unit_008E.cpp', 0x33a060, 0x33b1f0),
    ('unit_008E.cpp', 0x33b238, 0x33b7a8),
    ('unit_008E.cpp', 0x33b9f8, 0x33bba0),
)
OWNERS = tuple(sorted({row[0] for row in SPANS}))


def extract(raw, elf, out):
    sources = {name: (raw/name).read_text() for name in OWNERS}
    compiled = planned_sources(raw, elf, ('resource',), output=out.parent)
    scopes = {
        'unit_0013.cpp': ((0x14f1b0, 0x14f200), (0x14f364, 0x14f3f8)),
        'unit_008D.cpp': ((0x336480, 0x337098),),
        'unit_008E.cpp': ((0x33a060, 0x33b1f0), (0x33b238, 0x33b7a8), (0x33ba20, 0x33bb50), (0x33bb78, 0x33bba0)),
    }
    bodies = {}
    for name, spans in scopes.items():
        for variant, source in [('oracle', sources[name]), ('native', compiled[name])]:
            bodies[variant, name] = '\n'.join(block(source, lo, hi)+
                ('L_0014F200:\n    c.pc=0x14f200;return;\n' if hi==0x14f200 else '') for lo, hi in spans)
    calls = sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,', '\n'.join(bodies.values()))))
    lines = ['#include "at1_hip_textures.hpp"', 'namespace proof {']
    lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in calls]
    lines += ['}', 'namespace extracted {using namespace ps2;using namespace proof;']
    for (variant, name), body in bodies.items():
        # The original computed branch still reads its actual ELF table. Only
        # the generated dispatcher is replaced with this local PC dispatcher.
        body = re.sub(r'c\.pc = t; if \(t - 0x[0-9A-F]+u < 16384u\).*?return dispatch\(c, 0u, depth\);',
                      'pc=t;goto dispatch_pc;', body)
        dispatch = pc_dispatch(body, 'throw std::runtime_error("unexpected HiP source PC");')
        lines += [f'void {variant}_{name[:-4]}(Cpu&c,unsigned pc){{constexpr unsigned depth=0;',
                  'dispatch_pc:' + dispatch, body, '}']
    lines += ['}', 'namespace proof {']
    for name in OWNERS:
        lines += entry_pc_function('pc_' + name[:-4], sources[name],
                                   'throw std::runtime_error("unexpected HiP source dispatch entry");')
    lines += ['}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def hip_author():
    raw, elf = retail_inputs()
    return Path(raw), Path(elf)


@pytest.fixture(scope='module')
def hip_source(hip_author, tmp_path_factory):
    raw, elf = hip_author
    directory = tmp_path_factory.mktemp('native-hip-textures')
    extract(raw, elf, directory/'native_hip_texture_oracle.inc')
    binary = directory/'native-hip-textures'
    return build_probe(binary, elf, Path(__file__).with_name('native_hip_textures_cpu.cpp'),
                       compiler='c++', includes=(ROOT / 'upstream/runtime/core/runtime/src/render/gpu',))


@pytest.mark.parametrize('case', ['embedded', 'tim2', 'ordering', 'submission', 'section-material', 'lifetime', 'restore',
                                 'producers', 'continuations', 'guards', 'invalid'])
def test_source_hip_texture_result(hip_source, case):
    check_case(hip_source, case, timeout=45)


def test_changed_hip_texture_author_is_rejected(hip_author, tmp_path):
    raw, elf = hip_author
    sources = {name: (raw/name).read_text() for name in OWNERS}
    mutations = []
    for name, first, last, *_ in SPANS:
        body = block(sources[name], first, last)
        changed = sources[name].replace(body, body + '\n    c.budget -= 1;\n', 1)
        assert changed != sources[name]
        mutations.append((name, changed.encode()))
    assert_raw_mutations_rejected(tmp_path, mutations, raw=raw, elf=elf)
