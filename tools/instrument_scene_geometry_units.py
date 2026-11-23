"""Private pre-GIF source bridge for the ordinary retail polygon writers."""
from argparse import ArgumentParser
from hashlib import sha256
import json
from pathlib import Path
import shutil

ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
UNIT = 'unit_0016.cpp'
RESULT = 'at1-scene_geometry-instrumentation.json'
FORMAT = 'at1-private-scene-geometry-v1'
# Pin the complete relevant calls, delays and continuations without owning
# unrelated functions or other transforms in the same recompilation unit.
SITES = (
    (0x15B730, 0x15B7F8, '7b9ee7948396875ef312a1feefc2745032d56267b4380f1298c32c7b5c821fdf'),
    (0x15AAF8, 0x15AB84, '68de66a12ca38868999b08c47984b86ae8814810c4d6d3f45631567fb0af99df'),
)
HOOKS = {0x15B7BC: 'before_clipped', 0x15B7D4: 'after_clipped', 0x15AB34: 'before_direct'}


def authenticate_elf(elf):
    if sha256(elf).hexdigest() != ELF_SHA:
        raise ValueError('unsupported scene geometry ELF')


def instrument_unit(name, source):
    """After authenticate_elf; pairs with the runtime scene geometry bridge."""
    if name != UNIT:
        return source
    for lo, hi, expected in SITES:
        begin, end = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
        if source.count(begin) != 1 or source.count(end) != 1:
            raise ValueError('scene geometry label drift')
        if sha256(source[source.index(begin):source.index(end)].encode('ascii')).hexdigest() != expected:
            raise ValueError('scene geometry writer drift')
    for pc, hook in HOOKS.items():
        label = f'L_{pc:08X}:\n'
        if source.count(label) != 1:
            raise ValueError('scene geometry hook drift')
        source = source.replace(label, f'{label}    ps2::at1_scene_geometry::{hook}(c);\n', 1)
    return '#include "at1_scene_geometry.hpp"\n' + source


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['snapshot', 'apply'])
    for field in ('input', 'elf', 'binding'):
        parser.add_argument('--'+field, type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    authenticate_elf(args.elf.read_bytes())
    members = list(args.input.iterdir())
    if any(p.is_symlink() or not p.is_file() or p.name == RESULT for p in members):
        raise ValueError('invalid scene geometry predecessor inventory')
    before = (args.input/UNIT).read_bytes()
    after = instrument_unit(UNIT, before.decode('ascii')).encode('ascii')
    record = {'format': FORMAT, 'elf_sha256': ELF_SHA, 'units': {
        UNIT: {'before': sha256(before).hexdigest(), 'after': sha256(after).hexdigest()}}}
    if args.action == 'snapshot':
        with args.binding.open('x') as stream:
            json.dump(record, stream, sort_keys=True)
    elif not args.output or json.loads(args.binding.read_text()) != record:
        raise ValueError('scene geometry input binding drift')
    else:
        args.output.mkdir()
        for entry in members:
            dst = args.output/entry.name
            if entry.name == UNIT:
                dst.write_bytes(after)
            else:
                shutil.copy2(entry, dst)
        shutil.copy2(args.binding, args.output/RESULT)


if __name__ == '__main__':
    main()
