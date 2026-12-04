"""Production command bearings and palette with synthetic glyphs and optional private assets."""
from pathlib import Path
import hashlib
import os
import shlex
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import build_native_labels as labels
import instrument_texture_label_units as instrument


def test_battle_command_baseline():
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        exe = work/'baseline'
        flags = ['-std=c++20', '-mavx2', '-O1', '-g', '-fsanitize=address,undefined',
                 '-fno-sanitize-recover=all', '-ffunction-sections', '-fdata-sections', '-no-pie',
                 '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include')]
        inputs = ()
        if os.environ.get('AT1_ELF') and os.environ.get('AT1_LABELS'):
            elf, catalog = (Path(os.environ[key]) for key in ('AT1_ELF', 'AT1_LABELS'))
            with elf.open('rb') as stream:
                original = stream.read(9974325)
            profile, digest = labels.profile()
            assert len(original) == 9974324 and hashlib.sha256(original).hexdigest() == profile['elf_sha256']
            with catalog.open('rb') as stream:
                payload = stream.read((512 << 10)+1)
            assert 84 <= len(payload) <= 512 << 10 and payload[:8] == b'AT1LBL3\0'
            assert zlib.crc32(payload[:-4]) == struct.unpack_from('<I', payload, len(payload)-4)[0]
            (work/'battle_command_binding.hpp').write_text(instrument.prefix(original, profile, digest))
            flags.extend(('-DAT1_BATTLE_BASELINE_RETAIL', '-I'+str(work)))
            inputs = (str(elf), str(catalog))
        subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), *flags, str(ROOT/'tests/battle_command_baseline_cpu.cpp'),
                        '-Wl,--gc-sections', '-o', str(exe)], check=True)
        env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',
                   PS2_AT1_NATIVE_BATTLE_COMMANDS='1', PS2_AT1_NATIVE_BATTLE_NAMES='0')
        subprocess.run([str(exe)], check=True, env=env)
        if inputs:
            subprocess.run([str(exe), *inputs], check=True, env=env)


if __name__ == '__main__':
    test_battle_command_baseline()
