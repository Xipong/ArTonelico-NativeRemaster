#!/usr/bin/env python3
"""Replace the authenticated retail PAD acquisition path with the PC controller."""
from hashlib import sha256
import json
from pathlib import Path
import re
import shutil
import struct

from instrument_fastboot_units import ELF_SHA256, plain_path, read_inputs


RECEIPT = 'at1-controller-instrumentation.json'
FORMAT = 'at1-controller-aot-output-v1'
NATIVE_SOURCES = (
    'native/at1_native_controller.cpp',
    'native/at1_native_controller.hpp',
)
ADAPTER_SOURCES = ('runtime/src/iop/sio2.cpp', 'runtime/src/iop/sio2.hpp')
SPANS = {
    '0001': (
        (0x107e4c, 0x107fb8, '318903af73ac06b8e6d101b8fd8b2dbbaf8e286d9890ee5901acdb2c59d1eac9',
         '4380e2de902932882269fcd66c316731e11155ee47be970af17f51b82ff2ee57'),
        (0x107fd4, 0x108000, '808328f0f30ba238ec2f303474a3a3ac3549f77e5e788d14786fdae7d57f6f40',
         '1c855842977527ebc624bb57b44f480822d0444029af65a73ac08c72e6244681'),
    ),
    '0002': (
        (0x108000, 0x10808c, '5501fdb39db962604907380565af04ced0a75604b380c1b3b87f262c3ea27952',
         '37b34fe76679cde81ca735f438a25bca1c94ba7033094abe5762e48424712860'),
        (0x10808c, 0x108108, 'd15f5ff050fd3bcdc1071bb202cabeaa262fb98eaf09cf8496a38201375ee4f6',
         '114265c94250a2607d215e6b765bba0bd40977b0435403cc50e3b23d8ef44e28'),
        (0x1086c8, 0x108740, '53d1eed1a9a72b6f7ae60519342f53d11c86f45503694b67074e6b3c064b430c',
         '8e207c31662cf0f53c99d6efee5503a11f4a74bbdf756bb2e0f0299583cdfd3a'),
        (0x108740, 0x10884c, '749645468131ac97f2663a6a4423dec87eeddc1a20a112fb33b9c4be4ae04fff',
         'a5e940353ce1d83a3d15c46d602d93561307645c7bb824b70fb1485333f58d63'),
        (0x10884c, 0x108910, 'a8492a046755de84fc30b7ef47b60eb52999ab589742cbe61dc8d205d7ae778a',
         '2cbe3c81f1d58f617939789101e1c5c6b057ecbbffa62816b1ad9b4f055f90df'),
        (0x108c30, 0x108d20, '220a39045da389d15fd7320057f5704787b54acbc3d8624c6e499d520d9ecd92',
         '2d7c2747e69c8ab21c181843fd3d8b8a678d51793da1b10d170dfb7df9ed5ab6'),
    ),
}


def digest(value):
    return sha256(value).hexdigest()


def binding_sources(project, runtime=None):
    modules = {name: digest(plain_path(project / name).read_bytes()) for name in NATIVE_SOURCES}
    runtime = project / 'upstream/runtime' if runtime is None else runtime
    modules.update({'upstream/runtime/' + name: digest(plain_path(runtime / name).read_bytes())
                    for name in ADAPTER_SOURCES})
    return modules


def label(pc):
    return f'\nL_{pc:08X}:\n'


def span(text, begin, end):
    first = label(begin)
    if text.count(first) != 1:
        raise ValueError(f'controller AOT entry missing or duplicated: {begin:08x}')
    last = label(end)
    if begin == 0x107fd4:
        # This initialization entry crosses the unit_0001/0002 boundary.
        last = '\n}'
    finish = text.find(last, text.index(first) + len(first))
    if finish < 0:
        raise ValueError(f'controller AOT end missing: {end:08x}')
    return text[text.index(first):finish]


def authenticate_elf(elf):
    if digest(elf) != ELF_SHA256:
        raise ValueError('unsupported retail controller ELF')
    for ranges in SPANS.values():
        for begin, end, _, expected in ranges:
            if digest(elf[begin - 0xff000:end - 0xff000]) != expected:
                raise ValueError(f'controller ELF span drift: {begin:08x}')
    (driver_name,) = struct.unpack_from('<I', elf, 0x40bda4 - 0xff000)
    if elf[driver_name - 0xff000:driver_name - 0xff000 + 8] != b'ds1o_s1\0':
        raise ValueError('controller IRX ordinal drift')


