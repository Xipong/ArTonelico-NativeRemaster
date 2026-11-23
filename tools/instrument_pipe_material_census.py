#!/usr/bin/env python3
"""Emit a private patch for the exact authored-effect composer and asset owner.

Generate against an owned checkout, then git apply --check before applying
and take the usual source binding for --qualify-authored-effects. For a joint
run, apply the existing material-origin patch in the private checkout first,
then generate this overlay there. This tool never changes GS sources.
AT1_MATERIAL_CENSUS=first:last enables the EE FX witness. Its rows prove FX
ring publication, not the draw or GPU reader that followed it.
"""
from hashlib import sha256
from pathlib import Path
from struct import unpack
import argparse
import difflib
import re
import sys

from instrument_effect_asset_units import authenticate_elf, body, instrument_unit
from instrument_material_origin_census import ASSETS, insert

COMPOSER = 'tools/instrument_authored_effect_units.py'
HEADER = '#include "at1_pipe_material_census.hpp"\n'
HOOKS = {
    'unit_0003.cpp': {0x10D7D0: 'source_ready'},
    'unit_003A.cpp': {0x1E9944: 'erase', 0x1E9A04: 'overwrite', 0x1EA3E4: 'produce'},
    'unit_001D.cpp': {0x1741AC: 'committed'},
}
PINS = {
    'unit_0003.cpp': (
        (0x10d520, 0x10d804, '99b2df7d1732f755e6f8605734bfbc2d1e2c63c59d4cb8e51621048989f8e8c3'),
    ),
    'unit_003A.cpp': (
        (0x1e9944, 0x1e9a04, '5afead6c15c3542b28b9874e234ac78688397cdbbf957b7e9c3398b672f055bd'),
        (0x1e9a04, 0x1e9a84, 'bfbd6dadc7cd9408519928632d3d7000950f05517b84dc5075accb6c89944a83'),
        (0x1e9d7c, 0x1e9db8, '4ce96886fbf86ec2493a5bac9f727b48fc582003d4b92b97a3bd378e15b69a3e'),
        (0x1e9db8, 0x1e9df4, '4be1e47980bb5b4edbcb441cc082cb41413e2b07ed11de23ddfc9a36db4a8179'),
        (0x1e9e0c, 0x1e9e48, '0f610bfdcc5e794ee05cd8eb04eeaa1ee3577f9519f99f0364b96dbc7c1bbd03'),
        (0x1ea0a0, 0x1ea0c8, '1e45ac7a56aa86e3de462615ea96c241cd8a2aedf74da994abed16a3403eb5c8'),
        (0x1ea17c, 0x1ea184, '243e16e697d10939b59170f6f48e551d734ca02d6a2e88162060daa4894058bf'),
        (0x1ea3e4, 0x1ea43c, '4d29fa810d6c5159f0478056dcb7e8eea4446e2b0608b817691d90e3be5627ba'),
        (0x1ea4cc, 0x1ea534, '74bda035a612657aaa5499ad64abd09d9a7d962578defe5c1c27fab19e84e12c'),
        (0x1eb000, 0x1eb050, '31100325f87c8a99998410dddd97493438278f6e4b2bd2906f89aa4860bf8a3d'),
        (0x1eb08c, 0x1eb0d8, 'dbd4bb0df9c3f31c2e8f48178d054c48b4ffcd19cb0b0cec636efc6722322f53'),
        (0x1eb9d4, 0x1eba78, '58c6ea6c802568ea807d3788c0bd90ac42f08e3f131fccb13b17cc9ae3eef5cf'),
    ),
    'unit_001C.cpp': (
        (0x173d3c, 0x173de4, '15c0148378077641486085f311e52000108cefa1e1e316121589e68e569a613c'),
        (0x173e00, 0x173e60, '0fc688ae0df6bf5d5aad4aea29aaf889f7d04cc154208008fb94277e61222319'),
        (0x173f34, 0x173f3c, 'ce30b0f1328e657f028dc72b707d2bacbf714aa1d55eb0cb184f895d41052e14'),
    ),
    'unit_001D.cpp': (
        (0x174188, 0x1741dc, '6892edea4c1c60fbcdf75abf0727bc0647f0604d792d8ee4a2ba0ee8ea41b35c'),
    ),
    'unit_007E.cpp': (
        (0x2fb470, 0x2fb4b8, 'a3d6653d34a60d827af81750e06e339a4eb6ced683f73110ff81c43bb27f379b'),
    ),
    'unit_007F.cpp': (
        (0x2fc1e8, 0x2fc230, '230884587a17516f979f7a910a1e209235eac43b2a6f8f3dd38aee9a1eccd3d1'),
        (0x2fc3c0, 0x2fc3d0, 'b783bf90c7988ee030fdab0ed1bbc9819d148fe8c248e3794561b9a767a1c936'),
    ),
}
DISPATCH = {
    0xA20000 + 16880 + 56*4: 0x1E9D7C,
    0xA20000 + 17296: 0x1E9DB8,
    0xA20000 + 17364 + 5*4: 0x1E9E0C,
    0xA20000 + 17624 + 56*4: 0x1EB000,
    0xA20000 + 18040: 0x1EB028,
    0xA20000 + 18108 + 5*4: 0x1EB08C,
    0x993C88: 0x173DA8,
    0x993CCC + 5*4: 0x173E00,
    0x1EB0C8: 0x0C05CF4F,
}
ENTRIES = {
    '0003': ((0x10c5d8, 45), (0x10d0b0, 125), (0x10d520, 153)),
    '003A': ((0x1e9944, 150), (0x1e9a04, 154), (0x1e9d7c, 180), (0x1e9db8, 181),
             (0x1e9e0c, 183), (0x1ea4cc, 237), (0x1eb000, 376), (0x1eb028, 377),
             (0x1eb08c, 380), (0x1eba08, 485)),
    '001C': ((0x173d3c, 339), (0x173da8, 340), (0x173e00, 342)),
    '001D': ((0x174188, 26),),
    '007E': ((0x2fb470, 367),),
    '007F': ((0x2fc1e8, 12), (0x2fc3c0, 23)),
}


