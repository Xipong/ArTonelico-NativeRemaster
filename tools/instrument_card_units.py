#!/usr/bin/env python3
"""Install native card operations beneath the authenticated authored API."""
import json
from pathlib import Path
import re
import shutil
import struct

from instrument_controller_units import digest, label, span
from instrument_fastboot_units import ELF_SHA256, plain_path, read_inputs


RECEIPT = 'at1-card-instrumentation.json'
NATIVE_SOURCES = tuple('native/at1_card_service' + suffix for suffix in ('.cpp', '.hpp'))
ADAPTER_SOURCES = tuple('runtime/src/iop/' + name for name in
                        ('sio2.cpp', 'sio2.hpp', 'card_filesystem.cpp', 'card_filesystem.hpp'))
SPANS = (
    (0x351058, 0x351200, 'start', '37dabf688f12e223966995e9d217562bc9a22ddf0e1b6fd086a28bb9b88a7d5a', '3bd8687d857dd07635a287e38c4cbf529fb1a9ace0f781624b6174b3de4a84d2'),
    (0x351200, 0x3512d8, 'stop', '6fa2381d412da771cae75d50030c0705e9e5d4ab25a88e6790858bc0bd8d7380', 'cf4bcf34132bae12e8247d1a5a6b085a9a3c5468e193e8905120dc283deab8cf'),
    (0x3512d8, 0x351368, 'open', '526e9d79f48a93434519b05e7e90089dfb9d7e6e6cc9922232b1d1d7b6065111', 'b9b7ce741fd494a334b62d7acb3bcc1ebbc5140918538d1321d259f9ffdf1be8'),
    (0x351368, 0x3513e8, 'close', '9455c7dc1b37ce8293f0d39a24d7ab38e8d78c5e5cf7e269ee0a1d408eb98f7b', 'c9913a05e23916a3c4b0f558d6770ad44e400b2339c24101c4ea834706ce3a6f'),
    (0x351508, 0x3515b8, 'format', '04457ddc5f9bd99fa12d2973d2b4bebda3680af9b5e155d1fab49d1d9cafe371', '6b5ee400f492f3b9c0df55be69dcfd7974e9d5c1261385eeee71aa379160281c'),
    (0x3515b8, 0x351668, 'unformat', 'db67699ed717efd54f9593ec0be3b79df1e4881ca07a74752a80263a3c64482d', '2186ceb8dfd45de3b5cdaf94b29a455491978c5bd970cbb68773b9bad239fd85'),
    (0x351668, 0x351728, 'info', 'd88697847628e61dd376d35958cdcff10e5b566389950ec6970c4c99ed4056f5', 'abb0241aa076f26935c5cba55d912d2e1daf73ba604cd21fcb25086547a714c5'),
    (0x351728, 0x351828, 'stat', '9c21c5514e784484882f15c5dccb0a909fc3a1176568c2b2d8062ab981ecd0d7', '23e0c1621becd6f1c5b66f7a33b0f3029d2ce057eb463cf105e376659aa15546'),
    (0x3519f8, 0x351b18, 'read', '2d1a558fac4e94a038641073877ef9a97b8d22074f6e0108cdac17c779774c1f', '33ace2de43e901d8d1f9bb0b6cf14851881944d77106ed42a09f4b51cd76e92b'),
    (0x351b18, 0x351c38, 'write', '6d4c4e78780df1a933f1db0fe7821402f89da64624115c5d70e7426085a1c0f1', '3d36033d0eb4fade94d7b1db4b859c73cd69b3ffb639190e46f7a6d16e1263bf'),
    (0x351d58, 0x351e50, 'create', 'df18c80cf50e4f6544070c1ca77cb5d1ac4302c492dfc6bcfb0d2286faa4d29f', '421b69682295c2f39bc402e2b552b238a1dd8695bc027d9e54bd3c37ae68750c'),
    (0x351e50, 0x351f38, 'erase', 'fa55e3e2847f5cbe7a3b57f854112879595dfd5a0f5b88268ca9fd1108d0df55', 'e458b8551b427362ded71c4c0ec612fd5fb31d1c1fd833f23af01d2fd03559ff'),
    (0x351f38, 0x352068, 'list', '8e0d66e62338a2449d0be31d26e2cf944259641d2d922a0431bbefec9c1396fa', 'd348e4c8f99bdaad486f7c05612ef9bfea2bf327b3ac7ba234a0351f06d59ec7'),
    (0x352068, 0x352160, 'mkdir', '16d143f630e2d0565db24602e71cfd6be3753fdb6d4eea7f3352632c5931aefd', '435cad47b18d4b0f675c55d38bf9107e5a896fe04f4024f706318551786f6aca'),
    (0x352260, 0x352360, 'set_mode', '2bc4b4e5f997a319ccc09e3bce3b65f88b226d5ed7fc8b6816ecbe71ac7d40fb', '61f73f9abc1be79158d363e889b3c20ea27c5975c6b9514d3e7238da61213960'),
    (0x3527c8, 0x352870, 'poll', 'c1c9f354e74f42f42bc737d95eaa3368c1dfc9131baf3c772fb0140bfedf6829', '3395ae8a29b70cdb152aa100484f1187e3ede37352e7b0a05ae21000822abbf7'),
)
MODULE_LOADER = (0x108c30, 0x108d20)
MODULE_ELF = '2d7c2747e69c8ab21c181843fd3d8b8a678d51793da1b10d170dfb7df9ed5ab6'
MODULE_AOT = '220a39045da389d15fd7320057f5704787b54acbc3d8624c6e499d520d9ecd92'
CONTROLLER_GATE = '    if (c.r[4].w[0] == 3u) { ps2::at1_native_controller::omit_controller_module(c); return; }\n'
CARD_GATE = '    if (c.r[4].w[0] == 4u) { ps2::at1_card_service::omit_module(c); return; }\n'
INCLUDE = '#include "at1_card_service.hpp"\n'


