#!/usr/bin/env python3
"""Install native card operations beneath the authenticated authored API."""
import json
from pathlib import Path
import re

from instrument_controller_units import digest, label, span
from aot_stage import AotStage, ELF_SHA256, plain_path, retail_elf_binding, retire_dispatch_entries


RECEIPT = 'at1-card-instrumentation.json'
NATIVE_SOURCES = tuple('native/at1_card_service' + suffix for suffix in ('.cpp', '.hpp'))
ADAPTER_SOURCES = tuple('runtime/src/iop/' + name for name in
                        ('sio2.cpp', 'sio2.hpp', 'card_filesystem.cpp', 'card_filesystem.hpp'))
SPANS = (
    (0x351058, 0x351200, 'start', '37dabf688f12e223966995e9d217562bc9a22ddf0e1b6fd086a28bb9b88a7d5a'),
    (0x351200, 0x3512d8, 'stop', '6fa2381d412da771cae75d50030c0705e9e5d4ab25a88e6790858bc0bd8d7380'),
    (0x3512d8, 0x351368, 'open', '526e9d79f48a93434519b05e7e90089dfb9d7e6e6cc9922232b1d1d7b6065111'),
    (0x351368, 0x3513e8, 'close', '9455c7dc1b37ce8293f0d39a24d7ab38e8d78c5e5cf7e269ee0a1d408eb98f7b'),
    (0x351508, 0x3515b8, 'format', '04457ddc5f9bd99fa12d2973d2b4bebda3680af9b5e155d1fab49d1d9cafe371'),
    (0x3515b8, 0x351668, 'unformat', 'db67699ed717efd54f9593ec0be3b79df1e4881ca07a74752a80263a3c64482d'),
    (0x351668, 0x351728, 'info', 'd88697847628e61dd376d35958cdcff10e5b566389950ec6970c4c99ed4056f5'),
    (0x351728, 0x351828, 'stat', '9c21c5514e784484882f15c5dccb0a909fc3a1176568c2b2d8062ab981ecd0d7'),
    (0x3519f8, 0x351b18, 'read', '2d1a558fac4e94a038641073877ef9a97b8d22074f6e0108cdac17c779774c1f'),
    (0x351b18, 0x351c38, 'write', '6d4c4e78780df1a933f1db0fe7821402f89da64624115c5d70e7426085a1c0f1'),
    (0x351d58, 0x351e50, 'create', 'df18c80cf50e4f6544070c1ca77cb5d1ac4302c492dfc6bcfb0d2286faa4d29f'),
    (0x351e50, 0x351f38, 'erase', 'fa55e3e2847f5cbe7a3b57f854112879595dfd5a0f5b88268ca9fd1108d0df55'),
    (0x351f38, 0x352068, 'list', '8e0d66e62338a2449d0be31d26e2cf944259641d2d922a0431bbefec9c1396fa'),
    (0x352068, 0x352160, 'mkdir', '16d143f630e2d0565db24602e71cfd6be3753fdb6d4eea7f3352632c5931aefd'),
    (0x352260, 0x352360, 'set_mode', '2bc4b4e5f997a319ccc09e3bce3b65f88b226d5ed7fc8b6816ecbe71ac7d40fb'),
    (0x3527c8, 0x352870, 'poll', 'c1c9f354e74f42f42bc737d95eaa3368c1dfc9131baf3c772fb0140bfedf6829'),
)
MODULE_LOADER = (0x108c30, 0x108d20)
MODULE_AOT = '220a39045da389d15fd7320057f5704787b54acbc3d8624c6e499d520d9ecd92'
CONTROLLER_GATE = '    if (c.r[4].w[0] == 3u) { ps2::at1_native_controller::omit_controller_module(c); return; }\n'
CARD_GATE = '    if (c.r[4].w[0] == 4u) { ps2::at1_card_service::omit_module(c); return; }\n'
INCLUDE = '#include "at1_card_service.hpp"\n'


def authenticate_elf(elf):
    retail_elf_binding(elf, {}, invalid='unsupported retail card ELF')


def binding_sources(project, runtime=None):
    root = project / 'upstream/runtime' if runtime is None else runtime
    result = {name: digest(plain_path(project / name).read_bytes()) for name in NATIVE_SOURCES}
    result.update({'upstream/runtime/' + name: digest(plain_path(root / name).read_bytes())
                   for name in ADAPTER_SOURCES})
    return result


def translate_unit(source):
    retired = set()
    for lo, hi, name, expected in SPANS:
        before = span(source, lo, hi)
        if digest(before.encode()) != expected:
            raise ValueError(f'card AOT span drift: {lo:08x}')
        owner = 'ps2::at1_card_service::'
        call = (owner + name + '(c)' if name in ('start', 'stop', 'open', 'close', 'poll')
                else owner + 'submit(c, ' + owner + 'Operation::' + name + ')')
        source = source.replace(before, label(lo) + '    ' + call + ';\n    return;', 1)
        retired.update(re.findall(r'^L_([A-F0-9]{8}):$', before, re.M)[1:])

    return INCLUDE + retire_dispatch_entries(source, '0094', retired)


def omit_driver(source):
    start = label(MODULE_LOADER[0])
    before = span(source, *MODULE_LOADER)
    if not before.startswith(start + CONTROLLER_GATE) or digest(before.replace(CONTROLLER_GATE, '', 1).encode()) != MODULE_AOT:
        raise ValueError('card AOT loader drift')
    return INCLUDE + source.replace(start + CONTROLLER_GATE, start + CONTROLLER_GATE + CARD_GATE, 1)


def instrument(folder, output, elf, *, runtime=None):
    stage = AotStage(folder, output, RECEIPT)
    authenticate_elf(plain_path(elf).read_bytes())
    files = stage.inputs
    result = dict(files)
    result['unit_0094.cpp'] = translate_unit(files['unit_0094.cpp'].decode()).encode()
    result['unit_0002.cpp'] = omit_driver(files['unit_0002.cpp'].decode()).encode()
    return stage.publish_native(result, format_name='at1-card-aot-output-v1', elf_sha256=ELF_SHA256,
                                producer=__file__, module_sources=binding_sources(Path(__file__).resolve().parents[1], runtime))