def verify_entries(unit, text):
    dense = re.search(rf'const std::uint16_t entries_{unit}\[4096\] = \{{(.*?)\n\}};', text, re.S)
    indices = list(map(int, re.findall(r'\d+', dense[1]))) if dense else []
    base = 0x100000 + int(unit, 16) * 0x4000
    for pc, entry in ENTRIES[unit]:
        if (len(indices) != 4096 or indices[(pc - base)//4] != entry or
                text.count(f'case {entry}u: goto L_{pc:08X};') != 1):
            raise ValueError(f'pipe AOT entry drift at {unit}:{pc:#x}')


def augment(source: Path, elf: bytes, files: dict) -> None:
    """Extend the existing exact private authored-effect plan in-place."""
    image = authenticate_elf(elf)
    for address, expected in DISPATCH.items():
        if unpack('<I', image.read(address, 4))[0] != expected:
            raise ValueError(f'pipe ELF dispatch drift at {address:#x}')
    updated = {}
    for name, spans in PINS.items():
        path = source / name
        if path.is_symlink() or not path.is_file():
            raise ValueError(f'pipe AOT unit missing or symlinked: {name}')
        before = path.read_bytes()
        text = before.decode('ascii')
        verify_entries(path.stem.removeprefix('unit_'), text)
        for lo, hi, digest in spans:
            if sha256(body(text, lo, hi).encode('ascii')).hexdigest() != digest:
                raise ValueError(f'pipe AOT body drift at {name}:{lo:#x}')
        if name in files:
            if name != 'unit_0003.cpp' or files[name] != (before, instrument_unit(name, text).encode('ascii')):
                raise ValueError(f'unexpected pipe AOT predecessor overlap: {name}')
            text = files[name][1].decode('ascii')
        for pc, hook in HOOKS.get(name, {}).items():
            text = insert(text, f'\nL_{pc:08X}:\n', f'    ps2::at1_pipe_material_census::{hook}(c);\n')
        if name in HOOKS:
            text = HEADER + text
        # The predecessor inventory already binds the proof-only units, and
        # augment validates their spans on both snapshot and apply. The chain
        # receipt's `units` lists actual writes, not unchanged proof inputs.
        after = text.encode('ascii')
        if after != before:
            updated[name] = (before, after)
    files.update(updated)


def inputs(root: Path, *, late_reader=False):
    asset = (root / ASSETS).read_text(encoding='utf-8')
    composer = (root / COMPOSER).read_text(encoding='utf-8')
    if HEADER in asset or 'instrument_pipe_material_census.augment(' in composer:
        raise ValueError('pipe material census is already staged')
    changed = insert(asset, '#include "ps2/memory.hpp"\n', HEADER)
    changed = insert(changed, 'void Session::release(ImageId id) noexcept {', ' at1_pipe_material_census::release(id.value);')
    changed = insert(changed, 'void Session::reset() noexcept {', ' at1_pipe_material_census::reset();')
    changed = insert(changed, '    const auto id = source_id(c, false);\n    if (!id) return;\n',
                     '    at1_pipe_material_census::release(id->value);\n')
    # Stage after Session::begin_tim2, whose release hook clears prior
    # candidates. The private pipe census still owns only 263/265.
    changed = insert(changed, '\n}\nvoid finish_tim2(const Cpu &c)',
                     '\n    if (id) at1_pipe_material_census::source_begin(c,id->value);', before=True)
    hook = insert(composer, 'from instrument_hse_dma_units import shadow_flush\n', 'import instrument_pipe_material_census\n')
    hook = insert(hook, "    return {'format':FORMAT,'elf_sha256':digest(raw),\n",
                  '    instrument_pipe_material_census.augment(source, raw, files)\n', before=True)
    hook = insert(hook, "    return {'format':FORMAT,'elf_sha256':digest(raw),\n",
                  "            'pipe_instrumenter_sha256':digest(Path(instrument_pipe_material_census.__file__).read_bytes()),\n")
    extra = {}
    if late_reader:
        import instrument_late_material_owner as late
        hook = insert(hook, 'import instrument_pipe_material_census\n', 'import instrument_late_material_owner\n')
        hook = insert(hook, '    instrument_pipe_material_census.augment(source, raw, files)\n',
                      '    instrument_late_material_owner.augment(source, raw, files)\n')
        hook = insert(hook, "    return {'format':FORMAT,'elf_sha256':digest(raw),\n",
                      "            'late_material_instrumenter_sha256':digest(Path(instrument_late_material_owner.__file__).read_bytes()),\n")
        extra = late.inputs(root)
    return {ASSETS: (asset, changed), COMPOSER: (composer, hook), **extra}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('--late-reader', action='store_true', help='also trace descriptor-to-real GIF binding')
    args = parser.parse_args()
    for name, (old, new) in inputs(args.source,late_reader=args.late_reader).items():
        sys.stdout.writelines(difflib.unified_diff(old.splitlines(True), new.splitlines(True), f'a/{name}', f'b/{name}'))


if __name__ == '__main__':
    main()