TICK = '''
L_00107E4C:
    set32(c.r[29], c.r[29].w[0] - 16u);
    st64(c.r[29].w[0], c.r[31].d[0]);
    {
        using ps2::at1_native_controller::Update;
        const auto update = ps2::at1_native_controller::refresh();
        c.r[4].d[0] = 0;
        if (update == Update::closed) goto L_00107F4C;
        if (update == Update::reset) {
            c.r[31].d[0] = 0x00107F7Cu;
            if (depth < kMaxDepth) unit_0001(c, 401u, depth + 1u);
            else { c.pc = 0x00107FB8u; return; }
            if (c.pc != 0x00107F7Cu) return;
            goto L_00107F7C;
        }
    }
    c.r[31].d[0] = 0x00107F44u;
    if (depth < kMaxDepth) unit_0002(c, 20u, depth + 1u);
    else { c.pc = 0x00108108u; return; }
    if (c.pc != 0x00107F44u) return;
L_00107F44:
    c.r[4].d[0] = 0;
    c.r[31].d[0] = 0x00107F4Cu;
    if (depth < kMaxDepth) unit_0002(c, 71u, depth + 1u);
    else { c.pc = 0x0010884Cu; return; }
    if (c.pc != 0x00107F4Cu) return;
L_00107F7C:
L_00107F4C:
    c.r[31].d[0] = ld64(c.r[29].w[0]);
    set32(c.r[29], c.r[29].w[0] + 16u);
    c.pc = c.r[31].w[0];
    return;'''


def replace_motor_request(old):
    match = re.compile(r'^    \{ c\.r\[31\]\.sd\[0\].*c\.pc = 0x00350F68u; return;.*\n'
                       r'L_[0-9A-F]{8}:\n', re.M)
    result, count = match.subn('    ps2::at1_native_controller::set_motors(c);\n', old)
    if count != 1:
        raise ValueError('controller motor request call drift')
    # The preceding SDK arguments were device handles and an actuator packet.
    # Native delivery reads the game's already authored motor values.
    lines = result.splitlines(keepends=True)
    call = lines.index('    ps2::at1_native_controller::set_motors(c);\n')
    args = lines[call-5:call-1]
    if len(args) != 4 or {int(n) for n in re.findall(r'set32\(c\.r\[(\d+)\]', ''.join(args))} != {4, 5, 6, 8}:
        raise ValueError('controller motor request arguments drift')
    return ''.join(lines[:call-5] + lines[call-1:])


def translate_unit(unit, source):
    retired = set()
    for begin, end, aot_sha, _ in SPANS[unit]:
        old = span(source, begin, end)
        if digest(old.encode()) != aot_sha:
            raise ValueError(f'controller AOT span drift: {begin:08x}')
        if begin == 0x107e4c:
            new = TICK
        elif begin == 0x107fd4:
            new = label(begin) + '    ps2::at1_native_controller::open(c);\n    return;\n'
        elif begin == 0x108000:
            new = ''
        elif begin == 0x10808c:
            new = label(begin) + '    ps2::at1_native_controller::close(c);\n    return;'
        elif begin == 0x108c30:
            gate = '    if (c.r[4].w[0] == 3u) { ps2::at1_native_controller::omit_controller_module(c); return; }\n'
            new = old.replace(label(begin), label(begin) + gate, 1)
        else:
            new = replace_motor_request(old)
        names = r'^L_([A-F0-9]{8}):$'
        retired.update(set(re.findall(names, old, re.M)) - set(re.findall(names, new, re.M)))
        source = source.replace(old, new, 1)

    switch = r'^    case (\d+)u: goto L_([A-F0-9]{8});\n'
    entries = {m[1] for m in re.finditer(switch, source, re.M) if m[2] in retired}
    source = re.sub(switch, lambda m: '' if m[2] in retired else m[0], source, flags=re.M)
    if retired.intersection(re.findall(r'goto L_([A-F0-9]{8});', source)):
        raise ValueError('live controller branch reaches a retired SDK continuation')
    table = re.search(r'(const std::uint16_t entries_' + unit + r'\[4096\] = \{)(.*?)(\n\};)', source, re.S)
    if not table or not entries.issubset(re.findall(r'\b\d+\b', table[2])):
        raise ValueError('controller dispatch table drift')
    cleaned = re.sub(r'\b\d+\b', lambda m: '0' if m[0] in entries else m[0], table[2])
    return '#include "at1_native_controller.hpp"\n' + source[:table.start(2)] + cleaned + source[table.end(2):]


def instrument(folder, output, elf, *, runtime=None):
    folder, output, elf = map(plain_path, (folder, output, elf))
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('controller stage requires fresh disjoint output')
    authenticate_elf(elf.read_bytes())
    files = read_inputs(folder)
    if RECEIPT in files:
        raise ValueError('controller stage already applied')
    result = dict(files)
    for unit in SPANS:
        name = f'unit_{unit}.cpp'
        result[name] = translate_unit(unit, files[name].decode()).encode()
    record = {
        'format': FORMAT,
        'input': {'elf_sha256': ELF_SHA256, 'files': {name: digest(data) for name, data in files.items()}},
        'instrumenter_sha256': digest(Path(__file__).read_bytes()),
        'module_sources': binding_sources(Path(__file__).resolve().parents[1], runtime),
        'files': {name: digest(data) for name, data in result.items()},
    }
    if read_inputs(folder) != files:
        raise ValueError('controller stage input changed during translation')
    output.mkdir(parents=True)
    try:
        for name, data in result.items():
            with (output / name).open('xb') as stream:
                stream.write(data)
        with (output / RECEIPT).open('x') as stream:
            json.dump(record, stream, indent=2)
            stream.write('\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return record
