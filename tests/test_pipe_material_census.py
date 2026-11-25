"""Exact private composer, retail TIM2 parser, script ring and FX queue; no GPU."""
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT/'tools'
sys.path.insert(0, str(TOOLS))
from artonelico_resources import decompress_lzr, read_elf_index
from asset_registry import fp_tables
import instrument_authored_effect_units as authored
import instrument_pipe_material_census as pipe
import instrument_texture_label_units as labels
from resource_profile import load_profile


SLICES = {
    '0003': [(0x10c5d8, 0x10c638), (0x10d0b0, 0x10d148), (0x10d520, 0x10d804)],
    '003A': [(0x1e9944, 0x1e9a84), (0x1e9d7c, 0x1e9df4), (0x1e9e0c, 0x1e9e48),
             (0x1ea0a0, 0x1ea0c8), (0x1ea17c, 0x1ea184), (0x1ea3e4, 0x1ea43c),
             (0x1ea4cc, 0x1ea534), (0x1eb000, 0x1eb050), (0x1eb08c, 0x1eb0d8),
             (0x1eb9d4, 0x1eba78)],
    '001C': [(0x173d3c, 0x173de4), (0x173e00, 0x173e60), (0x173f34, 0x173f3c)],
    '001D': [(0x174188, 0x1741dc)],
    '007E': [(0x2fb470, 0x2fb4b8)],
    '007F': [(0x2fc050, 0x2fc098), (0x2fc1e8, 0x2fc230), (0x2fc3c0, 0x2fc3d0)],
}


def witness_source(directory):
    """Retain generated branches and entry tables. Trap excluded fallthroughs."""
    parts = [f'void unit_{n}(Cpu &, unsigned, unsigned);' for n in SLICES]
    for n, spans in SLICES.items():
        text = (directory/f'unit_{n}.cpp').read_text()
        blocks = []
        for start, stop in spans:
            code = pipe.body(text, start, stop)
            code = re.sub(r'unit_([0-9A-F]+)\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+)u;',
                          lambda m: m[0] if m[1] in SLICES and int(m[2], 16) != 0x10c8d4 else
                          f'external(c, {m[2]}u); else {{ c.pc = {m[2]}u;', code)
            end = ('c.pc=0x2fc3d0; return;' if stop == 0x2fc3d0 else
                   f'throw std::logic_error("removed fallthrough {stop:#x}");')
            blocks += [code, f'\nL_{stop:08X}:\n    {end}\n']
        # 1E9D7C first selects the variant branch from authenticated ELF RAM.
        code = ''.join(blocks)
        labels = set(re.findall(r'^(L_[A-F0-9]+):', code, re.M))
        references = set(re.findall(r'goto (L_[A-F0-9]+);', code))
        cases = [m[0] for m in re.finditer(r'case \d+u: goto (L_[A-F0-9]+);', text) if m[1] in labels]
        assert cases
        entries = re.search(rf'const std::uint16_t entries_{n}\[\d+\] = \{{.*?\n\}};', text, re.S)
        assert entries
        parts.extend((entries[0], f'void unit_{n}(Cpu &c,unsigned entry,unsigned depth) {{',
                      'dispatch_entry: switch(entry) {', *cases,
                      f'default: throw std::logic_error("unselected generated entry {n}:" + std::to_string(entry)); }}', code,
                      *(f'{x}: throw std::logic_error("unselected branch {x}");' for x in sorted(references-labels)), '}'))
    return '\n'.join(parts)


def predecessor_bytes(aot, name, receipt):
    blob = (aot/name).read_bytes()
    if not receipt:
        return blob
    assert sha256(blob).hexdigest() == receipt['files'][name]
    expected = receipt['input']['files'][name]
    if sha256(blob).hexdigest() == expected:
        return blob
    # The retained tree may be the final output. Among this stage's owned
    # inputs only the shared flush unit has label edits; undo exactly those.
    assert name == 'unit_0001.cpp'
    text = blob.decode('ascii')
    if text.startswith(labels.FLUSH_PREFIX):
        prior = labels.inverse_flush(text)
        assert labels.instrument_flush(prior) == text
    else:
        prefix = '#include "at1_native_packets.hpp"\n'
        assert text.startswith(prefix)
        prior = text.removeprefix(prefix)
        for pc in (0x106320, 0x1068c0, 0x1069d0, 0x106a90, 0x106bf4):
            label = f'L_{pc:08X}:\n'
            combined = label + '    at1::native_packets::discard_pending();\n'
            assert prior.count(combined) == 1
            prior = prior.replace(combined, label, 1)
    assert sha256(prior.encode('ascii')).hexdigest() == expected
    return prior.encode('ascii')


