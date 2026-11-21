#!/usr/bin/env python3
"""Bind/copy fresh owned EE output; inject direct-label AT1 presentation guards.
Never changes input, runtime, SDK or existing output. Review snapshot before apply.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
from compile_native_text_overlay import BINDING, load_json, exact_keys

HOOKS = {
    0x195D74: ('set32(c.r[29], c.r[29].w[0] - 304u);', 0x27bdfed0),
    0x196014: ('set32(c.r[2], 0u + 1u);', 0x24020001),
    0x1321D4: ('set32(c.r[14], c.r[14].w[0] + c.r[15].w[0]);', 0x01cf7021),
    0x132CD8: ('set32(c.r[13], c.r[13].w[0] + c.r[15].w[0]);', 0x01af6821),
    0x13F2E8: ('st32((c.r[17].w[0] + 64u), c.r[16].w[0]);', 0xae300040),
    0x13F444: ('set32(c.r[29], c.r[29].w[0] - 32u);', 0x27bdffe0),
    0x131440: ('set32(c.r[29], c.r[29].w[0] - 32u);', 0x27bdffe0),
    0x18BDD0: ('set32(c.r[29], c.r[29].w[0] - 80u);', 0x27bdffb0),
    0x1401E0: ('c.r[4].d[0] = c.r[22].d[0] + 0ull;', 0x02c0202d),
}

# The #0 dialogue path uses HYM_U/14 and HYM_L/15 descriptor records in one
# run. The old loop puts only the first record's TEX0 in the GIF header. Keep
# the original loop and cap its next chunk just before it consumes the count.
HYMMNOS_BATCH = '''L_00119F44:
    c.r[14].d[0] = c.r[13].sd[0] < 255ll ? 1ull : 0ull;
    set32(c.r[15], 0u + 254u);
    c.r[21].d[0] = c.r[13].d[0] + 0ull;
    if (c.r[14].d[0] == 0) c.r[21].d[0] = c.r[15].d[0];
'''
HYMMNOS_SPLIT = '''    { // TIM #0 dialogue only; preserve the original packet writer and cursor.
        const auto sp = c.r[29].w[0], index = c.r[23].w[0], count = c.r[21].w[0];
        constexpr std::uint32_t table = 0x0040E678u;
        if (count > 1 && index < 256 && count <= 256 - index &&
            !(sp & 15u) && sp <= kRamSize - 4228u &&
            ld32(sp + 4216u) == 0x00119A88u && ld32(sp + 4224u) == 0x00133A2Cu) {
            const auto slot = [&](unsigned i) -> unsigned {
                const auto record = ld32(sp + 16u * (index + i));
                if (record < table || record >= table + 63u * 20u || (record - table) % 20u)
                    return 0;
                return ld16(record);
            };
            const auto first = slot(0);
            if (first == 14 || first == 15) {
                for (unsigned i = 1; i < count; ++i) {
                    const auto next = slot(i);
                    if (next == first) continue;
                    if (next == 14 || next == 15) c.r[21].d[0] = i;
                    break;
                }
            }
        }
    }
'''


def instrument_hymmnos_packets(source, elf):
    """Compose after consumers that pin the complete original unit_0006."""
    if sha(elf) != BINDING['elf_sha256']:
        raise ValueError('unsupported Hymmnos packet ELF')
    subtract = '    set32(c.r[13], c.r[13].w[0] - c.r[21].w[0]);\n'
    anchor = HYMMNOS_BATCH + subtract
    if source.count(anchor) != 1 or HYMMNOS_SPLIT in source:
        raise ValueError('Hymmnos packet batch-count seam drift')
    return source.replace(anchor, HYMMNOS_BATCH + HYMMNOS_SPLIT + subtract, 1)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def inventory(folder):
    folder = Path(folder)
    if folder.is_symlink() or not folder.is_dir():
        raise ValueError('input must be a real generated directory')
    result = {}
    for p in sorted(folder.rglob('*')):
        if p.is_symlink() or not p.is_file():
            raise ValueError('generated input symlink/subdirectory refused')
        if p.stat().st_size > 16 << 20:
            raise ValueError('generated file size bound')
        result[p.name] = sha(p.read_bytes())
    if 'units.hpp' not in result or not any(re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', n) for n in result):
        raise ValueError('missing generated units.hpp/unit sources')
    if len(result) > 4096:
        raise ValueError('generated file count bound')
    return result


def snapshot(folder, elf):
    data = Path(elf).read_bytes()
    if sha(data) != BINDING['elf_sha256']:
        raise ValueError('unsupported actual ELF')
    for pc, (_, word) in HOOKS.items():
        if struct.unpack_from('<I', data, pc-0xff000)[0] != word:
            raise ValueError('hook source instruction drift')
    return {'format': 'at1-text-unit-input-v1', 'elf_sha256': sha(data), 'files': inventory(folder)}


def instrument(folder, output, elf, binding):
    folder, output = Path(folder), Path(output)
    if output.exists() or output.is_symlink():
        raise ValueError('refusing existing output; supply fresh OWNED generated destination')
    if output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('input/output overlap')
    exact_keys(binding, ('format', 'elf_sha256', 'files'), 'generated input binding')
    if binding != snapshot(folder, elf):
        raise ValueError('source/generated input hash binding drift')
    files = {n: (folder/n).read_bytes() for n in binding['files']}
    if {n: sha(data) for n, data in files.items()} != binding['files']:
        raise ValueError('generated input changed during bound copy')
    targets = {}
    for pc, (first, _) in HOOKS.items():
        label = f'L_{pc:08X}:'
        hits = []
        for name, data in files.items():
            if not name.endswith('.cpp'):
                continue
            text = data.decode('utf-8', errors='strict')
            if 'at1_text::observe' in text or 'at1_text_overlay.hpp' in text:
                raise ValueError('input already instrumented')
            matches = list(re.finditer(r'^'+re.escape(label)+r'\n', text, re.M))
            hits.extend((name, m) for m in matches)
        if len(hits) != 1:
            raise ValueError('missing/duplicate hook label: '+label)
        name, m = hits[0]
        if not re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', name):
            raise ValueError('unknown hook label owner: '+name)
        text = files[name].decode('utf-8')
        after = text[m.end():]
        # Optional original void probe stays after our guard; never considered a skip.
        after = re.sub(r'^    probe\(c, 0x'+f'{pc:08X}'+r'u\);\n', '', after, count=1)
        if not after.startswith('    '+first+'\n'):
            raise ValueError('unknown hook instruction/label form: '+label)
        targets[pc] = name
    transformed = dict(files)
    for pc, name in targets.items():
        text = transformed[name].decode('utf-8')
        label = f'L_{pc:08X}:'
        text = text.replace(label+'\n', label+f'\n    if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;\n', 1)
        if '#include "at1_text_overlay.hpp"' not in text:
            if not text.startswith('#include "units.hpp"\n'):
                raise ValueError('unknown generated include preamble')
            text = '#include "at1_text_overlay.hpp"\n'+text
        transformed[name] = text.encode('utf-8')
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-text-unit-output-v1', 'input': binding,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'adapter_sources': {n: sha((project/n).read_bytes()) for n in
                                   ('native/at1_text_overlay.hpp', 'native/at1_text_overlay.cpp', 'native/at1_text_flow.hpp')},
               'hooks': {f'{pc:08X}': name for pc, name in sorted(targets.items())},
               'files': {name: sha(b) for name, b in transformed.items()}}
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()  # exclusively owned after all validation, never mutate input
    try:
        for name, data in transformed.items():
            with (output/name).open('xb') as f:
                f.write(data)
        (output/'at1-text-instrumentation.json').write_text(json.dumps(receipt, indent=2)+'\n')
    except BaseException:
        shutil.rmtree(output)  # only the directory exclusively created above
        raise
    return receipt


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('operation', choices=('snapshot', 'apply'))
    p.add_argument('--input', type=Path, required=True)
    p.add_argument('--elf', type=Path, required=True)
    p.add_argument('--binding', type=Path, required=True)
    p.add_argument('--output', type=Path)
    a = p.parse_args()
    if a.operation == 'snapshot':
        if a.binding.exists():
            p.error('refusing existing snapshot')
        data = snapshot(a.input, a.elf)
        with a.binding.open('x', encoding='utf-8') as f:
            json.dump(data, f, indent=2)
        print('generated input snapshot created; review/bind it before apply')
    else:
        if a.output is None:
            p.error('apply requires --output')
        result = instrument(a.input, a.output, a.elf, load_json(a.binding, 4 << 20))
        print(json.dumps({'hooks': result['hooks'], 'output_files': len(result['files'])}))


if __name__ == '__main__':
    main()