def binding_sources(project, runtime=None):
    root = project / 'upstream/runtime' if runtime is None else runtime
    result = {name: digest(plain_path(project / name).read_bytes()) for name in NATIVE_SOURCES}
    result.update({'upstream/runtime/' + name: digest(plain_path(root / name).read_bytes())
                   for name in ADAPTER_SOURCES})
    return result


def authenticate_elf(elf):
    if digest(elf) != ELF_SHA256:
        raise ValueError('unsupported retail card ELF')
    expected = [(lo, hi, checksum) for lo, hi, _, _, checksum in SPANS]
    for lo, hi, checksum in (*expected, (*MODULE_LOADER, MODULE_ELF)):
        if digest(elf[lo - 0xff000:hi - 0xff000]) != checksum:
            raise ValueError(f'card ELF span drift: {lo:08x}')
    (module_name,) = struct.unpack_from('<I', elf, 0x40bda8 - 0xff000)
    if elf[module_name - 0xff000:module_name - 0xff000 + 7] != b'mc2_s1\0':
        raise ValueError('card IRX ordinal drift')


def translate_unit(source):
    retired = set()
    for lo, hi, name, expected, _ in SPANS:
        before = span(source, lo, hi)
        if digest(before.encode()) != expected:
            raise ValueError(f'card AOT span drift: {lo:08x}')
        owner = 'ps2::at1_card_service::'
        call = (owner + name + '(c)' if name in ('start', 'stop', 'open', 'close', 'poll')
                else owner + 'submit(c, ' + owner + 'Operation::' + name + ')')
        source = source.replace(before, label(lo) + '    ' + call + ';\n    return;', 1)
        retired.update(re.findall(r'^L_([A-F0-9]{8}):$', before, re.M)[1:])

    switch = r'^    case (\d+)u: goto L_([A-F0-9]{8});\n'
    entries = {m[1] for m in re.finditer(switch, source, re.M) if m[2] in retired}
    source = re.sub(switch, lambda m: '' if m[2] in retired else m[0], source, flags=re.M)
    if retired.intersection(re.findall(r'goto L_([A-F0-9]{8});', source)):
        raise ValueError('live branch reaches a retired card continuation')
    table = re.search(r'(const std::uint16_t entries_0094\[4096\] = \{)(.*?)(\n\};)', source, re.S)
    if not table or not entries.issubset(re.findall(r'\b\d+\b', table[2])):
        raise ValueError('card dispatch table drift')
    clean = re.sub(r'\b\d+\b', lambda m: '0' if m[0] in entries else m[0], table[2])
    return INCLUDE + source[:table.start(2)] + clean + source[table.end(2):]


def omit_driver(source):
    start = label(MODULE_LOADER[0])
    before = span(source, *MODULE_LOADER)
    if not before.startswith(start + CONTROLLER_GATE) or digest(before.replace(CONTROLLER_GATE, '', 1).encode()) != MODULE_AOT:
        raise ValueError('card AOT loader drift')
    return INCLUDE + source.replace(start + CONTROLLER_GATE, start + CONTROLLER_GATE + CARD_GATE, 1)


def instrument(folder, output, elf, *, runtime=None):
    folder, output, elf = map(plain_path, (folder, output, elf))
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('card stage requires fresh disjoint output')
    authenticate_elf(elf.read_bytes())
    files = read_inputs(folder)
    if RECEIPT in files:
        raise ValueError('card stage already applied')
    result = dict(files)
    result['unit_0094.cpp'] = translate_unit(files['unit_0094.cpp'].decode()).encode()
    result['unit_0002.cpp'] = omit_driver(files['unit_0002.cpp'].decode()).encode()
    record = {
        'format': 'at1-card-aot-output-v1',
        'input': {'elf_sha256': ELF_SHA256, 'files': {name: digest(data) for name, data in files.items()}},
        'instrumenter_sha256': digest(Path(__file__).read_bytes()),
        'module_sources': binding_sources(Path(__file__).resolve().parents[1], runtime),
        'files': {name: digest(data) for name, data in result.items()},
    }
    if read_inputs(folder) != files:
        raise ValueError('card stage input changed during translation')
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
