#!/usr/bin/env python3
"""Replace the authenticated retail PAD acquisition path with the PC controller."""
import json
from pathlib import Path
import re

from aot_stage import AotStage, ELF_SHA256, plain_path, retail_elf_binding, retire_dispatch_entries, sha as digest


RECEIPT = 'at1-controller-instrumentation.json'
FORMAT = 'at1-controller-aot-output-v1'
NATIVE_SOURCES = (
    'native/at1_native_controller.cpp',
    'native/at1_native_controller.hpp',
)
SPANS = {
    '0001': (
        (0x107e4c, 0x107fb8, '318903af73ac06b8e6d101b8fd8b2dbbaf8e286d9890ee5901acdb2c59d1eac9'),
        (0x107fd4, 0x108000, '808328f0f30ba238ec2f303474a3a3ac3549f77e5e788d14786fdae7d57f6f40'),
    ),
    '0002': (
        (0x108000, 0x10808c, '5501fdb39db962604907380565af04ced0a75604b380c1b3b87f262c3ea27952'),
        (0x10808c, 0x108108, 'd15f5ff050fd3bcdc1071bb202cabeaa262fb98eaf09cf8496a38201375ee4f6'),
        (0x1086c8, 0x108740, '53d1eed1a9a72b6f7ae60519342f53d11c86f45503694b67074e6b3c064b430c'),
        (0x108740, 0x10884c, '749645468131ac97f2663a6a4423dec87eeddc1a20a112fb33b9c4be4ae04fff'),
        (0x10884c, 0x108910, 'a8492a046755de84fc30b7ef47b60eb52999ab589742cbe61dc8d205d7ae778a'),
        (0x108c30, 0x108d20, '220a39045da389d15fd7320057f5704787b54acbc3d8624c6e499d520d9ecd92'),
    ),
}


def authenticate_elf(elf):
    retail_elf_binding(elf, {}, invalid='unsupported retail controller ELF')


def binding_sources(project):
    return {name: digest(plain_path(project / name).read_bytes()) for name in NATIVE_SOURCES}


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
    for begin, end, aot_sha in SPANS[unit]:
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

    return '#include "at1_native_controller.hpp"\n' + retire_dispatch_entries(source, unit, retired)


def instrument(folder, output, elf, *, runtime=None):
    stage = AotStage(folder, output, RECEIPT)
    authenticate_elf(plain_path(elf).read_bytes())
    files = stage.inputs
    result = dict(files)
    for unit in SPANS:
        name = f'unit_{unit}.cpp'
        result[name] = translate_unit(unit, files[name].decode()).encode()
    return stage.publish_native(result, format_name=FORMAT, elf_sha256=ELF_SHA256,
                                producer=__file__, module_sources=binding_sources(Path(__file__).resolve().parents[1]))