def test_private_pipe_census(tmp_path):
    private = Path(os.getenv('AT1_PRIVATE_ROOT') or ROOT.parents[1]/'builds/ArTonelicoNative/private')
    data = Path(os.getenv('AT1_EFFECT_DATA') or private/'game-data/retail-2f0a3fe2-components')
    aot = Path(os.getenv('AT1_PIPE_AOT_PREDECESSOR') or private/'generated/native-pc-retail-r3-20261118-v2')
    elf, rpk = data/'boot.elf', data/'assets/RPK.BIN'
    required = set(authored.SITES)|set(authored.SCOPES)|set(pipe.PINS)
    if not all(p.is_file() for p in (elf, rpk, *(aot/n for n in required))):
        pytest.skip('requires exact retail ELF/RPK and authored-effect AOT predecessor')
    raw = elf.read_bytes()
    pipe.authenticate_elf(raw)
    label_receipt = aot/'at1-texture-label-instrumentation.json'
    label_binding = json.loads(label_receipt.read_text()) if label_receipt.is_file() else None

    # Apply the actual patch on owned copies and use the original composer's
    # snapshot/apply CLI with the additional binding, not an ad hoc generator.
    root = tmp_path/'private'
    for file, (before, _) in pipe.inputs(ROOT).items():
        path = root/file
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(before)
    patch = subprocess.check_output([sys.executable, TOOLS/'instrument_pipe_material_census.py', ROOT])
    for args in (['--check'], []):
        subprocess.run(['git', 'apply', *args], input=patch, cwd=root, check=True)
    for file, (_, after) in pipe.inputs(ROOT).items():
        assert (root/file).read_text() == after
    with pytest.raises(ValueError, match='already staged'):
        pipe.inputs(root)
    prior = tmp_path/'aot-prior'
    prior.mkdir()
    for name in required:
        (prior/name).write_bytes(predecessor_bytes(aot, name, label_binding))
    bound, output = tmp_path/'binding.json', tmp_path/'aot-composed'
    command = [sys.executable, root/pipe.COMPOSER]
    common = ['--qualification', '--elf', elf, '--input', prior, '--binding', bound]
    child = {**os.environ, 'PYTHONPATH': str(TOOLS)}
    subprocess.run([*command, 'snapshot', *common], env=child, check=True)
    subprocess.run([*command, 'apply', *common, '--output', output], env=child, check=True)
    binding = json.loads(bound.read_text())
    assert binding['pipe_instrumenter_sha256'] == sha256(
        (TOOLS/'instrument_pipe_material_census.py').read_bytes()).hexdigest()
    assert all(change['before'] != change['after'] for change in binding['units'].values())
    # Next-stage shared-flush guard still accepts the exact composed source.
    labels.instrument_flush((output/'unit_0001.cpp').read_text())
    prior_body = prior/'unit_003A.cpp'
    original = prior_body.read_bytes()
    prior_body.write_bytes(original.replace(b'+ 30128u);\n', b'+ 30112u);\n'))
    rejected = subprocess.run([*command, 'apply', *common, '--output', tmp_path/'refused'],
                              env=child, capture_output=True, text=True, check=False)
    assert rejected.returncode and 'pipe AOT body drift' in rejected.stderr
    assert not (tmp_path/'refused').exists()
    prior_body.write_bytes(original.replace(b'case 380u: goto L_001EB08C;', b'case 380u: goto L_001EB050;'))
    rejected = subprocess.run([*command, 'apply', *common, '--output', tmp_path/'refused'],
                              env=child, capture_output=True, text=True, check=False)
    assert rejected.returncode and 'pipe AOT entry drift' in rejected.stderr
    assert not (tmp_path/'refused').exists()

    (tmp_path/'pipe_census_slices.inc').write_text(witness_source(output))
    (_, root_member, _, _, members), = [row for row in fp_tables(raw, read_elf_index(raw, rpk.stat().st_size), load_profile())
                                       if row[1].name == 'fpack/effect.fp']
    paths = []
    with rpk.open('rb') as reader:
        for member, name, expected in (
            (32, 'pipe_1', '06d901b6c85e8d4c5760940900655be26ef86b7cebfe4c84e65d0330c6614426'),
            (34, 'pipe_3', '46c9d24096c6d7b706d4e959d72b7b59fefb605e304ed6745e068f7462acc0c3'),
        ):
            item = members[member]
            assert item.name == f'res/TIM/effect/{name}.tm2.lzr'
            reader.seek(root_member.offset + item.offset)
            data = decompress_lzr(reader.read(item.size), maximum_size=17472)
            assert sha256(data).hexdigest() == expected
            paths.append(tmp_path/(name+'.tm2'))
            paths[-1].write_bytes(data)
    rt = ROOT/'upstream/runtime/runtime'
    exe = tmp_path/'pipe-census'
    subprocess.run([*shlex.split(os.getenv('CXX', 'clang++')), '-std=c++20', '-mavx2', '-O1', '-Wall', '-Wextra',
                    '-Werror', '-Wno-unused-label', '-Wno-unused-parameter', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-I'+str(rt/'include'), '-I'+str(tmp_path),
                    ROOT/'tests/pipe_material_census_cpu.cpp', root/pipe.ASSETS, '-o', exe], check=True, timeout=120)
    on, off = [subprocess.run([exe, elf, *paths], env={**child, 'AT1_MATERIAL_CENSUS': setting},
                              capture_output=True, text=True, timeout=30) for setting in ('33147:33155', '')]
    for result in (on, off):
        assert result.returncode == 0, result.stdout + result.stderr
    assert on.stdout == off.stdout and off.stderr == ''
    rows = [dict(part.split('=', 1) for part in line.split()[1:]) for line in on.stderr.splitlines()]
    assert all('gap' not in row for row in rows)
    commits = [row for row in rows if row['kind'] == 'fx-commit']
    assert [(row['id'], row['origin'], row['ee'], row['producer_ee']) for row in commits] == [
        ('263', '2fb4b0', '33151', '33145'), ('265', '2fc228', '33151', '33145'),
        ('263', '2fb4b0', '33151', '33151'),
    ]
    assert [int(row['generation']) for row in commits] == [1, 2, 4]
    assert [row['reason'] for row in rows if row['kind'] == 'refusal'] == [
        'source-lease-stale', 'source-copy-drift', 'fx-record-drift', 'source-lease-stale', 'no-producer',
    ]
