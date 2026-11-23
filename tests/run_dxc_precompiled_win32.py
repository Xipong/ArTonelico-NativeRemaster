"""Build and run the actual private DXC helper against real Windows DXC (no GPU/game).

Run through agent-storage, with the already installed x64 LLVM-mingw and DXC.
Inputs may be overridden with AT1_DXC_TEST_SDK and AT1_WIN_TEST_CXX.
"""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

PROJECT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROJECT / 'tools'))
from windows_toolchain import DEFAULT_CXX, windows_env, winpath  # type: ignore[import-not-found]

SOURCE = b'RWByteAddressBuffer dest : register(u0);\n[numthreads(1, 1, 1)] void main() { dest.Store(0, 1); }\n'
ARGS = ('-E', 'main', '-T', 'cs_6_7', '-HV', '2018', '-no-warnings', '-Ges')
F16_ARGS = (*ARGS, '-enable-16bit-types')
NAMED_ARGS = ('\u30a2\u30eb\u30c8.hlsl', *ARGS)
HELPER = 'at1-dxc-precompiled.dll'


def sha256(data: bytes) -> bytes:
    return hashlib.sha256(data).digest()


def array(data: bytes) -> str:
    return '{' + ','.join(f'0x{b:02x}' for b in data) + '}'


def key(source: bytes, words: tuple[str, ...]) -> bytes:
    fields = [b'at1-owned-private-dxc-capsule-v1\0', struct.pack('<IQ', 65001, len(source)), source,
              struct.pack('<I', len(words))]
    for word in words:
        data = word.encode('utf-16-le')
        fields.extend((struct.pack('<Q', len(data) // 2), data))
    return sha256(b''.join(fields))


def pack(root: Path, compiler: bytes, validator: bytes, bad_vendor: str = '') -> None:
    a = (root / 'a.hlsl').read_bytes()
    b = (root / 'b.hlsl').read_bytes()
    compiled = (root / 'a.dxil').read_bytes()
    assets = [(key(a, ARGS), compiled, True),
              (key(a, F16_ARGS), (root / 'a-f16.dxil').read_bytes(), True),
              (key(a, NAMED_ARGS), compiled, True),  # deliberately ineligible, paired with valid bytes
              (key(b, ARGS), (root / 'b.dxil').read_bytes(), False)]
    blobs = []
    entries = []
    for i, (digest, blob, good) in enumerate(sorted(assets)):
        blobs.append(f'inline constexpr std::uint8_t blob{i}[] = {array(blob)};')
        checksum = sha256(blob if good else blob + b'corrupt')
        entries.append(f'{{{array(digest)}, std::span<const std::uint8_t>{{blob{i}}}, {array(checksum)}}},')
    if bad_vendor == 'compiler':
        compiler = sha256(compiler)
    if bad_vendor == 'validator':
        validator = sha256(validator)
    (root / 'at1_dxc_precompiled_data.hpp').write_text('\n'.join([
        'namespace at1::dxc_precompiled {',
        f'inline constexpr Digest kCompilerSha256 = {array(compiler)};',
        f'inline constexpr Digest kValidatorSha256 = {array(validator)};',
        *blobs,
        f'inline constexpr std::array<Entry, {len(entries)}> kBytecodes{{{{',
        *entries, '}};', '}',
    ]), encoding='ascii')


def main() -> None:
    root = Path(os.environ['AGENT_OUT_DIR']).resolve() / 'at1-dxc-precompiled'
    root.mkdir()
    sdk = Path(os.environ.get('AT1_DXC_TEST_SDK') or DEFAULT_CXX.parents[3] / 'dxc-v1.9.2609')
    cxx = Path(os.environ.get('AT1_WIN_TEST_CXX') or DEFAULT_CXX)
    env = windows_env(root)
    flags = ['-std=c++20', '-O2', '-static', '-Wall', '-Wextra', '-Werror', '-D_WIN32_WINNT=0x0A00']
    for name in ('dxcompiler.dll', 'dxil.dll'):
        shutil.copyfile(sdk / name, root / name)
    (root / 'a.hlsl').write_bytes(SOURCE)
    (root / 'b.hlsl').write_bytes(SOURCE.replace(b', 1);', b', 2);'))
    assert (root / 'a.hlsl').read_bytes() != (root / 'b.hlsl').read_bytes()
    binary = root / 'probe.exe'

    def run(command: list[str]) -> None:
        options = {'creationflags': subprocess.CREATE_NO_WINDOW} if os.name == 'nt' else {}
        subprocess.run(command, cwd=root, env=env, timeout=90, check=True, **options)

    def probe(mode: str) -> None:
        run([str(binary), mode, winpath(root)])

    run([str(cxx), *flags, '-municode', winpath(PROJECT / 'tests/at1_dxc_precompiled_win32.cpp'), '-lole32',
         '-o', winpath(binary)])
    if os.name != 'nt':
        binary.chmod(binary.stat().st_mode | 0o100)
    probe('seed')
    compiler = sha256((root / 'dxcompiler.dll').read_bytes())
    validator = sha256((root / 'dxil.dll').read_bytes())
    for gate in ('', 'compiler', 'validator'):
        pack(root, compiler, validator, gate)
        run([str(cxx), *flags, '-shared', '-I' + winpath(root), winpath(PROJECT / 'native/at1_dxc_precompiled.cpp'),
             '-lbcrypt', '-o', winpath(root / HELPER)])
        probe('disable' if gate else 'enable')
        if not gate:
            (root / 'foreign').mkdir()
            shutil.copyfile(root / 'dxil.dll', root / 'foreign/dxil.dll')
            probe('foreign')
    print('DXC private helper: exact hits and byte equality; COM identity, miss forwarding and vendor gates passed')


if __name__ == '__main__':
    main()
